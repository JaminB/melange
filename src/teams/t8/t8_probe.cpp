#ifdef MELANGE_PRIVATE_BUILD
#include "teams/t8/t8_probe.h"

#include <windows.h>

#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "melange/jlog.h"
#include "melange/testcmd.h"

namespace melange::teams::t8::probe {
namespace {
struct Site {
    uintptr_t addr;
    uint8_t len, op0, op1, reg, bound;
    const char* what;
};
#include "teams/t8/probe_sites.inc"

constexpr size_t kPage = 0x1000, kMaxTables = 16, kSlot = 32;
constexpr uint32_t kPerFrame = 64;              // a site rests until the next frame after this many
constexpr uint64_t kRotateFrames = 600;         // the watchpoints move to the tables' next entry
constexpr uintptr_t kImageLo = 0x400000, kImageHi = 0x808000;   // the game's code
constexpr uintptr_t kWatch[4] = {0x95b528, 0x95b538, 0x95b588, 0x95dfa8};   // Team.Data, TeamPersist, Inventory.Team, sentry flags
constexpr size_t kNum = std::size(kSites);

struct Region {
    const char* name;
    uintptr_t table, size, guard;   // guard: the no-access page after it
    void* normal;
};
Region g_tables[kMaxTables];
size_t g_nTables = 0;

struct State {
    std::atomic<uint32_t> count{0}, frame{0}, bad{0}, max{0};
    uint8_t orig = 0;
    bool live = false;
};
State g_site[kNum + 1];      // the last one: the self-test's
Site g_selfSite{};
uint8_t* g_exec = nullptr;     // a slot per site: the instruction, then a jump back

struct Hit {
    const char* kind;
    uintptr_t eip, at;
    uint32_t value;
    const char* what;
};
Hit g_ring[64];
std::atomic<uint32_t> g_hits{0}, g_guardHits{0}, g_watchHits{0}, g_indexHits{0}, g_ownWatch{0};
uint32_t g_logged = 0;
bool g_armed = false, g_started = false, g_self = false;
int g_watchSlot = 0;
uint64_t g_rotateAt = 0;
uint32_t g_skipped = 0;

bool On() {
    static const bool on = config::GetBool("T8Probe", "Enabled", false);
    return on;
}

void Add(const char* kind, uintptr_t eip, uintptr_t at, uint32_t value, const char* what) {
    const uint32_t n = g_hits.fetch_add(1);
    if (n < std::size(g_ring)) g_ring[n] = {kind, eip, at, value, what};
}

uint32_t Reg(const CONTEXT& c, int r) {
    switch (r) {
        case 0: return c.Eax;
        case 1: return c.Ecx;
        case 2: return c.Edx;
        case 3: return c.Ebx;
        case 4: return c.Esp;
        case 5: return c.Ebp;
        case 6: return c.Esi;
        default: return c.Edi;
    }
}

const Site& SiteAt(size_t i) { return i < kNum ? kSites[i] : g_selfSite; }

LONG CALLBACK OnException(EXCEPTION_POINTERS* p) {
    EXCEPTION_RECORD& r = *p->ExceptionRecord;
    CONTEXT& c = *p->ContextRecord;
    const uintptr_t at = reinterpret_cast<uintptr_t>(r.ExceptionAddress);
    if (r.ExceptionCode == EXCEPTION_BREAKPOINT) {
        for (size_t i = 0; i <= kNum; ++i) {
            const Site& s = SiteAt(i);
            if (s.addr != at || !g_site[i].orig) continue;
            State& st = g_site[i];
            const uint32_t v = Reg(c, s.reg);
            st.count.fetch_add(1);
            if (v > st.max.load()) st.max.store(v);
            if (v >= s.bound) {
                g_indexHits.fetch_add(1);
                if (st.bad.fetch_add(1) < 4) Add("index", at, at, v, s.what);
            }
            if (st.frame.fetch_add(1) + 1 >= kPerFrame && st.live) {   // the copy in the slot runs either way
                st.live = false;
                *reinterpret_cast<volatile uint8_t*>(s.addr) = st.orig;
                FlushInstructionCache(GetCurrentProcess(), r.ExceptionAddress, 1);
            }
            c.Eip = static_cast<DWORD>(reinterpret_cast<uintptr_t>(g_exec + i * kSlot));
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (r.ExceptionCode == EXCEPTION_SINGLE_STEP) {
        const DWORD bits = c.Dr6 & 0xf;
        if (!bits || !g_started) return EXCEPTION_CONTINUE_SEARCH;
        int i = 0;
        while (!(bits >> i & 1)) ++i;
        c.Dr6 = 0;
        if (c.Eip >= kImageLo && c.Eip < kImageHi) {   // a trap: the instruction before it
            if (g_watchHits.fetch_add(1) < 16) Add("watch", c.Eip, kWatch[i], 0, "the game's own table in mode 8");
        } else {
            g_ownWatch.fetch_add(1);
        }
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2) {
        const uintptr_t to = r.ExceptionInformation[1];
        for (size_t i = 0; i < g_nTables; ++i) {
            if (to < g_tables[i].guard || to >= g_tables[i].guard + kPage) continue;
            g_guardHits.fetch_add(1);
            Add("guard", at, to, static_cast<uint32_t>(to - g_tables[i].table), g_tables[i].name);
            DWORD old;   // the first one tells; the game goes on
            VirtualProtect(reinterpret_cast<void*>(g_tables[i].guard), kPage, PAGE_READWRITE, &old);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// The watchpoints are per thread: a helper sets them on every thread but its own.
void SetWatch(bool on, int slot) {
    std::thread([on, slot] {
        std::vector<HANDLE> threads;
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 e{sizeof e};
        for (BOOL ok = Thread32First(snap, &e); ok; ok = Thread32Next(snap, &e))
            if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != GetCurrentThreadId())
                if (HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, e.th32ThreadID)) threads.push_back(h);
        CloseHandle(snap);
        for (HANDLE h : threads) {
            if (SuspendThread(h) == static_cast<DWORD>(-1)) continue;
            CONTEXT c{};
            c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(h, &c)) {
                c.Dr0 = on ? static_cast<DWORD>(kWatch[0] + 4 * slot) : 0;
                c.Dr1 = on ? static_cast<DWORD>(kWatch[1] + 4 * slot) : 0;
                c.Dr2 = on ? static_cast<DWORD>(kWatch[2] + 4 * slot) : 0;
                c.Dr3 = on ? static_cast<DWORD>(kWatch[3]) : 0;   // four bytes, one dword
                c.Dr6 = 0;
                c.Dr7 = on ? 0xffff0055u : 0;   // four, local, read or write, 4 bytes
                SetThreadContext(h, &c);
            }
            ResumeThread(h);
        }
        for (HANDLE h : threads) CloseHandle(h);
    }).join();
}

void Put(size_t i, bool on) {
    State& st = g_site[i];
    st.live = on;
    const uintptr_t a = SiteAt(i).addr;
    *reinterpret_cast<volatile uint8_t*>(a) = on ? 0xcc : st.orig;
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(a), 1);
}

bool Prepare(size_t i) {
    const Site& s = SiteAt(i);
    uint8_t b[16] = {};
    if (!mem::SafeRead(s.addr, b, s.len) || b[0] != s.op0 || b[1] != s.op1) return false;
    uint8_t* x = g_exec + i * kSlot;
    std::memcpy(x, b, s.len);
    x[s.len] = 0xe9;
    const int32_t rel = static_cast<int32_t>(s.addr + s.len - (reinterpret_cast<uintptr_t>(x) + s.len + 5));
    std::memcpy(x + s.len + 1, &rel, 4);
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void*>(s.addr), s.len, PAGE_EXECUTE_READWRITE, &old)) return false;
    g_site[i].orig = b[0];
    Put(i, true);
    return true;
}

std::string Json(bool sites) {
    char b[320];
    snprintf(b, sizeof b, "{\"armed\":%s,\"tables\":%zu,\"sites\":%zu,\"skipped\":%u,\"hits\":{\"guard\":%u,\"watch\":%u,\"index\":%u},\"melangeWatch\":%u",
             g_armed ? "true" : "false", g_nTables, kNum, g_skipped, g_guardHits.load(), g_watchHits.load(), g_indexHits.load(), g_ownWatch.load());
    std::string out = b;
    size_t seen = 0;
    for (size_t i = 0; i < kNum; ++i) seen += g_site[i].count.load() ? 1 : 0;
    out += ",\"reached\":" + std::to_string(seen);
    if (sites) {
        out += ",\"list\":[";
        for (size_t i = 0; i < kNum; ++i) {
            snprintf(b, sizeof b, "%s[\"%x\",%u,%u,%u]", i ? "," : "", static_cast<unsigned>(kSites[i].addr), g_site[i].count.load(),
                     g_site[i].max.load(), kSites[i].bound);
            out += b;
        }
        out += "]";
    }
    return out + "}";
}

void Report() {
    const uint32_t n = g_hits.load();
    for (; g_logged < n && g_logged < std::size(g_ring); ++g_logged) {
        const Hit& h = g_ring[g_logged];
        LOG_ERROR("[t8] PROBE HIT%s %s eip %08x at %08x value %u: %s", g_self ? " (self-test)" : "", h.kind, static_cast<unsigned>(h.eip),
                  static_cast<unsigned>(h.at), h.value, h.what);
    }
}

void OnFrame() {
    Report();
    if (!g_armed) return;
    for (size_t i = 0; i < kNum; ++i) {
        g_site[i].frame.store(0);
        if (g_site[i].orig && !g_site[i].live) Put(i, true);
    }
    if (events::FrameCount() >= g_rotateAt) {
        g_rotateAt = events::FrameCount() + kRotateFrames;
        g_watchSlot = (g_watchSlot + 1) % 4;
        SetWatch(true, g_watchSlot);
    }
}

// One deliberate bad access of each kind (armed only); the counters and protections are put back afterwards.
void SelfTest() {
    if (!g_armed) {
        LOG_WARN("[t8] probe self-test: not armed (no mode 8 match)");
        return;
    }
    Report();
    g_self = true;
    const uint32_t g0 = g_guardHits, w0 = g_watchHits, o0 = g_ownWatch, i0 = g_indexHits, h0 = g_hits;
    uint32_t sum = 0;
    for (size_t i = 0; i < g_nTables; ++i) sum += *reinterpret_cast<volatile uint8_t*>(g_tables[i].table + g_tables[i].size);
    sum += *reinterpret_cast<volatile uint32_t*>(kWatch[0] + 4 * g_watchSlot);
    sum += *reinterpret_cast<volatile uint8_t*>(kWatch[3]);
    // mov ecx,[esp+4]; lea eax,[ecx*4+0]; ret
    static const uint8_t code[] = {0x8b, 0x4c, 0x24, 0x04, 0x8d, 0x04, 0x8d, 0, 0, 0, 0, 0xc3};
    uint8_t* fn = g_exec + (kNum + 1) * kSlot;
    std::memcpy(fn, code, sizeof code);
    g_selfSite = {reinterpret_cast<uintptr_t>(fn) + 4, 7, 0x8d, 0x04, 1, 8, "the self-test's array"};
    uint32_t good = 0, bad = 0;
    const bool ready = Prepare(kNum);
    if (ready) {
        auto* f = reinterpret_cast<uint32_t(__cdecl*)(uint32_t)>(fn);
        good = f(7) == 28 && g_indexHits == i0 ? 1u : 0u;
        bad = f(9) == 36 && g_indexHits == i0 + 1 ? 1u : 0u;
        Put(kNum, false);
        g_site[kNum].orig = 0;
    }
    for (size_t i = 0; i < g_nTables; ++i) {
        DWORD old;
        VirtualProtect(reinterpret_cast<void*>(g_tables[i].guard), kPage, PAGE_NOACCESS, &old);
    }
    const uint32_t guard = g_guardHits - g0, watch = g_watchHits - w0 + g_ownWatch - o0;
    Report();
    g_guardHits = g0;
    g_watchHits = w0;
    g_ownWatch = o0;
    g_indexHits = i0;
    g_hits = h0;
    g_logged = h0 < std::size(g_ring) ? h0 : static_cast<uint32_t>(std::size(g_ring));
    g_self = false;
    const bool ok = guard == g_nTables && watch >= 2 && good && bad;
    LOG_INFO("[t8] probe self-test %s: guard %u of %zu, watch %u of 2, index in range %u, index past %u (%u)", ok ? "PASS" : "FAIL", guard, g_nTables,
             watch, good, bad, sum & 1);
}

bool Verb(std::string_view args, void*) {
    if (args.find("selftest") != std::string_view::npos) SelfTest();
    LOG_INFO("[t8] probe %s", Json(true).c_str());
    return true;
}

void Start() {
    if (g_started) return;
    g_started = true;
    g_exec = static_cast<uint8_t*>(VirtualAlloc(nullptr, (kNum + 2) * kSlot, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    AddVectoredExceptionHandler(1, &OnException);
    testcmd::Register("teams.t8probe", &Verb);
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    LOG_INFO("[t8] probe on ([T8Probe] Enabled=1): %zu index sites", kNum);
}
}  // namespace

void* Table(const char* name, void* normal, size_t bytes) {
    if (!On() || g_nTables >= kMaxTables) return normal;
    Start();
    for (size_t i = 0; i < g_nTables; ++i)
        if (g_tables[i].normal == normal) return reinterpret_cast<void*>(g_tables[i].table);
    auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!p || bytes > kPage) return normal;
    uint8_t* t = p + kPage - bytes;
    std::memcpy(t, normal, bytes);
    DWORD old;
    VirtualProtect(p + kPage, kPage, PAGE_NOACCESS, &old);
    g_tables[g_nTables++] = {name, reinterpret_cast<uintptr_t>(t), bytes, reinterpret_cast<uintptr_t>(p) + kPage, normal};
    return t;
}

void Arm() {
    if (!On() || g_armed) return;
    Start();
    g_skipped = 0;
    if (!g_exec) return;
    for (size_t i = 0; i < kNum; ++i)
        if (!Prepare(i)) {
            ++g_skipped;
            g_site[i].orig = 0;
            LOG_WARN("[t8] probe: site %x has other bytes, skipped (%s)", static_cast<unsigned>(kSites[i].addr), kSites[i].what);
        }
    g_armed = true;
    g_watchSlot = 0;
    g_rotateAt = events::FrameCount() + kRotateFrames;
    SetWatch(true, 0);
    LOG_INFO("[t8] probe armed: %zu tables, %zu sites (%u skipped)", g_nTables, kNum - g_skipped, g_skipped);
}

void Disarm() {
    if (!g_armed) return;
    SetWatch(false, 0);
    for (size_t i = 0; i < kNum; ++i)
        if (g_site[i].orig) {
            Put(i, false);
            g_site[i].orig = 0;
        }
    g_armed = false;
    Report();
    LOG_INFO("[t8] probe disarmed %s", Json(true).c_str());
    jlog::Rec("t8", jlog::Level::Info, "probe").Uint("guard", g_guardHits).Uint("watch", g_watchHits).Uint("index", g_indexHits);
}

}  // namespace melange::teams::t8::probe
#endif
