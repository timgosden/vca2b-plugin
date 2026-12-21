#include "TubeStages.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace vca2b
{

double Triode::current (double vgk, double vpk) const
{
    if (vpk <= 0.0)
        return 0.0;
    const double z = kp * (1.0 / mu + vgk / std::sqrt (kvb + vpk * vpk));
    const double soft = z > 30.0 ? z : std::log1p (std::exp (z));
    const double e1 = vpk / kp * soft;
    return e1 > 0.0 ? 2.0 * std::pow (e1, ex) / kg1 : 0.0;
}

// Root of a decreasing function on [lo, hi] by bisection (all the circuit equations here are monotone).
static double solveDecreasing (const std::function<double (double)>& f, double lo, double hi, int iterations = 60)
{
    for (int k = 0; k < iterations; ++k)
    {
        const double mid = 0.5 * (lo + hi);
        (f (mid) > 0.0 ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

// Grid conduction: past 0 V the grid draws current through its source resistance, which holds the
// grid-cathode voltage to a few hundred millivolts. A soft knee keeps the transfer smooth.
static double gridClamp (double vgk)
{
    return vgk <= 0.0 ? vgk : 0.4 * std::tanh (vgk / 0.4);
}

//==============================================================================
// Gain cell

void GainCell::build (float driveIn, float imbalanceIn)
{
    drive = std::clamp (driveIn, 1.0e-4f, 2.0f);
    imbalance = std::clamp (imbalanceIn, -0.2f, 0.2f);

    const auto tube = Triode::ecc81();
    constexpr double supply = 110.0;           // TR2 centre tap
    constexpr double rk = 274.0 + 50.0;        // R3/R4 plus half the 100R balance pot P2
    constexpr double rWinding = 300.0;         // output transformer half-primary (DC)

    // Anode current (mA) against grid voltage, solving the cathode feedback exactly.
    constexpr int n = 8192;
    constexpr double gLo = -16.0, gHi = 2.0;
    plate.y.resize (n);
    plate.x0 = (float) gLo;
    plate.inv = (float) ((n - 1) / (gHi - gLo));
    for (int i = 0; i < n; ++i)
    {
        const double vg = gLo + (gHi - gLo) * i / (n - 1);
        const double ip = solveDecreasing ([&] (double I)
        {
            return tube.current (gridClamp (vg - I * rk), supply - I * (rk + rWinding)) - I;
        }, 0.0, 0.2);
        plate.y[(size_t) i] = (float) (ip * 1000.0);
    }

    // Small-signal differential gain against bias, then gain reduction against bias.
    auto gm = [&] (double vb)
    {
        const double h = 0.01;
        return ((double) plate ((float) (vb + h)) - (double) plate ((float) (vb - h))) / (2.0 * h);
    };
    const double g0 = gm (0.0);
    std::vector<std::pair<double, double>> grAtBias;   // (gr dB, bias) rising in gr
    for (double vb = 0.0; vb > gLo + 0.5; vb -= 0.002)
    {
        const double g = gm (vb);
        if (g <= 0.0)
            break;
        const double gr = 20.0 * std::log10 (g0 / g);
        if (grAtBias.empty() || gr > grAtBias.back().first)
            grAtBias.push_back ({ gr, vb });
        if (gr > maxGr + 1.0)
            break;
    }

    constexpr int m = 1601;   // 0..40 dB in 0.025 dB
    biasTable.y.resize (m);
    biasTable.x0 = 0.0f;
    biasTable.inv = (float) ((m - 1) / maxGr);
    size_t j = 0;
    for (int i = 0; i < m; ++i)
    {
        const double want = maxGr * i / (m - 1);
        while (j + 2 < grAtBias.size() && grAtBias[j + 1].first < want)
            ++j;
        const auto& a = grAtBias[j];
        const auto& b = grAtBias[std::min (j + 1, grAtBias.size() - 1)];
        const double t = b.first > a.first ? std::clamp ((want - a.first) / (b.first - a.first), 0.0, 1.0) : 0.0;
        biasTable.y[(size_t) i] = (float) (a.second + t * (b.second - a.second));
    }

    // Unity small-signal gain at rest, no DC at rest. A change of bias still leaks through the
    // imbalance (the real cell's "thump"); the transformer high-pass after the cell takes it out.
    const double gDiff = g0 * (2.0 + imbalance);
    norm = (float) (1.0 / (gDiff * drive));
    restDc = plate (0.0f) * (1.0f - (1.0f + imbalance));
}

//==============================================================================
// Output stage

void OutputStage::build (float clipDbu, float imbalance)
{
    const auto v83 = Triode::ecc83();
    const auto v82 = Triode::ecc82();

    // --- ECC83 long-tailed pair: grids at +xd/2 and -xd/2, shared tail.
    constexpr double ra = 200.0e3, rkLtp = 511.0, rTail = 15.4e3, bLtp = 240.0, vNeg = -15.0;
    auto ltp = [&] (double xd, double& va1, double& va2)
    {
        double i1 = 0.0, i2 = 0.0;
        auto anode = [&] (double vg, double vt)
        {
            return solveDecreasing ([&] (double I)
            {
                const double vk = vt + I * rkLtp;
                return v83.current (gridClamp (vg - vk), bLtp - I * ra - vk) - I;
            }, 0.0, 0.005, 44);
        };
        solveDecreasing ([&] (double vt)
        {
            i1 = anode (0.5 * xd, vt);
            i2 = anode (-0.5 * xd, vt);
            return i1 + i2 - (vt - vNeg) / rTail;
        }, -15.0, 20.0, 44);
        va1 = bLtp - i1 * ra;
        va2 = bLtp - i2 * ra;
    };

    // --- ECC82 push-pull: grids AC coupled from the LTP anodes (0.33u into 1M), cathodes 4K7 bypassed.
    constexpr double b82 = 270.0, rk82 = 4.7e3, rw82 = 200.0, rl82 = 6.0e3;
    const double i0 = solveDecreasing ([&] (double I)
    {
        return v82.current (-I * rk82, b82 - I * (rk82 + rw82)) - I;
    }, 0.0, 0.05);
    const double vk0 = i0 * rk82;
    auto half = [&] (double vgAc, double scale)
    {
        return scale * solveDecreasing ([&] (double I)
        {
            const double vpk = b82 - vk0 - i0 * rw82 - (I - i0) * rl82;
            return v82.current (gridClamp (vgAc - vk0), vpk) - I;
        }, 0.0, 0.1, 44);
    };

    double va10, va20;
    ltp (0.0, va10, va20);
    auto openLoop = [&] (double xd)
    {
        double va1, va2;
        ltp (xd, va1, va2);
        return half (va1 - va10, 1.0) - half (va2 - va20, 1.0 + imbalance);
    };

    constexpr int n = 1025;
    constexpr double xdMax = 12.0;
    std::vector<double> xd (n), yo (n);
    for (int i = 0; i < n; ++i)
    {
        xd[(size_t) i] = -xdMax + 2.0 * xdMax * i / (n - 1);
        yo[(size_t) i] = openLoop (xd[(size_t) i]);
    }
    const double y0 = openLoop (0.0);
    for (auto& v : yo)
        v -= y0;
    const double a0 = (openLoop (1.0e-3) - openLoop (-1.0e-3)) / 2.0e-3;

    // --- Overall feedback (R12/R13 to the second LTP grid), about 20 dB of loop gain.
    // Closed loop: u = xd + beta * y. Build y(u) on a uniform u grid.
    const double beta = 9.0 / std::max (1.0e-9, std::abs (a0));
    std::vector<double> u (n);
    for (int i = 0; i < n; ++i)
        u[(size_t) i] = xd[(size_t) i] + beta * (a0 >= 0.0 ? 1.0 : -1.0) * yo[(size_t) i];
    // Smooth (monotone cubic, Fritsch-Carlson) through the solved points: straight lines between
    // them would put a tiny corner at every point, and at high drive those corners alias.
    std::vector<double> slope (n, 0.0);
    {
        std::vector<double> sec (n - 1);
        for (int i = 0; i < n - 1; ++i)
            sec[(size_t) i] = (yo[(size_t) i + 1] - yo[(size_t) i]) / std::max (1.0e-12, u[(size_t) i + 1] - u[(size_t) i]);
        slope[0] = sec[0];
        slope[(size_t) n - 1] = sec[(size_t) n - 2];
        for (int i = 1; i < n - 1; ++i)
        {
            const double a = sec[(size_t) i - 1], b = sec[(size_t) i];
            slope[(size_t) i] = a * b <= 0.0 ? 0.0 : 2.0 * a * b / (a + b);    // harmonic mean keeps it monotone
        }
    }
    auto closed = [&] (double uu)
    {
        if (uu <= u.front()) return yo.front();
        if (uu >= u.back()) return yo.back();
        const auto it = std::upper_bound (u.begin(), u.end(), uu);
        const auto k = (size_t) std::distance (u.begin(), it);
        const double h = std::max (1.0e-12, u[k] - u[k - 1]);
        const double t = (uu - u[k - 1]) / h, t2 = t * t, t3 = t2 * t;
        return (2.0 * t3 - 3.0 * t2 + 1.0) * yo[k - 1] + (t3 - 2.0 * t2 + t) * h * slope[k - 1]
             + (-2.0 * t3 + 3.0 * t2) * yo[k] + (t3 - t2) * h * slope[k];
    };
    const double gc = (closed (1.0e-3) - closed (-1.0e-3)) / 2.0e-3;

    // --- Input scale so the stage reaches 1 % THD at clipDbu (peak 10^(dBu/20) in our units).
    const double clipPeak = std::pow (10.0, std::clamp ((double) clipDbu, 10.0, 40.0) / 20.0);
    auto shaped = [&] (double x, double k) { return closed (k * x) / (gc * k); };
    auto thd = [&] (double k)
    {
        constexpr int pts = 128;
        double re[6] {}, im[6] {};
        for (int i = 0; i < pts; ++i)
        {
            const double ph = 2.0 * M_PI * i / pts;
            const double y = shaped (clipPeak * std::sin (ph), k);
            for (int h = 1; h <= 5; ++h)
            {
                re[h] += y * std::cos (h * ph);
                im[h] += y * std::sin (h * ph);
            }
        }
        double harm = 0.0;
        for (int h = 2; h <= 5; ++h)
            harm += re[h] * re[h] + im[h] * im[h];
        return std::sqrt (harm / std::max (1.0e-30, re[1] * re[1] + im[1] * im[1]));
    };
    double lo = std::log (1.0e-4), hi = std::log (10.0);
    for (int it = 0; it < 50; ++it)
    {
        const double mid = 0.5 * (lo + hi);
        (thd (std::exp (mid)) < 0.01 ? lo : hi) = mid;
    }
    const double k = std::exp (0.5 * (lo + hi));

    constexpr int m = 8192;
    const double xMax = 4.0 * clipPeak;
    transfer.y.resize (m);
    transfer.x0 = (float) -xMax;
    transfer.inv = (float) ((m - 1) / (2.0 * xMax));
    const double off = shaped (0.0, k);
    for (int i = 0; i < m; ++i)
        transfer.y[(size_t) i] = (float) (shaped (-xMax + 2.0 * xMax * i / (m - 1), k) - off);
    transfer.buildArea2();
}

} // namespace vca2b
