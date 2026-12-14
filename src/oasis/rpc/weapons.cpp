// weapons.icons: every weapon's panel name and panel picture as this machine's panel shows them now, for the phone
// companion (docs/oasis.md "Weapon icons"). The pictures come from the player's own game (Data\Bundles\Bundl09.xom) and
// installed mods, at run time; none of them is part of Melange. `{}` lists, `{"want":[hash,…]}` hands out PNGs.
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "assets/icons.h"
#include "core/game.h"
#include "core/log.h"
#include "melange/oasis.h"
#include "mods/thumper_internal.h"
#include "oasis/providers.h"
#include "oasis/rpc/params.h"
#include "rules/phone_icons.h"
#include "rules/weapons_game.h"
#include "weapons/engine.h"
#include "weapons/manifest.h"
#include "weapons/registry.h"
#include "weapons/registry_core.h"

namespace melange::oasis::providers {
namespace {
namespace rl = melange::rules;
namespace ph = melange::rules::phone;
namespace wm = melange::weapons::manifest;
using rpc::Fail;

struct Override {
    std::string key;                 // container or clone name
    std::wstring assetsDir;
    std::string rel;
    int slot;                        // drawn over this slot's picture
    bool clone;
};

struct Build {
    std::wstring bundle;
    std::vector<Override> overrides;
    std::atomic<bool> done{false};
    ph::ArtSet art;                  // the worker's until `done`
};

std::shared_ptr<Build> g_build;

std::wstring AssetsDir(const std::string& mod) {
    thumper::Entry e;
    if (!thumper::FindEntry(mod, &e)) return {};
    return e.dir + L"\\" + game::Widen(e.manifest.assetsRoot);
}

// All the file reading, PNG decoding and encoding, off the game's thread.
void Work(std::shared_ptr<Build> b) {
    rl::IconAtlas atlas;
    std::string why;
    if (!rl::wgame::LoadSheets(b->bundle, &atlas, &why)) {
        LOG_WARN("[oasis] weapons.icons: %s; names only", why.c_str());
        b->done = true;
        return;
    }
    for (int slot = 0; slot < rl::kSheetSlots; ++slot) {
        ph::Art a;
        if (atlas.Filled(slot) && ph::Encode(atlas.Icon(slot), &a)) b->art.slots[slot] = std::move(a);
    }
    for (const Override& o : b->overrides) {
        std::vector<uint8_t> over;
        std::string err;
        if (!assets::icons::DecodeIcon(o.assetsDir, o.rel, &over, &err)) {
            LOG_WARN("[oasis] weapons.icons: %s's icon '%s' not used: %s", o.key.c_str(), o.rel.c_str(), err.c_str());
            continue;
        }
        std::vector<uint8_t> px = atlas.Icon(o.slot);
        ph::Blend(&px, over);
        ph::Art a;
        if (ph::Encode(px, &a)) (o.clone ? b->art.clones : b->art.reskins)[o.key] = std::move(a);
    }
    b->done = true;
}

void Start() {
    auto b = std::make_shared<Build>();
    b->bundle = game::GameDir() + L"\\Data\\Bundles\\Bundl09.xom";
    for (const wm::IconDecl& i : wm::FrozenIcons()) {
        if (i.panelIcon.empty()) continue;
        const rl::Weapon* w = rl::WeaponByContainer(i.weapon);
        const int slot = w && w->cell >= 0 ? rl::IconSlot(rl::VanillaIconCode(w->cell)) : -1;
        if (slot >= 0) b->overrides.push_back({i.weapon, AssetsDir(i.mod), i.panelIcon, slot, false});
    }
    // A clone's icon goes over one of sheet 3's empty tiles in a match.
    constexpr int kEmpty = (rl::kEmptyTileSheet - 1) * 16 + rl::kEmptyTileSub;
    for (const wm::CloneDecl& c : wm::Frozen())
        if (!c.panelIcon.empty()) b->overrides.push_back({c.name, AssetsDir(c.mod), c.panelIcon, kEmpty, true});
    g_build = b;
    std::thread([b] { Work(b); }).detach();
}

// What the running match has made live: nothing outside one, or where the gate kept a mod's rules off.
ph::LiveState Live() {
    ph::LiveState s;
    const weapons::core::Registry& reg = weapons::registry::Core();
    for (int i = 0; reg.TextLive() && i < reg.TextCount(); ++i)
        if (const auto* r = reg.TextAt(i); r->id >= 0 && r->text && !r->decl.name.empty()) s.renames[r->decl.weapon] = r->decl.name;
    for (int i = 0; reg.IconsLive() && i < reg.IconCount(); ++i)
        if (const auto* r = reg.IconAt(i); r->panel) s.reskins.insert(r->decl.weapon);
    for (int k = 0; reg.Live() && k < reg.Count(); ++k) {
        const auto* c = reg.At(k);
        s.clones.push_back({c->decl.name, c->decl.text.name, c->decl.base, c->info.iconCode != 0});
    }
    return s;
}

void Icons(const Call& c, Result& r, void*) {
    json::Value p;
    if (!rpc::ParseParams(c, &p, r)) return;
    std::vector<std::string> want;
    const json::Value* w = p.Get("want");
    if (w && !ph::ParseWant(*w, &want)) {
        Fail(r, rpc::kBadParams, "want: at most 16 icon hashes");
        return;
    }
    // Not before the mods' declarations are final.
    if (!g_build && wm::IsFrozen() && wm::IsTextFrozen() && wm::IsIconsFrozen()) Start();
    const bool ready = g_build && g_build->done;
    static const ph::ArtSet kNone;
    const ph::ArtSet& art = ready ? g_build->art : kNone;
    r.json = w ? ph::IconsJson(ready, art, want) : ph::ListJson(ready, ph::List(rl::wgame::Rows({}), art, Live()));
}
}  // namespace

void InstallWeaponIcons() { AddMethod("weapons.icons", &Icons, nullptr, kRpcGameOnly); }
}  // namespace melange::oasis::providers
