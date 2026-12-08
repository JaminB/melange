#pragma once
// wum.pilot without the game (Melange 0.21; docs/lua-api.md "wum.pilot"): who may act and when (Gate), and the Runner, which
// turns the calls into input posts, one sim tick (20 ms) at a time. pilot.cpp feeds both from the game, the self-test by hand.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace melange::pilot {

// ---------------------------------------------------------------- the gate
enum class Why : uint8_t { Ok, NoRoster, Replay, Paused, NotOwner, Fallback, Menu, Phase };
inline const char* WhyName(Why w) {
    switch (w) {
        case Why::Ok: return "ok";
        case Why::NoRoster: return "no-roster";
        case Why::Replay: return "replay";
        case Why::Paused: return "paused";
        case Why::NotOwner: return "not-owner";
        case Why::Fallback: return "fallback";
        case Why::Menu: return "menu";
        case Why::Phase: return "phase";
    }
    return "?";
}

enum class Phase : uint8_t { None, Intro, Play, Retreat, Settle };

struct GateIn {
    bool roster = false;      // a match whose rules document has AI teams
    bool replay = false;      // a Wormsign replay plays it
    bool clock = false;       // the sim clock is past 0
    bool paused = false;      // the input service posts on this machine alone, or the sim stands still
    bool held = false;        // wum.sim.holdTurn holds the next turn start
    bool online = false;
    bool local = false;       // online: the player whose turn it is runs on this machine
    bool window = false;      // online: the engine sends what this machine posts ([0x95cc20]+0x33d)
    bool inputOff = true;     // Net.DisableAllInput or the turn's end was seen, and no turn start since
    bool computer = false;    // the turn's team is a roster AI team or a taken seat
    bool stock = false;       // the game's own AI plays this turn
    bool menu = false;        // a frontend layer is open
    bool steer = false;       // in the settle: a walker or flyer of the shot still lives, and takes inputs
    Phase phase = Phase::None;
};

// What this machine posts reaches every machine now. Without this nothing may be posted, not even a key's release.
inline bool CanSend(const GateIn& g) {
    return g.roster && !g.replay && g.clock && !g.paused && !g.inputOff && (!g.online || (g.local && g.window));
}

enum class Need : uint8_t { Play, PlayOrRetreat, Intro };

inline Why Gate(const GateIn& g, Need need) {
    if (!g.roster) return Why::NoRoster;
    if (g.replay) return Why::Replay;
    if (!g.clock || g.held) return Why::Paused;
    if (!g.computer || (g.online && !g.local)) return Why::NotOwner;
    if (g.paused) return Why::Paused;   // after the owner: a spectator is paused now and then to stay behind
    if (g.stock) return Why::Fallback;
    if (g.menu) return Why::Menu;
    if (!CanSend(g)) return Why::Phase;
    switch (need) {
        case Need::Play: return g.phase == Phase::Play ? Why::Ok : Why::Phase;
        case Need::PlayOrRetreat: return g.phase == Phase::Play || g.phase == Phase::Retreat || (g.phase == Phase::Settle && g.steer) ? Why::Ok : Why::Phase;
        case Need::Intro: return g.phase == Phase::Intro ? Why::Ok : Why::Phase;
    }
    return Why::Phase;
}

// A control signal: any turn this machine owns (human, AI or fallback), not only a pilot's.
inline bool SignalGate(const GateIn& g) { return CanSend(g) && !g.held; }

// The input lock: an AI team's turn (a fallback one too) that this machine plays.
inline bool LockOn(const GateIn& g, bool inTurn) {
    return g.roster && !g.replay && inTurn && g.computer && (!g.online || g.local);
}

// ---------------------------------------------------------------- the runner
struct InputDef {
    const char *name, *down, *up;   // what a mod calls it; the engine's messages
};
#define MELANGE_PILOT_KEY(n) {n, "Input." n "Pressed", "Input." n "Released"}
constexpr InputDef kInputs[] = {
    MELANGE_PILOT_KEY("MoveForward"), MELANGE_PILOT_KEY("MoveBackward"), MELANGE_PILOT_KEY("MoveLeft"), MELANGE_PILOT_KEY("MoveRight"),
    MELANGE_PILOT_KEY("Jump"), MELANGE_PILOT_KEY("JumpBack"), MELANGE_PILOT_KEY("TurnLeft"), MELANGE_PILOT_KEY("TurnRight"),
    MELANGE_PILOT_KEY("AimUp"), MELANGE_PILOT_KEY("AimDown"), MELANGE_PILOT_KEY("FireUtil"),
    {"JetForward", "Input.Jetpack.ForwardPressed", "Input.Jetpack.ForwardReleased"},
    {"RopeShorten", "NinjaRope.Shorten.On", "NinjaRope.Shorten.Off"},
    {"RopeLengthen", "NinjaRope.Lengthen.On", "NinjaRope.Lengthen.Off"},
    {"RopeForward", "NinjaRope.SwingForward.On", "NinjaRope.SwingForward.Off"},
    {"RopeBackward", "NinjaRope.SwingBackward.On", "NinjaRope.SwingBackward.Off"},
    {"FlyLeft", "Fly.Yaw.Left.Pressed", "Fly.Yaw.Left.Released"},
    {"FlyRight", "Fly.Yaw.Right.Pressed", "Fly.Yaw.Right.Released"},
    {"FlyClimb", "Fly.Pitch.Down.Pressed", "Fly.Pitch.Down.Released"},   // the engine's Pitch.Up is nose down
    {"FlyDive", "Fly.Pitch.Up.Pressed", "Fly.Pitch.Up.Released"},
};
#undef MELANGE_PILOT_KEY
constexpr int kInputCount = static_cast<int>(sizeof kInputs / sizeof kInputs[0]);
constexpr int kFire = kInputCount;   // Input.Fire: fire(), detonate() and a sequence only
inline bool IsRope(int i) { return i >= 0 && i < kInputCount && std::strncmp(kInputs[i].name, "Rope", 4) == 0; }
inline bool IsFly(int i) { return i >= 0 && i < kInputCount && std::strncmp(kInputs[i].name, "Fly", 3) == 0; }

// The inputs of the cursor and girder jobs (target(), girder()): never held by a caller, only by those jobs.
struct Extra {
    const char* name;
    const char* press;
    const char* release;   // nullptr: one message, nothing to let go
};
enum XId { xBlimp, xFwd, xBack, xLeft, xRight, xRotL, xRotR, xRotUp, xRotDown, xZoomIn, xZoomOut, xFirst,
           xGFwd, xGBack, xGLeft, xGRight, xGRaise, xGLower, xGPlace, kExtraCount };
constexpr Extra kExtras[kExtraCount] = {
    {"BlimpView", "Input.BlimpViewPressed", "Input.BlimpViewReleased"},
    {"Camera.Forward", "Camera.ForwardPressed", "Camera.ForwardReleased"},
    {"Camera.Back", "Camera.BackPressed", "Camera.BackReleased"},
    {"Camera.Left", "Camera.LeftPressed", "Camera.LeftReleased"},
    {"Camera.Right", "Camera.RightPressed", "Camera.RightReleased"},
    {"Camera.RotateLeft", "Camera.RotateLeftPressed", "Camera.RotateLeftReleased"},
    {"Camera.RotateRight", "Camera.RotateRightPressed", "Camera.RotateRightReleased"},
    {"Camera.RotateUp", "Camera.RotateUpPressed", "Camera.RotateUpReleased"},
    {"Camera.RotateDown", "Camera.RotateDownPressed", "Camera.RotateDownReleased"},
    {"Camera.ZoomIn", "Camera.ZoomInPressed", "Camera.ZoomInReleased"},
    {"Camera.ZoomOut", "Camera.ZoomOutPressed", "Camera.ZoomOutReleased"},
    {"FirstPerson", "Input.FirstPersonPressed", "Input.FirstPersonReleased"},
    {"Girder.Move.Forward", "Girder.Move.Forward.Pressed", "Girder.Move.Forward.Released"},
    {"Girder.Move.Backward", "Girder.Move.Backward.Pressed", "Girder.Move.Backward.Released"},
    {"Girder.Move.Left", "Girder.Move.Left.Pressed", "Girder.Move.Left.Released"},
    {"Girder.Move.Right", "Girder.Move.Right.Pressed", "Girder.Move.Right.Released"},
    {"Girder.Raise", "Girder.Raise.Pressed", "Girder.Raise.Released"},
    {"Girder.Lower", "Girder.Lower.Pressed", "Girder.Lower.Released"},
    {"Girder.Place", "Girder.Place", nullptr},
};
constexpr int kExtraBase = kInputCount + 1;
constexpr int X(XId e) { return kExtraBase + e; }
inline const Extra* ExtraOf(int input) { return input >= kExtraBase && input < kExtraBase + kExtraCount ? &kExtras[input - kExtraBase] : nullptr; }
inline int InputOf(const char* n) {
    if (std::strncmp(n, "Input.", 6) == 0) n += 6;
    for (int i = 0; i < kInputCount; ++i)
        if (std::strcmp(n, kInputs[i].name) == 0) return i;
    return -1;
}
inline const char* InputName(int i) {
    if (const Extra* x = ExtraOf(i)) return x->name;
    return i >= 0 && i < kInputCount ? kInputs[i].name : i == kFire ? "Fire" : "?";
}
// nullptr: nothing to send (a one-message input has no release).
inline const char* InputMsg(int i, bool down) {
    if (const Extra* x = ExtraOf(i)) return down ? x->press : x->release;
    if (i < 0 || i >= kInputCount) return down ? "Input.FirePressed" : "Input.FireReleased";
    return down ? kInputs[i].down : kInputs[i].up;
}

constexpr int kTickMs = 20;
constexpr int kMarginMs = 200;          // a hold ends at least this long before the turn's time does
constexpr int kReleaseMs = 100;         // and is let go at this point whatever it was given
constexpr int kMaxHoldTicks = 3000;
constexpr int kTapTicks = 6;            // the press that uses Skip Go or the Prod
constexpr int kDetonateTicks = 3;
constexpr int kSetTicks = 50;           // how long one press of the fuse, herd or worm-select key may take to show
constexpr int kSetTries = 3;            // presses without any effect before a setting is given up
constexpr int kMaxSteps = 64;           // of a sequence
constexpr int kRetakeTicks = 15;        // after a pick of the item the worm held in its last turn
constexpr int kSelectTicks = 50;        // how long a weapon pick may take to show
constexpr int kAimTicks = 250;          // how long an aim or face may take
constexpr float kRadPerCount = 0.002f;  // Worm.AimMouseUD/LR.Sensitivity: radians per mouse count
constexpr int kMaxCounts = 150;         // the most counts in one message
constexpr float kPi = 3.14159265f;

inline float Wrap(float a) {
    return std::remainder(a, 2 * kPi);
}

// What StartSet changes: the active worm's fuse or herd, or which worm is active (the worm-select mode).
enum class Set : uint8_t { Fuse, Herd, Worm };
inline const char* SetCall(Set s) { return s == Set::Fuse ? "fuse" : s == Set::Herd ? "herd" : "selectWorm"; }

// One key of a sequence: pressed `at` ticks after the sequence starts and let go `ticks` later.
struct SeqStep {
    int input = 0, at = 0, ticks = 0;
};
// "" when the steps can be played: each input is let go at least a tick before its next press. Sorts them.
inline const char* CheckSteps(std::vector<SeqStep>& steps) {
    if (steps.empty() || steps.size() > static_cast<size_t>(kMaxSteps)) return "1 to 64 steps";
    std::stable_sort(steps.begin(), steps.end(), [](const SeqStep& a, const SeqStep& b) { return a.at < b.at; });
    for (size_t i = 0; i < steps.size(); ++i) {
        const SeqStep& s = steps[i];
        if (s.at < 0 || s.ticks < 1 || s.at > kMaxHoldTicks || s.ticks > kMaxHoldTicks || s.at + s.ticks > kMaxHoldTicks)
            return "a step is held for at least a tick and ends by tick 3000";
        for (size_t j = 0; j < i; ++j)
            if (steps[j].input == s.input && steps[j].at + steps[j].ticks >= s.at) return "an input is pressed again before it is let go";
    }
    return "";
}
struct V3 {
    float x = 0, y = 0, z = 0;
};
// The Super Airstrike's plane (SuperBomberLogicEntity): position, velocity per tick, state (0 intro, 1 flown, 2 leaving), bombs left.
struct PlaneInfo {
    V3 pos, vel;
    int state = 0, left = 0;
};

struct Io {
    virtual bool Gone(int) { return false; }              // the rope or flyer that takes this input is not there
    virtual int Value(Set) { return -1; }                 // the setting now; -1 unknown
    virtual bool Press(Set, int /*want*/, bool /*accept*/) { return false; }  // one key press towards it; accept: takes the worm
    virtual bool Button(int input, bool down) = 0;        // <input>Pressed / Released, stamped for the next tick
    virtual bool Mouse(int dx, int dy) = 0;               // Input.AimMouse
    virtual bool Select(int weapon) = 0;                  // the weapon panel's pick
    virtual bool Has(int weapon) = 0;                     // the active worm holds it now
    virtual bool Attitude(float* pitch, float* yaw) = 0;  // of the active worm
    virtual bool Wobble(float*, float*) { return false; } // what the gun's wobble adds to them now (the crosshair shows it)
    // For the cursor and girder jobs: the game's data variables (Airstrike.*, Girder.*), the active worm's position, the plane.
    virtual bool Var(const char*, V3*) { return false; }
    virtual bool Num(const char*, double*) { return false; }
    virtual bool WormPos(V3*) { return false; }
    virtual bool Plane(PlaneInfo*) { return false; }
    virtual void Note(const char*) {}   // a line for the log: what a job decided
  protected:
    ~Io() = default;
};

struct Result {
    int id = 0;
    const char* call = "";
    bool ok = false;
    const char* why = "";   // "" when ok
    uint32_t tick = 0;      // when it ended
    int ticks = 0;          // a hold's or a shot's length as posted
    // target() and girder(): where the cursor or the ghost ended, and how far that is from the goal (x-z for a cursor)
    bool hasAt = false, snapped = false;
    V3 at;
    float err = -1;
    int steps = 0;
};

// ---------------------------------------------------------------- cursor and girder jobs
enum class Item : uint8_t { None, Strike, Homing, Super, Sniper, Bino };
// The panel ids (docs/re/hands-cursor.md): Airstrike 4, Homing Missile 13, Concrete Donkey 18, Weapon Factory 21, Alien Abduction 22,
// Fatkins 23, Sniper Rifle 28, Super Airstrike 29, Binoculars 43. A clone is judged by its base.
inline Item ItemOf(int w) {
    switch (w) {
        case 4: case 18: case 21: case 22: case 23: return Item::Strike;
        case 13: return Item::Homing;
        case 29: return Item::Super;
        case 28: return Item::Sniper;
        case 43: return Item::Bino;
    }
    return Item::None;
}
constexpr int kGirderItem = 34;
constexpr float kGirderStep = 6.f, kGirderReach = 300.f;
constexpr int kGirderLimit = 45;
constexpr int kTargetTicks = 2500, kGirderTicks = 1500;
constexpr float kBoundsRadius = 4500.f;
constexpr float kDirTol = 0.035f;         // radians: a strike's heading is turned to within 2 degrees
constexpr float kAirShift = 16.f;         // the Airstrike's six bombs land from 148 short to 112 beyond the cursor: their centre is 16 short of it, along the heading
constexpr float kLead = 12.f;             // the Super Airstrike drops this far before the plane is over the point (docs/re/hands-cursor.md)
constexpr int kDropTicks = 50;            // between two drops (the plane takes at most one bomb in 800 ms)
constexpr int kPlaceTicks = 75;           // a place shows in the placed count within this   // the look-at point's clamp around the land's centre

struct TargetGoal {
    V3 p;
    bool hasDir = false;
    float dirX = 0, dirZ = 0;   // the strike's heading (x-z), Airstrike and Super Airstrike only
    int weapon = 0;             // the held item's panel id
    bool commit = false;        // use the item at the target (fire, the homing launch, the plane's drops, the shot)
    float tol = 3;              // x-z units for a cursor; radians for a scope
    float ytol = 80;            // the cursor point may be this far above or below p.y; 0: any
    int bombs = 1;              // Super Airstrike: drops, 1 to 3
    float eye = 15;             // Sniper and Binoculars: the eye above the worm's position (Worm.EyeLevelOffset)
};
struct GirderGoal {
    V3 p;
    float tol = 5.5f;           // the largest miss (all three axes) a place is still made at: half a step on each of the three axes can reach 5.2
};

struct AimGoal {
    bool hasPitch = false, hasYaw = false;
    float pitch = 0, yaw = 0, tol = 0.0015f;
    bool gun = false;   // aim the wobbling barrel, not the worm; done at the first tick on the goal
};

class Runner {
public:
    // Ticks a hold may last with `msLeft` of the turn left (below 0: no limit known); 0: no time left.
    static int Grant(int ticks, int msLeft) {
        if (msLeft < 0) return ticks;
        return std::clamp((msLeft - kMarginMs) / kTickMs, 0, ticks);
    }

    bool Busy() const { return !holds_.empty() || aim_.id || sel_.id || skip_.id || set_.id || seq_.id || tgt_.id || gird_.id; }
    bool Firing() const { return Find(kFire) != nullptr || SeqUses(kFire); }
    // A sequence still has a press of it to make or to let go.
    bool SeqUses(int input) const {
        return std::any_of(seq_.steps.begin(), seq_.steps.end(), [&](const Step& s) { return s.s.input == input && s.state < 2; });
    }
    bool Holding(int input) const { return Find(input) != nullptr; }
    bool Sequence() const { return seq_.id != 0; }
    // A skip is taking its weapon or using it.
    bool Skipping() const {
        return skip_.id || std::any_of(holds_.begin(), holds_.end(), [](const Hold& h) { return h.id && std::strcmp(h.call, "skip") == 0; });
    }
    // The fire press's planned release tick, 0 when none is down.
    uint32_t FireEnd() const {
        for (const Step& s : seq_.steps)
            if (s.s.input == kFire && s.state == 1) return seq_.start + static_cast<uint32_t>(s.s.at + s.s.ticks);
        const Hold* h = Find(kFire);
        return h && h->down ? h->end : 0;
    }
    template <class F>
    void EachHeld(F f) const {
        for (const Hold& h : holds_) f(h.input, h.down);
        for (const Step& s : seq_.steps)
            if (s.state == 1) f(s.s.input, true);
    }

    // Each input is pressed at the next tick and let go `ticks` ticks later. An input that is held already just ends later
    // (or sooner). The call's result comes when its last input is let go.
    int StartHold(const std::vector<int>& inputs, int ticks, const char* call = "hold") {
        const int id = ++next_;
        for (int in : inputs) {
            Hold* h = Find(in);
            if (h) {
                const int old = h->id;
                const char* was = h->call;
                h->id = id;
                h->ticks = ticks;
                h->restart = true;
                h->call = call;
                if (!Uses(old)) Finish(old, was, false, "replaced", 0);
            } else {
                holds_.push_back({id, in, ticks, 0, 0, false, false, call});
            }
        }
        return id;
    }
    int StartFire(int ticks) { return StartHold({kFire}, ticks, "fire"); }
    // Presses towards a setting until it reads `want`.
    int StartSet(Set what, int want) {
        if (set_.id) Finish(set_.id, SetCall(set_.what), false, "replaced", 0);
        set_ = SetJob{};
        set_.id = ++next_;
        set_.what = what;
        set_.want = want;
        return set_.id;
    }
    // Steps that CheckSteps passed. It starts at the next tick.
    int StartSequence(const std::vector<SeqStep>& steps) {
        seq_ = Seq{};
        seq_.id = ++next_;
        for (const SeqStep& s : steps) seq_.steps.push_back({s, 0});
        return seq_.id;
    }
    int StartAim(const AimGoal& g, const char* call) {
        if (aim_.id) Finish(aim_.id, aim_.call, false, "replaced", 0);
        aim_ = Aim{};
        aim_.id = ++next_;
        aim_.call = call;
        aim_.goal = g;
        return aim_.id;
    }
    int StartSelect(int weapon) {
        if (sel_.id) Finish(sel_.id, "select", false, "replaced", 0);
        sel_ = Sel{++next_, weapon, 0, false};
        return sel_.id;
    }
    // Takes `weapon`, then taps fire.
    int StartSkip(int weapon) {
        skip_ = Sel{++next_, weapon, 0, false};
        return skip_.id;
    }
    // A cursor job (docs/lua-api.md target): the view, the strike's heading, the point, and with `commit` the item's use.
    int StartTarget(const TargetGoal& g) {
        if (tgt_.id) Finish(tgt_.id, "target", false, "replaced", 0);
        tgt_ = Tgt{};
        tgt_.id = ++next_;
        tgt_.g = g;
        tgt_.item = ItemOf(g.weapon);
        tgt_.ph = tgt_.item == Item::Sniper || tgt_.item == Item::Bino ? Ph::AimInit : Ph::EnterA;
        return tgt_.id;
    }
    // A girder job: the ghost to the point, then one place.
    int StartGirder(const GirderGoal& g, bool snapped) {
        if (gird_.id) Finish(gird_.id, "girder", false, "replaced", 0);
        gird_ = Gird{};
        gird_.id = ++next_;
        gird_.g = g;
        gird_.snapped = snapped;
        return gird_.id;
    }
    // The cursor items' view (blimp, top-down, zoomed) is forgotten: another weapon, a new turn.
    // A new turn: nothing is in the worm's hands.
    void NewTurn() {
        ViewReset();
        taken_ = -1;
    }
    void ViewReset() { blimp_ = prepared_ = zoomed_ = false; }
    bool Prepared() const { return prepared_; }

    // Gives every job up; keys that are down are let go at the next tick.
    void Cancel(const char* why) {
        std::vector<std::pair<int, const char*>> ids;
        for (Hold& h : holds_) {
            if (std::none_of(ids.begin(), ids.end(), [&](auto& x) { return x.first == h.id; }) && h.id) ids.push_back({h.id, h.call});
            h.id = 0;
            h.drop = true;
        }
        for (auto& [id, call] : ids) Finish(id, call, false, why, 0);
        holds_.erase(std::remove_if(holds_.begin(), holds_.end(), [](const Hold& h) { return !h.down; }), holds_.end());
        if (aim_.id) Finish(aim_.id, aim_.call, false, why, 0);
        if (sel_.id) Finish(sel_.id, "select", false, why, 0);
        if (skip_.id) Finish(skip_.id, "skip", false, why, 0);
        if (set_.id) Finish(set_.id, SetCall(set_.what), false, why, 0);
        if (seq_.id) Finish(seq_.id, "sequence", false, why, 0);
        for (const Step& s : seq_.steps)
            if (s.state == 1) holds_.push_back({0, s.s.input, 0, 0, 0, true, true, "sequence"});
        seq_ = Seq{};
        set_ = SetJob{};
        if (tgt_.id) Finish(tgt_.id, "target", false, why, 0);
        if (gird_.id) Finish(gird_.id, "girder", false, why, 0);
        aim_ = Aim{};
        sel_ = skip_ = Sel{};
        tgt_ = Tgt{};
        gird_ = Gird{};
    }
    // Nothing can be posted any more (the turn is over): forget the held keys too. The engine lets go of the worm's keys on
    // every machine when the next worm is activated (0x5aaac0). Returns how many were down.
    int Abandon(const char* why) {
        int n = 0;
        EachHeld([&](int, bool down) { n += down ? 1 : 0; });
        Cancel(why);
        holds_.clear();
        NewTurn();
        return n;
    }

    // One sim tick. `why`: the gate for new input; `send`: CanSend (a key can be let go); msLeft as in Grant.
    void Tick(uint32_t tick, Why why, bool send, int msLeft, Io& io) {
        tick_ = tick;
        msLeft_ = msLeft;
        if (why != Why::Ok && Busy()) Cancel(WhyName(why));
        if (!send) return;
        if (msLeft >= 0 && msLeft <= kReleaseMs && (!holds_.empty() || seq_.id || tgt_.id || gird_.id)) Cancel("time");
        // releases first, so a key let go and a key pressed in one tick arrive in that order
        for (size_t i = 0; i < holds_.size();) {
            Hold& h = holds_[i];
            if (h.down && h.restart) {
                h.restart = false;
                h.start = tick;
                h.end = tick + static_cast<uint32_t>(h.ticks);
            }
            const bool gone = h.down && h.id && tick - h.start >= 2 && tick < h.end && io.Gone(h.input);
            if (h.down && (h.drop || gone || tick >= h.end) && io.Button(h.input, false)) {
                const Hold d = h;
                holds_.erase(holds_.begin() + static_cast<std::ptrdiff_t>(i));
                if (d.id && !Uses(d.id)) Finish(d.id, d.call, !gone, gone ? "gone" : "", static_cast<int>(tick - d.start));
                continue;
            }
            ++i;
        }
        if (why != Why::Ok) return;
        if (seq_.id) StepSequence(io);
        for (Hold& h : holds_) {
            if (h.down || !io.Button(h.input, true)) continue;
            h.down = true;
            h.restart = false;
            h.start = tick;
            h.end = tick + static_cast<uint32_t>(h.ticks);
        }
        StepSelect(sel_, io, "select");
        if (skip_.id) StepSelect(skip_, io, "skip");
        if (set_.id) StepSet(io);
        if (aim_.id) StepAim(io);
        if (tgt_.id) StepTarget(io);
        if (gird_.id) StepGirder(io);
    }

    std::deque<Result> results;   // the caller empties it

private:
    struct Hold {
        int id, input, ticks;
        uint32_t start, end;
        bool down, drop;
        const char* call;
        bool restart = false;
    };
    struct Aim {
        int id = 0;
        const char* call = "aim";
        AimGoal goal;
        uint32_t began = 0, posted = 0;   // ticks
        bool started = false, waiting = false;
        int settled = 0, deaf = 0, dx = 0, dy = 0;
        float pitch0 = 0, yaw0 = 0;       // before the last post
        float gp = kRadPerCount, gy = kRadPerCount;
    };
    struct Sel {
        int id = 0, weapon = 0;
        uint32_t posted = 0;
        bool sent = false, stale = false;
    };

    struct SetJob {
        int id = 0;
        Set what = Set::Fuse;
        int want = 0, value = -1, tries = 0, changes = 0;
        uint32_t posted = 0;
        bool waiting = false, accepted = false;
    };
    struct Step {
        SeqStep s;
        int state;   // 0 to come, 1 down, 2 let go
    };
    struct Seq {
        int id = 0;
        uint32_t start = 0;
        bool started = false;
        std::vector<Step> steps;
    };

    const Hold* Find(int input) const {
        for (const Hold& h : holds_)
            if (h.input == input && !h.drop) return &h;
        return nullptr;
    }
    Hold* Find(int input) { return const_cast<Hold*>(static_cast<const Runner*>(this)->Find(input)); }
    bool Uses(int id) const {
        return std::any_of(holds_.begin(), holds_.end(), [&](const Hold& h) { return h.id == id; });
    }
    void Finish(int id, const char* call, bool ok, const char* why, int ticks) {
        if (id > 0) results.push_back({id, call, ok, why, tick_, ticks});
    }

    void StepSelect(Sel& s, Io& io, const char* call) {
        if (!s.id) return;
        const bool skip = &s == &skip_;
        // The worm keeps the item of its last turn in +0xf4 with nothing in its hands (a fire press then does nothing): "has it" counts
        // only for an item taken in this turn, or a while after the post.
        const bool has = io.Has(s.weapon);
        if (!s.sent && has && !skip && taken_ != s.weapon) s.stale = true;
        if (has && (s.sent ? !s.stale || tick_ - s.posted >= kRetakeTicks : !skip && taken_ == s.weapon)) {
            const int id = s.id;
            taken_ = s.weapon;
            s = Sel{};
            if (skip) holds_.push_back({id, kFire, kTapTicks, 0, 0, false, false, "skip"});   // pressed at the next tick
            else Finish(id, call, true, "", 0);
            return;
        }
        if (!s.sent) {
            s.sent = io.Select(s.weapon);
            s.posted = tick_;
            if (s.sent) return;
        }
        if (!s.sent || tick_ - s.posted > kSelectTicks) {
            Finish(s.id, call, false, s.sent ? "not-taken" : "post-failed", 0);
            s = Sel{};
        }
    }

    void StepSequence(Io& io) {
        if (!seq_.started) {
            seq_.started = true;
            seq_.start = tick_;
        }
        const uint32_t t = tick_ - seq_.start;
        bool left = false;
        for (Step& s : seq_.steps)
            if (s.state == 1) {
                const bool gone = t >= static_cast<uint32_t>(s.s.at) + 2 && io.Gone(s.s.input);
                if ((gone || t >= static_cast<uint32_t>(s.s.at + s.s.ticks)) && io.Button(s.s.input, false)) s.state = 2;
            }
        for (Step& s : seq_.steps) {
            if (s.state == 0 && t >= static_cast<uint32_t>(s.s.at) && io.Button(s.s.input, true)) s.state = 1;
            left |= s.state < 2;
        }
        if (left) return;
        Finish(seq_.id, "sequence", true, "", static_cast<int>(t));
        seq_ = Seq{};
    }

    void StepSet(Io& io) {
        SetJob& s = set_;
        const auto end = [&](bool ok, const char* why) {
            if (s.what == Set::Worm) taken_ = -1;   // another worm, with empty hands
            Finish(s.id, SetCall(s.what), ok, why, 0);
            set_ = SetJob{};
        };
        const int v = io.Value(s.what);
        if (v < 0) return end(false, "no-worm");
        if (v == s.want) {
            if (s.what != Set::Worm) return end(true, "");
            if (!s.accepted) {   // the worm is taken by a press of its own
                if (!io.Press(s.what, s.want, true)) return end(false, "post-failed");
                s.accepted = true;
                s.posted = tick_;
            } else if (tick_ - s.posted >= 5) {
                end(true, "");
            }
            return;
        }
        if (s.accepted) return end(false, "not-taken");
        if (v != s.value) {
            if (s.value >= 0) ++s.changes;
            s.value = v;
            s.waiting = false;
            s.tries = 0;
        }
        if (s.waiting && tick_ - s.posted < static_cast<uint32_t>(kSetTicks)) return;
        if (s.tries >= kSetTries || s.changes > 32) return end(false, "not-taken");
        if (!io.Press(s.what, s.want, false)) return end(false, "post-failed");
        s.waiting = true;
        s.posted = tick_;
        ++s.tries;
    }

    // The gain the last post had, when it was big enough to tell.
    static void Learn(float* gain, int counts, float moved) {
        if (std::abs(counts) < 8) return;
        const float g = -moved / static_cast<float>(counts);
        if (g > kRadPerCount / 10 && g < kRadPerCount * 10) *gain = g;
    }
    static int Counts(float err, float gain) {
        return std::clamp(static_cast<int>(std::lround(-err / gain)), -kMaxCounts, kMaxCounts);
    }

    static void AddWobble(Io& io, float* pitch, float* yaw) {
        float p = 0, y = 0;
        if (io.Wobble(&p, &y)) *pitch += p, *yaw += y;
    }

    void StepAim(Io& io) {
        float pitch = 0, yaw = 0;
        Aim& a = aim_;
        if (!a.started) {
            a.started = true;
            a.began = tick_;
        }
        const auto end = [&](bool ok, const char* why) {
            Finish(a.id, a.call, ok, why, static_cast<int>(tick_ - a.began));
            aimOk_ = ok;
            aimWhy_ = why;
            aim_ = Aim{};
        };
        if (!io.Attitude(&pitch, &yaw)) return end(false, "no-worm");
        if (a.goal.gun) AddWobble(io, &pitch, &yaw);
        const int settle = a.goal.gun ? 1 : 3;
        // A post stamped for the next tick shows two reads later at the latest.
        if (a.waiting && tick_ - a.posted < 2) return;
        if (a.waiting) {
            a.waiting = false;
            const float dp = pitch - a.pitch0, dy = Wrap(yaw - a.yaw0);
            if (a.goal.hasPitch) Learn(&a.gp, a.dy, dp);
            if (a.goal.hasYaw) Learn(&a.gy, a.dx, dy);
            const bool moved = (a.dy && std::fabs(dp) > 1e-5f) || (a.dx && std::fabs(dy) > 1e-5f);
            a.deaf = moved ? 0 : a.deaf + 1;
        }
        const float ep = a.goal.hasPitch ? a.goal.pitch - pitch : 0.f;
        const float ey = a.goal.hasYaw ? Wrap(a.goal.yaw - yaw) : 0.f;
        if (std::fabs(ep) <= a.goal.tol && std::fabs(ey) <= a.goal.tol) {
            if (++a.settled >= settle) end(true, "");
            return;
        }
        if (tick_ - a.began > kAimTicks) return end(false, "timeout");
        // Nothing turns: the weapon is still being drawn, or it has no aim. Keep trying, but not for ever.
        if (a.deaf >= 40) return end(false, "no-effect");
        const int dx = std::fabs(ey) > a.goal.tol ? Counts(ey, a.gy) : 0, dy = std::fabs(ep) > a.goal.tol ? Counts(ep, a.gp) : 0;
        if (!dx && !dy) {   // inside half a count of the goal
            if (++a.settled >= settle) end(true, "");
            return;
        }
        a.settled = 0;
        if (!io.Mouse(dx, dy)) return;
        a.waiting = true;
        a.posted = tick_;
        a.dx = dx;
        a.dy = dy;
        a.pitch0 = pitch;
        a.yaw0 = yaw;
    }

    // ------------------------------------------------------------ the cursor job
    enum class Ph : uint8_t { EnterA, EnterB, Look, Dir, DirRead, ProbeF, ProbeFRead, ProbeRRead, Steer, SteerFRead, SteerRRead, Fire1, HomLeave,
                              HomLaunch, PlaneWait, AimInit, AimRun, AimWait, Done };
    struct Tgt {
        int id = 0;
        TargetGoal g;
        Item item = Item::None;
        Ph ph = Ph::EnterA;
        bool started = false;
        uint32_t began = 0, lastDrop = 0;
        int quiet = 0, need = 25, iter = 0, tries = 0, deaf = 0, moved = 0, sgn = 0, noBetter = 0, dropped = 0;
        float fx = 0, fz = 0, rx = 0, rz = 0;   // x-z units per tick of Camera.Forward and Camera.Right
        float px = 0, pz = 0, best = 1e9f, rate = 0, ang0 = 0, prevAhead = 0, adv = 0, yaw = 0, pitch = 0;
        bool hasPrev = false;
        bool hasAt = false;
        V3 at;
        float err = -1;
    };

    bool Internal() const {
        return std::any_of(holds_.begin(), holds_.end(), [](const Hold& h) { return h.id == 0 && !h.drop; });
    }
    // An internal press: one input, `ticks` long, pressed at the next tick. False when the turn has not the time for all of it.
    bool Pls(int input, int ticks) {
        if (Grant(ticks, msLeft_) < ticks) return false;
        if (Hold* h = Find(input)) {
            h->ticks = ticks;
            h->restart = true;
        } else {
            holds_.push_back({0, input, ticks, 0, 0, false, false, "job"});
        }
        return true;
    }
    // Lets go of an input now (the next tick).
    void Unpress(int input) {
        for (Hold& h : holds_)
            if (h.input == input && h.down) h.end = tick_;
    }
    static float Len2(float x, float z) { return std::sqrt(x * x + z * z); }
    static void Note(Io& io, const char* fmt, ...) {
        char b[200];
        va_list a;
        va_start(a, fmt);
        std::vsnprintf(b, sizeof b, fmt, a);
        va_end(a);
        io.Note(b);
    }

    void EndTarget(bool ok, const char* why) {
        Tgt& t = tgt_;
        Result r;
        r.id = t.id;
        r.call = "target";
        r.ok = ok;
        r.why = ok ? "" : why;
        r.tick = tick_;
        r.ticks = static_cast<int>(tick_ - t.began);
        r.hasAt = t.hasAt;
        r.at = t.at;
        r.err = t.err;
        if (r.id > 0) results.push_back(r);
        if (t.item == Item::Bino) Unpress(X(xFirst));
        if (ok && t.g.commit) ViewReset();
        tgt_ = Tgt{};
    }

    void StepTarget(Io& io) {
        Tgt& t = tgt_;
        const TargetGoal& g = t.g;
        if (!t.started) {
            t.started = true;
            t.began = tick_;
        }
        if (tick_ - t.began > static_cast<uint32_t>(kTargetTicks)) return EndTarget(false, "timeout");
        if (Internal()) {
            t.quiet = 0;
            return;
        }
        if (t.quiet < t.need) {
            ++t.quiet;
            return;
        }
        const auto pls = [&](int input, int ticks, int need) {
            if (!Pls(input, ticks)) return false;
            t.quiet = 0;
            t.need = need;
            return true;
        };
        const auto point = [&](V3* p) {
            double has = 0;
            if (!io.Var("Airstrike.TargetPoint", p) || !io.Num("Airstrike.HasTarget", &has) || has < 0.5) return false;
            return std::isfinite(p->x) && std::isfinite(p->z);
        };
        const auto look = [&](bool* ok) {   // the heading a strike would fly: horizontal part of Direction x UpVector
            V3 d, u;
            *ok = io.Var("Airstrike.Direction", &d) && io.Var("Airstrike.UpVector", &u);
            const float x = d.y * u.z - d.z * u.y, z = d.x * u.y - d.y * u.x;
            *ok = *ok && Len2(x, z) > 1e-4f;
            return std::atan2(x, z);
        };
        switch (t.ph) {
            case Ph::EnterA:
                if (prepared_) return void(t.ph = Ph::Look);
                if (!blimp_) {
                    if (!pls(X(xBlimp), 3, 40)) return EndTarget(false, "time");
                    blimp_ = true;
                }
                t.ph = Ph::EnterB;
                return;
            case Ph::EnterB:   // top-down: an angled view's point jumps between near and far land
                if (!pls(X(xRotDown), 125, 8)) return EndTarget(false, "time");
                prepared_ = true;
                t.ph = Ph::Look;
                return;
            case Ph::Look: {
                V3 p;
                if (!point(&p)) {
                    if (++t.tries > 60) return EndTarget(false, "no-target");
                    return;
                }
                t.tries = 0;
                t.ph = g.hasDir && (g.weapon == 4 || g.weapon == 29) ? Ph::Dir : Ph::ProbeF;
                return;
            }
            case Ph::Dir: {
                bool ok = false;
                const float a = look(&ok);
                if (!ok) return EndTarget(false, "no-target");
                const float e = Wrap(std::atan2(g.dirX, g.dirZ) - a);
                Note(io, "target heading %.3f want %.3f off %.3f rate %.4f", a, std::atan2(g.dirX, g.dirZ), e, t.rate);
                if (std::fabs(e) <= kDirTol) return void(t.ph = Ph::ProbeF);
                if (++t.iter > 12) return EndTarget(false, "no-converge");
                int ticks = 12, in = X(xRotL);
                if (t.rate != 0) {
                    ticks = std::clamp(static_cast<int>(std::lround(std::fabs(e / t.rate))), 1, 120);
                    in = e * t.rate > 0 ? X(xRotL) : X(xRotR);
                }
                t.ang0 = a;
                t.moved = ticks;
                t.sgn = in == X(xRotL) ? 1 : -1;
                if (!pls(in, ticks, 6)) return EndTarget(false, "time");
                t.ph = Ph::DirRead;
                return;
            }
            case Ph::DirRead: {
                bool ok = false;
                const float a = look(&ok);
                if (!ok) return EndTarget(false, "no-target");
                const float d = Wrap(a - t.ang0);
                if (std::fabs(d) > 0.002f && t.moved >= 3) {
                    t.rate = d / static_cast<float>(t.moved * t.sgn);
                    t.deaf = 0;
                } else if (++t.deaf >= 3) {
                    return EndTarget(false, "no-effect");
                }
                t.ph = Ph::Dir;
                return;
            }
            case Ph::ProbeF: {   // the axes of the cursor on this view, measured: one press forward and one right
                V3 p;
                if (!point(&p)) return EndTarget(false, "no-target");
                t.px = p.x, t.pz = p.z;
                if (!pls(X(xFwd), 10, 6)) return EndTarget(false, "time");
                t.ph = Ph::ProbeFRead;
                return;
            }
            case Ph::ProbeFRead: {
                V3 p;
                if (!point(&p)) return EndTarget(false, "no-target");
                t.fx = (p.x - t.px) / 10.f, t.fz = (p.z - t.pz) / 10.f;
                if (Len2(t.fx, t.fz) < 1e-3f) return EndTarget(false, "no-effect");
                t.px = p.x, t.pz = p.z;
                if (!pls(X(xRight), 10, 6)) return EndTarget(false, "time");
                t.ph = Ph::ProbeRRead;
                return;
            }
            case Ph::ProbeRRead: {
                V3 p;
                if (!point(&p)) return EndTarget(false, "no-target");
                t.rx = (p.x - t.px) / 10.f, t.rz = (p.z - t.pz) / 10.f;
                if (Len2(t.rx, t.rz) < 1e-3f) return EndTarget(false, "no-effect");
                t.ph = Ph::Steer;
                return;
            }
            case Ph::Steer: {
                V3 p;
                if (!point(&p)) {
                    if (++t.tries > 30) return EndTarget(false, "no-target");
                    return;
                }
                t.tries = 0;
                t.hasAt = true;
                t.at = p;
                // the Airstrike's run is centred 16 short of the cursor: aim past the point by that much
                float gx = g.p.x, gz = g.p.z;
                if (g.weapon == 4) {
                    bool ok = false;
                    const float a = look(&ok);
                    if (ok) gx += kAirShift * std::sin(a), gz += kAirShift * std::cos(a);
                }
                const float ex = gx - p.x, ez = gz - p.z, d = Len2(ex, ez);
                t.err = d;
                bool done = d <= g.tol;
                if (d < t.best - 0.25f) t.best = d, t.noBetter = 0;
                else ++t.noBetter;
                // A press moves the point by the view's scale times a constant (0x52a5e0): the view is zoomed in only when its step is too coarse.
                const auto zoom = [&] {
                    if (zoomed_) return false;
                    zoomed_ = true;
                    t.best = 1e9f, t.noBetter = 0;
                    t.ph = Ph::ProbeF;
                    if (!pls(X(xZoomIn), 100, 8)) EndTarget(false, "time");
                    return true;
                };
                if (!done && t.noBetter >= 3 && zoom()) return;
                // Nothing better in three moves: the step the camera takes is as near as it gets.
                if (!done && t.noBetter >= 3 && d <= std::max(2.5f * g.tol, g.tol + 4.f)) done = true;
                int na = 0, nb = 0;
                if (!done) {
                    if (++t.iter > 24) return EndTarget(false, "no-converge");
                    const float det = t.fx * t.rz - t.fz * t.rx;
                    if (std::fabs(det) < 1e-6f) return EndTarget(false, "no-effect");
                    na = static_cast<int>(std::lround((ex * t.rz - ez * t.rx) / det));
                    nb = static_cast<int>(std::lround((t.fx * ez - t.fz * ex) / det));
                    na = std::clamp(na, -600, 600), nb = std::clamp(nb, -600, 600);
                    if (!na && !nb && zoom()) return;
                    if (!na && !nb) done = true;   // nearer than half a tick of travel
                    Note(io, "target steer %d: miss %.2f (%.1f, %.1f) moves fwd %d right %d, per tick f(%.2f,%.2f) r(%.2f,%.2f)", t.iter, d, ex, ez, na, nb, t.fx, t.fz, t.rx, t.rz);
                }
                if (done) {
                    if (g.ytol > 0 && std::fabs(p.y - g.p.y) > g.ytol) return EndTarget(false, "hidden");
                    if (!g.commit) return EndTarget(true, "");
                    t.ph = Ph::Fire1;
                    return;
                }
                // both axes at once: a far point costs its longer axis, not the sum
                t.px = p.x, t.pz = p.z;
                t.ph = na && nb ? Ph::Steer : na ? Ph::SteerFRead : Ph::SteerRRead;
                t.moved = std::abs(na ? na : nb), t.sgn = (na ? na : nb) > 0 ? 1 : -1;
                if (na && !pls(na > 0 ? X(xFwd) : X(xBack), std::abs(na), 5)) return EndTarget(false, "time");
                if (nb && !pls(nb > 0 ? X(xRight) : X(xLeft), std::abs(nb), 5)) return EndTarget(false, "time");
                return;
            }
            case Ph::SteerFRead:
            case Ph::SteerRRead: {
                V3 p;
                if (!point(&p)) return EndTarget(false, "no-target");
                const bool fwd = t.ph == Ph::SteerFRead;
                if (t.moved >= 4) {   // what a press along one axis really moved: the next one is sized by it
                    const float dx = (p.x - t.px) / static_cast<float>(t.moved * t.sgn), dz = (p.z - t.pz) / static_cast<float>(t.moved * t.sgn);
                    if (Len2(dx, dz) > 1e-3f) (fwd ? t.fx : t.rx) = dx, (fwd ? t.fz : t.rz) = dz;
                }
                t.ph = Ph::Steer;
                return;
            }
            case Ph::Fire1:
                if (!pls(kFire, 5, 1)) return EndTarget(false, "time");
                if (t.item == Item::Homing) {   // the lock; the launch comes after the view is left
                    t.need = 50;
                    t.ph = Ph::HomLeave;
                } else if (t.item == Item::Super) {
                    t.tries = 0;
                    t.ph = Ph::PlaneWait;
                } else {
                    t.need = 8;
                    t.ph = Ph::Done;
                }
                return;
            case Ph::HomLeave:
                if (!pls(X(xBlimp), 3, 50)) return EndTarget(false, "time");
                ViewReset();
                t.ph = Ph::HomLaunch;
                return;
            case Ph::HomLaunch:
                if (!pls(kFire, 40, 10)) return EndTarget(false, "time");
                t.ph = Ph::Done;
                return;
            case Ph::PlaneWait: {
                PlaneInfo pl;
                if (!io.Plane(&pl)) {
                    if (++t.tries > 400) return EndTarget(false, "no-plane");
                    return;
                }
                if (pl.state >= 2 || (t.dropped > 0 && pl.left <= 0)) {
                    if (!t.dropped) return EndTarget(false, "missed");
                    t.need = 10;
                    t.ph = Ph::Done;
                    return;
                }
                if (pl.state != 1) {
                    if (tick_ % 25 == 0) Note(io, "target plane state %d pos (%.1f, %.1f, %.1f) vel (%.2f, %.2f) left %d", pl.state, pl.pos.x, pl.pos.y, pl.pos.z, pl.vel.x, pl.vel.z, pl.left);
                    return;
                }
                const float n = Len2(pl.vel.x, pl.vel.z);
                if (n < 1e-6f) return;
                const float ahead = ((g.p.x - pl.pos.x) * pl.vel.x + (g.p.z - pl.pos.z) * pl.vel.z) / n;
                if (t.hasPrev) t.adv = t.adv == 0 ? t.prevAhead - ahead : 0.8f * t.adv + 0.2f * (t.prevAhead - ahead);
                t.hasPrev = true;
                t.prevAhead = ahead;
                const int bombs = std::clamp(g.bombs, 1, 3);
                if (t.dropped < bombs && (t.dropped == 0 || tick_ - t.lastDrop >= static_cast<uint32_t>(kDropTicks))) {
                    // each drop lands a plane's length of travel apart; the run is centred on the point
                    const float gap = t.adv * kDropTicks;
                    const float at = kLead + gap * (static_cast<float>(bombs - 1) / 2.f - static_cast<float>(t.dropped));
                    if (ahead <= at) {
                        Note(io, "target drop %d: ahead %.1f adv %.2f gap %.1f at %.1f plane (%.1f, %.1f, %.1f) state %d left %d point (%.1f, %.1f)", t.dropped + 1, ahead, t.adv, gap, at, pl.pos.x, pl.pos.y, pl.pos.z, pl.state, pl.left, g.p.x, g.p.z);
                        if (!pls(kFire, 3, 1)) return EndTarget(false, "time");
                        ++t.dropped;
                        t.lastDrop = tick_;
                        if (t.dropped >= bombs) {
                            t.need = 40;
                            t.ph = Ph::Done;
                        }
                    }
                }
                return;
            }
            case Ph::AimInit: {   // Sniper Rifle and Binoculars: the worm's own aim, no cursor
                V3 w;
                if (!io.WormPos(&w)) return EndTarget(false, "no-worm");
                const float dx = g.p.x - w.x, dz = g.p.z - w.z, dy = g.p.y - (w.y + g.eye), h = Len2(dx, dz);
                if (h < 2.f) return EndTarget(false, "too-close");
                t.yaw = std::atan2(dx, dz);
                t.pitch = std::atan2(dy, h);
                if (std::fabs(t.pitch) > 1.5f) return EndTarget(false, "unreachable-angle");
                if (t.item == Item::Bino && !pls(X(xFirst), kAimTicks + 80, 10)) return EndTarget(false, "time");   // first person turns the worm
                t.ph = Ph::AimRun;
                return;
            }
            case Ph::AimRun: {
                AimGoal ag;
                ag.hasPitch = ag.hasYaw = true;
                ag.pitch = t.pitch, ag.yaw = t.yaw, ag.tol = g.tol;
                ag.gun = t.item == Item::Sniper;
                if (aim_.id) Finish(aim_.id, aim_.call, false, "replaced", 0);
                aim_ = Aim{};
                aim_.id = -1;
                aim_.call = "target";
                aim_.goal = ag;
                aimOk_ = false;
                aimWhy_ = "";
                t.ph = Ph::AimWait;
                return;
            }
            case Ph::AimWait: {
                if (aim_.id) return;
                if (!aimOk_) return EndTarget(false, aimWhy_ && *aimWhy_ ? aimWhy_ : "no-effect");
                float p = 0, y = 0;
                const bool seen = io.Attitude(&p, &y);
                if (t.item == Item::Sniper) AddWobble(io, &p, &y);
                if (seen) t.err = std::max(std::fabs(t.pitch - p), std::fabs(Wrap(t.yaw - y)));
                if (t.item == Item::Sniper && t.err > 1.5f * g.tol && ++t.tries <= 20) return void(t.ph = Ph::AimRun);   // the wobble took it off again
                Note(io, "target scope aim off %.4f after %d tries, wanted pitch %.4f yaw %.4f", t.err, t.tries, t.pitch, t.yaw);
                if (!g.commit) return EndTarget(true, "");
                if (!pls(kFire, 5, 8)) return EndTarget(false, "time");
                t.ph = Ph::Done;
                return;
            }
            case Ph::Done: {
                V3 c;
                if (t.item != Item::Sniper && t.item != Item::Bino && g.commit && io.Var("Payload.Target", &c)) {
                    t.hasAt = true;
                    t.at = c;
                    float sx = 0, sz = 0;
                    bool ok = false;
                    if (g.weapon == 4) {
                        const float h = look(&ok);   // the committed point carries the Airstrike's shift
                        if (ok) sx = kAirShift * std::sin(h), sz = kAirShift * std::cos(h);
                    }
                    t.err = Len2(c.x - sx - g.p.x, c.z - sz - g.p.z);
                }
                return EndTarget(true, "");
            }
        }
    }

    // ------------------------------------------------------------ the girder job
    // A failure leaves the kit up, so another girder() can follow at once: after Girder.Cancel the worm still holds item 34 but has no kit.
    enum class Gp : uint8_t { Wait, Basis, BasisRead, Move, MoveH, MoveRead, PlaceWait };
    struct Gird {
        int id = 0;
        GirderGoal g;
        Gp ph = Gp::Wait;
        bool started = false, snapped = false, haveBasis = false, flip = false, fresh = false;
        uint32_t began = 0, placedAt = 0;
        int quiet = 0, need = 8, iter = 0, stall = 0, probe = 0, steps = 0, nf = 0, nr = 0;
        double placed0 = 0;
        V3 p0, pos;
        float lx = 0, lz = 0, sx = 0, sz = 0, lastH = 0, err = -1, lastErr = 1e9f;
        int rebased = 0, flat = 0;
    };
    // whole steps toward a miss: one only when it is more than half a step (so a miss of exactly half does not flip between two points)
    static int Steps(float miss) {
        const int n = static_cast<int>(std::floor(std::fabs(miss) / kGirderStep + 0.49f));
        return miss < 0 ? -n : n;
    }
    static int GirderTicks(int steps) { return std::max(2, 4 * steps - 2); }   // the kit moves at once, then every 4 ticks

    void EndGirder(bool ok, const char* why) {
        Gird& t = gird_;
        Result r;
        r.id = t.id;
        r.call = "girder";
        r.ok = ok;
        r.why = ok ? "" : why;
        r.tick = tick_;
        r.ticks = static_cast<int>(tick_ - t.began);
        r.hasAt = true;
        r.at = t.pos;
        r.err = t.err;
        r.snapped = t.snapped;
        r.steps = t.steps;
        if (r.id > 0) results.push_back(r);
        gird_ = Gird{};
    }
    void StepGirder(Io& io) {
        Gird& t = gird_;
        if (!t.started) {
            t.started = true;
            t.began = tick_;
        }
        if (tick_ - t.began > static_cast<uint32_t>(kGirderTicks)) return EndGirder(false, "timeout");
        if (Internal()) {
            t.quiet = 0;
            return;
        }
        if (t.quiet < t.need) {
            ++t.quiet;
            return;
        }
        const auto pls = [&](int input, int ticks, int need) {
            if (!Pls(input, ticks)) return false;
            t.quiet = 0;
            t.need = need;
            return true;
        };
        const auto pos = [&](V3* p) { return io.Var("Girder.Position", p) && std::isfinite(p->x) && std::isfinite(p->z); };
        switch (t.ph) {
            case Gp::Wait:   // the kit is up a few ticks after the pick
                if (!pos(&t.pos) || !io.Num("Girder.TotalNumberPlaced", &t.placed0)) return EndGirder(false, "no-kit");
                t.ph = Gp::Basis;
                t.probe = 0;
                t.flip = false;
                return;
            case Gp::Basis: {   // the move axes follow the camera: measured with one step forward and one right
                if (!pos(&t.p0)) return EndGirder(false, "no-kit");
                const int in = t.probe == 0 ? (t.flip ? X(xGBack) : X(xGFwd)) : (t.flip ? X(xGLeft) : X(xGRight));
                if (!pls(in, 2, 6)) return EndGirder(false, "time");
                t.ph = Gp::BasisRead;
                return;
            }
            case Gp::BasisRead: {
                if (!pos(&t.pos)) return EndGirder(false, "no-kit");
                float dx = t.pos.x - t.p0.x, dz = t.pos.z - t.p0.z;
                const float n = Len2(dx, dz);
                if (n < 2.f) {   // land in the way, or a clamp: the other way
                    if (!t.flip) {
                        t.flip = true;
                        t.ph = Gp::Basis;
                        return;
                    }
                    return EndGirder(false, "blocked");
                }
                dx /= n, dz /= n;
                if (t.flip) dx = -dx, dz = -dz;
                (t.probe == 0 ? t.lx : t.sx) = dx;
                (t.probe == 0 ? t.lz : t.sz) = dz;
                t.flip = false;
                if (t.probe == 0) {
                    t.probe = 1;
                    t.ph = Gp::Basis;
                } else {
                    t.haveBasis = t.fresh = true;
                    t.ph = Gp::Move;
                }
                return;
            }
            case Gp::Move: {
                if (!pos(&t.pos)) return EndGirder(false, "no-kit");
                if (!t.haveBasis) {
                    t.probe = 0;
                    t.ph = Gp::Basis;
                    return;
                }
                const float ex = t.g.p.x - t.pos.x, ey = t.g.p.y - t.pos.y, ez = t.g.p.z - t.pos.z;
                t.err = std::sqrt(ex * ex + ey * ey + ez * ez);
                const float h = Len2(ex, ez);
                // the camera follows a long move and turns the axes: measure again when the last round missed by a lot
                if (t.iter > 0 && !t.fresh && h > 20.f && h > 0.5f * t.lastH && t.rebased < 3) {
                    ++t.rebased;
                    t.haveBasis = false;
                    return;
                }
                t.lastH = h;
                // three rounds in a row that got no nearer: something is in the way
                t.flat = t.err < t.lastErr - 1.f ? 0 : t.flat + 1;
                t.lastErr = t.err;
                if (t.flat >= 3 && t.iter > 0) return EndGirder(false, "blocked");
                t.nf = Steps(ex * t.lx + ez * t.lz);
                t.nr = Steps(ex * t.sx + ez * t.sz);
                const int ny = Steps(ey);
#ifdef PILOT_TRACE
                std::printf("G pos %.1f %.1f %.1f err %.1f nf %d nr %d ny %d look %.2f %.2f side %.2f %.2f\n", t.pos.x, t.pos.y, t.pos.z, t.err, t.nf, t.nr, ny, t.lx, t.lz, t.sx, t.sz);
#endif
                if (!t.nf && !t.nr && !ny) {   // on the step grid's nearest point: set it down
                    if (t.err > t.g.tol) return EndGirder(false, "off-grid");
                    if (!pls(X(xGPlace), 1, 3)) return EndGirder(false, "time");
                    t.placedAt = tick_;
                    t.ph = Gp::PlaceWait;
                    return;
                }
                if (++t.iter > 14) return EndGirder(false, "no-converge");
                t.p0 = t.pos;
                t.fresh = false;
                Note(io, "girder round %d: ghost (%.1f, %.1f, %.1f) miss %.2f steps fwd %d right %d up %d", t.iter, t.pos.x, t.pos.y, t.pos.z, t.err, t.nf, t.nr, ny);
                t.steps += std::abs(t.nf) + std::abs(t.nr) + std::abs(ny);
                if (ny) {   // up or down first: out of the land before travelling
                    if (!pls(ny > 0 ? X(xGRaise) : X(xGLower), GirderTicks(std::abs(ny)), 6)) return EndGirder(false, "time");
                }
                t.ph = Gp::MoveH;
                return;
            }
            case Gp::MoveH: {
                bool any = false;
                if (t.nf) {
                    if (!pls(t.nf > 0 ? X(xGFwd) : X(xGBack), GirderTicks(std::abs(t.nf)), 6)) return EndGirder(false, "time");
                    any = true;
                }
                if (t.nr) {
                    if (!pls(t.nr > 0 ? X(xGRight) : X(xGLeft), GirderTicks(std::abs(t.nr)), 6)) return EndGirder(false, "time");
                    any = true;
                }
                (void)any;
                t.ph = Gp::MoveRead;
                return;
            }
            case Gp::MoveRead: {
                V3 p;
                if (!pos(&p)) return EndGirder(false, "no-kit");
                const float moved = std::sqrt((p.x - t.p0.x) * (p.x - t.p0.x) + (p.y - t.p0.y) * (p.y - t.p0.y) + (p.z - t.p0.z) * (p.z - t.p0.z));
                if (moved < 1.f) {
                    if (++t.stall >= 2) {
                        t.pos = p;
                        return EndGirder(false, "blocked");
                    }
                } else {
                    t.stall = 0;
                }
                t.ph = Gp::Move;
                return;
            }
            case Gp::PlaceWait: {
                double n = 0;
                if (io.Num("Girder.TotalNumberPlaced", &n) && n > t.placed0 + 0.5) return EndGirder(true, "");
                if (tick_ - t.placedAt > static_cast<uint32_t>(kPlaceTicks)) return EndGirder(false, "overlap");   // the box touches land or an object
                return;
            }
        }
    }

    std::vector<Hold> holds_;
    Aim aim_;
    Tgt tgt_;
    Gird gird_;
    bool blimp_ = false, prepared_ = false, zoomed_ = false, aimOk_ = false;
    const char* aimWhy_ = "";
    int msLeft_ = -1;
    Sel sel_, skip_;
    SetJob set_;
    Seq seq_;
    int taken_ = -1;   // the item last taken in this turn
    int next_ = 0;
    uint32_t tick_ = 0;
};

}  // namespace melange::pilot
