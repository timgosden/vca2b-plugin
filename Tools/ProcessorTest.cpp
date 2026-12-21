// Offline checks of the plugin processor: runs it like a host would and fails loudly on problems.
//   VCA2BTest [path/to/model.nam]
#include "../Source/PluginProcessor.h"
#include "../Source/NamStage.h"

static int failures = 0;
#define CHECK(cond, msg) do { if (! (cond)) { ++failures; std::printf ("FAIL: %s\n", msg); } else std::printf ("ok:   %s\n", msg); } while (0)

static void setParam (Vca2bProcessor& p, const juce::String& id, float v)
{
    auto* prm = p.params.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}

// Runs a signal through in blocks of varying size; returns output.
static juce::AudioBuffer<float> run (Vca2bProcessor& p, const juce::AudioBuffer<float>& in, int maxBlock, juce::Random& rng)
{
    juce::AudioBuffer<float> out (in);
    juce::MidiBuffer midi;
    for (int pos = 0; pos < in.getNumSamples();)
    {
        const int n = std::min (in.getNumSamples() - pos, 1 + rng.nextInt (maxBlock));
        juce::AudioBuffer<float> view (out.getArrayOfWritePointers(), out.getNumChannels(), pos, n);
        p.processBlock (view, midi);
        pos += n;
    }
    return out;
}

static bool finite (const juce::AudioBuffer<float>& b)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (! std::isfinite (b.getSample (c, i)) || std::abs (b.getSample (c, i)) > 16.0f)
                return false;
    return true;
}

static juce::AudioBuffer<float> testSignal (int ch, int n, double sr, juce::Random& rng)
{
    juce::AudioBuffer<float> b (ch, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const float env = (std::fmod (t, 1.0) < 0.5) ? 0.7f : 0.05f;       // loud/quiet bursts
        const float s = env * (float) std::sin (2.0 * M_PI * 220.0 * t) + 0.02f * (rng.nextFloat() - 0.5f);
        for (int c = 0; c < ch; ++c)
            b.setSample (c, i, c == 0 ? s : 0.8f * s);
    }
    return b;
}

// Max abs difference between out and in delayed by 'lat' samples (skipping the start).
static float delayedDiff (const juce::AudioBuffer<float>& in, const juce::AudioBuffer<float>& out, int lat, int skip)
{
    float m = 0.0f;
    for (int c = 0; c < in.getNumChannels(); ++c)
        for (int i = skip; i < in.getNumSamples(); ++i)
            m = std::max (m, std::abs (out.getSample (c, i) - in.getSample (c, i - lat)));
    return m;
}

// "--render in.f32 out.f32 rate channels id=value ...": run raw float32 interleaved audio through the whole
// plugin (not just the engine) with parameters by id, for chasing things heard in the DAW.
static int renderThroughPlugin (int argc, char** argv)
{
    juce::MemoryBlock mb;
    if (! juce::File (argv[2]).loadFileAsData (mb)) { std::cerr << "cannot read input\n"; return 1; }
    const double sr = juce::String (argv[4]).getDoubleValue();
    const int chans = juce::String (argv[5]).getIntValue();
    const int n = (int) (mb.getSize() / sizeof (float)) / chans;
    const auto* data = static_cast<const float*> (mb.getData());
    juce::AudioBuffer<float> in (chans, n);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < chans; ++c)
            in.setSample (c, i, data[i * chans + c]);
    Vca2bProcessor p;
    const auto set = chans == 2 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::mono();
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (set);
    layout.inputBuses.add (juce::AudioChannelSet::disabled());
    layout.outputBuses.add (set);
    p.setBusesLayout (layout);
    p.setRateAndBufferSizeDetails (sr, 512);
    p.prepareToPlay (sr, 512);
    for (int i = 6; i < argc; ++i)
    {
        const auto kv = juce::StringArray::fromTokens (argv[i], "=", "");
        if (auto* prm = p.params.getParameter (kv[0]))
            prm->setValueNotifyingHost (prm->convertTo0to1 (kv[1].getFloatValue()));
        else
            std::cerr << "no parameter " << kv[0] << "\n";
    }
    juce::Random rng (1);
    const auto out = run (p, in, 512, rng);
    std::vector<float> flat ((size_t) (n * chans));
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < chans; ++c)
            flat[(size_t) (i * chans + c)] = out.getSample (c, i);
    juce::File (argv[3]).replaceWithData (flat.data(), flat.size() * sizeof (float));
    std::cout << "GR " << p.getGainReduction (0) << " dB, latency " << p.getLatencySamples() << "\n";
    return 0;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc > 5 && juce::String (argv[1]) == "--render")
        return renderThroughPlugin (argc, argv);
    juce::Random rng (3);
    const juce::File nam = argc > 1 ? juce::File (argv[1]) : juce::File();

    // Rate bridge: identity in the middle must come out as a pure delay of exactly the reported latency.
    for (auto [host, model] : { std::pair { 44100.0, 48000.0 }, { 96000.0, 48000.0 }, { 88200.0, 48000.0 }, { 48000.0, 44100.0 } })
    {
        RateBridge br;
        br.prepare (host, model, 512);
        const int n = (int) host;
        std::vector<float> x ((size_t) n), y ((size_t) n);
        for (int i = 0; i < n; ++i)
            x[(size_t) i] = (float) (0.5 * std::sin (2.0 * M_PI * 997.0 * i / host) + 0.3 * std::sin (2.0 * M_PI * 5003.0 * i / host));
        y = x;
        for (int pos = 0; pos < n;)
        {
            const int b = std::min (n - pos, 1 + rng.nextInt (512));
            br.process (y.data() + pos, b, [] (float*, int) {});
            pos += b;
        }
        const int lat = br.getLatencySamples();
        float err = 0.0f;
        for (int i = lat + 200; i < n; ++i)
            err = std::max (err, std::abs (y[(size_t) i] - x[(size_t) (i - lat)]));
        CHECK (err < 0.01f, ("rate bridge " + juce::String (host) + " -> " + juce::String (model) + ": pure delay of " + juce::String (lat)
                             + " samples (max error " + juce::String (err, 5) + ")").toRawUTF8());
    }

    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int chans : { 2, 1 })
        {
            const auto tag = juce::String (sr / 1000.0, 1) + "k " + (chans == 2 ? "stereo" : "mono");
            Vca2bProcessor p;
            const auto set = chans == 2 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::mono();
            juce::AudioProcessor::BusesLayout layout;
            layout.inputBuses.add (set);
            layout.inputBuses.add (juce::AudioChannelSet::disabled());   // side chain, as a host without one
            layout.outputBuses.add (set);
            CHECK (p.setBusesLayout (layout), (tag + ": layout accepted").toRawUTF8());
            const int block = 512;
            p.setRateAndBufferSizeDetails (sr, block);
            p.prepareToPlay (sr, block);
            const auto in = testSignal (chans, (int) (sr * 3), sr, rng);

            // heavy compression, fastest times, limiter on, makeup up
            for (int c = 0; c < 2; ++c)
            {
                setParam (p, ParamIds::ch (c, "threshold"), 9.0f);
                setParam (p, ParamIds::ch (c, "ratio"), 10.0f);
                setParam (p, ParamIds::ch (c, "attack"), 0.0f);
                setParam (p, ParamIds::ch (c, "release"), 0.0f);
                setParam (p, ParamIds::ch (c, "limiter"), 8.0f);
                setParam (p, ParamIds::ch (c, "lim_on"), 1.0f);
                setParam (p, ParamIds::ch (c, "output"), 10.0f);
            }
            // ends inside a loud burst, so the meter reads the reduction while it is happening
            auto out = run (p, testSignal (chans, (int) (sr * 2.4), sr, rng), block, rng);
            CHECK (finite (out), (tag + ": heavy settings stay finite").toRawUTF8());
            CHECK (p.getGainReduction (0) > 3.0f, (tag + ": compressing (GR " + juce::String (p.getGainReduction (0), 1) + " dB)").toRawUTF8());

            // every preset
            setParam (p, "c1_mode", 1.0f);
            bool allFinite = true;
            for (int k = 0; k < 6; ++k)
            {
                setParam (p, "c1_preset", (float) k);
                allFinite &= finite (run (p, in, block, rng));
            }
            CHECK (allFinite, (tag + ": all six presets finite").toRawUTF8());

            // power off (the bypass): output equals input delayed by the reported latency
            const int lat = p.getLatencySamples();
            setParam (p, ParamIds::power, 0.0f);
            run (p, in, block, rng);   // let the crossfade finish
            out = run (p, in, block, rng);
            const float diff = delayedDiff (in, out, lat, lat + 10);
            CHECK (diff < 1.0e-5f, (tag + ": power off is the input delayed by latency " + juce::String (lat) + " (diff " + juce::String (diff) + ")").toRawUTF8());
            setParam (p, ParamIds::power, 1.0f);

            // mix at 0 is the dry signal, latency matched, even with heavy settings
            setParam (p, ParamIds::mix, 0.0f);
            run (p, in, block, rng);
            out = run (p, in, block, rng);
            CHECK (delayedDiff (in, out, lat, lat + 10) < 1.0e-5f, (tag + ": mix 0 is the dry signal").toRawUTF8());
            setParam (p, ParamIds::mix, 100.0f);

            // 4x quality keeps the same latency and stays finite
            setParam (p, ParamIds::quality, 1.0f);
            out = run (p, in, block, rng);
            CHECK (finite (out) && p.getLatencySamples() == lat, (tag + ": 4x quality, same latency").toRawUTF8());
            setParam (p, ParamIds::quality, 0.0f);
            out = run (p, in, block, rng);
            CHECK (finite (out), (tag + ": back to 2x").toRawUTF8());

            // auto makeup learns, then holds: output loudness ends up near the input's
            for (int c = 0; c < 2; ++c)
            {
                setParam (p, ParamIds::ch (c, "threshold"), 7.0f);
                setParam (p, ParamIds::ch (c, "ratio"), 5.0f);
                setParam (p, ParamIds::ch (c, "limiter"), 0.0f);
                setParam (p, ParamIds::ch (c, "output"), 0.0f);
                setParam (p, ParamIds::ch (c, "mode"), 0.0f);
            }
            setParam (p, ParamIds::autoGain, 1.0f);
            run (p, in, block, rng);
            run (p, in, block, rng);
            const float held = p.getAutoGainDb();
            out = run (p, in, block, rng);
            const float lvl = juce::Decibels::gainToDecibels (out.getRMSLevel (0, 0, out.getNumSamples()) / in.getRMSLevel (0, 0, in.getNumSamples()));
            CHECK (held > 1.0f && std::abs (p.getAutoGainDb() - held) < 0.01f && std::abs (lvl) < 1.5f,
                   (tag + ": auto makeup holds at " + juce::String (held, 1) + " dB (output vs input " + juce::String (lvl, 1) + " dB)").toRawUTF8());
            setParam (p, ParamIds::autoGain, 0.0f);

            // compressor and limiter off, unity output: close to unity gain at low level
            for (int c = 0; c < 2; ++c)
            {
                setParam (p, ParamIds::ch (c, "threshold"), 0.0f);
                setParam (p, ParamIds::ch (c, "limiter"), 0.0f);
                setParam (p, ParamIds::ch (c, "output"), 0.0f);
                setParam (p, ParamIds::ch (c, "mode"), 0.0f);
            }
            juce::AudioBuffer<float> quiet (chans, (int) sr);
            for (int i = 0; i < quiet.getNumSamples(); ++i)
                for (int c = 0; c < chans; ++c)
                    quiet.setSample (c, i, 0.05f * (float) std::sin (2.0 * M_PI * 1000.0 * i / sr));
            out = run (p, quiet, block, rng);
            const float g = out.getRMSLevel (0, quiet.getNumSamples() / 2, quiet.getNumSamples() / 2)
                          / quiet.getRMSLevel (0, quiet.getNumSamples() / 2, quiet.getNumSamples() / 2);
            CHECK (std::abs (juce::Decibels::gainToDecibels (g)) < 0.2f, (tag + ": unity gain with compression off (" + juce::String (juce::Decibels::gainToDecibels (g), 3) + " dB)").toRawUTF8());

            // M/S with the compressor off is still close to unity
            if (chans == 2)
            {
                setParam (p, ParamIds::stereo, 1.0f);
                out = run (p, quiet, block, rng);
                const float gm = out.getRMSLevel (1, quiet.getNumSamples() / 2, quiet.getNumSamples() / 2)
                               / quiet.getRMSLevel (1, quiet.getNumSamples() / 2, quiet.getNumSamples() / 2);
                CHECK (std::abs (juce::Decibels::gainToDecibels (gm)) < 0.2f, (tag + ": M/S unity with compression off").toRawUTF8());
                setParam (p, ParamIds::stereo, 0.0f);
            }

            // silence in, silence out (no DC, no denormal noise)
            juce::AudioBuffer<float> silent (chans, (int) sr);
            silent.clear();
            out = run (p, silent, block, rng);
            CHECK (out.getMagnitude (0, out.getNumSamples() / 2, out.getNumSamples() / 2) < 1.0e-6f, (tag + ": silence stays silent").toRawUTF8());

            // linked in L/R: channel 1's knobs set both sides; unlinked: channels independent. No parameter is rewritten.
            setParam (p, "c1_ratio", 7.0f);
            if (chans == 2)
            {
                setParam (p, ParamIds::link, 1.0f);
                setParam (p, "c1_threshold", 9.0f);
                setParam (p, "c2_threshold", 0.0f);
                juce::AudioBuffer<float> same (2, (int) sr);
                for (int i = 0; i < same.getNumSamples(); ++i)
                    same.setSample (0, i, 0.5f * std::sin (0.05f * (float) i)), same.setSample (1, i, same.getSample (0, i));
                out = run (p, same, block, rng);
                const int h = out.getNumSamples() / 2;
                const float d = std::abs (juce::Decibels::gainToDecibels (out.getRMSLevel (0, h, h) / out.getRMSLevel (1, h, h)));
                CHECK (d < 0.05f, (tag + ": linked, channel 1 sets both").toRawUTF8());
                CHECK (std::abs (p.params.getRawParameterValue ("c2_threshold")->load()) < 0.01f, (tag + ": link leaves channel 2 knobs alone").toRawUTF8());
                setParam (p, ParamIds::link, 0.0f);
                out = run (p, same, block, rng);
                const float d2 = std::abs (juce::Decibels::gainToDecibels (out.getRMSLevel (0, h, h) / out.getRMSLevel (1, h, h)));
                CHECK (d2 > 1.0f, (tag + ": unlinked channels independent").toRawUTF8());
                // limiter switch: off ignores the dial
                setParam (p, "c1_threshold", 0.0f);
                setParam (p, "c1_limiter", 10.0f);
                setParam (p, "c1_lim_on", 0.0f);
                out = run (p, same, block, rng);
                const float offLvl = out.getRMSLevel (0, h, h);
                setParam (p, "c1_lim_on", 1.0f);
                out = run (p, same, block, rng);
                CHECK (out.getRMSLevel (0, h, h) < offLvl * 0.7f, (tag + ": limiter switch on limits").toRawUTF8());
                // the limiter watches the output: turning the output knob up must not lift the limited level much
                const float limLvl = out.getMagnitude (0, h, h);
                setParam (p, "c1_output", 10.0f);
                out = run (p, same, block, rng);
                const float upDb = juce::Decibels::gainToDecibels (out.getMagnitude (0, h, h) / limLvl);
                CHECK (upDb < 2.0f, (tag + ": limiter holds the output level (rose " + juce::String (upDb, 1) + " dB with +10 output)").toRawUTF8());
                // and auto makeup cannot push past it either
                setParam (p, "c1_output", 0.0f);
                setParam (p, ParamIds::autoGain, 1.0f);
                out = run (p, same, block, rng);
                out = run (p, same, block, rng);
                out = run (p, same, block, rng);
                out = run (p, same, block, rng);
                const float autoDb = juce::Decibels::gainToDecibels (out.getMagnitude (0, h, h) / limLvl);
                CHECK (autoDb < 3.0f, (tag + ": limiter holds with auto makeup (rose " + juce::String (autoDb, 1) + " dB)").toRawUTF8());
                setParam (p, ParamIds::autoGain, 0.0f);
                setParam (p, "c1_lim_on", 0.0f);
                setParam (p, "c1_limiter", 0.0f);
                setParam (p, ParamIds::link, 1.0f);
            }
            // M/S does not touch the link parameter (auval checks this)
            setParam (p, ParamIds::link, 1.0f);
            setParam (p, ParamIds::stereo, 1.0f);
            CHECK (p.params.getRawParameterValue (ParamIds::link)->load() > 0.5f, (tag + ": M/S leaves link alone").toRawUTF8());
            setParam (p, ParamIds::stereo, 0.0f);

            // state round trip
            juce::MemoryBlock state;
            p.getStateInformation (state);
            Vca2bProcessor q;
            q.setStateInformation (state.getData(), (int) state.getSize());
            CHECK (std::abs (q.params.getRawParameterValue ("c1_ratio")->load() - 7.0f) < 0.01f, (tag + ": state restores").toRawUTF8());

            // NAM capture: loads, stays finite, latency matches the bypass path
            if (nam.existsAsFile())
            {
                juce::String err;
                const bool ok = p.loadNamFile (nam, err);
                CHECK (ok, (tag + ": NAM loads " + err).toRawUTF8());
                if (ok)
                {
                    out = run (p, in, block, rng);
                    CHECK (finite (out), (tag + ": NAM output finite").toRawUTF8());
                    const float rmsIn = in.getRMSLevel (0, 0, in.getNumSamples()), rmsOut = out.getRMSLevel (0, 0, out.getNumSamples());
                    CHECK (rmsOut > rmsIn * 0.01f, (tag + ": NAM produces signal (latency " + juce::String (p.getLatencySamples()) + ")").toRawUTF8());
                    setParam (p, ParamIds::power, 0.0f);
                    run (p, in, block, rng);
                    out = run (p, in, block, rng);
                    const int l2 = p.getLatencySamples();
                    CHECK (delayedDiff (in, out, l2, l2 + 10) < 1.0e-5f, (tag + ": power off with NAM is latency matched").toRawUTF8());
                }
            }
        }

    std::printf ("\n%s (%d failures)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
