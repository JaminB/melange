#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "rules/local_match.h"

// A local match started and ended from the phone (docs/phone-protocol.md section 14): the player's own team, played from
// the phone, against computer teams. It goes the way the game's Quick Game goes, with rules and a map for that one start;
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

void Install();   // subscribes the per-frame step
}  // namespace melange::local
