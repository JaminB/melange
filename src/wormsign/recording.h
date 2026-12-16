#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "melange/wormsign.h"
#include "wormsign/format.h"
#include "wormsign/records.h"

// A .wsr recording loaded for replay: header facts, seeds, pre-match draws, inputs, tick hashes and the setup.
namespace melange::wormsign {
struct Recording {
    int format = 0, engineHash = 0;
    bool complete = false, online = false;
    std::string exeBuild, contentHash, melange, contributors;  // contributors: "name@version,..." in name order
    std::vector<std::string> fixes;                           // HEAD fixes: the agreed online sim fixes that ran
    std::vector<std::string> features;                        // HEAD fixes that are core features this build replays (kCoreFeatures)
    std::vector<rec::Seed> seeds;
    std::vector<rec::Draw> draws;
    std::vector<rec::Input> inputs;                           // in call order (callT ascending)
    uint32_t firstTick = 0, lastTick = 0;                     // 0, 0 when no ticks
    std::vector<TickHash> ticks;                              // index tick - firstTick
    std::vector<uint8_t> have;                                // per index: 0 for a gap
    std::string setup;                                        // SETP JSON, "" if none
    std::string rules, rulesHash;                             // SETP: the match's resolved rules document and its SHA-256, "" for none
    bool rosterStock = false, rosterOnly = false;             // SETP roster: the [CpuTest] modes the match ran with (test only)
    int rosterKeep = -1;                                      // ... and how many of the frontend's teams played (-1: all)
    int rosterStart = -1;                                     // ... and its StartAlly
    std::vector<std::string> contribNames;                    // HEAD contributors, in name order
    std::vector<rec::ContribChange> contribChanges;           // CTRB, in tick order

    bool Tick(uint32_t tick, TickHash* out) const;
    uint32_t TickCount() const;
    // Per-contributor hashes at `tick` (contribNames order) from the CTRB changes; false when none were recorded.
    bool ContribHashes(uint32_t tick, std::vector<uint64_t>* out) const;
};

// Core features a recording's HEAD "fixes" may list and this build replays: "teams-1" (worms per team, Melange 0.19;
// teams/apply.h), "worms-32" (a match with 32 worm slots, Melange 0.20) and "teams-8" (more than 4 teams, 0.21). An older Melange takes them for sim fixes
// and refuses the recording.
bool IsCoreFeature(const std::string& name);

// Decodes every chunk the player needs. False with *err for a file that cannot be replayed at all.
bool LoadRecording(const wsr::Reader& r, Recording* out, std::string* err);

struct ArmEnv {
    std::string exeBuild = "1077";
    std::string contentHash;          // ours, "" when vanilla
    bool anyContent = false;          // [Wormsign] ReplayAnyContent
    bool inLobby = false, online = false, inMatch = false;
    bool rulesAvailable = false;      // this build applies match rules (rules::ApplyReady)
    bool w32Ready = false;            // this machine holds 32 worm slots (teams::w32::Ready, Melange 0.20)
    bool t8Ready = false;             // this machine holds 8 teams (teams::t8::Ready, Melange 0.21)
};
// Why this recording cannot be armed here, or "" when it can.
std::string ArmRefusal(const Recording& rec, const ArmEnv& env);

// "name@version,..." from a HEAD "contributors" array of {name, version} objects or "name@version" strings.
std::string ContributorKey(const std::string& headJson);
}  // namespace melange::wormsign
