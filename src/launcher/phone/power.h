#pragma once
// Starting and restarting the game from the phone (docs/phone-protocol.md section 10): what state the game is in, what a
// command may do and how often. No Windows here: the PC is behind PcGame (pc_game.h is the real one). One thread.
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace melange::launcher::phone {

// The processes of <game folder>\WormsMayhem.exe, and no others.
struct GameProbe {
    bool running = false;
    bool window = false;    // it has a window on the screen
    bool hung = false;      // Windows says that window does not answer
    bool crashed = false;   // the last one seen to end, ended badly
    bool launcher = false;  // the game's own launcher (Launcher.exe, the window with Play) is on the screen
    bool launcherUp = false;   // its process is there, with or without its window
    bool elsewhere = false;    // a WormsMayhem.exe of another folder runs
};

struct SteamState {
    bool used = false;   // this copy is started through Steam
    bool running = true, signedIn = true, updating = false;
    bool appRunning = false;   // Steam still takes the game to be running
};

class PcGame {
public:
    virtual ~PcGame() = default;
    virtual GameProbe Probe() = 0;
    virtual SteamState Steam() = 0;
    virtual void Launch() = 0;                          // returns at once
    virtual bool LaunchFailed(std::string* words) = 0;  // true once, when the last Launch could not start anything
    virtual void Close() = 0;                           // asks the game's windows to close
    virtual void Kill() = 0;                            // ends what is still there, the game's processes only
    virtual void GaveUp() {}                            // the start is over with no game: nothing is waited for any more
};

struct PowerTimes {
    int probeMs = 1000;
    int hungMs = 15000;           // a window that long without answering
    int windowMs = 180000;        // a process that long without a window
    int settledMs = 10000;        // a window that long up counts as started, when the game has not connected
    int startMs = 180000;         // no process by then: the start failed
    int updateMs = 30 * 60000;    // unless Steam is updating it
    int closeMs = 20000;          // the wait for the game to close by itself
    int killMs = 10000;           // and for it to be gone after that
    int steamExitMs = 15000;      // for Steam to notice that it is gone
    int blockedMs = 25000;        // neither the game nor its launcher by then, and Steam took the game to be running before: it is why
    int playMs = 6000;            // its launcher's window up that long: Play was not pressed for the player
    int cooldownMs = 30000;       // after one attempt, before the next
    int spanMs = 15 * 60000;      // at most `attempts` in this long
    int attempts = 4;
};

class Power {
public:
    using Clock = std::function<uint64_t()>;
    Power(PcGame& pc, const PowerTimes& t, Clock clock, uint32_t firstRev);

    // What the game itself says, when the helper is connected to it.
    struct Seen {
        bool connected = false, match = false, online = false, demo = false;
    };
    void Tick(const Seen& seen);
    // "ok", or why not: changed, busy, not_now, too_soon. `rev` is the one the player acted on.
    std::string Command(bool restart, double rev);
    // The same start as the phone's button, for a lobby or an accepted invite (section 11): same checks, same limits.
    std::string Start() { return Command(false, rev_); }
    const std::string& Message() const { return message_; }   // the `game` message; "" before the first Tick
    bool Starting() const { return state_ == "starting"; }
    bool Busy() const { return op_ != Op::None; }
    const std::string& Failure() const { return failed_; }   // why the last command failed, in words; "" when it did not

private:
    enum class Op { None, Closing, Killing, Relaunching, Starting };
    void Advance(const GameProbe& p, const Seen& seen);
    void Finish(const std::string& failed);
    void Publish(const GameProbe& p, const Seen& seen);
    void BeginLaunch();

    PcGame& pc_;
    PowerTimes t_;
    Clock clock_;
    Op op_ = Op::None;
    uint64_t opAt_ = 0, endedAt_ = 0;
    std::deque<uint64_t> attempts_;
    uint32_t rev_;
    std::string state_, body_, message_, failed_;
    static constexpr uint64_t kFailedNoteMs = 60000;
    uint64_t failedAt_ = 0;
    bool failedRunning_ = false, probedRunning_ = false;   // whether the game ran when the command failed; at the last probe
    uint64_t runningSince_ = 0, windowSince_ = 0, noWindowSince_ = 0, hungSince_ = 0, goneAt_ = 0, launcherSince_ = 0;
    bool wasRunning_ = false, hadWindow_ = false, seenProcess_ = false, updating_ = false, blocked_ = false;
    bool match_ = false, online_ = false, demo_ = false;
    SteamState steam_;
};
}  // namespace melange::launcher::phone
