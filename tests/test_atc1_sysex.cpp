/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "../sysex/Atc1Sysex.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

int gFails = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::printf("FAIL: %s\n", msg);
        ++gFails;
    }
}

std::vector<uint8_t> readBinary(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

// Builds a minimal Format 0 SMF wrapping a SysEx bank message for .mid import testing.
std::vector<uint8_t> wrapInSmf(const std::vector<uint8_t>& syx) {
    std::vector<uint8_t> track;
    // Delta 0, CC 0 = 0, CC 32 = 2 (Bank 3)
    track.push_back(0x00u); track.push_back(0xB0u); track.push_back(0x00u); track.push_back(0x00u);
    track.push_back(0x00u); track.push_back(0xB0u); track.push_back(0x20u); track.push_back(0x02u);
    // Delta 0, SysEx F0 <vlq len> <bytes after F0>
    track.push_back(0x00u);
    track.push_back(0xF0u);
    const size_t bodyLen = syx.size() - 1;
    uint8_t vlq[4]{};
    int n = 0;
    size_t v = bodyLen;
    vlq[n++] = static_cast<uint8_t>(v & 0x7Fu);
    while ((v >>= 7) > 0) vlq[n++] = static_cast<uint8_t>((v & 0x7Fu) | 0x80u);
    for (int i = n - 1; i >= 0; --i) track.push_back(vlq[i]);
    track.insert(track.end(), syx.begin() + 1, syx.end());
    // End of track
    track.push_back(0x00u); track.push_back(0xFFu); track.push_back(0x2Fu); track.push_back(0x00u);

    std::vector<uint8_t> smf = {
        'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0,
        'M', 'T', 'r', 'k',
        static_cast<uint8_t>((track.size() >> 24) & 0xFFu),
        static_cast<uint8_t>((track.size() >> 16) & 0xFFu),
        static_cast<uint8_t>((track.size() >> 8) & 0xFFu),
        static_cast<uint8_t>(track.size() & 0xFFu)
    };
    smf.insert(smf.end(), track.begin(), track.end());
    return smf;
}

} // namespace

int main(int argc, char** argv) {
    using namespace atc1;

    const std::string presetDir = argc > 1 ? std::string(argv[1]) : "presets";
    int totalPatches = 0;

    // 1. Decode and re-encode all 4 official 01.28.1998 factory banks (512 patches) byte-for-byte.
    std::vector<uint8_t> bank1Raw;
    std::array<Patch, kBankPatchCount> bank1Patches{};
    Patch bank1Patch7;

    for (int b = 1; b <= 4; ++b) {
        const std::string path = presetDir + "/atc1_factory_1998_bank" + std::to_string(b) + ".syx";
        const auto bytes = readBinary(path);
        check(bytes.size() == kBankDumpBytes, "Factory bank file is exact 8202 bytes");
        if (bytes.size() != kBankDumpBytes) continue;
        if (b == 1) bank1Raw = bytes;

        std::vector<Patch> decoded;
        check(parseSysexStream(bytes.data(), bytes.size(), decoded), "parseSysexStream succeeds on official factory bank");
        check(decoded.size() == kBankPatchCount, "Decoded bank has 128 patches");
        if (decoded.size() != kBankPatchCount) continue;

        totalPatches += static_cast<int>(decoded.size());
        std::array<Patch, kBankPatchCount> arr{};
        for (size_t i = 0; i < kBankPatchCount; ++i) {
            arr[i] = decoded[i];
            // Single-patch round-trip check using verified official 00 00 00 01 header.
            const auto single = encodeSingleSysex(arr[i]);
            check(single.size() == kSingleDumpBytes, "Single patch SysEx is 74 bytes");
            check(single[5] == 0x00u && single[6] == 0x00u && single[7] == 0x00u && single[8] == 0x01u,
                  "encodeSingleSysex emits official 00 00 00 01 header");
            std::vector<Patch> singleDec;
            check(parseSysexStream(single.data(), single.size(), singleDec) && singleDec.size() == 1,
                  "Single patch SysEx parses cleanly");
            if (singleDec.size() == 1) {
                check(singleDec[0].raw == arr[i].raw, "Single patch raw bytes round-trip bit-for-bit");
            }
        }

        const auto reencoded = encodeBankSysex(arr);
        check(reencoded == bytes, "Re-encoded 8202-byte factory bank matches original byte-for-bit");

        if (b == 1) {
            bank1Patches = arr;
            bank1Patch7 = arr[6]; // 1-based #7 "Black Bubble"
        }
    }
    check(totalPatches == 512, "All 512 official 1998 factory patches decoded and verified");

    // 2. Verify golden test vectors across official ATCeditor patches & Bass & Booty single dump.
    check(bank1Patch7.name == "Black Bubble", "Bank 1 Patch #7 name matches 1996 manual sheet");
    check(bank1Patch7.get(ParamId::GlideTime) == 13, "V1 GlideTime == 13");
    check(bank1Patch7.get(ParamId::Lfo1Rate) == 20, "V1 Lfo1Rate == 20");
    check(bank1Patch7.get(ParamId::Mix1) == 123, "V1 Mix1 == 123");
    check(bank1Patch7.get(ParamId::Mix2) == 114, "V1 Mix2 == 114");
    check(bank1Patch7.get(ParamId::Osc1Tri) == 1 && bank1Patch7.get(ParamId::Osc1Saw) == 0 && bank1Patch7.get(ParamId::Osc1Pul) == 0,
          "V1 OSC1 waves == Tri only");
    check(bank1Patch7.get(ParamId::Osc2Tri) == 0 && bank1Patch7.get(ParamId::Osc2Saw) == 1 && bank1Patch7.get(ParamId::Osc2Pul) == 0,
          "V1 OSC2 waves == Saw only");
    check(bank1Patch7.get(ParamId::Env1Attack) == 47 && bank1Patch7.get(ParamId::Env1Decay) == 119 && bank1Patch7.get(ParamId::Env1Sustain) == 127,
          "V1 ENV1 ADS == 47/119/127");
    check(bank1Patch7.get(ParamId::Env1VelSens) == 107, "V1 ENV1 Vel == 107");
    check(bank1Patch7.get(ParamId::Lfo2Dest) == 9, "V1 Lfo2Dest == O1 PW (9)");
    check(bank1Patch7.get(ParamId::NotePriority) == 1, "V1 NotePriority == LAST (raw byte 41 == 0)");
    check(bank1Patch7.get(ParamId::ModWheelDest) == 14, "V1 ModWheelDest == E1 A (14)");
    check(bank1Patch7.get(ParamId::AftertouchDest) == 11, "V1 AftertouchDest == LF1D (11)");
    check(bank1Patch7.get(ParamId::Env1Invert) == 1 && bank1Patch7.get(ParamId::Env3Invert) == 0, "V1 Invert == ENV1 only");

    // Cross-verified unedited official ATCeditor patches in Bank 1 (#4, #8, #9, #11, #28, #52, #70).
    check(bank1Patches[3].get(ParamId::Lfo1Dest) == 1 && bank1Patches[3].get(ParamId::XModDest) == 2
          && bank1Patches[3].get(ParamId::ModWheelDest) == 5 && bank1Patches[3].get(ParamId::AftertouchDest) == 13,
          "B1 #4 matches official ATCeditor vector (L1=FRE1, XMOD=VCF, MW=NOIS, AT=L2D)");
    check(bank1Patches[7].get(ParamId::NotePriority) == 0 && bank1Patches[7].get(ParamId::Lfo2Dest) == 9
          && bank1Patches[7].get(ParamId::ModWheelDest) == 11,
          "B1 #8 matches official ATCeditor vector (PRIO=LOW[b41=1], L2=PWM1, MW=L1D)");
    check(bank1Patches[8].get(ParamId::Lfo2Dest) == 9 && bank1Patches[8].get(ParamId::ModWheelDest) == 14
          && bank1Patches[8].get(ParamId::NotePriority) == 1,
          "B1 #9 matches official ATCeditor vector (L2=PWM1, MW=EA1, PRIO=LAST)");
    check(bank1Patches[10].get(ParamId::Lfo2Dest) == 2 && bank1Patches[10].get(ParamId::Env3Dest) == 8
          && bank1Patches[10].get(ParamId::AftertouchDest) == 6,
          "B1 #11 matches official ATCeditor vector (L2=FRE2, E3=PWM1, AT=VCF)");
    check(bank1Patches[27].get(ParamId::Lfo1Dest) == 7 && bank1Patches[27].get(ParamId::ModWheelDest) == 10,
          "B1 #28 Sample & Hold Me matches (L1=VCF, MW=L1R)");
    check(bank1Patches[69].get(ParamId::Lfo2Dest) == 3,
          "B1 #70 matches official ATCeditor vector (L2=LEV1)");

    // Official single-patch dump vector (Patch #0 from ATCX_BassAndBooty11.mid).
    {
        static constexpr uint8_t kOfficialSingle[kSingleDumpBytes] = {
            0xF0, 0x00, 0x00, 0x4D, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x03, 0x14, 0x00, 0x00, 0x00, 0x01, 0x05, 0x02, 0x00, 0x00, 0x08, 0x40, 0x35, 0x23, 0x31, 0x7D,
            0x2D, 0x00, 0x00, 0x18, 0x06, 0x34, 0x04, 0x08, 0x3B, 0x00, 0x16, 0x01, 0x7F, 0x0E, 0x17, 0x00,
            0x58, 0x00, 0x00, 0x26, 0x08, 0x00, 0x00, 0x77, 0x00, 0x01, 0x02, 0x04, 0x01, 0x00, 0x01, 0x0B,
            0x0E, 0x06, 0x00, 0x52, 0x03, 0x00, 0x00, 0x00, 0x00, 0x70, 0x00, 0x5D, 0x01, 0x59, 0x00, 0x00,
            0xF7
        };
        std::vector<Patch> bnbDec;
        check(parseSysexStream(kOfficialSingle, sizeof(kOfficialSingle), bnbDec) && bnbDec.size() == 1,
              "Official ATCX_BassAndBooty11 single-patch SysEx parses cleanly");
        if (bnbDec.size() == 1) {
            const auto reenc = encodeSingleSysex(bnbDec[0]);
            check(reenc.size() == sizeof(kOfficialSingle)
                  && std::memcmp(reenc.data(), kOfficialSingle, sizeof(kOfficialSingle)) == 0,
                  "Official single-patch SysEx re-encodes byte-for-byte identically");
            check(bnbDec[0].get(ParamId::NotePriority) == 0, "Official single patch b41=1 decodes as LOW priority");
            check(bnbDec[0].get(ParamId::Env3Dest) == 8, "Official single patch b36=8 decodes as ENV3->O1 PW");
        }
    }

    // LFO Key Sync bit 4 decode/encode preserves Phase Invert bit 5, and ATC-X SEM BP (byte 56) decodes cleanly.
    {
        Patch p = makeInitPatch(1); // SEM
        p.raw[3] = 0x27u; // dest=7 (VCF), keySync=0, phaseInvert(bit 5)=1
        p.raw[56] = 1u;   // ATC-X SEM BP
        Patch dec;
        check(decodePatchRaw(p.raw.data(), kRawPatchBytes, dec, 1, 0), "Decode LFO phase/sync + SEM BP patch");
        check(dec.get(ParamId::Lfo1Dest) == 7 && dec.get(ParamId::Lfo1KeySync) == 0, "Decode LFO1 dest=7, ks=0");
        check(dec.get(ParamId::SemFilterMode) == 1, "Decode ATC-X SEM BP from byte 56 == 1");
        dec.set(ParamId::Lfo1KeySync, 1);
        check(dec.raw[3] == 0x37u, "Setting Lfo1KeySync sets bit 4 while preserving dest bits and phase bit 5");
        dec.set(ParamId::NotePriority, 0);
        check(dec.raw[41] == 1u, "Setting NotePriority=LOW encodes raw byte 41 = 1");
        dec.set(ParamId::NotePriority, 1);
        check(dec.raw[41] == 0u, "Setting NotePriority=LAST encodes raw byte 41 = 0");

        // byte[44]: Legato Glide bit 1 != clock sync, 1/16 != 16T, legacy cluster untouched, P453 b44=17 -> Free.
        Patch lg = makeInitPatch(0);
        lg.raw[44] = 0x03u; // GlideOn + LegatoGlide
        Patch lgDec;
        check(decodePatchRaw(lg.raw.data(), kRawPatchBytes, lgDec, 0, 0), "Decode LegatoGlide patch");
        check(lgDec.get(ParamId::GlideOn) == 1 && lgDec.get(ParamId::Lfo2ClockSync) == 0,
              "byte[44] bit 1 (LegatoGlide) does not decode as LFO 2 clock sync");
        lgDec.set(ParamId::Lfo2ClockSync, 7);
        const uint8_t b44_16 = lgDec.raw[44];
        lgDec.set(ParamId::Lfo2ClockSync, 8);
        const uint8_t b44_16t = lgDec.raw[44];
        check((b44_16 & 0x03u) == 0x03u && (b44_16t & 0x03u) == 0x03u && b44_16 != b44_16t,
              "Lfo2ClockSync preserves GlideOn/LegatoGlide bits and keeps 1/16 distinct from 16T");
        Patch p453 = makeInitPatch(0);
        p453.raw[44] = 17u;
        Patch p453Dec;
        check(decodePatchRaw(p453.raw.data(), kRawPatchBytes, p453Dec, 0, 0)
              && p453Dec.get(ParamId::Lfo2ClockSync) == 0 && p453Dec.raw[44] == 17u,
              "ATC-X P453 byte[44]=17 decodes as Free and preserves raw byte");
        Patch leg = makeInitPatch(1);
        leg.raw[44] = 35u;
        leg.raw[59] = 111u; leg.raw[60] = 0u; leg.raw[61] = 25u; leg.raw[62] = 0u;
        Patch legDec;
        check(decodePatchRaw(leg.raw.data(), kRawPatchBytes, legDec, 1, 0)
              && legDec.get(ParamId::Lfo2ClockSync) == 0 && legDec.raw[44] == 35u,
              "Legacy EEPROM cluster decodes Lfo2ClockSync as Free without mutating byte[44]");
        leg.raw[61] = 0u; // P254 cluster [111, 0, 0, 0]
        check(decodePatchRaw(leg.raw.data(), kRawPatchBytes, legDec, 1, 0)
              && legDec.get(ParamId::Lfo2ClockSync) == 0,
              "P254 legacy EEPROM cluster [111, 0, 0, 0] decodes Lfo2ClockSync as Free");

        // raw[56] == 1 preserved on non-SEM patches when SemFilterMode is written.
        Patch nonSem = makeInitPatch(3); // 2600
        nonSem.raw[56] = 1u;
        Patch nonSemDec;
        check(decodePatchRaw(nonSem.raw.data(), kRawPatchBytes, nonSemDec, 3, 0), "Decode non-SEM raw[56]=1");
        nonSemDec.set(ParamId::SemFilterMode, 0);
        check(nonSemDec.raw[56] == 1u, "Writing SemFilterMode=0 on non-SEM patch preserves raw[56]=1");

        // Lfo1Wave / Lfo2Wave read the low 3 bits. Encode keeps the upper 5 bits.
        Patch lw = makeInitPatch(0);
        lw.raw[4] = 0x3Eu;
        lw.raw[8] = 0x39u;
        Patch lwDec;
        check(decodePatchRaw(lw.raw.data(), kRawPatchBytes, lwDec, 0, 0)
              && lwDec.get(ParamId::Lfo1Wave) == 0 && lwDec.get(ParamId::Lfo2Wave) == 1,
              "Lfo1Wave and Lfo2Wave decode the low 3 bits; 6 and 7 decode to 0");
        lwDec.set(ParamId::Lfo1Wave, 2);
        lwDec.set(ParamId::Lfo2Wave, 3);
        check(lwDec.raw[4] == 0x3Au && lwDec.raw[8] == 0x3Bu,
              "Lfo1Wave and Lfo2Wave both preserve upper 5 raw bits on encode");
        Patch lwRe;
        check(decodePatchRaw(lwDec.raw.data(), kRawPatchBytes, lwRe, 0, 0)
              && lwRe.get(ParamId::Lfo1Wave) == 2 && lwRe.get(ParamId::Lfo2Wave) == 3,
              "Lfo1Wave and Lfo2Wave edits survive a re-decode");
    }

    // 3. Single-parameter edit mutates ONLY its own byte/bit and preserves unknown/reserved bytes verbatim.
    {
        Patch p = bank1Patch7;
        p.raw[54] = 0x2Au;
        p.raw[58] = 0x3Bu;
        p.raw[63] = 0x4Cu;
        const auto before = p.raw;
        p.set(ParamId::VcfCutoff, 99);
        int changed = 0;
        for (size_t i = 0; i < kRawPatchBytes; ++i) {
            if (p.raw[i] != before[i]) {
                ++changed;
                check(i == 19, "Editing VcfCutoff mutates only raw byte 19");
            }
        }
        check(changed == 1 && p.raw[19] == 99u, "Exactly 1 byte mutated on cutoff edit");
        check(p.raw[54] == 0x2Au && p.raw[58] == 0x3Bu && p.raw[63] == 0x4Cu, "Unknown/reserved bytes preserved verbatim");

        // Bitmask edit preserves sibling waveform bits and sync bit.
        const uint8_t beforeWave = p.raw[14];
        p.set(ParamId::Osc1Saw, 1);
        check(p.raw[14] == static_cast<uint8_t>(beforeWave & ~0x02u), "Setting Osc1Saw clears only active-low bit 1");
    }

    // 4. SMF (.mid) loader extracts embedded SysEx cleanly (including Bank 2 without CC 32 + 73-byte single dump).
    if (!bank1Raw.empty()) {
        const auto smf = wrapInSmf(bank1Raw);
        std::vector<Patch> fromMid;
        check(loadSyxOrMidBuffer(smf.data(), smf.size(), fromMid) && fromMid.size() == 128,
              "SMF .mid SysEx extraction loads all 128 patches");

        // Verify SMF without CC 32 preserves embedded bank hint (Bank 2 = SEM) instead of clobbering to Bank 0.
        const auto bank2Raw = readBinary(presetDir + "/atc1_factory_1998_bank2.syx");
        if (bank2Raw.size() == kBankDumpBytes) {
            std::vector<uint8_t> track;
            // Multi-packet SMF SysEx split into 0xF0 first half + 0xF7 continuation second half (no CC 32).
            const size_t splitAt = 4096;
            auto pushVlq = [&](size_t val) {
                uint8_t vlq[4]{};
                int n = 0;
                vlq[n++] = static_cast<uint8_t>(val & 0x7Fu);
                while ((val >>= 7) > 0) vlq[n++] = static_cast<uint8_t>((val & 0x7Fu) | 0x80u);
                for (int i = n - 1; i >= 0; --i) track.push_back(vlq[i]);
            };
            track.push_back(0x00u);
            track.push_back(0xF0u);
            pushVlq(splitAt - 1);
            track.insert(track.end(), bank2Raw.begin() + 1, bank2Raw.begin() + static_cast<ptrdiff_t>(splitAt));
            track.push_back(0x00u);
            track.push_back(0xF7u);
            pushVlq(bank2Raw.size() - splitAt);
            track.insert(track.end(), bank2Raw.begin() + static_cast<ptrdiff_t>(splitAt), bank2Raw.end());
            track.push_back(0x00u); track.push_back(0xFFu); track.push_back(0x2Fu); track.push_back(0x00u);

            std::vector<uint8_t> smf2 = {
                'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0,
                'M', 'T', 'r', 'k',
                static_cast<uint8_t>((track.size() >> 24) & 0xFFu),
                static_cast<uint8_t>((track.size() >> 16) & 0xFFu),
                static_cast<uint8_t>((track.size() >> 8) & 0xFFu),
                static_cast<uint8_t>(track.size() & 0xFFu)
            };
            smf2.insert(smf2.end(), track.begin(), track.end());
            std::vector<Patch> fromMid2;
            check(loadSyxOrMidBuffer(smf2.data(), smf2.size(), fromMid2) && fromMid2.size() == 128
                  && fromMid2[0].sourceBank == 1,
                  "Multi-packet SMF without CC 32 preserves Bank 2 (SEM) bank index");
        }

        // Verify compact 73-byte single-patch SysEx variant (documented in docs/SYSEX.md).
        std::vector<uint8_t> alt73(kSingleDumpAltBytes, 0u);
        alt73[0] = 0xF0u;
        alt73[1] = kSeMfgId0;
        alt73[2] = kSeMfgId1;
        alt73[3] = kSeMfgId2;
        alt73[4] = kAtcModelId;
        alt73[5] = kCmdSingleDump;
        alt73[6] = 6u; // slot 6
        alt73[7] = 0x00u;
        std::memcpy(alt73.data() + 8, bank1Patch7.raw.data(), kRawPatchBytes);
        alt73[kSingleDumpAltBytes - 1] = 0xF7u;
        std::vector<Patch> dec73;
        check(parseSysexStream(alt73.data(), alt73.size(), dec73) && dec73.size() == 1
              && dec73[0].raw == bank1Patch7.raw,
              "Compact 73-byte single-patch SysEx variant parses losslessly");
        // Majority-vote bankHint when patch 0 has non-matching b[55], and SMF track name / track isolation / running status.
        {
            std::array<Patch, kBankPatchCount> mixed{};
            for (auto& mp : mixed) mp = makeInitPatch(2); // 303
            mixed[0].raw[55] = 0u;
            const auto mixedSyx = encodeBankSysex(mixed);
            std::vector<Patch> mixedDec;
            check(parseSysexStream(mixedSyx.data(), mixedSyx.size(), mixedDec)
                  && mixedDec.size() == kBankPatchCount && mixedDec[1].sourceBank == 2,
                  "parseSysexStream infers bankHint by majority vote instead of patch 0 alone");

            // SMF with 2 tracks: track 1 sets CC 32 = 3; track 2 has 0xFF 03 name + single patch (must not inherit bank 3 or overwrite name).
            const auto single = encodeSingleSysex(bank1Patch7);
            auto makeTrack = [](const std::vector<uint8_t>& body) {
                std::vector<uint8_t> t = {
                    'M', 'T', 'r', 'k',
                    static_cast<uint8_t>((body.size() >> 24) & 0xFFu),
                    static_cast<uint8_t>((body.size() >> 16) & 0xFFu),
                    static_cast<uint8_t>((body.size() >> 8) & 0xFFu),
                    static_cast<uint8_t>(body.size() & 0xFFu)
                };
                t.insert(t.end(), body.begin(), body.end());
                return t;
            };
            std::vector<uint8_t> t1 = { 0x00, 0xB0, 0x20, 0x03, 0x00, 0xFF, 0x2F, 0x00 };
            std::vector<uint8_t> t2 = { 0x00, 0xFF, 0x03, 0x07, 'M', 'y', ' ', 'B', 'a', 's', 's',
                                        0x00, 0xF0, static_cast<uint8_t>(single.size() - 1) };
            t2.insert(t2.end(), single.begin() + 1, single.end());
            t2.insert(t2.end(), { 0x00, 0xFF, 0x2F, 0x00 });
            std::vector<uint8_t> smf2t = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0x01, 0xE0 };
            const auto tr1 = makeTrack(t1);
            const auto tr2 = makeTrack(t2);
            smf2t.insert(smf2t.end(), tr1.begin(), tr1.end());
            smf2t.insert(smf2t.end(), tr2.begin(), tr2.end());
            std::vector<Patch> namedDec;
            check(loadSyxOrMidBuffer(smf2t.data(), smf2t.size(), namedDec) && namedDec.size() == 1
                  && namedDec[0].name == "My Bass" && namedDec[0].sourceBank == 0,
                  "SMF loader captures 0xFF 03 track name and resets pendingBank across tracks");

            // SMF 1.0: running status cleared after 0xFF meta event (stray data byte must fail parse).
            std::vector<uint8_t> badRun = { 0x00, 0xB0, 0x07, 0x64, 0x00, 0xFF, 0x01, 0x00, 0x00, 0x07, 0x50,
                                            0x00, 0xFF, 0x2F, 0x00 };
            std::vector<uint8_t> smfBadRun = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0 };
            const auto trBad = makeTrack(badRun);
            smfBadRun.insert(smfBadRun.end(), trBad.begin(), trBad.end());
            std::vector<Patch> brOut;
            check(!loadSyxOrMidBuffer(smfBadRun.data(), smfBadRun.size(), brOut),
                  "SMF loader clears running status on 0xFF meta events");
        }
    }

    // 5. Malformed, truncated, wrong manufacturer ID, and high-bit-corrupted payloads are rejected.
    {
        std::vector<Patch> bad;
        const uint8_t trunc[] = { 0xF0, 0x00, 0x00, 0x4D, 0x02, 0x01, 0x00, 0x00, 0x00, 0xF7 };
        check(!parseSysexStream(trunc, sizeof(trunc), bad), "Rejects truncated SysEx");

        auto wrongMfg = encodeSingleSysex(bank1Patch7);
        wrongMfg[3] = 0x0Eu; // wrong manufacturer ID
        check(!parseSysexStream(wrongMfg.data(), wrongMfg.size(), bad), "Rejects non-00-00-4D manufacturer ID");

        auto badDataBit = encodeSingleSysex(bank1Patch7);
        badDataBit[20] = 0x85u; // Illegal >0x7F data byte
        check(!parseSysexStream(badDataBit.data(), badDataBit.size(), bad), "Rejects >0x7F data byte");

        const uint8_t badSmf[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'X', 'X' };
        check(!loadSyxOrMidBuffer(badSmf, sizeof(badSmf), bad), "Rejects corrupted SMF");
    }

    // 6. Hardware export caveat detection.
    {
        Patch p = makeInitPatch(0);
        std::string details;
        check(!hasHardwareExportCaveats(p, details), "Stock MINI LP init patch has zero export caveats");
        p.set(ParamId::SemFilterMode, 2);
        check(hasHardwareExportCaveats(p, details) && !details.empty(), "SEM HP mode flags explicit hardware export caveat");
        Patch pAcc = makeInitPatch(0);
        pAcc.set(ParamId::Accent303, 64);
        check(hasHardwareExportCaveats(pAcc, details), "303 Accent Macro flags explicit hardware export caveat");
        Patch pUni = makeInitPatch(0);
        pUni.set(ParamId::UnisonOn, 1);
        check(hasHardwareExportCaveats(pUni, details), "Unison mode flags explicit hardware export caveat");
    }

    // 7. Zero-allocation MidiOutStreamParser: multi-block SysEx, interleaved realtime clock, running status, overflow.
    {
        MidiOutStreamParser parser;
        parser.reset();
        const uint8_t* outPtr = nullptr;
        size_t outLen = 0;

        // Interleave 0xF8 MIDI Clock inside an 8202-byte bank dump!
        int rtCount = 0;
        int syxCount = 0;
        for (size_t i = 0; i < bank1Raw.size(); ++i) {
            if (i == 100 || i == 4000) {
                const bool okRt = parser.feed(0xF8u, outPtr, outLen);
                if (okRt && outLen == 1 && outPtr[0] == 0xF8u) ++rtCount;
            }
            if (parser.feed(bank1Raw[i], outPtr, outLen)) {
                if (outLen == bank1Raw.size() && std::memcmp(outPtr, bank1Raw.data(), outLen) == 0) {
                    ++syxCount;
                }
            }
        }
        check(rtCount == 2 && syxCount == 1 && !parser.overflowed(),
              "MidiOutStreamParser reconstructs 8202-byte SysEx across interleaved 0xF8 realtime clocks");

        // Running status 3-byte CC stream.
        const uint8_t ccStream[] = { 0xB0, 105, 64, 106, 80 };
        int ccMsgs = 0;
        for (uint8_t b : ccStream) {
            if (parser.feed(b, outPtr, outLen) && outLen == 3 && outPtr[0] == 0xB0) ++ccMsgs;
        }
        check(ccMsgs == 2, "MidiOutStreamParser handles MIDI running status");

        // Overflow guard rejects oversized SysEx cleanly without crashing.
        parser.reset();
        parser.feed(0xF0u, outPtr, outLen);
        for (size_t i = 0; i < MidiOutStreamParser::kMaxSysexBytes + 128; ++i) {
            parser.feed(0x01u, outPtr, outLen);
        }
        const bool finished = parser.feed(0xF7u, outPtr, outLen);
        check(!finished && parser.overflowed(), "MidiOutStreamParser overflow guard drops oversized SysEx safely");
    }

    // 8. Verify bundled Alan M Bank A (.syx parses 128/128, preserves per-patch cartridges, 128-line names file).
    {
        const auto alanBytes = readBinary(presetDir + "/Alan_M_ATC1_Bank_A.syx");
        check(alanBytes.size() == kBankDumpBytes, "Alan M Bank A file is exact 8202 bytes");
        std::vector<Patch> alanPatches;
        check(parseSysexStream(alanBytes.data(), alanBytes.size(), alanPatches)
              && alanPatches.size() == kBankPatchCount,
              "Alan M Bank A parses 128/128 valid patches");
        if (alanPatches.size() == kBankPatchCount) {
            std::array<Patch, kBankPatchCount> alanArr{};
            std::array<int, 4> cartCounts{};
            for (size_t i = 0; i < kBankPatchCount; ++i) {
                alanArr[i] = alanPatches[i];
                const int cart = alanPatches[i].get(ParamId::CartridgeType);
                if (cart >= 0 && cart < 4) ++cartCounts[static_cast<size_t>(cart)];
            }
            check(encodeBankSysex(alanArr) == alanBytes, "Alan M Bank A re-encodes byte-for-byte");
            check(cartCounts[0] == 76 && cartCounts[1] == 27 && cartCounts[2] == 25 && cartCounts[3] == 0
                  && alanPatches[0].get(ParamId::CartridgeType) == 0
                  && alanPatches[1].get(ParamId::CartridgeType) == 1
                  && alanPatches[6].get(ParamId::CartridgeType) == 2,
                  "Alan M Bank A preserves per-patch filter cartridges (76 MINI, 27 SEM, 25 303)");
        }

        std::ifstream namesStream(presetDir + "/Alan_M_ATC1_Bank_A_names.txt");
        std::vector<std::string> alanNames;
        std::string line;
        while (std::getline(namesStream, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            alanNames.push_back(line);
        }
        bool allNonEmpty = true;
        for (const auto& nm : alanNames) {
            if (nm.empty()) allNonEmpty = false;
        }
        check(alanNames.size() == kBankPatchCount && allNonEmpty
              && alanNames[0] == "BA AlwaysMini" && alanNames[127] == "LD JP08 48 Uni",
              "Alan_M_ATC1_Bank_A_names.txt has 128 non-empty patch names");
    }

    std::printf("test_atc1_sysex: %s (%d failures, %d factory patches verified)\n",
                gFails == 0 ? "PASSED" : "FAILED", gFails, totalPatches);
    return gFails == 0 ? 0 : 1;
}
