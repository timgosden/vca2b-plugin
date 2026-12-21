// Behavioural model of a two-channel tube VCA compressor/limiter in the style of the LCA 2B.
//
// Signal path per channel (after the manual):
//   input transformer -> tube gain cell (one dual triode) -> output gain -> tube output stage -> output transformer
// From the service schematics (TE151-42 amplifier, TE151-44 side chain):
//  - Gain cell: two ECC81 halves in push-pull, grids biased by the control voltage through the input
//    transformer's split secondaries (balanced variable-mu). Even harmonics cancel; odd order grows
//    with gain reduction.
//  - The side chain taps the TOP of the output gain pot, i.e. after the gain cell and before the
//    makeup gain (feedback design; makeup is outside the loop).
//  - Precision full-wave rectifier (no smoothing) -> threshold pot scales it, a fixed offset is
//    subtracted, the ratio pot sets the gain of what is left -> attack/release RC (manual or preset
//    networks). So the control voltage grows LINEARLY with signal amplitude above threshold.
//  - Limiter: same rectified signal, its own threshold and fixed 20:1 gain into a peak detector.
//  - Compressor and limiter control voltages are diode-ORed (the larger wins), as is the link bus.
//  - Control amp shapes the voltage into gain reduction; the LED meter (LM3914, linear steps) is
//    labelled 0, .5, 1, 1.5, 2.5, 3.5, 5.5, 8, 11, 15, 20 dB, which gives that curve.
//
// Plain C++ (no JUCE) so the same code runs in the plugin, the offline render tool and the fitter.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "TubeStages.h"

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

    // Gain reduction (dB) at equal steps of the control voltage (0.5 V per step, 5 V = 20 dB).
    std::vector<float> controlCurve { 0.0f, 0.5f, 1.0f, 1.5f, 2.5f, 3.5f, 5.5f, 8.0f, 11.0f, 15.0f, 20.0f };
    float detectorOffsetDb = 0.0f;  // trims where the rectified level meets the threshold

    float limRatio = 20.0f;
    float limAttackMs = 0.6f;
    float limReleaseS = 0.5f;

    // Tube colour (component models in TubeStages). Amplitudes are in "dBu volts": a sine
    // peaking at 1.0 reads 0 dBu.
    float cellDrive = 0.01f;         // ECC81 grid volts (peak) per dBu volt: the input transformer ratio
    float cellImbalance = 0.003f;    // mismatch left after the balance trims: 2nd harmonic and thump
    float outputImbalance = 0.03f;   // mismatch of the ECC82 output pair
    float transformerSat = 4.0e-4f;  // low-frequency core saturation (cubic on the band below ~60 Hz)
    float transformerCornerHz = 60.0f;
    float outputClipDbu = 26.0f;     // output stage soft limit (spec: > +26 dBu at 1% THD)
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
    float sidechainHpfHz = 0.0f;  // extra (not on the hardware): high-pass on the detector, 0 = off
};

// The solved tube stage tables for a profile. Building takes a few hundred ms, so callers on a
// real-time path build them elsewhere and hand them over.
struct Stages
{
    GainCell cell;
    OutputStage output;
    float cellDrive = -1.0f, cellImbalance = 0.0f, outputClipDbu = 0.0f, outputImbalance = 0.0f;

    static std::shared_ptr<const Stages> build (const Profile& p);
    bool matches (const Profile& p) const
    {
        return cellDrive == p.cellDrive && cellImbalance == p.cellImbalance
            && outputClipDbu == p.outputClipDbu && outputImbalance == p.outputImbalance;
    }
};

class Engine
{
public:
    static constexpr int maxChannels = 2;


    void prepare (double sampleRate);
    void reset();
    // Builds the tube stages if 'built' is null or doesn't match the profile.
    void setProfile (const Profile& p, std::shared_ptr<const Stages> built = nullptr);
    const Profile& getProfile() const { return profile; }
    void setSettings (int ch, const ChannelSettings& s) { settings[(size_t) ch] = s; dirty = true; }
    void setDbuAtZeroDbfs (float dbu) { dbuAt0 = dbu; dirty = true; }
    void setTubeColour (bool on) { tubeColour = on; }
    // THD control (extra): scales the tube stages' drive, 0..2. Gain stays the same.
    void setColourAmount (float a) { colourAmount = std::clamp (a, 0.0f, 2.0f); }

    // The engine delays everything by one sample (its anti-aliased output stage needs it),
    // plus this many more, so the plugin can make the total latency a whole number of host samples.
    static constexpr int ownDelay = 1, maxExtraDelay = 7;
    void setExtraDelay (int samples) { extraDelay = std::clamp (samples, 0, maxExtraDelay); }

    // In-place, numChannels 1 or 2.
    // 'key', if given, replaces each channel's detector input (external side chain, same scaling as data).
    void process (float* const* data, int numChannels, int numSamples, const float* const* key = nullptr);

    float getGainReductionDb (int ch) const { return meterGr[(size_t) ch]; }
    bool isLimiting (int ch) const { return meterLim[(size_t) ch]; }

private:
    // One-pole low/high-pass, bilinear with prewarping (topology-preserving form), so its
    // phase matches the analog RC at every sample rate.
    struct OnePole
    {
        float a = 0.0f, z = 0.0f;
        void setLowPass (double hz, double sr)
        {
            const double g = std::tan (M_PI * std::min (hz, 0.49 * sr) / sr);
            a = (float) (g / (1.0 + g));
        }
        float lp (float x) { const float v = (x - z) * a; const float y = v + z; z = y + v; return y; }
        float hp (float x) { return x - lp (x); }
    };

    // The output transformer's ~40 kHz roll-off. Near the oversampled Nyquist no plain one-pole
    // matches the analog RC in the audio band, so the first-order filter is fitted (least squares,
    // magnitude and phase together, 100 Hz to 20 kHz) at each rate: within 0.2 dB and 2 degrees
    // even at 88.2 kHz, so the response and phase are the same at every sample rate.
    struct FittedLowPass
    {
        float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, x1 = 0.0f, y1 = 0.0f;

        void design (double hz, double sr)
        {
            double ata[3][3] {}, atb[3] {};
            const double top = std::min (20000.0, 0.45 * sr);
            for (int i = 0; i < 200; ++i)
            {
                const double f = 100.0 + (top - 100.0) * i / 199.0;
                const std::complex<double> ha = 1.0 / std::complex<double> (1.0, f / hz);
                const std::complex<double> zi = std::polar (1.0, -2.0 * M_PI * f / sr);
                const std::complex<double> col[3] = { 1.0, zi, -ha * zi };
                for (int part = 0; part < 2; ++part)
                {
                    double row[3], r = part == 0 ? ha.real() : ha.imag();
                    for (int k = 0; k < 3; ++k)
                        row[k] = part == 0 ? col[k].real() : col[k].imag();
                    for (int j = 0; j < 3; ++j)
                    {
                        atb[j] += row[j] * r;
                        for (int k = 0; k < 3; ++k)
                            ata[j][k] += row[j] * row[k];
                    }
                }
            }
            // Gaussian elimination, 3x3
            for (int c = 0; c < 3; ++c)
            {
                int pivot = c;
                for (int r = c + 1; r < 3; ++r)
                    if (std::abs (ata[r][c]) > std::abs (ata[pivot][c])) pivot = r;
                std::swap (ata[c], ata[pivot]);
                std::swap (atb[c], atb[pivot]);
                for (int r = c + 1; r < 3; ++r)
                {
                    const double m = ata[r][c] / ata[c][c];
                    for (int k = c; k < 3; ++k) ata[r][k] -= m * ata[c][k];
                    atb[r] -= m * atb[c];
                }
            }
            double x[3];
            for (int c = 2; c >= 0; --c)
            {
                double v = atb[c];
                for (int k = c + 1; k < 3; ++k) v -= ata[c][k] * x[k];
                x[c] = v / ata[c][c];
            }
            if (! (std::abs (x[2]) < 0.99) || ! std::isfinite (x[0] + x[1]))
            {
                // fall back to the plain bilinear one-pole
                const double g = std::tan (M_PI * std::min (hz, 0.49 * sr) / sr);
                x[0] = x[1] = g / (1.0 + g);
                x[2] = -(1.0 - g) / (1.0 + g);
            }
            const double dc = (x[0] + x[1]) / (1.0 + x[2]);      // exactly unity at DC
            b0 = (float) (x[0] / dc);
            b1 = (float) (x[1] / dc);
            a1 = (float) x[2];
        }

        float lp (float x)
        {
            const float y = b0 * x + b1 * x1 - a1 * y1;
            x1 = x;
            y1 = y;
            return y;
        }
    };

    struct Channel
    {
        FittedLowPass outLp;
        OnePole inHp, outHp, xfmrBand, dcBlock, scHp1, scHp2;
        Antialias outputAa;                  // band-limits the ideal (tanh) output clipping
        Antialias2 outputAa2;                // band-limits the output stage's clipping
        bool scHpOn = false;
        std::array<float, 3> env {};     // compressor control voltage stages (in meter steps)
        float limEnv = 0.0f;             // limiter control voltage (in meter steps)
        float lastCell = 0.0f;           // side chain tap (gain cell output, before makeup), previous sample
        float controlV = 0.0f;           // this channel's own control voltage, LED steps
        float appliedGr = 0.0f;
        float bypassMix = 0.0f;          // 0 = in, 1 = bypassed
        float lastDry = 0.0f, lastIdeal = 0.0f;   // one-sample delay to match the output stage
        std::array<float, maxExtraDelay + 1> delay {};
        int delayPos = 0;

        // derived coefficients
        float invThreshold = 0.0f, gain = 0.0f;         // 1 / threshold amplitude, steps per unit over
        float limInvThreshold = 0.0f, limGain = 0.0f;
        float attack = 1.0f, limAttack = 1.0f, limRelease = 1.0f;
        std::array<float, 3> release {}, charge {};
        int stages = 1;
        float makeup = 1.0f;
    };

    void updateCoefficients();
    float curve (float v) const;          // control steps -> dB
    float curveSlope (float v) const;     // d(dB)/d(step)
    float stepsForDb (float db) const;
    float timeCoef (double seconds) const;

    Profile profile;
    std::shared_ptr<const Stages> stages;
    std::array<ChannelSettings, maxChannels> settings {};
    std::array<Channel, maxChannels> ch {};
    std::array<float, maxChannels> meterGr {}, meterLimHold {};
    std::array<bool, maxChannels> meterLim {};
    double sr = 48000.0;
    float dbuAt0 = 18.0f;
    float bypassStep = 0.001f;
    bool tubeColour = true;
    float colourAmount = 1.0f;
    int extraDelay = 0;
    bool dirty = true;
};

} // namespace vca2b
