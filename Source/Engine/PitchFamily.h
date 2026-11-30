#pragma once
// Pitch Correction + Pitch Shifter + Formant Shifter share ONE pitch-synchronous engine (PSOLA-style),
// so a chain with all three still costs a single analysis + resynthesis stage and a single latency.
#include <cmath>
#include <vector>

#include "Modules.h"

namespace ave {

class PitchFamilyModule : public Module {
    static constexpr int kRing = 16384, kMask = kRing - 1, kRecs = 128;

    struct Rec { long long tc = -1; bool voiced = false; float T = 200, semis = 0; };

    double sr_ = 44100;
    int dec_ = 2, hop_ = 265, wy_ = 1024, D_ = 1800, sinceHop_ = 0;
    double tmin_ = 63, tmax_ = 588;
    long long n_ = -1;

    std::vector<float> inL_, inR_, lp_, outL_, outR_, vflag_, xs_, d_;
    Rec recs_[kRecs];
    int recPos_ = 0;
    float lpState_ = 0, lpA_ = 0.1f;

    // analysis state
    float lastF0_ = 0, f0Hist_[3] = {0, 0, 0};
    int unvoicedRun_ = 0, voicedTarget_ = 0;
    float curTargetMidi_ = -1000;

    // synthesis state
    double ts_ = 0;
    float T_ = 220, semisState_ = 0, vm_ = 0, vmCoef_ = 0.01f;

    // parameters
    float strength_ = 1, retuneMs_ = 0, hyst_ = 0.12f, shiftSemis_ = 0, formantSemis_ = 0, tune_ = 1;
    int key_ = 0, scale_ = 0;
    bool hasPC_ = false;
    Macros mac_;
    ParamMap pcMap_, psMap_, fsMap_;
    bool havePC_ = false, havePS_ = false, haveFS_ = false;

    static bool inScale(int scale, int pc) {
        static const bool tab[6][12] = {
            {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1},
            {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0}, {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0},
            {1, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0}, {1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 0, 1}};
        return tab[std::min(std::max(scale, 0), 5)][((pc % 12) + 12) % 12];
    }

    float snapMidi(float midi) {
        // nearest allowed note, with hysteresis against the previously chosen target
        int r = std::lround(midi);
        float best = -1000, bd = 1e9f;
        for (int k = -7; k <= 7; ++k) {
            int cand = r + k;
            if (!inScale(scale_, cand - key_)) continue;
            float d = std::fabs(midi - (float)cand);
            if (d < bd) { bd = d; best = (float)cand; }
        }
        if (curTargetMidi_ > -999 && best != curTargetMidi_) {
            float dCur = std::fabs(midi - curTargetMidi_);
            if (dCur - bd < hyst_ && inScale(scale_, (int)std::lround(curTargetMidi_) - key_)) return curTargetMidi_;
        }
        curTargetMidi_ = best;
        return best;
    }

    void detect() {
        // YIN on a (decimated) copy of the last window of the mono signal.
        const int needTotal = wy_ + (int)tmax_ + dec_ * 2;
        const int nd = needTotal / dec_;
        if ((int)xs_.size() < nd) return;
        long long start = n_ - (long long)nd * dec_ + 1;
        for (int k = 0; k < nd; ++k) {
            float s = 0;
            for (int j = 0; j < dec_; ++j) s += lp_[(size_t)((start + (long long)k * dec_ + j) & kMask)];
            xs_[(size_t)k] = s / (float)dec_;
        }
        const int Wd = wy_ / dec_, tmaxD = (int)(tmax_ / dec_), tminD = std::max(2, (int)(tmin_ / dec_));
        const int base = nd - Wd;
        double energy = 0;
        for (int j = 0; j < Wd; ++j) energy += (double)xs_[(size_t)(base + j)] * xs_[(size_t)(base + j)];
        float rms = (float)std::sqrt(energy / Wd);

        bool voiced = false; float f0 = 0, T = 0;
        if (rms > 0.002f) {
            // difference function (note: lp_ holds a low-passed mono signal, good enough for F0)
            double run = 0; float* dd = d_.data();
            dd[0] = 1;
            for (int tau = 1; tau <= tmaxD; ++tau) {
                double s = 0;
                const float* a = &xs_[(size_t)base]; const float* b = &xs_[(size_t)(base - tau)];
                for (int j = 0; j < Wd; ++j) { double df = (double)a[j] - b[j]; s += df * df; }
                run += s; dd[tau] = (float)(run > 1e-12 ? s * tau / run : 1.0);
            }
            int pick = -1;
            for (int tau = tminD; tau < tmaxD; ++tau)
                if (dd[tau] < 0.16f) {
                    while (tau + 1 < tmaxD && dd[tau + 1] < dd[tau]) ++tau;
                    pick = tau; break;
                }
            if (pick < 0) {
                int am = tminD; for (int tau = tminD; tau < tmaxD; ++tau) if (dd[tau] < dd[am]) am = tau;
                if (dd[am] < 0.30f) pick = am;
            }
            if (pick > 0 && pick + 1 <= tmaxD) {
                float a = dd[pick - 1], b = dd[pick], c = dd[pick + 1];
                float den = a - 2 * b + c, off = std::fabs(den) > 1e-9f ? 0.5f * (a - c) / den : 0.0f;
                float tau = (float)pick + std::min(std::max(off, -1.0f), 1.0f);
                T = tau * (float)dec_; f0 = (float)(sr_ / T); voiced = f0 > 70 && f0 < 800;
            }
        }
        if (voiced) {
            f0Hist_[2] = f0Hist_[1]; f0Hist_[1] = f0Hist_[0]; f0Hist_[0] = f0;
            float a = f0Hist_[0], b = f0Hist_[1] > 0 ? f0Hist_[1] : a, c = f0Hist_[2] > 0 ? f0Hist_[2] : a;
            float med = std::max(std::min(a, b), std::min(std::max(a, b), c));
            lastF0_ = med; unvoicedRun_ = 0;
        } else if (++unvoicedRun_ <= 3 && lastF0_ > 0) {
            voiced = true;  // short hang-over
        } else { f0Hist_[0] = f0Hist_[1] = f0Hist_[2] = 0; curTargetMidi_ = -1000; }

        Rec& r = recs_[recPos_]; recPos_ = (recPos_ + 1) % kRecs;
        r.tc = n_ - wy_ / 2; r.voiced = voiced;
        if (voiced) {
            r.T = (float)(sr_ / lastF0_);
            float midi = 69.0f + 12.0f * std::log2(lastF0_ / 440.0f);
            float semis = shiftSemis_;
            if (hasPC_ && strength_ * tune_ > 0.001f) {
                float tgt = snapMidi(midi);
                semis += (tgt - midi) * strength_ * tune_;
            }
            r.semis = semis;
        } else { r.T = T_; r.semis = 0; }
    }

    const Rec* lookup(double c0) const {
        const Rec* best = nullptr; double bd = 1e18;
        for (int i = 0; i < kRecs; ++i)
            if (recs_[i].tc >= 0) { double d = std::fabs((double)recs_[i].tc - c0); if (d < bd) { bd = d; best = &recs_[i]; } }
        return best;
    }

    inline float interp(const std::vector<float>& b, double pos) const {
        long long i0 = (long long)std::floor(pos); float fr = (float)(pos - (double)i0);
        float a = b[(size_t)(i0 & kMask)], c = b[(size_t)((i0 + 1) & kMask)];
        return a + (c - a) * fr;
    }

    void scheduleGrain() {
        const double c0 = ts_ - D_;
        const Rec* rec = lookup(c0);
        bool voiced = rec && rec->voiced;
        float T = voiced ? rec->T : T_;
        T = std::min(std::max(T, (float)tmin_), (float)tmax_);
        float target = voiced ? rec->semis : 0.0f;
        float alpha = 1.0f;
        if (retuneMs_ > 0.01f) alpha = 1.0f - std::exp(-(T / (float)sr_) / (retuneMs_ * 0.001f));
        semisState_ += alpha * (target - semisState_);
        float rho = std::min(std::max(std::pow(2.0f, semisState_ / 12.0f), 0.5f), 2.0f);
        float phi = std::pow(2.0f, formantSemis_ / 12.0f);
        T_ = T;
        const float S = T / rho, hl = T / phi;

        // pitch-mark alignment: nearest strong positive peak of the low-passed signal around c0
        long long ci = (long long)std::llround(c0), lo = ci - (long long)(T * 0.5f), hi = ci + (long long)(T * 0.5f);
        long long cbest = ci; float vbest = -1e9f;
        for (long long k = lo; k <= hi; ++k) { float v = lp_[(size_t)(k & kMask)]; if (v > vbest) { vbest = v; cbest = k; } }
        const double c = (double)cbest;

        const long long tsInt = (long long)std::llround(ts_);
        const float g = std::min(std::max(S / hl, 0.25f), 3.0f);
        const int jmax = (int)std::ceil(hl);
        for (int j = -jmax; j <= jmax; ++j) {
            long long oi = tsInt + j;
            if (oi < n_) continue;  // already output
            float w = 0.5f * (1.0f + std::cos((float)kPi * (float)j / hl));
            if (std::fabs((float)j) >= hl) continue;
            double pos = c + (double)j * phi;
            outL_[(size_t)(oi & kMask)] += g * w * interp(inL_, pos);
            outR_[(size_t)(oi & kMask)] += g * w * interp(inR_, pos);
        }
        // voiced flag for the span this grain "owns"
        const int half = (int)std::lround(S * 0.5f);
        for (int j = -half; j < half; ++j) {
            long long oi = tsInt + j;
            if (oi >= n_) vflag_[(size_t)(oi & kMask)] = voiced ? 1.0f : 0.0f;
        }
        ts_ += S;
    }

public:
    PitchFamilyModule() = default;

    // The chain builder calls this for every pitch-family module present; the module fuses them.
    void addSub(const std::string& type, const ParamMap& p) {
        if (type == "pitchCorrector") { pcMap_ = p; havePC_ = true; }
        else if (type == "pitchShifter") { psMap_ = p; havePS_ = true; }
        else if (type == "formantShifter") { fsMap_ = p; haveFS_ = true; }
    }

    static int latencyFor(double sr) {
        double tmax = sr / 75.0, hlMax = tmax / std::pow(2.0, -6.0 / 12.0);
        return (int)std::ceil(hlMax + 1.5 * tmax + 16.0);
    }

    void prepare(double sr, int) override {
        sr_ = sr; dec_ = std::max(1, (int)std::lround(sr / 22050.0));
        tmin_ = sr / 700.0; tmax_ = sr / 75.0;
        hop_ = (int)(sr * 0.006); wy_ = ((int)(sr * 0.0232) / dec_) * dec_;
        D_ = latencyFor(sr);
        inL_.assign(kRing, 0); inR_.assign(kRing, 0); lp_.assign(kRing, 0);
        outL_.assign(kRing, 0); outR_.assign(kRing, 0); vflag_.assign(kRing, 0);
        xs_.assign((size_t)((wy_ + (int)tmax_ + dec_ * 2) / dec_ + 8), 0.0f);
        d_.assign((size_t)(tmax_ / dec_) + 8, 1.0f);
        lpA_ = 1.0f - (float)std::exp(-2.0 * kPi * 1200.0 / sr);
        vmCoef_ = 1.0f - (float)std::exp(-1.0 / (sr * 0.004));
        reset();
    }
    void reset() override {
        std::fill(inL_.begin(), inL_.end(), 0.0f); std::fill(inR_.begin(), inR_.end(), 0.0f);
        std::fill(lp_.begin(), lp_.end(), 0.0f); std::fill(outL_.begin(), outL_.end(), 0.0f);
        std::fill(outR_.begin(), outR_.end(), 0.0f); std::fill(vflag_.begin(), vflag_.end(), 0.0f);
        for (auto& r : recs_) r = Rec();
        recPos_ = 0; n_ = -1; sinceHop_ = 0; lpState_ = 0; lastF0_ = 0; unvoicedRun_ = 99; curTargetMidi_ = -1000;
        f0Hist_[0] = f0Hist_[1] = f0Hist_[2] = 0; ts_ = D_; T_ = (float)(sr_ / 150.0); semisState_ = 0; vm_ = 0;
    }
    int latency() const override { return D_; }

    void configure(const ParamMap&, const Macros& m) override {
        // (the per-type maps were stored by addSub)
        mac_ = m; tune_ = m.tune;
        hasPC_ = havePC_;
        strength_ = havePC_ ? getParam(pcMap_, "pitchCorrector", "strength") : 0.0f;
        retuneMs_ = havePC_ ? getParam(pcMap_, "pitchCorrector", "retuneMs") : 0.0f;
        hyst_ = havePC_ ? getParam(pcMap_, "pitchCorrector", "hysteresis") : 0.12f;
        key_ = havePC_ ? (int)std::lround(getParam(pcMap_, "pitchCorrector", "key")) : 0;
        scale_ = havePC_ ? (int)std::lround(getParam(pcMap_, "pitchCorrector", "scale")) : 0;
        if (m.scaleSel > 0) { scale_ = m.scaleSel - 1; key_ = m.key; }
        shiftSemis_ = havePS_ ? getParam(psMap_, "pitchShifter", "semitones") + getParam(psMap_, "pitchShifter", "cents") / 100.0f : 0.0f;
        formantSemis_ = haveFS_ ? getParam(fsMap_, "formantShifter", "semitones") : 0.0f;
    }

    void process(float* L, float* R, int n, const HostInfo&) override {
        for (int i = 0; i < n; ++i) {
            ++n_;
            inL_[(size_t)(n_ & kMask)] = L[i]; inR_[(size_t)(n_ & kMask)] = R[i];
            lpState_ += lpA_ * (0.5f * (L[i] + R[i]) - lpState_);
            lp_[(size_t)(n_ & kMask)] = lpState_;
            if (++sinceHop_ >= hop_) { sinceHop_ = 0; if (n_ > wy_ + (long long)tmax_ + 64) detect(); }
            for (int guard = 0; guard < 8; ++guard) {
                // look-ahead of the next grain: schedule it as soon as its first sample is due
                float T = std::min(std::max(T_, (float)tmin_), (float)tmax_);
                float hl = T / std::pow(2.0f, formantSemis_ / 12.0f);
                if (ts_ - hl <= (double)n_) scheduleGrain(); else break;
            }
            size_t o = (size_t)(n_ & kMask);
            float wetL = outL_[o], wetR = outR_[o], vf = vflag_[o];
            outL_[o] = 0; outR_[o] = 0; vflag_[o] = 0;
            vm_ += vmCoef_ * (vf - vm_);
            float dl = inL_[(size_t)((n_ - D_) & kMask)], dr = inR_[(size_t)((n_ - D_) & kMask)];
            if (n_ < D_) dl = dr = 0;
            L[i] = dl + vm_ * (wetL - dl);
            R[i] = dr + vm_ * (wetR - dr);
        }
    }
};

}  // namespace ave
