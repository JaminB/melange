#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "rules/doc.h"

// Reading rules documents for people and mods (Melange 0.18; wum.rules.diff / explain / setting, wum.sim.setting): the
// difference between two resolved documents, a plain-text explanation, and one match setting's value. Pure: no game, no
// Lua, no files. The output is deterministic, so every machine and every test sees the same text for the same pair.
namespace melange::rules {

// One value that differs between two resolved documents. `from` and `to` are JSON scalars as text ("" = absent).
struct Change {
    std::string kind;    // "mode", "scheme", "weapon", "teams" or "setting"
    std::string path;    // "mode", "scheme.TurnTime", "weapons.Bazooka.ammo", "teams.worms.2", "teams.spawns", "mods.sandtide.teamClockMs"
    std::string key;     // the game style field, the weapon entry or the setting key ("mode" for the mode)
    std::string mod;     // setting: the mod id
    std::string field;   // weapon: "ammo", "crate" or "delay"; teams.ai.N / takeover: the field
    std::string from, to;
};

// The changes from resolved document `a` to resolved document `b` (JSON text of the resolved form). Order: the mode, the
// game style fields in catalog order, the weapons in catalog order (ammo, crate, delay), the teams (worms.1..4, spawns, slots;
// an absent member reads as spawns "engine" and worms ""; Melange 0.21: max, sides.N, ai.N.<field> with field = name,
// level, persona, worms, side, owner, seed, brain, then takeover.on / level / afkTurns), then the mods' settings by mod
// id and key. False (with `why`) when a text is not a JSON object.
bool DiffResolved(std::string_view a, std::string_view b, std::vector<Change>* out, std::string* why);

// The resolved document of a mode's own defaults ({"format", "mode"}); "" when the mode does not resolve here.
std::string BaseOf(std::string_view modeId, const Registry& reg);

// Plain text for a resolved document, against its mode's defaults ("" when the mode does not resolve). `name` is the
// authoring document's display name ("" = none). ASCII only; the same document gives the same bytes.
std::string ExplainResolved(std::string_view resolved, std::string_view name, const Registry& reg);

// A match setting's value, as the sim and the HUD read it.
struct SettingValue {
    enum Kind : uint8_t { None, Number, Bool, String } kind = None;
    double number = 0;
    bool boolean = false;
    std::string text;
};
// `mod`'s setting `key`: the value in `resolved` (a frozen document; null = no rules), else the declared default of the
// registry. False when the mod declares no such setting (undeclared).
bool ReadSetting(const json::Value* resolved, const Registry& reg, std::string_view mod, std::string_view key, SettingValue* out);
// Every match setting `mod` declares, in declaration order, with its value as ReadSetting gives it.
std::vector<std::pair<std::string, SettingValue>> ReadSettings(const json::Value* resolved, const Registry& reg, std::string_view mod);


// A parsed copy of the last resolved document asked for, keyed by its SHA-256, so a HUD or a sim script that reads a
// setting every frame parses a 24 KB document once. Not thread-safe: one cache per thread that uses it.
struct DocCache {
    std::string sha;
    json::Value doc;
    bool ok = false;
    // The parsed document of `canonical` (null when it does not parse); `sha` is its hash.
    const json::Value* Get(const std::string& sha256, const std::string& canonical);
};

}  // namespace melange::rules
