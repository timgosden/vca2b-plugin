#include "PluginEditor.h"

using namespace VcaColours;

static constexpr float startAngle = juce::MathConstants<float>::pi * 1.25f;
static constexpr float endAngle = juce::MathConstants<float>::pi * 2.75f;

//==============================================================================
PanelKnob::PanelKnob (juce::AudioProcessorValueTreeState& state, const juce::String& paramId, juce::String legendTextIn, Scale s,
                      std::function<juce::String (float)> vt)
    : legendText (std::move (legendTextIn)), scale (std::move (s)), valueText (std::move (vt))
{
    slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    slider.setRotaryParameters (startAngle, endAngle, true);
    slider.setMouseDragSensitivity (220);
    slider.setVelocityBasedMode (false);
    slider.addListener (this);
    addAndMakeVisible (slider);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, paramId, slider);
}

PanelKnob::~PanelKnob() { slider.removeListener (this); }

void PanelKnob::resized()
{
    const auto c = juce::Point<float> (getWidth() * 0.5f, knobSize * 0.5f + 23.0f);
    slider.setBounds (juce::Rectangle<float> (knobSize, knobSize).withCentre (c).toNearestInt());
}

void PanelKnob::paint (juce::Graphics& g)
{
    const auto c = slider.getBounds().toFloat().getCentre();
    const float r = knobSize * 0.5f + 8.0f;

    g.setFont (VcaLook::font (8.5f));
    for (const auto& [pos, text] : scale)
    {
        const float a = startAngle + pos * (endAngle - startAngle);
        // tick
        g.setColour (legend.withAlpha (0.8f));
        const auto p1 = c.getPointOnCircumference (r - 4.0f, a);
        const auto p2 = c.getPointOnCircumference (r - 1.0f, a);
        g.drawLine ({ p1, p2 }, 1.0f);
        // number
        const auto tp = c.getPointOnCircumference (r + 8.0f, a);
        g.setColour (legend.withAlpha (0.9f));
        g.drawText (text, juce::Rectangle<float> (34.0f, 11.0f).withCentre (tp), juce::Justification::centred, false);
    }

    const bool live = slider.isMouseButtonDown() || slider.isMouseOverOrDragging();
    g.setColour (legend);
    g.setFont (VcaLook::font (9.5f, true));
    const auto text = live && valueText ? valueText ((float) slider.getValue()) : legendText;
    g.drawText (text, juce::Rectangle<float> (0.0f, c.y + r + 6.0f, (float) getWidth(), 13.0f), juce::Justification::centred, false);
}

//==============================================================================
PanelToggle::PanelToggle (juce::AudioProcessorValueTreeState& s, const juce::String& id, juce::StringArray l, std::vector<int> v)
    : state (s), paramId (id), labels (std::move (l)), values (std::move (v))
{
    state.addParameterListener (paramId, this);
}

PanelToggle::~PanelToggle()
{
    state.removeParameterListener (paramId, this);
    cancelPendingUpdate();
}

int PanelToggle::currentIndex() const
{
    const int v = (int) std::lround (state.getRawParameterValue (paramId)->load());
    for (size_t i = 0; i < values.size(); ++i)
        if (values[i] == v)
            return (int) i;
    return 0;
}

void PanelToggle::mouseDown (const juce::MouseEvent& e)
{
    const int n = (int) values.size();
    int idx = currentIndex();
    if (n == 2)
        idx = 1 - idx;
    else
        idx = juce::jlimit (0, n - 1, idx + (e.position.y < getHeight() * 0.5f ? -1 : 1));
    if (auto* p = state.getParameter (paramId))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 ((float) values[(size_t) idx]));
        p->endChangeGesture();
    }
    repaint();
}

void PanelToggle::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    const auto c = b.getCentre();
    const int n = (int) values.size();
    const int idx = currentIndex();

    // legends: top, (centre on the left), bottom
    g.setColour (legend);
    g.setFont (VcaLook::font (9.0f));
    g.drawText (labels[0], juce::Rectangle<float> (b.getX(), b.getY(), b.getWidth(), 12.0f), juce::Justification::centred);
    g.drawText (labels[n - 1], juce::Rectangle<float> (b.getX(), b.getBottom() - 12.0f, b.getWidth(), 12.0f), juce::Justification::centred);
    if (n == 3)
        g.drawText (labels[1], juce::Rectangle<float> (b.getX() - 4.0f, c.y - 6.0f, c.x - 12.0f - b.getX(), 12.0f), juce::Justification::centredRight);

    // hex nut and washer, chrome
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillEllipse (juce::Rectangle<float> (20.0f, 20.0f).withCentre (c.translated (0.0f, 1.5f)));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xfff4f5f7), c.x - 8.0f, c.y - 8.0f, juce::Colour (0xff6d7178), c.x + 8.0f, c.y + 8.0f, false));
    g.fillEllipse (juce::Rectangle<float> (19.0f, 19.0f).withCentre (c));
    juce::Path hex;
    for (int i = 0; i < 6; ++i)
    {
        const auto pt = c.getPointOnCircumference (7.5f, juce::MathConstants<float>::pi / 6.0f + (float) i * juce::MathConstants<float>::pi / 3.0f);
        if (i == 0) hex.startNewSubPath (pt); else hex.lineTo (pt);
    }
    hex.closeSubPath();
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff9ea3ab), c.x, c.y - 7.0f, juce::Colour (0xffe9ebef), c.x, c.y + 7.0f, false));
    g.fillPath (hex);
    g.setColour (juce::Colour (0xff3c3f45));
    g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre (c));

    // bat lever: tapered chrome with a ball end
    const float dir = n == 3 ? (float) (idx - 1) : (idx == 0 ? -1.0f : 1.0f);
    const float len = 16.0f;
    const auto tip = c.translated (0.0f, dir * len);
    if (dir == 0.0f)
    {
        g.setGradientFill (juce::ColourGradient (juce::Colours::white, c.x - 3.0f, c.y - 3.0f, juce::Colour (0xff7a7e86), c.x + 4.0f, c.y + 4.0f, true));
        g.fillEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre (c));
    }
    else
    {
        g.setColour (juce::Colours::black.withAlpha (0.3f));
        g.drawLine ({ c.translated (1.5f, 2.0f), tip.translated (1.5f, 2.0f) }, 4.5f);
        juce::Path lever;
        lever.addQuadrilateral (c.x - 2.2f, c.y, c.x + 2.2f, c.y, tip.x + 1.6f, tip.y, tip.x - 1.6f, tip.y);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff8a8e95), c.x - 2.5f, c.y, juce::Colour (0xff8a8e95), c.x + 2.5f, c.y, false));
        g.fillPath (lever);
        juce::ColourGradient shine (juce::Colour (0xff70747b), c.x - 2.2f, c.y, juce::Colour (0xff5a5e65), c.x + 2.2f, c.y, false);
        shine.addColour (0.35, juce::Colours::white);
        g.setGradientFill (shine);
        g.fillPath (lever);
        const auto ball = juce::Rectangle<float> (8.0f, 8.0f).withCentre (tip);
        g.setGradientFill (juce::ColourGradient (juce::Colours::white, tip.x - 2.0f, tip.y - 2.5f, juce::Colour (0xff6a6e75), tip.x + 3.0f, tip.y + 3.5f, true));
        g.fillEllipse (ball);
    }
}

//==============================================================================
void GrMeter::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat().reduced (0.0f, 4.0f);
    {   // recessed smoked window behind the LEDs
        const auto win = juce::Rectangle<float> (b.getRight() - 15.0f, b.getY() - 4.0f, 19.0f, b.getHeight() + 8.0f);
        g.setColour (juce::Colour (0xff0a1426));
        g.fillRoundedRectangle (win, 2.5f);
        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.drawRoundedRectangle (win.translated (0.0f, -0.5f), 2.5f, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (0.22f));
        g.drawLine (win.getX() + 2.0f, win.getBottom() + 0.5f, win.getRight() - 2.0f, win.getBottom() + 0.5f, 1.0f);
    }
    const float ledH = 5.0f;
    const float gap = (b.getHeight() - ledH * (float) steps.size()) / (float) (steps.size() - 1);

    // dot mode, like the unit's factory setting: light the step the reduction has reached
    int lit = (int) steps.size() - 1;
    for (int i = 0; i < (int) steps.size(); ++i)
        if (gr >= steps[(size_t) i] - 0.25f) { lit = i; break; }

    g.setFont (VcaLook::font (7.5f));
    for (int i = 0; i < (int) steps.size(); ++i)
    {
        const float y = b.getY() + (float) i * (ledH + gap);
        const auto led = juce::Rectangle<float> (b.getRight() - 11.0f, y, 11.0f, ledH);
        const bool on = i == lit && gr > 0.25f;
        g.setColour (on ? ledGreen : ledGreenOff);
        g.fillRoundedRectangle (led, 1.0f);
        if (on)
        {
            g.setColour (ledGreen.withAlpha (0.25f));
            g.fillRoundedRectangle (led.expanded (2.0f), 2.0f);
        }
        g.setColour (legend.withAlpha (0.85f));
        g.drawText (juce::String ((int) steps[(size_t) i]), juce::Rectangle<float> (b.getX() - 8.0f, y - 3.0f, b.getWidth() - 10.0f, ledH + 6.0f),
                    juce::Justification::centredRight, false);
    }
}

//==============================================================================
static float dialFor (const vca2b::DialTable& t, float value)
{
    // tables are monotonic; bisection over the dial
    float lo = 0.0f, hi = 10.0f;
    const bool rising = t (hi) > t (lo);
    if ((rising && (value < t (lo) || value > t (hi))) || (! rising && (value > t (lo) || value < t (hi))))
        return -1.0f;
    for (int i = 0; i < 40; ++i)
    {
        const float mid = 0.5f * (lo + hi);
        if ((t (mid) < value) == rising) lo = mid; else hi = mid;
    }
    return 0.5f * (lo + hi);
}

static PanelKnob::Scale scaleFor (const vca2b::DialTable& t, std::initializer_list<std::pair<float, const char*>> marks, bool offAtZero)
{
    PanelKnob::Scale s;
    if (offAtZero)
        s.push_back ({ 0.0f, "OFF" });
    for (const auto& [v, text] : marks)
    {
        const float d = dialFor (t, v);
        if (d >= 0.0f && (! offAtZero || (d > 0.6f && d < 10.01f)))
            s.push_back ({ d / 10.0f, text });
    }
    return s;
}

static juce::String fmt (float v, int dp) { return juce::String (v, dp); }

Vca2bPanel::Vca2bPanel (Vca2bProcessor& p) : proc (p)
{
    setLookAndFeel (&look);
    auto& st = proc.params;

    for (int c = 0; c < 2; ++c)
    {
        auto& k = ch[(size_t) c];
        auto id = [c] (const char* n) { return ParamIds::ch (c, n); };
        const auto& prof = proc.getProfile();
        juce::ignoreUnused (prof);

        k.output = std::make_unique<PanelKnob> (st, id ("output"), "OUTPUT",
            PanelKnob::Scale { { 0.0f, "-6" }, { 3.0f / 16, "-3" }, { 6.0f / 16, "0" }, { 9.0f / 16, "+3" }, { 12.0f / 16, "+6" }, { 1.0f, "+10" } },
            [] (float v) { return (v >= 0 ? "+" : "") + fmt (v, 1) + " dB"; });
        k.ratio = std::make_unique<PanelKnob> (st, id ("ratio"), "RATIO", PanelKnob::Scale {},
            [this] (float v) { return fmt (proc.getProfile().ratio (v), 1) + " : 1"; });
        k.threshold = std::make_unique<PanelKnob> (st, id ("threshold"), "THRESHOLD", PanelKnob::Scale {},
            [this] (float v) { return v < 0.01f ? juce::String ("OFF") : fmt (proc.getProfile().thresholdDbu (v), 1) + " dBu"; });
        k.attack = std::make_unique<PanelKnob> (st, id ("attack"), "ATTACK", PanelKnob::Scale {},
            [this] (float v) { const float ms = proc.getProfile().attackMs (v); return fmt (ms, ms < 10 ? 1 : 0) + " ms"; });
        k.release = std::make_unique<PanelKnob> (st, id ("release"), "RELEASE", PanelKnob::Scale {},
            [this] (float v) { return fmt (proc.getProfile().releaseS (v), 2) + " s"; });
        k.preset = std::make_unique<PanelKnob> (st, id ("preset"), "PRESET  ATT/REL",
            PanelKnob::Scale { { 0.0f, "1" }, { 0.2f, "2" }, { 0.4f, "3" }, { 0.6f, "4" }, { 0.8f, "5" }, { 1.0f, "6" } },
            [this] (float v)
            {
                const auto& pr = proc.getProfile().presets[(size_t) juce::jlimit (0, 5, (int) std::lround (v))];
                juce::String rel;
                for (auto r : pr.releaseS)
                    rel << (rel.isEmpty() ? "" : "/") << fmt (r, r < 1 ? 2 : 1);
                return fmt (pr.attackMs, 1) + " ms  " + rel + " s";
            });
        k.limiter = std::make_unique<PanelKnob> (st, id ("limiter"), "THRESHOLD", PanelKnob::Scale {},
            [this] (float v) { return v < 0.01f ? juce::String ("OFF") : fmt (proc.getProfile().limThresholdDbu (v), 1) + " dBu"; });

        k.mode = std::make_unique<PanelToggle> (st, id ("mode"), juce::StringArray { "manual", "preset" }, std::vector<int> { 0, 1 });
        k.link = std::make_unique<PanelToggle> (st, id ("link"), juce::StringArray { "link 1", "off", "link 2" }, std::vector<int> { 1, 0, 2 });
        k.bypass = std::make_unique<PanelToggle> (st, id ("bypass"), juce::StringArray { "bypass", "in" }, std::vector<int> { 1, 0 });

        for (auto* comp : std::initializer_list<juce::Component*> { k.output.get(), k.ratio.get(), k.threshold.get(), k.attack.get(),
                                                                     k.release.get(), k.preset.get(), k.limiter.get(), k.mode.get(),
                                                                     k.link.get(), k.bypass.get(), &k.meter })
            addAndMakeVisible (comp);
    }

    // Setup drawer
    addChildComponent (setupPanel);
    for (auto* l : { &calLabel, &colourLabel, &profileLabel, &namLabel })
    {
        l->setFont (VcaLook::font (11.0f));
        l->setColour (juce::Label::textColourId, legend);
        setupPanel.addAndMakeVisible (l);
    }
    calLabel.setText ("0 dBu =", juce::dontSendNotification);
    colourLabel.setText ("Tube colour", juce::dontSendNotification);
    calSlider.setSliderStyle (juce::Slider::IncDecButtons);
    calSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 70, 22);
    calSlider.setTextValueSuffix (" dBFS");
    calSlider.setColour (juce::Slider::textBoxTextColourId, legend);
    calSlider.setColour (juce::Slider::textBoxOutlineColourId, dimLegend.withAlpha (0.4f));
    colourBox.addItemList ({ "Modelled", "NAM capture", "Clean" }, 1);
    for (auto* comp : std::initializer_list<juce::Component*> { &calSlider, &colourBox, &followButton, &loadProfileButton,
                                                                 &defaultsButton, &loadNamButton, &clearNamButton })
        setupPanel.addAndMakeVisible (comp);
    calAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (st, ParamIds::cal, calSlider);
    colourAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (st, ParamIds::colour, colourBox);
    followAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (st, ParamIds::follow, followButton);

    loadProfileButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Load a measured profile", juce::File(), "*.json");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (! f.existsAsFile())
                return;
            juce::String err;
            statusText = proc.loadProfile (f.loadFileAsString(), err) ? juce::String() : "Profile error: " + err;
            updateSetup();
        });
    };
    defaultsButton.onClick = [this] { juce::String err; proc.loadProfile ({}, err); statusText = {}; updateSetup(); };
    loadNamButton.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Load a NAM capture of the unit", juce::File(), "*.nam");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (! f.existsAsFile())
                return;
            juce::String err;
            statusText = proc.loadNamFile (f, err) ? juce::String() : err;
            updateSetup();
        });
    };
    clearNamButton.onClick = [this] { proc.clearNam(); updateSetup(); };

    proc.onProfileChanged = [this] { juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<Vca2bPanel> (this)] { if (sp) { sp->refreshScales(); sp->updateSetup(); } }); };
    refreshScales();
    setSize (panelWidth, panelHeight);
    updateSetup();
    startTimerHz (30);
}

Vca2bPanel::~Vca2bPanel()
{
    proc.onProfileChanged = nullptr;
    setLookAndFeel (nullptr);
}

void Vca2bPanel::refreshScales()
{
    const auto& p = proc.getProfile();
    for (auto& k : ch)
    {
        k.ratio->setScale (scaleFor (p.ratio, { { 1.6f, "1.6" }, { 2.0f, "2" }, { 3.0f, "3" }, { 4.0f, "4" }, { 6.0f, "6" }, { 10.0f, "10" }, { 20.0f, "20" } }, false));
        k.threshold->setScale (scaleFor (p.thresholdDbu, { { 10.0f, "+10" }, { 0.0f, "0" }, { -10.0f, "-10" }, { -20.0f, "-20" } }, true));
        k.attack->setScale (scaleFor (p.attackMs, { { 0.2f, ".2" }, { 1.0f, "1" }, { 5.0f, "5" }, { 20.0f, "20" }, { 70.0f, "70" } }, false));
        k.release->setScale (scaleFor (p.releaseS, { { 0.07f, ".07" }, { 0.2f, ".2" }, { 0.5f, ".5" }, { 1.0f, "1" }, { 2.0f, "2" } }, false));
        k.limiter->setScale (scaleFor (p.limThresholdDbu, { { 15.0f, "+15" }, { 10.0f, "+10" }, { 5.0f, "+5" }, { 0.0f, "0" } }, true));
    }
}

void Vca2bPanel::updateSetup()
{
    setupPanel.setVisible (setupOpen);
    profileLabel.setText ("Profile: " + proc.getProfileName() + (statusText.isNotEmpty() ? "   (" + statusText + ")" : ""), juce::dontSendNotification);
    const auto namName = proc.getNamName();
    namLabel.setText ("NAM: " + (namName.isEmpty() ? juce::String ("none loaded") : namName), juce::dontSendNotification);
    clearNamButton.setEnabled (namName.isNotEmpty());
    repaint();
}

// Layout constants (panel coordinates)
static constexpr float chanX[2] = { 196.0f, 676.0f };
static constexpr float rowTop = 96.0f, rowBottom = 208.0f;

void Vca2bPanel::resized()
{
    for (int c = 0; c < 2; ++c)
    {
        auto& k = ch[(size_t) c];
        const float x0 = chanX[c];
        auto place = [] (juce::Component& comp, float cx, float cy, float w, float h, float knobOffset)
        {
            comp.setBounds (juce::Rectangle<float> (w, h).withCentre ({ cx, cy + knobOffset }).toNearestInt());
        };
        // knob components: knob centre sits 41 px from their top, total height 100
        const float kw = 96.0f, kh = 110.0f, off = 55.0f - 50.0f;
        place (*k.output, x0 + 48.0f, rowTop, kw, kh, off);
        place (*k.ratio, x0 + 142.0f, rowTop, kw, kh, off);
        place (*k.threshold, x0 + 236.0f, rowTop, kw, kh, off);
        place (*k.attack, x0 + 48.0f, rowBottom, kw, kh, off);
        place (*k.release, x0 + 142.0f, rowBottom, kw, kh, off);
        place (*k.preset, x0 + 236.0f, rowBottom, kw, kh, off);
        place (*k.limiter, x0 + 398.0f, rowTop, kw, kh, off);
        k.meter.setBounds (juce::Rectangle<float> (40.0f, 92.0f).withCentre ({ x0 + 308.0f, rowTop - 2.0f }).toNearestInt());
        place (*k.mode, x0 + 310.0f, rowBottom - 4.0f, 50.0f, 62.0f, 0.0f);
        place (*k.link, x0 + 382.0f, rowBottom - 4.0f, 70.0f, 62.0f, 0.0f);
        place (*k.bypass, x0 + 442.0f, rowBottom - 4.0f, 50.0f, 62.0f, 0.0f);
    }

    setupPanel.setBounds (juce::Rectangle<int> (640, 150).withCentre ({ panelWidth / 2, panelHeight / 2 }));
    auto r = setupPanel.getLocalBounds().reduced (16, 14);
    auto row = [&r] { auto x = r.removeFromTop (26); r.removeFromTop (6); return x; };
    {
        auto a = row();
        calLabel.setBounds (a.removeFromLeft (60));
        calSlider.setBounds (a.removeFromLeft (130));
        a.removeFromLeft (24);
        colourLabel.setBounds (a.removeFromLeft (80));
        colourBox.setBounds (a.removeFromLeft (140));
        a.removeFromLeft (16);
        followButton.setBounds (a);
    }
    {
        auto a = row();
        defaultsButton.setBounds (a.removeFromRight (80));
        a.removeFromRight (6);
        loadProfileButton.setBounds (a.removeFromRight (110));
        profileLabel.setBounds (a);
    }
    {
        auto a = row();
        clearNamButton.setBounds (a.removeFromRight (80));
        a.removeFromRight (6);
        loadNamButton.setBounds (a.removeFromRight (110));
        namLabel.setBounds (a);
    }
}

juce::Rectangle<float> Vca2bPanel::powerSwitchBounds() const { return juce::Rectangle<float> (60.0f, 60.0f).withCentre ({ 1198.0f, rowBottom - 6.0f }); }
juce::Rectangle<float> Vca2bPanel::setupBounds() const { return { 1130.0f, 266.0f, 60.0f, 16.0f }; }

void Vca2bPanel::mouseDown (const juce::MouseEvent& e)
{
    if (powerSwitchBounds().contains (e.position))
    {
        if (auto* p = proc.params.getParameter (ParamIds::power))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f);
            p->endChangeGesture();
        }
        repaint();
    }
    else if (setupBounds().expanded (6.0f).contains (e.position))
    {
        setupOpen = ! setupOpen;
        updateSetup();
    }
    else if (setupOpen && ! setupPanel.getBounds().toFloat().contains (e.position))
    {
        setupOpen = false;
        updateSetup();
    }
}

void Vca2bPanel::timerCallback()
{
    for (int c = 0; c < 2; ++c)
    {
        auto& k = ch[(size_t) c];
        k.meter.setGr (proc.getGainReduction (c));
        const bool lim = proc.isLimiting (c);
        if (lim != k.limLed)
        {
            k.limLed = lim;
            repaint (juce::Rectangle<int> (30, 30).withCentre ({ (int) chanX[c] + 350, (int) rowTop - 36 }));
        }
    }
}

void Vca2bPanel::paintChannel (juce::Graphics& g, int c, float x0)
{
    const auto n = juce::String (c + 1);
    g.setColour (legend);
    g.setFont (VcaLook::font (10.5f, true));
    g.drawText ("COMPRESSOR " + n, juce::Rectangle<float> (x0 + 42.0f, 26.0f, 200.0f, 14.0f), juce::Justification::centred);
    g.drawText ("LIMITER " + n, juce::Rectangle<float> (x0 + 348.0f, 26.0f, 100.0f, 14.0f), juce::Justification::centred);
    g.setColour (legend.withAlpha (0.5f));
    g.drawLine (x0 + 20.0f, 33.0f, x0 + 92.0f, 33.0f, 0.8f);
    g.drawLine (x0 + 192.0f, 33.0f, x0 + 264.0f, 33.0f, 0.8f);

    g.setColour (legend);
    g.setFont (VcaLook::font (8.0f));
    g.drawText ("GR dB", juce::Rectangle<float> (x0 + 286.0f, 140.0f, 40.0f, 10.0f), juce::Justification::centred);

    // limiter LED
    const auto ledC = juce::Point<float> (chanX[c] + 350.0f, rowTop - 36.0f);
    const bool on = ch[(size_t) c].limLed;
    if (on)
    {
        g.setColour (ledRed.withAlpha (0.3f));
        g.fillEllipse (juce::Rectangle<float> (16.0f, 16.0f).withCentre (ledC));
    }
    g.setColour (on ? ledRed : ledRedOff);
    g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (ledC));
    g.setColour (legend);
    g.setFont (VcaLook::font (8.5f));
    g.drawText ("lim", juce::Rectangle<float> (30.0f, 10.0f).withCentre (ledC.translated (0.0f, -11.0f)), juce::Justification::centred);
}

void Vca2bPanel::paintPower (juce::Graphics& g)
{
    const bool on = proc.params.getRawParameterValue (ParamIds::power)->load() > 0.5f;

    // jewel lamp with a chrome bezel
    const auto lc = juce::Point<float> (1198.0f, rowTop - 8.0f);
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillEllipse (juce::Rectangle<float> (36.0f, 36.0f).withCentre (lc.translated (0.0f, 2.0f)));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xfff6f7f9), lc.x - 12.0f, lc.y - 12.0f, juce::Colour (0xff62666d), lc.x + 12.0f, lc.y + 14.0f, false));
    g.fillEllipse (juce::Rectangle<float> (34.0f, 34.0f).withCentre (lc));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff6c7077), lc.x - 10.0f, lc.y - 10.0f, juce::Colour (0xffe8eaee), lc.x + 10.0f, lc.y + 10.0f, false));
    g.fillEllipse (juce::Rectangle<float> (29.0f, 29.0f).withCentre (lc));
    if (on)
    {
        g.setGradientFill (juce::ColourGradient (lamp.withAlpha (0.35f), lc.x, lc.y, lamp.withAlpha (0.0f), lc.x + 34.0f, lc.y, true));
        g.fillEllipse (juce::Rectangle<float> (68.0f, 68.0f).withCentre (lc));
        g.setGradientFill (juce::ColourGradient (lamp.brighter (0.6f), lc.x - 4.0f, lc.y - 4.0f, lamp.darker (0.3f), lc.x + 10.0f, lc.y + 10.0f, true));
        g.fillEllipse (juce::Rectangle<float> (24.0f, 24.0f).withCentre (lc));
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.fillEllipse (juce::Rectangle<float> (6.0f, 5.0f).withCentre (lc.translated (-4.0f, -5.0f)));
    }
    else
    {
        g.setColour (juce::Colour (0xff5a1c1c));
        g.fillEllipse (juce::Rectangle<float> (24.0f, 24.0f).withCentre (lc));
    }

    // chicken head power switch
    const auto sb = powerSwitchBounds();
    const auto c = sb.getCentre();
    g.setColour (legend);
    g.setFont (VcaLook::font (9.5f, true));
    g.drawText ("OFF", juce::Rectangle<float> (40.0f, 12.0f).withCentre (c.translated (-30.0f, -30.0f)), juce::Justification::centred);
    g.drawText ("ON", juce::Rectangle<float> (40.0f, 12.0f).withCentre (c.translated (30.0f, -30.0f)), juce::Justification::centred);
    g.setColour (juce::Colours::black.withAlpha (0.3f));
    g.fillEllipse (juce::Rectangle<float> (40.0f, 40.0f).withCentre (c.translated (0.0f, 2.0f)));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a3a40), c.x - 20.0f, c.y - 20.0f, juce::Colour (0xff050506), c.x + 16.0f, c.y + 20.0f, false));
    g.fillEllipse (juce::Rectangle<float> (40.0f, 40.0f).withCentre (c));
    const float a = on ? 0.75f : -0.75f;
    juce::Path head;
    head.startNewSubPath (0.0f, -30.0f);
    head.quadraticTo (9.0f, -6.0f, 8.0f, 10.0f);
    head.quadraticTo (0.0f, 17.0f, -8.0f, 10.0f);
    head.quadraticTo (-9.0f, -6.0f, 0.0f, -30.0f);
    head.closeSubPath();
    g.setColour (juce::Colours::black.withAlpha (0.35f));
    g.fillPath (head, juce::AffineTransform::rotation (a).translated (c.translated (1.5f, 2.5f)));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff45454b), c.x - 14.0f, c.y - 18.0f, juce::Colour (0xff070708), c.x + 12.0f, c.y + 16.0f, false));
    g.fillPath (head, juce::AffineTransform::rotation (a).translated (c));
    juce::Path line;
    line.addRoundedRectangle (-1.2f, -26.0f, 2.4f, 16.0f, 1.2f);
    g.setColour (legend);
    g.fillPath (line, juce::AffineTransform::rotation (a).translated (c));

    // setup
    g.setColour (setupOpen ? legend : dimLegend);
    g.setFont (VcaLook::font (9.0f, true));
    g.drawText ("SETUP", setupBounds(), juce::Justification::centred);
}

// Blue anodised aluminium: vertical light falloff, fine horizontal brushing, a soft sheen and bevelled edges.
juce::Image Vca2bPanel::makeFaceImage (int w, int h)
{
    constexpr int scale = 2;
    const int W = w * scale, H = h * scale;
    juce::Image img (juce::Image::ARGB, W, H, true);
    {
        juce::Graphics g (img);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3263b8), 0.0f, 0.0f, juce::Colour (0xff1d4389), 0.0f, (float) H, false));
        g.fillAll();
    }
    // brushing: per-row brightness drift plus random streaks
    juce::Random rng (2025);
    juce::Image::BitmapData px (img, juce::Image::BitmapData::readWrite);
    std::vector<float> row ((size_t) W);
    for (int y = 0; y < H; ++y)
    {
        const float rowShift = (rng.nextFloat() - 0.5f) * 0.05f;
        std::fill (row.begin(), row.end(), rowShift);
        for (int k = 0; k < 6; ++k)
        {
            const int x0 = rng.nextInt (W), len = 40 + rng.nextInt (W / 3);
            const float amt = (rng.nextFloat() - 0.5f) * 0.08f;
            for (int x = x0; x < std::min (W, x0 + len); ++x)
                row[(size_t) x] += amt * std::sin (juce::MathConstants<float>::pi * (float) (x - x0) / (float) len);
        }
        for (int x = 0; x < W; ++x)
        {
            const auto c = px.getPixelColour (x, y);
            const float f = 1.0f + row[(size_t) x] + (rng.nextFloat() - 0.5f) * 0.025f;
            px.setPixelColour (x, y, juce::Colour::fromFloatRGBA (juce::jlimit (0.0f, 1.0f, c.getFloatRed() * f),
                                                                  juce::jlimit (0.0f, 1.0f, c.getFloatGreen() * f),
                                                                  juce::jlimit (0.0f, 1.0f, c.getFloatBlue() * f), 1.0f));
        }
    }
    {
        juce::Graphics g (img);
        // diagonal sheen like light from above left
        juce::ColourGradient sheen (juce::Colours::white.withAlpha (0.13f), (float) W * 0.15f, 0.0f,
                                    juce::Colours::white.withAlpha (0.0f), (float) W * 0.45f, (float) H, false);
        sheen.addColour (0.5, juce::Colours::white.withAlpha (0.04f));
        g.setGradientFill (sheen);
        g.fillAll();
        juce::ColourGradient sheen2 (juce::Colours::white.withAlpha (0.0f), (float) W * 0.5f, 0.0f,
                                     juce::Colours::white.withAlpha (0.0f), (float) W * 0.95f, (float) H * 0.5f, false);
        sheen2.addColour (0.5, juce::Colours::white.withAlpha (0.06f));
        g.setGradientFill (sheen2);
        g.fillAll();
        // bevel: bright top and left edges, dark bottom and right
        const float e = 3.0f * scale;
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.45f), 0, 0, juce::Colours::white.withAlpha (0.0f), 0, e, false));
        g.fillRect (0.0f, 0.0f, (float) W, e);
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.0f), 0, (float) H - e, juce::Colours::black.withAlpha (0.55f), 0, (float) H, false));
        g.fillRect (0.0f, (float) H - e, (float) W, e);
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.25f), 0, 0, juce::Colours::white.withAlpha (0.0f), e, 0, false));
        g.fillRect (0.0f, 0.0f, e, (float) H);
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.0f), (float) W - e, 0, juce::Colours::black.withAlpha (0.45f), (float) W, 0, false));
        g.fillRect ((float) W - e, 0.0f, e, (float) H);
    }
    return img;
}

void Vca2bPanel::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    g.fillAll (juce::Colour (0xff10141c));

    if (faceImage.isNull())
        faceImage = makeFaceImage (getWidth(), getHeight());
    g.drawImage (faceImage, b);

    // name, plain text
    g.setColour (juce::Colours::black.withAlpha (0.25f));
    g.setFont (VcaLook::font (26.0f, true));
    g.drawText ("TUBE-TONE", juce::Rectangle<float> (58.0f, 105.0f, 150.0f, 30.0f), juce::Justification::centredLeft);
    g.setColour (legend);
    g.drawText ("TUBE-TONE", juce::Rectangle<float> (58.0f, 104.0f, 150.0f, 30.0f), juce::Justification::centredLeft);
    g.setFont (VcaLook::font (10.0f, true));
    g.drawText ("COMPRESSOR   VCA-2B", juce::Rectangle<float> (60.0f, 136.0f, 150.0f, 13.0f), juce::Justification::centredLeft);
    g.setFont (VcaLook::font (10.0f));
    g.drawText ("NORCOAST AUDIO", juce::Rectangle<float> (60.0f, 151.0f, 150.0f, 13.0f), juce::Justification::centredLeft);

    for (int c = 0; c < 2; ++c)
        paintChannel (g, c, chanX[c]);
    paintPower (g);

    if (proc.getNumActiveChannels() < 2)
    {
        g.setColour (panel.withAlpha (0.6f));
        g.fillRect (juce::Rectangle<float> (chanX[1], 18.0f, 470.0f, b.getHeight() - 36.0f));
        g.setColour (dimLegend);
        g.setFont (VcaLook::font (10.0f, true));
        g.drawText ("MONO: CHANNEL 1 ONLY", juce::Rectangle<float> (chanX[1], 140.0f, 470.0f, 16.0f), juce::Justification::centred);
    }
}

//==============================================================================
Vca2bEditor::Vca2bEditor (Vca2bProcessor& p) : AudioProcessorEditor (p), panel (p)
{
    addAndMakeVisible (panel);
    setSize (Vca2bPanel::panelWidth, Vca2bPanel::panelHeight);
}

void Vca2bEditor::resized() { panel.setBounds (getLocalBounds()); }
