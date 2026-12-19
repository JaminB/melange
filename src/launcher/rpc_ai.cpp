// ai.*: Settings > AI. The API key the in-game AI prompt uses when Claude Code is not installed ([AI] ApiKey in
// Melange.ini, stored as dpapi:<base64>, never returned), whether Claude Code was found and which version, and the model.
// The key is written with the game closed only: the game rewrites Melange.ini when it exits. Nothing here logs or echoes
// the key; a test is one GET /v1/models, which costs nothing.
#include <windows.h>

#include <mutex>

#include "ai/backend_claude.h"
#include "core/log.h"
#include "core/secrets.h"
#include "launcher/app.h"
#include "launcher/rpc.h"
#include "launcher/setup/running.h"
#include "launcher/util.h"
#include "oasis/rpc/ini_edit.h"
#include "oasis/standalone/register.h"
#include "store/fetch.h"
#include "tools/json_mini.h"

namespace melange::launcher::rpc {
namespace {
using oasis::Call;
using oasis::Result;
namespace sa = oasis::standalone;

constexpr char kSection[] = "AI";
constexpr char kKey[] = "ApiKey";
constexpr char kApiUrl[] = "https://api.anthropic.com/v1/models?limit=1";
constexpr char kApiVersion[] = "2023-06-01";
constexpr size_t kMaxKey = 400;

// Claude Code is looked for when the page first asks and again after a minute (a `claude` installed meanwhile shows).
struct ClaudeCache {
    std::mutex mx;
    bool have = false;
    uint64_t at = 0;
    std::string pathSetting;
    ai::claude::Detected d;
};
ClaudeCache g_claude;

ai::claude::Detected Claude(const std::string& claudePath) {
    std::lock_guard lk(g_claude.mx);
    const uint64_t now = GetTickCount64();
    if (!g_claude.have || g_claude.pathSetting != claudePath || (!g_claude.d.found && now - g_claude.at > 60000)) {
        g_claude.d = ai::claude::Detect(ai::claude::SearchFromEnv(claudePath));
        g_claude.have = true;
        g_claude.at = now;
        g_claude.pathSetting = claudePath;
    }
    return g_claude.d;
}

// "set" | "unset" | "unreadable" (a dpapi: value that this Windows account cannot decrypt).
std::string KeyState(const std::wstring& game) {
    const std::string raw = game.empty() ? std::string() : sa::IniGet(game, kSection, kKey, "");
    if (raw.empty()) return "unset";
    std::string plain;
    if (!secrets::Unprotect(raw, &plain)) return "unreadable";
    SecureZeroMemory(plain.data(), plain.size());
    return "set";
}

std::string StateJson(const std::wstring& game) {
    const std::string backend = game.empty() ? "auto" : sa::IniGet(game, kSection, "Backend", "auto");
    const std::string model = game.empty() ? "claude-opus-5-5" : sa::IniGet(game, kSection, "Model", "claude-opus-5-5");
    const std::string claudePath = game.empty() ? std::string() : sa::IniGet(game, kSection, "ClaudePath", "");
    const ai::claude::Detected d = Claude(claudePath);
    jsonmini::Obj c;
    c.Bool("found", d.found);
    if (d.found) c.Str("version", d.versionText).Str("path", d.path);
    const std::string key = KeyState(game);
    // What the game would use (Backend=auto: Claude Code when found, else the key).
    std::string active = "none";
    if (backend == "api") active = key == "set" ? "api" : "none";
    else if (backend != "off") active = d.found ? "claude-code" : key == "set" ? "api" : "none";
    jsonmini::Obj o;
    o.Str("backend", backend).Str("active", active).Str("model", model).Raw("claude", c.End()).Str("apiKey", key)
        .Bool("melangeIni", !game.empty() && FileExists(game + L"\\Melange.ini"))
        .Bool("running", !game.empty() && setup::GameRunning(game));
    const std::string gate = app::WriteGate();
    if (!gate.empty()) o.Str("refused", gate);
    return o.End();
}

void Status(const Call&, Result& r, void*) { r.json = StateJson(app::GameDir()); }

// Writes [AI] ApiKey = stored ("" clears it) with the rest of Melange.ini untouched.
bool WriteKey(const std::wstring& game, const std::string& stored, std::string* err) {
    const std::wstring path = game + L"\\Melange.ini";
    std::string bytes;
    if (!ReadAll(path, &bytes, 4u << 20)) return *err = "Melange.ini could not be read.", false;
    oasis::ini::Encoding enc{};
    const std::string text = oasis::ini::Decode(bytes, &enc);
    const std::string next = oasis::ini::Set(text, kSection, kKey, stored);
    std::string out;
    if (!oasis::ini::Encode(next, enc, &out)) return *err = "Melange.ini could not be written in its encoding.", false;
    if (const unsigned long w = WriteAtomic(path, out)) return *err = "Could not write Melange.ini: " + Win32Message(w), false;
    return true;
}

bool ValidKey(const std::string& k) {
    if (k.size() < 14 || k.size() > kMaxKey || k.compare(0, 7, "sk-ant-") != 0) return false;
    for (const unsigned char ch : k)
        if (!(isalnum(ch) || ch == '_' || ch == '-')) return false;
    return true;
}

// The shared front of setKey and clearKey: the folder, the write gate and the transaction lock.
bool Prepare(Result& r, std::wstring* game, std::unique_lock<app::TxMutex>* lk) {
    *game = app::GameDir();
    if (game->empty()) return Fail(r, -32000, "Choose the game folder first."), false;
    if (const std::string gate = app::WriteGate(); !gate.empty()) return Fail(r, -32000, gate), false;
    if (setup::GameRunning(*game)) return Fail(r, -32000, "Close the game to change the API key: it rewrites Melange.ini when it exits."), false;
    if (!FileExists(*game + L"\\Melange.ini")) return Fail(r, -32000, "Install Melange first: the API key is one of its settings."), false;
    *lk = std::unique_lock<app::TxMutex>(app::Tx(), std::try_to_lock);
    if (!lk->owns_lock()) return Fail(r, -32002, app::BusyMessage()), false;
    return true;
}

void SetKey(const Call& c, Result& r, void*) {
    json::Value p;
    if (!Params(c, r, &p)) return;
    std::string key = Str(p, "key");
    // Surrounding whitespace is a paste artefact.
    while (!key.empty() && isspace(static_cast<unsigned char>(key.back()))) key.pop_back();
    size_t b = 0;
    while (b < key.size() && isspace(static_cast<unsigned char>(key[b]))) ++b;
    key.erase(0, b);
    std::wstring game;
    std::unique_lock<app::TxMutex> lk;
    std::string err, stored;
    if (!ValidKey(key)) {
        SecureZeroMemory(key.data(), key.size());
        return Fail(r, -32602, "That does not look like an Anthropic API key: it starts with sk-ant- and has no spaces.");
    }
    if (!Prepare(r, &game, &lk)) {
        SecureZeroMemory(key.data(), key.size());
        return;
    }
    const bool ok = secrets::Protect(key, &stored) && WriteKey(game, stored, &err);
    SecureZeroMemory(key.data(), key.size());
    if (!ok) return Fail(r, -32000, err.empty() ? "Windows could not protect the key." : err);
    LOG_INFO("[ai] API key set");
    lk.unlock();
    r.json = StateJson(game);
}

void ClearKey(const Call&, Result& r, void*) {
    std::wstring game;
    std::unique_lock<app::TxMutex> lk;
    if (!Prepare(r, &game, &lk)) return;
    std::string err;
    if (!WriteKey(game, "", &err)) return Fail(r, -32000, err);
    LOG_INFO("[ai] API key cleared");
    lk.unlock();
    r.json = StateJson(game);
}

// GET /v1/models with the stored key: free, and a refused key answers 401. {ok, state: "ok" | "refused" | "error", message}.
void TestKey(const Call&, Result& r, void*) {
    const std::wstring game = app::GameDir();
    const std::string raw = game.empty() ? std::string() : sa::IniGet(game, kSection, kKey, "");
    std::string key;
    if (raw.empty()) return Fail(r, -32000, "No API key is set.");
    if (!secrets::Unprotect(raw, &key) || key.empty()) return Fail(r, -32000, "The stored key cannot be read by this Windows account. Set it again.");
    store::fetch::HttpRequest req;
    req.headers = {{"x-api-key", key}, {"anthropic-version", kApiVersion}, {"accept", "application/json"}};
    store::fetch::HttpResponse res;
    store::fetch::Options o;
    o.cap = 256u << 10;
    o.totalMs = 15000;
    o.stallMs = 10000;
    o.registerActive = false;
    std::string err;
    const bool got = store::fetch::Send(kApiUrl, req, &res, o, &err);
    SecureZeroMemory(key.data(), key.size());
    SecureZeroMemory(req.headers[0].second.data(), req.headers[0].second.size());
    jsonmini::Obj out;
    if (!got) {
        out.Bool("ok", false).Str("state", "error").Str("message", "Could not reach Anthropic. Check your connection.");
    } else if (res.status == 200) {
        out.Bool("ok", true).Str("state", "ok").Str("message", "The key works.");
    } else if (res.status == 401 || res.status == 403) {
        out.Bool("ok", false).Str("state", "refused").Str("message", "Key refused by Anthropic.");
    } else {
        out.Bool("ok", false).Str("state", "error").Str("message", "Anthropic answered with status " + std::to_string(res.status) + ". The key was not checked.");
    }
    LOG_INFO("[ai] API key test: %s", got ? std::to_string(res.status).c_str() : "unreachable");
    r.json = out.End();
}
}  // namespace

void InstallAi() {
    oasis::AddMethod("ai.status", &Status, nullptr, oasis::kRpcServerThread);
    oasis::AddMethod("ai.setKey", &SetKey, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
    oasis::AddMethod("ai.clearKey", &ClearKey, nullptr, oasis::kRpcServerThread | oasis::kRpcMutating);
    oasis::AddMethod("ai.testKey", &TestKey, nullptr, oasis::kRpcServerThread);
}
}  // namespace melange::launcher::rpc
