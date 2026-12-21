#pragma once
#include <lua.hpp>

#include "melange/gamestate.h"

// The Melange 0.21 world reads in wum.game (Mentat C6): var, sweep, sweepBatch, entities, ammo, weapon, and the new
// fields of the worm, team and match rows. wum_core.cpp builds the rows and calls these.
namespace melange::sandbox::gamereads {
void Register(lua_State* L, int gameTable);                                     // adds the functions
void BeginWorms(const gamestate::Snapshot& s);                                  // once per worms() call
void WormFields(lua_State* L, const gamestate::Snapshot& s, const gamestate::Worm& w);  // w is one of s.worms; row on top of the stack
void TeamFields(lua_State* L, const gamestate::Team& t);
void MatchFields(lua_State* L, const gamestate::Match& m);
}  // namespace melange::sandbox::gamereads
