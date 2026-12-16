#include "launcher/play.h"

#include <tlhelp32.h>

#include "launcher/util.h"

namespace melange::launcher::play {
namespace {
// Launcher.exe's dialog (resource 102): Play is IDOK, beside Cancel, the resolution and shadow lists, the picture and the
// check boxes. A message box has an IDOK too, and none of the others.
constexpr int kPlay = IDOK;
constexpr int kSettings[] = {1008, 1017, 1020, 1021};

bool IsButton(HWND w) {
    wchar_t cls[16] = {};
    return w && GetClassNameW(w, cls, 16) && _wcsicmp(cls, L"Button") == 0;
}
bool IsSettings(HWND w) {
    for (const int id : kSettings)
        if (!GetDlgItem(w, id)) return false;
    return IsButton(GetDlgItem(w, kPlay));
}

struct Search {
    const std::set<Process>* of;
    HWND found = nullptr;
};
BOOL CALLBACK Look(HWND w, LPARAM p) {
    auto* s = reinterpret_cast<Search*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    const auto it = s->of->lower_bound({pid, 0});
    if (it == s->of->end() || it->first != pid || !IsWindowVisible(w) || !IsSettings(w)) return TRUE;
    s->found = w;
    return FALSE;
}
}  // namespace

std::set<Process> Launchers(const std::wstring& gameDir) {
    std::set<Process> out;
    if (gameDir.empty()) return out;
    const std::wstring want = PathKey(gameDir + L"\\Launcher.exe");
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"Launcher.exe") != 0) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH * 2];
        DWORD n = MAX_PATH * 2;
        FILETIME made{}, gone{}, kernel{}, user{};
        if (QueryFullProcessImageNameW(p, 0, path, &n) && PathKey(std::wstring(path, n)) == want && GetProcessTimes(p, &made, &gone, &kernel, &user))
            out.insert({pe.th32ProcessID, static_cast<ULONGLONG>(made.dwHighDateTime) << 32 | made.dwLowDateTime});
        CloseHandle(p);
    }
    CloseHandle(snap);
    return out;
}

HWND Dialog(const std::set<Process>& of) {
    Search s{&of};
    if (!of.empty()) EnumWindows(&Look, reinterpret_cast<LPARAM>(&s));
    return s.found;
}

bool WindowUp(const std::wstring& gameDir) { return Dialog(Launchers(gameDir)) != nullptr; }

Result PressWhenUp(const std::wstring& gameDir, const std::set<Process>& before, const Limits& t, const std::function<bool()>& gameUp,
                   const std::function<bool()>& updating, const std::atomic<bool>* stop) {
    const ULONGLONG began = GetTickCount64();
    ULONGLONG until = began + static_cast<ULONGLONG>(t.waitMs), seen = 0, ask = began;
    HWND was = nullptr;
    for (;; Sleep(static_cast<DWORD>(t.pollMs))) {
        if (stop && *stop) return Result::Stopped;
        if (gameUp && gameUp()) return Result::GameUp;
        const ULONGLONG now = GetTickCount64();
        std::set<Process> fresh = Launchers(gameDir);
        for (const Process& p : before) fresh.erase(p);
        const HWND dialog = Dialog(fresh);
        if (dialog != was) was = dialog, seen = now;
        if (dialog && now - seen >= static_cast<ULONGLONG>(t.settleMs)) {
            const HWND button = GetDlgItem(dialog, kPlay);
            if (IsWindowEnabled(button)) return PostMessageW(button, BM_CLICK, 0, 0) ? Result::Pressed : Result::Refused;
        }
        if (updating && now >= ask && now - began < static_cast<ULONGLONG>(t.updateMs)) {
            ask = now + static_cast<ULONGLONG>(t.askMs);
            if (updating()) until = now + static_cast<ULONGLONG>(t.waitMs);   // so the whole wait starts when the update ends
        }
        if (now >= until) return Result::TimedOut;
    }
}
}  // namespace melange::launcher::play
