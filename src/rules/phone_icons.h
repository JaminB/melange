#pragma once
// The phone companion's weapon icons (docs/oasis.md "Weapon icons", docs/phone-protocol.md section 12): which name and
// which 64x64 picture each weapon has on the panel right now, the pictures as PNGs named by their content, and the
// `weapons.icons` replies. Pure: no game, no files, no GL (oasis/rpc/weapons.cpp gathers the inputs).
#include <map>
#include <set>
#include <string>
#include <vector>

#include "rules/weapon_rows.h"
#include "tools/json_read.h"

namespace melange::rules::phone {

constexpr size_t kMaxWant = 16;        // pictures in one reply
constexpr size_t kHashChars = 32;      // the first 16 bytes of the PNG's SHA-256, in hex

struct Art {
    std::string png, hash;
};

// A 64x64 RGBA8 image (top row first) as a PNG with its hash. False when it cannot be encoded.
bool Encode(const std::vector<uint8_t>& rgba64, Art* out);
// Source-over of a 64x64 RGBA8 image onto another, as the game writes a replacement over a sub-icon of its sheet: the
// result stays opaque where the base is.
void Blend(std::vector<uint8_t>* base64px, const std::vector<uint8_t>& over);

// Every picture a match of this launch can show.
struct ArtSet {
    std::map<int, Art> slots;                // the game's own, by atlas slot (rules::IconSlot)
    std::map<std::string, Art> reskins;      // a weaponIcons replacement, by container name
    std::map<std::string, Art> clones;       // a clone's own panelIcon, by clone name
};

// What of the mods' declarations the running match has made live. Empty outside a match, and on a peer where the gate
// kept them off.
struct LiveClone {
    std::string name, title, base;   // title "" = shows its base's name
    bool ownIcon = false;
};
struct LiveState {
    std::map<std::string, std::string> renames;   // container -> the name shown (weaponText)
    std::set<std::string> reskins;                // containers whose weaponIcons panel icon is armed
    std::vector<LiveClone> clones;
};

struct Item {
    std::string id, name, hash;   // hash "": no picture
};
// The 58 catalog weapons (by container name) and the live clones, with what the player sees on the panel.
std::vector<Item> List(const std::vector<WeaponRow>& rows, const ArtSet& art, const LiveState& live);

// `want` of a request: at most kMaxWant well-formed hashes. False for anything else.
bool ParseWant(const json::Value& list, std::vector<std::string>* out);
std::string Base64(const std::string& bytes);

// {"ready":…,"weapons":[{"id","name","icon"?}]}
std::string ListJson(bool ready, const std::vector<Item>& items);
// {"ready":…,"icons":[{"hash","png"}]}: the wanted pictures this set holds; the rest are left out.
std::string IconsJson(bool ready, const ArtSet& art, const std::vector<std::string>& want);

}  // namespace melange::rules::phone
