// The rules document melange-rules-1: validation, resolution, canonical JSON and the hash (docs/rules.md). Pure.
#include "rules/doc.h"

#include <algorithm>
#include <cctype>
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
const AiCatalog* Registry::FindAi(std::string_view mod) const {
    for (const AiCatalog& c : ai)
        if (c.mod == mod) return &c;
    return nullptr;
}
const AiPersonaDecl* AiCatalog::FindPersona(std::string_view id) const {
    for (const AiPersonaDecl& p : decl.personas)
        if (p.id == id) return &p;
    return nullptr;
}
bool AiCatalog::HasLevel(int level) const {
    for (const AiLevelDecl& l : decl.levels)
        if (l.level == level) return true;
    return false;
}
const std::string& AiEntry::Brain() const {
    static const std::string kDef = kDefaultBrain;
    return brain.empty() ? kDef : brain;
}
bool ValidPlayerKey(std::string_view k) {
    if (k.empty() || k.size() > 32) return false;
    for (unsigned char c : k)
        if (!(std::isalnum(c) || c == ':' || c == '_' || c == '.' || c == '-')) return false;
    return true;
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
namespace {
constexpr const char* kTeamsKeys = "worms, spawns, slots, max, sides, ai, takeover";

// An integer member of an object: absent (`*present` false), or a whole number within lo..hi (else type / range).
bool IntIn(const Value& obj, const char* key, const std::string& path, int64_t lo, int64_t hi, bool required, const char* what,
           Out& o, int64_t* out, bool* present = nullptr) {
    const Value* v = obj.Get(key);
    if (present) *present = v != nullptr;
    const std::string p = path + "." + key;
    if (!v) {
        if (required) o.Add(p, "type", p + " is required: " + what);
        return !required;
    }
    if (!v->IsInteger()) {
        o.Add(p, "type", p + " must be a whole number: " + what);
        return false;
    }
    if (v->number < static_cast<double>(lo) || v->number > static_cast<double>(hi)) {
        o.Range(p, p + " must be " + std::to_string(lo) + " to " + std::to_string(hi) + ": " + what, lo, hi);
        return false;
    }
    *out = static_cast<int64_t>(v->number);
    return true;
}

bool ParseSides(const Value& v, const std::string& path, TeamsSpec* t, Out& o) {
    if (!v.IsArray()) {
        o.Add(path, "type", path + " must be an array of up to 4 sides, each a list of player keys (offline: team numbers 1-4)");
        return false;
    }
    if (v.items.size() > static_cast<size_t>(kMaxSides)) {
        o.Add(path, "too_many_sides", path + " has " + std::to_string(v.items.size()) + " sides; there are at most 4 (the game's alliance colours)");
        return false;
    }
    bool ok = true, anyNum = false, anyStr = false;
    std::set<std::string> seen;
    for (size_t i = 0; i < v.items.size(); ++i) {
        const Value& side = v.items[i];
        const std::string sp = path + "[" + std::to_string(i) + "]";
        if (!side.IsArray() || side.items.empty() || side.items.size() > 4) {
            o.Range(sp, sp + " must be a list of 1 to 4 player keys (offline: team numbers 1-4)", 1, 4);
            ok = false;
            continue;
        }
        std::vector<std::string> keys;
        for (size_t j = 0; j < side.items.size(); ++j) {
            const Value& k = side.items[j];
            const std::string kp = sp + "[" + std::to_string(j) + "]";
            std::string key;
            if (k.IsString()) {
                if (!ValidPlayerKey(k.string)) {
                    o.Add(kp, "type", kp + " must be a player key such as \"ST:dbba0\" (1-32 of A-Z a-z 0-9 : _ . -)");
                    ok = false;
                    continue;
                }
                key = k.string;
                anyStr = true;
            } else if (k.IsInteger()) {
                if (k.number < 1 || k.number > 4) {
                    o.Range(kp, kp + " must be a frontend team number 1 to 4", 1, 4);
                    ok = false;
                    continue;
                }
                key = std::to_string(static_cast<int>(k.number));
                anyNum = true;
            } else {
                o.Add(kp, "type", kp + " must be a player key (online) or a team number 1-4 (offline)");
                ok = false;
                continue;
            }
            if (!seen.insert(key).second) {
                o.Add(kp, "duplicate_key", kp + ": " + key + " is on more than one side (or listed twice)");
                ok = false;
                continue;
            }
            keys.push_back(key);
        }
        t->sides.push_back(std::move(keys));
    }
    if (anyNum && anyStr) {
        o.Add(path, "type", path + " mixes player keys and team numbers: use keys online, team numbers offline");
        ok = false;
    }
    t->sidesNumeric = anyNum && !anyStr;
    if (ok)
        for (auto& keys : t->sides) {
            if (t->sidesNumeric) std::sort(keys.begin(), keys.end(), [](const std::string& a, const std::string& b) { return std::stoi(a) < std::stoi(b); });
            else std::sort(keys.begin(), keys.end());
        }
    return ok;
}

bool ParseAi(const Value& v, const std::string& path, TeamsSpec* t, Out& o) {
    if (!v.IsArray()) {
        o.Add(path, "type", path + " must be an array of AI teams");
        return false;
    }
    if (v.items.size() > 8) {
        o.Add(path, "too_many_teams", path + " has " + std::to_string(v.items.size()) + " AI teams; a match has at most 8 teams");
        return false;
    }
    bool ok = true;
    static const char* kKeys[] = {"name", "owner", "level", "persona", "seed", "worms", "side", "brain", "seat"};
    for (size_t i = 0; i < v.items.size(); ++i) {
        const Value& e = v.items[i];
        const std::string ep = path + "[" + std::to_string(i) + "]";
        if (!e.IsObject()) {
            o.Add(ep, "type", ep + " must be an object {name, level, persona, seed, worms[, owner, side, brain]}");
            ok = false;
            continue;
        }
        bool eok = true;
        for (const auto& [k, x] : e.members)
            if (std::none_of(std::begin(kKeys), std::end(kKeys), [&](const char* a) { return k == a; })) {
                o.Add(ep + "." + k, "unknown_field", "'" + k + "' is not an AI team field (name, owner, level, persona, seed, worms, side, brain, seat)");
                eok = false;
            }
        AiEntry a;
        const Value* nm = e.Get("name");
        if (!nm || !nm->IsString()) {
            o.Add(ep + ".name", "type", ep + ".name is required: the team's name, 1-31 bytes");
            eok = false;
        } else if (nm->string.empty() || nm->string.size() > kMaxAiNameBytes || !NoControl(nm->string)) {
            o.Range(ep + ".name", ep + ".name must be 1-31 bytes, no line breaks", 1, static_cast<int64_t>(kMaxAiNameBytes));
            eok = false;
        } else {
            a.name = nm->string;
        }
        int64_t n = 0;
        bool present = false;
        if (IntIn(e, "level", ep, kAiMinLevel, kAiMaxLevel, true, "1-5 mirror the stock CPU levels, 6 is God", o, &n)) a.level = static_cast<int>(n);
        else eok = false;
        if (IntIn(e, "seed", ep, 0, kMaxAiSeed, true, "the team's seed, below 2^24", o, &n)) a.seed = n;
        else eok = false;
        if (IntIn(e, "worms", ep, 1, 8, true, "the team's worms", o, &n)) a.worms = static_cast<int>(n);
        else eok = false;
        if (IntIn(e, "side", ep, 1, kMaxSides, false, "the side (alliance) it plays on; absent = a side of its own", o, &n, &present)) {
            if (present) a.side = static_cast<int>(n);
        } else {
            eok = false;
        }
        const Value* pv = e.Get("persona");
        if (!pv || !pv->IsString()) {
            o.Add(ep + ".persona", "type", ep + ".persona is required: a persona id of the brain mod's aiCatalog");
            eok = false;
        } else {
            a.persona = pv->string;
        }
        if (const Value* ov = e.Get("owner")) {
            if (!ov->IsString() || !ValidPlayerKey(ov->string)) {
                o.Add(ep + ".owner", "ai_owner", ep + ".owner must be a lobby member's player key such as \"ST:dbba0\"");
                eok = false;
            } else {
                a.owner = ov->string;
            }
        }
        if (const Value* sv = e.Get("seat")) {
            if (!sv->IsBool()) {
                o.Add(ep + ".seat", "type", ep + ".seat must be true or false");
                eok = false;
            } else if (sv->boolean && a.side) {
                o.Add(ep + ".side", "seat_side", ep + " plays its player's own team: it has no side of its own");
                eok = false;
            } else {
                a.seat = sv->boolean;
            }
        }
        if (const Value* bv = e.Get("brain")) {
            bool idOk = bv->IsString() && !bv->string.empty() && bv->string.size() <= 64;
            if (idOk)
                for (unsigned char c : bv->string) idOk = idOk && (std::islower(c) || std::isdigit(c) || c == '_' || c == '-');
            if (!idOk) {
                o.Add(ep + ".brain", "type", ep + ".brain must be a mod id (default \"mentat\")");
                eok = false;
            } else if (bv->string != kDefaultBrain) {
                a.brain = bv->string;   // the default resolves to absent
            }
        }
        if (eok) t->ai.push_back(std::move(a));
        ok = ok && eok;
    }
    return ok;
}

bool ParseTakeover(const Value& v, const std::string& path, TeamsSpec* t, Out& o) {
    if (!v.IsObject()) {
        o.Add(path, "type", path + " must be an object {on, level, afkTurns}");
        return false;
    }
    bool ok = true;
    for (const auto& [k, x] : v.members)
        if (k != "on" && k != "level" && k != "afkTurns") {
            o.Add(path + "." + k, "unknown_field", "'" + k + "' is not a takeover field (on, level, afkTurns)");
            ok = false;
        }
    TakeoverSpec s;
    if (const Value* on = v.Get("on")) {
        if (!on->IsBool()) {
            o.Add(path + ".on", "type", path + ".on must be true or false");
            ok = false;
        } else {
            s.on = on->boolean;
        }
    }
    int64_t n = 0;
    bool present = false;
    if (IntIn(v, "level", path, kAiMinLevel, kAiMaxLevel, false, "the level a taken seat plays at (default 3)", o, &n, &present)) {
        if (present) s.level = static_cast<int>(n);
    } else {
        ok = false;
    }
    if (IntIn(v, "afkTurns", path, 1, kMaxAfkTurns, false, "idle own turns before an AFK takeover (default 2)", o, &n, &present)) {
        if (present) s.afkTurns = static_cast<int>(n);
    } else {
        ok = false;
    }
    if (ok) t->takeover = s;
    return ok;
}

// The counts a document alone can check: AI teams plus the humans its sides name (at least 1) against max, and the sides
// in use once there are more than 4 teams.
bool CheckRosterCounts(const TeamsSpec& t, Out& o) {
    const size_t extra = ExtraAiTeams(t.ai);
    if (!extra) return true;
    size_t humans = 0;
    for (const auto& s : t.sides) humans += s.size();
    const size_t teams = extra + (humans < 1 ? 1 : humans);
    if (teams > static_cast<size_t>(t.max)) {
        o.Add("teams.ai", "too_many_teams",
              "teams.ai: " + std::to_string(extra) + " AI team(s) and " + std::to_string(humans < 1 ? 1 : humans) +
                  " human team(s) are more than teams.max (" + std::to_string(t.max) + (t.max == 4 ? ", the default; max 8 allows 8)" : ")"));
        return false;
    }
    if (teams > 4) {
        std::set<int> used;
        for (size_t i = 0; i < t.sides.size(); ++i) used.insert(static_cast<int>(i) + 1);
        size_t own = t.sides.empty() ? 1 : 0;   // no sides: the humans are at least one side
        for (const AiEntry& a : t.ai) {
            if (a.seat) continue;
            if (a.side) used.insert(a.side);
            else ++own;
        }
        if (used.size() + own > static_cast<size_t>(kMaxSides)) {
            o.Add("teams.sides", "too_many_sides",
                  "teams: " + std::to_string(used.size() + own) + " sides with more than 4 teams; at most 4 (give AI teams a side 1-4)");
            return false;
        }
    }
    return true;
}
}  // namespace

size_t ExtraAiTeams(const std::vector<AiEntry>& ai) {
    return static_cast<size_t>(std::count_if(ai.begin(), ai.end(), [](const AiEntry& a) { return !a.seat; }));
}

bool ParseTeams(const json::Value& tv, TeamsSpec* out, std::vector<Problem>* problems) {
    Out o{problems};
    if (!tv.IsObject()) {
        o.Add("teams", "type", "teams must be an object (worms, spawns, slots, max, sides, ai, takeover)");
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
        } else if (k == "max") {
            if (v.IsInteger() && (v.number == 4 || v.number == 8)) {
                t.max = static_cast<int>(v.number);
            } else {
                o.Enum(path, path + " must be 4 or 8 (the teams a match may have; 8 needs Melange 0.21's 8-team layer)", {"4", "8"});
                ok = false;
            }
        } else if (k == "sides") {
            ok = ParseSides(v, path, &t, o) && ok;
        } else if (k == "ai") {
            ok = ParseAi(v, path, &t, o) && ok;
        } else if (k == "takeover") {
            ok = ParseTakeover(v, path, &t, o) && ok;
        } else {
            o.Add(path, "unknown_field", "'" + k + "' is not a teams field (" + std::string(kTeamsKeys) + ")");
            ok = false;
        }
    }
    t.anyWorms = haveWorms && (t.worms[0] || t.worms[1] || t.worms[2] || t.worms[3]);
    if (ok) ok = CheckRosterCounts(t, o);
    if (ok && out) *out = t;
    return ok;
}

std::string TeamsCanonical(const TeamsSpec& t) {
    if (t.spawns == "engine" && !t.anyWorms && t.slots == 16 && !t.HasRoster()) return "";   // a no-op member resolves to absent
    // Members in byte order: ai, max, sides, slots, spawns, takeover, worms. Every 0.21 member is absent when unused, so a
    // 0.20 member writes exactly its 0.20 bytes.
    std::string c = "{";
    if (!t.ai.empty()) {
        c += "\"ai\":[";
        for (size_t i = 0; i < t.ai.size(); ++i) {
            const AiEntry& a = t.ai[i];
            c += i ? ",{" : "{";
            if (!a.brain.empty()) c += "\"brain\":" + Quote(a.brain) + ",";
            c += "\"level\":" + std::to_string(a.level) + ",\"name\":" + Quote(a.name);
            if (!a.owner.empty()) c += ",\"owner\":" + Quote(a.owner);
            c += ",\"persona\":" + Quote(a.persona);
            if (a.seat) c += ",\"seat\":true";
            c += ",\"seed\":" + std::to_string(a.seed);
            if (a.side) c += ",\"side\":" + std::to_string(a.side);
            c += ",\"worms\":" + std::to_string(a.worms) + "}";
        }
        c += "],";
    }
    if (t.max != 4) c += "\"max\":" + std::to_string(t.max) + ",";
    if (!t.sides.empty()) {
        c += "\"sides\":[";
        for (size_t i = 0; i < t.sides.size(); ++i) {
            c += i ? ",[" : "[";
            for (size_t j = 0; j < t.sides[i].size(); ++j) c += (j ? "," : "") + (t.sidesNumeric ? t.sides[i][j] : Quote(t.sides[i][j]));
            c += "]";
        }
        c += "],";
    }
    if (t.slots == 32) c += "\"slots\":32,";
    c += "\"spawns\":" + Quote(t.spawns);
    if (t.takeover.on)
        c += ",\"takeover\":{\"afkTurns\":" + std::to_string(t.takeover.afkTurns) + ",\"level\":" + std::to_string(t.takeover.level) + ",\"on\":true}";
    if (t.anyWorms)
        c += ",\"worms\":[" + std::to_string(t.worms[0]) + "," + std::to_string(t.worms[1]) + "," + std::to_string(t.worms[2]) + "," +
             std::to_string(t.worms[3]) + "]";
    return c + "}";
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

    // Teams: worms per team (1..8, at most 16 in all: teams::Plan clamps) and the safe-spawn solver; Melange 0.21's roster
    // (ai, sides, max, takeover) is checked against the brain mods' aiCatalog here.
    std::string teamsCanon;   // the canonical member; empty = absent
    std::set<std::string> brains;   // the brain mods the roster needs (deps)
    if (const Value* tv = doc.Get("teams")) {
        TeamsSpec t;
        if (ParseTeams(*tv, &t, &problems)) {
            bool rosterOk = true;
            auto brain = [&](const std::string& id, const std::string& path) -> const AiCatalog* {
                const AiCatalog* c = reg.FindAi(id);
                if (!c && reg.aiWaived) return nullptr;   // the game's own AI plays the roster: no catalogue to check against
                if (!c) {
                    o.Add(path, "ai_unavailable", path + ": no enabled mod '" + id + "' with an aiCatalog (AI teams need the brain mod on every machine)");
                    rosterOk = false;
                    return nullptr;
                }
                brains.insert(id);
                return c;
            };
            for (size_t i = 0; i < t.ai.size(); ++i) {
                const AiEntry& a = t.ai[i];
                const std::string ep = "teams.ai[" + std::to_string(i) + "]";
                const AiCatalog* c = brain(a.Brain(), a.brain.empty() ? ep : ep + ".brain");
                if (!c) continue;
                if (!c->FindPersona(a.persona)) {
                    std::vector<std::string> ids;
                    for (const AiPersonaDecl& p : c->decl.personas) ids.push_back(p.id);
                    o.Enum(ep + ".persona", ep + ".persona must be one of " + c->mod + "'s personas: " + Join(ids), ids);
                    rosterOk = false;
                }
                if (!c->HasLevel(a.level)) {
                    std::vector<std::string> lv;
                    for (const AiLevelDecl& l : c->decl.levels) lv.push_back(std::to_string(l.level));
                    o.Enum(ep + ".level", ep + ".level must be one of " + c->mod + "'s levels: " + Join(lv), lv);
                    rosterOk = false;
                }
            }
            if (t.takeover.on) {
                if (const AiCatalog* c = brain(kDefaultBrain, "teams.takeover"); c && !c->HasLevel(t.takeover.level)) {
                    std::vector<std::string> lv;
                    for (const AiLevelDecl& l : c->decl.levels) lv.push_back(std::to_string(l.level));
                    o.Enum("teams.takeover.level", "teams.takeover.level must be one of " + c->mod + "'s levels: " + Join(lv), lv);
                    rosterOk = false;
                }
            }
            if (rosterOk) teamsCanon = TeamsCanonical(t);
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
        for (const auto& id : brains) dep(id);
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
                    // A brain mod at another version is the roster's ack gate code (docs/rules.md, AI teams).
                    o.Add("deps." + id, brains.count(id) ? "ai_unavailable" : "deps",
                          id + " is " + (v.IsString() ? v.string : std::string("?")) + " in the document but " + it->second + " here");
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
// teams.ai: with a registry the persona and level enums are its brain mods' (one oneOf branch per catalogue).
std::string AiSchema(const Registry* regp) {
    auto entry = [](const char* brainSchema, const std::string& persona, const std::string& level, bool needBrain = false) {
        return std::string(R"J({"type":"object","additionalProperties":false,"required":["name","level","persona","seed","worms")J") +
               (needBrain ? ",\"brain\"" : "") + R"J(],"properties":{"name":{"description":"the team's name (invented), 1-31 bytes","type":"string","minLength":1,"maxLength":31},"owner":{"description":"the lobby member key whose machine plays it (offline: absent = this machine)","type":"string","pattern":"^[A-Za-z0-9:_.-]{1,32}$"},"level":)J" +
               level + R"J(,"persona":)J" + persona + R"J(,"seed":{"description":"the team's seed","type":"integer","minimum":0,"maximum":16777215},"worms":{"type":"integer","minimum":1,"maximum":8},"side":{"description":"the side (alliance) 1-4; absent = a side of its own","type":"integer","minimum":1,"maximum":4},"seat":{"description":"true: no team more, this plays its owner's own team (worms and side are the team's)","type":"boolean"},"brain":)J" +
               brainSchema + "}}";
    };
    const std::string head = R"J({"description":"AI teams in roster order (they start after the humans); needs the brain mod on every machine (docs/rules.md, AI teams)","type":"array","maxItems":8,"items":)J";
    if (!regp || regp->ai.empty())
        return head + entry(R"J({"description":"the brain mod (default mentat)","type":"string","pattern":"^[a-z0-9_-]{1,64}$"})J",
                            R"J({"description":"a persona id of the brain mod's aiCatalog","type":"string"})J",
                            R"J({"description":"1-5 mirror the stock CPU levels, 6 is God","type":"integer","minimum":1,"maximum":6})J") +
               "}";
    jm::Arr branches;
    for (const AiCatalog& c : regp->ai) {
        jm::Arr ids, levels;
        for (const AiPersonaDecl& p : c.decl.personas) ids.Str(p.id);
        for (const AiLevelDecl& l : c.decl.levels) levels.Raw(std::to_string(l.level));
        const std::string brain = c.mod == kDefaultBrain ? jm::Obj().Raw("enum", jm::Arr().Str(c.mod).End()).End()
                                                         : jm::Obj().Str("const", c.mod).End();
        branches.Raw(entry(brain.c_str(), jm::Obj().Raw("enum", ids.End()).End(), jm::Obj().Raw("enum", levels.End()).End(), c.mod != kDefaultBrain));
    }
    return head + jm::Obj().Raw("oneOf", branches.End()).End() + "}";
}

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
                          .Str("description", "worms per team (start order), the safe-spawn solver and the AI roster; at most 16 worms in all, 32 with slots 32 (docs/rules.md)")
                          .Str("type", "object")
                          .Bool("additionalProperties", false)
                          .Raw("properties",
                               jm::Obj()
                                   .Raw("worms", R"J({"description":"1..8 for every team, or up to 4 entries 0..8 (0 keeps the lobby's count)","oneOf":[{"type":"integer","minimum":1,"maximum":8},{"type":"array","minItems":1,"maxItems":4,"items":{"type":"integer","minimum":0,"maximum":8}}]})J")
                                   .Raw("spawns", R"({"description":"safe (default) solves every spawn; engine keeps the game's own","enum":["safe","engine"]})")
                                   .Raw("slots", R"J({"description":"the worm slots: 16 (default) or 32 (four teams of 8; every player needs Melange 0.20)","enum":[16,32]})J")
                                   .Raw("max", R"J({"description":"the teams a match may have: 4 (default) or 8 (every player needs Melange 0.21's 8-team layer)","enum":[4,8]})J")
                                   .Raw("sides", R"J({"description":"up to 4 sides (alliances), each a list of human player keys (online, ST:dbba0) or frontend team numbers 1-4 (offline)","type":"array","maxItems":4,"items":{"type":"array","minItems":1,"maxItems":4,"items":{"oneOf":[{"type":"string","pattern":"^[A-Za-z0-9:_.-]{1,32}$"},{"type":"integer","minimum":1,"maximum":4}]}}})J")
                                   .Raw("ai", AiSchema(regp))
                                   .Raw("takeover", R"J({"description":"seat takeover: an AI plays a disconnected or AFK human's seat (needs the brain mod on every machine)","type":"object","additionalProperties":false,"properties":{"on":{"type":"boolean"},"level":{"description":"the level a taken seat plays at (default 3)","type":"integer","minimum":1,"maximum":6},"afkTurns":{"description":"idle own turns before an AFK takeover (default 2)","type":"integer","minimum":1,"maximum":10}}})J")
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
