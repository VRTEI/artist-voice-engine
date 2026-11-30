#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <memory>

#include "../Engine/Rack.h"
#include "ProfileStore.h"

class AVEProcessor : public juce::AudioProcessor {
public:
    AVEProcessor();
    ~AVEProcessor() override = default;

    // ---- AudioProcessor
    const juce::String getName() const override { return "ARTIST VOICE ENGINE"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    void getStateInformation(juce::MemoryBlock& dest) override;
    void setStateInformation(const void* data, int size) override;

    juce::AudioProcessorValueTreeState apvts;

    // ---- library (message thread only)
    std::vector<ave::ArtistProfile>& profiles() { return profiles_; }
    ave::ArtistProfile* currentProfile();
    const std::string& artistId() const { return artistId_; }
    const std::string& presetId() const { return presetId_; }
    ave::PresetSpec& currentSpec() { return spec_; }
    bool specModified() const { return modified_; }
    juce::StringArray libraryWarnings;

    void reloadLibrary();
    void selectArtist(const std::string& id);
    void selectPreset(const std::string& id);
    void structureChanged();                                    // chain order / enabled / modules changed -> rebuild with cross-fade
    void setModuleParams(int layerIdx, int specIdx, const ave::ParamMap& p);  // in-place, no rebuild
    bool saveCurrentPreset();                                   // overwrite the selected preset in its profile
    bool addPresetFromCurrent(const std::string& name, const std::string& category);
    bool addArtist(ave::ArtistProfile p);                       // new profile (id made unique), saved + selected
    bool duplicateArtist(const std::string& newName);
    void clearGraveyard();

    // A/B
    int abSlot() const { return abSlot_; }
    void toggleAB();

    ave::ProfileStore& store() { return store_; }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    ave::Macros readMacros() const;
    float totalIn() const; float totalOut() const;
    void rebuild();
    void retire(std::shared_ptr<ave::Rack>&& r);

    ave::ProfileStore store_;
    std::vector<ave::ArtistProfile> profiles_;
    std::string artistId_, presetId_;
    ave::PresetSpec spec_;
    bool modified_ = false;

    double sr_ = 0; int block_ = 512;
    std::shared_ptr<ave::Rack> active_, fading_, pending_;
    std::array<std::shared_ptr<ave::Rack>, 4> grave_;
    ave::SpinLock swapLock_;
    std::vector<float> fadeL_, fadeR_;
    int xfadePos_ = 0, xfadeLen_ = 2048;
    ave::Macros lastMacros_; float lastIn_ = 1e9f, lastOut_ = 1e9f;

    struct Snapshot { std::string artist, preset; ave::PresetSpec spec; bool modified = false; std::array<float, 11> params{}; bool valid = false; };
    Snapshot slots_[2]; int abSlot_ = 0;
    Snapshot takeSnapshot() const;
    void applySnapshot(const Snapshot& s);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AVEProcessor)
};
