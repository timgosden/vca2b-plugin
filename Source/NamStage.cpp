#include "NamStage.h"

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"

#include <cmath>

//==============================================================================
void StreamResampler::prepare (double inRate, double outRate, int maxInput)
{
    step = inRate / outRate;
    const double cutoff = 0.45 * std::min (inRate, outRate) / inRate; // cycles per input sample
    const int taps = 2 * halfTaps;
    table.assign ((size_t) ((phases + 1) * taps), 0.0f);
    for (int p = 0; p <= phases; ++p)
    {
        const double frac = (double) p / phases;
        double sum = 0.0;
        for (int t = 0; t < taps; ++t)
        {
            const double x = (double) (t - halfTaps + 1) - frac;   // distance from the output point
            const double sinc = std::abs (x) < 1.0e-9 ? 1.0 : std::sin (2.0 * M_PI * cutoff * x) / (M_PI * x);
            const double w = 0.5 * (1.0 + std::cos (M_PI * x / (halfTaps + 0.5)));   // Hann
            const double v = (std::abs (x) < halfTaps + 0.5 ? w : 0.0) * (std::abs (x) < 1.0e-9 ? 2.0 * cutoff : sinc);
            table[(size_t) (p * taps + t)] = (float) v;
            sum += v;
        }
        for (int t = 0; t < taps; ++t)
            table[(size_t) (p * taps + t)] /= (float) sum;   // unity DC gain at every phase
    }
    buf.assign ((size_t) (maxInput * 2 + 8 * halfTaps), 0.0f);
    written = 2 * halfTaps - 1;   // primed with silence so output starts straight away
    pos = (double) (halfTaps - 1);
}

void StreamResampler::push (const float* in, int n)
{
    if (written + n > (int) buf.size())
    {
        // drop history that is no longer needed
        const int keepFrom = std::max (0, (int) pos - halfTaps);
        std::copy (buf.begin() + keepFrom, buf.begin() + written, buf.begin());
        written -= keepFrom;
        pos -= keepFrom;
        if (written + n > (int) buf.size())
            buf.resize ((size_t) (written + n));
    }
    std::copy (in, in + n, buf.begin() + written);
    written += n;
}

int StreamResampler::pull (float* out, int maxOut)
{
    const int taps = 2 * halfTaps;
    int made = 0;
    while (made < maxOut)
    {
        const int base = (int) pos;
        if (base + halfTaps >= written)
            break;
        const double frac = pos - base;
        const int p = (int) (frac * phases);
        const float* k = table.data() + p * taps;
        const float* x = buf.data() + base - halfTaps + 1;
        float acc = 0.0f;
        for (int t = 0; t < taps; ++t)
            acc += k[t] * x[t];
        out[made++] = acc;
        pos += step;
    }
    return made;
}

//==============================================================================
struct NamStage::Models
{
    juce::String name;
    std::array<std::unique_ptr<nam::DSP>, 2> dsp;
    bool resample = false;
    std::array<StreamResampler, 2> up, down;
    std::array<std::vector<float>, 2> modelBuf, fifo;
    std::array<int, 2> fifoCount {};
    int latency = 0;
    float inLevelDbu = 0.0f, outLevelDbu = 0.0f;
    bool hasInLevel = false, hasOutLevel = false;
    std::vector<float> scratch;
};

NamStage::NamStage() = default;
NamStage::~NamStage() = default;

std::shared_ptr<NamStage::Models> NamStage::build (const juce::File& file, double sampleRate, int maxBlock, juce::String& error)
{
    auto m = std::make_shared<Models>();
    try
    {
        for (auto& d : m->dsp)
        {
            d = nam::get_dsp (std::filesystem::path (file.getFullPathName().toStdString()));
            if (d == nullptr)
                throw std::runtime_error ("not a NAM model");
        }
    }
    catch (const std::exception& e)
    {
        error = "Couldn't load " + file.getFileName() + ": " + e.what();
        return nullptr;
    }

    auto& first = *m->dsp[0];
    if (first.NumInputChannels() != 1 || first.NumOutputChannels() != 1)
    {
        error = "Only mono NAM captures are supported.";
        return nullptr;
    }

    m->name = file.getFileNameWithoutExtension();
    m->hasInLevel = first.HasInputLevel();
    m->hasOutLevel = first.HasOutputLevel();
    if (m->hasInLevel)  m->inLevelDbu = (float) first.GetInputLevel();
    if (m->hasOutLevel) m->outLevelDbu = (float) first.GetOutputLevel();

    double modelRate = first.GetExpectedSampleRate();
    if (modelRate <= 0.0 || first.SupportsArbitrarySampleRate())
        modelRate = sampleRate;
    m->resample = std::abs (modelRate - sampleRate) > 0.5;

    const int modelBlock = (int) std::ceil (maxBlock * modelRate / sampleRate) + 64;
    for (int c = 0; c < 2; ++c)
    {
        m->dsp[(size_t) c]->Reset (modelRate, modelBlock);
        m->modelBuf[(size_t) c].assign ((size_t) modelBlock, 0.0f);
        if (m->resample)
        {
            m->up[(size_t) c].prepare (sampleRate, modelRate, maxBlock);
            m->down[(size_t) c].prepare (modelRate, sampleRate, modelBlock);
        }
    }

    if (m->resample)
    {
        constexpr int cushion = 8;  // absorbs the +-1 sample jitter between the two converters
        const double delay = m->up[0].getDelayInInputSamples()
                           + m->down[0].getDelayInInputSamples() * sampleRate / modelRate;
        m->latency = (int) std::lround (delay) + cushion;
        for (int c = 0; c < 2; ++c)
        {
            m->fifo[(size_t) c].assign ((size_t) (maxBlock * 4 + 256), 0.0f);
            m->fifoCount[(size_t) c] = cushion + (int) std::lround (delay) - (int) std::floor (delay);
        }
    }
    m->scratch.assign ((size_t) maxBlock, 0.0f);
    return m;
}

bool NamStage::load (const juce::File& file, double sampleRate, int maxBlock, juce::String& error)
{
    auto m = build (file, sampleRate, maxBlock, error);
    if (m == nullptr)
        return false;
    loadedFile = file;
    rate = sampleRate;
    block = maxBlock;
    {
        const juce::SpinLock::ScopedLockType sl (swapLock);
        std::swap (current, m);
    }
    return true;   // old models are freed here, off the audio thread
}

void NamStage::clear()
{
    std::shared_ptr<Models> old;
    {
        const juce::SpinLock::ScopedLockType sl (swapLock);
        std::swap (current, old);
    }
    loadedFile = juce::File();
}

void NamStage::prepare (double sampleRate, int maxBlock)
{
    rate = sampleRate;
    block = maxBlock;
    if (loadedFile.existsAsFile())
    {
        juce::String err;
        load (loadedFile, sampleRate, maxBlock, err);
    }
}

juce::String NamStage::getModelName() const
{
    const juce::SpinLock::ScopedLockType sl (swapLock);
    return current != nullptr ? current->name : juce::String();
}

bool NamStage::isLoaded() const
{
    const juce::SpinLock::ScopedLockType sl (swapLock);
    return current != nullptr;
}

int NamStage::getLatencySamples() const
{
    const juce::SpinLock::ScopedLockType sl (swapLock);
    return current != nullptr ? current->latency : 0;
}

void NamStage::process (float* const* data, int numChannels, int numSamples, float dbuAtZeroDbfs)
{
    const juce::SpinLock::ScopedTryLockType sl (swapLock);
    if (! sl.isLocked() || current == nullptr)
        return;
    auto& m = *current;
    if (numSamples > (int) m.scratch.size())
        return;

    const float inGain = m.hasInLevel ? std::pow (10.0f, (dbuAtZeroDbfs - m.inLevelDbu) / 20.0f) : 1.0f;
    const float outGain = m.hasOutLevel ? std::pow (10.0f, (m.outLevelDbu - dbuAtZeroDbfs) / 20.0f) : 1.0f;

    for (int c = 0; c < std::min (numChannels, 2); ++c)
    {
        const auto cu = (size_t) c;
        float* x = data[c];
        for (int i = 0; i < numSamples; ++i)
            m.scratch[(size_t) i] = x[i] * inGain;

        if (! m.resample)
        {
            float* in[1] = { m.scratch.data() };
            float* out[1] = { x };
            m.dsp[cu]->process (in, out, numSamples);
        }
        else
        {
            m.up[cu].push (m.scratch.data(), numSamples);
            const int made = m.up[cu].pull (m.modelBuf[cu].data(), (int) m.modelBuf[cu].size());
            float* io[1] = { m.modelBuf[cu].data() };
            m.dsp[cu]->process (io, io, made);
            m.down[cu].push (m.modelBuf[cu].data(), made);

            auto& f = m.fifo[cu];
            int& count = m.fifoCount[cu];
            count += m.down[cu].pull (f.data() + count, (int) f.size() - count);
            const int take = std::min (count, numSamples);
            std::copy (f.begin(), f.begin() + take, x);
            std::fill (x + take, x + numSamples, 0.0f);
            std::copy (f.begin() + take, f.begin() + count, f.begin());
            count -= take;
        }

        for (int i = 0; i < numSamples; ++i)
            x[i] *= outGain;
    }
}
