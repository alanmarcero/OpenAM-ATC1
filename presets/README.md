# OpenAM-ATC1 Bundled Presets

OpenAM-ATC1 embeds **5 read-only banks (640 slots total)** in `OpenAMATC1Data`:

| File | Bank | Slots | Size (bytes) | SHA-256 | Cartridge |
|---|---|---|---:|---|---|
| `Alan_M_ATC1_Bank_A.syx` | Bank 1 (`001–128`) | 128 | 8,202 | `05060218ed5c715f43e492e5daed04f32ffa047b964f73f119f3c3f1be4b905d` | Per-patch (`MINI` / `S.E.M.` / `303`) |
| `Alan_M_ATC1_Bank_A_names.txt` | Bank 1 names | 128 lines | 1,663 | `fd5898bb26edddab0f360da6e2caf8d58ff1ea6f51b344b47ef8c676765141e6` | Companion text (1 name/line) |
| `atc1_factory_1998_bank1.syx` | Bank 2 (`129–256`) | 128 | 8,202 | `dffce2c88f10442c89183403e4367433664e99522cf24c3e671b92e66ca19268` | `MINI` |
| `atc1_factory_1998_bank2.syx` | Bank 3 (`257–384`) | 128 | 8,202 | `daafd7de8f931d699bebc86a8bb02b724f48388886f2243c89101ff954048ac6` | `S.E.M.` |
| `atc1_factory_1998_bank3.syx` | Bank 4 (`385–512`) | 128 | 8,202 | `190882c3f89f1701c92b752eeb1cba3328dfea7842d50c26ce725c354388afce` | `303` |
| `atc1_factory_1998_bank4.syx` | Bank 5 (`513–640`) | 128 | 8,202 | `95269b68d0b7a9dca194546882ec96d6cf25accd4599e73a1a61d31c0fb5aebe` | `2600` |

## Alan M Bank A

- **Bank:** `Bank 1: Alan M Bank A (001-128)` — **128 monophonic slots** (bundled read-only, loaded on fresh startup; MIDI Bank Select `CC 0 = 0`, `CC 32 = 0`; factory banks are `CC 32 = 1–4`; User Bank is `CC 32 = 5`).
- **Format:** Standard 8,202-byte ATC-1/ATC-X bank dump (`F0 00 00 4D 02 00 00 00 00` + `128 × 64 B` + `F7`, no checksum, all payload bytes `0x00–0x7F`).
- **Companion Names:** Raw ATC-1 SysEx has no embedded patch-name field, so `Alan_M_ATC1_Bank_A_names.txt` provides one patch name per line (128 lines, LF) in slot order `001–128`.
- **Sources (Alan Marcero original patches):**
  - Slots `1–100`: **100 Moog Phatty Rev1** patches (`46` `BA`, `45` `LD`, `9` `PLK`; all native mono).
  - Slots `101–125`: **25 Roland SH-01A** patches (`20` `BA`, `5` `LD`; `12` mono, `9` unison, `4` mono-adapted poly basses).
  - Slots `126–128`: **3 Roland JP-08** lead patches (`2` solo, `1` unison).
  - Totals by category: **66** bass (`BA`), **53** lead (`LD`), **9** pluck (`PLK`).
- **Per-Patch Filter Cartridge Distribution (`raw[55]`):**
  - `MINI` (`0`): **76** (`50` Phatty, `25` SH-01A, `1` JP-08)
  - `S.E.M.` (`1`): **27** (`25` Phatty, `2` JP-08; all `LP`, `raw[56] = 0`)
  - `303` (`2`): **25** (`25` Phatty)
  - `2600` (`3`): **0**
  - OpenAM-ATC1 and hardware ATC-X honor each patch's `raw[55]` byte on load. A stock single-slot 1996 ATC-1 ignores `raw[55]` and plays through whichever physical cartridge is installed.

## Licenses

- **`Alan_M_ATC1_Bank_A.syx` & `Alan_M_ATC1_Bank_A_names.txt`:** Copyright (C) 2026 Alan Marcero, licensed under the Mozilla Public License 2.0 ([../LICENSE](../LICENSE)).
- **`atc1_factory_1998_bank1..4.syx`:** Official `01.28.1998` Studio Electronics ATC-1 factory reset banks bundled unmodified from `studioelectronics.com` (see [../docs/SYSEX.md](../docs/SYSEX.md)). Copyright remains with Studio Electronics.
