#include "PluginProcessor.h"

#include <algorithm>

#include "PluginEditor.h"

using namespace juce;

static const char* kParamIds[11] = {"tune", "bright", "comp", "drive", "space", "width", "mix", "inGain", "outGain", "key", "scale"};

AudioProcessorValueTreeState::ParameterLayout AVEProcessor::createLayout() {
    AudioProcessorValueTreeState::ParameterLayout l;
    auto f = [&](const char* id, const char* name, float lo, float hi, float def) {
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, NormalisableRange<float>(lo, hi, 0.001f), def));
    };
    f("tune", "Tune", 0.0f, 1.0f, 1.0f);
    f("bright", "Bright", -1.0f, 1.0f, 0.0f);
    f("comp", "Compress", -1.0f, 1.0f, 0.0f);
    f("drive", "Drive", -1.0f, 1.0f, 0.0f);
    f("space", "Space", -1.0f, 1.0f, 0.0f);
    f("width", "Width", -1.0f, 1.0f, 0.0f);
    f("mix", "Mix", 0.0f, 1.0f, 1.0f);
    f("inGain", "Input", -24.0f, 24.0f, 0.0f);
    f("outGain", "Output", -24.0f, 24.0f, 0.0f);
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"key", 1}, "Key",
          StringArray{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}, 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID{"scale", 1}, "Scale",
          StringArray{"Preset", "Chromatic", "Major", "Minor", "Minor Pent.", "Major Pent.", "Harm. Minor"}, 0));
    return l;
}

AVEProcessor::AVEProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", AudioChannelSet::stereo(), true).withOutput("Output", AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "STATE", createLayout()) {
    store_.installFactory();
    reloadLibrary();
    if (!profiles_.empty()) selectArtist(artistId_.empty() ? profiles_.front().id : artistId_);
}

bool AVEProcessor::isBusesLayoutSupported(const BusesLayout& l) const {
    return l.getMainOutputChannelSet() == AudioChannelSet::stereo() && l.getMainInputChannelSet() == AudioChannelSet::stereo();
}

ave::Macros AVEProcessor::readMacros() const {
    auto v = [&](const char* id) { return apvts.getRawParameterValue(id)->load(); };
    ave::Macros m;
    m.tune = v("tune"); m.bright = v("bright"); m.comp = v("comp"); m.drive = v("drive"); m.space = v("space");
    m.width = v("width"); m.mix = v("mix"); m.key = (int)std::lround(v("key")); m.scaleSel = (int)std::lround(v("scale"));
    return m;
}
float AVEProcessor::totalIn() const { return spec_.inputGainDb + apvts.getRawParameterValue("inGain")->load(); }
float AVEProcessor::totalOut() const { return spec_.outputGainDb + apvts.getRawParameterValue("outGain")->load(); }

void AVEProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    sr_ = sampleRate; block_ = std::max(samplesPerBlock, 64);
    fadeL_.assign((size_t)block_, 0.0f); fadeR_.assign((size_t)block_, 0.0f);
    setLatencySamples(ave::Rack::targetLatency(sampleRate));
    rebuild();
}

void AVEProcessor::retire(std::shared_ptr<ave::Rack>&& r) {
    for (auto& g : grave_) if (!g) { g = std::move(r); return; }
}
void AVEProcessor::clearGraveyard() {
    std::array<std::shared_ptr<ave::Rack>, 4> tmp;
    {
        ave::ScopedSpin g(swapLock_);
        for (size_t i = 0; i < grave_.size(); ++i) tmp[i] = std::move(grave_[i]);
    }
    // tmp (and the old racks) are destroyed here, outside the lock
}

void AVEProcessor::rebuild() {
    if (sr_ <= 0) return;
    auto r = std::make_shared<ave::Rack>();
    r->build(spec_, sr_, block_);
    r->setMacros(readMacros());
    r->setGains(totalIn(), totalOut());
    ave::ScopedSpin g(swapLock_);
    if (!active_) { active_ = r; return; }
    if (pending_) retire(std::move(pending_));
    pending_ = r;
}

void AVEProcessor::processBlock(AudioBuffer<float>& buffer, MidiBuffer&) {
    ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (buffer.getNumChannels() < 2) return;
    {
        ave::ScopedSpin g(swapLock_);
        if (pending_) {
            if (fading_) retire(std::move(fading_));
            fading_ = std::move(active_); active_ = std::move(pending_); pending_.reset(); xfadePos_ = 0;
        }
    }
    if (!active_) return;

    const ave::Macros mc = readMacros();
    const float tin = totalIn(), tout = totalOut();
    if (mc != lastMacros_) { active_->setMacros(mc); if (fading_) fading_->setMacros(mc); lastMacros_ = mc; }
    if (tin != lastIn_ || tout != lastOut_) { active_->setGains(tin, tout); if (fading_) fading_->setGains(tin, tout); lastIn_ = tin; lastOut_ = tout; }

    ave::HostInfo host;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto bpm = pos->getBpm()) host.bpm = *bpm;

    float* L = buffer.getWritePointer(0);
    float* R = buffer.getWritePointer(1);
    for (int pos = 0; pos < n; pos += block_) {
        const int m = std::min(block_, n - pos);
        if (fading_) {
            std::copy(L + pos, L + pos + m, fadeL_.begin()); std::copy(R + pos, R + pos + m, fadeR_.begin());
            fading_->process(fadeL_.data(), fadeR_.data(), m, host);
        }
        active_->process(L + pos, R + pos, m, host);
        if (fading_) {
            for (int i = 0; i < m; ++i) {
                float t = std::min(1.0f, (float)(xfadePos_ + i) / (float)xfadeLen_);
                L[pos + i] = L[pos + i] * t + fadeL_[(size_t)i] * (1.0f - t);
                R[pos + i] = R[pos + i] * t + fadeR_[(size_t)i] * (1.0f - t);
            }
            xfadePos_ += m;
            if (xfadePos_ >= xfadeLen_) { ave::ScopedSpin g(swapLock_); retire(std::move(fading_)); fading_.reset(); }
        }
    }
}

AudioProcessorEditor* AVEProcessor::createEditor() { return new AVEEditor(*this); }

// ------------------------------------------------------------------------------------ library
ave::ArtistProfile* AVEProcessor::currentProfile() {
    for (auto& p : profiles_) if (p.id == artistId_) return &p;
    return nullptr;
}

void AVEProcessor::reloadLibrary() {
    libraryWarnings.clear();
    profiles_ = store_.loadAll(&libraryWarnings);
    if (!currentProfile() && !profiles_.empty()) { artistId_ = profiles_.front().id; presetId_.clear(); }
}

void AVEProcessor::selectArtist(const std::string& id) {
    artistId_ = id;
    auto* p = currentProfile();
    if (!p) return;
    if (p->presets.empty()) { spec_ = ave::PresetSpec(); presetId_.clear(); modified_ = false; rebuild(); return; }
    selectPreset(p->presets.front().id);
}

void AVEProcessor::selectPreset(const std::string& id) {
    auto* p = currentProfile();
    if (!p) return;
    auto* ps = p->findPreset(id);
    if (!ps) return;
    presetId_ = id; spec_ = *ps; modified_ = false;
    rebuild();
}

void AVEProcessor::structureChanged() { modified_ = true; rebuild(); }

void AVEProcessor::setModuleParams(int layerIdx, int specIdx, const ave::ParamMap& p) {
    auto& chain = layerIdx < 0 ? spec_.chain : spec_.layers[(size_t)layerIdx].chain;
    if (specIdx < 0 || specIdx >= (int)chain.size()) return;
    chain[(size_t)specIdx].params = p; modified_ = true;
    std::shared_ptr<ave::Rack> a, b;
    { ave::ScopedSpin g(swapLock_); a = active_; b = pending_; }
    if (a) a->updateParams(layerIdx, specIdx, p);
    if (b) b->updateParams(layerIdx, specIdx, p);
}

bool AVEProcessor::saveCurrentPreset() {
    auto* p = currentProfile();
    if (!p) return false;
    auto* ps = p->findPreset(presetId_);
    if (!ps) return false;
    std::string keepId = ps->id; *ps = spec_; ps->id = keepId;
    modified_ = false;
    return store_.save(*p);
}

bool AVEProcessor::addPresetFromCurrent(const std::string& name, const std::string& category) {
    auto* p = currentProfile();
    if (!p) return false;
    ave::PresetSpec ns = spec_; ns.name = name; ns.category = category;
    std::string base = ave::slugify(String(name)).toStdString(), id = base; int k = 2;
    while (p->findPreset(id)) id = base + "-" + std::to_string(k++);
    ns.id = id; p->presets.push_back(ns);
    if (std::find(p->categories.begin(), p->categories.end(), category) == p->categories.end()) p->categories.push_back(category);
    bool ok = store_.save(*p);
    selectPreset(id);
    return ok;
}

bool AVEProcessor::addArtist(ave::ArtistProfile p) {
    p.id = store_.uniqueId(p.id.empty() ? p.name : p.id, profiles_); p.factory = false;
    bool ok = store_.save(p);
    reloadLibrary();
    selectArtist(p.id);
    return ok;
}

bool AVEProcessor::duplicateArtist(const std::string& newName) {
    auto* cur = currentProfile();
    if (!cur) return false;
    ave::ArtistProfile c = *cur; c.name = newName; c.id = newName; c.factory = false;
    return addArtist(c);
}

// ------------------------------------------------------------------------------------ A/B
AVEProcessor::Snapshot AVEProcessor::takeSnapshot() const {
    Snapshot s; s.artist = artistId_; s.preset = presetId_; s.spec = spec_; s.modified = modified_; s.valid = true;
    for (size_t i = 0; i < 11; ++i) s.params[i] = apvts.getParameter(kParamIds[i])->getValue();
    return s;
}
void AVEProcessor::applySnapshot(const Snapshot& s) {
    artistId_ = s.artist; presetId_ = s.preset; spec_ = s.spec; modified_ = s.modified;
    for (size_t i = 0; i < 11; ++i) apvts.getParameter(kParamIds[i])->setValueNotifyingHost(s.params[i]);
    rebuild();
}
void AVEProcessor::toggleAB() {
    slots_[abSlot_] = takeSnapshot();
    int other = 1 - abSlot_;
    if (!slots_[other].valid) slots_[other] = slots_[abSlot_];
    abSlot_ = other;
    applySnapshot(slots_[abSlot_]);
}

// ------------------------------------------------------------------------------------ state
void AVEProcessor::getStateInformation(MemoryBlock& dest) {
    auto state = apvts.copyState();
    state.setProperty("artist", String(artistId_), nullptr);
    state.setProperty("preset", String(presetId_), nullptr);
    state.setProperty("edits", JSON::toString(ave::presetToVar(spec_), true), nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary(*xml, dest);
}

void AVEProcessor::setStateInformation(const void* data, int size) {
    auto xml = getXmlFromBinary(data, size);
    if (!xml || !xml->hasTagName(apvts.state.getType())) return;
    auto vt = ValueTree::fromXml(*xml);
    apvts.replaceState(vt);
    String a = vt.getProperty("artist").toString(), p = vt.getProperty("preset").toString();
    if (a.isNotEmpty() && std::any_of(profiles_.begin(), profiles_.end(), [&](auto& x) { return x.id == a.toStdString(); })) {
        artistId_ = a.toStdString();
        selectPreset(p.toStdString());
        String edits = vt.getProperty("edits").toString();
        if (edits.isNotEmpty()) {
            ave::PresetSpec ps;
            if (ave::presetFromVar(JSON::parse(edits), ps)) { spec_ = ps; modified_ = true; rebuild(); }
        }
    }
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AVEProcessor(); }
