// The scene actor table of the 32-worm layer, game-free part (Melange 0.20; docs/w32-re.md "Scene actor table").
// WXSceneManagerService ([0x961870]) grows from 100 to 125 actor ids (tools/w32/gen_actors.py, actors_patches.inc):
// - the free-id stack is filled so ids pop in vanilla order (99, 98, ... 0) while 100 or fewer are live, then 124..100;
// - the free count's low-water is tracked, with a warning under 8 free and an error when the table overflows (the
//   game's own ASSERT path is unchanged).
// The selftest (tests/w32_selftest.cpp) runs both against a model of the vanilla allocator.
#pragma once
#include <cstdint>

namespace melange::teams::w32::actors {

constexpr int kIds = 125;              // ids 0..124; 0x7d..0x7f are camera sentinels (docs/w32-re.md Q2.2)
constexpr int kVanillaIds = 100;
constexpr int kLowWarn = 8;            // jlog warn actors_low under this many free ids
// Object layout, vanilla and grown (offsets from the service's this).
constexpr uintptr_t kCountVanilla = 0x2e38, kCount = 0x3928;   // signed byte: index of the top of the free stack
constexpr uintptr_t kStack = 0x3b74, kFlags = 0x3bf4;            // u8[128] each
constexpr uintptr_t kSizeVanilla = 0x3084, kSize = 0x3c74;
constexpr uintptr_t kRecords = 0x84, kRecordSize = 0x74;

// The constructor's fill (the mid hook after the ctor loop): stack[0..24] = 100..124, stack[25..124] = 0..99, the
// unused tail 0, every flag 0; returns the count byte (kIds - 1).
int8_t FillStack(uint8_t* stack128, uint8_t* flags128);

// Low-water tracking of the free ids, fed by the allocator's return hook with the free count after the allocation
// (count byte + 1; it is 0 or less once the table is exhausted).
struct Stats {
    int cap = kIds;
    int freeNow = -1;      // -1 until the first allocation
    int lowWater = -1;     // the lowest freeNow seen (-1 until the first allocation)
    int allocs = 0, frees = 0, overflows = 0;
    bool warned = false;   // inside a low phase (re-armed at kLowWarn * 2 free)
};
enum class Event { None, Low, Overflow };
// One allocation: updates the stats; Low the first time free drops under kLowWarn (again after it recovered to
// 2 * kLowWarn), Overflow for every allocation made with no free id (freeAfter < 0: the game asserted and handed out a
// stray byte).
Event OnAlloc(Stats& s, int freeAfter);
void OnFree(Stats& s, int freeAfter);
// Resets the low-water (a new match): freeNow stays.
void ResetLowWater(Stats& s);

}  // namespace melange::teams::w32::actors
