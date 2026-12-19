#pragma once
// The real PcGame (power.h): the processes of <game folder>\WormsMayhem.exe. How the game is started and what Steam says
// are given to it, so the self-test can drive it with a stand-in game and never touch the real one or Steam.
#include <windows.h>

#include <functional>
#include <future>
#include <map>
#include <string>

#include "launcher/phone/power.h"

namespace melange::launcher::phone {
class WinGame : public PcGame {
public:
    using LaunchFn = std::function<std::string()>;   // "" when asked for, else plain words; runs on its own thread
    using SteamFn = std::function<SteamState()>;
    WinGame(std::wstring gameDir, LaunchFn launch, SteamFn steam);
    ~WinGame() override;
    GameProbe Probe() override;
    SteamState Steam() override { return steam_ ? steam_() : SteamState{}; }
    void Launch() override;
    bool LaunchFailed(std::string* words) override;
    void Close() override;
    void Kill() override;
    void GaveUp() override { if (gaveUp) gaveUp(); }
    std::function<void()> gaveUp;   // set before the helper runs

private:
    bool IsTheGame(HANDLE process, bool* another = nullptr) const;   // another: it is one of a different folder

    std::wstring dir_, image_;   // image_: PathKey of <dir>\WormsMayhem.exe
    LaunchFn launch_;
    SteamFn steam_;
    std::future<std::string> launching_;
    std::map<DWORD, HANDLE> seen_;   // held open: the id cannot be reused, and the exit code can be read
    bool crashed_ = false;
};
}  // namespace melange::launcher::phone
