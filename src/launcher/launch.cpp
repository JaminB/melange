#include "launcher/launch.h"

#include <shellapi.h>

#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "core/log.h"
#include "launcher/play.h"
#include "launcher/setup/detect.h"
#include "launcher/setup/laa.h"
#include "launcher/setup/running.h"
#include "launcher/util.h"

namespace melange::launcher {
std::string ApplyLaa(const setup::Context& ctx) {
    const std::wstring& game = ctx.gameDir;
    const bool want = setup::IniWantsLaa(game);
    if (!want && !setup::LaaMarkerPresent(game)) return {};
    const setup::LaaResult res = setup::EnsureLaa(ctx, want);
    if (!res.ok) {
        LOG_WARN("[laa] not applied at launch: %s", res.message.c_str());
        return "failed:" + res.message;
    }
    return res.changed ? res.state : std::string();
}

namespace {
std::mutex g_watchLock;
std::shared_ptr<std::atomic<bool>> g_watchStop;   // of the watch for the last start's launcher
// The last watch ends; the new one's flag.
std::shared_ptr<std::atomic<bool>> NewWatch() {
    std::lock_guard lk(g_watchLock);
    if (g_watchStop) *g_watchStop = true;
    return g_watchStop = std::make_shared<std::atomic<bool>>(false);
}
}  // namespace

void ForgetStart() { NewWatch(); }

bool StartGameProcess(HWND owner, const std::wstring& game, std::string* how, std::string* error) {
    if (setup::StoreOf(game, setup::SystemRegistry()) == "steam") {
        // Noted first: a launcher that is open already is the player's own.
        const std::set<play::Process> before = play::Launchers(game);
        const auto h = reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", L"steam://rungameid/70600", nullptr, nullptr, SW_SHOWNORMAL));
        if (h <= 32) return *error = "Steam didn't start the game. Is Steam installed?", false;
        *how = "steam";
        // Steam starts the game's own launcher, which waits for a click on Play.
        std::thread([game, before, stop = NewWatch()] {
            const play::Result r = play::PressWhenUp(game, before, {}, [game] { return setup::GameRunning(game); }, [game] { return ReadSteam(game).updating; }, stop.get());
            const char* words[] = {"pressed Play", "the game is up", "no launcher of its own start was seen", "Windows did not let Melange press Play", "stopped"};
            LOG_INFO("[launch] the game's launcher: %s", words[static_cast<int>(r)]);
        }).detach();
        return true;
    }
    std::wstring cmd = L"\"" + game + L"\\WormsMayhem.exe\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, game.c_str(), &si, &pi))
        return *error = "Could not start the game: " + Win32Message(GetLastError()), false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    *how = "exe";
    return true;
}

namespace {
DWORD SteamValue(const wchar_t* sub, const wchar_t* name) {
    DWORD value = 0, size = sizeof value;
    const std::wstring key = std::wstring(L"Software\\Valve\\Steam") + sub;
    return RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS ? value : 0;
}

// "StateFlags" of steamapps\appmanifest_70600.acf, two folders above the game (steamapps\common\<game>).
bool ManifestSaysUpdating(const std::wstring& gameDir) {
    std::string text;
    if (!ReadAll(Parent(Parent(gameDir)) + L"\\appmanifest_70600.acf", &text, 1u << 20)) return false;
    const size_t at = text.find("\"StateFlags\"");
    if (at == std::string::npos) return false;
    const size_t open = text.find('"', at + 12);
    if (open == std::string::npos) return false;
    // Steam's flags: update required 2, running 256, paused 512, started 1024.
    return (strtoul(text.c_str() + open + 1, nullptr, 10) & (2 | 256 | 512 | 1024)) != 0;
}
}  // namespace

phone::SteamState ReadSteam(const std::wstring& game) {
    phone::SteamState s;
    s.used = setup::StoreOf(game, setup::SystemRegistry()) == "steam";
    if (!s.used) return s;
    const DWORD pid = SteamValue(L"\\ActiveProcess", L"pid");
    HANDLE p = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    DWORD code = 0;
    s.running = p && GetExitCodeProcess(p, &code) && code == STILL_ACTIVE;
    if (p) CloseHandle(p);
    s.signedIn = s.running && SteamValue(L"\\ActiveProcess", L"ActiveUser") != 0;
    s.updating = SteamValue(L"\\Apps\\70600", L"Updating") != 0 || ManifestSaysUpdating(game);
    s.appRunning = s.running && SteamValue(L"\\Apps\\70600", L"Running") != 0;
    return s;
}
}  // namespace melange::launcher
