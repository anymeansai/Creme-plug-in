# Crème

A high-frequency "air" enhancer plug-in (VST3). One big knob adds open, smooth top end; a frequency range chooses where.

## Controls

| Control | What it does |
| --- | --- |
| **Crème** | The main amount, 0–100 %. At 0 % the plug-in is transparent. |
| **Range** | Two handles on a 1 kHz–20 kHz track set the low and high edges of the band that is enhanced. With the high handle at 20 kHz the top is open and the lift continues upward like a shelf. Drag the bar between the handles to move both. |
| **Mix** | Blends the processed signal with the dry signal. |
| **Output** | Output trim, −24 to +12 dB. |
| **Smooth** | Holds the lift back only where the sound is already harsh at that moment (a piercing resonance, a hard "s"), at any level. It never cuts the original signal. Off by default. |
| **Delta (Δ)** | Plays only what Crème adds, without the dry signal, so you can hear exactly what it is doing. Mix and Output still apply. |
| **Active** | Click-free bypass. |
| **Settings (gear)** | Look (Crème Brûlée, Whipped, Espresso) and window size. Both are remembered for every instance. |

Knobs: drag to turn, hold Shift for fine adjustment, double-click to reset, double-click the value to type one.

## How to use

1. **Place it late.** Put Crème after compression and de-essing, on a vocal, an instrument bus or the mix bus.
2. **Start at zero.** Turn Crème up from 0 % until the top opens up, then back it off a little. As a guide: 15–35 % on a full mix, 30–60 % on a vocal or a dull instrument. Above 70 % is an effect.
3. **Choose where the air starts** with the low Range handle (high handle at 20 kHz, the open top):
   - **10–12 kHz and up:** pure air and sheen. The safest setting; hard to make harsh.
   - **6–8 kHz:** air plus clarity and presence. The default.
   - **3–5 kHz:** adds bite and forwardness. Use small amounts; this is where harshness lives.
4. **Or lift a band.** Pull the high handle down to lift only between the handles, for presence without extra hiss on top (for example 3–8 kHz).
5. **Check with Delta.** Press the triangle to hear only what Crème adds. If you hear spitty "s" sounds or cymbal fizz in there, move the low handle up or turn Crème down.
6. **Match the level.** Brighter always sounds better when it is also louder. Pull Output down until switching Active off and on keeps the same loudness, then judge.
7. **Blend with Mix** if you want to set the tone first and dial the amount in afterwards.

## How it works

Crème only ever adds to the dry signal: it works out the "air" that a smooth shelf (or band) would add and mixes that in, so at 0 % the output is the input, bit for bit.

- **The curve.** With the top open, a maximally flat shelf rises through the low handle, up to +11 dB at 100 %. With the high handle below 20 kHz it becomes a flat-topped band between the two handles. The handles sit on the half-lift points. Each quarter turn of Crème adds the same number of decibels.
- **The same at every sample rate.** The filters are fitted to their analog curves right up the top octave, so 44.1 kHz sounds like 192 kHz without oversampling.
- **Gentle on loud, bright moments.** A slow, stereo-linked leveller acts on the added air only. Quiet detail gets the full lift; a loud "s" or cymbal hit gets a little less. It adds no harmonics.
- **Smooth.** With the Smooth switch on, Crème looks at the track's spectrum and holds the lift back only where the sound is already harsh at that moment (a piercing resonance, a hard "s"), at any level. It never cuts the original signal.
- **No latency**, and no aliasing: there is nothing non-linear at audio rate.

## Install

Downloads are on the repository's **Releases** page, under **Assets**. Every successful build replaces the release for the current version.

### macOS: installer

Download `Creme-<version>-macOS.pkg` and open it. It installs `Creme.vst3` into `/Library/Audio/Plug-Ins/VST3/`. Then rescan plug-ins in your DAW.

The installer is not notarised by Apple, so macOS will not open it with a double-click the first time. Either right-click it and choose **Open**, or (macOS 15 and later) try to open it, then go to **System Settings > Privacy & Security** and click **Open Anyway**.

### Manual install (any system)

Download `Creme-VST3-macOS.zip`, `Creme-VST3-Windows.zip` or `Creme-VST3-Linux.zip`, unzip it, and copy `Creme.vst3` to:

| System | Folder |
| --- | --- |
| macOS | `~/Library/Audio/Plug-Ins/VST3/` |
| Windows | `C:\Program Files\Common Files\VST3\` |
| Linux | `~/.vst3/` |

Then rescan plug-ins in your DAW.

On macOS a manually copied plug-in keeps the download quarantine flag. If the DAW refuses to load it, clear the flag once:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/Creme.vst3
```

## Build from source

Requirements: CMake 3.22 or newer and a C++17 compiler (Xcode, Visual Studio 2022, or GCC/Clang). JUCE 8 is downloaded automatically.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

The plug-in is written to `build/Creme_artefacts/Release/VST3/Creme.vst3`. Add `-DCREME_COPY_PLUGIN_AFTER_BUILD=ON` to install it into your VST3 folder after each build.

On Linux, install the JUCE dependencies first:

```sh
sudo apt-get install libasound2-dev libx11-dev libxext-dev libxrandr-dev \
    libxinerama-dev libxcursor-dev libfreetype6-dev libfontconfig1-dev
```

### Tests

```sh
ctest --test-dir build -C Release --output-on-failure
```

`CremeTests` measures the audio engine directly: transparency at zero, latency, frequency response at every sample rate, distortion and aliasing limits, bypass behaviour and stability. It also compares the engine with the reference implementation in `reference/`, using the numbers in `tests/data/golden.json` (regenerate them with `python3 reference/make_golden.py`; needs numpy and scipy).

`CremeSnapshot <folder>` renders the interface in every look to PNG files without a host (on Linux, run it under `xvfb-run`).

## Layout

| Path | Contents |
| --- | --- |
| `src/dsp/` | The audio engine. No UI code. |
| `src/ui/` | The editor, the three looks, the range slider and the settings menu. |
| `src/Parameters.*` | Parameter ids, ranges and defaults shared by both. |
| `src/PluginProcessor.*` | The host-facing plug-in: parameters, state, bypass, latency. |
| `tests/` | Engine tests. |
| `reference/` | The design's reference implementation in Python, and the script that writes the test data. |
| `tools/` | The interface snapshot tool. |

## Licences

- **JUCE 8** is dual-licensed: AGPLv3, or a commercial licence from JUCE. Distributing Crème without publishing its source under the AGPLv3 requires a JUCE licence.
- The **VST3 SDK** bundled with JUCE is used under its own licence. VST is a trademark of Steinberg Media Technologies GmbH.
- The embedded fonts (Fraunces, Jost, Space Grotesk, DM Mono) are used under the SIL Open Font License 1.1; see `assets/fonts/OFL-*.txt`.
