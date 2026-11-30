#include "PluginEditor.h"

#include <algorithm>

using namespace juce;

namespace {
const Colour kBg(0xFF0E1015), kCard(0xFF171B24), kLine(0xFF262C3A), kAccent(0xFF00E5FF), kText(0xFFE6EAF2), kDim(0xFF8A93A6);

bool isDiscrete(const std::string& n) { return n == "key" || n == "scale" || n == "type" || n == "shape" || n == "syncDiv" || n == "pingPong" || n == "crushBits"; }
}  // namespace

AVEEditor::AVEEditor(AVEProcessor& p) : AudioProcessorEditor(&p), proc_(p) {
    setLookAndFeel(&laf_);
    laf_.setColour(ComboBox::backgroundColourId, kCard); laf_.setColour(ComboBox::outlineColourId, kLine);
    laf_.setColour(ComboBox::textColourId, kText); laf_.setColour(PopupMenu::backgroundColourId, kCard);
    laf_.setColour(PopupMenu::textColourId, kText); laf_.setColour(PopupMenu::highlightedBackgroundColourId, kLine);
    laf_.setColour(TextButton::buttonColourId, kCard); laf_.setColour(TextButton::textColourOffId, kText);
    laf_.setColour(TextButton::buttonOnColourId, kAccent.darker(0.5f)); laf_.setColour(TextButton::textColourOnId, kText);
    laf_.setColour(Slider::rotarySliderFillColourId, kAccent); laf_.setColour(Slider::rotarySliderOutlineColourId, kLine);
    laf_.setColour(Slider::thumbColourId, kAccent); laf_.setColour(Slider::trackColourId, kAccent.darker(0.3f));
    laf_.setColour(Slider::backgroundColourId, kLine); laf_.setColour(Slider::textBoxTextColourId, kText);
    laf_.setColour(Slider::textBoxOutlineColourId, kLine); laf_.setColour(Label::textColourId, kText);
    laf_.setColour(TextEditor::backgroundColourId, kCard); laf_.setColour(TextEditor::textColourId, kText);
    laf_.setColour(TextEditor::outlineColourId, kLine); laf_.setColour(ListBox::backgroundColourId, kCard);
    laf_.setColour(ListBox::outlineColourId, kLine);

    titleLbl_.setText("ARTIST VOICE ENGINE", dontSendNotification);
    titleLbl_.setFont(Font(FontOptions(20.0f, Font::bold))); titleLbl_.setColour(Label::textColourId, kAccent);
    addAndMakeVisible(titleLbl_);
    for (auto* c : std::initializer_list<Component*>{&artistBox_, &presetBox_, &addArtistBtn_, &dupArtistBtn_, &addPresetBtn_, &saveBtn_,
                                                    &refBtn_, &abBtn_, &modeBtn_, &info_, &status_, &keyBox_, &scaleBox_, &keyLbl_, &scaleLbl_,
                                                    &inSl_, &outSl_, &inLbl_, &outLbl_})
        addAndMakeVisible(c);
    for (auto* c : std::initializer_list<Component*>{&moduleList_, &upBtn_, &downBtn_, &onOffBtn_, &addModBtn_, &delModBtn_, &addRefBtn_}) addChildComponent(c);

    static const char* ids[kMacros] = {"tune", "bright", "comp", "drive", "space", "width", "mix"};
    static const char* names[kMacros] = {"Tune", "Bright", "Compress", "Drive", "Space", "Width", "Mix"};
    for (int i = 0; i < kMacros; ++i) {
        macro_[i].setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
        macro_[i].setTextBoxStyle(Slider::TextBoxBelow, false, 70, 18);
        macroLbl_[i].setText(names[i], dontSendNotification); macroLbl_[i].setJustificationType(Justification::centred);
        addAndMakeVisible(macro_[i]); addAndMakeVisible(macroLbl_[i]);
        macroAtt_[(size_t)i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc_.apvts, ids[i], macro_[i]);
    }
    for (auto* s : {&inSl_, &outSl_}) { s->setSliderStyle(Slider::LinearHorizontal); s->setTextBoxStyle(Slider::TextBoxRight, false, 60, 18); }
    inAtt_ = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc_.apvts, "inGain", inSl_);
    outAtt_ = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(proc_.apvts, "outGain", outSl_);
    if (auto* cp = dynamic_cast<AudioParameterChoice*>(proc_.apvts.getParameter("key"))) keyBox_.addItemList(cp->choices, 1);
    if (auto* cp = dynamic_cast<AudioParameterChoice*>(proc_.apvts.getParameter("scale"))) scaleBox_.addItemList(cp->choices, 1);
    keyAtt_ = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.apvts, "key", keyBox_);
    scaleAtt_ = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(proc_.apvts, "scale", scaleBox_);

    info_.setMultiLine(true, true); info_.setReadOnly(true); info_.setScrollbarsShown(true); info_.setFont(Font(FontOptions(13.0f)));
    status_.setColour(Label::textColourId, kDim); status_.setFont(Font(FontOptions(12.0f)));
    moduleList_.setRowHeight(24);

    artistBox_.onChange = [this] {
        int i = artistBox_.getSelectedId() - 1;
        if (i >= 0 && i < (int)proc_.profiles().size()) { proc_.selectArtist(proc_.profiles()[(size_t)i].id); refreshAll(); }
    };
    presetBox_.onChange = [this] {
        int id = presetBox_.getSelectedId() - 1;
        auto* pr = proc_.currentProfile();
        if (pr && id >= 0 && id < (int)pr->presets.size()) { proc_.selectPreset(pr->presets[(size_t)id].id); showingRefs_ = false; refreshInfo(); refreshModuleList(); }
    };
    modeBtn_.onClick = [this] { advanced_ = !advanced_; showingRefs_ = false; updateMode(); };
    abBtn_.onClick = [this] { proc_.toggleAB(); refreshAll(); };
    saveBtn_.onClick = [this] { status_.setText(proc_.saveCurrentPreset() ? "Preset saved." : "Could not save preset.", dontSendNotification); };
    refBtn_.onClick = [this] { showingRefs_ = !showingRefs_; refreshInfo(); updateMode(); };
    addArtistBtn_.onClick = [this] { addArtistFlow(); };
    addRefBtn_.onClick = [this] { addReferencesFlow(); };
    dupArtistBtn_.onClick = [this] {
        askText("Duplicate artist", "Name of the copy:", "", [this](String n) {
            if (n.isNotEmpty()) { proc_.duplicateArtist(n.toStdString()); refreshAll(); }
        });
    };
    addPresetBtn_.onClick = [this] {
        askText("Add new preset", "Name (it copies the current chain; category can be typed after a slash, e.g. 'My Hook / Chorus'):", "", [this](String n) {
            if (n.isEmpty()) return;
            String cat = "Main Vocal";
            if (n.contains("/")) { cat = n.fromFirstOccurrenceOf("/", false, false).trim(); n = n.upToFirstOccurrenceOf("/", false, false).trim(); }
            if (cat.isEmpty()) cat = "Main Vocal";
            proc_.addPresetFromCurrent(n.toStdString(), cat.toStdString()); refreshAll();
        });
    };
    upBtn_.onClick = [this] {
        if (selected_ <= 0 || items_[(size_t)selected_].layer >= 0 || items_[(size_t)selected_ - 1].layer >= 0) return;
        std::swap(proc_.currentSpec().chain[(size_t)items_[(size_t)selected_].idx], proc_.currentSpec().chain[(size_t)items_[(size_t)selected_ - 1].idx]);
        int r = selected_ - 1; proc_.structureChanged(); refreshModuleList(); moduleList_.selectRow(r);
    };
    downBtn_.onClick = [this] {
        if (selected_ < 0 || selected_ + 1 >= (int)items_.size() || items_[(size_t)selected_].layer >= 0 || items_[(size_t)selected_ + 1].layer >= 0) return;
        std::swap(proc_.currentSpec().chain[(size_t)items_[(size_t)selected_].idx], proc_.currentSpec().chain[(size_t)items_[(size_t)selected_ + 1].idx]);
        int r = selected_ + 1; proc_.structureChanged(); refreshModuleList(); moduleList_.selectRow(r);
    };
    onOffBtn_.onClick = [this] {
        if (selected_ < 0) return;
        if (auto* s = specFor(items_[(size_t)selected_])) { s->enabled = !s->enabled; int r = selected_; proc_.structureChanged(); refreshModuleList(); moduleList_.selectRow(r); }
    };
    delModBtn_.onClick = [this] {
        if (selected_ < 0 || items_[(size_t)selected_].layer >= 0) return;
        auto& c = proc_.currentSpec().chain; c.erase(c.begin() + items_[(size_t)selected_].idx);
        proc_.structureChanged(); selected_ = -1; refreshModuleList(); selectModule(-1);
    };
    addModBtn_.onClick = [this] {
        PopupMenu m; int id = 1;
        for (auto& t : ave::moduleTypes()) m.addItem(id++, String(t));
        m.showMenuAsync(PopupMenu::Options().withTargetComponent(&addModBtn_), [this](int r) {
            if (r <= 0) return;
            ave::ModuleSpec s; s.type = ave::moduleTypes()[(size_t)r - 1];
            auto& c = proc_.currentSpec().chain;
            int at = selected_ >= 0 && items_[(size_t)selected_].layer < 0 ? items_[(size_t)selected_].idx + 1 : (int)c.size();
            c.insert(c.begin() + at, s); proc_.structureChanged(); refreshModuleList();
        });
    };

    setResizable(true, true); setResizeLimits(820, 520, 1400, 900); setSize(960, 600);
    refreshAll(); startTimerHz(2);
}

AVEEditor::~AVEEditor() { setLookAndFeel(nullptr); }

void AVEEditor::askText(const String& title, const String& msg, const String& def, std::function<void(String)> cb) {
    auto* w = new AlertWindow(title, msg, MessageBoxIconType::NoIcon);
    w->addTextEditor("t", def); w->addButton("OK", 1, KeyPress(KeyPress::returnKey)); w->addButton("Cancel", 0, KeyPress(KeyPress::escapeKey));
    w->enterModalState(true, ModalCallbackFunction::create([w, cb](int r) { if (r == 1) cb(w->getTextEditorContents("t")); }), true);
}

void AVEEditor::paint(Graphics& g) {
    g.fillAll(kBg);
    g.setColour(kCard); g.fillRoundedRectangle(getLocalBounds().reduced(8).withTrimmedTop(92).withTrimmedBottom(28).toFloat(), 8.0f);
    g.setColour(kLine); g.drawRoundedRectangle(getLocalBounds().reduced(8).withTrimmedTop(92).withTrimmedBottom(28).toFloat(), 8.0f, 1.0f);
}

void AVEEditor::resized() {
    auto r = getLocalBounds().reduced(12);
    auto top = r.removeFromTop(30);
    titleLbl_.setBounds(top.removeFromLeft(260));
    modeBtn_.setBounds(top.removeFromRight(90)); top.removeFromRight(6);
    abBtn_.setBounds(top.removeFromRight(70)); top.removeFromRight(6);
    refBtn_.setBounds(top.removeFromRight(140));
    r.removeFromTop(6);
    auto row = r.removeFromTop(28);
    artistBox_.setBounds(row.removeFromLeft(210)); row.removeFromLeft(6);
    dupArtistBtn_.setBounds(row.removeFromLeft(80)); row.removeFromLeft(6);
    addArtistBtn_.setBounds(row.removeFromLeft(120)); row.removeFromLeft(18);
    presetBox_.setBounds(row.removeFromLeft(250)); row.removeFromLeft(6);
    addPresetBtn_.setBounds(row.removeFromLeft(120)); row.removeFromLeft(6);
    saveBtn_.setBounds(row.removeFromLeft(100));
    r.removeFromTop(16);
    status_.setBounds(r.removeFromBottom(22));
    auto body = r.reduced(8);
    auto right = body.removeFromRight(350);
    body.removeFromRight(8);
    // left side: info (simple) or module list + params (advanced)
    info_.setBounds(showingRefs_ ? body.withTrimmedTop(30) : body);
    auto lb = body;
    auto btns = lb.removeFromTop(26);
    for (auto* b : {&upBtn_, &downBtn_, &onOffBtn_, &addModBtn_, &delModBtn_}) { b->setBounds(btns.removeFromLeft(74)); btns.removeFromLeft(4); }
    addRefBtn_.setBounds(body.getX(), body.getY(), 120, 26);
    lb.removeFromTop(4);
    moduleList_.setBounds(lb.removeFromLeft(210)); lb.removeFromLeft(8);
    int y = lb.getY();
    for (int i = 0; i < paramSliders_.size(); ++i) {
        int col = i % 1; (void)col;
        paramLabels_[i]->setBounds(lb.getX(), y, 90, 22);
        paramSliders_[i]->setBounds(lb.getX() + 92, y, lb.getWidth() - 92, 22);
        y += 24;
    }
    // right side: macros
    auto keyRow = right.removeFromTop(26);
    keyLbl_.setBounds(keyRow.removeFromLeft(34)); keyBox_.setBounds(keyRow.removeFromLeft(70)); keyRow.removeFromLeft(10);
    scaleLbl_.setBounds(keyRow.removeFromLeft(44)); scaleBox_.setBounds(keyRow);
    right.removeFromTop(10);
    const int cw = right.getWidth() / 4, ch = 118;
    for (int i = 0; i < kMacros; ++i) {
        int cx = right.getX() + (i % 4) * cw, cy = right.getY() + (i / 4) * (ch + 6);
        macroLbl_[i].setBounds(cx, cy, cw, 18); macro_[i].setBounds(cx, cy + 18, cw, ch - 18);
    }
    int gy = right.getY() + 2 * (ch + 6) + 6;
    inLbl_.setBounds(right.getX(), gy, 80, 22); inSl_.setBounds(right.getX() + 80, gy, right.getWidth() - 80, 22);
    outLbl_.setBounds(right.getX(), gy + 26, 80, 22); outSl_.setBounds(right.getX() + 80, gy + 26, right.getWidth() - 80, 22);
}

void AVEEditor::updateMode() {
    modeBtn_.setButtonText(advanced_ ? "Advanced" : "Simple");
    const bool adv = advanced_ && !showingRefs_;
    for (auto* c : std::initializer_list<Component*>{&moduleList_, &upBtn_, &downBtn_, &onOffBtn_, &addModBtn_, &delModBtn_}) c->setVisible(adv);
    for (auto* s : paramSliders_) s->setVisible(adv);
    for (auto* l : paramLabels_) l->setVisible(adv);
    addRefBtn_.setVisible(showingRefs_);
    info_.setVisible(!adv);
    refreshInfo(); resized(); repaint();
}

void AVEEditor::refreshAll() {
    refreshArtists(); refreshPresets(); refreshInfo(); refreshModuleList(); updateMode();
}

void AVEEditor::refreshArtists() {
    artistBox_.clear(dontSendNotification);
    int sel = 0, i = 1;
    for (auto& p : proc_.profiles()) { artistBox_.addItem(String(p.name), i); if (p.id == proc_.artistId()) sel = i; ++i; }
    artistBox_.setSelectedId(sel, dontSendNotification);
}

void AVEEditor::refreshPresets() {
    presetBox_.clear(dontSendNotification);
    auto* pr = proc_.currentProfile();
    if (!pr) return;
    int selId = 0;
    std::vector<std::string> cats = pr->categories;
    for (auto& ps : pr->presets) if (std::find(cats.begin(), cats.end(), ps.category) == cats.end()) cats.push_back(ps.category);
    for (auto& c : cats) {
        bool any = false;
        for (size_t i = 0; i < pr->presets.size(); ++i) {
            if (pr->presets[i].category != c) continue;
            if (!any) { presetBox_.addSectionHeading(String(c)); any = true; }
            presetBox_.addItem(String(pr->presets[i].name), (int)i + 1);
            if (pr->presets[i].id == proc_.presetId()) selId = (int)i + 1;
        }
    }
    presetBox_.setSelectedId(selId, dontSendNotification);
}

void AVEEditor::refreshInfo() {
    auto* pr = proc_.currentProfile();
    String t;
    if (!pr) { info_.setText("No artist profiles found.", false); return; }
    if (showingRefs_) {
        t << String(pr->name) << " - reference profiles\n\n" << String(pr->description) << "\n\n";
        if (pr->references.empty()) t << "No references yet. Use 'Add Reference' to analyse audio.\n";
        for (auto& r : pr->references) {
            t << "* " << String(r.file) << " [" << String(r.kind) << "]\n  " << String(r.note) << "\n";
            auto g = [&](const char* k) { auto it = r.analysis.find(k); return it == r.analysis.end() ? 0.0 : it->second; };
            t << String::formatted("  crest %.1f dB, centroid %d Hz, low end <150 Hz %.0f%%, vocal-band L/R corr %.2f, sibilance p95 %.2f, tempo ~%.0f BPM\n\n",
                                   g("crestDb"), (int)g("centroidHz"), g("low150Pct"), g("vocalCorr"), g("sibP95"), g("tempoBpm") > 0 ? g("tempoBpm") : g("tempoBpmApprox"));
        }
        t << "Note: analysis cannot identify the exact plugins or settings used; chains are plausible starting points to be judged by ear.";
    } else {
        auto& sp = proc_.currentSpec();
        t << String(pr->name) << "  /  " << String(sp.name) << "  [" << String(sp.category) << ", confidence: " << String(sp.confidence) << "]"
          << (proc_.specModified() ? "  (edited, not saved)" : "") << "\n\n" << String(sp.description) << "\n\nSignal chain:\n";
        int i = 1;
        for (auto& m : sp.chain) t << String(i++) << ". " << (m.enabled ? "" : "(off) ") << String(m.type) << (m.note.empty() ? "" : "  -  " + String(m.note)) << "\n";
        for (auto& l : sp.layers) {
            t << "\nLayer '" << String(l.name) << "' " << (l.enabled ? "(on)" : "(off)") << String::formatted(", %.1f dB:\n", l.gainDb);
            for (auto& m : l.chain) t << "   - " << (m.enabled ? "" : "(off) ") << String(m.type) << "\n";
        }
        t << "\nKey/Scale: pick the song key above for the autotune (Preset = use the preset's own setting).";
    }
    info_.setText(t, false);
}

ave::ModuleSpec* AVEEditor::specFor(const Item& it) {
    auto& sp = proc_.currentSpec();
    auto& chain = it.layer < 0 ? sp.chain : sp.layers[(size_t)it.layer].chain;
    return it.idx >= 0 && it.idx < (int)chain.size() ? &chain[(size_t)it.idx] : nullptr;
}

void AVEEditor::refreshModuleList() {
    items_.clear();
    auto& sp = proc_.currentSpec();
    for (size_t i = 0; i < sp.chain.size(); ++i) items_.push_back({-1, (int)i});
    for (size_t l = 0; l < sp.layers.size(); ++l)
        for (size_t i = 0; i < sp.layers[l].chain.size(); ++i) items_.push_back({(int)l, (int)i});
    moduleList_.updateContent(); moduleList_.repaint();
    if (selected_ >= (int)items_.size()) selected_ = -1;
    selectModule(selected_);
}

void AVEEditor::paintListBoxItem(int row, Graphics& g, int w, int h, bool selected) {
    if (row < 0 || row >= (int)items_.size()) return;
    if (selected) g.fillAll(kLine);
    auto* s = specFor(items_[(size_t)row]);
    if (!s) return;
    String label = (items_[(size_t)row].layer < 0 ? "" : "L" + String(items_[(size_t)row].layer + 1) + ": ") + String(s->type);
    g.setColour(s->enabled ? kText : kDim);
    g.drawText(String(s->enabled ? "● " : "○ ") + label, 8, 0, w - 8, h, Justification::centredLeft);
}

void AVEEditor::selectModule(int row) {
    selected_ = row;
    paramSliders_.clear(); paramLabels_.clear();
    if (row >= 0 && row < (int)items_.size()) {
        auto it = items_[(size_t)row];
        if (auto* s = specFor(it)) {
            for (auto& pi : ave::paramInfo(s->type)) {
                auto* lab = paramLabels_.add(new Label({}, String(pi.name)));
                auto* sl = paramSliders_.add(new Slider(Slider::LinearHorizontal, Slider::TextBoxRight));
                sl->setTextBoxStyle(Slider::TextBoxRight, false, 62, 18);
                sl->setRange(pi.mn, pi.mx, isDiscrete(pi.name) ? 1.0 : 0.0);
                sl->setTextValueSuffix(String(" ") + pi.unit);
                sl->setValue(ave::getParam(s->params, s->type, pi.name), dontSendNotification);
                std::string pname = pi.name;
                sl->onValueChange = [this, it, sl, pname] {
                    if (auto* sp = specFor(it)) { auto p = sp->params; p[pname] = (float)sl->getValue(); proc_.setModuleParams(it.layer, it.idx, p); }
                };
                addChildComponent(lab); addChildComponent(sl);
            }
        }
    }
    updateMode();
}

void AVEEditor::timerCallback() {
    proc_.clearGraveyard();
    saveBtn_.setButtonText(proc_.specModified() ? "Save Preset *" : "Save Preset");
    abBtn_.setButtonText(proc_.abSlot() == 0 ? "A / b" : "a / B");
}

// ---------------------------------------------------------------------------- references & new artists
static bool readAudio(const File& f, std::vector<float>& L, std::vector<float>& R, double& sr) {
    AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> rd(fm.createReaderFor(f));
    if (!rd) return false;
    sr = rd->sampleRate;
    int len = (int)std::min<int64>(rd->lengthInSamples, (int64)(sr * 90.0));
    if (len < 16384) return false;
    AudioBuffer<float> b(2, len);
    rd->read(&b, 0, len, 0, true, true);
    if (rd->numChannels == 1) b.copyFrom(1, 0, b, 0, 0, len);
    L.assign(b.getReadPointer(0), b.getReadPointer(0) + len);
    R.assign(b.getReadPointer(1), b.getReadPointer(1) + len);
    return true;
}

void AVEEditor::analyzeFiles(const Array<File>& files, std::function<void(std::vector<ave::ReferenceMetrics>)> done) {
    status_.setText("Analysing " + String(files.size()) + " file(s)...", dontSendNotification);
    Component::SafePointer<AVEEditor> safe(this);
    Array<File> copy = files;
    Thread::launch([safe, copy, done] {
        std::vector<ave::ReferenceMetrics> out;
        for (auto& f : copy) {
            std::vector<float> L, R; double sr = 44100;
            if (readAudio(f, L, R, sr)) out.push_back(ave::analyzeReference(f.getFileName().toStdString(), L, R, sr));
        }
        MessageManager::callAsync([safe, out, done] { if (safe != nullptr) done(out); });
    });
}

static ave::ReferenceInfo toRefInfo(const ave::ReferenceMetrics& m) {
    ave::ReferenceInfo r; r.file = m.name; r.kind = ave::kindName(m.kind); r.analysis = ave::toMap(m);
    r.note = std::string("Analysed in plugin; ") + ave::kindName(m.kind) + (m.kind == ave::SourceKind::Mix ? " (vocal measurements are approximate)" : "");
    return r;
}

static std::string stem(const std::string& f) { return String(f).upToLastOccurrenceOf(".", false, false).toStdString(); }

void AVEEditor::addArtistFlow() {
    askText("Add new artist", "Artist name:", "", [this](String name) {
        if (name.isEmpty()) return;
        askText("Add new artist", "Describe the desired sound (optional):", "", [this, name](String desc) {
            chooser_ = std::make_unique<FileChooser>("Select reference audio (several allowed)", File(), "*.wav;*.mp3;*.flac;*.aiff;*.aif;*.ogg");
            chooser_->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                [this, name, desc](const FileChooser& fc) {
                    auto files = fc.getResults();
                    auto build = [this, name, desc](std::vector<ave::ReferenceMetrics> ms) {
                        ave::ArtistProfile p; p.name = name.toStdString(); p.id = p.name; p.description = desc.toStdString();
                        for (auto& m : ms) {
                            p.references.push_back(toRefInfo(m));
                            auto ps = ave::suggestPreset(m, stem(m.name));
                            ps.id = stem(m.name); p.presets.push_back(ps);
                        }
                        if (!p.presets.empty()) { auto c = p.presets.front(); c.name = "CUSTOM"; c.id = "custom"; c.description = "Editable copy of the first suggestion."; p.presets.push_back(c); }
                        else { ave::PresetSpec c; c.name = "CUSTOM"; c.id = "custom"; p.presets.push_back(c); }
                        proc_.addArtist(p); showingRefs_ = true; refreshAll();
                        status_.setText("Artist created from the analysis. Suggested chains are starting points: check by ear, edit in Advanced, then Save.", dontSendNotification);
                    };
                    if (files.isEmpty()) build(std::vector<ave::ReferenceMetrics>{}); else analyzeFiles(files, build);
                });
        });
    });
}

void AVEEditor::addReferencesFlow() {
    chooser_ = std::make_unique<FileChooser>("Select reference audio", File(), "*.wav;*.mp3;*.flac;*.aiff;*.aif;*.ogg");
    chooser_->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
        [this](const FileChooser& fc) {
            auto files = fc.getResults();
            if (files.isEmpty()) return;
            analyzeFiles(files, [this](std::vector<ave::ReferenceMetrics> ms) {
                auto* pr = proc_.currentProfile();
                if (!pr) return;
                for (auto& m : ms) {
                    pr->references.push_back(toRefInfo(m));
                    auto ps = ave::suggestPreset(m, stem(m.name));
                    std::string base = ps.name, id = base; int k = 2;
                    while (pr->findPreset(id)) id = base + "-" + std::to_string(k++);
                    ps.id = id; pr->presets.push_back(ps);
                }
                proc_.store().save(*pr);
                refreshPresets(); refreshInfo();
                status_.setText("References added; a suggested preset was created for each (check by ear).", dontSendNotification);
            });
        });
}
