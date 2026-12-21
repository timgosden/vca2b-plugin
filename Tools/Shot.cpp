// Renders the panel to a PNG so the look can be checked without a host.
#include "../Source/PluginEditor.h"

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    Vca2bProcessor proc;
    auto set = [&proc] (const juce::String& id, float v)
    {
        if (auto* p = proc.params.getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 (v));
    };
    // a plausible vocal setting so the knobs aren't all parked at zero
    set ("c1_threshold", 6.0f); set ("c1_ratio", 3.5f); set ("c1_attack", 4.0f); set ("c1_release", 5.0f); set ("c1_output", 3.0f);
    set ("c2_threshold", 6.0f); set ("c2_ratio", 3.5f); set ("c2_attack", 4.0f); set ("c2_release", 5.0f); set ("c2_output", 3.0f);
    set ("c1_limiter", 4.0f); set ("c2_limiter", 4.0f); set ("c2_preset", 2.0f); set ("c2_mode", 1.0f);

    set ("mix", 80.0f); set ("auto_gain", 1.0f); set ("sc_hpf", 2.0f); set ("in_trim", 2.0f);
    Vca2bEditor editor (proc);
    const auto image = editor.createComponentSnapshot (editor.getLocalBounds(), false, 2.0f);
    juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argc > 1 ? argv[1] : "panel.png"));
    out.deleteFile();
    juce::FileOutputStream stream (out);
    juce::PNGImageFormat().writeImageToStream (image, stream);
    return 0;
}
