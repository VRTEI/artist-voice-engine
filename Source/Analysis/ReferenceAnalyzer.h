#pragma once
// REFERENCE ANALYSIS (pure C++20). Measures a reference recording and proposes a chain with confidences.
// It never claims to identify a specific plugin or exact settings; it proposes *plausible* processing.
#include <complex>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "../Engine/Dsp.h"
#include "../Engine/Types.h"

namespace ave {

enum class SourceKind { Mix, IsolatedVocal, Unknown };

struct ReferenceMetrics {
    std::string name;
    double sr = 44100, durationS = 0;
    SourceKind kind = SourceKind::Unknown;
    float kindConfidence = 0;
    // levels
    float peakDb = -120, rmsDb = -120, crestDb = 0, loudnessRangeDb = 0, clippedPct = 0;
    // spectrum
    float centroidHz = 0, rolloff95Hz = 0, subPct = 0, low150Pct = 0, silencePct = 0;
    float bandPct[8] = {0};            // <60, 60-150, 150-400, 400-1k, 1-3k, 3-6k, 6-10k, 10-16k
    float relDb[6] = {0};              // 250-500, 500-1k, 3-5k, 5-8k, 8-12k, 12-18k relative to 1-3 kHz
    // stereo (vocal band 250 Hz - 8 kHz)
    float sideToMidDb = 0, lrCorr = 1, vocalSideToMidDb = 0, vocalCorr = 1, vocalCrestDb = 0;
    float sibP50 = 0, sibP95 = 0;
    // pitch (reliable only for isolated vocals)
    float voicedPct = 0, f0Median = 0, f0P10 = 0, f0P90 = 0, flatPitchPct = 0, stepJumpPct = 0, tuneDevCents = 0;
    // time
    float tempoBpm = 0, tailDecayDbPerS = 0;
    int tailEvents = 0;
    float echoTimeS = 0, echoStrength = 0;
};

struct Suggestion { std::string module, param, reason, confidence; };

namespace detail {

inline void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -2 * kPi / (double)len; std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (size_t k = 0; k < len / 2; ++k) {
                auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl;
            }
        }
    }
}

// Welch power spectrum, nfft=8192, 50% overlap. Returns power per bin (0..nfft/2).
inline std::vector<double> welch(const std::vector<float>& x, int nfft = 8192) {
    std::vector<double> P((size_t)nfft / 2 + 1, 0.0), win((size_t)nfft);
    for (int i = 0; i < nfft; ++i) win[(size_t)i] = 0.5 - 0.5 * std::cos(2 * kPi * i / nfft);
    std::vector<std::complex<double>> buf((size_t)nfft);
    int frames = 0;
    for (size_t s = 0; s + (size_t)nfft <= x.size(); s += (size_t)nfft / 2) {
        for (int i = 0; i < nfft; ++i) buf[(size_t)i] = x[s + (size_t)i] * win[(size_t)i];
        fft(buf);
        for (size_t k = 0; k < P.size(); ++k) P[k] += std::norm(buf[k]);
        ++frames;
    }
    if (frames) for (auto& v : P) v /= frames;
    return P;
}

inline double pctile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[(size_t)std::min<double>((double)v.size() - 1, std::floor(p * (double)(v.size() - 1) + 0.5))];
}

inline std::vector<float> bandpass(const std::vector<float>& x, double sr, double lo, double hi) {
    Biquad h1, h2, l1, l2; h1.highpass(sr, lo); h2.highpass(sr, lo); l1.lowpass(sr, hi); l2.lowpass(sr, hi);
    std::vector<float> y(x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = l2.tick(0, l1.tick(0, h2.tick(0, h1.tick(0, x[i]))));
    return y;
}

inline double rmsOf(const std::vector<float>& x, size_t a, size_t b) {
    double s = 0; for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return b > a ? std::sqrt(s / (double)(b - a)) : 0;
}

// Autocorrelation peaks of a smoothed envelope. Returns lag (seconds) of strongest peak in [lo,hi] and value.
inline std::pair<double, double> envPeak(const std::vector<float>& band, double sr, double loS, double hiS, double* strengthOut = nullptr) {
    const int dec = 64; double es = sr / dec;
    std::vector<double> env; double acc = 0;
    for (size_t i = 0; i + dec <= band.size(); i += dec) { acc = 0; for (int j = 0; j < dec; ++j) acc += std::fabs(band[i + (size_t)j]); env.push_back(acc / dec); }
    if (env.size() < 64) return {0, 0};
    double mean = 0; for (double v : env) mean += v; mean /= (double)env.size();
    for (auto& v : env) v -= mean;
    int maxLag = (int)(hiS * es) + 2, minLag = std::max(2, (int)(loS * es));
    std::vector<double> ac((size_t)maxLag + 2, 0.0); double a0 = 0;
    for (double v : env) a0 += v * v;
    if (a0 < 1e-18) return {0, 0};
    for (int lag = 0; lag <= maxLag && (size_t)lag < env.size(); ++lag) { double s = 0; for (size_t i = 0; i + (size_t)lag < env.size(); ++i) s += env[i] * env[i + (size_t)lag]; ac[(size_t)lag] = s / a0; }
    double best = -1; int bl = 0;
    for (int lag = minLag + 1; lag < maxLag; ++lag)
        if (ac[(size_t)lag] > ac[(size_t)lag - 1] && ac[(size_t)lag] >= ac[(size_t)lag + 1] && ac[(size_t)lag] > best) { best = ac[(size_t)lag]; bl = lag; }
    if (strengthOut) *strengthOut = best;
    return {bl / es, best};
}

}  // namespace detail

inline ReferenceMetrics analyzeReference(const std::string& name, const std::vector<float>& L, const std::vector<float>& R, double sr) {
    using namespace detail;
    ReferenceMetrics m; m.name = name; m.sr = sr;
    const size_t N = std::min(L.size(), R.size());
    m.durationS = (double)N / sr;
    if (N < 16384) return m;
    std::vector<float> M(N), S(N);
    double pk = 0, e = 0, e2 = 0; size_t clipped = 0;
    for (size_t i = 0; i < N; ++i) {
        M[i] = 0.5f * (L[i] + R[i]); S[i] = 0.5f * (L[i] - R[i]);
        pk = std::max({pk, (double)std::fabs(L[i]), (double)std::fabs(R[i])});
        e += (double)L[i] * L[i] + (double)R[i] * R[i];
        if (std::fabs(L[i]) > 0.999f || std::fabs(R[i]) > 0.999f) ++clipped;
        e2 += 0;
    }
    m.peakDb = linToDb((float)pk); m.rmsDb = linToDb((float)std::sqrt(e / (2.0 * (double)N)));
    m.crestDb = m.peakDb - m.rmsDb; m.clippedPct = 100.0f * (float)clipped / (float)N;
    // loudness range (400 ms windows, within 40 dB of loudest)
    {
        const size_t w = (size_t)(0.4 * sr); std::vector<double> st;
        for (size_t i = 0; i + w <= N; i += w / 2) st.push_back(20 * std::log10(std::max(rmsOf(M, i, i + w), 1e-6)));
        if (!st.empty()) {
            double mx = *std::max_element(st.begin(), st.end()); std::vector<double> act;
            for (double v : st) if (v > mx - 40) act.push_back(v);
            m.loudnessRangeDb = (float)(pctile(act, 0.95) - pctile(act, 0.10));
        }
        size_t sil = 0, tot = 0;
        for (size_t i = 0; i + 1024 <= N; i += 512) { ++tot; if (rmsOf(M, i, i + 1024) < 0.001) ++sil; }
        m.silencePct = tot ? 100.0f * (float)sil / (float)tot : 0;
    }
    m.sideToMidDb = 20 * std::log10((rmsOf(S, 0, N) + 1e-9) / (rmsOf(M, 0, N) + 1e-9));
    {
        double sl = 0, sr_ = 0, slr = 0;
        for (size_t i = 0; i < N; ++i) { sl += (double)L[i] * L[i]; sr_ += (double)R[i] * R[i]; slr += (double)L[i] * R[i]; }
        m.lrCorr = (float)(slr / std::sqrt(sl * sr_ + 1e-18));
    }
    // spectrum
    auto P = welch(M); const double df = sr / 8192.0;
    auto bandE = [&](double a, double b) { double s = 0; for (size_t k = 0; k < P.size(); ++k) { double f = (double)k * df; if (f >= a && f < b) s += P[k]; } return s; };
    const double edges[9] = {20, 60, 150, 400, 1000, 3000, 6000, 10000, 16000};
    double tot = bandE(20, 16000) + 1e-30; double cs = 0, ct = 0;
    for (int b = 0; b < 8; ++b) m.bandPct[b] = (float)(100 * bandE(edges[b], edges[b + 1]) / tot);
    for (size_t k = 0; k < P.size(); ++k) { cs += (double)k * df * P[k]; ct += P[k]; }
    m.centroidHz = (float)(cs / (ct + 1e-30));
    { double cum = 0, tt = 0; for (double v : P) tt += v; for (size_t k = 0; k < P.size(); ++k) { cum += P[k]; if (cum >= 0.95 * tt) { m.rolloff95Hz = (float)((double)k * df); break; } } }
    m.subPct = m.bandPct[0]; m.low150Pct = m.bandPct[0] + m.bandPct[1];
    {
        double ref = bandE(1000, 3000) + 1e-30;
        const double rb[6][2] = {{250, 500}, {500, 1000}, {3000, 5000}, {5000, 8000}, {8000, 12000}, {12000, 18000}};
        for (int i = 0; i < 6; ++i) m.relDb[i] = (float)(10 * std::log10((bandE(rb[i][0], rb[i][1]) + 1e-30) / ref));
    }
    // vocal-band stereo + crest
    {
        auto vl = bandpass(L, sr, 250, 8000), vr = bandpass(R, sr, 250, 8000);
        std::vector<float> vm(N), vs(N);
        for (size_t i = 0; i < N; ++i) { vm[i] = 0.5f * (vl[i] + vr[i]); vs[i] = 0.5f * (vl[i] - vr[i]); }
        m.vocalSideToMidDb = 20 * std::log10((rmsOf(vs, 0, N) + 1e-9) / (rmsOf(vm, 0, N) + 1e-9));
        double a = 0, b = 0, c = 0, vpk = 0;
        for (size_t i = 0; i < N; ++i) { a += (double)vl[i] * vl[i]; b += (double)vr[i] * vr[i]; c += (double)vl[i] * vr[i]; vpk = std::max(vpk, (double)std::fabs(vm[i])); }
        m.vocalCorr = (float)(c / std::sqrt(a * b + 1e-18));
        m.vocalCrestDb = (float)(20 * std::log10(vpk + 1e-9) - 20 * std::log10(rmsOf(vm, 0, N) + 1e-9));
        // sibilance ratio
        auto sib = bandpass(M, sr, 5000, 9000), base = bandpass(M, sr, 1000, 3000);
        std::vector<double> r;
        for (size_t i = 0; i + 2048 <= N; i += 2048) r.push_back(rmsOf(sib, i, i + 2048) / (rmsOf(base, i, i + 2048) + 1e-9));
        m.sibP50 = (float)pctile(r, 0.5); m.sibP95 = (float)pctile(r, 0.95);
    }
    // tempo (sub envelope), tail decay (vocal-band), echo (1.5-6 kHz envelope)
    {
        Biquad lp; lp.lowpass(sr, 120.0); std::vector<float> sub(N);
        for (size_t i = 0; i < N; ++i) sub[i] = lp.tick(0, M[i]);
        double st = 0; auto pr = envPeak(sub, sr, 60.0 / 200.0, 60.0 / 60.0, &st);
        if (pr.first > 0) m.tempoBpm = (float)(60.0 / pr.first);
        auto hi = bandpass(M, sr, 1500, 6000); double es = 0; auto ep = envPeak(hi, sr, 0.06, 1.2, &es);
        m.echoTimeS = (float)ep.first; m.echoStrength = (float)ep.second;
        auto mid = bandpass(M, sr, 800, 6000);
        const int dec = 256; std::vector<double> env;
        for (size_t i = 0; i + dec <= N; i += dec) { double a = 0; for (int j = 0; j < dec; ++j) a += std::fabs(mid[i + (size_t)j]); env.push_back(20 * std::log10(a / dec + 1e-9)); }
        double mx = *std::max_element(env.begin(), env.end()), ht = (double)dec / sr; std::vector<double> sl;
        for (size_t i = 0; i + (size_t)(0.5 / ht) < env.size();) {
            if (env[i] > mx - 15 && env[i + 2] < env[i] - 5) {
                size_t len = (size_t)(0.5 / ht); double sx = 0, sy = 0, sxx = 0, sxy = 0;
                for (size_t k = 0; k < len; ++k) { double t = (double)k * ht; sx += t; sy += env[i + k]; sxx += t * t; sxy += t * env[i + k]; }
                double slope = ((double)len * sxy - sx * sy) / ((double)len * sxx - sx * sx);
                sl.push_back(-slope); i += len;
            } else ++i;
        }
        m.tailEvents = (int)sl.size(); m.tailDecayDbPerS = (float)pctile(sl, 0.5);
    }
    // pitch track (150-1500 Hz band, 2x decimated YIN) - meaningful for isolated vocals only
    {
        auto y = bandpass(M, sr, 120, 1500); const int dec = 2; const double fs = sr / dec;
        std::vector<float> d(N / dec); for (size_t i = 0; i < d.size(); ++i) d[i] = 0.5f * (y[i * 2] + y[i * 2 + 1]);
        const int W = 1024 / dec * 2, hop = 512 / dec * 2, tmin = (int)(fs / 900), tmax = (int)(fs / 100);
        std::vector<double> f0s; size_t frames = 0; std::vector<float> dd((size_t)tmax + 2);
        std::vector<double> rmsAll;
        for (size_t s = (size_t)tmax; s + (size_t)W <= d.size(); s += (size_t)hop) { double a = 0; for (int j = 0; j < W; ++j) a += (double)d[s + (size_t)j] * d[s + (size_t)j]; rmsAll.push_back(std::sqrt(a / W)); }
        double thr = pctile(rmsAll, 0.4); size_t fi = 0;
        for (size_t s = (size_t)tmax; s + (size_t)W <= d.size(); s += (size_t)hop, ++fi) {
            ++frames; if (rmsAll[fi] < thr) { f0s.push_back(0); continue; }
            double run = 0; dd[0] = 1;
            for (int tau = 1; tau <= tmax; ++tau) { double sm = 0; for (int j = 0; j < W; ++j) { double df = (double)d[s + (size_t)j] - d[s + (size_t)j - (size_t)tau]; sm += df * df; } run += sm; dd[(size_t)tau] = (float)(run > 1e-12 ? sm * tau / run : 1); }
            int pick = -1;
            for (int tau = tmin; tau < tmax; ++tau) if (dd[(size_t)tau] < 0.12f) { while (tau + 1 < tmax && dd[(size_t)tau + 1] < dd[(size_t)tau]) ++tau; pick = tau; break; }
            f0s.push_back(pick > 0 ? fs / pick : 0);
        }
        std::vector<double> v; size_t nv = 0; for (double f : f0s) if (f > 0) { v.push_back(f); ++nv; }
        m.voicedPct = frames ? 100.0f * (float)nv / (float)frames : 0;
        if (v.size() > 20) {
            m.f0Median = (float)pctile(v, 0.5); m.f0P10 = (float)pctile(v, 0.1); m.f0P90 = (float)pctile(v, 0.9);
            size_t flat = 0, jump = 0, pairs = 0; double dev = 0;
            for (size_t i = 0; i < v.size(); ++i) { double mi = 69 + 12 * std::log2(v[i] / 440.0); dev += std::fabs(mi - std::round(mi)) * 100; }
            m.tuneDevCents = (float)(dev / (double)v.size());
            for (size_t i = 1; i < f0s.size(); ++i) if (f0s[i] > 0 && f0s[i - 1] > 0) { double c = std::fabs(1200 * std::log2(f0s[i] / f0s[i - 1])); ++pairs; if (c < 3) ++flat; if (c > 60) ++jump; }
            if (pairs) { m.flatPitchPct = 100.0f * (float)flat / (float)pairs; m.stepJumpPct = 100.0f * (float)jump / (float)pairs; }
        }
    }
    // mix or isolated vocal?
    {
        float mixScore = 0;
        if (m.low150Pct > 45) mixScore += 0.45f; else if (m.low150Pct > 25) mixScore += 0.2f;
        if (m.subPct > 25) mixScore += 0.3f;
        if (m.centroidHz < 700) mixScore += 0.15f;
        if (m.silencePct < 1.0f) mixScore += 0.1f;
        if (mixScore >= 0.55f) { m.kind = SourceKind::Mix; m.kindConfidence = std::min(1.0f, mixScore); }
        else if (mixScore <= 0.25f) { m.kind = SourceKind::IsolatedVocal; m.kindConfidence = std::min(1.0f, 0.5f + (0.25f - mixScore)); }
        else { m.kind = SourceKind::Unknown; m.kindConfidence = 0.3f; }
    }
    return m;
}

inline const char* kindName(SourceKind k) { return k == SourceKind::Mix ? "full mix" : k == SourceKind::IsolatedVocal ? "isolated vocal" : "unknown"; }

inline std::string describe(const ReferenceMetrics& m) {
    char b[1400];
    std::snprintf(b, sizeof b,
        "%s (%.1f s): %s (confidence %.0f%%)\nPeak %.1f dBFS, RMS %.1f dBFS, crest %.1f dB, loudness range %.1f dB\n"
        "Low end <150 Hz: %.0f%%, centroid %d Hz, 95%% rolloff %d Hz\nVocal band stereo correlation %.2f, side/mid %.1f dB\n"
        "Sibilance ratio p50/p95: %.2f / %.2f\nTempo ~%.0f BPM, tail decay ~%.1f dB/s (%d events), rhythmic echo at %.2f s (strength %.2f)\n"
        "Pitch (reliable only for isolated vocals): voiced %.0f%%, F0 median %.0f Hz, flat segments %.0f%%, step jumps %.0f%%",
        m.name.c_str(), m.durationS, kindName(m.kind), m.kindConfidence * 100, m.peakDb, m.rmsDb, m.crestDb, m.loudnessRangeDb,
        m.low150Pct, (int)m.centroidHz, (int)m.rolloff95Hz, m.vocalCorr, m.vocalSideToMidDb, m.sibP50, m.sibP95, m.tempoBpm,
        m.tailDecayDbPerS, m.tailEvents, m.echoTimeS, m.echoStrength, m.voicedPct, m.f0Median, m.flatPitchPct, m.stepJumpPct);
    return b;
}

inline std::map<std::string, double> toMap(const ReferenceMetrics& m) {
    return {{"durationS", m.durationS}, {"peakDb", m.peakDb}, {"rmsDb", m.rmsDb}, {"crestDb", m.crestDb}, {"loudnessRangeDb", m.loudnessRangeDb},
            {"centroidHz", m.centroidHz}, {"low150Pct", m.low150Pct}, {"vocalCorr", m.vocalCorr}, {"vocalSideToMidDb", m.vocalSideToMidDb},
            {"sibP95", m.sibP95}, {"tempoBpm", m.tempoBpm}, {"tailDecayDbPerS", m.tailDecayDbPerS}, {"flatPitchPct", m.flatPitchPct},
            {"kindConfidence", m.kindConfidence}, {"isMix", m.kind == SourceKind::Mix ? 1.0 : 0.0}};
}

// Turns metrics into a proposed chain. Every module carries its reason and confidence in `note`.
inline PresetSpec suggestPreset(const ReferenceMetrics& m, const std::string& presetName, std::vector<Suggestion>* out = nullptr) {
    PresetSpec p; p.name = presetName; p.id = presetName; p.category = "Main Vocal";
    const bool mix = m.kind == SourceKind::Mix, iso = m.kind == SourceKind::IsolatedVocal;
    const std::string conf = iso ? "medium" : "low";
    auto add = [&](const char* type, ParamMap pm, const std::string& why, const std::string& c, bool enabled = true) {
        ModuleSpec s; s.type = type; s.params = std::move(pm); s.enabled = enabled; s.note = c + ": " + why; p.chain.push_back(s);
        if (out) out->push_back({type, "", why, c});
    };
    auto clampf = [](float v, float a, float b) { return std::min(std::max(v, a), b); };

    // 1. pitch
    float retune = 0, strength = 1;
    std::string why = "hard (instant) correction by default";
    if (iso && m.voicedPct > 20 && m.flatPitchPct < 35) { retune = 25; strength = 0.85f; why = "reference pitch moves smoothly between notes - softer retune"; }
    else if (iso && m.voicedPct > 20) why = "flat pitch segments and step jumps - hard correction";
    else why = "pitch cannot be measured reliably from a full mix; default is hard correction (set the key in the plugin)";
    add("pitchCorrector", {{"strength", strength}, {"retuneMs", retune}, {"hysteresis", 0.12f}}, why, iso && m.voicedPct > 20 ? "medium" : "low");

    // 2. EQ: tilt toward the reference relative to a neutral vocal-in-mix balance
    const float neutral[6] = {-1.3f, -1.4f, -6.4f, -8.7f, -18.7f, -50.0f};
    float dLow = m.relDb[0] - neutral[0], dPres = m.relDb[2] - neutral[2], dAir = 0.5f * ((m.relDb[3] - neutral[3]) + (m.relDb[4] - neutral[4]));
    add("eq", {{"hpHz", 90}, {"p1Hz", 300}, {"p1Db", clampf(0.5f * dLow, -3, 3)}, {"p3Hz", 3500}, {"p3Db", clampf(0.5f * dPres, -3, 3)},
               {"hsHz", 8500}, {"hsDb", clampf(0.5f * dAir, -4, 4)}},
        "tonal tilt of the reference vs a neutral vocal balance", conf);

    // 3. compressor
    float thr = -20, ratio = 4;
    if (iso) { if (m.vocalCrestDb < 10) { thr = -26; ratio = 6; } else if (m.vocalCrestDb < 14) { thr = -22; ratio = 4; } else { thr = -18; ratio = 3; } }
    add("compressor", {{"thresholdDb", thr}, {"ratio", ratio}, {"attackMs", 4}, {"releaseMs", 80}, {"kneeDb", 6}, {"makeupDb", 3}},
        iso ? "from the crest factor of the vocal" : "typical vocal compression; dynamics of a vocal inside a mix cannot be isolated", conf);

    // 4. de-esser
    float range = m.sibP95 > 1.2f ? 10.0f : (m.sibP95 < 0.8f ? 4.0f : 7.0f);
    add("deEsser", {{"freqHz", 6500}, {"thresholdDb", -28}, {"ratio", 4}, {"rangeDb", range}}, "from the sibilance ratio (5-9 kHz vs 1-3 kHz)", mix ? "low" : "medium");

    // 5. saturation / distortion (not measurable from a mix)
    add("saturation", {{"driveDb", 5}, {"type", 0}, {"toneHz", 14000}, {"mix", 0.6f}}, "gentle default colour; saturation cannot be measured reliably", "low");
    add("distortion", {{"driveDb", 14}, {"shape", 0}, {"mix", 0.25f}}, "only enable if you hear audible distortion on the voice", "low", false);

    // 6. width / doubler
    bool wide = m.vocalCorr < 0.45f, mid = m.vocalCorr >= 0.45f && m.vocalCorr < 0.8f;
    add("doubler", {{"levelDb", wide ? -7.0f : -10.0f}, {"delayMs", 18}, {"depthMs", 2}}, "vocal-band stereo correlation suggests doubles / stereo spread", mix ? "low" : "medium", wide || mid);
    add("stereoWidth", {{"width", wide ? 1.3f : (mid ? 1.12f : 1.0f)}, {"bassMonoHz", 140}}, "from the vocal-band L/R correlation", mix ? "low" : "medium");

    // 7. reverb, delay
    float rt = m.tailDecayDbPerS > 1 ? clampf(60.0f / m.tailDecayDbPerS, 0.4f, 2.2f) : 1.2f;
    float rmix = m.tailDecayDbPerS > 1 && m.tailDecayDbPerS < 6 ? 0.2f : 0.1f;
    add("reverb", {{"decayS", rt}, {"mix", rmix}, {"preDelayMs", 18}}, "from the decay of vocal-band energy after phrases (rough)", "low");
    bool echo = m.echoStrength > 0.3f;
    add("delay", {{"syncDiv", 2}, {"feedback", 0.3f}, {"mix", 0.1f}, {"pingPong", 1}}, "periodicity in the upper-mid envelope; may just be the rhythm of the track", "low", echo);

    add("limiter", {{"ceilingDb", -0.8f}, {"gainDb", 0}}, "output safety", "high");
    p.confidence = conf;
    p.description = std::string("Suggested from ") + m.name + " (" + kindName(m.kind) + "). Check by ear and edit.";
    return p;
}

}  // namespace ave
