// kobdsp::gutshot::Engine against the GUTSHOT plug-in's own processor, sample for sample, with every
// circuit, Slam It!, the cuts, Tone, Thump, Mix and Output moving mid-stream.
#include "PluginProcessor.h"
#include <kobdsp/Gutshot.h>
#include "test_util.h"

#include <random>

using kt::check;
using kt::fmt;

namespace
{
struct Setting { float drive; int style; bool slam, autoGain; float low, high, tone, thump, mix, out; };

double run (double sr, int block, int channels, double& peak)
{
    GutshotProcessor plug;
    plug.setPlayConfigDetails (channels, channels, sr, block);
    kobdsp::gutshot::Engine ours;
    const Setting settings[] = {
        { 3.5f, 1, false, true, 20.0f, 20000.0f, 0.0f, 0.0f, 100.0f, 0.0f },
        { 8.0f, 4, true, true, 120.0f, 6000.0f, 4.0f, 40.0f, 70.0f, -3.0f },
        { 1.0f, 0, false, false, 20.0f, 12000.0f, -5.0f, 100.0f, 100.0f, 6.0f },
        { 10.0f, 2, true, false, 300.0f, 20000.0f, 6.0f, 0.0f, 30.0f, -12.0f },
        { 5.0f, 3, false, true, 60.0f, 2500.0f, -2.0f, 20.0f, 100.0f, 0.0f },
        { 6.5f, 1, true, true, 20.0f, 9000.0f, 2.5f, 60.0f, 85.0f, -6.0f },
    };
    auto apply = [&] (const Setting& s)
    {
        auto set = [&] (const char* id, float v) { auto* p = plug.apvts.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (v)); };
        set ("drive", s.drive); set ("style", (float) s.style); set ("fingerblast", s.slam ? 1.0f : 0.0f); set ("autogain", s.autoGain ? 1.0f : 0.0f);
        set ("lowcut", s.low); set ("highcut", s.high); set ("tone", s.tone); set ("thump", s.thump); set ("mix", s.mix); set ("output", s.out);
        auto get = [&] (const char* id) { return plug.apvts.getRawParameterValue (id)->load(); };   // after the plug-in's own rounding
        kobdsp::gutshot::Params p;
        p.drive = get ("drive"); p.style = (int) get ("style"); p.slam = get ("fingerblast") > 0.5f; p.autoGain = get ("autogain") > 0.5f;
        p.lowCutHz = get ("lowcut"); p.highCutHz = get ("highcut"); p.toneDb = get ("tone"); p.thump = get ("thump"); p.mix = get ("mix"); p.outputDb = get ("output");
        ours.setParams (p);
    };
    apply (settings[0]);
    plug.prepareToPlay (sr, block);
    ours.prepare (sr, block, channels);
    if (plug.getLatencySamples() != ours.latency()) return 1.0;

    std::mt19937 rng (5);
    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
    juce::AudioBuffer<float> a (channels, block), b (channels, block);
    juce::MidiBuffer midi;
    double worst = 0.0, phase = 0.0;
    const int perSetting = (int) (sr * 1.5 / block), numSettings = (int) std::size (settings);
    for (int k = 0; k < perSetting * numSettings; ++k)
    {
        if (k % perSetting == 0) apply (settings[(size_t) (k / perSetting)]);
        for (int i = 0; i < block; ++i)
        {
            phase += 2.0 * juce::MathConstants<double>::pi * 70.0 / sr;
            const float x = 0.5f * (float) std::sin (phase) + 0.15f * noise (rng);
            a.setSample (0, i, x);
            if (channels > 1) a.setSample (1, i, 0.7f * x + 0.1f * noise (rng));
        }
        b.makeCopyOf (a);
        plug.processBlock (a, midi);
        ours.process (b.getArrayOfWritePointers(), channels, block);
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < block; ++i)
            {
                worst = std::max (worst, (double) std::abs (a.getSample (c, i) - b.getSample (c, i)));
                peak = std::max (peak, (double) std::abs (a.getSample (c, i)));
            }
    }
    return worst;
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    std::printf ("GUTSHOT\n");
    double worst = 0, peak = 0;
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int block : { 64, 128, 512 })
            for (int ch : { 1, 2 })
                worst = std::max (worst, run (sr, block, ch, peak));
    check (worst == 0.0 && peak > 0.1, fmt ("GUTSHOT plug-in: every circuit, Slam It!, cuts, Tone, Thump, Mix and Output moving; mono and stereo; 44.1/48/96 kHz; blocks of 64/128/512: bit for bit (max diff %g)", worst));
    return kt::finish();
}
