#pragma once
// wum.pilot (Melange 0.21; docs/lua-api.md): a client mod plays the AI teams this machine owns, only through the inputs a
// person's keys, mouse and weapon panel send, so every machine and every recording sees them as such. Present only in a
// match with a roster: the hooks of the input lock, the tick hook and the subscriptions go in at the match VM's creation
// and out at its close. Main thread.
#include <string>
#include <vector>

#include "pilot/logic.h"

namespace melange::pilot {
void Install();      // the test verbs; once
void OnRoster();     // the match has a roster (after teams::cpu::OnRoster)
void OnVmClosed();

Why Available(Need need = Need::Play);

// Each call: an id above 0 (melange.pilot tells how it ended), or 0 with *why.
int Ready(const char** why);                       // ends the "Ready?" intro; 1 when posted
int Select(int weapon, const char** why);          // an engine weapon id or a live clone's vid
int AimAt(const AimGoal& g, const char* call, const char** why);
int HoldInputs(const std::vector<int>& inputs, int ticks, int* granted, const char** why);
int Fire(int ticks, const char** why);             // ticks 0: until the weapon is at full power
int Skip(const char** why);
int SetFuse(int seconds, const char** why);        // 1..5; the held weapon has an adjustable fuse
int SetHerd(int n, const char** why);              // 1..5, at most the ammo; the held weapon has an adjustable herd
int SelectWorm(int slot, const char** why);        // in the worm-select mode: a living worm of the turn's team
int Detonate(const char** why);                    // the second press: a Sheep, an Old Woman, a Super Sheep, a Starburst
int Sequence(const std::vector<SeqStep>& steps, const char** why);   // steps that CheckSteps passed
// The cursor items (Airstrike, Homing Missile, Donkey, Alien Abduction, Fatkins, Super Airstrike) and the scopes (Sniper Rifle,
// Binoculars): the held item's target by the view's own inputs, closed loop. Girder: the ghost to a point and one place.
// Refusals: not-a-cursor-item, out-of-bounds, busy, plus the gate's. The call's end comes as melange.pilot, with x, y, z and err.
int Target(TargetGoal g, const char** why);
int Girder(const GirderGoal& g, float angle, const char** why);   // not-a-girder, reach, water, ceiling, limit
bool Cancel();

// A weapon's id from its engine name (kWeaponBazooka, bazooka) or a clone's resource name; -1 unknown.
int WeaponOf(const std::string& name);

// A control signal: a registered message through the engine's replicated string sender, in the next turn this machine
// owns (now, when it owns the current one). Offered: Melange.PilotAlive, and what AddSignal added.
enum class Sent : uint8_t { Refused, Now, Queued };
Sent Signal(const std::string& name, const std::string& text, const char** why);
// For core modules: `name` becomes a signal. The caller registers the message itself before the first post.
void AddSignal(const char* name);
// For core modules: a message of their own, only now (never queued). SignalNow: this machine may send one now.
bool SignalNow();
Sent CoreSignal(const char* name, const std::string& text, const char** why);

struct Status {
    bool firing = false, busy = false;
    bool choosing = false;       // the worm-select mode is on
    int fuse = -1, herd = -1;    // the active worm's, in an AI turn this machine plays; -1: none
    std::vector<std::string> held;
    int queued = 0;
};
Status Now();
}  // namespace melange::pilot
