// Offline self-test of the sim bridge (src/lua/sim/sim_*.cpp) against a stock Lua 5.0.1 built with float numbers,
// which stands in for the engine's match VM. This file also provides the lua50 functions the bridge uses, with the
// engine's behaviour where it matters: the Send*/GetData/SetData globals halt the "level script" (run state 2) on an
// unregistered name, a denied name or a bad data id, exactly the failures the bridge must pre-check.
extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <set>
#include <string>
#include <vector>

#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "lua/engine50.h"
#include "lua/sim/sim_land.h"
#include "lua/sim/sim_melee.h"
#include "lua/sim/bridge_internal.h"
#include "lua/sim/sim_core.h"
#include "lua/sim/sim_hash.h"
#include "lua/sim/sim_weapons.h"
#include "lua/sim/sim_worms.h"
#include "lua/sim/turnhold.h"
#include "lua/sim/endturn.h"
#include "teams/w32/w32.h"
#include "melange/sim.h"
#include "melange/wormsign.h"
#include "weapons/behaviour.h"
#include "wormsign/contrib.h"

namespace l5 = melange::lua50;
namespace core = melange::simcore;

namespace fake {
lua_State* L = nullptr;
int runState = 1;
bool allowAll = true;
uint32_t seed = 0x1234abcd;
std::map<std::string, uint16_t> registry;
uint16_t nextSlot = 10;
std::set<std::string> forwarded = {"GameLogic.Turn.Ended", "GameLogic.Turn.Started", "Weapon.Fired"};
struct Datum {
    int type;
    float num;
    std::string str;
};
std::map<std::string, Datum> data;
std::vector<std::string> sent;
std::vector<l5::LibReg> strlib, tablib;
std::vector<std::string> halts;
int schemeMode = 0;  // 1: GM.SchemeData is a table whose __index raises (a Name read that errors)

void Halt(const std::string& why) {
    runState = 2;
    halts.push_back(why);
}

void Reg(const char* n) { registry.emplace(n, static_cast<uint16_t>(0x8000 | nextSlot++)); }

std::string Underscored(std::string s) {
    std::replace(s.begin(), s.end(), '.', '_');
    return s;
}

// The engine's HandleMessage for a forwarded name: CallGlobal(name with _), then the bridge's post-hook.
void Deliver(const char* name) {
    const std::string g = Underscored(name);
    lua_pushstring(L, g.c_str());
    lua_gettable(L, LUA_GLOBALSINDEX);
    if (lua_isnil(L, -1))
        lua_pop(L, 1);
    else if (lua_pcall(L, 0, 0, 0))
        lua_pop(L, 1);
    core::Message(registry[name]);
}

int SendImpl(lua_State* S, int kind) {
    const int n = lua_gettop(S);
    if (n != (kind ? 2 : 1) || !lua_isstring(S, 1)) {
        Halt("bad args");
        return 0;
    }
    const std::string name = lua_tostring(S, 1);
    if (!registry.count(name)) {
        Halt(name + " : Message name not registered");
        return 0;
    }
    std::string param = kind ? lua_tostring(S, 2) : "";
    if (!allowAll && name == "GameLogic.PauseGame") {
        Halt(name + " : Message permission denied");
        return 0;
    }
    sent.push_back(name + (kind ? "|" + param : ""));
    if (forwarded.count(name)) Deliver(name.c_str());
    return 0;
}
int FSend(lua_State* S) { return SendImpl(S, 0); }
int FSendValue(lua_State* S) { return SendImpl(S, 1); }

// QueryContainer("GM.SchemeData") as the versus script uses it: a table of the scheme's fields.
int FQueryContainer(lua_State* S) {
    const std::string name = lua_tostring(S, 1) ? lua_tostring(S, 1) : "";
    if (name != "GM.SchemeData") {
        Halt("Unknown container in function 'QueryContainer'");
        return 0;
    }
    lua_newtable(S);
    if (schemeMode == 1) {
        lua_newtable(S);
        lua_pushstring(S, "__index");
        lua_pushcfunction(S, [](lua_State* T) -> int {
            lua_pushstring(T, "scheme field read failed");
            return lua_error(T);
        });
        lua_settable(S, -3);
        lua_setmetatable(S, -2);
        return 1;
    }
    lua_pushstring(S, "Name");
    lua_pushstring(S, "FE.Scheme.Test");
    lua_settable(S, -3);
    lua_pushstring(S, "TurnTime");
    lua_pushnumber(S, 45000);
    lua_settable(S, -3);
    return 1;
}

int FGetData(lua_State* S) {
    const std::string name = lua_tostring(S, 1) ? lua_tostring(S, 1) : "";
    auto it = data.find(name);
    if (it == data.end()) {
        Halt("Incorrect DataID in function 'GetData'");
        return 0;
    }
    if (!allowAll && name == "GameLogic.ArtilleryMode") {
        Halt(name + " : Data Access Denied");
        return 0;
    }
    if (it->second.type == 4)
        lua_pushstring(S, it->second.str.c_str());
    else
        lua_pushnumber(S, it->second.num);
    return 1;
}

int FSetData(lua_State* S) {
    const std::string name = lua_tostring(S, 1) ? lua_tostring(S, 1) : "";
    auto it = data.find(name);
    if (it == data.end()) {
        Halt("Incorrect DataID in function 'SetData'");
        return 0;
    }
    if (it->second.type == 4) {
        if (!lua_isstring(S, 2)) return Halt("Data is not a string"), 0;
        it->second.str = lua_tostring(S, 2);
    } else {
        if (!lua_isnumber(S, 2)) return Halt("Data is not a number"), 0;
        it->second.num = lua_tonumber(S, 2);
    }
    return 0;
}

void CollectLib(lua_State* S, const char* name, std::vector<l5::LibReg>& out) {
    lua_pushstring(S, name);
    lua_gettable(S, LUA_GLOBALSINDEX);
    lua_pushnil(S);
    while (lua_next(S, -2)) {
        if (lua_iscfunction(S, -1)) out.push_back({_strdup(lua_tostring(S, -2)), reinterpret_cast<l5::CFunction>(lua_tocfunction(S, -1))});
        lua_pop(S, 1);
    }
    lua_pop(S, 1);
    out.push_back({nullptr, nullptr});
}

const char kLevelScript[] = R"(
turnsSeen = 0
levelValue = { a = 1, b = "two" }
function GameLogic_Turn_Ended() turnsSeen = turnsSeen + 1 end
)";

lua_State* NewMatchVM() {
    lua_State* S = lua_open();
    luaopen_base(S);
    luaopen_math(S);
    lua_settop(S, 0);
    auto reg = [S](const char* n, lua_CFunction f) {
        lua_pushstring(S, n);
        lua_pushcclosure(S, f, 0);
        lua_settable(S, LUA_GLOBALSINDEX);
    };
    reg("SendMessage", &FSend);
    reg("SendIntMessage", &FSendValue);
    reg("SendFloatMessage", &FSendValue);
    reg("SendStringMessage", &FSendValue);
    reg("GetData", &FGetData);
    reg("SetData", &FSetData);
    reg("QueryContainer", &FQueryContainer);
    luaL_loadbuffer(S, kLevelScript, sizeof kLevelScript - 1, "=level");
    lua_pcall(S, 0, 0, 0);
    lua_settop(S, 0);
    return S;
}
}  // namespace fake

#define API(m, f) .m = reinterpret_cast<decltype(l5::Api::m)>(&f)
namespace melange::lua50 {
const Api& A() {
    static const Api api = {
        API(gettop, lua_gettop), API(settop, lua_settop), API(type, lua_type), API(isnumber, lua_isnumber),
        API(isstring, lua_isstring), API(tonumber, lua_tonumber), API(toboolean, lua_toboolean),
        API(tostring, lua_tostring), API(touserdata, lua_touserdata), API(pushnil, lua_pushnil),
        API(pushnumber, lua_pushnumber), API(pushstring, lua_pushstring), API(pushcclosure, lua_pushcclosure),
        API(pushboolean, lua_pushboolean), API(pushlightuserdata, lua_pushlightuserdata), API(gettable, lua_gettable),
        API(settable, lua_settable), API(rawget, lua_rawget), API(rawset, lua_rawset), API(rawgeti, lua_rawgeti),
        API(rawseti, lua_rawseti), API(newtable, lua_newtable), API(getmetatable, lua_getmetatable),
        API(setmetatable, lua_setmetatable), API(pcall, lua_pcall), API(error, lua_error), API(next, lua_next),
        API(sethook, lua_sethook), API(ref, luaL_ref), API(unref, luaL_unref), API(loadbuffer, luaL_loadbuffer),
        API(checkstack, lua_checkstack), API(strlen, lua_strlen), API(pushvalue, lua_pushvalue),
        API(insert, lua_insert), API(remove, lua_remove), API(replace, lua_replace), API(pushlstring, lua_pushlstring),
        API(setfenv, lua_setfenv), API(getfenv, lua_getfenv), API(gethook, lua_gethook),
        API(gethookmask, lua_gethookmask), API(getgccount, lua_getgccount),
    };
    return api;
}
bool Check() { return true; }
int EntryPoints() { return 0; }
uintptr_t ScriptService() { return fake::L ? 1 : 0; }
State* MatchState() { return fake::L; }
int RunState() { return fake::L ? fake::runState : 0; }
bool AllowAll() { return fake::allowAll; }
bool EngineWouldDenySend(const char* name, const char*) { return std::strcmp(name, "GameLogic.PauseGame") == 0; }
bool EngineWouldDenyData(const char* name) { return std::strcmp(name, "GameLogic.ArtilleryMode") == 0; }
uint16_t Lookup(const char* name) {
    auto it = fake::registry.find(name ? name : "");
    return it == fake::registry.end() ? 0xffff : it->second;
}
bool Register(const char* name) {
    fake::Reg(name);
    return true;
}
uint32_t RegistryCount() { return static_cast<uint32_t>(fake::registry.size()); }
uint32_t RegistryCapacity() { return 1300; }
uint32_t LogicSeed() { return fake::seed; }
uint32_t LogicRng() { return 0; }
bool Track() { return true; }
int OnContext(ContextFn, void*) { return 1; }
void RemoveOnContext(int) {}
uint32_t ContextSerial() { return 0; }
const LibReg* StringLib() { return fake::strlib.data(); }
const LibReg* TableLib() { return fake::tablib.data(); }
}  // namespace melange::lua50

namespace melange::simcore {
int DataType(const char* name) {
    auto it = fake::data.find(name ? name : "");
    return it == fake::data.end() ? -1 : it->second.type;
}
}  // namespace melange::simcore

namespace {
int g_pass = 0, g_fail = 0;
void Expect(bool ok, const std::string& what) {
    if (getenv("SIM_TRACE")) fprintf(stderr, "check: %s\n", what.c_str());
    ok ? ++g_pass : ++g_fail;
    if (!ok) printf("FAIL: %s\n", what.c_str());
}

std::vector<std::string> g_modLog, g_log;
void Sink(const char* id, int level, uint32_t tick, const char* text) {
    g_modLog.push_back(std::string(id) + "|" + std::to_string(level) + "|" + std::to_string(tick) + "|" + text);
}
void Tap(const char*, const char* msg) {
    g_log.push_back(msg);
    if (getenv("SIM_TRACE")) fprintf(stderr, "log: %s\n", msg);
}
bool Logged(const std::string& needle) {
    return std::any_of(g_log.begin(), g_log.end(), [&](const std::string& l) { return l.find(needle) != std::string::npos; });
}

std::string Scalar(lua_State* S, int i) {
    switch (lua_type(S, i)) {
    case LUA_TNUMBER:
    case LUA_TSTRING: return lua_tostring(S, i);
    case LUA_TBOOLEAN: return lua_toboolean(S, i) ? "true" : "false";
    case LUA_TNIL: return "nil";
    default: return lua_typename(S, lua_type(S, i));
    }
}

std::string Digest(lua_State* S, int t, int depth) {
    std::vector<std::string> v;
    lua_pushnil(S);
    while (lua_next(S, t < 0 && t > LUA_REGISTRYINDEX ? t - 1 : t)) {
        const int top = lua_gettop(S);
        lua_pushvalue(S, top - 1);
        std::string k = Scalar(S, top + 1) + "=";
        lua_pop(S, 1);
        if (lua_istable(S, top) && depth > 0)
            k += "{" + Digest(S, top, depth - 1) + "}";
        else
            k += lua_type(S, top) == LUA_TFUNCTION ? "function" : Scalar(S, top);
        v.push_back(k);
        lua_pop(S, 1);
    }
    std::sort(v.begin(), v.end());
    std::string out;
    for (auto& s : v) out += s + ";";
    return out;
}
std::string GlobalsDigest() { return Digest(fake::L, LUA_GLOBALSINDEX, 1); }

std::string Storage(const char* mod, const char* key) {
    lua_State* S = fake::L;
    if (!melange::simbridge::PushModEnv(mod)) return "<no env>";
    lua_pushstring(S, "wum");
    lua_gettable(S, -2);
    lua_pushstring(S, "sim");
    lua_gettable(S, -2);
    lua_pushstring(S, "storage");
    lua_gettable(S, -2);
    lua_pushstring(S, key);
    lua_gettable(S, -2);
    std::string r = lua_istable(S, -1) ? "{" + Digest(S, lua_gettop(S), 0) + "}" : Scalar(S, -1);
    lua_settop(S, 0);
    return r;
}

bool GlobalNil(const char* n) {
    lua_pushstring(fake::L, n);
    lua_rawget(fake::L, LUA_GLOBALSINDEX);
    const bool nil = lua_isnil(fake::L, -1);
    lua_pop(fake::L, 1);
    return nil;
}

int __cdecl ProbeFn(l5::State* S) {
    static char buf[64];
    const char* m = melange::simbridge::CurrentMod();
    snprintf(buf, sizeof buf, "%s:%s", melange::simbridge::InTopLevelChunk() ? "top" : "cb", m ? m : "-");
    l5::A().pushstring(S, buf);
    return 1;
}

const char kAlpha[] = R"(
local s = wum.sim.storage
s.order = {}
s.ticks = 0
s.turns = 0
s.draws = {}
wum.events.on("tick", function(t) s.ticks = s.ticks + 1 end)
wum.sim.after(3, function(t) table.insert(s.order, "after3@" .. t) end)
wum.sim.after(2, function(t) table.insert(s.order, "after2@" .. t) end)
wum.sim.every(50, function(t) table.insert(s.order, "every@" .. t) end)
wum.sim.after(2, function(t) table.insert(s.order, "after2b@" .. t) end)
local once = wum.sim.every(7, function(t) table.insert(s.order, "cancelled@" .. t) end)
wum.sim.cancel(once)
wum.events.on("GameLogic.Turn.Ended", function(name)
  s.turns = s.turns + 1
  local r = wum.sim.random(1, 100)
  table.insert(s.draws, r)
  wum.log.info("turn", s.turns, "draw", r, "d6", math.random(6), "f", wum.sim.randomFloat() < 1)
  local ok, why = wum.sim.sendInt("Melange.Test.Ping", s.turns)
  if not ok then wum.log.error("ping failed", why) end
end)
wum.events.on("Melange.Test.Ping", function(name, v) s.selfPing = v end)
wum.events.on("sim.test", function(name, a, b) s.dispatched = name .. ":" .. a .. ":" .. b end)
leak = 1
s.fmt = string.format("%d-%s", 7, "x") .. string.rep("ab", 2) .. table.getn({1, 2, 3})
s.absent = type(string.dump) .. type(loadstring) .. type(setfenv) .. type(SendMessage) .. type(io) .. type(coroutine) .. type(getfenv)
s.gIsEnv = tostring(_G.leak == 1 and rawget(_G, "leak") == 1)
s.seed = tostring(pcall(math.randomseed, 1))
s.unknown = tostring(wum.events.on("No.Such.Event", function() end))
s.top = wum.sim.probe()
s.id = wum.mod.id .. "@" .. wum.mod.version
s.weapons = tostring(pcall(function() return wum.sim.weapons.bazooka end))
wum.events.on("tick", function(t) if t == 1 then s.inTick = wum.sim.probe() end end)
)";

const char kBeta[] = R"(
local s = wum.sim.storage
s.pings = 0
s.loops = 0
wum.events.on("Melange.Test.Ping", function(name, v) s.pings = s.pings + 1 s.lastPing = v end)
wum.events.on("GameLogic.Turn.Ended", function() s.loops = s.loops + 1 while true do end end)
)";

const char kGamma[] = R"(
local s = wum.sim.storage
s.runs = 0
wum.sim.every(10, function()
  s.runs = s.runs + 1
  local ok = pcall(function() while true do end end)
  s.after = "reached"
  while true do pcall(function() while true do end end) end
end)
)";

// A stand-in for the Rules module's provider (rules/module.cpp): rulesOn = a frozen document, else the declared defaults.
bool g_rulesOn = true;
bool FakeSetting(const char* mod, const char* key, melange::simbridge::RulesValue* out) {
    using V = melange::simbridge::RulesValue;
    if (std::strcmp(mod, "sender") != 0) return false;
    if (!std::strcmp(key, "teamClockMs")) *out = V{V::Number, g_rulesOn ? 120000.0 : 180000.0, false, {}};
    else if (!std::strcmp(key, "hungry")) *out = V{V::Bool, 0, g_rulesOn ? false : true, {}};
    else if (!std::strcmp(key, "technique")) *out = V{V::String, 0, false, g_rulesOn ? "gnaw" : "player"};
    else return false;
    return true;
}
void FakeSettings(const char* mod, std::vector<std::pair<std::string, melange::simbridge::RulesValue>>* out) {
    for (const char* k : {"teamClockMs", "hungry", "technique"}) {
        melange::simbridge::RulesValue v;
        if (FakeSetting(mod, k, &v)) out->emplace_back(k, v);
    }
}
bool FakeMode(std::string* out) { return g_rulesOn && (*out = "sandtide/sandworms", true); }
bool FakeHash(std::string* out) { return g_rulesOn && (*out = "0123456789abcdef", true); }
const melange::simbridge::RulesProvider kFakeRules = {&FakeSetting, &FakeSettings, &FakeMode, &FakeHash};

const char kSender[] = R"(
local s = wum.sim.storage
local function r(ok, why) return tostring(ok) .. ":" .. tostring(why) end
s.unreg = r(wum.sim.send("Not.Registered.Name"))
s.pause = r(wum.sim.send("GameLogic.PauseGame"))
s.badData = r(wum.sim.getData("No.Such.Data"))
s.getInt = r(wum.sim.getData("Test.Int"))
s.setWrong = r(wum.sim.setData("Test.Int", "text"))
s.setOk = r(wum.sim.setData("Test.Int", 7))
s.getInt2 = r(wum.sim.getData("Test.Int"))
s.artillery = r(wum.sim.getData("GameLogic.ArtilleryMode"))
s.scheme = r(wum.sim.scheme())
s.setting = r(wum.sim.setting("teamClockMs"))
s.settingBad = r(wum.sim.setting("nope"))
local all = wum.sim.settings()
s.settingsAll = tostring(all.teamClockMs) .. ":" .. tostring(all.hungry) .. ":" .. tostring(all.technique) .. ":" .. tostring(all.nope)
s.rmode = r(wum.sim.mode())
s.rhash = r(wum.sim.rulesHash())
s.str = r(wum.sim.sendString("Melange.Test.Ping", "hello"))
s.echo = 0
wum.events.on("Melange.Test.Echo", function(name, v)
  s.echo = s.echo + 1
  wum.sim.sendInt("Melange.Test.Echo", v + 1)
end)
)";

const char kBadTop[] = R"(
wum.events.on("tick", function() wum.sim.storage.x = 1 end)
error("boom")
)";

struct RunResult {
    std::vector<std::string> modLog;
    std::string alphaDraws;
};

RunResult RunMatch(uint32_t seed, bool full) {
    g_modLog.clear();
    fake::seed = seed;
    fake::runState = 1;
    fake::allowAll = false;
    fake::sent.clear();
    fake::halts.clear();
    fake::data = {{"Test.Int", {0, 42, ""}}, {"GameLogic.ArtilleryMode", {0, 1, ""}}};
    fake::L = fake::NewMatchVM();
    lua_State* S = fake::L;
    const std::string before = GlobalsDigest();

    std::vector<core::ModSource> mods = {
        {"alpha", "1.2.3", "@alpha/sim/main.lua", kAlpha},
        {"beta", "1.0.0", "@beta/sim/main.lua", kBeta},
        {"gamma", "1.0.0", "@gamma/sim/main.lua", kGamma},
        {"broken", "1.0.0", "@broken/sim/main.lua", "this is not lua ("},
        {"badtop", "1.0.0", "@badtop/sim/main.lua", kBadTop},
        {"bytecode", "1.0.0", "@bytecode/sim/main.lua", std::string("\x1bLua\x50", 5)},
        {"sender", "1.0.0", "@sender/sim/main.lua", kSender},
    };
    core::SetSources(mods);
    core::ContextCreated(S);
    const bool active = core::Init({"GameLogic.Turn.Ended", "GameLogic.Turn.Started", "Not.Registered.Forward"}, true);
    Expect(active && core::Active() && melange::sim::ModsActive(), "mods active after Init");
    const auto loaded = melange::simbridge::LoadedMods();
    Expect(loaded == std::vector<std::string>({"alpha", "beta", "gamma", "sender"}),
           "loaded mods: alpha beta gamma sender");
    Expect(GlobalsDigest() == before, "no global of the match VM added or changed by Init");
    Expect(lua_gettop(S) == 0, "stack balanced after Init");
    Expect(lua_gethookmask(S) == 0, "no hook left after Init");

    if (full) {
        Expect(Storage("alpha", "fmt") == "7-xabab3", "string/table in a mod environment: " + Storage("alpha", "fmt"));
        Expect(Storage("alpha", "absent") == "nilnilnilnilnilnilnil", "absent functions: " + Storage("alpha", "absent"));
        Expect(Storage("alpha", "gIsEnv") == "true", "_G is the mod's environment");
        Expect(Storage("alpha", "seed") == "false", "math.randomseed raises");
        Expect(Storage("alpha", "unknown") == "nil", "unknown event refused");
        Expect(Storage("alpha", "top") == "top:alpha", "InTopLevelChunk/CurrentMod in the chunk: " + Storage("alpha", "top"));
        Expect(Storage("alpha", "id") == "alpha@1.2.3", "wum.mod id and version");
        Expect(Storage("alpha", "weapons") == "true", "wum.sim.weapons is a table without clones");
        Expect(GlobalNil("leak") && GlobalNil("wum") && GlobalNil("string") && GlobalNil("table"),
               "mod globals stay in its environment");
        Expect(Storage("sender", "unreg") == "nil:not registered", "unregistered send: " + Storage("sender", "unreg"));
        Expect(Storage("sender", "pause") == "nil:denied", "denied send (allowAll 0): " + Storage("sender", "pause"));
        Expect(Storage("sender", "badData") == "nil:unknown data id", "unknown data id: " + Storage("sender", "badData"));
        Expect(Storage("sender", "getInt") == "42:nil", "getData: " + Storage("sender", "getInt"));
        Expect(Storage("sender", "setWrong") == "nil:the value must be a number", "setData type: " + Storage("sender", "setWrong"));
        Expect(Storage("sender", "setOk") == "true:nil" && Storage("sender", "getInt2") == "7:nil", "setData then getData");
        Expect(Storage("sender", "artillery") == "nil:denied", "denied data: " + Storage("sender", "artillery"));
        Expect(Storage("sender", "scheme") == "FE.Scheme.Test:nil", "wum.sim.scheme reads GM.SchemeData.Name: " + Storage("sender", "scheme"));
        // The Rules (0.18): no provider installed yet, so every setting is undeclared and there are no rules.
        Expect(Storage("sender", "setting") == "nil:undeclared" && Storage("sender", "settingBad") == "nil:undeclared",
               "wum.sim.setting without a provider is nil, undeclared: " + Storage("sender", "setting"));
        Expect(Storage("sender", "settingsAll") == "nil:nil:nil:nil" && Storage("sender", "rmode") == "nil:nil" && Storage("sender", "rhash") == "nil:nil",
               "settings() is empty and mode and rulesHash are nil without rules: " + Storage("sender", "settingsAll"));
        {
            auto sim = [](const char* code) {
                const auto e = melange::simbridge::EvalMatch(code);
                return e.ok ? e.text : "ERR:" + e.text;
            };
            melange::simbridge::SetRulesProvider(&kFakeRules);
            g_rulesOn = true;
            Expect(sim("return mods.sender.wum.sim.setting('teamClockMs')") == "120000", "wum.sim.setting: the frozen value: " + sim("return mods.sender.wum.sim.setting('teamClockMs')"));
            Expect(sim("return mods.sender.wum.sim.setting('hungry'), mods.sender.wum.sim.setting('technique')") == "false	gnaw", "bool and enum settings");
            Expect(sim("local a, b = mods.sender.wum.sim.setting('nope') return tostring(a), b") == "nil	undeclared", "an undeclared key: nil, undeclared");
            Expect(sim("local t = mods.sender.wum.sim.settings() return t.teamClockMs, t.hungry, t.technique, t.nope") == "120000	false	gnaw	nil", "settings() holds every declared value");
            Expect(sim("return mods.sender.wum.sim.mode(), mods.sender.wum.sim.rulesHash()") == "sandtide/sandworms	0123456789abcdef", "mode() and rulesHash() with rules");
            Expect(sim("return mods.sender.wum.sim.setting(5)").rfind("ERR:", 0) == 0, "a key that is not a string raises");
            g_rulesOn = false;
            Expect(sim("return mods.sender.wum.sim.setting('teamClockMs'), mods.sender.wum.sim.setting('technique')") == "180000	player", "the default without rules");
            Expect(sim("local m, h = mods.sender.wum.sim.mode(), mods.sender.wum.sim.rulesHash() return tostring(m), tostring(h)") == "nil	nil", "no rules: mode and rulesHash are nil");
            melange::simbridge::SetRulesProvider(nullptr);
            Expect(sim("local a, b = mods.sender.wum.sim.setting('teamClockMs') return tostring(a), b") == "nil	undeclared", "removing the provider makes every key undeclared");
        }
        {
            fake::schemeMode = 1;
            const auto e = melange::simbridge::EvalMatch("return mods.sender.wum.sim.scheme()");
            fake::schemeMode = 0;
            Expect(e.ok && e.text == "nil	unavailable", "wum.sim.scheme: a Name read that raises is nil, unavailable: " + e.text);
            Expect(fake::runState == 1 && fake::halts.empty(), "a raising Name read does not halt the match");
            const auto again = melange::simbridge::EvalMatch("return mods.sender.wum.sim.scheme()");
            Expect(again.ok && again.text == "FE.Scheme.Test", "wum.sim.scheme reads again afterwards: " + again.text);
        }
        Expect(Storage("sender", "str") == "true:nil", "sendString of a mod message");
        Expect(fake::runState == 1 && fake::halts.empty(), "run state stays 1 after refused sends and data access");
    }

    std::vector<std::string> hookTicks;
    const int th = melange::sim::AddTickHook([](uint32_t t, void* u) {
        if (t <= 2) static_cast<std::vector<std::string>*>(u)->push_back("b" + std::to_string(t));
    }, &hookTicks, 5);
    const int ta = melange::sim::AddTickHook([](uint32_t t, void* u) {
        if (t <= 2) static_cast<std::vector<std::string>*>(u)->push_back("a" + std::to_string(t));
    }, &hookTicks, -5);
    for (int i = 0; i < 200; ++i) {
        core::Update();
        if (melange::sim::Tick() % 50 == 0) {
            lua_pushstring(S, "SendMessage");
            lua_gettable(S, LUA_GLOBALSINDEX);
            lua_pushstring(S, "GameLogic.Turn.Ended");
            lua_pcall(S, 1, 0, 0);
        }
    }
    melange::sim::RemoveTickHook(th);
    melange::sim::RemoveTickHook(ta);
    Expect(hookTicks == std::vector<std::string>({"a1", "b1", "a2", "b2"}), "C++ tick hooks by order, every tick");
    Expect(melange::sim::Tick() == 200, "200 ticks");
    Expect(lua_gettop(S) == 0 && lua_gethookmask(S) == 0, "stack balanced and hook off after the ticks");
    Expect(fake::runState == 1 && fake::halts.empty(), "run state stays 1 through the match");
    RunResult res;
    res.modLog = g_modLog;

    if (full) {
        Expect(Storage("alpha", "ticks") == "200", "tick subscriber ran every tick");
        Expect(Storage("alpha", "order") ==
                   "{1=after2@2;2=after2b@2;3=after3@3;4=every@50;5=every@100;6=every@150;7=every@200;}",
               "timers by due tick then creation: " + Storage("alpha", "order"));
        Expect(Storage("alpha", "inTick") == "cb:alpha", "CurrentMod in a callback: " + Storage("alpha", "inTick"));
        Expect(Storage("alpha", "turns") == "4" && Storage("alpha", "selfPing") == "4", "forwarded message, 4 turns");
        Expect(Storage("beta", "pings") == "5" && Storage("beta", "lastPing") == "4", "mod message delivered to another mod");
        Expect(Storage("beta", "loops") == "3", "runaway handler disabled after 3 faults: " + Storage("beta", "loops"));
        Expect(Storage("gamma", "runs") == "3" && Storage("gamma", "after") == "nil",
               "pcall cannot hold the budget; timer disabled after 3 faults");
        Expect(GlobalsDigest().find("turnsSeen=4;") != std::string::npos, "level script handler still runs");
        Expect(melange::sim::GetStats().faults >= 6 + 3, "faults counted");

        const auto r1 = melange::sim::SendInt("Melange.Test.Ping", 99);
        Expect(r1 == melange::sim::SendResult::Ok && Storage("alpha", "selfPing") == "99", "C++ sim::SendInt");
        Expect(melange::sim::Send("Not.There.At.All") == melange::sim::SendResult::NotRegistered, "C++ NotRegistered");
        Expect(melange::sim::Send("GameLogic.PauseGame") == melange::sim::SendResult::Denied, "C++ Denied");
        melange::sim::SendInt("Melange.Test.Echo", 1);
        Expect(Storage("sender", "echo") == "8", "self-recursive send stops at depth 8: " + Storage("sender", "echo"));
        Expect(core::GetCounters().dispatchDepthDrops == 1, "one depth drop");
        melange::simbridge::Dispatch("sim.test", {1, 2});
        Expect(Storage("alpha", "dispatched") == "sim.test:1:2", "Dispatch reaches subscribers");
        Expect(lua_gettop(S) == 0 && fake::runState == 1, "stack and run state after C++ sends");

        auto e = melange::simbridge::EvalMatch("return 1+1");
        Expect(e.ok && e.text == "2", "EvalMatch expression: " + e.text);
        e = melange::simbridge::EvalMatch("print('hi', 3) x = 5");
        Expect(e.ok && e.text == "hi\t3\n", "EvalMatch print capture: " + e.text);
        e = melange::simbridge::EvalMatch("=x");
        Expect(e.ok && e.text == "5" && GlobalNil("x"), "console environment persists, no global: " + e.text);
        e = melange::simbridge::EvalMatch("return turnsSeen, mods.alpha ~= nil");
        Expect(e.ok && e.text == "4\ttrue", "console reads globals and mods[id]: " + e.text);
        e = melange::simbridge::EvalMatch("if then");
        Expect(!e.ok && !e.text.empty(), "syntax error reported: " + e.text);
        e = melange::simbridge::EvalMatch("while true do end");
        Expect(!e.ok && e.text.find("budget") != std::string::npos, "console loop stopped: " + e.text);
        std::vector<std::string> c;
        melange::simbridge::CompleteMatch("math.fl", &c);
        Expect(std::find(c.begin(), c.end(), "math.floor") != c.end(), "completion math.fl");
        c.clear();
        melange::simbridge::CompleteMatch("mo", &c);
        Expect(std::find(c.begin(), c.end(), "mods") != c.end(), "completion mo");
        c.clear();
        melange::simbridge::CompleteMatch("mods.al", &c);
        Expect(c == std::vector<std::string>({"mods.alpha"}), "completion mods.al");
        Expect(lua_gettop(S) == 0 && lua_gethookmask(S) == 0, "stack balanced and hook off after the console");

        const uint32_t a1 = melange::sim::Random(7), a2 = melange::sim::Random(7), b1 = melange::sim::Random(8);
        Expect(a1 != a2 && a1 != b1, "sim::Random streams advance and differ by key");
    }

    res.alphaDraws = Storage("alpha", "draws");
    const auto names = GlobalsDigest();
    Expect(names.find("leak") == std::string::npos && names.find("wum") == std::string::npos, "no mod global at the end");
    g_log.clear();
    core::ContextClosing(S);
    Expect(Logged("refs left") && Logged(" 0 refs left"), "every registry ref dropped at close");
    Expect(!melange::sim::ModsActive() && melange::simbridge::LoadedMods().empty(), "state cleared at close");
    lua_close(S);
    fake::L = nullptr;
    return res;
}

void TestRegistration() {
    const std::vector<std::string> vanilla = {"GameLogic", "Weapon"};
    uint16_t id = 0;
    Expect(core::RegisterModMessage("Melange.Test.Ping", &id, vanilla) && id == l5::Lookup("Melange.Test.Ping"),
           "register a mod message");
    Expect(core::RegisterModMessage("Melange.Test.Echo", &id, vanilla), "register a second one");
    Expect(core::RegisterModMessage("Melange.Sample.Ping", &id, vanilla), "register the sample's message");
    Expect(!core::RegisterModMessage("Melange.Test.Ping", &id, vanilla), "duplicate refused");
    Expect(!core::RegisterModMessage("GameLogic.Mine", &id, vanilla), "vanilla prefix refused");
    Expect(!core::RegisterModMessage("melange.lower", &id, vanilla), "lower-case first segment refused");
    Expect(!core::RegisterModMessage("NoDot", &id, vanilla), "no dot refused");
    Expect(!core::RegisterModMessage("A.b.c.d.e.f.g", &id, vanilla), "more than 5 dots refused");
    Expect(!core::RegisterModMessage("Mod.bad-char", &id, vanilla), "bad character refused");
    int ok = 3;
    for (int i = 0; i < 60; ++i) ok += core::RegisterModMessage(("Melange.Cap.N" + std::to_string(i)).c_str(), &id, vanilla);
    Expect(ok == 48, "48 names at most: " + std::to_string(ok));
    const auto msgs = melange::simbridge::ModMessages();
    Expect(msgs.size() == 48 && msgs[0].first == "Melange.Test.Ping" && msgs[3].first == "Melange.Cap.N0",
           "registration order kept");
    core::FreezeModMessages();
    Expect(core::ModMessagesFrozen(), "frozen");
}
}  // namespace

void TestSample() {
    std::string code;
    if (FILE* f = fopen(MELANGE_SOURCE_DIR "/dist/Mods/sim-sampler/sim/main.lua", "rb")) {
        char b[4096];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) code.append(b, n);
        fclose(f);
    }
    Expect(!code.empty(), "sim-sampler source found");
    g_modLog.clear();
    fake::runState = 1;
    fake::L = fake::NewMatchVM();
    core::SetSources({{"sim-sampler", "1.0.0", "@sim-sampler/sim/main.lua", code}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended", "Weapon.Fired"}, true), "sim-sampler loads");
    for (int i = 0; i < 300; ++i) {
        core::Update();
        if (melange::sim::Tick() % 100 == 0) {
            lua_pushstring(fake::L, "SendMessage");
            lua_gettable(fake::L, LUA_GLOBALSINDEX);
            lua_pushstring(fake::L, i == 199 ? "Weapon.Fired" : "GameLogic.Turn.Ended");
            lua_pcall(fake::L, 1, 0, 0);
        }
    }
    auto has = [](const std::string& prefix) {
        return std::any_of(g_modLog.begin(), g_modLog.end(), [&](const std::string& s) { return s.rfind(prefix, 0) == 0; });
    };
    Expect(has("sim-sampler|1|0|sim-sampler 1.0.0 loaded at tick 0"), "sim-sampler: loaded");
    Expect(has("sim-sampler|1|100|turn 1 ended at tick 100 ticks this turn 100 draw "), "sim-sampler: turn log");
    Expect(has("sim-sampler|1|100|ping 1 received at tick 100"), "sim-sampler: ping");
    Expect(has("sim-sampler|1|200|weapon fired at tick 200"), "sim-sampler: weapon fired");
    Expect(has("sim-sampler|1|300|turn 2 ended at tick 300 ticks this turn 200 draw "), "sim-sampler: second turn");
    Expect(melange::sim::GetStats().faults == 0 && fake::runState == 1, "sim-sampler: no faults, run state 1");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
}

// Mod hash contributors: the environment digest of every sim mod and wum.sim.hash.
const char kHashMod[] = R"(
counter = 0
handler = function() end
t = { a = 1, b = { c = "x", d = { e = true, f = { g = 1 } } } }
wum.events.on("sim.test.bump", function(ev, n) counter = counter + n end)
wum.events.on("sim.test.deep4", function() t.b.d.f.g = 2 end)
wum.events.on("sim.test.deep3", function() t.b.d.e = false end)
wum.events.on("sim.test.fn", function() handler = function() return 1 end end)
wum.events.on("sim.test.store", function() wum.sim.storage.turn = (wum.sim.storage.turn or 0) + 1 end)
wum.events.on("sim.test.hash", function(ev, v) wum.sim.hash(v, "s", true, nil) end)
wum.events.on("sim.test.badhash", function() bad = pcall(wum.sim.hash, {}) end)
wum.events.on("sim.test.zero", function() counter = 0 end)
wum.events.on("sim.test.negzero", function() counter = 0 * -1 end)
wum.events.on("sim.test.remove", function() counter = nil end)
)";
const char kOrder1[] = "x = 1 y = 'two' z = { p = 1, q = { 2, 3 } } w = true";
const char kOrder2[] = "w = true z = {} z.q = { 2, 3 } z.p = 1 y = 'two' x = 1";
const char kBig[] = R"(
wum.events.on("sim.test.grow", function(ev, k)
  local t = {} for i = 1, 20000 do t[i] = i end
  _G["big" .. k] = t
end)
)";

namespace ws = melange::wormsign;

std::map<std::string, uint64_t> Comps(uint32_t tick) {
    ws::contrib::Entry e[32];
    const size_t n = ws::contrib::HashesAt(tick, e, 32);
    std::map<std::string, uint64_t> m;
    for (size_t i = 0; i < n; ++i) m[e[i].name] = e[i].hash;
    return m;
}

std::vector<std::string> Changed(uint32_t a, uint32_t b) {
    const auto ma = Comps(a), mb = Comps(b);
    std::vector<std::string> v;
    for (auto& [k, h] : mb)
        if (!ma.count(k) || ma.at(k) != h) v.push_back(k);
    return v;
}

std::string ChangeText(uint32_t tick) {
    melange::simhash::EnvChange c[16];
    const size_t n = melange::simhash::EnvChanges(tick, tick, c, 16);
    std::string s;
    for (size_t i = 0; i < n; ++i) s += melange::simhash::Format(c[i]) + "\n";
    return s;
}

// Runs the scripted sequence and returns the mods hash of every tick.
std::vector<uint64_t> RunHashMatch(melange::simhash::EnvMode mode, bool checks) {
    melange::simhash::Install(mode);
    fake::runState = 1;
    fake::L = fake::NewMatchVM();
    lua_State* S = fake::L;
    core::SetSources({{"hashmod", "1.0.0", "@hashmod/sim.lua", kHashMod},
                      {"order1", "1.0.0", "@order1/sim.lua", kOrder1},
                      {"order2", "1.0.0", "@order2/sim.lua", kOrder2}});
    core::ContextCreated(S);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), "hash mods load");
    std::vector<uint64_t> out;
    uint32_t tick = 0;
    auto step = [&](const char* ev, std::vector<float> args = {}) {
        if (ev) melange::simbridge::Dispatch(ev, args);
        out.push_back(ws::contrib::HashTick(++tick));
        return tick;
    };
    const uint32_t t1 = step(nullptr);
    const uint32_t t2 = step(nullptr);
    const uint32_t tBump = step("sim.test.bump", {1});
    const uint32_t tDeep4 = step("sim.test.deep4");
    const uint32_t tDeep3 = step("sim.test.deep3");
    const uint32_t tFn = step("sim.test.fn");
    const uint32_t tStore = step("sim.test.store");
    const uint32_t tHash = step("sim.test.hash", {5});
    const uint32_t tAfter = step(nullptr);
    const uint32_t tHash2 = step("sim.test.hash", {6});
    const uint32_t tBad = step("sim.test.badhash");
    const uint32_t tZero = step("sim.test.zero");
    const uint32_t tNeg0 = step("sim.test.negzero");
    const uint32_t tRemove = step("sim.test.remove");
    if (checks) {
        ws::contrib::Info info[16];
        const size_t n = ws::contrib::List(info, 16);
        std::string names;
        for (size_t i = 0; i < n; ++i) names += std::string(info[i].name) + " ";
        Expect(names == "mod.hashmod.env mod.hashmod.hash mod.order1.env mod.order1.hash mod.order2.env mod.order2.hash ",
               "a contributor pair per sim mod, in name order: " + names);
        Expect(out[t1 - 1] && out[t1 - 1] == out[t2 - 1], "no change: same mods hash");
        Expect(Changed(t2, tBump) == std::vector<std::string>{"mod.hashmod.env"}, "a global change flags the env");
        Expect(ChangeText(tBump).find("mod.hashmod.env global counter: 0 -> 1") != std::string::npos,
               "the change names the key: " + ChangeText(tBump));
        Expect(out[tDeep4 - 1] == out[tBump - 1], "below depth 3: not hashed");
        Expect(Changed(tDeep4, tDeep3) == std::vector<std::string>{"mod.hashmod.env"}, "at depth 3: hashed");
        Expect(ChangeText(tDeep3).find("global t: table -> table") != std::string::npos, "nested change named at the top key");
        Expect(out[tFn - 1] == out[tDeep3 - 1], "functions are hashed by type only");
        Expect(Changed(tFn, tStore) == std::vector<std::string>{"mod.hashmod.env"}, "wum.sim.storage is hashed");
        Expect(ChangeText(tStore).find("storage.turn added: 1") != std::string::npos, "storage key named");
        Expect(Changed(tStore, tHash) == std::vector<std::string>{"mod.hashmod.hash"}, "wum.sim.hash feeds its contributor");
        Expect(Changed(tHash, tAfter) == std::vector<std::string>{"mod.hashmod.hash"} &&
                   Comps(tAfter)["mod.hashmod.hash"] == Comps(t1)["mod.hashmod.hash"],
               "wum.sim.hash counts for its tick only");
        Expect(Comps(tHash2)["mod.hashmod.hash"] != Comps(tHash)["mod.hashmod.hash"], "the values matter");
        Expect(Changed(tHash2, tBad) == std::vector<std::string>{"mod.hashmod.env", "mod.hashmod.hash"} ||
                   Changed(tHash2, tBad) == std::vector<std::string>{"mod.hashmod.hash", "mod.hashmod.env"},
               "a table argument raises (bad = false is a new global)");
        melange::simbridge::PushModEnv("hashmod");
        lua_pushstring(S, "bad");
        lua_rawget(S, -2);
        Expect(lua_isboolean(S, -1) && !lua_toboolean(S, -1), "wum.sim.hash({}) raised");
        lua_settop(S, 0);
        Expect(Changed(tZero, tNeg0) == std::vector<std::string>{"mod.hashmod.env"}, "-0 is hashed by its bits");
        Expect(ChangeText(tRemove).find("global counter removed (was -0)") != std::string::npos, "removal named");
        const auto c = Comps(t1);
        Expect(c.at("mod.order1.env") == c.at("mod.order2.env"), "the digest does not depend on insertion order");
        Expect(lua_gettop(S) == 0, "the digest leaves the stack as it was");
        Expect(melange::simhash::GetCost().digests > 0, "digest cost measured");
    }
    core::ContextClosing(S);
    lua_close(S);
    fake::L = nullptr;
    if (checks) Expect(ws::contrib::Count() == 0, "contributors removed at match end");
    return out;
}

void TestModHash() {
    const auto changed = RunHashMatch(melange::simhash::EnvMode::Changed, true);
    const auto always = RunHashMatch(melange::simhash::EnvMode::Always, false);
    Expect(changed == always, "digesting only after mod code ran gives the same hashes as every tick");

    fake::runState = 1;
    fake::L = fake::NewMatchVM();
    core::SetSources({{"big", "1.0.0", "@big/sim.lua", kBig}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), "big mod loads");
    const uint64_t h0 = ws::contrib::HashTick(1);
    melange::simbridge::Dispatch("sim.test.grow", {1});
    const uint64_t h1 = ws::contrib::HashTick(2);
    melange::simbridge::Dispatch("sim.test.grow", {2});
    melange::simbridge::Dispatch("sim.test.grow", {3});
    const uint64_t h2 = ws::contrib::HashTick(3);
    melange::simbridge::Dispatch("sim.test.grow", {4});
    const uint64_t h3 = ws::contrib::HashTick(4);
    Expect(h0 != h1 && h1 != h2 && h2 == h3, "past the value cap the digest is a fixed marker");
    Expect(Logged("hold over 50000 values"), "the cap is logged");
    Expect(lua_gettop(fake::L) == 0, "stack clean after the cap");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
    melange::simhash::Uninstall();
}

std::string Global(const char* mod, const char* name) {
    lua_State* S = fake::L;
    if (!melange::simbridge::PushModEnv(mod)) return "<no env>";
    lua_pushstring(S, name);
    lua_gettable(S, -2);
    std::string r = Scalar(S, -1);
    lua_settop(S, 0);
    return r;
}

// desync-probe runs clean until sim.test.desync, then changes a global (kind 0) or its random stream (kind 2).
std::vector<std::string> RunProbe(int kind, int atTick) {
    std::string code;
    if (FILE* f = fopen(MELANGE_SOURCE_DIR "/dist/Mods/desync-probe/sim/main.lua", "rb")) {
        char b[4096];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) code.append(b, n);
        fclose(f);
    }
    Expect(!code.empty(), "desync-probe source found");
    fake::runState = 1;
    fake::seed = 0x5eed;
    fake::L = fake::NewMatchVM();
    core::SetSources({{"desync-probe", "1.0.0", "@desync-probe/sim/main.lua", code}});
    core::ContextCreated(fake::L);
    Expect(core::Init({}, true), "desync-probe loads");
    std::vector<std::string> states;
    for (int i = 1; i <= 200; ++i) {
        core::Update();
        if (kind >= 0 && i == atTick) melange::simbridge::Dispatch("sim.test.desync", {static_cast<float>(kind)});
        states.push_back(Global("desync-probe", "desyncs") + "/" + Global("desync-probe", "lastDraw"));
    }
    Expect(melange::sim::GetStats().faults == 0 && fake::runState == 1, "desync-probe: no faults");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
    return states;
}

void TestDesyncProbe() {
    const auto clean = RunProbe(-1, 0), clean2 = RunProbe(-1, 0);
    Expect(clean == clean2 && clean.back() != "0/0", "desync-probe: deterministic without the event");
    const auto env = RunProbe(0, 120), rng = RunProbe(2, 130);
    Expect(std::equal(clean.begin(), clean.begin() + 119, env.begin()) && env[119] != clean[119] &&
               env[119].rfind("1/", 0) == 0,
           "desync-probe env: equal before the tick, the global changes at it");
    Expect(std::equal(clean.begin(), clean.begin() + 129, rng.begin()) && rng[129] != clean[129] && rng[199] != clean[199],
           "desync-probe rng: equal before the tick, the stream differs from it on");
}

// wum.sim.weapons and the sim.weapon.* events, against a fake clone registry and the real explosion queue.
namespace wpn {
using melange::weapons::CloneInfo;
CloneInfo g_clones[2];
int g_active = -1;
int Declared(CloneInfo* out, int max) {
    for (int i = 0; i < 2 && i < max; ++i) out[i] = g_clones[i];
    return 2;
}
int Active() { return g_active; }
bool Allowed(const char* id) {
    return std::strcmp(id, "wpn") == 0 || std::strcmp(id, "dep") == 0 || std::strcmp(id, "loop") == 0;
}
const char* BaseName(int id) { return id == 1 ? "kWeaponBazooka" : id == 2 ? "kWeaponGrenade" : nullptr; }
const melange::simweapons::Api kApi = {&Declared, &Active, &melange::weapons::QueueExplosion, &Allowed, &BaseName};

const char kWpn[] = R"(
local s = wum.sim.storage
local W = wum.sim.weapons
s.log = ""
local function add(t) s.log = s.log .. t .. ";" end
local l = W.list()
s.list = table.getn(l) .. ":" .. l[1].name .. ":" .. l[1].base .. ":" .. l[1].cell .. ":" .. l[1].k .. ":" ..
  tostring(l[1].live) .. ":" .. l[2].base .. ":" .. tostring(l[2].live)
local h, why = W.on("boom", "*", function() end)
s.badEvent = tostring(h) .. ":" .. why
h, why = W.on("fire", "kWeaponNope", function() end)
s.badName = tostring(h) .. ":" .. why
local ok
ok, why = W.explode(1, 2, 3)
s.outside = tostring(ok) .. ":" .. why
s.badArgs = tostring(pcall(W.explode, "x"))
s.active = tostring(W.active())
W.on("fire", "kWeaponMega", function(ev, name, tick, ...) add(ev .. "|" .. name .. "|" .. tick .. "|" .. arg.n) end)
W.on("tick", "*", function(ev, name, tick, ...) add(ev .. "|" .. name .. "|" .. tick .. "|" .. arg.n) end)
W.on("impact", "kWeaponMega", function(ev, name, tick, msg) add(ev .. "|" .. name .. "|" .. tick .. "|" .. msg) end)
W.on("explosion", "kWeaponMega", function(ev, name, tick, x, y, z)
  add(ev .. "|" .. name .. "|" .. tick .. "|" .. x .. "," .. y .. "," .. z)
  local r = ""
  for i = 1, 4 do local a, b = W.explode(90 * i, 0, -1) r = r .. tostring(a) .. ":" .. tostring(b) .. "," end
  local a, b = W.explode(2001, 0, 0)
  s.explode = r .. tostring(a) .. ":" .. tostring(b)
end)
W.on("explosion", "kWeaponOther", function() s.other = (s.other or 0) + 1 end)
local off = W.on("fire", "*", function() s.offFired = true end)
s.off = tostring(W.off(off))
wum.events.on("sim.weapon.fire", function(ev, name, tick) s.raw = ev .. "|" .. name .. "|" .. tick end)
)";
const char kDep[] = R"(
local s = wum.sim.storage
s.sub = tostring(wum.sim.weapons.on("fire", "*", function() s.fired = (s.fired or 0) + 1 end) ~= nil)
)";
const char kNoWpn[] = R"(
local s = wum.sim.storage
local h, why = wum.sim.weapons.on("fire", "*", function() end)
s.why = tostring(h) .. ":" .. why
h, why = wum.events.on("sim.weapon.fire", function() end)
s.why2 = tostring(h) .. ":" .. why
s.list = table.getn(wum.sim.weapons.list())
)";
const char kLoop[] = R"(
local s = wum.sim.storage
s.calls = 0
wum.sim.weapons.on("explosion", "*", function() s.calls = s.calls + 1 while true do end end)
)";

melange::weapons::EventArgs Ev(melange::weapons::Event e, uint32_t tick) {
    melange::weapons::EventArgs a{};
    a.ev = e;
    a.tick = tick;
    return a;
}
}  // namespace wpn

void TestWeapons() {
    using melange::weapons::Event;
    namespace sw = melange::simweapons;
    namespace bh = melange::weapons::behaviour;
    for (int i = 0; i < 2; ++i) {
        wpn::g_clones[i] = {};
        wpn::g_clones[i].k = static_cast<uint16_t>(i);
        wpn::g_clones[i].vid = 0x100 + i;
        wpn::g_clones[i].base = i + 1;
        wpn::g_clones[i].cell = static_cast<int8_t>(i ? 39 : 29);
        wpn::g_clones[i].live = i == 0;
        snprintf(wpn::g_clones[i].name, sizeof wpn::g_clones[i].name, "%s", i ? "kWeaponOther" : "kWeaponMega");
    }
    wpn::g_active = 0;
    sw::SetApi(&wpn::kApi);
    bh::SetExtraLimit(3);

    fake::runState = 1;
    fake::L = fake::NewMatchVM();
    lua_State* S = fake::L;
    core::SetSources({{"wpn", "1.0.0", "@wpn/sim.lua", wpn::kWpn},
                      {"dep", "1.0.0", "@dep/sim.lua", wpn::kDep},
                      {"nowpn", "1.0.0", "@nowpn/sim.lua", wpn::kNoWpn},
                      {"loop", "1.0.0", "@loop/sim.lua", wpn::kLoop}});
    core::ContextCreated(S);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true) && melange::simbridge::LoadedMods().size() == 4,
           "weapon mods load");
    const uint32_t faults0 = melange::sim::GetStats().faults;
    Expect(Storage("wpn", "list") == "2:kWeaponMega:kWeaponBazooka:29:0:true:kWeaponGrenade:false",
           "list(): " + Storage("wpn", "list"));
    Expect(Storage("wpn", "badEvent") == "nil:unknown event", "on() refuses an unknown event");
    Expect(Storage("wpn", "badName") == "nil:unknown weapon", "on() refuses an unknown clone name");
    Expect(Storage("wpn", "outside") == "nil:not in explosion", "explode() outside a handler");
    Expect(Storage("wpn", "badArgs") == "false", "explode() without numbers raises");
    Expect(Storage("wpn", "active") == "kWeaponMega", "active(): " + Storage("wpn", "active"));
    Expect(Storage("wpn", "off") == "true", "off() removes a subscription");
    Expect(Storage("dep", "sub") == "true", "a mod depending on a weapons mod may subscribe");
    Expect(Storage("nowpn", "why") == "nil:no weapons" && Storage("nowpn", "why2") == "nil:no weapons",
           "other mods get no weapon events: " + Storage("nowpn", "why") + " " + Storage("nowpn", "why2"));
    Expect(Storage("nowpn", "list") == "2", "list() is open to every mod");

    sw::Dispatch(wpn::Ev(Event::Fire, 5), "kWeaponMega", nullptr);
    sw::Dispatch(wpn::Ev(Event::Fire, 6), "kWeaponOther", nullptr);
    sw::Dispatch(wpn::Ev(Event::Tick, 7), "kWeaponMega", nullptr);
    auto withPos = wpn::Ev(Event::Tick, 8);
    withPos.hasPos = true;
    withPos.pos[0] = 1;
    sw::Dispatch(withPos, "kWeaponOther", nullptr);
    sw::Dispatch(wpn::Ev(Event::Impact, 9), "kWeaponMega", "Payload.CollideWithLand");
    sw::Dispatch(wpn::Ev(Event::Impact, 9), "kWeaponOther", "Payload.CollideWithLand");
    Expect(Storage("wpn", "log") ==
               "fire|kWeaponMega|5|0;tick|kWeaponMega|7|0;tick|kWeaponOther|8|3;impact|kWeaponMega|9|Payload.CollideWithLand;",
           "events reach on() by name, in order: " + Storage("wpn", "log"));
    Expect(Storage("wpn", "raw") == "sim.weapon.fire|kWeaponOther|6", "wum.events.on sees sim.weapon.fire");
    Expect(Storage("dep", "fired") == "2" && Storage("wpn", "offFired") == "nil", "'*' matches every clone; off() held");

    float extra[8][3] = {};
    for (int round = 0; round < 4; ++round) {
        const float origin[3] = {10, 20, 30};
        auto ex = wpn::Ev(Event::Explosion, 20 + round);
        std::memcpy(ex.pos, origin, sizeof origin);
        ex.hasPos = true;
        bh::OpenExplosion(origin);
        sw::Dispatch(ex, "kWeaponMega", nullptr);
        const int n = bh::CloseExplosion(extra, 8);
        Expect(n == 3, "three extras queued in round " + std::to_string(round));
    }
    Expect(Storage("wpn", "explode") == "true:nil,true:nil,true:nil,nil:full,nil:range",
           "explode() results: " + Storage("wpn", "explode"));
    Expect(extra[0][0] == 100 && extra[1][0] == 190 && extra[2][0] == 280 && extra[2][1] == 20 && extra[2][2] == 29,
           "extras are absolute: origin + d");
    Expect(Storage("wpn", "log").find("explosion|kWeaponMega|20|10,20,30;") != std::string::npos,
           "explosion carries x, y, z");
    Expect(Storage("loop", "calls") == "3", "a runaway explosion handler is stopped and disabled after 3 faults: " +
                                                Storage("loop", "calls"));
    Expect(melange::sim::GetStats().faults - faults0 == 3, "three budget faults");
    Expect(!bh::InExplosion() && melange::weapons::QueueExplosion(extra[0]) ==
                                     melange::weapons::QueueResult::NotInExplosion,
           "the window closes");
    bh::OpenExplosion(extra[0]);
    sw::Dispatch(wpn::Ev(Event::Explosion, 30), "kWeaponOther", nullptr);
    Expect(bh::CloseExplosion(extra, 8) == 0 && Storage("wpn", "other") == "1", "a handler for the other clone only");
    Expect(lua_gettop(S) == 0 && lua_gethookmask(S) == 0 && fake::runState == 1, "stack and hook clean after events");

    core::ContextClosing(S);
    lua_close(S);
    fake::L = nullptr;
    sw::Dispatch(wpn::Ev(Event::Fire, 1), "kWeaponMega", nullptr);
    sw::SetApi(nullptr);
    bh::SetExtraLimit(bh::kMaxExtraCap);
}

// Level scripts: loaded only on their level, sandboxed like sim mods, with wum.level and sim.turnStarted.
const char kLevelA[] = R"(
local n = 0
for name, kind in pairs(wum.level.knots) do n = n + 1 end
wum.sim.storage.knots = n .. ":" .. tostring(wum.level.knots.TRIG_0) .. ":" .. tostring(wum.level.knots.WORM3)
wum.sim.storage.where = wum.level.key .. "|" .. wum.level.stem .. "|" .. wum.mod.id
local ok, why = wum.level.trigger("TRIG_0", { index = 0, radius = 50, wormCollect = true })
wum.sim.storage.trig = tostring(ok) .. ":" .. tostring(why)
ok, why = wum.level.trigger("NOPE")
wum.sim.storage.nope = tostring(ok) .. ":" .. tostring(why)
ok, why = wum.level.crate("CRATE_1", { kind = "health", amount = 50 })
wum.sim.storage.crate = tostring(ok) .. ":" .. tostring(why)
wum.sim.storage.badopt = tostring(pcall(wum.level.trigger, "TRIG_0", { radius = 5000 }))
wum.sim.storage.engine = tostring(SendMessage) .. ":" .. tostring(GetData) .. ":" .. tostring(entryGlobal)
levelGlobal = 1
wum.events.on("Trigger.Collected", function() wum.sim.setData("Water.Level", 30) end)
wum.events.on("sim.turnStarted", function(ev, turn) wum.log.info("turn " .. turn .. " r=" .. wum.sim.random(1, 1000)) end)
)";
const char kLevelB[] = "wum.log.info('B loaded')";
const char kEntry[] = "entryGlobal = 1 wum.sim.storage.level = tostring(wum.level) .. ':' .. tostring(levelGlobal)";
const char kLoop[] = "while true do end";
const char kPause[] = R"(
local ok, why = wum.sim.send("GameLogic.PauseGame")
wum.sim.storage.pause = tostring(ok) .. ":" .. tostring(why)
wum.sim.storage.sm = tostring(SendMessage)
)";

core::LevelSource Level(const char* key, const char* id, const char* code) {
    core::LevelSource s;
    s.key = key;
    s.stem = std::string(key).substr(6);
    s.sha256 = std::string("sha-") + id;
    s.knots = {{"TRIG_0", "trigger"}, {"CRATE_1", "crate"}, {"WORM3", "spawn"}};
    s.src = {std::string("pack:") + id, "level", std::string("@pack/sim/") + id + ".lua", code};
    return s;
}

struct LevelRun {
    std::vector<std::string> loaded, modLog;
    std::string digest;
    bool active = false;
};

LevelRun RunLevel(const char* key, int ticks) {
    g_modLog.clear();
    fake::runState = 1;
    fake::allowAll = false;
    fake::sent.clear();
    fake::halts.clear();
    fake::data.clear();
    for (const char* n : {"Trigger.Spawn", "Crate.Type", "Crate.Contents", "Crate.Spawn"}) fake::data[n] = {4, 0, ""};
    for (const char* n : {"Trigger.Radius", "Crate.Scale", "Water.Level"}) fake::data[n] = {2, 0, ""};
    for (const char* n : {"Trigger.Index", "Trigger.TeamCollect", "Trigger.TeamDestroy", "Trigger.HitPoints",
                          "Trigger.WormCollect", "Crate.NumContents", "Crate.GroundSnap", "Crate.Parachute",
                          "Crate.RandomSpawnPos", "Crate.Hitpoints"})
        fake::data[n] = {0, 0, ""};
    fake::L = fake::NewMatchVM();
    const std::string before = GlobalsDigest();
    core::SetLevel(key);
    core::ContextCreated(fake::L);
    LevelRun r;
    r.active = core::Init({"GameLogic.Turn.Ended", "Trigger.Collected"}, true);
    r.loaded = melange::simbridge::LoadedMods();
    r.digest = core::LevelDigest();
    if (!r.active) Expect(GlobalsDigest() == before && lua_gettop(fake::L) == 0, std::string(key) + ": VM untouched");
    for (int i = 1; i <= ticks; ++i) {
        core::Update();
        if (i == 5 || i == 40) core::TurnStarted();
        if (i == 20) fake::Deliver("Trigger.Collected");
    }
    r.modLog = g_modLog;
    return r;
}

void CloseLevel() {
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
}

void TestLevelSims() {
    for (const char* n : {"GameLogic.ResetTriggerParams", "GameLogic.CreateTrigger", "GameLogic.ResetCrateParameters",
                          "GameLogic.CreateCrate", "Trigger.Collected"})
        fake::Reg(n);
    melange::simhash::Install(melange::simhash::EnvMode::Changed);
    core::SetSources({{"entry", "1.0.0", "@entry/sim.lua", kEntry}});
    core::SetLevelSources({Level("Multi.lva", "lva", kLevelA), Level("Multi.lvb", "lvb", kLevelB),
                           Level("Multi.lvc", "loop", kLoop), Level("Multi.lvc", "pause", kPause),
                           Level("Multi.lvc", "syntax", "this is not lua ("), Level("Multi.lvc", "calm", "x = 1")});

    core::SetLevel("Multi.lva");
    Expect(core::SourceCount() == 2, "level A: one sim mod and one level script counted");
    LevelRun a = RunLevel("Multi.lva", 60);
    Expect(a.loaded == std::vector<std::string>({"entry", "pack:lva"}), "level A: entry.sim then its own script only");
    Expect(a.digest == "sha-lva", "level A: the digest names its script: " + a.digest);
    Expect(Storage("pack:lva", "where") == "Multi.lva|lva|pack:lva", "wum.level key and stem: " + Storage("pack:lva", "where"));
    Expect(Storage("pack:lva", "knots") == "3:trigger:spawn", "wum.level.knots: " + Storage("pack:lva", "knots"));
    Expect(Storage("pack:lva", "trig") == "true:nil" && fake::data["Trigger.Radius"].num == 50 &&
               fake::data["Trigger.WormCollect"].num == 1 && fake::data["Trigger.Spawn"].str == "TRIG_0",
           "wum.level.trigger sets the trigger fields: " + Storage("pack:lva", "trig"));
    Expect(Storage("pack:lva", "nope") == "nil:unknown knot", "an unknown knot is refused: " + Storage("pack:lva", "nope"));
    Expect(Storage("pack:lva", "crate") == "true:nil" && fake::data["Crate.Contents"].str == "health" &&
               fake::data["Crate.NumContents"].num == 50, "wum.level.crate: health crate");
    Expect(Storage("pack:lva", "badopt") == "false", "an option out of range raises");
    Expect(std::count(fake::sent.begin(), fake::sent.end(), "GameLogic.CreateTrigger") == 1 &&
               std::count(fake::sent.begin(), fake::sent.end(), "GameLogic.CreateCrate") == 1,
           "one trigger and one crate created");
    Expect(Storage("pack:lva", "engine") == "nil:nil:nil", "no engine globals and no sim mod globals in a level script");
    Expect(Storage("entry", "level") == "nil:nil", "a sim mod has no wum.level and no level globals");
    Expect(GlobalNil("levelGlobal") && GlobalNil("entryGlobal"), "level script globals stay in its environment");
    Expect(fake::data["Water.Level"].num == 30, "Trigger.Collected handled: water raised to 30");
    const auto turnAt = [&](const LevelRun& r, const std::string& prefix) {
        return std::any_of(r.modLog.begin(), r.modLog.end(), [&](const std::string& s) { return s.rfind(prefix, 0) == 0; });
    };
    Expect(turnAt(a, "pack:lva|1|6|turn 1 r=") && turnAt(a, "pack:lva|1|41|turn 2 r="),
           "sim.turnStarted at the tick after Turn.Started, numbered per match");
    {
        ws::contrib::Info info[16];
        const size_t n = ws::contrib::List(info, 16);
        std::string names;
        for (size_t i = 0; i < n; ++i) names += std::string(info[i].name) + " ";
        Expect(names.find("level.pack.lva.env") != std::string::npos && names.find("level.pack.lva.hash") != std::string::npos &&
                   names.find("mod.entry.env") != std::string::npos,
               "level contributors: " + names);
    }
    CloseLevel();
    Expect(core::LevelDigest().empty(), "no digest after the match");

    LevelRun a2 = RunLevel("Multi.lva", 60);
    CloseLevel();
    Expect(a.modLog == a2.modLog && !a.modLog.empty(), "level A twice: identical mod log (ticks and draws)");

    LevelRun b = RunLevel("Multi.lvb", 5);
    Expect(b.loaded == std::vector<std::string>({"entry", "pack:lvb"}), "level B: only its own script");
    CloseLevel();

    LevelRun twin = RunLevel("Multi.lva.S", 1);
    Expect(twin.loaded == std::vector<std::string>({"entry", "pack:lva"}), "a Survivor twin runs its base level's script");
    CloseLevel();

    core::SetSources({});
    core::SetLevel("Multi.DinerMight");
    Expect(core::SourceCount() == 0, "a vanilla level counts no source");
    LevelRun v = RunLevel("Multi.DinerMight", 50);
    Expect(!v.active && v.loaded.empty() && v.digest.empty() && fake::sent.empty(), "a vanilla level loads no level script");
    CloseLevel();

    LevelRun c = RunLevel("Multi.lvc", 5);
    Expect(c.active && c.loaded == std::vector<std::string>({"pack:pause", "pack:calm"}),
           "the looping and broken scripts are not loaded, the others are");
    const auto has = [&](const std::string& p) {
        return std::any_of(c.modLog.begin(), c.modLog.end(), [&](const std::string& s) { return s.rfind(p, 0) == 0; });
    };
    Expect(has("pack:loop|3|0|level script failed:") && has("pack:syntax|3|0|level script failed:"),
           "the failures are logged against the level script");
    Expect(Storage("pack:pause", "pause") == "nil:denied" && Storage("pack:pause", "sm") == "nil",
           "PauseGame denied and SendMessage nil: " + Storage("pack:pause", "pause"));
    Expect(fake::runState == 1 && fake::halts.empty(), "the match continues");
    CloseLevel();

    core::SetLevelSources({});
    core::SetLevel("");
    melange::simhash::Uninstall();
}

// wum.sim.turn / round across a team elimination, and wum.sim.waterSchedule.
const char kRounds[] = R"(
local s = wum.sim.storage
s.log = ""
local ok = wum.sim.waterSchedule{ startTurn = 2, step = 1, cap = 3, units = "map" }
local nextTurn, cap = wum.sim.waterSchedule()
s.query = tostring(ok) .. ":" .. tostring(nextTurn) .. ":" .. tostring(cap) .. ":" .. wum.sim.turn() .. ":" .. wum.sim.round()
s.bad = tostring(pcall(wum.sim.waterSchedule, { step = 0, cap = 1 })) .. ":" ..
        tostring(pcall(wum.sim.waterSchedule, { step = 1, cap = 1, speed = 2 })) .. ":" ..
        tostring(pcall(wum.sim.waterSchedule, { step = 1 })) .. ":" ..
        tostring(pcall(wum.sim.waterSchedule, { step = 1, cap = 1, units = "feet" })) .. ":" ..
        tostring(pcall(wum.sim.waterSchedule, { step = 1, cap = 1, startTurn = 1.5 }))
wum.events.on("sim.turnStarted", function(ev, turn, round)
  s.log = s.log .. turn .. ":" .. round .. ":" .. wum.sim.turn() .. ":" .. wum.sim.round() .. ":" ..
          wum.sim.getData("Water.Level") .. "|"
  if turn == 6 then s.after = tostring(wum.sim.waterSchedule()) .. ":" .. tostring(wum.sim.waterSchedule(false)) end
end)
)";
const char kFrom[] = R"(
wum.sim.waterSchedule{ startTurn = 1, every = 2, step = 15, cap = 100, from = 50 }
wum.events.on("sim.turnStarted", function(ev, turn)
  wum.sim.storage.log = (wum.sim.storage.log or "") .. turn .. "=" .. wum.sim.getData("Water.Level") .. "|"
end)
)";

void TestTurnsAndWater() {
    melange::simhash::Install(melange::simhash::EnvMode::Changed);
    core::SetSources({});
    core::SetLevelSources({Level("Multi.rnd", "rounds", kRounds), Level("Multi.frm", "from", kFrom)});
    const auto run = [](const char* key, const std::vector<int>& teams) {
        g_modLog.clear();
        fake::runState = 1;
        fake::allowAll = false;
        fake::sent.clear();
        fake::halts.clear();
        fake::data.clear();
        fake::data["Water.Level"] = {2, 0, ""};
        fake::data["CurrentTeamIndex"] = {0, -1, ""};
        fake::L = fake::NewMatchVM();
        core::SetLevel(key);
        core::ContextCreated(fake::L);
        core::Init({}, true);
        for (int team : teams) {
            fake::data["CurrentTeamIndex"].num = static_cast<float>(team);
            core::TurnStarted();
            for (int i = 0; i < 10; ++i) core::Update();
        }
    };
    // Team 1 is gone after turn 2: the round still ends when team 0 comes round again.
    run("Multi.rnd", {0, 1, 2, 0, 2, 0});
    Expect(Storage("pack:rounds", "query") == "true:2:60:0:0", "waterSchedule set and read back: " + Storage("pack:rounds", "query"));
    Expect(Storage("pack:rounds", "bad") == "false:false:false:false:false", "bad schedules raise: " + Storage("pack:rounds", "bad"));
    Expect(Storage("pack:rounds", "log") == "1:1:1:1:0|2:1:2:1:20|3:1:3:1:40|4:2:4:2:60|5:2:5:2:60|6:3:6:3:60|",
           "turns, rounds and water steps (map units, capped): " + Storage("pack:rounds", "log"));
    Expect(Storage("pack:rounds", "after") == "nil:false", "a finished schedule reads nil: " + Storage("pack:rounds", "after"));
    CloseLevel();
    // An unreadable team index counts every turn in round 1.
    run("Multi.rnd", {-1, -1, -1});
    Expect(Storage("pack:rounds", "log") == "1:1:1:1:0|2:1:2:1:20|3:1:3:1:40|", "no team index: one round: " + Storage("pack:rounds", "log"));
    CloseLevel();
    // `from`: the first step sets it, then every second turn adds the step.
    run("Multi.frm", {0, 1, 0, 1, 0, 1, 0, 1});
    Expect(Storage("pack:from", "log") == "1=50|2=50|3=65|4=65|5=80|6=80|7=95|8=95|", "from and every: " + Storage("pack:from", "log"));
    CloseLevel();

    // A clean-room Test: the suppressed level loads only its level script; any other level loads the sim mods too.
    core::SetSources({{"entry", "1.0.0", "@entry/sim.lua", "x = 1"}});
    core::SuppressModsOn("Multi.rnd");
    core::SetLevel("Multi.rnd");
    Expect(core::SourceCount() == 1, "clean room: only the level script counted");
    run("Multi.rnd", {0});
    Expect(melange::simbridge::LoadedMods() == std::vector<std::string>({"pack:rounds"}), "clean room: no sim mod loads");
    Expect(Storage("pack:rounds", "log") == "1:1:1:1:0|", "clean room: the level script runs as before");
    CloseLevel();
    run("Multi.frm", {0});
    Expect(melange::simbridge::LoadedMods() == std::vector<std::string>({"entry", "pack:from"}), "clean room: other levels keep the sim mods");
    CloseLevel();
    core::SuppressModsOn("");
    run("Multi.rnd", {0});
    Expect(melange::simbridge::LoadedMods() == std::vector<std::string>({"entry", "pack:rounds"}), "clean room ended: the sim mods load again");
    CloseLevel();
    core::SetSources({});
    core::SetLevelSources({});
    core::SetLevel("");
    melange::simhash::Uninstall();
}

// wum.sim.worm / worms / land and the anchor against a fake set of worm containers with a toy physics step.
namespace sw = melange::simworms;
struct FakeWorms final : sw::Backend {
    struct Slot {
        bool valid = false;
        sw::WormInfo w{};
    };
    Slot slots[sw::kMaxSlots];
    float land[6] = {-100, 0, -50, 100, 60, 50};
    int writes = 0;
    bool Read(int slot, sw::WormInfo* out) override {
        if (!slots[slot].valid) return false;
        *out = slots[slot].w;
        return true;
    }
    bool Write(int slot, const float pos[3], const float vel[3], uint32_t set, uint32_t clear) override {
        if (!slots[slot].valid) return false;
        ++writes;
        memcpy(slots[slot].w.pos, pos, 12);
        memcpy(slots[slot].w.vel, vel, 12);
        slots[slot].w.flags = (slots[slot].w.flags | set) & ~clear;
        return true;
    }
    bool Land(float out[6]) override {
        memcpy(out, land, sizeof land);
        return true;
    }
    std::vector<std::string> damages;  // "slot:health-amount:show"
    bool refuseDamage = false;
    bool Damage(int slot, uint16_t health, uint16_t amount, bool show) override {
        if (refuseDamage || !slots[slot].valid || slots[slot].w.health != health) return false;
        damages.push_back(std::to_string(slot) + ":" + std::to_string(health) + "-" + std::to_string(amount) +
                          (show ? ":show" : ":quiet"));
        slots[slot].w.health = static_cast<uint16_t>(health - amount);
        return true;
    }
    std::vector<int> kills;
    bool Kill(int slot) override {
        kills.push_back(slot);
        return true;
    }
    bool moveOk = true;
    std::vector<std::string> moves;
    bool SetMove(int slot, uint16_t walk, uint16_t jump) override {
        if (!moveOk) return false;
        moves.push_back(std::to_string(slot) + ":" + std::to_string(walk) + "/" + std::to_string(jump));
        return true;
    }
    void Step() {  // the engine's physics: velocity moves the worm
        for (auto& s : slots)
            for (int i = 0; i < 3; ++i) s.w.pos[i] += s.w.vel[i];
    }
    void Set(int slot, float x, float y, float z, uint8_t team, uint16_t health, uint32_t state, const char* name) {
        Slot& s = slots[slot];
        s.valid = true;
        s.w = sw::WormInfo{};
        s.w.active = true;
        s.w.pos[0] = x, s.w.pos[1] = y, s.w.pos[2] = z;
        s.w.team = team;
        s.w.posInTeam = static_cast<uint8_t>(slot % 4);
        s.w.health = health;
        s.w.state = state;
        s.w.weapon = 1;
        snprintf(s.w.name, sizeof s.w.name, "%s", name);
    }
};

const char kWormMod[] = R"(
local s = wum.sim.storage
local function r(...) local t = {} for i = 1, arg.n do t[i] = tostring(arg[i]) end return table.concat(t, ",") end
local w = wum.sim.worm(1)
s.has = tostring(w ~= nil) .. ":" .. w.slot
s.pos = r(w:pos())
s.vel = r(w:vel())
s.alive = r(w:alive(), wum.sim.worm(2):alive(), wum.sim.worm(3):alive())
s.team = r(w:team())
s.health = r(w:health())
s.name = r(w:name(), w:state(), w:weapon())
s.none = r(wum.sim.worm(9))
s.badSlot = r(wum.sim.worm(1.5))
s.raises = tostring(pcall(wum.sim.worm, "x")) .. "," .. tostring(pcall(wum.sim.worm, "1"))
local list, n = wum.sim.worms()
s.count = n .. ":" .. table.getn(list) .. ":" .. list[1] .. "," .. list[2] .. "," .. list[3] .. "," .. list[4]
s.land = r(wum.sim.land())
s.dead = r(wum.sim.worm(3):anchor(true))
s.anch = r(w:anchor(true))
s.again = r(w:anchor())
s.anchored = r(w:anchored())
s.pin = r(w:pin())
s.other = r(wum.sim.worm(0):anchored())
s.badArg = tostring(pcall(function() return w:anchor(5) end))
s.meta = tostring(getmetatable(w)) .. "," .. tostring((pcall(setmetatable, w, {}))) .. "," .. tostring(getmetatable(wum.sim.worm(0)) == getmetatable(w))
s.dot = tostring((pcall(w.pos))) .. "," .. tostring((pcall(w.pos, {slot = 99}))) .. "," .. r(w.pos({slot = 0}))
s.inputs = ""
wum.events.on("sim.anchorInput", function(name, slot, input, tick)
  s.inputs = s.inputs .. name .. ":" .. slot .. ":" .. input .. ":" .. tick .. "@" .. wum.sim.tick() .. ";"
end)
wum.events.on("tick", function(t)
  if t == 10 then s.pos10 = r(w:pos()) s.vel10 = r(w:vel()) end
  if t == 20 then s.pinned20 = r(w:anchored()) end
  if t == 30 then s.unanchor = r(w:anchor(false)) s.after = r(w:anchored()) end
end)
)";

// Golden bytes of the four worm contributors (melange.wormanchor, wormkill, wormdamage, wormmove) for one fixed 16-slot
// state, captured from the Melange 0.19 code (release-0.19.0 @ 70e00f4) before the 32-slot change. Runs first in main,
// at sim tick 0, so the ticks the ledgers keep are fixed.
uint64_t GoldenFnv(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}
struct GoldenBytes {
    size_t anchor, kill, damage, move;
    uint64_t fAnchor, fKill, fDamage, fMove;
};
void GoldenState(FakeWorms& fake, int slots) {
    for (int s = 0; s < slots; ++s) {
        char name[16];
        snprintf(name, sizeof name, "W%d", s);
        fake.Set(s, 10.f * s, 5.f + s, -3.f * s, static_cast<uint8_t>(s / 4), static_cast<uint16_t>(100 + s), sw::kAmbulatory, name);
    }
    sw::SetBackend(&fake);
    sw::ResetMatch();
    const char* why = nullptr;
    sw::KillOpts quiet;
    quiet.explode = false;
    quiet.throes = 40;
    uint16_t hp = 0;
    bool ok = sw::Anchor(0, true, &why) && sw::Anchor(7, true, &why) && sw::Anchor(15, true, &why) &&
              sw::QueueAnchorInput(7, sw::AnchorInput::Jump) && sw::QueueAnchorInput(15, sw::AnchorInput::Fire) &&
              sw::Kill(3, quiet, &why) && sw::Kill(12, sw::KillOpts{}, &why) && sw::Damage(1, 30, true, &hp, &why) &&
              sw::Damage(15, 5, false, &hp, &why) && sw::Damage(1, 2, false, &hp, &why) && sw::SetMoveScale(4, 500, 700, &why) &&
              sw::SetMoveScale(15, 100, 1000, &why);
    Expect(ok, "golden state set");
}
GoldenBytes GoldenCapture(uint8_t (*buf)[2048]) {
    GoldenBytes g{};
    g.anchor = sw::HashBytes(buf[0], sizeof buf[0]);
    g.kill = sw::KillHashBytes(buf[1], sizeof buf[1]);
    g.damage = sw::DamageHashBytes(buf[2], sizeof buf[2]);
    g.move = sw::MoveHashBytes(buf[3], sizeof buf[3]);
    g.fAnchor = GoldenFnv(buf[0], g.anchor);
    g.fKill = GoldenFnv(buf[1], g.kill);
    g.fDamage = GoldenFnv(buf[2], g.damage);
    g.fMove = GoldenFnv(buf[3], g.move);
    return g;
}

void TestWormsGolden() {
    namespace w32 = melange::teams::w32;
    // The 0.19 bytes: 16 x 14 + 10 (anchors and the input queue), 16 x 10 (kills), 16 x 14 (damage), 16 x 4 (moves).
    const GoldenBytes k19{234, 160, 224, 64, 0x10b354f479f98f2cULL, 0xbfce38c7b2577476ULL, 0x992690cd5b48e16aULL,
                          0x26110aba50ca8f27ULL};
    auto same = [](const GoldenBytes& a, const GoldenBytes& b) {
        return a.anchor == b.anchor && a.kill == b.kill && a.damage == b.damage && a.move == b.move && a.fAnchor == b.fAnchor &&
               a.fKill == b.fKill && a.fDamage == b.fDamage && a.fMove == b.fMove;
    };
    static uint8_t b16[4][2048], f16[4][2048], b32[4][2048];
    for (int pass = 0; pass < 2; ++pass) {
        // pass 0: the stub as the game starts (no 32-worm layer, 16 slots); pass 1: the layer ready, a 16-slot match.
        w32::ForTestsForce(pass == 1, 16);
        FakeWorms fake;
        GoldenState(fake, 32);  // containers in all 32 slots: a 16-slot match must not see 16-31
        const GoldenBytes g = GoldenCapture(pass ? f16 : b16);
        if (getenv("W32_GOLDEN_PRINT"))
            printf("GOLDEN sim %zu %zu %zu %zu %016llx %016llx %016llx %016llx\n", g.anchor, g.kill, g.damage, g.move,
                   static_cast<unsigned long long>(g.fAnchor), static_cast<unsigned long long>(g.fKill),
                   static_cast<unsigned long long>(g.fDamage), static_cast<unsigned long long>(g.fMove));
        Expect(same(g, k19), pass ? "16-slot match with the 32-worm layer ready: the four worm contributors hash 0.19's bytes"
                                  : "16 slots: the four worm contributors hash exactly Melange 0.19's bytes");
        const char* why = nullptr;
        Expect(!sw::Anchor(16, true, &why) && std::string(why) == "no worm" && !sw::Anchored(16) && !sw::Pinned(31),
               "a 16-slot match: slot 16 is no worm, even with a container there");
        sw::ResetMatch();
        sw::SetBackend(nullptr);
    }

    // A 32-slot match: every producer gives 32 records, the first 16 the same bytes as the 16-slot match.
    w32::ForTestsForce(true, 32);
    FakeWorms fake;
    GoldenState(fake, 32);
    const char* why = nullptr;
    sw::KillOpts big;
    big.grave = false;
    big.throes = 300;
    uint16_t hp = 0;
    const bool ok = sw::Anchor(20, true, &why) && sw::Anchor(31, true, &why) && sw::Kill(25, big, &why) &&
                    sw::Damage(31, 7, true, &hp, &why) && hp == 124 && sw::SetMoveScale(16, 250, 900, &why);
    Expect(ok, "slots 16-31 take anchors, kills, damage and move scales in a 32-slot match");
    const GoldenBytes g = GoldenCapture(b32);
    Expect(g.anchor == sw::HashLen(32) && g.kill == sw::KillHashLen(32) && g.damage == sw::DamageHashLen(32) &&
               g.move == sw::MoveHashLen(32) && g.anchor == 458 && g.kill == 320 && g.damage == 448 && g.move == 128,
           "32 slots: 32 records each");
    Expect(memcmp(b32[0], b16[0], 16 * 14) == 0 && memcmp(b32[0] + 32 * 14, b16[0] + 16 * 14, 10) == 0 &&
               memcmp(b32[1], b16[1], 160) == 0 && memcmp(b32[2], b16[2], 224) == 0 && memcmp(b32[3], b16[3], 64) == 0,
           "32 slots: slots 0-15 hash as in the 16-slot match, the input queue tail too");
    uint32_t th = 0, pts = 0;
    uint16_t walk = 0;
    memcpy(&th, b32[1] + 25 * 10 + 2, 4);
    memcpy(&pts, b32[2] + 31 * 14, 4);
    memcpy(&walk, b32[3] + 16 * 4, 2);
    Expect(b32[0][20 * 14] == 1 && b32[0][31 * 14 + 1] == 1 && b32[1][25 * 10] == 1 && b32[1][25 * 10 + 1] == 1 && th == 300 &&
               pts == 7 && walk == 250,
           "32 slots: slots 16-31 are hashed (anchor 20 and 31, kill 25, damage 31, move 16)");
    Expect(sw::HashBytes(b32[0], sw::HashLen(16)) == 0 && sw::KillHashBytes(b32[1], sw::KillHashLen(16)) == 0 &&
               sw::DamageHashBytes(b32[2], sw::DamageHashLen(31)) == 0 && sw::MoveHashBytes(b32[3], sw::MoveHashLen(32) - 1) == 0,
           "32 slots: a buffer sized for 16 is refused");
    Expect(sw::AnchoredCount() == 5 && sw::AnyKillPending() && sw::AnyMoveScaled(), "32 slots: the counters see 16-31");
    Expect(!sw::Anchor(32, true, &why) && std::string(why) == "no worm", "slot 32 is no worm");
    sw::ResetMatch();
    Expect(sw::AnchoredCount() == 0 && !sw::Anchored(31) && !sw::KillPending(25, nullptr) && !sw::AnyMoveScaled(),
           "ResetMatch clears slots 16-31 too");
    sw::SetBackend(nullptr);
    w32::ForTestsForce(false, 16);
}

// wum.sim.slots(), wum.sim.worm and wum.sim.worms over 16 and 32 slots (Melange 0.20).
const char kSlotsMod[] = R"(
local s = wum.sim.storage
local function r(...) local t = {} for i = 1, arg.n do t[i] = tostring(arg[i]) end return table.concat(t, ",") end
s.slots = r(wum.sim.slots())
local w = wum.sim.worm(31)
s.w31 = w and (w.slot .. ":" .. w:name() .. ":" .. r(w:team())) or r(wum.sim.worm(31))
s.w32 = r(wum.sim.worm(32))
local list, n = wum.sim.worms()
s.count = n .. ":" .. list[n]
s.anch = w and r(w:anchor(true), w:anchored()) or "-"
local ok, e = pcall(wum.sim.worm, "x")
s.err = tostring(e)
)";

void TestWormSlots() {
    namespace w32 = melange::teams::w32;
    for (int slots : {16, 32}) {
        w32::ForTestsForce(true, slots);
        FakeWorms fake;
        for (int i = 0; i < 32; ++i) fake.Set(i, 1.f * i, 2, 3, static_cast<uint8_t>(i / 8), 100, sw::kAmbulatory, ("S" + std::to_string(i)).c_str());
        sw::SetBackend(&fake);
        sw::AddSimFunctions();  // already added by TestWorms: refused as a duplicate, still registered
        g_modLog.clear();
        fake::runState = 1;
        fake::allowAll = false;
        fake::L = fake::NewMatchVM();
        core::SetSources({{"slots", "1.0.0", "@slots/sim.lua", kSlotsMod}});
        core::ContextCreated(fake::L);
        Expect(core::Init({"GameLogic.Turn.Ended"}, true), "slots mod loaded");
        const std::string tag = " (" + std::to_string(slots) + " slots)";
        if (slots == 16) {
            Expect(Storage("slots", "slots") == "16", "wum.sim.slots() is 16" + tag);
            Expect(Storage("slots", "w31") == "nil,no worm" && Storage("slots", "w32") == "nil,no worm", "worm 31 is no worm" + tag);
            Expect(Storage("slots", "count") == "16:15", "wum.sim.worms lists 0-15: " + Storage("slots", "count"));
            Expect(Storage("slots", "err").find("(0 to 15)") != std::string::npos, "the error names 0 to 15: " + Storage("slots", "err"));
        } else {
            Expect(Storage("slots", "slots") == "32", "wum.sim.slots() is 32" + tag);
            Expect(Storage("slots", "w31") == "31:S31:3,3", "worm 31 reads its container: " + Storage("slots", "w31"));
            Expect(Storage("slots", "w32") == "nil,no worm", "worm 32 is no worm" + tag);
            Expect(Storage("slots", "count") == "32:31", "wum.sim.worms lists 0-31: " + Storage("slots", "count"));
            Expect(Storage("slots", "anch") == "true,true,true" && sw::Anchored(31), "worm 31 anchors: " + Storage("slots", "anch"));
            Expect(Storage("slots", "err").find("(0 to 31)") != std::string::npos, "the error names 0 to 31: " + Storage("slots", "err"));
        }
        core::ContextClosing(fake::L);
        lua_close(fake::L);
        fake::L = nullptr;
        sw::ResetMatch();
        sw::SetBackend(nullptr);
        core::SetSources({});
    }
    w32::ForTestsForce(false, 16);
}

void TestWorms() {
    FakeWorms fake;
    fake.Set(0, 10, 20, 30, 0, 100, sw::kAmbulatory, "Zero");
    fake.Set(1, 1, 2, 3, 2, 77, sw::kAmbulatory, "One");
    fake.Set(2, 4, 5, 6, 1, 0, sw::kAmbulatory, "Dying");
    fake.Set(3, 7, 8, 9, 3, 50, sw::kDeathThroes, "Dead");
    fake.slots[1].w.vel[0] = 1;  // drifts one unit per tick until anchored
    sw::SetBackend(&fake);
    std::vector<std::string> events;
    sw::SetAnchorObserver([](int slot, bool on, bool released, void* u) {
        static_cast<std::vector<std::string>*>(u)->push_back(std::to_string(slot) + (on ? ":on" : released ? ":released" : ":off"));
    }, &events);
    Expect(sw::AddSimFunctions(), "wum.sim.worm, worms and land added");

    g_modLog.clear();
    fake::runState = 1;
    fake::allowAll = false;
    fake::sent.clear();
    fake::halts.clear();
    fake::data.clear();
    fake::L = fake::NewMatchVM();
    core::SetSources({{"worms", "1.0.0", "@worms/sim.lua", kWormMod}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), "worm mod loaded");
    // WormAnchor's tick hook: re-pin, then raise the queued anchor inputs.
    const int th = melange::sim::AddTickHook([](uint32_t, void*) {
        sw::RepinAll();
        sw::DispatchAnchorInputs();
    }, nullptr, 10);

    Expect(Storage("worms", "has") == "true:1", "wum.sim.worm(1) is a table with its slot: " + Storage("worms", "has"));
    Expect(Storage("worms", "pos") == "1,2,3" && Storage("worms", "vel") == "1,0,0", "pos and vel read the container");
    Expect(Storage("worms", "alive") == "true,false,false", "alive: health 0 and DeathThroes are not alive: " + Storage("worms", "alive"));
    Expect(Storage("worms", "team") == "2,1" && Storage("worms", "health") == "77", "team, posInTeam and health");
    Expect(Storage("worms", "name") == "One,0,1", "name, state and weapon: " + Storage("worms", "name"));
    Expect(Storage("worms", "none") == "nil,no worm" && Storage("worms", "badSlot") == "nil,no worm", "an empty or fractional slot is nil, reason");
    Expect(Storage("worms", "raises") == "false,false", "a non-number slot raises, a numeric string too: " + Storage("worms", "raises"));
    Expect(Storage("worms", "count") == "4:4:0,1,2,3", "wum.sim.worms lists the slots with a container: " + Storage("worms", "count"));
    Expect(Storage("worms", "land") == "-100,0,-50,100,60,50", "wum.sim.land: " + Storage("worms", "land"));
    Expect(Storage("worms", "dead") == "nil,dead", "anchoring a dead worm is refused: " + Storage("worms", "dead"));
    Expect(Storage("worms", "anch") == "true" && Storage("worms", "again") == "true", "anchor(true) twice keeps the first pin");
    Expect(Storage("worms", "anchored") == "true,true" && Storage("worms", "pin") == "1,2,3", "anchored, pinned and the pin");
    Expect(Storage("worms", "other") == "false,false", "another worm is not anchored");
    Expect(Storage("worms", "badArg") == "false", "anchor(5) raises");
    Expect(Storage("worms", "meta") == "worm,false,true", "shared, locked method table: " + Storage("worms", "meta"));
    Expect(Storage("worms", "dot") == "false,false,10,20,30", "w.pos() and a bad self raise; any {slot=} table works: " + Storage("worms", "dot"));
    Expect(fake.slots[1].w.flags == sw::kNailFlags && fake.slots[1].w.vel[0] == 0, "anchor pins at once: nail flags set, velocity zeroed");
    Expect(events == std::vector<std::string>({"1:on"}), "observer: one anchor");

    uint8_t h1[sw::kHashBytes], h2[sw::kHashBytes];
    Expect(sw::HashBytes(h1, sizeof h1) == sw::AnchorHashLen(16) && sw::HashBytes(h2, sizeof h2) == sw::AnchorHashLen(16) &&
               memcmp(h1, h2, sw::AnchorHashLen(16)) == 0 && h1[14 * 1] == 1 && h1[14 * 1 + 1] == 1 && h1[0] == 0,
           "hash bytes: per slot anchored, pinned and the pin, deterministic; no anchor input yet: the 0.17 length");
    Expect(sw::HashBytes(h1, 10) == 0 && sw::HashBytes(h1, sw::HashLen(16) - 1) == 0, "hash bytes refuse a short buffer");

    // Each tick: the engine's physics step, the entity hook's post-step re-pin, then the script service's Update
    // (where the mod's tick handler reads) with the sim tick hook's RepinAll after it.
    for (int i = 1; i <= 15; ++i) {
        fake.slots[1].w.vel[0] = 1;  // an explosion keeps pushing
        fake.slots[0].w.vel[0] = 1;
        fake.Step();
        sw::RepinAll();
        core::Update();
    }
    Expect(Storage("worms", "pos10") == "1,2,3" && Storage("worms", "vel10") == "0,0,0",
           "an anchored worm stays on its pin with zero velocity: " + Storage("worms", "pos10"));
    Expect(fake.slots[0].w.pos[0] == 25, "an unanchored worm moved 15 units");
    Expect(Storage("worms", "inputs") == "" && sw::AnchorInputCount() == 0, "no anchor input yet");

    // sim.anchorInput: presses the input hook swallowed for the pinned worm are raised at the next tick hook, with the
    // tick they were swallowed at, in queue order. A free worm, None and an empty slot queue nothing.
    using AI = sw::AnchorInput;
    const uint32_t t15 = melange::sim::Tick();
    Expect(sw::QueueAnchorInput(1, AI::Jump), "a jump of the pinned worm is queued");
    Expect(!sw::QueueAnchorInput(0, AI::Jump) && !sw::QueueAnchorInput(1, AI::None) && !sw::QueueAnchorInput(7, AI::Jump) &&
               !sw::QueueAnchorInput(-1, AI::Jump) && !sw::QueueAnchorInput(16, AI::Back),
           "a free worm, None, an empty or out-of-range slot queue nothing");
    {
        uint8_t q1[sw::kHashBytes];
        const size_t n = sw::HashBytes(q1, sizeof q1);
        uint16_t pending = 0;
        uint32_t total = 0;
        memcpy(&pending, q1 + sw::AnchorHashLen(16), 2);
        memcpy(&total, q1 + sw::AnchorHashLen(16) + 2, 4);
        Expect(n == sw::HashLen(16) && pending == 1 && total == 1 && memcmp(q1, h1, sw::AnchorHashLen(16)) == 0,
               "hash bytes: once an input is queued the queue follows the anchor set (1 pending, 1 this match)");
    }
    Expect(Storage("worms", "inputs") == "", "nothing raised inside the input hook");
    core::Update();
    const std::string want1 = "sim.anchorInput:1:jump:" + std::to_string(t15) + "@" + std::to_string(t15 + 1) + ";";
    Expect(Storage("worms", "inputs") == want1, "sim.anchorInput(name, slot, input, tick) at the next tick: " + Storage("worms", "inputs"));
    Expect(sw::DispatchAnchorInputs() == 0, "the queue is empty after the tick hook");
    Expect(sw::QueueAnchorInput(1, AI::Backflip) && sw::QueueAnchorInput(1, AI::Forward) && sw::QueueAnchorInput(1, AI::Back),
           "backflip, forward and back queued in one tick");
    core::Update();
    const std::string t16 = std::to_string(t15 + 1), at17 = "@" + std::to_string(t15 + 2) + ";";
    Expect(Storage("worms", "inputs") == want1 + "sim.anchorInput:1:backflip:" + t16 + at17 + "sim.anchorInput:1:forward:" + t16 +
                                             at17 + "sim.anchorInput:1:back:" + t16 + at17,
           "raised in queue order with their swallow tick: " + Storage("worms", "inputs"));
    Expect(sw::AnchorInputCount() == 4, "4 anchor inputs this match");
    {
        // The fold covers slot, input and tick, in queue order: a recomputed FNV-1a matches.
        uint8_t f1[sw::kHashBytes];
        uint32_t fold = 2166136261u;
        auto add = [&fold](uint8_t slot, uint8_t in, uint32_t tick) {
            const uint8_t b[6] = {slot, in, static_cast<uint8_t>(tick), static_cast<uint8_t>(tick >> 8),
                                  static_cast<uint8_t>(tick >> 16), static_cast<uint8_t>(tick >> 24)};
            for (uint8_t c : b) fold = (fold ^ c) * 16777619u;
        };
        add(1, 1, t15);
        add(1, 2, t15 + 1);
        add(1, 3, t15 + 1);
        add(1, 4, t15 + 1);
        uint16_t pending = 9;
        uint32_t total = 0, got = 0;
        const size_t n = sw::HashBytes(f1, sizeof f1);
        memcpy(&pending, f1 + sw::AnchorHashLen(16), 2);
        memcpy(&total, f1 + sw::AnchorHashLen(16) + 2, 4);
        memcpy(&got, f1 + sw::AnchorHashLen(16) + 6, 4);
        Expect(n == sw::HashLen(16) && pending == 0 && total == 4 && got == fold,
               "hash bytes: 0 pending, 4 this match, the FNV-1a fold of slot, input and tick");
    }
    // A fire press the anchor lets through (the worm attacks) is raised as "fire" (fx-st: Weapon.Fired comes only once a
    // weapon is done, after both shotgun shots).
    Expect(std::string(sw::AnchorInputName(AI::Fire)) == "fire", "AnchorInputName(Fire) is \"fire\"");
    Expect(sw::QueueAnchorInput(1, AI::Fire), "a fire press of the pinned worm is queued");
    core::Update();
    const std::string at18 = "@" + std::to_string(t15 + 3) + ";";
    Expect(Storage("worms", "inputs") == want1 + "sim.anchorInput:1:backflip:" + t16 + at17 + "sim.anchorInput:1:forward:" + t16 +
                                             at17 + "sim.anchorInput:1:back:" + t16 + at17 + "sim.anchorInput:1:fire:" +
                                             std::to_string(t15 + 2) + at18,
           "fire raised at the next tick: " + Storage("worms", "inputs"));
    for (int i = 0; i < sw::kAnchorInputCap + 4; ++i) sw::QueueAnchorInput(1, AI::Jump);
    Expect(sw::AnchorInputCount() == 5 + sw::kAnchorInputCap, "the queue holds 16 presses a tick, the rest are dropped");
    Expect(sw::DispatchAnchorInputs() == sw::kAnchorInputCap, "16 raised");
    Expect(melange::simbridge::EvalMatch("mods.worms.wum.sim.storage.inputs = ''").ok, "console clears the record");
    Expect(fake.slots[1].w.pos[0] == 1 && fake.slots[1].w.flags == sw::kNailFlags, "the fake physics could not move the anchored worm");

    fake.slots[1].w.state = sw::kDrownFloat;  // the engine's drowning check saw the pinned worm under water
    for (int i = 16; i <= 25; ++i) {
        fake.slots[1].w.vel[0] = 1;
        fake.Step();
        sw::RepinAll();
        core::Update();
    }
    Expect(Storage("worms", "pinned20") == "true,false", "the pin is released once the worm drowns, the anchor stays: " + Storage("worms", "pinned20"));
    Expect(fake.slots[1].w.pos[0] > 1, "a released worm follows the engine again (it sinks)");
    Expect(events == std::vector<std::string>({"1:on", "1:released"}), "observer: the release");
    Expect(!sw::QueueAnchorInput(1, sw::AnchorInput::Jump), "a released (drowning) worm queues no anchor input");

    for (int i = 26; i <= 35; ++i) core::Update();
    Expect(Storage("worms", "unanchor") == "true" && Storage("worms", "after") == "false,false", "anchor(false) clears");
    Expect(fake.slots[1].w.flags == 0, "anchor(false) clears the nail flags");
    Expect(events == std::vector<std::string>({"1:on", "1:released", "1:off"}), "observer: the clear");
    Expect(sw::AnchoredCount() == 0, "no anchors left");

    // A second anchor on another worm, then the match closes: everything is forgotten.
    const char* why = nullptr;
    Expect(sw::Anchor(0, true, &why) && sw::AnchoredCount() == 1, "C++ Anchor on slot 0");
    Expect(!sw::Anchor(7, true, &why) && std::string(why) == "no worm", "C++ Anchor on an empty slot: no worm");
    Expect(sw::QueueAnchorInput(0, sw::AnchorInput::Back), "an input queued just before the match closes");
    sw::ResetMatch();
    Expect(sw::AnchoredCount() == 0 && !sw::Anchored(0), "ResetMatch forgets the anchors");
    Expect(sw::AnchorInputCount() == 0 && sw::DispatchAnchorInputs() == 0 && sw::HashBytes(h1, sizeof h1) == sw::AnchorHashLen(16),
           "ResetMatch forgets the queued inputs and the count: the 0.17 hash length again");
    melange::sim::RemoveTickHook(th);
    Expect(lua_gettop(fake::L) == 0 && fake::runState == 1 && fake::halts.empty(), "stack balanced, match running");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;

    sw::SetBackend(nullptr);
    sw::SetAnchorObserver(nullptr, nullptr);
    Expect(!sw::Anchor(1, true, &why) && std::string(why) == "unavailable", "no backend: unavailable");
    core::SetSources({});
}

// worm:moveScale against the fake backend: the scales are permille integers, set only by sim calls, hashed, and reset
// with the match. (The engine side, the swap around the worm's Update, is checked in game.)
const char kMoveMod[] = R"(
local s = wum.sim.storage
local function pm(...) local t = {} for i = 1, arg.n do
  if type(arg[i]) == "number" then t[i] = tostring(math.floor(arg[i] * 1000 + 0.5)) else t[i] = tostring(arg[i]) end
end return table.concat(t, ",") end
local w = wum.sim.worm(1)
s.get0 = pm(w:moveScale())
s.set = pm(w:moveScale(0.35, 0.6))
s.get1 = pm(w:moveScale())
s.walkOnly = pm(w:moveScale(0.5))
s.jumpOnly = pm(w:moveScale(nil, 0.3))
s.edges = pm(wum.sim.worm(2):moveScale(0.1, 1))
s.other = pm(wum.sim.worm(0):moveScale())
s.lo = tostring((pcall(function() return w:moveScale(0.05) end)))
s.hi = tostring((pcall(function() return w:moveScale(1.5) end)))
s.str = tostring((pcall(function() return w:moveScale("0.5") end)))
s.badJump = tostring((pcall(function() return w:moveScale(0.5, true) end)))
s.after = pm(w:moveScale())
s.dot = tostring((pcall(w.moveScale)))
wum.events.on("tick", function(t)
  if t == 5 then s.t5 = pm(w:moveScale(1, 1)) end
end)
)";

void TestMoveScale() {
    Expect(sw::MovePermille(0.35f) == 350 && sw::MovePermille(0.6f) == 600 && sw::MovePermille(1.0f) == 1000 &&
               sw::MovePermille(0.1f) == 100 && sw::MovePermille(0.0996f) == 100,
           "MovePermille rounds to the nearest permille");
    Expect(sw::MovePermille(0.09f) == 0 && sw::MovePermille(1.01f) == 0 && sw::MovePermille(-0.5f) == 0 &&
               sw::MovePermille(std::nanf("")) == 0,
           "MovePermille refuses scales outside 0.1..1");
    Expect(sw::JumpSpeedFactor(1000) == 1.0f && std::fabs(sw::JumpSpeedFactor(600) - 0.7745967f) < 1e-6f &&
               std::fabs(sw::JumpSpeedFactor(250) - 0.5f) < 1e-7f,
           "the jump launch factor is sqrt(jump): height and length both scale by jump");

    FakeWorms fake;
    fake.Set(0, 10, 20, 30, 0, 100, sw::kAmbulatory, "Zero");
    fake.Set(1, 1, 2, 3, 2, 77, sw::kAmbulatory, "One");
    fake.Set(2, 4, 5, 6, 1, 100, sw::kAmbulatory, "Two");
    sw::SetBackend(&fake);
    sw::ResetMatch();  // the worm functions are still registered from TestWorms

    g_modLog.clear();
    fake::runState = 1;
    fake::allowAll = false;
    fake::sent.clear();
    fake::halts.clear();
    fake::data.clear();
    fake::L = fake::NewMatchVM();
    core::SetSources({{"mover", "1.0.0", "@mover/sim.lua", kMoveMod}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), "move mod loaded");

    Expect(Storage("mover", "get0") == "1000,1000", "an unscaled worm reads 1, 1: " + Storage("mover", "get0"));
    Expect(Storage("mover", "set") == "350,600" && Storage("mover", "get1") == "350,600",
           "moveScale(0.35, 0.6) sets and returns the scales: " + Storage("mover", "set"));
    Expect(Storage("mover", "walkOnly") == "500,600", "moveScale(walk) keeps the jump: " + Storage("mover", "walkOnly"));
    Expect(Storage("mover", "jumpOnly") == "500,300", "moveScale(nil, jump) keeps the walk: " + Storage("mover", "jumpOnly"));
    Expect(Storage("mover", "edges") == "100,1000", "0.1 and 1 are allowed: " + Storage("mover", "edges"));
    Expect(Storage("mover", "other") == "1000,1000", "another worm is not scaled");
    Expect(Storage("mover", "lo") == "false" && Storage("mover", "hi") == "false" && Storage("mover", "str") == "false" &&
               Storage("mover", "badJump") == "false" && Storage("mover", "dot") == "false",
           "out-of-range, non-number and self-less calls raise");
    Expect(Storage("mover", "after") == "500,300", "a raised call changes nothing: " + Storage("mover", "after"));
    Expect(fake.moves == std::vector<std::string>({"1:350/600", "1:500/600", "1:500/300", "2:100/1000"}),
           "the backend is told every new scale");

    uint16_t wk = 0, jp = 0;
    Expect(sw::MoveScaleOf(1, &wk, &jp) && wk == 500 && jp == 300, "MoveScaleOf: slot 1 is scaled");
    Expect(!sw::MoveScaleOf(0, &wk, &jp) && wk == 1000 && jp == 1000, "MoveScaleOf: slot 0 is vanilla");
    Expect(!sw::MoveScaleOf(-1, &wk, &jp) && !sw::MoveScaleOf(16, &wk, &jp) && sw::AnyMoveScaled(), "bad slots are vanilla");

    uint8_t h1[sw::kMoveHashBytes], h2[sw::kMoveHashBytes];
    Expect(sw::MoveHashBytes(h1, sizeof h1) == sw::MoveHashLen(16) && sw::MoveHashBytes(h2, sizeof h2) == sw::MoveHashLen(16) &&
               memcmp(h1, h2, sw::MoveHashLen(16)) == 0 && h1[4] == (500 & 0xff) && h1[5] == (500 >> 8) && h1[6] == (300 & 0xff) &&
               h1[7] == (300 >> 8) && h1[0] == (1000 & 0xff) && h1[1] == (1000 >> 8),
           "hash bytes: per slot walk and jump, little-endian, deterministic");
    Expect(sw::MoveHashBytes(h1, 10) == 0, "hash bytes refuse a short buffer");

    const char* why = nullptr;
    Expect(!sw::SetMoveScale(9, 500, 500, &why) && std::string(why) == "no worm", "an empty slot: no worm");
    Expect(!sw::SetMoveScale(1, 99, 500, &why) && std::string(why) == "bad scale", "C++ range check");
    fake.moveOk = false;
    Expect(!sw::SetMoveScale(0, 500, 500, &why) && std::string(why) == "unavailable" && !sw::MoveScaleOf(0, nullptr, nullptr),
           "an engine without the move route: unavailable, nothing stored");
    fake.moveOk = true;

    for (int i = 1; i <= 6; ++i) core::Update();
    Expect(Storage("mover", "t5") == "1000,1000" && !sw::MoveScaleOf(1, nullptr, nullptr), "moveScale(1, 1) restores vanilla");
    Expect(sw::AnyMoveScaled(), "slot 2 is still scaled");
    sw::ResetMatch();
    Expect(!sw::AnyMoveScaled(), "ResetMatch forgets the move scales");
    Expect(lua_gettop(fake::L) == 0 && fake::runState == 1 && fake::halts.empty(), "stack balanced, match running");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;

    sw::SetBackend(nullptr);
    Expect(!sw::SetMoveScale(1, 500, 500, &why) && std::string(why) == "unavailable", "no backend: unavailable");
    core::SetSources({});
}

// The turn-start hold against the shape of the game's own stdlib.lub: Turn.Ended -> TurnEnded -> CheckOneTeamVictory
// -> StartTurn, with StartTurn the wrapped global.
const char kGameTurns[] = R"(
starts = 0
turnEnds = 0
boom = false
function StartTurn() if boom then error("boom") end starts = starts + 1 SendMessage("GameLogic.Turn.Started") end
function CheckOneTeamVictory() StartTurn() end
function TurnEnded() CheckOneTeamVictory() end
function DoPostActivity() turnEnds = turnEnds + 1 SendMessage("GameLogic.Turn.Ended") TurnEnded() end
)";

const char kHolder[] = R"(
local s = wum.sim.storage
s.events = {}
s.ticks = 20
s.arm = true
wum.events.on("GameLogic.Turn.Ended", function()
  if s.arm then s.armed = tostring(wum.sim.holdTurn(s.ticks)) end
end)
wum.events.on("sim.turnHold", function(name, ticks)
  local rem, armed = wum.sim.turnHold()
  table.insert(s.events, "hold:" .. ticks .. "@" .. wum.sim.tick() .. ":" .. rem .. "/" .. armed)
end)
wum.events.on("sim.turnHoldEnd", function(name, held)
  table.insert(s.events, "end:" .. held .. "@" .. wum.sim.tick())
end)
s.bad1 = tostring(pcall(wum.sim.holdTurn, 0))
s.bad2 = tostring(pcall(wum.sim.holdTurn, 3001))
s.bad3 = tostring(pcall(wum.sim.holdTurn, 2.5))
s.bad4 = tostring(pcall(wum.sim.holdTurn, "x"))
s.bad5 = tostring(pcall(wum.sim.holdTurn, "50"))
s.rel0 = tostring(wum.sim.releaseTurn())
local r, a = wum.sim.turnHold()
s.idle = r .. "/" .. a
)";

std::vector<std::string> g_holdNotes;
void HoldNote(const melange::turnhold::Event& e, void*) {
    g_holdNotes.push_back(std::string(e.begin ? "begin:" : "end:") + std::to_string(e.ticks) + "@" + std::to_string(e.tick) +
                          ":" + std::to_string(e.roundMsLeft));
}

double HoldGlobal(const char* name) {
    lua_pushstring(fake::L, name);
    lua_rawget(fake::L, LUA_GLOBALSINDEX);
    const double v = lua_tonumber(fake::L, -1);
    lua_pop(fake::L, 1);
    return v;
}

// Calls a global of the "game script" the way the engine's CallGlobal does (pcall, no arguments); the error text or "".
std::string HoldCall(const char* name) {
    lua_pushstring(fake::L, name);
    lua_rawget(fake::L, LUA_GLOBALSINDEX);
    if (lua_pcall(fake::L, 0, 0, 0) == 0) return "";
    std::string err = lua_tostring(fake::L, -1) ? lua_tostring(fake::L, -1) : "?";
    lua_pop(fake::L, 1);
    return err;
}

std::string SentFrom(size_t i) {
    std::string out;
    for (size_t k = i; k < fake::sent.size(); ++k) out += fake::sent[k] + ";";
    return out;
}

lua_State* HoldMatch() {
    fake::data = {{"RoundTimeRemaining", {0, 290000, ""}}, {"FCS.GameOver", {0, 0, ""}}};
    fake::sent.clear();
    fake::halts.clear();
    fake::runState = 1;
    fake::allowAll = false;
    fake::L = fake::NewMatchVM();
    luaL_loadbuffer(fake::L, kGameTurns, sizeof kGameTurns - 1, "=stdlib");
    lua_pcall(fake::L, 0, 0, 0);
    lua_settop(fake::L, 0);
    core::SetSources({{"holder", "1.0.0", "@holder/sim/main.lua", kHolder}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended", "GameLogic.Turn.Started"}, true), "turn hold: holder loaded");
    return fake::L;
}

void HoldClose() {
    g_log.clear();
    core::ContextClosing(fake::L);
    Expect(Logged(" 0 refs left"), "turn hold: the wrapper's ref is dropped at match end");
    lua_close(fake::L);
    fake::L = nullptr;
}

void TestTurnHold() {
    using melange::sim::GetTurnHold;
    melange::turnhold::Init();
    melange::turnhold::SetNotify(&HoldNote, nullptr);
    g_holdNotes.clear();
    lua_State* S = HoldMatch();
    Expect(Storage("holder", "bad1").rfind("false", 0) == 0 && Storage("holder", "bad2").rfind("false", 0) == 0 &&
               Storage("holder", "bad3").rfind("false", 0) == 0 && Storage("holder", "bad4").rfind("false", 0) == 0 &&
               Storage("holder", "bad5").rfind("false", 0) == 0,
           "holdTurn refuses 0, 3001, 2.5, a string and a numeric string: " + Storage("holder", "bad5"));
    Expect(Storage("holder", "rel0") == "false" && Storage("holder", "idle") == "0/0", "nothing to release at the start");
    Expect(!GetTurnHold().holding && GetTurnHold().armed == 0, "GetTurnHold idle");

    // 1. A turn end arms the hold; StartTurn is deferred; the round clock is paused; the release starts the turn.
    size_t mark = fake::sent.size();
    Expect(HoldCall("DoPostActivity").empty(), "turn end 1 runs");
    Expect(HoldGlobal("starts") == 0 && Storage("holder", "armed") == "true", "StartTurn deferred by the armed hold");
    Expect(SentFrom(mark) == "GameLogic.Turn.Ended;GameLogic.RoundTime.Pause;", "round clock paused right after Turn.Ended: " + SentFrom(mark));
    Expect(Storage("holder", "events") == "{1=hold:20@0:20/0;}", "sim.turnHold delivered with the ticks: " + Storage("holder", "events"));
    auto h = GetTurnHold();
    Expect(h.holding && h.remaining == 20 && h.total == 20 && h.since == 0 && h.armed == 0, "GetTurnHold during the hold");
    {
        uint8_t hb[melange::turnhold::kHashBytes], hb2[melange::turnhold::kHashBytes];
        uint32_t w[3];
        Expect(melange::turnhold::HashBytes(hb, sizeof hb) == sizeof hb && melange::turnhold::HashBytes(hb2, sizeof hb2) == sizeof hb2 &&
                   memcmp(hb, hb2, sizeof hb) == 0 && melange::turnhold::HashBytes(hb, 4) == 0,
               "hold hash bytes: deterministic, short buffer refused");
        memcpy(w, hb, sizeof w);
        Expect(w[0] == 0 && w[1] == 1 && w[2] == 20 && hb[sizeof hb - 1] == 1, "hold hash bytes: not armed, holding, 20 left, paused");
    }
    for (int i = 0; i < 19; ++i) core::Update();
    Expect(HoldGlobal("starts") == 0 && GetTurnHold().remaining == 1, "still held after 19 ticks");
    mark = fake::sent.size();
    core::Update();
    Expect(HoldGlobal("starts") == 1, "the turn starts at the 20th tick");
    Expect(SentFrom(mark) == "GameLogic.RoundTime.Resume;GameLogic.Turn.Started;", "round clock resumed before the turn starts: " + SentFrom(mark));
    Expect(Storage("holder", "events") == "{1=hold:20@0:20/0;2=end:20@20;}", "sim.turnHoldEnd before StartTurn: " + Storage("holder", "events"));
    h = GetTurnHold();
    Expect(!h.holding && h.holds == 1, "GetTurnHold after the release");
    Expect(g_holdNotes == std::vector<std::string>({"begin:20@0:290000", "end:20@20:290000"}), "client notifications: " + (g_holdNotes.empty() ? "" : g_holdNotes[0]));
    Expect(lua_gettop(S) == 0 && fake::runState == 1 && fake::halts.empty(), "stack balanced, script running");

    // 2. A second turn end during the hold: the extra StartTurn is swallowed and one turn starts.
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 1, "turn end 2 deferred");
    for (int i = 0; i < 5; ++i) core::Update();
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 1, "turn end 3 during the hold swallowed");
    Expect(GetTurnHold().remaining == 20 && GetTurnHold().total == 25, "holdTurn during a hold sets the remaining ticks");
    for (int i = 0; i < 20; ++i) core::Update();
    Expect(HoldGlobal("starts") == 2 && GetTurnHold().holds == 2, "exactly one turn started after two turn ends: " + std::to_string(HoldGlobal("starts")));

    // 3. releaseTurn ends an active hold at the end of the tick.
    auto e = melange::simbridge::EvalMatch("mods.holder.wum.sim.storage.ticks = 100");
    Expect(e.ok, "console sets the holder's ticks");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 2, "turn end 4 deferred 100 ticks");
    core::Update();
    core::Update();
    e = melange::simbridge::EvalMatch("return mods.holder.wum.sim.releaseTurn()");
    Expect(e.ok && e.text == "true", "releaseTurn returns true on an active hold: " + e.text);
    Expect(HoldGlobal("starts") == 2, "release takes effect at the tick, not inside the call");
    core::Update();
    Expect(HoldGlobal("starts") == 3, "released early: the turn started");
    e = melange::simbridge::EvalMatch("return mods.holder.wum.sim.releaseTurn()");
    Expect(e.ok && e.text == "false", "releaseTurn with nothing to release returns false");

    // 4. releaseTurn cancels an armed hold before the turn end comes.
    e = melange::simbridge::EvalMatch("return mods.holder.wum.sim.holdTurn(50), mods.holder.wum.sim.turnHold()");
    Expect(e.ok && e.text == "true\t0\t50", "a hold armed outside a turn end: " + e.text);
    e = melange::simbridge::EvalMatch("return mods.holder.wum.sim.releaseTurn(), mods.holder.wum.sim.turnHold()");
    Expect(e.ok && e.text == "true\t0\t0", "releaseTurn cancels the armed hold: " + e.text);

    // 5. Without a hold, StartTurn passes straight through, and its errors reach the caller unchanged.
    Expect(melange::simbridge::EvalMatch("mods.holder.wum.sim.storage.arm = false").ok, "console turns arming off");
    mark = fake::sent.size();
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 4, "no hold: the turn starts at once");
    Expect(SentFrom(mark) == "GameLogic.Turn.Ended;GameLogic.Turn.Started;", "no hold: nothing paused: " + SentFrom(mark));
    lua_pushstring(S, "boom");
    lua_pushboolean(S, 1);
    lua_rawset(S, LUA_GLOBALSINDEX);
    const std::string err = HoldCall("DoPostActivity");
    Expect(err.find("boom") != std::string::npos && HoldGlobal("starts") == 4, "StartTurn's error propagates through the wrapper: " + err);
    lua_pushstring(S, "boom");
    lua_pushboolean(S, 0);
    lua_rawset(S, LUA_GLOBALSINDEX);

    // 6. The round ends during the hold: the deferred StartTurn is dropped, the clock still resumes.
    Expect(melange::simbridge::EvalMatch("mods.holder.wum.sim.storage.arm = true mods.holder.wum.sim.storage.ticks = 5").ok, "console re-arms");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 4, "turn end deferred 5 ticks");
    fake::data["FCS.GameOver"].num = 1;
    mark = fake::sent.size();
    for (int i = 0; i < 5; ++i) core::Update();
    Expect(HoldGlobal("starts") == 4 && !GetTurnHold().holding, "game over during the hold: StartTurn skipped");
    Expect(SentFrom(mark) == "GameLogic.RoundTime.Resume;", "the round clock is still resumed: " + SentFrom(mark));
    fake::data["FCS.GameOver"].num = 0;

    // 7. The cap: 3000 ticks at most, counted from the deferral, also for an extension.
    Expect(melange::simbridge::EvalMatch("mods.holder.wum.sim.storage.ticks = 3000").ok, "console sets 3000");
    Expect(HoldCall("DoPostActivity").empty() && GetTurnHold().remaining == 3000, "a 3000-tick hold is accepted");
    for (int i = 0; i < 2990; ++i) core::Update();
    e = melange::simbridge::EvalMatch("return mods.holder.wum.sim.holdTurn(3000), mods.holder.wum.sim.turnHold()");
    Expect(e.ok && e.text == "true\t10\t0", "an extension is clamped to the cap: " + e.text);
    for (int i = 0; i < 10; ++i) core::Update();
    Expect(HoldGlobal("starts") == 5, "the capped hold released");
    Expect(lua_gettop(S) == 0 && fake::runState == 1 && fake::halts.empty(), "stack balanced, script running at the end");
    HoldClose();
    Expect(!GetTurnHold().holding && GetTurnHold().holds == 0, "GetTurnHold zero outside a match");
    Expect(!core::HasTickHooks(), "the hold's tick hook is removed at match end");
    {
        uint8_t hb[melange::turnhold::kHashBytes], zero[melange::turnhold::kHashBytes] = {};
        Expect(melange::turnhold::HashBytes(hb, sizeof hb) == sizeof hb && memcmp(hb, zero, sizeof hb) == 0, "hold hash bytes all zero outside a match");
    }

    // 8. A new match wraps the new VM's StartTurn again.
    g_holdNotes.clear();
    S = HoldMatch();
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 0 && GetTurnHold().holding, "next match: deferred again");
    for (int i = 0; i < 20; ++i) core::Update();
    Expect(HoldGlobal("starts") == 1 && g_holdNotes.size() == 2, "next match: released (holdTurn added the tick hook again)");
    HoldClose();
    Expect(!core::HasTickHooks(), "no tick hook after the second match either");
    melange::turnhold::SetNotify(nullptr, nullptr);
}

#include "sim_spade_cases.inc"
#include "sim_endturn_cases.inc"
#include "sim_damage_cases.inc"
#include "sim_notes_cases.inc"

int main() {
    melange::log::SetTap(&Tap);
    {
        lua_State* S = lua_open();
        luaopen_string(S);
        luaopen_table(S);
        fake::CollectLib(S, "string", fake::strlib);
        fake::CollectLib(S, "table", fake::tablib);
    }
    for (const char* n : {"GameLogic.Turn.Ended", "GameLogic.Turn.Started", "GameLogic.PauseGame", "Weapon.Fired",
                          "GameLogic.RoundTime.Pause", "GameLogic.RoundTime.Resume", "Timer.TurnTimedOut",
                          "Timer.HotSeatTimedOut", "Timer.PostActivityTimedOut", "Timer.EndTurn"})
        fake::Reg(n);
    melange::simbridge::AddSimFunction("probe", &ProbeFn);
    melange::simbridge::AddSimFunction("holdTurn", &melange::turnhold::LHoldTurn);
    melange::simbridge::AddSimFunction("releaseTurn", &melange::turnhold::LReleaseTurn);
    melange::simbridge::AddSimFunction("turnHold", &melange::turnhold::LTurnHold);
    melange::simbridge::AddSimFunction("endTurn", &melange::endturn::LEndTurn);
    melange::simland::AddSimFunctions();
    core::SetLogSink(&Sink);
    core::Config cfg;
    cfg.instrPerCall = 200000;
    core::Configure(cfg);

    TestWormsGolden();  // first: at sim tick 0
    TestRegistration();
    {
        const auto sp = melange::mem::QueryAddressSpace();
        Expect(sp.usedMB > 0 && sp.largestFreeMB <= sp.freeMB, "address space query is plausible");
        Expect(melange::mem::ShouldReportOom(1) && melange::mem::ShouldReportOom(3) && !melange::mem::ShouldReportOom(4) &&
                   !melange::mem::ShouldReportOom(999) && melange::mem::ShouldReportOom(1000),
               "out-of-memory reports are rate limited");
        int after = 0;
        melange::events::Subscribe(melange::events::Event::Frame, [] { throw std::bad_alloc(); });
        melange::events::Subscribe(melange::events::Event::Frame, [] { throw 42; });
        melange::events::Subscribe(melange::events::Event::Frame, [&after] { ++after; });
        bool leaked = false;
        try {
            melange::events::Fire(melange::events::Event::Frame);
        } catch (...) {
            leaked = true;
        }
        Expect(!leaked && after == 1, "events::Fire contains subscriber exceptions and runs the rest");
    }
    const RunResult a = RunMatch(0x1234abcd, true);
    const RunResult b = RunMatch(0x1234abcd, false);
    const RunResult c = RunMatch(0x0badf00d, false);
    Expect(a.modLog.size() > 10 && a.modLog == b.modLog, "same seed: identical mod log (tick, values)");
    Expect(a.alphaDraws == b.alphaDraws && a.alphaDraws != c.alphaDraws, "draws follow the logic seed: " + a.alphaDraws + " / " + c.alphaDraws);
    Expect(std::any_of(a.modLog.begin(), a.modLog.end(), [](const std::string& s) { return s.rfind("alpha|1|50|turn 1 draw", 0) == 0; }),
           "wum.log records carry the tick");

    // Gate closed: nothing loads and nothing is touched.
    fake::L = fake::NewMatchVM();
    const std::string before = GlobalsDigest();
    core::ContextCreated(fake::L);
    Expect(!core::Init({"GameLogic.Turn.Ended"}, false) && !core::Active(), "gate closed: no mods");
    core::Update();
    Expect(GlobalsDigest() == before && lua_gettop(fake::L) == 0, "gate closed: VM untouched");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;

    TestSample();
    TestModHash();
    TestDesyncProbe();
    TestWeapons();
    TestLevelSims();
    TestTurnsAndWater();
    TestWorms();
    TestWormSlots();
    TestMoveScale();
    TestTurnHold();
    TestSpade();
    TestEndTurn();
    TestDamage();
    TestNotes();
    printf("sim_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
