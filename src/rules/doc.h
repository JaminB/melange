#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "rules/decl.h"
#include "rules/fields.h"
#include "tools/json_read.h"

// The rules document `melange-rules-1` (docs/rules.md; landsraad-lobby.md section 3, MASTER section 2.2): parse,
// validate, resolve against a registry, write canonical JSON, hash. Pure: no game, no files, no Lua. The registry it
// resolves against is plain data (rules/registry.h builds it from LOCAL.XOM, the mods' schemes and their spice.json).
namespace melange::rules {

constexpr const char* kFormat = "melange-rules-1";
constexpr size_t kMaxDocBytes = 24 * 1024;   // the authoring text and the resolved canonical bytes
constexpr size_t kMaxNameChars = 80, kMaxNoteChars = 280;

// One validation error. `path` is dotted ("weapons.Bazooka.ammo", "mods.sandtide.teamClockMs", "" for the document).
// Codes: unknown_mode, mode_unavailable, unknown_field, unknown_weapon, unknown_mod, unknown_setting, type, range,
// enum, too_large, format, duplicate_key, locked, not_int24, deps.
struct Problem {
    std::string path, code, message;
    bool hasRange = false;
    int64_t min = 0, max = 0;
    std::vector<std::string> allowed;   // enum: the values allowed
};

// A game style's values (a SchemeData): every catalog field by name and the 58 weapon entries.
struct Style {
    std::string key;                                        // SchemeData.Name ("FE.Scheme.Standard", "FETXT.Scheme.Sandworms")
    std::string title;                                      // display text ("" when unknown)
    std::string mod;                                        // the mod whose `schemes` added it; "" for a built-in
    std::string unlock;                                     // SchemeData.Lock (built-ins gated by progression)
    std::map<std::string, Lit> fields;                      // catalog field -> value (Int, Bool, or Str for AssistedShotLevel)
    std::map<std::string, std::array<int64_t, 3>> weapons;  // catalog weapon key -> [ammo, crate, delay]
};

// A mode the host can pick. Ids: "vanilla/<StyleKey>", "scheme/<StyleKey>", "<modId>/<modeId>".
struct Mode {
    enum Kind : uint8_t { Vanilla, Scheme, Declared } kind = Vanilla;
    std::string id, mod, title, blurb, scheme, card;        // mod: the declaring (Declared) or providing (Scheme) mod
    std::vector<FeaturedField> featured;
    std::vector<std::pair<std::string, Lit>> lock;
    std::vector<std::string> requiresMods;
    std::vector<SettingDecl> settings;
    std::vector<PresetDecl> presets;
    bool available = true;                                  // false: its mod (or a required one) is off
    std::string why;                                        // why it is unavailable
};

struct ModEntry {
    std::string id, name, version;
    bool enabled = false;
    std::vector<SettingDecl> matchSettings;
};

// A weapon clone (spice.json "weapons"): it shares its base's ammo, crate and delay.
struct Clone {
    std::string name;    // "kWeaponAcidSpitter"
    std::string title;   // "Acid Spitter" ("" when unknown)
    std::string base;    // the catalog key it shares ("Bazooka")
    std::string mod;
};

struct Registry {
    std::vector<Style> styles;
    std::vector<Mode> modes;
    std::vector<ModEntry> mods;
    std::vector<Clone> clones;

    const Style* FindStyle(std::string_view key) const;
    const Mode* FindMode(std::string_view id) const;
    const ModEntry* FindMod(std::string_view id) const;
    const Clone* FindClone(std::string_view name) const;   // "kWeaponAcidSpitter" or "AcidSpitter"
    // Every match setting `mod` declares: its modes' settings, then its matchSettings.
    std::vector<const SettingDecl*> MatchSettings(std::string_view mod) const;
};

struct Resolved {
    std::string canonical;     // the resolved document's canonical JSON (what is hashed, published and applied)
    std::string sha256;        // lowercase hex of SHA-256(canonical): rulesHash
    std::string hash16;        // its first 16 hex digits
    std::string mode, schemeName;
};

// The "teams" member (docs/rules.md): worms is 1..8 for every team or up to 4 entries 0..8 (0 = the lobby's count), spawns
// is "safe" (default) or "engine". Problems carry paths under "teams". False when there is any.
struct TeamsSpec {
    int worms[4] = {0, 0, 0, 0};   // padded with 0; all 0 when worms is absent
    bool anyWorms = false;         // some entry is not 0
    std::string spawns = "safe";
    int slots = 16;                // 16 or 32; 16 resolves to absent
};
bool ParseTeams(const json::Value& teams, TeamsSpec* out, std::vector<Problem>* problems);

// Validates an authoring (or resolved) document and, when there is no problem and `out` is given, resolves it.
std::vector<Problem> Validate(const json::Value& doc, const Registry& reg, Resolved* out = nullptr);
// The same from text: the 24 KB cap, then a strict parse (a duplicate key is reported with its path), then Validate.
std::vector<Problem> ValidateText(std::string_view text, const Registry& reg, Resolved* out = nullptr);

// Canonical JSON of any value: members sorted by key (byte order), no whitespace, integers only (false when a number
// has a fraction or is outside +-2^53), true/false/null, strings escaped as JSON requires.
bool Canonical(const json::Value& v, std::string* out);
std::string Sha256Hex(std::string_view bytes);   // "" when the platform hash fails
std::string Hash16(std::string_view sha256Hex);

// The first duplicate member key in `text` (a strict JSON text), with its dotted path; false when there is none or the
// text is not JSON.
bool FindDuplicateKey(std::string_view text, std::string* path);

// The problems as a JSON array of {path, code, message, min?, max?, allowed?}.
std::string ProblemsJson(const std::vector<Problem>& problems);

// A JSON Schema (draft 2020-12) of the authoring form for this registry: the mode enum, every field's and weapon's
// range, and each mod's settings. docs/rules-1.schema.json is the static, registry-free version.
std::string Schema(const Registry& reg);
// The registry-free schema docs/rules-1.schema.json holds (any mode id, any mod settings); the selftest checks the file.
std::string StaticSchema();

// The default value of a declared setting as JSON text ("180000", "true", "\"player\"").
std::string LitJson(const Lit& l);

}  // namespace melange::rules
