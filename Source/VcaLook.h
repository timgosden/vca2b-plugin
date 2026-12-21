#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Flat take on a 2U blue tube compressor panel: blue anodised face, white legends,
// black pointer knobs, chrome bat toggles, green LED gain reduction meters, red jewel lamp.
namespace VcaColours
{
    const juce::Colour panel     { 0xff285f8c };
    const juce::Colour panelEdge { 0xff1d4a70 };
    const juce::Colour legend    { 0xffeeece4 };
    const juce::Colour dimLegend { 0xffb8c8d6 };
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
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff1a3a58));
        setColour (juce::PopupMenu::textColourId, legend);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff3a78a8));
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

        const auto a = startAngle + pos * (endAngle - startAngle);

        // round base skirt, like the unit's knobs: a plain black disc under the fluted cap
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a3b3f), c.x - r, c.y - r, juce::Colour (0xff060607), c.x + r * 0.6f, c.y + r, false));
        g.fillEllipse (circle (r));
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawEllipse (circle (r - 0.6f), 0.8f);

        // fluted seven-lobe star cap that turns with the knob
        const float cr = r * 0.92f;
        juce::Path star;
        constexpr int lobes = 7, pts = 140;
        for (int i = 0; i <= pts; ++i)
        {
            const float t = (float) i * juce::MathConstants<float>::twoPi / (float) pts;
            const float rr = cr * (0.86f + 0.14f * std::cos ((float) lobes * (t - a)));
            const auto pt = c.getPointOnCircumference (rr, t);
            if (i == 0) star.startNewSubPath (pt); else star.lineTo (pt);
        }
        star.closeSubPath();
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillPath (star, juce::AffineTransform::translation (0.8f, 1.4f));
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff35363a), c.x - cr * 0.6f, c.y - cr * 0.7f, juce::Colour (0xff070708), c.x + cr * 0.5f, c.y + cr * 0.8f, false));
        g.fillPath (star);
        // lobe flutes: lighter on the side facing the light (top left)
        for (int k = 0; k < lobes; ++k)
        {
            const float t = a + (float) k * juce::MathConstants<float>::twoPi / (float) lobes;
            const float lit = 0.5f + 0.5f * std::cos (t + juce::MathConstants<float>::pi * 0.25f);
            g.setColour (juce::Colours::white.withAlpha (0.03f + 0.13f * lit * lit));
            g.drawLine ({ c.getPointOnCircumference (cr * 0.55f, t), c.getPointOnCircumference (cr * 0.97f, t) }, 2.2f);
        }
        g.setColour (juce::Colours::white.withAlpha (0.14f));
        g.strokePath (star, juce::PathStrokeType (0.8f));
        // satin top with a soft highlight
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.13f), c.x - cr * 0.3f, c.y - cr * 0.4f,
                                                 juce::Colours::white.withAlpha (0.0f), c.x - cr * 0.3f + cr * 0.6f, c.y - cr * 0.4f, true));
        g.fillEllipse (circle (cr * 0.62f, -cr * 0.22f, -cr * 0.3f));

        // white pointer line from near the centre to the edge, a little worn
        juce::Path p;
        p.addRoundedRectangle (-1.6f, -cr * 0.86f, 3.2f, cr * 0.66f, 1.0f);
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillPath (p, juce::AffineTransform::rotation (a).translated (c.translated (0.6f, 0.9f)));
        g.setColour (juce::Colour (0xffece8dc));
        g.fillPath (p, juce::AffineTransform::rotation (a).translated (c));
        g.setColour (juce::Colour (0xff8a867c).withAlpha (0.5f));
        g.fillEllipse (juce::Rectangle<float> (1.4f, 1.2f).withCentre (c.getPointOnCircumference (cr * 0.6f, a).translated (0.4f, 0.0f)));
    }

    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        g.fillAll (findColour (juce::PopupMenu::backgroundColourId));
        g.setColour (VcaColours::dimLegend.withAlpha (0.3f));
        g.drawRect (0, 0, w, h);
    }
};
