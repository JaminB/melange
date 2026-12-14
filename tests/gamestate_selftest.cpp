// Offline self-test for the game-state readers (no game needed): the readers run against fake containers, data
// store descriptors, RTTI and a task table built in this process; plus the JSON forms and the Oasis parameters.
// Exit code 0 = all passed.
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "game/state/gamestate_internal.h"
#include "game/state/gamestate_json.h"
#include "game/state/reads.h"
#include "game/state/turn_logic.h"
#include "teams/w32/w32.h"
#include "oasis/state_params.h"
#include "tools/json_read.h"

using namespace melange;
namespace gs = melange::gamestate;
namespace d = melange::gamestate::detail;

namespace v020 {   // gamestate_v020_reader.cpp: release 0.20.0's header
size_t SnapshotSize();
std::string Read(const void* snapshot);
}

namespace {
namespace GS = melange::gamestate;
#include "gamestate_describe.inc"

int g_fail = 0, g_pass = 0;

void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}

void ExpectEq(const std::string& got, const std::string& want, const std::string& what) {
    if (got != want) printf("  %s: got \"%s\", want \"%s\"\n", what.c_str(), got.c_str(), want.c_str());
    Expect(got == want, what);
}

bool ValidJson(const std::string& s, json::Value* v = nullptr) {
    json::Value tmp;
    json::Error e;
    const bool ok = json::Parse(s, v ? v : &tmp, &e);
    if (!ok) printf("  bad JSON (%d:%d %s): %s\n", e.line, e.col, e.text.c_str(), s.c_str());
    return ok;
}

// Fake game memory: blocks that live for the whole run, so addresses stay valid.
struct Block {
    std::vector<uint8_t> bytes;
    explicit Block(size_t n) : bytes(n) {}
    uintptr_t At(size_t off = 0) { return reinterpret_cast<uintptr_t>(bytes.data()) + off; }
    template <class T> void Put(size_t off, T v) { memcpy(bytes.data() + off, &v, sizeof v); }
};
std::vector<Block*> g_blocks;
Block& New(size_t n) {
    g_blocks.push_back(new Block(n));
    return *g_blocks.back();
}
uintptr_t Str(const char* s) {
    Block& b = New(strlen(s) + 1);
    memcpy(b.bytes.data(), s, strlen(s) + 1);
    return b.At();
}

// A resource handle: +4 -> details; details +0x14 name, +0x1c value.
uintptr_t Descriptor(uintptr_t vt, const char* name, const void* value, size_t n) {
    Block& details = New(0x40);
    details.Put<uintptr_t>(0x14, name ? Str(name) : 0);
    memcpy(details.bytes.data() + 0x1c, value, n);
    Block& desc = New(8);
    desc.Put<uintptr_t>(0, vt);
    desc.Put<uintptr_t>(4, details.At());
    return desc.At();
}
template <class T> uintptr_t Descriptor(uintptr_t vt, const char* name, T v) { return Descriptor(vt, name, &v, sizeof v); }

constexpr uintptr_t kInt = 0x887b74, kUint = 0x887bbc, kFloat = 0x887c04, kVector = 0x887c4c, kString = 0x887cdc,
                    kContainer = 0x887d74, kStringTable = 0x887d24, kColor = 0x887c94;

// MSVC RTTI for a fake class: returns a vtable whose [-1] is a complete object locator.
uintptr_t FakeClass(const char* raw, std::vector<const char*> bases = {}) {
    auto td = [](const char* n) {
        Block& b = New(8 + strlen(n) + 1);
        memcpy(b.bytes.data() + 8, n, strlen(n) + 1);
        return b.At();
    };
    bases.insert(bases.begin(), raw);
    Block& bca = New(4 * bases.size());
    for (size_t i = 0; i < bases.size(); ++i) {
        Block& bcd = New(0x1c);
        bcd.Put<uintptr_t>(0, td(bases[i]));
        bca.Put<uintptr_t>(4 * i, bcd.At());
    }
    Block& chd = New(16);
    chd.Put<uint32_t>(8, static_cast<uint32_t>(bases.size()));
    chd.Put<uintptr_t>(12, bca.At());
    Block& col = New(20);
    col.Put<uintptr_t>(12, td(raw));
    col.Put<uintptr_t>(16, chd.At());
    Block& vt = New(64);
    vt.Put<uintptr_t>(0, col.At());
    return vt.At(4);
}

// ---------------------------------------------------------------- the fake engine
std::map<std::string, uintptr_t> g_resources;
std::map<std::string, int32_t> g_ints;
std::vector<uintptr_t> g_enum;
int g_gets = 0, g_releases = 0;

bool FakeGetInt(const char* name, int32_t* out) {
    auto it = g_ints.find(name);
    if (it == g_ints.end()) return false;
    *out = it->second;
    return true;
}
uintptr_t FakeGetResource(const char* name) {
    auto it = g_resources.find(name);
    if (it == g_resources.end()) return 0;
    ++g_gets;
    return it->second;
}
void FakeRelease(uintptr_t) { ++g_releases; }
bool FakeEnumerate(d::EnumCb cb, void* ctx) {
    for (uintptr_t x : g_enum)
        if (!cb(x, ctx)) break;
    return true;
}
constexpr d::Engine kEngine{&FakeGetInt, &FakeGetResource, &FakeRelease, &FakeEnumerate};

// ---------------------------------------------------------------- tests
void TestText() {
    char out[32];
    d::Utf8("Worm \xC3\xBC", out, sizeof out);
    ExpectEq(out, "Worm \xC3\xBC", "valid UTF-8 kept");
    d::Utf8("Ren\xE9 \x80", out, sizeof out);
    ExpectEq(out, "Ren\xC3\xA9 \xE2\x82\xAC", "Windows-1252 converted");
    d::Utf8("\x81", out, sizeof out);
    ExpectEq(out, "\xEF\xBF\xBD", "undefined Windows-1252 byte -> U+FFFD");
    d::Utf8("ab\xC3\xA9", out, 4);
    ExpectEq(out, "ab", "truncated on a character boundary");
    d::Utf8(std::string_view("ab\0cd", 5), out, sizeof out);
    ExpectEq(out, "ab", "stops at NUL");

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const size_t page = si.dwPageSize;
    auto* mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, page * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    DWORD old;
    VirtualProtect(mem + page, page, PAGE_NOACCESS, &old);
    memcpy(mem + page - 4, "abc", 4);
    char s[64];
    d::ReadCString(reinterpret_cast<uintptr_t>(mem + page - 4), s, sizeof s);
    ExpectEq(s, "abc", "string ending at a page end");
    memset(mem + page - 8, 'x', 8);
    d::ReadCString(reinterpret_cast<uintptr_t>(mem + page - 8), s, sizeof s);
    ExpectEq(s, "xxxxxxxx", "unterminated string stops at the unreadable page");
    d::ReadCString(0, s, sizeof s);
    ExpectEq(s, "", "null pointer");

    uint8_t buf[4096];
    Expect(d::PeekGuarded(reinterpret_cast<uintptr_t>(mem), buf, 16), "peek readable");
    Expect(!d::PeekGuarded(reinterpret_cast<uintptr_t>(mem + page - 8), buf, 16), "peek into a no-access page fails");
    Expect(!d::PeekGuarded(reinterpret_cast<uintptr_t>(mem), buf, 4097), "peek over 4096 bytes refused");
    Expect(!d::PeekGuarded(0, buf, 4), "peek at null fails");
    Expect(!d::PeekGuarded(0xfffffff0u, buf, 32), "peek that wraps fails");
    VirtualProtect(mem + page, page, PAGE_READWRITE | PAGE_GUARD, &old);
    Expect(!d::PeekGuarded(reinterpret_cast<uintptr_t>(mem + page), buf, 16), "peek at a guard page fails");
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(mem + page, &mbi, sizeof mbi);
    Expect((mbi.Protect & PAGE_GUARD) != 0, "the guard page is left armed");
    VirtualFree(mem, 0, MEM_RELEASE);
    Expect(!d::Copy(reinterpret_cast<uintptr_t>(mem), buf, 4), "copy from freed memory fails without a crash");
}

struct World {
    d::Layout layout{};
    uintptr_t wormVt = 0x7770001, teamVt = 0x7770002;
    Block* worms[16] = {};
    Block* teams[4] = {};
};

Block& Container(uintptr_t handles, int i, uintptr_t vt, size_t size) {
    Block& c = New(size);
    c.Put<uintptr_t>(0, vt);
    Block& inner = New(0x20);
    inner.Put<uintptr_t>(0x1c, c.At());
    Block& h = New(8);
    h.Put<uintptr_t>(4, inner.At());
    const uintptr_t hp = h.At();
    memcpy(reinterpret_cast<void*>(handles + 4 * i), &hp, 4);
    return c;
}

World MakeWorld() {
    World w;
    Block& wh = New(64);
    Block& th = New(16);
    w.layout.wormHandles = wh.At();
    w.layout.teamHandles = th.At();
    w.layout.wormVt = w.wormVt;
    w.layout.teamVt = w.teamVt;
    auto worm = [&](int slot, const char* name, bool active, uint8_t team, uint16_t energy, uint32_t phys, int32_t weapon) {
        Block& c = Container(wh.At(), slot, w.wormVt, 0x164);
        c.Put<uintptr_t>(0xb0, name ? Str(name) : 0);
        if (slot == 0) c.Put<uintptr_t>(0xb4, Str("voScot"));
        c.Put<uint8_t>(0x124, active);
        c.Put<uint8_t>(0x127, team);
        c.Put<uint8_t>(0x128, static_cast<uint8_t>(slot % 4));
        c.Put<uint16_t>(0x11e, energy);
        c.Put<uint32_t>(0xf0, phys);
        c.Put<int32_t>(0xf4, weapon);
        const float pos[3] = {10.f * slot, 20.f, -5.f}, vel[3] = {1.f, 0.f, 0.5f};
        memcpy(&c.bytes[0x38], pos, 12);
        memcpy(&c.bytes[0x50], vel, 12);
        c.Put<float>(0x90, slot == 0 ? 6.25f : slot == 1 ? std::numeric_limits<float>::quiet_NaN() : 0.f);
        w.worms[slot] = &c;
    };
    worm(0, "Paul", true, 0, 100, 6, 1);
    worm(1, "Chani", true, 1, 54, 8, 67);
    worm(2, "", false, 0, 0, 8, 0);         // unused slot: skipped
    worm(3, "Stilgar", false, 1, 0, 7, 2);  // dead, still named
    Block& wrong = Container(wh.At(), 4, 0x1234, 0x164);  // another class: skipped
    wrong.Put<uint8_t>(0x124, 1);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    w.worms[0]->Put<float>(0x3c, nan);
    auto team = [&](int slot, const char* name, bool active, bool ai) {
        Block& c = Container(th.At(), slot, w.teamVt, 0x78);
        c.Put<uintptr_t>(0x14, name ? Str(name) : 0);
        if (slot == 0) c.Put<uintptr_t>(0x20, Str("voclassi"));
        if (slot == 1) c.Put<uintptr_t>(0x20, Str("Speech\\voRussian.fsb"));
        c.Put<uint8_t>(0x68, active);
        c.Put<uint8_t>(0x6a, static_cast<uint8_t>(slot + 2));
        c.Put<uint8_t>(0x6c, static_cast<uint8_t>(slot));
        c.Put<uint8_t>(0x6e, ai);
        c.Put<uint8_t>(0x6f, 1);
        c.Put<uint8_t>(0x75, !ai);
        c.Put<uint32_t>(0x48, 1234u * static_cast<uint32_t>(slot + 1));
        w.teams[slot] = &c;
    };
    team(0, "Atreides", true, false);
    team(1, "Fremen \xE9", true, true);
    team(2, "", false, false);
    return w;
}

const float kLandLo[3] = {-900.f, -40.f, -250.f}, kLandHi[3] = {1100.f, 610.f, 250.f};

void TestSnapshot() {
    World w = MakeWorld();
    g_ints = {{"CurrentTeamIndex", 1}, {"ActiveWormIndex", 7}};
    g_resources = {
        {"TurnTime", Descriptor(kInt, "TurnTime", 45000)},
        {"TurnTimeRemaining", Descriptor(kInt, "TurnTimeRemaining", 12340)},
        {"RoundTime", Descriptor(kInt, "RoundTime", 1800000)},
        {"RoundTimeRemaining", Descriptor(kInt, "RoundTimeRemaining", 900000)},
        {"Wind.Speed", Descriptor(kFloat, "Wind.Speed", 4.5e-5f)},
        {"Wind.Direction", Descriptor(kFloat, "Wind.Direction", 3.14f)},
        {"Water.Level", Descriptor(kInt, "Water.Level", 7)},  // wrong type: not read
        {"Land.Theme", Descriptor(kString, "Land.Theme", Str("ARABIAN"))},
        {"Land.MinBounds", Descriptor(kVector, "Land.MinBounds", kLandLo, sizeof kLandLo)},
        {"Land.MaxBounds", Descriptor(kVector, "Land.MaxBounds", kLandHi, sizeof kLandHi)},
    };
    g_gets = g_releases = 0;
    gs::Snapshot s{};
    s.frame = 42;
    d::FillSnapshot(w.layout, kEngine, d::MatchInfo{true, true, false, 3, 6}, &s);
    Expect(s.frame == 42 && s.matchSerial == 3, "frame and match serial");
    Expect(s.match.inMatch && s.match.online && s.match.turnsStarted == 6 && !s.match.suddenDeath, "match info");
    Expect(s.match.currentTeam == 1 && s.match.activeWorm == 7, "current team and active worm");
    Expect(s.match.turnMs == 45000 && s.match.turnMsLeft == 12340 && s.match.roundMs == 1800000 && s.match.roundMsLeft == 900000,
           "timers");
    Expect(std::fabs(s.match.windSpeed - 4.5e-5f) < 1e-9f && std::fabs(s.match.windDir - 3.14f) < 1e-6f, "wind");
    Expect(s.match.waterLevel == 0.f, "a value of the wrong type is not read");
    ExpectEq(s.match.theme, "ARABIAN", "theme");
    Expect(s.match.haveLand && s.match.landMin.y == -40.f && s.match.landMax.x == 1100.f && s.match.landMax.z == 250.f,
           "land bounds from Land.MinBounds / Land.MaxBounds");
    Expect(g_gets == g_releases && g_gets == 10, "every descriptor taken is released");

    Expect(s.teamCount == 2, "two teams (the empty inactive slot skipped)");
    ExpectEq(s.teams[1].name, "Fremen \xC3\xA9", "team name converted to UTF-8");
    ExpectEq(s.teams[0].voice, "voclassi", "team voice from SfxBankName (+0x20)");
    ExpectEq(s.teams[1].voice, "voRussian", "team voice: path and extension dropped");
    Expect(s.teams[1].slot == 1 && s.teams[1].ai && !s.teams[1].local && s.teams[1].colour == 3 && s.teams[1].alliance == 1 &&
               s.teams[1].roundsWon == 1 && s.teams[1].score == 2468,
           "team fields");
    Expect(s.wormCount == 3, "three worms (unused slot and wrong class skipped)");
    const gs::Worm& a = s.worms[0];
    Expect(a.slot == 0 && a.alive && a.health == 100 && a.physicsState == 6 && a.weapon == 1, "worm 0 fields");
    Expect(a.pos.x == 0.f && a.pos.y == 0.f && a.pos.z == -5.f && a.vel.z == 0.5f, "non-finite coordinate reads as 0");
    Expect(a.yaw == 6.25f, "yaw read from +0x90, unwrapped");
    ExpectEq(a.voice, "voScot", "worm voice from its SfxBankName (+0xb4)");
    ExpectEq(s.worms[1].voice, "", "no worm voice: empty");
    const gs::Worm& b = s.worms[1];
    Expect(b.slot == 1 && b.active && !b.alive && b.physicsState == 8 && b.weapon == -1 && b.health == 54,
           "drowning worm is not alive; weapon 67 is none");
    Expect(b.yaw == 0.f, "non-finite yaw reads as 0");
    Expect(s.worms[2].slot == 3 && !s.worms[2].active && !s.worms[2].alive, "dead named worm kept");

    g_ints["CurrentTeamIndex"] = 9;
    g_ints["ActiveWormIndex"] = -1;
    d::FillSnapshot(w.layout, kEngine, d::MatchInfo{true, false, false, 3, 6}, &s);
    Expect(s.match.currentTeam == -1 && s.match.activeWorm == -1, "out-of-range indices read as none");

    d::FillSnapshot(w.layout, kEngine, d::MatchInfo{false, false, false, 4, 0}, &s);
    Expect(!s.match.inMatch && s.wormCount == 0 && s.teamCount == 0 && s.match.activeWorm == -1 && !s.match.theme[0],
           "outside a match: no worms, no teams, no match values");

    d::FillSnapshot(w.layout, d::Engine{}, d::MatchInfo{true, false, true, 5, 1}, &s);
    Expect(s.wormCount == 3 && s.match.turnMs == 0 && s.match.suddenDeath, "no engine calls: containers still read");
    Expect(!s.match.haveLand, "no engine calls: no land bounds");

    {  // bounds that are not a box (min above max) are not reported
        const float lo[3] = {0.f, 500.f, 0.f}, hi[3] = {10.f, 100.f, 10.f};
        g_resources["Land.MinBounds"] = Descriptor(kVector, "Land.MinBounds", lo, sizeof lo);
        g_resources["Land.MaxBounds"] = Descriptor(kVector, "Land.MaxBounds", hi, sizeof hi);
        d::FillSnapshot(w.layout, kEngine, d::MatchInfo{true, false, false, 3, 6}, &s);
        Expect(!s.match.haveLand, "inverted land bounds are refused");
    }
    d::FillSnapshot(w.layout, d::Engine{}, d::MatchInfo{true, false, true, 5, 1}, &s);  // back to the case above

    const std::string js = gs::wire::SnapshotJson(s, true);
    json::Value v;
    Expect(ValidJson(js, &v), "snapshot JSON parses");
    const json::Value* worms = v.Get("worms");
    Expect(worms && worms->IsArray() && worms->items.size() == 3, "snapshot JSON worms");
    const json::Value* pos = worms && !worms->items.empty() ? worms->items[0].Get("pos") : nullptr;
    Expect(pos && pos->Get("z") && pos->Get("z")->number == -5.0, "worm pos as {x,y,z}");
    const json::Value* m = v.Get("match");
    Expect(m && m->Get("suddenDeath") && m->Get("suddenDeath")->boolean && m->Get("activeWorm")->number == -1,
           "snapshot JSON match");
    Expect(v.Get("available") && v.Get("available")->boolean, "snapshot JSON available");
    Expect(m && m->Get("attract") && !m->Get("attract")->boolean, "snapshot JSON attract defaults to false");
    json::Value demo;
    Expect(ValidJson(gs::wire::SnapshotJson(s, true, true), &demo) && demo.Get("match")->Get("attract")->boolean,
           "snapshot JSON reports the attract demo");
    gs::Snapshot odd{};
    odd.match.windSpeed = std::numeric_limits<float>::infinity();
    Expect(gs::wire::SnapshotJson(odd, false).find("\"windSpeed\":null") != std::string::npos, "non-finite as null");
}

// 32 worm handles (the table grown in place, Melange 0.20) with containers in every slot: 16 slots read exactly as
// Melange 0.19 read them (golden JSON captured from release-0.19.0 @ 70e00f4), 32 slots read all of them.
uint64_t GoldenFnv(const std::string& s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ULL;
    return h;
}
d::Layout MakeWorld32() {
    d::Layout l{};
    Block& wh = New(128);
    Block& th = New(16);
    l.wormHandles = wh.At();
    l.teamHandles = th.At();
    l.wormVt = 0x7770001;
    l.teamVt = 0x7770002;
    for (int slot = 0; slot < 32; ++slot) {
        Block& c = Container(wh.At(), slot, l.wormVt, 0x164);
        char name[16];
        snprintf(name, sizeof name, "Worm %d", slot);
        c.Put<uintptr_t>(0xb0, Str(name));
        c.Put<uint8_t>(0x124, slot % 7 != 5);
        c.Put<uint8_t>(0x127, static_cast<uint8_t>(slot / 8));
        c.Put<uint8_t>(0x128, static_cast<uint8_t>(slot % 8));
        c.Put<uint16_t>(0x11e, static_cast<uint16_t>(50 + slot));
        c.Put<uint32_t>(0xf0, slot % 9);
        c.Put<int32_t>(0xf4, slot % 5);
        const float pos[3] = {10.f * slot, 20.f + slot, -5.f}, vel[3] = {1.f, 0.f, 0.25f * slot};
        memcpy(&c.bytes[0x38], pos, 12);
        memcpy(&c.bytes[0x50], vel, 12);
        c.Put<float>(0x90, 0.5f * slot);
    }
    for (int slot = 0; slot < 4; ++slot) {
        Block& c = Container(th.At(), slot, l.teamVt, 0x78);
        c.Put<uintptr_t>(0x14, Str(slot == 0 ? "Atreides" : slot == 1 ? "Harkonnen" : slot == 2 ? "Fremen" : "Ixians"));
        c.Put<uint8_t>(0x68, 1);
        c.Put<uint32_t>(0x48, 10u * slot);
    }
    return l;
}

// Melange 0.21: 8 teams, and what a reader built against release 0.20.0's header sees (gamestate_v020_reader.cpp).
void TestSnapshot8() {
    d::Layout l = MakeWorld32();
    Block& th = New(32);
    l.teamHandles = th.At();
    for (int slot = 0; slot < 8; ++slot) {
        Block& c = Container(th.At(), slot, l.teamVt, 0x78);
        c.Put<uintptr_t>(0x14, Str(("Team " + std::to_string(slot)).c_str()));
        c.Put<uintptr_t>(0x18, Str(("ST:" + std::to_string(slot)).c_str()));
        c.Put<uintptr_t>(0x20, Str("voclassi"));
        c.Put<uint8_t>(0x68, 1);
        c.Put<uint8_t>(0x6a, static_cast<uint8_t>(slot + 1));
        c.Put<uint8_t>(0x6c, static_cast<uint8_t>(slot % 4));
        c.Put<uint8_t>(0x6f, static_cast<uint8_t>(slot + 2));
        c.Put<uint8_t>(0x73, slot == 6);
        c.Put<uint32_t>(0x48, 100u + slot);
    }
    g_resources = {{"Wind.Speed", Descriptor(kFloat, "Wind.Speed", 4.5e-5f)},
                   {"Land.Theme", Descriptor(kString, "Land.Theme", Str("ARABIAN"))},
                   {"Land.MinBounds", Descriptor(kVector, "Land.MinBounds", kLandLo, sizeof kLandLo)},
                   {"Land.MaxBounds", Descriptor(kVector, "Land.MaxBounds", kLandHi, sizeof kLandHi)}};
    melange::teams::w32::ForTestsForce(true, 32);
    g_ints = {{"CurrentTeamIndex", 6}, {"ActiveWormIndex", 27}};
    gs::Snapshot s4{}, s8{};
    s4.frame = s8.frame = 77;
    const d::MatchInfo mi{true, true, true, 3, 9};
    d::FillSnapshot(l, kEngine, mi, &s4);   // the 4-team table
    Expect(s4.teamCount == 4 && s4.moreTeamCount == 0 && s4.TeamTotal() == 4 && s4.match.currentTeam == -1, "4 entries: teams 5..8 never read");
    l.teams = 8;
    d::FillSnapshot(l, kEngine, mi, &s8);
    Expect(s8.version == gs::kSnapshotVersion && s8.teamCount == 4 && s8.moreTeamCount == 4 && s8.TeamTotal() == 8, "8 teams");
    Expect(s8.match.currentTeam == 6, "8 teams: a turn of team 7");
    for (int i = 0; i < 8; ++i)
        Expect(s8.TeamAt(i).slot == i && s8.TeamAt(i).name == "Team " + std::to_string(i) && s8.teamMore[i].owner == "ST:" + std::to_string(i) &&
                   s8.teamMore[i].crateSpy == (i == 6) && s8.TeamAt(i).score == 100 + i,
               "8 teams: team " + std::to_string(i));
    json::Value v;
    Expect(ValidJson(gs::wire::SnapshotJson(s8, true), &v) && v.Get("teams") && v.Get("teams")->items.size() == 8 &&
               v.Get("teams")->items[7].Get("slot")->number == 7,
           "8 teams: the snapshot JSON lists 8");
    namespace rd = melange::gamestate::reads;
    const char* keys[] = {"ST:6"};
    const char* why = nullptr;
    rd::ApplyOwners(&s8, keys, 1);
    Expect(s8.TeamAt(6).local && !s8.TeamAt(2).local && rd::ResolveViewer(s8, -1, &why) == 6, "8 teams: team 7 is the viewer by its owner");
    Expect(rd::MayRead(s8, 6, 2, &why) && !rd::MayRead(s8, 6, 5, &why) && rd::CrateSpyOn(s8, 6) && !rd::CrateSpyOn(s8, 2), "8 teams: alliances and crate spy");
    const gs::Snapshot empty{};
    d::Layout gap = l;
    Block& tg = New(32);
    gap.teamHandles = tg.At();
    memcpy(reinterpret_cast<void*>(tg.At()), reinterpret_cast<void*>(th.At()), 32);
    memset(reinterpret_cast<void*>(tg.At() + 4), 0, 4);
    gs::Snapshot sg{};
    d::FillSnapshot(gap, kEngine, mi, &sg);
    Expect(sg.teamCount == 3 && sg.TeamTotal() == 7 && sg.TeamAt(3).slot == 4 && std::string(sg.teamMore[3].owner) == "ST:4" &&
               sg.TeamAt(1).slot == 2 && std::string(sg.teamMore[1].owner) == "ST:2",
           "an empty slot: the lists stay in step");

    // The 0.20 reader on 0.21's bytes.
    Expect(offsetof(gs::Snapshot, version) == v020::SnapshotSize(), "the 0.21 fields start right after 0.20's snapshot");
    const gs::Snapshot* const all[] = {&s4, &s8, &empty};
    for (const gs::Snapshot* s : all) {
        const std::string want = DescribeSnapshot(*s);
        Expect(v020::Read(s) == want, "a 0.20 reader reads the same: " + v020::Read(s) + " / " + want);
    }
    Expect(v020::Read(&s8).find("teams 4") != std::string::npos && v020::Read(&s8).find("worms 32") != std::string::npos, "a 0.20 reader sees teams 1..4");
    melange::teams::w32::ForTestsForce(false, 16);
}

void TestSnapshotGolden() {
    namespace w32 = melange::teams::w32;
    const d::Layout l = MakeWorld32();
    g_resources.clear();
    for (int pass = 0; pass < 2; ++pass) {
        // pass 0: no 32-worm layer (as 0.19 and the stub); pass 1: the layer ready, a 16-slot match.
        w32::ForTestsForce(pass == 1, 16);
        g_ints = {{"CurrentTeamIndex", 2}, {"ActiveWormIndex", 7}};
        gs::Snapshot s{};
        s.frame = 9;
        d::FillSnapshot(l, kEngine, d::MatchInfo{true, false, false, 2, 4}, &s);
        const std::string js = gs::wire::SnapshotJson(s, true);
        if (getenv("W32_GOLDEN_PRINT"))
            printf("GOLDEN gamestate %zu %016llx wormCount %d\n", js.size(), static_cast<unsigned long long>(GoldenFnv(js)),
                   s.wormCount);
        Expect(gs::Slots() == 16 && s.wormCount == 16 && js.size() == 3568 && GoldenFnv(js) == 0xcad9a4458beca597ULL,
               pass ? "16-slot match with the layer ready: the snapshot JSON is 0.19's, byte for byte"
                    : "16 slots: the snapshot JSON is Melange 0.19's, byte for byte (slots 16-31 never read)");
        g_ints["ActiveWormIndex"] = 27;
        d::FillSnapshot(l, kEngine, d::MatchInfo{true, false, false, 2, 4}, &s);
        Expect(s.match.activeWorm == -1, "16 slots: active worm 27 reads as none");
    }

    w32::ForTestsForce(true, 32);
    g_ints = {{"CurrentTeamIndex", 3}, {"ActiveWormIndex", 27}};
    gs::Snapshot s{};
    d::FillSnapshot(l, kEngine, d::MatchInfo{true, false, false, 2, 4}, &s);
    Expect(gs::Slots() == 32 && s.wormCount == 32 && s.worms[31].slot == 31 && s.worms[31].team == 3 &&
               s.worms[31].posInTeam == 7 && s.worms[16].health == 66 && std::string(s.worms[20].name) == "Worm 20",
           "32 slots: worms 16-31 are read from the grown table");
    Expect(s.match.activeWorm == 27 && s.match.currentTeam == 3, "32 slots: an active worm past 15 (wum.game.turn().worm)");
    json::Value v;
    Expect(ValidJson(gs::wire::SnapshotJson(s, true), &v) && v.Get("worms") && v.Get("worms")->items.size() == 32 &&
               v.Get("worms")->items[31].Get("slot")->number == 31,
           "32 slots: the snapshot JSON lists 32 worms");
    w32::ForTestsForce(false, 16);
}

void TestVars() {
    const float vec[3] = {1.f, -2.5f, std::numeric_limits<float>::quiet_NaN()};
    const uintptr_t containerVt = FakeClass(".?AVWormDataContainer@@", {".?AVXContainer@@"});
    Block& cont = New(16);
    cont.Put<uintptr_t>(0, containerVt);
    std::string longText(300, 'q');
    longText[5] = '"';
    longText[6] = '\n';
    g_enum = {
        Descriptor(kInt, "ActiveWormIndex", -1),
        Descriptor(kUint, "AllianceCount", 2u),
        Descriptor(kFloat, "Gravity", -0.00025f),
        Descriptor(kFloat, "Bad.Float", std::numeric_limits<float>::infinity()),
        Descriptor(kVector, "Land.MinBounds", vec, sizeof vec),
        Descriptor(kString, "Land.Theme", Str("ARABIAN")),
        Descriptor(kString, "Long.Text", Str(longText.c_str())),
        Descriptor(kString, "Latin.Text", Str("caf\xE9")),
        Descriptor(kContainer, "Worm.Data00", cont.At()),
        Descriptor(kContainer, "Worm.Data01", uintptr_t{0}),
        Descriptor(kColor, "Team.Colour", 0xff102030u),
        Descriptor(kStringTable, "Some.Table", 0),
        Descriptor(0x1234, "Mystery", 0),
        Descriptor(kInt, nullptr, 5),
    };
    std::vector<gs::Var> vars(32);
    const int n = d::EnumerateVars(kEngine, vars.data(), 32, nullptr);
    Expect(n == 13, "every named descriptor enumerated (" + std::to_string(n) + ")");
    std::map<std::string, gs::Var> by;
    for (int i = 0; i < n && i < 32; ++i) by[vars[i].name] = vars[i];
    ExpectEq(by["ActiveWormIndex"].value, "-1", "Int");
    Expect(by["AllianceCount"].type == gs::VarType::Uint, "Uint type");
    ExpectEq(by["AllianceCount"].value, "2", "Uint");
    ExpectEq(by["Gravity"].value, "-0.000250000012", "Float");
    ExpectEq(by["Bad.Float"].value, "null", "non-finite Float");
    ExpectEq(by["Land.MinBounds"].value, "[1,-2.5,null]", "Vector");
    ExpectEq(by["Land.Theme"].value, "\"ARABIAN\"", "String");
    ExpectEq(by["Latin.Text"].value, "\"caf\xC3\xA9\"", "String as UTF-8");
    ExpectEq(by["Worm.Data00"].value, "{\"addr\":" + std::to_string(cont.At()) + ",\"class\":\"WormDataContainer\"}", "Container");
    ExpectEq(by["Worm.Data01"].value, "null", "null Container");
    ExpectEq(by["Team.Colour"].value, "\"#ff102030\"", "Color");
    Expect(by["Some.Table"].type == gs::VarType::StringTable, "StringTable type");
    ExpectEq(by["Some.Table"].value, "null", "StringTable value");
    Expect(by["Mystery"].type == gs::VarType::Undefined, "unknown descriptor class is Undefined");
    const std::string lt = by["Long.Text"].value;
    Expect(lt.size() < 96 && lt.front() == '"' && lt.back() == '"', "long string truncated inside the value");
    for (int i = 0; i < n && i < 32; ++i) Expect(ValidJson(gs::wire::VarJson(vars[i])), std::string("VarJson ") + vars[i].name);

    Expect(d::EnumerateVars(kEngine, vars.data(), 32, "Land.") == 2, "prefix filter");
    Expect(d::EnumerateVars(kEngine, vars.data(), 3, nullptr) == 13, "total beyond max");
    Expect(d::EnumerateVars(kEngine, nullptr, 0, "Worm.") == 2, "count only");
    Expect(d::EnumerateVars(d::Engine{}, vars.data(), 32, nullptr) == -1, "no store");

    g_resources = {{"Gravity", g_enum[2]}};
    g_gets = g_releases = 0;
    gs::Var one{};
    Expect(d::ReadVar1(kEngine, "Gravity", &one) && one.type == gs::VarType::Float, "Var1");
    Expect(!d::ReadVar1(kEngine, "Missing", &one), "Var1 missing");
    Expect(g_gets == 1 && g_releases == 1, "Var1 releases its descriptor");
}

void TestRtti() {
    ExpectEq(d::Demangle(".?AVFoo@@"), "Foo", "demangle");
    ExpectEq(d::Demangle(".?AUIUnknown@@"), "IUnknown", "demangle struct");
    ExpectEq(d::Demangle(".?AVOnHeap@XOM@@"), "XOM::OnHeap", "demangle namespace");
    ExpectEq(d::Demangle(".?AV?$XomObject@UIXSerializable@@UOnHeap@XOM@@@@"), "?$XomObject@UIXSerializable@@UOnHeap@XOM@@",
             "templates stay raw");
    ExpectEq(d::Demangle("junk"), "junk", "not a type name");
    char name[48];
    bool payload = true;
    Expect(!d::Rtti(0, name, sizeof name, &payload) && !payload, "no vtable");
    Block& junk = New(16);
    Expect(!d::Rtti(junk.At(4), name, sizeof name, &payload), "no locator");
    const uintptr_t vt = FakeClass(".?AVParabolicPayloadLogicEntity@@", {".?AVPayloadLogicEntity@@", ".?AVLogicEntity@@"});
    Expect(d::Rtti(vt, name, sizeof name, &payload) && payload, "payload subclass detected");
    ExpectEq(name, "ParabolicPayloadLogicEntity", "RTTI name");
    d::SetRttiRange(vt - 4, vt);
    Expect(!d::Rtti(vt, name, sizeof name, &payload), "RTTI outside the allowed range is not followed");
    d::SetRttiRange(vt, vt + 64);
    Expect(!d::Rtti(vt, name, sizeof name, &payload), "the locator slot must be inside the range too");
    d::SetRttiRange(0, UINTPTR_MAX);
    Expect(d::Rtti(vt, name, sizeof name, &payload), "full range again");
}

void TestEntities() {
    World w = MakeWorld();
    const uintptr_t vtWorm = FakeClass(".?AVWXWormLogicEntity@@", {".?AVLogicEntity@@"});
    const uintptr_t vtShell = FakeClass(".?AVParabolicPayloadLogicEntity@@", {".?AVPayloadLogicEntity@@"});
    const uintptr_t vtCrate = FakeClass(".?AVCrateLogicEntity@@", {".?AVLogicEntity@@"});
    const uintptr_t vtDrum = FakeClass(".?AVOilDrumLogicEntity@@", {".?AVLogicEntity@@"});
    const uintptr_t vtTimer = FakeClass(".?AVTimerLogicEntity@@", {".?AVLogicEntity@@"});
    Block& nortti = New(16);

    auto obj = [&](uintptr_t vt, size_t size) -> Block& {
        Block& b = New(size);
        b.Put<uintptr_t>(0, vt);
        return b;
    };
    Block& worm = obj(vtWorm, 0x40);
    worm.Put<uint8_t>(0x30, 1);
    Block& shell = obj(vtShell, 0xd0);
    const float sp[3] = {1.f, 2.f, 3.f}, sv[3] = {0.1f, 0.2f, 0.3f};
    memcpy(&shell.bytes[0x28], sp, 12);
    memcpy(&shell.bytes[0x34], sv, 12);
    shell.Put<uintptr_t>(0xc4, Descriptor(kString, "kWeaponBazooka", 0));
    Block& crate = obj(vtCrate, 0x40);
    const float cp[3] = {5.f, 6.f, 7.f};
    memcpy(&crate.bytes[0x2c], cp, 12);
    Block& drum = obj(vtDrum, 0x70);
    const float distant[3] = {1e9f, 0.f, 0.f};
    memcpy(&drum.bytes[0x20], distant, 12);
    Block& timer = obj(vtTimer, 0x10);
    Block& raw = obj(nortti.At(4), 0x10);

    constexpr uint16_t cap = 12;
    Block& entries = New(cap * 0x24);
    auto entry = [&](uint16_t i, uintptr_t o, uint32_t serial, uint16_t freeFlag = 0, uint16_t idx = 0xffff) {
        const size_t e = static_cast<size_t>(i) * 0x24;
        entries.Put<uint16_t>(e + 8, freeFlag);
        entries.Put<uintptr_t>(e + 0xc, o);
        entries.Put<uint32_t>(e + 0x14, (idx == 0xffff ? i : idx) | serial << 12);
    };
    entry(1, worm.At(), 3);
    entry(2, shell.At(), 5);
    entry(3, crate.At(), 1);
    entry(4, drum.At(), 1);
    entry(5, timer.At(), 1);
    entry(6, raw.At(), 1);
    entry(7, timer.At(), 1, 1);     // free
    entry(8, timer.At(), 1, 0, 9);  // stale handle
    entry(9, 0, 1);                 // no object
    Block& tbl = New(0x18);
    tbl.Put<uintptr_t>(0, entries.At());
    tbl.Put<uint16_t>(0x16, cap);
    Block& tm = New(0x20);
    tm.Put<uintptr_t>(0x1c, tbl.At());
    Block& global = New(4);
    global.Put<uintptr_t>(0, tm.At());
    w.layout.taskManager = global.At();

    gs::Entity out[16] = {};
    const int n = d::WalkEntities(w.layout, out, 16);
    Expect(n == 6, "six live entities (" + std::to_string(n) + ")");
    Expect(out[0].kind == gs::EntityKind::Worm && out[0].handle == (1u | 3u << 12) && out[0].hasPos && out[0].pos.x == 10.f,
           "worm entity takes its container's position");
    ExpectEq(out[0].label, "Chani", "worm entity label");
    Expect(out[1].kind == gs::EntityKind::Projectile && out[1].hasPos && out[1].pos.z == 3.f && out[1].vel.y == 0.2f,
           "projectile position and velocity");
    ExpectEq(out[1].label, "Bazooka", "projectile weapon name");
    ExpectEq(out[1].type, "ParabolicPayloadLogicEntity", "projectile type");
    Expect(out[2].kind == gs::EntityKind::Crate && out[2].hasPos && out[2].pos.y == 6.f, "crate");
    Expect(out[3].kind == gs::EntityKind::Barrel && !out[3].hasPos, "implausible position hidden");
    Expect(out[4].kind == gs::EntityKind::Other && !out[4].hasPos, "other entity");
    ExpectEq(out[4].type, "TimerLogicEntity", "other entity type");
    char want[48];
    snprintf(want, sizeof want, "vtbl:0x%08x", static_cast<unsigned>(nortti.At(4)));
    ExpectEq(out[5].type, want, "entity without RTTI named by vtable");
    Expect(out[5].object == raw.At() && out[5].vtable == nortti.At(4), "object and vtable");

    gs::Entity two[2] = {};
    Expect(d::WalkEntities(w.layout, two, 2) == 6 && two[1].kind == gs::EntityKind::Projectile, "total beyond max");
    tbl.Put<uint16_t>(0x16, 5000);
    Expect(d::WalkEntities(w.layout, out, 16) == 0, "implausible capacity refused");
    tm.Put<uintptr_t>(0x1c, 0);
    Expect(d::WalkEntities(w.layout, out, 16) == 0, "no table");

    json::Value v;
    const std::string all = gs::wire::EntitiesJson(out, 6);
    Expect(ValidJson(all, &v) && v.items.size() == 6, "entities JSON");
    const std::string few = gs::wire::EntitiesJson(out, 6, gs::wire::KindBit(gs::EntityKind::Crate) | gs::wire::KindBit(gs::EntityKind::Worm));
    Expect(ValidJson(few, &v) && v.items.size() == 2, "entities JSON filtered by kind");
    Expect(v.items.size() == 2 && v.items[0].Get("kind")->string == "Worm" && v.items[0].Get("pos")->IsObject(), "entity JSON members");
    Expect(ValidJson(gs::wire::EntityJson(out[3]), &v) && v.Get("pos")->IsNull() && !v.Get("at"), "entity without a position");
    Expect(ValidJson(gs::wire::EntityJson(out[1]), &v) && v.Get("at") && v.Get("at")->IsObject(), "a shell says where it is now");
}

void TestParams() {
    namespace sp = melange::oasis::stateparams;
    auto f = sp::ParseFilter("{}", 5, 10);
    Expect(f.hz == 5 && f.kinds == gs::wire::kAllKinds, "filter defaults");
    f = sp::ParseFilter("{\"hz\":0}", 5, 10);
    Expect(f.hz == 1, "hz clamped up");
    f = sp::ParseFilter("{\"hz\":99}", 2, 5);
    Expect(f.hz == 5, "hz clamped down");
    f = sp::ParseFilter("{\"hz\":3.7,\"kinds\":[\"Crate\",\"nope\",7,\"Projectile\"]}", 2, 5);
    Expect(f.hz == 3 && f.kinds == (gs::wire::KindBit(gs::EntityKind::Crate) | gs::wire::KindBit(gs::EntityKind::Projectile)),
           "hz and kinds");
    f = sp::ParseFilter("not json", 4, 10);
    Expect(f.hz == 4 && f.kinds == gs::wire::kAllKinds, "malformed filter");

    auto q = sp::ParseInspect("{\"handle\":4101}");
    Expect(q.error.empty() && q.byHandle && q.handle == 4101 && q.len == 256, "inspect by handle");
    q = sp::ParseInspect("{\"addr\":\"0x95B4A8\",\"len\":16}");
    Expect(q.error.empty() && !q.byHandle && q.addr == 0x95b4a8 && q.len == 16, "inspect by hex address");
    q = sp::ParseInspect("{\"addr\":9811112}");
    Expect(q.error.empty() && q.addr == 9811112, "inspect by numeric address");
    for (const char* bad : {"{}", "{\"handle\":1,\"addr\":2}", "{\"addr\":0}", "{\"addr\":\"95b4a8\"}", "{\"addr\":\"0xzz\"}",
                            "{\"addr\":-4}", "{\"addr\":1,\"len\":0}", "{\"addr\":1,\"len\":4097}", "{\"handle\":-1}",
                            "{\"addr\":\"0xfffffff0\",\"len\":64}", "[]"})
        Expect(!sp::ParseInspect(bad).error.empty(), std::string("inspect rejects ") + bad);

    std::string p;
    Expect(sp::ParsePrefix("{}", &p) && p.empty(), "no prefix");
    Expect(sp::ParsePrefix("{\"prefix\":\"Wind.\"}", &p) && p == "Wind.", "prefix");
    Expect(!sp::ParsePrefix("{\"prefix\":5}", &p), "prefix must be a string");
    Expect(!sp::ParsePrefix(("{\"prefix\":\"" + std::string(64, 'a') + "\"}").c_str(), &p), "prefix length");

    const uint8_t bytes[4] = {0x00, 0xab, 0x7f, 0xff}, ok[4] = {1, 1, 0, 1};
    ExpectEq(sp::Hex(bytes, ok, 4), "00ab??ff", "hex with unreadable bytes");

    gs::EntityKind k;
    Expect(gs::wire::KindFromName("Barrel", &k) && k == gs::EntityKind::Barrel && !gs::wire::KindFromName("barrel", &k), "kind names");
    ExpectEq(gs::wire::TypeName(gs::VarType::StringTable), "StringTable", "type names");
}

// A fake engine sweep: land fills y <= 0 and reports a raw normal of (0, 3, 0), like the engine's unnormalised one.
gs::Vec3 g_sweepStep{};
int g_sweepTicks = 0, g_sweeps = 0;
gs::Vec3 g_sweepNormal{0.f, 3.f, 0.f};
float g_sweepTimeBias = 0.f;
bool FloorSweep(const gs::Vec3& o, const gs::Vec3& step, int ticks, d::RawLandHit* out) {
    ++g_sweeps;
    g_sweepStep = step;
    g_sweepTicks = ticks;
    *out = d::RawLandHit{};
    float k;
    if (o.y <= 0.f) k = 0.f;
    else if (step.y < 0.f) k = -o.y / step.y;
    else return true;
    k += g_sweepTimeBias;
    if (k > static_cast<float>(ticks) + 1.f) return true;  // the engine gives up one step past the end
    *out = d::RawLandHit{true, k, g_sweepNormal};
    return true;
}
bool FailedSweep(const gs::Vec3&, const gs::Vec3&, int, d::RawLandHit*) { return false; }

bool Near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

void TestLandRay() {
    gs::LandHit h{};
    using R = gs::LandRayResult;
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    g_sweeps = 0;
    Expect(d::SegmentLandRay(&FloorSweep, {0, nan, 0}, {0, -1, 0}, &h) == R::Invalid, "NaN start is invalid");
    Expect(d::SegmentLandRay(&FloorSweep, {0, 1, 0}, {inf, -1, 0}, &h) == R::Invalid, "infinite end is invalid");
    Expect(d::SegmentLandRay(&FloorSweep, {2e6f, 1, 0}, {0, -1, 0}, &h) == R::Invalid, "a point beyond 1e6 is invalid");
    Expect(d::SegmentLandRay(&FloorSweep, {0, 1, 0}, {0, -1, 0}, nullptr) == R::Invalid, "no output is invalid");
    Expect(d::SegmentLandRay(&FloorSweep, {5, -3, 5}, {5, -3, 5}, &h) == R::Miss, "a zero-length segment never hits");
    Expect(g_sweeps == 0, "rejected segments never reach the engine");

    Expect(d::SegmentLandRay(&FloorSweep, {0, 10, 0}, {0, -30, 0}, &h) == R::Hit, "a ray into the floor hits");
    Expect(g_sweepTicks == d::kLandRayTicks && Near(g_sweepStep.y, -0.04f, 1e-6f), "the engine's 1000 steps");
    Expect(Near(h.t, 0.25f), "t along the segment");
    Expect(h.normal.x == 0.f && Near(h.normal.y, 1.f) && h.normal.z == 0.f, "the normal is normalised");
    Expect(d::SegmentLandRay(&FloorSweep, {0, -5, 0}, {0, -6, 0}, &h) == R::Hit && h.t == 0.f, "a start inside land hits at 0");
    Expect(d::SegmentLandRay(&FloorSweep, {0, 10, 0}, {0, 20, 0}, &h) == R::Miss, "a ray away from the floor misses");
    Expect(d::SegmentLandRay(&FloorSweep, {0, 10, 0}, {0, 0.5f, 0}, &h) == R::Miss, "a ray that stops short misses");
    g_sweepTimeBias = 0.5f;
    Expect(d::SegmentLandRay(&FloorSweep, {0, 10, 0}, {0, 0.f, 0}, &h) == R::Miss,
           "a hit the engine reports past the end of the segment is a miss");
    g_sweepTimeBias = 0.f;

    // Long segments: only the first 4096 units are swept; t stays relative to the whole segment.
    Expect(d::SegmentLandRay(&FloorSweep, {0, 1000, 0}, {0, -9000, 0}, &h) == R::Hit, "a long ray hits");
    Expect(Near(g_sweepStep.y, -gs::kLandRayMaxLength / d::kLandRayTicks, 1e-4f), "a long ray is swept over 4096 units");
    Expect(Near(h.t, 0.1f), "t of a long ray is relative to the whole segment");
    Expect(d::SegmentLandRay(&FloorSweep, {0, 5000, 0}, {0, -5000, 0}, &h) == R::Miss, "land beyond 4096 units is not seen");

    g_sweepNormal = {0.f, 0.f, 0.f};
    const float len = std::sqrt(425.f);  // the segment below is (3, -20, 4)
    Expect(d::SegmentLandRay(&FloorSweep, {0, 10, 0}, {3, -10, 4}, &h) == R::Hit && Near(h.normal.x, -3.f / len) &&
               Near(h.normal.y, 20.f / len) && Near(h.normal.z, -4.f / len),
           "no usable normal: it faces the ray");
    g_sweepNormal = {nan, 1.f, 0.f};
    Expect(d::SegmentLandRay(&FloorSweep, {0, 10, 0}, {0, -10, 0}, &h) == R::Hit && Near(h.normal.y, 1.f),
           "a NaN normal also faces the ray");
    g_sweepNormal = {0.f, 3.f, 0.f};
    Expect(d::SegmentLandRay(&FailedSweep, {0, 10, 0}, {0, -10, 0}, &h) == R::Unavailable, "a failed sweep is unavailable");
    Expect(d::SegmentLandRay(nullptr, {0, 10, 0}, {0, -10, 0}, &h) == R::Unavailable, "no sweep is unavailable");

    d::FrameBudget b;
    int taken = 0;
    for (int i = 0; i < 300; ++i) taken += b.Take(7, gs::kLandRaysPerFrame);
    Expect(taken == gs::kLandRaysPerFrame, "the per-frame budget caps the calls");
    Expect(b.Take(8, gs::kLandRaysPerFrame), "the budget refills on the next frame");
}

// wum.game.turn()/ui(): the phase from the timer messages, "mine" with its latch, and the change detection.
void TestTurn() {
    using gs::Local;
    using gs::TurnMsg;
    using gs::TurnPhase;
    gs::TurnTracker t;
    gs::TurnInput in;

    // Not in a match: the view is empty and a stale phase is dropped.
    t.OnMessage(TurnMsg::TurnStarted);
    gs::TurnView v = t.Update(in);
    Expect(v.team == -1 && v.worm == -1 && !v.mine && v.phase == TurnPhase::None, "outside a match the view is empty");

    // Offline: mine = the team is local and not AI; the phase follows the messages.
    in.inMatch = true;
    in.team = 1;
    in.worm = 6;
    in.teamLocal = true;
    t.OnMessage(TurnMsg::TurnStarted);
    v = t.Update(in);
    Expect(v.team == 1 && v.worm == 6 && v.mine && !v.ai && v.phase == TurnPhase::Play, "offline human turn");
    in.teamAi = true;
    v = t.Update(in);
    Expect(v.ai && !v.mine, "a CPU team's turn is not mine even though it is local");
    in.teamAi = false;
    in.teamLocal = false;
    Expect(!t.Update(in).mine, "a team that is not local is not mine");
    in.teamLocal = true;
    t.OnMessage(TurnMsg::RetreatStart);
    ExpectEq(gs::PhaseName(t.Update(in).phase), "retreat", "retreat");
    t.OnMessage(TurnMsg::PostActivityStart);
    ExpectEq(gs::PhaseName(t.Update(in).phase), "settle", "settle");
    t.OnMessage(TurnMsg::TurnEnded);
    ExpectEq(gs::PhaseName(t.Update(in).phase), "none", "turn ended");
    in.team = in.worm = -1;
    v = t.Update(in);
    Expect(v.team == -1 && v.worm == -1 && !v.mine && !v.ai, "between turns offline: no team, not mine");

    // The Ready? intro: it may begin before or after Turn.Started, and ends with either timer message.
    in.team = 0;
    in.worm = 0;
    t.OnMessage(TurnMsg::HotSeatStart);
    v = t.Update(in);
    Expect(v.phase == TurnPhase::Intro && t.ReadyIntro(v), "intro");
    t.OnMessage(TurnMsg::TurnStarted);
    Expect(t.Update(in).phase == TurnPhase::Intro, "Turn.Started after the intro began does not end it");
    t.OnMessage(TurnMsg::HotSeatEnd);
    Expect(t.Update(in).phase == TurnPhase::Play, "the intro ends in play");
    t.OnMessage(TurnMsg::RetreatStart);
    t.OnMessage(TurnMsg::HotSeatEnd);
    Expect(t.Update(in).phase == TurnPhase::Retreat, "a late HotSeatEnd does not undo retreat");
    t.OnMessage(TurnMsg::HotSeatStart);
    t.OnMessage(TurnMsg::TurnEnded);
    Expect(t.Update(in).phase == TurnPhase::None, "turn end clears an unfinished intro");
    in.team = -1;
    t.OnMessage(TurnMsg::TurnStarted);
    Expect(t.Update(in).phase == TurnPhase::None, "no team: phase none whatever the messages said");

    // The weapon panel: the messages open and close it; the turn end and the match end close it.
    Expect(!t.WeaponPanel(), "panel closed");
    t.OnMessage(TurnMsg::PanelOpened);
    Expect(t.WeaponPanel(), "panel opened");
    t.OnMessage(TurnMsg::PanelClosed);
    Expect(!t.WeaponPanel(), "panel closed again");
    t.OnMessage(TurnMsg::PanelOpened);
    t.OnMessage(TurnMsg::TurnEnded);
    Expect(!t.WeaponPanel(), "turn end closes the panel");
    t.OnMessage(TurnMsg::PanelOpened);
    t.Update(gs::TurnInput());
    Expect(!t.WeaponPanel(), "leaving the match closes the panel");

    // Online: the net layer decides; Unknown (between turns) keeps the last answer.
    gs::TurnTracker o;
    gs::TurnInput on;
    on.inMatch = on.online = true;
    on.team = 0;
    on.worm = 1;
    on.current = Local::Yes;
    Expect(o.Update(on).mine, "online: my player's turn");
    on.current = Local::No;
    Expect(!o.Update(on).mine, "online: another player's turn");
    on.current = Local::Yes;
    o.Update(on);
    on.team = on.worm = -1;
    on.current = Local::Unknown;
    v = o.Update(on);
    Expect(v.mine && v.team == -1, "between turns the last value is kept (no flicker)");
    on.team = 2;
    Expect(o.Update(on).mine, "Unknown during a turn keeps it too");
    on.current = Local::No;
    o.Update(on);
    on.current = Local::Unknown;
    Expect(!o.Update(on).mine, "a latched No stays No");
    on.current = Local::Yes;
    o.Update(on);
    on.inMatch = false;
    o.Update(on);
    on.inMatch = true;
    on.current = Local::Unknown;
    Expect(!o.Update(on).mine, "a new match starts with an empty latch");
    on.teamAi = true;
    on.current = Local::Yes;
    v = o.Update(on);
    Expect(v.ai && v.mine, "online: ai comes from the team, mine from the net layer");
    gs::TurnTracker off;
    gs::TurnInput offIn;
    offIn.inMatch = true;
    offIn.team = 0;
    offIn.teamLocal = true;
    Expect(off.Update(offIn).mine, "offline uses the team");
    // Melange 0.21: the turn of a roster AI team or a taken seat.
    offIn.computer = offIn.pilotHere = true;
    v = off.Update(offIn);
    Expect(v.ai && !v.mine && v.pilot && !v.fallback, "a computer team's turn offline");
    gs::TurnTracker c;
    gs::TurnInput ci;
    ci.inMatch = ci.online = ci.computer = ci.pilotHere = ci.fallback = true;
    ci.team = 2;
    ci.current = Local::Yes;
    v = c.Update(ci);
    Expect(v.ai && !v.mine && v.pilot && v.fallback, "online, on the machine that plays it");
    ci.team = -1;
    ci.computer = ci.pilotHere = ci.fallback = false;
    ci.current = Local::Unknown;
    v = c.Update(ci);
    Expect(!v.mine && !v.ai && !v.pilot, "mine does not flash in the gap after it");
    ci.team = 0;
    ci.current = Local::Yes;
    Expect(c.Update(ci).mine, "my own turn after it");
    ci.team = 3;
    ci.computer = true;
    ci.current = Local::No;
    v = c.Update(ci);
    Expect(v.ai && !v.mine && !v.pilot, "another machine plays it");

    // melange.ui reports three of the five flags.
    gs::UiView a, b;
    Expect(a.SameEvent(b), "equal views");
    b.feCursor = b.attract = true;
    Expect(a.SameEvent(b), "feCursor and attract are polled, not events");
    b.pause = true;
    Expect(!a.SameEvent(b), "pause changes the event");
    a = b;
    b.weaponPanel = true;
    Expect(!a.SameEvent(b), "weaponPanel changes the event");
    a = b;
    b.readyIntro = true;
    Expect(!a.SameEvent(b), "readyIntro changes the event");
}
}  // namespace

// 0.21: payload kinematics (the engine's own GetPosition models) and the crate content id.
void TestKinematics() {
    World w = MakeWorld();
    const uintptr_t vtPara = FakeClass(".?AVParabolicPayloadLogicEntity@@", {".?AVPayloadLogicEntity@@"});
    const uintptr_t vtWalk = FakeClass(".?AVWalkingPayloadLogicEntity@@", {".?AVPayloadLogicEntity@@"});
    const uintptr_t vtFly = FakeClass(".?AVFlyingPayloadLogicEntity@@", {".?AVPayloadLogicEntity@@"});
    const uintptr_t vtCrate = FakeClass(".?AVCrateLogicEntity@@", {".?AVLogicEntity@@"});
    // slot 9 (+0x24) of each vtable: the getter that names the model
    reinterpret_cast<uintptr_t*>(vtPara)[9] = 0x575d10;
    reinterpret_cast<uintptr_t*>(vtWalk)[9] = 0x591d40;
    reinterpret_cast<uintptr_t*>(vtFly)[9] = 0x57df40;
    auto obj = [&](uintptr_t vt) -> Block& {
        Block& b = New(0x200);
        b.Put<uintptr_t>(0, vt);
        b.Put<uintptr_t>(0xc4, Descriptor(kString, "kWeaponSheep", 0));
        return b;
    };
    const float p0[3] = {100.f, 200.f, 300.f}, v0[3] = {0.5f, 0.25f, -0.5f}, a[3] = {0.f, -0.00025f, 0.0001f};
    Block& para = obj(vtPara);
    memcpy(&para.bytes[0x28], p0, 12);
    memcpy(&para.bytes[0x34], v0, 12);
    memcpy(&para.bytes[0x40], a, 12);
    para.Put<uint32_t>(0x1a0, 1000);
    Block& walk = obj(vtWalk);
    memcpy(&walk.bytes[0x28], p0, 12);
    memcpy(&walk.bytes[0x34], v0, 12);
    walk.Put<uint32_t>(0x180, 1500);
    Block& fly = obj(vtFly);
    memcpy(&fly.bytes[0x28], p0, 12);
    memcpy(&fly.bytes[0x34], v0, 12);
    Block& crate = obj(vtCrate);
    crate.Put<int32_t>(0x28, 9);
    Block& early = obj(vtPara);  // t0 after the clock: dt clamps at 0
    memcpy(&early.bytes[0x28], p0, 12);
    memcpy(&early.bytes[0x34], v0, 12);
    memcpy(&early.bytes[0x40], a, 12);
    early.Put<uint32_t>(0x1a0, 9000);

    constexpr uint16_t cap = 8;
    Block& entries = New(cap * 0x24);
    uintptr_t objs[] = {para.At(), walk.At(), fly.At(), crate.At(), early.At()};
    for (uint16_t i = 0; i < 5; ++i) {
        entries.Put<uintptr_t>(static_cast<size_t>(i + 1) * 0x24 + 0xc, objs[i]);
        entries.Put<uint32_t>(static_cast<size_t>(i + 1) * 0x24 + 0x14, static_cast<uint32_t>(i + 1) | 1u << 12);
    }
    Block& tbl = New(0x18);
    tbl.Put<uintptr_t>(0, entries.At());
    tbl.Put<uint16_t>(0x16, cap);
    Block& tm = New(0x40);
    tm.Put<uintptr_t>(0x1c, tbl.At());
    tm.Put<uint32_t>(0x38, 3000);  // the sim clock
    Block& global = New(4);
    global.Put<uintptr_t>(0, tm.At());
    w.layout.taskManager = global.At();
    Expect(d::SimClock(w.layout) == 3000, "sim clock from the task manager +0x38");

    gs::Entity out[8] = {};
    const int n = d::WalkEntities(w.layout, out, 8);
    Expect(n == 5, "five entities");
    const gs::Entity& P = out[0];
    const float dt = 2000.f, h = 0.5f * dt * dt;
    Expect(P.motion == gs::Entity::Motion::Parabolic && P.t0 == 1000 && P.a.y == -0.00025f, "parabolic model and terms");
    Expect(std::fabs(P.livePos.x - (100.f + 0.5f * dt)) < 1e-3f && std::fabs(P.livePos.y - (200.f + 0.25f * dt - 0.00025f * h)) < 1e-2f &&
               std::fabs(P.livePos.z - (300.f - 0.5f * dt + 0.0001f * h)) < 1e-2f,
           "parabolic live position = p0 + v0 dt + a dt^2/2");
    Expect(std::fabs(P.liveVel.y - (0.25f - 0.00025f * dt)) < 1e-5f, "parabolic live velocity = v0 + a dt");
    Expect(P.pos.x == 100.f && P.vel.y == 0.25f, "pos/vel keep their 0.20 meaning (the stored values)");
    const gs::Entity& W = out[1];
    Expect(W.motion == gs::Entity::Motion::Linear && W.t0 == 1500 && std::fabs(W.livePos.x - (100.f + 0.5f * 1500.f)) < 1e-3f &&
               W.liveVel.z == -0.5f,
           "walking live position = p0 + v dt");
    const gs::Entity& F = out[2];
    Expect(F.motion == gs::Entity::Motion::Raw && F.livePos.y == 200.f && F.liveVel.x == 0.5f, "flying: the stored values");
    Expect(out[3].kind == gs::EntityKind::Crate && out[3].contents == 9, "crate content id at +0x28");
    Expect(out[0].contents == -1, "no contents for a payload");
    Expect(out[4].livePos.x == 100.f && out[4].liveVel.y == 0.25f, "a model whose t0 is ahead of the clock gives p0/v0");
}

// 0.21: the pure rules of the client world reads (game/state/reads.h).
void TestReads() {
    namespace rd = gs::reads;
    for (const char* ok : {"Gravity", "Gravity.Slow", "Low.Gravity.Multiplier", "Tweaks.MaxPowerUpTime", "Wind.MaxSpeed"})
        Expect(rd::VarAllowed(ok), std::string("var allowed: ") + ok);
    for (const char* no : {"gravity", "Gravity ", "Mine.DudProbability", "Mine.MaxFuse", "Mine.MinFuse", "Crate.Contents",
                           "Inventory0.WeaponDelays", "Wind.Speed", "", "RandomSeed", "Worm.FallDamageRatio2"})
        Expect(!rd::VarAllowed(no), std::string("var refused: '") + no + "'");
    Expect(!rd::VarAllowed(nullptr), "var refused: null");
    const char* const* list = nullptr;
    Expect(rd::VarAllowList(&list) == 5 && rd::ExtraVarAllowList(&list) == 1 && rd::VarAllowed(list[0]), "5 vars and the fall-damage ratio");

    for (const char* ok : {"kWeaponBazooka", "kUtilityJetpack", "kWeaponGraveSpade"})
        Expect(rd::WeaponNameAllowed(ok), std::string("weapon allowed: ") + ok);
    for (const char* no : {"Inventory.Team1", "Inventory.Worm3", "GM.SchemeData", "Team.Data0", "", "kweaponBazooka"})
        Expect(!rd::WeaponNameAllowed(no), std::string("weapon refused: '") + no + "'");
    {
        int n = 0;
        for (int id = -1; id < 0x60; ++id) n += rd::PanelItem(id);
        Expect(n == 43 && rd::PanelItem(1) && rd::PanelItem(29) && rd::PanelItem(34) && rd::PanelItem(47), "43 panel items");
        for (int no : {0, 30, 31, 32, 33, 48, 59, 66, 67, 68}) Expect(!rd::PanelItem(no), "not a panel item");
    }
    {
        const gs::Vec3 z{0.f, 0.f, 0.f}, g{0.f, -0.0002f, 0.f};
        const int drop = rd::SeaWindowMs({0.f, 95.f, 0.f}, z, g, 0.f, 10000);
        Expect(drop == 1000 || drop == 1001, "sea window: a drop of 100 at 2e-4 is 1000 ms, rounded up");
        Expect(rd::SeaWindowMs({0.f, 95.f, 0.f}, {0.f, 0.1f, 0.f}, g, 0.f, 10000) == 1619, "sea window: thrown up");
        Expect(rd::SeaWindowMs({0.f, 95.f, 0.f}, {0.f, -0.5f, 0.f}, z, 0.f, 10000) == 200, "sea window: no gravity");
        Expect(rd::SeaWindowMs({0.f, 95.f, 0.f}, {0.f, 0.5f, 0.f}, z, 0.f, 10000) == 10000, "sea window: never falls");
        Expect(rd::SeaWindowMs({0.f, -50.f, 0.f}, z, g, 0.f, 10000) == 10000, "sea window: below the sea");
        Expect(rd::SeaWindowMs({0.f, 95.f, 0.f}, z, g, 0.f, 500) == 500, "sea window: capped");
        Expect(rd::SeaWindowMs({0.f, 95.f, 0.f}, {0.f, -0.5f, 0.f}, {0.f, 0.0002f, 0.f}, 0.f, 10000) == 209,
               "sea window: upward acceleration, the first crossing");
    }
    Expect(!rd::WeaponNameAllowed(nullptr), "weapon refused: null");
    {
        // online the engine's local flag is 0 for every team: the owner key decides
        gs::Snapshot o{};
        o.teamCount = 3;
        for (int i = 0; i < 3; ++i) o.teams[i].slot = o.teams[i].alliance = static_cast<uint8_t>(i);
        strcpy(o.teamMore[0].owner, "ST:dbba1");
        strcpy(o.teamMore[1].owner, "ST:DBBA0");
        o.match.currentTeam = -1;
        const char* keys[] = {"ST:dbba0"};
        const char* w = nullptr;
        rd::ApplyOwners(&o, keys, 1);
        Expect(!o.teams[0].local && o.teams[1].local && !o.teams[2].local, "owners: only my key's team is local");
        Expect(rd::ResolveViewer(o, -1, &w) == 1, "owners: the viewer is my team");
        Expect(rd::ResolveViewer(o, 0, &w) == -1 && std::string(w) == "not-local", "owners: not the other player's");
        rd::ApplyOwners(&o, keys, 0);
        Expect(rd::ResolveViewer(o, -1, &w) == -1, "owners: no key, no viewer");
        // a hot seat: both teams are local, the opponent is refused during my turn; a CPU team never reads
        o.teams[0].local = o.teams[1].local = true;
        o.match.currentTeam = 0;
        Expect(rd::ResolveViewer(o, 1, &w) == -1 && std::string(w) == "not-your-turn", "hot seat: not the opponent");
        o.teams[1].alliance = 0;
        Expect(rd::ResolveViewer(o, 1, &w) == 1, "hot seat: an ally is fine");
        o.teams[1].ai = true;
        Expect(rd::ResolveViewer(o, 1, &w) == -1 && std::string(w) == "not-local", "a stock CPU team is never the viewer");
    }
    gs::Snapshot s{};
    s.match.inMatch = true;
    s.match.currentTeam = 1;
    s.teamCount = 4;
    for (int i = 0; i < 4; ++i) s.teams[i] = {}, s.teams[i].slot = static_cast<uint8_t>(i);
    s.teams[0].alliance = 0, s.teams[1].alliance = 1, s.teams[2].alliance = 0, s.teams[3].alliance = 2;
    s.teams[0].local = true;
    const char* why = nullptr;
    Expect(rd::ResolveViewer(s, -1, &why) == 0, "default viewer: the only local team");
    Expect(rd::ResolveViewer(s, 1, &why) == -1 && std::string(why) == "not-local", "an enemy as viewer: not-local");
    Expect(rd::ResolveViewer(s, 9, &why) == -1 && std::string(why) == "no-team", "a missing viewer: no-team");
    s.teams[1].local = true;
    Expect(rd::ResolveViewer(s, -1, &why) == 1, "default viewer: the current team when it is local");
    s.match.currentTeam = 3;
    Expect(rd::ResolveViewer(s, -1, &why) == -1 && std::string(why) == "no-viewer", "two local teams, neither current");
    Expect(rd::MayRead(s, 0, 0, &why) && rd::MayRead(s, 0, 2, &why), "own and allied may be read");
    Expect(!rd::MayRead(s, 0, 1, &why) && std::string(why) == "not-allied", "enemy refused");
    Expect(!rd::MayRead(s, 0, 3, &why) && !rd::MayRead(s, 2, 1, &why), "every other alliance refused");
    Expect(!rd::MayRead(s, 0, 7, &why) && std::string(why) == "no-team", "missing team refused");
    Expect(!rd::CrateSpyOn(s, 0), "no crate spy by default");
    s.teamMore[1].crateSpy = true;
    Expect(!rd::CrateSpyOn(s, 0) && rd::CrateSpyOn(s, 1) && !rd::CrateSpyOn(s, -1), "crate spy is the viewer's own");

    auto ent = [](gs::EntityKind k, const char* type, const char* label) {
        gs::Entity e{};
        e.kind = k;
        strcpy(e.type, type);
        strcpy(e.label, label);
        return e;
    };
    Expect(rd::KindOf(ent(gs::EntityKind::Projectile, "ParabolicPayloadLogicEntity", "Landmine")) == rd::Kind::Mine, "mine");
    Expect(rd::KindOf(ent(gs::EntityKind::Projectile, "WalkingPayloadLogicEntity", "OldWoman")) == rd::Kind::Walker, "walker");
    Expect(rd::KindOf(ent(gs::EntityKind::Projectile, "JumpingPayloadLogicEntity", "Sheep")) == rd::Kind::Walker, "hopper");
    Expect(rd::KindOf(ent(gs::EntityKind::Projectile, "FlyingPayloadLogicEntity", "SuperSheep")) == rd::Kind::Flyer, "flyer");
    Expect(rd::KindOf(ent(gs::EntityKind::Projectile, "HomingPayloadLogicEntity", "HomingMissile")) == rd::Kind::Flyer, "homing");
    Expect(rd::KindOf(ent(gs::EntityKind::Projectile, "ParabolicPayloadLogicEntity", "Bazooka")) == rd::Kind::Projectile, "shell");
    Expect(rd::KindOf(ent(gs::EntityKind::Other, "NewSentryGunLogicEntity", "")) == rd::Kind::Sentry, "sentry");
    Expect(rd::KindOf(ent(gs::EntityKind::Other, "TimerLogicEntity", "")) == rd::Kind::None, "other");
    Expect(rd::KindOf(ent(gs::EntityKind::Worm, "WXWormLogicEntity", "")) == rd::Kind::None, "worms are not entities here");
    Expect(rd::KindFromName("walker") == rd::Kind::Walker && rd::KindFromName("worm") == rd::Kind::None &&
               std::string(rd::KindName(rd::Kind::Sentry)) == "sentry",
           "kind names");

    Expect(rd::FuelShown(7500) == 15 && rd::FuelShown(6000) == 12 && rd::FuelShown(5700) == 11 && rd::FuelShown(0) == 0, "the jetpack's number");

    rd::MoveTracker t;
    const gs::Vec3 fwd{0.f, 0.3f, 0.2f}, back{0.f, 0.3f, -0.2f}, still{0.f, 0.f, 0.f};
    // yaw 0 faces +z
    ExpectEq(rd::MoveName(t.Update(3, 0, still, 0.f, rd::Utility::None)), "walking", "ambulatory");
    ExpectEq(rd::MoveName(t.Update(3, 1, still, 0.f, rd::Utility::None)), "jumping", "take-off");
    ExpectEq(rd::MoveName(t.Update(3, 2, fwd, 0.f, rd::Utility::None)), "jumping", "a jump goes along the facing");
    ExpectEq(rd::MoveName(t.Update(3, 2, {0.f, -0.3f, 0.2f}, 0.f, rd::Utility::None)), "jumping", "still the jump, coming down");
    t.Update(3, 0, still, 0.f, rd::Utility::None);
    t.Update(3, 1, still, 0.f, rd::Utility::None);
    ExpectEq(rd::MoveName(t.Update(3, 2, back, 0.f, rd::Utility::None)), "backflipping", "a backflip goes against the facing");
    t.Update(3, 0, still, 0.f, rd::Utility::None);
    ExpectEq(rd::MoveName(t.Update(3, 2, back, 0.f, rd::Utility::None)), "falling", "ballistic without a take-off: falling");
    ExpectEq(rd::MoveName(t.Update(3, 3, back, 0.f, rd::Utility::None)), "sliding", "sliding");
    ExpectEq(rd::MoveName(t.Update(3, 5, still, 0.f, rd::Utility::Rope)), "roping", "rope");
    ExpectEq(rd::MoveName(t.Update(3, 2, still, 0.f, rd::Utility::Jetpack)), "jetpacking", "jetpack");
    ExpectEq(rd::MoveName(t.Update(3, 2, still, 0.f, rd::Utility::Parachute)), "parachuting", "parachute");
    ExpectEq(rd::MoveName(t.Update(3, 8, still, 0.f, rd::Utility::None)), "drowning", "drowning");
    Expect(rd::UtilityOfType("NinjaRopeUtilityLogicEntity") == rd::Utility::Rope &&
               rd::UtilityOfType("JetpackUtilityLogicEntity") == rd::Utility::Jetpack &&
               rd::UtilityOfType("ParachuteLogicEntity") == rd::Utility::Parachute && rd::UtilityOfType("X") == rd::Utility::None,
           "utility classes");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::pair<const char*, void (*)()> tests[] = {{"text", TestText},         {"snapshot", TestSnapshot},
                                                         {"teams8", TestSnapshot8}, {"golden", TestSnapshotGolden},
                                                         {"vars", TestVars},         {"rtti", TestRtti},
                                                         {"entities", TestEntities}, {"params", TestParams},
                                                         {"landray", TestLandRay},
                                                         {"turn", TestTurn},
                                                         {"kinematics", TestKinematics}, {"reads", TestReads}};
    for (const auto& [name, fn] : tests) {
        const int before = g_fail;
        fn();
        printf("  %-10s %s\n", name, g_fail == before ? "ok" : "FAILED");
    }
    for (Block* b : g_blocks) delete b;
    printf("gamestate_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
