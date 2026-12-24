/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "Atc1Sysex.h"
#include "Atc1FactoryNames.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace atc1 {

namespace {

bool isAll7Bit(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if ((data[i] & 0x80u) != 0u) return false;
    }
    return true;
}

bool hasAtcHeader(const uint8_t* msg, size_t len) {
    if (len < kBankHeaderBytes + 1) return false;
    if (msg[0] != 0xF0u || msg[len - 1] != 0xF7u) return false;
    if (msg[1] != kSeMfgId0 || msg[2] != kSeMfgId1 || msg[3] != kSeMfgId2) return false;
    return msg[4] == kAtcModelId;
}

int decodeDepth99(uint8_t raw127) {
    return std::clamp(static_cast<int>(std::lround(double(raw127) * 99.0 / 127.0)), 0, 99);
}

uint8_t encodeDepth127(int val99) {
    // Hardware ATC-1 SysEx stores unipolar 0..127; clamp negative plugin polarity to 0 on raw export.
    const int pos = std::clamp(val99, 0, 99);
    return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(double(pos) * 127.0 / 99.0)), 0, 127));
}

bool isLegacyEepromCluster(const uint8_t* raw64) {
    const uint8_t a = raw64[59];
    const uint8_t b = raw64[60];
    const uint8_t c = raw64[61];
    const uint8_t d = raw64[62];
    return (a == 0u && b == 12u && c == 88u && d == 102u)
        || (a == 111u && b == 0u && c == 25u && d == 0u)
        || (a == 111u && b == 0u && c == 0u && d == 0u);
}

constexpr uint8_t kClockSyncMasks[9] = {
    0x00u, 0x04u, 0x08u, 0x0Cu, 0x14u, 0x18u, 0x1Cu, 0x20u, 0x24u
};

int decodeClockSyncFromRaw44(uint8_t raw44) {
    // Bits 2..5 hold inferred LFO 2 clock sync (bit 0 = GlideOn, bit 1 = LegatoGlide).
    // 0x10 is left unmapped so ATC-X P453 (byte 44 = 17) decodes as Free.
    const uint8_t bits = static_cast<uint8_t>(raw44 & 0x3Cu);
    for (int i = 1; i < 9; ++i) {
        if (bits == kClockSyncMasks[static_cast<size_t>(i)]) return i;
    }
    return 0;
}

uint8_t encodeClockSyncMask(int clkDiv) {
    return kClockSyncMasks[static_cast<size_t>(std::clamp(clkDiv, 0, 8))];
}

int inferBankHint(const uint8_t* bankPayload, int fallback) {
    std::array<int, 4> counts{};
    for (size_t i = 0; i < kBankPatchCount; ++i) {
        const uint8_t b55 = bankPayload[i * kRawPatchBytes + 55];
        if (b55 <= 3u) {
            ++counts[static_cast<size_t>(b55)];
        }
    }
    int best = -1;
    int bestCount = 0;
    for (int b = 0; b < 4; ++b) {
        if (counts[static_cast<size_t>(b)] > bestCount) {
            bestCount = counts[static_cast<size_t>(b)];
            best = b;
        }
    }
    return best >= 0 ? best : (fallback & 3);
}

std::string trimAsciiName(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        const uint8_t ch = data[i];
        if (ch >= 0x20u && ch <= 0x7Eu) {
            out.push_back(static_cast<char>(ch));
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    size_t lead = 0;
    while (lead < out.size() && out[lead] == ' ') ++lead;
    return lead > 0 ? out.substr(lead) : out;
}

bool readVlq(const uint8_t* data, size_t len, size_t& pos, uint32_t& outVal) {
    outVal = 0;
    for (int i = 0; i < 4; ++i) {
        if (pos >= len) return false;
        const uint8_t b = data[pos++];
        outVal = (outVal << 7) | static_cast<uint32_t>(b & 0x7Fu);
        if ((b & 0x80u) == 0u) return true;
    }
    return false;
}

uint32_t readBe32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint16_t readBe16(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | uint16_t(p[1]));
}

} // namespace

void Patch::set(ParamId id, int val) {
    const auto& s = spec(id);
    const int clamped = clampParam(s, val);
    params[static_cast<size_t>(id)] = clamped;
    applyParamToRaw(*this, id, clamped);
}

Patch makeInitPatch(int cartridge) {
    Patch p;
    p.raw.fill(0u);
    // Factory EEPROM invariant defaults observed across 464/512 patches.
    p.raw[57] = 112u;
    p.raw[59] = 93u;
    p.raw[60] = 1u;
    p.raw[61] = 89u;
    // Active-low waveforms default to all off before applying defaults; sync bit 6 = 1 (off).
    p.raw[14] = 0x7Fu;

    for (size_t i = 0; i < kParamCount; ++i) {
        const auto& s = allParams()[i];
        p.params[i] = s.defaultVal;
        applyParamToRaw(p, s.id, s.defaultVal);
    }
    p.set(ParamId::CartridgeType, std::clamp(cartridge, 0, 3));
    p.name = "Init Patch";
    return p;
}

bool decodePatchRaw(const uint8_t* raw64, size_t len, Patch& outPatch,
                    int bankHint, int slotHint, bool populateName) {
    if (raw64 == nullptr || len != kRawPatchBytes) return false;
    if (!isAll7Bit(raw64, kRawPatchBytes)) return false;

    std::memcpy(outPatch.raw.data(), raw64, kRawPatchBytes);
    for (size_t i = 0; i < kParamCount; ++i) {
        outPatch.params[i] = allParams()[i].defaultVal;
    }

    auto setClamped = [&](ParamId id, int val) {
        outPatch.params[static_cast<size_t>(id)] = clampParam(spec(id), val);
    };

    setClamped(ParamId::GlideTime, raw64[0]);
    setClamped(ParamId::Lfo1Rate, raw64[1]);
    setClamped(ParamId::Lfo1Depth, raw64[2]);
    // Bytes 3 & 7: low 4 bits = LFO destination (0..11), bit 4 (0x10) = LFO Key Sync, bit 5 (0x20) = Phase Invert.
    setClamped(ParamId::Lfo1Dest, (raw64[3] & 0x0Fu) <= 11u ? int(raw64[3] & 0x0Fu) : 0);
    setClamped(ParamId::Lfo1KeySync, (raw64[3] & 0x10u) != 0u ? 1 : 0);
    setClamped(ParamId::Lfo1Wave, (raw64[4] & 0x07u) <= 5u ? int(raw64[4] & 0x07u) : 0);
    setClamped(ParamId::Lfo2Rate, raw64[5]);
    setClamped(ParamId::Lfo2Depth, raw64[6]);
    setClamped(ParamId::Lfo2Dest, (raw64[7] & 0x0Fu) <= 11u ? int(raw64[7] & 0x0Fu) : 7);
    setClamped(ParamId::Lfo2KeySync, (raw64[7] & 0x10u) != 0u ? 1 : 0);
    setClamped(ParamId::Lfo2Wave, (raw64[8] & 0x07u) <= 5u ? int(raw64[8] & 0x07u) : 0);
    setClamped(ParamId::Osc1Freq, raw64[9]);
    setClamped(ParamId::Osc2Freq, raw64[10]);
    setClamped(ParamId::Osc2Fine, raw64[11]);
    setClamped(ParamId::Osc1Pw, raw64[12]);
    setClamped(ParamId::Osc2Pw, raw64[13]);

    // Byte 14 bits 0..5 are active-low hardware CMOS switches (0 = ON, 1 = OFF).
    const uint8_t waveBits = raw64[14];
    setClamped(ParamId::Osc1Tri, (waveBits & 0x01u) == 0u ? 1 : 0);
    setClamped(ParamId::Osc1Saw, (waveBits & 0x02u) == 0u ? 1 : 0);
    setClamped(ParamId::Osc1Pul, (waveBits & 0x04u) == 0u ? 1 : 0);
    setClamped(ParamId::Osc2Tri, (waveBits & 0x08u) == 0u ? 1 : 0);
    setClamped(ParamId::Osc2Saw, (waveBits & 0x10u) == 0u ? 1 : 0);
    setClamped(ParamId::Osc2Pul, (waveBits & 0x20u) == 0u ? 1 : 0);

    setClamped(ParamId::Mix1, raw64[15]);
    setClamped(ParamId::Mix2, raw64[16]);
    setClamped(ParamId::XModAmount, raw64[17]);
    setClamped(ParamId::NoiseLevel, raw64[18]);
    setClamped(ParamId::VcfCutoff, raw64[19]);
    setClamped(ParamId::VcfResonance, raw64[20]);
    setClamped(ParamId::VcfKeytrack, raw64[21]);

    setClamped(ParamId::Env1Amount, raw64[22]);
    setClamped(ParamId::Env1Attack, raw64[23]);
    setClamped(ParamId::Env1Decay, raw64[24]);
    setClamped(ParamId::Env1Sustain, raw64[25]);
    setClamped(ParamId::Env1Release, raw64[26]);

    setClamped(ParamId::Env2Attack, raw64[27]);
    setClamped(ParamId::Env2Decay, raw64[28]);
    setClamped(ParamId::Env2Sustain, raw64[29]);
    setClamped(ParamId::Env2Release, raw64[30]);

    setClamped(ParamId::Env3Attack, raw64[31]);
    setClamped(ParamId::Env3Decay, raw64[32]);
    setClamped(ParamId::Env3Sustain, raw64[33]);
    setClamped(ParamId::Env3Release, raw64[34]);
    setClamped(ParamId::Env3Amount, raw64[35]);
    setClamped(ParamId::Env3Dest, raw64[36] <= 13u ? int(raw64[36]) : 1);

    setClamped(ParamId::Env1VelSens, raw64[37]);
    setClamped(ParamId::Env2VelSens, raw64[38]);
    setClamped(ParamId::Env3VelSens, raw64[39]);

    setClamped(ParamId::MultiTrig, raw64[40] != 0u ? 1 : 0);
    // Verified across 4 official ATCeditor patches (#4,#11,#52=LAST->0; #7=LOW->1): hardware 0=LAST, 1=LOW.
    setClamped(ParamId::NotePriority, raw64[41] == 1u ? 0 : 1);
    setClamped(ParamId::BendOscRange, raw64[42]);
    setClamped(ParamId::BendVcfAmount, raw64[43]);
    setClamped(ParamId::GlideOn, (raw64[44] & 0x01u) != 0u ? 1 : 0);
    setClamped(ParamId::Lfo2ClockSync,
               isLegacyEepromCluster(raw64) ? 0 : decodeClockSyncFromRaw44(raw64[44]));

    const uint8_t inv = raw64[45] <= 3u ? raw64[45] : 0u;
    setClamped(ParamId::Env1Invert, (inv & 0x01u) != 0u ? 1 : 0);
    setClamped(ParamId::Env3Invert, (inv & 0x02u) != 0u ? 1 : 0);

    const int oct = (raw64[46] <= 2u) ? (int(raw64[46]) - 1) : 0;
    setClamped(ParamId::OctaveTranspose, oct);

    setClamped(ParamId::ModWheelDest, raw64[47] <= 15u ? int(raw64[47]) : 11);
    setClamped(ParamId::ModWheelDepth, decodeDepth99(raw64[48]));
    setClamped(ParamId::AftertouchDest, raw64[49] <= 15u ? int(raw64[49]) : 6);
    setClamped(ParamId::AftertouchDepth, decodeDepth99(raw64[50]));
    setClamped(ParamId::AutoGlideInterval, int(raw64[51]) - 64);

    setClamped(ParamId::Osc2Mode, raw64[52] <= 3u ? int(raw64[52]) : 0);
    setClamped(ParamId::XModDest, int((raw64[53] >> 5) & 0x03u));

    const int cart = raw64[55] <= 3u ? int(raw64[55]) : std::clamp(bankHint, 0, 3);
    setClamped(ParamId::CartridgeType, cart);
    // Byte 56 = 1 selects SEM BP on ATC-X patches; all 1998 stock ATC-1 SEM patches have byte 56 in {0, 127} -> LP (0).
    setClamped(ParamId::SemFilterMode, (cart == 1 && raw64[56] == 1u) ? 1 : 0);

    outPatch.sourceBank = std::clamp(bankHint, 0, 3);
    outPatch.sourceSlot = std::clamp(slotHint, 0, 127);
    if (populateName) {
        outPatch.name = factoryPatchName(outPatch.sourceBank, outPatch.sourceSlot);
    }
    return true;
}

void applyParamToRaw(Patch& patch, ParamId id, int val) {
    const int v = clampParam(spec(id), val);
    const uint8_t u = static_cast<uint8_t>(std::clamp(v, 0, 127));
    auto setWaveBit = [&](uint8_t mask, bool on) {
        if (on) {
            patch.raw[14] = static_cast<uint8_t>(patch.raw[14] & static_cast<uint8_t>(~mask));
            return;
        }
        patch.raw[14] = static_cast<uint8_t>(patch.raw[14] | mask);
    };

    switch (id) {
        case ParamId::GlideTime:         patch.raw[0] = u; return;
        case ParamId::Lfo1Rate:          patch.raw[1] = u; return;
        case ParamId::Lfo1Depth:         patch.raw[2] = u; return;
        case ParamId::Lfo1Dest:
            patch.raw[3] = static_cast<uint8_t>((patch.raw[3] & 0xF0u) | (u & 0x0Fu));
            return;
        case ParamId::Lfo1KeySync:
            patch.raw[3] = static_cast<uint8_t>((patch.raw[3] & 0xEFu) | (v != 0 ? 0x10u : 0x00u));
            return;
        case ParamId::Lfo1Wave:          patch.raw[4] = static_cast<uint8_t>((patch.raw[4] & 0xF8u) | (u & 0x07u)); return;
        case ParamId::Lfo2Rate:          patch.raw[5] = u; return;
        case ParamId::Lfo2Depth:         patch.raw[6] = u; return;
        case ParamId::Lfo2Dest:
            patch.raw[7] = static_cast<uint8_t>((patch.raw[7] & 0xF0u) | (u & 0x0Fu));
            return;
        case ParamId::Lfo2KeySync:
            patch.raw[7] = static_cast<uint8_t>((patch.raw[7] & 0xEFu) | (v != 0 ? 0x10u : 0x00u));
            return;
        case ParamId::Lfo2Wave:          patch.raw[8] = static_cast<uint8_t>((patch.raw[8] & 0xF8u) | (u & 0x07u)); return;
        case ParamId::Osc1Freq:          patch.raw[9] = u; return;
        case ParamId::Osc2Freq:          patch.raw[10] = u; return;
        case ParamId::Osc2Fine:          patch.raw[11] = u; return;
        case ParamId::Osc1Pw:            patch.raw[12] = u; return;
        case ParamId::Osc2Pw:            patch.raw[13] = u; return;
        case ParamId::Osc1Tri:           setWaveBit(0x01u, v != 0); return;
        case ParamId::Osc1Saw:           setWaveBit(0x02u, v != 0); return;
        case ParamId::Osc1Pul:           setWaveBit(0x04u, v != 0); return;
        case ParamId::Osc2Tri:           setWaveBit(0x08u, v != 0); return;
        case ParamId::Osc2Saw:           setWaveBit(0x10u, v != 0); return;
        case ParamId::Osc2Pul:           setWaveBit(0x20u, v != 0); return;
        case ParamId::Mix1:              patch.raw[15] = u; return;
        case ParamId::Mix2:              patch.raw[16] = u; return;
        case ParamId::XModAmount:        patch.raw[17] = u; return;
        case ParamId::NoiseLevel:        patch.raw[18] = u; return;
        case ParamId::VcfCutoff:         patch.raw[19] = u; return;
        case ParamId::VcfResonance:      patch.raw[20] = u; return;
        case ParamId::VcfKeytrack:       patch.raw[21] = u; return;
        case ParamId::Env1Amount:        patch.raw[22] = u; return;
        case ParamId::Env1Attack:        patch.raw[23] = u; return;
        case ParamId::Env1Decay:         patch.raw[24] = u; return;
        case ParamId::Env1Sustain:       patch.raw[25] = u; return;
        case ParamId::Env1Release:       patch.raw[26] = u; return;
        case ParamId::Env2Attack:        patch.raw[27] = u; return;
        case ParamId::Env2Decay:         patch.raw[28] = u; return;
        case ParamId::Env2Sustain:       patch.raw[29] = u; return;
        case ParamId::Env2Release:       patch.raw[30] = u; return;
        case ParamId::Env3Attack:        patch.raw[31] = u; return;
        case ParamId::Env3Decay:         patch.raw[32] = u; return;
        case ParamId::Env3Sustain:       patch.raw[33] = u; return;
        case ParamId::Env3Release:       patch.raw[34] = u; return;
        case ParamId::Env3Amount:        patch.raw[35] = u; return;
        case ParamId::Env3Dest:          patch.raw[36] = u; return;
        case ParamId::Env1VelSens:       patch.raw[37] = u; return;
        case ParamId::Env2VelSens:       patch.raw[38] = u; return;
        case ParamId::Env3VelSens:       patch.raw[39] = u; return;
        case ParamId::MultiTrig:         patch.raw[40] = v != 0 ? 1u : 0u; return;
        case ParamId::NotePriority:      patch.raw[41] = v == 0 ? 1u : 0u; return;
        case ParamId::BendOscRange:      patch.raw[42] = u; return;
        case ParamId::BendVcfAmount:     patch.raw[43] = u; return;
        case ParamId::GlideOn:
            patch.raw[44] = static_cast<uint8_t>((patch.raw[44] & 0xFEu) | (v != 0 ? 1u : 0u));
            return;
        case ParamId::Lfo2ClockSync:
            patch.raw[44] = static_cast<uint8_t>((patch.raw[44] & 0xC3u) | encodeClockSyncMask(v));
            return;
        case ParamId::Env1Invert:
            patch.raw[45] = static_cast<uint8_t>((patch.raw[45] & 0xFEu) | (v != 0 ? 1u : 0u));
            return;
        case ParamId::Env3Invert:
            patch.raw[45] = static_cast<uint8_t>((patch.raw[45] & 0xFDu) | (v != 0 ? 2u : 0u));
            return;
        case ParamId::OctaveTranspose:
            patch.raw[46] = static_cast<uint8_t>(std::clamp(v + 1, 0, 2));
            return;
        case ParamId::ModWheelDest:      patch.raw[47] = u; return;
        case ParamId::ModWheelDepth:     patch.raw[48] = encodeDepth127(v); return;
        case ParamId::AftertouchDest:    patch.raw[49] = u; return;
        case ParamId::AftertouchDepth:   patch.raw[50] = encodeDepth127(v); return;
        case ParamId::AutoGlideInterval: patch.raw[51] = static_cast<uint8_t>(std::clamp(v + 64, 0, 127)); return;
        case ParamId::Osc2Mode:
            patch.raw[52] = u;
            setWaveBit(0x40u, (v & 1) != 0); // Bit 6 mirrors active-low hard sync gate.
            return;
        case ParamId::XModDest:
            patch.raw[53] = static_cast<uint8_t>((patch.raw[53] & 0x1Fu) | ((u & 0x03u) << 5));
            return;
        case ParamId::CartridgeType:
            patch.raw[55] = static_cast<uint8_t>(std::clamp(v, 0, 3));
            return;
        case ParamId::SemFilterMode:
            if (patch.get(ParamId::CartridgeType) != 1) return;
            if (v == 1) {
                patch.raw[56] = 1u;
                return;
            }
            if (v == 0 && patch.raw[56] == 1u) {
                patch.raw[56] = 0u;
            }
            return;
        // Global/plugin-only parameters do not map into the 64-byte hardware patch record.
        case ParamId::ExtInLevel:
        case ParamId::ExtInThru:
        case ParamId::Accent303:
        case ParamId::PatchVolume:
        case ParamId::MasterTune:
        case ParamId::MidiChannel:
        case ParamId::UnisonOn:
        case ParamId::UnisonPoly:
        case ParamId::UnisonAnalog:
        case ParamId::UnisonVoices:
        case ParamId::UnisonDetune:
        case ParamId::UnisonSpread:
        case ParamId::Count:
            return;
    }
}

std::vector<uint8_t> encodeSingleSysex(const Patch& patch) {
    // Verified official 74-byte ATC-1 single-patch dump header (ATCX_BassAndBooty11.mid):
    // F0 00 00 4D 02 00 00 00 01 <64 raw bytes> F7.
    std::vector<uint8_t> out(kSingleDumpBytes, 0u);
    out[0] = 0xF0u;
    out[1] = kSeMfgId0;
    out[2] = kSeMfgId1;
    out[3] = kSeMfgId2;
    out[4] = kAtcModelId;
    out[5] = kCmdBankDump;
    out[6] = 0x00u;
    out[7] = 0x00u;
    out[8] = kCountSingleDump;
    std::memcpy(out.data() + kBankHeaderBytes, patch.raw.data(), kRawPatchBytes);
    out[kSingleDumpBytes - 1] = 0xF7u;
    return out;
}

std::vector<uint8_t> encodeBankSysex(const std::array<Patch, kBankPatchCount>& bank) {
    std::vector<uint8_t> out(kBankDumpBytes, 0u);
    out[0] = 0xF0u;
    out[1] = kSeMfgId0;
    out[2] = kSeMfgId1;
    out[3] = kSeMfgId2;
    out[4] = kAtcModelId;
    out[5] = kCmdBankDump;
    out[6] = 0x00u;
    out[7] = 0x00u;
    out[8] = 0x00u;
    for (size_t i = 0; i < kBankPatchCount; ++i) {
        std::memcpy(out.data() + kBankHeaderBytes + i * kRawPatchBytes,
                    bank[i].raw.data(), kRawPatchBytes);
    }
    out[kBankDumpBytes - 1] = 0xF7u;
    return out;
}

bool parseSysexStream(const uint8_t* data, size_t len, std::vector<Patch>& outPatches) {
    if (data == nullptr || len < kSingleDumpAltBytes) return false;

    size_t pos = 0;
    int bankCounter = 0;
    size_t added = 0;

    while (pos < len) {
        if (data[pos] != 0xF0u) {
            ++pos;
            continue;
        }
        size_t end = pos + 1;
        while (end < len && data[end] != 0xF7u) {
            if ((data[end] & 0x80u) != 0u) break;
            ++end;
        }
        if (end >= len || data[end] != 0xF7u) {
            pos = end;
            continue;
        }
        const size_t msgLen = end - pos + 1;
        const uint8_t* msg = data + pos;
        pos = end + 1;

        if (!hasAtcHeader(msg, msgLen)) continue;

        if (msgLen == kBankDumpBytes && msg[5] == kCmdBankDump && msg[8] == kCountBankDump) {
            const int bankHint = inferBankHint(msg + kBankHeaderBytes, bankCounter);
            for (size_t i = 0; i < kBankPatchCount; ++i) {
                Patch p;
                if (!decodePatchRaw(msg + kBankHeaderBytes + i * kRawPatchBytes, kRawPatchBytes, p, bankHint, int(i))) {
                    return false;
                }
                outPatches.push_back(std::move(p));
                ++added;
            }
            ++bankCounter;
            continue;
        }

        // Official 74-byte ATC-1 single-patch dump: F0 00 00 4D 02 00 00 00 01 <64B> F7.
        if (msgLen == kSingleDumpBytes && msg[5] == kCmdBankDump && msg[8] == kCountSingleDump) {
            Patch p;
            const int bHint = msg[kBankHeaderBytes + 55] <= 3u ? int(msg[kBankHeaderBytes + 55]) : 0;
            const int sHint = msg[7] <= 127u ? int(msg[7]) : 0;
            if (!decodePatchRaw(msg + kBankHeaderBytes, kRawPatchBytes, p, bHint, sHint)) return false;
            outPatches.push_back(std::move(p));
            ++added;
            continue;
        }

        // Legacy 74-byte single-patch variant (msg[5] == 0x01) accepted for interoperability.
        if (msgLen == kSingleDumpBytes && msg[5] == kCmdSingleDump) {
            Patch p;
            const int bHint = msg[6] <= 3u ? int(msg[6]) : 0;
            const int sHint = msg[7] <= 127u ? int(msg[7]) : 0;
            if (!decodePatchRaw(msg + kBankHeaderBytes, kRawPatchBytes, p, bHint, sHint)) return false;
            outPatches.push_back(std::move(p));
            ++added;
            continue;
        }

        // Compact 73-byte single-patch variant (msg[5] == 0x01) accepted for interoperability.
        if (msgLen == kSingleDumpAltBytes && msg[5] == kCmdSingleDump) {
            Patch p;
            const int sHint = msg[6] <= 127u ? int(msg[6]) : 0;
            const int bHint = msg[8 + 55] <= 3u ? int(msg[8 + 55]) : 0;
            if (!decodePatchRaw(msg + 8, kRawPatchBytes, p, bHint, sHint)) return false;
            outPatches.push_back(std::move(p));
            ++added;
        }
    }
    return added > 0;
}

bool loadSyxOrMidBuffer(const uint8_t* data, size_t len, std::vector<Patch>& outPatches) {
    if (data == nullptr || len < 14) return false;
    if (std::memcmp(data, "MThd", 4) != 0) {
        return parseSysexStream(data, len, outPatches);
    }

    const uint32_t hdrLen = readBe32(data + 4);
    if (hdrLen < 6 || 8 + hdrLen > len) return false;
    const uint16_t numTracks = readBe16(data + 10);

    size_t pos = 8 + hdrLen;
    std::vector<uint8_t> extracted;
    bool assemblingSysex = false;
    size_t added = 0;

    for (uint16_t t = 0; t < numTracks; ++t) {
        if (pos + 8 > len || std::memcmp(data + pos, "MTrk", 4) != 0) return false;
        const uint32_t trackLen = readBe32(data + pos + 4);
        const size_t trackEnd = pos + 8 + trackLen;
        if (trackEnd > len) return false;

        size_t p = pos + 8;
        uint8_t running = 0;
        int pendingBank = -1;
        std::string trackName;
        assemblingSysex = false;
        extracted.clear();
        while (p < trackEnd) {
            uint32_t delta = 0;
            if (!readVlq(data, trackEnd, p, delta)) return false;
            if (p >= trackEnd) break;

            uint8_t st = data[p];
            if (st == 0xF0u || st == 0xF7u) {
                running = 0;
                ++p;
                uint32_t mlen = 0;
                if (!readVlq(data, trackEnd, p, mlen)) return false;
                if (p + mlen > trackEnd) return false;
                if (st == 0xF0u) {
                    extracted.clear();
                    extracted.push_back(0xF0u);
                    assemblingSysex = true;
                }
                if (st == 0xF7u && !assemblingSysex) {
                    extracted.clear();
                }
                extracted.insert(extracted.end(), data + p, data + p + mlen);
                p += mlen;
                const bool complete = !extracted.empty() && extracted.back() == 0xF7u;
                if (!complete) continue;
                assemblingSysex = false;
                const size_t before = outPatches.size();
                if (parseSysexStream(extracted.data(), extracted.size(), outPatches)) {
                    const size_t count = outPatches.size() - before;
                    const bool isSingle = (count == 1);
                    for (size_t k = before; k < outPatches.size(); ++k) {
                        const bool bankChanged = pendingBank >= 0 && pendingBank <= 3
                            && outPatches[k].sourceBank != pendingBank;
                        if (bankChanged) {
                            outPatches[k].sourceBank = pendingBank;
                        }
                        if (isSingle && !trackName.empty()) {
                            outPatches[k].name = trackName;
                            continue;
                        }
                        if (bankChanged && (!isSingle || outPatches[k].name.empty())) {
                            outPatches[k].name = factoryPatchName(pendingBank, outPatches[k].sourceSlot);
                        }
                    }
                    added += count;
                }
                extracted.clear();
                continue;
            }

            if (st == 0xFFu) {
                running = 0;
                if (p + 2 > trackEnd) return false;
                const uint8_t metaType = data[p + 1];
                p += 2;
                uint32_t mlen = 0;
                if (!readVlq(data, trackEnd, p, mlen)) return false;
                if (p + mlen > trackEnd) return false;
                if (metaType == 0x03u && mlen > 0) {
                    const auto trimmed = trimAsciiName(data + p, mlen);
                    if (!trimmed.empty()) {
                        trackName = trimmed;
                    }
                }
                p += mlen;
                continue;
            }

            if ((st & 0x80u) != 0u) {
                running = st;
                ++p;
            }
            if (running == 0u) return false;
            const uint8_t kind = static_cast<uint8_t>(running & 0xF0u);
            if (kind == 0xC0u || kind == 0xD0u) {
                if (p + 1 > trackEnd) return false;
                ++p;
                continue;
            }
            if (p + 2 > trackEnd) return false;
            const uint8_t d1 = data[p];
            const uint8_t d2 = data[p + 1];
            p += 2;
            if (kind == 0xB0u && d1 == 32u && d2 <= 3u) {
                pendingBank = int(d2);
            }
        }
        pos = trackEnd;
    }
    return added > 0;
}

bool hasHardwareExportCaveats(const Patch& patch, std::string& outDetails) {
    outDetails.clear();
    const char* extModel = kTrademarkFree ? "quad-filter hardware" : "ATC-X";
    const char* stockModel = kTrademarkFree ? "1996 hardware" : "1996 ATC-1";
    const char* svfName = kTrademarkFree ? "12dB SVF" : "SEM";
    const char* accentName = kTrademarkFree ? "Diode Accent Macro (CC 119)" : "303 Accent Macro (CC 119)";
    if (patch.get(ParamId::CartridgeType) != 0) {
        outDetails += std::string("Active Filter Cartridge (")
                    + cartridgeShortLabel(patch.get(ParamId::CartridgeType))
                    + ", written to byte 55 for " + extModel + "); ";
    }
    if (patch.get(ParamId::SemFilterMode) != 0) {
        outDetails += std::string(svfName) + " BP/HP/Notch mode (BP written to byte 56 for "
                    + extModel + "; LP/HP on " + stockModel + " external cartridge, LP/BP on "
                    + extModel + "); ";
    }
    if (patch.get(ParamId::ExtInLevel) != 0) {
        outDetails += "EXT IN Level; ";
    }
    if (patch.get(ParamId::ExtInThru) != 0) {
        outDetails += "EXT IN GATE hold mode; ";
    }
    if (patch.get(ParamId::Accent303) != 0) {
        outDetails += std::string(accentName) + "; ";
    }
    if (patch.get(ParamId::NotePriority) == 2) {
        outDetails += "High note priority (exported as Last); ";
    }
    if (patch.get(ParamId::ModWheelDepth) < 0 || patch.get(ParamId::AftertouchDepth) < 0) {
        outDetails += "Negative Mod Wheel / Aftertouch polarity; ";
    }
    if (patch.get(ParamId::UnisonOn) != 0 || patch.get(ParamId::UnisonPoly) != 0) {
        outDetails += "Multi-voice Unison / Poly mode; ";
    }
    if (outDetails.size() >= 2) {
        outDetails.resize(outDetails.size() - 2);
    }
    return !outDetails.empty();
}

void MidiOutStreamParser::reset() noexcept {
    sysexLen_ = 0;
    runningStatus_ = 0;
    chanExpected_ = 0;
    chanLen_ = 0;
    inSysex_ = false;
    overflowed_ = false;
}

bool MidiOutStreamParser::feed(uint8_t byte, const uint8_t*& outData, size_t& outLen) noexcept {
    outData = nullptr;
    outLen = 0;

    // Interleaved MIDI Realtime messages (0xF8..0xFF) never disturb running status or SysEx state.
    if (byte >= 0xF8u) {
        realtimeByte_ = byte;
        outData = &realtimeByte_;
        outLen = 1;
        return true;
    }

    if (byte == 0xF0u) {
        inSysex_ = true;
        overflowed_ = false;
        sysexLen_ = 0;
        sysexBuf_[sysexLen_++] = 0xF0u;
        runningStatus_ = 0;
        chanLen_ = 0;
        chanExpected_ = 0;
        return false;
    }

    if (byte == 0xF7u) {
        if (!inSysex_) return false;
        inSysex_ = false;
        if (overflowed_ || sysexLen_ >= kMaxSysexBytes) {
            overflowed_ = true;
            sysexLen_ = 0;
            return false;
        }
        sysexBuf_[sysexLen_++] = 0xF7u;
        outData = sysexBuf_.data();
        outLen = sysexLen_;
        sysexLen_ = 0;
        return true;
    }

    if (inSysex_) {
        if ((byte & 0x80u) != 0u) {
            // Non-realtime status aborts incomplete SysEx cleanly.
            inSysex_ = false;
            sysexLen_ = 0;
        }
        if (inSysex_) {
            if (sysexLen_ + 1 >= kMaxSysexBytes) {
                overflowed_ = true;
                return false;
            }
            sysexBuf_[sysexLen_++] = byte;
            return false;
        }
    }

    if ((byte & 0x80u) != 0u) {
        if (byte >= 0xF0u) {
            runningStatus_ = 0;
            chanLen_ = 0;
            chanExpected_ = 0;
            return false;
        }
        runningStatus_ = byte;
        const uint8_t kind = static_cast<uint8_t>(byte & 0xF0u);
        chanExpected_ = (kind == 0xC0u || kind == 0xD0u) ? 2 : 3;
        chanBuf_[0] = byte;
        chanLen_ = 1;
        return false;
    }

    if (runningStatus_ == 0u || chanExpected_ == 0u) return false;

    if (chanLen_ == 0u) {
        chanBuf_[0] = runningStatus_;
        chanLen_ = 1;
    }
    chanBuf_[chanLen_++] = byte;
    if (chanLen_ < chanExpected_) return false;

    outData = chanBuf_.data();
    outLen = chanLen_;
    chanLen_ = 0;
    return true;
}

} // namespace atc1
