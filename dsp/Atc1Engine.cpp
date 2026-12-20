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
double polyBlamp(double t, double dt, double maxLook = 1.0) {
    if (dt <= 0.0) return 0.0;
    if (t < dt) {
        const double x = 1.0 - t / dt;
        return (dt / 6.0) * x * x * x;
    }
    if (t > 1.0 - dt) {
        const double ahead = (1.0 - t) / dt;
        if (ahead > maxLook) return 0.0;
        const double x = 1.0 - ahead;
        return (dt / 6.0) * x * x * x;
    }
    return 0.0;
}

// Raw linear sum matching HCF4016BE + 10 kOhm SIP summing; falling saw (1 - 2p) reinforces pulse (SE _soc & OpenAM-01).
double generateVcoWaveNaive(double phase, double pw01, bool tri, bool saw, bool pul) {
    double sum = 0.0;
    if (tri) sum += phase < 0.5 ? (4.0 * phase - 1.0) : (3.0 - 4.0 * phase);
    if (saw) sum += 1.0 - 2.0 * phase;
    if (pul) sum += (phase < pw01 ? 1.0 : -1.0) - (2.0 * pw01 - 1.0);
    return sum;
}

double generateVcoWave(double phase, double inc, double pw01, bool tri, bool saw, bool pul,
                       bool skipPostZero = false, double maxLook = 1.0) {
    double sum = 0.0;
    if (tri) {
        double rawTri = phase < 0.5 ? (4.0 * phase - 1.0) : (3.0 - 4.0 * phase);
        if (!skipPostZero || phase >= inc) {
            rawTri += 8.0 * polyBlamp(phase, inc, maxLook);
        }
        double halfShifted = phase - 0.5;
        if (halfShifted < 0.0) halfShifted += 1.0;
        rawTri -= 8.0 * polyBlamp(halfShifted, inc, maxLook);
        sum += rawTri;
    }
    if (saw) {
        double rawSaw = 1.0 - 2.0 * phase;
        rawSaw += polyBlep(phase, inc, skipPostZero, maxLook);
        sum += rawSaw;
    }
    if (pul) {
        double rawPul = phase < pw01 ? 1.0 : -1.0;
        rawPul += polyBlep(phase, inc, skipPostZero, maxLook);
        double shifted = phase - pw01;
        if (shifted < 0.0) shifted += 1.0;
        rawPul -= polyBlep(shifted, inc, false, maxLook);
        rawPul -= (2.0 * pw01 - 1.0);
        sum += rawPul;
    }
    return sum;
}

// Constant-rate glide (semitones/sec) anchored to ATC-1 P18 t=11 (~410 ST/s) and t=127 (2.5 ST/s)
// using OpenAM-01's normalized portaSec log-shape across the unmeasured range.
double glideRateStPerSec(int glideTime) {
    static const std::array<double, 128> lut = [] {
        auto portaSec = [](double u) {
            const double u2 = u * u;
            return 0.03465 * (std::exp2(5.353 * u) - 1.0) + 0.02876 * u + 0.11583 * u2 * u2 * u2;
        };
        const double p11 = std::log(portaSec(11.0 / 127.0));
        const double p127 = std::log(portaSec(1.0));
        std::array<double, 128> a{};
        a[0] = 1e9;
        for (int t = 1; t < 128; ++t) {
            const double frac = (std::log(portaSec(double(t) / 127.0)) - p11) / (p127 - p11);
            a[static_cast<size_t>(t)] = std::exp(std::log(410.0) + frac * (std::log(2.5) - std::log(410.0)));
        }
        return a;
    }();
    return lut[static_cast<size_t>(std::clamp(glideTime, 0, 127))];
}

// estimate: DAC-driven LM13600N OTA mixer gain curve (manual p. 7 notes overdrive past 100/127).
double mixerChannelGain(double level0to127) {
    const double x = std::clamp(level0to127 / 100.0, 0.0, 1.35);
    return x * x * 0.85;
}

double nextDriftNoise(uint32_t& rng) noexcept {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return double(int32_t(rng)) * (1.0 / 2147483648.0);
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
    // Band-limit white noise before fastTanh mixer saturation so 48/96/192 kHz stay RMS-matched.
    const double noiseFc = std::min(16500.0, sampleRate_ * 0.42);
    noiseLpAlpha_ = 1.0 - std::exp(-2.0 * kPi * noiseFc / sampleRate_);
    filters_.setSampleRate(sampleRate_);
    env1_.setSampleRate(sampleRate_);
    env2_.setSampleRate(sampleRate_);
    env3_.setSampleRate(sampleRate_);
    lfo1_.setSampleRate(sampleRate_);
    lfo2_.setSampleRate(sampleRate_);
    ctrlSmoothCoeff_ = 1.0 - std::exp(-1.0 / (0.010 * sampleRate_));
    paramSmoothCoeff_ = 1.0 - std::exp(-1.0 / (0.003 * sampleRate_));
    cutSmoothCoeff_ = 1.0 - std::exp(-1.0 / (0.0052 * sampleRate_));
    glideLagAlpha_ = 1.0 - std::exp(-1.0 / (0.0057 * sampleRate_));
    driftAlpha_ = 1.0 - std::exp(-1.0 / (0.40 * sampleRate_));
    // estimate: TB-303 CC 119 leaky-capacitor "wow" decay time constant (180 ms).
    accentWowAlpha_ = 1.0 - std::exp(-1.0 / (0.18 * sampleRate_));
    outHpCoeff_ = std::exp(-2.0 * kPi * 4.7 / sampleRate_);
    masterGainLen_ = std::max(1, static_cast<int>(std::lround(sampleRate_ * 0.005)));
    reset();
}

void Atc1Engine::snapVoiceSmoothers() {
    mix1Smooth_ = double(params_[static_cast<size_t>(ParamId::Mix1)]);
    mix2Smooth_ = double(params_[static_cast<size_t>(ParamId::Mix2)]);
    noiseSmooth_ = double(params_[static_cast<size_t>(ParamId::NoiseLevel)]);
    extInSmooth_ = double(params_[static_cast<size_t>(ParamId::ExtInLevel)]);
    extThruSmooth_ = params_[static_cast<size_t>(ParamId::ExtInThru)] != 0 ? 0.85 : 0.0;
    cutSmooth_ = double(params_[static_cast<size_t>(ParamId::VcfCutoff)]);
    resSmooth_ = double(params_[static_cast<size_t>(ParamId::VcfResonance)]);
    volSmooth_ = double(params_[static_cast<size_t>(ParamId::PatchVolume)]);
    smoothersValid_ = true;
}

void Atc1Engine::reset() {
    filters_.reset();
    masterGainCur_ = -1.0;
    masterGainLeft_ = 0;
    env1_.reset();
    env2_.reset();
    env3_.reset();
    accentWow_ = 0.0;
    lfo1_.reset(0x51A7C1u);
    lfo2_.reset(0xA7C151u);
    osc1Phase_ = 0.0;
    osc2Phase_ = 0.0;
    osc2SyncBlep_ = 0.0;
    osc2SyncSkip_ = false;
    glideRampPitch_ = targetPitch_;
    glidePitch_ = targetPitch_;
    drift1_ = drift1Target_ = 0.0;
    drift2_ = drift2Target_ = 0.0;
    drift1Count_ = drift2Count_ = 0;
    driftRng_ = 0x5E0A7C1Du;
    noiseRng_ = 0xA7C1CAFEu;
    noiseLp1_ = noiseLp2_ = 0.0;
    outHpX1_ = outHpY1_ = outHpX2_ = outHpY2_ = 0.0;
    noteCount_ = 0;
    gateOpen_ = false;
    sustainDown_ = false;
    hasPlayedNote_ = false;
    pitchBendTarget_ = pitchBendSmooth_ = 0.0;
    modWheelTarget_ = modWheelSmooth_ = 0.0;
    aftertouchTarget_ = aftertouchSmooth_ = 0.0;
    hasMidiClk_ = false;
    midiClkTicks_ = 0;
    transportWasPlaying_ = false;
    snapVoiceSmoothers();
    scope_.fill(0.0f);
    scopeWriteIdx_ = 0;
    updateHeldMasks();
}

void Atc1Engine::allNotesOff() {
    const int prevNote = gateOpen_ ? currentNote_ : -1;
    int write = 0;
    for (int i = 0; i < noteCount_; ++i) {
        if (sustainDown_) {
            noteStack_[static_cast<size_t>(i)].physicallyDown = false;
            ++write;
        }
    }
    noteCount_ = sustainDown_ ? write : 0;
    updateHeldMasks();
    if (!sustainDown_) {
        applyNoteSelection(prevNote, false, false);
    }
}

void Atc1Engine::panic() {
    noteCount_ = 0;
    gateOpen_ = false;
    sustainDown_ = false;
    env1_.reset();
    env2_.reset();
    env3_.reset();
    accentWow_ = 0.0;
    filters_.reset();
    outHpX1_ = outHpY1_ = outHpX2_ = outHpY2_ = 0.0;
    updateHeldMasks();
}

void Atc1Engine::loadPatch(const Patch& patch, bool resetEnvelopes) {
    for (size_t i = 0; i < kParamCount; ++i) {
        params_[i] = clampParam(allParams()[i], patch.params[i]);
    }
    lfo1Invert_ = (patch.raw[3] & 0x20u) != 0u;
    lfo2Invert_ = (patch.raw[7] & 0x20u) != 0u;
    legatoGlide_ = (patch.raw[44] & 0x02u) != 0u;
    filters_.setCartridge(params_[static_cast<size_t>(ParamId::CartridgeType)]);
    if (resetEnvelopes || !smoothersValid_) {
        snapVoiceSmoothers();
    }
    if (resetEnvelopes) {
        env1_.reset();
        env2_.reset();
        env3_.reset();
        accentWow_ = 0.0;
    }
}

void Atc1Engine::setParam(ParamId id, int val) {
    const auto& s = spec(id);
    const int clamped = clampParam(s, val);
    params_[static_cast<size_t>(id)] = clamped;
    if (id == ParamId::CartridgeType) {
        filters_.setCartridge(clamped);
    }
    if (!gateOpen_ && !env2_.isActive() && extThruSmooth_ < 1e-4 && id != ParamId::ExtInThru) {
        snapVoiceSmoothers();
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
    if (std::isfinite(bpm) && bpm > 0.0) {
        hostBpm_ = std::clamp(bpm, 20.0, 300.0);
    }
}

void Atc1Engine::setHostTransport(bool playing, double ppq, double bpm) {
    setHostTempo(bpm);
    if (!playing && transportWasPlaying_) {
        lfo2_.resetSync();
    }
    transportWasPlaying_ = playing;
    const int clkDiv = params_[static_cast<size_t>(ParamId::Lfo2ClockSync)];
    if (playing && clkDiv > 0 && std::isfinite(ppq) && ppq >= 0.0) {
        lfo2_.syncPhase(ppq / Atc1Lfo::beatsPerCycle(clkDiv));
    }
}

void Atc1Engine::onMidiClockStart() {
    hasMidiClk_ = false;
    midiClkTicks_ = 0;
    lfo2_.resetSync();
    if (params_[static_cast<size_t>(ParamId::Lfo2ClockSync)] > 0) {
        lfo2_.syncPhase(0.0);
    }
}

void Atc1Engine::onMidiClockTick() {
    if (hasMidiClk_ && sampleCounter_ > lastMidiClkSample_) {
        const double tickSec = double(sampleCounter_ - lastMidiClkSample_) / sampleRate_;
        if (tickSec > 0.005 && tickSec < 0.25) {
            hostBpm_ = std::clamp(60.0 / (tickSec * 24.0), 20.0, 300.0);
        }
    }
    lastMidiClkSample_ = sampleCounter_;
    hasMidiClk_ = true;
    ++midiClkTicks_;
    const int clkDiv = params_[static_cast<size_t>(ParamId::Lfo2ClockSync)];
    if (clkDiv > 0) {
        lfo2_.syncPhase((double(midiClkTicks_) / 24.0) / Atc1Lfo::beatsPerCycle(clkDiv));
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
    applyNoteSelection(prevNote, false, false);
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
    bool wasSustainedOnly = false;
    if (existingIdx >= 0) {
        wasSustainedOnly = !noteStack_[static_cast<size_t>(existingIdx)].physicallyDown;
        noteStack_[static_cast<size_t>(existingIdx)] = { midiNote, velocity, ord, true };
    }
    if (existingIdx < 0) {
        if (noteCount_ >= static_cast<int>(noteStack_.size())) {
            const int evict = selectEvictNote();
            noteStack_[static_cast<size_t>(evict)] = { midiNote, velocity, ord, true };
        }
        if (noteCount_ < static_cast<int>(noteStack_.size())) {
            noteStack_[static_cast<size_t>(noteCount_++)] = { midiNote, velocity, ord, true };
        }
    }

    updateHeldMasks();
    applyNoteSelection(prevNote, true, wasSustainedOnly);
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
    applyNoteSelection(prevNote, false, false);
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

int Atc1Engine::selectEvictNote() const {
    if (noteCount_ <= 1) return 0;
    const int prio = params_[static_cast<size_t>(ParamId::NotePriority)];
    int worstIdx = 0;
    for (int i = 1; i < noteCount_; ++i) {
        const auto& cand = noteStack_[static_cast<size_t>(i)];
        const auto& worst = noteStack_[static_cast<size_t>(worstIdx)];
        if (prio == 0 && cand.note > worst.note) { worstIdx = i; continue; }
        if (prio == 1 && cand.order < worst.order) { worstIdx = i; continue; }
        if (prio == 2 && cand.note < worst.note) { worstIdx = i; }
    }
    return worstIdx;
}

void Atc1Engine::applyNoteSelection(int prevNote, bool isFreshKeyOn, bool wasSustainedOnly) {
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
    if (isFreshKeyOn || !wasGateOpen || noteChanged) {
        currentVelocity_ = chosen.velocity;
    }
    gateOpen_ = true;

    const double newTarget = double(currentNote_);
    const bool glideEnabled = params_[static_cast<size_t>(ParamId::GlideOn)] != 0;
    const int autoInterval = params_[static_cast<size_t>(ParamId::AutoGlideInterval)];
    const bool multiTrig = params_[static_cast<size_t>(ParamId::MultiTrig)] != 0;
    // In LOW/HIGH priority, a non-winning fresh key must not retrigger (OpenAM-01 convention).
    const bool shouldRetrigger = !wasGateOpen || wasSustainedOnly || (isFreshKeyOn && multiTrig && noteChanged);

    // ATC-1 manual p. 14: non-zero Auto-Glide interval strictly overrides standard Glide.
    const bool useAutoGlide = glideEnabled && autoInterval != 0;
    const bool allowLegato = !legatoGlide_ || wasGateOpen;
    const bool useStdGlide = glideEnabled && autoInterval == 0 && hasPlayedNote_ && allowLegato;

    targetPitch_ = newTarget;
    if (useAutoGlide && isFreshKeyOn && (shouldRetrigger || noteChanged)) {
        glideRampPitch_ = newTarget + double(autoInterval);
        glidePitch_ = glideRampPitch_;
    }
    if (!useAutoGlide && !useStdGlide) {
        glideRampPitch_ = newTarget;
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

double Atc1Engine::processOneSample(double extSample, double masterGain) {
    // 1. Smooth real-time performance controllers & voice parameters (zipper-free).
    pitchBendSmooth_ += (pitchBendTarget_ - pitchBendSmooth_) * ctrlSmoothCoeff_;
    modWheelSmooth_ += (modWheelTarget_ - modWheelSmooth_) * ctrlSmoothCoeff_;
    aftertouchSmooth_ += (aftertouchTarget_ - aftertouchSmooth_) * ctrlSmoothCoeff_;
    mix1Smooth_ += (double(params_[static_cast<size_t>(ParamId::Mix1)]) - mix1Smooth_) * paramSmoothCoeff_;
    mix2Smooth_ += (double(params_[static_cast<size_t>(ParamId::Mix2)]) - mix2Smooth_) * paramSmoothCoeff_;
    noiseSmooth_ += (double(params_[static_cast<size_t>(ParamId::NoiseLevel)]) - noiseSmooth_) * paramSmoothCoeff_;
    extInSmooth_ += (double(params_[static_cast<size_t>(ParamId::ExtInLevel)]) - extInSmooth_) * paramSmoothCoeff_;
    const double extThruTgt = params_[static_cast<size_t>(ParamId::ExtInThru)] != 0 ? 0.85 : 0.0;
    extThruSmooth_ += (extThruTgt - extThruSmooth_) * paramSmoothCoeff_;
    cutSmooth_ += (double(params_[static_cast<size_t>(ParamId::VcfCutoff)]) - cutSmooth_) * cutSmoothCoeff_;
    resSmooth_ += (double(params_[static_cast<size_t>(ParamId::VcfResonance)]) - resSmooth_) * paramSmoothCoeff_;
    volSmooth_ += (double(params_[static_cast<size_t>(ParamId::PatchVolume)]) - volSmooth_) * paramSmoothCoeff_;

    // 2. Constant-rate linear-in-pitch glide + tau = 5.7 ms exponential lag whenever GlideOn=1 (even at t=0).
    const bool glideOn = params_[static_cast<size_t>(ParamId::GlideOn)] != 0;
    const int glideTime = params_[static_cast<size_t>(ParamId::GlideTime)];
    if (glideOn) {
        if (glideTime > 0) {
            const double step = glideRateStPerSec(glideTime) / sampleRate_;
            const double diff = targetPitch_ - glideRampPitch_;
            glideRampPitch_ += std::clamp(diff, -step, step);
        }
        if (glideTime <= 0) {
            glideRampPitch_ = targetPitch_;
        }
        glidePitch_ += (glideRampPitch_ - glidePitch_) * glideLagAlpha_;
    }
    if (!glideOn) {
        glideRampPitch_ = targetPitch_;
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
    const double atSrc = pressureEnabled_ ? aftertouchSmooth_ : modWheelSmooth_;
    const double atScaled = atSrc * (double(params_[static_cast<size_t>(ParamId::AftertouchDepth)]) / 99.0);
    if (std::abs(mwScaled) > 1e-6) routeCtrl16(params_[static_cast<size_t>(ParamId::ModWheelDest)], mwScaled);
    if (std::abs(atScaled) > 1e-6) routeCtrl16(params_[static_cast<size_t>(ParamId::AftertouchDest)], atScaled);

    // 4. Three exponential ADSR envelopes + velocity scaling (EA1, EA2, EA3) + ENV 1/3 invert.
    const double vel01 = std::clamp(double(currentVelocity_) / 127.0, 0.0, 1.0);
    auto velGain = [&](ParamId pVel) {
        const double sens = double(params_[static_cast<size_t>(pVel)]) / 127.0;
        return (1.0 - sens) + sens * vel01;
    };

    const int activeCart = params_[static_cast<size_t>(ParamId::CartridgeType)];
    const double accent01 = (activeCart == 2)
        ? (double(params_[static_cast<size_t>(ParamId::Accent303)]) / 127.0)
        : 0.0;
    const int rawE1Dec = params_[static_cast<size_t>(ParamId::Env1Decay)];
    // estimate: TB-303 accent clamps VCF decay toward ~200 ms (ExpAdsr LUT: 35->180 ms, 42->230 ms).
    const int targetCap = std::min(rawE1Dec, 36);
    const int e1Dec = (accent01 > 0.0)
        ? (rawE1Dec - static_cast<int>(std::lround(double(rawE1Dec - targetCap) * accent01)))
        : rawE1Dec;

    const double e1Raw = env1_.process(
        params_[static_cast<size_t>(ParamId::Env1Attack)],
        e1Dec,
        params_[static_cast<size_t>(ParamId::Env1Sustain)],
        params_[static_cast<size_t>(ParamId::Env1Release)]);
    if (accent01 > 0.0) {
        // estimate: resonance-scaled leaky RC "wow" accumulator (6x faster charge than decay).
        const double res01 = std::clamp(resSmooth_, 0.0, 127.0) * (1.0 / 127.0);
        const double wowDrive = e1Raw * accent01 * (0.35 + 0.65 * res01);
        const double wowAlpha = (wowDrive > accentWow_) ? (accentWowAlpha_ * 6.0) : accentWowAlpha_;
        accentWow_ = flushDenorm(accentWow_ + std::min(1.0, wowAlpha) * (wowDrive - accentWow_));
    }
    if (accent01 <= 0.0) {
        accentWow_ = 0.0;
    }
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

    const bool env1Inv = params_[static_cast<size_t>(ParamId::Env1Invert)] != 0;
    const bool env3Inv = params_[static_cast<size_t>(ParamId::Env3Invert)] != 0;
    const double e1Depth = std::clamp((double(params_[static_cast<size_t>(ParamId::Env1Amount)]) + mwE1A) / 127.0, 0.0, 1.5);
    const double e3Depth = std::clamp((double(params_[static_cast<size_t>(ParamId::Env3Amount)]) + mwE3A) / 127.0, 0.0, 1.5);
    const double e1Vel = velGain(ParamId::Env1VelSens);
    const double e3Vel = velGain(ParamId::Env3VelSens);

    const double env1Mod = env1Inv ? (e1Depth * (1.0 - e1Raw * e1Vel)) : (e1Raw * e1Depth * e1Vel);
    const double env2Amp = e2Raw * velGain(ParamId::Env2VelSens);
    const double env3Mod = env3Inv ? (e3Depth * (1.0 - e3Raw * e3Vel)) : (e3Raw * e3Depth * e3Vel);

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

    // 6. Two Software LFOs (continuous modulated rate; LFO 2 clock sync overrides free rate when > 0).
    const double lfo1RateEff = std::clamp(double(params_[static_cast<size_t>(ParamId::Lfo1Rate)]) + mwL1R + e3L1R, 0.0, 127.0);
    const double lfo1Hz = Atc1Lfo::rateParamToHz(lfo1RateEff);
    const double lfo1Val = lfo1_.process(lfo1Hz, params_[static_cast<size_t>(ParamId::Lfo1Wave)], lfo1Invert_);
    const double lfo1Amt = std::clamp((double(params_[static_cast<size_t>(ParamId::Lfo1Depth)]) + mwL1D + e3L1D) / 127.0, 0.0, 1.5);

    const int clkDiv = params_[static_cast<size_t>(ParamId::Lfo2ClockSync)];
    const double lfo2RateEff = std::clamp(double(params_[static_cast<size_t>(ParamId::Lfo2Rate)]) + mwL2R + e3L2R, 0.0, 127.0);
    const double lfo2Hz = clkDiv > 0
        ? Atc1Lfo::clockDivisionToHz(clkDiv, hostBpm_)
        : Atc1Lfo::rateParamToHz(lfo2RateEff);
    const double lfo2Val = lfo2_.process(lfo2Hz, params_[static_cast<size_t>(ParamId::Lfo2Wave)], lfo2Invert_);
    const double lfo2Amt = std::clamp((double(params_[static_cast<size_t>(ParamId::Lfo2Depth)]) + mwL2D + e3L2D) / 127.0, 0.0, 1.5);

    double lfoPitch = 0.0, lfoO1F = 0.0, lfoO2F = 0.0, lfoO1Pw = 0.0, lfoO2Pw = 0.0;
    double lfoO1Lvl = 0.0, lfoO2Lvl = 0.0, lfoXMod = 0.0, lfoNoise = 0.0;
    double lfoVcf = 0.0, lfoRes = 0.0, lfoVol = 0.0;

    auto routeLfo12 = [&](int dest, double mod) {
        switch (dest) {
            case 0:  lfoPitch += mod * 12.0; return;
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
            case 11: lfoVol   += mod * 0.62; return;
            default: return;
        }
    };
    routeLfo12(params_[static_cast<size_t>(ParamId::Lfo1Dest)], lfo1Val * lfo1Amt);
    routeLfo12(params_[static_cast<size_t>(ParamId::Lfo2Dest)], lfo2Val * lfo2Amt);

    // 7. Two discrete analog VCOs (OSC 2 feeds audio-rate X-Mod; 2x substep when X-Mod active).
    // estimate: subtle +/-0.4 cent random-walk analog thermal drift (OpenAM-01 convention).
    if (--drift1Count_ <= 0) {
        drift1Target_ = nextDriftNoise(driftRng_) * 0.004;
        drift1Count_ = int((0.3 + 0.5 * std::abs(nextDriftNoise(driftRng_))) * sampleRate_);
    }
    if (--drift2Count_ <= 0) {
        drift2Target_ = nextDriftNoise(driftRng_) * 0.004;
        drift2Count_ = int((0.3 + 0.5 * std::abs(nextDriftNoise(driftRng_))) * sampleRate_);
    }
    drift1_ += (drift1Target_ - drift1_) * driftAlpha_;
    drift2_ += (drift2Target_ - drift2_) * driftAlpha_;

    const double masterCents = double(params_[static_cast<size_t>(ParamId::MasterTune)]) * 0.01;
    const double octSemi = double(params_[static_cast<size_t>(ParamId::OctaveTranspose)]) * 12.0;
    const double bendSemi = pitchBendSmooth_ * double(params_[static_cast<size_t>(ParamId::BendOscRange)]);
    const double commonMod = octSemi + masterCents + bendSemi + lfoPitch + e3Pitch;
    const double pitchO1 = (glideDefeatMask_ & 0x01u) != 0u ? targetPitch_ : glidePitch_;
    const double pitchO2 = (glideDefeatMask_ & 0x02u) != 0u ? targetPitch_ : glidePitch_;
    const double pitchVcf = (glideDefeatMask_ & 0x04u) != 0u ? targetPitch_ : glidePitch_;

    const int osc2Mode = params_[static_cast<size_t>(ParamId::Osc2Mode)];
    const bool osc2Sync = (osc2Mode & 1) != 0;
    const bool osc2Free = (osc2Mode & 2) != 0;

    // estimate: OSC 2 fine tune span (+/-1.5 semitones across 0..127 centered at 64).
    const double osc2FineSemi = (double(params_[static_cast<size_t>(ParamId::Osc2Fine)]) - 64.0) * (1.5 / 64.0);
    // Measured P374 sidebands place OSC 2 Free Run near MIDI 14.1 (~18.43 Hz / D0), not C2.
    const double osc2BaseNote = osc2Free ? (14.1 + masterCents) : (pitchO2 + commonMod);
    const double osc2Note = osc2BaseNote + double(params_[static_cast<size_t>(ParamId::Osc2Freq)])
                          + osc2FineSemi + mwO2F + e3O2F + lfoO2F + drift2_;
    const double osc2HzBase = std::clamp(440.0 * std::exp2((osc2Note - 69.0) / 12.0), 8.0, sampleRate_ * 0.45);
    const double osc2Pw = pwParamToDuty(double(params_[static_cast<size_t>(ParamId::Osc2Pw)]) + mwO2Pw + e3O2Pw + lfoO2Pw);

    const bool o2Tri = params_[static_cast<size_t>(ParamId::Osc2Tri)] != 0;
    const bool o2Saw = params_[static_cast<size_t>(ParamId::Osc2Saw)] != 0;
    const bool o2Pul = params_[static_cast<size_t>(ParamId::Osc2Pul)] != 0;
    const bool o1Tri = params_[static_cast<size_t>(ParamId::Osc1Tri)] != 0;
    const bool o1Saw = params_[static_cast<size_t>(ParamId::Osc1Saw)] != 0;
    const bool o1Pul = params_[static_cast<size_t>(ParamId::Osc1Pul)] != 0;

    const int xmodDest = params_[static_cast<size_t>(ParamId::XModDest)];
    const double xmodAmt = std::clamp((double(params_[static_cast<size_t>(ParamId::XModAmount)]) + mwXMod + e3XMod + lfoXMod) / 127.0, 0.0, 1.5);
    const bool xmodToOsc = (xmodDest == 1 || xmodDest == 3);
    const bool xmodToVcf = (xmodDest == 2 || xmodDest == 3);
    const double osc1NoteBase = pitchO1 + commonMod + double(params_[static_cast<size_t>(ParamId::Osc1Freq)])
                              + mwO1F + e3O1F + lfoO1F + drift1_;
    const double osc1Pw = pwParamToDuty(double(params_[static_cast<size_t>(ParamId::Osc1Pw)]) + mwO1Pw + e3O1Pw + lfoO1Pw);

    const int vcoSub = (xmodToOsc && xmodAmt > 1e-6 && sampleRate_ <= 80000.0) ? 2 : 1;
    const double vcoSr = sampleRate_ * double(vcoSub);
    const double osc2Inc = osc2HzBase / vcoSr;
    double osc1Out = 0.0;
    double osc2Out = 0.0;
    for (int sub = 0; sub < vcoSub; ++sub) {
        const double osc2Pre = (xmodToOsc && xmodAmt > 1e-6)
            ? (generateVcoWave(osc2Phase_, osc2Inc, osc2Pw, o2Tri, o2Saw, o2Pul, osc2SyncSkip_) + osc2SyncBlep_)
            : 0.0;
        // Exponential FM from OSC 2 into OSC 1 (+/-12.8 ST for raw-summed waves, matched to P374).
        const double xmodOscSemi = xmodToOsc ? (osc2Pre * xmodAmt * 12.8) : 0.0;
        const double osc1Hz = std::clamp(440.0 * std::exp2((osc1NoteBase + xmodOscSemi - 69.0) / 12.0), 8.0, vcoSr * 0.45);
        const double osc1Inc = osc1Hz / vcoSr;

        const double o1s = generateVcoWave(osc1Phase_, osc1Inc, osc1Pw, o1Tri, o1Saw, o1Pul);
        const double nextOsc1 = osc1Phase_ + osc1Inc;
        const bool osc1Wrapped = (nextOsc1 >= 1.0);
        const double wrapFrac1 = osc1Wrapped ? (nextOsc1 - double(int(nextOsc1))) : nextOsc1;
        const bool willSync = osc2Sync && osc1Wrapped;
        const double dSync = (willSync && osc1Inc > 1e-9) ? std::clamp(wrapFrac1 / osc1Inc, 0.0, 1.0) : 0.0;
        const double alphaSync = 1.0 - dSync;
        double o2s = generateVcoWave(osc2Phase_, osc2Inc, osc2Pw, o2Tri, o2Saw, o2Pul,
                                     osc2SyncSkip_, willSync ? alphaSync : 1.0) + osc2SyncBlep_;
        osc2SyncBlep_ = 0.0;
        osc2SyncSkip_ = false;
        const double old2 = osc2Phase_;
        osc1Phase_ = wrapFrac1;

        if (willSync) {
            double ph2Before = old2 + osc2Inc * alphaSync;
            const double endPh2 = ph2Before;
            ph2Before -= double(int(ph2Before));
            const double jump = generateVcoWaveNaive(0.0, osc2Pw, o2Tri, o2Saw, o2Pul)
                              - generateVcoWaveNaive(ph2Before, osc2Pw, o2Tri, o2Saw, o2Pul);
            o2s += 0.5 * jump * dSync * dSync;
            double postCorr = -0.5 * jump * alphaSync * alphaSync;
            if (osc2Inc > 1e-12 && (o2Tri || o2Saw || o2Pul)) {
                auto addEdge = [&](double edge, double dir) noexcept {
                    const double ePos = (edge > old2) ? edge : (edge + 1.0);
                    if (ePos <= endPh2) {
                        const double t = (ePos - old2) / osc2Inc;
                        if (t < 1.0) postCorr -= dir * t * t;
                    }
                };
                auto addCorner = [&](double edge, double slopeJump) noexcept {
                    const double ePos = (edge > old2) ? edge : (edge + 1.0);
                    if (ePos <= endPh2) {
                        const double t = (ePos - old2) / osc2Inc;
                        if (t < 1.0) postCorr += slopeJump * (osc2Inc / 6.0) * t * t * t;
                    }
                };
                if (o2Tri) {
                    addCorner(0.0, +8.0);
                    addCorner(0.5, -8.0);
                    if (ph2Before >= 0.5) {
                        const double blampScale = 8.0 * (osc2Inc / 6.0);
                        o2s += blampScale * dSync * dSync * dSync;
                        postCorr += blampScale * alphaSync * alphaSync * alphaSync;
                    }
                }
                if (o2Saw) addEdge(0.0, +1.0);
                if (o2Pul) {
                    addEdge(0.0, +1.0);
                    addEdge(osc2Pw, -1.0);
                }
            }
            osc2SyncBlep_ = postCorr;
            osc2SyncSkip_ = true;
            const double next2 = dSync * osc2Inc;
            osc2Phase_ = (next2 >= 1.0) ? (next2 - double(int(next2))) : next2;
        }
        if (!willSync) {
            osc2Phase_ += osc2Inc;
            if (osc2Phase_ >= 1.0) {
                osc2Phase_ -= double(int(osc2Phase_));
            }
        }
        osc1Out += o1s;
        osc2Out += o2s;
    }
    const double invSub = 1.0 / double(vcoSub);
    osc1Out *= invSub;
    osc2Out *= invSub;

    // Band-limited white noise generator (deterministic xorshift32, 2-pole LP pre-mixer for SR invariance).
    noiseRng_ ^= noiseRng_ << 13;
    noiseRng_ ^= noiseRng_ >> 17;
    noiseRng_ ^= noiseRng_ << 5;
    const double rawNoise = double(int32_t(noiseRng_)) * (1.0 / 2147483648.0) * noiseSrScale_;
    noiseLp1_ = flushDenorm(noiseLp1_ + (rawNoise - noiseLp1_) * noiseLpAlpha_);
    noiseLp2_ = flushDenorm(noiseLp2_ + (noiseLp1_ - noiseLp2_) * noiseLpAlpha_);
    const double whiteNoise = noiseLp2_;

    // 8. LM13600N OTA Mixer + External Input + pre-filter soft headroom overdrive.
    const double g1 = mixerChannelGain(mix1Smooth_ + mwO1Lvl + e3O1Lvl + lfoO1Lvl);
    const double g2 = mixerChannelGain(mix2Smooth_ + mwO2Lvl + e3O2Lvl + lfoO2Lvl);
    const double gN = mixerChannelGain(noiseSmooth_ + mwNoise + e3Noise + lfoNoise);
    const double gExt = extInSmooth_ / 127.0;

    const double mixRaw = (osc1Out * g1 + osc2Out * g2 + whiteNoise * gN * 0.72) * 0.34 + extSample * gExt * 1.35;

    // 9. Switchable 4-Cartridge VCF + Keytrack (includes octSemi) + ENV 1 + Bend VCF + X-Mod VCF + 303 Accent.
    const double keyTrackNorm = double(params_[static_cast<size_t>(ParamId::VcfKeytrack)]) / 127.0;
    const double keyTrackUnits = (pitchVcf + octSemi - 48.0) * ((127.0 / 10.66) / 12.0) * keyTrackNorm;
    const double env1Units = env1Mod * (92.0 + accent01 * 38.0);
    const double bendVcfUnits = pitchBendSmooth_ * double(params_[static_cast<size_t>(ParamId::BendVcfAmount)]) * 0.60;
    // estimate: 303 accent base cutoff lift plus leaky-capacitor "wow" accumulation.
    const double accentCutBoost = accent01 * 18.0 + accentWow_ * 14.0;

    const double baseCutoffParam = cutSmooth_ + keyTrackUnits + env1Units + bendVcfUnits
                                 + mwVcf + lfoVcf + accentCutBoost;
    const bool hasXmodVcf = xmodToVcf && xmodAmt > 1e-6;
    const double xmodVcfScale = hasXmodVcf ? (xmodAmt * 64.0) : 0.0;
    const double baseCutoffHz = hasXmodVcf ? 0.0 : cutoffParamToHz(baseCutoffParam);
    lastCutoffHz_ = hasXmodVcf
        ? cutoffParamToHz(baseCutoffParam + osc2Out * xmodVcfScale)
        : baseCutoffHz;

    const double resEff = std::clamp(resSmooth_ + mwRes + e3Res + lfoRes, 0.0, 127.0);

    // 10. Oversampled mixer drive, VCF, and LM13600N OTA VCA + shared 2nd-order ~4.7 Hz AC-coupling HPF.
    const double vcaGate = std::max(env2Amp, extThruSmooth_);
    const double patchVol = volSmooth_ / 127.0;
    const double vcaLfo = std::clamp(1.0 + lfoVol, 0.0, 1.5);
    const double accentVcaBoost = 1.0 + accent01 * 0.45 * e2Raw;
    const double vcaGain = vcaGate * patchVol * vcaLfo * accentVcaBoost * 0.78;
    const int semMode = params_[static_cast<size_t>(ParamId::SemFilterMode)];

    // estimate: raised-headroom asymmetric OTA mixer saturation so Mix > 100 drives filter cores directly.
    const auto preFn = [](double xs) noexcept {
        constexpr double kMixHr = 2.8;
        constexpr double kMixBias = 0.015;
        constexpr double kMixBiasTanh = 0.0149988751; // tanh(0.015)
        return kMixHr * (fastTanh(xs * (1.05 / kMixHr) + kMixBias) - kMixBiasTanh);
    };
    const auto cutoffFn = [hasXmodVcf, baseCutoffHz, baseCutoffParam, xmodVcfScale](double xmodS) noexcept {
        return hasXmodVcf ? cutoffParamToHz(baseCutoffParam + xmodS * xmodVcfScale) : baseCutoffHz;
    };
    // estimate: LM13600N OTA differential-input soft saturation + oversampled masterGain ceiling.
    const auto postFn = [vcaGain, masterGain](double yf) noexcept {
        const double vcaIn = 1.35 * fastTanh(yf * (1.0 / 1.35));
        const double vcaOut = vcaIn * vcaGain * masterGain;
        return (vcaOut == 0.0) ? 0.0 : (0.94 * fastTanh(vcaOut * (1.0 / 0.94)));
    };

    const double clipped = filters_.processOversampled(
        mixRaw, osc2Out, hasXmodVcf, resEff, semMode, accent01,
        preFn, cutoffFn, postFn);
    outHpY1_ = flushDenorm(clipped - outHpX1_ + outHpCoeff_ * outHpY1_);
    outHpX1_ = clipped;
    outHpY2_ = flushDenorm(outHpY1_ - outHpX2_ + outHpCoeff_ * outHpY2_);
    outHpX2_ = outHpY1_;
    ++sampleCounter_;
    return outHpY2_;
}

void Atc1Engine::processBlock(float* outL, float* outR, const float* extIn, int numSamples, float masterGain) {
    const double targetGain = std::clamp(std::isfinite(masterGain) ? double(masterGain) : 0.0, 0.0, 2.0);
    for (int i = 0; i < numSamples; ++i) {
        if (masterGainCur_ < 0.0) {
            masterGainCur_ = masterGainTarget_ = targetGain;
            masterGainLeft_ = 0;
        } else if (std::fabs(targetGain - masterGainTarget_) > 0.0) {
            masterGainTarget_ = targetGain;
            masterGainStep_ = (masterGainTarget_ - masterGainCur_) / double(masterGainLen_);
            masterGainLeft_ = masterGainLen_;
        }
        if (masterGainLeft_ > 0)
            masterGainCur_ = (--masterGainLeft_ > 0) ? (masterGainCur_ + masterGainStep_) : masterGainTarget_;

        const double ext = (extIn != nullptr && std::isfinite(extIn[i])) ? double(extIn[i]) : 0.0;
        const double sample = processOneSample(ext, masterGainCur_);
        const double safe = std::isfinite(sample) ? sample : 0.0;
        // Soft knee only catches rare sub-10 Hz HPF overshoots above 0.96; masterGain saturation is already oversampled.
        const double absS = std::abs(safe);
        const float clamped = static_cast<float>(
            absS <= 0.96 ? safe : std::copysign(0.96 + 0.035 * fastTanh((absS - 0.96) * (1.0 / 0.035)), safe));
        if (outL != nullptr) outL[i] = clamped;
        if (outR != nullptr) outR[i] = clamped;
        scope_[scopeWriteIdx_] = clamped;
        scopeWriteIdx_ = (scopeWriteIdx_ + 1) % kScopeSize;
    }
}

} // namespace atc1
