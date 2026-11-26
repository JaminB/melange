#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The Rules field catalog (0.18): every editable value of a SchemeData (the game's "Game Style") and the 58 weapon
// entries, with the type, range, units, labels and weapon tags that the rules document, its validator, the Landsraad
// UI, the generated JSON Schema and the RPC `rules.schema` all share. Pure data and pure checks: no game, no Lua, no
// I/O. The tables are in fields.inc; docs/rules-fields.md is generated from them (the selftest checks it is current).
namespace melange::rules {

// How a scalar is stored and edited.
enum class FieldType : uint8_t {
    Int,       // an integer in [min, max], in steps of `step` from `min`
    Bool,      // a true bool of SchemeData (MineFactoryOn, TelepadsOn); the document writes true/false
    Enum,      // an integer that is one of `options[].value`
    StrEnum,   // a string that is one of `options[].key` (AssistedShotLevel); never set by a scheme file's "fields"
};

struct EnumOption {
    int value;          // Enum: the stored integer. StrEnum: the position in the list (not stored by the game)
    const char* key;    // StrEnum: the string the game stores. Enum: nullptr
    const char* label;
};

struct Field {
    const char* name;           // the SchemeData field name; also the key in a rules document's "scheme"
    FieldType type;
    int min, max, step;         // Int bounds (Enum: the smallest and largest option value); step 1 when not stepped
    const EnumOption* options;  // Enum and StrEnum
    int nOptions;
    const char* unit;           // "ms", "s", "%", "hp", or ""
    const char* group;          // time, worms, suddendeath, crates, objects, match, special
    const char* label;
    const char* help;
    bool earlyRead;             // read before the match VM exists, so a write at VM creation may be too late (provisional until ld-01)
    bool editable;              // false: listed for completeness, refused by the validator
};

enum class WeaponKind : uint8_t { Weapon, Utility, Mystery };

// Tags (docs/rules-fields.md, "Weapon tags"). Every weapon has at least one.
enum Tag : uint16_t {
    kTagMelee = 1 << 0,
    kTagAirstrike = 1 << 1,
    kTagExplosive = 1 << 2,
    kTagThrown = 1 << 3,
    kTagBallistic = 1 << 4,
    kTagFire = 1 << 5,
    kTagAnimal = 1 << 6,
    kTagUtility = 1 << 7,
    kTagMovement = 1 << 8,
};
constexpr int kTagCount = 9;

struct Weapon {
    const char* key;    // the SchemeData field name: "Bazooka", "SelectWorm", "BadPoisonMystery"
    int id;             // WeaponNameEnum value (the engine's inventory index)
    WeaponKind kind;
    int cell;           // weapons panel cell row*6+col, 0..41; -1: not on the panel (crates only)
    uint16_t tags;
};

// Per-weapon value ranges (the same for all 58; a mystery entry takes only `crate`, its ammo and delay stay 0).
constexpr int kAmmoMin = -1, kAmmoMax = 99;      // -1 = infinite, 0 = absent
constexpr int kCrateMin = 0, kCrateMax = 100;    // crate weight
constexpr int kDelayMin = 0, kDelayMax = 20;     // own-team turns a weapon stays greyed from the start of a match
constexpr int kWeaponCount = 58;
constexpr int kFreeCells[] = {29, 39, 40};       // empty vanilla cells (weapon clones take them)

const Field* Fields(size_t* n);
const Weapon* Weapons(size_t* n);
const Field* FindField(std::string_view name);
const Weapon* FindWeapon(std::string_view key);
const char* TagName(Tag t);
bool ParseTag(std::string_view name, Tag* out);
std::string TagsToString(uint16_t tags);    // "explosive,thrown"

// Range checks. `why` (optional) gets a short message; the caller adds the path.
bool CheckInt(const Field& f, int64_t v, std::string* why);
bool CheckStr(const Field& f, std::string_view v, std::string* why);
// `which` is "ammo", "crate" or "delay" (any case).
bool CheckWeaponValue(std::string_view which, const Weapon& w, int64_t v, std::string* why);

}  // namespace melange::rules
