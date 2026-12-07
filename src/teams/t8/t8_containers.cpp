// docs/teams8-re.md "Containers layer". The set (tools/teams8/gen_containers.py) is one of t8.cpp's Patcher sets: written
// for a mode 8 match, put back for 4 or fewer teams.
#include "teams/t8/t8_containers.h"

#include <windows.h>

#include <cstdio>
#include <iterator>

#include "core/mem.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_probe.h"
#include "tools/json_mini.h"
#include "weapons/engine.h"

namespace melange::teams::w32 {
namespace {
#include "teams/t8/containers_patches.inc"
}
}  // namespace melange::teams::w32

namespace melange::teams::t8 {
namespace {
uint32_t Rd32(uintptr_t a) {
    uint32_t v = 0;
    mem::SafeRead(a, &v, sizeof v);
    return v;
}
}  // namespace

uintptr_t CustomWeaponBlock(uintptr_t gameInit, int team) {
    static constexpr uintptr_t kBlock[kVanillaTeams] = {0x84, 0xec, 0x144, 0xcc};   // #1077's switch order (0x5c8650, 0x600fb8, 0x598144)
    if (!gameInit || team < 0 || team >= kMaxTeams) return 0;
    const auto at = [&](int slot) {
        const uintptr_t b = Rd32(gameInit + kBlock[slot]);
        return b && Rd32(b + 0x14) ? b : 0;
    };
    if (team < kVanillaTeams) return at(team);
    for (int slot = team - kVanillaTeams; slot >= 0; --slot)
        if (const uintptr_t b = at(slot)) return b;
    return 0;
}

namespace containers {
namespace {
// 0..3: the game's own literals (0x858714 ...), so a vanilla team passes the same pointer as in #1077.
const char* g_names[kMaxTeams] = {
    reinterpret_cast<const char*>(0x858714), reinterpret_cast<const char*>(0x8586fc), reinterpret_cast<const char*>(0x8586e4),
    reinterpret_cast<const char*>(0x8586cc), "Inventory4.WeaponDelays", "Inventory5.WeaponDelays",
    "Inventory6.WeaponDelays", "Inventory7.WeaponDelays"};
alignas(16) uint32_t g_delaysMem[kMaxTeams] = {};
uint32_t* g_delays = g_delaysMem;
constexpr uintptr_t kPanel = 0x96139c;   // the weapon panel singleton (c_pInstance, 0x601079)
int g_calls = 0, g_high = 0, g_none = 0;

// What #1077's switches leave in esi: the custom weapon (its name at +0x14), 0 for none.
uint32_t __cdecl CustomWeapon(uintptr_t gameInit, uint32_t team) {
    ++g_calls;
    if (team >= static_cast<uint32_t>(kVanillaTeams)) ++g_high;
    const uintptr_t b = CustomWeaponBlock(gameInit, static_cast<int>(team));
    const uint32_t w = b ? Rd32(b + 0x14) : 0;
    if (w) return w;
    ++g_none;
    return 0;
}
uint32_t(__cdecl* const g_custom)(uintptr_t, uint32_t) = &CustomWeapon;
}  // namespace

uintptr_t CustomTable() { return reinterpret_cast<uintptr_t>(&g_custom); }

w32::PatchSet Set() {
    w32::PatchSet s;
    s.name = "t8_containers";
    s.checks = w32::kT8ContainersChecks;
    s.nChecks = std::size(w32::kT8ContainersChecks);
    s.puts = w32::kT8ContainersPuts;
    s.nPuts = w32::kT8ContainersNumPuts;
    s.caves = w32::kT8ContainersCaves;
    s.nCaves = w32::kT8ContainersNumCaves;
    s.bounds = w32::kT8ContainersBounds;
    s.nBounds = w32::kT8ContainersNumBounds;
    s.relocs = w32::kT8ContainersRelocs;
    s.nRelocs = w32::kT8ContainersNumRelocs;
    // containers_patches.inc tables: 0 = names, 1 = delays, 2 = custom
    g_delays = static_cast<uint32_t*>(probe::Table("WeaponDelays handles", g_delaysMem, sizeof g_delaysMem));
    s.tables = {reinterpret_cast<uintptr_t>(probe::Table("WeaponDelays names", g_names, sizeof g_names)), reinterpret_cast<uintptr_t>(g_delays),
                reinterpret_cast<uintptr_t>(&g_custom)};
    return s;
}

bool Refresh(bool (*resolve)(const char*, uint32_t*), void (*release)(uint32_t), std::string* why) {
    Release(release);
    for (int i = 0; i < kMaxTeams; ++i) {
        char n[40];
        snprintf(n, sizeof n, "Inventory%d.WeaponDelays", i);
        if (!resolve(n, &g_delays[i]) || !g_delays[i]) {
            *why = std::string(n) + " has no handle";
            return false;
        }
    }
    return true;
}

void Release(void (*release)(uint32_t)) {
    for (int i = 0; i < kMaxTeams; ++i) {
        const uint32_t v = g_delays[i];
        g_delays[i] = 0;
        if (v) release(v);
    }
}

int CountHandles() {
    int n = 0;
    for (int i = 0; i < kMaxTeams; ++i) n += g_delays[i] ? 1 : 0;
    return n;
}

namespace {
// WeaponDelays::Get (0x65a288): the turns an item is still greyed for that team.
int Delay(int team, int item) {
    char n[40];
    snprintf(n, sizeof n, "Inventory%d.WeaponDelays", team);
    const uintptr_t c = weapons::engine::Lookup(n);
    if (!c) return -1;
    __try {
        return reinterpret_cast<uint8_t(__thiscall*)(uintptr_t, int)>(0x65a288)(c, item);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
}  // namespace

std::string Json() {
    const auto list = [](auto get, int n) {
        std::string s = "[";
        for (int i = 0; i < n; ++i) {
            char b[16];
            snprintf(b, sizeof b, "%s\"%08x\"", i ? "," : "", static_cast<unsigned>(get(i)));
            s += b;
        }
        return s + "]";
    };
    const auto ints = [](int item) {
        std::string s = "[";
        for (int i = 0; i < kMaxTeams; ++i) s += (i ? "," : "") + std::to_string(Delay(i, item));
        return s + "]";
    };
    const uintptr_t gameInit = weapons::engine::Lookup("GM.GameInitData");
    const uintptr_t panel = Rd32(kPanel);
    bool same = panel != 0;
    for (int i = 0; i < kVanillaTeams; ++i) same = same && Rd32(panel + 0x28 + 4 * i) == g_delays[i];
    jsonmini::Obj o;
    o.Raw("handles", list([](int i) { return g_delays[i]; }, kMaxTeams))
        .Raw("panel", list([&](int i) { return panel ? Rd32(panel + 0x28 + 4 * i) : 0u; }, kVanillaTeams))
        .Bool("panelSame", same).Raw("girder", ints(0x22)).Raw("bubble", ints(0x2a))
        .Raw("custom", list([&](int i) {
                 const uintptr_t b = CustomWeaponBlock(gameInit, i);
                 return b ? Rd32(b + 0x14) : 0u;
             }, kMaxTeams))
        .Int("customCalls", g_calls).Int("customHigh", g_high).Int("customNone", g_none);
    return o.End();
}

}  // namespace containers
}  // namespace melange::teams::t8
