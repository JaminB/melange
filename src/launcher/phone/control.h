#pragma once
// How Melange.exe's window, its updater and the helper (another process) find each other: a named mutex says the helper
// runs, a named event asks it to quit, request.json carries "pair" and "forget" to it and status.json its state back.
// Also the start-with-Windows entry, so a paired phone never needs anything started by hand.
#include <string>

namespace melange::launcher::phone {
struct Names {
    std::wstring mutex = L"Local\\Melange-Phone";
    std::wstring quit = L"Local\\Melange-Phone-Quit";
};
std::wstring DataDir();   // %LOCALAPPDATA%\Melange\phone

void WriteRequest(const std::wstring& dataDir, const std::string& cmd);
std::string TakeRequest(const std::wstring& dataDir);   // "" when none
std::string ReadStatus(const std::wstring& dataDir);    // "" when the helper has written none

bool HelperRunning(const Names& n = {});
// Asks a running helper to quit and waits for it. True when none is left.
bool StopHelper(const Names& n = {}, int timeoutMs = 8000);
bool SpawnHelper(const std::wstring& exe, const std::wstring& gameDir);
// The HKCU Run entry "MelangePhone". `on` false removes it.
void SetAutostart(bool on, const std::wstring& exe, const std::wstring& gameDir);
// <game>\Melange.exe when there is one, else this exe.
std::wstring HelperExe(const std::wstring& gameDir);
bool Paired(const std::wstring& dataDir);
// Starts the helper when a phone is paired and none runs; restarts one that serves another game folder.
void EnsureRunning(const std::wstring& gameDir);
// Melange's window is closing. With no phone paired the code on it is cancelled and Oasis put back.
void CloseUnpaired(const std::wstring& dataDir = DataDir(), const Names& n = {});
// "Forget phone" with no helper running, or the player removed Melange: no helper, no pairing, no friends' links, no start
// with Windows. `gameDir`: where a helper can be started to delete the friends' mailbox at the relay (empty: none is).
void ForgetPhone(const std::wstring& gameDir = {});

// Stops the helper while Melange's files are being replaced or removed (it runs from the game folder), and starts it
// again afterwards.
class Paused {
public:
    explicit Paused(std::wstring gameDir);
    ~Paused();

private:
    std::wstring game_;
};
}  // namespace melange::launcher::phone
