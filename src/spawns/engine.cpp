// Safe spawns: the game side of the solver (see spawns.h). The Backend reads only simulation state, by the readers the
// lw-spike proved (docs/teams-re.md): Q4 the container write (simworms::Backend::Write), Q5 the knot list and the
// mine/drum logic entities, Q6 the AI walkable grid, Q7 the land sweep from the sim (gamestate::LandRaySim).
#include "spawns/spawns.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/log.h"
#include "lua/engine50.h"
#include "lua/sim/sim_worms.h"
#include "melange/gamestate.h"
#include "melange/jlog.h"
#include "melange/sim.h"
#include "rules/apply.h"
#include "spawns/solver.h"
#include "teams/apply.h"

namespace melange::spawns {
namespace {
namespace l5 = melange::lua50;
namespace gs = melange::gamestate;
namespace sw = melange::simworms;

// ------------------------------------------------------------------------------------------------ guarded reads
bool Copy(uintptr_t a, void* out, size_t n) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(a), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
template <class T>
T Rd(uintptr_t a) {
    T v{};
    if (!Copy(a, &v, sizeof v)) return T{};
    return v;
}
void RdStr(uintptr_t p, char* out, size_t n) {
    size_t i = 0;
    for (; p && i + 1 < n; ++i) {
        char c = 0;
        if (!Copy(p + i, &c, 1) || !c) break;
        out[i] = c;
    }
    out[i] = 0;
}

bool VarFloat(const char* name, float* out) {
    gs::Var v;
    if (!gs::Var1(name, &v)) return false;
    if (v.type != gs::VarType::Float && v.type != gs::VarType::Int && v.type != gs::VarType::Uint) return false;
    char* end = nullptr;
    const float f = std::strtof(v.value, &end);
    if (end == v.value || !std::isfinite(f)) return false;
    *out = f;
    return true;
}

// ------------------------------------------------------------------------------------------------ the backend
constexpr uintptr_t kFrames = 0x955740;          // land frames [b, e): +4..+8 detail pointers; detail +0x3c name, +8 pos
constexpr uintptr_t kAiService = 0x959a5c;       // AISceneGraphService*: grids +0x60..+0x64, cell +0x6c, origin +0x78/+0x80
constexpr uintptr_t kTeamHandles = 0x95b528, kTeamVt = 0x874e40;
constexpr uintptr_t kBoxCentre = 0x955788, kBoxHalf = 0x955800;   // 10 vec3 each, by the team container's byte +0x6c

class GameBackend final : public Backend {
public:
    Ray Sweep(const V3& a, const V3& b, float* t) override {
        gs::LandHit h{};
        const gs::LandRayResult r = gs::LandRaySim({a.x, a.y, a.z}, {b.x, b.y, b.z}, &h);
        if (r == gs::LandRayResult::Hit) {
            *t = h.t;
            return Ray::Hit;
        }
        return r == gs::LandRayResult::Miss ? Ray::Miss : Ray::Fail;
    }

    bool GetWorld(World* out) override {
        float land[6] = {};
        sw::Backend* b = sw::GetBackend();
        if (!b || !b->Land(land)) return false;
        out->min = {land[0], land[1], land[2]};
        out->max = {land[3], land[4], land[5]};
        if (!VarFloat("Water.Level", &out->water)) out->water = 0.f;
        if (!VarFloat("Land.MaxHeight", &out->top)) out->top = out->max.y;
        land_ = *out;
        return true;
    }

    // The slots this match walks (sw::Slots(): 16, or 32 in a 32-worm match); the rest stay inactive.
    void Worms(WormIn out[kMaxWorms]) override {
        sw::Backend* b = sw::GetBackend();
        int perTeam[8] = {};
        const int slots = sw::Slots();
        for (int s = 0; s < kMaxWorms; ++s) {
            out[s] = WormIn{};
            sw::WormInfo w{};
            if (s >= slots || !b || !b->Read(s, &w) || !w.active) continue;
            out[s].active = true;
            out[s].team = w.team;
            // PositionInTeam is filled in by the engine later; until then, the worm's place in its team by slot
            const int ord = w.team < 8 ? ++perTeam[w.team] : 0;
            out[s].posInTeam = w.posInTeam ? w.posInTeam : ord;
            out[s].state = w.state;
            out[s].pos = {w.pos[0], w.pos[1], w.pos[2]};
        }
    }

    // The AI's walkable grid (Q6): every free cell (occupancy 0), grid by grid, layer 0 then 1, row by row.
    void GridCells(std::vector<V3>* out) override {
        out->clear();
        const uintptr_t s = Rd<uintptr_t>(kAiService);
        if (!s) return;
        const uintptr_t gb = Rd<uintptr_t>(s + 0x60), ge = Rd<uintptr_t>(s + 0x64);
        if (!gb || ge < gb || (ge - gb) / 4 > 256) return;
        const float cell = Rd<float>(s + 0x6c), ox = Rd<float>(s + 0x78), oz = Rd<float>(s + 0x80), dy = Rd<float>(s + 0x70);
        if (!std::isfinite(cell) || !(cell > 0.f) || !std::isfinite(ox) || !std::isfinite(oz)) return;
        std::vector<uint8_t> occ;
        std::vector<float> ha, hb;
        for (uintptr_t gp = gb; gp < ge; gp += 4) {
            const uintptr_t g = Rd<uintptr_t>(gp);
            if (!g) continue;
            const int16_t x0 = Rd<int16_t>(g + 0x18), z0 = Rd<int16_t>(g + 0x1a), x1 = Rd<int16_t>(g + 0x1c), z1 = Rd<int16_t>(g + 0x1e);
            if (x1 <= x0 || z1 <= z0) continue;
            for (int L = 0; L < 2; ++L) {
                const uintptr_t ob = Rd<uintptr_t>(g + 0x2c + 0x18 * L), oe = Rd<uintptr_t>(g + 0x30 + 0x18 * L);
                const uintptr_t pa = Rd<uintptr_t>(g + 0x5c + 0x18 * L), pae = Rd<uintptr_t>(g + 0x60 + 0x18 * L);
                const uintptr_t pb = Rd<uintptr_t>(g + 0x8c + 0x18 * L), pbe = Rd<uintptr_t>(g + 0x90 + 0x18 * L);
                if (!ob || oe <= ob || oe - ob > (1u << 22)) continue;
                const size_t nOcc = oe - ob;
                const size_t nA = pa && pae > pa && (pae - pa) / 4 < (1u << 22) ? (pae - pa) / 4 : 0;
                const size_t nB = pb && pbe > pb && (pbe - pb) / 4 < (1u << 22) ? (pbe - pb) / 4 : 0;
                occ.resize(nOcc);
                ha.resize(nA);
                hb.resize(nB);
                if (!Copy(ob, occ.data(), nOcc)) continue;
                const bool heights = nA && nB && Copy(pa, ha.data(), nA * 4) && Copy(pb, hb.data(), nB * 4);
                for (int z = z0; z < z1; ++z)
                    for (int x = x0; x < x1; ++x) {
                        const size_t i = static_cast<size_t>((z - z0) * (x1 - x0) - x0 + x);
                        if (i >= nOcc || occ[i] != 0) continue;
                        const float y = heights && i < nA && i < nB ? (ha[i] + hb[i]) * 0.5f : dy;
                        if (!std::isfinite(y)) continue;
                        out->push_back({static_cast<float>(x) * cell + ox, y, static_cast<float>(z) * cell + oz});
                    }
            }
        }
    }

    // The level's WORM<n> knots (Q5), by number.
    void Knots(std::vector<Knot>* out) override {
        out->clear();
        const uintptr_t b = Rd<uintptr_t>(kFrames), e = Rd<uintptr_t>(kFrames + 4);
        if (!b || e < b || (e - b) / 4 > 4096) return;
        for (uintptr_t f = b; f < e; f += 4) {
            const uintptr_t fr = Rd<uintptr_t>(f);
            if (!fr) continue;
            const uintptr_t db = Rd<uintptr_t>(fr + 4), de = Rd<uintptr_t>(fr + 8);
            if (!db || de < db || (de - db) / 4 > 65536) continue;
            for (uintptr_t p = db; p < de; p += 4) {
                const uintptr_t d = Rd<uintptr_t>(p);
                if (!d) continue;
                char name[32];
                RdStr(Rd<uintptr_t>(d + 0x3c), name, sizeof name);
                if (std::strncmp(name, "WORM", 4) != 0 || !name[4]) continue;
                bool digits = true;
                for (const char* c = name + 4; *c; ++c) digits = digits && *c >= '0' && *c <= '9';
                if (!digits) continue;
                const V3 pos{Rd<float>(d + 8), Rd<float>(d + 0xc), Rd<float>(d + 0x10)};
                if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) continue;
                bool dup = false;
                for (const Knot& k : *out) dup = dup || k.name == name;
                if (!dup) out->push_back({name, pos});
            }
        }
        std::stable_sort(out->begin(), out->end(), [](const Knot& a, const Knot& c) {
            return std::atoi(a.name.c_str() + 4) < std::atoi(c.name.c_str() + 4);
        });
    }

    // RAND SPAWN VOLUME (research-spawns 2): the team container's byte +0x6c picks one of 10 boxes; an unset entry
    // is the whole land, which is no clip. Teams 4..7 (an 8-team match) have none: the whole map.
    bool SpawnBox(int team, Box* out) override {
        if (team < 0 || team >= kBoxTeams) return false;
        const uintptr_t h = Rd<uintptr_t>(kTeamHandles + 4 * static_cast<uintptr_t>(team));
        const uintptr_t inner = h ? Rd<uintptr_t>(h + 4) : 0;
        const uintptr_t c = inner ? Rd<uintptr_t>(inner + 0x1c) : 0;
        if (!c || Rd<uintptr_t>(c) != kTeamVt) return false;
        const uint8_t idx = Rd<uint8_t>(c + 0x6c);
        if (idx >= 10) return false;
        float cc[3] = {}, hh[3] = {};
        if (!Copy(kBoxCentre + 12u * idx, cc, sizeof cc) || !Copy(kBoxHalf + 12u * idx, hh, sizeof hh)) return false;
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(cc[i]) || !std::isfinite(hh[i])) return false;
        if (!(hh[0] > 0.f) || !(hh[2] > 0.f)) return false;
        if (cc[0] - hh[0] <= land_.min.x + 1.f && cc[0] + hh[0] >= land_.max.x - 1.f && cc[2] - hh[2] <= land_.min.z + 1.f &&
            cc[2] + hh[2] >= land_.max.z - 1.f)
            return false;
        out->c = {cc[0], cc[1], cc[2]};
        out->h = {hh[0], hh[1], hh[2]};
        return true;
    }

    // Mines (ParabolicPayloadLogicEntity, kind Projectile), oil drums (kind Barrel) and sentries (Q5, Q11).
    bool Hazards(std::vector<V3>* out) override {
        out->clear();
        if (!gs::Available()) return false;
        static gs::Entity ents[512];
        const int n = std::min(gs::EntitiesSim(ents, 512), 512);
        for (int i = 0; i < n; ++i) {
            const gs::Entity& e = ents[i];
            if (!e.hasPos || e.kind == gs::EntityKind::Worm) continue;
            const bool hz = e.kind == gs::EntityKind::Barrel || std::strstr(e.type, "ParabolicPayload") != nullptr ||
                            std::strstr(e.type, "Mine") != nullptr || std::strstr(e.type, "Sentry") != nullptr;
            if (hz) out->push_back({e.pos.x, e.pos.y, e.pos.z});
        }
        return true;
    }

    bool Place(int slot, const V3& feet) override {
        sw::Backend* b = sw::GetBackend();
        const float pos[3] = {feet.x, feet.y, feet.z}, zero[3] = {0.f, 0.f, 0.f};
        return b && b->Write(slot, pos, zero, 0, 0);
    }

private:
    World land_{};
};

// ------------------------------------------------------------------------------------------------ the match
GameBackend g_backend;
struct Match {
    bool live = false;
    uint32_t vm = 0;
    std::unique_ptr<Solver> s;
    bool pass1 = false, after = false, ended = false;
    int tickHook = 0;
    double ms = 0;
    uint32_t skip = 0;
    bool ttrKnown = false;
    float ttr = 0;
    size_t movesLogged = 0;
};
Match g_m;
std::string g_last;            // the last report (kept after the VM closed)
uint32_t g_debugSkip = 0;
bool g_installed = false;

double NowMs() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

void LogMoves() {
    const Report& r = g_m.s->Result();
    for (; g_m.movesLogged < r.moves.size(); ++g_m.movesLogged) {
        const Move& m = r.moves[g_m.movesLogged];
        const char* pass = m.pass == 1 ? "pass 1" : m.pass == 2 ? "pass 1b" : "watchdog";
        if (m.level == Level::L6) {
            LOG_WARN("[spawns] %s: slot %d UNSOLVED (%s): kept at (%.1f, %.1f, %.1f)", pass, m.slot,
                     m.pass == 3 ? "no candidate left" : CodesText(m.why).c_str(), m.from.x, m.from.y, m.from.z);
            jlog::Rec("spawns", jlog::Level::Warn, "unsolved").Str("pass", pass).Int("slot", m.slot).Uint("tick", m.tick)
                .Uint("why", m.why);
            continue;
        }
        LOG_INFO("[spawns] %s: slot %d moved (%s) from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f) by %s%s", pass, m.slot,
                 m.pass == 3 ? (m.why & 1 ? "drowning" : m.why & 2 ? "under water" : m.why & 4 ? "fell" : "hung") : CodesText(m.why).c_str(), m.from.x,
                 m.from.y, m.from.z, m.to.x, m.to.y, m.to.z, LevelName(m.level),
                 m.pass == 3 ? (" at tick " + std::to_string(m.tick)).c_str() : "");
        const float from[3] = {m.from.x, m.from.y, m.from.z}, to[3] = {m.to.x, m.to.y, m.to.z};
        jlog::Rec("spawns", jlog::Level::Info, "move").Str("pass", pass).Int("slot", m.slot).Uint("tick", m.tick)
            .Vec3("from", from).Vec3("to", to).Str("level", LevelName(m.level)).Uint("why", m.why);
    }
}

void Publish(const char* when) {
    const Report& r = g_m.s->Result();
    g_last = spawns::ReportJson(r, g_m.ms);
    LOG_INFO("[spawns] report (%s): %d worms: %d kept, %d moved, %d unsolved; %u sweeps (%u in pass 1, %u for L4), %.1f ms; "
             "digest %016llx, watchdog %016llx (%u ticks, %s)",
             when, r.active, r.kept, r.moved, r.unsolved, r.sweeps, r.sweepsPass1, r.l4Sweeps, g_m.ms,
             static_cast<unsigned long long>(r.digest), static_cast<unsigned long long>(r.watchDigest), r.watchTicks,
             r.watchEnd.empty() ? "running" : r.watchEnd.c_str());
    jlog::Rec("spawns", r.unsolved ? jlog::Level::Warn : jlog::Level::Info, "report").Str("when", when).Raw("report", g_last);
}

void OnTick(uint32_t tick, void*);

void EndWatch(const char* why) {
    if (g_m.ended || !g_m.s) return;
    g_m.ended = true;
    if (g_m.tickHook) sim::RemoveTickHook(g_m.tickHook);
    g_m.tickHook = 0;
    LogMoves();
    Publish(why);
}

void RunPass1(int at) {
    if (g_m.pass1) return;
    g_m.pass1 = true;
    const std::shared_ptr<const rules::MatchRules> a = rules::Applied();
    const uint32_t seed = Seed(l5::LogicSeed(), a ? a->hash16 : std::string());
    g_m.skip = g_debugSkip;
    g_debugSkip = 0;
    // 0.20 (w32): the slots and the counted budget follow the match's slot count (8000 at 16, exactly as 0.19).
    const Params params = ParamsFor(sw::Slots());
    g_m.s = std::make_unique<Solver>(&g_backend, params, seed);
    const double t0 = NowMs();
    g_m.s->Pass1(at, g_m.skip);
    g_m.ms += NowMs() - t0;
    const Report& r = g_m.s->Result();
    LOG_INFO("[spawns] pass 1 (%s; seed %08x%s): %d worms, %d kept, %d moved, %d unsolved; %u grid cells, %u WORM knots%s; "
             "%u sweeps of %u (%d slots), %.1f ms",
             at == 1 ? "inside lib_SetupMinesAndOildrums" : "at HkInit's post-call", seed,
             g_m.skip ? (", skipping slots mask " + std::to_string(g_m.skip)).c_str() : "", r.active, r.kept, r.moved, r.unsolved,
             r.gridCells, r.knots, r.box ? ", a spawn box" : "", r.sweeps, params.budget, params.slots, g_m.ms);
    LogMoves();
}

void OnBeforeMines(l5::State*, void*) {
    if (!teams::SpawnsArmed() || !g_m.live) return;
    RunPass1(1);
}

void OnAfterInitialise(l5::State*, void*) {
    if (!teams::SpawnsArmed() || !g_m.live || g_m.after) return;
    g_m.after = true;
    if (!g_m.pass1) {
        LOG_INFO("[spawns] this mode never called lib_SetupMinesAndOildrums: pass 1 runs at HkInit's post-call");
        RunPass1(2);
    }
    const double t0 = NowMs();
    g_m.s->Pass1b(g_m.skip);
    g_m.ms += NowMs() - t0;
    LogMoves();
    teams::PublishApplied(g_m.s->Result().digest);
    Publish("passes 1 and 1b");
    g_m.tickHook = sim::AddTickHook(&OnTick, nullptr, 5);   // before the other core hooks
    if (!g_m.tickHook) EndWatch("no tick hook");
}

void OnTick(uint32_t tick, void*) {
    if (!g_m.live || !g_m.s || g_m.ended) return;
    // The first turn's play phase: its turn clock starts running (sim state, the same on every machine).
    bool play = false;
    gs::Var v;
    if (gs::Var1("TurnTimeRemaining", &v)) {
        const float now = static_cast<float>(std::atof(v.value));
        if (g_m.ttrKnown && now < g_m.ttr) play = true;
        g_m.ttr = now;
        g_m.ttrKnown = true;
    }
    const double t0 = NowMs();
    const bool more = g_m.s->Watch(tick, play);
    g_m.ms += NowMs() - t0;
    LogMoves();
    if (!more) EndWatch(g_m.s->Result().watchEnd == "play" ? "the first turn's play phase" : "the watchdog's tick cap");
}

void OnContext(bool created, l5::State*, void*) {
    if (created) {
        if (g_m.tickHook) sim::RemoveTickHook(g_m.tickHook);
        g_m = Match{};
        g_m.live = true;
        g_m.vm = l5::ContextSerial();
        return;
    }
    if (g_m.live && g_m.s && !g_m.ended) EndWatch("the match VM closed");
    if (g_m.tickHook) sim::RemoveTickHook(g_m.tickHook);
    g_m = Match{};
}
}  // namespace

void Install() {
    if (g_installed) return;
    g_installed = true;
    if (!l5::Check() || !l5::Track()) {
        LOG_WARN("[spawns] engine Lua unavailable: safe spawns are off");
        return;
    }
    l5::OnContext(&OnContext, nullptr);
    teams::SetOnBeforeMines(&OnBeforeMines, nullptr);
    teams::SetOnAfterInitialise(&OnAfterInitialise, nullptr);
}

std::string ReportJson() { return g_last; }
uint64_t WatchDigest() { return g_m.live && g_m.s ? g_m.s->Result().watchDigest : 0; }
void SetDebugSkip(uint32_t slotMask) { g_debugSkip = slotMask; }
}  // namespace melange::spawns
