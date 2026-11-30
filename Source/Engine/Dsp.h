#pragma once
#include <atomic>
#include <cmath>
#include <vector>

namespace ave {

constexpr double kPi = 3.14159265358979323846;

// Tiny spin lock (audio thread holds it for one block, UI thread only for parameter updates).
struct SpinLock {
    std::atomic_flag f;
    void lock() { while (f.test_and_set(std::memory_order_acquire)) {} }
    void unlock() { f.clear(std::memory_order_release); }
};
struct ScopedSpin {
    SpinLock& l;
    explicit ScopedSpin(SpinLock& x) : l(x) { l.lock(); }
    ~ScopedSpin() { l.unlock(); }
};

// RBJ biquad, transposed direct form II, double precision state.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1[2] = {0, 0}, z2[2] = {0, 0};
    bool active = false;

    void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
    void setRaw(double nb0, double nb1, double nb2, double a0, double na1, double na2) {
        b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0; active = true;
    }
    void setIdentity() { b0 = 1; b1 = b2 = a1 = a2 = 0; active = false; }

    static void trig(double sr, double f, double& w0, double& c, double& s) {
        f = std::min(std::max(f, 5.0), sr * 0.495);
        w0 = 2.0 * kPi * f / sr; c = std::cos(w0); s = std::sin(w0);
    }
    void lowpass(double sr, double f, double q = 0.70710678) {
        double w0, c, s; trig(sr, f, w0, c, s); double al = s / (2 * q);
        setRaw((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void highpass(double sr, double f, double q = 0.70710678) {
        double w0, c, s; trig(sr, f, w0, c, s); double al = s / (2 * q);
        setRaw((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void bandpass(double sr, double f, double q) {  // constant 0 dB peak gain
        double w0, c, s; trig(sr, f, w0, c, s); double al = s / (2 * q);
        setRaw(al, 0, -al, 1 + al, -2 * c, 1 - al);
    }
    void peak(double sr, double f, double db, double q) {
        double w0, c, s; trig(sr, f, w0, c, s); double A = std::pow(10.0, db / 40.0), al = s / (2 * q);
        setRaw(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    void lowShelf(double sr, double f, double db, double q = 0.70710678) {
        double w0, c, s; trig(sr, f, w0, c, s); double A = std::pow(10.0, db / 40.0), al = s / (2 * q);
        double sq = 2 * std::sqrt(A) * al;
        setRaw(A * ((A + 1) - (A - 1) * c + sq), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sq),
               (A + 1) + (A - 1) * c + sq, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sq);
    }
    void highShelf(double sr, double f, double db, double q = 0.70710678) {
        double w0, c, s; trig(sr, f, w0, c, s); double A = std::pow(10.0, db / 40.0), al = s / (2 * q);
        double sq = 2 * std::sqrt(A) * al;
        setRaw(A * ((A + 1) + (A - 1) * c + sq), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sq),
               (A + 1) - (A - 1) * c + sq, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sq);
    }
    inline float tick(int ch, float x) {
        double in = x, y = b0 * in + z1[ch];
        z1[ch] = b1 * in - a1 * y + z2[ch];
        z2[ch] = b2 * in - a2 * y;
        return (float)y;
    }
};

// Circular delay line with linear interpolation.
struct DelayLine {
    std::vector<float> buf;
    int mask = 0, w = 0;
    void init(int maxSamples) {
        int n = 1; while (n < maxSamples + 4) n <<= 1;
        buf.assign((size_t)n, 0.0f); mask = n - 1; w = 0;
    }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
    inline void push(float x) { buf[(size_t)w] = x; w = (w + 1) & mask; }
    // delay >= 0 (in samples); delay 0 returns the most recently pushed sample
    inline float read(float delay) const {
        float p = (float)w - 1.0f - delay;
        int i0 = (int)std::floor(p); float fr = p - (float)i0;
        float a = buf[(size_t)(i0 & mask)], b = buf[(size_t)((i0 + 1) & mask)];
        return a + (b - a) * fr;
    }
    inline float readInt(int delay) const { return buf[(size_t)((w - 1 - delay) & mask)]; }
};

// 2x linear-phase half-band oversampler (31-tap windowed sinc). Latency at base rate: 15 samples.
struct Oversampler2x {
    static constexpr int N = 31, H = 15;
    float h[N];
    float upHist[N] = {}, dnHist[N] = {};
    int upPos = 0, dnPos = 0;
    static constexpr int latency = 15;
    Oversampler2x() {
        double sum = 0;
        double hd[N];
        for (int n = 0; n < N; ++n) {
            double m = n - H, x = m * 0.5;  // cutoff at fs/4 of the 2x rate
            double sinc = (m == 0) ? 1.0 : std::sin(kPi * x) / (kPi * x);
            double win = 0.5 - 0.5 * std::cos(2 * kPi * (n + 0.5) / N);
            hd[n] = 0.5 * sinc * win; sum += hd[n];
        }
        for (int n = 0; n < N; ++n) h[n] = (float)(hd[n] / sum);
    }
    void reset() { for (int i = 0; i < N; ++i) upHist[i] = dnHist[i] = 0; upPos = dnPos = 0; }
    inline float firUp(float x) {
        upHist[upPos] = x; float y = 0; int p = upPos;
        for (int k = 0; k < N; ++k) { y += h[k] * upHist[p]; if (--p < 0) p = N - 1; }
        upPos = (upPos + 1) % N; return y;
    }
    inline float firDn(float x) {
        dnHist[dnPos] = x; float y = 0; int p = dnPos;
        for (int k = 0; k < N; ++k) { y += h[k] * dnHist[p]; if (--p < 0) p = N - 1; }
        dnPos = (dnPos + 1) % N; return y;
    }
    // Process one input sample through nonlinear function f (applied at 2x rate).
    template <class F> inline float process(float x, F&& f) {
        float a = firUp(2.0f * x), b = firUp(0.0f);
        float ya = firDn(f(a));
        float yb = firDn(f(b));
        (void)yb;
        return ya;
    }
};

struct OnePole {
    float a = 0, z = 0;
    void setLowpass(double sr, double f) { a = 1.0f - (float)std::exp(-2.0 * kPi * f / sr); }
    inline float tick(float x) { z += a * (x - z); return z; }
};

}  // namespace ave
