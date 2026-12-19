#pragma once
// The body of Melange.exe --phone: turns Oasis on in the game's Melange.ini, keeps the relay and the game connected for
// ever, pairs a phone when asked, lets in the guests that phone invites, and writes what the launcher shows to status.json.
// One thread owns everything; the receive threads of the relay and the game only queue events for it.
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "launcher/phone/control.h"
#include "launcher/phone/direct.h"
#include "launcher/phone/power.h"
#include "launcher/phone/social.h"
#include "launcher/phone/store.h"
#include "launcher/phone/video.h"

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
    // For tests: stands in for the start of section 10 when a lobby is asked for or an invite accepted while the game is
    // closed (section 11). Empty: `pc` starts it; with neither the player is told to start it.
    std::function<void()> startGame;
    SocialTimes social;
    int tickMs = 200;
    int pairingMs = 5 * 60 * 1000;
    int inviteMs = 5 * 60 * 1000;   // a guest's code (section 15)
    // A party's door (section 15).
    uint64_t doorMs = kDoorMs;         // it closes by itself after this, and at the first new phone after doorKnocksMax
    int doorKnocks = 30, doorKnocksMore = 10, doorKnocksMax = 90;   // after so many new ones, and after each ten more, it rests
    uint64_t doorRestMs = kDoorRestMs;
    int doorWaitMs = 10 * 60 * 1000;   // who was not let in for this long makes room when somebody else knocks
    int doorHelloMs = 2000;            // four hellos at once, then one in this time
    int doorClaimMs = 3000;            // the wait for a new room at the relay
    int doorAwayMs = 10 * 60 * 1000;   // who waits and is away this long is out
    int goneAgainMs = 2000;            // the pause before the turn of somebody who is gone is answered for them again
    std::function<bool(Keys*)> newKeys;   // for tests: stands in for NewKeys where a guest's or a door's room is made
    int restartHintMs = 20000;   // how long a running game may be silent before "restart the game"
    DirectFactory direct;        // empty (no firewall rule, or built without it): the relay only
    int directSilenceMs = 8000;  // a direct channel this quiet is given up
    int directSetupMs = 30000;   // and an attempt that has not come up by then
    VideoFactory video;          // empty: no live video (it needs the direct connection)
    int videoRetryMs = 3000;     // the wait before looking for the game's window again
    int videoLingerMs = 5000;    // the capture goes on this long after a guest, the last who watched, has left
    int videoFarMs = 10000;      // a guest's line this long far below the others' gives up the picture
    int videoSlowMs = 10000;     // a line this long under kVideoSlowKbps stops the video
    std::shared_ptr<PcGame> pc;  // empty: the phone cannot start or restart the game
    PowerTimes powerTimes;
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
