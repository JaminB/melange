#include "launcher/phone/brain.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <cstdlib>
#include <memory>

#include "oasis/standalone/json_write.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
std::string Str(const json::Value& o, const char* k, size_t cap = 120) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() ? v->string.substr(0, cap) : std::string();
}
bool Flag(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsBool() && v->boolean;
}
double Num(const json::Value& o, const char* k, double def = 0) {
    const json::Value* v = o.Get(k);
    return v && v->IsNumber() && std::isfinite(v->number) ? v->number : def;
}
std::string NumJson(double d) {
    if (!std::isfinite(d)) return "0";
    char b[32];
    if (d == std::floor(d) && std::fabs(d) < 9e15) snprintf(b, sizeof b, "%lld", static_cast<long long>(d));
    else snprintf(b, sizeof b, "%.9g", d);
    return b;
}
// An id from the game (a weapon, a worm): a short string or a number, re-written; "" for anything else.
std::string Scalar(const json::Value* v) {
    if (v && v->IsNumber() && std::isfinite(v->number)) return NumJson(v->number);
    if (v && v->IsString() && v->string.size() <= 80) return "\"" + jm::Escape(v->string) + "\"";
    return {};
}
// Between two `state` messages: a little under the game channel's 200 ms, so an early sample is not dropped.
constexpr uint64_t kStateGapMs = 150;
constexpr int kMaxSide = 168;   // cells of the terrain grid each way: a full one still fits a frame
constexpr size_t kMaxThings = 96, kBlastsASecond = 8;
constexpr double kDeep = 20;    // this far under the water, a thing is not on the screen
constexpr int kMaxStops = 3;
// The map's rings: one walk limit for each of the 6 levels, and a weapon's blast, in game units.
constexpr size_t kLevels = 6;
constexpr double kMaxReach = 5000, kMaxBlast = 1000;
// Weapon pictures (section 12): a relay takes 30 messages a second from the helper and everything else has to fit too.
constexpr double kIconsASecond = 8, kIconBurst = 24;
constexpr size_t kMaxWeapons = 128, kMaxWant = 8, kMaxIconQueue = 128, kMaxIconsKept = 256;
constexpr size_t kMaxIconChars = 40000;            // base64 of a 64x64 PNG, with room: one message, well under a frame
constexpr uint64_t kWeaponsWaitMs = 1000, kWeaponsAgainMs = 10000;
// "[x,y,z]" from the phone's array of three numbers, or "".
std::string Point(const json::Value& d) {
    if (!d.IsArray() || d.items.size() != 3) return {};
    for (const json::Value& x : d.items)
        if (!x.IsNumber() || !std::isfinite(x.number) || std::fabs(x.number) > 1e7) return {};
    return "[" + NumJson(d.items[0].number) + "," + NumJson(d.items[1].number) + "," + NumJson(d.items[2].number) + "]";
}
// "[x,y,z]" in whole units from {x,y,z}, or "".
std::string Place(const json::Value* p, double* y = nullptr) {
    if (!p || !p->IsObject()) return {};
    double v[3];
    const char* const keys[] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i) {
        const json::Value* n = p->Get(keys[i]);
        if (!n || !n->IsNumber() || !std::isfinite(n->number) || std::fabs(n->number) > 1e7) return {};
        v[i] = std::round(n->number);
    }
    if (y) *y = v[1];
    return "[" + NumJson(v[0]) + "," + NumJson(v[1]) + "," + NumJson(v[2]) + "]";
}
bool Base64Url(const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}
bool IconHash(const std::string& s) {
    return s.size() == 32 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
bool Base64Std(const std::string& s) {
    return !s.empty() && s.size() % 4 == 0 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=';
    });
}
bool TurnKey(const std::string& s) {
    const size_t c = s.find(':');
    if (c == std::string::npos || c == 0 || c + 1 == s.size() || s.size() > 40) return false;
    for (size_t i = 0; i < s.size(); ++i)
        if (i != c && (s[i] < '0' || s[i] > '9')) return false;
    return true;
}

const char* Words(const std::string& code) {
    if (code == "ok") return "Got it.";
    if (code == "stale_turn") return "That turn is over.";
    if (code == "not_your_turn") return "It isn't your turn.";
    if (code == "bad_weapon") return "That weapon can't be used right now. Pick another.";
    if (code == "bad_target") return "That worm can't be targeted with this weapon. Pick another.";
    if (code == "bad_level") return "The game didn't accept that answer.";
    if (code == "duplicate") return "You've already answered this turn.";
    if (code == "too_late") return "Too late for this turn.";
    if (code == "bad_move") return "That move isn't possible in this position.";
    if (code == "not_ready") return "Your weapons aren't ready yet. Try again in a moment.";
    if (code == "no_game") return "Your PC can't reach the game right now. Try again in a moment.";
    if (code == "no_mentat") return "Turn on the Mentat plugin in Melange on your PC, then restart the game.";
    if (code == "changed") return "That has just changed. Look again.";
    if (code == "busy") return "Your PC is already on it.";
    if (code == "not_now") return "That can't be done right now.";
    if (code == "too_soon") return "Give it a few minutes before trying again.";
    if (code == "replaced") return "Your newer order counts.";
    if (code == "not_allowed") return "Only the phone that set up this PC can do that.";
    if (code == "full") return "Three guests are in already. Remove one first.";
    if (code == "bad_seat") return "That player isn't connected any more.";
    if (code == "old_game") return "Update Melange and Mentat on your PC to play with several phones.";
    if (code == "no_puzzles") return "This copy of Melange has no puzzles. Update Melange on your PC.";
    return "That didn't work. Try again.";
}
std::string CommandCode(const GameApi::Command& c) {
    if (c.status == GameApi::Status::Unreachable) return "no_game";
    if (c.status == GameApi::Status::NoMentat) return "no_mentat";
    if (c.ok) return "ok";
    for (const char* k : {"stale_turn", "not_your_turn", "bad_weapon", "bad_target", "bad_level", "duplicate", "too_late"})
        if (c.code == k) return k;
    return "refused";
}
}  // namespace

constexpr uint64_t kUnknownMs = 3000, kAskMentatMs = 2000;
constexpr const char* kAskFirst = "Something needs doing on the PC. Ask the first player to look at their phone.";

bool GuestMay(const std::string& type) {
    for (const char* t : {"sync", "order", "answer", "ping", "icons", "warmup", "warmup.answer", "seat.name", "seat.leave", "seat.wish", "seat.ready", "chat.send", "video"})
        if (type == t) return true;
    return type.rfind("rtc.", 0) == 0;
}

Brain::Brain(GameApi& game, Puzzles& puzzles, Send send, Clock clock, bool guest)
    : game_(game), puzzles_(puzzles), send_(std::move(send)), clock_(std::move(clock)), guest_(guest), seat_(guest ? -1 : 0) {}

void Brain::SetSeat(int place, int people, const std::string& match) {
    if (place == kUnknown) {
        if (!unknownUntil_) unknownUntil_ = clock_() + kUnknownMs;
        place = -1;
    } else {
        if (unknownUntil_) wantPoll_ = true;   // what was held back
        unknownUntil_ = 0;
        seatOf_ = match;
    }
    if (guest_ && place == -1 && !unknownUntil_ && inMatch_ && had_.place >= 0) {   // not its match any more, after the game was away
        seat_ = -1;
        people_ = people;
        ClearMatch();
        wantPoll_ = true;
        return SendStatus(false);
    }
    if (place == seat_ && people == people_) return;
    seat_ = place;
    people_ = people;
    if (!guest_ || !inMatch_) return;
    const bool back = place >= 0 && place == had_.place && people == had_.people && matchSerial_ == had_.serial && match == had_.match;
    // Nothing of the team it had stays with it: not its options, its puzzle or its result.
    if (!back) ClearMatch();
    else reoffer_ = true;
    if (place >= 0) had_ = {place, people, matchSerial_, match};
    wantPoll_ = true;
    SendStatus(false);
}

// What a guest is told: they are not at the PC, and it is not theirs.
const char* Brain::Say(const std::string& code) const {
    if (guest_) {
        if (code == "too_soon") return "Give it a moment, then try again.";
        if (code == "no_game") return "The PC can't reach the game right now. Try again in a moment.";
        if (code == "busy") return "The PC is already on it.";
        if (code == "not_allowed") return "Only the first player's phone can do that.";
        if (code == "no_mentat" || code == "old_game" || code == "no_puzzles") return kAskFirst;
        if (code == "changed") return "";   // seat.wish: the new cards are on the screen
    }
    return Words(code);
}

// Whether this game's Mentat knows several phones: asked at the menu too, so that nobody is let in for nothing. One that does not
// answer, or is not there, may still be loading.
void Brain::AskMentat() {
    if (guest_ || several_ >= 0 || asking_ || clock_() < askAt_) return;
    asking_ = true;
    askAt_ = clock_() + kAskMentatMs;
    Submit([this, game = &game_, epoch = asks_]() -> std::function<void()> {
        auto s = std::make_shared<json::Value>();
        const GameApi::Status st = game->State(s.get());
        return [this, epoch, st, s] {
            if (epoch != asks_) return;
            asking_ = false;
            if (st == GameApi::Status::Ok && s->IsObject() && several_ < 0) several_ = s->Get("phones") ? 1 : 0;
        };
    }, false);
}

std::string Brain::Game() const { return !connected_ ? "closed" : inMatch_ ? "match" : "menu"; }
std::vector<int> Brain::PhoneTeams(size_t people) const {
    std::vector<int> out;
    if (!InMatch() || slots_.size() < people) return out;
    for (const std::string& slot : slots_) {
        if (std::find(teamIds_.begin(), teamIds_.end(), slot) == teamIds_.end()) return {};
        out.push_back(std::atoi(slot.c_str()));
    }
    return out;
}

bool Brain::Controller() const { return InMatch() && !team_.empty() && !mentatMissing_; }

void Brain::SendStatus(bool force) {
    jm::Obj o;
    o.Str("type", "status").Str("game", Game()).Bool("controller", Controller());
    if (!problem_.empty()) o.Str("message", guest_ ? kAskFirst : problem_);
    if (directOffered_) o.Bool("direct", true);
    if (videoOffered_) o.Bool("video", true);
    std::string msg = o.End();
    if (!force && msg == statusMsg_) return;
    statusMsg_ = std::move(msg);
    send_(statusMsg_);
}

void Brain::Submit(Work work, bool command) {
    if (run_) run_(std::move(work), command);
    else if (auto done = work()) done();
}

void Brain::SetConnected(bool connected) {
    if (connected == connected_) return SendStatus(false);
    connected_ = connected;
    if (!connected) {
        ++epoch_;
        polling_ = readingOptions_ = readingTerrain_ = false;
        for (auto& [turn, r] : rounds_) r.sending = false;
        // The rounds are kept: a lost connection must not buy a second puzzle for the same turn. The phone hears the
        // game "closed" and drops what it showed, so the round is sent again once the same turn is back.
        reoffer_ = true;
        inMatch_ = mentatMissing_ = online_ = demo_ = false;
        team_.clear();
        several_ = -1;   // the next game may have another Mentat
        asking_ = false;
        askAt_ = 0;
        ++asks_;
        watch_ = false;
        asked_ = {};
        askedMatch_.clear();
        seatMatch_.clear();
        slots_.clear();
        teamIds_.clear();
        turn_.clear();
        turnMsg_.clear();
        optionsMsg_.clear();
        optionsTurn_.clear();
        stateMsg_.clear();
        pendingState_.clear();
        weapons_.clear();
        stops_ = 0;
        hides_ = false;
        terrain_ = {};
        thingsMsg_.clear();
        pendingThings_.clear();
        lastBlast_ = 0;   // the next game counts from 1
        readingWeapons_ = readingIcons_ = weaponsReady_ = noWeapons_ = false;   // the next game may be newer
        weaponsAt_ = 0;
        weaponsMsg_.clear();
        iconHashes_.clear();
        iconQueue_.clear();
    }
    wantPoll_ = connected;
    SendStatus(false);
}

void Brain::SetProblem(const std::string& words) {
    problem_ = words;
    SendStatus(false);
}

void Brain::ClearMatch() {
    ++epoch_;
    asked_ = {};
    askedMatch_.clear();
    polling_ = readingOptions_ = readingTerrain_ = false;
    readingWeapons_ = readingIcons_ = weaponsReady_ = false;
    weaponsAt_ = 0;
    weaponsMsg_.clear();
    iconHashes_.clear();
    iconQueue_.clear();
    rounds_.clear();
    had_ = {};
    weapons_.clear();
    stops_ = 0;
    hides_ = false;
    turn_.clear();
    phase_.clear();
    team_.clear();
    turnMsg_.clear();
    optionsMsg_.clear();
    optionsTurn_.clear();
    resultMsg_.clear();
    resultTurn_.clear();
    stateMsg_.clear();
    pendingState_.clear();
    terrain_ = {};
    thingsMsg_.clear();
    pendingThings_.clear();
    optionsReady_ = hasLevel_ = yours_ = mentatMissing_ = watch_ = false;
    seatMatch_.clear();
    slots_.clear();
    teamIds_.clear();
    notified_.clear();   // the next match's turn keys can repeat this one's after a restart of the game
}

void Brain::OnGameState(const json::Value& s) {
    if (!s.IsObject()) return;
    const json::Value* m = s.Get("match");
    const bool inMatch = m && m->IsObject() && Flag(*m, "inMatch") && !Flag(*m, "attract");
    const long long serial = static_cast<long long>(Num(s, "matchSerial", -1));
    demo_ = m && m->IsObject() && Flag(*m, "attract");
    online_ = inMatch && Flag(*m, "online");
    const json::Value* online = inMatch ? m->Get("online") : nullptr;
    local_ = online && online->IsBool() && !online->boolean;
    if (!inMatch) {
        if (inMatch_ || !rounds_.empty()) ClearMatch();
        inMatch_ = false;
        return SendStatus(false);
    }
    if (!inMatch_ || serial != matchSerial_) {
        if (matchSerial_ != serial) ClearMatch();
        matchSerial_ = serial;
        if (guest_ && seat_ >= 0) had_ = {seat_, people_, serial, seatOf_};   // placed before it heard of the match
        inMatch_ = true;
        wantPoll_ = true;
        SendStatus(false);
    }
    turnMs_ = static_cast<long long>(Num(*m, "turnMs"));
    // Who plays a team from a phone, by name. A list with fewer teams than people says nothing about who has which.
    auto called = [&](const json::Value& team) {
        const auto at = std::find(slots_.begin(), slots_.end(), NumJson(Num(team, "slot")));
        const size_t k = static_cast<size_t>(at - slots_.begin());
        return slots_.size() >= names_.size() && k < names_.size() && !names_[k].empty() ? names_[k] : Str(team, "name");
    };
    jm::Arr teams, worms;
    teamIds_.clear();
    if (const json::Value* ts = s.Get("teams"); ts && ts->IsArray())
        for (const json::Value& t : ts->items)
            if (t.IsObject()) {
                teamIds_.push_back(NumJson(Num(t, "slot")));
                teams.Raw(jm::Obj()
                              .Raw("id", NumJson(Num(t, "slot")))
                              .Str("name", called(t))
                              // The colour the player sees on the PC follows the alliance: 0 red, 1 blue, 2 green, 3 yellow.
                              .Raw("colour", NumJson(static_cast<int>(Num(t, "alliance", Num(t, "slot"))) & 3))
                              .Bool("active", Flag(t, "active"))
                              .Bool("yours", !team_.empty() && NumJson(Num(t, "slot")) == team_)
                              .End());
            }
    if (const json::Value* ws = s.Get("worms"); ws && ws->IsArray())
        for (const json::Value& w : ws->items) {
            if (!w.IsObject()) continue;
            const json::Value* p = w.Get("pos");
            // Positions rounded to a tenth of a unit: a worm standing still is not news.
            auto at = [&](const char* k) { return NumJson(p && p->IsObject() ? std::round(Num(*p, k) * 10) / 10 : 0); };
            worms.Raw(jm::Obj()
                          .Raw("id", NumJson(Num(w, "slot")))
                          .Raw("team", NumJson(Num(w, "team")))
                          .Str("name", Str(w, "name"))
                          .Raw("pos", "[" + at("x") + "," + at("y") + "," + at("z") + "]")
                          .Raw("hp", NumJson(Flag(w, "alive") ? Num(w, "health") : 0))
                          .Bool("active", Flag(w, "active"))
                          .End());
        }
    water_ = Num(*m, "waterLevel", -1e30);
    const double up = Num(*m, "activeWorm", -1);   // the worm whose turn it is: a worm's `active` says only that its slot is in use
    pendingState_ = jm::Obj()
                        .Str("type", "state")
                        .Raw("teams", teams.End())
                        .Raw("worms", worms.End())
                        .Raw("up", up >= 0 ? NumJson(up) : "null")
                        .Raw("water", NumJson(Num(*m, "waterLevel")))
                        .Raw("wind", jm::Obj().Raw("speed", NumJson(Num(*m, "windSpeed"))).Raw("dir", NumJson(Num(*m, "windDir"))).End())
                        .End();
    // At most about five times a second; Poll sends what was held back.
    if (pendingState_ != stateMsg_ && clock_() - stateSentAt_ >= kStateGapMs) {
        stateMsg_ = pendingState_;
        stateSentAt_ = clock_();
        send_(stateMsg_);
    }
}

// Only what is on the screen goes on: a kind and a place. Nothing of a crate's contents, a mine's fuse or a weapon's name.
void Brain::OnEntities(const json::Value& list) {
    if (!list.IsArray() || !inMatch_ || !Shown()) return;
    jm::Arr items;
    size_t n = 0;
    for (const json::Value& e : list.items) {
        if (!e.IsObject() || n >= kMaxThings) continue;
        const std::string kind = Str(e, "kind", 16);
        const char* what = nullptr;
        if (kind == "Crate") what = "crate";
        else if (kind == "Projectile") {
            const std::string label = Str(e, "label", 16);
            what = label.rfind("Landmine", 0) == 0 || label.rfind("LandMine", 0) == 0 ? "mine" : "shot";
        } else continue;
        // A shell's `pos` is where it was fired from: without `at` there is nothing true to show.
        double y = 0;
        const std::string at = Place(e.Get(kind == "Projectile" ? "at" : "pos"), &y);
        const double id = Num(e, "handle", -1);
        if (at.empty() || id < 0 || y < water_ - kDeep) continue;
        items.Raw(jm::Obj().Raw("id", NumJson(id)).Str("kind", what).Raw("pos", at).End());
        ++n;
    }
    pendingThings_ = jm::Obj().Str("type", "things").Raw("items", items.End()).End();
    if (thingsMsg_.empty() && !n) thingsMsg_ = pendingThings_;   // nothing yet is not news
    FlushThings();
}

void Brain::FlushThings() {
    if (pendingThings_ == thingsMsg_ || clock_() - thingsSentAt_ < kStateGapMs) return;
    thingsMsg_ = pendingThings_;
    thingsSentAt_ = clock_();
    send_(thingsMsg_);
}

void Brain::OnExplosions(const json::Value& list) {
    if (!list.IsArray() || !inMatch_ || !Shown()) return;
    for (const json::Value& e : list.items) {
        if (!e.IsObject()) continue;
        const double n = Num(e, "n");
        if (n <= lastBlast_) continue;
        lastBlast_ = n;
        const std::string at = Place(e.Get("pos"));
        while (!blasts_.empty() && clock_() - blasts_.front() >= 1000) blasts_.pop_front();
        if (at.empty() || blasts_.size() >= kBlastsASecond) continue;
        blasts_.push_back(clock_());
        send_(jm::Obj().Str("type", "boom").Raw("pos", at).Raw("radius", NumJson(std::round(std::clamp(Num(e, "radius"), 0.0, 2000.0)))).End());
    }
}

long long Brain::TurnMsLeft() const {
    const bool running = phase_ == "ordering" || phase_ == "acting";
    return std::max<long long>(0, msLeft_ - (running ? static_cast<long long>(clock_() - msLeftAt_) : 0));
}

long long Brain::Reserve() const { return turnMs_ > 0 && turnMs_ < 2 * kAnswerReserveMs ? turnMs_ / 2 : kAnswerReserveMs; }

void Brain::SendTurn() {
    turnMsg_ = jm::Obj().Str("type", "turn").Str("turn", turn_).Str("phase", phase_).Bool("yours", yours_).Int("msLeft", TurnMsLeft()).End();
    send_(turnMsg_);
}

void Brain::SendPuzzle(const Round& r) {
    const long long left = std::max<long long>(0, TurnMsLeft() - Reserve() - kAnswerTravelMs);
    send_(r.puzzle + ",\"msLeft\":" + std::to_string(left) + "}");
}

// `best` and `gave` ride along once there is an answer (never with a level the game settled by itself, and never before it):
// the best move of the puzzle in UCI and the points this answer gave up, rounded.
void Brain::SendGraded(const std::string& turn, int level) {
    jm::Obj o;
    o.Str("type", "graded").Str("turn", turn).Int("level", level);
    if (const auto it = rounds_.find(turn); it != rounds_.end() && it->second.has && it->second.gave >= 0)
        o.Str("best", it->second.data.Best().first).Int("gave", static_cast<long long>(std::llround(std::min(100.0, it->second.gave))));
    send_(o.End());
}

bool Brain::TurnPuzzleOpen() const {
    if (!connected_ || !yours_ || phase_ != "ordering") return false;
    const auto it = rounds_.find(turn_);
    return it != rounds_.end() && it->second.has && it->second.level == kNoLevel;
}

void Brain::OnMentat(const json::Value& s) {
    if (!s.IsObject()) return;
    const std::string team = Scalar(s.Get("team")), turn = Str(s, "turn", 40);
    std::string teamNow = team == "-1" ? std::string() : team;
    bool yours = Flag(s, "yours"), alone = true;   // alone: no other phone has a team here
    const json::Value* phones = s.Get("phones");   // (an empty list from Lua is `{}`)
    several_ = phones ? 1 : 0;
    asked_ = {};
    if (phones) {
        std::vector<std::string> slots;
        if (phones->IsArray())
            for (const json::Value& p : phones->items)
                if (std::string slot = Scalar(&p); !slot.empty() && slots.size() < 8) slots.push_back(std::move(slot));
        alone = slots.size() < 2;
        slots_ = slots;
        watch_ = !slots.empty();
        // A list with fewer teams than people says nothing about who has which.
        const bool counted = !guest_ || slots.size() >= static_cast<size_t>(people_);
        std::string turnTeam = Scalar(s.Get("turnTeam"));
        if (turnTeam.empty()) turnTeam = teamNow;
        if (TurnKey(turn)) {
            // (a turn of the next match may be here before the `state` channel says it is another: it is for nobody's seat yet)
            const std::string match = turn.substr(0, turn.find(':'));
            if (askedMatch_.empty()) askedMatch_ = match;
            if (yours && match == askedMatch_ && Str(s, "phase", 16) == "ordering" && std::find(slots.begin(), slots.end(), turnTeam) != slots.end())
                asked_ = {turn, std::atoi(turnTeam.c_str())};
        }
        teamNow = counted && seat_ >= 0 && seat_ < static_cast<int>(slots.size()) ? slots[static_cast<size_t>(seat_)] : std::string();
        if (guest_ && TurnKey(turn)) {
            // The seat is for one match. A turn of the next one may be here before the `state` channel says it is another.
            const std::string match = turn.substr(0, turn.find(':'));
            if (seatMatch_.empty()) seatMatch_ = match;
            if (match != seatMatch_) teamNow.clear();
        }
        yours = yours && !teamNow.empty() && turnTeam == teamNow;
    } else if (guest_) {   // a Mentat that knows one phone: the owner's
        watch_ = !teamNow.empty();
        teamNow.clear();
        yours = false;
    }
    if (teamNow != team_) {
        team_ = teamNow;
        SendStatus(false);
    }
    if (!TurnKey(turn)) {
        turn_.clear();
        turnMsg_.clear();
    } else {
        const std::string phase = Str(s, "phase", 16);
        if (phase != "waiting" && phase != "ordering" && phase != "acting" && phase != "done") return;
        const long long ms = std::max<long long>(0, static_cast<long long>(Num(s, "msLeft")));
        // A new turn, phase or owner, or a clock that moved by itself (a pause, a crate): the phone hears it.
        const bool news = turn != turn_ || phase != phase_ || yours != yours_ || turnMsg_.empty() || std::llabs(ms - TurnMsLeft()) > 1500;
        if (turn != turn_) optionsReady_ = false;
        turn_ = turn;
        phase_ = phase;
        yours_ = yours;
        msLeft_ = ms;
        msLeftAt_ = clock_();
        if (news) SendTurn();
        if (yours_ && phase_ == "ordering" && notified_ != turn_ && (!notify_ || notify_())) notified_ = turn_;

        // What another phone's player earned is told only by the game.
        const json::Value* level = yours_ || (!phones && !guest_) ? s.Get("level") : nullptr;
        hasLevel_ = level && level->IsNumber() && level->number >= 0 && level->number <= 6;
        if (hasLevel_) {
            // Answered already (before a restart of this helper, or by the game's own default): no new puzzle.
            Round& r = rounds_[turn_];
            if (r.level == kNoLevel) {
                r.level = static_cast<int>(level->number);
                r.closed = true;
                // The game settled on another level before ours reached it.
                if (r.pending != kNoLevel && r.pending != r.level) Ack(r.ackId, "too_late");
                // A level that is not the phone's answer reveals nothing: the answer did not count.
                if (r.pending != r.level) r.gave = -1;
                r.pending = kNoLevel;
                SendGraded(turn_, r.level);
            }
        }
        if (reoffer_) {
            reoffer_ = false;
            ResendRound();
        }
    }
    // This team's last result: in `results` by its team, or the only one there is.
    const json::Value* mine = nullptr;
    if (const json::Value* rs = phones && !team_.empty() ? s.Get("results") : nullptr; rs && rs->IsArray())
        for (const json::Value& r : rs->items)
            if (r.IsObject() && Scalar(r.Get("team")) == team_) mine = &r;
    if (const json::Value* r = s.Get("result"); !mine && r && r->IsObject()) {
        const std::string of = Scalar(r->Get("team"));
        if (!phones ? !guest_ : !team_.empty() && (of.empty() ? alone && !guest_ : of == team_)) mine = r;
    }
    if (mine) OnResult(*mine, yours_ || !phones ? turn_ : std::string());
}

void Brain::OnResult(const json::Value& r, const std::string& fallbackTurn) {
    std::string turn = Str(r, "turn", 40);
    if (turn.empty()) turn = fallbackTurn;
    if (!TurnKey(turn)) return;
    jm::Obj o;
    o.Str("type", "result").Str("turn", turn).Raw("level", NumJson(Num(r, "level", 1))).Bool("arrived", Flag(r, "arrived")).Bool("fired", Flag(r, "fired"));
    const std::string weapon = Scalar(r.Get("weapon"));
    o.Raw("weapon", weapon.empty() ? std::string("null") : weapon).Str("reason", Str(r, "reason", 200));
    // What the walk did and brought in, when the game says.
    if (Flag(r, "move")) o.Bool("move", true);
    if (const json::Value* ss = r.Get("stops"); ss && ss->IsArray() && !ss->items.empty()) {
        jm::Arr reached;
        for (size_t i = 0; i < ss->items.size() && i < kMaxStops; ++i) reached.Raw(ss->items[i].IsBool() && ss->items[i].boolean ? "true" : "false");
        o.Raw("stops", reached.End());
    }
    // What was shot at, whether it walked to get the shot, and what was asked for when something else was used.
    if (const std::string target = Scalar(r.Get("target")); !target.empty()) o.Raw("target", target);
    if (Flag(r, "closer")) o.Bool("closer", true);
    // Whether the worm got to where it was told to hide after the shot: only from a game that took such an order.
    if (const json::Value* h = r.Get("hid"); h && h->IsBool()) o.Bool("hid", h->boolean);
    if (const json::Value* a = r.Get("asked"); a && a->IsObject()) {
        jm::Obj asked;
        for (const char* k : {"weapon", "target"})
            if (const std::string v = Scalar(a->Get(k)); !v.empty()) asked.Raw(k, v);
        o.Raw("asked", asked.End()).Str("why", Str(r, "why", 16));
    }
    for (const char* k : {"crates", "health"})
        if (const double n = std::floor(Num(r, k)); n > 0 && n < 1e6) o.Raw(k, NumJson(n));
    if (const json::Value* gs = r.Get("gained"); gs && gs->IsArray() && !gs->items.empty()) {
        jm::Arr gained;
        for (size_t i = 0; i < gs->items.size() && i < 8; ++i) {
            const json::Value& g = gs->items[i];
            const std::string id = g.IsObject() ? Scalar(g.Get("id")) : std::string();
            const double n = g.IsObject() ? std::floor(Num(g, "count")) : 0;
            if (!id.empty() && n > 0 && n < 1e6) gained.Raw(jm::Obj().Raw("id", id).Str("name", Str(g, "name", 60)).Raw("count", NumJson(n)).End());
        }
        o.Raw("gained", gained.End());
    }
    std::string msg = o.End();
    if (turn == resultTurn_ && msg == resultMsg_) return;
    resultTurn_ = turn;
    resultMsg_ = std::move(msg);
    send_(resultMsg_);
}

void Brain::ReadOptions() {
    // The game has options for the phone's own turn only. The last ones are kept: an order for "next" is made from them.
    if (!Controller() || turn_.empty() || !yours_) return;
    if (optionsTurn_ == turn_ && (optionsReady_ || (!weapons_.empty() && phase_ != "ordering" && phase_ != "waiting"))) return;
    if (optionsTurn_ == turn_ && clock_() - optionsAt_ < 1000) return;
    if (readingOptions_) return;
    optionsAt_ = clock_();
    optionsTurn_ = turn_;
    readingOptions_ = true;
    Submit([this, game = &game_, turn = turn_, epoch = epoch_]() -> std::function<void()> {
        auto o = std::make_shared<json::Value>();
        const GameApi::Status st = game->Options(turn, o.get());
        return [this, turn, epoch, st, o] {
            if (epoch != epoch_) return;
            readingOptions_ = false;
            if (st == GameApi::Status::Ok && turn == turn_) OnOptions(*o);
        };
    }, false);
}

void Brain::OnOptions(const json::Value& o) {
    if (!o.IsObject()) return;
    std::vector<Weapon> weapons;
    jm::Arr list;
    if (const json::Value* ws = o.Get("weapons"); ws && ws->IsArray())
        for (const json::Value& w : ws->items) {
            if (!w.IsObject() || weapons.size() >= 128) continue;
            Weapon wp;
            wp.id = Scalar(w.Get("id"));
            if (wp.id.empty()) continue;
            jm::Arr targets;
            if (const json::Value* ts = w.Get("targets"); ts && ts->IsArray())
                for (const json::Value& t : ts->items)
                    if (const std::string s = Scalar(&t); !s.empty() && wp.targets.size() < 64) {
                        wp.targets.push_back(s);
                        targets.Raw(s);
                    }
            jm::Obj entry;
            entry.Raw("id", wp.id).Str("name", Str(w, "name")).Raw("ammo", NumJson(Num(w, "ammo"))).Raw("targets", targets.End());
            // Which of them have a shot from where the worm stands (left out, it is all of them), which after a walk and the
            // level that takes, and which have none. An empty list from Lua is `{}`.
            const json::Value* levels = w.Get("walkLevel");
            for (const char* k : {"here", "walk", "none"}) {
                const json::Value* hs = w.Get(k);
                if (!hs) continue;
                const bool walk = std::string_view(k) == "walk";
                jm::Arr some, level;
                size_t n = 0;
                if (hs->IsArray())
                    for (size_t i = 0; i < hs->items.size() && n < 64; ++i) {
                        const std::string s = Scalar(&hs->items[i]);
                        if (std::find(wp.targets.begin(), wp.targets.end(), s) == wp.targets.end()) continue;
                        some.Raw(s);
                        const json::Value* l = walk && levels && levels->IsArray() && i < levels->items.size() ? &levels->items[i] : nullptr;
                        level.Raw(NumJson(std::clamp(l && l->IsNumber() ? std::floor(l->number) : 1.0, 1.0, 6.0)));
                        ++n;
                    }
                entry.Raw(k, some.End());
                if (walk) entry.Raw("walkLevel", level.End());
            }
            // The radius of its one blast, for the circle round the target on the map: only a sensible size.
            if (const double b = std::floor(Num(w, "blast")); b >= 1 && b <= kMaxBlast) entry.Raw("blast", NumJson(b));
            list.Raw(entry.End());
            weapons.push_back(std::move(wp));
        }
    weapons_ = std::move(weapons);
    const bool ready = Flag(o, "ready"), finds = Flag(o, "finds"), searched = Flag(o, "searched");
    // Such a game goes on looking for shots a walk away while the phone's player thinks: it is read until that is done, or the turn is played.
    optionsReady_ = ready && (!finds || searched);
    stops_ = static_cast<int>(std::clamp(Num(o, "stops"), 0.0, static_cast<double>(kMaxStops)));
    hides_ = Flag(o, "hide");
    const std::string worm = Scalar(o.Get("worm"));
    jm::Obj out;
    out.Str("type", "options")
        .Str("turn", turn_)
        .Raw("worm", worm.empty() ? std::string("null") : worm)
        .Bool("ready", ready)
        .Raw("weapons", list.End());
    if (stops_) out.Int("stops", stops_);
    if (finds) out.Bool("finds", true);
    if (finds && searched) out.Bool("searched", true);
    if (hides_) out.Bool("hide", true);
    // Each level's walk limit (1 to 6), for the rings round the worm: whole units, all six or none.
    if (const json::Value* rs = o.Get("reach"); rs && rs->IsArray() && rs->items.size() == kLevels) {
        jm::Arr reach;
        bool good = true;
        for (const json::Value& x : rs->items) {
            good = good && x.IsNumber() && std::isfinite(x.number) && x.number >= 0 && x.number <= kMaxReach;
            if (good) reach.Raw(NumJson(std::floor(x.number)));
        }
        if (good) out.Raw("reach", reach.End());
    }
    std::string msg = out.End();
    if (msg == optionsMsg_) return;
    optionsMsg_ = std::move(msg);
    send_(optionsMsg_);
}

std::string Brain::TerrainMsg(size_t from, size_t rows) const {
    std::string data;
    data.reserve(rows * terrain_.width);
    for (size_t j = from; j < from + rows; ++j) data += terrain_.rows[j];
    // head is a JSON object left open; data is checked to be base64, so it needs no escaping.
    return terrain_.head + ",\"rev\":" + std::to_string(terrain_.rev) + ",\"from\":" + std::to_string(from) + ",\"data\":\"" + data + "\"}";
}

void Brain::ReadTerrain() {
    if (!Shown() || readingTerrain_) return;
    readingTerrain_ = true;
    Submit([this, game = &game_, map = terrain_.map, rev = terrain_.rev, epoch = epoch_]() -> std::function<void()> {
        auto t = std::make_shared<json::Value>();
        const GameApi::Status st = game->Terrain(map, rev, t.get());
        return [this, epoch, st, t] {
            if (epoch != epoch_) return;
            readingTerrain_ = false;
            if (st == GameApi::Status::Ok && Shown()) OnTerrain(*t);
        };
    }, false);
}

void Brain::OnTerrain(const json::Value& t) {
    if (!t.IsObject() || !Flag(t, "ready")) return;
    // Everything is checked before any of it is kept: sizes, and that the rows are whole and plain base64.
    const std::string map = Str(t, "map", 41), data = Str(t, "data", kMaxSide * kMaxSide * 4 / 3 + 1);
    const double cols = Num(t, "cols"), rows = Num(t, "rows"), from = Num(t, "from", -1), rev = Num(t, "rev");
    const double cell = Num(t, "cell"), step = Num(t, "step");
    if (data.empty() || map.empty() || map.size() > 40 || !(cols >= 3 && cols <= kMaxSide) || cols != std::floor(cols) ||
        static_cast<int>(cols) % 3 || !(rows >= 1 && rows <= kMaxSide) || rows != std::floor(rows) || !(cell > 0 && step > 0) ||
        !(rev >= 1 && rev < 1e15) || !Base64Url(data))
        return;
    const size_t width = static_cast<size_t>(cols) / 3 * 4, height = static_cast<size_t>(rows), count = data.size() / width;
    if (data.size() % width || !(from >= 0 && from == std::floor(from)) || static_cast<size_t>(from) + count > height) return;
    const bool fresh = terrain_.rows.empty() || map != terrain_.map || width != terrain_.width || height != terrain_.rows.size();
    if (fresh) {
        if (from != 0 || count != height) {
            terrain_ = {};   // not what was asked for: ask for everything next time
            return;
        }
        std::string head = jm::Obj()
                               .Str("type", "terrain")
                               .Str("map", map)
                               .Int("cols", static_cast<long long>(cols))
                               .Int("rows", static_cast<long long>(rows))
                               .Raw("cell", NumJson(cell))
                               .Raw("x0", NumJson(Num(t, "x0")))
                               .Raw("z0", NumJson(Num(t, "z0")))
                               .Raw("base", NumJson(Num(t, "base")))
                               .Raw("step", NumJson(step))
                               .End();
        head.pop_back();
        terrain_ = Terrain{map, std::move(head), 0, width, std::vector<std::string>(height)};
    }
    terrain_.rev = static_cast<long long>(rev);
    bool changed = fresh;
    for (size_t k = 0; k < count; ++k) {
        std::string row = data.substr(k * width, width);
        std::string& kept = terrain_.rows[static_cast<size_t>(from) + k];
        changed |= row != kept;
        kept = std::move(row);
    }
    if (changed) send_(TerrainMsg(static_cast<size_t>(from), count));
}

void Brain::OfferPuzzle() {
    if (!Controller() || turn_.empty() || !yours_ || phase_ != "ordering" || hasLevel_ || rounds_.count(turn_)) return;
    if (TurnMsLeft() - Reserve() - kAnswerTravelMs < kMinPuzzleMs) return;
    Round r;
    if (!puzzles_.Pick(&r.data)) return;
    r.has = true;
    jm::Arr moves;
    for (const auto& [move, l] : r.data.loss) moves.Str(move);
    // Left open: SendPuzzle adds msLeft.
    r.puzzle = jm::Obj().Str("type", "puzzle").Str("turn", turn_).Str("puzzle", r.data.id).Str("fen", r.data.fen).Raw("moves", moves.End()).End();
    r.puzzle.pop_back();
    SendPuzzle(rounds_.emplace(turn_, std::move(r)).first->second);
}

void Brain::Poll() {
    if (!connected_ || !inMatch_) {
        wantPoll_ = false;
        if (connected_) AskMentat();
        return;
    }
    if (pendingState_ != stateMsg_ && clock_() - stateSentAt_ >= kStateGapMs) {
        stateMsg_ = pendingState_;
        stateSentAt_ = clock_();
        send_(stateMsg_);
    }
    if (polling_) return;   // the last one is still out: what asked for this one is asked again
    wantPoll_ = false;
    polling_ = true;
    Submit([this, game = &game_, epoch = epoch_]() -> std::function<void()> {
        auto s = std::make_shared<json::Value>();
        const GameApi::Status st = game->State(s.get());
        return [this, epoch, st, s] {
            if (epoch != epoch_) return;
            polling_ = false;
            OnState(st, *s);
        };
    }, false);
}

void Brain::OnState(GameApi::Status st, const json::Value& s) {
    if (st == GameApi::Status::NoMentat) {
        mentatMissing_ = true;
        return SendStatus(false);
    }
    if (st != GameApi::Status::Ok) return;
    mentatMissing_ = false;
    // Whose team is whose is about to be known: until then this would only tell a player who was away for a moment that they
    // do not play.
    if (guest_ && unknownUntil_ && clock_() < unknownUntil_) return;
    OnMentat(s);
    SendStatus(false);
    GiveUp();
    Deliver(turn_);
    FlushThings();
    ReadOptions();
    OfferPuzzle();
    ReadTerrain();
    ReadWeapons();
}

// Again now and then: what a match makes live (renames, replacement icons, clones) is known only once it is running.
void Brain::ReadWeapons() {
    if (!Shown() || noWeapons_ || readingWeapons_) return;
    if (weaponsAt_ && clock_() - weaponsAt_ < (weaponsReady_ ? kWeaponsAgainMs : kWeaponsWaitMs)) return;
    weaponsAt_ = clock_();
    readingWeapons_ = true;
    Submit([this, game = &game_, epoch = epoch_]() -> std::function<void()> {
        auto w = std::make_shared<json::Value>();
        const GameApi::Status st = game->Weapons("{}", w.get());
        return [this, epoch, st, w] {
            if (epoch != epoch_) return;
            readingWeapons_ = false;
            if (st == GameApi::Status::NoMentat) noWeapons_ = true;   // an older game: the app draws its own
            else if (st == GameApi::Status::Ok && Shown()) OnWeapons(*w);
        };
    }, false);
}

void Brain::OnWeapons(const json::Value& w) {
    const json::Value* ws = w.IsObject() ? w.Get("weapons") : nullptr;
    if (!ws || !ws->IsArray()) return;
    weaponsReady_ = Flag(w, "ready");
    jm::Arr list;
    std::set<std::string> hashes;
    size_t n = 0;
    for (const json::Value& e : ws->items) {
        if (!e.IsObject() || n >= kMaxWeapons) continue;
        const std::string id = Str(e, "id", 81), name = Str(e, "name", 60), icon = Str(e, "icon", 33);
        if (id.empty() || id.size() > 80 || name.empty()) continue;
        jm::Obj o;
        o.Str("id", id).Str("name", name);
        if (IconHash(icon)) {
            o.Str("icon", icon);
            hashes.insert(icon);
        }
        list.Raw(o.End());
        ++n;
    }
    iconHashes_ = std::move(hashes);
    std::string msg = jm::Obj().Str("type", "weapons").Raw("list", list.End()).End();
    if (msg == weaponsMsg_) return;
    weaponsMsg_ = std::move(msg);
    send_(weaponsMsg_);
}

void Brain::WantIcons(const json::Value& m) {
    const json::Value* want = m.Get("want");
    if (!want || !want->IsArray()) return;
    for (size_t i = 0; i < want->items.size() && i < kMaxWant; ++i) {
        const json::Value& h = want->items[i];
        if (!h.IsString() || !iconHashes_.count(h.string) || iconQueue_.size() >= kMaxIconQueue) continue;
        if (std::find(iconQueue_.begin(), iconQueue_.end(), h.string) == iconQueue_.end()) iconQueue_.push_back(h.string);
    }
    PumpIcons();
}

void Brain::PumpIcons() {
    const uint64_t now = clock_();
    iconTokens_ = iconTokensAt_ ? std::min(kIconBurst, iconTokens_ + static_cast<double>(now - iconTokensAt_) * kIconsASecond / 1000) : kIconBurst;
    iconTokensAt_ = now;
    std::vector<std::string> missing;
    for (auto it = iconQueue_.begin(); it != iconQueue_.end();) {
        const auto png = iconPng_.find(*it);
        if (png == iconPng_.end()) {
            if (missing.size() < kMaxWant) missing.push_back(*it);
            ++it;
        } else if (iconTokens_ >= 1) {
            --iconTokens_;
            send_(jm::Obj().Str("type", "icon").Str("hash", *it).Str("png", png->second).End());
            it = iconQueue_.erase(it);
        } else ++it;
    }
    if (missing.empty() || readingIcons_ || !connected_) return;
    readingIcons_ = true;
    jm::Arr list;
    for (const std::string& h : missing) list.Str(h);
    Submit([this, game = &game_, params = jm::Obj().Raw("want", list.End()).End(), missing, epoch = epoch_]() -> std::function<void()> {
        auto r = std::make_shared<json::Value>();
        const GameApi::Status st = game->Weapons(params, r.get());
        return [this, epoch, st, r, missing] {
            if (epoch != epoch_) return;
            readingIcons_ = false;
            OnIcons(st == GameApi::Status::Ok ? *r : json::Value{}, missing);
        };
    }, false);
}

void Brain::OnIcons(const json::Value& reply, const std::vector<std::string>& asked) {
    if (const json::Value* list = reply.IsObject() ? reply.Get("icons") : nullptr; list && list->IsArray())
        for (const json::Value& e : list->items) {
            if (!e.IsObject()) continue;
            const std::string hash = Str(e, "hash", 33), png = Str(e, "png", kMaxIconChars + 1);
            if (std::find(asked.begin(), asked.end(), hash) == asked.end() || png.size() > kMaxIconChars || !Base64Std(png)) continue;
            if (iconPng_.size() >= kMaxIconsKept) iconPng_.clear();
            iconPng_[hash] = png;
        }
    // What the game did not give is dropped: the phone asks again if it still wants it.
    for (const std::string& h : asked)
        if (!iconPng_.count(h))
            if (const auto it = std::find(iconQueue_.begin(), iconQueue_.end(), h); it != iconQueue_.end()) iconQueue_.erase(it);
    PumpIcons();
}

void Brain::Ack(const std::string& id, const std::string& code) {
    const std::string ack = jm::Obj().Str("type", "ack").Str("re", id).Bool("ok", code == "ok").Str("code", code).Str("message", Say(code)).End();
    const auto [it, added] = acks_.insert_or_assign(id, ack);
    if (added) {
        ackOrder_.push_back(id);
        if (ackOrder_.size() > 512) {
            acks_.erase(ackOrder_.front());
            ackOrder_.pop_front();
        }
    }
    send_(ack);
}

// Hands an accepted answer to the game: again after a call that got no reply, until the game has said yes or no.
// Mentat takes the same level twice as one.
void Brain::Deliver(const std::string& turn) {
    const auto it = rounds_.find(turn);
    if (it == rounds_.end() || it->second.pending == kNoLevel || it->second.sending || !connected_) return;
    it->second.sending = true;
    Submit([this, game = &game_, turn, level = it->second.pending, epoch = epoch_]() -> std::function<void()> {
        const GameApi::Command c = game->Answer(turn, level);
        return [this, turn, level, epoch, c] {
            if (epoch != epoch_) return;
            const auto at = rounds_.find(turn);
            if (at == rounds_.end()) return;
            Round& r = at->second;
            r.sending = false;
            wantPoll_ = true;
            if (r.pending == kNoLevel) return;                             // settled by the game's state meanwhile
            const std::string code = CommandCode(c);
            if (code == "no_game") {                            // no reply: asked again at the next poll
                wantPoll_ = false;
                return;
            }
            // A Mentat from before "below zero" does not know level 0: it gets level 1 instead, once, and the phone hears what was given.
            if (code == "bad_level" && level == 0) {
                r.pending = 1;
                Deliver(turn);
                return;
            }
            r.pending = kNoLevel;
            if (code == "ok") {
                r.level = level;
                SendGraded(turn, level);
            } else {
                r.closed = code == "duplicate";
                r.gave = -1;   // whatever level the game settles on next is not this answer's: no best move with it
                Ack(r.ackId, code);
            }
        };
    }, true);
}

// An answer the game can no longer take.
void Brain::GiveUp() {
    for (auto& [turn, r] : rounds_) {
        if (r.pending == kNoLevel || r.sending) continue;
        if (turn == turn_ && phase_ == "ordering" && TurnMsLeft() + kForgiveMs + 1000 > Reserve()) continue;
        r.pending = kNoLevel;
        r.closed = false;
        r.gave = -1;
        Ack(r.ackId, "too_late");
    }
}

void Brain::OnRemoteEvent(const json::Value& e) {
    if (!e.IsObject() || !inMatch_) return;
    const std::string kind = Str(e, "kind", 16), of = Scalar(e.Get("team"));
    wantPoll_ = true;
    // Another team's options and result are not this phone's. One that names no team is from a Mentat that knows one phone.
    if (of.empty() ? guest_ || several_ == 1 : several_ == 1 && of != team_) return;
    if (guest_ && team_.empty()) return;
    if (kind == "options") {
        optionsReady_ = false;
        optionsAt_ = 0;
    } else if (kind == "result") {
        OnResult(e, of.empty() || yours_ ? turn_ : std::string());
    }
}

void Brain::SetGameMessage(const std::string& message) {
    if (message == gameMsg_) return;
    gameMsg_ = message;
    send_(gameMsg_);
}

void Brain::Resync() {
    SendStatus(true);
    if (!gameMsg_.empty()) send_(gameMsg_);
    if (!weaponsMsg_.empty()) send_(weaponsMsg_);
    if (!stateMsg_.empty()) send_(stateMsg_);
    if (!thingsMsg_.empty()) send_(thingsMsg_);
    if (!terrain_.rows.empty()) send_(TerrainMsg(0, terrain_.rows.size()));
    if (!turnMsg_.empty() && !turn_.empty()) SendTurn();
    if (!optionsMsg_.empty() && (optionsTurn_ == turn_ || !yours_)) send_(optionsMsg_);
    ResendRound();
    // An earlier turn's result must not cover the turn that is being ordered now.
    if (!resultMsg_.empty() && (resultTurn_ == turn_ || !yours_)) send_(resultMsg_);
}

void Brain::ResendRound() {
    if (auto it = rounds_.find(turn_); it != rounds_.end()) {
        if (it->second.level != kNoLevel) SendGraded(turn_, it->second.level);
        else if (it->second.has && !it->second.closed && TurnMsLeft() > Reserve() && phase_ == "ordering") SendPuzzle(it->second);
    }
}

bool Brain::Order(const json::Value& m, const std::string& id, std::string* code) {
    const std::string turn = Str(m, "turn", 40);
    *code = "stale_turn";
    if (!connected_) return *code = "no_game", false;
    if (turn != "next" && (turn_.empty() || turn != turn_)) return false;
    if (turn != "next" && !yours_) return *code = "not_your_turn", false;
    // (with several people, an order ahead says whose it is: not before the team is known)
    if (team_.empty() && (guest_ || several_ == 1 || !names_.empty())) return *code = "not_your_turn", false;
    if (guest_ && ordering_) {
        Waiting& w = waiting_[turn == "next"];
        const std::string old = std::exchange(w.id, id);
        w.order = m;
        inFlight_.insert(id);
        if (!old.empty()) {
            inFlight_.erase(old);
            Ack(old, "replaced");
        }
        return true;
    }

    const json::Value* d = m.Get("dest");
    std::string dest = "null";
    if (d && !d->IsNull()) {
        dest = Point(*d);
        if (dest.empty()) return *code = "bad_request", false;
    }
    // Stops and a move only, for a game that knows them (`options` said so).
    std::string stops;
    if (const json::Value* ss = m.Get("stops"); ss && !ss->IsNull()) {
        if (!ss->IsArray() || ss->items.size() > static_cast<size_t>(stops_)) return *code = "bad_request", false;
        jm::Arr list;
        for (const json::Value& x : ss->items) {
            const std::string p = Point(x);
            if (p.empty()) return *code = "bad_request", false;
            list.Raw(p);
        }
        if (!ss->items.empty()) stops = list.End();
    }
    const json::Value* f = m.Get("fire");
    const bool fire = !(f && f->IsBool() && !f->boolean);
    // Where to hide after the shot: a point, for a game that said it takes one; a move only has no shot, and it stays behind.
    std::string hide;
    if (const json::Value* h = m.Get("hide"); h && !h->IsNull()) {
        hide = Point(*h);
        if (hide.empty()) return *code = "bad_request", false;
        if (!fire || !hides_) hide.clear();
    }
    std::string weaponId = "null", target = "null";
    if (!fire) {   // nothing to fire: whatever weapon or target came with it stays behind
        if (!stops_ || (stops.empty() && dest == "null")) return *code = "bad_request", false;
    } else {
        if (weapons_.empty()) return *code = "not_ready", false;
        const std::string weapon = Scalar(m.Get("weapon"));
        const Weapon* w = nullptr;
        for (const Weapon& x : weapons_)
            if (x.id == weapon) w = &x;
        if (!w) return *code = "bad_weapon", false;
        const json::Value* t = m.Get("target");
        if (w->targets.empty()) {
            if (t && !t->IsNull()) return *code = "bad_target", false;
        } else {
            const std::string want = Scalar(t);
            const auto it = std::find(w->targets.begin(), w->targets.end(), want);
            if (it == w->targets.end()) return *code = "bad_target", false;
            target = *it;
        }
        weaponId = w->id;
    }
    // The helper's own copies of the game's values go back, never the phone's text.
    inFlight_.insert(id);
    ordering_ = true;
    Submit([this, game = &game_, id, to = turn == "next" ? std::string("next") : turn_, dest, weaponId, target, stops, fire, hide,
            team = turn == "next" && several_ == 1 ? team_ : std::string()]() -> std::function<void()> {
        const GameApi::Command c = game->Order(to, dest, weaponId, target, stops, fire, hide, team);
        return [this, id, c] {
            inFlight_.erase(id);
            wantPoll_ = true;
            Ack(id, CommandCode(c));
            ordering_ = false;
            while (!ordering_ && !waiting_.empty()) {   // looked at afresh: the turn may have gone on
                const Waiting w = std::move(waiting_.begin()->second);
                waiting_.erase(waiting_.begin());
                inFlight_.erase(w.id);
                std::string why = "bad_request";
                if (!Order(w.order, w.id, &why)) Ack(w.id, why);
            }
        };
    }, true);
    return true;
}

bool Brain::Answer(const json::Value& m, const std::string& id, std::string* code) {
    const std::string turn = Str(m, "turn", 40);
    *code = "stale_turn";
    if (!connected_) return *code = "no_game", false;
    if (turn_.empty() || turn != turn_) return false;
    if (!yours_) return *code = "not_your_turn", false;
    const auto it = rounds_.find(turn_);
    if (it == rounds_.end()) return false;
    Round& r = it->second;
    if (r.closed) return *code = "duplicate", false;
    // Judged by when the player tapped, as far as that can be believed; and the game must still be there to take it.
    const json::Value* at = m.Get("at");
    const bool timed = at && at->IsNumber() && std::isfinite(at->number);
    const long long ago = timed ? static_cast<long long>(std::clamp(static_cast<double>(clock_()) - at->number, 0.0, static_cast<double>(kForgiveMs))) : 0;
    const long long over = Reserve() - TurnMsLeft();   // how long ago the game stopped waiting for a tap
    *code = "too_late";
    if (phase_ != "ordering" || over >= kForgiveMs || over - ago >= (timed ? kClockErrorMs : kUntimedMs)) return false;
    const double* loss = r.data.Loss(Str(m, "uci", 8));
    if (!loss) return *code = "bad_move", false;
    *code = "ok";
    r.closed = true;
    r.gave = std::max(0.0, *loss);
    r.pending = LevelFor(*loss);
    r.ackId = id;
    Ack(id, *code);   // at once: the game may be busy
    Deliver(turn_);
    return true;
}

// A warm-up: a puzzle from the pack for practice, with no match and no turn. It is never one of the match's puzzles (the
// pack keeps a share of its own for warm-ups), is refused while the phone's own puzzle is open, and is handed out at most every 2 s.
bool Brain::Warmup(const std::string& id, std::string* code) {
    if (puzzles_.Empty()) return *code = "no_puzzles", false;
    if (TurnPuzzleOpen()) return *code = "not_now", false;
    if (warmGiven_ && clock_() - warmAt_ < static_cast<uint64_t>(kWarmupGapMs)) return *code = "too_soon", false;
    Puzzle p;
    if (!puzzles_.Pick(&p, true)) return *code = "no_puzzles", false;
    warmGiven_ = true;
    warmAt_ = clock_();
    jm::Arr moves;
    for (const auto& [move, l] : p.loss) moves.Str(move);
    const std::string msg = jm::Obj().Str("type", "warmup").Str("re", id).Str("puzzle", p.id).Str("fen", p.fen).Raw("moves", moves.End()).End();
    if (warm_.size() >= kWarmupKept && !warmOrder_.empty()) {
        warm_.erase(warmOrder_.front());
        warmOrder_.pop_front();
    }
    const std::string key = p.id;
    if (warm_.insert_or_assign(key, std::move(p)).second) warmOrder_.push_back(key);
    *code = "ok";
    Ack(id, *code);
    KeepWarmReply(id, msg);
    send_(msg);
    return true;
}

bool Brain::WarmAnswer(const json::Value& m, const std::string& id, std::string* code) {
    const std::string puzzle = Str(m, "puzzle", 80);
    const auto it = warm_.find(puzzle);
    if (it == warm_.end() || TurnPuzzleOpen()) return *code = "not_now", false;
    const double* loss = it->second.Loss(Str(m, "uci", 8));
    if (!loss) return *code = "bad_move", false;
    const double gave = std::max(0.0, *loss);
    const std::string graded = jm::Obj().Str("type", "warmup.graded").Str("puzzle", puzzle).Int("level", LevelFor(gave))
        .Str("best", it->second.Best().first).Int("gave", static_cast<long long>(std::llround(std::min(100.0, gave)))).End();
    warm_.erase(it);
    warmOrder_.erase(std::remove(warmOrder_.begin(), warmOrder_.end(), puzzle), warmOrder_.end());
    *code = "ok";
    Ack(id, *code);
    KeepWarmReply(id, graded);
    send_(graded);
    return true;
}

// A warm-up command sent again (its reply was lost) gets the reply again with the ack: the puzzle, or the grade.
void Brain::KeepWarmReply(const std::string& id, const std::string& msg) {
    if (warmReplies_.insert_or_assign(id, msg).second) warmReplyOrder_.push_back(id);
    while (warmReplyOrder_.size() > kWarmupKept) {
        warmReplies_.erase(warmReplyOrder_.front());
        warmReplyOrder_.pop_front();
    }
}

void Brain::OnPhone(const std::string& text) {
    json::Value m;
    json::Error e;
    if (text.size() > 8192 || !json::Parse(text, &m, &e) || !m.IsObject()) return;
    const std::string type = Str(m, "type", 16);
    if (type == "sync" && !atDoor_) return Resync();
    if (type == "icons" && !atDoor_) return WantIcons(m);
    if (type == "ping") return send_(jm::Obj().Str("type", "pong").Raw("t", NumJson(Num(m, "t"))).UInt("pc", clock_()).End());
    const json::Value* idv = m.Get("id");
    if (!idv || !idv->IsString() || idv->string.empty() || idv->string.size() > 64) return;
    const std::string id = idv->string;
    if (const auto it = acks_.find(id); it != acks_.end()) {
        send_(it->second);
        if (const auto w = warmReplies_.find(id); w != warmReplies_.end()) send_(w->second);
        return;
    }
    if (inFlight_.count(id)) return;

    std::string code = "bad_request";
    if (atDoor_ ? type != "seat.name" && type != "seat.leave" : guest_ && !GuestMay(type)) {
        Ack(id, "not_allowed");
    } else if (seatCommand_ && type.rfind("seat.", 0) == 0) {
        Ack(id, seatCommand_(type, m));
    } else if (chatCommand_ && type == "chat.send") {
        Ack(id, chatCommand_(m));
    } else if (type == "order") {
        if (!Order(m, id, &code)) Ack(id, code);
    } else if (type == "answer") {
        if (!Answer(m, id, &code)) Ack(id, code);
    } else if (type == "warmup") {
        if (!Warmup(id, &code)) Ack(id, code);
    } else if (type == "warmup.answer") {
        if (!WarmAnswer(m, id, &code)) Ack(id, code);
    } else if (type == "game") {
        // Two words and a number are all that is taken from it.
        const std::string action = Str(m, "action", 16);
        const json::Value* rev = m.Get("rev");
        if (gameCommand_ && rev && rev->IsNumber() && (action == "start" || (action == "restart" && Flag(m, "confirm"))))
            code = gameCommand_(action == "restart", rev->number);
        Ack(id, code);
    }
    // Else not a command this version knows (rtc.* belongs to the transport).
}
}  // namespace melange::launcher::phone
