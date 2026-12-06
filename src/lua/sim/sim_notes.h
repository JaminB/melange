#pragma once
// AI hints and notes for sim mods (Melange 0.21; docs/lua-api.md "wum.sim.hints" and "wum.sim.note").
//
// wum.sim.hints([mod]): a fresh copy of a content mod's spice.json "ai" block (nil when it has none). The set of blocks is
// the session's content set, frozen at the first read of a match, so every peer reads the same (spice.json is inside the
// content hash).
//
// wum.sim.note(key, value): sim to client, presentation only, like wum.sim.announce. The latest value per (mod, key) is
// kept for the match and every accepted call goes to the client as the melange.note event, in call order, with a
// sequence number. It writes nothing the match reads: not the VM (no allocation, no table writes, no RNG draw), not the
// Wormsign hashes, not the replay. Limits: key 1-48 of [A-Za-z0-9_.-]; value a table, string, number or boolean of at most
// 1024 bytes as JSON (nil clears the key); 64 keys per mod.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "lua/engine50.h"

namespace melange::simnotes {
constexpr size_t kMaxValueBytes = 1024, kMaxKeysPerMod = 64;
constexpr int kMaxDepth = 8;

// Content mods' blocks (id, canonical JSON), from Thumper's content set. Any thread; read at a match's first hints call.
void SetHints(std::vector<std::pair<std::string, std::string>> blocks);

struct Note {
    std::string mod, key, json;   // json "" = the key was cleared
    uint32_t seq = 0;             // 1, 2, ... per match, in call order (the same on every peer)
};
// Where accepted notes go (the client event). Called on the sim's thread, inside the mod's call.
using Sink = void (*)(const Note& n);
void SetSink(Sink s);

// The kept notes: every mod's (mod == nullptr) or one mod's, sorted by mod then key. Any thread.
std::vector<Note> Read(const char* mod);
// Forget every note and the frozen hints (the match VM closes).
void EndMatch();

// The JSON text of the Lua 5.0 value at idx (canonical: members sorted, integers without a fraction). Reads only
// (type, tonumber, tostring of strings, next): no allocation in the VM. False with *why on a value it cannot carry.
bool ToJson(lua50::State* L, int idx, std::string* out, const char** why);

int __cdecl LHints(lua50::State* L);   // wum.sim.hints
int __cdecl LNote(lua50::State* L);    // wum.sim.note
}  // namespace melange::simnotes
