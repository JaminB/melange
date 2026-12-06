// The engine budgets of the 32-worm layer, game-free part (Melange 0.20; docs/w32-re.md "Budgets (w32-budgets)").
// tools/w32/gen_budgets.py (budgets_patches.inc) raises three static properties at ASI start and makes the per-worm
// stats rows follow the mode:
// - Core.MaxTasks 800 -> 1600: the task table's "other" range [273, N) grows past vanilla's [273, 800). Its free list
//   is vanilla's up to slot 799 and then goes on to 800..1599, so every slot handed out is vanilla's until vanilla would
//   hand out a live slot a second time (its last entry points at itself and the pop 0x68e05a has no empty check).
// - MRS.MaxInterests 4096 -> 8192, the free stack filled so the first 4096 pops are vanilla's (interest 4095 first).
// - GRM.MaxSpriteSets 300 -> 1000 (graphics only).
// - The StoredStats rows of RoundStats / MatchStats: 16 in 16-mode (vanilla), 32 in 32-mode.
// This file: the values, the task telemetry (per-category live count and peak, fed by the pop and free hooks), and a
// model of the task free list and of the interest fill the selftest checks against vanilla's.
#pragma once
#include <cstdint>
#include <vector>

namespace melange::teams::w32::budgets {

constexpr int kVanillaTasks = 800, kTasks = 1600;            // Core.MaxTasks
constexpr int kServiceTasks = 80, kLogicTasks = 192;          // Core.MaxServiceTasks / MaxLogicTasks (unchanged)
constexpr int kOtherFirst = 1 + kServiceTasks + kLogicTasks;  // 273: the first "other" slot
constexpr int kVanillaOther = kVanillaTasks - kOtherFirst;    // 527
constexpr int kOther = kTasks - kOtherFirst;                  // 1327
constexpr int kVanillaInterests = 4096, kInterests = 8192;    // MRS.MaxInterests
constexpr int kVanillaSpriteSets = 300, kSpriteSets = 1000;   // GRM.MaxSpriteSets
// The decimal strings the property table's value pointers are moved to (0x643427 reads them with atoi).
extern const char kTasksText[], kInterestsText[], kSpriteSetsText[];

// Task categories as AddTask 0x68de04 derives them from the task's type: 1 service, 2 logic, 3 other.
constexpr int kCatService = 1, kCatLogic = 2, kCatOther = 3;

struct TaskStats {
    int live[4] = {};         // per category (index 1..3): pops - frees
    int peak[4] = {};         // since boot
    int matchPeak[4] = {};    // since the last ResetMatch
    int pops = 0, frees = 0;
    int beyondVanilla = 0;    // pops of an "other" slot >= 800 (vanilla would have handed out a live slot instead)
    int firstBeyondSlot = -1;
    int doubles = 0;          // pops of a slot that was not free (the table is exhausted: the game's own behaviour)
    int lastFree = 0;         // pops that took the last free slot of a category
    int walkGuards = 0;       // KillTask sibling walks ended by the fail safe (vanilla loops forever there)
    bool beyondLogged = false, lastFreeLogged = false;
};
enum class TaskEvent { None, FirstBeyondVanilla, LastFree, Double };
// One pop: cat 1..3, the slot, whether the entry was free (its +8 flag), whether the category's list is now at its
// end (the new head is the popped slot: the last entry points at itself). Returns the event to log (once per match for
// FirstBeyondVanilla and LastFree, every time for Double).
TaskEvent OnPop(TaskStats& s, int cat, int slot, bool wasFree, bool listEnd);
void OnFree(TaskStats& s, int cat);
void ResetMatch(TaskStats& s);

// ---- models (selftest)
// The task table's free lists as 0x68c482 / 0x68c77f build them and 0x68e05a / 0x68e3a0 pop and push them (slot
// numbers only). Pop returns the slot handed out and whether it was free.
struct TaskTableModel {
    explicit TaskTableModel(int maxTasks);
    int Pop(int cat, bool* wasFree);
    void Push(int cat, int slot);
    int count;
    uint16_t head[4] = {};
    std::vector<uint16_t> next;
    std::vector<uint8_t> isFree;
};
// The interest index the patched fill loop of 0x6904a7 puts at free-stack position c for a pool of n:
// (c + n - 4096) mod n (the cave in budgets_patches.inc); vanilla's is c.
uint32_t InterestFillIndex(uint32_t c, uint32_t n);

}  // namespace melange::teams::w32::budgets
