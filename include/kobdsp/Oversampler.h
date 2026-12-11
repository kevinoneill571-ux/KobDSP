// KobDSP: Oversampler.h
// 2x / 4x / 8x oversampling for saturators, clippers and other non-linear stages.
//
// - Each 2x stage is a linear-phase half-band FIR (Kaiser-windowed sinc, about 100 dB
//   of image and alias rejection), run polyphase so only the non-zero taps are computed.
// - Stage 1 is long (127 taps: within 0.001 dB to 20 kHz at 48 kHz); later stages only have
//   to clear images far above the audio band, so they are short (35 and 19 taps).
// - Linear phase, so the latency is exact: latencyInSamples() at the base rate. Report it
//   to the host and delay any dry path by it.
//
//   Oversampler<float> os (2);                 // 2 stages = 4x
//   os.prepare (numChannels, maxBlockSize);
//   float* const* up = os.processUp (in, numChannels, n);   // n * 4 samples per channel
//   ... process up[c][0 .. n*4) ...
//   os.processDown (out, numChannels, n);                  // n samples per channel
//
// Standalone: only the C++ standard library, no other KobDSP header.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace kobdsp
{
template <typename T>
class Oversampler
{
public:
    /** stages: 1 = 2x, 2 = 4x, 3 = 8x. */
    explicit Oversampler (int stages = 1) : numStages (std::clamp (stages, 1, 3))
    {
        static constexpr int taps[] = { 127, 35, 19 };
        static constexpr double beta[] = { 10.0, 10.0, 10.0 };
        for (int s = 0; s < numStages; ++s) designs.push_back (Design (taps[s], beta[s]));
    }

    int factor() const noexcept { return 1 << numStages; }

    /** Latency at the base rate, in samples (may be fractional with 2 or 3 stages). */
    double latencyInSamples() const noexcept
    {
        double l = 0.0;
        for (int s = 0; s < numStages; ++s) l += (double) (designs[(size_t) s].taps - 1) / (double) (1 << (s + 1));
        return l;
    }

    void prepare (int numChannels, int maxBlockSize)
    {
        channels = std::max (1, numChannels);
        maxBlock = std::max (1, maxBlockSize);
        bufs.assign ((size_t) numStages, {});
        for (int s = 0; s < numStages; ++s)
        {
            bufs[(size_t) s].assign ((size_t) channels, std::vector<T> ((size_t) (maxBlock << (s + 1)), T (0)));
        }
        upHist.assign ((size_t) numStages, std::vector<std::vector<T>> ((size_t) channels));
        downHist.assign ((size_t) numStages, std::vector<std::vector<T>> ((size_t) channels));
        for (int s = 0; s < numStages; ++s)
            for (int c = 0; c < channels; ++c)
            {
                upHist[(size_t) s][(size_t) c].assign ((size_t) designs[(size_t) s].upLen * 2, T (0));
                downHist[(size_t) s][(size_t) c].assign ((size_t) designs[(size_t) s].taps * 2, T (0));
            }
        upPos.assign ((size_t) numStages, std::vector<int> ((size_t) channels, 0));
        downPos.assign ((size_t) numStages, std::vector<int> ((size_t) channels, 0));
        outPtrs.assign ((size_t) channels, nullptr);
    }

    void reset()
    {
        for (auto& st : upHist) for (auto& h : st) std::fill (h.begin(), h.end(), T (0));
        for (auto& st : downHist) for (auto& h : st) std::fill (h.begin(), h.end(), T (0));
        for (auto& v : upPos) std::fill (v.begin(), v.end(), 0);
        for (auto& v : downPos) std::fill (v.begin(), v.end(), 0);
    }

    /** Upsamples n (<= maxBlockSize) base-rate samples. The result holds n * factor() samples
        per channel and stays valid until the next processUp(). */
    T* const* processUp (const T* const* in, int numChannels, int n)
    {
        const int nc = std::min (numChannels, channels);
        for (int c = 0; c < nc; ++c)
        {
            const T* src = in[c];
            int len = n;
            for (int s = 0; s < numStages; ++s)
            {
                T* dst = bufs[(size_t) s][(size_t) c].data();
                up (s, c, src, dst, len);
                src = dst;
                len *= 2;
            }
            outPtrs[(size_t) c] = bufs[(size_t) numStages - 1][(size_t) c].data();
        }
        return outPtrs.data();
    }

    /** Downsamples what processUp() returned (after you processed it in place) into out. */
    void processDown (T* const* out, int numChannels, int n)
    {
        const int nc = std::min (numChannels, channels);
        for (int c = 0; c < nc; ++c)
            for (int s = numStages - 1; s >= 0; --s)
            {
                const int outLen = n << s;
                T* src = bufs[(size_t) s][(size_t) c].data();
                T* dst = s == 0 ? out[c] : bufs[(size_t) s - 1][(size_t) c].data();
                down (s, c, src, dst, outLen);
            }
    }

    /** The half-band filter taps of a stage (for tests and plots). */
    const std::vector<double>& tapsOf (int stage) const { return designs[(size_t) stage].h; }

private:
    struct Design
    {
        int taps = 0, centre = 0, upLen = 0;
        std::vector<double> h;
        std::vector<T> even, odd;   // polyphase branches for upsampling, gain 2 folded in

        Design (int numTaps, double kaiserBeta) : taps (numTaps), centre ((numTaps - 1) / 2)
        {
            h.assign ((size_t) taps, 0.0);
            double sum = 0.0;
            for (int k = 0; k < taps; ++k)
            {
                const int m = k - centre;
                double v;
                if (m == 0) v = 0.5;
                else if (m % 2 == 0) v = 0.0;   // half-band: every other tap is exactly zero
                else v = std::sin (1.5707963267948966 * m) / (3.141592653589793 * m);
                const double r = 2.0 * k / (taps - 1) - 1.0;
                v *= bessel0 (kaiserBeta * std::sqrt (std::max (0.0, 1.0 - r * r))) / bessel0 (kaiserBeta);
                h[(size_t) k] = v;
                sum += v;
            }
            for (auto& v : h) v /= sum;   // unity gain at DC
            for (int k = 0; k < taps; k += 2) even.push_back ((T) (2.0 * h[(size_t) k]));
            for (int k = 1; k < taps; k += 2) odd.push_back ((T) (2.0 * h[(size_t) k]));
            upLen = (int) even.size();
        }

        static double bessel0 (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 50; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
                if (term < 1e-17 * sum) break;
            }
            return sum;
        }
    };

    // Polyphase upsampling: each input sample makes two outputs. History is a doubled
    // ring buffer so the newest upLen samples are always contiguous.
    void up (int s, int c, const T* in, T* out, int n)
    {
        const Design& d = designs[(size_t) s];
        auto& hist = upHist[(size_t) s][(size_t) c];
        int& pos = upPos[(size_t) s][(size_t) c];
        const int L = d.upLen;
        const int jc = (d.centre - 1) / 2;          // the odd branch has one non-zero tap (the centre)
        for (int i = 0; i < n; ++i)
        {
            pos = pos == 0 ? L - 1 : pos - 1;
            hist[(size_t) pos] = hist[(size_t) (pos + L)] = in[i];
            const T* x = hist.data() + pos;          // x[j] = input j samples ago
            T a = 0, b;
            for (int j = 0; j < L; ++j) a += d.even[(size_t) j] * x[j];
            b = d.odd[(size_t) jc] * x[jc];
            out[2 * i] = a;
            out[2 * i + 1] = b;
        }
    }

    // Decimation: filter at the high rate, keep every second output.
    void down (int s, int c, const T* in, T* out, int n)
    {
        const Design& d = designs[(size_t) s];
        auto& hist = downHist[(size_t) s][(size_t) c];
        int& pos = downPos[(size_t) s][(size_t) c];
        const int N = d.taps;
        auto push = [&] (T v)
        {
            pos = pos == 0 ? N - 1 : pos - 1;
            hist[(size_t) pos] = hist[(size_t) (pos + N)] = v;
        };
        for (int i = 0; i < n; ++i)
        {
            // Keep the even high-rate sample (the one lined up with the base-rate input), so
            // the delay is exactly (taps - 1) / 2 at this stage's rate in each direction.
            push (in[2 * i]);
            const T* x = hist.data() + pos;          // x[j] = high-rate input j samples ago
            T acc = (T) d.h[(size_t) d.centre] * x[d.centre];
            for (int j = d.centre & 1 ? 0 : 1; j < N; j += 2) acc += (T) d.h[(size_t) j] * x[j];
            out[i] = acc;
            push (in[2 * i + 1]);
        }
    }

    int numStages, channels = 1, maxBlock = 1;
    std::vector<Design> designs;
    std::vector<std::vector<std::vector<T>>> bufs, upHist, downHist;
    std::vector<std::vector<int>> upPos, downPos;
    std::vector<T*> outPtrs;
};
} // namespace kobdsp
