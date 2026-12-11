// KobDSP: FetCompressor.h
// 1176-style FET compressor/limiter, stereo-linked across any number of channels.
//
// - Fixed threshold: drive it with Input, make up with Output.
// - Attack 800 us .. 20 us and release 1.1 s .. 50 ms, on knobs 1..7 with 7 the fastest,
//   like the hardware.
// - Ratios 4 / 8 / 12 / 20 and "all buttons" (over-compression dip, slower attack, more grit).
// - Program-dependent release: deeper gain reduction recovers more slowly.
// - FET even-order asymmetry and a soft output stage that grow with gain reduction,
//   followed by a DC blocker.
// - Mix blends with the dry input (no latency, so no alignment needed).
//
// Sample-for-sample the same as SubForge's FetCompressor for one or two channels.
//
// Standalone: only the C++ standard library, no other KobDSP header.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace kobdsp
{
struct FetParams
{
    float inputDb = 0.0f, outputDb = 0.0f;
    float attackKnob = 3.0f, releaseKnob = 5.0f; // 1..7, 7 = fastest
    enum Ratio { ratio4, ratio8, ratio12, ratio20, allButtons };
    int ratioMode = ratio4;
    float mix = 1.0f;                            // 0 = dry, 1 = fully compressed
};

class FetCompressor
{
public:
    void prepare (double sampleRate, int numChannels = 2)
    {
        sr = sampleRate;
        dcCoef = 1.0f - (float) (6.283185307179586 * 8.0 / sr);
        dcX.assign ((size_t) std::max (1, numChannels), 0.0f);
        dcY.assign ((size_t) std::max (1, numChannels), 0.0f);
        reset();
    }

    void reset()
    {
        gDb = 0.0f;
        std::fill (dcX.begin(), dcX.end(), 0.0f);
        std::fill (dcY.begin(), dcY.end(), 0.0f);
        meterDb.store (0.0f);
    }

    /** In place. Every channel gets the same gain (linked on the loudest). */
    void process (float* const* channels, int numChannels, int n, const FetParams& p) noexcept
    {
        static constexpr float thr[]   = { -20.0f, -17.0f, -15.0f, -13.0f, -17.0f };
        static constexpr float ratio[] = {   4.0f,   8.0f,  12.0f,  20.0f,  20.0f };
        static constexpr float knee[]  = {  10.0f,   8.0f,   6.0f,   4.0f,   6.0f };

        const int nc = std::min (numChannels, (int) dcX.size());
        const int m = std::clamp (p.ratioMode, 0, 4);
        const bool allButtons = (m == 4);
        const float T = thr[m], R = ratio[m], W = knee[m];
        const float slope = 1.0f / R - 1.0f;

        const float attackSec  = 800.0e-6f * std::pow (20.0f / 800.0f, (std::clamp (p.attackKnob, 1.0f, 7.0f) - 1.0f) / 6.0f);
        const float releaseSec = 1.1f * std::pow (0.05f / 1.1f, (std::clamp (p.releaseKnob, 1.0f, 7.0f) - 1.0f) / 6.0f);
        const float aA = timeCoef (attackSec * 1000.0f * (allButtons ? 1.4f : 1.0f), sr);

        const float inG = dbToGain (p.inputDb);
        const float outG = dbToGain (p.outputDb);
        const float mix = std::clamp (p.mix, 0.0f, 1.0f);

        float meter = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            float det = 0.0f;
            for (int c = 0; c < nc; ++c) det = std::max (det, std::abs (channels[c][i] * inG));
            const float x = gainToDb (det);

            // Static curve
            const float d = x - T;
            float target = 0.0f;
            if (2.0f * d > W)        target = slope * d;
            else if (2.0f * d > -W)  { const float k = d + W * 0.5f; target = slope * k * k / (2.0f * W); }
            if (allButtons && d > 0.0f) target -= 0.15f * d;           // over-compression dip
            target = std::max (target, -40.0f);

            // Ballistics with program-dependent release
            if (target < gDb)
                gDb = target + aA * (gDb - target);
            else
            {
                const float relMs = releaseSec * 1000.0f * (1.0f + std::min (1.0f, -gDb / 15.0f) * 1.5f);
                gDb = target + timeCoef (relMs, sr) * (gDb - target);
            }
            meter = std::min (meter, gDb);

            const float g = dbToGain (gDb);
            const float grAmt = std::clamp (-gDb / 20.0f, 0.0f, 1.0f);
            const float even = 0.03f + 0.22f * grAmt + (allButtons ? 0.25f : 0.0f);
            const float drive = 1.0f + 0.3f * grAmt + (allButtons ? 0.4f : 0.0f);

            for (int c = 0; c < nc; ++c)
            {
                const float dry = channels[c][i];
                float s = dry * inG * g;
                s = s + even * s * s;                                    // FET even-order asymmetry
                s = 1.4f * std::tanh (s * drive / 1.4f) / drive * (1.0f + 0.15f * grAmt); // output stage
                const float o = s - dcX[(size_t) c] + dcCoef * dcY[(size_t) c];   // DC blocker
                dcX[(size_t) c] = s; dcY[(size_t) c] = o;
                channels[c][i] = dry + mix * (o * outG - dry);
            }
        }
        meterDb.store (meter);
    }

    /** SubForge's signature: right may be null for mono. */
    void process (float* left, float* right, int n, const FetParams& p) noexcept
    {
        float* ch[2] = { left, right };
        process (ch, right != nullptr ? 2 : 1, n, p);
    }

    /** Deepest gain reduction in the last block, in dB (0 or negative). Safe to read from the UI. */
    std::atomic<float> meterDb { 0.0f };

    static float dbToGain (float db) noexcept { return std::exp (db * 0.115129254649702f); }
    static float gainToDb (float g) noexcept  { return 20.0f * std::log10 (std::max (g, 1.0e-9f)); }
    static float timeCoef (float ms, double sampleRate) noexcept
    {
        return ms <= 0.0f ? 0.0f : (float) std::exp (-1.0 / ((double) ms * 0.001 * sampleRate));
    }

private:
    double sr = 44100.0;
    float gDb = 0.0f;
    float dcCoef = 0.999f;
    std::vector<float> dcX = std::vector<float> (2, 0.0f), dcY = std::vector<float> (2, 0.0f);
};
} // namespace kobdsp
