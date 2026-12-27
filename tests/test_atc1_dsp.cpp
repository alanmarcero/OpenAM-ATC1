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

    // 1. Load all 512 official 1998 factory patches + 128 Alan M Bank A patches (640 total).
    // Sweep every patch at its native cartridge across 44.1 / 48 / 96 kHz with >250ms hold (up to 1.5s if quiet),
    // and also verify all 4 cartridges stay finite and <= 0 dBFS for the 512 factory patches.
    std::vector<Patch> allFactory;
    for (int b = 1; b <= 4; ++b) {
        const auto bytes = readBinary(presetDir + "/atc1_factory_1998_bank" + std::to_string(b) + ".syx");
        check(bytes.size() == kBankDumpBytes, "Loaded factory bank for DSP sweep");
        parseSysexStream(bytes.data(), bytes.size(), allFactory);
    }
    check(allFactory.size() == 512, "512 factory patches ready for DSP sweep");

    std::vector<Patch> allPatches = allFactory;
    const auto alanBytes = readBinary(presetDir + "/Alan_M_ATC1_Bank_A.syx");
    check(alanBytes.size() == kBankDumpBytes, "Loaded Alan M Bank A for DSP sweep");
    std::vector<Patch> alanPatches;
    parseSysexStream(alanBytes.data(), alanBytes.size(), alanPatches);
    check(alanPatches.size() == 128, "128 Alan M Bank A patches ready for DSP sweep");
    allPatches.insert(allPatches.end(), alanPatches.begin(), alanPatches.end());
    check(allPatches.size() == 640, "640 total patches ready for native-cartridge DSP sweep");

    double worstPeak = 0.0;
    int nonFinite = 0;
    int silentNativeRuns = 0;
    int audibleNative48 = 0;
    constexpr double kRates[3] = { 44100.0, 48000.0, 96000.0 };

    {
        Atc1Engine eng;
        std::vector<float> bufL(256), bufR(256);
        for (int srIdx = 0; srIdx < 3; ++srIdx) {
            const double sr = kRates[srIdx];
            eng.prepare(sr);
            const int holdBlocks500 = static_cast<int>(std::ceil(0.5 * sr / 256.0));
            const int holdBlocks1500 = static_cast<int>(std::ceil(1.5 * sr / 256.0));
            for (size_t pi = 0; pi < allPatches.size(); ++pi) {
                const int nativeCart = std::clamp(allPatches[pi].get(ParamId::CartridgeType), 0, 3);
                const int cartEnd = (pi < allFactory.size()) ? 4 : nativeCart + 1;
                const int cartStart = (pi < allFactory.size()) ? 0 : nativeCart;
                for (int cart = cartStart; cart < cartEnd; ++cart) {
                    const bool isNative = (cart == nativeCart);
                    eng.reset();
                    eng.loadPatch(allPatches[pi], true);
                    eng.setParam(ParamId::CartridgeType, cart);
                    eng.noteOn(48, 110);
                    double localPeakL = 0.0;
                    double localPeakR = 0.0;
                    double sumL = 0.0;
                    double sumR = 0.0;
                    int frames = 0;
                    const int blocksFirst = isNative ? holdBlocks500 : 4;
                    for (int blk = 0; blk < blocksFirst; ++blk) {
                        eng.processBlock(bufL.data(), bufR.data(), nullptr, 256, 1.0f);
                        for (int i = 0; i < 256; ++i) {
                            const float lv = bufL[size_t(i)];
                            const float rv = bufR[size_t(i)];
                            if (!std::isfinite(lv) || !std::isfinite(rv)) {
                                ++nonFinite;
                                continue;
                            }
                            localPeakL = std::max(localPeakL, double(std::abs(lv)));
                            localPeakR = std::max(localPeakR, double(std::abs(rv)));
                            sumL += double(lv) * double(lv);
                            sumR += double(rv) * double(rv);
                            ++frames;
                        }
                    }
                    if (isNative && (localPeakL < 0.002 || localPeakR < 0.002)) {
                        const bool isPing501 = (allPatches[pi].sourceBank == 3 && allPatches[pi].sourceSlot == 116);
                        const bool isGlide509 = (allPatches[pi].sourceBank == 3 && allPatches[pi].sourceSlot == 124);
                        const int extBlocks = isGlide509 ? static_cast<int>(std::ceil(2.5 * sr / 256.0)) : holdBlocks1500;
                        if (isPing501) {
                            // 2600 #501 has no osc/noise; self-osc filter ping needs higher key + MW->E1 attack.
                            eng.reset();
                            eng.loadPatch(allPatches[pi], true);
                            eng.setParam(ParamId::CartridgeType, cart);
                            eng.setModWheel(1.0);
                            eng.noteOn(72, 127);
                            localPeakL = 0.0; localPeakR = 0.0; sumL = 0.0; sumR = 0.0; frames = 0;
                        }
                        const int startBlk = isPing501 ? 0 : blocksFirst;
                        for (int blk = startBlk; blk < extBlocks; ++blk) {
                            eng.processBlock(bufL.data(), bufR.data(), nullptr, 256, 1.0f);
                            for (int i = 0; i < 256; ++i) {
                                const float lv = bufL[size_t(i)];
                                const float rv = bufR[size_t(i)];
                                if (!std::isfinite(lv) || !std::isfinite(rv)) {
                                    ++nonFinite;
                                    continue;
                                }
                                localPeakL = std::max(localPeakL, double(std::abs(lv)));
                                localPeakR = std::max(localPeakR, double(std::abs(rv)));
                                sumL += double(lv) * double(lv);
                                sumR += double(rv) * double(rv);
                                ++frames;
                            }
                        }
                    }
                    eng.noteOff(48);
                    eng.processBlock(bufL.data(), bufR.data(), nullptr, 256, 1.0f);
                    worstPeak = std::max(worstPeak, std::max(localPeakL, localPeakR));
                    if (isNative) {
                        const double rmsL = std::sqrt(sumL / std::max(1, frames));
                        const double rmsR = std::sqrt(sumR / std::max(1, frames));
                        // Fine Brandy (B1#78) & Synthetic Reality (B1#80) use +36 ST osc pitch with low cutoff.
                        const bool isSoftMini = allPatches[pi].sourceBank == 0
                            && (allPatches[pi].sourceSlot == 77 || allPatches[pi].sourceSlot == 79);
                        const double peakFloor = isSoftMini ? 0.0005 : 0.002;
                        const bool ok = (localPeakL > peakFloor && localPeakR > peakFloor && rmsL > 1e-4 && rmsR > 1e-4);
                        if (!ok) {
                            ++silentNativeRuns;
                            std::printf("  SILENT [%zu] '%s' bank=%d slot=%d cart=%d @%.0f Hz: peakL=%.5f peakR=%.5f rmsL=%.6f rmsR=%.6f\n",
                                        pi, allPatches[pi].name.c_str(), allPatches[pi].sourceBank + 1,
                                        allPatches[pi].sourceSlot + 1, cart, sr,
                                        localPeakL, localPeakR, rmsL, rmsR);
                        } else if (srIdx == 1) {
                            ++audibleNative48;
                        }
                    }
                }
            }
        }
    }
    check(nonFinite == 0, "Zero NaNs/Infs across 640-patch native + 512x4 cartridge x 3-sample-rate sweep");
    check(worstPeak <= 1.0, "Worst-case peak across all 640 presets <= 0.0 dBFS");
    check(silentNativeRuns == 0, "All 640 patches produce audible L/R output at native cartridge across 44.1/48/96 kHz");
    std::printf("  640-patch sweep: worstPeak=%.4f (%.2f dBFS), audible48=%d/640, silentNativeRuns=%d, nonFinite=%d\n",
                worstPeak, 20.0 * std::log10(std::max(1e-6, worstPeak)), audibleNative48, silentNativeRuns, nonFinite);

    // 2. Quantitative 4-Cartridge Filter Slope, 2600 > 12 kHz Ceiling, Resonance Self-Oscillation & SEM Modes.
    {
        constexpr double sr = 48000.0;
        constexpr size_t N = 8192;

        auto renderTone = [&](int cart, int semMode, double fcHz, double testHz, double res, double amp, size_t totalN) {
            FilterCartridgeBank bank;
            bank.setSampleRate(sr);
            bank.setCartridge(cart);
            bank.reset();
            std::vector<float> buf(totalN);
            for (size_t i = 0; i < totalN; ++i) {
                const double x = amp * std::sin(2.0 * kPi * testHz * double(i) / sr);
                buf[i] = float(bank.process(x, fcHz, res, semMode, 0.0));
            }
            return buf;
        };

        // 2a. Slope & high-frequency rolloff at fc = 600 Hz, test tone = 2400 Hz (2 octaves above fc), res = 0.
        auto measureToneGain = [&](int cart, int semMode, double fcHz, double testHz, double res) {
            return dftMag(renderTone(cart, semMode, fcHz, testHz, res, 0.22, N), sr, testHz, N / 2) / 0.22;
        };

        const double gMini = measureToneGain(0, 0, 600.0, 2400.0, 0.0);
        const double gSem  = measureToneGain(1, 0, 600.0, 2400.0, 0.0);
        // Matched -3 dB corner (w3 = 400 Hz, above 303's 92 Hz forward HPF) at 4*w3 = 1600 Hz.
        const double gMiniAt4w3 = measureToneGain(0, 0, 400.0 / 0.434979, 1600.0, 0.0);
        const double g303At4w3  = measureToneGain(2, 0, 400.0 * 9.4766, 1600.0, 0.0);
        // SEM Q_min = 0.33 tracks 303 through 8*w3; compare at matched w3 = 200 Hz, 16*w3 = 3200 Hz.
        const double gSem16  = measureToneGain(1, 0, 200.0 / 0.36967, 3200.0, 0.0);
        const double g303_16 = measureToneGain(2, 0, 200.0 * 9.4766, 3200.0, 0.0);
        // 4-pole -3 dB is 0.435*fc (~8.7 kHz at 20 kHz); flat 4072 gives ~0.893 vs ~1.089 with old 1.8 kHz tilt.
        const double g2600Flat = measureToneGain(3, 0, 20000.0, 5000.0, 0.0)
                               / std::max(1e-6, measureToneGain(3, 0, 20000.0, 200.0, 0.0));
        std::printf("  Rolloff gains: SEM/MINI(600->2.4k)=%.4f/%.4f, 303/MINI(4*w3)=%.4f/%.4f, SEM/303(16*w3)=%.4f/%.4f, 2600(5k/200)=%.4f\n",
                    gSem, gMini, g303At4w3, gMiniAt4w3, gSem16, g303_16, g2600Flat);
        check(gSem > gMini * 5.0, "SEM 12 dB/oct passes distinctly more 2-oct energy than MINI 24 dB/oct");
        check(gSem16 > g303_16 * 1.15, "SEM 12 dB/oct rolls off more gently than 303 at 16*w3");
        check(g303At4w3 > gMiniAt4w3 * 2.0, "303 ~18 dB/oct knee passes distinctly more 4*w3 energy than MINI 24 dB/oct");
        check(g2600Flat >= 0.80 && g2600Flat <= 1.02, "2600 Res=0 passband stays flat without artificial 1.8 kHz tilt");

        // 2b. 2600 opens cleanly past 12 kHz (fixing vintage 4072 12 kHz ceiling bug).
        const double g2600Hi = measureToneGain(3, 0, cutoffParamToHz(127.0), 15000.0, 0.0);
        check(g2600Hi > 0.55, "2600 cartridge opens cleanly past 12 kHz (15 kHz gain > 0.55)");

        // 2c. Authentic uncompensated 2600 4072 passband drop under resonance (no dual-gang bass boost).
        const double bass2600Res0  = measureToneGain(3, 0, 1200.0, 150.0, 0.0);
        const double bass2600Res90 = measureToneGain(3, 0, 1200.0, 150.0, 90.0);
        check(bass2600Res90 < bass2600Res0 * 0.45, "2600 drops passband gain authentically under resonance");

        // 2d. Pitch-tracking self-oscillation above threshold: MINI (~100), 2600 (~113), 303 (~116); SEM at threshold.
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

        for (int cart : { 0, 3 }) {
            double f1 = 0.0, f2 = 0.0;
            const double rms1 = measureSelfOsc(cart, 440.0, 118.0, f1);
            const double rms2 = measureSelfOsc(cart, 880.0, 118.0, f2);
            const double ratio = f1 > 10.0 ? (f2 / f1) : 0.0;
            std::printf("  Cart %s self-osc @ Res=118: rms=%.3f, f(440)=%.1f Hz, f(880)=%.1f Hz, ratio=%.3f\n",
                        kCartridgeShort[size_t(cart)], rms1, f1, f2, ratio);
            check(rms1 > 0.05 && rms2 > 0.05, "MINI/2600 self-oscillate strongly above threshold");
            check(ratio > 1.85 && ratio < 2.15, "Self-oscillation tracks 1-octave pitch change");
            if (cart == 3) {
                check(f1 >= 410.0 && f1 <= 460.0 && rms1 < 0.35,
                      "2600 self-oscillation tunes near fc with balanced amplitude");
                for (double fcHi : { 4000.0, 7040.0 }) {
                    double fHi = 0.0;
                    const double rmsHi = measureSelfOsc(3, fcHi, 118.0, fHi);
                    const double centsHi = fHi > 20.0 ? (1200.0 * std::log2(fHi / fcHi)) : -999.0;
                    check(rmsHi > 0.05 && std::abs(centsHi) < 80.0,
                          "2600 HF self-oscillation holds and tracks near fc");
                }
            }
        }
        {
            // 303 forward 92 Hz HPF sets k_crit(440 Hz)=23.57 > k_max=23.0; verify HF self-osc and LF stability.
            double f880 = 0.0, f1760 = 0.0, f7040 = 0.0, fLow100 = 0.0, fLow440 = 0.0;
            const double rms880 = measureSelfOsc(2, 880.0, 120.0, f880);
            const double rms1760 = measureSelfOsc(2, 1760.0, 120.0, f1760);
            const double ratio303 = f880 > 10.0 ? (f1760 / f880) : 0.0;
            const double rms7040 = measureSelfOsc(2, 7040.0, 122.0, f7040);
            const double cents7040 = f7040 > 20.0 ? (1200.0 * std::log2(f7040 / 7040.0)) : -999.0;
            const double rmsLow100 = measureSelfOsc(2, 100.0, 127.0, fLow100);
            const double rmsLow440 = measureSelfOsc(2, 440.0, 127.0, fLow440);
            std::printf("  Cart 303 self-osc @ Res=120/122: rms=%.3f/%.3f, f(880)=%.1f, f(1760)=%.1f (ratio=%.3f), f(7040)=%.1f (%.1fc), LF100/440=%.5f/%.5f\n",
                        rms880, rms1760, f880, f1760, ratio303, f7040, cents7040, rmsLow100, rmsLow440);
            check(rms880 > 0.03 && rms1760 > 0.05 && rms7040 > 0.05,
                  "303 self-oscillates cleanly at 880/1760/7040 Hz above Res=120");
            check(ratio303 > 1.85 && ratio303 < 2.15, "303 HF self-oscillation tracks 1-octave pitch change");
            check(std::abs(cents7040) < 80.0, "303 7040 Hz self-oscillation stays within +/-80 cents of w_osc");
            check(rmsLow100 < 0.005 && rmsLow440 < 0.01,
                  "303 stays free of subsonic/LF self-oscillation at 100/440 Hz, Res=127");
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

        // TB-303 Res 120->127 pitch stability, P268-like flat 34..204 Hz passband, and no 8 Hz LF boom.
        {
            double f120 = 0.0, f127 = 0.0;
            measureSelfOsc(2, 1760.0, 120.0, f120);
            measureSelfOsc(2, 1760.0, 127.0, f127);
            const double cents = (f120 > 20.0 && f127 > 20.0) ? (1200.0 * std::log2(f127 / f120)) : -999.0;
            const double g136 = std::max(1e-6, measureToneGain(2, 0, 3200.0, 136.0, 45.0));
            const double db34  = 20.0 * std::log10(std::max(1e-6, measureToneGain(2, 0, 3200.0, 34.0, 45.0)) / g136);
            const double db102 = 20.0 * std::log10(std::max(1e-6, measureToneGain(2, 0, 3200.0, 102.0, 45.0)) / g136);
            const double db204 = 20.0 * std::log10(std::max(1e-6, measureToneGain(2, 0, 3200.0, 204.0, 45.0)) / g136);
            // Use 1 s (4 exact 8 Hz cycles in the second half) so the low-frequency DFT settles without leakage.
            const auto buf303_8 = renderTone(2, 0, 1000.0, 8.0, 127.0, 0.22, 48000);
            const double g8At127 = dftMag(buf303_8, sr, 8.0, 24000) / 0.22;
            const double g100At0 = measureToneGain(2, 0, 1000.0, 100.0, 0.0);
            std::printf("  303 Res 120->127 drift=%.1fc, 34/102/204 rel 136Hz=%+.2f/%+.2f/%+.2f dB, 8Hz@127=%.4f vs 100Hz@0=%.4f\n",
                        cents, db34, db102, db204, g8At127, g100At0);
            check(std::abs(cents) < 120.0, "303 self-osc pitch stays within +/-120 cents across Res 120->127");
            check(std::abs(db34) <= 2.5 && std::abs(db102) <= 2.5 && std::abs(db204) <= 2.5,
                  "303 Res=45 passband stays within +/-2.5 dB across 34..204 Hz relative to 136 Hz");
            check(g8At127 < g100At0, "303 8 Hz gain at Res=127 stays below 100 Hz Res=0 reference (no LF boom)");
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

        // 2g. Nonlinear fidelity: SEM h3 & Res=0 flatness, MINI 1:1 saturation & 15.4 Hz HPF,
        // extreme-drive NR bounds, and X-Mod -> VCF / hot-mix VCA bounds.
        {
            const auto semHi = renderTone(1, SemSvfCartridge::LP, 500.0, 500.0, 127.0, 0.80, 48000);
            const double semH1 = std::max(1e-9, dftMag(semHi, sr, 500.0, 24000));
            const double semH3Db = 20.0 * std::log10(std::max(1e-12, dftMag(semHi, sr, 1500.0, 24000)) / semH1);
            check(semH3Db < -32.0, "SEM LP h3 stays below -32 dB at fc=500 Hz, Res=127, a=0.80");

            const auto semLowA = renderTone(1, SemSvfCartridge::LP, 2000.0, 200.0, 0.0, 0.05, 19200);
            const auto semHiA  = renderTone(1, SemSvfCartridge::LP, 2000.0, 200.0, 0.0, 0.80, 19200);
            const double semG05 = std::max(1e-9, dftMag(semLowA, sr, 200.0, 9600) / 0.05);
            const double semG80 = std::max(1e-9, dftMag(semHiA, sr, 200.0, 9600) / 0.80);
            const double semDroopDb = 20.0 * std::log10(semG80 / semG05);
            check(std::abs(semDroopDb) < 0.15, "SEM Res=0 passband gain shows no fbComp droop at a=0.80 vs 0.05");

            const auto miniSat = renderTone(0, 0, 1000.0, 100.0, 0.0, 0.90, 19200);
            const double miniH1 = std::max(1e-9, dftMag(miniSat, sr, 100.0, 9600));
            const double miniH3Db = 20.0 * std::log10(std::max(1e-12, dftMag(miniSat, sr, 300.0, 9600)) / miniH1);
            check(miniH3Db > -26.0, "MINI 1:1 ladder stages saturate with h3 > -26 dB at a=0.90, Res=0");

            const auto mini15 = renderTone(0, 0, 2000.0, 15.4, 0.0, 0.22, 48000);
            const auto mini200 = renderTone(0, 0, 2000.0, 200.0, 0.0, 0.22, 48000);
            const double miniHpRatio = dftMag(mini15, sr, 15.4, 24000) / std::max(1e-9, dftMag(mini200, sr, 200.0, 24000));
            check(miniHpRatio >= 0.55 && miniHpRatio <= 0.82, "MINI 15.39 Hz coupling HPF attenuates 15.4 Hz near -3 dB");
            std::printf("  SEM h3=%.2f dB, Res=0 droop=%+.3f dB; MINI h3=%.2f dB, 15.4/200Hz=%.4f\n",
                        semH3Db, semDroopDb, miniH3Db, miniHpRatio);

            for (int cart = 0; cart < 4; ++cart) {
                FilterCartridgeBank bank;
                bank.setSampleRate(44100.0);
                bank.setCartridge(cart);
                bank.reset();
                bool ok = true;
                for (int i = 0; i < 256; ++i) {
                    const double x = (i & 1) == 0 ? 2.8 : -2.8;
                    const double y = bank.process(x, 20000.0, 127.0, 0, 0.0);
                    if (!std::isfinite(y) || std::abs(y) >= 20.0) {
                        ok = false;
                        break;
                    }
                }
                check(ok, "Cartridge stays finite and bounded under extreme +/-2.8 drive at 20 kHz, Res=127");
                const double yNan = bank.process(0.1, std::numeric_limits<double>::quiet_NaN(), 127.0, 0, 0.0);
                check(std::isfinite(yNan) && std::isfinite(bank.process(0.1, 1000.0, 127.0, 0, 0.0)),
                      "Cartridge stays finite on NaN cutoff and recovers on finite cutoff");
            }

            auto checkEnginePeak = [](const Patch& patch, int note) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                eng.loadPatch(patch, true);
                eng.noteOn(note, 127);
                constexpr int kLen = 4096;
                std::vector<float> bufL(kLen), bufR(kLen);
                eng.processBlock(bufL.data(), bufR.data(), nullptr, kLen, 1.0f);
                float peak = 0.0f;
                for (int i = 0; i < kLen; ++i) {
                    const float lv = bufL[size_t(i)];
                    const float rv = bufR[size_t(i)];
                    if (!std::isfinite(lv) || !std::isfinite(rv)) return false;
                    peak = std::max(peak, std::max(std::abs(lv), std::abs(rv)));
                }
                return peak > 0.01f && peak <= 1.0f;
            };
            for (int cart = 0; cart < 4; ++cart) {
                Patch px = makeInitPatch(cart);
                px.set(ParamId::Osc1Tri, 1); px.set(ParamId::Osc1Saw, 0); px.set(ParamId::Osc1Pul, 0);
                px.set(ParamId::Osc2Tri, 1); px.set(ParamId::Osc2Saw, 0); px.set(ParamId::Osc2Pul, 0);
                px.set(ParamId::Osc2Freq, 34); // A4 + 34 ST = ~3136 Hz triangle modulator
                px.set(ParamId::Mix1, 127); px.set(ParamId::Mix2, 0);
                px.set(ParamId::VcfCutoff, 72); px.set(ParamId::VcfResonance, 64);
                px.set(ParamId::Env1Amount, 0);
                px.set(ParamId::Env2Attack, 0); px.set(ParamId::Env2Sustain, 127);
                px.set(ParamId::XModDest, 2); px.set(ParamId::XModAmount, 127);
                check(checkEnginePeak(px, 69), "X-Mod -> VCF stays finite, audible, and <= 0.0 dBFS");

                Patch ph = makeInitPatch(cart);
                ph.set(ParamId::Mix1, 127); ph.set(ParamId::Mix2, 127);
                ph.set(ParamId::VcfCutoff, 72); ph.set(ParamId::VcfResonance, 120);
                ph.set(ParamId::Env2Attack, 0); ph.set(ParamId::Env2Sustain, 127);
                ph.set(ParamId::PatchVolume, 127);
                check(checkEnginePeak(ph, 48), "Hot resonant Mix1=Mix2=127 stays finite, audible, and <= 0.0 dBFS");
            }

            // 2600 4072 Q17 shared-bus common-mode H2 is stronger at LF (I_0*R2 ~ V_T) than HF (I_0*R2 >> V_T).
            auto h2DbFor = [&](double fcHz, double toneHz) {
                const auto b = renderTone(3, 0, fcHz, toneHz, 0.0, 0.40, 24000);
                const double h1 = std::max(1e-9, dftMag(b, sr, toneHz, 12000));
                return 20.0 * std::log10(std::max(1e-12, dftMag(b, sr, toneHz * 2.0, 12000)) / h1);
            };
            const double f2600H2Lo = h2DbFor(440.0, 220.0);
            const double f2600H2Hi = h2DbFor(10000.0, 5000.0);
            check(f2600H2Lo > f2600H2Hi + 12.0, "2600 Q17 shared-bus H2 is distinctly stronger at LF than HF");
        }
    }

    // 3. 303 CC 119 Accent Macro: punch, decay clamp toward ~200 ms, leaky "wow" accumulation/reset, and MINI isolation.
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

        auto tailCutoff = [](int accent) {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch p = makeInitPatch(2);
            p.set(ParamId::VcfCutoff, 28);
            p.set(ParamId::Env1Attack, 0);
            p.set(ParamId::Env1Decay, 80);
            p.set(ParamId::Env1Sustain, 0);
            p.set(ParamId::Env1Amount, 100);
            p.set(ParamId::Accent303, accent);
            eng.loadPatch(p, true);
            eng.noteOn(40, 127);
            std::vector<float> l(7200), r(7200); // 150 ms (mid-decay: 0.186 s clamped vs 2.07 s raw)
            eng.processBlock(l.data(), r.data(), nullptr, 7200, 1.0f);
            return eng.lastCutoffHz();
        };
        check(tailCutoff(127) < tailCutoff(0) * 0.50, "303 Accent clamps long ENV 1 decay toward ~200 ms");

        Atc1Engine wowEng;
        wowEng.prepare(48000.0);
        Patch pw = makeInitPatch(2);
        pw.set(ParamId::VcfCutoff, 36);
        pw.set(ParamId::VcfResonance, 100);
        pw.set(ParamId::Env1Attack, 0);
        pw.set(ParamId::Env1Decay, 20);
        pw.set(ParamId::Env1Sustain, 0);
        pw.set(ParamId::Env1Amount, 60);
        pw.set(ParamId::Accent303, 127);
        std::vector<float> wl(3360), wr(3360);
        wowEng.loadPatch(pw, true);
        wowEng.noteOn(40, 127);
        wowEng.processBlock(wl.data(), wr.data(), nullptr, 256, 1.0f);
        const double fcNote1 = wowEng.lastCutoffHz();
        wowEng.processBlock(wl.data(), wr.data(), nullptr, 3360, 1.0f);
        wowEng.noteOff(40);
        wowEng.noteOn(40, 127);
        wowEng.processBlock(wl.data(), wr.data(), nullptr, 256, 1.0f);
        const double fcNote2 = wowEng.lastCutoffHz();
        wowEng.noteOff(40);
        wowEng.loadPatch(pw, true);
        wowEng.noteOn(40, 127);
        wowEng.processBlock(wl.data(), wr.data(), nullptr, 256, 1.0f);
        const double fcReset = wowEng.lastCutoffHz();
        check(fcNote2 > fcNote1 * 1.05 && std::abs(fcReset - fcNote1) < 0.5,
              "303 Accent leaky-capacitor wow accumulates on rapid notes and clears on reset");

        auto renderMini = [](int accent) {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch p = makeInitPatch(0);
            p.set(ParamId::Accent303, accent);
            eng.loadPatch(p, true);
            eng.noteOn(48, 110);
            std::vector<float> l(512), r(512);
            eng.processBlock(l.data(), r.data(), nullptr, 512, 1.0f);
            return l;
        };
        check(renderMini(0) == renderMini(127), "CC 119 Accent is an exact no-op on non-303 cartridges");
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

        // Real-time CPU factor benchmark (5 seconds of audio per cartridge at 48 kHz).
        {
            Atc1Engine bench;
            bench.prepare(48000.0);
            std::vector<float> l(512), r(512);
            constexpr int totalSamples = 240000; // 5 s
            for (int cart = 0; cart < 4; ++cart) {
                bench.reset();
                bench.loadPatch(makeInitPatch(cart), true);
                bench.noteOn(48, 110);
                const auto t0 = std::chrono::steady_clock::now();
                for (int n = 0; n < totalSamples; n += 512) {
                    bench.processBlock(l.data(), r.data(), nullptr, 512, 1.0f);
                }
                const auto t1 = std::chrono::steady_clock::now();
                const double elapsedSec = std::chrono::duration<double>(t1 - t0).count();
                const double cpuPct = (elapsedSec / 5.0) * 100.0;
                std::printf("  CPU benchmark %s (5s @ 48 kHz): %.3fs wall (%.2f%% single-core real-time)\n",
                            kCartridgeShort[size_t(cart)], elapsedSec, cpuPct);
                check(cpuPct < 25.0, "Real-time CPU load comfortably under 25% of one core");
            }
        }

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

        // Regression: shared FilterCartridgeBank::processOversampled suppresses mixer/VCA and X-Mod -> VCF foldback.
        {
            constexpr double kFs = 44100.0;
            FilterCartridgeBank bank;
            bank.setSampleRate(kFs);
            bank.setCartridge(1); // SEM
            bank.reset();
            auto preSat = [](double xs) noexcept { return 2.8 * (fastTanh(xs * (1.05 / 2.8) + 0.015) - 0.0149988751); };
            auto postSat = [](double yf) noexcept {
                const double v = 1.35 * fastTanh(yf * (1.0 / 1.35));
                return 0.94 * fastTanh(v * (1.0 / 0.94));
            };
            std::vector<float> vcaBuf(16384 + 2048), xmodBuf(16384 + 2048);
            for (size_t i = 0; i < vcaBuf.size(); ++i) {
                const double x = 2.0 * std::sin(2.0 * kPi * 13000.0 * double(i) / kFs);
                vcaBuf[i] = float(bank.processOversampled(
                    x, 0.0, false, 0.0, SemSvfCartridge::LP, 0.0,
                    preSat, [](double) noexcept { return 25000.0; }, postSat));
            }
            const double vcaAliasDb = 20.0 * std::log10(
                std::max(1e-12, dftMag(vcaBuf, kFs, 5100.0, 2048))
                / std::max(1e-9, dftMag(vcaBuf, kFs, 13000.0, 2048)));
            check(vcaAliasDb < -55.0, "Oversampled mixer/VCA rejects 13 kHz 3rd-harmonic alias (< -55 dB)");

            bank.reset();
            for (size_t i = 0; i < xmodBuf.size(); ++i) {
                const double car = 0.5 * std::sin(2.0 * kPi * 5000.0 * double(i) / kFs);
                const double mod = std::sin(2.0 * kPi * 13000.0 * double(i) / kFs);
                xmodBuf[i] = float(bank.processOversampled(
                    car, mod, true, 24.0, SemSvfCartridge::LP, 0.0,
                    [](double xs) noexcept { return xs; },
                    [](double ms) noexcept { return cutoffParamToHz(92.0 + ms * 48.0); },
                    [](double yf) noexcept { return yf; }));
            }
            // At 1x SR, fc + 2*fm = 31 kHz folds to 13.1 kHz; 4x oversampling removes it in the half-band stopband.
            const double xmodAliasDb = 20.0 * std::log10(
                std::max(1e-12, dftMag(xmodBuf, kFs, 13100.0, 2048))
                / std::max(1e-9, dftMag(xmodBuf, kFs, 5000.0, 2048)));
            check(xmodAliasDb < -50.0, "Oversampled X-Mod -> VCF rejects 31 kHz -> 13.1 kHz foldback (< -50 dB)");
            // Toggling X-Mod -> VCF off resets xmodResampler_ so re-enabling with zero input yields exact 0.0.
            bank.processOversampled(
                0.0, 99.0, false, 0.0, SemSvfCartridge::LP, 0.0,
                [](double xs) noexcept { return xs; },
                [](double) noexcept { return 1000.0; },
                [](double yf) noexcept { return yf; });
            double maxLeakedMs = 0.0;
            bank.processOversampled(
                0.0, 0.0, true, 0.0, SemSvfCartridge::LP, 0.0,
                [](double xs) noexcept { return xs; },
                [&](double ms) noexcept { maxLeakedMs = std::max(maxLeakedMs, std::abs(ms)); return 1000.0; },
                [](double yf) noexcept { return yf; });
            std::printf("  Alias rejection: mixer/VCA=%.1f dB, X-Mod->VCF=%.1f dB, xmodResetLeak=%.1e\n",
                        vcaAliasDb, xmodAliasDb, maxLeakedMs);
            check(maxLeakedMs == 0.0, "Disabling X-Mod -> VCF resets modulator resampler cleanly");
        }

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

        // Regression: hard sync suppresses aliasing spike for saw, pulse, and triangle.
        auto syncAsrDb = [](int midiNote, double f1, int osc2Semi, bool isTri, bool isPulse) {
            constexpr int kN = 16384, kWarm = 2048;
            constexpr double sr = 48000.0;
            Atc1Engine eng; eng.prepare(sr);
            eng.setParam(ParamId::Mix1, 0); eng.setParam(ParamId::Mix2, 100);
            eng.setParam(ParamId::Osc1Saw, 1);
            eng.setParam(ParamId::Osc2Saw, (!isTri && !isPulse) ? 1 : 0);
            eng.setParam(ParamId::Osc2Pul, isPulse ? 1 : 0);
            eng.setParam(ParamId::Osc2Tri, isTri ? 1 : 0);
            if (isPulse) eng.setParam(ParamId::Osc2Pw, 60);
            eng.setParam(ParamId::Osc2Mode, 1); eng.setParam(ParamId::Osc2Freq, osc2Semi);
            eng.setParam(ParamId::VcfCutoff, 127); eng.setParam(ParamId::VcfResonance, 0);
            eng.setParam(ParamId::Env2Attack, 0); eng.setParam(ParamId::Env2Sustain, 127);
            eng.noteOn(midiNote, 100);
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
                const double near = std::round(f / f1) * f1;
                const bool isHarm = near >= f1 && std::abs(f - near) < 25.0;
                if (isHarm) sigP += pwr;
                if (!isHarm) alP += pwr;
            }
            return 10.0 * std::log10(alP / std::max(sigP, 1e-18));
        };
        check(syncAsrDb(81, 880.0, 19, false, false) < -33.0 && syncAsrDb(81, 880.0, 19, false, true) < -34.0,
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

        // Regression (ATC1-001): inverted ENV 1/3 velocity scales the downward dip, not resting level.
        {
            auto measureInvEnv1 = [](const Patch& p, int vel) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                eng.loadPatch(p, true);
                std::vector<float> l(256), r(256);
                eng.processBlock(l.data(), r.data(), nullptr, 16, 1.0f);
                const double fcIdle = eng.lastCutoffHz();
                eng.noteOn(48, vel);
                eng.processBlock(l.data(), r.data(), nullptr, 1, 1.0f);
                const double fcStart = eng.lastCutoffHz();
                double fcMin = fcStart;
                for (int blk = 0; blk < 120; ++blk) {
                    eng.processBlock(l.data(), r.data(), nullptr, 256, 1.0f);
                    fcMin = std::min(fcMin, eng.lastCutoffHz());
                }
                eng.noteOff(48);
                for (int blk = 0; blk < 200; ++blk) {
                    eng.processBlock(l.data(), r.data(), nullptr, 256, 1.0f);
                }
                return std::array<double, 3>{ fcIdle, fcStart, fcMin };
            };

            Patch pInv1 = makeInitPatch(0);
            pInv1.set(ParamId::VcfCutoff, 24);
            pInv1.set(ParamId::VcfKeytrack, 0);
            pInv1.set(ParamId::Env1Amount, 127);
            pInv1.set(ParamId::Env1VelSens, 127);
            pInv1.set(ParamId::Env1Attack, 40);
            pInv1.set(ParamId::Env1Decay, 20);
            pInv1.set(ParamId::Env1Sustain, 0);
            pInv1.set(ParamId::Env1Release, 0);
            pInv1.set(ParamId::Env1Invert, 1);

            const auto soft1 = measureInvEnv1(pInv1, 32);
            const auto loud1 = measureInvEnv1(pInv1, 127);
            check(std::abs(soft1[1] - loud1[1]) / std::max(1.0, loud1[1]) < 0.02
                      && std::abs(soft1[1] - soft1[0]) / std::max(1.0, soft1[0]) < 0.02,
                  "Inverted ENV 1 note-on starting cutoff matches idle across velocities");
            check(soft1[2] > loud1[2] * 4.0,
                  "Inverted ENV 1 dips less deeply at vel=32 than vel=127");

            auto measureRestAfterRelease = [](const Patch& p, int vel) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                eng.loadPatch(p, true);
                std::vector<float> l(256), r(256);
                eng.noteOn(48, vel);
                for (int blk = 0; blk < 40; ++blk) eng.processBlock(l.data(), r.data(), nullptr, 256, 1.0f);
                eng.noteOff(48);
                for (int blk = 0; blk < 200; ++blk) eng.processBlock(l.data(), r.data(), nullptr, 256, 1.0f);
                return eng.lastCutoffHz();
            };
            const double restSoft = measureRestAfterRelease(pInv1, 32);
            const double restLoud = measureRestAfterRelease(pInv1, 127);
            check(std::abs(restSoft - restLoud) / std::max(1.0, restLoud) < 0.02,
                  "Inverted ENV 1 resting cutoff after release matches across velocities");

            if (allFactory.size() >= 167) {
                const Patch& p167 = allFactory[166];
                if (p167.get(ParamId::Env1Invert) != 0 && p167.get(ParamId::Env1VelSens) > 0) {
                    const auto fSoft = measureInvEnv1(p167, 32);
                    const auto fLoud = measureInvEnv1(p167, 127);
                    check(std::abs(fSoft[1] - fLoud[1]) / std::max(1.0, fLoud[1]) < 0.05 && fSoft[2] > fLoud[2] * 1.5,
                          "Factory P167 inverted ENV 1 keeps resting cutoff fixed and scales dip with velocity");
                }
            }

            // Inverted ENV 3 -> OSC 1 Level (dest 3): start and resting RMS match across velocities, dip scales.
            auto measureInvEnv3 = [](int vel) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch p = makeInitPatch(0);
                p.set(ParamId::Osc1Tri, 1); p.set(ParamId::Osc1Saw, 0);
                p.set(ParamId::Mix1, 0); p.set(ParamId::Mix2, 0);
                p.set(ParamId::VcfCutoff, 127); p.set(ParamId::VcfResonance, 0);
                p.set(ParamId::Env2Attack, 0); p.set(ParamId::Env2Sustain, 127); p.set(ParamId::Env2Release, 127);
                p.set(ParamId::Env2VelSens, 0);
                p.set(ParamId::Env3Dest, 3);
                p.set(ParamId::Env3Amount, 127);
                p.set(ParamId::Env3VelSens, 127);
                p.set(ParamId::Env3Attack, 55);
                p.set(ParamId::Env3Decay, 20);
                p.set(ParamId::Env3Sustain, 127);
                p.set(ParamId::Env3Release, 0);
                p.set(ParamId::Env3Invert, 1);
                eng.loadPatch(p, true);
                eng.noteOn(60, vel);
                std::vector<float> l(4096), r(4096);
                eng.processBlock(l.data(), r.data(), nullptr, 256, 1.0f);
                const double startRms = rmsOf(l, 64, 256);
                double minRms = startRms;
                for (int blk = 0; blk < 30; ++blk) {
                    eng.processBlock(l.data(), r.data(), nullptr, 2048, 1.0f);
                    minRms = std::min(minRms, rmsOf(l, 0, 2048));
                }
                eng.noteOff(60);
                eng.processBlock(l.data(), r.data(), nullptr, 4096, 1.0f);
                eng.processBlock(l.data(), r.data(), nullptr, 4096, 1.0f);
                const double restRms = rmsOf(l, 2048, 4096);
                return std::array<double, 3>{ startRms, minRms, restRms };
            };
            const auto e3Soft = measureInvEnv3(32);
            const auto e3Loud = measureInvEnv3(127);
            check(std::abs(e3Soft[0] - e3Loud[0]) / std::max(1e-6, e3Loud[0]) < 0.05,
                  "Inverted ENV 3 starting mod level matches across velocities");
            check(e3Soft[1] > e3Loud[1] * 3.0,
                  "Inverted ENV 3 dips less deeply at vel=32 than vel=127");
            check(std::abs(e3Soft[2] - e3Loud[2]) / std::max(1e-6, e3Loud[2]) < 0.05,
                  "Inverted ENV 3 resting mod level after release matches across velocities");
        }

        // Regression (ATC1-002): LFO 2 clock sync advances when host reports playing with unavailable PPQ (-1.0).
        {
            Atc1Engine eng;
            eng.prepare(48000.0);
            Patch p = makeInitPatch(0);
            p.set(ParamId::VcfCutoff, 64);
            p.set(ParamId::VcfKeytrack, 0);
            p.set(ParamId::Env1Amount, 0);
            p.set(ParamId::Lfo2ClockSync, 3); // 1/4 note = 2 Hz @ 120 BPM
            p.set(ParamId::Lfo2Wave, 0);      // Triangle (starts at 0.0)
            p.set(ParamId::Lfo2Dest, 7);      // VCF Cutoff
            p.set(ParamId::Lfo2Depth, 80);
            eng.loadPatch(p, true);
            eng.noteOn(48, 100);
            std::vector<float> bl(512), br(512);
            double fcFirst = 0.0;
            double fcPeak = 0.0;
            for (int blk = 0; blk < 16; ++blk) {
                eng.setHostTransport(true, -1.0, 120.0);
                eng.processBlock(bl.data(), br.data(), nullptr, 512, 1.0f);
                if (blk == 0) fcFirst = eng.lastCutoffHz();
                fcPeak = std::max(fcPeak, eng.lastCutoffHz());
            }
            check(fcPeak > fcFirst * 2.5,
                  "LFO 2 clock sync advances across blocks when host PPQ is unavailable (-1.0)");
        }

        // Regression (ATC1-003): Clock-synced LFO 2 Random (S&H) updates on cycle wraps inside syncPhase().
        {
            // Direct unit check: wrap occurring in syncPhase (phase stopped at ~0.99) triggers a new sample;
            // wrap already handled by process() does not double-step on the subsequent syncPhase call.
            Atc1Lfo lfo;
            lfo.setSampleRate(48000.0);
            lfo.reset(0x123456u);
            lfo.syncPhase(0.0);
            double prev = lfo.process(2.0, 5);
            int changes = 0;
            for (int beat = 1; beat <= 4; ++beat) {
                lfo.syncPhase(double(beat) - 0.01);
                for (int i = 0; i < 120; ++i) (void)lfo.process(2.0, 5); // ends near 0.995 (no wrap)
                lfo.syncPhase(double(beat));
                const double cur = lfo.process(2.0, 5);
                if (cur != prev) ++changes;
                prev = cur;
            }
            check(changes == 4, "Atc1Lfo::syncPhase updates Random (S&H) on every beat wrap missed by process()");

            lfo.syncPhase(4.999);
            const double beforeWrap = lfo.process(2.0, 5);
            double afterProcessWrap = beforeWrap;
            for (int i = 0; i < 64; ++i) afterProcessWrap = lfo.process(2.0, 5);
            lfo.syncPhase(5.002);
            const double afterSync = lfo.process(2.0, 5);
            check(afterProcessWrap != beforeWrap && afterSync == afterProcessWrap,
                  "Atc1Lfo::syncPhase avoids double-stepping Random (S&H) after process() wrap");

            // Engine integration: (a) onMidiClockTick() at 119.5 BPM effective spacing (24 ticks/beat).
            Atc1Engine clkEng;
            clkEng.prepare(48000.0);
            Patch pc = makeInitPatch(0);
            pc.set(ParamId::VcfCutoff, 64); pc.set(ParamId::VcfKeytrack, 0); pc.set(ParamId::Env1Amount, 0);
            pc.set(ParamId::Lfo2ClockSync, 3); pc.set(ParamId::Lfo2Wave, 5);
            pc.set(ParamId::Lfo2Dest, 7); pc.set(ParamId::Lfo2Depth, 80);
            clkEng.loadPatch(pc, true);
            clkEng.noteOn(48, 100);
            clkEng.onMidiClockStart();
            std::vector<float> bl(1024), br(1024);
            double prevFc = 0.0;
            int clkBeatChanges = 0;
            constexpr int kTicksPerBeat = 24;
            const double samplesPerTick = 48000.0 * 60.0 / (119.5 * double(kTicksPerBeat));
            double tickSampleAcc = 0.0;
            int totalRendered = 0;
            for (int beat = 0; beat < 5; ++beat) {
                for (int t = 0; t < kTicksPerBeat; ++t) {
                    tickSampleAcc += samplesPerTick;
                    const int target = int(std::llround(tickSampleAcc));
                    const int step = std::max(1, target - totalRendered);
                    clkEng.processBlock(bl.data(), br.data(), nullptr, std::min(step, int(bl.size())), 1.0f);
                    totalRendered += std::min(step, int(bl.size()));
                    clkEng.onMidiClockTick();
                }
                clkEng.processBlock(bl.data(), br.data(), nullptr, 16, 1.0f);
                totalRendered += 16;
                const double fc = clkEng.lastCutoffHz();
                if (beat > 0 && std::abs(fc - prevFc) > 1.0) ++clkBeatChanges;
                prevFc = fc;
            }
            check(clkBeatChanges == 4,
                  "MIDI-clock-synced LFO 2 Random (S&H) updates on every beat at 119.5 BPM");

            // Engine integration: (b) setHostTransport() jumping across integer beat boundaries from 0.98 -> 1.00.
            Atc1Engine hostEng;
            hostEng.prepare(48000.0);
            hostEng.loadPatch(pc, true);
            hostEng.noteOn(48, 100);
            int hostBeatChanges = 0;
            double prevHostFc = 0.0;
            for (int beat = 0; beat < 5; ++beat) {
                hostEng.setHostTransport(true, double(beat), 120.0);
                hostEng.processBlock(bl.data(), br.data(), nullptr, 16, 1.0f);
                const double fc = hostEng.lastCutoffHz();
                if (beat > 0 && std::abs(fc - prevHostFc) > 1.0) ++hostBeatChanges;
                prevHostFc = fc;
                hostEng.setHostTransport(true, double(beat) + 0.98, 120.0);
                hostEng.processBlock(bl.data(), br.data(), nullptr, 128, 1.0f);
            }
            check(hostBeatChanges == 4,
                  "Host-transport-synced LFO 2 Random (S&H) updates on every beat boundary");
        }

        // Regression (ATC1-004): hard-sync OSC 2 triangle ASR at f1=1760 Hz, ratios 3.0 & 4.0 (48 kHz).
        {
            const double triAsr3 = syncAsrDb(93, 1760.0, 19, true, false);
            const double triAsr4 = syncAsrDb(93, 1760.0, 24, true, false);
            std::printf("  Hard-sync Tri ASR @ 1760 Hz: ratio~3=%.2f dB, ratio=4=%.2f dB\n", triAsr3, triAsr4);
            check(triAsr3 < -42.0 && triAsr4 < -41.0,
                  "Hard-sync OSC 2 Triangle ASR suppressed below -42/-41 dB at f1=1760 Hz");
        }
    }

    // 9. Multi-Voice Analog Unison (Fundamental Stability dipDb, 2-Voice Pan, Stereo Width) & 24-Voice Polyphony.
    {
        openam_unison::Settings defSettings;
        check(defSettings.model == 1, "openam_unison::Settings defaults to model = 1 (Analog 60% detune)");
        check(spec(ParamId::UnisonAnalog).defaultVal == 1, "ParamId::UnisonAnalog defaults to 1 (Analog 60% detune)");
        const float pan2L = openam_unison::pan(0, 2);
        const float pan2R = openam_unison::pan(1, 2);
        const float meanPan2Sq = 0.5f * (pan2L * pan2L + pan2R * pan2R);
        check(std::abs(pan2L + 0.70710678f) < 1e-6f
              && std::abs(pan2R - 0.70710678f) < 1e-6f
              && std::abs(meanPan2Sq - 0.5f) < 1e-6f,
              "2-voice stack pan opposes at +/-0.70710678 (mean pan^2 = 0.500)");

        // 9a. Single-voice mono bit-accuracy preserved when UnisonOn == 0 && UnisonPoly == 0.
        {
            Atc1Engine monoRef, monoAfterUni;
            monoRef.prepare(48000.0);
            monoAfterUni.prepare(48000.0);
            Patch pm = makeInitPatch(0);
            monoRef.loadPatch(pm, true);
            monoRef.noteOn(48, 110);
            std::vector<float> refL(2048), refR(2048);
            monoRef.processBlock(refL.data(), refR.data(), nullptr, 2048, 1.0f);

            Patch pu = pm;
            pu.set(ParamId::UnisonOn, 1);
            pu.set(ParamId::UnisonVoices, 8);
            monoAfterUni.loadPatch(pu, true);
            monoAfterUni.noteOn(48, 110);
            std::vector<float> tmpL(512), tmpR(512);
            monoAfterUni.processBlock(tmpL.data(), tmpR.data(), nullptr, 512, 1.0f);
            monoAfterUni.reset();
            monoAfterUni.loadPatch(pm, true);
            monoAfterUni.noteOn(48, 110);
            std::vector<float> aftL(2048), aftR(2048);
            monoAfterUni.processBlock(aftL.data(), aftR.data(), nullptr, 2048, 1.0f);
            check(refL == aftL && refR == aftR,
                  "Single-voice mono path remains 100% bit-identical when UnisonOn == 0 && UnisonPoly == 0");
        }

        // 9b. 8-voice Analog Unison fundamental stability (dipDb) vs Classic + Stereo Width & 2-voice centered bass.
        {
            constexpr double sr = 48000.0;
            constexpr int kTotal = 96000; // 2.0 s @ 48 kHz
            constexpr int kWin = 1920;    // 40 ms sliding window (exact 4.4 cycles of 110 Hz; use 2182 = 5.0 cycles!)
            constexpr int kFundWin = 2182; // ~5 exact cycles of 110 Hz (48000 * 5 / 110 = 2181.8)

            auto measureUnisonModel = [&](int model, int voices, int spread, double& outDipDb,
                                          double& outMidRms, double& outSideRms, double& outSideFundDb) {
                Atc1Engine eng;
                eng.prepare(sr);
                Patch pu = makeInitPatch(0);
                pu.set(ParamId::Osc1Saw, 1);
                pu.set(ParamId::Osc1Tri, 0);
                pu.set(ParamId::Osc1Pul, 0);
                pu.set(ParamId::Mix1, 112);
                pu.set(ParamId::Mix2, 0);
                pu.set(ParamId::VcfCutoff, 110);
                pu.set(ParamId::VcfResonance, 16);
                pu.set(ParamId::Env1Amount, 0);
                pu.set(ParamId::Env2Attack, 0);
                pu.set(ParamId::Env2Sustain, 127);
                pu.set(ParamId::UnisonOn, 1);
                pu.set(ParamId::UnisonPoly, 0);
                pu.set(ParamId::UnisonAnalog, model);
                pu.set(ParamId::UnisonVoices, voices);
                pu.set(ParamId::UnisonDetune, 28);
                pu.set(ParamId::UnisonSpread, spread);
                eng.loadPatch(pu, true);
                eng.noteOn(45, 115); // A2 = 110.0 Hz

                std::vector<float> l(kTotal), r(kTotal), mid(kTotal), side(kTotal);
                eng.processBlock(l.data(), r.data(), nullptr, kTotal, 1.0f);
                double midSq = 0.0;
                double sideSq = 0.0;
                constexpr int kStart = 2400; // after 50 ms settle
                for (int i = 0; i < kTotal; ++i) {
                    mid[size_t(i)] = 0.5f * (l[size_t(i)] + r[size_t(i)]);
                    side[size_t(i)] = 0.5f * (l[size_t(i)] - r[size_t(i)]);
                    if (i >= kStart) {
                        midSq += double(mid[size_t(i)]) * double(mid[size_t(i)]);
                        sideSq += double(side[size_t(i)]) * double(side[size_t(i)]);
                    }
                }
                const double count = double(kTotal - kStart);
                outMidRms = std::sqrt(midSq / count);
                outSideRms = std::sqrt(sideSq / count);

                double minFund = 1e9;
                double sumFund = 0.0;
                int nWins = 0;
                const double w = 2.0 * kPi * 110.0 / sr;
                for (int pos = kStart; pos + kFundWin <= kTotal; pos += kWin / 2) {
                    double re = 0.0, im = 0.0;
                    for (int j = 0; j < kFundWin; ++j) {
                        const double x = double(mid[size_t(pos + j)]);
                        const double a = w * double(j);
                        re += x * std::cos(a);
                        im -= x * std::sin(a);
                    }
                    const double mag = 2.0 * std::hypot(re, im) / double(kFundWin);
                    minFund = std::min(minFund, mag);
                    sumFund += mag;
                    ++nWins;
                }
                const double meanFund = sumFund / std::max(1, nWins);
                outDipDb = 20.0 * std::log10(std::max(1e-9, minFund) / std::max(1e-9, meanFund));

                const double midFund = std::max(1e-9, dftMag(mid, sr, 110.0, size_t(kStart)));
                const double sideFund = std::max(1e-12, dftMag(side, sr, 110.0, size_t(kStart)));
                outSideFundDb = 20.0 * std::log10(sideFund / midFund);
            };

            double dipClassic = 0.0, midClassic = 0.0, sideClassic = 0.0, sfClassic = 0.0;
            double dipA60 = 0.0, midA60 = 0.0, sideA60 = 0.0, sfA60 = 0.0;
            double dipAFull = 0.0, midAFull = 0.0, sideAFull = 0.0, sfAFull = 0.0;
            double dip2V = 0.0, mid2V = 0.0, side2V = 0.0, sf2V = 0.0;
            double dipMono = 0.0, midMono = 0.0, sideMono = 0.0, sfMono = 0.0;

            measureUnisonModel(0, 8, 100, dipClassic, midClassic, sideClassic, sfClassic);
            measureUnisonModel(1, 8, 100, dipA60, midA60, sideA60, sfA60);
            measureUnisonModel(2, 8, 100, dipAFull, midAFull, sideAFull, sfAFull);
            measureUnisonModel(1, 2, 100, dip2V, mid2V, side2V, sf2V);
            measureUnisonModel(1, 8,   0, dipMono, midMono, sideMono, sfMono);

            std::printf("  Unison 8V @110Hz: A60 dip=%.2f dB (side/mid=%.3f), AFull dip=%.2f dB, Classic dip=%.2f dB; 2V sideFund=%.1f dB\n",
                        dipA60, sideA60 / std::max(1e-9, midA60), dipAFull, dipClassic, sf2V);
            check(dipA60 > -5.5 && dipAFull > -6.5,
                  "8-voice Analog Unison (60% & Full) locks fundamental without deep beat cancellation (dipDb > -5.5/-6.5 dB)");
            check(dipAFull > dipClassic + 2.5,
                  "Analog Full Unison improves fundamental dipDb by > 2.5 dB over Classic at identical 28c detune");
            check(sideA60 > midA60 * 0.15 && side2V > mid2V * 0.15,
                  "Analog Unison produces wide stereo separation on upper harmonics at Spread=100%");
            check(sf2V < -20.0,
                  "2-voice Analog Unison keeps fundamental centered in Mid (Side 110 Hz < -20 dB vs Mid)");
            check(sideMono < 1e-6 && midMono > 0.05,
                  "Unison Spread = 0% collapses cleanly to exact dual-mono (L == R)");

            // Verify all 4 filter cartridges in 8-voice Analog Unison stay finite, audible, wide, and <= 0 dBFS.
            for (int cart = 0; cart < 4; ++cart) {
                Atc1Engine uCart;
                uCart.prepare(sr);
                Patch pc = makeInitPatch(cart);
                pc.set(ParamId::UnisonOn, 1);
                pc.set(ParamId::UnisonVoices, 8);
                pc.set(ParamId::UnisonDetune, 22);
                pc.set(ParamId::UnisonSpread, 100);
                pc.set(ParamId::VcfCutoff, 92);
                pc.set(ParamId::VcfResonance, 64);
                pc.set(ParamId::Env2Attack, 0);
                pc.set(ParamId::Env2Sustain, 127);
                uCart.loadPatch(pc, true);
                uCart.noteOn(48, 115);
                std::vector<float> cl(4096), cr(4096);
                uCart.processBlock(cl.data(), cr.data(), nullptr, 4096, 1.0f);
                float pk = 0.0f;
                double diffAcc = 0.0;
                bool fin = true;
                for (size_t i = 512; i < cl.size(); ++i) {
                    if (!std::isfinite(cl[i]) || !std::isfinite(cr[i])) fin = false;
                    pk = std::max(pk, std::max(std::abs(cl[i]), std::abs(cr[i])));
                    const double d = double(cl[i]) - double(cr[i]);
                    diffAcc += d * d;
                }
                check(fin && pk > 0.02f && pk <= 1.0f && std::sqrt(diffAcc / 3584.0) > 0.005,
                      "8-voice Analog Unison stays finite, stereo, and <= 0 dBFS across all 4 filter cartridges");
            }
        }

        // 9c. Polyphonic Mode (4-note chord, 24-voice polyphony), 24-Voice Poly Unison (6 x 4 + steal), & 24-Voice Mono Unison.
        {
            constexpr double sr = 48000.0;
            Atc1Engine polyEng;
            polyEng.prepare(sr);
            Patch pp = makeInitPatch(0);
            pp.set(ParamId::Osc1Tri, 1);
            pp.set(ParamId::Osc1Saw, 0);
            pp.set(ParamId::Mix1, 110);
            pp.set(ParamId::Mix2, 0);
            pp.set(ParamId::VcfCutoff, 127);
            pp.set(ParamId::VcfResonance, 0);
            pp.set(ParamId::Env1Amount, 0);
            pp.set(ParamId::Env2Attack, 0);
            pp.set(ParamId::Env2Sustain, 127);
            pp.set(ParamId::Env2Release, 10);
            pp.set(ParamId::UnisonPoly, 1);
            pp.set(ParamId::UnisonOn, 0);
            polyEng.loadPatch(pp, true);

            polyEng.noteOn(60, 108); // C4 = 261.63 Hz
            polyEng.noteOn(64, 108); // E4 = 329.63 Hz
            polyEng.noteOn(67, 108); // G4 = 392.00 Hz
            polyEng.noteOn(71, 108); // B4 = 493.88 Hz

            std::vector<float> pl(16384), pr(16384);
            polyEng.processBlock(pl.data(), pr.data(), nullptr, 16384, 1.0f);
            const double mC4 = dftMag(pl, sr, 261.6256, 4096);
            const double mE4 = dftMag(pl, sr, 329.6276, 4096);
            const double mG4 = dftMag(pl, sr, 391.9954, 4096);
            const double mB4 = dftMag(pl, sr, 493.8833, 4096);
            check(mC4 > 0.03 && mE4 > 0.03 && mG4 > 0.03 && mB4 > 0.03,
                  "Poly mode renders simultaneous 4-note Cmaj7 chord with all 4 fundamentals audible");

            // 24-Voice Polyphony: 24 simultaneous held notes play cleanly with 0 NaNs, <= 0 dBFS, and clean release.
            polyEng.loadPatch(pp, true);
            int polyNote = 36;
            while (polyNote < 36 + Atc1Engine::kMaxVoices) {
                polyEng.noteOn(polyNote, 108);
                ++polyNote;
            }
            std::vector<float> p24L(2048), p24R(2048);
            polyEng.processBlock(p24L.data(), p24R.data(), nullptr, 2048, 1.0f);
            const int active24Poly = polyEng.activeVoices();
            float peak24Poly = 0.0f;
            const bool fin24Poly = std::all_of(p24L.begin(), p24L.end(), [&peak24Poly](float x) {
                peak24Poly = std::max(peak24Poly, std::abs(x));
                return std::isfinite(x);
            }) && std::all_of(p24R.begin(), p24R.end(), [&peak24Poly](float x) {
                peak24Poly = std::max(peak24Poly, std::abs(x));
                return std::isfinite(x);
            });
            polyNote = 36;
            while (polyNote < 36 + Atc1Engine::kMaxVoices) {
                polyEng.noteOff(polyNote);
                ++polyNote;
            }
            std::vector<float> relL(24576), relR(24576);
            polyEng.processBlock(relL.data(), relR.data(), nullptr, 24576, 1.0f);
            const double tail24Poly = rmsOf(relL, 20480, 24576);
            std::printf("  24-voice Polyphony: active=%d fin=%d peak=%.4f tailRms=%.6e\n",
                        active24Poly, int(fin24Poly), peak24Poly, tail24Poly);
            check(active24Poly == Atc1Engine::kMaxVoices && fin24Poly && peak24Poly > 0.05f && peak24Poly <= 1.0f
                      && polyEng.activeVoices() == 0 && tail24Poly < 1e-4,
                  "24 simultaneous polyphonic voices stay finite, <= 0 dBFS, and release cleanly to silence");

            // 24-Voice Poly Unison (6 notes x 4 stacked cards = 24 cards) + 7th note group steal + clean release.
            pp.set(ParamId::Osc1Saw, 1);
            pp.set(ParamId::Osc1Tri, 0);
            pp.set(ParamId::UnisonOn, 1);
            pp.set(ParamId::UnisonVoices, 4);
            pp.set(ParamId::UnisonDetune, 20);
            pp.set(ParamId::UnisonSpread, 100);
            polyEng.loadPatch(pp, true);
            const std::array<int, 7> stackNotes = { 48, 52, 55, 60, 64, 67, 72 };
            std::for_each(stackNotes.begin(), stackNotes.end(), [&](int n) {
                polyEng.noteOn(n, 110);
                polyEng.processBlock(pl.data(), pr.data(), nullptr, 512, 1.0f);
            });
            const int active24Stack = polyEng.activeVoices();
            float peak24 = 0.0f;
            const bool fin24 = std::all_of(pl.begin(), pl.begin() + 512, [&peak24](float x) {
                peak24 = std::max(peak24, std::abs(x));
                return std::isfinite(x);
            }) && std::all_of(pr.begin(), pr.begin() + 512, [&peak24](float x) {
                peak24 = std::max(peak24, std::abs(x));
                return std::isfinite(x);
            });
            std::for_each(stackNotes.begin(), stackNotes.end(), [&polyEng](int n) { polyEng.noteOff(n); });
            polyEng.processBlock(relL.data(), relR.data(), nullptr, 24576, 1.0f);
            const double tailRms = rmsOf(relL, 20480, 24576);
            std::printf("  24-voice Poly Unison: active=%d fin=%d peak=%.4f tailRms=%.6e\n",
                        active24Stack, int(fin24), peak24, tailRms);
            check(active24Stack == Atc1Engine::kMaxVoices && fin24 && peak24 > 0.05f && peak24 <= 1.0f
                      && tailRms < 1e-4,
                  "24-voice Poly Unison + 7th-note steal stays finite, <= 0 dBFS, and releases to silence");

            // 24-Voice Mono Analog Unison (24 stacked cards on one held note) stays finite, stereo, and <= 0 dBFS.
            pp.set(ParamId::UnisonPoly, 0);
            pp.set(ParamId::UnisonVoices, Atc1Engine::kMaxVoices);
            polyEng.loadPatch(pp, true);
            polyEng.noteOn(48, 112);
            std::vector<float> m24L(4096), m24R(4096);
            polyEng.processBlock(m24L.data(), m24R.data(), nullptr, 4096, 1.0f);
            const int active24Mono = polyEng.activeVoices();
            float peak24Mono = 0.0f;
            double diff24Acc = 0.0;
            bool fin24Mono = true;
            size_t idx24 = 512;
            while (idx24 < m24L.size()) {
                if (!std::isfinite(m24L[idx24]) || !std::isfinite(m24R[idx24])) fin24Mono = false;
                peak24Mono = std::max(peak24Mono, std::max(std::abs(m24L[idx24]), std::abs(m24R[idx24])));
                const double d = double(m24L[idx24]) - double(m24R[idx24]);
                diff24Acc += d * d;
                ++idx24;
            }
            const double side24Rms = std::sqrt(diff24Acc / 3584.0);
            std::printf("  24-voice Mono Unison: active=%d fin=%d peak=%.4f diffRms=%.4f\n",
                        active24Mono, int(fin24Mono), peak24Mono, side24Rms);
            check(active24Mono == Atc1Engine::kMaxVoices && fin24Mono && peak24Mono > 0.05f && peak24Mono <= 1.0f
                      && side24Rms > 0.005,
                  "24-voice Mono Analog Unison stays finite, stereo, and <= 0 dBFS");
        }

        // 9d. Smooth VCA release tail across 10 ms windows in both Mono and Poly/Unison modes.
        {
            constexpr double sr = 48000.0;
            constexpr int kWin = 480;
            auto checkSmoothRelease = [](bool polyUnison) {
                Atc1Engine eng;
                eng.prepare(sr);
                Patch pr = makeInitPatch(0);
                pr.set(ParamId::Osc1Saw, 1);
                pr.set(ParamId::Osc1Tri, 0);
                pr.set(ParamId::Mix1, 110);
                pr.set(ParamId::Mix2, 0);
                pr.set(ParamId::VcfCutoff, 127);
                pr.set(ParamId::VcfResonance, 0);
                pr.set(ParamId::Env1Amount, 0);
                pr.set(ParamId::Env2Attack, 0);
                pr.set(ParamId::Env2Decay, 0);
                pr.set(ParamId::Env2Sustain, 127);
                pr.set(ParamId::Env2Release, 46);
                pr.set(ParamId::UnisonOn, polyUnison ? 1 : 0);
                pr.set(ParamId::UnisonPoly, polyUnison ? 1 : 0);
                pr.set(ParamId::UnisonVoices, 4);
                eng.loadPatch(pr, true);
                eng.noteOn(60, 115);
                std::vector<float> wL(kWin), wR(kWin);
                int warm = 0;
                while (warm < 25) {
                    eng.processBlock(wL.data(), wR.data(), nullptr, kWin, 1.0f);
                    warm++;
                }
                auto nextWinRms = [&]() {
                    eng.processBlock(wL.data(), wR.data(), nullptr, kWin, 1.0f);
                    double acc = 0.0;
                    int idx = 0;
                    while (idx < kWin) {
                        const double lVal = double(wL[size_t(idx)]);
                        const double rVal = double(wR[size_t(idx)]);
                        acc += 0.5 * (lVal * lVal + rVal * rVal);
                        idx++;
                    }
                    return float(std::sqrt(acc / double(kWin)));
                };
                float prevRms = nextWinRms();
                check(prevRms > 0.05f, "ATC-1 smooth release sustained RMS healthy");
                eng.noteOff(60);
                bool cliff = false;
                bool steepStep = false;
                bool sawDeepTail = false;
                int w = 0;
                while (w < 160) {
                    const float curRms = nextWinRms();
                    if (prevRms > 0.012589f && curRms < 3.1623e-5f)
                        cliff = true;
                    if (prevRms > 1e-3f && curRms < prevRms * 0.316f)
                        steepStep = true;
                    if (curRms > 0.0f && curRms < 5e-4f)
                        sawDeepTail = true;
                    prevRms = curRms;
                    w++;
                }
                check(!cliff && !steepStep, "ATC-1 release decays smoothly across 10 ms windows without cliff");
                check(sawDeepTail, "ATC-1 release reaches smooth deep tail below -66 dB before idle");
                check(eng.activeVoices() == 0 && prevRms < 1e-6f,
                      "ATC-1 release reaches 0 active voices and silence");
            };
            checkSmoothRelease(false);
            checkSmoothRelease(true);
        }

        // 9e. Unison and Poly switches keep a note's level and pitch, with no click.
        {
            Patch pt = makeInitPatch(0);
            pt.set(ParamId::Osc1Tri, 1);
            pt.set(ParamId::Osc1Saw, 0);
            pt.set(ParamId::Osc1Pul, 0);
            pt.set(ParamId::Mix1, 110);
            pt.set(ParamId::Mix2, 0);
            pt.set(ParamId::VcfCutoff, 127);
            pt.set(ParamId::VcfResonance, 0);
            pt.set(ParamId::Env1Amount, 0);
            pt.set(ParamId::Env2Attack, 0);
            pt.set(ParamId::Env2Sustain, 127);
            pt.set(ParamId::Env2Release, 46);
            constexpr int kHalf = 12000;
            std::vector<float> outL(2 * kHalf), outR(2 * kHalf);
            auto checkModeSwitch = [&](ParamId mode, int to, bool releaseFirst, bool keepsNote, const char* label,
                                       const char* what) {
                Patch pm = pt;
                pm.set(mode, 1 - to);
                Atc1Engine eng;
                eng.prepare(48000.0);
                eng.loadPatch(pm, true);
                eng.noteOn(48, 110);
                eng.processBlock(outL.data(), outR.data(), nullptr, kHalf - 2400, 1.0f);
                if (releaseFirst) eng.noteOff(48);
                eng.processBlock(outL.data() + kHalf - 2400, outR.data() + kHalf - 2400, nullptr, 2400, 1.0f);
                eng.setParam(mode, to);
                eng.processBlock(outL.data() + kHalf, outR.data() + kHalf, nullptr, kHalf, 1.0f);
                float steadyStep = 0.0f;
                float switchStep = 0.0f;
                int i = kHalf - 2400;
                while (i < kHalf + 480) {
                    float& peak = (i < kHalf) ? steadyStep : switchStep;
                    peak = std::max(peak, std::abs(outL[size_t(i)] - outL[size_t(i - 1)]));
                    ++i;
                }
                const double rmsBefore = rmsOf(outL, kHalf - 480, kHalf);
                const double rmsAfter = rmsOf(outL, kHalf, kHalf + 480);
                // Zero crossings measure the pitch.
                auto crossings = [&](int from, int end) {
                    int count = 0;
                    int k = from + 1;
                    while (k < end) {
                        count += (outL[size_t(k - 1)] < 0.0f) != (outL[size_t(k)] < 0.0f) ? 1 : 0;
                        ++k;
                    }
                    return count;
                };
                const int zcBefore = crossings(kHalf - 1920, kHalf);
                const int zcAfter = crossings(kHalf, kHalf + 1920);
                const double rmsLate = rmsOf(outL, 2 * kHalf - 2400, 2 * kHalf);
                std::printf("  %s: max step %.5f (steady %.5f), 10 ms RMS %.4f -> %.4f, crossings %d -> %d, "
                            "RMS 200-250 ms after %.4f\n",
                            label, switchStep, steadyStep, rmsBefore, rmsAfter, zcBefore, zcAfter, rmsLate);
                check(switchStep < 2.0f * steadyStep && rmsAfter > 0.5 * rmsBefore && std::abs(zcAfter - zcBefore) <= 2
                          && (!keepsNote || rmsLate > 0.5 * rmsBefore),
                      what);
            };
            checkModeSwitch(ParamId::UnisonPoly, 1, false, false, "Poly on during a mono note",
                            "Turning Poly on during a held mono note plays its release without a step");
            checkModeSwitch(ParamId::UnisonOn, 1, true, false, "Unison on during a mono release",
                            "Turning Unison on during a mono release keeps the release without a step");
            checkModeSwitch(ParamId::UnisonOn, 0, true, false, "Unison off during a Unison release",
                            "Turning Unison off during a Unison release keeps the release without a step");
            checkModeSwitch(ParamId::UnisonPoly, 0, true, false, "Poly off during a Poly release",
                            "Turning Poly off during a Poly release keeps the release without a step");
            checkModeSwitch(ParamId::UnisonOn, 0, false, true, "Unison off during a held Unison note",
                            "Turning Unison off during a held Unison note keeps the note without a gap or a step");
            checkModeSwitch(ParamId::UnisonPoly, 0, false, true, "Poly off during a held Poly note",
                            "Turning Poly off during a held Poly note keeps the note without a gap or a step");

            Patch pu = pt;
            pu.set(ParamId::UnisonOn, 1);
            Atc1Engine eng;
            eng.prepare(48000.0);
            eng.loadPatch(pu, true);
            eng.noteOn(48, 110);
            eng.processBlock(outL.data(), outR.data(), nullptr, kHalf, 1.0f);
            eng.noteOff(48);
            eng.setParam(ParamId::UnisonOn, 0);
            eng.processBlock(outL.data() + kHalf, outR.data() + kHalf, nullptr, 4800, 1.0f);
            eng.noteOn(55, 110);
            eng.processBlock(outL.data() + kHalf + 4800, outR.data() + kHalf + 4800, nullptr, kHalf - 4800, 1.0f);
            const double rmsHeld = rmsOf(outL, kHalf - 2400, kHalf);
            const double rmsNewNote = rmsOf(outL, kHalf + 7200, kHalf + 9600);
            std::printf("  Note during the Unison release after Unison off: RMS %.4f (held stack %.4f)\n", rmsNewNote, rmsHeld);
            check(rmsNewNote > 0.25 * rmsHeld, "A note played while the cards finish their release sounds at once");
        }

        // 9f. EXT IN keeps the mono level for every card count (EXT IN GATE on, oscillators muted).
        {
            constexpr int kLen = 24000;
            std::vector<float> extSine(kLen), extL(kLen), extR(kLen);
            int s = 0;
            while (s < kLen) {
                extSine[size_t(s)] = 0.1f * std::sin(float(2.0 * kPi * 1000.0 * double(s) / 48000.0));
                ++s;
            }
            Patch px = makeInitPatch(0);
            px.set(ParamId::Mix1, 0);
            px.set(ParamId::Mix2, 0);
            px.set(ParamId::NoiseLevel, 0);
            px.set(ParamId::ExtInLevel, 127);
            px.set(ParamId::ExtInThru, 1);
            px.set(ParamId::VcfCutoff, 127);
            px.set(ParamId::VcfResonance, 0);
            px.set(ParamId::VcfKeytrack, 0);
            px.set(ParamId::Env1Amount, 0);
            px.set(ParamId::Env2Attack, 0);
            px.set(ParamId::Env2Decay, 0);
            px.set(ParamId::Env2Sustain, 0);
            px.set(ParamId::Env2Release, 0);
            auto extLevelDb = [&](int unisonOn, int poly, int voices, const std::vector<int>& notes, bool release) {
                Atc1Engine eng;
                eng.prepare(48000.0);
                Patch pc = px;
                pc.set(ParamId::UnisonOn, unisonOn);
                pc.set(ParamId::UnisonPoly, poly);
                pc.set(ParamId::UnisonVoices, voices);
                eng.loadPatch(pc, true);
                std::for_each(notes.begin(), notes.end(), [&eng](int note) { eng.noteOn(note, 100); });
                eng.processBlock(extL.data(), extR.data(), extSine.data(), kLen, 1.0f);
                if (release) {
                    std::for_each(notes.begin(), notes.end(), [&eng](int note) { eng.noteOff(note); });
                    eng.processBlock(extL.data(), extR.data(), extSine.data(), kLen, 1.0f);
                }
                return std::array<double, 2>{ 20.0 * std::log10(rmsOf(extL, kLen / 2, kLen)),
                                              20.0 * std::log10(rmsOf(extR, kLen / 2, kLen)) };
            };
            const auto ref = extLevelDb(0, 0, 4, {}, false);
            const std::vector<std::array<double, 2>> cases = {
                extLevelDb(0, 0, 4, { 48 }, false),
                extLevelDb(1, 0, 4, { 48 }, false),
                extLevelDb(1, 0, Atc1Engine::kMaxVoices, { 48 }, false),
                extLevelDb(0, 1, 4, { 48, 52, 55, 59 }, false),
                extLevelDb(1, 0, 4, { 48 }, true),
            };
            std::printf("  EXT IN dB vs mono idle (L/R): mono note %+.2f/%+.2f, unison 4 %+.2f/%+.2f, "
                        "unison 24 %+.2f/%+.2f, poly 4 notes %+.2f/%+.2f, idle after unison 4 %+.2f/%+.2f\n",
                        cases[0][0] - ref[0], cases[0][1] - ref[1], cases[1][0] - ref[0], cases[1][1] - ref[1],
                        cases[2][0] - ref[0], cases[2][1] - ref[1], cases[3][0] - ref[0], cases[3][1] - ref[1],
                        cases[4][0] - ref[0], cases[4][1] - ref[1]);
            check(std::all_of(cases.begin(), cases.end(), [&ref](const std::array<double, 2>& db) {
                      return std::abs(db[0] - ref[0]) < 1.0 && std::abs(db[1] - ref[1]) < 1.0;
                  }),
                  "EXT IN level stays within 1 dB of mono for Unison, Poly and the idle EXT IN GATE card");
        }

        // 9g. EXT IN GATE: Unison cards leave the sum after the release without a step.
        {
            constexpr int kLen = 48000;
            std::vector<float> extSine(kLen), gateL(kLen), gateR(kLen);
            int s = 0;
            while (s < kLen) {
                extSine[size_t(s)] = 0.1f * std::sin(float(2.0 * kPi * 1000.0 * double(s) / 48000.0));
                ++s;
            }
            Patch pg = makeInitPatch(0);
            pg.set(ParamId::Mix1, 0);
            pg.set(ParamId::Mix2, 0);
            pg.set(ParamId::NoiseLevel, 0);
            pg.set(ParamId::ExtInLevel, 127);
            pg.set(ParamId::ExtInThru, 1);
            pg.set(ParamId::VcfCutoff, 127);
            pg.set(ParamId::VcfResonance, 0);
            pg.set(ParamId::Env2Release, 46);
            pg.set(ParamId::UnisonOn, 1);
            pg.set(ParamId::UnisonVoices, Atc1Engine::kMaxVoices);
            Atc1Engine eng;
            eng.prepare(48000.0);
            eng.loadPatch(pg, true);
            eng.noteOn(48, 100);
            eng.processBlock(gateL.data(), gateR.data(), extSine.data(), 9600, 1.0f);
            eng.noteOff(48);
            int idleAt = -1;
            int pos = 9600;
            while (pos < kLen) {
                eng.processBlock(gateL.data() + pos, gateR.data() + pos, extSine.data() + pos, 32, 1.0f);
                if (idleAt < 0 && eng.activeVoices() <= 1) idleAt = pos;
                pos += 32;
            }
            check(idleAt > 9600 && idleAt + 1440 < kLen, "The Unison cards go idle inside the EXT IN GATE render");
            if (idleAt > 9600 && idleAt + 1440 < kLen) {
                float steadyStep = 0.0f;
                float idleStep = 0.0f;
                int i = idleAt - 4800;
                while (i < idleAt + 480) {
                    float& peak = (i < idleAt - 32) ? steadyStep : idleStep;
                    peak = std::max(peak, std::abs(gateL[size_t(i)] - gateL[size_t(i - 1)]));
                    ++i;
                }
                const double rmsBefore = rmsOf(gateL, size_t(idleAt - 480), size_t(idleAt));
                const double rmsAfter = rmsOf(gateL, size_t(idleAt), size_t(idleAt + 480));
                const double rmsSettled = rmsOf(gateL, size_t(idleAt + 960), size_t(idleAt + 1440));
                std::printf("  EXT IN GATE, Unison 24 cards go idle at %.3f s: max step %.5f (steady %.5f), "
                            "10 ms RMS %.4f -> %.4f, 20-30 ms after %.4f\n",
                            double(idleAt) / 48000.0, idleStep, steadyStep, rmsBefore, rmsAfter, rmsSettled);
                check(idleStep < 1.5f * steadyStep && rmsAfter > 0.7 * rmsBefore
                          && std::abs(20.0 * std::log10(rmsSettled / rmsBefore)) < 1.5,
                      "With EXT IN GATE on, the Unison cards leave the sum without a step");
            }
        }

        // 9h. EXT IN GATE: the release after Unison off ends without a step.
        {
            constexpr int kLen = 48000;
            std::vector<float> extSine(kLen), dropL(kLen), dropR(kLen);
            int s = 0;
            while (s < kLen) {
                extSine[size_t(s)] = 0.1f * std::sin(float(2.0 * kPi * 1000.0 * double(s) / 48000.0));
                ++s;
            }
            Patch pd = makeInitPatch(0);
            pd.set(ParamId::Osc1Tri, 1);
            pd.set(ParamId::Osc1Saw, 0);
            pd.set(ParamId::Osc1Pul, 0);
            pd.set(ParamId::Mix1, 110);
            pd.set(ParamId::Mix2, 0);
            pd.set(ParamId::VcfCutoff, 127);
            pd.set(ParamId::VcfResonance, 0);
            pd.set(ParamId::Env1Amount, 0);
            pd.set(ParamId::Env2Attack, 0);
            pd.set(ParamId::Env2Sustain, 127);
            pd.set(ParamId::Env2Release, 46);
            pd.set(ParamId::ExtInLevel, 100);
            pd.set(ParamId::ExtInThru, 1);
            pd.set(ParamId::UnisonOn, 1);
            pd.set(ParamId::UnisonVoices, Atc1Engine::kMaxVoices);
            Atc1Engine eng;
            eng.prepare(48000.0);
            eng.loadPatch(pd, true);
            eng.noteOn(48, 110);
            eng.processBlock(dropL.data(), dropR.data(), extSine.data(), 12000, 1.0f);
            eng.noteOff(48);
            eng.processBlock(dropL.data() + 12000, dropR.data() + 12000, extSine.data() + 12000, 2400, 1.0f);
            eng.setParam(ParamId::UnisonOn, 0);
            int idleAt = -1;
            int pos = 14400;
            while (pos < kLen) {
                eng.processBlock(dropL.data() + pos, dropR.data() + pos, extSine.data() + pos, 32, 1.0f);
                if (idleAt < 0 && eng.activeVoices() <= 1) idleAt = pos;
                pos += 32;
            }
            check(idleAt > 14400 + 4800 && idleAt + 480 < kLen, "The released cards go idle inside the EXT IN GATE render");
            if (idleAt > 14400 + 4800 && idleAt + 480 < kLen) {
                float steadyStep = 0.0f;
                float idleStep = 0.0f;
                int i = idleAt - 4800;
                while (i < idleAt + 480) {
                    float& peak = (i < idleAt - 32) ? steadyStep : idleStep;
                    peak = std::max(peak, std::abs(dropL[size_t(i)] - dropL[size_t(i - 1)]));
                    ++i;
                }
                std::printf("  EXT IN GATE, Unison off during the release, cards go idle at %.3f s: max step %.5f "
                            "(steady %.5f), 10 ms RMS %.4f -> %.4f\n",
                            double(idleAt) / 48000.0, idleStep, steadyStep,
                            rmsOf(dropL, size_t(idleAt - 480), size_t(idleAt)), rmsOf(dropL, size_t(idleAt), size_t(idleAt + 480)));
                check(idleStep < 2.0f * steadyStep, "With EXT IN GATE on, the release after Unison off ends without a step");
            }
        }

        // 9i. EXT IN GATE: Unison or Poly on keeps a gated drone without a step.
        {
            constexpr int kLen = 24000;
            std::vector<float> extSine(kLen), droneL(kLen), droneR(kLen);
            int s = 0;
            while (s < kLen) {
                extSine[size_t(s)] = 0.1f * std::sin(float(2.0 * kPi * 1000.0 * double(s) / 48000.0));
                ++s;
            }
            auto checkDrone = [&](ParamId mode, int mix1, const char* label) {
                Patch pz = makeInitPatch(0);
                pz.set(ParamId::Osc1Tri, 1);
                pz.set(ParamId::Osc1Saw, 0);
                pz.set(ParamId::Osc1Pul, 0);
                pz.set(ParamId::Mix1, mix1);
                pz.set(ParamId::Mix2, 0);
                pz.set(ParamId::NoiseLevel, 0);
                pz.set(ParamId::VcfCutoff, 127);
                pz.set(ParamId::VcfResonance, 0);
                pz.set(ParamId::ExtInLevel, 100);
                pz.set(ParamId::ExtInThru, 1);
                pz.set(ParamId::UnisonVoices, Atc1Engine::kMaxVoices);
                Atc1Engine eng;
                eng.prepare(48000.0);
                eng.loadPatch(pz, true);
                eng.processBlock(droneL.data(), droneR.data(), extSine.data(), kLen / 2, 1.0f);
                eng.setParam(mode, 1);
                eng.processBlock(droneL.data() + kLen / 2, droneR.data() + kLen / 2, extSine.data() + kLen / 2, kLen / 2, 1.0f);
                float steadyStep = 0.0f;
                float switchStep = 0.0f;
                int i = kLen / 2 - 4800;
                while (i < kLen / 2 + 480) {
                    float& peak = (i < kLen / 2) ? steadyStep : switchStep;
                    peak = std::max(peak, std::abs(droneL[size_t(i)] - droneL[size_t(i - 1)]));
                    ++i;
                }
                std::printf("  EXT IN GATE drone, %s: max step %.5f (steady %.5f), 10 ms RMS %.4f -> %.4f\n",
                            label, switchStep, steadyStep, rmsOf(droneL, size_t(kLen / 2 - 480), size_t(kLen / 2)),
                            rmsOf(droneL, size_t(kLen / 2), size_t(kLen / 2 + 480)));
                check(switchStep < 2.0f * steadyStep, "With EXT IN GATE on, Unison or Poly on keeps a drone without a step");
            };
            checkDrone(ParamId::UnisonOn, 0, "EXT IN only, Unison on");
            checkDrone(ParamId::UnisonOn, 110, "oscillator and EXT IN, Unison on");
            checkDrone(ParamId::UnisonPoly, 110, "oscillator and EXT IN, Poly on");
        }
    }

    std::printf("test_atc1_dsp: %s (%d failures)\n", gFails == 0 ? "PASSED" : "FAILED", gFails);
    return gFails == 0 ? 0 : 1;
}
