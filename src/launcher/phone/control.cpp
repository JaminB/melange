#include "launcher/phone/control.h"

#include <windows.h>

#include "launcher/phone/helper.h"
#include "launcher/phone/social.h"
#include "launcher/phone/store.h"
#include "launcher/util.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace melange::launcher::phone {
namespace {
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"MelangePhone";

std::wstring CommandLine(const std::wstring& exe, std::wstring gameDir) {
    // A trailing backslash would escape the closing quote ("D:\").
    if (!gameDir.empty() && gameDir.back() == L'\\') gameDir += L'\\';
    return L"\"" + exe + L"\" --phone --game \"" + gameDir + L"\"";
}
}  // namespace

std::wstring DataDir() { return AppDataDir() + L"\\phone"; }

void WriteRequest(const std::wstring& dir, const std::string& cmd) {
    MakeDirs(dir);
    WriteAtomic(dir + L"\\request.json", jsonmini::Obj().Str("cmd", cmd).End());
}

std::string TakeRequest(const std::wstring& dir) {
    const std::wstring path = dir + L"\\request.json";
    std::string text;
    if (!ReadAll(path, &text, 4096)) return {};
    DeleteFileW(path.c_str());
    json::Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e)) return {};
    const json::Value* c = v.Get("cmd");
    return c && c->IsString() ? c->string : std::string();
}

std::string ReadStatus(const std::wstring& dir) {
    std::string text;
    json::Value v;
    json::Error e;
    if (!ReadAll(dir + L"\\status.json", &text, 1u << 20) || !json::Parse(text, &v, &e) || !v.IsObject()) return {};
    return text;
}

bool HelperRunning(const Names& n) {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, n.mutex.c_str());
    if (!m) return false;
    CloseHandle(m);
    return true;
}

bool StopHelper(const Names& n, int timeoutMs) {
    if (!HelperRunning(n)) return true;
    HANDLE quit = OpenEventW(EVENT_MODIFY_STATE, FALSE, n.quit.c_str());
    if (quit) SetEvent(quit);
    const ULONGLONG until = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    while (HelperRunning(n) && GetTickCount64() < until) Sleep(50);
    if (quit) CloseHandle(quit);
    return !HelperRunning(n);
}

bool SpawnHelper(const std::wstring& exe, const std::wstring& gameDir) {
    std::wstring cmd = CommandLine(exe, gameDir);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const std::wstring cwd = Parent(exe);
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, cwd.c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void SetAutostart(bool on, const std::wstring& exe, const std::wstring& gameDir) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    if (on) {
        const std::wstring cmd = CommandLine(exe, gameDir);
        RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

std::wstring HelperExe(const std::wstring& gameDir) {
    const std::wstring inGame = gameDir + L"\\Melange.exe";
    return !gameDir.empty() && FileExists(inGame) ? inGame : ExePath();
}

bool Paired(const std::wstring& dir) {
    Keys k;
    return LoadKeys(dir, &k) && !k.device.empty();
}

void EnsureRunning(const std::wstring& gameDir) {
    if (!Paired(DataDir())) {
        // A helper that was killed with its code up has not put Oasis back itself.
        if (!HelperRunning()) RestoreOasis(DataDir());
        return;
    }
    if (gameDir.empty()) return;
    if (HelperRunning()) {
        json::Value v;
        json::Error e;
        const std::string s = ReadStatus(DataDir());
        const json::Value* g = !s.empty() && json::Parse(s, &v, &e) ? v.Get("gameDir") : nullptr;
        if (!g || !g->IsString() || PathKey(Widen(g->string)) == PathKey(gameDir)) return;
        if (!StopHelper()) return;
    }
    SpawnHelper(HelperExe(gameDir), gameDir);
}

void CloseUnpaired(const std::wstring& dataDir, const Names& n) {
    if (Paired(dataDir) || !StopHelper(n)) return;
    RestoreOasis(dataDir);
}

void ForgetPhone(const std::wstring& gameDir) {
    StopHelper();
    // The friends' side too (section 11): no link is kept for a phone paired later. The mailbox is deleted at the relay
    // by a helper: started now when there is one to start, and again at each login until it is gone.
    const bool boxLeft = ForgetFriendsOffline(DataDir());
    DeleteGuests(DataDir());   // and everyone who came in by that phone's code
    DeleteKeys(DataDir());
    RestoreOasis(DataDir());
    DeleteFileW((DataDir() + L"\\status.json").c_str());
    DeleteFileW((DataDir() + L"\\request.json").c_str());
    const std::wstring exe = HelperExe(gameDir);
    if (boxLeft && !gameDir.empty() && FileExists(exe)) {
        SetAutostart(true, exe, gameDir);
        SpawnHelper(exe, gameDir);
    } else {
        SetAutostart(false, {}, {});
    }
}

Paused::Paused(std::wstring gameDir) : game_(std::move(gameDir)) { StopHelper(); }
Paused::~Paused() { EnsureRunning(game_); }
}  // namespace melange::launcher::phone
