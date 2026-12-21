#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "melange/levels.h"

// The Erg Test workspace: the one-shot level override (pure, test_arm.cpp) and Test registration (test.cpp).
namespace melange::levels::test {
// Armed until used, disarmed, or timed out. The host runs the level set-up twice per start with the same key, so a
// used override keeps answering for that frontend key until the match it started ends.
// An armed override is taken only by the first set-up after a "QuickStart*" StartGame, never by an attract demo's
// set-up (which disarms it) and never while an earlier set-up is still loading.
class Override {
public:
    enum class Phase : uint8_t { Idle, Armed, Starting, Playing };
    enum class Event : uint8_t { None, Expired, Started, Playing, Ended, Abandoned, AttractRefused };
    struct SetUp {
        bool attract = false;   // the frontend's attract demo is running
        bool loading = false;   // an earlier set-up has not reached its match yet
    };

    bool Arm(const std::string& key, int timeoutS, uint64_t nowMs, Tod tod = Tod::Default);
    void Disarm();
    void NoteStartGame(const std::string& text);
    Phase phase() const { return phase_; }
    const std::string& key() const { return key_; }
    Tod tod() const { return tod_; }
    bool armed() const { return phase_ == Phase::Armed; }
    bool startSeen() const { return startSeen_; }
    // At a level set-up: the key to load instead of frontendKey, or "".
    std::string Take(const std::string& frontendKey, uint64_t nowMs, Event* ev, const SetUp& s = {});
    // Once per frame.
    Event Update(bool inMatch, uint64_t nowMs);

    static constexpr uint64_t kStartWindowMs = 60000;   // a started override that never reaches a match
    static constexpr int kMaxTimeoutS = 3600;

private:
    Phase phase_ = Phase::Idle;
    std::string key_, frontend_;
    uint64_t deadline_ = 0, started_ = 0;
    Tod tod_ = Tod::Default;
    bool startSeen_ = false;
};

const char* StateName(TestState s);   // "idle", "registering", ...
const char* SourceName(Source s);     // "vanilla", "pack", "test"
const char* TodName(Tod t);           // "", "DAY", "EVENING", "NIGHT"
bool ParseTod(const std::string& s, Tod* out);   // "" is Default
constexpr const char* kAttractRefused = "the attract demo started first; press Test again";

// The "erg" channel payloads: {"state","key","detail"} and {"level","stem","source","online","water"}.
std::string StateJson(TestState s, const std::string& key, const std::string& detail);
std::string LevelJson(const std::string& key, const std::string& stem, Source source, bool online, const float* water);

// Game side (test.cpp).
bool Register(const char* stem, const char* title, char* err, size_t errLen);   // any thread; queued
bool Arm(const char* key, const ArmOptions& o);
void Disarm(const char* why);
void Fail(const char* detail);        // disarms and reports Failed with `detail`
bool Armed(char* key, size_t keyLen);
bool Busy();                          // armed, starting or playing
const char* Take(const char* frontendKey);
void OnFrame(bool atFrontend);
bool Pending(const std::string& key);
uint32_t AttractRefusals();
// The time of day the last Test that started asked for, and whether it was applied: the frontend's value cleared so the
// Test build's Databank.TimeOfDay loads (applied), or kept (asked "" = the frontend's choice, or why it fell back).
struct TodApplied {
    std::string key, asked, why;   // asked: "", "DAY", "EVENING" or "NIGHT"
    bool applied = false;
};
TodApplied LastTod();
void PinTod(const char* key, const std::string& tod);   // a pack level's levels[].timeOfDay, at its level set-up
// The Test's teams for `key` (worms 0: the Quick Game's own count; 1..8, a sum over 16 is cut by teams::Plan; safeSpawns:
// the spawn solver; skipPass1: spawnsDebug's slot mask), handed to teams::SetTestOverride when the override is taken, so
// the counts are written, wrapped (worms 7-8) and restored by teams/ at the match VM's creation. An empty key clears it.
void SetTeamWorms(const std::string& key, const std::array<uint8_t, 8>& worms, bool safeSpawns = false, uint32_t skipPass1 = 0,
                  int slots = 16, int teams = 0);   // teams 5..8: the match adds teams past the four it starts with
// The game style for the Test of `key`: `lua` (engine Lua: an EditContainer of GM.SchemeData that sets the style's Name
// and plain fields) runs in the match VM when it is created, after the frontend has copied the Quick Game's own style
// into GM.SchemeData and before the level's Initialise reads it, so a mod that keys on the style (wum.sim.scheme():
// Sandtide's Sandworms) plays in a Test as it does from the Game Style list. `name` is what it sets, for the report. An
// empty key clears it.
void SetScheme(const std::string& key, const std::string& name, const std::string& lua);
struct SchemeApplied {
    std::string key, name, error;   // error: the match VM's message when the chunk failed
    bool applied = false;
};
SchemeApplied LastScheme();
}  // namespace melange::levels::test
