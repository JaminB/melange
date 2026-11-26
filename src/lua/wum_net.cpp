// wum.net (Melange 0.18.0): public data for client mods through the netfeed source registry. Presentation only, in
// the client Sandbox VM. This file is the Lua surface; the work is done by src/netfeed/* through host.h. A mod declares
// its sources in spice.json network.sources and the player consents per mod (netfeed/consent.cpp) before anything is
// fetched.
#include <string>

#include "lua/sandbox_core.h"
#include "netfeed/host.h"

namespace melange::sandbox {
namespace {
namespace host = melange::netfeed::host;

// available() -> true | false, reason. Never raises; the console (no mod) is "undeclared".
int LAvailable(lua_State* L) {
    ModRec* m = Current();
    std::string reason;
    if (host::Available(m ? m->id : std::string(), &reason)) {
        lua_pushboolean(L, true);
        return 1;
    }
    lua_pushboolean(L, false);
    lua_pushstring(L, reason.empty() ? "unavailable" : reason.c_str());
    return 2;
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kNet[] = {{"available", LAvailable}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kNet);
    lua_setfield(L, wum, "net");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
