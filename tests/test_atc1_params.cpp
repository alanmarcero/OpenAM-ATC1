/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "../src/Atc1Params.h"

#include <cmath>
#include <cstdio>
#include <set>
#include <string>

namespace {

int gFails = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::printf("FAIL: %s\n", msg);
        ++gFails;
    }
}

} // namespace

int main() {
    using namespace atc1;

    const auto& params = allParams();
    check(params.size() == kParamCount, "ParamSpec array matches kParamCount");

    std::set<std::string> seenIds;
    std::set<uint8_t> seenCcs;

    for (size_t i = 0; i < params.size(); ++i) {
        const auto& s = params[i];
        check(static_cast<size_t>(s.id) == i, "ParamSpec index matches ParamId ordinal");
        check(s.apvtsId != nullptr && s.apvtsId[0] != '\0', "apvtsId non-empty");
        check(seenIds.insert(s.apvtsId).second, "apvtsId is unique");
        check(s.minVal < s.maxVal, "minVal < maxVal");
        check(s.defaultVal >= s.minVal && s.defaultVal <= s.maxVal, "defaultVal within [min, max]");

        if (s.nativeCc != kNoCc) {
            check(s.nativeCc <= 127u, "nativeCc <= 127");
            check(seenCcs.insert(s.nativeCc).second, "nativeCc is unique");
            check(findByNativeCc(s.nativeCc) == s.id, "findByNativeCc round-trips");
        }

        // Clamp and norm round-trip.
        check(clampParam(s, s.minVal - 50) == s.minVal, "clamp low");
        check(clampParam(s, s.maxVal + 50) == s.maxVal, "clamp high");
        check(normToParam(s, 0.0f) == s.minVal, "norm 0.0 -> minVal");
        check(normToParam(s, 1.0f) == s.maxVal, "norm 1.0 -> maxVal");
        check(normToParam(s, paramToNorm(s, s.defaultVal)) == s.defaultVal, "default norm round-trip");

        // Verify formatLed3() is strictly 1..3 chars across extremes and all discrete values.
        const int span = s.maxVal - s.minVal;
        const int step = span <= 32 ? 1 : std::max(1, span / 16);
        for (int v = s.minVal; v <= s.maxVal; v += step) {
            const std::string led = formatLed3(s.id, v);
            const std::string val = formatValue(s, v);
            const std::string opt = formatOption(s, v);
            if (led.empty() || led.size() > 3) {
                std::printf("FAIL: formatLed3(%s, %d) = '%s' (len=%zu)\n", s.apvtsId, v, led.c_str(), led.size());
                ++gFails;
            }
            for (char ch : led) {
                check(ch != '+' && ch != 'W' && ch != 'w', "formatLed3 avoids unrenderable '+' and 'W' glyphs");
            }
            check(!val.empty(), "formatValue non-empty");
            check(!opt.empty(), "formatOption non-empty");
        }
        const std::string ledMax = formatLed3(s.id, s.maxVal);
        check(!ledMax.empty() && ledMax.size() <= 3, "formatLed3(maxVal) strictly <= 3 chars");
    }

    // Verify exact 35 native ATC-1 CCs (1996 manual p. 16, including CC 74 X-Mod Amount).
    check(seenCcs.size() == 35, "Exactly 35 native ATC-1 CCs are mapped");
    static constexpr uint8_t kExpected35Ccs[35] = {
        54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
        70, 71, 72, 73, 74,
        84, 85, 86, 87, 88,
        102, 103, 104, 105, 106,
        107, 108, 109, 110, 111,
        114, 115, 116, 117,
        119
    };
    for (uint8_t cc : kExpected35Ccs) {
        check(seenCcs.count(cc) == 1, "Expected native ATC-1 CC present");
    }
    check(findByNativeCc(74) == ParamId::XModAmount, "CC 74 maps to X-Mod Amount (manual p. 16)");
    check(findByNativeCc(112) == ParamId::Count, "CC 112 unassigned on ATC-1");
    check(findByNativeCc(113) == ParamId::Count, "CC 113 unassigned on ATC-1");
    check(findByNativeCc(118) == ParamId::Count, "CC 118 unassigned on ATC-1");

    // Verify complete 50-pad front-panel mapping.
    int mappedPads = 0;
    for (int pad = 0; pad < kNumFrontPads; ++pad) {
        const int subs = padSubPressCount(pad);
        check(subs >= 1 && subs <= 3, "padSubPressCount in 1..3");
        const ParamId p0 = padToParam(pad, 0);
        if (pad == PadExitBank || pad == PadSave) {
            check(p0 == ParamId::Count, "Utility pads exit/bank and save return ParamId::Count");
            continue;
        }
        check(p0 != ParamId::Count, "Non-utility pad resolves valid ParamId");
        ++mappedPads;
        for (int s = 0; s < subs; ++s) {
            check(padToParam(pad, s) != ParamId::Count, "Multi-press sub-slot resolves valid ParamId");
            const char* banner = padSelectBannerLed3(pad, s);
            if (banner != nullptr) {
                const std::string bs(banner);
                check(bs.size() <= 3, "Pad banner <= 3 chars");
                for (char ch : bs) {
                    check(ch != '+' && ch != 'W' && ch != 'w', "Pad banner avoids '+' and 'W' glyphs");
                }
            }
        }
    }
    check(mappedPads == 48, "48 parameter pads + 2 utility pads = 50 total pads");
    check(padToParam(PadDynamics, 0) == ParamId::Env1VelSens, "DYN 1st press = EA1");
    check(padToParam(PadDynamics, 1) == ParamId::Env2VelSens, "DYN 2nd press = EA2");
    check(padToParam(PadDynamics, 2) == ParamId::Env3VelSens, "DYN 3rd press = EA3");
    check(padToParam(PadBender, 0) == ParamId::BendOscRange, "BEND 1st press = OSC");
    check(padToParam(PadBender, 1) == ParamId::BendVcfAmount, "BEND 2nd press = VCF");
    check(padToParam(PadEnv3DecRel, 0) == ParamId::Env3Decay, "ENV3 DEC 1st press = Decay");
    check(padToParam(PadEnv3DecRel, 1) == ParamId::Env3Release, "ENV3 DEC 2nd press = Release");
    check(formatValue(spec(ParamId::Osc1Pw), 0) == "10%", "PW 0 displays 10% (ATCeditor range)");
    check(formatValue(spec(ParamId::Osc1Pw), 60) == "50%", "PW 60 displays exact 50% square wave (manual p. 6)");
    check(formatValue(spec(ParamId::Osc1Pw), 127) == "90%", "PW 127 displays 90% (ATCeditor range)");
    check(formatValue(spec(ParamId::Osc2Pw), 60) == "50%", "OSC 2 PW 60 displays exact 50% square wave");
    check(spec(ParamId::MidiChannel).defaultVal == 1, "MidiChannel defaults to 1 (not OMNI)");
    check(formatLed3(ParamId::OctaveTranspose, 1) == "1", "OctaveTranspose +1 renders as '1' without '+'");
    check(padToParam(PadLfo1Targ, 1) == ParamId::Lfo1KeySync, "LFO 1 target 2nd press = Key Sync");
    check(padToParam(PadLfo2Targ, 1) == ParamId::Lfo2KeySync, "LFO 2 target 2nd press = Key Sync");
    check(std::string(kEnv3DestLong[0]) == std::string(kLfoDestLong[0]), "Unified target name: OSC 1+2 Pitch");
    check(std::string(kEnv3DestLong[5]) == std::string(kLfoDestLong[5])
          && std::string(kModDestLong[4]) == std::string(kLfoDestLong[5]), "Unified target name: X-Mod Amount");
    check(std::string(kEnv3DestLong[7]) == std::string(kLfoDestLong[8])
          && std::string(kModDestLong[7]) == std::string(kLfoDestLong[8]), "Unified target name: VCF Resonance");
    check(spec(ParamId::UnisonVoices).minVal == 2 && spec(ParamId::UnisonVoices).maxVal == 24,
          "UnisonVoices spans 2..24");
    check(formatValue(spec(ParamId::UnisonVoices), 24) == "24V"
          && formatLed3(ParamId::UnisonVoices, 24) == "24"
          && formatOption(spec(ParamId::UnisonVoices), 24) == "24 Voices",
          "UnisonVoices 24 formats cleanly across LED, pill, and option text");

    std::printf("test_atc1_params: %s (%d failures, %zu params, %zu native CCs)\n",
                gFails == 0 ? "PASSED" : "FAILED", gFails, params.size(), seenCcs.size());
    return gFails == 0 ? 0 : 1;
}
