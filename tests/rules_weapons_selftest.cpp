// rules_weapons_selftest - the weapon catalog rows and the panel icon atlas of wum.rules.weapons / wum.draw.weaponIcon
// (src/rules/weapon_rows.*), offline: the game's static panel and name tables against the ld-02 catalog, initials, the
// rows with renames, replacement icons and clones, and the atlas layout.
//
// Usage: rules_weapons_selftest [--game <WormsXHD dir>] [--png <out.png>]
// With --game the three "Weapon Panel Icons" sheets are read from Data\Bundles\Bundl09.xom into an atlas (and written
// to --png when given, for a look); without it that part is skipped.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "rules/phone_icons.h"
#include "rules/weapon_rows.h"
#include "xom/image.h"
#include "xom/xom.h"

using namespace melange::rules;
namespace fs = std::filesystem;

namespace {
int g_pass = 0, g_fail = 0, g_skip = 0;
void Check(bool ok, const std::string& name) {
    if (ok) {
        ++g_pass;
        std::printf("ok   - %s\n", name.c_str());
    } else {
        ++g_fail;
        std::printf("FAIL - %s\n", name.c_str());
    }
}

void Tables() {
    size_t n = 0;
    const Weapon* ws = Weapons(&n);
    Check(n == 58, "58 catalog weapons");
    bool names = true, cells = true, roundTrip = true;
    std::set<int> usedCells, usedSlots;
    int onPanel = 0;
    for (size_t i = 0; i < n; ++i) {
        const char* c = ContainerName(ws[i].id);
        if (!c) {
            names = false;
            std::printf("  no container name for %s (id %d)\n", ws[i].key, ws[i].id);
            continue;
        }
        roundTrip = roundTrip && WeaponByContainer(c) == &ws[i];
        if (ws[i].cell < 0) continue;
        ++onPanel;
        usedCells.insert(ws[i].cell);
        if (VanillaCellId(ws[i].cell) != ws[i].id) {
            cells = false;
            std::printf("  cell %d holds id %d, the catalog says %s = %d\n", ws[i].cell, VanillaCellId(ws[i].cell), ws[i].key, ws[i].id);
        }
        usedSlots.insert(IconSlot(VanillaIconCode(ws[i].cell)));
    }
    Check(names, "every catalog id has the engine's container name");
    Check(roundTrip, "WeaponByContainer finds each catalog row back");
    Check(cells, "the panel table's ids match the catalog's cells");
    Check(onPanel == 39 && usedCells.size() == 39, "39 weapons and utilities sit on the panel");
    Check(usedSlots.size() == 39 && !usedSlots.count(-1), "they use 39 distinct sub-icons of the three sheets");
    bool free = true;
    for (int c : kFreeCells) free = free && VanillaCellId(c) == kUndefinedId && VanillaIconCode(c) == 0;
    Check(free, "the free cells 29, 39 and 40 are empty");
    const int empty = (kEmptyTileSheet - 1) * 16 + kEmptyTileSub;
    Check(!usedSlots.count(empty), "the empty tile a clone icon goes on is no weapon's icon");
    Check(std::string(ContainerName(40)) == "kUtilityChangeWorm" && FindWeapon("SelectWorm")->id == 40,
          "SelectWorm is the engine's kUtilityChangeWorm");
    Check(ContainerName(0) == nullptr && ContainerName(30) == nullptr && ContainerName(65) == nullptr && ContainerName(-1) == nullptr,
          "placeholders and ids outside the table have no name");
    Check(VanillaIconCode(0) == 0xc01 && IconSlot(0xc01) == 12, "the Bazooka is sheet 1, sub-icon 12");
    Check(IconSlot(0) == -1 && IconSlot(0x1003) == -1 && IconSlot(0x104) == -1 && IconSlot(0x10f03) == -1 && IconSlot(0xf03) == 47,
          "IconSlot refuses codes that name no sub-icon");
    Check(TextKey("kWeaponBazooka") == "Text.kWeaponBazooka" && HelpKey("kWeaponBazooka", 2) == "HelpText.kWeaponBazooka2",
          "the string-table keys");
}

void InitialsTests() {
    Check(Initials("Holy Hand Grenade") == "HHG", "Initials: Holy Hand Grenade -> HHG");
    Check(Initials("Bazooka") == "BA", "Initials: Bazooka -> BA");
    Check(Initials("Acid Spitter") == "AS", "Initials: Acid Spitter -> AS");
    Check(Initials("super  sheep") == "SS", "Initials: lower case and double spaces");
    Check(Initials("Mega-Super Banana Bomb") == "MSB", "Initials: at most 3");
    Check(Initials("") == "" && Initials("  -- ") == "", "Initials: nothing to take");
    Check(Initials("X") == "X", "Initials: one letter");
}

std::map<std::string, std::string> FakeText() {
    return {{"Text.kWeaponBazooka", "Bazooka"},
            {"HelpText.kWeaponBazooka0", "Fires a shell."},
            {"HelpText.kWeaponBazooka1", "Mind the wind."},
            {"Text.kWeaponGrenade", "Grenade"},
            {"Text.kWeaponHolyHandGrenade", "Holy Hand Grenade"},
            {"Text.kWeaponBaseballBat", "Baseball Bat"},
            {"Text.kUtilityBinoculars", "Binoculars"},
            {"Text.kUtilityChangeWorm", "Select Worm"}};
}

void Rows() {
    const auto text = FakeText();
    RowInputs in;
    in.text = [&](const std::string& k, std::string* out) {
        auto it = text.find(k);
        if (it == text.end()) return false;
        *out = it->second;
        return true;
    };
    in.renames = {{"kindjal", "kWeaponBazooka", "Ripper", ""}, {"kindjal", "kWeaponGrenade", "Pipe Bomb", "Nails inside."}};
    in.icons = {{"kindjal", "kWeaponBazooka", "icons/ripper.png"}, {"kindjal", "kWeaponGrenade", ""}};
    in.clones = {{"kindjal", "kWeaponAcidSpitter", "kWeaponBazooka", 29, "", "Acid Spitter", "", "icons/acid-spitter.png"},
                 {"kindjal", "kWeaponGraveSpade", "kWeaponBaseballBat", 41, "kUtilityBinoculars", "Grave Spade", "", "icons/gravespade.png"},
                 {"other", "kWeaponBazookaTwo", "kWeaponBazooka", 39, "", "", "", ""}};
    std::map<std::string, std::array<int64_t, 3>> style = {{"Bazooka", {-1, 0, 0}}, {"Sheep", {2, 5, 3}}};
    in.styleWeapons = &style;
    const std::vector<WeaponRow> rows = BuildWeaponRows(in);
    Check(rows.size() == 58, "58 rows");
    auto row = [&](const char* key) -> const WeaponRow* {
        for (const WeaponRow& r : rows)
            if (std::string(r.w->key) == key) return &r;
        return nullptr;
    };
    const WeaponRow* baz = row("Bazooka");
    Check(baz && baz->name == "Ripper" && baz->vanillaName == "Bazooka" && baz->renamedBy == "kindjal",
          "a weaponText rename is the name; the string table's text is vanillaName");
    Check(baz && baz->help == "Fires a shell.\nMind the wind.", "help: every HelpText line, joined");
    Check(baz && baz->iconBy == "kindjal" && baz->iconCode == 0xc01, "iconBy names the weaponIcons mod");
    Check(baz && baz->hasBase && baz->base[0] == -1 && baz->container == "kWeaponBazooka", "base from the style");
    Check(baz && baz->clones.size() == 2 && baz->clones[0].title == "Acid Spitter" && baz->clones[0].cell == 29 &&
              baz->clones[0].ownIcon && baz->clones[1].title == "Ripper" && !baz->clones[1].ownIcon,
          "clones listed on their base; a clone without a title shows its base's current name");
    const WeaponRow* gr = row("Grenade");
    Check(gr && gr->name == "Pipe Bomb" && gr->help == "Nails inside." && gr->iconBy.empty(),
          "a renamed help replaces the lines; a HUD-only weaponIcons rule is no panel icon");
    const WeaponRow* bin = row("Binoculars");
    Check(bin && bin->takenBy == "kWeaponGraveSpade" && bin->w->cell == 41, "a clone that takes a cell is takenBy on the vanilla row");
    const WeaponRow* bat = row("BaseballBat");
    Check(bat && bat->clones.size() == 1 && bat->clones[0].name == "kWeaponGraveSpade", "Grave Spade is a clone of the bat");
    const WeaponRow* sw = row("SelectWorm");
    Check(sw && sw->name == "Select Worm" && sw->container == "kUtilityChangeWorm", "SelectWorm reads kUtilityChangeWorm's text");
    const WeaponRow* dd = row("DoubleDamage");
    Check(dd && dd->name == "DoubleDamage" && dd->iconCode == 0 && !dd->hasBase && dd->vanillaName.empty(),
          "no string-table text: the key; no panel cell: no icon; not in the style: no base");
    const WeaponRow* sheep = row("Sheep");
    Check(sheep && sheep->base[0] == 2 && sheep->base[1] == 5 && sheep->base[2] == 3, "base is [ammo, crate, delay]");
    const WeaponRow* myst = row("HealthMystery");
    Check(myst && myst->container == "kMysteryHealth" && myst->w->kind == WeaponKind::Mystery, "mysteries carry their container name");
    RowInputs none;
    const auto bare = BuildWeaponRows(none);
    Check(bare.size() == 58 && bare[0].name == bare[0].w->key && !bare[0].hasBase, "no text function and no style: keys, no base");
}

void Atlas() {
    // A synthetic sheet: sub-icon k is a solid colour (k, sheet, 7); one pixel marks each icon's top-left corner.
    IconAtlas a;
    for (int sheet = 1; sheet <= 3; ++sheet) {
        std::vector<uint8_t> rgb(kSheetBytes);
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const int k = (y / 64) * 4 + x / 64;
                uint8_t* p = &rgb[(static_cast<size_t>(y) * 256 + x) * 3];
                p[0] = static_cast<uint8_t>(k);
                p[1] = static_cast<uint8_t>(sheet);
                p[2] = (x % 64 == 0 && y % 64 == 0) ? 200 : 7;
            }
        Check(a.PutSheet(sheet, rgb.data(), rgb.size()), "PutSheet " + std::to_string(sheet));
    }
    Check(!a.PutSheet(4, nullptr, 0) && !a.PutSheet(1, std::vector<uint8_t>(10).data(), 10), "PutSheet refuses a bad sheet");
    bool placed = true;
    for (int slot = 0; slot < kSheetSlots; ++slot) {
        const auto icon = a.Icon(slot);
        placed = placed && icon[0] == slot % 16 && icon[1] == slot / 16 + 1 && icon[2] == 200 && icon[3] == 255 &&
                 icon[(63 * 64 + 63) * 4 + 2] == 7 && a.Filled(slot);
    }
    Check(placed, "sub-icon k of sheet s lands upright in slot (s-1)*16+k");
    Check(!a.Filled(kFirstCloneSlot), "clone slots start empty");
    // Blend: a half-transparent red over slot 12.
    std::vector<uint8_t> red(64 * 64 * 4);
    for (size_t i = 0; i < red.size(); i += 4) red[i] = 255, red[i + 3] = 128;
    Check(a.Blend(12, red.data()), "Blend");
    {
        const auto icon = a.Icon(12);
        Check(icon[4] >= 133 && icon[4] <= 135 && icon[5] <= 1 && icon[7] == 255, "Blend is alpha over the vanilla pixels, opaque");
    }
    Check(a.Copy(47, kFirstCloneSlot) && a.Filled(kFirstCloneSlot) && a.Icon(kFirstCloneSlot) == a.Icon(47), "Copy starts a clone tile");
    Check(!a.Blend(64, red.data()) && !a.Copy(-1, 3), "out-of-range slots are refused");
    a.FinishBorders();
    const auto& px = a.Pixels();
    Check(px.size() == kAtlasBytes, "the atlas is 768x768 RGBA");
    auto at = [&](int x, int y) { return &px[(static_cast<size_t>(y) * kAtlasPx + x) * 4]; };
    // Slot 1 (sheet 1, sub 1): cell origin (96, 0), icon at (112, 16). The border repeats the corner pixel.
    Check(at(96, 0)[0] == 1 && at(96, 0)[2] == 200 && at(96 + 95, 95)[0] == 1 && at(96 + 95, 95)[2] == 7,
          "FinishBorders repeats the edge pixels into the border");
    Check(at(kFirstCloneSlot % 8 * 96 + 1, kFirstCloneSlot / 8 * 96 + 1)[3] == 255 &&
              at((kFirstCloneSlot + 1) % 8 * 96 + 1, (kFirstCloneSlot + 1) / 8 * 96 + 1)[3] == 0,
          "an empty slot's border stays transparent");
    const auto grey = a.Greyed();
    const uint8_t* g = &grey[(static_cast<size_t>(16) * kAtlasPx + 16) * 4];
    Check(g[0] == g[1] && g[1] == g[2] && g[3] == 255 && grey.size() == px.size(), "Greyed: grey, alpha kept");
    float uv[4];
    SlotUv(9, uv);
    Check(uv[0] == 112.f / 768 && uv[1] == 112.f / 768 && uv[2] == 176.f / 768 && uv[3] == 176.f / 768, "SlotUv");
}

// The phone's weapon icons (src/rules/phone_icons.*): what each weapon shows, the PNGs and the replies.
void PhoneIcons() {
    namespace ph = melange::rules::phone;
    auto solid = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        std::vector<uint8_t> px(64 * 64 * 4);
        for (size_t i = 0; i < px.size(); i += 4) px[i] = r, px[i + 1] = g, px[i + 2] = b, px[i + 3] = a;
        return px;
    };
    auto art = [&](uint8_t r, uint8_t g) {
        ph::Art a;
        Check(ph::Encode(solid(r, g, 0, 255), &a), "Encode");
        return a;
    };
    const ph::Art one = art(1, 0);
    Check(one.png.size() > 24 && one.png.compare(1, 3, "PNG") == 0 && one.png[19] == 64 && one.png[23] == 64 &&
              one.hash.size() == ph::kHashChars && one.hash == art(1, 0).hash && one.hash != art(2, 0).hash,
          "a 64x64 PNG named by its content");
    ph::Art none;
    Check(!ph::Encode(std::vector<uint8_t>(12), &none), "Encode refuses another size");

    auto under = solid(0, 0, 200, 255);
    ph::Blend(&under, solid(200, 0, 0, 128));
    Check(under[0] == 100 && under[2] == 100 && under[3] == 255, "Blend is source-over and stays opaque");

    const auto rows = BuildWeaponRows({});
    ph::ArtSet set;
    const Weapon* baz = WeaponByContainer("kWeaponBazooka");
    const Weapon* bat = WeaponByContainer("kWeaponBaseballBat");
    set.slots[IconSlot(VanillaIconCode(baz->cell))] = art(10, 0);
    set.slots[IconSlot(VanillaIconCode(bat->cell))] = art(11, 0);
    set.reskins["kWeaponBazooka"] = art(20, 0);
    set.clones["kWeaponAcidSpitter"] = art(30, 0);
    auto item = [](const std::vector<ph::Item>& items, const char* id) -> const ph::Item* {
        for (const auto& i : items)
            if (i.id == id) return &i;
        return nullptr;
    };
    const auto off = ph::List(rows, set, {});
    Check(off.size() == 58 && item(off, "kWeaponBazooka")->hash == set.slots[IconSlot(VanillaIconCode(baz->cell))].hash &&
              item(off, "kWeaponBazooka")->name == "Bazooka",
          "nothing live: the game's own pictures and names, whatever the mods declare");
    ph::LiveState live;
    live.renames["kWeaponBazooka"] = "Ripper";
    live.reskins = {"kWeaponBazooka", "kWeaponBaseballBat"};   // the bat's replacement did not decode
    live.clones = {{"kWeaponAcidSpitter", "Acid Spitter", "kWeaponBazooka", true},
                   {"kWeaponNoIcon", "", "kWeaponBazooka", false}};
    const auto on = ph::List(rows, set, live);
    Check(on.size() == 60 && item(on, "kWeaponBazooka")->name == "Ripper" && item(on, "kWeaponBazooka")->hash == set.reskins["kWeaponBazooka"].hash,
          "a live reskin and rename are what the panel shows");
    Check(item(on, "kWeaponBaseballBat")->hash == set.slots[IconSlot(VanillaIconCode(bat->cell))].hash,
          "a replacement with no picture leaves the game's own");
    Check(item(on, "kWeaponAcidSpitter")->name == "Acid Spitter" && item(on, "kWeaponAcidSpitter")->hash == set.clones["kWeaponAcidSpitter"].hash,
          "a clone has its own title and picture");
    Check(item(on, "kWeaponNoIcon")->name == "Ripper" && item(on, "kWeaponNoIcon")->hash == set.reskins["kWeaponBazooka"].hash,
          "a clone without them shows its base's, as armed");
    Check(item(on, "kWeaponGrenade")->hash.empty(), "no picture: no hash");

    std::vector<std::string> want;
    melange::json::Value v;
    melange::json::Error e;
    auto parse = [&](const std::string& text) { return melange::json::Parse(text, &v, &e) && ph::ParseWant(v, &want); };
    Check(parse("[\"" + one.hash + "\"]") && want.size() == 1, "ParseWant takes a hash");
    Check(!parse("[\"../x\"]") && !parse("[1]") && !parse("{}") && !parse("[\"" + std::string(32, 'G') + "\"]"), "ParseWant refuses anything else");
    std::string many = "[";
    for (int i = 0; i < 17; ++i) many += (i ? "," : "") + std::string("\"") + one.hash + "\"";
    Check(!parse(many + "]"), "ParseWant: at most 16");
    Check(ph::Base64("") == "" && ph::Base64("f") == "Zg==" && ph::Base64("fo") == "Zm8=" && ph::Base64("foobar") == "Zm9vYmFy", "Base64");
    const std::string icons = ph::IconsJson(true, set, {set.clones["kWeaponAcidSpitter"].hash, std::string(32, '0')});
    Check(melange::json::Parse(icons, &v, &e) && v.Get("icons")->items.size() == 1 &&
              v.Get("icons")->items[0].Get("png")->string == ph::Base64(set.clones["kWeaponAcidSpitter"].png),
          "IconsJson: the wanted pictures it has");
    const std::string list = ph::ListJson(false, on);
    Check(melange::json::Parse(list, &v, &e) && !v.Get("ready")->boolean && v.Get("weapons")->items.size() == 60, "ListJson");
}

std::vector<uint8_t> ReadAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void GameAtlas(const fs::path& game, const std::string& png) {
    const fs::path bundle = game / "Data" / "Bundles" / "Bundl09.xom";
    if (game.empty() || !fs::exists(bundle)) {
        ++g_skip;
        std::printf("skip - the game's panel sheets (no --game)\n");
        return;
    }
    const auto bytes = ReadAll(bundle);
    melange::xom::Document doc;
    melange::xom::ParseOptions opt;
    opt.onlyTypes = {"XImage"};
    std::string err;
    Check(melange::xom::parse(bytes.data(), bytes.size(), doc, &err, opt), "parse Bundl09.xom (XImage only): " + err);
    IconAtlas a;
    int found = 0;
    for (const auto& o : doc.objects) {
        const auto* n = o.field("Name");
        if (o.type != "XImage" || !n) continue;
        for (int s = 1; s <= 3; ++s) {
            if (n->str != "Weapon Panel Icons" + std::to_string(s) + ".tga") continue;
            melange::xom::image::Pixels px;
            if (melange::xom::image::ExtractMip(o, 0, px, &err) && a.PutSheet(s, px.data.data(), px.data.size())) ++found;
        }
    }
    Check(found == 3, "the three Weapon Panel Icons sheets go into the atlas");
    // The empty tile is the panel's plain background (a bevelled frame): its middle is nearly one colour.
    const auto empty = a.Icon((kEmptyTileSheet - 1) * 16 + kEmptyTileSub);
    int lo = 255, hi = 0;
    for (int y = 16; y < 48; ++y)
        for (int x = 16; x < 48; ++x) {
            const uint8_t* p = &empty[(static_cast<size_t>(y) * kIconPx + x) * 4];
            lo = std::min<int>(lo, p[2]), hi = std::max<int>(hi, p[2]);
        }
    Check(found == 3 && hi - lo < 90, "sheet 3's sub-icon 15 is an empty tile (blue spread " + std::to_string(hi - lo) + ")");
    a.Copy((kEmptyTileSheet - 1) * 16 + kEmptyTileSub, kFirstCloneSlot);
    a.FinishBorders();
    if (!png.empty())
        Check(stbi_write_png(png.c_str(), kAtlasPx, kAtlasPx, 4, a.Pixels().data(), kAtlasPx * 4) != 0, "wrote " + png);
}
}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    fs::path game;
    std::string png;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!std::strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i];
    }
    Tables();
    InitialsTests();
    Rows();
    Atlas();
    PhoneIcons();
    GameAtlas(game, png);
    std::printf("\n%d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    return g_fail == 0 ? 0 : 1;
}
