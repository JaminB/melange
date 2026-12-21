// The 32-worm engine layer (Melange 0.20; docs/w32-re.md "Engine layer"): raises WormsMayhem.exe #1077's worm ceiling
// from 16 to 32 slots.
// - S (storage, always on from ASI start): the generated tables of tools/w32/gen_engine.py (engine_patches.inc) plus
//   three hooks: the WormManager's zeroing of its grown array, InitialiseWormPositions (the original in 16-mode, a
//   32-slot loop in 32-mode) and the Rm release (our Inventory/AIParams tables). At the first frame where the game's
//   containers are loaded, slots 18..31 get Worm.Data / Inventory.Worm / AIParams.Worm containers cloned from slot 17,
//   and slots 16..31 their resource handles.
// - S, the scene actor table (tools/w32/gen_actors.py, actors_patches.inc): WXSceneManagerService grows from 100 to
//   125 actor ids, order preserving, with three mid hooks: the ctor's stack fill (vanilla pop order), and the allocator
//   and free returns (free-id low-water, a warning under 8 free, an error at overflow; `[Teams] W32ActorLog=1` logs
//   every id, and installs only those two hooks when the layer is off, for the A/B comparison).
// - B (bounds, per match): SetMode(16|32) switches every loop and guard between the vanilla 16 and 32, on the main
//   thread, before the match loads (teams::OnFrozen, the level.test arm).
// - Entities (S + B, tools/w32/gen_entities.py, entities_patches.inc): the per-worm arrays of BubbleTrouble,
//   ParticleEmitter (poison) and NewSentryGun grow to 32, NewSentryGun's stack candidate list moves to g_sentry[32],
//   and the 0x5cc9d0 "no worm" sentinel follows the mode. [Teams] W32Trace=1 adds four logging mid hooks on them, and
//   three on AIService (each slot's CPU level, each CPU turn's thinking time).
// - Budgets (S + B, tools/w32/gen_budgets.py, budgets_patches.inc): Core.MaxTasks 800 -> 1600 (the task table's
//   "other" range; its free list stays vanilla's until vanilla would hand out a live slot), MRS.MaxInterests 4096 -> 8192
//   (vanilla's pop order first), GRM.MaxSpriteSets 300 -> 1000, and the StoredStats rows of RoundStats / MatchStats
//   follow the mode (16 / 32). Mid hooks on the task pop and free (per-category live count and peak, a slot past
//   vanilla's, a double hand-out), on KillTask's sibling walk (fail safe: a task missing from its parent's child list
//   ends the walk; vanilla loops forever) and on the stats reset (rows logged).
// [Teams] Worms32=0 installs nothing: Ready() stays false and a slots-32 document is acked w32_unavailable.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <safetyhook.hpp>

#include "core/config.h"
#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/mem.h"
#include "melange/jlog.h"
#include "melange/testcmd.h"
#include "melange/wormsign.h"
#include "teams/w32/actors.h"
#include "teams/w32/budgets.h"
#include "teams/w32/patcher.h"
#include "teams/w32/w32.h"
#include "teams/w32/w32_internal.h"
#include "tools/json_mini.h"
#include "weapons/engine.h"

namespace melange::teams::w32 {
namespace {
#include "teams/w32/engine_patches.inc"
#include "teams/w32/actors_patches.inc"
#include "teams/w32/entities_patches.inc"
#include "teams/w32/budgets_patches.inc"

namespace eng = melange::weapons::engine;

constexpr uintptr_t kWormTable = 0x95b4a8;               // Worm.Data handles [16], grown in place into 0x95b4e8[16]
constexpr uintptr_t kInvOld = 0x95b548, kAipOld = 0x95b5a8;   // Inventory.Worm / AIParams.Worm handles [16]
constexpr uintptr_t kAiwOld = 0x956048, kAibOld = 0x956088;   // AI u32[16] / u8[16]
constexpr uintptr_t kMgr = 0x95fe18;                      // WXWormManagerService*
constexpr uintptr_t kMgrArr = 0x1f0;                      // m_pLogicalWorm's new place
constexpr uintptr_t kAccessor = 0x50bdf0;                 // cdecl Worm.Data accessor (slot) -> WormDataContainer*
constexpr uintptr_t kActive = 0x124;                      // WormDataContainer: Active (byte)
constexpr uintptr_t kScene = 0x961870;                    // WXSceneManagerService*
constexpr uintptr_t kActCtorHook = 0x60e8e0, kActAllocHook = 0x60c08b, kActFreeHook = 0x60c0c0;
constexpr uintptr_t kCore = 0x96d030;                     // Core (task manager owner): +0x14 the task table, +0x1c current
constexpr uintptr_t kMrs = 0x96d090;                      // MessageRegistrationService*
constexpr uintptr_t kSpriteSetCap = 0x970408;             // GRM sprite-set pool size (u16), 0 until the GRM starts
constexpr uintptr_t kTaskPopHook = 0x68e093, kTaskFreeHook = 0x68e3a7, kTaskWalkHook = 0x68e2e9, kTaskWalkSkip = 0x68e320;
constexpr uintptr_t kStatsResetHook = 0x615750, kStatsRows = 0x615858;   // PersistStatsStorage reset; its row count (imm32)

alignas(16) uint32_t g_inv[kMaxSlots] = {};
alignas(16) uint32_t g_aip[kMaxSlots] = {};
alignas(16) uint32_t g_aiw[kMaxSlots] = {};
alignas(16) uint8_t g_aib[kMaxSlots] = {};
alignas(16) uint32_t g_sentry[kMaxSlots] = {};   // NewSentryGun 0x56c440's candidate list (was a stack u32[16])

// Entity offsets after the entities set (docs/w32-re.md "Entities layer").
constexpr uintptr_t kBubbleArr = 0xa8;        // BubbleTroubleLogicEntity: u8[32] "worm is in the bubble"
constexpr uintptr_t kEmitterArr = 0x188;      // ParticleEmitterLogicEntity: u32[32] poison cool-down end
constexpr uintptr_t kSentryPos = 0xbc;        // NewSentryGunLogicEntity: vec3[32] last seen worm positions
constexpr uintptr_t kWormFlags = 0xec;        // WormDataContainer: flags (8 = inside a bubble)
constexpr uintptr_t kPoison = 0x10c, kPendingPoison = 0x110;   // WormDataContainer: Poison, PendingPoison (bytes)

struct GameMem final : CodeMem {
    bool Read(uintptr_t a, void* out, size_t n) override { return mem::SafeRead(a, out, n); }
    bool Write(uintptr_t a, const void* d, size_t n) override { return mem::Write(a, d, n); }
    uint8_t* AllocExec(size_t n) override {
        return static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    }
    void Flush() override { FlushInstructionCache(GetCurrentProcess(), nullptr, 0); }
};
GameMem g_mem;
Patcher g_p(&g_mem);

bool g_installed = false, g_off = false, g_applied = false, g_second = false;
std::string g_why;                 // why the layer is not ready
int g_made[3] = {}, g_handles = 0, g_secondTries = 0;
bool g_blank = false;   // kBlankWorm made at boot (before any match, so a pristine clone of Worm.Data17)
int g_switches = 0, g_refused = 0;
SafetyHookMid g_zero;
SafetyHookInline g_initPos, g_release;
SafetyHookMid g_actCtor, g_actAlloc, g_actFree;

template <class T>
T Rd(uintptr_t a) {
    T v{};
    mem::SafeRead(a, &v, sizeof(T));
    return v;
}

uintptr_t RawAcc(uint32_t i) {
    __try {
        return reinterpret_cast<uintptr_t(__cdecl*)(uint32_t)>(kAccessor)(i);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ---- [Teams] W32Trace=1: logging mid hooks on the entity sites (test evidence; off by default)
struct Trace {
    int bubble = 0, bubbleHigh = 0;              // in-bubble array changes; changes with a slot 16+ inside
    int poison = 0, poisonHigh = 0, clobber = 0; // poison writes; to slots 16+; ones that changed the emitter's +0x180/+0x184
    int sentry = 0, sentryHigh = 0;              // target picks; picks with a slot 16+ among the candidates
    int lastBubbleSlot = -1, lastPoisonSlot = -1, lastSentryPick = -1;
    // AIService (gt-w32-ai): the AIParams loop of 0x4b3820 (slots visited, set to a CPU level, of them 16+), the CPU
    // turns' thinking (started, finished, of them 16+) and the last / longest thinking time
    int aiSlots = 0, aiSet = 0, aiSetHigh = 0, aiThink = 0, aiDone = 0, aiDoneHigh = 0;
    int aiLastWorm = -1;
    double aiLastMs = -1, aiMaxMs = -1;
} g_tr;
bool g_trace = false;
SafetyHookMid g_trHooks[7];
struct {
    int worm = -1, team = -1;
    LARGE_INTEGER t0{};
    bool open = false;
} g_trAi;
struct {
    uintptr_t self;
    uint32_t slot, m180, m184;
} g_trPre;
uint8_t g_trBubbleLast[kMaxSlots] = {};

std::string SlotList(const uint8_t* on, int n) {
    std::string s;
    for (int i = 0; i < n; ++i)
        if (on[i]) s += (s.empty() ? "" : ",") + std::to_string(i);
    return s;
}

void TraceBubble(SafetyHookContext& c) {
    uint8_t in[kMaxSlots] = {};
    if (!mem::SafeRead(c.edi + kBubbleArr, in, sizeof in) || std::memcmp(in, g_trBubbleLast, sizeof in) == 0) return;
    std::memcpy(g_trBubbleLast, in, sizeof in);
    ++g_tr.bubble;
    bool high = false;
    for (int i = 16; i < kMaxSlots; ++i)
        if (in[i]) {
            high = true;
            g_tr.lastBubbleSlot = i;
        }
    g_tr.bubbleHigh += high ? 1 : 0;
    LOG_INFO("[w32] trace bubble %08x in=[%s]", static_cast<unsigned>(c.edi), SlotList(in, kMaxSlots).c_str());
}

void TracePoisonPre(SafetyHookContext& c) {
    g_trPre = {c.ebp, c.edx, Rd<uint32_t>(c.ebp + 0x180), Rd<uint32_t>(c.ebp + 0x184)};
}

void TracePoisonPost(SafetyHookContext& c) {
    if (c.ebp != g_trPre.self) return;
    const uint32_t slot = g_trPre.slot, m180 = Rd<uint32_t>(c.ebp + 0x180), m184 = Rd<uint32_t>(c.ebp + 0x184);
    const bool clob = m180 != g_trPre.m180 || m184 != g_trPre.m184;
    ++g_tr.poison;
    g_tr.poisonHigh += slot >= 16 ? 1 : 0;
    g_tr.clobber += clob ? 1 : 0;
    g_tr.lastPoisonSlot = static_cast<int>(slot);
    LOG_INFO("[w32] trace poison emitter %08x slot %u cooldown %u; +0x180 %08x -> %08x, +0x184 %08x -> %08x%s",
             static_cast<unsigned>(c.ebp), slot, slot < 32 ? Rd<uint32_t>(c.ebp + kEmitterArr + 4 * slot) : 0, g_trPre.m180, m180,
             g_trPre.m184, m184, clob ? " CLOBBERED" : "");
}

void TraceSentry(SafetyHookContext& c) {
    const uint32_t n = c.esi;
    if (n == 0 || n > static_cast<uint32_t>(kMaxSlots)) return;
    std::string cand;
    bool high = false;
    for (uint32_t i = 0; i < n; ++i) {
        cand += (i ? "," : "") + std::to_string(g_sentry[i]);
        high = high || g_sentry[i] >= 16;
    }
    const uint32_t pick = g_sentry[(c.eax >> 17) % n];
    int known = 0;   // slots 16..31 with a stored position
    for (int i = 16; i < kMaxSlots; ++i) {
        float v[3] = {};
        mem::SafeRead(c.ebx + kSentryPos + 12 * i, v, sizeof v);
        known += (v[0] != 0.0f || v[1] != 0.0f || v[2] != 0.0f) ? 1 : 0;
    }
    ++g_tr.sentry;
    g_tr.sentryHigh += high ? 1 : 0;
    g_tr.lastSentryPick = static_cast<int>(pick);
    LOG_INFO("[w32] trace sentry %08x candidates=[%s] pick %u; positions known for %d of slots 16-31", static_cast<unsigned>(c.ebx),
             cand.c_str(), pick, known);
}

// AIService 0x4b3820, the AIParams loop (at 0x4b39b4, before the 0x959ac4 test): edi = slot, esi = its team, bl = the
// team's CPU level (0 = human). The game formats "Worm '%s' (index %u, team %u) set to CPU%u" for a slot it gives a
// level (retail writes it to AIPlanLog.txt only under /AITEST), so the same fact is logged here, for every slot visited.
void TraceAiSlot(SafetyHookContext& c) {
    const uint32_t slot = c.edi, team = c.esi, level = c.ebx & 0xff;
    const bool forced = Rd<uint8_t>(0x959ac4) != 0 && level == 0;   // the all-CPU flag makes a level-0 slot CPU5
    const bool set = level != 0 || forced;
    ++g_tr.aiSlots;
    g_tr.aiSet += set ? 1 : 0;
    g_tr.aiSetHigh += set && slot >= 16 ? 1 : 0;
    if (set)
        LOG_INFO("[w32] trace ai: worm %u (team %u) set to CPU%u%s", slot, team, forced ? 5u : level, forced ? " (forced)" : "");
    else
        LOG_INFO("[w32] trace ai: worm %u (team %u) human", slot, team);
}

// FUN_004b2fe0 (thiscall, worm, team; the "Start a Default AI Turn" message), after its reset of the thinking state
// (at 0x4b2feb): [esp] = saved esi, [esp+4] = return, [esp+8] = worm, [esp+0xc] = team.
void TraceAiStart(SafetyHookContext& c) {
    g_trAi.worm = static_cast<int>(Rd<uint32_t>(c.esp + 8));
    g_trAi.team = static_cast<int>(Rd<uint32_t>(c.esp + 0xc));
    QueryPerformanceCounter(&g_trAi.t0);
    g_trAi.open = true;
    ++g_tr.aiThink;
    LOG_INFO("[w32] trace ai: think start worm %d (team %d) simT %u rng %08x", g_trAi.worm, g_trAi.team,
             melange::wormsign::LogicTimeMs(), Rd<uint32_t>(0x96d034));
}

// 0x4b3da0 at 0x4b3edc: the first frame the thinking state reads finished (+0x28 was 0, now 1; retail's "AIService:
// Thinking process has finished").
void TraceAiDone(SafetyHookContext&) {
    if (!g_trAi.open) return;
    g_trAi.open = false;
    LARGE_INTEGER t1{}, f{};
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&f);
    const double ms = f.QuadPart ? 1000.0 * static_cast<double>(t1.QuadPart - g_trAi.t0.QuadPart) / static_cast<double>(f.QuadPart) : -1;
    ++g_tr.aiDone;
    g_tr.aiDoneHigh += g_trAi.worm >= 16 ? 1 : 0;
    g_tr.aiLastWorm = g_trAi.worm;
    g_tr.aiLastMs = ms;
    g_tr.aiMaxMs = ms > g_tr.aiMaxMs ? ms : g_tr.aiMaxMs;
    LOG_INFO("[w32] trace ai: think done worm %d (team %d) in %.1f ms simT %u rng %08x", g_trAi.worm, g_trAi.team, ms,
             melange::wormsign::LogicTimeMs(), Rd<uint32_t>(0x96d034));
}

void InstallTrace() {
    struct Site {
        uintptr_t a;
        void (*fn)(SafetyHookContext&);
        const char* name;
    } sites[] = {{0x54f547, &TraceBubble, "bubble"}, {0x5beefe, &TracePoisonPre, "poison-pre"}, {0x5bef13, &TracePoisonPost, "poison-post"},
                 {0x56c51f, &TraceSentry, "sentry"}, {0x4b39b4, &TraceAiSlot, "ai-slot"}, {0x4b2feb, &TraceAiStart, "ai-start"},
                 {0x4b3edc, &TraceAiDone, "ai-done"}};
    // The AI sites are not in any patch set's checked ranges (adding them would change the patch-set fnv): their bytes
    // are checked here, and a site that differs gets no hook.
    const struct {
        uintptr_t a;
        uint8_t n, b[7];
    } aiBytes[] = {{0x4b39b4, 7, {0x80, 0x3d, 0xc4, 0x9a, 0x95, 0x00, 0x00}}, {0x4b2feb, 5, {0x32, 0xc0, 0x88, 0x46, 0x28}},
                   {0x4b3edc, 7, {0x83, 0x3d, 0xc0, 0x9a, 0x95, 0x00, 0x02}}};
    int ok = 0;
    for (size_t i = 0; i < std::size(sites); ++i) {
        bool bytesOk = true;
        for (const auto& e : aiBytes) {
            uint8_t now[7] = {};
            if (e.a == sites[i].a) bytesOk = mem::SafeRead(e.a, now, e.n) && std::memcmp(now, e.b, e.n) == 0;
        }
        if (!bytesOk) {
            LOG_ERROR("[w32] trace hook %s at %08x: unexpected bytes, not hooked", sites[i].name, static_cast<unsigned>(sites[i].a));
            continue;
        }
        auto h = safetyhook::MidHook::create(reinterpret_cast<void*>(sites[i].a), sites[i].fn);
        if (h) {
            g_trHooks[i] = std::move(*h);
            ++ok;
        } else {
            LOG_ERROR("[w32] trace hook %s at %08x failed", sites[i].name, static_cast<unsigned>(sites[i].a));
        }
    }
    g_trace = ok > 0;
    LOG_INFO("[w32] trace on ([Teams] W32Trace=1): %d of %d hooks (entities, AI)", ok, static_cast<int>(std::size(sites)));
}

// ---- InitialiseWormPositions 0x5b4db0 (__thiscall, no arguments). 32-mode: the same calls over 32 slots, in the
// original's order: 32 colliders built (eh-vector ctor 0x519c60), then per slot PlaceWormAtSpawnPoint 0x5b4180, the
// accessor, one sim RNG draw 0x68c015 (the original's debug value), the collider set-up d70(0), d30(1), cf0(radius),
// d10(pos+0x38), then the 32 dtors 0x519cc0.
using PlaceFn = void(__thiscall*)(uintptr_t, uint32_t);
using RngFn = uint32_t(__cdecl*)();
using ColFn = void(__thiscall*)(void*);
using ColI = void(__thiscall*)(void*, int);
using ColF = void(__thiscall*)(void*, float);
using ColP = void(__thiscall*)(void*, uintptr_t);

void __fastcall InitPositions(uintptr_t self, uintptr_t) {
    if (Mode() != 32) {
        g_initPos.thiscall<void>(self);
        return;
    }
    alignas(8) uint8_t col[kMaxSlots][8];
    for (auto& c : col) reinterpret_cast<ColFn>(0x519c60)(c);
    const float r = Rd<float>(0x85fdbc);
    for (uint32_t i = 0; i < static_cast<uint32_t>(kMaxSlots); ++i) {
        reinterpret_cast<PlaceFn>(0x5b4180)(self, i);
        const uintptr_t w = reinterpret_cast<uintptr_t(__cdecl*)(uint32_t)>(kAccessor)(i);
        reinterpret_cast<RngFn>(0x68c015)();
        reinterpret_cast<ColI>(0x519d70)(col[i], 0);
        reinterpret_cast<ColI>(0x519d30)(col[i], 1);
        reinterpret_cast<ColF>(0x519cf0)(col[i], r);
        reinterpret_cast<ColP>(0x519d10)(col[i], w + 0x38);
    }
    for (auto& c : col) reinterpret_cast<ColFn>(0x519cc0)(c);
}

// ---- Rm release 0x50b1f0 (cdecl, at shutdown): our Inventory/AIParams handle tables first, then the original (Worm.Data
// 0..31 in 0x95b4a8/0x95b4e8, the old tables, now all zero, and the rest).
void ReleaseTable(uint32_t* t) {
    for (int i = 0; i < kMaxSlots; ++i) {
        const uintptr_t h = t[i];
        t[i] = 0;
        if (!h) continue;
        __try {
            const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(h);
            reinterpret_cast<void(__stdcall*)(uintptr_t)>(*reinterpret_cast<const uintptr_t*>(vt + 8))(h);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}
ReleaseFn g_beforeRelease = nullptr;
void __cdecl Release() {
    if (g_beforeRelease) g_beforeRelease();
    ReleaseTable(g_inv);
    ReleaseTable(g_aip);
    g_release.call<void>();
}

// ---- the second pass: containers 18..31 (clones of slot 17) and the handles of slots 16..31
bool RawResolve(uintptr_t drm, uintptr_t fn, uintptr_t* xs, uintptr_t* out) {
    __try {
        reinterpret_cast<void(__stdcall*)(uintptr_t, uintptr_t*, uintptr_t*)>(fn)(drm, xs, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

int Ensure(const char* fmt, uintptr_t table, std::string* why) {
    char tmpl[40];
    snprintf(tmpl, sizeof tmpl, fmt, 17);
    const uintptr_t base = eng::Lookup(tmpl);
    if (!base) {
        *why += std::string(tmpl) + " not found; ";
        return 0;
    }
    const uintptr_t drm = eng::Drm();
    const uintptr_t fn = drm ? Rd<uintptr_t>(Rd<uintptr_t>(drm) + 0x74) : 0;
    int made = 0;
    for (int i = 16; i < kMaxSlots; ++i) {
        char n[40];
        snprintf(n, sizeof n, fmt, i);
        if (!eng::Lookup(n)) {
            const int hr = eng::AddResource(n, base, 0, 0);
            if (hr != 0 || !eng::Lookup(n)) {
                *why += std::string(n) + " AddResource " + std::to_string(hr) + "; ";
                continue;
            }
            ++made;
        }
        auto* slot = reinterpret_cast<uintptr_t*>(table + 4 * i);
        if (*slot == 0 && fn) {
            eng::XStr s(n);
            if (!RawResolve(drm, fn, &s.p, slot) || !*slot) *why += std::string(n) + " no handle; ";
        }
    }
    return made;
}

int CountHandles() {
    int n = 0;
    for (int i = 16; i < kMaxSlots; ++i)
        n += (Rd<uint32_t>(kWormTable + 4 * i) ? 1 : 0) + (g_inv[i] ? 1 : 0) + (g_aip[i] ? 1 : 0);
    return n;
}

// The blank worm container: made once, at boot only (OnFrame's first pass), so it holds Worm.Data17's untouched
// defaults. A late pass (mode 32 after a failed boot pass) does not make it: the set-up Lua then clears the fields itself.
void EnsureBlank() {
    if (g_blank) return;
    if (eng::Lookup(kBlankWorm)) { g_blank = true; return; }
    const uintptr_t base = eng::Lookup("Worm.Data17");
    if (!base) return;
    const int hr = eng::AddResource(kBlankWorm, base, 0, 0);
    g_blank = hr == 0 && eng::Lookup(kBlankWorm) != 0;
    if (!g_blank) LOG_WARN("[w32] %s not made (AddResource %d): 32-slot matches clear slots 16-31 field by field", kBlankWorm, hr);
}

bool SecondPass(const char* when) {
    std::string why;
    g_made[0] += Ensure("Worm.Data%.2d", kWormTable, &why);
    g_made[1] += Ensure("Inventory.Worm%.2d", reinterpret_cast<uintptr_t>(g_inv), &why);
    g_made[2] += Ensure("AIParams.Worm%.2d", reinterpret_cast<uintptr_t>(g_aip), &why);
    g_handles = CountHandles();
    const bool ok = g_handles == 3 * (kMaxSlots - 16);
    if (ok || g_secondTries == 0 || !why.empty())
        LOG_INFO("[w32] %s: containers made %d/%d/%d, handles for slots 16-31: %d of 48%s%s", when, g_made[0], g_made[1], g_made[2],
                 g_handles, why.empty() ? "" : "; ", why.c_str());
    return ok;
}

void OnFrame() {
    if (!g_applied || g_second) return;
    if (!eng::AppReady() || !g_inv[0] || !eng::Lookup("Worm.Data17")) return;
    if (g_secondTries > 0 && (events::FrameCount() % 60) != 0) return;
    EnsureBlank();
    if (SecondPass(g_secondTries == 0 ? "containers" : "containers (retry)")) {
        g_second = true;
        g_why.clear();
        internal::SetReady(true);
        LOG_INFO("[w32] ready: the engine can walk 32 worm slots (mode 16 until a match asks for 32)");
        jlog::Rec("w32", jlog::Level::Info, "ready").Int("handles", g_handles).Int("madeWorm", g_made[0]).Int("madeInv", g_made[1]).Int("madeAi", g_made[2]);
        return;
    }
    if (++g_secondTries >= 10) {
        g_second = true;   // give up
        g_why = "the containers or handles of slots 16-31 could not be made";
        LOG_ERROR("[w32] NOT ready: %s (%d of 48 handles): slots 32 is refused (w32_unavailable)", g_why.c_str(), g_handles);
        jlog::Rec("w32", jlog::Level::Error, "not_ready").Str("why", g_why).Int("handles", g_handles);
    }
}

// Active (+0x124) of Worm.Data 16..31 to 0: InitWorms (0x59afe1) resets only the slots of the mode it runs in.
int ClearHighActive() {
    int n = 0;
    for (uint32_t i = 16; i < static_cast<uint32_t>(kMaxSlots); ++i) {
        if (!Rd<uint32_t>(kWormTable + 4 * i)) continue;
        const uintptr_t w = RawAcc(i);
        if (w && Rd<uint8_t>(w + kActive)) {
            const uint8_t z = 0;
            if (mem::Write(w + kActive, &z, 1)) ++n;
        }
    }
    return n;
}

bool BackendSetMode(int slots) {
    const unsigned long mt = events::MainThreadId();
    if (mt && GetCurrentThreadId() != mt) {
        ++g_refused;
        LOG_ERROR("[w32] mode %d refused: called off the main thread (tid %lu)", slots, GetCurrentThreadId());
        return false;
    }
    if (slots == 32 && CountHandles() != 3 * (kMaxSlots - 16) && !SecondPass("containers (mode 32)")) {
        ++g_refused;
        LOG_ERROR("[w32] mode 32 refused: slots 16-31 have %d of 48 handles", g_handles);
        return false;
    }
    const int was = g_p.Mode();
    std::string why;
    if (!g_p.SetMode(slots, &why)) {
        ++g_refused;
        LOG_ERROR("[w32] mode %d refused: %s", slots, why.c_str());
        jlog::Rec("w32", jlog::Level::Error, "mode_refused").Int("slots", slots).Str("why", why);
        return false;
    }
    const int cleared = slots == 16 ? ClearHighActive() : 0;
    if (was != slots) {
        ++g_switches;
        const uintptr_t mgr = Rd<uintptr_t>(kMgr);
        LOG_INFO("[w32] mode %d -> %d (%zu bounds)%s%s", was, slots, static_cast<size_t>(g_p.Count().b),
                 cleared ? (", Active cleared on " + std::to_string(cleared) + " of slots 16-31").c_str() : "",
                 mgr ? " (a WormManager is live)" : "");
        jlog::Rec("w32", jlog::Level::Info, "mode").Int("from", was).Int("to", slots).Int("cleared", cleared).Bool("managerLive", mgr != 0);
    }
    return true;
}

// ---- the scene actor table: telemetry and the optional id log
actors::Stats g_act, g_actMatch;
bool g_actGrown = false;          // the actors set is applied (the grown layout)
bool g_actHooks = false;          // the alloc/free hooks are in
bool g_actLog = false;            // [Teams] W32ActorLog=1
uintptr_t g_actMgrSeen = 0;       // the WormManager the match low-water was reset for
uint64_t g_actSeq = 0;            // log events so far
int g_actBufN = 0;
std::string g_actBuf;

uintptr_t ActCountOff() { return g_actGrown ? actors::kCount : actors::kCountVanilla; }
int ActFreeIds(uintptr_t self) { return self ? static_cast<int>(Rd<int8_t>(self + ActCountOff())) + 1 : -1; }
int ActCap() { return g_actGrown ? actors::kIds : actors::kVanillaIds; }

void ActFlush() {
    if (!g_actBufN) return;
    LOG_INFO("[w32] actors log %llu:%s", static_cast<unsigned long long>(g_actSeq - g_actBufN), g_actBuf.c_str());
    g_actBuf.clear();
    g_actBufN = 0;
}
void ActLogEvent(const char* tok) {
    g_actBuf += ' ';
    g_actBuf += tok;
    ++g_actSeq;
    if (++g_actBufN >= 24) ActFlush();
}

void ActOnAlloc(uintptr_t self, int id, uint32_t type) {
    const int fr = ActFreeIds(self);
    const auto e1 = actors::OnAlloc(g_act, fr);
    const auto e2 = actors::OnAlloc(g_actMatch, fr);
    if (g_actLog) {
        char t[24];
        snprintf(t, sizeof t, "+%d/%u", id, type & 0xff);
        ActLogEvent(t);
    }
    if (e1 == actors::Event::Overflow || e2 == actors::Event::Overflow) {
        ActFlush();
        LOG_ERROR("[w32] actors EXHAUSTED: an actor (type %u) was allocated with no free id of %d (the game asserts; id %d is a "
                  "stray byte); overflows %d", type & 0xff, ActCap(), id, g_act.overflows);
        jlog::Rec("w32", jlog::Level::Error, "actors_exhausted").Int("cap", ActCap()).Int("id", id).Int("type", type & 0xff).Int("overflows", g_act.overflows);
    } else if (e2 == actors::Event::Low) {
        LOG_WARN("[w32] actors low: %d of %d ids free (match low-water %d)", fr, ActCap(), g_actMatch.lowWater);
        jlog::Rec("w32", jlog::Level::Warn, "actors_low").Int("free", fr).Int("cap", ActCap()).Int("lowWater", g_actMatch.lowWater);
    }
}

void ActOnFree(uintptr_t self, int id) {
    const int fr = ActFreeIds(self);
    actors::OnFree(g_act, fr);
    actors::OnFree(g_actMatch, fr);
    if (g_actLog) {
        char t[16];
        snprintf(t, sizeof t, "-%d", id);
        ActLogEvent(t);
    }
}

// 0x60c08b (the allocator's `pop esi; mov al,bl; pop ebx; ret 8`): bl = the id, esi = this + id*0x74, the arguments
// (name, type) at [esp+0xc] / [esp+0x10].
void ActAllocHook(SafetyHookContext& c) {
    const int id = static_cast<int8_t>(c.ebx & 0xff);
    const uintptr_t self = c.esi - static_cast<uintptr_t>(id * static_cast<int>(actors::kRecordSize));
    ActOnAlloc(self, id, Rd<uint32_t>(c.esp + 0x10));
}
// 0x60c0c0 (the free, after the flag clear): eax = the id (movsx), ecx = this.
void ActFreeHook(SafetyHookContext& c) { ActOnFree(c.ecx, static_cast<int8_t>(c.eax & 0xff)); }
// 0x60e8e0 (the ctor, after its 100-round stack loop): esi = this. The 125-id stack in vanilla pop order.
void ActCtorHook(SafetyHookContext& c) {
    auto* self = reinterpret_cast<uint8_t*>(c.esi);
    self[actors::kCount] = static_cast<uint8_t>(actors::FillStack(self + actors::kStack, self + actors::kFlags));
    LOG_INFO("[w32] scene actor table built: %d ids (stack in vanilla pop order: 99..0, then 124..100)", actors::kIds);
}

// ---- the engine's fixed pools next to the actor table (sweep-render 9.2, the spike's sampler): free-count low-water
// per match, read each frame; the task table (svc / logic / other slots) every 30 frames. Telemetry only.
struct PoolRd {
    const char* name;
    uintptr_t cap, free;   // u16 each
    int min;
    bool warned;
};
PoolRd g_pools[] = {{"mesh", 0x97000c, 0x970018, -1, false},       {"custom", 0x96edac, 0x96edb4, -1, false},
                    {"bitmap", 0x96eeb0, 0x96eea4, -1, false},     {"text", 0x96ff7c, 0x96ff70, -1, false},
                    {"spriteset", 0x970408, 0x970414, -1, false},  {"particleset", 0x9704c4, 0x9704d0, -1, false}};
int g_intMin = -1, g_taskNow[3] = {}, g_taskMax[3] = {}, g_taskCap = 0, g_taskLogged = 0;

int InterestsFree() {
    const uint32_t a = Rd<uint32_t>(0x96d0e4), b = Rd<uint32_t>(0x96d0e8);
    return b >= a && b - a < (1u << 20) ? static_cast<int>((b - a) >> 2) : -1;
}
void TaskCount(int out[3]) {
    out[0] = out[1] = out[2] = 0;
    const uintptr_t tm = Rd<uintptr_t>(0x96d030);
    const uintptr_t tbl = tm ? Rd<uintptr_t>(tm + 0x1c) : 0;
    const uintptr_t base = tbl ? Rd<uintptr_t>(tbl) : 0;
    const uint32_t cap = tbl ? Rd<uint16_t>(tbl + 0x16) : 0;
    if (!base || !cap || cap > 4096) return;
    g_taskCap = static_cast<int>(cap);
    static std::vector<uint8_t> buf;
    buf.resize(static_cast<size_t>(cap) * 0x24);
    if (!mem::SafeRead(base, buf.data(), buf.size())) return;
    for (uint32_t i = 0; i < cap; ++i) {
        const uint8_t* e = buf.data() + static_cast<size_t>(i) * 0x24;
        uint16_t ff;
        uint32_t h, obj;
        std::memcpy(&ff, e + 8, 2);
        std::memcpy(&h, e + 0x14, 4);
        std::memcpy(&obj, e + 0xc, 4);
        if (ff || (h & 0xfff) != i || !obj) continue;
        ++out[i < 81 ? 0 : i < 273 ? 1 : 2];
    }
}
// ---- budgets (budgets_patches.inc): the task table's exact per-category counts from the pop and free hooks, the
// sibling-walk fail safe, the stats rows.
budgets::TaskStats g_tasks;
bool g_budgets = false;                 // the budgets set is applied and its hooks are in
int g_statsResets = 0, g_statsRowsLast = -1;
uintptr_t g_statsLast = 0;
SafetyHookMid g_taskPop, g_taskFree, g_taskWalk, g_statsReset;
const char* const kCatName[4] = {"?", "service", "logic", "other"};

uintptr_t CurTaskTable() {
    const uintptr_t core = Rd<uintptr_t>(kCore);
    return core ? Rd<uintptr_t>(core + 0x1c) : 0;
}

// 0x68e093 (0x68e05a, after `head = entry.next`): [ebp-8] the entry, [ebp+8] the category, [ebp-0xc] the table.
void TaskPopHook(SafetyHookContext& c) {
    const uintptr_t table = Rd<uintptr_t>(c.ebp - 0xc);
    if (!table || table != CurTaskTable()) return;
    const int cat = Rd<int>(c.ebp + 8);
    const uintptr_t entry = Rd<uintptr_t>(c.ebp - 8), base = Rd<uintptr_t>(table);
    const int slot = entry >= base ? static_cast<int>((entry - base) / 0x24) : -1;
    const bool wasFree = Rd<uint16_t>(entry + 8) != 0;
    const bool listEnd = cat >= 1 && cat <= 3 && Rd<uint16_t>(table + 8 + 2 * cat) == static_cast<uint16_t>(slot);
    const int k = cat >= 1 && cat <= 3 ? cat : budgets::kCatOther;
    switch (budgets::OnPop(g_tasks, cat, slot, wasFree, listEnd)) {
    case budgets::TaskEvent::FirstBeyondVanilla:
        if (Mode() == 32) {
            LOG_INFO("[w32] task table: other slot %d in use (past vanilla's %d others: the grown range; %d live)", slot,
                     budgets::kVanillaOther, g_tasks.live[k]);
        } else {
            LOG_WARN("[w32] task table: other slot %d in use in a 16-slot match: vanilla's %d others are all taken (0.19 would hand "
                     "out a live slot here and hang); %d live", slot, budgets::kVanillaOther, g_tasks.live[k]);
        }
        jlog::Rec("w32", Mode() == 32 ? jlog::Level::Info : jlog::Level::Warn, "tasks_beyond_vanilla").Int("slot", slot)
            .Int("live", g_tasks.live[k]).Int("mode", Mode());
        break;
    case budgets::TaskEvent::LastFree:
        LOG_WARN("[w32] task table: the last free %s slot (%d) is in use (%d live); the next one would take a live slot", kCatName[k], slot,
                 g_tasks.live[k]);
        jlog::Rec("w32", jlog::Level::Warn, "tasks_last_free").Str("cat", kCatName[k]).Int("slot", slot).Int("live", g_tasks.live[k]);
        break;
    case budgets::TaskEvent::Double:
        LOG_ERROR("[w32] task table EXHAUSTED: %s slot %d handed out while in use (%d live; the game's own behaviour)", kCatName[k], slot,
                  g_tasks.live[k]);
        jlog::Rec("w32", jlog::Level::Error, "tasks_exhausted").Str("cat", kCatName[k]).Int("slot", slot).Int("doubles", g_tasks.doubles);
        break;
    default:
        break;
    }
}
// 0x68e3a7 (0x68e3a0, the free): [ebp+8] the entry, [ebp+0xc] the category, [ebp-4] the table.
void TaskFreeHook(SafetyHookContext& c) {
    const uintptr_t table = Rd<uintptr_t>(c.ebp - 4);
    if (!table || table != CurTaskTable()) return;
    budgets::OnFree(g_tasks, Rd<int>(c.ebp + 0xc));
}
// 0x68e2e9 (KillTask 0x68e18f, the walk for the task's left sibling): eax = the next sibling's slot, [ebp-4] the task's
// slot. A 0 (the end of the list) or a walk longer than any list means the task is not in its parent's child list: the
// vanilla loop never ends there. Skip the unlink (to 0x68e320, the free) and say so.
void TaskWalkHook(SafetyHookContext& c) {
    static uintptr_t lastEbp = 0;
    static uint16_t lastSelf = 0;
    static int steps = 0;
    const uint16_t self = Rd<uint16_t>(c.ebp - 4), nxt = static_cast<uint16_t>(c.eax & 0xffff);
    if (c.ebp != lastEbp || self != lastSelf) {
        lastEbp = c.ebp;
        lastSelf = self;
        steps = 0;
    }
    if (nxt != 0 && ++steps <= 0x1000) return;
    ++g_tasks.walkGuards;
    steps = 0;
    if (g_tasks.walkGuards <= 8)
        LOG_ERROR("[w32] task table: task slot %u is not in its parent's child list (%s); KillTask's unlink skipped (the game would loop "
                  "forever here); guards %d", self, nxt ? "a cycle" : "the list ended", g_tasks.walkGuards);
    jlog::Rec("w32", jlog::Level::Error, "tasks_walk_guard").Int("slot", self).Bool("cycle", nxt != 0).Int("guards", g_tasks.walkGuards);
    c.eip = kTaskWalkSkip;
}
// 0x615750 (PersistStatsStorage reset, vtable +0x38; [esp+4] = this): the rows it is about to build (the B at 0x615854).
void StatsResetHook(SafetyHookContext& c) {
    ++g_statsResets;
    g_statsLast = Rd<uintptr_t>(c.esp + 4);
    g_statsRowsLast = static_cast<int>(Rd<uint32_t>(kStatsRows));
    LOG_INFO("[w32] stats rows: storage %08x reset to %d worm rows (mode %d)", static_cast<unsigned>(g_statsLast), g_statsRowsLast, Mode());
}

std::string BudgetsJson() {
    jsonmini::Obj o;
    char b[160];
    const uintptr_t t = CurTaskTable();
    snprintf(b, sizeof b, "[%u,%u,%u]", t ? Rd<uint16_t>(t + 0x16) : 0, Rd<uint32_t>(0x96d088), Rd<uint16_t>(kSpriteSetCap));
    o.Bool("on", g_budgets).Raw("caps", b);   // task table entries, interests, sprite sets
    snprintf(b, sizeof b, "[%d,%d,%d]", g_tasks.live[1], g_tasks.live[2], g_tasks.live[3]);
    o.Raw("live", b);
    snprintf(b, sizeof b, "[%d,%d,%d]", g_tasks.peak[1], g_tasks.peak[2], g_tasks.peak[3]);
    o.Raw("peak", b);
    snprintf(b, sizeof b, "[%d,%d,%d]", g_tasks.matchPeak[1], g_tasks.matchPeak[2], g_tasks.matchPeak[3]);
    o.Raw("matchPeak", b);
    o.Int("pops", g_tasks.pops).Int("frees", g_tasks.frees).Int("beyondVanilla", g_tasks.beyondVanilla).Int("firstBeyondSlot", g_tasks.firstBeyondSlot)
        .Int("doubles", g_tasks.doubles).Int("lastFree", g_tasks.lastFree).Int("walkGuards", g_tasks.walkGuards)
        .Int("statsResets", g_statsResets).Int("statsRows", g_statsRowsLast);
    return o.End();
}

void PoolsReset() {
    budgets::ResetMatch(g_tasks);
    for (auto& p : g_pools) {
        p.min = Rd<uint16_t>(p.cap) ? Rd<uint16_t>(p.free) : -1;
        p.warned = false;
    }
    g_intMin = InterestsFree();
    for (int& m : g_taskMax) m = 0;
    g_taskLogged = 0;
}
void PoolsSample() {
    for (auto& p : g_pools) {
        if (!Rd<uint16_t>(p.cap)) continue;
        const int f = Rd<uint16_t>(p.free);
        if (p.min < 0 || f < p.min) p.min = f;
        if (f == 0 && !p.warned) {
            p.warned = true;
            LOG_WARN("[w32] pool %s exhausted (0 of %u free)", p.name, Rd<uint16_t>(p.cap));
            jlog::Rec("w32", jlog::Level::Warn, "pool_exhausted").Str("pool", p.name).Int("cap", Rd<uint16_t>(p.cap));
        }
    }
    const int i = InterestsFree();
    if (i >= 0 && (g_intMin < 0 || i < g_intMin)) g_intMin = i;
    if (events::FrameCount() % 30 == 0) {
        TaskCount(g_taskNow);
        for (int k = 0; k < 3; ++k) g_taskMax[k] = (std::max)(g_taskMax[k], g_taskNow[k]);
        // a trail before a stall: each new 32-step of the "other" task slots over 288 (of cap - 273)
        const int step = g_taskMax[2] / 32;
        if (g_taskMax[2] > 288 && step > g_taskLogged) {
            g_taskLogged = step;
            LOG_WARN("[w32] task table: other %d of %d (logic %d of 192); interests %d free; actors %d free", g_taskMax[2], g_taskCap - 273,
                     g_taskMax[1], InterestsFree(), ActFreeIds(Rd<uintptr_t>(kScene)));
        }
    }
}
std::string PoolsJson() {
    jsonmini::Obj o;
    for (const auto& p : g_pools) {
        char b[48];
        snprintf(b, sizeof b, "[%u,%u,%d]", Rd<uint16_t>(p.cap), Rd<uint16_t>(p.free), p.min);
        o.Raw(p.name, b);
    }
    char b[96];
    snprintf(b, sizeof b, "[%u,%d,%d]", Rd<uint32_t>(0x96d088), InterestsFree(), g_intMin);
    o.Raw("interests", b);
    snprintf(b, sizeof b, "[%d,%d,%d,%d,%d,%d,%d]", g_taskNow[0], g_taskNow[1], g_taskNow[2], g_taskMax[0], g_taskMax[1], g_taskMax[2], g_taskCap);
    o.Raw("tasks", b);
    return o.End();
}

// Once per frame: the log flush, the pool sample, and the match low-water reset when a new WormManager appears.
void ActFrame() {
    if (!g_actHooks) return;
    ActFlush();
    PoolsSample();
    const uintptr_t mgr = Rd<uintptr_t>(kMgr);
    if (mgr && mgr != g_actMgrSeen) {
        g_actMgrSeen = mgr;
        g_actMatch.freeNow = ActFreeIds(Rd<uintptr_t>(kScene));
        actors::ResetLowWater(g_actMatch);
        PoolsReset();
        LOG_INFO("[w32] actors at the match load: %d of %d free (boot low-water %d)", g_actMatch.freeNow, ActCap(), g_act.lowWater);
    } else if (!mgr) {
        g_actMgrSeen = 0;
    }
}

std::string ActorsJson() {
    const uintptr_t sc = Rd<uintptr_t>(kScene);
    jsonmini::Obj a;
    a.Int("cap", ActCap()).Int("free", ActFreeIds(sc)).Int("lowWater", g_actMatch.lowWater).Int("bootLowWater", g_act.lowWater)
        .Int("allocs", g_act.allocs).Int("frees", g_act.frees).Int("overflows", g_act.overflows).Bool("grown", g_actGrown)
        .Bool("hooks", g_actHooks).Bool("log", g_actLog);
    return a.End();
}

// The two telemetry hooks alone (the layer is off): only when [Teams] W32ActorLog=1, and only over #1077's bytes.
void InstallActorLogOnly() {
    for (const auto& ck : kActorsChecks) {
        if (ck.addr != kActAllocHook && ck.addr != kActFreeHook) continue;
        uint8_t cur[kW32MaxOrig] = {};
        if (!mem::SafeRead(ck.addr, cur, ck.n) || std::memcmp(cur, ck.orig, ck.n) != 0) {
            LOG_ERROR("[w32] actor log: bytes at %08x differ from #1077; not installed", static_cast<unsigned>(ck.addr));
            return;
        }
    }
    auto al = safetyhook::MidHook::create(reinterpret_cast<void*>(kActAllocHook), &ActAllocHook);
    auto fr = safetyhook::MidHook::create(reinterpret_cast<void*>(kActFreeHook), &ActFreeHook);
    if (!al || !fr) {
        LOG_ERROR("[w32] actor log: a hook failed; not installed");
        return;
    }
    g_actAlloc = std::move(*al);
    g_actFree = std::move(*fr);
    g_actHooks = true;
    events::Subscribe(events::Event::Frame, [] { ActFrame(); });
    LOG_INFO("[w32] actor log on ([Teams] W32ActorLog=1), vanilla table (%d ids)", actors::kVanillaIds);
}

int32_t ActiveWormIndex();

std::string StatusJson() {
    const Counts c = g_p.Count();
    jsonmini::Obj sites;
    sites.Int("s", static_cast<long long>(c.s)).Int("b", static_cast<long long>(c.b)).Int("r", static_cast<long long>(c.r))
        .Int("caves", static_cast<long long>(c.caves)).Int("checks", static_cast<long long>(c.checks));
    jsonmini::Obj made;
    made.Int("worm", g_made[0]).Int("inventory", g_made[1]).Int("ai", g_made[2]).Bool("blank", g_blank);
    char fnv[16];
    snprintf(fnv, sizeof fnv, "%08x", static_cast<unsigned>(g_p.Fnv()));
    // per slot: Active (mask), team digit (or '-' without a container), health
    int active16 = 0, active = 0;
    uint32_t mask = 0;
    std::string teams, health, poison, bubble;
    for (uint32_t i = 0; i < static_cast<uint32_t>(kMaxSlots); ++i) {
        const uintptr_t w = Rd<uint32_t>(kWormTable + 4 * i) ? RawAcc(i) : 0;
        const bool on = w && Rd<uint8_t>(w + kActive);
        if (on) {
            mask |= 1u << i;
            ++active;
            active16 += i >= 16 ? 1 : 0;
        }
        teams += w ? static_cast<char>('0' + (Rd<uint8_t>(w + 0x127) & 7)) : '-';
        if (i) health += ',';
        health += std::to_string(w ? Rd<uint16_t>(w + 0x11e) : 0);
        // per slot: '-' none, 'P' poisoned, 'p' poison pending; bubble: 'B' inside a bubble
        poison += !w ? '-' : Rd<uint8_t>(w + kPoison) ? 'P' : Rd<uint8_t>(w + kPendingPoison) ? 'p' : '.';
        bubble += !w ? '-' : (Rd<uint32_t>(w + kWormFlags) & 8) ? 'B' : '.';
    }
    char maskTxt[16];
    snprintf(maskTxt, sizeof maskTxt, "%08x", static_cast<unsigned>(mask));
    const uintptr_t mgr = Rd<uintptr_t>(kMgr);
    jsonmini::Obj tr;
    tr.Bool("on", g_trace).Int("bubble", g_tr.bubble).Int("bubbleHigh", g_tr.bubbleHigh).Int("lastBubbleSlot", g_tr.lastBubbleSlot)
        .Int("poison", g_tr.poison).Int("poisonHigh", g_tr.poisonHigh).Int("clobber", g_tr.clobber).Int("lastPoisonSlot", g_tr.lastPoisonSlot)
        .Int("sentry", g_tr.sentry).Int("sentryHigh", g_tr.sentryHigh).Int("lastSentryPick", g_tr.lastSentryPick)
        .Int("aiSlots", g_tr.aiSlots).Int("aiSet", g_tr.aiSet).Int("aiSetHigh", g_tr.aiSetHigh).Int("aiThink", g_tr.aiThink)
        .Int("aiDone", g_tr.aiDone).Int("aiDoneHigh", g_tr.aiDoneHigh).Int("aiLastWorm", g_tr.aiLastWorm)
        .Int("aiLastMs", static_cast<long long>(g_tr.aiLastMs)).Int("aiMaxMs", static_cast<long long>(g_tr.aiMaxMs));
    jsonmini::Obj o;
    o.Bool("ready", Ready()).Int("mode", Mode()).Bool("installed", g_applied).Bool("off", g_off).Str("why", g_why)
        .Raw("sites", sites.End()).Str("fnv", fnv).Raw("containers", made.End()).Int("handles", CountHandles())
        .Int("active", active).Int("active16plus", active16).Str("activeMask", maskTxt).Str("teams", teams).Raw("health", "[" + health + "]")
        .Str("poison", poison).Str("bubble", bubble)
        .Int("activeWorm", ActiveWormIndex()).Int("switches", g_switches).Int("refused", g_refused).Bool("managerLive", mgr != 0)
        .Raw("trace", tr.End()).Raw("actors", ActorsJson()).Raw("pools", PoolsJson()).Raw("budgets", BudgetsJson());
    return o.End();
}

// The game's "ActiveWormIndex" data value (get-int-by-name 0x50b790, as gameplay/worm_anchor.cpp reads it); -1 outside a match.
int32_t ActiveWormIndex() {
    const char* n = "ActiveWormIndex";
    int32_t v = -1;
    __try {
        reinterpret_cast<void(__cdecl*)(const char**, int32_t*)>(0x50b790)(&n, &v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return v;
}

bool VerbStatus(std::string_view, void*) {
    LOG_INFO("[w32] status %s", StatusJson().c_str());
    return true;
}

void Refuse(const std::string& why) {
    g_why = why;
    LOG_ERROR("[w32] NOT installed: %s; slots 32 is refused here (w32_unavailable)", why.c_str());
    jlog::Rec("w32", jlog::Level::Error, "not_installed").Str("why", why);
}

// Moves 16 entries of an old table into ours (the Rm init or the AI init ran before the install) and zeroes the old.
template <class T>
bool Take(uintptr_t old, T* ours, bool zeroOld) {
    bool any = false;
    for (int i = 0; i < 16; ++i) {
        T v{};
        mem::SafeRead(old + sizeof(T) * i, &v, sizeof v);
        if (!zeroOld) ours[i] = v;
        any = any || v != 0;
    }
    if (zeroOld && any) {
        T z[16] = {};
        mem::Write(old, z, sizeof z);
    }
    return any;
}
}  // namespace

void SetBeforeRelease(ReleaseFn fn) { g_beforeRelease = fn; }
bool ReleaseHooked() { return g_applied && static_cast<bool>(g_release); }

void Install() {
    if (g_installed) return;
    g_installed = true;
    testcmd::Register("teams.w32", &VerbStatus);
    config::EnsureKey("Teams", "Worms32", "1");
    g_actLog = config::GetBool("Teams", "W32ActorLog", false);
    if (!config::GetBool("Teams", "Worms32", true)) {
        g_off = true;
        g_why = "off ([Teams] Worms32=0)";
        LOG_INFO("[w32] off ([Teams] Worms32=0): nothing installed; a slots-32 document is acked w32_unavailable");
        if (g_actLog && game::IsKnownBuild()) InstallActorLogOnly();
        return;
    }
    if (!game::IsKnownBuild()) {
        Refuse("not build #1077");
        return;
    }
    if (Rd<uintptr_t>(kMgr) != 0) {
        Refuse("a WormManager already exists (the ASI loaded late)");
        return;
    }
    if (Rd<uintptr_t>(kScene) != 0) {
        Refuse("the scene manager already exists (the ASI loaded late): its actor table cannot grow");
        return;
    }
    // The budgets are read once, when Core, the MRS and the GRM start: too late once those exist.
    if (Rd<uintptr_t>(kCore) != 0 && Rd<uintptr_t>(Rd<uintptr_t>(kCore) + 0x14) != 0) {
        Refuse("the task table already exists (the ASI loaded late): Core.MaxTasks cannot grow");
        return;
    }
    if (Rd<uintptr_t>(kMrs) != 0 || Rd<uint16_t>(kSpriteSetCap) != 0) {
        Refuse("the message service or the sprite-set pool already exists (the ASI loaded late): their budgets cannot grow");
        return;
    }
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
    // engine_patches.inc tables: 0 = inv, 1 = aip, 2 = aib, 3 = aiw
    e.tables = {reinterpret_cast<uintptr_t>(g_inv), reinterpret_cast<uintptr_t>(g_aip), reinterpret_cast<uintptr_t>(g_aib),
                reinterpret_cast<uintptr_t>(g_aiw)};
    g_p.Add(std::move(e));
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
    g_p.Add(std::move(a));
    PatchSet en;
    en.name = "entities";
    en.checks = kEntitiesChecks;
    en.nChecks = std::size(kEntitiesChecks);
    en.puts = kEntitiesPuts;
    en.nPuts = kEntitiesNumPuts;
    en.caves = kEntitiesCaves;
    en.nCaves = kEntitiesNumCaves;
    en.bounds = kEntitiesBounds;
    en.nBounds = kEntitiesNumBounds;
    en.relocs = kEntitiesRelocs;
    en.nRelocs = kEntitiesNumRelocs;
    // entities_patches.inc tables: 0 = sentry
    en.tables = {reinterpret_cast<uintptr_t>(g_sentry)};
    g_p.Add(std::move(en));
    PatchSet bu;
    bu.name = "budgets";
    bu.checks = kBudgetsChecks;
    bu.nChecks = std::size(kBudgetsChecks);
    bu.puts = kBudgetsPuts;
    bu.nPuts = kBudgetsNumPuts;
    bu.caves = kBudgetsCaves;
    bu.nCaves = kBudgetsNumCaves;
    bu.bounds = kBudgetsBounds;
    bu.nBounds = kBudgetsNumBounds;
    bu.relocs = kBudgetsRelocs;
    bu.nRelocs = kBudgetsNumRelocs;
    // budgets_patches.inc tables: 0 = max_tasks, 1 = max_interests, 2 = max_spritesets (the property values)
    bu.tables = {reinterpret_cast<uintptr_t>(budgets::kTasksText), reinterpret_cast<uintptr_t>(budgets::kInterestsText),
                 reinterpret_cast<uintptr_t>(budgets::kSpriteSetsText)};
    g_p.Add(std::move(bu));
    // Tables the game may have filled before the install (it normally has not): copied now, the old ones zeroed after.
    const bool hadInv = Take<uint32_t>(kInvOld, g_inv, false), hadAip = Take<uint32_t>(kAipOld, g_aip, false);
    const bool hadAiw = Take<uint32_t>(kAiwOld, g_aiw, false), hadAib = Take<uint8_t>(kAibOld, g_aib, false);
    std::string why;
    if (!g_p.Apply(&why)) {
        Refuse(why);
        return;
    }
    auto z = safetyhook::MidHook::create(reinterpret_cast<void*>(0x5b51db), [](SafetyHookContext& c) {
        std::memset(reinterpret_cast<void*>(c.esi + kMgrArr), 0, 4 * kMaxSlots);
    });
    auto ip = safetyhook::InlineHook::create(reinterpret_cast<void*>(0x5b4db0), reinterpret_cast<void*>(&InitPositions));
    auto rl = safetyhook::InlineHook::create(reinterpret_cast<void*>(0x50b1f0), reinterpret_cast<void*>(&Release));
    auto ac = safetyhook::MidHook::create(reinterpret_cast<void*>(kActCtorHook), &ActCtorHook);
    auto aa = safetyhook::MidHook::create(reinterpret_cast<void*>(kActAllocHook), &ActAllocHook);
    auto af = safetyhook::MidHook::create(reinterpret_cast<void*>(kActFreeHook), &ActFreeHook);
    auto tp = safetyhook::MidHook::create(reinterpret_cast<void*>(kTaskPopHook), &TaskPopHook);
    auto tf = safetyhook::MidHook::create(reinterpret_cast<void*>(kTaskFreeHook), &TaskFreeHook);
    auto tw = safetyhook::MidHook::create(reinterpret_cast<void*>(kTaskWalkHook), &TaskWalkHook);
    auto sr = safetyhook::MidHook::create(reinterpret_cast<void*>(kStatsResetHook), &StatsResetHook);
    if (!z || !ip || !rl || !ac || !aa || !af || !tp || !tf || !tw || !sr) {
        const std::string what = std::string("a hook failed (zero ") + (z ? "ok" : "failed") + ", positions " + (ip ? "ok" : "failed") +
                                 ", release " + (rl ? "ok" : "failed") + ", actor ctor " + (ac ? "ok" : "failed") + ", actor alloc " +
                                 (aa ? "ok" : "failed") + ", actor free " + (af ? "ok" : "failed") + ", task pop " + (tp ? "ok" : "failed") +
                                 ", task free " + (tf ? "ok" : "failed") + ", task walk " + (tw ? "ok" : "failed") + ", stats reset " +
                                 (sr ? "ok" : "failed") + "); every patch was put back";
        g_p.Rollback();   // the hooks that were made unhook themselves when they go out of scope (no shared bytes)
        Refuse(what);
        return;
    }
    g_zero = std::move(*z);
    g_initPos = std::move(*ip);
    g_release = std::move(*rl);
    g_actCtor = std::move(*ac);
    g_actAlloc = std::move(*aa);
    g_actFree = std::move(*af);
    g_taskPop = std::move(*tp);
    g_taskFree = std::move(*tf);
    g_taskWalk = std::move(*tw);
    g_statsReset = std::move(*sr);
    g_budgets = true;
    g_actGrown = true;
    g_actHooks = true;
    if (hadInv) Take<uint32_t>(kInvOld, g_inv, true);
    if (hadAip) Take<uint32_t>(kAipOld, g_aip, true);
    if (hadAiw) Take<uint32_t>(kAiwOld, g_aiw, true);
    if (hadAib) Take<uint8_t>(kAibOld, g_aib, true);
    g_applied = true;
    if (config::GetBool("Teams", "W32Trace", false)) InstallTrace();
    g_why = "waiting for the game's containers (boot)";
    internal::SetPatchSetFnv(g_p.Fnv());
    internal::SetBackend(&BackendSetMode);
    events::Subscribe(events::Event::Frame, [] {
        OnFrame();
        ActFrame();
    });
    const Counts c = g_p.Count();
    LOG_INFO("[w32] installed: S %zu (%zu caves), B %zu, R %zu, %zu checked ranges, fnv %08x; WormManager 0x1f0 -> 0x270; scene actor "
             "table %d -> %d ids (0x3084 -> 0x3c74)%s; entities BubbleTrouble 0xa8 -> 0xc8, ParticleEmitter 0x188 -> 0x208, NewSentryGun "
             "0x17c -> 0x23c; budgets Core.MaxTasks %d -> %s, MRS.MaxInterests %d -> %s, GRM.MaxSpriteSets %d -> %s, stats rows 16/32; "
             "hooks: zeroing, InitialiseWormPositions, Rm release, actor ctor/alloc/free, task pop/free/walk, stats reset%s",
             c.s, c.caves, c.b, c.r, c.checks, static_cast<unsigned>(g_p.Fnv()), actors::kVanillaIds, actors::kIds,
             g_actLog ? ", actor log on" : "", budgets::kVanillaTasks, budgets::kTasksText, budgets::kVanillaInterests, budgets::kInterestsText,
             budgets::kVanillaSpriteSets, budgets::kSpriteSetsText, hadInv || hadAip || hadAiw || hadAib ? "; tables the game had filled were moved" : "");
    jlog::Rec("w32", jlog::Level::Info, "installed").Uint("s", c.s).Uint("b", c.b).Uint("r", c.r).Uint("caves", c.caves)
        .Hex("fnv", g_p.Fnv());
}

}  // namespace melange::teams::w32
