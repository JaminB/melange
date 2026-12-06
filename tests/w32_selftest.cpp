// The 32-worm layer without the game:
// - the state contract (w32_state.cpp): not ready, 16 slots, SetMode refuses until ready; ForTestsForce;
// - the generated engine table (engine_patches.inc): internal consistency (no overlap, every bound two-valued, caves
//   fit), and the Patcher over a fake image of #1077's bytes: verify, apply, the cave jumps and fix-ups, both modes,
//   the relocations, a tampered byte, rollback, the fnv;
// - the generated scene actor table (actors_patches.inc) with the engine table (no shared byte, both applied), the
//   ctor fill order against a model of the vanilla allocator (the same ids while 100 or fewer are live, 125 in all,
//   never a camera sentinel), and the low-water telemetry;
// - the generated entities table (entities_patches.inc) next to the engine's: no shared byte, the new object sizes and
//   array places (BubbleTrouble, ParticleEmitter, NewSentryGun), the zeroing covers 32 slots, the sentry candidate list
//   points at Melange's table, both modes;
// - the generated budgets table (budgets_patches.inc) next to the other three: the property pointers land on Melange's
//   "1600" / "8192" / "1000", the stats rows follow the mode (0x10 / 0x20), RoundStatsSummary 0x618b80 is not patched;
//   the task free list with 1600 entries hands out vanilla's slot for every pop while vanilla's 800 does not hand out a
//   live slot (random runs), and goes on to 800+ where vanilla hands out a live one; the interest fill pops vanilla's
//   4096 first; the task telemetry events.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "teams/w32/actors.h"
#include "teams/w32/budgets.h"
#include "teams/w32/patcher.h"
#include "teams/w32/w32.h"

namespace melange::teams::w32 {
namespace {
#include "teams/w32/engine_patches.inc"
#include "teams/w32/actors_patches.inc"
#include "teams/w32/entities_patches.inc"
#include "teams/w32/budgets_patches.inc"
}
}  // namespace melange::teams::w32

namespace w = melange::teams::w32;
static int g_pass = 0, g_fail = 0;
static void Expect(bool ok, const char* what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        printf("FAIL: %s\n", what);
    }
}

// A sparse fake of the exe's code bytes plus heap "executable" memory for the caves.
struct FakeMem final : w::CodeMem {
    std::map<uintptr_t, uint8_t> img;
    std::vector<std::vector<uint8_t>*> blocks;
    int writes = 0;
    ~FakeMem() override {
        for (auto* b : blocks) delete b;
    }
    bool InBlock(uintptr_t a, size_t n) const {
        for (auto* b : blocks)
            if (a >= reinterpret_cast<uintptr_t>(b->data()) && a + n <= reinterpret_cast<uintptr_t>(b->data()) + b->size()) return true;
        return false;
    }
    bool Read(uintptr_t a, void* out, size_t n) override {
        auto* o = static_cast<uint8_t*>(out);
        if (InBlock(a, n)) {
            std::memcpy(o, reinterpret_cast<void*>(a), n);
            return true;
        }
        for (size_t i = 0; i < n; ++i) {
            auto it = img.find(a + i);
            if (it == img.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(uintptr_t a, const void* d, size_t n) override {
        ++writes;
        if (InBlock(a, n)) {
            std::memcpy(reinterpret_cast<void*>(a), d, n);
            return true;
        }
        for (size_t i = 0; i < n; ++i) img[a + i] = static_cast<const uint8_t*>(d)[i];
        return true;
    }
    uint8_t* AllocExec(size_t n) override {
        blocks.push_back(new std::vector<uint8_t>(n, 0xcc));
        return blocks.back()->data();
    }
};

// Fails one write (the failAt-th).
struct FailingMem final : w::CodeMem {
    FakeMem* f = nullptr;
    int n = 0, failAt = 0;
    bool Read(uintptr_t a, void* o, size_t k) override { return f->Read(a, o, k); }
    bool Write(uintptr_t a, const void* d, size_t k) override { return ++n != failAt && f->Write(a, d, k); }
    uint8_t* AllocExec(size_t n) override { return f->AllocExec(n); }
};

static w::PatchSet EngineSet(uintptr_t inv, uintptr_t aip, uintptr_t aib, uintptr_t aiw) {
    using namespace w;
    PatchSet e;
    e.name = "engine";
    e.checks = kEngineChecks;
    e.nChecks = std::size(kEngineChecks);
    e.puts = kEnginePuts;
    e.nPuts = kEngineNumPuts;
    e.caves = kEngineCaves;
    e.nCaves = kEngineNumCaves;
    e.bounds = kEngineBounds;
    e.nBounds = kEngineNumBounds;
    e.relocs = kEngineRelocs;
    e.nRelocs = kEngineNumRelocs;
    e.tables = {inv, aip, aib, aiw};
    return e;
}

static w::PatchSet ActorsSet() {
    using namespace w;
    PatchSet a;
    a.name = "actors";
    a.checks = kActorsChecks;
    a.nChecks = std::size(kActorsChecks);
    a.puts = kActorsPuts;
    a.nPuts = kActorsNumPuts;
    a.caves = kActorsCaves;
    a.nCaves = kActorsNumCaves;
    a.bounds = kActorsBounds;
    a.nBounds = kActorsNumBounds;
    a.relocs = kActorsRelocs;
    a.nRelocs = kActorsNumRelocs;
    return a;
}

static void Load(FakeMem& m) {
    for (const auto& c : w::kEngineChecks)
        for (int i = 0; i < c.n; ++i) m.img[c.addr + i] = c.orig[i];
    for (const auto& c : w::kActorsChecks)
        for (int i = 0; i < c.n; ++i) m.img[c.addr + i] = c.orig[i];
}

static uint32_t U32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

static void TestState() {
    Expect(w::kMaxSlots == 32, "kMaxSlots is 32");
    Expect(!w::Ready(), "not ready before any install");
    Expect(w::Mode() == 16 && w::Slots() == 16, "16 slots");
    Expect(w::PatchSetFnv() == 0, "no patch set");
    Expect(!w::SetMode(32) && w::Mode() == 16, "SetMode(32) refused, stays 16");
    w::ForTestsForce(true, 16);
    Expect(w::Ready(), "forced ready");
    Expect(!w::SetMode(24) && !w::SetMode(0) && !w::SetMode(33) && w::Mode() == 16, "bad slot counts refused");
    Expect(w::SetMode(32) && w::Mode() == 32 && w::Slots() == 32, "SetMode(32) when ready");
    Expect(w::SetMode(16) && w::Mode() == 16, "SetMode(16) when ready");
    w::ForTestsForce(false, 16);
    Expect(!w::Ready() && !w::SetMode(32), "forced not ready: refused");
}

static void TestTables() {
    using namespace w;
    bool ok = true;
    for (size_t i = 0; i < kEngineNumBounds; ++i) {
        const auto& b = kEngineBounds[i];
        ok = ok && (b.n == 1 || b.n == 4) && std::memcmp(b.v16, b.v32, b.n) != 0;
    }
    Expect(ok, "every bound has a 16 and a 32 value");
    ok = true;
    for (size_t i = 0; i < kEngineNumCaves; ++i) ok = ok && kEngineCaves[i].n >= 5 && kEngineCaves[i].len <= kW32MaxBody;
    Expect(ok, "every cave fits its buffer");
    // never-patch sites (docs/w32-re.md): CommentService jump-table switches, InitWormsLogicEntity names, Rm init bound
    const uint32_t never[] = {0x5e1eb7, 0x5e2680, 0x59aaf2, 0x50d487};
    ok = true;
    for (uint32_t a : never)
        for (const auto& c : kEngineChecks) ok = ok && !(a >= c.addr && a < c.addr + c.n);
    Expect(ok, "no never-patch site is touched");
    FakeMem m;
    Patcher p(&m);
    p.Add(EngineSet(0x10000, 0x20000, 0x30000, 0x40000));
    std::string why;
    Expect(p.Validate(&why), ("tables validate: " + why).c_str());
    const Counts c = p.Count();
    Expect(c.b == kEngineNumBounds && c.r == kEngineNumRelocs && c.caves == kEngineNumCaves, "counts");
    printf("engine table: S %zu (puts %zu + caves %zu), B %zu, R %zu, checks %zu, fnv %08x\n", c.s, static_cast<size_t>(kEngineNumPuts),
           c.caves, c.b, c.r, c.checks, p.Fnv());
    // two sets that touch one byte are refused
    Patcher two(&m);
    two.Add(EngineSet(1, 2, 3, 4));
    two.Add(EngineSet(1, 2, 3, 4));
    Expect(!two.Validate(&why) && why.find("overlap") != std::string::npos, "overlapping sets are refused");
}

static void TestApply() {
    using namespace w;
    uint32_t inv[32] = {}, aip[32] = {}, aiw[32] = {};
    uint8_t aib[32] = {};
    const uintptr_t T[4] = {reinterpret_cast<uintptr_t>(inv), reinterpret_cast<uintptr_t>(aip), reinterpret_cast<uintptr_t>(aib),
                            reinterpret_cast<uintptr_t>(aiw)};
    {   // a changed byte: nothing is written
        FakeMem m;
        Load(m);
        m.img[kEngineChecks[5].addr] ^= 0xff;
        Patcher p(&m);
        p.Add(EngineSet(T[0], T[1], T[2], T[3]));
        std::string why;
        Expect(!p.Apply(&why) && m.writes == 0 && !p.Applied(), "a changed byte refuses the whole layer, nothing written");
        Expect(why.find("not build #1077") != std::string::npos, "the refusal names the byte");
    }
    {   // a failing write: everything written is put back
        FakeMem m;
        Load(m);
        const auto before = m.img;
        FailingMem fm;
        fm.f = &m;
        fm.failAt = 21;
        Patcher q(&fm);
        q.Add(EngineSet(T[0], T[1], T[2], T[3]));
        std::string why;
        const bool applied = q.Apply(&why);
        Expect(!applied && !q.Applied() && fm.n > 21, "a failed write fails the apply");
        Expect(m.img == before, "a failed write rolls every byte back");
    }
    FakeMem m;
    Load(m);
    const auto vanilla = m.img;
    Patcher p(&m);
    p.Add(EngineSet(T[0], T[1], T[2], T[3]));
    std::string why;
    Expect(p.Apply(&why) && p.Applied() && p.Mode() == 16, ("apply: " + why).c_str());
    bool ok = true;
    for (size_t i = 0; i < kEngineNumPuts; ++i)
        for (int k = 0; k < kEnginePuts[i].n; ++k) ok = ok && m.img[kEnginePuts[i].addr + k] == kEnginePuts[i].neu[k];
    Expect(ok, "every put written");
    ok = true;
    for (size_t i = 0; i < kEngineNumCaves; ++i) {
        const auto& c = kEngineCaves[i];
        uint8_t* cave = p.CaveAddr(0, i);
        uint8_t site[16];
        m.Read(c.site, site, c.n);
        const uintptr_t to = c.site + 5 + static_cast<int32_t>(U32(site + 1));
        ok = ok && site[0] == 0xe9 && to == reinterpret_cast<uintptr_t>(cave);
        for (int k = 5; k < c.n; ++k) ok = ok && site[k] == 0x90;
        for (int f = 0; f < c.nfix; ++f) {
            const uintptr_t end = reinterpret_cast<uintptr_t>(cave) + c.fix[f].off + 4;
            ok = ok && end + static_cast<int32_t>(U32(cave + c.fix[f].off)) == c.fix[f].target;
        }
        ok = ok && cave[c.len] == 0xe9 &&
             reinterpret_cast<uintptr_t>(cave) + c.len + 5 + static_cast<int32_t>(U32(cave + c.len + 1)) == c.back;
    }
    Expect(ok, "caves: jump in, fix-ups, jump back");
    auto relocOk = [&](int mode) {
        for (size_t i = 0; i < kEngineNumRelocs; ++i) {
            const auto& r = kEngineRelocs[i];
            uint8_t b[4];
            const uintptr_t a = r.cave < 0 ? r.field : reinterpret_cast<uintptr_t>(p.CaveAddr(0, r.cave)) + r.off;
            m.Read(a, b, 4);
            if (U32(b) != static_cast<uint32_t>(T[r.table] + (mode == 32 ? r.add32 : r.add16))) return false;
        }
        return true;
    };
    Expect(relocOk(16), "relocations point at the new tables (16-mode)");
    auto boundsAre = [&](int mode) {
        for (size_t i = 0; i < kEngineNumBounds; ++i) {
            const auto& b = kEngineBounds[i];
            uint8_t cur[4];
            const uintptr_t a = b.cave < 0 ? b.field : reinterpret_cast<uintptr_t>(p.CaveAddr(0, b.cave)) + b.off;
            m.Read(a, cur, b.n);
            if (std::memcmp(cur, mode == 32 ? b.v32 : b.v16, b.n) != 0) return false;
        }
        return true;
    };
    Expect(boundsAre(16), "every bound holds its 16 value after apply");
    ok = true;
    for (size_t i = 0; i < kEngineNumBounds; ++i)
        if (kEngineBounds[i].cave < 0)
            for (int k = 0; k < kEngineBounds[i].n; ++k) ok = ok && m.img[kEngineBounds[i].field + k] == vanilla.at(kEngineBounds[i].field + k);
    Expect(ok, "16-mode in-place bounds are #1077's bytes");
    Expect(p.SetMode(32, &why) && p.Mode() == 32 && boundsAre(32) && relocOk(32), "SetMode(32): every bound and walk end at 32");
    Expect(p.SetMode(32, &why), "SetMode(32) again: no-op");
    Expect(p.SetMode(16, &why) && boundsAre(16) && relocOk(16), "SetMode(16): back to 16");
    Expect(!p.SetMode(24, &why), "SetMode(24) refused");
    size_t inPlace = 0;
    while (kEngineBounds[inPlace].cave >= 0) ++inPlace;
    const uintptr_t f = kEngineBounds[inPlace].field;
    m.img[f] = 0x77;
    const int before = m.writes;
    Expect(!p.SetMode(32, &why) && m.writes == before && p.Mode() == 16, "a foreign byte in a bound refuses the switch, nothing written");
    m.img[f] = kEngineBounds[inPlace].v16[0];
    p.Rollback();
    ok = true;
    for (const auto& c : kEngineChecks)
        for (int k = 0; k < c.n; ++k) ok = ok && m.img[c.addr + k] == c.orig[k];
    Expect(ok && !p.Applied(), "rollback puts #1077's bytes back");
    Patcher a(&m), b(&m);
    a.Add(EngineSet(1, 2, 3, 4));
    b.Add(EngineSet(5, 6, 7, 8));
    Expect(a.Fnv() == b.Fnv() && a.Fnv() != 0, "the fnv depends on the tables, not on where Melange's tables live");
}

// The scene allocator 0x60c020 / free 0x60c0a0 over a stack and a signed count byte (the top index).
struct SceneModel {
    uint8_t stack[128] = {}, flags[128] = {};
    int count = 0;
    int Alloc() {
        if (count < 0) return -1;   // the game asserts here
        const int id = stack[count--];
        flags[id] = 1;
        return id;
    }
    void Free(int id) {
        stack[++count] = static_cast<uint8_t>(id);
        flags[id] = 0;
    }
};

static void TestActors() {
    using namespace w;
    namespace a = w::actors;
    // the table: every edit is S, the size and the count start, no never-patch site, no shared byte with the engine set
    Expect(kActorsNumBounds == 0 && kActorsNumRelocs == 0, "actors: S only");
    bool sizeOk = false, countOk = false, never = true;
    for (size_t i = 0; i < kActorsNumPuts; ++i) {
        const auto& q = kActorsPuts[i];
        if (q.addr == 0x60d3e9) sizeOk = q.n == 5 && q.neu[0] == 0x68 && U32(q.neu + 1) == a::kSize;
        if (q.addr == 0x60e8e7) countOk = q.n == 7 && U32(q.neu + 2) == a::kCount && q.neu[6] == a::kIds - 1;
    }
    for (const auto& c : kActorsChecks) never = never && !(0x60d667 >= c.addr && 0x60d667 < c.addr + c.n);
    Expect(sizeOk, "actors: allocation 0x3084 -> 0x3c74");
    Expect(countOk, "actors: count at +0x3928 starts at 0x7c");
    Expect(never, "actors: 0x60d667 (another container) is not touched");
    Expect(a::kRecords + a::kIds * a::kRecordSize == a::kCount && a::kStack + 128 == a::kFlags && a::kFlags + 128 == a::kSize,
           "actors: layout (records 0..124, count, the moved members, stack, flags)");
    FakeMem m;
    Patcher p(&m);
    p.Add(EngineSet(0x10000, 0x20000, 0x30000, 0x40000));
    p.Add(ActorsSet());
    std::string why;
    Expect(p.Validate(&why), ("engine + actors validate (no shared byte): " + why).c_str());
    Patcher e(&m);
    e.Add(EngineSet(0x10000, 0x20000, 0x30000, 0x40000));
    Expect(p.Fnv() != e.Fnv(), "actors: the fnv covers the actor table");
    printf("actors table: puts %zu, caves %zu, checks %zu; engine+actors fnv %08x\n", static_cast<size_t>(kActorsNumPuts),
           static_cast<size_t>(kActorsNumCaves), std::size(kActorsChecks), p.Fnv());
    {   // applied over the fake image, with the engine set; the 16/32 switch leaves every actor byte alone
        FakeMem f;
        Load(f);
        uint32_t inv[32] = {}, aip[32] = {}, aiw[32] = {};
        uint8_t aib[32] = {};
        Patcher q(&f);
        q.Add(EngineSet(reinterpret_cast<uintptr_t>(inv), reinterpret_cast<uintptr_t>(aip), reinterpret_cast<uintptr_t>(aib),
                        reinterpret_cast<uintptr_t>(aiw)));
        q.Add(ActorsSet());
        Expect(q.Apply(&why), ("engine + actors apply: " + why).c_str());
        bool ok = true;
        for (size_t i = 0; i < kActorsNumPuts; ++i)
            for (int k = 0; k < kActorsPuts[i].n; ++k) ok = ok && f.img[kActorsPuts[i].addr + k] == kActorsPuts[i].neu[k];
        for (size_t i = 0; i < kActorsNumCaves; ++i) ok = ok && f.img[kActorsCaves[i].site] == 0xe9;
        Expect(ok, "actors: every put and cave jump written");
        const auto after = f.img;
        Expect(q.SetMode(32, &why) && q.SetMode(16, &why), "mode switch with the actor set in");
        ok = true;
        for (size_t i = 0; i < kActorsNumPuts; ++i)
            for (int k = 0; k < kActorsPuts[i].n; ++k) ok = ok && f.img[kActorsPuts[i].addr + k] == after.at(kActorsPuts[i].addr + k);
        Expect(ok, "actors: S bytes are the same in both modes");
        q.Rollback();
        ok = true;
        for (const auto& c : kActorsChecks)
            for (int k = 0; k < c.n; ++k) ok = ok && f.img[c.addr + k] == c.orig[k];
        Expect(ok, "actors: rollback puts #1077's bytes back");
    }
    // the fill order
    SceneModel van, grown;
    for (int i = 0; i < 100; ++i) van.stack[i] = static_cast<uint8_t>(i);
    van.count = 99;
    grown.count = a::FillStack(grown.stack, grown.flags);
    Expect(grown.count == 124, "fill: count 0x7c");
    bool ok = true;
    for (int i = 0; i < 25; ++i) ok = ok && grown.stack[i] == 100 + i;
    for (int i = 25; i < 125; ++i) ok = ok && grown.stack[i] == i - 25;
    for (int i = 125; i < 128; ++i) ok = ok && grown.stack[i] == 0;
    for (int i = 0; i < 128; ++i) ok = ok && grown.flags[i] == 0;
    Expect(ok, "fill: stack[0..24] = 100..124, stack[25..124] = 0..99, flags 0");
    {   // straight pops: 99..0, then 124..100, then exhausted
        SceneModel g = grown;
        std::vector<int> ids;
        for (int i = 0; i < 125; ++i) ids.push_back(g.Alloc());
        ok = true;
        for (int i = 0; i < 100; ++i) ok = ok && ids[i] == 99 - i;
        for (int i = 0; i < 25; ++i) ok = ok && ids[100 + i] == 124 - i;
        Expect(ok, "fill: pops 99..0 then 124..100");
        Expect(g.Alloc() == -1, "fill: 125 ids, then exhausted");
    }
    {   // random alloc/free mixes: the same ids as vanilla while <= 100 live; the ids stay distinct and below 0x7d
        std::mt19937 rng(1077);
        int same = 0, runs = 0;
        bool distinct = true, below = true;
        for (int run = 0; run < 200; ++run) {
            SceneModel v = van, g = grown;
            std::vector<int> live;
            const int maxLive = run < 100 ? 100 : 125;
            bool eq = true;
            for (int step = 0; step < 2000; ++step) {
                const bool alloc = live.empty() || (static_cast<int>(live.size()) < maxLive && rng() % 100 < 55);
                if (alloc) {
                    const int gi = g.Alloc();
                    if (run < 100) eq = eq && v.Alloc() == gi;
                    for (int x : live) distinct = distinct && x != gi;
                    below = below && gi >= 0 && gi < 0x7d;
                    live.push_back(gi);
                } else {
                    const size_t k = rng() % live.size();
                    const int id = live[k];
                    live.erase(live.begin() + static_cast<long>(k));
                    g.Free(id);
                    if (run < 100) v.Free(id);
                }
            }
            if (run < 100) {
                ++runs;
                same += eq ? 1 : 0;
            }
        }
        Expect(same == runs, "order: the same ids as vanilla in 100 random runs with <= 100 live");
        Expect(distinct && below, "order: ids distinct and 0..124 in 100 runs up to 125 live");
    }
    {   // telemetry
        a::Stats s;
        Expect(a::OnAlloc(s, 40) == a::Event::None && s.lowWater == 40 && s.freeNow == 40, "stats: first alloc");
        Expect(a::OnAlloc(s, 7) == a::Event::Low && s.lowWater == 7, "stats: warn under 8");
        Expect(a::OnAlloc(s, 6) == a::Event::None, "stats: one warning per low phase");
        a::OnFree(s, 15);
        Expect(a::OnAlloc(s, 7) == a::Event::None, "stats: not re-armed below 16");
        a::OnFree(s, 16);
        Expect(a::OnAlloc(s, 7) == a::Event::Low, "stats: re-armed at 16");
        Expect(a::OnAlloc(s, -1) == a::Event::Overflow && s.overflows == 1 && s.lowWater == 0, "stats: overflow");
        a::OnFree(s, 30);
        a::ResetLowWater(s);
        Expect(s.lowWater == 30 && !s.warned && s.allocs == 6 && s.frees == 3, "stats: reset for a match");
    }
}

static w::PatchSet EntitiesSet(uintptr_t sentry) {
    using namespace w;
    PatchSet e;
    e.name = "entities";
    e.checks = kEntitiesChecks;
    e.nChecks = std::size(kEntitiesChecks);
    e.puts = kEntitiesPuts;
    e.nPuts = kEntitiesNumPuts;
    e.caves = kEntitiesCaves;
    e.nCaves = kEntitiesNumCaves;
    e.bounds = kEntitiesBounds;
    e.nBounds = kEntitiesNumBounds;
    e.relocs = kEntitiesRelocs;
    e.nRelocs = kEntitiesNumRelocs;
    e.tables = {sentry};
    return e;
}

// The new bytes the entities set writes at `a` (a put, or a cave body whose site is `a`), empty when none.
static std::vector<uint8_t> NewBytesAt(uint32_t a) {
    using namespace w;
    for (size_t i = 0; i < kEntitiesNumPuts; ++i)
        if (kEntitiesPuts[i].addr == a) return {kEntitiesPuts[i].neu, kEntitiesPuts[i].neu + kEntitiesPuts[i].n};
    for (size_t i = 0; i < kEntitiesNumCaves; ++i)
        if (kEntitiesCaves[i].site == a) return {kEntitiesCaves[i].body, kEntitiesCaves[i].body + kEntitiesCaves[i].len};
    return {};
}

// Every `mov [esi+disp32],eax` (89 86 disp32) / `mov [esp+disp8],eax` (89 44 24 disp8) displacement in a byte run.
static std::vector<uint32_t> StoreDisps(const std::vector<uint8_t>& b, bool esp8) {
    std::vector<uint32_t> d;
    for (size_t i = 0; i + 3 <= b.size(); ++i) {
        if (!esp8 && i + 6 <= b.size() && b[i] == 0x89 && b[i + 1] == 0x86) d.push_back(U32(&b[i + 2])), i += 5;
        else if (esp8 && i + 4 <= b.size() && b[i] == 0x89 && b[i + 1] == 0x44 && b[i + 2] == 0x24) d.push_back(b[i + 3]), i += 3;
    }
    return d;
}

static void TestEntities() {
    using namespace w;
    bool ok = true;
    for (size_t i = 0; i < kEntitiesNumBounds; ++i) {
        const auto& b = kEntitiesBounds[i];
        ok = ok && (b.n == 1 || b.n == 4) && std::memcmp(b.v16, b.v32, b.n) != 0 && b.v16[0] == 0x10 && b.v32[0] == 0x20;
    }
    Expect(ok && kEntitiesNumBounds == 8, "entities: 8 bounds, each 0x10 / 0x20");
    // object sizes: array end <= allocation
    auto push = [](uint32_t a) {
        const auto b = NewBytesAt(a);
        return b.size() == 5 && b[0] == 0x68 ? U32(&b[1]) : 0u;
    };
    Expect(push(0x54f659) == 0xc8 && 0xa8 + 32 <= 0xc8, "BubbleTrouble 0xa8 -> 0xc8 holds u8[32] at +0xa8");
    Expect(push(0x5bf379) == 0x208 && 0x188 + 4 * 32 <= 0x208, "ParticleEmitter 0x188 -> 0x208 holds u32[32] at +0x188");
    Expect(push(0x56c789) == 0x23c && 0xbc + 12 * 32 == 0x23c, "NewSentryGun 0x17c -> 0x23c holds vec3[32] at +0xbc");
    // BubbleTrouble init zeroes exactly +0xa8..+0xc7
    std::vector<uint32_t> z;
    for (uint32_t a : {0x54f9a8u, 0x54f9aeu, 0x54f9b4u})
        for (uint32_t d : StoreDisps(NewBytesAt(a), false)) z.push_back(d);
    std::sort(z.begin(), z.end());
    std::vector<uint32_t> want;
    for (uint32_t d = 0xa8; d < 0xc8; d += 4) want.push_back(d);
    Expect(z == want, "BubbleTrouble init zeroes the 32 bytes at +0xa8 (8 dwords)");
    // BubbleTrouble update's stack u8[32] at [esp+0x20]: [esp+0x20..0x3f] zeroed
    auto st = StoreDisps(NewBytesAt(0x54f3bb), true);
    std::sort(st.begin(), st.end());
    Expect((st == std::vector<uint32_t>{0x20, 0x24, 0x30, 0x34, 0x38, 0x3c}), "BubbleTrouble stack: the cave adds [esp+0x30..0x3f]; 0x28/0x2c stay in place");
    // ParticleEmitter: rep stosd of 32 dwords at +0x188, eax untouched
    const auto pe = NewBytesAt(0x5bf746);
    const uint8_t peWant[] = {0x57, 0x51, 0x8d, 0xbe, 0x88, 0x01, 0x00, 0x00, 0xb9, 0x20, 0x00, 0x00, 0x00, 0xf3, 0xab, 0x59, 0x5f};
    Expect(pe.size() == sizeof peWant && std::memcmp(pe.data(), peWant, sizeof peWant) == 0, "ParticleEmitter zeroing: rep stosd 32 dwords at +0x188");
    // every ParticleEmitter access moved: no new byte run still names disp32 +0x140
    ok = true;
    const uint8_t old140[4] = {0x40, 0x01, 0x00, 0x00};
    for (size_t i = 0; i < kEntitiesNumPuts; ++i)
        ok = ok && std::search(kEntitiesPuts[i].neu, kEntitiesPuts[i].neu + kEntitiesPuts[i].n, old140, old140 + 4) == kEntitiesPuts[i].neu + kEntitiesPuts[i].n;
    for (size_t i = 0; i < kEntitiesNumCaves; ++i)
        ok = ok && std::search(kEntitiesCaves[i].body, kEntitiesCaves[i].body + kEntitiesCaves[i].len, old140, old140 + 4) ==
                       kEntitiesCaves[i].body + kEntitiesCaves[i].len;
    Expect(ok, "no new byte run keeps ParticleEmitter +0x140");
    // never-patch: the scanner draw (16 compass marks, spike Q4.6)
    ok = true;
    for (const auto& c : kEntitiesChecks) ok = ok && !(c.addr >= 0x5f77e0 && c.addr < 0x5f7cf0);
    Expect(ok, "the scanner draw 0x5f77e0 is not touched");

    uint32_t inv[32] = {}, aip[32] = {}, aiw[32] = {}, sentry[32] = {};
    uint8_t aib[32] = {};
    FakeMem m;
    Load(m);
    for (const auto& c : kEntitiesChecks)
        for (int i = 0; i < c.n; ++i) m.img[c.addr + i] = c.orig[i];
    Patcher p(&m);
    p.Add(EngineSet(reinterpret_cast<uintptr_t>(inv), reinterpret_cast<uintptr_t>(aip), reinterpret_cast<uintptr_t>(aib),
                    reinterpret_cast<uintptr_t>(aiw)));
    p.Add(EntitiesSet(reinterpret_cast<uintptr_t>(sentry)));
    std::string why;
    Expect(p.Validate(&why), ("engine + entities validate (no shared byte): " + why).c_str());
    Patcher eng(&m);
    eng.Add(EngineSet(1, 2, 3, 4));
    Expect(p.Fnv() != eng.Fnv(), "the entities set changes the patch-set fnv");
    Expect(p.Apply(&why) && p.Applied(), ("apply engine + entities: " + why).c_str());
    ok = kEntitiesNumRelocs == 2;
    for (size_t i = 0; i < kEntitiesNumRelocs; ++i) {
        const auto& r = kEntitiesRelocs[i];
        uint8_t b[4];
        m.Read(reinterpret_cast<uintptr_t>(p.CaveAddr(1, r.cave)) + r.off, b, 4);
        ok = ok && r.cave >= 0 && U32(b) == reinterpret_cast<uintptr_t>(sentry);
    }
    Expect(ok, "NewSentryGun: both candidate accesses use Melange's u32[32]");
    auto boundsAre = [&](int mode) {
        for (size_t i = 0; i < kEntitiesNumBounds; ++i) {
            const auto& b = kEntitiesBounds[i];
            uint8_t cur[4];
            m.Read(b.field, cur, b.n);
            if (std::memcmp(cur, mode == 32 ? b.v32 : b.v16, b.n) != 0) return false;
        }
        return true;
    };
    Expect(boundsAre(16), "entities bounds hold 0x10 after apply");
    Expect(p.SetMode(32, &why) && boundsAre(32), "SetMode(32) switches the entities bounds");
    Expect(p.SetMode(16, &why) && boundsAre(16), "SetMode(16) puts them back");
    const Counts c = p.Count();
    printf("engine + entities: S %zu, B %zu, R %zu, caves %zu, checks %zu, fnv %08x\n", c.s, c.b, c.r, c.caves, c.checks, p.Fnv());
}

// engine + actors + entities: the three sets of one install share no byte and apply together.
static void TestAllSets() {
    using namespace w;
    uint32_t inv[32] = {}, aip[32] = {}, aiw[32] = {}, sentry[32] = {};
    uint8_t aib[32] = {};
    FakeMem m;
    Load(m);
    for (const auto& c : kEntitiesChecks)
        for (int i = 0; i < c.n; ++i) m.img[c.addr + i] = c.orig[i];
    Patcher p(&m);
    p.Add(EngineSet(reinterpret_cast<uintptr_t>(inv), reinterpret_cast<uintptr_t>(aip), reinterpret_cast<uintptr_t>(aib),
                    reinterpret_cast<uintptr_t>(aiw)));
    p.Add(ActorsSet());
    p.Add(EntitiesSet(reinterpret_cast<uintptr_t>(sentry)));
    std::string why;
    Expect(p.Validate(&why), ("engine + actors + entities validate: " + why).c_str());
    Expect(p.Apply(&why) && p.SetMode(32, &why) && p.SetMode(16, &why), ("engine + actors + entities apply and switch: " + why).c_str());
    const Counts c = p.Count();
    printf("engine + actors + entities: S %zu, B %zu, R %zu, caves %zu, checks %zu, fnv %08x\n", c.s, c.b, c.r, c.caves, c.checks, p.Fnv());
}

static w::PatchSet BudgetsSet() {
    using namespace w;
    PatchSet b;
    b.name = "budgets";
    b.checks = kBudgetsChecks;
    b.nChecks = std::size(kBudgetsChecks);
    b.puts = kBudgetsPuts;
    b.nPuts = kBudgetsNumPuts;
    b.caves = kBudgetsCaves;
    b.nCaves = kBudgetsNumCaves;
    b.bounds = kBudgetsBounds;
    b.nBounds = kBudgetsNumBounds;
    b.relocs = kBudgetsRelocs;
    b.nRelocs = kBudgetsNumRelocs;
    b.tables = {reinterpret_cast<uintptr_t>(budgets::kTasksText), reinterpret_cast<uintptr_t>(budgets::kInterestsText),
                reinterpret_cast<uintptr_t>(budgets::kSpriteSetsText)};
    return b;
}

static void TestBudgets() {
    using namespace w;
    namespace B = w::budgets;
    // the table: three data pointers (Core.MaxTasks, MRS.MaxInterests, GRM.MaxSpriteSets), the interest fill cave, the
    // stats rows bound
    bool ok = kBudgetsNumRelocs == 3;
    const uint32_t props[3][2] = {{0x8539c4, 0}, {0x853964, 1}, {0x853984, 2}};
    for (const auto& pr : props) {
        bool found = false;
        for (size_t i = 0; i < kBudgetsNumRelocs; ++i)
            found = found || (kBudgetsRelocs[i].field == pr[0] && kBudgetsRelocs[i].cave < 0 && kBudgetsRelocs[i].table == pr[1] &&
                              kBudgetsRelocs[i].add16 == 0 && kBudgetsRelocs[i].add32 == 0);
        ok = ok && found;
    }
    Expect(ok, "budgets: the three property value pointers move to Melange's strings");
    Expect(std::strcmp(B::kTasksText, "1600") == 0 && std::atoi(B::kTasksText) == B::kTasks && std::strcmp(B::kInterestsText, "8192") == 0 &&
               std::atoi(B::kInterestsText) == B::kInterests && std::atoi(B::kSpriteSetsText) == B::kSpriteSets && B::kTasks <= 0x1000,
           "budgets: the values (1600 tasks: slots stay under the 0xfff handle mask; 8192 interests; 1000 sprite sets)");
    Expect(B::kOtherFirst == 273 && B::kVanillaOther == 527 && B::kOther == 1327, "budgets: other tasks 527 -> 1327 (services and logic unchanged)");
    Expect(kBudgetsNumBounds == 1 && kBudgetsBounds[0].addr == 0x615854 && kBudgetsBounds[0].n == 4 && kBudgetsBounds[0].v16[0] == 0x10 &&
               kBudgetsBounds[0].v32[0] == 0x20,
           "budgets: the StoredStats rows bound 0x615854 is 0x10 / 0x20");
    ok = true;
    for (const auto& b : kEngineBounds) ok = ok && b.addr != 0x618b80;
    Expect(ok, "engine: RoundStatsSummary 0x618b80 (4 award lines) is not a bound");
    const uint8_t fill[] = {0x8b, 0x45, 0xf8, 0x03, 0x05, 0x88, 0xd0, 0x96, 0x00, 0x2d, 0x00, 0x10, 0x00, 0x00, 0x8b, 0xc8,
                            0x2b, 0x0d, 0x88, 0xd0, 0x96, 0x00, 0x0f, 0x43, 0xc1, 0x6b, 0xc0, 0x14};
    Expect(kBudgetsNumCaves == 1 && kBudgetsCaves[0].site == 0x690874 && kBudgetsCaves[0].back == 0x69087a &&
               kBudgetsCaves[0].len == sizeof fill && std::memcmp(kBudgetsCaves[0].body, fill, sizeof fill) == 0,
           "budgets: the interest fill cave is (c + N - 4096) mod N, then the original imul");

    // the four sets together
    uint32_t inv[32] = {}, aip[32] = {}, aiw[32] = {}, sentry[32] = {};
    uint8_t aib[32] = {};
    FakeMem m;
    Load(m);
    for (const auto& c : kEntitiesChecks)
        for (int i = 0; i < c.n; ++i) m.img[c.addr + i] = c.orig[i];
    for (const auto& c : kBudgetsChecks)
        for (int i = 0; i < c.n; ++i) m.img[c.addr + i] = c.orig[i];
    Patcher p(&m);
    p.Add(EngineSet(reinterpret_cast<uintptr_t>(inv), reinterpret_cast<uintptr_t>(aip), reinterpret_cast<uintptr_t>(aib),
                    reinterpret_cast<uintptr_t>(aiw)));
    p.Add(ActorsSet());
    p.Add(EntitiesSet(reinterpret_cast<uintptr_t>(sentry)));
    Patcher three(&m);
    three.Add(EngineSet(1, 2, 3, 4));
    three.Add(ActorsSet());
    three.Add(EntitiesSet(5));
    p.Add(BudgetsSet());
    std::string why;
    Expect(p.Validate(&why), ("engine + actors + entities + budgets validate (no shared byte): " + why).c_str());
    Expect(p.Fnv() != three.Fnv(), "the budgets set changes the patch-set fnv");
    Expect(p.Apply(&why), ("apply the four sets: " + why).c_str());
    auto u32At = [&](uint32_t a) {
        uint8_t b[4] = {};
        m.Read(a, b, 4);
        return U32(b);
    };
    Expect(u32At(0x8539c4) == reinterpret_cast<uintptr_t>(B::kTasksText) && u32At(0x853964) == reinterpret_cast<uintptr_t>(B::kInterestsText) &&
               u32At(0x853984) == reinterpret_cast<uintptr_t>(B::kSpriteSetsText),
           "after apply the property table points at 1600 / 8192 / 1000");
    Expect(u32At(0x615858) == 0x10, "stats rows 16 after apply (16-mode)");
    Expect(p.SetMode(32, &why) && u32At(0x615858) == 0x20, "SetMode(32): stats rows 32");
    Expect(p.SetMode(16, &why) && u32At(0x615858) == 0x10, "SetMode(16): stats rows 16 again");
    p.Rollback();
    Expect(u32At(0x8539c4) == 0x85379c && u32At(0x853964) == 0x8538e0 && u32At(0x853984) == 0x85388c, "rollback restores the three pointers");

    // The task free list: vanilla (800) against 1600 under random create/kill runs. Every pop is vanilla's slot while
    // vanilla hands out free slots; the first time vanilla hands out a live slot (a double), 1600 hands out 800+.
    std::mt19937 rng(1077);
    int runs = 0, identicalRuns = 0, vanillaDoubles = 0, grownDoubles = 0, beyondWhenVanillaDoubled = 0, popsCompared = 0;
    for (int run = 0; run < 200; ++run) {
        B::TaskTableModel van(B::kVanillaTasks), big(B::kTasks);
        std::vector<int> liveV, liveB;   // "other" slots, same order
        std::vector<int> liveL;          // logic (both)
        const int cap = run < 150 ? B::kVanillaOther : B::kVanillaOther + 120;   // 50 runs push past 527
        bool same = true, vanillaDoubled = false;
        for (int step = 0; step < 4000; ++step) {
            const bool create = liveB.empty() || (static_cast<int>(liveB.size()) < cap && static_cast<int>(rng() % 100) < (run < 150 ? 55 : 75));
            if (rng() % 10 == 0) {   // a logic task now and then: its own list, unchanged
                if (liveL.size() < 150 && (liveL.empty() || rng() % 2)) {
                    bool f1, f2;
                    const int a = van.Pop(B::kCatLogic, &f1), b = big.Pop(B::kCatLogic, &f2);
                    same = same && a == b && f1 && f2;
                    liveL.push_back(a);
                } else if (!liveL.empty()) {
                    const size_t k = rng() % liveL.size();
                    van.Push(B::kCatLogic, liveL[k]);
                    big.Push(B::kCatLogic, liveL[k]);
                    liveL.erase(liveL.begin() + static_cast<long>(k));
                }
                continue;
            }
            if (create) {
                bool fv = true, fb = true;
                const int a = van.Pop(B::kCatOther, &fv), b = big.Pop(B::kCatOther, &fb);
                if (!fb) ++grownDoubles;
                if (!fv && !vanillaDoubled) {
                    vanillaDoubled = true;
                    ++vanillaDoubles;
                    beyondWhenVanillaDoubled += b >= B::kVanillaTasks ? 1 : 0;
                }
                if (!vanillaDoubled) {
                    ++popsCompared;
                    same = same && a == b;
                }
                liveV.push_back(a);
                liveB.push_back(b);
            } else {
                const size_t k = rng() % liveB.size();
                if (!vanillaDoubled) van.Push(B::kCatOther, liveV[k]);
                big.Push(B::kCatOther, liveB[k]);
                liveV.erase(liveV.begin() + static_cast<long>(k));
                liveB.erase(liveB.begin() + static_cast<long>(k));
            }
        }
        ++runs;
        identicalRuns += same ? 1 : 0;
    }
    printf("task model: %d runs, %d pops compared, %d identical until vanilla's first double, vanilla doubled in %d runs (1600 then gave 800+ in %d), "
           "1600 doubled %d times\n", runs, popsCompared, identicalRuns, vanillaDoubles, beyondWhenVanillaDoubled, grownDoubles);
    Expect(identicalRuns == runs && popsCompared > 100000, "1600 hands out vanilla's slot for every pop while vanilla's are all free");
    Expect(vanillaDoubles >= 40 && beyondWhenVanillaDoubled == vanillaDoubles && grownDoubles == 0,
           "past 527 live, vanilla hands out a live slot where 1600 hands out 800+ (and never a live one)");
    {
        // vanilla's end of list: popping the 527th other leaves the head on itself, the 528th pop is that live slot
        B::TaskTableModel v(B::kVanillaTasks);
        bool f = true;
        int last = -1;
        for (int i = 0; i < B::kVanillaOther; ++i) last = v.Pop(B::kCatOther, &f);
        const bool headSelf = v.head[B::kCatOther] == last && last == B::kVanillaTasks - 1;
        const int again = v.Pop(B::kCatOther, &f);
        Expect(headSelf && again == last && !f, "vanilla: the 528th other pop hands out slot 799 again (the hang's cause)");
    }

    // the interest fill: the first 4096 pops are vanilla's (4095 .. 0), then 8191 .. 4096; with n = 4096, vanilla's
    ok = true;
    std::vector<uint8_t> seen(B::kInterests, 0);
    for (uint32_t c = 0; c < static_cast<uint32_t>(B::kInterests); ++c) {
        const uint32_t idx = B::InterestFillIndex(c, B::kInterests);
        ok = ok && idx < static_cast<uint32_t>(B::kInterests) && !seen[idx];
        if (idx < static_cast<uint32_t>(B::kInterests)) seen[idx] = 1;
    }
    for (uint32_t k = 0; k < 4096; ++k) ok = ok && B::InterestFillIndex(B::kInterests - 1 - k, B::kInterests) == 4095 - k;
    for (uint32_t k = 0; k < 4096; ++k) ok = ok && B::InterestFillIndex(4095 - k, B::kInterests) == 8191 - k;
    for (uint32_t c = 0; c < 4096; ++c) ok = ok && B::InterestFillIndex(c, 4096) == c;
    Expect(ok, "interest fill: a permutation; pops 4095..0 first (vanilla's), then 8191..4096; identity for 4096");

    // telemetry events
    B::TaskStats ts;
    Expect(B::OnPop(ts, 3, 400, true, false) == B::TaskEvent::None && ts.live[3] == 1 && ts.peak[3] == 1, "pop: live and peak");
    Expect(B::OnPop(ts, 3, 800, true, false) == B::TaskEvent::FirstBeyondVanilla && ts.beyondVanilla == 1 && ts.firstBeyondSlot == 800,
           "pop of slot 800: past vanilla, once");
    Expect(B::OnPop(ts, 3, 801, true, false) == B::TaskEvent::None && ts.beyondVanilla == 2, "the second past vanilla is counted, not logged");
    Expect(B::OnPop(ts, 3, 1599, true, true) == B::TaskEvent::LastFree && ts.lastFree == 1, "the last free slot");
    Expect(B::OnPop(ts, 3, 1599, false, true) == B::TaskEvent::Double && ts.doubles == 1, "a slot that was not free: a double");
    B::OnFree(ts, 3);
    Expect(ts.live[3] == 4 && ts.peak[3] == 5, "free: live down, peak kept");
    B::ResetMatch(ts);
    Expect(ts.matchPeak[3] == 4 && B::OnPop(ts, 3, 802, true, false) == B::TaskEvent::FirstBeyondVanilla, "a new match logs past-vanilla again");
}

int main() {
    TestState();
    TestTables();
    TestApply();
    TestActors();
    TestEntities();
    TestAllSets();
    TestBudgets();
    printf("w32_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
