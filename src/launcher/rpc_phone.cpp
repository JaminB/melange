// launcher.phone.*: the "Connect phone" page. The work is done by Melange.exe --phone, a process of its own that stays
// after this window closes; these methods start it, ask it things through request.json and read its status.json.
#include <windows.h>

#include <atomic>
#include <thread>

#include "launcher/app.h"
#include "launcher/phone/control.h"
#include "launcher/phone/firewall.h"
#include "launcher/rpc.h"
#include "launcher/util.h"
#include "tools/json_mini.h"

namespace melange::launcher::rpc {
namespace {
using oasis::Call;
using oasis::Result;

#ifdef MELANGE_PHONE_DIRECT
std::atomic<bool> g_asking{false};    // Windows' prompt is up
std::atomic<ULONGLONG> g_checked{0};  // when the rule was last looked at; 0: look again now
std::atomic<const char*> g_said{""};  // how the last prompt ended, when nothing came of it: "refused" or "failed"

// "asking", "allowed" or "ask": whether the phone may show the game's picture (protocol section 8).
const char* View(const std::wstring& game) {
    auto& checked = g_checked;
    static std::atomic<bool> allowed{false};
    if (g_asking) return "asking";
    if (const ULONGLONG now = GetTickCount64(); !checked || now - checked > 3000) {
        allowed = phone::FirewallState(phone::HelperExe(game)) == phone::Firewall::Allowed;
        checked = now;
    }
    return allowed ? "allowed" : "ask";
}

// A pairing code is on the PC's screen: for a first phone, or for a different one while one is paired.
bool CodeUp() {
    json::Value v;
    json::Error e;
    const json::Value* link = json::Parse(phone::ReadStatus(phone::DataDir()), &v, &e) ? v.Get("link") : nullptr;
    return phone::HelperRunning() && link && link->IsString() && !link->string.empty();
}

// The helper reads the rule when it starts. One with a code up is not stopped (the code would be gone, and with no phone
// paired EnsureRunning would not start it again): it is restarted once the code is used or has run out, if a phone is
// paired then. With none, it leaves by itself and the next start reads the rule.
void RestartForView(const std::wstring& game) {
    const ULONGLONG until = GetTickCount64() + 6 * 60 * 1000;   // longer than a code lives
    // (A helper with no phone and no code yet is about to show one, or to leave.)
    while (CodeUp() || (!phone::Paired(phone::DataDir()) && phone::HelperRunning())) {
        if (GetTickCount64() > until) return;
        Sleep(500);
    }
    if (!phone::Paired(phone::DataDir())) return;
    phone::StopHelper();
    phone::EnsureRunning(game);
}

// Asks Windows (its own thread: the prompt waits for the player), then restarts the helper.
void SetView(const std::wstring& game, bool on) {
    if (g_asking.exchange(true)) return;
    g_said = "";
    std::thread([game, on] {
        const phone::Asked asked = phone::AskFirewall(phone::HelperExe(game), on);
        // The rule itself is looked at, not only the answer: a change that took its time still reaches the helper.
        const bool changed = asked == phone::Asked::Done ||
                             (asked == phone::Asked::Failed && (phone::FirewallState(phone::HelperExe(game)) == phone::Firewall::Allowed) == on);
        if (!changed) g_said = asked == phone::Asked::Refused ? "refused" : "failed";
        const bool waits = CodeUp();
        if (changed && !waits) RestartForView(game);
        g_checked = 0;   // the answer is read again, not kept from before the prompt
        g_asking = false;
        if (changed && waits) RestartForView(game);
    }).detach();
}
#endif

// The helper's status.json, or a quiet stand-in when it has written none or is not running.
void Status(const Call&, Result& r, void*) {
    const std::wstring dir = phone::DataDir();
    const bool running = phone::HelperRunning();
    std::string s = phone::ReadStatus(dir);
    // A helper that was killed leaves a status behind: its code and its "connected" are no longer true.
    if (!running || s.empty()) {
        // Keep why it stopped, if it said.
        json::Value v;
        json::Error e;
        const json::Value* m = !s.empty() && json::Parse(s, &v, &e) ? v.Get("message") : nullptr;
        s = jsonmini::Obj().Bool("running", false).Bool("paired", phone::Paired(dir)).Str("message", m && m->IsString() ? m->string : std::string()).End();
    }
#ifdef MELANGE_PHONE_DIRECT
    if (const std::wstring game = app::GameDir(); !game.empty() && s.size() > 2 && s.front() == '{')
        s.insert(1, std::string("\"view\":\"") + View(game) + "\",\"viewSaid\":\"" + g_said.load() + "\",");
#endif
    r.json = s;
}

#ifdef MELANGE_PHONE_DIRECT
void AllowView(const Call&, Result& r, void*) {
    const std::wstring game = app::GameDir();
    if (game.empty() || !FileExists(game + L"\\Melange.exe")) return Fail(r, -32000, "Install Melange first.");
    SetView(game, true);
    r.json = "{}";
}

void StopView(const Call&, Result& r, void*) {
    const std::wstring game = app::GameDir();
    if (!game.empty()) SetView(game, false);
    r.json = "{}";
}
#endif

void Connect(const Call&, Result& r, void*) {
    const std::wstring game = app::GameDir();
    if (game.empty()) return Fail(r, -32000, "Choose your game folder first.");
    if (!FileExists(game + L"\\Melange.ini")) return Fail(r, -32000, "Install Melange first, then connect your phone.");
    phone::WriteRequest(phone::DataDir(), "pair");
    // Starts one, or nothing when one runs already (a second helper exits at once).
    if (!phone::HelperRunning() && !phone::SpawnHelper(phone::HelperExe(game), game)) {
        const DWORD e = GetLastError();
        // Not left for a helper started later for another reason: it would show a code nobody asked for.
        DeleteFileW((phone::DataDir() + L"\\request.json").c_str());
        return Fail(r, -32000, "Windows didn't let Melange start its phone helper: " + Win32Message(e));
    }
    r.json = "{}";
}

void Forget(const Call&, Result& r, void*) {
    if (phone::HelperRunning()) phone::WriteRequest(phone::DataDir(), "forget");
    else phone::ForgetPhone(app::GameDir());
    r.json = "{}";
}
}  // namespace

void InstallPhone() {
    oasis::AddMethod("launcher.phone.status", &Status, nullptr, oasis::kRpcServerThread);
    oasis::AddMethod("launcher.phone.connect", &Connect, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
    oasis::AddMethod("launcher.phone.forget", &Forget, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
#ifdef MELANGE_PHONE_DIRECT
    oasis::AddMethod("launcher.phone.allowView", &AllowView, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
    oasis::AddMethod("launcher.phone.stopView", &StopView, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
#endif
}
}  // namespace melange::launcher::rpc
