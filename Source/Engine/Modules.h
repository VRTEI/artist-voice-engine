#pragma once
// ARTIST VOICE ENGINE - universal DSP modules. Pure C++20, no JUCE, no allocation in process().
#include <array>
#include <cstring>
#include <memory>

#include "Dsp.h"
#include "Types.h"

namespace ave {

struct HostInfo {
    double bpm = 120.0;
};

class Module {
public:
    virtual ~Module() = default;
    virtual void prepare(double sr, int maxBlock) = 0;
    virtual void reset() {}
    // Must not allocate: only reads the maps and sets coefficients.
    virtual void configure(const ParamMap& p, const Macros& m) = 0;
    virtual void process(float* L, float* R, int n, const HostInfo& h) = 0;
    virtual int latency() const { return 0; }
};

// ---------------------------------------------------------------- EQ
class EQModule : public Module {
    double sr_ = 44100;
    Biquad hp_, ls_, p1_, p2_, p3_, hs_, lp_;
public:
    void prepare(double sr, int) override { sr_ = sr; reset(); }
    void reset() override { for (Biquad* b : {&hp_, &ls_, &p1_, &p2_, &p3_, &hs_, &lp_}) b->reset(); }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "eq", n); };
        if (P("hpHz") > 21) hp_.highpass(sr_, P("hpHz"), 0.7071); else hp_.setIdentity();
        if (std::fabs(P("lsDb")) > 0.05f) ls_.lowShelf(sr_, P("lsHz"), P("lsDb")); else ls_.setIdentity();
        if (std::fabs(P("p1Db")) > 0.05f) p1_.peak(sr_, P("p1Hz"), P("p1Db"), P("p1Q")); else p1_.setIdentity();
        if (std::fabs(P("p2Db")) > 0.05f) p2_.peak(sr_, P("p2Hz"), P("p2Db"), P("p2Q")); else p2_.setIdentity();
        float p3db = P("p3Db") + m.bright * 2.5f;
        if (std::fabs(p3db) > 0.05f) p3_.peak(sr_, P("p3Hz"), p3db, P("p3Q")); else p3_.setIdentity();
        float hsdb = P("hsDb") + m.bright * 4.0f;
        if (std::fabs(hsdb) > 0.05f) hs_.highShelf(sr_, P("hsHz"), hsdb); else hs_.setIdentity();
        if (P("lpHz") < 19500) lp_.lowpass(sr_, P("lpHz")); else lp_.setIdentity();
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        Biquad* bs[7] = {&hp_, &ls_, &p1_, &p2_, &p3_, &hs_, &lp_};
        for (Biquad* b : bs) {
            if (!b->active) continue;
            for (int i = 0; i < n; ++i) { L[i] = b->tick(0, L[i]); R[i] = b->tick(1, R[i]); }
        }
    }
};

// ---------------------------------------------------------------- Compressor
class CompressorModule : public Module {
    double sr_ = 44100;
    float thr_ = -18, ratio_ = 3, knee_ = 6, makeup_ = 1, mix_ = 1, atk_ = 0, rel_ = 0, gr_ = 0;
public:
    void prepare(double sr, int) override { sr_ = sr; gr_ = 0; }
    void reset() override { gr_ = 0; }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "compressor", n); };
        thr_ = P("thresholdDb") - m.comp * 8.0f;
        ratio_ = P("ratio"); knee_ = P("kneeDb"); makeup_ = dbToLin(P("makeupDb")); mix_ = P("mix");
        atk_ = (float)std::exp(-1.0 / (sr_ * P("attackMs") * 0.001));
        rel_ = (float)std::exp(-1.0 / (sr_ * P("releaseMs") * 0.001));
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        const float slope = 1.0f / ratio_ - 1.0f;
        for (int i = 0; i < n; ++i) {
            float x = std::max(std::fabs(L[i]), std::fabs(R[i]));
            float lvl = linToDb(x), over = lvl - thr_, g;
            if (2 * over < -knee_) g = 0;
            else if (2 * std::fabs(over) <= knee_) g = slope * (over + knee_ / 2) * (over + knee_ / 2) / (2 * std::max(knee_, 0.01f));
            else g = slope * over;
            float c = (g < gr_) ? atk_ : rel_;
            gr_ = c * gr_ + (1 - c) * g;
            float gain = dbToLin(gr_) * makeup_;
            L[i] = L[i] * (1 - mix_) + L[i] * gain * mix_;
            R[i] = R[i] * (1 - mix_) + R[i] * gain * mix_;
        }
    }
};

// ---------------------------------------------------------------- De-esser (band-limited gain reduction)
class DeEsserModule : public Module {
    double sr_ = 44100;
    Biquad bp_;
    float thr_ = -26, ratio_ = 4, range_ = 8, mix_ = 1, env_ = 0, atk_ = 0, rel_ = 0;
public:
    void prepare(double sr, int) override { sr_ = sr; reset(); }
    void reset() override { bp_.reset(); env_ = 0; }
    void configure(const ParamMap& p, const Macros&) override {
        auto P = [&](const char* n) { return getParam(p, "deEsser", n); };
        bp_.bandpass(sr_, P("freqHz"), 1.4); thr_ = P("thresholdDb"); ratio_ = P("ratio"); range_ = P("rangeDb");
        mix_ = P("mix");
        atk_ = (float)std::exp(-1.0 / (sr_ * 0.0005)); rel_ = (float)std::exp(-1.0 / (sr_ * 0.040));
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        for (int i = 0; i < n; ++i) {
            float bl = bp_.tick(0, L[i]), br = bp_.tick(1, R[i]);
            float a = std::max(std::fabs(bl), std::fabs(br));
            env_ = (a > env_) ? atk_ * env_ + (1 - atk_) * a : rel_ * env_ + (1 - rel_) * a;
            float over = linToDb(env_) - thr_;
            float gr = over > 0 ? -over * (1 - 1 / ratio_) : 0;
            gr = std::max(gr, -range_);
            float g = dbToLin(gr);
            L[i] += (g - 1) * bl * mix_;
            R[i] += (g - 1) * br * mix_;
        }
    }
};

// ---------------------------------------------------------------- Saturation / Distortion (2x oversampled)
class SaturationModule : public Module {
    double sr_ = 44100;
    Oversampler2x os_[2];
    DelayLine dry_[2];
    OnePole tone_[2];
    Biquad dc_;
    float drive_ = 2, bias_ = 0, out_ = 1, mix_ = 1, comp_ = 1;
    int type_ = 0;
public:
    void prepare(double sr, int) override { sr_ = sr; dry_[0].init(64); dry_[1].init(64); reset(); }
    void reset() override { for (auto& o : os_) o.reset(); for (auto& d : dry_) d.clear(); dc_.reset(); tone_[0].z = tone_[1].z = 0; }
    int latency() const override { return Oversampler2x::latency; }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "saturation", n); };
        float dDb = std::min(std::max(P("driveDb") + m.drive * 8.0f, 0.0f), 36.0f);
        drive_ = dbToLin(dDb); comp_ = 1.0f / std::pow(drive_, 0.6f);
        bias_ = P("bias"); type_ = (int)std::lround(P("type")); out_ = dbToLin(P("outDb")); mix_ = P("mix");
        tone_[0].setLowpass(sr_, P("toneHz")); tone_[1].setLowpass(sr_, P("toneHz"));
        dc_.highpass(sr_, 12.0);
    }
    static inline float shape(int type, float x) {
        switch (type) {
            case 1: return x >= 0 ? (1.0f - std::exp(-x)) : -(1.0f - std::exp(1.35f * x)) * 0.8f;  // tube-like
            case 2: return x / (1.0f + std::fabs(x));                                              // tape-like
            default: return std::tanh(x);
        }
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        float* ch[2] = {L, R};
        const float b0 = shape(type_, bias_);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i) {
                float x = ch[c][i];
                dry_[c].push(x);
                float y = os_[c].process(x, [&](float v) { return shape(type_, v * drive_ + bias_) - b0; });
                y = dc_.tick(c, y) * comp_;
                y = tone_[c].tick(y) * out_;
                float d = dry_[c].readInt(Oversampler2x::latency);
                ch[c][i] = d * (1 - mix_) + y * mix_;
            }
    }
};

class DistortionModule : public Module {
    double sr_ = 44100;
    Oversampler2x os_[2];
    DelayLine dry_[2];
    Biquad pre_, post_;
    float drive_ = 4, out_ = 1, mix_ = 0.5f, levels_ = 0;
    int shape_ = 0;
public:
    void prepare(double sr, int) override { sr_ = sr; dry_[0].init(64); dry_[1].init(64); reset(); }
    void reset() override { for (auto& o : os_) o.reset(); for (auto& d : dry_) d.clear(); pre_.reset(); post_.reset(); }
    int latency() const override { return Oversampler2x::latency; }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "distortion", n); };
        float dDb = std::min(std::max(P("driveDb") + m.drive * 8.0f, 0.0f), 48.0f);
        drive_ = dbToLin(dDb); shape_ = (int)std::lround(P("shape")); out_ = dbToLin(P("outDb")); mix_ = P("mix");
        float bits = P("crushBits"); levels_ = bits >= 1.0f ? std::pow(2.0f, bits - 1.0f) : 0.0f;
        pre_.highpass(sr_, P("preHpHz")); post_.lowpass(sr_, P("postLpHz"));
    }
    inline float fn(float v) const {
        float x = v * drive_;
        switch (shape_) {
            case 1: return std::sin(std::min(std::max(x, -6.0f), 6.0f) * 1.2f) * 0.9f;                 // wave-fold
            case 2: return x >= 0 ? std::min(x, 1.0f) : std::tanh(x * 0.8f);                           // asymmetric
            default: return std::min(std::max(x, -1.0f), 1.0f);                                        // hard clip
        }
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        float* ch[2] = {L, R};
        const float comp = 1.0f / std::pow(drive_, 0.35f);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i) {
                float x = ch[c][i];
                dry_[c].push(x);
                float y = os_[c].process(pre_.tick(c, x), [&](float v) { return fn(v); });
                if (levels_ > 0) y = std::round(y * levels_) / levels_;
                y = post_.tick(c, y) * comp * out_;
                float d = dry_[c].readInt(Oversampler2x::latency);
                ch[c][i] = d * (1 - mix_) + y * mix_;
            }
    }
};

// ---------------------------------------------------------------- Doubler (modulated short delays)
class DoublerModule : public Module {
    double sr_ = 44100;
    DelayLine d_[2];
    float delay_ = 800, depth_ = 80, rate_ = 0.8f, level_ = 0.4f, spread_ = 1, mix_ = 1;
    double ph_ = 0;
public:
    void prepare(double sr, int) override { sr_ = sr; d_[0].init((int)(sr * 0.08)); d_[1].init((int)(sr * 0.08)); ph_ = 0; }
    void reset() override { d_[0].clear(); d_[1].clear(); }
    void configure(const ParamMap& p, const Macros&) override {
        auto P = [&](const char* n) { return getParam(p, "doubler", n); };
        delay_ = (float)(P("delayMs") * 0.001 * sr_); depth_ = (float)(P("depthMs") * 0.001 * sr_);
        rate_ = P("rateHz"); level_ = dbToLin(P("levelDb")); spread_ = P("spread"); mix_ = P("mix");
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        const double inc = 2 * kPi * rate_ / sr_;
        for (int i = 0; i < n; ++i) {
            float m = 0.5f * (L[i] + R[i]);
            d_[0].push(m); d_[1].push(m);
            float v1 = d_[0].read(delay_ + depth_ * (1 + (float)std::sin(ph_)) * 0.5f);
            float v2 = d_[1].read(delay_ * 1.17f + depth_ * (1 + (float)std::sin(ph_ * 1.13 + 1.57)) * 0.5f);
            ph_ += inc; if (ph_ > 2 * kPi) ph_ -= 2 * kPi;
            float s = spread_;
            L[i] += mix_ * level_ * (v1 + (1 - s) * v2);
            R[i] += mix_ * level_ * (v2 + (1 - s) * v1);
        }
    }
};

// ---------------------------------------------------------------- Stereo width
class StereoWidthModule : public Module {
    double sr_ = 44100;
    Biquad lp_;
    float width_ = 1, mid_ = 1, side_ = 1;
public:
    void prepare(double sr, int) override { sr_ = sr; lp_.reset(); }
    void reset() override { lp_.reset(); }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "stereoWidth", n); };
        width_ = std::min(std::max(P("width") + m.width * 0.5f, 0.0f), 2.0f);
        mid_ = dbToLin(P("midDb")); side_ = dbToLin(P("sideDb")); lp_.lowpass(sr_, P("bassMonoHz"));
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        for (int i = 0; i < n; ++i) {
            float M = 0.5f * (L[i] + R[i]) * mid_, S = 0.5f * (L[i] - R[i]);
            S -= lp_.tick(0, S);  // side below the bass-mono frequency is removed
            S *= width_ * side_;
            L[i] = M + S; R[i] = M - S;
        }
    }
};

// ---------------------------------------------------------------- Reverb (8-line FDN, Householder feedback)
class ReverbModule : public Module {
    static constexpr int N = 8;
    double sr_ = 44100;
    DelayLine lines_[N], pre_, ap_[2][2];
    float base_[N] = {}, fb_[N] = {}, modPh_[N] = {}, damp_[N] = {}, state_[N] = {};
    float preS_ = 0, mix_ = 0.15f, width_ = 1, apG_ = 0.6f;
    Biquad lc_, hc_;
    float apDelay_[2][2] = {};
public:
    void prepare(double sr, int) override {
        sr_ = sr;
        const double ms[N] = {29.7, 37.1, 41.1, 43.7, 53.3, 59.9, 67.7, 79.3};
        for (int k = 0; k < N; ++k) {
            base_[k] = (float)(ms[k] * 0.001 * sr); lines_[k].init((int)base_[k] + 16);
            modPh_[k] = (float)k * 0.8f;
        }
        pre_.init((int)(sr * 0.22));
        const double apms[2][2] = {{5.3, 7.9}, {6.1, 8.7}};
        for (int c = 0; c < 2; ++c) for (int a = 0; a < 2; ++a) { apDelay_[c][a] = (float)(apms[c][a] * 0.001 * sr); ap_[c][a].init((int)apDelay_[c][a] + 4); }
        reset();
    }
    void reset() override {
        for (auto& l : lines_) l.clear();
        pre_.clear();
        for (auto& r : ap_) for (auto& a : r) a.clear();
        for (int k = 0; k < N; ++k) state_[k] = 0;
        lc_.reset(); hc_.reset();
    }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "reverb", n); };
        float decay = P("decayS");
        for (int k = 0; k < N; ++k) fb_[k] = std::pow(10.0f, -3.0f * (base_[k] / (float)sr_) / decay);
        float fc = 16000.0f - P("damping") * 14500.0f;
        float a = 1.0f - std::exp(-2.0f * (float)kPi * fc / (float)sr_);
        for (int k = 0; k < N; ++k) damp_[k] = a;
        preS_ = (float)(P("preDelayMs") * 0.001 * sr_);
        float amt = P("mix") * (1.0f + m.space);
        mix_ = std::min(std::max(amt, 0.0f), 1.0f);
        width_ = P("width");
        lc_.highpass(sr_, P("lowCutHz")); hc_.lowpass(sr_, P("highCutHz"));
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        static const float sL[N] = {1, 1, 1, 1, -1, -1, -1, -1}, sR[N] = {1, -1, 1, -1, 1, -1, 1, -1};
        static const float inS[N] = {1, -1, 1, -1, -1, 1, -1, 1};
        const float modInc = (float)(2 * kPi * 0.31 / sr_);
        for (int i = 0; i < n; ++i) {
            float in = 0.5f * (L[i] + R[i]);
            pre_.push(in);
            float x = pre_.read(preS_);
            for (int a = 0; a < 2; ++a) {  // input diffusion (mono)
                float d = ap_[0][a].read(apDelay_[0][a]);
                float w = x + apG_ * d; ap_[0][a].push(w);
                x = d - apG_ * w;
            }
            float v[N], sum = 0, wl = 0, wr = 0;
            for (int k = 0; k < N; ++k) {
                modPh_[k] += modInc * (1.0f + 0.07f * (float)k);
                float md = 3.0f * std::sin(modPh_[k]);
                float t = lines_[k].read(base_[k] - 4.0f + md + 4.0f);
                state_[k] += damp_[k] * (t - state_[k]);
                v[k] = state_[k] * fb_[k];
                sum += v[k]; wl += t * sL[k]; wr += t * sR[k];
            }
            const float h = 0.25f * sum;
            for (int k = 0; k < N; ++k) lines_[k].push(v[k] - h + x * inS[k] * 0.3f);
            float outL = wl * 0.35f, outR = wr * 0.35f;
            float M = 0.5f * (outL + outR), S = 0.5f * (outL - outR) * width_;
            outL = M + S; outR = M - S;
            outL = hc_.tick(0, lc_.tick(0, outL)); outR = hc_.tick(1, lc_.tick(1, outR));
            L[i] += outL * mix_; R[i] += outR * mix_;
        }
    }
};

// ---------------------------------------------------------------- Delay (tempo sync, ping-pong)
class DelayModule : public Module {
    double sr_ = 44100;
    DelayLine d_[2];
    Biquad hp_, lp_;
    float timeMs_ = 250, fb_ = 0.3f, mix_ = 0.12f, curDelay_ = 11025;
    int sync_ = 0; bool pp_ = false;
    float space_ = 0, baseMix_ = 0.12f;
public:
    void prepare(double sr, int) override { sr_ = sr; d_[0].init((int)(sr * 3.2)); d_[1].init((int)(sr * 3.2)); reset(); curDelay_ = (float)(0.25 * sr); }
    void reset() override { d_[0].clear(); d_[1].clear(); hp_.reset(); lp_.reset(); }
    void configure(const ParamMap& p, const Macros& m) override {
        auto P = [&](const char* n) { return getParam(p, "delay", n); };
        sync_ = (int)std::lround(P("syncDiv")); timeMs_ = P("timeMs"); fb_ = P("feedback"); pp_ = P("pingPong") > 0.5f;
        hp_.highpass(sr_, P("hpHz")); lp_.lowpass(sr_, P("lpHz"));
        mix_ = std::min(std::max(P("mix") * (1.0f + m.space), 0.0f), 1.0f);
    }
    void process(float* L, float* R, int n, const HostInfo& h) override {
        static const float beats[7] = {0, 1, 0.5f, 0.75f, 0.25f, 2, 1.5f};
        float targetMs = sync_ == 0 ? timeMs_ : (float)(60000.0 / std::max(h.bpm, 30.0) * beats[sync_]);
        float target = std::min(std::max((float)(targetMs * 0.001 * sr_), 32.0f), (float)(sr_ * 3.0));
        const float sm = 0.0008f;
        for (int i = 0; i < n; ++i) {
            curDelay_ += (target - curDelay_) * sm;
            float tl = d_[0].read(curDelay_), tr = d_[1].read(curDelay_);
            float fl = lp_.tick(0, hp_.tick(0, tl)) * fb_, fr = lp_.tick(1, hp_.tick(1, tr)) * fb_;
            if (pp_) { d_[0].push(0.5f * (L[i] + R[i]) + fr); d_[1].push(fl); }
            else { d_[0].push(L[i] + fl); d_[1].push(R[i] + fr); }
            L[i] += tl * mix_; R[i] += tr * mix_;
        }
    }
};

// ---------------------------------------------------------------- Limiter (1 ms look-ahead)
class LimiterModule : public Module {
    double sr_ = 44100;
    int la_ = 44;
    DelayLine dl_[2];
    std::vector<float> need_, envb_;
    int pos_ = 0;
    float ceil_ = 0.9f, gain_ = 1, relC_ = 0.001f, env_ = 1, sum_ = 0;
public:
    void prepare(double sr, int) override {
        sr_ = sr; la_ = std::max(8, (int)std::lround(sr * 0.001));
        dl_[0].init(la_ + 8); dl_[1].init(la_ + 8);
        need_.assign((size_t)la_ + 1, 1.0f); envb_.assign((size_t)la_, 1.0f); reset();
    }
    void reset() override {
        dl_[0].clear(); dl_[1].clear(); std::fill(need_.begin(), need_.end(), 1.0f);
        std::fill(envb_.begin(), envb_.end(), 1.0f); pos_ = 0; env_ = 1; sum_ = (float)la_;
    }
    int latency() const override { return la_; }
    void configure(const ParamMap& p, const Macros&) override {
        auto P = [&](const char* n) { return getParam(p, "limiter", n); };
        ceil_ = dbToLin(P("ceilingDb")); gain_ = dbToLin(P("gainDb"));
        relC_ = 1.0f - (float)std::exp(-1.0 / (sr_ * P("releaseMs") * 0.001));
    }
    void process(float* L, float* R, int n, const HostInfo&) override {
        const int nl = la_ + 1;
        for (int i = 0; i < n; ++i) {
            float xl = L[i] * gain_, xr = R[i] * gain_;
            dl_[0].push(xl); dl_[1].push(xr);
            float pk = std::max(std::fabs(xl), std::fabs(xr));
            need_[(size_t)pos_ % (size_t)nl] = pk > ceil_ ? ceil_ / pk : 1.0f;
            float gmin = 1.0f;
            for (int k = 0; k < nl; ++k) gmin = std::min(gmin, need_[(size_t)k]);
            env_ = std::min(gmin, env_ + (1.0f - env_) * relC_);
            int ei = pos_ % la_;
            sum_ += env_ - envb_[(size_t)ei]; envb_[(size_t)ei] = env_;
            float g = sum_ / (float)la_;
            pos_ = (pos_ + 1) % (nl * la_);
            float ol = dl_[0].readInt(la_) * g, or_ = dl_[1].readInt(la_) * g;
            L[i] = std::min(std::max(ol, -ceil_), ceil_); R[i] = std::min(std::max(or_, -ceil_), ceil_);
        }
    }
};

}  // namespace ave
