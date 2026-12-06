#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "rules/fields.h"

// The weapon catalog as a mod sees it (wum.rules.weapons, Melange 0.18): the 58 catalog entries with the text the game
// shows for them now (a weaponText rename wins over the game's string table), their tags, the clones that share them
// and a style's values; and the panel icon atlas that wum.draw.weaponIcon draws from: the game's three "Weapon Panel
// Icons" sheets, with the enabled mods' weaponIcons replacements and clone icons put in, as the panel shows them in a
// match. Pure: no game, no files, no GL (rules/weapons_game.cpp gathers the inputs and owns the texture).
namespace melange::rules {

// ---------------------------------------------------------------- the game's static tables (build 1077)
// The weapons panel (0x920e58): 42 cells of {weapon id, icon code}, row*6+col. A free cell holds id 67
// (kWeaponUndefined) and icon code 0. Icon code = sheet (1..3) | sub-icon (0..15) << 8. Static data in the exe: clones
// write cells only while a match is live, so these are the vanilla values.
constexpr int kPanelCells = 42, kPanelCols = 6, kPanelRows = 7;
constexpr int kUndefinedId = 67;
int VanillaCellId(int cell);              // the weapon id in that cell; kUndefinedId for a free cell; -1 out of range
uint32_t VanillaIconCode(int cell);       // 0 for a free cell or out of range
// The name table (0x90c920): the engine's container name of a weapon id ("kWeaponBazooka", "kUtilityChangeWorm",
// "kMysteryHealth"); nullptr for an id the catalog does not list (placeholders such as kWeaponOneBeforeFirst).
const char* ContainerName(int id);
const Weapon* WeaponByContainer(std::string_view container);   // "kWeaponBazooka" -> the catalog row; nullptr
// The game's string-table keys for a weapon's panel name and help lines ("Text.kWeaponBazooka", "HelpText.kWeaponBazooka0").
std::string TextKey(std::string_view container);
std::string HelpKey(std::string_view container, int line);
constexpr int kMaxHelpLines = 8;

// "Holy Hand Grenade" -> "HHG", "Bazooka" -> "BA", "Acid Spitter" -> "AS", "Ninja Rope" -> "NR"; at most 3 letters,
// upper case ASCII; non-ASCII letters are skipped. "" for a name with no ASCII letter or digit.
std::string Initials(std::string_view name);

// ---------------------------------------------------------------- catalog rows
struct TextRename {        // spice.json weaponText, accepted for this launch
    std::string mod, weapon, name, help;   // weapon: the container name; name/help "" = not renamed
};
struct CloneIn {           // spice.json weapons, accepted for this launch
    std::string mod, name, base;            // name "kWeaponAcidSpitter", base "kWeaponBazooka"
    int cell = -1;
    std::string replaces;                   // the vanilla container whose cell it takes, "" for a free cell
    std::string title, help;                // its text.name / text.help ("" = the base's)
    std::string panelIcon;                  // "" = shows its base's icon
};
struct IconIn {            // spice.json weaponIcons, accepted for this launch
    std::string mod, weapon, panelIcon;     // weapon: the container name; panelIcon "" = only a HUD icon
};

struct CloneRow {
    std::string name, title, mod;
    int cell = -1;
    bool ownIcon = false;                   // false: it shows its base's icon
};

struct WeaponRow {
    const Weapon* w = nullptr;              // the catalog entry (key, id, kind, cell, tags)
    std::string container;                  // "kWeaponBazooka"
    std::string name;                       // what the game shows now: the rename, else the string table, else the key
    std::string vanillaName;                // the string table's text ("" when unknown)
    std::string help;                       // the help lines joined with "\n" (rename first), "" when unknown
    std::string renamedBy, iconBy;          // the mod whose weaponText / weaponIcons applies, "" for none
    uint32_t iconCode = 0;                  // the vanilla panel icon code, 0 when the weapon has no panel cell
    std::string takenBy;                    // a clone that takes this weapon's panel cell ("" = none)
    std::vector<CloneRow> clones;           // clones whose base is this weapon
    bool hasBase = false;
    std::array<int64_t, 3> base{};          // the style's [ammo, crate, delay]
};

struct RowInputs {
    // The game's string table: true and the text for a key it knows.
    std::function<bool(const std::string& key, std::string* out)> text;
    std::vector<TextRename> renames;
    std::vector<CloneIn> clones;
    std::vector<IconIn> icons;
    const std::map<std::string, std::array<int64_t, 3>>* styleWeapons = nullptr;   // catalog key -> [ammo, crate, delay]
};

// The 58 rows in catalog (SchemeData) order.
std::vector<WeaponRow> BuildWeaponRows(const RowInputs& in);

// ---------------------------------------------------------------- the icon atlas
// Our copy of the panel icons, one RGBA8 image (top row first): an 8x8 grid of 96-pixel cells, each holding one 64x64
// icon in the middle and a 16-pixel border that repeats the icon's edge pixels, so filtering and the mip chain never
// mix two icons (down to a 6-pixel icon). Slots 0..47: sheet a, sub-icon s at (a-1)*16+s. Slots 48..63: clone icons.
constexpr int kIconPx = 64, kIconPitch = 96, kIconGutter = (kIconPitch - kIconPx) / 2, kAtlasCols = 8;
constexpr int kAtlasPx = kIconPitch * kAtlasCols, kAtlasSlots = kAtlasCols * kAtlasCols;
constexpr int kSheetSlots = 48, kFirstCloneSlot = 48, kMaxCloneSlots = kAtlasSlots - kFirstCloneSlot;
constexpr size_t kSheetBytes = 256 * 256 * 3;          // one game sheet, RGB8 top-down (xom::image::ExtractMip)
constexpr size_t kAtlasBytes = static_cast<size_t>(kAtlasPx) * kAtlasPx * 4;
// The free sub-icon whose empty tile backs a clone's icon (the panel writes clone icons over sheet 3's free tiles).
constexpr int kEmptyTileSheet = 3, kEmptyTileSub = 15;

int IconSlot(uint32_t iconCode);                       // -1 for a code that names no sub-icon
// Texture coordinates (0..1, v down) of a slot's 64x64 icon.
void SlotUv(int slot, float uv[4]);

class IconAtlas {
public:
    IconAtlas() : px_(kAtlasBytes, 0) {}
    // Copies a game sheet's 16 sub-icons (RGB8, 256x256, top row first) into slots (sheet-1)*16 .. +15, opaque.
    bool PutSheet(int sheet, const uint8_t* rgb, size_t size);
    // Alpha-blends a 64x64 RGBA8 icon (top row first) over the slot, as the game writes a replacement over a sub-icon.
    bool Blend(int slot, const uint8_t* rgba64);
    // Copies slot `from` into slot `to` (a clone tile starts as the empty tile).
    bool Copy(int from, int to);
    void Fill(int slot, bool on) { if (slot >= 0 && slot < kAtlasSlots) filled_[slot] = on; }
    bool Filled(int slot) const { return slot >= 0 && slot < kAtlasSlots && filled_[slot]; }
    // Repeats every filled slot's edge pixels into its border. Run once after the last Put/Blend/Copy.
    void FinishBorders();
    // A greyed copy for state "off": luminance, darkened to 55%, alpha kept.
    std::vector<uint8_t> Greyed() const;
    const std::vector<uint8_t>& Pixels() const { return px_; }
    // One icon's 64x64 RGBA8 pixels (tests).
    std::vector<uint8_t> Icon(int slot) const;

private:
    uint8_t* At(int slot, int x, int y) {
        return &px_[(static_cast<size_t>((slot / kAtlasCols) * kIconPitch + kIconGutter + y) * kAtlasPx +
                     (slot % kAtlasCols) * kIconPitch + kIconGutter + x) * 4];
    }
    std::vector<uint8_t> px_;
    bool filled_[kAtlasSlots] = {};
};

}  // namespace melange::rules
