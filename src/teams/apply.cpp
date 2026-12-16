// Worms per team at match VM creation: the game glue around teams/core.cpp (see apply.h). The method is the lw-spike's
// (docs/teams-re.md): Q1 the entry swap through HkInit, Q2 the wrap and the restore at VM close, Q8 the Wormsign setup
// capture at tick 1 (after this write, before the restore), Q9 FirstWorm left as the frontend set it, Q10 the names.
#include "teams/apply.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "levels/engine.h"
#include "lua/sim/bridge_internal.h"
#include "melange/gamestate.h"
#include "melange/jlog.h"
#include "melange/testcmd.h"
#include "net/net.h"
#include "pilot/pilot.h"
#include "rules/apply.h"
#include "rules/doc.h"
#include "rules/registry.h"
#include "rules/roster_caps.h"
#include "spawns/spawns.h"
#include "teams/core.h"
#include "teams/cpu/cpu.h"
#include "teams/cputest/calib.h"
#include "teams/takeover/takeover.h"
#include "teams/cputest/stocktrace.h"
#include "teams/nostats.h"
#include "teams/roster.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_init.h"
#include "teams/w32/w32.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"
#include "weapons/engine.h"

namespace melange::teams {
namespace {
namespace l5 = melange::lua50;

bool Rd32(uintptr_t a, int32_t* v) {
    __try {
        *v = *reinterpret_cast<const int32_t*>(a);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Wr32(uintptr_t a, int32_t v) {
    __try {
        *reinterpret_cast<int32_t*>(a) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Rd8(uintptr_t a, uint8_t* v) {
    __try {
        *v = *reinterpret_cast<const uint8_t*>(a);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Wr8(uintptr_t a, uint8_t v) {
    __try {
        *reinterpret_cast<uint8_t*>(a) = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A XOM object's AddRef (slot 1) or Release (slot 2), stdcall.
void RefCall(uintptr_t obj, int slot) {
    __try {
        reinterpret_cast<unsigned long(__stdcall*)(uintptr_t)>((*reinterpret_cast<uintptr_t**>(obj))[slot])(obj);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("[teams] a reference call on %08x faulted", static_cast<unsigned>(obj));
    }
}

struct GameMem final : InitMem {
    bool Read32(uintptr_t a, int32_t* v) override { return Rd32(a, v); }
    bool Write32(uintptr_t a, int32_t v) override { return Wr32(a, v); }
    bool Read8(uintptr_t a, uint8_t* v) override { return Rd8(a, v); }
    bool Write8(uintptr_t a, uint8_t v) override { return Wr8(a, v); }
    bool ReadStr(uintptr_t a, std::string* s) override {
        int32_t p = 0;
        if (!Rd32(a, &p)) return false;
        *s = weapons::engine::XStringValue(a);
        return true;
    }
    bool WriteStr(uintptr_t a, const std::string& s) override { return weapons::engine::AssignXString(a, s.c_str()); }
    void AddRef(uintptr_t o) override { RefCall(o, 1); }
    void Release(uintptr_t o) override { RefCall(o, 2); }
};

GameMem g_mem;
Machine g_machine(&g_mem);

struct Vm {
    bool live = false;
    Policy p;
    Report rep;
    bool minesFired = false, left = false, leftOk = false, hasPcall = false;
    int teamsWrapped = 0;
    int teams = 4;   // the t8 mode this VM runs in (4, or 8 with the 8-team tables)
    uint32_t frames = 0;
    Roster roster;
    InitImage rosterImg;   // the start data the roster plays with (roster.ok)
    int extra = 0;         // teams 5..8 that the set-up wrap adds (t8 mode 8): blocks rosterImg.t[4..]
    int extraAdded = 0;    // how many it has added
};
Vm g_vm;
bool g_installed = false;
const void* g_lastFrozen = nullptr;
bool g_frozenTeams = false;
int g_frozenSlots = 16;
int g_frozenMax = 4;
bool g_testArmed = false;
TestSpec g_test;
bool g_replayStock = false, g_replayOnly = false;   // SetReplayRosterModes
int g_replayStart = -1;

// The roster's write to GM.GameInitData, until it is put back (the match VM's close).
struct RosterBackup {
    bool held = false;
    uintptr_t init = 0;
    InitImage orig, ours;
};
RosterBackup g_rosterBackup;

// The Init hook (the melangeInitialise swap) is wanted while the frozen rules have teams or a Test's override waits.
void UpdateHookWanted() { simbridge::SetInitHookWanted(g_frozenTeams || g_testArmed); }
Hook g_beforeMines = nullptr, g_afterInitialise = nullptr;
void* g_beforeMinesUser = nullptr;
void* g_afterInitialiseUser = nullptr;
PublishFn g_sink = nullptr;

std::string Counts(const int* c, int n) {
    std::string s;
    for (int i = 0; i < n; ++i) s += (i ? "/" : "") + std::to_string(c[i]);
    return s.empty() ? "-" : s;
}

Spec ParseSpec(const std::string* canonical) {
    Spec s;
    if (!canonical || canonical->find("\"teams\"") == std::string::npos) return s;
    json::Value doc;
    json::Error e;
    if (!json::Parse(*canonical, &doc, &e) || !doc.IsObject()) return s;
    const json::Value* tv = doc.Get("teams");
    if (!tv) return s;
    rules::TeamsSpec t;
    std::vector<rules::Problem> problems;
    if (!rules::ParseTeams(*tv, &t, &problems)) {
        LOG_ERROR("[teams] the applied document's teams member does not parse: %s", rules::ProblemsJson(problems).c_str());
        return s;
    }
    s.has = true;
    for (int i = 0; i < kEngineTeams; ++i) s.worms[i] = t.worms[i];
    s.safeSpawns = t.spawns == "safe";
    s.slots = t.slots;
    s.maxTeams = t.max;
    return s;
}

// Chooses the w32 mode for `want` slots (16 or 32): 32 only when the storage layer is ready. Returns what the match
// walks. A refusal is logged; the plan then caps at 16 so no spawn is ever outside the 16 slots.
int ChooseSlots(int want, const char* who) {
    if (want == 32) {
        if (w32::SetMode(32)) {
            LOG_INFO("[teams] w32 mode 32 (ready) for %s", who);
            jlog::Rec("teams", jlog::Level::Info, "w32_mode").Int("slots", 32).Str("who", who);
            return 32;
        }
        LOG_ERROR("[teams] w32 mode 32 REFUSED for %s: the 32-worm storage layer is not ready here; the match plays with 16 slots", who);
        jlog::Rec("teams", jlog::Level::Error, "w32_refused").Int("slots", 32).Str("who", who);
    }
    w32::SetMode(16);
    return 16;
}

bool g_played8 = false;      // the last VM was a mode 8 match's, and no start has asked for 8 since

// Chooses the 8-team storage mode (t8) for `want` teams (4 or 8): 8 only when the layer is ready. Never silent: a
// refused 8 is an ERROR line and a jlog record (owner rule: never play 4 teams in place of 8 without saying so).
int ChooseTeams(int want, const char* who) {
    if (want == t8::kMaxTeams) {
        const int was = t8::Mode();
        if (t8::SetMode(t8::kMaxTeams)) {
            g_played8 = false;
            if (was != t8::kMaxTeams) LOG_INFO("[teams] t8 mode 8 (8-team tables) for %s", who);
            jlog::Rec("teams", jlog::Level::Info, "t8_mode").Int("teams", 8).Str("who", who);
            return t8::kMaxTeams;
        }
        LOG_ERROR("[teams] t8 mode 8 REFUSED for %s: the 8-team storage layer is %s here; the engine keeps 4-team tables", who,
                  t8::Ready() ? "ready but the switch failed" : "not ready");
        jlog::Rec("teams", jlog::Level::Error, "t8_refused").Int("teams", 8).Str("who", who).Bool("ready", t8::Ready());
    }
    if (t8::Mode() != t8::kVanillaTeams && t8::SetMode(t8::kVanillaTeams)) LOG_INFO("[teams] t8 mode 4 (%s)", *who ? who : "no 8-team request");
    return t8::kVanillaTeams;
}

uintptr_t ContainerAddr(const char* name) {
    gamestate::Var v;
    if (!gamestate::Var1(name, &v) || v.type != gamestate::VarType::Container) return 0;
    const char* a = std::strstr(v.value, "\"addr\":");
    return a ? static_cast<uintptr_t>(std::strtoull(a + 7, nullptr, 10)) : 0;
}
uintptr_t GameInitAddr() { return ContainerAddr("GM.GameInitData"); }

// ---------------------------------------------------------------- the roster (Melange 0.21)
// The Level_Type of the level this match loads, -1 when it can not be read.
int LevelType() {
    std::string key = levels::engine::CurrentLevelKey();
    const char* from = "";
    const std::string loading = levels::engine::LoadingLevelKey(&from);   // a Test's or pack's override of that key
    if (!loading.empty() && key == from) key = loading;
    levels::engine::Details d;
    return !key.empty() && levels::engine::LevelDetails(key.c_str(), &d) ? d.levelType : -1;
}

bool TestKey(const char* key) { return config::GetBool("CpuTest", key, false); }
bool TestingOn() { return config::GetBool("Testing", "Enabled", false); }

// The applied document's roster with each AI team's persona preset. Pure in the document and the brain mod's catalogue,
// which the ack gate holds equal on every machine.
RosterSpec ParseRoster(const std::string* canonical) {
    RosterSpec s;
    if (!canonical || canonical->find("\"teams\"") == std::string::npos) return s;
    json::Value doc;
    json::Error e;
    if (!json::Parse(*canonical, &doc, &e) || !doc.IsObject()) return s;
    const json::Value* tv = doc.Get("teams");
    rules::TeamsSpec t;
    std::vector<rules::Problem> problems;
    if (!tv || !rules::ParseTeams(*tv, &t, &problems) || !t.HasRoster()) return s;   // ParseSpec reports a bad member
    s.has = true;
    s.sides = t.sides;
    s.takeover.on = t.takeover.on;
    s.takeover.level = t.takeover.level;
    s.takeover.afkTurns = t.takeover.afkTurns;
    s.sidesNumeric = t.sidesNumeric;
    for (int i = 0; i < kEngineTeams; ++i) s.worms[i] = t.worms[i];
    const std::shared_ptr<const rules::Registry> reg = rules::Current();
    std::vector<std::string> used;
    for (const rules::AiEntry& a : t.ai) {
        RosterAi x;
        x.name = a.name;
        x.owner = a.owner;
        x.persona = a.persona;
        x.brain = a.Brain();
        x.level = a.level;
        x.worms = a.worms;
        x.side = a.side;
        x.seed = a.seed;
        const rules::AiCatalog* c = reg ? reg->FindAi(x.brain) : nullptr;
        const rules::AiPersonaDecl* p = c ? c->FindPersona(a.persona) : nullptr;
        if (p) {
            x.speech = p->speech;
            x.cosmetics = p->cosmetics;
            PickNames(p->wormNames, a.seed, &used, x.wormNames, 6);
        } else {
            LOG_WARN("[teams] ai: '%s': no persona '%s' of %s here; the team gets its owner's voice and plain worm names", a.name.c_str(),
                     a.persona.c_str(), x.brain.c_str());
        }
        s.ai.push_back(std::move(x));
    }
    return s;
}

// The test modes of this match. They change what is written, so they act offline only: on one machine of an online match
// they would desync it.
RosterOptions RosterModes() {
    RosterOptions o;
    o.online = wum::Phase() != wum::SessionPhase::None;
    const std::shared_ptr<const rules::MatchRules> m = rules::Applied();
    if (!o.online && m && m->source == "replay") {
        o.stock = g_replayStock;
        o.only = g_replayOnly;
        o.start = g_replayStart;
        if (o.stock || o.only)
            LOG_WARN("[teams] ai: the replay was recorded with%s%s (test only): used here too", o.stock ? " StockRoster" : "", o.only ? " RosterOnly" : "");
        return o;
    }
    const bool allowed = !o.online && TestingOn();
    for (const char* key : {"StockRoster", "RosterOnly"}) {
        if (!TestKey(key)) continue;
        if (allowed) {
            (key[0] == 'S' ? o.stock : o.only) = true;
            LOG_WARN("[teams] ai: [CpuTest] %s=1 (test only): %s", key,
                     key[0] == 'S' ? "the game's own AI plays the roster's AI teams" : "the match has the roster's teams only");
        } else {
            LOG_ERROR("[teams] ai: [CpuTest] %s=1 is IGNORED: %s", key,
                      o.online ? "it acts offline only (one machine with it would desync the match)" : "it needs [Testing] Enabled=1");
            jlog::Rec("teams", jlog::Level::Error, "cputest_ignored").Str("key", key).Bool("online", o.online);
        }
    }
    // [CpuTest] StockTeams=2 or 1,3 (roster positions, from 1): those AI teams get Skill = their level and the game's own AI plays
    // them, the other roster teams keep their brain. For a duel of a brain against the game's CPU (the Mentat God bench).
    if (const std::string st = config::GetString("CpuTest", "StockTeams", ""); !st.empty()) {
        if (allowed) {
            for (size_t i = 0; i < st.size();) {
                const size_t j = st.find(',', i);
                const int k = std::atoi(st.substr(i, j == std::string::npos ? std::string::npos : j - i).c_str());
                if (k >= 1 && k <= 8) o.stockMask |= 1u << (k - 1);
                if (j == std::string::npos) break;
                i = j + 1;
            }
            LOG_WARN("[teams] ai: [CpuTest] StockTeams=%s (test only): the game's own AI plays those roster teams (mask %x)", st.c_str(), o.stockMask);
        } else {
            LOG_ERROR("[teams] ai: [CpuTest] StockTeams=%s is IGNORED: %s", st.c_str(), o.online ? "it acts offline only" : "it needs [Testing] Enabled=1");
        }
    }
    if (o.only) {
        o.start = config::GetInt("CpuTest", "StartAlly", -1);
        if (o.start >= 0) LOG_WARN("[teams] ai: [CpuTest] StartAlly=%d (test only): that alliance plays first", o.start);
    }
    return o;
}

// What the match's stats and save follow (teams/nostats.h): ai, max 8 or takeover; never sides alone.
nostats::Doc StatsDoc(const std::string* canonical) {
    nostats::Doc d;
    if (!canonical || canonical->find("\"teams\"") == std::string::npos) return d;
    json::Value doc;
    json::Error e;
    if (!json::Parse(*canonical, &doc, &e) || !doc.IsObject()) return d;
    const json::Value* tv = doc.Get("teams");
    rules::TeamsSpec t;
    std::vector<rules::Problem> problems;
    if (!tv || !rules::ParseTeams(*tv, &t, &problems)) return d;
    d.ai = !t.ai.empty();
    d.max8 = t.max == 8;
    d.takeover = t.takeover.on;
    return d;
}

bool RestoreRoster(const char* why) {
    if (!g_rosterBackup.held) return false;
    const InitRestore r = RestoreInit(&g_mem, g_rosterBackup.init, g_rosterBackup.orig, g_rosterBackup.ours);
    g_rosterBackup = RosterBackup{};
    g_machine.Forget();   // the roster's image held the counts too
    LOG_INFO("[teams] ai: the start data was put back (%s): %d field(s)%s", why, r.restored,
             r.kept ? (", " + std::to_string(r.kept) + " changed by the game since and left").c_str() : "");
    jlog::Rec("teams", jlog::Level::Info, "ai_restored").Str("why", why).Int("restored", r.restored).Int("kept", r.kept);
    return true;
}

// Writes the roster into GM.GameInitData, before the counts are planned; sets the counts to plan with in *s.
bool InjectRoster(uintptr_t init, const RosterSpec& spec, Spec* s, RosterResult* out, std::string* err) {
    Roster& ro = g_vm.roster;
    RosterOptions o = RosterModes();
    o.maxTeams = g_vm.teams;
    InitImage in;
    if (!init || !ReadInit(&g_mem, init, &in) || in.n < 1 || in.n > kEngineTeams) {
        *err = "GM.GameInitData is unreadable";
        return false;
    }
    *out = ComposeRoster(in, spec, o);
    for (const std::string& x : out->errors) {
        LOG_ERROR("[teams] ai: NOT added: %s", x.c_str());
        jlog::Rec("teams", jlog::Level::Error, "ai_left_out").Str("why", x);
    }
    if (const char* no = LevelRefusal(LevelType(), out->img.n)) {
        *err = no;
        return false;
    }
    ro.stock = o.stock;
    ro.stockMask = o.stockMask;
    ro.only = o.only;
    ro.start = o.start;
    g_rosterBackup.held = true;
    g_rosterBackup.init = init;
    g_rosterBackup.orig = in;
    g_rosterBackup.ours = out->img;
    if (!WriteInit(&g_mem, init, in, out->img)) {
        *err = "writing the roster into GM.GameInitData failed";
        return false;
    }
    for (int i = 0; i < kMaxTeams; ++i) s->worms[i] = out->worms[i];
    s->extra = std::max(0, out->img.n - kEngineTeams);
    return true;
}

// After the counts: what the match plays, for the report, the capture and the readers.
void FinishRoster(const RosterSpec& spec, const RosterResult& rr) {
    Roster& ro = g_vm.roster;
    if (!ReadInit(&g_mem, g_rosterBackup.init, &g_vm.rosterImg)) return;
    // Teams 5..8 are not in GameInitData: they stay the composed image's, with the planned counts.
    for (int i = kEngineTeams; i < g_vm.p.n; ++i) {
        g_vm.rosterImg.t[i] = rr.img.t[i];
        g_vm.rosterImg.t[i].num[kInWorms] = g_vm.p.counts[i];
    }
    g_vm.rosterImg.n = g_vm.p.n;
    g_rosterBackup.ours = g_vm.rosterImg;   // the plan's counts are part of what the restore undoes
    const InitImage& g = g_vm.rosterImg;
    ro.ok = true;
    ro.n = g.n;
    int levels[kMaxTeams] = {};
    for (int i = 0; i < g.n && i < kMaxTeams; ++i) {
        RosterSlot& x = ro.slots[i];
        const TeamBlock& b = g.t[i];
        x.name = b.str[kIsName];
        x.player = b.str[kIsPlayer];
        x.worms = g_vm.p.counts[i];
        x.alliance = b.num[kInAlly];
        if (rr.ai[i] >= 0) {
            const RosterAi& a = spec.ai[static_cast<size_t>(rr.ai[i])];
            x.ai = true;
            x.stock = ro.stock || ((ro.stockMask >> rr.ai[i]) & 1u);
            x.level = levels[i] = a.level;
            x.persona = a.persona;
            x.brain = a.brain;
            x.seed = a.seed;
        }
        LOG_INFO("[teams] ai: team %d '%s' %s player %s worms %d alliance %d%s", i + 1, x.name.c_str(), x.ai ? "AI" : "human", x.player.c_str(),
                 x.worms, x.alliance,
                 x.ai ? (" level " + std::to_string(x.level) + " persona " + x.persona + " seed " + std::to_string(x.seed) + " skill " +
                         std::to_string(b.num[kInSkill]) + " speech " + b.str[kIsSpeech] + " worms " + b.str[kIsW1] + ", " + b.str[kIsW2] + ", ...").c_str()
                      : "");
    }
    ro.fnv16 = Hex16(FoldRoster(0xcbf29ce484222325ull, ro.n, g, g_vm.p.counts, levels));
    LOG_INFO("[teams] ai: roster %s: %d teams (%d AI), turns start with alliance %d, queues %d/%d/%d/%d", ro.fnv16.c_str(), ro.n,
             ro.n - rr.humans, g.allyToStart, g.allyTeam[0], g.allyTeam[1], g.allyTeam[2], g.allyTeam[3]);
    jlog::Rec("teams", jlog::Level::Info, "ai_roster").Str("fnv", ro.fnv16).Int("teams", ro.n).Int("ai", ro.n - rr.humans)
        .Bool("stock", ro.stock).Bool("only", ro.only);
}

constexpr uint32_t kAiParamsFrom = 0x14, kAiParamsTo = 0x94;   // the first 32 fields of an AIParametersContainer

// teams.ai: the roster of this match VM and every field of the live start data.
bool VerbAi(std::string_view, void*) {
    LOG_INFO("[teams] ai: layer %s; roster %s; StockRoster %d RosterOnly %d (Testing %d); backup %s", rules::roster::AiLayerReady() ? "ready" : "off",
             g_vm.live && g_vm.roster.has ? RosterJson().c_str() : "none", TestKey("StockRoster") ? 1 : 0, TestKey("RosterOnly") ? 1 : 0, TestingOn() ? 1 : 0,
             g_rosterBackup.held ? "held" : "none");
    InitImage g;
    if (!ReadInit(&g_mem, GameInitAddr(), &g)) {
        LOG_INFO("[teams] ai: GM.GameInitData is unreadable");
        return true;
    }
    LOG_INFO("[teams] ai: data: teams %d allyToStart %d allyTeam %d/%d/%d/%d", g.n, g.allyToStart, g.allyTeam[0], g.allyTeam[1], g.allyTeam[2], g.allyTeam[3]);
    for (int i = 0; i < kEngineTeams; ++i) {
        const TeamBlock& b = g.t[i];
        std::string line;
        for (const std::string& s : b.str) line += (line.empty() ? "'" : " '") + s + "'";
        LOG_INFO("[teams] ai: data: T%d %s worms %d skill %d grave %d sweapon %d ally %d first %d handicap %d local %d custom %08x", i + 1, line.c_str(),
                 b.num[kInWorms], b.num[kInSkill], b.num[kInGrave], b.num[kInSWeapon], b.num[kInAlly], b.num[kInFirst], b.num[kInHandicap], b.isLocal,
                 static_cast<unsigned>(b.custom));
    }
    // Whose AI parameters each worm has: the engine copies AIParams.CPU<level> into a CPU worm's AIParams.Worm<slot>.
    std::string line;
    for (int w = 0; w < 16; ++w) {
        char name[32];
        snprintf(name, sizeof name, "AIParams.Worm%.2d", w);
        const uintptr_t at = ContainerAddr(name);
        std::string of = at ? "other" : "none";
        for (int k = 1; k <= 5 && at; ++k) {
            const uintptr_t cpu = ContainerAddr(("AIParams.CPU" + std::to_string(k)).c_str());
            bool same = cpu != 0;
            for (uint32_t off = kAiParamsFrom; off < kAiParamsTo && same; off += 4) {
                int32_t x = 0, y = 0;
                same = Rd32(at + off, &x) && Rd32(cpu + off, &y) && x == y;
            }
            if (same) of = (of == "other" ? "CPU" : of + "/CPU") + std::to_string(k);
        }
        line += " " + std::to_string(w) + "=" + of;
    }
    LOG_INFO("[teams] ai: AIParams:%s", line.c_str());
    return true;
}

// melangeTeams(op, ...): the wrap chunk's calls into C (core.h WrapChunk). Never raises.
int LuaTeams(l5::State* L) {
    const auto& a = l5::A();
    const char* op = a.isstring(L, 1) ? a.tostring(L, 1) : "";
    try {
        if (std::strcmp(op, "name") == 0) {
            const int k = a.isnumber(L, 2) ? static_cast<int>(a.tonumber(L, 2)) : 0;
            const char* w1 = a.isstring(L, 3) ? a.tostring(L, 3) : "";
            const char* w2 = a.isstring(L, 4) ? a.tostring(L, 4) : "";
            const std::string n = WormName(k, w1 ? w1 : "", w2 ? w2 : "");
            a.pushstring(L, n.c_str());
            return 1;
        }
        if (std::strcmp(op, "extra") == 0) {
            const int i = a.isnumber(L, 2) ? static_cast<int>(a.tonumber(L, 2)) : 0;
            if (i == 0) {
                a.pushnumber(L, static_cast<float>(g_vm.extra));
                return 1;
            }
            const SetupArg x = i >= 1 && i <= g_vm.extra ? TeamSetupArg(g_vm.rosterImg.t[kEngineTeams + i - 1], static_cast<int>(a.tonumber(L, 3))) : SetupArg{};
            if (x.kind == SetupArg::Text) a.pushstring(L, x.text.c_str());
            else if (x.kind == SetupArg::Number) a.pushnumber(L, static_cast<float>(x.number));
            else if (x.kind == SetupArg::Flag) a.pushboolean(L, x.number);
            else return 0;
            return 1;
        }
        if (std::strcmp(op, "added") == 0) {
            ++g_vm.extraAdded;
            LOG_INFO("[teams] team %.0f was set up from the roster (WormIndex now %.0f)", a.tonumber(L, 2), a.tonumber(L, 3));
        } else if (std::strcmp(op, "t8") == 0) {
            LOG_INFO("[teams] t8 Lua installed: 8-team name helpers; teams 5-8 %s, %d to add", a.toboolean(L, 2) ? "reset from the blanks" : "have no blanks (kept)",
                     g_vm.extra);
        } else if (std::strcmp(op, "nosetup") == 0) {
            LOG_ERROR("[teams] melangeInitialise: no lib_SetupMultiplayerWormsAndTeams to add teams 5-8 to");
        } else if (std::strcmp(op, "team") == 0) {
            ++g_vm.teamsWrapped;
            LOG_INFO("[teams] a team was set up with %.0f worms (worms 7..%.0f added; WormIndex now %.0f)", a.tonumber(L, 2),
                     a.tonumber(L, 2), a.tonumber(L, 3));
        } else if (std::strcmp(op, "mines") == 0) {
            g_vm.minesFired = true;
            if (g_beforeMines) g_beforeMines(L, g_beforeMinesUser);
        } else if (std::strcmp(op, "leave") == 0) {
            g_vm.left = true;
            g_vm.leftOk = a.toboolean(L, 2) != 0;
            g_vm.hasPcall = a.toboolean(L, 3) != 0;
            LOG_INFO("[teams] melangeInitialise: the level's Initialise returned %s (%s); mines hook %s; %d team(s) given worms 7-8",
                     g_vm.leftOk ? "ok" : "an ERROR (raised again for the engine)", g_vm.hasPcall ? "under pcall" : "no pcall in this VM",
                     g_vm.minesFired ? "ran" : "did not run", g_vm.teamsWrapped);
        } else if (std::strcmp(op, "w32") == 0) {
            LOG_INFO("[teams] w32 Lua installed: 32-slot name helpers, Survivor post-step %s, unspawn wrap %s",
                     a.tonumber(L, 2) != 0 ? "on" : "off", a.tonumber(L, 3) == 1 ? "MultiplayerDestruction" : a.tonumber(L, 3) == 2 ? "StatueDefend" : "off");
        } else if (std::strcmp(op, "clamp") == 0) {
            LOG_INFO("[teams] Wormpot SetSpecialistTeam clamped to 6 worms (7-8 worms per team)");
        } else if (std::strcmp(op, "noinit") == 0) {
            LOG_WARN("[teams] melangeInitialise: this match VM has no Initialise");
        } else if (std::strcmp(op, "noteam") == 0) {
            LOG_WARN("[teams] melangeInitialise: no lib_SetupMultiplayerTeam to wrap: teams keep at most 6 worms in this mode");
        }
    } catch (...) {
        LOG_ERROR("[teams] melangeTeams(%s) threw", op);
    }
    return 0;
}

struct SwapCtx {
    l5::State* L = nullptr;
    bool done = false;   // melangeInitialise runs in place of Initialise
    std::string why;
};

bool CanSwap(std::string* why) {
    if (simbridge::InInit() && std::strcmp(simbridge::InitEntry(), "Initialise") == 0) return true;
    *why = simbridge::InInit() ? "this Init's entry is not Initialise" : "the Init hook was off when this match VM was created";
    return false;
}

// Machine::Apply's swap: defines melangeTeams and melangeInitialise on the new VM (before the libraries load, so the
// strict loader's snapshot holds them unchanged) and makes Init call melangeInitialise.
bool Swap(bool wrapTeams, void* user) {
    auto* c = static_cast<SwapCtx*>(user);
    if (!CanSwap(&c->why)) return false;
    if (!c->L || !l5::Check()) {
        c->why = "the engine's Lua is not available";
        return false;
    }
    const auto& a = l5::A();
    const int top = a.gettop(c->L);
    a.pushstring(c->L, kHookName);
    a.pushcclosure(c->L, &LuaTeams, 0);
    a.settable(c->L, l5::kGlobals);
    // melangeWormSlots (16 or 32): the worm containers the match has. A number, so the strict snapshot ignores it;
    // Erg's generated chunks bound their worm loops by it (absent -> 16).
    a.pushstring(c->L, "melangeWormSlots");
    a.pushnumber(c->L, static_cast<float>(w32::Slots()));
    a.settable(c->L, l5::kGlobals);
    const std::string chunk = WrapChunk(wrapTeams, w32::Slots() == 32, t8::Mode() == t8::kMaxTeams);
    bool ok = a.loadbuffer(c->L, chunk.data(), chunk.size(), "=melangeTeams") == 0 && a.pcall(c->L, 0, 0, 0) == 0;
    if (!ok) {
        const char* e = a.tostring(c->L, -1);
        c->why = std::string("the wrap chunk failed: ") + (e ? e : "?");
    } else {
        a.pushstring(c->L, kEntryName);
        a.gettable(c->L, l5::kGlobals);
        ok = a.type(c->L, -1) == l5::kTFunction;
        if (!ok) c->why = "melangeInitialise is not defined after the chunk";
    }
    a.settop(c->L, top);
    if (ok && !simbridge::SetInitEntry(kEntryName)) {
        c->why = "the entry could not be swapped";
        ok = false;
    }
    c->done = ok;
    return ok;
}

void LogRestore(const RestoreResult& r, const char* why) {
    if (!r.any) return;
    LOG_INFO("[teams] restored (%s): worms per team %d/%d/%d/%d (%d entries put back%s)", why, r.now[0], r.now[1], r.now[2], r.now[3],
             r.restored, r.kept ? (", " + std::to_string(r.kept) + " changed by the game since and left").c_str() : "");
    jlog::Rec("teams", jlog::Level::Info, "restored").Str("why", why).Uint("restored", static_cast<uint64_t>(r.restored))
        .Uint("kept", static_cast<uint64_t>(r.kept)).Str("now", Counts(r.now, kEngineTeams));
}

uint32_t g_sinceClose = 0;   // frames since the match VM closed

// Mode 8 -> 4 once the match's scene is gone. Going back at the VM's close is a crash: the worm labels (0x5eb68f) draw a
// worm of team 5 once more, and the 4-team accessor gives them another object.
void LeaveTeams8WhenClear() {
    if (t8::Mode() == t8::kVanillaTeams || g_sinceClose < 30 || t8::SceneLive()) return;
    ChooseTeams(t8::kVanillaTeams, "nothing asks for 8 teams any more");
}

void AfterInit(l5::State* L, int result) {
    if (!g_vm.live || !g_vm.p.hasTeams) return;
    if (g_vm.p.wrap && !g_vm.left)
        LOG_WARN("[teams] Init returned %d but melangeInitialise did not finish (the level's Initialise raised, or the strict loader "
                 "refused the list)", result);
    if (g_vm.extraAdded != g_vm.extra) {
        LOG_ERROR("[teams] %d of the %d teams past the fourth were set up", g_vm.extraAdded, g_vm.extra);
        jlog::Rec("teams", jlog::Level::Error, "extra_missing").Int("added", g_vm.extraAdded).Int("wanted", g_vm.extra);
    }
    if (g_afterInitialise) g_afterInitialise(L, g_afterInitialiseUser);
    if (!g_vm.rep.published) PublishApplied(0);
}

void OnFrame() {
    const std::shared_ptr<const rules::MatchRules> f = rules::Frozen();
    if (f.get() != g_lastFrozen) {
        g_lastFrozen = f.get();
        OnFrozen(f ? &f->canonical : nullptr);
    }
    nostats::OnFrame();
    // Mode 32 is kept only for a Test that is armed or frozen rules that ask for it (a disarmed Test goes back to 16).
    ++g_sinceClose;
    if (!g_vm.live && !g_testArmed && w32::Mode() != 16 && !(g_frozenTeams && g_frozenSlots == 32) && w32::SetMode(16))
        LOG_INFO("[teams] w32 mode 16 (nothing asks for 32 slots any more)");
    // Mode 8 too; and frozen rules that asked for it stay frozen after the match, so back at the frontend it goes as well
    // (the next start freezes again).
    if (!g_vm.live && !g_testArmed && t8::Mode() != t8::kVanillaTeams &&
        (!(g_frozenTeams && g_frozenMax == t8::kMaxTeams) || (g_played8 && levels::engine::AtFrontend())))
        LeaveTeams8WhenClear();
    if (g_vm.live && g_vm.p.hasTeams && !g_vm.rep.published && ++g_vm.frames > 120) {
        LOG_WARN("[teams] the applied report did not follow Initialise (the Init hook did not run for this VM): reported now");
        PublishApplied(0);
    }
}

bool VerbStatus(std::string_view, void*) {
    const Backup& b = g_machine.State();
    LOG_INFO("[teams] status: frozen teams %s; VM %s (teams %s, n %d, counts %s, wrap %s, safe %s, mines hook %s, applied %s); backup "
             "held %s (orig %d/%d/%d/%d, wrote %d/%d/%d/%d); Init hook wanted %s",
             g_frozenTeams ? "yes" : "no", g_vm.live ? std::to_string(g_vm.p.vm).c_str() : "-", g_vm.p.hasTeams ? "yes" : "no", g_vm.p.n,
             Counts(g_vm.p.counts, g_vm.p.n).c_str(), g_vm.p.wrap ? "on" : "off", g_vm.p.safeSpawns ? "on" : "off",
             g_vm.minesFired ? "ran" : "no", g_vm.rep.published ? g_vm.rep.fnv16.c_str() : "-", b.Held() ? "yes" : "no", b.orig[0],
             b.orig[1], b.orig[2], b.orig[3], b.wrote[0], b.wrote[1], b.wrote[2], b.wrote[3], g_frozenTeams ? "yes" : "no");
    return true;
}
}  // namespace

void Install() {
    if (g_installed) return;
    g_installed = true;
    simbridge::SetAfterInit(&AfterInit);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    testcmd::Register("teams.status", &VerbStatus);
    testcmd::Register("teams.ai", &VerbAi);
    cpu::Install();
    pilot::Install();
    takeover::Install();
    rules::roster::SetAiLayerReady(true);   // roster documents can be acked and played (rules/roster_caps.h)
    w32::Install();   // the 32-worm engine layer: S now, before the first frame (docs/w32-re.md "Engine layer")
    t8::Install();    // the 8-team storage layer: verified now, written per match (docs/teams8-re.md "Storage layer"); after w32 (release hook)
    cputest::InstallStockTrace();   // [CpuTest] StockTrace=1 only (test only; docs/developer-guide.md "Stock AI trace")
    cputest::InstallCalib();        // [CpuTest] Seed and HoldEnd only (test only; docs/developer-guide.md "Roster test modes")
}

void OnFrozen(const std::string* canonical) {
    const Spec s = ParseSpec(canonical);
    if (s.has != g_frozenTeams)
        LOG_INFO("[teams] the frozen rules %s a teams member: the Init hook is %s", s.has ? "have" : "no longer have",
                 s.has ? "kept on" : "left to the sim mods");
    g_frozenTeams = s.has;
    g_frozenSlots = s.has ? s.slots : 16;
    g_frozenMax = s.has ? s.maxTeams : 4;
    UpdateHookWanted();
    if (!g_vm.live && !g_testArmed) {   // never change the mode under a running match; an armed Test's slots win   // never change the mode under a running match
        if (s.has && s.slots == 32) ChooseSlots(32, "the frozen rules");
        else if (w32::Mode() != 16) {
            w32::SetMode(16);
            LOG_INFO("[teams] w32 mode 16 (%s)", s.has ? "the frozen rules have 16 slots" : "the frozen rules are dropped");
        }
        // The 8-team tables, the same way: decided here, before the load frame (docs/teams8-re.md "Storage layer").
        // Back to 4 is OnFrame's: never under a scene that still draws worms of teams 5-8.
        if (g_frozenMax == t8::kMaxTeams) ChooseTeams(t8::kMaxTeams, "the frozen rules (teams.max 8)");
        else LeaveTeams8WhenClear();
    }
    if (!s.has && !g_vm.live && !g_testArmed && !RestoreRoster("the frozen rules have no teams any more"))
        LogRestore(g_machine.Restore(), "the frozen rules have no teams any more");
}

namespace {
int LeaveTeams8(const std::string& why) {
    LOG_ERROR("[teams] t8 mode 8 NOT used: %s; the engine keeps 4-team tables", why.c_str());
    jlog::Rec("teams", jlog::Level::Error, "t8_refused").Int("teams", 8).Str("why", why);
    return ChooseTeams(t8::kVanillaTeams, "mode 8 can not be used");
}

// Teams 5..8 of this match: the image's, for the set-up wrap.
void SetExtra(const InitImage& g) {
    g_vm.extra = std::max(0, g.n - kEngineTeams);
    for (int i = 0; i < kMaxTeams; ++i) g_vm.rosterImg.t[i] = g.t[i];
}

// A Test with 5..8 teams: the start data's four, then the same again (level.test; no roster).
void AddTestTeams(int teams, Spec* s) {
    InitImage g;
    std::string why;
    if (const char* no = LevelRefusal(LevelType(), teams)) why = no;
    else if (g_vm.teams != t8::kMaxTeams) why = "the 8-team tables are not in use";
    else if (!ReadInit(&g_mem, GameInitAddr(), &g) || g.n != kEngineTeams) why = "the start data does not have four teams";
    if (!why.empty()) {
        LOG_ERROR("[teams] the Test's %d teams are NOT played: %s", teams, why.c_str());
        jlog::Rec("teams", jlog::Level::Error, "test_teams_refused").Int("teams", teams).Str("why", why);
        s->maxTeams = kEngineTeams;
        if (g_vm.teams == t8::kMaxTeams) g_vm.teams = LeaveTeams8(why);
        return;   // the four teams play
    }
    GrowTeams(&g, teams);
    SetExtra(g);
    s->extra = g_vm.extra;
    for (int i = kEngineTeams; i < teams; ++i)
        if (!s->worms[i]) s->worms[i] = std::clamp(g.t[i].num[kInWorms], 1, kMaxPerTeam);
}
}  // namespace

void OnVmCreated(l5::State* L, const std::string* canonical) {
    g_vm = Vm{};
    g_vm.live = true;
    g_vm.p.vm = l5::ContextSerial();
    RestoreRoster("missed at the last match VM's close");   // a frontend value changed since is left
    Spec s = ParseSpec(canonical);
    bool testWas = g_testArmed;
    int testTeams = 0;
    if (g_testArmed) {
        // A Test's own teams win over a frozen rules member; never summed or mixed.
        if (s.has)
            LOG_INFO("[teams] the Test's teams override the frozen rules' teams member (worms %d/%d/%d/%d, spawns %s)", g_test.worms[0],
                     g_test.worms[1], g_test.worms[2], g_test.worms[3], g_test.safeSpawns ? "safe" : "engine");
        s = Spec{};
        s.has = true;
        for (int i = 0; i < kMaxTeams; ++i) s.worms[i] = g_test.worms[i];
        testTeams = g_test.teams;
        if (testTeams > kEngineTeams) s.maxTeams = t8::kMaxTeams;
        s.safeSpawns = g_test.safeSpawns;
        s.slots = g_test.slots;
        if (g_test.skipPass1) spawns::SetDebugSkip(g_test.skipPass1);
        g_testArmed = false;
        g_test = TestSpec{};
        UpdateHookWanted();
    }
    nostats::OnVmCreated(testWas ? nostats::Doc{} : StatsDoc(canonical));   // a Test has no roster
    // The mode is normally set before the load (OnFrozen, the Test arm): the HUD and the WormManager are built in the load
    // frame, before this VM (docs/w32-re.md Q1). A switch here is late: memory-safe (S sizes everything for 32), but the
    // first HUD pass walked the old mode.
    const int want = s.has ? s.slots : 16;
    if (w32::Mode() != want && (want == 32 ? w32::Ready() : true))
        LOG_WARN("[teams] w32 late switch %d -> %d at the match VM (%s)", w32::Mode(), want, testWas ? "the Test" : s.has ? "the applied rules" : "no teams");
    s.slots = s.has ? ChooseSlots(s.slots, testWas ? "the Test" : "the applied rules") : ChooseSlots(16, "");
    g_vm.p.slots = s.slots;
    const int wantTeams = s.has && s.maxTeams == t8::kMaxTeams ? t8::kMaxTeams : t8::kVanillaTeams;
    if (t8::Mode() != wantTeams && (wantTeams == t8::kMaxTeams ? t8::Ready() : true))
        LOG_WARN("[teams] t8 late switch %d -> %d at the match VM (%s)", t8::Mode(), wantTeams, testWas ? "the Test" : s.has ? "the applied rules" : "no teams");
    g_vm.teams = ChooseTeams(wantTeams, wantTeams != t8::kMaxTeams ? "" : testWas ? "the Test" : "the applied rules (teams.max 8)");
    // Mode 8 needs the set-up wrap (it resets teams 5..8): without it the match keeps the 4-team tables, and says so.
    if (std::string no; g_vm.teams == t8::kMaxTeams && !CanSwap(&no)) g_vm.teams = LeaveTeams8(no);
    if (!s.has) {
        // A restore that was missed (an abort path): this VM must not read our counts.
        LogRestore(g_machine.Restore(), "a match VM without teams");
        return;
    }
    // The roster first: its teams are part of the start data the counts are planned from. A Test's teams have none.
    if (testTeams > kEngineTeams) AddTestTeams(testTeams, &s);
    const RosterSpec roster = testWas ? RosterSpec{} : ParseRoster(canonical);
    RosterResult rr;
    std::string rosterErr;
    g_vm.roster.has = roster.has;
    const bool rosterOk = !roster.has || InjectRoster(GameInitAddr(), roster, &s, &rr, &rosterErr);
    if (!rosterOk) {
        LOG_ERROR("[teams] ai: the roster is NOT applied: %s", rosterErr.c_str());
        jlog::Rec("teams", jlog::Level::Error, "ai_failed").Str("error", rosterErr);
        g_vm.roster.error = rosterErr;
    }
    s.teams8 = g_vm.teams == t8::kMaxTeams;
    if (roster.has && rosterOk) SetExtra(rr.img);
    SwapCtx ctx;
    ctx.L = L;
    const VmResult r = g_machine.Apply(GameInitAddr(), s, &Swap, &ctx);
    g_vm.p.hasTeams = true;
    g_vm.p.safeSpawns = s.safeSpawns;
    g_vm.rep.hasTeams = true;
    if (!r.ok) {
        // n 0 and no counts: the teams fnv then differs from every peer that applied them, and the host says so.
        LOG_ERROR("[teams] NOT applied: %s", r.error.c_str());
        jlog::Rec("teams", jlog::Level::Error, "apply_failed").Str("error", r.error);
        if (g_vm.teams == t8::kMaxTeams) {
            RestoreRoster("the teams were not applied");
            g_vm.extra = 0;
            g_vm.roster.error = r.error;
            g_vm.teams = LeaveTeams8(r.error);
        }
        return;
    }
    g_vm.p.n = r.n;
    for (int i = 0; i < kMaxTeams; ++i) g_vm.p.counts[i] = r.counts[i];
    for (int i = kEngineTeams; i < r.n; ++i) g_vm.rosterImg.t[i].num[kInWorms] = r.counts[i];
    if (g_vm.extra) t8::start::SetTeams(g_vm.rosterImg.t + kEngineTeams, g_vm.extra);
    g_vm.p.wrap = ctx.done;
    if (roster.has && rosterOk) {
        FinishRoster(roster, rr);
        cpu::OnRoster(g_vm.roster);
        pilot::OnRoster();   // after cpu: it asks cpu whose turn it is
        takeover::OnRoster(roster.takeover.on, roster.takeover.level, roster.takeover.afkTurns);
    }
    const std::string req = Counts(r.plan.requested, r.n), fin = Counts(r.counts, r.n), was = Counts(r.was, r.n);
    LOG_INFO("[teams] %d team%s: requested %s -> %s%s (were %s); set-up wrap %s%s; safe spawns %s", r.n, r.n == 1 ? "" : "s", req.c_str(),
             fin.c_str(), r.plan.clamped ? (" (" + std::to_string(s.slots) + "-worm cap)").c_str() : "", was.c_str(), r.wrapTeams ? "on (worms 7-8)" : g_vm.p.wrap ? (s.slots == kMaxSlots ? "on (32 slots)" : s.teams8 ? "on (8 teams)" : "on (mines hook only)") : "off",
             r.firstFixed ? (", " + std::to_string(r.firstFixed) + " FirstWorm moved into range").c_str() : "", s.safeSpawns ? "armed" : "off");
    if (r.needWrap && !ctx.why.empty())
        LOG_WARN("[teams] the set-up wrap is not in place (%s)%s", ctx.why.c_str(),
                 r.capped6                ? ": every team keeps at most 6 worms in this match"
                 : s.slots == kMaxSlots ? ": the 32-slot set-up fixes are not installed; the spawn solver falls back to after Initialise"
                                          : ": the spawn solver falls back to after Initialise");
    jlog::Rec("teams", r.capped6 ? jlog::Level::Warn : jlog::Level::Info, "applied")
        .Uint("n", static_cast<uint64_t>(r.n)).Str("requested", req).Str("final", fin).Str("was", was)
        .Bool("clamped", r.plan.clamped).Bool("wrap", g_vm.p.wrap).Bool("wrapTeams", r.wrapTeams).Bool("capped6", r.capped6)
        .Bool("safeSpawns", s.safeSpawns).Str("why", ctx.why).Uint("vm", g_vm.p.vm);
}

void OnVmClosed() {
    if (!g_vm.live) return;
    takeover::OnVmClosed();
    pilot::OnVmClosed();
    cpu::OnVmClosed();
    g_vm.live = false;
    nostats::OnVmClosed();
    if (!RestoreRoster("the match VM closed")) LogRestore(g_machine.Restore(), "the match VM closed");
    if (w32::Mode() != 16) {
        w32::SetMode(16);
        LOG_INFO("[teams] w32 mode 16 (the match VM closed)");
    }
    // The 8-team tables stay: the HUD still draws every worm until the scene is gone (OnFrame, LeaveTeams8WhenClear).
    g_sinceClose = 0;
    g_played8 = t8::Mode() != t8::kVanillaTeams;
    g_vm.p = Policy{};
    g_vm.rep = Report{};
}

void SetTestOverride(const TestSpec* t) {
    g_testArmed = t != nullptr;
    g_test = t ? *t : TestSpec{};
    UpdateHookWanted();
    if (t) LOG_INFO("[teams] a Test's teams are armed for the next match VM: worms %d/%d/%d/%d, spawns %s, slots %d", t->worms[0], t->worms[1],
                    t->worms[2], t->worms[3], t->safeSpawns ? "safe" : "engine", t->slots);
    // The w32 mode is chosen here, on the main thread, before the load frame (docs/w32-re.md Q1.4); OnVmCreated only
    // re-asserts it.
    if (g_vm.live) return;
    // A disarm (any thread) is undone by OnFrame on the main thread.
    if (t && (t->slots == 32 || w32::Mode() != 16)) ChooseSlots(t->slots == 32 ? 32 : 16, "the Test (armed)");
    const int want = t && t->teams > kEngineTeams ? t8::kMaxTeams : t8::kVanillaTeams;
    if (t && want == t8::kMaxTeams) ChooseTeams(want, "the Test (armed)");
    else if (t) LeaveTeams8WhenClear();
}
bool TestOverrideArmed() { return g_testArmed; }

Policy Current() { return g_vm.live ? g_vm.p : Policy{}; }
bool SpawnsArmed() { return g_vm.live && g_vm.p.hasTeams && g_vm.p.safeSpawns; }

void SetOnBeforeMines(Hook fn, void* user) {
    g_beforeMines = fn;
    g_beforeMinesUser = user;
}

void SetOnAfterInitialise(Hook fn, void* user) {
    g_afterInitialise = fn;
    g_afterInitialiseUser = user;
}

bool MinesHookFired() { return g_vm.live && g_vm.minesFired; }

void PublishApplied(uint64_t solverDigest) {
    if (!g_vm.live || !g_vm.p.hasTeams || g_vm.rep.published) return;
    g_vm.rep.published = true;
    g_vm.rep.n = g_vm.p.n;
    for (int i = 0; i < kMaxTeams; ++i) g_vm.rep.counts[i] = g_vm.p.counts[i];
    g_vm.rep.digest = solverDigest;
    g_vm.rep.slots = g_vm.p.slots;
    uint64_t fnv = TeamsFnv(g_vm.p.n, g_vm.p.counts, solverDigest, g_vm.p.slots, w32::PatchSetFnv(),
                            g_vm.teams == t8::kMaxTeams ? t8::PatchSetFnv() : 0);
    if (g_vm.roster.has) {   // only with ai, sides, max or takeover: every other document reports 0.20's bytes
        int levels[kMaxTeams] = {};
        for (int i = 0; i < kMaxTeams; ++i) levels[i] = g_vm.roster.slots[i].level;
        fnv = FoldRoster(fnv, g_vm.roster.n, g_vm.rosterImg, g_vm.p.counts, levels);   // n 0 when it could not be applied
    }
    g_vm.rep.fnv16 = Hex16(fnv);
    LOG_INFO("[teams] applied: teams fnv %s (%d teams, %s worms, solver digest %016llx)", g_vm.rep.fnv16.c_str(), g_vm.p.n,
             Counts(g_vm.p.counts, g_vm.p.n).c_str(), static_cast<unsigned long long>(solverDigest));
    jlog::Rec("teams", jlog::Level::Info, "published").Str("fnv", g_vm.rep.fnv16).Hex("digest", solverDigest);
    if (g_sink) g_sink(g_vm.rep.fnv16);
}

Report Applied() { return g_vm.live ? g_vm.rep : Report{}; }
void SetPublishSink(PublishFn fn) { g_sink = fn; }
bool RecordingFeature() { return g_vm.live && g_vm.p.hasTeams; }
bool RecordingFeature32() { return g_vm.live && g_vm.p.slots == 32; }
bool RecordingFeature8() { return g_vm.live && g_vm.p.n > kEngineTeams; }

Roster CurrentRoster() { return g_vm.live ? g_vm.roster : Roster{}; }

std::string RosterJson() {
    const Roster& r = g_vm.roster;
    if (!g_vm.live || !r.has) return "";
    jsonmini::Arr teams;
    for (int i = 0; i < r.n; ++i) {
        const RosterSlot& x = r.slots[i];
        jsonmini::Obj o;
        // A human's name is left out: the engine's text need not be UTF-8 (setup's own "teams" converts it).
        o.Str("player", x.player).Int("worms", x.worms).Int("ally", x.alliance).Int("level", x.level);
        if (x.ai) o.Str("name", x.name).Str("persona", x.persona).Str("brain", x.brain).Int("seed", x.seed);
        teams.Raw(o.End());
    }
    jsonmini::Obj o;
    o.Str("fnv", r.fnv16).Bool("stock", r.stock).Bool("only", r.only);
    if (r.start >= 0) o.Int("start", r.start);
    return o.Raw("teams", teams.End()).End();
}

void SetReplayRosterModes(bool stock, bool only, int start) {
    g_replayStock = stock;
    g_replayOnly = only;
    g_replayStart = start;
}

bool StockRosterWaiver() { return TestKey("StockRoster") && TestingOn(); }

}  // namespace melange::teams
