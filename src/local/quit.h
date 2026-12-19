#pragma once
#include <atomic>
#include <cstdint>

// The order to end a match: asked for in a frame, carried out at the next sim tick. It names the match it is for, so that one
// which was never carried out (a paused game has no ticks) cannot end a later match. No engine calls: tests/rules_lobby_selftest.cpp.
namespace melange::local {
class Quit {
public:
    void Ask(uint32_t vm) { vm_ = vm; }
    void Drop() { vm_ = 0, sent_ = false; }
    bool Sent() const { return sent_; }   // carried out since the last Drop(): the match stands still because it ends
    // At a sim tick: whether the match `vm` that ticks is the one to end. The order is used up either way.
    bool Take(uint32_t vm, bool online) {
        const uint32_t want = vm_.exchange(0);
        if (!want || want != vm || online) return false;
        sent_ = true;
        return true;
    }

private:
    std::atomic<uint32_t> vm_{0};
    std::atomic<bool> sent_{false};
};

// Tells a match that stands still (the pause menu is up) by its tick.
class Still {
public:
    static constexpr uint64_t kMs = 2500;
    void Reset() { at_ = 0; }
    bool Look(uint32_t tick, uint64_t now) {
        if (!at_ || tick != tick_) at_ = now, tick_ = tick;
        return now - at_ >= kMs;
    }

private:
    uint32_t tick_ = 0;
    uint64_t at_ = 0;
};

// Whether the menu's demo can be ended. The game says it runs as soon as its match is made; told to quit before that match has
// been set up and drawn, the game reads parts that are not there yet and crashes. Ticks count from the making of the match.
constexpr uint32_t kDemoTicks = 50;
inline bool DemoPlays(bool inMatch, bool loading, uint32_t tick) { return inMatch && !loading && tick >= kDemoTicks; }
}  // namespace melange::local
