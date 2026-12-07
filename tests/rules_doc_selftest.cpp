// Offline self-test of the rules document (src/rules/doc.*), the registry (registry.*), the draft file (draft.*) and
// spice.json "modes" / "matchSettings" (mods/spice.cpp). The styles come from the fixtures rules_fields_selftest uses:
// LOCAL.XOM's 18 built-in styles (tests/fixtures/rules/local-schemes.json) and the Kanly, Kanly Melee and Sandworms
// scheme files resolved over their base as the schemes builder does. The Sandtide manifest with a modes block is
// tests/fixtures/rules/mods/sandtide/spice.json.
//   rules_doc_selftest              run the checks (exit code 0 = all passed)
//   rules_doc_selftest --resolved   print the resolved Sandworms document the expected-bytes fixture holds
//   rules_doc_selftest --schema     print the static schema (docs/rules-1.schema.json, pretty-printed with 2 spaces)
//   rules_doc_selftest --v020       print the SHA-256 each tests/rules_doc_v020.inc document resolves to here
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "mods/spice.h"
#include "rules/doc.h"
#include "rules/draft.h"
#include "rules/registry.h"
#include "rules/teams_plan.h"
#include "tools/json_read.h"

using namespace melange::rules;
namespace js = melange::json;
namespace sp = melange::spice;
namespace fs = std::filesystem;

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
std::string ReadText(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

Lit FromJson(const js::Value& v) {
    if (v.IsBool()) return {Lit::Bool, v.boolean ? 1 : 0, {}};
    if (v.IsString()) return {Lit::Str, 0, v.string};
    return {Lit::Int, static_cast<int64_t>(v.number), {}};
}

// ---------------------------------------------------------------- the styles
std::vector<Style> BuiltIns() {
    std::vector<Style> out;
    js::Value doc;
    if (!Load("tests/fixtures/rules/local-schemes.json", &doc)) return out;
    for (const js::Value& s : doc.items) {
        Style st;
        st.key = s.Get("name")->string;
        st.unlock = s.Get("lock")->string;
        for (const auto& [k, v] : s.Get("scalars")->members) st.fields[k] = FromJson(v);
        for (const auto& [k, v] : s.Get("weapons")->members)
            st.weapons[k] = {static_cast<int64_t>(v.items[0].number), static_cast<int64_t>(v.items[1].number), static_cast<int64_t>(v.items[2].number)};
        out.push_back(std::move(st));
    }
    return out;
}

// A mod scheme file over its base, as schemes/builder.cpp applies it: fields, then "*" on every entry, then the named.
Style ModStyle(const std::vector<Style>& local, const std::string& file, const std::string& mod) {
    js::Value j;
    Load(file, &j);
    Style st;
    for (const Style& s : local)
        if (s.key == j.Get("base")->string) st = s;
    st.key = j.Get("key")->string;
    st.title = j.Get("title")->string;
    st.mod = mod;
    st.unlock.clear();
    if (const js::Value* f = j.Get("fields"))
        for (const auto& [k, v] : f->members) st.fields[k] = FromJson(v);
    if (const js::Value* w = j.Get("weapons")) {
        auto apply = [&](const std::string& key, const js::Value& e) {
            for (const auto& [vn, v] : e.members) {
                const int idx = vn == "Ammo" ? 0 : vn == "Crate" ? 1 : 2;
                if (key == "*")
                    for (auto& [wk, arr] : st.weapons) arr[idx] = static_cast<int64_t>(v.number);
                else
                    st.weapons[key][idx] = static_cast<int64_t>(v.number);
            }
        };
        if (const js::Value* all = w->Get("*")) apply("*", *all);
        for (const auto& [k, v] : w->members)
            if (k != "*") apply(k, v);
    }
    return st;
}

ModInput Input(const sp::Manifest& m, bool enabled) {
    ModInput in;
    in.id = m.id;
    in.name = m.name;
    in.version = m.version;
    in.enabled = enabled;
    in.modes = m.modes;
    in.matchSettings = m.matchSettings;
    in.hasAi = m.hasAiCatalog;
    in.ai = m.aiCatalog;
    return in;
}

struct World {
    Registry reg;
    std::vector<RegistryError> errors;
    sp::Manifest sandtide, mentat;
};

// mentat: 0 = not installed, 1 = enabled (tests/fixtures/rules/mods/mentat, an aiCatalog), 2 = installed but off.
World MakeWorld(bool sandtideOn = true, bool extraMatchSettings = false, int mentat = 0) {
    World w;
    std::vector<sp::Error> errs;
    Check(sp::Parse(Widen(kRoot + "/tests/fixtures/rules/mods/sandtide"), &w.sandtide, &errs) && errs.empty(),
          "the Sandtide fixture with modes loads here" + (errs.empty() ? std::string() : ": " + errs[0].field + " " + errs[0].text));
    std::vector<Style> styles = BuiltIns();
    const std::vector<Style> local = styles;
    styles.push_back(ModStyle(local, "tests/fixtures/rules/kanly.json", "kanly"));
    styles.push_back(ModStyle(local, "tests/fixtures/rules/kanly-melee.json", "kanly"));
    if (sandtideOn) styles.push_back(ModStyle(local, "tests/fixtures/rules/sandworms.json", "sandtide"));
    std::vector<ModInput> mods;
    ModInput kanly;
    kanly.id = "kanly";
    kanly.name = "Kanly";
    kanly.version = "1.3.0";
    kanly.enabled = true;
    kanly.schemeKeys = {"FETXT.Scheme.Kanly", "FETXT.Scheme.KanlyMelee"};
    mods.push_back(kanly);
    ModInput kindjal;
    kindjal.id = "kindjal";
    kindjal.name = "Kindjal";
    kindjal.version = "1.5.0";
    kindjal.enabled = true;
    kindjal.clones = {{"kWeaponAcidSpitter", "Acid Spitter", "Bazooka", "kindjal"}, {"kWeaponGraveSpade", "Grave Spade", "BaseballBat", "kindjal"}};
    if (extraMatchSettings) {
        SettingDecl s;
        s.key = "executions";
        s.type = SettingType::Enum;
        s.options = {"perTeam", "perMatch", "off"};
        s.def = {Lit::Str, 0, "perMatch"};
        s.label = "Executions";
        kindjal.matchSettings.push_back(s);
    }
    mods.push_back(kindjal);
    ModInput st = Input(w.sandtide, sandtideOn);
    if (sandtideOn) st.schemeKeys = {"FETXT.Scheme.Sandworms"};
    mods.push_back(st);
    if (mentat) {
        std::vector<sp::Error> merrs;
        Check(sp::Parse(Widen(kRoot + "/tests/fixtures/rules/mods/mentat"), &w.mentat, &merrs) && merrs.empty() && w.mentat.hasAiCatalog,
              "the Mentat fixture with an aiCatalog loads" + (merrs.empty() ? std::string() : ": " + merrs[0].field + " " + merrs[0].text));
        mods.push_back(Input(w.mentat, mentat == 1));
    }
    w.reg = BuildRegistry(std::move(styles), mods, nullptr, &w.errors);
    return w;
}

const Problem* Has(const std::vector<Problem>& p, const std::string& path, const std::string& code) {
    for (const Problem& x : p)
        if (x.path == path && x.code == code) return &x;
    return nullptr;
}
std::string Dump(const std::vector<Problem>& p) { return ProblemsJson(p); }

// One document that must fail with exactly the problem at `path` with `code` (other problems allowed when !only).
void Expect(const Registry& reg, const std::string& text, const std::string& path, const std::string& code, const std::string& what,
            bool only = true) {
    Resolved r;
    const auto p = ValidateText(text, reg, &r);
    const bool hit = Has(p, path, code) != nullptr;
    Check(hit && (!only || p.size() == 1), what + ": expected " + code + " at '" + path + "', got " + Dump(p));
    Check(r.canonical.empty(), what + ": no resolved document when invalid");
}

std::string Doc(const std::string& mode, const std::string& body = "") {
    return "{\"format\":\"melange-rules-1\",\"mode\":\"" + mode + "\"" + (body.empty() ? "" : "," + body) + "}";
}

const char* kSandwormsDoc = R"({
  "format": "melange-rules-1",
  "name": "Friday Sandworms",
  "mode": "sandtide/sandworms",
  "scheme": { "TurnTime": 30000, "WormHealth": 150, "SuddenDeath": 1 },
  "weapons": {
    "*": { "delay": 1 },
    "Bazooka": { "ammo": 2, "delay": 1 },
    "Sheep": { "ammo": 0 },
    "HolyHandGrenade": { "ammo": 1, "delay": 3, "crate": 5 },
    "HealthMystery": { "crate": 40 }
  },
  "mods": { "sandtide": { "teamClockMs": 120000, "technique": "gnaw" } },
  "note": "selftest",
  "x-source": "rules_doc_selftest"
})";

// ---------------------------------------------------------------- checks
void HashBasics() {
    Check(Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of 'abc'");
    Check(Hash16(Sha256Hex("abc")) == "ba7816bf8f01cfea", "hash16 is the first 16 hex digits");
    js::Value a, b;
    js::Error e;
    js::Parse(R"({ "b" : [1, 2, {"y": true, "x": null}],  "a": "q\"s", "c": -3 })", &a, &e);
    js::Parse(R"({"c":-3,"a":"q\"s","b":[1,2,{"x":null,"y":true}]})", &b, &e);
    std::string ca, cb;
    Check(Canonical(a, &ca) && Canonical(b, &cb) && ca == cb, "canonical JSON ignores key order and whitespace");
    Check(ca == R"({"a":"q\"s","b":[1,2,{"x":null,"y":true}],"c":-3})", "canonical JSON shape: " + ca);
    js::Value f;
    js::Parse(R"({"x": 1.5})", &f, &e);
    std::string cf;
    Check(!Canonical(f, &cf), "canonical JSON refuses a number with a fraction");
}

void HashStable(const Registry& reg) {
    // The same document reordered, minified and re-indented resolves to the same bytes and hash.
    const std::string reordered = R"({"x-source":"other tool","mods":{"sandtide":{"technique":"gnaw","teamClockMs":120000}},
      "weapons":{"HealthMystery":{"crate":40},"HolyHandGrenade":{"crate":5,"delay":3,"ammo":1},"Sheep":{"ammo":0},
      "Bazooka":{"delay":1,"ammo":2},"*":{"delay":1}},"scheme":{"SuddenDeath":1,"WormHealth":150,"TurnTime":30000},
      "mode":"sandtide/sandworms","name":"Another name","note":"","format":"melange-rules-1"})";
    Resolved r1, r2;
    const auto p1 = ValidateText(kSandwormsDoc, reg, &r1);
    const auto p2 = ValidateText(reordered, reg, &r2);
    Check(p1.empty() && p2.empty(), "both orderings validate: " + Dump(p1) + Dump(p2));
    Check(!r1.canonical.empty() && r1.canonical == r2.canonical, "the resolved bytes do not depend on key order, whitespace, name, note or x-*");
    Check(r1.sha256.size() == 64 && r1.sha256 == r2.sha256 && r1.hash16 == r2.hash16 && r1.hash16 == r1.sha256.substr(0, 16), "the hash is stable");
    Check(r1.sha256 == Sha256Hex(r1.canonical), "rulesHash is SHA-256 of the canonical bytes");
    // A real change changes the hash.
    std::string changed = kSandwormsDoc;
    changed.replace(changed.find("120000"), 6, "135000");
    Resolved r3;
    Check(ValidateText(changed, reg, &r3).empty() && r3.sha256 != r1.sha256, "a changed value changes the hash");
    // Resolving the resolved document gives the same bytes (peers re-check the host's document).
    Resolved r4;
    const auto p4 = ValidateText(r1.canonical, reg, &r4);
    Check(p4.empty() && r4.canonical == r1.canonical, "the resolved form re-validates to itself: " + Dump(p4));
    // The canonical form has no whitespace and sorted top-level keys.
    Check(r1.canonical.find(' ') == std::string::npos && r1.canonical.find('\n') == std::string::npos, "no whitespace in the canonical bytes");
    Check(r1.canonical.rfind(R"({"deps":{"kindjal")", 0) != 0 && r1.canonical.rfind(R"({"deps":{"sandtide":"1.1.0"},"format":"melange-rules-1","mode":"sandtide/sandworms","mods":{"sandtide":{)", 0) == 0,
          "canonical begins with deps, format, mode, mods: " + r1.canonical.substr(0, 120));
}

void ResolveSandworms(const Registry& reg) {
    Resolved r;
    const auto p = ValidateText(kSandwormsDoc, reg, &r);
    Check(p.empty(), "Sandworms + overrides validates: " + Dump(p));
    const std::string expected = ReadText(kRoot + "/tests/fixtures/rules/sandworms-resolved.json");
    std::string exp = expected;
    while (!exp.empty() && (exp.back() == '\n' || exp.back() == '\r')) exp.pop_back();
    Check(r.canonical == exp, "resolve(Sandworms + overrides) matches tests/fixtures/rules/sandworms-resolved.json");
    Check(r.mode == "sandtide/sandworms" && r.schemeName == "FETXT.Scheme.Sandworms", "mode and schemeName");
    // Spot checks against the inputs, independent of the fixture.
    js::Value v;
    js::Error e;
    Check(js::Parse(r.canonical, &v, &e), "the resolved document is JSON");
    const js::Value* sc = v.Get("scheme");
    const js::Value* ws = v.Get("weapons");
    const js::Value* md = v.Get("mods");
    if (!sc || !ws || !md) return Check(false, "resolved has scheme, weapons, mods");
    Check(sc->members.size() == 28, "28 editable scalars (Special is never written), got " + std::to_string(sc->members.size()));
    Check(sc->Get("TurnTime")->number == 30000 && sc->Get("WormHealth")->number == 150, "the scheme overrides");
    Check(sc->Get("RoundTime")->number == 300000 && sc->Get("WaterSpeed")->number == 2, "the Sandworms style's own values");
    Check(sc->Get("SuddenDeath")->number == 1, "the mode's lock");
    Check(sc->Get("TelepadsOn")->IsBool() && sc->Get("AssistedShotLevel")->IsString(), "bools as true/false, AssistedShotLevel as a string");
    Check(!sc->Get("Special"), "Special is not written");
    Check(ws->members.size() == 58, "58 weapons");
    auto w = [&](const char* k, int i) { return static_cast<int>(ws->Get(k)->items[i].number); };
    Check(w("Bazooka", 0) == 2 && w("Bazooka", 2) == 1, "Bazooka 2 ammo, delay 1");
    Check(w("Sheep", 0) == 0 && w("Sheep", 2) == 1, "Sheep ammo 0 (style 2), delay from * (1)");
    Check(w("HolyHandGrenade", 0) == 1 && w("HolyHandGrenade", 1) == 5 && w("HolyHandGrenade", 2) == 3, "Holy Hand Grenade 1/5/3");
    Check(w("Grenade", 0) == 5 && w("Grenade", 2) == 1, "Grenade keeps the style's ammo 5; * sets delay 1");
    Check(w("HealthMystery", 1) == 40, "HealthMystery crate 40");
    Check(md->Get("sandtide")->Get("teamClockMs")->number == 120000 && md->Get("sandtide")->Get("technique")->string == "gnaw" &&
              md->Get("sandtide")->Get("hungry")->boolean && md->Get("sandtide")->members.size() == 9,
          "mods.sandtide: the overrides and the declared defaults of all 9 settings");
    Check(v.Get("deps")->members.size() == 1 && v.Get("deps")->Get("sandtide")->string == "1.1.0", "deps: sandtide 1.1.0");
    Check(!v.Get("name") && !v.Get("note") && !v.Get("x-source"), "name, note and x-* are not in the resolved form");
    Check(r.canonical.size() < 4096, "resolved Sandworms is under 4 KB (" + std::to_string(r.canonical.size()) + " bytes)");
}

void Errors(const Registry& reg) {
    // range
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"TurnTime":4000})"), "scheme.TurnTime", "range", "TurnTime below its range");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"TurnTime":15500})"), "scheme.TurnTime", "range", "TurnTime off its step");
    {
        const auto p = ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"WormHealth":0})"), reg);
        const Problem* x = Has(p, "scheme.WormHealth", "range");
        Check(x && x->hasRange && x->min == 1 && x->max == 1000, "range carries min and max: " + Dump(p));
    }
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"Bazooka":{"ammo":100}})"), "weapons.Bazooka.ammo", "range", "ammo above 99");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"Bazooka":{"ammo":-2}})"), "weapons.Bazooka.ammo", "range", "ammo below -1");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"*":{"delay":21}})"), "weapons.*.delay", "range", "delay above 20 on *");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"Sheep":{"crate":101}})"), "weapons.Sheep.crate", "range", "crate above 100");
    Expect(reg, Doc("sandtide/sandworms", R"("mods":{"sandtide":{"teamClockMs":15000}})"), "mods.sandtide.teamClockMs", "range", "teamClockMs below 30000");
    Expect(reg, Doc("sandtide/sandworms", R"("mods":{"sandtide":{"teamClockMs":31000}})"), "mods.sandtide.teamClockMs", "range", "teamClockMs off its 15000 step");
    // enum
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"SuddenDeath":3})"), "scheme.SuddenDeath", "enum", "SuddenDeath 3");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"WaterSpeed":0})"), "scheme.WaterSpeed", "enum", "WaterSpeed 0");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"AssistedShotLevel":"Pro"})"), "scheme.AssistedShotLevel", "enum", "AssistedShotLevel by label");
    {
        const auto p = ValidateText(Doc("sandtide/sandworms", R"("mods":{"sandtide":{"technique":"bite"}})"), reg);
        const Problem* x = Has(p, "mods.sandtide.technique", "enum");
        Check(x && x->allowed.size() == 6 && x->allowed[0] == "player", "enum setting lists the allowed values: " + Dump(p));
    }
    // lock
    Expect(reg, Doc("sandtide/sandworms", R"("scheme":{"SuddenDeath":0})"), "scheme.SuddenDeath", "locked", "the Sandworms mode pins SuddenDeath");
    Check(ValidateText(Doc("sandtide/sandworms", R"("scheme":{"SuddenDeath":1})"), reg).empty(), "the locked value itself is accepted");
    Check(ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"SuddenDeath":0})"), reg).empty(), "no lock outside the mode");
    // int24
    Expect(reg, Doc("sandtide/sandworms", R"("mods":{"sandtide":{"teamClockMs":16777217}})"), "mods.sandtide.teamClockMs", "not_int24", "a setting past 2^24");
    Expect(reg, Doc("sandtide/sandworms", R"("mods":{"sandtide":{"slowWalk":-20000000}})"), "mods.sandtide.slowWalk", "not_int24", "a setting below -2^24");
    // unknown mode, unavailable mode
    Expect(reg, Doc("sandtide/nope"), "mode", "unknown_mode", "an unknown declared mode");
    Expect(reg, Doc("vanilla/FE.Scheme.Nope"), "mode", "unknown_mode", "an unknown vanilla style");
    Expect(reg, R"({"format":"melange-rules-1"})", "mode", "unknown_mode", "a missing mode");
    // duplicate keys (the JSON itself)
    Expect(reg, R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","weapons":{"Bazooka":{"ammo":1},"Bazooka":{"ammo":2}}})",
           "weapons.Bazooka", "duplicate_key", "a weapon listed twice");
    Expect(reg, R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","mode":"vanilla/FE.Scheme.Pro"})", "mode", "duplicate_key", "mode listed twice");
    Expect(reg, R"({"format":"melange-rules-1","mode":"sandtide/sandworms","mods":{"sandtide":{"hungry":true,"hungry":false}}})",
           "mods.sandtide.hungry", "duplicate_key", "a setting listed twice");
    Expect(reg, R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","scheme":{"TurnTime":30000,"TurnTime":45000}})",
           "scheme.TurnTime", "duplicate_key", "a field listed twice");
    // type
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"TurnTime":"30"})"), "scheme.TurnTime", "type", "a number as a string");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"TelepadsOn":1})"), "scheme.TelepadsOn", "type", "a bool field as 1");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"TurnTime":30000.5})"), "scheme.TurnTime", "type", "a fraction");
    Expect(reg, Doc("sandtide/sandworms", R"("mods":{"sandtide":{"hungry":1}})"), "mods.sandtide.hungry", "type", "a bool setting as 1");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"Bazooka":5})"), "weapons.Bazooka", "type", "a weapon as a number");
    // unknown names
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"Turntime":30000})"), "scheme.Turntime", "unknown_field", "a misspelt field");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"Special":0})"), "scheme.Special", "unknown_field", "Special is not editable");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("scheme":{"Name":"x"})"), "scheme.Name", "unknown_field", "Name is never written");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("colour":"red")"), "colour", "unknown_field", "an unknown top-level key");
    Check(ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("x-anything":{"a":[1,2]})"), reg).empty(), "x-* keys are kept and ignored");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"Bazooka":{"fuse":3}})"), "weapons.Bazooka.fuse", "unknown_field", "an unknown weapon value");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"HealthMystery":{"ammo":1}})"), "weapons.HealthMystery.ammo", "unknown_field", "a mystery takes only crate");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"Bazooker":{"ammo":1}})"), "weapons.Bazooker", "unknown_weapon", "an unknown weapon");
    {
        const auto p = ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("weapons":{"kWeaponAcidSpitter":{"ammo":1}})"), reg);
        const Problem* x = Has(p, "weapons.kWeaponAcidSpitter", "unknown_weapon");
        Check(x && x->message == "Acid Spitter shares Bazooka's settings: edit Bazooka", "a clone is refused and named: " + Dump(p));
    }
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("mods":{"holo":{"x":1}})"), "mods.holo", "unknown_mod", "a mod that is not on");
    Expect(reg, Doc("sandtide/sandworms", R"("mods":{"sandtide":{"curseClockMs":120000}})"), "mods.sandtide.curseClockMs", "unknown_setting", "an undeclared setting");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("mods":{"sandtide":{"teamClockMs":120000}})"), "mods.sandtide.teamClockMs", "unknown_setting",
           "a mode setting outside its mode");
    // format, size
    Expect(reg, R"({"format":"melange-rules-2","mode":"vanilla/FE.Scheme.Standard"})", "format", "format", "an unknown format");
    Expect(reg, R"({"mode":"vanilla/FE.Scheme.Standard"})", "format", "format", "a missing format");
    Expect(reg, R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard",)", "", "format", "broken JSON");
    Expect(reg, "[1,2]", "", "format", "not an object");
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", R"("schemeName":"x")"), "schemeName", "unknown_field", "schemeName outside the resolved form");
    {
        std::string big = Doc("vanilla/FE.Scheme.Standard", "\"x-pad\":\"" + std::string(kMaxDocBytes, 'a') + "\"");
        const auto p = ValidateText(big, reg);
        Check(p.size() == 1 && p[0].code == "too_large" && p[0].hasRange && p[0].max == 24576, "a document over 24 KB: " + Dump(p));
        Check(ValidateText(Doc("vanilla/FE.Scheme.Standard", "\"x-pad\":\"" + std::string(20000, 'a') + "\""), reg).empty(), "20 KB of x-* is under the cap");
    }
    Expect(reg, Doc("vanilla/FE.Scheme.Standard", "\"name\":\"" + std::string(81, 'n') + "\""), "name", "range", "a name over 80 characters");
    // Several problems at once are all reported.
    const auto many = ValidateText(Doc("sandtide/sandworms", R"("scheme":{"TurnTime":1,"SuddenDeath":2},"weapons":{"Sheep":{"ammo":500}},"mods":{"sandtide":{"hungry":"yes"}})"), reg);
    Check(many.size() == 4 && Has(many, "scheme.TurnTime", "range") && Has(many, "scheme.SuddenDeath", "locked") && Has(many, "weapons.Sheep.ammo", "range") &&
              Has(many, "mods.sandtide.hungry", "type"),
          "every problem is reported: " + Dump(many));
    // The resolved form checks deps and schemeName.
    Resolved r;
    ValidateText(Doc("sandtide/sandworms"), reg, &r);
    std::string other = r.canonical;
    other.replace(other.find("\"1.1.0\""), 7, "\"1.0.2\"");
    Expect(reg, other, "deps.sandtide", "deps", "a peer with another Sandtide version");
    std::string wrongName = r.canonical;
    wrongName.replace(wrongName.find("\"FETXT.Scheme.Sandworms\""), 24, "\"FE.Scheme.Standard\"");
    Expect(reg, wrongName, "schemeName", "format", "a resolved document with the wrong schemeName");
    Check(ProblemsJson({{"a.b", "range", "m", true, 1, 2, {}}}) == R"([{"path":"a.b","code":"range","message":"m","min":1,"max":2}])", "ProblemsJson shape");
}

void Availability() {
    World off = MakeWorld(false);
    Expect(off.reg, Doc("sandtide/sandworms"), "mode", "mode_unavailable", "Sandworms with Sandtide off");
    Expect(off.reg, Doc("vanilla/FE.Scheme.Standard", R"("mods":{"sandtide":{"hungry":true}})"), "mods.sandtide", "unknown_mod", "settings of a mod that is off");
    // A mod's matchSettings apply in every mode, Vanilla included.
    World extra = MakeWorld(true, true);
    Resolved r;
    const auto p = ValidateText(Doc("vanilla/FE.Scheme.Pro", R"("mods":{"kindjal":{"executions":"off"}})"), extra.reg, &r);
    Check(p.empty() && r.canonical.find(R"("mods":{"kindjal":{"executions":"off"}})") != std::string::npos &&
              r.canonical.find(R"("deps":{"kindjal":"1.5.0"})") != std::string::npos,
          "matchSettings are resolved in a vanilla mode and add the mod to deps: " + Dump(p) + r.canonical.substr(0, 80));
    Resolved r2;
    ValidateText(Doc("vanilla/FE.Scheme.Pro"), extra.reg, &r2);
    Check(r2.canonical.find(R"("mods":{"kindjal":{"executions":"perMatch"}})") != std::string::npos, "an unset match setting resolves to its default");
}

void RegistryShape(const World& w) {
    Check(w.errors.empty(), "the registry built without errors");
    int vanilla = 0, scheme = 0, declared = 0;
    for (const Mode& m : w.reg.modes) vanilla += m.kind == Mode::Vanilla, scheme += m.kind == Mode::Scheme, declared += m.kind == Mode::Declared;
    Check(vanilla == 18, "18 vanilla modes, got " + std::to_string(vanilla));
    Check(scheme == 2 && w.reg.FindMode("scheme/FETXT.Scheme.Kanly") && w.reg.FindMode("scheme/FETXT.Scheme.KanlyMelee"),
          "Kanly and Kanly Melee are scheme/ modes with no plugin change");
    Check(declared == 1 && w.reg.FindMode("sandtide/sandworms"), "Sandworms is a declared mode");
    Check(!w.reg.FindMode("scheme/FETXT.Scheme.Sandworms"), "a style a declared mode names gets no scheme/ mode");
    const Mode* sw = w.reg.FindMode("sandtide/sandworms");
    Check(sw && sw->title == "Sandworms" && sw->settings.size() == 9 && sw->lock.size() == 1 && sw->presets.size() == 1 && sw->featured.size() == 2 &&
              sw->available,
          "Sandworms' settings, lock, preset and featured fields");
    Check(w.reg.FindMode("vanilla/FE.Scheme.Standard")->title == "Standard", "a vanilla mode's title from its key");
    Check(w.reg.MatchSettings("sandtide").size() == 9 && w.reg.MatchSettings("kanly").empty(), "MatchSettings per mod");
    const std::vector<std::string> lines = Describe(w.reg);
    bool listed = false;
    for (const auto& l : lines) listed = listed || l.rfind("sandtide/sandworms \"Sandworms\" (FETXT.Scheme.Sandworms) settings: teamClockMs=180000", 0) == 0;
    Check(lines.size() >= 4 && lines[0].rfind("18 vanilla styles: ", 0) == 0 && listed, "Describe lists the modes");

    // A mode that locks an unknown field, presets a locked field or names a foreign style is refused with an error.
    ModInput bad;
    bad.id = "badmod";
    bad.version = "1.0.0";
    bad.enabled = true;
    ModeDecl d1;
    d1.id = "a";
    d1.title = "A";
    d1.scheme = "FE.Scheme.Standard";
    d1.lock = {{"SuddenDeth", {Lit::Int, 1, {}}}};
    ModeDecl d2 = d1;
    d2.id = "b";
    d2.lock = {{"SuddenDeath", {Lit::Int, 1, {}}}};
    d2.presets = {{"p", "P", {{"SuddenDeath", {Lit::Int, 0, {}}}}, 0}};
    ModeDecl d3 = d1;
    d3.id = "c";
    d3.lock.clear();
    d3.scheme = "FETXT.Scheme.Kanly";
    ModeDecl d4 = d3;
    d4.id = "d";
    d4.scheme = "FE.Scheme.Pro";
    d4.lock = {{"TurnTime", {Lit::Int, 4000, {}}}};
    ModeDecl ok = d3;
    ok.id = "ok";
    ok.scheme = "FE.Scheme.Pro";
    bad.modes = {d1, d2, d3, d4, ok};
    std::vector<RegistryError> errs;
    Registry reg = BuildRegistry(BuiltIns(), {bad}, nullptr, &errs);
    Check(errs.size() == 4 && !reg.FindMode("badmod/a") && !reg.FindMode("badmod/b") && !reg.FindMode("badmod/c") && !reg.FindMode("badmod/d") &&
              reg.FindMode("badmod/ok"),
          "bad modes are refused with an error each (" + std::to_string(errs.size()) + ")");
    // The card check is called and its refusal drops only the card.
    ModInput carded = bad;
    carded.modes = {ok};
    carded.modes[0].card = "cards/x.png";
    Registry rc = BuildRegistry(BuiltIns(), {carded}, [](const std::string&, const std::string&, std::string* why) { return *why = "1024x512; at most 512x256", false; }, &errs);
    Check(rc.FindMode("badmod/ok") && rc.FindMode("badmod/ok")->card.empty(), "a refused card leaves the mode without a card");
    unsigned char png[24] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 2, 0, 0, 0, 1, 0};
    int pw = 0, ph = 0;
    Check(PngSize(png, 24, &pw, &ph) && pw == 512 && ph == 256, "PngSize reads IHDR");
    png[1] = 'X';
    Check(!PngSize(png, 24, &pw, &ph), "PngSize refuses a non-PNG");
}

void Schema(const World& w) {
    const std::string s = melange::rules::Schema(w.reg);
    js::Value v;
    js::Error e;
    Check(js::Parse(s, &v, &e), "the generated schema is JSON: " + e.text);
    const js::Value* props = v.Get("properties");
    if (!props) return Check(false, "schema has properties");
    const js::Value* modes = props->Get("mode") ? props->Get("mode")->Get("enum") : nullptr;
    Check(modes && modes->items.size() == 21, "the mode enum lists the 21 available modes");
    Check(props->Get("scheme")->Get("properties")->members.size() == 28, "28 scheme fields in the schema");
    Check(props->Get("scheme")->Get("properties")->Get("TurnTime")->Get("minimum")->number == 5000, "TurnTime minimum");
    Check(props->Get("weapons")->Get("properties")->members.size() == 59, "* and 58 weapons in the schema");
    Check(!props->Get("weapons")->Get("properties")->Get("HealthMystery")->Get("properties")->Get("ammo"), "a mystery has crate only");
    const js::Value* st = props->Get("mods")->Get("properties")->Get("sandtide");
    Check(st && st->Get("properties")->Get("teamClockMs")->Get("multipleOf")->number == 15000 &&
              st->Get("properties")->Get("technique")->Get("enum")->items.size() == 6,
          "sandtide's settings in the schema");
    // docs/rules-1.schema.json is the static schema (any formatting): the same JSON as StaticSchema().
    js::Value docSchema, gen;
    std::string a, b;
    Check(Load("docs/rules-1.schema.json", &docSchema) && js::Parse(StaticSchema(), &gen, &e) && Canonical(docSchema, &a) && Canonical(gen, &b) && a == b,
          "docs/rules-1.schema.json is current (run: rules_doc_selftest --schema, then pretty-print)");
}

void SpiceModes() {
    const World w = MakeWorld();
    const sp::Manifest& m = w.sandtide;
    Check(m.modes.size() == 1 && m.modes[0].id == "sandworms" && m.modes[0].settings.size() == 9 && m.modes[0].settings[5].when.size() == 1,
          "the fixture's mode is parsed with its settings and when");
    Check(m.settings.size() == 4 && m.settings[2].type == "float", "player settings are unchanged (float allowed there)");
    Check(m.rulesPermission == "none" && !m.modSettingsPermission, "permissions.rules / modSettings parsed");

    // Bad manifests, written to a temp folder named after the id.
    const fs::path tmp = fs::temp_directory_path() / ("rules_doc_selftest_" + std::to_string(GetCurrentProcessId()));
    auto parse = [&](const std::string& body, std::vector<sp::Error>* errs) {
        const fs::path dir = tmp / "probe";
        fs::create_directories(dir);
        std::ofstream(dir / "spice.json", std::ios::binary | std::ios::trunc)
            << R"({"spiceVersion":1,"id":"probe","version":"1.0.0","name":"Probe","kind":"content","melange":{"range":">=0.18.0"})" << body << "}";
        sp::Manifest out;
        return sp::Parse(dir.wstring(), &out, errs) ? out : sp::Manifest{};
    };
    auto expectErr = [&](const std::string& body, const std::string& field, const std::string& what) {
        std::vector<sp::Error> errs;
        parse(body, &errs);
        bool hit = false;
        std::string got;
        for (const auto& e : errs) {
            hit = hit || e.field == field;
            got += e.field + ": " + e.text + "; ";
        }
        Check(hit, what + ": expected a load error at " + field + ", got " + got);
    };
    const std::string mode = R"({"id":"m","title":"M","scheme":"FE.Scheme.Standard")";
    expectErr(R"(,"modes":[)" + mode + R"(,"settings":[{"key":"x","type":"int","default":1,"min":0,"max":9,"label":"X"}]}],"matchSettings":[{"key":"x","type":"bool","default":true,"label":"X"}])",
              "matchSettings[0].key", "a key in a mode and in matchSettings");
    expectErr(R"(,"modes":[)" + mode + R"(,"settings":[{"key":"x","type":"bool","default":true,"label":"X"}]},{"id":"n","title":"N","scheme":"FE.Scheme.Pro","settings":[{"key":"x","type":"bool","default":false,"label":"X"}]}])",
              "modes[1].settings[0].key", "a key in two modes");
    expectErr(R"(,"matchSettings":[{"key":"y","type":"bool","default":true,"label":"Y"},{"key":"y","type":"bool","default":true,"label":"Y"}])",
              "matchSettings[1].key", "a key twice in matchSettings");
    expectErr(R"(,"modes":[)" + mode + "}," + mode + "}]", "modes[1].id", "a mode id twice");
    expectErr(R"(,"matchSettings":[{"key":"big","type":"int","default":1,"min":0,"max":16777217,"label":"B"}])", "matchSettings[0].max", "an int past 2^24");
    expectErr(R"(,"matchSettings":[{"key":"f","type":"float","default":1,"label":"F"}])", "matchSettings[0].type", "a float match setting");
    expectErr(R"(,"matchSettings":[{"key":"e","type":"enum","options":["a","b"],"default":"c","label":"E"}])", "matchSettings[0].default", "an enum default not an option");
    expectErr(R"(,"matchSettings":[{"key":"s","type":"int","default":5,"min":0,"max":100,"step":10,"label":"S"}])", "matchSettings[0].default", "a default off its step");
    expectErr(R"(,"modes":[)" + mode + R"(,"card":"../x.png"}])", "modes[0].card", "a card outside the mod folder");
    expectErr(R"(,"modes":[)" + mode + R"(,"colour":"red"}])", "modes[0].colour", "an unknown mode key");
    expectErr(R"(,"modes":[)" + mode + R"(,"settings":[{"key":"a","type":"bool","default":true,"label":"A","when":{"zz":true}}]}])",
              "modes[0].settings[0].when.zz", "when naming an unknown key");
    expectErr(R"(,"modes":[)" + mode + R"(,"settings":[{"key":"a","type":"int","default":5,"min":0,"max":9,"label":"A"}],"presets":[{"id":"p","label":"P","values":{"a":50}}]}])",
              "modes[0].presets.p.values.a", "a preset value out of its setting's range");
    expectErr(R"(,"permissions":{"rules":"write"})", "permissions.rules", "permissions.rules not none|edit");
    expectErr(R"(,"permissions":{"modSettings":"yes"})", "permissions.modSettings", "permissions.modSettings not a bool");
    std::vector<sp::Error> errs;
    const sp::Manifest good = parse(R"(,"permissions":{"rules":"edit","modSettings":true},"matchSettings":[{"key":"executions","type":"enum","options":["perTeam","perMatch","off"],"default":"perMatch","label":"Executions"}])", &errs);
    Check(errs.empty() && good.rulesPermission == "edit" && good.modSettingsPermission && good.matchSettings.size() == 1, "a good matchSettings block and permissions");
    std::error_code ec;
    fs::remove_all(tmp, ec);
}

void Drafts() {
    Check(ResolveDir("", L"C:\\G", L"C:\\Docs") == L"C:\\Docs\\Melange\\rules", "[Rules] Dir default");
    Check(ResolveDir("Melange/rules-va", L"C:\\G", L"C:\\Docs") == L"C:\\G\\Melange\\rules-va", "[Rules] Dir relative to the game folder");
    Check(ResolveDir("D:\\x\\", L"C:\\G", L"C:\\Docs") == L"D:\\x", "[Rules] Dir absolute");
    const fs::path tmp = fs::temp_directory_path() / ("rules_draft_selftest_" + std::to_string(GetCurrentProcessId()));
    DraftFile d;
    std::string why;
    Check(ReadDraft(tmp.wstring(), &d, &why) && d.rev == 0 && d.doc.empty(), "no draft file is an empty draft at rev 0");
    d.doc = R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard"})";
    d.rev = 7;
    Check(WriteDraft(tmp.wstring(), d, &why), "the draft is written: " + why);
    DraftFile back;
    Check(ReadDraft(tmp.wstring(), &back, &why) && back.rev == 7 && back.doc == d.doc, "the draft round-trips");
    Check(DraftJson(d) == R"({"doc":{"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard"},"format":"melange-rules-draft-1","rev":7})", "draft.json shape");
    Check(!ParseDraftJson(R"({"doc":null,"format":"other","rev":1})", &back, &why), "a foreign file is refused");
    std::error_code ec;
    fs::remove_all(tmp, ec);
}

// ---------------------------------------------------------------- teams (worms per team)
std::string TeamsCanon(const Registry& reg, const std::string& teams, Resolved* r, std::vector<Problem>* pp = nullptr) {
    const auto p = ValidateText(Doc("vanilla/FE.Scheme.Standard", teams.empty() ? "" : "\"teams\":" + teams), reg, r);
    if (pp) *pp = p;
    if (!p.empty()) return "INVALID " + Dump(p);
    const size_t i = r->canonical.find("\"teams\":");
    if (i == std::string::npos) return "";
    return r->canonical.substr(i + 8, r->canonical.find('}', i) - i - 7);
}

std::string PlanText(std::initializer_list<int> worms, int n, std::initializer_list<int> lobby = {}, int cap = 16) {
    int w[8] = {}, l[8] = {};
    int i = 0;
    for (int x : worms) w[i++] = x;
    i = 0;
    for (int x : lobby) l[i++] = x;
    const auto r = melange::teams::Plan(w, l, n, cap);
    std::string s;
    const int shown = n < 1 ? 1 : n > 8 ? 8 : n;
    for (int k = 0; k < shown; ++k) s += (k ? "/" : "") + std::to_string(r.counts[k]);
    return s + (r.clamped ? " clamped " : " ") + std::to_string(r.total);
}

void Teams(const Registry& reg) {
    Resolved none, r;
    const std::string base = TeamsCanon(reg, "", &none);
    Check(base.empty() && none.canonical.find("teams") == std::string::npos, "no teams member: nothing in the resolved document");
    Check(TeamsCanon(reg, R"({"worms":8})", &r) == R"({"spawns":"safe","worms":[8,8,8,8]})", "worms 8: " + TeamsCanon(reg, R"({"worms":8})", &r));
    const std::string a = r.sha256;
    Check(TeamsCanon(reg, R"({"worms":[8,8,8,8],"spawns":"safe"})", &r) == R"({"spawns":"safe","worms":[8,8,8,8]})" && r.sha256 == a,
          "shorthand 8 == [8,8,8,8], and the key order does not matter");
    Check(TeamsCanon(reg, R"({"worms":[8,6]})", &r) == R"({"spawns":"safe","worms":[8,6,0,0]})", "a short array is padded with 0");
    Check(TeamsCanon(reg, R"({"worms":[0,0,3]})", &r) == R"({"spawns":"safe","worms":[0,0,3,0]})", "0 entries are kept in the resolved form");
    Check(TeamsCanon(reg, R"({"spawns":"safe"})", &r) == R"({"spawns":"safe"})", "{spawns:safe} alone is kept");
    Check(TeamsCanon(reg, "{}", &r) == R"({"spawns":"safe"})", "an empty teams member means safe spawns");
    Check(TeamsCanon(reg, R"({"worms":4,"spawns":"engine"})", &r) == R"({"spawns":"engine","worms":[4,4,4,4]})", "engine spawns with worms is kept");
    // A no-op member resolves to absent, so it hashes exactly as a document without teams.
    for (const char* noop : {R"({"spawns":"engine"})", R"({"spawns":"engine","worms":[0,0,0,0]})", R"({"spawns":"engine","worms":[0]})"}) {
        Resolved n;
        Check(TeamsCanon(reg, noop, &n).empty() && n.sha256 == none.sha256 && n.canonical == none.canonical,
              std::string("no-op teams resolves to absent: ") + noop);
    }
    Check(TeamsCanon(reg, R"({"worms":[0,0],"spawns":"safe"})", &r) == R"({"spawns":"safe"})", "all-0 worms with safe spawns is just safe spawns");
    // The resolved form validates again, to the same bytes.
    {
        Resolved w, again;
        TeamsCanon(reg, R"({"worms":[7,1,8]})", &w);
        Check(ValidateText(w.canonical, reg, &again).empty() && again.canonical == w.canonical, "the resolved form with teams round-trips");
        Check(w.sha256 != none.sha256, "teams change the hash");
    }

    // teams.slots (Melange 0.20): absent and 16 are the same document as 0.19's; 32 is kept, first in the canonical member.
    {
        Resolved s16, s32, w8, w8a;
        Check(TeamsCanon(reg, R"({"worms":8,"spawns":"safe"})", &w8) == R"({"spawns":"safe","worms":[8,8,8,8]})", "0.19 golden canonical text");
        Check(TeamsCanon(reg, R"({"worms":8,"slots":16})", &s16) == R"({"spawns":"safe","worms":[8,8,8,8]})", "slots 16 is not in the canonical form");
        Check(s16.sha256 == w8.sha256 && s16.hash16 == w8.hash16 && s16.canonical == w8.canonical, "slots 16 hashes as 0.19");
        Check(TeamsCanon(reg, R"({"slots":16})", &s16) == R"({"spawns":"safe"})", "slots 16 alone is safe spawns");
        Check(TeamsCanon(reg, R"({"spawns":"engine","slots":16})", &s16).empty() && s16.sha256 == none.sha256, "engine + slots 16 is absent");
        Check(TeamsCanon(reg, R"({"worms":8,"slots":32})", &s32) == R"({"slots":32,"spawns":"safe","worms":[8,8,8,8]})", "slots 32 first: " + TeamsCanon(reg, R"({"worms":8,"slots":32})", &s32));
        Check(s32.sha256 != w8.sha256, "slots 32 changes the hash");
        Check(TeamsCanon(reg, R"({"slots":32})", &s32) == R"({"slots":32,"spawns":"safe"})", "slots 32 alone");
        Check(TeamsCanon(reg, R"({"slots":32,"spawns":"engine"})", &s32) == R"({"slots":32,"spawns":"engine"})", "slots 32 with engine spawns is kept");
        Check(TeamsCanon(reg, R"({"spawns":"safe","slots":32,"worms":[8,8,8,8]})", &w8a) == R"({"slots":32,"spawns":"safe","worms":[8,8,8,8]})", "key order does not matter");
        Resolved again;
        Check(ValidateText(w8a.canonical, reg, &again).empty() && again.canonical == w8a.canonical, "the resolved form with slots round-trips");
        const auto d = ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("teams":{"slots":32,"spawns":"engine"})"), reg, &again);
        Check(d.empty(), "validates");
    }

    std::vector<Problem> p;
    auto bad = [&](const char* teams, const char* path, const char* code, const char* what) {
        Resolved x;
        TeamsCanon(reg, teams, &x, &p);
        const Problem* h = Has(p, path, code);
        Check(h && p.size() == 1 && x.canonical.empty(), std::string(what) + ": expected " + code + " at " + path + ", got " + Dump(p));
        return h;
    };
    const Problem* h = bad(R"({"worms":0})", "teams.worms", "range", "scalar 0");
    Check(h && h->hasRange && h->min == 1 && h->max == 8, "scalar range carries 1..8");
    bad(R"({"worms":9})", "teams.worms", "range", "scalar 9");
    h = bad(R"({"worms":[1,9]})", "teams.worms[1]", "range", "entry 9");
    Check(h && h->hasRange && h->min == 0 && h->max == 8, "entry range carries 0..8");
    bad(R"({"worms":[-1]})", "teams.worms[0]", "range", "entry -1");
    h = bad(R"({"worms":[1,1,1,1,1]})", "teams.worms", "range", "five entries");
    Check(h && h->hasRange && h->min == 1 && h->max == 4, "entry count range carries 1..4");
    bad(R"({"worms":[]})", "teams.worms", "range", "empty array");
    bad(R"({"worms":[1.5]})", "teams.worms[0]", "type", "fractional entry");
    bad(R"({"worms":"8"})", "teams.worms", "type", "string worms");
    bad(R"({"worms":2.5})", "teams.worms", "type", "fractional scalar");
    h = bad(R"({"spawns":"fast"})", "teams.spawns", "enum", "bad spawns");
    Check(h && h->allowed == std::vector<std::string>({"safe", "engine"}), "enum lists safe and engine");
    bad(R"({"spawns":true})", "teams.spawns", "enum", "bool spawns");
    bad(R"({"spwans":"safe"})", "teams.spwans", "unknown_field", "unknown teams key");
    h = bad(R"({"slots":24})", "teams.slots", "enum", "slots 24");
    Check(h && h->allowed == std::vector<std::string>({"16", "32"}), "the slots enum lists 16 and 32");
    bad(R"({"slots":"32"})", "teams.slots", "enum", "string slots");
    bad(R"({"slots":32.5})", "teams.slots", "enum", "fractional slots");
    bad(R"({"slots":0})", "teams.slots", "enum", "slots 0");
    {
        Resolved x;
        TeamsCanon(reg, R"({"nope":1})", &x, &p);
        const Problem* k = Has(p, "teams.nope", "unknown_field");
        Check(k && k->message.find("worms, spawns, slots") != std::string::npos, "the unknown teams key message lists worms, spawns, slots");
    }
    bad("[8]", "teams", "type", "teams as an array");
    bad("8", "teams", "type", "teams as a number");
    {
        Resolved x;
        const auto q = ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("teams":{"worms":9},"scheme":{"TurnTime":4000})"), reg, &x);
        Check(q.size() == 2 && Has(q, "teams.worms", "range") && Has(q, "scheme.TurnTime", "range"), "teams problems add to the others: " + Dump(q));
        const auto u = ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("team":{"worms":4})"), reg);
        const Problem* k = Has(u, "team", "unknown_field");
        Check(k && k->message.find("teams") != std::string::npos, "the unknown-key message lists teams");
    }

    // teams::Plan (the apply and wum.rules.teamPlan share it)
    using melange::teams::kMaxPerTeam;
    using melange::teams::kMaxTeams;
    using melange::teams::kMaxTotal;
    Check(kMaxPerTeam == 8 && kMaxTotal == 16 && kMaxTeams == 8 && melange::teams::kEngineTeams == 4 && melange::teams::kMaxSlots == 32,
          "the team limits (0.21: a plan covers 8 teams; GameInitData keeps 4)");
    Check(PlanText({8, 8, 8, 8}, 4, {}, 32) == "8/8/8/8 32", "cap 32: 8/8/8/8 stays: " + PlanText({8, 8, 8, 8}, 4, {}, 32));
    Check(PlanText({8, 8, 8, 8}, 4, {}, 16) == "4/4/4/4 clamped 16", "cap 16: 8/8/8/8 -> 4/4/4/4");
    Check(PlanText({8, 8, 8}, 3, {}, 32) == "8/8/8 24", "cap 32: 8/8/8 is 24: " + PlanText({8, 8, 8}, 3, {}, 32));
    Check(PlanText({8, 8, 8}, 3, {}, 16) == "6/5/5 clamped 16", "cap 16: 6/5/5");
    Check(PlanText({8, 8, 8, 8}, 4, {}, 24) == "4/4/4/4 clamped 16", "a cap that is not 16 or 32 counts as 16");
    Check(PlanText({0, 0, 0, 0}, 4, {8, 8, 8, 8}, 32) == "8/8/8/8 32", "cap 32: the lobby's own counts");
    {
        int w[4] = {8, 8, 8, 8};
        const auto a = melange::teams::Plan(w, nullptr, 4), b = melange::teams::Plan(w, nullptr, 4, 16);
        bool same = a.total == b.total && a.clamped == b.clamped;
        for (int i = 0; i < 4; ++i) same = same && a.counts[i] == b.counts[i] && a.requested[i] == b.requested[i];
        Check(same, "the default cap is 16 (byte-identical to 0.19)");
    }
    Check(PlanText({8, 8}, 2) == "8/8 16", "8/8 stays: " + PlanText({8, 8}, 2));
    Check(PlanText({8, 8, 8}, 3) == "6/5/5 clamped 16", "8/8/8 -> 6/5/5: " + PlanText({8, 8, 8}, 3));
    Check(PlanText({8, 8, 8, 8}, 4) == "4/4/4/4 clamped 16", "8/8/8/8 -> 4/4/4/4: " + PlanText({8, 8, 8, 8}, 4));
    Check(PlanText({8, 3, 3, 2}, 4) == "8/3/3/2 16", "8/3/3/2 stays: " + PlanText({8, 3, 3, 2}, 4));
    Check(PlanText({0, 0}, 2, {4, 4}) == "4/4 8", "0 keeps the lobby's count: " + PlanText({0, 0}, 2, {4, 4}));
    Check(PlanText({7, 1, 8}, 3) == "7/1/8 16", "7/1/8 is exactly 16: " + PlanText({7, 1, 8}, 3));
    Check(PlanText({8, 8, 8}, 2) == "8/8 16", "entries past nTeams are ignored: " + PlanText({8, 8, 8}, 2));
    Check(PlanText({0, 5, 0}, 3, {3, 9, 2}) == "3/5/2 10", "mixed lobby and document: " + PlanText({0, 5, 0}, 3, {3, 9, 2}));
    Check(PlanText({0, 0, 0, 0}, 4, {8, 8, 8, 8}) == "4/4/4/4 clamped 16", "the lobby's own counts are clamped too");
    Check(PlanText({8, 8, 8, 8}, 3) == "6/5/5 clamped 16", "four configured, three start: 6/5/5");
    Check(PlanText({0}, 1) == "1 1", "no lobby counts: at least 1");
    Check(PlanText({5}, 0) == "5 5" && PlanText({5, 5, 5, 5, 5}, 9) == "3/3/3/2/2/1/1/1 clamped 16", "nTeams is held to 1..8: " + PlanText({5, 5, 5, 5, 5}, 9));
    {
        int w[4] = {8, 8, 8, 8};
        const auto r2 = melange::teams::Plan(w, nullptr, 3);
        Check(r2.requested[0] == 8 && r2.requested[2] == 8 && r2.requested[3] == 0 && r2.counts[3] == 0 && r2.total == 16 && r2.clamped,
              "requested keeps the pre-cap counts, unused teams are 0");
    }
}
#include "rules_doc_v020.inc"

// ---------------------------------------------------------------- 0.21: the frozen 0.20 Plan and the roster
// teams::Plan exactly as Melange 0.20.0 shipped it (src/rules/teams_plan.cpp at 3725d0d, kMaxTeams 4). Never edit.
namespace plan020 {
constexpr int kMaxPerTeam = 8, kMaxTotal = 16, kMaxSlots = 32, kMaxTeams = 4;
struct PlanResult {
    int counts[kMaxTeams] = {0, 0, 0, 0};
    int requested[kMaxTeams] = {0, 0, 0, 0};
    bool clamped = false;
    int total = 0;
};
PlanResult Plan(const int worms[kMaxTeams], const int lobby[kMaxTeams], int nTeams, int cap) {
    if (cap != kMaxSlots) cap = kMaxTotal;
    PlanResult r;
    const int n = nTeams < 1 ? 1 : nTeams > kMaxTeams ? kMaxTeams : nTeams;
    for (int i = 0; i < n; ++i) {
        int c = worms && worms[i] > 0 ? worms[i] : lobby ? lobby[i] : 0;
        c = c < 1 ? 1 : c > kMaxPerTeam ? kMaxPerTeam : c;
        r.requested[i] = r.counts[i] = c;
        r.total += c;
    }
    while (r.total > cap) {
        int big = 0;
        for (int i = 1; i < n; ++i)
            if (r.counts[i] >= r.counts[big]) big = i;
        if (r.counts[big] <= 1) break;
        --r.counts[big];
        --r.total;
        r.clamped = true;
    }
    return r;
}
}  // namespace plan020

// For n <= 4 the 0.21 Plan equals the 0.20 one: every n 1..4, every document count 0..8 and every lobby count 0..8 of
// the n teams that start (and a null lobby), at caps 16 and 32 (and 24, which counts as 16). Entries past n are 0 and
// the counts past index 3 stay 0.
void PlanEquals020() {
    long long cases = 0, diffs = 0;
    std::string first;
    for (int cap : {16, 32, 24}) {
        for (int n = 1; n <= 4; ++n) {
            int pw = 1, pl = 1;
            for (int i = 0; i < n; ++i) pw *= 9, pl *= 9;
            for (int wi = 0; wi < pw; ++wi) {
                int w4[4] = {}, w8[8] = {};
                for (int i = 0, x = wi; i < n; ++i, x /= 9) w4[i] = w8[i] = x % 9;
                for (int li = -1; li < pl; ++li) {   // -1: no lobby counts (null)
                    int l4[4] = {}, l8[8] = {};
                    if (li >= 0)
                        for (int i = 0, x = li; i < n; ++i, x /= 9) l4[i] = l8[i] = x % 9;
                    const auto a = plan020::Plan(w4, li < 0 ? nullptr : l4, n, cap);
                    const auto b = melange::teams::Plan(w8, li < 0 ? nullptr : l8, n, cap);
                    bool same = a.clamped == b.clamped && a.total == b.total;
                    for (int i = 0; i < 4; ++i) same = same && a.counts[i] == b.counts[i] && a.requested[i] == b.requested[i];
                    for (int i = 4; i < 8; ++i) same = same && b.counts[i] == 0 && b.requested[i] == 0;
                    ++cases;
                    if (!same && !diffs++)
                        first = "n " + std::to_string(n) + " cap " + std::to_string(cap) + " worms " + std::to_string(wi) + " lobby " + std::to_string(li);
                }
            }
        }
    }
    // Calls the 0.20 apply could make with more than 4 teams were held to 4; the 0.21 callers that walk GameInitData pass
    // at most kEngineTeams, so this only documents the change.
    Check(diffs == 0 && cases > 80000000, "the 0.21 Plan equals the frozen 0.20 Plan for n <= 4 (" + std::to_string(cases) + " cases, " +
                                              std::to_string(diffs) + " differ" + (first.empty() ? "" : ", first: " + first) + ")");
    printf("plan020: %lld cases compared, %lld differ\n", cases, diffs);
}

// 0.20 documents resolve to the bytes 0.20 hashed, with and without a brain mod installed.
void V020Hashes() {
    for (int mentat : {0, 1, 2}) {
        World w = MakeWorld(true, false, mentat);
        for (const V020& v : kV020) {
            Resolved r;
            const auto p = ValidateText(v.doc, w.reg, &r);
            Check(p.empty() && r.sha256 == v.sha256, std::string("0.20 document hashes as in 0.20 (mentat ") + std::to_string(mentat) + "): " + v.doc +
                                                         " -> " + r.sha256 + " " + Dump(p));
            Check(r.canonical.find("\"ai\"") == std::string::npos && r.canonical.find("\"max\"") == std::string::npos &&
                      r.canonical.find("\"sides\"") == std::string::npos && r.canonical.find("\"takeover\"") == std::string::npos &&
                      r.canonical.find("mentat") == std::string::npos,
                  std::string("no 0.21 member and no brain dependency in a 0.20 document: ") + v.doc);
        }
    }
}

const char* kRosterTeams = R"({
  "worms": [8, 8, 0, 0],
  "spawns": "safe",
  "slots": 32,
  "max": 8,
  "sides": [["ST:dbba0"], ["ST:dbba1"]],
  "ai": [
    {"name": "House Varkesh", "owner": "ST:dbba0", "level": 3, "persona": "fremen", "seed": 917253, "worms": 4, "side": 1},
    {"name": "House Morvane", "owner": "ST:dbba1", "level": 6, "persona": "reaver", "seed": 55120, "worms": 4, "side": 2}
  ],
  "takeover": {"on": true, "level": 3, "afkTurns": 2}
})";

std::string RosterDoc(const std::string& teams, const std::string& mode = "vanilla/FE.Scheme.Standard") {
    return Doc(mode, "\"teams\":" + teams);
}

void Roster() {
    World w = MakeWorld(true, false, 1);
    const Registry& reg = w.reg;
    Check(reg.ai.size() == 1 && reg.ai[0].mod == "mentat" && reg.ai[0].version == "1.0.0" && reg.ai[0].decl.levels.size() == 6 &&
              reg.ai[0].decl.personas.size() == 4,
          "the registry holds Mentat's aiCatalog");
    const AiCatalog* c = reg.FindAi("mentat");
    Check(c && c->HasLevel(6) && !c->HasLevel(7) && c->FindPersona("fremen") && !c->FindPersona("house"), "FindAi, HasLevel, FindPersona");
    const AiPersonaDecl* fr = c ? c->FindPersona("fremen") : nullptr;
    Check(fr && fr->speech == "FixtureSpeechA" && fr->teamNames.size() == 2 && fr->wormNames.size() == 4 && fr->cosmetics.size() == 2 &&
              fr->cosmetics[0].first == "grave" && !fr->hidden && c->FindPersona("neutral")->hidden,
          "a persona's speech bank, name pools, cosmetics preset and hidden flag");
    Check(MakeWorld(true, false, 2).reg.ai.empty() && MakeWorld().reg.ai.empty(), "a disabled or missing brain mod adds no catalogue");
    {
        const auto lines = Describe(reg);
        Check(!lines.empty() && lines.back().find("mentat 1.0.0 aiCatalog: levels 1 2 3 4 5 6; personas fremen reaver tactician neutral(hidden)") == 0,
              "Describe lists the catalogue: " + (lines.empty() ? std::string() : lines.back()));
    }

    // The design's sample (DESIGN 3.14) resolves to its canonical form: sorted keys, sides sorted, defaults filled.
    Resolved r;
    auto p = ValidateText(RosterDoc(kRosterTeams), reg, &r);
    const std::string want =
        R"("teams":{"ai":[{"level":3,"name":"House Varkesh","owner":"ST:dbba0","persona":"fremen","seed":917253,"side":1,"worms":4},)"
        R"({"level":6,"name":"House Morvane","owner":"ST:dbba1","persona":"reaver","seed":55120,"side":2,"worms":4}],"max":8,)"
        R"("sides":[["ST:dbba0"],["ST:dbba1"]],"slots":32,"spawns":"safe","takeover":{"afkTurns":2,"level":3,"on":true},"worms":[8,8,0,0]})";
    Check(p.empty() && r.canonical.find(want) != std::string::npos, "the roster's canonical member: " + r.canonical.substr(0, 40) + "... " + Dump(p));
    Check(r.canonical.find(R"("deps":{"mentat":"1.0.0"})") != std::string::npos, "a roster depends on the brain mod's version");
    {
        Resolved again;
        Check(ValidateText(r.canonical, reg, &again).empty() && again.canonical == r.canonical && again.sha256 == r.sha256,
              "the resolved roster round-trips");
        // Another order, the default brain written out and the sides' keys reordered: the same bytes.
        const std::string reordered = R"({"takeover":{"afkTurns":2,"on":true},"ai":[{"worms":4,"side":1,"seed":917253,"persona":"fremen","level":3,"owner":"ST:dbba0","name":"House Varkesh","brain":"mentat"},)"
                                      R"({"brain":"mentat","name":"House Morvane","owner":"ST:dbba1","level":6,"persona":"reaver","seed":55120,"worms":4,"side":2}],)"
                                      R"("sides":[["ST:dbba0"],["ST:dbba1"]],"max":8,"slots":32,"worms":[8,8]})";
        Check(ValidateText(RosterDoc(reordered), reg, &again).empty() && again.sha256 == r.sha256, "key order, brain \"mentat\" and defaults do not change the hash");
    }
    {
        Resolved a, b;
        ValidateText(RosterDoc(R"({"sides":[["ST:b","ST:a"],["ST:c"]]})"), reg, &a);
        ValidateText(RosterDoc(R"({"sides":[["ST:a","ST:b"],["ST:c"]]})"), reg, &b);
        Check(!a.sha256.empty() && a.sha256 == b.sha256 && a.canonical.find(R"("sides":[["ST:a","ST:b"],["ST:c"]])") != std::string::npos,
              "a side's keys are sorted; the sides keep their order");
        ValidateText(RosterDoc(R"({"sides":[[3,1],[2]]})"), reg, &a);
        Check(a.canonical.find(R"("sides":[[1,3],[2]])") != std::string::npos, "offline sides are team numbers, sorted, written as numbers: " + a.canonical);
    }

    // Every new member is absent when unused: the document is then exactly the 0.20 one.
    {
        Resolved none, x;
        ValidateText(Doc("vanilla/FE.Scheme.Standard", R"("teams":{"worms":8})"), reg, &none);
        for (const char* t : {R"({"worms":8,"ai":[]})", R"({"worms":8,"max":4})", R"({"worms":8,"sides":[]})", R"({"worms":8,"takeover":{"on":false}})",
                              R"({"worms":8,"takeover":{"on":false,"level":5,"afkTurns":3}})", R"({"worms":8,"takeover":{}})",
                              R"({"worms":8,"ai":[],"max":4,"sides":[],"takeover":{"on":false}})"}) {
            Check(ValidateText(RosterDoc(t), reg, &x).empty() && x.sha256 == none.sha256 && x.canonical == none.canonical,
                  std::string("an unused roster member is absent: ") + t);
        }
        Resolved bare;
        ValidateText(Doc("vanilla/FE.Scheme.Standard"), reg, &bare);
        for (const char* t : {R"({"spawns":"engine","ai":[]})", R"({"spawns":"engine","max":4,"takeover":{"on":false},"sides":[]})"})
            Check(ValidateText(RosterDoc(t), reg, &x).empty() && x.sha256 == bare.sha256, std::string("a no-op member with unused roster members is absent: ") + t);
        Check(ValidateText(RosterDoc(R"({"spawns":"engine","max":8})"), reg, &x).empty() && x.canonical.find(R"("teams":{"max":8,"spawns":"engine"})") != std::string::npos,
              "max 8 alone is kept (it is not a no-op)");
        Check(ValidateText(RosterDoc(R"({"spawns":"engine","takeover":{"on":true}})"), reg, &x).empty() &&
                  x.canonical.find(R"("teams":{"spawns":"engine","takeover":{"afkTurns":2,"level":3,"on":true}})") != std::string::npos &&
                  x.canonical.find(R"("deps":{"mentat":"1.0.0"})") != std::string::npos,
              "takeover alone is kept with its defaults and depends on the brain mod: " + x.canonical);
        Check(ValidateText(RosterDoc(R"({"max":8})"), reg, &x).empty() && x.canonical.find("mentat") == std::string::npos,
              "max 8 without AI does not depend on the brain mod");
    }

    // Validation codes.
    std::vector<Problem> q;   // the last bad() call's problems (the returned pointer points into it)
    auto bad = [&](const Registry& rg, const std::string& teams, const char* path, const char* code, const char* what) {
        Resolved x;
        q = ValidateText(RosterDoc(teams), rg, &x);
        const Problem* h = Has(q, path, code);
        Check(h && x.canonical.empty(), std::string(what) + ": expected " + code + " at " + path + ", got " + Dump(q));
        return h;
    };
    const std::string ok1 = R"("name":"House Varkesh","level":3,"persona":"fremen","seed":7,"worms":4)";
    auto ai = [&](const std::string& extra) { return std::string(R"({"ai":[{)") + ok1 + extra + "}]}"; };
    Check(ValidateText(RosterDoc(ai("")), reg, &r).empty(), "a minimal AI entry validates");
    const Problem* h = bad(reg, R"({"ai":[{"name":"A","level":0,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].level", "range", "level 0");
    Check(h && h->hasRange && h->min == 1 && h->max == 6, "the level range is 1..6");
    bad(reg, R"({"ai":[{"name":"A","level":7,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].level", "range", "level 7");
    bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"fremen","seed":16777216,"worms":4}]})", "teams.ai[0].seed", "range", "seed 2^24");
    bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"fremen","seed":-1,"worms":4}]})", "teams.ai[0].seed", "range", "seed -1");
    bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"fremen","seed":7,"worms":9}]})", "teams.ai[0].worms", "range", "worms 9");
    bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"fremen","seed":7,"worms":0}]})", "teams.ai[0].worms", "range", "worms 0");
    bad(reg, ai(R"(,"side":5)"), "teams.ai[0].side", "range", "side 5");
    bad(reg, ai(R"(,"side":0)"), "teams.ai[0].side", "range", "side 0");
    bad(reg, ai(R"(,"owner":"ST dbba0")"), "teams.ai[0].owner", "ai_owner", "an owner that is not a player key");
    bad(reg, ai(R"(,"owner":7)"), "teams.ai[0].owner", "ai_owner", "a numeric owner");
    bad(reg, ai(R"(,"colour":"red")"), "teams.ai[0].colour", "unknown_field", "an unknown AI field");
    bad(reg, ai(R"(,"brain":"Bad Id")"), "teams.ai[0].brain", "type", "a bad brain id");
    bad(reg, ai(R"(,"brain":"other")"), "teams.ai[0].brain", "ai_unavailable", "a brain mod that is not here");
    h = bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"house","seed":7,"worms":4}]})", "teams.ai[0].persona", "enum", "an unknown persona");
    Check(h && h->allowed == std::vector<std::string>({"fremen", "reaver", "tactician", "neutral"}), "the persona enum lists the catalogue");
    bad(reg, R"({"ai":[{"level":3,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].name", "type", "no name");
    bad(reg, R"({"ai":[{"name":"","level":3,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].name", "range", "an empty name");
    bad(reg, R"({"ai":[{"name":"An AI team name over 31 bytes long","level":3,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].name", "range", "a long name");
    bad(reg, R"({"ai":[{"name":"A","persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].level", "type", "no level");
    bad(reg, R"({"ai":[{"name":"A","level":3,"seed":7,"worms":4}]})", "teams.ai[0].persona", "type", "no persona");
    bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"fremen","worms":4}]})", "teams.ai[0].seed", "type", "no seed");
    bad(reg, R"({"ai":[{"name":"A","level":3,"persona":"fremen","seed":7}]})", "teams.ai[0].worms", "type", "no worms");
    bad(reg, R"({"ai":[{"name":"A","level":2.5,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].level", "type", "a fractional level");
    bad(reg, R"({"ai":{}})", "teams.ai", "type", "ai as an object");
    bad(reg, R"({"ai":[7]})", "teams.ai[0]", "type", "an AI entry that is not an object");
    {
        std::string four = R"({"ai":[)", nine = R"({"max":8,"ai":[)";
        for (int i = 0; i < 4; ++i) four += std::string(i ? "," : "") + "{" + ok1 + "}";
        for (int i = 0; i < 9; ++i) nine += std::string(i ? "," : "") + "{" + ok1 + "}";
        bad(reg, four + "]}", "teams.ai", "too_many_teams", "4 AI teams and a human without max 8");
        bad(reg, nine + "]}", "teams.ai", "too_many_teams", "9 AI teams");
        bad(reg, R"({"max":8,"ai":[)" + four.substr(7) + "]}", "teams.sides", "too_many_sides", "4 AI teams on sides of their own and a human: 5 sides");
        std::string fourSided = R"({"max":8,"ai":[)";
        for (int i = 0; i < 4; ++i) fourSided += std::string(i ? "," : "") + "{" + ok1 + ",\"side\":" + std::to_string(i % 2 + 1) + "}";
        Check(ValidateText(RosterDoc(fourSided + "]}"), reg, &r).empty(), "4 AI teams on 2 sides with max 8 validate");
        bad(reg, R"({"max":8,"sides":[["ST:a"],["ST:b"],["ST:c"]],"ai":[)" + std::string("{") + ok1 + "},{" + ok1 + "},{" + ok1 + "}]}", "teams.sides",
            "too_many_sides", "6 teams on 3 + 3 sides");
        std::string threeHumans = R"({"sides":[["ST:a"],["ST:b"],["ST:c"]],"ai":[{)" + ok1 + "},{" + ok1 + "}]}";
        bad(reg, threeHumans, "teams.ai", "too_many_teams", "3 humans and 2 AI without max 8");
    }
    h = bad(reg, R"({"max":5})", "teams.max", "enum", "max 5");
    Check(h && h->allowed == std::vector<std::string>({"4", "8"}), "the max enum lists 4 and 8");
    bad(reg, R"({"max":"8"})", "teams.max", "enum", "a string max");
    bad(reg, R"({"sides":[["ST:a"],["ST:b"],["ST:c"],["ST:d"],["ST:e"]]})", "teams.sides", "too_many_sides", "5 sides");
    bad(reg, R"({"sides":[[]]})", "teams.sides[0]", "range", "an empty side");
    bad(reg, R"({"sides":[["ST:a","ST:b","ST:c","ST:d","ST:e"]]})", "teams.sides[0]", "range", "a side of 5");
    bad(reg, R"({"sides":[["ST:a"],["ST:a"]]})", "teams.sides[1][0]", "duplicate_key", "a key on two sides");
    bad(reg, R"({"sides":[["ST:a",1]]})", "teams.sides", "type", "keys and numbers mixed");
    bad(reg, R"({"sides":[[5]]})", "teams.sides[0][0]", "range", "team number 5");
    bad(reg, R"({"sides":[["ST dbba0"]]})", "teams.sides[0][0]", "type", "a bad key");
    bad(reg, R"({"sides":"ST:a"})", "teams.sides", "type", "sides as a string");
    bad(reg, R"({"takeover":{"on":true,"level":7}})", "teams.takeover.level", "range", "takeover level 7");
    bad(reg, R"({"takeover":{"on":true,"afkTurns":0}})", "teams.takeover.afkTurns", "range", "afkTurns 0");
    bad(reg, R"({"takeover":{"on":true,"afkTurns":11}})", "teams.takeover.afkTurns", "range", "afkTurns 11");
    bad(reg, R"({"takeover":{"on":"yes"}})", "teams.takeover.on", "type", "takeover on as a string");
    bad(reg, R"({"takeover":{"on":true,"who":1}})", "teams.takeover.who", "unknown_field", "an unknown takeover field");
    bad(reg, R"({"takeover":true})", "teams.takeover", "type", "takeover as a bool");
    {
        Resolved x;
        std::vector<Problem> nq;
        TeamsCanon(reg, R"({"nope":1})", &x, &nq);
        const Problem* k = Has(nq, "teams.nope", "unknown_field");
        Check(k && k->message.find("max, sides, ai, takeover") != std::string::npos, "the unknown teams key message lists the roster keys");
    }

    // Without the brain mod (absent or off) the roster is refused with ai_unavailable; a takeover-only document too.
    for (int m : {0, 2}) {
        World nw = MakeWorld(true, false, m);
        bad(nw.reg, ai(""), "teams.ai[0]", "ai_unavailable", "AI teams without the brain mod");
        bad(nw.reg, R"({"takeover":{"on":true}})", "teams.takeover", "ai_unavailable", "takeover without the brain mod");
        Check(ValidateText(RosterDoc(R"({"max":8,"sides":[["ST:a"],["ST:b"]]})"), nw.reg, &r).empty(), "max and sides need no brain mod");
        nw.reg.aiWaived = true;   // [CpuTest] StockRoster=1
        Check(ValidateText(RosterDoc(ai("")), nw.reg, &r).empty(), "the test waiver accepts AI teams without their brain mod");
    }
    // A brain mod at another version: the resolved document's deps entry is ai_unavailable, not deps.
    {
        Resolved x;
        ValidateText(RosterDoc(R"({"takeover":{"on":true}})"), reg, &x);
        std::string other = x.canonical;
        const size_t at = other.find(R"("mentat":"1.0.0")");
        Check(at != std::string::npos, "the takeover document lists mentat 1.0.0");
        if (at != std::string::npos) other.replace(at, 16, R"("mentat":"1.0.1")");
        Resolved y;
        const auto dq = ValidateText(other, reg, &y);
        Check(Has(dq, "deps.mentat", "ai_unavailable") && !Has(dq, "deps.mentat", "deps"), "a brain at another version is ai_unavailable: " + Dump(dq));
    }
    // A level the catalogue does not list is enum (a brain may offer fewer levels).
    {
        World lw = MakeWorld(true, false, 1);
        lw.reg.ai[0].decl.levels.pop_back();   // no God
        bad(lw.reg, R"({"ai":[{"name":"A","level":6,"persona":"fremen","seed":7,"worms":4}]})", "teams.ai[0].level", "enum", "a level the brain does not offer");
        bad(lw.reg, R"({"takeover":{"on":true,"level":6}})", "teams.takeover.level", "enum", "a takeover level the brain does not offer");
    }
    // The registry schema lists the catalogue's personas and levels.
    {
        const std::string sc = Schema(reg);
        js::Value v;
        js::Error e;
        Check(js::Parse(sc, &v, &e) && sc.find(R"("enum":["fremen","reaver","tactician","neutral"])") != std::string::npos &&
                  sc.find(R"("enum":[1,2,3,4,5,6])") != std::string::npos,
              "the registry schema lists the personas and levels");
        js::Value sv;
        Check(js::Parse(StaticSchema(), &sv, &e), "the static schema parses");
    }

    // teams::Plan with AI teams after the humans (DESIGN 3.13): ties go to the highest team number, so AI teams give up
    // worms first.
    Check(PlanText({8, 8, 6, 6, 6}, 5, {}, 32) == "7/7/6/6/6 clamped 32", "2 humans x 8 + 3 AI x 6 at 32: " + PlanText({8, 8, 6, 6, 6}, 5, {}, 32));
    Check(PlanText({8, 8, 8, 8, 8, 8, 8, 8}, 8, {}, 32) == "4/4/4/4/4/4/4/4 clamped 32", "8 teams of 8 at 32: 4 each");
    Check(PlanText({8, 8, 8, 8, 8, 8, 8, 8}, 8, {}, 16) == "2/2/2/2/2/2/2/2 clamped 16", "8 teams of 8 at 16: 2 each");
    Check(PlanText({4, 4, 4, 4, 4}, 5, {}, 16) == "4/3/3/3/3 clamped 16", "5 x 4 at 16: the later teams give first: " + PlanText({4, 4, 4, 4, 4}, 5, {}, 16));
}

// docs/spice.md "aiCatalog": bad catalogues are load errors with a field path.
void SpiceAiCatalog() {
    const fs::path tmp = fs::temp_directory_path() / "melange_rules_ai_selftest";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    auto load = [&](const std::string& catalog, std::string* field) {
        const fs::path dir = tmp / "brainx";
        fs::create_directories(dir, ec);
        std::ofstream(dir / "spice.json", std::ios::binary)
            << R"({"spiceVersion":1,"id":"brainx","version":"1.0.0","name":"B","kind":"content","melange":{"range":">=0.21.0"},)"
               R"("permissions":{"unsafe":false,"filesystem":"none"},"entry":{"sim":"s.lua"},"aiCatalog":)"
            << catalog << "}";
        sp::Manifest m;
        std::vector<sp::Error> errs;
        const bool ok = sp::Parse(dir.wstring(), &m, &errs);
        *field = errs.empty() ? "" : errs[0].field;
        return ok && errs.empty() && m.hasAiCatalog;
    };
    std::string f;
    const std::string goodP = R"("personas":[{"id":"p","label":"P"}])";
    Check(load(R"({"levels":[{"level":1,"label":"One"}],)" + goodP + "}", &f), "a minimal catalogue loads: " + f);
    struct Bad {
        std::string cat, field, what;
    };
    const Bad bads[] = {
        {"[]", "aiCatalog", "not an object"},
        {R"({"levels":[],)" + goodP + "}", "aiCatalog.levels", "no levels"},
        {R"({"levels":[{"level":7,"label":"X"}],)" + goodP + "}", "aiCatalog.levels[0].level", "level 7"},
        {R"({"levels":[{"level":2,"label":"X"},{"level":1,"label":"Y"}],)" + goodP + "}", "aiCatalog.levels[1].level", "descending levels"},
        {R"({"levels":[{"level":1}],)" + goodP + "}", "aiCatalog.levels[0].label", "no label"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[]})", "aiCatalog.personas", "no personas"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"Bad","label":"P"}]})", "aiCatalog.personas[0].id", "a bad persona id"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"p","label":"P"},{"id":"p","label":"Q"}]})", "aiCatalog.personas[1].id", "a duplicate persona"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"p","label":"P","cosmetics":{"cape":"x"}}]})", "aiCatalog.personas[0].cosmetics.cape", "an unknown look"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"p","label":"P","names":{"teams":["An invented name over 31 bytes!!"]}}]})",
         "aiCatalog.personas[0].names.teams", "a long name"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"p","label":"P","names":{"teams":["A","A"]}}]})", "aiCatalog.personas[0].names.teams", "a name twice"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"p","label":"P","voice":"x"}]})", "aiCatalog.personas[0].voice", "an unknown persona key"},
        {R"({"levels":[{"level":1,"label":"X"}],"personas":[{"id":"p","label":"P","hidden":1}]})", "aiCatalog.personas[0].hidden", "hidden not a bool"},
        {R"({"levels":[{"level":1,"label":"X"}],)" + goodP + R"(,"extra":1})", "aiCatalog.extra", "an unknown catalogue key"},
    };
    for (const Bad& b : bads) Check(!load(b.cat, &f) && f == b.field, "aiCatalog refused (" + b.what + "): expected " + b.field + ", got '" + f + "'");
    fs::remove_all(tmp, ec);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--v020") == 0) {
        World w = MakeWorld();
        for (const V020& v : kV020) {
            Resolved r;
            const auto p = ValidateText(v.doc, w.reg, &r);
            printf("%s %s\n", r.sha256.c_str(), p.empty() ? "" : ProblemsJson(p).c_str());
        }
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--schema") == 0) {
        printf("%s\n", StaticSchema().c_str());
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--resolved") == 0) {
        World w = MakeWorld();
        Resolved r;
        const auto p = ValidateText(kSandwormsDoc, w.reg, &r);
        if (!p.empty()) {
            printf("%s\n", ProblemsJson(p).c_str());
            return 1;
        }
        printf("%s\n", r.canonical.c_str());
        return 0;
    }
    HashBasics();
    World w = MakeWorld();
    RegistryShape(w);
    HashStable(w.reg);
    ResolveSandworms(w.reg);
    Errors(w.reg);
    Teams(w.reg);
    V020Hashes();
    Roster();
    SpiceAiCatalog();
    PlanEquals020();
    Availability();
    Schema(w);
    SpiceModes();
    Drafts();
    printf("rules_doc_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
