#include "rules/apply_plan.h"

#include <cctype>
#include <climits>
#include <cstdio>
#include <cstring>

#include "tools/json_read.h"

namespace melange::rules {
namespace {
struct Slot {
    const char* field;
    uint32_t off, size;
};
// SchemeData's scalars (ld-01, docs/rules-re.md section 0). Permanent (+0x170) and Lock are never written.
constexpr Slot kSlots[] = {
    {"WindMaxStrength", 0x18, 4}, {"ArtileryMode", 0x10c, 4}, {"TeleportIn", 0x110, 4}, {"Wins", 0x114, 4},
    {"WormSelect", 0x118, 4}, {"WormHealth", 0x11c, 4}, {"RoundTime", 0x120, 4}, {"TurnTime", 0x124, 4},
    {"Objects", 0x128, 4}, {"RandomCrateChancePerTurn", 0x12c, 4}, {"MysteryChance", 0x130, 4},
    {"WeaponChance", 0x134, 4}, {"UtilityChance", 0x138, 4}, {"HealthChance", 0x13c, 4}, {"HealthInCrates", 0x140, 4},
    {"Stockpiling", 0x144, 4}, {"SuddenDeath", 0x148, 4}, {"WaterSpeed", 0x14c, 4}, {"DisplayTime", 0x150, 4},
    {"LandTime", 0x154, 4}, {"RopeTime", 0x158, 4}, {"FallDamage", 0x15c, 4}, {"HotSeat", 0x160, 4},
    {"Special", 0x164, 4}, {"MineFuse", 0x168, 4}, {"HelpPanelDelay", 0x16c, 4}, {"TelepadsOn", 0x171, 1},
    {"MineFactoryOn", 0x172, 1},
};

uint64_t Fnv(const void* p, size_t n, uint64_t h) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}

// A string the chunk may quote: letters, digits, '.' and '_' (style keys, AssistedShot.* keys), 1-64 characters.
bool SafeKey(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_') return false;
    return true;
}

bool Fail(std::string* why, const std::string& w) {
    if (why) *why = w;
    return false;
}
}  // namespace

bool ScalarOffset(std::string_view field, uint32_t* off, uint32_t* size) {
    for (const Slot& s : kSlots)
        if (field == s.field) {
            if (off) *off = s.off;
            if (size) *size = s.size;
            return true;
        }
    return false;
}

int32_t SchemeImage::I32(uint32_t off) const {
    int32_t v = 0;
    if (off + 4 <= kSchemeSize) memcpy(&v, raw.data() + off, 4);
    return v;
}

void SchemeImage::SetI32(uint32_t off, int32_t v) {
    if (off + 4 <= kSchemeSize) memcpy(raw.data() + off, &v, 4);
}

uint64_t SchemeFnv(const SchemeImage& s) {
    uint64_t h = Fnv(s.name.data(), s.name.size(), 0xcbf29ce484222325ull);
    h = Fnv(s.raw.data() + 0x18, 4, h);
    h = Fnv(s.raw.data() + 0x10c, 0x170 - 0x10c, h);
    h = Fnv(s.raw.data() + 0x171, 2, h);
    const int32_t none[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
    for (int i = 0; i < kWeaponCount; ++i) h = Fnv(s.has[i] ? s.w[i].data() : none, 12, h);
    return h;
}

std::string Hex16(uint64_t v) {
    char b[17];
    snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
}

bool MakePlan(std::string_view resolvedJson, Plan* out, std::string* why) {
    json::Value doc;
    json::Error err;
    if (!json::Parse(resolvedJson, &doc, &err) || !doc.IsObject()) return Fail(why, "not a JSON object");
    const json::Value* r = doc.Get("resolved");
    if (!r || !r->IsInteger() || r->number != 1) return Fail(why, "not a resolved document (\"resolved\": 1)");
    Plan p;
    const json::Value* mode = doc.Get("mode");
    const json::Value* name = doc.Get("schemeName");
    if (!mode || !mode->IsString()) return Fail(why, "mode is missing");
    if (!name || !name->IsString() || !SafeKey(name->string)) return Fail(why, "schemeName is missing or not a style key");
    p.mode = mode->string;
    p.schemeName = name->string;

    const json::Value* sc = doc.Get("scheme");
    if (!sc || !sc->IsObject()) return Fail(why, "scheme is missing");
    size_t nf = 0;
    const Field* fs = Fields(&nf);
    for (const auto& [k, v] : sc->members)
        if (!FindField(k)) return Fail(why, "scheme." + k + " is not a catalog field");
    for (size_t i = 0; i < nf; ++i) {
        const Field& f = fs[i];
        const json::Value* v = sc->Get(f.name);
        if (!v) continue;
        if (!f.editable) return Fail(why, std::string("scheme.") + f.name + " is not editable");
        if (f.type == FieldType::StrEnum) {
            if (!v->IsString() || !SafeKey(v->string)) return Fail(why, std::string("scheme.") + f.name + " must be a key");
            std::string w;
            if (!CheckStr(f, v->string, &w)) return Fail(why, std::string("scheme.") + f.name + ": " + w);
            p.assisted = v->string;
            continue;
        }
        PlanScalar s;
        s.field = &f;
        if (!ScalarOffset(f.name, &s.off, &s.size)) return Fail(why, std::string("scheme.") + f.name + " has no known offset");
        if (f.type == FieldType::Bool) {
            if (!v->IsBool()) return Fail(why, std::string("scheme.") + f.name + " must be true or false");
            s.value = v->boolean ? 1 : 0;
        } else {
            if (!v->IsInteger()) return Fail(why, std::string("scheme.") + f.name + " must be an integer");
            std::string w;
            if (!CheckInt(f, static_cast<int64_t>(v->number), &w)) return Fail(why, std::string("scheme.") + f.name + ": " + w);
            s.value = static_cast<int32_t>(v->number);
        }
        p.scalars.push_back(s);
    }

    const json::Value* wv = doc.Get("weapons");
    if (!wv || !wv->IsObject()) return Fail(why, "weapons is missing");
    size_t nw = 0;
    const Weapon* ws = Weapons(&nw);
    if (nw != static_cast<size_t>(kWeaponCount)) return Fail(why, "the weapon catalog is not 58 entries");
    if (wv->members.size() != nw) return Fail(why, "weapons must hold all 58 entries");
    for (size_t i = 0; i < nw; ++i) {
        const json::Value* e = wv->Get(ws[i].key);
        if (!e || !e->IsArray() || e->items.size() != 3) return Fail(why, std::string("weapons.") + ws[i].key + " must be [ammo, crate, delay]");
        static const char* kWhich[3] = {"ammo", "crate", "delay"};
        for (int k = 0; k < 3; ++k) {
            const json::Value& x = e->items[k];
            if (!x.IsInteger() || x.number < -1000 || x.number > 1000)
                return Fail(why, std::string("weapons.") + ws[i].key + "." + kWhich[k] + " must be an integer");
            p.weapons[i][k] = static_cast<int32_t>(x.number);
        }
    }
    *out = std::move(p);
    return true;
}

std::string ScalarChunk(const Plan& p) {
    std::string s = "local lock, s = EditContainer(\"GM.SchemeData\")\n";
    if (SafeKey(p.schemeName)) s += "s.Name = \"" + p.schemeName + "\"\n";
    for (const PlanScalar& x : p.scalars) {
        s += "s.";
        s += x.field->name;
        if (x.field->type == FieldType::Bool) s += x.value ? " = true\n" : " = false\n";
        else s += " = " + std::to_string(x.value) + "\n";
    }
    if (SafeKey(p.assisted)) s += "s.AssistedShotLevel = \"" + p.assisted + "\"\n";
    s += "CloseContainer(lock)\n";
    return s;
}

SchemeImage Expected(const SchemeImage& before, const Plan& p) {
    SchemeImage e = before;
    e.name = p.schemeName;
    if (!p.assisted.empty()) e.assisted = p.assisted;
    for (const PlanScalar& x : p.scalars) {
        if (x.size == 1) e.raw[x.off] = static_cast<uint8_t>(x.value);
        else e.SetI32(x.off, x.value);
    }
    for (int i = 0; i < kWeaponCount; ++i) {
        e.w[i] = p.weapons[i];
        e.has[i] = true;
    }
    return e;
}

std::vector<std::string> Changes(const SchemeImage& before, const SchemeImage& after) {
    std::vector<std::string> out;
    if (before.name != after.name) out.push_back("Name " + before.name + "->" + after.name);
    if (before.assisted != after.assisted) out.push_back("AssistedShotLevel " + before.assisted + "->" + after.assisted);
    for (const Slot& s : kSlots) {
        const int32_t a = s.size == 1 ? before.raw[s.off] : before.I32(s.off);
        const int32_t b = s.size == 1 ? after.raw[s.off] : after.I32(s.off);
        if (a != b) out.push_back(std::string(s.field) + " " + std::to_string(a) + "->" + std::to_string(b));
    }
    size_t nw = 0;
    const Weapon* ws = Weapons(&nw);
    static const char* kWhich[3] = {"ammo", "crate", "delay"};
    for (size_t i = 0; i < nw && i < static_cast<size_t>(kWeaponCount); ++i) {
        if (before.has[i] != after.has[i]) {
            out.push_back(std::string(ws[i].key) + (after.has[i] ? " ref set" : " ref cleared"));
            continue;
        }
        for (int k = 0; k < 3; ++k)
            if (before.w[i][k] != after.w[i][k])
                out.push_back(std::string(ws[i].key) + "." + kWhich[k] + " " + std::to_string(before.w[i][k]) + "->" +
                              std::to_string(after.w[i][k]));
    }
    return out;
}

std::vector<std::string> EarlyReadChanges(const SchemeImage& before, const Plan& p) {
    std::vector<std::string> out;
    for (const PlanScalar& x : p.scalars) {
        if (!x.field->earlyRead) continue;
        const int32_t a = x.size == 1 ? before.raw[x.off] : before.I32(x.off);
        if (a != x.value) out.push_back(std::string(x.field->name) + " " + std::to_string(a) + "->" + std::to_string(x.value));
    }
    return out;
}

}  // namespace melange::rules
