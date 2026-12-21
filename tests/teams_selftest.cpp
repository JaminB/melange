// Offline self-test of worms per team (src/teams/core.*; no game): the GameInitData counts on a fake buffer (write,
// restore, the 16-worm cap, the 6-cap without the wrap, multi-round VMs, a missed restore, a document dropped mid-match,
// FirstWorm), the names of worms 7 and 8, the teams fnv, and the melangeInitialise chunk run in stock Lua 5.0.1 with
// float numbers (the engine's match VM build) over a fake lib_help: 6 and 8 worms, three teams, an Erg deferred chunk,
// with and without pcall, an Initialise that raises. Exit code 0 = all passed.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include "teams/core.h"
#include "teams/nostats.h"
#include "teams/cpu/state.h"
#include "teams/roster.h"
#include "teams/w32/w32.h"

namespace t = melange::teams;

namespace {
int g_fail = 0, g_pass = 0;

void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}

// ---------------------------------------------------------------- the fake GameInitData
struct Fake final : t::Mem {
    alignas(4) uint8_t buf[0x190] = {};
    int writes = 0;
    bool fail = false;
    uintptr_t Base() const { return reinterpret_cast<uintptr_t>(buf); }
    bool In(uintptr_t a) const { return a >= Base() && a + 4 <= Base() + sizeof buf; }
    bool Read32(uintptr_t a, int32_t* v) override {
        if (!In(a)) return false;
        std::memcpy(v, reinterpret_cast<const void*>(a), 4);
        return true;
    }
    bool Write32(uintptr_t a, int32_t v) override {
        if (fail || !In(a)) return false;
        std::memcpy(reinterpret_cast<void*>(a), &v, 4);
        ++writes;
        return true;
    }
    void Set(uint32_t off, int32_t v) { std::memcpy(buf + off, &v, 4); }
    int32_t Get(uint32_t off) const {
        int32_t v;
        std::memcpy(&v, buf + off, 4);
        return v;
    }
    // A frontend start: n teams with these counts and FirstWorm 0.
    void Frontend(int n, std::vector<int> c, std::vector<int> first = {}) {
        Set(t::kTeamsAt, n);
        for (int i = 0; i < 4; ++i) {
            Set(t::kWormsAt[i], i < static_cast<int>(c.size()) ? c[i] : 0);
            Set(t::kFirstAt[i], i < static_cast<int>(first.size()) ? first[i] : 0);
        }
    }
    std::string Counts() const {
        std::string s;
        for (int i = 0; i < 4; ++i) s += (i ? "/" : "") + std::to_string(Get(t::kWormsAt[i]));
        return s;
    }
};

int g_swaps = 0;
bool g_swapWrapTeams = false;
bool SwapOk(bool wrapTeams, void*) {
    ++g_swaps;
    g_swapWrapTeams = wrapTeams;
    return true;
}
bool SwapNo(bool, void*) {
    ++g_swaps;
    return false;
}

// The document's worms as resolved: worms 8 is [8, 8, 8, 8].
t::Spec Worms(std::vector<int> w, bool safe = false) {
    t::Spec s;
    s.has = true;
    for (size_t i = 0; i < w.size() && i < 8; ++i) s.worms[i] = w[i];
    s.safeSpawns = safe;
    return s;
}

void TestCounts() {
    {   // 2x8: written, the wrap asked for with the team wrap, restored at the VM close
        Fake f;
        f.Frontend(2, {4, 4});
        t::Machine m(&f);
        g_swaps = 0;
        const t::VmResult r = m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        Expect(r.ok && r.n == 2 && r.counts[0] == 8 && r.counts[1] == 8 && !r.plan.clamped && r.wrapTeams && !r.capped6,
               "2x8 planned with the wrap: " + r.error);
        Expect(g_swaps == 1 && g_swapWrapTeams, "the swap is asked for once, with the team wrap");
        Expect(f.Counts() == "8/8/0/0", "GameInitData holds 8/8: " + f.Counts());
        Expect(r.lobby[0] == 4 && r.lobby[1] == 4 && r.was[0] == 4, "the lobby's counts are the originals");
        Expect(m.State().Held(), "the backup is held");
        const t::RestoreResult x = m.Restore();
        Expect(x.any && x.restored == 2 && x.kept == 0 && f.Counts() == "4/4/0/0", "restored to 4/4: " + f.Counts());
        Expect(!m.State().Held() && !m.Restore().any, "nothing held after the restore; a second restore does nothing");
    }
    {   // the 16-worm cap: 8/8/8 -> 6/5/5, 8/8/8/8 -> 4/4/4/4; no count over 6, so no swap without safe spawns
        Fake f;
        f.Frontend(3, {4, 3, 2});
        t::Machine m(&f);
        g_swaps = 0;
        t::VmResult r = m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        Expect(r.ok && r.plan.clamped && f.Counts() == "6/5/5/0" && !r.needWrap && g_swaps == 0, "8/8/8 plays 6/5/5: " + f.Counts());
        m.Restore();
        Expect(f.Counts() == "4/3/2/0", "restored 4/3/2");
        f.Frontend(4, {1, 2, 3, 4});
        r = m.Apply(f.Base(), Worms({8, 8, 8, 8}, true), &SwapOk, nullptr);
        Expect(r.ok && r.plan.clamped && f.Counts() == "4/4/4/4" && r.needWrap && g_swaps == 1 && !g_swapWrapTeams && !r.wrapTeams,
               "8/8/8/8 plays 4/4/4/4; safe spawns ask for the swap without the team wrap");
        m.Restore();
        Expect(f.Counts() == "1/2/3/4", "restored 1/2/3/4");
    }
    {   // 0.20 (w32): 32 slots always ask for the entry swap; the team wrap only for a count over 6. 16 slots as 0.19.
        Fake f;
        f.Frontend(4, {4, 4, 4, 4});
        t::Machine m(&f);
        g_swaps = 0;
        t::Spec s32 = Worms({8, 8, 8, 8});
        s32.slots = 32;
        t::VmResult r = m.Apply(f.Base(), s32, &SwapOk, nullptr);
        Expect(r.ok && !r.plan.clamped && f.Counts() == "8/8/8/8" && r.needWrap && g_swaps == 1 && g_swapWrapTeams && r.wrapTeams,
               "32 slots: 8/8/8/8 plays with the team wrap: " + f.Counts());
        m.Restore();
        g_swaps = 0;
        t::Spec s6 = Worms({6, 6, 6, 6});
        s6.slots = 32;
        r = m.Apply(f.Base(), s6, &SwapOk, nullptr);
        Expect(r.ok && f.Counts() == "6/6/6/6" && r.needWrap && g_swaps == 1 && !g_swapWrapTeams && !r.wrapTeams && !r.capped6,
               "32 slots: 6/6/6/6 asks for the swap without the team wrap (engine spawns)");
        m.Restore();
        g_swaps = 0;
        t::Spec s2 = Worms({2, 2});
        s2.slots = 32;
        f.Frontend(2, {4, 4});
        r = m.Apply(f.Base(), s2, &SwapOk, nullptr);
        Expect(r.ok && r.needWrap && g_swaps == 1 && !r.wrapTeams, "32 slots: even 2/2 asks for the swap");
        m.Restore();
        g_swaps = 0;
        f.Frontend(4, {4, 4, 4, 4});
        r = m.Apply(f.Base(), Worms({4, 4, 4, 4}), &SwapOk, nullptr);
        Expect(r.ok && !r.needWrap && g_swaps == 0, "16 slots, 4/4/4/4, engine spawns: no swap (0.19)");
        m.Restore();
        g_swaps = 0;
        t::Spec s8 = Worms({8, 8, 8, 8});
        s8.slots = 32;
        r = m.Apply(f.Base(), s8, &SwapNo, nullptr);
        Expect(r.ok && r.needWrap && g_swaps == 1 && r.capped6 && f.Counts() == "6/6/6/6",
               "32 slots, the swap refused: every team is held to 6 (" + f.Counts() + ")");
        m.Restore();
    }
    {   // 0 keeps the lobby's count
        Fake f;
        f.Frontend(2, {5, 3});
        t::Machine m(&f);
        const t::VmResult r = m.Apply(f.Base(), Worms({0, 8}), &SwapOk, nullptr);
        Expect(r.ok && f.Counts() == "5/8/0/0", "worms [0, 8]: team 1 keeps 5: " + f.Counts());
        m.Restore();
        Expect(f.Counts() == "5/3/0/0", "restored 5/3");
    }
    {   // the wrap is not in place (the Init hook was off): counts held to 6
        Fake f;
        f.Frontend(2, {4, 4});
        t::Machine m(&f);
        const t::VmResult r = m.Apply(f.Base(), Worms({8, 7}), &SwapNo, nullptr);
        Expect(r.ok && r.capped6 && !r.wrapTeams && f.Counts() == "6/6/0/0" && r.plan.counts[0] == 8,
               "without the wrap 8/7 plays 6/6: " + f.Counts());
        m.Restore();
        Expect(f.Counts() == "4/4/0/0", "restored 4/4 after the 6-cap");
    }
    {   // multi-round: two VMs of one document, each restored at its close
        Fake f;
        f.Frontend(2, {3, 4});
        t::Machine m(&f);
        for (int round = 1; round <= 2; ++round) {
            const t::VmResult r = m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
            Expect(r.ok && r.lobby[0] == 3 && r.lobby[1] == 4 && f.Counts() == "8/8/0/0",
                   "round " + std::to_string(round) + ": 8/8 over the frontend's 3/4");
            m.Restore();
            Expect(f.Counts() == "3/4/0/0", "round " + std::to_string(round) + " restored 3/4");
        }
    }
    {   // review a: a missed restore, then a new VM: our 8 is never taken for an original
        Fake f;
        f.Frontend(2, {4, 4});
        t::Machine m(&f);
        m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        const t::VmResult r = m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);   // no restore between (an abort path)
        Expect(r.ok && r.was[0] == 8 && r.lobby[0] == 4 && r.lobby[1] == 4, "the second VM reads 8/8 but keeps 4/4 as the originals");
        m.Restore();
        Expect(f.Counts() == "4/4/0/0", "the restore after a missed one puts back 4/4, never 8: " + f.Counts());
        // a missed restore, then the next VM has no teams: apply.cpp restores first
        m.Apply(f.Base(), Worms({7, 7, 7, 7}), &SwapOk, nullptr);
        const t::RestoreResult x = m.Restore();   // OnVmCreated without teams
        Expect(x.any && f.Counts() == "4/4/0/0", "a VM without teams after a missed restore reads 4/4");
    }
    {   // review a: the frontend changed the counts while our write was still there: its values are the new originals
        Fake f;
        f.Frontend(2, {4, 4});
        t::Machine m(&f);
        m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        f.Set(t::kWormsAt[1], 2);   // the frontend wrote team 2 (the restore was missed)
        const t::VmResult r = m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        Expect(r.lobby[0] == 4 && r.lobby[1] == 2, "team 1 still ours (orig 4), team 2 new from the frontend (2)");
        m.Restore();
        Expect(f.Counts() == "4/2/0/0", "restored 4/2");
        // a frontend change after our write is left alone by the restore
        m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        f.Set(t::kWormsAt[0], 5);
        const t::RestoreResult x = m.Restore();
        Expect(x.restored == 1 && x.kept == 1 && f.Counts() == "5/2/0/0", "a count the game changed since is kept: " + f.Counts());
    }
    {   // the document dropped mid-match: no restore while the VM is up (Survivor reads the counts); the VM close does it,
        // and the next VM without teams has the vanilla counts
        Fake f;
        f.Frontend(2, {4, 4});
        t::Machine m(&f);
        m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        // OnFrozen(null) with a live VM: nothing
        Expect(f.Counts() == "8/8/0/0", "mid-match the counts hold");
        m.Restore();   // the VM close
        Expect(f.Counts() == "4/4/0/0", "restored at the VM close");
        const t::RestoreResult x = m.Restore();   // the next VM, no teams
        Expect(!x.any && f.Counts() == "4/4/0/0", "the next match with rules off has the vanilla counts");
        const t::VmResult none = m.Apply(f.Base(), t::Spec{}, &SwapOk, nullptr);
        Expect(!none.hasTeams && !none.ok && f.Counts() == "4/4/0/0", "a spec without teams writes nothing");
    }
    {   // FirstWorm: left as the frontend set it unless it is past the planned count; put back with the counts
        Fake f;
        f.Frontend(2, {6, 6}, {5, -1});
        t::Machine m(&f);
        const t::VmResult r = m.Apply(f.Base(), Worms({2, 8}), &SwapOk, nullptr);
        Expect(r.ok && r.firstFixed == 1 && f.Get(t::kFirstAt[0]) == 1 && f.Get(t::kFirstAt[1]) == -1,
               "FirstWorm 5 with 2 worms -> 1; -1 (random) kept");
        m.Restore();
        Expect(f.Get(t::kFirstAt[0]) == 5 && f.Get(t::kFirstAt[1]) == -1 && f.Counts() == "6/6/0/0", "FirstWorm put back to 5");
    }
    {   // the frontend never gets more than 6 back
        Fake f;
        f.Frontend(1, {8});   // something else left 8 there
        t::Machine m(&f);
        m.Apply(f.Base(), Worms({2, 2, 2, 2}), &SwapOk, nullptr);
        m.Restore();
        Expect(f.Counts() == "6/0/0/0", "a restored count is held to 6: " + f.Counts());
    }
    {   // unreadable GameInitData
        Fake f;
        f.Frontend(0, {});
        t::Machine m(&f);
        Expect(!m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr).ok, "NumberOfTeams 0 is refused");
        Expect(!m.Apply(0, Worms({8, 8, 8, 8}), &SwapOk, nullptr).ok, "no GameInitData is refused");
        f.Frontend(2, {4, 4});
        f.fail = true;
        const t::VmResult r = m.Apply(f.Base(), Worms({8, 8, 8, 8}), &SwapOk, nullptr);
        Expect(!r.ok && !r.error.empty(), "a failed write is reported");
    }
}

// ---------------------------------------------------------------- names and the fnv
bool ValidUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

void TestNames() {
    Expect(t::WormName(7, "Prince Spiky", "Gordon") == "Prince Spiky II", "worm 7 from W1");
    Expect(t::WormName(8, "Prince Spiky", "Gordon") == "Gordon II", "worm 8 from W2");
    Expect(t::WormName(7, "", "Gordon") == "Worm 7" && t::WormName(8, "x", "") == "Worm 8", "empty names: Worm 7 / Worm 8");
    const std::string longAscii(40, 'a');
    const std::string n = t::WormName(7, longAscii, "");
    Expect(n.size() == 31 && n.substr(28) == " II", "a long name is cut to 31 bytes with the suffix kept: " + n);
    std::string accents = "a";
    for (int i = 0; i < 20; ++i) accents += "\xc3\xa9";   // é
    const std::string na = t::WormName(7, accents, "");
    Expect(na.size() == 30 && ValidUtf8(na) && na.substr(27) == " II", "cut on a UTF-8 boundary (2-byte): " + std::to_string(na.size()));
    std::string cjk;
    for (int i = 0; i < 12; ++i) cjk += "\xe7\x8c\xab";   // 猫
    const std::string nc = t::WormName(8, "", cjk);
    Expect(nc.size() == 30 && ValidUtf8(nc), "cut on a UTF-8 boundary (3-byte): " + std::to_string(nc.size()));
    std::string emoji;
    for (int i = 0; i < 9; ++i) emoji += "\xf0\x9f\x90\x9b";   // 🐛
    const std::string ne = t::WormName(7, emoji, "");
    Expect(ne.size() == 31 && ValidUtf8(ne), "cut on a UTF-8 boundary (4-byte): " + std::to_string(ne.size()));
    Expect(t::Utf8Cut("abc", 3) == "abc" && t::Utf8Cut("abc", 2) == "ab", "Utf8Cut keeps short text");
}

void TestFnv() {
    const int c[4] = {8, 8, 0, 0}, d[4] = {8, 7, 0, 0};
    const uint64_t a = t::TeamsFnv(2, c, 0);
    Expect(a == t::TeamsFnv(2, c, 0), "the teams fnv is deterministic");
    Expect(a != t::TeamsFnv(2, d, 0) && a != t::TeamsFnv(3, c, 0) && a != t::TeamsFnv(2, c, 1), "counts, n and the digest all count");
    // 0.20: slots 16 keeps the 0.19 bytes (a golden computed by hand: FNV-1a 64 over n, four counts, eight digest bytes)
    {
        uint64_t h = 0xcbf29ce484222325ull;
        auto byte = [&h](uint8_t b) { h = (h ^ b) * 0x100000001b3ull; };
        byte(2);
        for (int v : {8, 8, 0, 0}) byte(static_cast<uint8_t>(v));
        for (int i = 0; i < 8; ++i) byte(0);
        Expect(a == h, "slots 16 folds exactly the 0.19 bytes");
        Expect(a == t::TeamsFnv(2, c, 0, 16) && a == t::TeamsFnv(2, c, 0, 16, 0xdeadbeefu), "slots 16 ignores the patch-set fnv");
        byte(32);
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(0x11223344u >> (8 * i)));
        Expect(t::TeamsFnv(2, c, 0, 32, 0x11223344u) == h, "slots 32 folds the slots byte and the patch-set fnv (u32 LE)");
        Expect(t::TeamsFnv(2, c, 0, 32, 1) != t::TeamsFnv(2, c, 0, 32, 2) && t::TeamsFnv(2, c, 0, 32, 1) != a, "a different patch set or slots changes the fnv");
        // 0.21: a teams8Fnv of 0 (4 or fewer teams) adds nothing; a non-zero one folds the byte 8 and the fnv (u32 LE)
        Expect(t::TeamsFnv(2, c, 0, 32, 0x11223344u, 0) == h && t::TeamsFnv(2, c, 0, 16, 0, 0) == a, "teams8Fnv 0 keeps the 0.20 bytes");
        byte(8);
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(0xa1b2c3d4u >> (8 * i)));
        Expect(t::TeamsFnv(2, c, 0, 32, 0x11223344u, 0xa1b2c3d4u) == h, "teams8Fnv folds the byte 8 and the fnv after the slots part");
        Expect(t::TeamsFnv(2, c, 0, 16, 0, 1) != a && t::TeamsFnv(2, c, 0, 16, 0, 1) != t::TeamsFnv(2, c, 0, 16, 0, 2), "a different 8-team set changes the fnv");
    }
    Expect(t::Hex16(a).size() == 16 && t::Hex16(0) == "0000000000000000" && t::Hex16(0xabcull) == "0000000000000abc", "hex16");
}

// ---------------------------------------------------------------- the chunk in Lua 5.0.1
struct Calls {
    int mines = 0, teams = 0, leave = 0, names = 0, noinit = 0, noteam = 0;
    bool leaveOk = false, leavePcall = false;
};
Calls g_calls;

std::vector<t::TeamBlock> g_extra;   // teams 5.. of a TestTeams8 run

int LuaHook(lua_State* L) {
    const char* op = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    if (!std::strcmp(op, "extra")) {
        const int i = lua_isnumber(L, 2) ? static_cast<int>(lua_tonumber(L, 2)) : 0;
        if (i == 0) {
            lua_pushnumber(L, static_cast<float>(g_extra.size()));
            return 1;
        }
        const t::SetupArg x = t::TeamSetupArg(g_extra[static_cast<size_t>(i) - 1], static_cast<int>(lua_tonumber(L, 3)));
        if (x.kind == t::SetupArg::Text) lua_pushstring(L, x.text.c_str());
        else if (x.kind == t::SetupArg::Number) lua_pushnumber(L, static_cast<float>(x.number));
        else lua_pushboolean(L, x.number);
        return 1;
    }
    if (!std::strcmp(op, "name")) {
        ++g_calls.names;
        const int k = static_cast<int>(lua_tonumber(L, 2));
        const std::string n = t::WormName(k, lua_isstring(L, 3) ? lua_tostring(L, 3) : "", lua_isstring(L, 4) ? lua_tostring(L, 4) : "");
        lua_pushstring(L, n.c_str());
        return 1;
    }
    if (!std::strcmp(op, "mines")) ++g_calls.mines;
    if (!std::strcmp(op, "team")) ++g_calls.teams;
    if (!std::strcmp(op, "noinit")) ++g_calls.noinit;
    if (!std::strcmp(op, "noteam")) ++g_calls.noteam;
    if (!std::strcmp(op, "leave")) {
        ++g_calls.leave;
        g_calls.leaveOk = lua_toboolean(L, 2) != 0;
        g_calls.leavePcall = lua_toboolean(L, 3) != 0;
    }
    return 0;
}

// lib_help's set-up (RenewationHD lib_help.lua proto41-43, 50), with the fakes it calls. No base library function is used
// (the match VM opens none of string/table, and the test runs with and without the base library).
constexpr char kLibHelp[] = R"LUA(
worms = {}
teamC = {}
setupCalls = 0
mineCalls = 0
function lib_GetWormContainerName(i) return i end
function lib_GetTeamContainerName(i) return "T" .. i end
function QueryContainer(n)
  if n == "GM.SchemeData" then return {WormHealth = 100} end
  if n == "GM.GameInitData" then return GMData end
  return worms[n]
end
function EditContainer(n)
  if n == "GM.SchemeData" then return n, {} end
  if teamC[n] == nil and worms[n] == nil then
    if n == "T0" or n == "T1" or n == "T2" or n == "T3" then teamC[n] = {} else worms[n] = {} end
  end
  if teamC[n] then return n, teamC[n] end
  return n, worms[n]
end
function CloseContainer(l) end
function lib_SetupMultiplayerWorm(Name, Speech, Energy)
  local lock, w = EditContainer(lib_GetWormContainerName(WormIndex))
  w.Active = true
  w.Name = Name
  w.TeamIndex = TeamIndex
  w.SfxBankName = Speech
  w.Energy = Energy
  CloseContainer(lock)
  WormIndex = WormIndex + 1
end
function lib_SetupMultiplayerTeam(TeamName, PlayerName, NumWorms, W1, W2, W3, W4, W5, W6, Skill, Grave, Flag, Speech, IsLocal, AlliedGroup, Handicap, Hat, Glasses, Tash, Gloves)
  local lock, team = EditContainer(lib_GetTeamContainerName(TeamIndex))
  team.Name = TeamName
  team.Hat = Hat
  CloseContainer(lock)
  local scheme = QueryContainer("GM.SchemeData")
  local e = scheme.WormHealth + Handicap * 25
  if NumWorms >= 1 then lib_SetupMultiplayerWorm(W1, Speech, e) end
  if NumWorms >= 2 then lib_SetupMultiplayerWorm(W2, Speech, e) end
  if NumWorms >= 3 then lib_SetupMultiplayerWorm(W3, Speech, e) end
  if NumWorms >= 4 then lib_SetupMultiplayerWorm(W4, Speech, e) end
  if NumWorms >= 5 then lib_SetupMultiplayerWorm(W5, Speech, e) end
  if NumWorms >= 6 then lib_SetupMultiplayerWorm(W6, Speech, e) end
  TeamIndex = TeamIndex + 1
end
function lib_SetupMultiplayerWormsAndTeams()
  setupCalls = setupCalls + 1
  WormIndex = 0
  TeamIndex = 0
  GM = QueryContainer("GM.GameInitData")
  if GM.NumberOfTeams >= 1 then lib_SetupMultiplayerTeam("Alpha", "P1", GM.T1_NumOfWorms, "Prince Spiky", "Gordon", "Eddy", "Norman", "", "", 0, 1, "f", "sp1", true, 0, 1, "hat1", "g", "t", "gl") end
  if GM.NumberOfTeams >= 2 then lib_SetupMultiplayerTeam("Beta", "P2", GM.T2_NumOfWorms, "Kingston", "", "C", "D", "E", "F", 1, 2, "f", "sp2", false, 1, 0, "hat2", "g", "t", "gl") end
  if GM.NumberOfTeams >= 3 then lib_SetupMultiplayerTeam("Gamma", "P3", GM.T3_NumOfWorms, "G1", "G2", "G3", "G4", "G5", "G6", 1, 3, "f", "sp3", false, 2, 0, "", "", "", "") end
end
function lib_SetupMinesAndOildrums() mineCalls = mineCalls + 1 end
)LUA";

// stdvs's Initialise in short: the set-up, Reinitialise, the mines.
constexpr char kStdvs[] = R"LUA(
function Initialise()
  lib_SetupMultiplayerWormsAndTeams()
  lib_SetupMinesAndOildrums()
end
)LUA";

// The Erg deferred chunk (erg/luagen.cpp kDeferredOpen/Close): it redefines Initialise at load and wraps the outer set-up.
constexpr char kErgDeferred[] = R"LUA(
ergCalls = 0
local ergInit = Initialise
function Initialise()
    local ergSetup = lib_SetupMultiplayerWormsAndTeams
    lib_SetupMultiplayerWormsAndTeams = function()
        ergSetup()
        ergCalls = ergCalls + 1
    end
    ergInit()
    lib_SetupMultiplayerWormsAndTeams = ergSetup
end
)LUA";

struct Run {
    std::string error, callError;
    int worms = 0;                       // active worm containers
    int wormIndex = -1, setupCalls = 0, mineCalls = 0, ergCalls = -1;
    std::vector<std::string> names;      // container 0..15
    std::vector<int> team;
    std::vector<float> energy;
    bool restored = false;               // lib_SetupMultiplayerTeam / lib_SetupMinesAndOildrums are the originals again
    Calls calls;
};

bool Do(lua_State* L, const std::string& text, const char* name, std::string* err) {
    if (luaL_loadbuffer(L, text.data(), text.size(), name) || lua_pcall(L, 0, 0, 0)) {
        *err = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        return false;
    }
    return true;
}

// The VM's order: melangeTeams and the chunk at VM creation, then the libraries, then the level list, then Init calls
// melangeInitialise.
Run RunVm(bool wrapTeams, std::vector<int> counts, bool erg, bool base, const char* extra = "") {
    Run r;
    g_calls = Calls{};
    lua_State* L = lua_open();
    if (base) luaopen_base(L);
    lua_register(L, t::kHookName, &LuaHook);
    if (!Do(L, t::WrapChunk(wrapTeams), "=melangeTeams", &r.error)) {
        lua_close(L);
        return r;
    }
    std::string gm = "GMData = {NumberOfTeams = " + std::to_string(counts.size());
    for (size_t i = 0; i < counts.size(); ++i) gm += ", T" + std::to_string(i + 1) + "_NumOfWorms = " + std::to_string(counts[i]);
    gm += "}\n";
    std::string list = std::string(kStdvs) + extra;
    if (erg) list += kErgDeferred;
    if (!Do(L, std::string(kLibHelp) + gm, "=lib_help", &r.error) ||
        !Do(L, "origTeamRef = lib_SetupMultiplayerTeam origMinesRef = lib_SetupMinesAndOildrums\n", "=refs", &r.error) ||
        !Do(L, list, "=list", &r.error)) {
        lua_close(L);
        return r;
    }
    lua_getglobal(L, t::kEntryName);
    if (lua_pcall(L, 0, 0, 0)) {
        r.callError = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
    }
    lua_getglobal(L, "worms");
    for (int i = 0; i < 16; ++i) {
        lua_pushnumber(L, static_cast<float>(i));
        lua_gettable(L, -2);
        std::string name;
        int team = -1;
        float e = 0;
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "Active");
            lua_gettable(L, -2);
            const bool active = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            lua_pushstring(L, "Name");
            lua_gettable(L, -2);
            name = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
            lua_pop(L, 1);
            lua_pushstring(L, "TeamIndex");
            lua_gettable(L, -2);
            team = static_cast<int>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_pushstring(L, "Energy");
            lua_gettable(L, -2);
            e = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            r.worms += active ? 1 : 0;
        }
        lua_pop(L, 1);
        r.names.push_back(name);
        r.team.push_back(team);
        r.energy.push_back(e);
    }
    lua_pop(L, 1);
    auto num = [&](const char* g) {
        lua_getglobal(L, g);
        const int v = lua_isnumber(L, -1) ? static_cast<int>(lua_tonumber(L, -1)) : -1;
        lua_pop(L, 1);
        return v;
    };
    r.wormIndex = num("WormIndex");
    r.setupCalls = num("setupCalls");
    r.mineCalls = num("mineCalls");
    r.ergCalls = num("ergCalls");
    lua_getglobal(L, "origTeamRef");
    lua_getglobal(L, "lib_SetupMultiplayerTeam");
    lua_getglobal(L, "origMinesRef");
    lua_getglobal(L, "lib_SetupMinesAndOildrums");
    r.restored = lua_rawequal(L, -4, -3) && lua_rawequal(L, -2, -1);
    lua_pop(L, 4);
    r.calls = g_calls;
    lua_close(L);
    return r;
}

void TestChunk() {
    for (int base = 0; base <= 1; ++base) {
        const std::string tag = base ? " (base library, pcall)" : " (no base library: no pcall)";
        {
            const Run r = RunVm(false, {6, 6}, false, base);
            Expect(r.error.empty() && r.callError.empty(), "6/6 runs: " + r.error + r.callError + tag);
            Expect(r.worms == 12 && r.wormIndex == 12 && r.calls.names == 0 && r.calls.teams == 0, "6/6: 12 worms, none added" + tag);
            Expect(r.calls.mines == 1 && r.mineCalls == 1 && r.calls.leave == 1 && r.calls.leaveOk && r.calls.leavePcall == (base != 0),
                   "the mines hook ran once before the mines; leave reported" + tag);
            Expect(r.restored, "the library functions are the originals again" + tag);
        }
        {
            const Run r = RunVm(true, {6, 6}, false, base);
            Expect(r.callError.empty() && r.worms == 12 && r.calls.teams == 0, "the team wrap with 6/6 changes nothing" + tag);
        }
        {
            const Run r = RunVm(true, {8, 8}, false, base);
            Expect(r.error.empty() && r.callError.empty(), "8/8 runs: " + r.error + r.callError + tag);
            Expect(r.worms == 16 && r.wormIndex == 16 && r.calls.teams == 2 && r.calls.names == 4, "8/8: 16 worms" + tag);
            Expect(r.names[6] == "Prince Spiky II" && r.names[7] == "Gordon II" && r.names[14] == "Kingston II" && r.names[15] == "Worm 8",
                   "worms 7 and 8 named from W1/W2 (an empty W2: Worm 8): " + r.names[6] + ", " + r.names[7] + ", " + r.names[14] + ", " +
                       r.names[15] + tag);
            bool teamsOk = true;
            for (int i = 0; i < 16; ++i) teamsOk = teamsOk && r.team[i] == (i < 8 ? 0 : 1);
            Expect(teamsOk, "worms 0-7 team 0, 8-15 team 1 (TeamIndex held for 7-8, then counted up)" + tag);
            Expect(r.energy[6] == r.energy[5] && r.energy[7] == 125.f && r.energy[15] == r.energy[13] && r.energy[15] == 100.f,
                   "Energy copied from the team's 6th worm (handicap included)" + tag);
            Expect(r.restored && r.calls.mines == 1, "unwrapped; mines hook once" + tag);
        }
        {
            const Run r = RunVm(true, {6, 5, 5}, false, base);
            Expect(r.callError.empty() && r.worms == 16 && r.calls.teams == 0, "6/5/5: 16 worms, no wrap needed" + tag);
        }
        {
            const Run r = RunVm(true, {8, 7}, false, base);
            Expect(r.worms == 15 && r.names[6] == "Prince Spiky II" && r.names[7] == "Gordon II" && r.names[14] == "Kingston II" &&
                       r.team[14] == 1,
                   "8/7: 15 worms, team 2 gets worm 7 only" + tag);
        }
        {   // review c: the Erg deferred chunk redefines Initialise; worms 7-8 are created exactly once
            const Run r = RunVm(true, {8, 8}, true, base);
            Expect(r.callError.empty() && r.ergCalls == 1 && r.setupCalls == 1, "the Erg deferred wrap ran once: " + r.callError + tag);
            Expect(r.worms == 16 && r.wormIndex == 16 && r.calls.teams == 2 && r.calls.names == 4,
                   "with the Erg deferred chunk 8 worms per team are created exactly once" + tag);
            Expect(r.restored, "unwrapped after the Erg chunk" + tag);
        }
        {   // a level whose Initialise calls melangeInitialise (or the guard): no second install, no recursion
            const Run r = RunVm(true, {8, 8}, false, base, "local inner = Initialise\nfunction Initialise() inner() melangeInitialise() end\n");
            Expect(r.callError.empty() && r.worms == 16 && r.calls.teams == 2 && r.calls.leave == 1,
                   "melangeInitialise inside Initialise is a no-op (the busy guard)" + tag);
        }
    }
    {   // an Initialise that raises: under pcall the wraps go and the error is raised again for the engine's pcall
        const Run r = RunVm(true, {8, 8}, false, true, "function Initialise() lib_SetupMultiplayerWormsAndTeams() error(\"boom\", 0) end\n");
        Expect(r.callError == "boom" && r.restored && r.calls.leave == 1 && !r.calls.leaveOk && r.worms == 16,
               "a raising Initialise: unwrapped, reported, raised again: " + r.callError);
    }
    {   // no Initialise in the VM
        g_calls = Calls{};
        lua_State* L = lua_open();
        lua_register(L, t::kHookName, &LuaHook);
        std::string err;
        Expect(Do(L, t::WrapChunk(true), "=c", &err) && Do(L, "melangeInitialise()\n", "=call", &err) && g_calls.noinit == 1,
               "no Initialise: reported, nothing run: " + err);
        lua_close(L);
    }
    {   // no lib_SetupMultiplayerTeam (a mode that sets worms up otherwise)
        g_calls = Calls{};
        lua_State* L = lua_open();
        lua_register(L, t::kHookName, &LuaHook);
        std::string err;
        Expect(Do(L, t::WrapChunk(true), "=c", &err) && Do(L, "function Initialise() end\nmelangeInitialise()\n", "=call", &err) &&
                   g_calls.noteam == 1 && g_calls.leave == 1,
               "no lib_SetupMultiplayerTeam: reported: " + err);
        lua_close(L);
    }
}

// Wormpot's SetSpecialistTeam(NumWorms, Team) raises at 7 or 8 worms (its 6x6 table): with a count over 6 the wrap makes it see 6.
std::string RunSpecialist(bool wrapTeams, int n) {
    lua_State* L = lua_open();
    luaopen_base(L);
    lua_register(L, t::kHookName, &LuaHook);
    std::string err;
    const std::string body = R"LUA(
function SetSpecialistTeam(n, team) seen = n end
origRef = SetSpecialistTeam
function Initialise() end
melangeInitialise()
)LUA" + std::string("SetSpecialistTeam(") + std::to_string(n) + R"LUA(, 0)
out = seen .. ',' .. tostring(SetSpecialistTeam == origRef)
)LUA";
    if (!Do(L, t::WrapChunk(wrapTeams), "=c", &err) || !Do(L, body, "=body", &err)) {
        lua_close(L);
        return "ERR:" + err;
    }
    lua_getglobal(L, "out");
    std::string out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "(nil)";
    lua_close(L);
    return out;
}

void TestSpecialistClamp() {
    Expect(RunSpecialist(true, 8) == "6,false", "a count over 6: SetSpecialistTeam(8) sees 6: " + RunSpecialist(true, 8));
    Expect(RunSpecialist(true, 7) == "6,false", "a count over 6: SetSpecialistTeam(7) sees 6");
    Expect(RunSpecialist(true, 4) == "4,false", "a count over 6: SetSpecialistTeam(4) is unchanged");
    Expect(RunSpecialist(false, 8) == "8,true", "no count over 6: SetSpecialistTeam is not wrapped (8 passes through): " + RunSpecialist(false, 8));
    lua_State* L = lua_open();
    luaopen_base(L);
    lua_register(L, t::kHookName, &LuaHook);
    std::string err;
    Expect(Do(L, t::WrapChunk(true), "=c", &err) && Do(L, "function Initialise() end\nmelangeInitialise()\n", "=call", &err),
           "a level without Wormpot (no SetSpecialistTeam): runs: " + err);
    lua_close(L);
}
// ---------------------------------------------------------------- 0.20 w32 Lua (name helpers, Survivor, unspawn wrap, clamp)
// A fake match VM: 4 teams x 8 worms in containers named by lib_GetWormContainerName (the 32-slot helper when installed,
// else the stock 18-name one), run through melangeInitialise; `scenario` then sets global `out` (a string) from what it
// calls after Initialise. Returns "ERR:..." on a Lua error.
constexpr char kW32Base[] = R"LUA(
cont = {}
unspawned = {}
data = {}
function GetData(k) return data[k] end
function SetData(k, v) data[k] = v end
function SendIntMessage(m, i) if m == 'WXWormManager.UnspawnWorm' then unspawned[table.getn(unspawned) + 1] = i end end
function SendMessage(m) end
function lib_GetWormContainerName(i)
  local t = {'Worm.Data00','Worm.Data01','Worm.Data02','Worm.Data03','Worm.Data04','Worm.Data05','Worm.Data06','Worm.Data07',
             'Worm.Data08','Worm.Data09','Worm.Data10','Worm.Data11','Worm.Data12','Worm.Data13','Worm.Data14','Worm.Data15',
             'Worm.Data16','Worm.Data17',''}
  return t[i + 1]
end
function lib_GetWormInventoryName(i) if i > 15 then return '' end return 'Inventory.Worm' .. i end
function lib_GetWormName(i)
  if i < 0 then return '' end
  if 16 < i then return '' end
  return QueryContainer(lib_GetWormContainerName(i)).Name
end
function QueryContainer(n) return cont[n] end
function EditContainer(n) return n, cont[n] end
function CloseContainer(l) end
function CopyContainer(src, dst)
  local t = {}
  for k, v in pairs(cont[src]) do t[k] = v end
  cont[dst] = t
end
origContainerName = lib_GetWormContainerName
origWormName = lib_GetWormName
origInventoryName = lib_GetWormInventoryName
function lib_SetupMultiplayer()
  for i = 0, 31 do
    cont[string_name(i)] = {Active = true, TeamIndex = math.floor(i / 8), Name = 'w' .. i}
  end
end
function string_name(i)
  local d = {[0]='00','01','02','03','04','05','06','07','08','09','10','11','12','13','14','15','16','17','18','19','20','21','22','23','24','25','26','27','28','29','30','31'}
  return 'Worm.Data' .. d[i]
end
origSetupMultiplayer = lib_SetupMultiplayer
function SetSpecialistTeam(n, team) specialistArg = n end
origSpecialist = SetSpecialistTeam
)LUA";

std::string RunW32(bool wrapTeams, bool w32, const std::string& level, const std::string& scenario) {
    lua_State* L = lua_open();
    luaopen_base(L);
    luaopen_math(L);
    luaopen_table(L);
    lua_register(L, t::kHookName, &LuaHook);
    std::string err;
    std::string all = std::string(kW32Base) + level + "\nlocal ok = melangeInitialise()\n" + scenario;
    if (!Do(L, t::WrapChunk(wrapTeams, w32), "=melangeTeams", &err) || !Do(L, all, "=w32case", &err)) {
        lua_close(L);
        return "ERR:" + err;
    }
    lua_getglobal(L, "out");
    std::string out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "(nil)";
    lua_close(L);
    return out;
}

void TestW32Lua() {
    // chunk compiles in all four shapes
    for (int w = 0; w <= 1; ++w)
        for (int s = 0; s <= 1; ++s) {
            lua_State* L = lua_open();
            luaopen_base(L);
            std::string err;
            Expect(luaL_loadbuffer(L, t::WrapChunk(w != 0, s != 0).data(), t::WrapChunk(w != 0, s != 0).size(), "=c") == 0 &&
                       !lua_pcall(L, 0, 0, 0),
                   std::string("the wrap chunk compiles and runs: wrapTeams ") + (w ? "1" : "0") + " w32 " + (s ? "1" : "0"));
            lua_close(L);
        }
    const std::string stdvs = "function Initialise() lib_SetupMultiplayer() end\n";
    {   // slots 16: none of the 32-mode helpers appear
        const std::string r = RunW32(false, false, stdvs,
            "out = tostring(lib_GetWormContainerName == origContainerName) .. tostring(lib_GetWormName == origWormName) .. "
            "tostring(lib_GetWormContainerName(18) == '') .. tostring(lib_GetWormContainerName(20) == nil)");
        Expect(r == "truetruetruetrue", "slots 16: the name helpers are the originals: " + r);
    }
    {   // slots 32: helpers
        const std::string r = RunW32(false, true, stdvs,
            "out = lib_GetWormContainerName(0) .. ',' .. lib_GetWormContainerName(31) .. ',[' .. lib_GetWormContainerName(32) .. "
            "'],' .. tostring(lib_GetWormContainerName(33)) .. ',' .. lib_GetWormInventoryName(0) .. ',' .. lib_GetWormInventoryName(31) .. "
            "',[' .. lib_GetWormInventoryName(32) .. '],' .. tostring(lib_GetWormInventoryName(33)) .. ',' .. lib_GetWormName(31) .. ',[' .. "
            "lib_GetWormName(32) .. '],[' .. lib_GetWormName(-1) .. '],' .. lib_GetWormName(16)");
        Expect(r == "Worm.Data00,Worm.Data31,[],nil,Inventory.Worm00,Inventory.Worm31,[],nil,w31,[],[],w16",
               "slots 32: container/inventory names 0..31, '' at 32, nil above; lib_GetWormName guard 31: " + r);
    }
    {   // Survivor (UpdateCounter, no Land_NewShape / Crate_Destroyed): slots 16+ that are not their team's lowest go inactive
        const std::string surv = "function UpdateCounter() end\nfunction Initialise() lib_SetupMultiplayer()\n"
            "for i = 0, 15 do local c = QueryContainer(lib_GetWormContainerName(i)) end end\n";
        const std::string scn = "local n, list = 0, '' for i = 0, 31 do if cont[string_name(i)].Active then n = n + 1 "
            "if i >= 16 then list = list .. i .. ',' end end end out = n .. '|' .. list .. '|' .. tostring(lib_SetupMultiplayer == origSetupMultiplayer)";
        const std::string r = RunW32(false, true, surv, scn);
        Expect(r == "18|16,24,|true", "Survivor 4x8 (the script's own 0..15 loop is not emulated): slots 16 and 24 (lowest of teams 2, 3) stay active past 15; lib_SetupMultiplayer restored: " + r);
        const std::string r16 = RunW32(false, false, surv, scn);
        Expect(r16 == "32|16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,|true", "Survivor with slots 16: no post-step: " + r16);
        // not Survivor (a level without UpdateCounter): worms are left alone
        const std::string rs = RunW32(false, true, stdvs, scn);
        Expect(rs == "32|16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,|true", "a level that is not Survivor keeps every worm active: " + rs);
    }
    {   // Stale slots 16..31 (gt-w32-local): a 32-slot match resets Worm.Data16..31 before the set-up, so a slot this
        // match does not fill (8/7/6/5 leaves 26..31) carries nothing of the last match; slots 0..15 are not touched
        const std::string stale =
            "for i = 0, 31 do cont[string_name(i)] = {Active = true, PlayedInGame = true, TeamIndex = 3, Name = 'old' .. i, Poison = 1} end\n"
            "function lib_SetupMultiplayer() for i = 0, 25 do local l, e = EditContainer(string_name(i)) e.Active = true e.Name = 'w' .. i end end\n"
            "function Initialise() lib_SetupMultiplayer() end\n";
        const std::string blank = std::string("cont['") + t::w32::kBlankWorm + "'] = {Active = false, PlayedInGame = false, TeamIndex = 0, Name = ''}\n";
        const std::string scn =
            "local function d(i) local c = cont[string_name(i)] return c.Name .. ':' .. tostring(c.Active) .. ':' .. tostring(c.PlayedInGame) .. ':' .. tostring(c.Poison) .. ':' .. tostring(c.TeamIndex) end "
            "out = d(15) .. '|' .. d(16) .. '|' .. d(25) .. '|' .. d(26) .. '|' .. d(31)";
        const std::string rb = RunW32(false, true, blank + stale, scn);
        Expect(rb == "w15:true:true:1:3|w16:true:false:nil:0|w25:true:false:nil:0|:false:false:nil:0|:false:false:nil:0",
               "slots 32 with the boot blank: 16..31 copied from it before the set-up (26..31 blank), 0..15 untouched: " + rb);
        const std::string rf = RunW32(false, true, stale, scn);
        Expect(rf == "w15:true:true:1:3|w16:true:false:1:3|w25:true:false:1:3|:false:false:1:3|:false:false:1:3",
               "slots 32 without the blank: Active, PlayedInGame and Name of 16..31 cleared field by field: " + rf);
        const std::string r16 = RunW32(false, false, blank + stale, scn);
        Expect(r16 == "w15:true:true:1:3|w16:true:true:1:3|w25:true:true:1:3|old26:true:true:1:3|old31:true:true:1:3",
               "slots 16: Worm.Data16..31 are not touched: " + r16);
    }
    {   // MultiplayerDestruction: team 2 dies -> its worms 16..23 are unspawned, once
        const std::string md =
            "function UpdateCounter() end\nfunction Land_NewShape() end\ndead = {}\n"
            "function DoOncePerTurnFunctions() for t = 0, 3 do if GetData('DestructionTeamDied.' .. t) == 0 and dead[t] then "
            "for i = 0, 15 do local c = QueryContainer(lib_GetWormContainerName(i)) if c.TeamIndex == t then SendIntMessage('WXWormManager.UnspawnWorm', i) end end "
            "SetData('DestructionTeamDied.' .. t, 1) end end end\n"
            "function Initialise() lib_SetupMultiplayer() for t = 0, 3 do SetData('DestructionTeamDied.' .. t, 0) end end\n";
        const std::string scn = "dead[2] = true DoOncePerTurnFunctions() local a = table.getn(unspawned) DoOncePerTurnFunctions() "
            "dead[3] = true DoOncePerTurnFunctions() local l = '' for i = 1, table.getn(unspawned) do l = l .. unspawned[i] .. ',' end out = a .. '|' .. l";
        const std::string r = RunW32(false, true, md, scn);
        Expect(r == "8|16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,", "MultiplayerDestruction: team 2 then team 3 unspawn 16..23 and 24..31, each once: " + r);
        const std::string r16 = RunW32(false, false, md, scn);
        Expect(r16 == "0|", "MultiplayerDestruction with slots 16: no wrap (the original loop sees 0..15 only): " + r16);
    }
    {   // StatueDefend: g_TeamStatues goes to -1
        const std::string sd =
            "function UpdateCounter() end\nfunction Crate_Destroyed() end\n"
            "function DoOncePerTurnFunctions() for t = 0, 3 do if g_TeamStatues[t + 1] == 0 then g_TeamStatues[t + 1] = -1 "
            "for i = 0, 15 do local c = QueryContainer(lib_GetWormContainerName(i)) if c.TeamIndex == t then SendIntMessage('WXWormManager.UnspawnWorm', i) end end end end end\n"
            "function Initialise() lib_SetupMultiplayer() g_TeamStatues = {1, 1, 1, 1} end\n";
        const std::string scn = "g_TeamStatues[4] = 0 DoOncePerTurnFunctions() DoOncePerTurnFunctions() local l = '' "
            "for i = 1, table.getn(unspawned) do l = l .. unspawned[i] .. ',' end out = l";
        const std::string r = RunW32(false, true, sd, scn);
        Expect(r == "24,25,26,27,28,29,30,31,", "StatueDefend: team 3's worms 24..31 unspawn once: " + r);
    }
    {   // Wormpot clamp: present only with a count over 6 (wrapTeams), in 16- and 32-mode
        const std::string scn = "SetSpecialistTeam(8, 0) local a = specialistArg SetSpecialistTeam(4, 0) out = a .. ',' .. specialistArg .. ',' .. "
            "tostring(SetSpecialistTeam == origSpecialist)";
        Expect(RunW32(true, false, stdvs, scn) == "6,4,false", "clamp on with a count over 6, slots 16: " + RunW32(true, false, stdvs, scn));
        Expect(RunW32(true, true, stdvs, scn) == "6,4,false", "clamp on with a count over 6, slots 32");
        Expect(RunW32(false, false, stdvs, scn) == "8,4,true", "no clamp when no count is over 6, slots 16");
        Expect(RunW32(false, true, stdvs, scn) == "8,4,true", "no clamp when no count is over 6, slots 32");
        // a level without Wormpot (no SetSpecialistTeam): nothing breaks
        lua_State* L = lua_open();
        luaopen_base(L);
        lua_register(L, t::kHookName, &LuaHook);
        std::string err;
        Expect(Do(L, t::WrapChunk(true, true), "=c", &err) && Do(L, "function Initialise() end\nmelangeInitialise()\n", "=call", &err),
               "no SetSpecialistTeam / UpdateCounter / lib_SetupMultiplayer: runs: " + err);
        lua_close(L);
    }
}
// ---------------------------------------------------------------- teams 5..8 (Melange 0.21)
// Containers by name; lib_SetupMultiplayerTeam notes its 20 arguments.
constexpr char kT8Base[] = R"LUA(
cont = {}
for i = 0, 7 do
  cont['Team.Data0' .. i] = {Active = true, AlliedGroup = i, Surrendered = false, Name = 'old' .. i}
  cont['Inventory.Team0' .. i] = {x = 'old'}
  cont['TeamPersist.Data0' .. i] = {x = 'old'}
end
cont['Team.Data.T8Blank'] = {AlliedGroup = 3, Name = ''}
cont['Inventory.Team.T8Blank'] = {x = 'blank'}
cont['TeamPersist.Data.T8Blank'] = {x = 'blank'}
cont['Inventory.WeaponDelays.Default'] = {x = 'delays'}
round = 0
function GetData(n) if n == 'GameOver.RoundNumber' then return round end end
function QueryContainer(n) return cont[n] end
function EditContainer(n) return n, cont[n] end
function CloseContainer(l) end
function CopyContainer(src, dst)
  local t = {}
  for k, v in pairs(cont[src]) do t[k] = v end
  cont[dst] = t
end
setups = {}
WormIndex = 0
TeamIndex = 0
function lib_SetupMultiplayerWorm(n, s, e) WormIndex = WormIndex + 1 end
function lib_GetWormContainerName(i) return i end
function lib_SetupMultiplayerTeam(TeamName, PlayerName, NumWorms, W1, W2, W3, W4, W5, W6, Skill, Grave, Flag, Speech, IsLocal, AlliedGroup, Handicap, Hat, Glasses, Tash, Gloves)
  local lock, team = EditContainer(lib_GetTeamContainerName(TeamIndex))
  team.Active = true
  team.Name = TeamName
  team.AlliedGroup = AlliedGroup
  table.insert(setups, TeamName .. ',' .. PlayerName .. ',' .. NumWorms .. ',' .. W1 .. ',' .. W6 .. ',' .. Skill .. ',' .. Grave .. ',' .. Flag .. ',' .. Speech .. ',' .. tostring(IsLocal) .. ',' .. AlliedGroup .. ',' .. Handicap .. ',' .. Hat .. ',' .. Glasses .. ',' .. Tash .. ',' .. Gloves)
  for i = 1, NumWorms do WormIndex = WormIndex + 1 end
  TeamIndex = TeamIndex + 1
end
function lib_GetTeamContainerName(i) return 'Team.Data0' .. i end
function lib_SetupMultiplayerWormsAndTeams()
  for i = 1, 4 do lib_SetupMultiplayerTeam('H' .. i, 'p', 2, '', '', '', '', '', '', 0, 0, '', '', true, i - 1, 0, '', '', '', '') end
end
origAllRef = lib_SetupMultiplayerWormsAndTeams
function Initialise()
  for t = 0, 3 do lib_SetupTeamWeaponDelays(t, 'Inventory.WeaponDelays.Default') end
  lib_SetupMultiplayerWormsAndTeams()
end
)LUA";

std::string RunT8(int extra, int worms, const std::string& pre, const std::string& scenario) {
    g_extra.clear();
    for (int i = 0; i < extra; ++i) {
        t::TeamBlock b;
        const std::string n = std::to_string(i + 5);
        b.str[t::kIsName] = "Team" + n;
        b.str[t::kIsPlayer] = "ST:" + n;
        b.str[t::kIsW1] = "w1";
        b.str[t::kIsW6] = "w6";
        b.str[t::kIsFlag] = "fl";
        b.str[t::kIsSpeech] = "sp";
        b.str[t::kIsHat] = "ha";
        b.str[t::kIsGlasses] = "gs";
        b.str[t::kIsTash] = "ta";
        b.str[t::kIsGloves] = "gl";
        b.num[t::kInWorms] = worms;
        b.num[t::kInSkill] = 2;
        b.num[t::kInGrave] = 5;
        b.num[t::kInAlly] = i;
        b.num[t::kInHandicap] = 1;
        b.isLocal = 1;
        g_extra.push_back(b);
    }
    lua_State* L = lua_open();
    luaopen_base(L);
    luaopen_table(L);
    lua_register(L, t::kHookName, &LuaHook);
    std::string err, out;
    if (!Do(L, t::WrapChunk(worms > 6, false, true), "=melangeTeams", &err) || !Do(L, std::string(kT8Base) + pre + "\nmelangeInitialise()\n" + scenario, "=t8case", &err))
        out = "ERR:" + err;
    else {
        lua_getglobal(L, "out");
        out = lua_isstring(L, -1) ? lua_tostring(L, -1) : "(nil)";
    }
    lua_close(L);
    return out;
}

void TestTeams8() {
    const std::string list = "out = '' .. WormIndex for i = 0, 7 do local c = cont['Team.Data0' .. i] out = out .. ' ' .. c.Name .. ':' .. c.AlliedGroup .. "
                             "(c.Active and 'A' or '-') .. (c.Surrendered and 'S' or '-') end\n";
    Expect(RunT8(2, 3, "", list) == "14 H1:0A- H2:1A- H3:2A- H4:3A- Team5:0A- Team6:1A- :0-S :0-S", "6 teams: two set up, two unused: " + RunT8(2, 3, "", list));
    Expect(RunT8(0, 3, "", list) == "8 H1:0A- H2:1A- H3:2A- H4:3A- :0-S :0-S :0-S :0-S", "mode 8 with 4 teams: the unused four are reset: " + RunT8(0, 3, "", list));
    Expect(RunT8(4, 8, "", list).rfind("40 H1", 0) == 0, "8 worms: teams 5..8 go through the wrap for worms 7 and 8: " + RunT8(4, 8, "", list));
    Expect(RunT8(1, 3, "", "out = setups[5]\n") == "Team5,ST:5,3,w1,w6,2,5,fl,sp,true,0,1,ha,gs,ta,gl", "the 20 arguments, in order: " + RunT8(1, 3, "", "out = setups[5]\n"));
    Expect(RunT8(1, 3, "", "out = lib_GetTeamContainerName(7) .. ' ' .. lib_GetTeamInventoryName(4) .. ' ' .. lib_GetTeamName(4) .. ' [' .. lib_GetTeamName(8) .. lib_GetTeamName(-1) .. ']'\n") ==
               "Team.Data07 Inventory.Team04 Team5 []", "the name helpers know 8 teams");
    Expect(RunT8(1, 3, "", "out = '' for i = 0, 7 do out = out .. (cont['Inventory' .. i .. '.WeaponDelays'].x == 'delays' and 1 or 0) end\n") == "11111111", "every team's weapon delays are set");
    const std::string persist = "out = cont['TeamPersist.Data06'].x .. ' ' .. cont['Inventory.Team06'].x .. ' ' .. cont['TeamPersist.Data02'].x\n";
    Expect(RunT8(1, 3, "", persist) == "blank blank old" && RunT8(1, 3, "round = 1", persist) == "old blank old", "the persistent data is reset in round 1 only");
    Expect(RunT8(1, 3, "", "out = lib_SetupMultiplayerWormsAndTeams == origAllRef and 'back' or 'kept'\n") == "back", "the set-up wrap is put back");
    Expect(t::WrapChunk(true, true).find("t8done") == std::string::npos, "without the 8-team tables the chunk has none of it");
    // the counts
    Fake f;
    f.Frontend(4, {4, 4, 4, 4});
    t::Machine m(&f);
    t::Spec s = Worms({8, 8, 8, 8, 6, 5}, true);
    s.slots = 32;
    s.teams8 = true;
    s.extra = 2;
    t::VmResult r = m.Apply(f.Base(), s, &SwapOk, nullptr);
    const t::PlanResult p = t::Plan(s.worms, nullptr, 6, 32);
    bool same = r.ok && r.n == 6 && r.plan.clamped;
    for (int i = 0; i < 8; ++i) same = same && r.counts[i] == p.counts[i];
    Expect(same && f.Counts() == "6/6/5/5" && f.Get(t::kTeamsAt) == 4 && p.total == 32, "6 teams planned over 32 slots, NumberOfTeams stays 4: " + f.Counts());
    m.Restore();
    Expect(f.Counts() == "4/4/4/4", "restored");
    r = m.Apply(f.Base(), s, &SwapNo, nullptr);
    Expect(!r.ok && r.error.find("set-up wrap") != std::string::npos && f.Counts() == "4/4/4/4", "without the wrap an 8-team match is refused: nothing written");
    f.Frontend(3, {4, 4, 4});
    r = m.Apply(f.Base(), s, &SwapOk, nullptr);
    Expect(r.ok && r.n == 3, "no team 5 without a team 4");
    const int c[8] = {4, 4, 4, 4, 3, 2, 0, 0}, d[8] = {4, 4, 4, 4, 3, 1, 0, 0};
    Expect(t::TeamsFnv(6, c, 0) != t::TeamsFnv(6, d, 0) && t::TeamsFnv(4, c, 0) == t::TeamsFnv(4, d, 0), "counts 5..8 are folded with that many teams only");
    for (int type : {1, 2, 3, 11}) Expect(t::LevelRefusal(type, 5) && !t::LevelRefusal(type, 4), "level type " + std::to_string(type) + " takes 4 teams");
    Expect(!t::LevelRefusal(0, 8) && !t::LevelRefusal(-1, 8), "a normal level takes 8");
}

// ---------------------------------------------------------------- the roster (Melange 0.21)
// Two people online as begin-game leaves them; `joiner` gives the unused blocks the junk a joiner's hold (probe V2).
t::InitImage Start(int n, bool joiner = false) {
    t::InitImage g;
    g.n = n;
    for (int i = 0; i < 4; ++i) {
        t::TeamBlock& b = g.t[i];
        g.allyTeam[i] = i < n ? i : -1;
        b.num[t::kInAlly] = i;
        b.num[t::kInFirst] = i < n ? 2 : -1;
        if (i < n) {
            b.str[t::kIsName] = "Team" + std::to_string(i);
            b.str[t::kIsPlayer] = "ST:dbba" + std::to_string(i);
            b.str[t::kIsSpeech] = "vo" + std::to_string(i);
            b.str[t::kIsFlag] = "Flag" + std::to_string(i);
            b.str[t::kIsHat] = "Hat" + std::to_string(i);
            b.num[t::kInWorms] = 4;
            b.num[t::kInHandicap] = 1;
            b.custom = static_cast<uintptr_t>(0x100 + i);
        } else if (joiner) {
            b.str[t::kIsName] = "TeamName3";
            b.isLocal = 1;
            b.num[t::kInSkill] = 4;
            b.custom = 0x777;
        }
    }
    return g;
}
t::RosterAi Ai(const char* name, const char* owner, int level = 3, int side = 0, int worms = 4) {
    t::RosterAi a;
    a.name = name;
    a.owner = owner;
    a.level = level;
    a.side = side;
    a.worms = worms;
    a.speech = "vopersona";
    a.cosmetics = {{"hat", "HatP"}, {"grave", "3"}};
    a.wormNames[0] = "Osk";
    return a;
}
t::RosterSpec Doc(std::vector<t::RosterAi> ai, std::vector<std::vector<std::string>> sides = {}) {
    t::RosterSpec s;
    s.has = true;
    s.ai = std::move(ai);
    s.sides = std::move(sides);
    return s;
}
std::string Allies(const t::InitImage& g) {
    std::string s;
    for (int i = 0; i < g.n; ++i) s += std::to_string(g.t[i].num[t::kInAlly]);
    s += " start " + std::to_string(g.allyToStart) + " q";
    for (int a : g.allyTeam) s += " " + std::to_string(a);
    return s;
}

void TestRoster() {
    t::RosterOptions net;
    net.online = true;
    {   // 2 people + 2 AI teams: after the people in roster order, human-flagged, their owners' keys
        const auto spec = Doc({Ai("One", "ST:dbba1"), Ai("Two", "ST:dbba0", 6, 0, 8)});
        const auto r = t::ComposeRoster(Start(2), spec, net);
        Expect(r.errors.empty() && r.img.n == 4 && r.humans == 2 && r.ai[1] == -1 && r.ai[2] == 0 && r.ai[3] == 1, "two AI teams follow the people");
        const t::TeamBlock& b = r.img.t[2];
        Expect(b.str[t::kIsName] == "One" && b.str[t::kIsPlayer] == "ST:dbba1" && b.num[t::kInSkill] == 0 && b.num[t::kInFirst] == 0 &&
                   b.num[t::kInHandicap] == 0 && b.custom == 0x101,
               "the block is the owner's, human-flagged");
        Expect(b.str[t::kIsSpeech] == "vopersona" && b.str[t::kIsHat] == "HatP" && b.str[t::kIsGloves].empty() && b.str[t::kIsFlag] == "Flag1" &&
                   b.num[t::kInGrave] == 3,
               "the persona's look and voice");
        Expect(b.str[t::kIsW1] == "Osk" && b.str[t::kIsW2] == "Worm 2", "the worm names");
        Expect(r.worms[0] == 0 && r.worms[2] == 4 && r.worms[3] == 8, "the counts to plan with");
        Expect(Allies(r.img) == "0123 start 0 q 0 1 2 3", "each on a side of its own: " + Allies(r.img));
        Expect(r.img.t[0] == Start(2).t[0] && r.img.t[1] == Start(2).t[1], "the people's blocks are unchanged");
        // probe V2: peers whose unused blocks differ get the same start data
        Expect(t::ComposeRoster(Start(2, true), spec, net).img == r.img, "the joiner's unused blocks leave nothing behind");
        // a test key on one online machine changes nothing
        t::RosterOptions bad = net;
        bad.stock = bad.only = true;
        Expect(t::ComposeRoster(Start(2), spec, bad).img == r.img, "StockRoster and RosterOnly do nothing online");
    }
    {   // seats: the AI plays its owner's own team; nothing of the start data changes
        t::RosterAi one = Ai("Phone 1", "ST:dbba0", 1), two = Ai("Phone 2", "ST:dbba1", 1);
        one.seat = two.seat = true;
        const auto g = Start(2);
        auto r = t::ComposeRoster(g, Doc({one, two}), net);
        Expect(r.errors.empty() && r.img == g && r.humans == 2 && r.ai[0] >= 0 && r.ai[1] >= 0 && r.ai[0] != r.ai[1] && r.ai[2] == -1,
               "two seats: the people's own teams, unchanged");
        Expect(r.ai[0] == (g.t[0].str[t::kIsPlayer] == "ST:dbba0" ? 0 : 1), "each by its owner");
        r = t::ComposeRoster(g, Doc({one, Ai("Two", "ST:dbba1")}), net);
        Expect(r.errors.empty() && r.img.n == 3 && r.ai[2] == 1 && r.img.t[0] == g.t[0], "a seat beside an added AI team");
        // offline, no owners: the k-th seat is the k-th team, whoever else plays
        t::RosterAi seats[4] = {Ai("A", "", 1), Ai("B", "", 1), Ai("C", "", 1), Ai("D", "", 1)};
        for (t::RosterAi& s : seats) s.seat = true;
        for (int people = 1; people <= 4; ++people)
            for (int cpus = 0; cpus + people <= 4; ++cpus) {
                std::vector<t::RosterAi> ai(seats, seats + people);
                for (int i = 0; i < cpus; ++i) ai.push_back(Ai("Cpu", "", 3));
                t::RosterOptions keep;
                keep.keep = people;
                const auto h = Start(people);
                r = t::ComposeRoster(h, Doc(ai), keep);
                bool ok = r.errors.empty() && r.humans == people && r.img.n == people + cpus;
                for (int i = 0; i < 4; ++i) ok = ok && r.ai[i] == (i < people + cpus ? i : -1);
                for (int i = 0; i < people; ++i) ok = ok && r.img.t[i] == h.t[i];
                for (int i = 0; i < r.img.n; ++i)
                    for (int k = 0; k < i; ++k) ok = ok && r.img.t[i].num[t::kInAlly] != r.img.t[k].num[t::kInAlly];
                Expect(ok, "seats without owners, in slot order");
            }
        t::RosterAi gone = Ai("Phone", "ST:ffff", 1);
        gone.seat = true;
        Expect(!t::ComposeRoster(g, Doc({gone}), net).errors.empty(), "a seat whose owner has no team is an error");
    }
    {   // sides: each person with an AI ally; T2 first in the list
        auto s = Doc({Ai("One", "ST:dbba0", 3, 1), Ai("Two", "ST:dbba1", 3, 2)}, {{"ST:dbba1"}, {"ST:dbba0"}});
        auto r = t::ComposeRoster(Start(2), s, net);
        Expect(Allies(r.img) == "0110 start 0 q 0 1 -1 -1", "sides by player key, numbered in start order: " + Allies(r.img));
        // the people together against one AI team: the stale AllyTeam1 (coopstale) is fixed
        r = t::ComposeRoster(Start(2), Doc({Ai("One", "ST:dbba0", 3, 2)}, {{"ST:dbba0", "ST:dbba1"}}), net);
        Expect(Allies(r.img) == "001 start 0 q 0 2 -1 -1", "people together: " + Allies(r.img));
        auto g = Start(2);
        g.allyToStart = 1;
        g.allyTeam[0] = 1;
        r = t::ComposeRoster(g, Doc({}, {{"ST:dbba0", "ST:dbba1"}}), net);
        Expect(Allies(r.img) == "00 start 0 q 1 -1 -1 -1", "sides alone; a valid AllyTeam is kept, an empty start alliance moves on: " + Allies(r.img));
        s = Doc({Ai("One", "", 3, 1)}, {{"2"}});
        s.sidesNumeric = true;
        r = t::ComposeRoster(Start(2), s, {});
        Expect(Allies(r.img) == "011 start 0 q 0 1 -1 -1", "offline sides by team number: " + Allies(r.img));
        g = Start(2);
        g.t[1].num[t::kInAlly] = 0;   // the frontend allied both people
        g.allyTeam[1] = -1;
        r = t::ComposeRoster(g, Doc({Ai("One", "")}), {});
        Expect(Allies(r.img) == "001 start 0 q 0 2 -1 -1", "no sides: the frontend's alliances stay: " + Allies(r.img));
        r = t::ComposeRoster(Start(2), Doc({Ai("One", "", 3, 2), Ai("Two", "", 3, 2)}), {});
        Expect(Allies(r.img) == "0122 start 0 q 0 1 2 -1", "two AI teams on one side: " + Allies(r.img));
    }
    {   // left out: no owner in the match, no slot
        auto r = t::ComposeRoster(Start(2), Doc({Ai("One", "ST:gone"), Ai("Two", "ST:dbba0")}), net);
        Expect(r.errors.size() == 1 && r.img.n == 3 && r.ai[2] == 1 && r.img.t[2].str[t::kIsName] == "Two", "an owner who left: that team only is left out");
        r = t::ComposeRoster(Start(3), Doc({Ai("One", "ST:dbba0"), Ai("Two", "ST:dbba0")}), net);
        Expect(r.errors.size() == 1 && r.img.n == 4, "a fifth team is reported, not written");
    }
    {   // the 8-team tables: up to 8 teams, at most 4 alliances
        t::RosterOptions o = net;
        o.maxTeams = 8;
        auto r = t::ComposeRoster(Start(2), Doc({Ai("A", "ST:dbba0", 3, 3), Ai("B", "ST:dbba1", 3, 3), Ai("C", "ST:dbba0", 3, 4), Ai("D", "ST:dbba1", 3, 4)}), o);
        Expect(r.errors.empty() && r.img.n == 6 && r.ai[5] == 3 && r.worms[5] == 4 && r.img.t[5].str[t::kIsPlayer] == "ST:dbba1", "2 people + 4 AI teams");
        Expect(Allies(r.img) == "012233 start 0 q 0 1 2 4", "6 teams, 4 alliances: " + Allies(r.img));
        r = t::ComposeRoster(Start(2), Doc({Ai("A", "ST:dbba0"), Ai("B", "ST:dbba0"), Ai("C", "ST:dbba0"), Ai("D", "ST:dbba0", 3, 1)},
                                           {{"ST:dbba0"}, {"ST:dbba1"}}), o);
        Expect(r.errors.size() == 1 && r.errors[0].find("AI team 3 (C): no alliance is free") == 0 && r.img.n == 5 && r.ai[4] == 3 && r.img.t[4].str[t::kIsName] == "D",
               "a fifth alliance: that team only is left out");
        Expect(Allies(r.img) == "01230 start 0 q 0 1 2 3", "the others keep theirs: " + Allies(r.img));
        std::vector<t::RosterAi> many;
        for (int i = 0; i < 7; ++i) many.push_back(Ai("X", "ST:dbba0", 3, 3));
        r = t::ComposeRoster(Start(2), Doc(many), o);
        Expect(r.img.n == 8 && r.errors.size() == 1, "a ninth team is reported");
        auto g = Start(4);
        t::GrowTeams(&g, 7);
        Expect(g.n == 7 && g.t[6].num[t::kInAlly] == 2 && g.t[6].str[t::kIsName] == "Team2 II" && Allies(g) == "0123012 start 0 q 0 1 2 3", "a Test's 7 teams: " + Allies(g));
        const int c[8] = {4, 4, 4, 4, 4, 4, 4, 4}, l[8] = {}, l2[8] = {0, 0, 0, 0, 0, 0, 1, 0};
        Expect(t::FoldRoster(1, 7, g, c, l) != t::FoldRoster(1, 7, g, c, l2), "team 7 is folded");
    }
    {   // offline: local owner (not a frontend CPU team), the test modes
        auto g = Start(2);
        g.t[0].num[t::kInSkill] = 2;
        auto r = t::ComposeRoster(g, Doc({Ai("One", "")}), {});
        Expect(r.errors.empty() && r.img.t[2].str[t::kIsPlayer] == "ST:dbba1" && r.img.t[2].num[t::kInSkill] == 0, "offline the first human-played team's player owns it");
        t::RosterOptions o;
        o.stock = true;
        r = t::ComposeRoster(Start(2), Doc({Ai("One", "", 4), Ai("Two", "", 6)}), o);
        Expect(r.img.t[2].num[t::kInSkill] == 4 && r.img.t[3].num[t::kInSkill] == 5 && r.img.t[0].num[t::kInSkill] == 0, "StockRoster: Skill is the level, God 5");
        o = {};
        o.only = true;
        auto spec = Doc({Ai("One", "", 4, 0, 2), Ai("Two", "", 6, 0, 3)});
        spec.worms[0] = 7;
        r = t::ComposeRoster(Start(2), spec, o);
        Expect(r.img.n == 2 && r.humans == 0 && r.ai[0] == 0 && r.img.t[0].str[t::kIsName] == "One" && r.worms[0] == 2 && r.worms[1] == 3, "RosterOnly: the roster's teams only");
        Expect(Allies(r.img) == "01 start 0 q 0 1 -1 -1", "RosterOnly alliances: " + Allies(r.img));
        // A match the phone starts (rules/local_match.h): the Quick Game's computer team goes, the player's is the phone's.
        auto quick = Start(2);
        quick.t[1].num[t::kInSkill] = 2;
        auto phone = Ai("Phone", "");
        phone.seat = true;
        auto local = Doc({phone, Ai("One", ""), Ai("Two", ""), Ai("Three", "")});
        t::RosterOptions keep;
        keep.keep = 1;
        for (size_t n = 1; n <= 3; ++n) {
            auto d = local;
            d.ai.resize(n + 1);
            r = t::ComposeRoster(quick, d, keep);
            bool ok = r.errors.empty() && r.img.n == static_cast<int>(n) + 1 && r.humans == 1 && r.ai[0] == 0 && r.img.t[0] == quick.t[0];
            for (size_t i = 1; i <= n; ++i) ok = ok && r.ai[i] == static_cast<int>(i) && r.img.t[i].num[t::kInSkill] == 0 && r.img.t[i].num[t::kInAlly] == static_cast<int>(i);
            Expect(ok, "keep 1: the player's own team and " + std::to_string(n) + " opponent(s): " + Allies(r.img));
        }
        keep.online = true;
        Expect(t::ComposeRoster(quick, Doc({}, {{"x"}}), keep).img.n == 2, "keep does nothing online");
        spec.ai.clear();
        Expect(t::ComposeRoster(Start(2), spec, o).img == Start(2), "max or takeover alone (and RosterOnly without AI teams) change nothing");
    }
    {   // names and the fnv
        std::vector<std::string> pool = {"a", "b", "c", "d", "e", "f", "g", "h"}, used, used2;
        std::string n1[6], n2[6], n3[6];
        t::PickNames(pool, 7, &used, n1, 6);
        t::PickNames(pool, 7, &used2, n2, 6);
        bool same = true, distinct = true, fresh = true;
        for (int i = 0; i < 6; ++i) {
            same = same && n1[i] == n2[i];
            for (int k = 0; k < i; ++k) distinct = distinct && n1[i] != n1[k];
        }
        Expect(same && distinct, "the same seed gives the same six names");
        t::PickNames(pool, 8, &used, n3, 6);
        for (int k = 0; k < 6; ++k) fresh = fresh && n3[0] != n1[k] && n3[1] != n1[k];
        Expect(fresh, "names another team has are used last");
        std::string e[2];
        t::PickNames({}, 1, &used, e, 2);
        Expect(e[0].empty() && e[1].empty(), "an empty pool");
        auto g = t::ComposeRoster(Start(2), Doc({Ai("One", "ST:dbba0")}), net).img;
        int c[4] = {4, 4, 4, 0}, l[4] = {0, 0, 3, 0};
        const uint64_t h = t::FoldRoster(1, 3, g, c, l);
        auto g2 = g;
        g2.t[2].str[t::kIsPlayer] = "ST:dbba1";
        auto g3 = g;
        g3.t[2].num[t::kInAlly] = 0;
        int c2[4] = {4, 4, 3, 0}, l2[4] = {0, 0, 4, 0};
        Expect(h != t::FoldRoster(1, 3, g2, c, l) && h != t::FoldRoster(1, 3, g3, c, l) && h != t::FoldRoster(1, 3, g, c2, l) &&
                   h != t::FoldRoster(1, 3, g, c, l2) && h != t::FoldRoster(1, 2, g, c, l) && h != 1 && h == t::FoldRoster(1, 3, g, c, l),
               "the roster fnv counts players, alliances, worms, levels and teams");
    }
}

// GameInitData with strings kept aside (an XString field holds a pointer, so its dword is not a number here).
struct FakeInit final : t::InitMem {
    alignas(4) uint8_t buf[0x190] = {};
    std::map<uint32_t, std::string> str;
    std::map<uintptr_t, int> refs;
    uintptr_t Base() const { return reinterpret_cast<uintptr_t>(buf); }
    bool Read32(uintptr_t a, int32_t* v) override { return std::memcpy(v, reinterpret_cast<const void*>(a), 4), true; }
    bool Write32(uintptr_t a, int32_t v) override { return std::memcpy(reinterpret_cast<void*>(a), &v, 4), true; }
    bool Read8(uintptr_t a, uint8_t* v) override { return *v = *reinterpret_cast<uint8_t*>(a), true; }
    bool Write8(uintptr_t a, uint8_t v) override { return *reinterpret_cast<uint8_t*>(a) = v, true; }
    bool ReadStr(uintptr_t a, std::string* s) override { return *s = str[static_cast<uint32_t>(a - Base())], true; }
    bool WriteStr(uintptr_t a, const std::string& s) override { return str[static_cast<uint32_t>(a - Base())] = s, true; }
    void AddRef(uintptr_t o) override { ++refs[o]; }
    void Release(uintptr_t o) override { --refs[o]; }
};

void TestRosterMemory() {
    FakeInit f;
    const t::InitImage blank{}, start = Start(2, true);
    for (int i = 0; i < 4; ++i) f.refs[start.t[i].custom] += 0;
    t::WriteInit(&f, f.Base(), blank, start);   // the frontend's own data (each custom weapon: one reference, the field's)
    t::InitImage in;
    Expect(t::ReadInit(&f, f.Base(), &in) && in == start, "the image reads back (no two fields share an offset)");
    const auto refs0 = f.refs;
    const auto r = t::ComposeRoster(in, Doc({Ai("One", "ST:dbba1"), Ai("Two", "ST:dbba0")}, {{"ST:dbba0", "ST:dbba1"}}), {});
    Expect(t::WriteInit(&f, f.Base(), in, r.img) && t::ReadInit(&f, f.Base(), &in) && in == r.img, "the roster is written");
    int32_t v = 0;
    f.Read32(f.Base() + 0x14, &v);
    Expect(v == 4 && f.str[0x14c] == "Two" && f.str[0xf4] == "One", "where the engine reads it");
    Expect(f.refs[0x777] == refs0.at(0x777), "the replaced references stay alive for the restore");
    const auto x = t::RestoreInit(&f, f.Base(), start, r.img);
    Expect(x.kept == 0 && x.restored > 0 && t::ReadInit(&f, f.Base(), &in) && in == start && f.refs == refs0, "everything and every reference goes back");
    {   // 6 teams: GameInitData holds 4 of them and goes back whole
        t::RosterOptions o;
        o.maxTeams = 8;
        const auto six = t::ComposeRoster(start, Doc({Ai("A", "", 3, 3), Ai("B", "", 3, 3), Ai("C", "", 3, 4), Ai("D", "", 3, 4)}), o);
        Expect(six.img.n == 6 && t::WriteInit(&f, f.Base(), start, six.img) && f.Read32(f.Base() + 0x14, &v) && v == 4, "NumberOfTeams is 4 of 6");
        const auto z = t::RestoreInit(&f, f.Base(), start, six.img);
        Expect(z.kept == 0 && t::ReadInit(&f, f.Base(), &in) && in == start && f.refs == refs0, "a 6-team start goes back");
    }
    // the frontend changed two fields since: they are left, the rest goes back
    t::WriteInit(&f, f.Base(), start, r.img);
    auto moved = r.img;
    moved.t[2].str[t::kIsName] = "Frontend";
    moved.n = 3;
    t::WriteInit(&f, f.Base(), r.img, moved);
    const auto y = t::RestoreInit(&f, f.Base(), start, r.img);
    t::ReadInit(&f, f.Base(), &in);
    Expect(y.kept == 2 && in.n == 3 && in.t[2].str[t::kIsName] == "Frontend" && in.t[3] == start.t[3], "the frontend's later values are kept");
}

void TestNoStats() {
    using melange::teams::nostats::Doc;
    namespace ns = melange::teams::nostats;
    Expect(!ns::Armed(Doc{}) && !ns::Skips(Doc{}, true), "no stats: a document without ai, max 8 or takeover touches nothing");
    Expect(ns::Armed(Doc{true, false, false}) && ns::Skips(Doc{true, false, false}, false), "no stats: AI teams");
    Expect(ns::Armed(Doc{false, true, false}) && ns::Skips(Doc{false, true, false}, false), "no stats: max 8");
    Expect(ns::Armed(Doc{false, false, true}) && !ns::Skips(Doc{false, false, true}, false) && ns::Skips(Doc{false, false, true}, true),
           "no stats: takeover only once one happened");
}

// ---------------------------------------------------------------- AI teams: inputs, idle turns, the stock fallback
namespace c = melange::teams::cpu;

struct Cpu {
    c::State s;
    bool engineAi[c::kTeams] = {};
    Cpu() {   // two human teams, then an AI team of each player; seat 4 is a frontend CPU team
        const char* key[] = {"A", "B", "A", "B", "A"};
        for (int i = 0; i < 5; ++i) s.t[i].owner = s.t[i].player = key[i];
        s.t[2].roster = s.t[3].roster = true;
        s.t[2].level = 3;
        s.t[3].level = 6;
        engineAi[4] = true;
    }
    c::Flip Start(int team) {
        const c::Flip f = s.OnActivate(team, engineAi[team]);
        if (f != c::Flip::None) engineAi[team] = f == c::Flip::On;
        s.OnTurnStarted();
        return f;
    }
    c::TurnEnd End(bool timer) {
        if (timer) s.OnTimedOut();
        s.OnInputDisabled();
        s.OnInput();   // a late message is not this turn's input
        return s.OnTurnEnded();
    }
    c::Flip Dead(int team) {
        const c::Flip f = Start(team);
        End(true);
        return f;
    }
};

void TestCpu() {
    using c::Alive;
    using c::Flip;
    Cpu x;
    Expect(x.s.Current() == -1 && x.s.OnTurnEnded().team == -1, "cpu: no turn yet");
    x.Start(0);
    x.s.OnInput();
    x.s.OnInput();
    auto e = x.End(true);
    Expect(e.team == 0 && e.inputs == 2 && !e.dead && e.idleTurns == 0 && x.s.Turn() == 1, "cpu: a human turn with inputs");
    x.Dead(0);
    e = (x.Start(0), x.End(true));
    Expect(e.dead && e.idleTurns == 2 && !e.newlyMarked && !x.s.t[0].marked, "cpu: a human team's idle turns count, never a fallback");
    e = (x.Start(0), x.End(false));
    Expect(!e.dead && e.idleTurns == 2, "cpu: a turn that damage ended leaves the count");
    x.Start(0);
    x.s.OnInput();
    Expect(x.End(false).idleTurns == 0, "cpu: one input starts it again");

    // dead -> fallback at the next own turn, until PilotAlive
    e = (x.Start(2), x.End(false));
    Expect(!e.dead && !x.s.t[2].marked, "cpu: a roster turn ended early without input is not dead");
    e = (x.Start(2), x.End(true));
    Expect(e.dead && e.newlyMarked && x.s.t[2].marked && !x.s.FallbackTurn(2), "cpu: a dead roster turn marks the team, no more");
    Expect(x.Start(1) == Flip::None, "cpu: another team's turn");
    Expect(x.s.OnPilotAlive(2) == Alive::NotOwner && x.s.t[2].marked, "cpu: another player's turn cannot say it is alive");
    x.End(false);
    Expect(x.s.OnActivate(2, false) == Flip::On && x.s.FallbackTurn(2), "cpu: the stock AI from the next own turn's Activate");
    Expect(x.s.OnActivate(2, true) == Flip::None, "cpu: a worm change in the turn does nothing");
    x.engineAi[2] = true;
    x.s.OnTurnStarted();
    x.s.OnInput();
    Expect(x.s.OnActivate(2, true) == Flip::None, "cpu: nor after the start");
    Expect(x.s.OnPilotAlive(2) == Alive::Returning && x.s.FallbackTurn(2), "cpu: alive in the fallback turn: not in mid-turn");
    e = x.End(true);
    Expect(!e.dead && e.stock && e.inputs == 0 && e.idleTurns == 1, "cpu: a fallback turn counts nothing");
    x.Dead(1);
    Expect(x.Start(2) == Flip::Off && !x.s.FallbackTurn(2), "cpu: its pilot plays at the following own turn");
    x.s.OnInput();
    e = x.End(false);
    Expect(e.inputs == 1 && e.idleTurns == 0 && !x.s.t[2].marked, "cpu: and its inputs count again");

    // the fallback stays without a word; alive before the flip cancels it
    x.Dead(3);
    x.Start(1);
    Expect(x.s.OnPilotAlive(3) == Alive::Cancelled && x.s.OnPilotAlive(3) == Alive::Ignored, "cpu: alive before the switch cancels it");
    x.End(false);
    Expect(x.Dead(3) == Flip::None && x.Dead(3) == Flip::On && x.Dead(3) == Flip::None && x.s.FallbackTurn(3), "cpu: else it stays");
    x.Start(1);
    Expect(x.s.OnPilotAlive(3) == Alive::Returning, "cpu: alive in the owner's human turn");
    x.End(false);
    Expect(x.Dead(3) == Flip::Off && x.s.t[3].marked && x.Dead(3) == Flip::On, "cpu: dead again: fallback again");

    Cpu off;   // offline: no player keys
    for (auto& y : off.s.t) y.owner = y.player = "";
    off.Dead(2);
    off.Start(0);
    Expect(off.s.OnPilotAlive(2) == Alive::Cancelled, "cpu: offline every turn is this machine's");

    // frontend CPU teams are never touched, taken seats are computer teams
    Expect(x.Dead(4) == Flip::None && x.s.t[4].idleTurns == 0, "cpu: a frontend CPU team is the game's own");
    x.Dead(0);
    x.s.Take(0, 4, "fremen", 9, "B");
    Expect(x.s.t[0].Computer() && x.s.t[0].owner == "A" && x.s.t[0].player == "B" && x.s.t[0].idleTurns == 0, "cpu: a taken seat");
    Expect(x.Dead(0) == Flip::None && x.Start(0) == Flip::On, "cpu: a taken seat falls back too");
    x.End(true);
    x.Start(1);
    Expect(x.s.OnPilotAlive(0) == Alive::Returning, "cpu: its player is who plays it now");
    x.End(true);
    Expect(x.Dead(0) == Flip::Off, "cpu: and comes back");
    x.Dead(0);
    x.s.GiveBack(0);
    Expect(!x.s.t[0].Computer() && x.s.t[0].player == "A" && x.Start(0) == Flip::Off, "cpu: reclaimed in a fallback: the human plays");
    x.End(false);
    // a seat taken when the match goes on alone: the engine's own CPU flag is switched off at its Activate (gt-takeover T1)
    {
        Cpu y;
        y.s.Take(0, 3, "", 0, "A");
        y.engineAi[0] = true;
        Expect(y.Start(0) == Flip::Off && !y.s.FallbackTurn(0) && !y.engineAi[0], "cpu: a seat the engine flagged as a CPU team is switched off");
        y.End(true);
        Expect(y.s.t[0].marked && y.Start(0) == Flip::On, "cpu: and a dead turn of its pilot falls back as any seat's");
        Cpu z;
        Expect(z.Start(4) == Flip::None && z.engineAi[4], "cpu: a frontend CPU team is still the game's own");
    }
    x.s.Take(2, 1, "x", 1, "B");
    Expect(!x.s.t[2].taken, "cpu: a roster team cannot be taken");
    Expect(c::StockLevel(6) == 5 && c::StockLevel(1) == 1 && c::StockLevel(0) == 1, "cpu: God is CPU5");

    uint8_t a[c::State::kHashBytes], b[c::State::kHashBytes];
    Cpu p, q;
    Expect(p.s.HashBytes(a, sizeof a) == sizeof a && q.s.HashBytes(b, sizeof b) == sizeof b && !std::memcmp(a, b, sizeof a), "cpu: equal states, equal bytes");
    p.Start(2);
    q.Start(2);
    p.s.OnInput();
    p.s.HashBytes(a, sizeof a);
    q.s.HashBytes(b, sizeof b);
    Expect(std::memcmp(a, b, sizeof a) != 0 && p.s.HashBytes(a, 4) == 0, "cpu: one input differs");
    size_t n = 0;
    const c::InputName* in = c::Inputs(&n);
    bool clean = n > 60;
    std::map<std::string, int> seen;
    for (size_t i = 0; i < n; ++i) {
        const std::string s = in[i].name;
        if (seen[s]++ || s.find("Camera") != s.npos || s.find("SomeInput") != s.npos || s.find("Melange.") == 0 || s.find("Panel.") != s.npos) clean = false;
    }
    Expect(clean, "cpu: the input list has no camera, signal or repeated name");
}
}  // namespace

int main() {
    TestCounts();
    TestNames();
    TestFnv();
    TestChunk();
    TestSpecialistClamp();
    TestW32Lua();
    TestTeams8();
    TestRoster();
    TestRosterMemory();
    TestNoStats();
    TestCpu();
    printf("teams_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
