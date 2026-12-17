/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace atc1 {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kLn2 = 0.69314718055994530942;

inline double flushDenorm(double x) noexcept {
    return (std::isfinite(x) && std::abs(x) >= 1e-30) ? x : 0.0;
}

// High-accuracy exp2 / tanh / tan without CRT calls (tanh maxErr < 5e-9, tan maxErr < 1e-10 on [0, 1.35]).
inline double fastExp2(double x) noexcept {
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

// CRT-free ln(1 + u) on [0, 1] (maxErr < 1.1e-7) for the SEM diode softplus.
inline double fastLog1p01(double u) noexcept {
    const double t = u / (2.0 + u);
    const double t2 = t * t;
    return 2.0 * t * (1.0 + t2 * (1.0 / 3.0 + t2 * (1.0 / 5.0
        + t2 * (1.0 / 7.0 + t2 * (1.0 / 9.0 + t2 * (1.0 / 11.0))))));
}

inline void tanhBoth(double x, double& v, double& dv) noexcept {
    v = fastTanh(x);
    dv = 1.0 - v * v;
}

inline double nextThermal(uint32_t& rng) noexcept {
    rng = rng * 1664525u + 1013904223u;
    return (double(int32_t(rng)) * (1.0 / 2147483648.0)) * 2.5e-6;
}

// 4x oversampling up to 80 kHz, 2x above (avoids the 50 kHz transition cliff; matches OpenAM-01 convention).
inline int oversampleFactorFor(double sr) noexcept {
    return sr > 80000.0 ? 2 : 4;
}

// Impulse-peak group delay in base-rate samples of the de Soras polyphase half-band stack.
inline int oversamplerLatencySamples(double sr) noexcept {
    return oversampleFactorFor(sr) == 4 ? 6 : 4;
}

// Solves the 4x4 cyclic lower-bidiagonal ZDF Jacobian J * d = -f for MINI and ARP 4072 filters.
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

// 1-pole TPT bilinear section H(s) = kHp*hp + kLp*lp with exact zero-delay derivative for NR loops.
struct TptFilter1 {
    double g = 0.0;
    double a = 1.0;
    double kLp = 1.0;
    double d = 1.0;
    double s = 0.0;

    static inline double warp(double hz, double sr) noexcept {
        return fastTan(kPi * std::clamp(hz, 0.01, sr * 0.45) / sr);
    }
    void setCoeffs(double gp, double hpGain, double lpGain) noexcept {
        g = gp;
        a = 1.0 / (1.0 + gp);
        kLp = lpGain;
        d = a * (hpGain + lpGain * gp);
    }
    void setHp(double hz, double sr) noexcept { setCoeffs(warp(hz, sr), 1.0, 0.0); }
    void setPzHfUnity(double fz, double fp, double sr) noexcept {
        const double gp = warp(fp, sr);
        setCoeffs(gp, 1.0, warp(fz, sr) / gp);
    }
    void reset() noexcept { s = 0.0; }
    void flush() noexcept { s = flushDenorm(s); }
    inline double eval(double x) const noexcept { return d * (x - s) + kLp * s; }
    inline double deriv() const noexcept { return d; }
    inline void commit(double x) noexcept { s = 2.0 * (g * a * (x - s) + s) - s; }
};

// Caches bilinear-warped cutoff g; returns clamped Hz on miss (1.0 on non-finite) or 0.0 on hit.
struct CutoffCache {
    double fc = -1.0;
    double g = 0.0;
    void reset() noexcept { fc = -1.0; }
    inline double update(double cutoffHz, double osSr, double maxRatio, double scale = 1.0) noexcept {
        if (cutoffHz == fc) return 0.0;
        fc = cutoffHz;
        const double clamped = std::isfinite(cutoffHz) ? std::clamp(cutoffHz, 1.0, osSr * maxRatio) : 1.0;
        g = fastTan(kPi * clamped / osSr) * scale;
        return clamped;
    }
};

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
    inline void upsample(int os, double x, double out[4]) noexcept {
        if (os == 4) {
            double a = 0.0, b = 0.0;
            s1.up(x, a, b);
            s2.up(a, out[0], out[1]);
            s2.up(b, out[2], out[3]);
            return;
        }
        s1.up(x, out[0], out[1]);
    }
    inline double downsample(int os, const double in[4]) noexcept {
        if (os == 4) {
            const double d0 = s2.down(in[0], in[1]);
            const double d1 = s2.down(in[2], in[3]);
            return s1.down(d0, d1);
        }
        return s1.down(in[0], in[1]);
    }
    template <typename Fn>
    inline double run(int os, double x, Fn&& fn) noexcept {
        double sub[4]{};
        double out[4]{};
        upsample(os, x, sub);
        const int n = (os == 4) ? 4 : 2;
        for (int i = 0; i < n; ++i) out[i] = fn(sub[i]);
        return downsample(os, out);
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
// Cartridge 0: MINI - 24 dB/oct Minimoog Model D Transistor Ladder (2001 CA3046-style hybrid)
// -----------------------------------------------------------------------------
class MiniLadderCartridge {
public:
    MiniLadderCartridge() { setSampleRate(48000.0); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
        // Minimoog Board 4 symmetric C5/C1 (0.22 uF) into R31/R38 (47K) inside the feedback loop.
        outHp_.setHp(15.39, sampleRate_ * double(os_));
        cutoff_.reset();
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        outHp_.reset();
        resampler_.reset();
        rng_ = 0x13579BDFu;
    }

    static double resToK(double res0to127) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: Studio Electronics ATC-1 MINI resonance taper crossing k_osc(440 Hz)=4.144 at Res=100.
        return std::pow(r, 0.72) * 4.92;
    }

    void prepareSubstep(double res0to127) noexcept {
        if (res0to127 != cachedRes_) {
            cachedRes_ = res0to127;
            cachedK_ = resToK(res0to127);
        }
    }

    double stepSubstep(double xs, double cutoffHz) noexcept {
        cutoff_.update(cutoffHz, sampleRate_ * double(os_), 0.42);
        return step(xs + nextThermal(rng_), cutoff_.g, cachedK_);
    }

    void flushState() noexcept {
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
        outHp_.flush();
    }

    double process(double input, double cutoffHz, double res0to127) {
        prepareSubstep(res0to127);
        const double out = resampler_.run(os_, input, [&](double xs) noexcept {
            return stepSubstep(xs, cutoffHz);
        });
        flushState();
        resampler_.flush(os_);
        return out;
    }

private:
    // estimate: Q29/Q30 V_BE mismatch (0.028 in 2 V_T) and R24/R20 Darlington DC offset (0.12 in 4 V_T).
    static constexpr double kBias = 0.028;
    static constexpr double kBiasTanh = 0.0279926846; // tanh(0.028)
    static constexpr double kDarlBias = 0.12;
    static constexpr double kDarlBiasTanh = 0.11942729853438588; // tanh(0.12)

    static inline void satInBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x + kBias);
        v = t - kBiasTanh;
        dv = 1.0 - t * t;
    }

    double step(double in, double g, double k) noexcept {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        constexpr double kDrive = 0.92;
        constexpr double kInvDrive = 1.0 / kDrive;
        const double xIn = in * kDrive;
        const double aHp = outHp_.deriv();
        double su = 0.0, t0 = 0.0, t1 = 0.0, t2 = 0.0, t3 = 0.0, yOut = 0.0;
        bool converged = false;

        for (int iter = 0; iter < 6; ++iter) {
            double dsu, dt0, dt1, dt2, dt3;
            const double tDarl = fastTanh(0.5 * outHp_.eval(y3) + kDarlBias);
            yOut = 2.0 * (tDarl - kDarlBiasTanh);
            const double dDarl = 1.0 - tDarl * tDarl;
            satInBoth(xIn - k * yOut, su, dsu);
            tanhBoth(y0, t0, dt0);
            tanhBoth(y1, t1, dt1);
            tanhBoth(y2, t2, dt2);
            tanhBoth(y3, t3, dt3);

            const double f0 = y0 - s_[0] - g * (su - t0);
            const double f1 = y1 - s_[1] - g * (t0 - t1);
            const double f2 = y2 - s_[2] - g * (t1 - t2);
            const double f3 = y3 - s_[3] - g * (t2 - t3);

            const double delta = solveCyclicLower4(
                f0, f1, f2, f3,
                1.0 + g * dt0, 1.0 + g * dt1, 1.0 + g * dt2, 1.0 + g * dt3,
                g * dt0, g * dt1, g * dt2, g * k * dsu * dDarl * aHp,
                y0, y1, y2, y3);
            if (delta < 1e-8) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            double dummy;
            yOut = 2.0 * (fastTanh(0.5 * outHp_.eval(y3) + kDarlBias) - kDarlBiasTanh);
            satInBoth(xIn - k * yOut, su, dummy);
            tanhBoth(y0, t0, dummy); tanhBoth(y1, t1, dummy);
            tanhBoth(y2, t2, dummy); tanhBoth(y3, t3, dummy);
        }

        outHp_.commit(y3);
        s_[0] = y0 + g * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return yOut * kInvDrive;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double cachedRes_ = -1.0;
    double cachedK_ = 0.0;
    CutoffCache cutoff_;
    TptFilter1 outHp_;
    double s_[4]{};
    double y_[4]{};
    Oversampler resampler_;
    uint32_t rng_ = 0x13579BDFu;
};

// -----------------------------------------------------------------------------
// Cartridge 1: SEM - 12 dB/oct Oberheim SEM-1A / OB-X OTA State-Variable Filter
// External 1996 ATC-1 SEM offered LP/HP (96 Cart); ATC-X exposed LP/BP (ATC-X).
// Sits cleanly at the threshold of self-oscillation (ATC-1 manual p. 8).
// -----------------------------------------------------------------------------
class SemSvfCartridge {
public:
    enum Mode : int { LP = 0, BP = 1, HP = 2, NOTCH = 3 };

    SemSvfCartridge() { setSampleRate(48000.0); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
        // OB-X C22 (0.1 uF) across 108.25K diode-branch resistance (14.70 Hz HPF).
        diodeHp_.setHp(14.70, sampleRate_ * double(os_));
        cutoff_.reset();
        reset();
    }

    void reset() {
        ic1_ = 0.0;
        ic2_ = 0.0;
        diodeHp_.reset();
        resampler_.reset();
    }

    void prepareSubstep(double res0to127) noexcept {
        if (res0to127 != cachedRes_) {
            cachedRes_ = res0to127;
            const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
            // estimate: SEM damping range (damp_max=3.03, damp_min=0.08, exponent=0.78).
            cachedDamp_ = 3.03 - 2.95 * std::pow(r, 0.78);
        }
    }

    double stepSubstep(double xs, double cutoffHz, int mode) noexcept {
        cutoff_.update(cutoffHz, sampleRate_ * double(os_), 0.42);
        return step(xs, cutoff_.g, cachedDamp_, mode);
    }

    void flushState() noexcept {
        ic1_ = flushDenorm(ic1_);
        ic2_ = flushDenorm(ic2_);
        diodeHp_.flush();
    }

    double process(double input, double cutoffHz, double res0to127, int mode) {
        prepareSubstep(res0to127);
        const double out = resampler_.run(os_, input, [&](double xs) noexcept {
            return stepSubstep(xs, cutoffHz, mode);
        });
        flushState();
        resampler_.flush(os_);
        return out;
    }

private:
    // CA3080 100K/220 ohm divider (norm +/-10 V) and antiparallel 1N4148 D11/D12 shunt (SEM-1A/OB-X).
    static constexpr double kOtaHr = 2.355;
    static constexpr double kInvOtaHr = 1.0 / kOtaHr;
    // estimate: OB-X 100K/82K input scaling, divided back out for unity standalone DC gain.
    static constexpr double kInGain = 1.22;
    static constexpr double kInvInGain = 1.0 / kInGain;
    static constexpr double kDiodeSlope = 0.162075;
    static constexpr double kDiodeVf = 0.3192;
    static constexpr double kDiodeTau = 0.02736;
    static constexpr double kInvTauLn2 = 1.0 / (kDiodeTau * kLn2);

    static inline void otaSatBoth(double x, double& v, double& dv) noexcept {
        const double t = fastTanh(x * kInvOtaHr);
        v = kOtaHr * t;
        dv = 1.0 - t * t;
    }

    static inline void softplusBoth(double z, double& sp, double& sig) noexcept {
        const bool pos = (z >= 0.0);
        const double e = fastExp2(-std::abs(z) * kInvTauLn2);
        const double tail = kDiodeTau * fastLog1p01(e);
        sp = pos ? (z + tail) : tail;
        sig = (pos ? 1.0 : e) / (1.0 + e);
    }

    static inline void diodeBoth(double bp, double& vd, double& dvd) noexcept {
        double spP, sigP, spN, sigN;
        softplusBoth(bp - kDiodeVf, spP, sigP);
        softplusBoth(-bp - kDiodeVf, spN, sigN);
        vd = kDiodeSlope * (spP - spN);
        dvd = kDiodeSlope * (sigP + sigN);
    }

    double step(double in, double g, double damp, int mode) noexcept {
        const double xIn = in * kInGain;
        const double aHp = diodeHp_.deriv();
        double bp = ic1_;
        double lp = 0.0, hp = 0.0, vd = 0.0, sh = 0.0;
        bool converged = false;

        // Exact 1D monotonic ZDF reduction (F'(bp) >= 1 everywhere, globally unique root).
        for (int iter = 0; iter < 6; ++iter) {
            double sb, dsb, dvd, dsh;
            otaSatBoth(bp, sb, dsb);
            diodeBoth(bp, vd, dvd);
            lp = ic2_ + g * sb;
            hp = xIn - lp - damp * sb - diodeHp_.eval(vd);
            otaSatBoth(hp, sh, dsh);
            const double f = bp - ic1_ - g * sh;
            const double df = 1.0 + g * dsh * ((g + damp) * dsb + aHp * dvd);
            const double delta = f / df;
            bp -= delta;
            if (std::abs(delta) < 1e-8) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            double sb, dummy;
            otaSatBoth(bp, sb, dummy);
            diodeBoth(bp, vd, dummy);
            lp = ic2_ + g * sb;
            hp = xIn - lp - damp * sb - diodeHp_.eval(vd);
            otaSatBoth(hp, sh, dummy);
        }

        diodeHp_.commit(vd);
        ic1_ = bp + g * sh;
        ic2_ = 2.0 * lp - ic2_;

        double raw = lp;
        if (mode == BP) raw = bp;
        if (mode == HP) raw = hp;
        if (mode == NOTCH) raw = lp + hp;
        return raw * kInvInGain;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double cachedRes_ = -1.0;
    double cachedDamp_ = 3.03;
    CutoffCache cutoff_;
    TptFilter1 diodeHp_;
    double ic1_ = 0.0;
    double ic2_ = 0.0;
    Oversampler resampler_;
};

// -----------------------------------------------------------------------------
// Cartridge 2: 303 - 24 dB/oct (~18 dB/oct knee) Unbuffered Roland TB-303 Diode Ladder
// Stinchcombe diode2 (alpha1=11/6, k_osc=17.0193, w_osc=1.38380*w0); HF-only self-osc above Res ~116.
// -----------------------------------------------------------------------------
class Tb303DiodeCartridge {
public:
    Tb303DiodeCartridge() { setSampleRate(48000.0); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
        const double osSr = sampleRate_ * double(os_);
        // Stinchcombe diode2 forward (Blocks 2-3) and 1.18 Hz feedback (Block 4) HPFs.
        hp92_.setHp(92.0, osSr);
        hp3_18_.setHp(3.18, osSr);
        hp1_18_.setHp(1.18, osSr);
        // estimate: retain full Stinchcombe diode2 Block 5 feedback coupling pending HW bench capture.
        b5Hp15_.setHp(15.517, osSr);
        b5Pz7_.setPzHfUnity(7.408, 6.164, osSr);
        b5Pz07_.setPzHfUnity(0.701, 0.708, osSr);
        cutoff_.reset();
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        hp92_.reset();
        hp3_18_.reset();
        hp1_18_.reset();
        b5Hp15_.reset();
        b5Pz7_.reset();
        b5Pz07_.reset();
        resampler_.reset();
        rng_ = 0x2468ACE1u;
    }

    // Crosses k_crit(880 Hz)=20.17 near Res=116 while staying below k_crit(440 Hz)=23.57.
    static double resToK(double res0to127, double accent01) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        const double acc = std::clamp(accent01, 0.0, 1.0);
        // estimate: convex 303 taper (1.45), CC 119 bite (0.08), and HF-only k_max (23.0).
        const double rAcc = std::min(1.0, r + acc * 0.08 * (1.0 - 0.5 * r));
        return std::pow(rAcc, 1.45) * 23.0;
    }

    void prepareSubstep(double res0to127, double accent01) noexcept {
        if (res0to127 != cachedRes_ || accent01 != cachedAcc_) {
            cachedRes_ = res0to127;
            cachedAcc_ = accent01;
            cachedK_ = resToK(res0to127, accent01);
            const double acc = std::clamp(accent01, 0.0, 1.0);
            // estimate: Q12 input scale (0.30) and CC 119 Accent drive (+0.35).
            cachedDrive_ = kInScale * (1.0 + 0.35 * acc);
            cachedInvDrive_ = 1.0 / cachedDrive_;
        }
    }

    double stepSubstep(double xs, double cutoffHz) noexcept {
        // estimate: 1:1 w_osc tracking pending hardware VR16 capture.
        cutoff_.update(cutoffHz, sampleRate_ * double(os_), 0.42, kInvWoscRatio);
        return step(xs * cachedDrive_ + nextThermal(rng_), cutoff_.g, cachedK_) * cachedInvDrive_;
    }

    void flushState() noexcept {
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
        hp92_.flush();
        hp3_18_.flush();
        hp1_18_.flush();
        b5Hp15_.flush();
        b5Pz7_.flush();
        b5Pz07_.flush();
    }

    double process(double input, double cutoffHz, double res0to127, double accent01) {
        prepareSubstep(res0to127, accent01);
        const double out = resampler_.run(os_, input, [&](double xs) noexcept {
            return stepSubstep(xs, cutoffHz);
        });
        flushState();
        resampler_.flush(os_);
        return out;
    }

private:
    static constexpr double kAlpha1 = 11.0 / 6.0; // C19/C18 = 0.033 / 0.018 uF
    static constexpr double kInvWoscRatio = 1.0 / 1.38380;
    static constexpr double kInScale = 0.30;

    double step(double in, double g, double k) noexcept {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        double su = 0.0, t0 = 0.0, t1 = 0.0, t2 = 0.0, t3 = 0.0;
        const double g0 = kAlpha1 * g;
        const double fbDeriv = hp92_.deriv() * hp3_18_.deriv() * hp1_18_.deriv()
                             * b5Hp15_.deriv() * b5Pz7_.deriv() * b5Pz07_.deriv();
        double q21 = 0.0, dq21 = 0.0, out = 0.0, y118 = 0.0, y15 = 0.0, y7 = 0.0, fb = 0.0;
        auto evalChain = [&](double y3Val) noexcept {
            tanhBoth(hp92_.eval(y3Val), q21, dq21);
            out = hp3_18_.eval(q21);
            y118 = hp1_18_.eval(out);
            y15 = b5Hp15_.eval(y118);
            y7 = b5Pz7_.eval(y15);
            fb = b5Pz07_.eval(y7);
        };
        bool converged = false;

        for (int iter = 0; iter < 6; ++iter) {
            evalChain(y3);
            double dsu, dt0, dt1, dt2, dt3;
            tanhBoth(in - k * fb, su, dsu);
            tanhBoth(y0 - y1, t0, dt0);
            tanhBoth(y1 - y2, t1, dt1);
            tanhBoth(y2 - y3, t2, dt2);
            tanhBoth(y3, t3, dt3);

            const double r0 = -(y0 - s_[0] - g0 * (su - t0));
            const double r1 = -(y1 - s_[1] - g * (t0 - t1));
            const double r2 = -(y2 - s_[2] - g * (t1 - t2));
            const double r3 = -(y3 - s_[3] - g * (t2 - t3));

            // Exact backward elimination on the tridiagonal + corner (0, 3) Jacobian.
            const double a3 = 1.0 + g * (dt2 + dt3);
            const double p3 = r3 / a3;
            const double q3 = (g * dt2) / a3;

            const double u2 = -g * dt2;
            const double m2 = 1.0 + g * (dt1 + dt2) + u2 * q3;
            const double p2 = (r2 - u2 * p3) / m2;
            const double q2 = (g * dt1) / m2;

            const double u1 = -g * dt1;
            const double m1 = 1.0 + g * (dt0 + dt1) + u1 * q2;
            const double p1 = (r1 - u1 * p2) / m1;
            const double q1 = (g * dt0) / m1;

            const double p30 = p3 + q3 * (p2 + q2 * p1);
            const double q30 = q3 * q2 * q1;
            const double u0 = -g0 * dt0;
            const double c = g0 * k * dsu * fbDeriv * dq21;
            const double d0 = (r0 - u0 * p1 - c * p30) / (1.0 + g0 * dt0 + u0 * q1 + c * q30);
            const double d1 = p1 + q1 * d0;
            const double d2 = p2 + q2 * d1;
            const double d3 = p3 + q3 * d2;

            y0 += d0; y1 += d1; y2 += d2; y3 += d3;
            if (std::abs(d0) + std::abs(d1) + std::abs(d2) + std::abs(d3) < 1e-8) {
                converged = true;
                break;
            }
        }
        evalChain(y3);
        if (!converged) {
            double dummy;
            tanhBoth(in - k * fb, su, dummy);
            tanhBoth(y0 - y1, t0, dummy); tanhBoth(y1 - y2, t1, dummy);
            tanhBoth(y2 - y3, t2, dummy); tanhBoth(y3, t3, dummy);
        }

        hp92_.commit(y3);
        hp3_18_.commit(q21);
        hp1_18_.commit(out);
        b5Hp15_.commit(y118);
        b5Pz7_.commit(y15);
        b5Pz07_.commit(y7);
        s_[0] = y0 + g0 * (su - t0);
        s_[1] = y1 + g * (t0 - t1);
        s_[2] = y2 + g * (t1 - t2);
        s_[3] = y3 + g * (t2 - t3);
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return out;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double cachedRes_ = -1.0;
    double cachedAcc_ = -1.0;
    double cachedK_ = 0.0;
    double cachedDrive_ = kInScale;
    double cachedInvDrive_ = 1.0 / kInScale;
    CutoffCache cutoff_;
    TptFilter1 hp92_, hp3_18_, hp1_18_, b5Hp15_, b5Pz7_, b5Pz07_;
    double s_[4]{};
    double y_[4]{};
    Oversampler resampler_;
    uint32_t rng_ = 0x2468ACE1u;
};

// -----------------------------------------------------------------------------
// Cartridge 3: 2600 - 24 dB/oct ARP 4072 LM3900N / PNP Diff-Pair Cascaded Filter
// Q9/Q10 input limiter, Z2B soft rail, Q17 R2 (2.2K) shared-bus CM, uncompensated passband.
// -----------------------------------------------------------------------------
class Arp2600Cartridge {
public:
    Arp2600Cartridge() { setSampleRate(48000.0); }

    void setSampleRate(double sr) {
        sampleRate_ = std::max(8000.0, sr);
        os_ = oversampleFactorFor(sampleRate_);
        cutoff_.reset();
        reset();
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            s_[i] = 0.0;
            y_[i] = 0.0;
        }
        resampler_.reset();
        rng_ = 0x55AA33CCu;
    }

    static double resToK(double res0to127) {
        const double r = std::clamp(res0to127 / 127.0, 0.0, 1.0);
        // estimate: ARP 4072 convex taper (1.45, k_max=4.40) crossing k_osc=3.711 (4/1.078) near Res=113.
        return std::pow(r, 1.45) * 4.40;
    }

    void prepareSubstep(double res0to127) noexcept {
        if (res0to127 != cachedRes_) {
            cachedRes_ = res0to127;
            cachedK_ = resToK(res0to127);
        }
    }

    double stepSubstep(double xs, double cutoffHz) noexcept {
        updateCutoff(cutoffHz);
        return step(xs + nextThermal(rng_), cutoff_.g, cachedK_, cachedCmInv_);
    }

    void flushState() noexcept {
        for (int i = 0; i < 4; ++i) { s_[i] = flushDenorm(s_[i]); y_[i] = flushDenorm(y_[i]); }
    }

    double process(double input, double cutoffHz, double res0to127) {
        prepareSubstep(res0to127);
        const double out = resampler_.run(os_, input, [&](double xs) noexcept {
            return stepSubstep(xs, cutoffHz);
        });
        flushState();
        resampler_.flush(os_);
        return out;
    }

private:
    static constexpr double kVlim = 1.078; // Q9/Q10 differential input limiter (in 2 V_T)
    static constexpr double kZ2bRail = 0.561; // Z2B LM1458 soft rail referred to Q8 base (in 2 V_T)
    static constexpr double kInvZ2bRail = 1.0 / kZ2bRail;
    // estimate: input scaling keeping Mix=100 below Z2B +/-0.561 rail.
    static constexpr double kInScale = 0.30;
    static constexpr double kInvInScale = 1.0 / kInScale;

    inline void updateCutoff(double cutoffHz) noexcept {
        const double fc = cutoff_.update(cutoffHz, sampleRate_ * double(os_), 0.44);
        if (fc <= 0.0) return;
        // Q17 shared R2=2.2K tail bus: I_0 = 85.5 uA/kHz, V_T = 25.85 mV.
        const double aCm = (85.5e-6 * (fc * 0.001)) * 2200.0 / 0.02585;
        cachedCmInv_ = 1.0 / (1.0 + aCm);
    }

    // Linearized Q17 shared-bus common-mode modulation (vcm in V_T, y in 2 V_T; Q9/Q10 push-pull cancels).
    static inline void evalCmGains(double y0, double y1, double y2, double y3,
                                   double g, double cmInv,
                                   double& g0, double& g1, double& g2, double& g3) noexcept {
        const double v0 = y0;
        const double v1 = y0 + y1;
        const double v2 = y1 + y2;
        const double v3 = y2 + y3;
        const double vAvg = 0.25 * (v0 + v1 + v2 + v3);
        g0 = g * std::clamp(1.0 - (v0 - vAvg) * cmInv, 0.5, 1.5);
        g1 = g * std::clamp(1.0 - (v1 - vAvg) * cmInv, 0.5, 1.5);
        g2 = g * std::clamp(1.0 - (v2 - vAvg) * cmInv, 0.5, 1.5);
        g3 = g * std::clamp(1.0 - (v3 - vAvg) * cmInv, 0.5, 1.5);
    }

    double step(double in, double g, double k, double cmInv) noexcept {
        double y0 = y_[0], y1 = y_[1], y2 = y_[2], y3 = y_[3];
        double g0 = g, g1 = g, g2 = g, g3 = g;
        double q0 = 0.0, q1 = 0.0, q2 = 0.0, q3 = 0.0;
        const double xIn = in * kInScale;
        bool converged = false;

        for (int iter = 0; iter < 6; ++iter) {
            evalCmGains(y0, y1, y2, y3, g, cmInv, g0, g1, g2, g3);
            double z2b, dz2b, tu, dtu, dq0, dq1, dq2, dq3;
            tanhBoth(y3 * kInvZ2bRail, z2b, dz2b);
            z2b *= kZ2bRail;
            tanhBoth(xIn - k * z2b, tu, dtu);
            const double u = kVlim * tu;
            const double dsu = kVlim * dtu;
            tanhBoth(u - y0, q0, dq0);
            tanhBoth(y0 - y1, q1, dq1);
            tanhBoth(y1 - y2, q2, dq2);
            tanhBoth(y2 - y3, q3, dq3);

            const double f0 = y0 - s_[0] - g0 * q0;
            const double f1 = y1 - s_[1] - g1 * q1;
            const double f2 = y2 - s_[2] - g2 * q2;
            const double f3 = y3 - s_[3] - g3 * q3;

            // Frozen-g_i quasi-Newton Jacobian (omits dense -q_i * dg_i/dy_j; converges in <= 4 iters).
            const double delta = solveCyclicLower4(
                f0, f1, f2, f3,
                1.0 + g0 * dq0, 1.0 + g1 * dq1, 1.0 + g2 * dq2, 1.0 + g3 * dq3,
                g1 * dq1, g2 * dq2, g3 * dq3, g0 * dq0 * dsu * k * dz2b,
                y0, y1, y2, y3);
            if (delta < 1e-8) {
                converged = true;
                break;
            }
        }
        const double z2bOut = kZ2bRail * fastTanh(y3 * kInvZ2bRail);
        if (!converged) {
            double dummy;
            evalCmGains(y0, y1, y2, y3, g, cmInv, g0, g1, g2, g3);
            const double u = kVlim * fastTanh(xIn - k * z2bOut);
            tanhBoth(u - y0, q0, dummy);
            tanhBoth(y0 - y1, q1, dummy);
            tanhBoth(y1 - y2, q2, dummy);
            tanhBoth(y2 - y3, q3, dummy);
        }

        s_[0] = y0 + g0 * q0;
        s_[1] = y1 + g1 * q1;
        s_[2] = y2 + g2 * q2;
        s_[3] = y3 + g3 * q3;
        y_[0] = y0; y_[1] = y1; y_[2] = y2; y_[3] = y3;
        return z2bOut * kInvInScale;
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double cachedRes_ = -1.0;
    double cachedK_ = 0.0;
    CutoffCache cutoff_;
    double cachedCmInv_ = 1.0;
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
        os_ = oversampleFactorFor(sampleRate_);
        fadeStep_ = 1.0 / double(std::max(1, static_cast<int>(std::lround(sampleRate_ * kCrossfadeSec))));
        mini_.setSampleRate(sampleRate_);
        sem_.setSampleRate(sampleRate_);
        tb303_.setSampleRate(sampleRate_);
        arp2600_.setSampleRate(sampleRate_);
        reset();
    }

    int latencySamples() const noexcept { return oversamplerLatencySamples(sampleRate_); }

    void reset() {
        resampler_.reset();
        xmodResampler_.reset();
        xmodWasActive_ = false;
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

    template <typename PreFn, typename CutoffFn, typename PostFn>
    double processOversampled(double rawMix, double osc2Raw, bool hasXmodVcf,
                              double res0to127, int semMode, double accent01,
                              PreFn&& preFn, CutoffFn&& cutoffFn, PostFn&& postFn) noexcept {
        double mixSub[4]{};
        resampler_.upsample(os_, rawMix, mixSub);
        double xmodSub[4]{};
        if (hasXmodVcf) {
            xmodResampler_.upsample(os_, osc2Raw, xmodSub);
            xmodWasActive_ = true;
        }
        if (!hasXmodVcf && xmodWasActive_) {
            xmodResampler_.reset();
            xmodWasActive_ = false;
        }

        double wSnap[4]{};
        bool slotActive[4]{};
        bool fading = false;
        double wSum = 0.0;
        for (int i = 0; i < 4; ++i) {
            const double target = (i == activeCart_) ? 1.0 : 0.0;
            const double w = weights_[i];
            wSnap[i] = w;
            slotActive[i] = (w > 0.0 || target > 0.0);
            if (w != target) fading = true;
            if (slotActive[i]) {
                wSum += w;
                prepareCart(i, res0to127, accent01);
            }
        }
        const double invWSum = (wSum > 0.0) ? (1.0 / wSum) : 0.0;

        double outSub[4]{};
        const int nSub = (os_ == 4) ? 4 : 2;
        if (!fading) {
            for (int s = 0; s < nSub; ++s) {
                const double fc = cutoffFn(xmodSub[s]);
                const double in = preFn(mixSub[s]);
                outSub[s] = postFn(stepCart(activeCart_, in, fc, semMode));
            }
            flushCart(activeCart_);
        }
        if (fading) {
            for (int s = 0; s < nSub; ++s) {
                const double fc = cutoffFn(xmodSub[s]);
                const double in = preFn(mixSub[s]);
                double sum = 0.0;
                for (int i = 0; i < 4; ++i) {
                    if (!slotActive[i]) continue;
                    sum += stepCart(i, in, fc, semMode) * wSnap[i];
                }
                const double yf = (wSum > 0.0) ? (sum * invWSum) : 0.0;
                outSub[s] = postFn(yf);
            }
            for (int i = 0; i < 4; ++i) {
                if (!slotActive[i]) continue;
                flushCart(i);
                const double target = (i == activeCart_) ? 1.0 : 0.0;
                const double wPrev = wSnap[i];
                if (wPrev < target) weights_[i] = std::min(target, wPrev + fadeStep_);
                if (wPrev > target) weights_[i] = std::max(target, wPrev - fadeStep_);
            }
        }

        const double out = resampler_.downsample(os_, outSub);
        resampler_.flush(os_);
        if (hasXmodVcf) xmodResampler_.flush(os_);
        return out;
    }

    double process(double input, double cutoffHz, double res0to127, int semMode, double accent01) {
        return processOversampled(
            input, 0.0, false, res0to127, semMode, accent01,
            [](double x) noexcept { return x; },
            [cutoffHz](double) noexcept { return cutoffHz; },
            [](double y) noexcept { return y; });
    }

private:
    void resetCartridge(int idx) {
        if (idx == 0) { mini_.reset(); return; }
        if (idx == 1) { sem_.reset(); return; }
        if (idx == 2) { tb303_.reset(); return; }
        arp2600_.reset();
    }

    void prepareCart(int idx, double res, double accent01) noexcept {
        if (idx == 0) { mini_.prepareSubstep(res); return; }
        if (idx == 1) { sem_.prepareSubstep(res); return; }
        if (idx == 2) { tb303_.prepareSubstep(res, accent01); return; }
        arp2600_.prepareSubstep(res);
    }

    double stepCart(int idx, double in, double fc, int semMode) noexcept {
        if (idx == 0) return mini_.stepSubstep(in, fc);
        if (idx == 1) return sem_.stepSubstep(in, fc, semMode);
        if (idx == 2) return tb303_.stepSubstep(in, fc);
        return arp2600_.stepSubstep(in, fc);
    }

    void flushCart(int idx) noexcept {
        if (idx == 0) { mini_.flushState(); return; }
        if (idx == 1) { sem_.flushState(); return; }
        if (idx == 2) { tb303_.flushState(); return; }
        arp2600_.flushState();
    }

    double sampleRate_ = 48000.0;
    int os_ = 4;
    double fadeStep_ = 1.0 / 192.0;
    int activeCart_ = 0;
    bool xmodWasActive_ = false;
    double weights_[4]{ 1.0, 0.0, 0.0, 0.0 };
    Oversampler resampler_;
    Oversampler xmodResampler_;
    MiniLadderCartridge mini_;
    SemSvfCartridge sem_;
    Tb303DiodeCartridge tb303_;
    Arp2600Cartridge arp2600_;
};

} // namespace atc1
