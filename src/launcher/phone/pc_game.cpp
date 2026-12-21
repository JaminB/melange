#include "launcher/phone/pc_game.h"

#include <tlhelp32.h>

#include <chrono>
#include <vector>

#include "launcher/phone/log.h"
#include "launcher/play.h"
#include "launcher/setup/running.h"
#include "launcher/util.h"

namespace melange::launcher::phone {
namespace {
struct Windows {
    const std::map<DWORD, HANDLE>* games;
    std::vector<HWND> found;
};
// The top-level windows on the screen that belong to the game's processes.
BOOL CALLBACK Collect(HWND w, LPARAM p) {
    auto* s = reinterpret_cast<Windows*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (s->games->count(pid) && IsWindowVisible(w)) s->found.push_back(w);
    return TRUE;
}
std::vector<HWND> WindowsOf(const std::map<DWORD, HANDLE>& games) {
    Windows s{&games, {}};
    if (!games.empty()) EnumWindows(&Collect, reinterpret_cast<LPARAM>(&s));
    return s.found;
}
// An exception nobody handled ends a process with its code; abort() ends it with 3.
bool BadExit(DWORD code) { return code >= 0x80000000u || code == 3; }
}  // namespace

WinGame::WinGame(std::wstring gameDir, LaunchFn launch, SteamFn steam)
    : dir_(std::move(gameDir)), image_(dir_.empty() ? std::wstring() : PathKey(dir_ + L"\\WormsMayhem.exe")), launch_(std::move(launch)),
      steam_(std::move(steam)) {}

WinGame::~WinGame() {
    for (const auto& [pid, h] : seen_) CloseHandle(h);
}

bool WinGame::IsTheGame(HANDLE process, bool* another) const {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = MAX_PATH * 2;
    if (image_.empty() || !QueryFullProcessImageNameW(process, 0, buf, &n)) return false;
    const bool same = PathKey(std::wstring(buf, n)) == image_;
    if (another) *another = !same;
    return same;
}

GameProbe WinGame::Probe() {
    for (auto it = seen_.begin(); it != seen_.end();) {
        if (WaitForSingleObject(it->second, 0) != WAIT_OBJECT_0) {
            ++it;
            continue;
        }
        DWORD code = 0;
        crashed_ = GetExitCodeProcess(it->second, &code) && BadExit(code);
        Log("the game ended with code " + std::to_string(code));
        CloseHandle(it->second);
        it = seen_.erase(it);
    }
    bool elsewhere = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof pe;
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            if (_wcsicmp(pe.szExeFile, L"WormsMayhem.exe") != 0 || seen_.count(pe.th32ProcessID)) continue;
            HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pe.th32ProcessID);
            if (!p) continue;
            const bool alive = WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
            bool another = false;
            if (IsTheGame(p, &another) && alive) seen_[pe.th32ProcessID] = p;
            else CloseHandle(p);
            elsewhere |= another && alive;
        }
        CloseHandle(snap);
    }
    GameProbe out;
    // Melange's own mutex covers a game Windows will not let us look at.
    out.running = !seen_.empty() || setup::MelangeLoaded(dir_);
    for (HWND w : WindowsOf(seen_)) {
        out.window = true;
        out.hung |= IsHungAppWindow(w) != FALSE;
    }
    if (!out.running) {
        const auto launchers = play::Launchers(dir_);
        out.launcherUp = !launchers.empty();
        out.launcher = play::Dialog(launchers) != nullptr;
    }
    out.elsewhere = elsewhere;
    if (out.running) crashed_ = false;
    out.crashed = crashed_;
    return out;
}

void WinGame::Launch() {
    if (launching_.valid() && launching_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    crashed_ = false;
    Log("starting the game, asked by the phone");
    launching_ = std::async(std::launch::async, launch_);
}

bool WinGame::LaunchFailed(std::string* words) {
    if (!launching_.valid() || launching_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    *words = launching_.get();
    if (!words->empty()) Log("the game could not be started: " + *words);
    return !words->empty();
}

void WinGame::Close() {
    Log("asking the game to close, asked by the phone");
    for (HWND w : WindowsOf(seen_))
        if (!GetWindow(w, GW_OWNER)) PostMessageW(w, WM_CLOSE, 0, 0);
}

void WinGame::Kill() {
    for (const auto& [pid, held] : seen_) {
        // `held` keeps the id from being reused; the path is still checked on the handle that ends it.
        HANDLE p = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!p) {
            Log("the game did not close and Windows will not let Melange end it (error " + std::to_string(GetLastError()) + ")");
            continue;
        }
        if (IsTheGame(p)) {
            Log("the game did not close by itself: ending it");
            TerminateProcess(p, 1);
        }
        CloseHandle(p);
    }
}
}  // namespace melange::launcher::phone
