#pragma once
// The spice.json "ai" block, version 1 (Melange 0.21): hints a plugin gives a computer player about its weapons, its
// mechanics and its levels. docs/spice.md "AI hints" is the reference; docs/weapons.md "The AI contract" says how an AI
// uses them. Pure functions (tests/thumper_selftest.cpp).
//
// The block is optional and never fails the mod: a block that breaks a rule is dropped as a whole with a warning, keys
// this version does not know are ignored with a warning. What survives is kept as canonical JSON (members sorted by
// key, no whitespace) and read back by wum.rules.registry().mods[i].ai (clients) and wum.sim.hints(mod) (sim mods).
// spice.json is inside the content hash byte for byte, so the block is too, and a manifest without one hashes exactly
// as before.
#include <string>
#include <vector>

namespace melange::json {
struct Value;
}

namespace melange::spice::ai {
constexpr int kVersion = 1;
constexpr size_t kMaxBytes = 32 * 1024;   // the canonical block
constexpr size_t kMaxWeapons = 128, kMaxMechanics = 32, kMaxLevels = 64, kMaxHazards = 32;
constexpr size_t kMaxText = 200;          // free text ("note" of a weapon, "advice")

struct Checked {
    bool present = false;         // the manifest has an "ai" member
    std::string canonical;        // the kept block; "" when absent or dropped
    std::string dropped;          // why the block was dropped ("" when kept or absent)
    std::vector<std::string> ignored;   // "ai.<path>: not a key ai version 1 knows" (the block is kept)
};
Checked Check(const json::Value& block);

// Canonical JSON: object members sorted by key (byte order), no whitespace, integers within +-2^53 without a fraction,
// other numbers with 17 significant digits, strings escaped as RFC 8259 requires (UTF-8 kept as is).
std::string Canonical(const json::Value& v);

// "<mod>.<key>": the note a hint refers to (wum.sim.note(key, t) in mod <mod>).
bool ValidNoteRef(const std::string& s);
// The key of wum.sim.note: 1-48 of [A-Za-z0-9_.-], not starting with '.' or '-'.
bool ValidNoteKey(const std::string& s);
}  // namespace melange::spice::ai
