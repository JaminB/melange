#pragma once
// Sandbox internals shared by sandbox*.cpp and wum_*.cpp. Not a contract: only the Sandbox's own files include it.
#include <lua.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "mcp/registry.h"
#include "tools/json_read.h"

namespace melange::sandbox {
struct Limits {
    int64_t instrPerCall = 500000;
    size_t modBytes = 16u << 20;
    size_t totalBytes = 96u << 20;
    bool hotReload = true;
};

struct SettingDecl {
    std::string key, type, def;
    std::string label;  // spice "label" ("" when absent): wum.rules.registry().mods[].player
    double min = 0, max = 0;
    bool hasMin = false, hasMax = false;
    std::vector<std::string> options;
};

struct Gen;
struct MeshData;  // wum.draw.newMesh (wum_render.cpp)
struct ModRec {
    std::string id, name, version;
    std::wstring dir;
    std::string entryClient, filesystem = "none";
    std::vector<SettingDecl> settings;
    std::string mcpTools, mcpInstructions;  // spice "mcp" block (Melange 0.18): relative paths, "" = none
    std::string mcpError;                   // why the mod's tools are off ("" = fine), shown on the Mods page
    bool unsafe = false, granted = false;
    bool rulesEdit = false, modSettings = false;   // permissions.rules "edit" / permissions.modSettings (Melange 0.18)
    int slot = 0;   // allocator owner slot, stable for the process
    int order = 0;  // load order from Thumper
    Gen* gen = nullptr;
    std::string error;
    uint32_t faults = 0;
    uint64_t instructions = 0;
    uint64_t frameInstructions = 0;  // reset every Frame(): bounds one mod's total work across all its callbacks
    double msFrame = 0, msAccum = 0;
    uint64_t spriteFrame = 0;  // wum.draw.sprite: per-frame budget, keyed by draw::FrameSerial()
    uint32_t spriteCount = 0;
    uint64_t meshFrame = 0;    // wum.draw.mesh: per-frame budget, keyed by draw::FrameSerial()
    uint32_t meshCount = 0, meshFrameVerts = 0;
    uint64_t batchFrame = 0;   // wum.draw.hudPolyline/hudSegments/hudRects/hudTris: vertex budget, keyed by FrameSerial()
    uint32_t batchVerts = 0;
    // wum.log rate limit
    uint64_t logWindow = 0;
    uint32_t logCount = 0, logDropped = 0;
    // wum.storage: key -> serialized JSON value
    std::map<std::string, std::string> storage;
    size_t storageBytes = 0;
    bool storageLoaded = false, storageDirty = false;
    double storageWritten = 0;
};

// Media: wum.media resolve/torrent callbacks; Peer: wum.peer channel on/onPeer (Melange 0.12); Spotify: wum.spotify
// request callbacks (Melange 0.13).
enum class CbKind : uint8_t { Event, Timer, Panel, Menu, Hotkey, Draw, Reload, WebMethod, Media, Peer, Spotify, Net, McpTool };
const char* KindName(CbKind k);

struct Callback {
    uint32_t id = 0;
    Gen* gen = nullptr;
    int ref = LUA_NOREF;  // the Lua function
    CbKind kind = CbKind::Event;
    std::string label;
    int faults = 0;
    bool disabled = false, dead = false, attached = false;
    std::function<bool()> attach;  // external registration (overlay, draw); run when the generation commits
    std::function<void()> revoke;
};

struct Gen {
    ModRec* mod = nullptr;
    uint32_t serial = 0;
    int envRef = LUA_NOREF;
    bool committed = false;
    std::vector<uint32_t> callbacks;
    int modTableRef = LUA_NOREF;  // this environment's wum.mod
    std::set<std::string> mcpBound;  // wum.web.tool: the tool names this generation has bound
    std::shared_ptr<const mcp::registry::ModTools> mcp;  // this generation's declared MCP tools (null = no "mcp" block)
    std::set<std::string> panelIds;
    std::vector<std::function<void()>> cleanups;  // run when the generation is revoked
    std::vector<unsigned> textures;  // wum.draw.texture: capped separately from kMaxHandlesPerGen (not a Callback)
    unsigned spriteTexHit = 0;       // wum.draw.sprite: the last texture id validated against `textures`
    bool cameraCleanup = false;      // wum.render.cameraOverride: a cleanup that clears this mod's override is queued
    bool poseCleanup = false;        // wum.render.wormPose/wormCopy: a cleanup that clears this mod's poses is queued
    bool hudCleanup = false;         // wum.render.hideHud: a cleanup that ends this mod's hiding is queued
    bool spotifyCleanup = false;     // wum.spotify: the cleanup that cancels this generation's requests is queued
    bool netCleanup = false;         // wum.net: the cleanup that cancels this generation's requests is queued
    std::map<uint32_t, std::shared_ptr<struct MeshData>> meshes;  // wum.draw.newMesh handles
    uint32_t nextMesh = 1;
    size_t meshVerts = 0;            // vertices held by `meshes`
};

// ---- VM and calls (sandbox.cpp)
bool Start(const Limits& lim);
void Stop();
bool Running();
void Frame();                        // main thread, once per frame: timers, queued events, melange.frame
lua_State* L();
const Limits& GetLimits();
ModRec* Current();                   // mod whose code runs now, or nullptr (console / host)
ModRec* FindMod(const std::string& id);
std::vector<ModRec*> LoadedMods();   // load order
Callback* FindCallback(uint32_t id);
// Registers a callback for the running mod from the Lua function at `fnIdx`. Lua error if no mod is running.
Callback* NewCallback(lua_State* L, int fnIdx, CbKind kind, std::string label);
// Runs cb->attach now if the generation is committed (else at commit). False (callback killed) if attach fails.
bool Activate(Callback* cb);
Gen* CurrentGen();
void KillCallback(uint32_t id);      // revoke + unref; the id is never reused
bool CallbackLive(const Callback* cb);  // not dead, not disabled, generation is the mod's current one
// Pushes the callback's function, then calls it with `nargs` arguments already pushed above it by `pushArgs`.
// Protected, budgeted, fault-counted. Returns false on error (already logged).
// With `luaError`, a Lua error raised by the callback is handed back there (no traceback) instead of counting as a fault: the
// caller reports it (an MCP tool's error(...) is an answer, not a crash). A budget or memory overrun is still a fault.
bool Invoke(Callback* cb, const std::function<int(lua_State*)>& pushArgs, int nresults = 0,
            const std::function<void(lua_State*)>& onResults = {}, std::string* luaError = nullptr);
// Runs host code that touches the Lua stack inside lua_pcall. Returns false (and logs) on a Lua error.
bool Protected(const char* what, const std::function<void(lua_State*)>& fn);
std::wstring Widen(const std::string& utf8);
bool ReadWhole(const std::wstring& path, size_t cap, std::string* out, std::string* err);
bool SafeRelPath(const std::string& rel);  // relative, no "..", no drive or root
void PushFrozen(lua_State* L, int realIdx);  // replaces nothing; pushes a read-only proxy of the table at realIdx
int ErrorF(lua_State* L, const char* fmt, ...);
std::string DescribeValue(lua_State* L, int idx, int depth);  // console formatting

// ---- limits (sandbox_limits.cpp)
struct Ctx {
    ModRec* mod = nullptr;
    Gen* gen = nullptr;
    Callback* cb = nullptr;
    int64_t budget = 0;
    bool exhausted = false, oom = false;
};
void* Alloc(void* ud, void* ptr, size_t osize, size_t nsize);
void InstallHook(lua_State* L);
void PushCtx(ModRec* mod, Gen* gen, Callback* cb);
Ctx PopCtx();               // also re-arms the main thread's hook if it was sped up
Ctx* TopCtx();
int MaxSlots();
size_t SlotBytes(int slot);
size_t TotalBytes();
uint64_t TotalInstructions();
void ResetLimits();

// ---- wum.json from C++ (wum_json.cpp): the exact encoder and decoder behind wum.json.encode/decode, for MCP tool
// arguments and results. Encode: the value at `idx` as compact JSON (false + err on a function, cycle, bad UTF-8...).
// Decode: pushes the value (wum.json.null for null, empty arrays tagged) or returns false with err.
bool EncodeLuaJson(lua_State* L, int idx, std::string* out, std::string* err);
bool DecodeLuaJson(lua_State* L, const std::string& text, std::string* err);

// ---- data conversion (wum_core.cpp)
bool ToJson(lua_State* L, int idx, json::Value* out, std::string* err, int depth = 0);
void PushJson(lua_State* L, const json::Value& v);
std::string WriteJson(const json::Value& v);

// Reads entry.client, permissions and settings from <dir>\spice.json (Thumper validates the rest).
bool ReadManifest(ModRec* m, std::string* err);

// ---- dispatch (sandbox.cpp)
void QueueEvent(std::string name, json::Value payload);  // main thread
// Main thread. Delivered at the next Frame like QueueEvent, but only to `modId`'s listeners (owner-only events such as
// melange.input.*, melange.media). Event names: lua/event_names.h.
void QueueEventFor(std::string modId, std::string name, json::Value payload);
void AddListener(const std::string& name, uint32_t cbId);
void RemoveListener(uint32_t cbId);
uint32_t AddTimer(uint32_t cbId, double delay, double interval);
void FireDirect(const std::string& name, const json::Value& payload, const std::string& target = {});  // now
bool HasListeners(const std::string& name);  // some mod listens for the event
void RulesFrame();                           // wum_rules.cpp: queues melange.rules events; Frame() calls it once per frame

// ---- captured output for Eval (print and wum.log go here too while set)
std::string* Capture();

// ---- game state that the glue feeds and wum.game reads
struct GameState {
    std::string scene = "boot";
    bool inMatch = false, online = false;
    int turn = 0;
    int team = -1;
    uint32_t tick = 0;
    // Melange 0.12: wum.game.turn() beyond index/team, and wum.game.ui() (filled by sandbox_module.cpp each frame).
    int worm = -1;
    bool ai = false, mine = false;
    // Melange 0.21: a roster AI team's or a taken seat's turn (pilot: this machine plays it; fallback: the stock AI does), and
    // the bit of every such team. All clear in a match without a roster.
    bool computer = false, pilot = false, fallback = false;
    uint32_t computerTeams = 0;
    uint32_t pilotTeams = 0;   // of those, the ones whose turns this machine plays
    const char* phase = "none";  // "intro" | "play" | "retreat" | "settle" | "none"
    struct Ui {
        bool valid = false;  // false on an unrecognised build: wum.game.ui() is nil
        bool weaponPanel = false, pause = false, readyIntro = false, feCursor = false, attract = false;
    } ui;
};
GameState& Game();

// ---- library registration: every wum_*.cpp adds its namespaces here (static registrars).
// Shared: fills fields of the shared wum table at index `wum` (namespaces are frozen after).
// PerEnv: fills fields of one environment's wum table (not frozen yet); mod may be nullptr for the console.
using SharedInit = void (*)(lua_State* L, int wum);
using EnvInit = void (*)(lua_State* L, int wum, ModRec* mod);
struct LibRegistrar {
    LibRegistrar(SharedInit shared, EnvInit perEnv);
};
void RegisterFunctions(lua_State* L, int tableIdx, const luaL_Reg* fns);
// A colour argument as wum.draw takes it (0xRRGGBBAA, "#RRGGBB[AA]", {r, g, b[, a]}), as draw::Rgba; def for none.
uint32_t LuaColor(lua_State* L, int idx, uint32_t def);   // wum_render.cpp

// ---- wum.game.notes (Melange 0.21): the sim's notes (lua/sim/sim_notes.h), read through a provider the game sets at
// install, so the offline self-test needs no sim. No provider: wum.game.notes() is an empty table.
struct NoteView {
    std::string mod, key, json;
};
using NotesProvider = std::vector<NoteView> (*)(const char* modOrNull);
void SetNotesProvider(NotesProvider p);

// ---- mod-facing logging (wum.log, print); jlog "mod"
void ModLog(ModRec* m, int level, const std::string& text);  // level: 0 debug, 1 info, 2 warn, 3 error
// Sandbox's own records; jlog "sandbox"
void SysLog(int level, const std::string& msg, const std::string& modId = {}, const std::string& detail = {});

// ---- storage (wum_core.cpp)
void StorageFlush(ModRec* m, bool force);
void FlushAllStorage();
std::vector<std::string> ApiNames();  // "wum.<ns>.<name>" in an environment with every namespace (docs check)
std::wstring StoragePath(const ModRec* m);

// ---- glue: implemented by sandbox_module.cpp in the game and by the offline self-test.
double NowSeconds();
void EngineSubscribe(const std::string& name, bool on);  // first listener / last listener of an engine message
}  // namespace melange::sandbox
