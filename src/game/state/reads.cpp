// The engine half of the client world reads (reads.h): the team inventory through the game's own total, the per-frame
// movement-state tracker and the few object fields the readers need. Main thread only, read-only.
#include <windows.h>

#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "game/state/reads.h"
#include "lua/sim/sim_worms.h"
#include "lua/sim/tweak.h"
#include "melange/sim.h"
#include "melange/weapons.h"
#include "net/net.h"
#include "teams/takeover/takeover.h"
#include "teams/w32/w32.h"
#include "weapons/engine.h"

namespace melange::gamestate::reads {
namespace {
// int __cdecl (wormIndex, weaponId): the worm + team + alliance stores with the delays and the enable bytes applied,
// what the weapon panel shows: 0 none or delayed, -1 unlimited (Rm.cpp; m3-design B0: no side effect, 6913 data
// values unchanged over repeated calls). The bound at 0x50d643 is 0x10, or 0x20 with the 32-worm layer installed.
constexpr uintptr_t kWormAmmo = 0x50d640;
constexpr int kEnumCount = 0x45;

int CallAmmo(int worm, int weapon) {
    __try {
        return reinterpret_cast<int(__cdecl*)(int, int)>(kWormAmmo)(worm, weapon);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return INT_MIN;
    }
}

bool AmmoCodeOk() {
    static const bool ok = [] {
        const bool b = mem::Expect(kWormAmmo, {0x83, 0xec, 0x1c, 0x83, 0x7c, 0x24, 0x20, -1, 0x53, 0x8b, 0x5c, 0x24}) &&
                       (mem::Expect(kWormAmmo + 7, {0x10}) || mem::Expect(kWormAmmo + 7, {0x20}));
        if (!b) LOG_WARN("[reads] the ammo total 0x50d640 is not build #1077's: wum.game.ammo is off");
        return b;
    }();
    return ok;
}

MoveTracker g_tracker;
WormExtra g_extra[32];
uint64_t g_wantUntil = 0, g_observedFrame = 0;
uint32_t g_serial = 0;
bool g_subscribed = false;

bool MainThread() { return events::FrameCount() > 0 && GetCurrentThreadId() == events::MainThreadId(); }

Utility ActiveUtility() {
    static std::vector<Entity> buf(512);
    const int n = Entities(buf.data(), static_cast<int>(buf.size()));
    for (int i = 0; i < n && i < static_cast<int>(buf.size()); ++i)
        if (const Utility u = UtilityOfType(buf[static_cast<size_t>(i)].type); u != Utility::None) return u;
    return Utility::None;
}

void Observe(const Snapshot& s) {
    if (s.frame == g_observedFrame) return;
    g_observedFrame = s.frame;
    if (s.matchSerial != g_serial) {
        g_serial = s.matchSerial;
        g_tracker.Reset();
    }
    const Utility u = s.match.inMatch && s.match.activeWorm >= 0 ? ActiveUtility() : Utility::None;
    for (int i = 0; i < s.wormCount; ++i) {
        const Worm& w = s.worms[i];
        if (w.slot >= 32) continue;
        WormExtra& x = g_extra[w.slot];
        x.physicsState = w.physicsState;
        x.move = g_tracker.Update(w.slot, w.physicsState, w.vel, w.yaw, w.slot == s.match.activeWorm ? u : Utility::None);
        x.anchored = simworms::Anchored(w.slot);
        x.walkScale = x.jumpScale = simworms::kMoveMax;
        simworms::MoveScaleOf(w.slot, &x.walkScale, &x.jumpScale);
    }
}

// The tracker needs every frame (a take-off lasts a few ticks), so once a mod reads worm states it keeps observing for
// two seconds after the last read, at most one snapshot a frame (the snapshot is cached per frame anyway).
void OnFrame() {
    if (!g_wantUntil || GetTickCount64() > g_wantUntil) return;
    Snapshot s;
    if (Read(&s) && s.match.inMatch) Observe(s);
}
}  // namespace

void MarkLocalTeams(Snapshot* s) {
    if (!MainThread()) return;
    // A match gone on alone after a seat's takeover: no net session is left, the machine's key is the takeover's, and every
    // team it owns is local (gt-takeover T1: without this no team read as local and no brain had a viewer).
    const std::string alone = teams::takeover::AloneKey();
    if (!alone.empty()) {
        const char* one = alone.c_str();
        ApplyOwners(s, &one, 1);
        return;
    }
    if (wum::Phase() != wum::SessionPhase::Match) return;
    const uintptr_t ns = wum::NetService();
    char keys[16][33] = {};
    const char* local[16];
    int n = 0;
    const int count = ns ? wum::PlayerCount(ns) : 0;
    for (int i = 0; i < count && n < 16; ++i) {
        const uintptr_t p = wum::PlayerAt(ns, i);
        uint8_t mine = 0;
        uintptr_t name = 0;
        if (!p || !mem::SafeRead(p + wum::off::PlayerIsLocal, &mine, 1) || !mine || !mem::SafeRead(p + 0x14, &name, 4) || !name)
            continue;
        // byte by byte: the string may end right before an unreadable page
        for (int k = 0; k < 32 && mem::SafeRead(name + k, &keys[n][k], 1) && keys[n][k]; ++k) {}
        local[n] = keys[n];
        ++n;
    }
    ApplyOwners(s, local, n);
}

int Ammo(const Snapshot& s, int viewer, int team, AmmoEntry* out, int max, const char** why) {
    if (!MayRead(s, viewer, team, why)) return -1;
    if (!MainThread() || !AmmoCodeOk() || !s.match.inMatch) return *why = "unavailable", -1;
    // A worm of the team: the active one if it is the team's, else its first living one, else any.
    int worm = -1;
    for (int pass = 0; pass < 3 && worm < 0; ++pass)
        for (int i = 0; i < s.wormCount && worm < 0; ++i) {
            const Worm& w = s.worms[i];
            if (w.team != team || w.slot >= teams::w32::Slots()) continue;
            if (pass == 0 ? w.slot == s.match.activeWorm : pass == 1 ? w.alive : true) worm = w.slot;
        }
    if (worm < 0) return *why = "no-worm", -1;
    int n = 0;
    int32_t base[kEnumCount] = {};
    for (int id = 1; id < kEnumCount; ++id) {
        if (!PanelItem(id)) continue;
        const int c = CallAmmo(worm, id);
        if (c == INT_MIN) return *why = "unavailable", -1;
        base[id] = c;
        const char* name = weapons::engine::EnumName(id);
        if (!name || !*name || n >= max) continue;
        out[n++] = AmmoEntry{name, id, c};
    }
    // Clones share their base's store (docs/weapons.md): the same count under the clone's own name.
    static weapons::CloneInfo clones[weapons::kMaxClones];
    const int k = weapons::Live() ? weapons::Declared(clones, weapons::kMaxClones) : 0;
    for (int i = 0; i < k && i < weapons::kMaxClones && n < max; ++i)
        if (clones[i].live && clones[i].base > 0 && clones[i].base < kEnumCount)
            out[n++] = AmmoEntry{clones[i].name, clones[i].vid, base[clones[i].base]};
    return n;
}

void ObserveWorms(const Snapshot& s) {
    if (!MainThread()) return;
    if (!g_subscribed) {
        g_subscribed = true;
        events::Subscribe(events::Event::Frame, &OnFrame);
    }
    g_wantUntil = GetTickCount64() + 2000;
    if (s.match.inMatch) Observe(s);
}

WormExtra ExtraOf(int slot) { return slot >= 0 && slot < 32 ? g_extra[slot] : WormExtra{}; }

bool ReadUtility(const Snapshot& s, UtilityState* out) {
    if (!MainThread() || !s.match.inMatch || s.match.activeWorm < 0) return false;
    UtilityState u;
    u.kind = ActiveUtility();
    if (u.kind == Utility::None) return false;
    u.worm = s.match.activeWorm;
    for (int i = 0; i < s.wormCount; ++i)
        if (s.worms[i].slot == u.worm) u.active = s.worms[i].physicsState == 5;
    if (u.kind == Utility::Jetpack) {
        VarValue v{};
        if (ReadVar("Jetpack.Fuel", &v) && !v.isVec) u.fuel = FuelShown(static_cast<int>(v.num));
    } else if (u.kind == Utility::Rope) {
        using Hook = UtilityState::Hook;
        uint32_t rope = 0, from = 0, to = 0, mode = 0;
        if (!mem::SafeRead(0x95e114, &rope, 4) || !rope || !mem::SafeRead(rope + 0x38, &mode, 4) || !mem::SafeRead(rope + 0x3c, &u.shots, 4) ||
            !mem::SafeRead(rope + 0x20, &from, 4) || !mem::SafeRead(rope + 0x24, &to, 4))
            return false;
        u.hook = mode == 2 ? Hook::Flying : mode == 3 ? Hook::Land : mode == 4 ? Hook::Object : Hook::Idle;
        if (mode == 3 || mode == 4) {
            constexpr uint32_t kPiece = 0x1c;
            if (!from || to < from + kPiece || to > from + kPiece * 256) return false;
            u.bends = static_cast<int>((to - from) / kPiece) - 1;
            if (!mem::SafeRead(to - kPiece, &u.anchor, sizeof u.anchor) || !mem::SafeRead(to - kPiece + 0xc, &u.length, 4) ||
                !mem::SafeRead(rope + 0x120, &u.angle, 4) || !mem::SafeRead(rope + 0x10c, &u.spin, 4))
                return false;
        }
    }
    *out = u;
    return true;
}

bool SentryPos(uintptr_t object, Vec3* out) {
    Vec3 v{};
    if (!object || !mem::SafeRead(object + 0x20, &v, sizeof v)) return false;
    *out = v;
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool ReadVar(const char* name, VarValue* out) {
    Var v{};
    if (!Var1(name, &v)) return false;
    *out = VarValue{};
    switch (v.type) {
        case VarType::Int:
        case VarType::Uint:
        case VarType::Float: {
            char* end = nullptr;
            out->num = strtod(v.value, &end);
            return end != v.value && std::isfinite(out->num);
        }
        case VarType::Vector: {
            float f[3] = {};
            if (sscanf(v.value, "[%f,%f,%f]", &f[0], &f[1], &f[2]) != 3) return false;
            out->isVec = true;
            out->vec = Vec3{f[0], f[1], f[2]};
            return true;
        }
        default: return false;
    }
}

bool WeaponExists(const char* name) { return name && *name && tweak::FindContainer(name) != 0; }

const char* WeaponField(const char* weapon, const char* field, FieldValue* out) {
    tweak::Value v;
    const tweak::TweakError e = tweak::Get(weapon, field, &v);
    if (e != tweak::TweakError::Ok) return tweak::ToString(e);
    *out = FieldValue{};
    switch (v.type) {
        case weapons::FieldType::Bool: out->type = FieldValue::Type::Bool, out->b = v.b; break;
        case weapons::FieldType::String: out->type = FieldValue::Type::String, out->str = v.str ? v.str : ""; break;
        default: out->type = FieldValue::Type::Number, out->num = v.num; break;
    }
    return nullptr;
}

const char* ContentName(int32_t id) {
    if (id <= 0 || id >= kEnumCount) return nullptr;
    const char* n = weapons::engine::EnumName(id);
    return n && *n ? n : nullptr;
}
}  // namespace melange::gamestate::reads
