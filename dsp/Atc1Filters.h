/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace atc1 {

inline constexpr double kPi = 3.14159265358979323846;

inline double flushDenorm(double x) noexcept { return std::abs(x) < 1e-30 ? 0.0 : x; }

// High-accuracy exp2 / tanh / tan without CRT calls (tanh maxErr < 5e-9, tan maxErr < 1e-10 on [0, 1.35]).
inline double fastExp2(double x) noexcept {
    constexpr double kLn2 = 0.69314718055994530942;
    x = std::clamp(x, -100.0, 100.0);
    const double t = static_cast<double>(static_cast<int64_t>(x + 0.5));
    const double nD = (t > x + 0.5) ? (t - 1.0) : t;
    const double u = (x - nD) * kLn2;
    const double poly = 1.0 + u * (1.0 + u * (0.5 + u * (1.0 / 6.0 + u * (1.0 / 24.0
        + u * (1.0 / 120.0 + u * (1.0 / 720.0 + u * (1.0 / 5040.0 + u * (1.0 / 40320.0))))))));
    const uint64_t bits = static_cast<uint64_t>(static_cast<int64_t>(nD) + 1023LL) << 52;
    double scale = 1.0;
    std::memcpy(&scale, &bits, sizeof(scale));
    return poly * scale;
}

inline double fastTanh(double x) noexcept {
    const double a = std::abs(x);
    if (a <= 1.8) {
        const double x2 = x * x;
        return x * (135135.0 + x2 * (17325.0 + x2 * (378.0 + x2)))
                 / (135135.0 + x2 * (62370.0 + x2 * (3150.0 + 28.0 * x2)));
    }
    if (a >= 19.0) return x > 0.0 ? 1.0 : -1.0;
    const double e = fastExp2(-2.88539008177792681472 * a);
    const double r = (1.0 - e) / (1.0 + e);
    return x > 0.0 ? r : -r;
}

inline double fastTan(double w) noexcept {
    if (w < 0.0 || w > 1.35) return std::tan(w);
    const double h = 0.5 * w;
    const double h2 = h * h;
    const double t = h * (135135.0 + h2 * (-17325.0 + h2 * (378.0 - h2)))
                       / (135135.0 + h2 * (-62370.0 + h2 * (3150.0 - 28.0 * h2)));
    return (2.0 * t) / (1.0 - t * t);
}

// Polyphase IIR half-band 2x resampler (de Soras elliptic design: -91 dB stopband, flat to 0.44 * fs).
struct HalfBand2x {
    static constexpr double kA0[4] = {0.0472898531, 0.3385179585, 0.6552730688, 0.8745126132};
    static constexpr double kA1[4] = {0.1727806110, 0.5069776792, 0.7764899192, 0.9589457184};
    double u0[5]{}, u1[5]{}, d0[5]{}, d1[5]{}, dp = 0.0;

    void reset() noexcept {
        for (int i = 0; i < 5; ++i) u0[i] = u1[i] = d0[i] = d1[i] = 0.0;
        dp = 0.0;
    }
    void flush() noexcept {
        for (int i = 0; i < 5; ++i) {
            u0[i] = flushDenorm(u0[i]);
            u1[i] = flushDenorm(u1[i]);
            d0[i] = flushDenorm(d0[i]);
            d1[i] = flushDenorm(d1[i]);
        }
        dp = flushDenorm(dp);
    }
    static inline double ap4(double x, double* t, const double* a) noexcept {
        const double y0 = a[0] * (x - t[1]) + t[0];
        const double y1 = a[1] * (y0 - t[2]) + t[1];
        const double y2 = a[2] * (y1 - t[3]) + t[2];
        const double y3 = a[3] * (y2 - t[4]) + t[3];
        t[0] = x; t[1] = y0; t[2] = y1; t[3] = y2; t[4] = y3;
        return y3;
    }
    inline void up(double x, double& a, double& b) noexcept {
        a = ap4(x, u0, kA0);
        b = ap4(x, u1, kA1);
    }
    inline double down(double a, double b) noexcept {
        const double y = 0.5 * (ap4(a, d0, kA0) + ap4(dp, d1, kA1));
        dp = b;
        return y;
    }
};

struct Oversampler {
    HalfBand2x s1, s2;
    void reset() noexcept { s1.reset(); s2.reset(); }
    void flush(int os) noexcept { s1.flush(); if (os == 4) s2.flush(); }
    template <typename Fn>
    inline double run(int os, double x, Fn&& fn) noexcept {
        if (os == 4) {
            double a, b, a0, a1, b0, b1;
            s1.up(x, a, b);
            s2.up(a, a0, a1);
            s2.up(b, b0, b1);
            const double y0 = fn(a0);
            const double y1 = fn(a1);
            const double y2 = fn(b0);
            const double y3 = fn(b1);
            const double d0 = s2.down(y0, y1);
            const double d1 = s2.down(y2, y3);
            return s1.down(d0, d1);
        }
        double a, b;
        s1.up(x, a, b);
        const double y0 = fn(a);
        const double y1 = fn(b);
        return s1.down(y0, y1);
    }
};

// Maps ATC-1 cutoff control (0..127 + modulation in semitone/unit space) to Hz (~16 Hz .. ~26.5 kHz).
// Calibrated so the ARP 2600 cartridge opens cleanly past 18-20 kHz (fixing the vintage 4072 12 kHz ceiling).
inline double cutoffParamToHz(double cutoff0to127) {
    const double c = std::clamp(cutoff0to127, -24.0, 148.0);
    // ~10.66 octaves across 0..127 (16.35 Hz at 0, ~26.5 kHz at 127).
    const double hz = 16.3516 * fastExp2(c * (10.66 / 127.0));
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
        cachedFc_ = -1.0;
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        resampler_.reset();
        rng_ = 0x13579BDFu;
    }

    // Resonance 0..127 -> ladder feedback k (crosses 4.00 self-oscillation threshold at ~100).
    static double resToK(double res0to127) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: Studio Electronics ATC-1 MINI cartridge resonance taper.
        return std::pow(r, 0.72) * 4.75;
    }

    double process(double input, double cutoffHz, double res0to127) {
        if (res0to127 != cachedRes_) {
            cachedRes_ = res0to127;
            cachedK_ = resToK(res0to127);
        }
        const double k = cachedK_;
        if (cutoffHz != cachedFc_) {
            cachedFc_ = cutoffHz;
            const double osSr = sampleRate_ * double(os_);
            const double fc = std::clamp(cutoffHz, 1.0, osSr * 0.42);
            cachedG_ = fastTan(kPi * fc / osSr);
        }
        const double g = cachedG_;
        const double out = resampler_.run(os_, input, [&](double xs) noexcept {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            return step(xs + thermal, g, k);
        });
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
        resampler_.flush(os_);
        return out;
    }

private:
    // Documented (RCA/Intersil CA3046 datasheet): differential V_BE offset <= 5 mV max
    // (1.45 mV typical ladder mismatch / 2*V_T(51.7 mV) = 0.028, zero DC at quiescence).
    static constexpr double kBias = 0.028;
    static constexpr double kBiasTanh = 0.0279926846; // tanh(0.028)
    static constexpr double kStageHeadroom = 4.2;
    static constexpr double kInvHeadroom = 1.0 / kStageHeadroom;

    static inline void satInBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x + kBias);
        v = t - kBiasTanh;
        dv = 1.0 - t * t;
    }
    static inline void satStBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvHeadroom);
        v = kStageHeadroom * t;
        dv = 1.0 - t * t;
    }

    double step(double in, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        constexpr double kDrive = 0.92;
        constexpr double kInvDrive = 1.0 / kDrive;
        const double xIn = in * kDrive;
        double su = 0.0, t0 = 0.0, t1 = 0.0, t2 = 0.0, t3 = 0.0;
        bool converged = false;

        for (int iter = 0; iter < 3; ++iter) {
            double dsu, dt0, dt1, dt2, dt3;
            satInBoth(xIn - k * y3, su, dsu);
            satStBoth(y0, t0, dt0);
            satStBoth(y1, t1, dt1);
            satStBoth(y2, t2, dt2);
            satStBoth(y3, t3, dt3);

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

            const double a01 = a0 * a1;
            const double invA012 = 1.0 / (a01 * a2);
            const double invA2 = a01 * invA012;
            const double invA01 = a2 * invA012;
            const double invA0 = a1 * invA01;
            const double invA1 = a0 * invA01;
            const double g1 = b1 * invA0;
            const double g2 = b2 * invA1;
            const double g3 = b3 * invA2;

            const double rhs3 = -f3 + g3 * (-f2 + g2 * (-f1 + g1 * (-f0)));
            const double d3 = rhs3 / (a3 + c0 * g1 * g2 * g3);
            const double d0 = (-f0 - c0 * d3) * invA0;
            const double d1 = (-f1 + b1 * d0) * invA1;
            const double d2 = (-f2 + b2 * d1) * invA2;

            y0 += d0; y1 += d1; y2 += d2; y3 += d3;
            if (std::abs(d0) + std::abs(d1) + std::abs(d2) + std::abs(d3) < 1e-8) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            double dummy;
            satInBoth(xIn - k * y3, su, dummy);
            satStBoth(y0, t0, dummy); satStBoth(y1, t1, dummy);
            satStBoth(y2, t2, dummy); satStBoth(y3, t3, dummy);
        }

        s_[0] = y0 + g * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return y3 * kInvDrive;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double cachedRes_ = -1.0;
    double cachedK_ = 0.0;
    double cachedFc_ = -1.0;
    double cachedG_ = 0.0;
    double s_[4]{};
    double y_[4]{};
    Oversampler resampler_;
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
        cachedFc_ = -1.0;
        reset();
    }

    void reset() {
        ic1_ = 0.0;
        ic2_ = 0.0;
        resampler_.reset();
    }

    double process(double input, double cutoffHz, double res0to127, int mode) {
        if (res0to127 != cachedRes_) {
            cachedRes_ = res0to127;
            const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
            cachedDamp_ = 2.0 - 1.855 * std::pow(r, 0.78);
        }
        const double damp = cachedDamp_;
        if (cutoffHz != cachedFc_) {
            cachedFc_ = cutoffHz;
            const double osSr = sampleRate_ * double(os_);
            const double fc = std::clamp(cutoffHz, 1.0, osSr * 0.42);
            cachedG_ = fastTan(kPi * fc / osSr);
        }
        const double g = cachedG_;
        const double out = resampler_.run(os_, input, [&](double xs) noexcept { return step(xs, g, damp, mode); });
        ic1_ = flushDenorm(ic1_);
        ic2_ = flushDenorm(ic2_);
        resampler_.flush(os_);
        return out;
    }

private:
    static inline double otaSat(double x) noexcept {
        // estimate: soft CA3080 differential OTA saturation giving silky SEM midrange.
        return 1.65 * fastTanh(x * (1.0 / 1.65));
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
    double cachedRes_ = -1.0;
    double cachedDamp_ = 2.0;
    double cachedFc_ = -1.0;
    double cachedG_ = 0.0;
    double ic1_ = 0.0;
    double ic2_ = 0.0;
    Oversampler resampler_;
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
        cachedFc_ = -1.0;
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        hpInPrev_ = 0.0;
        hpOutPrev_ = 0.0;
        resampler_.reset();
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

        if (res0to127 != cachedRes_ || accent01 != cachedAcc_) {
            cachedRes_ = res0to127;
            cachedAcc_ = accent01;
            cachedK_ = resToK(res0to127, accent01);
        }
        const double k = cachedK_;
        const double osSr = sampleRate_ * double(os_);
        // Compensate the +1.1597x resonant peak shift (1 - 1/1.1597 = 0.1377) gently only near
        // self-oscillation so pitch-tracking self-oscillation tracks cutoff while squelch stays iconic.
        const double resNorm = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        const double pitchComp = 1.0 - 0.1377 * std::clamp((resNorm - 0.75) / 0.25, 0.0, 1.0);
        const double fc = std::clamp(cutoffHz * pitchComp, 1.0, osSr * 0.36);
        if (fc != cachedFc_) {
            cachedFc_ = fc;
            cachedG_ = fastTan(kPi * fc / osSr);
        }
        const double g = cachedG_;
        // Documented (Roland TB-303 schematic): C18 = 0.018 uF vs C19/C24/C26 = 0.033 uF -> ratio 11/6.
        const double g0 = std::min(g * (11.0 / 6.0), 12.0);
        const double drive = 1.08 + 0.52 * std::clamp(accent01, 0.0, 1.0);

        const double out = resampler_.run(os_, hp * drive, [&](double xs) noexcept {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            return step(xs + thermal, g0, g, k);
        });
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
        hpOutPrev_ = flushDenorm(hpOutPrev_);
        resampler_.flush(os_);
        return out;
    }

private:
    // estimate: diode ladder soft clipping (harder asymmetric squelch than Moog transistor pair).
    static constexpr double kBias = -0.055;
    static constexpr double kBiasTanh = -0.0549446217; // tanh(-0.055)
    static constexpr double kStageHr = 2.6;
    static constexpr double kInvHr = 1.0 / kStageHr;

    static inline void satDiodeInBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x + kBias);
        v = t - kBiasTanh;
        dv = 1.0 - t * t;
    }
    static inline void satDiodeStBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvHr);
        v = kStageHr * t;
        dv = 1.0 - t * t;
    }

    double step(double in, double g0, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        double su = 0.0, t0 = 0.0, t1 = 0.0, t2 = 0.0, t3 = 0.0;
        bool converged = false;
        for (int iter = 0; iter < 3; ++iter) {
            double dsu, dt0, dt1, dt2, dt3;
            satDiodeInBoth(in - k * y3, su, dsu);
            satDiodeStBoth(y0, t0, dt0);
            satDiodeStBoth(y1, t1, dt1);
            satDiodeStBoth(y2, t2, dt2);
            satDiodeStBoth(y3, t3, dt3);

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

            const double a01 = a0 * a1;
            const double invA012 = 1.0 / (a01 * a2);
            const double invA2 = a01 * invA012;
            const double invA01 = a2 * invA012;
            const double invA0 = a1 * invA01;
            const double invA1 = a0 * invA01;
            const double g1 = b1 * invA0;
            const double g2 = b2 * invA1;
            const double g3 = b3 * invA2;

            const double rhs3 = -f3 + g3 * (-f2 + g2 * (-f1 + g1 * (-f0)));
            const double d3 = rhs3 / (a3 + c0 * g1 * g2 * g3);
            const double d0 = (-f0 - c0 * d3) * invA0;
            const double d1 = (-f1 + b1 * d0) * invA1;
            const double d2 = (-f2 + b2 * d1) * invA2;

            y0 += d0; y1 += d1; y2 += d2; y3 += d3;
            if (std::abs(d0) + std::abs(d1) + std::abs(d2) + std::abs(d3) < 1e-8) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            double dummy;
            satDiodeInBoth(in - k * y3, su, dummy);
            satDiodeStBoth(y0, t0, dummy); satDiodeStBoth(y1, t1, dummy);
            satDiodeStBoth(y2, t2, dummy); satDiodeStBoth(y3, t3, dummy);
        }

        s_[0] = y0 + g0 * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return y3;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double cachedRes_ = -1.0;
    double cachedAcc_ = -1.0;
    double cachedK_ = 0.0;
    double cachedFc_ = -1.0;
    double cachedG_ = 0.0;
    double hpCoeff_ = 0.997;
    double hpInPrev_ = 0.0;
    double hpOutPrev_ = 0.0;
    double s_[4]{};
    double y_[4]{};
    Oversampler resampler_;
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
        cachedFc_ = -1.0;
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        tiltLp_ = 0.0;
        resampler_.reset();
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

        if (res0to127 != cachedRes_) {
            cachedRes_ = res0to127;
            cachedK_ = resToK(res0to127);
        }
        const double k = cachedK_;
        if (cutoffHz != cachedFc_) {
            cachedFc_ = cutoffHz;
            const double osSr = sampleRate_ * double(os_);
            const double fc = std::clamp(cutoffHz, 1.0, osSr * 0.44);
            cachedG_ = fastTan(kPi * fc / osSr);
        }
        const double g = cachedG_;

        // Partial passband compensation keeps ARP 2600 punchy under resonance (unlike MINI bass drop).
        const double comp = 1.0 + 0.36 * (std::min(k, 4.0) * 0.25);

        const double out = resampler_.run(os_, focusedIn * comp, [&](double xs) noexcept {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            return step(xs + thermal, g, k);
        });
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
        tiltLp_ = flushDenorm(tiltLp_);
        resampler_.flush(os_);
        return out;
    }

private:
    // estimate: symmetric, firmer OTA/diode clipping compared to Moog transistor pair.
    static constexpr double kFeedbackDrive = 1.18;
    static constexpr double kInvFbDrive = 1.0 / kFeedbackDrive;
    static constexpr double kStageHr = 3.1;
    static constexpr double kInvHr = 1.0 / kStageHr;

    static inline void satOtaBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kFeedbackDrive);
        v = kInvFbDrive * t;
        dv = 1.0 - t * t;
    }
    static inline void satStBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvHr);
        v = kStageHr * t;
        dv = 1.0 - t * t;
    }

    double step(double in, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        double su = 0.0, t0 = 0.0, t1 = 0.0, t2 = 0.0, t3 = 0.0;
        bool converged = false;
        for (int iter = 0; iter < 3; ++iter) {
            double dsu, dt0, dt1, dt2, dt3;
            satOtaBoth(in - k * y3, su, dsu);
            satStBoth(y0, t0, dt0);
            satStBoth(y1, t1, dt1);
            satStBoth(y2, t2, dt2);
            satStBoth(y3, t3, dt3);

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

            const double a01 = a0 * a1;
            const double invA012 = 1.0 / (a01 * a2);
            const double invA2 = a01 * invA012;
            const double invA01 = a2 * invA012;
            const double invA0 = a1 * invA01;
            const double invA1 = a0 * invA01;
            const double g1 = b1 * invA0;
            const double g2 = b2 * invA1;
            const double g3 = b3 * invA2;

            const double rhs3 = -f3 + g3 * (-f2 + g2 * (-f1 + g1 * (-f0)));
            const double d3 = rhs3 / (a3 + c0 * g1 * g2 * g3);
            const double d0 = (-f0 - c0 * d3) * invA0;
            const double d1 = (-f1 + b1 * d0) * invA1;
            const double d2 = (-f2 + b2 * d1) * invA2;

            y0 += d0; y1 += d1; y2 += d2; y3 += d3;
            if (std::abs(d0) + std::abs(d1) + std::abs(d2) + std::abs(d3) < 1e-8) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            double dummy;
            satOtaBoth(in - k * y3, su, dummy);
            satStBoth(y0, t0, dummy); satStBoth(y1, t1, dummy);
            satStBoth(y2, t2, dummy); satStBoth(y3, t3, dummy);
        }

        s_[0] = y0 + g * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return y3;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double invOs_ = 0.25;
    double cachedRes_ = -1.0;
    double cachedK_ = 0.0;
    double cachedFc_ = -1.0;
    double cachedG_ = 0.0;
    double tiltAlpha_ = 0.8;
    double tiltLp_ = 0.0;
    double s_[4]{};
    double y_[4]{};
    Oversampler resampler_;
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
