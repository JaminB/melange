#include "net/lobby_control.h"

#include <windows.h>

#include <cstdio>
#include <set>

#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/mem.h"
#include "levels/engine.h"
#include "local/quit.h"
#include "melange/bus.h"
#include "melange/gamestate.h"
#include "melange/sim.h"
#include "mods/lobby.h"

namespace melange::net::lobbyctl {
namespace {
namespace lobby = handshake::lobby;
namespace fe = levels::engine;

// ---------------------------------------------------------------- posting what a menu button posts
// A button's action "name" is a string message with no text, "name^a^b" a two-string message.
constexpr uintptr_t kFactory = 0x96d14c, kAlloc = 0x691705, kInit1 = 0x69151a, kInit2 = 0x69154e, kPost = 0x6910e4;

bool BytesOk() {
    static const bool ok = game::IsKnownBuild() && mem::Expect(kAlloc, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x10}) &&
                           mem::Expect(kInit1, {0x55, 0x8b, 0xec, 0x51, 0x89, 0x4d, 0xfc}) &&
                           mem::Expect(kInit2, {0x55, 0x8b, 0xec, 0x51, 0x89, 0x4d, 0xfc});
    return ok;
}

// The messages keep the pointers, not copies: every text posted lives for the rest of the process.
const char* Keep(const char* s) {
    static std::set<std::string> texts;
    return texts.insert(s).first->c_str();
}

bool RawPost(uint16_t id, const char* a, const char* b) {
    __try {
        const uintptr_t factory = *reinterpret_cast<uintptr_t*>(kFactory);
        if (!factory) return false;
        const uintptr_t msg = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t)>(kAlloc)(factory, b ? 0x10 : 0xc);
        if (!msg) return false;
        if (b)
            reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t, const char*, const char*)>(kInit2)(msg, id, a, b);
        else
            reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t, const char*)>(kInit1)(msg, id, a);
        reinterpret_cast<int(__cdecl*)(uintptr_t)>(kPost)(msg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Post(const char* name, const char* a = "", const char* b = nullptr) {
    const bus::MsgId id = bus::IdOf(name);
    if (!BytesOk() || id == bus::kInvalidId) {
        LOG_WARN("[lobby] cannot post %s", name);
        return false;
    }
    LOG_INFO("[lobby] post %s %s %s", name, a, b ? b : "");
    return RawPost(id, Keep(a), b ? Keep(b) : nullptr);
}

// ---------------------------------------------------------------- reads
std::string Menu() {
    std::string s;
    if (!fe::GetString("FE.CurrentMenu", &s)) s.clear();
    return s;
}

bool Attract() {
    const fe::FrontendState f = fe::ReadFrontend();
    return f.valid && f.attractRunning;
}

int IntVar(const char* name, int fallback) {
    gamestate::Var v{};
    if (!gamestate::Var1(name, &v)) return fallback;
    return std::atoi(v.value);
}

std::string TextVar(const char* name) {
    std::string s;
    return fe::GetString(name, &s) ? s : std::string();
}

// Ready as the lobby screen shows it: the orange grenade beside a player's row, "WXNET.Team<n>.Ready". The rows only
// carry names, which need not be unique: a name on several rows is ready only when all of them are, so a player who has
// not readied is never reported ready. A name not known yet matches no row.
bool ReadyByName(const std::string& name) {
    if (name.empty()) return false;
    bool found = false;
    for (int i = 1; i <= 4; ++i) {
        char k[64];
        std::snprintf(k, sizeof k, "WXNET.Lobby.Player%d.Name", i);
        if (TextVar(k) != name) continue;
        std::snprintf(k, sizeof k, "WXNET.Team%d.Ready", i);
        if (IntVar(k, 0) == 0) return false;
        found = true;
    }
    return found;
}

std::vector<Member> ReadMembers() {
    std::vector<Member> out;
    if (!lobby::Current()) return out;
    const uint64_t me = lobby::Me(), owner = lobby::Owner();
    std::vector<uint64_t> ids{me};
    for (uint64_t m : lobby::Members()) ids.push_back(m);
    for (uint64_t id : ids) {
        const std::string name = lobby::Name(id);
        out.push_back({id, name, ReadyByName(name), id == me, id == owner});
    }
    return out;
}

// ---------------------------------------------------------------- friends (ISteamFriends009 vtable, as handshake.cpp)
constexpr uint32_t kAppId = 70600;
struct FriendGame {
    uint64_t game;
    uint32_t ip;
    uint16_t port, queryPort;
    uint64_t lobby;
};

// ---------------------------------------------------------------- operations
enum class Kind : uint8_t { Idle, Host, Join, Leave, Ready, Start };
struct Job {
    Kind kind = Kind::Idle;
    int step = 0;
    ULONGLONG stepAt = 0, deadline = 0, firstTryAt = 0;
    int maxPlayers = 4;
    bool friendsOnly = false, ready = true;
    uint64_t lobby = 0;
} g_job;
Op g_op;
bool g_phone = false;   // PhoneSession: the lobby asked for came from the phone

void Finish(const char* error, const std::string& detail = {}) {
    // A host or join from the phone that failed: the lobby this game is in now, if any, is not the one the phone asked
    // for (a Steam invite taken at the PC meanwhile, say), and its team is not the phone's.
    if (*error && g_phone) {
        const uint64_t now = lobby::Current();
        const bool asked = g_job.kind == Kind::Join ? now && now == g_job.lobby : g_job.kind == Kind::Host && g_job.step >= 3 && now;
        if ((g_job.kind == Kind::Host || g_job.kind == Kind::Join) && !asked) g_phone = false;
    }
    g_op.pending = false;
    g_op.error = error;
    g_op.detail = detail;
    LOG_INFO("[lobby] %s: %s %s", g_op.name.c_str(), *error ? error : "done", detail.c_str());
    g_job = Job{};
}

void Next(int step) {
    g_job.step = step;
    g_job.stepAt = GetTickCount64();
}
ULONGLONG InStep() { return GetTickCount64() - g_job.stepAt; }

std::string Begin(Kind kind, const char* name, DWORD timeoutMs) {
    g_job = Job{};
    g_job.kind = kind;
    g_job.deadline = GetTickCount64() + timeoutMs;
    Next(0);
    g_op = Op{name, g_op.seq + 1, true, {}, {}};
    LOG_INFO("[lobby] %s: started", name);
    return "";
}

std::string Refuse(std::string* why, const char* code, const char* text) {
    if (why) *why = text;
    return code;
}

std::string Common(std::string* why) {
    if (!BytesOk()) return Refuse(why, "unsupported_build", "this game build is not supported");
    if (g_job.kind != Kind::Idle) return Refuse(why, "busy", "another lobby operation is running");
    return "";
}

bool RealMatch() { return sim::InMatch() && !Attract(); }

// The front end is up and takes menu messages. Ends the idle demo, as a key press would, once it plays (local/quit.h).
bool UsableFrontEnd() {
    static ULONGLONG quitAt = 0;
    if (Attract()) {
        if (local::DemoPlays(sim::InMatch(), fe::Loading(), sim::Tick()) && GetTickCount64() - quitAt > 2000) {
            quitAt = GetTickCount64();
            Post("FCS.QuitAttractMode");
        }
        return false;
    }
    if (fe::Loading() || !bus::RegistryReady()) return false;
    fe::ResetIdle();   // someone waits for the menus: the demo must not start now
    // A lobby screen with no lobby: the host left and the game shows "This session is no longer available".
    if (!lobby::Current() && Menu() == "WXNET.CustomCreate") {
        static ULONGLONG dismissedAt = 0;
        if (GetTickCount64() - dismissedAt > 3000) {
            dismissedAt = GetTickCount64();
            Post("xo.msgOption1");
        }
        return false;
    }
    return !Menu().empty();
}

// Each step posts once, then waits for what the game shows in answer. FE.CurrentMenu names the screen.
constexpr const char *kTitleMenu = "WXFE.MainMenu", *kOnlineMenu = "WXNET.MainMenu", *kHostMenu = "WXNET.HostGame";

// From the main menu or the online menu to the online menu. False while still on the way.
bool ToOnlineMenu(const std::string& menu) {
    if (menu == kOnlineMenu || menu == kHostMenu) return true;
    if (menu != kTitleMenu) {
        Finish("wrong_menu", "go to the main menu first (the game is at " + menu + ")");
        return false;
    }
    static ULONGLONG postedAt = 0;
    if (GetTickCount64() - postedAt > 5000) {
        postedAt = GetTickCount64();
        // what picking a team on the way into Network Game does: the first local team, then the online screen
        Post("WXMsg.SetDataResource", "WXFE.NetLocalTeamIndex", "0");
        Post("xo.msgReqOnlineMainScreen");
    }
    return false;
}

// Steam's lobby types: 1 friends only. The game itself only creates public lobbies and never changes the type.
bool SetFriendsOnly(uint64_t id) {
    HMODULE api = GetModuleHandleW(L"steam_api.dll");
    auto accessor = api ? reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(api, "SteamMatchmaking")) : nullptr;
    void* obj = accessor ? accessor() : nullptr;
    if (!obj) return false;
    void** vt = *static_cast<void***>(obj);
    return reinterpret_cast<bool(__thiscall*)(void*, uint64_t, int)>(vt[32])(obj, id, 1);
}

void StepHost() {
    if (g_job.step < 3 && lobby::Current()) return Finish("already_in_lobby", "a lobby was joined meanwhile");
    switch (g_job.step) {
    case 0:  // boot, the idle demo
        if (UsableFrontEnd()) Next(1);
        break;
    case 1: {
        const std::string menu = Menu();
        if (InStep() < 500 || !ToOnlineMenu(menu)) return;
        if (menu != kHostMenu) {
            Post("WXMsg.SetDataResource", "Opti.IsRanked", "0");
            Post("WXMsg.SetDataResource", "Host.IsRanked", "0");
            Post("xo.msgReqHostSetUpScreen");
        }
        Next(2);
        break;
    }
    case 2: {
        if (Menu() != kHostMenu || InStep() < 2000) return;
        const std::string n = std::to_string(g_job.maxPlayers);
        Post("WXMsg.SetDataResource", "Host.MaxPlayers", n.c_str());
        Post("WXMsg.SetDataResource", "WXNET.Display.MaxPlayers", n.c_str());
        Post("xo.msgReqLobby");
        Next(3);
        break;
    }
    case 3:
        if (!lobby::Current()) return;
        if (g_job.friendsOnly && !SetFriendsOnly(lobby::Current())) {
            // Steam can refuse while the new lobby is still settling: asked again for a few seconds first.
            if (!g_job.firstTryAt) g_job.firstTryAt = GetTickCount64();
            if (GetTickCount64() - g_job.firstTryAt < 3000) return;
            return Finish("friends_only_failed", "the lobby is up, but it is still public");
        }
        Next(4);
        break;
    default:  // the lobby screen is up and our own row is in it
        if (InStep() > 1500 && !Menu().empty() && Menu() != kHostMenu) Finish("");
        break;
    }
}

// The game's own "+connect_lobby <id>" (and Steam invite) path: the pending join that the front end picks up at its menu.
// Guarded like RawPost: a fault in the game's code fails the join instead of taking the game down.
bool AskJoin(uint64_t id) {
    __try {
        reinterpret_cast<void(__cdecl*)(uint64_t)>(0x4d4350)(id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool InviteAsksForTeam() {
    uint32_t manager = 0, state = 0;
    return mem::SafeRead(0x961d80, &manager, 4) && manager && mem::SafeRead(manager + 0x20, &state, 4) && state == 5;
}

void StepJoin() {
    switch (g_job.step) {
    case 0:
        if (UsableFrontEnd()) Next(1);
        break;
    case 1: {
        if (InStep() < 500) return;
        const std::string menu = Menu();
        if (menu != kTitleMenu && menu != kOnlineMenu)
            return Finish("wrong_menu", "go to the main menu first (the game is at " + menu + ")");
        if (!mem::Expect(0x4d4350, {0x8b, 0x44, 0x24, 0x04, 0x8b, 0x4c, 0x24, 0x08, 0xa3, 0xf8, 0xa0, 0x95, 0x00}))
            return Finish("unsupported_build", "the invite path differs");
        if (!AskJoin(g_job.lobby)) return Finish("join_failed", "the game's invite path faulted");
        Next(2);
        break;
    }
    case 2:
        // The game asks which team to bring ("Select Team", PlatformManagerService state 5); answer with the first one,
        // as picking it in that popup does.
        if (InviteAsksForTeam()) {
            Post("WXMsg.SetDataResource", "WXFE.NetLocalTeamIndex", "0");
            Post("WXMsg.KillPopUp");
            Post("PM.InviteTeamSelected");
            Next(3);
        } else if (lobby::Current() == g_job.lobby) {
            Next(4);
        } else if (InStep() > 20000) {
            Finish("join_failed", "the game did not take the join (menu " + Menu() + ")");
        }
        break;
    case 3:
        if (lobby::Current() == g_job.lobby) Next(4);
        else if (InStep() > 30000) {
            Post("xo.msgOption1");  // close the game's "This session is no longer available" box
            Finish("join_failed", "the lobby is gone, full or closed");
        }
        break;
    default:
        if (lobby::Current() != g_job.lobby) return Finish("join_failed", "the lobby closed while joining");
        if (InStep() > 3000 && !Menu().empty()) Finish("");
        break;
    }
}

void StepLeave() {
    switch (g_job.step) {
    case 0:
        Post("xo.msgReqOnlineMainScreen");  // the lobby screen's back button
        Next(1);
        break;
    case 1:
        if (!lobby::Current()) Next(3);
        else if (InStep() > 2000) {
            Post("xo.msgOption1");  // "Leaving the game now will end this session": leave
            Next(2);
        }
        break;
    case 2:
        if (!lobby::Current()) Next(3);
        else if (InStep() > 8000) Finish("leave_failed", "still in the lobby (menu " + Menu() + ")");
        break;
    case 3:
        if (InStep() < 1500 || Menu() != kOnlineMenu) {
            if (InStep() > 10000) Finish("");  // left; the game shows some other screen
            return;
        }
        Post("xo.msgReqTitleMainScreen");
        Next(4);
        break;
    default:
        if (Menu() == kTitleMenu || InStep() > 10000) Finish("");
        break;
    }
}

bool SelfReady() {
    for (const Member& m : ReadMembers())
        if (m.self) return m.ready;
    return false;
}

void StepReady() {
    if (!lobby::Current()) return Finish("not_in_lobby", "the lobby closed");
    switch (g_job.step) {
    case 0:
        if (SelfReady() == g_job.ready) return Finish("");
        if (!g_job.ready) return Finish("cannot_unready", "the game's lobby has no way to take ready back; leave instead");
        Post("Net.LocalSelectTeam");  // the lobby screen's grenade button
        Next(1);
        break;
    default:
        if (SelfReady()) Finish("");
        else if (InStep() > 10000) Finish("ready_failed", "the game did not mark this player ready");
        break;
    }
}

// The game has no start button: the match starts once every player is ready. So the host readies last.
void StepStart() {
    if (RealMatch()) return Finish("");
    if (!lobby::Current()) return Finish("not_in_lobby", "the lobby closed");
    if (g_job.step == 0) {
        if (!SelfReady()) Post("Net.LocalSelectTeam");
        Next(1);
    }
}

void OnFrame() {
    // no lobby and none on its way (left, kicked, or the host or join failed): the phone's session is over
    if (g_phone && g_job.kind != Kind::Host && g_job.kind != Kind::Join && !lobby::Current()) g_phone = false;
    if (g_job.kind == Kind::Idle) return;
    if (GetTickCount64() > g_job.deadline) {
        char at[96];
        std::snprintf(at, sizeof at, "step %d, menu '%s'", g_job.step, Menu().c_str());
        Finish("timeout", at);
        return;
    }
    switch (g_job.kind) {
    case Kind::Host: StepHost(); break;
    case Kind::Join: StepJoin(); break;
    case Kind::Leave: StepLeave(); break;
    case Kind::Ready: StepReady(); break;
    case Kind::Start: StepStart(); break;
    default: break;
    }
}
}  // namespace

bool Busy() { return g_job.kind != Kind::Idle; }
bool AtUsableFrontEnd() { return UsableFrontEnd(); }
std::string CurrentMenu() { return Menu(); }
bool PostMenu(const char* message) { return Post(message); }

const char* StateName(State s) {
    switch (s) {
    case State::Menu: return "menu";
    case State::Hosting: return "hosting";
    case State::Joined: return "joined";
    case State::InGame: return "ingame";
    default: return "none";
    }
}

Status Read() {
    Status s;
    s.op = g_op;
    s.lobby = lobby::Current();
    if (!RealMatch()) s.menu = Menu();
    s.isHost = s.lobby && lobby::Owner() == lobby::Me();
    s.members = ReadMembers();
    if (RealMatch()) s.state = State::InGame;
    else if (s.lobby) s.state = s.isHost ? State::Hosting : State::Joined;
    else if (Attract() || (!s.menu.empty() && !fe::Loading())) s.state = State::Menu;
    return s;
}

std::string Host(int maxPlayers, bool friendsOnly, std::string* why, bool phone) {
    if (std::string e = Common(why); !e.empty()) return e;
    if (RealMatch()) return Refuse(why, "in_match", "a match is running");
    if (lobby::Current()) return Refuse(why, "already_in_lobby", "leave the current lobby first");
    Begin(Kind::Host, "host", 120000);
    g_job.maxPlayers = maxPlayers;
    g_job.friendsOnly = friendsOnly;
    g_phone = phone;
    return "";
}

std::string Join(uint64_t id, std::string* why, bool phone) {
    if (std::string e = Common(why); !e.empty()) return e;
    if (RealMatch()) return Refuse(why, "in_match", "a match is running");
    if (lobby::Current()) return Refuse(why, "already_in_lobby", "leave the current lobby first");
    Begin(Kind::Join, "join", 120000);
    g_job.lobby = id;
    g_phone = phone;
    return "";
}

std::string Leave(std::string* why) {
    if (std::string e = Common(why); !e.empty()) return e;
    if (RealMatch()) return Refuse(why, "in_match", "a match is running");
    if (!lobby::Current()) return Refuse(why, "not_in_lobby", "there is no lobby to leave");
    return Begin(Kind::Leave, "leave", 30000);
}

std::string Ready(bool ready, std::string* why) {
    if (std::string e = Common(why); !e.empty()) return e;
    if (RealMatch()) return Refuse(why, "in_match", "a match is running");
    if (!lobby::Current()) return Refuse(why, "not_in_lobby", "there is no lobby");
    Begin(Kind::Ready, "ready", 20000);
    g_job.ready = ready;
    return "";
}

std::string Start(std::string* why) {
    if (std::string e = Common(why); !e.empty()) return e;
    if (RealMatch()) return Refuse(why, "in_match", "a match is running");
    if (!lobby::Current()) return Refuse(why, "not_in_lobby", "there is no lobby");
    if (lobby::Owner() != lobby::Me()) return Refuse(why, "not_host", "only the host starts the match");
    const std::vector<Member> m = ReadMembers();
    if (m.size() < 2) return Refuse(why, "not_enough_players", "nobody else is in the lobby");
    for (const Member& x : m)
        if (!x.self && !x.ready) return Refuse(why, "not_all_ready", "not every player is ready");
    return Begin(Kind::Start, "start", 60000);
}

std::vector<Friend> Friends() {
    std::vector<Friend> out;
    HMODULE api = GetModuleHandleW(L"steam_api.dll");
    auto accessor = api ? reinterpret_cast<void*(__cdecl*)()>(GetProcAddress(api, "SteamFriends")) : nullptr;
    void* obj = accessor ? accessor() : nullptr;
    if (!obj) return out;
    void** vt = *static_cast<void***>(obj);
    constexpr int kImmediate = 0x04;  // k_EFriendFlagImmediate
    const int n = reinterpret_cast<int(__thiscall*)(void*, int)>(vt[3])(obj, kImmediate);
    for (int i = 0; i < n && i < 2000; ++i) {
        Friend f{};
        reinterpret_cast<uint64_t*(__thiscall*)(void*, uint64_t*, int, int)>(vt[4])(obj, &f.id, i, kImmediate);
        if (!f.id) continue;
        const char* name = reinterpret_cast<const char*(__thiscall*)(void*, uint64_t)>(vt[7])(obj, f.id);
        f.name = name ? name : "";
        f.online = reinterpret_cast<int(__thiscall*)(void*, uint64_t)>(vt[6])(obj, f.id) != 0;  // k_EPersonaStateOffline
        FriendGame g{};
        if (reinterpret_cast<bool(__thiscall*)(void*, uint64_t, FriendGame*)>(vt[8])(obj, f.id, &g)) {
            f.inGame = true;
            f.inThisGame = (g.game & 0xffffff) == kAppId;
            if (f.inThisGame) f.lobby = g.lobby;
        }
        out.push_back(std::move(f));
    }
    return out;
}

bool PhoneSession() { return g_phone; }

void Install() { events::Subscribe(events::Event::Frame, &OnFrame); }
}  // namespace melange::net::lobbyctl
