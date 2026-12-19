#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "rules/doc.h"

// The lobby agreement's wire values and decisions (Melange 0.18; docs/rules.md "The lobby agreement"). Pure: no Steam,
// no game, so two machines that read the same lobby data decide alike. rules/lobby.cpp reads and writes the keys.
//
//   mlg.rules          (lobby data, owner)   "1;<owner steam id>;<hash16>;<bytes>;<chunks>"
//   mlg.rules.<i>      (lobby data, owner)   the canonical resolved document, split every kChunkBytes bytes
//   mlg.rules.status   (lobby data, owner)   "1;<owner steam id>;<drafting|proposed>" (absent: nothing to say)
//   mlg.rules.ack      (member data)         "1;<hash16>;ok", "1;<hash16>;err:<code>", "1;;off" ([Rules] Enabled=0)
//   mlg.rules.applied  (member data)         "1;<hash16 or ->;<scheme fnv16>" after each match VM's apply
namespace melange::rules::wire {

constexpr size_t kChunkBytes = 7000;    // Steam's lobby value limit is 8192
constexpr size_t kMaxChunks = 4;        // 24 KB / 7000, rounded up
constexpr int kMinMajor = 0, kMinMinor = 18, kMinPatch = 0;   // the first Melange that can apply lobby rules

struct Header {
    uint64_t owner = 0;
    std::string hash16;
    size_t bytes = 0, chunks = 0;
};
std::string BuildHeader(const Header& h);
bool ParseHeader(std::string_view v, Header* out);

// The document split into chunk values (at least one).
std::vector<std::string> Split(std::string_view canonical);
// The chunks joined and checked against the header: byte count and SHA-256 prefix. *why says what did not match.
bool Join(const Header& h, const std::vector<std::string>& chunks, std::string* canonical, std::string* why);

// Acks.
enum class AckKind : uint8_t { None, Ok, Error, Off };
struct Ack {
    AckKind kind = AckKind::None;
    std::string hash16, code;   // code: the error code (Error)
};
std::string BuildAck(const Ack& a);
Ack ParseAck(std::string_view v);   // None for "" or a malformed value
// The ack gate for teams.slots 32 (0.20): the error code this machine acks for a canonical document, "" when it can use
// it. A document with teams.slots 32 on a machine whose 32-worm storage is not ready gets "w32_unavailable"
// ("this machine can't hold 32 worms"); the start is then held like unknown_field.
constexpr const char* kW32Unavailable = "w32_unavailable";
constexpr const char* kW32UnavailableText = "this machine can't hold 32 worms";
std::string SlotsGate(std::string_view canonical, bool w32Ready);

// The roster's ack gate (Melange 0.21; docs/rules.md "AI teams"): the error code this machine acks for a canonical
// document with teams.ai, sides, max or takeover, "" when it can use it (or the document has no roster). In this order:
//   ai_unavailable      ai or takeover, and no AI layer here, or a brain mod is not enabled here at the document's version
//   teams8_unavailable  max 8, and no 8-team layer here
//   ai_owner            online: an AI team has no owner, or its owner is not a lobby member
//   too_many_teams      online: the lobby's humans plus the AI teams are more than max
//   too_many_sides      online: more than 4 sides once there are more than 4 teams
//   seat_refused        online: a seat names this machine's player, who does not play from the phone here
// The start is then held exactly like unknown_field (the code 0.20 peers ack for the same document). `why` gets a line
// for the host's banner.
constexpr const char* kAiUnavailable = "ai_unavailable";
constexpr const char* kTeams8Unavailable = "teams8_unavailable";
constexpr const char* kAiOwner = "ai_owner";
constexpr const char* kSeatRefused = "seat_refused";
struct RosterCaps {
    bool aiReady = false;               // rules/roster_caps.h AiLayerReady()
    bool teams8Ready = false;           // rules/roster_caps.h Teams8Ready()
    bool online = false;                // a lobby: owners must be members, and the member count is known
    std::vector<std::string> members;   // every lobby member's player key (PlayerKey), this machine included
    // A seat takes its owner's own team out of their hands, so a machine gives only its own and only while its player plays
    // from the phone (net/lobby_control.h PhoneSession): an owner cannot seat anyone else (docs/phone-protocol.md section 11).
    std::string me;                     // this machine's player key; "" = not checked
    bool phone = false;
};
std::string RosterGate(std::string_view canonical, const Registry& reg, const RosterCaps& caps, std::string* why = nullptr);
// The rules the owner publishes when members play from their phones (docs/phone-protocol.md section 11): `base` (the
// owner's draft while the rules switch is on, else ""; "" or an unusable one gives `baseMode` with nothing changed) plus,
// for each key of `phones` that has no Phone player of its own in it, a `seat` entry of persona "companion": the phone plays
// that member's own team. The turn is made 120 s where the mode lets it. Nothing is written: the draft stays as it is.
// False (with `why`) when this machine has no Mentat that plays from a phone, or nothing valid comes out.
bool ComposePhone(std::string_view base, std::string_view baseMode, const std::vector<std::string>& phones, const Registry& reg,
                  Resolved* out, std::string* why);
// The game's player key of a Steam id: "ST:" and the low 32 bits in lowercase hex ("ST:dbba0"; the net start data's
// Ti_Player, 0x402660).
std::string PlayerKey(uint64_t steamId);

// mlg.rules.applied: "1;<hash16>;<scheme fnv>" (0.18), or with a document that has teams (0.19)
// "1;<hash16>;<scheme fnv>;<teams fnv>" (teams/core.h TeamsFnv). A 0.19 host reads both forms.
struct Applied {
    std::string hash16;   // "-" = no rules were applied
    std::string fnv16;
    bool hasTeams = false;
    std::string teams16;  // the teams fnv (hasTeams)
};
std::string BuildApplied(const Applied& a);
bool ParseApplied(std::string_view v, Applied* out);

// mlg.rules.status: "drafting", "proposed" or "" (none).
bool ValidStatus(std::string_view s);
std::string BuildStatus(uint64_t owner, std::string_view status);   // "" for an empty status (the key is deleted)
// The status the lobby's value holds, "" when it is absent, malformed or written by another than `currentOwner`.
std::string StatusFor(std::string_view v, uint64_t currentOwner);

// "0.18.0", "0.18.0-dev", "1.2" -> true when at least 0.18.0.
bool VersionAtLeast(std::string_view version, int major, int minor, int patch);

// One lobby member as the start hold sees it.
struct Member {
    std::string name;
    bool self = false;          // this machine (the owner)
    bool hasMlg = false;        // a Melange member ("mlg" parses)
    std::string version;        // from "mlg"
    std::string ack;            // the raw mlg.rules.ack value
};
struct HoldVerdict {
    bool hold = false;
    std::vector<std::string> lines;   // one per member that holds the start: "<name> <reason>"
    std::string why;                  // the lines joined with "; "
    size_t agreed = 0, total = 0;     // members whose ack is ok for this hash, out of all members
};
// The owner's hold: published `hash16` ("" = no rules published: no hold), `pending` = an edit is not published yet.
HoldVerdict EvaluateHold(const std::string& hash16, bool pending, const std::vector<Member>& members);
// The owner's hold as the start check reads it on EVERY frame: `polled` (the last lobby poll's EvaluateHold, which runs
// only every few frames) or, when the document the owner wants published (`wantHash`, "" = none) is not the published
// one (`pubHash`), a hold at once: an edit or a switch change made since that poll must not let a start through on the
// previous document. The next poll sees the held start and publishes (or clears) at once.
HoldVerdict HoldNow(const std::string& wantHash, const std::string& pubHash, const HoldVerdict& polled);

// Adds the hold for a match of more than 4 teams (the document's AI teams and `players`) on a level whose mode takes 4
// (teams/LevelRefusal): `canonical` is the published document, `levelType` the picked level's. The line says what to change.
void HoldForLevel(HoldVerdict* v, std::string_view canonical, int players, int levelType);

// A member's applied value against the host's own: "" when it matches, else what differs.
std::string CompareApplied(const Applied& ours, const Applied& theirs);

// How many values a resolved document changes from its mode's base (the style's fields and weapons, and the declared
// match settings' defaults). -1 when the mode or its style is unknown here.
int CountChanges(std::string_view canonical, const Registry& reg);

}  // namespace melange::rules::wire
