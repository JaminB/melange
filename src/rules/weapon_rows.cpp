#include "rules/weapon_rows.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iterator>

namespace melange::rules {
namespace {
// The panel table of build 1077 (0x920e58), read from the exe's .data: {id, icon code} per cell.
constexpr uint32_t kPanel[kPanelCells][2] = {
    {1, 0xc01},  {13, 0x403}, {9, 0x802},  {26, 0x502}, {27, 0x602}, {28, 0x101},   // row 0
    {2, 0x301},  {3, 0x002},  {16, 0xa02}, {6, 0x501},  {7, 0xe02},  {23, 0x203},   // row 1
    {12, 0x401}, {11, 0x701}, {10, 0xd02}, {4, 0xe01},  {29, 0x703}, {22, 0xf02},   // row 2
    {8, 0x601},  {5, 0x201},  {15, 0xd01}, {17, 0x103}, {24, 0x202}, {19, 0x902},   // row 3
    {14, 0x901}, {25, 0xc02}, {20, 0x702}, {18, 0xf01}, {21, 0x603}, {67, 0},       // row 4
    {36, 0x302}, {35, 0x801}, {41, 0x001}, {37, 0x402}, {34, 0x102}, {42, 0x503},   // row 5
    {38, 0xa01}, {40, 0x303}, {39, 0xb01}, {67, 0},     {67, 0},     {43, 0x803},   // row 6
};

// The name table of build 1077 (0x90c920), ids 0..68; nullptr where the catalog has no entry (the placeholders).
constexpr const char* kNames[] = {
    nullptr,                  "kWeaponBazooka",         "kWeaponGrenade",        "kWeaponClusterGrenade",
    "kWeaponAirstrike",       "kWeaponDynamite",        "kWeaponHolyHandGrenade", "kWeaponBananaBomb",
    "kWeaponLandmine",        "kWeaponShotgun",         "kWeaponBaseballBat",    "kWeaponProd",
    "kWeaponFirePunch",       "kWeaponHomingMissile",   "kWeaponFlood",          "kWeaponSheep",
    "kWeaponGasCanister",     "kWeaponOldWoman",        "kWeaponConcreteDonkey", "kWeaponSuperSheep",
    "kWeaponStarburst",       "kWeaponFactoryWeapon",   "kWeaponAlienAbduction", "kWeaponFatkins",
    "kWeaponScouser",         "kWeaponNoMoreNails",     "kWeaponPoisonArrow",    "kWeaponSentryGun",
    "kWeaponSniperRifle",     "kWeaponSuperAirstrike",  nullptr /*ClusterBomb*/, nullptr /*Bananette*/,
    nullptr,                  nullptr,                  "kUtilityGirder",        "kUtilityNinjaRope",
    "kUtilityParachute",      "kUtilityJetpack",        "kUtilitySkipGo",        "kUtilitySurrender",
    "kUtilityChangeWorm",     "kUtilityRedbull",        "kUtilityBubbleTrouble", "kUtilityBinoculars",
    "kUtilityDoubleDamage",   "kUtilityCrateShower",    "kUtilityCrateSpy",      "kUtilityArmour",
    nullptr,                  nullptr,                  "kMysteryMineLayer",     "kMysteryMineTriplet",
    "kMysteryBarrelTriplet",  "kMysteryFlood",          "kMysteryDisarm",        "kMysteryTeleport",
    "kMysteryQuickWalk",      "kMysteryLowGravity",     "kMysteryDoubleTurnTime", "kMysteryHealth",
    "kMysteryDamage",         "kMysterySuperHealth",    "kMysterySpecialWeapon", "kMysteryBadPoison",
    "kMysteryGoodPoison",
};

bool IsAlnum(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
char Up(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }
}  // namespace

int VanillaCellId(int cell) { return cell >= 0 && cell < kPanelCells ? static_cast<int>(kPanel[cell][0]) : -1; }
uint32_t VanillaIconCode(int cell) { return cell >= 0 && cell < kPanelCells ? kPanel[cell][1] : 0; }

const char* ContainerName(int id) {
    return id >= 0 && id < static_cast<int>(std::size(kNames)) ? kNames[id] : nullptr;
}

const Weapon* WeaponByContainer(std::string_view container) {
    size_t n = 0;
    const Weapon* ws = Weapons(&n);
    for (size_t i = 0; i < n; ++i) {
        const char* c = ContainerName(ws[i].id);
        if (c && container == c) return &ws[i];
    }
    return nullptr;
}

std::string TextKey(std::string_view container) { return "Text." + std::string(container); }
std::string HelpKey(std::string_view container, int line) { return "HelpText." + std::string(container) + std::to_string(line); }

std::string Initials(std::string_view name) {
    std::vector<std::string_view> words;
    size_t i = 0;
    while (i < name.size()) {
        while (i < name.size() && !IsAlnum(name[i])) ++i;
        const size_t s = i;
        while (i < name.size() && IsAlnum(name[i])) ++i;
        if (i > s) words.push_back(name.substr(s, i - s));
    }
    std::string out;
    if (words.empty()) return out;
    if (words.size() == 1) {
        out += Up(words[0][0]);
        if (words[0].size() > 1) out += Up(words[0][1]);
        return out;
    }
    for (size_t k = 0; k < words.size() && out.size() < 3; ++k) out += Up(words[k][0]);
    return out;
}

std::vector<WeaponRow> BuildWeaponRows(const RowInputs& in) {
    size_t n = 0;
    const Weapon* ws = Weapons(&n);
    std::vector<WeaponRow> rows;
    rows.reserve(n);
    auto text = [&](const std::string& key, std::string* out) { return in.text && in.text(key, out) && !out->empty(); };
    for (size_t i = 0; i < n; ++i) {
        WeaponRow r;
        r.w = &ws[i];
        const char* c = ContainerName(ws[i].id);
        r.container = c ? c : "";
        if (c) {
            text(TextKey(c), &r.vanillaName);
            for (int line = 0; line < kMaxHelpLines; ++line) {
                std::string h;
                if (!text(HelpKey(c, line), &h)) break;
                r.help += (r.help.empty() ? "" : "\n") + h;
            }
        }
        r.name = r.vanillaName.empty() ? std::string(ws[i].key) : r.vanillaName;
        for (const TextRename& t : in.renames) {
            if (t.weapon != r.container) continue;
            if (!t.name.empty()) r.name = t.name;
            if (!t.help.empty()) r.help = t.help;
            if (!t.name.empty() || !t.help.empty()) r.renamedBy = t.mod;
            break;
        }
        for (const IconIn& ic : in.icons)
            if (ic.weapon == r.container && !ic.panelIcon.empty()) {
                r.iconBy = ic.mod;
                break;
            }
        if (ws[i].cell >= 0) r.iconCode = VanillaIconCode(ws[i].cell);
        for (const CloneIn& cl : in.clones) {
            if (!cl.replaces.empty() && cl.replaces == r.container) r.takenBy = cl.name;
            if (cl.base != r.container) continue;
            CloneRow cr;
            cr.name = cl.name;
            cr.mod = cl.mod;
            cr.cell = cl.cell;
            cr.ownIcon = !cl.panelIcon.empty();
            r.clones.push_back(std::move(cr));
        }
        if (in.styleWeapons) {
            auto it = in.styleWeapons->find(ws[i].key);
            if (it != in.styleWeapons->end()) {
                r.hasBase = true;
                r.base = it->second;
            }
        }
        rows.push_back(std::move(r));
    }
    // Clone titles need the base's final name: "" in the manifest means the clone shows its base's text.
    for (WeaponRow& r : rows)
        for (CloneRow& cr : r.clones)
            for (const CloneIn& cl : in.clones)
                if (cl.name == cr.name) cr.title = cl.title.empty() ? r.name : cl.title;
    return rows;
}

// ---------------------------------------------------------------- the icon atlas

int IconSlot(uint32_t code) {
    const uint32_t sheet = code & 0xff, sub = (code >> 8) & 0xff;
    if ((code >> 16) != 0 || sheet < 1 || sheet > 3 || sub > 15) return -1;
    return static_cast<int>((sheet - 1) * 16 + sub);
}

void SlotUv(int slot, float uv[4]) {
    const float x = static_cast<float>((slot % kAtlasCols) * kIconPitch + kIconGutter);
    const float y = static_cast<float>((slot / kAtlasCols) * kIconPitch + kIconGutter);
    const float s = static_cast<float>(kAtlasPx);
    uv[0] = x / s;
    uv[1] = y / s;
    uv[2] = (x + kIconPx) / s;
    uv[3] = (y + kIconPx) / s;
}

bool IconAtlas::PutSheet(int sheet, const uint8_t* rgb, size_t size) {
    if (sheet < 1 || sheet > 3 || !rgb || size != kSheetBytes) return false;
    for (int sub = 0; sub < 16; ++sub) {
        const int slot = (sheet - 1) * 16 + sub;
        const int sx = (sub % 4) * kIconPx, sy = (sub / 4) * kIconPx;
        for (int y = 0; y < kIconPx; ++y)
            for (int x = 0; x < kIconPx; ++x) {
                const uint8_t* s = rgb + (static_cast<size_t>(sy + y) * 256 + sx + x) * 3;
                uint8_t* d = At(slot, x, y);
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                d[3] = 255;
            }
        filled_[slot] = true;
    }
    return true;
}

bool IconAtlas::Blend(int slot, const uint8_t* rgba64) {
    if (slot < 0 || slot >= kAtlasSlots || !rgba64) return false;
    for (int y = 0; y < kIconPx; ++y)
        for (int x = 0; x < kIconPx; ++x) {
            const uint8_t* s = rgba64 + (static_cast<size_t>(y) * kIconPx + x) * 4;
            uint8_t* d = At(slot, x, y);
            const unsigned a = s[3];
            for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>((s[c] * a + d[c] * (255 - a) + 127) / 255);
            d[3] = 255;
        }
    filled_[slot] = true;
    return true;
}

bool IconAtlas::Copy(int from, int to) {
    if (from < 0 || from >= kAtlasSlots || to < 0 || to >= kAtlasSlots) return false;
    for (int y = 0; y < kIconPx; ++y) memcpy(At(to, 0, y), At(from, 0, y), kIconPx * 4);
    filled_[to] = filled_[from];
    return true;
}

void IconAtlas::FinishBorders() {
    for (int slot = 0; slot < kAtlasSlots; ++slot) {
        if (!filled_[slot]) continue;
        const int ox = (slot % kAtlasCols) * kIconPitch, oy = (slot / kAtlasCols) * kIconPitch;
        for (int y = 0; y < kIconPitch; ++y)
            for (int x = 0; x < kIconPitch; ++x) {
                const int ix = std::clamp(x - kIconGutter, 0, kIconPx - 1), iy = std::clamp(y - kIconGutter, 0, kIconPx - 1);
                if (ix == x - kIconGutter && iy == y - kIconGutter) continue;
                memcpy(&px_[(static_cast<size_t>(oy + y) * kAtlasPx + ox + x) * 4], At(slot, ix, iy), 4);
            }
    }
}

std::vector<uint8_t> IconAtlas::Greyed() const {
    std::vector<uint8_t> g(px_.size());
    for (size_t i = 0; i + 3 < px_.size(); i += 4) {
        const unsigned l = (px_[i] * 77u + px_[i + 1] * 150u + px_[i + 2] * 29u) >> 8;
        const uint8_t v = static_cast<uint8_t>(l * 55 / 100);
        g[i] = g[i + 1] = g[i + 2] = v;
        g[i + 3] = px_[i + 3];
    }
    return g;
}

std::vector<uint8_t> IconAtlas::Icon(int slot) const {
    std::vector<uint8_t> out(static_cast<size_t>(kIconPx) * kIconPx * 4);
    if (slot < 0 || slot >= kAtlasSlots) return out;
    for (int y = 0; y < kIconPx; ++y)
        memcpy(&out[static_cast<size_t>(y) * kIconPx * 4],
               &px_[(static_cast<size_t>((slot / kAtlasCols) * kIconPitch + kIconGutter + y) * kAtlasPx +
                     (slot % kAtlasCols) * kIconPitch + kIconGutter) * 4],
               kIconPx * 4);
    return out;
}

}  // namespace melange::rules
