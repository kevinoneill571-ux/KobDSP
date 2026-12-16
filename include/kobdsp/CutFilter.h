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
// - Optional anti-cramping for the high cut (setAntiCramp): magnitude-matched sections
//   (Vicanek, "Matched Second Order Digital Filters", 2016) keep the analog shape right up
//   to Nyquist, where the bilinear design gets squashed. Use it when not oversampling.
//   Order 2 is GritStrip's LPF.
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
        coefHz = -1.0;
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
    /** High cut only: magnitude-matched (anti-cramped) sections instead of bilinear ones, so the
        response keeps its analog shape near Nyquist. Clears the filter state. No effect on a low cut. */
    void setAntiCramp (bool on)
    {
        antiCramp = on;
        coefHz = -1.0;
        clearState();
        if (fs > 0.0) updateCoef();
    }
    bool getAntiCramp() const noexcept { return antiCramp; }

    void prepare (double sampleRate, int numChannels)
    {
        fs = sampleRate;
        freqSmooth = coefFor (glideMs);
        fadeCoef = coefFor (fadeMs);
        coefHz = -1.0;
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
        if (matched())
        {
            for (; i < n / 2; ++i) y = s.bq[i].tick (y, mc[i]);
            if (n & 1) y = s.bq[maxOrder / 2].tick (y, mc[maxOrder / 2]);
        }
        else
        {
            for (; i < n / 2; ++i) y = s.svf[i].tick (y, g, damping (n, i), hp);
            if (n & 1) y = s.one.tick (y, g, hp);
        }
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

    /** Magnitude of the filter's response at f, for drawing curves (no edge fade applied).
        Pass antiCramp to match a high cut that uses setAntiCramp (true). */
    static double magnitude (Type type, int order, double f, double cutoff, double sampleRate, bool antiCramp = false)
    {
        if (antiCramp && type == Type::highCut)
        {
            const int o = std::clamp (order, 1, maxOrder);
            const double w = 2.0 * pi * clampHz (Type::highCut, cutoff, sampleRate) / sampleRate;
            const double v = 2.0 * pi * std::clamp (f, 0.0, 0.5 * sampleRate) / sampleRate;
            const double cr = std::cos (v), ci = -std::sin (v), c2r = std::cos (2.0 * v), c2i = -std::sin (2.0 * v);
            double mag = 1.0;
            Coefs c[maxOrder / 2 + 1];
            design (o, w, c);
            for (int i = 0; i < o / 2 + (o & 1); ++i)
            {
                const Coefs& q = c[i < o / 2 ? i : maxOrder / 2];
                const double nr = q.b0 + q.b1 * cr + q.b2 * c2r, ni = q.b1 * ci + q.b2 * c2i;
                const double dr = 1.0 + q.a1 * cr + q.a2 * c2r, di = q.a1 * ci + q.a2 * c2i;
                mag *= std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
            }
            return mag;
        }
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
    // Anti-cramped sections: a biquad (or first-order, b2 = a2 = 0) in transposed direct form II.
    struct Coefs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct Df2t
    {
        double z1 = 0, z2 = 0;
        double tick (double x, const Coefs& c)
        {
            const double y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return y;
        }
    };
    struct State { Svf svf[maxOrder / 2]; OnePole one; Df2t bq[maxOrder / 2 + 1]; };

    static constexpr double pi = 3.14159265358979323846;

    static double clampHz (Type type, double hz, double sampleRate)
    {
        return std::clamp (hz, type == Type::lowCut ? 1.0 : 10.0, 0.45 * sampleRate);
    }

    // Butterworth low-pass sections at w (radians/sample), magnitude-matched: poles by impulse
    // invariance, zeros solved so the digital magnitude equals the analog one at DC, Nyquist
    // and the cutoff. A pair too close to Nyquist for impulse invariance falls back to bilinear.
    // c[0 .. order/2 - 1] are the second-order sections, c[maxOrder / 2] the first-order one.
    static void design (int order, double w, Coefs* c)
    {
        for (int i = 0; i < order / 2; ++i)
            if (! matched2 (w, damping (order, i), c[i])) bilinear2 (w, damping (order, i), c[i]);
        if (order & 1)
        {
            const double p = std::exp (-w), m = w / std::sqrt (w * w + pi * pi);
            Coefs& q = c[maxOrder / 2];
            q = Coefs {};
            q.b0 = 0.5 * ((1.0 - p) + m * (1.0 + p));
            q.b1 = 0.5 * ((1.0 - p) - m * (1.0 + p));
            q.a1 = -p;
        }
    }

    // H(s) = w^2 / (s^2 + k w s + w^2), matched (Vicanek 2016), as in GritStrip's LPF.
    static bool matched2 (double w, double k, Coefs& c)
    {
        const double d1 = w * k, d0 = w * w, n0 = w * w;
        const double wp = std::sqrt (d0), zeta = d1 / (2.0 * wp);
        if (wp * std::sqrt (std::max (0.0, 1.0 - zeta * zeta)) > 0.92 * pi || wp > 1.6 * pi) return false;
        const double e = std::exp (-zeta * wp);
        const double a1 = zeta <= 1.0 ? -2.0 * e * std::cos (wp * std::sqrt (1.0 - zeta * zeta))
                                      : -2.0 * e * std::cosh (wp * std::sqrt (zeta * zeta - 1.0));
        const double a2 = e * e;
        auto mag2 = [&] (double v) { const double dr = d0 - v * v, di = d1 * v; return n0 * n0 / (dr * dr + di * di); };
        const double A0 = (1 + a1 + a2) * (1 + a1 + a2), A1 = (1 - a1 + a2) * (1 - a1 + a2), A2 = -4.0 * a2;
        const double B0 = A0 * mag2 (0.0), B1 = A1 * mag2 (pi);
        const double wm = std::clamp (w, 1.0e-4, 0.95 * pi);
        const double sh = std::sin (wm * 0.5) * std::sin (wm * 0.5);
        const double phi0 = 1.0 - sh, phi1 = sh, phi2 = 4.0 * phi0 * phi1;
        const double B2 = (mag2 (wm) * (A0 * phi0 + A1 * phi1 + A2 * phi2) - B0 * phi0 - B1 * phi1) / phi2;
        const double sB0 = std::sqrt (B0), sB1 = std::sqrt (B1), W = 0.5 * (sB0 + sB1);
        const double b0 = 0.5 * (W + std::sqrt (std::max (0.0, W * W + B2)));
        if (b0 <= 0.0) return false;
        c.b0 = b0; c.b1 = 0.5 * (sB0 - sB1); c.b2 = -B2 / (4.0 * b0); c.a1 = a1; c.a2 = a2;
        return true;
    }

    static void bilinear2 (double w, double k, Coefs& c)
    {
        const double cw = std::cos (w), al = std::sin (w) * k * 0.5, inv = 1.0 / (1.0 + al);
        c.b0 = c.b2 = 0.5 * (1.0 - cw) * inv; c.b1 = (1.0 - cw) * inv; c.a1 = -2.0 * cw * inv; c.a2 = (1.0 - al) * inv;
    }

    bool matched() const noexcept { return antiCramp && kind == Type::highCut; }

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
        if (matched() && std::abs (f - coefHz) > 0.0) { design (n, 2.0 * pi * f / fs, mc); coefHz = f; }   // any change
    }

    void clearState() { for (auto& s : st) s = State {}; }

    Type kind;
    int n = 2;
    double fs = 48000.0, glideMs = 20.0, fadeMs = 10.0, lowFadeHz = 10.0, topHz = 20000.0, topRatio = 1.25;
    double freqSmooth = 0.001, fadeCoef = 0.002, enable = 0.0, freq = 0.0, g = 0.0, coefHz = -1.0;
    bool antiCramp = false;
    Coefs mc[maxOrder / 2 + 1];
    std::vector<State> st;
};
} // namespace kobdsp
