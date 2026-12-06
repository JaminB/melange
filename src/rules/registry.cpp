// The Rules registry: modes and match settings from the game styles and the mods' spice.json (docs/rules.md). Pure:
// BuildRegistry takes plain inputs; the game side is module.cpp.
#include "rules/registry.h"

#include <algorithm>
#include <set>

namespace melange::rules {
namespace {

bool LitFitsField(const Field& f, const Lit& l, std::string* why) {
    switch (f.type) {
        case FieldType::Bool:
            if (l.kind != Lit::Bool) return *why = "must be true or false", false;
            return true;
        case FieldType::StrEnum:
            if (l.kind != Lit::Str) return *why = "must be a string", false;
            return CheckStr(f, l.s, why);
        case FieldType::Int:
        case FieldType::Enum:
            if (l.kind != Lit::Int) return *why = "must be an integer", false;
            return CheckInt(f, l.i, why);
    }
    return false;
}

}  // namespace

std::string StyleTitleFromKey(const std::string& key) {
    const size_t dot = key.rfind('.');
    return dot == std::string::npos ? key : key.substr(dot + 1);
}

bool PngSize(const unsigned char* d, size_t n, int* w, int* h) {
    static const unsigned char kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (n < 24 || !std::equal(kSig, kSig + 8, d) || d[12] != 'I' || d[13] != 'H' || d[14] != 'D' || d[15] != 'R') return false;
    auto be = [&](size_t at) { return (int64_t(d[at]) << 24) | (int64_t(d[at + 1]) << 16) | (int64_t(d[at + 2]) << 8) | int64_t(d[at + 3]); };
    *w = static_cast<int>(be(16));
    *h = static_cast<int>(be(20));
    return true;
}

std::vector<Style> ReadStyles(const xom::Document& bank, std::string* why) {
    std::vector<Style> out;
    const xom::Object* coll = nullptr;
    for (const auto& o : bank.objects)
        if (o.type == "SchemeColective") {
            coll = &o;
            break;
        }
    const xom::Value* list = coll ? coll->field("Schemes") : nullptr;
    if (!list || !list->array) {
        if (why) *why = "no SchemeColective with a Schemes list";
        return out;
    }
    size_t nf = 0, nw = 0;
    const Field* fs = Fields(&nf);
    const Weapon* ws = Weapons(&nw);
    for (const xom::Value& r : list->items) {
        const xom::Object* s = bank.object(r.asRef());
        if (!s || s->type != "SchemeData") continue;
        Style st;
        if (const xom::Value* n = s->field("Name")) st.key = n->str;
        if (const xom::Value* l = s->field("Lock")) st.unlock = l->str;
        for (size_t i = 0; i < nf; ++i) {
            const xom::Value* v = s->field(fs[i].name);
            if (!v || v->array) continue;
            if (v->type == xom::Type::Bool) st.fields[fs[i].name] = {Lit::Bool, v->bits ? 1 : 0, {}};
            else if (v->type == xom::Type::String) st.fields[fs[i].name] = {Lit::Str, 0, v->str};
            else if (v->type != xom::Type::Ref) st.fields[fs[i].name] = {Lit::Int, v->asInt(), {}};
        }
        for (size_t i = 0; i < nw; ++i) {
            const xom::Value* v = s->field(ws[i].key);
            const xom::Object* w = v && v->type == xom::Type::Ref && !v->array ? bank.object(v->asRef()) : nullptr;
            if (!w || w->type != "WeaponSettingsData") continue;
            const xom::Value* a = w->field("Ammo");
            const xom::Value* c = w->field("Crate");
            const xom::Value* d = w->field("Delay");
            if (a && c && d) st.weapons[ws[i].key] = {a->asInt(), c->asInt(), d->asInt()};
        }
        out.push_back(std::move(st));
    }
    return out;
}

Registry BuildRegistry(std::vector<Style> styles, const std::vector<ModInput>& mods, const CardCheck& card,
                       std::vector<RegistryError>* errors) {
    Registry reg;
    auto err = [&](const std::string& mod, const std::string& path, const std::string& text) {
        if (errors) errors->push_back({mod, path, text});
    };
    for (Style& s : styles)
        if (s.title.empty()) s.title = StyleTitleFromKey(s.key);
    reg.styles = std::move(styles);
    std::set<std::string> enabled;
    for (const ModInput& m : mods)
        if (m.enabled) enabled.insert(m.id);

    // vanilla/<Key>: the built-in styles.
    for (const Style& s : reg.styles) {
        if (!s.mod.empty()) continue;
        Mode m;
        m.kind = Mode::Vanilla;
        m.id = "vanilla/" + s.key;
        m.title = s.title;
        m.scheme = s.key;
        reg.modes.push_back(std::move(m));
    }

    // <modId>/<modeId>: declared modes, checked against the catalog and the styles.
    std::set<std::string> named;   // "<mod>|<styleKey>" a declared mode uses (that style gets no scheme/ mode)
    for (const ModInput& in : mods) {
        for (size_t i = 0; i < in.modes.size(); ++i) {
            const ModeDecl& d = in.modes[i];
            const std::string p = "modes[" + std::to_string(i) + "]";
            bool ok = true;
            const Style* base = nullptr;
            for (const Style& s : reg.styles)
                if (s.key == d.scheme && (s.mod.empty() || s.mod == in.id)) base = &s;
            const bool own = std::find(in.schemeKeys.begin(), in.schemeKeys.end(), d.scheme) != in.schemeKeys.end();
            if (!base && in.enabled && !own) {
                err(in.id, p + ".scheme", d.scheme + " is neither a built-in game style nor one of this mod's schemes");
                ok = false;
            }
            for (const auto& [k, l] : d.lock) {
                const Field* f = FindField(k);
                std::string why;
                if (!f || !f->editable) err(in.id, p + ".lock." + k, "'" + k + "' is not an editable game style field"), ok = false;
                else if (!LitFitsField(*f, l, &why)) err(in.id, p + ".lock." + k, why), ok = false;
            }
            for (const FeaturedField& f : d.featured) {
                const Field* fd = FindField(f.field);
                if (!fd || !fd->editable) err(in.id, p + ".featured", "'" + f.field + "' is not an editable game style field"), ok = false;
            }
            for (const PresetDecl& pr : d.presets)
                for (const auto& [k, l] : pr.values) {
                    if (std::any_of(d.settings.begin(), d.settings.end(), [&](const SettingDecl& s) { return s.key == k; })) continue;
                    const Field* f = FindField(k);
                    std::string why;
                    const std::string pp = p + ".presets." + pr.id + ".values." + k;
                    if (!f || !f->editable) err(in.id, pp, "'" + k + "' is neither a setting of this mode nor an editable game style field"), ok = false;
                    else if (!LitFitsField(*f, l, &why)) err(in.id, pp, why), ok = false;
                    else if (std::any_of(d.lock.begin(), d.lock.end(), [&](const auto& lk) { return lk.first == k && !(lk.second == l); }))
                        err(in.id, pp, "the mode locks " + k), ok = false;
                }
            if (!ok) continue;
            Mode m;
            m.kind = Mode::Declared;
            m.id = in.id + "/" + d.id;
            m.mod = in.id;
            m.title = d.title;
            m.blurb = d.blurb;
            m.scheme = d.scheme;
            m.featured = d.featured;
            m.lock = d.lock;
            m.requiresMods = d.requiresMods;
            m.settings = d.settings;
            m.presets = d.presets;
            if (!d.card.empty()) {
                std::string why;
                if (!card || card(in.id, d.card, &why)) m.card = d.card;
                else err(in.id, p + ".card", why);
            }
            if (!in.enabled) {
                m.available = false;
                m.why = in.id + " is off" + (in.why.empty() ? "" : " (" + in.why + ")");
            } else {
                for (const std::string& r : d.requiresMods)
                    if (!enabled.count(r)) {
                        m.available = false;
                        m.why = "it needs " + r + ", which is not on";
                        break;
                    }
                if (m.available && !base) {
                    m.available = false;
                    m.why = "its game style " + d.scheme + " is not loaded";
                }
            }
            named.insert(in.id + "|" + d.scheme);
            reg.modes.push_back(std::move(m));
        }
    }

    // scheme/<Key>: mod styles no declared mode of their mod names.
    for (const Style& s : reg.styles) {
        if (s.mod.empty() || named.count(s.mod + "|" + s.key)) continue;
        Mode m;
        m.kind = Mode::Scheme;
        m.id = "scheme/" + s.key;
        m.mod = s.mod;
        m.title = s.title;
        m.scheme = s.key;
        m.available = enabled.count(s.mod) > 0;
        if (!m.available) m.why = s.mod + " is off";
        reg.modes.push_back(std::move(m));
    }

    for (const ModInput& in : mods) {
        reg.mods.push_back({in.id, in.name, in.version, in.enabled, in.matchSettings, in.aiHints});
        if (in.enabled)
            for (const Clone& c : in.clones) reg.clones.push_back(c);
        if (in.enabled && in.hasAi) reg.ai.push_back({in.id, in.version, in.ai});
    }
    return reg;
}

std::vector<std::string> Describe(const Registry& reg) {
    std::vector<std::string> out;
    std::string vanilla;
    int nv = 0;
    for (const Mode& m : reg.modes) {
        if (m.kind == Mode::Vanilla) {
            vanilla += (vanilla.empty() ? "" : ", ") + m.title;
            ++nv;
            continue;
        }
        std::string line = m.id + " \"" + m.title + "\" (" + m.scheme + ")";
        if (!m.settings.empty()) {
            line += " settings:";
            for (const SettingDecl& s : m.settings) line += " " + s.key + "=" + LitJson(s.def);
        }
        if (!m.lock.empty()) {
            line += " lock:";
            for (const auto& [k, l] : m.lock) line += " " + k + "=" + LitJson(l);
        }
        if (!m.presets.empty()) line += " presets: " + std::to_string(m.presets.size());
        if (!m.card.empty()) line += " card: " + m.card;
        line += m.available ? " [available]" : " [unavailable: " + m.why + "]";
        out.push_back(std::move(line));
    }
    out.insert(out.begin(), std::to_string(nv) + " vanilla styles: " + vanilla);
    for (const ModEntry& m : reg.mods)
        if (!m.matchSettings.empty()) {
            std::string line = m.id + " matchSettings:";
            for (const SettingDecl& s : m.matchSettings) line += " " + s.key + "=" + LitJson(s.def);
            out.push_back(line + (m.enabled ? "" : " [off]"));
        }
    for (const AiCatalog& c : reg.ai) {
        std::string line = c.mod + " " + c.version + " aiCatalog: levels";
        for (const AiLevelDecl& l : c.decl.levels) line += " " + std::to_string(l.level);
        line += "; personas";
        for (const AiPersonaDecl& p : c.decl.personas) line += " " + p.id + (p.hidden ? "(hidden)" : "");
        out.push_back(line);
    }
    return out;
}

}  // namespace melange::rules
