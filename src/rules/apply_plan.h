#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "rules/fields.h"

// What applying a resolved rules document writes into GM.SchemeData, and the dereferencing hash of a SchemeData
// (docs/rules.md "Applying the rules"; ld-01's findings in docs/rules-re.md on branch rules-re). Pure: no game. The game
// side (apply.cpp) reads the object into a SchemeImage, writes the plan and reads it back.
namespace melange::rules {

// SchemeData's layout in build #1077 (the exe's field descriptors: flags<<24 | index<<16 | offset).
constexpr uint32_t kSchemeSize = 0x174;
constexpr uint32_t kSchemeName = 0x14;          // char* (Name)
constexpr uint32_t kSchemeAssisted = 0x108;     // char* (AssistedShotLevel)
constexpr uint32_t kSchemeRef0 = 0x20;          // 58 WeaponSettingsData refs, in catalog (= schema) order, 4 bytes each
constexpr uint32_t kSchemeWins = 0x114;
constexpr uint32_t kWsdAmmo = 0x14, kWsdCrate = 0x18, kWsdDelay = 0x1c;   // WeaponSettingsData i32 fields

// Where a catalog scalar lives in a SchemeData: offset and size (4 for i32, 1 for a bool byte). False for a field
// that has no stored scalar (AssistedShotLevel is a string; see kSchemeAssisted).
bool ScalarOffset(std::string_view field, uint32_t* off, uint32_t* size);

// A SchemeData as read from the game (or built by a test): the raw object bytes, the two strings, and each weapon
// ref's {Ammo, Crate, Delay} (`has[i]` false: the ref is null).
struct SchemeImage {
    std::array<uint8_t, kSchemeSize> raw{};
    std::string name, assisted;
    std::array<std::array<int32_t, 3>, kWeaponCount> w{};
    std::array<bool, kWeaponCount> has{};
    int32_t I32(uint32_t off) const;
    void SetI32(uint32_t off, int32_t v);
};

// The dereferencing hash (64-bit FNV-1a): Name's bytes, WindMaxStrength (+0x18), the i32 block +0x10c..+0x16f, the
// bools TelepadsOn and MineFactoryOn (+0x171..+0x172), then the 58 weapons' {Ammo, Crate, Delay} in field order (a
// null ref hashes as three INT32_MIN). No pointer enters it, so equal settings hash equal on every machine. This is the
// fnv of `[rules] applied` lines and of mlg.rules.applied.
uint64_t SchemeFnv(const SchemeImage& s);
std::string Hex16(uint64_t v);

// One scalar the plan writes.
struct PlanScalar {
    const Field* field = nullptr;
    uint32_t off = 0, size = 4;
    int32_t value = 0;   // Bool: 0/1
};

// A resolved document turned into writes.
struct Plan {
    std::string mode, schemeName, assisted;   // assisted: "" = not written
    std::vector<PlanScalar> scalars;          // in catalog order
    std::array<std::array<int32_t, 3>, kWeaponCount> weapons{};   // catalog order: [ammo, crate, delay]
};

// From the canonical resolved form (`"resolved":1`; Resolved::canonical). Every catalog field the document's "scheme"
// holds becomes a write (a non-editable one, such as Special, is refused); all 58 weapons must be present.
bool MakePlan(std::string_view resolvedJson, Plan* out, std::string* why);

// The engine-Lua chunk that writes Name and the scalars through EditContainer("GM.SchemeData") (the engine's own field
// setters), as levels::test does. Built from catalog names, integers and checked strings only: no input becomes code.
std::string ScalarChunk(const Plan& p);

// What GM.SchemeData should read back as after the plan is applied to `before` (refs non-null).
SchemeImage Expected(const SchemeImage& before, const Plan& p);

// The values `after` changed from `before`, as "TurnTime 45000->20000", "Bazooka.ammo -1->2", "Name A->B".
std::vector<std::string> Changes(const SchemeImage& before, const SchemeImage& after);

// The early-read fields (catalog earlyRead) whose value the plan changes, as "Wins 1->2".
std::vector<std::string> EarlyReadChanges(const SchemeImage& before, const Plan& p);

}  // namespace melange::rules
