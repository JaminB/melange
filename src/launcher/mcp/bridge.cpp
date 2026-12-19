#include "launcher/mcp/bridge.h"

#include <algorithm>
#include <cstdio>

#include "launcher/util.h"
#include "tools/json_mini.h"

namespace melange::launcher::mcp {
namespace jm = melange::jsonmini;

namespace {
std::string GetStr(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() ? v->string : std::string();
}

// False with *err in words; an empty *err means the caller cancelled.
bool Rpc(const std::shared_ptr<oasislink::Session>& session, const char* method, const std::string& paramsJson, const std::function<bool()>& cancelled,
         int timeoutMs, oasislink::Reply* out, std::string* err) {
    if (!session) return *err = "the connection to the game was lost", false;
    switch (session->Call(method, paramsJson, timeoutMs, cancelled, out)) {
        case oasislink::CallStatus::Answered: return true;
        case oasislink::CallStatus::Cancelled: err->clear(); return false;
        case oasislink::CallStatus::TimedOut: *err = std::string("the game did not answer ") + method + " in " + std::to_string(timeoutMs / 1000) + " s"; return false;
        case oasislink::CallStatus::SendFailed: *err = "could not send to the game"; return false;
        default: *err = "the connection to the game was lost"; return false;
    }
}
}  // namespace

void Log(const std::string& line) {
    static std::mutex mx;
    std::lock_guard lk(mx);
    const std::string masked = MaskToken(line);
    fprintf(stderr, "[melange-mcp] %s\n", masked.c_str());
    fflush(stderr);
    const std::wstring path = melange::launcher::AppDataDir() + L"\\mcp.log";
    if (melange::launcher::FileSize(path) > (1u << 20)) MoveFileExW(path.c_str(), (melange::launcher::AppDataDir() + L"\\mcp.1.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    if (FILE* f = _wfopen(path.c_str(), L"ab")) {
        const std::string stamp = melange::launcher::NowIsoUtc();
        fprintf(f, "%s %s\n", stamp.c_str(), masked.c_str());
        fclose(f);
    }
}

GameLink::GameLink(LinkOpts o) : opt_(std::move(o)) {}

GameLink::~GameLink() {
    Disconnect();
}

void GameLink::OnChanged(std::function<void()> fn) {
    std::lock_guard lk(mx_);
    onChanged_ = std::move(fn);
}

void GameLink::Disconnect() {
    std::shared_ptr<oasislink::Session> s;
    {
        std::lock_guard lk(mx_);
        s = std::move(session_);
        connected_ = false;
        ++gen_;
        onChanged_ = nullptr;
    }
    if (s) s->Close();
}

std::shared_ptr<oasislink::Session> GameLink::Current() {
    std::lock_guard lk(mx_);
    return connected_ ? session_ : nullptr;
}

bool GameLink::Ensure(bool quick, std::string* err) {
    std::lock_guard cl(connMx_);
    std::shared_ptr<oasislink::Session> old;
    {
        std::lock_guard lk(mx_);
        if (connected_) return true;
        old = std::move(session_);
    }
    // The previous connection died: reap its thread before the next.
    old.reset();

    const auto cands = Candidates(opt_.discover, [](const std::wstring& p) {
        std::string s;
        return melange::launcher::ReadAll(p, &s, 8192) ? s : std::string();
    });
    std::string why;
    for (const Candidate& c : cands) {
        if (c.url.empty()) {
            if (!c.file.empty()) why += (why.empty() ? "" : "; ") + c.via + ": no oasis_url.txt";
            continue;
        }
        WsUrl u;
        std::string e;
        if (!ParseWsUrl(c.url, &u, &e)) {
            why += (why.empty() ? "" : "; ") + c.via + ": " + e;
            continue;
        }
        auto session = std::make_shared<oasislink::Session>();
        const int to = quick ? 1500 : opt_.connectTimeoutMs;
        json::Value w;
        if (!session->Open(u, "mcp", "melange-mcp", to, &w, &e)) {
            why += (why.empty() ? "" : "; ") + c.via + ": " + e;
            continue;
        }
        bool hasTools = false, hasCall = false;
        if (const json::Value* m = w.Get("methods"); m && m->IsArray())
            for (const json::Value& x : m->items) {
                if (x.IsString() && x.string == "mcp.tools") hasTools = true;
                if (x.IsString() && x.string == "mcp.call") hasCall = true;
            }
        if (!hasTools || !hasCall) {
            why += (why.empty() ? "" : "; ") + c.via + ": this Melange has no MCP tools (older than 0.18)";
            continue;
        }
        uint64_t gen;
        {
            std::lock_guard lk(mx_);
            session_ = session;
            connected_ = true;
            gen = ++gen_;
            rev_ = -1;
        }
        session->Start([this, gen](const std::string& ch, const json::Value& d) { OnEvent(gen, ch, d); },
                       [this, gen](const std::string& reason) { OnClosed(gen, reason); });
        session->Subscribe("mcp");
        Log("connected to the game via " + c.via + " (" + (GetStr(w, "server")) + ", build " + GetStr(w, "build") + ")");
        return true;
    }
    *err = why.empty() ? (cands.empty() ? "no place to look for the game" : "no Melange game found") : why;
    {
        std::lock_guard lk(mx_);
        if (*err != lastError_) {
            lastError_ = *err;
            Log("not connected: " + *err);
        }
    }
    return false;
}

void GameLink::OnEvent(uint64_t gen, const std::string& channel, const json::Value& d) {
    if (channel != "mcp") return;
    long long rev = -2;
    if (d.IsObject())
        if (const json::Value* r = d.Get("rev"); r && r->IsNumber()) rev = static_cast<long long>(r->number);
    std::function<void()> cb;
    bool changed = false;
    {
        std::lock_guard lk(mx_);
        if (gen != gen_) return;
        // The first event after a (re)connect is the current revision; after a reconnect the list may differ.
        changed = (rev_ >= 0 && rev != rev_) || (rev_ < 0 && everConnected_);
        rev_ = rev;
        everConnected_ = true;
        cb = onChanged_;
    }
    if (changed && cb) cb();
}

void GameLink::OnClosed(uint64_t gen, const std::string& why) {
    std::function<void()> cb;
    {
        std::lock_guard lk(mx_);
        if (gen != gen_) return;
        connected_ = false;
        ++gen_;
        cb = onChanged_;
    }
    Log("the game connection ended (" + why + ")");
    if (cb) cb();
}

ListReply GameLink::List(bool quick) {
    ListReply r;
    std::string err;
    if (!Ensure(quick, &err)) {
        r.error = err;
        return r;
    }
    oasislink::Reply s;
    if (!Rpc(Current(), "mcp.tools", "{}", nullptr, 15000, &s, &err)) {
        r.error = err;
        return r;
    }
    r.connected = true;
    if (!s.ok) {
        r.available = false;
        r.why = s.code == -32601 ? "this game's Melange has no MCP tools (older than 0.18)" : s.msg;
        return r;
    }
    json::Error je;
    if (!json::Parse(s.raw, &r.tools, &je, 8u << 20) || !r.tools.IsObject()) {
        r.available = false;
        r.why = "the game's tool list could not be read";
        return r;
    }
    const json::Value* av = r.tools.Get("available");
    r.available = !(av && av->IsBool() && !av->boolean);
    if (!r.available) r.why = GetStr(r.tools, "why");
    return r;
}

CallReply GameLink::Call(const std::string& name, const std::string& argsJson, const std::function<bool()>& cancelled) {
    CallReply r;
    std::string err;
    if (!Ensure(false, &err)) {
        r.transport = false;
        r.msg = err;
        return r;
    }
    oasislink::Reply s;
    jm::Obj po;
    po.Str("name", name).Raw("arguments", argsJson);
    if (!opt_.job.empty()) po.Str("job", opt_.job);
    const std::string params = po.End();
    if (!Rpc(Current(), "mcp.call", params, cancelled, opt_.callTimeoutMs, &s, &err)) {
        if (err.empty()) {
            r.cancelled = true;
            return r;
        }
        r.transport = false;
        r.msg = err;
        return r;
    }
    if (!s.ok) {
        r.rpcOk = false;
        r.code = s.code;
        r.msg = s.msg;
        return r;
    }
    r.resultRaw = s.raw;
    return r;
}
}  // namespace melange::launcher::mcp
