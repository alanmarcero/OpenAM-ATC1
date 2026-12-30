# Changelog

## 0.1.9
- Added interactive one-click MIDI Learn across all 78 parameters with top-level right-click / Alt-click `MIDI Learn` and `MIDI Unlearn (CC N)` menu items (plus direct MIDI Learn on the front-panel `[ANALOG]` menu), a pulsing floating editor banner with Esc/click cancel and learned confirmation, friendly parameter display names in the Deck 4 inspection strip and footer bar, and host-display dirty notifications.
- Guarded MIDI Learn against DAW channel mode messages (`CC 120-127`) so Panic (`CC 120`), Reset All Controllers (`CC 121`), Local Control (`CC 122`), and All Notes Off (`CC 123`) always execute normally without hijacking or being swallowed by armed MIDI Learn.

## 0.1.8
- Added a 20 px bottom footer bar showing the plugin version (`v0.1.8`) cleanly clear of the bottom-right resize grip across both expanded and compact layouts.

## 0.1.7
- Raised overall voice bank capacity from 16 to 24 voices (`kMaxVoices = 24`, `UnisonVoices` `2..24`, up to 24-voice polyphony and 24-voice mono/poly Analog Unison).
- Updated Deck 2 front-panel `UNISON` header (`24-VOICE ANALOG STACK`), documentation, and deterministic 24-voice polyphony/unison DSP tests.

## 0.1.6
- Added hover tooltips across all painted front-panel and programmer controls, unified modulation target names, and updated `IMPORT` and `SAVE / SYX` multi-format labels.
- Direct value entry pre-fills formatted values and round-trips all 78 parameters (including `0` as `0.0 dB` unity and `C` center stops).
- Guarded QWERTY note capture during text entry and overlays, snapped the pitch wheel to center on release/collapse, and stopped browser audition notes on close.

## [0.1.5] - 2026-12-24

- Hovering a button in the patch browser shows its tooltip. The editor had no tooltip window, so the 18 browser tooltips never appeared.
- In Patch Play Mode, a right-click or Alt-click on the PROGRAM encoder opens no menu. It opened the Lock Param, CC Assignment and Value menu of the last edited parameter, which is VCF Cutoff Freq after a fresh load.
- Typing a shown value into a parameter in a host, such as ON, Key Sync or 90%, sets that value. A plain number parse set a different value for 499 of the 5706 shown values.
- Typing a level in dB into Master Output in a host sets that level. The number was read as a linear gain, so 0 dB or any negative level muted the output.

## [0.1.4] - 2026-12-24

- LFO waves read from the low 3 bits of patch bytes 4 and 8, so patches with extra bits set there play the stored wave.
- Turning Poly or Unison on while a mono note sounds hands the note to the first card instead of cutting it.
- Turning Unison or Poly off while notes are releasing lets the releases finish. Unison cut them, and Poly moved them to the mono pitch.
- Turning Unison or Poly off while a note is held keeps the note on the first card instead of letting it fall silent.
- With EXT IN GATE on, Unison cards fade out at the end of a release instead of clicking, and turning Unison off during a release no longer clicks when the release ends, and turning Unison or Poly on while no note is held no longer clicks.
- EXT IN keeps its mono level in Unison and Poly.
- The encoder steps the INVERT pad through all four states.
- Right-click menus on the multi-function pads open at the pad.
- Keys lit on the on-screen keyboard go dark when bypass ends the held notes.
- The plugin reports a 25 s tail, which covers the longest ENV 2 release, so offline bounces keep the whole release.
- The README lists only the formats the build makes, and the Bank A names file lists its current SHA-256.

## [0.1.3] - 2026-12-23

- Raise MSVC `/STACK:16777216` reserve on `test_atc1_dsp` and `OpenAMATC1Shot` for 16-voice Analog Unison engine stack frames on Windows.

## [0.1.2] - 2026-12-23

Multi-voice Analog Unison, 16-voice Polyphony, front-panel `UNISON` hardware section, smooth `ExpAdsr` release tails through `-96 dB`, and brand-free pass:

- **16-Voice Mono/Poly Analog Unison (`dsp/AnalogUnison.h`, `dsp/Atc1Engine.{h,cpp}`):** Upgraded `Atc1Engine` to support up to 16 voice cards (`2..16` unison voices in Mono or Poly mode, plus 16-voice polyphony) while preserving bit-accurate 1-voice mono behavior when `UNISON` and `POLY` are off. Defaults to `Analog (60% Detune)` (`model = 1`) with free-running VCOs advancing across sleep time, attack phase screening (`chooseSlotsPhasors`), fundamental/sub-fundamental center lock (`Focus` + `Body::processSplit`), per-card wander and component tolerances, equal-power 2-voice `±0.7071` pan (`mean(pan^2) = 0.500`), and `SumStage`.
- **Front-Panel `UNISON` Section & 77-Parameter Editor (`src/ui/Atc1Panel.{h,cpp}`, `src/ui/Atc1EditorDeck.cpp`):** Added dedicated front-panel `[UNISON]`, `[POLY]`, `[ANALOG]` (left-click cycles `Analog 60% -> Analog Full -> Classic`, right-click opens `Model / Body / Vintage` popup menu), `VOICES`, `DETUNE`, and `SPREAD` controls on Deck 2 plus a `UNISON & POLY` card in Deck 4 (`77` total APVTS parameters, preserving all 35 native CCs and lossless 64-byte SysEx round-trip).
- **Clean-Room Debranding:** Replaced manufacturer wordmarks and preset/doc brand references with `OpenAM Instruments` / `OpenAM-ATC1` while keeping `ATC-1`, `MINI`, `SEM`, `303`, and `2600`.

Filter-cartridge accuracy pass (2026-12-17, schematic/teardown/audio verification; 35 native CCs, lossless 512-patch SysEx round-trip, and 6/4-sample oversampler latency preserved):

- **`MINI` (`MiniLadderCartridge`):** Set all 5 ladder stages to `kStageHeadroom = 1.0` (`2*V_T`), added the in-loop symmetric `15.39 Hz` `C5/C1` TPT HPF and `4*V_T` Darlington output amp (with mild zero-centered `R24/R20` DC offset `0.12`), raised the NR cap to `6`, and calibrated `resToK` (`pow(r, 0.72) * 4.92`) to cross `k_osc(440 Hz) = 4.144` right at `Res = 100`.
- **`S.E.M.` (`SemSvfCartridge`):** Replaced delayed multiplicative feedback damping and post-filter saturation with an exact 1D monotonic ZDF NR solver (6-iter cap) modeling the SEM-1A + OB-X hybrid: in-loop `CA3080` `tanh` (`±2.355` norm), additive parallel `D11/D12` `1N4148` softplus branch (`V_f = 0.3192`, slope `0.162075`) with `14.70 Hz` `C22` HPF, damping `3.03 - 2.95 * pow(r, 0.78)` (`Q_min = 0.33`, `damp_min = 0.08`), and unity-normalized `1.22x` `OB-X` input scaling.
- **`303` (`Tb303DiodeCartridge`):** Removed `cutoffHz * 2.0` and the ad-hoc `120 Hz` LF feedforward boost; implemented the exact differential-rung `1.0 * 2*V_T` ODE (`alpha_1 = 11/6`, `k_osc = 17.019`, `1:1` `w_osc = 1.3838 w_0` prewarping, 6-iter NR cap) with forward in-loop `92.0 Hz` HPF + `Q21` `tanh` + `3.18 Hz` HPF, full Stinchcombe `diode2` feedback coupling (`1.18 Hz` HPF + Block 5), convex HF-only resonance taper `pow(rAcc, 1.45) * 23.0` crossing `k_crit(880 Hz) = 20.17` near `Res = 116`, and `CC 119` Accent decay clamping (`~200 ms`) plus leaky-capacitor "wow" accumulation (default `0`).
- **`2600` (`Filter2600Cartridge`):** Modeled the confirmed 2600 `4072` (`R2/R7/R12/R17 = 4.7K -> 2.2K`, 6-iter NR cap) with `Q9/Q10` input limiter (`±1.078 * 2*V_T`, `k_osc = 3.709`), `1.0 * 2*V_T` differential stages, `Z2B` soft rail (`±0.561 * 2*V_T`), shared-`Q17` `R2` linearized common-mode modulation, and convex taper `pow(r, 1.45) * 4.40` crossing `3.709` near `Res = 113`; removed the unauthentic `1.8 kHz` tilt, passband resonance compensation, and feedback diode clipper.
- **Shared Oversampling, Labels & Docs:** Lifted a single shared polyphase `Oversampler` into `FilterCartridgeBank` wrapping pre-filter mixer saturation (raised headroom `~2.8`), upsampled `X-Mod -> VCF`, cartridge substeps, and post-filter `LM13600N` VCA/ceiling; updated cartridge labels/docs (`24 dB` diode ladder, `4072` vs `4075`, `LM3900N`/`2N5087` PNP pairs, 2001 PCB `CA3046`/`LM3046`-style hybrid notes, and neutral `24dB DIODE` / `24dB 4-POLE` badges).

Hardware fidelity, DSP, SysEx/MIDI, real-time safety, and UI fixes following the 2026-12-17 emulation audit:

- **Filters & DSP:** Fixed `SEM` ZDF equation (missing `+ g`) and moved OTA saturation from the integrator state to the output; replaced buffered `303` and `2600` ladders with a true unbuffered TB-303 diode ladder (`G0=2, k_osc=17.0`, `92/15.5 Hz` feedback HPF) and a cascaded 4-pole differential OTA integrator (`4072`/`4075`); switched to 4-slot `4 ms` cartridge crossfading (clickless `A->B->C`), 4× oversampling `<= 80 kHz` (2× above) with reported latency, `NaN`/`Inf` sanitization on `extIn`/math helpers, falling sawtooth polarity with raw linear VCO summing and `10–90%` PW, 2-pole `16.5 kHz` noise band-limiting, `LM13600N` OTA VCA shaping + shared 2nd-order `4.7 Hz` output AC-coupling HPF, and `OSC 2 Free Run` at `MIDI 14.1` (`~18.43 Hz`).
- **Modulation, Glide & Curves:** Recalibrated `ExpAdsr`, `Atc1Lfo`, and constant-rate `GlideTime` (plus `5.7 ms` baseline lag when `GlideOn=1`) against measured ATC-1 demo points (shaping unmeasured ranges via `OpenAM-01` curves); flipped inverted `ENV 1/3` to unsigned `+(1 - env)`; added `0xF8` MIDI clock + PPQ sync on LFO 2, `b3/b7` bit 5 phase invert, `b44` bit 1 Legato Glide, `OctaveTranspose` in `VcfKeytrack`, `8`-note hardware stack with smart eviction, and `LOW/HIGH + MultiTrig` retrigger guard.
- **SysEx, MIDI & RT-Safety:** Removed unused `APVTS::Listener` / `parameterChanged` callback so audio-thread automation never locks or mutates panel state; swapped `isGlobalParam` (`OctaveTranspose` per-patch, `PatchVolume` global); preserved all 512 factory patches bit-for-bit across load/flush/export (`P504/505`, `raw[56]` on non-SEM patches); separated `byte[44]` Legato Glide / legacy EEPROM clusters / clock-sync masks; fixed SMF `0xFF 03` track names, running-status clear, and majority-vote bank hints; added `CC 74` (`X-Mod Amount`, 35 native CCs), `CC 1` LSB clear, remapped-CC precedence (zero double-routing), MIDI 1.0 RP-015 `CC 121`, `CC 120/122/123`, `0xFA` MIDI Start clock phase reset, strict `CC 0 = 0` Bank Select, poly aftertouch, MIDI learn guard against internal UI events, User Bank Program Change, live 8,202-byte bank SysEx auditioning, and UI CC TX.
- **UI & Packaging:** Removed `3.6%` 2U horizontal stretch and pad corner LED sockets; fixed `1/2` row numeral positions (`MODULATION` cols 1–2, `OSCILLATORS` cols 2–3), 7-segment glyphs (`+`/`W`), blinking `SAVE` patch number, dual edit dots, sticky pad-select banners, plain encoder cap, clickable Selector medallion (`PRESS`), centered top `A/B/C/D` labels, outer/symmetric Selector LEDs, `Compare` toggle, `Hold SAVE + EXIT/BANK` bank dump, `Hold SAVE + WAVE 1/2` single-patch dump, OS 2.x MW-to-pressure doubling & selective glide defeat, `PadInvert`/`PadGlide`/`PadOsc*Pul` cycles, legato glissando ordering, live assigned-CC inspection strip, neutral circuit badge labels, enabled `MICROPHONE_PERMISSION_ENABLED TRUE` for macOS Standalone `EXT IN`, and regenerated `docs/screenshots/*.png`.

## 0.1.0 - 2026-12-16

Initial release of **OpenAM-ATC1**:

- Pure C++17 synthesis engine (`atc1_core`) recreating the Black Classic ATC-1 monophonic architecture (2 discrete VCOs with simultaneous Tri/Saw/Pulse, OSC 2 Fine Tune/Hard Sync/Free Run, 3-state audio-rate X-Mod `OSC`/`VCF`/`O-F`, discrete analog mixer + `EXT IN` + `EXT IN GATE`, 3 exponential ADSR envelopes 1 ms-15 s with ENV 1/3 invert & per-envelope velocity, 2 LFOs with LFO Key Sync & LFO 2 host-clock sync, Auto-Glide overriding standard Glide, Single/Multi trigger, Low/Last/High priority, dual-target `BEND PAGE` OSC+VCF, bipolar assignable Mod Wheel + Aftertouch, `LM13600N` OTA VCA).
- All 4 switchable circuit-modeled filter cartridges (`MINI`, `S.E.M.` with stock `LP` + `BP/HP/NOTCH` SVF mod, `303` diode ladder with exact `C19/C18 = 11/6` capacitor ratio, ~8 Hz coupling corner & `CC 119` Accent Macro, `2600` 4072 resonator opening cleanly past 20 kHz) with clickless `<= 5 ms` live crossfading.
- Pre-bundled `01.28.1998` factory banks (512 patches across 4 banks of 128) with lossless byte-for-byte SysEx (`00 00 4D`) bank (`8,202`-byte) and single-patch (`74`-byte `00 00 00 01`) round-trip preservation, verified unified hardware modulation tables and Note Priority (`0=LAST, 1=LOW`), plus runtime `.atc1`, `.syx`, `.mid`, and `.zip` import/export.
- Lock-free, allocation-free real-time audio processor (`AbstractFifo` SPSC command ring, `SpinLock::ScopedTryLockType` patch handoff, pre-allocated `extIn` scratch, atomic telemetry).
- Unified Right-click / Alt-click menu (`Lock Param`, `CC Assignment` with Wiggle-to-Learn, and `Value`) with zero padlock overlays.
- 4-deck Black Classic hardware UI: photo-measured 2U 50-pad faceplate with 3-digit red 7-segment LED & optical encoder, 1U 4-cartridge switcher bay, 49-key Keyboard & Pitch/Mod Wheel deck (with 25-key QWERTY support), and collapsible Full Parameter Editor.
- Cross-platform CMake build + Windows `build.ps1`, macOS `.pkg` script, and GitHub Actions CI for Windows, macOS Universal (`arm64;x86_64`), and Linux.
