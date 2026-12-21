#pragma once
#include <cstdint>

#include "game/nav/nav_build.h"

// The current match's nav graph. Main thread, read-only: it copies the engine's grids and casts land rays
// (gamestate::LandRaySim, which puts the engine's query state back), so the simulation never sees it. Nothing runs until
// something asks.
namespace melange::nav {
// The finished graph, or nullptr with *why = "not-in-match", "unavailable" or "building" (then *progress is 0..1). While
// it builds, a call works for about kBudgetMs, once a frame whoever calls. *id changes with every graph.
constexpr double kBudgetMs = 2.0;
const Graph* Get(uint32_t* id, const char** why, float* progress);
}  // namespace melange::nav
