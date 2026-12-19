// Playing a local match (docs/phone-protocol.md section 14): the phone starts and ends an offline match against the
// computer. The phone names only ids and small numbers; the game decides what is offered and makes the rules.
#include <algorithm>

#include "launcher/phone/social.h"
#include "launcher/util.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
constexpr size_t kMaxMaps = 400, kMaxModes = 40;
constexpr size_t kMaxKept = 256u << 10;   // options.json
constexpr size_t kMaxCards = 3, kMaxOut = 16;

std::string Text(const json::Value& o, const char* k, size_t max) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() && v->string.size() <= max ? v->string : std::string();
}
std::string Words(const json::Value& o, const char* k, size_t maxChars) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() ? CleanWords(v->string, maxChars) : std::string();
}
bool Flag(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsBool() && v->boolean;
}
int Whole(const json::Value& o, const char* k) {   // -1: not a whole number a command may hold
    const json::Value* v = o.Get(k);
    return v && v->IsInteger() && v->number >= 0 && v->number <= 1000 ? static_cast<int>(v->number) : -1;
}
// Why a start was turned down after it was accepted, in the player's words.
std::string WordsFor(const std::string& code) {
    if (code == "in_match") return "A match is already on at your PC.";
    if (code == "paused") return "The game on your PC is paused, so the match can't be ended. Close the pause menu there, then try again.";
    if (code == "online") return "A match with other players is on at your PC.";
    if (code == "in_lobby") return "You're in a lobby. Leave it first, then try again.";
    if (code == "no_mentat") return "Turn on the Mentat plugin in Melange on your PC, then restart the game.";
    if (code == "no_local") return "Update Melange on your PC to start matches from your phone.";
    if (code == "bad_mode") return "That kind of match isn't installed any more. Pick another.";
    if (code == "bad_map") return "That map isn't installed any more. Pick another.";
    if (code == "old_game") return "Update Melange and Mentat on your PC to play with several phones.";
    if (code == "wrong_menu") return "Go to the main menu on your PC, then try again.";
    if (code == "no_rules") return "Turn on match rules and levels in Melange on your PC, then restart the game.";
    return "The match didn't start. Look at your PC, then try again.";
}
// The game is there but not ready to say yes yet: asked again.
bool NotYet(const std::string& code) { return code == "busy" || code == "no_rules" || code == "no_game"; }
}  // namespace

void Social::TellLocal(uint64_t matches) {
    if (io_.local) io_.local({matches, local_.match, local_.ours && !local_.online, peopleMax_});
}

void Social::ReadLocal() {
    json::Value v;
    const uint64_t matches = io_.matches ? io_.matches() : 0;
    const GameApi::Status st = io_.game("local.status", "{}", &v);
    if (st == GameApi::Status::NoMentat) {
        local_.available = false;
        peopleMax_ = 1;
        return TellLocal(matches);
    }
    if (st != GameApi::Status::Ok || !v.Get("state")) return;
    local_.available = local_.known = true;
    local_.state = Text(v, "state", 16);
    local_.match = Text(v, "match", 40);
    local_.ours = Flag(v, "ours");
    local_.online = Flag(v, "online");
    local_.played = Flag(v, "played");
    local_.seq = -1;
    local_.pending = false;
    local_.error.clear();
    if (const json::Value* op = v.Get("op"); op && op->IsObject()) {
        local_.op = Text(*op, "name", 16);
        if (const json::Value* s = op->Get("seq"); s && s->IsNumber()) local_.seq = s->number;
        local_.pending = Flag(*op, "pending");
        local_.error = Text(*op, "error", 32);
    }
    TellLocal(matches);
}

void Social::ReadPeople() {
    json::Value v;
    peopleAt_ = Now() + static_cast<uint64_t>(t_.joinMs);
    if (io_.game("local.options", "{}", &v) == GameApi::Status::Ok && v.Get("modes")) {
        peopleMax_ = std::max(1, Whole(v, "peopleMax"));
        // In a match the game may have none to tell: what is known stays.
        auto some = [&](const char* key) {
            const json::Value* list = v.Get(key);
            return list && list->IsArray() && !list->items.empty();
        };
        if (some("modes") && some("maps")) TakeOptions(v);
    }
}

void Social::ReadLocalOptions() {
    json::Value v;
    localOptionsAt_ = Now() + static_cast<uint64_t>(t_.localOptionsMs);
    if (io_.game("local.options", "{}", &v) != GameApi::Status::Ok || !v.Get("modes")) return;
    peopleMax_ = std::max(1, Whole(v, "peopleMax"));   // left out: an older game, for one person
    TakeOptions(v);
}

void Social::TakeOptions(const json::Value& v) {
    Offer offer;
    jm::Arr modes, left, maps;
    auto each = [&](const char* key, size_t max, auto&& f) {
        const json::Value* list = v.Get(key);
        for (size_t i = 0; list && list->IsArray() && i < list->items.size() && i < max; ++i)
            if (list->items[i].IsObject()) f(list->items[i]);
    };
    each("modes", kMaxModes, [&](const json::Value& m) {
        const std::string id = Text(m, "id", 128), title = Words(m, "title", 48);
        if (!id.empty() && !title.empty()) modes.Raw(jm::Obj().Str("id", id).Str("title", title).Str("blurb", Words(m, "blurb", 160)).End()), offer.modes[id] = title;
    });
    each("left", kMaxModes, [&](const json::Value& m) {
        if (const std::string title = Words(m, "title", 48); !title.empty()) left.Raw(jm::Obj().Str("title", title).Str("why", Words(m, "why", 200)).End());
    });
    each("maps", kMaxMaps, [&](const json::Value& m) {
        const std::string id = Text(m, "id", 128), title = Words(m, "title", 48);
        if (!id.empty() && !title.empty()) maps.Raw(jm::Obj().Str("id", id).Str("title", title).Bool("mod", Flag(m, "mod")).End()), offer.maps[id] = title;
    });
    offer.wormsMax = std::max(1, Whole(v, "wormsMax"));
    localOptions_ = jm::Obj().Str("type", "local.options").Bool("ready", Flag(v, "ready")).Str("code", Text(v, "code", 24)).Raw("modes", modes.End())
                        .Raw("left", left.End()).Raw("maps", maps.End()).Int("wormsMax", offer.wormsMax)
                        .Int("wormsTotal", std::max(2, Whole(v, "wormsTotal"))).End();
    if (!offer.Known()) return;   // a game that is not ready has none to tell: those known before are kept
    offer_ = std::move(offer);
    KeepOptions();
}

void Social::KeepOptions() {
    if (localOptions_ == optionsKept_ || localOptions_.size() >= kMaxKept) return;
    MakeDirs(dir_);
    if (WriteAtomic(dir_ + L"\\options.json", localOptions_) == 0) optionsKept_ = localOptions_;
    else io_.log("could not save the maps and modes");
}

// The titles of a run before, for a game that is closed or in a match. Read as the game's own answer is: nothing in it is taken as it stands.
void Social::LoadOptions() {
    std::string text;
    json::Value v;
    json::Error e;
    if (!ReadAll(dir_ + L"\\options.json", &text, kMaxKept) || !json::Parse(text, &v, &e, kMaxKept) || !v.IsObject() || !v.Get("modes")) return;
    optionsKept_ = text;
    TakeOptions(v);
    if (!offer_.Known()) localOptions_.clear();
}

// What the owner's phone puts on the table (section 15): checked, and told on with the PC's own titles. It starts nothing.
std::string Social::Deal(const json::Value& m) {
    const json::Value *cards = m.Get("cards"), *pick = m.Get("pick"), *out = m.Get("out");
    if (!cards || !cards->IsArray() || cards->items.size() > kMaxCards || !out || !out->IsArray() || out->items.size() > kMaxOut) return "bad_request";
    if (!pick || !pick->IsInteger() || pick->number < -1 || pick->number >= static_cast<double>(cards->items.size())) return "bad_request";
    TableNews news;
    news.pick = static_cast<int>(pick->number);
    for (const json::Value& s : out->items) {
        if (!s.IsInteger() || s.number < 1 || s.number > 1000) return "bad_request";
        news.out.push_back(static_cast<int>(s.number));
    }
    for (const json::Value& c : cards->items) {
        const json::Value *map = c.Get("map"), *mode = c.Get("mode");
        if (!c.IsObject() || !map || !map->IsString() || !mode || !mode->IsString()) return "bad_request";
        TableCard card;
        card.worms = Whole(c, "worms"), card.opponents = Whole(c, "opponents");
        if (card.worms < 1 || card.opponents < 0 || card.opponents > 3) return "bad_request";
        news.cards.push_back(card);
    }
    if (!news.cards.empty() && !offer_.Known()) return "no_game";
    for (size_t i = 0; i < news.cards.size(); ++i) {
        TableCard& card = news.cards[i];
        const std::string &map = cards->items[i].Get("map")->string, &mode = cards->items[i].Get("mode")->string;
        if (card.worms > offer_.wormsMax) return "bad_request";
        if (!map.empty()) {
            const auto it = offer_.maps.find(map);
            if (it == offer_.maps.end()) return "bad_map";
            card.map = it->second;
        }
        if (!mode.empty()) {
            const auto it = offer_.modes.find(mode);
            if (it == offer_.modes.end()) return "bad_mode";
            card.mode = it->second;
        }
    }
    if (io_.table) io_.table(news);
    return "ok";
}

std::string Social::LocalCall(const char* method, const std::string& params, double* seq) {
    json::Value v;
    const GameApi::Status st = io_.game(method, params, &v);
    if (st == GameApi::Status::NoMentat) return "no_local";
    if (st != GameApi::Status::Ok) return "no_game";
    if (const json::Value* ok = v.Get("ok"); ok && ok->IsBool() && !ok->boolean) {
        const std::string code = Text(v, "code", 24);
        return code.empty() ? "failed" : code;
    }
    if (const json::Value* op = v.Get("op"); op && op->IsObject())
        if (const json::Value* s = op->Get("seq"); s && s->IsNumber()) *seq = s->number;
    return "ok";
}

std::string Social::LocalStart(const json::Value& m, const Party& party) {
    if (!local_.available) return "no_local";
    const int opponents = Whole(m, "opponents"), skill = Whole(m, "skill"), worms = Whole(m, "worms");
    const std::string mode = Text(m, "mode", 128), map = Text(m, "map", 128), replace = Text(m, "replace", 40);
    const int people = 1 + static_cast<int>(party.seats.size());
    if (opponents < (people > 1 ? 0 : 1) || skill < 1 || worms < 1 || (people > 1 && people + opponents > 4)) return "bad_request";
    if (!party.code.empty()) return party.code;
    if (goal_.kind != Goal::Kind::None || localGoal_.on) return "busy";
    LocalGoal g;
    jm::Obj p;
    p.Int("opponents", opponents).Int("skill", skill).Int("worms", worms).Str("mode", mode).Str("map", map);
    if (!replace.empty()) p.Str("replace", replace);
    if (people > 1) {
        jm::Arr names;
        names.Str("");   // the owner: the app has no name of theirs
        for (const std::string& n : party.names) names.Str(n);
        p.Raw("people", names.End());
    }
    g.people = people;
    g.params = p.End();
    g.was = local_.seq, g.over = local_.match;
    g.on = true;
    g.deadline = Now() + static_cast<uint64_t>(t_.startMs);
    auto accept = [&] {
        localGoal_ = g;
        if (io_.table) {
            auto title = [](const std::map<std::string, std::string>& of, const std::string& id) {
                const auto it = of.find(id);
                return it == of.end() ? std::string() : it->second;
            };
            TableNews news;
            news.kind = TableNews::Kind::Match;
            news.cards.push_back({title(offer_.maps, map), title(offer_.modes, mode), worms, opponents});
            io_.table(news);
        }
        if (io_.players) io_.players(true, party.seats, g.over);
    };
    if (!io_.gameUp()) {
        accept();
        if (io_.startGame) io_.startGame();
        else localNote_ = "Start Worms Ultimate Mayhem on your PC. Your match starts as soon as it is up.";
        return "ok";
    }
    ReadLobby();
    if (InLobby()) return "in_lobby";
    // An older game would start the match for the owner alone.
    if (people > 1 && peopleMax_ < 0) ReadPeople();
    if (people > 1 && Seats() >= 0 && Seats() < people) return "old_game";
    if (people > 1 && Seats() < 0) {   // still loading: asked again
        accept();
        return "ok";
    }
    const std::string code = LocalCall("local.start", g.params, &g.seq);
    localAt_ = 0;
    if (code == "ok") g.asked = Now();
    else if (code == "no_game" || (code == "no_rules" && local_.state != "menu")) g.seq = -1;   // still loading: asked again
    else return code == "no_rules" || code == "refused" ? "failed" : code;
    accept();
    return "ok";
}

std::string Social::LocalEnd(const json::Value& m) {
    if (!io_.gameUp()) return "changed";
    if (localGoal_.on) return "busy";
    double seq = -1;
    const std::string code = LocalCall("local.end", jm::Obj().Str("match", Text(m, "match", 40)).End(), &seq);
    localAt_ = 0;
    if (code == "ok") localNote_.clear(), localEnd_ = seq;
    return code == "refused" ? "failed" : code;
}

void Social::LocalFailed(const std::string& words) {
    if (localGoal_.on) io_.log("a local match asked for by the phone did not start");
    if (localGoal_.on) localNote_ = words;
    if (localGoal_.on && io_.players) io_.players(false, {}, {});
    localGoal_ = {};
}

void Social::LocalAdvance() {
    if (!localGoal_.on) return;
    const uint64_t now = Now();
    if (now >= localGoal_.deadline) return LocalFailed("Your game didn't get ready in time. Look at your PC, then try again.");
    if (!io_.gameUp()) {
        localGoal_.asked = localGoal_.tried = 0;   // the game went away while it loaded: asked again when it is back
        return;
    }
    if (!local_.available) return LocalFailed(WordsFor("no_local"));
    if (!local_.known) return;
    if (localGoal_.asked) {
        if (local_.seq == localGoal_.seq) {
            if (local_.pending) return;
            if (!local_.error.empty()) return LocalFailed(WordsFor(local_.error));
            localGoal_ = {};
            localNote_.clear();
            return;
        }
        if (now - localGoal_.asked >= static_cast<uint64_t>(t_.joinMs)) LocalFailed(WordsFor("failed"));
        return;
    }
    // The game was out of reach for a moment, or its answer was lost: the start may be under way, or its match on already.
    const bool ours = local_.ours && !local_.online && !local_.match.empty() && local_.match != localGoal_.over;
    const bool mine = local_.op == "start" && (localGoal_.seq >= 0 ? local_.seq == localGoal_.seq : local_.seq > localGoal_.was);
    if (mine && (local_.pending || ours)) {
        localGoal_.asked = now, localGoal_.seq = local_.seq;
        return;
    }
    if (ours) {
        localGoal_ = {};
        localNote_.clear();
        return;
    }
    if (local_.state == "none") return;   // on its way to its menus
    if (!localGoal_.tried) localGoal_.tried = now;
    if (localGoal_.people > 1) {
        if (peopleMax_ < 0) ReadPeople();
        if (Seats() < 0) {
            if (now - localGoal_.tried >= static_cast<uint64_t>(t_.joinMs)) LocalFailed(WordsFor("failed"));
            return;
        }
        if (Seats() < localGoal_.people) return LocalFailed(WordsFor("old_game"));
    }
    const std::string code = LocalCall("local.start", localGoal_.params, &localGoal_.seq);
    localAt_ = 0;
    if (code == "ok") localGoal_.asked = now;
    else if (!NotYet(code) || now - localGoal_.tried >= static_cast<uint64_t>(t_.joinMs)) LocalFailed(WordsFor(code));
}

// The match it was said about is over, or another one is on.
void Social::ForgetEnd() {
    if (!localEndNote_.empty() && localNote_ == localEndNote_) localNote_.clear();
    localEndNote_.clear();
}

void Social::LocalTick() {
    const uint64_t now = Now();
    if (!io_.gameUp()) {
        local_ = {};
        localAt_ = localOptionsAt_ = peopleAt_ = 0;
        peopleMax_ = -1;   // the next game may be newer
        localEnd_ = -1;   // a game started again counts its operations from the start
        ForgetEnd();
        LocalAdvance();   // only its deadline
        return;
    }
    if (!phoneHere_ && !localGoal_.on && !guestsPlay_) return;
    if (local_.available && now >= localAt_) {
        localAt_ = now + static_cast<uint64_t>(t_.lobbyMs);
        ReadLocal();
        // (a status read before the order still names the operation before it: waited for)
        if (localEnd_ >= 0 && local_.seq >= localEnd_ && !local_.pending) {
            if (local_.seq == localEnd_ && !local_.error.empty()) {
                localNote_ = local_.error == "paused" || local_.error == "online" ? WordsFor(local_.error) : "The match didn't end. Look at your PC, then try again.";
                localEndNote_ = localNote_, localEndMatch_ = local_.match;
            }
            localEnd_ = -1;
        }
        if (!localEndNote_.empty() && local_.match != localEndMatch_) ForgetEnd();
        LocalAdvance();
        if (local_.available && local_.state == "menu" && now >= localOptionsAt_) ReadLocalOptions();
        // (a helper that came up in the middle of a match has read no options)
        if (local_.available && peopleMax_ < 0 && local_.state == "match" && now >= peopleAt_) ReadPeople();
    }
}

void Social::PublishLocal(bool force) {
    if (!localOptions_.empty() && (force || localOptions_ != localOptionsMsg_)) {
        localOptionsMsg_ = localOptions_;
        io_.phone(localOptions_);
    }
    const std::string state = localGoal_.on ? "starting" : !io_.gameUp() ? "closed" : local_.pending && local_.op == "end" ? "ending"
                              : local_.state == "match" || local_.state == "lobby" ? local_.state : "menu";
    jm::Obj o;
    o.Str("type", "local").Bool("available", local_.available).Str("state", state).Str("match", local_.match).Bool("ours", local_.ours)
        .Bool("online", local_.online).Bool("played", local_.played).Str("note", localNote_);
    const std::string msg = o.End();
    if (force || msg != localMsg_) {
        localMsg_ = msg;
        io_.phone(msg);
    }
}
}  // namespace melange::launcher::phone
