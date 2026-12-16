#include "rules/local_match.h"

#include <string_view>

#include <algorithm>

#include "tools/json_mini.h"

namespace melange::rules::local {
namespace jm = melange::jsonmini;
namespace {
constexpr const char* kPhonePersona = "companion";
constexpr int kPhoneTurnMs = 120000, kMaxRoundMs = 3600000;
constexpr int kSkillLevel[] = {1, 3, 5};
// A setting that gives each team one clock for the whole match. It runs while the phone's player orders and solves the
// puzzle, so a few turns use it up whatever its length.
constexpr const char* kTeamClock = "teamClockMs";

uint32_t Next(uint32_t* x) {   // xorshift32
    *x ^= *x << 13, *x ^= *x >> 17, *x ^= *x << 5;
    return *x;
}

int64_t FieldOf(const Registry& reg, const Mode& m, const char* name) {
    for (const auto& [k, v] : m.lock)
        if (k == name) return v.i;
    const Style* s = reg.FindStyle(m.scheme);
    if (!s) return 0;
    const auto it = s->fields.find(name);
    return it != s->fields.end() ? it->second.i : 0;
}

bool HasTeamClock(const Mode& m) {
    return std::any_of(m.settings.begin(), m.settings.end(), [](const SettingDecl& d) { return d.key == kTeamClock; });
}

std::string Document(const Ask& ask, const Registry& reg, const Mode& mode, const AiCatalog& mentat, bool longerRound) {
    uint32_t rnd = ask.seed * 2654435761u + 0x9E3779B9u;
    if (!rnd) rnd = 1;
    std::vector<const AiPersonaDecl*> pool;
    for (const AiPersonaDecl& p : mentat.decl.personas)
        if (!p.hidden && p.id != kPhonePersona && !p.teamNames.empty()) pool.push_back(&p);
    const int level = kSkillLevel[ask.skill - 1];

    jm::Arr ai;
    auto entry = [&](const std::string& persona, const std::string& name, int lv, bool seat) {
        jm::Obj o;
        o.Str("persona", persona).Str("name", name).Int("level", lv).Int("worms", ask.worms)
            .Int("seed", static_cast<long long>(Next(&rnd) & static_cast<uint32_t>(kMaxAiSeed)));
        if (seat) o.Bool("seat", true);
        ai.Raw(o.End());
    };
    entry(kPhonePersona, "Phone", 1, true);
    std::vector<std::string> used;
    for (int i = 0; i < ask.opponents; ++i) {
        if (pool.empty()) {
            entry(mentat.decl.personas.front().id, "Team " + std::to_string(i + 2), level, false);
            continue;
        }
        const size_t at = Next(&rnd) % pool.size();
        const AiPersonaDecl* p = pool[at];
        if (pool.size() > 1) pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(at));   // another character for the next team
        const size_t from = Next(&rnd) % p->teamNames.size();
        std::string name = p->teamNames[from];
        for (size_t k = 0; k < p->teamNames.size() && std::find(used.begin(), used.end(), name) != used.end(); ++k)
            name = p->teamNames[(from + k) % p->teamNames.size()];
        used.push_back(name);
        entry(p->id, name, level, false);
    }

    const int64_t turn = FieldOf(reg, mode, "TurnTime"), round = FieldOf(reg, mode, "RoundTime");
    jm::Obj scheme;
    if (turn < kPhoneTurnMs) {
        scheme.Int("TurnTime", kPhoneTurnMs);
        if (longerRound && turn > 0 && round > 0) scheme.Int("RoundTime", std::min<int64_t>(kMaxRoundMs, (round * kPhoneTurnMs / turn + 500) / 1000 * 1000));
    }
    return jm::Obj().Str("format", kFormat).Str("mode", mode.id).Raw("scheme", scheme.End())
        .Raw("teams", jm::Obj().Raw("worms", std::to_string(ask.worms)).Str("spawns", "safe").Raw("ai", ai.End()).End()).End();
}
}  // namespace

std::string Missing(const Registry& reg) {
    const AiCatalog* mentat = reg.FindAi(kDefaultBrain);
    return mentat && mentat->FindPersona(kPhonePersona) ? "" : "no_mentat";
}

std::string Compose(const Ask& ask, const Registry& reg, Resolved* out, std::string* why) {
    if (why) why->clear();
    if (ask.opponents < 1 || ask.opponents > kMaxOpponents || ask.skill < 1 || ask.skill > 3 || ask.worms < 1 || ask.worms > kMaxWorms ||
        ask.worms * (ask.opponents + 1) > kMaxWormsTotal)
        return "bad_request";
    if (std::string m = Missing(reg); !m.empty()) return m;
    const Mode* mode = reg.FindMode(ask.mode.empty() ? kStandard : ask.mode);
    if (!mode || !mode->available || HasTeamClock(*mode) || !(mode->kind == Mode::Declared || mode->id == kStandard)) return "bad_mode";
    // A turn the mode keeps shorter is no time for a phone.
    for (const auto& [k, v] : mode->lock)
        if (k == "TurnTime" && v.i < kPhoneTurnMs) return "bad_mode";
    Resolved r;
    const AiCatalog& mentat = *reg.FindAi(kDefaultBrain);
    auto problems = ValidateText(Document(ask, reg, *mode, mentat, true), reg, &r);
    if (!problems.empty()) problems = ValidateText(Document(ask, reg, *mode, mentat, false), reg, &r);   // the mode may pin its match clock
    if (!problems.empty()) {
        if (why) *why = problems.front().path + ": " + problems.front().message;
        return "failed";
    }
    if (out) *out = std::move(r);
    return "";
}

std::string LineUp(const std::string& canonical, int humans, Line* out, std::string* why) {
    auto refuse = [&](const char* code, const char* text) -> std::string {
        if (why) *why = text;
        return code;
    };
    if (humans < 1 || humans > kMaxHumans) return refuse("bad_request", "one to four teams can be played by people on this PC");
    json::Value doc;
    json::Error e;
    if (!json::Parse(canonical, &doc, &e) || !doc.IsObject()) return refuse("failed", "the rules cannot be read");
    TeamsSpec t;
    std::vector<Problem> problems;
    if (const json::Value* tv = doc.Get("teams"); tv && !ParseTeams(*tv, &t, &problems)) return refuse("failed", "the teams cannot be read");
    const int extra = static_cast<int>(ExtraAiTeams(t.ai));
    Line l;
    l.humans = humans;
    l.ai = static_cast<int>(t.ai.size());
    l.seats = l.ai - extra;
    if (l.seats > humans) return refuse("bad_request", "more teams are played from a phone than there are people");
    if (humans + extra < 2) return refuse("no_teams", "a match needs two teams");
    if (humans + extra > t.max) return refuse("too_many_teams", "there are more teams than this match holds");
    if (out) *out = l;
    return "";
}

Choices ModesFor(const Registry& reg) {
    Choices c;
    if (!Missing(reg).empty()) return c;
    auto take = [&](const Mode& m) {
        const std::string title = m.kind == Mode::Vanilla || m.title.empty() ? "Standard" : m.title;
        if (HasTeamClock(m)) {
            c.left.push_back({title, "Each team gets one clock for the whole match, and it runs while you plan your turn on the phone."});
            return;
        }
        Ask a;
        a.mode = m.id;
        a.opponents = kMaxOpponents;
        std::string why;
        if (Compose(a, reg, nullptr, &why).empty()) c.modes.push_back({m.id, title, m.kind == Mode::Vanilla ? std::string() : m.blurb});
        else c.left.push_back({title, "Its turns are too short for planning on the phone."});
    };
    if (const Mode* s = reg.FindMode(kStandard); s && s->available) take(*s);
    for (const Mode& m : reg.modes)
        if (m.kind == Mode::Declared && m.available) take(m);
    return c;
}
bool SecondPost(const char* text, uint32_t vm, uint32_t at) { return text && std::string_view(text) == "NOW" && vm == at; }

bool PlaysDraft(std::string_view text, std::string_view type) {
    const bool general = text == "NOW" || text == "NextRound" || text == "FromControllerSelect";
    const std::string_view what = general ? type : text;
    return what == "Multiplayer" || what.substr(0, 5) == "Quick";   // "Quick" and the QuickStart texts
}

bool LeftOver(int keep, std::string_view source, std::string_view hash, std::string_view jobSource, std::string_view jobHash, bool cameUp) {
    return !cameUp && keep >= 0 && source == jobSource && hash == jobHash;
}
}  // namespace melange::rules::local
