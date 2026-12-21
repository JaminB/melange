#pragma once
#include <cstdint>

#include "melange/gamestate.h"

// World reads for a client brain (Melange 0.21, Mentat C6): the allow-lists and the honesty gate that decide what a
// client mod may learn, the worm movement-state names, the entity kinds, and the engine reads behind wum.game.ammo,
// wum.game.entities and the new worm fields. Every read here is read-only: nothing writes game memory, posts a message
// or draws from the sim RNG (0x96d034). wum_game_reads.cpp is the Lua face.
//
// Honesty (DESIGN 3.5, owner Round 2 "God: human-possible only"): no read returns what a human at that seat could not
// see. Crate contents only while the reading team's Crate Spy is active; never a mine's fuse or dud state; never the
// inventory of a team outside the reading team's alliance. Those reads do not exist in this API.
namespace melange::gamestate::reads {

// ---------------------------------------------------------------- pure logic (reads_logic.cpp, selftested)

// wum.game.var(name): the data values a client may read. The list is closed; VarAllowed is exact (case-sensitive).
bool VarAllowed(const char* name);
int VarAllowList(const char* const** out);   // the names, for docs and the selftest
// The fall-damage values (DESIGN C6): Worm.FallDamageRatio, the only data value in the fall model (hands-nav.md 3).
int ExtraVarAllowList(const char* const** out);

// The reading team ("viewer"): a team this machine plays. Until core-aiteam adds roster ownership (player()), that is
// a team whose container says IsLocal (+0x75). `want` < 0 picks the default: the current turn's team when this machine
// plays it, else the only local team. Returns the team slot, or -1 with *why = "no-viewer" (no default) or
// "not-local" / "no-team" (the given slot).
// While one of this machine's teams plays, only its alliance can be the viewer, so in a hot seat a script cannot name
// the opponent as the reading team ("not-your-turn"). A stock CPU team is never a viewer.
// Call MarkLocalTeams on the snapshot first: online the engine's IsLocal is 0 for every team.
int ResolveViewer(const Snapshot& s, int want, const char** why);
// Online: team.local = its owner key is one of this machine's player keys (as CurrentPlayer 0x706432 matches it, without
// case).
void ApplyOwners(Snapshot* s, const char* const* localKeys, int n);
// wum.game.weapon(name): weapon and utility containers only. The engine's lookup finds ANY container (the team
// inventories, the scheme), so without this the read would break the honesty rule.
bool WeaponNameAllowed(const char* name);
// An engine id a team's inventory holds: weapons 1..29 and utilities 34..47. The rest of the 0x90c920 table is range
// markers, bomblets (30, 31), crate effects (kMystery*) and ids past the inventory, which the engine asserts on.
bool PanelItem(int id);
// The sweep window of a shell on p + v t + a t^2 / 2 (ms): the time it takes to fall to the sea, rounded up, 1..cap; cap
// when it never does or starts below. A payload sweeps the land only up to its next other event, for a shell the sea
// plane (0x576580), and the sweep's step length depends on that window: a longer one samples finer and can report a
// corner the shell flies through. So this is what gives the game's own answer.
constexpr float kSeaPlaneOffset = -5.f;  // the shells' sea plane, from Water.Level (measured: a shell's leg ends at -5.001)
int SeaWindowMs(const Vec3& p, const Vec3& v, const Vec3& a, float waterLevel, int cap);
// May `viewer` read `team`'s private state (its inventory)? Only the same team or one in its alliance (AlliedGroup
// +0x6c). *why = "not-allied" or "no-team" when not.
bool MayRead(const Snapshot& s, int viewer, int team, const char** why);
// Crate contents are visible to `viewer` only while its own Crate Spy is active (IsCrateSpyActive +0x73).
bool CrateSpyOn(const Snapshot& s, int viewer);

// Entity kinds a client can ask for. Worms are not entities here (wum.game.worms has them).
enum class Kind : uint8_t { None, Mine, Barrel, Crate, Sentry, Projectile, Walker, Flyer };
constexpr int kKindCount = 8;
const char* KindName(Kind k);                 // "mine", ...; nullptr for None
Kind KindFromName(const char* name);          // None for an unknown name
Kind KindOf(const Entity& e);                 // by class (RTTI) and, for payloads, the weapon label

// The worm's movement state. The engine's physics state (container +0xf0, kWPS_*) does not tell a jump from a backflip
// or a fall, nor which utility moves the worm, so the tracker keeps, per slot, how the worm went ballistic.
enum class Move : uint8_t {
    Unknown, Walking, Jumping, Backflipping, Falling, Sliding, Vaulting, Roping, Jetpacking, Parachuting, Override,
    Passive, Dying, Drowning
};
const char* MoveName(Move m);
// The utility the active worm is using now (an entity of its class exists), or None.
enum class Utility : uint8_t { None, Rope, Jetpack, Parachute };
Utility UtilityOfType(const char* rttiType);  // NinjaRopeUtilityLogicEntity, JetpackUtilityLogicEntity, ParachuteLogicEntity
class MoveTracker {
public:
    // One observation of a slot (every frame while someone reads worms): physics state, velocity (units/ms), facing
    // yaw, and the utility (only ever non-None for the active worm). Returns the state name to report.
    Move Update(int slot, uint32_t physicsState, const Vec3& vel, float yaw, Utility u);
    Move Last(int slot) const;
    void Reset();
private:
    struct Slot {
        uint32_t prev = 0xffffffffu;
        Move ballistic = Move::Falling;  // what the current ballistic phase started as
        Move last = Move::Unknown;
    };
    Slot slots_[32];
};

// ---------------------------------------------------------------- engine reads (reads.cpp)

// ApplyOwners with the session's local players; leaves an offline snapshot as it is. Main thread.
void MarkLocalTeams(Snapshot* s);

struct AmmoEntry {
    const char* name;      // resource name, "kWeaponBazooka" (clones: their own name, with the base's count)
    int32_t id;            // engine id (clones: their virtual id)
    int32_t count;         // -1 unlimited, 0 none or not yet available (a weapon delay)
};
constexpr int kMaxAmmoEntries = 0x45 + 8;
// The inventory of `team` as `viewer` sees it, through the game's own total 0x50d640 (worm, team and alliance stores,
// delays and enable bytes, exactly what the weapon panel shows). Refused unless MayRead. Returns the entry count, or -1
// with *why: "not-allied", "no-team", "no-worm", "unavailable".
int Ammo(const Snapshot& s, int viewer, int team, AmmoEntry* out, int max, const char** why);

// Per worm: the movement state, anchored (wum.sim worm:anchor), the move scales (permille 100..1000) and poison.
struct WormExtra {
    Move move;
    uint32_t physicsState;
    bool anchored;
    uint16_t walkScale, jumpScale;
};
// Call once per frame with the frame's snapshot (worms() does); keeps the move tracker current.
void ObserveWorms(const Snapshot& s);
WormExtra ExtraOf(int slot);

// The movement utility the active worm has out (wum.game.utility): what its player sees of it. Addresses:
// docs/re/hands-rope.md, hands-flight.md.
struct UtilityState {
    Utility kind = Utility::None;
    int worm = -1;
    bool active = false;   // it carries the worm now: hanging, flying, or the canopy is open
    // rope
    enum class Hook : uint8_t { Idle, Flying, Land, Object } hook = Hook::Idle;
    int shots = -1;        // -1 unlimited
    int bends = 0;
    Vec3 anchor{};         // attached: the point it hangs from, and the length to it
    float length = 0, angle = 0, spin = 0;   // angle from straight down (rad), and its change per tick
    // jetpack
    int fuel = 0;          // the number over the worm
};
bool ReadUtility(const Snapshot& s, UtilityState* out);   // false: none
// The jetpack's number on screen for a Jetpack.Fuel value (0x5626e0).
constexpr int FuelShown(int fuel) { return fuel <= 0 ? 0 : (2 * fuel + 500) / 1000; }

// A sentry gun's position (+0x20, from its Update 0x56de80 [I]); false if unreadable.
bool SentryPos(uintptr_t object, Vec3* out);
// wum.game.var: an allowed name's value. false: not readable now (outside a match, or the store has no such value).
struct VarValue {
    bool isVec;
    double num;
    Vec3 vec;
};
bool ReadVar(const char* name, VarValue* out);   // the caller checks VarAllowed first

// wum.game.weapon(name):get(field): the live container field, read only (wum.sim.weapon's reader, src/xom/xom_schema.inc
// field names). Returns nullptr on success, else the reason ("unknown weapon", "unknown field", "unsupported").
struct FieldValue {
    enum class Type : uint8_t { Number, Bool, String } type;
    double num;
    bool b;
    const char* str;      // valid until the next call
};
bool WeaponExists(const char* name);
const char* WeaponField(const char* weapon, const char* field, FieldValue* out);

// The content name of a crate (the 0x90c920 table), nullptr when the id is out of range.
const char* ContentName(int32_t id);
}  // namespace melange::gamestate::reads
