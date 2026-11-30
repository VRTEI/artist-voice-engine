#pragma once
// ARTIST VOICE ENGINE - shared data types (pure C++20, no JUCE).
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace ave {

using ParamMap = std::map<std::string, float>;

struct ParamInfo {
    const char* name;
    float mn, mx, def;
    const char* unit;
};

// Global "macro" state (host-automatable knobs). All offsets are neutral at 0.
struct Macros {
    float tune = 1.0f;    // 0..1  pitch correction amount (multiplies strength)
    float bright = 0.0f;  // -1..1 high shelf / presence offset
    float comp = 0.0f;    // -1..1 compressor threshold offset (+ = more compression)
    float drive = 0.0f;   // -1..1 saturation / distortion drive offset
    float space = 0.0f;   // -1..1 reverb + delay amount (0 = preset)
    float width = 0.0f;   // -1..1 stereo width offset
    float mix = 1.0f;     // 0..1 global dry/wet
    int key = 0;          // 0..11 song key
    int scaleSel = 0;     // 0 = use preset's own, 1..6 = chromatic, major, minor, minor pent, major pent, harm. minor

    bool operator==(const Macros& o) const {
        return tune == o.tune && bright == o.bright && comp == o.comp && drive == o.drive && space == o.space
               && width == o.width && mix == o.mix && key == o.key && scaleSel == o.scaleSel;
    }
    bool operator!=(const Macros& o) const { return !(*this == o); }
};

struct ModuleSpec {
    std::string type;
    bool enabled = true;
    ParamMap params;
    std::string note;
};

struct LayerSpec {
    std::string name = "Layer";
    bool enabled = true;
    float gainDb = -6.0f;
    float pan = 0.0f;  // -1..1
    std::vector<ModuleSpec> chain;
};

struct PresetSpec {
    std::string id, name, category = "Main Vocal", description, confidence = "low";
    float inputGainDb = 0.0f, outputGainDb = 0.0f;
    std::vector<ModuleSpec> chain;
    std::vector<LayerSpec> layers;
};

inline const std::map<std::string, std::vector<ParamInfo>>& registry() {
    static const std::map<std::string, std::vector<ParamInfo>> r = {
        {"pitchCorrector",
         {{"key", 0, 11, 0, ""}, {"scale", 0, 5, 0, ""}, {"strength", 0, 1, 1, ""}, {"retuneMs", 0, 400, 0, "ms"},
          {"hysteresis", 0, 0.5f, 0.12f, "st"}}},
        {"pitchShifter", {{"semitones", -12, 12, 0, "st"}, {"cents", -100, 100, 0, "ct"}}},
        {"formantShifter", {{"semitones", -6, 6, 0, "st"}}},
        {"eq",
         {{"hpHz", 20, 400, 20, "Hz"}, {"lsHz", 40, 400, 120, "Hz"}, {"lsDb", -12, 12, 0, "dB"},
          {"p1Hz", 100, 800, 300, "Hz"}, {"p1Db", -12, 12, 0, "dB"}, {"p1Q", 0.3f, 6, 1, ""},
          {"p2Hz", 400, 3000, 1000, "Hz"}, {"p2Db", -12, 12, 0, "dB"}, {"p2Q", 0.3f, 6, 1, ""},
          {"p3Hz", 1500, 9000, 3500, "Hz"}, {"p3Db", -12, 12, 0, "dB"}, {"p3Q", 0.3f, 6, 1, ""},
          {"hsHz", 4000, 16000, 8000, "Hz"}, {"hsDb", -12, 12, 0, "dB"}, {"lpHz", 4000, 20000, 20000, "Hz"}}},
        {"compressor",
         {{"thresholdDb", -60, 0, -18, "dB"}, {"ratio", 1, 20, 3, ":1"}, {"attackMs", 0.1f, 100, 5, "ms"},
          {"releaseMs", 10, 1000, 80, "ms"}, {"kneeDb", 0, 24, 6, "dB"}, {"makeupDb", -12, 24, 0, "dB"},
          {"mix", 0, 1, 1, ""}}},
        {"deEsser",
         {{"freqHz", 3000, 10000, 6500, "Hz"}, {"thresholdDb", -50, 0, -26, "dB"}, {"ratio", 1, 10, 4, ":1"},
          {"rangeDb", 0, 24, 8, "dB"}, {"mix", 0, 1, 1, ""}}},
        {"saturation",
         {{"driveDb", 0, 30, 6, "dB"}, {"bias", -0.5f, 0.5f, 0, ""}, {"type", 0, 2, 0, ""},
          {"toneHz", 1000, 20000, 16000, "Hz"}, {"outDb", -12, 12, 0, "dB"}, {"mix", 0, 1, 1, ""}}},
        {"distortion",
         {{"driveDb", 0, 40, 12, "dB"}, {"shape", 0, 2, 0, ""}, {"crushBits", 0, 16, 0, "bit"},
          {"preHpHz", 20, 1000, 80, "Hz"}, {"postLpHz", 2000, 20000, 9000, "Hz"}, {"outDb", -12, 12, 0, "dB"},
          {"mix", 0, 1, 0.5f, ""}}},
        {"doubler",
         {{"delayMs", 5, 50, 18, "ms"}, {"depthMs", 0, 8, 2, "ms"}, {"rateHz", 0.1f, 5, 0.8f, "Hz"},
          {"levelDb", -24, 0, -8, "dB"}, {"spread", 0, 1, 1, ""}, {"mix", 0, 1, 1, ""}}},
        {"stereoWidth",
         {{"width", 0, 2, 1, ""}, {"midDb", -12, 12, 0, "dB"}, {"sideDb", -12, 12, 0, "dB"},
          {"bassMonoHz", 20, 500, 120, "Hz"}}},
        {"reverb",
         {{"preDelayMs", 0, 200, 15, "ms"}, {"decayS", 0.1f, 8, 1.4f, "s"}, {"damping", 0, 1, 0.5f, ""},
          {"lowCutHz", 20, 800, 150, "Hz"}, {"highCutHz", 2000, 20000, 9000, "Hz"}, {"width", 0, 1, 1, ""},
          {"mix", 0, 1, 0.15f, ""}}},
        {"delay",
         {{"syncDiv", 0, 6, 0, ""}, {"timeMs", 10, 1500, 250, "ms"}, {"feedback", 0, 0.95f, 0.3f, ""},
          {"pingPong", 0, 1, 0, ""}, {"hpHz", 20, 2000, 200, "Hz"}, {"lpHz", 1000, 20000, 6000, "Hz"},
          {"mix", 0, 1, 0.12f, ""}}},
        {"limiter", {{"ceilingDb", -12, 0, -0.8f, "dB"}, {"gainDb", -12, 18, 0, "dB"}, {"releaseMs", 10, 500, 60, "ms"}}},
    };
    return r;
}

inline const std::vector<std::string>& moduleTypes() {
    static const std::vector<std::string> t = {"pitchCorrector", "pitchShifter", "formantShifter", "eq",
                                               "compressor",     "deEsser",      "saturation",     "distortion",
                                               "doubler",        "stereoWidth",  "reverb",         "delay",
                                               "limiter"};
    return t;
}

inline const std::vector<ParamInfo>& paramInfo(const std::string& type) {
    static const std::vector<ParamInfo> none;
    auto it = registry().find(type);
    return it == registry().end() ? none : it->second;
}

inline bool isKnownType(const std::string& type) { return registry().count(type) > 0; }

inline float defaultParam(const std::string& type, const std::string& name) {
    for (auto& p : paramInfo(type))
        if (name == p.name) return p.def;
    return 0.0f;
}

// value from map, falling back to the registry default; clamped to the registry range.
inline float getParam(const ParamMap& m, const std::string& type, const char* name) {
    for (auto& p : paramInfo(type))
        if (std::string(name) == p.name) {
            auto it = m.find(name);
            float v = it == m.end() ? p.def : it->second;
            return std::min(std::max(v, p.mn), p.mx);
        }
    return 0.0f;
}

inline float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }
inline float linToDb(float x) { return 20.0f * std::log10(std::max(x, 1e-9f)); }

}  // namespace ave
