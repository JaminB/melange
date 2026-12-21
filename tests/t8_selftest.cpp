// The 8-team storage and bounds layers without the game (src/teams/t8, docs/teams8-re.md "Storage layer", "Bounds layer"):
// - the state contract (t8_state.cpp): not ready, mode 4, SetMode(8) refused until ready, bad counts refused;
// - the capability flag: rules/roster_caps.h Teams8Ready (and MaxTeams 8) only when EVERY part is ready;
// - the generated storage table (storage_patches.inc): the 8 accessors each get their bound 4 -> 8 and their load moved,
//   only the three team tables move (never the alliance table 0x95b598), no cave, the release walk end and the init
//   bound; no byte shared with the four w32 sets (engine, actors, entities, budgets);
// - the generated bounds table (bounds_patches.inc): every row changes one byte, 4 -> 8; no WormManager row;
// - the generated WormManager table (wormmgr_patches.inc): its caves write Melange's uTeamPending, no byte shared; the
//   move of a live WormManager between the two layouts (wormmgr_layout.cpp);
// - the generated containers table (containers_patches.inc): its rows, caves and relocations; the init table
//   (init_patches.inc): the same;
// - the Patcher over a fake image of #1077's bytes: before any write the checked-bytes fnv is #1077's; apply writes the
//   relocations at the Melange tables and the bounds; put back restores every byte (the fnv is #1077's again), three
//   cycles; a tampered byte refuses the apply and writes nothing.
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "rules/roster_caps.h"
#include "teams/t8/t8.h"
#include "teams/t8/t8_hud_logic.h"
#include "teams/t8/t8_internal.h"
#include "teams/t8/wormmgr.h"
#include "teams/w32/patcher.h"

namespace melange::teams::w32 {
namespace {
#include "teams/w32/engine_patches.inc"
#include "teams/w32/actors_patches.inc"
#include "teams/w32/entities_patches.inc"
#include "teams/w32/budgets_patches.inc"
#include "teams/t8/storage_patches.inc"
#include "teams/t8/bounds_patches.inc"
#include "teams/t8/wormmgr_patches.inc"
#include "teams/t8/containers_patches.inc"
#include "teams/t8/init_patches.inc"
}  // namespace
}  // namespace melange::teams::w32

namespace w = melange::teams::w32;
namespace t8 = melange::teams::t8;
namespace roster = melange::rules::roster;
static int g_pass = 0, g_fail = 0;
static void Expect(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}

struct FakeMem final : w::CodeMem {
    std::map<uintptr_t, uint8_t> img;
    int writes = 0;
    bool Read(uintptr_t a, void* out, size_t n) override {
        auto* o = static_cast<uint8_t*>(out);
        for (size_t i = 0; i < n; ++i) {
            auto it = img.find(a + i);
            if (it == img.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(uintptr_t a, const void* d, size_t n) override {
        ++writes;
        for (size_t i = 0; i < n; ++i) img[a + i] = static_cast<const uint8_t*>(d)[i];
        return true;
    }
    uint8_t exec[4096] = {};   // the caves: real memory, never run
    size_t used = 0;
    uint8_t* AllocExec(size_t n) override {
        if (n > sizeof exec - used) used = 0;   // every Apply allocates afresh (t8.cpp RestartExec)
        uint8_t* p = exec + used;
        used += n;
        return p;
    }
};

template <size_t N>
static void LoadChecks(FakeMem& m, const w::W32Check (&c)[N]) {
    for (const auto& k : c)
        for (int i = 0; i < k.n; ++i) m.img[k.addr + i] = k.orig[i];
}

#define T8_SET(name_, prefix, ...)                        \
    [&] {                                                 \
        w::PatchSet s;                                    \
        s.name = name_;                                   \
        s.checks = w::k##prefix##Checks;                  \
        s.nChecks = std::size(w::k##prefix##Checks);      \
        s.puts = w::k##prefix##Puts;                      \
        s.nPuts = w::k##prefix##NumPuts;                  \
        s.caves = w::k##prefix##Caves;                    \
        s.nCaves = w::k##prefix##NumCaves;                \
        s.bounds = w::k##prefix##Bounds;                  \
        s.nBounds = w::k##prefix##NumBounds;              \
        s.relocs = w::k##prefix##Relocs;                  \
        s.nRelocs = w::k##prefix##NumRelocs;              \
        s.tables = {__VA_ARGS__};                         \
        return s;                                         \
    }()

static uint32_t U32At(FakeMem& m, uintptr_t a) {
    uint32_t v = 0;
    m.Read(a, &v, 4);
    return v;
}

static void TestState() {
    Expect(t8::kMaxTeams == 8 && t8::kVanillaTeams == 4, "8 teams, 4 vanilla");
    Expect(!t8::Ready() && t8::Mode() == 4, "not ready, mode 4 before any install");
    Expect(t8::PatchSetFnv() == 0, "no patch set");
    Expect(!t8::SetMode(8) && t8::Mode() == 4, "SetMode(8) refused before ready");
    Expect(t8::SetMode(4) && t8::Mode() == 4, "SetMode(4) is always fine");
    t8::ForTestsForce(true, 4);
    Expect(!t8::SetMode(5) && !t8::SetMode(0) && !t8::SetMode(16) && t8::Mode() == 4, "only 4 or 8");
    Expect(t8::SetMode(8) && t8::Mode() == 8, "SetMode(8) when ready");
    // the Team.Data table the readers walk (task t8-state)
    int n = 0;
    Expect(t8::TeamTable(&n) == 0x95b528 && n == 4, "mode 8 without our table: the game's, 4 entries");
    t8::internal::SetTeamTable(0x1234);
    Expect(t8::TeamTable(&n) == 0x1234 && n == 8, "mode 8: our table, 8 entries");
    Expect(t8::SetMode(4) && t8::Mode() == 4, "back to 4");
    Expect(t8::TeamTable(&n) == 0x95b528 && n == 4, "mode 4: the game's table, 4 entries");
    t8::internal::SetTeamTable(0);
    t8::ForTestsForce(false, 4);
    Expect(!t8::Ready() && !t8::SetMode(8), "forced not ready: refused");
}

static void TestParts() {
    Expect(!roster::Teams8Ready() && roster::MaxTeams() == 4 && !t8::LayerReady(), "the flag is off at start");
    const int n = static_cast<int>(t8::Part::kCount);
    Expect(n == 9, "nine parts");
    Expect(std::string(t8::PartName(t8::Part::Storage)) == "storage" && std::string(t8::PartName(t8::Part::Hud)) == "hud", "part names");
    t8::SetPartReady(t8::Part::Storage, true);
    Expect(t8::PartReady(t8::Part::Storage) && t8::Ready(), "storage ready -> Ready()");
    Expect(!roster::Teams8Ready() && roster::MaxTeams() == 4, "storage alone does not publish the capability flag");
    for (int i = 1; i < n - 1; ++i) t8::SetPartReady(static_cast<t8::Part>(i), true);
    Expect(!roster::Teams8Ready() && !t8::LayerReady(), "one part missing: still off");
    t8::SetPartReady(t8::Part::Hud, true);
    Expect(roster::Teams8Ready() && roster::MaxTeams() == 8 && t8::LayerReady(), "every part ready: the flag is on, maxTeams 8");
    Expect(t8::PartsJson().find("\"storage\":true") != std::string::npos && t8::PartsJson().find("false") == std::string::npos, "parts json");
    t8::SetPartReady(t8::Part::Net, false);
    Expect(!roster::Teams8Ready() && roster::MaxTeams() == 4, "a part going away takes the flag down");
    for (int i = 0; i < n; ++i) t8::SetPartReady(static_cast<t8::Part>(i), false);
    Expect(!roster::Teams8Ready() && !t8::Ready(), "all off");
    t8::SetPartReady(static_cast<t8::Part>(99), true);
    Expect(!roster::Teams8Ready(), "an unknown part is ignored");
}

static void TestTable() {
    using namespace w;
    Expect(kT8StorageNumCaves == 0 && kT8StorageNumBounds == 0, "the storage set is written in place: no cave, no B row");
    // every accessor: its bound 83 fe 04 -> 83 fe 08, its load moved
    const uint32_t bounds[] = {0x50bf65, 0x50c00c, 0x50cae5, 0x50cb95, 0x50c0d5, 0x50c17c, 0x50c525, 0x50c5cc};
    const uint32_t loads[] = {0x50bf7e, 0x50c02f, 0x50cafe, 0x50cbae, 0x50c0ee, 0x50c19f, 0x50c53e, 0x50c5ef};
    for (uint32_t a : bounds) {
        bool found = false;
        for (size_t i = 0; i < kT8StorageNumPuts; ++i)
            if (kT8StoragePuts[i].addr == a)
                found = kT8StoragePuts[i].n == 3 && std::memcmp(kT8StoragePuts[i].neu, "\x83\xfe\x08", 3) == 0;
        Expect(found, "accessor bound " + std::to_string(a) + " -> cmp esi,8");
    }
    for (uint32_t a : loads) {
        bool found = false;
        for (size_t i = 0; i < kT8StorageNumRelocs; ++i) found = found || (kT8StorageRelocs[i].addr == a && kT8StorageRelocs[i].add16 == 0);
        Expect(found, "accessor load " + std::to_string(a) + " moved to a Melange table (index 0)");
    }
    // the original displacement of every relocation names one of the three team tables, never the alliance table
    bool onlyTeam = true;
    int perTable[3] = {};
    for (size_t i = 0; i < kT8StorageNumRelocs; ++i) {
        const auto& r = kT8StorageRelocs[i];
        uint32_t disp = 0;
        for (const auto& c : kT8StorageChecks)
            if (r.field >= c.addr && r.field + 4 <= c.addr + c.n) std::memcpy(&disp, c.orig + (r.field - c.addr), 4);
        const uint32_t want[3] = {0x95b528, 0x95b538, 0x95b588};
        onlyTeam = onlyTeam && r.table < 3 && disp == want[r.table] && r.add16 == r.add32;
        if (r.table < 3) ++perTable[r.table];
    }
    Expect(onlyTeam, "every relocation moves 0x95b528 / 0x95b538 / 0x95b588 to its own table (0 team, 1 persist, 2 invteam)");
    Expect(perTable[0] == 7 && perTable[1] == 5 && perTable[2] == 5, "relocations per table: team 7, persist 5, invteam 5");
    bool alliance = false;
    for (const auto& c : kT8StorageChecks)
        for (int i = 0; i + 4 <= c.n; ++i) {
            uint32_t v;
            std::memcpy(&v, c.orig + i, 4);
            alliance = alliance || (v == 0x95b598 && c.addr < 0x7e0000);
        }
    Expect(!alliance, "the alliance table 0x95b598 is not in the set");
    bool rel = false, init = false;
    for (size_t i = 0; i < kT8StorageNumPuts; ++i) {
        rel = rel || (kT8StoragePuts[i].addr == 0x50b2ab && std::memcmp(kT8StoragePuts[i].neu, "\x83\xfe\x20", 3) == 0);
        init = init || (kT8StoragePuts[i].addr == 0x50d559 && std::memcmp(kT8StoragePuts[i].neu, "\x83\xfe\x08", 3) == 0);
    }
    Expect(rel && init, "release walk end 0x10 -> 0x20 and init bound 4 -> 8");
    // never the w32 layer's release hook site (0x50b1f0, 6 bytes)
    bool hook = false;
    for (const auto& c : kT8StorageChecks) hook = hook || (c.addr < 0x50b1f6 && c.addr + c.n > 0x50b1f0);
    Expect(!hook, "the Rm release hook site is not in the set");

    // next to the four w32 sets: no shared byte
    FakeMem m;
    Patcher all(&m);
    all.Add(T8_SET("engine", Engine, 1, 2, 3, 4));
    all.Add(T8_SET("actors", Actors));
    all.Add(T8_SET("entities", Entities, 5));
    all.Add(T8_SET("budgets", Budgets, 6, 7, 8));
    all.Add(T8_SET("t8_storage", T8Storage, 9, 10, 11));
    all.Add(T8_SET("t8_bounds", T8Bounds));
    all.Add(T8_SET("t8_wormmgr", T8WormMgr, 12));
    all.Add(T8_SET("t8_containers", T8Containers, 13, 14, 15));
    all.Add(T8_SET("t8_init", T8Init, 16, 17, 18, 19));
    std::string why;
    Expect(all.Validate(&why), "t8 + the w32 sets validate together: " + why);
}

static void TestBounds() {
    using namespace w;
    Expect(kT8BoundsNumPuts == 24 && std::size(kT8BoundsChecks) == 24 && kT8BoundsNumCaves == 0 && kT8BoundsNumBounds == 0 &&
               kT8BoundsNumRelocs == 0,
           "the bounds set: 24 rows written in place, nothing else");
    bool oneByte = true, wormMgr = false;
    for (size_t i = 0; i < kT8BoundsNumPuts; ++i) {
        const auto& p = kT8BoundsPuts[i];
        const W32Check* c = nullptr;
        for (const auto& k : kT8BoundsChecks)
            if (k.addr == p.addr && k.n == p.n) c = &k;
        int diff = 0;
        for (int b = 0; c && b < p.n; ++b)
            if (c->orig[b] != p.neu[b]) {
                ++diff;
                oneByte = oneByte && c->orig[b] == 4 && p.neu[b] == 8;
            }
        oneByte = oneByte && c && diff == 1;
        // array sizes, not counts, until Part::WormManager grows the arrays
        wormMgr = wormMgr || p.addr == 0x5b54fb || p.addr == 0x5b5c66 || p.addr == 0x5b54d1 || p.addr == 0x5b55da;
    }
    Expect(oneByte, "every bounds row changes exactly one byte, 4 -> 8");
    Expect(!wormMgr, "no row of the WormManager arrays");
    for (uint32_t a : {0x70651eu, 0x706523u, 0x708fb6u}) {   // CurrentPlayer and SurrenderPlayer (task t8-net)
        bool put = false;
        for (size_t i = 0; i < kT8BoundsNumPuts; ++i) put = put || kT8BoundsPuts[i].addr == a;
        Expect(put, "net row " + std::to_string(a) + " -> 8 slots");
    }
}

static void TestContainers() {
    using namespace w;
    Expect(kT8ContainersNumPuts == 9 && kT8ContainersNumRelocs == 6 && kT8ContainersNumCaves == 2 && std::size(kT8ContainersChecks) == 23,
           "the containers set: 9 puts, 6 relocations, 2 caves, 23 checked ranges");
    // A relocation is written before the puts: no put may cover its field.
    bool apart = true;
    for (size_t i = 0; i < kT8ContainersNumRelocs; ++i)
        for (size_t k = 0; k < kT8ContainersNumPuts; ++k) {
            const auto& r = kT8ContainersRelocs[i];
            const auto& q = kT8ContainersPuts[k];
            apart = apart && (r.cave >= 0 || r.field + 4 <= q.addr || q.addr + q.n <= r.field);
        }
    Expect(apart, "no put overwrites a relocated field");
    // the 5 format sites are checked, never written
    for (uint32_t a : {0x493e8bu, 0x4f4e4fu, 0x4f5f05u, 0x50d6dfu, 0x50d97cu}) {
        bool checked = false, put = false;
        for (const auto& k : kT8ContainersChecks) checked = checked || (k.addr == a && k.n == 5);
        for (size_t i = 0; i < kT8ContainersNumPuts; ++i) put = put || kT8ContainersPuts[i].addr == a;
        Expect(checked && !put, "format site " + std::to_string(a) + " checked, not written");
    }
}

static void TestInit() {
    using namespace w;
    Expect(kT8InitNumPuts == 48 && kT8InitNumRelocs == 10 && kT8InitNumCaves == 6 && std::size(kT8InitChecks) == 67,
           "the init set: 48 puts, 10 relocations, 6 caves, 67 checked ranges");
    bool apart = true;
    for (size_t i = 0; i < kT8InitNumRelocs; ++i)
        for (size_t k = 0; k < kT8InitNumPuts; ++k) {
            const auto& r = kT8InitRelocs[i];
            const auto& q = kT8InitPuts[k];
            apart = apart && (r.cave >= 0 || r.field + 4 <= q.addr || q.addr + q.n <= r.field);
        }
    Expect(apart, "no put overwrites a relocated field");
    int per[4] = {};
    uint32_t gid = 0;
    for (size_t i = 0; i < kT8InitNumRelocs; ++i) {
        ++per[kT8InitRelocs[i].table];
        if (kT8InitRelocs[i].table == 2) gid |= 1u << (kT8InitRelocs[i].add16 / 4);
    }
    Expect(per[0] == 1 && per[1] == 1 && per[2] == 5 && per[3] == 3 && gid == 0x1f, "one custom, one block, the five accessors, three sentry flags");
}

static void TestApply() {
    using namespace w;
    uint32_t team[8] = {}, persist[8] = {}, inv[8] = {};
    FakeMem m;
    LoadChecks(m, kT8StorageChecks);
    LoadChecks(m, kT8BoundsChecks);
    LoadChecks(m, kT8WormMgrChecks);
    uint8_t pending[8] = {};
    LoadChecks(m, kT8ContainersChecks);
    uint32_t names[8] = {}, delays[8] = {}, custom[1] = {};
    LoadChecks(m, kT8InitChecks);
    uint32_t block[1] = {}, gid[5] = {};
    uint8_t sentry[8] = {};
    const std::map<uintptr_t, uint8_t> vanilla = m.img;
    Patcher p(&m);
    p.Add(T8_SET("t8_storage", T8Storage, reinterpret_cast<uintptr_t>(team), reinterpret_cast<uintptr_t>(persist),
                 reinterpret_cast<uintptr_t>(inv)));
    p.Add(T8_SET("t8_bounds", T8Bounds));
    p.Add(T8_SET("t8_wormmgr", T8WormMgr, reinterpret_cast<uintptr_t>(pending)));
    p.Add(T8_SET("t8_containers", T8Containers, reinterpret_cast<uintptr_t>(names), reinterpret_cast<uintptr_t>(delays),
                 reinterpret_cast<uintptr_t>(custom)));
    p.Add(T8_SET("t8_init", T8Init, reinterpret_cast<uintptr_t>(custom), reinterpret_cast<uintptr_t>(block), reinterpret_cast<uintptr_t>(gid),
                 reinterpret_cast<uintptr_t>(sentry)));
    std::string why;
    Expect(p.Validate(&why) && p.Verify(&why), "validates and verifies against #1077's bytes: " + why);
    const uint32_t orig = p.BytesFnv(false);
    Expect(orig != 0 && p.BytesFnv(true) == orig, "before any write the checked bytes are #1077's (fnv equal)");
    const uint32_t fnv = p.Fnv();
    Expect(fnv != 0 && fnv == p.Fnv(), "the set fnv is stable");
    const Counts n = p.Count();
    printf("t8 tables: puts %zu, relocations %zu, checks %zu, fnv %08x, #1077 bytes fnv %08x\n", n.s, n.r, n.checks, fnv, orig);
    for (int cycle = 0; cycle < 3; ++cycle) {
        const std::string c = " (cycle " + std::to_string(cycle) + ")";
        Expect(p.Apply(&why) && p.Applied(), "apply" + c + ": " + why);
        Expect(p.BytesFnv(true) != orig, "applied: the checked bytes differ from #1077's" + c);
        // the accessors read Melange's tables
        Expect(U32At(m, 0x50bf81) == reinterpret_cast<uintptr_t>(team) && U32At(m, 0x50c0f1) == reinterpret_cast<uintptr_t>(persist) &&
                   U32At(m, 0x50c541) == reinterpret_cast<uintptr_t>(inv),
               "Team.Data / TeamPersist / Inventory.Team accessor loads point at g_team / g_persist / g_invteam" + c);
        Expect(U32At(m, 0x50b262) == reinterpret_cast<uintptr_t>(team) && U32At(m, 0x50b27a) == reinterpret_cast<uintptr_t>(team) &&
                   U32At(m, 0x50b28c) == reinterpret_cast<uintptr_t>(persist) && U32At(m, 0x50b292) == reinterpret_cast<uintptr_t>(inv),
               "release walk loads and stores point at the Melange tables" + c);
        uint8_t b[3] = {};
        m.Read(0x50bf65, b, 3);
        Expect(std::memcmp(b, "\x83\xfe\x08", 3) == 0, "accessor bound is 8" + c);
        bool bounds = true;
        for (size_t i = 0; i < kT8BoundsNumPuts; ++i) {
            uint8_t live[kW32MaxOrig] = {};
            bounds = bounds && m.Read(kT8BoundsPuts[i].addr, live, kT8BoundsPuts[i].n) &&
                     std::memcmp(live, kT8BoundsPuts[i].neu, kT8BoundsPuts[i].n) == 0;
        }
        Expect(bounds, "all 21 bounds are 8" + c);
        // the turn order: both halves of uTeamPending are set, every use reads Melange's array
        const uint32_t pend = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pending));
        const size_t at[6] = {2, 10, 8, 2, 2, 2};
        bool caves = kT8WormMgrNumCaves == 6;
        for (size_t i = 0; caves && i < 6; ++i) {
            uint32_t v = 0;
            std::memcpy(&v, p.CaveAddr(2, i) + at[i], 4);
            uint8_t jmp = 0;
            caves = v == pend + (i == 1 ? 4u : 0u) && m.Read(kT8WormMgrCaves[i].site, &jmp, 1) && jmp == 0xe9;
        }
        Expect(caves, "the 6 uTeamPending caves point at Melange's u8[8]" + c);
        Expect(U32At(m, 0x5b2b53) == t8::wormmgr::kAlliance8 && U32At(m, 0x5b54e5) == t8::wormmgr::kAlliance8 + 4, "the alliance vectors are read at +0x24" + c);
        Expect(U32At(m, 0x54ffdf) == reinterpret_cast<uintptr_t>(names) && U32At(m, 0x55a45c) == reinterpret_cast<uintptr_t>(names) &&
                   U32At(m, 0x5c8585) == reinterpret_cast<uintptr_t>(custom) && U32At(m, 0x600f0c) == reinterpret_cast<uintptr_t>(custom),
               "containers: the bubble and girder read the names, the crate and panel call the custom weapon" + c);
        Expect(U32At(m, 0x597fdd) == reinterpret_cast<uintptr_t>(block) && U32At(m, 0x4f7c03) == reinterpret_cast<uintptr_t>(custom) &&
                   U32At(m, 0x67c698) == reinterpret_cast<uintptr_t>(gid) && U32At(m, 0x67c84f) == reinterpret_cast<uintptr_t>(gid + 4) &&
                   U32At(m, 0x600bb0) == reinterpret_cast<uintptr_t>(sentry),
               "init: the switches, the accessors and the sentry flags go to Melange's tables" + c);
        // the two panel loads: jmp cave; the cave loads delays[team] and returns after the stolen bytes
        const uint32_t site[2] = {0x6027db, 0x602f62}, back[2] = {0x6027e3, 0x602f68}, body[2] = {11, 9};
        for (size_t k = 0; k < 2; ++k) {
            const uint8_t* cave = p.CaveAddr(3, k);
            uint8_t op = 0;
            m.Read(site[k], &op, 1);
            uint32_t load = 0, rel = 0;
            if (cave) {
                std::memcpy(&load, cave + 3, 4);
                std::memcpy(&rel, cave + body[k] + 1, 4);
            }
            const uint32_t to = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(cave));
            Expect(cave && op == 0xe9 && site[k] + 5 + U32At(m, site[k] + 1) == to && load == reinterpret_cast<uintptr_t>(delays) &&
                       cave[body[k]] == 0xe9 && to + body[k] + 5 + rel == back[k],
                   "containers: the panel load " + std::to_string(site[k]) + " goes through its cave" + c);
        }
        p.Rollback();
        Expect(!p.Applied() && m.img == vanilla, "put back: every byte is #1077's again" + c);
        Expect(p.BytesFnv(true) == orig, "put back: the checked-bytes fnv equals #1077's" + c);
    }
    // a tampered byte (another layer, another exe) refuses the apply and writes nothing
    m.img[0x50c525 + 2] = 0x05;
    const int writes = m.writes;
    Expect(!p.Apply(&why) && why.find("50c525") != std::string::npos, "a tampered byte refuses: " + why);
    Expect(m.writes == writes && !p.Applied(), "nothing written after a refusal");
    Expect(p.BytesFnv(true) != orig, "the tampered byte shows in the live fnv");
    m.img = vanilla;
    m.img[0x7b8cc8 + 2] = 0x05;   // the last bounds row: the storage set must not be left written either
    const auto tampered = m.img;
    Expect(!p.Apply(&why) && why.find("7b8cc8") != std::string::npos && m.img == tampered && !p.Applied(),
           "a tampered bounds byte refuses every set: " + why);
    m.img = vanilla;
    m.img[0x55a5c8] = 0x61;   // a checked, never written range of the containers set (the girder's switch table)
    const auto tampered2 = m.img;
    Expect(!p.Apply(&why) && why.find("55a5c8") != std::string::npos && m.img == tampered2 && !p.Applied(),
           "a tampered containers byte refuses every set: " + why);
}

static int g_freed = 0;
static void TestMove() {
    namespace wm = t8::wormmgr;
    uint8_t obj[0x270], want[0x270];
    for (size_t i = 0; i < sizeof obj; ++i) obj[i] = static_cast<uint8_t>(i * 7 + 1);
    std::memset(obj + wm::kAlliance8, 0, 0x30);   // m_pLogicalWorm's old place, zeroed by Initialise
    std::memcpy(want, obj, sizeof obj);
    auto freeVec = [](uint8_t* v) {
        uint32_t b;
        std::memcpy(&b, v, 4);
        g_freed += b ? 1 : 0;
    };
    wm::MoveObject(obj, true, freeVec);
    bool empty = true;
    for (int i = 0; i < 0x30; ++i) empty = empty && obj[wm::kTeamVectors + 4 * wm::kVector + i] == 0;
    Expect(empty && g_freed == 0, "to 8: team vectors 4..7 are empty, nothing freed");
    Expect(std::memcmp(obj + wm::kAlliance8, want + wm::kAllianceVanilla, 0x30) == 0, "to 8: the alliance vectors are at +0x24");
    Expect(std::memcmp(obj + wm::kTeamVectors, want + wm::kTeamVectors, 4 * wm::kVector) == 0, "to 8: team vectors 0..3 stay");
    obj[wm::kTeamVectors + 5 * wm::kVector] = 1;   // team 5 has worms
    wm::MoveObject(obj, false, freeVec);
    Expect(g_freed == 1 && std::memcmp(obj, want, sizeof obj) == 0, "back to 4: team 5's vector is freed, the object is as before");
}

static void TestHud() {
    namespace h = melange::teams::t8::hud;
    Expect(!h::MelangeDrawn(3) && h::MelangeDrawn(4) && h::MelangeDrawn(7) && !h::MelangeDrawn(8), "hud: Melange draws slots 4..7 only");
    Expect(h::Fill(0, 400) == 0.f && h::Fill(200, 400) == 0.5f && h::Fill(500, 400) == 1.f && h::Fill(5, 0) == 0.f, "hud: the bar fill is clamped 0..1");
    Expect(h::AllianceColour(0) != h::AllianceColour(1) && h::AllianceColour(1) != h::AllianceColour(2) && h::AllianceColour(2) != h::AllianceColour(3) &&
               h::AllianceColour(4) == h::AllianceColour(0), "hud: four alliance colours");
    const h::Layout a = h::MakeLayout(1280, 720, 252.f), b = h::MakeLayout(2560, 1440, 504.f);
    bool ok = true;
    for (int i = 0; i < 4; ++i) {
        ok = ok && a.bar[i].x1 > a.bar[i].x0 && a.bar[i].y1 > a.bar[i].y0 && a.bar[i].x1 <= 1280.f && a.bar[i].y1 <= 720.f;
        if (i) ok = ok && a.label[i].y0 >= a.bar[i - 1].y1;   // rows do not overlap
    }
    Expect(ok, "hud: four bars inside the window, no overlap");
    Expect(b.scale == 2.f * a.scale && b.bar[3].y1 > a.bar[3].y1, "hud: the layout scales with the window height");
    h::Energy e[8];
    for (int i = 0; i < 8; ++i) { e[i].slot = i; e[i].alliance = i & 3; e[i].alive = 1; e[i].worms = 2; e[i].health = 100 + i; }
    e[2].alive = 0; e[2].health = 0; e[6].alive = 0; e[6].health = 0;   // alliance 2 wiped out
    int idx[8];
    h::Standings(e, 8, idx);
    bool seen[8] = {};
    for (int i = 0; i < 8; ++i) seen[idx[i]] = true;
    bool perm = true;
    for (bool v : seen) perm = perm && v;
    Expect(perm, "hud: standings list every team once");
    Expect(idx[7] == 2 || idx[7] == 6 || idx[6] == 2 || idx[6] == 6, "hud: the wiped-out alliance is last");
    Expect(h::AlliancesAlive(e, 8) == 3, "hud: three alliances alive");
    for (int i = 0; i < 8; ++i) if ((e[i].alliance & 3) != 1) { e[i].alive = 0; e[i].health = 0; }
    Expect(h::AlliancesAlive(e, 8) == 1, "hud: one alliance alive is a decided match");
    for (int i = 0; i < 8; ++i) { e[i].alive = 0; e[i].health = 0; }
    Expect(h::AlliancesAlive(e, 8) == 0, "hud: none alive (a draw) is decided too");
    for (int i = 0; i < 8; ++i) { e[i].alive = 1; e[i].health = 100 + i; }
    e[2].alive = 0; e[2].health = 0; e[6].alive = 0; e[6].health = 0;
    h::Standings(e, 8, idx);
    Expect(idx[0] == 7, "hud: the most health first among the alliances still alive");
}

int main() {
    TestParts();   // first: TestState forces the state (ForTestsForce) for good
    TestState();
    TestTable();
    TestBounds();
    TestContainers();
    TestInit();
    TestApply();
    TestMove();
    TestHud();
    printf("t8_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
