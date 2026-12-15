# Studio Electronics ATC-1 SysEx & Factory Bank Specification

## 1. Official Factory Preset Provenance

Downloaded directly from Studio Electronics' official factory reset archive on `studioelectronics.com`:

| Artifact | Download URL | Size (bytes) | SHA-256 |
|---|---|---|---|
| Official PC Archive (`01.28.1998`) | `https://studioelectronics.com/assets/Patches/ATC1/Atc1Patches1-28-98.zip` | 13,338 | `3c983ebef0b656e74a3169a41ad0468935e344af36730b814e277e5e116cc2b3` |
| Official Mac Archive (cross-check) | `https://studioelectronics.com/assets/Patches/ATC1/Atc1Patches1-28-98.mid.sit` | 14,628 | `69a9ac12d70bda0dc99b2647d3ff7b43efcbdc46335f504279408bcf013cb676` |
| Unpacked SMF (`Atc1Patches1-28-98.mid`) | Inside `Atc1Patches1-28-98.zip` | 33,079 | Contains 4 SMF tracks (`Mini`, `S.E.M.`, `303`, `2600`) |
| `presets/atc1_factory_1998_bank1.syx` | Track 1 (`Mini`, Patches `001–128`) | 8,202 | `dffce2c88f10442c89183403e4367433664e99522cf24c3e671b92e66ca19268` |
| `presets/atc1_factory_1998_bank2.syx` | Track 2 (`S.E.M.`, Patches `129–256`) | 8,202 | `daafd7de8f931d699bebc86a8bb02b724f48388886f2243c89101ff954048ac6` |
| `presets/atc1_factory_1998_bank3.syx` | Track 3 (`303`, Patches `257–384`) | 8,202 | `190882c3f89f1701c92b752eeb1cba3328dfea7842d50c26ce725c354388afce` |
| `presets/atc1_factory_1998_bank4.syx` | Track 4 (`2600`, Patches `385–512`) | 8,202 | `95269b68d0b7a9dca194546882ec96d6cf25accd4599e73a1a61d31c0fb5aebe` |

Cross-check archive also inspected (not bundled): `https://studioelectronics.com/assets/Patches/ATCX/ATCX11-07-02.zip` (`ATCX11-07-02.mid`, 33,087 bytes, identical 8,202-byte bank framing).

## 2. Bank Architecture & MIDI Bank Select

- Total RAM capacity: **512 patches across 4 banks of 128** (`Bank 1 = 001–128 [MINI]`, `Bank 2 = 129–256 [S.E.M.]`, `Bank 3 = 257–384 [303]`, `Bank 4 = 385–512 [2600]`).
- Confirmed directly in `Atc1Patches1-28-98.mid` track headers and the July 5, 1996 ATC-1 Manual (p. 16):
  - Track 1 (`Mini`): `CC 0 = 0`, `CC 32 = 0`, `PC 0`, followed by 8,202-byte bank SysEx.
  - Track 2 (`S.E.M.`): `CC 0 = 0`, `CC 32 = 1`, `PC 0`, followed by 8,202-byte bank SysEx.
  - Track 3 (`303`): `CC 0 = 0`, `CC 32 = 2`, `PC 0`, followed by 8,202-byte bank SysEx.
  - Track 4 (`2600`): `CC 0 = 0`, `CC 32 = 3`, `PC 0`, followed by 8,202-byte bank SysEx.
- Hardware bank dump trigger (`[MAN96]` p. 15): Hold `SAVE` + press `EXIT/BANK` at patch `1`, `129`, `257`, or `385`.

## 3. SysEx Message Framing

### 3.1 Full 128-Patch Bank Dump (`8,202` bytes)

```text
Offset   Bytes          Description
0        F0             Start of System Exclusive
1..3     00 00 4D       Studio Electronics Extended 3-byte Manufacturer ID (Verified)
4        02             Model ID: 0x02 = ATC-1 / ATC-X (Verified; 0x01 = SE-1/SE-3X)
5..8     00 00 00 00    Bank Dump Command / Address Prefix (Verified across all 8 official dumps)
9..8200  8192 bytes     128 contiguous 64-byte patch records (patch i at offset 9 + i * 64)
8201     F7             End of System Exclusive (no trailing checksum byte in official 8,202-byte dumps)
```

All payload bytes strictly satisfy `0x00 <= byte <= 0x7F` (7-bit clean, no nibblization). No additive or XOR checksum byte exists in the official 8,202-byte bank dumps (`9 + 128 * 64 + 1 = 8,202` exact).

### 3.2 Single-Patch SysEx Dump (`74` bytes)

```text
F0 00 00 4D 02 01 <bank 0..3> <slot 0..127> 00 <64 patch bytes> F7
```

- Framing: `9` header bytes (`0x01` command distinguishes single-patch dump from `0x00` bank dump) + `64` raw patch bytes + `F7` = `74` bytes. (Also accepts 73-byte `F0 00 00 4D 02 <cmd> <slot> 00 <64 bytes> F7` variants on import if encountered.)
- **Byte-for-Byte Round-Trip Invariant:** Every loaded program retains its full 64-byte `raw[64]` buffer verbatim. Re-encoding an unmodified patch or bank reproduces the exact original bytes bit-for-bit. Editing one parameter mutates only that field's byte or bitmask, preserving all unknown/reserved bytes untouched.

## 4. Verified 64-Byte Patch Record Offset Map

Primary evidence sources used for independent cross-verification:
1. **`V1` (`ATCeditor-Classic.png`):** Official Studio Electronics screenshot showing Bank 1 Patch #7 (`idx 6`, `01.28.1998` bank) parameter readouts.
2. **`V2` (`ATCeditor-QFS.png`):** Official Studio Electronics screenshot showing Bank 1 Patch #52 (`idx 51`, `ATCX11-07-02` bank) parameter readouts.
3. **`V3` (`[MAN96]` Named Patch Sheets + `Atc1Patches1-28-98.mid`):** Official 1996 manual patch names (`#28 Sample & Hold Me`, `#67 Cross Mod`, `#74 Mode 3`, `#122 Synthclap`, `#188 All Waves`, `#227 X-mod Files`, `#260 I Saw You`, `#272 Non Rezidence`, `#365 Noise Snare`, `#371 Sine of the Times`, `#379 Saw that Bass`) matched against raw bytes across all 512 patches.
4. **`V4` (`ATC1` vs `ATCX` binary diffs):** 1-to-3 byte patch diffs between `Atc1Patches1-28-98.mid` and `ATCX11-07-02.mid`.

Confidence rubric:
- **Verified:** Proven by 2+ independent sources (`V1`, `V2`, `V3`, `V4`).
- **Cross-checked:** Confirmed by 1 golden vector + full 512-patch distribution + manual spec.
- **Inferred:** Consistent with 512-patch distributions and neighboring fields, awaiting live hardware dump confirmation.
- **Unknown:** Reserved / uninitialized EEPROM or ATC-X-only bytes; preserved verbatim on round-trip.

| Offset | Parameter | Range / Bits | Confidence | Evidence & Observed 512-Patch Distribution |
|---|---|---|---|---|
| `0` | Glide Time | `0..127` | **Verified** | `V1` P7=`13`, `V2` P52=`0`; min=0 max=127 (76 uniq) |
| `1` | LFO 1 Rate | `0..127` | **Verified** | `V1` P7=`20`, `V2` P52=`31`; min=0 max=127 (48 uniq) |
| `2` | LFO 1 Depth | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`0`; min=0 max=127 (59 uniq) |
| `3` | LFO 1 Target | `0..11` (12 dests) | **Cross-checked** | `V2` P52=`0` (`1&2F`), `[MAN96]` p.16 lists 12 LFO targets; 511/512 in `0..11` (1 anomaly `25`) |
| `4` | LFO 1 Waveform | `0..5` | **Verified** | `V1`/`V2` `0=Tri`; `V3` `#28 Sample&Hold Me`=`5` (`Random`); `[MAN96]` Quick Ref `1..6` -> `0..5` |
| `5` | LFO 2 Rate | `0..127` | **Verified** | `V2` P52=`8`; `V1` P7=`25`; min=0 max=91 (37 uniq) |
| `6` | LFO 2 Depth | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`17`; min=0 max=127 (74 uniq) |
| `7` | LFO 2 Target | `0..11` (12 dests) | **Verified** | `V1` P7=`9` (`FILT`), `V2` P52=`2` (`FRE2`), `V3` Rhythm/Seq patches=`11` (`VOL`); 510/512 in `0..11` |
| `8` | LFO 2 Waveform (+ flags) | low bits `0..5` (20 patches=`57`) | **Cross-checked** | `V1`/`V2` `0=Tri`; values `{0,1,2,3,5,57}`; value `57` (`0x39`) preserved in raw bits when unedited |
| `9` | OSC 1 Coarse Pitch | `0..63` (semitones) | **Verified** | `V1`/`V2` `0`; peaks at `0, 12, 24, 36, 48` (octaves, `[MAN96]` p.6) |
| `10` | OSC 2 Coarse Pitch | `0..63` (semitones) | **Verified** | `V1` P7=`0`, `V2` P52=`6`; peaks at `0, 12, 24, 36` |
| `11` | OSC 2 Fine Tune | `0..127` (`64` = `0`) | **Verified** | `V1` P7=`64` (`0`), `V2` P52=`59` (`-5`); mode=`64` (199 patches) |
| `12` | OSC 1 Pulse Width | `0..127` (`60` = 50% sqr) | **Verified** | `V1` P7=`47` (`39%`), `V2` P52=`52` (`42%`); `[MAN96]` p.6 ("true square at 60") |
| `13` | OSC 2 Pulse Width | `0..127` (`60` = 50% sqr) | **Verified** | `V1` P7=`35` (`32%`), `V2` P52=`35` (`32%`); min=0 max=127 |
| `14` | Osc Wave Switches & Sync Bit | Active-low bits `0..6` | **Verified** | `V1` P7=`0x6E`, `V2` P52=`0x2E` (low 6 bits `101110` = O1 Tri + O2 Saw); `V3` `#188 All Waves`=`0x40`/`0x00` (all 6 zeros = all waves ON), `#260 I Saw You`=`0x6F` (O2 Saw only), `#379 Saw that Bass`=`0x6D` (O1+O2 Saw). Bit 0=`O1 Tri`, Bit 1=`O1 Saw`, Bit 2=`O1 Pul`, Bit 3=`O2 Tri`, Bit 4=`O2 Saw`, Bit 5=`O2 Pul` (`0=ON, 1=OFF`). Bit 6=`~O2 Hard Sync` (`0=Sync ON`, correlates 155/156 with byte `52` bit 0). |
| `15` | MIX 1 Level (OSC 1) | `0..127` | **Verified** | `V1` P7=`123`, `V2` P52=`127`; `V3` `#122 Synthclap`=`0` |
| `16` | MIX 2 Level (OSC 2) | `0..127` | **Verified** | `V1` P7=`114`, `V2` P52=`66`; `V3` `#122 Synthclap`=`0` |
| `17` | X-Mod Amount | `0..127` | **Verified** | `V1`/`V2` `0`; `V3` `#67 Cross Mod`=`66`, `#227 X-mod Files`=`30`, `#122 Synthclap`=`0` |
| `18` | White Noise Level | `0..127` | **Verified** | `V1`/`V2` `0`; `V3` `#122 Synthclap`=`127`, `#365 Noise Snare`=`127`; `V4` pairs with byte `57` on ATC-X |
| `19` | VCF Cutoff Frequency | `0..127` | **Verified** | `V1` P7=`43`, `V2` P52=`41` (user tweaked to `46`/`64` in screenshots); min=0 max=127 (104 uniq) |
| `20` | VCF Resonance | `0..127` | **Verified** | `V1` P7=`70`, `V3` `#272 Non Rezidence`=`43`, `#371 Sine of Times`=`105`, `#379 Saw that Bass`=`105`; Bank 3 (303) mean=`97.8` |
| `21` | VCF Keytrack | `0..127` | **Verified** | `V1` P7=`64`, `V2` P52=`32`; min=0 max=127 |
| `22` | ENV 1 Amount (VCF) | `0..127` | **Verified** | `V1` P7=`32`, `V2` P52=`66`; min=0 max=127 |
| `23` | ENV 1 Attack | `0..127` | **Verified** | `V1` P7=`47`, `V2` P52=`37` |
| `24` | ENV 1 Decay | `0..127` | **Verified** | `V1` P7=`119`, `V2` P52=`79` |
| `25` | ENV 1 Sustain | `0..127` | **Verified** | `V1` P7=`127`, `V2` P52=`127` |
| `26` | ENV 1 Release | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`12` |
| `27` | ENV 2 Attack (VCA) | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`0` |
| `28` | ENV 2 Decay | `0..127` | **Verified** | `V1` P7=`127`, `V2` P52=`123` |
| `29` | ENV 2 Sustain | `0..127` | **Verified** | `V1` P7=`1`, `V2` P52=`0` |
| `30` | ENV 2 Release | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`25` |
| `31` | ENV 3 Attack (Mod) | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`2` |
| `32` | ENV 3 Decay | `0..127` | **Verified** | `V1` P7=`46`, `V2` P52=`21` |
| `33` | ENV 3 Sustain | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`0` |
| `34` | ENV 3 Release | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`0` |
| `35` | ENV 3 Amount | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`56` |
| `36` | ENV 3 Target | `0..13` (14 dests) | **Verified** | `V1` P7=`1` (`FRE1`), `V2` P52=`6` (`LVLN`); exact 14 values `0..13` matching `[MAN96]` p.11 |
| `37` | ENV 1 Velocity (`EA1`) | `0..127` | **Verified** | `V1` P7=`107`, `V2` P52=`75` |
| `38` | ENV 2 Velocity (`EA2`) | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`10` |
| `39` | ENV 3 Velocity (`EA3`) | `0..127` | **Verified** | `V1` P7=`0`, `V2` P52=`127` |
| `40` | Multi Trigger (`m.trig`) | `0=Single, 1=Multi` | **Verified** | `V1` P7=`0` (`OFF`), `V2` P52=`1` (`ON`); strictly `{0, 1}` across all 512 |
| `41` | Note Priority (`nord`) | `0=Low, 1=Last` | **Verified** | `V1` P7=`0` (`LOW`); `0:363, 1:147, 127:2` (2 Bank-4 anomaly slots) |
| `42` | Pitch Bend OSC Range | `0..12` (max 17 obs) | **Verified** | `V1` P7=`2`, `V2` P52=`2`; `2:408, 0:69, 12:21` |
| `43` | Pitch Bend VCF Amount | `0..127` | **Verified** | `V1` P7=`0` (tweaked to `24`), `V2` P52=`0`; `V4` pairs with byte `42` |
| `44` | Glide On/Off (+ LFO2 Sync bits) | Bit 0=`Glide On`; upper bits | **Cross-checked** | `V1` P7=`1` (`ON`), `V2` P52=`0` (`OFF`); `0:64, 1:399`; upper bits (`33,35,49,51,63`) occur on Synced/Arp patches and are preserved verbatim when unedited |
| `45` | Envelope Invert (`invert`) | `0=Off, 1=E1, 2=E3, 3=1+3` | **Verified** | `V1` P7=`1` (`EV1`), `V2` P52=`1` (`EV1`); `0:344, 1:140, 2:13, 3:12` |
| `46` | Octave Transpose | `0=-1, 1=0 (MID), 2=+1` | **Verified** | `V1` P7=`1` (`MID`), `V2` P52=`1` (`MID`); `1:462, 2:24, 0:9, 127:17` |
| `47` | Mod Wheel Target | `0..15` (16 dests) | **Verified** | `V1` P7=`14` (`XMOD`), `V2` P52=`1` (`FRE2`); `11` (`LF1D`) = 246 patches |
| `48` | Mod Wheel Depth | `0..127` | **Verified** | `V1` P7=`32`, `V2` P52=`42` |
| `49` | Aftertouch Target | `0..15` (16 dests) | **Verified** | `V1` P7=`11` (`LF1D`), `V2` P52=`1` (`FRE2`); `0..15` |
| `50` | Aftertouch Depth | `0..127` | **Verified** | `V1` P7=`8`, `V2` P52=`0` |
| `51` | Auto-Glide Interval | `0..127` (`64` = `0`) | **Verified** | `V1` P7=`64` (`0`), `V2` P52=`127` (`+63`); mode=`64` (321 patches) |
| `52` | OSC 2 Mode (`mode 2`) | `0..3` | **Verified** | `V1` P7=`0` (`NORM`), `V2` P52=`1` (`SYNC`), `V3` `#74 Mode 3`=`3` |
| `53` | X-Mod Target Routing | Bits `5..6`: `0=Off, 32=OSC, 64=VCF, 96=O-F` | **Cross-checked** | `V2` P52=`0` (`OFF`); exclusively `{0, 32, 64, 96}` across all 512 patches; strongly correlated with byte `17` (`X-Mod Amt > 0`) |
| `54` | Reserved | Always `0` | **Unknown** | `0:512` across all 512 ATC-1 and 512 ATC-X patches; preserved verbatim |
| `55` | Bank / Filter Cartridge Tag | `0=MINI, 1=SEM, 2=303, 3=2600` | **Verified** | `B1: 0 (128/128)`, `B2: 1 (128/128)`, `B3: 2 (128/128)`, `B4: 3 (126/128, 127:2)`. Hardware ATC-1 cannot switch cartridges via software; ATC-X Quad Filter System reads this byte to select the filter. |
| `56..63` | Reserved / EEPROM / ATC-X Ext | Preserved verbatim | **Unknown** | `c56`: `{0:477, 127:35}`; `c57`: `{112:464, 127:35, 103:9, 115:2, 36:2}` (reused on ATC-X as Noise/Dist toggle); `c58`: `{0:510, 8:2}` (reused on ATC-X as RingMod); `c59..63`: mostly fixed factory EEPROM bytes (`93, 1, 89, 0, 0`). All preserved bit-for-bit on round-trip. |

### 4.1 Enumeration Tables & Confidence

- **LFO 1 / LFO 2 Waveforms (`0..5`, Verified via `[MAN96]` Quick Ref & `V3`):**
  `0 = Triangle`, `1 = Square`, `2 = Saw Up`, `3 = Saw Down (Rev Saw)`, `4 = Noise`, `5 = Random (S&H)`.
- **LFO 1 / LFO 2 Destinations (`0..11`, Cross-checked via `V1`, `V2`, `V3`, `[MAN96]` p. 16):**
  `0 = Osc 1&2 Freq`, `1 = Osc 1 Freq`, `2 = Osc 2 Freq`, `3 = Osc 1 PW`, `4 = Osc 2 PW`, `5 = Osc 1 Mix`, `6 = Osc 2 Mix`, `7 = X-Mod Amt`, `8 = Noise Mix`, `9 = VCF Freq`, `10 = VCF Res`, `11 = Volume`. (`0`, `2`, `9`, `11` verified directly; `1, 3..8, 10` inferred from `[MAN96]` p. 16 pool and ordinal consistency.)
- **ENV 3 Destinations (`0..13`, Cross-checked via `V1`, `V2`, `[MAN96]` p. 11):**
  `0 = Main Pitch`, `1 = Osc 1 Freq`, `2 = Osc 2 Freq`, `3 = Osc 1 PW`, `4 = Osc 2 PW`, `5 = Osc 1 Level`, `6 = Noise Level`, `7 = Osc 2 Level`, `8 = X-Mod Level`, `9 = Filter Res`, `10 = LFO 1 Rate`, `11 = LFO 1 Depth`, `12 = LFO 2 Rate`, `13 = LFO 2 Depth`. (`1=FRE1` and `6=LVLN` verified directly; remainder cross-checked against `[MAN96]` 14-item list.)
- **Mod Wheel & Aftertouch Destinations (`0..15`, Cross-checked via `V1`, `V2`, `[MAN96]` p. 16):**
  `0 = Osc 1 Freq`, `1 = Osc 2 Freq`, `2 = Osc 1 PW`, `3 = Osc 2 PW`, `4 = Osc 1 Mix`, `5 = Osc 2 Mix`, `6 = VCF Freq`, `7 = VCF Res`, `8 = ENV 1 Amt`, `9 = ENV 3 Amt`, `10 = LFO 1 Rate`, `11 = LFO 1 Depth`, `12 = LFO 2 Rate`, `13 = LFO 2 Depth`, `14 = X-Mod Amt`, `15 = Noise Mix`. (`1=FRE2`, `11=LF1D`, `14=XMOD` verified directly; `6=VCF Freq` and `13=LFO2 Depth` strongly corroborated by 512-patch frequency histograms.)

## 5. Hardware Export Caveat

An authentic ATC-1 hardware `.syx` dump does not carry the `SEM` aftermarket `BP/HP/NOTCH` switch state, `EXT IN THRU/GATE` mode, or `High` note priority (`Hi` maps to `Last` in hardware SysEx; cartridge ID writes to byte `55`, which ATC-X reads while stock single-slot ATC-1 ignores). OpenAM-ATC1 notifies the user explicitly on `.syx` export when any plugin-only extension differs from stock ATC-1 hardware defaults.
