// wum.rules.weapons, wum.rules.cardTexture and wum.draw.weaponIcon (Melange 0.18): the weapon catalog with the names
// the game shows now, the panel icons, and the mode cards, for a lobby UI such as Landsraad. The rest of wum.rules
// (the draft, validation, the lobby) is added to the same table by its own file.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "lua/sandbox_core.h"
#include "melange/draw.h"
#include "mods/thumper_internal.h"
#include "rules/draft.h"
#include "rules/registry.h"
#include "rules/weapons_game.h"
#include "tools/json_read.h"

namespace melange::sandbox {
namespace {
namespace rl = melange::rules;

const char* KindName(rl::WeaponKind k) {
    switch (k) {
        case rl::WeaponKind::Weapon: return "weapon";
        case rl::WeaponKind::Utility: return "utility";
        default: return "mystery";
    }
}

void SetStr(lua_State* L, const char* k, const std::string& v) {
    lua_pushlstring(L, v.data(), v.size());
    lua_setfield(L, -2, k);
}

// The mode whose style gives `base`: the argument, else the draft's mode, else the built-in Standard style.
const rl::Mode* PickMode(const rl::Registry& reg, lua_State* L, std::string* modeId) {
    if (!lua_isnoneornil(L, 1)) {
        *modeId = luaL_checkstring(L, 1);
        const rl::Mode* m = reg.FindMode(*modeId);
        if (!m) luaL_argerror(L, 1, "unknown mode id (wum.rules.registry lists them)");
        return m;
    }
    const rl::DraftFile d = rl::Draft();
    json::Value doc;
    json::Error err;
    if (!d.doc.empty() && json::Parse(d.doc, &doc, &err))
        if (const json::Value* m = doc.Get("mode"); m && m->IsString())
            if (const rl::Mode* mode = reg.FindMode(m->string)) {
                *modeId = mode->id;
                return mode;
            }
    for (const rl::Mode& m : reg.modes)
        if (m.kind == rl::Mode::Vanilla && m.scheme.size() >= 9 && m.scheme.compare(m.scheme.size() - 9, 9, ".Standard") == 0) {
            *modeId = m.id;
            return &m;
        }
    return nullptr;
}

// wum.rules.weapons([modeId]) -> rows, modeId
int Weapons(lua_State* L) {
    std::shared_ptr<const rl::Registry> reg = rl::Current();
    std::string modeId;
    const rl::Mode* mode = reg ? PickMode(*reg, L, &modeId) : nullptr;
    const std::vector<rl::WeaponRow> rows = rl::wgame::Rows(mode ? std::string_view(mode->scheme) : std::string_view());
    lua_createtable(L, static_cast<int>(rows.size()), 0);
    int i = 0;
    for (const rl::WeaponRow& r : rows) {
        lua_createtable(L, 0, 20);
        SetStr(L, "key", r.w->key);
        lua_pushinteger(L, r.w->id);
        lua_setfield(L, -2, "id");
        SetStr(L, "kind", KindName(r.w->kind));
        if (r.w->cell >= 0) {
            lua_pushinteger(L, r.w->cell);
            lua_setfield(L, -2, "cell");
        }
        SetStr(L, "container", r.container);
        SetStr(L, "name", r.name);
        SetStr(L, "vanillaName", r.vanillaName.empty() ? std::string(r.w->key) : r.vanillaName);
        SetStr(L, "help", r.help);
        if (!r.renamedBy.empty()) SetStr(L, "renamedBy", r.renamedBy);
        if (!r.iconBy.empty()) SetStr(L, "iconBy", r.iconBy);
        if (!r.takenBy.empty()) SetStr(L, "takenBy", r.takenBy);
        lua_pushboolean(L, r.iconCode != 0);
        lua_setfield(L, -2, "hasIcon");
        lua_createtable(L, rl::kTagCount, 0);
        int t = 0;
        for (int b = 0; b < rl::kTagCount; ++b)
            if (r.w->tags & (1u << b)) {
                lua_pushstring(L, rl::TagName(static_cast<rl::Tag>(1u << b)));
                lua_rawseti(L, -2, ++t);
            }
        lua_setfield(L, -2, "tags");
        lua_createtable(L, static_cast<int>(r.clones.size()), 0);
        int c = 0;
        for (const rl::CloneRow& cr : r.clones) {
            lua_createtable(L, 0, 5);
            SetStr(L, "name", cr.name);
            SetStr(L, "title", cr.title);
            SetStr(L, "mod", cr.mod);
            if (cr.cell >= 0) {
                lua_pushinteger(L, cr.cell);
                lua_setfield(L, -2, "cell");
            }
            lua_pushboolean(L, cr.ownIcon);
            lua_setfield(L, -2, "ownIcon");
            lua_rawseti(L, -2, ++c);
        }
        lua_setfield(L, -2, "clones");
        if (r.hasBase) {
            lua_createtable(L, 0, 3);
            lua_pushinteger(L, r.base[0]);
            lua_setfield(L, -2, "ammo");
            lua_pushinteger(L, r.base[1]);
            lua_setfield(L, -2, "crate");
            lua_pushinteger(L, r.base[2]);
            lua_setfield(L, -2, "delay");
            lua_setfield(L, -2, "base");
        }
        lua_rawseti(L, -2, ++i);
    }
    if (mode) lua_pushlstring(L, modeId.data(), modeId.size());
    else lua_pushnil(L);
    return 2;
}

// wum.rules.cardTexture(modeId) -> texture id (this mod's), or nil, reason. Cached per mod generation.
std::map<Gen*, std::map<std::string, unsigned>> g_cards;

int CardTexture(lua_State* L) {
    ModRec* m = Current();
    Gen* g = CurrentGen();
    if (!m || !g) return luaL_error(L, "wum.rules.cardTexture needs a mod context");
    const std::string id = luaL_checkstring(L, 1);
    auto nilWhy = [&](const std::string& why) {
        lua_pushnil(L);
        lua_pushlstring(L, why.data(), why.size());
        return 2;
    };
    auto& mine = g_cards[g];
    if (auto it = mine.find(id); it != mine.end()) {
        lua_pushinteger(L, it->second);
        return 1;
    }
    std::shared_ptr<const rl::Registry> reg = rl::Current();
    if (!reg) return nilWhy("the rules registry is not built yet");
    const rl::Mode* mode = reg->FindMode(id);
    if (!mode) return nilWhy("unknown mode");
    if (mode->card.empty()) return nilWhy("the mode has no card");
    if (g->textures.size() >= 256) return nilWhy("too many textures loaded");
    thumper::Entry e;
    if (!thumper::FindEntry(mode->mod, &e)) return nilWhy("the mode's mod is not installed");
    if (!SafeRelPath(mode->card)) return nilWhy("the card is not a relative path inside its mod");
    std::wstring rel = Widen(mode->card);
    std::replace(rel.begin(), rel.end(), L'/', L'\\');
    const std::wstring path = e.dir + L"\\" + rel;
    unsigned char head[24] = {};
    {
        std::ifstream f(path, std::ios::binary);
        if (!f || !f.read(reinterpret_cast<char*>(head), sizeof head)) return nilWhy(mode->card + " was not found");
    }
    int w = 0, h = 0;
    if (!rl::PngSize(head, sizeof head, &w, &h)) return nilWhy(mode->card + " is not a PNG");
    if (w < 1 || h < 1 || w > 512 || h > 256)
        return nilWhy(mode->card + " is " + std::to_string(w) + "x" + std::to_string(h) + "; at most 512x256");
    const unsigned tex = draw::LoadTexture(path.c_str());
    if (!tex) return nilWhy("cannot load " + mode->card);
    g->textures.push_back(tex);
    mine[id] = tex;
    g->cleanups.push_back([tex, g] {
        draw::FreeTexture(tex);
        g_cards.erase(g);
    });
    lua_pushinteger(L, tex);
    return 1;
}

// wum.draw.weaponIcon(name, x0, y0, x1, y1[, {tint, state = "normal"|"off", fallback = true}]) -> true, or false, reason
int WeaponIcon(lua_State* L) {
    const std::string name = luaL_checkstring(L, 1);
    float r[4];
    for (int i = 0; i < 4; ++i) {
        const lua_Number v = luaL_checknumber(L, 2 + i);
        if (!std::isfinite(v)) luaL_argerror(L, 2 + i, "finite number expected");
        r[i] = static_cast<float>(v);
    }
    draw::Rgba tint = 0xffffffff;
    bool off = false, fallback = true;
    if (!lua_isnoneornil(L, 6)) {
        luaL_checktype(L, 6, LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L, 6)) {
            lua_pop(L, 1);
            const char* k = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
            if (strcmp(k, "tint") && strcmp(k, "state") && strcmp(k, "fallback")) luaL_argerror(L, 6, "options are tint, state and fallback");
        }
        lua_getfield(L, 6, "tint");
        tint = LuaColor(L, lua_gettop(L), 0xffffffff);
        lua_pop(L, 1);
        if (lua_getfield(L, 6, "state") != LUA_TNIL) {
            const char* s = lua_tostring(L, -1);
            if (!s || (strcmp(s, "normal") && strcmp(s, "off"))) luaL_argerror(L, 6, "state must be \"normal\" or \"off\"");
            off = strcmp(s, "off") == 0;
        }
        lua_pop(L, 1);
        if (lua_getfield(L, 6, "fallback") != LUA_TNIL) fallback = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }
    std::string label, why;
    const int slot = rl::wgame::SlotFor(name, &label, &why);
    if (slot >= 0) {
        unsigned tex = 0, texOff = 0;
        if (rl::wgame::Atlas(&tex, &texOff, &why) == rl::wgame::AtlasState::Ready) {
            float uv[4];
            rl::SlotUv(slot, uv);
            draw::HudImageUV(r[0], r[1], r[2], r[3], off ? texOff : tex, uv[0], uv[1], uv[2], uv[3], tint);
            lua_pushboolean(L, 1);
            return 1;
        }
    }
    if (fallback) {
        // The initials on a dark tile, in the tint's alpha.
        const float w = std::fabs(r[2] - r[0]), h = std::fabs(r[3] - r[1]);
        const uint32_t a = tint >> 24;
        draw::HudRect(r[0], r[1], r[2], r[3], (a * 0xb0 / 255) << 24 | 0x2a2418, true);
        draw::HudRect(r[0], r[1], r[2], r[3], (a * 0x90 / 255) << 24 | (off ? 0x606060 : 0x6fb4c8), false, 1.f);
        const std::string ini = rl::Initials(label);
        const float size = std::max(8.f, std::min(w, h) * 0.38f);
        draw::TextOptions o;
        o.align = draw::Align::Center;
        o.maxWidth = w;
        o.ellipsis = false;
        draw::HudTextEx((r[0] + r[2]) / 2, (r[1] + r[3]) / 2 - size * 0.55f, ini.c_str(),
                        off ? (a << 24 | 0x8c8c8c) : (a << 24 | 0xd8eef0), size, o);
    }
    lua_pushboolean(L, 0);
    lua_pushlstring(L, why.data(), why.size());
    return 2;
}

void Shared(lua_State* L, int wum) {
    // Get or create: the other wum.rules functions and wum.draw come from other registrars, in either order.
    static const luaL_Reg kRules[] = {{"weapons", Weapons}, {"cardTexture", CardTexture}, {nullptr, nullptr}};
    static const luaL_Reg kDraw[] = {{"weaponIcon", WeaponIcon}, {nullptr, nullptr}};
    for (auto [ns, fns] : {std::pair{"rules", kRules}, std::pair{"draw", kDraw}}) {
        if (lua_getfield(L, wum, ns) != LUA_TTABLE) {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setfield(L, wum, ns);
        }
        RegisterFunctions(L, -1, fns);
        lua_pop(L, 1);
    }
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
