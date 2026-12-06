// sandbox_selftest fakes for wum.net (Melange 0.18.0): a link-time stand-in for netfeed::host:: (netfeed/host.h), so
// wum_net.cpp runs without the module, Thumper or the consent modal. Included inside namespace melange, after the other
// fakes. Availability and the declared sources are set by the cases (fake_net::g_reasons, g_declared); the request
// checks are the real ones (netfeed/logic.h against the compiled registry), and requests go through a real
// netfeed::Engine with a fake transport and a fake clock, driven synchronously by fake_net::Run(). The real consent
// logic, the cache and the decoders are tested by netfeed_selftest.
}  // namespace melange
#include <algorithm>
#include <memory>

#include "netfeed/engine.h"
#include "netfeed/host.h"
#include "netfeed/keys_logic.h"
#include "netfeed/registry.h"
namespace melange {
namespace fake_net {
inline std::map<std::string, std::string> g_reasons;  // mod -> "" (available) or the reason
inline std::string g_global;                           // non-empty: every mod gets this reason ("disabled", ...)
inline std::vector<std::string> g_asked;               // every mod id Available() was called for
inline std::map<std::string, std::vector<std::string>> g_declared;  // mod -> network.sources
inline std::vector<std::pair<std::string, uint32_t>> g_cancelGens;  // CancelGen calls
inline std::string g_clipboard;                                      // what pasteKey reads
inline std::map<std::string, std::string> g_keys;                    // source -> the stored key (the real one is DPAPI)
inline int g_contactOpened = 0;                                      // setContact calls that opened the modal
inline bool g_contactBusy = false;                                   // another entry modal is open
inline std::vector<std::string> g_opened;                            // URLs openLink sent to the browser

// The transport: answers every GET with `body` and `status`, and counts the calls.
struct Transport final : netfeed::Transport {
    int calls = 0;
    std::string body = R"({"rates": {"EUR": 0.91, "JPY": 151}, "base": "USD", "note": null, "list": []})";
    int status = 200;
    std::vector<std::string> urls, agents;
    bool Get(const std::string& url, const std::string& ua, uint64_t, uint32_t, const std::atomic<bool>*, netfeed::HttpAnswer* out,
             std::string*, std::string*) override {
        ++calls;
        urls.push_back(url);
        agents.push_back(ua);
        out->status = status;
        out->body = body;
        return true;
    }
};
inline Transport g_transport;
inline uint64_t g_ms = 1000000;
inline int64_t g_unix = 1795000000;
inline std::unique_ptr<netfeed::Engine> g_engine;
inline netfeed::host::Sink* g_sink = nullptr;

inline netfeed::Engine& Eng() {
    if (!g_engine) {
        netfeed::Engine::Config c;
        c.userAgent = "Melange/test (+https://github.com/JaminB/melange)";
        netfeed::Engine::Clock clock;
        clock.ms = [] { return g_ms; };
        clock.unix = [] { return g_unix; };
        g_engine = std::make_unique<netfeed::Engine>(&g_transport, c, clock);
    }
    return *g_engine;
}
// The workers, synchronously: every job, the fake clock moved on while one waits for its source's token.
inline void Work() {
    for (int i = 0; i < 2000; ++i) {
        const uint64_t w = Eng().Step();
        if (!w) continue;
        if (Eng().GetStats().queued == 0) break;
        g_ms += w;
    }
}
// Work, then the frame pump: every answer to the sink.
inline void Run() {
    Work();
    netfeed::Ready r;
    while (Eng().TakeOne(&r))
        if (r.waiter.token && g_sink) g_sink->Deliver(r.waiter.mod, r.waiter.gen, r.waiter.token, *r.outcome);
}
inline void Reset() {
    g_engine.reset();
    g_transport.calls = 0;
    g_transport.urls.clear();
    g_transport.agents.clear();
    g_transport.status = 200;
    g_declared.clear();
    g_cancelGens.clear();
    g_clipboard.clear();
    g_keys.clear();
    g_contactOpened = 0;
    g_contactBusy = false;
    g_opened.clear();
}
}  // namespace fake_net
namespace netfeed::host {
bool Available(const std::string& mod, std::string* reason) {
    fake_net::g_asked.push_back(mod);
    if (!fake_net::g_global.empty()) {
        *reason = fake_net::g_global;
        return false;
    }
    auto it = fake_net::g_reasons.find(mod);
    if (mod.empty() || it == fake_net::g_reasons.end()) {
        *reason = "undeclared";
        return false;
    }
    if (it->second.empty()) return true;
    *reason = it->second;
    return false;
}

std::vector<SourceInfo> Sources(const std::string& mod) {
    std::vector<SourceInfo> out;
    for (const std::string& id : fake_net::g_declared[mod]) {
        SourceInfo i;
        i.id = id;
        const Source* s = FindSource(id);
        if (!s) {
            i.state = "unknown";
        } else {
            i.name = s->name;
            i.host = s->host;
            i.risk = RiskName(s->risk);
            i.attribution = s->attribution;
            i.tos = s->tos;
            i.allowed = !HighRisk(*s);
            i.needsKey = s->keyParam && s->keyRequired;
            i.state = !i.allowed ? "not-allowed" : i.needsKey ? "needs-key" : "ok";
        }
        out.push_back(std::move(i));
    }
    return out;
}

uint32_t Fetch(const std::string& mod, uint32_t gen, const FetchArgs& a, uint32_t token, std::string* reason, std::string* detail) {
    if (!Available(mod, reason)) return 0;
    const auto& decl = fake_net::g_declared[mod];
    const Source* s = FindSource(a.source);
    if (!s || s->internal || std::find(decl.begin(), decl.end(), a.source) == decl.end()) {
        *reason = "undeclared";
        return 0;
    }
    if (HighRisk(*s)) {
        *reason = "not-allowed";
        return 0;
    }
    const CompiledSource c = CompileSource(*s);
    Request r;
    if (!CheckPath(c, a.path, &r.path, detail)) {
        *reason = "path";
        return 0;
    }
    if (!CheckQuery(c, a.query, detail)) {
        *reason = "query";
        return 0;
    }
    const uint8_t bit = a.decode.empty() ? static_cast<uint8_t>(kDecodeJson) : DecodeBit(a.decode);
    if (!bit || !(s->decode & bit)) {
        *reason = "decode";
        return 0;
    }
    if (s->keyParam && s->keyRequired) {
        *reason = "needs-key";
        return 0;
    }
    r.src = s;
    r.query = a.query;
    r.decode = bit;
    r.ttl = a.ttl < 0 ? s->minTtl : std::max(static_cast<int>(a.ttl), s->minTtl);
    r.prio = a.prio;
    Waiter w;
    w.mod = mod;
    w.gen = gen;
    w.token = token;
    return fake_net::Eng().Submit(std::move(r), std::move(w), reason);
}

bool Cancel(const std::string& mod, uint32_t id) { return !mod.empty() && fake_net::Eng().Cancel(mod, id); }
void CancelGen(const std::string& mod, uint32_t gen) {
    fake_net::g_cancelGens.emplace_back(mod, gen);
    fake_net::Eng().CancelGen(mod, gen);
}

StatsInfo GetStats(const std::string& mod) {
    StatsInfo out;
    const Stats s = fake_net::Eng().GetStats();
    out.requests = s.requests;
    out.hits = s.hits;
    out.bytes = s.bytes;
    out.inFlight = s.inFlight;
    out.queued = s.queued;
    for (const std::string& id : fake_net::g_declared[mod]) {
        auto it = s.perSource.find(id);
        out.perSource[id] = it == s.perSource.end() ? SourceStats{} : it->second;
    }
    return out;
}

bool PasteKey(const std::string& mod, const std::string& source, std::string* hint, std::string* reason) {
    if (!Available(mod, reason)) return false;
    const auto& decl = fake_net::g_declared[mod];
    const Source* s = FindSource(source);
    if (!s || s->internal || !s->keyParam || std::find(decl.begin(), decl.end(), source) == decl.end()) {
        *reason = "undeclared";
        return false;
    }
    if (fake_net::g_clipboard.empty()) {
        *reason = "clipboard";
        return false;
    }
    const std::string key = keys::FindKey(fake_net::g_clipboard, s->keyPattern);
    if (key.empty()) {
        *reason = "invalid";
        return false;
    }
    fake_net::g_keys[source] = key;
    *hint = keys::Hint(key);
    return true;
}
bool ClearKey(const std::string& mod, const std::string& source, std::string* reason) {
    if (!Available(mod, reason)) return false;
    const auto& decl = fake_net::g_declared[mod];
    if (std::find(decl.begin(), decl.end(), source) == decl.end()) {
        *reason = "undeclared";
        return false;
    }
    fake_net::g_keys.erase(source);
    return true;
}
bool SetContact(const std::string& mod, const std::string& kind, std::string* reason) {
    if (!Available(mod, reason)) return false;
    if (kind != "sec") {
        *reason = "undeclared";
        return false;
    }
    if (fake_net::g_contactBusy) {
        *reason = "unavailable";
        return false;
    }
    ++fake_net::g_contactOpened;
    return true;
}
bool OpenLink(const std::string& mod, uint32_t linkId, std::string* reason) {
    const std::string url = fake_net::Eng().LinkUrl(linkId);
    if (mod.empty() || url.empty()) {
        *reason = "unknown";
        return false;
    }
    fake_net::g_opened.push_back(url);
    return true;
}

void SetSink(Sink* s) { fake_net::g_sink = s; }
}  // namespace netfeed::host
