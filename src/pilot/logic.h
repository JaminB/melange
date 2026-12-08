#pragma once
// wum.pilot without the game (Melange 0.21; docs/lua-api.md "wum.pilot"): who may act and when (Gate), and the Runner, which
// turns the calls into input posts, one sim tick (20 ms) at a time. pilot.cpp feeds both from the game, the self-test by hand.
#include <algorithm>
#include <cmath>
#include <cstdint>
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
inline int InputOf(const char* n) {
    if (std::strncmp(n, "Input.", 6) == 0) n += 6;
    for (int i = 0; i < kInputCount; ++i)
        if (std::strcmp(n, kInputs[i].name) == 0) return i;
    return -1;
}
inline const char* InputName(int i) { return i >= 0 && i < kInputCount ? kInputs[i].name : i == kFire ? "Fire" : "?"; }
inline const char* InputMsg(int i, bool down) {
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

struct Io {
    virtual bool Gone(int) { return false; }              // the rope or flyer that takes this input is not there
    virtual int Value(Set) { return -1; }                 // the setting now; -1 unknown
    virtual bool Press(Set, int /*want*/, bool /*accept*/) { return false; }  // one key press towards it; accept: takes the worm
    virtual bool Button(int input, bool down) = 0;        // <input>Pressed / Released, stamped for the next tick
    virtual bool Mouse(int dx, int dy) = 0;               // Input.AimMouse
    virtual bool Select(int weapon) = 0;                  // the weapon panel's pick
    virtual bool Has(int weapon) = 0;                     // the active worm holds it now
    virtual bool Attitude(float* pitch, float* yaw) = 0;  // of the active worm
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
};

struct AimGoal {
    bool hasPitch = false, hasYaw = false;
    float pitch = 0, yaw = 0, tol = 0.0015f;
};

class Runner {
public:
    // Ticks a hold may last with `msLeft` of the turn left (below 0: no limit known); 0: no time left.
    static int Grant(int ticks, int msLeft) {
        if (msLeft < 0) return ticks;
        return std::clamp((msLeft - kMarginMs) / kTickMs, 0, ticks);
    }

    bool Busy() const { return !holds_.empty() || aim_.id || sel_.id || skip_.id || set_.id || seq_.id; }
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
        aim_ = Aim{};
        sel_ = skip_ = Sel{};
    }
    // Nothing can be posted any more (the turn is over): forget the held keys too. The engine lets go of the worm's keys on
    // every machine when the next worm is activated (0x5aaac0). Returns how many were down.
    int Abandon(const char* why) {
        int n = 0;
        EachHeld([&](int, bool down) { n += down ? 1 : 0; });
        Cancel(why);
        holds_.clear();
        return n;
    }

    // One sim tick. `why`: the gate for new input; `send`: CanSend (a key can be let go); msLeft as in Grant.
    void Tick(uint32_t tick, Why why, bool send, int msLeft, Io& io) {
        tick_ = tick;
        if (why != Why::Ok && Busy()) Cancel(WhyName(why));
        if (!send) return;
        if (msLeft >= 0 && msLeft <= kReleaseMs && (!holds_.empty() || seq_.id)) Cancel("time");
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
        bool sent = false;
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
        if (id) results.push_back({id, call, ok, why, tick_, ticks});
    }

    void StepSelect(Sel& s, Io& io, const char* call) {
        if (!s.id) return;
        const bool skip = &s == &skip_;
        if ((s.sent || !skip) && io.Has(s.weapon)) {
            const int id = s.id;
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

    void StepAim(Io& io) {
        float pitch = 0, yaw = 0;
        Aim& a = aim_;
        if (!a.started) {
            a.started = true;
            a.began = tick_;
        }
        const auto end = [&](bool ok, const char* why) {
            Finish(a.id, a.call, ok, why, static_cast<int>(tick_ - a.began));
            aim_ = Aim{};
        };
        if (!io.Attitude(&pitch, &yaw)) return end(false, "no-worm");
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
            if (++a.settled >= 3) end(true, "");
            return;
        }
        if (tick_ - a.began > kAimTicks) return end(false, "timeout");
        // Nothing turns: the weapon is still being drawn, or it has no aim. Keep trying, but not for ever.
        if (a.deaf >= 40) return end(false, "no-effect");
        const int dx = std::fabs(ey) > a.goal.tol ? Counts(ey, a.gy) : 0, dy = std::fabs(ep) > a.goal.tol ? Counts(ep, a.gp) : 0;
        if (!dx && !dy) {   // inside half a count of the goal
            if (++a.settled >= 3) end(true, "");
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

    std::vector<Hold> holds_;
    Aim aim_;
    Sel sel_, skip_;
    SetJob set_;
    Seq seq_;
    int next_ = 0;
    uint32_t tick_ = 0;
};

}  // namespace melange::pilot
