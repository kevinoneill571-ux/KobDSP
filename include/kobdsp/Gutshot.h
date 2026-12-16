// KobDSP: Gutshot.h
// GUTSHOT: an analog saturator with five circuit curves (Tape, Tube, Iron, FET, Diode) and Slam It!
// (FINGERBLAST), run 4x oversampled. Before the curve: a Tone tilt (low and high shelves), the
// circuit's colour EQ and Slam It!'s 1.7 kHz bite. After it: a 20 Hz DC blocker, Low Cut and
// High Cut, and the circuit's top-end roll-off. Thump adds a clean 110 Hz sub from the dry signal,
// Auto Gain levels the drive, Mix blends with the dry signal (latency-matched), then Output.
//
// The GUTSHOT plug-in's signal chain, written without JUCE: its biquads (transposed direct form II,
// coefficients worked out in float the way JUCE does) and its linear smoothing are written out here,
// so it is the same as the plug-in sample for sample.
//
// Built from KobDSP pieces: needs Oversampler.h and CutFilter.h beside it.
#pragma once

#include "CutFilter.h"
#include "Oversampler.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal" // exact compares are the point: they detect knob moves
#endif

namespace kobdsp
{
namespace gutshot
{
enum Style { tape = 0, tube, iron, fet, diode, numStyles };

struct StyleInfo
{
    const char* name;
    const char* desc;
    float eqFreq, eqGainDb, eqQ; // pre-shaper colour EQ
    float postLowpass;           // post-shaper top-end roll-off
};

inline const StyleInfo& styleInfo (int style)
{
    static const StyleInfo styles[numStyles] = {
        { "TAPE",  "Soft glue, rounded top",      100.0f,  2.0f, 0.8f, 11000.0f },
        { "TUBE",  "Even harmonics, warm bloom",  800.0f,  1.5f, 0.7f, 15000.0f },
        { "IRON",  "Transformer weight down low",  70.0f,  5.0f, 0.7f, 13000.0f },
        { "FET",   "Bright bite, fast edge",     3000.0f,  3.0f, 0.9f, 19000.0f },
        { "DIODE", "Gritty hard clip",           1200.0f,  2.0f, 0.8f, 20000.0f },
    };
    return styles[std::clamp (style, 0, numStyles - 1)];
}

/** Every curve has unity slope at zero, so low drive is nearly transparent. */
inline float curve (int style, float x) noexcept
{
    switch (style)
    {
        case tape:  return std::tanh (x);
        case tube:
        {
            static const float t3 = std::tanh (0.3f), s3 = 1.0f - t3 * t3;
            return (std::tanh (x + 0.3f) - t3) / s3; // asymmetric: even harmonics
        }
        case iron:  return x / std::pow (1.0f + std::pow (std::abs (x), 2.5f), 0.4f);
        case fet:   return x >= 0.0f ? 1.0f - std::exp (-x) : -(1.0f - std::exp (1.4f * x)) / 1.4f;
        case diode: return x / std::pow (1.0f + std::pow (std::abs (x), 6.0f), 1.0f / 6.0f);
        default:    return x;
    }
}

/** Slam It! biases the curve for nastier, asymmetric clipping. */
inline float shape (int style, bool slam, float x) noexcept
{
    constexpr float bias = 0.2f;
    const float y = slam ? curve (style, x + bias) - curve (style, bias) : curve (style, x);
    return std::clamp (y, -1.5f, 1.5f);
}

/** Drive 0..10 is 0..30 dB into the curve; Slam It! adds 18 dB on top. */
inline float driveGain (float drive, bool slam) noexcept
{
    const float db = drive * 3.0f + (slam ? 18.0f : 0.0f);
    return std::pow (10.0f, db / 20.0f);
}

inline float autoGainComp (float gain) noexcept { return 1.0f / std::min (gain, 3.2f); }

struct Params
{
    float drive = 3.5f;          // 0..10
    int style = tube;            // Style
    bool slam = false;           // Slam It!
    bool autoGain = true;
    float lowCutHz = 20.0f;      // 20..500, 20 (or below 20.5) = off
    float highCutHz = 20000.0f;  // 1000..20000, from 19900 = off
    float toneDb = 0.0f;         // -6..+6: tilt, darker to brighter
    float thump = 0.0f;          // 0..100 %
    float mix = 100.0f;          // 0..100 %
    float outputDb = 0.0f;       // -24..+12
};

class Engine
{
public:
    static constexpr int kMaxChannels = 2;

    void prepare (double sampleRate, int maxBlockSize, int numChannels)
    {
        sr = sampleRate;
        channels = std::clamp (numChannels, 1, kMaxChannels);
        maxBlock = std::max (1, maxBlockSize);
        os.prepare (kMaxChannels, maxBlock);
        os.reset();
        latencySamples = (int) std::ceil (os.latencyInSamples());
        osPad = std::clamp ((int) std::lround ((latencySamples - os.latencyInSamples()) * os.factor()), 0, 8);
        for (auto& d : dryLine) d.assign ((size_t) latencySamples + 1, 0.0f);
        for (auto& d : dry) d.assign ((size_t) maxBlock, 0.0f);
        lowCut.prepare (sr, kMaxChannels);
        highCut.prepare (sr, kMaxChannels);
        sub.lowPass (sr, 110.0f, 0.707f);
        gainS.reset (sr * 4.0, 0.03);   // at the 4x rate
        for (auto* s : { &mixS, &outS, &compS, &thumpS }) s->reset (sr, 0.03);
        reset();
    }

    void reset()
    {
        os.reset();
        osPadState = {};
        for (auto& d : dryLine) std::fill (d.begin(), d.end(), 0.0f);
        linePos = 0;
        for (auto* f : { &tiltLo, &tiltHi, &styleEq, &bite, &dcBlock, &styleLp, &sub }) f->clear();
        cutsStarted = false;
        keysSet = false;
        snapSmoothers = true;
    }

    void setParams (const Params& p) { params = p; }
    /** Samples the output is behind the input (the oversampling), whole at the base rate. */
    int latency() const noexcept { return latencySamples; }

    /** In place, any block size. */
    void process (float* const* io, int numChannels, int n) noexcept
    {
        const int nc = std::min (numChannels, channels);
        for (int done = 0; done < n; done += maxBlock)
        {
            const int m = std::min (maxBlock, n - done);
            float* chunk[kMaxChannels] = { io[0] + done, io[std::min (1, numChannels - 1)] + done };
            processChunk (chunk, nc, m);
        }
    }

private:
    /** A biquad in transposed direct form II, coefficients normalised by a0. */
    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        std::array<float, kMaxChannels> s1 {}, s2 {};

        void clear() { s1 = {}; s2 = {}; }
        float process (int c, float x) noexcept
        {
            auto& z1 = s1[(size_t) c];
            auto& z2 = s2[(size_t) c];
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void set (float nb0, float nb1, float nb2, float na0, float na1, float na2)
        {
            const float inv = na0 != 0.0f ? 1.0f / na0 : 0.0f;
            b0 = nb0 * inv; b1 = nb1 * inv; b2 = nb2 * inv;
            a1 = na1 * inv; a2 = na2 * inv;
        }
        // The textbook filters, worked out in float in the same order as the plug-in's (JUCE's),
        // so the coefficients round the same way. Gains are factors.
        static constexpr float pi = 3.14159265358979323846f;
        static float shelfA (float gain) { return std::sqrt (std::max (gain, 1.0e-15f)); }
        void lowPass (double fs, float f, float q)
        {
            const float n = 1 / std::tan (pi * f / (float) fs), n2 = n * n, invQ = 1 / q;
            const float c1 = 1 / (1 + invQ * n + n2);
            set (c1, c1 * 2, c1, 1, c1 * 2 * (1 - n2), c1 * (1 - invQ * n + n2));
        }
        void highPass (double fs, float f, float q)
        {
            const float n = std::tan (pi * f / (float) fs), n2 = n * n, invQ = 1 / q;
            const float c1 = 1 / (1 + invQ * n + n2);
            set (c1, c1 * -2, c1, 1, c1 * 2 * (n2 - 1), c1 * (1 - invQ * n + n2));
        }
        void peak (double fs, float f, float q, float gain)
        {
            const float A = shelfA (gain);
            const float omega = (2 * pi * std::max (f, 2.0f)) / (float) fs;
            const float alpha = std::sin (omega) / (q * 2), c2 = -2 * std::cos (omega);
            const float aA = alpha * A, aOverA = alpha / A;
            set (1 + aA, c2, 1 - aA, 1 + aOverA, c2, 1 - aOverA);
        }
        void lowShelf (double fs, float f, float q, float gain)
        {
            const float A = shelfA (gain), am1 = A - 1, ap1 = A + 1;
            const float omega = (2 * pi * std::max (f, 2.0f)) / (float) fs;
            const float coso = std::cos (omega), beta = std::sin (omega) * std::sqrt (A) / q, am1c = am1 * coso;
            set (A * (ap1 - am1c + beta), A * 2 * (am1 - ap1 * coso), A * (ap1 - am1c - beta),
                 ap1 + am1c + beta, -2 * (am1 + ap1 * coso), ap1 + am1c - beta);
        }
        void highShelf (double fs, float f, float q, float gain)
        {
            const float A = shelfA (gain), am1 = A - 1, ap1 = A + 1;
            const float omega = (2 * pi * std::max (f, 2.0f)) / (float) fs;
            const float coso = std::cos (omega), beta = std::sin (omega) * std::sqrt (A) / q, am1c = am1 * coso;
            set (A * (ap1 + am1c + beta), A * -2 * (am1 + ap1 * coso), A * (ap1 + am1c - beta),
                 ap1 - am1c + beta, 2 * (am1 - ap1 * coso), ap1 - am1c - beta);
        }
    };

    /** A linear ramp to each new value over a fixed time. */
    struct Ramp
    {
        float current = 0, target = 0, step = 0;
        int steps = 0, left = 0;
        void reset (double rate, double seconds) { steps = (int) std::floor (seconds * rate); left = 0; current = target; }
        void snap (float v) { current = target = v; left = 0; }
        void to (float v)
        {
            if (v == target) return;
            if (steps <= 0) { snap (v); return; }
            target = v;
            left = steps;
            step = (target - current) / (float) left;
        }
        float next() noexcept
        {
            if (left <= 0) return target;
            --left;
            current = left > 0 ? current + step : target;
            return current;
        }
    };

    static float dbToGain (float db) { return db > -100.0f ? std::pow (10.0f, db * 0.05f) : 0.0f; }

    void updateFilters()
    {
        const auto& p = params;
        const int style = std::clamp (p.style, 0, numStyles - 1);
        const auto& info = styleInfo (style);
        const float slam = p.slam ? 1.0f : 0.0f;
        if (! keysSet || p.toneDb != lastTone)
        {
            tiltLo.lowShelf (sr, 250.0f, 0.707f, dbToGain (-p.toneDb));
            tiltHi.highShelf (sr, 3000.0f, 0.707f, dbToGain (p.toneDb));
            lastTone = p.toneDb;
        }
        if (! keysSet || style != lastStyle)
        {
            styleEq.peak (sr, info.eqFreq, info.eqQ, dbToGain (info.eqGainDb));
            styleLp.lowPass (sr, (float) std::min ((double) info.postLowpass, sr * 0.45), 0.5f);
            lastStyle = style;
        }
        if (! keysSet || slam != lastSlam)
        {
            bite.peak (sr, 1700.0f, 0.9f, dbToGain (slam * 6.0f));
            lastSlam = slam;
        }
        if (! keysSet) dcBlock.highPass (sr, 20.0f, 0.707f);
        keysSet = true;

        lowCutOn = p.lowCutHz > 20.5f;
        highCutOn = p.highCutHz < 19900.0f;
        if (! cutsStarted)   // first block: start the cuts at their settings, without a glide
        {
            lowCut.reset (lowCutOn, p.lowCutHz);
            highCut.reset (highCutOn, p.highCutHz);
            cutsStarted = true;
        }
    }

    void processChunk (float* const* io, int nc, int n) noexcept
    {
        const auto& p = params;
        updateFilters();
        const int style = std::clamp (p.style, 0, numStyles - 1);
        const float g = driveGain (p.drive, p.slam);
        const float comp = p.autoGain ? autoGainComp (g) : 1.0f;
        if (snapSmoothers)
        {
            gainS.snap (g); compS.snap (comp); mixS.snap (p.mix * 0.01f);
            outS.snap (dbToGain (p.outputDb)); thumpS.snap (p.thump * 0.01f);
            snapSmoothers = false;
        }
        gainS.to (g); compS.to (comp); mixS.to (p.mix * 0.01f); outS.to (dbToGain (p.outputDb)); thumpS.to (p.thump * 0.01f);

        // dry, delayed to line up with the oversampled wet path
        const int len = latencySamples + 1;
        for (int c = 0; c < nc; ++c)
        {
            auto& line = dryLine[(size_t) c];
            int pos = linePos;
            for (int i = 0; i < n; ++i)
            {
                line[(size_t) pos] = io[c][i];
                int read = pos - latencySamples;
                if (read < 0) read += len;
                dry[(size_t) c][(size_t) i] = line[(size_t) read];
                if (++pos == len) pos = 0;
            }
            if (c == nc - 1) linePos = pos;
        }

        // before the curve: tilt, circuit colour, Slam It!'s bite
        for (int c = 0; c < nc; ++c)
            for (int i = 0; i < n; ++i)
            {
                float s = tiltLo.process (c, io[c][i]);
                s = tiltHi.process (c, s);
                s = styleEq.process (c, s);
                io[c][i] = bite.process (c, s);
            }

        // the curve, at 4x
        float* const* up = os.processUp (io, nc, n);
        const int upN = n * os.factor();
        for (int i = 0; i < upN; ++i)
        {
            const float gg = gainS.next();
            for (int c = 0; c < nc; ++c) up[c][i] = shape (style, p.slam, up[c][i] * gg);
        }
        if (osPad > 0)   // the latency rounded up to a whole base-rate sample
            for (int c = 0; c < nc; ++c)
            {
                auto& z = osPadState[(size_t) c];
                for (int i = 0; i < upN; ++i)
                {
                    const float v = up[c][i];
                    up[c][i] = z[0];
                    for (int k = 0; k < osPad - 1; ++k) z[(size_t) k] = z[(size_t) k + 1];
                    z[(size_t) osPad - 1] = v;
                }
            }
        os.processDown (io, nc, n);

        // after it: DC blocker, cuts, roll-off; then Thump, Auto Gain, Mix and Output
        for (int i = 0; i < n; ++i)
        {
            const float mix = mixS.next(), cg = compS.next(), outG = outS.next(), th = thumpS.next();
            lowCut.tick (lowCutOn, p.lowCutHz);
            highCut.tick (highCutOn, p.highCutHz);
            for (int c = 0; c < nc; ++c)
            {
                float w = dcBlock.process (c, io[c][i]);
                w = (float) highCut.process (c, lowCut.process (c, w));
                w = styleLp.process (c, w);
                const float d = dry[(size_t) c][(size_t) i];
                const float cleanSub = sub.process (c, d);
                io[c][i] = (d * (1.0f - mix) + w * mix * cg + cleanSub * th * mix) * outG;
            }
        }
    }

    double sr = 48000.0;
    int channels = 2, maxBlock = 512, latencySamples = 0, osPad = 0, linePos = 0;
    Params params;
    Oversampler<float> os { 2 };
    std::array<std::array<float, 8>, kMaxChannels> osPadState {};
    std::array<std::vector<float>, kMaxChannels> dryLine, dry;
    Biquad tiltLo, tiltHi, styleEq, bite, dcBlock, styleLp, sub;
    CutFilter lowCut { CutFilter::Type::lowCut, 2 }, highCut { CutFilter::Type::highCut, 2 };
    bool lowCutOn = false, highCutOn = false, cutsStarted = false, keysSet = false, snapSmoothers = true;
    float lastTone = 0.0f, lastSlam = 0.0f;
    int lastStyle = -1;
    Ramp gainS, mixS, outS, compS, thumpS;
};
} // namespace gutshot
} // namespace kobdsp

#if defined(__clang__)
#pragma clang diagnostic pop
#endif
