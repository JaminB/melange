// The 32-worm layer without the game:
// - the state contract (w32_state.cpp): not ready, 16 slots, SetMode refuses until ready; ForTestsForce;
// - the generated engine table (engine_patches.inc): internal consistency (no overlap, every bound two-valued, caves
//   fit), and the Patcher over a fake image of #1077's bytes: verify, apply, the cave jumps and fix-ups, both modes,
//   the relocations, a tampered byte, rollback, the fnv.
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "teams/w32/patcher.h"
#include "teams/w32/w32.h"

namespace melange::teams::w32 {
namespace {
#include "teams/w32/engine_patches.inc"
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

static void Load(FakeMem& m) {
    for (const auto& c : w::kEngineChecks)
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

int main() {
    TestState();
    TestTables();
    TestApply();
    printf("w32_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
