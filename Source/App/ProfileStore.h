#pragma once
#include <juce_core/juce_core.h>

#include "ProfileTypes.h"

namespace ave {

// JSON (de)serialisation with schema versioning + migration.
juce::var profileToVar(const ArtistProfile& p);
bool profileFromVar(juce::var root, ArtistProfile& out, juce::String& error);  // migrates old schema versions
juce::var presetToVar(const PresetSpec& p);
bool presetFromVar(const juce::var& v, PresetSpec& out);
juce::String slugify(const juce::String& s);

class ProfileStore {
public:
    ProfileStore();
    juce::File folder() const { return dir_; }
    // writes factory profiles (embedded) on first run; never overwrites existing files
    void installFactory();
    std::vector<ArtistProfile> loadAll(juce::StringArray* warnings = nullptr) const;
    bool save(const ArtistProfile& p) const;
    std::string uniqueId(const std::string& wanted, const std::vector<ArtistProfile>& existing) const;
private:
    juce::File dir_;
};

}  // namespace ave
