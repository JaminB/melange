#include "teams/t8/t8_init.h"

#include <cstring>
#include <iterator>
#include <memory>

#include "teams/t8/t8.h"
#include "teams/t8/t8_containers.h"
#include "teams/t8/t8_probe.h"
#include "weapons/engine.h"

namespace melange::teams::w32 {
namespace {
#include "teams/t8/init_patches.inc"
}
}  // namespace melange::teams::w32

namespace melange::teams::t8::start {
namespace {
constexpr int kHigh = kMaxTeams - kVanillaTeams;
uint8_t g_sentryMem[kMaxTeams] = {};
uint8_t* g_sentry = g_sentryMem;

struct Team {
    std::unique_ptr<weapons::engine::XStr> name, player;   // what the accessors hand out: the game copies (and references) them
    int32_t alliance = 0, worms = 0;
};
Team* g_teams = new Team[kHigh];   // never freed: an XStr's release needs the game's heap, which is gone at exit

const Team* At(uint32_t team) {
    return team >= static_cast<uint32_t>(kVanillaTeams) && team < static_cast<uint32_t>(kMaxTeams) ? &g_teams[team - kVanillaTeams] : nullptr;
}
uint32_t Text(const std::unique_ptr<weapons::engine::XStr>* s) {
    static auto* none = new weapons::engine::XStr("");
    return static_cast<uint32_t>(s && *s ? (*s)->p : none->p);
}
uint32_t __cdecl Name(uint32_t team) { return Text(At(team) ? &At(team)->name : nullptr); }
uint32_t __cdecl Player(uint32_t team) { return Text(At(team) ? &At(team)->player : nullptr); }
uint32_t __cdecl Alliance(uint32_t team) { return At(team) ? static_cast<uint32_t>(At(team)->alliance) : 0; }
uint32_t __cdecl Handicap(uint32_t) { return 0; }
uint32_t __cdecl Worms(uint32_t team) { return At(team) ? static_cast<uint32_t>(At(team)->worms) : 0; }
uint32_t(__cdecl* const g_gid[])(uint32_t) = {&Name, &Player, &Alliance, &Handicap, &Worms};   // gen_init.py GID's order

uint32_t __cdecl Block(uintptr_t gameInit, uint32_t team) { return static_cast<uint32_t>(CustomWeaponBlock(gameInit, static_cast<int>(team))); }
uint32_t(__cdecl* const g_block)(uintptr_t, uint32_t) = &Block;
}  // namespace

w32::PatchSet Set() {
    w32::PatchSet s;
    s.name = "t8_init";
    s.checks = w32::kT8InitChecks;
    s.nChecks = std::size(w32::kT8InitChecks);
    s.puts = w32::kT8InitPuts;
    s.nPuts = w32::kT8InitNumPuts;
    s.caves = w32::kT8InitCaves;
    s.nCaves = w32::kT8InitNumCaves;
    s.bounds = w32::kT8InitBounds;
    s.nBounds = w32::kT8InitNumBounds;
    s.relocs = w32::kT8InitRelocs;
    s.nRelocs = w32::kT8InitNumRelocs;
    g_sentry = static_cast<uint8_t*>(probe::Table("sentry flags", g_sentryMem, sizeof g_sentryMem));
    // init_patches.inc tables: 0 = custom, 1 = block, 2 = gid, 3 = sentry
    s.tables = {containers::CustomTable(), reinterpret_cast<uintptr_t>(&g_block), reinterpret_cast<uintptr_t>(g_gid),
                reinterpret_cast<uintptr_t>(g_sentry)};
    return s;
}

void Begin() {
    std::memset(g_sentry, 0, sizeof g_sentryMem);
    for (int i = 0; i < kHigh; ++i) g_teams[i] = Team{};
}

void SetTeams(const TeamBlock* blocks, int n) {
    for (int i = 0; i < kHigh; ++i) {
        g_teams[i] = Team{};
        if (i >= n) continue;
        const TeamBlock& b = blocks[i];
        g_teams[i].name = std::make_unique<weapons::engine::XStr>(b.str[kIsName].c_str());
        g_teams[i].player = std::make_unique<weapons::engine::XStr>(b.str[kIsPlayer].c_str());
        g_teams[i].alliance = b.num[kInAlly];
        g_teams[i].worms = b.num[kInWorms];
    }
}

bool SetPlayer(int team, const char* key) {
    if (!At(static_cast<uint32_t>(team)) || !key) return false;
    Team& t = g_teams[team - kVanillaTeams];
    if (!t.player) return false;
    auto s = std::make_unique<weapons::engine::XStr>(key);
    if (!s->p) return false;
    t.player = std::move(s);   // the game's own references keep the old text alive
    return true;
}

}  // namespace melange::teams::t8::start
