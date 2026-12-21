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

    // bar graph: every LED from the top down to the reduction reached is lit (8 dB = 8 LEDs, 11 dB = 9 LEDs)
    int lit = -1;
    if (gr > 0.1f)
        for (int i = 0; i < (int) steps.size(); ++i)
            if (gr >= steps[(size_t) i] - 0.05f) lit = i;

    g.setFont (VcaLook::font (7.5f));
    for (int i = 0; i < (int) steps.size(); ++i)
    {
        const float y = b.getY() + (float) i * (ledH + gap);
        const auto led = juce::Rectangle<float> (b.getRight() - 11.0f, y, 11.0f, ledH);
        const bool on = i <= lit;
        g.setColour (on ? ledGreen : ledGreenOff);
        g.fillRoundedRectangle (led, 1.0f);
        if (on)
        {
            g.setColour (ledGreen.withAlpha (0.25f));
            g.fillRoundedRectangle (led.expanded (2.0f), 2.0f);
        }
        g.setColour (legend.withAlpha (0.85f));
        const float st = steps[(size_t) i];
        g.drawText (st == 0.0f ? juce::String ("0") : "-" + juce::String (st, st == std::floor (st) ? 0 : 1),
                    juce::Rectangle<float> (b.getX() - 8.0f, y - 3.0f, b.getWidth() - 10.0f, ledH + 6.0f),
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
        k.limOn = std::make_unique<PanelToggle> (st, id ("lim_on"), juce::StringArray { "off", "on" }, std::vector<int> { 0, 1 });

        for (auto* comp : std::initializer_list<juce::Component*> { k.output.get(), k.ratio.get(), k.threshold.get(), k.attack.get(),
                                                                     k.release.get(), k.preset.get(), k.limiter.get(), k.mode.get(),
                                                                     k.limOn.get(), &k.meter })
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
    for (auto* comp : std::initializer_list<juce::Component*> { &calSlider, &colourBox, &loadProfileButton,
                                                                 &defaultsButton, &loadNamButton, &clearNamButton })
        setupPanel.addAndMakeVisible (comp);
    calAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (st, ParamIds::cal, calSlider);
    colourAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (st, ParamIds::colour, colourBox);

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
    updateLinkedLook (true);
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
    // Printed legends exactly as on the hardware panel (positions are dial / 10). The value readout shows the fitted value.
    using S = PanelKnob::Scale;
    for (auto& k : ch)
    {
        k.output->setScale (S { { 0.0f, "-6" }, { 0.2f, "-3" }, { 0.275f, "0" }, { 0.35f, "+2" }, { 0.5f, "+5" }, { 0.65f, "+7" }, { 0.8f, "+9" }, { 1.0f, "+10" } });
        k.ratio->setScale (S { { 0.0f, "1.6:1" }, { 0.2f, "1.8:1" }, { 0.4f, "3:1" }, { 0.6f, "6:1" }, { 0.8f, "15:1" }, { 1.0f, "20:1" } });
        k.threshold->setScale (S { { 0.0f, "off" }, { 0.2f, "+16" }, { 0.35f, "+10" }, { 0.5f, "+7" }, { 0.65f, "+3" }, { 0.8f, "-5" }, { 1.0f, "-10" } });
        k.attack->setScale (S { { 0.0f, ".2" }, { 0.2f, ".4" }, { 0.35f, "2" }, { 0.5f, "6" }, { 0.65f, "25" }, { 0.8f, "50" }, { 1.0f, "70" } });
        k.release->setScale (S { { 0.0f, ".07" }, { 0.2f, ".08" }, { 0.35f, ".15" }, { 0.5f, ".25" }, { 0.65f, ".8" }, { 0.8f, "1.5" }, { 1.0f, "2" } });
        k.limiter->setScale (S { { 0.0f, "off" }, { 0.2f, "+21" }, { 0.35f, "+12" }, { 0.5f, "+8" }, { 0.65f, "+5" }, { 0.8f, "+2" }, { 1.0f, "0" } });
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
static constexpr float chanX[2] = { 168.0f, 686.0f };
static constexpr float rowTop = 86.0f, rowBottom = 194.0f;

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
        place (*k.ratio, x0 + 152.0f, rowTop, kw, kh, off);
        place (*k.threshold, x0 + 256.0f, rowTop, kw, kh, off);
        place (*k.attack, x0 + 48.0f, rowBottom, kw, kh, off);
        place (*k.release, x0 + 152.0f, rowBottom, kw, kh, off);
        place (*k.preset, x0 + 256.0f, rowBottom, kw, kh, off);
        place (*k.limiter, x0 + 448.0f, rowTop, kw, kh, off);
        k.meter.setBounds (juce::Rectangle<float> (40.0f, 92.0f).withCentre ({ x0 + 330.0f, rowTop - 2.0f }).toNearestInt());
        place (*k.mode, x0 + 332.0f, rowBottom - 4.0f, 50.0f, 62.0f, 0.0f);
        place (*k.limOn, x0 + 384.0f, rowTop + 16.0f, 50.0f, 62.0f, 0.0f);   // under the lim LED, like the unit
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

juce::Rectangle<float> Vca2bPanel::powerSwitchBounds() const { return juce::Rectangle<float> (60.0f, 60.0f).withCentre ({ 1214.0f, rowBottom - 6.0f }); }
juce::Rectangle<float> Vca2bPanel::setupBounds() const { return { 1184.0f, 248.0f, 60.0f, 16.0f }; }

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
    else if (setupOpen && ! setupPanel.getBounds().toFloat().contains (e.position))
    {
        setupOpen = false;
        updateSetup();
    }
}

void Vca2bPanel::timerCallback()
{
    // Linked in L/R: channel 1 sets both sides. Mirror its knobs onto channel 2, so unlinking starts from the same settings.
    const bool shared = updateLinkedLook();
    if (shared)
        for (auto* name : { "output", "ratio", "threshold", "attack", "release", "preset", "mode", "limiter", "lim_on" })
            if (auto* src = proc.params.getParameter (ParamIds::ch (0, name)))
                if (auto* dst = proc.params.getParameter (ParamIds::ch (1, name)))
                    if (std::abs (src->getValue() - dst->getValue()) > 1.0e-4f)
                    {
                        dst->beginChangeGesture();
                        dst->setValueNotifyingHost (src->getValue());
                        dst->endChangeGesture();
                    }
    for (int c = 0; c < 2; ++c)
    {
        auto& k = ch[(size_t) c];
        k.meter.setGr (proc.getGainReduction (c));
        const bool lim = proc.isLimiting (c);
        if (lim != k.limLed)
        {
            k.limLed = lim;
            repaint (juce::Rectangle<int> (30, 30).withCentre ({ (int) chanX[c] + 384, (int) rowTop - 36 }));
        }
    }
}

void Vca2bPanel::paintChannel (juce::Graphics& g, int c, float x0)
{
    const auto n = juce::String (c + 1);
    g.setColour (legend);
    g.setFont (VcaLook::font (10.5f, true));
    g.drawText (c == 1 && ch2Shared ? juce::String ("COMPRESSOR 2: LINKED TO 1") : "COMPRESSOR " + n,
                juce::Rectangle<float> (x0 + 32.0f, 18.0f, 240.0f, 14.0f), juce::Justification::centred);
    g.drawText ("LIMITER " + n, juce::Rectangle<float> (x0 + 366.0f, 18.0f, 100.0f, 14.0f), juce::Justification::centred);
    g.setColour (legend.withAlpha (0.5f));
    const float gapHalf = c == 1 && ch2Shared ? 92.0f : 52.0f;   // keep the rules clear of a longer title
    g.drawLine (x0 + 20.0f, 25.0f, x0 + 152.0f - gapHalf, 25.0f, 0.8f);
    g.drawLine (x0 + 152.0f + gapHalf, 25.0f, x0 + 284.0f, 25.0f, 0.8f);

    g.setColour (legend);
    g.setFont (VcaLook::font (8.0f));
    g.drawText ("GR dB", juce::Rectangle<float> (x0 + 308.0f, 130.0f, 40.0f, 10.0f), juce::Justification::centred);

    // limiter LED
    const auto ledC = juce::Point<float> (chanX[c] + 384.0f, rowTop - 36.0f);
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
    const auto lc = juce::Point<float> (1214.0f, rowTop - 8.0f);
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
}

// Blue anodised aluminium: vertical light falloff, fine horizontal brushing, a soft sheen and bevelled edges.
juce::Image Vca2bPanel::makeFaceImage (int w, int h)
{
    constexpr int scale = 2;
    const int W = w * scale, H = h * scale;
    juce::Image img (juce::Image::ARGB, W, H, true);
    {
        juce::Graphics g (img);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3270a0), 0.0f, 0.0f, juce::Colour (0xff1d4a74), 0.0f, (float) H, false));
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
            const float amt = (rng.nextFloat() - 0.5f) * 0.035f;   // painted, only faintly brushed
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
        // a little character from Tim's own unit: paint specks, small chips and soft scuffs
        juce::Random wear (1971);
        for (int i = 0; i < W * H / 9000; ++i)
        {
            const float x = wear.nextFloat() * (float) W, y = wear.nextFloat() * (float) H, d = (0.6f + wear.nextFloat() * 1.4f) * scale;
            g.setColour (wear.nextBool() ? juce::Colours::white.withAlpha (0.10f + 0.12f * wear.nextFloat())
                                         : juce::Colours::black.withAlpha (0.08f + 0.10f * wear.nextFloat()));
            g.fillEllipse (x, y, d, d);
        }
        for (int i = 0; i < 14; ++i)
        {
            const float x = wear.nextFloat() * (float) W, y = wear.nextFloat() * (float) H;
            const float rw = (20.0f + wear.nextFloat() * 60.0f) * scale, rh = rw * (0.2f + 0.3f * wear.nextFloat());
            g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.035f), x, y, juce::Colours::white.withAlpha (0.0f), x + rw * 0.5f, y, true));
            g.fillEllipse (x - rw * 0.5f, y - rh * 0.5f, rw, rh);
        }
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
    g.drawText ("TUBE-TONE", juce::Rectangle<float> (32.0f, 95.0f, 150.0f, 30.0f), juce::Justification::centredLeft);
    g.setColour (legend);
    g.drawText ("TUBE-TONE", juce::Rectangle<float> (32.0f, 94.0f, 150.0f, 30.0f), juce::Justification::centredLeft);
    g.setFont (VcaLook::font (10.0f, true));
    g.drawText ("COMPRESSOR   VCA-2B", juce::Rectangle<float> (34.0f, 126.0f, 150.0f, 13.0f), juce::Justification::centredLeft);
    g.setFont (VcaLook::font (10.0f));
    g.drawText ("NORCOAST AUDIO", juce::Rectangle<float> (34.0f, 141.0f, 150.0f, 13.0f), juce::Justification::centredLeft);

    for (int c = 0; c < 2; ++c)
        paintChannel (g, c, chanX[c]);
    paintPower (g);

    if (proc.getNumActiveChannels() < 2)
    {
        g.setColour (panel.withAlpha (0.6f));
        g.fillRect (juce::Rectangle<float> (chanX[1], 10.0f, 470.0f, b.getHeight() - 36.0f));
        g.setColour (dimLegend);
        g.setFont (VcaLook::font (10.0f, true));
        g.drawText ("MONO: CHANNEL 1 ONLY", juce::Rectangle<float> (chanX[1], 130.0f, 470.0f, 16.0f), juce::Justification::centred);
    }
}

//==============================================================================
// Top bar

namespace BarColours
{
    const juce::Colour bg     { 0xff1d1f23 };
    const juce::Colour bgLow  { 0xff131417 };
    const juce::Colour cell   { 0xff2a2d33 };
    const juce::Colour edge   { 0xff3b3f47 };
    const juce::Colour text   { 0xffd7dbe2 };
    const juce::Colour dim    { 0xff8b919c };
    const juce::Colour accent { 0xff5d9cff };
    const juce::Colour warm   { 0xffffb14a };
}

TopBar::BarLook::BarLook()
{
    using namespace BarColours;
    setColour (juce::PopupMenu::backgroundColourId, bg);
    setColour (juce::PopupMenu::textColourId, text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, accent.withAlpha (0.35f));
    setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
    setColour (juce::PopupMenu::headerTextColourId, dim);
    setColour (juce::ComboBox::textColourId, text);
    setColour (juce::ComboBox::arrowColourId, dim);
    setColour (juce::TextButton::textColourOffId, text);
    setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    setColour (juce::Slider::textBoxTextColourId, text);
}

void TopBar::BarLook::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider&)
{
    using namespace BarColours;
    const auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (2.0f);
    const float rad = std::min (r.getWidth(), r.getHeight()) * 0.5f;
    const auto c = r.getCentre();
    juce::Path track, value;
    track.addCentredArc (c.x, c.y, rad - 1.5f, rad - 1.5f, 0.0f, a0, a1, true);
    value.addCentredArc (c.x, c.y, rad - 1.5f, rad - 1.5f, 0.0f, a0, a0 + pos * (a1 - a0), true);
    g.setColour (bgLow);
    g.strokePath (track, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (accent);
    g.strokePath (value, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    const float kr = rad - 5.0f;
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff4a4e57), c.x, c.y - kr, juce::Colour (0xff202227), c.x, c.y + kr, false));
    g.fillEllipse (juce::Rectangle<float> (2 * kr, 2 * kr).withCentre (c));
    const float a = a0 + pos * (a1 - a0);
    g.setColour (text);
    g.drawLine (juce::Line<float> (c.getPointOnCircumference (kr * 0.25f, a), c.getPointOnCircumference (kr * 0.92f, a)), 1.6f);
}

void TopBar::BarLook::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    using namespace BarColours;
    const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const bool on = b.getToggleState();
    g.setColour (on ? accent.withAlpha (0.85f) : (down ? edge : cell).brighter (over ? 0.12f : 0.0f));
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (on ? accent.brighter (0.3f) : edge);
    g.drawRoundedRectangle (r, 3.0f, 1.0f);
}

void TopBar::BarLook::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool)
{
    g.setColour (b.getToggleState() ? juce::Colours::white : (b.isEnabled() ? BarColours::text : BarColours::dim));
    g.setFont (VcaLook::font (10.5f, true));
    g.drawText (b.getButtonText(), b.getLocalBounds(), juce::Justification::centred);
}

void TopBar::BarLook::drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox&)
{
    using namespace BarColours;
    const auto r = juce::Rectangle<float> ((float) w, (float) h).reduced (0.5f);
    g.setColour (bgLow);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (edge);
    g.drawRoundedRectangle (r, 3.0f, 1.0f);
    juce::Path arrow;
    const float ax = (float) w - 10.0f, ay = (float) h * 0.5f;
    arrow.addTriangle (ax - 3.5f, ay - 2.0f, ax + 3.5f, ay - 2.0f, ax, ay + 2.5f);
    g.setColour (dim);
    g.fillPath (arrow);
}

juce::Font TopBar::BarLook::getComboBoxFont (juce::ComboBox&) { return VcaLook::font (11.5f); }
juce::Font TopBar::BarLook::getPopupMenuFont() { return VcaLook::font (13.0f); }
void TopBar::BarLook::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (4, 0, box.getWidth() - 18, box.getHeight());
    label.setFont (getComboBoxFont (box));
}

TopBar::TopBar (Vca2bProcessor& p) : proc (p)
{
    setLookAndFeel (&look);
    auto& st = proc.params;

    for (auto* b : { &prevButton, &nextButton, &saveButton, &aButton, &bButton, &copyButton, &undoButton, &redoButton, &autoButton,
                     &linkButton, &msButton, &keyButton, &matchButton, &setupButton })
        addAndMakeVisible (b);
    for (auto* c : { &presetBox, &hpfBox, &qualityBox, &colourBox })
        addAndMakeVisible (c);

    // presets
    refreshPresetList();
    presetBox.setTextWhenNothingSelected ("Presets");
    presetBox.onChange = [this]
    {
        const int id = presetBox.getSelectedId();
        if (id >= 1 && id <= proc.getNumPrograms())
            proc.setCurrentProgram (id - 1);
        else if (id >= 1000 && id - 1000 < userPresets.size())
            proc.loadPreset (userPresets[id - 1000]);
    };
    prevButton.onClick = [this] { stepPreset (-1); };
    nextButton.onClick = [this] { stepPreset (+1); };
    saveButton.onClick = [this]
    {
        auto folder = Vca2bProcessor::presetFolder();
        folder.createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Save preset", folder.getChildFile ("My preset.vca2b"), "*.vca2b");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == juce::File())
                return;
            f = f.withFileExtension ("vca2b");
            if (proc.savePreset (f))
            {
                refreshPresetList();
                for (int i = 0; i < userPresets.size(); ++i)
                    if (userPresets[i] == f)
                        presetBox.setSelectedId (1000 + i, juce::dontSendNotification);
            }
        });
    };

    // A/B, undo
    aButton.setClickingTogglesState (false);
    bButton.setClickingTogglesState (false);
    aButton.onClick = [this] { proc.selectSlot (0); };
    bButton.onClick = [this] { proc.selectSlot (1); };
    copyButton.onClick = [this] { proc.copySlotToOther(); };
    undoButton.onClick = [this] { proc.undoManager.undo(); };
    redoButton.onClick = [this] { proc.undoManager.redo(); };

    // mini knobs
    const char* ids[] = { ParamIds::inTrim, ParamIds::thd, ParamIds::mix, ParamIds::outTrim };
    const char* names[] = { "IN", "THD", "MIX", "OUT" };
    for (size_t i = 0; i < knobs.size(); ++i)
    {
        auto& k = knobs[i];
        k.name = names[i];
        k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        k.slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        k.slider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        k.slider.setMouseDragSensitivity (180);
        k.slider.onValueChange = [this] { repaint(); };
        addAndMakeVisible (k.slider);
        k.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (st, ids[i], k.slider);
        k.slider.setDoubleClickReturnValue (true, (double) st.getParameter (ids[i])->convertFrom0to1 (st.getParameter (ids[i])->getDefaultValue()));
    }

    // toggles
    auto attachToggle = [this, &st] (juce::TextButton& b, const char* id, const char* tip)
    {
        b.setClickingTogglesState (true);
        b.setTooltip (tip);
        buttonAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (st, id, b));
    };
    attachToggle (autoButton, ParamIds::autoGain, "Auto makeup: learns the level for a few seconds after a change, then holds it");
    attachToggle (linkButton, ParamIds::link, "Stereo link: both channels compress together (off = dual mono)");
    attachToggle (msButton, ParamIds::stereo, "Mid/side: channel 1 compresses the mid, channel 2 the side");
    attachToggle (keyButton, ParamIds::scKey, "External key: the side chain listens to the host's side chain input");
    attachToggle (matchButton, ParamIds::match, "Match: the bypassed signal is level matched to the processed one");

    auto attachBox = [this, &st] (juce::ComboBox& box, const char* id)
    {
        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (st.getParameter (id)))
            box.addItemList (c->choices, 1);
        boxAttachments.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (st, id, box));
    };
    attachBox (hpfBox, ParamIds::scHpf);
    attachBox (qualityBox, ParamIds::quality);
    attachBox (colourBox, ParamIds::colour);
    hpfBox.setTooltip ("Side chain high-pass: stops the low end driving the compressor");
    qualityBox.setTooltip ("Oversampling. Auto runs 2x while you play and 4x when Logic bounces offline");
    colourBox.setTooltip ("Tube colour: the modelled tube stages, your NAM capture, or clean");

    setupButton.onClick = [this] { showSetupMenu(); };
    startTimerHz (30);
}

TopBar::~TopBar() { setLookAndFeel (nullptr); }

void TopBar::refreshPresetList()
{
    presetBox.clear (juce::dontSendNotification);
    presetBox.addSectionHeading ("Factory");
    for (int i = 0; i < proc.getNumPrograms(); ++i)
        presetBox.addItem (proc.getProgramName (i), i + 1);
    userPresets = Vca2bProcessor::presetFolder().findChildFiles (juce::File::findFiles, false, "*.vca2b");
    userPresets.sort();
    if (! userPresets.isEmpty())
    {
        presetBox.addSectionHeading ("Yours");
        for (int i = 0; i < userPresets.size(); ++i)
            presetBox.addItem (userPresets[i].getFileNameWithoutExtension(), 1000 + i);
    }
}

void TopBar::stepPreset (int delta)
{
    juce::Array<int> ids;
    for (int i = 0; i < presetBox.getNumItems(); ++i)
        ids.add (presetBox.getItemId (i));
    if (ids.isEmpty())
        return;
    const int at = ids.indexOf (presetBox.getSelectedId());
    const int next = at < 0 ? 0 : (at + delta + ids.size()) % ids.size();
    presetBox.setSelectedId (ids[next], juce::sendNotification);
}

void TopBar::showSetupMenu()
{
    auto& st = proc.params;
    juce::PopupMenu m, cal;
    const float calNow = st.getRawParameterValue (ParamIds::cal)->load();
    for (int v = -24; v <= -6; v += 2)
        cal.addItem ("0 dBu = " + juce::String (v) + " dBFS", true, std::abs (calNow - (float) v) < 0.5f, [this, v]
        {
            if (auto* p = proc.params.getParameter (ParamIds::cal))
                p->setValueNotifyingHost (p->convertTo0to1 ((float) v));
        });
    m.addSectionHeader ("Level");
    m.addSubMenu ("Calibration: 0 dBu = " + juce::String ((int) calNow) + " dBFS", cal);
    m.addSectionHeader ("Measured profile: " + proc.getProfileName());
    m.addItem ("Load profile...", [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Load a measured profile", juce::File(), "*.json");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            juce::String err;
            if (f.existsAsFile() && ! proc.loadProfile (f.loadFileAsString(), err))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Profile", err);
        });
    });
    m.addItem ("Back to manual defaults", [this] { juce::String err; proc.loadProfile ({}, err); });
    for (int c = 0; c < 2; ++c)
    {
        const auto name = proc.getNamName (c);
        m.addSectionHeader ("NAM capture, channel " + juce::String (c + 1) + ": "
                            + (name.isNotEmpty() ? name : juce::String (c == 1 ? "same as channel 1" : "none")));
        m.addItem ("Load channel " + juce::String (c + 1) + " NAM capture...", c == 0 || proc.getNamName (0).isNotEmpty(), false, [this, c]
        {
            chooser = std::make_unique<juce::FileChooser> ("Load a NAM capture of channel " + juce::String (c + 1), juce::File(), "*.nam");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, c] (const juce::FileChooser& fc)
            {
                const auto f = fc.getResult();
                juce::String err;
                if (f.existsAsFile() && ! proc.loadNamFile (f, err, c))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "NAM capture", err);
            });
        });
        m.addItem ("Clear channel " + juce::String (c + 1) + " capture", name.isNotEmpty(), false, [this, c] { proc.clearNam (c); });
    }
    m.addSeparator();
    m.addItem ("Open preset folder", [] { Vca2bProcessor::presetFolder().createDirectory(); Vca2bProcessor::presetFolder().startAsProcess(); });
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&setupButton));
}

void TopBar::timerCallback()
{
    aButton.setToggleState (proc.getSlot() == 0, juce::dontSendNotification);
    bButton.setToggleState (proc.getSlot() == 1, juce::dontSendNotification);
    copyButton.setButtonText (proc.getSlot() == 0 ? "A>B" : "B>A");
    undoButton.setEnabled (proc.undoManager.canUndo());
    redoButton.setEnabled (proc.undoManager.canRedo());
    keyButton.setAlpha (proc.hasKeyInput() ? 1.0f : 0.55f);
    for (int c = 0; c < 2; ++c)
    {
        auto decay = [] (float& m, float v) { m = std::max (v, m * 0.86f); };
        decay (meters[(size_t) c], proc.takeInputPeak (c));
        decay (meters[(size_t) c + 2], proc.takeOutputPeak (c));
    }
    repaint (knobs[0].slider.getBounds().getUnion (knobs[3].slider.getBounds()).expanded (60, 6));
    repaint (autoButton.getBounds().expanded (2, 8));
}

void TopBar::paint (juce::Graphics& g)
{
    using namespace BarColours;
    const auto b = getLocalBounds().toFloat();
    g.setGradientFill (juce::ColourGradient (bg.brighter (0.06f), 0.0f, 0.0f, bgLow, 0.0f, b.getHeight(), false));
    g.fillRect (b);
    g.setColour (juce::Colours::black);
    g.fillRect (b.withTop (b.getBottom() - 1.0f));
    g.setColour (juce::Colours::white.withAlpha (0.05f));
    g.fillRect (0.0f, 0.0f, b.getWidth(), 1.0f);

    // separators between groups
    g.setColour (edge.withAlpha (0.7f));
    for (float x : { 253.0f, 353.0f, 434.0f, 725.0f, 901.0f, 1071.0f, 1155.0f })
        g.fillRect (x, 9.0f, 1.0f, b.getHeight() - 18.0f);

    // mini knob names and values
    for (size_t i = 0; i < knobs.size(); ++i)
    {
        const auto& k = knobs[i];
        const auto r = k.slider.getBounds().toFloat();
        const auto t = juce::Rectangle<float> (r.getRight() + 2.0f, r.getY() + 2.0f, 28.0f, r.getHeight() - 4.0f);
        g.setColour (dim);
        g.setFont (VcaLook::font (9.5f, true));
        g.drawText (k.name, t.withHeight (t.getHeight() * 0.5f), juce::Justification::bottomLeft);
        g.setColour (text);
        g.setFont (VcaLook::font (11.0f));
        const float v = (float) k.slider.getValue();
        const auto value = i == 1 || i == 2 ? juce::String ((int) std::lround (v)) + "%"
                                            : (v > 0.05f ? "+" : "") + juce::String (v, 1);
        g.drawText (value, t.withTrimmedTop (t.getHeight() * 0.5f), juce::Justification::topLeft);
    }

    // IN and OUT meters under their knobs
    auto meter = [&g] (juce::Rectangle<float> r, float l, float rr)
    {
        for (int c = 0; c < 2; ++c)
        {
            const auto row = juce::Rectangle<float> (r.getX(), r.getY() + (float) c * 3.0f, r.getWidth(), 2.0f);
            g.setColour (bgLow);
            g.fillRect (row);
            const float db = juce::Decibels::gainToDecibels (c == 0 ? l : rr, -60.0f);
            const float f = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
            g.setColour (db > -0.5f ? juce::Colour (0xffff4a3a) : db > -12.0f ? warm : accent);
            g.fillRect (row.withWidth (row.getWidth() * f));
        }
    };
    {
        const auto r0 = knobs[0].slider.getBounds().toFloat();
        meter ({ r0.getX(), b.getBottom() - 7.0f, 66.0f, 5.0f }, meters[0], meters[1]);
        const auto r3 = knobs[3].slider.getBounds().toFloat();
        meter ({ r3.getX(), b.getBottom() - 7.0f, 66.0f, 5.0f }, meters[2], meters[3]);
    }

    // auto makeup readout
    if (autoButton.getToggleState())
    {
        g.setColour (text);
        g.setFont (VcaLook::font (9.5f));
        const float a = proc.getAutoGainDb();
        g.drawText ((a >= 0.05f ? "+" : "") + juce::String (a, 1) + " dB", autoButton.getBounds().toFloat().translated (0.0f, 17.0f).withHeight (10.0f),
                    juce::Justification::centred);
    }

    // small labels above the combo boxes
    g.setColour (dim);
    g.setFont (VcaLook::font (8.5f, true));
    for (auto* c : { &hpfBox, &qualityBox, &colourBox })
    {
        const auto r = c->getBounds().toFloat();
        const juce::String name = c == &hpfBox ? "SC HPF" : c == &qualityBox ? "QUALITY" : "COLOUR";
        g.drawText (name, juce::Rectangle<float> (r.getX() + 2.0f, 2.0f, r.getWidth(), 10.0f), juce::Justification::centredLeft);
    }
}

void TopBar::resized()
{
    auto at = [] (juce::Component& c, int x, int w, int yy = 11, int hh = 24) { c.setBounds (x, yy, w, hh); };
    at (prevButton, 10, 20);
    at (presetBox, 32, 150);
    at (nextButton, 184, 20);
    at (saveButton, 208, 40);
    at (aButton, 258, 26);
    at (bButton, 286, 26);
    at (copyButton, 314, 34);
    at (undoButton, 358, 34);
    at (redoButton, 394, 34);
    for (size_t i = 0; i < knobs.size(); ++i)
        knobs[i].slider.setBounds (440 + (int) i * 58, 5, 28, 28);
    at (autoButton, 674, 46, 7, 18);
    at (linkButton, 730, 42);
    at (msButton, 774, 42);
    at (hpfBox, 822, 76, 14, 22);
    at (keyButton, 906, 40);
    at (matchButton, 948, 48);
    at (qualityBox, 1004, 64, 14, 22);
    at (colourBox, 1076, 74, 14, 22);
    at (setupButton, 1196, 64);
}

//==============================================================================
Vca2bEditor::Vca2bEditor (Vca2bProcessor& p) : AudioProcessorEditor (p), bar (p), panel (p)
{
    addAndMakeVisible (bar);
    addAndMakeVisible (panel);
    addMouseListener (this, true);   // every click starts a new undo step
    setSize (Vca2bPanel::panelWidth, Vca2bPanel::panelHeight + TopBar::height);
}

void Vca2bEditor::resized()
{
    auto r = getLocalBounds();
    bar.setBounds (r.removeFromTop (TopBar::height));
    panel.setBounds (r);
}

void Vca2bEditor::mouseDown (const juce::MouseEvent&)
{
    if (auto* p = dynamic_cast<Vca2bProcessor*> (&processor))
        p->undoManager.beginNewTransaction();
}

bool Vca2bPanel::updateLinkedLook (bool force)
{
    const bool shared = proc.params.getRawParameterValue (ParamIds::link)->load() > 0.5f
                        && proc.params.getRawParameterValue (ParamIds::stereo)->load() < 0.5f;
    if (force || shared != ch2Shared)
    {
        ch2Shared = shared;
        for (auto* comp : ch[1].all())
        {
            comp->setEnabled (! shared);
            comp->setAlpha (shared ? 0.35f : 1.0f);
        }
        repaint();
    }
    return shared;
}
