// Offline self-test of what applying a rules document writes (src/rules/apply_plan.*): the SchemeData layout table, the
// plan made from a resolved document, the EditContainer chunk, the expected read-back and the dereferencing scheme fnv
// (checked against a value computed independently). The game side (apply.cpp) is tested in game. Exit 0 = all passed.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "rules/apply_plan.h"
#include "rules/doc.h"
#include "rules/registry.h"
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

std::string ReadText(const std::string& rel) {
    std::ifstream f(kRoot + "/" + rel, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool Has(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s) return true;
    return false;
}

Lit FromJson(const js::Value& v) {
    if (v.IsBool()) return {Lit::Bool, v.boolean ? 1 : 0, {}};
    if (v.IsString()) return {Lit::Str, 0, v.string};
    return {Lit::Int, static_cast<int64_t>(v.number), {}};
}

std::vector<Style> BuiltIns() {
    std::vector<Style> out;
    js::Value doc;
    js::Error e;
    if (!js::Parse(ReadText("tests/fixtures/rules/local-schemes.json"), &doc, &e)) return out;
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

// SchemeData's 58 refs in the exe's schema order (ld-01, docs/rules-re.md section 0 and its prototype's table).
const char* const kSchemaOrder[kWeaponCount] = {
    "Airstrike", "BananaBomb", "BaseballBat", "Bazooka", "ClusterGrenade", "ConcreteDonkey", "CrateShower", "CrateSpy",
    "DoubleDamage", "Dynamite", "FirePunch", "GasCanister", "Girder", "Grenade", "HolyHandGrenade", "HomingMissile",
    "Jetpack", "Landmine", "NinjaRope", "OldWoman", "Parachute", "Prod", "SelectWorm", "Sheep", "Shotgun", "SkipGo",
    "SuperSheep", "Redbull", "Flood", "Armour", "WeaponFactoryWeapon", "AlienAbduction", "Fatkins", "Scouser",
    "NoMoreNails", "PoisonArrow", "SentryGun", "SniperRifle", "SuperAirstrike", "BubbleTrouble", "Starburst", "Surrender",
    "Binoculars", "MineLayerMystery", "MineTripletMystery", "BarrelTripletMystery", "FloodMystery", "DisarmMystery",
    "TeleportMystery", "QuickWalkMystery", "LowGravityMystery", "DoubleTurnTimeMystery", "HealthMystery", "DamageMystery",
    "SuperHealthMystery", "SpecialWeaponMystery", "BadPoisonMystery", "GoodPoisonMystery"};

int WeaponIndex(const char* key) {
    size_t n = 0;
    const Weapon* w = Weapons(&n);
    for (size_t i = 0; i < n; ++i)
        if (!strcmp(w[i].key, key)) return static_cast<int>(i);
    return -1;
}

void TestLayout() {
    size_t nw = 0;
    const Weapon* ws = Weapons(&nw);
    Check(nw == static_cast<size_t>(kWeaponCount), "58 weapons");
    for (size_t i = 0; i < nw; ++i) Check(!strcmp(ws[i].key, kSchemaOrder[i]), std::string("catalog weapon ") + std::to_string(i) + " is " + kSchemaOrder[i]);

    size_t nf = 0;
    const Field* fs = Fields(&nf);
    std::set<uint32_t> offs;
    for (size_t i = 0; i < nf; ++i) {
        uint32_t off = 0, size = 0;
        const bool has = ScalarOffset(fs[i].name, &off, &size);
        if (fs[i].type == FieldType::StrEnum) {
            Check(!has, std::string(fs[i].name) + " is a string, not a scalar slot");
            continue;
        }
        Check(has, std::string(fs[i].name) + " has an offset");
        Check(size == (fs[i].type == FieldType::Bool ? 1u : 4u), std::string(fs[i].name) + " size");
        Check(off + size <= kSchemeSize && (off >= 0x10c || off == 0x18), std::string(fs[i].name) + " offset in the scalar area");
        Check(offs.insert(off).second, std::string(fs[i].name) + " offset is unique");
    }
    uint32_t o = 0, s = 0;
    Check(ScalarOffset("TurnTime", &o, &s) && o == 0x124, "TurnTime +0x124");
    Check(ScalarOffset("WormHealth", &o, &s) && o == 0x11c, "WormHealth +0x11c");
    Check(ScalarOffset("Wins", &o, &s) && o == kSchemeWins, "Wins +0x114");
    Check(ScalarOffset("WindMaxStrength", &o, &s) && o == 0x18, "WindMaxStrength +0x18");
    Check(ScalarOffset("HelpPanelDelay", &o, &s) && o == 0x16c, "HelpPanelDelay +0x16c");
    Check(ScalarOffset("MineFactoryOn", &o, &s) && o == 0x172 && s == 1, "MineFactoryOn +0x172 byte");
    Check(!ScalarOffset("Name", &o, &s) && !ScalarOffset("Permanent", &o, &s) && !ScalarOffset("Lock", &o, &s), "Name, Permanent, Lock are never scalar writes");
}

SchemeImage Synthetic() {
    SchemeImage img;
    for (uint32_t i = 0; i < kSchemeSize; ++i) img.raw[i] = static_cast<uint8_t>((i * 7 + 3) & 0xff);
    img.name = "FE.Scheme.Standard";
    for (int i = 0; i < kWeaponCount; ++i) {
        img.w[i] = {i - 1, 2 * i, i % 3};
        img.has[i] = i != 5;
    }
    return img;
}

void TestFnv() {
    SchemeImage img = Synthetic();
    // Computed independently (Python, from ld-01's definition).
    Check(Hex16(SchemeFnv(img)) == "9f794f63478a5a58", "scheme fnv of the synthetic image is " + Hex16(SchemeFnv(img)));
    SchemeImage b = img;
    b.raw[0x170] ^= 0xff;   // Permanent: not hashed
    b.raw[0x10] ^= 0xff;    // header: not hashed
    b.assisted = "AssistedShot.Pro";
    Check(SchemeFnv(b) == SchemeFnv(img), "Permanent, the header and AssistedShotLevel are outside the fnv");
    b = img;
    b.SetI32(0x124, 20000);
    Check(SchemeFnv(b) != SchemeFnv(img), "TurnTime changes the fnv");
    b = img;
    b.w[23][0] = 0;
    Check(SchemeFnv(b) != SchemeFnv(img), "Sheep ammo changes the fnv");
    b = img;
    b.name = "FETXT.Scheme.Sandworms";
    Check(SchemeFnv(b) != SchemeFnv(img), "Name changes the fnv");
}

void TestPlanFixture() {
    const std::string text = ReadText("tests/fixtures/rules/sandworms-resolved.json");
    Plan p;
    std::string why;
    Check(MakePlan(text, &p, &why), "the Sandworms fixture makes a plan: " + why);
    Check(p.mode == "sandtide/sandworms" && p.schemeName == "FETXT.Scheme.Sandworms", "mode and schemeName");
    Check(p.assisted == "AssistedShot.Intermediate", "AssistedShotLevel");
    Check(p.scalars.size() == 27, "27 scalar writes (28 editable fields, one of them the string): " + std::to_string(p.scalars.size()));
    const int bz = WeaponIndex("Bazooka");
    Check(bz == 3 && p.weapons[bz][0] == 2 && p.weapons[bz][1] == 0 && p.weapons[bz][2] == 1, "Bazooka [2,0,1]");
    const std::string chunk = ScalarChunk(p);
    Check(chunk.rfind("local lock, s = EditContainer(\"GM.SchemeData\")\n", 0) == 0, "the chunk opens GM.SchemeData");
    const std::string close = "CloseContainer(lock)\n";
    Check(chunk.size() > close.size() && chunk.compare(chunk.size() - close.size(), close.size(), close) == 0, "the chunk closes it");
    for (const char* line : {"s.Name = \"FETXT.Scheme.Sandworms\"\n", "s.TurnTime = 30000\n", "s.TelepadsOn = true\n",
                             "s.MineFactoryOn = false\n", "s.AssistedShotLevel = \"AssistedShot.Intermediate\"\n", "s.Wins = 2\n"})
        Check(chunk.find(line) != std::string::npos, std::string("the chunk has ") + line);
    size_t quotes = 0;
    for (char c : chunk) quotes += c == '"';
    Check(quotes == 6, "the chunk quotes only GM.SchemeData, the Name and the AssistedShotLevel key");

    SchemeImage before = Synthetic();
    before.has[5] = true;
    const SchemeImage after = Expected(before, p);
    Check(after.name == "FETXT.Scheme.Sandworms" && after.I32(0x124) == 30000 && after.raw[0x171] == 1 && after.raw[0x172] == 0,
          "the expected image has the document's values");
    Check(after.w[bz][0] == 2 && after.w[bz][2] == 1, "the expected image has the weapons");
    Check(after.raw[0x170] == before.raw[0x170], "Permanent is left alone");
    const auto ch = Changes(before, after);
    Check(Has(ch, "Name FE.Scheme.Standard->FETXT.Scheme.Sandworms"), "Changes names the Name");
    Check(Has(ch, "TurnTime " + std::to_string(before.I32(0x124)) + "->30000"), "Changes names TurnTime");
    Check(Has(ch, "Bazooka.ammo 2->2") == false && Has(ch, "Bazooka.crate 6->0"), "Changes names only changed weapon values");
    Check(Changes(after, after).empty(), "no change from itself");
    const auto early = EarlyReadChanges(before, p);
    Check(Has(early, "Wins " + std::to_string(before.I32(0x114)) + "->2") && Has(early, "WindMaxStrength " + std::to_string(before.I32(0x18)) + "->3"),
          "the early-read changes are Wins and WindMaxStrength");
    SchemeImage same = before;
    same.SetI32(0x114, 2);
    same.SetI32(0x18, 3);
    Check(EarlyReadChanges(same, p).empty(), "no early-read change when they already match");
}

void TestPlanRefusals() {
    const std::string text = ReadText("tests/fixtures/rules/sandworms-resolved.json");
    Plan p;
    std::string why;
    auto refuses = [&](std::string t, const std::string& what) { Check(!MakePlan(t, &p, &why), "refused: " + what); };
    refuses("{}", "an empty object");
    refuses("[1]", "an array");
    std::string t = text;
    t.replace(t.find("\"resolved\":1"), 12, "\"resolved\":0");
    refuses(t, "an authoring form");
    t = text;
    t.replace(t.find("\"FETXT.Scheme.Sandworms\""), 24, "\"FETXT.Scheme.Sand\\\"worms\"");
    refuses(t, "a schemeName with a quote");
    t = text;
    t.replace(t.find("\"TurnTime\":30000"), 16, "\"TurnTime\":30000,\"Special\":0");
    refuses(t, "Special (not editable)");
    t = text;
    t.replace(t.find("\"TurnTime\":30000"), 16, "\"TurnTime\":30000,\"Bogus\":0");
    refuses(t, "an unknown field");
    t = text;
    t.replace(t.find("\"TurnTime\":30000"), 16, "\"TurnTime\":3");
    refuses(t, "TurnTime out of range");
    t = text;
    t.replace(t.find("\"Bazooka\":[2,0,1],"), 18, "");
    refuses(t, "a missing weapon");
    t = text;
    t.replace(t.find("\"Bazooka\":[2,0,1]"), 17, "\"Bazooka\":[2,0]");
    refuses(t, "a short weapon entry");
    t = text;
    t.replace(t.find("\"TelepadsOn\":true"), 17, "\"TelepadsOn\":1");
    refuses(t, "a bool written as a number");
}

// The acceptance document of ld-04 end to end: authoring form -> registry -> resolved -> plan.
void TestEndToEnd() {
    std::vector<RegistryError> errs;
    Registry reg = BuildRegistry(BuiltIns(), {}, nullptr, &errs);
    Check(errs.empty() && reg.FindMode("vanilla/FETXT.Scheme.QuickGame"), "a registry of the built-in styles");
    const char* doc =
        "{\"format\":\"melange-rules-1\",\"mode\":\"vanilla/FETXT.Scheme.QuickGame\",\"scheme\":{\"TurnTime\":20000,\"WormHealth\":150},"
        "\"weapons\":{\"Bazooka\":{\"ammo\":2,\"delay\":1},\"Sheep\":{\"ammo\":0}}}";
    Resolved r;
    const auto problems = ValidateText(doc, reg, &r);
    Check(problems.empty(), "the test document validates: " + ProblemsJson(problems));
    Plan p;
    std::string why;
    Check(MakePlan(r.canonical, &p, &why), "its resolved form makes a plan: " + why);
    Check(p.schemeName == "FETXT.Scheme.QuickGame", "Name stays the style's key");
    int tt = -1, wh = -1;
    for (const PlanScalar& s : p.scalars) {
        if (!strcmp(s.field->name, "TurnTime")) tt = s.value;
        if (!strcmp(s.field->name, "WormHealth")) wh = s.value;
    }
    Check(tt == 20000 && wh == 150, "TurnTime 20000, WormHealth 150");
    const int bz = WeaponIndex("Bazooka"), sh = WeaponIndex("Sheep");
    Check(p.weapons[bz][0] == 2 && p.weapons[bz][1] == 50 && p.weapons[bz][2] == 1, "Bazooka 2/50/1 (the style's crate kept)");
    Check(p.weapons[sh][0] == 0 && p.weapons[sh][1] == 50 && p.weapons[sh][2] == 0, "Sheep 0/50/0");
    // A resolved document validates as itself and plans the same.
    Resolved r2;
    Check(ValidateText(r.canonical, reg, &r2).empty() && r2.canonical == r.canonical, "the resolved form is stable");
}
}  // namespace

int main() {
    TestLayout();
    TestFnv();
    TestPlanFixture();
    TestPlanRefusals();
    TestEndToEnd();
    printf("rules_apply_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
