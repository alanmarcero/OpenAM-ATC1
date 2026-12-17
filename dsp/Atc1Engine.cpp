/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "Atc1Engine.h"

#include <algorithm>
#include <cmath>

namespace atc1 {

namespace {

// 2nd-order PolyBLEP residual for anti-aliased sawtooth and variable-width pulse edges.
double polyBlep(double t, double dt, bool skipPost = false, double maxLook = 1.0) {
    if (dt <= 0.0) return 0.0;
    if (t < dt) {
        if (skipPost) return 0.0;
        const double x = t / dt;
        return x + x - x * x - 1.0;
    }
    if (t > 1.0 - dt) {
        const double ahead = (1.0 - t) / dt;
        if (ahead > maxLook) return 0.0;
        const double x = -ahead;
        return x * x + x + x + 1.0;
    }
    return 0.0;
}

// 2nd-order PolyBLAMP residual for anti-aliased triangle corners (unit slope jump +1).
double polyBlamp(double t, double dt) {
    if (dt <= 0.0) return 0.0;
    if (t < dt) {
        const double x = 1.0 - t / dt;
        return (dt / 6.0) * x * x * x;
    }
    if (t > 1.0 - dt) {
        const double x = (t - 1.0) / dt + 1.0;
        return (dt / 6.0) * x * x * x;
    }
    return 0.0;
}

double generateVcoWaveNaive(double phase, double pw01, bool tri, bool saw, bool pul) {
    double sum = 0.0;
    int active = 0;
    if (tri) { sum += phase < 0.5 ? (4.0 * phase - 1.0) : (3.0 - 4.0 * phase); ++active; }
    if (saw) { sum += 2.0 * phase - 1.0; ++active; }
    if (pul) { sum += (phase < pw01 ? 1.0 : -1.0) - (2.0 * pw01 - 1.0); ++active; }
    return active <= 1 ? sum : sum * (1.0 / std::sqrt(double(active)));
}

double generateVcoWave(double phase, double inc, double pw01, bool tri, bool saw, bool pul,
                       bool skipPostZero = false, double maxLook = 1.0) {
    double sum = 0.0;
    int active = 0;

    if (tri) {
        double rawTri = phase < 0.5 ? (4.0 * phase - 1.0) : (3.0 - 4.0 * phase);
        if (!skipPostZero || phase >= inc) {
            rawTri += 8.0 * polyBlamp(phase, inc);
        }
        double halfShifted = phase - 0.5;
        if (halfShifted < 0.0) halfShifted += 1.0;
        rawTri -= 8.0 * polyBlamp(halfShifted, inc);
        sum += rawTri;
        ++active;
    }
    if (saw) {
        double rawSaw = 2.0 * phase - 1.0;
        rawSaw -= polyBlep(phase, inc, skipPostZero, maxLook);
        sum += rawSaw;
        ++active;
    }
    if (pul) {
        double rawPul = phase < pw01 ? 1.0 : -1.0;
        rawPul += polyBlep(phase, inc, skipPostZero, maxLook);
        double shifted = phase - pw01;
        if (shifted < 0.0) shifted += 1.0;
        rawPul -= polyBlep(shifted, inc, false, maxLook);
        // Remove DC offset introduced by asymmetric pulse width.
        rawPul -= (2.0 * pw01 - 1.0);
        sum += rawPul;
        ++active;
    }

    if (active <= 1) return sum;
    // Analog summing bus adds waves with mild headroom normalization when multiple waves mix.
    return sum * (1.0 / std::sqrt(double(active)));
}

// Maps ATC-1 PW (0..127, true 50% square at 60) into [0.06, 0.94] duty cycle.
double pwParamToDuty(double pwVal) {
    const double p = std::clamp(pwVal, 0.0, 127.0);
    if (p <= 60.0) {
        return 0.06 + (p / 60.0) * 0.44;
    }
    return 0.50 + ((p - 60.0) / 67.0) * 0.44;
}

// Documented (IEC 60393 Type A audio-taper law + ATC-1 manual p. 7 overdrive threshold at 100/127).
double mixerChannelGain(double level0to127) {
    const double x = std::clamp(level0to127 / 100.0, 0.0, 1.35);
    return x * x * 0.85;
}

} // namespace

Atc1Engine::Atc1Engine() {
    for (size_t i = 0; i < kParamCount; ++i) {
        params_[i] = allParams()[i].defaultVal;
    }
    prepare(48000.0);
}

void Atc1Engine::prepare(double sampleRate) {
    sampleRate_ = std::max(8000.0, sampleRate);
    noiseSrScale_ = std::sqrt(sampleRate_ / 48000.0);
    filters_.setSampleRate(sampleRate_);
    env1_.setSampleRate(sampleRate_);
    env2_.setSampleRate(sampleRate_);
    env3_.setSampleRate(sampleRate_);
    lfo1_.setSampleRate(sampleRate_);
    lfo2_.setSampleRate(sampleRate_);
    // ~10 ms zipper-free one-pole smoothing for Pitch Bend, Mod Wheel, and Aftertouch.
    ctrlSmoothCoeff_ = 1.0 - std::exp(-1.0 / (0.010 * sampleRate_));
    reset();
}

void Atc1Engine::reset() {
    filters_.reset();
    env1_.reset();
    env2_.reset();
    env3_.reset();
    lfo1_.reset(0x51A7C1u);
    lfo2_.reset(0xA7C151u);
    osc1Phase_ = 0.0;
    osc2Phase_ = 0.0;
    osc2SyncBlep_ = 0.0;
    osc2SyncSkip_ = false;
    cachedGlideTime_ = -1;
    driftPhase1_ = 0.0;
    driftPhase2_ = 1.7;
    noiseRng_ = 0xA7C1CAFEu;
    noteCount_ = 0;
    gateOpen_ = false;
    sustainDown_ = false;
    hasPlayedNote_ = false;
    pitchBendSmooth_ = pitchBendTarget_;
    modWheelSmooth_ = modWheelTarget_;
    aftertouchSmooth_ = aftertouchTarget_;
    scope_.fill(0.0f);
    scopeWriteIdx_ = 0;
    updateHeldMasks();
}

void Atc1Engine::panic() {
    noteCount_ = 0;
    gateOpen_ = false;
    sustainDown_ = false;
    env1_.reset();
    env2_.reset();
    env3_.reset();
    filters_.reset();
    updateHeldMasks();
}

void Atc1Engine::loadPatch(const Patch& patch, bool resetEnvelopes) {
    for (size_t i = 0; i < kParamCount; ++i) {
        params_[i] = clampParam(allParams()[i], patch.params[i]);
    }
    filters_.setCartridge(params_[static_cast<size_t>(ParamId::CartridgeType)]);
    if (resetEnvelopes) {
        env1_.reset();
        env2_.reset();
        env3_.reset();
    }
}

void Atc1Engine::setParam(ParamId id, int val) {
    const auto& s = spec(id);
    const int clamped = clampParam(s, val);
    params_[static_cast<size_t>(id)] = clamped;
    if (id == ParamId::CartridgeType) {
        filters_.setCartridge(clamped);
    }
}

void Atc1Engine::setPitchBend(double bipolarMinus1To1) {
    pitchBendTarget_ = std::clamp(bipolarMinus1To1, -1.0, 1.0);
}

void Atc1Engine::setModWheel(double norm0to1) {
    modWheelTarget_ = std::clamp(norm0to1, 0.0, 1.0);
}

void Atc1Engine::setAftertouch(double norm0to1) {
    aftertouchTarget_ = std::clamp(norm0to1, 0.0, 1.0);
}

void Atc1Engine::setHostTempo(double bpm) {
    if (bpm >= 20.0 && bpm <= 300.0) {
        hostBpm_ = bpm;
    }
}

void Atc1Engine::resetAllControllers() {
    pitchBendTarget_ = 0.0;
    modWheelTarget_ = 0.0;
    aftertouchTarget_ = 0.0;
    setSustainPedal(false);
}

void Atc1Engine::setSustainPedal(bool down) {
    if (sustainDown_ == down) return;
    sustainDown_ = down;
    if (down) return;

    const int prevNote = gateOpen_ ? currentNote_ : -1;
    int write = 0;
    for (int i = 0; i < noteCount_; ++i) {
        if (noteStack_[static_cast<size_t>(i)].physicallyDown) {
            noteStack_[static_cast<size_t>(write++)] = noteStack_[static_cast<size_t>(i)];
        }
    }
    noteCount_ = write;
    updateHeldMasks();
    applyNoteSelection(prevNote, false);
}

void Atc1Engine::noteOn(int midiNote, int velocity) {
    if (midiNote < 0 || midiNote > 127) return;
    if (velocity <= 0) {
        noteOff(midiNote);
        return;
    }

    const int prevNote = gateOpen_ ? currentNote_ : -1;
    int existingIdx = -1;
    for (int i = 0; i < noteCount_; ++i) {
        if (noteStack_[static_cast<size_t>(i)].note == midiNote) {
            existingIdx = i;
            break;
        }
    }

    const uint32_t ord = ++noteOrderCounter_;
    if (existingIdx >= 0) {
        noteStack_[static_cast<size_t>(existingIdx)] = { midiNote, velocity, ord, true };
    }
    if (existingIdx < 0) {
        if (noteCount_ >= static_cast<int>(noteStack_.size())) {
            for (int i = 1; i < noteCount_; ++i) {
                noteStack_[static_cast<size_t>(i - 1)] = noteStack_[static_cast<size_t>(i)];
            }
            noteCount_ = static_cast<int>(noteStack_.size()) - 1;
        }
        noteStack_[static_cast<size_t>(noteCount_++)] = { midiNote, velocity, ord, true };
    }

    updateHeldMasks();
    applyNoteSelection(prevNote, true);
}

void Atc1Engine::noteOff(int midiNote) {
    if (midiNote < 0 || midiNote > 127) return;
    const int prevNote = gateOpen_ ? currentNote_ : -1;

    int found = -1;
    for (int i = 0; i < noteCount_; ++i) {
        if (noteStack_[static_cast<size_t>(i)].note == midiNote) {
            found = i;
            break;
        }
    }
    if (found < 0) return;

    if (sustainDown_) {
        noteStack_[static_cast<size_t>(found)].physicallyDown = false;
        updateHeldMasks();
        return;
    }

    for (int i = found + 1; i < noteCount_; ++i) {
        noteStack_[static_cast<size_t>(i - 1)] = noteStack_[static_cast<size_t>(i)];
    }
    --noteCount_;
    updateHeldMasks();
    applyNoteSelection(prevNote, false);
}

int Atc1Engine::selectPriorityNote() const {
    if (noteCount_ <= 0) return -1;
    const int prio = params_[static_cast<size_t>(ParamId::NotePriority)];
    int bestIdx = 0;

    for (int i = 1; i < noteCount_; ++i) {
        const auto& cand = noteStack_[static_cast<size_t>(i)];
        const auto& best = noteStack_[static_cast<size_t>(bestIdx)];
        if (prio == 0 && cand.note < best.note) {
            bestIdx = i;
            continue;
        }
        if (prio == 1 && cand.order > best.order) {
            bestIdx = i;
            continue;
        }
        if (prio == 2 && cand.note > best.note) {
            bestIdx = i;
        }
    }
    return bestIdx;
}

void Atc1Engine::applyNoteSelection(int prevNote, bool isFreshKeyOn) {
    const int idx = selectPriorityNote();
    if (idx < 0) {
        gateOpen_ = false;
        env1_.release();
        env2_.release();
        env3_.release();
        return;
    }

    const auto& chosen = noteStack_[static_cast<size_t>(idx)];
    const bool wasGateOpen = gateOpen_;
    const bool noteChanged = chosen.note != prevNote;
    currentNote_ = chosen.note;
    if (isFreshKeyOn || !wasGateOpen) {
        currentVelocity_ = chosen.velocity;
    }
    gateOpen_ = true;

    const double newTarget = double(currentNote_);
    const bool glideEnabled = params_[static_cast<size_t>(ParamId::GlideOn)] != 0;
    const int glideTime = params_[static_cast<size_t>(ParamId::GlideTime)];
    const int autoInterval = params_[static_cast<size_t>(ParamId::AutoGlideInterval)];
    const bool multiTrig = params_[static_cast<size_t>(ParamId::MultiTrig)] != 0;
    const bool shouldRetrigger = !wasGateOpen || (isFreshKeyOn && multiTrig);

    // ATC-1 manual p. 14: non-zero Auto-Glide interval strictly overrides standard Glide.
    const bool useAutoGlide = glideEnabled && glideTime > 0 && autoInterval != 0;
    const bool useStdGlide = glideEnabled && glideTime > 0 && autoInterval == 0 && hasPlayedNote_;

    targetPitch_ = newTarget;
    if (useAutoGlide && (shouldRetrigger || noteChanged)) {
        glidePitch_ = std::clamp(newTarget + double(autoInterval), 0.0, 127.0);
    }
    if (!useAutoGlide && !useStdGlide) {
        glidePitch_ = newTarget;
    }
    hasPlayedNote_ = true;

    if (shouldRetrigger) {
        env1_.trigger(true);
        env2_.trigger(true);
        env3_.trigger(true);
        if (params_[static_cast<size_t>(ParamId::Lfo1KeySync)] != 0) lfo1_.keyReset();
        if (params_[static_cast<size_t>(ParamId::Lfo2KeySync)] != 0) lfo2_.keyReset();
    }
}

void Atc1Engine::updateHeldMasks() {
    uint64_t lo = 0;
    uint64_t hi = 0;
    for (int i = 0; i < noteCount_; ++i) {
        if (!noteStack_[static_cast<size_t>(i)].physicallyDown) continue;
        const int n = noteStack_[static_cast<size_t>(i)].note;
        if (n >= 0 && n < 64) lo |= (uint64_t(1) << n);
        if (n >= 64 && n < 128) hi |= (uint64_t(1) << (n - 64));
    }
    heldMaskLo_ = lo;
    heldMaskHi_ = hi;
}

double Atc1Engine::processOneSample(double extSample) {
    // 1. Smooth real-time performance controllers (zipper-free).
    pitchBendSmooth_ += (pitchBendTarget_ - pitchBendSmooth_) * ctrlSmoothCoeff_;
    modWheelSmooth_ += (modWheelTarget_ - modWheelSmooth_) * ctrlSmoothCoeff_;
    aftertouchSmooth_ += (aftertouchTarget_ - aftertouchSmooth_) * ctrlSmoothCoeff_;

    // 2. Glide / Auto-Glide slew.
    const bool glideOn = params_[static_cast<size_t>(ParamId::GlideOn)] != 0;
    const int glideTime = params_[static_cast<size_t>(ParamId::GlideTime)];
    if (glideOn && glideTime > 0) {
        if (glideTime != cachedGlideTime_) {
            cachedGlideTime_ = glideTime;
            const double glideSec = 0.004 * std::pow(1000.0, double(glideTime) / 127.0); // 4 ms .. 4 s
            cachedGlideAlpha_ = 1.0 - std::exp(-3.0 / std::max(1.0, glideSec * sampleRate_));
        }
        glidePitch_ += (targetPitch_ - glidePitch_) * cachedGlideAlpha_;
    }
    if (!glideOn || glideTime <= 0) {
        glidePitch_ = targetPitch_;
    }

    // 3. Mod Wheel & Aftertouch modulation accumulators (16 authentic ATC-1 destinations).
    double mwO1F = 0.0, mwO2F = 0.0, mwO1Pw = 0.0, mwO2Pw = 0.0;
    double mwO1Lvl = 0.0, mwO2Lvl = 0.0, mwVcf = 0.0, mwRes = 0.0;
    double mwE1A = 0.0, mwE3A = 0.0, mwL1R = 0.0, mwL1D = 0.0;
    double mwL2R = 0.0, mwL2D = 0.0, mwXMod = 0.0, mwNoise = 0.0;

    auto routeCtrl16 = [&](int dest, double amt) {
        switch (dest) {
            case 0:  mwO1F += amt * 24.0; return;
            case 1:  mwO2F += amt * 24.0; return;
            case 2:  mwO1Lvl += amt * 127.0; return;
            case 3:  mwO2Lvl += amt * 127.0; return;
            case 4:  mwXMod += amt * 127.0; return;
            case 5:  mwNoise += amt * 127.0; return;
            case 6:  mwVcf += amt * 84.0; return;
            case 7:  mwRes += amt * 64.0; return;
            case 8:  mwO1Pw += amt * 60.0; return;
            case 9:  mwO2Pw += amt * 60.0; return;
            case 10: mwL1R += amt * 64.0; return;
            case 11: mwL1D += amt * 127.0; return;
            case 12: mwL2R += amt * 64.0; return;
            case 13: mwL2D += amt * 127.0; return;
            case 14: mwE1A += amt * 80.0; return;
            case 15: mwE3A += amt * 80.0; return;
            default: return;
        }
    };

    const double mwScaled = modWheelSmooth_ * (double(params_[static_cast<size_t>(ParamId::ModWheelDepth)]) / 99.0);
    const double atScaled = aftertouchSmooth_ * (double(params_[static_cast<size_t>(ParamId::AftertouchDepth)]) / 99.0);
    if (std::abs(mwScaled) > 1e-6) routeCtrl16(params_[static_cast<size_t>(ParamId::ModWheelDest)], mwScaled);
    if (std::abs(atScaled) > 1e-6) routeCtrl16(params_[static_cast<size_t>(ParamId::AftertouchDest)], atScaled);

    // 4. Three exponential ADSR envelopes + velocity scaling (EA1, EA2, EA3) + ENV 1/3 invert.
    const double vel01 = std::clamp(double(currentVelocity_) / 127.0, 0.0, 1.0);
    auto velGain = [&](ParamId pVel) {
        const double sens = double(params_[static_cast<size_t>(pVel)]) / 127.0;
        return (1.0 - sens) + sens * vel01;
    };

    const double e1Raw = env1_.process(
        params_[static_cast<size_t>(ParamId::Env1Attack)],
        params_[static_cast<size_t>(ParamId::Env1Decay)],
        params_[static_cast<size_t>(ParamId::Env1Sustain)],
        params_[static_cast<size_t>(ParamId::Env1Release)]);
    const double e2Raw = env2_.process(
        params_[static_cast<size_t>(ParamId::Env2Attack)],
        params_[static_cast<size_t>(ParamId::Env2Decay)],
        params_[static_cast<size_t>(ParamId::Env2Sustain)],
        params_[static_cast<size_t>(ParamId::Env2Release)]);
    const double e3Raw = env3_.process(
        params_[static_cast<size_t>(ParamId::Env3Attack)],
        params_[static_cast<size_t>(ParamId::Env3Decay)],
        params_[static_cast<size_t>(ParamId::Env3Sustain)],
        params_[static_cast<size_t>(ParamId::Env3Release)]);

    const double e1Sign = params_[static_cast<size_t>(ParamId::Env1Invert)] != 0 ? -1.0 : 1.0;
    const double e3Sign = params_[static_cast<size_t>(ParamId::Env3Invert)] != 0 ? -1.0 : 1.0;
    const double e1Depth = std::clamp((double(params_[static_cast<size_t>(ParamId::Env1Amount)]) + mwE1A) / 127.0, 0.0, 1.5);
    const double e3Depth = std::clamp((double(params_[static_cast<size_t>(ParamId::Env3Amount)]) + mwE3A) / 127.0, 0.0, 1.5);

    const double env1Mod = e1Raw * e1Sign * e1Depth * velGain(ParamId::Env1VelSens);
    const double env2Amp = e2Raw * velGain(ParamId::Env2VelSens);
    const double env3Mod = e3Raw * e3Sign * e3Depth * velGain(ParamId::Env3VelSens);

    // 5. ENV 3 assignable target (14 authentic destinations).
    double e3Pitch = 0.0, e3O1F = 0.0, e3O2F = 0.0, e3O1Pw = 0.0, e3O2Pw = 0.0;
    double e3O1Lvl = 0.0, e3O2Lvl = 0.0, e3Noise = 0.0, e3XMod = 0.0, e3Res = 0.0;
    double e3L1R = 0.0, e3L1D = 0.0, e3L2R = 0.0, e3L2D = 0.0;
    switch (params_[static_cast<size_t>(ParamId::Env3Dest)]) {
        case 0:  e3Pitch = env3Mod * 24.0; break;
        case 1:  e3O1F   = env3Mod * 24.0; break;
        case 2:  e3O2F   = env3Mod * 24.0; break;
        case 3:  e3O1Lvl = env3Mod * 127.0; break;
        case 4:  e3O2Lvl = env3Mod * 127.0; break;
        case 5:  e3XMod  = env3Mod * 127.0; break;
        case 6:  e3Noise = env3Mod * 127.0; break;
        case 7:  e3Res   = env3Mod * 64.0; break;
        case 8:  e3O1Pw  = env3Mod * 60.0; break;
        case 9:  e3O2Pw  = env3Mod * 60.0; break;
        case 10: e3L1R   = env3Mod * 64.0; break;
        case 11: e3L1D   = env3Mod * 127.0; break;
        case 12: e3L2R   = env3Mod * 64.0; break;
        case 13: e3L2D   = env3Mod * 127.0; break;
        default: break;
    }

    // 6. Two Software LFOs (LFO 2 MIDI Clock Sync overrides free rate when > 0).
    const int lfo1RateEff = std::clamp(int(std::lround(double(params_[static_cast<size_t>(ParamId::Lfo1Rate)]) + mwL1R + e3L1R)), 0, 127);
    const double lfo1Hz = Atc1Lfo::rateParamToHz(lfo1RateEff);
    const double lfo1Val = lfo1_.process(lfo1Hz, params_[static_cast<size_t>(ParamId::Lfo1Wave)]);
    const double lfo1Amt = std::clamp((double(params_[static_cast<size_t>(ParamId::Lfo1Depth)]) + mwL1D + e3L1D) / 127.0, 0.0, 1.5);

    const int clkDiv = params_[static_cast<size_t>(ParamId::Lfo2ClockSync)];
    const int lfo2RateEff = std::clamp(int(std::lround(double(params_[static_cast<size_t>(ParamId::Lfo2Rate)]) + mwL2R + e3L2R)), 0, 127);
    const double lfo2Hz = clkDiv > 0
        ? Atc1Lfo::clockDivisionToHz(clkDiv, hostBpm_)
        : Atc1Lfo::rateParamToHz(lfo2RateEff);
    const double lfo2Val = lfo2_.process(lfo2Hz, params_[static_cast<size_t>(ParamId::Lfo2Wave)]);
    const double lfo2Amt = std::clamp((double(params_[static_cast<size_t>(ParamId::Lfo2Depth)]) + mwL2D + e3L2D) / 127.0, 0.0, 1.5);

    double lfoPitch = 0.0, lfoO1F = 0.0, lfoO2F = 0.0, lfoO1Pw = 0.0, lfoO2Pw = 0.0;
    double lfoO1Lvl = 0.0, lfoO2Lvl = 0.0, lfoXMod = 0.0, lfoNoise = 0.0;
    double lfoVcf = 0.0, lfoRes = 0.0, lfoVol = 0.0;

    auto routeLfo12 = [&](int dest, double mod) {
        switch (dest) {
            case 0:  lfoPitch += mod * 6.0; return;
            case 1:  lfoO1F   += mod * 12.0; return;
            case 2:  lfoO2F   += mod * 12.0; return;
            case 3:  lfoO1Lvl += mod * 96.0; return;
            case 4:  lfoO2Lvl += mod * 96.0; return;
            case 5:  lfoXMod  += mod * 96.0; return;
            case 6:  lfoNoise += mod * 96.0; return;
            case 7:  lfoVcf   += mod * 56.0; return;
            case 8:  lfoRes   += mod * 48.0; return;
            case 9:  lfoO1Pw  += mod * 52.0; return;
            case 10: lfoO2Pw  += mod * 52.0; return;
            case 11: lfoVol   += mod * 0.45; return;
            default: return;
        }
    };
    routeLfo12(params_[static_cast<size_t>(ParamId::Lfo1Dest)], lfo1Val * lfo1Amt);
    routeLfo12(params_[static_cast<size_t>(ParamId::Lfo2Dest)], lfo2Val * lfo2Amt);

    // 7. Two discrete analog VCOs (OSC 2 runs first so its raw audio feeds audio-rate X-Mod).
    // estimate: subtle +/-0.4 cent deterministic analog thermal drift.
    driftPhase1_ += 0.23 / sampleRate_;
    if (driftPhase1_ >= 1.0) driftPhase1_ -= 1.0;
    driftPhase2_ += 0.19 / sampleRate_;
    if (driftPhase2_ >= 1.0) driftPhase2_ -= 1.0;
    const double drift1 = std::sin(driftPhase1_ * 2.0 * kPi) * 0.004;
    const double drift2 = std::sin(driftPhase2_ * 2.0 * kPi) * 0.004;

    const double masterCents = double(params_[static_cast<size_t>(ParamId::MasterTune)]) * 0.01;
    const double octSemi = double(params_[static_cast<size_t>(ParamId::OctaveTranspose)]) * 12.0;
    const double bendSemi = pitchBendSmooth_ * double(params_[static_cast<size_t>(ParamId::BendOscRange)]);
    const double commonNote = glidePitch_ + octSemi + masterCents + bendSemi + lfoPitch + e3Pitch;

    const int osc2Mode = params_[static_cast<size_t>(ParamId::Osc2Mode)];
    const bool osc2Sync = (osc2Mode & 1) != 0;
    const bool osc2Free = (osc2Mode & 2) != 0;

    // estimate: OSC 2 fine tune span (+/-1.5 semitones across 0..127 centered at 64).
    const double osc2FineSemi = (double(params_[static_cast<size_t>(ParamId::Osc2Fine)]) - 64.0) * (1.5 / 64.0);
    const double osc2BaseNote = osc2Free ? (36.0 + masterCents) : commonNote;
    const double osc2Note = osc2BaseNote + double(params_[static_cast<size_t>(ParamId::Osc2Freq)])
                          + osc2FineSemi + mwO2F + e3O2F + lfoO2F + drift2;
    const double osc2Hz = std::clamp(440.0 * std::exp2((osc2Note - 69.0) / 12.0), 8.0, sampleRate_ * 0.45);
    const double osc2Inc = osc2Hz / sampleRate_;
    const double osc2Pw = pwParamToDuty(double(params_[static_cast<size_t>(ParamId::Osc2Pw)]) + mwO2Pw + e3O2Pw + lfoO2Pw);

    const bool o2Tri = params_[static_cast<size_t>(ParamId::Osc2Tri)] != 0;
    const bool o2Saw = params_[static_cast<size_t>(ParamId::Osc2Saw)] != 0;
    const bool o2Pul = params_[static_cast<size_t>(ParamId::Osc2Pul)] != 0;
    const bool o1Tri = params_[static_cast<size_t>(ParamId::Osc1Tri)] != 0;
    const bool o1Saw = params_[static_cast<size_t>(ParamId::Osc1Saw)] != 0;
    const bool o1Pul = params_[static_cast<size_t>(ParamId::Osc1Pul)] != 0;

    // Advance OSC 1 (with optional audio-rate X-Mod from current OSC 2 audio).
    const int xmodDest = params_[static_cast<size_t>(ParamId::XModDest)];
    const double xmodAmt = std::clamp((double(params_[static_cast<size_t>(ParamId::XModAmount)]) + mwXMod + e3XMod + lfoXMod) / 127.0, 0.0, 1.5);
    const bool xmodToOsc = (xmodDest == 1 || xmodDest == 3);
    const bool xmodToVcf = (xmodDest == 2 || xmodDest == 3);
    const double osc2RawPre = (xmodToOsc && xmodAmt > 1e-6)
        ? generateVcoWave(osc2Phase_, osc2Inc, osc2Pw, o2Tri, o2Saw, o2Pul)
        : 0.0;
    // Audio-rate linear/exponential FM from OSC 2 into OSC 1 (up to +/-30 semitones at max X-Mod).
    const double xmodOscSemi = xmodToOsc ? (osc2RawPre * xmodAmt * 30.0) : 0.0;

    const double osc1Note = commonNote + double(params_[static_cast<size_t>(ParamId::Osc1Freq)])
                          + mwO1F + e3O1F + lfoO1F + drift1 + xmodOscSemi;
    const double osc1Hz = std::clamp(440.0 * std::exp2((osc1Note - 69.0) / 12.0), 8.0, sampleRate_ * 0.45);
    const double osc1Inc = osc1Hz / sampleRate_;
    const double osc1Pw = pwParamToDuty(double(params_[static_cast<size_t>(ParamId::Osc1Pw)]) + mwO1Pw + e3O1Pw + lfoO1Pw);

    const double osc1Out = generateVcoWave(osc1Phase_, osc1Inc, osc1Pw, o1Tri, o1Saw, o1Pul);
    const double nextOsc1 = osc1Phase_ + osc1Inc;
    const bool osc1Wrapped = (nextOsc1 >= 1.0);
    const double wrapFrac1 = osc1Wrapped ? (nextOsc1 - double(int(nextOsc1))) : nextOsc1;
    const bool willSync = osc2Sync && osc1Wrapped;
    const double dSync = (willSync && osc1Inc > 1e-9) ? std::clamp(wrapFrac1 / osc1Inc, 0.0, 1.0) : 0.0;
    const double alphaSync = 1.0 - dSync;
    double osc2Out = generateVcoWave(osc2Phase_, osc2Inc, osc2Pw, o2Tri, o2Saw, o2Pul,
                                     osc2SyncSkip_, willSync ? alphaSync : 1.0) + osc2SyncBlep_;
    osc2SyncBlep_ = 0.0;
    osc2SyncSkip_ = false;
    const double old2 = osc2Phase_;
    osc1Phase_ = wrapFrac1;

    if (willSync) {
        // Subsample phase reset + 2-point PolyBLEP (plus post-BLEPs for slave edges crossed before reset).
        double ph2Before = old2 + osc2Inc * alphaSync;
        const double endPh2 = ph2Before;
        ph2Before -= double(int(ph2Before));
        const double jump = generateVcoWaveNaive(0.0, osc2Pw, o2Tri, o2Saw, o2Pul)
                          - generateVcoWaveNaive(ph2Before, osc2Pw, o2Tri, o2Saw, o2Pul);
        osc2Out += 0.5 * jump * dSync * dSync;
        double postCorr = -0.5 * jump * alphaSync * alphaSync;
        if (osc2Inc > 1e-12 && (o2Saw || o2Pul)) {
            const int active = (o2Tri ? 1 : 0) + (o2Saw ? 1 : 0) + (o2Pul ? 1 : 0);
            const double scale = active <= 1 ? 1.0 : (1.0 / std::sqrt(double(active)));
            auto addEdge = [&](double edge, double dir) noexcept {
                const double ePos = (edge > old2) ? edge : (edge + 1.0);
                if (ePos <= endPh2) {
                    const double t = (ePos - old2) / osc2Inc;
                    if (t < 1.0) postCorr -= scale * dir * t * t;
                }
            };
            if (o2Saw) addEdge(0.0, -1.0);
            if (o2Pul) {
                addEdge(0.0, +1.0);
                addEdge(osc2Pw, -1.0);
            }
        }
        osc2SyncBlep_ = postCorr;
        osc2SyncSkip_ = true;
        const double next2 = dSync * osc2Inc;
        osc2Phase_ = (next2 >= 1.0) ? (next2 - double(int(next2))) : next2;
    } else {
        osc2Phase_ += osc2Inc;
        if (osc2Phase_ >= 1.0) {
            osc2Phase_ -= double(int(osc2Phase_));
        }
    }

    // White noise generator (deterministic xorshift32).
    noiseRng_ ^= noiseRng_ << 13;
    noiseRng_ ^= noiseRng_ >> 17;
    noiseRng_ ^= noiseRng_ << 5;
    const double whiteNoise = double(int32_t(noiseRng_)) * (1.0 / 2147483648.0) * noiseSrScale_;

    // 8. Discrete Analog Mixer + External Input + pre-filter soft headroom overdrive.
    const double g1 = mixerChannelGain(double(params_[static_cast<size_t>(ParamId::Mix1)]) + mwO1Lvl + e3O1Lvl + lfoO1Lvl);
    const double g2 = mixerChannelGain(double(params_[static_cast<size_t>(ParamId::Mix2)]) + mwO2Lvl + e3O2Lvl + lfoO2Lvl);
    const double gN = mixerChannelGain(double(params_[static_cast<size_t>(ParamId::NoiseLevel)]) + mwNoise + e3Noise + lfoNoise);
    const double gExt = double(params_[static_cast<size_t>(ParamId::ExtInLevel)]) / 127.0;

    const double mixRaw = (osc1Out * g1 + osc2Out * g2 + whiteNoise * gN * 0.65) * 0.42 + extSample * gExt * 1.35;
    // estimate: warm asymmetric discrete mixer saturation past Mix > 100.
    const double mixSat = fastTanh(mixRaw * 1.05 + 0.02) - 0.0199973;

    // 9. Switchable 4-Cartridge VCF + Keytrack + ENV 1 + Bend VCF + X-Mod VCF + 303 Accent Macro.
    const int activeCart = params_[static_cast<size_t>(ParamId::CartridgeType)];
    const double accent01 = (activeCart == 2)
        ? (double(params_[static_cast<size_t>(ParamId::Accent303)]) / 127.0)
        : 0.0;

    const double baseCut = double(params_[static_cast<size_t>(ParamId::VcfCutoff)]);
    // Exact 1V/oct scaling matching cutoffParamToHz (10.66 octaves across 127 units) around C3 (MIDI 48).
    const double keyTrackNorm = double(params_[static_cast<size_t>(ParamId::VcfKeytrack)]) / 127.0;
    const double keyTrackUnits = (glidePitch_ - 48.0) * ((127.0 / 10.66) / 12.0) * keyTrackNorm;
    const double env1Units = env1Mod * (92.0 + accent01 * 38.0);
    const double bendVcfUnits = pitchBendSmooth_ * double(params_[static_cast<size_t>(ParamId::BendVcfAmount)]) * 0.60;
    const double xmodVcfUnits = xmodToVcf ? (osc2Out * xmodAmt * 64.0) : 0.0;
    const double accentCutBoost = accent01 * 24.0;

    const double totalCutoffParam = baseCut + keyTrackUnits + env1Units + bendVcfUnits
                                  + mwVcf + lfoVcf + xmodVcfUnits + accentCutBoost;
    const double cutoffHz = cutoffParamToHz(totalCutoffParam);
    lastCutoffHz_ = cutoffHz;

    const double resEff = std::clamp(
        double(params_[static_cast<size_t>(ParamId::VcfResonance)]) + mwRes + e3Res + lfoRes,
        0.0, 127.0);

    const double filtered = filters_.process(
        mixSat, cutoffHz, resEff,
        params_[static_cast<size_t>(ParamId::SemFilterMode)],
        accent01);

    // 10. Moog Source-Style Transistor-Array VCA + EXT IN GATE Hold + calibrated ceiling (<= 0 dBFS).
    const bool extThru = params_[static_cast<size_t>(ParamId::ExtInThru)] != 0;
    const double vcaGate = extThru ? std::max(env2Amp, 0.85) : env2Amp;
    const double patchVol = double(params_[static_cast<size_t>(ParamId::PatchVolume)]) / 127.0;
    const double vcaLfo = std::clamp(1.0 + lfoVol, 0.0, 1.5);
    const double accentVcaBoost = 1.0 + accent01 * 0.45 * e2Raw;
    // estimate: subtle transistor-array VCA punch shaping + strict <= 0.0 dBFS safety ceiling.
    const double vcaOut = filtered * vcaGate * patchVol * vcaLfo * accentVcaBoost * 0.78;
    return (vcaOut == 0.0) ? 0.0 : (0.94 * fastTanh(vcaOut * (1.0 / 0.94)));
}

void Atc1Engine::processBlock(float* outL, float* outR, const float* extIn, int numSamples, float masterGain) {
    const double gain = std::clamp(double(masterGain), 0.0, 2.0);
    for (int i = 0; i < numSamples; ++i) {
        const double ext = extIn != nullptr ? double(extIn[i]) : 0.0;
        const double sample = processOneSample(ext) * gain;
        const float clamped = static_cast<float>(std::clamp(sample, -0.995, 0.995));
        if (outL != nullptr) outL[i] = clamped;
        if (outR != nullptr) outR[i] = clamped;
        scope_[scopeWriteIdx_] = clamped;
        scopeWriteIdx_ = (scopeWriteIdx_ + 1) % kScopeSize;
    }
}

} // namespace atc1
