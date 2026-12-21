// The 32-worm engine layer, the interface (Melange 0.20; docs/w32-re.md). w32.cpp installs the four patch sets (engine,
// actors, entities, budgets) at ASI start; w32_state.cpp holds the state the offline self-tests link. Until the layer is
// ready (or with [Teams] Worms32=0) Ready() is false and the engine walks 16 slots.
#pragma once
#include <cstdint>

namespace melange::teams::w32 {

constexpr int kMaxSlots = 32;
// A clone of Worm.Data17 made at boot, before any match: the blank the 32-slot set-up Lua (teams/core.cpp W32Install)
// copies into Worm.Data16..31 at every 32-slot match, because the level load renews only slots 0..15.
constexpr char kBlankWorm[] = "Worm.Data.W32Blank";

// True once the engine storage layer is installed (the engine can walk 32 worm slots).
bool Ready();
// The worm slots the engine walks this match: 16 or 32.
int Mode();
// Chooses the mode for the next match. False, and the mode stays 16, when !Ready() or slots is not 16 or 32.
bool SetMode(int slots);
// == Mode().
int Slots();
// Fnv of the installed patch set (0 when nothing is installed), for the agreed-rules check.
uint32_t PatchSetFnv();
// Installs the storage layer at ASI start (idempotent; w32.cpp only: the self-tests link w32_state.cpp and never call it).
void Install();
// The Rm release 0x50b1f0 (cdecl, at shutdown) is hooked by this layer (S): `fn` runs first, then the layer's own
// release, then the original. Other layers that keep Rm handles (teams/t8) register here instead of hooking the same
// function again. ReleaseHooked() is false when the layer is not installed (they then hook it themselves).
using ReleaseFn = void (*)();
void SetBeforeRelease(ReleaseFn fn);
bool ReleaseHooked();
// Selftests only: forces Ready() and Mode().
void ForTestsForce(bool ready, int mode);

}  // namespace melange::teams::w32
