# KobDSP

The DSP pieces my plug-ins keep rebuilding, in one header-only C++ library with tests. It's the sound-side companion to [KobUI](https://github.com/kevinoneill571-ux/KobUI). Fix a bug here and every plug-in that uses it gets the fix.

Like KobUI's kernels, each piece is **one file with no dependencies**: only the C++17 standard library, no JUCE and no other KobDSP header. Copy a single header into a project and it works.

The **effects** are the exception: a whole plug-in's sound, built from the pieces. They use no JUCE either, but need the pieces they name beside them.

| Header | What it is | Came from |
|---|---|---|
| [`CutFilter.h`](include/kobdsp/CutFilter.h) | Butterworth low cut / high cut, order 1 to 8 (6 to 48 dB/oct). Gliding cutoff, click-free on/off, bit-exact passthrough when off or at its edge, optional anti-cramped high cut that keeps its analog shape up to Nyquist, and `magnitude()` for drawing curves. | CrystalShift (Low Cut, Hi Cut), Red-Shift, GUTSHOT, GritStrip |
| [`Crossover.h`](include/kobdsp/Crossover.h) | `LinkwitzRiley4` (24 dB/oct) and `LinkwitzRiley2` (12 dB/oct) splitters with matching `allpass()` for dry paths, and `ThreeBandSplit` for three phase-coherent bands that sum flat. | SubForge, Clarion |
| [`FetCompressor.h`](include/kobdsp/FetCompressor.h) | 1176-style FET compressor: ratios 4/8/12/20 and all buttons, attack and release knobs 1 to 7, program-dependent release, colouration that grows with gain reduction, Mix. Linked across any number of channels. | SubForge, CrystalShift's Nuke |
| [`Oversampler.h`](include/kobdsp/Oversampler.h) | 2x, 4x or 8x linear-phase half-band oversampling with exact, reported latency. | GUTSHOT (4x), GritStrip (2x) |
| [`Duress.h`](include/kobdsp/Duress.h) | **Effect.** Duress, the whole plug-in: a feed-forward compressor with five ratios, detector HP and band, stereo link, Dist 2 and 3, a 2x-oversampled Grit stage (Drive, Fuzz, Crush) with level-matched makeup, Audio HP, Mix (latency-matched) and the gain-reduction meter. Needs `Oversampler.h`. | Duress |
| [`Gutshot.h`](include/kobdsp/Gutshot.h) | **Effect.** GUTSHOT, the whole plug-in: five saturation circuits (Tape, Tube, Iron, FET, Diode) at 4x with Slam It!, Tone tilt, circuit colour EQ, Low Cut and High Cut, Thump's clean sub, Auto Gain, Mix (latency-matched) and Output. Its curves (`gutshot::shape`, `driveGain`) are there for drawing too. Needs `Oversampler.h` and `CutFilter.h`. | GUTSHOT |
| [`kobdsp.h`](include/kobdsp/kobdsp.h) | All of the above. | |

## Same sound as the originals

The pieces were lifted from working plug-ins and are checked **sample for sample** against them:

- `CutFilter` at order 4 is exactly CrystalShift's Low Cut and Hi Cut, including the glide and on/off fades.
- `CutFilter` as an order 2 high cut with `setAntiCramp(true)` is exactly GritStrip's LPF filter section.
- `FetCompressor` is exactly SubForge's FET, in mono and stereo, for every ratio and knob setting, meter included.
- `ThreeBandSplit<LinkwitzRiley2>` is exactly Clarion's 822 three-band split.
- `duress::Engine` is exactly the Duress plug-in's engine, for every ratio, grit type and detector, in mono and stereo, at 44.1, 48 and 96 kHz, meter included.
- `gutshot::Engine` is exactly the GUTSHOT plug-in: every circuit, Slam It!, the cuts, Tone, Thump, Mix and Output, in mono and stereo, at 44.1, 48 and 96 kHz and any block size. GUTSHOT's filters and smoothing are JUCE's; the port writes them out, worked in float in the same order, so even the rounding matches.
- `LinkwitzRiley4` has the same response as `juce::dsp::LinkwitzRileyFilter`, which SubForge uses. It is written independently (no JUCE code), so it matches JUCE's response but not its rounding. It isn't compared with JUCE's output here.

So SubForge's FET, CrystalShift's cut filters and Clarion's crossover can switch to KobDSP without changing a single sample, and SubForge's crossovers with the same response (render before and after to confirm). Red-Shift (12 dB/oct cuts with a linear glide), GUTSHOT (JUCE biquads and JUCE's oversampler), GritStrip's oversampler and CrystalShift's Nuke (a different, simpler FET) were built differently, so switching them changes their sound slightly. Render before and after when you switch one.

## Using it

### In a JUCE / CMake plug-in

```cmake
add_subdirectory(../KobDSP KobDSP)        # or FetchContent from GitHub
target_link_libraries(MyPlugin PRIVATE kobdsp)
```

```cpp
#include <kobdsp/kobdsp.h>

kobdsp::CutFilter lowCut { kobdsp::CutFilter::Type::lowCut, 4 };    // 24 dB/oct

void prepareToPlay (double sr, int block)
{
    lowCut.prepare (sr, getTotalNumOutputChannels());
    lowCut.reset (lowCutOn, lowCutHz);
}

void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    lowCut.process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(),
                    buffer.getNumSamples(), lowCutOn, lowCutHz);
}
```

### The pieces

**CutFilter**: `prepare(sampleRate, channels)`, then `reset(on, hz)` once. Per block, call `process(channels, numChannels, numSamples, on, hz)`, or per sample call `tick(on, hz)` and then `process(channel, x)` for each channel. `setOrder(1..8)`, `setGlideMs`, `setFadeMs`, `setLowCutFadeHz` and `setHighCutTop` change the defaults, and `setAntiCramp(true)` makes a high cut magnitude-matched (Vicanek 2016) instead of bilinear, for plug-ins that don't oversample. Pass `antiCramp` to `magnitude()` to draw it (order 2, 20 ms glide, 10 ms fade, low cut transparent at 0 Hz and fully in from 10 Hz, high cut transparent at 20 kHz and fully in from 16 kHz).

**Crossovers**: `prepare(sampleRate, channels)`, `setCutoff(hz)`, then `split(channel, x, low, high)`. To line up a dry path with the summed bands, run it through a separate instance's `allpass(channel, x)`. `ThreeBandSplit<LinkwitzRiley4>` or `<LinkwitzRiley2>` has `setCutoffs(low, high)` and `split(channel, x, low, mid, high)`. The two cutoffs may be equal.

**FetCompressor**: `prepare(sampleRate, channels)`, then `process(channels, numChannels, n, params)` in place, or SubForge's `process(left, right, n, params)` with `right = nullptr` for mono. `meterDb` holds the deepest gain reduction of the last block. The gain reduction bottoms out at −40 dB, so with all buttons in, pushing past that makes the output rise again, as in SubForge.

**duress::Engine** and **gutshot::Engine**: `prepare(sampleRate, maxBlock, channels)` (one or two channels), `setParams(params)` whenever the knobs move, then `process(channels, numChannels, n)` in place, any block size. Report `latency()` (whole samples) to the host. `Params` hold the plug-in's own knob values and ranges: Duress's knobs are 0 to 10 with `ratio`, `gritType` and `dist` as indexes; GUTSHOT's are in its units (Hz, dB, %). A Duress engine's `takeMeter()` returns the deepest gain reduction since the last call.

**Oversampler&lt;T&gt;**: construct with 1, 2 or 3 stages (2x, 4x, 8x), then `prepare(channels, maxBlock)`. Per block, `processUp(in, channels, n)` returns `n × factor()` samples per channel. Process those in place, then call `processDown(out, channels, n)`. Report `latencyInSamples()` to the host (63 at 2x, 71.5 at 4x, 73.75 at 8x) and delay any dry path by it.

## Tests

```bash
tests/run.sh
```

It needs only the system C++ compiler (and CMake for the last set), and runs four sets:

1. Every header compiles on its own, with strict warnings (`-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`).
2. Behaviour: filter responses against the Butterworth formula (orders 1 to 8, within 0.01 dB), bit-exact bypass, no clicks when switching or jumping the cutoff, stability under wild automation, flat crossover sums (including touching cutoffs), FET gain reduction, ratios, all buttons, Mix and channel linking, the anti-cramped high cut against the analog curve (each order much closer than bilinear near Nyquist), and oversampler latency, passband, image rejection (−103 dB) and alias reduction.
3. Comparisons with the source plug-ins (CrystalShift, SubForge, Clarion, GritStrip, Duress) when their git checkouts sit next to KobDSP in the same folder. The plug-ins' original code is read from a fixed commit from before each switched to KobDSP. A one-bit change to any piece makes these fail.
4. The GUTSHOT comparison, when its checkout (with its JUCE) sits next to KobDSP and CMake is on the PATH (or `KOB_CMAKE=/path/to/cmake`). GUTSHOT's processor is JUCE code, so this builds the plug-in itself from a fixed commit (in `tests/plugins`) and runs both side by side. The first run takes a few minutes.

## Licence

MIT. See [LICENSE](LICENSE).
