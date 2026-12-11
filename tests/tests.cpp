// KobDSP tests: behaviour of each piece on its own. See reference_tests.cpp for the
// sample-for-sample comparisons with the plug-ins the pieces came from.
#include "kobdsp/kobdsp.h"
#include "test_util.h"

#include <algorithm>

using namespace kobdsp;
using kt::check;
using kt::fmt;

static constexpr double fs = 48000.0;

//==============================================================================
static double cutGain (CutFilter::Type type, int order, double fc, double f, bool antiCramp = false)
{
    CutFilter cf (type, order);
    cf.setHighCutTop (1.0e12);   // measure the filter itself, without the edge fade
    cf.setAntiCramp (antiCramp);
    cf.prepare (fs, 1);
    cf.reset (true, fc);
    std::vector<double> y (96000);
    for (size_t i = 0; i < y.size(); ++i)
    {
        cf.tick (true, fc);
        y[i] = cf.process (0, std::sin (2.0 * kt::pi * f * (double) i / fs));
    }
    return kt::amplitudeAt (y, 48000, 48000, f, fs);
}

static void testCutFilter()
{
    std::printf ("CutFilter\n");
    double worst = 0;
    for (auto type : { CutFilter::Type::lowCut, CutFilter::Type::highCut })
        for (int order = 1; order <= 8; ++order)
            for (double f : { 125.0, 500.0, 1000.0, 2000.0, 8000.0 })
            {
                const double want = CutFilter::magnitude (type, order, f, 1000.0, fs);
                if (kt::db (want) < -100) continue;
                worst = std::max (worst, std::abs (kt::db (cutGain (type, order, 1000.0, f)) - kt::db (want)));
            }
    check (worst < 0.01, fmt ("orders 1-8, both types: response matches Butterworth within %.4f dB", worst));

    const double atCut = kt::db (cutGain (CutFilter::Type::lowCut, 4, 1000.0, 1000.0));
    check (std::abs (atCut + 3.0103) < 0.01, fmt ("-3 dB at the cutoff (%.3f dB)", atCut));
    const double slope = kt::db (cutGain (CutFilter::Type::lowCut, 3, 1000.0, 125.0)) - kt::db (cutGain (CutFilter::Type::lowCut, 3, 1000.0, 250.0));
    check (std::abs (slope + 18.0) < 0.3, fmt ("order 3 falls 18 dB per octave well below the cutoff (%.2f)", slope));

    // Off, and at the transparent edge, the output is the input bit for bit.
    kt::Noise noise;
    bool exactOff = true, exactLowEdge = true, exactHighEdge = true;
    CutFilter off (CutFilter::Type::lowCut, 4), lowEdge (CutFilter::Type::lowCut, 4), highEdge (CutFilter::Type::highCut, 4);
    for (auto* f : { &off, &lowEdge, &highEdge }) f->prepare (fs, 1);
    off.reset (false, 500.0); lowEdge.reset (true, 0.0); highEdge.reset (true, 20000.0);
    for (int i = 0; i < 20000; ++i)
    {
        const double x = noise.next();
        off.tick (false, 500.0); lowEdge.tick (true, 0.0); highEdge.tick (true, 20000.0);
        exactOff = exactOff && off.process (0, x) == x;
        exactLowEdge = exactLowEdge && lowEdge.process (0, x) == x;
        exactHighEdge = exactHighEdge && highEdge.process (0, x) == x;
    }
    check (exactOff, "off: output is the input, bit for bit");
    check (exactLowEdge, "low cut at 0 Hz: output is the input, bit for bit");
    check (exactHighEdge, "high cut at its top (20 kHz): output is the input, bit for bit");

    // Switching on and jumping the cutoff never clicks.
    {
        CutFilter cf (CutFilter::Type::lowCut, 4);
        cf.prepare (fs, 1);
        cf.reset (false, 1000.0);
        double maxIn = 0, maxOut = 0, px = 0, py = 0;
        for (int i = 0; i < 48000; ++i)
        {
            const double x = 0.8 * std::sin (2.0 * kt::pi * 200.0 * i / fs);
            const bool on = i >= 5000;
            const double hz = i < 20000 ? 1000.0 : 60.0;
            cf.tick (on, hz);
            const double y = cf.process (0, x);
            if (i > 0) { maxIn = std::max (maxIn, std::abs (x - px)); maxOut = std::max (maxOut, std::abs (y - py)); }
            px = x; py = y;
        }
        check (maxOut <= maxIn * 1.05, fmt ("switching on and jumping 1 kHz -> 60 Hz: biggest step %.4f vs input's %.4f", maxOut, maxIn));
    }

    // Wild automation stays stable.
    {
        CutFilter cf (CutFilter::Type::highCut, 8);
        cf.prepare (44100.0, 2);
        cf.reset (true, 20.0);
        bool finite = true;
        double peak = 0;
        std::vector<float> l (512), r (512);
        float* ch[2] = { l.data(), r.data() };
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < 512; ++i) { l[(size_t) i] = (float) noise.next(); r[(size_t) i] = (float) noise.next(); }
            cf.process (ch, 2, 512, (b % 7) != 0, (b & 1) ? 20.0 : 30000.0);
            for (float v : l) { finite = finite && std::isfinite (v); peak = std::max (peak, (double) std::abs (v)); }
        }
        check (finite && peak < 4.0, fmt ("order 8 swept 20 Hz <-> 30 kHz every block at 44.1 kHz stays stable (peak %.2f)", peak));
    }
}

//==============================================================================
template <typename X>
static void splitResponse (double fc, double f, double& low, double& high, double& sum)
{
    X x;
    x.prepare (fs, 1);
    x.setCutoff (fc);
    std::vector<double> l (96000), h (96000), s (96000);
    for (size_t i = 0; i < l.size(); ++i)
    {
        x.split (0, std::sin (2.0 * kt::pi * f * (double) i / fs), l[i], h[i]);
        s[i] = l[i] + h[i];
    }
    low = kt::amplitudeAt (l, 48000, 48000, f, fs);
    high = kt::amplitudeAt (h, 48000, 48000, f, fs);
    sum = kt::amplitudeAt (s, 48000, 48000, f, fs);
}

template <typename X>
static void testCrossover (const char* name)
{
    std::printf ("%s\n", name);
    double l, h, s;
    splitResponse<X> (1000.0, 1000.0, l, h, s);
    check (std::abs (kt::db (l) + 6.0206) < 0.02 && std::abs (kt::db (h) + 6.0206) < 0.02,
           fmt ("both bands -6 dB at the cutoff (%.3f, %.3f dB)", kt::db (l), kt::db (h)));

    double worst = 0;
    for (double f : { 30.0, 200.0, 700.0, 1000.0, 1400.0, 5000.0, 16000.0 })
    {
        splitResponse<X> (1000.0, f, l, h, s);
        worst = std::max (worst, std::abs (kt::db (s)));
    }
    check (worst < 0.001, fmt ("low + high sums flat, 30 Hz - 16 kHz (worst %.5f dB)", worst));

    // low + high is exactly the crossover's all-pass.
    X splitter, ap;
    splitter.prepare (fs, 1); ap.prepare (fs, 1);
    splitter.setCutoff (300.0); ap.setCutoff (300.0);
    kt::Noise noise;
    double err = 0;
    for (int i = 0; i < 20000; ++i)
    {
        const double x = noise.next();
        double lo, hi;
        splitter.split (0, x, lo, hi);
        err = std::max (err, std::abs (lo + hi - ap.allpass (0, x)));
    }
    check (err < 1e-12, fmt ("low + high equals allpass() sample for sample (max error %.1e)", err));

    // Three bands, including touching cutoffs.
    for (auto cuts : { std::pair<double, double> { 100.0, 5000.0 }, { 500.0, 500.0 }, { 60.0, 61.0 } })
    {
        double w = 0;
        for (double f : { 40.0, 100.0, 500.0, 2000.0, 5000.0, 12000.0 })
        {
            ThreeBandSplit<X> tb;
            tb.prepare (fs, 1);
            tb.setCutoffs (cuts.first, cuts.second);
            std::vector<double> sum (96000);
            for (size_t i = 0; i < sum.size(); ++i)
            {
                double a, b, c;
                tb.split (0, std::sin (2.0 * kt::pi * f * (double) i / fs), a, b, c);
                sum[i] = a + b + c;
            }
            w = std::max (w, std::abs (kt::db (kt::amplitudeAt (sum, 48000, 48000, f, fs))));
        }
        check (w < 0.001, fmt ("three bands at %.0f / %.0f Hz sum flat (worst %.5f dB)", cuts.first, cuts.second, w));
    }
}

//==============================================================================
static double fetRun (FetParams p, double level, float* meter = nullptr, double* outLevel = nullptr)
{
    FetCompressor fet;
    fet.prepare (fs, 2);
    std::vector<float> l (48000), r (48000);
    for (size_t i = 0; i < l.size(); ++i) l[i] = r[i] = (float) (level * std::sin (2.0 * kt::pi * 1000.0 * (double) i / fs));
    float* ch[2] = { l.data(), r.data() };
    float deepest = 0;
    for (int b = 0; b < 48000 / 480; ++b)
    {
        float* blk[2] = { ch[0] + b * 480, ch[1] + b * 480 };
        fet.process (blk, 2, 480, p);
        if (b > 50) deepest = std::min (deepest, fet.meterDb.load());
    }
    if (meter) *meter = deepest;
    std::vector<double> d (l.begin(), l.end());
    const double out = kt::amplitudeAt (d, 24000, 24000, 1000.0, fs);
    if (outLevel) *outLevel = out;
    return out;
}

static void testFet()
{
    std::printf ("FetCompressor\n");
    FetParams p;
    float quiet;
    fetRun (p, 0.01, &quiet);
    check (quiet > -0.1f, fmt ("-40 dBFS input: no gain reduction (%.3f dB)", quiet));

    float m0, m10, m20, m30;
    p.inputDb = 0;  fetRun (p, 0.5, &m0);
    p.inputDb = 10; fetRun (p, 0.5, &m10);
    p.inputDb = 20; fetRun (p, 0.5, &m20);
    p.inputDb = 30; fetRun (p, 0.5, &m30);
    check (m0 > m10 && m10 > m20 && m20 > m30, fmt ("more Input, more gain reduction (%.1f > %.1f > %.1f dB ...)", m0, m10, m20));

    float r4, r20;
    p.inputDb = 20; p.ratioMode = FetParams::ratio4; fetRun (p, 0.5, &r4);
    p.ratioMode = FetParams::ratio20; fetRun (p, 0.5, &r20);
    check (r20 < r4, fmt ("20:1 reduces more than 4:1 at the same drive (%.1f vs %.1f dB)", r20, r4));

    double a20, a30;
    p.ratioMode = FetParams::allButtons;
    p.inputDb = 10; fetRun (p, 0.5, nullptr, &a20);
    p.inputDb = 20; fetRun (p, 0.5, nullptr, &a30);
    check (a30 < a20, fmt ("all buttons over-compresses: Input 10 -> 20 dB gives less output (%.3f -> %.3f)", a20, a30));

    // Mix 0 is the dry signal, bit for bit; silence on one side stays silent (linked gain, no leakage).
    {
        FetCompressor fet;
        fet.prepare (fs, 2);
        FetParams dry; dry.inputDb = 25; dry.mix = 0;
        kt::Noise noise;
        std::vector<float> l (4096), r (4096, 0.0f), orig (4096);
        for (size_t i = 0; i < l.size(); ++i) orig[i] = l[i] = (float) noise.next();
        float* ch[2] = { l.data(), r.data() };
        fet.process (ch, 2, 4096, dry);
        check (l == orig, "Mix 0: output is the input, bit for bit");
        FetParams wet; wet.inputDb = 25;
        fet.process (ch, 2, 4096, wet);
        check (std::all_of (r.begin(), r.end(), [] (float v) { return v == 0.0f; }), "a silent channel stays silent while the other is compressed");
    }
    {
        FetCompressor a, b;
        a.prepare (fs, 2); b.prepare (fs, 1);
        FetParams q; q.inputDb = 15;
        kt::Noise noise;
        std::vector<float> l (4096), r (4096), m (4096);
        for (size_t i = 0; i < l.size(); ++i) m[i] = l[i] = (float) noise.next();
        std::fill (r.begin(), r.end(), 0.0f);
        a.process (l.data(), nullptr, 4096, q);
        float* mono[1] = { m.data() };
        b.process (mono, 1, 4096, q);
        check (l == m, "the (left, right) overload with right = nullptr matches mono processing");
    }
}

//==============================================================================
template <int Stages>
static void testOversampler()
{
    Oversampler<double> os (Stages);
    std::printf ("Oversampler %dx\n", os.factor());
    const int n = 48000, block = 256;
    os.prepare (1, block);
    const double L = os.latencyInSamples();

    // Round trip: a 1 kHz sine comes back delayed by exactly latencyInSamples().
    std::vector<double> x (n), y (n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = 0.5 * std::sin (2.0 * kt::pi * 1000.0 * i / fs);
    for (int b = 0; b < n; b += block)
    {
        const double* in[1] = { x.data() + b };
        os.processUp (in, 1, block);
        double* out[1] = { y.data() + b };
        os.processDown (out, 1, block);
    }
    double err = 0;
    for (int i = 2000; i < n; ++i)
        err = std::max (err, std::abs (y[(size_t) i] - 0.5 * std::sin (2.0 * kt::pi * 1000.0 * (i - L) / fs)));
    check (kt::db (err / 0.5) < -90, fmt ("1 kHz round trip, delayed by the reported %.2f samples (error %.1f dB)", L, kt::db (err / 0.5)));

    // Passband: flat to 20 kHz at 48 kHz.
    double worst = 0;
    for (double f : { 100.0, 5000.0, 15000.0, 20000.0 })
    {
        Oversampler<double> o (Stages);
        o.prepare (1, block);
        for (int i = 0; i < n; ++i) x[(size_t) i] = std::sin (2.0 * kt::pi * f * i / fs);
        for (int b = 0; b < n; b += block)
        {
            const double* in[1] = { x.data() + b };
            o.processUp (in, 1, block);
            double* out[1] = { y.data() + b };
            o.processDown (out, 1, block);
        }
        worst = std::max (worst, std::abs (kt::db (kt::amplitudeAt (y, 24000, 24000, f, fs))));
    }
    check (worst < 0.01, fmt ("round trip flat to 20 kHz (worst %.4f dB)", worst));

    // Images: a 20 kHz tone upsampled leaves almost nothing at its mirror (28 kHz).
    {
        Oversampler<double> o (Stages);
        o.prepare (1, block);
        const int hi = n * os.factor();
        std::vector<double> u ((size_t) hi);
        for (int i = 0; i < n; ++i) x[(size_t) i] = std::sin (2.0 * kt::pi * 20000.0 * i / fs);
        for (int b = 0; b < n; b += block)
        {
            const double* in[1] = { x.data() + b };
            double* const* up = o.processUp (in, 1, block);
            std::copy (up[0], up[0] + block * os.factor(), u.begin() + (long) b * os.factor());
        }
        const double rate = fs * os.factor();
        const double image = kt::amplitudeAt (u, (size_t) hi / 2, (size_t) hi / 2, 28000.0, rate);
        check (kt::db (image) < -90, fmt ("image of 20 kHz at 28 kHz: %.1f dB", kt::db (image)));
    }

    // Saturation aliasing: tanh on a 7 kHz tone, alias at 1 kHz (from the 7th harmonic, 49 kHz).
    {
        auto alias = [&] (bool oversample)
        {
            Oversampler<double> o (Stages);
            o.prepare (1, block);
            for (int i = 0; i < n; ++i) x[(size_t) i] = 0.9 * std::sin (2.0 * kt::pi * 7000.0 * i / fs);
            for (int b = 0; b < n; b += block)
            {
                if (! oversample)
                {
                    for (int i = 0; i < block; ++i) y[(size_t) (b + i)] = std::tanh (4.0 * x[(size_t) (b + i)]);
                    continue;
                }
                const double* in[1] = { x.data() + b };
                double* const* up = o.processUp (in, 1, block);
                for (int i = 0; i < block * o.factor(); ++i) up[0][i] = std::tanh (4.0 * up[0][i]);
                double* out[1] = { y.data() + b };
                o.processDown (out, 1, block);
            }
            return kt::amplitudeAt (y, 24000, 24000, 1000.0, fs);
        };
        const double plain = kt::db (alias (false)), over = kt::db (alias (true));
        const double need = Stages == 1 ? 15.0 : 40.0;
        check (plain - over > need, fmt ("tanh drive: 1 kHz alias %.1f dB without, %.1f dB with oversampling", plain, over));
    }
}

//==============================================================================
static double analogDb (int order, double fc, double f) { return -10.0 * std::log10 (1.0 + std::pow (f / fc, 2.0 * order)); }

static void testAntiCramp()
{
    std::printf ("\nCutFilter anti-cramp (high cut)\n");
    // Near Nyquist the bilinear design falls away from the analog curve; matched sections don't.
    const double bil = kt::db (cutGain (CutFilter::Type::highCut, 2, 15000, 18000)) - analogDb (2, 15000, 18000);
    const double mat = kt::db (cutGain (CutFilter::Type::highCut, 2, 15000, 18000, true)) - analogDb (2, 15000, 18000);
    check (bil < -1.0, fmt ("bilinear 15 kHz cut is cramped at 18 kHz (%.2f dB off analog)", bil));
    check (std::abs (mat) < 0.5, fmt ("anti-cramped 15 kHz cut stays near the analog curve at 18 kHz (%.2f dB off)", mat));

    // What it draws is what it does.
    double worstDraw = 0;
    for (int order : { 1, 2, 3, 8 })
        for (double fc : { 1000.0, 16000.0, 20000.0 })
            for (double f : { 500.0, 12000.0, 19000.0, 21000.0 })
                worstDraw = std::max (worstDraw, std::abs (kt::db (cutGain (CutFilter::Type::highCut, order, fc, f, true))
                                                         - kt::db (CutFilter::magnitude (CutFilter::Type::highCut, order, f, fc, fs, true))));
    check (worstDraw < 0.01, fmt ("magnitude (..., antiCramp) matches the measured response (%.4f dB)", worstDraw));

    // Against the analog curve, down to -40 dB and up to Nyquist: within about 1.25 dB per
    // second-order section, and always much closer than bilinear.
    for (int order = 1; order <= CutFilter::maxOrder; ++order)
    {
        double worstM = 0, worstB = 0, ratio = 1e9;
        for (double fc : { 1000.0, 8000.0, 16000.0, 20000.0 })
        {
            double wm = 0, wb = 0;
            for (double f = 100.0; f < 0.4999 * fs; f *= 1.02)
            {
                const double an = analogDb (order, fc, f);
                if (an < -40.0) continue;
                wm = std::max (wm, std::abs (kt::db (CutFilter::magnitude (CutFilter::Type::highCut, order, f, fc, fs, true)) - an));
                wb = std::max (wb, std::abs (kt::db (CutFilter::magnitude (CutFilter::Type::highCut, order, f, fc, fs)) - an));
            }
            worstM = std::max (worstM, wm); worstB = std::max (worstB, wb); ratio = std::min (ratio, wb / std::max (wm, 1e-9));
        }
        check (worstM < 1.25 * ((order + 1) / 2) && ratio > 2.5,
               fmt ("order %.0f: worst %.2f dB off analog (bilinear %.2f dB)", order, worstM, worstB) + fmt (", at least %.1fx closer", ratio));
    }

    // Glide across the whole range with anti-cramp on: stays finite and bounded.
    CutFilter cf (CutFilter::Type::highCut, 5);
    cf.setAntiCramp (true);
    cf.prepare (fs, 1);
    kt::Noise noise;
    double peak = 0;
    for (int i = 0; i < 96000; ++i)
    {
        cf.tick (i % 24000 < 12000, i % 6000 < 3000 ? 60.0 : 21000.0);
        peak = std::max (peak, std::abs (cf.process (0, noise.next())));
    }
    check (std::isfinite (peak) && peak < 4.0, fmt ("sweeps and switching stay stable (peak %.2f)", peak));

    // Low cut ignores it.
    check (cutGain (CutFilter::Type::lowCut, 2, 1000, 3000, true) == cutGain (CutFilter::Type::lowCut, 2, 1000, 3000),
           "a low cut is unchanged by setAntiCramp");
}

int main()
{
    testCutFilter();
    testAntiCramp();
    testCrossover<LinkwitzRiley4> ("LinkwitzRiley4");
    testCrossover<LinkwitzRiley2> ("LinkwitzRiley2");
    testFet();
    testOversampler<1>();
    testOversampler<2>();
    testOversampler<3>();
    return kt::finish();
}
