#pragma once
#include <cstdint>
// Read-only game state: worms, teams, match values, entities and the game's data variables (build #1077).
namespace melange::gamestate {
bool Available();                     // the #1077 prologue checks passed (vtables, addresses)
struct Vec3 { float x, y, z; };       // world units, +Y up

struct Worm {
    uint8_t slot, team, posInTeam;
    bool active;
    bool alive;                       // active and not dead
    uint16_t health;
    uint8_t physicsState;
    int16_t weapon;                   // -1 if none
    Vec3 pos;
    Vec3 vel;                         // the engine's value: world units per millisecond of game time (x1000 = per s)
    float yaw;                        // facing angle, radians about +Y, unwrapped; facing = (sin, 0, cos)
    char name[32];
    float aim;                        // aim pitch, radians (container +0xd0; 0.16)
    char voice[33];                   // speech bank (the worm's SfxBankName, +0xb4), e.g. "voclassi"; "" if unreadable (0.17)
};
struct Team {
    uint8_t slot, colour, alliance, roundsWon;
    bool active, ai, local;
    int32_t score;
    char name[32];
    char voice[33];                   // speech bank (SfxBankName, container +0x20), e.g. "voclassi"; "" if unreadable (0.17)
};
// 0.21: fields added to a worm and a team. They are not in Worm and Team, whose layout (and the arrays of them in Snapshot)
// stays Melange 0.20's.
struct WormMore {
    uint32_t poisonRate;              // container +0x10c PoisonRate: > 0 while the worm is poisoned
};
struct TeamMore {
    char owner[33];                   // the player key that plays the team ("ST:..."; container +0x18); "" if none
    bool crateSpy;                    // container +0x73 IsCrateSpyActive: this team's Crate Spy shows crate contents
};
struct Match {
    bool inMatch, online;
    int32_t currentTeam, activeWorm;  // -1 = none; currentTeam is 4..7 in a turn of teams 5..8 (0.21)
    int32_t turnMs, turnMsLeft, roundMs, roundMsLeft;
    float windSpeed, windDir, waterLevel;
    uint32_t turnsStarted;            // counted from GameLogic.Turn.Started
    bool suddenDeath;                 // latched from Comment.SuddenDeath (stdvs StartSuddenDeath) or GameLogic.ActivateSuddenDeath
    char theme[32];
    bool haveLand;                    // landMin/landMax were read
    Vec3 landMin, landMax;            // Land.MinBounds / Land.MaxBounds: the landscape's bounding box
};
constexpr uint32_t kSnapshotVersion = 21;
constexpr int kMaxTeams = 8;          // team slots a snapshot can list (0.21)
struct Snapshot {
    // Melange 0.20's layout, byte for byte (tests/gamestate_v020_reader.cpp): code built for it sees teams 1..4.
    uint64_t frame; uint32_t matchSerial;
    Match match;
    Team teams[4]; uint8_t teamCount;   // the teams in slots 0..3
    Worm worms[32]; uint8_t wormCount;  // only slots with a valid container; slots 0..Slots()-1 (32 since Melange 0.20)
    // Since 0.21, appended. To list every team use TeamTotal() and TeamAt(i).
    alignas(8) uint32_t version = kSnapshotVersion;
    Team moreTeams[kMaxTeams - 4]; uint8_t moreTeamCount;   // the teams in slots 4..7; only a match with more than 4 has any
    TeamMore teamMore[kMaxTeams];     // teamMore[i] belongs to TeamAt(i)
    WormMore wormMore[32];            // wormMore[i] belongs to worms[i]

    int TeamTotal() const { return teamCount + moreTeamCount; }
    const Team& TeamAt(int i) const { return i < teamCount ? teams[i] : moreTeams[i - teamCount]; }   // i < TeamTotal()
    Team& TeamAt(int i) { return i < teamCount ? teams[i] : moreTeams[i - teamCount]; }
};
// The worm slots this match uses: 16, or 32 when the agreed rules say teams.slots 32 (Melange 0.20; teams::w32::Slots()).
int Slots();
bool Read(Snapshot* out);             // main thread; fault-guarded; false when !Available(); one read per frame
bool Latest(Snapshot* out);           // any thread: a copy of the last snapshot taken (at most StateHz)
void Want(uint32_t hz);               // ask for periodic snapshots (max over callers, 0..10); main thread;
                                      // a request lasts 1-2 s, so renew it at least once a second

enum class EntityKind : uint8_t { Worm, Projectile, Crate, Barrel, Other };
struct Entity {
    uint32_t handle;                  // index | serial << 12
    uintptr_t object, vtable;
    EntityKind kind;
    bool hasPos; Vec3 pos, vel;
    char type[48];                    // RTTI class name or "vtbl:0x..."
    char label[32];                   // weapon name for projectiles, worm name, ...
    // 0.21: payloads (Projectile) only; pos/vel above keep their 0.20 meaning (the stored +0x28/+0x34). The motion
    // model the engine's own GetPosition (vtable slot 9) uses, and its terms in engine units: p0 world units, v0 units
    // per ms, a units per ms^2, t0 the sim time in ms they hold from. livePos/liveVel (units, units per ms) are the
    // values at the sim time of the read: Parabolic p0 + v0 dt + a dt^2 / 2; Linear p0 + v0 dt; Raw the stored ones.
    enum class Motion : uint8_t { None, Raw, Parabolic, Linear } motion;
    Vec3 p0, v0, a;
    uint32_t t0;
    Vec3 livePos, liveVel;
    int32_t contents;                 // crates: the content id (the 0x90c920 name table), -1 unknown or not a crate
};
int Entities(Entity* out, int max);   // main thread; in a match only; returns the total
uint32_t SimTimeMs();                 // the sim clock (TaskManager +0x38), ms; 0 outside a match

enum class VarType : uint8_t { Int, Uint, Float, Vector, String, Container, StringTable, Color, Undefined };
struct Var { char name[64]; VarType type; char value[96]; };  // value formatted as JSON text
int Vars(Var* out, int max, const char* prefix = nullptr);    // main thread; not re-entrant
bool Var1(const char* name, Var* out);                        // one named value; main thread

// Read-only raw view for the inspector: fault-guarded copy of up to 4096 bytes. False on fault.
bool Peek(uintptr_t addr, void* out, uint32_t n);

// The game's own land collision along the segment a->b: the straight sweep its camera ray cast uses, over the landscape's
// voxel frames and the heightmap surround (not water, worms or objects). Main thread. The engine's query globals are
// saved and restored around the call, so the simulation never sees it. Miss outside a match.
enum class LandRayResult : uint8_t { Hit, Miss, Unavailable, Budget, Invalid };
struct LandHit {
    float t;                          // 0..1 along a->b
    Vec3 normal;                      // unit; the land's outward surface normal at the hit
    uint16_t frame;                   // the land frame hit (the engine's index into its frame list), 0xffff: the heightmap
    uint16_t aux;                     // the sweep's second word about the hit (what the engine keeps beside the frame)
};
constexpr int kLandRaysPerFrame = 256;       // all callers together; more in one frame: Budget
constexpr float kLandRayMaxLength = 4096.f;  // a longer segment is searched over its first 4096 units only
LandRayResult LandRay(const Vec3& a, const Vec3& b, LandHit* out);  // Invalid: a non-finite coordinate
// The same sweep for deterministic sim-side callers (the spawn solver, inside the match VM's Initialise and its sim
// ticks): no frame budget (the caller counts its own) and no in-match test. It reads only the land frames and the
// heightmap and puts the engine's query globals back, so the simulation never sees it (docs/teams-re.md Q7). Main thread.
LandRayResult LandRaySim(const Vec3& a, const Vec3& b, LandHit* out);
// The engine's parabola sweep for client readers (Melange 0.21): the first land contact of p + v t + a t^2 / 2 for t in
// [0, maxMs], with the same land as LandRay (voxel frames with their craters, the heightmap; never worms or objects).
// Units are the engine's: p world units, v units per ms, a units per ms^2. The query globals, the broadphase mask and
// the raycast budget counter are saved and put back around every call, so the simulation never sees it (WumBot EVAL
// "Round 6"). Main thread, in a match, at most kSweepsPerFrame calls a frame for all callers together.
struct SweepHit {
    bool hit;                         // false: no land within maxMs
    float t;                          // ms after the start
    Vec3 p;                           // the contact point
    int16_t frame;                    // the land frame hit, -1: the heightmap
    bool startInside;                 // the start point was already inside land (then t is about 0)
};
constexpr int kSweepsPerFrame = 512;
constexpr int kSweepMaxMs = 10000;   // the stock AI's own cap (0x4aca20)
LandRayResult Sweep(const Vec3& p, const Vec3& v, const Vec3& a, int maxMs, SweepHit* out);  // Hit or Miss on success
// Entities without the in-match test, for the same callers (the mines and drums exist inside Initialise). Main thread.
int EntitiesSim(Entity* out, int max);
}
