# OpenAM-ATC1 Synthesis & Filter Cartridge Engineering Dossier

Every synthesis parameter and analog circuit behavior below is tagged with its primary source and evidence tier:
- **`Measured`**: Directly verified against primary hardware data (`Atc1Patches1-28-98.mid` distributions, verified golden test vectors, or quantitative DSP tests).
- **`Documented`**: Stated directly in the official July 5, 1996 Studio Electronics ATC-1 Instruction Manual (`[MAN96]`), Studio Electronics ATC-X User Manual (`[MANX]`), `pencilresearch/midi/Studio Electronics/ATC-1.csv` (`[CC]`), or primary vintage filter circuit schematics (Moog 904A/Minimoog, Oberheim SEM, Roland TB-303, ARP 4012/4072).
- **`Estimated`**: Circuit modeling parameter chosen where Studio Electronics' proprietary ATC-1 cartridge PCB schematics are unpublished. Every estimate in C++ code is tagged with `// estimate:`.

## 1. Strict ATC-1 vs. ATC-X / SE-1X Scope Boundary

- **`Documented`** (`[MAN96]`, `ATCeditor-user-manual-v1.0.pdf` p. 18): The original Black Classic ATC-1 has **2 discrete VCOs**, **White Noise**, **External Audio Input**, **1 active interchangeable filter cartridge** (selected from the 4 official Studio Electronics cartridges `MINI`, `SEM`, `303`, `2600`), **Moog Source-style VCA**, **3 exponential ADSR envelopes**, and **2 software LFOs**.
- Strictly excluded (belong to later ATC-X / ATC-Xi / SE-1X models): built-in Distortion (`noise/dist`), hardware Ring Modulator (`x amnt/rmod`), OSC 1 pure Sine wave, 3rd VCO, 4th ENV, 3rd LFO, and non-ATC-1 Omega/CODE/DIY filters (CS-80, Prophet, Jupiter, SH-101, MS-20, Wasp, Polivoks).

## 2. Two Discrete Analog VCOs (`OSC 1` & `OSC 2`)

- **Waveforms (`Documented`, `[MAN96]` p. 6):** Triangle, Sawtooth, and Variable-Width Pulse/Square are continuously generated and **independently toggleable / simultaneously mixable** on both VCOs (`CC 55–57`, `CC 60–62`). True 50% square wave sits at `PW = 60` (`Documented`, `[MAN96]` p. 6; `Measured` in `V1`/`V2`).
- **Anti-aliasing (`Estimated`):** PolyBLEP sawtooth and pulse edges with integrated PolyBLAMP triangle corners, ensuring clean highs across `44.1 / 48 / 96 kHz` with minimal aliasing even under hard sync and audio-rate X-Mod.
- **Pitch & Tuning (`Documented`, `[MAN96]` p. 6–7):**
  - `OSC 1 Freq` (`CC 54`): semitone coarse tuning (`0..63` semitones, multiples of 12 = octaves).
  - `OSC 2 Freq` (`CC 59`): semitone coarse tuning (`0..63`) + `OSC 2 Fine Tune` (`-64..+63`, roughly ±1 semitone `Estimated`).
  - `OSC 2 Mode` (`0..3`, `Documented` p. 7): `0` = normal, `1` = hard-synced to OSC 1 (OSC 1 wrap resets OSC 2 phase with fractional subsample correction), `2` = no keyboard CV (free run at fixed reference pitch), `3` = free run + hard-synced to OSC 1.
  - Analog warmth (`Estimated`): subtle deterministic slow thermal drift (`±0.4` cents per VCO, seeded deterministically per instance) matching `[MAN96]`'s description of organic pitch/timbre drift.
- **Audio-Rate X-Mod (`Documented`, `[MAN96]` p. 12):** OSC 2's raw mixed audio output modulates the selected target (`OFF`, `OSC` = OSC 1 frequency, `VCF` = filter cutoff frequency, `O-F` = both simultaneously) scaled by `X-Mod Amount` (`0..127`), producing authentic audio-rate FM sidebands and clangorous/metallic timbres.

## 3. Discrete Analog Mixer & External Audio Input

- **Channels (`Documented`, `[MAN96]` p. 7, 4):** `MIX 1` (`CC 102`), `MIX 2` (`CC 103`), `White Noise` (`CC 104`), plus pre-filter `EXT IN` (routed from DAW audio input / sidechain bus).
- **Overdrive (`Documented`, `[MAN96]` p. 7 + IEC 60393 Type A audio-taper `x^2`; `Estimated` clip knee):** The manual explicitly notes *"As the level is increased beyond 100 some harmonic distortion may occur; which is quite normal."* Each channel follows a standard IEC Type A `x^2` audio-taper law normalized at `100/127`, feeding a subtle asymmetric discrete-transistor soft saturation stage past `100/127` before entering the filter cartridge (`// estimate:` on exact asymmetric saturation threshold).
- **DAW Extension — `EXT IN THRU / GATE` (`Documented` hardware requirement + plugin utility):** Hardware `EXT IN` passes through the VCF and VCA, requiring a held note/gate to open the VCA (`[MAN96]` p. 4). OpenAM-ATC1 adds an explicit `EXT IN GATE` toggle (default `OFF` = stock hardware behavior; `ON` holds the VCA open so DAW users can process external audio through all 4 filter cartridges without holding MIDI notes).

## 4. All 4 Official Studio Electronics Filter Cartridges (`FilterCartridgeBank`)

Studio Electronics' internal cartridge PCB schematics are proprietary (`Estimated` circuit tolerances noted in code). Each cartridge is modeled from its primary vintage circuit topology at fixed **4x oversampling (`<= 50 kHz`) / 2x oversampling (`> 50 kHz`)** using implicit Zero-Delay Feedback (TPT/trapezoidal) integrators with averaged decimation, and clickless **`4 ms` linear crossfading** when switching cartridges live.

### 4.1 `MINI` — Minimoog 24 dB/oct Transistor Ladder (`MiniLadderCartridge`)
- **Primary topology (`Documented`, Moog 904A / RCA `CA3046` datasheet):** Bob Moog 4-pole matched transistor ladder (`2*V_T = 51.7 mV` thermal pair voltage at 25°C; `CA3046` differential `|V_IO| <= 5 mV` max / `1.45 mV` typ ladder mismatch -> `0.028` normalized 2nd-harmonic asymmetry), solved via 3-iteration closed-form sparse 4x4 Newton-Raphson TPT solver (following `OpenAM-Pulse/dsp/MoogLadderFilter.h`).
- **Behavior (`Documented`, `[MAN96]` p. 8):** Classic resonance-dependent bass attenuation, asymmetric `2*V_T` thermal `tanh` saturation, and **pure pitch-tracking sine self-oscillation above Resonance ~100** (`k > 4.0`). Only the intermediate ATC-1 resonance curve exponent (`0.72`) between `0..99` remains `// estimate:`.

### 4.2 `SEM` — Oberheim SEM 12 dB/oct OTA State-Variable Filter (`SemSvfCartridge`)
- **Primary topology (`Documented`, Oberheim SEM-1A schematic / `CA3080` datasheet):** Tom Oberheim SEM 2-pole `CA3080` OTA State-Variable Filter (`12 dB/oct` low-pass/high-pass, `6 dB/oct` band-pass/notch), solved via nonlinear ZDF TPT SVF with `CA3080` differential-input soft saturation and back-to-back silicon diode (`~0.6 V` forward conduction) feedback limiting in the bandpass path.
- **Resonance threshold (`Documented`, `[MAN96]` p. 8):** *"The S.E.M., due to its original design, is, sadly, only at the threshold."* Feedback damping `k` is softly limited by OTA diode-style compression so resonance reaches intense singing vocal emphasis right at the threshold (`Q_eff` capped just below runaway self-oscillation). Exact ATC-1 internal bus headroom (`1.65`) and damping floor/exponent (`0.145`/`0.78`) remain `// estimate:`.
- **Mode switch nuance (`Documented`):** Stock 1996 ATC-1 `S.E.M.` cartridges shipped wired as **12 dB/oct Low-Pass only**; aftermarket toggle mods and later ATC-X (`SysEx byte 56 == 1` for `BP`) / Omega units exposed `BP / HP / NOTCH`. Defaults strictly to **`LP`** so all 512 original 1998 factory presets play identically to stock hardware, with **`LP / BP / HP / NOTCH`** cleanly labeled as the SEM SVF extension.

### 4.3 `303` — Roland TB-303 ~18 dB/oct Diode Ladder (`Tb303DiodeCartridge`)
- **Primary topology (`Documented`, Roland TB-303 Service Manual & Tim Stinchcombe analysis):** Roland TB-303 4-stage asymmetric transistor-diode ladder using the **exact schematic capacitor ratio `C19 / C18 = 0.033 uF / 0.018 uF = 11/6` (`g0 = 1.8333*g`)** relative to stages `C19/C24/C26 = 0.033 uF`, yielding exact linear self-oscillation threshold `k_osc = 4.2486` at `w_osc = 1.1597 * w0`, the famous ~18 dB/oct transition slope, and **Tim Stinchcombe's documented ~8 Hz AC coupling-network high-pass corner**. Solved via 3-iteration closed-form sparse Newton-Raphson diode-ladder ZDF solver.
- **Resonance & `CC 119` Accent Macro (`Documented`, `[MAN96]` p. 8, 16; `[CC]`):** Self-oscillates cleanly above Resonance ~100 (`k > 4.2486`). **`CC 119` (`303 Accent Macro`)** drives accented cutoff sweep boost, heightened resonant bite/squelch, and snappier VCA transient punch (modulated dynamically when `303` is active and scaled smoothly so non-303 cartridges remain unaffected). Exact ATC-1 intermediate taper/accent weighting and diode bias (`-0.055`) remain `// estimate:`.

### 4.4 `2600` — ARP 2600 24 dB/oct 4012/4072/4075 Filter (`Arp2600Cartridge`)
- **Primary topology (`Documented`, ARP 4012/4072/4075 service docs):** Studio Electronics marketed the cartridge as `"4075"` / ARP 2600 (ARP `4012` matched-transistor ladder / `4072`/`4075` 4-pole OTA/differential lineage, with the vintage `4072`/`4075` `4.7k -> 2.2k/2.7k` 12 kHz cutoff ceiling bug corrected so cutoff opens cleanly above `18–20 kHz`).
- **Sonic distinction from `MINI` (`Documented` + `Estimated`):** Tighter mid-high focus, firmer symmetric OTA/diode feedback clipping, partial resonant-peak passband compensation (preserving more low-mid punch under high resonance than `MINI`), slightly faster bright transient edge, and crisp pitch-tracking sine self-oscillation above Resonance ~100 (`k > 4.0`). Exact SE 2600 cartridge voicing tilt (`1.8 kHz`), curve exponent (`0.74`), and clipping drive (`1.18`) remain `// estimate:`.

## 5. Moog Source-Style Transistor-Array VCA & Gain Staging

- **Character (`Documented` hardware heritage + `Estimated` curve):** Original ATC-1 used a Moog Source-style transistor-array VCA (snappier/edgier transient character than later discrete SE-1X VCAs), controlled by ENV 2 (`EA2` velocity scaling) and Program Volume (`CC 7` / blue `volume` pad).
- **Output Calibration (`Measured`):** Calibrated with a transparent soft headroom ceiling so worst-case peak output across all **512 factory presets × all 4 cartridges** at default Master Output Gain stays strictly **`<= 0.0 dBFS`**.

## 6. Three Exponential ADSR Envelopes (`ENV 1`, `ENV 2`, `ENV 3`)

- **Timing (`Documented`, `[MAN96]` p. ii):** `1 ms – 15 s` exponential attack, decay, and release curves mapped logarithmically across `0..127`.
- **Routing (`Documented`, `[MAN96]` p. 9–11):**
  - **ENV 1 → VCF Cutoff** (`CC 107–111`), invertible (`invert = 1` or `3`), Velocity sensitivity `EA1`.
  - **ENV 2 → VCA Amplitude** (`CC 114–117`), Velocity sensitivity `EA2`.
  - **ENV 3 → Assignable** (`CC 84–88`), invertible (`invert = 2` or `3`), Velocity sensitivity `EA3`, 14 destinations (`0..13`, see `docs/SYSEX.md`).
- **Inverted envelope behavior (`Documented`, `[MAN96]` p. 8):** *"When an envelope is inverted, the attack & decay controls are reversed and the sustain value inverts"* — output modulation runs with negative polarity (`-env`, sweeping cutoff/target downward on attack and rising back toward baseline during decay and release).

## 7. Two Software LFOs (`LFO 1` & `LFO 2`)

- **Range & Waveforms (`Documented`, `[MAN96]` p. ii, 12, Quick Ref):** `0.1 Hz – 50 Hz` (`CC 70–73`); 6 waveforms (`Triangle`, `Square`, `Saw Up`, `Saw Down`, `Noise`, `Random / S&H`), Key Sync (`FREE / KEY`), 12 assignable destinations (`0..11`).
- **LFO 2 MIDI Clock Sync (`Documented`, `[MAN96]` p. 13):** Locks to host `AudioPlayHead` BPM/PPQ (120 BPM internal fallback in Standalone) across **8 beat divisions** (`1`, `2`, `4`, `4-3`, `8`, `8-3`, `16`, `16-3`) plus `OFF`. When active, Clock Sync strictly overrides free-running LFO 2 Rate.

## 8. Performance, Glide, Triggering & Verified 34 Native MIDI CCs

- **Glide & Auto-Glide (`Documented`, `[MAN96]` p. 14):** Standard exponential portamento (`Glide Time`, `CC 5`, `CC 65` on/off) + **Auto-Glide Interval** (`-64..+63` semitones stored around `64`, clamped musically in pitch sweep). Whenever `Auto-Glide != 0`, it strictly overrides standard Glide, starting each triggered note offset by the Auto-Glide interval and gliding into the target note at the Glide rate.
- **Trigger & Priority (`Documented`, `[MAN96]` p. 14):** Monophonic `Single` / `Multi` trigger (`m.trig`) and `Low` (`Lo`) / `Last` (`LSt`) / `High` (`Hi`, plugin extension) note priority (`nord`) with 128-note held stack.
- **Dual Pitch Bend (`Documented`, `[MAN96]` p. 13, 16):** Pitch wheel simultaneously drives `OSC 1+2 Pitch` (`0..12` semitones) AND `VCF Cutoff` (`0..127` bend depth).
- **Mod Wheel (`CC 1` + optional `CC 33` LSB) & Channel Aftertouch (`Documented`, `[MAN96]` p. 13, 16):** Independently routable to the 16-target ATC-1 modulation pool with bipolar sensitivity (`-99..+99` UI / scaled from `0..127` SysEx depth).
- **Verified 34 Native ATC-1 MIDI CCs (`Documented`, `pencilresearch/midi/Studio Electronics/ATC-1.csv`):**
  - OSC 1: `54` Freq, `55` TRI ON, `56` SAW ON, `57` PUL ON, `58` PUL Width
  - OSC 2: `59` Freq, `60` TRI ON, `61` SAW ON, `62` PUL ON, `63` PUL Width
  - LFO 1: `70` Rate, `71` Depth | LFO 2: `72` Rate, `73` Depth
  - ENV 3: `84` Amnt, `85` Atk, `86` Dec, `87` Sus, `88` Rel
  - MIX: `102` MIX1, `103` MIX2, `104` MIX Noise
  - VCF: `105` VCF Freq, `106` VCF RES
  - ENV 1: `107` Amnt, `108` Atk, `109` Dec, `110` Sus, `111` Rel
  - ENV 2: `114` Atk, `115` Dec, `116` Sus, `117` Rel
  - 303 Macro: `119` 303 Accent Macro
  - *(Note: The July 5, 1996 manual p. 16 also printed `CC 74 = X mod amnt`, whereas `pencilresearch/midi` `ATC-1.csv` omits `CC 74` and lists exactly the 34 CCs above; OpenAM-ATC1 pre-seeds the exact 34 CCs from `ATC-1.csv`, and users can freely assign `CC 74` or any CC via the right-click `"CC Assignment"` menu.)*
  - Standard MIDI: `CC 0`/`32` Bank Select, `CC 1` (+ `CC 33` LSB) Mod Wheel, `CC 5` Glide Time, `CC 7` Volume, `CC 64` Sustain, `CC 65` Glide On/Off, `CC 121` Reset All Controllers, `CC 120`/`123` All Sound/Notes Off, Pitch Bend, Channel Aftertouch, Program Change (`0–127`).
