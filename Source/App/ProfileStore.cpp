#include "ProfileStore.h"

#include <algorithm>

#include "BinaryData.h"

namespace ave {

static juce::var paramsToVar(const ParamMap& m) {
    auto* o = new juce::DynamicObject();
    for (auto& kv : m) o->setProperty(juce::Identifier(kv.first.c_str()), (double)kv.second);
    return juce::var(o);
}

static void paramsFromVar(const juce::var& v, ParamMap& m) {
    m.clear();
    if (auto* o = v.getDynamicObject())
        for (auto& nv : o->getProperties()) m[nv.name.toString().toStdString()] = (float)(double)nv.value;
}

static juce::var chainToVar(const std::vector<ModuleSpec>& c) {
    juce::Array<juce::var> a;
    for (auto& s : c) {
        auto* o = new juce::DynamicObject();
        o->setProperty("type", juce::String(s.type)); o->setProperty("enabled", s.enabled);
        if (!s.note.empty()) o->setProperty("note", juce::String(s.note));
        o->setProperty("params", paramsToVar(s.params));
        a.add(juce::var(o));
    }
    return juce::var(a);
}

static void chainFromVar(const juce::var& v, std::vector<ModuleSpec>& c) {
    c.clear();
    if (auto* a = v.getArray())
        for (auto& e : *a) {
            ModuleSpec s; s.type = e.getProperty("type", "").toString().toStdString();
            if (!isKnownType(s.type)) continue;  // unknown module types are skipped (forward compatibility)
            s.enabled = (bool)e.getProperty("enabled", true);
            s.note = e.getProperty("note", "").toString().toStdString();
            paramsFromVar(e.getProperty("params", juce::var()), s.params);
            c.push_back(std::move(s));
        }
}

juce::var presetToVar(const PresetSpec& p) {
    auto* o = new juce::DynamicObject();
    o->setProperty("id", juce::String(p.id)); o->setProperty("name", juce::String(p.name));
    o->setProperty("category", juce::String(p.category)); o->setProperty("description", juce::String(p.description));
    o->setProperty("confidence", juce::String(p.confidence));
    o->setProperty("inputGainDb", (double)p.inputGainDb); o->setProperty("outputGainDb", (double)p.outputGainDb);
    o->setProperty("chain", chainToVar(p.chain));
    juce::Array<juce::var> ls;
    for (auto& l : p.layers) {
        auto* lo = new juce::DynamicObject();
        lo->setProperty("name", juce::String(l.name)); lo->setProperty("enabled", l.enabled);
        lo->setProperty("gainDb", (double)l.gainDb); lo->setProperty("pan", (double)l.pan);
        lo->setProperty("chain", chainToVar(l.chain)); ls.add(juce::var(lo));
    }
    o->setProperty("layers", juce::var(ls));
    return juce::var(o);
}

bool presetFromVar(const juce::var& v, PresetSpec& p) {
    if (!v.isObject()) return false;
    p = PresetSpec();
    p.name = v.getProperty("name", "Preset").toString().toStdString();
    p.id = v.getProperty("id", juce::String(p.name)).toString().toStdString();
    p.category = v.getProperty("category", "Main Vocal").toString().toStdString();
    p.description = v.getProperty("description", "").toString().toStdString();
    p.confidence = v.getProperty("confidence", "low").toString().toStdString();
    p.inputGainDb = (float)(double)v.getProperty("inputGainDb", 0.0);
    p.outputGainDb = (float)(double)v.getProperty("outputGainDb", 0.0);
    chainFromVar(v.getProperty("chain", juce::var()), p.chain);
    const juce::var layersVar = v.getProperty("layers", juce::var());
    if (auto* a = layersVar.getArray())
        for (auto& e : *a) {
            LayerSpec l; l.name = e.getProperty("name", "Layer").toString().toStdString();
            l.enabled = (bool)e.getProperty("enabled", true);
            l.gainDb = (float)(double)e.getProperty("gainDb", -6.0); l.pan = (float)(double)e.getProperty("pan", 0.0);
            chainFromVar(e.getProperty("chain", juce::var()), l.chain);
            p.layers.push_back(std::move(l));
        }
    return true;
}

juce::var profileToVar(const ArtistProfile& p) {
    auto* o = new juce::DynamicObject();
    o->setProperty("schemaVersion", kSchemaVersion);
    o->setProperty("id", juce::String(p.id)); o->setProperty("name", juce::String(p.name));
    o->setProperty("description", juce::String(p.description)); o->setProperty("factory", p.factory);
    juce::Array<juce::var> refs;
    for (auto& r : p.references) {
        auto* ro = new juce::DynamicObject();
        ro->setProperty("file", juce::String(r.file)); ro->setProperty("note", juce::String(r.note));
        ro->setProperty("kind", juce::String(r.kind));
        auto* an = new juce::DynamicObject();
        for (auto& kv : r.analysis) an->setProperty(juce::Identifier(kv.first.c_str()), kv.second);
        ro->setProperty("analysis", juce::var(an)); refs.add(juce::var(ro));
    }
    o->setProperty("references", juce::var(refs));
    juce::Array<juce::var> cats; for (auto& c : p.categories) cats.add(juce::String(c));
    o->setProperty("categories", juce::var(cats));
    juce::Array<juce::var> ps; for (auto& pr : p.presets) ps.add(presetToVar(pr));
    o->setProperty("presets", juce::var(ps));
    return juce::var(o);
}

// ---- migration: bring any older schema up to kSchemaVersion --------------------------------
static void migrate(juce::var& root) {
    int v = (int)root.getProperty("schemaVersion", 0);
    auto* o = root.getDynamicObject();
    if (!o) return;
    if (v < 1) {  // v0 -> v1: presets used "modules" instead of "chain"; categories were optional
        const juce::var presetsVar = o->getProperty("presets");
        if (auto* a = presetsVar.getArray())
            for (auto& p : *a)
                if (auto* po = p.getDynamicObject())
                    if (po->hasProperty("modules") && !po->hasProperty("chain")) { po->setProperty("chain", po->getProperty("modules")); po->removeProperty("modules"); }
        v = 1;
    }
    // future: if (v < 2) { ...; v = 2; }
    o->setProperty("schemaVersion", v);
}

bool profileFromVar(juce::var root, ArtistProfile& p, juce::String& error) {
    if (!root.isObject()) { error = "not a JSON object"; return false; }
    int v = (int)root.getProperty("schemaVersion", 0);
    if (v > kSchemaVersion) { error = "profile was written by a newer version (schema " + juce::String(v) + ")"; }
    migrate(root);
    p = ArtistProfile();
    p.name = root.getProperty("name", "").toString().toStdString();
    if (p.name.empty()) { error = "missing artist name"; return false; }
    p.id = root.getProperty("id", juce::String(p.name)).toString().toStdString();
    p.description = root.getProperty("description", "").toString().toStdString();
    p.factory = (bool)root.getProperty("factory", false);
    const juce::var refsVar = root.getProperty("references", juce::var());
    if (auto* a = refsVar.getArray())
        for (auto& e : *a) {
            ReferenceInfo r; r.file = e.getProperty("file", "").toString().toStdString();
            r.note = e.getProperty("note", "").toString().toStdString(); r.kind = e.getProperty("kind", "").toString().toStdString();
            if (auto* an = e.getProperty("analysis", juce::var()).getDynamicObject())
                for (auto& nv : an->getProperties()) r.analysis[nv.name.toString().toStdString()] = (double)nv.value;
            p.references.push_back(std::move(r));
        }
    const juce::var catsVar = root.getProperty("categories", juce::var());
    if (auto* a = catsVar.getArray()) {
        p.categories.clear(); for (auto& c : *a) p.categories.push_back(c.toString().toStdString());
    }
    const juce::var presVar = root.getProperty("presets", juce::var());
    if (auto* a = presVar.getArray())
        for (auto& e : *a) { PresetSpec ps; if (presetFromVar(e, ps)) p.presets.push_back(std::move(ps)); }
    return true;
}

juce::String slugify(const juce::String& s) {
    juce::String out;
    for (auto c : s.toLowerCase()) out += (juce::CharacterFunctions::isLetterOrDigit(c) ? juce::String::charToString(c) : juce::String("-"));
    while (out.contains("--")) out = out.replace("--", "-");
    out = out.trimCharactersAtStart("-").trimCharactersAtEnd("-");
    return out.isEmpty() ? juce::String("artist") : out;
}

ProfileStore::ProfileStore() {
    dir_ = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("ArtistVoiceEngine").getChildFile("Profiles");
    dir_.createDirectory();
}

void ProfileStore::installFactory() {
    auto f = dir_.getChildFile("madk1d.json");
    if (!f.existsAsFile()) f.replaceWithData(BinaryData::madk1d_json, (size_t)BinaryData::madk1d_jsonSize);
}

std::vector<ArtistProfile> ProfileStore::loadAll(juce::StringArray* warnings) const {
    std::vector<ArtistProfile> out;
    for (auto& f : dir_.findChildFiles(juce::File::findFiles, false, "*.json")) {
        auto v = juce::JSON::parse(f);
        ArtistProfile p; juce::String err;
        if (profileFromVar(v, p, err)) {
            if (err.isNotEmpty() && warnings) warnings->add(f.getFileName() + ": " + err);
            if (p.categories.empty()) p.categories = ArtistProfile().categories;
            out.push_back(std::move(p));
        } else if (warnings) warnings->add(f.getFileName() + ": " + err);
    }
    std::sort(out.begin(), out.end(), [](const ArtistProfile& a, const ArtistProfile& b) { return a.name < b.name; });
    return out;
}

bool ProfileStore::save(const ArtistProfile& p) const {
    auto f = dir_.getChildFile(slugify(juce::String(p.id)) + ".json");
    return f.replaceWithText(juce::JSON::toString(profileToVar(p), false));
}

std::string ProfileStore::uniqueId(const std::string& wanted, const std::vector<ArtistProfile>& existing) const {
    std::string base = slugify(juce::String(wanted)).toStdString(), id = base; int n = 2;
    auto taken = [&](const std::string& s) { for (auto& e : existing) if (e.id == s) return true; return false; };
    while (taken(id)) id = base + "-" + std::to_string(n++);
    return id;
}

}  // namespace ave
