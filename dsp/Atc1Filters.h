/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace atc1 {

inline constexpr double kPi = 3.14159265358979323846;

// Maps ATC-1 cutoff control (0..127 + modulation in semitone/unit space) to Hz (~16 Hz .. ~26.5 kHz).
// Calibrated so the ARP 2600 cartridge opens cleanly past 18-20 kHz (fixing the vintage 4072 12 kHz ceiling).
inline double cutoffParamToHz(double cutoff0to127) {
    const double c = std::clamp(cutoff0to127, -24.0, 148.0);
    // ~10.66 octaves across 0..127 (16.35 Hz at 0, ~26.5 kHz at 127).
    const double hz = 16.3516 * std::exp2((c / 127.0) * 10.66);
    return std::clamp(hz, 14.0, 28000.0);
}

// -----------------------------------------------------------------------------
// Cartridge 0: MINI - 24 dB/oct Minimoog Transistor Ladder (Moog 904A / Source)
// -----------------------------------------------------------------------------
class MiniLadderCartridge {
public:
    MiniLadderCartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = (sampleRate_ <= 50000.0) ? 4 : 2;
        invOs_ = 1.0 / double(os_);
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        rng_ = 0x13579BDFu;
    }

    // Resonance 0..127 -> ladder feedback k (crosses 4.00 self-oscillation threshold at ~100).
    static double resToK(double res0to127) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: Studio Electronics ATC-1 MINI cartridge resonance taper.
        return std::pow(r, 0.72) * 4.75;
    }

    double process(double input, double cutoffHz, double res0to127) {
        const double k = resToK(res0to127);
        const double osSr = sampleRate_ * double(os_);
        const double fc = std::min(cutoffHz, osSr * 0.42);
        const double g = std::tan(kPi * fc / osSr);

        double outSum = 0.0;
        for (int n = 0; n < os_; ++n) {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            outSum += step(input + thermal, g, k);
        }
        return outSum * invOs_;
    }

private:
    // Documented (RCA/Intersil CA3046 datasheet): differential V_BE offset <= 5 mV max
    // (1.45 mV typical ladder mismatch / 2*V_T(51.7 mV) = 0.028, zero DC at quiescence).
    static constexpr double kBias = 0.028;
    static constexpr double kBiasTanh = 0.0279926846; // tanh(0.028)
    static constexpr double kStageHeadroom = 4.2;
    static constexpr double kInvHeadroom = 1.0 / kStageHeadroom;

    static double satIn(double x) { return std::tanh(x + kBias) - kBiasTanh; }
    static double dSatIn(double x) {
        const double t = std::tanh(x + kBias);
        return 1.0 - t * t;
    }
    static double satSt(double x) { return kStageHeadroom * std::tanh(x * kInvHeadroom); }
    static double dSatSt(double x) {
        const double t = std::tanh(x * kInvHeadroom);
        return 1.0 - t * t;
    }

    double step(double in, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        constexpr double kDrive = 0.92;
        constexpr double kInvDrive = 1.0 / kDrive;
        const double xIn = in * kDrive;

        for (int iter = 0; iter < 3; ++iter) {
            const double u = xIn - k * y3;
            const double su = satIn(u);
            const double dsu = dSatIn(u);

            const double t0 = satSt(y0), dt0 = dSatSt(y0);
            const double t1 = satSt(y1), dt1 = dSatSt(y1);
            const double t2 = satSt(y2), dt2 = dSatSt(y2);
            const double t3 = satSt(y3), dt3 = dSatSt(y3);

            const double f0 = y0 - s_[0] - g * (su - t0);
            const double f1 = y1 - s_[1] - g * (t0 - t1);
            const double f2 = y2 - s_[2] - g * (t1 - t2);
            const double f3 = y3 - s_[3] - g * (t2 - t3);

            const double a0 = 1.0 + g * dt0;
            const double a1 = 1.0 + g * dt1;
            const double a2 = 1.0 + g * dt2;
            const double a3 = 1.0 + g * dt3;

            const double b1 = g * dt0;
            const double b2 = g * dt1;
            const double b3 = g * dt2;
            const double c0 = g * k * dsu;

            const double g1 = b1 / a0;
            const double g2 = b2 / a1;
            const double g3 = b3 / a2;

            const double chain = g1 * g2 * g3;
            const double rhs3 = -f3 + g3 * (-f2 + g2 * (-f1 + g1 * (-f0)));
            const double d3 = rhs3 / (a3 + c0 * chain);
            const double d0 = (-f0 - c0 * d3) / a0;
            const double d1 = (-f1 + b1 * d0) / a1;
            const double d2 = (-f2 + b2 * d1) / a2;

            y0 += d0;
            y1 += d1;
            y2 += d2;
            y3 += d3;
        }

        const double su = satIn(xIn - k * y3);
        const double t0 = satSt(y0);
        const double t1 = satSt(y1);
        const double t2 = satSt(y2);
        const double t3 = satSt(y3);

        s_[0] = y0 + g * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0;
        y_[1] = y1;
        y_[2] = y2;
        y_[3] = y3;
        return y3 * kInvDrive;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double s_[4]{};
    double y_[4]{};
    uint32_t rng_ = 0x13579BDFu;
};

// -----------------------------------------------------------------------------
// Cartridge 1: SEM - 12 dB/oct Oberheim SEM OTA State-Variable Filter
// Stock 1996 ATC-1 SEM cartridge runs LP; BP/HP/NOTCH is the documented SVF mod.
// Sits cleanly at the threshold of self-oscillation (ATC-1 manual p. 8).
// -----------------------------------------------------------------------------
class SemSvfCartridge {
public:
    enum Mode : int { LP = 0, BP = 1, HP = 2, NOTCH = 3 };

    SemSvfCartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = (sampleRate_ <= 50000.0) ? 4 : 2;
        invOs_ = 1.0 / double(os_);
        reset();
    }

    void reset() {
        ic1_ = 0.0;
        ic2_ = 0.0;
    }

    double process(double input, double cutoffHz, double res0to127, int mode) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // Oberheim SEM-1A CA3080 OTA + silicon diode (~0.6 V) feedback limiting holds SEM
        // at the threshold of self-oscillation without sustained runaway sine oscillation ([MAN96] p. 8).
        // estimate: ATC-1 SEM cartridge feedback damping floor (0.145) and taper exponent (0.78).
        const double damp = 2.0 - 1.855 * std::pow(r, 0.78);
        const double osSr = sampleRate_ * double(os_);
        const double fc = std::min(cutoffHz, osSr * 0.42);
        const double g = std::tan(kPi * fc / osSr);

        double outSum = 0.0;
        for (int n = 0; n < os_; ++n) {
            outSum += step(input, g, damp, mode);
        }
        return outSum * invOs_;
    }

private:
    static double otaSat(double x) {
        // estimate: soft CA3080 differential OTA saturation giving silky SEM midrange.
        return 1.65 * std::tanh(x * (1.0 / 1.65));
    }

    double step(double in, double g, double damp, int mode) {
        const double x = otaSat(in * 0.95);
        // Subtle nonlinear feedback limiting keeps resonant peak musical right at threshold.
        const double fbComp = 1.0 + 0.18 * std::min(2.0, ic1_ * ic1_);
        const double kEff = damp * fbComp;

        const double denom = 1.0 + g * (g + kEff);
        const double hp = (x - kEff * ic1_ - ic2_) / denom;
        const double bp = otaSat(g * hp + ic1_);
        const double lp = g * bp + ic2_;

        ic1_ = 2.0 * bp - ic1_;
        ic2_ = 2.0 * lp - ic2_;

        if (mode == BP) return bp;
        if (mode == HP) return hp;
        if (mode == NOTCH) return lp + hp;
        return lp;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double ic1_ = 0.0;
    double ic2_ = 0.0;
};

// -----------------------------------------------------------------------------
// Cartridge 2: 303 - ~18 dB/oct Roland TB-303 Diode Ladder + CC 119 Accent Macro
// Uses exact Roland TB-303 schematic capacitor ratio C19/C18 = 0.033/0.018 = 11/6
// (g0 = 1.8333*g) and Tim Stinchcombe's documented ~8 Hz AC coupling corner,
// producing the iconic ~18 dB/oct transition slope and resonant frequency squelch.
// Self-oscillates above Resonance ~100 (ATC-1 manual p. 8).
// -----------------------------------------------------------------------------
class Tb303DiodeCartridge {
public:
    Tb303DiodeCartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = (sampleRate_ <= 50000.0) ? 4 : 2;
        invOs_ = 1.0 / double(os_);
        // Documented (Roland TB-303 schematic / Tim Stinchcombe): ~8 Hz coupling-network HP corner.
        hpCoeff_ = std::exp(-2.0 * kPi * 8.0 / sampleRate_);
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        hpInPrev_ = 0.0;
        hpOutPrev_ = 0.0;
        rng_ = 0x2468ACE1u;
    }

    // Exact linear self-oscillation threshold for (1 + s/((11/6)*w0))(1 + s/w0)^3 is
    // k = 4.2486 at w = 1.1597 * w0. Crosses threshold smoothly near Res ~ 100.
    static double resToK(double res0to127, double accent01) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: ATC-1 303 cartridge resonance taper + CC 119 Accent resonant bite.
        const double rAcc = std::min(1.0, r + accent01 * 0.12 * (1.0 - 0.5 * r));
        return std::pow(rAcc, 0.72) * 5.10;
    }

    double process(double input, double cutoffHz, double res0to127, double accent01) {
        // Input DC-blocking coupling network (characteristic tight 303 sub response).
        const double hp = input - hpInPrev_ + hpCoeff_ * hpOutPrev_;
        hpInPrev_ = input;
        hpOutPrev_ = hp;

        const double k = resToK(res0to127, accent01);
        const double osSr = sampleRate_ * double(os_);
        // Compensate the +1.1597x resonant peak shift (1 - 1/1.1597 = 0.1377) gently only near
        // self-oscillation so pitch-tracking self-oscillation tracks cutoff while squelch stays iconic.
        const double resNorm = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        const double pitchComp = 1.0 - 0.1377 * std::clamp((resNorm - 0.75) / 0.25, 0.0, 1.0);
        const double fc = std::min(cutoffHz * pitchComp, osSr * 0.36);
        const double g = std::tan(kPi * fc / osSr);
        // Documented (Roland TB-303 schematic): C18 = 0.018 uF vs C19/C24/C26 = 0.033 uF -> ratio 11/6.
        const double g0 = std::min(g * (11.0 / 6.0), 12.0);
        const double drive = 1.08 + 0.52 * std::clamp(accent01, 0.0, 1.0);

        double outSum = 0.0;
        for (int n = 0; n < os_; ++n) {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            outSum += step(hp * drive + thermal, g0, g, k);
        }
        return outSum * invOs_;
    }

private:
    // estimate: diode ladder soft clipping (harder asymmetric squelch than Moog transistor pair).
    static constexpr double kBias = -0.055;
    static constexpr double kBiasTanh = -0.0549446217; // tanh(-0.055)
    static constexpr double kStageHr = 2.6;
    static constexpr double kInvHr = 1.0 / kStageHr;

    static double satDiodeIn(double x) { return std::tanh(x + kBias) - kBiasTanh; }
    static double dSatDiodeIn(double x) {
        const double t = std::tanh(x + kBias);
        return 1.0 - t * t;
    }
    static double satDiodeSt(double x) { return kStageHr * std::tanh(x * kInvHr); }
    static double dSatDiodeSt(double x) {
        const double t = std::tanh(x * kInvHr);
        return 1.0 - t * t;
    }

    double step(double in, double g0, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        for (int iter = 0; iter < 3; ++iter) {
            const double u = in - k * y3;
            const double su = satDiodeIn(u);
            const double dsu = dSatDiodeIn(u);

            const double t0 = satDiodeSt(y0), dt0 = dSatDiodeSt(y0);
            const double t1 = satDiodeSt(y1), dt1 = dSatDiodeSt(y1);
            const double t2 = satDiodeSt(y2), dt2 = dSatDiodeSt(y2);
            const double t3 = satDiodeSt(y3), dt3 = dSatDiodeSt(y3);

            const double f0 = y0 - s_[0] - g0 * (su - t0);
            const double f1 = y1 - s_[1] - g * (t0 - t1);
            const double f2 = y2 - s_[2] - g * (t1 - t2);
            const double f3 = y3 - s_[3] - g * (t2 - t3);

            const double a0 = 1.0 + g0 * dt0;
            const double a1 = 1.0 + g * dt1;
            const double a2 = 1.0 + g * dt2;
            const double a3 = 1.0 + g * dt3;

            const double b1 = g * dt0;
            const double b2 = g * dt1;
            const double b3 = g * dt2;
            const double c0 = g0 * k * dsu;

            const double g1 = b1 / a0;
            const double g2 = b2 / a1;
            const double g3 = b3 / a2;

            const double rhs3 = -f3 + g3 * (-f2 + g2 * (-f1 + g1 * (-f0)));
            const double d3 = rhs3 / (a3 + c0 * g1 * g2 * g3);
            const double d0 = (-f0 - c0 * d3) / a0;
            const double d1 = (-f1 + b1 * d0) / a1;
            const double d2 = (-f2 + b2 * d1) / a2;

            y0 += d0;
            y1 += d1;
            y2 += d2;
            y3 += d3;
        }

        const double su = satDiodeIn(in - k * y3);
        const double t0 = satDiodeSt(y0);
        const double t1 = satDiodeSt(y1);
        const double t2 = satDiodeSt(y2);
        const double t3 = satDiodeSt(y3);

        s_[0] = y0 + g0 * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0;
        y_[1] = y1;
        y_[2] = y2;
        y_[3] = y3;
        return y3;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double hpCoeff_ = 0.997;
    double hpInPrev_ = 0.0;
    double hpOutPrev_ = 0.0;
    double s_[4]{};
    double y_[4]{};
    uint32_t rng_ = 0x2468ACE1u;
};

// -----------------------------------------------------------------------------
// Cartridge 3: 2600 - 24 dB/oct ARP 2600 4012/4072/4075 Filter
// Fixes the vintage 4072 12 kHz ceiling bug (opens > 20 kHz), with tighter
// passband compensation, crisp mid-high presence, firmer OTA feedback clipping,
// and pitch-tracking self-oscillation above Resonance ~100.
// -----------------------------------------------------------------------------
class Arp2600Cartridge {
public:
    Arp2600Cartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = (sampleRate_ <= 50000.0) ? 4 : 2;
        invOs_ = 1.0 / double(os_);
        // estimate: subtle 1.8 kHz presence tilt matching ARP 2600 nasal focus vs MINI.
        tiltAlpha_ = std::exp(-2.0 * kPi * 1800.0 / sampleRate_);
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        tiltLp_ = 0.0;
        rng_ = 0x55AA33CCu;
    }

    static double resToK(double res0to127) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: ARP 4012/4072 resonance law crossing k=4.0 at res ~ 100.
        return std::pow(r, 0.74) * 4.78;
    }

    double process(double input, double cutoffHz, double res0to127) {
        // Gentle ARP high-mid presence focus (keeps 2600 distinctly brighter/tighter than MINI).
        tiltLp_ = tiltAlpha_ * tiltLp_ + (1.0 - tiltAlpha_) * input;
        const double focusedIn = input + 0.28 * (input - tiltLp_);

        const double k = resToK(res0to127);
        const double osSr = sampleRate_ * double(os_);
        const double fc = std::min(cutoffHz, osSr * 0.44);
        const double g = std::tan(kPi * fc / osSr);

        // Partial passband compensation keeps ARP 2600 punchy under resonance (unlike MINI bass drop).
        const double comp = 1.0 + 0.36 * (std::min(k, 4.0) * 0.25);

        double outSum = 0.0;
        for (int n = 0; n < os_; ++n) {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            outSum += step(focusedIn * comp + thermal, g, k);
        }
        return outSum * invOs_;
    }

private:
    // estimate: symmetric, firmer OTA/diode clipping compared to Moog transistor pair.
    static constexpr double kFeedbackDrive = 1.18;
    static constexpr double kInvFbDrive = 1.0 / kFeedbackDrive;
    static constexpr double kStageHr = 3.1;
    static constexpr double kInvHr = 1.0 / kStageHr;

    static double satOta(double x) { return kInvFbDrive * std::tanh(x * kFeedbackDrive); }
    static double dSatOta(double x) {
        const double t = std::tanh(x * kFeedbackDrive);
        return 1.0 - t * t;
    }
    static double satSt(double x) { return kStageHr * std::tanh(x * kInvHr); }
    static double dSatSt(double x) {
        const double t = std::tanh(x * kInvHr);
        return 1.0 - t * t;
    }

    double step(double in, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        for (int iter = 0; iter < 3; ++iter) {
            const double u = in - k * y3;
            const double su = satOta(u);
            const double dsu = dSatOta(u);

            const double t0 = satSt(y0), dt0 = dSatSt(y0);
            const double t1 = satSt(y1), dt1 = dSatSt(y1);
            const double t2 = satSt(y2), dt2 = dSatSt(y2);
            const double t3 = satSt(y3), dt3 = dSatSt(y3);

            const double f0 = y0 - s_[0] - g * (su - t0);
            const double f1 = y1 - s_[1] - g * (t0 - t1);
            const double f2 = y2 - s_[2] - g * (t1 - t2);
            const double f3 = y3 - s_[3] - g * (t2 - t3);

            const double a0 = 1.0 + g * dt0;
            const double a1 = 1.0 + g * dt1;
            const double a2 = 1.0 + g * dt2;
            const double a3 = 1.0 + g * dt3;

            const double b1 = g * dt0;
            const double b2 = g * dt1;
            const double b3 = g * dt2;
            const double c0 = g * k * dsu;

            const double g1 = b1 / a0;
            const double g2 = b2 / a1;
            const double g3 = b3 / a2;

            const double rhs3 = -f3 + g3 * (-f2 + g2 * (-f1 + g1 * (-f0)));
            const double d3 = rhs3 / (a3 + c0 * g1 * g2 * g3);
            const double d0 = (-f0 - c0 * d3) / a0;
            const double d1 = (-f1 + b1 * d0) / a1;
            const double d2 = (-f2 + b2 * d1) / a2;

            y0 += d0;
            y1 += d1;
            y2 += d2;
            y3 += d3;
        }

        const double su = satOta(in - k * y3);
        const double t0 = satSt(y0);
        const double t1 = satSt(y1);
        const double t2 = satSt(y2);
        const double t3 = satSt(y3);

        s_[0] = y0 + g * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0;
        y_[1] = y1;
        y_[2] = y2;
        y_[3] = y3;
        return y3;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double tiltAlpha_ = 0.8;
    double tiltLp_ = 0.0;
    double s_[4]{};
    double y_[4]{};
    uint32_t rng_ = 0x55AA33CCu;
};

// -----------------------------------------------------------------------------
// FilterCartridgeBank: Hosts all 4 cartridges with <= 4 ms clickless crossfade.
// -----------------------------------------------------------------------------
class FilterCartridgeBank {
public:
    static constexpr double kCrossfadeSec = 0.004; // 4 ms clickless transition (<= 5 ms target).

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        fadeSamples_ = std::max(1, static_cast<int>(std::lround(sampleRate_ * kCrossfadeSec)));
        mini_.setSampleRate(sampleRate_);
        sem_.setSampleRate(sampleRate_);
        tb303_.setSampleRate(sampleRate_);
        arp2600_.setSampleRate(sampleRate_);
        reset();
    }

    void reset() {
        mini_.reset();
        sem_.reset();
        tb303_.reset();
        arp2600_.reset();
        fadePos_ = fadeSamples_;
        prevCart_ = activeCart_;
    }

    void setCartridge(int cartIdx) {
        const int next = std::clamp(cartIdx, 0, 3);
        if (next == activeCart_) return;
        prevCart_ = activeCart_;
        activeCart_ = next;
        resetCartridge(activeCart_);
        fadePos_ = 0;
    }

    int activeCartridge() const noexcept { return activeCart_; }

    double process(double input, double cutoffHz, double res0to127, int semMode, double accent01) {
        const double yNew = processCart(activeCart_, input, cutoffHz, res0to127, semMode, accent01);
        if (fadePos_ >= fadeSamples_ || prevCart_ == activeCart_) {
            return yNew;
        }
        const double yOld = processCart(prevCart_, input, cutoffHz, res0to127, semMode, accent01);
        const double t = double(fadePos_) / double(fadeSamples_);
        ++fadePos_;
        return yOld * (1.0 - t) + yNew * t;
    }

private:
    void resetCartridge(int idx) {
        if (idx == 0) { mini_.reset(); return; }
        if (idx == 1) { sem_.reset(); return; }
        if (idx == 2) { tb303_.reset(); return; }
        arp2600_.reset();
    }

    double processCart(int idx, double in, double fc, double res, int semMode, double accent01) {
        if (idx == 0) return mini_.process(in, fc, res);
        if (idx == 1) return sem_.process(in, fc, res, semMode);
        if (idx == 2) return tb303_.process(in, fc, res, accent01);
        return arp2600_.process(in, fc, res);
    }

    double sampleRate_ = 48000.0;
    int fadeSamples_ = 192;
    int fadePos_ = 192;
    int activeCart_ = 0;
    int prevCart_ = 0;
    MiniLadderCartridge mini_;
    SemSvfCartridge sem_;
    Tb303DiodeCartridge tb303_;
    Arp2600Cartridge arp2600_;
};

} // namespace atc1
