#include "local/control.h"

#include <windows.h>

#include <algorithm>

#include "core/events.h"
#include "core/log.h"
#include "erg/quickstart.h"
#include "levels/engine.h"
#include "levels/test.h"
#include "local/quit.h"
#include "lua/engine50.h"
#include "lua/sim/bridge_internal.h"
#include "melange/levels.h"
#include "melange/sim.h"
#include "mods/lobby.h"
#include "net/lobby_control.h"
#include "net/net.h"
#include "render/input_regions.h"
#include "rules/apply.h"
#include "rules/draft.h"
#include "rules/registry.h"
#include "teams/apply.h"

namespace melange::local {
namespace {
namespace fe = levels::engine;
namespace lc = net::lobbyctl;
namespace lobby = handshake::lobby;

constexpr DWORD kStartMs = 120000, kEndMs = 40000, kLoadMs = 60000;

struct Job {
    enum class Kind : uint8_t { Idle, Start, End } kind = Kind::Idle;
    int step = 0;
    ULONGLONG stepAt = 0, deadline = 0;
    bool quit = false;         // a match is ended first
    uint32_t quitVm = 0, vm = 0;
    rules::Resolved rules;
    std::string map;
    bool vanilla = false;
    const char* source = rules::kSourcePhone;
    rules::local::Line line{1, 0, 1};   // the teams it has to get
} g_job;
Op g_op;
bool g_ours = false, g_played = false;
uint32_t g_seenVm = 0;
Quit g_quit;                       // GameLogic.QuitGame at the next sim tick
Still g_still;
// The game style picked in the game's own menus: the Quick Game these matches are started through leaves its own there.
constexpr const char* kStyleVar = "FE.LastSchemeUserSelected";
constexpr const char* kQuickStyle = "FETXT.Scheme.QuickGame";
std::string g_style;               // put back when the menus are up again; "" for nothing to put back
ULONGLONG g_menuAt = 0;

bool Attract() {
    const fe::FrontendState f = fe::ReadFrontend();
    return f.valid && f.attractRunning;
}
bool RealMatch() { return sim::InMatch() && !Attract(); }
bool Online() { return wum::Phase() != wum::SessionPhase::None; }
// The process id too: after the game was started again, an old answer about "match 3" must not fit the new one.
std::string MatchId() { return RealMatch() ? std::to_string(GetCurrentProcessId()) + "-" + std::to_string(lua50::ContextSerial()) : std::string(); }

void Next(int step) {
    g_job.step = step;
    g_job.stepAt = GetTickCount64();
}
ULONGLONG InStep() { return GetTickCount64() - g_job.stepAt; }

void Finish(const char* error, const std::string& detail = {}) {
    if (*error && g_job.kind == Job::Kind::Start) {
        rules::DisarmLocal();
        // Frozen at the game's StartGame already (step 3), but no match came of it: the next match must not play them.
        if (g_job.step == 3) rules::DropLocal(g_job.rules, g_job.source, RealMatch() && lua50::ContextSerial() != g_job.vm);
        char key[128] = {};
        if (levels::Armed(key, sizeof key) && g_job.map == key) levels::Disarm();
    }
    g_quit.Drop();
    g_op.pending = false;
    g_op.error = error;
    g_op.detail = detail;
    LOG_INFO("[local] %s: %s %s", g_op.name.c_str(), *error ? error : "done", detail.c_str());
    g_job = Job{};
}

void Begin(Job::Kind kind, const char* name, DWORD ms) {
    g_quit.Drop();
    g_still.Reset();
    g_job.kind = kind;
    g_job.deadline = GetTickCount64() + ms;
    Next(0);
    g_op = Op{name, g_op.seq + 1, true, {}, {}};
    LOG_INFO("[local] %s: started", name);
}

std::string Refuse(std::string* why, const char* code, const char* text) {
    if (why) *why = text;
    return code;
}

// The map may be gone from the list a moment later (a pack switched off): looked up again at every start.
std::vector<Map> ListMaps() {
    std::vector<Map> out;
    const int n = levels::List(nullptr, 0, true);
    std::vector<levels::LevelInfo> all(static_cast<size_t>(std::max(n, 0)));
    if (!all.empty()) levels::List(all.data(), n, true);
    for (const levels::LevelInfo& l : all) {
        // Type 0 is a plain multiplayer map: not a Survivor copy, an objective or a random landscape.
        if (!l.registered || l.levelType != 0 || l.source == levels::Source::Test || !l.title[0] || levels::IsHidden(l.key)) continue;
        out.push_back({l.key, l.title, l.source == levels::Source::Pack});
    }
    std::sort(out.begin(), out.end(), [](const Map& a, const Map& b) {
        const int c = _stricmp(a.title.c_str(), b.title.c_str());
        return c ? c < 0 : a.id < b.id;
    });
    return out;
}

void SendQuit() {
    const sandbox::EvalOut r = simbridge::EvalMatch("SendMessage('GameLogic.QuitGame')");
    if (!r.ok) LOG_WARN("[local] the match could not be asked to end: %s", r.text.c_str());
}
void OnTick(uint32_t, void*) {
    if (g_quit.Take(lua50::ContextSerial(), Online())) SendQuit();
}

// True once the match that was running is gone and the menus are up.
bool MatchGone() {
    if (RealMatch() && lua50::ContextSerial() == g_job.quitVm) {
        if (Online()) {
            Finish("online", "the match is played with others now");
            return false;
        }
        if (!g_quit.Sent() && g_still.Look(sim::Tick(), GetTickCount64())) {
            Finish("paused", "the match stands still: the pause menu is up");
            return false;
        }
        if (InStep() > 5000 || !g_job.quit) {
            g_job.quit = true;
            g_job.stepAt = GetTickCount64();
            g_quit.Ask(g_job.quitVm);
        }
        return false;
    }
    g_quit.Drop();
    return !sim::InMatch() || Attract();
}

void KeepStyle() {
    const std::string now = rules::FrontendScheme();
    if (!now.empty() && now != kQuickStyle) g_style = now;
}
void PutStyleBack() {
    if (g_style.empty()) return;
    if (g_job.kind != Job::Kind::Idle || RealMatch() || !fe::AtFrontend() || fe::Loading()) {
        g_menuAt = 0;
        return;
    }
    if (!g_menuAt) g_menuAt = GetTickCount64();
    if (GetTickCount64() - g_menuAt < 500) return;
    if (rules::FrontendScheme() == kQuickStyle && !fe::SetString(kStyleVar, g_style.c_str()))
        LOG_WARN("[local] the picked game style could not be put back");
    g_style.clear();
    g_menuAt = 0;
}

void StepStart() {
    if (lobby::Current() || Online()) return Finish("in_lobby", "a lobby was joined meanwhile");
    switch (g_job.step) {
    case 0:
        if (g_job.quitVm && !MatchGone()) return;
        Next(1);
        break;
    case 1:
        if (RealMatch()) return Finish("in_match", "a match was started at the PC meanwhile");
        if (!lc::AtUsableFrontEnd() || InStep() < 500 || !erg::quickstart::Available()) return;
        if (!levels::ArmNextLevel(g_job.map.c_str(), levels::ArmOptions{120, levels::Tod::Default, g_job.vanilla}))
            return Finish("not_started", "the map could not be named for the start (another Test is pending?)");
        Next(2);
        break;
    case 2:
        if (!levels::LevelHookReady() || !erg::quickstart::Available()) return;
        if (!fe::LevelDetails(g_job.map.c_str(), nullptr)) return Finish("bad_map", "the map is not registered any more");
        g_job.vm = lua50::ContextSerial();
        // One person: the Quick Game, whose computer team is left out. More: the game's own start for that many people.
        rules::ArmLocal(g_job.rules, g_job.source, g_job.line.humans);
        KeepStyle();
        if (!erg::quickstart::PostQuickGame(erg::quickstart::kModes[g_job.line.humans - 1])) return Finish("not_started", "the Quick Game could not be started");
        Next(3);
        break;
    default:
        if (!sim::InMatch() || lua50::ContextSerial() == g_job.vm) {
            if (InStep() > kLoadMs) Finish("not_started", "the match did not load");
            return;
        }
        if (InStep() < 1000) return;   // the start data is written as the match VM is made
        const std::shared_ptr<const rules::MatchRules> m = rules::Applied();
        const teams::Roster ro = teams::CurrentRoster();
        int humans = 0, phone = 0;
        for (int i = 0; i < ro.n; ++i) ro.slots[i].ai ? phone += ro.slots[i].persona == "companion" : ++humans;
        const rules::local::Line& l = g_job.line;
        bool got = m && m->hash16 == g_job.rules.hash16 && m->source == g_job.source;
        if (g_job.source == rules::kSourcePhone) got = got && ro.ok && phone == l.seats && humans == 0;
        else if (l.ai > 0) got = got && ro.ok && humans == l.humans - l.seats && ro.n - humans == l.ai;   // without computer teams there is no roster
        if (!got)
            return Finish("not_started", "the match did not get its teams: " + (ro.error.empty() ? std::string("see the log") : ro.error));
        Finish("");
        break;
    }
}

void StepEnd() {
    if (!MatchGone()) return;
    if (fe::AtFrontend() && !fe::Loading()) Finish("");
}

// A mod that holds the keyboard (a panel, a text box) keeps keys and clicks from the game, so to the game nobody is there: after
// half a minute its demo started under the panel, took the menu's cursor away, and no click could end it. A click on a mod's
// control counts as one for the game too.
void KeepMenuAwake() {
    static ULONGLONG at = 0;
    static uint64_t taken = 0;
    if (GetTickCount64() - at < 1000 || (render::modinput::FocusOwner().empty() && render::modinput::TakenAt() == taken)) return;
    taken = render::modinput::TakenAt();
    at = GetTickCount64();
    if (Attract()) lc::AtUsableFrontEnd();   // ends the demo
    else if (!sim::InMatch()) fe::ResetIdle();
}

void OnFrame() {
    const uint32_t vm = RealMatch() ? lua50::ContextSerial() : 0;
    if (vm != g_seenVm) {
        g_played |= g_ours && g_seenVm != 0;
        g_ours = false;
        g_seenVm = vm;
    }
    if (vm && !g_ours) {
        const std::shared_ptr<const rules::MatchRules> m = rules::Applied();
        g_ours = m && m->source == rules::kSourcePhone;
    }
    PutStyleBack();
    KeepMenuAwake();
    if (g_job.kind == Job::Kind::Idle) return;
    if (GetTickCount64() > g_job.deadline) {
        const std::string menu = lc::CurrentMenu();
        return Finish("timeout", "step " + std::to_string(g_job.step) + ", menu '" + menu + "'");
    }
    if (g_job.kind == Job::Kind::Start) StepStart();
    else StepEnd();
}

std::string PickMap(const std::string& map, uint32_t seed, Map* out, std::string* why) {
    const std::vector<Map> maps = ListMaps();
    if (maps.empty()) return Refuse(why, "bad_map", "no map can be played");
    const auto it = map.empty() ? maps.begin() + static_cast<std::ptrdiff_t>((seed ^ (seed >> 15)) % maps.size())
                                : std::find_if(maps.begin(), maps.end(), [&](const Map& m) { return m.id == map; });
    if (it == maps.end()) return Refuse(why, "bad_map", "that map is not installed any more");
    *out = *it;
    return "";
}

std::string Common(std::string* why) {
    if (!rules::ApplyReady() || !levels::Enabled()) return Refuse(why, "no_rules", "match rules or the level list are off in this Melange");
    if (g_job.kind != Job::Kind::Idle || lc::Busy() || levels::test::Busy()) return Refuse(why, "busy", "another start is under way");
    const auto f = rules::Frozen();
    if (f && f->source == "replay") return Refuse(why, "busy", "a replay is armed or playing");
    return "";
}
}  // namespace

Options ReadOptions() {
    Options o;
    const std::shared_ptr<const rules::Registry> reg = rules::Current();
    if (!rules::ApplyReady() || !levels::Enabled() || !reg) o.code = "no_rules";
    else o.code = rules::local::Missing(*reg);
    if (!o.code.empty()) return o;
    o.modes = rules::local::ModesFor(*reg);
    o.maps = ListMaps();
    o.ready = !o.modes.modes.empty() && !o.maps.empty();
    if (!o.ready) o.code = "no_rules";
    return o;
}

Status Read() {
    Status s;
    s.op = g_op;
    s.played = g_played;
    s.online = Online();
    s.match = MatchId();
    s.ours = g_ours && !s.match.empty();
    if (!s.match.empty()) s.state = "match";
    else if (lobby::Current()) s.state = "lobby";
    else if (Attract() || (fe::AtFrontend() && !fe::Loading() && !lc::CurrentMenu().empty())) s.state = "menu";
    return s;
}

std::string Start(const rules::local::Ask& ask, const std::string& map, const std::string& replace, std::string* why) {
    const std::string now = MatchId();
    if (std::string e = Common(why); !e.empty()) {
        // A Test or an armed start is "playing" all through its match: that is a match to the player.
        const bool test = e == "busy" && g_job.kind == Job::Kind::Idle && !lc::Busy() && !now.empty();
        const auto f = rules::Frozen();
        if (!test || (f && f->source == "replay")) return e;
    }
    if (!now.empty()) {
        if (Online()) return Refuse(why, "online", "a match with other players is on");
        if (replace.empty()) return Refuse(why, "in_match", "a match is on");
        if (replace != now) return Refuse(why, "changed", "another match is on now");
    } else if (!replace.empty()) {
        // The match ended by itself in the meantime: nothing is lost by starting.
        LOG_INFO("[local] the match to be replaced is over already");
    }
    if (lobby::Current() || Online()) return Refuse(why, "in_lobby", "leave the lobby first");
    const std::shared_ptr<const rules::Registry> reg = rules::Current();
    if (!reg) return Refuse(why, "no_rules", "the rules are not ready yet");
    Map at;
    if (std::string e = PickMap(map, ask.seed, &at, why); !e.empty()) return e;
    rules::Resolved r;
    std::string text;
    if (std::string e = rules::local::Compose(ask, *reg, &r, &text); !e.empty()) {
        if (why) *why = text.empty() ? e : text;
        return e;
    }
    rules::local::Line line;
    if (std::string e = rules::local::LineUp(r.canonical, static_cast<int>(ask.people.size()), &line, why); !e.empty()) return e;
    g_job = Job{};
    g_job.rules = std::move(r);
    g_job.line = line;
    g_job.map = at.id;
    g_job.vanilla = !at.mod;
    g_job.quitVm = now.empty() ? 0 : lua50::ContextSerial();
    Begin(Job::Kind::Start, "start", kStartMs);
    LOG_INFO("[local] %d phone team(s), %d opponent(s), skill %d, %d worms, %s on %s%s", line.seats, ask.opponents, ask.skill, ask.worms, g_job.rules.mode.c_str(),
             g_job.map.c_str(), g_job.quitVm ? ", ending the match that is on" : "");
    return "";
}

std::vector<Map> Maps() { return levels::Enabled() ? ListMaps() : std::vector<Map>(); }

std::string CanStart() {
    if (std::string e = Common(nullptr); !e.empty()) return e;
    if (RealMatch()) return Online() ? "online" : "in_match";
    if (lobby::Current() || Online()) return "in_lobby";
    // (a demo running behind the menus is ended by the start)
    return Attract() || (fe::AtFrontend() && !fe::Loading()) ? "" : "wrong_menu";
}

std::string StartDraft(int humans, const std::string& map, std::string* why) {
    if (std::string e = Common(why); !e.empty()) return e;
    if (RealMatch()) return Online() ? Refuse(why, "online", "a match with other players is on") : Refuse(why, "in_match", "a match is on");
    if (lobby::Current() || Online()) return Refuse(why, "in_lobby", "leave the lobby first");
    const std::shared_ptr<const rules::Registry> reg = rules::Current();
    const rules::DraftFile d = rules::Draft();
    if (!reg) return Refuse(why, "no_rules", "the rules are not ready yet");
    rules::Resolved r;
    if (d.doc.empty()) return Refuse(why, "not_valid", "there are no rules to play");
    if (const auto problems = rules::ValidateText(d.doc, *reg, &r); !problems.empty()) {
        if (why) *why = problems.front().path + ": " + problems.front().message;
        return "not_valid";
    }
    rules::local::Line line;
    if (std::string e = rules::local::LineUp(r.canonical, humans, &line, why); !e.empty()) return e;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    Map at;
    if (std::string e = PickMap(map, static_cast<uint32_t>(now.QuadPart), &at, why); !e.empty()) return e;
    g_job = Job{};
    g_job.rules = std::move(r);
    g_job.map = at.id;
    g_job.vanilla = !at.mod;
    g_job.source = rules::kSourceDraft;
    g_job.line = line;
    Begin(Job::Kind::Start, "start", kStartMs);
    LOG_INFO("[local] the draft: %d team(s) of people, %d computer or phone team(s), %s on %s", humans, line.ai - line.seats, g_job.rules.mode.c_str(),
             g_job.map.c_str());
    return "";
}

std::string End(const std::string& match, std::string* why) {
    if (g_job.kind != Job::Kind::Idle || lc::Busy()) return Refuse(why, "busy", "another start is under way");
    const std::string now = MatchId();
    if (now.empty() || now != match) return Refuse(why, "changed", "that match is not on any more");
    if (Online()) return Refuse(why, "online", "a match with other players is on");
    g_job = Job{};
    g_job.quitVm = lua50::ContextSerial();
    Begin(Job::Kind::End, "end", kEndMs);
    return "";
}

void Install() {
    sim::AddTickHook(&OnTick, nullptr, 50);
    events::Subscribe(events::Event::Frame, &OnFrame);
}
}  // namespace melange::local
