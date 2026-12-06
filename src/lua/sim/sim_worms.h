#pragma once
#include <cstddef>
#include <cstdint>

#include "lua/engine50.h"
#include "teams/w32/w32.h"

// wum.sim.worm(slot), wum.sim.worms() and wum.sim.land() for sim scripts, and the worm anchor behind worm:anchor().
// Everything that touches the game goes through Backend, so the offline self-test drives this file against a fake;
// the WormAnchor module (src/gameplay/worm_anchor.cpp) supplies the engine one and the hooks that call Repin.
//
// Determinism: every value read here is simulation state (the worm data containers), and the anchor set is only
// changed by sim-script calls, which every machine makes at the same tick. Nothing here depends on the camera, the
// frame rate or the local player.
namespace melange::simworms {
// Every per-slot array here holds 32 slots (Melange 0.20); the slots a match uses are Slots(): 16, or 32 when the
// frozen rules say teams.slots 32 (teams::w32). Every slot check and every hash producer walks Slots(), so a 16-slot
// match keeps Melange 0.19's exact bytes.
constexpr int kMaxSlots = teams::w32::kMaxSlots;
inline int Slots() { return teams::w32::Slots(); }

// The engine's worm physics states (WXWormLogicEntity, container +0xf0; names from the kWPS_ table at 0x90d374).
enum State : uint32_t {
    kAmbulatory = 0, kDetectJump = 1, kBallistic = 2, kSliding = 3, kVaulting = 4, kOverride = 5, kPassive = 6,
    kDeathThroes = 7, kDrownFloat = 8
};
// WormDataContainer +0xec flag bits the engine's own "nailed" worms carry (No More Nails): 0x10 refuses the
// Ballistic/Sliding transitions and the explosion impulse, 0x20 makes the movement input a no-op.
constexpr uint32_t kNailFlags = 0x30;

struct WormInfo {
    bool active;
    uint32_t state;       // State
    uint32_t flags;       // container +0xec
    uint16_t health;
    uint8_t team, posInTeam;
    int32_t weapon;       // selected weapon index (kNames at 0x90c920), or -1
    float pos[3], vel[3]; // feet position, velocity (world units per ms)
    float yaw;
    float pitch;          // aim pitch, radians (container +0xd0; the angle an aimed weapon fires at)
    char name[32];
};

class Backend {
public:
    virtual ~Backend() = default;
    virtual bool Read(int slot, WormInfo* out) = 0;      // false: no container in that slot
    // Writes the container's position and velocity, and ORs `setFlags` into / ANDs `~clearFlags` from +0xec.
    virtual bool Write(int slot, const float pos[3], const float vel[3], uint32_t setFlags, uint32_t clearFlags) = 0;
    virtual bool Land(float out[6]) = 0;                 // Land.MinBounds then Land.MaxBounds
    // Posts the engine's Worm.KillNow for the slot (0.16): the worm goes straight into its death throes.
    virtual bool Kill(int slot) { (void)slot; return false; }
    // Scripted damage (0.18): lowers the container's health from `health` (the value the caller read) by `amount`
    // (clamped by the caller below the health, so the worm never dies of it), refreshes the team energy bars and,
    // with `show`, queues the engine's floating damage number. False when the container is gone or no longer holds
    // `health`.
    virtual bool Damage(int slot, uint16_t health, uint16_t amount, bool show) {
        (void)slot, (void)health, (void)amount, (void)show;
        return false;
    }
    // Told every new move scale (0.18); false refuses it with "unavailable". The engine side applies the scales
    // itself, around the worm's own Update (MoveScaleOf).
    virtual bool SetMove(int slot, uint16_t walk, uint16_t jump) { (void)slot, (void)walk, (void)jump; return false; }
};
void SetBackend(Backend* b);  // nullptr: every call answers "unavailable"
Backend* GetBackend();
// Called after an anchor is set or cleared (on) and when a pin is released (on = false, released = true).
using AnchorFn = void (*)(int slot, bool on, bool released, void* user);
void SetAnchorObserver(AnchorFn fn, void* user);

// The anchor set of this match. Anchor() captures the pin from the worm's current position.
bool Anchor(int slot, bool on, const char** why);        // why: "no worm", "unavailable", "dead"
bool Anchored(int slot);
bool Pinned(int slot);                                   // anchored and still being pinned (alive, not drowning)
bool PinOf(int slot, float out[3]);
// Re-pins one anchored worm: writes the pin and a zero velocity and re-asserts the nail flags, unless the worm is
// dying or drowning (states 7 and 8), in which case the pin is released for the rest of the match so the engine can
// sink it. The engine hooks call this before and after the worm's own Update, and the sim tick hook calls RepinAll.
void Repin(int slot);
void RepinAll();
void ResetMatch();                                       // forgets every anchor, queued input, kill and move scale (match VM closed)
int AnchoredCount();

// ---------------------------------------------------------------- anchor inputs (0.18)
// sim.anchorInput(slot, input, tick): a walk, jump or backflip press the anchor swallowed for a pinned worm, or a fire
// press of a pinned worm that the anchor let through (Fire: the worm attacks; it is not swallowed). The engine reaches
// WormAnchor's input hook only for the active worm, on every machine at the same tick (the replicated input stream), so
// the hook queues the press here and the anchor's sim tick hook raises the event after the engine's Update. `tick` is
// the sim tick the press reached the hook at (the [worms] log line's tick); the handler runs at the next tick hook.
enum class AnchorInput : uint8_t { None = 0, Jump = 1, Backflip = 2, Forward = 3, Back = 4, Fire = 5 };
const char* AnchorInputName(AnchorInput in);             // "jump", "backflip", "forward", "back", "fire"; nullptr for None
// Queues the press at the current sim tick. false: None, the slot is not pinned, or the queue is full (kAnchorInputCap
// presses between two tick hooks; the rest are dropped).
bool QueueAnchorInput(int slot, AnchorInput in);
// The tick hook: raises the queued presses in queue order and empties the queue; returns how many were raised.
int DispatchAnchorInputs();
constexpr int kAnchorInputCap = 16;
uint32_t AnchorInputCount();                             // presses queued this match

// The anchor set as raw bytes for a Wormsign contributor (anchored/pinned flags and the pins); returns the count. Once
// this match has queued an anchor input, the input queue follows (pending count, inputs queued this match, and an
// FNV-1a fold of every queued slot, input and tick); before that the bytes are those of Melange 0.17. One record per
// slot of Slots(); 0 when `cap` cannot hold the longest form for Slots(). The k*HashBytes constants size a buffer for
// 32 slots; the *HashLen functions give the bytes for a slot count.
size_t HashBytes(uint8_t* out, size_t cap);
constexpr size_t AnchorHashLen(int slots) { return static_cast<size_t>(slots) * (2 + 12); }
constexpr size_t HashLen(int slots) { return AnchorHashLen(slots) + 2 + 4 + 4; }
constexpr size_t kAnchorHashBytes = AnchorHashLen(kMaxSlots);
constexpr size_t kHashBytes = HashLen(kMaxSlots);

bool Alive(const WormInfo& w);                           // active, health > 0, not DeathThroes/DrownFloat

// ---------------------------------------------------------------- scripted kills (0.16)
// worm:kill{explode, grave, throes}: the engine's own death (Worm.KillNow) with per-kill options the engine hooks read.
struct KillOpts {
    bool explode = true;     // the small death explosion (damage, FX and an Explosion message) at the end of the throes
    bool grave = true;       // the gravestone
    uint32_t throes = 150;   // death-throes length in ticks (1..500; the engine's own is 150 = 3 s)
};
// Up to 10 s: the throes keep the body (and a wormCopy head) drawn while a client cinematic plays over it.
constexpr uint32_t kMaxThroes = 500;
// A posted kill the engine has not confirmed (TimeToDie) after this many ticks is dropped.
constexpr uint32_t kKillConfirmTicks = 25;
// Records the options and posts the kill. why: "no worm", "dead", "drowning", "in hit", "unavailable".
bool Kill(int slot, const KillOpts& o, const char** why);
// A kill this match made for the slot that has not finished yet (posted or dying), with its options.
bool KillPending(int slot, KillOpts* out);
// The engine's TimeToDie for the slot (WormAnchor's hook): confirms a posted kill (stage dying) and gives its options.
bool KillDue(int slot, KillOpts* out);
// A confirmed kill in its throes: the death explosion and gravestone hooks read its options.
bool KillDying(int slot, KillOpts* out);
bool AnyKillPending();
// Sim tick hook: a dying worm that has left the match (inactive or gone) raises sim.wormKilled(slot, tick) once; a
// posted kill that the engine never confirmed is dropped. Returns the number of kills still pending.
int PollKills();
using KillFn = void (*)(int slot, bool posted, void* user);  // posted: the kill was posted; false: it completed
void SetKillObserver(KillFn fn, void* user);
size_t KillHashBytes(uint8_t* out, size_t cap);  // Slots() x 10 bytes
constexpr size_t KillHashLen(int slots) { return static_cast<size_t>(slots) * 10; }
constexpr size_t kKillHashBytes = KillHashLen(kMaxSlots);

// ---------------------------------------------------------------- scripted damage (0.18)
// worm:damage(points[, {show = true}]): `points` is cut to health - 1, so the worm is left on 1 health at worst and
// never dies of it. Returns the new health. why: "no worm", "unavailable", "in hit", "drowning", "dying", "dead".
// The ledger (per slot: health taken, calls, the tick and size of the last one) is sim state, set only by sim-script
// calls, hashed as "melange.wormdamage" and cleared with the match.
constexpr uint32_t kMaxDamagePoints = 1u << 24;
bool Damage(int slot, uint32_t points, bool show, uint16_t* newHealth, const char** why);
struct DamageLedger {
    uint32_t points = 0;     // health taken by scripts this match (after the clamp)
    uint32_t calls = 0;      // calls that took health
    uint32_t lastTick = 0;   // sim tick of the last such call
    uint16_t last = 0;       // health the last such call took
};
DamageLedger DamageOf(int slot);
size_t DamageHashBytes(uint8_t* out, size_t cap);  // Slots() x 14 bytes
constexpr size_t DamageHashLen(int slots) { return static_cast<size_t>(slots) * 14; }
constexpr size_t kDamageHashBytes = DamageHashLen(kMaxSlots);

// ---------------------------------------------------------------- move scales (0.18)
// worm:moveScale(walk, jump): per-worm multipliers of the walk speed and of the jump (the height and the length of
// jumps and flips), held in permille so every machine keeps the same integers. 1000 is vanilla; 100..1000 is allowed.
constexpr uint16_t kMoveMin = 100, kMoveMax = 1000;
// A scale given as a number (0.1 to 1) in permille, rounded to the nearest; 0 when outside 0.1..1 or not a number.
uint16_t MovePermille(float v);
// Sets the slot's scales (permille, each kMoveMin..kMoveMax). why: "no worm", "unavailable", "bad scale".
bool SetMoveScale(int slot, uint16_t walk, uint16_t jump, const char** why);
// The slot's scales (1000, 1000 when never set); true when either differs from 1000.
bool MoveScaleOf(int slot, uint16_t* walk, uint16_t* jump);
bool AnyMoveScaled();
// The launch-speed factor for a jump scale: sqrt(jump / 1000), so a ballistic jump's height and length both scale by
// jump/1000 (height v^2/2g, length 2 vx vy / g).
float JumpSpeedFactor(uint16_t jump);
// Per slot walk then jump (little-endian u16): the Wormsign contributor "melange.wormmove".
size_t MoveHashBytes(uint8_t* out, size_t cap);  // Slots() x 4 bytes
constexpr size_t MoveHashLen(int slots) { return static_cast<size_t>(slots) * 4; }
constexpr size_t kMoveHashBytes = MoveHashLen(kMaxSlots);


// The wum.sim functions (Lua 5.0 trampolines; upvalue 1 = the mod index, unused).
int __cdecl LWorm(lua50::State* L);
int __cdecl LWorms(lua50::State* L);
int __cdecl LLand(lua50::State* L);
int __cdecl LSlots(lua50::State* L);                     // wum.sim.slots() -> 16 or 32 (Melange 0.20)
// The aim direction for a pitch and yaw: (sin yaw cos pitch, sin pitch, cos yaw cos pitch).
void AimDir(float pitch, float yaw, float out[3]);
bool AddSimFunctions();                                  // registers the four with the sim bridge; install time
}  // namespace melange::simworms
