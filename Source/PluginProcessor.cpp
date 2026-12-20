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
        s.bypass = get (ParamIds::ch (c, "bypass")) > 0.5f;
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
    settingsDirty = true;
    updateLatency();
}

void Vca2bProcessor::updateLatency()
{
    const bool namOn = (int) *params.getRawParameterValue (ParamIds::colour) == 1 && nam.isLoaded();
    const float os = oversampling != nullptr ? oversampling->getLatencyInSamples() : 0.0f;
    setLatencySamples ((int) std::lround (os) + (namOn ? nam.getLatencySamples() : 0));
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

    if (! power)
    {
        for (int c = 0; c < 2; ++c) { meterGr[(size_t) c] = 0.0f; meterLim[(size_t) c] = false; }
        return;   // switched off = signal passes untouched
    }

    if (settingsDirty)
        pushSettings();

    const juce::ScopedTryLock tl (profileLock);
    if (! tl.isLocked())
        return;

    if (colour == 1)
        nam.process (buffer.getArrayOfWritePointers(), numCh, buffer.getNumSamples(), dbuAt0);
    engine.setTubeColour (colour == 0);

    juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), (size_t) numCh, (size_t) buffer.getNumSamples());
    auto up = oversampling->processSamplesUp (block);
    float* chans[2] = { up.getChannelPointer (0), numCh > 1 ? up.getChannelPointer (1) : nullptr };
    engine.process (chans, numCh, (int) up.getNumSamples());
    oversampling->processSamplesDown (block);

    for (int c = 0; c < 2; ++c)
    {
        meterGr[(size_t) c] = c < numCh ? engine.getGainReductionDb (c) : 0.0f;
        meterLim[(size_t) c] = c < numCh && engine.isLimiting (c);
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
    {
        const juce::ScopedLock sl (profileLock);
        profile = p;
        profileJson = json;
        engine.setProfile (p);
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
