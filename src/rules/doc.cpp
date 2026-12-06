// The rules document melange-rules-1: validation, resolution, canonical JSON and the hash (docs/rules.md). Pure.
#include "rules/doc.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

#include "tools/hash.h"
#include "tools/json_mini.h"

namespace melange::rules {
namespace {
namespace jm = jsonmini;
using json::Value;

constexpr double kMaxSafe = 9007199254740992.0;   // 2^53

const char* kTopKeys[] = {"format", "name", "mode", "scheme", "weapons", "teams", "mods", "note", "resolved", "schemeName", "deps"};

size_t Utf8Chars(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}
bool NoControl(const std::string& s) {
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7f) return false;
    return true;
}

struct Out {
    std::vector<Problem>* p;
    void Add(std::string path, const char* code, std::string msg) { p->push_back({std::move(path), code, std::move(msg), false, 0, 0, {}}); }
    void Range(std::string path, std::string msg, int64_t lo, int64_t hi) { p->push_back({std::move(path), "range", std::move(msg), true, lo, hi, {}}); }
    void Enum(std::string path, std::string msg, std::vector<std::string> allowed) { p->push_back({std::move(path), "enum", std::move(msg), false, 0, 0, std::move(allowed)}); }
};

std::string Join(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

// A catalog field's value from JSON, with the problem (if any) added under `path`.
bool FieldValue(const Field& f, const Value& v, const std::string& path, Out& o, Lit* out) {
    std::string why;
    switch (f.type) {
        case FieldType::Bool:
            if (!v.IsBool()) {
                o.Add(path, "type", path + " must be true or false");
                return false;
            }
            *out = {Lit::Bool, v.boolean ? 1 : 0, {}};
            return true;
        case FieldType::StrEnum:
            if (!v.IsString()) {
                o.Add(path, "type", path + " must be a string");
                return false;
            }
            if (!CheckStr(f, v.string, &why)) {
                std::vector<std::string> allowed;
                for (int i = 0; i < f.nOptions; ++i) allowed.push_back(f.options[i].key);
                o.Enum(path, path + " must be one of " + Join(allowed), allowed);
                return false;
            }
            *out = {Lit::Str, 0, v.string};
            return true;
        case FieldType::Int:
        case FieldType::Enum:
            if (!v.IsNumber() || !v.IsInteger()) {
                o.Add(path, "type", path + " must be an integer");
                return false;
            }
            if (!CheckInt(f, static_cast<int64_t>(v.number), &why)) {
                if (f.type == FieldType::Enum) {
                    std::vector<std::string> allowed;
                    for (int i = 0; i < f.nOptions; ++i) allowed.push_back(std::to_string(f.options[i].value));
                    o.Enum(path, path + " must be one of " + Join(allowed), allowed);
                } else {
                    o.Range(path, path + " " + why, f.min, f.max);
                }
                return false;
            }
            *out = {Lit::Int, static_cast<int64_t>(v.number), {}};
            return true;
    }
    return false;
}

// A match setting's value from JSON.
bool SettingValue(const SettingDecl& s, const Value& v, const std::string& path, Out& o, Lit* out) {
    switch (s.type) {
        case SettingType::Int: {
            if (!v.IsNumber() || !v.IsInteger()) {
                o.Add(path, "type", path + " must be an integer");
                return false;
            }
            if (std::fabs(v.number) > static_cast<double>(kInt24)) {
                o.Add(path, "not_int24", path + " must be within +-2^24 (16777216): the sim's numbers are exact only that far");
                return false;
            }
            const int64_t n = static_cast<int64_t>(v.number);
            if (n < s.min || n > s.max) {
                o.Range(path, path + " outside " + std::to_string(s.min) + ".." + std::to_string(s.max), s.min, s.max);
                return false;
            }
            if (s.step > 1 && (n - s.min) % s.step != 0) {
                o.Range(path, path + " not on a step of " + std::to_string(s.step) + " from " + std::to_string(s.min), s.min, s.max);
                return false;
            }
            *out = {Lit::Int, n, {}};
            return true;
        }
        case SettingType::Bool:
            if (!v.IsBool()) {
                o.Add(path, "type", path + " must be true or false");
                return false;
            }
            *out = {Lit::Bool, v.boolean ? 1 : 0, {}};
            return true;
        case SettingType::Enum:
            if (!v.IsString()) {
                o.Add(path, "type", path + " must be a string");
                return false;
            }
            if (std::find(s.options.begin(), s.options.end(), v.string) == s.options.end()) {
                o.Enum(path, path + " must be one of " + Join(s.options), s.options);
                return false;
            }
            *out = {Lit::Str, 0, v.string};
            return true;
    }
    return false;
}

const SettingDecl* FindSetting(const std::vector<const SettingDecl*>& v, std::string_view key) {
    for (const SettingDecl* s : v)
        if (s->key == key) return s;
    return nullptr;
}

std::string Quote(std::string_view s) { return "\"" + jm::Escape(s) + "\""; }

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Registry lookups
// ---------------------------------------------------------------------------------------------------------------
const Style* Registry::FindStyle(std::string_view key) const {
    for (const Style& s : styles)
        if (s.key == key) return &s;
    return nullptr;
}
const Mode* Registry::FindMode(std::string_view id) const {
    for (const Mode& m : modes)
        if (m.id == id) return &m;
    return nullptr;
}
const ModEntry* Registry::FindMod(std::string_view id) const {
    for (const ModEntry& m : mods)
        if (m.id == id) return &m;
    return nullptr;
}
const Clone* Registry::FindClone(std::string_view name) const {
    for (const Clone& c : clones)
        if (c.name == name || (c.name.size() > 7 && c.name.compare(0, 7, "kWeapon") == 0 && c.name.substr(7) == name)) return &c;
    return nullptr;
}
std::vector<const SettingDecl*> Registry::MatchSettings(std::string_view mod) const {
    std::vector<const SettingDecl*> out;
    for (const Mode& m : modes)
        if (m.kind == Mode::Declared && m.mod == mod)
            for (const SettingDecl& s : m.settings) out.push_back(&s);
    if (const ModEntry* e = FindMod(mod))
        for (const SettingDecl& s : e->matchSettings) out.push_back(&s);
    return out;
}

std::string LitJson(const Lit& l) {
    switch (l.kind) {
        case Lit::Int: return std::to_string(l.i);
        case Lit::Bool: return l.i ? "true" : "false";
        case Lit::Str: return Quote(l.s);
    }
    return "null";
}

// ---------------------------------------------------------------------------------------------------------------
// Canonical JSON and hashing
// ---------------------------------------------------------------------------------------------------------------
bool Canonical(const Value& v, std::string* out) {
    switch (v.type) {
        case json::Type::Null: *out += "null"; return true;
        case json::Type::Bool: *out += v.boolean ? "true" : "false"; return true;
        case json::Type::Number:
            if (!v.IsInteger() || std::fabs(v.number) > kMaxSafe) return false;
            *out += std::to_string(static_cast<int64_t>(v.number));
            return true;
        case json::Type::String: *out += Quote(v.string); return true;
        case json::Type::Array:
            *out += '[';
            for (size_t i = 0; i < v.items.size(); ++i) {
                if (i) *out += ',';
                if (!Canonical(v.items[i], out)) return false;
            }
            *out += ']';
            return true;
        case json::Type::Object: {
            std::vector<const std::pair<std::string, Value>*> m;
            for (const auto& kv : v.members) m.push_back(&kv);
            std::sort(m.begin(), m.end(), [](auto* a, auto* b) { return a->first < b->first; });   // std::string compares bytes
            *out += '{';
            for (size_t i = 0; i < m.size(); ++i) {
                if (i) *out += ',';
                *out += Quote(m[i]->first);
                *out += ':';
                if (!Canonical(m[i]->second, out)) return false;
            }
            *out += '}';
            return true;
        }
    }
    return false;
}

std::string Sha256Hex(std::string_view bytes) { return hashutil::Sha256Hex(bytes.data(), bytes.size()); }
std::string Hash16(std::string_view sha) { return std::string(sha.substr(0, 16)); }

// ---------------------------------------------------------------------------------------------------------------
// Duplicate keys: json::Parse refuses them without a path, so a small scanner finds the first one and its path.
// ---------------------------------------------------------------------------------------------------------------
namespace {
struct DupScan {
    std::string_view t;
    size_t i = 0;
    int depth = 0;
    std::string found;
    bool hit = false;

    void Ws() {
        while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n')) ++i;
    }
    bool Str(std::string* out) {
        if (i >= t.size() || t[i] != '"') return false;
        ++i;
        while (i < t.size() && t[i] != '"') {
            if (t[i] == '\\') {
                if (out) *out += t[i];
                ++i;
            }
            if (i < t.size()) {
                if (out) *out += t[i];
                ++i;
            }
        }
        if (i >= t.size()) return false;
        ++i;
        return true;
    }
    bool Val(const std::string& path) {
        if (++depth > json::kMaxDepth) return false;
        Ws();
        if (i >= t.size()) return false;
        bool ok = true;
        if (t[i] == '{') {
            ++i;
            std::set<std::string> keys;
            Ws();
            if (i < t.size() && t[i] == '}') {
                ++i;
            } else {
                for (;;) {
                    Ws();
                    std::string k;
                    if (!Str(&k)) return false;
                    const std::string p = path.empty() ? k : path + "." + k;
                    if (!keys.insert(k).second && !hit) {
                        hit = true;
                        found = p;
                        return true;
                    }
                    Ws();
                    if (i >= t.size() || t[i] != ':') return false;
                    ++i;
                    if (!Val(p) || hit) return !hit ? false : true;
                    Ws();
                    if (i < t.size() && t[i] == ',') {
                        ++i;
                        continue;
                    }
                    if (i < t.size() && t[i] == '}') {
                        ++i;
                        break;
                    }
                    return false;
                }
            }
        } else if (t[i] == '[') {
            ++i;
            Ws();
            if (i < t.size() && t[i] == ']') {
                ++i;
            } else {
                for (size_t n = 0;; ++n) {
                    if (!Val(path + "[" + std::to_string(n) + "]") || hit) return !hit ? false : true;
                    Ws();
                    if (i < t.size() && t[i] == ',') {
                        ++i;
                        continue;
                    }
                    if (i < t.size() && t[i] == ']') {
                        ++i;
                        break;
                    }
                    return false;
                }
            }
        } else if (t[i] == '"') {
            ok = Str(nullptr);
        } else {
            while (i < t.size() && t[i] != ',' && t[i] != '}' && t[i] != ']' && t[i] != ' ' && t[i] != '\t' && t[i] != '\r' && t[i] != '\n') ++i;
        }
        --depth;
        return ok;
    }
};
}  // namespace

bool FindDuplicateKey(std::string_view text, std::string* path) {
    DupScan s{text};
    s.Val("");
    if (s.hit && path) *path = s.found;
    return s.hit;
}

std::string ProblemsJson(const std::vector<Problem>& problems) {
    jm::Arr a;
    for (const Problem& p : problems) {
        jm::Obj o;
        o.Str("path", p.path).Str("code", p.code).Str("message", p.message);
        if (p.hasRange) o.Int("min", p.min).Int("max", p.max);
        if (!p.allowed.empty()) {
            jm::Arr al;
            for (const auto& x : p.allowed) al.Str(x);
            o.Raw("allowed", al.End());
        }
        a.Raw(o.End());
    }
    return a.End();
}

// ---------------------------------------------------------------------------------------------------------------
// Validate and resolve
// ---------------------------------------------------------------------------------------------------------------
bool ParseTeams(const json::Value& tv, TeamsSpec* out, std::vector<Problem>* problems) {
    Out o{problems};
    if (!tv.IsObject()) {
        o.Add("teams", "type", "teams must be an object (worms, spawns, slots)");
        return false;
    }
    TeamsSpec t;
    bool haveWorms = false, ok = true;
    for (const auto& [k, v] : tv.members) {
        const std::string path = "teams." + k;
        if (k == "worms") {
            if (v.IsInteger()) {
                if (v.number < 1 || v.number > 8) {
                    o.Range(path, path + " must be 1 to 8 (or an array of up to 4 entries, 0 to 8)", 1, 8);
                    ok = false;
                } else {
                    for (int& w : t.worms) w = static_cast<int>(v.number);
                    haveWorms = true;
                }
            } else if (v.IsArray()) {
                if (v.items.empty() || v.items.size() > 4) {
                    o.Range(path, path + " must have 1 to 4 entries (team 1..4, start order)", 1, 4);
                    ok = false;
                } else {
                    for (size_t i = 0; i < v.items.size(); ++i) {
                        const Value& e = v.items[i];
                        const std::string ep = path + "[" + std::to_string(i) + "]";
                        if (!e.IsInteger()) {
                            o.Add(ep, "type", ep + " must be a whole number, 0 to 8 (0 keeps the lobby's count)");
                            ok = false;
                        } else if (e.number < 0 || e.number > 8) {
                            o.Range(ep, ep + " must be 0 to 8 (0 keeps the lobby's count)", 0, 8);
                            ok = false;
                        } else {
                            t.worms[i] = static_cast<int>(e.number);
                        }
                    }
                    haveWorms = true;
                }
            } else {
                o.Add(path, "type", path + " must be a number 1 to 8 or an array of up to 4 numbers");
                ok = false;
            }
        } else if (k == "spawns") {
            const std::vector<std::string> allowed = {"safe", "engine"};
            if (!v.IsString() || (v.string != "safe" && v.string != "engine")) {
                o.Enum(path, path + " must be one of " + Join(allowed), allowed);
                ok = false;
            } else {
                t.spawns = v.string;
            }
        } else if (k == "slots") {
            if (v.IsInteger() && (v.number == 16 || v.number == 32)) {
                t.slots = static_cast<int>(v.number);
            } else {
                o.Enum(path, path + " must be 16 or 32 (the worm slots: 32 lets four teams of 8 play)", {"16", "32"});
                ok = false;
            }
        } else {
            o.Add(path, "unknown_field", "'" + k + "' is not a teams field (worms, spawns, slots)");
            ok = false;
        }
    }
    t.anyWorms = haveWorms && (t.worms[0] || t.worms[1] || t.worms[2] || t.worms[3]);
    if (ok && out) *out = t;
    return ok;
}

std::vector<Problem> Validate(const Value& doc, const Registry& reg, Resolved* out) {
    std::vector<Problem> problems;
    Out o{&problems};
    if (!doc.IsObject()) {
        o.Add("", "format", "a rules document must be a JSON object");
        return problems;
    }
    for (const auto& [k, v] : doc.members) {
        if (k.size() > 2 && k.compare(0, 2, "x-") == 0) continue;   // tooling metadata: kept, ignored, never resolved
        if (std::none_of(std::begin(kTopKeys), std::end(kTopKeys), [&](const char* a) { return k == a; }))
            o.Add(k, "unknown_field", "unknown key '" + k + "' (a rules document has format, name, mode, scheme, weapons, teams, mods, note, x-*)");
    }
    const Value* fmt = doc.Get("format");
    if (!fmt || !fmt->IsString() || fmt->string != kFormat) o.Add("format", "format", std::string("format must be \"") + kFormat + "\"");
    bool resolvedForm = false;
    if (const Value* r = doc.Get("resolved")) {
        if (!r->IsInteger() || r->number != 1) o.Add("resolved", "format", "resolved must be 1");
        else resolvedForm = true;
    }
    if (!resolvedForm)
        for (const char* k : {"schemeName", "deps"})
            if (doc.Get(k)) o.Add(k, "unknown_field", std::string(k) + " belongs to the resolved form only (with \"resolved\": 1)");
    if (const Value* n = doc.Get("name")) {
        if (!n->IsString()) o.Add("name", "type", "name must be a string");
        else if (!NoControl(n->string) || Utf8Chars(n->string) > kMaxNameChars) o.Range("name", "name must be at most 80 characters, no line breaks", 0, kMaxNameChars);
    }
    if (const Value* n = doc.Get("note")) {
        if (!n->IsString()) o.Add("note", "type", "note must be a string");
        else if (Utf8Chars(n->string) > kMaxNoteChars) o.Range("note", "note must be at most 280 characters", 0, kMaxNoteChars);
    }

    // The mode and its base style.
    const Mode* mode = nullptr;
    const Style* style = nullptr;
    const Value* mv = doc.Get("mode");
    if (!mv) {
        o.Add("mode", "unknown_mode", "mode is required");
    } else if (!mv->IsString()) {
        o.Add("mode", "type", "mode must be a string (a mode id such as \"vanilla/FE.Scheme.Standard\")");
    } else if (!(mode = reg.FindMode(mv->string))) {
        o.Add("mode", "unknown_mode", "unknown mode '" + mv->string + "'");
    } else if (!mode->available) {
        o.Add("mode", "mode_unavailable", "mode '" + mode->id + "' is not available: " + mode->why);
        mode = nullptr;
    } else if (!(style = reg.FindStyle(mode->scheme))) {
        o.Add("mode", "mode_unavailable", "mode '" + mode->id + "': its game style " + mode->scheme + " is not loaded");
        mode = nullptr;
    }

    // Scheme scalars: the base, the document's overrides, then the mode's locks.
    std::map<std::string, Lit> fields = style ? style->fields : std::map<std::string, Lit>{};
    std::map<std::string, Lit> locks;
    if (mode)
        for (const auto& [k, l] : mode->lock) locks[k] = l;
    if (const Value* sc = doc.Get("scheme")) {
        if (!sc->IsObject()) {
            o.Add("scheme", "type", "scheme must be an object of field -> value");
        } else {
            for (const auto& [k, v] : sc->members) {
                const std::string path = "scheme." + k;
                const Field* f = FindField(k);
                if (!f) {
                    o.Add(path, "unknown_field", "'" + k + "' is not an editable game style field");
                    continue;
                }
                if (!f->editable) {
                    o.Add(path, "unknown_field", "'" + k + "' is not editable");
                    continue;
                }
                Lit l;
                if (!FieldValue(*f, v, path, o, &l)) continue;
                if (auto it = locks.find(k); it != locks.end() && !(it->second == l)) {
                    o.Add(path, "locked", "mode '" + mode->id + "' pins " + k + " to " + LitJson(it->second));
                    continue;
                }
                fields[k] = l;
            }
        }
    }
    for (const auto& [k, l] : locks) fields[k] = l;

    // Weapons: "*" first, then the named entries.
    std::map<std::string, std::array<int64_t, 3>> weapons = style ? style->weapons : std::map<std::string, std::array<int64_t, 3>>{};
    if (const Value* wv = doc.Get("weapons")) {
        if (!wv->IsObject()) {
            o.Add("weapons", "type", "weapons must be an object of weapon -> {ammo, crate, delay}");
        } else {
            std::vector<std::pair<std::string, const Value*>> order;
            if (const Value* all = wv->Get("*")) order.push_back({"*", all});
            for (const auto& [k, v] : wv->members)
                if (k != "*") order.push_back({k, &v});
            static const char* kNames[3] = {"ammo", "crate", "delay"};
            for (const auto& [name, v] : order) {
                const std::string path = "weapons." + name;
                const Weapon* w = name == "*" ? nullptr : FindWeapon(name);
                if (name != "*" && !w) {
                    if (const Clone* c = reg.FindClone(name))
                        o.Add(path, "unknown_weapon", (c->title.empty() ? c->name : c->title) + " shares " + c->base + "'s settings: edit " + c->base);
                    else
                        o.Add(path, "unknown_weapon", "'" + name + "' is not a weapon of a game style");
                    continue;
                }
                // The values to apply: [ammo, crate, delay], each optional.
                std::array<bool, 3> has{};
                std::array<int64_t, 3> val{};
                if (v->IsArray() && resolvedForm && w) {
                    if (v->items.size() != 3 || !std::all_of(v->items.begin(), v->items.end(), [](const Value& x) { return x.IsInteger(); })) {
                        o.Add(path, "type", path + " must be [ammo, crate, delay]");
                        continue;
                    }
                    for (int i = 0; i < 3; ++i) has[i] = true, val[i] = static_cast<int64_t>(v->items[i].number);
                } else if (!v->IsObject()) {
                    o.Add(path, "type", path + " must be an object with ammo, crate and/or delay");
                    continue;
                } else {
                    for (const auto& [vk, vv] : v->members) {
                        const int idx = vk == "ammo" ? 0 : vk == "crate" ? 1 : vk == "delay" ? 2 : -1;
                        if (idx < 0) {
                            o.Add(path + "." + vk, "unknown_field", "unknown weapon value '" + vk + "' (ammo, crate or delay)");
                            continue;
                        }
                        if (!vv.IsNumber() || !vv.IsInteger()) {
                            o.Add(path + "." + vk, "type", path + "." + vk + " must be an integer");
                            continue;
                        }
                        has[idx] = true;
                        val[idx] = static_cast<int64_t>(vv.number);
                    }
                }
                for (int i = 0; i < 3; ++i) {
                    if (!has[i]) continue;
                    const std::string vp = path + "." + kNames[i];
                    const Weapon& probe = w ? *w : *FindWeapon("Bazooka");   // "*": the weapon ranges (all the same)
                    if (w && w->kind == WeaponKind::Mystery && i != 1) {
                        // A mystery entry takes only crate. The resolved form carries the style's own values back.
                        const auto base = style ? style->weapons.find(w->key) : weapons.end();
                        if (!(resolvedForm && style && base != style->weapons.end() && base->second[i] == val[i]))
                            o.Add(vp, "unknown_field", "a mystery entry takes only crate");
                        continue;
                    }
                    std::string why;
                    if (!CheckWeaponValue(kNames[i], probe, val[i], &why)) {
                        const int64_t lo = i == 0 ? kAmmoMin : i == 1 ? kCrateMin : kDelayMin;
                        const int64_t hi = i == 0 ? kAmmoMax : i == 1 ? kCrateMax : kDelayMax;
                        o.Range(vp, vp + " " + why, lo, hi);
                        continue;
                    }
                    if (w) {
                        weapons[w->key][i] = val[i];
                    } else {
                        size_t nw = 0;
                        const Weapon* ws = Weapons(&nw);
                        for (size_t j = 0; j < nw; ++j)
                            if (ws[j].kind != WeaponKind::Mystery || i == 1)
                                if (auto it = weapons.find(ws[j].key); it != weapons.end()) it->second[i] = val[i];
                    }
                }
            }
        }
    }

    // Teams: worms per team (1..8, at most 16 in all: teams::Plan clamps) and the safe-spawn solver.
    std::string teamsCanon;   // the canonical member; empty = absent
    if (const Value* tv = doc.Get("teams")) {
        TeamsSpec t;
        if (ParseTeams(*tv, &t, &problems) && !(t.spawns == "engine" && !t.anyWorms && t.slots == 16)) {   // a no-op member resolves to absent
            teamsCanon = std::string("{") + (t.slots == 32 ? "\"slots\":32," : "") + "\"spawns\":" + Quote(t.spawns);
            if (t.anyWorms)
                teamsCanon += ",\"worms\":[" + std::to_string(t.worms[0]) + "," + std::to_string(t.worms[1]) + "," +
                              std::to_string(t.worms[2]) + "," + std::to_string(t.worms[3]) + "]";
            teamsCanon += "}";
        }
    }

    // Match settings: the mode's mod (every setting it declares) and every enabled mod with matchSettings.
    std::map<std::string, std::map<std::string, Lit>> mods;
    if (mode) {
        if (mode->kind == Mode::Declared)
            for (const SettingDecl* s : reg.MatchSettings(mode->mod)) mods[mode->mod][s->key] = s->def;
        for (const ModEntry& m : reg.mods)
            if (m.enabled && !m.matchSettings.empty())
                for (const SettingDecl* s : reg.MatchSettings(m.id)) mods[m.id][s->key] = s->def;
    }
    if (const Value* md = doc.Get("mods")) {
        if (!md->IsObject()) {
            o.Add("mods", "type", "mods must be an object of mod id -> {setting: value}");
        } else {
            for (const auto& [mid, mvv] : md->members) {
                const std::string path = "mods." + mid;
                const ModEntry* me = reg.FindMod(mid);
                if (!me || !me->enabled) {
                    o.Add(path, "unknown_mod", "no enabled mod '" + mid + "'");
                    continue;
                }
                if (!mvv.IsObject()) {
                    o.Add(path, "type", path + " must be an object of setting -> value");
                    continue;
                }
                const auto decls = reg.MatchSettings(mid);
                for (const auto& [k, v] : mvv.members) {
                    const std::string sp = path + "." + k;
                    const SettingDecl* s = FindSetting(decls, k);
                    if (!s) {
                        o.Add(sp, "unknown_setting", mid + " declares no match setting '" + k + "'");
                        continue;
                    }
                    Lit l;
                    if (!SettingValue(*s, v, sp, o, &l)) continue;
                    if (mode && !mods[mid].count(k)) {
                        o.Add(sp, "unknown_setting", mid + "'s " + k + " belongs to another of its modes, not '" + mode->id + "'");
                        continue;
                    }
                    if (mode) mods[mid][k] = l;
                }
            }
        }
    }
    for (auto it = mods.begin(); it != mods.end();) it = it->second.empty() ? mods.erase(it) : std::next(it);

    // Content the document depends on, at this machine's versions.
    std::map<std::string, std::string> deps;
    if (mode) {
        auto dep = [&](const std::string& id) {
            if (const ModEntry* m = reg.FindMod(id)) deps[id] = m->version;
        };
        if (!mode->mod.empty()) dep(mode->mod);
        if (!style->mod.empty()) dep(style->mod);
        for (const auto& r : mode->requiresMods) dep(r);
        for (const auto& [id, _] : mods) dep(id);
    }
    if (resolvedForm && mode) {
        const Value* sn = doc.Get("schemeName");
        if (!sn || !sn->IsString() || sn->string != style->key) o.Add("schemeName", "format", "schemeName must be " + style->key);
        const Value* dv = doc.Get("deps");
        if (!dv || !dv->IsObject()) {
            o.Add("deps", "type", "deps must be an object of mod id -> version");
        } else {
            for (const auto& [id, v] : dv->members) {
                auto it = deps.find(id);
                if (it == deps.end()) o.Add("deps." + id, "deps", "this machine has no part for '" + id + "' in this document");
                else if (!v.IsString() || v.string != it->second)
                    o.Add("deps." + id, "deps", id + " is " + (v.IsString() ? v.string : std::string("?")) + " in the document but " + it->second + " here");
            }
            for (const auto& [id, ver] : deps)
                if (!dv->Get(id)) o.Add("deps." + id, "deps", "the document does not list " + id + " " + ver);
        }
    }
    if (!problems.empty() || !out) return problems;

    // The canonical resolved document (members in byte order).
    size_t nf = 0;
    const Field* fs = Fields(&nf);
    std::map<std::string, std::string> top;
    {
        std::string d = "{";
        for (const auto& [id, ver] : deps) d += (d.size() > 1 ? "," : "") + Quote(id) + ":" + Quote(ver);
        top["deps"] = d + "}";
    }
    top["format"] = Quote(kFormat);
    top["mode"] = Quote(mode->id);
    {
        std::string m = "{";
        for (const auto& [id, kv] : mods) {
            std::string s = "{";
            for (const auto& [k, l] : kv) s += (s.size() > 1 ? "," : "") + Quote(k) + ":" + LitJson(l);
            m += (m.size() > 1 ? "," : "") + Quote(id) + ":" + s + "}";
        }
        top["mods"] = m + "}";
    }
    top["resolved"] = "1";
    {
        std::map<std::string, std::string> sc;
        for (size_t i = 0; i < nf; ++i) {
            if (!fs[i].editable) continue;
            auto it = fields.find(fs[i].name);
            if (it == fields.end()) {
                o.Add(std::string("scheme.") + fs[i].name, "mode_unavailable", "the game style " + style->key + " has no " + fs[i].name);
                continue;
            }
            sc[fs[i].name] = LitJson(it->second);
        }
        std::string s = "{";
        for (const auto& [k, v] : sc) s += (s.size() > 1 ? "," : "") + Quote(k) + ":" + v;
        top["scheme"] = s + "}";
    }
    top["schemeName"] = Quote(style->key);
    if (!teamsCanon.empty()) top["teams"] = teamsCanon;
    {
        size_t nw = 0;
        const Weapon* ws = Weapons(&nw);
        std::map<std::string, std::string> wm;
        for (size_t i = 0; i < nw; ++i) {
            auto it = weapons.find(ws[i].key);
            if (it == weapons.end()) {
                o.Add(std::string("weapons.") + ws[i].key, "mode_unavailable", "the game style " + style->key + " has no " + ws[i].key);
                continue;
            }
            wm[ws[i].key] = "[" + std::to_string(it->second[0]) + "," + std::to_string(it->second[1]) + "," + std::to_string(it->second[2]) + "]";
        }
        std::string s = "{";
        for (const auto& [k, v] : wm) s += (s.size() > 1 ? "," : "") + Quote(k) + ":" + v;
        top["weapons"] = s + "}";
    }
    if (!problems.empty()) return problems;
    std::string c = "{";
    for (const auto& [k, v] : top) c += (c.size() > 1 ? "," : "") + Quote(k) + ":" + v;
    c += "}";
    if (c.size() > kMaxDocBytes) {
        problems.push_back({"", "too_large", "the resolved document is " + std::to_string(c.size()) + " bytes; the limit is 24576", true, 0,
                            static_cast<int64_t>(kMaxDocBytes), {}});
        return problems;
    }
    out->canonical = std::move(c);
    out->sha256 = Sha256Hex(out->canonical);
    out->hash16 = Hash16(out->sha256);
    out->mode = mode->id;
    out->schemeName = style->key;
    return problems;
}

std::vector<Problem> ValidateText(std::string_view text, const Registry& reg, Resolved* out) {
    if (text.size() > kMaxDocBytes)
        return {{"", "too_large", "the document is " + std::to_string(text.size()) + " bytes; the limit is 24576", true, 0, static_cast<int64_t>(kMaxDocBytes), {}}};
    Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e)) {
        std::string path;
        if (FindDuplicateKey(text, &path)) return {{path, "duplicate_key", "'" + path + "' appears twice", false, 0, 0, {}}};
        return {{"", "format", "not JSON: line " + std::to_string(e.line) + ", column " + std::to_string(e.col) + ": " + e.text, false, 0, 0, {}}};
    }
    return Validate(v, reg, out);
}

// ---------------------------------------------------------------------------------------------------------------
// The generated JSON Schema
// ---------------------------------------------------------------------------------------------------------------
namespace {
std::string FieldSchema(const Field& f) {
    jm::Obj o;
    o.Str("title", f.label).Str("description", f.help);
    switch (f.type) {
        case FieldType::Bool: o.Str("type", "boolean"); break;
        case FieldType::StrEnum: {
            jm::Arr a;
            for (int i = 0; i < f.nOptions; ++i) a.Str(f.options[i].key);
            o.Str("type", "string").Raw("enum", a.End());
            break;
        }
        case FieldType::Enum: {
            jm::Arr a;
            for (int i = 0; i < f.nOptions; ++i) a.Raw(std::to_string(f.options[i].value));
            o.Str("type", "integer").Raw("enum", a.End());
            break;
        }
        case FieldType::Int:
            o.Str("type", "integer").Int("minimum", f.min).Int("maximum", f.max);
            if (f.step > 1 && f.min % f.step == 0) o.Int("multipleOf", f.step);
            break;
    }
    if (*f.unit) o.Str("x-unit", f.unit);
    o.Str("x-group", f.group);
    if (f.earlyRead) o.Bool("x-earlyRead", true);
    return o.End();
}

std::string WeaponSchema(bool mystery) {
    auto range = [](int64_t lo, int64_t hi) { return jm::Obj().Str("type", "integer").Int("minimum", lo).Int("maximum", hi).End(); };
    jm::Obj p;
    if (!mystery) p.Raw("ammo", range(kAmmoMin, kAmmoMax));
    p.Raw("crate", range(kCrateMin, kCrateMax));
    if (!mystery) p.Raw("delay", range(kDelayMin, kDelayMax));
    return jm::Obj().Str("type", "object").Bool("additionalProperties", false).Raw("properties", p.End()).End();
}

std::string SettingSchema(const SettingDecl& s) {
    jm::Obj o;
    o.Str("title", s.label);
    if (!s.help.empty()) o.Str("description", s.help);
    switch (s.type) {
        case SettingType::Int:
            o.Str("type", "integer").Int("minimum", s.min).Int("maximum", s.max);
            if (s.step > 1 && s.min % s.step == 0) o.Int("multipleOf", s.step);
            if (!s.unit.empty()) o.Str("x-unit", s.unit);
            break;
        case SettingType::Bool: o.Str("type", "boolean"); break;
        case SettingType::Enum: {
            jm::Arr a;
            for (const auto& x : s.options) a.Str(x);
            o.Str("type", "string").Raw("enum", a.End());
            break;
        }
    }
    o.Raw("default", LitJson(s.def));
    return o.End();
}
}  // namespace

namespace {
std::string BuildSchema(const Registry* regp) {
    static const Registry kEmpty;
    const Registry& reg = regp ? *regp : kEmpty;
    jm::Arr modes;
    for (const Mode& m : reg.modes)
        if (m.available) modes.Str(m.id);
    size_t nf = 0, nw = 0;
    const Field* fs = Fields(&nf);
    const Weapon* ws = Weapons(&nw);
    jm::Obj scheme;
    for (size_t i = 0; i < nf; ++i)
        if (fs[i].editable) scheme.Raw(fs[i].name, FieldSchema(fs[i]));
    jm::Obj weapons;
    weapons.Raw("*", WeaponSchema(false));
    for (size_t i = 0; i < nw; ++i) weapons.Raw(ws[i].key, WeaponSchema(ws[i].kind == WeaponKind::Mystery));
    jm::Obj mods;
    for (const ModEntry& m : regp ? reg.mods : std::vector<ModEntry>{}) {
        if (!m.enabled) continue;
        const auto decls = reg.MatchSettings(m.id);
        if (decls.empty()) continue;
        jm::Obj p;
        for (const SettingDecl* s : decls) p.Raw(s->key, SettingSchema(*s));
        mods.Raw(m.id, jm::Obj().Str("type", "object").Bool("additionalProperties", false).Raw("properties", p.End()).End());
    }
    jm::Obj props;
    props.Raw("format", jm::Obj().Str("const", kFormat).End())
        .Raw("name", jm::Obj().Str("type", "string").Int("maxLength", kMaxNameChars).End())
        .Raw("note", jm::Obj().Str("type", "string").Int("maxLength", kMaxNoteChars).End())
        .Raw("mode", regp ? jm::Obj().Str("description", "vanilla/<style>, scheme/<style> or <mod>/<mode>").Raw("enum", modes.End()).End()
                          : jm::Obj()
                                .Str("description", "A mode id of the machine's registry: vanilla/<style>, scheme/<style> or <mod>/<mode>")
                                .Str("type", "string")
                                .Str("pattern", "^(vanilla/|scheme/|[a-z0-9][a-z0-9_-]{0,63}/)[A-Za-z0-9._-]+$")
                                .End())
        .Raw("scheme", jm::Obj().Str("type", "object").Bool("additionalProperties", false).Raw("properties", scheme.End()).End())
        .Raw("weapons", jm::Obj().Str("type", "object").Bool("additionalProperties", false).Raw("properties", weapons.End()).End())
        .Raw("teams", jm::Obj()
                          .Str("description", "worms per team (start order) and the safe-spawn solver; at most 16 worms in all, 32 with slots 32 (docs/rules.md)")
                          .Str("type", "object")
                          .Bool("additionalProperties", false)
                          .Raw("properties",
                               jm::Obj()
                                   .Raw("worms", R"J({"description":"1..8 for every team, or up to 4 entries 0..8 (0 keeps the lobby's count)","oneOf":[{"type":"integer","minimum":1,"maximum":8},{"type":"array","minItems":1,"maxItems":4,"items":{"type":"integer","minimum":0,"maximum":8}}]})J")
                                   .Raw("spawns", R"({"description":"safe (default) solves every spawn; engine keeps the game's own","enum":["safe","engine"]})")
                                   .Raw("slots", R"J({"description":"the worm slots: 16 (default) or 32 (four teams of 8; every player needs Melange 0.20)","enum":[16,32]})J")
                                   .End())
                          .End())
        .Raw("mods", regp ? jm::Obj().Str("type", "object").Bool("additionalProperties", false).Raw("properties", mods.End()).End()
                          : jm::Obj()
                                .Str("description", "mod id -> {match setting key: value}; the keys and ranges are the mods' own (spice.json)")
                                .Str("type", "object")
                                .Raw("additionalProperties",
                                     jm::Obj().Str("type", "object").Raw("additionalProperties", R"({"type":["integer","boolean","string"]})").End())
                                .End());
    return jm::Obj()
        .Str("$schema", "https://json-schema.org/draft/2020-12/schema")
        .Str("title", regp ? "melange-rules-1 (this machine's registry)" : "melange-rules-1 (authoring form; docs/rules.md)")
        .Str("type", "object")
        .Raw("required", jm::Arr().Str("format").Str("mode").End())
        .Raw("properties", props.End())
        .Raw("patternProperties", jm::Obj().Raw("^x-", "{}").End())
        .Bool("additionalProperties", false)
        .End();
}
}  // namespace

std::string Schema(const Registry& reg) { return BuildSchema(&reg); }
std::string StaticSchema() { return BuildSchema(nullptr); }

}  // namespace melange::rules
