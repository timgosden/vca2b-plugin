#include "PluginProcessor.h"
#include "PluginEditor.h"

using APVTS = juce::AudioProcessorValueTreeState;

// The hardware output knob is not linear in dB: its printed marks sit at these dial positions.
static const std::vector<std::pair<float, float>> outputMarks { { 0.0f, -6.0f }, { 2.0f, -3.0f }, { 2.75f, 0.0f }, { 3.5f, 2.0f },
                                                                { 5.0f, 5.0f }, { 6.5f, 7.0f }, { 8.0f, 9.0f }, { 10.0f, 10.0f } };
static float interpMarks (float x, bool forward)
{
    const auto& m = outputMarks;
    for (size_t i = 1; i < m.size(); ++i)
    {
        const float a0 = forward ? m[i - 1].first : m[i - 1].second, a1 = forward ? m[i].first : m[i].second;
        const float b0 = forward ? m[i - 1].second : m[i - 1].first, b1 = forward ? m[i].second : m[i].first;
        if (x <= a1 || i + 1 == m.size())
            return b0 + (b1 - b0) * juce::jlimit (0.0f, 1.0f, (x - a0) / (a1 - a0));
    }
    return x;
}
static juce::NormalisableRange<float> outputRange()
{
    return { -6.0f, 10.0f,
             [] (float, float, float n) { return interpMarks (n * 10.0f, true); },
             [] (float, float, float v) { return interpMarks (v, false) / 10.0f; },
             [] (float, float, float v) { return juce::jlimit (-6.0f, 10.0f, v); } };
}

static APVTS::ParameterLayout makeLayout()
{
    APVTS::ParameterLayout layout;
    auto dial = [] (float def) { return juce::NormalisableRange<float> (0.0f, 10.0f, 0.0f); };

    for (int c = 0; c < 2; ++c)
    {
        const auto n = juce::String (c + 1);
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> ("ch" + n, "Channel " + n, " | ");
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "output"), 1 }, "Output " + n,
                                                                      outputRange(), 0.0f,
                                                                      juce::AudioParameterFloatAttributes().withLabel ("dB")));
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "ratio"), 1 }, "Ratio " + n, dial (4), 4.0f));
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "threshold"), 1 }, "Threshold " + n, dial (0), 0.0f));
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "attack"), 1 }, "Attack " + n, dial (3), 3.0f));
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "release"), 1 }, "Release " + n, dial (4), 4.0f));
        group->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::ch (c, "preset"), 1 }, "Preset Att/Rel " + n,
                                                                       juce::StringArray { "1", "2", "3", "4", "5", "6" }, 0));
        group->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::ch (c, "mode"), 1 }, "Att/Rel Mode " + n,
                                                                       juce::StringArray { "Manual", "Preset" }, 0));
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "limiter"), 1 }, "Limiter Threshold " + n, dial (0), 0.0f));
        group->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::ch (c, "lim_on"), 1 }, "Limiter On " + n, false));
        layout.add (std::move (group));
    }

    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::power, 1 }, "Power (Bypass)", true));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::link, 1 }, "Stereo Link", true));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::cal, 1 }, "0 dBu Level",
                                                             juce::NormalisableRange<float> (-24.0f, -6.0f, 1.0f), -18.0f,
                                                             juce::AudioParameterFloatAttributes().withLabel ("dBFS")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::colour, 1 }, "Tube Colour",
                                                              juce::StringArray { "Modelled", "NAM Capture", "Clean" }, 0));

    // Extras on the top bar
    auto db = juce::AudioParameterFloatAttributes().withLabel ("dB");
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::inTrim, 1 }, "Input Trim",
                                                             juce::NormalisableRange<float> (-18.0f, 18.0f, 0.1f), 0.0f, db));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::outTrim, 1 }, "Output Trim",
                                                             juce::NormalisableRange<float> (-18.0f, 18.0f, 0.1f), 0.0f, db));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::mix, 1 }, "Mix",
                                                             juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f,
                                                             juce::AudioParameterFloatAttributes().withLabel ("%")));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::thd, 1 }, "THD",
                                                             juce::NormalisableRange<float> (0.0f, 200.0f, 1.0f), 100.0f,
                                                             juce::AudioParameterFloatAttributes().withLabel ("%")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::stereo, 1 }, "Stereo Mode",
                                                              juce::StringArray { "L/R", "M/S" }, 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::scHpf, 1 }, "Side Chain HPF",
                                                              juce::StringArray { "Off", "60 Hz", "100 Hz", "150 Hz", "250 Hz" }, 0));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::scKey, 1 }, "External Key", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::match, 1 }, "Match Bypass Level", false));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::autoGain, 1 }, "Auto Makeup", false));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::quality, 1 }, "Quality",
                                                              juce::StringArray { "2x", "4x", "Auto" }, 2));
    return layout;
}

static const char* const channelParams[] = { "output", "ratio", "threshold", "attack", "release", "preset", "mode", "limiter", "lim_on" };
static const char* const globalParams[] = { ParamIds::power, ParamIds::cal, ParamIds::colour, ParamIds::inTrim, ParamIds::outTrim,
                                            ParamIds::mix, ParamIds::thd, ParamIds::stereo, ParamIds::scHpf, ParamIds::scKey, ParamIds::match,
                                            ParamIds::quality, ParamIds::autoGain, ParamIds::link };

// Dial values: 0 = fully anticlockwise, 5 = straight up, 10 = fully clockwise.
static const std::vector<FactoryPreset>& factoryPresets()
{
    auto both = [] (std::vector<std::pair<juce::String, float>> v)
    {
        std::vector<std::pair<juce::String, float>> out;
        for (auto& [k, x] : v)
        {
            if (k.startsWith ("c_"))
            {
                out.push_back ({ "c1_" + k.substring (2), x });
                out.push_back ({ "c2_" + k.substring (2), x });
            }
            else
                out.push_back ({ k, x });
        }
        return out;
    };
    static const std::vector<FactoryPreset> list {
        { "Init (compressor off)", both ({}) },
        { "Vocal - smooth", both ({ { "c_threshold", 5.5f }, { "c_ratio", 3.0f }, { "c_attack", 4.0f }, { "c_release", 5.0f }, { "c_output", 2.0f } }) },
        { "Vocal - levelling (preset 5)", both ({ { "c_threshold", 6.0f }, { "c_ratio", 4.0f }, { "c_mode", 1.0f }, { "c_preset", 4.0f }, { "c_output", 3.0f } }) },
        { "Mix bus - glue", both ({ { "c_threshold", 4.0f }, { "c_ratio", 1.0f }, { "c_attack", 6.0f }, { "c_release", 3.5f }, { "c_output", 1.0f } }) },
        { "Mix bus - slow (preset 6)", both ({ { "c_threshold", 4.5f }, { "c_ratio", 1.5f }, { "c_mode", 1.0f }, { "c_preset", 5.0f }, { "c_output", 1.0f } }) },
        { "Drums - parallel smash", both ({ { "c_threshold", 9.0f }, { "c_ratio", 10.0f }, { "c_attack", 0.0f }, { "c_release", 2.0f },
                                             { "c_output", 8.0f }, { ParamIds::mix, 35.0f }, { ParamIds::thd, 140.0f } }) },
        { "Drums - room crush", both ({ { "c_threshold", 10.0f }, { "c_ratio", 10.0f }, { "c_attack", 1.0f }, { "c_release", 1.0f }, { "c_output", 9.0f } }) },
        { "Bass - control", both ({ { "c_threshold", 6.0f }, { "c_ratio", 5.0f }, { "c_attack", 3.0f }, { "c_release", 4.0f }, { "c_output", 2.0f } }) },
        { "Acoustic guitar - even", both ({ { "c_threshold", 5.0f }, { "c_ratio", 3.5f }, { "c_attack", 5.0f }, { "c_release", 4.0f },
                                              { "c_output", 2.0f }, { ParamIds::scHpf, 2.0f } }) },
        { "Peak catcher (limiter only)", both ({ { "c_limiter", 6.0f }, { "c_lim_on", 1.0f } }) },
        { "M/S - tame the sides", both ({ { ParamIds::stereo, 1.0f }, { ParamIds::link, 0.0f }, { "c2_threshold", 6.0f }, { "c2_ratio", 4.0f },
                                            { "c2_attack", 4.0f }, { "c2_release", 5.0f } }) },
    };
    return list;
}

Vca2bProcessor::Vca2bProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Side Chain", juce::AudioChannelSet::stereo(), false)),
      params (*this, &undoManager, "VCA2B", makeLayout())
{
    for (int c = 0; c < 2; ++c)
        for (auto* p : channelParams)
            params.addParameterListener (ParamIds::ch (c, p), this);
    for (auto* p : globalParams)
        params.addParameterListener (p, this);
    auto stages = vca2b::Stages::build (profile);
    for (auto& e : engines)
        e.setProfile (profile, stages);
}

Vca2bProcessor::~Vca2bProcessor()
{
    for (int c = 0; c < 2; ++c)
        for (auto* p : channelParams)
            params.removeParameterListener (ParamIds::ch (c, p), this);
    for (auto* p : globalParams)
        params.removeParameterListener (p, this);
}

bool Vca2bProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    if (in != out)
        return false;
    if (layouts.inputBuses.size() > 1)
    {
        const auto key = layouts.getChannelSet (true, 1);
        if (! key.isDisabled() && key != juce::AudioChannelSet::mono() && key != juce::AudioChannelSet::stereo())
            return false;
    }
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void Vca2bProcessor::parameterChanged (const juce::String& id, float value)
{
    // Nothing here writes other parameters (AU hosts and auval need every parameter to keep the value it was given).
    // Linked L/R (channel 1 sets both) is applied in pushSettings, and the editor mirrors the knobs on screen.
    if (id == ParamIds::colour)
        updateLatency();
    // settings that change the level make AUTO learn again (the output knob and trim are on top of it)
    if (! id.endsWith ("output") && id != ParamIds::outTrim && id != ParamIds::match && id != ParamIds::quality
 && id != ParamIds::power)
        relearn = true;
    settingsDirty = true;
}

void Vca2bProcessor::pushSettings()
{
    settingsDirty = false;
    auto get = [this] (const juce::String& id) { return params.getRawParameterValue (id)->load(); };
    // Linked in L/R mode, channel 1's knobs set both sides (like the hardware's link). Channel 2's own
    // knobs only count when unlinked or in M/S.
    const bool shared = get (ParamIds::link) > 0.5f && get (ParamIds::stereo) < 0.5f;
    for (int ch = 0; ch < 2; ++ch)
    {
        const int c = shared ? 0 : ch;
        vca2b::ChannelSettings s;
        s.outputDb = get (ParamIds::ch (c, "output"));
        s.ratioDial = get (ParamIds::ch (c, "ratio"));
        s.thresholdDial = get (ParamIds::ch (c, "threshold"));
        s.attackDial = get (ParamIds::ch (c, "attack"));
        s.releaseDial = get (ParamIds::ch (c, "release"));
        s.preset = (int) get (ParamIds::ch (c, "preset"));
        s.usePreset = get (ParamIds::ch (c, "mode")) > 0.5f;
        s.limiterDial = get (ParamIds::ch (c, "lim_on")) > 0.5f ? get (ParamIds::ch (c, "limiter")) : 0.0f;   // dial 0 = off
        s.link = get (ParamIds::link) > 0.5f ? 1 : 0;
        bypassed[(size_t) ch] = false;   // the power switch is the bypass
        s.bypass = false;   // bypass is done outside the engine as a true, latency-matched bypass
        static constexpr float hpf[] = { 0.0f, 60.0f, 100.0f, 150.0f, 250.0f };
        s.sidechainHpfHz = hpf[juce::jlimit (0, 4, (int) get (ParamIds::scHpf))];
        for (auto& e : engines)
            e.setSettings (ch, s);
    }
    for (auto& e : engines)
    {
        e.setLimiterPostGain (get (ParamIds::autoGain) > 0.5f ? autoGainNow : 1.0f);
        e.setDbuAtZeroDbfs (-get (ParamIds::cal));
        e.setColourAmount (get (ParamIds::thd) / 100.0f);
    }
}

void Vca2bProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    hostRate = sampleRate;
    maxBlock = std::max (1, samplesPerBlock);
    for (int k = 0; k < 2; ++k)
    {
        // integer latency so the 2x path can be padded to the 4x path exactly
        oversampling[(size_t) k] = std::make_unique<juce::dsp::Oversampling<float>> (2, (size_t) k + 1,
            juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
        oversampling[(size_t) k]->initProcessing ((size_t) maxBlock);
        keyOversampling[(size_t) k] = std::make_unique<juce::dsp::Oversampling<float>> (2, (size_t) k + 1,
            juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
        keyOversampling[(size_t) k]->initProcessing ((size_t) maxBlock);
        engines[(size_t) k].prepare (sampleRate * (k == 0 ? 2.0 : 4.0));
    }
    padSamples = std::max (0, (int) std::lround (oversampling[1]->getLatencyInSamples() - oversampling[0]->getLatencyInSamples()));
    wetPad.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    wetPad.setMaximumDelayInSamples (std::max (1, padSamples + 1));
    wetPad.setDelay ((float) padSamples);
    wetPad.reset();
    activeOs = -1;
    for (auto& n : nam)
        n.prepare (sampleRate, maxBlock);
    dryBuffer.setSize (2, maxBlock);
    keyBuffer.setSize (2, maxBlock);
    dryDelay.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });
    dryDelay.setMaximumDelayInSamples (16384);
    dryDelay.reset();
    msDry = msWet = 1.0e-6;
    matchGain = 1.0f;
    {
        auto hp = juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, 60.0, 0.5);
        auto shelf = juce::dsp::IIR::Coefficients<float>::makeHighShelf (sampleRate, 1500.0, 0.7071, 1.585f);
        for (size_t k = 0; k < kFilters.size(); ++k)
        {
            kFilters[k].coefficients = (k % 2 == 0) ? hp : shelf;
            kFilters[k].reset();
        }
        relearn = true;
        autoGainNow = 1.0f;
    }
    settingsDirty = true;
    updateLatency();
}

void Vca2bProcessor::updateLatency()
{
    const bool namOn = (int) *params.getRawParameterValue (ParamIds::colour) == 1 && nam[0].isLoaded();
    const float os = oversampling[1] != nullptr ? oversampling[1]->getLatencyInSamples() : 0.0f;
    const int latency = (int) std::lround (os) + (namOn ? nam[0].getLatencySamples() : 0);
    dryDelay.setDelay ((float) latency);
    setLatencySamples (latency);
}

void Vca2bProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    auto main = getBusBuffer (buffer, false, 0);
    const int numCh = std::min ({ main.getNumChannels(), 2, buffer.getNumChannels() });
    activeChannels = numCh;
    if (oversampling[0] == nullptr || numCh == 0)
        return;

    auto get = [this] (const char* id) { return params.getRawParameterValue (id)->load(); };
    Frame f;
    f.power = get (ParamIds::power) > 0.5f;
    f.colour = (int) get (ParamIds::colour);
    f.dbuAt0 = -get (ParamIds::cal);
    f.inGain = juce::Decibels::decibelsToGain (get (ParamIds::inTrim));
    f.outGain = juce::Decibels::decibelsToGain (get (ParamIds::outTrim));
    f.mix = get (ParamIds::mix) / 100.0f;
    f.ms = numCh == 2 && get (ParamIds::stereo) > 0.5f;
    f.match = get (ParamIds::match) > 0.5f;
    f.autoGain = get (ParamIds::autoGain) > 0.5f;
    const int q = (int) get (ParamIds::quality);
    f.os = q == 1 || (q == 2 && isNonRealtime()) ? 1 : 0;

    juce::AudioBuffer<float> key;
    int numKey = 0;
    if (getBusCount (true) > 1 && getBus (true, 1)->isEnabled()
        && getChannelIndexInProcessBlockBuffer (true, 1, 0) + getBus (true, 1)->getNumberOfChannels() <= buffer.getNumChannels())
    {
        key = getBusBuffer (buffer, true, 1);
        numKey = std::min (key.getNumChannels(), 2);
    }
    keyConnected = numKey > 0;
    f.useKey = numKey > 0 && get (ParamIds::scKey) > 0.5f;

    if (settingsDirty)
        pushSettings();
    if (f.os != activeOs)
    {
        engines[(size_t) f.os].reset();
        oversampling[(size_t) f.os]->reset();
        keyOversampling[(size_t) f.os]->reset();
        activeOs = f.os;
    }

    // Hosts may hand over bigger blocks than announced; the oversamplers are sized for maxBlock.
    for (int start = 0; start < main.getNumSamples(); start += maxBlock)
    {
        const int n = std::min (maxBlock, main.getNumSamples() - start);
        float* chans[2] = { main.getWritePointer (0, start), numCh > 1 ? main.getWritePointer (1, start) : nullptr };
        const float* keys[2] = { numKey > 0 ? key.getReadPointer (0, start) : nullptr,
                                 numKey > 1 ? key.getReadPointer (1, start) : nullptr };
        processChunk (chans, keys, numKey, numCh, n, f);
    }

    const auto& e = engines[(size_t) activeOs];
    for (int c = 0; c < 2; ++c)
    {
        const bool out = c >= numCh || ! f.power || bypassed[(size_t) c];
        meterGr[(size_t) c] = out ? 0.0f : e.getGainReductionDb (c);
        meterLim[(size_t) c] = ! out && e.isLimiting (c);
    }
}

void Vca2bProcessor::processChunk (float* const* chans, const float* const* key, int numKey, int numCh, int n, const Frame& f)
{
    for (int c = 0; c < numCh; ++c)
    {
        dryBuffer.copyFrom (c, 0, chans[c], n);
        const auto range = juce::FloatVectorOperations::findMinAndMax (chans[c], n);
        meterIn[(size_t) c] = std::max (meterIn[(size_t) c].load(), std::max (range.getEnd(), -range.getStart()));
    }

    // Input trim (ramped), then L/R to M/S: channel 1 compresses the mid, channel 2 the side.
    const float g0 = inGainNow, g1 = f.inGain;
    for (int c = 0; c < numCh; ++c)
        for (int i = 0; i < n; ++i)
            chans[c][i] *= g0 + (g1 - g0) * (float) (i + 1) / (float) n;
    inGainNow = g1;
    auto toMs = [n] (float* l, float* r)
    {
        for (int i = 0; i < n; ++i)
        {
            const float m = 0.5f * (l[i] + r[i]), s = 0.5f * (l[i] - r[i]);
            l[i] = m; r[i] = s;
        }
    };
    auto fromMs = [n] (float* m, float* s)
    {
        for (int i = 0; i < n; ++i)
        {
            const float l = m[i] + s[i], r = m[i] - s[i];
            m[i] = l; s[i] = r;
        }
    };
    if (f.ms)
        toMs (chans[0], chans[1]);

    float* keyChans[2] = { nullptr, nullptr };
    if (f.useKey)
    {
        for (int c = 0; c < numCh; ++c)
            keyBuffer.copyFrom (c, 0, key[std::min (c, numKey - 1)], n);
        keyChans[0] = keyBuffer.getWritePointer (0);
        keyChans[1] = numCh > 1 ? keyBuffer.getWritePointer (1) : nullptr;
        if (f.ms)
            toMs (keyChans[0], keyChans[1]);
    }

    bool processed = false;
    {
        const juce::ScopedTryLock tl (profileLock);
        if (tl.isLocked())
        {
            if (f.colour == 1)
            {
                if (numCh > 1 && nam[1].isLoaded())
                {
                    nam[0].process (chans, 1, n, f.dbuAt0);
                    nam[1].process (chans + 1, 1, n, f.dbuAt0);
                }
                else
                    nam[0].process (chans, numCh, n, f.dbuAt0);
            }
            auto& e = engines[(size_t) f.os];
            e.setTubeColour (f.colour == 0);

            juce::dsp::AudioBlock<float> block (chans, (size_t) numCh, (size_t) n);
            auto up = oversampling[(size_t) f.os]->processSamplesUp (block);
            float* upChans[2] = { up.getChannelPointer (0), numCh > 1 ? up.getChannelPointer (1) : nullptr };
            const float* upKey[2] = { nullptr, nullptr };
            if (f.useKey)
            {
                juce::dsp::AudioBlock<float> kb (keyChans, (size_t) numCh, (size_t) n);
                auto ku = keyOversampling[(size_t) f.os]->processSamplesUp (kb);
                upKey[0] = ku.getChannelPointer (0);
                upKey[1] = numCh > 1 ? ku.getChannelPointer (1) : nullptr;
            }
            e.process (upChans, numCh, (int) up.getNumSamples(), f.useKey ? upKey : nullptr);
            oversampling[(size_t) f.os]->processSamplesDown (block);
            processed = true;
        }
    }

    // The 2x path is padded to the 4x path's latency (the reported one).
    if (f.os == 0 && padSamples > 0)
        for (int c = 0; c < numCh; ++c)
            for (int i = 0; i < n; ++i)
            {
                wetPad.pushSample (c, chans[c][i]);
                chans[c][i] = wetPad.popSample (c);
            }

    if (f.ms)
        fromMs (chans[0], chans[1]);

    // Auto makeup, learn then hold: after a setting changes it listens to about 3 s of programme
    // (K-weighted loudness, in against out, quiet passages ignored), sets one makeup gain and then
    // leaves it alone. It never rides the level, so the only compression is the compressor's.
    {
        if (relearn.exchange (false))
        {
            loudIn = loudWet = 0.0;
            learnDone = 0;
        }
        const int settle = (int) (0.4 * hostRate), window = (int) (3.0 * hostRate);
        float a0 = autoGainNow, a1 = autoGainNow;
        if (! f.autoGain)
            a1 = 1.0f;
        else if (processed && learnDone < settle + window)
        {
            for (int i = 0; i < n; ++i)
            {
                double ei = 0.0, ew = 0.0;
                for (int c = 0; c < numCh; ++c)
                {
                    const auto cs = (size_t) c * 2;
                    const float x = kFilters[cs + 1].processSample (kFilters[cs].processSample (dryBuffer.getSample (c, i)));
                    const float y = kFilters[4 + cs + 1].processSample (kFilters[4 + cs].processSample (chans[c][i]));
                    ei += (double) x * x;
                    ew += (double) y * y;
                }
                if (ei > 1.0e-7)   // about -70 dBFS: only count real programme
                {
                    if (learnDone >= settle) { loudIn += ei; loudWet += ew; }
                    ++learnDone;
                }
            }
            if (learnDone > settle + (int) (0.5 * hostRate) && loudWet > 0.0)
            {
                const float want = juce::jlimit (0.0625f, 16.0f, (float) std::sqrt (loudIn / loudWet));   // +/-24 dB
                a1 = autoGainNow + 0.2f * (want - autoGainNow);   // glide while learning
                if (learnDone >= settle + window)
                    a1 = want;                                    // then lock
            }
        }
        for (int c = 0; c < numCh; ++c)
            for (int i = 0; i < n; ++i)
                chans[c][i] *= a0 + (a1 - a0) * (float) (i + 1) / (float) n;
        autoGainNow = a1;
        autoGainDb = juce::Decibels::gainToDecibels (a1);
        for (auto& e : engines)
            e.setLimiterPostGain (a1);   // the limiter watches the level after the makeup
    }

    // Output trim, mix with the (latency matched) dry input, then the true bypass. With MATCH on,
    // the bypassed signal is brought to the processed loudness so A/B compares tone, not level.
    const float o0 = outGainNow, o1 = f.outGain, m0 = mixNow, m1 = f.mix;
    outGainNow = o1; mixNow = m1;
    const float step = (float) (1.0 / (0.01 * hostRate));
    const double a = 1.0 - std::exp (-1.0 / (1.5 * hostRate));
    double sumD = msDry, sumW = msWet;
    for (int c = 0; c < numCh; ++c)
    {
        const auto cu = (size_t) c;
        const float target = (! f.power || bypassed[cu]) ? 1.0f : 0.0f;
        const float* dry = dryBuffer.getReadPointer (c);
        float* out = chans[c];
        float peak = 0.0f;
        double d2 = sumD, w2 = sumW;
        for (int i = 0; i < n; ++i)
        {
            const float t = (float) (i + 1) / (float) n;
            dryDelay.pushSample (c, dry[i]);
            const float d = dryDelay.popSample (c);
            if (bypassMix[cu] != target)
                bypassMix[cu] = target > bypassMix[cu] ? std::min (target, bypassMix[cu] + step) : std::max (target, bypassMix[cu] - step);
            const float wet = processed ? out[i] * (o0 + (o1 - o0) * t) : d;
            const float mixed = d + (m0 + (m1 - m0) * t) * (wet - d);
            d2 += a * ((double) d * d - d2);
            w2 += a * ((double) mixed * mixed - w2);
            const float bypassedOut = f.match ? d * matchGain : d;
            out[i] = mixed + bypassMix[cu] * (bypassedOut - mixed);
            peak = std::max (peak, std::abs (out[i]));
        }
        if (c == 0) { sumD = d2; sumW = w2; }
        else { sumD = 0.5 * (sumD + d2); sumW = 0.5 * (sumW + w2); }
        meterOut[cu] = std::max (meterOut[cu].load(), peak);
    }
    msDry = sumD; msWet = sumW;
    // only learn the match while something is playing, and change it slowly
    if (msDry > 1.0e-7)
    {
        const float want = juce::jlimit (0.06f, 16.0f, (float) std::sqrt (msWet / msDry));
        matchGain += 0.05f * (want - matchGain);
    }
}

void Vca2bProcessor::resetToDefaults()
{
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            if (rp->getParameterID() != ParamIds::cal && rp->getParameterID() != ParamIds::colour
                && rp->getParameterID() != ParamIds::quality && rp->getParameterID() != ParamIds::power)
                rp->setValueNotifyingHost (rp->getDefaultValue());
}

int Vca2bProcessor::getNumPrograms() { return (int) factoryPresets().size(); }

const juce::String Vca2bProcessor::getProgramName (int i)
{
    const auto& l = factoryPresets();
    return juce::isPositiveAndBelow (i, (int) l.size()) ? juce::String (l[(size_t) i].name) : juce::String();
}

void Vca2bProcessor::setCurrentProgram (int i)
{
    const auto& l = factoryPresets();
    if (! juce::isPositiveAndBelow (i, (int) l.size()))
        return;
    currentProgram = i;
    undoManager.beginNewTransaction ("Preset");
    resetToDefaults();
    for (auto& [id, v] : l[(size_t) i].values)
        if (auto* p = params.getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 (v));
}

juce::ValueTree Vca2bProcessor::knobState()
{
    auto st = params.copyState();
    st.removeProperty ("profile", nullptr);
    st.removeProperty ("namFile", nullptr);
    st.removeProperty ("namFile2", nullptr);
    for (int i = st.getNumChildren(); --i >= 0;)
        if (! st.getChild (i).hasType ("PARAM"))
            st.removeChild (i, nullptr);
    return st;
}

static void applyKnobs (juce::AudioProcessorValueTreeState& params, const juce::ValueTree& st)
{
    // only the knobs: calibration, colour and quality are this studio's setup, not part of a sound
    for (const auto& child : st)
    {
        const auto id = child.getProperty ("id").toString();
        if (id == ParamIds::cal || id == ParamIds::colour || id == ParamIds::quality)
            continue;
        if (auto* p = params.getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) child.getProperty ("value")));
    }
}

void Vca2bProcessor::selectSlot (int s)
{
    s = juce::jlimit (0, 1, s);
    if (s == slot)
        return;
    undoManager.beginNewTransaction ("A/B");
    slots[(size_t) slot] = knobState();
    slot = s;
    if (slots[(size_t) s].isValid())
        applyKnobs (params, slots[(size_t) s]);
}

void Vca2bProcessor::copySlotToOther()
{
    slots[(size_t) (1 - slot)] = knobState();
}

juce::File Vca2bProcessor::presetFolder()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Tube-Tone VCA-2B Presets");
}

bool Vca2bProcessor::savePreset (const juce::File& f)
{
    auto st = knobState();
    st.setProperty ("preset", f.getFileNameWithoutExtension(), nullptr);
    if (auto xml = st.createXml())
    {
        f.getParentDirectory().createDirectory();
        return xml->writeTo (f);
    }
    return false;
}

bool Vca2bProcessor::loadPreset (const juce::File& f)
{
    auto xml = juce::XmlDocument::parse (f);
    if (xml == nullptr || ! xml->hasTagName (params.state.getType()))
        return false;
    undoManager.beginNewTransaction ("Preset");
    applyKnobs (params, juce::ValueTree::fromXml (*xml));
    return true;
}

bool Vca2bProcessor::loadProfile (const juce::String& json, juce::String& error)
{
    vca2b::Profile p;
    if (json.isNotEmpty())
    {
        std::string err;
        if (! p.fromJson (json.toStdString(), &err))
        {
            error = err;
            return false;
        }
    }
    // Solve the tube stages here, outside the lock, so the audio thread never waits for it.
    auto stages = vca2b::Stages::build (p);
    {
        const juce::ScopedLock sl (profileLock);
        profile = p;
        profileJson = json;
        for (auto& e : engines)
            e.setProfile (p, stages);
    }
    if (onProfileChanged)
        onProfileChanged();
    return true;
}

juce::String Vca2bProcessor::getProfileName() const
{
    return profileJson.isEmpty() ? juce::String ("Manual defaults") : juce::String (profile.name);
}

bool Vca2bProcessor::loadNamFile (const juce::File& f, juce::String& error, int channel)
{
    channel = juce::jlimit (0, 1, channel);
    if (channel == 1 && ! nam[0].isLoaded())
    {
        error = "Load channel 1's capture first.";
        return false;
    }
    NamStage trial;
    if (! trial.load (f, hostRate, maxBlock, error))
        return false;
    // both channels must have the same delay, so their captures need the same sample rate
    const auto& other = nam[(size_t) (1 - channel)];
    if (other.isLoaded() && trial.getLatencySamples() != other.getLatencySamples())
    {
        error = "This capture was made at a different sample rate from the other channel's. Capture both at the same rate.";
        return false;
    }
    if (! nam[(size_t) channel].load (f, hostRate, maxBlock, error))
        return false;
    namFile[(size_t) channel] = f;
    if (auto* p = params.getParameter (ParamIds::colour))
        p->setValueNotifyingHost (p->convertTo0to1 (1.0f));
    updateLatency();
    return true;
}

void Vca2bProcessor::clearNam (int channel)
{
    channel = juce::jlimit (0, 1, channel);
    nam[(size_t) channel].clear();
    namFile[(size_t) channel] = juce::File();
    if (channel == 0)   // channel 2's capture can't stand alone
    {
        nam[1].clear();
        namFile[1] = juce::File();
    }
    updateLatency();
}

void Vca2bProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = params.copyState();
    state.setProperty ("profile", profileJson, nullptr);
    state.setProperty ("namFile", namFile[0].getFullPathName(), nullptr);
    state.setProperty ("namFile2", namFile[1].getFullPathName(), nullptr);
    state.setProperty ("slot", slot, nullptr);
    for (int i = 0; i < 2; ++i)
        if (slots[(size_t) i].isValid() && i != slot)
        {
            auto copy = slots[(size_t) i].createCopy();
            juce::ValueTree holder ("SLOT");
            holder.setProperty ("index", i, nullptr);
            holder.addChild (copy, -1, nullptr);
            state.addChild (holder, -1, nullptr);
        }
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void Vca2bProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (params.state.getType()))
        return;
    auto state = juce::ValueTree::fromXml (*xml);
    juce::String err;
    loadProfile (state.getProperty ("profile").toString(), err);
    for (int c = 0; c < 2; ++c)
    {
        const juce::File f (state.getProperty (c == 0 ? "namFile" : "namFile2").toString());
        if (f.existsAsFile() && nam[(size_t) c].load (f, hostRate, maxBlock, err))
            namFile[(size_t) c] = f;
        else
        {
            nam[(size_t) c].clear();
            namFile[(size_t) c] = juce::File();
        }
    }
    slot = juce::jlimit (0, 1, (int) state.getProperty ("slot", 0));
    slots = {};
    for (int i = state.getNumChildren(); --i >= 0;)
        if (state.getChild (i).hasType ("SLOT"))
        {
            const auto holder = state.getChild (i);
            const int idx = juce::jlimit (0, 1, (int) holder.getProperty ("index", 0));
            if (holder.getNumChildren() > 0)
                slots[(size_t) idx] = holder.getChild (0).createCopy();
            state.removeChild (i, nullptr);
        }
    params.replaceState (state);
    undoManager.clearUndoHistory();
    settingsDirty = true;
    updateLatency();
}

juce::AudioProcessorEditor* Vca2bProcessor::createEditor() { return new Vca2bEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Vca2bProcessor(); }
