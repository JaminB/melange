// wum.game.nav() -> {cell, nodes = {{x, y, z, flags}}, links = {{a, b, kind, cost}}} | nil, why[, progress]
#include "lua/wum_game_nav.h"

#include "game/nav/nav.h"
#include "lua/sandbox_core.h"

namespace melange::sandbox {
namespace {
constexpr size_t kRowsPerCall = 2000;   // the Lua copy is filled over several calls too
char g_cacheKey;                        // registry[&g_cacheKey][Gen*] = {the graph, its id, rows copied}

// No C++ objects with destructors in here or in GameNav: a Lua error (out of memory) jumps over the frame.
void PushRow(lua_State* L, const nav::Graph& g, size_t i) {
    lua_createtable(L, 4, 0);
    if (i < g.nodes.size()) {
        const nav::Node& n = g.nodes[i];
        const float p[3] = {n.p.x, n.p.y, n.p.z};
        for (int k = 0; k < 3; ++k) {
            lua_pushnumber(L, p[k]);
            lua_rawseti(L, -2, k + 1);
        }
        lua_pushinteger(L, n.flags);
        lua_rawseti(L, -2, 4);
        return;
    }
    static const char* const kKinds[] = {"walk", "drop", "jump", "backflip"};
    const nav::Link& l = g.links[i - g.nodes.size()];
    lua_pushinteger(L, static_cast<lua_Integer>(l.a) + 1);
    lua_rawseti(L, -2, 1);
    lua_pushinteger(L, static_cast<lua_Integer>(l.b) + 1);
    lua_rawseti(L, -2, 2);
    lua_pushstring(L, kKinds[static_cast<int>(l.kind)]);
    lua_rawseti(L, -2, 3);
    lua_pushnumber(L, l.cost);
    lua_rawseti(L, -2, 4);
}

// Drops a mod's copy when its generation ends: the Gen* may be used again.
void Forget(const Gen* gen) {
    lua_State* L = sandbox::L();
    if (!L) return;
    if (lua_rawgetp(L, LUA_REGISTRYINDEX, &g_cacheKey) == LUA_TTABLE) {
        lua_pushnil(L);
        lua_rawsetp(L, -2, gen);
    }
    lua_pop(L, 1);
}

void ForgetAtEnd(Gen* gen) {
    gen->cleanups.push_back([gen] { Forget(gen); });
}
}  // namespace

int GameNav(lua_State* L) {
    uint32_t id = 0;
    const char* why = nullptr;
    float progress = 0.f;
    const nav::Graph* g = nav::Get(&id, &why, &progress);
    lua_settop(L, 0);
    if (!g) {
        lua_pushnil(L);
        lua_pushstring(L, why);
        if (why[0] != 'b') return 2;
        lua_pushnumber(L, 0.9 * progress);
        return 3;
    }
    if (lua_rawgetp(L, LUA_REGISTRYINDEX, &g_cacheKey) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &g_cacheKey);
    }
    Gen* gen = CurrentGen();   // null in the console
    const bool first = lua_rawgetp(L, 1, gen) != LUA_TTABLE;   // 2: this mod's record
    bool fresh = first;
    if (!first) {
        lua_rawgeti(L, 2, 2);
        fresh = lua_tointeger(L, -1) != static_cast<lua_Integer>(id);
        lua_pop(L, 1);
    }
    if (fresh) {
        lua_settop(L, 1);
        lua_pushnil(L);
        lua_rawsetp(L, 1, gen);   // last match's copy goes first
        lua_createtable(L, 3, 0);
        lua_createtable(L, 0, 3);
        lua_pushnumber(L, g->cell);
        lua_setfield(L, -2, "cell");
        lua_createtable(L, static_cast<int>(g->nodes.size()), 0);
        lua_setfield(L, -2, "nodes");
        lua_createtable(L, static_cast<int>(g->links.size()), 0);
        lua_setfield(L, -2, "links");
        lua_rawseti(L, 2, 1);
        lua_pushinteger(L, id);
        lua_rawseti(L, 2, 2);
        lua_pushinteger(L, 0);
        lua_rawseti(L, 2, 3);
        lua_pushvalue(L, 2);
        lua_rawsetp(L, 1, gen);
        if (first && gen) ForgetAtEnd(gen);
    }
    lua_rawgeti(L, 2, 3);
    size_t done = static_cast<size_t>(lua_tointeger(L, -1));
    lua_pop(L, 1);
    const size_t nodes = g->nodes.size(), rows = nodes + g->links.size();
    lua_rawgeti(L, 2, 1);   // 3: the graph
    if (done == rows) return 1;
    lua_getfield(L, 3, "nodes");   // 4
    lua_getfield(L, 3, "links");   // 5
    const size_t end = rows - done > kRowsPerCall ? done + kRowsPerCall : rows;
    for (; done < end; ++done) {
        PushRow(L, *g, done);
        if (done < nodes) lua_rawseti(L, 4, static_cast<lua_Integer>(done) + 1);
        else lua_rawseti(L, 5, static_cast<lua_Integer>(done - nodes) + 1);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(done));
    lua_rawseti(L, 2, 3);
    if (done == rows) {
        lua_settop(L, 3);
        return 1;
    }
    lua_pushnil(L);
    lua_pushliteral(L, "building");
    lua_pushnumber(L, 0.9 + 0.1 * static_cast<double>(done) / static_cast<double>(rows));
    return 3;
}
}  // namespace melange::sandbox
