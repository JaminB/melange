// WormAnchor: the engine side of wum.sim.worm (src/lua/sim/sim_worms.cpp) for build #1077.
//
// The worm data containers (WormDataContainer, 16 resource handles at 0x95b4a8; 32 in a 32-slot match, Melange 0.20)
// are the simulation's own state: the physics writes them, Wormsign hashes them (position +0x38, velocity +0x50, state
// +0xf0 among others), so reading them from a sim script is deterministic, and pinning them is too as long as every
// machine pins at the same tick.
//
// The anchor reuses the engine's own "nailed" worm (No More Nails, DirtBallLogicEntity 0x5ce320): bits 0x30 of
// container +0xec. With 0x10 set, WXWormLogicEntity::ChangeState 0x5aa7f0 refuses the Ballistic and Sliding
// transitions and the explosion handler 0x5ae4f0 skips the impulse 0x5ad010; with 0x20 the analog movement input
// is ignored (0x5ac390) and the turn UI knows the worm is nailed. The engine clears the nail on small hits, so three
// hooks keep the anchor whole:
// - WXWormLogicEntity::Update 0x5b1d60 (vtable slot 6, stdcall(this, time)): re-pins the position, zeroes the
//   velocity and re-asserts the flags before and after the worm's own step.
// - ChangeState 0x5aa7f0 (thiscall(this; container, state)): refuses Ballistic/Sliding for an anchored worm even
//   when the engine has just cleared its nail (that is how a knocked worm would otherwise fly).
// - The input handler 0x5ac6e0 (thiscall(this; message), only reached for the active worm): swallows the walk,
//   jump, backflip and jetpack inputs and the fire inputs of the movement utilities (rope, parachute, jetpack,
//   teleport). Turning (Input.MoveLeft/Right on the keyboard: A and D rotate the worm in place) and aiming pass.
//   Inputs arrive on every machine through the same path (live or NetStored replay), so swallowing them here keeps
//   the machines in step. The walk, jump and backflip presses it swallows are queued (0.18) and raised as the sim
//   event sim.anchorInput from the anchor's sim tick hook, after the engine's Update.
// - Fire presses (0.18): the engine's Weapon.Fired comes only once a weapon is done (after both Shotgun shots, with the
//   turn clock running again between them), so a sim mod that must know a pinned worm has attacked this turn hears the
//   press itself as sim.anchorInput "fire". It is taken where the press is posted (a bus Post observer on
//   Input.FirePressed and its fellows: the replicated input's own post, at the same sim step on every machine), for
//   the active worm (0x95fb98) when it is pinned. Queued from the input hook instead, a Shotgun shot of an anchored
//   worm raised nothing in game (gt-st-2 fix run fx1n). A movement utility's fire, which the input hook swallows,
//   raises nothing.
// Scripted kills (0.16, worm:kill): the engine's script-only Worm.KillNow (an IntMessage carrying the slot; every worm
// subscribes, 0x5a5c3c) is posted from here. Its handler in 0x5adcf0 sets "waiting to die" (0x5a70e0) and calls
// TimeToDie 0x5adbf0, which enters DeathThroes (state 7) with a 3000 ms timer at entity +0x128; the throes tick
// 0x5aa080 then runs the death explosion 0x5a9400 and the gravestone 0x5a9310 (both thiscall(entity; container),
// ret 4) and unspawns the worm. Three hooks, enabled only in a match that has posted a kill, apply the kill's options:
// after TimeToDie the timer becomes throes * 20 ms, and the explosion and the grave are skipped when asked. The
// TimeToDie hook also confirms the kill (simworms::KillDue): the explosion and grave hooks act only on a confirmed
// kill, and a posted kill never confirmed is dropped after kKillConfirmTicks. The options and stages are sim state
// (set by sim scripts and the engine at the same tick everywhere) and hashed as "melange.wormkill".
// Notes: docs/gravespade-re-worm.md.
//
// Scripted damage (0.18, worm:damage): the engine's own damage application, ApplyDamage 0x5abc50 (thiscall on the
// logic entity, run for every worm by the GameLogic.ApplyDamage broadcast at the turn end and after poison at the
// turn start), is not called: it applies the worm's whole pending damage (+0x118, every explosion of the turn so far)
// and moves a share of it to a vampire worm. What it does for damage that does not kill is done here instead, in the
// same order of effects: the u16 health at +0x11e is lowered (the worm's label reads it every frame), the floating
// number is the engine's own GSS.CreateDamageGraphic with DamageGraphic.Amount/Position/Offset set as ApplyDamage
// sets them (only with show), and DamagedWorm.Id / DamageTypeTaken (6, poison's type) plus Worm.Damaged are what
// AddDamage leaves; Worm.Damaged also makes the EnergyBarManager recompute the team bars (health minus +0xcc).
// The health is always left at 1 or more, so the death queue is never involved. The ledger is "melange.wormdamage".
// Notes: docs/sandtide-re-damage.md.
// Move scales (0.18, worm:moveScale): the walk reads its speed from the data value Worm.Walk.Speed, through the
// descriptor the entity bound at +0xd4 (0x5a99f0; read in the Ambulatory step 0x5b0da0 at 0x5b0f91 by the getter
// 0x69db80, value at *(desc+4)+0x1c), and every jump and flip launches with one of seven precomputed speeds at
// 0x95fb7c..0x95fb94 (vertical jump vy; backflip vx, vy; forward flip vx, vy; jump vx, vy), which 0x5a5d30 derives from
// the WXWorm.*Height/*Distance data and Gravity and DetectJump 0x5aefa0 reads when it goes Ballistic. Both steps run
// inside the worm's own Update (its state switch at 0x5b1f88), so HkUpdate swaps in the scaled values for a scaled
// worm and puts the originals back after: walk speed times walk, the seven speeds times sqrt(jump) (a ballistic arc's
// height and length both scale with the square of the launch speed). Only a value still holding the swapped bits is
// put back, so an engine recompute inside that Update wins. The ground follow, the slope and edge handling and the
// Ballistic transitions are the engine's own; only the speed differs.
//
// Dying and drowning worms (states 7 and 8) are left to the engine: its drowning check reads the pinned position, so
// a worm the water rises over (feet + Worm.Drown.HeightOffset) enters DrownFloat by itself and the pin lets go
// (sim_worms.cpp, Repin). Verified in game on 2026-10-24: walk and jump inputs swallowed, A/D turned the worm with
// its position fixed, a bazooka at its feet took 53 hp and refused the Ballistic transition, the turn ended normally,
// and water raised 25 units over its feet drowned it.
#include <windows.h>
#include <safetyhook.hpp>

#include <cstdio>
#include <cstring>
#include <mutex>

#include "core/game.h"
#include "core/log.h"
#include "core/mem.h"
#include "core/module.h"
#include "game/state/gamestate_internal.h"
#include "lua/engine50.h"
#include "lua/sim/sim_worms.h"
#include "melange/bus.h"
#include "melange/gamestate.h"
#include "melange/sim.h"
#include "melange/wormsign.h"

namespace {
using melange::gamestate::detail::Rd;
namespace sw = melange::simworms;

constexpr uintptr_t kWormHandles = 0x95b4a8, kWormVt = 0x8747d4;
constexpr uintptr_t kWormUpdate = 0x5b1d60, kWormInput = 0x5ac6e0, kChangeState = 0x5aa7f0;
constexpr uintptr_t kTimeToDie = 0x5adbf0, kDeathExplosion = 0x5a9400, kGravestone = 0x5a9310;
constexpr uintptr_t kMsgFactory = 0x96d14c, kMsgAlloc = 0x691705, kIntMsgInit = 0x691951, kMsgPost = 0x6910e4;
constexpr uintptr_t kXomRoot = 0x966d98, kDataGuid = 0x888288;
constexpr uintptr_t kWeaponNames = 0x90c920;
constexpr int kWeaponNameCount = 0x45;
// Scripted damage: the data store's by-name accessors (cdecl(const char** name, value); the int, uint, float and
// vector setters check the data type 0/1/2/3 and return an HRESULT), the plain Message vtable ApplyDamage builds
// its GSS.CreateDamageGraphic with, and the DamageGraphic.Offset it gives a worm that is not the active one
// ([0x829550] = 17.0f; 0 for the active worm).
constexpr uintptr_t kGetIntByName = 0x50b790, kSetIntByName = 0x50b940, kSetUintByName = 0x50ba00,
                    kSetFloatByName = 0x50bac0, kSetVecByName = 0x50bc40, kMessageVt = 0x81aa14;
constexpr float kOtherWormGraphicOffset = 17.0f;
constexpr int32_t kPoisonDamageType = 6;
constexpr uint32_t kEntitySlot = 0x30;  // WXWormLogicEntity +0x30: the worm index (m_bWormIndexSet at +0x45)
constexpr int kDataVector = 3;
constexpr uint32_t kWalkSpeedRef = 0xd4;  // WXWormLogicEntity +0xd4: the Worm.Walk.Speed data descriptor
constexpr uintptr_t kJumpSpeeds = 0x95fb7c;
constexpr uintptr_t kActiveWormEntity = 0x95fb98;  // the active worm's logic entity (0x5ac6e0 compares `this` with it)
constexpr int kJumpSpeedN = 7;

SafetyHookInline g_hUpdate, g_hInput, g_hChangeState, g_hTimeToDie, g_hDeathExpl, g_hGrave;
bool g_installed = false, g_hooksOn = false, g_logInputs = false, g_killHooksOn = false, g_killOk = false;
bool g_damageOk = false, g_graphicOk = false, g_moveOk = false, g_moveWarned = false;
int g_tickHook = 0, g_contrib = 0, g_context = 0, g_killContrib = 0, g_killTick = 0, g_damageContrib = 0, g_moveContrib = 0;
uint32_t g_idsSerial = 0;

// Guarded container writes: the containers live on the heap, so a plain store under SEH is enough.
bool Poke(uintptr_t addr, const void* in, size_t n) {
    __try {
        memcpy(reinterpret_cast<void*>(addr), in, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The game's data store, as GetData 0x696b44 / the Rm.cpp getters reach it: root service -> data resource manager
// (GUID 0x888288) -> descriptor by name. The descriptor's value lives at *(desc+4)+0x1c; it is released after the copy.
template <class F>
F Method(uintptr_t obj, size_t off) {
    return reinterpret_cast<F>(Rd<uintptr_t>(Rd<uintptr_t>(obj) + off));
}

bool ReadData(const char* name, int wantType, void* out, size_t n) {
    const uintptr_t root = Rd<uintptr_t>(kXomRoot);
    if (!root) return false;
    uintptr_t desc = 0;
    bool ok = false;
    __try {
        const uintptr_t svc = Method<uintptr_t(__stdcall*)(uintptr_t, uintptr_t)>(root, 0x54)(root, kDataGuid);
        if (!svc) return false;
        const char* nm = name;
        const int rc = Method<int(__stdcall*)(uintptr_t, const char**, uintptr_t*)>(svc, 0x74)(svc, &nm, &desc);
        if (rc >= 0 && desc) {
            const int type = Method<int(__stdcall*)(uintptr_t)>(desc, 0x10)(desc);
            if (type == wantType) ok = melange::gamestate::detail::Copy(Rd<uintptr_t>(desc + 4) + 0x1c, out, n);
        }
        if (desc) Method<uintptr_t(__stdcall*)(uintptr_t)>(desc, 0x8)(desc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return ok;
}

uintptr_t ContainerOf(int slot) {
    // Slots 16-31 live in the grown table (0x95b4e8 on) and are read only in a 32-slot match.
    return slot >= 0 && slot < sw::Slots() ? melange::gamestate::detail::Container(kWormHandles, slot, kWormVt) : 0;
}

class EngineBackend final : public sw::Backend {
public:
    bool Read(int slot, sw::WormInfo* w) override {
        const uintptr_t c = ContainerOf(slot);
        if (!c) return false;
        *w = sw::WormInfo{};
        w->active = Rd<uint8_t>(c + 0x124) != 0;
        w->state = Rd<uint32_t>(c + 0xf0);
        w->flags = Rd<uint32_t>(c + 0xec);
        w->health = Rd<uint16_t>(c + 0x11e);
        w->team = Rd<uint8_t>(c + 0x127);
        w->posInTeam = Rd<uint8_t>(c + 0x128);
        const int32_t wi = Rd<int32_t>(c + 0xf4);
        w->weapon = wi >= 1 && wi < kWeaponNameCount ? wi : -1;
        melange::gamestate::detail::Copy(c + 0x38, w->pos, 12);
        melange::gamestate::detail::Copy(c + 0x50, w->vel, 12);
        w->yaw = Rd<float>(c + 0x90);
        w->pitch = Rd<float>(c + 0xd0);
        melange::gamestate::detail::ReadCString(Rd<uintptr_t>(c + 0xb0), w->name, sizeof w->name);
        return true;
    }
    bool Write(int slot, const float pos[3], const float vel[3], uint32_t set, uint32_t clear) override {
        const uintptr_t c = ContainerOf(slot);
        if (!c) return false;
        bool ok = Poke(c + 0x38, pos, 12) && Poke(c + 0x50, vel, 12);
        if (set || clear) {
            const uint32_t f = (Rd<uint32_t>(c + 0xec) | set) & ~clear;
            ok = Poke(c + 0xec, &f, 4) && ok;
        }
        return ok;
    }
    bool Land(float out[6]) override {
        return ReadData("Land.MinBounds", kDataVector, out, 12) && ReadData("Land.MaxBounds", kDataVector, out + 3, 12);
    }
    bool Kill(int slot) override;
    bool Damage(int slot, uint16_t health, uint16_t amount, bool show) override;
    bool SetMove(int slot, uint16_t walk, uint16_t jump) override {
        if (!g_moveOk || !ContainerOf(slot)) return false;
        LOG_INFO("[worms] slot %d: move scale walk %u, jump %u (permille), tick %u", slot, walk, jump, melange::sim::Tick());
        return true;
    }
};
EngineBackend g_backend;

melange::bus::MsgId g_killNowId = melange::bus::kInvalidId;
uint32_t g_killIdSerial = ~0u;

bool PostInt(melange::bus::MsgId id, int32_t v) {
    __try {
        const uintptr_t factory = *reinterpret_cast<uintptr_t*>(kMsgFactory);
        if (!factory) return false;
        const uintptr_t msg = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t)>(kMsgAlloc)(factory, 0xc);
        if (!msg) return false;
        reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t, int32_t)>(kIntMsgInit)(msg, id, v);
        reinterpret_cast<int(__cdecl*)(uintptr_t)>(kMsgPost)(msg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void SetKillHooks(bool on);
void KillTick(uint32_t, void*);

bool EngineBackend::Kill(int slot) {
    const uint32_t serial = melange::sim::MatchSerial();
    if (serial != g_killIdSerial) {
        g_killIdSerial = serial;
        g_killNowId = melange::bus::IdOf("Worm.KillNow");
    }
    if (g_killNowId == melange::bus::kInvalidId || !g_hTimeToDie) return false;
    SetKillHooks(true);
    if (!PostInt(g_killNowId, slot)) return false;
    if (!g_killTick) g_killTick = melange::sim::AddTickHook(&KillTick, nullptr, 11);
    return true;
}

// ---------------------------------------------------------------- scripted damage
melange::bus::MsgId g_graphicId = melange::bus::kInvalidId, g_damagedId = melange::bus::kInvalidId;
uint32_t g_damageIdSerial = ~0u;

// A payload-less engine Message (vtable 0x81aa14, id at +4), built and posted the way ApplyDamage posts
// GSS.CreateDamageGraphic.
bool PostPlain(melange::bus::MsgId id) {
    if (id == melange::bus::kInvalidId) return false;
    __try {
        const uintptr_t factory = *reinterpret_cast<uintptr_t*>(kMsgFactory);
        if (!factory) return false;
        const uintptr_t msg = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t)>(kMsgAlloc)(factory, 8);
        if (!msg) return false;
        *reinterpret_cast<uint32_t*>(msg) = static_cast<uint32_t>(kMessageVt);
        *reinterpret_cast<uint16_t*>(msg + 4) = static_cast<uint16_t>(id);
        reinterpret_cast<int(__cdecl*)(uintptr_t)>(kMsgPost)(msg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
bool SetByName(uintptr_t fn, const char* name, T v) {
    const char* n = name;
    __try {
        return reinterpret_cast<int(__cdecl*)(const char**, T)>(fn)(&n, v) >= 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int32_t ActiveWormIndex() {
    const char* n = "ActiveWormIndex";
    int32_t v = -1;
    __try {
        reinterpret_cast<void(__cdecl*)(const char**, int32_t*)>(kGetIntByName)(&n, &v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return v;
}

void DamageContrib(melange::wormsign::Hasher& h, uint32_t, void*) {
    uint8_t b[sw::kDamageHashBytes];
    h.Bytes(b, sw::DamageHashBytes(b, sizeof b));
}

bool EngineBackend::Damage(int slot, uint16_t health, uint16_t amount, bool show) {
    if (!g_damageOk || amount == 0 || amount >= health) return false;
    const uintptr_t c = ContainerOf(slot);
    if (!c || Rd<uint16_t>(c + 0x11e) != health) return false;
    const uint32_t serial = melange::sim::MatchSerial();
    if (serial != g_damageIdSerial) {
        g_damageIdSerial = serial;
        g_graphicId = melange::bus::IdOf("GSS.CreateDamageGraphic");
        g_damagedId = melange::bus::IdOf("Worm.Damaged");
    }
    const uint16_t after = static_cast<uint16_t>(health - amount);
    if (!Poke(c + 0x11e, &after, 2)) return false;
    bool shown = false;
    if (show && g_graphicOk && g_graphicId != melange::bus::kInvalidId) {
        float pos[3] = {0, 0, 0};
        melange::gamestate::detail::Copy(c + 0x38, pos, 12);
        const float offset = ActiveWormIndex() == slot ? 0.f : kOtherWormGraphicOffset;
        shown = SetByName<int32_t>(kSetIntByName, "DamageGraphic.Amount", amount) &&
                SetByName<float>(kSetFloatByName, "DamageGraphic.Offset", offset) &&
                SetByName<const float*>(kSetVecByName, "DamageGraphic.Position", pos) && PostPlain(g_graphicId);
    }
    SetByName<int32_t>(kSetUintByName, "DamagedWorm.Id", slot);
    SetByName<int32_t>(kSetUintByName, "DamageTypeTaken", kPoisonDamageType);
    const bool bars = PostPlain(g_damagedId);  // the EnergyBarManager recomputes the team bars on it
    LOG_INFO("[worms] slot %d: scripted damage %u (health %u -> %u), number %s, bars %s, tick %u", slot, amount, health,
             after, shown ? "shown" : show ? "FAILED" : "off", bars ? "refreshed" : "FAILED", melange::sim::Tick());
    return true;
}

// ---------------------------------------------------------------- input block
// Resolved once per match from the message registry (names the engine did not register stay unresolved).
constexpr const char* kAlwaysBlocked[] = {
    "Input.MoveForwardPressed", "Input.MoveBackwardPressed", "Input.JumpPressed", "Input.JumpBackPressed",
    "Input.MoveY",
    "Input.Jetpack.ForwardPressed", "Input.Jetpack.BackPressed", "Input.Jetpack.LeftPressed", "Input.Jetpack.RightPressed",
    "Joypad.Input.MoveForwardPressed", "Joypad.Input.MoveBackwardPressed", "Joypad.Input.JumpPressed",
};
constexpr const char* kFireBlocked[] = {"Input.FirePressed", "Input.FireUtilPressed", "Joypad.Input.FirePressed",
                                        "Joypad.Input.Fire.SecondPressed"};
// Weapons whose fire moves the worm (kNames at 0x90c920: 35, 36, 37, 55).
constexpr const char* kMovementWeapons[] = {"kUtilityNinjaRope", "kUtilityParachute", "kUtilityJetpack", "kMysteryTeleport"};
// What sim.anchorInput reports for each of kAlwaysBlocked (0.18): the walk, jump and backflip presses and their Joypad
// twins (build #1077 has no Joypad backflip). The rest are swallowed without an event.
constexpr sw::AnchorInput kAlwaysInput[] = {
    sw::AnchorInput::Forward, sw::AnchorInput::Back, sw::AnchorInput::Jump, sw::AnchorInput::Backflip,
    sw::AnchorInput::None,
    sw::AnchorInput::None, sw::AnchorInput::None, sw::AnchorInput::None, sw::AnchorInput::None,
    sw::AnchorInput::Forward, sw::AnchorInput::Back, sw::AnchorInput::Jump,
};
constexpr size_t kAlwaysN = sizeof kAlwaysBlocked / sizeof kAlwaysBlocked[0];
static_assert(sizeof kAlwaysInput / sizeof kAlwaysInput[0] == kAlwaysN, "one sim.anchorInput entry per blocked input");
constexpr size_t kFireN = sizeof kFireBlocked / sizeof kFireBlocked[0];
melange::bus::MsgId g_always[kAlwaysN], g_fire[kFireN];
bool g_movementWeapon[kWeaponNameCount];

void ResolveIds() {
    const uint32_t serial = melange::sim::MatchSerial();
    if (serial == g_idsSerial) return;
    g_idsSerial = serial;
    for (size_t i = 0; i < kAlwaysN; ++i) g_always[i] = melange::bus::IdOf(kAlwaysBlocked[i]);
    for (size_t i = 0; i < kFireN; ++i) g_fire[i] = melange::bus::IdOf(kFireBlocked[i]);
    memset(g_movementWeapon, 0, sizeof g_movementWeapon);
    char list[160] = "";
    int found = 0;
    for (int i = 1; i < kWeaponNameCount; ++i) {
        char name[48] = "";
        melange::gamestate::detail::ReadCString(Rd<uintptr_t>(kWeaponNames + 4 * i), name, sizeof name);
        for (const char* m : kMovementWeapons) {
            if (strcmp(name, m) != 0) continue;
            g_movementWeapon[i] = true;
            ++found;
            const size_t len = strlen(list);
            snprintf(list + len, sizeof list - len, "%s%s=%d", len ? " " : "", name, i);
        }
    }
    // The movement utilities an anchored worm cannot fire. The teleport is the crate-only kMysteryTeleport (55): no
    // scheme stocks it, a worm gets it from a utility crate.
    if (found == static_cast<int>(sizeof kMovementWeapons / sizeof kMovementWeapons[0]))
        LOG_INFO("[worms] anchored worms cannot fire: %s", list);
    else
        LOG_WARN("[worms] only %d of the movement utilities resolved (%s): the others stay usable when anchored", found, list);
}

// `input`: what sim.anchorInput reports for a blocked id (None for the jetpack, MoveY and the fire inputs).
bool Blocked(uint16_t id, int slot, sw::AnchorInput* input) {
    *input = sw::AnchorInput::None;
    if (id == melange::bus::kInvalidId) return false;
    for (size_t i = 0; i < kAlwaysN; ++i)
        if (g_always[i] == id) return *input = kAlwaysInput[i], true;
    for (melange::bus::MsgId b : g_fire) {
        if (b != id) continue;
        sw::WormInfo w;
        return g_backend.Read(slot, &w) && w.weapon >= 1 && w.weapon < kWeaponNameCount && g_movementWeapon[w.weapon];
    }
    return false;
}

// ---------------------------------------------------------------- move scales
// The scaled values for one worm's Update: Begin writes them, End puts the originals back where they still hold
// what Begin wrote.
struct MoveSwap {
    uintptr_t walkAt = 0;
    float walkWas = 0, walkSet = 0;
    bool jump = false;
    float jumpWas[kJumpSpeedN] = {}, jumpSet[kJumpSpeedN] = {};

    void Begin(uintptr_t e, int slot) {
        uint16_t walk, jmp;
        if (!g_moveOk || !sw::MoveScaleOf(slot, &walk, &jmp)) return;
        if (walk != sw::kMoveMax) {
            const uintptr_t desc = Rd<uintptr_t>(e + kWalkSpeedRef);
            const uintptr_t val = desc ? Rd<uintptr_t>(desc + 4) : 0;
            if (val && melange::gamestate::detail::Copy(val + 0x1c, &walkWas, 4)) {
                walkSet = walkWas * (static_cast<float>(walk) / 1000.0f);
                if (Poke(val + 0x1c, &walkSet, 4)) walkAt = val + 0x1c;
            }
        }
        if (jmp != sw::kMoveMax && melange::gamestate::detail::Copy(kJumpSpeeds, jumpWas, sizeof jumpWas)) {
            const float k = sw::JumpSpeedFactor(jmp);
            for (int i = 0; i < kJumpSpeedN; ++i) jumpSet[i] = jumpWas[i] * k;
            jump = Poke(kJumpSpeeds, jumpSet, sizeof jumpSet);
        }
    }
    static bool Same(float a, float b) { return memcmp(&a, &b, 4) == 0; }
    void End() {
        bool kept = false;
        if (walkAt) {
            if (Same(Rd<float>(walkAt), walkSet)) Poke(walkAt, &walkWas, 4);
            else kept = true;
        }
        if (jump) {
            for (int i = 0; i < kJumpSpeedN; ++i) {
                const uintptr_t at = kJumpSpeeds + 4 * i;
                if (Same(Rd<float>(at), jumpSet[i])) Poke(at, &jumpWas[i], 4);
                else kept = true;
            }
        }
        if (kept && !g_moveWarned) {
            g_moveWarned = true;
            LOG_WARN("[worms] the engine rewrote a walk or jump speed inside a scaled worm's Update; kept its value");
        }
    }
};

// ---------------------------------------------------------------- hooks
int SlotOfEntity(uintptr_t e) {
    const uint8_t s = Rd<uint8_t>(e + kEntitySlot);
    return s < sw::Slots() && Rd<uint8_t>(e + 0x45) ? s : -1;
}

int __stdcall HkUpdate(uintptr_t e, uint32_t t) {
    const int slot = SlotOfEntity(e);
    const bool anchored = slot >= 0 && sw::Anchored(slot);
    if (anchored) sw::Repin(slot);
    MoveSwap move;
    if (slot >= 0) move.Begin(e, slot);
    const int r = g_hUpdate.stdcall<int>(e, t);
    move.End();
    if (anchored) sw::Repin(slot);
    return r;
}

int __fastcall HkInput(uintptr_t e, void*, uintptr_t msg) {
    const int slot = SlotOfEntity(e);
    if (slot >= 0 && msg && sw::Pinned(slot)) {
        ResolveIds();
        const uint16_t id = Rd<uint16_t>(msg + 4);
        sw::AnchorInput input;
        if (Blocked(id, slot, &input)) {
            // A walk, jump or backflip press becomes sim.anchorInput at the next tick hook (0.18).
            const bool queued = input != sw::AnchorInput::None && sw::QueueAnchorInput(slot, input);
            if (g_logInputs)
                LOG_INFO("[worms] slot %d: input %s swallowed (anchored), tick %u%s%s", slot, melange::bus::NameOf(id),
                         melange::sim::Tick(), queued ? ", sim.anchorInput " : "",
                         queued ? sw::AnchorInputName(input) : "");
            return 1;
        }
        if (g_logInputs) {
            for (melange::bus::MsgId f : g_fire)
                if (f == id) LOG_INFO("[worms] slot %d: input %s reached the input hook, tick %u", slot, melange::bus::NameOf(id), melange::sim::Tick());
        }
    }
    return g_hInput.thiscall<int>(e, msg);
}

void __fastcall HkChangeState(uintptr_t e, void*, uintptr_t container, int state) {
    const int slot = SlotOfEntity(e);
    if (slot >= 0 && sw::Pinned(slot) && (state == sw::kBallistic || state == sw::kSliding)) {
        if (g_logInputs) LOG_INFO("[worms] slot %d: state %d refused (anchored)", slot, state);
        return;
    }
    g_hChangeState.thiscall<void>(e, container, state);
}

void __fastcall HkTimeToDie(uintptr_t e, void*) {
    g_hTimeToDie.thiscall<void>(e);
    const int slot = SlotOfEntity(e);
    sw::KillOpts o;
    if (slot < 0 || !sw::KillDue(slot, &o)) return;
    const int32_t ms = static_cast<int32_t>(o.throes * melange::wormsign::kTickMs);
    Poke(e + 0x128, &ms, 4);
    LOG_INFO("[worms] slot %d: scripted death, throes %d ms, explode %d, grave %d, tick %u", slot, ms, o.explode ? 1 : 0,
             o.grave ? 1 : 0, melange::sim::Tick());
}

void __fastcall HkDeathExplosion(uintptr_t e, void*, uintptr_t container) {
    const int slot = SlotOfEntity(e);
    sw::KillOpts o;
    if (slot >= 0 && sw::KillDying(slot, &o) && !o.explode) return;
    g_hDeathExpl.thiscall<void>(e, container);
}

void __fastcall HkGravestone(uintptr_t e, void*, uintptr_t container) {
    const int slot = SlotOfEntity(e);
    sw::KillOpts o;
    if (slot >= 0 && sw::KillDying(slot, &o) && !o.grave) return;
    g_hGrave.thiscall<void>(e, container);
}

void Enable(SafetyHookInline& h, bool on, const char* what) {
    if (!h || h.enabled() == on) return;
    const bool ok = on ? h.enable().has_value() : h.disable().has_value();
    if (!ok) LOG_ERROR("[worms] %s the %s hook failed", on ? "enabling" : "disabling", what);
}

void SetHooks(bool on) {
    if (g_hooksOn == on) return;
    g_hooksOn = on;
    Enable(g_hUpdate, on, "worm Update");
    Enable(g_hInput, on, "worm input");
    Enable(g_hChangeState, on, "ChangeState");
}

// A fire press posted (bus Post observer, main thread, before the engine handles it): for the pinned active worm it is
// queued as sim.anchorInput "fire" unless it is a movement utility's (the input hook swallows that one).
melange::bus::SubId g_fireSubs[kFireN] = {};
void OnFirePost(const melange::bus::MessageView& m, void*) {
    if (!g_hooksOn || !melange::sim::InMatch()) return;
    const uintptr_t e = Rd<uintptr_t>(kActiveWormEntity);
    const int slot = e ? SlotOfEntity(e) : -1;
    if (slot < 0 || !sw::Pinned(slot)) return;
    ResolveIds();
    sw::AnchorInput none;
    if (Blocked(m.id, slot, &none)) return;
    const bool queued = sw::QueueAnchorInput(slot, sw::AnchorInput::Fire);
    if (g_logInputs)
        LOG_INFO("[worms] slot %d: %s posted (anchored, passed on), tick %u%s", slot, m.name, melange::sim::Tick(),
                 queued ? ", sim.anchorInput fire" : "");
}

// After the engine's Update: re-pin, then raise the anchor inputs the input hook queued since the last tick.
void TickHook(uint32_t, void*) {
    sw::RepinAll();
    sw::DispatchAnchorInputs();
}

void SetKillHooks(bool on) {
    if (g_killHooksOn == on) return;
    g_killHooksOn = on;
    Enable(g_hTimeToDie, on, "TimeToDie");
    Enable(g_hDeathExpl, on, "death explosion");
    Enable(g_hGrave, on, "gravestone");
}

// After the engine's Update: a killed worm that has unspawned raises sim.wormKilled. The hooks stay on for the rest
// of the match once used.
void KillTick(uint32_t, void*) { sw::PollKills(); }

void KillContrib(melange::wormsign::Hasher& h, uint32_t, void*) {
    uint8_t b[sw::kKillHashBytes];
    h.Bytes(b, sw::KillHashBytes(b, sizeof b));
}

void OnContext(bool created, melange::lua50::State*, void*) {
    if (created) {
        sw::ResetMatch();
        g_idsSerial = 0;
        SetHooks(true);
        return;
    }
    if (sw::AnchoredCount()) LOG_INFO("[worms] match VM closed: %d anchor(s) dropped", sw::AnchoredCount());
    if (sw::AnyMoveScaled()) LOG_INFO("[worms] match VM closed: move scales reset");
    sw::ResetMatch();
    SetHooks(false);
    SetKillHooks(false);
    if (g_tickHook) melange::sim::RemoveTickHook(g_tickHook);
    if (g_killTick) melange::sim::RemoveTickHook(g_killTick);
    g_tickHook = g_killTick = 0;
}

// The sim tick hook (RepinAll after the script service's Update) exists only in a match that anchored a worm, so a
// match without one keeps the sim bridge's hooks as they were. Anchors come from sim scripts, so the bridge's Update
// hook is already on when the first one is set.
void OnAnchor(int slot, bool on, bool released, void*) {
    if (on) {
        float p[3] = {0, 0, 0};
        sw::PinOf(slot, p);
        LOG_INFO("[worms] slot %d anchored at (%.1f, %.1f, %.1f), tick %u", slot, p[0], p[1], p[2], melange::sim::Tick());
        if (!g_tickHook) g_tickHook = melange::sim::AddTickHook(&TickHook, nullptr, 10);
    } else if (released) {
        LOG_INFO("[worms] slot %d: pin released (dying or drowning), tick %u", slot, melange::sim::Tick());
    } else {
        LOG_INFO("[worms] slot %d: anchor cleared, tick %u", slot, melange::sim::Tick());
    }
}

void Contrib(melange::wormsign::Hasher& h, uint32_t, void*) {
    uint8_t b[sw::kHashBytes];
    h.Bytes(b, sw::HashBytes(b, sizeof b));
}

void MoveContrib(melange::wormsign::Hasher& h, uint32_t, void*) {
    uint8_t b[sw::kMoveHashBytes];
    h.Bytes(b, sw::MoveHashBytes(b, sizeof b));
    const uint8_t live = g_moveOk ? 1 : 0;
    h.Bytes(&live, 1);
}

bool Check() {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] {
        using melange::mem::Expect;
        ok = melange::gamestate::Available() &&
             // WXWormLogicEntity::Update: push ebp; mov ebp,esp; and esp,-0x40; push -1; push handler
             Expect(kWormUpdate, {0x55, 0x8b, 0xec, 0x83, 0xe4, 0xc0, 0x6a, 0xff, 0x68, 0xde, 0x6d, 0x7d, 0x00}) &&
             // mov esi,[ebp+8] (this, stdcall); movzx ecx, byte [esi+0x30] (the worm index)
             Expect(0x5b1d93, {0x8b, 0x75, 0x08, 0x0f, 0xb6, 0x4e, 0x30}) &&
             // the input handler's prologue
             Expect(kWormInput, {0x6a, 0xff, 0x68, 0x48, 0x72, 0x7d, 0x00, 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00}) &&
             // ChangeState: prologue; mov esi,ecx (this); mov ecx,[edi+0xf0]; cmp 7; cmp 8; then
             // mov eax,[edi+0xec]; mov ebp,[esp+0x24] (the new state); test al,0x10; jz; cmp ebp,2; je; cmp ebp,3
             Expect(kChangeState, {0x64, 0xa1, 0x00, 0x00, 0x00, 0x00, 0x6a, 0xff, 0x68, 0xd8, 0x96, 0x7c, 0x00}) &&
             Expect(0x5aa80d, {0x8b, 0xf1, 0x8b, 0x8f, 0xf0, 0x00, 0x00, 0x00, 0x83, 0xf9, 0x07}) &&
             Expect(0x5aa827, {0x8b, 0x87, 0xec, 0x00, 0x00, 0x00, 0x8b, 0x6c, 0x24, 0x24, 0xa8, 0x10, 0x74, 0x12,
                               0x83, 0xfd, 0x02}) &&
             // DirtBall's nail: the worm index from the entity's +0x30, then the container's +0xec
             Expect(0x5ce37b, {0x8a, 0x46, 0x30, 0x8d, 0x4c, 0x24, 0x14, 0x0f, 0xb6, 0xd0, 0x51, 0x52, 0xe8}) &&
             Expect(0x5ce38c, {0x8b, 0x88, 0xec, 0x00, 0x00, 0x00});
        // The kill path (optional: without it worm:kill answers "unavailable"): the TimeToDie, death explosion and
        // gravestone prologues; the throes tick's calls of both (push edi; mov byte [edi+0x124],0; call / push edi;
        // mov ecx,esi; call); TimeToDie's timer store (mov dword [esi+0x128], 3000); message alloc, IntMessage, Post.
        g_killOk = ok && Expect(kTimeToDie, {0x6a, 0xff, 0x68, 0xf3, 0x69, 0x7d, 0x00, 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00}) &&
                   Expect(kDeathExplosion, {0x6a, 0xff, 0x68, 0x8b, 0xf3, 0x7c, 0x00, 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00}) &&
                   Expect(kGravestone, {0x6a, 0xff, 0x68, 0x2b, 0x6b, 0x7d, 0x00, 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00}) &&
                   Expect(0x5aa0ae, {0x57, 0xc6, 0x87, 0x24, 0x01, 0x00, 0x00, 0x00, 0xe8}) &&
                   Expect(0x5aa0bb, {0x57, 0x8b, 0xce, 0xe8}) &&
                   Expect(0x5adcbb, {0xc7, 0x86, 0x28, 0x01, 0x00, 0x00, 0xb8, 0x0b, 0x00, 0x00}) &&
                   Expect(kMsgAlloc, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x10}) &&
                   Expect(kIntMsgInit, {0x55, 0x8b, 0xec, 0x51, 0x89, 0x4d, 0xfc}) &&
                   // Post: the EventBus module installs first and detours it (jmp rel32), so accept that too.
                   (*reinterpret_cast<const unsigned char*>(kMsgPost) == 0xe9 ||
                    Expect(kMsgPost, {0x55, 0x8b, 0xec, 0x51, 0x51}));
        // The move-scale route (optional: without it worm:moveScale answers "unavailable"): Worm.Walk.Speed bound at
        // +0xd4 (lea edx,[esi+0xd4]; mov [esp+0xc], "Worm.Walk.Speed"), read in the Ambulatory step (mov edx,[esi+0xd4])
        // through the getter (mov ecx,[ecx+4]; fld [ecx+0x1c]; ret); DetectJump's loads of the seven launch speeds
        // (fld [0x95fb7c..0x95fb94]); the init's store of the jump vy; the Update state switch calling Ambulatory and
        // DetectJump.
        g_moveOk = ok && Expect(0x5a99f0, {0x8d, 0x96, 0xd4, 0x00, 0x00, 0x00}) &&
                   Expect(0x5a99fc, {0xc7, 0x44, 0x24, 0x0c, 0xd0, 0xf4, 0x85, 0x00}) &&
                   Expect(0x85f4d0, {'W', 'o', 'r', 'm', '.', 'W', 'a', 'l', 'k', '.', 'S', 'p', 'e', 'e', 'd', 0}) &&
                   Expect(0x5b0f91, {0x8b, 0x96, 0xd4, 0x00, 0x00, 0x00}) &&
                   Expect(0x69db80, {0x8b, 0x49, 0x04, 0xd9, 0x41, 0x1c, 0xc3}) &&
                   Expect(0x5af24e, {0xd9, 0x05, 0x7c, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5af1a7, {0xd9, 0x05, 0x80, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5af1bc, {0xd9, 0x05, 0x84, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5af2c2, {0xd9, 0x05, 0x88, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5af2d5, {0xd9, 0x05, 0x8c, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5af306, {0xd9, 0x05, 0x90, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5af324, {0xd9, 0x05, 0x94, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5a5eb6, {0xd9, 0x1d, 0x94, 0xfb, 0x95, 0x00}) &&
                   Expect(0x5b1f92, {0xe8, 0x09, 0xee, 0xff, 0xff}) && Expect(0x5b1f9f, {0xe8, 0xfc, 0xcf, 0xff, 0xff});
        char name[64];
        bool payload = false;
        ok = ok && melange::gamestate::detail::Rtti(kWormVt, name, sizeof name, &payload) &&
             strcmp(name, "WormDataContainer") == 0;
        if (!ok) LOG_WARN("[worms] layout differs from build #1077: wum.sim.worm and the anchor are off");
        // Scripted damage (optional: without it worm:damage answers "unavailable"). ApplyDamage's health compare
        // (movzx eax, word [ebp+0x11e] at its subtract-or-die branch) and its plain Message build (mov dword [esi],
        // 0x81aa14; mov word [esi+4], ax), RTTI "Message" on that vtable, the message alloc and Post. The floating
        // number also needs the four by-name data setters (one shared prologue; the vector one's cmp eax, 3) and
        // ApplyDamage's 17.0f offset for a worm that is not the active one.
        char msgName[64];
        bool msgPayload = false;
        g_damageOk = ok && Expect(0x5abf09, {0x0f, 0xb7, 0x85, 0x1e, 0x01, 0x00, 0x00}) &&
                     Expect(0x5abe1a, {0xc7, 0x06, 0x14, 0xaa, 0x81, 0x00, 0x66, 0x89, 0x46, 0x04}) &&
                     Expect(kMsgAlloc, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x10}) &&
                     (*reinterpret_cast<const unsigned char*>(kMsgPost) == 0xe9 ||
                      Expect(kMsgPost, {0x55, 0x8b, 0xec, 0x51, 0x51})) &&
                     melange::gamestate::detail::Rtti(kMessageVt, msgName, sizeof msgName, &msgPayload) &&
                     strcmp(msgName, "Message") == 0;
        auto setter = [](uintptr_t a) {
            return Expect(a, {0x6a, 0xff, 0x68, 0x38, 0x93, 0x7c, 0x00, 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00});
        };
        g_graphicOk = g_damageOk && setter(kSetIntByName) && setter(kSetUintByName) && setter(kSetFloatByName) &&
                      setter(kSetVecByName) && Expect(0x50bcaa, {0x83, 0xf8, 0x03}) &&
                      Expect(0x5abd99, {0xd9, 0x05, 0x50, 0x95, 0x82, 0x00}) &&  // fld dword [0x829550]
                      Rd<uint32_t>(0x829550) == 0x41880000u;
        if (ok && !g_damageOk) LOG_WARN("[worms] the damage path differs from build #1077: worm:damage answers \"unavailable\"");
        else if (g_damageOk && !g_graphicOk) LOG_WARN("[worms] the damage-number data differ from build #1077: worm:damage shows no number");
        g_moveOk = g_moveOk && ok;
    });
    return ok;
}

class WormAnchor final : public melange::Module {
public:
    const char* Name() const override { return "WormAnchor"; }
    const char* Description() const override { return "wum.sim.worm: worm state for sim scripts, and the anchor"; }
    bool RequiresKnownBuild() const override { return true; }
    int Order() const override { return 54; }  // after SimBridge (52) and SimTweak (53)
    bool Install() override {
        g_logInputs = Bool("LogInputs", false);
        if (!Check()) return false;
        if (!melange::lua50::Check() || !melange::lua50::Track()) {
            LOG_WARN("[worms] match VM tracking unavailable: WormAnchor stays inert");
            return true;
        }
        using F = safetyhook::InlineHook::Flags;
        g_hUpdate = safetyhook::create_inline(kWormUpdate, &HkUpdate, F::StartDisabled);
        g_hInput = safetyhook::create_inline(kWormInput, &HkInput, F::StartDisabled);
        g_hChangeState = safetyhook::create_inline(kChangeState, &HkChangeState, F::StartDisabled);
        if (g_killOk) {
            g_hTimeToDie = safetyhook::create_inline(kTimeToDie, &HkTimeToDie, F::StartDisabled);
            g_hDeathExpl = safetyhook::create_inline(kDeathExplosion, &HkDeathExplosion, F::StartDisabled);
            g_hGrave = safetyhook::create_inline(kGravestone, &HkGravestone, F::StartDisabled);
            if (!g_hTimeToDie || !g_hDeathExpl || !g_hGrave) {
                LOG_WARN("[worms] the kill hooks could not be created: worm:kill answers \"unavailable\"");
                g_hTimeToDie = {};
                g_hDeathExpl = {};
                g_hGrave = {};
            }
        } else {
            LOG_WARN("[worms] the death path differs from build #1077: worm:kill answers \"unavailable\"");
        }
        if (!g_hUpdate || !g_hInput || !g_hChangeState) {
            LOG_ERROR("[worms] creating the worm hooks failed: WormAnchor stays inert");
            g_hUpdate = {};
            g_hInput = {};
            g_hChangeState = {};
            return true;
        }
        sw::SetBackend(&g_backend);
        sw::SetAnchorObserver(&OnAnchor, nullptr);
        if (!sw::AddSimFunctions()) LOG_WARN("[worms] could not add every wum.sim worm function");
        g_context = melange::lua50::OnContext(&OnContext, nullptr);
        g_contrib = melange::wormsign::AddContributor("melange.wormanchor", &Contrib, nullptr);
        g_killContrib = melange::wormsign::AddContributor("melange.wormkill", &KillContrib, nullptr);
        for (size_t i = 0; i < kFireN; ++i)
            g_fireSubs[i] = melange::bus::SubscribeName(kFireBlocked[i], melange::bus::Path::Post, &OnFirePost);
        g_damageContrib = melange::wormsign::AddContributor("melange.wormdamage", &DamageContrib, nullptr);
        g_moveContrib = melange::wormsign::AddContributor("melange.wormmove", &MoveContrib, nullptr);
        g_installed = true;
        if (!g_moveOk) LOG_WARN("[worms] the walk or jump code differs from build #1077: worm:moveScale answers \"unavailable\"");
        LOG_INFO("[worms] installed: wum.sim.worm/worms/land, anchor hooks armed per match, kill %s, damage %s, move scale %s",
                 g_hTimeToDie ? "ready" : "unavailable",
                 g_graphicOk ? "ready" : g_damageOk ? "ready (no damage number)" : "unavailable",
                 g_moveOk ? "ready" : "unavailable");
        return true;
    }
    void Uninstall() override {
        g_installed = false;
        SetHooks(false);
        SetKillHooks(false);
        sw::SetBackend(nullptr);
        if (g_killContrib) melange::wormsign::RemoveContributor(g_killContrib);
        if (g_damageContrib) melange::wormsign::RemoveContributor(g_damageContrib);
        if (g_moveContrib) melange::wormsign::RemoveContributor(g_moveContrib);
        if (g_killTick) melange::sim::RemoveTickHook(g_killTick);
        g_killContrib = g_killTick = g_damageContrib = g_moveContrib = 0;
        g_hTimeToDie = {};
        g_hDeathExpl = {};
        g_hGrave = {};
        sw::SetAnchorObserver(nullptr, nullptr);
        if (g_context) melange::lua50::RemoveOnContext(g_context);
        if (g_tickHook) melange::sim::RemoveTickHook(g_tickHook);
        for (melange::bus::SubId& s : g_fireSubs) {
            if (s) melange::bus::Unsubscribe(s);
            s = 0;
        }
        if (g_contrib) melange::wormsign::RemoveContributor(g_contrib);
        g_context = g_tickHook = g_contrib = 0;
        g_hUpdate = {};
        g_hInput = {};
        g_hChangeState = {};
    }
};
}  // namespace

MELANGE_MODULE(WormAnchor);
