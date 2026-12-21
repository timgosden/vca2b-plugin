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
    // extras (not on the hardware), on the top bar
    static constexpr const char* inTrim  = "in_trim";
    static constexpr const char* outTrim = "out_trim";
    static constexpr const char* mix     = "mix";
    static constexpr const char* thd     = "thd";
    static constexpr const char* stereo  = "stereo";    // 0 L/R, 1 M/S
    static constexpr const char* scHpf   = "sc_hpf";
    static constexpr const char* scKey   = "sc_key";
    static constexpr const char* match   = "match";
    static constexpr const char* quality = "quality";   // 0 2x, 1 4x, 2 2x live / 4x bounce
    static constexpr const char* autoGain = "auto_gain";
    static constexpr const char* link    = "link";      // stereo link, replaces the two link switches
}

struct FactoryPreset
{
    const char* name;
    std::vector<std::pair<juce::String, float>> values;   // parameter id, plain value; others reset
};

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

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram; }
    void setCurrentProgram (int) override;
    const juce::String getProgramName (int) override;
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::UndoManager undoManager;
    juce::AudioProcessorValueTreeState params;

    // A/B settings slots (knobs only; profile and NAM stay)
    int getSlot() const { return slot; }
    void selectSlot (int s);
    void copySlotToOther();

    // User presets: XML files of the knob state
    static juce::File presetFolder();
    bool savePreset (const juce::File&);
    bool loadPreset (const juce::File&);

    // Peak since the last call (the editor's meters)
    float takeInputPeak (int ch) { return meterIn[(size_t) ch].exchange (0.0f); }
    float takeOutputPeak (int ch) { return meterOut[(size_t) ch].exchange (0.0f); }
    bool hasKeyInput() const { return keyConnected.load(); }

    // Meters (read by the editor)
    float getGainReduction (int ch) const { return meterGr[(size_t) ch].load(); }
    bool isLimiting (int ch) const { return meterLim[(size_t) ch].load(); }
    int getNumActiveChannels() const { return activeChannels.load(); }

    // Measured profile (JSON from Capture/fit_profile.py). Empty string = manual defaults.
    bool loadProfile (const juce::String& json, juce::String& error);
    juce::String getProfileName() const;
    const vca2b::Profile& getProfile() const { return profile; }

    // NAM capture for the tube colour
    // One capture per channel. Channel 2 uses channel 1's capture until it has its own.
    bool loadNamFile (const juce::File& f, juce::String& error, int channel = 0);
    void clearNam (int channel = 0);
    juce::String getNamName (int channel = 0) const { return nam[(size_t) channel].getModelName(); }

    std::function<void()> onProfileChanged;

private:
    void parameterChanged (const juce::String& id, float value) override;
    void pushSettings();
    void updateLatency();
    struct Frame
    {
        bool power = true, ms = false, useKey = false, match = false, autoGain = false;
        int colour = 0, os = 0;
        float dbuAt0 = 18.0f, inGain = 1.0f, outGain = 1.0f, mix = 1.0f;
    };
    void processChunk (float* const* chans, const float* const* key, int numKey, int numCh, int n, const Frame&);
    void resetToDefaults();
    juce::ValueTree knobState();

    std::array<vca2b::Engine, 2> engines;   // 2x and 4x oversampled
    int activeOs = -1;
    int currentProgram = 0;
    int slot = 0;
    std::array<juce::ValueTree, 2> slots;
    vca2b::Profile profile;
    juce::String profileJson;
    juce::CriticalSection profileLock;

    std::array<NamStage, 2> nam;
    std::array<juce::File, 2> namFile;

    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 2> oversampling, keyOversampling;
    int padSamples = 0;   // 2x path delayed to the 4x path's latency so switching never moves timing
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> wetPad { 1024 };
    juce::AudioBuffer<float> keyBuffer;
    float inGainNow = 1.0f, outGainNow = 1.0f, mixNow = 1.0f;
    double msDry = 1.0e-6, msWet = 1.0e-6;
    float matchGain = 1.0f;
    // Auto makeup: K-weighted (BS.1770 style) loudness of the input against the processed signal.
    std::array<juce::dsp::IIR::Filter<float>, 8> kFilters;   // [signal*4 + ch*2 + stage]
    double loudIn = 0.0, loudWet = 0.0;   // integrated over the current learning window
    std::atomic<bool> relearn { true };
    int learnDone = 0;                    // gated samples heard in this window
    float autoGainNow = 1.0f;
public:
    float getAutoGainDb() const { return autoGainDb.load(); }
private:
    std::atomic<float> autoGainDb { 0.0f };
    std::array<std::atomic<float>, 2> meterIn {}, meterOut {};
    std::atomic<bool> keyConnected { false };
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
