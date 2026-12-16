#include "launcher/phone/main_phone.h"

#include <windows.h>
#include <objbase.h>

#include <atomic>

#include "launcher/app.h"
#include "launcher/phone/control.h"
#ifdef MELANGE_PHONE_DIRECT
#include "launcher/phone/direct_rtc.h"
#include "launcher/phone/firewall.h"
#endif
#include "launcher/phone/helper.h"
#include "launcher/phone/pc_game.h"
#include "launcher/launch.h"
#include "launcher/settings.h"
#include "launcher/setup/detect.h"
#include "launcher/setup/running.h"
#include "oasis/standalone/register.h"
#include "version.h"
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

constexpr ULONGLONG kTxWaitMs = 150000;

// launcher.launch for the phone (protocol section 10). "" once asked for, else plain words. No argument comes from the phone.
// `quit`: the helper's quit event, which ends a wait (setup stops the helper while it holds the folder).
std::string StartForPhone(const std::wstring& game, const std::wstring& quit) {
    if (!FileExists(game + L"\\WormsMayhem.exe")) return "The game isn't in its folder any more. Open Melange on your PC.";
    if (setup::GameRunning(game)) return {};
    // Melange.exe on this PC is writing the game folder (an install, a Store job, a plugin, the checks after the game
    // closed): its own Play waits for that, and so does this. It runs on its own thread, and the phone is shown
    // "starting" meanwhile; the wait is shorter than Power's for a process (startMs), so a refusal is said, not a
    // "didn't start". A restart has closed the game by now: giving up at once would leave it closed.
    for (const ULONGLONG until = GetTickCount64() + kTxWaitMs; app::TxHeldAnywhere();) {
        HANDLE q = OpenEventW(SYNCHRONIZE, FALSE, quit.c_str());
        const bool quitting = q && WaitForSingleObject(q, 0) == WAIT_OBJECT_0;
        if (q) CloseHandle(q);
        if (quitting || GetTickCount64() > until) return "Melange is still changing files in your game folder. Try again once it has finished.";
        Sleep(250);
    }
    setup::Context ctx;
    ctx.gameDir = game;
    ctx.payloadDir = ExeDir();
    ctx.selfExe = ExePath();
    ctx.version = MELANGE_VERSION;
    ctx.logsDir = oasis::standalone::LogsDir(game);
    ctx.storeOf = [](const std::wstring& dir) { return setup::StoreOf(dir, setup::SystemRegistry()); };
    ApplyLaa(ctx);
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // ShellExecute may need it
    std::string how, error;
    StartGameProcess(nullptr, game, &how, &error);
    if (SUCCEEDED(init)) CoUninitialize();
    return error;
}

#ifdef MELANGE_PHONE_TEST_HOOKS
// Stands in for Steam in test builds: the stand-in exe the test put in its own game folder, or the test's own command
// (MELANGE_PHONE_TEST_START: a test that runs real game copies starts them its own way).
std::string StartStandIn(const std::wstring& game, const std::wstring& command) {
    std::wstring cmd = command.empty() ? L"\"" + game + L"\\WormsMayhem.exe\"" : command;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, game.c_str(), &si, &pi)) return "no stand-in game";
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return {};
}

// Test builds only (CMake -DMELANGE_PHONE_TEST_HOOKS=ON; web/phone/test/full-turn.mjs): the addresses and the data folder
// come from the environment, the direct connection is off unless MELANGE_PHONE_TEST_DIRECT=1 and then stays on this PC
// (127.0.0.1, no STUN, so no firewall prompt), nothing is written to "start with Windows" and the game is taken to be running. Such a build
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
    // Never Steam and never the launcher's own start in a test build. MELANGE_PHONE_TEST_GAME=1: the phone may start and
    // restart the stand-in game of the test's folder, with short waits.
    c->pc.reset();
    if (env(L"MELANGE_PHONE_TEST_GAME") == L"1") {
        const std::wstring game = c->gameDir;
        const std::wstring start = env(L"MELANGE_PHONE_TEST_START");
        c->pc = std::make_shared<WinGame>(game, [game, start] { return StartStandIn(game, start); }, WinGame::SteamFn{});
        c->gameRunning = [game] { return setup::GameRunning(game); };
        if (start.empty()) {   // the stand-in is up and gone at once; a real game keeps the real waits
            c->powerTimes.probeMs = 300;
            c->powerTimes.hungMs = 2000;
            c->powerTimes.settledMs = 1000;
            c->powerTimes.closeMs = 4000;
            c->powerTimes.cooldownMs = 3000;
            c->powerTimes.attempts = 20;
        }
    }
    // Without it "starting the game" is a note left for the test, which opens its fake game.
    else c->startGame = [dir] { WriteAtomic(dir + L"\\start-game", "1"); };
    if (env(L"MELANGE_PHONE_TEST_FAST") == L"1") {
        c->social.friendsMs = c->social.cardMs = c->social.cardReplyMs = 500;
        c->social.inviteGapMs = 1000;
        c->social.emptyMs = 1000;
    }
    c->direct = {};
    c->video = {};
#ifdef MELANGE_PHONE_DIRECT
    if (env(L"MELANGE_PHONE_TEST_DIRECT") == L"1") {
        c->direct = RtcDirect("", "127.0.0.1");
        c->video = CaptureVideo(ExePath(), c->gameDir);   // of <the test's game folder>\WormsMayhem.exe
    }
#endif
    return true;
}
#endif
}  // namespace

int SubCommand(const std::vector<std::wstring>& args) {
#ifdef MELANGE_PHONE_DIRECT
    for (const auto& a : args) {
        if (a == L"--phone-capture") return CaptureMain(args);
        if (a == L"--phone-firewall") return FirewallMain(args);
    }
#else
    (void)args;
#endif
    return -1;
}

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
    if (!game.empty()) {
        auto pc = std::make_shared<WinGame>(game, [game, quit = c.names.quit] { return StartForPhone(game, quit); }, [game] { return ReadSteam(game); });
        pc->gaveUp = [] { ForgetStart(); };
        c.pc = std::move(pc);
    }
#ifdef MELANGE_PHONE_DIRECT
    // Only where the player has let this program through Windows Firewall (protocol section 8): no prompt can appear.
    if (FirewallState(ExePath()) == Firewall::Allowed) {
        c.direct = RtcDirect("stun.cloudflare.com:3478", "");
        c.video = CaptureVideo(ExePath(), c.gameDir);
    }
#endif
#ifdef MELANGE_PHONE_TEST_HOOKS
    if (!ApplyTestHooks(&c)) return 2;
#endif
    const std::atomic<bool> stop{false};
    const int rc = RunHelper(c, stop);
#ifdef MELANGE_PHONE_DIRECT
    ShutdownRtc();
#endif
    return rc;
}
}  // namespace melange::launcher::phone
