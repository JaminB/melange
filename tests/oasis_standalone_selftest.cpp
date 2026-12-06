// Offline self-test for the standalone-only file logic: no game, no server, no network.
//   ini_edit: reading and rewriting one key of Melange.ini without disturbing the rest of the file.
//   mods_provider: mods.list / mods.setEnabled against real spice.json files and thumper-state.json.
//   wormsign_provider: wormsign.library against real .wsr files, written with the same wsr::Writer the game uses.
// Exit code 0 = all passed.
#include <windows.h>

#include <cstdio>
#include <string>

#include "oasis/standalone/ini_edit.h"
#include "oasis/standalone/lua_check.h"
#include "oasis/standalone/water_sim.h"
#include "oasis/standalone/mods_provider.h"
#include "oasis/standalone/wormsign_provider.h"
#include "tools/json_read.h"
#include "wormsign/format.h"
#include "wormsign/records.h"

namespace ini = melange::oasis::standalone::ini;
namespace modsprov = melange::oasis::standalone::modsprov;
namespace wormsignprov = melange::oasis::standalone::wormsignprov;
namespace wsr = melange::wormsign::wsr;
namespace json = melange::json;

namespace {
int g_pass = 0, g_fail = 0;
void Expect(bool ok, const char* what, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

void WriteFile_(const std::wstring& path, const std::string& text) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

// ---------------------------------------------------------------- ini_edit
void TestIni() {
    const std::string text =
        "; header comment\r\n"
        "[Oasis]\r\n"
        "Enabled=1\r\n"
        "Port=8765            ; the first port to try\r\n"
        "\r\n"
        "[Logging]\r\n"
        "Enabled=1\r\n";

    Expect(ini::Get(text, "Oasis", "Port") == "8765", "Get reads an existing key");
    Expect(ini::Get(text, "Oasis", "Nope") == "", "Get on a missing key is empty");
    Expect(ini::Get(text, "Nope", "Port") == "", "Get on a missing section is empty");

    std::string out;
    Expect(ini::Set(text, "Oasis", "Port", "9000", &out), "Set an existing key succeeds");
    Expect(out.find("Port=9000            ; the first port to try") != std::string::npos, "Set keeps the inline comment", out);
    Expect(out.find("[Logging]\r\nEnabled=1") != std::string::npos, "Set leaves the rest of the file untouched");
    Expect(ini::Get(out, "Oasis", "Port") == "9000", "Get after Set round-trips");

    Expect(ini::Set(text, "Oasis", "MaxClients", "4", &out), "Set a missing key in an existing section succeeds");
    Expect(out.find("[Oasis]\r\nMaxClients=4\r\nEnabled=1") != std::string::npos, "new key lands right after the header", out);

    Expect(ini::Set(text, "NewMod", "Setting", "x", &out), "Set into a brand-new section succeeds");
    Expect(out.find("[NewMod]\r\nSetting=x\r\n") != std::string::npos, "new section is appended", out);
    Expect(out.substr(0, text.size()) == text, "the original bytes are untouched when only appending");

    Expect(!ini::Set(text, "Oasis", "Port", "no\nbreaks", &out), "Set refuses a value with a line break");
    Expect(!ini::Set(text, "Oasis", "Port", "has;semicolon", &out), "Set refuses a value with ';'");

    const std::string noEol = "[A]\nK=1";  // LF endings, no trailing newline
    Expect(ini::Set(noEol, "A", "K", "2", &out) && out == "[A]\nK=2", "LF endings and no trailing newline are preserved", out);
}

// ---------------------------------------------------------------- mods_provider
std::wstring MakeModsFixture() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t root[MAX_PATH];
    swprintf(root, MAX_PATH, L"%soasis_f_mods_%lu", tmp, GetCurrentProcessId());
    CreateDirectoryW(root, nullptr);
    CreateDirectoryW((std::wstring(root) + L"\\Mods").c_str(), nullptr);
    CreateDirectoryW((std::wstring(root) + L"\\Mods\\alpha").c_str(), nullptr);
    CreateDirectoryW((std::wstring(root) + L"\\Mods\\beta").c_str(), nullptr);
    CreateDirectoryW((std::wstring(root) + L"\\Mods\\.store").c_str(), nullptr);
    WriteFile_(std::wstring(root) + L"\\Mods\\.store\\installed.json", "{}");
    auto manifest = [](const char* id, bool defaultEnabled) {
        return std::string("{\"spiceVersion\":1,\"id\":\"") + id +
               "\",\"version\":\"1.0.0\",\"name\":\"" + id + "\",\"authors\":[\"t\"],"
               "\"melange\":{\"range\":\">=0.0.0\"},\"kind\":\"client-only\",\"defaultEnabled\":" +
               (defaultEnabled ? "true" : "false") + ",\"entry\":{\"client\":\"init.lua\"}}";
    };
    WriteFile_(std::wstring(root) + L"\\Mods\\alpha\\spice.json", manifest("alpha", true));
    WriteFile_(std::wstring(root) + L"\\Mods\\alpha\\init.lua", "-- alpha\n");
    WriteFile_(std::wstring(root) + L"\\Mods\\beta\\spice.json", manifest("beta", false));
    WriteFile_(std::wstring(root) + L"\\Mods\\beta\\init.lua", "-- beta\n");
    return root;
}

void TestMods() {
    const std::wstring root = MakeModsFixture();
    std::string list = modsprov::ListJson(root, "1.0.0");
    Expect(list.find("\"id\":\"alpha\"") != std::string::npos && list.find("\"id\":\"beta\"") != std::string::npos,
           "ListJson finds both mods", list);
    Expect(list.find("\".store\"") == std::string::npos, "ListJson skips the Store's .store folder", list);
    Expect(list.find("\"id\":\"alpha\",\"name\":\"alpha\",\"version\":\"1.0.0\",\"authors\":\"t\",\"kind\":\"client-only\","
                     "\"state\":\"enabled\"") != std::string::npos,
           "alpha defaults to enabled", list);
    Expect(list.find("\"id\":\"beta\"") < list.find("\"state\":\"disabled\"", list.find("\"id\":\"beta\"")), "beta defaults to disabled", list);

    Expect(modsprov::SetEnabled(root, "nope", true) == 0, "SetEnabled on an unknown id fails");
    Expect(modsprov::SetEnabled(root, "beta", true) == 1, "SetEnabled turns beta on");
    list = modsprov::ListJson(root, "1.0.0");
    const size_t betaPos = list.find("\"id\":\"beta\"");
    Expect(betaPos != std::string::npos && list.find("\"state\":\"enabled\"", betaPos) != std::string::npos, "beta is now enabled", list);
    Expect(list.find("\"on\":true", betaPos) != std::string::npos, "beta reports on for the Mods checkbox", list);

    std::string stateText;
    FILE* f = _wfopen((root + L"\\Mods\\thumper-state.json").c_str(), L"rb");
    Expect(f != nullptr, "thumper-state.json was written");
    if (f) {
        char buf[4096];
        const size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        stateText.assign(buf, n);
    }
    json::Value v;
    json::Error e;
    Expect(json::Parse(stateText, &v, &e), "thumper-state.json is valid JSON", stateText);
    const json::Value* en = v.Get("enabled");
    const json::Value* betaVal = en ? en->Get("beta") : nullptr;
    Expect(betaVal && betaVal->IsBool() && betaVal->boolean, "the persisted state has enabled.beta = true");

    // Store or local (Mods\.store\installed.json), the game's state names, and a broken spice.json listed, not dropped.
    WriteFile_(root + L"\\Mods\\.store\\installed.json", "{\"alpha\":{\"version\":\"1.0.0\"}}");
    CreateDirectoryW((root + L"\\Mods\\gamma").c_str(), nullptr);
    WriteFile_(root + L"\\Mods\\gamma\\spice.json", "{\"spiceVersion\":1,");
    list = modsprov::ListJson(root, "1.0.0");
    auto sourceOf = [&](const char* id) {
        const size_t at = list.find(std::string("\"id\":\"") + id + "\"");
        const size_t s = at == std::string::npos ? at : list.find("\"source\":\"", at);
        return s == std::string::npos ? std::string() : list.substr(s + 10, 5);
    };
    Expect(sourceOf("alpha") == "store" && sourceOf("beta") == "local", "alpha is from the Store, beta is local", list);
    const size_t gammaPos = list.find("\"id\":\"gamma\"");
    Expect(gammaPos != std::string::npos && list.find("\"state\":\"incompatible\"", gammaPos) != std::string::npos,
           "a broken spice.json is listed as incompatible", list);
    CreateDirectoryW((root + L"\\Mods\\delta").c_str(), nullptr);
    WriteFile_(root + L"\\Mods\\delta\\spice.json",
               "{\"spiceVersion\":1,\"id\":\"delta\",\"version\":\"1.0.0\",\"name\":\"delta\",\"melange\":{\"range\":\">=0.0.0\"},"
               "\"kind\":\"client-only\",\"permissions\":{\"unsafe\":true}}");
    list = modsprov::ListJson(root, "1.0.0");
    Expect(list.find("\"state\":\"pending-consent\"") != std::string::npos && list.find("pendingConsent") == std::string::npos,
           "states use the game's names (pending-consent)", list);

    // Forget drops the entry a removed plugin left behind (SetEnabled would refuse: the folder is gone).
    Expect(modsprov::Forget(root, "beta"), "Forget succeeds");
    melange::json::Value after;
    Expect(json::ParseFile(root + L"\\Mods\\thumper-state.json", &after, &e) && after.Get("enabled") && !after.Get("enabled")->Get("beta"),
           "Forget dropped enabled.beta");
    Expect(modsprov::Forget(root, "never-there"), "Forget of an unknown id is fine");

    Expect(!modsprov::ShowLocal(root), "show local is off by default");
    Expect(modsprov::SetShowLocal(root, true) && modsprov::ShowLocal(root), "show local persists");
    const std::string view = modsprov::ViewJson(root);
    Expect(view.find("\"showLocal\":true") != std::string::npos && view.find("\"notices\":[]") != std::string::npos, "mods.view", view);
    Expect(json::ParseFile(root + L"\\Mods\\thumper-state.json", &after, &e) && after.Get("enabled") && after.Get("enabled")->IsObject() &&
               after.Get("showLocal") && after.Get("showLocal")->boolean,
           "SetShowLocal keeps the other keys");
}
// ---------------------------------------------------------------- wormsign_provider
std::wstring MakeReplaysFixture() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wchar_t root[MAX_PATH];
    swprintf(root, MAX_PATH, L"%soasis_f_replays_%lu", tmp, GetCurrentProcessId());
    CreateDirectoryW(root, nullptr);
    const std::wstring dir = root;

    const std::string head =
        "{\"format\":1,\"engineHash\":1,\"exeBuild\":\"1077\",\"melange\":\"0.0.0-test\",\"startUnix\":1700000000,"
        "\"online\":false,\"contentHash\":\"deadbeef\"}";
    auto ticksOf = [](uint32_t n) {
        melange::wormsign::rec::TickChunk tc;
        for (uint32_t t = 0; t < n; ++t) {
            melange::wormsign::TickHash h{};
            h.tick = t;
            tc.Add(h);
        }
        return tc.Take();
    };
    const std::vector<uint8_t> ticks = ticksOf(100), ticks50 = ticksOf(50), ticks10 = ticksOf(10);

    wsr::Writer complete;
    complete.Open(dir + L"\\a.wsr");
    complete.Chunk(wsr::kHEAD, head.data(), head.size(), false);
    complete.Chunk(wsr::kTICK, ticks.data(), ticks.size(), true, 0, 99);
    complete.Close();

    wsr::Writer flagged;
    flagged.Open(dir + L"\\b.wsr");
    flagged.Chunk(wsr::kHEAD, head.data(), head.size(), false);
    flagged.Chunk(wsr::kTICK, ticks50.data(), ticks50.size(), true, 0, 49);
    const std::string dvrg = "{\"tick\":37}";  // the payload's shape isn't decoded here; only its presence is checked
    flagged.Chunk(wsr::kDVRG, dvrg.data(), dvrg.size(), false);
    flagged.Close();

    wsr::Writer truncated;
    truncated.Open(dir + L"\\c.wsr");
    truncated.Chunk(wsr::kHEAD, head.data(), head.size(), false);
    truncated.Chunk(wsr::kTICK, ticks10.data(), ticks10.size(), true, 0, 9);
    truncated.Abandon();  // no INDX, no trailer: a crash or Stop-Process would leave exactly this

    WriteFile_(dir + L"\\junk.wsr", "not a wsr file at all");
    return dir;
}

void TestWormsign() {
    const std::wstring root = MakeReplaysFixture();
    const std::string list = wormsignprov::ListJson(root);
    json::Value v;
    json::Error e;
    Expect(json::Parse(list, &v, &e) && v.IsArray(), "ListJson is a JSON array", list);

    auto entry = [&](const char* name) -> const json::Value* {
        for (const json::Value& x : v.items) {
            const json::Value* n = x.Get("name");
            if (n && n->IsString() && n->string == name) return &x;
        }
        return nullptr;
    };

    Expect(v.items.size() == 3, "junk.wsr (bad magic) is skipped, not crashed on", list);

    const json::Value* a = entry("a.wsr");
    Expect(a != nullptr, "a.wsr is listed");
    if (a) {
        Expect(a->Get("complete")->boolean, "a.wsr: complete (INDX and trailer present)");
        Expect(static_cast<int>(a->Get("ticks")->number) == 100, "a.wsr: 100 ticks", list);
        Expect(!a->Get("flagged")->boolean, "a.wsr: not flagged (no DVRG chunk)");
        Expect(a->Get("exeBuild")->string == "1077", "a.wsr: exeBuild from HEAD");
        Expect(a->Get("melange")->string == "0.0.0-test", "a.wsr: melange version from HEAD");
        Expect(!a->Get("pinned")->boolean, "a.wsr: pinned is always false standalone (no live library)");
    }

    const json::Value* b = entry("b.wsr");
    Expect(b != nullptr, "b.wsr is listed");
    if (b) Expect(b->Get("flagged")->boolean, "b.wsr: flagged (has a DVRG chunk)");

    const json::Value* c = entry("c.wsr");
    Expect(c != nullptr, "c.wsr is listed even without a trailer");
    if (c) {
        Expect(!c->Get("complete")->boolean, "c.wsr: incomplete (no INDX/trailer)");
        Expect(static_cast<int>(c->Get("ticks")->number) == 10, "c.wsr: the ticks written before the crash", list);
    }
}
}  // namespace

// The level-script syntax check: the Lua 5.0 dialect (no # or //), a line and a message on an error, never running it.
void TestLuaCheck() {
    using melange::oasis::standalone::CompileLua50;
    int line = -1;
    std::string msg;
    Expect(CompileLua50("", &line, &msg) && line == -1, "lua: an empty script compiles");
    Expect(CompileLua50("local t = {}\nfor k, v in pairs(t) do t[k] = v end\nwum.sim.every(1, function() error('never run') end)\n", &line, &msg),
           "lua: a 5.0 script compiles and is not run", msg);
    Expect(!CompileLua50("local a = 1\nb = = 2\n", &line, &msg) && line == 2 && !msg.empty() && msg.find("script.lua") == std::string::npos,
           "lua: a syntax error has its line and message", std::to_string(line) + " " + msg);
    Expect(!CompileLua50("local t = {}\nlocal n = #t\n", &line, &msg) && line == 2, "lua: # is not Lua 5.0", msg);
    Expect(!CompileLua50("if true then\n", &line, &msg) && line > 0, "lua: an unclosed block", msg);
}

// The water a level script makes by turn: two schedules (the second set from a turnStarted handler, as Caldera's
// phase 2), a wum.sim.every timer stepping Water.Level, functions the stand-in does not know, and a raise.
void TestWaterSim() {
    using melange::oasis::standalone::SimulateWater;
    using melange::oasis::standalone::WaterSim;
    std::string json, err;
    WaterSim o;
    o.turns = 6;
    o.ticksPerTurn = 100;
    o.start = 36;
    const char* phases =
        "wum.sim.waterSchedule{ startTurn = 2, step = 6, cap = 48, units = \"world\" }\n"
        "wum.events.on(\"sim.turnStarted\", function(name, turn)\n"
        "  if turn == 4 then wum.sim.waterSchedule{ startTurn = 5, step = 1, cap = 100, units = \"map\" } end\n"
        "  wum.sim.announce(\"hi\", 3)\n"
        "end)\n";
    Expect(SimulateWater(phases, o, &json, &err), "water: two phases run", err);
    // turn 1: 36; 2: 42; 3: 48 (cap, stops); 4: 48 (phase 2 set in the handler, starts at 5); 5: 68; 6: 88
    Expect(json.find("{\"turn\":3,\"world\":48") != std::string::npos && json.find("{\"turn\":5,\"world\":68") != std::string::npos &&
               json.find("{\"turn\":6,\"world\":88") != std::string::npos,
           "water: the first schedule caps, the second steps from its own start turn", json);
    Expect(json.find("\"wum.sim.announce\":6") != std::string::npos, "water: unknown functions do nothing and are counted", json);
    const char* every = "local n = 0\nwum.sim.every(50, function() n = n + 1; wum.sim.setData(\"Water.Level\", n * 10) end)\nerror('boom')\n";
    o.start = 0;
    Expect(SimulateWater(every, o, &json, &err), "water: a raise in the main chunk is reported, not fatal", err);
    Expect(json.find("{\"turn\":2,\"world\":20,\"end\":40}") != std::string::npos && json.find("boom") != std::string::npos,
           "water: every-timers step the water within turns", json);
    // a level by round, set from a turnStarted handler (Caldera's script): the round goes up once every team had a turn,
    // so with two teams turns 1-2 are round 1, 3-4 round 2, 5-6 round 3
    const char* rounds =
        "local LEVEL = { [1] = 20, [2] = 80, [3] = 140 }\n"
        "wum.events.on(\"sim.turnStarted\", function(name, turn, round)\n"
        "  if wum.sim.round() ~= round then error('round') end\n"
        "  wum.sim.setData(\"Water.Level\", LEVEL[round] or 200)\n"
        "end)\n";
    WaterSim r;
    r.turns = 6;
    r.ticksPerTurn = 100;
    Expect(SimulateWater(rounds, r, &json, &err) && json.find("{\"turn\":2,\"world\":20") != std::string::npos &&
               json.find("{\"turn\":3,\"world\":80") != std::string::npos && json.find("{\"turn\":6,\"world\":140") != std::string::npos &&
               json.find("\"errorCount\":0") != std::string::npos,
           "water: rounds are the teams' (two by default)", json);
    r.turnsPerRound = 3;
    Expect(SimulateWater(rounds, r, &json, &err) && json.find("{\"turn\":3,\"world\":20") != std::string::npos &&
               json.find("{\"turn\":4,\"world\":80") != std::string::npos,
           "water: turnsPerRound sets the teams", json);
    Expect(!SimulateWater("x = = 1", o, &json, &err) && !err.empty(), "water: a syntax error fails", err);
    Expect(SimulateWater("while true do end", o, &json, &err) && json.find("too long") != std::string::npos, "water: an endless loop is cut off", json);
}

int main() {
    TestIni();
    TestMods();
    TestWormsign();
    TestLuaCheck();
    TestWaterSim();

    printf("oasis_standalone_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
