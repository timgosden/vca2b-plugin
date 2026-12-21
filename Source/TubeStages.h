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

private:
    Table transfer;
};

} // namespace vca2b
