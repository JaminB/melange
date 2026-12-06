// The roster's capability flags (Melange 0.21; docs/rules.md "AI teams"). Core sets each one when the layer behind it is
// in place on this machine; the lobby's ack gate (rules/lobby_wire.h RosterGate) and wum.rules.registry() read them.
//   AI layer ready     the AI-team layer (team injection, wum.pilot, the AI-team facts) is installed: set by core-inject
//   8-team layer ready the engine holds 8 teams (the t8 layer): set by the 8-team tasks; teams.maxTeams is 8 then
// Both are false until a layer says otherwise, so a 0.21 build without them acks a roster document err:ai_unavailable or
// err:teams8_unavailable, exactly as an older peer refuses it (unknown_field). Header only: any target may read them.
#pragma once
#include <atomic>

namespace melange::rules::roster {

inline std::atomic<bool> g_aiLayerReady{false};
inline std::atomic<bool> g_teams8Ready{false};

inline void SetAiLayerReady(bool on) { g_aiLayerReady.store(on); }
inline bool AiLayerReady() { return g_aiLayerReady.load(); }
inline void SetTeams8Ready(bool on) { g_teams8Ready.store(on); }
inline bool Teams8Ready() { return g_teams8Ready.load(); }
// registry().teams.maxTeams: 8 with the 8-team layer, else 4.
inline int MaxTeams() { return Teams8Ready() ? 8 : 4; }

}  // namespace melange::rules::roster
