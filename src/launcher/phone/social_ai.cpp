// Setting up the lobby with AI (docs/phone-protocol.md section 13): the host's phone as a second window on the AI tab of the
// Landsraad plugin. The state is read from the game, checked field by field and passed on; three commands go the other way.
// What was asked for and what was proposed is never logged.
#include <algorithm>

#include "launcher/phone/social.h"
#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;
namespace {
constexpr size_t kMaxSteps = 12, kMaxChanges = 40, kMaxRev = 128, kMaxPresets = 20;

const json::Value* Text(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() ? v : nullptr;
}
std::string Words(const json::Value& o, const char* k, size_t maxChars) {
    const json::Value* v = Text(o, k);
    return v ? CleanWords(v->string, maxChars) : std::string();
}
bool Flag(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsBool() && v->boolean;
}
// A whole number from 0 up; -1 for anything else.
long long Count(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsInteger() && v->number >= 0 && v->number < 1e12 ? static_cast<long long>(v->number) : -1;
}
bool OneOf(const std::string& s, std::initializer_list<const char*> known) {
    return std::any_of(known.begin(), known.end(), [&](const char* k) { return s == k; });
}
// A code for the app to put in words: [a-z_-], at most 24.
std::string Code(const json::Value& o, const char* k) {
    const json::Value* v = Text(o, k);
    const bool good = v && !v->string.empty() && v->string.size() <= 24 &&
                      std::all_of(v->string.begin(), v->string.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '-' || c == '_'; });
    return good ? v->string : std::string();
}
// Names a state of the proposal, only ever compared: printable ASCII.
std::string Rev(const json::Value& o, const char* k) {
    const json::Value* v = Text(o, k);
    const bool good = v && v->string.size() <= kMaxRev && std::all_of(v->string.begin(), v->string.end(), [](char c) { return c > 0x20 && c < 0x7F; });
    return good ? v->string : std::string();
}

// The id of a saved match (Landsraad's slug of its file): [a-z0-9_-], 1 to 64. Only ever compared and passed back.
std::string Slug(const json::Value& o, const char* k) {
    const json::Value* v = Text(o, k);
    const bool good = v && !v->string.empty() && v->string.size() <= 64 &&
                      std::all_of(v->string.begin(), v->string.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
    return good ? v->string : std::string();
}

// The change rows of `i.changes`, each checked and cut, at most 40; *more counts the ones left out (with `i.more`).
std::string Changes(const json::Value& i, long long* more) {
    jm::Arr changes;
    size_t n = 0;
    *more = std::max(0ll, Count(i, "more"));
    if (const json::Value* list = i.Get("changes"); list && list->IsArray())
        for (const json::Value& c : list->items) {
            const std::string label = c.IsObject() ? Words(c, "label", 80) : std::string();
            if (label.empty()) continue;
            if (++n > kMaxChanges) {
                ++*more;
                continue;
            }
            jm::Obj row;
            row.Str("label", label);
            if (const std::string was = Words(c, "from", 40); !was.empty()) row.Str("from", was);
            row.Str("to", Words(c, "to", 40));
            if (const std::string names = Words(c, "names", 160); !names.empty()) row.Str("names", names);
            changes.Raw(row.End());
        }
    return changes.End();
}

std::string Item(const json::Value& i) {
    const std::string rev = Rev(i, "rev"), status = Code(i, "status"), from = Code(i, "from");
    const long long id = Count(i, "id");
    if (id < 1 || rev.empty() || !OneOf(status, {"waiting", "inuse"}) || !OneOf(from, {"claude", "assistant"})) return {};
    long long more = 0;
    const std::string changes = Changes(i, &more);
    return jm::Obj().Int("id", id).Str("rev", rev).Str("status", status).Str("from", from).Str("title", Words(i, "title", 80))
        .Str("summary", Words(i, "summary", 600)).Raw("changes", changes).Int("more", more).Bool("stale", Flag(i, "stale"))
        .Bool("live", Flag(i, "live")).Bool("undo", Flag(i, "undo")).End();
}
}  // namespace

std::string CleanWords(const std::string& in, size_t maxChars, bool* cut) {
    std::string out;
    size_t chars = 0;
    bool over = false, space = false;
    for (size_t i = 0; i < in.size();) {
        const size_t at = i;
        uint32_t cp;
        if (!NextCodePoint(in, &i, &cp)) {
            ++i;
            continue;
        }
        if ((cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069)) continue;
        if (cp <= 0x20 || (cp >= 0x7F && cp <= 0x9F)) {   // what ends in spaces is not over the limit
            space = !out.empty();
            continue;
        }
        if (chars + (space ? 1 : 0) >= maxChars) {
            over = true;
            break;
        }
        if (space) out += ' ', ++chars;
        space = false;
        out.append(in, at, i - at);
        ++chars;
    }
    if (cut) *cut = over;
    return out;
}

void Social::AiTick() {
    if (state_ != "hosting" || !io_.gameUp()) {
        ai_.clear();
        aiSetup_ = false;
        aiAt_ = 0;
        landsraad_ = false;
        presets_.clear();
        presetUsed_.clear();
        presetIds_.clear();
        presetsAt_ = 0;
        presetsOld_ = false;
        return;
    }
    if (phoneHere_ && Now() >= aiAt_) ReadAi();
    if (phoneHere_ && Now() >= presetsAt_) ReadPresets();
}

void Social::ReadAi() {
    json::Value v;
    const GameApi::Status st = io_.game("mod.landsraad.ai.state", "{}", &v);
    aiAt_ = Now() + static_cast<uint64_t>(st == GameApi::Status::NoMentat ? t_.aiNoneMs : t_.aiMs);
    if (st == GameApi::Status::Unreachable) return;   // what was read last stands until the connection is given up
    ai_.clear();
    aiSetup_ = false;
    landsraad_ = st == GameApi::Status::Ok;
    if (st != GameApi::Status::Ok || Count(v, "v") != 1) return;
    const std::string can = Code(v, "can");
    if (!OneOf(can, {"ok", "setup", "checking"})) return;
    aiSetup_ = can == "setup";
    jm::Obj o;
    o.Str("type", "ai").Str("can", can);
    if (const json::Value* job = v.Get("job"); job && job->IsObject()) {
        jm::Arr steps;
        if (const json::Value* list = job->Get("steps"); list && list->IsArray())
            for (size_t i = list->items.size() > kMaxSteps ? list->items.size() - kMaxSteps : 0; i < list->items.size(); ++i)
                if (list->items[i].IsString()) steps.Str(CleanWords(list->items[i].string, 80));
        o.Raw("job", jm::Obj().Int("n", std::max(0ll, Count(*job, "n"))).Raw("steps", steps.End()).End());
    }
    if (const json::Value* i = v.Get("item"); i && i->IsObject())
        if (const std::string item = Item(*i); !item.empty()) o.Raw("item", item);
    if (const std::string said = Words(v, "said", 300); !said.empty()) o.Str("said", said);
    if (const std::string error = Code(v, "error"); !error.empty()) o.Str("error", error);
    ai_ = o.End();
}

// The PC's own checks decide (Landsraad's and wum.ai's); the ones here only save it the question.
std::string Social::AiCommand(const std::string& type, const json::Value& m) {
    if (!io_.gameUp()) return "no_game";
    if (state_ == "ingame") return "in_match";
    if (state_ != "hosting") return "not_host";
    if (ai_.empty()) ReadAi();
    if (ai_.empty()) return "off";
    std::string params = "{}";
    const char* method = "mod.landsraad.ai.stop";
    if (type == "ai.ask") {
        if (aiSetup_) return "setup";
        const json::Value* text = Text(m, "text");
        bool cut = false;
        const std::string words = text ? CleanWords(text->string, kAiAskChars, &cut) : std::string();
        if (cut) return "too_long";
        if (words.empty()) return "empty";
        const uint64_t now = Now();
        while (!aiAsked_.empty() && now - aiAsked_.front() >= 3600000) aiAsked_.pop_front();
        if (static_cast<int>(aiAsked_.size()) >= t_.aiAsksPerHour || (!aiAsked_.empty() && now - aiAsked_.back() < static_cast<uint64_t>(t_.aiAskGapMs))) return "rate";
        jm::Obj p;
        p.Str("text", words).Int("seen", std::max(0ll, Count(m, "seen")));
        if (m.Get("follow")) p.Str("follow", Rev(m, "follow"));
        params = p.End();
        method = "mod.landsraad.ai.ask";
    } else if (type == "ai.decide") {
        const std::string what = Code(m, "do"), rev = Rev(m, "rev");
        const long long id = Count(m, "item");
        if (!OneOf(what, {"use", "no", "undo"}) || id < 1 || rev.empty()) return "failed";
        params = jm::Obj().Str("do", what).Int("item", id).Str("rev", rev).End();
        method = "mod.landsraad.ai.decide";
    }
    json::Value v;
    const GameApi::Status st = io_.game(method, params, &v);
    std::string code = st == GameApi::Status::NoMentat ? "off" : st != GameApi::Status::Ok ? "no_game" : Code(v, "code");
    if (code == "refused") code = "off";   // [AI] Phone=0 or a read-only Oasis
    if (!OneOf(code, {"ok", "changed", "conflict", "busy", "rate", "empty", "too_long", "not_host", "in_match", "setup", "off", "no_game", "invalid"})) code = "failed";
    if (code == "ok" && !Flag(v, "ok")) code = "failed";
    // Only what may have reached Claude counts: a request the game turned down costs nothing, and is often put right and
    // sent again at once. No answer at all is counted.
    if (type == "ai.ask" && (code == "ok" || st == GameApi::Status::Unreachable)) aiAsked_.push_back(Now());
    if (st == GameApi::Status::Ok) ReadAi();
    // Before the ack, so a refusal is read next to the state it was given in; again if the phone seems to have missed one.
    PublishAi(code == "changed");
    io_.log("ai: " + type.substr(3) + " from the phone: " + code);
    return code;
}

void Social::PublishAi(bool force) {
    if (ai_.empty()) {
        if (!aiMsg_.empty()) io_.phone(R"({"type":"ai","can":"off"})");
        aiMsg_.clear();
    } else if (force || ai_ != aiMsg_) {
        aiMsg_ = ai_;
        io_.phone(ai_);
    }
}

// ---------------------------------------------------------------- saved matches
// The host's saved matches, put in use from the phone (section 13, "Saved matches"). No AI and no cost: the phone picks an
// id from the list it was sent, and Landsraad loads that file as its own panel does.
void Social::ReadPresets() {
    json::Value v;
    const GameApi::Status st = io_.game("mod.landsraad.presets.state", "{}", &v);
    presetsAt_ = Now() + static_cast<uint64_t>(st == GameApi::Status::NoMentat ? t_.aiNoneMs : t_.presetsMs);
    if (st == GameApi::Status::Unreachable) return;
    presets_.clear();
    presetUsed_.clear();
    presetIds_.clear();
    // A Landsraad that answers ai.state and not this one is older: the phone says the PC needs updating.
    presetsOld_ = st == GameApi::Status::NoMentat && landsraad_;
    if (presetsOld_) presets_ = R"({"type":"presets","can":"old"})";
    if (st != GameApi::Status::Ok || Count(v, "v") != 1 || Code(v, "can") != "ok") return;
    jm::Arr list;
    size_t n = 0;
    long long more = std::max(0ll, Count(v, "more"));
    if (const json::Value* items = v.Get("list"); items && items->IsArray())
        for (const json::Value& p : items->items) {
            const std::string id = p.IsObject() ? Slug(p, "id") : std::string(), name = p.IsObject() ? Words(p, "name", 60) : std::string();
            if (id.empty() || name.empty() || presetIds_.count(id)) continue;
            if (++n > kMaxPresets) {
                ++more;
                continue;
            }
            const bool ok = Flag(p, "ok");
            presetIds_[id] = ok;
            jm::Obj row;
            row.Str("id", id).Str("name", name).Bool("ok", ok);
            if (ok) {
                if (const std::string about = Words(p, "about", 120); !about.empty()) row.Str("about", about);
            } else {
                row.Str("why", Code(p, "why") == "mod" ? "mod" : "broken");
                if (const std::string needs = Words(p, "needs", 40); !needs.empty()) row.Str("needs", needs);
            }
            list.Raw(row.End());
        }
    jm::Obj o;
    o.Str("type", "presets").Str("can", "ok").Raw("list", list.End()).Int("more", more);
    if (const json::Value* u = v.Get("used"); u && u->IsObject()) {
        const std::string id = Slug(*u, "id"), rev = Rev(*u, "rev");
        if (!id.empty() && !rev.empty()) {
            long long rows = 0;
            const std::string changes = Changes(*u, &rows);
            o.Raw("used", jm::Obj().Str("id", id).Str("name", Words(*u, "name", 60)).Str("rev", rev).Raw("changes", changes).Int("more", rows)
                              .Bool("live", Flag(*u, "live")).Bool("undo", Flag(*u, "undo")).End());
            presetUsed_ = id + "\n" + rev;
        }
    }
    presets_ = o.End();
}

// As AiCommand: the PC's own checks decide; these spare it a question it would refuse.
std::string Social::PresetsCommand(const std::string& type, const json::Value& m) {
    if (!io_.gameUp()) return "no_game";
    if (state_ == "ingame") return "in_match";
    if (state_ != "hosting") return "not_host";
    if (presets_.empty()) ReadPresets();
    if (presets_.empty()) return "off";
    if (presetsOld_) return "old";
    const std::string id = Slug(m, "preset");   // "id" is the command's own
    std::string params;
    const char* method = nullptr;
    if (type == "presets.use") {
        const auto it = presetIds_.find(id);
        if (it == presetIds_.end()) return "changed";   // only one of the list the phone was sent
        if (!it->second) return "invalid";
        if (presetLast_ && Now() - presetLast_ < static_cast<uint64_t>(t_.presetGapMs)) return "rate";
        params = jm::Obj().Str("id", id).End();
        method = "mod.landsraad.presets.use";
    } else if (type == "presets.undo") {
        const std::string rev = Rev(m, "rev");
        if (id.empty() || rev.empty()) return "failed";
        if (presetUsed_ != id + "\n" + rev) return "changed";
        params = jm::Obj().Str("id", id).Str("rev", rev).End();
        method = "mod.landsraad.presets.undo";
    } else {
        return "bad_request";
    }
    json::Value v;
    const GameApi::Status st = io_.game(method, params, &v);
    std::string code = st == GameApi::Status::NoMentat ? "old" : st != GameApi::Status::Ok ? "no_game" : Code(v, "code");
    if (code == "refused") code = "off";   // a read-only Oasis
    if (!OneOf(code, {"ok", "changed", "conflict", "invalid", "not_host", "in_match", "off", "no_game", "old"})) code = "failed";
    if (code == "ok" && !Flag(v, "ok")) code = "failed";
    if (type == "presets.use" && st != GameApi::Status::NoMentat) presetLast_ = Now();
    if (st == GameApi::Status::Ok) ReadPresets();
    PublishPresets(code == "changed");
    io_.log("presets: " + type.substr(8) + " from the phone: " + code);
    return code;
}

void Social::PublishPresets(bool force) {
    if (presets_.empty()) {
        if (!presetsMsg_.empty()) io_.phone(R"({"type":"presets","can":"off"})");
        presetsMsg_.clear();
    } else if (force || presets_ != presetsMsg_) {
        presetsMsg_ = presets_;
        io_.phone(presets_);
    }
}
}  // namespace melange::launcher::phone
