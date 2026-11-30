#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include <memory>

#include "../Analysis/ReferenceAnalyzer.h"
#include "PluginProcessor.h"

class AVEEditor : public juce::AudioProcessorEditor, private juce::Timer, private juce::ListBoxModel {
public:
    explicit AVEEditor(AVEProcessor&);
    ~AVEEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct Item { int layer; int idx; };

    // ListBoxModel
    int getNumRows() override { return (int)items_.size(); }
    void paintListBoxItem(int row, juce::Graphics&, int w, int h, bool selected) override;
    void selectedRowsChanged(int row) override { selectModule(row); }

    void timerCallback() override;
    void refreshAll();
    void refreshArtists();
    void refreshPresets();
    void refreshInfo();
    void refreshModuleList();
    void selectModule(int row);
    void updateMode();
    ave::ModuleSpec* specFor(const Item& it);
    void showReferences();
    void addArtistFlow();
    void addReferencesFlow();
    void analyzeFiles(const juce::Array<juce::File>& files, std::function<void(std::vector<ave::ReferenceMetrics>)> done);
    void askText(const juce::String& title, const juce::String& msg, const juce::String& def, std::function<void(juce::String)> cb);

    AVEProcessor& proc_;
    juce::LookAndFeel_V4 laf_;
    juce::ComboBox artistBox_, presetBox_, keyBox_, scaleBox_;
    juce::TextButton addArtistBtn_{"Add New Artist"}, dupArtistBtn_{"Duplicate"}, addPresetBtn_{"Add New Preset"}, saveBtn_{"Save Preset"},
        refBtn_{"Reference Profiles"}, abBtn_{"A / B"}, modeBtn_{"Simple"};
    juce::TextButton upBtn_{"Up"}, downBtn_{"Down"}, onOffBtn_{"On/Off"}, addModBtn_{"+ Module"}, delModBtn_{"Remove"}, addRefBtn_{"Add Reference"};

    static constexpr int kMacros = 7;
    juce::Slider macro_[kMacros], inSl_, outSl_;
    juce::Label macroLbl_[kMacros], inLbl_{{}, "Input dB"}, outLbl_{{}, "Output dB"}, keyLbl_{{}, "Key"}, scaleLbl_{{}, "Scale"}, titleLbl_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> macroAtt_[kMacros], inAtt_, outAtt_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAtt_, scaleAtt_;

    juce::TextEditor info_;
    juce::ListBox moduleList_{"modules", this};
    std::vector<Item> items_;
    juce::OwnedArray<juce::Slider> paramSliders_;
    juce::OwnedArray<juce::Label> paramLabels_;
    int selected_ = -1;
    bool advanced_ = false, showingRefs_ = false;
    std::vector<int> presetIndexById_;
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::Label status_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AVEEditor)
};
