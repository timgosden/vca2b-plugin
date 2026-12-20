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
        readValue (j, "knee_db", p.kneeDb);
        readValue (j, "detector_offset_db", p.detectorOffsetDb);
        readValue (j, "rectifier_ms", p.rectifierMs);

        if (j.contains ("limiter"))
        {
            const auto& l = j.at ("limiter");
            readValue (l, "ratio", p.limRatio);
            readValue (l, "knee_db", p.limKneeDb);
            readValue (l, "attack_ms", p.limAttackMs);
            readValue (l, "release_s", p.limReleaseS);
        }
        if (j.contains ("colour"))
        {
            const auto& c = j.at ("colour");
            readValue (c, "cell_h2", p.cellH2);
            readValue (c, "cell_h2_per_db", p.cellH2PerDb);
            readValue (c, "cell_h3", p.cellH3);
            readValue (c, "transformer_sat", p.transformerSat);
            readValue (c, "transformer_corner_hz", p.transformerCornerHz);
            readValue (c, "output_clip_dbu", p.outputClipDbu);
            readValue (c, "output_asym", p.outputAsym);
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
    j["knee_db"] = kneeDb;
    j["detector_offset_db"] = detectorOffsetDb;
    j["rectifier_ms"] = rectifierMs;
    j["limiter"] = { { "ratio", limRatio }, { "knee_db", limKneeDb }, { "attack_ms", limAttackMs }, { "release_s", limReleaseS } };
    j["colour"] = { { "cell_h2", cellH2 }, { "cell_h2_per_db", cellH2PerDb }, { "cell_h3", cellH3 },
                    { "transformer_sat", transformerSat }, { "transformer_corner_hz", transformerCornerHz },
                    { "output_clip_dbu", outputClipDbu }, { "output_asym", outputAsym },
                    { "high_pass_hz", highPassHz }, { "low_pass_hz", lowPassHz } };
    json pr = json::array();
    for (const auto& t : presets)
        pr.push_back ({ { "attack_ms", t.attackMs }, { "release_s", t.releaseS }, { "charge_s", t.chargeS } });
    j["presets"] = pr;
    return j.dump (2);
}

//==============================================================================
// Engine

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

float Engine::kneeCurve (float over, float knee, float slope)
{
    if (knee <= 0.01f)
        return over > 0.0f ? slope * over : 0.0f;
    const float half = 0.5f * knee;
    if (over <= -half)
        return 0.0f;
    if (over < half)
        return slope * (over + half) * (over + half) / (2.0f * knee);
    return slope * over;
}

// Where the knee centre sits so that the dial's threshold is the 1 dB gain reduction point.
static float oneDbPoint (float slope, float knee)
{
    if (slope <= 1.0e-4f)
        return 0.0f;
    if (knee > 0.01f && slope * knee * 0.5f >= 1.0f)
        return std::sqrt (2.0f * knee / slope) - 0.5f * knee;
    return 1.0f / slope;
}

void Engine::updateCoefficients()
{
    dirty = false;
    for (size_t i = 0; i < ch.size(); ++i)
    {
        auto& c = ch[i];
        const auto& s = settings[i];

        c.thresholdDb = profile.thresholdDbu (s.thresholdDial);
        c.slope = std::max (0.0f, profile.ratio (s.ratioDial) - 1.0f);
        c.kneeCentre = c.thresholdDb - oneDbPoint (c.slope, profile.kneeDb);

        c.limThresholdDb = profile.limThresholdDbu (s.limiterDial);
        c.limSlope = std::max (0.0f, profile.limRatio - 1.0f);
        c.limKneeCentre = c.limThresholdDb - oneDbPoint (c.limSlope, profile.limKneeDb);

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
        // In a feedback loop the gain reduction closes in R times faster than the side chain's own
        // time constant, so stretch it by the ratio: the dial then reads the effective attack.
        // This also keeps the loop gain below 1, so it never rings.
        c.attack = timeCoef (attackMs * 0.001 * (c.slope + 1.0f));
        c.limAttack = timeCoef (profile.limAttackMs * 0.001 * (c.limSlope + 1.0f));
        c.limRelease = timeCoef (profile.limReleaseS);
        c.makeup = std::pow (10.0f, std::clamp (s.outputDb, -6.0f, 10.0f) / 20.0f);

        c.inHp.setLowPass (profile.highPassHz, sr);
        c.outHp.setLowPass (profile.highPassHz, sr);
        c.outLp.setLowPass (profile.lowPassHz, sr);
        c.xfmrBand.setLowPass (profile.transformerCornerHz, sr);
        c.dcBlock.setLowPass (8.0, sr);
    }
}

void Engine::process (float* const* data, int numChannels, int numSamples)
{
    if (dirty)
        updateCoefficients();

    numChannels = std::clamp (numChannels, 1, maxChannels);
    const float toVolts = std::pow (10.0f, dbuAt0 / 20.0f);
    const float fromVolts = 1.0f / toVolts;
    const float clip = std::pow (10.0f, profile.outputClipDbu / 20.0f);
    const float offset = profile.detectorOffsetDb;
    const float rectDroop = (float) std::exp (-1.0 / (profile.rectifierMs * 0.001 * sr));
    std::array<float, maxChannels> blockGr {};
    std::array<bool, maxChannels> blockLim {};

    for (int n = 0; n < numSamples; ++n)
    {
        // 1. Side chain: each channel's own control signal from its previous gain cell output.
        std::array<float, 3> bus {}; // index 1 and 2 used
        for (int i = 0; i < numChannels; ++i)
        {
            auto& c = ch[(size_t) i];
            // Full-wave rectifier into a peak-holding capacitor (instant charge, short droop), in dBu.
            const float r = std::abs (c.lastCell);
            c.rectified = r > c.rectified ? r : c.rectified * rectDroop;
            const float level = 20.0f * std::log10 (c.rectified + 1.0e-9f) + offset;
            const float targetC = kneeCurve (level - c.kneeCentre, profile.kneeDb, c.slope);
            const float targetL = kneeCurve (level - c.limKneeCentre, profile.limKneeDb, c.limSlope);

            // Ballistics in the gain reduction domain. Stage 0 follows the programme; later stages
            // charge from the stage before and release more slowly (programme-dependent release).
            auto& e = c.env;
            e[0] += (targetC > e[0] ? c.attack * (targetC - e[0]) : c.release[0] * (targetC - e[0]));
            float grC = e[0];
            for (int k = 1; k < c.stages; ++k)
            {
                const auto ku = (size_t) k;
                e[ku] += (e[ku - 1] > e[ku] ? c.charge[ku] * (e[ku - 1] - e[ku]) : -c.release[ku] * e[ku]);
                grC = std::max (grC, e[ku]);
            }
            c.limEnv += (targetL > c.limEnv ? c.limAttack : c.limRelease) * (targetL - c.limEnv);
            const float grL = c.limEnv;
            c.controlGr = std::min (grC + grL, 40.0f);
            if (grL > 0.5f)
                blockLim[(size_t) i] = true;

            const int link = settings[(size_t) i].link;
            if (link == 1 || link == 2)
                bus[(size_t) link] = std::max (bus[(size_t) link], c.controlGr);
        }

        // 2. Audio through each channel.
        for (int i = 0; i < numChannels; ++i)
        {
            auto& c = ch[(size_t) i];
            const auto& s = settings[(size_t) i];
            const int link = s.link;
            c.appliedGr = (link == 1 || link == 2) ? bus[(size_t) link] : c.controlGr;
            blockGr[(size_t) i] = std::max (blockGr[(size_t) i], c.appliedGr);

            const float dry = data[i][n];
            float u = c.inHp.hp (dry * toVolts);

            if (tubeColour && profile.transformerSat > 0.0f)
            {
                const float b = c.xfmrBand.lp (u);
                u -= profile.transformerSat * b * b * b;
            }

            const float g = std::pow (10.0f, -c.appliedGr / 20.0f);
            float v = u * g;
            if (tubeColour)
            {
                const float h2 = profile.cellH2 + profile.cellH2PerDb * c.appliedGr;
                v = v + h2 * v * v + profile.cellH3 * v * v * v;
            }
            v = c.dcBlock.hp (v);
            c.lastCell = v;

            float y = v * c.makeup;
            const float t = std::tanh (y / clip);
            y = clip * (t + profile.outputAsym * t * t);
            y = c.outHp.hp (c.outLp.lp (y));

            const float target = s.bypass ? 1.0f : 0.0f;
            if (c.bypassMix != target)
                c.bypassMix = target > c.bypassMix ? std::min (1.0f, c.bypassMix + bypassStep)
                                                   : std::max (0.0f, c.bypassMix - bypassStep);

            const float wet = y * fromVolts;
            data[i][n] = wet + c.bypassMix * (dry - wet);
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
