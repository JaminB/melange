#pragma once
// The rules of a match the player starts from their phone (docs/phone-protocol.md sections 14 and 15): their own team, and those
// of up to three more people with a phone each, against computer teams. Pure: options and a registry in, a resolved document out. The player's draft is
// neither read nor written. And the check of a match started with the draft itself (wum.rules.start). The game side is
// local/control.h.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "rules/doc.h"

namespace melange::rules::local {
constexpr const char* kStandard = "vanilla/FE.Scheme.Standard";
constexpr int kMaxHumans = 4;   // the teams the game's own quick starts bring
constexpr int kMaxLocalTeams = 4;   // people and opponents together
constexpr size_t kMaxPersonChars = 16;   // of a person's name
constexpr int kMaxOpponents = 3, kMaxWorms = 8, kMaxWormsTotal = 16;   // the game's own 16 worm slots

struct Ask {
    int opponents = 1;   // 1..3; 0 with two people or more
    int skill = 2;       // 1 easy, 2 normal, 3 hard
    int worms = 4;       // 1..8 in each team; all teams together at most kMaxWormsTotal
    std::string mode;    // "": the standard match
    uint32_t seed = 0;   // the opponents' names, personas and play
    // One for each team played from a phone, 1..4, in the order of the team slots: that person's name, "" for none given.
    std::vector<std::string> people = std::vector<std::string>(1);
};

struct ModeChoice {
    std::string id, title, blurb;
};
struct ModeLeft {
    std::string title, why;   // plain words for the player
};
struct Choices {
    std::vector<ModeChoice> modes;   // the standard match first
    std::vector<ModeLeft> left;
};

// A person's name as a team entry takes it: no control, invisible or broken characters, single spaces, at most
// kMaxPersonChars characters and kMaxAiNameBytes bytes. "" when nothing is left.
std::string CleanPerson(std::string_view name);

// "" when this machine can play such a match, else "no_mentat": no brain mod here that plays a team from a phone.
std::string Missing(const Registry& reg);
// What can be played with a phone. A mode is offered only when Compose makes a document of it.
Choices ModesFor(const Registry& reg);
// "" and *out, or a code: no_mentat, bad_mode, bad_request, failed (with *why).
std::string Compose(const Ask& ask, const Registry& reg, Resolved* out, std::string* why);

// The teams of a match with `humans` teams played by people (1 to 4, each one the game's own start brings) and the document's
// computer and phone teams. "" and *out, or bad_request, no_teams (fewer than two teams) or too_many_teams, with *why.
struct Line {
    int humans = 0;   // teams the game's own start brings
    int ai = 0;       // every teams.ai entry: one that plays a person's own seat too
    int seats = 0;    // those
};
std::string LineUp(const std::string& canonical, int humans, Line* out, std::string* why);

// The game posts StartGame twice for one quick start: with the start's name, then "NOW", both before the match's VM exists.
// `vm`: the VM serial now; `at`: the one when the first came.
bool SecondPost(const char* text, uint32_t vm, uint32_t at);

// Whether a StartGame starts a match between teams (the Quick Game, Versus and their next rounds), which plays the draft
// while the local switch is on. A mission, a challenge and the tutorials come by the same message and keep their own rules.
// `type`: GameOver.GameType at the post, which the general texts ("NOW", "NextRound", "FromControllerSelect") go by.
bool PlaysDraft(std::string_view text, std::string_view type);

// Whether the frozen rules are left over from a start Melange gave up: that start's own (`keep` >= 0, the same source and
// hash), and no match came of it.
bool LeftOver(int keep, std::string_view source, std::string_view hash, std::string_view jobSource, std::string_view jobHash, bool cameUp);
}  // namespace melange::rules::local
