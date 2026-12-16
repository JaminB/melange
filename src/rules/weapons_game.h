#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "rules/weapon_rows.h"

// The game side of the weapon catalog (Melange 0.18): wum.rules.weapons rows with the game's text and the accepted
// weaponText/weaponIcons/clone declarations of this launch, and the panel icon atlas wum.draw.weaponIcon draws from.
// Main thread only.
namespace melange::rules::wgame {

// The 58 rows (rules/weapon_rows.h) with `base` from the style `styleKey` ("" = none). The text is read from the
// game's string table once per launch, after the mods' weapon declarations are frozen.
std::vector<WeaponRow> Rows(std::string_view styleKey);

// The icon atlas. The first call starts a worker that reads the three "Weapon Panel Icons" sheets from
// Data\Bundles\Bundl09.xom (about a second) and puts the mods' replacement and clone icons in; a later call on the main
// thread uploads the two textures (normal, greyed) once it has finished.
enum class AtlasState { Loading, Ready, Failed };
AtlasState Atlas(unsigned* tex, unsigned* texOff, std::string* why);

// Reads the three "Weapon Panel Icons" sheets of Data\Bundles\Bundl09.xom into slots 0..47. About a second; any
// thread, no shared state.
bool LoadSheets(const std::wstring& bundle, IconAtlas* out, std::string* why);

// The atlas slot that shows `name`: a catalog key ("Bazooka"), a container name ("kWeaponBazooka", "kUtilityChangeWorm")
// or a clone name ("kWeaponAcidSpitter", "AcidSpitter"). -1 when it has no panel icon (crate-only utilities and the
// mysteries) or is unknown; *why says which. *label gets the name the game shows for it (for the initials fallback).
int SlotFor(std::string_view name, std::string* label, std::string* why);

}  // namespace melange::rules::wgame
