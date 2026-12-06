// Between the game-free state of the 32-worm layer (w32_state.cpp, linked by the selftests) and its game glue (w32.cpp).
#pragma once
#include <cstdint>

namespace melange::teams::w32::internal {
// The real mode switch (w32.cpp): writes the B layer. Returns false when it refuses; the mode then stays.
using SetModeFn = bool (*)(int slots);
void SetBackend(SetModeFn fn);
void SetReady(bool ready);
void SetPatchSetFnv(uint32_t fnv);
}  // namespace melange::teams::w32::internal
