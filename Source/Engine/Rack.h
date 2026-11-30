#pragma once
// The Rack is the single DSP engine. Artist profiles only describe *what* goes into it (PresetSpec).
#include <memory>

#include "Modules.h"
#include "PitchFamily.h"

namespace ave {

inline std::unique_ptr<Module> makeModule(const std::string& type) {
    if (type == "eq") return std::make_unique<EQModule>();
    if (type == "compressor") return std::make_unique<CompressorModule>();
    if (type == "deEsser") return std::make_unique<DeEsserModule>();
    if (type == "saturation") return std::make_unique<SaturationModule>();
    if (type == "distortion") return std::make_unique<DistortionModule>();
    if (type == "doubler") return std::make_unique<DoublerModule>();
    if (type == "stereoWidth") return std::make_unique<StereoWidthModule>();
    if (type == "reverb") return std::make_unique<ReverbModule>();
    if (type == "delay") return std::make_unique<DelayModule>();
    if (type == "limiter") return std::make_unique<LimiterModule>();
    return nullptr;
}

inline bool isPitchFamily(const std::string& t) {
    return t == "pitchCorrector" || t == "pitchShifter" || t == "formantShifter";
}

class Chain {
    struct Entry { int specIdx = -1; std::unique_ptr<Module> mod; bool pitch = false; };
    std::vector<ModuleSpec> specs_;
    std::vector<Entry> entries_;
    DelayLine padL_, padR_;
    int pad_ = 0, latency_ = 0;
    Macros macros_;

    void applyConfig() {
        for (auto& e : entries_) {
            if (e.pitch) {
                auto* pf = static_cast<PitchFamilyModule*>(e.mod.get());
                for (auto& s : specs_) if (s.enabled && isPitchFamily(s.type)) pf->addSub(s.type, s.params);
                pf->configure(ParamMap(), macros_);
            } else {
                e.mod->configure(specs_[(size_t)e.specIdx].params, macros_);
            }
        }
    }
public:
    void build(const std::vector<ModuleSpec>& specs, double sr, int maxBlock, int targetLatency) {
        specs_ = specs; entries_.clear();
        int sum = 0; bool pitchDone = false;
        for (size_t i = 0; i < specs_.size(); ++i) {
            const auto& s = specs_[i];
            if (!s.enabled) continue;
            Entry e; e.specIdx = (int)i;
            if (isPitchFamily(s.type)) {
                if (pitchDone) continue;  // fused into the first pitch-family module
                pitchDone = true; e.pitch = true; e.mod = std::make_unique<PitchFamilyModule>();
            } else {
                e.mod = makeModule(s.type);
                if (!e.mod) continue;
            }
            e.mod->prepare(sr, maxBlock); sum += e.mod->latency();
            entries_.push_back(std::move(e));
        }
        latency_ = std::max(sum, targetLatency);
        pad_ = std::max(0, targetLatency - sum);
        padL_.init(pad_ + 8); padR_.init(pad_ + 8);
        applyConfig();
    }
    int latency() const { return latency_; }
    void setMacros(const Macros& m) { macros_ = m; applyConfig(); }
    void updateParams(int specIdx, const ParamMap& p) {
        if (specIdx < 0 || specIdx >= (int)specs_.size()) return;
        specs_[(size_t)specIdx].params = p; applyConfig();
    }
    void process(float* L, float* R, int n, const HostInfo& h) {
        for (auto& e : entries_) e.mod->process(L, R, n, h);
        if (pad_ > 0)
            for (int i = 0; i < n; ++i) {
                padL_.push(L[i]); padR_.push(R[i]);
                L[i] = padL_.readInt(pad_); R[i] = padR_.readInt(pad_);
            }
    }
};

class Rack {
    struct Layer { Chain chain; float gain = 0.5f, panL = 1, panR = 1; bool enabled = true; };
    Chain main_;
    std::vector<std::unique_ptr<Layer>> layers_;
    std::vector<float> sL_, sR_, iL_, iR_;
    DelayLine dryL_, dryR_;
    LimiterModule master_;  // final safety limiter after layers + dry/wet (-0.3 dBFS)
    float inG_ = 1, outG_ = 1;
    int latency_ = 0, chainLatency_ = 0, maxBlock_ = 512;
    Macros macros_;
    SpinLock lock_;

public:
    static int masterLookahead(double sr) { return std::max(8, (int)std::lround(sr * 0.001)); }
    static int chainTarget(double sr) { return PitchFamilyModule::latencyFor(sr) + 256; }
    // total latency reported to the host: aligned chains + master limiter look-ahead
    static int targetLatency(double sr) { return chainTarget(sr) + masterLookahead(sr); }
    int latency() const { return latency_; }

    void build(const PresetSpec& p, double sr, int maxBlock) {
        ScopedSpin g(lock_);
        maxBlock_ = maxBlock;
        latency_ = targetLatency(sr);
        chainLatency_ = chainTarget(sr);
        main_.build(p.chain, sr, maxBlock, chainLatency_);
        master_.prepare(sr, maxBlock);
        master_.configure({{"ceilingDb", -0.3f}, {"gainDb", 0.0f}, {"releaseMs", 80.0f}}, Macros());
        layers_.clear();
        for (auto& ls : p.layers) {
            auto l = std::make_unique<Layer>();
            l->enabled = ls.enabled; l->gain = dbToLin(ls.gainDb);
            l->panL = 1.0f - std::max(0.0f, ls.pan); l->panR = 1.0f - std::max(0.0f, -ls.pan);
            l->chain.build(ls.chain, sr, maxBlock, chainLatency_);
            layers_.push_back(std::move(l));
        }
        sL_.assign((size_t)maxBlock, 0); sR_ = sL_; iL_ = sL_; iR_ = sL_;
        dryL_.init(chainLatency_ + maxBlock + 8); dryR_.init(chainLatency_ + maxBlock + 8);
        inG_ = dbToLin(p.inputGainDb); outG_ = dbToLin(p.outputGainDb);
        main_.setMacros(macros_);
        for (auto& l : layers_) l->chain.setMacros(macros_);
    }
    void setMacros(const Macros& m) {
        ScopedSpin g(lock_);
        macros_ = m; main_.setMacros(m);
        for (auto& l : layers_) l->chain.setMacros(m);
    }
    // in-place parameter edit; layerIdx = -1 for the main chain
    void updateParams(int layerIdx, int specIdx, const ParamMap& p) {
        ScopedSpin g(lock_);
        if (layerIdx < 0) main_.updateParams(specIdx, p);
        else if (layerIdx < (int)layers_.size()) layers_[(size_t)layerIdx]->chain.updateParams(specIdx, p);
    }
    void setGains(float inDb, float outDb) { ScopedSpin g(lock_); inG_ = dbToLin(inDb); outG_ = dbToLin(outDb); }

    void process(float* L, float* R, int n, const HostInfo& h) {
        ScopedSpin g(lock_);
        if (n > maxBlock_) n = maxBlock_;
        const bool useLayers = !layers_.empty();
        for (int i = 0; i < n; ++i) {
            L[i] *= inG_; R[i] *= inG_;
            dryL_.push(L[i]); dryR_.push(R[i]);
            if (useLayers) { iL_[(size_t)i] = L[i]; iR_[(size_t)i] = R[i]; }
        }
        main_.process(L, R, n, h);
        for (auto& l : layers_) {
            if (!l->enabled) continue;
            std::copy(iL_.begin(), iL_.begin() + n, sL_.begin());
            std::copy(iR_.begin(), iR_.begin() + n, sR_.begin());
            l->chain.process(sL_.data(), sR_.data(), n, h);
            for (int i = 0; i < n; ++i) { L[i] += sL_[(size_t)i] * l->gain * l->panL; R[i] += sR_[(size_t)i] * l->gain * l->panR; }
        }
        const float mix = macros_.mix;
        // dry/wet: the dry line is read relative to the newest sample of the block
        for (int i = 0; i < n; ++i) {
            int back = chainLatency_ + (n - 1 - i);
            float dl = dryL_.readInt(back), dr = dryR_.readInt(back);
            L[i] = (dl * (1 - mix) + L[i] * mix) * outG_;
            R[i] = (dr * (1 - mix) + R[i] * mix) * outG_;
        }
        master_.process(L, R, n, h);
    }
};

}  // namespace ave
