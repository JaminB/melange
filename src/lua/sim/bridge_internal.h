#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "lua/engine50.h"
#include "lua/sandbox_internal.h"

// What Thumper, the console, the handshake and data tweaks call on the sim bridge (match VM).
namespace melange::simbridge {
void SetModList(const std::vector<std::string>& idsInLoadOrder);  // content mods with entry.sim, applied at next match
using Gate = bool (*)();                                          // may sim mods run in this match?
void SetGate(Gate g);
sandbox::EvalOut EvalMatch(const std::string& code);              // console; our loadbuffer + pcall, never 0x6994c0
void CompleteMatch(const std::string& prefix, std::vector<std::string>* out);
using MatchFn = void (*)(bool begin, void* user);                 // after sim mods load / before lua_close
int OnMatch(MatchFn fn, void* user);

// Added by C (additive; nothing above changed).
void RemoveOnMatch(int handle);
// M5 seam: raises `event` (a name starting with "sim.") in every sim mod that subscribed with wum.events.on, in mod
// load order, then registration order. Subscribers get (event, args...). Deterministic callers only.
void Dispatch(const char* event, const std::vector<float>& args);
// wum.sim.<name> = a C closure of `fn` with upvalue 1 = the mod's index (read it with lua50::A().tonumber(L,
// lua50::kGlobals - 1)), in every mod environment built after the call. `fn` follows the 5.0 rules: no live C++
// destructors when it raises. Install time only.
bool AddSimFunction(const char* name, lua50::CFunction fn);
const char* ModIdAt(int modIndex);    // nullptr when out of range or no match
const char* CurrentMod();             // id of the sim mod whose code is running, or nullptr
bool InTopLevelChunk();               // the running mod code is its entry.sim chunk at Init
std::vector<std::string> LoadedMods();                        // this match, load order
bool PushModEnv(const char* id);                              // pushes that mod's environment on the match VM's stack
std::vector<std::pair<std::string, uint16_t>> ModMessages();  // registered mod message names and ids, in order

// Added for weapon clones (additive).
using InitFn = void (*)(void* user);                    // at Init, after the gate allowed sim mods, before the first chunk
int OnBeforeModsLoad(InitFn fn, void* user);            // clones are created here, so top-level chunks can set their fields
void RemoveOnBeforeModsLoad(int handle);
struct Arg { enum { Num, Str } kind; float num; const char* str; };
void DispatchArgs(const char* event, const Arg* args, int n);   // Dispatch with string arguments

// Level scripts (additive): a level's sandboxed sim script, run only when its level loads.
struct LevelSim {
    std::string mod, slug, stem, key, chunkName;
    std::string text;
    std::vector<std::pair<std::string, std::string>> knots;   // wum.level.knots: name, kind
};
void SetLevelSims(std::vector<LevelSim> sims);          // at launch from the frozen content set; Test adds one
void SetTestLevelSim(const LevelSim& s);                // offline Test only; replaced per Test
// A clean-room Test (level.test cleanMods): matches on level `key` load no sim mod, only the level script; "" ends
// it. Any thread; applied at the next frame, like the Test script.
void SetTestCleanRoom(const std::string& key);
// The knots a generated chunk places (objects by kind, and WORM0-7 as "spawn" when it uses knot spawns: WORM0-15 for
// team spawns, and every knot of a chunk with more than 16 WORM knots, up to 32, Melange 0.20).
std::vector<std::pair<std::string, std::string>> LevelKnots(const std::string& stem, const std::string& chunkText);
std::string LevelSimDigest();                           // sha256 of this match's level script text; "" for none
void InstallLevelSims();                                // SimBridge install: level starts and turn starts

// The Rules (Melange 0.18): what wum.sim.setting, settings, mode and rulesHash read. The Rules module installs it (at
// install time) with the frozen document and the registry's declared defaults behind it; null = none (every setting is
// undeclared). Called on the main thread, inside the match; the functions must not raise.
struct RulesValue {
    enum Kind { None, Number, Bool, String } kind = None;
    double number = 0;
    bool boolean = false;
    std::string text;
};
struct RulesProvider {
    bool (*setting)(const char* mod, const char* key, RulesValue* out);                    // false: not declared by the mod
    void (*settings)(const char* mod, std::vector<std::pair<std::string, RulesValue>>* out);   // every declared setting
    bool (*mode)(std::string* out);   // false: no rules are active
    bool (*hash)(std::string* out);   // the rules hash16; false: no rules are active
};
void SetRulesProvider(const RulesProvider* p);

// Worms per team (Melange 0.19, src/teams/apply.cpp; docs/teams-re.md Q1): the engine's Init (0x6956b9) creates the match
// VM (the VM-creation observers run there), loads the libraries and the level list, then calls the list's entry
// ("Initialise") by name. Main thread.
void SetInitHookWanted(bool on);   // keep the Init hook on while true, whether or not sim mods run
bool InInit();                     // inside HkInit's call of the engine's Init (a VM-creation observer is running in it)
// Inside InInit(), at the match VM's creation: Init calls the global `name` instead of its entry "Initialise". False when
// this Init's entry was not "Initialise" or was not handed through Melange's buffer (the hook was off at its start).
bool SetInitEntry(const char* name);
const char* InitEntry();           // the entry this Init calls ("" outside InInit())
using AfterInitFn = void (*)(lua50::State* L, int result);
void SetAfterInit(AfterInitFn fn); // HkInit's post-call for the match VM (Initialise has returned), before the sim mods load
}
