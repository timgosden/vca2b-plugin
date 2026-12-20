#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include "NamStage.h"
#include "Vca2bModel.h"

namespace ParamIds
{
    inline juce::String ch (int c, const char* name) { return "c" + juce::String (c + 1) + "_" + name; }
    static constexpr const char* power  = "power";
    static constexpr const char* cal    = "cal";
    static constexpr const char* colour = "colour";
    static constexpr const char* follow = "follow";
}

class Vca2bProcessor : public juce::AudioProcessor,
                       private juce::AudioProcessorValueTreeState::Listener
{
public:
    Vca2bProcessor();
    ~Vca2bProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Tube-Tone VCA-2B"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState params;

    // Meters (read by the editor)
    float getGainReduction (int ch) const { return meterGr[(size_t) ch].load(); }
    bool isLimiting (int ch) const { return meterLim[(size_t) ch].load(); }
    int getNumActiveChannels() const { return activeChannels.load(); }

    // Measured profile (JSON from Capture/fit_profile.py). Empty string = manual defaults.
    bool loadProfile (const juce::String& json, juce::String& error);
    juce::String getProfileName() const;
    const vca2b::Profile& getProfile() const { return profile; }

    // NAM capture for the tube colour
    bool loadNamFile (const juce::File& f, juce::String& error);
    void clearNam();
    juce::String getNamName() const { return nam.getModelName(); }

    std::function<void()> onProfileChanged;

private:
    void parameterChanged (const juce::String& id, float value) override;
    void pushSettings();
    void updateLatency();
    void processChunk (float* const* chans, int numCh, int n, bool power, int colour, float dbuAt0);

    vca2b::Engine engine;
    vca2b::Profile profile;
    juce::String profileJson;
    juce::CriticalSection profileLock;

    NamStage nam;
    juce::File namFile;

    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;
    std::array<std::atomic<float>, 2> meterGr {};
    std::array<std::atomic<bool>, 2> meterLim {};
    std::atomic<int> activeChannels { 2 };
    std::atomic<bool> settingsDirty { true };
    bool followingNow = false;
    std::array<bool, 2> bypassed {};
    std::array<float, 2> bypassMix {};
    juce::AudioBuffer<float> dryBuffer;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelay { 16384 };
    double hostRate = 48000.0;
    int maxBlock = 512;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Vca2bProcessor)
};
