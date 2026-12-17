/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "../dsp/Atc1Engine.h"
#include "../sysex/Atc1Sysex.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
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

// Single-frequency DFT magnitude for quantitative spectral tests.
double dftMag(const std::vector<float>& buf, double sr, double targetHz, size_t startSample) {
    const size_t n = buf.size() - startSample;
    if (n == 0) return 0.0;
    double re = 0.0;
    double im = 0.0;
    const double w = 2.0 * atc1::kPi * targetHz / sr;
    for (size_t i = 0; i < n; ++i) {
        const double x = double(buf[startSample + i]);
        const double a = w * double(i);
        re += x * std::cos(a);
        im -= x * std::sin(a);
    }
    return 2.0 * std::hypot(re, im) / double(n);
}

double estimateZeroCrossHz(const std::vector<float>& buf, double sr, size_t start, size_t end) {
    int crossings = 0;
    for (size_t i = start + 1; i < end && i < buf.size(); ++i) {
        if (buf[i - 1] <= 0.0f && buf[i] > 0.0f) ++crossings;
    }
    const double sec = double(end - start) / sr;
    return sec > 0.0 ? double(crossings) / sec : 0.0;
}

double rmsOf(const std::vector<float>& buf, size_t start, size_t end) {
    double acc = 0.0;
    const size_t n = std::min(end, buf.size()) - start;
    if (n == 0) return 0.0;
    for (size_t i = start; i < start + n; ++i) acc += double(buf[i]) * double(buf[i]);
    return std::sqrt(acc / double(n));
}

} // namespace

int main(int argc, char** argv) {
    using namespace atc1;
    const std::string presetDir = argc > 1 ? std::string(argv[1]) : "presets";

    // 1. Load all 512 official 1998 factory patches and sweep across all 4 cartridges at 44.1 / 48 / 96 kHz.
    std::vector<Patch> allFactory;
    for (int b = 1; b <= 4; ++b) {
        const auto bytes = readBinary(presetDir + "/atc1_factory_1998_bank" + std::to_string(b) + ".syx");
        check(bytes.size() == kBankDumpBytes, "Loaded factory bank for DSP sweep");
        parseSysexStream(bytes.data(), bytes.size(), allFactory);
    }
    check(allFactory.size() == 512, "512 factory patches ready for DSP sweep");

    double worstPeak = 0.0;
    int nonFinite = 0;
    int audibleCount = 0;
    constexpr double kRates[3] = { 44100.0, 48000.0, 96000.0 };

    {
        Atc1Engine eng;
        std::vector<float> bufL(1024), bufR(1024);
        // Full 512 patches x all 4 cartridges across all 3 sample rates (44.1 / 48 / 96 kHz = 6,144 runs).
        for (int srIdx = 0; srIdx < 3; ++srIdx) {
            eng.prepare(kRates[srIdx]);
            for (size_t pi = 0; pi < allFactory.size(); ++pi) {
                for (int cart = 0; cart < 4; ++cart) {
                    eng.reset();
                    eng.loadPatch(allFactory[pi], true);
                    eng.setParam(ParamId::CartridgeType, cart);
                    eng.noteOn(48, 110);
                    double localPeak = 0.0;
                    for (int blk = 0; blk < 4; ++blk) {
                        eng.processBlock(bufL.data(), bufR.data(), nullptr, 256, 1.0f);
                        for (int i = 0; i < 256; ++i) {
                            if (!std::isfinite(bufL[size_t(i)]) || !std::isfinite(bufR[size_t(i)])) {
                                ++nonFinite;
                                continue;
                            }
                            localPeak = std::max(localPeak, double(std::abs(bufL[size_t(i)])));
                        }
                    }
                    eng.noteOff(48);
                    eng.processBlock(bufL.data(), bufR.data(), nullptr, 256, 1.0f);
                    worstPeak = std::max(worstPeak, localPeak);
                    if (srIdx == 1 && cart == 0 && localPeak > 0.002) ++audibleCount;
                }
            }
        }
    }
    check(nonFinite == 0, "Zero NaNs/Infs across 512-patch x 4-cartridge x 3-sample-rate sweep");
    check(worstPeak <= 1.0, "Worst-case peak across all 512 factory presets <= 0.0 dBFS");
    check(audibleCount >= 450, "At least 450/512 factory patches produce audible output");
    std::printf("  512-patch sweep: worstPeak=%.4f (%.2f dBFS), audible=%d/512, nonFinite=%d\n",
                worstPeak, 20.0 * std::log10(std::max(1e-6, worstPeak)), audibleCount, nonFinite);

    // 2. Quantitative 4-Cartridge Filter Slope, 2600 > 12 kHz Ceiling, Resonance Self-Oscillation & SEM Modes.
    {
        constexpr double sr = 48000.0;
        constexpr size_t N = 8192;
        std::vector<float> out(N);

        // 2a. Slope & high-frequency rolloff at fc = 600 Hz, test tone = 2400 Hz (2 octaves above fc), res = 0.
        auto measureToneGain = [&](int cart, int semMode, double fcHz, double testHz, double res) {
            FilterCartridgeBank bank;
            bank.setSampleRate(sr);
            bank.setCartridge(cart);
            for (size_t i = 0; i < N; ++i) {
                const double x = 0.22 * std::sin(2.0 * kPi * testHz * double(i) / sr);
                out[i] = float(bank.process(x, fcHz, res, semMode, 0.0));
            }
            return dftMag(out, sr, testHz, N / 2) / 0.22;
        };

        const double gMini = measureToneGain(0, 0, 600.0, 2400.0, 0.0);
        const double gSem  = measureToneGain(1, 0, 600.0, 2400.0, 0.0);
        const double g303  = measureToneGain(2, 0, 600.0, 2400.0, 0.0);
        const double g2600 = measureToneGain(3, 0, 600.0, 2400.0, 0.0);
        std::printf("  2-oct rolloff gains (600->2400Hz): SEM=%.4f > 303=%.4f > MINI=%.4f / 2600=%.4f\n",
                    gSem, g303, gMini, g2600);
        check(gSem > g303 * 1.5, "SEM 12 dB/oct passes distinctly more 2-oct energy than 303 18 dB/oct");
        check(g303 > gMini * 1.5, "303 ~18 dB/oct passes distinctly more 2-oct energy than MINI 24 dB/oct");
        check(g2600 > gMini * 1.15, "2600 presence/voicing is distinctly brighter than MINI");

        // 2b. ARP 2600 opens cleanly past 12 kHz (fixing vintage 4072 12 kHz ceiling bug).
        const double g2600Hi = measureToneGain(3, 0, cutoffParamToHz(127.0), 15000.0, 0.0);
        check(g2600Hi > 0.55, "ARP 2600 cartridge opens cleanly past 12 kHz (15 kHz gain > 0.55)");

        // 2c. Distinct resonance bass retention: 2600 retains more low-end passband than MINI at Res=75.
        const double bassMini = measureToneGain(0, 0, 1200.0, 150.0, 75.0);
        const double bass2600 = measureToneGain(3, 0, 1200.0, 150.0, 75.0);
        check(bass2600 > bassMini * 1.25, "2600 retains measurably more low-end punch under resonance than MINI");

        // 2d. Pitch-tracking self-oscillation above Res ~100 on MINI, 303, 2600 vs threshold on SEM.
        auto measureSelfOsc = [&](int cart, double fcHz, double res, double& outHz) {
            FilterCartridgeBank bank;
            bank.setSampleRate(sr);
            bank.setCartridge(cart);
            constexpr size_t M = 24000;
            std::vector<float> buf(M);
            for (size_t i = 0; i < M; ++i) {
                // Single tiny impulse at sample 0, then pure zero input!
                const double x = (i == 0) ? 0.02 : 0.0;
                buf[i] = float(bank.process(x, fcHz, res, 0, 0.0));
            }
            outHz = estimateZeroCrossHz(buf, sr, M / 2, M);
            return rmsOf(buf, M / 2, M);
        };

        for (int cart : { 0, 2, 3 }) {
            double f1 = 0.0, f2 = 0.0;
            const double rms1 = measureSelfOsc(cart, 440.0, 118.0, f1);
            const double rms2 = measureSelfOsc(cart, 880.0, 118.0, f2);
            const double ratio = f1 > 10.0 ? (f2 / f1) : 0.0;
            std::printf("  Cart %s self-osc @ Res=118: rms=%.3f, f(440)=%.1f Hz, f(880)=%.1f Hz, ratio=%.3f\n",
                        kCartridgeShort[size_t(cart)], rms1, f1, f2, ratio);
            check(rms1 > 0.08 && rms2 > 0.08, "MINI/303/2600 self-oscillate strongly above Res 100");
            check(ratio > 1.85 && ratio < 2.15, "Self-oscillation tracks 1-octave pitch change");
            if (cart == 3) {
                check(f1 > 420.0 && f1 < 460.0 && rms1 < 0.30,
                      "2600 self-oscillation tunes near fc with balanced amplitude");
            }
        }
        double fSem = 0.0;
        const double rmsSem = measureSelfOsc(1, 600.0, 127.0, fSem);
        std::printf("  Cart SEM @ Res=127 (zero input): rms=%.6f\n", rmsSem);
        check(rmsSem < 0.005, "SEM stays cleanly at threshold without sustained self-oscillation at Res=127");

        // SEM Res=127 stability across 44.1/48/96 kHz and 80/600/10k/20k Hz, plus LF boost & deep notch.
        double worstSemOsc = 0.0;
        for (double sRate : { 44100.0, 48000.0, 96000.0 }) {
            for (double fc : { 80.0, 600.0, 10000.0, 20000.0 }) {
                SemSvfCartridge sem;
                sem.setSampleRate(sRate);
                double acc = 0.0;
                constexpr int kM = 16384;
                for (int i = 0; i < kM; ++i) {
                    const double y = sem.process(i == 0 ? 0.02 : 0.0, fc, 127.0, SemSvfCartridge::LP);
                    if (i >= kM / 2) acc += y * y;
                }
                worstSemOsc = std::max(worstSemOsc, std::sqrt(acc / (kM / 2)));
            }
        }
        check(worstSemOsc < 0.005, "SEM never self-oscillates at Res=127 across 44.1/48/96 kHz and 80..20k Hz");
        const double semLfBoostDb = 20.0 * std::log10(std::max(1e-6, measureToneGain(1, SemSvfCartridge::LP, 80.0, 80.0, 118.0)));
        const double semNotchDeepDb = 20.0 * std::log10(
            std::max(1e-6, measureToneGain(1, SemSvfCartridge::NOTCH, 1000.0, 1000.0, 100.0))
            / std::max(1e-6, measureToneGain(1, SemSvfCartridge::NOTCH, 1000.0, 150.0, 100.0)));
        std::printf("  SEM LF boost @80Hz=%.2f dB, notch depth @1kHz=%.2f dB\n", semLfBoostDb, semNotchDeepDb);
        check(semLfBoostDb > 1.5, "SEM exhibits real LF resonant boost at 80 Hz");
        check(semNotchDeepDb < -18.0, "SEM NOTCH stays deep at 1 kHz under high resonance");

        // Rapid A -> B -> C cartridge switch mid-fade (48 samples, exact audit case cut=90, res=127) has no snap at i=0/48.
        {
            FilterCartridgeBank bank;
            bank.setSampleRate(sr);
            bank.setCartridge(0);
            const double fc = cutoffParamToHz(90.0);
            double prev = 0.0;
            for (int i = 0; i < 512; ++i) {
                prev = bank.process(0.35 * std::sin(2.0 * kPi * 110.0 * i / sr), fc, 127.0, 0, 0.0);
            }
            bank.setCartridge(1);
            double maxJumpEdge = 0.0;
            for (int i = 0; i < 256; ++i) {
                if (i == 48) bank.setCartridge(2);
                const double y = bank.process(0.35 * std::sin(2.0 * kPi * 110.0 * (512 + i) / sr), fc, 127.0, 0, 0.0);
                if (i <= 2 || (i >= 47 && i <= 50)) {
                    maxJumpEdge = std::max(maxJumpEdge, std::abs(y - prev));
                }
                prev = y;
            }
            std::printf("  Rapid A->B->C mid-fade edge jump (cut=90, res=127): %.4f\n", maxJumpEdge);
            check(maxJumpEdge < 0.12, "Rapid A->B->C cartridge switch mid-fade has no discontinuity snap");
        }

        // TB-303 Res 100->127 pitch stability (no -234c droop) and 40 Hz bass retention vs MINI.
        {
            double f100 = 0.0, f127 = 0.0;
            measureSelfOsc(2, 500.0, 100.0, f100);
            measureSelfOsc(2, 500.0, 127.0, f127);
            const double cents = (f100 > 20.0 && f127 > 20.0) ? (1200.0 * std::log2(f127 / f100)) : -999.0;
            const double b303 = measureToneGain(2, 0, 800.0, 40.0, 90.0);
            const double bMini = measureToneGain(0, 0, 800.0, 40.0, 90.0);
            std::printf("  303 Res 100->127 drift=%.1fc, 40Hz gain 303=%.3f vs MINI=%.3f\n", cents, b303, bMini);
            check(std::abs(cents) < 100.0, "303 self-osc pitch stays within +/-100 cents across Res 100->127");
            check(b303 > bMini * 1.15, "303 retains more 40 Hz bass under resonance than MINI");
        }

        // 2e. SEM LP / BP / HP / NOTCH frequency responses.
        const double semLpLow = measureToneGain(1, SemSvfCartridge::LP, 1000.0, 150.0, 20.0);
        const double semLpHi  = measureToneGain(1, SemSvfCartridge::LP, 1000.0, 6000.0, 20.0);
        const double semHpLow = measureToneGain(1, SemSvfCartridge::HP, 1000.0, 150.0, 20.0);
        const double semHpHi  = measureToneGain(1, SemSvfCartridge::HP, 1000.0, 6000.0, 20.0);
        const double semBpMid = measureToneGain(1, SemSvfCartridge::BP, 1000.0, 1000.0, 40.0);
        const double semBpLow = measureToneGain(1, SemSvfCartridge::BP, 1000.0, 150.0, 40.0);
        const double semNtMid = measureToneGain(1, SemSvfCartridge::NOTCH, 1000.0, 1000.0, 20.0);
        const double semNtLow = measureToneGain(1, SemSvfCartridge::NOTCH, 1000.0, 150.0, 20.0);
        check(semLpLow > semLpHi * 5.0, "SEM LP passes lows and cuts highs");
        check(semHpHi > semHpLow * 5.0, "SEM HP passes highs and cuts lows");
        check(semBpMid > semBpLow * 2.5, "SEM BP peaks at cutoff and cuts lows");
        check(semNtLow > semNtMid * 3.0, "SEM NOTCH dips cleanly at cutoff frequency");

        // 2f. Clickless live cartridge switching (<= 5 ms, bounded sample delta).
        {
            Atc1Engine eng;
            eng.prepare(sr);
            // Measure switch delta against a moderate-cutoff patch (Env1Amount=0) so a 14 kHz saw reset isn't misread as a click.
            Patch pSw = makeInitPatch(0);
            pSw.set(ParamId::Env1Amount, 0);
            pSw.set(ParamId::VcfCutoff, 56);
            eng.loadPatch(pSw, true);
            eng.noteOn(48, 110);
            std::vector<float> l(512), r(512);
            eng.processBlock(l.data(), r.data(), nullptr, 512, 1.0f);
            float prev = l.back();
            float maxDelta = 0.0f;
            for (int cart : { 1, 2, 3, 0 }) {
                eng.setParam(ParamId::CartridgeType, cart);
                eng.processBlock(l.data(), r.data(), nullptr, 512, 1.0f);
                for (int i = 0; i < 512; ++i) {
                    maxDelta = std::max(maxDelta, std::abs(l[size_t(i)] - prev));
                    prev = l[size_t(i)];
                }
            }
            std::printf("  Live cartridge switch max sample delta: %.4f\n", maxDelta);
            check(maxDelta < 0.25f, "Live cartridge crossfade stays clickless");
        }
    }

    // 3. 303 CC 119 Accent Macro boost produces measurable cutoff brightness and amplitude punch.
    {
        auto render303 = [](int accent) {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch p = makeInitPatch(2); // 303
            p.set(ParamId::VcfCutoff, 42);
            p.set(ParamId::VcfResonance, 76);
            p.set(ParamId::Env1Amount, 45);
            p.set(ParamId::Accent303, accent);
            eng.loadPatch(p, true);
            eng.noteOn(40, 110);
            std::vector<float> l(2048), r(2048);
            eng.processBlock(l.data(), r.data(), nullptr, 2048, 1.0f);
            return rmsOf(l, 128, 2048);
        };
        const double rms0 = render303(0);
        const double rms127 = render303(127);
        check(rms127 > rms0 * 1.15, "303 Accent Macro (CC 119) boosts punch and sweep energy");
    }

    // 4. Auto-Glide strictly overrides standard Glide when AutoGlideInterval != 0.
    {
        Atc1Engine eng;
        eng.prepare(48000.0);
        Patch p = makeInitPatch(0);
        p.set(ParamId::Osc1Saw, 0);
        p.set(ParamId::Osc1Tri, 1);
        p.set(ParamId::Mix2, 0);
        p.set(ParamId::VcfCutoff, 127);
        p.set(ParamId::GlideOn, 1);
        p.set(ParamId::GlideTime, 70);
        p.set(ParamId::AutoGlideInterval, 12); // +1 octave auto-glide down into note!
        eng.loadPatch(p, true);
        eng.noteOn(60, 100); // Even on first note, Auto-Glide starts at 72 (523 Hz) and glides toward 60 (261 Hz)
        std::vector<float> l(24000), r(24000);
        eng.processBlock(l.data(), r.data(), nullptr, 24000, 1.0f);
        const double fEarly = estimateZeroCrossHz(l, 48000.0, 0, 2048);
        const double fLate  = estimateZeroCrossHz(l, 48000.0, 18000, 24000);
        check(fEarly > 360.0 && fEarly > fLate * 1.15, "Auto-Glide overrides standard Glide and glides from +12 ST");

        // GlideOn=1 with GlideTime=0 keeps the measured ~5.7 ms exponential baseline lag.
        {
            Atc1Engine g0;
            g0.prepare(48000.0);
            Patch pg = makeInitPatch(0);
            pg.set(ParamId::Osc1Saw, 0); pg.set(ParamId::Osc1Tri, 1); pg.set(ParamId::Mix2, 0);
            pg.set(ParamId::VcfCutoff, 127); pg.set(ParamId::GlideOn, 1); pg.set(ParamId::GlideTime, 0);
            g0.loadPatch(pg, true);
            g0.noteOn(36, 100);
            std::vector<float> gl(4096), gr(4096);
            g0.processBlock(gl.data(), gr.data(), nullptr, 2048, 1.0f);
            g0.noteOn(60, 100); // +24 ST jump (65.4 -> 261.6 Hz)
            g0.processBlock(gl.data(), gr.data(), nullptr, 4096, 1.0f);
            const double fInit = estimateZeroCrossHz(gl, 48000.0, 0, 480);   // first 10 ms
            const double fEnd  = estimateZeroCrossHz(gl, 48000.0, 2400, 4096);
            check(fEnd > 230.0 && fInit < fEnd * 0.85, "GlideOn=1, GlideTime=0 retains ~5.7 ms exponential lag");
        }
    }

    // 5. 3-state Audio-Rate X-Mod (OSC / VCF / O-F) produces measurable sidebands vs OFF.
    {
        auto renderXMod = [](int dest) {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch p = makeInitPatch(0);
            p.set(ParamId::Osc1Tri, 0); p.set(ParamId::Osc1Saw, 1);
            p.set(ParamId::Osc2Tri, 1); p.set(ParamId::Osc2Saw, 0);
            p.set(ParamId::Osc2Freq, 19); // +19 ST audio-rate modulator
            p.set(ParamId::Mix1, 120); p.set(ParamId::Mix2, 0);
            p.set(ParamId::VcfCutoff, 58);
            p.set(ParamId::VcfResonance, 45);
            p.set(ParamId::XModDest, dest);
            p.set(ParamId::XModAmount, 105);
            eng.loadPatch(p, true);
            eng.noteOn(48, 110);
            std::vector<float> l(4096), r(4096);
            eng.processBlock(l.data(), r.data(), nullptr, 4096, 1.0f);
            return l;
        };
        const auto offBuf = renderXMod(0);
        const auto oscBuf = renderXMod(1);
        const auto vcfBuf = renderXMod(2);
        const auto ofBuf  = renderXMod(3);
        auto diffRms = [](const std::vector<float>& a, const std::vector<float>& b) {
            double s = 0.0;
            for (size_t i = 512; i < a.size(); ++i) {
                const double d = double(a[i]) - double(b[i]);
                s += d * d;
            }
            return std::sqrt(s / double(a.size() - 512));
        };
        check(diffRms(offBuf, oscBuf) > 0.05, "X-Mod OSC produces distinct audio-rate FM output");
        check(diffRms(offBuf, vcfBuf) > 0.02, "X-Mod VCF produces distinct filter FM output");
        check(diffRms(oscBuf, ofBuf) > 0.01 && diffRms(vcfBuf, ofBuf) > 0.04, "X-Mod O-F combines both OSC and VCF FM");
    }

    // 6. ENV 1/3 Invert, ENV 3 Decay vs Release independence, LFO 2 MIDI Clock Sync.
    {
        Atc1Engine eNorm, eInv;
        eNorm.prepare(48000.0);
        eInv.prepare(48000.0);
        Patch p = makeInitPatch(0);
        p.set(ParamId::VcfCutoff, 64);
        p.set(ParamId::Env1Amount, 80);
        p.set(ParamId::Env1Attack, 0);
        p.set(ParamId::Env1Decay, 78);
        p.set(ParamId::Env1Sustain, 0);
        eNorm.loadPatch(p, true);
        p.set(ParamId::Env1Invert, 1);
        eInv.loadPatch(p, true);
        eNorm.noteOn(48, 110);
        eInv.noteOn(48, 110);
        std::vector<float> l1(512), r1(512), l2(512), r2(512);
        eNorm.processBlock(l1.data(), r1.data(), nullptr, 512, 1.0f);
        eInv.processBlock(l2.data(), r2.data(), nullptr, 512, 1.0f);
        check(eNorm.lastCutoffHz() > eInv.lastCutoffHz() * 4.0, "ENV 1 Invert sweeps VCF cutoff downward vs upward");

        // LFO 2 MIDI Clock Sync strictly overrides free LFO 2 Rate and tracks BPM.
        const double hz60  = Atc1Lfo::clockDivisionToHz(3, 60.0);  // Quarter @ 60 BPM = 1.0 Hz
        const double hz120 = Atc1Lfo::clockDivisionToHz(3, 120.0); // Quarter @ 120 BPM = 2.0 Hz
        const double hz16t = Atc1Lfo::clockDivisionToHz(8, 120.0); // 16th triplet @ 120 BPM = 12.0 Hz
        check(std::abs(hz60 - 1.0) < 1e-6 && std::abs(hz120 - 2.0) < 1e-6 && std::abs(hz16t - 12.0) < 1e-6,
              "LFO 2 MIDI Clock Sync frequencies match BPM and beat divisions");

        // ENV 3 Decay vs Release independence (fast Decay while held vs long Release after noteOff).
        {
            Atc1Engine eFastRel, eLongRel;
            eFastRel.prepare(48000.0);
            eLongRel.prepare(48000.0);
            Patch pe = makeInitPatch(0);
            pe.set(ParamId::Osc1Tri, 1); pe.set(ParamId::Osc1Saw, 0);
            pe.set(ParamId::Mix1, 0); pe.set(ParamId::Mix2, 0);
            pe.set(ParamId::VcfCutoff, 127);
            pe.set(ParamId::Env2Attack, 0); pe.set(ParamId::Env2Sustain, 127); pe.set(ParamId::Env2Release, 100);
            pe.set(ParamId::Env3Dest, 3); // OSC 1 Level (verified hardware ordinal 3)
            pe.set(ParamId::Env3Amount, 127);
            pe.set(ParamId::Env3Attack, 0);
            pe.set(ParamId::Env3Decay, 10);
            pe.set(ParamId::Env3Sustain, 100);
            pe.set(ParamId::Env3Release, 0); // Fast 1ms release
            eFastRel.loadPatch(pe, true);
            pe.set(ParamId::Env3Release, 95); // Slow release
            eLongRel.loadPatch(pe, true);

            eFastRel.noteOn(60, 110);
            eLongRel.noteOn(60, 110);
            std::vector<float> e3L1(4096), e3R1(4096), e3L2(4096), e3R2(4096);
            eFastRel.processBlock(e3L1.data(), e3R1.data(), nullptr, 4096, 1.0f);
            eLongRel.processBlock(e3L2.data(), e3R2.data(), nullptr, 4096, 1.0f);
            eFastRel.noteOff(60);
            eLongRel.noteOff(60);
            eFastRel.processBlock(e3L1.data(), e3R1.data(), nullptr, 4096, 1.0f);
            eLongRel.processBlock(e3L2.data(), e3R2.data(), nullptr, 4096, 1.0f);
            check(rmsOf(e3L2, 2048, 4096) > rmsOf(e3L1, 2048, 4096) * 2.5,
                  "ENV 3 Release operates independently of ENV 3 Decay");
        }

        // 100% VCF Keytrack tracks true 1.000 V/oct self-oscillation through Atc1Engine.
        {
            auto measureEngineKeytrackHz = [](int midiNote) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch pk = makeInitPatch(0); // MINI
                pk.set(ParamId::Mix1, 0); pk.set(ParamId::Mix2, 0);
                pk.set(ParamId::NoiseLevel, 4); // tiny exciter
                pk.set(ParamId::VcfCutoff, 52);
                pk.set(ParamId::VcfResonance, 118);
                pk.set(ParamId::VcfKeytrack, 127);
                pk.set(ParamId::Env1Amount, 0);
                pk.set(ParamId::Env2Attack, 0); pk.set(ParamId::Env2Sustain, 127);
                eng.loadPatch(pk, true);
                eng.noteOn(midiNote, 110);
                std::vector<float> l(16384), r(16384);
                eng.processBlock(l.data(), r.data(), nullptr, 16384, 1.0f);
                return estimateZeroCrossHz(l, 48000.0, 8192, 16384);
            };
            const double fC3 = measureEngineKeytrackHz(48);
            const double fC4 = measureEngineKeytrackHz(60);
            const double ktRatio = fC3 > 20.0 ? (fC4 / fC3) : 0.0;
            std::printf("  100%% Keytrack self-osc through Atc1Engine: f(C3)=%.1f Hz, f(C4)=%.1f Hz, ratio=%.3f\n",
                        fC3, fC4, ktRatio);
            check(ktRatio > 1.97 && ktRatio < 2.03,
                  "100% VCF Keytrack tracks exact 1.000 V/oct (ratio within 1.97..2.03)");
        }

        // Smooth cutoff sweep across 4000 Hz has zero oversampling-rate-change click!
        {
            FilterCartridgeBank bank;
            bank.setSampleRate(48000.0);
            bank.setCartridge(0);
            double prev = 0.0;
            double maxJumpNear4k = 0.0;
            for (int i = 0; i < 4000; ++i) {
                const double fc = 2500.0 + (double(i) / 4000.0) * 3500.0; // sweeps cleanly across 4000 Hz
                const double x = 0.35 * std::sin(2.0 * kPi * 220.0 * double(i) / 48000.0);
                const double y = bank.process(x, fc, 60.0, 0, 0.0);
                if (i > 500) {
                    maxJumpNear4k = std::max(maxJumpNear4k, std::abs(y - prev));
                }
                prev = y;
            }
            check(maxJumpNear4k < 0.05, "Cutoff sweep across 4 kHz has zero oversampling discontinuity glitch");
        }
    }

    // 7. Note Priority (Low / Last / High), Single vs Multi Trigger, EXT IN + EXT IN GATE, CC 121.
    {
        auto testPrioPitch = [](int prio) {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch p = makeInitPatch(0);
            p.set(ParamId::Osc1Tri, 1); p.set(ParamId::Osc1Saw, 0);
            p.set(ParamId::Mix2, 0); p.set(ParamId::VcfCutoff, 127);
            p.set(ParamId::NotePriority, prio);
            eng.loadPatch(p, true);
            eng.noteOn(60, 100);
            eng.noteOn(72, 100);
            eng.noteOn(64, 100); // Held: {60, 72, 64}; Low=60, Last=64, High=72
            std::vector<float> l(4096), r(4096);
            eng.processBlock(l.data(), r.data(), nullptr, 4096, 1.0f);
            return estimateZeroCrossHz(l, 48000.0, 512, 4096);
        };
        const double fLow  = testPrioPitch(0);
        const double fLast = testPrioPitch(1);
        const double fHigh = testPrioPitch(2);
        check(fLow < fLast && fLast < fHigh, "Note Priority orders Low (C4) < Last (E4) < High (C5)");

        // Single vs Multi trigger (m.trig): legato second note re-triggers ENV 1 in Multi mode only.
        {
            auto testLegatoCutoff = [](int multiTrig) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch pt = makeInitPatch(0);
                pt.set(ParamId::VcfCutoff, 28);
                pt.set(ParamId::VcfKeytrack, 0);
                pt.set(ParamId::Env1Amount, 100);
                pt.set(ParamId::Env1Attack, 0);
                pt.set(ParamId::Env1Decay, 12);
                pt.set(ParamId::Env1Sustain, 0);
                pt.set(ParamId::MultiTrig, multiTrig);
                pt.set(ParamId::NotePriority, 1); // Last
                eng.loadPatch(pt, true);
                eng.noteOn(48, 110);
                std::vector<float> l(16384), r(16384);
                eng.processBlock(l.data(), r.data(), nullptr, 16384, 1.0f); // let ENV 1 decay to sustain=0
                eng.noteOn(55, 110); // overlapping legato note
                eng.processBlock(l.data(), r.data(), nullptr, 128, 1.0f);
                return eng.lastCutoffHz();
            };
            const double cutSingle = testLegatoCutoff(0);
            const double cutMulti  = testLegatoCutoff(1);
            check(cutMulti > cutSingle * 4.0, "Multi Trigger re-triggers ENV 1 on legato overlap; Single Trigger does not");
        }

        // Sustain pedal noteOff clears heldNotesMask while keeping voice gate open.
        {
            Atc1Engine susEng;
            susEng.prepare(48000.0);
            susEng.loadPatch(makeInitPatch(0), true);
            susEng.setSustainPedal(true);
            susEng.noteOn(60, 100);
            check((susEng.heldNotesMaskLo() & (uint64_t(1) << 60)) != 0, "Sustained key sets heldNotesMaskLo");
            susEng.noteOff(60);
            check(susEng.heldNotesMaskLo() == 0 && susEng.isGateActive(),
                  "Releasing key under sustain pedal clears heldNotesMask while keeping gate active");
            susEng.setSustainPedal(false);
            check(!susEng.isGateActive(), "Releasing sustain pedal releases gate");
        }

        // EXT IN with EXT IN THRU / GATE ON passes audio with zero MIDI notes held!
        Atc1Engine extEng;
        extEng.prepare(48000.0);
        Patch pExt = makeInitPatch(0);
        pExt.set(ParamId::Mix1, 0); pExt.set(ParamId::Mix2, 0);
        pExt.set(ParamId::ExtInLevel, 127);
        pExt.set(ParamId::VcfCutoff, 127);
        pExt.set(ParamId::ExtInThru, 0);
        extEng.loadPatch(pExt, true);
        std::vector<float> extBuf(1024), l(1024), r(1024);
        for (size_t i = 0; i < extBuf.size(); ++i) extBuf[i] = 0.5f * std::sin(float(2.0 * kPi * 440.0 * double(i) / 48000.0));
        extEng.processBlock(l.data(), r.data(), extBuf.data(), 1024, 1.0f);
        const double rmsClosed = rmsOf(l, 128, 1024);
        extEng.setParam(ParamId::ExtInThru, 1);
        extEng.processBlock(l.data(), r.data(), extBuf.data(), 1024, 1.0f);
        const double rmsThru = rmsOf(l, 128, 1024);
        check(rmsClosed < 1e-4 && rmsThru > 0.10, "EXT IN THRU/GATE holds VCA open for DAW audio processing");

        // CC 121 Reset All Controllers
        extEng.setPitchBend(0.8);
        extEng.setModWheel(0.9);
        extEng.setSustainPedal(true);
        extEng.resetAllControllers();
        check(std::abs(extEng.lastPitchBend()) < 1e-9 && std::abs(extEng.lastModWheel()) < 1e-9,
              "resetAllControllers (CC 121) zeroes Pitch Bend and Mod Wheel");
    }

    // 8. Block-size invariance (32, 64, 256, 1024 produce identical output) & CPU real-time benchmark.
    {
        auto renderChunked = [](int blockSize) {
            Atc1Engine eng;
            eng.prepare(48000.0);
            eng.loadPatch(makeInitPatch(0), true);
            eng.noteOn(52, 108);
            std::vector<float> out(2048);
            std::vector<float> tmpR(static_cast<size_t>(blockSize));
            for (int off = 0; off < 2048; off += blockSize) {
                eng.processBlock(out.data() + off, tmpR.data(), nullptr, blockSize, 1.0f);
            }
            return out;
        };
        const auto ref = renderChunked(256);
        for (int bs : { 32, 64, 1024 }) {
            const auto cur = renderChunked(bs);
            float maxDiff = 0.0f;
            for (size_t i = 0; i < ref.size(); ++i) maxDiff = std::max(maxDiff, std::abs(ref[i] - cur[i]));
            check(maxDiff < 1e-6f, "Block-size invariance holds across 32/64/256/1024");
        }

        // Real-time CPU factor benchmark (10 seconds of audio at 48 kHz).
        Atc1Engine bench;
        bench.prepare(48000.0);
        bench.loadPatch(makeInitPatch(0), true);
        bench.noteOn(48, 110);
        std::vector<float> l(512), r(512);
        const auto t0 = std::chrono::steady_clock::now();
        constexpr int totalSamples = 480000; // 10 s
        for (int n = 0; n < totalSamples; n += 512) {
            bench.processBlock(l.data(), r.data(), nullptr, 512, 1.0f);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double elapsedSec = std::chrono::duration<double>(t1 - t0).count();
        const double cpuPct = (elapsedSec / 10.0) * 100.0;
        std::printf("  CPU benchmark (10s @ 48 kHz): %.3fs wall (%.2f%% single-core real-time)\n", elapsedSec, cpuPct);
        check(cpuPct < 25.0, "Real-time CPU load comfortably under 25% of one core");

        // Regression: 4x polyphase half-band oversampler rejects 3rd-harmonic foldback (> 60 dB) and stays flat to 18 kHz
        MiniLadderCartridge miniAlias;
        miniAlias.setSampleRate(44100.0);
        double cf = 0.0, sf = 0.0, ca = 0.0, sa = 0.0;
        for (int i = 0; i < 16384 + 2048; ++i) {
            const double y = miniAlias.process(0.9 * std::sin(2.0 * kPi * 13000.0 * i / 44100.0), 25000.0, 0.0);
            if (i >= 2048) {
                const double af = 2.0 * kPi * 13000.0 * i / 44100.0;
                const double aa = 2.0 * kPi * 5100.0 * i / 44100.0;
                cf += y * std::cos(af); sf += y * std::sin(af);
                ca += y * std::cos(aa); sa += y * std::sin(aa);
            }
        }
        const double aliasDb = 20.0 * std::log10((std::hypot(ca, sa) + 1e-15) / std::hypot(cf, sf));
        check(aliasDb < -60.0, "MINI 4x oversampled 13 kHz drive 3rd-harmonic alias stays below -60 dB");

        Oversampler osChk;
        double e18 = 0.0;
        int c18 = 0;
        for (int i = 0; i < 4096; ++i) {
            const double y = osChk.run(4, std::sin(2.0 * kPi * 18000.0 * i / 44100.0), [](double x) { return x; });
            if (i > 1024) { e18 += y * y; ++c18; }
        }
        const double g18Db = 20.0 * std::log10(std::sqrt(2.0 * e18 / c18));
        check(std::abs(g18Db) < 0.05, "4x half-band identity round-trip is flat within 0.05 dB at 18 kHz");

        // Regression: white noise band-limited RMS stays consistent across 48 kHz vs 96 kHz
        auto noiseLpRms = [](double sr) {
            Atc1Engine eng;
            eng.prepare(sr);
            eng.setParam(ParamId::Mix1, 0);
            eng.setParam(ParamId::Mix2, 0);
            eng.setParam(ParamId::NoiseLevel, 100);
            eng.setParam(ParamId::VcfCutoff, 127);
            eng.setParam(ParamId::VcfResonance, 0);
            eng.setParam(ParamId::Env2Attack, 0);
            eng.setParam(ParamId::Env2Sustain, 127);
            eng.noteOn(60, 127);
            const int n = int(sr * 0.5);
            std::vector<float> l(n), r(n);
            eng.processBlock(l.data(), r.data(), nullptr, n, 1.0f);
            const double g = 1.0 - std::exp(-2.0 * kPi * 6000.0 / sr);
            double lp = 0.0, acc = 0.0;
            for (int i = 0; i < n; ++i) {
                lp += g * (double(l[i]) - lp);
                if (i >= n / 4) acc += lp * lp;
            }
            return std::sqrt(acc / (n - n / 4));
        };
        const double nr48 = noiseLpRms(48000.0), nr96 = noiseLpRms(96000.0);
        check(std::abs(20.0 * std::log10((nr96 + 1e-12) / (nr48 + 1e-12))) < 0.6,
              "White noise band-limited RMS drifted between 48 kHz and 96 kHz");

        // Regression: hard sync suppresses aliasing spike at semi=+19 (~3x ratio) for saw & pulse
        auto syncAsrDb = [](bool isPulse) {
            constexpr int kN = 16384, kWarm = 2048;
            constexpr double sr = 48000.0;
            Atc1Engine eng; eng.prepare(sr);
            eng.setParam(ParamId::Mix1, 0); eng.setParam(ParamId::Mix2, 100);
            eng.setParam(ParamId::Osc1Saw, 1);
            eng.setParam(ParamId::Osc2Saw, isPulse ? 0 : 1);
            eng.setParam(ParamId::Osc2Pul, isPulse ? 1 : 0);
            eng.setParam(ParamId::Osc2Tri, 0); eng.setParam(ParamId::Osc2Pw, 60);
            eng.setParam(ParamId::Osc2Mode, 1); eng.setParam(ParamId::Osc2Freq, 19);
            eng.setParam(ParamId::VcfCutoff, 127); eng.setParam(ParamId::VcfResonance, 0);
            eng.setParam(ParamId::Env2Attack, 0); eng.setParam(ParamId::Env2Sustain, 127);
            eng.noteOn(81, 100);
            std::vector<float> l(kWarm + kN), r(kWarm + kN);
            eng.processBlock(l.data(), r.data(), nullptr, kWarm + kN, 1.0f);
            std::vector<double> re(kN), im(kN, 0.0);
            for (int i = 0; i < kN; ++i)
                re[i] = double(l[kWarm + i]) * 0.5 * (1.0 - std::cos(2.0 * kPi * i / (kN - 1)));
            for (int i = 1, j = 0; i < kN; ++i) {
                int bit = kN >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit;
                if (i < j) std::swap(re[i], re[j]);
            }
            for (int len = 2; len <= kN; len <<= 1) {
                const double ang = -2.0 * kPi / len, wr = std::cos(ang), wi = std::sin(ang);
                for (int i = 0; i < kN; i += len) {
                    double ur = 1.0, ui = 0.0;
                    for (int j = 0; j < len / 2; ++j) {
                        const double vr = re[i + j + len / 2] * ur - im[i + j + len / 2] * ui;
                        const double vi = re[i + j + len / 2] * ui + im[i + j + len / 2] * ur;
                        re[i + j + len / 2] = re[i + j] - vr; im[i + j + len / 2] = im[i + j] - vi;
                        re[i + j] += vr; im[i + j] += vi;
                        const double nr = ur * wr - ui * wi; ui = ur * wi + ui * wr; ur = nr;
                    }
                }
            }
            double sigP = 0.0, alP = 0.0;
            for (int k = 1; k < kN / 2; ++k) {
                const double f = k * sr / kN;
                if (f < 200.0 || f > 20000.0) continue;
                const double pwr = re[k] * re[k] + im[k] * im[k];
                const double near = std::round(f / 880.0) * 880.0;
                const bool isHarm = near >= 880.0 && std::abs(f - near) < 25.0;
                if (isHarm) sigP += pwr;
                if (!isHarm) alP += pwr;
            }
            return 10.0 * std::log10(alP / std::max(sigP, 1e-18));
        };
        check(syncAsrDb(false) < -33.0 && syncAsrDb(true) < -34.0,
              "Hard-sync semi=+19 saw/pulse aliasing spike suppressed");

        // Regression: NaN on extIn outputs finite values and does not poison subsequent audio.
        {
            Atc1Engine nanEng;
            nanEng.prepare(48000.0);
            Patch pn = makeInitPatch(0);
            pn.set(ParamId::ExtInLevel, 127);
            pn.set(ParamId::ExtInThru, 1);
            nanEng.loadPatch(pn, true);
            std::vector<float> badExt(256, 0.2f);
            badExt[10] = std::numeric_limits<float>::quiet_NaN();
            badExt[11] = std::numeric_limits<float>::infinity();
            std::vector<float> nl(256), nr(256);
            nanEng.processBlock(nl.data(), nr.data(), badExt.data(), 256, 1.0f);
            bool allFin = true;
            for (int i = 0; i < 256; ++i) {
                if (!std::isfinite(nl[size_t(i)]) || !std::isfinite(nr[size_t(i)])) allFin = false;
            }
            std::vector<float> goodExt(1024);
            for (size_t i = 0; i < goodExt.size(); ++i) goodExt[i] = 0.4f * std::sin(float(2.0 * kPi * 440.0 * i / 48000.0));
            std::vector<float> l2(1024), r2(1024);
            nanEng.processBlock(l2.data(), r2.data(), goodExt.data(), 1024, 1.0f);
            check(allFin && rmsOf(l2, 256, 1024) > 0.02, "NaN/Inf on extIn stays finite and recovers cleanly");
        }

        // Regression: ExpAdsr and Atc1Lfo curves match measured ATC-1 anchors + LFO Noise SR-invariance.
        {
            const double t19 = ExpAdsr::paramToSeconds(19);
            const double t30 = ExpAdsr::paramToSeconds(30);
            const double t58 = ExpAdsr::paramToSeconds(58);
            const double lfo18 = Atc1Lfo::rateParamToHz(18);
            check(t19 > 0.035 && t19 < 0.070 && t30 > 0.12 && t30 < 0.20 && t58 > 0.90 && t58 < 1.35,
                  "ExpAdsr::paramToSeconds matches measured ATC-1 anchor times (19/30/58)");
            check(lfo18 > 3.0 && lfo18 < 4.0, "Atc1Lfo::rateParamToHz(18) matches measured ~3.47 Hz");
            auto lfoNoiseRms = [](double sr) {
                Atc1Lfo lfo;
                lfo.setSampleRate(sr);
                const int n = int(sr * 1.0);
                double acc = 0.0;
                for (int i = 0; i < n; ++i) {
                    const double v = lfo.process(2.0, 4);
                    if (i >= n / 4) acc += v * v;
                }
                return std::sqrt(acc / (n - n / 4));
            };
            const double ln44 = lfoNoiseRms(44100.0);
            const double ln96 = lfoNoiseRms(96000.0);
            check(std::abs(20.0 * std::log10((ln96 + 1e-12) / (ln44 + 1e-12))) < 1.0,
                  "LFO Noise waveform stays sample-rate invariant across 44.1/96 kHz");
        }

        // Regression: LOW + MultiTrig does not falsely retrigger when pressing a higher note.
        {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch pt = makeInitPatch(0);
            pt.set(ParamId::VcfCutoff, 28); pt.set(ParamId::VcfKeytrack, 0);
            pt.set(ParamId::Env1Amount, 100); pt.set(ParamId::Env1Attack, 0);
            pt.set(ParamId::Env1Decay, 10); pt.set(ParamId::Env1Sustain, 0);
            pt.set(ParamId::MultiTrig, 1); pt.set(ParamId::NotePriority, 0); // LOW
            eng.loadPatch(pt, true);
            eng.noteOn(48, 110);
            std::vector<float> ml(16384), mr(16384);
            eng.processBlock(ml.data(), mr.data(), nullptr, 16384, 1.0f);
            const double fcBefore = eng.lastCutoffHz();
            eng.noteOn(60, 110); // Higher note ignored under LOW priority
            eng.processBlock(ml.data(), mr.data(), nullptr, 256, 1.0f);
            check(eng.lastCutoffHz() < fcBefore * 1.25, "LOW + MultiTrig skips false retrigger on higher note");
        }

        // Regression: VcfKeytrack includes OctaveTranspose, Saw+Pulse reinforces, allNotesOff respects sustain.
        {
            auto measureFc = [](int note, int oct) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch pk = makeInitPatch(0);
                pk.set(ParamId::VcfCutoff, 45); pk.set(ParamId::VcfKeytrack, 127);
                pk.set(ParamId::Env1Amount, 0); pk.set(ParamId::OctaveTranspose, oct);
                eng.loadPatch(pk, true);
                eng.noteOn(note, 100);
                std::vector<float> l(128), r(128);
                eng.processBlock(l.data(), r.data(), nullptr, 128, 1.0f);
                return eng.lastCutoffHz();
            };
            const double fc48p1 = measureFc(48, 1);
            const double fc60p0 = measureFc(60, 0);
            check(std::abs(fc48p1 - fc60p0) / std::max(1.0, fc60p0) < 0.02,
                  "VcfKeytrack includes OctaveTranspose");

            auto waveRms = [](int saw, int pul) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch pw = makeInitPatch(0);
                pw.set(ParamId::Osc1Tri, 0); pw.set(ParamId::Osc1Saw, saw); pw.set(ParamId::Osc1Pul, pul);
                pw.set(ParamId::Osc1Pw, 60); pw.set(ParamId::Mix1, 80); pw.set(ParamId::Mix2, 0);
                pw.set(ParamId::VcfCutoff, 127); pw.set(ParamId::VcfResonance, 0);
                pw.set(ParamId::Env2Attack, 0); pw.set(ParamId::Env2Sustain, 127);
                eng.loadPatch(pw, true);
                eng.noteOn(48, 110);
                std::vector<float> l(4096), r(4096);
                eng.processBlock(l.data(), r.data(), nullptr, 4096, 1.0f);
                return rmsOf(l, 512, 4096);
            };
            check(waveRms(1, 1) > waveRms(0, 1), "Falling Saw + Pulse reinforces instead of canceling");

            Atc1Engine sus;
            sus.prepare(48000.0);
            sus.setSustainPedal(true);
            sus.noteOn(60, 100);
            sus.allNotesOff();
            check(sus.heldNotesMaskLo() == 0 && sus.isGateActive(),
                  "allNotesOff() clears held keys while respecting sustain pedal");
            sus.panic();
            check(!sus.isGateActive(), "panic() releases gate even with sustain held");
        }

        // Regression: NoiseLevel=127 6 kHz LP RMS stays consistent across 48/96/192 kHz.
        {
            auto noise127Rms = [](double sr) {
                Atc1Engine eng;
                eng.prepare(sr);
                eng.setParam(ParamId::Mix1, 0); eng.setParam(ParamId::Mix2, 0);
                eng.setParam(ParamId::NoiseLevel, 127); eng.setParam(ParamId::VcfCutoff, 127);
                eng.setParam(ParamId::VcfResonance, 0); eng.setParam(ParamId::Env2Attack, 0);
                eng.setParam(ParamId::Env2Sustain, 127);
                eng.noteOn(60, 127);
                const int n = int(sr * 0.4);
                std::vector<float> l(n), r(n);
                eng.processBlock(l.data(), r.data(), nullptr, n, 1.0f);
                const double g = 1.0 - std::exp(-2.0 * kPi * 6000.0 / sr);
                double lp = 0.0, acc = 0.0;
                for (int i = 0; i < n; ++i) {
                    lp += g * (double(l[i]) - lp);
                    if (i >= n / 4) acc += lp * lp;
                }
                return std::sqrt(acc / (n - n / 4));
            };
            const double r48 = noise127Rms(48000.0);
            const double r96 = noise127Rms(96000.0);
            const double r192 = noise127Rms(192000.0);
            const double d96 = std::abs(20.0 * std::log10((r96 + 1e-12) / (r48 + 1e-12)));
            const double d192 = std::abs(20.0 * std::log10((r192 + 1e-12) / (r48 + 1e-12)));
            std::printf("  NoiseLevel=127 6kHz LP drift: 96k=%.2f dB, 192k=%.2f dB\n", d96, d192);
            check(d96 < 0.6 && d192 < 0.6, "NoiseLevel=127 RMS stays within 0.6 dB across 48/96/192 kHz");
        }

        // Regression: LegatoGlide (b44 bit 1), LFO phase invert (b3 bit 5), MW-to-pressure doubling, glide defeat, 0xFA start.
        {
            Atc1Engine lg;
            lg.prepare(48000.0);
            Patch pl = makeInitPatch(0);
            pl.set(ParamId::Osc1Tri, 1); pl.set(ParamId::Osc1Saw, 0); pl.set(ParamId::Mix2, 0);
            pl.set(ParamId::VcfCutoff, 127); pl.set(ParamId::GlideOn, 1); pl.set(ParamId::GlideTime, 90);
            pl.raw[44] |= 0x02u; // LegatoGlide bit 1
            lg.loadPatch(pl, true);
            std::vector<float> bl(2048), br(2048);
            lg.noteOn(36, 100);
            lg.processBlock(bl.data(), br.data(), nullptr, 1024, 1.0f);
            lg.noteOff(36);
            lg.processBlock(bl.data(), br.data(), nullptr, 512, 1.0f);
            lg.noteOn(60, 100); // Staccato: must snap immediately to ~261.6 Hz
            lg.processBlock(bl.data(), br.data(), nullptr, 2048, 1.0f);
            const double fStacc = estimateZeroCrossHz(bl, 48000.0, 256, 2048);
            lg.noteOn(36, 100); // Legato (60 still held): must glide slowly
            lg.processBlock(bl.data(), br.data(), nullptr, 2048, 1.0f);
            const double fLeg = estimateZeroCrossHz(bl, 48000.0, 256, 2048);
            check(fStacc > 235.0 && fLeg > 180.0, "LegatoGlide snaps on staccato and glides on legato overlap");

            // LFO 1 phase invert (byte[3] bit 5) flips cutoff modulation polarity.
            auto runLfoInv = [](bool inv) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch pi = makeInitPatch(0);
                pi.set(ParamId::VcfCutoff, 64); pi.set(ParamId::Env1Amount, 0);
                pi.set(ParamId::Lfo1Dest, 7); pi.set(ParamId::Lfo1Wave, 1); // Square
                pi.set(ParamId::Lfo1Rate, 5); pi.set(ParamId::Lfo1Depth, 80);
                pi.set(ParamId::Lfo1KeySync, 1);
                if (inv) pi.raw[3] |= 0x20u;
                eng.loadPatch(pi, true);
                eng.noteOn(48, 100);
                std::vector<float> a(256), b(256);
                eng.processBlock(a.data(), b.data(), nullptr, 256, 1.0f);
                return eng.lastCutoffHz();
            };
            check(runLfoInv(false) > runLfoInv(true) * 2.0, "byte[3] bit 5 inverts LFO 1 phase");

            // MW-to-pressure doubling & selective glide defeat.
            Atc1Engine os2;
            os2.prepare(48000.0);
            Patch po = makeInitPatch(0);
            po.set(ParamId::VcfCutoff, 40); po.set(ParamId::VcfKeytrack, 127); po.set(ParamId::Env1Amount, 0);
            po.set(ParamId::ModWheelDest, 0); po.set(ParamId::ModWheelDepth, 0);
            po.set(ParamId::AftertouchDest, 6); po.set(ParamId::AftertouchDepth, 99);
            po.set(ParamId::GlideOn, 1); po.set(ParamId::GlideTime, 100);
            os2.loadPatch(po, true);
            os2.setPressureEnabled(false);
            os2.setAftertouch(1.0);
            os2.setModWheel(0.0);
            os2.noteOn(48, 100);
            os2.processBlock(bl.data(), br.data(), nullptr, 2048, 1.0f);
            const double fcAtIgnored = os2.lastCutoffHz();
            os2.setModWheel(1.0);
            os2.processBlock(bl.data(), br.data(), nullptr, 2048, 1.0f);
            check(os2.lastCutoffHz() > fcAtIgnored * 2.0,
                  "MW-to-pressure doubling ignores AT and routes MW to AftertouchDest");

            os2.setGlideDefeatMask(0x04u); // Defeat VCF keytrack glide
            os2.setModWheel(0.0);
            os2.processBlock(bl.data(), br.data(), nullptr, 2048, 1.0f);
            const double fcLow = os2.lastCutoffHz();
            os2.noteOn(72, 100);
            os2.processBlock(bl.data(), br.data(), nullptr, 64, 1.0f);
            check(os2.lastCutoffHz() > fcLow * 3.0, "Selective glide defeat bit 2 snaps VCF keytrack immediately");

            os2.setParam(ParamId::Lfo2ClockSync, 3);
            os2.onMidiClockTick();
            os2.onMidiClockStart(); // resets phase cleanly without crash
        }

        // Regression: inverted-envelope factory patches P159 & P431 are cleanly audible (not clamped at 14 Hz).
        if (allFactory.size() >= 431) {
            for (int idx : { 158, 430 }) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                eng.loadPatch(allFactory[size_t(idx)], true);
                eng.noteOn(48, 110);
                std::vector<float> a(24000), b(24000);
                eng.processBlock(a.data(), b.data(), nullptr, 24000, 1.0f);
                check(rmsOf(a, 256, 24000) > 0.015, "Inverted-envelope factory patch P159/P431 stays cleanly audible");
            }
        }
    }

    std::printf("test_atc1_dsp: %s (%d failures)\n", gFails == 0 ? "PASSED" : "FAILED", gFails);
    return gFails == 0 ? 0 : 1;
}
