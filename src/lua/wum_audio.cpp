// wum.audio: client-side sound for mods. Presentation only, in the client Sandbox VM; the sim VM has no such library.
// The work is done by src/audio/audio.cpp; this file scopes clips and voices to the calling mod generation.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "audio/audio.h"
#include "audio/clips.h"
#include "audio/wav.h"
#include "lua/sandbox_core.h"

namespace melange::sandbox {
namespace {
namespace au = melange::audio;

char g_consoleOwner;      // the console has no mod and so no clips; its token only keeps stop() well-defined
std::set<Gen*> g_hooked;  // generations whose teardown releases their clips and voices

const void* Owner() {
    Gen* g = CurrentGen();
    return g ? static_cast<const void*>(g) : static_cast<const void*>(&g_consoleOwner);
}

int Fail(lua_State* L, const char* why) {
    lua_pushnil(L);
    lua_pushstring(L, why);
    return 2;
}

// A mod's generation is revoked on unload, reload and disable: that is the one notification the Sandbox gives, so the
// voices are stopped there. Registered once per generation, on its first load or play.
void Hook(Gen* g) {
    if (g && g_hooked.insert(g).second)
        g->cleanups.push_back([g] {
            g_hooked.erase(g);
            au::Release(g);
        });
}

int Ready(lua_State* L) {
    lua_pushboolean(L, au::Available());
    return 1;
}

int Load(lua_State* L) {
    const std::string rel = luaL_checkstring(L, 1);
    ModRec* m = Current();
    Gen* g = CurrentGen();
    if (!m || !g) return Fail(L, "needs a mod context");
    if (!SafeRelPath(rel)) return Fail(L, "path must be relative and inside the mod folder");
    // Parsing needs no output device, so a mod that loads at boot gets its handles even if the device comes up late;
    // only play reports "audio unavailable".
    Hook(g);

    const std::string key = au::NormalizeClipKey(rel);
    if (const uint32_t have = au::FindClip(g, key)) {
        lua_pushinteger(L, have);
        return 1;
    }
    std::wstring w = Widen(rel);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    std::string bytes, err;
    // One byte over the limit so that "too large" is told apart from a file that is exactly at it.
    if (!ReadWhole(m->dir + L"\\" + w, au::kMaxWavBytes + 1, &bytes, &err))
        return Fail(L, err.rfind("file too large", 0) == 0 ? "too large" : "cannot open file");
    std::string why;
    const uint32_t id = au::LoadClip(g, key, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), &why);
    if (!id) return Fail(L, why.c_str());
    lua_pushinteger(L, id);
    return 1;
}

float Num(lua_State* L, int t, const char* key, float def, float lo, float hi, const char* fn = "wum.audio.play") {
    lua_getfield(L, t, key);
    float v = def;
    if (!lua_isnil(L, -1)) {
        if (lua_type(L, -1) != LUA_TNUMBER) luaL_error(L, "%s: %s must be a number", fn, key);
        const double d = lua_tonumber(L, -1);
        // +/-infinity clamps like any other out-of-range number; only NaN has no side to clamp to.
        v = std::isnan(d) ? def : static_cast<float>(std::clamp(d, static_cast<double>(lo), static_cast<double>(hi)));
    }
    lua_pop(L, 1);
    return v;
}

float Coord(lua_State* L, int t, const char* name, int index) {
    if (lua_getfield(L, t, name) == LUA_TNIL) {
        lua_pop(L, 1);
        lua_rawgeti(L, t, index);
    }
    if (!lua_isnil(L, -1) && lua_type(L, -1) != LUA_TNUMBER) luaL_error(L, "wum.audio.play: pos.%s must be a number", name);
    const double d = lua_isnil(L, -1) ? 0.0 : lua_tonumber(L, -1);
    lua_pop(L, 1);
    // Clamped before the cast (a double beyond float range is undefined behaviour). NaN stays NaN and plays silent.
    if (std::isnan(d)) return std::numeric_limits<float>::quiet_NaN();
    constexpr double kMax = std::numeric_limits<float>::max();
    return static_cast<float>(std::clamp(d, -kMax, kMax));
}

int Play(lua_State* L) {
    const lua_Integer clip = luaL_checkinteger(L, 1);
    au::PlayOpts o;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        o.volume = Num(L, 2, "volume", 1.0f, 0.0f, 2.0f);
        o.pitch = Num(L, 2, "pitch", 1.0f, 0.5f, 2.0f);
        lua_getfield(L, 2, "loop");
        if (!lua_isnil(L, -1)) {
            if (!lua_isboolean(L, -1)) luaL_error(L, "wum.audio.play: loop must be a boolean");
            o.loop = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        lua_getfield(L, 2, "kind");
        if (!lua_isnil(L, -1)) {
            const char* k = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
            if (!k || (strcmp(k, "sfx") != 0 && strcmp(k, "music") != 0))
                luaL_error(L, "wum.audio.play: kind must be \"sfx\" or \"music\"");
            o.music = strcmp(k, "music") == 0;
        }
        lua_pop(L, 1);
        lua_getfield(L, 2, "pos");
        if (!lua_isnil(L, -1)) {
            if (lua_type(L, -1) != LUA_TTABLE) luaL_error(L, "wum.audio.play: pos must be a table {x, y, z}");
            const int t = lua_gettop(L);
            o.positional = true;
            o.pos[0] = Coord(L, t, "x", 1);
            o.pos[1] = Coord(L, t, "y", 2);
            o.pos[2] = Coord(L, t, "z", 3);
        }
        lua_pop(L, 1);
    }
    Gen* g = CurrentGen();
    if (!g) return Fail(L, "needs a mod context");
    if (clip <= 0 || clip > 0xFFFFFFFFll) return Fail(L, "unknown sound");
    Hook(g);
    std::string why;
    const uint32_t voice = au::Play(g, static_cast<uint32_t>(clip), o, &why);
    if (!voice) return Fail(L, why.c_str());
    lua_pushinteger(L, voice);
    return 1;
}

int Stop(lua_State* L) {
    const lua_Integer v = luaL_checkinteger(L, 1);
    lua_pushboolean(L, v > 0 && v <= 0xFFFFFFFFll && au::Stop(Owner(), static_cast<uint32_t>(v)));
    return 1;
}

int StopAll(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(au::StopAll(Owner())));
    return 1;
}

// A clip handle argument: 0 when it cannot be one (the facade then answers "unknown sound" / false).
uint32_t Handle(lua_State* L, int i) {
    const lua_Integer h = luaL_checkinteger(L, i);
    return h > 0 && h <= 0xFFFFFFFFll ? static_cast<uint32_t>(h) : 0;
}

// ---- Melange 0.17: cut, unload, set, and wum.audio.voice (the game's own speech banks).
int Cut(lua_State* L) {
    const uint32_t clip = Handle(L, 1);
    const double from = luaL_checknumber(L, 2);
    const double len = luaL_checknumber(L, 3);
    const double fade = lua_isnoneornil(L, 4) ? au::kDefaultCutFade : luaL_checknumber(L, 4);
    Gen* g = CurrentGen();
    if (!g) return Fail(L, "needs a mod context");
    Hook(g);
    std::string why;
    const uint32_t id = au::CutClip(g, clip, from, len, fade, &why);
    if (!id) return Fail(L, why.c_str());
    lua_pushinteger(L, id);
    return 1;
}

int Unload(lua_State* L) {
    const uint32_t clip = Handle(L, 1);
    Gen* g = CurrentGen();
    lua_pushboolean(L, g && clip && au::UnloadClip(g, clip));
    return 1;
}

int Set(lua_State* L) {
    const lua_Integer v = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    // An absent or NaN field keeps the voice's current value (a NaN has no side to clamp to).
    const float volume = Num(L, 2, "volume", NAN, 0.0f, 2.0f, "wum.audio.set");
    const float pitch = Num(L, 2, "pitch", NAN, 0.5f, 2.0f, "wum.audio.set");
    const bool hasVolume = !std::isnan(volume), hasPitch = !std::isnan(pitch);
    const bool ok = v > 0 && v <= 0xFFFFFFFFll &&
                    au::SetVoice(Owner(), static_cast<uint32_t>(v), hasVolume ? &volume : nullptr, hasPitch ? &pitch : nullptr);
    lua_pushboolean(L, ok);
    return 1;
}

int VoiceLines(lua_State* L) {
    const std::string bank = luaL_checkstring(L, 1);
    std::vector<au::VoiceLine> lines;
    std::string why;
    if (!au::VoiceLines(bank, &lines, &why)) return Fail(L, why.c_str());
    lua_createtable(L, static_cast<int>(lines.size()), 0);
    for (size_t i = 0; i < lines.size(); ++i) {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, lines[i].name.data(), lines[i].name.size());
        lua_setfield(L, -2, "name");
        lua_pushnumber(L, lines[i].seconds);
        lua_setfield(L, -2, "seconds");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int VoiceLoad(lua_State* L) {
    const std::string bank = luaL_checkstring(L, 1);
    const std::string line = luaL_checkstring(L, 2);
    Gen* g = CurrentGen();
    if (!g) return Fail(L, "needs a mod context");
    Hook(g);
    std::string why;
    const uint32_t id = au::LoadVoice(g, bank, line, &why);
    if (!id) return Fail(L, why.c_str());
    lua_pushinteger(L, id);
    return 1;
}

void PushVoice(lua_State* L) {
    static const luaL_Reg kVoice[] = {{"lines", VoiceLines}, {"load", VoiceLoad}, {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kVoice);
    PushFrozen(L, -1);
    lua_remove(L, -2);
}

// ---- wum.audio.music: silencing the game's own music (Melange 0.12). One request per mod generation; the audio module
// ORs them, fades, and drops a generation's request in au::Release (its cleanup below).
int MusicAvailable(lua_State* L) {
    lua_pushboolean(L, au::MusicAvailable());
    return 1;
}

int MusicSuppress(lua_State* L) {
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    const bool on = lua_toboolean(L, 1) != 0;
    float fade = -1.0f;  // the default
    float level = 0.0f;  // silent
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_getfield(L, 2, "fade");
        if (!lua_isnil(L, -1)) {
            if (lua_type(L, -1) != LUA_TNUMBER) luaL_error(L, "wum.audio.music.suppress: fade must be a number");
            const double d = lua_tonumber(L, -1);
            if (!std::isnan(d)) fade = static_cast<float>(std::clamp(d, 0.0, 10.0));
        }
        lua_pop(L, 1);
        lua_getfield(L, 2, "level");
        if (!lua_isnil(L, -1)) {
            if (lua_type(L, -1) != LUA_TNUMBER) luaL_error(L, "wum.audio.music.suppress: level must be a number");
            const double d = lua_tonumber(L, -1);
            if (std::isnan(d)) luaL_error(L, "wum.audio.music.suppress: level must be a number from 0 to 1");
            level = static_cast<float>(std::clamp(d, 0.0, 1.0));
        }
        lua_pop(L, 1);
    }
    Hook(CurrentGen());  // the request must be released when this generation goes
    if (const char* why = au::MusicSuppress(Owner(), on, fade, level)) return Fail(L, why);
    lua_pushboolean(L, 1);
    return 1;
}

int MusicSuppressed(lua_State* L) {
    bool effective = false, mine = false;
    au::MusicState(Owner(), &effective, &mine);
    lua_pushboolean(L, effective);
    lua_pushboolean(L, mine);
    return 2;
}

// A nested namespace: the Sandbox freezes wum's direct members only, so this table is frozen here.
void PushMusic(lua_State* L) {
    static const luaL_Reg kMusic[] = {{"available", MusicAvailable}, {"suppress", MusicSuppress}, {"suppressed", MusicSuppressed},
                                      {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kMusic);
    PushFrozen(L, -1);
    lua_remove(L, -2);
}

void Shared(lua_State* L, int wum) {
    static const luaL_Reg kAudio[] = {{"ready", Ready},     {"load", Load},     {"play", Play}, {"stop", Stop},
                                      {"stopAll", StopAll}, {"cut", Cut},       {"unload", Unload}, {"set", Set},
                                      {nullptr, nullptr}};
    lua_newtable(L);
    RegisterFunctions(L, -1, kAudio);
    PushMusic(L);
    lua_setfield(L, -2, "music");
    PushVoice(L);
    lua_setfield(L, -2, "voice");
    lua_setfield(L, wum, "audio");
}

const LibRegistrar g_reg(&Shared, nullptr);
}  // namespace
}  // namespace melange::sandbox
