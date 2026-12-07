#include "teams/nostats.h"

#include <windows.h>

#include <cstdint>
#include <iterator>

#include <safetyhook.hpp>

#include "core/log.h"
#include "core/mem.h"
#include "melange/jlog.h"
#include "net/net.h"

namespace melange::teams::nostats {
namespace {
enum Kind { kSave, kPersist, kAchv, kBoards, kRanked, kKinds };
constexpr const char* kNames[kKinds] = {"the save (SaveGame.xom)", "the saved stats (PersistStats)", "achievement progress",
                                        "the leaderboard records", "the ranked match stats"};
constexpr const char* kKeys[kKinds] = {"save", "persist", "achievements", "leaderboards", "ranked"};
constexpr uintptr_t kAt[kKinds] = {0x4d62c0, 0x6107b0, 0x61b260, 0x62fc30, 0x633400};

Doc g_doc;
bool g_live = false;       // the match VM is up
bool g_held = false;       // the hooks are on
bool g_taken = false;
bool g_failed = false;
ULONGLONG g_closedAt = 0;
unsigned g_count[kKinds] = {};
safetyhook::InlineHook g_hook[kKinds];

bool Skip(Kind k) {
    if (!Skipping()) return false;
    if (++g_count[k] == 1 || k == kSave) {   // achievement progress comes many times a turn
        LOG_INFO("[cpu] stats skipped: %s (a match with AI teams, over 4 teams or a taken-over seat)", kNames[k]);
        jlog::Rec("cpu", jlog::Level::Info, "stats_skipped").Str("what", kKeys[k]).Bool("inMatch", g_live);
    }
    return true;
}

int __cdecl HkSave() { return Skip(kSave) ? 0 : g_hook[kSave].ccall<int>(); }
int __stdcall HkPersist(void* self) { return Skip(kPersist) ? 0 : g_hook[kPersist].stdcall<int>(self); }
int __fastcall HkAchv(void* self, void*, int a, int b, int c, int d) {
    return Skip(kAchv) ? 0 : g_hook[kAchv].thiscall<int>(self, a, b, c, d);
}
int __fastcall HkBoards(void* self, void*) { return Skip(kBoards) ? 0 : g_hook[kBoards].thiscall<int>(self); }
int __fastcall HkRanked(void* self, void*) { return Skip(kRanked) ? 0 : g_hook[kRanked].thiscall<int>(self); }

bool Create() {
    if (g_hook[0]) return true;
    if (g_failed) return false;
    g_failed = true;
    if (!mem::Expect(kAt[kSave], {0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68, 0xc0, 0xd1, 0x7c, 0x00}) ||
        !mem::Expect(kAt[kPersist], {0x64, 0xa1, 0, 0, 0, 0, 0x6a, 0xff, 0x68, 0x38, 0xb0, 0x7d, 0x00}) ||
        !mem::Expect(kAt[kAchv], {0x6a, 0xff, 0x68, 0x73, 0xb9, 0x7d, 0x00, 0x64, 0xa1}) ||
        !mem::Expect(kAt[kBoards], {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x6a, 0xff, 0x68, 0x78, 0xc7, 0x7d, 0x00}) ||
        !mem::Expect(kAt[kRanked], {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8, 0x6a, 0xff, 0x68, 0x98, 0xc9, 0x7d, 0x00})) {
        LOG_ERROR("[cpu] the stats and save writers differ from build #1077: this match's stats ARE written");
        return false;
    }
    void* const hk[kKinds] = {reinterpret_cast<void*>(&HkSave), reinterpret_cast<void*>(&HkPersist), reinterpret_cast<void*>(&HkAchv),
                              reinterpret_cast<void*>(&HkBoards), reinterpret_cast<void*>(&HkRanked)};
    for (int i = 0; i < kKinds; ++i) {
        g_hook[i] = safetyhook::create_inline(reinterpret_cast<void*>(kAt[i]), hk[i], safetyhook::InlineHook::Flags::StartDisabled);
        if (g_hook[i]) continue;
        for (safetyhook::InlineHook& h : g_hook) h = {};
        LOG_ERROR("[cpu] hooking the stats and save writers failed (0x%x): this match's stats ARE written", static_cast<unsigned>(kAt[i]));
        return false;
    }
    g_failed = false;
    return true;
}

// Off means the game's own bytes again (the trampolines stay).
bool Enable(bool on) {
    bool ok = true;
    for (safetyhook::InlineHook& h : g_hook) ok = (on ? h.enable().has_value() : h.disable().has_value()) && ok;
    if (!ok) LOG_ERROR("[cpu] could not turn every stats and save hook %s", on ? "on" : "off");
    return ok;
}

void Release(const char* why) {
    if (!g_held) return;
    Enable(false);
    g_held = false;
    g_taken = false;
    g_doc = Doc{};
    LOG_INFO("[cpu] stats and save hooks off (%s); skipped: save %u, stats %u, achievements %u, leaderboards %u, ranked %u", why,
             g_count[kSave], g_count[kPersist], g_count[kAchv], g_count[kBoards], g_count[kRanked]);
    jlog::Rec("cpu", jlog::Level::Info, "stats_hooks_off").Str("why", why).Uint("save", g_count[kSave]).Uint("persist", g_count[kPersist])
        .Uint("achievements", g_count[kAchv]).Uint("leaderboards", g_count[kBoards]).Uint("ranked", g_count[kRanked]);
    for (unsigned& c : g_count) c = 0;
}
}  // namespace

bool Skipping() { return g_held && Skips(g_doc, g_taken); }
bool HooksLive() { return g_held; }

void OnVmCreated(const Doc& d) {
    g_live = true;
    if (!Armed(d)) {
        Release("a match without AI teams");
        return;
    }
    g_doc = d;
    if (!g_held && Create()) {
        g_held = Enable(true);
        if (!g_held) Enable(false);
    }
    if (g_held)
        LOG_INFO("[cpu] stats and save hooks on (ai %s, max 8 %s, takeover %s): %s", d.ai ? "yes" : "no", d.max8 ? "yes" : "no",
                 d.takeover ? "yes" : "no", Skipping() ? "this match writes no stats and no save" : "nothing is skipped until a seat is taken over");
}

void OnVmClosed() {
    g_live = false;
    g_closedAt = GetTickCount64();
}

void OnFrame() {
    if (!g_held || g_live) return;
    const wum::SessionPhase p = wum::Phase();
    if (p == wum::SessionPhase::Loading || p == wum::SessionPhase::Match || p == wum::SessionPhase::Results)
        g_closedAt = GetTickCount64();   // an online match ends when its results do
    else if (GetTickCount64() - g_closedAt >= kHoldMs)
        Release("the match is over");
}

void MarkTakeover() {
    if (!g_held || !g_doc.takeover || g_taken) return;
    g_taken = true;
    LOG_INFO("[cpu] a seat was taken over: this match writes no stats and no save from now on");
}
}  // namespace melange::teams::nostats
