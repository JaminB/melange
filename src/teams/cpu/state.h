// The AI teams' facts of one match (Melange 0.21; docs/developer-guide.md "AI teams"), without the game: which teams a
// computer plays, the inputs of each turn, the idle turns and the stock fallback. Fed only by sim events that every machine
// sees at the same tick (cpu.cpp), so every value here is equal on every machine; the self-test feeds it by hand.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace melange::teams::cpu {

constexpr int kTeams = 8;   // the most teams a match can have

struct Team {
    bool plays = false;         // the match has this team
    bool roster = false;        // an AI team of the rules document
    bool taken = false;         // a human seat the computer plays
    int level = 0;              // 1..6 (a taken seat: the takeover's level)
    std::string persona;
    int64_t seed = 0;
    std::string owner;          // the player key the team belongs to (Ti_Player); "" offline
    std::string player;         // the key whose machine plays the team now
    uint32_t inputs = 0;        // inputs applied in its current (or last) turn
    uint32_t idleTurns = 0;     // own turns in a row that the turn timer ended without an input
    bool marked = false;        // its last turn was dead: the game's own AI plays from its next own turn
    bool flipped = false;       // the game's own AI plays it (the engine's team is flagged as a CPU team)
    bool Computer() const { return roster || taken; }
};

// What an event did, for the log and the engine write.
enum class Flip : uint8_t { None, On, Off };
enum class Alive : uint8_t { Ignored, NotOwner, Cancelled, Returning };   // Returning: off at the team's next own turn
struct TurnEnd {
    int team = -1;
    uint32_t inputs = 0, idleTurns = 0;
    bool dead = false, newlyMarked = false, stock = false;
};

// The CPU level (AIParams.CPU<n>) the game's own AI plays a level with: God is CPU5.
inline int StockLevel(int level) { return level < 1 ? 1 : level > 5 ? 5 : level; }

class State {
public:
    Team t[kTeams];

    void Reset() { *this = State(); }
    bool Valid(int team) const { return team >= 0 && team < kTeams; }

    // A worm is about to become the turn's worm (the engine's Activate, at its entry). Only the first one between two turns
    // counts (a worm change in mid-turn does not): the team's pending switch is made there, before the game decides who
    // plays. `engineAi`: the engine's CPU flag of the team before any switch of ours.
    Flip OnActivate(int team, bool engineAi) {
        if (!Valid(team) || !between_) return Flip::None;
        between_ = false;
        cur_ = team;
        Team& x = t[team];
        Flip f = Flip::None;
        if (!engineAi || x.flipped) {
            if (x.Computer() && x.marked && !x.flipped) f = Flip::On;
            else if (x.flipped && (!x.marked || !x.Computer())) f = Flip::Off;
        } else if (x.taken && !x.roster) {
            // The engine itself flagged a seat this machine took as a CPU team: a two-player match whose other player left goes on
            // here alone, and the engine's own net teardown flags the leaver's team (gt-takeover T1: 0 inputs, the stock AI had no
            // level to play with, and the reads' honesty gate refused the brain its own team's ammo). A taken seat is a human
            // team played by a pilot: the flag goes off, the brain plays.
            f = Flip::Off;
        }
        if (f != Flip::None) x.flipped = f == Flip::On;
        stock_ = x.flipped || (engineAi && f != Flip::Off);
        return f;
    }
    void OnTurnStarted() {
        ++turn_;
        between_ = false;
        counting_ = true;
        timedOut_ = false;
        if (Valid(cur_)) t[cur_].inputs = 0;
    }
    void OnInput() {
        if (counting_ && !stock_ && Valid(cur_)) ++t[cur_].inputs;
    }
    void OnTimedOut() { timedOut_ = true; }        // the turn clock ran out (not a script's end of the turn)
    void OnInputDisabled() { counting_ = false; }  // Net.DisableAllInput: the turn is over for its player
    TurnEnd OnTurnEnded() {
        TurnEnd e;
        if (between_) return e;
        between_ = true;
        counting_ = false;
        if (!Valid(cur_)) return e;
        Team& x = t[cur_];
        e.team = cur_;
        e.stock = stock_;
        if (!stock_) {
            if (x.inputs) {
                x.idleTurns = 0;
            } else if (timedOut_) {
                e.dead = true;
                ++x.idleTurns;
                if (x.Computer() && !x.marked) e.newlyMarked = x.marked = true;
            }
        }
        e.inputs = x.inputs;
        e.idleTurns = x.idleTurns;
        timedOut_ = false;
        return e;
    }
    // Melange.PilotAlive for `team`, applied in the current turn.
    Alive OnPilotAlive(int team) {
        if (!Valid(team) || !Valid(cur_) || !t[team].Computer()) return Alive::Ignored;
        if (t[cur_].player != t[team].player) return Alive::NotOwner;
        if (!t[team].marked) return Alive::Ignored;
        t[team].marked = false;
        return t[team].flipped ? Alive::Returning : Alive::Cancelled;
    }
    // A human seat goes to the computer, or back to its player. At a fixed sim event on every machine (the takeover's).
    void Take(int team, int level, const std::string& persona, int64_t seed, const std::string& player) {
        if (!Valid(team) || t[team].roster) return;
        Team& x = t[team];
        x.taken = true;
        x.level = level;
        x.persona = persona;
        x.seed = seed;
        x.player = player;
        x.idleTurns = 0;
        x.marked = false;
    }
    // A computer's team goes to another player's machine, which plays it as it was.
    void Move(int team, const std::string& player) {
        if (!Valid(team) || !t[team].Computer()) return;
        Team& x = t[team];
        x.player = player;
        if (x.roster) x.owner = player;
        x.idleTurns = 0;
        x.marked = false;
    }
    void GiveBack(int team) {
        if (!Valid(team) || !t[team].taken) return;
        Team& x = t[team];
        x.taken = x.marked = false;
        x.level = 0;
        x.persona.clear();
        x.seed = 0;
        x.player = x.owner;
        x.idleTurns = 0;
    }

    int Current() const { return cur_; }    // the team of the current (or last) turn, -1 before the first
    uint32_t Turn() const { return turn_; }
    // This turn is the game's own AI playing a computer team.
    bool FallbackTurn(int team) const { return Valid(team) && t[team].flipped; }

    // Every machine's state as bytes, for the Wormsign contributor. cap >= kHashBytes.
    static constexpr size_t kHashBytes = 8 + kTeams * 12;
    size_t HashBytes(uint8_t* out, size_t cap) const;

private:
    bool between_ = true, counting_ = false, timedOut_ = false, stock_ = false;
    int cur_ = -1;
    uint32_t turn_ = 0;
};

// The closed list of input messages (developer-guide.md "AI teams"). An axis counts only when its value is not 0.
struct InputName {
    const char* name;
    bool axis;
};
const InputName* Inputs(size_t* n);

}  // namespace melange::teams::cpu
