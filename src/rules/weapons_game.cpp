// The weapon catalog and the panel icon atlas in the game (Melange 0.18): see weapons_game.h.
#include "rules/weapons_game.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>

#include "assets/icons.h"
#include "core/game.h"
#include "core/log.h"
#include "melange/draw.h"
#include "melange/jlog.h"
#include "mods/thumper_internal.h"
#include "rules/registry.h"
#include "weapons/engine.h"
#include "weapons/manifest.h"
#include "xom/image.h"
#include "xom/xom.h"

namespace melange::rules::wgame {
namespace {
namespace wm = melange::weapons::manifest;

// ---------------------------------------------------------------- inputs from the frozen declarations

std::wstring AssetsDir(const std::string& mod) {
    thumper::Entry e;
    if (!thumper::FindEntry(mod, &e)) return {};
    return e.dir + L"\\" + game::Widen(e.manifest.assetsRoot);
}

RowInputs Inputs() {
    RowInputs in;
    in.text = [](const std::string& key, std::string* out) { return weapons::engine::TextOf(key.c_str(), out); };
    for (const wm::TextDecl& t : wm::FrozenText()) in.renames.push_back({t.mod, t.weapon, t.name, t.help});
    for (const wm::CloneDecl& c : wm::Frozen())
        in.clones.push_back({c.mod, c.name, c.base, c.cell, c.replaces, c.text.name, c.text.help, c.panelIcon});
    for (const wm::IconDecl& i : wm::FrozenIcons()) in.icons.push_back({i.mod, i.weapon, i.panelIcon});
    return in;
}

bool Frozen() { return wm::IsFrozen() && wm::IsTextFrozen() && wm::IsIconsFrozen(); }

std::vector<WeaponRow> g_rows;   // the cached rows without a style's values
bool g_rowsCached = false;
std::chrono::steady_clock::time_point g_rowsTried{};

const std::vector<WeaponRow>& CachedRows() {
    if (g_rowsCached) return g_rows;
    // Not final yet (the string table not loaded): rebuild at most every 250 ms, not on every icon drawn.
    const auto now = std::chrono::steady_clock::now();
    if (!g_rows.empty() && now - g_rowsTried < std::chrono::milliseconds(250)) return g_rows;
    g_rowsTried = now;
    RowInputs in = Inputs();
    g_rows = BuildWeaponRows(in);
    size_t named = 0;
    for (const WeaponRow& r : g_rows) named += !r.vanillaName.empty();
    // Keep them only once the declarations are final and the string table answered (it always knows the Bazooka).
    if (Frozen() && named > 0) {
        g_rowsCached = true;
        size_t renamed = 0, clones = 0;
        for (const WeaponRow& r : g_rows) renamed += !r.renamedBy.empty(), clones += r.clones.size();
        LOG_INFO("[rules] weapon catalog: %u rows, %u with game text, %u renamed, %u clone(s)", static_cast<unsigned>(g_rows.size()),
                 static_cast<unsigned>(named), static_cast<unsigned>(renamed), static_cast<unsigned>(clones));
    }
    return g_rows;
}

// ---------------------------------------------------------------- the atlas worker

struct IconJob {
    int slot;                 // the atlas slot it goes into
    int copyFrom = -1;        // a clone: start from this slot (the empty tile)
    std::wstring assetsDir;
    std::string mod, rel, what;
};

struct Build {
    std::wstring bundle;
    std::vector<IconJob> jobs;
    // results
    std::atomic<int> state{0};   // 0 running, 1 done, 2 failed
    std::string why;
    std::vector<uint8_t> px, grey;
    std::vector<int> okSlots;    // clone slots whose icon decoded
    double ms = 0;
    int replaced = 0, failedIcons = 0;
};

std::shared_ptr<Build> g_build;
AtlasState g_state = AtlasState::Loading;
bool g_started = false;
unsigned g_tex = 0, g_texOff = 0;
std::string g_why;
std::vector<int> g_cloneSlotOk;   // per frozen clone k: its slot, or -1 (shows its base's icon)

bool ReadAll(const std::wstring& path, std::vector<uint8_t>* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    if (n <= 0 || n > (256 << 20)) return false;
    f.seekg(0);
    out->resize(static_cast<size_t>(n));
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out->data()), n));
}

void Work(std::shared_ptr<Build> b) {
    const auto t0 = std::chrono::steady_clock::now();
    auto fail = [&](std::string reason) {
        b->why = std::move(reason);
        b->state = 2;
    };
    IconAtlas atlas;
    std::string why;
    if (!LoadSheets(b->bundle, &atlas, &why)) return fail(why);
    for (const IconJob& j : b->jobs) {
        std::vector<uint8_t> icon;
        std::string err;
        if (!assets::icons::DecodeIcon(j.assetsDir, j.rel, &icon, &err)) {
            ++b->failedIcons;
            LOG_WARN("[rules] weapon icons: %s's %s icon '%s' not used: %s", j.mod.c_str(), j.what.c_str(), j.rel.c_str(), err.c_str());
            continue;
        }
        if (j.copyFrom >= 0) atlas.Copy(j.copyFrom, j.slot);
        atlas.Blend(j.slot, icon.data());
        if (j.copyFrom >= 0) b->okSlots.push_back(j.slot);
        else ++b->replaced;
    }
    atlas.FinishBorders();
    b->grey = atlas.Greyed();
    b->px = atlas.Pixels();
    b->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    b->state = 1;
}

void Start() {
    g_started = true;
    auto b = std::make_shared<Build>();
    b->bundle = game::GameDir() + L"\\Data\\Bundles\\Bundl09.xom";
    // Replacements go over the vanilla sub-icon of the weapon's own panel cell, as the panel writes them in a match.
    for (const wm::IconDecl& i : wm::FrozenIcons()) {
        if (i.panelIcon.empty()) continue;
        const Weapon* w = WeaponByContainer(i.weapon);
        const int slot = w && w->cell >= 0 ? IconSlot(VanillaIconCode(w->cell)) : -1;
        if (slot < 0) continue;
        b->jobs.push_back({slot, -1, AssetsDir(i.mod), i.mod, i.panelIcon, i.weapon});
    }
    // Clones: each gets its own tile, the empty one of sheet 3 with its icon on top, as Reserve does in a match.
    const auto& clones = wm::Frozen();
    g_cloneSlotOk.assign(clones.size(), -1);
    for (size_t k = 0; k < clones.size() && k < static_cast<size_t>(kMaxCloneSlots); ++k) {
        if (clones[k].panelIcon.empty()) continue;
        const int slot = kFirstCloneSlot + static_cast<int>(k);
        b->jobs.push_back({slot, (kEmptyTileSheet - 1) * 16 + kEmptyTileSub, AssetsDir(clones[k].mod), clones[k].mod,
                           clones[k].panelIcon, clones[k].name});
    }
    g_build = b;
    std::thread([b] { Work(b); }).detach();
}

const wm::CloneDecl* FindCloneDecl(std::string_view name, size_t* k) {
    const auto& clones = wm::Frozen();
    for (size_t i = 0; i < clones.size(); ++i) {
        const std::string& n = clones[i].name;
        if (n == name || (n.rfind("kWeapon", 0) == 0 && n.compare(7, std::string::npos, name) == 0) ||
            (n.rfind("kUtility", 0) == 0 && n.compare(8, std::string::npos, name) == 0)) {
            if (k) *k = i;
            return &clones[i];
        }
    }
    return nullptr;
}
}  // namespace

bool LoadSheets(const std::wstring& bundle, IconAtlas* out, std::string* why) {
    auto fail = [&](std::string reason) {
        *why = std::move(reason);
        return false;
    };
    std::vector<uint8_t> bytes;
    if (!ReadAll(bundle, &bytes)) return fail("Data\\Bundles\\Bundl09.xom could not be read");
    xom::Document doc;
    xom::ParseOptions opt;
    opt.onlyTypes = {"XImage"};
    std::string err;
    if (!xom::parse(bytes.data(), bytes.size(), doc, &err, opt)) return fail("Bundl09.xom: " + err);
    bytes.clear();
    bytes.shrink_to_fit();
    int found = 0;
    for (const xom::Object& o : doc.objects) {
        if (o.type != "XImage") continue;
        const xom::Value* name = o.field("Name");
        if (!name) continue;
        for (int sheet = 1; sheet <= 3; ++sheet) {
            if (name->str != "Weapon Panel Icons" + std::to_string(sheet) + ".tga") continue;
            xom::image::Pixels px;
            if (!xom::image::ExtractMip(o, 0, px, &err)) return fail(name->str + ": " + err);
            if (px.channels != 3 || !out->PutSheet(sheet, px.data.data(), px.data.size()))
                return fail(name->str + " is " + std::to_string(px.width) + "x" + std::to_string(px.height) + "x" +
                            std::to_string(px.channels) + ", not the 256x256 RGB sheet");
            ++found;
        }
    }
    if (found != 3) return fail("Bundl09.xom holds " + std::to_string(found) + " of the 3 Weapon Panel Icons sheets");
    return true;
}

std::vector<WeaponRow> Rows(std::string_view styleKey) {
    std::vector<WeaponRow> rows = CachedRows();
    std::shared_ptr<const Registry> reg = Current();
    const Style* st = reg && !styleKey.empty() ? reg->FindStyle(styleKey) : nullptr;
    if (st)
        for (WeaponRow& r : rows) {
            auto it = st->weapons.find(r.w->key);
            if (it == st->weapons.end()) continue;
            r.hasBase = true;
            r.base = it->second;
        }
    return rows;
}

AtlasState Atlas(unsigned* tex, unsigned* texOff, std::string* why) {
    if (!g_started) Start();
    if (g_state == AtlasState::Loading && g_build && g_build->state != 0) {
        std::shared_ptr<Build> b = std::move(g_build);
        if (b->state == 2) {
            g_state = AtlasState::Failed;
            g_why = b->why;
            LOG_ERROR("[rules] weapon icons: %s; wum.draw.weaponIcon draws initials", b->why.c_str());
            jlog::Rec("rules", jlog::Level::Error, "weapon_icons").Str("why", b->why);
        } else {
            g_tex = draw::CreateTexture(b->px.data(), kAtlasPx, kAtlasPx);
            g_texOff = draw::CreateTexture(b->grey.data(), kAtlasPx, kAtlasPx);
            if (!g_tex || !g_texOff) {
                g_state = AtlasState::Failed;
                g_why = "the GPU driver refused the icon texture";
                LOG_ERROR("[rules] weapon icons: %s", g_why.c_str());
            } else {
                g_state = AtlasState::Ready;
                for (int slot : b->okSlots) g_cloneSlotOk[static_cast<size_t>(slot - kFirstCloneSlot)] = slot;
                LOG_INFO("[rules] weapon icons: 3 panel sheets, %d replaced by mods, %u clone icon(s), %d not used, built in %.0f ms",
                         b->replaced, static_cast<unsigned>(b->okSlots.size()), b->failedIcons, b->ms);
                jlog::Rec("rules", jlog::Level::Info, "weapon_icons")
                    .Int("replaced", b->replaced).Uint("clones", b->okSlots.size()).Int("failed", b->failedIcons).Float("ms", b->ms);
            }
        }
    }
    if (tex) *tex = g_tex;
    if (texOff) *texOff = g_texOff;
    if (why) *why = g_state == AtlasState::Loading ? "loading" : g_why;
    return g_state;
}

int SlotFor(std::string_view name, std::string* label, std::string* why) {
    const std::vector<WeaponRow>& rows = CachedRows();
    auto rowOf = [&](const Weapon* w) -> const WeaponRow* {
        for (const WeaponRow& r : rows)
            if (r.w == w) return &r;
        return nullptr;
    };
    size_t k = 0;
    if (const wm::CloneDecl* c = FindCloneDecl(name, &k)) {
        const Weapon* base = WeaponByContainer(c->base);
        const WeaponRow* br = rowOf(base);
        if (label) *label = !c->text.name.empty() ? c->text.name : br ? br->name : c->name;
        if (k < g_cloneSlotOk.size() && g_cloneSlotOk[k] >= 0) return g_cloneSlotOk[k];
        const int slot = base && base->cell >= 0 ? IconSlot(VanillaIconCode(base->cell)) : -1;
        if (slot < 0 && why) *why = "no icon";
        return slot;
    }
    const Weapon* w = FindWeapon(name);
    if (!w) w = WeaponByContainer(name);
    if (!w) {
        if (label) *label = std::string(name);
        if (why) *why = "unknown weapon";
        return -1;
    }
    const WeaponRow* r = rowOf(w);
    if (label) *label = r ? r->name : w->key;
    const int slot = w->cell >= 0 ? IconSlot(VanillaIconCode(w->cell)) : -1;
    if (slot < 0 && why) *why = "no panel icon";
    return slot;
}

}  // namespace melange::rules::wgame
