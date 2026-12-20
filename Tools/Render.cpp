// Offline render through the compressor model, used by Capture/fit_profile.py.
//   vca2b-render <in.wav> <out.wav> [--profile p.json] [--set key=value ...] [--dbu 18] [--rate-x 2] [--clean]
// Keys: threshold ratio attack release output preset mode limiter (dial values as on the panel).
// WAV in/out: mono or stereo, 16/24/32-bit PCM or 32-bit float. Output is 32-bit float.
#include "Vca2bModel.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

struct Wav { int channels = 1; int rate = 48000; std::vector<std::vector<float>> data; };

static bool readWav (const char* path, Wav& w)
{
    std::ifstream f (path, std::ios::binary);
    if (! f) return false;
    char id[4]; uint32_t size;
    f.read (id, 4); f.read ((char*) &size, 4); f.read (id, 4);
    if (std::strncmp (id, "WAVE", 4) != 0) return false;
    int fmt = 1, bits = 16;
    while (f.read (id, 4) && f.read ((char*) &size, 4))
    {
        if (std::strncmp (id, "fmt ", 4) == 0)
        {
            std::vector<char> b (size); f.read (b.data(), size);
            fmt = *(uint16_t*) &b[0]; w.channels = *(uint16_t*) &b[2]; w.rate = (int) *(uint32_t*) &b[4]; bits = *(uint16_t*) &b[14];
            if (fmt == 0xFFFE) fmt = *(uint16_t*) &b[24];
        }
        else if (std::strncmp (id, "data", 4) == 0)
        {
            std::vector<unsigned char> b (size); f.read ((char*) b.data(), size);
            const int bps = bits / 8; const size_t frames = size / (size_t) (bps * w.channels);
            w.data.assign ((size_t) w.channels, std::vector<float> (frames));
            for (size_t i = 0; i < frames; ++i)
                for (int c = 0; c < w.channels; ++c)
                {
                    const unsigned char* p = &b[(i * (size_t) w.channels + (size_t) c) * (size_t) bps];
                    float v = 0;
                    if (fmt == 3 && bits == 32) std::memcpy (&v, p, 4);
                    else if (bits == 16) v = (float) (int16_t) (p[0] | (p[1] << 8)) / 32768.0f;
                    else if (bits == 24) v = (float) ((int32_t) ((p[0] << 8) | (p[1] << 16) | (p[2] << 24)) >> 8) / 8388608.0f;
                    else if (bits == 32) v = (float) (int32_t) (p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24)) / 2147483648.0f;
                    w.data[(size_t) c][i] = v;
                }
            return true;
        }
        else f.seekg (size + (size & 1), std::ios::cur);
    }
    return false;
}

static void writeWav (const char* path, const Wav& w)
{
    std::ofstream f (path, std::ios::binary);
    const uint32_t frames = (uint32_t) w.data[0].size(), dataBytes = frames * (uint32_t) w.channels * 4;
    auto u32 = [&f] (uint32_t v) { f.write ((char*) &v, 4); };
    auto u16 = [&f] (uint16_t v) { f.write ((char*) &v, 2); };
    f.write ("RIFF", 4); u32 (36 + dataBytes); f.write ("WAVE", 4);
    f.write ("fmt ", 4); u32 (16); u16 (3); u16 ((uint16_t) w.channels); u32 ((uint32_t) w.rate);
    u32 ((uint32_t) w.rate * (uint32_t) w.channels * 4); u16 ((uint16_t) (w.channels * 4)); u16 (32);
    f.write ("data", 4); u32 (dataBytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (int c = 0; c < w.channels; ++c)
            f.write ((const char*) &w.data[(size_t) c][i], 4);
}

int main (int argc, char** argv)
{
    if (argc < 3) { std::cerr << "usage: vca2b-render in.wav out.wav [--profile p.json] [--set key=value] [--dbu 18] [--clean]\n"; return 1; }
    Wav w;
    if (! readWav (argv[1], w)) { std::cerr << "can't read " << argv[1] << "\n"; return 1; }

    vca2b::Profile profile;
    vca2b::ChannelSettings s;
    float dbu = 18.0f;
    bool clean = false;
    for (int i = 3; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--profile" && i + 1 < argc)
        {
            std::ifstream pf (argv[++i]); std::stringstream ss; ss << pf.rdbuf(); std::string err;
            if (! profile.fromJson (ss.str(), &err)) { std::cerr << "profile: " << err << "\n"; return 1; }
        }
        else if (a == "--dbu" && i + 1 < argc) dbu = std::stof (argv[++i]);
        else if (a == "--clean") clean = true;
        else if (a == "--set" && i + 1 < argc)
        {
            const std::string kv = argv[++i]; const auto eq = kv.find ('=');
            const std::string k = kv.substr (0, eq); const float v = std::stof (kv.substr (eq + 1));
            if (k == "threshold") s.thresholdDial = v; else if (k == "ratio") s.ratioDial = v;
            else if (k == "attack") s.attackDial = v; else if (k == "release") s.releaseDial = v;
            else if (k == "output") s.outputDb = v; else if (k == "preset") s.preset = (int) v - 1;
            else if (k == "mode") s.usePreset = v > 0.5f; else if (k == "limiter") s.limiterDial = v;
            else { std::cerr << "unknown key " << k << "\n"; return 1; }
        }
    }

    // run at 2x like the plugin, with simple linear-phase-free 2x up/down (zero-stuff + averaging is
    // enough for the fitter, which compares envelopes and harmonics below 10 kHz)
    vca2b::Engine e;
    e.setProfile (profile);
    e.setDbuAtZeroDbfs (dbu);
    e.setTubeColour (! clean);
    for (int c = 0; c < 2; ++c) { auto cs = s; cs.link = 1; e.setSettings (c, cs); }
    e.prepare (w.rate * 2.0);

    const size_t n = w.data[0].size();
    const int nc = std::min (w.channels, 2);
    std::vector<std::vector<float>> up ((size_t) nc, std::vector<float> (2 * n));
    for (int c = 0; c < nc; ++c)
        for (size_t i = 0; i < n; ++i)
        {
            const float a = w.data[(size_t) c][i], b = i + 1 < n ? w.data[(size_t) c][i + 1] : a;
            up[(size_t) c][2 * i] = a; up[(size_t) c][2 * i + 1] = 0.5f * (a + b);
        }
    const int block = 512;
    for (size_t pos = 0; pos < 2 * n; pos += block)
    {
        float* ptrs[2] = { up[0].data() + pos, nc > 1 ? up[1].data() + pos : nullptr };
        e.process (ptrs, nc, (int) std::min<size_t> (block, 2 * n - pos));
    }
    Wav out; out.channels = nc; out.rate = w.rate; out.data.assign ((size_t) nc, std::vector<float> (n));
    for (int c = 0; c < nc; ++c)
        for (size_t i = 0; i < n; ++i)
            out.data[(size_t) c][i] = 0.5f * up[(size_t) c][2 * i] + 0.25f * (up[(size_t) c][2 * i + 1] + (i ? up[(size_t) c][2 * i - 1] : 0.0f));
    writeWav (argv[2], out);
    return 0;
}
