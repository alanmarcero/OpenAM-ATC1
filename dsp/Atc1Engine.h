/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include "../src/Atc1Params.h"
#include "../sysex/Atc1Sysex.h"
#include "AnalogUnison.h"
#include "Atc1Filters.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace atc1 {

class ExpAdsr {
public:
    enum class Stage : uint8_t { Idle = 0, Attack, Decay, Sustain, Release };

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        for (int i = 0; i < 128; ++i) {
            const double t = paramToSeconds(i);
            const double samples = std::max(1.0, t * sampleRate_);
            atkAlpha_[static_cast<size_t>(i)] = 1.0 - std::exp(-1.6094 / samples);
            decAlpha_[static_cast<size_t>(i)] = 1.0 - std::exp(-4.605 / samples);
        }
        susAlpha_ = 1.0 - std::exp(-1.0 / std::max(1.0, 0.006 * sampleRate_));
        tablesReady_ = true;
    }
    void reset() {
        stage_ = Stage::Idle;
        value_ = 0.0;
    }

    void trigger(bool retrigger) {
        if (retrigger || stage_ == Stage::Idle || stage_ == Stage::Release) {
            stage_ = Stage::Attack;
        }
    }

    void release() {
        if (stage_ != Stage::Idle) {
            stage_ = Stage::Release;
        }
    }

    bool isActive() const noexcept { return stage_ != Stage::Idle; }
    double currentValue() const noexcept { return value_; }

    // Time mapping: 0..127 -> 1 ms .. 15 s (ATC-1 manual p. ii), anchored to ATC-1 demo measurements
    // (19:50ms, 30:155ms, 35:180ms, 42:230ms, 45:245ms, 58:1.10s) and shaped with OpenAM-01 decayTau on [58..127].
    static double paramToSeconds(int val0to127) {
        static const std::array<double, 128> lut = [] {
            static constexpr double kShDec[33] = {
                0.0014, 0.0278, 0.0376, 0.0471, 0.0563, 0.0692, 0.0850, 0.1034, 0.1264,
                0.1597, 0.2049, 0.2828, 0.3646, 0.3993, 0.4306, 0.4678, 0.5100, 0.5572,
                0.6087, 0.6673, 0.7316, 0.8149, 0.9089, 1.0137, 1.1306, 1.2688, 1.4247,
                1.5999, 1.7965, 2.1155, 2.5056, 2.9677, 3.5150
            };
            auto shAt = [](double idx) {
                const double p = std::clamp(idx / 127.0, 0.0, 1.0) * 32.0;
                const int i0 = std::min(31, int(p));
                const double f = p - double(i0);
                return kShDec[i0] + f * (kShDec[i0 + 1] - kShDec[i0]);
            };
            static constexpr int kAx[7] = { 0, 19, 30, 35, 42, 45, 58 };
            static constexpr double kAy[7] = { 0.001, 0.050, 0.155, 0.180, 0.230, 0.245, 1.100 };
            const double logSh58 = std::log(shAt(58.0));
            const double logSh127 = std::log(shAt(127.0));
            std::array<double, 128> a{};
            for (int i = 0; i < 128; ++i) {
                if (i >= 58) {
                    const double u = (std::log(shAt(double(i))) - logSh58) / (logSh127 - logSh58);
                    a[static_cast<size_t>(i)] = std::exp(std::log(1.100) + u * (std::log(15.0) - std::log(1.100)));
                    continue;
                }
                int seg = 0;
                while (seg < 5 && i > kAx[seg + 1]) ++seg;
                const double u = double(i - kAx[seg]) / double(kAx[seg + 1] - kAx[seg]);
                a[static_cast<size_t>(i)] = std::exp(std::log(kAy[seg]) + u * (std::log(kAy[seg + 1]) - std::log(kAy[seg])));
            }
            return a;
        }();
        return lut[static_cast<size_t>(std::clamp(val0to127, 0, 127))];
    }

    double stepState(Stage& stage, double& value, int atk, int dec, int sus, int rel) const noexcept {
        if (stage == Stage::Idle) {
            value = 0.0;
            return 0.0;
        }
        const double susLvl = std::clamp(double(sus) / 127.0, 0.0, 1.0);

        if (stage == Stage::Attack) {
            const double alpha = atkAlpha_[static_cast<size_t>(std::clamp(atk, 0, 127))];
            value += (1.25 - value) * alpha;
            if (value >= 1.0) {
                value = 1.0;
                stage = Stage::Decay;
            }
            return value;
        }

        if (stage == Stage::Decay) {
            const double alpha = decAlpha_[static_cast<size_t>(std::clamp(dec, 0, 127))];
            value += (susLvl - value) * alpha;
            if (std::abs(value - susLvl) < 1.5e-5) {
                value = susLvl;
                stage = Stage::Sustain;
            }
            return value;
        }

        if (stage == Stage::Sustain) {
            value += (susLvl - value) * susAlpha_;
            return value;
        }

        // Release
        const double alpha = decAlpha_[static_cast<size_t>(std::clamp(rel, 0, 127))];
        value += (0.0 - value) * alpha;
        if (value < 1.5e-5) {
            value = std::max(0.0, value - 1.5e-5 * alpha);
        }
        if (value <= 0.0) {
            value = 0.0;
            stage = Stage::Idle;
        }
        return value;
    }

    double process(int atk, int dec, int sus, int rel) {
        if (!tablesReady_) setSampleRate(sampleRate_);
        return stepState(stage_, value_, atk, dec, sus, rel);
    }

private:
    double sampleRate_ = 48000.0;
    Stage stage_ = Stage::Idle;
    double value_ = 0.0;
    bool tablesReady_ = false;
    double susAlpha_ = 0.003;
    std::array<double, 128> atkAlpha_{};
    std::array<double, 128> decAlpha_{};
};

class Atc1Lfo {
public:
    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        // Sample-rate-invariant ~110 Hz LPF noise (exact discrete variance match, OpenAM-01 convention).
        nzAlpha_ = 1.0 - std::exp(-2.0 * kPi * 110.0 / sampleRate_);
        nzScale_ = std::sqrt(0.12472 * (2.0 - nzAlpha_) / std::max(nzAlpha_, 1e-6));
    }
    void reset(uint32_t seed = 0x51A7C1u) {
        phase_ = 0.0;
        heldSample_ = 0.0;
        nzState_ = 0.0;
        rng_ = seed;
        resetSync();
    }
    void keyReset() {
        phase_ = 0.0;
        heldSample_ = nextNoise();
        wrappedSinceSync_ = false;
    }
    void setPhase(double phase01) noexcept {
        phase_ = phase01 - std::floor(phase01);
    }
    void resetSync() noexcept {
        lastSyncCycle_ = 0;
        hasSyncCycle_ = false;
        wrappedSinceSync_ = false;
    }
    void syncPhase(double cyclePos) {
        const double fl = std::floor(cyclePos);
        const auto cycle = static_cast<int64_t>(fl);
        const double wrapped = cyclePos - fl;
        if (hasSyncCycle_ && cycle != lastSyncCycle_) {
            const bool alreadyWrapped = wrappedSinceSync_ && (cycle == lastSyncCycle_ + 1);
            if (!alreadyWrapped) {
                heldSample_ = nextNoise();
            }
        }
        wrappedSinceSync_ = false;
        lastSyncCycle_ = cycle;
        hasSyncCycle_ = true;
        phase_ = wrapped;
    }

    // ATC-1 manual p. ii (0.1..50 Hz), anchored to P409 r=18 -> 3.47 Hz and shaped with OpenAM-01 lfoHz.
    static double rateParamToHz(double rate0to127) {
        static const std::array<double, 128> lut = [] {
            static constexpr double kShOrig[33] = {
                0.075, 0.098, 0.128, 0.166, 0.218, 0.289, 0.385, 0.496, 0.676, 0.918, 1.236,
                1.643, 2.156, 2.780, 3.523, 4.379, 5.339, 6.378, 7.476, 8.600, 9.719, 10.813,
                11.873, 12.915, 13.946, 15.010, 16.177, 17.564, 19.281, 21.566, 24.692, 29.190, 35.864
            };
            auto shAt = [](double idx) {
                const double p = std::clamp(idx / 127.0, 0.0, 1.0) * 32.0;
                const int i0 = std::min(31, int(p));
                const double f = p - double(i0);
                return kShOrig[i0] + f * (kShOrig[i0 + 1] - kShOrig[i0]);
            };
            const double log0 = std::log(shAt(0.0));
            const double log18 = std::log(shAt(18.0));
            const double log127 = std::log(shAt(127.0));
            std::array<double, 128> a{};
            for (int i = 0; i < 128; ++i) {
                const double ls = std::log(shAt(double(i)));
                if (i <= 18) {
                    const double u = (ls - log0) / (log18 - log0);
                    a[static_cast<size_t>(i)] = std::exp(std::log(0.10) + u * (std::log(3.47) - std::log(0.10)));
                    continue;
                }
                const double u = (ls - log18) / (log127 - log18);
                a[static_cast<size_t>(i)] = std::exp(std::log(3.47) + u * (std::log(50.0) - std::log(3.47)));
            }
            return a;
        }();
        const double c = std::clamp(std::isfinite(rate0to127) ? rate0to127 : 0.0, 0.0, 127.0);
        const int i0 = std::min(126, int(c));
        const double f = c - double(i0);
        return lut[static_cast<size_t>(i0)] + f * (lut[static_cast<size_t>(i0 + 1)] - lut[static_cast<size_t>(i0)]);
    }
    static double rateParamToHz(int rate0to127) { return rateParamToHz(double(rate0to127)); }

    static double beatsPerCycle(int divIdx) noexcept {
        static constexpr double kBeatsPerCycle[9] = {
            1.0, 4.0, 2.0, 1.0, 2.0 / 3.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0
        };
        return kBeatsPerCycle[static_cast<size_t>(std::clamp(divIdx, 1, 8))];
    }

    // ATC-1 manual p. 13: 8 MIDI clock sync beat divisions (1..8; 0 = Free).
    static double clockDivisionToHz(int divIdx, double bpm) {
        const double safeBpm = std::clamp(bpm, 20.0, 300.0);
        return (safeBpm / 60.0) / beatsPerCycle(divIdx);
    }

    double process(double freqHz, int wave, bool invert = false) {
        const double inc = std::clamp(freqHz / sampleRate_, 1e-7, 0.45);
        const double ph = phase_;
        phase_ += inc;
        if (phase_ >= 1.0) {
            phase_ -= std::floor(phase_);
            heldSample_ = nextNoise();
            wrappedSinceSync_ = true;
        }
        if (wave == 4) {
            nzState_ = flushDenorm(nzState_ + (nextNoise() * nzScale_ - nzState_) * nzAlpha_);
        }
        // 0=Tri (starts at 0.0), 1=Sqr, 2=SawUp, 3=SawDown, 4=Noise, 5=Random(S&H)
        double out = ph < 0.25 ? (4.0 * ph) : (ph < 0.75 ? (2.0 - 4.0 * ph) : (4.0 * ph - 4.0));
        if (wave == 1) out = ph < 0.5 ? 1.0 : -1.0;
        if (wave == 2) out = 2.0 * ph - 1.0;
        if (wave == 3) out = 1.0 - 2.0 * ph;
        if (wave == 4) out = std::clamp(nzState_ * 1.6, -1.0, 1.0);
        if (wave == 5) out = heldSample_;
        return invert ? -out : out;
    }

private:
    double nextNoise() {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return double(int32_t(rng_)) * (1.0 / 2147483648.0);
    }

    double sampleRate_ = 48000.0;
    double phase_ = 0.0;
    double heldSample_ = 0.0;
    double nzAlpha_ = 0.014;
    double nzScale_ = 4.2;
    double nzState_ = 0.0;
    uint32_t rng_ = 0x51A7C1u;
    int64_t lastSyncCycle_ = 0;
    bool hasSyncCycle_ = false;
    bool wrappedSinceSync_ = false;
};

class Atc1Engine {
public:
    static constexpr size_t kScopeSize = 256;
    static constexpr int kMaxVoices = 16;

    Atc1Engine();

    void prepare(double sampleRate);
    void reset();
    void allNotesOff(); // MIDI CC 123 (releases physically held notes, respects sustain)
    void panic();       // MIDI CC 120 (hard-silences voices and clears sustain)
    int latencySamples() const noexcept { return filters_.latencySamples(); }

    void loadPatch(const Patch& patch, bool resetEnvelopes = false);
    void setParam(ParamId id, int val);
    int getParam(ParamId id) const { return params_[static_cast<size_t>(id)]; }

    void noteOn(int midiNote, int velocity);
    void noteOff(int midiNote);
    void setPitchBend(double bipolarMinus1To1);
    void setModWheel(double norm0to1);
    void setAftertouch(double norm0to1);
    void setSustainPedal(bool down);
    void resetAllControllers(); // MIDI CC 121
    void setHostTempo(double bpm);
    void setHostTransport(bool playing, double ppq, double bpm);
    void onMidiClockStart();
    void onMidiClockTick();
    void setPressureEnabled(bool enabled) noexcept { pressureEnabled_ = enabled; }
    void setGlideDefeatMask(uint8_t mask) noexcept { glideDefeatMask_ = static_cast<uint8_t>(mask & 0x07u); }
    void setUnisonBody(float body) noexcept { unisonBody_ = std::clamp(body, 0.0f, 1.0f); }
    void setUnisonVintage(float vintage) noexcept { unisonVintage_ = std::clamp(vintage, 0.0f, 1.0f); }
    float unisonBody() const noexcept { return unisonBody_; }
    float unisonVintage() const noexcept { return unisonVintage_; }

    // Renders mono synth + optional external mono/summed audio input into stereo float outputs.
    void processBlock(float* outL, float* outR, const float* extIn, int numSamples, float masterGain = 1.0f);

    // Telemetry getters (pure values, updated every block).
    double lastCutoffHz() const noexcept { return lastCutoffHz_; }
    double lastResonance() const noexcept { return double(params_[static_cast<size_t>(ParamId::VcfResonance)]); }
    double lastPitchBend() const noexcept { return pitchBendTarget_; }
    double lastModWheel() const noexcept { return modWheelTarget_; }
    bool isGateActive() const noexcept { return gateOpen_; }
    int activeVoices() const noexcept {
        if (isMultiMode() || activeMultiVoices_ > 0) return activeMultiVoices_;
        return (gateOpen_ || env2_.isActive()) ? 1 : 0;
    }
    uint64_t heldNotesMaskLo() const noexcept { return heldMaskLo_; }
    uint64_t heldNotesMaskHi() const noexcept { return heldMaskHi_; }
    const std::array<float, kScopeSize>& scopeBuffer() const noexcept { return scope_; }
    size_t scopeWriteIndex() const noexcept { return scopeWriteIdx_; }

private:
    struct HeldNote {
        int note = -1;
        int velocity = 0;
        uint32_t order = 0;
        bool physicallyDown = false;
    };

    struct PolyVoice {
        FilterCartridgeBank filters;
        openam_unison::Body body;
        openam_unison::Transition transition;
        uint64_t lastActiveSample = 0;
        uint32_t groupOrder = 0;
        uint32_t noiseRng = 0xA7C1CAFEu;
        double osc1Phase = 0.0;
        double osc2Phase = 0.0;
        double osc2SyncBlep = 0.0;
        double lastOsc1Hz = 130.81;
        double lastOsc2Hz = 130.81;
        double noiseLp1 = 0.0;
        double noiseLp2 = 0.0;
        double accentWow = 0.0;
        double extSend = 0.0;
        double env1Val = 0.0;
        double env2Val = 0.0;
        double env3Val = 0.0;
        double targetPitch = 60.0;
        double glideRampPitch = 60.0;
        double glidePitch = 60.0;
        float panL = 1.0f;
        float panR = 1.0f;
        float centerGain = 1.0f;
        float wander1 = 0.0f;
        float wander2 = 0.0f;
        int note = 60;
        int velocity = 100;
        int slot = 0;
        int stackCount = 1;
        uint8_t tuneCountdown = 0;
        ExpAdsr::Stage env1Stage = ExpAdsr::Stage::Idle;
        ExpAdsr::Stage env2Stage = ExpAdsr::Stage::Idle;
        ExpAdsr::Stage env3Stage = ExpAdsr::Stage::Idle;
        bool osc2SyncSkip = false;
        bool gateOpen = false;
        bool sustained = false;
        bool freshTrigger = false;

        bool isActive() const noexcept {
            return gateOpen || env2Stage != ExpAdsr::Stage::Idle;
        }
    };

    bool isMultiMode() const noexcept {
        return params_[static_cast<size_t>(ParamId::UnisonOn)] != 0
            || params_[static_cast<size_t>(ParamId::UnisonPoly)] != 0;
    }
    bool isPolyMode() const noexcept {
        return params_[static_cast<size_t>(ParamId::UnisonPoly)] != 0;
    }
    int activeStackSize() const noexcept {
        return params_[static_cast<size_t>(ParamId::UnisonOn)] != 0
            ? std::clamp(params_[static_cast<size_t>(ParamId::UnisonVoices)], 2, kMaxVoices)
            : 1;
    }

    int selectPriorityNote() const;
    int selectEvictNote() const;
    void applyNoteSelection(int prevNote, bool isFreshKeyOn, bool wasSustainedOnly);
    void snapVoiceSmoothers();
    void updateHeldMasks();
    void resetMultiVoices();
    void releaseAllMultiVoices(int keep = -1);
    void handMonoVoiceToCard0();
    void wakeCardPhases(PolyVoice& v) noexcept;
    void triggerStackCards(const int* cardIndices, int count, int midiNote, int velocity,
                           double startPitch, bool useGlide, uint32_t groupOrder);
    void polyNoteOn(int midiNote, int velocity);
    void polyNoteOff(int midiNote);
    void syncPolyGateState() noexcept;

    double processOneSample(double extSample, double masterGain = 1.0);
    void processMultiVoiceSample(double extSample, double masterGain, float& outSampleL, float& outSampleR);

    double masterGainCur_ = -1.0;
    double masterGainTarget_ = 1.0;
    double masterGainStep_ = 0.0;
    int masterGainLen_ = 240;
    int masterGainLeft_ = 0;
    double sampleRate_ = 48000.0;
    double noiseSrScale_ = 1.0;
    double noiseLpAlpha_ = 0.8;
    double noiseLp1_ = 0.0;
    double noiseLp2_ = 0.0;
    std::array<int, kParamCount> params_{};
    bool lfo1Invert_ = false;
    bool lfo2Invert_ = false;
    bool legatoGlide_ = false;
    bool pressureEnabled_ = true; // false = OS 2.x MW-to-pressure doubling (MW drives AftertouchDest)
    uint8_t glideDefeatMask_ = 0; // bit 0 = OSC 1, bit 1 = OSC 2, bit 2 = VCF
    FilterCartridgeBank filters_;
    ExpAdsr env1_;
    ExpAdsr env2_;
    ExpAdsr env3_;
    double accentWow_ = 0.0;      // TB-303 CC 119 leaky-capacitor "wow" accumulator state
    double accentWowAlpha_ = 0.0; // tau = 180 ms decay coefficient
    Atc1Lfo lfo1_;
    Atc1Lfo lfo2_;

    // Hardware ATC-1 holds an 8-note mono stack.
    std::array<HeldNote, 8> noteStack_{};
    int noteCount_ = 0;
    uint32_t noteOrderCounter_ = 0;
    int currentNote_ = 60;
    int currentVelocity_ = 100;
    bool gateOpen_ = false;
    bool sustainDown_ = false;
    bool hasPlayedNote_ = false;

    double glideRampPitch_ = 60.0;
    double glidePitch_ = 60.0;
    double targetPitch_ = 60.0;
    double glideLagAlpha_ = 0.0036; // tau = 5.7 ms baseline lag when GlideOn=1

    // VCO phases & slow random-walk thermal drift (OpenAM-01 convention, deterministically seeded).
    double osc1Phase_ = 0.0;
    double osc2Phase_ = 0.0;
    double osc2SyncBlep_ = 0.0;
    bool osc2SyncSkip_ = false;
    double drift1_ = 0.0;
    double drift1Target_ = 0.0;
    int drift1Count_ = 0;
    double drift2_ = 0.0;
    double drift2Target_ = 0.0;
    int drift2Count_ = 0;
    double driftAlpha_ = 0.00005;
    uint32_t driftRng_ = 0x5E0A7C1Du;
    uint32_t noiseRng_ = 0xA7C1CAFEu;

    // Smoothers for zipper-free performance controllers & voice parameters.
    double pitchBendTarget_ = 0.0;
    double pitchBendSmooth_ = 0.0;
    double modWheelTarget_ = 0.0;
    double modWheelSmooth_ = 0.0;
    double aftertouchTarget_ = 0.0;
    double aftertouchSmooth_ = 0.0;
    double ctrlSmoothCoeff_ = 0.002;
    double paramSmoothCoeff_ = 0.007;
    double cutSmoothCoeff_ = 0.004;
    double mix1Smooth_ = 110.0;
    double mix2Smooth_ = 90.0;
    double noiseSmooth_ = 0.0;
    double extInSmooth_ = 0.0;
    double extThruSmooth_ = 0.0;
    double cutSmooth_ = 84.0;
    double resSmooth_ = 24.0;
    double volSmooth_ = 116.0;
    bool smoothersValid_ = false;

    // Shared 2nd-order output AC-coupling HPF (~4.7 Hz, matching hardware 4.2-5.3 Hz undershoot).
    double outHpCoeff_ = 0.9994;
    double outHpX1_ = 0.0;
    double outHpY1_ = 0.0;
    double outHpX2_ = 0.0;
    double outHpY2_ = 0.0;

    // Host transport & external MIDI clock (0xF8) tracking for LFO 2 sync.
    double hostBpm_ = 120.0;
    uint64_t sampleCounter_ = 0;
    uint64_t lastMidiClkSample_ = 0;
    bool hasMidiClk_ = false;
    uint32_t midiClkTicks_ = 0;
    bool transportWasPlaying_ = false;

    // Telemetry
    double lastCutoffHz_ = 2000.0;
    uint64_t heldMaskLo_ = 0;
    uint64_t heldMaskHi_ = 0;
    std::array<float, kScopeSize> scope_{};
    size_t scopeWriteIdx_ = 0;

    // 16-card Analog Unison & Polyphonic voice bank (shares ExpAdsr alpha tables; zero heap allocation).
    std::array<PolyVoice, kMaxVoices> polyVoices_{};
    openam_unison::SumStage sumStage_{};
    float unisonBody_ = 1.0f;
    float unisonVintage_ = 1.0f;
    uint32_t unisonSeed_ = 0xA7C12026u;
    uint32_t polyGroupCounter_ = 0;
    uint64_t polyPhysLo_ = 0;
    uint64_t polyPhysHi_ = 0;
    int activeMultiVoices_ = 0;
    int lastPolyNote_ = -1;
    double lastMultiEnv3Mod_ = 0.0;
    double outHpLX1_ = 0.0;
    double outHpLY1_ = 0.0;
    double outHpLX2_ = 0.0;
    double outHpLY2_ = 0.0;
    double outHpRX1_ = 0.0;
    double outHpRY1_ = 0.0;
    double outHpRX2_ = 0.0;
    double outHpRY2_ = 0.0;
};

} // namespace atc1
