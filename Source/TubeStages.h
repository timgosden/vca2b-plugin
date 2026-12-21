// Component-level tube stages of the LCA 2B amplifier board (TE151-42), built from the schematic values.
//
// Triodes use Norman Koren's equations. Each stage works with fixed resistive loads, so its transfer
// is a function of the grid voltage alone; that is solved exactly once (prepare) and read from a table
// per sample, which keeps the cost close to a waveshaper.
//
//  GainCell    ECC81 (12AT7) push-pull VCA: signal in antiphase on the two grids from the split input
//              transformer, control voltage common to both grids. Cathodes 274R + half of the 100R
//              balance pot, anodes into the output transformer from +110 V. Gain reduction comes from
//              the bias moving the triodes down their curves, so the harmonics (mostly 3rd, a little
//              2nd from imbalance) grow with gain reduction the way the real cell's do.
//  OutputStage ECC83 (12AX7) long-tailed pair (200K anodes from +240 V, 511R cathodes, 15K4 tail to
//              -15 V) driving an ECC82 (12AU7) push-pull pair (4K7 bypassed cathodes, +270 V) into the
//              output transformer, with overall feedback to the second LTP grid.
#pragma once

#include <cmath>
#include <vector>

namespace vca2b
{

struct Triode
{
    double mu, ex, kg1, kp, kvb;
    // Anode current (A) for grid-cathode and anode-cathode voltages.
    double current (double vgk, double vpk) const;

    static Triode ecc81() { return { 60.0, 1.35, 460.0, 300.0, 300.0 }; }
    static Triode ecc82() { return { 21.5, 1.3, 1180.0, 84.0, 300.0 }; }
    static Triode ecc83() { return { 100.0, 1.4, 1060.0, 600.0, 300.0 }; }
};

// Uniform table with linear interpolation, clamped at the ends.
struct Table
{
    std::vector<float> y;
    float x0 = 0.0f, inv = 1.0f;

    float operator() (float x) const
    {
        float p = (x - x0) * inv;
        const float last = (float) (y.size() - 1);
        if (p <= 0.0f) return y.front();
        if (p >= last) return y.back();
        const auto i = (size_t) p;
        const float f = p - (float) i;
        return y[i] + f * (y[i + 1] - y[i]);
    }

    // Running integral of the interpolated curve (for anti-aliasing), from x0.
    std::vector<double> area;

    void buildArea()
    {
        area.assign (y.size(), 0.0);
        const double h = 1.0 / inv;
        for (size_t i = 1; i < y.size(); ++i)
            area[i] = area[i - 1] + 0.5 * h * ((double) y[i - 1] + (double) y[i]);
    }

    // Integral of the curve from x0 to x; flat (clamped) outside the table, like operator().
    double integral (double x) const
    {
        const double h = 1.0 / inv;
        const double p = (x - x0) * inv;
        const double last = (double) (y.size() - 1);
        if (p <= 0.0) return (double) y.front() * (x - x0);
        if (p >= last) return area.back() + (double) y.back() * (x - (x0 + last * h));
        const auto i = (size_t) p;
        const double d = (p - (double) i) * h;
        const double slope = ((double) y[i + 1] - (double) y[i]) * inv;
        return area[i] + (double) y[i] * d + 0.5 * slope * d * d;
    }

    // Second integral (the integral of integral()), for second-order anti-aliasing.
    std::vector<double> area2;

    void buildArea2()
    {
        buildArea();
        area2.assign (y.size(), 0.0);
        const double h = 1.0 / inv;
        for (size_t i = 1; i < y.size(); ++i)
        {
            const double slope = ((double) y[i] - (double) y[i - 1]) * inv;
            area2[i] = area2[i - 1] + area[i - 1] * h + (double) y[i - 1] * h * h / 2.0 + slope * h * h * h / 6.0;
        }
    }

    double integral2 (double x) const
    {
        const double h = 1.0 / inv;
        const double p = (x - x0) * inv;
        const double last = (double) (y.size() - 1);
        if (p <= 0.0) { const double d = x - x0; return (double) y.front() * d * d / 2.0; }
        if (p >= last)
        {
            const double d = x - (x0 + last * h);
            return area2.back() + area.back() * d + (double) y.back() * d * d / 2.0;
        }
        const auto i = (size_t) p;
        const double d = (p - (double) i) * h;
        const double slope = ((double) y[i + 1] - (double) y[i]) * inv;
        return area2[i] + area[i] * d + (double) y[i] * d * d / 2.0 + slope * d * d * d / 6.0;
    }
};

// Second-order antiderivative anti-aliasing (Bilbao, Esqueda, Parker and Valimaki 2017) of the
// part of a curve that is not a straight line, as Antialias below but one sample late and with
// much stronger suppression. The straight part is delayed by the same one sample, so the two
// stay aligned; the caller's latency includes that sample.
struct Antialias2
{
    double x1 = 0.0, x2 = 0.0, d1 = 0.0;   // last two inputs, last first divided difference
    double lin1 = 0.0;
    int primed = 0;

    void reset() { primed = 0; }

    // f: the curve, r1: integral of (f (x) - x), r2: integral of r1
    template <typename Curve, typename R1, typename R2>
    float process (double x, Curve&& f, R1&& r1, R2&& r2)
    {
        constexpr double eps = 1.0e-4;
        const auto firstDiff = [&] (double a, double b)
        {
            return std::abs (a - b) > eps ? (r2 (a) - r2 (b)) / (a - b) : r1 (0.5 * (a + b));
        };
        const auto residualAt = [&] (double v) { return f (v) - v; };

        if (primed < 2)
        {
            const double out = primed == 0 ? x : x1 + residualAt (x1);
            d1 = primed == 0 ? 0.0 : firstDiff (x, x1);
            x2 = x1;
            x1 = x;
            ++primed;
            return (float) (primed == 1 ? x + residualAt (x) : out);
        }

        const double d0 = firstDiff (x, x1);
        double residual;
        if (std::abs (x - x2) > eps)
            residual = 2.0 * (d0 - d1) / (x - x2);
        else
        {
            const double mid = 0.5 * (x + x2), delta = mid - x1;
            residual = std::abs (delta) > eps
                         ? 2.0 / delta * (r1 (mid) + (r2 (x1) - r2 (mid)) / delta)
                         : residualAt (0.5 * (mid + x1));
        }
        const double out = x1 + residual;      // the straight part, one sample late like the residual
        x2 = x1;
        x1 = x;
        d1 = d0;
        return (float) out;
    }
};

// First-order antiderivative anti-aliasing (Parker, Zavalishin and Le Bivic, DAFx 2016),
// applied only to the part of a curve that is not a straight line. The straight part
// (unity gain through the origin) passes untouched, so the frequency response, latency
// and phase of clean signals are exactly as before; only the distortion is band-limited.
struct Antialias
{
    double lastX = 0.0, lastR = 0.0;
    bool primed = false;

    void reset() { primed = false; }

    // f: the curve, rInt: integral of (f (x) - x) from a fixed point.
    template <typename Curve, typename CurveIntegral>
    float process (double x, Curve&& f, CurveIntegral&& rInt)
    {
        const double r = rInt (x);
        double residual;
        if (primed && std::abs (x - lastX) > 1.0e-5)
            residual = (r - lastR) / (x - lastX);
        else
        {
            const double m = primed ? 0.5 * (x + lastX) : x;
            residual = f (m) - m;
        }
        primed = true;
        lastX = x;
        lastR = r;
        return (float) (x + residual);
    }
};

class GainCell
{
public:
    // drive: grid volts (peak) per unit of input ("dBu volts", 1.0 = 0 dBu peak).
    // imbalance: fractional mismatch between the two halves after trimming.
    void build (float drive, float imbalance);

    // Grid bias for a gain reduction in dB (0..maxGr), interpolated.
    float biasFor (float grDb) const { return biasTable (grDb); }

    // One sample: input in dBu volts, bias from biasFor(). Unity small-signal gain at rest.
    // 'amount' scales the grid drive (THD control): 1 = as measured, 2 = twice the swing.
    float process (float x, float bias, float amount = 1.0f) const
    {
        const float s = drive * amount * x;
        const float a = plate (bias + s);
        const float b = plate (bias - s) * (1.0f + imbalance);
        return (a - b - restDc) * norm / amount;
    }

    static constexpr float maxGr = 40.0f;

private:
    Table plate;       // anode current (mA) against grid voltage
    Table biasTable;   // grid bias against dB of gain reduction
    float drive = 0.03f, imbalance = 0.0f, norm = 1.0f, restDc = 0.0f;
};

class OutputStage
{
public:
    // clipDbu: output level where the stage reaches 1 % THD (spec: > +26 dBu).
    // imbalance: mismatch of the two ECC82 halves.
    void build (float clipDbu, float imbalance);

    // Input and output in dBu volts, unity small-signal gain. 'amount' as for the gain cell.
    float process (float x, float amount = 1.0f) const { return transfer (x * amount) / amount; }

    // The same with its clipping band-limited (state per channel).
    float process (float x, float amount, Antialias& state) const
    {
        const double u = (double) x * amount;
        return state.process (u, [this] (double v) { return (double) transfer ((float) v); },
                              [this] (double v) { return transfer.integral (v) - 0.5 * v * v; }) / amount;
    }

    float process (float x, float amount, Antialias2& state) const
    {
        const double u = (double) x * amount;
        return state.process (u, [this] (double v) { return (double) transfer ((float) v); },
                              [this] (double v) { return transfer.integral (v) - 0.5 * v * v; },
                              [this] (double v) { return transfer.integral2 (v) - v * v * v / 6.0; }) / amount;
    }

private:
    Table transfer;
};

} // namespace vca2b
