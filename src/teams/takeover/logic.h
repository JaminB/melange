// Seat takeover without the game (Melange 0.21; docs/developer-guide.md "Seat takeover"): the orders that every machine
// applies at a turn's end, and how the machines that are left agree on the end of a turn whose owner is gone. takeover.cpp
// feeds it from the game, the self-test by hand.
#pragma once
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace melange::teams::takeover {

// ---------------------------------------------------------------- text
inline std::vector<std::string> Split(std::string_view s) {
    std::vector<std::string> out(1);
    for (char c : s)
        if (c == ';') out.emplace_back();
        else out.back() += c;
    return out;
}
template <class T>
bool Num(const std::string& s, T* out) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), *out);
    return !s.empty() && r.ec == std::errc() && r.ptr == s.data() + s.size();
}
// A player key ("ST:dbba0"). It comes from other machines, so it is checked before it goes into the match's data.
inline bool KeyOk(const std::string& k) {
    if (k.empty() || k.size() > 32) return false;
    return std::all_of(k.begin(), k.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ':' || c == '_' || c == '-';
    });
}

// ---------------------------------------------------------------- orders
// Drop: every team played by `key`, a player who is gone, goes to the player `to`.
// Afk: the computer plays `team`, a person's team, on that person's own machine.
struct Order {
    enum class Kind : uint8_t { Drop, Afk };
    Kind kind = Kind::Drop;
    uint32_t epoch = 0;
    std::string key, to;
    int team = -1;
    int level = 3;
};
inline bool operator==(const Order& a, const Order& b) {
    return a.kind == b.kind && a.epoch == b.epoch && a.key == b.key && a.to == b.to && a.team == b.team && a.level == b.level;
}

// The text of Melange.Takeover.
inline std::string Encode(const Order& o) {
    const std::string head = "1;" + std::to_string(o.epoch) + ";";
    return o.kind == Order::Kind::Drop ? head + "drop;" + o.key + ";" + o.to + ";" + std::to_string(o.level)
                                       : head + "afk;" + std::to_string(o.team) + ";" + std::to_string(o.level);
}
inline bool Decode(std::string_view text, Order* out) {
    const std::vector<std::string> p = Split(text);
    Order o;
    if (p.size() < 5 || p[0] != "1" || !Num(p[1], &o.epoch) || !o.epoch || !Num(p.back(), &o.level) || o.level < 1 || o.level > 6) return false;
    if (p[2] == "drop" && p.size() == 6) {
        o.key = p[3], o.to = p[4];
        if (!KeyOk(o.key) || !KeyOk(o.to) || o.key == o.to) return false;
    } else if (p[2] == "afk" && p.size() == 5) {
        o.kind = Order::Kind::Afk;
        if (!Num(p[3], &o.team) || o.team < 0 || o.team > 7) return false;
    } else {
        return false;
    }
    *out = o;
    return true;
}

// The orders of one match, fed by replicated messages only, so it is equal on every machine at the same tick.
class Orders {
public:
    // Melange.Takeover was applied. An epoch counts once: a machine that posts a request late repeats it.
    bool Note(const Order& o) {
        if (o.epoch <= last_) return false;
        last_ = o.epoch;
        wait_.push_back(o);
        return true;
    }
    // Melange.Reclaim was applied, and its sender may have the team back.
    void Reclaim(int team) {
        if (std::find(back_.begin(), back_.end(), team) == back_.end()) back_.push_back(team);
    }
    bool WaitsDrop(const std::string& key) const {
        return std::any_of(wait_.begin(), wait_.end(), [&](const Order& o) { return o.kind == Order::Kind::Drop && o.key == key; });
    }
    bool WaitsAfk(int team) const {
        return std::any_of(wait_.begin(), wait_.end(), [&](const Order& o) { return o.kind == Order::Kind::Afk && o.team == team; });
    }
    bool WaitsBack(int team) const { return std::find(back_.begin(), back_.end(), team) != back_.end(); }
    uint32_t Last() const { return last_; }
    // The turn's end: what to apply now. The teams that go back come first, so that a seat whose player is gone stays taken.
    struct Due {
        std::vector<int> back;
        std::vector<Order> orders;
    };
    Due TurnEnded() {
        Due d{std::move(back_), std::move(wait_)};
        back_.clear();
        wait_.clear();
        return d;
    }

private:
    uint32_t last_ = 0;
    std::vector<Order> wait_;
    std::vector<int> back_;
};

// ---------------------------------------------------------------- the end of a dead player's turn
// Each machine has received the dead player's inputs up to its own `lead` (the last time sync) and runs at most that far. So
// the turn may end at the earliest lead: there every machine has the same inputs.
enum class Standing : uint8_t {
    Live,     // in that turn, and this machine does not know yet that its player is gone
    Hold,     // in that turn, stopped, waits for the decision
    Natural,  // the player's machine had finished the turn: it ends by itself
};
struct Report {
    uint32_t turn = 0;
    Standing st = Standing::Live;
    uint32_t lead = 0, clock = 0;   // Hold
    std::string host;               // who decides, in this machine's view
    uint32_t decided = 0;           // the last turn that was ended by a decision
};
inline std::string Encode(const Report& r) {
    return "S;1;" + std::to_string(r.turn) + ";" + std::to_string(static_cast<int>(r.st)) + ";" + std::to_string(r.lead) + ";" +
           std::to_string(r.clock) + ";" + r.host + ";" + std::to_string(r.decided);
}
inline bool Decode(std::string_view text, Report* out) {
    const std::vector<std::string> p = Split(text);
    Report r;
    int st = 0;
    if (p.size() != 8 || p[0] != "S" || p[1] != "1" || !Num(p[2], &r.turn) || !Num(p[3], &st) || st < 0 || st > 2 || !Num(p[4], &r.lead) ||
        !Num(p[5], &r.clock) || !Num(p[7], &r.decided))
        return false;
    r.st = static_cast<Standing>(st);
    r.host = p[6];
    *out = r;
    return true;
}

struct Decision {
    uint32_t turn = 0;
    uint32_t at = 0;         // the sim time the turn ends at
    std::string key, to;     // the dead player's teams go to `to` at that turn's end
    int level = 3;
};
inline std::string Encode(const Decision& d) {
    return "D;1;" + std::to_string(d.turn) + ";" + std::to_string(d.at) + ";" + d.key + ";" + d.to + ";" + std::to_string(d.level);
}
inline bool Decode(std::string_view text, Decision* out) {
    const std::vector<std::string> p = Split(text);
    Decision d;
    if (p.size() != 7 || p[0] != "D" || p[1] != "1" || !Num(p[2], &d.turn) || !Num(p[3], &d.at) || !KeyOk(p[4]) || !KeyOk(p[5]) || p[4] == p[5] ||
        !Num(p[6], &d.level) || d.level < 1 || d.level > 6)
        return false;
    d.key = p[4], d.to = p[5];
    *out = d;
    return true;
}

struct Verdict {
    enum What : uint8_t { Wait, Natural, End } what = Wait;
    uint32_t at = 0;
    bool late = false;       // some machine had run past the earliest lead: they may differ
    bool missing = false;    // decided without every machine's report
};
constexpr double kFreshMs = 3000;        // a report counts this long
constexpr double kGiveUpMs = 45000;      // then the machines that reported decide

struct Heard {
    Report r;
    double at = 0;
};
// What a machine that holds does next. `survivors`: the keys of the other players in the match. `me`: its own key. Any
// machine may find that the turn ends by itself; only the host says End, when every other machine stands at the same turn.
inline Verdict Decide(const std::string& me, const Report& mine, const std::map<std::string, Heard>& heard, const std::vector<std::string>& survivors,
                      double now, double heldMs) {
    Verdict v;
    uint32_t lead = mine.lead, clock = mine.clock;
    bool all = true;
    for (const std::string& k : survivors) {
        const auto it = heard.find(k);
        if (it == heard.end() || now - it->second.at > kFreshMs) {
            all = false;
            continue;
        }
        const Report& r = it->second.r;
        if (r.turn > mine.turn && r.decided >= mine.turn) continue;   // its decision is on the way here
        if (r.turn > mine.turn || (r.turn == mine.turn && r.st == Standing::Natural)) {
            v.what = Verdict::Natural;
            return v;
        }
        if (r.turn < mine.turn || r.st != Standing::Hold || r.host != mine.host) {
            all = false;
            continue;
        }
        lead = (std::min)(lead, r.lead);
        clock = (std::max)(clock, r.clock);
    }
    if (mine.host != me || (!all && heldMs < kGiveUpMs)) return v;
    v.what = Verdict::End;
    v.missing = !all;
    v.late = lead < clock;
    v.at = (std::max)(lead, clock);
    return v;
}

}  // namespace melange::teams::takeover
