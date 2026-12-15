// launcher.phone.*: the "Connect phone" page. The work is done by Melange.exe --phone, a process of its own that stays
// after this window closes; these methods start it, ask it things through request.json and read its status.json.
#include <windows.h>

#include "launcher/app.h"
#include "launcher/phone/control.h"
#include "launcher/rpc.h"
#include "launcher/util.h"
#include "tools/json_mini.h"

namespace melange::launcher::rpc {
namespace {
using oasis::Call;
using oasis::Result;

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
    r.json = s;
}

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
    else phone::ForgetPhone();
    r.json = "{}";
}
}  // namespace

void InstallPhone() {
    oasis::AddMethod("launcher.phone.status", &Status, nullptr, oasis::kRpcServerThread);
    oasis::AddMethod("launcher.phone.connect", &Connect, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
    oasis::AddMethod("launcher.phone.forget", &Forget, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
}
}  // namespace melange::launcher::rpc
