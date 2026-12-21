// Offline self-test of wum.pilot's game-free part (pilot/logic.h): the gate, the signal gate, the input lock, and the Runner
// over a fake worm: tick-exact holds, the turn's end, the aim loop and the weapon picks.
#include <cmath>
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
    // The cursor world: a top-down view whose look-at point moves with the camera inputs, the plane, the girder kit.
    bool xdown[pl::kExtraCount] = {};
    bool fireDown = false;
    int blimps = 0, fires = 0, firstPerson = 0;
    float cx = 0, cz = 0, cyaw = 0, cspeed = 3.f, czoom = 1e9f, crot = 0.02f;   // look-at point, view yaw, units and radians per tick
    bool hasTarget = true;
    float surfaceY = 20;              // the height the cursor sees
    int weaponHeld = 0;
    bool planeOn = false;
    pl::PlaneInfo plane;
    float tgtx = 0, tgtz = 0;
    std::vector<float> drops;         // the plane's distance short of the point at each drop
    // girder
    bool kit = false;
    pl::V3 gpos{0, 100, 0}, wormPos{0, 0, 0};
    float gyaw = 0.4f;                // the kit's look direction
    double placed = 0;
    int gnext = 0;
    float drift = 0;                  // the view turns by this for every step
    float blockX = 1e9f;              // a wall: the ghost stops at this x
    bool Button(int in, bool down) override {
        if (fail) return false;
        ev.push_back({now, in, down});
        if (in >= pl::kExtraBase && in < pl::kExtraBase + pl::kExtraCount) {
            const int x = in - pl::kExtraBase;
            xdown[x] = down;
            if (down && x == pl::xBlimp) ++blimps;
            if (down && x == pl::xGPlace) {
                const bool ok = gpos.x < blockX - 20;
                if (ok) placed += 1;
            }
            if (down) {
                if (x == pl::xGFwd || x == pl::xGBack || x == pl::xGLeft || x == pl::xGRight || x == pl::xGRaise || x == pl::xGLower) gnext = 0;
            }
        }
        if (in == pl::kFire) {
            if (down && !fireDown) {
                ++fires;
                if (weaponHeld == 29 && !planeOn) {
                    planeOn = true;
                    planeStart = now;
                    const float hx = -std::cos(cyaw), hz = std::sin(cyaw);
                    plane.pos = {tgtx - hx * 310, 800, tgtz - hz * 310};
                    plane.vel = {hx * 2.5f, 0, hz * 2.5f};
                    plane.state = 0;
                    plane.left = 3;
                } else if (weaponHeld == 29 && planeOn && plane.state == 1 && plane.left > 0) {
                    const float n = std::hypot(plane.vel.x, plane.vel.z);
                    drops.push_back(((tgtx - plane.pos.x) * plane.vel.x + (tgtz - plane.pos.z) * plane.vel.z) / n);
                    --plane.left;
                }
            }
            fireDown = down;
        }
        return true;
    }
    void World() {
        const float ux = std::sin(cyaw), uz = std::cos(cyaw);   // up the screen
        if (xdown[pl::xFwd]) cx += ux * cspeed, cz += uz * cspeed;
        if (xdown[pl::xBack]) cx -= ux * cspeed, cz -= uz * cspeed;
        if (xdown[pl::xRight]) cx += uz * cspeed, cz -= ux * cspeed;
        if (xdown[pl::xLeft]) cx -= uz * cspeed, cz += ux * cspeed;
        if (xdown[pl::xZoomIn] && cspeed > czoom) cspeed = std::max(czoom, cspeed * 0.98f);
        if (xdown[pl::xRotL]) cyaw += crot;
        if (xdown[pl::xRotR]) cyaw -= crot;
        if (planeOn) {
            if (plane.state == 1) plane.pos.x += plane.vel.x, plane.pos.z += plane.vel.z;
            if (plane.state == 0 && now > planeStart + 100) plane.state = 1;
            const float n = std::hypot(plane.vel.x, plane.vel.z);
            if (plane.state == 1 && ((tgtx - plane.pos.x) * plane.vel.x + (tgtz - plane.pos.z) * plane.vel.z) / n < -500) plane.state = 2;
        }
        // the girder kit: a step at once, then one every 4 ticks, along the view
        static const int axes[6] = {pl::xGFwd, pl::xGBack, pl::xGRight, pl::xGLeft, pl::xGRaise, pl::xGLower};
        bool any = false;
        for (int a : axes) any = any || xdown[a];
        if (any && gnext-- <= 0) {
            gnext = 3;
            const float lx = std::sin(gyaw), lz = std::cos(gyaw);
            float dx = 0, dy = 0, dz = 0;
            if (xdown[pl::xGFwd]) dx += lx, dz += lz;
            if (xdown[pl::xGBack]) dx -= lx, dz -= lz;
            if (xdown[pl::xGRight]) dx += lz, dz -= lx;
            if (xdown[pl::xGLeft]) dx -= lz, dz += lx;
            if (xdown[pl::xGRaise]) dy += 1;
            if (xdown[pl::xGLower]) dy -= 1;
            if (gpos.x + 6 * dx < blockX) gpos.x += 6 * dx, gpos.z += 6 * dz;
            gpos.y += 6 * dy;
            gyaw += drift;
        }
    }
    uint32_t planeStart = 0;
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
    bool Var(const char* n, pl::V3* v) override {
        const std::string s(n);
        const float ux = std::sin(cyaw), uz = std::cos(cyaw);
        if (s == "Airstrike.TargetPoint") return *v = {cx, surfaceY, cz}, true;
        if (s == "Airstrike.Direction") return *v = {0, -1, 0}, true;
        if (s == "Airstrike.UpVector") return *v = {ux, 0, uz}, true;
        if (s == "Payload.Target") return *v = {cx, surfaceY, cz}, true;
        if (s == "Girder.Position") return kit ? (*v = gpos, true) : false;
        return false;
    }
    bool Num(const char* n, double* v) override {
        const std::string s(n);
        if (s == "Airstrike.HasTarget") return *v = hasTarget ? 1 : 0, true;
        if (s == "Girder.TotalNumberPlaced") return *v = placed, true;
        return false;
    }
    bool WormPos(pl::V3* v) override { return *v = wormPos, true; }
    bool Plane(pl::PlaneInfo* p) override { return planeOn ? (*p = plane, true) : false; }
    float wob = 0;   // the gun's wobble
    bool Wobble(float* p, float* y) override {
        *p = wob * std::sin(static_cast<float>(now) * 0.03f), *y = wob * std::cos(static_cast<float>(now) * 0.02f);
        return true;
    }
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
            io.World();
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
        g.r.NewTurn();
        const int stale = g.r.StartSelect(7);
        g.Step(5);
        Check(g.io.selects == 2 && !g.Find(stale), "select: last turn's weapon is posted again");
        g.Step(20);
        Check(g.Find(stale) && g.Find(stale)->ok, "select: and is done a while later");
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

// ---------------------------------------------------------------- the cursor and girder jobs
pl::TargetGoal Goal(float x, float z, int weapon, bool commit = true) {
    pl::TargetGoal g;
    g.p = {x, 20, z};
    g.weapon = weapon;
    g.commit = commit;
    return g;
}
int Count(const Fake& f, int input, bool down) {
    int n = 0;
    for (const Fake::Ev& e : f.ev) n += e.input == input && e.down == down;
    return n;
}
// Where the cursor should be: the Airstrike (4) is aimed past the point by pl::kAirShift along its heading.
float Off(const Fake& f, int weapon, float x, float z) {
    float sx = 0, sz = 0;
    if (weapon == 4) sx = -pl::kAirShift * std::cos(f.cyaw), sz = pl::kAirShift * std::sin(f.cyaw);
    return std::hypot(f.cx - (x + sx), f.cz - (z + sz));
}
bool AllReleased(const Fake& f) {
    for (bool d : f.xdown)
        if (d) return false;
    return !f.fireDown;
}

void TestCursor() {
    for (int w : {4, 18, 22, 23}) {   // Airstrike, Donkey, Alien Abduction, Fatkins: steer, then one tap of fire
        Rig g;
        g.io.weaponHeld = w;
        const int id = g.r.StartTarget(Goal(123, -456, w));
        g.Step(1500);
        const pl::Result* r = g.Find(id);
        Check(r && r->ok, "target: strike item done", r ? r->why : "no result");
        Check(r && r->hasAt && r->err >= 0 && r->err <= 3.f, "target: strike point within 3", r ? std::to_string(r->err) : "");
        Check(Off(g.io, w, 123, -456) <= 3.f, "target: the cursor is on the point");
        Check(g.io.fires == 1 && Count(g.io, pl::kFire, true) == 1, "target: one fire press");
        Check(g.io.blimps == 1 && AllReleased(g.io) && !g.r.Busy(), "target: one blimp tap, every key let go");
    }
    {   // the view is kept for the next target of the same item
        Rig g;
        g.io.weaponHeld = 4;
        g.r.StartTarget(Goal(50, 50, 4, false));
        g.Step(1500);
        const int before = g.io.blimps;
        const int id = g.r.StartTarget(Goal(-300, 200, 4, false));
        g.Step(1500);
        Check(g.io.blimps == before && g.Find(id) && g.Find(id)->ok && Off(g.io, 4, -300, 200) <= 3.f, "target: a second point reuses the view");
        g.r.ViewReset();
        const int again = g.r.StartTarget(Goal(0, 0, 4, false));
        g.Step(1500);
        Check(g.io.blimps == before + 1 && g.Find(again) && g.Find(again)->ok, "target: a reset view is entered again");
    }
    for (int deg : {0, 90, 180, -135}) {   // the strike's heading
        Rig g;
        g.io.weaponHeld = 4;
        pl::TargetGoal t = Goal(10, 10, 4, false);
        const float a = static_cast<float>(deg) * 3.14159265f / 180.f;
        t.hasDir = true, t.dirX = std::sin(a), t.dirZ = std::cos(a);
        const int id = g.r.StartTarget(t);
        g.Step(1500);
        const float want = std::atan2(t.dirX, t.dirZ), have = std::atan2(-std::cos(g.io.cyaw), std::sin(g.io.cyaw));
        Check(g.Find(id) && g.Find(id)->ok && std::fabs(pl::Wrap(want - have)) <= pl::kDirTol + 0.01f, "target: heading turned", g.Find(id) ? g.Find(id)->why : "");
        Check(Off(g.io, 4, 10, 10) <= 3.f, "target: and the point right after the turn");
    }
    {   // a far point: both axes at once, and a coarse view is zoomed in at the end
        Rig g;
        g.io.weaponHeld = 4;
        g.io.cspeed = 23.f;
        g.io.czoom = 1.5f;
        const int id = g.r.StartTarget(Goal(2203, -1504, 4, false));
        g.Step(1000);
        Check(g.Find(id) && g.Find(id)->ok && g.Find(id)->err <= 3.f, "target: a far point in 20 s", g.Find(id) ? std::to_string(g.Find(id)->err) : "none");
        Check(Count(g.io, pl::X(pl::xZoomIn), true) == 1 && AllReleased(g.io), "target: zoomed in once");
    }
    {   // a view that moves by a step bigger than the tolerance: settles where it can
        Rig g;
        g.io.weaponHeld = 4;
        g.io.cspeed = 7.f;
        const int id = g.r.StartTarget(Goal(111.1f, -222.2f, 4, false));
        g.Step(2000);
        Check(g.Find(id) && g.Find(id)->ok && g.Find(id)->err <= 6.f, "target: a coarse camera settles near", g.Find(id) ? std::to_string(g.Find(id)->err) : "");
    }
    {   // homing: lock, leave the view, hold fire
        Rig g;
        g.io.weaponHeld = 13;
        const int id = g.r.StartTarget(Goal(40, 80, 13));
        g.Step(2000);
        const pl::Result* r = g.Find(id);
        Check(r && r->ok, "homing: done", r ? r->why : "");
        std::vector<int> order;
        for (const Fake::Ev& e : g.io.ev)
            if (e.down && (e.input == pl::kFire || e.input == pl::X(pl::xBlimp))) order.push_back(e.input);
        Check(order.size() == 4 && order[1] == pl::kFire && order[2] == pl::X(pl::xBlimp) && order[3] == pl::kFire, "homing: lock, leave the view, then launch");
    }
    {   // refusals of the job: no cursor point
        Rig g;
        g.io.weaponHeld = 4;
        g.io.hasTarget = false;
        const int id = g.r.StartTarget(Goal(1, 1, 4));
        g.Step(1500);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "no-target", "target: no cursor point is no-target", g.Find(id) ? g.Find(id)->why : "");
        Check(AllReleased(g.io), "target: and nothing stays pressed");
    }
    {   // a point hidden under a roof
        Rig g;
        g.io.weaponHeld = 4;
        g.io.surfaceY = 400;
        const int id = g.r.StartTarget(Goal(30, 30, 4));
        g.Step(1500);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "hidden" && g.io.fires == 0, "target: a roof over the point is hidden and nothing fires");
    }
    {   // no time
        Rig g;
        g.io.weaponHeld = 4;
        const int id = g.r.StartTarget(Goal(30, 30, 4));
        g.Step(150, Why::Ok, true, 300);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "time", "target: too little turn time is refused", g.Find(id) ? g.Find(id)->why : "none");
    }
    {   // the gate closing in the middle: every key is let go
        Rig g;
        g.io.weaponHeld = 4;
        const int id = g.r.StartTarget(Goal(30, 30, 4));
        g.Step(60);
        g.Step(1, Why::Paused);
        g.Step(3);
        Check(g.Find(id) && !g.Find(id)->ok && AllReleased(g.io) && !g.r.Busy(), "target: the gate closing cancels and lets go");
    }
    {   // Super Airstrike: the plane, three drops centred on the point
        Rig g;
        g.io.weaponHeld = 29;
        pl::TargetGoal t = Goal(200, -100, 29);
        t.bombs = 3;
        t.hasDir = true, t.dirX = -1, t.dirZ = 0;
        g.io.tgtx = 200, g.io.tgtz = -100;
        const int id = g.r.StartTarget(t);
        g.Step(40);   // the target is set when the plane starts: it is the point
        g.Step(2400);
        const pl::Result* r = g.Find(id);
        Check(r && r->ok, "super: done", r ? r->why : "no result");
        Check(g.io.drops.size() == 3, "super: three drops", std::to_string(g.io.drops.size()));
        if (g.io.drops.size() == 3) {
            const float mean = (g.io.drops[0] + g.io.drops[1] + g.io.drops[2]) / 3.f;
            Check(std::fabs(mean) <= 15.f && g.io.drops[0] > g.io.drops[1] && g.io.drops[1] > g.io.drops[2], "super: the run is centred on the point", std::to_string(mean));
        }
        Check(AllReleased(g.io), "super: nothing stays pressed");
    }
    {   // Sniper Rifle: the worm's own aim to the point, then the shot
        Rig g;
        g.io.weaponHeld = 28;
        g.io.wormPos = {0, 0, 0};
        pl::TargetGoal t = Goal(300, 200, 28);
        t.p.y = 60;
        t.tol = 0.004f;
        const int id = g.r.StartTarget(t);
        g.Step(600);
        const float yaw = std::atan2(300.f, 200.f), pitch = std::atan2(60.f - 15.f, std::hypot(300.f, 200.f));
        Check(g.Find(id) && g.Find(id)->ok, "sniper: done", g.Find(id) ? g.Find(id)->why : "");
        Check(std::fabs(pl::Wrap(g.io.yaw - yaw)) <= 0.005f && std::fabs(g.io.pitch - pitch) <= 0.005f, "sniper: yaw and pitch on the point");
        Check(g.io.fires == 1, "sniper: one shot");
    }
    {   // the gun wobbles: the barrel, not the worm, is on the point when it fires
        Rig g;
        g.io.weaponHeld = 28;
        g.io.wob = 0.06f;
        pl::TargetGoal t = Goal(300, 200, 28);
        t.p.y = 60;
        t.tol = 0.004f;
        const int id = g.r.StartTarget(t);
        g.Step(600);
        Check(g.Find(id) && g.Find(id)->ok && g.Find(id)->err <= 0.0065f && g.io.fires == 1, "sniper: the wobble is aimed out", g.Find(id) ? std::to_string(g.Find(id)->err) + g.Find(id)->why : "");
    }
    {   // Binoculars: first person held, aimed, one press, then let go
        Rig g;
        g.io.weaponHeld = 43;
        pl::TargetGoal t = Goal(-100, 400, 43);
        t.tol = 0.004f;
        const int id = g.r.StartTarget(t);
        g.Step(600);
        Check(g.Find(id) && g.Find(id)->ok && g.io.fires == 1 && Count(g.io, pl::X(pl::xFirst), true) == 1 && AllReleased(g.io), "binoculars: first person, aim, fire, let go");
    }
    {   // a point straight above: no angle
        Rig g;
        g.io.weaponHeld = 28;
        g.io.wormPos = {0, 0, 0};
        pl::TargetGoal t = Goal(30, 0, 28);
        t.p.y = 900;
        const int id = g.r.StartTarget(t);
        g.Step(50);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "unreachable-angle", "sniper: a point straight overhead is refused", g.Find(id) ? g.Find(id)->why : "none");
    }
}

void TestGirder() {
    for (float drift : {0.f, 0.02f}) {
        Rig g;
        g.io.kit = true;
        g.io.drift = drift;
        g.io.gpos = {10, 115, -20};
        pl::GirderGoal t;
        t.p = {95, 160, 40};
        const int id = g.r.StartGirder(t, false);
        g.Step(1500);
        const pl::Result* r = g.Find(id);
        Check(r && r->ok, "girder: placed", r ? r->why : "no result");
        Check(r && r->err >= 0 && r->err <= 5.f, "girder: within 5 of the pose", r ? std::to_string(r->err) : "");
        Check(g.io.placed == 1 && AllReleased(g.io) && !g.r.Busy(), "girder: one place, every key let go");
        Check(r && !r->snapped, "girder: an angle of 0 is not snapped");
    }
    {   // a place that the game refuses: the box touches land
        Rig g;
        g.io.kit = true;
        g.io.blockX = 60;
        pl::GirderGoal t;
        t.p = {20, 115, 20};
        t.p.x = 45;   // inside the wall's margin: the place is refused
        g.io.gpos = {0, 115, 0};
        const int id = g.r.StartGirder(t, true);
        g.Step(1500);
        const pl::Result* r = g.Find(id);
        Check(r && !r->ok && std::string(r->why) == "overlap" && r->snapped, "girder: a refused place is overlap", r ? r->why : "");
        g.io.blockX = 1e9f;   // the kit stays up: another try goes on from the ghost
        const int id2 = g.r.StartGirder(t, true);
        g.Step(1500);
        Check(g.Find(id2) && g.Find(id2)->ok && g.io.placed == 1, "girder: a second try after a refused place", g.Find(id2) ? g.Find(id2)->why : "");
    }
    {   // a wall in the way
        Rig g;
        g.io.kit = true;
        g.io.blockX = 5;
        g.io.gpos = {0, 115, 0};
        g.io.gyaw = 1.5708f;   // forward is +x
        pl::GirderGoal t;
        t.p = {200, 115, 0};
        const int id = g.r.StartGirder(t, false);
        g.Step(1500);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "blocked", "girder: a wall is blocked", g.Find(id) ? std::string(g.Find(id)->why) + " ticks " + std::to_string(g.Find(id)->ticks) : "none");
        Check(AllReleased(g.io) && g.io.placed == 0, "girder: nothing placed");
    }
    {   // no kit
        Rig g;
        g.io.kit = false;
        pl::GirderGoal t;
        t.p = {1, 1, 1};
        const int id = g.r.StartGirder(t, false);
        g.Step(200);
        Check(g.Find(id) && !g.Find(id)->ok && std::string(g.Find(id)->why) == "no-kit", "girder: no kit up", g.Find(id) ? g.Find(id)->why : "");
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
    TestCursor();
    TestGirder();
    std::printf("pilot_selftest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
