# OpenAM-ATC1

*Unofficial software recreation of the Studio Electronics ATC-1; not made, endorsed, or supported by Studio Electronics.*

![OpenAM-ATC1 Expanded View](docs/screenshots/preview.png)

**OpenAM-ATC1** is a cross-platform JUCE 8 monophonic analog synthesizer plugin (**Windows VST3 + Standalone `.exe`**, **macOS Universal `arm64;x86_64` VST3 / AU / Standalone `.app`**, and **Linux VST3 / LV2 / Standalone**) modeling the **Black Classic Studio Electronics ATC-1 ("Analog Tone Chameleon")**, complete with **all 4 switchable Studio Electronics filter cartridges (`MINI`, `S.E.M.`, `303`, `2600`)**, **all 512 official `01.28.1998` factory presets pre-bundled**, an integrated **49-key Keyboard & Pitch/Mod Wheel deck**, and a **collapsible 71-parameter ATC-1-styled Full Parameter Editor**.

---

## Highlights

- **4 Switchable Circuit-Modeled Filter Cartridges** (clickless `<= 5 ms` live crossfade, 2x/4x oversampled ZDF/TPT nonlinear models):
  - **`MINI` (Slot A):** 24 dB/oct Minimoog transistor ladder (Moog 904A / Source topology) with classic resonance-dependent bass loss, asymmetric thermal saturation, and pitch-tracking pure sine self-oscillation above Resonance ~100.
  - **`S.E.M.` (Slot B):** 12 dB/oct Oberheim SEM OTA state-variable filter sitting cleanly at the threshold of self-oscillation. Defaults to **Low-Pass (`LP`)** with switchable **`LP / BP / HP / NOTCH`** (the 1996 external cartridge had a physical LP/HP switch; ATC-X exposed LP/BP).
  - **`303` (Slot C):** ~18 dB/oct Roland TB-303 unbuffered 4-stage diode ladder (`G0=2, k_osc=17.0`, Tim Stinchcombe `diode2` 2-pole `92/15.5 Hz` feedback-path HPF + `120 Hz` LF compensation) with pitch-tracking self-oscillation above ~100 and **`CC 119` 303 Accent Macro** (documented in the 1996 manual p. 16, default `0`).
  - **`2600` (Slot D):** 24 dB/oct ARP 2600 (`4072`/`4075` 4-pole differential OTA integrator lineage) with firmer diode feedback clipping, tighter mid-high presence and passband retention than `MINI`, vintage 4072 12 kHz ceiling bug corrected (opens cleanly past 20 kHz), and pitch-tracking self-oscillation above ~100.
- **Strict ATC-1 Voice Architecture** (honoring ATC-1 vs. ATC-X/SE-1X boundaries):
  - Two discrete analog VCOs (`OSC 1` & `OSC 2`) with simultaneously mixable Triangle, Sawtooth, and Variable-Width Pulse/Square (`PW 60 = 50%`), OSC 2 Fine Tune, Hard Sync, Free Run, and 3-state audio-rate **X-Mod (`OSC` / `VCF` / `O-F`)**.
  - Discrete analog mixer (`MIX 1`, `MIX 2`, White Noise, `EXT IN` sidechain/audio input + DAW-friendly `EXT IN GATE` hold toggle).
  - Three exponential ADSR envelopes (1 ms – 15 s) with ENV 1/3 Invert, per-envelope Velocity (`DYN% EA1/EA2/EA3`), and 14 ENV 3 modulation targets.
  - Two software LFOs (0.1–50 Hz, 6 waveforms, Key Sync, 12 targets) plus **LFO 2 MIDI Clock Sync** across 8 host-tempo beat divisions.
  - **Auto-Glide** strictly overriding standard Glide when interval != 0, Monophonic Single/Multi Trigger (`m.trig`), Low/Last/High Note Priority (`nord`), authentic dual-target **`BEND PAGE`** (`OSC` 0–12 ST + `VCF` cutoff bend), and bipolar assignable **Mod Wheel (`CC 1`)** + **Channel Aftertouch**.
  - `LM13600N` OTA VCA with shared 2nd-order `4.7 Hz` output AC-coupling HPF, calibrated to stay strictly `<= 0.0 dBFS` across all 512 factory presets.
- **Pre-Bundled Official 1998 Factory Presets + Runtime SysEx/SMF Import & Export:**
  - Embeds all **512 factory patches** (4 banks of 128: `Bank 1 MINI`, `Bank 2 SEM`, `Bank 3 303`, `Bank 4 2600`) from Studio Electronics' official `01.28.1998` archive (`studioelectronics.com`) with byte-for-byte lossless SysEx (`F0 00 00 4D ... F7`) round-trip preservation.
  - Runtime import of `.atc1`, `.syx`, `.mid` (SMF), and `.zip` archives plus native `.atc1` User Bank saving and authentic single/bank `.syx` export (with explicit notice whenever plugin-only extensions like SEM BP/HP/NOTCH or EXT IN GATE are active).
- **4-Deck Cohesive Hardware UI:**
  - **Deck 1:** Photo-measured 2U Black Classic ATC-1 faceplate with all 50 domed pastel membrane switches, central 3-character red 7-segment LED, and fluted plain-cap optical rotary encoder (`Hold EXIT/BANK` + encoder jumps banks; `Hold SAVE + EXIT/BANK` dumps the current bank; `Hold SAVE + WAVE 1/2` dumps the current patch).
  - **Deck 2:** Matching 1U visual 4-cartridge switcher bay inspired by Studio Electronics' 1U Filter Selector, with `SEM SVF MOD` toggle, `303 ACCENT (CC 119)` bar, and mini oscilloscope.
  - **Deck 3:** Integrated Keyboard Edition deck with studio-lit perspective-knurled **Spring-Return Pitch Bend** and **Latching Mod (`CC 1`)** wheels (ATC-1 red LED light-pipe bars + tapered scales), 49-key (`C2–C6`) synth-action keybed with vertical Y-axis velocity and off-keybed glissando release, and clean 25-key 1:1 QWERTY map (`Z..M`, `Q..I`, `Esc` panic).
  - **Deck 4:** Collapsible 100% ATC-1-styled Full Parameter Editor exposing all 71 parameters across 10 pastel-coded cards with live inspection strip (showing active/learned CCs), strict 1:1 JUCE automation gesture pairing, and unified Right-click / Alt-click menus (**`Lock Param`**, **`CC Assignment`** with Wiggle-to-Learn pre-seeded with all 35 native ATC-1 CCs, and **`Value`**).

---

## Measured, Documented, Estimated

OpenAM-ATC1 tags every synthesis model and SysEx mapping honestly by evidence tier (full dossiers in [docs/ENGINE.md](docs/ENGINE.md) and [docs/SYSEX.md](docs/SYSEX.md)):

### Measured / Verified
- **Factory Banks & SysEx Framing:** Verified across **1,037 official Studio Electronics patches** (`01.28.1998` 512-patch ATC-1 archive, `11.07.2002` 512-patch ATC-X archive, and 13 official single-patch dumps in `ATCX_BassAndBooty11.mid`): `8,202`-byte bank dumps (`F0 00 00 4D 02 00 00 00 00 ... F7`) and `74`-byte single-patch dumps (`F0 00 00 4D 02 00 00 00 01 ... F7`), zero checksum. Cross-checked against 6 unedited official `ATCeditor` patches (`#4, #8, #9, #11, #52, #70`) and 1996 manual named patches, verifying Note Priority (`0=LAST, 1=LOW`), LFO Key Sync (`bytes 3/7 bit 4`), unified 12-item LFO / 14-item ENV 3 / 16-item Mod Wheel & Aftertouch tables, `X-Mod` byte 53, and `SEM BP` byte 56. All 512 bundled factory patches + official single-patch vectors round-trip bit-for-bit verbatim. Official `ATCeditor` video confirms Studio Electronics shipped Bank 4 (`385-512`) without individual titles (`385 ARP .. 512 ARP`).
- **35 Native MIDI CCs:** Cross-verified against the 1996 ATC-1 Owner's Manual (printed p. 16, scan `p20.png`) and `ATC-1X` manual (`CC 54–63`, `70–74`, `84–88`, `102–111`, `114–117`, `119`).
- **2U Black Classic Geometry & Palette:** Measured from straight-on hardware photographs (`482.6 × 88.9 mm`, uniformly scaled with zero horizontal stretch, 6 white-bordered sections, 50 square domed pastel pads in 5 color blocks — confirming `volume` is blue like all 7 direct audio-path pads).
- **Audio Engine Metrics:** Verified via automated DSP test suite across all 512 factory presets × 4 cartridges × 3 sample rates (`44.1 / 48 / 96 kHz`, 6,144 isolated runs with `reset()` per patch): `0` NaNs/Infs, worst-case peak `<= 0.0 dBFS`, pitch-tracking self-oscillation on `MINI`/`303`/`2600` (`ratio ~2.00`), 100% VCF keytrack octave tracking (including `OctaveTranspose`), `SEM` threshold stability at `Res = 127` across `80 Hz – 20 kHz` (`44.1 / 48 / 96 kHz`), `< 5%` single-core CPU at 48 kHz, and fixed 4× polyphase half-band oversampling `<= 80 kHz` (2× above).

### Documented (Manual Specifications & Primary Vintage Schematics)
- Envelope time span (`1 ms – 15 s`), LFO rate span (`0.1 – 50 Hz`), LFO 2 8-division MIDI Clock Sync table (PPQ + `0xF8`), PW `10–90%` (`60 = 50%` square wave), constant-rate Glide + `5.7 ms` baseline lag, Auto-Glide overriding standard Glide whenever interval != 0, dual-target `BEND PAGE` (`OSC` 0–12 ST + `VCF`), 14 ENV 3 targets, 12 LFO targets, 16 Mod Wheel/Aftertouch targets, and front-panel multi-press cycles (`DYN -> EA1/EA2/EA3`, `DECAY/REL`, `Hold EXIT/BANK` bank jump, `Hold SAVE + EXIT/BANK` bank dump).
- Primary circuit/datasheet grounding: discrete matched TO-92 `MINI` transistor ladder, Roland TB-303 unbuffered diode ladder (`G0=2, k_osc=17.0`) + Tim Stinchcombe `diode2` `92/15.5 Hz` feedback HPF, Oberheim SEM-1A `CA3080` + silicon diode feedback limiting, ARP `4072`/`4075` differential OTA integrator with 12 kHz ceiling fix, and `LM13600N` OTA mixer/VCA stages.

### Estimated (Tagged `// estimate:` in Code — Awaiting Physical ATC-1 Bench Measurement)
Because Studio Electronics' proprietary ATC-1 cartridge and analog board schematics are unpublished, 14 hardware-specific trim constants are marked `// estimate:` in source (and unmeasured curve segments of `ExpAdsr`, `Atc1Lfo`, `GlideTime`, and LFO `Noise` are temporarily shaped using our calibrated SH-01A clone `OpenAM-01` until physical ATC-1 OS 2.3 bench captures are recorded):
- `dsp/Atc1Filters.h` (9): `MINI` intermediate resonance taper (`0.72`) and discrete pair mismatch/headroom (`2.4`); `SEM` feedback damping floor/exponent (`0.145`/`0.78`) and internal OTA headroom scaling (`1.65`); `303` resonance taper + `CC 119` Accent bite and diode soft clipping; `2600` `1.8 kHz` presence tilt, `4072`/`4075` resonance curve (`0.74`), and OTA/diode clipping drive.
- `dsp/Atc1Engine.cpp` (5): `LM13600N` OTA mixer gain curve, deterministic random-walk analog thermal drift (`+/-0.4` cent), `OSC 2 Fine Tune` span (`+/-1.5` semitones), pre-filter asymmetric mixer saturation past `100/127`, and `LM13600N` OTA VCA shaping + `0.94 * tanh` ceiling calibration.
- `sysex/Atc1Sysex.cpp`: `byte[44]` bits `2..5` (LFO 2 clock-sync encoding) remain inferred and preserved verbatim when unedited (legacy EEPROM clusters decode as `Free`); static factory EEPROM padding bytes (`59..62`) and trailing byte `63` are preserved bit-for-bit on round-trip.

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
To replace hardware wordmarks and filter model names with neutral circuit badges (`OpenAM-ATC1`, `24dB LADDER`, `12dB SVF`, `18dB DIODE`, `24dB OTA`):
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DOPENAM_ATC1_TRADEMARK_FREE=ON
```

---

## Credits & Licenses

- **Code:** Mozilla Public License 2.0 ([LICENSE](LICENSE)), Copyright (C) 2026 Alan Marcero.
- **Factory Presets:** Official `01.28.1998` Studio Electronics ATC-1 factory reset banks bundled unmodified from `studioelectronics.com` (SHA-256 checksums documented in [docs/SYSEX.md](docs/SYSEX.md)).
- **Embedded Fonts (SIL OFL 1.1):** Archivo Condensed/SemiCondensed Bold (`fonts/OFL-Archivo.txt`), Jost SemiBold (`fonts/OFL-Jost.txt`), and JetBrains Mono Medium (`fonts/OFL-JetBrainsMono.txt`).
