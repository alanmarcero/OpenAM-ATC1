# OpenAM-ATC1

*Unofficial software recreation of the Studio Electronics ATC-1; not made, endorsed, or supported by Studio Electronics.*

![OpenAM-ATC1 Expanded View](docs/screenshots/preview.png)

**OpenAM-ATC1** is a cross-platform JUCE 8 monophonic analog synthesizer plugin (**Windows VST3 + Standalone `.exe`**, **macOS Universal `arm64;x86_64` VST3 / AU / Standalone `.app`**, and **Linux VST3 / LV2 / Standalone**) modeling the **Black Classic Studio Electronics ATC-1 ("Analog Tone Chameleon")**, complete with **all 4 switchable Studio Electronics filter cartridges (`MINI`, `S.E.M.`, `303`, `2600`)**, **all 512 official `01.28.1998` factory presets pre-bundled**, an integrated **49-key Keyboard & Pitch/Mod Wheel deck**, and a **collapsible 71-parameter ATC-1-styled Full Parameter Editor**.

---

## Highlights

- **4 Switchable Circuit-Modeled Filter Cartridges** (clickless `<= 5 ms` live crossfade, 2x/4x oversampled ZDF/TPT nonlinear models):
  - **`MINI` (Slot A):** 24 dB/oct Minimoog transistor ladder (Moog 904A / Source topology) with classic resonance-dependent bass loss, asymmetric thermal saturation, and pitch-tracking pure sine self-oscillation above Resonance ~100.
  - **`S.E.M.` (Slot B):** 12 dB/oct Oberheim SEM OTA state-variable filter sitting cleanly at the threshold of self-oscillation. Defaults to stock 1996 ATC-1 **Low-Pass (`LP`)** so all factory presets match original hardware, with switchable **`LP / BP / HP / NOTCH`** cleanly labeled as the documented SEM SVF mod extension.
  - **`303` (Slot C):** ~18 dB/oct Roland TB-303 asymmetric diode ladder (1-octave input pole shift producing signature resonant frequency squelch) with pitch-tracking self-oscillation above ~100 and **`CC 119` 303 Accent Macro** driving sweep boost, resonant bite, and VCA punch.
  - **`2600` (Slot D):** 24 dB/oct ARP 2600 (4012/4072/4075 lineage) resonator with firmer OTA feedback clipping, tighter mid-high presence and passband retention than `MINI`, vintage 4072 12 kHz ceiling bug corrected (opens cleanly past 20 kHz), and pitch-tracking self-oscillation above ~100.
- **Strict ATC-1 Voice Architecture** (honoring ATC-1 vs. ATC-X/SE-1X boundaries):
  - Two discrete analog VCOs (`OSC 1` & `OSC 2`) with simultaneously mixable Triangle, Sawtooth, and Variable-Width Pulse/Square (`PW 60 = 50%`), OSC 2 Fine Tune, Hard Sync, Free Run, and 3-state audio-rate **X-Mod (`OSC` / `VCF` / `O-F`)**.
  - Discrete analog mixer (`MIX 1`, `MIX 2`, White Noise, `EXT IN` sidechain/audio input + DAW-friendly `EXT IN GATE` hold toggle).
  - Three exponential ADSR envelopes (1 ms – 15 s) with ENV 1/3 Invert, per-envelope Velocity (`DYN% EA1/EA2/EA3`), and 14 ENV 3 modulation targets.
  - Two software LFOs (0.1–50 Hz, 6 waveforms, Key Sync, 12 targets) plus **LFO 2 MIDI Clock Sync** across 8 host-tempo beat divisions.
  - **Auto-Glide** strictly overriding standard Glide when interval != 0, Monophonic Single/Multi Trigger (`m.trig`), Low/Last/High Note Priority (`nord`), authentic dual-target **`BEND PAGE`** (`OSC` 0–12 ST + `VCF` cutoff bend), and bipolar assignable **Mod Wheel (`CC 1`)** + **Channel Aftertouch**.
  - Moog Source-style transistor-array VCA calibrated to stay strictly `<= 0.0 dBFS` across all 512 factory presets.
- **Pre-Bundled Official 1998 Factory Presets + Runtime SysEx/SMF Import & Export:**
  - Embeds all **512 factory patches** (4 banks of 128: `Bank 1 MINI`, `Bank 2 SEM`, `Bank 3 303`, `Bank 4 2600`) from Studio Electronics' official `01.28.1998` archive (`studioelectronics.com`) with byte-for-byte lossless SysEx (`F0 00 00 4D ... F7`) round-trip preservation.
  - Runtime import of `.atc1`, `.syx`, `.mid` (SMF), and `.zip` archives plus native `.atc1` User Bank saving and authentic single/bank `.syx` export (with explicit notice whenever plugin-only extensions like SEM BP/HP/NOTCH or EXT IN GATE are active).
- **4-Deck Cohesive Hardware UI:**
  - **Deck 1:** Photo-measured 2U Black Classic ATC-1 faceplate with all 50 domed pastel membrane switches, central 3-character red 7-segment LED, and fluted `"Se"` optical rotary encoder (`Hold EXIT/BANK` + encoder jumps +/-128 banks).
  - **Deck 2:** Matching 1U visual 4-cartridge switcher bay inspired by Studio Electronics' 1U Filter Selector, with `SEM SVF MOD` toggle, `303 ACCENT (CC 119)` bar, and mini oscilloscope.
  - **Deck 3:** Integrated Keyboard Edition deck with studio-lit perspective-knurled **Spring-Return Pitch Bend** and **Latching Mod (`CC 1`)** wheels (ATC-1 red LED light-pipe bars + tapered scales), 49-key (`C2–C6`) synth-action keybed with vertical Y-axis velocity and off-keybed glissando release, and clean 25-key 1:1 QWERTY map (`Z..M`, `Q..I`, `Esc` panic).
  - **Deck 4:** Collapsible 100% ATC-1-styled Full Parameter Editor exposing all 71 parameters across 10 pastel-coded cards with live inspection strip, strict 1:1 JUCE automation gesture pairing, and unified Right-click / Alt-click menus (**`Lock Param`**, **`CC Assignment`** with Wiggle-to-Learn pre-seeded with all 34 native ATC-1 CCs, and **`Value`**).

---

## Measured, Documented, Estimated

OpenAM-ATC1 tags every synthesis model and SysEx mapping honestly by evidence tier (full dossiers in [docs/ENGINE.md](docs/ENGINE.md) and [docs/SYSEX.md](docs/SYSEX.md)):

### Measured / Verified
- **Factory Banks & SysEx Framing:** Verified directly from Studio Electronics' official `01.28.1998` factory archive (`8,202`-byte bank dumps, extended manufacturer ID `00 00 4D`, model `02`, `128 × 64`-byte 7-bit records, zero checksum). Every byte/bit field was cross-checked against two independent official Studio Electronics editor screenshots (`ATCeditor-Classic.png` Patch #7 `"Black Bubble"`, `ATCeditor-QFS.png` Patch #52) and 1996 manual named patches. All 512 bundled factory patches round-trip bit-for-bit verbatim.
- **34 Native MIDI CCs:** Cross-verified against the 1996 ATC-1 Owner's Manual (p. 20) and `pencilresearch/midi` `Studio Electronics/ATC-1.csv` (`CC 54–63`, `70–73`, `84–88`, `102–111`, `114–117`, `119`).
- **2U Black Classic Geometry & Palette:** Measured from straight-on hardware photographs (`482.6 × 88.9 mm`, 6 white-bordered sections, 50 square domed pastel pads in 5 color blocks — confirming `volume` is blue like all 7 direct audio-path pads).
- **Audio Engine Metrics:** Verified via automated DSP test suite across all 512 factory presets × 4 cartridges × 3 sample rates (`44.1 / 48 / 96 kHz`): `0` NaNs/Infs, worst-case peak `-2.76 dBFS`, `490/512` audible, pitch-tracking self-oscillation ratios `2.000` (`MINI`), `2.009` (`303`), `1.991` (`2600`), 100% VCF keytrack octave ratio `2.018`, `SEM` threshold `0.000000` RMS at Res 127, and `~3.4%` single-core CPU at 48 kHz (constant 4x oversampling `<= 50 kHz`).

### Documented (Manual Specifications)
- Envelope time span (`1 ms – 15 s`), LFO rate span (`0.1 – 50 Hz`), LFO 2 8-division MIDI Clock Sync table, PW `60 = 50%` square wave, Auto-Glide overriding standard Glide whenever interval != 0, dual-target `BEND PAGE` (`OSC` 0–12 ST + `VCF`), 14 ENV 3 targets, 12 LFO targets, 16 Mod Wheel/Aftertouch targets, and front-panel multi-press cycles (`DYN -> EA1/EA2/EA3`, `DECAY/REL`, `Hold EXIT/BANK` bank jump).

### Estimated (Tagged `// estimate:` in Code — Awaiting Physical ATC-1 Bench Measurement)
Because Studio Electronics' proprietary ATC-1 cartridge and analog board schematics are unpublished, the following circuit parameters are modeled from primary vintage schematics + manual specifications and marked `// estimate:` in source:
- `dsp/Atc1Filters.h`: `MINI` resonance taper and CA3046 emitter-mismatch bias (`0.028`); `SEM` CA3080 OTA feedback damping floor (`0.145`) and soft saturation headroom (`1.65`); `303` 18 Hz input coupling cap, diode-ladder resonance taper + `CC 119` Accent bite, and asymmetric diode bias (`-0.055`); `2600` 1.8 kHz presence tilt, 4012/4072 resonance taper, and firmer OTA feedback clipping (`1.18`).
- `dsp/Atc1Engine.cpp`: Audio-taper mixer gain law (`x^2 * 0.85`), deterministic thermal drift (`+/-0.4` cent), pre-filter asymmetric mixer overdrive past 100/127, and transistor-array VCA punch shaping + `0.94 * tanh` headroom ceiling.
- `sysex/Atc1Sysex.cpp`: Single-patch SysEx command header (`F0 00 00 4D 02 01 ... F7`) and unused/reserved bytes (`54, 56..63`) are preserved verbatim on round-trip; full Bank 4 (`2600`) individual patch titles were not printed in the 1996 manual (`p24..p26` covers Banks 1–3 only) and are labeled honestly as `2600 Patch #385..#512`.

---

## Building from Source

### Prerequisites
- CMake `>= 3.22`, C++17 compiler (AppleClang / MSVC / Clang-CL / GCC)
- JUCE `8.0.9` (fetched automatically via CMake `FetchContent`, or pass `-DOPENAMATC1_JUCE_DIR=/path/to/JUCE`)

### macOS (Universal `arm64;x86_64` VST3 / AU / Standalone)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```
Fast Apple Silicon local dev build: pass `-DCMAKE_OSX_ARCHITECTURES=arm64`.

### Windows (VST3 + Standalone `.exe`)
With MSVC (Visual Studio Build Tools):
```powershell
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```
Without Visual Studio IDE (LLVM `clang-cl` + `%USERPROFILE%\.xwin` + Ninja):
```powershell
.\build.ps1
# Pure C++17 tests only:
.\build.ps1 -TestsOnly
```

### Linux (VST3 / LV2 / Standalone)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

### Optional Trademark-Free Build
To replace hardware wordmarks and filter model names with neutral circuit badges (`OpenAM-ATC1`, `24dB LADDER`, `12dB SVF`, `18dB DIODE`, `24dB ARP`):
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DOPENAM_ATC1_TRADEMARK_FREE=ON
```

---

## Credits & Licenses

- **Code:** Mozilla Public License 2.0 ([LICENSE](LICENSE)), Copyright (C) 2026 Alan Marcero.
- **Factory Presets:** Official `01.28.1998` Studio Electronics ATC-1 factory reset banks bundled unmodified from `studioelectronics.com` (SHA-256 checksums documented in [docs/SYSEX.md](docs/SYSEX.md)).
- **Embedded Fonts (SIL OFL 1.1):** Archivo Condensed/SemiCondensed Bold (`fonts/OFL-Archivo.txt`), Jost SemiBold (`fonts/OFL-Jost.txt`), and JetBrains Mono Medium (`fonts/OFL-JetBrainsMono.txt`).
