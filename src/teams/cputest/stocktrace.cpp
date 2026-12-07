// The stock AI intent tracer ([CpuTest] StockTrace=1, test only). See stocktrace.h for the hooks and the rules, and
// docs/developer-guide.md "Stock AI trace" for the lines. RE: the Ghidra decompile of #1077 (AITurnEntity.cpp,
// AITurnAction.cpp, AIPathAction.cpp, AIPlan.cpp), recorded in the trace-stock results.
#include "teams/cputest/stocktrace.h"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

#include <safetyhook.hpp>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "lua/engine50.h"
#include "melange/bus.h"
#include "melange/wormsign.h"

namespace melange::teams::cputest {
namespace {

// ---- WormsMayhem.exe #1077
constexpr uintptr_t kRng = 0x96d034;              // the sim LCG state (Wormsign hashes it)
constexpr uintptr_t kThinkWorm = 0x90ea60;        // the thinking worm (FUN_004a4920)
constexpr uintptr_t kThinkTeam = 0x90ea6c;        // its team
constexpr uintptr_t kTargets = 0x959854;          // CAIPlanTarget::c_plstTargets: vector<Target*>* {begin, end, cap}
constexpr uintptr_t kLocked = 0x90df1c;           // the weapon the turn is locked to (0x43 = none)
constexpr uintptr_t kShotsLeft = 0x9560bc;        // shots left of the locked weapon
constexpr uintptr_t kWormSelect = 0x9560c0;       // worm select mode (ChooseWorm)
constexpr uintptr_t kPlacement = 0x9560c2;        // worm placement mode
constexpr uintptr_t kAiTest = 0x959ac0;           // == 2 under /AITEST (set at 0x4dac84)
constexpr uintptr_t kWeaponNames = 0x90c920;      // const char*[0x45], kWeaponBazooka = 1 ...
constexpr int kWeaponNameCount = 0x45;
constexpr uintptr_t kWormAccessor = 0x50bdf0;     // cdecl Worm.Data accessor (slot) -> WormDataContainer* (+0xf4 weapon)

constexpr uintptr_t kHookThinkStart = 0x4b2ff0;  // FUN_004b2fe0: esi = AIService, [esp+8] worm, [esp+0xc] team
constexpr uintptr_t kHookThinkDone = 0x4b3f03;   // AIService::Update, after "Thinking process has finished"
constexpr uintptr_t kHookPlan = 0x49ad9d;        // FUN_0049a7d0: ebp = the plan about to be actioned
constexpr uintptr_t kHookNoPlan = 0x499ad0;      // FUN_00499ad0 entry: no possible plan
constexpr uintptr_t kHookApply = 0x4b5f82;       // FUN_004b5de0: esi = the front action, before ApplyAction

// Class names by vtable (melange-private re/out/vtables.tsv, slot 0 of every AIAction* and CAIPlan* class).
struct Vt {
    uintptr_t vt;
    const char* name;
};
constexpr Vt kClasses[] = {
    {0x820e0c, "AIActionSetWeapon"}, {0x8211ec, "AIActionPath"}, {0x8217d4, "AIActionDelay"}, {0x8217ec, "AIActionRethink"},
    {0x821804, "AIActionStrikeOnTargetDelay"}, {0x82181c, "AIActionSetCamera"}, {0x821834, "AIActionStrafeTowards"},
    {0x82184c, "AIActionWormSelect"}, {0x821864, "AIActionSendSomeInput"}, {0x82187c, "AIActionSendFireWeaponDirect"},
    {0x821894, "AIActionWaitForSuperAirstrikeReady"}, {0x8218ac, "CAIPlan"}, {0x821990, "CAIPlanSeed"}, {0x8219b8, "CAIPlanSkipTurn"},
    {0x8219e0, "AIActionFireWeapon"}, {0x8219f8, "AIActionSetLaunchVelocity"}, {0x821a10, "AIActionSetStrikeDirection"},
    {0x821a28, "AIActionSetStrikeTarget"}, {0x821a40, "AIActionSetWormOrientation"}, {0x821a58, "AIActionDetonateWhenGoingAwayFrom"},
    {0x821a70, "AIActionMoveForwardTillInMeleeRange"}, {0x821a88, "CAIPlanDefense"}, {0x821ab0, "CAIPlanMove"},
    {0x821ff8, "CAIPlanAttack"}, {0x822064, "CAIPlanAttackWithMoveAndRetreat"}, {0x823628, "CAIPlanAttackProjectile"},
    {0x823658, "CAIPlanAttackDirect"}, {0x823684, "CAIPlanAttackStrike"}, {0x8236b0, "CAIPlanAttackCloseRange"},
    {0x8236dc, "CAIPlanAttackAnimal"}, {0x823708, "CAIPlanAttackProjectileActionable"}, {0x82373c, "CAIPlanAttackBazooka"},
    {0x823770, "CAIPlanAttackGasCanister"}, {0x8237a4, "CAIPlanAttackGrenade"}, {0x8237d8, "CAIPlanAttackClusterGrenade"},
    {0x82380c, "CAIPlanAttackBananaBomb"}, {0x823840, "CAIPlanAttackHolyHandGrenade"}, {0x823874, "CAIPlanAttackPoisonArrow"},
    {0x8238a8, "CAIPlanAttackTargettedProjectileActionable"}, {0x8238dc, "CAIPlanAttackHomingMissile"},
    {0x823910, "CAIPlanAttackDirectActionable"}, {0x823944, "CAIPlanAttackShotgun"}, {0x823978, "CAIPlanAttackSniperRifle"},
    {0x8239ac, "CAIPlanAttackStrikeActionable"}, {0x8239dc, "CAIPlanAttackAirstrike"}, {0x823a0c, "CAIPlanAttackConcreteDonkey"},
    {0x823a3c, "CAIPlanAttackSuperAirstrike"}, {0x823a6c, "CAIPlanAttackFatkins"}, {0x823a9c, "CAIPlanAttackMeleeActionable"},
    {0x823acc, "CAIPlanAttackBaseballBat"}, {0x823afc, "CAIPlanAttackProd"}, {0x823b2c, "CAIPlanAttackFirePunch"},
    {0x823b5c, "CAIPlanAttackCloseRangeExplosiveActionable"}, {0x823b8c, "CAIPlanAttackDynamite"}, {0x823bbc, "CAIPlanAttackLandmine"},
    {0x823bec, "CAIPlanAttackCheapDynamite"}, {0x823c1c, "CAIPlanAttackCheapDynamiteGrenade"},
    {0x823c4c, "CAIPlanAttackCheapDynamiteClusterGrenade"}, {0x823c7c, "CAIPlanAttackCheapDynamiteBananaBomb"},
    {0x823cac, "CAIPlanAttackAnimalActionable"}, {0x823cdc, "CAIPlanAttackSheep"}, {0x823d0c, "CAIPlanAttackOldWoman"},
    {0x823d3c, "CAIPlanAttackScouser"}, {0x823d6c, "CAIPlanAttackSuperSheep"}, {0x823d9c, "CAIPlanAttackStarburst"},
    {0x823dcc, "CAIPlanAttackSpecial"}, {0x823df8, "CAIPlanAttackFlood"}, {0x823e24, "CAIPlanAttackWithMoveAndRetreatNonTargetted"},
    {0x824b68, "CAIPlanCollectSomething"}, {0x824b90, "CAIPlanDoRandomSmallMove"}, {0x824bb8, "CAIPlanMoveCloserToSomething"},
    {0x824c58, "CAIPlanMoveActionable"}, {0x824d04, "CAIPlanCollectCrate"}, {0x824d34, "CAIPlanDoRandomSmallMoveActionable"},
    {0x824d64, "CAIPlanMoveCloserToSomethingActionable"}, {0x824fb8, "CAIPlanMoveCloserToTarget"}, {0x826244, "AIActionSetAimAngle"},
    {0x826294, "AIActionSetWeaponFuse"},
};

// AITurnAction::m_eType (+8) -> the game's own name table at 0x90ec98 (FUN_004b5270).
constexpr const char* kActionTypes[] = {"Invalid", "SetWeapon", "SetAimAngle", "SetFireWeapon", "SetWeaponFuse", "SetMove", "Delay",
                                        "Rethink", "SetLaunchVelocity", "BulletDelay", "SetStrikeDirection", "SetWormOrientation",
                                        "SetStrikeTarget", "StrikeOnTargetDelay", "WeaponFiredDelay", "SetCamera", "StrafeTowards",
                                        "DetonateWhenGoingAwayFrom", "WormSelect", "SendSomeInput", "Animation", "SendFireWeaponDirect",
                                        "MoveForwardTillInMeleeRange", "WaitForSuperAirstrikeReady"};
// AIActionPath node kinds (FUN_0048ef40).
constexpr const char* kNodeKinds[] = {"walk-rethink", "walk-skip", "walk-keep", "jump", "backflip", "jump-up", "jump-up-noat",
                                      "jetpack", "parachute-start", "parachute", "rope", "super-sheep", "delay"};
// CAIPlanCollectCrate: the crate's type (+0x20, FUN_004a78a0).
constexpr const char* kCrateTypes[] = {"weapon", "health", "utility", "target", "mystery", "custom"};

bool g_on = false;
bool g_aiTest = false;
safetyhook::MidHook g_hooks[5];

// The current think and plan (main thread only).
struct Cur {
    int worm = -1, team = -1;
    int planTargetWorm = -1;   // the actioned plan's target worm (-1 none)
    int planWeapon = -1;       // the actioned plan's weapon (attack plans)
    int setWeapon = -1;        // the last AIActionSetWeapon of this turn
    uint32_t turn = 0;         // the turn the above belong to
    uint32_t seq = 0;          // action index within the turn
} g_cur;

bus::MsgId g_turnId = bus::kInvalidId;
uint32_t g_turnBase = 0, g_prevTurns = 0;   // Turn.Started posts: before this match, and one frame ago
uint32_t g_matches = 0;                     // match VMs seen since start-up
void* g_vm = nullptr;

template <class T>
T Rd(uintptr_t a) {
    T v{};
    mem::SafeRead(a, &v, sizeof v);
    return v;
}

const char* ClassOf(uintptr_t obj) {
    const uintptr_t vt = Rd<uintptr_t>(obj);
    for (const Vt& c : kClasses)
        if (c.vt == vt) return c.name;
    return nullptr;
}

std::string Hex(uintptr_t v) {
    char b[16];
    snprintf(b, sizeof b, "vt:%08x", static_cast<unsigned>(v));
    return b;
}

// "x,y,z" with 6 significant digits (positions are hundreds of units, launch velocities ~0.6 units/ms).
std::string Vec(uintptr_t a) {
    float v[3] = {};
    mem::SafeRead(a, v, sizeof v);
    char b[96];
    snprintf(b, sizeof b, "%.6g,%.6g,%.6g", v[0], v[1], v[2]);
    return b;
}

std::string Flt(float f) {
    char b[32];
    snprintf(b, sizeof b, "%.6g", std::isfinite(f) ? f : 0.0f);
    return b;
}

std::string WeaponName(int id) {
    if (id < 0 || id >= kWeaponNameCount) return "none";
    const uintptr_t p = Rd<uintptr_t>(kWeaponNames + 4 * static_cast<uintptr_t>(id));
    char s[48] = {};
    if (!p || !mem::SafeRead(p, s, sizeof s - 1)) return "?";
    s[sizeof s - 1] = 0;
    for (char* c = s; *c; ++c)
        if (*c == ' ') *c = '_';
    return s[0] ? s : "?";
}

std::string Weapon(int id) { return std::to_string(id) + " wname=" + WeaponName(id); }

uint32_t TurnPosts() { return g_turnId == bus::kInvalidId ? 0 : bus::CountOf(g_turnId, bus::Path::Post); }

// A new match VM rebases the turn count on the posts seen one frame earlier, as gamestate's turnsStarted does
// (src/game/state/gamestate.cpp TrackMatch), so t equals wum.game.turn().index. Not the Wormsign session: it begins
// after the first turn's think started. Runs every frame and before every hook's line: the first think can start in
// the very frame the VM appears.
void TrackMatch() {
    if (g_turnId == bus::kInvalidId && bus::Installed() && bus::RegistryReady()) g_turnId = bus::IdOf("GameLogic.Turn.Started");
    void* vm = lua50::MatchState();
    if (vm == g_vm) return;
    g_vm = vm;
    if (!vm) return;
    g_turnBase = g_prevTurns;
    g_cur = Cur{};
    LOG_WARN("[aitrace] match %u: [CpuTest] StockTrace=1 (test only): the stock AI intent trace is on%s", ++g_matches,
             g_aiTest ? "; [CpuTest] AiTestLog=1: /AITEST is set (AIPlanLog.txt)" : "");
}

void OnFrame() {
    TrackMatch();
    g_prevTurns = TurnPosts();
}

// A new turn resets the per-turn state (the plan and weapon of the previous worm must not leak into this one).
uint32_t Sync() {
    TrackMatch();
    const uint32_t t = TurnPosts() - g_turnBase;
    if (t != g_cur.turn) {
        const int w = g_cur.worm, tm = g_cur.team;
        g_cur = Cur{};
        g_cur.turn = t;
        g_cur.worm = w;
        g_cur.team = tm;
    }
    return t;
}

// "[aitrace] <kind> t=<turn> simT=<ms> worm=<w> team=<t>"
std::string Head(const char* kind, uint32_t t) {
    char b[128];
    snprintf(b, sizeof b, "[aitrace] %s t=%u simT=%u worm=%d team=%d", kind, t, wormsign::LogicTimeMs(), g_cur.worm, g_cur.team);
    return b;
}

// ---- think start / done (the probe patch's simT and rng)
void ThinkStart(SafetyHookContext& c) {
    const uint32_t t = Sync();
    g_cur.worm = static_cast<int>(Rd<uint32_t>(c.esp + 8));
    g_cur.team = static_cast<int>(Rd<uint32_t>(c.esp + 0xc));
    LOG_INFO("%s rng=%08x", Head("think-start", t).c_str(), Rd<uint32_t>(kRng));
}

void ThinkDone(SafetyHookContext&) {
    const uint32_t t = Sync();
    LOG_INFO("%s rng=%08x tworm=%d tteam=%d", Head("think-done", t).c_str(), Rd<uint32_t>(kRng), Rd<int32_t>(kThinkWorm),
             Rd<int32_t>(kThinkTeam));
}

// ---- the chosen plan
int TargetWorm(int idx) {
    if (idx < 0) return -1;
    const uintptr_t vec = Rd<uintptr_t>(kTargets);
    if (!vec) return -1;
    const uintptr_t b = Rd<uintptr_t>(vec), e = Rd<uintptr_t>(vec + 4);
    if (b == 0 || e < b || static_cast<uintptr_t>(idx) >= (e - b) / 4) return -1;
    const uintptr_t tg = Rd<uintptr_t>(b + 4 * static_cast<uintptr_t>(idx));
    return tg ? Rd<int32_t>(tg + 4) : -1;   // the target's worm id (-1 for a target that is not a worm)
}

void Plan(SafetyHookContext& c) {
    const uint32_t t = Sync();
    const uintptr_t p = c.ebp;
    const char* cls = ClassOf(p);
    const std::string name = cls ? cls : Hex(Rd<uintptr_t>(p));
    std::string s = Head("plan", t) + " class=" + name + " score=" + Flt(Rd<float>(p + 4));
    const bool attack = cls && strncmp(cls, "CAIPlanAttack", 13) == 0;
    const bool move = cls && (strcmp(cls, "CAIPlanMoveActionable") == 0 || strcmp(cls, "CAIPlanCollectCrate") == 0 ||
                              strcmp(cls, "CAIPlanDoRandomSmallMoveActionable") == 0 ||
                              strcmp(cls, "CAIPlanMoveCloserToSomethingActionable") == 0 || strcmp(cls, "CAIPlanMoveCloserToTarget") == 0);
    if (attack) {
        // CAIPlanAttack (ctor FUN_00495010): +0xc target index, +0x10 weapon (0x43 = none), +0x14 target point,
        // +0x3c best-miss flag, +0x44 move first, +0x4c its destination (describe FUN_0049dd40)
        const int idx = Rd<int32_t>(p + 0xc), wep = Rd<int32_t>(p + 0x10);
        g_cur.planTargetWorm = TargetWorm(idx);
        g_cur.planWeapon = wep >= 0 && wep < kWeaponNameCount ? wep : -1;
        s += " family=attack wep=" + Weapon(wep) + " tgt=" + std::to_string(idx) + " tworm=" + std::to_string(g_cur.planTargetWorm) +
             " tpos=" + Vec(p + 0x14) + " bestmiss=" + std::to_string(Rd<uint8_t>(p + 0x3c) ? 1 : 0);
        if (Rd<int32_t>(p + 0x44) != 0) s += " movefirst=1 mpos=" + Vec(p + 0x4c);
    } else if (move) {
        // CAIPlanMoveActionable (describe FUN_004a74b0): +0x10 destination; CollectCrate +0x24 the crate (+0x20 type)
        // or 0 and +0x28; MoveCloserToTarget +0x24 the target index
        s += " family=move mpos=" + Vec(p + 0x10);
        if (strcmp(cls, "CAIPlanCollectCrate") == 0) {
            const uintptr_t crate = Rd<uintptr_t>(p + 0x24);
            const uint32_t ty = crate ? Rd<uint32_t>(crate + 0x20) : 0xffffffffu;
            s += std::string(" crate=") + (ty < std::size(kCrateTypes) ? kCrateTypes[ty] : (crate ? "?" : "none"));
        } else if (strcmp(cls, "CAIPlanMoveCloserToTarget") == 0) {
            const int idx = Rd<int32_t>(p + 0x24);
            g_cur.planTargetWorm = TargetWorm(idx);
            s += " tgt=" + std::to_string(idx) + " tworm=" + std::to_string(g_cur.planTargetWorm);
        }
    } else {
        s += cls && strcmp(cls, "CAIPlanSkipTurn") == 0 ? " family=skip" : " family=other";
    }
    LOG_INFO("%s", s.c_str());
}

// FUN_00499ad0: the think found no possible plan (the branches of its decompile).
void NoPlan(SafetyHookContext&) {
    const uint32_t t = Sync();
    const int locked = Rd<int32_t>(kLocked);
    const char* why = Rd<uint8_t>(kWormSelect)  ? "worm-select"
                      : locked != 0x43           ? (Rd<int32_t>(kShotsLeft) < 1 ? "locked-wait" : "locked-refire")
                      : Rd<uint8_t>(kPlacement) ? "placement"
                                                : "skip";
    LOG_INFO("%s class=none family=noplan why=%s locked=%d", Head("plan", t).c_str(), why, locked);
}

// ---- every applied action
std::string PathNodes(uintptr_t a) {
    const uintptr_t b = Rd<uintptr_t>(a + 0xc), e = Rd<uintptr_t>(a + 0x10);
    if (!b || e < b) return " nodes=0";
    const size_t n = (e - b) / 4;
    std::string s = " nodes=" + std::to_string(n) + " path=";
    for (size_t i = 0; i < n && i < 32; ++i) {
        const uintptr_t node = Rd<uintptr_t>(b + 4 * i);   // +0 kind, +4 position
        const uint32_t k = node ? Rd<uint32_t>(node) : 0xffffffffu;
        s += (i ? ";" : "") + std::string(k < std::size(kNodeKinds) ? kNodeKinds[k] : "?") + "@" + Vec(node + 4);
    }
    if (n > 32) s += ";...";
    return s;
}

int CurrentWeapon(int worm) {
    if (worm < 0 || worm >= 32) return -1;
    uintptr_t c = 0;
    __try {
        c = reinterpret_cast<uintptr_t(__cdecl*)(uint32_t)>(kWormAccessor)(static_cast<uint32_t>(worm));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        c = 0;
    }
    return c ? Rd<int32_t>(c + 0xf4) : -1;
}

// The weapon a fire uses: this turn's SetWeapon, else the plan's, else the worm's selected one.
std::string FireWeapon() {
    if (g_cur.setWeapon >= 0) return Weapon(g_cur.setWeapon) + " wsrc=set";
    if (g_cur.planWeapon >= 0) return Weapon(g_cur.planWeapon) + " wsrc=plan";
    return Weapon(CurrentWeapon(g_cur.worm)) + " wsrc=worm";
}

void Apply(SafetyHookContext& c) {
    const uint32_t t = Sync();
    const uintptr_t a = c.esi;
    const char* cls = ClassOf(a);
    const uint32_t type = Rd<uint32_t>(a + 8);
    std::string s = Head("act", t) + " n=" + std::to_string(g_cur.seq++) + " class=" +
                    (cls ? std::string(cls + 8) : Hex(Rd<uintptr_t>(a))) +   // "AIAction" dropped
                    " type=" + (type < std::size(kActionTypes) ? kActionTypes[type] : std::to_string(type));
    switch (type) {
        case 1: {   // SetWeapon: +0xc the weapon id (WormCommand 1)
            g_cur.setWeapon = Rd<int32_t>(a + 0xc);
            s += " wep=" + Weapon(g_cur.setWeapon);
            break;
        }
        case 2:   // SetAimAngle: +0x14 the target aim angle (radians; Update eases worm +0xd0 to it)
            s += " angle=" + Flt(Rd<float>(a + 0x14));
            break;
        case 3:   // FireWeapon: +0xc delay (ms, made absolute at apply), +0x10 where the worm should be, +0x1c check it
            s += " wep=" + FireWeapon() + " delay=" + std::to_string(Rd<int32_t>(a + 0xc)) + " at=" + Vec(a + 0x10) +
                 " check=" + std::to_string(Rd<uint8_t>(a + 0x1c) ? 1 : 0);
            break;
        case 4:   // SetWeaponFuse: +0x10 the fuse (rounded into worm +0xd4)
            s += " fuse=" + Flt(Rd<float>(a + 0x10));
            break;
        case 5:   // Path: +0xc..+0x10 the nodes {kind, position}
            s += PathNodes(a);
            break;
        case 6:   // Delay: +0x10 ms
            s += " ms=" + std::to_string(Rd<int32_t>(a + 0x10));
            break;
        case 8:   // SetLaunchVelocity: +0xc the vector written to AI.LaunchVelocity
            s += " vel=" + Vec(a + 0xc);
            break;
        case 10:   // SetStrikeDirection: +0xc (AIStrike.Direction / Airstrike.Direction)
            s += " dir=" + Vec(a + 0xc);
            break;
        case 11:   // SetWormOrientation: +0xc (WormCommand 5)
            s += " dir=" + Vec(a + 0xc);
            break;
        case 12:   // SetStrikeTarget: +0xc (AIStrike.TargetPoint, Airstrike.TargetPoint, Payload.Target)
            s += " pos=" + Vec(a + 0xc);
            break;
        case 15: {   // SetCamera: +0xc the camera name
            char nm[32] = {};
            const uintptr_t p = Rd<uintptr_t>(a + 0xc);
            if (p) mem::SafeRead(p, nm, sizeof nm - 1);
            nm[sizeof nm - 1] = 0;
            s += std::string(" camera=") + (nm[0] ? nm : "?");
            break;
        }
        case 16:   // StrafeTowards: +0xc the worm, +0x10 a float (WormCommand 7)
            s += " tworm=" + std::to_string(Rd<int32_t>(a + 0xc)) + " f=" + Flt(Rd<float>(a + 0x10));
            break;
        case 17:   // DetonateWhenGoingAwayFrom: +0xc the point
            s += " pos=" + Vec(a + 0xc);
            break;
        case 18:   // WormSelect: +0xc the worm to select
            s += " tworm=" + std::to_string(Rd<int32_t>(a + 0xc));
            break;
        case 21:   // SendFireWeaponDirect
            s += " wep=" + FireWeapon();
            break;
        case 22:   // MoveForwardTillInMeleeRange: +0x10 the point (WormCommand 2)
            s += " pos=" + Vec(a + 0x10);
            break;
        default:
            break;
    }
    if (g_cur.planTargetWorm >= 0) s += " ptworm=" + std::to_string(g_cur.planTargetWorm);
    LOG_INFO("%s", s.c_str());
}

struct Site {
    uintptr_t a;
    void (*fn)(SafetyHookContext&);
    const char* name;
    uint8_t n, b[8];
};
const Site kSites[] = {
    {kHookThinkStart, &ThinkStart, "think-start", 8, {0x88, 0x46, 0x29, 0xa2, 0xc6, 0x9a, 0x95, 0x00}},
    {kHookThinkDone, &ThinkDone, "think-done", 6, {0x8b, 0x0d, 0x4c, 0xd1, 0x96, 0x00}},
    {kHookPlan, &Plan, "plan", 6, {0x8b, 0x55, 0x00, 0x8b, 0x42, 0x14}},
    {kHookNoPlan, &NoPlan, "noplan", 6, {0x64, 0xa1, 0x00, 0x00, 0x00, 0x00}},
    {kHookApply, &Apply, "apply", 5, {0x8b, 0x06, 0x8b, 0x50, 0x10}},
};
static_assert(std::size(kSites) == std::size(g_hooks));

}  // namespace

bool StockTraceOn() { return g_on; }

void InstallStockTrace() {
    // test-only keys: read, never written to the ini (no EnsureKey)
    if (!config::GetBool("CpuTest", "StockTrace", false)) return;
    if (g_on) return;
    int ok = 0;
    for (size_t i = 0; i < std::size(kSites); ++i) {
        const Site& s = kSites[i];
        uint8_t now[8] = {};
        if (!mem::SafeRead(s.a, now, s.n) || std::memcmp(now, s.b, s.n) != 0) {
            LOG_ERROR("[aitrace] hook %s at %08x: unexpected bytes, not hooked", s.name, static_cast<unsigned>(s.a));
            continue;
        }
        auto h = safetyhook::MidHook::create(reinterpret_cast<void*>(s.a), s.fn);
        if (!h) {
            LOG_ERROR("[aitrace] hook %s at %08x failed", s.name, static_cast<unsigned>(s.a));
            continue;
        }
        g_hooks[i] = std::move(*h);
        ++ok;
    }
    g_on = ok > 0;
    if (config::GetBool("CpuTest", "AiTestLog", false)) {
        // what the /AITEST switch does (0x4dac84): the flag only; the game opens AIPlanLog.txt at its first plan line
        g_aiTest = mem::Put<uint32_t>(kAiTest, 2);
    }
    events::Subscribe(events::Event::Frame, [] { OnFrame(); });
    LOG_WARN("[aitrace] installed: %d of %d hooks ([CpuTest] StockTrace=1, test only; AiTestLog=%d)", ok,
             static_cast<int>(std::size(kSites)), g_aiTest ? 1 : 0);
}

}  // namespace melange::teams::cputest
