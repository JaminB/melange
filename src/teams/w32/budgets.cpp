// The engine budgets of the 32-worm layer, game-free part. See budgets.h.
#include "teams/w32/budgets.h"

namespace melange::teams::w32::budgets {

const char kTasksText[] = "1600";
const char kInterestsText[] = "8192";
const char kSpriteSetsText[] = "1000";

TaskEvent OnPop(TaskStats& s, int cat, int slot, bool wasFree, bool listEnd) {
    if (cat < 1 || cat > 3) cat = kCatOther;
    ++s.pops;
    ++s.live[cat];
    if (s.live[cat] > s.peak[cat]) s.peak[cat] = s.live[cat];
    if (s.live[cat] > s.matchPeak[cat]) s.matchPeak[cat] = s.live[cat];
    if (!wasFree) {
        ++s.doubles;
        return TaskEvent::Double;
    }
    TaskEvent e = TaskEvent::None;
    if (cat == kCatOther && slot >= kVanillaTasks) {
        ++s.beyondVanilla;
        if (s.firstBeyondSlot < 0) s.firstBeyondSlot = slot;
        if (!s.beyondLogged) {
            s.beyondLogged = true;
            e = TaskEvent::FirstBeyondVanilla;
        }
    }
    if (listEnd) {
        ++s.lastFree;
        if (!s.lastFreeLogged) {
            s.lastFreeLogged = true;
            e = TaskEvent::LastFree;
        }
    }
    return e;
}

void OnFree(TaskStats& s, int cat) {
    if (cat < 1 || cat > 3) cat = kCatOther;
    ++s.frees;
    --s.live[cat];
}

void ResetMatch(TaskStats& s) {
    for (int k = 0; k < 4; ++k) s.matchPeak[k] = s.live[k];
    s.beyondLogged = false;
    s.lastFreeLogged = false;
}

TaskTableModel::TaskTableModel(int maxTasks) : count(maxTasks), next(static_cast<size_t>(maxTasks), 0), isFree(static_cast<size_t>(maxTasks), 0) {
    // 0x68c482: slot 0 is the root; 0x68c77f(cat, first, end) chains [first, end) with next = min(i + 1, end - 1).
    const int bounds[4] = {1, 1 + kServiceTasks, 1 + kServiceTasks + kLogicTasks, maxTasks};
    for (int cat = 1; cat <= 3; ++cat) {
        const int first = bounds[cat - 1], end = bounds[cat];
        head[cat] = static_cast<uint16_t>(first);
        for (int i = first; i < end; ++i) {
            next[static_cast<size_t>(i)] = static_cast<uint16_t>(i + 1 < end - 1 ? i + 1 : end - 1);
            isFree[static_cast<size_t>(i)] = 1;
        }
    }
}

int TaskTableModel::Pop(int cat, bool* wasFree) {
    const int slot = head[cat];
    head[cat] = next[static_cast<size_t>(slot)];
    if (wasFree) *wasFree = isFree[static_cast<size_t>(slot)] != 0;
    isFree[static_cast<size_t>(slot)] = 0;
    next[static_cast<size_t>(slot)] = 0;
    return slot;
}

void TaskTableModel::Push(int cat, int slot) {
    next[static_cast<size_t>(slot)] = head[cat];
    head[cat] = static_cast<uint16_t>(slot);
    isFree[static_cast<size_t>(slot)] = 1;
}

uint32_t InterestFillIndex(uint32_t c, uint32_t n) {
    const uint32_t a = c + n - static_cast<uint32_t>(kVanillaInterests);
    return a < n ? a : a - n;
}

}  // namespace melange::teams::w32::budgets
