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

// Raw linear sum matching HCF4016BE + 10 kOhm SIP summing; falling saw (1 - 2p) reinforces pulse (_soc & OpenAM-01).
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
    for (auto& v : polyVoices_) {
        v.filters.setSampleRate(sampleRate_);
    }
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
    resetMultiVoices();
    snapVoiceSmoothers();
    scope_.fill(0.0f);
    scopeWriteIdx_ = 0;
    updateHeldMasks();
}

void Atc1Engine::resetMultiVoices() {
    const int cart = std::clamp(params_[static_cast<size_t>(ParamId::CartridgeType)], 0, 3);
    for (int i = 0; i < kMaxVoices; ++i) {
        auto& v = polyVoices_[static_cast<size_t>(i)];
        v.filters.setCartridge(cart);
        v.filters.reset();
        v.body = {};
        v.transition = {};
        v.lastActiveSample = sampleCounter_;
        v.groupOrder = 0;
        v.noiseRng = 0xA7C10000u ^ (static_cast<uint32_t>(i + 1) * 0x9E3779B9u);
        v.osc1Phase = std::fmod(double(i + 1) * 0.618033988749895, 1.0);
        v.osc2Phase = std::fmod(double(i + 1) * 0.381966011250105 + 0.17, 1.0);
        v.osc2SyncBlep = 0.0;
        v.lastOsc1Hz = 130.81 + double(i) * 0.23;
        v.lastOsc2Hz = 130.81 + double(i) * 0.31;
        v.noiseLp1 = v.noiseLp2 = 0.0;
        v.accentWow = 0.0;
        v.env1Val = v.env2Val = v.env3Val = 0.0;
        v.env1Stage = v.env2Stage = v.env3Stage = ExpAdsr::Stage::Idle;
        v.targetPitch = v.glideRampPitch = v.glidePitch = 60.0;
        v.panL = v.panR = v.centerGain = 1.0f;
        v.wander1 = v.wander2 = 0.0f;
        v.note = 60;
        v.velocity = 100;
        v.slot = i;
        v.stackCount = 1;
        v.tuneCountdown = 0;
        v.osc2SyncSkip = false;
        v.gateOpen = false;
        v.sustained = false;
        v.freshTrigger = false;
    }
    sumStage_ = {};
    unisonSeed_ = 0xA7C12026u;
    polyGroupCounter_ = 0;
    polyPhysLo_ = polyPhysHi_ = 0;
    activeMultiVoices_ = 0;
    lastPolyNote_ = -1;
    lastMultiEnv3Mod_ = 0.0;
    outHpLX1_ = outHpLY1_ = outHpLX2_ = outHpLY2_ = 0.0;
    outHpRX1_ = outHpRY1_ = outHpRX2_ = outHpRY2_ = 0.0;
}

void Atc1Engine::releaseAllMultiVoices(int keep) {
    for (int i = 0; i < kMaxVoices; ++i) {
        if (i == keep) continue;
        auto& v = polyVoices_[static_cast<size_t>(i)];
        v.gateOpen = false;
        v.sustained = false;
        if (v.env1Stage != ExpAdsr::Stage::Idle) v.env1Stage = ExpAdsr::Stage::Release;
        if (v.env2Stage != ExpAdsr::Stage::Idle) v.env2Stage = ExpAdsr::Stage::Release;
        if (v.env3Stage != ExpAdsr::Stage::Idle) v.env3Stage = ExpAdsr::Stage::Release;
    }
}

void Atc1Engine::wakeCardPhases(PolyVoice& v) noexcept {
    if (sampleCounter_ > v.lastActiveSample) {
        const double elapsed = double(sampleCounter_ - v.lastActiveSample);
        const double d1 = elapsed * std::clamp(v.lastOsc1Hz / sampleRate_, 1e-6, 0.45);
        const double d2 = elapsed * std::clamp(v.lastOsc2Hz / sampleRate_, 1e-6, 0.45);
        v.osc1Phase += d1 - std::floor(d1);
        if (v.osc1Phase >= 1.0) v.osc1Phase -= 1.0;
        v.osc2Phase += d2 - std::floor(d2);
        if (v.osc2Phase >= 1.0) v.osc2Phase -= 1.0;
    }
    v.lastActiveSample = sampleCounter_;
}

void Atc1Engine::triggerStackCards(const int* cardIndices, int count, int midiNote, int velocity,
                                   double startPitch, bool useGlide, uint32_t groupOrder) {
    if (count <= 0) return;
    openam_unison::Settings uni;
    uni.model = params_[static_cast<size_t>(ParamId::UnisonAnalog)];
    uni.body = unisonBody_;
    uni.vintage = unisonVintage_;
    const float detuneCents = (params_[static_cast<size_t>(ParamId::UnisonOn)] != 0 && count >= 2)
        ? static_cast<float>(params_[static_cast<size_t>(ParamId::UnisonDetune)])
        : 0.0f;

    for (int k = 0; k < count; ++k) {
        wakeCardPhases(polyVoices_[static_cast<size_t>(cardIndices[k])]);
    }

    int assignedSlots[kMaxVoices]{};
    for (int k = 0; k < count; ++k) assignedSlots[k] = k;

    if (uni.model != 0 && count >= 2) {
        const bool o1On = (params_[static_cast<size_t>(ParamId::Osc1Tri)]
                         | params_[static_cast<size_t>(ParamId::Osc1Saw)]
                         | params_[static_cast<size_t>(ParamId::Osc1Pul)]) != 0;
        const bool o2On = (params_[static_cast<size_t>(ParamId::Osc2Tri)]
                         | params_[static_cast<size_t>(ParamId::Osc2Saw)]
                         | params_[static_cast<size_t>(ParamId::Osc2Pul)]) != 0;
        const double g1 = o1On ? mixerChannelGain(double(params_[static_cast<size_t>(ParamId::Mix1)])) : 0.0;
        const double g2 = o2On ? mixerChannelGain(double(params_[static_cast<size_t>(ParamId::Mix2)])) : 0.0;
        const int osc2Mode = params_[static_cast<size_t>(ParamId::Osc2Mode)];
        const bool osc2Sync = (osc2Mode & 1) != 0;
        const bool osc2Free = (osc2Mode & 2) != 0;
        const double o1Semi = double(params_[static_cast<size_t>(ParamId::Osc1Freq)]);
        const double o2Semi = double(params_[static_cast<size_t>(ParamId::Osc2Freq)])
                            + (double(params_[static_cast<size_t>(ParamId::Osc2Fine)]) - 64.0) * (1.5 / 64.0);
        const bool pairUnison = !osc2Sync && !osc2Free && g1 > 1e-6 && g2 > 1e-6 && std::abs(o2Semi - o1Semi) < 0.35;
        const bool useOsc2Dom = !pairUnison && !osc2Sync && !osc2Free && g2 > g1;

        float px[kMaxVoices]{};
        float py[kMaxVoices]{};
        for (int k = 0; k < count; ++k) {
            const auto& v = polyVoices_[static_cast<size_t>(cardIndices[k])];
            if (pairUnison) {
                const float a1 = 6.28318531f * static_cast<float>(v.osc1Phase);
                const float a2 = 6.28318531f * static_cast<float>(v.osc2Phase);
                const float wx = static_cast<float>(g1) * std::cos(a1) + static_cast<float>(g2) * std::cos(a2);
                const float wy = static_cast<float>(g1) * std::sin(a1) + static_cast<float>(g2) * std::sin(a2);
                const float len = std::hypot(wx, wy);
                px[k] = len > 1e-5f ? (wx / len) : 1.0f;
                py[k] = len > 1e-5f ? (wy / len) : 0.0f;
                continue;
            }
            const float a = 6.28318531f * static_cast<float>(useOsc2Dom ? v.osc2Phase : v.osc1Phase);
            px[k] = std::cos(a);
            py[k] = std::sin(a);
        }

        const double baseNote = double(midiNote)
                              + double(params_[static_cast<size_t>(ParamId::OctaveTranspose)]) * 12.0
                              + double(params_[static_cast<size_t>(ParamId::MasterTune)]) * 0.01
                              + (useOsc2Dom ? o2Semi : o1Semi);
        const float hz = static_cast<float>(
            std::clamp(440.0 * std::exp2((baseNote - 69.0) / 12.0), 16.0, sampleRate_ * 0.40));
        openam_unison::chooseSlotsPhasors(assignedSlots, px, py, count, hz, detuneCents, uni, ++unisonSeed_);
    }

    const int cart = std::clamp(params_[static_cast<size_t>(ParamId::CartridgeType)], 0, 3);
    int activeCnt = 0;
    for (int k = 0; k < count; ++k) {
        auto& v = polyVoices_[static_cast<size_t>(cardIndices[k])];
        const bool wasIdle = (v.env2Stage == ExpAdsr::Stage::Idle);
        v.filters.setCartridge(cart);
        if (wasIdle) {
            v.filters.reset();
            v.body = {};
            v.accentWow = 0.0;
            v.env1Val = v.env2Val = v.env3Val = 0.0;
        }
        v.groupOrder = groupOrder;
        v.note = midiNote;
        v.velocity = velocity;
        v.slot = assignedSlots[k];
        v.stackCount = count;
        v.targetPitch = double(midiNote);
        v.glideRampPitch = useGlide ? startPitch : double(midiNote);
        v.glidePitch = v.glideRampPitch;
        v.gateOpen = true;
        v.sustained = false;
        v.freshTrigger = true;
        v.tuneCountdown = 0;
        v.env1Stage = ExpAdsr::Stage::Attack;
        v.env2Stage = ExpAdsr::Stage::Attack;
        v.env3Stage = ExpAdsr::Stage::Attack;
    }
    for (const auto& v : polyVoices_) {
        if (v.isActive()) ++activeCnt;
    }
    activeMultiVoices_ = activeCnt;
}

void Atc1Engine::syncPolyGateState() noexcept {
    bool anyOpen = false;
    for (const auto& v : polyVoices_) {
        if (v.gateOpen) {
            anyOpen = true;
            break;
        }
    }
    gateOpen_ = anyOpen;
}

void Atc1Engine::polyNoteOn(int midiNote, int velocity) {
    if (midiNote < 64) polyPhysLo_ |= (uint64_t(1) << midiNote);
    else polyPhysHi_ |= (uint64_t(1) << (midiNote - 64));

    const bool anyWasOpen = gateOpen_;
    const int stackN = activeStackSize();
    int cards[kMaxVoices]{};
    int foundExisting = 0;

    for (int i = 0; i < kMaxVoices && foundExisting < stackN; ++i) {
        if (polyVoices_[static_cast<size_t>(i)].gateOpen
            && polyVoices_[static_cast<size_t>(i)].note == midiNote) {
            cards[foundExisting++] = i;
        }
    }

    bool used[kMaxVoices]{};
    for (int k = 0; k < foundExisting; ++k) used[cards[k]] = true;

    // 1. Prefer completely idle cards.
    for (int i = 0; i < kMaxVoices && foundExisting < stackN; ++i) {
        if (!used[i] && !polyVoices_[static_cast<size_t>(i)].isActive()) {
            used[i] = true;
            cards[foundExisting++] = i;
        }
    }

    // 2. Prefer oldest releasing cards, then oldest held cards.
    while (foundExisting < stackN) {
        int bestIdx = -1;
        bool bestReleasing = false;
        uint32_t bestOrder = 0xFFFFFFFFu;
        for (int i = 0; i < kMaxVoices; ++i) {
            if (used[i]) continue;
            const auto& cand = polyVoices_[static_cast<size_t>(i)];
            const bool isRel = !cand.gateOpen;
            if (bestIdx < 0
                || (isRel && !bestReleasing)
                || (isRel == bestReleasing && cand.groupOrder < bestOrder)) {
                bestIdx = i;
                bestReleasing = isRel;
                bestOrder = cand.groupOrder;
            }
        }
        if (bestIdx < 0) break;
        used[bestIdx] = true;
        cards[foundExisting++] = bestIdx;
    }

    const bool glideEnabled = params_[static_cast<size_t>(ParamId::GlideOn)] != 0;
    const int autoInterval = params_[static_cast<size_t>(ParamId::AutoGlideInterval)];
    const bool useAuto = glideEnabled && autoInterval != 0;
    const bool allowLegato = !legatoGlide_ || anyWasOpen;
    const bool useStd = glideEnabled && autoInterval == 0 && lastPolyNote_ >= 0 && allowLegato;
    const double startPitch = useAuto
        ? (double(midiNote) + double(autoInterval))
        : (useStd ? double(lastPolyNote_) : double(midiNote));

    triggerStackCards(cards, foundExisting, midiNote, velocity,
                      startPitch, useAuto || useStd, ++polyGroupCounter_);
    lastPolyNote_ = midiNote;
    currentNote_ = midiNote;
    currentVelocity_ = velocity;
    hasPlayedNote_ = true;

    const bool multiTrig = params_[static_cast<size_t>(ParamId::MultiTrig)] != 0;
    if (!anyWasOpen || multiTrig) {
        if (params_[static_cast<size_t>(ParamId::Lfo1KeySync)] != 0) lfo1_.keyReset();
        if (params_[static_cast<size_t>(ParamId::Lfo2KeySync)] != 0) lfo2_.keyReset();
    }
    syncPolyGateState();
    updateHeldMasks();
}

void Atc1Engine::polyNoteOff(int midiNote) {
    if (midiNote < 64) polyPhysLo_ &= ~(uint64_t(1) << midiNote);
    else polyPhysHi_ &= ~(uint64_t(1) << (midiNote - 64));

    for (auto& v : polyVoices_) {
        if (!v.gateOpen || v.note != midiNote) continue;
        if (sustainDown_) {
            v.sustained = true;
            continue;
        }
        v.gateOpen = false;
        v.sustained = false;
        if (v.env1Stage != ExpAdsr::Stage::Idle) v.env1Stage = ExpAdsr::Stage::Release;
        if (v.env2Stage != ExpAdsr::Stage::Idle) v.env2Stage = ExpAdsr::Stage::Release;
        if (v.env3Stage != ExpAdsr::Stage::Idle) v.env3Stage = ExpAdsr::Stage::Release;
    }
    syncPolyGateState();
    updateHeldMasks();
}

void Atc1Engine::allNotesOff() {
    polyPhysLo_ = 0;
    polyPhysHi_ = 0;
    if (isPolyMode()) {
        for (auto& v : polyVoices_) {
            if (!v.gateOpen) continue;
            if (sustainDown_) {
                v.sustained = true;
                continue;
            }
            v.gateOpen = false;
            if (v.env1Stage != ExpAdsr::Stage::Idle) v.env1Stage = ExpAdsr::Stage::Release;
            if (v.env2Stage != ExpAdsr::Stage::Idle) v.env2Stage = ExpAdsr::Stage::Release;
            if (v.env3Stage != ExpAdsr::Stage::Idle) v.env3Stage = ExpAdsr::Stage::Release;
        }
        syncPolyGateState();
        updateHeldMasks();
        return;
    }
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
    resetMultiVoices();
    updateHeldMasks();
}

void Atc1Engine::loadPatch(const Patch& patch, bool resetEnvelopes) {
    const bool wasMulti = isMultiMode();
    const bool wasPoly = isPolyMode();
    for (size_t i = 0; i < kParamCount; ++i) {
        params_[i] = clampParam(allParams()[i], patch.params[i]);
    }
    lfo1Invert_ = (patch.raw[3] & 0x20u) != 0u;
    lfo2Invert_ = (patch.raw[7] & 0x20u) != 0u;
    legatoGlide_ = (patch.raw[44] & 0x02u) != 0u;
    const int cart = params_[static_cast<size_t>(ParamId::CartridgeType)];
    filters_.setCartridge(cart);
    for (auto& v : polyVoices_) {
        v.filters.setCartridge(cart);
    }
    if (resetEnvelopes || !smoothersValid_) {
        snapVoiceSmoothers();
    }
    if (resetEnvelopes) {
        env1_.reset();
        env2_.reset();
        env3_.reset();
        accentWow_ = 0.0;
        resetMultiVoices();
    } else if (wasMulti != isMultiMode() || wasPoly != isPolyMode()) {
        releaseAllMultiVoices();
        if (!isMultiMode() && !gateOpen_) {
            resetMultiVoices();
        }
    }
}

// processMultiVoiceSample does not render the mono voice. Card 0 plays the mono release or the EXT IN GATE drone.
void Atc1Engine::handMonoVoiceToCard0() {
    auto& v = polyVoices_[0];
    v.filters = filters_;
    v.transition = {};
    v.osc1Phase = osc1Phase_;
    v.osc2Phase = osc2Phase_;
    v.osc2SyncBlep = osc2SyncBlep_;
    v.osc2SyncSkip = osc2SyncSkip_;
    v.accentWow = accentWow_;
    v.extSend = 1.0;
    v.env1Val = env1_.currentValue();
    v.env2Val = env2_.currentValue();
    v.env3Val = env3_.currentValue();
    v.env1Stage = env1_.isActive() ? ExpAdsr::Stage::Release : ExpAdsr::Stage::Idle;
    v.env2Stage = env2_.isActive() ? ExpAdsr::Stage::Release : ExpAdsr::Stage::Idle;
    v.env3Stage = env3_.isActive() ? ExpAdsr::Stage::Release : ExpAdsr::Stage::Idle;
    v.targetPitch = targetPitch_;
    v.glideRampPitch = glideRampPitch_;
    v.glidePitch = glidePitch_;
    v.note = currentNote_;
    v.velocity = currentVelocity_;
    v.slot = 0;
    v.stackCount = 1;
    v.panL = v.panR = v.centerGain = 1.0f;
    outHpLX1_ = outHpRX1_ = outHpX1_;
    outHpLY1_ = outHpRY1_ = outHpY1_;
    outHpLX2_ = outHpRX2_ = outHpX2_;
    outHpLY2_ = outHpRY2_ = outHpY2_;
    activeMultiVoices_ = 1;
    env1_.reset();
    env2_.reset();
    env3_.reset();
}

void Atc1Engine::setParam(ParamId id, int val) {
    const auto& s = spec(id);
    const int clamped = clampParam(s, val);
    const int prev = params_[static_cast<size_t>(id)];
    params_[static_cast<size_t>(id)] = clamped;
    if (id == ParamId::CartridgeType) {
        filters_.setCartridge(clamped);
        for (auto& v : polyVoices_) {
            v.filters.setCartridge(clamped);
        }
    }
    if ((id == ParamId::UnisonOn || id == ParamId::UnisonPoly || id == ParamId::UnisonVoices) && clamped != prev) {
        if (id == ParamId::UnisonPoly) {
            if (clamped != 0 && params_[static_cast<size_t>(ParamId::UnisonOn)] == 0
                && activeMultiVoices_ == 0 && (env2_.isActive() || extThruSmooth_ > 1e-4)) {
                handMonoVoiceToCard0();
            }
            // Poly off keeps the newest held note.
            int kept = -1;
            if (clamped == 0 && params_[static_cast<size_t>(ParamId::UnisonOn)] == 0) {
                for (int i = 0; i < kMaxVoices; ++i) {
                    const auto& v = polyVoices_[static_cast<size_t>(i)];
                    if (v.gateOpen && (kept < 0 || v.groupOrder > polyVoices_[static_cast<size_t>(kept)].groupOrder)) {
                        kept = i;
                    }
                }
            }
            const int keptNote = kept < 0 ? -1 : polyVoices_[static_cast<size_t>(kept)].note;
            const bool keptDown = keptNote >= 0
                && (((keptNote < 64 ? polyPhysLo_ >> keptNote : polyPhysHi_ >> (keptNote - 64)) & 1u) != 0u);
            noteCount_ = 0;
            polyPhysLo_ = polyPhysHi_ = 0;
            gateOpen_ = false;
            env1_.release();
            env2_.release();
            env3_.release();
            releaseAllMultiVoices(kept);
            if (kept >= 0) {
                const auto& v = polyVoices_[static_cast<size_t>(kept)];
                noteStack_[0] = { v.note, v.velocity, ++noteOrderCounter_, keptDown };
                noteCount_ = 1;
                gateOpen_ = true;
                currentNote_ = v.note;
                currentVelocity_ = v.velocity;
                targetPitch_ = v.targetPitch;
                glideRampPitch_ = v.glideRampPitch;
                glidePitch_ = v.glidePitch;
            }
            updateHeldMasks();
        } else if (!isMultiMode()) {
            // Card 0 keeps a held note and takes new notes until the released cards finish.
            const bool keepCard0 = gateOpen_ && polyVoices_[0].gateOpen;
            releaseAllMultiVoices(keepCard0 ? 0 : -1);
            if (keepCard0) {
                polyVoices_[0].stackCount = 1;
                polyVoices_[0].slot = 0;
            } else if (gateOpen_) {
                env1_.trigger(false);
                env2_.trigger(false);
                env3_.trigger(false);
            }
        } else if (!isPolyMode() && gateOpen_) {
            const int n = activeStackSize();
            int cards[kMaxVoices]{};
            int newCards[kMaxVoices]{};
            int newCount = 0;
            for (int i = 0; i < kMaxVoices; ++i) {
                auto& v = polyVoices_[static_cast<size_t>(i)];
                if (i < n) {
                    cards[i] = i;
                    v.stackCount = n;
                    if (!v.gateOpen) {
                        newCards[newCount++] = i;
                    }
                } else if (v.gateOpen) {
                    v.gateOpen = false;
                    if (v.env1Stage != ExpAdsr::Stage::Idle) v.env1Stage = ExpAdsr::Stage::Release;
                    if (v.env2Stage != ExpAdsr::Stage::Idle) v.env2Stage = ExpAdsr::Stage::Release;
                    if (v.env3Stage != ExpAdsr::Stage::Idle) v.env3Stage = ExpAdsr::Stage::Release;
                }
            }
            if (prev == 0 && id == ParamId::UnisonOn) {
                triggerStackCards(cards, n, currentNote_, currentVelocity_, glidePitch_, true, ++polyGroupCounter_);
                env1_.reset();
                env2_.reset();
                env3_.reset();
            } else if (newCount > 0) {
                for (int k = 0; k < newCount; ++k) {
                    const int idx = newCards[k];
                    auto& v = polyVoices_[static_cast<size_t>(idx)];
                    wakeCardPhases(v);
                    v.filters.setCartridge(params_[static_cast<size_t>(ParamId::CartridgeType)]);
                    v.note = currentNote_;
                    v.velocity = currentVelocity_;
                    v.slot = idx;
                    v.stackCount = n;
                    v.targetPitch = targetPitch_;
                    v.glideRampPitch = glideRampPitch_;
                    v.glidePitch = glidePitch_;
                    v.gateOpen = true;
                    v.sustained = false;
                    v.freshTrigger = true;
                    v.tuneCountdown = 0;
                    v.env1Stage = ExpAdsr::Stage::Attack;
                    v.env2Stage = ExpAdsr::Stage::Attack;
                    v.env3Stage = ExpAdsr::Stage::Attack;
                }
                activeMultiVoices_ = std::max(activeMultiVoices_, n);
            }
        } else if (prev == 0 && id == ParamId::UnisonOn && activeMultiVoices_ == 0
                   && (env2_.isActive() || extThruSmooth_ > 1e-4)) {
            handMonoVoiceToCard0();
        }
    }
    if (!gateOpen_ && !env2_.isActive() && activeMultiVoices_ == 0
        && extThruSmooth_ < 1e-4 && id != ParamId::ExtInThru) {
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

    if (isPolyMode()) {
        for (auto& v : polyVoices_) {
            if (!v.gateOpen || !v.sustained) continue;
            const bool phys = (v.note >= 0 && v.note < 64)
                ? ((polyPhysLo_ & (uint64_t(1) << v.note)) != 0)
                : ((v.note >= 64 && v.note < 128) && ((polyPhysHi_ & (uint64_t(1) << (v.note - 64))) != 0));
            if (phys) {
                v.sustained = false;
                continue;
            }
            v.gateOpen = false;
            v.sustained = false;
            if (v.env1Stage != ExpAdsr::Stage::Idle) v.env1Stage = ExpAdsr::Stage::Release;
            if (v.env2Stage != ExpAdsr::Stage::Idle) v.env2Stage = ExpAdsr::Stage::Release;
            if (v.env3Stage != ExpAdsr::Stage::Idle) v.env3Stage = ExpAdsr::Stage::Release;
        }
        syncPolyGateState();
        updateHeldMasks();
        return;
    }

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
    if (isPolyMode()) {
        polyNoteOn(midiNote, velocity);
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
    if (isPolyMode()) {
        polyNoteOff(midiNote);
        return;
    }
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
        if (isMultiMode() || activeMultiVoices_ > 0) {
            releaseAllMultiVoices();
        }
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

    if (isMultiMode() || activeMultiVoices_ > 0) {
        const int n = activeStackSize();
        if (shouldRetrigger) {
            int cards[kMaxVoices]{};
            for (int i = 0; i < n; ++i) cards[i] = i;
            for (int i = n; i < kMaxVoices; ++i) {
                auto& v = polyVoices_[static_cast<size_t>(i)];
                if (v.gateOpen) {
                    v.gateOpen = false;
                    if (v.env1Stage != ExpAdsr::Stage::Idle) v.env1Stage = ExpAdsr::Stage::Release;
                    if (v.env2Stage != ExpAdsr::Stage::Idle) v.env2Stage = ExpAdsr::Stage::Release;
                    if (v.env3Stage != ExpAdsr::Stage::Idle) v.env3Stage = ExpAdsr::Stage::Release;
                }
            }
            triggerStackCards(cards, n, currentNote_, currentVelocity_, glidePitch_, true, ++polyGroupCounter_);
            if (params_[static_cast<size_t>(ParamId::Lfo1KeySync)] != 0) lfo1_.keyReset();
            if (params_[static_cast<size_t>(ParamId::Lfo2KeySync)] != 0) lfo2_.keyReset();
        } else {
            for (int i = 0; i < kMaxVoices; ++i) {
                auto& v = polyVoices_[static_cast<size_t>(i)];
                if (v.gateOpen) {
                    v.note = currentNote_;
                    v.velocity = currentVelocity_;
                    v.targetPitch = targetPitch_;
                }
            }
        }
        return;
    }

    if (shouldRetrigger) {
        env1_.trigger(true);
        env2_.trigger(true);
        env3_.trigger(true);
        if (params_[static_cast<size_t>(ParamId::Lfo1KeySync)] != 0) lfo1_.keyReset();
        if (params_[static_cast<size_t>(ParamId::Lfo2KeySync)] != 0) lfo2_.keyReset();
    }
}

void Atc1Engine::updateHeldMasks() {
    if (isPolyMode()) {
        heldMaskLo_ = polyPhysLo_;
        heldMaskHi_ = polyPhysHi_;
        return;
    }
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

void Atc1Engine::processMultiVoiceSample(double extSample, double masterGain, float& outSampleL, float& outSampleR) {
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

    const bool glideOn = params_[static_cast<size_t>(ParamId::GlideOn)] != 0;
    const int glideTime = params_[static_cast<size_t>(ParamId::GlideTime)];
    const double glideStep = (glideOn && glideTime > 0) ? (glideRateStPerSec(glideTime) / sampleRate_) : 0.0;
    if (!isPolyMode()) {
        if (glideOn) {
            if (glideTime > 0) {
                const double diff = targetPitch_ - glideRampPitch_;
                glideRampPitch_ += std::clamp(diff, -glideStep, glideStep);
            } else {
                glideRampPitch_ = targetPitch_;
            }
            glidePitch_ += (glideRampPitch_ - glidePitch_) * glideLagAlpha_;
        } else {
            glideRampPitch_ = targetPitch_;
            glidePitch_ = targetPitch_;
        }
    }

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

    // Advance shared LFO 1 & LFO 2 once per sample (including ENV 3 -> LFO 1/2 Rate when routed).
    const int env3Dest = params_[static_cast<size_t>(ParamId::Env3Dest)];
    const double e3SharedL1R = (env3Dest == 10) ? (lastMultiEnv3Mod_ * 64.0) : 0.0;
    const double e3SharedL2R = (env3Dest == 12) ? (lastMultiEnv3Mod_ * 64.0) : 0.0;
    const double lfo1RateEff = std::clamp(double(params_[static_cast<size_t>(ParamId::Lfo1Rate)]) + mwL1R + e3SharedL1R, 0.0, 127.0);
    const double lfo1Val = lfo1_.process(Atc1Lfo::rateParamToHz(lfo1RateEff),
                                         params_[static_cast<size_t>(ParamId::Lfo1Wave)], lfo1Invert_);
    const int clkDiv = params_[static_cast<size_t>(ParamId::Lfo2ClockSync)];
    const double lfo2RateEff = std::clamp(double(params_[static_cast<size_t>(ParamId::Lfo2Rate)]) + mwL2R + e3SharedL2R, 0.0, 127.0);
    const double lfo2Hz = clkDiv > 0
        ? Atc1Lfo::clockDivisionToHz(clkDiv, hostBpm_)
        : Atc1Lfo::rateParamToHz(lfo2RateEff);
    const double lfo2Val = lfo2_.process(lfo2Hz, params_[static_cast<size_t>(ParamId::Lfo2Wave)], lfo2Invert_);

    const int activeCart = params_[static_cast<size_t>(ParamId::CartridgeType)];
    const double accent01 = (activeCart == 2)
        ? (double(params_[static_cast<size_t>(ParamId::Accent303)]) / 127.0)
        : 0.0;
    const int rawE1Dec = params_[static_cast<size_t>(ParamId::Env1Decay)];
    const int targetCap = std::min(rawE1Dec, 36);
    const int e1Dec = (accent01 > 0.0)
        ? (rawE1Dec - static_cast<int>(std::lround(double(rawE1Dec - targetCap) * accent01)))
        : rawE1Dec;
    const bool env1Inv = params_[static_cast<size_t>(ParamId::Env1Invert)] != 0;
    const bool env3Inv = params_[static_cast<size_t>(ParamId::Env3Invert)] != 0;
    const double e1Depth = std::clamp((double(params_[static_cast<size_t>(ParamId::Env1Amount)]) + mwE1A) / 127.0, 0.0, 1.5);
    const double e3Depth = std::clamp((double(params_[static_cast<size_t>(ParamId::Env3Amount)]) + mwE3A) / 127.0, 0.0, 1.5);

    const double masterCents = double(params_[static_cast<size_t>(ParamId::MasterTune)]) * 0.01;
    const double octSemi = double(params_[static_cast<size_t>(ParamId::OctaveTranspose)]) * 12.0;
    const double bendSemi = pitchBendSmooth_ * double(params_[static_cast<size_t>(ParamId::BendOscRange)]);
    const int osc2Mode = params_[static_cast<size_t>(ParamId::Osc2Mode)];
    const bool osc2Sync = (osc2Mode & 1) != 0;
    const bool osc2Free = (osc2Mode & 2) != 0;
    const double osc2FineSemi = (double(params_[static_cast<size_t>(ParamId::Osc2Fine)]) - 64.0) * (1.5 / 64.0);
    const bool o2Tri = params_[static_cast<size_t>(ParamId::Osc2Tri)] != 0;
    const bool o2Saw = params_[static_cast<size_t>(ParamId::Osc2Saw)] != 0;
    const bool o2Pul = params_[static_cast<size_t>(ParamId::Osc2Pul)] != 0;
    const bool o1Tri = params_[static_cast<size_t>(ParamId::Osc1Tri)] != 0;
    const bool o1Saw = params_[static_cast<size_t>(ParamId::Osc1Saw)] != 0;
    const bool o1Pul = params_[static_cast<size_t>(ParamId::Osc1Pul)] != 0;
    const int xmodDest = params_[static_cast<size_t>(ParamId::XModDest)];
    const bool xmodToOsc = (xmodDest == 1 || xmodDest == 3);
    const bool xmodToVcf = (xmodDest == 2 || xmodDest == 3);
    const double keyTrackNorm = double(params_[static_cast<size_t>(ParamId::VcfKeytrack)]) / 127.0;
    const double bendVcfUnits = pitchBendSmooth_ * double(params_[static_cast<size_t>(ParamId::BendVcfAmount)]) * 0.60;
    const double patchVol = volSmooth_ / 127.0;
    const int semMode = params_[static_cast<size_t>(ParamId::SemFilterMode)];
    const double gExt = extInSmooth_ / 127.0;

    openam_unison::Settings uni;
    uni.model = params_[static_cast<size_t>(ParamId::UnisonAnalog)];
    uni.body = unisonBody_;
    uni.vintage = unisonVintage_;
    const bool analogActive = (uni.model != 0);
    const float detuneCents = (params_[static_cast<size_t>(ParamId::UnisonOn)] != 0)
        ? static_cast<float>(params_[static_cast<size_t>(ParamId::UnisonDetune)])
        : 0.0f;
    const float spread01 = static_cast<float>(params_[static_cast<size_t>(ParamId::UnisonSpread)]) * 0.01f;
    const float dt = static_cast<float>(1.0 / sampleRate_);
    const double elapsedSec = double(sampleCounter_) / sampleRate_;

    const auto preFn = [](double xs) noexcept {
        constexpr double kMixHr = 2.8;
        constexpr double kMixBias = 0.015;
        constexpr double kMixBiasTanh = 0.0149988751;
        return kMixHr * (fastTanh(xs * (1.05 / kMixHr) + kMixBias) - kMixBiasTanh);
    };

    float sumL = 0.0f;
    float sumR = 0.0f;
    int liveVoices = 0;
    uint32_t newestEnv3Order = 0;
    double newestEnv3Mod = 0.0;
    const bool thruActive = extThruSmooth_ > 1e-4;
    const int extGroups = std::max(1, static_cast<int>(std::count_if(polyVoices_.begin(), polyVoices_.end(),
        [](const PolyVoice& v) { return v.isActive() && v.slot == 0; }))
        + ((thruActive && !polyVoices_[0].isActive()) ? 1 : 0));

    for (int ci = 0; ci < kMaxVoices; ++ci) {
        auto& v = polyVoices_[static_cast<size_t>(ci)];
        const bool thruCard = (ci == 0 && thruActive && !v.isActive());
        // EXT IN GATE holds the VCA open. An idle card fades out in 5 ms.
        const bool leaving = !v.isActive() && !thruCard && thruActive
            && v.lastActiveSample == sampleCounter_ && v.centerGain > 0.0f;
        if (!v.isActive() && !thruCard && !leaving) {
            v.extSend = 0.0;
            continue;
        }
        if (thruCard) {
            v.stackCount = 1;
            v.slot = 0;
        }

        // With Unison and Poly off, each card keeps its own pitch.
        if (isPolyMode() || !isMultiMode()) {
            if (glideOn) {
                if (glideTime > 0) {
                    const double diff = v.targetPitch - v.glideRampPitch;
                    v.glideRampPitch += std::clamp(diff, -glideStep, glideStep);
                } else {
                    v.glideRampPitch = v.targetPitch;
                }
                v.glidePitch += (v.glideRampPitch - v.glidePitch) * glideLagAlpha_;
            } else {
                v.glideRampPitch = v.targetPitch;
                v.glidePitch = v.targetPitch;
            }
        } else {
            v.targetPitch = targetPitch_;
            v.glideRampPitch = glideRampPitch_;
            v.glidePitch = glidePitch_;
        }

        const double vel01 = std::clamp(double(v.velocity) / 127.0, 0.0, 1.0);
        auto velGain = [&](ParamId pVel) {
            const double sens = double(params_[static_cast<size_t>(pVel)]) / 127.0;
            return (1.0 - sens) + sens * vel01;
        };

        const double e1Raw = env1_.stepState(
            v.env1Stage, v.env1Val,
            params_[static_cast<size_t>(ParamId::Env1Attack)],
            e1Dec,
            params_[static_cast<size_t>(ParamId::Env1Sustain)],
            params_[static_cast<size_t>(ParamId::Env1Release)]);
        if (accent01 > 0.0) {
            const double res01 = std::clamp(resSmooth_, 0.0, 127.0) * (1.0 / 127.0);
            const double wowDrive = e1Raw * accent01 * (0.35 + 0.65 * res01);
            const double wowAlpha = (wowDrive > v.accentWow) ? (accentWowAlpha_ * 6.0) : accentWowAlpha_;
            v.accentWow = flushDenorm(v.accentWow + std::min(1.0, wowAlpha) * (wowDrive - v.accentWow));
        } else {
            v.accentWow = 0.0;
        }
        const double e2Raw = env2_.stepState(
            v.env2Stage, v.env2Val,
            params_[static_cast<size_t>(ParamId::Env2Attack)],
            params_[static_cast<size_t>(ParamId::Env2Decay)],
            params_[static_cast<size_t>(ParamId::Env2Sustain)],
            params_[static_cast<size_t>(ParamId::Env2Release)]);
        const double e3Raw = env3_.stepState(
            v.env3Stage, v.env3Val,
            params_[static_cast<size_t>(ParamId::Env3Attack)],
            params_[static_cast<size_t>(ParamId::Env3Decay)],
            params_[static_cast<size_t>(ParamId::Env3Sustain)],
            params_[static_cast<size_t>(ParamId::Env3Release)]);

        // Card 0 counts while EXT IN GATE is on. The mono path cannot continue its sound.
        if (v.isActive() || (ci == 0 && thruActive)) ++liveVoices;

        const double e1Vel = velGain(ParamId::Env1VelSens);
        const double e3Vel = velGain(ParamId::Env3VelSens);
        const double env1Mod = env1Inv ? (e1Depth * (1.0 - e1Raw * e1Vel)) : (e1Raw * e1Depth * e1Vel);
        const double env2Amp = e2Raw * velGain(ParamId::Env2VelSens);
        const double env3Mod = env3Inv ? (e3Depth * (1.0 - e3Raw * e3Vel)) : (e3Raw * e3Depth * e3Vel);
        if (v.groupOrder >= newestEnv3Order) {
            newestEnv3Order = v.groupOrder;
            newestEnv3Mod = env3Mod;
        }

        double e3Pitch = 0.0, e3O1F = 0.0, e3O2F = 0.0, e3O1Pw = 0.0, e3O2Pw = 0.0;
        double e3O1Lvl = 0.0, e3O2Lvl = 0.0, e3Noise = 0.0, e3XMod = 0.0, e3Res = 0.0;
        double e3L1D = 0.0, e3L2D = 0.0;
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
            case 11: e3L1D   = env3Mod * 127.0; break;
            case 13: e3L2D   = env3Mod * 127.0; break;
            default: break;
        }

        const double lfo1Amt = std::clamp((double(params_[static_cast<size_t>(ParamId::Lfo1Depth)]) + mwL1D + e3L1D) / 127.0, 0.0, 1.5);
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

        const auto card = static_cast<uint32_t>(ci);
        double cardPitch1 = 0.0;
        double cardPitch2 = 0.0;
        double cardCutTrim = 0.0;
        double cardResTrim = 0.0;
        float cardGainTrim = 1.0f;

        // The idle EXT IN GATE card has no component trims, so its level matches the mono path.
        if (analogActive && uni.vintage > 0.0f && !thruCard) {
            if ((v.tuneCountdown & 31u) == 0u) {
                v.wander1 = openam_unison::wander(card * 2u, elapsedSec);
                v.wander2 = openam_unison::wander(card * 2u + 1u, elapsedSec);
            }
            const double vint = double(uni.vintage);
            cardPitch1 = vint * (0.015 * double(openam_unison::trim(card, 0)) + 0.018 * double(v.wander1));
            cardPitch2 = vint * (0.015 * double(openam_unison::trim(card, 1)) + 0.018 * double(v.wander2));
            cardCutTrim = vint * 0.85 * double(openam_unison::trim(card, 2));
            cardResTrim = vint * 1.40 * double(openam_unison::trim(card, 3));
            cardGainTrim = 1.0f + uni.vintage * 0.035f * openam_unison::trim(card, 4);
        }

        const double slotDetuneSemi = (v.stackCount >= 2)
            ? (double(uni.detune(v.slot, v.stackCount) * detuneCents) * 0.01)
            : 0.0;
        const double commonMod = octSemi + masterCents + bendSemi + lfoPitch + e3Pitch + slotDetuneSemi;
        const double pitchO1 = (glideDefeatMask_ & 0x01u) != 0u ? v.targetPitch : v.glidePitch;
        const double pitchO2 = (glideDefeatMask_ & 0x02u) != 0u ? v.targetPitch : v.glidePitch;
        const double pitchVcf = (glideDefeatMask_ & 0x04u) != 0u ? v.targetPitch : v.glidePitch;

        const double osc2BaseNote = osc2Free ? (14.1 + masterCents) : (pitchO2 + commonMod);
        const double osc2Note = osc2BaseNote + double(params_[static_cast<size_t>(ParamId::Osc2Freq)])
                              + osc2FineSemi + mwO2F + e3O2F + lfoO2F + cardPitch2;
        const double osc2HzBase = std::clamp(440.0 * std::exp2((osc2Note - 69.0) / 12.0), 8.0, sampleRate_ * 0.45);
        const double osc2Pw = pwParamToDuty(double(params_[static_cast<size_t>(ParamId::Osc2Pw)]) + mwO2Pw + e3O2Pw + lfoO2Pw);

        const double xmodAmt = std::clamp((double(params_[static_cast<size_t>(ParamId::XModAmount)]) + mwXMod + e3XMod + lfoXMod) / 127.0, 0.0, 1.5);
        const double osc1NoteBase = pitchO1 + commonMod + double(params_[static_cast<size_t>(ParamId::Osc1Freq)])
                                  + mwO1F + e3O1F + lfoO1F + cardPitch1;
        const double osc1HzBase = std::clamp(440.0 * std::exp2((osc1NoteBase - 69.0) / 12.0), 8.0, sampleRate_ * 0.45);
        const double osc1Pw = pwParamToDuty(double(params_[static_cast<size_t>(ParamId::Osc1Pw)]) + mwO1Pw + e3O1Pw + lfoO1Pw);
        v.lastOsc1Hz = osc1HzBase;
        v.lastOsc2Hz = osc2HzBase;
        v.lastActiveSample = sampleCounter_ + 1;

        const int vcoSub = (xmodToOsc && xmodAmt > 1e-6 && sampleRate_ <= 80000.0) ? 2 : 1;
        const double vcoSr = sampleRate_ * double(vcoSub);
        const double osc2Inc = osc2HzBase / vcoSr;
        double osc1Out = 0.0;
        double osc2Out = 0.0;
        for (int sub = 0; sub < vcoSub; ++sub) {
            const double osc2Pre = (xmodToOsc && xmodAmt > 1e-6)
                ? (generateVcoWave(v.osc2Phase, osc2Inc, osc2Pw, o2Tri, o2Saw, o2Pul, v.osc2SyncSkip) + v.osc2SyncBlep)
                : 0.0;
            const double xmodOscSemi = xmodToOsc ? (osc2Pre * xmodAmt * 12.8) : 0.0;
            const double osc1Hz = std::clamp(440.0 * std::exp2((osc1NoteBase + xmodOscSemi - 69.0) / 12.0), 8.0, vcoSr * 0.45);
            const double osc1Inc = osc1Hz / vcoSr;

            const double o1s = generateVcoWave(v.osc1Phase, osc1Inc, osc1Pw, o1Tri, o1Saw, o1Pul);
            const double nextOsc1 = v.osc1Phase + osc1Inc;
            const bool osc1Wrapped = (nextOsc1 >= 1.0);
            const double wrapFrac1 = osc1Wrapped ? (nextOsc1 - double(int(nextOsc1))) : nextOsc1;
            const bool willSync = osc2Sync && osc1Wrapped;
            const double dSync = (willSync && osc1Inc > 1e-9) ? std::clamp(wrapFrac1 / osc1Inc, 0.0, 1.0) : 0.0;
            const double alphaSync = 1.0 - dSync;
            double o2s = generateVcoWave(v.osc2Phase, osc2Inc, osc2Pw, o2Tri, o2Saw, o2Pul,
                                         v.osc2SyncSkip, willSync ? alphaSync : 1.0) + v.osc2SyncBlep;
            v.osc2SyncBlep = 0.0;
            v.osc2SyncSkip = false;
            const double old2 = v.osc2Phase;
            v.osc1Phase = wrapFrac1;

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
                v.osc2SyncBlep = postCorr;
                v.osc2SyncSkip = true;
                const double next2 = dSync * osc2Inc;
                v.osc2Phase = (next2 >= 1.0) ? (next2 - double(int(next2))) : next2;
            } else {
                v.osc2Phase += osc2Inc;
                if (v.osc2Phase >= 1.0) v.osc2Phase -= double(int(v.osc2Phase));
            }
            osc1Out += o1s;
            osc2Out += o2s;
        }
        const double invSub = 1.0 / double(vcoSub);
        osc1Out *= invSub;
        osc2Out *= invSub;

        v.noiseRng ^= v.noiseRng << 13;
        v.noiseRng ^= v.noiseRng >> 17;
        v.noiseRng ^= v.noiseRng << 5;
        const double rawNoise = double(int32_t(v.noiseRng)) * (1.0 / 2147483648.0) * noiseSrScale_;
        v.noiseLp1 = flushDenorm(v.noiseLp1 + (rawNoise - v.noiseLp1) * noiseLpAlpha_);
        v.noiseLp2 = flushDenorm(v.noiseLp2 + (v.noiseLp1 - v.noiseLp2) * noiseLpAlpha_);

        const double g1 = mixerChannelGain(mix1Smooth_ + mwO1Lvl + e3O1Lvl + lfoO1Lvl);
        const double g2 = mixerChannelGain(mix2Smooth_ + mwO2Lvl + e3O2Lvl + lfoO2Lvl);
        const double gN = mixerChannelGain(noiseSmooth_ + mwNoise + e3Noise + lfoNoise);
        const double mixRaw = (osc1Out * g1 + osc2Out * g2 + v.noiseLp2 * gN * 0.72) * 0.34 + extSample * gExt * 1.35 * v.extSend;

        const double keyTrackUnits = (pitchVcf + octSemi - 48.0) * ((127.0 / 10.66) / 12.0) * keyTrackNorm;
        const double env1Units = env1Mod * (92.0 + accent01 * 38.0);
        const double accentCutBoost = accent01 * 18.0 + v.accentWow * 14.0;
        const double baseCutoffParam = cutSmooth_ + cardCutTrim + keyTrackUnits + env1Units + bendVcfUnits
                                     + mwVcf + lfoVcf + accentCutBoost;
        const bool hasXmodVcf = xmodToVcf && xmodAmt > 1e-6;
        const double xmodVcfScale = hasXmodVcf ? (xmodAmt * 64.0) : 0.0;
        const double baseCutoffHz = hasXmodVcf ? 0.0 : cutoffParamToHz(baseCutoffParam);
        lastCutoffHz_ = hasXmodVcf
            ? cutoffParamToHz(baseCutoffParam + osc2Out * xmodVcfScale)
            : baseCutoffHz;
        const double resEff = std::clamp(resSmooth_ + cardResTrim + mwRes + e3Res + lfoRes, 0.0, 127.0);

        const double vcaGate = std::max(env2Amp, extThruSmooth_);
        const double vcaLfo = std::clamp(1.0 + lfoVol, 0.0, 1.5);
        const double accentVcaBoost = 1.0 + accent01 * 0.45 * e2Raw;
        const double vcaGain = vcaGate * patchVol * vcaLfo * accentVcaBoost * 0.78;

        const auto cutoffFn = [hasXmodVcf, baseCutoffHz, baseCutoffParam, xmodVcfScale](double xmodS) noexcept {
            return hasXmodVcf ? cutoffParamToHz(baseCutoffParam + xmodS * xmodVcfScale) : baseCutoffHz;
        };
        const auto postFn = [vcaGain](double yf) noexcept {
            const double vcaIn = 1.35 * fastTanh(yf * (1.0 / 1.35));
            const double vcaOut = vcaIn * vcaGain;
            return (vcaOut == 0.0) ? 0.0 : (0.94 * fastTanh(vcaOut * (1.0 / 0.94)));
        };

        const float cardOut = static_cast<float>(v.filters.processOversampled(
            mixRaw, osc2Out, hasXmodVcf, resEff, semMode, accent01,
            preFn, cutoffFn, postFn));

        float hp = cardOut;
        float lowWeighted = 0.0f;
        // A card that leaves a stack fades its Body gain to 0 without a step.
        if (analogActive && (v.stackCount >= 2 || std::abs(v.body.gain) > 1e-4f)) {
            if (v.freshTrigger || (v.tuneCountdown & 15u) == 0u) {
                const float a1 = (o1Tri || o1Saw || o1Pul) ? static_cast<float>(g1) : 0.0f;
                const float a2 = (!osc2Sync && !osc2Free && (o2Tri || o2Saw || o2Pul)) ? static_cast<float>(g2) : 0.0f;
                const auto focus = openam_unison::Focus::forPair(
                    static_cast<float>(osc1NoteBase), static_cast<float>(osc2Note), a1, a2, uni.body);
                const float mainCps = static_cast<float>((focus.useSecond ? osc2HzBase : osc1HzBase) / sampleRate_);
                const float secCps = focus.useDual ? static_cast<float>(osc2HzBase / sampleRate_) : 0.0f;
                v.body.tune(mainCps, secCps, v.slot, v.stackCount, focus.amount, v.freshTrigger ? 1.0f : 0.025f);
            }
            hp = v.body.processSplit(cardOut, lowWeighted);
        }
        ++v.tuneCountdown;

        const float stackNorm = 1.0f / std::sqrt(static_cast<float>(std::max(1, v.stackCount)));
        const float targetGain = stackNorm * cardGainTrim;
        const float panPos = (v.stackCount >= 2) ? (openam_unison::pan(v.slot, v.stackCount) * spread01) : 0.0f;
        const float panAngle = (panPos + 1.0f) * 0.78539816f;
        const float targetPanL = targetGain * 1.41421356f * std::cos(panAngle);
        const float targetPanR = targetGain * 1.41421356f * std::sin(panAngle);
        // Every card gets the same EXT IN signal, so the cards add in amplitude.
        // The send divides by the group count, the stack size and the card's mid gain.
        const double extTarget = 2.0 / (double(extGroups) * double(v.stackCount) * double(targetPanL + targetPanR));
        v.extSend += (extTarget - v.extSend) * paramSmoothCoeff_;
        const float keep = leaving ? 0.0f : 1.0f;
        const float frac = v.transition.advance(leaving ? 0 : v.stackCount, dt, v.freshTrigger);
        v.panL += frac * (keep * targetPanL - v.panL);
        v.panR += frac * (keep * targetPanR - v.panR);
        v.centerGain += frac * (keep * targetGain - v.centerGain);
        v.freshTrigger = false;

        sumL += hp * v.panL + lowWeighted * v.centerGain;
        sumR += hp * v.panR + lowWeighted * v.centerGain;
    }

    activeMultiVoices_ = liveVoices;
    lastMultiEnv3Mod_ = liveVoices > 0 ? newestEnv3Mod : 0.0;

    const double rawL = double(sumL) * masterGain;
    const double rawR = double(sumR) * masterGain;
    outHpLY1_ = flushDenorm(rawL - outHpLX1_ + outHpCoeff_ * outHpLY1_);
    outHpLX1_ = rawL;
    outHpLY2_ = flushDenorm(outHpLY1_ - outHpLX2_ + outHpCoeff_ * outHpLY2_);
    outHpLX2_ = outHpLY1_;

    outHpRY1_ = flushDenorm(rawR - outHpRX1_ + outHpCoeff_ * outHpRY1_);
    outHpRX1_ = rawR;
    outHpRY2_ = flushDenorm(outHpRY1_ - outHpRX2_ + outHpCoeff_ * outHpRY2_);
    outHpRX2_ = outHpRY1_;

    float postL = static_cast<float>(outHpLY2_);
    float postR = static_cast<float>(outHpRY2_);
    sumStage_.process(postL, postR, analogActive && liveVoices > 1, static_cast<float>(sampleRate_));
    outSampleL = postL;
    outSampleR = postR;
    ++sampleCounter_;
}

void Atc1Engine::processBlock(float* outL, float* outR, const float* extIn, int numSamples, float masterGain) {
    const double targetGain = std::clamp(std::isfinite(masterGain) ? double(masterGain) : 0.0, 0.0, 2.0);
    auto softClamp = [](double v) noexcept -> float {
        const double safe = std::isfinite(v) ? v : 0.0;
        const double absS = std::abs(safe);
        return static_cast<float>(
            absS <= 0.96 ? safe : std::copysign(0.96 + 0.035 * fastTanh((absS - 0.96) * (1.0 / 0.035)), safe));
    };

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
        if (isMultiMode() || activeMultiVoices_ > 0) {
            float sL = 0.0f;
            float sR = 0.0f;
            processMultiVoiceSample(ext, masterGainCur_, sL, sR);
            const float cL = softClamp(double(sL));
            const float cR = softClamp(double(sR));
            if (outL != nullptr) outL[i] = cL;
            if (outR != nullptr) outR[i] = cR;
            scope_[scopeWriteIdx_] = 0.5f * (cL + cR);
            scopeWriteIdx_ = (scopeWriteIdx_ + 1) % kScopeSize;
            continue;
        }
        const float clamped = softClamp(processOneSample(ext, masterGainCur_));
        if (outL != nullptr) outL[i] = clamped;
        if (outR != nullptr) outR[i] = clamped;
        scope_[scopeWriteIdx_] = clamped;
        scopeWriteIdx_ = (scopeWriteIdx_ + 1) % kScopeSize;
    }
}

} // namespace atc1
