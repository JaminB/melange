#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The match setup fingerprint (the SETP chunk): level, land, theme, data bank, scheme and teams, as a JSON object.
// The recorder stores it after tick 1; the player takes it again at tick 1 of a replay and compares.
namespace melange::wormsign::setup {
constexpr int kVersion = 1;

struct Team {
    std::string name;
    uint32_t worms = 0;
};
struct Data {
    std::string level, landFile, landTheme, dataBank, timeOfDay, levelDetails, lastScheme, schemeName;
    std::string levelSim;            // sha256 of the level script text the match loaded; "" for none
    uint64_t scheme = 0, init = 0;   // FNV of GM.SchemeData / GM.GameInitData (strings dereferenced, refs skipped)
    std::string schemeRaw;           // hex of the scheme's integer settings, for diagnosing a mismatch
    uint64_t schemeHead = 0;         // `scheme` before the settings tail: lets Compare check an older recording exactly
    // Match rules (Melange 0.18): the applied resolved document (canonical JSON), its SHA-256 and the dereferencing
    // scheme fnv read back at tick 1 (hex). Empty when the match had no rules.
    std::string rules, rulesHash, rulesFnv;
    std::string roster;              // the AI roster (Melange 0.21; teams::RosterJson), "" for a match without one
    bool haveScheme = false, haveInit = false;
    std::vector<Team> teams;
};

// GM.SchemeData is 0x174 bytes: the 26 integer settings from +0x10c, then the bools Permanent, TelepadsOn and
// MineFactoryOn (+0x170..+0x172) and one byte of padding (+0x173) that the game never initializes. That byte held
// 0x72 in a replay's Quick Game and 0x00 in the recorded one (gt-ld-2, 2026-11-27, a loaded box), so the replay was
// refused with "scheme settings" differing. The fingerprint reads it as 0.
constexpr uint32_t kSchemeSettings = 0x10c, kSchemeSize = 0x174, kSchemePad = 0x173;
// Continues `h` over the settings tail [kSchemeSettings, kSchemeSize) of a SchemeData image, the padding read as 0,
// and writes the tail's hex to *raw (the padding as "00") when given.
uint64_t SchemeTailHash(const uint8_t* scheme, uint64_t h, std::string* raw = nullptr);

std::string ToJson(const Data& d);
// True when `live` agrees with every field `recorded` has; otherwise *why names the first difference.
// A recording with a newer fingerprint version is not compared (true, *why says so). A recording made before the
// padding byte was masked hashed whatever that byte held: its scheme still matches when the live schemeHead continued
// over its schemeRaw gives its hash and that schemeRaw equals the live one outside the padding byte.
bool Compare(std::string_view recorded, std::string_view live, std::string* why);

// Reads the live setup. Main thread, in a match (after the level has loaded).
bool Capture(Data* out);
}  // namespace melange::wormsign::setup
