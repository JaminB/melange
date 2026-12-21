// The pure half of the client world reads (reads.h): allow-lists, the honesty gate, entity kinds and the movement
// state tracker. No game access here, so tests/reads_selftest.cpp runs all of it offline.
#include <cmath>
#include <cstring>

#include "game/state/reads.h"

namespace melange::gamestate::reads {
namespace {
// DESIGN C6 / owner Round 3. Gravity and Gravity.Slow (units/ms^2, the payload's gravity by IsLowGravity),
// Low.Gravity.Multiplier (1, or Low.Gravity.OnValue while the low-gravity effect is on), Tweaks.MaxPowerUpTime (the
// charge time) and Wind.MaxSpeed (the wind's cap). Values every player's own aim relies on; none is hidden state.
constexpr const char* kVars[] = {"Gravity", "Gravity.Slow", "Low.Gravity.Multiplier", "Tweaks.MaxPowerUpTime", "Wind.MaxSpeed"};
// Fall damage (docs/re/hands-nav.md 3): ftol((-0.3 - vn) * Worm.FallDamageRatio) + 1 when vn < -0.3 units/ms.
constexpr const char* kExtraVars[] = {"Worm.FallDamageRatio"};
constexpr int kExtraCount = static_cast<int>(sizeof kExtraVars / sizeof kExtraVars[0]);

constexpr const char* kKindNames[kKindCount] = {nullptr, "mine", "barrel", "crate", "sentry", "projectile", "walker", "flyer"};
constexpr const char* kMoveNames[] = {"unknown", "walking", "jumping", "backflipping", "falling", "sliding", "vaulting",
                                      "roping", "jetpacking", "parachuting", "override", "passive", "dying", "drowning"};

const Team* TeamAt(const Snapshot& s, int slot) {
    for (int i = 0; i < s.TeamTotal(); ++i)
        if (s.TeamAt(i).slot == slot) return &s.TeamAt(i);
    return nullptr;
}

bool Plays(const Team& t) { return t.local && !t.ai; }

bool StartsWith(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }
}  // namespace

bool VarAllowed(const char* name) {
    if (!name) return false;
    for (const char* v : kVars)
        if (strcmp(v, name) == 0) return true;
    for (int i = 0; i < kExtraCount; ++i)
        if (strcmp(kExtraVars[i], name) == 0) return true;
    return false;
}
int VarAllowList(const char* const** out) {
    *out = kVars;
    return static_cast<int>(sizeof kVars / sizeof kVars[0]);
}
int ExtraVarAllowList(const char* const** out) {
    *out = kExtraVars;
    return kExtraCount;
}

bool WeaponNameAllowed(const char* name) {
    return name && (StartsWith(name, "kWeapon") || StartsWith(name, "kUtility"));
}

bool PanelItem(int id) { return (id >= 1 && id <= 29) || (id >= 34 && id <= 47); }

void ApplyOwners(Snapshot* s, const char* const* localKeys, int n) {
    for (int i = 0; i < s->TeamTotal(); ++i) {
        Team& t = s->TeamAt(i);
        const char* owner = s->teamMore[i].owner;
        t.local = false;
        for (int k = 0; k < n; ++k) t.local |= owner[0] && localKeys[k] && _stricmp(owner, localKeys[k]) == 0;
    }
}

int SeaWindowMs(const Vec3& p, const Vec3& v, const Vec3& a, float waterLevel, int cap) {
    const double c = static_cast<double>(p.y) - (static_cast<double>(waterLevel) + kSeaPlaneOffset), b = v.y, h = 0.5 * a.y;
    if (!(c > 0)) return cap;
    double t = -1;
    if (h == 0) {
        if (b < 0) t = -c / b;
    } else if (const double d = b * b - 4 * h * c; d >= 0) {
        // c > 0: the first downward crossing (h < 0: the only positive root; h > 0: the smaller one, if v goes down)
        t = (-b - std::sqrt(d)) / (2 * h);
    }
    if (!(t > 0)) return cap;
    t = std::ceil(t);
    return t < 1 ? 1 : t > cap ? cap : static_cast<int>(t);
}

int ResolveViewer(const Snapshot& s, int want, const char** why) {
    *why = nullptr;
    const Team* cur = s.match.currentTeam >= 0 ? TeamAt(s, s.match.currentTeam) : nullptr;
    if (want >= 0) {
        const Team* t = TeamAt(s, want);
        if (!t) return *why = "no-team", -1;
        if (!Plays(*t)) return *why = "not-local", -1;
        if (cur && Plays(*cur) && cur->alliance != t->alliance) return *why = "not-your-turn", -1;
        return want;
    }
    if (cur && Plays(*cur)) return cur->slot;
    int found = -1, n = 0;
    for (int i = 0; i < s.TeamTotal(); ++i)
        if (Plays(s.TeamAt(i))) found = s.TeamAt(i).slot, ++n;
    if (n == 1) return found;
    *why = "no-viewer";
    return -1;
}

bool MayRead(const Snapshot& s, int viewer, int team, const char** why) {
    *why = nullptr;
    const Team* v = TeamAt(s, viewer);
    const Team* t = TeamAt(s, team);
    if (!v || !t) return *why = "no-team", false;
    if (viewer == team || v->alliance == t->alliance) return true;
    *why = "not-allied";
    return false;
}

bool CrateSpyOn(const Snapshot& s, int viewer) {
    for (int i = 0; i < s.TeamTotal(); ++i)
        if (s.TeamAt(i).slot == viewer) return s.teamMore[i].crateSpy;
    return false;
}

const char* KindName(Kind k) {
    const int i = static_cast<int>(k);
    return i > 0 && i < kKindCount ? kKindNames[i] : nullptr;
}
Kind KindFromName(const char* name) {
    if (!name) return Kind::None;
    for (int i = 1; i < kKindCount; ++i)
        if (strcmp(kKindNames[i], name) == 0) return static_cast<Kind>(i);
    return Kind::None;
}

Kind KindOf(const Entity& e) {
    switch (e.kind) {
        case EntityKind::Crate: return Kind::Crate;
        case EntityKind::Barrel: return Kind::Barrel;
        case EntityKind::Worm: return Kind::None;
        case EntityKind::Other: return strcmp(e.type, "NewSentryGunLogicEntity") == 0 ? Kind::Sentry : Kind::None;
        case EntityKind::Projectile: break;
    }
    // Mines are payloads whose weapon is kWeaponLandmine (the label drops "kWeapon"), the mine factory's too.
    if (StartsWith(e.label, "Landmine") || StartsWith(e.label, "LandMine")) return Kind::Mine;
    if (StartsWith(e.type, "WalkingPayload") || StartsWith(e.type, "JumpingPayload")) return Kind::Walker;
    if (StartsWith(e.type, "FlyingPayload") || StartsWith(e.type, "HomingPayload")) return Kind::Flyer;
    return Kind::Projectile;
}

const char* MoveName(Move m) {
    const size_t i = static_cast<size_t>(m);
    return i < sizeof kMoveNames / sizeof kMoveNames[0] ? kMoveNames[i] : "unknown";
}

Utility UtilityOfType(const char* t) {
    if (!t) return Utility::None;
    if (strcmp(t, "NinjaRopeUtilityLogicEntity") == 0) return Utility::Rope;
    if (strcmp(t, "JetpackUtilityLogicEntity") == 0) return Utility::Jetpack;
    if (strcmp(t, "ParachuteLogicEntity") == 0) return Utility::Parachute;
    return Utility::None;
}

// kWPS_: 0 Ambulatory, 1 DetectJump, 2 Ballistic, 3 Sliding, 4 Vaulting, 5 Override, 6 Passive, 7 DeathThroes,
// 8 DrownFloat (the name table at 0x90d374).
Move MoveTracker::Update(int slot, uint32_t ps, const Vec3& vel, float yaw, Utility u) {
    if (slot < 0 || slot >= 32) return Move::Unknown;
    Slot& s = slots_[slot];
    Move m = Move::Unknown;
    if (u == Utility::Rope) m = Move::Roping;
    else if (u == Utility::Jetpack) m = Move::Jetpacking;
    else if (u == Utility::Parachute) m = Move::Parachuting;
    else {
        switch (ps) {
            case 0: m = Move::Walking; break;
            case 1: m = Move::Jumping; break;  // the jump's take-off
            case 2:
                if (s.prev != 2) {
                    // A jump or a backflip leaves the ground from DetectJump: a backflip goes against the facing.
                    if (s.prev == 1) {
                        const float along = vel.x * std::sin(yaw) + vel.z * std::cos(yaw);
                        s.ballistic = along < 0.f ? Move::Backflipping : Move::Jumping;
                    } else {
                        s.ballistic = Move::Falling;
                    }
                }
                m = s.ballistic;
                break;
            case 3: m = Move::Sliding; break;
            case 4: m = Move::Vaulting; break;
            case 5: m = Move::Override; break;
            case 6: m = Move::Passive; break;
            case 7: m = Move::Dying; break;
            case 8: m = Move::Drowning; break;
            default: m = Move::Unknown; break;
        }
    }
    s.prev = ps;
    s.last = m;
    return m;
}
Move MoveTracker::Last(int slot) const { return slot >= 0 && slot < 32 ? slots_[slot].last : Move::Unknown; }
void MoveTracker::Reset() {
    for (Slot& s : slots_) s = Slot{};
}
}  // namespace melange::gamestate::reads
