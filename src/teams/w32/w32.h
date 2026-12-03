// The 32-worm engine storage layer, the interface (Melange 0.20). Every other 0.20 task builds on this header; the
// engine task replaces w32_stub.cpp with the real patches. Until then Ready() is false and the engine walks 16 slots.
#pragma once
#include <cstdint>

namespace melange::teams::w32 {

constexpr int kMaxSlots = 32;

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
// Installs the storage layer (idempotent). The stub does nothing.
void Install();
// Selftests only: forces Ready() and Mode().
void ForTestsForce(bool ready, int mode);

}  // namespace melange::teams::w32
