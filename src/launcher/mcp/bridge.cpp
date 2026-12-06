#include "launcher/mcp/bridge.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

#include "launcher/util.h"
#include "oasis/standalone/json_write.h"
#include "tools/json_mini.h"

namespace melange::launcher::mcp {
namespace jm = melange::jsonmini;

namespace {
std::string Trim(std::string s) {
    while (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) s.erase(0, 3);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t' || s.back() == '\0')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    s.erase(0, i);
    // The file holds one URL; take the first line.
    if (const size_t nl = s.find_first_of("\r\n"); nl != std::string::npos) s.resize(nl);
    return s;
}

std::string GetStr(const json::Value& o, const char* k) {
    const json::Value* v = o.Get(k);
    return v && v->IsString() ? v->string : std::string();
}
}  // namespace

std::vector<Candidate> Candidates(const DiscoverIn& in, const std::function<std::string(const std::wstring&)>& readFile) {
    std::vector<Candidate> out;
    const bool explicitSrc = !in.url.empty() || !in.envUrl.empty() || !in.urlFile.empty();
    if (!in.url.empty()) out.push_back({"--url", Trim(in.url), {}});
    if (!in.envUrl.empty()) out.push_back({"MELANGE_OASIS_URL", Trim(in.envUrl), {}});
    if (!in.urlFile.empty()) out.push_back({"--url-file", Trim(readFile(in.urlFile)), in.urlFile});
    if (explicitSrc) return out;
    const std::wstring& game = in.gameDir.empty() ? in.exeDir : in.gameDir;
    if (!game.empty()) {
        const std::wstring f = game + L"\\Melange\\oasis_url.txt";
        out.push_back({"game folder", Trim(readFile(f)), f});
    }
    if (in.gameDir.empty() && !in.docsDir.empty()) {
        const std::wstring f = in.docsDir + L"\\Melange\\oasis_url.txt";
        out.push_back({"Documents", Trim(readFile(f)), f});
    }
    return out;
}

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
    std::unique_ptr<WsClient> ws;
    std::thread rx;
    {
        std::lock_guard lk(mx_);
        ws = std::move(ws_);
        rx = std::move(rx_);
        connected_ = false;
        ++gen_;
        onChanged_ = nullptr;
    }
    if (ws) ws->Close();
    if (rx.joinable()) rx.join();
    cv_.notify_all();
}

bool GameLink::Ensure(bool quick, std::string* err) {
    std::lock_guard cl(connMx_);
    {
        std::lock_guard lk(mx_);
        if (connected_) return true;
    }
    // The previous connection died: reap its thread before the next.
    std::thread old;
    {
        std::lock_guard lk(mx_);
        old = std::move(rx_);
    }
    if (old.joinable()) old.join();
    {
        std::lock_guard lk(mx_);
        ws_.reset();
    }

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
        auto ws = std::make_unique<WsClient>();
        const int to = quick ? 1500 : opt_.connectTimeoutMs;
        if (!ws->Open(u, to, &e)) {
            why += (why.empty() ? "" : "; ") + c.via + ": " + e;
            continue;
        }
        ws->SetReceiveTimeout(to);
        std::string hello = jm::Obj().Str("t", "hello").Int("proto", 1).Str("build", "mcp").Str("client", "melange-mcp").End();
        std::string msg;
        bool good = ws->Send(hello);
        json::Value w;
        while (good) {
            if (!ws->Receive(&msg, &e)) {
                good = false;
                break;
            }
            json::Error je;
            if (json::Parse(msg, &w, &je) && GetStr(w, "t") == "welcome") break;
        }
        if (!good) {
            why += (why.empty() ? "" : "; ") + c.via + ": no welcome (" + e + ")";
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
        ws->SetReceiveTimeout(0);
        ws->Send(jm::Obj().Str("t", "sub").Str("ch", "mcp").End());
        WsClient* raw = ws.get();
        uint64_t gen;
        {
            std::lock_guard lk(mx_);
            ws_ = std::move(ws);
            connected_ = true;
            gameServer_ = GetStr(w, "server") == "game";
            gen = ++gen_;
            rev_ = -1;
            rx_ = std::thread([this, raw, gen] { RecvLoop(raw, gen); });
        }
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

void GameLink::RecvLoop(WsClient* ws, uint64_t gen) {
    std::string text, err;
    while (ws->Receive(&text, &err)) {
        json::Value v;
        json::Error je;
        if (!json::Parse(text, &v, &je)) continue;
        const std::string t = GetStr(v, "t");
        if (t == "res" || t == "err") {
            const json::Value* idv = v.Get("id");
            if (!idv || !idv->IsInteger()) continue;
            const int id = static_cast<int>(idv->number);
            std::lock_guard lk(mx_);
            auto it = pending_.find(id);
            if (it == pending_.end()) continue;
            Slot& s = it->second;
            s.done = true;
            if (t == "res") {
                s.ok = true;
                // {"t":"res","id":N,"r":<json>}: the result verbatim, not re-written.
                const size_t p = text.find(",\"r\":");
                if (p != std::string::npos && text.size() > p + 6) s.raw = text.substr(p + 5, text.size() - (p + 5) - 1);
                else if (const json::Value* r = v.Get("r")) s.raw = oasis::standalone::WriteJson(*r);
            } else {
                s.ok = false;
                const json::Value* c = v.Get("code");
                s.code = c && c->IsNumber() ? static_cast<int>(c->number) : -32000;
                s.msg = GetStr(v, "msg");
            }
            cv_.notify_all();
        } else if (t == "ev" && GetStr(v, "ch") == "mcp") {
            long long rev = -2;
            const json::Value* d = v.Get("d");
            if (!d) {
                if (const json::Value* b = v.Get("b"); b && b->IsArray() && !b->items.empty()) d = &b->items.back();
            }
            if (d && d->IsObject())
                if (const json::Value* r = d->Get("rev"); r && r->IsNumber()) rev = static_cast<long long>(r->number);
            std::function<void()> cb;
            bool changed = false;
            {
                std::lock_guard lk(mx_);
                if (gen != gen_) break;
                // The first event after a (re)connect is the current revision; after a reconnect the list may differ.
                changed = (rev_ >= 0 && rev != rev_) || (rev_ < 0 && everConnected_);
                rev_ = rev;
                everConnected_ = true;
                cb = onChanged_;
            }
            if (changed && cb) cb();
        }
    }
    std::function<void()> cb;
    bool unexpected = false;
    {
        std::lock_guard lk(mx_);
        if (gen == gen_) {
            connected_ = false;
            ++gen_;
            cb = onChanged_;
            unexpected = true;
        }
        for (auto& [id, s] : pending_)
            if (!s.done) {
                s.done = true;
                s.ok = false;
                s.code = 0;
                s.msg = "";
            }
    }
    cv_.notify_all();
    if (unexpected) Log("the game connection ended (" + err + ")");
    if (cb) cb();
}

bool GameLink::Rpc(const char* method, const std::string& paramsJson, const std::function<bool()>& cancelled, int timeoutMs, Slot* out, std::string* err) {
    int id;
    uint64_t gen;
    WsClient* ws;
    {
        std::lock_guard lk(mx_);
        if (!connected_ || !ws_) return *err = "the connection to the game was lost", false;
        id = nextId_++;
        gen = gen_;
        pending_[id] = Slot{};
        ws = ws_.get();
    }
    const std::string frame = jm::Obj().Str("t", "call").Int("id", id).Str("m", method).Raw("p", paramsJson).End();
    if (!ws->Send(frame)) {
        std::lock_guard lk(mx_);
        pending_.erase(id);
        return *err = "could not send to the game", false;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::unique_lock lk(mx_);
    for (;;) {
        auto it = pending_.find(id);
        if (it->second.done) break;
        if (cancelled && cancelled()) {
            pending_.erase(it);
            err->clear();
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            pending_.erase(it);
            *err = std::string("the game did not answer ") + method + " in " + std::to_string(timeoutMs / 1000) + " s";
            return false;
        }
        cv_.wait_for(lk, std::chrono::milliseconds(100));
    }
    auto it = pending_.find(id);
    *out = std::move(it->second);
    pending_.erase(it);
    (void)gen;
    if (!out->ok && out->code == 0 && out->msg.empty()) return *err = "the connection to the game was lost", false;
    return true;
}

ListReply GameLink::List(bool quick) {
    ListReply r;
    std::string err;
    if (!Ensure(quick, &err)) {
        r.error = err;
        return r;
    }
    Slot s;
    if (!Rpc("mcp.tools", "{}", nullptr, 15000, &s, &err)) {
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
    Slot s;
    jm::Obj po;
    po.Str("name", name).Raw("arguments", argsJson);
    if (!opt_.job.empty()) po.Str("job", opt_.job);
    const std::string params = po.End();
    if (!Rpc("mcp.call", params, cancelled, opt_.callTimeoutMs, &s, &err)) {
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
