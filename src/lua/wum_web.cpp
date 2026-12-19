// wum.web: channels and methods a client mod exposes to Oasis (mod.<id>.<x>), and a sandboxed web panel.
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "ai/ai.h"
#include "lua/phone_tap.h"
#include "lua/sandbox_core.h"
#include "mcp/registry.h"
#include "melange/oasis.h"
#include "oasis/phone_client.h"
#include "oasis/webpanels.h"

namespace melange::sandbox {
namespace {
namespace oasis = melange::oasis;

ModRec* NeedMod(lua_State* L) {
    ModRec* m = Current();
    if (!m) luaL_error(L, "this function needs a mod context (not available in the console environment)");
    return m;
}

// ---------------------------------------------------------------- wum.web.channel
int ChannelPublish(lua_State* L) {
    const auto ch = static_cast<oasis::ChannelId>(lua_tointeger(L, lua_upvalueindex(1)));
    luaL_checktype(L, 2, LUA_TTABLE);
    if (!oasis::HasSubscribers(ch)) return 0;
    json::Value v;
    std::string err;
    if (!ToJson(L, 2, &v, &err)) return luaL_error(L, "wum.web.channel:publish: %s", err.c_str());
    oasis::Publish(ch, WriteJson(v));
    return 0;
}

int ChannelSubscribers(lua_State* L) {
    const auto ch = static_cast<oasis::ChannelId>(lua_tointeger(L, lua_upvalueindex(1)));
    lua_pushinteger(L, static_cast<lua_Integer>(oasis::SubscriberCount(ch)));
    return 1;
}

int WebChannel(lua_State* L) {
    ModRec* m = NeedMod(L);
    Gen* g = CurrentGen();
    if (!g) return luaL_error(L, "wum.web.channel needs a mod context");
    const std::string name = luaL_checkstring(L, 1);
    const std::string full = "mod." + m->id + "." + name;
    const oasis::ChannelId ch = oasis::AddChannel(full.c_str());
    if (!ch) return luaL_error(L, "wum.web.channel: '%s' is invalid or already exists", full.c_str());
    g->cleanups.push_back([ch] { oasis::RemoveChannel(ch); });
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, static_cast<lua_Integer>(ch));
    lua_pushcclosure(L, &ChannelPublish, 1);
    lua_setfield(L, -2, "publish");
    lua_pushinteger(L, static_cast<lua_Integer>(ch));
    lua_pushcclosure(L, &ChannelSubscribers, 1);
    lua_setfield(L, -2, "subscribers");
    return 1;
}

// ---------------------------------------------------------------- wum.web.method
struct MethodBox {
    uint32_t cbId = 0;
    bool phone = false;   // wum.web.phoneMethod: the phone helper's calls only
    bool ask = false;     // ... and the call is a tap that counts as the click of one wum.ai.ask
    std::string mod;
};

void MethodTramp(const oasis::Call& c, oasis::Result& r, void* user) {
    auto* box = static_cast<MethodBox*>(user);
    if (box->phone && !oasis::IsPhoneHelper(c.client)) {
        r.ok = false;
        r.code = -32000;
        r.message = "only the phone companion may call this";
        return;
    }
    if (box->ask && !ai::PhoneAllowed()) {
        r.ok = false;
        r.code = -32000;
        r.message = "turned off on this PC ([AI] Phone=0)";
        return;
    }
    Callback* cb = FindCallback(box->cbId);
    if (!CallbackLive(cb)) {
        r.ok = false;
        r.code = -32004;
        r.message = "mod method no longer available";
        return;
    }
    json::Value params;
    json::Error e;
    if (!json::Parse(c.paramsJson.empty() ? std::string_view("{}") : c.paramsJson, &params, &e)) {
        r.ok = false;
        r.code = -32602;
        r.message = "bad params";
        return;
    }
    json::Value result;
    bool got = false;
    std::string convErr;
    std::optional<phonetap::Grant> tap;
    if (box->ask) tap.emplace(box->mod);
    const bool ran = Invoke(
        cb, [&](lua_State* L) { PushJson(L, params); return 1; }, 1,
        [&](lua_State* L) { got = ToJson(L, -1, &result, &convErr); });
    tap.reset();
    if (!ran) {
        r.ok = false;
        r.code = -32004;
        r.message = "mod method faulted";
        return;
    }
    if (!got) {
        r.ok = false;
        r.code = -32602;
        r.message = "bad result: " + convErr;
        return;
    }
    r.json = WriteJson(result);
}

int AddWebMethod(lua_State* L, const char* fn, bool phone, bool ask) {
    ModRec* m = NeedMod(L);
    const std::string name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const std::string full = "mod." + m->id + "." + name;
    Callback* cb = NewCallback(L, 2, CbKind::WebMethod, name);
    const uint32_t cid = cb->id;
    auto handle = std::make_shared<int>(0);
    auto box = std::make_shared<MethodBox>();
    box->cbId = cid;
    box->phone = phone;
    box->ask = ask;
    box->mod = m->id;
    cb->attach = [full, handle, box] {
        *handle = oasis::AddMethod(full.c_str(), &MethodTramp, box.get(), box->phone ? oasis::kRpcMutating : oasis::kRpcNone);
        return *handle != 0;
    };
    cb->revoke = [handle] { oasis::RemoveMethod(*handle); };
    if (!Activate(cb)) return luaL_error(L, "wum.web.%s: '%s' is invalid or already exists", fn, full.c_str());
    lua_pushinteger(L, cid);
    return 1;
}

int WebMethod(lua_State* L) { return AddWebMethod(L, "method", false, false); }

// wum.web.phoneMethod(name, fn[, {ask = true}]): a method that changes something, for the paired phone only.
int WebPhoneMethod(lua_State* L) {
    bool ask = false;
    if (!lua_isnoneornil(L, 3)) {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "ask");
        ask = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }
    return AddWebMethod(L, "phoneMethod", true, ask);
}

// ---------------------------------------------------------------- wum.web.tool
// The handler of an MCP tool the mod declared in its tools.json (mcp/registry.h). Runs on the main thread under the mod's
// instruction budget, like a web method. fn(args, ctx): args is the checked arguments table, ctx = {client, caller, job}.
// Returns a table (structured result), a string (text), or nil, message / error(...) (an isError result).
void RunTool(uint32_t cbId, std::string_view argsJson, const mcp::registry::CallCtx& ctx, mcp::ToolResult& out) {
    auto fail = [&](std::string msg) {
        out = {};
        out.isError = true;
        out.text = std::move(msg);
    };
    Callback* cb = FindCallback(cbId);
    if (!CallbackLive(cb)) return fail("the tool's mod is no longer loaded (or its handler was disabled)");
    const std::string args(argsJson);
    std::string luaErr;
    bool done = false;
    const bool ran = Invoke(
        cb,
        [&](lua_State* L) {
            std::string e;
            if (!DecodeLuaJson(L, args, &e)) lua_newtable(L);
            lua_createtable(L, 0, 3);
            lua_pushstring(L, ctx.client.c_str());
            lua_setfield(L, -2, "client");
            lua_pushstring(L, ctx.caller.c_str());
            lua_setfield(L, -2, "caller");
            if (!ctx.job.empty()) {
                lua_pushstring(L, ctx.job.c_str());
                lua_setfield(L, -2, "job");
            }
            return 2;
        },
        2,
        [&](lua_State* L) {
            const int first = lua_absindex(L, -2), second = lua_absindex(L, -1);
            done = true;
            if (lua_isnil(L, first)) {
                if (lua_type(L, second) == LUA_TSTRING) fail(lua_tostring(L, second));
                else if (!lua_isnil(L, second)) fail("a tool returns nil, message: the message must be a string");
                else out.text = "ok";
                return;
            }
            if (lua_type(L, first) == LUA_TSTRING) {
                size_t n;
                const char* s = lua_tolstring(L, first, &n);
                out.text.assign(s, n);
                return;
            }
            std::string json, e;
            if (!EncodeLuaJson(L, first, &json, &e)) return fail("the tool's result cannot be sent as JSON: " + e);
            if (!json.empty() && json[0] == '{') out.structuredJson = json;
            out.text = std::move(json);
        },
        &luaErr);
    if (!ran) fail(!luaErr.empty() ? luaErr : "the mod's handler ran over its instruction or memory budget");
    else if (!done) fail("the tool produced no result");
}

int WebTool(lua_State* L) {
    ModRec* m = NeedMod(L);
    Gen* g = CurrentGen();
    if (!g) return luaL_error(L, "wum.web.tool needs a mod context");
    const std::string name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!g->mcp)
        return luaL_error(L, "wum.web.tool: this mod declares no MCP tools (spice.json needs \"mcp\": {\"tools\": \"<file>.json\"})");
    if (!g->mcp->error.empty()) return 0;  // a bad manifest turns the mod's tools off; the mod itself still runs
    if (!mcp::registry::Declares(*g->mcp, name)) {
        std::string list;
        for (const auto& d : g->mcp->tools) list += (list.empty() ? "" : ", ") + d.name;
        return luaL_error(L, "wum.web.tool: '%s' is not declared in %s (declared: %s)", name.c_str(), m->mcpTools.c_str(),
                          list.empty() ? "none" : list.c_str());
    }
    if (!g->mcpBound.insert(name).second) return luaL_error(L, "wum.web.tool: '%s' already has a handler", name.c_str());
    Callback* cb = NewCallback(L, 2, CbKind::McpTool, name);
    const uint32_t cid = cb->id;
    auto handle = std::make_shared<int>(0);
    const std::string modId = m->id;
    cb->attach = [modId, name, cid, handle] {
        *handle = mcp::registry::BindHandler(
            modId, name, [cid](std::string_view a, const mcp::registry::CallCtx& c, mcp::ToolResult& o) { RunTool(cid, a, c, o); });
        return *handle != 0;
    };
    cb->revoke = [handle] { mcp::registry::UnbindHandler(*handle); };
    if (!Activate(cb)) return luaL_error(L, "wum.web.tool: could not bind '%s'", name.c_str());
    lua_pushinteger(L, cid);
    return 1;
}

// ---------------------------------------------------------------- wum.web.panel
std::map<Gen*, int> g_panelOf;  // one panel per mod generation; erased by the cleanup below

int WebPanel(lua_State* L) {
    ModRec* m = NeedMod(L);
    Gen* g = CurrentGen();
    if (!g) return luaL_error(L, "wum.web.panel needs a mod context");
    luaL_checktype(L, 1, LUA_TTABLE);
    if (g_panelOf.count(g)) return luaL_error(L, "wum.web.panel: this mod already has a panel");
    lua_getfield(L, 1, "title");
    const std::string title = lua_isstring(L, -1) ? lua_tostring(L, -1) : m->name;
    lua_pop(L, 1);
    lua_getfield(L, 1, "entry");
    std::string entry = lua_isstring(L, -1) ? lua_tostring(L, -1) : "web/index.html";
    lua_pop(L, 1);
    if (!SafeRelPath(entry)) return luaL_error(L, "wum.web.panel: entry must be a relative path inside the mod folder");
    std::replace(entry.begin(), entry.end(), '/', '\\');
    const size_t slash = entry.find_last_of('\\');
    const std::wstring dir = slash == std::string::npos ? m->dir : m->dir + L"\\" + Widen(entry.substr(0, slash));
    const std::string file = slash == std::string::npos ? entry : entry.substr(slash + 1);
    const int handle = oasis::providers::AddPanel(m->id.c_str(), title.c_str(), dir.c_str(), file.c_str());
    if (!handle) return luaL_error(L, "wum.web.panel: could not register (id too long, or already registered)");
    g_panelOf[g] = handle;
    g->cleanups.push_back([g, handle] {
        oasis::providers::RemovePanel(handle);
        g_panelOf.erase(g);
    });
    return 0;
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kWeb[] = {{"channel", WebChannel}, {"method", WebMethod}, {"phoneMethod", WebPhoneMethod}, {"tool", WebTool}, {"panel", WebPanel}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kWeb);
    lua_setfield(L, wum, "web");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
