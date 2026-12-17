/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include "../src/Atc1Params.h"
#include "../sysex/Atc1Sysex.h"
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

    // Time mapping: 0..127 -> 1 ms .. 15 s exponential curve (ATC-1 manual p. ii).
    static double paramToSeconds(int val0to127) {
        static const std::array<double, 128> lut = [] {
            std::array<double, 128> a{};
            for (int i = 0; i < 128; ++i) {
                a[static_cast<size_t>(i)] = 0.001 * std::pow(15000.0, double(i) / 127.0);
            }
            return a;
        }();
        return lut[static_cast<size_t>(std::clamp(val0to127, 0, 127))];
    }

    double process(int atk, int dec, int sus, int rel) {
        if (stage_ == Stage::Idle) {
            value_ = 0.0;
            return 0.0;
        }
        if (!tablesReady_) setSampleRate(sampleRate_);

        const double susLvl = std::clamp(double(sus) / 127.0, 0.0, 1.0);

        if (stage_ == Stage::Attack) {
            const double alpha = atkAlpha_[static_cast<size_t>(std::clamp(atk, 0, 127))];
            value_ += (1.25 - value_) * alpha;
            if (value_ >= 1.0) {
                value_ = 1.0;
                stage_ = Stage::Decay;
            }
            return value_;
        }

        if (stage_ == Stage::Decay) {
            const double alpha = decAlpha_[static_cast<size_t>(std::clamp(dec, 0, 127))];
            value_ += (susLvl - value_) * alpha;
            if (std::abs(value_ - susLvl) < 1e-4) {
                value_ = susLvl;
                stage_ = Stage::Sustain;
            }
            return value_;
        }

        if (stage_ == Stage::Sustain) {
            value_ += (susLvl - value_) * susAlpha_;
            return value_;
        }

        // Release
        const double alpha = decAlpha_[static_cast<size_t>(std::clamp(rel, 0, 127))];
        value_ += (0.0 - value_) * alpha;
        if (value_ < 1e-5) {
            value_ = 0.0;
            stage_ = Stage::Idle;
        }
        return value_;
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
    void setSampleRate(double sr) { sampleRate_ = std::max(8000.0, sr); }
    void reset(uint32_t seed = 0x51A7C1u) {
        phase_ = 0.0;
        heldSample_ = 0.0;
        rng_ = seed;
    }
    void keyReset() {
        phase_ = 0.0;
        heldSample_ = nextNoise();
    }

    // ATC-1 manual p. ii: LFO frequency range 0.1 Hz .. 50 Hz.
    static double rateParamToHz(int rate0to127) {
        static const std::array<double, 128> lut = [] {
            std::array<double, 128> a{};
            for (int i = 0; i < 128; ++i) {
                a[static_cast<size_t>(i)] = 0.1 * std::pow(500.0, double(i) / 127.0);
            }
            return a;
        }();
        return lut[static_cast<size_t>(std::clamp(rate0to127, 0, 127))];
    }

    // ATC-1 manual p. 13: 8 MIDI clock sync beat divisions (1..8; 0 = Free).
    static double clockDivisionToHz(int divIdx, double bpm) {
        static constexpr double kBeatsPerCycle[9] = {
            1.0, 4.0, 2.0, 1.0, 2.0 / 3.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0
        };
        const int d = std::clamp(divIdx, 1, 8);
        const double safeBpm = std::clamp(bpm, 20.0, 300.0);
        return (safeBpm / 60.0) / kBeatsPerCycle[static_cast<size_t>(d)];
    }

    double process(double freqHz, int wave) {
        const double inc = std::clamp(freqHz / sampleRate_, 1e-7, 0.45);
        phase_ += inc;
        if (phase_ >= 1.0) {
            phase_ -= std::floor(phase_);
            heldSample_ = nextNoise();
        }
        // 0=Tri, 1=Sqr, 2=SawUp, 3=SawDown, 4=Noise, 5=Random(S&H)
        if (wave == 1) return phase_ < 0.5 ? 1.0 : -1.0;
        if (wave == 2) return 2.0 * phase_ - 1.0;
        if (wave == 3) return 1.0 - 2.0 * phase_;
        if (wave == 4) return nextNoise();
        if (wave == 5) return heldSample_;
        // Triangle (0)
        return phase_ < 0.5 ? (4.0 * phase_ - 1.0) : (3.0 - 4.0 * phase_);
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
    uint32_t rng_ = 0x51A7C1u;
};

class Atc1Engine {
public:
    static constexpr size_t kScopeSize = 256;

    Atc1Engine();

    void prepare(double sampleRate);
    void reset();
    void panic();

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

    // Renders mono synth + optional external mono/summed audio input into stereo float outputs.
    void processBlock(float* outL, float* outR, const float* extIn, int numSamples, float masterGain = 1.0f);

    // Telemetry getters (pure values, updated every block).
    double lastCutoffHz() const noexcept { return lastCutoffHz_; }
    double lastResonance() const noexcept { return double(params_[static_cast<size_t>(ParamId::VcfResonance)]); }
    double lastPitchBend() const noexcept { return pitchBendTarget_; }
    double lastModWheel() const noexcept { return modWheelTarget_; }
    bool isGateActive() const noexcept { return gateOpen_; }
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

    int selectPriorityNote() const;
    void applyNoteSelection(int prevNote, bool isFreshKeyOn);
    void updateHeldMasks();

    double processOneSample(double extSample);

    double sampleRate_ = 48000.0;
    double noiseSrScale_ = 1.0;
    std::array<int, kParamCount> params_{};
    FilterCartridgeBank filters_;
    ExpAdsr env1_;
    ExpAdsr env2_;
    ExpAdsr env3_;
    Atc1Lfo lfo1_;
    Atc1Lfo lfo2_;

    std::array<HeldNote, 16> noteStack_{};
    int noteCount_ = 0;
    uint32_t noteOrderCounter_ = 0;
    int currentNote_ = 60;
    int currentVelocity_ = 100;
    bool gateOpen_ = false;
    bool sustainDown_ = false;
    bool hasPlayedNote_ = false;

    double glidePitch_ = 60.0;
    double targetPitch_ = 60.0;

    // VCO phases & deterministic thermal drift.
    double osc1Phase_ = 0.0;
    double osc2Phase_ = 0.0;
    double osc2SyncBlep_ = 0.0;
    bool osc2SyncSkip_ = false;
    int cachedGlideTime_ = -1;
    double cachedGlideAlpha_ = 0.0;
    double driftPhase1_ = 0.0;
    double driftPhase2_ = 1.7;
    uint32_t noiseRng_ = 0xA7C1CAFEu;

    // Smoothers for zipper-free performance controllers.
    double pitchBendTarget_ = 0.0;
    double pitchBendSmooth_ = 0.0;
    double modWheelTarget_ = 0.0;
    double modWheelSmooth_ = 0.0;
    double aftertouchTarget_ = 0.0;
    double aftertouchSmooth_ = 0.0;
    double ctrlSmoothCoeff_ = 0.002;
    double hostBpm_ = 120.0;

    // Telemetry
    double lastCutoffHz_ = 2000.0;
    uint64_t heldMaskLo_ = 0;
    uint64_t heldMaskHi_ = 0;
    std::array<float, kScopeSize> scope_{};
    size_t scopeWriteIdx_ = 0;
};

} // namespace atc1
