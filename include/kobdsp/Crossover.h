// KobDSP: Crossover.h
// Linkwitz-Riley band splitters whose bands add back up to a flat (all-pass) response.
//
//   LinkwitzRiley4   24 dB/oct, two cascaded 2nd-order Butterworth TPT sections: the same
//                    response as juce::dsp::LinkwitzRileyFilter, which SubForge uses.
//                    low + high = 2nd-order all-pass at the cutoff.
//   LinkwitzRiley2   12 dB/oct, from two cascaded bilinear one-poles per side, high side
//                    inverted, as in Clarion's 822 model. low + high = 1st-order all-pass.
//   ThreeBandSplit   low | mid | high from two of either. The low band goes through the
//                    upper crossover's all-pass so all three stay in phase and sum flat.
//                    The two cutoffs may touch (an empty middle band) and it still sums flat.
//
// Use one instance per job: split() and allpass() share the same filter state, so an
// instance is either a splitter or an all-pass (for lining up a dry path), never both.
//
// Standalone: only the C++ standard library, no other KobDSP header.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace kobdsp
{
class LinkwitzRiley4
{
public:
    void prepare (double sampleRate, int numChannels)
    {
        fs = sampleRate;
        st.assign ((size_t) std::max (1, numChannels), State {});
        update();
    }
    void reset() { for (auto& s : st) s = State {}; }

    /** Takes effect at once; the filter tolerates per-sample changes. */
    void setCutoff (double hz) { cutoff = hz; update(); }
    double getCutoff() const noexcept { return cutoff; }

    void split (int c, double x, double& low, double& high) noexcept
    {
        State& s = st[(size_t) c];
        // Section 1 gives the 2nd-order Butterworth low-pass and band-pass; its all-pass is
        // x - 2k * band. Section 2 squares the low-pass into the LR4 low band, and the high
        // band is what the all-pass has left: low + high is the all-pass by construction.
        const Out a = s.a.tick (x, a1, a2, a3);
        low = s.b.tick (a.low, a1, a2, a3).low;
        high = x - 2.0 * k * a.band - low;
    }

    /** The phase of low + high, without splitting: for delaying a dry path to match. */
    double allpass (int c, double x) noexcept
    {
        return x - 2.0 * k * st[(size_t) c].a.tick (x, a1, a2, a3).band;
    }

private:
    struct Out { double low, band; };
    // Trapezoidal state-variable section (Simper's form).
    struct Svf
    {
        double ic1 = 0, ic2 = 0;
        Out tick (double x, double c1, double c2, double c3) noexcept
        {
            const double v3 = x - ic2;
            const double v1 = c1 * ic1 + c2 * v3;
            const double v2 = ic2 + c2 * ic1 + c3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            return { v2, v1 };
        }
    };
    void update()
    {
        const double g = std::tan (3.14159265358979323846 * std::clamp (cutoff, 1.0, 0.4999 * fs) / fs);
        a1 = 1.0 / (1.0 + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    struct State { Svf a, b; };
    static constexpr double k = 1.4142135623730951;   // 1/Q of a 2nd-order Butterworth
    double fs = 48000.0, cutoff = 1000.0, a1 = 1.0, a2 = 0.0, a3 = 0.0;
    std::vector<State> st;
};

class LinkwitzRiley2
{
public:
    void prepare (double sampleRate, int numChannels)
    {
        fs = sampleRate;
        st.assign ((size_t) std::max (1, numChannels), State {});
        update();
    }
    void reset() { for (auto& s : st) s = State {}; }

    void setCutoff (double hz) { cutoff = hz; update(); }
    double getCutoff() const noexcept { return cutoff; }

    void split (int c, double x, double& low, double& high) noexcept
    {
        State& s = st[(size_t) c];
        low = tick (s.lp2, lpB0, lpB0, tick (s.lp1, lpB0, lpB0, x));
        high = -tick (s.hp2, hpB0, -hpB0, tick (s.hp1, hpB0, -hpB0, x));
    }

    double allpass (int c, double x) noexcept { return tick (st[(size_t) c].lp1, a, 1.0, x); }

private:
    // Bilinear one-pole, transposed direct form II; tiny states are flushed to zero.
    double tick (double& z, double b0, double b1, double x) const noexcept
    {
        const double y = b0 * x + z;
        double zz = b1 * x - a * y;
        if (std::fabs (zz) < 1e-30) zz = 0.0;
        z = zz;
        return y;
    }
    void update()
    {
        const double k = std::tan (3.14159265358979323846 * std::clamp (cutoff, 1.0, 0.4999 * fs) / fs);
        a = (k - 1.0) / (k + 1.0);
        lpB0 = k / (1.0 + k);
        hpB0 = 1.0 / (1.0 + k);
    }
    struct State { double lp1 = 0, lp2 = 0, hp1 = 0, hp2 = 0; };
    double fs = 48000.0, cutoff = 1000.0, a = 0.0, lpB0 = 0.5, hpB0 = 0.5;
    std::vector<State> st;
};

/** Three phase-coherent bands from two Linkwitz-Riley crossovers (LinkwitzRiley4 or 2). */
template <typename Crossover>
class ThreeBandSplit
{
public:
    void prepare (double sampleRate, int numChannels)
    {
        lowX.prepare (sampleRate, numChannels);
        highX.prepare (sampleRate, numChannels);
        lowAp.prepare (sampleRate, numChannels);
    }
    void reset() { lowX.reset(); highX.reset(); lowAp.reset(); }

    /** The high cutoff is held at or above the low one. */
    void setCutoffs (double lowHz, double highHz)
    {
        lowX.setCutoff (lowHz);
        highX.setCutoff (std::max (lowHz, highHz));
        lowAp.setCutoff (std::max (lowHz, highHz));
    }

    void split (int c, double x, double& low, double& mid, double& high) noexcept
    {
        double l, rest;
        lowX.split (c, x, l, rest);
        highX.split (c, rest, mid, high);
        low = lowAp.allpass (c, l);
    }

private:
    Crossover lowX, highX, lowAp;
};
} // namespace kobdsp
