# Changelog

## 0.1.0 - 2026-12-16

Initial release of **OpenAM-ATC1**:

- Pure C++17 synthesis engine (`atc1_core`) recreating the Black Classic Studio Electronics ATC-1 monophonic architecture (2 discrete VCOs with simultaneous Tri/Saw/Pulse, OSC 2 Fine Tune/Hard Sync/Free Run, 3-state audio-rate X-Mod `OSC`/`VCF`/`O-F`, discrete analog mixer + `EXT IN` + `EXT IN GATE`, 3 exponential ADSR envelopes 1 ms-15 s with ENV 1/3 invert & per-envelope velocity, 2 LFOs with LFO Key Sync & LFO 2 host-clock sync, Auto-Glide overriding standard Glide, Single/Multi trigger, Low/Last/High priority, dual-target `BEND PAGE` OSC+VCF, bipolar assignable Mod Wheel + Aftertouch, Moog Source-style VCA).
- All 4 switchable circuit-modeled filter cartridges (`MINI`, `S.E.M.` with stock `LP` + `BP/HP/NOTCH` SVF mod, `303` diode ladder with exact `C19/C18 = 11/6` capacitor ratio, ~8 Hz coupling corner & `CC 119` Accent Macro, `2600` 4075 resonator opening cleanly past 20 kHz) with clickless `<= 5 ms` live crossfading.
- Pre-bundled official Studio Electronics `01.28.1998` factory banks (512 patches across 4 banks of 128) with lossless byte-for-byte SysEx (`00 00 4D`) bank (`8,202`-byte) and official single-patch (`74`-byte `00 00 00 01`) round-trip preservation, verified unified hardware modulation tables and Note Priority (`0=LAST, 1=LOW`), plus runtime `.atc1`, `.syx`, `.mid`, and `.zip` import/export.
- Lock-free, allocation-free real-time audio processor (`AbstractFifo` SPSC command ring, `SpinLock::ScopedTryLockType` patch handoff, pre-allocated `extIn` scratch, atomic telemetry).
- Unified Right-click / Alt-click menu (`Lock Param`, `CC Assignment` with Wiggle-to-Learn pre-seeded with all 34 native ATC-1 CCs, and `Value`) with zero padlock overlays.
- 4-deck Black Classic hardware UI: photo-measured 2U 50-pad faceplate with 3-digit red 7-segment LED & `"Se"` optical encoder, 1U 4-cartridge switcher bay, 49-key Keyboard & Pitch/Mod Wheel deck (with 25-key QWERTY support), and collapsible 71-parameter ATC-1-styled Full Parameter Editor.
- Cross-platform CMake build + Windows `build.ps1`, macOS `.pkg` script, and GitHub Actions CI for Windows, macOS Universal (`arm64;x86_64`), and Linux.
