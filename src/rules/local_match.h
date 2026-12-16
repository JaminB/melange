#pragma once
// The rules of a match the player starts from their phone (docs/phone-protocol.md section 14): their own team played from
// the phone against computer teams. Pure: options and a registry in, a resolved document out. The player's draft is
// neither read nor written. The game side is local/control.h.
#include <cstdint>
#include <string>
#include <vector>

#include "rules/doc.h"

namespace melange::rules::local {
constexpr const char* kStandard = "vanilla/FE.Scheme.Standard";
constexpr int kMaxOpponents = 3, kMaxWorms = 8, kMaxWormsTotal = 16;   // the game's own 16 worm slots

struct Ask {
    int opponents = 1;   // 1..3
    int skill = 2;       // 1 easy, 2 normal, 3 hard
    int worms = 4;       // 1..8 in each team; all teams together at most kMaxWormsTotal
    std::string mode;    // "": the standard match
    uint32_t seed = 0;   // the opponents' names, personas and play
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

// "" when this machine can play such a match, else "no_mentat": no brain mod here that plays a team from a phone.
std::string Missing(const Registry& reg);
// What can be played with a phone. A mode is offered only when Compose makes a document of it.
Choices ModesFor(const Registry& reg);
// "" and *out, or a code: no_mentat, bad_mode, bad_request, failed (with *why).
std::string Compose(const Ask& ask, const Registry& reg, Resolved* out, std::string* why);
}  // namespace melange::rules::local
