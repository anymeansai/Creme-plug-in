# Crème

A top-end plug-in (VST3, and Audio Unit on macOS) for a smooth, silky, "creamy" top on a mix, a master, a vocal or drums.

Crème is made by AnyMeans Audio and is free. Downloads, the store and support are at [anymeansaudio.com](https://anymeansaudio.com). It is proprietary software: see [LICENSE](LICENSE) and **Licence** below.

Crème does the classic parallel "crushed top" trick inside one plug-in, on any track or straight on the master bus: there is no parallel bus to set up. It takes the top of the track (the **Range**, 4–16 kHz to start with), crushes its spiky peaks like a very fast limiter, and blends that smooth copy under the original. The top gets fuller and silkier without getting harsher, and the transients of the original stay as they were, where simply boosting the top with an EQ tends to sound thin, harsh or noisy.

Done by hand, with an EQ and a limiter on a parallel bus, the trick brings problems of its own: the filtered copy can cancel against the original where the two meet, the limiter can alias, and linear-phase filters ring before the transients. Crème is built to avoid them: what it blends in is built from what a smooth minimum-phase shelf or band adds, so it lines up with the original instead of cancelling against it, and nothing rings ahead of a hit; anything it generates is kept free of aliasing; and it adds no latency. (See **How it works**.)

## Controls

| Control | What it does |
| --- | --- |
| **Crème** | How much of the smoothed top is blended under the original, 0–100 %. About 1 dB of lift per 10 % up to 20 %, then steeper: about 8.5 dB at 50 %, 18 dB at 100 %. At 0 % the plug-in is transparent. |
| **Range** | Two handles on a 1 kHz–20 kHz track set the low and high edges of the top that is taken, smoothed and blended back. With the high handle at 20 kHz the top is open and the lift continues upward like a shelf. Drag the bar between the handles to move both. Double-click a handle or the read-out to type a value; double-click the track to go back to 4–16 kHz. Five zones are named in a row of chips under the scale; click one to set the range to it in one move. **UPPER MIDS**, 2–4 kHz: clarity and bite, but also where harshness lives, so use little and turn Smooth on. **PRESENCE**, 4–6 kHz: brings a voice or an instrument forward. **BRILLIANCE**, 6–20 kHz (top open): sparkle and definition. **CREAM**, about 4–16 kHz, is Crème's creamy zone, for a smooth, silky top; it is where a new instance starts. **AIR**, 10–20 kHz (top open), is for air only, without touching the upper mids. The first three are the usual way of dividing up the top of the spectrum. A chip lights up under the pointer and its zone is shaded on the track (AIR's stronger first part, 10–12 kHz, is where the low handle usually starts for air); rest the pointer on it for a reminder. The chip of the zone the range is on is filled in, and that zone is shaded. |
| **Balance** | Under the range: how bright the range you lift is against a balanced, pink-noise-like top for this track. A marker slides from **DULL** (room for more) to **BRIGHT**; in the middle zone, **BALANCED**, it glows, and past it it turns amber and then soft red as the top gets harsh. The word for where it is lights up. Rest the pointer on it to read the number (in dB against the balance). With no signal, or bypassed, it greys out. |
| **Mix** | Blends the processed signal with the dry signal. |
| **Output** | Output trim, −24 to +12 dB. |
| **Smooth** | The lift without the harshness: a rounder, silkier top on every track. It always holds back the harsh 2–6 kHz part of what Crème adds (a few dB, more as Crème goes up) and crushes the spikes of what is added harder, while the air above about 8 kHz keeps its lift. On top of that it works as a dynamic EQ on what is added: band by band, moment by moment, it holds the lift back where the top would go past a balanced, pink-noise-like top for this track, and on piercing notes and hard "s" sounds; when the moment has passed the lift comes back. It never cuts the original signal. Off by default. While it is on, the lights under it show how much it is holding back right now (up to 6 dB, like a de-esser's reduction meter). Rest the pointer on them for the number. |
| **Delta (Δ)** | Plays only what Crème adds, without the dry signal and kept to the range you set: the crushed top on its own, like soloing the parallel bus. Mix and Output still apply. |
| **Active** | Click-free bypass. |
| **How to use (?)** | Opens a short how-to inside the plug-in, over the controls. Click it again, press Escape or use the panel's close button to go back. |
| **Settings (gear)** | Window size, remembered for every instance. **Check for updates**, ticked (on) to start with: untick it and Crème never asks (see **Updates**). Once this computer is activated, also **Deactivate this computer…** (see **Activation**). |

Knobs: drag to turn, hold Shift for fine adjustment, double-click to reset, double-click the value to type one.

## Activation

Crème needs a licence key: it is in your purchase email. (Only a build made with `-DCREME_REQUIRE_ACTIVATION=ON` asks for it, as release builds will be; the default build, for testing, does not.)

- **Activating.** Until this computer is activated, Crème passes the audio through untouched and shows the key panel instead of its controls. Type or paste the key (`XXXXX-XXXXX-XXXXX-XXXXX`; spaces, dashes and lower case make no difference) and click **Activate** or press Return. This needs an internet connection once; after that Crème works offline and never asks again on this computer. A key works on one computer at a time. If something goes wrong, the panel says what, and you can always try again.
- **Moving to a new computer.** On the old one, choose **Deactivate this computer…** in the settings (gear) menu and confirm: the key is freed, and Crème locks there. Then activate the new one. If the old computer is gone or the store cannot be reached, write to support@anymeansaudio.com.
- **What is sent.** Activating sends your key, an anonymous ID for this computer (a SHA-256 hash; the computer's own ID never leaves it) and Crème's product ID to the AnyMeans Audio store (store.anymeansaudio.com) over HTTPS. Deactivating sends the key and the ID. Nothing else is sent for the licence, ever; while Crème is simply in use, only the daily update check, which sends the product ID alone (see **Updates**).
- **What is kept.** The licence the store signs is kept with your user settings (`~/Library/Application Support/Anymeans/Creme.activation` on a Mac), never in a DAW project, and is checked offline every time Crème loads: its Ed25519 signature, with the store's public key, and that it names Crème, your key and this computer. The check uses [Monocypher](third_party/monocypher/LICENCE.md) (BSD-2-Clause or CC0); the code is in `src/licensing/`.

## Updates

At most once a day, shortly after you open Crème's window, it asks the AnyMeans Audio store in the background whether a newer version is out (never while Crème loads, never on the audio thread). The request carries Crème's product ID and nothing else: no key, no computer ID. If there is a newer version, a small notice at the foot of the window says so, with **Download** and **×**, which hides it for good for that version (a later one is shown). **Download** opens the installer for this computer (the Mac one on a Mac, the Windows one on Windows) from anymeansaudio.com in your browser, and nothing else: when the store has no installer for this computer, there is no Download button (it never falls back to a page), and it never opens any other site. If the store cannot be reached, nothing changes. When it last asked and what it found are kept with your user settings (`Creme.settings`). To turn it off, untick **Check for updates** in the settings (gear) menu: then nothing is sent at all.

## How to use

The amounts below follow published advice from mixing and mastering engineers on how much to lift the top (sources at the end of this section), translated into Crème's controls; the CREAM zone is the band the parallel technique keeps on its parallel bus. They are starting points; your ears and a reference track decide. Crème's defaults (20 %, the Range on CREAM) sit inside them.

1. **Put it last.** Insert Crème after compression and de-essing, on a vocal, drums, any other track, a bus or the master. Engineers treat sibilance and harshness before they brighten, because a lift makes both worse.
2. **Set the Range.** Clicking a zone's chip under the scale (UPPER MIDS, PRESENCE, BRILLIANCE, CREAM or AIR) sets the range to that zone.
   - **On CREAM, 4–16 kHz,** for a smooth, silky top (where a new instance starts).
   - **Move the low handle up into AIR** for air only, without touching the upper mids: 10–12 kHz, where the classic "air" shelf sits; 14–16 kHz if the source is already bright or the "s" sounds jump out. Pull the high handle up to 20 kHz to open the top. (A click on AIR sets 10–20 kHz, the top open.)
   - **On PRESENCE, 4–6 kHz,** to bring a voice or an instrument forward; **on BRILLIANCE, 6–20 kHz,** for sparkle and definition.
   - **Below 4 kHz** you go further into the zone where harshness lives (2–5 kHz): UPPER MIDS sets 2–4 kHz. Use less, and turn Smooth on.
3. **Use little.** Up to 20 %, each 10 % of Crème is about 1 dB of lift on steady material; above that the knob gets steeper, about 2 dB per 10 %, to 18 dB at 100 %. Spiky peaks get less, because they are crushed.
   - **Mix bus or master:** 10–20 % (1–2 dB).
   - **Vocal or a single instrument:** 15–30 % (1.5–4 dB); more only on a dark recording.
   - Above that it is an effect, not a polish: about 8.5 dB at 50 %, and at 100 % an unmistakable, bright top.
4. **Watch BALANCE under the range.** Stop turning Crème up when the marker reaches the middle (BALANCED, where it glows); past it, as it turns amber and red, the top is getting harsh. On the left (DULL) there is room for more.
5. **Turn Smooth on** for a rounder, silkier top. You hear it on every track: what Crème adds on the harsh 2–6 kHz region is held back a few dB (more as Crème goes up) and its spikes are crushed harder, while the air above about 8 kHz keeps its lift. On top of that, a part of the top that would go past a balanced, pink-noise-like top is held at that curve, for as long as it would go past, and so are piercing notes and hard "s" sounds. The lights under the switch show how much it is holding back. On an analyser you will see what is added dip around 3–5 kHz, and the peaks over the curve come down to it.
6. **Listen with Delta.** Press the triangle to hear only what Crème adds, as you would solo the parallel bus. It should sound smooth, not spitty or fizzy; if it does not, turn Crème down, move the low handle up, or turn Smooth on.
7. **Match the level.** Brighter sounds better when it is also louder. Pull Output down until switching Active off and on keeps the same loudness, then judge.

Where the numbers come from:

- Master and mix bus: a high shelf of 1–2 dB from about 10 kHz, moved up to 12–14 kHz if it turns sibilant ([Thomann mastering guide](https://www.thomann.co.uk/onlineexpert_page_mastering_frequency_processing_equaliser_and_filter.html), [Violet Recording](https://violetrecording.com/how-to-fix-a-dull-mix/), [Music Guy Mixing](https://www.musicguymixing.com/?p=1917)).
- Vocals: a shelf of 1–3 dB from 12 kHz, or from 16 kHz on a bright recording; sibilance at 5–8 kHz and harshness at 2–5 kHz dealt with first ([Avid](https://www.avid.com/resource-center/how-to-eq-vocals), [Sage Audio](https://sageaudio.com/articles/how-to-eq-vocals), [Recording Magazine](https://www.recordingmag.com/resources/recording-info/on-mixing/eq-and-your-vocal-track/)).
- Frequency zones: the upper mids at 2–4 kHz, presence at 4–6 kHz and brilliance at 6–20 kHz, as the top of the spectrum is usually divided up ([Audient](https://audient.com/tutorial/frequency-ranges-explained/)); air from about 10 kHz ([Audient](https://audient.com/tutorial/frequency-ranges-explained/), [Sound On Sound](https://www.soundonsound.com/techniques/using-eq)). These are the UPPER MIDS, PRESENCE, BRILLIANCE and AIR zones.
- The CREAM zone, about 4–16 kHz: the band that the parallel "crushed top" technique, as it is usually taught, keeps on its parallel bus (an EQ there cuts everything below and above it) before a fast limiter crushes it and it is blended back under the dry track.

## How it works

Mastering engineers get a smooth, "creamy" top end without the harshness of an EQ boost with a parallel bus: send the track to a second channel, cut everything there but the top, crush that copy with a very fast limiter so its spiky transients are flattened, and blend it in under the untouched track. Crème does all of that inside one instance. You do not need a send or a parallel channel: put it straight on the master, a bus, a vocal or the drums.

- **The parallel band, without the phase trouble.** The copy Crème blends in is built from what a smooth, minimum-phase shelf (or band) would add to the track, so the track plus the copy behaves like a clean shelf: for steady sounds it never cancels anything, where a band-passed copy summed with the dry track thins the sound out around the edges of its band. The Range handles set the band. At 0 % the output is the input, bit for bit.
- **The curve.** With the top open, the lift rises through the low handle; with the high handle below 20 kHz it is a flat-topped band between the handles. The handles sit on the half-lift points. The knob's law: 1.1 dB per 10 % up to 20 %, where mix-bus and mastering settings live (as it always was), then steeper, about 2 dB per 10 %: 8.6 dB at 50 %, 18 dB at 100 %, so that the top of the knob is unmistakable. Steady material, such as a mix with a balanced, pink-noise-like top, gets exactly this curve.
- **The crush.** A limiter on the band, with an attack of a fraction of a millisecond and a release of about ten milliseconds, set a few dB over the band's own recent level. When something spiky jumps out of the top (a stick hit, a hat, a hard "s"), the copy of it is crushed, so the lift goes into the body and the tail of the sound instead of onto its spike: on a drum loop at 50 % the peaks in the band rise by about 2 dB instead of the whole lift (8.6 dB). From 40 % up the crush gives part of the lift back to the spikes, 15 % of what it takes at 100 %, so that the top of the knob sounds brighter, not only denser: there the peaks rise by about 7.5 dB on that drum loop, where a plain shelf would raise them by 16. On a dense mix they rise by more, about 13 dB at 100 % (5.5 dB at 50 %): hats and snares there start within a third of a millisecond, and that first instant gets through before any limiter without look-ahead can act; the rest of each hit is crushed as on the loop. Steady sounds, and quiet detail such as a breath, the room or a reverb tail, are not crushed and get the full lift. The playback level makes no difference, it keeps working while you turn Crème or automate it, and both channels share one crush, so the stereo image stays put. As on a parallel bus, a steady note that shares the band with loud hits has its lift (not the note itself) dip with each hit.
- **None of the digital side effects.** There is no look-ahead and no linear-phase filter, so nothing rings before a transient and there is no latency. The limiter's gain is worked out from a smooth envelope of the band and never moves faster than a couple of kilohertz, so it folds nothing back into the audible range: what aliases stays more than 80 dB under the signal. What the crush takes away is kept to the range, so the low end is left exactly as it was.
- **A touch of sheen.** A harmonic sheen, made from the octave just below the range at twice the sample rate (so it does not alias) and kept to the range, gives even a dull recording some new air. Up to 20 % it is too quiet to hear as a boost of its own; it grows with the top of the knob, and at 100 % it is audible as new air on a dull source (the second harmonic of a tone in the octave below the range about 28 dB under it), still second harmonics only, nothing below the range and nothing folded back.
- **The same at every sample rate.** The filters are fitted to their analog curves right up the top octave, so 44.1 kHz sounds like 192 kHz.
- **Smooth.** Smooth is the lift without the harshness, and it works on what Crème adds, and only on that. Three things, all on what is added, never on the original:
  - **A voicing you always hear.** What is added on the harsh 2–6 kHz region is held back: 5.5 dB at the bottom of the knob, up to 9.5 dB at 100 % (dB of what is added; the lift there comes down by less), all of it up to 5 kHz, less above, none from 8 kHz on, and only inside the range (under it what is added is small, and a quarter turn ahead of the original). The air keeps its lift, so the top comes out rounder and silkier on every track, a dark one included.
  - **A harder crush.** A second limiter on what is added: as quick as the crush to catch a spike, letting go three times as fast (4 ms), taking 1.5 times as much of what is over the band's recent level, and none of it given back at the top of the knob. It never gives more than the crush alone. (It cannot round off the peaks of steady noise: they last about a tenth of a millisecond, too short for any gain that has no look-ahead and folds nothing back.)
  - **The pink ceiling.** Twelve bands a third of an octave apart listen to the top; each one holds its own part of the lift back, and only while that part would go past a balanced, pink-noise-like top drawn through the body of the track (the balance the BALANCE meter shows). A band under the balance may go as far over it as it was under (so a dark top keeps its air, even at 100 %); a band that would go past that is held near the curve, a band that is already past it gets little lift (the bands' dips are about half an octave wide, so on a narrow bump at full Crème the bands on it can end a dB or two over the curve), and a band under the curve keeps all of its lift whatever its neighbours do. The same goes for peaks in time: a bright moment that lasts is held within a few tens of milliseconds, and the lift is back about a tenth of a second after it. A hit shorter than that keeps its lift unless it goes far past the curve, because the crush already keeps the lift off its spike. A narrow piercing note and a hard "s" lose their lift in their own bands, and a 2–6 kHz region that sticks out is held a little lower. At 100 % (18 dB of lift to hold back on a bright track) the bands' dips leave a little more: on pink noise the top third octaves end up to 2–3 dB over the curve instead of 1. One common gain remains: it only ever takes what every band of the range wants taken (on pink noise, say), and, for the moment a hard "s" lasts, the part of it that sits below the range, where the bands cannot take it without dipping under the original. Under the range, where what Crème adds is small and a quarter turn ahead of the original, the bands' dips would turn it into step with the original and add more there than Crème does on its own; a gentle low cut on what is added, worked out like the bands, turns it back, so Smooth never adds more than Crème would without it, anywhere in the spectrum (within a fraction of a dB: at most 0.4 dB, under a bright bump on the low edge). The level makes no difference, the bands are minimum phase with no look-ahead, and the original signal is never cut: Smooth takes lift away and stops there. On the low edge of the range it holds back a little less than elsewhere, because a deeper dip there would pull the output under the original; beside a band it holds, the output may dip a fraction of a dB (0.4 dB at most) under the original there. The lights count all of it: the voicing, the ceiling's holds and what the second limiter takes.
- **Delta** plays the crushed band alone, like soloing the parallel bus.

## Install

The official downloads are at [anymeansaudio.com](https://anymeansaudio.com). The **Releases** page of this repository holds the build outputs (every successful build replaces the release for the current version).

Both installers show the End User Licence Agreement, which you must accept, and the privacy policy before they install anything (see **Licence**).

### macOS: installer

Download `Creme-<version>-macOS.pkg` and open it. After the privacy policy (its Read Me page) and the licence agreement, it installs the VST3 (`Creme.vst3`) into `/Library/Audio/Plug-Ins/VST3/` and the Audio Unit (`Creme.component`, for Logic Pro, GarageBand and other AU hosts) into `/Library/Audio/Plug-Ins/Components/`. Then rescan plug-ins in your DAW; Logic Pro and GarageBand pick up a new Audio Unit when they are next opened (if Crème does not appear, restart the Mac once).

When the build has the signing secrets, the installer and both plug-ins are signed with a Developer ID and notarised by Apple, and open with a double-click (the release notes say which). Without them the installer is not notarised, so macOS will not open it with a double-click the first time: either right-click it and choose **Open**, or (macOS 15 and later) try to open it, then go to **System Settings > Privacy & Security** and click **Open Anyway**.

### Windows: installer

Download `Creme-<version>-Windows-Setup.exe` and run it. After the licence agreement and the privacy policy, it installs `Creme.vst3` into `C:\Program Files\Common Files\VST3\`, where every Windows host looks, and the licence agreement, the privacy policy and the third-party notices into `C:\Program Files\AnyMeans Audio\Crème\`. Then rescan plug-ins in your DAW. To remove it, use **Settings > Apps > Installed apps > Crème**: that removes all of it. Crème needs 64-bit Windows 10 version 1607 or later.

The installer is not code-signed, so Windows may show "Windows protected your PC" the first time. Click **More info**, then **Run anyway**.

### Manual install (any system)

Download `Creme-VST3-macOS.zip`, `Creme-VST3-Windows.zip` or `Creme-VST3-Linux.zip`, unzip it, and copy `Creme.vst3` to the folder below. Next to the plug-in, each zip holds `EULA.html` (the End User Licence Agreement, which applies to a manual install too), `Privacy Policy.html` and `Third-Party Notices.html`.

| System | Folder |
| --- | --- |
| macOS | `~/Library/Audio/Plug-Ins/VST3/` |
| Windows | `C:\Program Files\Common Files\VST3\` |
| Linux | `~/.vst3/` |

For the Audio Unit (macOS), download `Creme-AU-macOS.zip`, unzip it, and copy `Creme.component` to `~/Library/Audio/Plug-Ins/Components/`.

Then rescan plug-ins in your DAW. Logic Pro and GarageBand check a new Audio Unit when they are next opened; if Crème does not appear, restart the Mac once.

On macOS a manually copied plug-in keeps the download quarantine flag. If the DAW refuses to load it, clear the flag once:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/Creme.vst3
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/Creme.component
```

## Build from source

Requirements: CMake 3.22 or newer and a C++17 compiler (Xcode, Visual Studio 2022, or GCC/Clang). JUCE 8.0.18 (pinned in `CMakeLists.txt`) is downloaded automatically.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

The plug-in is written to `build/Creme_artefacts/Release/VST3/Creme.vst3` and, on macOS, also to `build/Creme_artefacts/Release/AU/Creme.component`. Add `-DCREME_COPY_PLUGIN_AFTER_BUILD=ON` to install it into your plug-in folders after each build.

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

`CremeSnapshot <folder>` renders the interface to PNG files without a host (on Linux, run it under `xvfb-run`).

## Layout

| Path | Contents |
| --- | --- |
| `src/dsp/` | The audio engine. No UI code. |
| `src/ui/` | The editor, the Ember look shared by the AnyMeans plug-ins (`Ember.h`), the range slider with its five clickable zones, the BALANCE meter, Smooth's activity lights, the how-to and the settings menu. |
| `src/Parameters.*` | Parameter ids, ranges and defaults shared by both. |
| `src/PluginProcessor.*` | The host-facing plug-in: parameters, state, bypass, latency. |
| `tests/` | Engine tests. |
| `reference/` | The design's reference implementation in Python, and the script that writes the test data. |
| `tools/` | The interface snapshot tool, the script that validates the installed Audio Unit with auval, the macOS signing and notarisation script, and `render-legal.py`, which turns the legal texts into the installers' pages and the documents in the downloads. |
| `installer/` | The Windows installer (`Creme.iss`, Inno Setup) and the macOS installer's distribution file (`macos/distribution.xml`). |
| `legal/` | The End User Licence Agreement and the privacy policy, as the installers show them. |

## Licence

Crème is proprietary software, © 2026 AnyMeans Audio, all rights reserved. It is free, and it is licensed, not sold, under the End User Licence Agreement in [LICENSE](LICENSE) (also [legal/EULA.md](legal/EULA.md)). Releases before 0.2.0 keep the terms they were published with. The privacy policy is [legal/PRIVACY.md](legal/PRIVACY.md). Both installers show the two texts exactly as written there, and every download carries them.

The third-party components in Crème (JUCE, the VST3 SDK, the AudioUnitSDK, Monocypher, the fonts, and the libraries that come with JUCE) keep their own licences: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The VST3 SDK that comes with JUCE 8.0.18 (version 3.8.0) is under the MIT License, so there is no licence agreement with Steinberg to sign.
