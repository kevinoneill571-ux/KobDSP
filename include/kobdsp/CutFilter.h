// KobDSP: CutFilter.h
// Low cut (high-pass) and high cut (low-pass), Butterworth, order 1..8 (6..48 dB/oct).
//
// - Built from topology-preserving state-variable sections (Zavalishin / Simper), so the
//   cutoff can move every sample without zipper noise or blow-ups.
// - The cutoff glides (one-pole, 20 ms by default) and switching on or off crossfades
//   (10 ms by default), so neither clicks.
// - Off, or turned all the way to its edge, it passes the input through bit for bit:
//   a low cut fades out below 10 Hz and is transparent at 0 Hz; a high cut fades out
//   over its top 1.25x (16 -> 20 kHz by default) and is transparent at the top.
// - With order 4 and the defaults it is sample-for-sample CrystalShift's Low Cut / Hi Cut.
//
// Standalone: only the C++ standard library, no other KobDSP header.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace kobdsp
{
class CutFilter
{
public:
    enum class Type { lowCut, highCut };
    static constexpr int maxOrder = 8;

    explicit CutFilter (Type type = Type::lowCut, int order = 2)
        : kind (type), freq (type == Type::highCut ? 20000.0 : 0.0) { setOrder (order); }

    /** Order 1..8 (6 dB/oct each). Clears the filter state. */
    void setOrder (int order)
    {
        n = std::clamp (order, 1, maxOrder);
        clearState();
    }
    int getOrder() const noexcept { return n; }
    Type getType() const noexcept { return kind; }

    /** Glide time for cutoff changes and crossfade time for on/off, in ms. Call before prepare(). */
    void setGlideMs (double ms) noexcept { glideMs = std::max (0.0, ms); }
    void setFadeMs (double ms) noexcept { fadeMs = std::max (0.0, ms); }
    /** Low cut: blend in from 0 Hz up to this frequency (default 10 Hz). */
    void setLowCutFadeHz (double hz) noexcept { lowFadeHz = std::max (1.0e-6, hz); }
    /** High cut: fully transparent at this frequency, fully in at top / ratio (defaults 20 kHz, 1.25). */
    void setHighCutTop (double hz, double ratio = 1.25) noexcept { topHz = hz; topRatio = std::max (1.000001, ratio); }

    void prepare (double sampleRate, int numChannels)
    {
        fs = sampleRate;
        freqSmooth = coefFor (glideMs);
        fadeCoef = coefFor (fadeMs);
        st.assign ((size_t) std::max (1, numChannels), State {});
    }

    /** Jump straight to a state: no glide, no fade. */
    void reset (bool on, double hz)
    {
        clearState();
        enable = on ? 1.0 : 0.0;
        freq = hz;
        updateCoef();
    }

    /** Advance the glide and the fade by one sample. Call once per sample, before process(). */
    void tick (bool on, double hz)
    {
        if (on && enable < 1e-6) clearState();   // waking from fully off: start clean
        enable += fadeCoef * ((on ? 1.0 : 0.0) - enable);
        freq += freqSmooth * (hz - freq);
        updateCoef();
    }

    /** One sample of one channel. */
    double process (int channel, double x)
    {
        if (enable < 1e-6) return x;
        State& s = st[(size_t) channel];
        const bool hp = kind == Type::lowCut;
        double y = x;
        int i = 0;
        for (; i < n / 2; ++i) y = s.svf[i].tick (y, g, damping (n, i), hp);
        if (n & 1) y = s.one.tick (y, g, hp);
        const double amt = enable * edgeAmount();
        return x + amt * (y - x);
    }

    /** A block: ticks once per sample and processes every channel. */
    template <typename T>
    void process (T* const* channels, int numChannels, int numSamples, bool on, double hz)
    {
        const int nc = std::min (numChannels, (int) st.size());
        for (int k = 0; k < numSamples; ++k)
        {
            tick (on, hz);
            if (enable < 1e-6) continue;
            for (int c = 0; c < nc; ++c) channels[c][k] = (T) process (c, (double) channels[c][k]);
        }
    }

    /** True while the filter is (or is fading) in. */
    bool isActive() const noexcept { return enable >= 1e-6; }

    /** Magnitude of the analog-matched response at f, for drawing curves (no edge fade applied). */
    static double magnitude (Type type, int order, double f, double cutoff, double sampleRate)
    {
        const double w = std::tan (3.14159265358979323846 * std::clamp (f, 0.0, 0.4999 * sampleRate) / sampleRate)
                       / std::tan (3.14159265358979323846 * std::clamp (cutoff, 1.0e-3, 0.4999 * sampleRate) / sampleRate);
        const double r = type == Type::lowCut ? (w > 0.0 ? 1.0 / w : 1.0e300) : w;
        return 1.0 / std::sqrt (1.0 + std::pow (r, 2.0 * std::clamp (order, 1, maxOrder)));
    }

private:
    // 1/Q of each second-order section, Butterworth, correctly rounded.
    static double damping (int order, int i) noexcept
    {
        static constexpr double k[maxOrder + 1][4] = {
            {}, {},
            { 1.4142135623730951 },
            { 1.0 },
            { 1.8477590650225735, 0.7653668647301796 },
            { 1.618033988749895, 0.6180339887498949 },
            { 1.9318516525781366, 1.4142135623730951, 0.5176380902050415 },
            { 1.8019377358048383, 1.246979603717467, 0.4450418679126288 },
            { 1.9615705608064609, 1.6629392246050905, 1.1111404660392044, 0.39018064403225655 },
        };
        return k[order][i];
    }

    struct Svf
    {
        double ic1 = 0, ic2 = 0;
        double tick (double x, double gc, double k, bool highPass)
        {
            const double a1 = 1.0 / (1.0 + gc * (gc + k));
            const double a2 = gc * a1, a3 = gc * a2;
            const double v3 = x - ic2;
            const double v1 = a1 * ic1 + a2 * v3;
            const double v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            return highPass ? x - k * v1 - v2 : v2;
        }
    };
    struct OnePole
    {
        double s = 0;
        double tick (double x, double gc, bool highPass)
        {
            const double v = (x - s) * (gc / (1.0 + gc));
            const double lp = v + s;
            s = lp + v;
            return highPass ? x - lp : lp;
        }
    };
    struct State { Svf svf[maxOrder / 2]; OnePole one; };

    double coefFor (double ms) const { return ms <= 0.0 ? 1.0 : 1.0 - std::exp (-1.0 / (ms * 0.001 * fs)); }

    double edgeAmount() const
    {
        if (kind == Type::lowCut) return std::clamp (freq / lowFadeHz, 0.0, 1.0);
        return std::clamp (std::log (topHz / std::max (freq, 1.0)) / std::log (topRatio), 0.0, 1.0);
    }

    void updateCoef()
    {
        const double f = std::clamp (freq, kind == Type::lowCut ? 1.0 : 10.0, 0.45 * fs);
        g = std::tan (3.14159265358979 * f / fs);
    }

    void clearState() { for (auto& s : st) s = State {}; }

    Type kind;
    int n = 2;
    double fs = 48000.0, glideMs = 20.0, fadeMs = 10.0, lowFadeHz = 10.0, topHz = 20000.0, topRatio = 1.25;
    double freqSmooth = 0.001, fadeCoef = 0.002, enable = 0.0, freq = 0.0, g = 0.0;
    std::vector<State> st;
};
} // namespace kobdsp
