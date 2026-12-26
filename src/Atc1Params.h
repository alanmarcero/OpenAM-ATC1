/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace atc1 {

#if defined(OPENAM_ATC1_TRADEMARK_FREE) && (OPENAM_ATC1_TRADEMARK_FREE != 0)
inline constexpr bool kTrademarkFree = true;
#endif
#if !defined(OPENAM_ATC1_TRADEMARK_FREE) || (OPENAM_ATC1_TRADEMARK_FREE == 0)
inline constexpr bool kTrademarkFree = false;
#endif

enum class ParamId : uint8_t {
    // VCO 1 (5)
    Osc1Freq = 0,
    Osc1Tri,
    Osc1Saw,
    Osc1Pul,
    Osc1Pw,
    // VCO 2 (7)
    Osc2Freq,
    Osc2Fine,
    Osc2Tri,
    Osc2Saw,
    Osc2Pul,
    Osc2Pw,
    Osc2Mode,
    // MIXER & X-MOD (7)
    Mix1,
    Mix2,
    NoiseLevel,
    ExtInLevel,
    ExtInThru,
    XModDest,
    XModAmount,
    // CARTRIDGE & VCF (6)
    CartridgeType,
    VcfCutoff,
    VcfResonance,
    VcfKeytrack,
    SemFilterMode,
    Accent303,
    // ENV 1 - VCF (7)
    Env1Amount,
    Env1Attack,
    Env1Decay,
    Env1Sustain,
    Env1Release,
    Env1Invert,
    Env1VelSens,
    // ENV 2 - VCA (6)
    Env2Attack,
    Env2Decay,
    Env2Sustain,
    Env2Release,
    Env2VelSens,
    PatchVolume,
    // ENV 3 - ASSIGNABLE (8)
    Env3Amount,
    Env3Attack,
    Env3Decay,
    Env3Sustain,
    Env3Release,
    Env3Invert,
    Env3VelSens,
    Env3Dest,
    // LFO 1 & 2 (11)
    Lfo1Rate,
    Lfo1Depth,
    Lfo1Wave,
    Lfo1Dest,
    Lfo1KeySync,
    Lfo2Rate,
    Lfo2Depth,
    Lfo2Wave,
    Lfo2Dest,
    Lfo2KeySync,
    Lfo2ClockSync,
    // PERFORMANCE: MOD, BEND, GLIDE, TRIGGER (11)
    ModWheelDest,
    ModWheelDepth,
    AftertouchDest,
    AftertouchDepth,
    BendOscRange,
    BendVcfAmount,
    GlideOn,
    GlideTime,
    AutoGlideInterval,
    MultiTrig,
    NotePriority,
    // GLOBAL (3)
    MasterTune,
    OctaveTranspose,
    MidiChannel,
    // UNISON & POLY (6)
    UnisonOn,
    UnisonPoly,
    UnisonAnalog,
    UnisonVoices,
    UnisonDetune,
    UnisonSpread,

    Count
};

inline constexpr size_t kParamCount = static_cast<size_t>(ParamId::Count);
inline constexpr uint8_t kNoCc = 0xFFu;
inline constexpr uint8_t kCartAll = 0x0Fu;
inline constexpr uint8_t kCartMini = 0x01u;
inline constexpr uint8_t kCartSem = 0x02u;
inline constexpr uint8_t kCart303 = 0x04u;
inline constexpr uint8_t kCart2600 = 0x08u;

// Matches the 5 Black Classic ATC-1 membrane pad color blocks.
enum class SectionId : uint8_t {
    Orange = 0,   // VCO 1, VCO 2, m.tune, glide
    Yellow,       // LFO 1, LFO 2, X-Mod
    Blue,         // Mixer, VCF, Volume
    CoralRed,     // Mod, Bend, Trigger, Utility, Modes
    SageGreen     // ENV 1, ENV 2, ENV 3
};

enum class GroupId : uint8_t {
    Vco1 = 0,
    Vco2,
    Mixer,
    Vcf,
    Env1,
    Env2,
    Env3,
    Lfo,
    Perf,
    Global,
    Unison,
    Count
};

inline constexpr size_t kGroupCount = static_cast<size_t>(GroupId::Count);

inline const char* groupName(GroupId g) {
    static constexpr const char* kNames[kGroupCount] = {
        "VCO 1", "VCO 2", "Mixer & X-Mod", "Cartridge & VCF",
        "ENV 1 (VCF)", "ENV 2 (VCA)", "ENV 3 (MOD)",
        "LFO 1 & 2", "Mod, Bend & Glide", "Global & SysEx", "Unison & Poly"
    };
    const size_t i = static_cast<size_t>(g);
    return i < kGroupCount ? kNames[i] : "Global";
}

enum class ControlKind : uint8_t {
    Knob = 0,
    Toggle,
    Segmented,
    Menu
};

enum class ParamFormat : uint8_t {
    Unipolar127 = 0,
    Semi63,
    Bipolar64,
    PulseWidth,
    OnOff,
    Osc2Mode,
    XModDest,
    Cartridge,
    SemMode,
    Env3Dest,
    LfoWave,
    LfoDest,
    KeySync,
    ClockSync,
    ModDest,
    Bipolar99,
    BendSt,
    AutoGlideSt,
    TrigMode,
    NotePrio,
    MasterCents,
    OctaveTrans,
    MidiCh,
    UnisonModel,
    UnisonVoices,
    Cents50,
    Percent100
};

struct ParamSpec {
    ParamId id;
    const char* apvtsId;
    GroupId groupId;
    SectionId sectionId;
    const char* fullName;
    const char* shortLabel;
    uint8_t nativeCc;
    int minVal;
    int maxVal;
    int defaultVal;
    bool bipolar;
    uint8_t cartridgeMask;
    ControlKind kind;
    ParamFormat fmt;
};

inline constexpr const char* kGroupNames[static_cast<size_t>(GroupId::Count)] = {
    "VCO 1", "VCO 2", "MIXER & X-MOD", "CARTRIDGE & VCF", "ENV 1 (VCF)",
    "ENV 2 (VCA)", "ENV 3 (MOD)", "LFO 1 & 2", "MOD / BEND / GLIDE", "GLOBAL", "UNISON & POLY"
};

inline constexpr const char* kCartridgeShort[4] = { "MINI", "SEM", "303", "2600" };
inline constexpr const char* kCartridgeNeutral[4] = { "24dB", "SVF", "DIOD", "4P24" };
inline constexpr const char* kCartridgeLong[4] = {
    "MINI (24 dB Ladder)", "S.E.M. (12 dB SVF)", "303 (24 dB Diode)", "2600 (24 dB 4072)"
};
inline constexpr const char* kCartridgeNeutralLong[4] = {
    "24dB Ladder", "12dB SVF", "24dB Diode", "24dB 4-Pole"
};

inline const char* cartridgeShortLabel(int idx) {
    const size_t i = static_cast<size_t>(std::clamp(idx, 0, 3));
    return kTrademarkFree ? kCartridgeNeutral[i] : kCartridgeShort[i];
}

inline const char* cartridgeLongLabel(int idx) {
    const size_t i = static_cast<size_t>(std::clamp(idx, 0, 3));
    return kTrademarkFree ? kCartridgeNeutralLong[i] : kCartridgeLong[i];
}

inline constexpr const char* kSemModeShort[4] = { "LP", "BP", "HP", "NTC" };
inline constexpr const char* kSemModeLed[4] = { "LP", "bP", "HP", "ntc" };
inline constexpr const char* kSemModeLong[4] = { "Low Pass (Stock)", "Band Pass (ATC-X)", "High Pass (96 Cart)", "Notch (Mod)" };
inline constexpr const char* kSemModeNeutralLong[4] = { "Low Pass (Stock)", "Band Pass (Mod)", "High Pass (Mod)", "Notch (Mod)" };

inline const char* semModeLongLabel(int idx) {
    const size_t i = static_cast<size_t>(std::clamp(idx, 0, 3));
    return kTrademarkFree ? kSemModeNeutralLong[i] : kSemModeLong[i];
}

inline constexpr const char* kOsc2ModeShort[4] = { "NORM", "SYNC", "FREE", "FR+S" };
inline constexpr const char* kOsc2ModeLong[4] = { "0: Normal", "1: Hard Sync", "2: Free Run", "3: Free + Sync" };

inline constexpr const char* kXModShort[4] = { "OFF", "OSC", "VCF", "O-F" };
inline constexpr const char* kXModLong[4] = { "Off", "OSC 1 Freq", "VCF Cutoff", "OSC + VCF" };

inline constexpr const char* kLfoWaveShort[6] = { "TRI", "SQR", "SAW", "REV", "NSE", "RND" };
inline constexpr const char* kLfoWaveLong[6] = {
    "1: Triangle", "2: Square", "3: Saw Up", "4: Saw Down", "5: Noise", "6: Random (S&H)"
};

// Verified unified hardware ordering across official ATCeditor patches & 1998 banks.
inline constexpr const char* kLfoDestShort[12] = {
    "1&2F", "O1 F", "O2 F", "O1 LV", "O2 LV", "XMOD",
    "NOIS", "VCF", "RES", "O1 PW", "O2 PW", "VOL"
};
inline constexpr const char* kLfoDestLed[12] = {
    "12F", "O1F", "O2F", "O1L", "O2L", "CrS",
    "nSE", "UCF", "rES", "O1P", "O2P", "VOL"
};
inline constexpr const char* kLfoDestLong[12] = {
    "OSC 1+2 Pitch", "OSC 1 Freq", "OSC 2 Freq", "OSC 1 Level",
    "OSC 2 Level", "X-Mod Amount", "Noise Level", "VCF Cutoff",
    "VCF Resonance", "OSC 1 PW", "OSC 2 PW", "VCA Volume"
};

// Verified unified hardware ordering across official ATCeditor patches & 1998 banks.
inline constexpr const char* kEnv3DestShort[14] = {
    "1&2F", "O1 F", "O2 F", "O1 LV", "O2 LV", "XMOD", "NOIS",
    "RES", "O1 PW", "O2 PW", "L1 R", "L1 D", "L2 R", "L2 D"
};
inline constexpr const char* kEnv3DestLed[14] = {
    "12F", "O1F", "O2F", "O1L", "O2L", "CrS", "nSE",
    "rES", "O1P", "O2P", "L1r", "L1d", "L2r", "L2d"
};
inline constexpr const char* kEnv3DestLong[14] = {
    "OSC 1+2 Pitch", "OSC 1 Freq", "OSC 2 Freq", "OSC 1 Level",
    "OSC 2 Level", "X-Mod Amount", "Noise Level", "VCF Resonance",
    "OSC 1 PW", "OSC 2 PW", "LFO 1 Rate", "LFO 1 Depth",
    "LFO 2 Rate", "LFO 2 Depth"
};

// Verified unified hardware ordering across official ATCeditor patches & 1998 banks.
inline constexpr const char* kModDestShort[16] = {
    "O1 F", "O2 F", "O1 LV", "O2 LV", "XMOD", "NOIS", "VCF", "RES",
    "O1 PW", "O2 PW", "L1 R", "L1 D", "L2 R", "L2 D", "E1 A", "E3 A"
};
inline constexpr const char* kModDestLed[16] = {
    "O1F", "O2F", "O1L", "O2L", "CrS", "nSE", "UCF", "rES",
    "O1P", "O2P", "L1r", "L1d", "L2r", "L2d", "E1A", "E3A"
};
inline constexpr const char* kModDestLong[16] = {
    "OSC 1 Freq", "OSC 2 Freq", "OSC 1 Level", "OSC 2 Level",
    "X-Mod Amount", "Noise Level", "VCF Cutoff", "VCF Resonance",
    "OSC 1 PW", "OSC 2 PW", "LFO 1 Rate", "LFO 1 Depth",
    "LFO 2 Rate", "LFO 2 Depth", "ENV 1 Amount", "ENV 3 Amount"
};

// Matches the 8 LFO 2 MIDI clock divisions in the 1996 ATC-1 manual (p. 13).
inline constexpr const char* kClockSyncShort[9] = {
    "OFF", "1/1", "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "16T"
};
inline constexpr const char* kClockSyncLed[9] = {
    "OFF", "1", "2", "4", "4-3", "8", "8-3", "16", "16t"
};
inline constexpr const char* kClockSyncLong[9] = {
    "Off (Free)", "Whole (1)", "Half (2)", "Quarter (4)",
    "Quarter Triplet (4-3)", "Eighth (8)", "Eighth Triplet (8-3)",
    "Sixteenth (16)", "Sixteenth Triplet (16-3)"
};

inline constexpr const char* kNotePrioShort[3] = { "LOW", "LAST", "HIGH" };
inline constexpr const char* kNotePrioLed[3] = { "Lo", "LSt", "Hi" };
inline constexpr const char* kNotePrioLong[3] = { "Low Note", "Last Note", "High Note" };

inline const std::array<ParamSpec, kParamCount>& allParams() {
    static constexpr std::array<ParamSpec, kParamCount> kSpecs = {{
        // VCO 1 (5)
        { ParamId::Osc1Freq, "osc1_freq", GroupId::Vco1, SectionId::Orange, "OSC 1 Frequency", "FREQ", 54, 0, 63, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Semi63 },
        { ParamId::Osc1Tri,  "osc1_tri",  GroupId::Vco1, SectionId::Orange, "OSC 1 Triangle",  "TRI",  55, 0,  1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Osc1Saw,  "osc1_saw",  GroupId::Vco1, SectionId::Orange, "OSC 1 Sawtooth",  "SAW",  56, 0,  1, 1, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Osc1Pul,  "osc1_pul",  GroupId::Vco1, SectionId::Orange, "OSC 1 Pulse",     "PUL",  57, 0,  1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Osc1Pw,   "osc1_pw",   GroupId::Vco1, SectionId::Orange, "OSC 1 Pulse Width", "PW", 58, 0, 127, 60, false, kCartAll, ControlKind::Knob, ParamFormat::PulseWidth },
        // VCO 2 (7)
        { ParamId::Osc2Freq, "osc2_freq", GroupId::Vco2, SectionId::Orange, "OSC 2 Frequency", "FREQ", 59, 0, 63, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Semi63 },
        { ParamId::Osc2Fine, "osc2_fine", GroupId::Vco2, SectionId::Orange, "OSC 2 Fine Tune", "FINE", kNoCc, 0, 127, 64, true, kCartAll, ControlKind::Knob, ParamFormat::Bipolar64 },
        { ParamId::Osc2Tri,  "osc2_tri",  GroupId::Vco2, SectionId::Orange, "OSC 2 Triangle",  "TRI",  60, 0,  1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Osc2Saw,  "osc2_saw",  GroupId::Vco2, SectionId::Orange, "OSC 2 Sawtooth",  "SAW",  61, 0,  1, 1, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Osc2Pul,  "osc2_pul",  GroupId::Vco2, SectionId::Orange, "OSC 2 Pulse",     "PUL",  62, 0,  1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Osc2Pw,   "osc2_pw",   GroupId::Vco2, SectionId::Orange, "OSC 2 Pulse Width", "PW", 63, 0, 127, 60, false, kCartAll, ControlKind::Knob, ParamFormat::PulseWidth },
        { ParamId::Osc2Mode, "osc2_mode", GroupId::Vco2, SectionId::CoralRed, "OSC 2 Mode", "MODE 2", kNoCc, 0, 3, 0, false, kCartAll, ControlKind::Segmented, ParamFormat::Osc2Mode },
        // MIXER & X-MOD (7)
        { ParamId::Mix1,       "mix_1",       GroupId::Mixer, SectionId::Blue,   "OSC 1 Mix Level", "MIX 1", 102, 0, 127, 110, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Mix2,       "mix_2",       GroupId::Mixer, SectionId::Blue,   "OSC 2 Mix Level", "MIX 2", 103, 0, 127,  90, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::NoiseLevel, "mix_noise",   GroupId::Mixer, SectionId::Blue,   "White Noise Level", "NOISE", 104, 0, 127, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::ExtInLevel, "ext_in_lvl",  GroupId::Mixer, SectionId::Blue,   "External In Level", "EXT IN", kNoCc, 0, 127, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::ExtInThru,  "ext_in_thru", GroupId::Mixer, SectionId::Blue,   "External In Gate",  "EXT GATE", kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::XModDest,   "xmod_dest",   GroupId::Mixer, SectionId::Yellow, "X-Mod Routing",     "X-MOD", kNoCc, 0, 3, 0, false, kCartAll, ControlKind::Segmented, ParamFormat::XModDest },
        { ParamId::XModAmount, "xmod_amt",    GroupId::Mixer, SectionId::Yellow, "X-Mod Amount",      "X AMT", 74, 0, 127, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        // CARTRIDGE & VCF (6)
        { ParamId::CartridgeType, "cartridge",  GroupId::Vcf, SectionId::Blue, "Filter Cartridge",  "FILTER", kNoCc, 0, 3, 0, false, kCartAll, ControlKind::Segmented, ParamFormat::Cartridge },
        { ParamId::VcfCutoff,     "vcf_cutoff", GroupId::Vcf, SectionId::Blue, "VCF Cutoff Freq",   "CUTOFF", 105, 0, 127, 84, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::VcfResonance,  "vcf_res",    GroupId::Vcf, SectionId::Blue, "VCF Resonance",     "RESO",   106, 0, 127, 24, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::VcfKeytrack,   "vcf_track",  GroupId::Vcf, SectionId::Blue, "VCF Key Tracking",  "TRACK",  kNoCc, 0, 127, 64, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::SemFilterMode, "sem_mode",   GroupId::Vcf, SectionId::Blue, kTrademarkFree ? "SVF Filter Mode" : "SEM Filter Mode",   kTrademarkFree ? "SVF" : "SEM",    kNoCc, 0, 3, 0, false, kCartSem, ControlKind::Segmented, ParamFormat::SemMode },
        { ParamId::Accent303,     "accent_303", GroupId::Vcf, SectionId::Blue, kTrademarkFree ? "Diode Accent Macro" : "303 Accent Macro",  "ACCENT", 119, 0, 127, 0, false, kCart303, ControlKind::Knob, ParamFormat::Unipolar127 },
        // ENV 1 - VCF (7)
        { ParamId::Env1Amount,  "env1_amt", GroupId::Env1, SectionId::SageGreen, "ENV 1 VCF Amount", "AMT", 107, 0, 127, 52, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env1Attack,  "env1_atk", GroupId::Env1, SectionId::SageGreen, "ENV 1 Attack",     "ATK", 108, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env1Decay,   "env1_dec", GroupId::Env1, SectionId::SageGreen, "ENV 1 Decay",      "DEC", 109, 0, 127, 56, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env1Sustain, "env1_sus", GroupId::Env1, SectionId::SageGreen, "ENV 1 Sustain",    "SUS", 110, 0, 127, 28, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env1Release, "env1_rel", GroupId::Env1, SectionId::SageGreen, "ENV 1 Release",    "REL", 111, 0, 127, 36, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env1Invert,  "env1_inv", GroupId::Env1, SectionId::CoralRed,  "ENV 1 Invert",     "INV", kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Env1VelSens, "env1_vel", GroupId::Env1, SectionId::CoralRed,  "ENV 1 Velocity",   "DYN", kNoCc, 0, 127, 48, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        // ENV 2 - VCA (6)
        { ParamId::Env2Attack,  "env2_atk",  GroupId::Env2, SectionId::SageGreen, "ENV 2 Attack",   "ATK", 114, 0, 127,   0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env2Decay,   "env2_dec",  GroupId::Env2, SectionId::SageGreen, "ENV 2 Decay",    "DEC", 115, 0, 127,  64, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env2Sustain, "env2_sus",  GroupId::Env2, SectionId::SageGreen, "ENV 2 Sustain",  "SUS", 116, 0, 127, 108, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env2Release, "env2_rel",  GroupId::Env2, SectionId::SageGreen, "ENV 2 Release",  "REL", 117, 0, 127,  32, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env2VelSens, "env2_vel",  GroupId::Env2, SectionId::CoralRed,  "ENV 2 Velocity", "DYN", kNoCc, 0, 127, 36, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::PatchVolume, "patch_vol", GroupId::Env2, SectionId::Blue,      "Patch Volume",   "VOL", kNoCc, 0, 127, 116, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        // ENV 3 - ASSIGNABLE (8)
        { ParamId::Env3Amount,  "env3_amt",  GroupId::Env3, SectionId::SageGreen, "ENV 3 Amount",   "AMT",  84, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env3Attack,  "env3_atk",  GroupId::Env3, SectionId::SageGreen, "ENV 3 Attack",   "ATK",  85, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env3Decay,   "env3_dec",  GroupId::Env3, SectionId::SageGreen, "ENV 3 Decay",    "DEC",  86, 0, 127, 46, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env3Sustain, "env3_sus",  GroupId::Env3, SectionId::SageGreen, "ENV 3 Sustain",  "SUS",  87, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env3Release, "env3_rel",  GroupId::Env3, SectionId::SageGreen, "ENV 3 Release",  "REL",  88, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env3Invert,  "env3_inv",  GroupId::Env3, SectionId::CoralRed,  "ENV 3 Invert",   "INV",  kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::Env3VelSens, "env3_vel",  GroupId::Env3, SectionId::CoralRed,  "ENV 3 Velocity", "DYN",  kNoCc, 0, 127, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Env3Dest,    "env3_dest", GroupId::Env3, SectionId::CoralRed,  "ENV 3 Target",   "DEST", kNoCc, 0, 13, 1, false, kCartAll, ControlKind::Menu, ParamFormat::Env3Dest },
        // LFO 1 & 2 (11)
        { ParamId::Lfo1Rate,      "lfo1_rate",  GroupId::Lfo, SectionId::Yellow,   "LFO 1 Rate",     "L1 RATE", 70, 0, 127, 24, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Lfo1Depth,     "lfo1_depth", GroupId::Lfo, SectionId::Yellow,   "LFO 1 Depth",    "L1 DPTH", 71, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Lfo1Wave,      "lfo1_wave",  GroupId::Lfo, SectionId::Yellow,   "LFO 1 Waveform", "L1 WAVE", kNoCc, 0, 5, 0, false, kCartAll, ControlKind::Menu, ParamFormat::LfoWave },
        { ParamId::Lfo1Dest,      "lfo1_dest",  GroupId::Lfo, SectionId::Yellow,   "LFO 1 Target",   "L1 DEST", kNoCc, 0, 11, 0, false, kCartAll, ControlKind::Menu, ParamFormat::LfoDest },
        { ParamId::Lfo1KeySync,   "lfo1_ksync", GroupId::Lfo, SectionId::Yellow,   "LFO 1 Key Sync", "L1 SYNC", kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::KeySync },
        { ParamId::Lfo2Rate,      "lfo2_rate",  GroupId::Lfo, SectionId::Yellow,   "LFO 2 Rate",     "L2 RATE", 72, 0, 127, 20, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Lfo2Depth,     "lfo2_depth", GroupId::Lfo, SectionId::Yellow,   "LFO 2 Depth",    "L2 DPTH", 73, 0, 127,  0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::Lfo2Wave,      "lfo2_wave",  GroupId::Lfo, SectionId::Yellow,   "LFO 2 Waveform", "L2 WAVE", kNoCc, 0, 5, 0, false, kCartAll, ControlKind::Menu, ParamFormat::LfoWave },
        { ParamId::Lfo2Dest,      "lfo2_dest",  GroupId::Lfo, SectionId::Yellow,   "LFO 2 Target",   "L2 DEST", kNoCc, 0, 11, 7, false, kCartAll, ControlKind::Menu, ParamFormat::LfoDest },
        { ParamId::Lfo2KeySync,   "lfo2_ksync", GroupId::Lfo, SectionId::Yellow,   "LFO 2 Key Sync", "L2 SYNC", kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::KeySync },
        { ParamId::Lfo2ClockSync, "lfo2_clk",   GroupId::Lfo, SectionId::CoralRed, "LFO 2 MIDI Clk", "CLK",     kNoCc, 0, 8, 0, false, kCartAll, ControlKind::Menu, ParamFormat::ClockSync },
        // PERFORMANCE: MOD, BEND, GLIDE, TRIGGER (11)
        { ParamId::ModWheelDest,      "mw_dest",         GroupId::Perf, SectionId::CoralRed, "Mod Wheel Target",  "MW DEST", kNoCc, 0, 15, 11, false, kCartAll, ControlKind::Menu, ParamFormat::ModDest },
        { ParamId::ModWheelDepth,     "mw_depth",        GroupId::Perf, SectionId::CoralRed, "Mod Wheel Depth",   "MW AMT",  kNoCc, -99, 99, 32, true, kCartAll, ControlKind::Knob, ParamFormat::Bipolar99 },
        { ParamId::AftertouchDest,    "at_dest",         GroupId::Perf, SectionId::CoralRed, "Aftertouch Target", "AT DEST", kNoCc, 0, 15, 6, false, kCartAll, ControlKind::Menu, ParamFormat::ModDest },
        { ParamId::AftertouchDepth,   "at_depth",        GroupId::Perf, SectionId::CoralRed, "Aftertouch Depth",  "AT AMT",  kNoCc, -99, 99, 0, true, kCartAll, ControlKind::Knob, ParamFormat::Bipolar99 },
        { ParamId::BendOscRange,      "bend_osc_range",  GroupId::Perf, SectionId::CoralRed, "Bend OSC Range",    "BEND O",  kNoCc, 0, 12, 2, false, kCartAll, ControlKind::Knob, ParamFormat::BendSt },
        { ParamId::BendVcfAmount,     "bend_vcf_amount", GroupId::Perf, SectionId::CoralRed, "Bend VCF Amount",   "BEND F",  kNoCc, 0, 127, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::GlideOn,           "glide_on",        GroupId::Perf, SectionId::Orange,   "Glide Enable",      "GLIDE",   kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::OnOff },
        { ParamId::GlideTime,         "glide_time",      GroupId::Perf, SectionId::Orange,   "Glide Rate",        "RATE",    kNoCc, 0, 127, 0, false, kCartAll, ControlKind::Knob, ParamFormat::Unipolar127 },
        { ParamId::AutoGlideInterval, "auto_glide",      GroupId::Perf, SectionId::Orange,   "Auto-Glide Int",    "AUTO",    kNoCc, -64, 63, 0, true, kCartAll, ControlKind::Knob, ParamFormat::AutoGlideSt },
        { ParamId::MultiTrig,         "m_trig",          GroupId::Perf, SectionId::CoralRed, "Trigger Mode",      "TRIG",    kNoCc, 0, 1, 0, false, kCartAll, ControlKind::Toggle, ParamFormat::TrigMode },
        { ParamId::NotePriority,      "note_prio",       GroupId::Perf, SectionId::CoralRed, "Note Priority",     "PRIO",    kNoCc, 0, 2, 1, false, kCartAll, ControlKind::Segmented, ParamFormat::NotePrio },
        // GLOBAL (3)
        { ParamId::MasterTune,      "master_tune", GroupId::Global, SectionId::Orange,   "Master Tune",      "TUNE",    kNoCc, -50, 50, 0, true, kCartAll, ControlKind::Knob, ParamFormat::MasterCents },
        { ParamId::OctaveTranspose, "oct_trans",   GroupId::Global, SectionId::Orange,   "Octave Transpose", "OCT",     kNoCc, -1, 1, 0, true, kCartAll, ControlKind::Segmented, ParamFormat::OctaveTrans },
        { ParamId::MidiChannel,     "midi_ch",     GroupId::Global, SectionId::CoralRed, "MIDI Channel",     "MIDI CH", kNoCc, 0, 16, 1, false, kCartAll, ControlKind::Menu, ParamFormat::MidiCh },
        // UNISON & POLY (6)
        { ParamId::UnisonOn,     "unison_on",     GroupId::Unison, SectionId::Yellow,    "Unison Enable",   "UNISON", kNoCc, 0,  1,   0, false, kCartAll, ControlKind::Toggle,    ParamFormat::OnOff },
        { ParamId::UnisonPoly,   "unison_poly",   GroupId::Unison, SectionId::CoralRed,  "Polyphonic Mode", "POLY",   kNoCc, 0,  1,   0, false, kCartAll, ControlKind::Toggle,    ParamFormat::OnOff },
        { ParamId::UnisonAnalog, "unison_analog", GroupId::Unison, SectionId::SageGreen, "Unison Model",    "MODEL",  kNoCc, 0,  2,   1, false, kCartAll, ControlKind::Segmented, ParamFormat::UnisonModel },
        { ParamId::UnisonVoices, "unison_voices", GroupId::Unison, SectionId::Orange,    "Unison Voices",   "VOICES", kNoCc, 2, 16,   4, false, kCartAll, ControlKind::Knob,      ParamFormat::UnisonVoices },
        { ParamId::UnisonDetune, "unison_detune", GroupId::Unison, SectionId::Orange,    "Unison Detune",   "DETUNE", kNoCc, 0, 50,  18, false, kCartAll, ControlKind::Knob,      ParamFormat::Cents50 },
        { ParamId::UnisonSpread, "unison_spread", GroupId::Unison, SectionId::Blue,      "Unison Spread",   "SPREAD", kNoCc, 0, 100, 100, false, kCartAll, ControlKind::Knob,     ParamFormat::Percent100 }
    }};
    return kSpecs;
}

inline const ParamSpec& spec(ParamId id) {
    return allParams()[static_cast<size_t>(id)];
}

// Maps ATC-1 PW (0..127, true 50% square at 60) into [0.10, 0.90] duty cycle (ATCeditor range).
inline double pwParamToDuty(double pwVal) noexcept {
    const double p = std::clamp(pwVal, 0.0, 127.0);
    if (p <= 60.0) {
        return 0.10 + (p / 60.0) * 0.40;
    }
    return 0.50 + ((p - 60.0) / 67.0) * 0.40;
}

inline int findParamByApvtsId(const char* apvtsId) {
    if (apvtsId == nullptr) return -1;
    const auto& all = allParams();
    for (size_t i = 0; i < kParamCount; ++i) {
        if (std::strcmp(all[i].apvtsId, apvtsId) == 0) return static_cast<int>(i);
    }
    return -1;
}

inline int clampParam(const ParamSpec& s, int val) {
    return std::clamp(val, s.minVal, s.maxVal);
}

inline float paramToNorm(const ParamSpec& s, int val) {
    const int span = s.maxVal - s.minVal;
    if (span <= 0) return 0.0f;
    return float(clampParam(s, val) - s.minVal) / float(span);
}

inline int normToParam(const ParamSpec& s, float norm01) {
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    const float scaled = float(s.minVal) + clamped * float(s.maxVal - s.minVal);
    return clampParam(s, static_cast<int>(std::lround(scaled)));
}

inline ParamId findByNativeCc(uint8_t cc) {
    if (cc == kNoCc) return ParamId::Count;
    for (const auto& s : allParams()) {
        if (s.nativeCc == cc) return s.id;
    }
    return ParamId::Count;
}

// Formats strictly <= 3 characters for the 2U 3-character red 7-segment display.
inline std::string formatLed3(ParamId id, int rawVal) {
    const auto& s = spec(id);
    const int v = clampParam(s, rawVal);
    char buf[16]{};

    switch (s.fmt) {
        case ParamFormat::Unipolar127:
        case ParamFormat::Semi63:
        case ParamFormat::PulseWidth:
        case ParamFormat::BendSt:
            std::snprintf(buf, sizeof(buf), "%d", v);
            return std::string(buf);
        case ParamFormat::Bipolar64: {
            const int d = v - 64;
            if (d < 0) {
                std::snprintf(buf, sizeof(buf), "-%d", std::min(99, -d));
                return std::string(buf);
            }
            std::snprintf(buf, sizeof(buf), "%d", d);
            return std::string(buf);
        }
        case ParamFormat::Bipolar99:
        case ParamFormat::AutoGlideSt:
        case ParamFormat::MasterCents: {
            if (v < 0) {
                std::snprintf(buf, sizeof(buf), "-%d", std::min(99, -v));
                return std::string(buf);
            }
            std::snprintf(buf, sizeof(buf), "%d", std::min(99, v));
            return std::string(buf);
        }
        case ParamFormat::OnOff:
            return v != 0 ? "On" : "OFF";
        case ParamFormat::Osc2Mode:
            std::snprintf(buf, sizeof(buf), "%d", v);
            return std::string(buf);
        case ParamFormat::XModDest:
            return kXModShort[static_cast<size_t>(v)];
        case ParamFormat::Cartridge: {
            static constexpr const char* kAuth[4] = { "24d", "SEn", "303", "260" };
            static constexpr const char* kFree[4] = { "24d", "SUF", "d10", "4PL" };
            return (kTrademarkFree ? kFree : kAuth)[static_cast<size_t>(v)];
        }
        case ParamFormat::SemMode:
            return kSemModeLed[static_cast<size_t>(v)];
        case ParamFormat::Env3Dest:
            return kEnv3DestLed[static_cast<size_t>(v)];
        case ParamFormat::LfoWave:
            std::snprintf(buf, sizeof(buf), "%d", v + 1);
            return std::string(buf);
        case ParamFormat::LfoDest:
            return kLfoDestLed[static_cast<size_t>(v)];
        case ParamFormat::KeySync:
            return v != 0 ? "KEY" : "FrE";
        case ParamFormat::ClockSync:
            return kClockSyncLed[static_cast<size_t>(v)];
        case ParamFormat::ModDest:
            return kModDestLed[static_cast<size_t>(v)];
        case ParamFormat::TrigMode:
            return v != 0 ? "On" : "OFF";
        case ParamFormat::NotePrio:
            return kNotePrioLed[static_cast<size_t>(v)];
        case ParamFormat::OctaveTrans:
            if (v < 0) return "-1";
            if (v > 0) return "1";
            return "0";
        case ParamFormat::MidiCh:
            if (v == 0) return "ALL";
            std::snprintf(buf, sizeof(buf), "%d", v);
            return std::string(buf);
        case ParamFormat::UnisonModel: {
            static constexpr const char* kModLed[3] = { "CLS", "A60", "AFL" };
            return kModLed[static_cast<size_t>(std::clamp(v, 0, 2))];
        }
        case ParamFormat::UnisonVoices:
        case ParamFormat::Cents50:
        case ParamFormat::Percent100:
            std::snprintf(buf, sizeof(buf), "%d", v);
            return std::string(buf);
    }
    return "0";
}

// Compact readable value string for Full Parameter Editor readout pills.
inline std::string formatValue(const ParamSpec& s, int rawVal) {
    const int v = clampParam(s, rawVal);
    char buf[24]{};

    switch (s.fmt) {
        case ParamFormat::Unipolar127:
            std::snprintf(buf, sizeof(buf), "%d", v);
            return std::string(buf);
        case ParamFormat::Semi63:
            std::snprintf(buf, sizeof(buf), "+%d", v);
            return v == 0 ? std::string("0") : std::string(buf);
        case ParamFormat::Bipolar64: {
            const int d = v - 64;
            std::snprintf(buf, sizeof(buf), "%+d", d);
            return d == 0 ? std::string("0") : std::string(buf);
        }
        case ParamFormat::PulseWidth: {
            const int pct = std::clamp(static_cast<int>(std::lround(pwParamToDuty(double(v)) * 100.0)), 10, 90);
            std::snprintf(buf, sizeof(buf), "%d%%", pct);
            return std::string(buf);
        }
        case ParamFormat::OnOff:
            return v != 0 ? "ON" : "OFF";
        case ParamFormat::Osc2Mode:
            return kOsc2ModeShort[static_cast<size_t>(v)];
        case ParamFormat::XModDest:
            return kXModShort[static_cast<size_t>(v)];
        case ParamFormat::Cartridge:
            return cartridgeShortLabel(v);
        case ParamFormat::SemMode:
            return kSemModeShort[static_cast<size_t>(v)];
        case ParamFormat::Env3Dest:
            return kEnv3DestShort[static_cast<size_t>(v)];
        case ParamFormat::LfoWave:
            return kLfoWaveShort[static_cast<size_t>(v)];
        case ParamFormat::LfoDest:
            return kLfoDestShort[static_cast<size_t>(v)];
        case ParamFormat::KeySync:
            return v != 0 ? "KEY" : "FREE";
        case ParamFormat::ClockSync:
            return kClockSyncShort[static_cast<size_t>(v)];
        case ParamFormat::ModDest:
            return kModDestShort[static_cast<size_t>(v)];
        case ParamFormat::Bipolar99:
            std::snprintf(buf, sizeof(buf), "%+d", v);
            return v == 0 ? std::string("0") : std::string(buf);
        case ParamFormat::BendSt:
            std::snprintf(buf, sizeof(buf), "%d ST", v);
            return std::string(buf);
        case ParamFormat::AutoGlideSt:
            if (v == 0) return "OFF";
            std::snprintf(buf, sizeof(buf), "%+d", v);
            return std::string(buf);
        case ParamFormat::TrigMode:
            return v != 0 ? "MULTI" : "SGL";
        case ParamFormat::NotePrio:
            return kNotePrioShort[static_cast<size_t>(v)];
        case ParamFormat::MasterCents:
            std::snprintf(buf, sizeof(buf), "%+dc", v);
            return v == 0 ? std::string("0c") : std::string(buf);
        case ParamFormat::OctaveTrans:
            if (v < 0) return "-1";
            if (v > 0) return "+1";
            return "MID";
        case ParamFormat::MidiCh:
            if (v == 0) return "OMNI";
            std::snprintf(buf, sizeof(buf), "CH %d", v);
            return std::string(buf);
        case ParamFormat::UnisonModel: {
            static constexpr const char* kModShort[3] = { "CLS", "A60", "FULL" };
            return kModShort[static_cast<size_t>(std::clamp(v, 0, 2))];
        }
        case ParamFormat::UnisonVoices:
            std::snprintf(buf, sizeof(buf), "%dV", v);
            return std::string(buf);
        case ParamFormat::Cents50:
            std::snprintf(buf, sizeof(buf), "%dc", v);
            return std::string(buf);
        case ParamFormat::Percent100:
            std::snprintf(buf, sizeof(buf), "%d%%", v);
            return std::string(buf);
    }
    return "0";
}

// Full descriptive label for DAW automation and right-click Value submenus.
inline std::string formatOption(const ParamSpec& s, int rawVal) {
    const int v = clampParam(s, rawVal);
    switch (s.fmt) {
        case ParamFormat::Osc2Mode:    return kOsc2ModeLong[static_cast<size_t>(v)];
        case ParamFormat::XModDest:    return kXModLong[static_cast<size_t>(v)];
        case ParamFormat::Cartridge:   return cartridgeLongLabel(v);
        case ParamFormat::SemMode:     return semModeLongLabel(v);
        case ParamFormat::Env3Dest:    return kEnv3DestLong[static_cast<size_t>(v)];
        case ParamFormat::LfoWave:     return kLfoWaveLong[static_cast<size_t>(v)];
        case ParamFormat::LfoDest:     return kLfoDestLong[static_cast<size_t>(v)];
        case ParamFormat::ClockSync:   return kClockSyncLong[static_cast<size_t>(v)];
        case ParamFormat::ModDest:     return kModDestLong[static_cast<size_t>(v)];
        case ParamFormat::NotePrio:    return kNotePrioLong[static_cast<size_t>(v)];
        case ParamFormat::TrigMode:    return v != 0 ? "Multi Trigger" : "Single Trigger";
        case ParamFormat::KeySync:     return v != 0 ? "Key Sync" : "Free Run";
        case ParamFormat::OctaveTrans:
            if (v < 0) return "-1 Octave";
            if (v > 0) return "+1 Octave";
            return "0 (Mid)";
        case ParamFormat::AutoGlideSt:
            if (v == 0) return "Off (Standard Glide)";
            return std::string(v > 0 ? "+" : "") + std::to_string(v) + " ST";
        case ParamFormat::MasterCents:
            if (v == 0) return "0 cents (440 Hz)";
            return std::string(v > 0 ? "+" : "") + std::to_string(v) + " cents";
        case ParamFormat::UnisonModel: {
            static constexpr const char* kModLong[3] = {
                "Classic", "Analog (60% Detune)", "Analog (Full Detune)"
            };
            return kModLong[static_cast<size_t>(std::clamp(v, 0, 2))];
        }
        case ParamFormat::UnisonVoices:
            return std::to_string(v) + " Voices";
        case ParamFormat::Cents50:
            return std::to_string(v) + " cents";
        case ParamFormat::Percent100:
            return std::to_string(v) + "%";
        default:
            return formatValue(s, v);
    }
}

// Front-panel 50 membrane pad identifiers (strictly matching face_map.json indices 0..49).
inline constexpr int kNumFrontPads = 50;

enum FrontPad : int {
    // MIDI-KYBD (0..8)
    PadMTune = 0, PadVolume, PadGlide,
    PadDynamics, PadModWhl, PadMidiClk,
    PadPressure, PadBender, PadMTrig,
    // MODULATION (9..17)
    PadLfo1Rate, PadLfo1Depth, PadLfo1Targ,
    PadLfo2Rate, PadLfo2Depth, PadLfo2Targ,
    PadXMod, PadXAmt, PadWave12,
    // PROGRAM (18..19)
    PadExitBank, PadSave,
    // OSCILLATORS (20..31)
    PadOsc1Tri, PadOsc1Saw, PadOsc1Pul, PadOsc1Freq,
    PadOsc2Tri, PadOsc2Saw, PadOsc2Pul, PadOsc2FreqTune,
    PadMix1, PadMix2, PadNoise, PadMode2,
    // FILTER (32..37)
    PadVcfFreq, PadVcfRes,
    PadVcfTrack, PadInvert,
    PadEnv1Amt, PadEnv3Amt,
    // ENVELOPES (38..49)
    PadEnv1Atk, PadEnv1Dec, PadEnv1Sus, PadEnv1Rel,
    PadEnv2Atk, PadEnv2Dec, PadEnv2Sus, PadEnv2Rel,
    PadEnv3Atk, PadEnv3DecRel, PadEnv3Sus, PadEnv3Targ
};

inline int padSubPressCount(int padIndex) {
    switch (padIndex) {
        case PadMTune:
        case PadModWhl:
        case PadPressure:
        case PadBender:
        case PadMTrig:
        case PadLfo1Targ:
        case PadLfo2Targ:
        case PadWave12:
        case PadOsc1Pul:
        case PadOsc2Pul:
        case PadOsc2FreqTune:
        case PadInvert:
        case PadEnv3DecRel:
            return 2;
        case PadGlide:
        case PadDynamics:
            return 3;
        default:
            return 1;
    }
}

// Single source of truth mapping all 50 front-panel membrane pads (+ sub-press cycle) to ParamId.
// Utility pads PadExitBank and PadSave return ParamId::Count because they drive navigation/saving.
inline ParamId padToParam(int padIndex, int subPressIndex = 0) {
    const int sub = std::max(0, subPressIndex) % padSubPressCount(padIndex);
    switch (padIndex) {
        case PadMTune:        return sub == 0 ? ParamId::MasterTune : ParamId::OctaveTranspose;
        case PadVolume:       return ParamId::PatchVolume;
        case PadGlide:
            if (sub == 0) return ParamId::GlideOn;
            if (sub == 1) return ParamId::GlideTime;
            return ParamId::AutoGlideInterval;
        case PadDynamics:
            if (sub == 0) return ParamId::Env1VelSens;
            if (sub == 1) return ParamId::Env2VelSens;
            return ParamId::Env3VelSens;
        case PadModWhl:       return sub == 0 ? ParamId::ModWheelDest : ParamId::ModWheelDepth;
        case PadMidiClk:      return ParamId::Lfo2ClockSync;
        case PadPressure:     return sub == 0 ? ParamId::AftertouchDest : ParamId::AftertouchDepth;
        case PadBender:       return sub == 0 ? ParamId::BendOscRange : ParamId::BendVcfAmount;
        case PadMTrig:        return sub == 0 ? ParamId::MultiTrig : ParamId::NotePriority;
        case PadLfo1Rate:     return ParamId::Lfo1Rate;
        case PadLfo1Depth:    return ParamId::Lfo1Depth;
        case PadLfo1Targ:     return sub == 0 ? ParamId::Lfo1Dest : ParamId::Lfo1KeySync;
        case PadLfo2Rate:     return ParamId::Lfo2Rate;
        case PadLfo2Depth:    return ParamId::Lfo2Depth;
        case PadLfo2Targ:     return sub == 0 ? ParamId::Lfo2Dest : ParamId::Lfo2KeySync;
        case PadXMod:         return ParamId::XModDest;
        case PadXAmt:         return ParamId::XModAmount;
        case PadWave12:       return sub == 0 ? ParamId::Lfo1Wave : ParamId::Lfo2Wave;
        case PadExitBank:
        case PadSave:         return ParamId::Count;
        case PadOsc1Tri:      return ParamId::Osc1Tri;
        case PadOsc1Saw:      return ParamId::Osc1Saw;
        case PadOsc1Pul:      return sub == 0 ? ParamId::Osc1Pul : ParamId::Osc1Pw;
        case PadOsc1Freq:     return ParamId::Osc1Freq;
        case PadOsc2Tri:      return ParamId::Osc2Tri;
        case PadOsc2Saw:      return ParamId::Osc2Saw;
        case PadOsc2Pul:      return sub == 0 ? ParamId::Osc2Pul : ParamId::Osc2Pw;
        case PadOsc2FreqTune: return sub == 0 ? ParamId::Osc2Freq : ParamId::Osc2Fine;
        case PadMix1:         return ParamId::Mix1;
        case PadMix2:         return ParamId::Mix2;
        case PadNoise:        return ParamId::NoiseLevel;
        case PadMode2:        return ParamId::Osc2Mode;
        case PadVcfFreq:      return ParamId::VcfCutoff;
        case PadVcfRes:       return ParamId::VcfResonance;
        case PadVcfTrack:     return ParamId::VcfKeytrack;
        case PadInvert:       return sub == 0 ? ParamId::Env1Invert : ParamId::Env3Invert;
        case PadEnv1Amt:      return ParamId::Env1Amount;
        case PadEnv3Amt:      return ParamId::Env3Amount;
        case PadEnv1Atk:      return ParamId::Env1Attack;
        case PadEnv1Dec:      return ParamId::Env1Decay;
        case PadEnv1Sus:      return ParamId::Env1Sustain;
        case PadEnv1Rel:      return ParamId::Env1Release;
        case PadEnv2Atk:      return ParamId::Env2Attack;
        case PadEnv2Dec:      return ParamId::Env2Decay;
        case PadEnv2Sus:      return ParamId::Env2Sustain;
        case PadEnv2Rel:      return ParamId::Env2Release;
        case PadEnv3Atk:      return ParamId::Env3Attack;
        case PadEnv3DecRel:   return sub == 0 ? ParamId::Env3Decay : ParamId::Env3Release;
        case PadEnv3Sus:      return ParamId::Env3Sustain;
        case PadEnv3Targ:     return ParamId::Env3Dest;
        default:              return ParamId::Count;
    }
}

// 3-character LED banner shown until encoder turn when selecting/cycling multi-press pads.
inline const char* padSelectBannerLed3(int padIndex, int subPressIndex) {
    const int sub = std::max(0, subPressIndex) % padSubPressCount(padIndex);
    if (padIndex == PadMTune) return sub == 0 ? "tun" : "OCt";
    if (padIndex == PadGlide) {
        static constexpr const char* kGld[3] = { "GLd", "rAt", "Aut" };
        return kGld[sub];
    }
    if (padIndex == PadDynamics) {
        static constexpr const char* kDyn[3] = { "EA1", "EA2", "EA3" };
        return kDyn[sub];
    }
    if (padIndex == PadModWhl) return sub == 0 ? "dSt" : "Ant";
    if (padIndex == PadPressure) return sub == 0 ? "dSt" : "Ant";
    if (padIndex == PadBender) return sub == 0 ? "OSC" : "UCF";
    if (padIndex == PadMTrig) return sub == 0 ? "trG" : "PrI";
    if (padIndex == PadLfo1Targ) return sub == 0 ? "L1t" : "L1S";
    if (padIndex == PadLfo2Targ) return sub == 0 ? "L2t" : "L2S";
    if (padIndex == PadOsc1Pul) return sub == 0 ? "PuL" : "O1P";
    if (padIndex == PadOsc2Pul) return sub == 0 ? "PuL" : "O2P";
    if (padIndex == PadInvert) return sub == 0 ? "UCF" : "En3";
    if (padIndex == PadEnv3DecRel) return sub == 0 ? "dEC" : "rEL";
    if (padIndex == PadOsc2FreqTune) return sub == 0 ? "O2F" : "FIn";
    if (padIndex == PadWave12) return sub == 0 ? "LF1" : "LF2";
    return nullptr;
}

} // namespace atc1
