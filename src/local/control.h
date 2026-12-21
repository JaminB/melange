#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "rules/local_match.h"

// Local matches Melange starts itself, the way the game's Quick Game goes, with rules and a map for that one start: the
// phone's (below) and a mod's (wum.rules.start, StartDraft).
// A local match started and ended from the phone (docs/phone-protocol.md sections 14 and 15): one to four teams of people,
// each played from a phone, against computer teams. It goes the way the game's Quick Game goes, with rules and a map for that one start;
// the player's draft, the "use these rules" switch and the game's own set-up are never written. All functions: main thread.
namespace melange::local {
struct Map {
    std::string id, title;
    bool mod = false;
};
struct Options {
    bool ready = false;
    std::string code;   // why not: no_mentat, no_rules
    rules::local::Choices modes;
    std::vector<Map> maps;   // by title
};
Options ReadOptions();

struct Op {
    std::string name;    // "start" or "end"; "" before the first one
    uint32_t seq = 0;    // goes up by one for every accepted call
    bool pending = false;
    std::string error;   // "" on success: wrong_menu, not_started, timeout, paused
    std::string detail;
};
struct Status {
    const char* state = "none";   // none, menu, lobby, match
    std::string match;            // names the running match; "" for none
    bool ours = false, online = false, played = false;
    Op op;
};
Status Read();

// Each starts an operation and returns "" (accepted; watch Read().op), or a code with `why`: unsupported_build, busy,
// in_match, online, in_lobby, changed, no_mentat, no_rules, bad_mode, bad_map, bad_request, failed.
// `map` "": one of the maps at random. `replace`: the match to end first, as Read().match named it.
std::string Start(const rules::local::Ask& ask, const std::string& map, const std::string& replace, std::string* why);
std::string End(const std::string& match, std::string* why);
// The draft as a match now, whatever the local switch says: `humans` teams played by people on this PC (the player's own
// first), the draft's computer teams after them. Only from the menus: it never ends a match. Codes as above without
// `replace`, and not_valid, no_teams, too_many_teams.
std::string StartDraft(int humans, const std::string& map, std::string* why);
// "" when StartDraft could go ahead from here, else why not (wrong_menu while the menus load).
std::string CanStart();
std::vector<Map> Maps();   // what `map` may name, by title

void Install();   // subscribes the per-frame step
}  // namespace melange::local
