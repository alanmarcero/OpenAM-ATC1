/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace atc1 {

inline constexpr double kPi = 3.14159265358979323846;

inline double flushDenorm(double x) noexcept {
    return (std::isfinite(x) && std::abs(x) >= 1e-30) ? x : 0.0;
}

// High-accuracy exp2 / tanh / tan without CRT calls (tanh maxErr < 5e-9, tan maxErr < 1e-10 on [0, 1.35]).
inline double fastExp2(double x) noexcept {
    constexpr double kLn2 = 0.69314718055994530942;
    if (!(x >= -100.0)) return 0.0;
    if (x > 100.0) x = 100.0;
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
    if (!(x == x)) return 0.0;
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
    if (!(w >= 0.0)) return 0.0;
    if (w > 1.35) return std::tan(w);
    const double h = 0.5 * w;
    const double h2 = h * h;
    const double t = h * (135135.0 + h2 * (-17325.0 + h2 * (378.0 - h2)))
                       / (135135.0 + h2 * (-62370.0 + h2 * (3150.0 - 28.0 * h2)));
    return (2.0 * t) / (1.0 - t * t);
}

// 4x oversampling up to 80 kHz, 2x above (avoids the 50 kHz transition cliff; matches OpenAM-01 convention).
inline int oversampleFactorFor(double sr) noexcept {
    return sr > 80000.0 ? 2 : 4;
}

// Impulse-peak group delay in base-rate samples of the de Soras polyphase half-band stack.
inline int oversamplerLatencySamples(double sr) noexcept {
    return oversampleFactorFor(sr) == 4 ? 6 : 4;
}

// Solves the 4x4 cyclic lower-bidiagonal ZDF Jacobian J * d = -f for MINI and ARP 4072/4075 ladders.
inline double solveCyclicLower4(double f0, double f1, double f2, double f3,
                                double a0, double a1, double a2, double a3,
                                double b1, double b2, double b3, double c0,
                                double& y0, double& y1, double& y2, double& y3) noexcept {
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
    return std::abs(d0) + std::abs(d1) + std::abs(d2) + std::abs(d3);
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
    if (!std::isfinite(cutoff0to127)) return 14.0;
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
        os_ = oversampleFactorFor(sampleRate_);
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
    // estimate: discrete matched TO-92 pair V_BE mismatch (~1.45 mV / 2*V_T = 0.028) and stage headroom.
    static constexpr double kBias = 0.028;
    static constexpr double kBiasTanh = 0.0279926846; // tanh(0.028)
    static constexpr double kStageHeadroom = 2.4;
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

            const double delta = solveCyclicLower4(
                f0, f1, f2, f3,
                1.0 + g * dt0, 1.0 + g * dt1, 1.0 + g * dt2, 1.0 + g * dt3,
                g * dt0, g * dt1, g * dt2, g * k * dsu,
                y0, y1, y2, y3);
            if (delta < 1e-8) {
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
// External 1996 ATC-1 SEM cartridge offered LP/HP switch; ATC-X exposed LP/BP.
// Sits cleanly at the threshold of self-oscillation (ATC-1 manual p. 8).
// -----------------------------------------------------------------------------
class SemSvfCartridge {
public:
    enum Mode : int { LP = 0, BP = 1, HP = 2, NOTCH = 3 };

    SemSvfCartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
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
            // estimate: SEM feedback damping floor (0.145) and curve exponent (0.78) at threshold.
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
        // Nonlinear feedback damping keeps resonant peak below runaway self-oscillation.
        const double fbComp = 1.0 + 0.18 * std::min(4.0, ic1_ * ic1_);
        const double kEff = damp * fbComp;

        // Exact TPT SVF solve; keep integrators linear so LF resonance and notch null remain accurate.
        const double denom = 1.0 + g * (g + kEff);
        const double hp = (x - (kEff + g) * ic1_ - ic2_) / denom;
        const double v1 = g * hp;
        const double bp = v1 + ic1_;
        const double v2 = g * bp;
        const double lp = v2 + ic2_;

        ic1_ = bp + v1;
        ic2_ = lp + v2;

        double raw = lp;
        if (mode == BP) raw = bp;
        if (mode == HP) raw = hp;
        if (mode == NOTCH) raw = lp + hp;
        return otaSat(raw);
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double cachedRes_ = -1.0;
    double cachedDamp_ = 2.0;
    double cachedFc_ = -1.0;
    double cachedG_ = 0.0;
    double ic1_ = 0.0;
    double ic2_ = 0.0;
    Oversampler resampler_;
};

// -----------------------------------------------------------------------------
// Cartridge 2: 303 - ~18 dB/oct Unbuffered Roland TB-303 Diode Ladder
// Uses Stinchcombe's unbuffered 4-stage diode ladder (G0=2, C0=1; k_osc=17.0,
// w_osc=sqrt(2)*w0, w3=0.1494*w0, w_osc=9.469*w3) with the diode2 feedback-path
// AC-coupling HPF pair (92.0 Hz & 15.5 Hz, preserving sub-bass under resonance).
// Self-oscillates above Resonance ~100 (ATC-1 manual p. 8).
// -----------------------------------------------------------------------------
class Tb303DiodeCartridge {
public:
    Tb303DiodeCartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
        const double osSr = sampleRate_ * double(os_);
        // Documented (Stinchcombe diode2): top two feedback coupling-network corners (92.0 Hz, 15.5 Hz).
        fbHpG1_ = fastTan(kPi * 92.0 / osSr);
        fbHpA1_ = 1.0 / (1.0 + fbHpG1_);
        fbHpG2_ = fastTan(kPi * 15.5 / osSr);
        fbHpA2_ = 1.0 / (1.0 + fbHpG2_);
        inLpAlpha_ = 1.0 - std::exp(-2.0 * kPi * 120.0 / sampleRate_);
        cachedFc_ = -1.0;
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        fbHpS1_ = 0.0;
        fbHpS2_ = 0.0;
        inLp_ = 0.0;
        resampler_.reset();
        rng_ = 0x2468ACE1u;
    }

    // Unbuffered diode ladder linear threshold is k=17.0 (~19.2 with feedback HPF); crosses near Res ~100.
    static double resToK(double res0to127, double accent01) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: ATC-1 303 cartridge resonance taper + CC 119 Accent resonant bite.
        const double rAcc = std::min(1.0, r + accent01 * 0.10 * (1.0 - 0.5 * r));
        return std::pow(rAcc, 0.72) * 23.0;
    }

    double process(double input, double cutoffHz, double res0to127, double accent01) {
        if (res0to127 != cachedRes_ || accent01 != cachedAcc_) {
            cachedRes_ = res0to127;
            cachedAcc_ = accent01;
            cachedK_ = resToK(res0to127, accent01);
        }
        const double k = cachedK_;
        const double osSr = sampleRate_ * double(os_);
        // Constant w0 = 2.0 * cutoffHz places ~18 dB/oct transition between SEM and MINI without Res pitch droop.
        const double fc = std::clamp(cutoffHz * 2.0, 1.0, osSr * 0.40);
        if (fc != cachedFc_) {
            cachedFc_ = fc;
            cachedG_ = fastTan(kPi * fc / osSr);
        }
        const double g = cachedG_;
        const double drive = 1.08 + 0.52 * std::clamp(accent01, 0.0, 1.0);
        // Feedforward sub-bass retention matching hardware's fat resonant 40 Hz floor (SOS Nov 1996).
        inLp_ += inLpAlpha_ * (input - inLp_);
        const double compIn = input + 0.22 * k * inLp_;
        const double out = resampler_.run(os_, compIn * drive, [&](double xs) noexcept {
            rng_ = rng_ * 1664525u + 1013904223u;
            const double thermal = (double(int32_t(rng_)) * (1.0 / 2147483648.0)) * 2.5e-6;
            return step(xs + thermal, g, k);
        });
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
        fbHpS1_ = flushDenorm(fbHpS1_);
        fbHpS2_ = flushDenorm(fbHpS2_);
        inLp_ = flushDenorm(inLp_);
        resampler_.flush(os_);
        return out / drive;
    }

private:
    // estimate: diode ladder soft clipping (harder asymmetric squelch than Moog transistor pair).
    static constexpr double kBias = -0.055;
    static constexpr double kBiasTanh = -0.0549446217; // tanh(-0.055)
    static constexpr double kInHr = 3.6;
    static constexpr double kInvInHr = 1.0 / kInHr;
    static constexpr double kStageHr = 9.5;
    static constexpr double kInvHr = 1.0 / kStageHr;

    static inline void satDiodeInBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvInHr + kBias);
        v = kInHr * (t - kBiasTanh);
        dv = 1.0 - t * t;
    }
    static inline void satDiodeStBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvHr);
        v = kStageHr * t;
        dv = 1.0 - t * t;
    }

    double step(double in, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        double su = 0.0, t0 = 0.0, t1 = 0.0, t2 = 0.0, t3 = 0.0;
        const double fbGain = fbHpA1_ * fbHpA2_;
        bool converged = false;

        for (int iter = 0; iter < 4; ++iter) {
            const double hp1 = fbHpA1_ * (y3 - fbHpS1_);
            const double hp2 = fbHpA2_ * (hp1 - fbHpS2_);
            double dsu, dt0, dt1, dt2, dt3;
            satDiodeInBoth(in - k * hp2, su, dsu);
            satDiodeStBoth(y0, t0, dt0);
            satDiodeStBoth(y1, t1, dt1);
            satDiodeStBoth(y2, t2, dt2);
            satDiodeStBoth(y3, t3, dt3);

            const double r0 = -(y0 - s_[0] - g * (2.0 * su - 3.0 * t0 + t1));
            const double r1 = -(y1 - s_[1] - g * (t0 - 2.0 * t1 + t2));
            const double r2 = -(y2 - s_[2] - g * (t1 - 2.0 * t2 + t3));
            const double r3 = -(y3 - s_[3] - g * (t2 - t3));

            // Exact backward elimination on the tridiagonal + corner (0, 3) Jacobian.
            const double a3 = 1.0 + g * dt3;
            const double p3 = r3 / a3;
            const double q3 = (g * dt2) / a3;

            const double u2 = -g * dt3;
            const double m2 = (1.0 + 2.0 * g * dt2) + u2 * q3;
            const double p2 = (r2 - u2 * p3) / m2;
            const double q2 = (g * dt1) / m2;

            const double u1 = -g * dt2;
            const double m1 = (1.0 + 2.0 * g * dt1) + u1 * q2;
            const double p1 = (r1 - u1 * p2) / m1;
            const double q1 = (g * dt0) / m1;

            const double p30 = p3 + q3 * (p2 + q2 * p1);
            const double q30 = q3 * q2 * q1;
            const double u0 = -g * dt1;
            const double c = 2.0 * g * k * fbGain * dsu;
            const double d0 = (r0 - u0 * p1 - c * p30) / ((1.0 + 3.0 * g * dt0) + u0 * q1 + c * q30);
            const double d1 = p1 + q1 * d0;
            const double d2 = p2 + q2 * d1;
            const double d3 = p3 + q3 * d2;

            y0 += d0; y1 += d1; y2 += d2; y3 += d3;
            if (std::abs(d0) + std::abs(d1) + std::abs(d2) + std::abs(d3) < 1e-8) {
                converged = true;
                break;
            }
        }
        const double hp1 = fbHpA1_ * (y3 - fbHpS1_);
        const double lp1 = fbHpG1_ * hp1 + fbHpS1_;
        const double hp2 = fbHpA2_ * (hp1 - fbHpS2_);
        const double lp2 = fbHpG2_ * hp2 + fbHpS2_;
        if (!converged) {
            double dummy;
            satDiodeInBoth(in - k * hp2, su, dummy);
            satDiodeStBoth(y0, t0, dummy); satDiodeStBoth(y1, t1, dummy);
            satDiodeStBoth(y2, t2, dummy); satDiodeStBoth(y3, t3, dummy);
        }

        fbHpS1_ = 2.0 * lp1 - fbHpS1_;
        fbHpS2_ = 2.0 * lp2 - fbHpS2_;
        s_[0] = y0 + g * (2.0 * su - 3.0 * t0 + t1);
        s_[1] = y1 + g * (t0 - 2.0 * t1 + t2);
        s_[2] = y2 + g * (t1 - 2.0 * t2 + t3);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return y3;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double cachedRes_ = -1.0;
    double cachedAcc_ = -1.0;
    double cachedK_ = 0.0;
    double cachedFc_ = -1.0;
    double cachedG_ = 0.0;
    double fbHpG1_ = 0.0;
    double fbHpA1_ = 1.0;
    double fbHpG2_ = 0.0;
    double fbHpA2_ = 1.0;
    double fbHpS1_ = 0.0;
    double fbHpS2_ = 0.0;
    double inLpAlpha_ = 0.015;
    double inLp_ = 0.0;
    double s_[4]{};
    double y_[4]{};
    Oversampler resampler_;
    uint32_t rng_ = 0x2468ACE1u;
};

// -----------------------------------------------------------------------------
// Cartridge 3: 2600 - 24 dB/oct ARP 4072/4075-Style Cascaded Differential OTA Filter
// Distinct from the earlier 4012 transistor ladder: each of the 4 poles saturates
// its differential input sat(y_{i-1} - y_i), with diode-clipped resonant feedback,
// fixed 4072 12 kHz ceiling (opens > 20 kHz), and passband resonance compensation.
// -----------------------------------------------------------------------------
class Arp2600Cartridge {
public:
    Arp2600Cartridge() { reset(); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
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
        // estimate: ARP 4072/4075 resonance law crossing k=4.0 at res ~ 100.
        return std::pow(r, 0.74) * 4.78;
    }

    double process(double input, double cutoffHz, double res0to127) {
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
        // Passband resonance compensation keeps 40 Hz low-end punch (~-4.4 dB at k=4 vs -14 dB uncompensated).
        const double comp = 1.0 + 0.50 * std::min(k, 4.0);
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
    // estimate: symmetric, firmer OTA/diode feedback and differential stage clipping.
    static constexpr double kFeedbackDrive = 1.18;
    static constexpr double kInvFbDrive = 1.0 / kFeedbackDrive;
    static constexpr double kDiffHr = 1.85;
    static constexpr double kInvDiffHr = 1.0 / kDiffHr;

    static inline void satFbBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kFeedbackDrive);
        v = kInvFbDrive * t;
        dv = 1.0 - t * t;
    }
    static inline void satDiffBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvDiffHr);
        v = kDiffHr * t;
        dv = 1.0 - t * t;
    }

    double step(double in, double g, double k) {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        double q0 = 0.0, q1 = 0.0, q2 = 0.0, q3 = 0.0;
        bool converged = false;
        for (int iter = 0; iter < 3; ++iter) {
            double fb, dfb, dq0, dq1, dq2, dq3;
            satFbBoth(y3, fb, dfb);
            const double u = in - k * fb;
            satDiffBoth(u - y0, q0, dq0);
            satDiffBoth(y0 - y1, q1, dq1);
            satDiffBoth(y1 - y2, q2, dq2);
            satDiffBoth(y2 - y3, q3, dq3);

            const double f0 = y0 - s_[0] - g * q0;
            const double f1 = y1 - s_[1] - g * q1;
            const double f2 = y2 - s_[2] - g * q2;
            const double f3 = y3 - s_[3] - g * q3;

            const double delta = solveCyclicLower4(
                f0, f1, f2, f3,
                1.0 + g * dq0, 1.0 + g * dq1, 1.0 + g * dq2, 1.0 + g * dq3,
                g * dq1, g * dq2, g * dq3, g * dq0 * k * dfb,
                y0, y1, y2, y3);
            if (delta < 1e-8) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            double fb, dummy;
            satFbBoth(y3, fb, dummy);
            satDiffBoth(in - k * fb - y0, q0, dummy);
            satDiffBoth(y0 - y1, q1, dummy);
            satDiffBoth(y1 - y2, q2, dummy);
            satDiffBoth(y2 - y3, q3, dummy);
        }

        s_[0] = y0 + g * q0;
        s_[1] = y1 + g * q1;
        s_[2] = y2 + g * q2;
        s_[3] = y3 + g * q3;
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return y3;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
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
// Per-slot weights keep rapid A->B->C mid-fade switches strictly continuous.
// -----------------------------------------------------------------------------
class FilterCartridgeBank {
public:
    static constexpr double kCrossfadeSec = 0.004;

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        fadeStep_ = 1.0 / double(std::max(1, static_cast<int>(std::lround(sampleRate_ * kCrossfadeSec))));
        mini_.setSampleRate(sampleRate_);
        sem_.setSampleRate(sampleRate_);
        tb303_.setSampleRate(sampleRate_);
        arp2600_.setSampleRate(sampleRate_);
        reset();
    }

    int latencySamples() const noexcept { return oversamplerLatencySamples(sampleRate_); }

    void reset() {
        mini_.reset();
        sem_.reset();
        tb303_.reset();
        arp2600_.reset();
        for (int i = 0; i < 4; ++i) {
            weights_[i] = (i == activeCart_) ? 1.0 : 0.0;
        }
    }

    void setCartridge(int cartIdx) {
        const int next = std::clamp(cartIdx, 0, 3);
        if (next == activeCart_) return;
        if (weights_[next] <= 0.0) {
            resetCartridge(next);
        }
        activeCart_ = next;
    }

    int activeCartridge() const noexcept { return activeCart_; }

    double process(double input, double cutoffHz, double res0to127, int semMode, double accent01) {
        bool fading = false;
        for (int i = 0; i < 4; ++i) {
            if (weights_[i] != (i == activeCart_ ? 1.0 : 0.0)) {
                fading = true;
                break;
            }
        }
        if (!fading) {
            return processCart(activeCart_, input, cutoffHz, res0to127, semMode, accent01);
        }
        double sum = 0.0;
        double wSum = 0.0;
        for (int i = 0; i < 4; ++i) {
            const double target = (i == activeCart_) ? 1.0 : 0.0;
            const double wPrev = weights_[i];
            if (wPrev <= 0.0 && target <= 0.0) continue;
            const double y = processCart(i, input, cutoffHz, res0to127, semMode, accent01);
            sum += y * wPrev;
            wSum += wPrev;
            if (wPrev < target) weights_[i] = std::min(target, wPrev + fadeStep_);
            if (wPrev > target) weights_[i] = std::max(target, wPrev - fadeStep_);
        }
        return wSum > 0.0 ? (sum / wSum) : 0.0;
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
    double fadeStep_ = 1.0 / 192.0;
    int activeCart_ = 0;
    double weights_[4]{ 1.0, 0.0, 0.0, 0.0 };
    MiniLadderCartridge mini_;
    SemSvfCartridge sem_;
    Tb303DiodeCartridge tb303_;
    Arp2600Cartridge arp2600_;
};

} // namespace atc1
