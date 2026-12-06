#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// What a mod declares for the Rules (Melange 0.18): its `modes` and `matchSettings` in spice.json (MASTER section 2.1,
// docs/spice.md "Modes and match settings"). Plain data, parsed for shape by mods/spice.cpp and checked against the
// field catalog by rules/registry.cpp. Header only, so every target that compiles spice.cpp needs nothing more.
namespace melange::rules {

// A JSON scalar a declaration holds: a default, a lock, a preset value or a `when` condition.
struct Lit {
    enum Kind : uint8_t { Int, Bool, Str } kind = Int;
    int64_t i = 0;   // Int: the value; Bool: 0 or 1
    std::string s;   // Str
    bool operator==(const Lit& o) const { return kind == o.kind && i == o.i && s == o.s; }
};

constexpr int64_t kInt24 = 1 << 24;   // match-setting integers stay within +-2^24 (exact in the sim's float32 Lua 5.0)

enum class SettingType : uint8_t { Int, Bool, Enum };

// One match-scope setting: in a mode's `settings` or in the mod's `matchSettings`.
struct SettingDecl {
    std::string key;
    SettingType type = SettingType::Int;
    Lit def;                                     // Int: Int; Bool: Bool; Enum: Str (one of options)
    int64_t min = 0, max = 0, step = 1;          // Int only
    std::string unit;                            // "", "ms", "permille" or "count" (display only)
    std::vector<std::string> options, labels;    // Enum: the values; labels (optional) are their display texts
    std::string label, help, group;
    std::vector<std::pair<std::string, Lit>> when;   // UI visibility only; validation ignores it
    int line = 0;
};

struct FeaturedField {
    std::string field, label;   // a scheme field the mode card shows first; label "" = the catalog's
};

struct PresetDecl {
    std::string id, label;
    std::vector<std::pair<std::string, Lit>> values;   // the mode's setting keys and scheme field names
    int line = 0;
};

struct ModeDecl {
    std::string id, title, scheme, blurb, card;
    std::vector<FeaturedField> featured;
    std::vector<std::pair<std::string, Lit>> lock;   // scheme field -> the value the mode pins
    std::vector<std::string> requiresMods;           // "requires": content mods that must be on (the declaring mod is implicit)
    std::vector<SettingDecl> settings;
    std::vector<PresetDecl> presets;
    int line = 0;
};

// Limits a manifest may not exceed.
constexpr size_t kMaxModes = 8, kMaxModeSettings = 32, kMaxMatchSettings = 32, kMaxPresets = 16, kMaxOptions = 32;

}  // namespace melange::rules
