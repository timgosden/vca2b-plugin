// VCA2B Capture: a guided re-amp rig for measuring the LCA 2B.
// Plays the test signal out of one interface output into the unit, records the unit's return on one
// input, and walks through every pass with a picture of where each knob should point.
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "BinaryData.h"
#include "../../Source/VcaLook.h"

using namespace VcaColours;

//==============================================================================
struct Pass
{
    juce::String id, what, sweep;
    bool loopback = false;
    bool full = false;
    int channel = 1;              // part of the optional Full set (after the Quick set)
    bool nam = false;               // plays the standard NAM training input instead of the test signal
    juce::NamedValueSet settings;   // threshold ratio attack release output mode preset limiter
};

static std::vector<Pass> loadPasses()
{
    std::vector<Pass> out;
    const auto json = juce::JSON::parse (juce::String::fromUTF8 (BinaryData::capture_passes_json, BinaryData::capture_passes_jsonSize));
    const auto* defaults = json.getProperty ("defaults", {}).getDynamicObject();
    for (const auto& p : *json.getProperty ("passes", {}).getArray())
    {
        Pass pass;
        pass.id = p.getProperty ("id", {}).toString();
        pass.what = p.getProperty ("what", {}).toString();
        pass.sweep = p.getProperty ("sweep", {}).toString();
        pass.loopback = (bool) p.getProperty ("loopback", false);
        pass.nam = (bool) p.getProperty ("nam", false);
        pass.full = p.getProperty ("set", "quick").toString() == "full";
        pass.channel = (int) p.getProperty ("channel", 1);
        if (defaults != nullptr)
            for (const auto& kv : defaults->getProperties())
                pass.settings.set (kv.name, p.hasProperty (kv.name) ? p.getProperty (kv.name, {}) : kv.value);
        out.push_back (pass);
    }
    return out;
}

//==============================================================================
// Audio: plays the signal on one output channel and records one input channel, sample-locked.
class Rig : public juce::AudioIODeviceCallback
{
public:
    enum Mode { idle, tone, recording };

    juce::AudioBuffer<float> signal, take;
    std::atomic<int> mode { idle };
    std::atomic<int> position { 0 };
    std::atomic<float> returnPeak { 0.0f };
    std::atomic<bool> finished { false };
    int outChannel = 0, inChannel = 0;
    double rate = 48000.0;

    void start (int extraSamples)
    {
        take.setSize (1, signal.getNumSamples() + extraSamples);
        take.clear();
        position = 0;
        finished = false;
        mode = recording;
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* d) override { rate = d->getCurrentSampleRate(); }
    void audioDeviceStopped() override { mode = idle; }

    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                           const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], n);

        const float* src = inChannel < numIn ? in[inChannel] : nullptr;
        float* dst = outChannel < numOut ? out[outChannel] : nullptr;
        float peak = 0.0f;
        if (src != nullptr)
            for (int i = 0; i < n; ++i)
                peak = std::max (peak, std::abs (src[i]));
        returnPeak = std::max (peak, returnPeak.load() * 0.9f);

        const int m = mode.load();
        if (m == tone && dst != nullptr)
        {
            for (int i = 0; i < n; ++i)
            {
                dst[i] = 0.1f * (float) std::sin (phase);   // 1 kHz at -20 dBFS
                phase += juce::MathConstants<double>::twoPi * 1000.0 / rate;
            }
        }
        else if (m == recording)
        {
            int pos = position.load();
            const int sigLen = signal.getNumSamples(), takeLen = take.getNumSamples();
            for (int i = 0; i < n && pos < takeLen; ++i, ++pos)
            {
                if (dst != nullptr && pos < sigLen)
                    dst[i] = signal.getSample (0, pos);
                take.setSample (0, pos, src != nullptr ? src[i] : 0.0f);
            }
            position = pos;
            if (pos >= takeLen)
            {
                mode = idle;
                finished = true;
            }
        }
    }

private:
    double phase = 0.0;
};

//==============================================================================
// Knob picture for one setting: a black pointer knob with the target position, highlighted if it changed.
class KnobPicture : public juce::Component
{
public:
    juce::String name, valueText;
    float position = 0.0f;   // 0..1
    bool changed = false, active = true;

    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float size = std::min (b.getWidth(), b.getHeight() - 44.0f);
        const auto knobArea = juce::Rectangle<float> (size, size).withCentre ({ b.getCentreX(), b.getY() + 22.0f + size * 0.5f });
        const float start = juce::MathConstants<float>::pi * 1.25f, end = juce::MathConstants<float>::pi * 2.75f;

        if (changed)
        {
            g.setColour (juce::Colour (0xffffd23a).withAlpha (0.25f));
            g.fillEllipse (knobArea.expanded (10.0f));
            g.setColour (juce::Colour (0xffffd23a));
            g.drawEllipse (knobArea.expanded (10.0f), 2.5f);
        }
        // scale ticks: 0, 2.5, 5, 7.5, 10 (clock positions)
        g.setColour (legend.withAlpha (active ? 0.8f : 0.3f));
        g.setFont (VcaLook::font (10.0f));
        const char* marks[] = { "0", "2.5", "5", "7.5", "10" };
        for (int i = 0; i < 5; ++i)
        {
            const float a = start + (float) i / 4.0f * (end - start);
            const auto c = knobArea.getCentre();
            g.drawLine ({ c.getPointOnCircumference (size * 0.5f + 2.0f, a), c.getPointOnCircumference (size * 0.5f + 6.0f, a) }, 1.2f);
            g.drawText (marks[i], juce::Rectangle<float> (30.0f, 12.0f).withCentre (c.getPointOnCircumference (size * 0.5f + 15.0f, a)),
                        juce::Justification::centred);
        }
        juce::Slider dummy;
        if (active)
            look.drawRotarySlider (g, (int) knobArea.getX(), (int) knobArea.getY(), (int) size, (int) size, position, start, end, dummy);
        else
        {
            g.setColour (juce::Colours::black.withAlpha (0.25f));
            g.fillEllipse (knobArea);
        }

        g.setColour (legend.withAlpha (active ? 1.0f : 0.4f));
        g.setFont (VcaLook::font (12.0f, true));
        g.drawText (name, juce::Rectangle<float> (b.getX(), b.getY(), b.getWidth(), 16.0f), juce::Justification::centred);
        g.setColour (changed ? juce::Colour (0xffffd23a) : legend.withAlpha (active ? 0.9f : 0.4f));
        g.setFont (VcaLook::font (12.0f, changed));
        g.drawText (valueText, juce::Rectangle<float> (b.getX(), b.getBottom() - 18.0f, b.getWidth(), 16.0f), juce::Justification::centred);
    }

private:
    VcaLook look;
};

//==============================================================================
static void paintBrushed (juce::Graphics& g, juce::Rectangle<int> r)
{
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2f5eb2), 0, (float) r.getY(), juce::Colour (0xff1c4085), 0, (float) r.getBottom(), false));
    g.fillRect (r);
    juce::Random rng (11);
    for (int y = r.getY(); y < r.getBottom(); y += 2)
    {
        g.setColour (juce::Colours::white.withAlpha (rng.nextFloat() * 0.035f));
        g.fillRect ((float) r.getX(), (float) y, (float) r.getWidth(), 1.0f);
    }
}

class MainComponent : public juce::Component, private juce::Timer, private juce::ChangeListener
{
public:
    MainComponent()
    {
        setLookAndFeel (&look);
        passes = loadPasses();
        loadSignal();

        deviceManager.initialiseWithDefaultDevices (2, 2);
        deviceManager.addChangeListener (this);
        deviceManager.addAudioCallback (&rig);

        selector = std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, 0, 0, 0, false, false, false, false);
        addAndMakeVisible (*selector);

        for (auto* l : { &outLabel, &inLabel, &levelLabel, &folderLabel, &wiringLabel })
        {
            l->setFont (VcaLook::font (13.0f));
            addAndMakeVisible (l);
        }
        outLabel.setText ("Output to the LCA 2B (channel 1 in)", juce::dontSendNotification);
        inLabel.setText ("Input from the LCA 2B (channel 1 out)", juce::dontSendNotification);
        levelLabel.setText ("Interface output level at 0 dBFS", juce::dontSendNotification);
        addAndMakeVisible (outBox);
        addAndMakeVisible (inBox);
        outBox.onChange = [this] { rig.outChannel = outBox.getSelectedItemIndex(); };
        inBox.onChange = [this] { rig.inChannel = inBox.getSelectedItemIndex(); };

        levelSlider.setRange (0.0, 30.0, 0.5);
        levelSlider.setValue (19.0);   // RME UCX II at its +19 dBu setting
        levelSlider.setTextValueSuffix (" dBu");
        levelSlider.setSliderStyle (juce::Slider::IncDecButtons);
        levelSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 80, 24);
        addAndMakeVisible (levelSlider);

        toneButton.setClickingTogglesState (true);
        toneButton.onClick = [this] { rig.mode = toneButton.getToggleState() ? Rig::tone : Rig::idle; };
        addAndMakeVisible (toneButton);

        startButton.onClick = [this] { showPasses (true); };
        addAndMakeVisible (startButton);

        // pass page
        for (auto* comp : std::initializer_list<juce::Component*> { &passList, &recordButton, &backButton, &skipButton, &titleLabel,
                                                                     &whatLabel, &statusLabel, &progress })
            addChildComponent (comp);
        titleLabel.setFont (VcaLook::font (22.0f, true));
        whatLabel.setFont (VcaLook::font (15.0f));
        statusLabel.setFont (VcaLook::font (14.0f));
        statusLabel.setJustificationType (juce::Justification::topLeft);
        whatLabel.setJustificationType (juce::Justification::topLeft);
        listModel.owner = this;   // before setModel: the list asks for its rows straight away
        passList.setModel (&listModel);
        passList.setRowHeight (24);
        passList.setColour (juce::ListBox::backgroundColourId, juce::Colour (0x40000000));
        recordButton.onClick = [this] { record(); };
        backButton.onClick = [this] { showPasses (false); };
        skipButton.onClick = [this] { selectPass (current + 1); };
        for (auto& k : knobs)
            addChildComponent (k);
        addChildComponent (modeLabel);
        modeLabel.setFont (VcaLook::font (15.0f, true));
        modeLabel.setJustificationType (juce::Justification::centred);

        folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("VCA2B Captures")
                     .getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M"));
        folderLabel.setText ("Takes will be saved in: " + folder.getFullPathName(), juce::dontSendNotification);
        wiringLabel.setText ("Wire it up: interface output -> LCA 2B channel 1 input, LCA 2B channel 1 output -> interface line input "
                             "(no preamp gain, no plugins or monitoring on that input). Set the session to 48 kHz. "
                             "Then press TEST WIRING: you should see the return meter move.",
                             juce::dontSendNotification);
        wiringLabel.setJustificationType (juce::Justification::topLeft);

        refreshChannels();
        setSize (1000, 680);
        startTimerHz (20);
    }

    ~MainComponent() override
    {
        deviceManager.removeAudioCallback (&rig);
        deviceManager.removeChangeListener (this);
        passList.setModel (nullptr);
        setLookAndFeel (nullptr);
    }

    void paint (juce::Graphics& g) override
    {
        paintBrushed (g, getLocalBounds());
        g.setColour (legend);
        g.setFont (VcaLook::font (24.0f, true));
        g.drawText ("TUBE-TONE  CAPTURE", 24, 14, 500, 30, juce::Justification::centredLeft);
        g.setFont (VcaLook::font (12.0f));
        g.setColour (dimLegend);
        g.drawText ("Measuring your LCA 2B for the VCA-2B plugin", 26, 42, 500, 16, juce::Justification::centredLeft);

        if (! passPage)
        {
            // return meter
            const auto m = meterBounds.toFloat();
            g.setColour (juce::Colour (0xff0a1426));
            g.fillRoundedRectangle (m, 3.0f);
            const float db = juce::Decibels::gainToDecibels (rig.returnPeak.load(), -60.0f);
            const float w = juce::jmap (db, -60.0f, 0.0f, 0.0f, m.getWidth() - 4.0f);
            g.setColour (db > -1.0f ? ledRed : ledGreen);
            g.fillRoundedRectangle (m.reduced (2.0f).withWidth (std::max (0.0f, w)), 2.0f);
            g.setColour (legend);
            g.setFont (VcaLook::font (12.0f));
            g.drawText ("Return level  " + (db <= -59.0f ? juce::String ("-") : juce::String (db, 1) + " dBFS"),
                        m.translated (0.0f, -18.0f).withHeight (16.0f), juce::Justification::centredLeft);
        }
        else if (current >= 0 && passes[(size_t) current].loopback)
        {
            g.setColour (legend);
            g.setFont (VcaLook::font (16.0f));
            g.drawFittedText ("Unplug the LCA 2B and cable the interface output straight into the interface input you chose.\n"
                              "This measures your interface on its own so it can be taken out of the measurements.\n"
                              "Plug the LCA 2B back in after this pass.",
                              knobArea.reduced (20), juce::Justification::centred, 4);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (24).withTrimmedTop (50);
        if (! passPage)
        {
            auto left = r.removeFromLeft (480);
            selector->setBounds (left.removeFromTop (220));
            left.removeFromTop (10);
            auto row = [&left] (int h) { auto x = left.removeFromTop (h); left.removeFromTop (6); return x; };
            outLabel.setBounds (row (20));
            outBox.setBounds (row (26));
            inLabel.setBounds (row (20));
            inBox.setBounds (row (26));
            levelLabel.setBounds (row (20));
            levelSlider.setBounds (row (26).removeFromLeft (200));

            r.removeFromLeft (30);
            wiringLabel.setBounds (r.removeFromTop (120));
            toneButton.setBounds (r.removeFromTop (36).removeFromLeft (200));
            r.removeFromTop (30);
            meterBounds = r.removeFromTop (16).removeFromLeft (400);
            r.removeFromTop (30);
            folderLabel.setBounds (r.removeFromTop (40));
            r.removeFromTop (20);
            startButton.setBounds (r.removeFromTop (48).removeFromLeft (260));
        }
        else
        {
            passList.setBounds (r.removeFromLeft (300));
            r.removeFromLeft (24);
            titleLabel.setBounds (r.removeFromTop (32));
            whatLabel.setBounds (r.removeFromTop (44));
            auto bottom = r.removeFromBottom (120);
            knobArea = r;
            auto k = r.withTrimmedTop (10);
            auto top = k.removeFromTop (k.getHeight() / 2);
            const int w = top.getWidth() / 4;
            for (int i = 0; i < 4; ++i) knobs[(size_t) i].setBounds (top.removeFromLeft (w).reduced (6));
            for (int i = 4; i < 7; ++i) knobs[(size_t) i].setBounds (k.removeFromLeft (w).reduced (6));
            modeLabel.setBounds (k.reduced (6));

            auto buttons = bottom.removeFromTop (48);
            recordButton.setBounds (buttons.removeFromLeft (260));
            buttons.removeFromLeft (12);
            skipButton.setBounds (buttons.removeFromLeft (110));
            buttons.removeFromLeft (12);
            backButton.setBounds (buttons.removeFromRight (110));
            bottom.removeFromTop (8);
            progress.setBounds (bottom.removeFromTop (14));
            bottom.removeFromTop (6);
            statusLabel.setBounds (bottom);
        }
    }

private:
    //==========================================================================
    struct ListModel : juce::ListBoxModel
    {
        MainComponent* owner = nullptr;
        int getNumRows() override { return owner != nullptr ? (int) owner->passes.size() : 0; }
        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
        {
            if (selected) g.fillAll (juce::Colour (0x553a6cc4));
            const auto& p = owner->passes[(size_t) row];
            const bool done = owner->doneFile (p).existsAsFile();
            g.setColour (done ? ledGreen : legend.withAlpha (0.5f));
            g.setFont (VcaLook::font (13.0f, true));
            g.drawText (done ? juce::String (juce::CharPointer_UTF8 ("\xe2\x9c\x93")) : juce::String ("o"), 6, 0, 18, h, juce::Justification::centred);
            g.setColour (p.full ? legend.withAlpha (0.7f) : legend);
            g.setFont (VcaLook::font (13.0f));
            g.drawText (p.id + (p.full ? "  [Full]  " : "  ") + p.what, 28, 0, w - 32, h, juce::Justification::centredLeft, true);
        }
        void listBoxItemClicked (int row, const juce::MouseEvent&) override { owner->selectPass (row); }
    };

    void loadSignal()
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        auto stream = std::make_unique<juce::MemoryInputStream> (BinaryData::VCA2Bcapturesignal_flac, BinaryData::VCA2Bcapturesignal_flacSize, false);
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (std::move (stream)));
        if (reader == nullptr)
            return;
        signalRate = reader->sampleRate;
        rig.signal.setSize (1, (int) reader->lengthInSamples);
        reader->read (&rig.signal, 0, (int) reader->lengthInSamples, 0, true, false);
        testSignal.makeCopyOf (rig.signal);

        const auto meta = juce::JSON::parse (juce::String::fromUTF8 (BinaryData::VCA2Bcapturesignal_json, BinaryData::VCA2Bcapturesignal_jsonSize));
        for (const auto& s : *meta.getProperty ("sections", {}).getArray())
            if (s.getProperty ("name", {}).toString() == "sync")
            {
                syncStart = (int) ((double) s.getProperty ("start", 0.5) * signalRate);
                syncLength = (int) ((double) s.getProperty ("duration", 0.25) * signalRate);
            }
    }

    void refreshChannels()
    {
        outBox.clear (juce::dontSendNotification);
        inBox.clear (juce::dontSendNotification);
        if (auto* d = deviceManager.getCurrentAudioDevice())
        {
            // enable every channel so the callback's channel index equals the device channel index
            auto setup = deviceManager.getAudioDeviceSetup();
            const auto outs = d->getOutputChannelNames(), ins = d->getInputChannelNames();
            if (setup.outputChannels.countNumberOfSetBits() != outs.size() || setup.inputChannels.countNumberOfSetBits() != ins.size())
            {
                setup.useDefaultInputChannels = setup.useDefaultOutputChannels = false;
                setup.outputChannels.clear(); setup.outputChannels.setRange (0, outs.size(), true);
                setup.inputChannels.clear(); setup.inputChannels.setRange (0, ins.size(), true);
                deviceManager.setAudioDeviceSetup (setup, true);
                return;   // the change callback refreshes again
            }
            for (int i = 0; i < outs.size(); ++i) outBox.addItem (juce::String (i + 1) + ": " + outs[i], i + 1);
            for (int i = 0; i < ins.size(); ++i) inBox.addItem (juce::String (i + 1) + ": " + ins[i], i + 1);
            outBox.setSelectedItemIndex (juce::jlimit (0, outs.size() - 1, rig.outChannel), juce::dontSendNotification);
            inBox.setSelectedItemIndex (juce::jlimit (0, ins.size() - 1, rig.inChannel), juce::dontSendNotification);
        }
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refreshChannels(); }

    void showPasses (bool show)
    {
        passPage = show;
        rig.mode = Rig::idle;
        toneButton.setToggleState (false, juce::dontSendNotification);
        for (auto* c : std::initializer_list<juce::Component*> { selector.get(), &outBox, &inBox, &outLabel, &inLabel, &levelLabel,
                                                                  &levelSlider, &toneButton, &startButton, &folderLabel, &wiringLabel })
            c->setVisible (! show);
        for (auto* c : std::initializer_list<juce::Component*> { &passList, &recordButton, &backButton, &skipButton, &titleLabel,
                                                                  &whatLabel, &statusLabel, &progress })
            c->setVisible (show);
        if (show)
        {
            folder.createDirectory();
            writeSessionFiles();
            int first = 0;
            while (first < (int) passes.size() - 1 && doneFile (passes[(size_t) first]).existsAsFile())
                ++first;
            selectPass (first);
        }
        resized();
        repaint();
    }

    juce::File doneFile (const Pass& p) const { return folder.getChildFile ("pass-" + p.id + ".wav"); }

    static float dialToPos (const juce::String& key, const juce::var& v)
    {
        if (key == "output") return juce::jlimit (0.0f, 1.0f, ((float) v + 6.0f) / 16.0f);
        if (key == "preset") return juce::jlimit (0.0f, 1.0f, ((float) (int) v - 1) / 5.0f);
        return juce::jlimit (0.0f, 1.0f, (float) v / 10.0f);
    }

    void selectPass (int index)
    {
        if (index < 0 || index >= (int) passes.size() || rig.mode == Rig::recording)
            return;
        current = index;
        passList.selectRow (index, false, true);
        const auto& p = passes[(size_t) index];
        titleLabel.setText ("Pass " + p.id + " of " + juce::String ((int) passes.size() - 1), juce::dontSendNotification);
        whatLabel.setText (p.what, juce::dontSendNotification);

        const Pass* prev = nullptr;
        for (int i = index - 1; i >= 0; --i)
            if (! passes[(size_t) i].loopback) { prev = &passes[(size_t) i]; break; }

        const char* keys[] = { "threshold", "ratio", "attack", "release", "output", "preset", "limiter" };
        const char* names[] = { "THRESHOLD", "RATIO", "ATTACK", "RELEASE", "OUTPUT", "PRESET ATT/REL", "LIMITER THRESHOLD" };
        const bool presetMode = p.settings["mode"].toString() == "preset";
        for (int i = 0; i < 7; ++i)
        {
            auto& k = knobs[(size_t) i];
            const juce::String key (keys[i]);
            const auto v = p.settings[key.toRawUTF8()];
            k.name = names[i];
            k.position = dialToPos (key, v);
            k.active = ! (presetMode && (key == "attack" || key == "release")) && ! (! presetMode && key == "preset");
            k.changed = prev != nullptr && prev->settings[key.toRawUTF8()] != v && k.active;
            if (key == "output") k.valueText = "0 dB mark";
            else if (key == "preset") k.valueText = presetMode ? "position " + v.toString() : juce::String ("(not used)");
            else if ((key == "threshold" || key == "limiter") && (float) v == 0.0f) k.valueText = "fully left (OFF)";
            else k.valueText = k.active ? "dial " + v.toString() : juce::String ("(not used)");
            k.setVisible (! p.loopback);
            k.repaint();
        }
        const bool modeChanged = prev != nullptr && prev->settings["mode"] != p.settings["mode"];
        modeLabel.setText (juce::String ("ATT/REL switch: ") + (presetMode ? "PRESET" : "MANUAL") + "\nLINK: off    BYPASS switch: IN"
                               + (modeChanged ? "\n(switch changed)" : ""), juce::dontSendNotification);
        modeLabel.setColour (juce::Label::textColourId, modeChanged ? juce::Colour (0xffffd23a) : legend);
        modeLabel.setVisible (! p.loopback);

        statusLabel.setText (doneFile (p).existsAsFile() ? "Already recorded. Press RECORD to redo it." : "Set the knobs as shown (changes are in yellow), then press RECORD.",
                             juce::dontSendNotification);
        recordButton.setButtonText ("RECORD PASS " + p.id);
        repaint();
    }

    void record()
    {
        if (current < 0 || rig.signal.getNumSamples() == 0)
            return;
        auto* d = deviceManager.getCurrentAudioDevice();
        if (d == nullptr) { statusLabel.setText ("No audio device.", juce::dontSendNotification); return; }
        if (std::abs (d->getCurrentSampleRate() - signalRate) > 1.0)
        {
            statusLabel.setText ("Please set the audio device to 48 kHz (Back > device settings).", juce::dontSendNotification);
            return;
        }
        const auto& p = passes[(size_t) current];
        if (p.nam)
        {
            if (namInput.getNumSamples() == 0)
            {
                chooseNamInput();
                return;
            }
            rig.signal.makeCopyOf (namInput);
        }
        else
            rig.signal.makeCopyOf (testSignal);

        rig.start ((int) (1.5 * signalRate));
        recordButton.setEnabled (false);
        skipButton.setEnabled (false);
        backButton.setEnabled (false);
        statusLabel.setText ("Recording... hands off the knobs.", juce::dontSendNotification);
    }

    // Asks for the NAM trainer's standard input.wav (48 kHz), then starts the pass.
    void chooseNamInput()
    {
        statusLabel.setText ("Choose the NAM training file input.wav (from the NAM trainer download page).", juce::dontSendNotification);
        chooser = std::make_unique<juce::FileChooser> ("Choose the NAM training input.wav", juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Downloads"), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (! file.existsAsFile())
                return;
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
            if (reader == nullptr || std::abs (reader->sampleRate - signalRate) > 1.0 || reader->lengthInSamples < (juce::int64) signalRate
                || reader->lengthInSamples > (juce::int64) (signalRate * 600.0))
            {
                statusLabel.setText ("That file isn't a 48 kHz NAM input file. Please choose input.wav from the NAM trainer.", juce::dontSendNotification);
                return;
            }
            namInput.setSize (1, (int) reader->lengthInSamples);
            reader->read (&namInput, 0, (int) reader->lengthInSamples, 0, true, false);
            record();
        });
    }

    // Round trip latency from an earlier good pass through the unit (pass 01 first), or -1.
    int knownLatency() const
    {
        int best = -1;
        if (auto* o = results.getDynamicObject())
            for (const auto& kv : o->getProperties())
                if ((bool) kv.value.getProperty ("ok", false) && (int) kv.value.getProperty ("latency_samples", -1) >= 0
                    && ! (bool) kv.value.getProperty ("nam", false))
                {
                    const int lat = (int) kv.value.getProperty ("latency_samples", -1);
                    if (kv.name.toString() == "pass-01") return lat;
                    if (best < 0) best = lat;
                }
        return best;
    }

    void timerCallback() override
    {
        if (! passPage)
        {
            repaint (meterBounds.expanded (4, 22));
            return;
        }
        if (rig.mode == Rig::recording)
        {
            progressValue = (double) rig.position.load() / std::max (1, rig.take.getNumSamples());
            return;
        }
        if (rig.finished.exchange (false))
            finishTake();
    }

    // Finds the sync chirp in the take by FFT cross-correlation. Returns the lag in samples, or -1.
    int findLatency (const juce::AudioBuffer<float>& take, float& confidence)
    {
        const int searchLen = std::min (take.getNumSamples(), syncStart + syncLength + (int) signalRate * 2);
        int order = 1;
        while ((1 << order) < searchLen + syncLength) ++order;
        const int n = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<std::complex<float>> a ((size_t) n), b ((size_t) n), A ((size_t) n), B ((size_t) n), C ((size_t) n), c ((size_t) n);
        for (int i = 0; i < searchLen; ++i) a[(size_t) i] = take.getSample (0, i);
        for (int i = 0; i < syncLength; ++i) b[(size_t) i] = rig.signal.getSample (0, syncStart + i);
        fft.perform (a.data(), A.data(), false);
        fft.perform (b.data(), B.data(), false);
        for (int i = 0; i < n; ++i) C[(size_t) i] = A[(size_t) i] * std::conj (B[(size_t) i]);
        fft.perform (C.data(), c.data(), true);
        int best = 0; float bestV = 0.0f; double energy = 0.0;
        for (int i = 0; i < searchLen; ++i)
        {
            const float v = std::abs (c[(size_t) i].real());
            energy += (double) v * v;
            if (v > bestV) { bestV = v; best = i; }
        }
        const double rms = std::sqrt (energy / searchLen);
        confidence = rms > 0.0 ? (float) (bestV / rms) : 0.0f;
        return confidence > 8.0f ? best - syncStart : -1;
    }

    void finishTake()
    {
        recordButton.setEnabled (true);
        skipButton.setEnabled (true);
        backButton.setEnabled (true);
        progressValue = 0.0;
        const auto& p = passes[(size_t) current];

        float confidence = 0.0f;
        const int latency = p.nam ? knownLatency() : findLatency (rig.take, confidence);
        const float peak = rig.take.getMagnitude (0, 0, rig.take.getNumSamples());
        const float peakDb = juce::Decibels::gainToDecibels (peak, -120.0f);

        juce::String problem;
        if (peakDb < -50.0f) problem = "Nothing came back. Check the cables, the input choice and that the unit is switched on.";
        else if (peakDb > -0.3f) problem = "The return clipped. Turn the interface input gain down (or the LCA output) and redo this pass.";
        else if (latency < 0 && p.nam) problem = "Record pass 01 first, so the app knows the round trip delay, then redo this pass.";
        else if (latency < 0) problem = "Couldn't find the start marker in the return. Check the wiring and redo this pass.";
        else if (p.nam && latency + namInput.getNumSamples() > rig.take.getNumSamples()) problem = "The round trip delay is too long. Redo pass 01, then this pass.";

        if (p.nam && problem.isEmpty())
        {
            // The trainer wants the output exactly as long as the input and lined up with it.
            juce::AudioBuffer<float> aligned (1, namInput.getNumSamples());
            aligned.copyFrom (0, 0, rig.take, 0, latency, namInput.getNumSamples());
            writeWav (folder.getChildFile (p.channel == 2 ? "nam-output-ch2.wav" : "nam-output.wav"), aligned);
            writeWav (folder.getChildFile ("nam-input.wav"), namInput);
        }

        // save the take regardless, so nothing is lost
        auto file = doneFile (p);
        if (problem.isNotEmpty())
            file = file.getSiblingFile ("pass-" + p.id + " (problem).wav");
        writeWav (file, rig.take);
        results.getDynamicObject()->setProperty ("pass-" + p.id,
            juce::var (new juce::DynamicObject()));
        if (auto* o = results.getDynamicObject()->getProperty ("pass-" + p.id).getDynamicObject())
        {
            o->setProperty ("latency_samples", latency);
            o->setProperty ("peak_dbfs", peakDb);
            o->setProperty ("ok", problem.isEmpty());
            o->setProperty ("nam", p.nam);
        }
        writeSessionFiles();
        passList.repaint();

        if (problem.isNotEmpty())
        {
            statusLabel.setText (problem, juce::dontSendNotification);
            return;
        }
        const auto msg = "Good take: peak " + juce::String (peakDb, 1) + " dBFS, round trip " + juce::String (latency * 1000.0 / signalRate, 1) + " ms.";
        if (! p.full && current + 1 < (int) passes.size() && passes[(size_t) current + 1].full)
        {
            selectPass (current + 1);
            statusLabel.setText (msg + "\nQuick set done! That's enough to build the model. You can stop here and tell Claude the captures are in "
                                 + folder.getFullPathName() + ", or carry on with the Full set.", juce::dontSendNotification);
        }
        else if (current + 1 < (int) passes.size())
        {
            selectPass (current + 1);
            statusLabel.setText (msg + "\nNext: set the knobs in yellow, then RECORD.", juce::dontSendNotification);
        }
        else
            statusLabel.setText (msg + "\nAll done! Thank you. Tell Claude the captures are in " + folder.getFullPathName(), juce::dontSendNotification);
    }

    void writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer) const
    {
        file.deleteFile();
        juce::WavAudioFormat wav;
        if (auto* out = file.createOutputStream().release())
        {
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (out, signalRate, 1, 24, {}, 0));
            if (writer != nullptr)
                writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
            else
                delete out;
        }
    }

    void writeSessionFiles()
    {
        auto* o = session.getDynamicObject();
        o->setProperty ("interface_dbu_at_0dbfs", levelSlider.getValue());
        if (auto* d = deviceManager.getCurrentAudioDevice())
        {
            o->setProperty ("device", d->getName());
            o->setProperty ("output_channel", d->getOutputChannelNames()[rig.outChannel]);
            o->setProperty ("input_channel", d->getInputChannelNames()[rig.inChannel]);
        }
        o->setProperty ("takes", results);
        folder.getChildFile ("session.json").replaceWithText (juce::JSON::toString (session));
        auto sig = folder.getChildFile ("VCA2B-capture-signal.flac");
        if (! sig.existsAsFile())
        {
            sig.replaceWithData (BinaryData::VCA2Bcapturesignal_flac, BinaryData::VCA2Bcapturesignal_flacSize);
            folder.getChildFile ("VCA2B-capture-signal.json").replaceWithData (BinaryData::VCA2Bcapturesignal_json, BinaryData::VCA2Bcapturesignal_jsonSize);
            folder.getChildFile ("capture_passes.json").replaceWithData (BinaryData::capture_passes_json, BinaryData::capture_passes_jsonSize);
        }
    }

    VcaLook look;
    juce::AudioDeviceManager deviceManager;
    Rig rig;
    std::vector<Pass> passes;
    double signalRate = 48000.0;
    int syncStart = 24000, syncLength = 12000;
    juce::File folder;
    juce::var session { new juce::DynamicObject() }, results { new juce::DynamicObject() };

    std::unique_ptr<juce::AudioDeviceSelectorComponent> selector;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::AudioBuffer<float> testSignal, namInput;
    juce::Label outLabel, inLabel, levelLabel, folderLabel, wiringLabel;
    juce::ComboBox outBox, inBox;
    juce::Slider levelSlider;
    juce::TextButton toneButton { "TEST WIRING" }, startButton { "START THE PASSES" };
    juce::Rectangle<int> meterBounds, knobArea;

    bool passPage = false;
    int current = -1;
    double progressValue = 0.0;
    ListModel listModel;
    juce::ListBox passList;
    juce::Label titleLabel, whatLabel, statusLabel, modeLabel;
    juce::TextButton recordButton { "RECORD" }, backButton { "Back" }, skipButton { "Skip" };
    juce::ProgressBar progress { progressValue };
    std::array<KnobPicture, 7> knobs;
};

//==============================================================================
class CaptureApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "VCA2B Capture"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    void initialise (const juce::String&) override { window = std::make_unique<Window>(); }
    void shutdown() override { window = nullptr; }

private:
    struct Window : juce::DocumentWindow
    {
        Window() : DocumentWindow ("VCA2B Capture", juce::Colour (0xff1c4085), allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent(), true);
            setResizable (false, false);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    std::unique_ptr<Window> window;
};

START_JUCE_APPLICATION (CaptureApplication)
