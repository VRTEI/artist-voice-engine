// Standalone test of the ARTIST VOICE ENGINE DSP (no JUCE needed):  g++ -std=c++20 -O2 tests/engine_test.cpp
#include <cstdio>
#include <functional>
#include <random>

#include "../Source/Engine/Rack.h"

using namespace ave;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("  FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } else { std::printf("  ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const double SR = 44100;

static std::vector<float> voice(double seconds, std::function<double(double)> f0fn, float amp = 0.3f) {
    size_t n = (size_t)(seconds * SR); std::vector<float> x(n); double ph = 0;
    for (size_t i = 0; i < n; ++i) {
        double t = (double)i / SR, f0 = f0fn(t); ph += f0 / SR; if (ph > 1) ph -= 1;
        double s = 0;
        for (int h = 1; h * f0 < 5000; ++h) {
            double f = h * f0;
            double env = 1.0 / h * (1.0 + 4.0 / (1 + std::pow((f - 650) / 250, 2)) + 3.0 / (1 + std::pow((f - 1700) / 300, 2)));
            s += env * std::sin(2 * kPi * h * ph);
        }
        x[i] = (float)(amp * s * 0.35);
    }
    return x;
}

static double measureF0(const std::vector<float>& x, size_t a, size_t b) {
    int lo = (int)(SR / 500), hi = (int)(SR / 70); double best = -1; int bl = lo;
    std::vector<double> r((size_t)hi + 2);
    for (int lag = lo; lag <= hi + 1; ++lag) {
        double s = 0, e1 = 0, e2 = 0;
        for (size_t i = a; i + (size_t)lag < b; ++i) { s += (double)x[i] * x[i + (size_t)lag]; e1 += (double)x[i] * x[i]; e2 += (double)x[i + (size_t)lag] * x[i + (size_t)lag]; }
        r[(size_t)lag] = s / std::sqrt(e1 * e2 + 1e-12);
    }
    for (int lag = lo; lag <= hi; ++lag) if (r[(size_t)lag] > best) { best = r[(size_t)lag]; bl = lag; }
    // first strong peak (avoid sub-harmonic picks)
    for (int lag = lo; lag <= hi; ++lag) if (r[(size_t)lag] > 0.9 * best && r[(size_t)lag] >= r[(size_t)lag - 1] && r[(size_t)lag] >= r[(size_t)lag + 1]) { bl = lag; break; }
    double a1 = r[(size_t)bl - 1], b1 = r[(size_t)bl], c1 = r[(size_t)bl + 1], den = a1 - 2 * b1 + c1;
    double off = std::fabs(den) > 1e-12 ? 0.5 * (a1 - c1) / den : 0;
    return SR / ((double)bl + off);
}

static double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i]; return std::sqrt(s / (double)(b - a)); }

static std::vector<float> runRack(Rack& rk, std::vector<float> in, int block = 256) {
    std::vector<float> L = in, R = in; HostInfo h;
    for (size_t i = 0; i < in.size(); i += (size_t)block) {
        int n = (int)std::min((size_t)block, in.size() - i);
        rk.process(&L[i], &R[i], n, h);
    }
    return L;
}

static PresetSpec preset(std::vector<ModuleSpec> chain) { PresetSpec p; p.chain = std::move(chain); return p; }
static ModuleSpec mod(const char* type, ParamMap p = {}) { ModuleSpec m; m.type = type; m.params = std::move(p); return m; }

int main() {
    const int latT = Rack::targetLatency(SR);
    std::printf("target latency = %d samples (%.1f ms)\n", latT, 1000.0 * latT / SR);

    std::printf("[1] oversampler latency\n");
    {
        Oversampler2x os; std::vector<float> y; int peak = -1; float pm = 0;
        for (int i = 0; i < 100; ++i) { float v = os.process(i == 0 ? 1.0f : 0.0f, [](float x) { return x; }); if (std::fabs(v) > pm) { pm = std::fabs(v); peak = i; } }
        CHECK(peak == Oversampler2x::latency, "impulse peak at %d (expected %d), amp %.3f", peak, Oversampler2x::latency, pm);
    }

    std::printf("[2] total latency is constant for different chains\n");
    {
        std::vector<std::vector<ModuleSpec>> chains = {
            {mod("eq")}, {mod("saturation", {{"mix", 1}}), mod("limiter")},
            {mod("pitchCorrector"), mod("distortion", {{"mix", 0}}), mod("compressor", {{"ratio", 1}})},
            {mod("stereoWidth"), mod("deEsser", {{"mix", 0}})}};
        for (size_t c = 0; c < chains.size(); ++c) {
            Rack rk; rk.build(preset(chains[c]), SR, 256);
            std::vector<float> imp(8192, 0.0f); imp[100] = 0.5f;
            auto y = runRack(rk, imp);
            size_t pk = 0; for (size_t i = 0; i < y.size(); ++i) if (std::fabs(y[i]) > std::fabs(y[pk])) pk = i;
            CHECK((int)pk - 100 == latT || std::abs((int)pk - 100 - latT) <= 1, "chain %zu: impulse delayed by %d (target %d)", c, (int)pk - 100, latT);
        }
    }

    std::printf("[3] hard autotune snaps a detuned voice to the semitone grid\n");
    {
        for (double f0in : {150.0, 168.0, 205.0}) {
            double midi = 69 + 12 * std::log2(f0in / 440.0), tgt = std::round(midi), fT = 440.0 * std::pow(2.0, (tgt - 69) / 12.0);
            Rack rk; rk.build(preset({mod("pitchCorrector", {{"strength", 1}, {"retuneMs", 0}})}), SR, 256);
            auto in = voice(2.5, [&](double) { return f0in; });
            auto y = runRack(rk, in);
            double fo = measureF0(y, (size_t)(1.2 * SR), (size_t)(2.3 * SR));
            double cents = 1200 * std::log2(fo / fT);
            CHECK(std::fabs(cents) < 12, "in %.1f Hz -> out %.2f Hz, target %.2f Hz (%.1f cents off)", f0in, fo, fT, cents);
        }
    }

    std::printf("[4] pitch shifter +12 st and formant shift\n");
    {
        Rack rk; rk.build(preset({mod("pitchShifter", {{"semitones", 12}})}), SR, 256);
        auto y = runRack(rk, voice(2.5, [](double) { return 150.0; }));
        double fo = measureF0(y, (size_t)(1.2 * SR), (size_t)(2.3 * SR));
        CHECK(std::fabs(fo - 300.0) < 5, "+12 st: 150 Hz -> %.2f Hz", fo);
        Rack rk2; rk2.build(preset({mod("formantShifter", {{"semitones", 4}})}), SR, 256);
        auto y2 = runRack(rk2, voice(2.5, [](double) { return 150.0; }));
        double fo2 = measureF0(y2, (size_t)(1.2 * SR), (size_t)(2.3 * SR));
        CHECK(std::fabs(fo2 - 150.0) < 3, "formant +4 st keeps pitch: %.2f Hz", fo2);
        auto in = voice(2.5, [](double) { return 150.0; });
        double r0 = rms(in, (size_t)(1.2 * SR), (size_t)(2.3 * SR)), r1 = rms(y2, (size_t)(1.2 * SR), (size_t)(2.3 * SR));
        CHECK(r1 / r0 > 0.6 && r1 / r0 < 1.6, "formant shift level ratio %.2f", r1 / r0);
    }

    std::printf("[5] glide input is quantised to semitone steps\n");
    {
        Rack rk; rk.build(preset({mod("pitchCorrector", {{"strength", 1}, {"retuneMs", 0}})}), SR, 256);
        auto in = voice(4.0, [](double t) { return 140.0 * std::pow(2.0, t / 4.0 * 0.5); });
        auto y = runRack(rk, in);
        int good = 0, tot = 0;
        for (double t = 0.8; t < 3.7; t += 0.15) {
            double fo = measureF0(y, (size_t)(t * SR), (size_t)((t + 0.12) * SR));
            double midi = 69 + 12 * std::log2(fo / 440.0), dev = std::fabs(midi - std::round(midi)) * 100;
            ++tot; if (dev < 15) ++good;
        }
        CHECK(good >= tot * 0.8, "%d of %d analysis windows within 15 cents of a note", good, tot);
    }

    std::printf("[6] unvoiced noise passes through at similar level\n");
    {
        std::mt19937 g(1); std::normal_distribution<float> nd(0, 0.1f);
        std::vector<float> in(88200); for (auto& v : in) v = nd(g);
        Rack rk; rk.build(preset({mod("pitchCorrector")}), SR, 256);
        auto y = runRack(rk, in);
        double a = rms(in, 20000, 80000), b = rms(y, 20000 + (size_t)latT, 80000 + (size_t)latT > y.size() ? y.size() : 80000 + (size_t)latT);
        CHECK(b / a > 0.5 && b / a < 1.5, "noise rms ratio %.2f", b / a);
    }

    std::printf("[7] full chain smoke test (NaN / level / stability)\n");
    {
        PresetSpec p;
        p.chain = {mod("pitchCorrector"), mod("formantShifter", {{"semitones", -2}}), mod("eq", {{"hpHz", 90}, {"p3Db", 3}, {"hsDb", 2}}),
                   mod("compressor", {{"thresholdDb", -24}, {"ratio", 4}}), mod("deEsser"), mod("saturation", {{"driveDb", 8}}),
                   mod("distortion", {{"mix", 0.2f}}), mod("doubler"), mod("stereoWidth", {{"width", 1.3f}}),
                   mod("reverb", {{"mix", 0.2f}}), mod("delay", {{"syncDiv", 2}, {"pingPong", 1}}), mod("limiter")};
        LayerSpec ls; ls.name = "Octave"; ls.gainDb = -8; ls.chain = {mod("pitchShifter", {{"semitones", -12}}), mod("reverb", {{"mix", 0.4f}})};
        p.layers.push_back(ls);
        Rack rk; rk.build(p, SR, 512);
        auto y = runRack(rk, voice(3.0, [](double t) { return 160.0 + 30.0 * std::sin(t * 3); }, 0.6f), 480);
        bool bad = false; float pk = 0; for (float v : y) { if (!std::isfinite(v)) bad = true; pk = std::max(pk, std::fabs(v)); }
        CHECK(!bad, "no NaN/Inf");
        CHECK(pk <= 0.9662f, "peak %.3f respects master ceiling (-0.3 dBFS = 0.966)", pk);
        CHECK(rms(y, (size_t)(1.0 * SR), (size_t)(2.5 * SR)) > 0.01, "signal present (rms %.3f)", rms(y, (size_t)(1.0 * SR), (size_t)(2.5 * SR)));
    }

    std::printf("[8] reverb tail and level\n");
    {
        Rack rk; rk.build(preset({mod("reverb", {{"mix", 1}, {"decayS", 1.5f}, {"lowCutHz", 20}, {"highCutHz", 20000}})}), SR, 256);
        std::mt19937 g(2); std::normal_distribution<float> nd(0, 0.1f);
        std::vector<float> in((size_t)(4 * SR), 0.0f); for (size_t i = 0; i < (size_t)(0.5 * SR); ++i) in[i] = nd(g);
        auto y = runRack(rk, in);
        double during = rms(y, (size_t)(0.35 * SR) + latT, (size_t)(0.5 * SR) + latT), t1 = rms(y, (size_t)(1.0 * SR) + latT, (size_t)(1.2 * SR) + latT), t2 = rms(y, (size_t)(2.5 * SR) + latT, (size_t)(2.7 * SR) + latT);
        double decayDb = 20 * std::log10(t1 / t2) / 1.5;  // dB per second between 1.1 s and 2.6 s
        CHECK(during > 0.02 && during < 0.5, "wet rms during noise %.3f (input 0.1)", during);
        CHECK(decayDb > 20 && decayDb < 60, "decay %.1f dB/s (RT60 setting 1.5 s -> ~40 dB/s)", decayDb);
    }

    std::printf("[9] limiter holds the ceiling on a hot signal\n");
    {
        Rack rk; rk.build(preset({mod("limiter", {{"ceilingDb", -3}, {"gainDb", 12}})}), SR, 256);
        auto y = runRack(rk, voice(1.5, [](double) { return 200.0; }, 1.0f));
        float pk = 0; for (float v : y) pk = std::max(pk, std::fabs(v));
        CHECK(pk <= 0.7080f, "peak %.4f <= -3 dBFS (0.7079)", pk);
    }

    std::printf("[10] in-place parameter update and macros\n");
    {
        Rack rk; rk.build(preset({mod("saturation", {{"mix", 1}}), mod("eq")}), SR, 256);
        Macros m; m.bright = 1; m.mix = 0.5f; rk.setMacros(m);
        rk.updateParams(-1, 1, {{"hsDb", 3}});
        auto y = runRack(rk, voice(0.5, [](double) { return 200.0; }));
        bool bad = false; for (float v : y) if (!std::isfinite(v)) bad = true;
        CHECK(!bad, "setMacros/updateParams while running is stable");
    }

    std::printf("\n%s (%d failure%s)\n", fails ? "SOME TESTS FAILED" : "ALL TESTS PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
