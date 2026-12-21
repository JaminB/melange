#pragma once
// Pressing Play in the game's own launcher (docs/phone-protocol.md section 10). Steam starts <game>\Launcher.exe, a settings
// window that waits for a click; whoever asked Steam for the game (the phone's helper, the Launch button) presses it, once.
// Only by a window message to that one button: no focus is taken, and no mouse or key is made up.
#include <windows.h>

#include <atomic>
#include <functional>
#include <set>
#include <string>
#include <utility>

namespace melange::launcher::play {
// A process as Windows cannot mix it up with a later one: its id and when it was made.
using Process = std::pair<DWORD, ULONGLONG>;
// The processes whose full image path is <game>\Launcher.exe.
std::set<Process> Launchers(const std::wstring& gameDir);
// The settings dialog of one of `of` that is on the screen: known by its control ids, never by its words (they may be
// translated). Null when there is none.
HWND Dialog(const std::set<Process>& of);
// The launcher's window is up, whoever opened it.
bool WindowUp(const std::wstring& gameDir);

struct Limits {
    int waitMs = 180000;          // for the launcher to appear, counted again while `updating`
    int updateMs = 30 * 60000;    // at most this long in all
    int settleMs = 400;           // the window is up this long before it is pressed
    int pollMs = 200;
    int askMs = 1000;             // how often `updating` is asked
};
enum class Result { Pressed, GameUp, TimedOut, Refused, Stopped };
// Waits for a launcher that is not in `before` and presses its Play, once. `before`: Launchers() from before the game was
// asked for, so one the player opened is never touched. Blocks; ends early when `gameUp` says so or *stop is set.
Result PressWhenUp(const std::wstring& gameDir, const std::set<Process>& before, const Limits& t, const std::function<bool()>& gameUp,
                   const std::function<bool()>& updating, const std::atomic<bool>* stop = nullptr);
}  // namespace melange::launcher::play
