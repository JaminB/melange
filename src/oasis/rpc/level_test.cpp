// level.test: builds a project into the Test workspace (server thread), registers and arms it, then starts Quick Game
// from the main thread once the level is registered at the frontend. {base: "Multi.<map>"} instead of a project arms
// the game's own level, with no Erg build: a vanilla baseline Test (erg-mcp's test {map, noLevel}) whose asserts and GL
// errors an Erg run is compared against. An attract demo is ended first with a key tap,
// since a StartGame posted during it asserts. Test states go out on the `erg` channel. levels.live changes map packs.
// A clean-room Test (cleanMods, postfx: false) suppresses the sim mods on the Test level and turns the post-FX stack
// off from the Test's start until it ends, fails or is disarmed; nothing is persisted. {teams: [{human, worms}, ...]}
// picks the Quick Game's start (a human against a computer team, the default, or 2-8 human teams) and the worms each
// team has (1-4; the Quick Game's own four when left out). {level: "<key>"} arms a level a map pack registered (its
// built files, its mesh banks and its pinned time of day, as a match from the menus loads it) instead of a project or a
// game level. {scheme: {name, fields: {<field>: number | bool}}} sets the match's game style: the style's Name and plain
// fields are written into GM.SchemeData when the match VM is made (levels::test::SetScheme), so a mod that keys on the
// style plays as it does from the Game Style list; a style's per-weapon ammo is not set (erg-mcp gives weapons).
#include <windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "assets/meshbank.h"
#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "erg/names.h"
#include "erg/quickstart.h"
#include "levels/engine.h"
#include "levels/factory.h"
#include "levels/test.h"
#include "lua/sim/bridge_internal.h"
#include "melange/jlog.h"
#include "melange/levels.h"
#include "melange/postfx.h"
#include "mods/lobby.h"
#include "oasis/providers.h"
#include "rules/teams_plan.h"
#include "teams/t8/t8.h"
#include "teams/w32/w32.h"
#include "oasis/rpc/level_test_teams.h"
#include "oasis/rpc/params.h"
#include "render/keytap.h"
#include "tools/json_mini.h"

namespace melange::oasis::providers {
namespace {
using rpc::Fail;

constexpr uint8_t kDikSpace = 0x39;
// Taps go on until the deadline: one asked while the demo is still loading is dropped unread.
constexpr ULONGLONG kStartWaitMs = 15000, kTapEveryMs = 1500;

std::atomic<bool> g_atFrontend{false}, g_inLobby{false}, g_quickOk{false}, g_attract{false}, g_loading{false};
std::mutex g_mx;
std::string g_startKey, g_startMode;   // the Quick Game start to post ("" for the default, HvC)
ULONGLONG g_startBy = 0, g_nextTap = 0;
int g_taps = 0;
struct CleanRoom {
    std::string key;
    bool mods = false, postfx = true;
};
CleanRoom g_clean;   // the Test that asked for one; under g_mx
// Mesh banks a Test asked for ({meshBanks: [{file, mod}]}): a project's own detail meshes, which an installed pack loads
// from its spice.json at launch and a Test of the project otherwise never has (its rocks did not draw). Loaded on the
// main thread at the frontend, before the Quick Game is posted; once a launch each (a section is burnt by one attempt,
// and a loaded mesh's name stays live in the GRM, so a changed bank needs a restart).
struct TestBank {
    std::string file, mod;
};
std::vector<TestBank> g_banks;        // queued; under g_mx
std::vector<std::string> g_banksDone;  // every file tried this launch, lower case; main thread

void LoadTestBanks() {
    std::vector<TestBank> banks;
    {
        std::lock_guard lk(g_mx);
        banks.swap(g_banks);
    }
    for (const TestBank& b : banks) {
        std::string low = b.file;
        for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        bool done = false;
        for (const std::string& d : g_banksDone) done |= d == low;
        if (done) {
            LOG_INFO("[erg] test: mesh bank %s was loaded earlier this launch (a changed bank needs a restart)", b.file.c_str());
            continue;
        }
        g_banksDone.push_back(low);
        std::string err;
        uint16_t section = 0;
        const bool ok = assets::meshes::LoadModBank(game::Widen(b.file), b.mod, &err, assets::meshes::kSceneBinWeapons, &section, true);
        if (ok) LOG_INFO("[erg] test: mesh bank %s (%s) loaded as section %u", b.file.c_str(), b.mod.c_str(), static_cast<unsigned>(section));
        else LOG_WARN("[erg] test: mesh bank %s (%s) not loaded: %s", b.file.c_str(), b.mod.c_str(), err.c_str());
        jlog::Rec("erg", ok ? jlog::Level::Info : jlog::Level::Warn, "test_bank").Str("file", b.file).Str("mod", b.mod).Bool("ok", ok).Uint("section", section).Str("error", err);
    }
}

bool OptFlag(const json::Value& v, const char* key, bool* out, Result& r) {
    const json::Value* m = v.Get(key);
    return !m || m->IsNull() || rpc::Flag(v, key, out, r);
}

// Main thread (the Test state events). An Idle without a key is an override that timed out.
void OnTestState(levels::TestState s, const char* key, const char*, void*) {
    using TS = levels::TestState;
    CleanRoom c;
    {
        std::lock_guard lk(g_mx);
        c = g_clean;
    }
    if (c.key.empty() || (key && *key && c.key != key)) return;
    if ((s == TS::Starting || s == TS::Playing) && !c.postfx) postfx::SetSuppressed(true);
    if (s != TS::Ended && s != TS::Failed && s != TS::Idle) return;
    if (!c.postfx) postfx::SetSuppressed(false);
    if (c.mods) simbridge::SetTestCleanRoom("");
    LOG_INFO("[erg] test: the clean room of %s ended (%s)", c.key.c_str(), levels::test::StateName(s));
    std::lock_guard lk(g_mx);
    if (g_clean.key == c.key) g_clean = CleanRoom{};
}

void DeleteShadows(const std::string& stem) {
    namespace fs = std::filesystem;
    const fs::path game(game::GameDir());
    for (const wchar_t* dir : {L"Melange\\erg\\test\\Maps", L"Melange\\cache\\Maps"})
        for (const char* tod : {"DAY", "EVENING", "NIGHT"}) {
            std::error_code ec;
            if (fs::remove(game / dir / game::Widen(stem + tod + ".csh"), ec))
                LOG_INFO("[erg] test: deleted %s%s.csh", stem.c_str(), tod);
        }
}

void OnFrame() {
    const bool front = levels::engine::AtFrontend();
    const levels::engine::FrontendState fs = levels::engine::ReadFrontend();
    const bool attract = fs.valid && fs.attractRunning;
    g_atFrontend = front;
    g_attract = attract;
    g_loading = levels::engine::Loading();
    g_inLobby = handshake::lobby::Current() != 0;
    g_quickOk = front && erg::quickstart::Available();
    if (front && !attract && !g_loading) LoadTestBanks();
    std::string key;
    bool demoWon = false;
    {
        std::lock_guard lk(g_mx);
        if (g_startKey.empty()) return;
        const ULONGLONG now = GetTickCount64();
        if (now > g_startBy) {
            demoWon = attract;
            if (!demoWon) LOG_WARN("[erg] test: %s did not start in time; press Quick Game to play it", g_startKey.c_str());
            g_startKey.clear();
            if (g_taps) render::CancelTap();
        } else if (attract) {
            if (now >= g_nextTap) {
                g_nextTap = now + kTapEveryMs;
                ++g_taps;
                const bool tapped = render::TapKey(kDikSpace);
                LOG_INFO("[erg] test: the attract demo is running; ending it with a key tap: %s", tapped ? "sent" : "not sent (an earlier tap is pending, or the keyboard is not hooked)");
            }
            return;
        } else {
            if (g_taps) render::CancelTap();  // the demo is over: a late tap would land on the menu
            if (!g_quickOk || !levels::engine::LevelDetails(g_startKey.c_str(), nullptr)) return;
            key.swap(g_startKey);
        }
    }
    if (demoWon) {
        levels::test::Fail(levels::test::kAttractRefused);
        return;
    }
    if (key.empty()) return;
    char armed[128] = {};
    if (!levels::Armed(armed, sizeof armed) || key != armed) return;
    if (!levels::LevelHookReady()) {
        // a baseline Test of a game level: the level-name hook goes in on this frame's levels update; start next frame
        std::lock_guard lk(g_mx);
        if (g_startKey.empty()) g_startKey = key;
        return;
    }
    std::string mode;
    {
        std::lock_guard lk(g_mx);
        mode = g_startMode;
    }
    const bool ok = erg::quickstart::PostQuickGame(mode.empty() ? nullptr : mode.c_str());
    LOG_INFO("[erg] test: %s registered; Quick Game %s%s%s", key.c_str(), ok ? "started" : "not available, press it to play",
             mode.empty() ? "" : " as ", mode.c_str());
}

// A game level's key: Multi. and a level name. The name may hold inner dots, as the game's own mode levels do
// (Multi.StormTheCastle.S runs the Survivor list, Multi.Statue.ARABIAN StatueDefend, Multi.Destruction.ARABIAN
// MultiplayerDestruction); Take refuses a key the frontend has not registered.
bool ValidBaseKey(const std::string& k) {
    if (k.size() < 7 || k.size() > 70 || k.compare(0, 6, "Multi.") != 0 || k.back() == '.') return false;
    for (size_t i = 6; i < k.size(); ++i) {
        const char ch = k[i];
        if (ch == '.' && i > 6 && k[i - 1] != '.') continue;
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-') return false;
    }
    return true;
}

// teams: [{human: bool, worms?: 1-8}, ...]: two to eight teams, every one human (QuickStartHvH ... HvHvHvH; teams 5..8 are added in the match) or a human
// and a computer team (QuickStartHvC, the default), the only starts the frontend has; spawns: "safe" | "engine";
// spawnsDebug: {skipPass1: [slot, ...]} (level_test_teams.h).
bool ParseTeams(const json::Value& p, std::string* mode, testteams::Ask* ask, Result& r) {
    std::string err;
    if (!testteams::Parse(p, g_inLobby, ask, &err, teams::w32::Ready(), teams::t8::Ready())) return Fail(r, rpc::kBadParams, err);
    if (ask->hasTeams) *mode = erg::quickstart::kModes[ask->humans == ask->n ? std::min(ask->n, 4) - 1 : 0];
    return true;
}

// A pack level's key: the frontend's level name, as levels.live and the erg channel give it.
bool ValidLevelKey(const std::string& k) {
    if (k.size() < 3 || k.size() > 100) return false;
    for (char ch : k)
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-' && ch != '.') return false;
    return true;
}

// scheme: {name: "FETXT.Scheme.Sandworms", fields: {RoundTime: 300000, SuddenDeath: 1, ...}} as the engine Lua that sets
// them in GM.SchemeData. Names are identifiers and values numbers or booleans, so nothing of the caller's is code.
bool ParseScheme(const json::Value& p, std::string* name, std::string* lua, Result& r) {
    const json::Value* s = p.Get("scheme");
    if (!s || s->IsNull()) return true;
    if (!s->IsObject()) return Fail(r, rpc::kBadParams, "scheme: {name, fields: {<field>: number | bool}}");
    if (!rpc::Str(*s, "name", name, r)) return false;
    if (name->empty() || name->size() > 64) return Fail(r, rpc::kBadParams, "scheme.name: the style's Name key, 1-64 characters");
    for (char ch : *name)
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '.' && ch != '_')
            return Fail(r, rpc::kBadParams, "scheme.name: letters, digits, '.' and '_' only");
    std::string body = "local lock, s = EditContainer(\"GM.SchemeData\")\ns.Name = \"" + *name + "\"\n";
    if (const json::Value* f = s->Get("fields"); f && !f->IsNull()) {
        if (!f->IsObject() || f->members.size() > 64) return Fail(r, rpc::kBadParams, "scheme.fields: an object of at most 64 fields");
        for (const auto& [k, v] : f->members) {
            bool ident = !k.empty() && k.size() <= 32 && std::isalpha(static_cast<unsigned char>(k[0])) && k != "Name";
            for (char ch : k) ident = ident && std::isalnum(static_cast<unsigned char>(ch));
            if (!ident) return Fail(r, rpc::kBadParams, "scheme.fields: '" + k + "' is not a field name");
            if (v.IsBool()) body += "s." + k + " = " + (v.boolean ? "true" : "false") + "\n";
            else if (v.IsNumber() && v.number >= -1e9 && v.number <= 1e9) {
                // a whole number in full (the engine's Lua 5.0 refuses "1.8e+06": a RoundTime of 30 minutes was dropped)
                char num[40];
                if (v.number == std::floor(v.number)) snprintf(num, sizeof num, "%.0f", v.number);
                else snprintf(num, sizeof num, "%.6f", v.number);
                body += "s." + k + " = " + num + "\n";
            } else return Fail(r, rpc::kBadParams, "scheme.fields." + k + ": a number or a boolean");
        }
    }
    *lua = body + "CloseContainer(lock)\n";
    return true;
}

void Test(const Call& c, Result& r, void*) {
    json::Value p;
    std::string project, todText, base, level, schemeName, schemeLua;
    bool cleanMods = false, postfxOn = true;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "project", &project, r, false) || !rpc::Str(p, "base", &base, r, false) ||
        !rpc::Str(p, "level", &level, r, false) || !rpc::Str(p, "tod", &todText, r, false) || !OptFlag(p, "cleanMods", &cleanMods, r) ||
        !ParseScheme(p, &schemeName, &schemeLua, r))
        return;
    // cleanMods turns post-FX off too unless postfx: true says otherwise.
    postfxOn = !cleanMods;
    if (!OptFlag(p, "postfx", &postfxOn, r)) return;
    std::string mode;
    testteams::Ask ask;
    if (!ParseTeams(p, &mode, &ask, r)) return;
    const std::array<uint8_t, 8>& worms = ask.worms;
    // meshBanks: [{file, mod}], absolute .xom paths and the mod id their mesh names start with
    std::vector<TestBank> banks;
    if (const json::Value* mbv = p.Get("meshBanks"); mbv && !mbv->IsNull()) {
        if (!mbv->IsArray() || mbv->items.size() > 8) {
            Fail(r, rpc::kBadParams, "meshBanks: up to 8 of {file, mod}");
            return;
        }
        for (const json::Value& e : mbv->items) {
            TestBank b;
            if (!e.IsObject()) {
                Fail(r, rpc::kBadParams, "meshBanks: each is {file, mod}");
                return;
            }
            if (!rpc::Str(e, "file", &b.file, r, true) || !rpc::Str(e, "mod", &b.mod, r, true)) return;
            std::error_code ec;
            const std::filesystem::path path(game::Widen(b.file));
            if (!path.is_absolute() || path.extension() != L".xom" || !std::filesystem::is_regular_file(path, ec)) {
                Fail(r, rpc::kBadParams, "meshBanks: file must be the absolute path of a .xom mesh bank that exists");
                return;
            }
            if (b.mod.empty() || b.mod.size() > 64 || b.mod.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos) {
                Fail(r, rpc::kBadParams, "meshBanks: mod is a mod id (a-z, 0-9, _ and -)");
                return;
            }
            banks.push_back(std::move(b));
        }
    }
    if (!level.empty()) {
        // a registered pack level: armed as a game level is, but it must be in the registry (Arm checks)
        if (!project.empty() || !base.empty()) {
            Fail(r, rpc::kBadParams, "give one of project, base or level");
            return;
        }
        if (!ValidLevelKey(level)) {
            Fail(r, rpc::kBadParams, "level must be a registered pack level's key (levels.live lists them)");
            return;
        }
    } else if (project.empty() == base.empty()) {
        Fail(r, rpc::kBadParams, "give project (an Erg project) or base (a game level, Multi.<map>, for a baseline with no Erg level)");
        return;
    }
    if (!base.empty() && !ValidBaseKey(base)) {
        Fail(r, rpc::kBadParams, "base must be a game level's key, Multi.<map> (list_bases lists them)");
        return;
    }
    if (base.empty() && level.empty() && !erg::names::ValidSlug(project)) {
        Fail(r, rpc::kBadParams, "project must match [a-z0-9]{1,24}");
        return;
    }
    levels::Tod tod = levels::Tod::Default;
    if (!levels::test::ParseTod(todText, &tod)) {
        Fail(r, rpc::kBadParams, "tod must be DAY, EVENING or NIGHT");
        return;
    }
    if (g_inLobby) {
        Fail(r, rpc::kRefused, "Test cannot start while you are in a lobby");
        return;
    }
    const bool attract = g_attract;
    if (!g_atFrontend && !attract) {
        Fail(r, rpc::kNotInMatch, "the game must be at the frontend to test a level");
        return;
    }
    if (g_loading && !attract) {
        Fail(r, rpc::kBusy, "the game is loading a level; try again in a moment");
        return;
    }
    std::string key = level.empty() ? base : level;
    if (key.empty()) {
        std::string stem, title, err;
        if (!BuildTestLevel(project, todText, static_cast<uint64_t>(c.client), &stem, &title, &err)) {
            Fail(r, rpc::kRefused, err);
            return;
        }
        DeleteShadows(stem);
        key = erg::names::Key(stem);
        // the project's own mesh banks (its meshes folder), after the ones the call named
        for (auto& [file, mod] : ProjectMeshBanks(project)) banks.push_back(TestBank{file, mod});
        char regErr[256] = {};
        if (!levels::RegisterTest(stem.c_str(), title.c_str(), regErr, sizeof regErr)) {
            Fail(r, rpc::kRefused, regErr);
            return;
        }
    }
    if (!banks.empty()) {
        std::lock_guard lk(g_mx);
        for (TestBank& b : banks) g_banks.push_back(b);
    }
    if (!levels::ArmNextLevel(key.c_str(), levels::ArmOptions{120, tod, !base.empty()})) {
        Fail(r, rpc::kRefused, !level.empty() ? "could not arm the pack level: it is not registered (is its pack enabled and built? levels.live), or a lobby or another Test is pending"
                               : base.empty() ? "could not arm the Test override" : "could not arm the game level (a lobby, or another Test pending)");
        return;
    }
    {
        std::lock_guard lk(g_mx);
        g_clean = cleanMods || !postfxOn ? CleanRoom{key, cleanMods, postfxOn} : CleanRoom{};
        g_startMode = mode == erg::quickstart::kModes[0] ? "" : mode;
    }
    levels::test::SetTeamWorms(ask.wantsTeamsFeature() ? key : "", worms, ask.spawns == "safe", ask.skipPass1, ask.slots, ask.n);
    levels::test::SetScheme(schemeLua.empty() ? "" : key, schemeName, schemeLua);
    simbridge::SetTestCleanRoom(cleanMods ? key : "");
    if (postfxOn) postfx::SetSuppressed(false);   // a clean room left over from an earlier Test that never ended
    if (cleanMods || !postfxOn)
        LOG_INFO("[erg] test: clean room for %s: sim mods %s, post-FX %s", key.c_str(), cleanMods ? "suppressed" : "kept",
                 postfxOn ? "kept" : "off");
    const bool quick = g_quickOk || attract;
    if (quick) {
        std::lock_guard lk(g_mx);
        g_startKey = key;
        g_startBy = GetTickCount64() + kStartWaitMs;
        g_nextTap = 0;
        g_taps = 0;
    }
    if (!base.empty()) LOG_INFO("[erg] test: a baseline Test of the game's own %s (no Erg level)", key.c_str());
    if (!level.empty()) LOG_INFO("[erg] test: a Test of the installed pack level %s%s%s", key.c_str(), schemeName.empty() ? "" : " in the game style ", schemeName.c_str());
    jsonmini::Arr wormsOut;
    for (size_t i = 0; i < worms.size(); ++i)
        if (i < 4 || static_cast<int>(i) < ask.n) wormsOut.Raw(std::to_string(worms[i]));
    // what teams::Plan will play (a sum over the cap, 16 or 32, is cut: the largest drops by one, ties to the highest team)
    jsonmini::Arr plannedOut;
    int planned[teams::kMaxTeams] = {};
    bool clamped = false;
    if (ask.hasTeams) {
        int want[teams::kMaxTeams] = {}, lobby[teams::kMaxTeams] = {4, 4, 4, 4, 4, 4, 4, 4};
        for (int i = 0; i < teams::kMaxTeams; ++i) want[i] = worms[i];
        const teams::PlanResult pr = teams::Plan(want, lobby, ask.n, ask.slots);
        clamped = pr.clamped;
        for (int i = 0; i < teams::kMaxTeams; ++i) planned[i] = pr.counts[i];
        if (clamped)
            LOG_INFO("[erg] test: the worms asked for %d teams exceed the %d-worm cap (%d/%d/%d/%d/%d/%d/%d/%d play)", ask.n, ask.slots, planned[0], planned[1],
                     planned[2], planned[3], planned[4], planned[5], planned[6], planned[7]);
    }
    for (int i = 0; i < ask.n; ++i) plannedOut.Raw(std::to_string(planned[i]));
    r.json = jsonmini::Obj().Str("key", key).Str("state", quick ? "starting" : "armed").Bool("baseline", !base.empty())
                 .Bool("packLevel", !level.empty()).Str("scheme", schemeName)
                 .Str("quickStart", mode.empty() ? erg::quickstart::kModes[0] : mode.c_str())
                 .Raw("teamWorms", wormsOut.End())
                 .Raw("plannedWorms", plannedOut.End()).Bool("clamped", clamped).Int("slots", ask.slots)
                 .Str("spawns", ask.spawns.empty() ? "engine" : ask.spawns).Raw("spawnsDebug", ask.skipPass1 ? "{\"skipPass1\":true}" : "null")
                 .Int("meshBanks", static_cast<long long>(banks.size()))
                 .Raw("cleanRoom", jsonmini::Obj().Bool("simMods", !cleanMods).Bool("postfx", postfxOn).End())
                 .End();
}

// The clean room in effect (or asked for by the armed Test); its presence also tells a client that level.test takes
// cleanMods and postfx.
void CleanRoomState(const Call&, Result& r, void*) {
    CleanRoom c;
    {
        std::lock_guard lk(g_mx);
        c = g_clean;
    }
    r.json = jsonmini::Obj().Str("key", c.key).Bool("simMods", !c.mods).Bool("postfx", c.postfx)
                 .Bool("postfxOff", postfx::Suppressed()).End();
}

// level.test.applied {}: what the last Test that started applied of what it asked for: its time of day (the frontend's
// value cleared so the Test build's loads, or why the frontend's loaded instead); the sim mods and level scripts
// loaded in the match running now (`simMods`, load order; [] outside a match); and the level's mine factory as its
// set-up applied it (`factory`: the settings asked, what kMineFactoryData held just before, the drop; null before one).
void Applied(const Call&, Result& r, void*) {
    const levels::test::TodApplied t = levels::test::LastTod();
    jsonmini::Arr mods;
    for (const std::string& id : simbridge::LoadedMods()) mods.Str(id);
    const levels::test::SchemeApplied sc = levels::test::LastScheme();
    r.json = jsonmini::Obj().Str("key", t.key)
                 .Raw("tod", jsonmini::Obj().Str("asked", t.asked).Bool("applied", t.applied).Str("why", t.why).End())
                 .Raw("scheme", jsonmini::Obj().Str("name", sc.name).Bool("applied", sc.applied).Str("error", sc.error).End())
                 .Raw("simMods", mods.End()).Raw("factory", levels::factory::ReportJson())
                 .End();
}

void Live(const Call& c, Result& r, void*) {
    json::Value p;
    std::string mod;
    bool on = false;
    if (!rpc::ParseParams(c, &p, r) || !rpc::Str(p, "modId", &mod, r) || !rpc::Flag(p, "on", &on, r)) return;
    char err[256] = {};
    const bool ok = on ? levels::EnablePackLive(mod.c_str(), err, sizeof err) : levels::DisablePackLive(mod.c_str(), err, sizeof err);
    r.json = jsonmini::Obj().Bool("ok", ok).Str("reason", ok ? "" : err).End();
}
}  // namespace

void InstallLevelTest() {
    events::Subscribe(events::Event::Frame, &OnFrame);
    levels::OnTestState(&OnTestState, nullptr);
    AddMethod("level.test", &Test, nullptr, kRpcServerThread | kRpcMutating | kRpcGameOnly);
    AddMethod("levels.live", &Live, nullptr, kRpcMutating | kRpcGameOnly);
    AddMethod("level.test.cleanRoom", &CleanRoomState, nullptr, kRpcGameOnly);
    AddMethod("level.test.applied", &Applied, nullptr, kRpcGameOnly);
}
}  // namespace melange::oasis::providers
