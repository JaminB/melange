#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "rules/doc.h"

// Applying the rules (Melange 0.18; docs/rules.md "Applying the rules"). The match's rules are one resolved document,
// frozen before the match: offline at the local WXMsg.StartGame (a `rules.test` document, else the draft while the
// local switch is on), online at the lobby agreement (ld-06 calls Freeze). At every match VM creation (each round
// included), before the level's Initialise reads the style, the frozen document is written into GM.SchemeData:
// Name and the scalars through EditContainer, the 58 weapon entries in C++ into private copies of the
// WeaponSettingsData objects (so no object that the style bank, a GameDataSetupMsg or anything else shares is ever
// written). GM.SchemeData is put back as it was once the match is over. Main thread unless noted.
namespace melange::rules {

struct MatchRules {
    std::string canonical, sha256, hash16, mode, schemeName;
    std::string source;   // "test" (rules.test), "draft" (the local switch), "lobby" (ld-06), "phone" (ArmLocal from the phone)
    int keep = -1;        // offline: only the first `keep` teams the game's own start brings play (ArmLocal), -1 for all
};
constexpr const char* kSourcePhone = "phone";
constexpr const char* kSourceDraft = "draft";

// Freezes `r` (a resolved document) as the rules of the coming match. Replaces any frozen document.
void Freeze(const Resolved& r, const char* source);
// Drops the frozen document; GM.SchemeData is put back if it still holds applied rules.
void Unfreeze(const char* why);
// The frozen document (null: none). Any thread.
std::shared_ptr<const MatchRules> Frozen();
// The document applied to the live match VM (null: none, or no match VM). Any thread. ld-07's wum.sim.setting reads it.
std::shared_ptr<const MatchRules> Applied();

// The local "use these rules" switch (wum.rules.active, ld-07): while on, a local match freezes the draft at its
// StartGame (a match between teams only: missions, challenges and the tutorials keep their own rules). Off by default and not persisted.
void SetLocalActive(bool on);
bool LocalActive();

// The last apply: hash16, the dereferencing scheme fnv read back, and whether the read-back equalled the plan.
struct ApplyResult {
    bool ok = false;
    std::string hash16, mode, fnv16, error;
    uint32_t round = 0;       // 1 for the first VM of the frozen document, 2 for the next round...
    uint32_t overrides = 0;   // values that differ from what GM.SchemeData held before the apply
    uint32_t serial = 0;      // counts every apply and failed apply of the session
};
ApplyResult LastApply();

// The dereferencing fnv of GM.SchemeData now ("" when it cannot be read).
std::string CurrentSchemeFnv();
bool CurrentSchemeFnv64(uint64_t* out);   // the same as a number; reads memory only (the Wormsign contributor)

// True when this build applies rules (the Rules module is on and the exe is build #1077). Any thread.
bool ApplyReady();
// Replay (Wormsign, ld-05): validates a recorded resolved document against the registry now (its SHA-256 must equal
// `sha256`) and freezes it with source "replay": the next match VM gets it, whatever the local switch or a rules.test
// document would do. False with *why (the reason shown to the player) when this build cannot reproduce it.
bool FreezeReplay(std::string_view canonical, std::string_view sha256, std::string* why);
// A match Melange itself starts (local/control.h): `r` is the rules of the next local match, for that match alone, whatever
// the draft and the local switch say. Neither is read or written here. `source`: kSourcePhone for the phone's own rules,
// kSourceDraft for the draft (wum.rules.start). DisarmLocal takes back one that no match has used.
void ArmLocal(const Resolved& r, const char* source, int keep);
void DisarmLocal();
// The start of `r` from `source` was given up: the rules it froze at the game's StartGame are dropped, unless its match
// came up (`cameUp`) or something else is frozen by now.
void DropLocal(const Resolved& r, const char* source, bool cameUp);
// Drops a frozen document whose source is "replay" (a replay ended or was disarmed); any other source is kept.
void UnfreezeReplay();

namespace contrib {
// The Wormsign contributor `melange.rules` (src/rules/contrib.cpp): rulesHash and the dereferencing scheme fnv, the
// fnv read at tick 1 and again whenever a turn has started. Added by the Rules module; Remove at Uninstall.
void Register();
void Unregister();
}  // namespace contrib

// The lobby agreement's hook around each match VM's creation (ld-06, rules/lobby.cpp): called with before = true as the
// VM is created, ahead of the apply (an online match whose freeze point was missed freezes the lobby's document then),
// and with before = false after it (Applied() and LastApply() then tell what this VM got). Main thread.
using VmHook = void (*)(bool before);
void SetVmHook(VmHook fn);

namespace apply {
// Called by the Rules module's Install (known exe builds only): hooks, events and the verbs rules.test, rules.local
// and rules.applied.
bool Install();
}  // namespace apply
}  // namespace melange::rules
