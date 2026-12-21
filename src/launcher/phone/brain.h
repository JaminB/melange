#pragma once
// The phone companion's turn logic (docs/phone-protocol.md sections 4 to 6): what the phone is told, what its commands
// do, one puzzle per turn and its grade. No sockets: the game is behind GameApi and the phone behind a send function, so
// the same logic serves whatever transport carries the messages. One thread.
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "launcher/phone/puzzles.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {

// The only things the helper asks of the game. Every argument is built by the helper from checked values.
class GameApi {
public:
    enum class Status { Ok, Unreachable, NoMentat };
    struct Command {
        Status status = Status::Unreachable;
        bool ok = false;
        std::string code;
    };
    virtual ~GameApi() = default;
    virtual Status State(json::Value* out) = 0;
    virtual Status Options(const std::string& turn, json::Value* out) = 0;
    // What of the mapped land is newer than revision `have` of the grid `map`. A Mentat without terrain answers NoMentat.
    virtual Status Terrain(const std::string& map, long long have, json::Value* out) = 0;
    // weapons.icons (docs/oasis.md "Weapon icons"): "{}" lists names and picture hashes, {"want":[...]} gives PNGs.
    // A Melange in the game without it answers NoMentat.
    virtual Status Weapons(const std::string& params, json::Value* out) {
        (void)params, (void)out;
        return Status::NoMentat;
    }
    // destJson: "null" or "[x,y,z]"; weaponJson and targetJson: the values the game itself offered, "null" for a move only.
    // stopsJson: "" or "[[x,y,z],...]". fire false: a move only, which the game never ends with a shot. hideJson: "" or
    // "[x,y,z]", where the worm runs to after its shot. teamJson: the phone team an order for "next" is for, "" when the game
    // knows only one.
    virtual Command Order(const std::string& turn, const std::string& destJson, const std::string& weaponJson, const std::string& targetJson,
                          const std::string& stopsJson, bool fire, const std::string& hideJson, const std::string& teamJson) = 0;
    virtual Command Answer(const std::string& turn, int level) = 0;
};

// Mentat stops waiting for an answer with this much of the turn left (half of a turn shorter than twice this).
constexpr long long kAnswerReserveMs = 25000;
// The player is shown this much less than that: a move played as the phone's clock runs out still has to get to the game.
// (Seen with a busy game: the answer took over 2 s, the game had stopped waiting, and the best move earned level 1.)
constexpr long long kAnswerTravelMs = 5000;
constexpr long long kMinPuzzleMs = 5000;    // less than this is no time to think: no puzzle
// An answer is judged by when the player tapped (section 4, "Deadline and delivery"). The phone's word for that moment
// is believed this far back from the arrival and no further, and an answer arriving longer after the stop than this is
// late whatever it says: Mentat waits one second more, to take it.
constexpr long long kForgiveMs = 3000;
constexpr long long kClockErrorMs = 500;    // a tap this far past the stop still counts: the clocks are estimates
constexpr long long kUntimedMs = 1500;      // an answer with no tap time may arrive this long after the stop
// A warm-up puzzle (section 7) is handed out no more often than this, to anyone: practice must stay cheap for the PC.
constexpr long long kWarmupGapMs = 2000;
constexpr size_t kWarmupKept = 8;           // warm-up puzzles waiting for their answer

// What a guest's phone may send (section 15). Everything else is acked `not_allowed` and does nothing.
bool GuestMay(const std::string& type);

class Brain {
public:
    using Send = std::function<void(const std::string&)>;
    using Clock = std::function<uint64_t()>;
    // A call to the game: runs anywhere, and returns what is to be done with the answer on the Brain's own thread.
    using Work = std::function<std::function<void()>()>;
    // `command`: an order or an answer, which goes before the reads. Never two at once, and commands in their order.
    using Executor = std::function<void(Work, bool command)>;
    // `guest`: this one is for a guest's phone, which has no team until SetSeat gives it one.
    Brain(GameApi& game, Puzzles& puzzles, Send send, Clock clock, bool guest = false);
    // The phone plays the team at this place among the match's phone teams, `people` of them played by people; -1: it only
    // watches, and kUnknown: which match is on is not known yet, so nothing is said of it for a moment. The owner's is 0, the
    // first, and stays so. `match` names the match: the same place in the same one goes on where it was (the game was away).
    static constexpr int kUnknown = -2;
    void SetSeat(int place, int people, const std::string& match = {});
    // The people of this match, cleaned, in the order of its phone teams: what the phone is told a team is called, in place of
    // the game's name for it ("" keeps that). None: nobody but the owner plays from a phone, and every name is the game's.
    void SetNames(std::vector<std::string> names) { names_ = std::move(names); }
    void SetExecutor(Executor run) { run_ = std::move(run); }   // left out: at once, on the caller
    // Once a turn of the phone's own. `turnBegan` returns false when the word did not leave this PC (the relay is
    // down): it is asked again at the next poll of the same turn.
    void SetNotify(std::function<bool()> turnBegan) { notify_ = std::move(turnBegan); }
    // Start or restart the game (section 10): returns the ack code. Left out: the helper cannot.
    using GameCommand = std::function<std::string(bool restart, double rev)>;
    void SetGameCommand(GameCommand run) { gameCommand_ = std::move(run); }
    // seat.* (section 15), by whoever keeps the guests: returns the ack code.
    using SeatCommand = std::function<std::string(const std::string& type, const json::Value& m)>;
    void SetSeatCommand(SeatCommand run) { seatCommand_ = std::move(run); }
    // `chat.send` of a party (section 15); the ack's code.
    void SetChatCommand(std::function<std::string(const json::Value&)> run) { chatCommand_ = std::move(run); }
    // At a party's door (section 15): a name, leaving and `ping` are all it takes, until the owner lets them in.
    void SetAtDoor(bool on) { atDoor_ = on; }
    void SetGameMessage(const std::string& message);   // the `game` message, sent when it changes and on `sync`
    // The teams of the match that is on that are played from phones, in the order of its `people` people, by the ids they have
    // in `state`. Empty while that is not known: a list with fewer teams than people says nothing about who has which.
    std::vector<int> PhoneTeams(size_t people) const;
    // The turn in which Mentat waits for the answer of a phone team here, whoever's, as it last said. "": none.
    struct Asked {
        std::string turn;
        int team = -1;
    };
    const Asked& AskedNow() const { return asked_; }
    bool Online() const { return online_; }           // the match being played has other players
    // A match with nobody but this PC's players is on: false unless the game says so.
    bool LocalMatch() const { return InMatch() && local_; }
    bool Demo() const { return demo_; }               // the menu's attract demo is running

    void SetConnected(bool connected);                 // the Oasis link
    void SetProblem(const std::string& words);         // something the player should do, or ""
    void SetDirectOffered(bool on) { directOffered_ = on; }   // `status` then says "direct": true
    void SetVideoOffered(bool on) { videoOffered_ = on; }     // and "video": true
    void OnGameState(const json::Value& snapshot);     // the `state` channel
    void OnRemoteEvent(const json::Value& event);      // the `mod.mentat.remote` channel
    void Poll();                                       // reads mod.mentat.state (and options) while in a match
    void PumpIcons();                                  // sends the pictures the phone asked for, paced; often
    bool PollWanted() const { return wantPoll_; }      // something changed: poll now rather than at the next tick
    void OnPhone(const std::string& message);          // one app message from the phone
    void OnEntities(const json::Value& list);          // the `entities` channel: shells, mines and crates
    void OnExplosions(const json::Value& list);        // the `explosions` channel

    bool InMatch() const { return connected_ && inMatch_; }
    bool Controller() const;
    bool MentatMissing() const { return mentatMissing_; }
    long long MatchSerial() const { return InMatch() ? matchSerial_ : -1; }
    // -1: this game's Mentat has not said yet (asked at the menu too, until it does), 0: it knows one phone, 1: several.
    int Several() const { return several_; }
    bool MentatTooOld() const { return several_ == 0; }
    std::string Game() const;                          // "closed" | "menu" | "match"

private:
    static constexpr int kNoLevel = -1;
    struct Round {
        std::string puzzle;   // the puzzle message, without msLeft
        Puzzle data;
        bool has = false;     // a puzzle was given
        bool closed = false;  // answered (by anyone)
        int level = kNoLevel;    // as the game has it (0 is a real level: "below zero")
        int pending = kNoLevel;  // the level accepted from the phone and not yet in the game
        double gave = -1;        // the points the phone's answer gave up; -1 until there is an answer (the reveal waits for it)
        bool sending = false; // a call with it is on its way
        std::string ackId;    // the phone's command, to take the ack back if the game will not have it
    };
    struct Terrain {                       // the whole grid as the game last gave it
        std::string map, head;             // head: the fields that describe the grid, as JSON members
        long long rev = 0;
        size_t width = 0;                  // characters of base64 in a row
        std::vector<std::string> rows;     // empty: none yet
    };
    struct Weapon {
        std::string id;                      // as JSON
        std::vector<std::string> targets;    // as JSON
    };

    void ClearMatch();
    void AskMentat();
    const char* Say(const std::string& code) const;
    bool Shown() const { return Controller() || (InMatch() && watch_ && !mentatMissing_); }   // the phone has a match to show
    void SendStatus(bool force);
    void FlushThings();
    void SendTurn();
    void SendPuzzle(const Round& r);
    void SendGraded(const std::string& turn, int level);
    bool TurnPuzzleOpen() const;   // a puzzle of the phone's own turn is waiting for its answer
    bool Warmup(const std::string& id, std::string* code);
    bool WarmAnswer(const json::Value& m, const std::string& id, std::string* code);
    void KeepWarmReply(const std::string& id, const std::string& msg);
    void Resync();
    void ResendRound();   // this turn's puzzle or grade, again
    void OnMentat(const json::Value& s);
    void ReadOptions();
    void ReadTerrain();
    void ReadWeapons();
    void OnWeapons(const json::Value& w);
    void OnIcons(const json::Value& reply, const std::vector<std::string>& asked);
    void WantIcons(const json::Value& m);
    void OnState(GameApi::Status status, const json::Value& s);
    void OnOptions(const json::Value& o);
    void OnTerrain(const json::Value& t);
    void Submit(Work work, bool command);
    void Ack(const std::string& id, const std::string& code);
    void Deliver(const std::string& turn);
    void GiveUp();
    std::string TerrainMsg(size_t from, size_t rows) const;
    void OfferPuzzle();
    void OnResult(const json::Value& r, const std::string& fallbackTurn);
    long long TurnMsLeft() const;
    long long Reserve() const;
    bool Order(const json::Value& m, const std::string& id, std::string* code);   // true: the ack comes with the game's reply
    bool Answer(const json::Value& m, const std::string& id, std::string* code);  // true: acked and being delivered

    GameApi& game_;
    Puzzles& puzzles_;
    Send send_;
    Clock clock_;
    Executor run_;

    // Calls on their way. `epoch_` moves when what they were about is gone, and their answers are dropped.
    uint64_t epoch_ = 0;
    bool polling_ = false, readingOptions_ = false, readingTerrain_ = false;
    // A guest's orders go to the game one at a time. The newest for this turn and the newest for the next wait meanwhile.
    struct Waiting {
        std::string id;
        json::Value order;
    };
    bool ordering_ = false;
    std::map<bool, Waiting> waiting_;   // true: for "next"
    std::set<std::string> inFlight_;   // ids of commands whose ack waits for the game
    bool connected_ = false, inMatch_ = false, mentatMissing_ = false, wantPoll_ = false, directOffered_ = false, videoOffered_ = false;
    bool reoffer_ = false;   // the game link was lost: the phone dropped the puzzle, which goes again when the turn is back
    long long matchSerial_ = -1;
    std::string problem_, statusMsg_, stateMsg_, turnMsg_, optionsMsg_, resultMsg_;
    std::string turn_, phase_, team_;
    const bool guest_;
    int seat_ = 0, people_ = 1;
    struct {                   // the last place a guest had, for as long as its rounds are kept
        int place = kUnknown, people = 0;
        long long serial = -1;
        std::string match;
    } had_;
    std::string seatOf_;       // the match its place is of
    uint64_t unknownUntil_ = 0, askAt_ = 0;
    bool asking_ = false;
    bool atDoor_ = false;
    uint64_t asks_ = 0;        // counts the game connections
    int several_ = -1;       // the game's Mentat knows several phones: -1 while it has not been asked
    bool watch_ = false;     // the match has a phone team here, if not this phone's
    std::vector<std::string> names_, slots_;   // slots_: the match's phone teams, as Mentat last said
    std::vector<std::string> teamIds_;         // every team in the last `state`
    Asked asked_;
    std::string askedMatch_;                   // the match of the first turn seen in this one, as the turn keys name it
    std::string seatMatch_;  // a guest's: the match of the first turn seen since it was given its seat
    bool yours_ = false, optionsReady_ = false, hasLevel_ = false;
    int stops_ = 0;   // how many stops an order may hold; 0: the game's Mentat knows neither stops nor a move only
    bool hides_ = false;   // the game's Mentat takes where to hide after the shot
    long long msLeft_ = 0, turnMs_ = 0;   // turnMs_: the match's turn length, from the `state` channel
    uint64_t msLeftAt_ = 0, stateSentAt_ = 0, optionsAt_ = 0;
    std::string pendingState_, optionsTurn_, resultTurn_;
    std::vector<Weapon> weapons_;
    Terrain terrain_;
    // Weapon names and pictures (section 12). The pictures are kept by content hash, across matches.
    std::string weaponsMsg_;
    std::set<std::string> iconHashes_;                 // the ones the list names: nothing else is asked for
    std::map<std::string, std::string> iconPng_;       // hash -> base64
    std::deque<std::string> iconQueue_;                // asked for by the phone, not yet sent
    bool readingWeapons_ = false, readingIcons_ = false, weaponsReady_ = false, noWeapons_ = false;
    uint64_t weaponsAt_ = 0, iconTokensAt_ = 0;
    double iconTokens_ = 0;
    std::function<bool()> notify_;
    GameCommand gameCommand_;
    SeatCommand seatCommand_;
    std::function<std::string(const json::Value&)> chatCommand_;
    std::string gameMsg_;
    bool online_ = false, demo_ = false, local_ = false;
    std::string notified_;   // the turn it was last called for
    std::string thingsMsg_, pendingThings_;   // "" until there has been one
    double water_ = -1e30;
    uint64_t thingsSentAt_ = 0;
    double lastBlast_ = 0;                    // the newest explosion passed on
    std::deque<uint64_t> blasts_;             // when the last ones went, to pass on no more than a few a second
    std::map<std::string, Round> rounds_;
    std::map<std::string, Puzzle> warm_;   // warm-up puzzles given and not yet answered, by puzzle id
    std::deque<std::string> warmOrder_;
    std::map<std::string, std::string> warmReplies_;   // command id -> the warmup / warmup.graded it got, the last few
    std::deque<std::string> warmReplyOrder_;
    bool warmGiven_ = false;
    uint64_t warmAt_ = 0;
    std::map<std::string, std::string> acks_;
    std::deque<std::string> ackOrder_;
};
}  // namespace melange::launcher::phone
