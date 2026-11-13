# Crème

A high-frequency "air" enhancer plug-in (VST3). One big knob adds open, smooth top end; a frequency range chooses where.

## Controls

| Control | What it does |
| --- | --- |
| **Crème** | The main amount, 0–100 %. At 0 % the plug-in is transparent. |
| **Range** | Two handles on a 1 kHz–20 kHz track set the low and high edges of the band that is enhanced. With the high handle at 20 kHz the top is open and the lift continues upward like a shelf. Drag the bar between the handles to move both. Double-click a handle or the read-out to type a value. The shaded **AIR** zone marks 10–20 kHz, where engineers usually add air; its stronger first part, 10–12 kHz, is where the low handle usually starts. |
| **Balance** | Under the range: how bright the air you add is against a balanced, pink-noise-like top for this track. A marker slides from **DULL** (room to add air) to **BRIGHT**; in the middle zone, **BALANCED**, it glows, and past it it turns amber and then soft red as the top gets harsh. The word for where it is lights up. Rest the pointer on it to read the number (in dB against the balance). With no signal, or bypassed, it greys out. |
| **Mix** | Blends the processed signal with the dry signal. |
| **Output** | Output trim, −24 to +12 dB. |
| **Smooth** | Keeps Crème from pushing the top past a balanced, pink-noise-like top for this track, and holds the lift back on piercing notes, hard "s" sounds and cymbal fizz. A dull track keeps its lift. It never cuts the original signal. Off by default. While it is on, the lights under it show how much it is holding back right now (up to 6 dB, like a de-esser's reduction meter); they stay dim when there is nothing to hold back. Rest the pointer on them for the number. |
| **Delta (Δ)** | Plays only what Crème adds, without the dry signal and kept to the range you set, so you can hear what it is doing. Mix and Output still apply. |
| **Active** | Click-free bypass. |
| **How to use (?)** | Opens the how-to below inside the plug-in, over the controls. Click it again, press Escape or use the panel's close button to go back. |
| **Settings (gear)** | Look (Crème Brûlée, Whipped, Espresso) and window size. Both are remembered for every instance. |

Knobs: drag to turn, hold Shift for fine adjustment, double-click to reset, double-click the value to type one.

## How to use

The numbers below follow published advice from mixing and mastering engineers (sources at the end of this section), translated into Crème's controls. They are starting points; your ears and a reference track decide. Crème's defaults (20 %, from 10 kHz, open top) sit in the middle of them.

1. **Fix first, add air last.** Put Crème after compression and de-essing. Engineers treat sibilance and harshness before they brighten, because a lift makes both worse.
2. **Use little.** Each 10 % of Crème is about 1 dB of lift on a well-balanced track; a dull track gets a little more, a bright one and loud peaks a little less.
   - **Mix bus or master:** 10–20 % (1–2 dB).
   - **Vocal or a single instrument:** 15–30 % (1.5–3 dB); more only on a dark recording.
   - Above that it is an effect, not a polish.
3. **Start the air at 10–12 kHz** with the low Range handle, high handle at 20 kHz (the open top). That is where the classic "air" shelf sits, and where the shaded AIR zone on the range begins.
   - **Already bright, or the "s" sounds jump out:** move the low handle up to 14–16 kHz.
   - **Below about 8 kHz** you are lifting presence (4–6 kHz) and then the zone where harshness lives (2–5 kHz). Use less, and turn Smooth on.
4. **Or lift a band.** Pull the high handle down to lift only between the handles, for presence without extra hiss on top.
5. **Watch BALANCE under the range.** Stop adding air when the marker reaches the middle (BALANCED, where it glows); past it, as it turns amber and red, the top is getting harsh. On the left (DULL) there is room for more.
6. **Turn Smooth on** to add air only where the top needs it. Crème then stops at a balanced, pink-noise-like top and holds back on piercing notes, hard "s" sounds and cymbal fizz; the lights under the switch show how much it is holding back. On a bright track you will hear the lift come off (and see it on an analyser); on a dull one it keeps its lift.
7. **Check with Delta.** Press the triangle to hear only what Crème adds. If what you hear is spitty or fizzy, move the low handle up, turn Crème down, or turn Smooth on.
8. **Match the level.** Brighter sounds better when it is also louder. Pull Output down until switching Active off and on keeps the same loudness, then judge.

Where the numbers come from:

- Master and mix bus: a high shelf of 1–2 dB from about 10 kHz, moved up to 12–14 kHz if it turns sibilant ([Thomann mastering guide](https://www.thomann.co.uk/onlineexpert_page_mastering_frequency_processing_equaliser_and_filter.html), [Violet Recording](https://violetrecording.com/how-to-fix-a-dull-mix/), [Music Guy Mixing](https://www.musicguymixing.com/?p=1917)).
- Vocals: a shelf of 1–3 dB from 12 kHz, or from 16 kHz on a bright recording; sibilance at 5–8 kHz and harshness at 2–5 kHz dealt with first ([Avid](https://www.avid.com/resource-center/how-to-eq-vocals), [Sage Audio](https://sageaudio.com/articles/how-to-eq-vocals), [Recording Magazine](https://www.recordingmag.com/resources/recording-info/on-mixing/eq-and-your-vocal-track/)).
- Frequency zones: presence around 4–6 kHz, air from about 10 kHz ([Audient](https://audient.com/tutorial/frequency-ranges-explained/), [Sound On Sound](https://www.soundonsound.com/techniques/using-eq)).

## How it works

Crème only ever adds to the dry signal: it works out the "air" that a smooth shelf (or band) would add and mixes that in, so at 0 % the output is the input, bit for bit.

- **The curve.** With the top open, a maximally flat shelf rises through the low handle, up to +11 dB at 100 %. With the high handle below 20 kHz it becomes a flat-topped band between the two handles. The handles sit on the half-lift points. Each quarter turn of Crème adds the same number of decibels. A track with a balanced top (like pink noise) gets exactly this curve.
- **Creamy, not just brighter.** Crème listens to the top of the track against its own body. Quiet air, such as a breath, the room or the tail of a cymbal, is lifted a little more than the loud highs, while loud bright peaks such as a hard "s" or a stick hit are lifted less and come out rounder; a dull track gets a little more lift overall and an already bright one a little less. A touch of harmonic sheen, made from the octave just below the range, gives even a dull recording some new air; it is too quiet to hear as a boost of its own.
- **The same at every sample rate.** The filters are fitted to their analog curves right up the top octave, so 44.1 kHz sounds like 192 kHz without oversampling the lift.
- **Gentle on loud, bright moments.** A slow, stereo-linked leveller acts on the added air only. Quiet detail gets the full lift; a loud "s" or cymbal hit gets a little less. It adds no harmonics.
- **Smooth.** With the Smooth switch on, Crème keeps the top from going past a balanced, pink-noise-like top drawn through the body of the track (the balance the BALANCE meter shows): any part already there or brighter gets no lift. It also holds back on piercing notes, hard "s" sounds and spitty hits, and on a 2–6 kHz region that sticks out, the sheen included. A dull top keeps its lift, the level makes no difference, and the original signal is never cut.
- **No latency**, and no aliasing: below 88.2 kHz the sheen is made at twice the sample rate, and only what falls inside the range is kept.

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
| `src/ui/` | The editor, the three looks, the range slider, the BALANCE meter, Smooth's activity lights, the how-to and the settings menu. |
| `src/Parameters.*` | Parameter ids, ranges and defaults shared by both. |
| `src/PluginProcessor.*` | The host-facing plug-in: parameters, state, bypass, latency. |
| `tests/` | Engine tests. |
| `reference/` | The design's reference implementation in Python, and the script that writes the test data. |
| `tools/` | The interface snapshot tool. |

## Licences

- **JUCE 8** is dual-licensed: AGPLv3, or a commercial licence from JUCE. Distributing Crème without publishing its source under the AGPLv3 requires a JUCE licence.
- The **VST3 SDK** bundled with JUCE is used under its own licence. VST is a trademark of Steinberg Media Technologies GmbH.
- The embedded fonts (Fraunces, Jost, Space Grotesk, DM Mono) are used under the SIL Open Font License 1.1; see `assets/fonts/OFL-*.txt`.
