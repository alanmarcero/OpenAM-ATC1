/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include "../src/Atc1Params.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace atc1 {

inline constexpr uint8_t kSeMfgId0 = 0x00u;
inline constexpr uint8_t kSeMfgId1 = 0x00u;
inline constexpr uint8_t kSeMfgId2 = 0x4Du;
inline constexpr uint8_t kAtcModelId = 0x02u;
inline constexpr uint8_t kCmdBankDump = 0x00u;
inline constexpr uint8_t kCountBankDump = 0x00u;   // Byte 8 = 0x00 for 128-patch bank dump (8,202 bytes)
inline constexpr uint8_t kCountSingleDump = 0x01u; // Byte 8 = 0x01 for official single-patch dump (74 bytes)
inline constexpr uint8_t kCmdSingleDump = 0x01u;   // Legacy third-party single-patch variant (accepted on decode)

inline constexpr size_t kRawPatchBytes = 64;
inline constexpr size_t kBankPatchCount = 128;
inline constexpr size_t kBankHeaderBytes = 9;
inline constexpr size_t kBankDumpBytes = kBankHeaderBytes + kBankPatchCount * kRawPatchBytes + 1; // 8202
inline constexpr size_t kSingleDumpBytes = kBankHeaderBytes + kRawPatchBytes + 1; // 74
inline constexpr size_t kSingleDumpAltBytes = 8 + kRawPatchBytes + 1; // 73 (compact 8-byte header variant)

struct Patch {
    std::array<uint8_t, kRawPatchBytes> raw{};
    std::array<int, kParamCount> params{};
    std::string name;
    int sourceBank = 0; // 0..3
    int sourceSlot = 0; // 0..127

    int get(ParamId id) const { return params[static_cast<size_t>(id)]; }
    void set(ParamId id, int val);
};

// Creates a musically balanced default init patch with clean raw bytes.
Patch makeInitPatch(int cartridge = 0);

// Decodes a 64-byte ATC-1 SysEx patch record while keeping raw bytes verbatim for lossless round-trip.
// Set `populateName = false` on the real-time audio thread to guarantee zero std::string heap allocations.
bool decodePatchRaw(const uint8_t* raw64, size_t len, Patch& outPatch,
                    int bankHint = 0, int slotHint = 0, bool populateName = true);

// Mutates only the field bits for `id` inside `patch.raw`, leaving unknown/reserved bytes untouched.
void applyParamToRaw(Patch& patch, ParamId id, int val);

// Encodes `patch.raw` verbatim into the official 74-byte Studio Electronics single-patch dump
// (F0 00 00 4D 02 00 00 00 01 <64 bytes> F7, verified against ATCX_BassAndBooty11.mid).
std::vector<uint8_t> encodeSingleSysex(const Patch& patch, int bankIdx, int slotIdx);

// Encodes 128 patches verbatim into an authentic 8,202-byte ATC-1 bank SysEx dump.
std::vector<uint8_t> encodeBankSysex(const std::array<Patch, kBankPatchCount>& bank);

// Parses a single-patch (74-byte) or full-bank (8,202-byte) SysEx message, or a stream containing several.
bool parseSysexStream(const uint8_t* data, size_t len, std::vector<Patch>& outPatches);

// Extracts all ATC-1 SysEx messages from a Standard MIDI File (.mid) or raw .syx buffer.
bool loadSyxOrMidBuffer(const uint8_t* data, size_t len, std::vector<Patch>& outPatches);

// Returns true when any plugin-only extension differs from stock ATC-1 hardware SysEx capabilities.
bool hasHardwareExportCaveats(const Patch& patch, std::string& outDetails);

// Zero-allocation streaming MIDI/SysEx parser for real-time audio-thread byte streams.
class MidiOutStreamParser {
public:
    static constexpr size_t kMaxSysexBytes = kBankDumpBytes + 64;

    void reset() noexcept;

    // Feeds one byte; returns true and populates `outMsg` when a complete message is ready.
    bool feed(uint8_t byte, const uint8_t*& outData, size_t& outLen) noexcept;

    bool overflowed() const noexcept { return overflowed_; }

private:
    std::array<uint8_t, kMaxSysexBytes> sysexBuf_{};
    std::array<uint8_t, 3> chanBuf_{};
    size_t sysexLen_ = 0;
    uint8_t runningStatus_ = 0;
    size_t chanExpected_ = 0;
    size_t chanLen_ = 0;
    bool inSysex_ = false;
    bool overflowed_ = false;
    uint8_t realtimeByte_ = 0;
};

} // namespace atc1
