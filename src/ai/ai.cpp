// wum.ai (Melange 0.18): the in-game AI prompt's module and host (ai.h). It reads [AI], finds Claude Code once per
// session (lazily, at the first wum.ai call), checks every ask (the mod list, the match, the lobby host, the backend,
// one job per machine), runs the job on a worker thread (backend_claude.cpp, or backend_api.cpp for the Messages API
// with the player's key) and delivers its events to the calling mod only, from the main thread. Presentation and local configuration only: nothing here reaches the match, the handshake
// or Wormsign, and the tools the job calls are the game's own MCP registry, with their own phase and host checks.
//
// One job per machine: a named mutex (Local\Melange.AI.Job) held by the main thread while a job runs, so two test
// instances on one PC never run two jobs at once. A game that dies abandons it, which frees it.
#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ai/ai.h"
#include "ai/api_logic.h"
#include "ai/backend_api.h"
#include "ai/backend_claude.h"
#include "ai/logic.h"
#include "core/config.h"
#include "core/config_schema.h"
#include "core/events.h"
#include "core/game.h"
#include "core/log.h"
#include "core/module.h"
#include "core/secrets.h"
#include "lua/sandbox_core.h"
#include "mcp/registry.h"
#include "melange/oasis.h"
#include "net/net.h"
#include "oasis/core/router.h"
#include "net/peerbus_api.h"
#include "tools/json_mini.h"

namespace melange::ai {
namespace {
constexpr char kSection[] = "AI";
constexpr uint64_t kGraceMs = 10000;         // after the result, claude gets this long to exit before it is killed
constexpr uint64_t kRedetectMs = 60000;      // "not found" is checked again after this long
constexpr uint64_t kExtraTimeoutMs = 25000;  // detection and Oasis start-up, on top of [AI] TimeoutSec

std::atomic<bool> g_installed{false}, g_quit{false};
Sink* g_sink = nullptr;

uint64_t NowMs() { return GetTickCount64(); }

// ---------------------------------------------------------------- [AI]
logic::Config ReadConfig() {
    logic::Config c;
    c.backend = config::GetString(kSection, "Backend", "auto");
    c.model = config::GetString(kSection, "Model", "claude-opus-5-5");
    c.effort = config::GetString(kSection, "Effort", "medium");
    c.claudePath = config::GetString(kSection, "ClaudePath", "");
    c.toolMods = config::GetString(kSection, "ToolMods", "landsraad");
    c.maxTurns = config::GetInt(kSection, "MaxTurns", 24);
    c.maxBudgetUSD = std::strtod(config::GetString(kSection, "MaxBudgetUSD", "1.00").c_str(), nullptr);
    c.timeoutSec = config::GetInt(kSection, "TimeoutSec", 240);
    return logic::Sanitize(c);
}

void DeclareKeys() {
    struct K {
        const char* key;
        const char* def;
    };
    static const K kKeys[] = {{"Backend", "auto"},   {"Model", "claude-opus-5-5"}, {"Effort", "medium"},
                              {"ClaudePath", ""},    {"MaxTurns", "24"},           {"MaxBudgetUSD", "1.00"},
                              {"TimeoutSec", "240"}, {"Phone", "1"}};
    for (const K& k : kKeys) {
        config::EnsureKey(kSection, k.key, k.def);
        config::schema::MarkLive(kSection, k.key);  // read at every ask
    }
    // The key itself: a secret (secrets.h knows [AI] ApiKey), stored as dpapi:, written by the modal and Melange.exe only.
    config::EnsureKey(kSection, "ApiKey", "");
    // ToolMods is declared by Oasis' mcp provider (the registry's allowlist); EnsureKey there.
}

// ---------------------------------------------------------------- paths
std::wstring BaseDir() {
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p) dir = std::wstring(p) + L"\\Melange";
    if (p) CoTaskMemFree(p);
    if (dir.empty()) return dir;
    CreateDirectoryW(dir.c_str(), nullptr);
    dir += L"\\ai";
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW((dir + L"\\work").c_str(), nullptr);
    return dir;
}
std::wstring MelangeExe() { return game::PluginDir().empty() ? std::wstring() : game::PluginDir() + L"\\Melange.exe"; }
std::wstring UrlFile() { return game::DataDir().empty() ? std::wstring() : game::DataDir() + L"\\oasis_url.txt"; }
bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return !p.empty() && a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// ---------------------------------------------------------------- detection (once per session, on a worker)
struct DetectState {
    std::mutex mx;
    bool running = false, done = false;
    uint64_t doneAt = 0;
    claude::Detected d;
    std::string claudePath;  // the [AI] ClaudePath it ran with
    // `claude mcp get melange`, for connectInfo().registered
    bool regRunning = false, regDone = false;
    int registered = -1;
    bool addRunning = false;
};
DetectState& D() {
    static DetectState* s = new DetectState();  // never destroyed: detached workers may still use it at exit
    return *s;
}

// Starts detection when it never ran, or found nothing a while ago (or ClaudePath changed). Main thread.
void EnsureDetect(const logic::Config& c) {
    DetectState& s = D();
    std::lock_guard lk(s.mx);
    if (s.running) return;
    if (s.done && (s.d.found || NowMs() - s.doneAt < kRedetectMs) && s.claudePath == c.claudePath) return;
    if (g_quit) return;
    s.running = true;
    s.claudePath = c.claudePath;
    const logic::SearchIn in = claude::SearchFromEnv(c.claudePath);
    std::thread([in] {
        claude::Detected d = claude::Detect(in);
        DetectState& st = D();
        std::lock_guard lk2(st.mx);
        st.d = std::move(d);
        st.done = true;
        st.running = false;
        st.doneAt = NowMs();
    }).detach();
    LOG_INFO("[ai] looking for Claude Code");
}

claude::Detected Detected(bool* done) {
    DetectState& s = D();
    std::lock_guard lk(s.mx);
    *done = s.done && !s.running;
    return s.d;
}

// ---------------------------------------------------------------- the job (main thread)
struct Job {
    uint32_t id = 0;
    std::string mod, model;
    std::shared_ptr<claude::JobState> st;
    uint64_t deadline = 0;
    uint64_t endedAt = 0;  // when the "done"/"error" event went out
    bool ended = false;
    std::vector<std::string> pendingTools;  // waiting for detection: the spec is completed then
    claude::JobSpec spec;
    bool launched = false;
    std::string backend;        // "claude-code" | "api", decided at launch ("" before)
    std::string configBackend;  // [AI] Backend when it was asked: "api" launches without waiting for detection
    apibackend::JobSpec api;    // the Messages API job, if it comes to that (the key is read at launch)
};
std::unique_ptr<Job> g_job;
// registerClaude() answers waiting for their worker
struct PendingReg {
    std::string mod;
    std::shared_ptr<std::pair<bool, std::string>> result;
    std::shared_ptr<std::atomic<bool>> finished;
};
std::vector<PendingReg> g_regs;
uint32_t g_nextJob = 0;
HANDLE g_machine = nullptr;  // Local\Melange.AI.Job, owned by the main thread while g_job runs
bool g_machineHeld = false;

bool AcquireMachine() {
    if (!g_machine) g_machine = CreateMutexW(nullptr, FALSE, L"Local\\Melange.AI.Job");
    if (!g_machine) return true;  // no mutex: this process' own check still holds
    const DWORD w = WaitForSingleObject(g_machine, 0);
    g_machineHeld = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
    return g_machineHeld;
}
void ReleaseMachine() {
    if (g_machineHeld && g_machine) ReleaseMutex(g_machine);
    g_machineHeld = false;
}
// Another game on this machine runs a job.
bool MachineBusyElsewhere() {
    if (g_job) return false;
    if (!g_machine) g_machine = CreateMutexW(nullptr, FALSE, L"Local\\Melange.AI.Job");
    if (!g_machine) return false;
    const DWORD w = WaitForSingleObject(g_machine, 0);
    if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) {
        ReleaseMutex(g_machine);
        return false;
    }
    return true;
}

json::Value ToValue(const std::string& s) {
    json::Value v;
    json::Error e;
    json::Parse(s, &v, &e);
    return v;
}

void Emit(const std::string& mod, const std::string& payload) {
    if (g_sink) g_sink->Event(mod, ToValue(payload));
}

std::string EventJson(const Job& j, const logic::Out& o) {
    jsonmini::Obj e;
    e.Str("type", o.type).UInt("job", j.id);
    if (o.type == "started") {
        e.Str("backend", j.backend.empty() ? "claude-code" : j.backend).Str("model", j.model);
    } else if (o.type == "step") {
        e.Str("kind", o.kind);
        if (!o.tool.empty()) e.Str("tool", o.tool);
        e.Str("summary", o.summary);
    } else if (o.type == "done") {
        e.Str("text", o.text)
            .Raw("usage", jsonmini::Obj()
                              .Int("inputTokens", o.inputTokens)
                              .Int("outputTokens", o.outputTokens)
                              .Int("cacheRead", o.cacheRead)
                              .Float("costUSD", o.costUSD)
                              .End())
            .Int("turns", o.turns);
    } else {
        e.Str("reason", o.reason).Str("message", o.message);
        if (!o.category.empty()) e.Str("category", o.category);
    }
    return e.End();
}

void EndJob(Job& j, const logic::Out& o) {
    j.ended = true;
    j.endedAt = NowMs();
    if (o.type == "done")
        LOG_INFO("[ai] job %u done: %d turn(s), $%.4f", j.id, o.turns, o.costUSD);
    else
        LOG_INFO("[ai] job %u failed: %s (%s)", j.id, o.reason.c_str(), logic::Clip(o.message, 200).c_str());
}

bool HaveApiKey() { return !secrets::GetConfigSecret(kSection, "ApiKey").empty(); }

// Hands the job to the Messages API worker, with the key read now (it leaves this process only in the x-api-key header).
void LaunchApi(Job& j) {
    j.launched = true;
    j.backend = "api";
    j.api.spec.apiKey = secrets::GetConfigSecret(kSection, "ApiKey");
    if (j.api.spec.apiKey.empty()) {
        logic::Out e;
        e.type = "error";
        e.reason = "no-key";
        e.message = "no Anthropic API key is set ([AI] ApiKey)";
        j.st->Push(e);
        j.st->exited = true;
        return;
    }
    LOG_INFO("[ai] job %u: Messages API%s, model %s, effort %s, %zu tool(s)", j.id,
             j.api.spec.base == api::kApiBase ? "" : " (DevApiBase)", j.model.c_str(), j.api.spec.effort.c_str(),
             j.api.spec.tools.size());
    apibackend::JobSpec spec = j.api;
    j.api.spec.apiKey.clear();
    std::thread(&apibackend::RunJob, std::move(spec), j.st).detach();
}

// Hands the job to its worker once detection has finished: Claude Code when it was found, else (Backend=auto) the
// Messages API when a key is set.
void Launch(Job& j, const claude::Detected& d) {
    if (!d.found && j.configBackend == "auto" && HaveApiKey()) return LaunchApi(j);
    j.launched = true;
    j.backend = "claude-code";
    if (!d.found) {
        logic::Out e;
        e.type = "error";
        e.reason = "no-backend";
        e.message = "Claude Code was not found on this PC";
        j.st->Push(e);
        j.st->exited = true;
        return;
    }
    j.spec.claude = d;
    LOG_INFO("[ai] job %u: claude %s (%s), model %s, %zu tool(s)", j.id, d.versionText.c_str(),
             d.viaCmd ? "cmd shim" : "exe", j.model.c_str(), j.spec.tools.size());
    std::thread(&claude::RunJob, j.spec, j.st).detach();
}

void PumpRegs() {
    for (size_t i = 0; i < g_regs.size();) {
        if (!g_regs[i].finished->load()) {
            ++i;
            continue;
        }
        const PendingReg r = g_regs[i];
        g_regs.erase(g_regs.begin() + static_cast<std::ptrdiff_t>(i));
        Emit(r.mod, jsonmini::Obj().Str("type", "register").Bool("ok", r.result->first).Str("message", r.result->second).End());
        LOG_INFO("[ai] claude mcp add: %s", r.result->first ? "ok" : "failed");
    }
}

// The secure-entry modal's answers: its done callback can come from the render thread, the event goes out from here.
std::mutex g_keyMx;
std::vector<std::pair<std::string, std::string>> g_keyDone;  // (mod, state)
bool g_keyOpen = false;

void PumpKey() {
    std::vector<std::pair<std::string, std::string>> done;
    {
        std::lock_guard lk(g_keyMx);
        done.swap(g_keyDone);
    }
    for (const auto& d : done) Emit(d.first, jsonmini::Obj().Str("type", "key").Str("state", d.second).End());
}

void Pump() {
    PumpKey();
    if (!g_regs.empty()) PumpRegs();
    if (!g_job) return;
    Job& j = *g_job;
    if (!j.launched) {
        bool done = false;
        const claude::Detected d = Detected(&done);
        if (j.configBackend == "api")
            LaunchApi(j);
        else if (done)
            Launch(j, d);
    }
    std::vector<logic::Out> outs;
    {
        std::lock_guard lk(j.st->mx);
        outs.swap(j.st->outs);
    }
    for (const logic::Out& o : outs) {
        if (j.ended) break;  // one final event; anything after it (a late line) is dropped
        if (o.type == "step") LOG_INFO("[ai] job %u step %s %s", j.id, o.kind.c_str(), o.tool.c_str());
        if (o.type == "started" && j.backend == "api") LOG_INFO("[ai] job %u: started on the Messages API", j.id);
        else if (o.type == "started") LOG_INFO("[ai] job %u: claude started (pid %d)", j.id, o.turns);
        Emit(j.mod, EventJson(j, o));
        if (o.type == "done" || o.type == "error") EndJob(j, o);
    }
    const uint64_t now = NowMs();
    if (!j.ended && now > j.deadline && !j.st->timedOut) {
        j.st->timedOut = true;
        j.st->Kill();
    }
    if (j.ended && !j.st->exited && now - j.endedAt > kGraceMs) j.st->Kill();
    if (j.st->exited && j.ended) {
        g_job.reset();
        ReleaseMachine();
    }
}

// The pieces of AskEnv the game knows.
void GameState(logic::AskEnv* e) {
    const wum::SessionPhase ph = wum::Phase();
    e->inMatch = sandbox::Game().inMatch || ph == wum::SessionPhase::Loading || ph == wum::SessionPhase::Match ||
                 ph == wum::SessionPhase::Results;
    peerbus::LobbyView v;
    if (peerbus::Lobby(&v) && v.lobby) {
        e->inLobby = true;
        e->isHost = v.owner && v.owner == v.me;
        if (v.phase == "loading" || v.phase == "match" || v.phase == "results") e->inMatch = true;
    } else if (ph == wum::SessionPhase::Lobby) {
        e->inLobby = true;  // a net lobby whose Steam view is not readable: not provably the host
        e->isHost = false;
    }
}

// The backend a job would use now: "claude-code", "api", "pending" (detection still runs: the job waits for it), or ""
// with the reason ("off", "no-key", "no-claude"). Backend=auto takes Claude Code when it is found, else the Messages API
// when a key is set.
std::string PickBackend(const logic::Config& c, std::string* reason) {
    reason->clear();
    if (c.backend == "off") {
        *reason = "off";
        return {};
    }
    if (c.backend == "api") {
        if (HaveApiKey()) return "api";
        *reason = "no-key";
        return {};
    }
    bool done = false;
    const claude::Detected d = Detected(&done);
    if (!done) {
        *reason = "checking";
        return "pending";  // the job waits for detection and fails with no-backend if nothing is found
    }
    if (d.found) return "claude-code";
    if (c.backend == "auto" && HaveApiKey()) return "api";
    *reason = "no-claude";
    return {};
}
bool BackendUsable(const logic::Config& c, std::string* reason) { return !PickBackend(c, reason).empty(); }

// The Messages API base: a private build's [AI] DevApiBase (a local replay server), else the one fixed host.
std::string ApiBase() {
    const std::string configured = logic::Trim(config::GetString(kSection, "DevApiBase", ""));
    if (configured.empty()) return api::kApiBase;
    const std::string dev = apibackend::DevApiBase(configured);
    static bool s_warned = false;
    if (dev.empty() && !s_warned) {
        s_warned = true;
        LOG_WARN("[ai] [AI] DevApiBase ignored (%s)", apibackend::PrivateBuild() ? "not http://127.0.0.1:<port>" : "public build");
    }
    return dev.empty() ? std::string(api::kApiBase) : dev;
}

class AiModule final : public Module {
public:
    const char* Name() const override { return "AI"; }
    const char* Description() const override {
        return "wum.ai: the in-game AI prompt for plugins in [AI] ToolMods, through the player's own Claude Code";
    }
    int Order() const override { return 62; }  // after the Sandbox (50)
    // DllMain: only ini keys here; no process, file or thread work.
    bool Install() override {
        DeclareKeys();
        events::Subscribe(events::Event::Frame, [] { Pump(); });
        g_installed = true;
        LOG_INFO("[ai] installed");
        return true;
    }
    // Reached from DllMain at unload: end the job's processes (KILL_ON_JOB_CLOSE would too, once the handle closes).
    void Uninstall() override {
        g_quit = true;
        g_installed = false;
        if (g_job) g_job->st->Kill();
    }
};
}  // namespace
MELANGE_MODULE(AiModule);

// ---------------------------------------------------------------- ai.h
bool ModAllowed(const std::string& mod) { return logic::ToolModAllowed(config::GetString(kSection, "ToolMods", "landsraad"), mod); }

void SetSink(Sink* sink) { g_sink = sink; }

uint32_t ActiveJob() { return g_job && !g_job->ended ? g_job->id : 0; }

bool PhoneAllowed() { return config::GetInt(kSection, "Phone", 1) != 0 && !oasis::core::router::ReadOnly(); }

Status GetStatus() {
    Status s;
    const logic::Config c = ReadConfig();
    s.model = c.model;
    s.apiKey = secrets::GetConfigSecret(kSection, "ApiKey").empty() ? "unset" : "set";
    s.oasis = oasis::Running();
    s.phone = PhoneAllowed();
    s.busy = (g_job != nullptr) || MachineBusyElsewhere();
    if (!g_installed) {
        s.reason = "unavailable";
        return s;
    }
    if (c.backend != "off" && c.backend != "api") EnsureDetect(c);
    bool done = false;
    const claude::Detected d = Detected(&done);
    s.checking = !done;
    s.claudeFound = d.found;
    s.claudeVersion = d.versionText;
    s.claudePath = d.path;
    std::string why;
    const std::string b = PickBackend(c, &why);
    if (b == "claude-code" || b == "api") {
        s.backend = b;
    } else {
        s.reason = why;
    }
    return s;
}

uint32_t Ask(const AskReq& r, std::string* reason) {
    if (!g_installed || g_quit) {
        *reason = "unavailable";
        return 0;
    }
    const logic::Config c = ReadConfig();
    logic::AskEnv env;
    env.modAllowed = logic::ToolModAllowed(c.toolMods, r.mod);
    GameState(&env);
    if (c.backend != "off" && c.backend != "api") EnsureDetect(c);
    std::string why;
    env.backend = BackendUsable(c, &why);
    env.busy = g_job != nullptr;
    env.gesture = r.gesture;
    if (const char* refused = logic::AskRefusal(env); *refused) {
        *reason = std::string(refused) == "no-backend" && why == "no-key" ? "no-key" : refused;
        return 0;
    }
    if (!AcquireMachine()) {
        *reason = "busy";
        return 0;
    }
    // Claude Code reaches the tools through Oasis; the Messages API backend calls them in process.
    if (c.backend != "api" && !oasis::Running() && !oasis::Start()) LOG_WARN("[ai] Oasis could not start; the job will not reach the game");

    // The job's tools: the registry's names that the specs cover, of mods in [AI] ToolMods (and core tools).
    std::vector<std::string> specs = r.tools;
    if (specs.empty()) specs.push_back(logic::ModToolPrefix(r.mod));
    std::vector<std::string> names;
    const mcp::registry::Listing listing = mcp::registry::List();
    for (const mcp::registry::ToolInfo& t : listing.tools)
        if (t.mod.empty() || logic::ToolModAllowed(c.toolMods, t.mod)) names.push_back(t.name);

    auto j = std::make_unique<Job>();
    j->id = ++g_nextJob;
    j->mod = r.mod;
    j->model = c.model;
    j->st = std::make_shared<claude::JobState>();
    j->deadline = NowMs() + static_cast<uint64_t>(c.timeoutSec) * 1000 + kExtraTimeoutMs;
    claude::JobSpec& s = j->spec;
    s.id = j->id;
    s.model = c.model;
    s.effort = c.effort;
    s.maxTurns = r.maxTurns > 0 ? std::min(r.maxTurns, c.maxTurns) : c.maxTurns;
    s.maxBudgetUSD = c.maxBudgetUSD;
    s.tools = logic::SelectTools(specs, names);
    s.prompt = r.prompt;
    s.system = SystemPrompt(r.system);
    s.baseDir = BaseDir();
    s.urlFile = UrlFile();
    s.melangeExe = claude::Narrow(MelangeExe());
    // The same job for the Messages API, in case it runs there: the tools' definitions come from the registry.
    j->configBackend = c.backend;
    apibackend::JobSpec& a = j->api;
    a.id = j->id;
    a.spec.base = ApiBase();
    a.allowLoopbackHttp = a.spec.base != api::kApiBase;
    a.spec.model = c.model;
    a.spec.effort = c.effort;
    a.spec.maxTurns = s.maxTurns;
    a.spec.maxBudgetUSD = c.maxBudgetUSD;
    a.spec.preamble = Preamble();
    a.spec.modSystem = r.system;
    a.spec.prompt = r.prompt;
    a.totalMs = static_cast<uint32_t>(c.timeoutSec) * 1000;
    for (const std::string& n : s.tools)
        for (const mcp::registry::ToolInfo& t : listing.tools)
            if (t.name == n) a.spec.tools.push_back({t.name, t.description, t.schemaJson});
    LOG_INFO("[ai] job %u asked by %s (%zu tool(s), max %d turn(s), $%.2f)", j->id, r.mod.c_str(), s.tools.size(), s.maxTurns,
             s.maxBudgetUSD);
    const uint32_t id = j->id;
    g_job = std::move(j);
    Pump();  // launches now when detection is done (a failure is already queued as this job's error event)
    return id;
}

bool Cancel(const std::string& mod, uint32_t job) {
    if (!g_job || g_job->ended || g_job->id != job || g_job->mod != mod) return false;
    g_job->st->cancel = true;
    g_job->st->Kill();
    if (!g_job->launched) {  // still waiting for detection: end it here
        g_job->launched = true;
        g_job->st->Push([] {
            logic::Out e;
            e.type = "error";
            e.reason = "cancelled";
            e.message = "cancelled";
            return e;
        }());
        g_job->st->exited = true;
    }
    LOG_INFO("[ai] job %u cancelled", job);
    return true;
}

bool RequestKey(const std::string& mod, bool gesture, std::string* reason) {
    if (!g_installed || g_quit) {
        *reason = "unavailable";
        return false;
    }
    if (!ModAllowed(mod)) {
        *reason = "not-allowed";
        return false;
    }
    if (!gesture) {
        *reason = "gesture";
        return false;
    }
    {
        std::lock_guard lk(g_keyMx);
        if (g_keyOpen) {
            *reason = "busy";
            return false;
        }
        g_keyOpen = true;
    }
    static std::string s_mod;  // one modal at a time (g_keyOpen)
    s_mod = mod;
    secrets::EntryRequest rq;
    rq.title = "Anthropic API key";
    rq.label =
        "Paste an Anthropic API key. Melange stores it encrypted for this Windows account and uses it only to ask Claude to "
        "set up your match. No mod can read it.";
    rq.hint = "Starts with sk-ant-. Clear removes the key.";
    rq.section = kSection;
    rq.key = "ApiKey";
    rq.validationRegex = "sk-ant-[A-Za-z0-9_-]{8,380}";
    rq.validationMessage = "An Anthropic API key starts with sk-ant- and has no spaces.";
    rq.allowClear = true;
    rq.done = [](secrets::EntryResult res, void*) {
        std::lock_guard lk(g_keyMx);
        g_keyOpen = false;
        g_keyDone.emplace_back(s_mod, res == secrets::EntryResult::Saved ? "set" : res == secrets::EntryResult::Cleared ? "cleared" : "cancelled");
    };
    if (!secrets::RequestEntry(rq)) {
        std::lock_guard lk(g_keyMx);
        g_keyOpen = false;
        *reason = secrets::EntryActive() ? "busy" : "unavailable";
        return false;
    }
    LOG_INFO("[ai] API key entry opened for %s", mod.c_str());
    return true;
}

ConnectInfo GetConnectInfo() {
    ConnectInfo ci;
    const std::wstring exe = MelangeExe();
    ci.melangeExe = FileExists(exe) ? claude::Narrow(exe) : std::string();
    ci.command = logic::RegisterCommand(ci.melangeExe.empty() ? claude::Narrow(exe) : ci.melangeExe);
    const logic::Config c = ReadConfig();
    if (!g_installed) return ci;
    EnsureDetect(c);
    bool done = false;
    const claude::Detected d = Detected(&done);
    ci.checking = !done;
    ci.claudeFound = d.found;
    ci.claudeVersion = d.versionText;
    DetectState& s = D();
    std::lock_guard lk(s.mx);
    ci.registered = s.registered;
    if (done && d.found && !s.regDone && !s.regRunning && !g_quit) {
        s.regRunning = true;
        std::thread([d] {
            std::string out, err;
            DWORD code = 1;
            wchar_t tmp[MAX_PATH + 1] = {};
            GetTempPathW(MAX_PATH, tmp);
            const bool ran = claude::RunCaptured(d.path, d.viaCmd, {"mcp", "get", logic::kServerName}, tmp, 30000, &out, &code, &err);
            DetectState& st = D();
            std::lock_guard lk2(st.mx);
            st.registered = ran ? (code == 0 ? 1 : 0) : -1;
            st.regDone = true;
            st.regRunning = false;
        }).detach();
    }
    return ci;
}

bool RegisterClaude(const std::string& mod, bool gesture, std::string* reason) {
    if (!g_installed || g_quit) {
        *reason = "unavailable";
        return false;
    }
    bool done = false;
    const claude::Detected d = Detected(&done);
    const std::wstring exe = MelangeExe();
    if (!done || !d.found) {
        *reason = "no-claude";
        return false;
    }
    if (!FileExists(exe)) {
        *reason = "no-exe";
        return false;
    }
    DetectState& s = D();
    {
        std::lock_guard lk(s.mx);
        if (s.addRunning) {
            *reason = "busy";
            return false;
        }
        if (!gesture) {
            *reason = "gesture";
            return false;
        }
        s.addRunning = true;
    }
    auto result = std::make_shared<std::pair<bool, std::string>>();
    auto finished = std::make_shared<std::atomic<bool>>(false);
    const std::string exeU8 = claude::Narrow(exe);
    std::thread([d, exeU8, result, finished] {
        std::string out, err;
        DWORD code = 1;
        wchar_t tmp[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH, tmp);
        const bool ran = claude::RunCaptured(d.path, d.viaCmd, logic::RegisterArgs(exeU8), tmp, 30000, &out, &code, &err);
        result->first = ran && code == 0;
        result->second = logic::Clip(logic::OneLine(ran ? out : err), 300);
        DetectState& st = D();
        {
            std::lock_guard lk(st.mx);
            st.addRunning = false;
            if (result->first) {
                st.registered = 1;
                st.regDone = true;
            }
        }
        finished->store(true);
    }).detach();
    g_regs.push_back({mod, result, finished});  // the answer goes out from the frame pump (main thread)
    return true;
}
}  // namespace melange::ai
