#pragma once
#include <map>
#include <string>
#include <vector>

#include "../Engine/Types.h"

namespace ave {

constexpr int kSchemaVersion = 1;

struct ReferenceInfo {
    std::string file, note, kind;
    std::map<std::string, double> analysis;
};

struct ArtistProfile {
    int schemaVersion = kSchemaVersion;
    std::string id, name, description;
    bool factory = false;
    std::vector<ReferenceInfo> references;
    std::vector<std::string> categories = {"Main Vocal", "Verse", "Chorus", "Adlibs", "Doubles", "Background Vocals", "Experimental"};
    std::vector<PresetSpec> presets;

    PresetSpec* findPreset(const std::string& pid) {
        for (auto& p : presets) if (p.id == pid) return &p;
        return nullptr;
    }
};

}  // namespace ave
