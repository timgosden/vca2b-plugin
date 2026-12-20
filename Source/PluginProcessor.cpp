#include "PluginProcessor.h"
#include "PluginEditor.h"

using APVTS = juce::AudioProcessorValueTreeState;

static APVTS::ParameterLayout makeLayout()
{
    APVTS::ParameterLayout layout;
    auto dial = [] (float def) { return juce::NormalisableRange<float> (0.0f, 10.0f, 0.0f); };

    for (int c = 0; c < 2; ++c)
    {
        const auto n = juce::String (c + 1);
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> ("ch" + n, "Channel " + n, " | ");
        group->addChild (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::ch (c, "output"), 1 }, "Output " + n,
                                                                      juce::NormalisableRange<float> (-6.0f, 10.0f, 0.0f), 0.0f,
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
        group->addChild (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::ch (c, "link"), 1 }, "Link " + n,
                                                                       juce::StringArray { "Off", "Link 1", "Link 2" }, 1));
        group->addChild (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::ch (c, "bypass"), 1 }, "Bypass " + n, false));
        layout.add (std::move (group));
    }

    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::power, 1 }, "Power", true));
    layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ParamIds::cal, 1 }, "0 dBu Level",
                                                             juce::NormalisableRange<float> (-24.0f, -6.0f, 1.0f), -18.0f,
                                                             juce::AudioParameterFloatAttributes().withLabel ("dBFS")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { ParamIds::colour, 1 }, "Tube Colour",
                                                              juce::StringArray { "Modelled", "NAM Capture", "Clean" }, 0));
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ParamIds::follow, 1 }, "Ch 2 Follows Ch 1", false));
    return layout;
}

static const char* const channelParams[] = { "output", "ratio", "threshold", "attack", "release", "preset", "mode", "limiter", "link", "bypass" };

Vca2bProcessor::Vca2bProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      params (*this, nullptr, "VCA2B", makeLayout())
{
    for (int c = 0; c < 2; ++c)
        for (auto* p : channelParams)
            params.addParameterListener (ParamIds::ch (c, p), this);
    for (auto* p : { ParamIds::power, ParamIds::cal, ParamIds::colour, ParamIds::follow })
        params.addParameterListener (p, this);
    engine.setProfile (profile);
}

Vca2bProcessor::~Vca2bProcessor()
{
    for (int c = 0; c < 2; ++c)
        for (auto* p : channelParams)
            params.removeParameterListener (ParamIds::ch (c, p), this);
    for (auto* p : { ParamIds::power, ParamIds::cal, ParamIds::colour, ParamIds::follow })
        params.removeParameterListener (p, this);
}

bool Vca2bProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    if (in != out)
        return false;
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void Vca2bProcessor::parameterChanged (const juce::String& id, float value)
{
    // "Ch 2 follows Ch 1": copy channel 1 moves onto channel 2's knobs so the panel shows it.
    if (! followingNow && id.startsWith ("c1_") && *params.getRawParameterValue (ParamIds::follow) > 0.5f
        && ! id.endsWith ("bypass"))
    {
        const juce::ScopedValueSetter<bool> svs (followingNow, true);
        if (auto* p = params.getParameter ("c2_" + id.substring (3)))
            p->setValueNotifyingHost (p->convertTo0to1 (value));
    }
    if (id == ParamIds::colour)
        updateLatency();
    if (id == ParamIds::follow && value > 0.5f && ! followingNow)
    {
        const juce::ScopedValueSetter<bool> svs (followingNow, true);
        for (auto* name : channelParams)
            if (juce::String (name) != "bypass")
                if (auto* src = params.getParameter (ParamIds::ch (0, name)))
                    if (auto* dst = params.getParameter (ParamIds::ch (1, name)))
                        dst->setValueNotifyingHost (src->getValue());
    }
    settingsDirty = true;
}

void Vca2bProcessor::pushSettings()
{
    settingsDirty = false;
    auto get = [this] (const juce::String& id) { return params.getRawParameterValue (id)->load(); };
    for (int c = 0; c < 2; ++c)
    {
        vca2b::ChannelSettings s;
        s.outputDb = get (ParamIds::ch (c, "output"));
        s.ratioDial = get (ParamIds::ch (c, "ratio"));
        s.thresholdDial = get (ParamIds::ch (c, "threshold"));
        s.attackDial = get (ParamIds::ch (c, "attack"));
        s.releaseDial = get (ParamIds::ch (c, "release"));
        s.preset = (int) get (ParamIds::ch (c, "preset"));
        s.usePreset = get (ParamIds::ch (c, "mode")) > 0.5f;
        s.limiterDial = get (ParamIds::ch (c, "limiter"));
        s.link = (int) get (ParamIds::ch (c, "link"));
        bypassed[(size_t) c] = get (ParamIds::ch (c, "bypass")) > 0.5f;
        s.bypass = false;   // bypass is done outside the engine as a true, latency-matched bypass
        engine.setSettings (c, s);
    }
    engine.setDbuAtZeroDbfs (-get (ParamIds::cal));
}

void Vca2bProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    hostRate = sampleRate;
    maxBlock = samplesPerBlock;
    oversampling = std::make_unique<juce::dsp::Oversampling<float>> (2, 1, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
    oversampling->initProcessing ((size_t) samplesPerBlock);
    engine.prepare (sampleRate * 2.0);
    nam.prepare (sampleRate, samplesPerBlock);
    dryBuffer.setSize (2, samplesPerBlock);
    dryDelay.prepare ({ sampleRate, (juce::uint32) samplesPerBlock, 2 });
    dryDelay.setMaximumDelayInSamples (16384);
    dryDelay.reset();
    settingsDirty = true;
    updateLatency();
}

void Vca2bProcessor::updateLatency()
{
    const bool namOn = (int) *params.getRawParameterValue (ParamIds::colour) == 1 && nam.isLoaded();
    const float os = oversampling != nullptr ? oversampling->getLatencyInSamples() : 0.0f;
    const int latency = (int) std::lround (os) + (namOn ? nam.getLatencySamples() : 0);
    dryDelay.setDelay ((float) latency);
    setLatencySamples (latency);
}

void Vca2bProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numCh = std::min (buffer.getNumChannels(), 2);
    activeChannels = numCh;
    if (oversampling == nullptr || numCh == 0)
        return;

    const bool power = *params.getRawParameterValue (ParamIds::power) > 0.5f;
    const int colour = (int) *params.getRawParameterValue (ParamIds::colour);
    const float dbuAt0 = -params.getRawParameterValue (ParamIds::cal)->load();

    if (settingsDirty)
        pushSettings();

    // Hosts may hand over bigger blocks than announced; the oversampler is sized for maxBlock.
    for (int start = 0; start < buffer.getNumSamples(); start += maxBlock)
    {
        const int n = std::min (maxBlock, buffer.getNumSamples() - start);
        float* chans[2] = { buffer.getWritePointer (0, start), numCh > 1 ? buffer.getWritePointer (1, start) : nullptr };
        processChunk (chans, numCh, n, power, colour, dbuAt0);
    }

    for (int c = 0; c < 2; ++c)
    {
        const bool out = c >= numCh || ! power || bypassed[(size_t) c];
        meterGr[(size_t) c] = out ? 0.0f : engine.getGainReductionDb (c);
        meterLim[(size_t) c] = ! out && engine.isLimiting (c);
    }
}

void Vca2bProcessor::processChunk (float* const* chans, int numCh, int n, bool power, int colour, float dbuAt0)
{
    for (int c = 0; c < numCh; ++c)
        dryBuffer.copyFrom (c, 0, chans[c], n);

    bool processed = false;
    {
        const juce::ScopedTryLock tl (profileLock);
        if (tl.isLocked())
        {
            if (colour == 1)
                nam.process (chans, numCh, n, dbuAt0);
            engine.setTubeColour (colour == 0);

            juce::dsp::AudioBlock<float> block (chans, (size_t) numCh, (size_t) n);
            auto up = oversampling->processSamplesUp (block);
            float* upChans[2] = { up.getChannelPointer (0), numCh > 1 ? up.getChannelPointer (1) : nullptr };
            engine.process (upChans, numCh, (int) up.getNumSamples());
            oversampling->processSamplesDown (block);
            processed = true;
        }
    }

    // True bypass (per channel, and the power switch): the untouched input, delayed by the reported
    // latency so switching never shifts timing, crossfaded over 10 ms like the unit's clickless relay.
    const float step = (float) (1.0 / (0.01 * hostRate));
    for (int c = 0; c < numCh; ++c)
    {
        const auto cu = (size_t) c;
        const float target = (! power || bypassed[cu]) ? 1.0f : 0.0f;
        const float* dry = dryBuffer.getReadPointer (c);
        float* out = chans[c];
        for (int i = 0; i < n; ++i)
        {
            dryDelay.pushSample (c, dry[i]);
            const float d = dryDelay.popSample (c);
            if (bypassMix[cu] != target)
                bypassMix[cu] = target > bypassMix[cu] ? std::min (target, bypassMix[cu] + step) : std::max (target, bypassMix[cu] - step);
            const float wet = processed ? out[i] : d;
            out[i] = wet + bypassMix[cu] * (d - wet);
        }
    }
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
        engine.setProfile (p, std::move (stages));
    }
    if (onProfileChanged)
        onProfileChanged();
    return true;
}

juce::String Vca2bProcessor::getProfileName() const
{
    return profileJson.isEmpty() ? juce::String ("Manual defaults") : juce::String (profile.name);
}

bool Vca2bProcessor::loadNamFile (const juce::File& f, juce::String& error)
{
    if (! nam.load (f, hostRate, maxBlock, error))
        return false;
    namFile = f;
    if (auto* p = params.getParameter (ParamIds::colour))
        p->setValueNotifyingHost (p->convertTo0to1 (1.0f));
    updateLatency();
    return true;
}

void Vca2bProcessor::clearNam()
{
    nam.clear();
    namFile = juce::File();
    updateLatency();
}

void Vca2bProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = params.copyState();
    state.setProperty ("profile", profileJson, nullptr);
    state.setProperty ("namFile", namFile.getFullPathName(), nullptr);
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
    const juce::File f (state.getProperty ("namFile").toString());
    if (f.existsAsFile())
    {
        if (nam.load (f, hostRate, maxBlock, err))
            namFile = f;
    }
    params.replaceState (state);
    settingsDirty = true;
    updateLatency();
}

juce::AudioProcessorEditor* Vca2bProcessor::createEditor() { return new Vca2bEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Vca2bProcessor(); }
