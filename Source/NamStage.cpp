#include "NamStage.h"

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"

#include <cmath>

//==============================================================================
void StreamResampler::prepare (double inRate, double outRate, int maxInput, double delayInInputSamples)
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
    // Primed with silence so output starts straight away. Output j reads the input at pos0 + j*step and
    // the first real sample lands at index 'written', so the delay is written - pos0 input samples.
    delay = std::max ((double) halfTaps, delayInInputSamples);
    const int extra = (int) std::ceil (delay - halfTaps - 1.0e-9);
    written = 2 * halfTaps - 1 + extra;
    pos = (double) (halfTaps - 1) + (extra - (delay - halfTaps));
    buf.resize (buf.size() + (size_t) extra, 0.0f);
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
void RateBridge::prepare (double hostRate, double modelRate, int maxBlock)
{
    const int modelBlock = (int) std::ceil (maxBlock * modelRate / hostRate) + 64;
    up.prepare (hostRate, modelRate, maxBlock);
    down.prepare (modelRate, hostRate, modelBlock);
    modelBuf.assign ((size_t) modelBlock, 0.0f);
    fifo.assign ((size_t) (maxBlock * 4 + 256), 0.0f);

    // The up converter delays by halfTaps host samples. Give the down converter a delay that makes the
    // total a whole number of host samples, then prime the FIFO with a cushion for the +-1 sample
    // jitter between the two converters.
    constexpr int cushion = 8;
    const int downHost = (int) std::ceil (StreamResampler::halfTaps * hostRate / modelRate - 1.0e-9);
    down.prepare (modelRate, hostRate, modelBlock, downHost * modelRate / hostRate);
    latency = StreamResampler::halfTaps + downHost + cushion;
    std::fill (fifo.begin(), fifo.end(), 0.0f);
    count = cushion;
}

//==============================================================================
struct NamStage::Models
{
    juce::String name;
    std::array<std::unique_ptr<nam::DSP>, 2> dsp;
    bool resample = false;
    std::array<RateBridge, 2> bridge;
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
        if (m->resample)
            m->bridge[(size_t) c].prepare (sampleRate, modelRate, maxBlock);
    }
    m->latency = m->resample ? m->bridge[0].getLatencySamples() : 0;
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
    const int chunk = (int) current->scratch.size();
    for (int start = 0; start < numSamples; start += chunk)
    {
        float* chans[2] = { data[0] + start, numChannels > 1 ? data[1] + start : nullptr };
        processChunk (*current, chans, numChannels, std::min (chunk, numSamples - start), dbuAtZeroDbfs);
    }
}

void NamStage::processChunk (Models& m, float* const* data, int numChannels, int numSamples, float dbuAtZeroDbfs)
{

    const float inGain = m.hasInLevel ? std::pow (10.0f, (dbuAtZeroDbfs - m.inLevelDbu) / 20.0f) : 1.0f;
    const float outGain = m.hasOutLevel ? std::pow (10.0f, (m.outLevelDbu - dbuAtZeroDbfs) / 20.0f) : 1.0f;

    for (int c = 0; c < std::min (numChannels, 2); ++c)
    {
        const auto cu = (size_t) c;
        float* x = data[c];
        for (int i = 0; i < numSamples; ++i)
            m.scratch[(size_t) i] = x[i] * inGain;

        auto& dsp = *m.dsp[cu];
        if (! m.resample)
        {
            float* in[1] = { m.scratch.data() };
            float* out[1] = { x };
            dsp.process (in, out, numSamples);
        }
        else
        {
            std::copy (m.scratch.begin(), m.scratch.begin() + numSamples, x);
            m.bridge[cu].process (x, numSamples, [&dsp] (float* buf, int n)
            {
                float* io[1] = { buf };
                dsp.process (io, io, n);
            });
        }

        for (int i = 0; i < numSamples; ++i)
            x[i] *= outGain;
    }
}
