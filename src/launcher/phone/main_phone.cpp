#include "launcher/phone/main_phone.h"

#include <windows.h>

#include <atomic>

#include "launcher/phone/control.h"
#include "launcher/phone/helper.h"
#include "launcher/settings.h"
#include "launcher/setup/running.h"
#include "launcher/util.h"

// The addresses built into the helper (CMake: MELANGE_PHONE_APP_URL, MELANGE_PHONE_RELAY_URL).
#ifndef MELANGE_PHONE_APP_URL
#error MELANGE_PHONE_APP_URL is not defined
#endif

namespace melange::launcher::phone {
namespace {
// The pack: a file beside Melange.exe or in the game folder, else the one built into this exe.
std::string LoadPack(const std::wstring& gameDir) {
    for (const std::wstring& p : {ExeDir() + L"\\res\\puzzles.jsonl", gameDir + L"\\Melange\\puzzles.jsonl"}) {
        std::string s;
        if (ReadAll(p, &s, 32u << 20) && !s.empty()) return s;
    }
    HRSRC r = FindResourceW(nullptr, L"PHONE_PUZZLES", MAKEINTRESOURCEW(10));
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    return data ? std::string(static_cast<const char*>(data), SizeofResource(nullptr, r)) : std::string();
}

#ifdef MELANGE_PHONE_TEST_HOOKS
// Test builds only (CMake -DMELANGE_PHONE_TEST_HOOKS=ON; web/phone/test/full-turn.mjs): the addresses and the data folder
// come from the environment, nothing is written to "start with Windows" and the game is taken to be running. Such a build
// does nothing without all three, so it can never touch a real pairing.
bool ApplyTestHooks(HelperConfig* c) {
    auto env = [](const wchar_t* name) {
        wchar_t b[1024];
        const DWORD n = GetEnvironmentVariableW(name, b, 1024);
        return n && n < 1024 ? std::wstring(b, n) : std::wstring();
    };
    const std::wstring dir = env(L"MELANGE_PHONE_TEST_DIR"), app = env(L"MELANGE_PHONE_TEST_APP"), relay = env(L"MELANGE_PHONE_TEST_RELAY");
    if (dir.empty() || app.empty() || relay.empty()) return false;
    c->dataDir = dir;
    c->appUrl = Narrow(app);
    c->relayUrl = Narrow(relay);
    const std::wstring id = std::to_wstring(GetCurrentProcessId());
    c->names.mutex = L"Local\\Melange-Phone-Test-" + id;
    c->names.quit = L"Local\\Melange-Phone-Test-Quit-" + id;
    c->autostart = [](bool) {};
    c->gameRunning = [] { return true; };
    return true;
}
#endif
}  // namespace

bool IsPhoneCommand(const std::vector<std::wstring>& args) {
    for (const auto& a : args)
        if (a == L"--phone") return true;
    return false;
}

int Main(const std::vector<std::wstring>& args) {
    HelperConfig c;
    c.appUrl = MELANGE_PHONE_APP_URL;
    c.relayUrl = MELANGE_PHONE_RELAY_URL;
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == L"--game") c.gameDir = FullPath(args[++i]);
    }
    if (c.gameDir.empty()) {
        Settings s;
        LoadSettings(SettingsPath(), &s);
        c.gameDir = FileExists(ExeDir() + L"\\WormsMayhem.exe") ? ExeDir() : s.gameDir;
    }
    c.dataDir = DataDir();
    c.puzzles = LoadPack(c.gameDir);
    const std::wstring exe = HelperExe(c.gameDir), game = c.gameDir;
    c.autostart = [exe, game](bool on) { SetAutostart(on, exe, game); };
    c.gameRunning = [game] { return setup::GameRunning(game); };
#ifdef MELANGE_PHONE_TEST_HOOKS
    if (!ApplyTestHooks(&c)) return 2;
#endif
    const std::atomic<bool> stop{false};
    return RunHelper(c, stop);
}
}  // namespace melange::launcher::phone
