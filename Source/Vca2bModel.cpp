#include "Vca2bModel.h"

#include <nlohmann/json.hpp>

namespace vca2b
{

using json = nlohmann::json;

//==============================================================================
// Profile JSON

static void readTable (const json& j, const char* key, DialTable& t)
{
    if (! j.contains (key))
        return;
    DialTable out;
    out.logValues = t.logValues;
    for (const auto& p : j.at (key))
        out.points.emplace_back (p.at (0).get<float>(), p.at (1).get<float>());
    std::sort (out.points.begin(), out.points.end());
    if (out.points.size() >= 2)
        t = out;
}

template <typename T>
static void readValue (const json& j, const char* key, T& v)
{
    if (j.contains (key))
        v = j.at (key).get<T>();
}

static json writeTable (const DialTable& t)
{
    json a = json::array();
    for (const auto& p : t.points)
        a.push_back ({ p.first, p.second });
    return a;
}

bool Profile::fromJson (const std::string& text, std::string* error)
{
    try
    {
        const auto j = json::parse (text);
        Profile p;
        readValue (j, "name", p.name);
        readTable (j, "threshold_dbu", p.thresholdDbu);
        readTable (j, "ratio", p.ratio);
        readTable (j, "attack_ms", p.attackMs);
        readTable (j, "release_s", p.releaseS);
        readTable (j, "limiter_threshold_dbu", p.limThresholdDbu);
        readValue (j, "detector_offset_db", p.detectorOffsetDb);
        if (j.contains ("control_curve"))
        {
            auto cc = j.at ("control_curve").get<std::vector<float>>();
            if (cc.size() < 3 || cc.front() != 0.0f)
                throw std::runtime_error ("control_curve needs at least 3 points starting at 0");
            for (size_t i = 1; i < cc.size(); ++i)
                if (! (cc[i] > cc[i - 1]))
                    throw std::runtime_error ("control_curve must rise");
            p.controlCurve = cc;
        }

        if (j.contains ("limiter"))
        {
            const auto& l = j.at ("limiter");
            readValue (l, "ratio", p.limRatio);
            readValue (l, "attack_ms", p.limAttackMs);
            readValue (l, "release_s", p.limReleaseS);
        }
        if (j.contains ("colour"))
        {
            const auto& c = j.at ("colour");
            readValue (c, "cell_drive", p.cellDrive);
            readValue (c, "cell_imbalance", p.cellImbalance);
            readValue (c, "output_imbalance", p.outputImbalance);
            p.cellDrive = std::clamp (p.cellDrive, 1.0e-4f, 1.0f);
            p.cellImbalance = std::clamp (p.cellImbalance, -0.1f, 0.1f);
            p.outputImbalance = std::clamp (p.outputImbalance, -0.2f, 0.2f);
            readValue (c, "transformer_sat", p.transformerSat);
            readValue (c, "transformer_corner_hz", p.transformerCornerHz);
            readValue (c, "output_clip_dbu", p.outputClipDbu);
            p.outputClipDbu = std::clamp (p.outputClipDbu, 12.0f, 36.0f);
            readValue (c, "high_pass_hz", p.highPassHz);
            readValue (c, "low_pass_hz", p.lowPassHz);
        }
        if (j.contains ("presets"))
        {
            const auto& arr = j.at ("presets");
            for (size_t i = 0; i < std::min<size_t> (6, arr.size()); ++i)
            {
                PresetTimes t = p.presets[i];
                readValue (arr[i], "attack_ms", t.attackMs);
                if (arr[i].contains ("release_s"))
                    t.releaseS = arr[i].at ("release_s").get<std::vector<float>>();
                if (arr[i].contains ("charge_s"))
                    t.chargeS = arr[i].at ("charge_s").get<std::vector<float>>();
                if (t.releaseS.empty() || t.releaseS.size() > 3)
                    throw std::runtime_error ("each preset needs 1 to 3 release stages");
                t.chargeS.resize (t.releaseS.size() - 1, 1.0f);
                p.presets[i] = t;
            }
        }
        *this = p;
        return true;
    }
    catch (const std::exception& e)
    {
        if (error != nullptr)
            *error = e.what();
        return false;
    }
}

std::string Profile::toJson() const
{
    json j;
    j["name"] = name;
    j["threshold_dbu"] = writeTable (thresholdDbu);
    j["ratio"] = writeTable (ratio);
    j["attack_ms"] = writeTable (attackMs);
    j["release_s"] = writeTable (releaseS);
    j["limiter_threshold_dbu"] = writeTable (limThresholdDbu);
    j["detector_offset_db"] = detectorOffsetDb;
    j["control_curve"] = controlCurve;
    j["limiter"] = { { "ratio", limRatio }, { "attack_ms", limAttackMs }, { "release_s", limReleaseS } };
    j["colour"] = { { "cell_drive", cellDrive }, { "cell_imbalance", cellImbalance }, { "output_imbalance", outputImbalance },
                    { "transformer_sat", transformerSat }, { "transformer_corner_hz", transformerCornerHz },
                    { "output_clip_dbu", outputClipDbu },
                    { "high_pass_hz", highPassHz }, { "low_pass_hz", lowPassHz } };
    json pr = json::array();
    for (const auto& t : presets)
        pr.push_back ({ { "attack_ms", t.attackMs }, { "release_s", t.releaseS }, { "charge_s", t.chargeS } });
    j["presets"] = pr;
    return j.dump (2);
}

//==============================================================================
// Engine

std::shared_ptr<const Stages> Stages::build (const Profile& p)
{
    auto s = std::make_shared<Stages>();
    s->cell.build (p.cellDrive, p.cellImbalance);
    s->output.build (p.outputClipDbu, p.outputImbalance);
    s->cellDrive = p.cellDrive;
    s->cellImbalance = p.cellImbalance;
    s->outputClipDbu = p.outputClipDbu;
    s->outputImbalance = p.outputImbalance;
    return s;
}

void Engine::setProfile (const Profile& p, std::shared_ptr<const Stages> built)
{
    if (built == nullptr || ! built->matches (p))
        built = (stages != nullptr && stages->matches (p)) ? stages : Stages::build (p);
    profile = p;
    stages = std::move (built);
    dirty = true;
}

void Engine::prepare (double sampleRate)
{
    sr = sampleRate;
    bypassStep = (float) (1.0 / (0.01 * sr)); // 10 ms clickless relay
    dirty = true;
    reset();
}

void Engine::reset()
{
    for (auto& c : ch)
    {
        const auto keepBypass = c.bypassMix;
        c = Channel {};
        c.bypassMix = keepBypass;
    }
    meterGr = {};
    meterLim = {};
    meterLimHold = {};
    dirty = true;
}

float Engine::timeCoef (double seconds) const
{
    return (float) (1.0 - std::exp (-1.0 / (std::max (1.0e-5, seconds) * sr)));
}

// Control voltage (in LED steps of 0.5 V) to gain reduction in dB, from the control curve.
// Past the last point it carries on at the last slope.
float Engine::curve (float v) const
{
    const auto& t = profile.controlCurve;
    if (v <= 0.0f)
        return 0.0f;
    const auto last = (float) (t.size() - 1);
    if (v >= last)
        return t.back() + (v - last) * (t.back() - t[t.size() - 2]);
    const auto i = (size_t) v;
    const float f = v - (float) i;
    return t[i] + f * (t[i + 1] - t[i]);
}

float Engine::curveSlope (float v) const
{
    const auto& t = profile.controlCurve;
    const auto i = (size_t) std::clamp (v, 0.0f, (float) (t.size() - 2));
    return t[i + 1] - t[i];
}

float Engine::stepsForDb (float db) const
{
    float lo = 0.0f, hi = 1.0f;
    while (curve (hi) < db && hi < 1000.0f)
        hi *= 2.0f;
    for (int k = 0; k < 40; ++k)
    {
        const float mid = 0.5f * (lo + hi);
        (curve (mid) < db ? lo : hi) = mid;
    }
    return 0.5f * (lo + hi);
}

void Engine::updateCoefficients()
{
    dirty = false;
    for (size_t i = 0; i < ch.size(); ++i)
    {
        auto& c = ch[i];
        const auto& s = settings[i];

        // Side chain law (TE151-44): steps = gain * (|x| / threshold - 1), clipped at 0. The ratio pot
        // sets the gain so the small-signal ratio at threshold matches the dial, and the threshold
        // dial reads the 1 dB gain reduction point. Above that the ratio keeps rising (progressive).
        const float oneDbSteps = stepsForDb (1.0f);
        const float dbPerUnit = curveSlope (0.0f) * 0.11512925f; // dB of GR per unit of (|x|/thr) near threshold
        auto setup = [&] (float thresholdDbu, float ratio, float& invThr, float& gain)
        {
            gain = std::max (0.0f, ratio - 1.0f) / std::max (1.0e-6f, dbPerUnit);
            const float over = gain > 1.0e-6f ? 20.0f * std::log10 (1.0f + oneDbSteps / gain) : 0.0f;
            invThr = std::pow (10.0f, -(thresholdDbu - over + profile.detectorOffsetDb) / 20.0f);
        };
        setup (profile.thresholdDbu (s.thresholdDial), profile.ratio (s.ratioDial), c.invThreshold, c.gain);
        setup (profile.limThresholdDbu (s.limiterDial), profile.limRatio, c.limInvThreshold, c.limGain);

        float attackMs;
        if (s.usePreset)
        {
            const auto& p = profile.presets[(size_t) std::clamp (s.preset, 0, 5)];
            attackMs = p.attackMs;
            c.stages = (int) std::clamp<size_t> (p.releaseS.size(), 1, 3);
            for (int k = 0; k < c.stages; ++k)
                c.release[(size_t) k] = timeCoef (p.releaseS[(size_t) k]);
            for (int k = 1; k < c.stages; ++k)
                c.charge[(size_t) k] = timeCoef (k - 1 < (int) p.chargeS.size() ? p.chargeS[(size_t) k - 1] : 1.0f);
        }
        else
        {
            attackMs = profile.attackMs (s.attackDial);
            c.stages = 1;
            c.release[0] = timeCoef (profile.releaseS (s.releaseDial));
        }
        // Plain RC time constants, as on the board. The feedback loop makes the effective attack
        // faster at high ratios, as on the hardware; process() keeps each step stable.
        c.attack = timeCoef (attackMs * 0.001);
        c.limAttack = timeCoef (profile.limAttackMs * 0.001);
        c.limRelease = timeCoef (profile.limReleaseS);
        c.makeup = std::pow (10.0f, std::clamp (s.outputDb, -6.0f, 10.0f) / 20.0f);

        c.inHp.setLowPass (profile.highPassHz, sr);
        c.outHp.setLowPass (profile.highPassHz, sr);
        c.outLp.design (profile.lowPassHz, sr);
        c.xfmrBand.setLowPass (profile.transformerCornerHz, sr);
        c.dcBlock.setLowPass (8.0, sr);
        c.scHpOn = s.sidechainHpfHz > 1.0f;
        if (c.scHpOn)
        {
            c.scHp1.setLowPass (s.sidechainHpfHz, sr);
            c.scHp2.setLowPass (s.sidechainHpfHz, sr);
        }
    }
}

void Engine::process (float* const* data, int numChannels, int numSamples, const float* const* key)
{
    if (dirty)
        updateCoefficients();

    numChannels = std::clamp (numChannels, 1, maxChannels);
    const float toVolts = std::pow (10.0f, dbuAt0 / 20.0f);
    const float fromVolts = 1.0f / toVolts;
    const float clip = std::pow (10.0f, profile.outputClipDbu / 20.0f);
    // Tube stages need their tables (setProfile); a THD setting near zero is the ideal circuit.
    const bool tubes = tubeColour && stages != nullptr && colourAmount > 0.02f;
    std::array<float, maxChannels> blockGr {};
    std::array<bool, maxChannels> blockLim {};

    for (int n = 0; n < numSamples; ++n)
    {
        // 1. Side chain: each channel's own control signal from its previous gain cell output.
        std::array<float, 3> bus {}; // index 1 and 2 used
        for (int i = 0; i < numChannels; ++i)
        {
            auto& c = ch[(size_t) i];
            // Precision full-wave rectifier (no smoothing), threshold and ratio stages.
            float d = key != nullptr && key[i] != nullptr ? key[i][n] * toVolts : c.lastCell;
            if (c.scHpOn)
                d = c.scHp2.hp (c.scHp1.hp (d));
            const float r = std::abs (d);
            // The op-amps run from +/-15 V, so the threshold/ratio stages saturate at about 13 V
            // (26 LED steps). Far above threshold that rail, not the ideal law, sets how hard the
            // attack network is driven, which keeps big transients from overshooting.
            constexpr float rail = 26.0f;
            const float targetC = std::clamp (c.gain * (r * c.invThreshold - 1.0f), 0.0f, rail);
            const float targetL = std::clamp (c.limGain * (r * c.limInvThreshold - 1.0f), 0.0f, rail);

            // A step of the loop: how hard the target pushes back per step of control voltage.
            // Limit each update so the discrete feedback loop can never overshoot or ring.
            auto safe = [this, r] (float coef, float v, float g, float inv)
            {
                const float loop = curveSlope (v) * g * r * inv * 0.11512925f;
                return std::min (coef, 0.9f / (1.0f + loop));
            };

            // RC ballistics on the control voltage. Stage 0 follows the programme; later stages
            // charge from the stage before and release more slowly (programme-dependent release).
            auto& e = c.env;
            e[0] += (targetC > e[0] ? safe (c.attack, e[0], c.gain, c.invThreshold) : c.release[0]) * (targetC - e[0]);
            float vC = e[0];
            for (int k = 1; k < c.stages; ++k)
            {
                const auto ku = (size_t) k;
                e[ku] += (e[ku - 1] > e[ku] ? c.charge[ku] * (e[ku - 1] - e[ku]) : -c.release[ku] * e[ku]);
                vC = std::max (vC, e[ku]);
            }
            c.limEnv += (targetL > c.limEnv ? safe (c.limAttack, c.limEnv, c.limGain, c.limInvThreshold) : c.limRelease)
                        * (targetL - c.limEnv);

            // D8 / D14: the larger control voltage wins.
            c.controlV = std::max (vC, c.limEnv);
            if (c.limEnv > vC && c.limEnv > 0.05f)
                blockLim[(size_t) i] = true;

            const int link = settings[(size_t) i].link;
            if (link == 1 || link == 2)
                bus[(size_t) link] = std::max (bus[(size_t) link], c.controlV);
        }

        // 2. Audio through each channel.
        for (int i = 0; i < numChannels; ++i)
        {
            auto& c = ch[(size_t) i];
            const auto& s = settings[(size_t) i];
            const int link = s.link;
            c.appliedGr = std::min (40.0f, curve ((link == 1 || link == 2) ? bus[(size_t) link] : c.controlV));
            blockGr[(size_t) i] = std::max (blockGr[(size_t) i], c.appliedGr);

            const float dry = data[i][n];
            float u = c.inHp.hp (dry * toVolts);

            if (tubeColour && profile.transformerSat > 0.0f)
            {
                const float b = c.xfmrBand.lp (u);
                u -= profile.transformerSat * colourAmount * b * b * b;
            }

            // Gain cell: the ECC81 pair biased down its curves (tube colour), or an ideal VCA.
            float v = tubes ? stages->cell.process (u, stages->cell.biasFor (c.appliedGr), colourAmount)
                            : u * std::pow (10.0f, -c.appliedGr / 20.0f);
            v = c.dcBlock.hp (v);   // output transformer: blocks DC and most of the bias "thump"

            // The side chain taps the top of the output GAIN pot (TE151-42/44), so it hears the gain
            // cell before the makeup: the output knob is outside the loop.
            c.lastCell = v;
            float y = v * c.makeup;
            if (tubes)
                y = stages->output.process (y, colourAmount, c.outputAa2);
            else
            {
                const float now = y;            // one sample late, like the tube output stage
                y = c.outputAa.process ((double) c.lastIdeal, [clip] (double v) { return clip * std::tanh (v / clip); },
                                        [clip] (double v)
                                        {
                                            const double a = std::abs (v / clip);
                                            const double logCosh = a + std::log1p (std::exp (-2.0 * a)) - 0.69314718055994530942;
                                            return (double) clip * clip * logCosh - 0.5 * v * v;
                                        });
                c.lastIdeal = now;
            }
            y = c.outHp.hp (c.outLp.lp (y));

            const float target = s.bypass ? 1.0f : 0.0f;
            if (c.bypassMix != target)
                c.bypassMix = target > c.bypassMix ? std::min (1.0f, c.bypassMix + bypassStep)
                                                   : std::max (0.0f, c.bypassMix - bypassStep);

            const float wet = y * fromVolts;
            const float dryLate = c.lastDry;
            c.lastDry = dry;
            float out = wet + c.bypassMix * (dryLate - wet);
            if (extraDelay > 0)
            {
                c.delay[(size_t) c.delayPos] = out;
                c.delayPos = (c.delayPos + 1) % (extraDelay + 1);
                out = c.delay[(size_t) c.delayPos];
            }
            data[i][n] = out;
        }
    }

    for (int i = 0; i < numChannels; ++i)
    {
        meterGr[(size_t) i] = settings[(size_t) i].bypass ? 0.0f : blockGr[(size_t) i];
        // hold the limiter LED for ~80 ms so short catches are visible
        meterLimHold[(size_t) i] = blockLim[(size_t) i] ? 0.08f : std::max (0.0f, meterLimHold[(size_t) i] - (float) (numSamples / sr));
        meterLim[(size_t) i] = meterLimHold[(size_t) i] > 0.0f && ! settings[(size_t) i].bypass;
    }
}

} // namespace vca2b
