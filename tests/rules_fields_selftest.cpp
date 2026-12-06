// Offline self-test of the Rules field catalog (src/rules/fields.*): the catalog's shape, and that every game style we
// know validates against it: the 18 built-in styles of LOCAL.XOM (tests/fixtures/rules/local-schemes.json, made by
// scripts/rules-dump-schemes.py) and the Kanly, Kanly Melee and Sandworms scheme files (resolved over their base).
// `rules_fields_selftest --markdown` prints the generated block of docs/rules-fields.md; the test checks the file holds
// exactly that block. Exit code 0 = all passed.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "rules/fields.h"
#include "tools/json_read.h"

using namespace melange::rules;
namespace js = melange::json;

namespace {
int g_checks = 0, g_failed = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    printf("FAIL: %s\n", what.c_str());
}

const std::string kRoot = MELANGE_SOURCE_DIR;
std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

bool Load(const std::string& rel, js::Value* v) {
    js::Error e;
    if (js::ParseFile(Widen(kRoot + "/" + rel), v, &e)) return true;
    printf("cannot read %s: %d:%d %s\n", rel.c_str(), e.line, e.col, e.text.c_str());
    return false;
}

// ---------------------------------------------------------------- the generated documentation block
const char* kBegin = "<!-- BEGIN GENERATED (rules_fields_selftest --markdown) -->";
const char* kEnd = "<!-- END GENERATED -->";

std::string Range(const Field& f) {
    char b[96];
    switch (f.type) {
        case FieldType::Bool: return "true, false";
        case FieldType::StrEnum: return "enum";
        case FieldType::Enum: snprintf(b, sizeof b, "%d to %d", f.min, f.max); return b;
        case FieldType::Int:
            if (f.max == f.min) return std::to_string(f.min);
            snprintf(b, sizeof b, "%d to %d", f.min, f.max);
            return b;
    }
    return "";
}
const char* TypeName(FieldType t) {
    switch (t) {
        case FieldType::Int: return "int";
        case FieldType::Bool: return "bool";
        case FieldType::Enum: return "enum";
        case FieldType::StrEnum: return "string enum";
    }
    return "";
}
std::string UsesText(uint8_t u) {
    std::string s;
    for (auto [bit, name] : {std::pair{kUseAmmo, "ammo"}, std::pair{kUseCrate, "crate"}, std::pair{kUseDelay, "delay"}})
        if (u & bit) s += (s.empty() ? "" : ", ") + std::string(name);
    return s;
}
const char* KindName(WeaponKind k) { return k == WeaponKind::Weapon ? "weapon" : k == WeaponKind::Utility ? "utility" : "mystery"; }

std::string Generated() {
    std::ostringstream o;
    size_t nf = 0, nw = 0;
    const Field* fs = Fields(&nf);
    const Weapon* ws = Weapons(&nw);
    o << kBegin << "\n\n### Scheme fields\n\n";
    o << "| Field | Type | Range | Step | Unit | Group | Label | Early read | Editable |\n|---|---|---|---|---|---|---|---|---|\n";
    for (size_t i = 0; i < nf; ++i) {
        const Field& f = fs[i];
        o << "| `" << f.name << "` | " << TypeName(f.type) << " | " << Range(f) << " | "
          << (f.type == FieldType::Int && f.step > 1 ? std::to_string(f.step) : std::string("1")) << " | " << (*f.unit ? f.unit : "") << " | "
          << f.group << " | " << f.label << " | " << (f.earlyRead ? "yes" : "no") << " | " << (f.editable ? "yes" : "no") << " |\n";
    }
    o << "\nValues of the enum fields:\n\n";
    for (size_t i = 0; i < nf; ++i) {
        const Field& f = fs[i];
        if (f.type != FieldType::Enum && f.type != FieldType::StrEnum) continue;
        o << "- `" << f.name << "`: ";
        for (int k = 0; k < f.nOptions; ++k) {
            o << (k ? ", " : "");
            if (f.type == FieldType::Enum)
                o << f.options[k].value << " = " << f.options[k].label;
            else
                o << "`" << f.options[k].key << "` = " << f.options[k].label;
        }
        o << "\n";
    }
    o << "\n### Weapons\n\n";
    o << "| Key | Id | Kind | Panel cell | Values used | Tags |\n|---|---|---|---|---|---|\n";
    for (size_t i = 0; i < nw; ++i) {
        const Weapon& w = ws[i];
        o << "| `" << w.key << "` | " << w.id << " | " << KindName(w.kind) << " | " << (w.cell < 0 ? std::string("none") : std::to_string(w.cell))
          << " | " << UsesText(Uses(w)) << " | " << TagsToString(w.tags) << " |\n";
    }
    o << "\n" << kEnd;
    return o.str();
}

bool ReadFile(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    *out = std::string(std::istreambuf_iterator<char>(f), {});
    return true;
}

// ---------------------------------------------------------------- the catalog itself
void CatalogShape() {
    size_t nf = 0, nw = 0;
    const Field* fs = Fields(&nf);
    const Weapon* ws = Weapons(&nw);
    Check(nf == 29, "29 scheme fields (28 scalars + AssistedShotLevel), got " + std::to_string(nf));
    Check(nw == static_cast<size_t>(kWeaponCount), "58 weapons, got " + std::to_string(nw));

    std::set<std::string> names;
    int editable = 0;
    for (size_t i = 0; i < nf; ++i) {
        const Field& f = fs[i];
        Check(names.insert(f.name).second, std::string("field name unique: ") + f.name);
        Check(f.label && *f.label && f.help && *f.help && f.group && *f.group && f.unit, std::string("field has label, help, group: ") + f.name);
        Check(f.min <= f.max && f.step >= 1, std::string("field bounds sane: ") + f.name);
        if (f.type == FieldType::Enum || f.type == FieldType::StrEnum) {
            Check(f.nOptions >= 2 && f.options, std::string("enum has options: ") + f.name);
            int lo = 1 << 30, hi = -(1 << 30);
            for (int k = 0; k < f.nOptions; ++k) {
                lo = std::min(lo, f.options[k].value), hi = std::max(hi, f.options[k].value);
                Check(f.type == FieldType::StrEnum ? f.options[k].key != nullptr : f.options[k].key == nullptr, std::string("option key matches type: ") + f.name);
            }
            Check(f.type == FieldType::StrEnum || (lo == f.min && hi == f.max), std::string("enum min/max follow the options: ") + f.name);
        }
        editable += f.editable;
        Check(FindField(f.name) == &f, std::string("FindField: ") + f.name);
    }
    Check(editable == 28, "28 editable fields (Special is not), got " + std::to_string(editable));
    Check(FindField("Special") && !FindField("Special")->editable, "Special is listed but not editable");
    Check(!FindField("Name") && !FindField("Permanent") && !FindField("Lock") && !FindField("AssistedShotSettings"), "Name, Permanent, Lock, AssistedShotSettings are not in the catalog");
    // ld-01's read trace: only the HUD wind gauge reads a scalar before the VM; Wins is kept
    // early-read because no traced run reached a round end. Objects and HotSeat are read in Initialise, after the apply.
    {
        std::set<std::string> early;
        for (size_t i = 0; i < nf; ++i)
            if (fs[i].earlyRead) early.insert(fs[i].name);
        Check(early == std::set<std::string>{"Wins", "WindMaxStrength"}, "earlyRead is exactly Wins and WindMaxStrength");
    }

    std::set<int> ids, cells;
    std::set<std::string> keys;
    int counts[3] = {0, 0, 0};
    int tagUse[kTagCount] = {};
    int noCell = 0;
    for (size_t i = 0; i < nw; ++i) {
        const Weapon& w = ws[i];
        Check(keys.insert(w.key).second, std::string("weapon key unique: ") + w.key);
        Check(ids.insert(w.id).second, std::string("weapon id unique: ") + w.key);
        Check(w.tags != 0, std::string("weapon has a tag: ") + w.key);
        Check(w.tags < (1u << kTagCount), std::string("weapon tags are known: ") + w.key);
        for (int t = 0; t < kTagCount; ++t) tagUse[t] += (w.tags >> t) & 1;
        ++counts[static_cast<int>(w.kind)];
        if (w.kind == WeaponKind::Mystery) {
            Check(w.id >= 50 && w.id <= 64 && w.cell == -1, std::string("mystery id 50..64, no cell: ") + w.key);
            Check(std::string(w.key).size() > 7 && std::strcmp(w.key + std::strlen(w.key) - 7, "Mystery") == 0, std::string("mystery key ends in Mystery: ") + w.key);
        } else if (w.kind == WeaponKind::Utility) {
            Check(w.id >= 34 && w.id <= 47, std::string("utility id 34..47: ") + w.key);
        } else {
            Check(w.id >= 1 && w.id <= 29, std::string("weapon id 1..29: ") + w.key);
        }
        if (w.cell < 0) {
            ++noCell;
        } else {
            Check(w.cell <= 41, std::string("cell 0..41: ") + w.key);
            Check(cells.insert(w.cell).second, std::string("cell unique: ") + w.key);
            for (int c : kFreeCells) Check(w.cell != c, std::string("does not take a free cell: ") + w.key);
        }
        Check(FindWeapon(w.key) == &w, std::string("FindWeapon: ") + w.key);
    }
    Check(counts[0] == 29 && counts[1] == 14 && counts[2] == 15, "29 weapons, 14 utilities, 15 mysteries");
    Check(noCell == 4 + 15, "19 entries off the panel (DoubleDamage, CrateShower, CrateSpy, Armour and the 15 mysteries), got " + std::to_string(noCell));
    Check(cells.size() == 39, "39 panel cells in use (42 minus the 3 free ones), got " + std::to_string(cells.size()));
    for (int t = 0; t < kTagCount; ++t) Check(tagUse[t] > 0, std::string("tag used by some weapon: ") + TagName(static_cast<Tag>(1u << t)));

    // the nine tags round trip
    for (int t = 0; t < kTagCount; ++t) {
        Tag back = kTagMelee;
        Check(ParseTag(TagName(static_cast<Tag>(1u << t)), &back) && back == static_cast<Tag>(1u << t), "tag name round trip");
    }
    Check(!ParseTag("fast", nullptr), "unknown tag");
    Check(TagsToString(kTagExplosive | kTagThrown) == "explosive,thrown", "TagsToString");

    // spot checks that the user's example classes hold: melee, airstrikes
    Check(FindWeapon("Airstrike")->tags & kTagAirstrike && FindWeapon("SuperAirstrike")->tags & kTagAirstrike, "airstrikes are tagged airstrike");
    Check(FindWeapon("BaseballBat")->tags & kTagMelee && FindWeapon("FirePunch")->tags & kTagMelee && FindWeapon("Prod")->tags & kTagMelee &&
              FindWeapon("NoMoreNails")->tags & kTagMelee, "the four melee weapons are tagged melee");
    // the values the game uses (ld-01): SkipGo and Surrender are hard-wired; off-panel entries take only crate
    int crateOnly = 0;
    for (size_t i = 0; i < nw; ++i) {
        const uint8_t u = Uses(ws[i]);
        Check(u & kUseCrate, std::string("every entry's crate is used: ") + ws[i].key);
        crateOnly += u == kUseCrate;
    }
    Check(crateOnly == 15 + 4 + 2, "21 crate-only entries (15 mysteries, 4 off-panel utilities, SkipGo, Surrender), got " + std::to_string(crateOnly));
    Check(Uses(*FindWeapon("Bazooka")) == kUseAll && Uses(*FindWeapon("SkipGo")) == kUseCrate && Uses(*FindWeapon("Armour")) == kUseCrate, "Uses of Bazooka, SkipGo, Armour");
    Check(!(FindWeapon("SuperSheep")->tags & kTagMovement) && FindWeapon("Starburst")->tags & kTagMovement, "movement tags the worm's own flight (Starburst), not the Super Sheep's");

    Check(FindWeapon("Bazooka")->cell == 0 && FindWeapon("SelectWorm")->cell == 37 && FindWeapon("Binoculars")->cell == 41, "panel cells of Bazooka, SelectWorm, Binoculars");
}

void CheckerBehaviour() {
    std::string why;
    const Field& tt = *FindField("TurnTime");
    Check(CheckInt(tt, 15000, nullptr) && CheckInt(tt, 5000, nullptr) && CheckInt(tt, 300000, nullptr), "TurnTime accepts 15 s, 5 s, 300 s");
    Check(!CheckInt(tt, 4000, &why) && !why.empty(), "TurnTime refuses 4 s");
    Check(!CheckInt(tt, 15500, nullptr), "TurnTime refuses a value off its 1 s step");
    Check(!CheckInt(tt, -1, nullptr), "TurnTime refuses -1");
    Check(!CheckInt(*FindField("SuddenDeath"), 3, nullptr) && CheckInt(*FindField("SuddenDeath"), 2, nullptr), "SuddenDeath 0..2");
    Check(!CheckInt(*FindField("WaterSpeed"), 0, nullptr) && CheckInt(*FindField("WaterSpeed"), 3, nullptr), "WaterSpeed 1..3");
    Check(CheckInt(*FindField("MineFuse"), -1, nullptr) && !CheckInt(*FindField("MineFuse"), -2, nullptr), "MineFuse -1 and up");
    Check(!CheckInt(*FindField("Special"), 0, &why), "Special is refused even at 0");
    Check(CheckInt(*FindField("TelepadsOn"), 1, nullptr) && !CheckInt(*FindField("TelepadsOn"), 2, nullptr), "bool fields take 0 or 1");
    Check(CheckStr(*FindField("AssistedShotLevel"), "AssistedShot.Pro", nullptr) && !CheckStr(*FindField("AssistedShotLevel"), "Pro", nullptr), "AssistedShotLevel takes the game's strings");
    Check(!CheckStr(*FindField("TurnTime"), "x", nullptr) && !CheckInt(*FindField("AssistedShotLevel"), 1, nullptr), "strings and numbers do not mix");

    const Weapon& baz = *FindWeapon("Bazooka");
    Check(CheckWeaponValue("ammo", baz, -1, nullptr) && CheckWeaponValue("ammo", baz, 99, nullptr) && !CheckWeaponValue("ammo", baz, 100, nullptr) && !CheckWeaponValue("ammo", baz, -2, nullptr), "ammo -1..99");
    Check(CheckWeaponValue("Delay", baz, 20, nullptr) && !CheckWeaponValue("delay", baz, 21, nullptr) && !CheckWeaponValue("delay", baz, -1, nullptr), "delay 0..20, any case");
    Check(CheckWeaponValue("crate", baz, 100, nullptr) && !CheckWeaponValue("crate", baz, 101, nullptr), "crate 0..100");
    Check(!CheckWeaponValue("fuse", baz, 1, &why), "unknown weapon value");
    const Weapon& mys = *FindWeapon("HealthMystery");
    Check(CheckWeaponValue("crate", mys, 40, nullptr) && CheckWeaponValue("ammo", mys, 0, nullptr) && !CheckWeaponValue("ammo", mys, 1, &why) && !CheckWeaponValue("delay", mys, 1, nullptr), "a mystery entry takes only crate");
}

// ---------------------------------------------------------------- real styles
int64_t Num(const js::Value& v) { return static_cast<int64_t>(v.number); }

// Validates one resolved style: scalars (name -> value) and weapons (key -> [ammo, crate, delay]).
void ValidateStyle(const std::string& who, const std::map<std::string, js::Value>& scalars, const std::map<std::string, std::array<int64_t, 3>>& weapons) {
    size_t nf = 0, nw = 0;
    const Field* fs = Fields(&nf);
    const Weapon* ws = Weapons(&nw);
    Check(scalars.size() == nf, who + ": has every catalog scalar (" + std::to_string(scalars.size()) + " of " + std::to_string(nf) + ")");
    for (size_t i = 0; i < nf; ++i) {
        const Field& f = fs[i];
        auto it = scalars.find(f.name);
        if (it == scalars.end()) {
            Check(false, who + ": missing " + f.name);
            continue;
        }
        std::string why;
        const js::Value& v = it->second;
        if (f.type == FieldType::StrEnum) {
            Check(v.IsString() && CheckStr(f, v.string, &why), who + ": " + f.name + " = " + v.string + " " + why);
        } else if (!f.editable) {
            Check((v.IsNumber() || v.IsBool()) && Num(v) == f.min && f.min == f.max, who + ": " + f.name + " is its fixed value");
        } else if (f.type == FieldType::Bool) {
            Check(v.IsBool() && CheckInt(f, v.boolean ? 1 : 0, &why), who + ": " + f.name);
        } else {
            Check(v.IsNumber() && CheckInt(f, Num(v), &why), who + ": " + f.name + " = " + std::to_string(Num(v)) + " " + why);
        }
    }
    Check(weapons.size() == nw, who + ": has all 58 weapons");
    for (size_t i = 0; i < nw; ++i) {
        const Weapon& w = ws[i];
        auto it = weapons.find(w.key);
        if (it == weapons.end()) {
            Check(false, who + ": missing weapon " + w.key);
            continue;
        }
        std::string why;
        // A mystery entry's ammo and delay are not part of a rules document; a base style has them 0, and a mod's "*"
        // reaching them is ignored. Only the crate weight is checked for those.
        Check(CheckWeaponValue("crate", w, it->second[1], &why), who + ": " + w.key + ".crate " + std::to_string(it->second[1]) + " " + why);
        if (w.kind != WeaponKind::Mystery) {
            Check(CheckWeaponValue("ammo", w, it->second[0], &why), who + ": " + w.key + ".ammo " + std::to_string(it->second[0]) + " " + why);
            Check(CheckWeaponValue("delay", w, it->second[2], &why), who + ": " + w.key + ".delay " + std::to_string(it->second[2]) + " " + why);
        }
    }
}

struct Style {
    std::string name;
    std::map<std::string, js::Value> scalars;
    std::vector<std::string> scalarOrder;
    std::map<std::string, std::array<int64_t, 3>> weapons;
};

std::vector<Style> LoadLocal() {
    std::vector<Style> out;
    js::Value doc;
    if (!Load("tests/fixtures/rules/local-schemes.json", &doc)) return out;
    for (const js::Value& s : doc.items) {
        Style st;
        st.name = s.Get("name")->string;
        for (const auto& [k, v] : s.Get("scalars")->members) {
            st.scalars[k] = v;
            st.scalarOrder.push_back(k);
        }
        for (const auto& [k, v] : s.Get("weapons")->members) st.weapons[k] = {Num(v.items[0]), Num(v.items[1]), Num(v.items[2])};
        out.push_back(std::move(st));
    }
    return out;
}

void LocalStyles(const std::vector<Style>& local) {
    Check(local.size() == 18, "LOCAL.XOM has 18 built-in styles, got " + std::to_string(local.size()));
    size_t nf = 0;
    const Field* fs = Fields(&nf);
    for (const Style& st : local) {
        ValidateStyle(st.name, st.scalars, st.weapons);
        // the catalog lists the fields in SchemeData's order
        bool same = st.scalarOrder.size() == nf;
        for (size_t i = 0; same && i < nf; ++i) same = st.scalarOrder[i] == fs[i].name;
        Check(same, st.name + ": the catalog follows SchemeData's field order");
    }
}

// A mod scheme file over its base: "fields" (integers and bools), then "weapons" ("*" first, then the named entries).
void ModStyle(const std::vector<Style>& local, const std::string& file) {
    js::Value j;
    if (!Load(file, &j)) {
        Check(false, "load " + file);
        return;
    }
    const std::string who = j.Get("title")->string + " (" + file + ")";
    const std::string base = j.Get("base")->string;
    const Style* b = nullptr;
    for (const Style& s : local)
        if (s.name == base) b = &s;
    Check(b != nullptr, who + ": base " + base + " is a built-in style");
    if (!b) return;
    Style st = *b;
    if (const js::Value* f = j.Get("fields")) {
        for (const auto& [k, v] : f->members) {
            const Field* fd = FindField(k);
            Check(fd && fd->editable && fd->type != FieldType::StrEnum, who + ": fields." + k + " is an editable integer or bool field");
            if (fd) st.scalars[k] = v;
        }
    }
    if (const js::Value* w = j.Get("weapons")) {
        auto apply = [&](const std::string& key, const js::Value& entry) {
            for (const auto& [vn, v] : entry.members) {
                Check(vn == "Ammo" || vn == "Crate" || vn == "Delay", who + ": weapons." + key + "." + vn + " is Ammo, Crate or Delay");
                const int idx = vn == "Ammo" ? 0 : vn == "Crate" ? 1 : 2;
                Check(v.IsInteger(), who + ": weapons." + key + "." + vn + " is an integer");
                if (key == "*") {
                    for (auto& [wk, arr] : st.weapons) arr[idx] = Num(v);
                } else {
                    Check(FindWeapon(key) != nullptr, who + ": weapons." + key + " is a catalog weapon");
                    if (st.weapons.count(key)) st.weapons[key][idx] = Num(v);
                }
            }
        };
        if (const js::Value* all = w->Get("*")) apply("*", *all);
        for (const auto& [k, v] : w->members)
            if (k != "*") apply(k, v);
    }
    ValidateStyle(who, st.scalars, st.weapons);
}

void Docs() {
    const std::string gen = Generated();
    std::string doc;
    Check(ReadFile(kRoot + "/docs/rules-fields.md", &doc), "docs/rules-fields.md exists");
    const size_t a = doc.find(kBegin), b = doc.find(kEnd);
    Check(a != std::string::npos && b != std::string::npos && b > a, "docs/rules-fields.md has the generated block markers");
    if (a == std::string::npos || b == std::string::npos) return;
    std::string block = doc.substr(a, b + std::strlen(kEnd) - a);
    block.erase(std::remove(block.begin(), block.end(), '\r'), block.end());
    Check(block == gen, "docs/rules-fields.md generated block is current (run: rules_fields_selftest --markdown)");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--markdown") == 0) {
        fputs(Generated().c_str(), stdout);
        fputs("\n", stdout);
        return 0;
    }
    CatalogShape();
    CheckerBehaviour();
    const std::vector<Style> local = LoadLocal();
    LocalStyles(local);
    for (const char* f : {"tests/fixtures/rules/kanly.json", "tests/fixtures/rules/kanly-melee.json", "tests/fixtures/rules/sandworms.json"}) ModStyle(local, f);
    Docs();
    printf("rules_fields_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
