// The 8-team storage and bounds layers (Melange 0.21, tasks t8-storage and t8-bounds; docs/teams8-re.md "Storage layer"
// and "Bounds layer").
// - The set (tools/teams8/gen_storage.py, storage_patches.inc): the Rm team handle tables 0x95b528 Team.Data,
//   0x95b538 TeamPersist.Data and 0x95b588 Inventory.Team move to g_teamMem / g_persistMem / g_invteamMem u32[8]; the 8
//   accessors' bound `cmp esi,4` -> 8; the Rm init's team loop and the Rm release's team walk follow. The alliance
//   table 0x95b598 stays at 4.
// - The bounds set (tools/teams8/gen_bounds.py, bounds_patches.inc): the game's per-team loops and team-index asserts,
//   4 -> 8 (NetService's player-key loops too), in the same Patcher: both sets are written and put back together, all or nothing. One of the loops
//   (0x4f5fca) renews "Inventory%d.WeaponDelays" per team without a null check, so the boot pass also clones
//   Inventory4..7.WeaponDelays and mode 8 is refused while one is missing.
// - The WormManager set (tools/teams8/gen_wormmgr.py, wormmgr_patches.inc), the third of the Patcher: the WormManager's
//   team vectors [8], its alliance vectors at +0x24, the turn order's uTeamPending in g_pendingMem. It reuses object space
//   the w32 layer frees, so this layer needs the w32 layer. Every mode switch also moves a live WormManager (wormmgr.h).
// - The containers set (t8_containers.cpp, tools/teams8/gen_containers.py), in the same Patcher: the other users of those
//   containers and the custom weapon of teams 4..7.
// - The init set (t8_init.cpp, tools/teams8/gen_init.py), in the same Patcher: GameInitData's per-team readers for teams
//   4..7, and the 4-entry arrays that a worm of those teams writes past in every match.
// - Per match, like the w32 B layer: SetMode(8) verifies every checked range against #1077 and writes the set, when the
//   frozen document has teams.max 8 (teams/apply.cpp, before the load frame); SetMode(4) puts #1077's bytes back. A
//   match with 4 or fewer teams therefore runs on the exe's own bytes (BytesVanilla, the `teams.t8` status).
// - At boot (the first frame the game's containers are loaded) Team.Data04..07, TeamPersist.Data04..07 and
//   Inventory.Team04..07 are cloned from slot 03 (DRM AddResource, as w32 clones Worm.Data18..31) and their handles
//   resolved into slots 4..7 (DRM vtable +0x74, as the Rm init 0x50d350 does), plus one blank of each. Slots 0..3 are
//   copied from the game's tables at every switch to 8.
// - The Rm release 0x50b1f0 at shutdown (through w32's hook): in mode 8 the
//   patched walk releases and zeroes g_*[0..7], and the old tables (the same handles 0..3) are zeroed first so their
//   atexit dtors (0x8067e0, 0x806800, 0x806840: release if non-zero) do not release them a second time; in mode 4 the
//   vanilla walk releases the old tables and we release slots 4..7 ourselves.
// [Teams] Teams8=0 installs nothing: Ready() stays false and a max-8 document is acked teams8_unavailable.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>

#include "core/config.h"
#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/mem.h"
#include "melange/jlog.h"
#include "melange/testcmd.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_containers.h"
#include "teams/t8/t8_init.h"
#include "teams/t8/t8_internal.h"
#include "teams/t8/t8_probe.h"
#include "teams/t8/wormmgr.h"
#include "teams/w32/patcher.h"
#include "teams/w32/w32.h"
#include "tools/json_mini.h"
#include "weapons/engine.h"

namespace melange::teams::t8 {
namespace {
using w32::CodeMem;
using w32::Counts;
using w32::Patcher;
using w32::PatchSet;
using w32::W32Bound;
using w32::W32Cave;
using w32::W32Check;
using w32::W32Fix;
using w32::W32Put;
using w32::W32Reloc;
using w32::kW32MaxBody;
using w32::kW32MaxFix;
using w32::kW32MaxOrig;
#include "teams/t8/storage_patches.inc"
#include "teams/t8/bounds_patches.inc"
#include "teams/t8/wormmgr_patches.inc"

namespace eng = melange::weapons::engine;

// The game's tables (u32[4] each) and the release / accessors.
constexpr uintptr_t kTeamOld = kGameTeamTable, kPersistOld = 0x95b538, kInvOld = 0x95b588;
constexpr uintptr_t kAccTeam = 0x50bf60, kAccPersist = 0x50c0d0, kAccInv = 0x50c520;   // cdecl (team) -> container
constexpr uintptr_t kAlliance = 0x6c;   // TeamDataContainer: alliance (byte; 0x50cae0 maps it to the colour)

alignas(16) uint32_t g_teamMem[kMaxTeams] = {};
alignas(16) uint32_t g_persistMem[kMaxTeams] = {};
alignas(16) uint32_t g_invteamMem[kMaxTeams] = {};
alignas(8) uint8_t g_pendingMem[kMaxTeams] = {};   // the turn order 0x5b52b0's uTeamPending (set to 1 at its start)

struct Table {
    const char* fmt;    // the game's own name format (0x851cac, 0x851c80, 0x851c98)
    const char* blank;
    uintptr_t old;
    uint32_t* ours;   // g_*Mem, or the probe's copy of it
    uintptr_t accessor;
};
Table kTables[3] = {{"Team.Data%.2d", kBlankTeam, kTeamOld, g_teamMem, kAccTeam},
                          {"TeamPersist.Data%.2d", kBlankPersist, kPersistOld, g_persistMem, kAccPersist},
                          {"Inventory.Team%.2d", kBlankInventory, kInvOld, g_invteamMem, kAccInv}};

struct GameMem final : CodeMem {
    bool Read(uintptr_t a, void* out, size_t n) override { return mem::SafeRead(a, out, n); }
    bool Write(uintptr_t a, const void* d, size_t n) override { return mem::Write(a, d, n); }
    // The caves: one block for the process, filled again by every Apply (RestartExec first: nothing jumps into it then).
    uint8_t* AllocExec(size_t n) override {
        if (!exec_) exec_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, kExec, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!exec_ || n > kExec - used_) return nullptr;
        uint8_t* p = exec_ + used_;
        used_ += n;
        return p;
    }
    void RestartExec() { used_ = 0; }
    void Flush() override { FlushInstructionCache(GetCurrentProcess(), nullptr, 0); }

private:
    static constexpr size_t kExec = 0x1000;
    uint8_t* exec_ = nullptr;
    size_t used_ = 0;
};
GameMem g_mem;
Patcher g_p(&g_mem);

bool g_installed = false, g_off = false, g_ok = false, g_second = false, g_blanks = false;
std::string g_why;
int g_made = 0, g_tries = 0, g_switches = 0, g_refused = 0, g_releasedHigh = 0;
uint32_t g_vanillaFnv = 0;

template <class T>
T Rd(uintptr_t a) {
    T v{};
    mem::SafeRead(a, &v, sizeof(T));
    return v;
}

uintptr_t CallAcc(uintptr_t fn, uint32_t i) {
    __try {
        return reinterpret_cast<uintptr_t(__cdecl*)(uint32_t)>(fn)(i);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool RawResolve(uintptr_t drm, uintptr_t fn, uintptr_t* xs, uint32_t* out) {
    __try {
        reinterpret_cast<void(__stdcall*)(uintptr_t, uintptr_t*, uint32_t*)>(fn)(drm, xs, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool ResolveName(const char* name, uint32_t* out) {
    const uintptr_t drm = eng::Drm();
    const uintptr_t fn = drm ? Rd<uintptr_t>(Rd<uintptr_t>(drm) + 0x74) : 0;
    if (!fn || !eng::Lookup(name)) return false;
    eng::XStr s(name);
    return RawResolve(drm, fn, &s.p, out);
}

void ReleaseHandle(uint32_t h) {
    if (!h) return;
    __try {
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(h);
        reinterpret_cast<void(__stdcall*)(uintptr_t)>(*reinterpret_cast<const uintptr_t*>(vt + 8))(h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

int CountHigh() {
    int n = 0;
    for (const auto& t : kTables)
        for (int i = kVanillaTeams; i < kMaxTeams; ++i) n += t.ours[i] ? 1 : 0;
    return n;
}

// Slots 4..7 of one table: the container (a clone of slot 03 when missing) and its handle.
int Ensure(const Table& t, std::string* why) {
    char src[40];
    snprintf(src, sizeof src, t.fmt, 3);
    const uintptr_t base = eng::Lookup(src);
    if (!base) {
        *why += std::string(src) + " not found; ";
        return 0;
    }
    const uintptr_t drm = eng::Drm();
    const uintptr_t fn = drm ? Rd<uintptr_t>(Rd<uintptr_t>(drm) + 0x74) : 0;
    int made = 0;
    for (int i = kVanillaTeams; i < kMaxTeams; ++i) {
        char n[40];
        snprintf(n, sizeof n, t.fmt, i);
        if (!eng::Lookup(n)) {
            const int hr = eng::AddResource(n, base, 0, 0);
            if (hr != 0 || !eng::Lookup(n)) {
                *why += std::string(n) + " AddResource " + std::to_string(hr) + "; ";
                continue;
            }
            ++made;
        }
        if (t.ours[i] == 0 && fn) {
            eng::XStr s(n);
            if (!RawResolve(drm, fn, &s.p, &t.ours[i]) || !t.ours[i]) *why += std::string(n) + " no handle; ";
        }
    }
    return made;
}

// The containers the bounds row 0x4f5fca resolves by name (the game ships 0..3). True when all four exist.
constexpr char kDelaysFmt[] = "Inventory%d.WeaponDelays";   // 0x821cb0
int CountDelays() {
    int n = 0;
    for (int i = kVanillaTeams; i < kMaxTeams; ++i) {
        char name[40];
        snprintf(name, sizeof name, kDelaysFmt, i);
        n += eng::Lookup(name) ? 1 : 0;
    }
    return n;
}

bool EnsureDelays(std::string* why) {
    char src[40];
    snprintf(src, sizeof src, kDelaysFmt, 3);
    const uintptr_t base = eng::Lookup(src);
    if (!base) {
        *why += std::string(src) + " not found; ";
        return false;
    }
    for (int i = kVanillaTeams; i < kMaxTeams; ++i) {
        char name[40];
        snprintf(name, sizeof name, kDelaysFmt, i);
        if (eng::Lookup(name)) continue;
        const int hr = eng::AddResource(name, base, 0, 0);
        if (hr != 0) *why += std::string(name) + " AddResource " + std::to_string(hr) + "; ";
        else ++g_made;
    }
    return CountDelays() == kMaxTeams - kVanillaTeams;
}

// The blanks: once, at the boot pass only, so they hold slot 03's untouched defaults.
void EnsureBlanks() {
    if (g_blanks) return;
    bool all = true;
    for (const auto& t : kTables) {
        if (eng::Lookup(t.blank)) continue;
        char src[40];
        snprintf(src, sizeof src, t.fmt, 3);
        const uintptr_t base = eng::Lookup(src);
        const int hr = base ? eng::AddResource(t.blank, base, 0, 0) : -1;
        if (hr != 0 || !eng::Lookup(t.blank)) {
            all = false;
            LOG_WARN("[t8] %s not made (AddResource %d)", t.blank, hr);
        }
    }
    g_blanks = all;
}

bool SecondPass(const char* when) {
    std::string why;
    for (const auto& t : kTables) g_made += Ensure(t, &why);
    const bool delays = EnsureDelays(&why);
    const int h = CountHigh();
    const bool ok = h == 3 * (kMaxTeams - kVanillaTeams) && delays;
    if (ok || g_tries == 0 || !why.empty())
        LOG_INFO("[t8] %s: containers made %d, handles for teams 4-7: %d of 12, WeaponDelays: %d of 4%s%s", when, g_made, h, CountDelays(),
                 why.empty() ? "" : "; ", why.c_str());
    return ok;
}

void OnFrame() {
    if (!g_ok || g_second) return;
    // The Rm init 0x50d350 has run (the game's own slot 03 handle is set) and the containers are loaded.
    if (!eng::AppReady() || !Rd<uint32_t>(kTeamOld + 12) || !eng::Lookup("Team.Data03")) return;
    if (g_tries > 0 && (events::FrameCount() % 60) != 0) return;
    EnsureBlanks();
    if (SecondPass(g_tries == 0 ? "containers" : "containers (retry)")) {
        g_second = true;
        g_why.clear();
        SetPartReady(Part::Storage, true);
        SetPartReady(Part::Bounds, true);   // its set is in the same Patcher, verified at install
        SetPartReady(Part::WormManager, true);   // the same
        SetPartReady(Part::Containers, true);   // the same; the containers were made above
        SetPartReady(Part::Arrays, true);   // the same: every array row of t8sites.tsv is in one of the sets
        SetPartReady(Part::Net, true);   // the same: the player-key loops of CurrentPlayer and SurrenderPlayer are bounds rows
        SetPartReady(Part::State, true);   // gamestate, Wormsign and wum.game.teams read TeamTable()
        SetPartReady(Part::Init, g_blanks);   // the same; the set-up resets teams 4..7 from the blanks
        LOG_INFO("[t8] ready: the team tables can hold 8 teams (mode 4 until a match asks for 8); blanks %s; layer %s %s",
                 g_blanks ? "made" : "missing", LayerReady() ? "ready" : "not ready yet:", PartsJson().c_str());
        jlog::Rec("t8", jlog::Level::Info, "ready").Int("made", g_made).Int("handles", CountHigh()).Bool("blanks", g_blanks);
        return;
    }
    if (++g_tries >= 10) {
        g_second = true;
        g_why = "the containers or handles of teams 4-7 could not be made";
        LOG_ERROR("[t8] NOT ready: %s (%d of 12 handles, %d of 4 WeaponDelays): max 8 is refused (teams8_unavailable)", g_why.c_str(),
                  CountHigh(), CountDelays());
        jlog::Rec("t8", jlog::Level::Error, "not_ready").Str("why", g_why).Int("handles", CountHigh());
    }
}

uint32_t LiveFnv() { return g_p.BytesFnv(true); }
bool BackendBytesVanilla() { return g_ok && LiveFnv() == g_vanillaFnv; }

bool BackendSetMode(int teams) {
    const unsigned long mt = events::MainThreadId();
    if (mt && GetCurrentThreadId() != mt) {
        ++g_refused;
        LOG_ERROR("[t8] mode %d refused: called off the main thread (tid %lu)", teams, GetCurrentThreadId());
        return false;
    }
    if (!g_ok) {
        if (teams == kVanillaTeams) return true;
        ++g_refused;
        return false;
    }
    const int was = g_p.Applied() ? kMaxTeams : kVanillaTeams;
    int managers = 0;
    if (teams == kMaxTeams) {
        if ((CountHigh() != 3 * (kMaxTeams - kVanillaTeams) || CountDelays() != kMaxTeams - kVanillaTeams) &&
            !SecondPass("containers (mode 8)")) {
            ++g_refused;
            LOG_ERROR("[t8] mode 8 refused: teams 4-7 have %d of 12 handles, %d of 4 WeaponDelays", CountHigh(), CountDelays());
            return false;
        }
        if (!g_p.Applied()) {
            // Slots 0..3: the game's own handles (the Rm init ran at boot), the same objects in both tables.
            for (const auto& t : kTables)
                for (int i = 0; i < kVanillaTeams; ++i) t.ours[i] = Rd<uint32_t>(t.old + 4 * i);
            std::string why;
            g_mem.RestartExec();
            if (!containers::Refresh(&ResolveName, &ReleaseHandle, &why) || !g_p.Apply(&why)) {
                ++g_refused;
                LOG_ERROR("[t8] mode 8 refused: %s", why.c_str());
                jlog::Rec("t8", jlog::Level::Error, "mode_refused").Int("teams", 8).Str("why", why);
                return false;
            }
            managers = wormmgr::Move(true);
            start::Begin();
            probe::Arm();
        }
    } else if (g_p.Applied()) {
        probe::Disarm();
        g_p.Rollback();
        managers = wormmgr::Move(false);
    }
    if (was != teams) {
        ++g_switches;
        const uint32_t live = LiveFnv();
        const Counts c = g_p.Count();
        LOG_INFO("[t8] mode %d -> %d (%zu puts, %zu relocations, %zu caves, %d live WormManager moved); checked bytes fnv %08x, #1077's %08x: %s", was, teams,
                 c.s, c.r, c.caves, managers, static_cast<unsigned>(live),
                 static_cast<unsigned>(g_vanillaFnv), live == g_vanillaFnv ? "#1077's bytes" : "the 8-team sets");
        jlog::Rec("t8", jlog::Level::Info, "mode").Int("from", was).Int("to", teams).Hex("bytesFnv", live).Bool("vanilla", live == g_vanillaFnv);
    }
    return true;
}

// Before the Rm release's own walks (w32's hook).
void BeforeRelease() {
    containers::Release(&ReleaseHandle);
    if (g_p.Applied()) {
        // The patched walk releases g_*[0..7]; the old tables hold the same handles 0..3: zero them so their atexit
        // dtors (release if non-zero) find nothing.
        const uint32_t z[kVanillaTeams] = {};
        for (const auto& t : kTables) mem::Write(t.old, z, sizeof z);
        LOG_INFO("[t8] Rm release in mode 8: the patched walk releases teams 0-7");
        return;
    }
    // Vanilla walk: the old tables. Slots 0..3 of ours are copies (never released here); 4..7 are ours alone.
    int n = 0;
    for (const auto& t : kTables) {
        for (int i = 0; i < kVanillaTeams; ++i) t.ours[i] = 0;
        for (int i = kVanillaTeams; i < kMaxTeams; ++i) {
            const uint32_t h = t.ours[i];
            t.ours[i] = 0;
            if (h) {
                ReleaseHandle(h);
                ++n;
            }
        }
    }
    g_releasedHigh = n;
}

std::string Hex8(uint32_t v) {
    char b[12];
    snprintf(b, sizeof b, "%08x", static_cast<unsigned>(v));
    return b;
}

// The containers of teams 0..7: by name (Lookup), the handle each table holds, and in mode 8 (or for 0..3) what the
// game's own accessor returns for that index.
std::string ContainersJson() {
    std::string out = "[";
    int found = 0, viaAcc = 0;
    for (int i = 0; i < kMaxTeams; ++i) {
        jsonmini::Obj o;
        o.Int("team", i);
        std::string names = "[", handles = "[", acc = "[";
        bool sameAll = true;
        for (size_t k = 0; k < std::size(kTables); ++k) {
            const auto& t = kTables[k];
            char n[40];
            snprintf(n, sizeof n, t.fmt, i);
            const uintptr_t byName = eng::Lookup(n);
            found += byName ? 1 : 0;
            const uint32_t h = i < kVanillaTeams && !g_p.Applied() ? Rd<uint32_t>(t.old + 4 * i) : t.ours[i];
            // The accessor only for an index the current tables hold (mode 4 would read past the old table).
            const uintptr_t a = i < Mode() ? CallAcc(t.accessor, static_cast<uint32_t>(i)) : 0;
            viaAcc += a ? 1 : 0;
            sameAll = sameAll && (i >= Mode() || (a && a == byName));
            names += std::string(k ? "," : "") + "\"" + n + (byName ? "" : " (missing)") + "\"";
            handles += std::string(k ? "," : "") + "\"" + Hex8(h) + "\"";
            acc += std::string(k ? "," : "") + "\"" + Hex8(static_cast<uint32_t>(a)) + "\"";
        }
        o.Raw("names", names + "]").Raw("handles", handles + "]").Raw("accessor", acc + "]").Bool("accessorIsByName", sameAll);
        const uintptr_t td = eng::Lookup((std::string("Team.Data0") + static_cast<char>('0' + i)).c_str());
        o.Int("alliance", td ? Rd<uint8_t>(td + kAlliance) : -1);
        if (td) o.Str("class", eng::ClassName(eng::ClassOf(td)));
        out += (i ? "," : "") + o.End();
    }
    return out + "]";
}

std::string StatusJson() {
    const Counts c = g_p.Count();
    jsonmini::Obj sites;
    sites.Int("s", static_cast<long long>(c.s)).Int("r", static_cast<long long>(c.r)).Int("checks", static_cast<long long>(c.checks));
    const uint32_t live = g_ok ? LiveFnv() : 0;
    int teamContainers = 0;
    for (int i = 0; i < kMaxTeams; ++i) {
        char n[40];
        snprintf(n, sizeof n, "Team.Data%.2d", i);
        teamContainers += eng::Lookup(n) ? 1 : 0;
    }
    jsonmini::Obj o;
    o.Bool("ready", Ready()).Int("mode", Mode()).Bool("installed", g_ok).Bool("applied", g_p.Applied()).Bool("off", g_off).Str("why", g_why)
        .Raw("sites", sites.End()).Str("fnv", Hex8(g_p.Fnv())).Str("bytesFnv", Hex8(live)).Str("vanillaFnv", Hex8(g_vanillaFnv))
        .Bool("bytesVanilla", g_ok && live == g_vanillaFnv).Int("teamContainers", teamContainers).Int("handlesHigh", CountHigh()).Int("delaysHigh", CountDelays())
        .Int("delayHandles", containers::CountHandles())
        .Bool("blanks", g_blanks).Int("made", g_made).Int("switches", g_switches).Int("refused", g_refused)
        .Bool("layerReady", LayerReady()).Raw("parts", PartsJson());
    return o.End();
}

// `teams.t8` logs `[t8] status {...}`; `teams.t8 dump` also logs `[t8] containers [...]` (one entry per team 0..7),
// `[t8] wormmgr [...]` and `[t8] weaponDelays {...}`.
bool VerbStatus(std::string_view args, void*) {
    LOG_INFO("[t8] status %s", StatusJson().c_str());
    if (args.find("dump") != std::string_view::npos) {
        LOG_INFO("[t8] containers %s", ContainersJson().c_str());
        LOG_INFO("[t8] wormmgr %s", wormmgr::Json(g_p.Applied()).c_str());
        LOG_INFO("[t8] weaponDelays %s", containers::Json().c_str());
    }
    return true;
}

void Refuse(const std::string& why) {
    g_why = why;
    LOG_ERROR("[t8] NOT installed: %s; max 8 is refused here (teams8_unavailable)", why.c_str());
    jlog::Rec("t8", jlog::Level::Error, "not_installed").Str("why", why);
}
}  // namespace

bool SceneLive() { return wormmgr::LiveCount() > 0; }

void Install() {
    if (g_installed) return;
    g_installed = true;
    testcmd::Register("teams.t8", &VerbStatus);
    config::EnsureKey("Teams", "Teams8", "1");
    if (!config::GetBool("Teams", "Teams8", true)) {
        g_off = true;
        g_why = "off ([Teams] Teams8=0)";
        LOG_INFO("[t8] off ([Teams] Teams8=0): nothing installed; a max-8 document is acked teams8_unavailable");
        return;
    }
    if (!game::IsKnownBuild()) {
        Refuse("not build #1077");
        return;
    }
    if (!w32::ReleaseHooked()) {   // also: the WormManager set uses the object space that the w32 layer's grown array frees
        Refuse("it needs the 32-worm layer, which is not installed ([Teams] Worms32)");
        return;
    }
    PatchSet s;
    s.name = "t8_storage";
    s.checks = kT8StorageChecks;
    s.nChecks = std::size(kT8StorageChecks);
    s.puts = kT8StoragePuts;
    s.nPuts = kT8StorageNumPuts;
    s.caves = kT8StorageCaves;
    s.nCaves = kT8StorageNumCaves;
    s.bounds = kT8StorageBounds;
    s.nBounds = kT8StorageNumBounds;
    s.relocs = kT8StorageRelocs;
    s.nRelocs = kT8StorageNumRelocs;
    // storage_patches.inc tables: 0 = team, 1 = persist, 2 = invteam
    for (Table& t : kTables) {
        t.ours = static_cast<uint32_t*>(probe::Table(t.blank, t.ours, kMaxTeams * sizeof(uint32_t)));
        s.tables.push_back(reinterpret_cast<uintptr_t>(t.ours));
    }
    g_p.Add(std::move(s));
    PatchSet b;
    b.name = "t8_bounds";
    b.checks = kT8BoundsChecks;
    b.nChecks = std::size(kT8BoundsChecks);
    b.puts = kT8BoundsPuts;
    b.nPuts = kT8BoundsNumPuts;
    b.caves = kT8BoundsCaves;
    b.nCaves = kT8BoundsNumCaves;
    b.bounds = kT8BoundsBounds;
    b.nBounds = kT8BoundsNumBounds;
    b.relocs = kT8BoundsRelocs;
    b.nRelocs = kT8BoundsNumRelocs;
    g_p.Add(std::move(b));
    PatchSet m;
    m.name = "t8_wormmgr";
    m.checks = kT8WormMgrChecks;
    m.nChecks = std::size(kT8WormMgrChecks);
    m.puts = kT8WormMgrPuts;
    m.nPuts = kT8WormMgrNumPuts;
    m.caves = kT8WormMgrCaves;
    m.nCaves = kT8WormMgrNumCaves;
    m.bounds = kT8WormMgrBounds;
    m.nBounds = kT8WormMgrNumBounds;
    m.relocs = kT8WormMgrRelocs;
    m.nRelocs = kT8WormMgrNumRelocs;
    m.tables = {reinterpret_cast<uintptr_t>(probe::Table("uTeamPending", g_pendingMem, sizeof g_pendingMem))};   // wormmgr_patches.inc tables: 0 = pending
    g_p.Add(std::move(m));
    g_p.Add(containers::Set());
    g_p.Add(start::Set());
    std::string why;
    if (!g_p.Validate(&why) || !g_p.Verify(&why)) {   // nothing is written until a match asks for 8 teams
        Refuse(why);
        return;
    }
    g_vanillaFnv = g_p.BytesFnv(false);
    w32::SetBeforeRelease(&BeforeRelease);
    g_ok = true;
    g_why = "waiting for the game's containers (boot)";
    internal::SetPatchSetFnv(g_p.Fnv());
    internal::SetTeamTable(reinterpret_cast<uintptr_t>(kTables[0].ours));
    internal::SetBackend(&BackendSetMode, &BackendBytesVanilla);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    const Counts c = g_p.Count();
    LOG_INFO("[t8] installed (not written: per match): %zu puts, %zu relocations, %zu caves, %zu checked ranges, fnv %08x, #1077 bytes fnv %08x",
             c.s, c.r, c.caves, c.checks, static_cast<unsigned>(g_p.Fnv()), static_cast<unsigned>(g_vanillaFnv));
    jlog::Rec("t8", jlog::Level::Info, "installed").Uint("s", c.s).Uint("r", c.r).Hex("fnv", g_p.Fnv());
}

}  // namespace melange::teams::t8
