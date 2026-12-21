// The game-free part of teams/t8/wormmgr.h (linked by t8_selftest).
#include <cstring>

#include "teams/t8/wormmgr.h"

namespace melange::teams::t8::wormmgr {

// std::vector (begin, end, capacity) holds no pointer to itself: its 12 bytes can be moved.
void MoveObject(uint8_t* obj, bool to8, void (*freeVector)(uint8_t* vec)) {
    constexpr uint32_t kBlock = 4 * kVector;   // also team vectors 4..7 of the 8 layout (kTeamVectors + 4 * kVector)
    static_assert(kAllianceVanilla == kTeamVectors + 4 * kVector);
    uint8_t *vanilla = obj + kAllianceVanilla, *moved = obj + kAlliance8;
    if (to8) {
        std::memcpy(moved, vanilla, kBlock);
        std::memset(vanilla, 0, kBlock);
        return;
    }
    for (uint32_t i = 0; i < 4; ++i) freeVector(vanilla + i * kVector);
    std::memcpy(vanilla, moved, kBlock);
    std::memset(moved, 0, kBlock);
}

}  // namespace melange::teams::t8::wormmgr
