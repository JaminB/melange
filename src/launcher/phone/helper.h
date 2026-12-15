#pragma once
// The body of Melange.exe --phone: turns Oasis on in the game's Melange.ini, keeps the relay and the game connected for
// ever, pairs a phone when asked, and writes what the launcher shows to status.json. One thread owns everything; the
// relay's and the game's receive threads only queue events for it.
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "launcher/phone/control.h"

namespace melange::launcher::phone {
struct HelperConfig {
    std::wstring dataDir;    // keys.bin, status.json, request.json, phone.log
    std::wstring gameDir;
    std::string appUrl;      // https://..., the phone app
    std::string relayUrl;    // wss://..., the relay
    std::string puzzles;     // the pack's text
    Names names;
    std::function<void(bool on)> autostart;   // start-with-Windows on or off
    std::function<bool()> gameRunning;
    int tickMs = 200;
    int pairingMs = 5 * 60 * 1000;
    int restartHintMs = 20000;   // how long a running game may be silent before "restart the game"
};

// Turns on what the helper needs in <game>\Melange.ini: [Oasis] Enabled and AutoStart, only where they are off, noting
// the earlier values in <dataDir>\oasis.json first. *changed says the file was rewritten. False with plain words when
// it cannot.
bool EnableOasis(const std::wstring& gameDir, const std::wstring& dataDir, bool* changed, std::string* why);
// Puts the noted values back (Forget phone, uninstall), leaving alone what was changed again since.
void RestoreOasis(const std::wstring& dataDir);

// Runs until `stop`, the quit event, "forget", or an unused pairing code ran out with no phone paired. Returns the exit
// code. A second helper exits at once: the first one takes its requests.
int RunHelper(const HelperConfig& cfg, const std::atomic<bool>& stop);
}  // namespace melange::launcher::phone
