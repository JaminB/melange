// Offline self-test of the rules document (src/rules/doc.*), the registry (registry.*), the draft file (draft.*) and
// spice.json "modes" / "matchSettings" (mods/spice.cpp). The styles come from the fixtures rules_fields_selftest uses:
// LOCAL.XOM's 18 built-in styles (tests/fixtures/rules/local-schemes.json) and the Kanly, Kanly Melee and Sandworms
// scheme files resolved over their base as the schemes builder does. The Sandtide manifest with a modes block is
// tests/fixtures/rules/mods/sandtide/spice.json.
//   rules_doc_selftest              run the checks (exit code 0 = all passed)
//   rules_doc_selftest --resolved   print the resolved Sandworms document the expected-bytes fixture holds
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
    return in;
}

struct World {
    Registry reg;
    std::vector<RegistryError> errors;
    sp::Manifest sandtide;
};

World MakeWorld(bool sandtideOn = true, bool extraMatchSettings = false) {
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
    int w[4] = {0, 0, 0, 0}, l[4] = {0, 0, 0, 0};
    int i = 0;
    for (int x : worms) w[i++] = x;
    i = 0;
    for (int x : lobby) l[i++] = x;
    const auto r = melange::teams::Plan(w, l, n, cap);
    std::string s;
    const int shown = n < 1 ? 1 : n > 4 ? 4 : n;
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
    Check(kMaxPerTeam == 8 && kMaxTotal == 16 && kMaxTeams == 4 && melange::teams::kMaxSlots == 32, "the team limits");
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
    Check(PlanText({5}, 0) == "5 5" && PlanText({5, 5, 5, 5, 5}, 9) == "4/4/4/4 clamped 16", "nTeams is held to 1..4");
    {
        int w[4] = {8, 8, 8, 8};
        const auto r2 = melange::teams::Plan(w, nullptr, 3);
        Check(r2.requested[0] == 8 && r2.requested[2] == 8 && r2.requested[3] == 0 && r2.counts[3] == 0 && r2.total == 16 && r2.clamped,
              "requested keeps the pre-cap counts, unused teams are 0");
    }
}
}  // namespace

int main(int argc, char** argv) {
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
    Availability();
    Schema(w);
    SpiceModes();
    Drafts();
    printf("rules_doc_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
