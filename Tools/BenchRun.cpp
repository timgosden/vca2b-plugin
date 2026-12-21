// Plugin Doctor style bench: runs this repo's plugin processor offline, the way a host would.
// The same file lives in every Norcoast plugin repo; Tools/bench.py makes the test signals,
// calls this, and analyses the results.
//
//   BenchRun in.wav out.wav [options]
//     --set id=value     parameter in its plain (on-panel) units; repeat as needed
//     --block N          host block size (default 512)
//     --random-blocks    vary the block size at random between 1 and N, as some hosts do
//     --mono             mono in and out instead of stereo
//     --ramp id=a:b      move a parameter from a to b across the file, once per block (zipper test)
//     --offline          tell the plugin it is bouncing (non-realtime)
//     --note p,v,t,d     MIDI note p, velocity v (1-127), start t and length d in seconds; repeat
//     --preroll S        seconds of the input's first sample fed before the file (settles filters)
//     --state-xml F      load this XML as the plugin's saved state first (before any --set)
//     --params           print every parameter id with its range, then exit
//     --state            check that saved state comes back exactly in a fresh instance
// Prints one JSON line: latency in samples, CPU time, peak, and any state-recall mismatches.
// The output wav has the input's rate and is 32-bit float. Mono input is fed to every input channel.
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <chrono>
#include <cstdio>

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
    juce::RangedAudioParameter* findParam (juce::AudioProcessor& p, const juce::String& id)
    {
        for (auto* prm : p.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
                if (r->getParameterID() == id)
                    return r;
        return nullptr;
    }

    struct Note { int pitch, vel; double start, length; };
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    juce::StringArray args;
    for (int i = 1; i < argc; ++i) args.add (argv[i]);

    std::unique_ptr<juce::AudioProcessor> p (createPluginFilter());

    if (args.contains ("--params"))
    {
        for (auto* prm : p->getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
                std::printf ("%s\t%g\t%g\t%g\t%s\n", r->getParameterID().toRawUTF8(), r->getNormalisableRange().start,
                             r->getNormalisableRange().end, r->convertFrom0to1 (r->getDefaultValue()), r->getName (64).toRawUTF8());
        return 0;
    }
    if (args.size() < 2) { std::fprintf (stderr, "usage: BenchRun in.wav out.wav [--set id=value] [--block N] [--offline] [--note p,v,t,d]\n"); return 1; }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (juce::File::getCurrentWorkingDirectory().getChildFile (args[0])));
    if (reader == nullptr) { std::fprintf (stderr, "can't read %s\n", args[0].toRawUTF8()); return 1; }
    const double sr = reader->sampleRate;
    const int n = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> in ((int) reader->numChannels, n);
    reader->read (&in, 0, n, 0, true, true);

    int block = 512;
    double preroll = 0.0;
    bool offline = false, stateTest = false, randomBlocks = false, mono = false;
    juce::String rampId; float rampFrom = 0, rampTo = 0;
    std::vector<std::pair<juce::String, float>> sets;
    std::vector<Note> notes;
    juce::File stateXml;
    for (int i = 2; i < args.size(); ++i)
    {
        if (args[i] == "--set" && i + 1 < args.size())
        {
            const auto kv = args[++i];
            sets.push_back ({ kv.upToFirstOccurrenceOf ("=", false, false), kv.fromFirstOccurrenceOf ("=", false, false).getFloatValue() });
        }
        else if (args[i] == "--block" && i + 1 < args.size()) block = juce::jmax (1, args[++i].getIntValue());
        else if (args[i] == "--preroll" && i + 1 < args.size()) preroll = args[++i].getDoubleValue();
        else if (args[i] == "--offline") offline = true;
        else if (args[i] == "--state-xml" && i + 1 < args.size()) stateXml = juce::File::getCurrentWorkingDirectory().getChildFile (args[++i]);
        else if (args[i] == "--random-blocks") randomBlocks = true;
        else if (args[i] == "--mono") mono = true;
        else if (args[i] == "--ramp" && i + 1 < args.size())
        {
            const auto kv = args[++i];
            rampId = kv.upToFirstOccurrenceOf ("=", false, false);
            const auto r = kv.fromFirstOccurrenceOf ("=", false, false);
            rampFrom = r.upToFirstOccurrenceOf (":", false, false).getFloatValue();
            rampTo = r.fromFirstOccurrenceOf (":", false, false).getFloatValue();
        }
        else if (args[i] == "--state") stateTest = true;
        else if (args[i] == "--note" && i + 1 < args.size())
        {
            auto t = juce::StringArray::fromTokens (args[++i], ",", "");
            if (t.size() == 4) notes.push_back ({ t[0].getIntValue(), t[1].getIntValue(), t[2].getDoubleValue(), t[3].getDoubleValue() });
        }
        else { std::fprintf (stderr, "unknown option %s\n", args[i].toRawUTF8()); return 1; }
    }

    // Main bus stereo (or mono with --mono); any side chain off.
    const auto mainSet = mono ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    auto layout = p->getBusesLayout();
    for (int b = 0; b < layout.inputBuses.size(); ++b)
        layout.inputBuses.getReference (b) = b == 0 ? mainSet : juce::AudioChannelSet::disabled();
    for (int b = 0; b < layout.outputBuses.size(); ++b)
        layout.outputBuses.getReference (b) = b == 0 ? mainSet : juce::AudioChannelSet::disabled();
    if (! p->setBusesLayout (layout))
    {
        if (mono) { std::fprintf (stderr, "mono layout refused\n"); std::printf ("{\"layout_refused\": true}\n"); return 2; }
        p->enableAllBuses();
    }
    juce::RangedAudioParameter* ramp = rampId.isNotEmpty() ? findParam (*p, rampId) : nullptr;
    if (rampId.isNotEmpty() && ramp == nullptr) { std::fprintf (stderr, "no parameter %s\n", rampId.toRawUTF8()); return 1; }
    juce::Random rng (7);

    if (stateXml != juce::File())
    {
        auto xml = juce::XmlDocument::parse (stateXml);
        if (xml == nullptr) { std::fprintf (stderr, "can't parse %s\n", stateXml.getFullPathName().toRawUTF8()); return 1; }
        juce::MemoryBlock mb;
        juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        p->setStateInformation (mb.getData(), (int) mb.getSize());
    }
    for (auto& [id, v] : sets)
    {
        auto* prm = findParam (*p, id);
        if (prm == nullptr) { std::fprintf (stderr, "no parameter %s (try --params)\n", id.toRawUTF8()); return 1; }
        prm->setValueNotifyingHost (prm->convertTo0to1 (v));
    }

    p->setNonRealtime (offline);
    p->setRateAndBufferSizeDetails (sr, block);
    p->prepareToPlay (sr, block);

    const int chans = juce::jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels());
    const int pre = (int) std::lround (preroll * sr);
    juce::AudioBuffer<float> io (chans, pre + n);
    io.clear();
    for (int c = 0; c < juce::jmin (chans, p->getTotalNumInputChannels()); ++c)
    {
        const int src = juce::jmin (c, in.getNumChannels() - 1);
        for (int i = 0; i < pre; ++i) io.setSample (c, i, in.getSample (src, 0));
        io.copyFrom (c, pre, in, src, 0, n);
    }

    juce::MidiBuffer all;
    for (auto& nt : notes)
    {
        const int on = pre + (int) std::lround (nt.start * sr), off = on + (int) std::lround (nt.length * sr);
        all.addEvent (juce::MidiMessage::noteOn (1, nt.pitch, (juce::uint8) nt.vel), on);
        all.addEvent (juce::MidiMessage::noteOff (1, nt.pitch), off);
    }

    double busy = 0.0, worstBlock = 0.0;
    for (int pos = 0, len = 0; pos < io.getNumSamples(); pos += len)
    {
        len = juce::jmin (randomBlocks ? 1 + rng.nextInt (block) : block, io.getNumSamples() - pos);
        if (ramp != nullptr && pos >= pre)
            ramp->setValueNotifyingHost (ramp->convertTo0to1 (rampFrom + (rampTo - rampFrom) * (float) (pos - pre) / (float) n));
        juce::AudioBuffer<float> view (io.getArrayOfWritePointers(), chans, pos, len);
        juce::MidiBuffer midi;
        for (const auto m : all)
            if (m.samplePosition >= pos && m.samplePosition < pos + len)
                midi.addEvent (m.getMessage(), m.samplePosition - pos);
        const auto t0 = std::chrono::steady_clock::now();
        p->processBlock (view, midi);
        const double dt = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        busy += dt;
        if (pos >= pre) worstBlock = juce::jmax (worstBlock, dt / (len / sr));
    }

    juce::AudioBuffer<float> out (juce::jmax (1, p->getTotalNumOutputChannels()), n);
    for (int c = 0; c < out.getNumChannels(); ++c) out.copyFrom (c, 0, io, c, pre, n);

    juce::WavAudioFormat wav;
    const juce::File outFile = juce::File::getCurrentWorkingDirectory().getChildFile (args[1]);
    outFile.deleteFile();
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (outFile), sr,
                                                                          (unsigned) out.getNumChannels(), 32, {}, 0));
    if (writer == nullptr) { std::fprintf (stderr, "can't write %s\n", args[1].toRawUTF8()); return 1; }
    writer->writeFromAudioSampleBuffer (out, 0, n);
    writer.reset();

    juce::String mismatches;
    if (stateTest)
    {
        juce::MemoryBlock state;
        p->getStateInformation (state);
        std::unique_ptr<juce::AudioProcessor> q (createPluginFilter());
        q->setStateInformation (state.getData(), (int) state.getSize());
        // Some plugins finish a restore on the message thread (an AsyncUpdater); a host's message
        // loop would run it straight after, so run it here too.
        if (auto* au = dynamic_cast<juce::AsyncUpdater*> (q.get()))
            au->handleUpdateNowIfNeeded();
        // The saved state must also survive a second save unchanged.
        juce::MemoryBlock again;
        q->getStateInformation (again);
        if (again != state)
            mismatches << (mismatches.isEmpty() ? "" : ",") << "\"(saved state differs after a reload)\"";
        for (auto* prm : p->getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
                if (auto* r2 = findParam (*q, r->getParameterID()))
                    if (std::abs (r->getValue() - r2->getValue()) > 1.0e-6f)
                        mismatches << (mismatches.isEmpty() ? "" : ",") << "\"" << r->getParameterID() << "\"";
    }

    std::printf ("{\"latency\": %d, \"rate\": %g, \"cpu_percent\": %.3f, \"worst_block_percent\": %.3f, \"state_mismatch\": [%s]}\n",
                 p->getLatencySamples(), sr, 100.0 * busy / (io.getNumSamples() / sr), 100.0 * worstBlock, mismatches.toRawUTF8());
    p->releaseResources();
    return 0;
}
