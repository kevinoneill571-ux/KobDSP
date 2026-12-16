// KobDSP: Duress.h
// Duress: a distortion compressor modelled on the behaviour of the classic EL8-style unit.
// Fixed threshold driven by the Input knob, 9 ratio curves (each with its own knee), a fast log-domain
// detector (fast release rides the waveform and adds low-frequency distortion, as on the hardware),
// detector HP / band emphasis / stereo link, and Dist 2 / Dist 3 / audio HP colour stages.
// Two additions for drums: GRIT (output dirt: DRIVE overdrive, FUZZ hard clip or CRUSH bit/rate reduction,
// level-matched, its fizz rolled off) and MIX (parallel compression against the latency-matched dry signal).
// The colour stage runs 2x oversampled (KobDSP Oversampler) so its harmonics do not alias.
// Header-only, no JUCE. Lifted from the Duress plug-in (Source/DuressDSP.h): the same sample for sample.
//
// Built from KobDSP pieces: needs Oversampler.h beside it.
#pragma once

#include "Oversampler.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace kobdsp
{
namespace duress
{
enum class Mode { normal, opto, nuke, brit };

struct RatioDef { const char* name; double ratio; double kneeDb; Mode mode; };

inline constexpr std::array<RatioDef, 9> kRatios {{
    { "1:1",  1.0,    0.0,  Mode::normal },
    { "2:1",  2.0,    30.0, Mode::normal },  // very soft knee: compresses well below threshold
    { "3:1",  3.0,    18.0, Mode::normal },
    { "4:1",  4.0,    14.0, Mode::normal },
    { "6:1",  6.0,    10.0, Mode::normal },
    { "10:1", 10.0,   8.0,  Mode::opto },    // two-stage, program-dependent release
    { "20:1", 20.0,   4.0,  Mode::normal },
    { "NUKE", 1000.0, 0.0,  Mode::nuke },    // brick wall
    { "BRIT", 20.0,   2.0,  Mode::brit },    // all buttons in: big peaks pushed past flat, extra grit
}};

inline constexpr double kThresholdDb = -14.0; // dBFS after the Input gain

inline double knobToDb (double k) { return 6.0 * (k - 5.0); }                  // 5 = unity, 10 = +30 dB
inline double knobToGain (double k) { return k <= 0.0 ? 0.0 : std::pow (10.0, knobToDb (k) / 20.0); }
inline double attackSeconds (double k) { return 0.00005 * std::pow (600.0, k / 10.0); } // 50 µs … 30 ms
inline double releaseSeconds (double k) { return 0.05 * std::pow (70.0, k / 10.0); }    // 50 ms … 3.5 s
// GRIT types: 0 DRIVE (two-stage tube overdrive, up to +36 dB), 1 FUZZ (hard asymmetric clip, up to +45 dB, more
// lopsided as it goes), 2 CRUSH (a little drive, up to +8 dB, then bit and sample-rate reduction; loud hits crushed
// to fewer bits than the quiet signal between them, which keeps its own "whisper").
// DRIVE and FUZZ follow a curve (k/10)^1.3: low and middle settings stay moderate, the top end goes heavy.
inline double gritDriveDb (double k, int type)
{
    if (type == 2) return 0.8 * k;
    return (type == 1 ? 45.0 : 36.0) * std::pow (std::max (0.0, k) / 10.0, 1.3);
}
inline double gritShape (double u, int type, double k = 0.0)
{
    if (type == 1)
    {
        const double b = 0.35 + 0.025 * k; // more asymmetric (sputtery, more even harmonics) as it turns up
        auto clip = [] (double v) { return v / std::pow (1.0 + std::pow (std::abs (v), 4.0), 0.25); };
        return clip (u + b) - clip (b);
    }
    const double s1 = std::tanh (u + 0.25) - std::tanh (0.25);
    return std::tanh (1.6 * s1) / 1.6;
}
/** Make-up that keeps a -14 dBFS sine (peak 0.2) at the same RMS through the shaper. */
inline double gritMakeupExact (double d, int type, double k)
{
    constexpr double xr = 0.2;
    constexpr int N = 64;
    double eIn = 0, eOut = 0, mean = 0;
    double ys[N];
    for (int i = 0; i < N; ++i) { const double x = xr * std::sin (2.0 * M_PI * (i + 0.5) / N); ys[i] = gritShape (d * x, type, k); mean += ys[i] / N; eIn += x * x; }
    for (int i = 0; i < N; ++i) eOut += (ys[i] - mean) * (ys[i] - mean); // DC is removed later, so leave it out
    return std::sqrt (eIn / std::max (1e-18, eOut));
}
/** gritMakeupExact tabulated over the knob (0–10) for each type: cheap per sample. */
struct GritMakeupTable
{
    static constexpr int kSteps = 200;
    double t[3][kSteps + 1];
    GritMakeupTable()
    {
        for (int type = 0; type < 3; ++type)
            for (int i = 0; i <= kSteps; ++i)
            {
                const double k = 10.0 * i / kSteps;
                t[type][i] = gritMakeupExact (std::pow (10.0, gritDriveDb (k, type) / 20.0), type, k);
            }
    }
    double operator() (double k, int type) const
    {
        const double x = std::clamp (k, 0.0, 10.0) / 10.0 * kSteps;
        const int i = std::min ((int) x, kSteps - 1);
        const double f = x - i;
        return t[type][i] + (t[type][i + 1] - t[type][i]) * f;
    }
};
inline const GritMakeupTable& gritMakeup() { static const GritMakeupTable table; return table; }

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal" // exact compare is the point: it detects knob moves
#endif
struct Params
{
    float input = 5.0f, attack = 5.0f, release = 5.0f, output = 5.0f;
    int ratio = 3;          // index into kRatios
    bool detHp = false, detBand = false, link = true;
    int dist = 0;           // 0 none, 2 = Dist 2, 3 = Dist 3
    bool audioHp = false;
    bool active = true;     // the IN button
    float grit = 0.0f;      // 0–10, 0 = clean
    int gritType = 0;       // 0 DRIVE, 1 FUZZ, 2 CRUSH
    float mix = 100.0f;     // % wet (parallel compression below 100)
    bool operator== (const Params& o) const
    {
        return input == o.input && attack == o.attack && release == o.release && output == o.output
            && ratio == o.ratio && detHp == o.detHp && detBand == o.detBand && link == o.link && dist == o.dist
            && audioHp == o.audioHp && active == o.active && grit == o.grit && gritType == o.gritType && mix == o.mix;
    }
    bool operator!= (const Params& o) const { return ! (*this == o); }
};
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    void set (double nb0, double nb1, double nb2, double a0, double na1, double na2)
    {
        b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0;
    }
    void highPass (double f, double q, double fs)
    {
        const double w = 2.0 * M_PI * f / fs, c = std::cos (w), al = std::sin (w) / (2.0 * q);
        set ((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void peak (double f, double q, double gainDb, double fs)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * M_PI * f / fs, c = std::cos (w), al = std::sin (w) / (2.0 * q);
        set (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    double process (double x)
    {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
    void reset() { x1 = x2 = y1 = y2 = 0; }
};

class Engine
{
public:
    static constexpr int kMaxChannels = 2;

    void prepare (double sampleRate, int maxBlockSize, int numChannels)
    {
        fs = sampleRate;
        channels = std::clamp (numChannels, 1, kMaxChannels);
        maxBlock = std::max (1, maxBlockSize);
        os.prepare (channels, maxBlock);
        latencySamples = (int) std::lround (os.latencyInSamples());
        for (auto& d : dryDelay) d.assign ((size_t) latencySamples + 1, 0.0f);
        for (auto& b : wet) b.assign ((size_t) maxBlock, 0.0f);
        dirty = true;
        reset();
    }

    void reset()
    {
        for (auto& s : st) { s.detHp.reset(); s.detBand.reset(); s.audHp.reset(); s.env = s.slow = s.dcx = s.dcy = s.glp = s.gdcx = s.gdcy = s.ph = s.held = s.cenv = 0; }
        for (auto& d : dryDelay) std::fill (d.begin(), d.end(), 0.0f);
        delayPos = 0;
        gIn = targetIn; gOut = targetOut; mix = p.active ? 1.0 : 0.0; gritSm = targetGrit; wetMix = targetMix;
    }

    void setParams (const Params& np)
    {
        if (np == p && ! dirty) return;
        p = np; dirty = false;
        const auto& r = kRatios[(size_t) std::clamp (p.ratio, 0, (int) kRatios.size() - 1)];
        R = r.ratio; W = r.kneeDb; mode = r.mode;
        auto tc = [] (double t, double rate) { return 1.0 - std::exp (-1.0 / (t * rate)); };
        const double atk = attackSeconds (p.attack), rel = releaseSeconds (p.release);
        aA = tc (mode == Mode::nuke ? std::min (atk, 0.0005) : atk, fs);
        aR = tc (mode == Mode::opto ? rel * 0.4 : rel, fs);
        aSlowUp = tc (0.4, fs);
        aSlowDn = tc (rel * 5.0, fs);
        aSmooth = tc (0.02, fs);
        aMix = tc (0.01, fs);
        targetIn = knobToGain (p.input);
        targetOut = knobToGain (p.output);
        const double fsOs = fs * os.factor();
        aDc = 1.0 - std::exp (-2.0 * M_PI * 8.0 / fsOs);
        aGritLp = 1.0 - std::exp (-2.0 * M_PI * 12000.0 / fsOs);
        aGritLpFuzz = 1.0 - std::exp (-2.0 * M_PI * 8000.0 / fsOs);
        aCrushAtk = tc (0.001, fsOs);
        aCrushRel = tc (0.06, fsOs);
        aGritLpCrush = 1.0 - std::exp (-2.0 * M_PI * 16000.0 / fsOs);
        gritType = std::clamp (p.gritType, 0, 2);
        aSmoothOs = tc (0.02, fsOs);
        targetGrit = std::clamp ((double) p.grit, 0.0, 10.0);
        targetMix = std::clamp ((double) p.mix, 0.0, 100.0) / 100.0;
        for (auto& s : st)
        {
            s.detHp.highPass (100.0, 0.707, fs);
            s.detBand.peak (6800.0, 1.0, 6.0, fs);
            s.audHp.highPass (80.0, 0.707, fs);
        }
    }

    /** Static gain computer: dB of reduction for a detector level in dBFS. */
    double computer (double levelDb) const
    {
        const double over = levelDb - kThresholdDb, s = 1.0 - 1.0 / R;
        double gr;
        if (W > 0.0 && 2.0 * std::abs (over) <= W) gr = s * (over + W / 2) * (over + W / 2) / (2 * W);
        else gr = over > 0 ? s * over : 0.0;
        if (mode == Mode::brit && over > 6.0) gr += (over - 6.0) * 0.3;
        return gr;
    }

    int latency() const { return latencySamples; }

    /** Largest gain reduction (dB) since the last call: for the meter. */
    float takeMeter() { const float g = meterGr; meterGr = 0.0f; return g; }
    float lastGainReduction (int ch) const
    {
        const auto& s = st[(size_t) ch];
        return (float) (mode == Mode::opto ? std::max (s.env, s.slow) : s.env);
    }

    /** In place. numChannels may be 1 or 2. */
    void process (float* const* io, int numChannels, int n)
    {
        numChannels = std::min (numChannels, channels);
        int done = 0;
        while (done < n)
        {
            const int len = std::min (maxBlock, n - done);
            float* chunk[kMaxChannels] {};
            for (int c = 0; c < numChannels; ++c) chunk[c] = io[c] + done;
            processChunk (chunk, numChannels, len);
            done += len;
        }
    }

private:
    struct ChannelState
    {
        Biquad detHp, detBand, audHp;
        double env = 0, slow = 0, dcx = 0, dcy = 0, glp = 0, gdcx = 0, gdcy = 0, ph = 0, held = 0, cenv = 0;
    };

    void processChunk (float* const* io, int nc, int n)
    {
        float grMax = 0.0f;
        double level[kMaxChannels] {};
        // 1. compressor (base rate) into wet[], dry kept for the bypass
        for (int i = 0; i < n; ++i)
        {
            gIn += (targetIn - gIn) * aSmooth;
            for (int c = 0; c < nc; ++c)
            {
                auto& s = st[(size_t) c];
                const double x = (double) io[c][i] * gIn;
                double d = x;
                if (p.detHp) d = s.detHp.process (d);
                if (p.detBand) d = s.detBand.process (d);
                level[c] = 20.0 * std::log10 (std::abs (d) + 1e-9);
                wet[(size_t) c][(size_t) i] = (float) x;
            }
            if (p.link && nc > 1) level[0] = level[1] = std::max (level[0], level[1]);
            for (int c = 0; c < nc; ++c)
            {
                auto& s = st[(size_t) c];
                const double target = computer (level[c]);
                s.env += (target - s.env) * (target > s.env ? aA : aR);
                double gr = s.env;
                if (mode == Mode::opto)
                {
                    const double t = s.env * 0.75;
                    s.slow += (t - s.slow) * (t > s.slow ? aSlowUp : aSlowDn);
                    gr = std::max (s.env, s.slow);
                }
                grMax = std::max (grMax, (float) gr);
                double y = wet[(size_t) c][(size_t) i] * std::pow (10.0, -gr / 20.0);
                if (p.audioHp) y = s.audHp.process (y);
                wet[(size_t) c][(size_t) i] = (float) y;
            }
        }
        // 2. colour stage, 2x oversampled (always run, so the latency never changes)
        const float* in[kMaxChannels] {};
        for (int c = 0; c < nc; ++c) in[c] = wet[(size_t) c].data();
        float* const* up = os.processUp (in, nc, n);
        const int m = n * os.factor();
        const bool brit = mode == Mode::brit;
        if (p.dist != 0 || brit)
        {
            const double g = (p.dist == 3) ? 1.15 : 1.25;
            for (int c = 0; c < nc; ++c)
            {
                auto& s = st[(size_t) c];
                for (int i = 0; i < m; ++i)
                {
                    double y = up[c][i];
                    if (p.dist == 2)
                    {
                        y += 0.14 * std::min (y * y, 2.5);
                        const double hp = y - s.dcx + (1.0 - aDc) * s.dcy; // DC blocker for the even stage
                        s.dcx = y; s.dcy = hp; y = hp;
                    }
                    if (p.dist == 3 || brit) y = std::tanh (g * y) / g;
                    up[c][i] = (float) y;
                }
            }
        }
        // GRIT, in one of three types (see gritShape). Level-matched at the compressor's working level (-14 dBFS),
        // so turning it up adds dirt, not volume. Its added harmonics are low-passed per type (no fizz).
        if (gritSm > 1e-4 || targetGrit > 0.0)
        {
            const int type = gritType;
            const double aLp = type == 1 ? aGritLpFuzz : type == 2 ? aGritLpCrush : aGritLp;
            const double g0 = gritSm, factor = (double) os.factor();
            const auto& makeup = gritMakeup();
            for (int c = 0; c < nc; ++c)
            {
                auto& s = st[(size_t) c];
                double gs = g0;
                for (int i = 0; i < m; ++i)
                {
                    gs += (targetGrit - gs) * aSmoothOs;
                    const double a = gs / 10.0, w = std::min (1.0, gs);
                    const double d = std::pow (10.0, gritDriveDb (gs, type) / 20.0);
                    const double x = up[c][i];
                    double sat = gritShape (d * x, type, gs) * makeup (gs, type);
                    if (type == 2) // CRUSH: bit depth 16 -> 5, sample rate down to 1/8 (6 kHz at 48 kHz), sample and hold
                    {
                        // Hits (above ~-23 dBFS, fully by -14) lose up to 2.5 more bits; the quiet signal between them
                        // keeps exactly the steps it had, so the whisper between hits does not change.
                        const double lvl = std::abs (sat);
                        s.cenv += (lvl - s.cenv) * (lvl > s.cenv ? aCrushAtk : aCrushRel);
                        const double hit = std::clamp ((s.cenv - 0.07) / 0.13, 0.0, 1.0);
                        const double hold = factor * std::pow (8.0, a), q = std::pow (2.0, 15.0 - 11.0 * a - 2.5 * a * a * hit);
                        if ((s.ph += 1.0) >= hold) { s.ph -= hold; s.held = std::round (sat * q) / q; }
                        sat = s.held * (1.0 - 0.14 * a * a * hit); // coarser rounding pushes hits up ~1.3 dB: take it back
                    }
                    s.glp += ((sat - x) - s.glp) * aLp;
                    const double y = x + w * s.glp;
                    const double hp = y - s.gdcx + (1.0 - aDc) * s.gdcy;
                    s.gdcx = y; s.gdcy = hp;
                    up[c][i] = (float) hp;
                }
                if (c == nc - 1) gritSm = gs;
            }
        }
        float* outp[kMaxChannels] {};
        for (int c = 0; c < nc; ++c) outp[c] = wet[(size_t) c].data();
        os.processDown (outp, nc, n);
        // 3. output gain and the IN (bypass) crossfade against the latency-matched dry signal
        const double mixTarget = p.active ? 1.0 : 0.0;
        const int D = (int) dryDelay[0].size();
        for (int i = 0; i < n; ++i)
        {
            gOut += (targetOut - gOut) * aSmooth;
            mix += (mixTarget - mix) * aMix;
            wetMix += (targetMix - wetMix) * aMix;
            const int rd = (delayPos + 1) % D;
            for (int c = 0; c < nc; ++c)
            {
                auto& dl = dryDelay[(size_t) c];
                dl[(size_t) delayPos] = io[c][i];
                const float dry = dl[(size_t) rd];
                const double proc = wet[(size_t) c][(size_t) i] * gOut * wetMix + dry * (1.0 - wetMix);
                io[c][i] = (float) (proc * mix + dry * (1.0 - mix));
            }
            delayPos = rd;
        }
        if (p.active) meterGr = std::max (meterGr, grMax);
    }

    double fs = 48000.0;
    int channels = 2, maxBlock = 512, latencySamples = 0;
    kobdsp::Oversampler<float> os { 1 };
    Params p;
    bool dirty = true;
    double R = 4, W = 14; Mode mode = Mode::normal;
    double aA = 0, aR = 0, aSlowUp = 0, aSlowDn = 0, aSmooth = 0, aMix = 0, aDc = 0, aGritLp = 0, aGritLpFuzz = 0, aGritLpCrush = 0, aSmoothOs = 0, aCrushAtk = 0, aCrushRel = 0;
    int gritType = 0;
    double targetGrit = 0, gritSm = 0, targetMix = 1, wetMix = 1;
    double targetIn = 1, targetOut = 1, gIn = 1, gOut = 1, mix = 1;
    std::array<ChannelState, kMaxChannels> st;
    std::array<std::vector<float>, kMaxChannels> wet, dryDelay;
    int delayPos = 0;
    float meterGr = 0.0f;
};
} // namespace duress
} // namespace kobdsp
