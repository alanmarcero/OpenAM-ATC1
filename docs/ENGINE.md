# OpenAM-ATC1 Synthesis & Filter Cartridge Engineering Dossier

Every synthesis parameter and analog circuit behavior below is tagged with its primary source and evidence tier:
- **`Measured`**: Directly verified against primary hardware data (`Atc1Patches1-28-98.mid` distributions, verified golden test vectors, or quantitative DSP tests).
- **`Documented`**: Stated directly in the official July 5, 1996 Studio Electronics ATC-1 Instruction Manual (`[MAN96]`), Studio Electronics ATC-X User Manual (`[MANX]`), `pencilresearch/midi/Studio Electronics/ATC-1.csv` (`[CC]`), or primary vintage filter circuit schematics (Moog 904A/Minimoog, Oberheim SEM, Roland TB-303, ARP 4012/4072).
- **`Estimated`**: Circuit modeling parameter chosen where Studio Electronics' proprietary ATC-1 cartridge PCB schematics are unpublished. Every estimate in C++ code is tagged with `// estimate:`.

## 1. Strict ATC-1 vs. ATC-X / SE-1X Scope Boundary

- **`Documented`** (`[MAN96]`, `ATCeditor-user-manual-v1.0.pdf` p. 18, PCB teardown): The original Black Classic ATC-1 has **2 discrete VCOs**, **White Noise**, **External Audio Input**, **1 active interchangeable filter cartridge** (selected from the 4 official Studio Electronics cartridges `MINI`, `SEM`, `303`, `2600`), **`LM13600N` OTA VCA/mixer stages** (3× `LM13600N` dual OTAs on the VCA board), **3 exponential ADSR envelopes**, and **2 software LFOs**.
- Strictly excluded (belong to later ATC-X / ATC-Xi / SE-1X models): built-in Distortion (`noise/dist`), hardware Ring Modulator (`x amnt/rmod`), OSC 1 pure Sine wave, 3rd VCO, 4th ENV, 3rd LFO, and non-ATC-1 Omega/CODE/DIY filters (CS-80, Prophet, Jupiter, SH-101, MS-20, Wasp, Polivoks).

## 2. Two Discrete Analog VCOs (`OSC 1` & `OSC 2`)

- **Waveforms (`Documented`, `[MAN96]` p. 6; `Measured` demos):** Triangle, Sawtooth (falling `1 - 2p`, matching Studio Electronics' May 2001 `_soc` demos and reinforcing the pulse wave; Fivelsdal demos are inverted `/|`, pending a direct non-inverting hardware tap), and Variable-Width Pulse/Square (`10–90%` `ATCeditor` range, true 50% at `PW = 60`) are continuously generated and **independently toggleable / simultaneously mixable** with raw linear summing (no `1/sqrt(N)` attenuation) on both VCOs (`CC 55–57`, `CC 60–62`).
- **Anti-aliasing (`Estimated`):** PolyBLEP sawtooth and pulse edges with integrated PolyBLAMP triangle corners (clamped by `maxLook` before hard-sync wrap), plus 2× VCO substepping when audio-rate X-Mod is active at `<= 80 kHz`.
- **Pitch & Tuning (`Documented`, `[MAN96]` p. 6–7):**
  - `OSC 1 Freq` (`CC 54`): semitone coarse tuning (`0..63` semitones, multiples of 12 = octaves).
  - `OSC 2 Freq` (`CC 59`): semitone coarse tuning (`0..63`) + `OSC 2 Fine Tune` (`-64..+63`, `±1.5` semitones `Estimated`, verified close to `P409` `fn=+10` -> `+20.5..+21.5c`).
  - `OSC 2 Mode` (`0..3`, `Documented` p. 7; `Measured` `P374`): `0` = normal, `1` = hard-synced to OSC 1 (OSC 1 wrap resets OSC 2 phase with fractional subsample correction), `2` = no keyboard CV (free run at `MIDI 14.1` / `~18.43 Hz` / `D0`, measured from `P374` sidebands), `3` = free run + hard-synced to OSC 1.
  - Analog warmth (`Estimated`): subtle deterministic random-walk slow thermal drift (`±0.4` cents per VCO, seeded deterministically per instance) matching `[MAN96]`'s description of organic pitch/timbre drift.
- **Audio-Rate X-Mod (`Documented`, `[MAN96]` p. 12; `Measured` `P374`):** OSC 2's raw mixed audio output (including hard-sync BLEP residuals) modulates the selected target (`OFF`, `OSC` = OSC 1 frequency at `±12.8 ST` under raw waveform summing, `VCF` = filter cutoff frequency, `O-F` = both simultaneously) scaled by `X-Mod Amount` (`CC 74`, `0..127`), running at 2× VCO substep rate at `<= 80 kHz`.

## 3. Discrete Analog Mixer & External Audio Input

- **Channels (`Documented`, `[MAN96]` p. 7, 4):** `MIX 1` (`CC 102`), `MIX 2` (`CC 103`), `White Noise` (`CC 104`), plus pre-filter `EXT IN` (routed from DAW audio input / sidechain bus).
- **Overdrive & Noise Band-Limiting (`Documented`, `[MAN96]` p. 7; `Estimated` OTA curve):** The manual explicitly notes *"As the level is increased beyond 100 some harmonic distortion may occur; which is quite normal."* PCB photos show DAC-driven `LM13600N` dual OTAs feeding the mixer/VCA. White noise is band-limited by a sample-rate-invariant 2-pole `16.5 kHz` low-pass before entering the asymmetric mixer saturation stage so high-sample-rate (`96 / 192 kHz`) ultrasonic noise does not over-compress the nonlinearity.
- **DAW Extension — `EXT IN THRU / GATE` (`Documented` hardware requirement + plugin utility):** Hardware `EXT IN` passes through the VCF and VCA, requiring a held note/gate to open the VCA (`[MAN96]` p. 4). OpenAM-ATC1 adds an explicit `EXT IN GATE` toggle (default `OFF` = stock hardware behavior; `ON` holds the VCA open so DAW users can process external audio through all 4 filter cartridges without holding MIDI notes).

## 4. All 4 Official Studio Electronics Filter Cartridges (`FilterCartridgeBank`)

Studio Electronics' internal cartridge PCB schematics are proprietary (`Estimated` circuit tolerances noted in code). Each cartridge is modeled from its primary vintage circuit topology at fixed **4x oversampling (`<= 80 kHz`) / 2x oversampling (`> 80 kHz`)** (matching our SH-01A clone's threshold and avoiding a `50 kHz` cliff) using implicit Zero-Delay Feedback (TPT/trapezoidal) integrators with **4-tap polyphase half-band IIR oversampling/decimation** (reported via `getLatencySamples()`: `6` samples at 4×, `4` samples at 2×), and clickless **4-slot `4 ms` linear crossfading** so rapid `A -> B -> C` switches mid-fade stay continuous.

### 4.1 `MINI` — Minimoog 24 dB/oct Transistor Ladder (`MiniLadderCartridge`)
- **Primary topology (`Documented`, Moog 904A / discrete matched TO-92 teardown):** Bob Moog 4-pole matched transistor ladder (hardware ATC-1 `MINI` cartridges use discrete matched TO-92 transistor pairs, not a `CA3046` array; `2*V_T = 51.7 mV` thermal pair voltage at 25°C, `0.028` normalized 2nd-harmonic asymmetry), solved via 3-iteration closed-form sparse 4x4 Newton-Raphson TPT solver (`solveCyclicLower4`).
- **Behavior (`Documented`, `[MAN96]` p. 8):** Classic resonance-dependent bass attenuation, asymmetric `2*V_T` thermal `tanh` saturation, and **pure pitch-tracking sine self-oscillation above Resonance ~100** (`k > 4.0`). The intermediate ATC-1 resonance curve exponent (`0.72`) and stage headroom (`2.4`) remain `// estimate:`.

### 4.2 `SEM` — Oberheim SEM 12 dB/oct OTA State-Variable Filter (`SemSvfCartridge`)
- **Primary topology (`Documented`, Oberheim SEM-1A schematic / `CA3080` datasheet):** Tom Oberheim SEM 2-pole `CA3080` OTA State-Variable Filter (`12 dB/oct` low-pass/high-pass, `6 dB/oct` band-pass/notch), solved via exact linear ZDF TPT SVF (`hp = (x - (kEff + g) * ic1_ - ic2_) / denom`) with back-to-back silicon diode feedback limiting and `CA3080` differential-input soft saturation applied uniformly to the selected output (`LP / BP / HP / NOTCH`) rather than inside the integrator state (preserving low-frequency resonant boost, deep notch cancellation, and HF stability at `Res = 127`).
- **Resonance threshold (`Documented`, `[MAN96]` p. 8):** *"The S.E.M., due to its original design, is, sadly, only at the threshold."* Feedback damping `k` is softly limited by OTA diode-style compression (`fbComp` clamped at `4.0`) so resonance reaches intense singing vocal emphasis right at the threshold without sustained self-oscillation across `44.1 / 48 / 96 kHz` (`80 Hz – 20 kHz`). Exact ATC-1 internal bus headroom (`1.65`) and damping floor/exponent (`0.145`/`0.78`) remain `// estimate:`.
- **Mode switch nuance (`Documented`, *SOS* Nov 1996 & Aug 2003):** The 1996 external ATC-1 `S.E.M.` cartridge shipped with a physical **LP/HP** switch; later ATC-X (`SysEx byte 56 == 1`) exposed **LP/BP** (`NOTCH` is a plugin extension). Defaults strictly to **`LP`**, with **`LP / BP / HP / NOTCH`** selectable on Deck 2 / Deck 4.

### 4.3 `303` — Roland TB-303 ~18 dB/oct Diode Ladder (`Tb303DiodeCartridge`)
- **Primary topology (`Documented`, Roland TB-303 Service Notes & Tim Stinchcombe `diode` / `diode2`):** True **unbuffered** 4-stage diode ladder (`G0 = 2, C0 = 1.0`, exact linear oscillation threshold `k_osc = 17.0` at `w_osc = sqrt(2) * w0`, `w3 = 0.149356 * w0`), solved via 4-iteration exact ZDF Newton-Raphson backward elimination on the tridiagonal + `(0, 3)` corner Jacobian. Includes Stinchcombe's `diode2` 2-pole TPT feedback-path HPF (`92.0 Hz` and `15.5 Hz` — note the `8 Hz` figure in `diode2` is the resulting LF self-oscillation/bass-boost peak, not a pre-input HPF) plus feedforward `120 Hz` LF passband compensation.
- **Resonance & `CC 119` Accent Macro (`Documented`, `[MAN96]` p. 8, 16; *SOS* Nov 1996):** Self-oscillates cleanly above Resonance ~100 (`k > 17.0`). **`CC 119` (`303 Accent Macro`)** is printed in the 1996 manual p. 16 (though *SOS* Nov 1996 notes it was unimplemented on stock 1996 hardware); kept at default `0` and active as an extension driving cutoff sweep boost, resonant bite, and VCA punch when `303` is active. Exact ATC-1 intermediate taper/accent weighting and diode bias remain `// estimate:`.

### 4.4 `2600` — ARP 2600 24 dB/oct 4072/4075 Filter (`Arp2600Cartridge`)
- **Primary topology (`Documented`, ARP 4072/4075 schematics via Yusynth & Tillman):** Cascaded 4-pole **differential OTA integrator** (`sat(y_{i-1} - y_i)`, matching the ARP `4072`/`4075` `LM3900`/OTA lineage distinct from the earlier `4012` transistor ladder, with the vintage `4072`/`4075` `4.7k -> 2.2k/2.7k` 12 kHz cutoff ceiling bug corrected so cutoff opens cleanly above `18–20 kHz`). Solved via 3-iteration ZDF Newton-Raphson (`solveCyclicLower4`) with diode-clipped feedback.
- **Sonic distinction from `MINI` (`Documented` + `Estimated`):** Tighter mid-high focus (`1.8 kHz` tilt), differential OTA stage saturation (`kDiffHr = 3.6`), firmer symmetric diode feedback clipping (`kFeedbackDrive = 2.8`), partial resonant-peak passband compensation (`comp = 1 + 0.50 * min(k, 4)`), and crisp pitch-tracking sine self-oscillation above Resonance ~100 (`k > 4.0`). Exact SE 2600 cartridge voicing tilt (`1.8 kHz`), curve exponent (`0.74`), and clipping drive remain `// estimate:`.

## 5. `LM13600N` OTA VCA, Output Coupling & Gain Staging

- **Character (`Documented` PCB teardown + `Estimated` curve):** PCB teardown photos show `LM13600N` dual OTAs on the VCA/mixer board (contrasting with the discrete Minimoog-style VCA in later SE-1X/Boomstar designs). Controlled by ENV 2 (`EA2` velocity scaling) and global `PatchVolume` (`CC 7` / blue `volume` pad), with soft `LM13600N` differential-input `tanh` shaping and a shared **2nd-order `4.7 Hz` output AC-coupling HPF** (matching the `tau ≈ 30–38 ms` DC-recovery undershoot observed across both `MINI` and `303` hardware demos).
- **Output Calibration (`Measured`):** Calibrated with a transparent `0.94 * fastTanh` ceiling so worst-case peak output across all **512 factory presets × all 4 cartridges** at default Master Output Gain stays strictly **`<= 0.0 dBFS`**.

## 6. Three Exponential ADSR Envelopes (`ENV 1`, `ENV 2`, `ENV 3`)

- **Timing (`Measured` demos + `Estimated` SH-01A-anchored upper taper):** `1 ms – 15 s` (`[MAN96]` p. ii) 128-entry LUT anchored to measured ATC-1 demo points (`0: 1 ms, 19: 50 ms, 30: 155 ms, 35: 180 ms, 42: 230 ms, 45: 245 ms, 58: 1.10 s, 127: 15.0 s`). Because values above `58` are not yet bench-measured on physical ATC-1 hardware, the `[58..127]` log-curve shape is borrowed from our calibrated SH-01A clone (`OpenAM-01`) as an interim approximation (pending physical ATC-1 OS 2.3 captures).
- **Routing (`Documented`, `[MAN96]` p. 9–11):**
  - **ENV 1 → VCF Cutoff** (`CC 107–111`), invertible (`invert = 1` or `3`), Velocity sensitivity `EA1`.
  - **ENV 2 → VCA Amplitude** (`CC 114–117`), Velocity sensitivity `EA2`.
  - **ENV 3 → Assignable** (`CC 84–88`), invertible (`invert = 2` or `3`), Velocity sensitivity `EA3`, 14 destinations (`0..13`, see `docs/SYSEX.md`).
- **Inverted envelope behavior (`Strongly indicated`, `P159`/`P268`/`P431` demos):** Output modulation uses unsigned `+(1 - env)` so inverted patches start high on idle/release, dip downward during attack, and recover upward during decay and release (matching `P268` hardware note-off recovery and preventing `cut=0` inverted patches from clamping at `14 Hz`).

## 7. Two Software LFOs (`LFO 1` & `LFO 2`)

- **Range & Waveforms (`Documented`, `[MAN96]` p. ii, 12; `Measured` `P409` + SH-01A-anchored curve):** `0.1 Hz – 50 Hz` (`CC 70–73`) continuous (unquantized under modulation) rate curve anchored to `0: 0.10 Hz`, `18: 3.47 Hz` (`P409`), and `127: 50.0 Hz`, using `OpenAM-01`'s log-curve shape between anchors; 6 waveforms (`Triangle` starting at `0.0`, `Square`, `Saw Up`, `Saw Down`, sample-rate-invariant `~110 Hz` filtered `Noise` with exact discrete variance scaling, `Random / S&H`), Key Sync (`FREE / KEY`), optional Phase Invert (decoded from `bytes 3/7 bit 5`), and 12 assignable destinations (`0..11`, symmetric `±12 ST` on `1&2F`/`O1F`/`O2F`, `* 0.62` on `VOL`).
- **LFO 2 MIDI Clock Sync (`Documented`, `[MAN96]` p. 13):** Locks to host `AudioPlayHead` playing state, PPQ position, and clamped BPM (`20–300 BPM`, 120 BPM fallback), or incoming `0xF8` MIDI clock (24 PPQN, reset on `0xFA` MIDI Start, without lighting the MIDI LED), across **8 beat divisions** (`1`, `2`, `4`, `4-3`, `8`, `8-3`, `16`, `16-3`) plus `OFF`. When active, Clock Sync strictly overrides free-running LFO 2 Rate.

## 8. Performance, Glide, Triggering & Verified 35 Native MIDI CCs

- **Glide & Auto-Glide (`Documented`, `[MAN96]` p. 14; `Measured` `P268`/`P18` + SH-01A-anchored taper):** Constant-rate linear-in-pitch portamento (`Glide Time`, `CC 5`, `CC 65` on/off) anchored to `t=11 -> 410 ST/s` (`P18`) and `t=127 -> 2.5 ST/s` (interpolated with `OpenAM-01`'s portamento log shape), followed by the measured **`tau = 5.7 ms` 1-pole exponential lag** whenever `GlideOn = 1` (even at `GlideTime = 0`, matching `P268`). **Auto-Glide Interval** (`-64..+63` semitones, unclamped on the bottom octave) strictly overrides standard Glide on fresh key-on events (not legato note-off). `Legato Glide` (`byte[44]` bit 1) is decoded from loaded patches directly. OS 2.x **selective glide defeat** (`Hold GLIDE` + `OSC 1 freq` / `OSC 2 freq/tune` / `VCF freq`) and **MW-to-pressure doubling** (`Hold PRESSURE` + `EXIT/BANK`, routing Mod Wheel to the Aftertouch destination and ignoring pressure) are supported and persisted in DAW state.
- **Trigger & Priority (`Documented`, `[MAN96]` p. 14):** Monophonic `Single` / `Multi` trigger (`m.trig`, skipping false retriggers under `LOW`/`HIGH` when the active note does not change) and `Low` (`Lo`) / `Last` (`LSt`) / `High` (`Hi`, plugin extension) note priority (`nord`) with an **8-note** held stack (matching hardware; overflow evicts the least-relevant note). `VCF Keytrack` includes `OctaveTranspose`.
- **Dual Pitch Bend (`Documented`, `[MAN96]` p. 13, 16):** Pitch wheel simultaneously drives `OSC 1+2 Pitch` (`0..12` semitones) AND `VCF Cutoff` (`0..127` bend depth).
- **Mod Wheel (`CC 1` + optional `CC 33` LSB) & Aftertouch (`Documented`, `[MAN96]` p. 13, 16):** `CC 1` resets stale `CC 33` LSB. Both Channel Pressure and Poly Aftertouch route to the 16-target ATC-1 modulation pool with bipolar sensitivity (`-99..+99` UI / scaled from `0..127` SysEx depth).
- **Verified 35 Native ATC-1 MIDI CCs (`Documented`, 1996 ATC-1 Manual p. 16):**
  - OSC 1: `54` Freq, `55` TRI ON, `56` SAW ON, `57` PUL ON, `58` PUL Width
  - OSC 2: `59` Freq, `60` TRI ON, `61` SAW ON, `62` PUL ON, `63` PUL Width
  - LFO 1: `70` Rate, `71` Depth | LFO 2: `72` Rate, `73` Depth | X-Mod: `74` Amount
  - ENV 3: `84` Amnt, `85` Atk, `86` Dec, `87` Sus, `88` Rel
  - MIX: `102` MIX1, `103` MIX2, `104` MIX Noise
  - VCF: `105` VCF Freq, `106` VCF RES
  - ENV 1: `107` Amnt, `108` Atk, `109` Dec, `110` Sus, `111` Rel
  - ENV 2: `114` Atk, `115` Dec, `116` Sus, `117` Rel
  - 303 Macro: `119` 303 Accent Macro (printed in manual p. 16; unimplemented on 1996 hardware per *SOS* Nov 1996)
  - *(Note: `pencilresearch/midi` `ATC-1.csv` omits `CC 74`, whereas the July 5, 1996 manual p. 16 and `ATC-1X` manual explicitly document `CC 74 = X mod amnt`. All 35 CCs are pre-seeded and freely remappable; mapped CCs are applied before built-in handlers so remapping never double-routes. UI edits also transmit assigned CCs on MIDI Out.)*
  - Standard MIDI: strict `CC 0 = 0` + `CC 32` Bank Select (`0–3` factory, `4` User Bank; intervening CCs clear the pair), `CC 1` (+ `CC 33` LSB) Mod Wheel, `CC 5` Glide Time, `CC 7` global Volume, `CC 64` Sustain, `CC 65` Glide On/Off, `CC 120` All Sound Off (panic), `CC 121` Reset All Controllers (MIDI 1.0 RP-015: resets PB/MW/AT/sustain only, preserving parameter CC overrides), `CC 122` Local Control, `CC 123` All Notes Off (respects sustain), `0xF8` MIDI Clock, Pitch Bend, Channel/Poly Aftertouch, Program Change (`0–127`).
