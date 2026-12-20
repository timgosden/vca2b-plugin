// Behavioural model of a two-channel tube VCA compressor/limiter in the style of the LCA 2B.
//
// Signal path per channel (after the manual):
//   input transformer -> tube gain cell (one dual triode) -> output gain -> tube output stage -> output transformer
// The side chain listens AFTER the gain cell (feedback design), so the threshold is referenced
// to the output level. Compressor and limiter control signals are summed, routed through the
// link bus (the most-compressing channel wins) and drive the gain cell.
//
// Plain C++ (no JUCE) so the same code runs in the plugin, the offline render tool and the fitter.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace vca2b
{

// Piecewise curve over the 0..10 dial. 'logValues' interpolates in log space (times, ratios).
struct DialTable
{
    std::vector<std::pair<float, float>> points;
    bool logValues = false;

    float operator() (float dial) const
    {
        if (points.empty())
            return 0.0f;
        if (dial <= points.front().first)
            return points.front().second;
        if (dial >= points.back().first)
            return points.back().second;
        for (size_t i = 1; i < points.size(); ++i)
        {
            const auto& a = points[i - 1];
            const auto& b = points[i];
            if (dial <= b.first)
            {
                const float t = (dial - a.first) / std::max (1.0e-6f, b.first - a.first);
                if (logValues && a.second > 0.0f && b.second > 0.0f)
                    return std::exp (std::log (a.second) + t * (std::log (b.second) - std::log (a.second)));
                return a.second + t * (b.second - a.second);
            }
        }
        return points.back().second;
    }
};

// One of the six Fairchild-style attack/release presets. Release stages run in parallel:
// stage 0 follows the programme, each later stage charges from the one before it with its
// own charge time and holds the gain down for longer (programme-dependent release).
struct PresetTimes
{
    float attackMs = 1.5f;
    std::vector<float> releaseS { 0.25f };
    std::vector<float> chargeS {};   // one per stage after the first
};

// Everything that a measurement session can refine. Defaults come from the manual.
struct Profile
{
    std::string name = "Manual defaults";

    // Dial 0 means OFF for both thresholds.
    DialTable thresholdDbu { { { 0.0f, 40.0f }, { 0.01f, 20.0f }, { 10.0f, -20.0f } }, false };
    DialTable ratio        { { { 0.0f, 1.6f }, { 10.0f, 20.0f } }, true };
    DialTable attackMs     { { { 0.0f, 0.2f }, { 10.0f, 70.0f } }, true };
    DialTable releaseS     { { { 0.0f, 0.07f }, { 10.0f, 2.0f } }, true };
    DialTable limThresholdDbu { { { 0.0f, 40.0f }, { 0.01f, 20.0f }, { 10.0f, 0.0f } }, false };

    float kneeDb = 6.0f;            // width of the soft knee around the threshold
    float detectorOffsetDb = 0.0f;  // correction between peak detector and the dBu calibration
    float rectifierMs = 20.0f;      // droop of the side chain's peak rectifier (ripple smoothing)

    float limRatio = 20.0f;
    float limKneeDb = 1.5f;
    float limAttackMs = 0.6f;
    float limReleaseS = 0.5f;

    // Tube colour. Amplitudes are in "dBu volts": a sine peaking at 1.0 reads 0 dBu.
    float cellH2 = 7.0e-4f;          // 2nd harmonic coefficient of the gain cell at 0 dB GR
    float cellH2PerDb = 2.5e-4f;     // extra 2nd harmonic per dB of gain reduction (bias moves)
    float cellH3 = 0.0f;
    float transformerSat = 4.0e-4f;  // low-frequency core saturation (cubic on the band below ~60 Hz)
    float transformerCornerHz = 60.0f;
    float outputClipDbu = 26.0f;     // output stage soft limit (spec: > +26 dBu at 1% THD)
    float outputAsym = 0.01f;         // even-order lean of the output stage
    float highPassHz = 5.0f;
    float lowPassHz = 40000.0f;

    std::array<PresetTimes, 6> presets { {
        { 1.5f, { 0.25f }, {} },
        { 1.5f, { 0.8f }, {} },
        { 3.0f, { 2.2f }, {} },
        { 6.0f, { 5.0f }, {} },
        { 3.0f, { 0.5f, 4.0f }, { 1.0f } },
        { 1.5f, { 0.5f, 4.0f, 20.0f }, { 0.6f, 4.0f } },
    } };

    static Profile defaults() { return {}; }

    // JSON round trip (see Capture/profile-format.md). Returns false and leaves *this alone on error.
    bool fromJson (const std::string& text, std::string* error = nullptr);
    std::string toJson() const;
};

struct ChannelSettings
{
    float thresholdDial = 0.0f;   // 0..10, 0 = off
    float ratioDial = 4.0f;
    float attackDial = 3.0f;
    float releaseDial = 4.0f;
    float outputDb = 0.0f;        // -6..+10
    int preset = 0;               // 0..5
    bool usePreset = false;
    float limiterDial = 0.0f;     // 0..10, 0 = off
    int link = 0;                 // 0 off, 1 = LINK 1, 2 = LINK 2
    bool bypass = false;
};

class Engine
{
public:
    static constexpr int maxChannels = 2;

    void prepare (double sampleRate);
    void reset();
    void setProfile (const Profile& p) { profile = p; dirty = true; }
    const Profile& getProfile() const { return profile; }
    void setSettings (int ch, const ChannelSettings& s) { settings[(size_t) ch] = s; dirty = true; }
    void setDbuAtZeroDbfs (float dbu) { dbuAt0 = dbu; dirty = true; }
    void setTubeColour (bool on) { tubeColour = on; }

    // In-place, numChannels 1 or 2.
    void process (float* const* data, int numChannels, int numSamples);

    float getGainReductionDb (int ch) const { return meterGr[(size_t) ch]; }
    bool isLimiting (int ch) const { return meterLim[(size_t) ch]; }

private:
    struct OnePole
    {
        float a = 0.0f, z = 0.0f;
        void setLowPass (double hz, double sr) { a = (float) (1.0 - std::exp (-2.0 * M_PI * std::min (hz, 0.49 * sr) / sr)); }
        float lp (float x) { z += a * (x - z); return z; }
        float hp (float x) { return x - lp (x); }
    };

    struct Channel
    {
        OnePole inHp, outHp, outLp, xfmrBand, dcBlock;
        std::array<float, 3> env {};     // compressor gain reduction stages, dB
        float limEnv = 0.0f;             // limiter gain reduction, dB
        float lastCell = 0.0f;           // gain cell output, previous sample (feedback)
        float rectified = 0.0f;          // side chain peak rectifier
        float controlGr = 0.0f;          // this channel's own control signal, dB
        float appliedGr = 0.0f;
        float bypassMix = 0.0f;          // 0 = in, 1 = bypassed

        // derived coefficients
        float thresholdDb = 200.0f, slope = 0.0f, kneeCentre = 200.0f;
        float limThresholdDb = 200.0f, limKneeCentre = 200.0f, limSlope = 19.0f;
        float attack = 1.0f, limAttack = 1.0f, limRelease = 1.0f;
        std::array<float, 3> release {}, charge {};
        int stages = 1;
        float makeup = 1.0f;
    };

    void updateCoefficients();
    static float kneeCurve (float over, float knee, float slope);
    float timeCoef (double seconds) const;

    Profile profile;
    std::array<ChannelSettings, maxChannels> settings {};
    std::array<Channel, maxChannels> ch {};
    std::array<float, maxChannels> meterGr {}, meterLimHold {};
    std::array<bool, maxChannels> meterLim {};
    double sr = 48000.0;
    float dbuAt0 = 18.0f;
    float bypassStep = 0.001f;
    bool tubeColour = true;
    bool dirty = true;
};

} // namespace vca2b
