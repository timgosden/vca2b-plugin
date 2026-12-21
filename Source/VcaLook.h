#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Flat take on a 2U blue tube compressor panel: blue anodised face, white legends,
// black pointer knobs, chrome bat toggles, green LED gain reduction meters, red jewel lamp.
namespace VcaColours
{
    const juce::Colour panel     { 0xff24509f };
    const juce::Colour panelEdge { 0xff1b3f80 };
    const juce::Colour legend    { 0xfff2f4f8 };
    const juce::Colour dimLegend { 0xffb9c6e0 };
    const juce::Colour knob      { 0xff101012 };
    const juce::Colour knobEdge  { 0xff2c2c30 };
    const juce::Colour chrome    { 0xffd9dbe0 };
    const juce::Colour chromeDark{ 0xff8d9097 };
    const juce::Colour ledGreen  { 0xff36f07a };
    const juce::Colour ledGreenOff { 0xff1f4a3c };
    const juce::Colour ledRed    { 0xffff3a2e };
    const juce::Colour ledRedOff { 0xff4a2430 };
    const juce::Colour lamp      { 0xffff2a1c };
}

class VcaLook : public juce::LookAndFeel_V4
{
public:
    VcaLook()
    {
        using namespace VcaColours;
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff1c3768));
        setColour (juce::PopupMenu::textColourId, legend);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff3a6cc4));
        setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
        setColour (juce::TextButton::buttonColourId, panelEdge);
        setColour (juce::TextButton::textColourOffId, legend);
        setColour (juce::ComboBox::backgroundColourId, panelEdge);
        setColour (juce::ComboBox::textColourId, legend);
        setColour (juce::ComboBox::outlineColourId, dimLegend.withAlpha (0.4f));
        setColour (juce::ComboBox::arrowColourId, legend);
        setColour (juce::Label::textColourId, legend);
        setColour (juce::ToggleButton::textColourId, legend);
        setColour (juce::ToggleButton::tickColourId, legend);
        setColour (juce::ToggleButton::tickDisabledColourId, dimLegend);
    }

    static juce::Font font (float size, bool bold = false)
    {
        static const juce::String name = []
        {
            const auto installed = juce::Font::findAllTypefaceNames();
            for (auto* wanted : { "Helvetica Neue", "Helvetica", "Inter", "Arial", "DejaVu Sans" })
                if (installed.contains (wanted))
                    return juce::String (wanted);
            return juce::Font::getDefaultSansSerifFontName();
        }();
        return juce::Font (juce::FontOptions (name, size, bold ? juce::Font::bold : juce::Font::plain));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override
    {
        using namespace VcaColours;
        const auto c = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).getCentre();
        const auto r = (float) juce::jmin (w, h) * 0.5f - 3.0f;
        auto circle = [c] (float rad, float dx = 0.0f, float dy = 0.0f) { return juce::Rectangle<float> (rad * 2.0f, rad * 2.0f).withCentre (c.translated (dx, dy)); };

        // soft drop shadow, light from above left
        for (int i = 4; i >= 1; --i)
        {
            g.setColour (juce::Colours::black.withAlpha (0.09f));
            g.fillEllipse (circle (r + (float) i * 0.9f, 1.5f + i * 0.6f, 2.5f + i * 0.9f));
        }

        // knurled skirt
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff4a4a50), c.x - r, c.y - r, juce::Colour (0xff050506), c.x + r * 0.6f, c.y + r, false));
        g.fillEllipse (circle (r));
        for (int i = 0; i < 60; ++i)
        {
            const float a = (float) i * juce::MathConstants<float>::twoPi / 60.0f;
            const float lit = 0.5f + 0.5f * std::cos (a + juce::MathConstants<float>::pi * 0.25f);   // brighter towards top left
            g.setColour (juce::Colours::white.withAlpha (0.04f + 0.16f * lit * lit));
            g.drawLine ({ c.getPointOnCircumference (r * 0.84f, a), c.getPointOnCircumference (r - 0.8f, a) }, 0.9f);
        }

        // cap: dished black with a soft top-left highlight
        const float cr = r * 0.8f;
        g.setColour (juce::Colours::black.withAlpha (0.6f));
        g.fillEllipse (circle (cr + 1.2f, 0.0f, 0.8f));
        juce::ColourGradient cap (juce::Colour (0xff3c3c42), c.x - cr * 0.45f, c.y - cr * 0.55f, juce::Colour (0xff09090b), c.x + cr * 0.6f, c.y + cr * 0.8f, true);
        g.setGradientFill (cap);
        g.fillEllipse (circle (cr));
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.28f), c.x, c.y - cr, juce::Colours::white.withAlpha (0.0f), c.x, c.y, false));
        g.drawEllipse (circle (cr - 0.6f), 1.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.16f), c.x - cr * 0.35f, c.y - cr * 0.45f,
                                                 juce::Colours::white.withAlpha (0.0f), c.x - cr * 0.35f + cr * 0.55f, c.y - cr * 0.45f, true));
        g.fillEllipse (circle (cr * 0.6f, -cr * 0.3f, -cr * 0.38f));

        // white pointer line, slightly raised
        const auto a = startAngle + pos * (endAngle - startAngle);
        juce::Path p;
        p.addRoundedRectangle (-1.4f, -r + 1.5f, 2.8f, r * 0.62f, 1.4f);
        g.setColour (juce::Colours::black.withAlpha (0.4f));
        g.fillPath (p, juce::AffineTransform::rotation (a).translated (c.translated (0.6f, 0.9f)));
        g.setColour (legend);
        g.fillPath (p, juce::AffineTransform::rotation (a).translated (c));
    }

    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        g.fillAll (findColour (juce::PopupMenu::backgroundColourId));
        g.setColour (VcaColours::dimLegend.withAlpha (0.3f));
        g.drawRect (0, 0, w, h);
    }
};
