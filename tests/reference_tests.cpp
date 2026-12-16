// Sample-for-sample comparisons with the plug-in code each KobDSP piece came from, so a
// plug-in can switch to KobDSP without changing its sound. Needs the sibling projects
// (CrystalShift, SubForge, Clarion, GritStrip, Duress) next to KobDSP; tests/run.sh skips this file otherwise.
#include "kobdsp/kobdsp.h"
#include "test_util.h"

#include "Biquad.h"           // GritStrip (its LPF is the anti-cramped order-2 high cut)
#include "ToneStages.h"       // CrystalShift
#include "subforge_fet.h"     // SubForge DSP.h, FET part only (run.sh extracts it; tests/juce_shim stands in for JUCE)
#include "ClarionCore.h"      // Clarion
#include "DuressDSP.h"        // Duress (namespace duress; ours is kobdsp::duress)

using kt::check;
using kt::fmt;

static constexpr double fs = 48000.0;

template <typename Theirs>
static double compareCut (kobdsp::CutFilter::Type type)
{
    Theirs theirs;
    kobdsp::CutFilter ours (type, 4);
    theirs.prepare (fs, 2); ours.prepare (fs, 2);
    const double start = type == kobdsp::CutFilter::Type::lowCut ? 0.0 : 20000.0;
    theirs.reset (false, start); ours.reset (false, start);
    kt::Noise noise;
    double maxDiff = 0;
    bool on = false;
    double hz = start;
    for (int i = 0; i < 4 * 48000; ++i)
    {
        if (i % 9000 == 0) on = ! on;
        if (i % 4000 == 0) hz = type == kobdsp::CutFilter::Type::lowCut ? 1000.0 * std::abs (noise.next()) : 500.0 + 19500.0 * std::abs (noise.next());
        theirs.tick (on, hz); ours.tick (on, hz);
        for (int c = 0; c < 2; ++c)
        {
            const double x = noise.next();
            maxDiff = std::max (maxDiff, std::abs (theirs.process (c, x) - ours.process (c, x)));
        }
    }
    return maxDiff;
}

static void testCrystalShift()
{
    std::printf ("CutFilter vs CrystalShift\n");
    const double lo = compareCut<ssb::LowCut> (kobdsp::CutFilter::Type::lowCut);
    check (lo == 0.0, fmt ("order 4 low cut = CrystalShift Low Cut, with automation and switching (max diff %g)", lo));
    const double hi = compareCut<ssb::HighCut> (kobdsp::CutFilter::Type::highCut);
    check (hi == 0.0, fmt ("order 4 high cut = CrystalShift Hi Cut, with automation and switching (max diff %g)", hi));
}

static void testSubForge()
{
    std::printf ("FetCompressor vs SubForge\n");
    for (int stereo = 0; stereo < 2; ++stereo)
    {
        sf::FetCompressor theirs;
        kobdsp::FetCompressor ours;
        theirs.prepare (fs); ours.prepare (fs, 2);
        kt::Noise noise;
        bool same = true;
        float meterDiff = 0;
        for (int b = 0; b < 400; ++b)
        {
            sf::FetParams tp;
            kobdsp::FetParams op;
            tp.inputDb = op.inputDb = (float) (20.0 * std::abs (noise.next()));
            tp.outputDb = op.outputDb = (float) (6.0 * noise.next());
            tp.attackKnob = op.attackKnob = (float) (1.0 + 6.0 * std::abs (noise.next()));
            tp.releaseKnob = op.releaseKnob = (float) (1.0 + 6.0 * std::abs (noise.next()));
            tp.ratioMode = op.ratioMode = b % 5;
            tp.mix = op.mix = b % 3 == 0 ? 0.5f : 1.0f;
            float a[2][256], o[2][256];
            for (int i = 0; i < 256; ++i)
                for (int c = 0; c < 2; ++c) a[c][i] = o[c][i] = (float) (0.7 * noise.next());
            theirs.process (a[0], stereo ? a[1] : nullptr, 256, tp);
            ours.process (o[0], stereo ? o[1] : nullptr, 256, op);
            for (int i = 0; i < 256; ++i)
                for (int c = 0; c < (stereo ? 2 : 1); ++c) same = same && a[c][i] == o[c][i];
            meterDiff = std::max (meterDiff, std::abs (theirs.meterDb.load() - ours.meterDb.load()));
        }
        check (same && meterDiff == 0.0f, std::string (stereo ? "stereo" : "mono")
               + ": every ratio, all knobs moving = SubForge FET, bit for bit (meter too)");
    }
}

static void testClarion()
{
    std::printf ("ThreeBandSplit<LinkwitzRiley2> vs Clarion 822 band split\n");
    const double fLo = 150.0, fHi = 1200.0;
    clarion::OnePole lpa, lpb, apLo, hpa, hpb, mla, mlb, hha, hhb;
    lpa.set (clarion::OnePole::LP, fLo, fs); lpb.set (clarion::OnePole::LP, fLo, fs); apLo.set (clarion::OnePole::AP, fHi, fs);
    hpa.set (clarion::OnePole::HP, fLo, fs); hpb.set (clarion::OnePole::HP, fLo, fs);
    mla.set (clarion::OnePole::LP, fHi, fs); mlb.set (clarion::OnePole::LP, fHi, fs);
    hha.set (clarion::OnePole::HP, fHi, fs); hhb.set (clarion::OnePole::HP, fHi, fs);
    kobdsp::ThreeBandSplit<kobdsp::LinkwitzRiley2> ours;
    ours.prepare (fs, 1);
    ours.setCutoffs (fLo, fHi);
    kt::Noise noise;
    bool same = true;
    for (int i = 0; i < 96000; ++i)
    {
        const double v = noise.next() * (i > 90000 ? 0.0 : 1.0);   // ends in silence: denormal flushing too
        const double low = apLo.tick (lpb.tick (lpa.tick (v)));
        const double r = -hpb.tick (hpa.tick (v));
        const double mid = mlb.tick (mla.tick (r));
        const double hi = -hhb.tick (hha.tick (r));
        double l, m, h;
        ours.split (0, v, l, m, h);
        same = same && l == low && m == mid && h == hi;
    }
    check (same, "150 Hz / 1.2 kHz split = Clarion's low / mid / high, bit for bit");
}

static void testGritStrip()
{
    std::printf ("\nGritStrip\n");
    // GritStrip's LPF: grit::Biquad::setLowpassMatched (f, Q, fs), single precision in and out.
    double maxDiff = 0, sig = 0;
    for (double fsr : { 48000.0, 96000.0 })
        for (double hz : { 3000.0, 9000.0, 15000.0, 21000.0 })
        {
            grit::Biquad theirs;
            theirs.setLowpassMatched (hz, 1.0 / std::sqrt (2.0), fsr);
            kobdsp::CutFilter ours (kobdsp::CutFilter::Type::highCut, 2);
            ours.setAntiCramp (true); ours.setHighCutTop (1.0e12); ours.setGlideMs (0);
            ours.prepare (fsr, 1); ours.reset (true, hz);
            kt::Noise noise;
            for (int i = 0; i < 48000; ++i)
            {
                const float x = (float) noise.next();
                ours.tick (true, hz);
                const float a = theirs.process (x, 0), b = (float) ours.process (0, x);
                maxDiff = std::max (maxDiff, (double) std::abs (a - b));
                sig = std::max (sig, (double) std::abs (a));
            }
        }
    check (maxDiff == 0.0 && sig > 0.1, fmt ("anti-cramped order 2 high cut = GritStrip's LPF (Q = 1/sqrt 2), 3-21 kHz at 48 and 96 kHz, bit for bit (max diff %g)", maxDiff));
}

static void testDuress()
{
    std::printf ("Duress\n");
    // a sweep of settings, changed every 0.4 s mid-stream: every ratio, grit type, detector and Mix
    std::vector<duress::Params> settings;
    for (int r = 0; r < 5; ++r)
        for (int g = 0; g < 3; ++g)
        {
            duress::Params p;
            p.ratio = r; p.gritType = g;
            p.input = 2.0f + 1.5f * (float) r; p.attack = (float) (r + g) * 1.3f; p.release = 0.5f + (float) g;
            p.output = 4.0f + (float) g; p.detHp = (r & 1) != 0; p.detBand = g == 1; p.link = r != 2;
            p.dist = g == 2 ? 3 : (r == 1 ? 2 : 0); p.audioHp = r == 3; p.active = ! (r == 4 && g == 0);
            p.grit = (float) ((r * 3 + g) % 11); p.mix = r == 1 ? 40.0f : 100.0f;
            settings.push_back (p);
        }
    double maxDiff = 0, sig = 0, meterDiff = 0;
    bool sameLatency = true;
    for (double rate : { 44100.0, 48000.0, 96000.0 })
        for (int ch : { 1, 2 })
        {
            duress::Engine theirs;
            kobdsp::duress::Engine ours;
            theirs.prepare (rate, 256, ch); ours.prepare (rate, 256, ch);
            sameLatency = sameLatency && theirs.latency() == ours.latency();
            kt::Noise noise;
            std::vector<float> a0 (256), a1 (256), b0 (256), b1 (256);
            const int blocks = (int) (rate * 0.4 / 200) * (int) settings.size();
            double phase = 0;
            for (int k = 0; k < blocks; ++k)
            {
                const auto& p = settings[(size_t) (k / (int) (rate * 0.4 / 200)) % settings.size()];
                kobdsp::duress::Params q;
                q.input = p.input; q.attack = p.attack; q.release = p.release; q.output = p.output; q.ratio = p.ratio;
                q.detHp = p.detHp; q.detBand = p.detBand; q.link = p.link; q.dist = p.dist; q.audioHp = p.audioHp;
                q.active = p.active; q.grit = p.grit; q.gritType = p.gritType; q.mix = p.mix;
                theirs.setParams (p); ours.setParams (q);
                const int n = 200 + (k % 3) * 17;   // uneven blocks
                for (int i = 0; i < n; ++i)
                {
                    phase += 2.0 * kt::pi * 90.0 / rate;
                    const float env = (i % 64) < 8 ? 1.0f : 0.25f;
                    a0[(size_t) i] = b0[(size_t) i] = env * (float) (0.6 * std::sin (phase) + 0.2 * noise.next());
                    a1[(size_t) i] = b1[(size_t) i] = env * (float) (0.5 * std::sin (phase * 1.01) + 0.2 * noise.next());
                }
                float* ta[] = { a0.data(), a1.data() };
                float* tb[] = { b0.data(), b1.data() };
                theirs.process (ta, ch, n); ours.process (tb, ch, n);
                for (int c = 0; c < ch; ++c)
                    for (int i = 0; i < n; ++i)
                    {
                        maxDiff = std::max (maxDiff, (double) std::abs (ta[c][i] - tb[c][i]));
                        sig = std::max (sig, (double) std::abs (ta[c][i]));
                    }
                meterDiff = std::max (meterDiff, (double) std::abs (theirs.takeMeter() - ours.takeMeter()));
            }
        }
    check (sameLatency, "same latency as Duress at 44.1, 48 and 96 kHz");
    check (maxDiff == 0.0 && sig > 0.1, fmt ("Duress engine: every ratio, grit type and detector, mono and stereo, 44.1/48/96 kHz, settings moving: bit for bit (max diff %g)", maxDiff));
    check (meterDiff == 0.0, fmt ("its gain-reduction meter too (max diff %g)", meterDiff));
}

int main()
{
    testCrystalShift();
    testGritStrip();
    testSubForge();
    testClarion();
    testDuress();
    return kt::finish();
}
