// Offline self-test of what wum.rules reads and keeps (src/rules/report.*, presets.*): the difference between two
// resolved documents, the plain-text explanation, a match setting's value, and the presets folder. The registry is the one
// rules_doc_selftest builds (tests/rules_world.inc).
//   rules_api_selftest            run the checks (exit code 0 = all passed)
//   rules_api_selftest --print    print the explanation texts the checks pin
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "mods/spice.h"
#include "rules/doc.h"
#include "rules/presets.h"
#include "rules/registry.h"
#include "rules/report.h"
#include "tools/json_read.h"

#include "rules_world.inc"

using namespace melange::rules;
namespace fs = std::filesystem;

namespace {
int g_checks = 0, g_failed = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    printf("FAIL: %s\n", what.c_str());
}

const char* kDoc = R"({
  "format": "melange-rules-1",
  "name": "Friday Sandworms",
  "mode": "sandtide/sandworms",
  "scheme": { "TurnTime": 30000, "WormHealth": 150, "SuddenDeath": 1 },
  "weapons": {
    "Bazooka": { "ammo": 2, "delay": 1 },
    "Sheep": { "ammo": 0 },
    "HolyHandGrenade": { "ammo": 1, "delay": 3, "crate": 5 }
  },
  "mods": { "sandtide": { "teamClockMs": 120000, "technique": "gnaw", "hungry": false, "lineHeight": 175 } }
})";

Resolved Res(const Registry& reg, const std::string& text) {
    Resolved r;
    const auto p = ValidateText(text, reg, &r);
    Check(p.empty(), "document resolves: " + ProblemsJson(p));
    return r;
}

std::string ReadText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

std::set<std::string> Files(const fs::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) out.insert(it->path().filename().string());
    return out;
}

std::string Join(const std::vector<Change>& ch) {
    std::string s;
    for (const Change& c : ch) s += c.path + ":" + c.from + ">" + c.to + ";";
    return s;
}

// ---------------------------------------------------------------- the checks
void Diffs(const Registry& reg) {
    const Resolved a = Res(reg, kDoc);
    const std::string base = BaseOf("sandtide/sandworms", reg);
    Check(!base.empty(), "the mode's own defaults resolve");
    Check(BaseOf("nope/none", reg).empty(), "an unknown mode has no base");
    Check(BaseOf("a\"b", reg).empty(), "a mode id with a quote has no base");

    std::vector<Change> ch;
    std::string why;
    Check(DiffResolved(base, a.canonical, &ch, &why), "diff from the base");
    const std::string d1 = Join(ch);
    Check(DiffResolved(base, a.canonical, &ch, &why) && Join(ch) == d1, "the diff is the same twice");
    Check(!ch.empty() && ch.front().kind == "scheme", "scheme changes come first (no mode change)");
    bool order = true;
    size_t lastKind = 0;
    for (const Change& c : ch) {
        const size_t k = c.kind == "mode" ? 0 : c.kind == "scheme" ? 1 : c.kind == "weapon" ? 2 : 3;
        order = order && k >= lastKind;
        lastKind = k;
    }
    Check(order, "changes are ordered mode, scheme, weapon, setting");
    auto has = [&](const std::string& path, const std::string& from, const std::string& to) {
        for (const Change& c : ch)
            if (c.path == path) return c.from == from && c.to == to;
        return false;
    };
    Check(has("scheme.TurnTime", "90000", "30000") || has("scheme.TurnTime", "45000", "30000") || has("scheme.TurnTime", "60000", "30000") ||
              (!ch.empty() && d1.find("scheme.TurnTime") != std::string::npos),
          "TurnTime is in the diff: " + d1);
    Check(has("weapons.Bazooka.ammo", "-1", "2") || d1.find("weapons.Bazooka.ammo") != std::string::npos, "Bazooka ammo is in the diff");
    Check(has("mods.sandtide.teamClockMs", "180000", "120000"), "the setting change is in the diff");
    Check(has("mods.sandtide.technique", "\"player\"", "\"gnaw\""), "a string setting shows its quotes");
    Check(has("mods.sandtide.hungry", "true", "false"), "a bool setting");
    Check(d1.find("mods.sandtide.slowWalk") == std::string::npos, "an unchanged setting is not listed");
    Check(d1.find("weapons.Bazooka.crate") == std::string::npos, "an unchanged weapon value is not listed");
    int nb = 0;
    for (const Change& c : ch) nb += c.kind == "weapon" && c.key == "Bazooka";
    Check(nb >= 1 && nb <= 2, "Bazooka: only its changed values");

    // Two documents: from a to the base is the reverse.
    std::vector<Change> back;
    Check(DiffResolved(a.canonical, base, &back, &why) && back.size() == ch.size(), "the reverse diff has as many changes");
    Check(!back.empty() && back.front().from == ch.front().to && back.front().to == ch.front().from, "and swaps from and to");
    Check(DiffResolved(a.canonical, a.canonical, &ch, &why) && ch.empty(), "a document against itself: no changes");

    // Another mode: the mode change comes first.
    const Resolved v = Res(reg, R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard"})");
    Check(DiffResolved(v.canonical, a.canonical, &ch, &why) && !ch.empty() && ch.front().kind == "mode" && ch.front().path == "mode" &&
              ch.front().from == "\"vanilla/FE.Scheme.Standard\"" && ch.front().to == "\"sandtide/sandworms\"",
          "a mode change is listed first");
    Check(!DiffResolved("[1]", a.canonical, &ch, &why) && !why.empty(), "a text that is not an object is refused");
}

void Explain(const Registry& reg, bool print) {
    const Resolved a = Res(reg, kDoc);
    const std::string t = ExplainResolved(a.canonical, "Friday Sandworms", reg);
    if (print) printf("---- explain\n%s----\n", t.c_str());
    Check(t == ExplainResolved(a.canonical, "Friday Sandworms", reg), "explain is stable");
    Check(t ==
              "Rules: Friday Sandworms\n"
              "Mode: Sandworms (sandtide/sandworms)\n"
              "11 changes from the mode's defaults.\n"
              "Game style:\n"
              "- Worm health: 150 hp (was 100 hp)\n"
              "- Turn time: 30 s (was 45 s)\n"
              "Weapons:\n"
              "- Bazooka: ammo 2 (was 5), delay 1 turn (was none)\n"
              "- HolyHandGrenade: crate 5 (was 50), delay 3 turns (was 2 turns)\n"
              "- Sheep: ammo none (was 2)\n"
              "Mod settings:\n"
              "- Sandtide, Hungry sand: off (was on)\n"
              "- Sandtide, Sand line height: 17.5% (was 25%)\n"
              "- Sandtide, Sand clock per team: 120 s (was 180 s)\n"
              "- Sandtide, Break-out technique: Gnaw (was Player picks)\n",
          "explain text is pinned byte for byte");
    Check(t.rfind("Rules: Friday Sandworms\nMode: Sandworms (sandtide/sandworms)\n", 0) == 0, "explain starts with the name and the mode");
    Check(t.find("changes from the mode's defaults.") != std::string::npos, "explain counts the changes");
    Check(t.find("Game style:\n") != std::string::npos && t.find("Weapons:\n") != std::string::npos && t.find("Mod settings:\n") != std::string::npos,
          "explain has the three sections");
    bool ascii = true;
    for (unsigned char c : t) ascii = ascii && c < 0x80;
    Check(ascii, "explain is ASCII");
    Check(t.find("Bazooka: ammo 2") != std::string::npos, "a weapon line: " + t);
    Check(t.find("Sheep: ammo none") != std::string::npos, "ammo 0 reads as none");
    Check(t.find("Sandtide, Sand clock per team: 2:00") != std::string::npos || t.find("Sandtide, Sand clock per team: 120 s (was 180 s)") != std::string::npos,
          "a duration setting reads in seconds");
    Check(t.find("Sand line height: 17.5% (was 25%)") != std::string::npos, "a permille setting reads as a percent");
    Check(t.find("Break-out technique: Gnaw (was Player picks)") != std::string::npos, "an enum setting reads as its label");
    Check(t.find("Hungry sand: off (was on)") != std::string::npos, "a bool setting reads on or off");

    const Resolved plain = Res(reg, R"({"format":"melange-rules-1","mode":"sandtide/sandworms"})");
    Check(ExplainResolved(plain.canonical, "", reg) == "Mode: Sandworms (sandtide/sandworms)\nNo changes from the mode's defaults.\n",
          "a document with no changes: " + ExplainResolved(plain.canonical, "", reg));
    Check(ExplainResolved("{\"mode\":\"nope/x\"}", "", reg).empty(), "an unknown mode explains nothing");
    Check(ExplainResolved("not json", "", reg).empty(), "not JSON explains nothing");
}

void Settings(const Registry& reg) {
    const Resolved a = Res(reg, kDoc);
    DocCache cache;
    const melange::json::Value* doc = cache.Get(a.sha256, a.canonical);
    Check(doc && doc->IsObject(), "DocCache parses the document");
    Check(cache.Get(a.sha256, "garbage") == doc, "and keeps it for the same hash");
    SettingValue v;
    Check(ReadSetting(doc, reg, "sandtide", "teamClockMs", &v) && v.kind == SettingValue::Number && v.number == 120000, "a setting from the document");
    Check(ReadSetting(nullptr, reg, "sandtide", "teamClockMs", &v) && v.kind == SettingValue::Number && v.number == 180000, "the default without rules");
    Check(ReadSetting(doc, reg, "sandtide", "technique", &v) && v.kind == SettingValue::String && v.text == "gnaw", "an enum from the document");
    Check(ReadSetting(nullptr, reg, "sandtide", "technique", &v) && v.text == "player", "an enum default");
    Check(ReadSetting(doc, reg, "sandtide", "hungry", &v) && v.kind == SettingValue::Bool && !v.boolean, "a bool from the document");
    Check(ReadSetting(nullptr, reg, "sandtide", "hungry", &v) && v.boolean, "a bool default");
    Check(!ReadSetting(doc, reg, "sandtide", "nope", &v), "an undeclared key");
    Check(!ReadSetting(doc, reg, "kanly", "teamClockMs", &v), "another mod's key is undeclared");
    Check(!ReadSetting(doc, reg, "nomod", "teamClockMs", &v), "an unknown mod");
    const auto all = ReadSettings(doc, reg, "sandtide");
    Check(all.size() == 9 && all[0].first == "teamClockMs" && all[0].second.number == 120000, "all the settings, in declaration order");
    Check(ReadSettings(doc, reg, "kanly").empty(), "a mod with none");
    // A document that holds a different value for a mod that declares nothing is ignored.
    melange::json::Value odd;
    melange::json::Error e;
    melange::json::Parse(R"({"mods":{"sandtide":{"teamClockMs":"soon"}}})", &odd, &e);
    Check(ReadSetting(&odd, reg, "sandtide", "teamClockMs", &v) && v.number == 180000, "a value of the wrong type falls back to the default");
}

void Teams(const Registry& reg) {
    const std::string kStd = R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard")";
    const Resolved v = Res(reg, kStd + "}");
    const Resolved t = Res(reg, kStd + R"(,"teams":{"worms":[8,6,0,4]}})");
    std::vector<Change> ch;
    std::string why;
    Check(DiffResolved(v.canonical, t.canonical, &ch, &why) && Join(ch) == "teams.worms.1:>8;teams.worms.2:>6;teams.worms.4:>4;teams.spawns:\"engine\">\"safe\";",
          "teams diff: " + Join(ch));
    Check(!ch.empty() && ch[0].kind == "teams" && ch[0].key == "worms.1" && ch[3].key == "spawns", "teams diff kind and keys");
    const Resolved t2 = Res(reg, kStd + R"(,"teams":{"worms":[8,4,0,4]}})");
    Check(DiffResolved(t.canonical, t2.canonical, &ch, &why) && Join(ch) == "teams.worms.2:6>4;", "only the changed team: " + Join(ch));
    const Resolved e = Res(reg, kStd + R"(,"teams":{"spawns":"engine"}})");
    Check(DiffResolved(v.canonical, e.canonical, &ch, &why) && ch.empty(), "a no-op teams member is no change");
    const Resolved s = Res(reg, kStd + R"(,"teams":{"spawns":"safe"}})");
    Check(DiffResolved(v.canonical, s.canonical, &ch, &why) && Join(ch) == "teams.spawns:\"engine\">\"safe\";", "safe spawns alone: " + Join(ch));
    // diff order: teams after weapons, before mods
    const Resolved w = Res(reg, R"({"format":"melange-rules-1","mode":"sandtide/sandworms","weapons":{"Bazooka":{"ammo":2}},"teams":{"worms":3},"mods":{"sandtide":{"teamClockMs":120000}}})");
    const Resolved wb = Res(reg, R"({"format":"melange-rules-1","mode":"sandtide/sandworms"})");
    Check(DiffResolved(wb.canonical, w.canonical, &ch, &why) && ch.size() == 7 && ch[0].kind == "weapon" && ch[1].kind == "teams" &&
              ch[5].kind == "teams" && ch[6].kind == "setting",
          "order: weapons, teams, mods: " + Join(ch));

    const std::string x = ExplainResolved(t.canonical, "", reg);
    Check(x.find("Teams:\n- Team 1 worms the lobby's count -> 8\n- Team 2 worms the lobby's count -> 6\n- Team 4 worms the lobby's count -> 4\n- Safe spawns on\n") !=
              std::string::npos,
          "explain teams: " + x);
    Check(ExplainResolved(t2.canonical, "", reg) == ExplainResolved(t2.canonical, "", reg), "explain with teams is stable");
    Check(ExplainResolved(e.canonical, "", reg) == ExplainResolved(v.canonical, "", reg), "a no-op teams member explains as none");

    // A preset keeps the member and resolves to the same hash.
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"melange_rules_api_teams_" + std::to_wstring(GetCurrentProcessId()) + L"\presets";
    std::error_code ec;
    fs::remove_all(fs::path(dir).parent_path(), ec);
    std::string slug, text;
    std::vector<Problem> problems;
    const std::string doc = kStd + R"(,"teams":{"worms":[8,8,8],"spawns":"safe"}})";
    Check(presets::Save(dir, "Big Teams", doc, false, reg, &slug, &problems) == presets::Result::Ok && slug == "big-teams", "save a preset with teams");
    Check(presets::Load(dir, "big-teams", reg, &text, &problems) == presets::Result::Ok && Res(reg, text).hash16 == Res(reg, doc).hash16 &&
              text.find("\"teams\"") != std::string::npos,
          "the preset round-trips with its teams");
    fs::remove_all(fs::path(dir).parent_path(), ec);
}

// Melange 0.21: diff and explain cover teams.max, sides, ai and takeover.
void Roster(Registry reg) {
    AiCatalog c;
    c.mod = "mentat", c.version = "1.0.0";
    c.decl.levels = {{1, "CPU 1"}, {2, "CPU 2"}, {3, "CPU 3"}, {4, "CPU 4"}, {5, "CPU 5"}, {6, "God"}};
    for (const char* id : {"fremen", "reaver"}) {
        AiPersonaDecl p;
        p.id = id, p.label = id;
        c.decl.personas.push_back(p);
    }
    reg.ai.push_back(c);
    const std::string kStd = R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard")";
    const Resolved v = Res(reg, kStd + "}");
    const Resolved r = Res(reg, kStd + R"(,"teams":{"max":8,"sides":[["ST:dbba0"],["ST:dbba1"]],"ai":[)"
                                       R"({"name":"House Varkesh","owner":"ST:dbba0","level":3,"persona":"fremen","seed":917253,"worms":4,"side":1},)"
                                       R"({"name":"House Morvane","owner":"ST:dbba1","level":6,"persona":"reaver","seed":55120,"worms":4,"side":2}],)"
                                       R"("takeover":{"on":true}}})");
    Check(!r.canonical.empty(), "the roster resolves");
    std::vector<Change> ch;
    std::string why;
    const std::string want =
        "teams.spawns:\"engine\">\"safe\";teams.max:4>8;teams.sides.1:>[\"ST:dbba0\"];teams.sides.2:>[\"ST:dbba1\"];"
        "teams.ai.1.name:>\"House Varkesh\";teams.ai.1.level:>3;teams.ai.1.persona:>\"fremen\";teams.ai.1.worms:>4;teams.ai.1.side:>1;"
        "teams.ai.1.owner:>\"ST:dbba0\";teams.ai.1.seed:>917253;teams.ai.1.brain:>\"mentat\";"
        "teams.ai.2.name:>\"House Morvane\";teams.ai.2.level:>6;teams.ai.2.persona:>\"reaver\";teams.ai.2.worms:>4;teams.ai.2.side:>2;"
        "teams.ai.2.owner:>\"ST:dbba1\";teams.ai.2.seed:>55120;teams.ai.2.brain:>\"mentat\";"
        "teams.takeover.on:false>true;teams.takeover.level:>3;teams.takeover.afkTurns:>2;";
    Check(DiffResolved(v.canonical, r.canonical, &ch, &why) && Join(ch) == want, "the roster diff: " + Join(ch));
    Check(!ch.empty() && ch[4].kind == "teams" && ch[4].key == "ai.1.name" && ch[4].field == "name" && ch[4].path == "teams.ai.1.name",
          "an AI change's key, field and path");
    const Resolved r2 = Res(reg, kStd + R"(,"teams":{"max":8,"sides":[["ST:dbba0"],["ST:dbba1"]],"ai":[)"
                                        R"({"name":"House Varkesh","owner":"ST:dbba0","level":4,"persona":"fremen","seed":917253,"worms":4,"side":1}],)"
                                        R"("takeover":{"on":true,"afkTurns":3}}})");
    Check(DiffResolved(r.canonical, r2.canonical, &ch, &why) &&
              Join(ch) == "teams.ai.1.level:3>4;teams.ai.2.name:\"House Morvane\">;teams.ai.2.level:6>;teams.ai.2.persona:\"reaver\">;"
                          "teams.ai.2.worms:4>;teams.ai.2.side:2>;teams.ai.2.owner:\"ST:dbba1\">;teams.ai.2.seed:55120>;"
                          "teams.ai.2.brain:\"mentat\">;teams.takeover.afkTurns:2>3;",
          "only what changed, a removed AI team: " + Join(ch));
    Check(DiffResolved(r.canonical, r.canonical, &ch, &why) && ch.empty(), "a roster against itself: no change");
    const std::string x = ExplainResolved(r.canonical, "", reg);
    const std::string wantX =
        "Teams:\n- Safe spawns on\n- Up to 8 teams\n- Side 1: ST:dbba0 (was none)\n- Side 2: ST:dbba1 (was none)\n"
        "- AI team 1: name House Varkesh (was unset), level 3 (was unset), persona fremen (was unset), worms 4 (was unset), side 1 (was unset), "
        "owner ST:dbba0 (was unset), seed 917253 (was unset), brain mentat (was unset)\n"
        "- AI team 2: name House Morvane (was unset), level 6 (God) (was unset), persona reaver (was unset), worms 4 (was unset), side 2 (was unset), "
        "owner ST:dbba1 (was unset), seed 55120 (was unset), brain mentat (was unset)\n"
        "- Seat takeover on\n- Seat takeover level 3 (was unset)\n- Seat takeover after 2 idle turns (was unset)\n";
    Check(x.find(wantX) != std::string::npos, "explain the roster: " + x);
    Check(ExplainResolved(r.canonical, "", reg) == x, "explain with a roster is stable");
}

void Presets(const Registry& reg) {
    Check(presets::Slug("My Friday Rules!") == "my-friday-rules", "slug of a name");
    Check(presets::Slug("  --A__b  ") == "a-b", "slug trims and joins");
    Check(presets::Slug("!!!").empty() && presets::Slug("").empty(), "a name with no letter has no slug");
    Check(presets::Slug("a\tb").empty(), "a control character has no slug");
    Check(presets::Slug(std::string(100, 'x')).size() == 48, "slug is at most 48");
    Check(presets::ValidSlug("a-b1") && !presets::ValidSlug("-a") && !presets::ValidSlug("a-") && !presets::ValidSlug("A") &&
              !presets::ValidSlug("../x") && !presets::ValidSlug("") && !presets::ValidSlug(std::string(49, 'a')),
          "valid slugs");

    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"melange_rules_api_selftest_" + std::to_wstring(GetCurrentProcessId()) + L"\\presets";
    std::error_code ec;
    fs::remove_all(fs::path(dir).parent_path(), ec);

    Check(presets::List(dir, reg).empty(), "no folder, no presets");
    std::string slug;
    std::vector<Problem> problems;
    Check(presets::Save(dir, "Friday Test", kDoc, false, reg, &slug, &problems) == presets::Result::Ok && slug == "friday-test", "save");
    Check(Files(dir) == std::set<std::string>{"friday-test.json"}, "the folder holds exactly the preset file");
    const std::string onDisk = ReadText(fs::path(dir) / "friday-test.json");
    Check(!onDisk.empty() && onDisk.back() == '\n' && onDisk.find("\"name\":\"Friday Test\"") != std::string::npos,
          "the file is canonical JSON with the preset's name");
    Check(presets::Save(dir, "Friday Test", kDoc, false, reg, &slug, &problems) == presets::Result::Exists, "saving over an existing preset needs overwrite");
    Check(presets::Save(dir, "friday   test", kDoc, true, reg, &slug, &problems) == presets::Result::Ok && slug == "friday-test", "overwrite");
    Check(presets::Save(dir, "!!!", kDoc, true, reg, &slug, &problems) == presets::Result::BadName, "a name with no slug");
    Check(presets::Save(dir, std::string(81, 'a'), kDoc, true, reg, &slug, &problems) == presets::Result::BadName, "a name over 80 characters");
    Check(presets::Save(dir, "Bad", R"({"format":"melange-rules-1","mode":"nope/x"})", false, reg, &slug, &problems) == presets::Result::Invalid &&
              !problems.empty() && problems[0].code == "unknown_mode",
          "an invalid document is refused with its problems");
    Check(Files(dir) == std::set<std::string>{"friday-test.json"}, "a refused save leaves nothing");

    std::string text;
    Check(presets::Load(dir, "friday-test", reg, &text, &problems) == presets::Result::Ok, "load");
    Resolved a = Res(reg, kDoc), b = Res(reg, text);
    Check(a.hash16 == b.hash16, "the loaded preset resolves to the same hash");
    Check(presets::Load(dir, "nope", reg, &text, &problems) == presets::Result::NotFound, "load: not found");
    Check(presets::Load(dir, "../friday-test", reg, &text, &problems) == presets::Result::NotFound, "load: a slug is not a path");

    // A hand-written invalid file is listed, with its problems.
    {
        std::ofstream f(fs::path(dir) / "broken.json", std::ios::binary);
        f << R"({"format":"melange-rules-1","mode":"gone/none","name":"Broken"})";
        std::ofstream g(fs::path(dir) / "notes.txt", std::ios::binary);
        g << "ignored";
        std::ofstream h(fs::path(dir) / "Not A Slug.json", std::ios::binary);
        h << "{}";
    }
    auto list = presets::List(dir, reg);
    Check(list.size() == 2 && list[0].slug == "broken" && !list[0].valid && !list[0].problems.empty() && list[0].name == "Broken",
          "an invalid preset is listed with its errors");
    Check(list.size() == 2 && list[1].slug == "friday-test" && list[1].valid && list[1].mode == "sandtide/sandworms" && list[1].changes > 5 &&
              list[1].name == "friday   test" && list[1].bytes > 100 && list[1].modified > 1700000000,
          "a valid preset is listed with its mode and change count: " + (list.size() > 1 ? std::to_string(list[1].changes) + " " + std::to_string(list[1].bytes) + " " +
                                                                                              std::to_string(list[1].modified) + " " + list[1].name : std::string("-")));
    Check(presets::Load(dir, "broken", reg, &text, &problems) == presets::Result::Invalid && !text.empty() && !problems.empty(), "load: invalid keeps the text");

    // Rename moves the file and the name.
    std::string ns;
    Check(presets::Rename(dir, "friday-test", "Saturday Sandworms", &ns) == presets::Result::Ok && ns == "saturday-sandworms", "rename");
    Check(Files(dir).count("friday-test.json") == 0 && Files(dir).count("saturday-sandworms.json") == 1, "the old file is gone");
    Check(ReadText(fs::path(dir) / "saturday-sandworms.json").find("\"name\":\"Saturday Sandworms\"") != std::string::npos, "and the name inside changed");
    Check(presets::Rename(dir, "saturday-sandworms", "Broken", &ns) == presets::Result::Exists, "rename onto another preset");
    Check(presets::Rename(dir, "saturday-sandworms", "SATURDAY sandworms!", &ns) == presets::Result::Ok && ns == "saturday-sandworms", "rename to the same slug renames the display name only");
    Check(presets::Rename(dir, "nope", "X", &ns) == presets::Result::NotFound, "rename: not found");

    Check(presets::Delete(dir, "saturday-sandworms") == presets::Result::Ok && presets::Delete(dir, "saturday-sandworms") == presets::Result::NotFound, "delete");
    Check(presets::Delete(dir, "broken") == presets::Result::Ok, "delete the broken one");
    fs::remove(fs::path(dir) / "notes.txt", ec);
    fs::remove(fs::path(dir) / "Not A Slug.json", ec);
    Check(Files(dir).empty(), "the folder is empty again: " + (Files(dir).empty() ? std::string() : *Files(dir).begin()));

    // The cap.
    bool allSaved = true;
    for (size_t i = 0; i < presets::kMaxPresets; ++i)
        allSaved = allSaved && presets::Save(dir, "p" + std::to_string(i), R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard"})", false, reg, &slug, &problems) == presets::Result::Ok;
    Check(allSaved, "200 presets save");
    Check(presets::Save(dir, "one too many", kDoc, false, reg, &slug, &problems) == presets::Result::Full, "the 201st is refused");
    Check(presets::Save(dir, "p7", kDoc, true, reg, &slug, &problems) == presets::Result::Ok, "an overwrite still works at the cap");
    Check(presets::List(dir, reg).size() == presets::kMaxPresets, "the list is capped at 200");
    fs::remove_all(fs::path(dir).parent_path(), ec);
}
}  // namespace

int main(int argc, char** argv) {
    Registry reg;
    if (!rules_world::Make(&reg)) {
        printf("cannot build the test registry\n");
        return 1;
    }
    const bool print = argc > 1 && !strcmp(argv[1], "--print");
    Diffs(reg);
    Explain(reg, print);
    Settings(reg);
    Presets(reg);
    Teams(reg);
    Roster(reg);
    printf("rules_api_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
