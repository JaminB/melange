// Between the game-free state of the 8-team layer (t8_state.cpp, linked by the selftests) and its game glue (t8.cpp).
#pragma once
#include <cstdint>

namespace melange::teams::t8::internal {
// The real mode switch (t8.cpp): writes or puts back the storage set. Returns false when it refuses; the mode then stays.
using SetModeFn = bool (*)(int teams);
using BytesFn = bool (*)();
void SetBackend(SetModeFn fn, BytesFn bytesVanilla);
void SetPatchSetFnv(uint32_t fnv);
}  // namespace melange::teams::t8::internal
