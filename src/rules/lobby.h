#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The lobby agreement on the match's rules (Melange 0.18; docs/rules.md "The lobby agreement"). In an online lobby the
// owner publishes its rules (the draft, while wum.rules.active / the local switch is on) as lobby data, every member
// checks and acks them, the owner's start is held until every member acked the current document, and every machine
// freezes the agreed document once, when the match leaves the lobby (the simfix agreement point). After each match VM's
// apply every machine reports what it applied, and the host compares. Main thread unless noted.
namespace melange::rules::lobby {

struct Member {
    uint64_t id = 0;
    std::string name;
    bool self = false, owner = false;
    // "ok", "err:<code>", "none" (no ack for the current document), "vanilla" (no Melange), "old" (Melange before 0.18),
    // "off" ([Rules] Enabled=0)
    std::string ack;
    std::string applied;   // the raw mlg.rules.applied value ("" before the match)
};

struct State {
    bool inLobby = false, owner = false;
    std::string hash16;         // the lobby's current document ("" = no rules)
    std::string mode, modeTitle, canonical;
    int changes = -1;           // values changed from the mode's base (-1 unknown)
    std::string ourAck;         // this machine's ack value
    bool pending = false;       // owner: an edit is waiting for its publish
    bool holding = false;       // owner: the start is held
    std::string why;            // owner: why it is held
    uint32_t heldFrames = 0;    // owner: frames the start was held for the rules
    std::string status;         // the owner's mlg.rules.status ("" / drafting / proposed)
    uint32_t mismatches = 0;    // applied-value mismatches the host found this session (wum.rules event "mismatch")
    std::vector<Member> members;   // everyone, this machine included
};
State Snapshot();

// mlg.rules.status: the owner's "drafting" / "proposed" / "" (cleared). False when this machine is not the lobby owner
// or the value is not one of those. Status() reads the current owner's value on any member.
bool SetStatus(std::string_view status, std::string* why);
std::string Status();

// Called by the Rules module's Install (known builds): the start hold, the banner, the freeze hook and the verbs
// rules.lobby, rules.set and rules.status.
bool Install();

}  // namespace melange::rules::lobby
