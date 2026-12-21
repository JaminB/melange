// wum.mod, wum.log, wum.events, wum.timers, wum.config, wum.storage, wum.game.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "core/config.h"
#include "core/game.h"
#include "lua/sandbox_core.h"
#include "lua/wum_game_nav.h"
#include "lua/wum_game_reads.h"
#include "melange/gamestate.h"
#include "melange/weapons.h"
#include "tools/json_mini.h"

namespace melange::sandbox {
namespace {
constexpr size_t kStorageCap = 1u << 20;
constexpr size_t kReadFileCap = 8u << 20;
constexpr int kMaxJsonDepth = 32;
// A depth cap alone doesn't bound a DAG built from shared sub-tables (t = {a=prev, b=prev} repeated N times is
// only N tables, none of them a cycle, but walking it as a tree visits about 2^N nodes): this node budget bounds
// the total work of one top-level ToJson call regardless of how it branches.
constexpr int kMaxJsonNodes = 200000;
constexpr size_t kMaxLogChars = 8192;

ModRec* NeedMod(lua_State* L) {
    ModRec* m = Current();
    if (!m) luaL_error(L, "this function needs a mod context (not available in the console environment)");
    return m;
}

Callback* OwnedCallback(lua_State* L, int idx, CbKind kind) {
    const lua_Integer h = luaL_checkinteger(L, idx);
    Callback* cb = h > 0 ? FindCallback(static_cast<uint32_t>(h)) : nullptr;
    if (!cb || cb->kind != kind || cb->gen->mod != Current()) return nullptr;
    return cb;
}

// Strict UTF-8 (no overlongs, no surrogates), as the JSON reader expects when storage is read back.
bool ValidUtf8(const char* s, size_t n) {
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    for (size_t i = 0; i < n;) {
        const unsigned char c = p[i];
        size_t k;
        unsigned char lo = 0x80, hi = 0xbf;
        if (c < 0x80) k = 0;
        else if (c >= 0xc2 && c <= 0xdf) k = 1;
        else if (c >= 0xe0 && c <= 0xef) k = 2, lo = c == 0xe0 ? 0xa0 : 0x80, hi = c == 0xed ? 0x9f : 0xbf;
        else if (c >= 0xf0 && c <= 0xf4) k = 3, lo = c == 0xf0 ? 0x90 : 0x80, hi = c == 0xf4 ? 0x8f : 0xbf;
        else return false;
        if (k && i + k >= n) return false;
        for (size_t j = 1; j <= k; ++j) {
            const unsigned char b = p[i + j];
            if (j == 1 ? (b < lo || b > hi) : (b < 0x80 || b > 0xbf)) return false;
        }
        i += k + 1;
    }
    return true;
}

std::string Join(lua_State* L, int from) {
    std::string s;
    const int n = lua_gettop(L);
    for (int i = from; i <= n && s.size() < kMaxLogChars; ++i) {
        size_t len;
        const char* p = luaL_tolstring(L, i, &len);
        if (i > from) s += '\t';
        s.append(p, std::min(len, kMaxLogChars - s.size()));
        lua_pop(L, 1);
    }
    if (s.size() >= kMaxLogChars) s += " ...(truncated)";
    return s;
}

// ---------------------------------------------------------------- wum.mod
int ModReadFile(lua_State* L) {
    ModRec* m = NeedMod(L);
    const std::string rel = luaL_checkstring(L, 1);
    if (m->filesystem == "none") return luaL_error(L, "wum.mod.readFile needs permissions.filesystem \"own-folder\" in spice.json");
    if (!SafeRelPath(rel)) return luaL_error(L, "wum.mod.readFile: '%s' is not a relative path inside the mod folder", rel.c_str());
    std::wstring w = Widen(rel);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    std::string data, err;
    if (!ReadWhole(m->dir + L"\\" + w, kReadFileCap, &data, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, err.c_str());
        return 2;
    }
    lua_pushlstring(L, data.data(), data.size());
    return 1;
}

// ---------------------------------------------------------------- wum.log
int LogAt(lua_State* L, int level) {
    ModLog(Current(), level, Join(L, 1));
    return 0;
}
int LogDebug(lua_State* L) { return LogAt(L, 0); }
int LogInfo(lua_State* L) { return LogAt(L, 1); }
int LogWarn(lua_State* L) { return LogAt(L, 2); }
int LogError(lua_State* L) { return LogAt(L, 3); }

// ---------------------------------------------------------------- wum.events
int EventsOn(lua_State* L) {
    const std::string name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (name.empty()) return luaL_error(L, "wum.events.on: empty event name");
    Callback* cb = NewCallback(L, 2, CbKind::Event, name);
    AddListener(name, cb->id);
    Activate(cb);
    lua_pushinteger(L, cb->id);
    return 1;
}

int EventsOff(lua_State* L) {
    Callback* cb = OwnedCallback(L, 1, CbKind::Event);
    if (cb) KillCallback(cb->id);
    lua_pushboolean(L, cb != nullptr);
    return 1;
}

int EventsEmit(lua_State* L) {
    ModRec* m = NeedMod(L);
    std::string name = luaL_checkstring(L, 1);
    const std::string own = "mod." + m->id + ".";
    if (name.rfind("mod.", 0) != 0) name = own + name;
    else if (name.rfind(own, 0) != 0) return luaL_error(L, "wum.events.emit: a mod can only emit mod.%s.* events", m->id.c_str());
    json::Value v;
    v.type = json::Type::Object;
    std::string err;
    if (!lua_isnoneornil(L, 2) && !ToJson(L, 2, &v, &err)) return luaL_error(L, "wum.events.emit: %s", err.c_str());
    QueueEvent(std::move(name), std::move(v));
    return 0;
}

// ---------------------------------------------------------------- wum.timers
int TimerAdd(lua_State* L, bool repeat) {
    const double sec = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!std::isfinite(sec) || sec < 0) return luaL_error(L, "wum.timers: seconds must be >= 0");
    char label[48];
    snprintf(label, sizeof(label), "%s %.3gs", repeat ? "every" : "after", sec);
    Callback* cb = NewCallback(L, 2, CbKind::Timer, label);
    AddTimer(cb->id, sec, repeat ? sec : -1.0);
    Activate(cb);
    lua_pushinteger(L, cb->id);
    return 1;
}
int TimersAfter(lua_State* L) { return TimerAdd(L, false); }
int TimersEvery(lua_State* L) { return TimerAdd(L, true); }
int TimersCancel(lua_State* L) {
    Callback* cb = OwnedCallback(L, 1, CbKind::Timer);
    if (cb) KillCallback(cb->id);
    lua_pushboolean(L, cb != nullptr);
    return 1;
}

// ---------------------------------------------------------------- wum.config
const SettingDecl* FindDecl(ModRec* m, const std::string& key) {
    for (const SettingDecl& d : m->settings)
        if (d.key == key) return &d;
    return nullptr;
}

const SettingDecl* FindSetting(lua_State* L, ModRec* m, const std::string& key) {
    if (const SettingDecl* d = FindDecl(m, key)) return d;
    luaL_error(L, "wum.config: '%s' is not declared in the settings of spice.json", key.c_str());
    return nullptr;
}

void PushSettingOf(lua_State* L, ModRec* m, const SettingDecl* d) {
    const std::string v = config::GetString(("Mod." + m->id).c_str(), d->key.c_str(), d->def.c_str());
    if (d->type == "bool") lua_pushboolean(L, v == "1" || v == "true");
    else if (d->type == "int") lua_pushinteger(L, static_cast<lua_Integer>(strtoll(v.c_str(), nullptr, 10)));
    else if (d->type == "float") lua_pushnumber(L, strtod(v.c_str(), nullptr));
    else lua_pushstring(L, v.c_str());
}

// The text a value at `idx` stores for setting `d`; false with the message when it does not fit (declared type, range,
// options, no line breaks). Raises nothing.
bool CoerceSetting(lua_State* L, const SettingDecl* d, int idx, std::string* text, std::string* err) {
    char buf[64];
    const std::string& key = d->key;
    auto bad = [&](const std::string& m) { return *err = "wum.config: " + m, false; };
    if (d->type == "bool") {
        if (!lua_isboolean(L, idx)) return bad(key + " expects a boolean");
        *text = lua_toboolean(L, idx) ? "true" : "false";
    } else if (d->type == "int" || d->type == "float") {
        if (d->type == "int" ? !lua_isinteger(L, idx) && !(lua_isnumber(L, idx) && lua_type(L, idx) == LUA_TNUMBER && lua_tonumber(L, idx) == std::floor(lua_tonumber(L, idx)))
                             : lua_type(L, idx) != LUA_TNUMBER)
            return bad(key + " expects a number");
        const double v = d->type == "int" ? static_cast<double>(lua_tointeger(L, idx)) : static_cast<double>(lua_tonumber(L, idx));
        if (!std::isfinite(v) || (d->hasMin && v < d->min) || (d->hasMax && v > d->max)) return bad(key + " is out of range");
        if (d->type == "int") snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
        else snprintf(buf, sizeof(buf), "%.9g", v);
        *text = buf;
    } else {
        if (lua_type(L, idx) != LUA_TSTRING) return bad(key + " expects a string");
        *text = lua_tostring(L, idx);
        if (d->type == "enum" && std::find(d->options.begin(), d->options.end(), *text) == d->options.end())
            return bad("'" + *text + "' is not an option of " + key);
        if (text->find_first_of("\r\n") != std::string::npos) return bad("line breaks are not allowed");
    }
    return true;
}

int ConfigGet(lua_State* L) {
    ModRec* m = NeedMod(L);
    const std::string key = luaL_checkstring(L, 1);
    PushSettingOf(L, m, FindSetting(L, m, key));
    return 1;
}

int ConfigSet(lua_State* L) {
    ModRec* m = NeedMod(L);
    const std::string key = luaL_checkstring(L, 1);
    const SettingDecl* d = FindSetting(L, m, key);
    std::string text, err;
    if (!CoerceSetting(L, d, 2, &text, &err)) return luaL_error(L, "%s", err.c_str());
    config::SetString(("Mod." + m->id).c_str(), key.c_str(), text.c_str());
    lua_pushboolean(L, 1);
    return 1;
}

// wum.config.getFor(mod, key) / setFor(mod, key, value): another mod's player settings (permissions.modSettings). The
// target must be a loaded mod; a setting it does not declare, or a value that does not fit, is refused with nil/false and
// a reason, as a settings page would refuse it. Match settings are not here: they are the host's, in the rules document.
ModRec* ForTarget(lua_State* L, const char* fn, std::string* key, const char** why) {
    ModRec* m = NeedMod(L);
    if (!m->modSettings) luaL_error(L, "wum.config.%s needs permissions.modSettings in spice.json", fn);
    const std::string id = luaL_checkstring(L, 1);
    *key = luaL_checkstring(L, 2);
    ModRec* t = FindMod(id);
    if (!t) *why = "unknown-mod";
    else if (!FindDecl(t, *key)) *why = "undeclared";
    return *why ? nullptr : t;
}

int ConfigGetFor(lua_State* L) {
    std::string key;
    const char* why = nullptr;
    ModRec* t = ForTarget(L, "getFor", &key, &why);
    if (!t) return lua_pushnil(L), lua_pushstring(L, why), 2;
    PushSettingOf(L, t, FindDecl(t, key));
    return 1;
}

int ConfigSetFor(lua_State* L) {
    std::string key;
    const char* why = nullptr;
    ModRec* t = ForTarget(L, "setFor", &key, &why);
    if (!t) return lua_pushboolean(L, 0), lua_pushstring(L, why), 2;
    std::string text, err;
    if (!CoerceSetting(L, FindDecl(t, key), 3, &text, &err)) return lua_pushboolean(L, 0), lua_pushstring(L, err.c_str()), 2;
    config::SetString(("Mod." + t->id).c_str(), key.c_str(), text.c_str());
    lua_pushboolean(L, 1);
    return 1;
}

// ---------------------------------------------------------------- wum.storage
void StorageLoad(ModRec* m) {
    if (m->storageLoaded) return;
    m->storageLoaded = true;
    m->storage.clear();
    m->storageBytes = 2;
    json::Value doc;
    json::Error e;
    const std::wstring path = StoragePath(m);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (!json::ParseFile(path, &doc, &e) || !doc.IsObject()) {
        SysLog(2, "wum.storage: unreadable file ignored", m->id, e.text);
        return;
    }
    for (auto& [k, v] : doc.members) {
        std::string s = WriteJson(v);
        m->storageBytes += k.size() + s.size() + 4;
        m->storage.emplace(k, std::move(s));
    }
}

int StorageGet(lua_State* L) {
    ModRec* m = NeedMod(L);
    StorageLoad(m);
    auto it = m->storage.find(luaL_checkstring(L, 1));
    if (it == m->storage.end()) return 0;
    json::Value v;
    json::Error e;
    if (!json::Parse(it->second, &v, &e)) return 0;
    PushJson(L, v);
    return 1;
}

void StorageErase(ModRec* m, const std::string& key) {
    auto it = m->storage.find(key);
    if (it == m->storage.end()) return;
    m->storageBytes -= it->first.size() + it->second.size() + 4;
    m->storage.erase(it);
    m->storageDirty = true;
}

int StorageSet(lua_State* L) {
    ModRec* m = NeedMod(L);
    StorageLoad(m);
    const std::string key = luaL_checkstring(L, 1);
    if (lua_isnoneornil(L, 2)) {
        StorageErase(m, key);
        return 0;
    }
    json::Value v;
    std::string err;
    if (!ToJson(L, 2, &v, &err)) return luaL_error(L, "wum.storage.set: %s", err.c_str());
    std::string s = WriteJson(v);
    size_t total = m->storageBytes + key.size() + s.size() + 4;
    auto it = m->storage.find(key);
    if (it != m->storage.end()) total -= it->first.size() + it->second.size() + 4;
    if (total > kStorageCap) return luaL_error(L, "wum.storage is full (1 MB per mod)");
    if (it != m->storage.end()) {
        if (it->second == s) return 0;
        it->second = std::move(s);
    } else {
        m->storage.emplace(key, std::move(s));
    }
    m->storageBytes = total;
    m->storageDirty = true;
    return 0;
}

int StorageRemove(lua_State* L) {
    ModRec* m = NeedMod(L);
    StorageLoad(m);
    StorageErase(m, luaL_checkstring(L, 1));
    return 0;
}

int StorageKeys(lua_State* L) {
    ModRec* m = NeedMod(L);
    StorageLoad(m);
    lua_createtable(L, static_cast<int>(m->storage.size()), 0);
    int i = 0;
    for (auto& [k, v] : m->storage) {
        lua_pushlstring(L, k.data(), k.size());
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

// ---------------------------------------------------------------- wum.game
int GameScene(lua_State* L) {
    lua_pushstring(L, Game().scene.c_str());
    return 1;
}
int GameInMatch(lua_State* L) {
    lua_pushboolean(L, Game().inMatch);
    return 1;
}
int GameOnline(lua_State* L) {
    lua_pushboolean(L, Game().online);
    return 1;
}
int GameTurn(lua_State* L) {
    const GameState& g = Game();
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, g.turn);
    lua_setfield(L, -2, "index");
    if (g.team >= 0) {  // absent between turns
        lua_pushinteger(L, g.team);
        lua_setfield(L, -2, "team");
    }
    if (g.worm >= 0) {
        lua_pushinteger(L, g.worm);
        lua_setfield(L, -2, "worm");
    }
    lua_pushboolean(L, g.ai);
    lua_setfield(L, -2, "ai");
    lua_pushboolean(L, g.mine);
    lua_setfield(L, -2, "mine");
    if (g.computer && g.pilot) {  // Melange 0.21, AI teams: only when true
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "pilot");
    }
    if (g.computer && g.fallback) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "fallback");
    }
    lua_pushstring(L, g.phase);
    lua_setfield(L, -2, "phase");
    return 1;
}
// wum.game.ui (Melange 0.12): the game's menus and popups; nil when the build is not recognised.
int GameUi(lua_State* L) {
    const GameState::Ui& u = Game().ui;
    if (!u.valid) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 5);
    const std::pair<const char*, bool> f[] = {{"weaponPanel", u.weaponPanel}, {"pause", u.pause},
                                              {"readyIntro", u.readyIntro},   {"feCursor", u.feCursor},
                                              {"attract", u.attract}};
    for (const auto& [k, v] : f) {
        lua_pushboolean(L, v);
        lua_setfield(L, -2, k);
    }
    return 1;
}
NotesProvider g_notesProvider = nullptr;

// wum.game.notes([mod]): the sim's latest note per key. With a mod id: {key = value, ...}; without: {mod = {key = value}}.
// A fresh copy per call.
int GameNotes(lua_State* L) {
    const char* mod = lua_isnoneornil(L, 1) ? nullptr : luaL_checkstring(L, 1);
    const std::vector<NoteView> notes = g_notesProvider ? g_notesProvider(mod) : std::vector<NoteView>{};
    lua_newtable(L);
    const int top = lua_gettop(L);
    for (const NoteView& n : notes) {
        json::Value v;
        json::Error e;
        if (!json::Parse(n.json, &v, &e)) continue;
        if (!mod) {
            lua_getfield(L, top, n.mod.c_str());
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_newtable(L);
                lua_pushvalue(L, -1);
                lua_setfield(L, top, n.mod.c_str());
            }
        } else {
            lua_pushvalue(L, top);
        }
        PushJson(L, v);
        lua_setfield(L, -2, n.key.c_str());
        lua_pop(L, 1);
    }
    return 1;
}

int GameTick(lua_State* L) {
    lua_pushinteger(L, Game().tick);
    return 1;
}
void SetInt(lua_State* L, const char* k, lua_Integer v) {
    lua_pushinteger(L, v);
    lua_setfield(L, -2, k);
}
void SetBool(lua_State* L, const char* k, bool v) {
    lua_pushboolean(L, v);
    lua_setfield(L, -2, k);
}

// The same snapshot as Oasis's state.get in the same frame (gamestate::Read is cached per frame).
bool ReadSnapshot(lua_State* L, gamestate::Snapshot* s) {
    if (gamestate::Read(s)) return true;
    lua_pushnil(L);
    lua_pushliteral(L, "unavailable");
    return false;
}

void SetVec(lua_State* L, const char* k, const gamestate::Vec3& v, float scale) {
    lua_createtable(L, 0, 3);
    const float p[3] = {v.x, v.y, v.z};
    for (int i = 0; i < 3; ++i) {
        lua_pushnumber(L, p[i] * scale);
        lua_setfield(L, -2, i == 0 ? "x" : i == 1 ? "y" : "z");
    }
    lua_setfield(L, -2, k);
}

// The engine keeps velocities in world units per millisecond of game time; Lua gets units per second.
constexpr float kVelPerSecond = 1000.f;

int GameWorms(lua_State* L) {
    gamestate::Snapshot s;
    if (!ReadSnapshot(L, &s)) return 2;
    gamereads::BeginWorms(s);
    lua_createtable(L, s.wormCount, 0);
    for (int i = 0; i < s.wormCount; ++i) {
        const gamestate::Worm& w = s.worms[i];
        lua_createtable(L, 0, 10);
        SetInt(L, "slot", w.slot);
        SetInt(L, "team", w.team);
        lua_pushstring(L, w.name);
        lua_setfield(L, -2, "name");
        SetInt(L, "health", w.health);
        SetBool(L, "alive", w.alive);
        SetVec(L, "pos", w.pos, 1.f);
        SetVec(L, "vel", w.vel, kVelPerSecond);
        lua_pushnumber(L, w.yaw);
        lua_setfield(L, -2, "yaw");
        lua_pushnumber(L, w.aim);
        lua_setfield(L, -2, "aim");
        if (w.weapon >= 0) SetInt(L, "weapon", w.weapon);
        if (w.voice[0]) {  // the speech bank the game uses for this worm, for wum.audio.voice (Melange 0.17)
            lua_pushstring(L, w.voice);
            lua_setfield(L, -2, "voice");
        }
        // 0.16: the weapon clone the active worm holds (weapon is then its base's id), absent for a vanilla weapon.
        if (const char* clone = w.weapon >= 0 ? weapons::WieldedCloneName(w.slot, w.weapon, s.match.activeWorm) : nullptr) {
            lua_pushstring(L, clone);
            lua_setfield(L, -2, "clone");
        }
        gamereads::WormFields(L, s, w);  // 0.21: state, physicsState, anchored, moveScale, poisoned
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int GameTeams(lua_State* L) {
    gamestate::Snapshot s;
    if (!ReadSnapshot(L, &s)) return 2;
    lua_createtable(L, s.TeamTotal(), 0);
    for (int i = 0; i < s.TeamTotal(); ++i) {
        const gamestate::Team& t = s.TeamAt(i);
        lua_createtable(L, 0, 6);
        SetInt(L, "slot", t.slot);
        lua_pushstring(L, t.name);
        lua_setfield(L, -2, "name");
        SetBool(L, "active", t.active);
        SetBool(L, "ai", t.ai || (t.slot >= 0 && t.slot < 32 && ((Game().computerTeams >> t.slot) & 1)));  // 0.21: the roster's too
        SetBool(L, "local", t.local);
        if (t.slot >= 0 && t.slot < 32 && ((Game().pilotTeams >> t.slot) & 1)) SetBool(L, "pilot", true);  // AI teams
        if (t.voice[0]) {  // the speech bank, for wum.audio.voice (Melange 0.17)
            lua_pushstring(L, t.voice);
            lua_setfield(L, -2, "voice");
        }
        gamereads::TeamFields(L, t);  // 0.21: alliance
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

// wum.game.slots() -> 16 or 32: the worm slots of this match (Melange 0.20; 32 when the agreed rules say teams.slots 32).
// wum.game.worms() lists slots 0..slots()-1 that have a worm. Plugins for older cores fall back to 16.
int GameSlots(lua_State* L) {
    lua_pushinteger(L, gamestate::Slots());
    return 1;
}

int GameActiveWorm(lua_State* L) {
    gamestate::Snapshot s;
    if (gamestate::Read(&s) && s.match.activeWorm >= 0) lua_pushinteger(L, s.match.activeWorm);
    else lua_pushnil(L);
    return 1;
}

// wum.game.match() -> {roundMs, roundMsLeft, turnMs, turnMsLeft, waterLevel, suddenDeath, landMin, landMax} or nil.
int GameMatch(lua_State* L) {
    gamestate::Snapshot s;
    if (!gamestate::Read(&s) || !s.match.inMatch) {
        lua_pushnil(L);
        return 1;
    }
    const gamestate::Match& m = s.match;
    lua_createtable(L, 0, 10);
    SetInt(L, "roundMs", m.roundMs);
    SetInt(L, "roundMsLeft", m.roundMsLeft);
    SetInt(L, "turnMs", m.turnMs);
    SetInt(L, "turnMsLeft", m.turnMsLeft);
    lua_pushnumber(L, m.waterLevel);
    lua_setfield(L, -2, "waterLevel");
    SetBool(L, "suddenDeath", m.suddenDeath);
    SetInt(L, "turnsStarted", m.turnsStarted);
    if (m.haveLand) {
        SetVec(L, "landMin", m.landMin, 1.f);
        SetVec(L, "landMax", m.landMax, 1.f);
    }
    gamereads::MatchFields(L, m);  // 0.21: wind {speed, dir}
    return 1;
}

int GameTheme(lua_State* L) {
    gamestate::Snapshot s;
    if (gamestate::Read(&s) && s.match.inMatch && s.match.theme[0]) lua_pushstring(L, s.match.theme);
    else lua_pushnil(L);
    return 1;
}

// wum.game.landRay(x0, y0, z0, x1, y1, z1) -> t, nx, ny, nz | nil [, "unavailable" | "budget" | "invalid"]
int GameLandRay(lua_State* L) {
    float v[6];
    for (int i = 0; i < 6; ++i) v[i] = static_cast<float>(luaL_checknumber(L, i + 1));
    gamestate::LandHit h{};
    const char* why = nullptr;
    switch (gamestate::LandRay({v[0], v[1], v[2]}, {v[3], v[4], v[5]}, &h)) {
        case gamestate::LandRayResult::Hit:
            lua_pushnumber(L, h.t);
            lua_pushnumber(L, h.normal.x);
            lua_pushnumber(L, h.normal.y);
            lua_pushnumber(L, h.normal.z);
            return 4;
        case gamestate::LandRayResult::Miss: lua_pushnil(L); return 1;
        case gamestate::LandRayResult::Budget: why = "budget"; break;
        case gamestate::LandRayResult::Invalid: why = "invalid"; break;
        default: why = "unavailable"; break;
    }
    lua_pushnil(L);
    lua_pushstring(L, why);
    return 2;
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kLog[] = {{"debug", LogDebug}, {"info", LogInfo}, {"warn", LogWarn}, {"error", LogError}, {nullptr, nullptr}};
    static const luaL_Reg kEvents[] = {{"on", EventsOn}, {"off", EventsOff}, {"emit", EventsEmit}, {nullptr, nullptr}};
    static const luaL_Reg kTimers[] = {{"after", TimersAfter}, {"every", TimersEvery}, {"cancel", TimersCancel}, {nullptr, nullptr}};
    static const luaL_Reg kConfig[] = {{"get", ConfigGet}, {"set", ConfigSet}, {"getFor", ConfigGetFor}, {"setFor", ConfigSetFor}, {nullptr, nullptr}};
    static const luaL_Reg kStorage[] = {{"get", StorageGet}, {"set", StorageSet}, {"remove", StorageRemove}, {"keys", StorageKeys}, {nullptr, nullptr}};
    static const luaL_Reg kGame[] = {{"scene", GameScene}, {"inMatch", GameInMatch}, {"online", GameOnline},
                                     {"turn", GameTurn}, {"tick", GameTick}, {"worms", GameWorms}, {"teams", GameTeams},
                                     {"activeWorm", GameActiveWorm}, {"slots", GameSlots}, {"theme", GameTheme},
                                     {"landRay", GameLandRay}, {"nav", GameNav},
                                     {"match", GameMatch}, {"ui", GameUi}, {"notes", GameNotes},
                                     {nullptr, nullptr}};
    struct Ns {
        const char* name;
        const luaL_Reg* fns;
    };
    for (const Ns& ns : {Ns{"log", kLog}, Ns{"events", kEvents}, Ns{"timers", kTimers}, Ns{"config", kConfig},
                         Ns{"storage", kStorage}, Ns{"game", kGame}}) {
        lua_newtable(L);
        RegisterFunctions(L, -1, ns.fns);
        if (ns.fns == kGame) gamereads::Register(L, -1);  // 0.21: var, sweep, sweepBatch, entities, ammo, weapon
        lua_setfield(L, wum, ns.name);
    }
}

void PerEnv(lua_State* L, int wum, ModRec* m) {
    if (!m) return;
    lua_createtable(L, 0, 6);
    lua_pushstring(L, m->id.c_str());
    lua_setfield(L, -2, "id");
    lua_pushstring(L, m->name.c_str());
    lua_setfield(L, -2, "name");
    lua_pushstring(L, m->version.c_str());
    lua_setfield(L, -2, "version");
    lua_pushstring(L, game::Narrow(m->dir).c_str());
    lua_setfield(L, -2, "dir");
    lua_pushcfunction(L, ModReadFile);
    lua_setfield(L, -2, "readFile");
    lua_newtable(L);
    lua_setfield(L, -2, "keep");
    lua_setfield(L, wum, "mod");
}

const LibRegistrar g_reg(&Shared, &PerEnv);
}  // namespace

// ---------------------------------------------------------------- JSON <-> Lua
bool ToJson(lua_State* L, int idx, json::Value* out, std::string* err, int depth) {
    static int s_nodesLeft = 0;
    if (depth == 0) s_nodesLeft = kMaxJsonNodes;
    idx = lua_absindex(L, idx);
    if (depth > kMaxJsonDepth) {
        *err = "nested too deeply (or a cycle)";
        return false;
    }
    if (--s_nodesLeft <= 0) {
        *err = "too many values (a shared sub-table may be expanding exponentially)";
        return false;
    }
    *out = {};
    switch (lua_type(L, idx)) {
        case LUA_TNIL: out->type = json::Type::Null; return true;
        case LUA_TBOOLEAN:
            out->type = json::Type::Bool;
            out->boolean = lua_toboolean(L, idx) != 0;
            return true;
        case LUA_TNUMBER: {
            const double d = static_cast<double>(lua_tonumber(L, idx));
            if (!std::isfinite(d)) {
                *err = "numbers must be finite";
                return false;
            }
            out->type = json::Type::Number;
            out->number = d;
            return true;
        }
        case LUA_TSTRING: {
            size_t n;
            const char* s = lua_tolstring(L, idx, &n);
            if (!ValidUtf8(s, n)) {
                *err = "strings must be valid UTF-8";
                return false;
            }
            out->type = json::Type::String;
            out->string.assign(s, n);
            return true;
        }
        case LUA_TTABLE: {
            const lua_Unsigned len = lua_rawlen(L, idx);
            size_t count = 0;
            bool array = len > 0;
            lua_pushnil(L);
            while (lua_next(L, idx)) {
                ++count;
                if (!lua_isinteger(L, -2) || lua_tointeger(L, -2) < 1 || static_cast<lua_Unsigned>(lua_tointeger(L, -2)) > len) array = false;
                lua_pop(L, 1);
            }
            array = array && count == len;
            out->type = array ? json::Type::Array : json::Type::Object;
            if (array) {
                for (lua_Unsigned i = 1; i <= len; ++i) {
                    lua_rawgeti(L, idx, static_cast<lua_Integer>(i));
                    json::Value v;
                    const bool ok = ToJson(L, -1, &v, err, depth + 1);
                    lua_pop(L, 1);
                    if (!ok) return false;
                    out->items.push_back(std::move(v));
                }
                return true;
            }
            std::vector<std::pair<std::string, json::Value>> members;
            lua_pushnil(L);
            while (lua_next(L, idx)) {
                if (lua_type(L, -2) != LUA_TSTRING) {
                    lua_pop(L, 2);
                    *err = "table keys must be strings (or a sequence 1..n)";
                    return false;
                }
                json::Value v;
                const bool ok = ToJson(L, -1, &v, err, depth + 1);
                std::string k = lua_tostring(L, -2);
                lua_pop(L, 1);
                if (!ok) {
                    lua_pop(L, 1);
                    return false;
                }
                members.emplace_back(std::move(k), std::move(v));
            }
            std::sort(members.begin(), members.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            out->members = std::move(members);
            return true;
        }
        default: *err = std::string("cannot store a ") + luaL_typename(L, idx) + " value"; return false;
    }
}

void PushJson(lua_State* L, const json::Value& v) {
    luaL_checkstack(L, 4, "PushJson");
    switch (v.type) {
        case json::Type::Null: lua_pushnil(L); return;
        case json::Type::Bool: lua_pushboolean(L, v.boolean); return;
        case json::Type::Number:
            if (v.IsInteger()) lua_pushinteger(L, static_cast<lua_Integer>(v.number));
            else lua_pushnumber(L, v.number);
            return;
        case json::Type::String: lua_pushlstring(L, v.string.data(), v.string.size()); return;
        case json::Type::Array:
            lua_createtable(L, static_cast<int>(v.items.size()), 0);
            for (size_t i = 0; i < v.items.size(); ++i) {
                PushJson(L, v.items[i]);
                lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
            }
            return;
        case json::Type::Object:
            lua_createtable(L, 0, static_cast<int>(v.members.size()));
            for (const auto& [k, x] : v.members) {
                lua_pushlstring(L, k.data(), k.size());
                PushJson(L, x);
                lua_rawset(L, -3);
            }
            return;
    }
}

std::string WriteJson(const json::Value& v) {
    char buf[40];
    switch (v.type) {
        case json::Type::Null: return "null";
        case json::Type::Bool: return v.boolean ? "true" : "false";
        case json::Type::Number:
            if (v.IsInteger()) snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v.number));
            else snprintf(buf, sizeof(buf), "%.17g", v.number);
            return buf;
        case json::Type::String: return "\"" + jsonmini::Escape(v.string) + "\"";
        case json::Type::Array: {
            std::string s = "[";
            for (size_t i = 0; i < v.items.size(); ++i) s += (i ? "," : "") + WriteJson(v.items[i]);
            return s + "]";
        }
        case json::Type::Object: {
            std::string s = "{";
            bool first = true;
            for (const auto& [k, x] : v.members) {
                if (!first) s += ",";
                first = false;
                s += "\"" + jsonmini::Escape(k) + "\":" + WriteJson(x);
            }
            return s + "}";
        }
    }
    return "null";
}

std::wstring StoragePath(const ModRec* m) { return game::DataDir() + L"\\mods\\" + Widen(m->id) + L"\\storage.json"; }

void StorageFlush(ModRec* m, bool force) {
    if (!m->storageDirty) return;
    const double now = NowSeconds();
    if (!force && now - m->storageWritten < 2.0) return;
    m->storageWritten = now;
    m->storageDirty = false;
    std::string text = "{";
    bool first = true;
    for (auto& [k, v] : m->storage) {
        if (!first) text += ",\n";
        first = false;
        text += "\"" + jsonmini::Escape(k) + "\":" + v;
    }
    text += "}\n";
    const std::wstring path = StoragePath(m);
    CreateDirectoryW((game::DataDir() + L"\\mods").c_str(), nullptr);
    CreateDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
    const std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    const bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f) fclose(f);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        SysLog(2, "wum.storage: write failed", m->id, game::Narrow(path));
        m->storageDirty = true;
    }
}
void SetNotesProvider(NotesProvider p) { g_notesProvider = p; }
}  // namespace melange::sandbox
