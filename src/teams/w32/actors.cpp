// The scene actor table of the 32-worm layer, game-free part. See actors.h.
#include "teams/w32/actors.h"

#include <cstring>

namespace melange::teams::w32::actors {

int8_t FillStack(uint8_t* stack128, uint8_t* flags128) {
    std::memset(stack128, 0, 128);
    std::memset(flags128, 0, 128);
    constexpr int extra = kIds - kVanillaIds;   // 25
    for (int i = 0; i < extra; ++i) stack128[i] = static_cast<uint8_t>(kVanillaIds + i);
    for (int i = 0; i < kVanillaIds; ++i) stack128[extra + i] = static_cast<uint8_t>(i);
    return static_cast<int8_t>(kIds - 1);
}

Event OnAlloc(Stats& s, int freeAfter) {
    ++s.allocs;
    s.freeNow = freeAfter;
    if (s.lowWater < 0 || freeAfter < s.lowWater) s.lowWater = freeAfter < 0 ? 0 : freeAfter;
    if (freeAfter < 0) {
        ++s.overflows;
        s.warned = true;
        return Event::Overflow;
    }
    if (freeAfter < kLowWarn && !s.warned) {
        s.warned = true;
        return Event::Low;
    }
    return Event::None;
}

void OnFree(Stats& s, int freeAfter) {
    ++s.frees;
    s.freeNow = freeAfter;
    if (s.warned && freeAfter >= 2 * kLowWarn) s.warned = false;
}

void ResetLowWater(Stats& s) {
    s.lowWater = s.freeNow;
    s.warned = s.freeNow >= 0 && s.freeNow < kLowWarn;
}

}  // namespace melange::teams::w32::actors
