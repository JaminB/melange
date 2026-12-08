// Offline self-test of wum.pilot's game-free part (pilot/logic.h): the gate, the signal gate, the input lock, and the Runner
// over a fake worm: tick-exact holds, the turn's end, the aim loop and the weapon picks.
#include <cstdio>
#include <string>
#include <vector>

#include "pilot/logic.h"

namespace {
namespace pl = melange::pilot;
using pl::Why;

int g_checks = 0, g_failed = 0;
void Check(bool ok, const char* what, const std::string& got = {}) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s%s%s\n", what, got.empty() ? "" : " -> ", got.c_str());
}

pl::GateIn Good(bool online = true) {
    pl::GateIn g;
    g.roster = g.clock = g.local = g.window = g.computer = true;
    g.online = online;
    g.inputOff = false;
    g.phase = pl::Phase::Play;
    return g;
}

void TestGate() {
    using pl::Need;
    const auto play = [](const pl::GateIn& g) { return pl::Gate(g, Need::Play); };
    Check(play(Good()) == Why::Ok && play(Good(false)) == Why::Ok, "gate: an AI turn this machine plays, online and offline");
    Check(play(pl::GateIn{}) == Why::NoRoster, "gate: nothing known is refused");
    pl::GateIn g = Good();
    g.roster = false;
    Check(play(g) == Why::NoRoster, "gate: no roster");
    g = Good(), g.replay = true;
    Check(play(g) == Why::Replay, "gate: a replay");
    for (int k = 0; k < 3; ++k) {
        g = Good();
        (k == 0 ? g.paused : k == 1 ? g.held : g.clock) = k != 2;
        Check(play(g) == Why::Paused, "gate: paused, turn-held, clock 0");
        g.local = g.computer = false;
        Check(play(g) == (k == 0 ? Why::NotOwner : Why::Paused), "gate: a held turn start says paused whoever's turn it was");
    }
    g = Good(), g.computer = false;
    Check(play(g) == Why::NotOwner, "gate: a human's turn");
    g = Good(), g.local = false;
    Check(play(g) == Why::NotOwner, "gate: another machine's AI team");
    g = Good(false), g.local = false;
    Check(play(g) == Why::Ok, "gate: offline nothing is remote");
    g = Good(), g.stock = true;
    Check(play(g) == Why::Fallback, "gate: the fallback plays");
    g = Good(), g.menu = true;
    Check(play(g) == Why::Menu, "gate: a menu");
    g = Good(), g.inputOff = true;
    Check(play(g) == Why::Phase && !pl::CanSend(g), "gate: after Net.DisableAllInput or the turn's end");
    g = Good(), g.window = false;
    Check(play(g) == Why::Phase && !pl::CanSend(g), "gate: the engine's send window is shut");
    g = Good(false), g.window = false;
    Check(play(g) == Why::Ok, "gate: there is no window offline");
    const struct {
        pl::Phase p;
        bool play, move, intro;
    } kPhases[] = {{pl::Phase::None, false, false, false}, {pl::Phase::Intro, false, false, true}, {pl::Phase::Play, true, true, false},
                   {pl::Phase::Retreat, false, true, false}, {pl::Phase::Settle, false, false, false}};
    for (const auto& x : kPhases) {
        g = Good(), g.phase = x.p;
        Check((pl::Gate(g, Need::Play) == Why::Ok) == x.play && (pl::Gate(g, Need::PlayOrRetreat) == Why::Ok) == x.move &&
                  (pl::Gate(g, Need::Intro) == Why::Ok) == x.intro,
              "gate: phases");
    }
}

void TestSignalAndLock() {
    pl::GateIn g = Good();
    Check(pl::SignalGate(g), "signal: its AI turn");
    g.computer = false;
    Check(pl::SignalGate(g), "signal: its human turn");
    g = Good(), g.stock = g.menu = true, g.phase = pl::Phase::Intro;
    Check(pl::SignalGate(g), "signal: its fallback turn, a menu, the intro");
    g = Good(), g.local = false;
    Check(!pl::SignalGate(g), "signal: never in another machine's turn");
    g = Good(), g.window = false;
    Check(!pl::SignalGate(g), "signal: never while the window is shut");
    g = Good(), g.inputOff = true;
    Check(!pl::SignalGate(g), "signal: never after the turn's input is off");
    g = Good(), g.held = true;
    Check(!pl::SignalGate(g), "signal: not in a held turn start");
    g = Good(), g.replay = true;
    Check(!pl::SignalGate(g), "signal: not in a replay");

    g = Good();
    Check(pl::LockOn(g, true) && !pl::LockOn(g, false), "lock: an AI turn, only while it runs");
    g.stock = true, g.inputOff = true, g.phase = pl::Phase::Settle;
    Check(pl::LockOn(g, true), "lock: a fallback turn and the settle too");
    g = Good(), g.local = false;
    Check(!pl::LockOn(g, true), "lock: not for another machine's AI team");
    g = Good(), g.computer = false;
    Check(!pl::LockOn(g, true), "lock: not in a person's turn");
    g = Good(), g.replay = true;
    Check(!pl::LockOn(g, true), "lock: not in a replay");
}

// A worm whose inputs apply `lag` ticks after the post.
struct Fake final : pl::Io {
    struct Ev {
        uint32_t tick;
        int input;
        bool down;
    };
    std::vector<Ev> ev;
    struct Move {
        uint32_t at;
        int dx, dy;
    };
    std::vector<Move> moves;
    uint32_t now = 0;
    float pitch = 0, yaw = 0, scale = 1;
    int weapon = 1, next = 0, selects = 0, mice = 0;
    uint32_t nextAt = 0;
    bool deaf = false, fail = false;
    bool gone = false;                  // the rope or flyer is not there
    int value = 3, valueMax = 5, presses = 0, accepts = 0;   // a setting a key cycles
    std::vector<uint32_t> cycles;
    bool Gone(int in) override { return gone && (pl::IsRope(in) || pl::IsFly(in)); }
    int Value(pl::Set) override { return value; }
    bool Press(pl::Set what, int want, bool accept) override {
        ++presses;
        if (accept) return ++accepts, true;
        if (what == pl::Set::Fuse) {
            if (!deaf) value = want;
        } else {
            cycles.push_back(now + 2);
        }
        return true;
    }
    bool Button(int in, bool down) override {
        if (fail) return false;
        ev.push_back({now, in, down});
        return true;
    }
    bool Mouse(int dx, int dy) override {
        ++mice;
        moves.push_back({now + 1, dx, dy});
        return true;
    }
    bool Select(int w) override {
        ++selects;
        next = w;
        nextAt = now + 4;
        return true;
    }
    bool Has(int w) override { return weapon == w; }
    bool Attitude(float* p, float* y) override {
        *p = pitch;
        *y = yaw;
        return true;
    }
    void Apply() {
        for (const uint32_t c : cycles)
            if (c == now && !deaf) value = value % valueMax + 1;
        if (next && now >= nextAt && !deaf) weapon = next, next = 0;
        int dx = 0;
        for (const Move& m : moves)
            if (m.at == now && !deaf) {
                pitch = std::clamp(pitch - 0.002f * scale * static_cast<float>(m.dy), -1.5708f, 1.5708f);
                dx = m.dx;   // only the last one of a tick turns the worm
            }
        yaw -= 0.002f * scale * static_cast<float>(dx);
    }
};

struct Rig {
    pl::Runner r;
    Fake io;
    uint32_t t = 100;
    void Step(int n = 1, Why why = Why::Ok, bool send = true, int left = -1) {
        while (n-- > 0) {
            io.now = ++t;
            io.Apply();
            r.Tick(t, why, send, left, io);
        }
    }
    const pl::Result* Find(int id) {
        for (const pl::Result& x : r.results)
            if (x.id == id) return &x;
        return nullptr;
    }
};

void TestHolds() {
    {
        Rig g;
        const int id = g.r.StartFire(37);
        g.Step(60);
        Check(g.io.ev.size() == 2 && g.io.ev[0].down && !g.io.ev[1].down && g.io.ev[1].tick - g.io.ev[0].tick == 37, "hold: fire is let go on the planned tick");
        const pl::Result* x = g.Find(id);
        Check(x && x->ok && x->ticks == 37 && std::string(x->call) == "fire", "hold: its result");
        Check(!g.r.Busy() && g.r.results.size() == 1, "hold: nothing is left");
    }
    {
        Rig g;
        g.r.StartHold({0, 4}, 5);
        g.Step();
        Check(g.r.Busy() && !g.r.Firing() && g.io.ev.size() == 2, "hold: two inputs go down together");
        g.Step(3, Why::Menu);
        Check(g.io.ev.size() == 4 && !g.r.Busy(), "hold: a menu lets the keys go");
        Check(g.r.results.size() == 1 && !g.r.results[0].ok && std::string(g.r.results[0].why) == "menu", "hold: one result for the call");
    }
    {
        Rig g;
        g.r.StartHold({0}, 500);
        g.Step(10, Why::Ok, true, 400);
        Check(g.io.ev.size() == 1, "hold: down while there is time");
        g.Step(1, Why::Ok, true, 100);
        Check(g.io.ev.size() == 2 && !g.io.ev[1].down, "hold: let go just before the turn's time is up");
        Check(g.r.results.size() == 1 && std::string(g.r.results[0].why) == "time", "hold: says why");
    }
    {
        Rig g;
        g.r.StartHold({0}, 500);
        g.Step(5);
        g.Step(5, Why::Phase, false);
        Check(g.io.ev.size() == 1, "hold: nothing is posted once the engine does not send");
        Check(g.r.Abandon("turn-ended") == 1 && !g.r.Busy(), "hold: the turn's end forgets the key that was down");
        g.Step(5);
        Check(g.io.ev.size() == 1, "hold: and it is not let go in the next turn either");
    }
    {
        Rig g;
        const int a = g.r.StartHold({0}, 50);
        g.Step(10);
        const int b = g.r.StartHold({0}, 20);
        g.Step(60);
        Check(g.io.ev.size() == 2 && g.io.ev[1].tick - g.io.ev[0].tick == 30, "hold: a second hold of a held input moves its end");
        const pl::Result *x = g.Find(a), *y = g.Find(b);
        Check(x && !x->ok && std::string(x->why) == "replaced" && y && y->ok, "hold: the first one was replaced");
    }
    {
        Rig g;
        g.r.StartHold({4}, 50);
        g.Step(5);
        g.r.Cancel("cancelled");
        g.r.StartHold({4}, 3);
        g.Step(10);
        Check(g.io.ev.size() == 4 && !g.io.ev[1].down && g.io.ev[2].down && g.io.ev[1].tick == g.io.ev[2].tick && g.io.ev[3].tick - g.io.ev[2].tick == 3,
              "hold: cancel and press again: let go first, then down");
    }
    {
        Rig g;
        g.r.StartFire(5);
        g.r.Cancel("cancelled");
        g.Step(5);
        Check(g.io.ev.empty() && !g.r.Busy(), "hold: cancelled before its first tick, nothing is posted");
    }
    Check(pl::Runner::Grant(100, -1) == 100 && pl::Runner::Grant(100, 5000) == 100 && pl::Runner::Grant(100, 1200) == 50 &&
              pl::Runner::Grant(100, 200) == 0 && pl::Runner::Grant(100, 0) == 0,
          "hold: never past the turn's time less the margin");
    Check(pl::InputOf("MoveForward") == 0 && pl::InputOf("Input.JumpBack") == 5 && pl::InputOf("Fire") < 0 && pl::InputOf("moveforward") < 0 &&
              pl::InputOf("OpenPanel") < 0,
          "hold: the inputs it takes");
}

void TestAim() {
    const struct {
        float p, y, scale;
    } kCases[] = {{0.7f, 0.f, 1.f}, {-1.2f, 3.f, 1.f}, {0.333f, -9.f, 1.f}, {1.0f, 1.f, 2.f}, {-0.4f, 0.5f, 0.35f}, {0.001f, 0.001f, 1.f}};
    for (const auto& k : kCases) {
        Rig g;
        g.io.scale = k.scale;
        pl::AimGoal a;
        a.hasPitch = a.hasYaw = true;
        a.pitch = k.p;
        a.yaw = k.y;
        const int id = g.r.StartAim(a, "aim");
        g.Step(240);
        const pl::Result* x = g.Find(id);
        Check(x && x->ok && std::fabs(g.io.pitch - k.p) < 0.003f && std::fabs(pl::Wrap(g.io.yaw - k.y)) < 0.003f, "aim: gets there",
              std::to_string(g.io.pitch) + " " + std::to_string(g.io.yaw) + (x ? x->why : " no result"));
    }
    {
        Rig g;
        g.io.deaf = true;
        pl::AimGoal a;
        a.hasPitch = true;
        a.pitch = 0.5f;
        const int id = g.r.StartAim(a, "aim");
        g.Step(300);
        const pl::Result* x = g.Find(id);
        Check(x && !x->ok && std::string(x->why) == "no-effect", "aim: a worm that does not turn");
    }
    {
        Rig g;
        pl::AimGoal a;
        a.hasYaw = true;
        a.yaw = 1;
        const int id = g.r.StartAim(a, "face");
        g.Step(3);
        a.yaw = -1;
        const int id2 = g.r.StartAim(a, "face");
        g.Step(100);
        Check(g.Find(id) && std::string(g.Find(id)->why) == "replaced" && g.Find(id2) && g.Find(id2)->ok, "aim: the newest goal wins");
        Check(g.io.pitch == 0, "face: leaves the pitch");
    }
    {
        Rig g;
        pl::AimGoal a;
        a.hasYaw = true;
        a.yaw = 2;
        g.r.StartAim(a, "face");
        g.Step(4);
        const int n = g.io.mice;
        g.Step(50, Why::Phase);
        Check(g.io.mice == n && !g.r.Busy(), "aim: stops with the gate");
    }
}

void TestSelect() {
    {
        Rig g;
        const int id = g.r.StartSelect(7);
        g.Step(20);
        Check(g.io.weapon == 7 && g.io.selects == 1 && g.Find(id) && g.Find(id)->ok, "select: posted once, done when held");
        const int again = g.r.StartSelect(7);
        g.Step(2);
        Check(g.io.selects == 1 && g.Find(again) && g.Find(again)->ok, "select: a weapon held already is not posted");
    }
    {
        Rig g;
        g.io.deaf = true;
        const int id = g.r.StartSelect(7);
        g.Step(80);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "not-taken" && g.io.selects == 1, "select: not taken");
    }
    for (int held : {1, 38}) {
        Rig g;
        g.io.weapon = held;
        const int id = g.r.StartSkip(38);
        Check(g.r.Skipping(), "skip: is on");
        g.Step(40);
        Check(g.io.ev.size() == 2 && g.io.ev[0].input == pl::kFire && g.io.ev[1].tick - g.io.ev[0].tick == pl::kTapTicks && g.io.selects == 1 && g.Find(id) &&
                  g.Find(id)->ok && std::string(g.Find(id)->call) == "skip",
              "skip: takes it, then taps fire");
        Check(!g.r.Skipping() && !g.r.Busy(), "skip: is over");
    }
}

void TestExt() {
    using pl::Set;
    Check(pl::InputOf("RopeShorten") >= 0 && pl::InputOf("Input.Jump") == pl::InputOf("Jump") && pl::InputOf("Fire") < 0, "inputs: names");
    Check(std::string(pl::InputMsg(pl::InputOf("FlyClimb"), true)) == "Fly.Pitch.Down.Pressed" &&
              std::string(pl::InputMsg(pl::InputOf("RopeForward"), false)) == "NinjaRope.SwingForward.Off" &&
              std::string(pl::InputMsg(pl::InputOf("JetForward"), true)) == "Input.Jetpack.ForwardPressed" &&
              std::string(pl::InputMsg(pl::InputOf("Jump"), false)) == "Input.JumpReleased" && std::string(pl::InputMsg(pl::kFire, true)) == "Input.FirePressed",
          "inputs: the engine's messages");
    pl::GateIn s = Good();
    s.phase = pl::Phase::Settle, s.steer = true;
    Check(pl::Gate(s, pl::Need::PlayOrRetreat) == Why::Ok && pl::Gate(s, pl::Need::Play) == Why::Phase, "gate: the settle, while a walker or flyer lives");
    s.inputOff = true;
    Check(pl::Gate(s, pl::Need::PlayOrRetreat) == Why::Phase, "gate: not after the input is off");
    for (const Set what : {Set::Fuse, Set::Herd}) {
        Rig g;
        const int id = g.r.StartSet(what, 2);
        g.Step(40);
        Check(g.io.value == 2 && g.io.presses == (what == Set::Fuse ? 1 : 4) && g.io.accepts == 0 && g.Find(id) && g.Find(id)->ok && !g.r.Busy(), "set: fuse at once, herd by cycling");
    }
    {
        Rig g;
        const int id = g.r.StartSet(Set::Fuse, 3);
        g.Step(2);
        Check(g.io.presses == 0 && g.Find(id) && g.Find(id)->ok, "set: there already");
    }
    {
        Rig g;
        const int id = g.r.StartSet(Set::Worm, 5);
        g.Step(40);
        Check(g.io.value == 5 && g.io.presses == 3 && g.io.accepts == 1 && g.Find(id) && g.Find(id)->ok && std::string(g.Find(id)->call) == "selectWorm", "set: a worm is cycled to, then taken");
    }
    {
        Rig g;
        g.io.deaf = true;
        const int id = g.r.StartSet(Set::Herd, 1);
        g.Step(400);
        Check(g.io.presses == pl::kSetTries && g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "not-taken", "set: given up without effect");
    }
    {
        Rig g;
        const int id = g.r.StartSet(Set::Worm, 99);
        g.Step(2000);
        Check(g.Find(id) && !g.Find(id)->ok && !g.r.Busy(), "set: a worm that never comes up");
    }
    const int util = pl::InputOf("FireUtil"), fwd = pl::InputOf("RopeForward");
    {
        std::vector<pl::SeqStep> bad = {{util, 0, 5}, {util, 5, 3}};
        Check(*pl::CheckSteps(bad), "sequence: no tick between two presses");
        bad = {{util, 0, 0}};
        Check(*pl::CheckSteps(bad), "sequence: an empty press");
        bad = {{util, 2990, 20}};
        Check(*pl::CheckSteps(bad), "sequence: too long");
        bad.clear();
        Check(*pl::CheckSteps(bad), "sequence: no steps");
    }
    {
        Rig g;
        std::vector<pl::SeqStep> st = {{pl::kFire, 60, 3}, {util, 0, 3}, {fwd, 20, 30}, {util, 4, 3}};
        Check(!*pl::CheckSteps(st), "sequence: its steps");
        const int id = g.r.StartSequence(st);
        Check(g.r.Firing() && g.r.SeqUses(fwd) && g.r.Busy(), "sequence: is on");
        g.Step(100);
        const std::vector<std::pair<uint32_t, int>> want = {{0, util}, {3, util}, {4, util}, {7, util}, {20, fwd}, {50, fwd}, {60, pl::kFire}, {63, pl::kFire}};
        bool same = g.io.ev.size() == want.size();
        for (size_t i = 0; same && i < want.size(); ++i) same = g.io.ev[i].tick - g.io.ev[0].tick == want[i].first && g.io.ev[i].input == want[i].second && g.io.ev[i].down == (i % 2 == 0);
        Check(same, "sequence: every key on its tick");
        Check(g.Find(id) && g.Find(id)->ok && g.Find(id)->ticks == 63 && !g.r.Busy() && !g.r.Firing(), "sequence: its result");
    }
    {
        Rig g;
        const int id = g.r.StartSequence({{fwd, 0, 100}, {util, 50, 3}});
        g.Step(10);
        g.Step(1, Why::Menu);
        Check(g.io.ev.size() == 2 && !g.io.ev[1].down && !g.r.Busy() && g.Find(id) && std::string(g.Find(id)->why) == "menu", "sequence: cancelled, its key is let go");
        g.Step(100);
        Check(g.io.ev.size() == 2, "sequence: nothing after it");
    }
    {
        Rig g;
        g.r.StartSequence({{fwd, 0, 100}});
        g.Step(5);
        Check(g.r.Abandon("turn-ended") == 1 && !g.r.Busy(), "sequence: abandoned with a key down");
    }
    {
        Rig g;
        g.r.StartSequence({{fwd, 0, 100}, {util, 40, 3}});
        g.Step(10);
        g.io.gone = true;
        g.Step(60);
        Check(g.io.ev.size() == 4 && g.io.ev[1].input == fwd && !g.io.ev[1].down && g.io.ev[1].tick - g.io.ev[0].tick == 10 && g.io.ev[2].input == util, "sequence: a lost rope lets its key go, the rest plays");
    }
    {
        Rig g;
        const int id = g.r.StartHold({fwd}, 100);
        g.Step(10);
        g.io.gone = true;
        g.Step(3);
        Check(g.io.ev.size() == 2 && g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "gone", "hold: ends with the rope");
    }
}
}  // namespace

int main() {
    TestGate();
    TestSignalAndLock();
    TestHolds();
    TestAim();
    TestSelect();
    TestExt();
    std::printf("pilot_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
