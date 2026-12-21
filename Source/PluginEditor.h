#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "VcaLook.h"

// Black pointer knob with a printed scale and a legend underneath. Shows the value while touched.
class PanelKnob : public juce::Component, private juce::Slider::Listener
{
public:
    using Scale = std::vector<std::pair<float, juce::String>>;   // normalised position, text

    PanelKnob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::String legend, Scale scale,
               std::function<juce::String (float)> valueText);
    ~PanelKnob() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void setScale (Scale s) { scale = std::move (s); repaint(); }
    void setKnobSize (float s) { knobSize = s; resized(); }

    juce::Slider slider;

private:
    void sliderValueChanged (juce::Slider*) override { repaint(); }
    void sliderDragStarted (juce::Slider*) override { repaint(); }
    void sliderDragEnded (juce::Slider*) override { repaint(); }

    juce::String legendText;
    Scale scale;
    std::function<juce::String (float)> valueText;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    float knobSize = 54.0f;
};

// Chrome bat toggle. Two positions (top/bottom) or three (top/centre/bottom).
class PanelToggle : public juce::Component, private juce::AudioProcessorValueTreeState::Listener, private juce::AsyncUpdater
{
public:
    PanelToggle (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::StringArray labelsTopToBottom,
                 std::vector<int> valuesTopToBottom);
    ~PanelToggle() override;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override { repaint(); }
    int currentIndex() const;

    juce::AudioProcessorValueTreeState& state;
    juce::String paramId;
    juce::StringArray labels;
    std::vector<int> values;
};

class GrMeter : public juce::Component
{
public:
    void setGr (float db) { if (std::abs (db - gr) > 0.05f) { gr = db; repaint(); } }
    void paint (juce::Graphics&) override;
    // the hardware scale, top to bottom (dB of gain reduction)
    static constexpr std::array<float, 11> steps { 0.0f, 0.5f, 1.0f, 1.5f, 2.5f, 3.5f, 5.5f, 8.0f, 11.0f, 15.0f, 20.0f };
private:
    float gr = 0.0f;
};

class Vca2bPanel : public juce::Component, private juce::Timer
{
public:
    explicit Vca2bPanel (Vca2bProcessor&);
    ~Vca2bPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

    static constexpr int panelWidth = 1230, panelHeight = 270;
    void showSetupForScreenshot() { setupOpen = true; updateSetup(); }

private:
    void timerCallback() override;
    void refreshScales();
    void updateSetup();
    void paintChannel (juce::Graphics&, int c, float x0);
    void paintPower (juce::Graphics&);
    static juce::Image makeFaceImage (int w, int h);
    juce::Image faceImage;
    juce::Rectangle<float> powerSwitchBounds() const;
    juce::Rectangle<float> setupBounds() const;

    Vca2bProcessor& proc;
    VcaLook look;

    struct Channel
    {
        std::unique_ptr<PanelKnob> output, ratio, threshold, attack, release, preset, limiter;
        std::unique_ptr<PanelToggle> mode, limOn;
        GrMeter meter;
        bool limLed = false;
        std::vector<juce::Component*> all() { return { output.get(), ratio.get(), threshold.get(), attack.get(), release.get(),
                                                       preset.get(), limiter.get(), mode.get(), limOn.get() }; }
    };
    std::array<Channel, 2> ch;

    // Setup drawer
    bool setupOpen = false;
    struct Drawer : juce::Component
    {
        void paint (juce::Graphics& g) override
        {
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (juce::Colour (0xf0173262));
            g.fillRoundedRectangle (b, 6.0f);
            g.setColour (VcaColours::dimLegend.withAlpha (0.45f));
            g.drawRoundedRectangle (b, 6.0f, 1.0f);
        }
    } setupPanel;
    juce::Label calLabel, colourLabel, profileLabel, namLabel;
    juce::Slider calSlider;
    juce::ComboBox colourBox;
    juce::TextButton loadProfileButton { "Load profile..." }, defaultsButton { "Defaults" };
    juce::TextButton loadNamButton { "Load NAM..." }, clearNamButton { "Clear" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> calAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> colourAttachment;
    bool ch2Shared = false;
    bool updateLinkedLook (bool force = false);
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String statusText;
};

// Graphite strip along the top with the extras: presets, A/B, undo, trims, mix, THD, auto makeup,
// stereo, side chain, matched bypass, quality, tube colour and setup. Not part of the hardware.
class TopBar : public juce::Component, private juce::Timer
{
public:
    explicit TopBar (Vca2bProcessor&);
    ~TopBar() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    static constexpr int height = 46;

private:
    struct BarLook : juce::LookAndFeel_V4
    {
        BarLook();
        void drawRotarySlider (juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
        void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
        void drawButtonText (juce::Graphics&, juce::TextButton&, bool, bool) override;
        void drawComboBox (juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
        juce::Font getComboBoxFont (juce::ComboBox&) override;
        juce::Font getPopupMenuFont() override;
        void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    };

    struct MiniKnob
    {
        juce::Slider slider;
        juce::String name;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    void timerCallback() override;
    void refreshPresetList();
    void showSetupMenu();
    void stepPreset (int delta);

    Vca2bProcessor& proc;
    BarLook look;
    juce::TextButton prevButton { "<" }, nextButton { ">" }, saveButton { "SAVE" };
    juce::ComboBox presetBox;
    juce::Array<juce::File> userPresets;
    juce::TextButton aButton { "A" }, bButton { "B" }, copyButton { "A>B" };
    juce::TextButton undoButton { "UNDO" }, redoButton { "REDO" };
    std::array<MiniKnob, 4> knobs;   // IN, THD, MIX, OUT
    juce::TextButton autoButton { "AUTO" }, linkButton { "LINK" }, msButton { "M/S" }, keyButton { "KEY" }, matchButton { "MATCH" };
    juce::ComboBox hpfBox, qualityBox, colourBox;
    juce::TextButton setupButton { "SETUP" };
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> buttonAttachments;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> boxAttachments;
    std::unique_ptr<juce::FileChooser> chooser;
    std::array<float, 4> meters {};   // in L/R, out L/R (decaying peaks)
    juce::String note;                // short message shown in the preset box tooltip area
};

class Vca2bEditor : public juce::AudioProcessorEditor
{
public:
    explicit Vca2bEditor (Vca2bProcessor&);
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    TopBar bar;
    Vca2bPanel panel;
};
