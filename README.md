# OpenAM-ATC1

*Clean-room quad-filter analog synthesizer plugin inspired by the classic 2U ATC-1 hardware architecture.*

![OpenAM-ATC1 Expanded View](docs/screenshots/preview.png)

[Install plugins with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins at alanmarcero.com/plugins](https://alanmarcero.com/plugins)

**OpenAM-ATC1** is a cross-platform JUCE 8 monophonic and 16-voice polyphonic/unison analog synthesizer plugin (**Windows VST3 / CLAP + Standalone `.exe`**, **macOS Universal `arm64;x86_64` VST3 / AU / CLAP / Standalone `.app`**, and **Linux VST3 / LV2 / CLAP / Standalone**) inspired by the **Black Classic ATC-1 ("Tone Chameleon")**, complete with **all 4 switchable filter cartridges (`MINI`, `S.E.M.`, `303`, `2600`)**, **16-voice Mono/Poly Analog Unison** (`Analog 60%`, `Analog Full`, `Classic`), **5 bundled read-only banks (640 presets: all 512 `01.28.1998` factory presets plus 128 in `Alan M Bank A`)**, an integrated **49-key Keyboard & Pitch/Mod Wheel deck**, and a **collapsible 77-parameter Full Parameter Editor**.

---

## Highlights

- **4 Switchable Circuit-Modeled Filter Cartridges** (clickless `<= 5 ms` live crossfade, 2x/4x oversampled ZDF/TPT nonlinear models):
  - **`MINI` (Slot A):** 24 dB/oct Model D transistor ladder (2001 ATC-1 PCB uses 3 discrete TO-92 pairs + a `CA3046`-style array for top/bottom pairs) with `1:1` `2*V_T` stages, in-loop `15.39 Hz` `C5/C1` HPF and `4*V_T` Darlington output stage, classic resonance-dependent bass loss, and pitch-tracking pure sine self-oscillation near Resonance ~100.
  - **`S.E.M.` (Slot B):** 12 dB/oct SEM OTA state-variable filter sitting cleanly at the threshold of self-oscillation. Defaults to **Low-Pass (`LP`)** with switchable **`LP / BP / HP / NOTCH`** (the 1996 external cartridge had a physical LP/HP switch; ATC-X exposed LP/BP).
  - **`303` (Slot C):** 24 dB/oct (~18 dB/oct knee) TB-303 unbuffered 4-pole diode ladder (`alpha_1 = 11/6`, `k_osc = 17.019`, differential-rung `2*V_T` stages, forward in-loop `92.0 Hz` HPF + `Q21` `tanh` + `3.18 Hz` HPF, and full Tim Stinchcombe `diode2` feedback coupling) with HF-only pitch-tracking self-oscillation above Resonance ~116 and **`CC 119` 303 Accent Macro** (decay clamp toward ~200 ms + resonance-scaled "wow" accumulation; documented in the 1996 manual p. 16, default `0`).
  - **`2600` (Slot D):** 24 dB/oct 2600 `4072` filter (`LM3900N` quad Norton amps + 6 matched `2N5087` PNP pairs + `LM1458` `Z2B`; `4075` was a legacy misnomer) with `Q9/Q10` input limiting, `Z2B` soft-rail clipping, shared-`Q17` common-mode modulation, `R2/R7/R12/R17 = 4.7K -> 2.2K` 12 kHz ceiling fix (opens cleanly past 20 kHz), and pitch-tracking self-oscillation above Resonance ~113.
- **16-Voice Mono & Poly Analog Unison (`openam_unison`):**
  - Preserves bit-accurate 1-voice monophonic ATC-1 behavior when `UNISON` and `POLY` are off, while expanding up to **16 voice cards** (`2..16` stacked unison voices in Mono or Poly mode, or 16-voice polyphony).
  - Defaults to **Analog (60% Detune)** (`model = 1`, with **Analog Full** and **Classic** selectable via the front-panel `[ANALOG]` button or right-click `Model / Body / Vintage` popup menu): free-running VCOs advancing across idle time, attack phase screening (`chooseSlotsPhasors`), fundamental/sub-fundamental center lock (`Focus` + `Body::processSplit` so stereo spread never lopsides 2-voice bass), per-card thermal wander and component trims, equal-power stereo pan (`±0.7071` on 2-voice stacks, `mean(pan^2) = 0.500`), and `SumStage` bus saturation.
- **ATC-1 Voice Architecture** (honoring ATC-1 vs. ATC-X boundaries):
  - Two discrete analog VCOs (`OSC 1` & `OSC 2`) with simultaneously mixable Triangle, Sawtooth, and Variable-Width Pulse/Square (`PW 60 = 50%`), OSC 2 Fine Tune, Hard Sync, Free Run, and 3-state audio-rate **X-Mod (`OSC` / `VCF` / `O-F`)**.
  - Discrete analog mixer (`MIX 1`, `MIX 2`, White Noise, `EXT IN` sidechain/audio input + DAW-friendly `EXT IN GATE` hold toggle).
  - Three exponential ADSR envelopes (1 ms – 15 s) with ENV 1/3 Invert, per-envelope Velocity (`DYN% EA1/EA2/EA3`), and 14 ENV 3 modulation targets.
  - Two software LFOs (0.1–50 Hz, 6 waveforms, Key Sync, 12 targets) plus **LFO 2 MIDI Clock Sync** across 8 host-tempo beat divisions.
  - **Auto-Glide** strictly overriding standard Glide when interval != 0, Single/Multi Trigger (`m.trig`), Low/Last/High Note Priority, authentic dual-target **`BEND PAGE`** (`OSC` 0–12 ST + `VCF` cutoff bend), and bipolar assignable **Mod Wheel (`CC 1`)** + **Channel Aftertouch**.
  - `LM13600N` OTA VCA with 2nd-order `4.7 Hz` output AC-coupling HPF, calibrated to stay strictly `<= 0.0 dBFS` across all 640 bundled presets.
- **Pre-Bundled Preset Banks (5 Banks / 640 Slots) + Runtime SysEx/SMF Import & Export:**
  - Embeds all **512 factory patches** (4 banks of 128: `Bank 2 MINI`, `Bank 3 SEM`, `Bank 4 303`, `Bank 5 2600`) from the `01.28.1998` factory archive with byte-for-byte lossless SysEx (`F0 00 00 4D ... F7`) round-trip preservation.
  - Embeds **`Alan M Bank A`** (`Bank 1`, loaded on startup; 128 monophonic patches: 100 Phatty Rev1 + 25 SH-01A + 3 JP-08) with per-patch filter cartridge selection (`76` `MINI`, `27` `S.E.M.`, `25` `303`) and titles from `presets/Alan_M_ATC1_Bank_A_names.txt` (see [presets/README.md](presets/README.md)).
  - Runtime import of `.atc1`, `.syx`, `.mid` (SMF), and `.zip` archives plus native `.atc1` User Bank saving and authentic single/bank `.syx` export (with explicit notice whenever plugin-only extensions like SEM BP/HP/NOTCH, EXT IN GATE, or Unison/Poly are active).
- **4-Deck Cohesive Hardware UI:**
  - **Deck 1:** Photo-measured 2U Black Classic ATC-1 faceplate with all 50 domed pastel membrane switches, central 3-character red 7-segment LED, and fluted plain-cap optical rotary encoder (`Hold EXIT/BANK` + encoder jumps banks; `Hold SAVE + EXIT/BANK` dumps the current bank; `Hold SAVE + WAVE 1/2` dumps the current patch).
  - **Deck 2:** Matching 1U visual 4-cartridge switcher bay (`MINI`, `S.E.M.`, `303`, `2600`) with mini oscilloscope, `SVF MOD` toggle, and `303 ACCENT` bar alongside the dedicated **16-Voice Analog `UNISON` Hardware Section** (`[UNISON]`, `[POLY]`, `[ANALOG]`, `VOICES`, `DETUNE`, `SPREAD`).
  - **Deck 3:** Integrated Keyboard Edition deck with studio-lit perspective-knurled **Spring-Return Pitch Bend** and **Latching Mod (`CC 1`)** wheels (ATC-1 red LED light-pipe bars + tapered scales), 49-key (`C2–C6`) synth-action keybed with vertical Y-axis velocity and off-keybed glissando release, and clean 25-key 1:1 QWERTY map (`Z..M`, `Q..I`, `Esc` panic).
  - **Deck 4:** Collapsible ATC-1-styled Full Parameter Editor exposing all 77 parameters across 11 pastel-coded cards with live inspection strip (showing active/learned CCs), strict 1:1 JUCE automation gesture pairing, and unified Right-click / Alt-click menus (**`Lock Param`**, **`CC Assignment`** with Wiggle-to-Learn pre-seeded with all 35 native ATC-1 CCs, and **`Value`**).

---

## Measured, Documented, Estimated

OpenAM-ATC1 tags every synthesis model and SysEx mapping honestly by evidence tier (full dossiers in [docs/ENGINE.md](docs/ENGINE.md) and [docs/SYSEX.md](docs/SYSEX.md)):

### Measured / Verified
- **Factory Banks & SysEx Framing:** Verified across **1,037 hardware patches** (`01.28.1998` 512-patch ATC-1 archive, `11.07.2002` 512-patch ATC-X archive, and 13 single-patch dumps in `ATCX_BassAndBooty11.mid`): `8,202`-byte bank dumps (`F0 00 00 4D 02 00 00 00 00 ... F7`) and `74`-byte single-patch dumps (`F0 00 00 4D 02 00 00 00 01 ... F7`), zero checksum. Cross-checked against 6 unedited `ATCeditor` patches (`#4, #8, #9, #11, #52, #70`) and 1996 manual named patches, verifying Note Priority (`0=LAST, 1=LOW`), LFO Key Sync (`bytes 3/7 bit 4`), unified 12-item LFO / 14-item ENV 3 / 16-item Mod Wheel & Aftertouch tables, `X-Mod` byte 53, and `SEM BP` byte 56. All 512 bundled factory patches + single-patch vectors round-trip bit-for-bit verbatim.
- **35 Native MIDI CCs:** Cross-verified against the 1996 ATC-1 Owner's Manual (printed p. 16, scan `p20.png`) and `ATC-1X` manual (`CC 54–63`, `70–74`, `84–88`, `102–111`, `114–117`, `119`).
- **2U Black Classic Geometry & Palette:** Measured from straight-on hardware photographs (`482.6 × 88.9 mm`, uniformly scaled with zero horizontal stretch, 6 white-bordered sections, 50 square domed pastel pads in 5 color blocks — confirming `volume` is blue like all 7 direct audio-path pads).
- **Audio Engine Metrics:** Verified via automated DSP test suite across all 640 bundled presets × 3 sample rates (`44.1 / 48 / 96 kHz`): `0` NaNs/Infs, worst-case peak `<= 0.0 dBFS`, pitch-tracking self-oscillation on `MINI`/`303`/`2600` (`ratio ~2.00`), 100% VCF keytrack octave tracking (including `OctaveTranspose`), `SEM` threshold stability at `Res = 127` across `80 Hz – 20 kHz` (`44.1 / 48 / 96 kHz`), multi-voice Analog Unison fundamental stability (`dipDb > -5.5 dB`) and stereo separation, `< 5%` single-core mono CPU at 48 kHz, and fixed 4× polyphase half-band oversampling `<= 80 kHz` (2× above).

### Documented (Manual Specifications & Primary Vintage Schematics)
- Envelope time span (`1 ms – 15 s`), LFO rate span (`0.1 – 50 Hz`), LFO 2 8-division MIDI Clock Sync table (PPQ + `0xF8`), PW `10–90%` (`60 = 50%` square wave), constant-rate Glide + `5.7 ms` baseline lag, Auto-Glide overriding standard Glide whenever interval != 0, dual-target `BEND PAGE` (`OSC` 0–12 ST + `VCF`), 14 ENV 3 targets, 12 LFO targets, 16 Mod Wheel/Aftertouch targets, and front-panel multi-press cycles (`DYN -> EA1/EA2/EA3`, `DECAY/REL`, `Hold EXIT/BANK` bank jump, `Hold SAVE + EXIT/BANK` bank dump).
- Primary circuit/datasheet grounding: Model D `MINI` transistor ladder (2001 ATC-1 PCB: 3 discrete TO-92 pairs + `CA3046`-style array, `15.39 Hz` `C5/C1` HPF, `4*V_T` Darlington stage), TB-303 unbuffered 4-pole diode ladder (`alpha_1 = 11/6`, `k_osc = 17.019`, confirmed `C25/C27`) + full Tim Stinchcombe `diode2` forward/feedback coupling, SEM-1A + OB-X hybrid `CA3080` + additive `D11/D12` `1N4148` diode branch + `14.70 Hz` `C22` HPF, 2600 `4072` `LM3900N` / `2N5087` PNP diff-pair cascade (`Q9/Q10`, `Z2B`, `Q17`, `4.7K -> 2.2K` 12 kHz ceiling fix), and `LM13600N` OTA mixer/VCA stages.

### Estimated (Tagged `// estimate:` in Code — Awaiting Physical ATC-1 Bench Measurement)
Because proprietary ATC-1 cartridge and analog board schematics are unpublished, 19 hardware-specific trim constants are marked `// estimate:` in source (and unmeasured curve segments of `ExpAdsr`, `Atc1Lfo`, `GlideTime`, and LFO `Noise` are shaped using our calibrated SH-01A clone `OpenAM-01` until physical ATC-1 OS 2.3 bench captures are recorded):
- `dsp/Atc1Filters.h` (10): `MINI` resonance taper (`0.72` / `4.92`) and `R24/R20` Darlington DC offset (`0.12`); `SEM` damping floor/exponent (`0.08` / `0.78`) and `1.22x` `OB-X` input scaling; `303` `1:1` `w_osc` cutoff offset (pending `VR16` capture), resonance taper (`1.45` / `23.0`) + `CC 119` resonant bite, Block 5 retention, and input scaling; `2600` `4072` resonance curve (`1.45` / `4.40`) and input scaling.
- `dsp/Atc1Engine.cpp` (9): `LM13600N` OTA mixer gain curve, `CC 119` `303` Accent decay clamp / leaky-capacitor "wow" RC timing (decay, charge) and cutoff lift (4), deterministic random-walk analog thermal drift (`+/-0.4` cent), `OSC 2 Fine Tune` span (`+/-1.5` semitones), oversampled pre-filter asymmetric mixer saturation (headroom `2.8`), and oversampled `LM13600N` OTA VCA shaping + `0.94 * tanh` ceiling calibration.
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

### Optional Neutral Circuit Badge Build
To replace filter model labels with neutral circuit badges (`OpenAM-ATC1`, `24dB LADDER`, `12dB SVF`, `24dB DIODE`, `24dB 4-POLE`):
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DOPENAM_ATC1_TRADEMARK_FREE=ON
```

---

## Credits & Licenses

- **Code:** Mozilla Public License 2.0 ([LICENSE](LICENSE)), Copyright (C) 2026 Alan Marcero.
- **Factory Presets:** `01.28.1998` ATC-1 factory reset banks bundled unmodified (SHA-256 checksums documented in [presets/README.md](presets/README.md) and [docs/SYSEX.md](docs/SYSEX.md)).
- **Alan M Bank A:** 128 monophonic patches by Alan Marcero, bundled alongside the repository under MPL-2.0 (see [presets/README.md](presets/README.md)).
- **Embedded Fonts (SIL OFL 1.1):** Archivo Condensed/SemiCondensed Bold (`fonts/OFL-Archivo.txt`), Jost SemiBold (`fonts/OFL-Jost.txt`), and JetBrains Mono Medium (`fonts/OFL-JetBrainsMono.txt`).
