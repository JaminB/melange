// netfeed (Melange 0.18.0): the core HTTP-GET service behind wum.net. Mods name sources of the compiled registry
// (netfeed/registry.h, generated from sources.json) in spice.json network.sources and never a host; the player
// consents per mod (consent.cpp). This file is the module: the [NetFeeds] ini keys, the workers, the frame pump that
// hands answers to Lua (host.h) and to core callers (netfeed.h FetchInternal), and the WinHTTP transport. The queue,
// the rate rules and the caches are engine.cpp; the decoders decode.cpp.
//
// [NetFeeds]
//   Enabled=1            0 turns wum.net off ("disabled")
//   AllowInMatch=1       fetch during a match (low-priority requests still wait out this machine's own turns)
//   MatchKBps=128        the download budget while a match runs
//   CacheMB=64           the disk cache under %LOCALAPPDATA%\Melange\netcache (0: memory only)
//   ConvertMsPerFrame=1.5  the main-thread time decoded results may take per frame
//   Allow.<id>=0|1       a source for every mod: high-risk sources are 0 until the player turns them on (consent
//                        modal, Thumper/Network); 0 turns any source off
//
// Threads: the main thread (host.h, netfeed.h, the Frame pump) and two workers, "net-feed-1" and "net-feed-2", started on
// the first request inside GuardedThreadBody, never joined, and never started once the process is exiting (Melange
// 0.12.2: Windows creates no threads then). The engine is never destroyed: no destructor runs while a worker may still
// use it. Nothing here touches the match, the handshake or Wormsign; the main thread only drains a queue under a budget.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <string_view>
#include <thread>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "core/module.h"
#include "core/thread_guard.h"
#include "lua/sandbox_core.h"
#include "melange/lua.h"
#include "melange/sim.h"
#include "melange/testcmd.h"
#include "netfeed/consent.h"
#include "netfeed/engine.h"
#include "netfeed/host.h"
#include "netfeed/netfeed.h"
#include "netfeed/registry.h"
#include "store/fetch.h"
#include "version.h"

namespace melange::netfeed {
namespace {
bool g_installed = false;
std::atomic<bool> g_quit{false};
host::Sink* g_sink = nullptr;
KeyFn g_keyFn;
ContactFn g_contactFn;

// ---------------------------------------------------------------------------------------------------------------- transport
class WinHttpTransport final : public Transport {
public:
    bool Get(const std::string& url, const std::string& userAgent, uint64_t cap, uint32_t totalMs, const std::atomic<bool>* cancel,
             HttpAnswer* out, std::string* kind, std::string* message) override {
        store::fetch::HttpRequest rq;  // GET, no body; WinHTTP sends no cookies and no credentials
        rq.headers.emplace_back("Accept", "application/json, text/csv, application/rss+xml, application/atom+xml, text/xml, */*;q=0.5");
        store::fetch::HttpResponse rs;
        store::fetch::Options o;
        o.cap = cap;
        o.totalMs = totalMs;    // 20 s unless the source allows a slow host more (timeoutSec)
        o.headerMs = totalMs;   // a slow server's headers may take most of it...
        o.stallMs = 10000;      // ...but the body may not stall for 10 s
        o.userAgent = userAgent;
        o.cancel = cancel;
        o.registerActive = false;  // the Store's CancelActive never cancels a feed request
        o.decompress = true;
        std::string err;
        if (!store::fetch::Send(url, rq, &rs, o, &err)) {
            *message = err;
            if (err.find("timed out") != std::string::npos) *kind = "timeout";
            else if (err.find("larger than") != std::string::npos) *kind = "size";
            else if (err == "cancelled") *kind = "cancelled";
            else *kind = "network";
            return false;
        }
        out->status = rs.status;
        out->body = std::move(rs.body);
        out->retryAfter = rs.retryAfter;
        out->contentType = rs.contentType;
        return true;
    }
};

// ---------------------------------------------------------------------------------------------------------------- discovery
// The servers behind a source's DNS name (radio-browser: all.api.radio-browser.info lists them; each address's reverse
// name is a server such as de1.api.radio-browser.info). Worker thread; cached for an hour.
std::mutex g_discMx;
std::map<std::string, std::pair<uint64_t, std::vector<std::string>>> g_disc;

bool HostMatches(const std::string& host, const char* pattern) {
    const std::string p = pattern ? pattern : "";
    if (p.rfind("*.", 0) != 0) return host == p;
    const std::string suffix = p.substr(1);  // ".api.radio-browser.info"
    if (host.size() <= suffix.size() || host.compare(host.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    for (size_t i = 0; i < host.size() - suffix.size(); ++i) {
        const char c = host[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

std::string Pick(const std::vector<std::string>& v) {
    static std::mt19937 rng{std::random_device{}()};
    return v.empty() ? std::string() : v[std::uniform_int_distribution<size_t>(0, v.size() - 1)(rng)];
}

std::string Discover(const Source& s) {
    if (!s.discover || !*s.discover) return {};
    const uint64_t now = GetTickCount64();
    {
        std::lock_guard lk(g_discMx);
        auto it = g_disc.find(s.id);
        if (it != g_disc.end() && now - it->second.first < 3600 * 1000) return Pick(it->second.second);
    }
    // The reverse lookups (one per address, each can take seconds on a slow resolver) run in parallel and are waited for
    // at most 800 ms: a request must not sit behind them. What they find after that still lands in the cache, and until
    // then the source's own host (a round-robin name that serves the same API) answers.
    struct Rev {
        std::mutex mx;
        std::condition_variable cv;
        int pending = 0;
        std::vector<std::string> names;
    };
    auto rev = std::make_shared<Rev>();
    const std::string id = s.id;
    const std::string pattern = s.hostPattern ? s.hostPattern : "";
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {  // no WSACleanup: a late reverse lookup may still be running
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(s.discover, "443", &hints, &res) == 0) {
            int count = 0;
            for (addrinfo* a = res; a && count < 16; a = a->ai_next, ++count) {
                sockaddr_storage sa{};
                const int len = static_cast<int>(a->ai_addrlen);
                if (len <= 0 || len > static_cast<int>(sizeof sa)) continue;
                memcpy(&sa, a->ai_addr, static_cast<size_t>(len));
                { std::lock_guard lk(rev->mx); ++rev->pending; }
                try {
                    std::thread([rev, sa, len, id, pattern] {
                        char name[NI_MAXHOST] = {};
                        std::string n;
                        if (getnameinfo(reinterpret_cast<const sockaddr*>(&sa), static_cast<socklen_t>(len), name, sizeof name, nullptr, 0, NI_NAMEREQD) == 0) {
                            n = name;
                            for (char& c : n) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                        }
                        const bool ok = !n.empty() && HostMatches(n, pattern.c_str());
                        std::lock_guard lk(rev->mx);
                        if (ok && std::find(rev->names.begin(), rev->names.end(), n) == rev->names.end()) {
                            rev->names.push_back(n);
                            std::lock_guard dk(g_discMx);  // a late answer joins the cached list
                            auto it = g_disc.find(id);
                            if (it != g_disc.end()) it->second.second = rev->names;
                        }
                        --rev->pending;
                        rev->cv.notify_all();
                    }).detach();
                } catch (const std::system_error&) {
                    std::lock_guard lk(rev->mx);
                    --rev->pending;
                }
            }
            freeaddrinfo(res);
        }
    }
    std::vector<std::string> names;
    {
        std::unique_lock lk(rev->mx);
        rev->cv.wait_for(lk, std::chrono::milliseconds(800), [&] { return rev->pending == 0; });
        names = rev->names;
    }
    LOG_INFO("[netfeed] %s: %zu server(s) found behind %s", s.id, names.size(), s.discover);
    std::lock_guard lk(g_discMx);
    g_disc[s.id] = {now, names};
    return Pick(names);
}

// ---------------------------------------------------------------------------------------------------------------- engine
WinHttpTransport g_transport;
Engine* g_engine = nullptr;  // never deleted (see the header comment)
bool g_workersStarted = false;
float g_convertMs = 1.5f;
bool g_allowInMatch = true;
int g_matchKBps = 128;
uint64_t g_cfgAt = 0;
std::map<std::string, bool> g_cooldownSeen;  // source -> was in cooldown at the last check
uint64_t g_cooldownAt = 0;

std::wstring CacheDir() {
    PWSTR p = nullptr;
    std::wstring root;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p) root = p;
    if (p) CoTaskMemFree(p);
    return root.empty() ? std::wstring() : root + L"\\Melange\\netcache";
}

// Main thread, never inside DllMain.
Engine* Eng() {
    if (g_engine) return g_engine;
    Engine::Config c;
    c.diskBytes = static_cast<uint64_t>(std::clamp(config::GetInt("NetFeeds", "CacheMB", 64), 0, 1024)) << 20;
    if (c.diskBytes) c.dir = CacheDir();
    c.userAgent = std::string("Melange/") + MELANGE_VERSION + " (+https://github.com/JaminB/melange)";
    c.discover = [](const Source& s) { return Discover(s); };
    g_engine = new Engine(&g_transport, std::move(c));
    g_engine->SetLog([](const std::string& line) { LOG_INFO("%s", line.c_str()); });
    return g_engine;
}

bool EnsureWorkers() {
    if (g_workersStarted) return true;
    if (g_quit) return false;
    Engine* e = Eng();
    try {
        std::thread([e] { GuardedThreadBody("net-feed-1", [e] { e->RunWorker(&g_quit); }); }).detach();
        g_workersStarted = true;
        std::thread([e] { GuardedThreadBody("net-feed-2", [e] { e->RunWorker(&g_quit); }); }).detach();
    } catch (const std::system_error&) {
        return g_workersStarted;  // no new thread (the process is exiting); one worker is enough
    }
    return true;
}

double NowMs() {
    static const double freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / freq;
}

// What the pump costs the main thread, for the netfeed.stats test verb: the last 2048 frames since the engine exists,
// and the longest single delivery (a callback with its Lua conversion).
struct PumpStats {
    static constexpr int kRing = 2048;
    float ms[kRing] = {};
    int count = 0, at = 0;
    uint64_t frames = 0, delivered = 0;
    double maxDeliverMs = 0;
    std::string maxDeliverWhat;
};
PumpStats g_pump;
Engine::Gate g_lastGate;
bool g_gateSent = false;

// The frame pump: the match gate, the answers (within ConvertMsPerFrame; at least one per frame so a big one is never
// stuck), and the melange.net source events when a cooldown starts or ends.
void Pump() {
    if (!g_engine) return;
    const double t0 = NowMs();
    const uint64_t tick = GetTickCount64();
    if (tick - g_cfgAt > 1000) {
        g_cfgAt = tick;
        g_convertMs = std::clamp(config::GetFloat("NetFeeds", "ConvertMsPerFrame", 1.5f), 0.1f, 50.0f);
        g_allowInMatch = config::GetBool("NetFeeds", "AllowInMatch", true);
        g_matchKBps = std::clamp(config::GetInt("NetFeeds", "MatchKBps", 128), 1, 1 << 20);
    }
    Engine::Gate g;
    g.inMatch = sim::InMatch();
    g.myTurn = g.inMatch && sandbox::Game().mine;
    g.allowInMatch = g_allowInMatch;
    g.matchKBps = g_matchKBps;
    if (!g_gateSent || g.inMatch != g_lastGate.inMatch || g.myTurn != g_lastGate.myTurn || g.allowInMatch != g_lastGate.allowInMatch ||
        g.matchKBps != g_lastGate.matchKBps) {
        g_engine->SetGate(g);  // only on a change: the engine's lock is the workers' too
        g_lastGate = g;
        g_gateSent = true;
    }

    const double start = NowMs();
    int delivered = 0;
    Ready r;
    while ((delivered == 0 || NowMs() - start < g_convertMs) && g_engine->TakeOne(&r)) {
        ++delivered;
        const double d0 = NowMs();
        if (r.waiter.internal) r.waiter.internal(*r.outcome);
        else if (r.waiter.token && g_sink) g_sink->Deliver(r.waiter.mod, r.waiter.gen, r.waiter.token, *r.outcome);
        const double took = NowMs() - d0;
        if (took > g_pump.maxDeliverMs) {
            g_pump.maxDeliverMs = took;
            g_pump.maxDeliverWhat = r.outcome->source + (r.outcome->ok ? " ok " : " error ") + std::to_string(r.outcome->bytes) + " B";
        }
        r = Ready{};
    }
    g_pump.delivered += static_cast<uint64_t>(delivered);

    if (tick - g_cooldownAt > 1000) {
        g_cooldownAt = tick;
        for (int i = 0; i < SourceCount(); ++i) {
            const Source& s = SourceAt(i);
            const bool now = g_engine->InCooldown(s.id);
            bool& was = g_cooldownSeen[s.id];
            if (now == was) continue;
            was = now;
            LOG_INFO("[netfeed] %s: %s", s.id, now ? "cooldown (the host asked to wait)" : "cooldown over");
            if (s.internal) continue;
            const std::string payload =
                std::string("{\"type\":\"source\",\"id\":\"") + s.id + "\",\"state\":\"" + (now ? "cooldown" : "ok") + "\"}";
            for (const std::string& mod : consent::ModsUsing(s.id)) lua::PostEventTo(mod.c_str(), "melange.net", payload.c_str());
        }
    }
    g_pump.ms[g_pump.at] = static_cast<float>(NowMs() - t0);
    g_pump.at = (g_pump.at + 1) % PumpStats::kRing;
    g_pump.count = std::min(g_pump.count + 1, PumpStats::kRing);
    ++g_pump.frames;
}

// netfeed.stats [reset]: logs the pump's main-thread cost per frame (p50, p95, p99, max over the last 2048 frames), the
// longest delivery, and the engine's counters. "reset" starts the window again.
bool VerbStats(std::string_view args, void*) {
    if (args.find("reset") != std::string_view::npos) {
        g_pump.count = g_pump.at = 0;
        g_pump.maxDeliverMs = 0;
        g_pump.maxDeliverWhat.clear();
        LOG_INFO("[netfeed] stats: reset");
        return true;
    }
    std::vector<float> v(g_pump.ms, g_pump.ms + g_pump.count);
    std::sort(v.begin(), v.end());
    auto pct = [&](double p) { return v.empty() ? 0.0 : static_cast<double>(v[std::min(v.size() - 1, static_cast<size_t>(p * v.size()))]); };
    const Stats es = g_engine ? g_engine->GetStats() : Stats{};
    LOG_INFO("[netfeed] stats: pump over %zu frames: p50 %.4f ms, p95 %.4f ms, p99 %.4f ms, max %.3f ms; deliveries %llu, longest %.3f ms (%s); "
             "requests %llu, hits %llu, bytes %llu, inFlight %d, queued %d",
             v.size(), pct(0.5), pct(0.95), pct(0.99), v.empty() ? 0.0 : static_cast<double>(v.back()),
             static_cast<unsigned long long>(g_pump.delivered), g_pump.maxDeliverMs, g_pump.maxDeliverWhat.c_str(),
             static_cast<unsigned long long>(es.requests), static_cast<unsigned long long>(es.hits), static_cast<unsigned long long>(es.bytes),
             es.inFlight, es.queued);
    return true;
}

// Allow.<id>: high-risk sources need 1, any source can be turned off with 0.
bool SourceAllowed(const Source& s) {
    const std::string key = std::string("Allow.") + s.id;
    return config::GetBool("NetFeeds", key.c_str(), !HighRisk(s));
}
bool HasKey(const Source& s, std::string* key) {
    std::string k;
    if (!s.keyParam || !g_keyFn || !g_keyFn(s, &k) || k.empty()) return false;
    if (key) *key = std::move(k);
    return true;
}
bool HasContact(const Source& s, std::string* contact) {
    std::string c;
    if (!s.contact || !*s.contact || !g_contactFn || !g_contactFn(s.contact, &c) || c.empty()) return false;
    if (contact) *contact = std::move(c);
    return true;
}

const CompiledSource& CompiledFor(const Source& s) {
    static std::map<std::string, CompiledSource> m;
    auto it = m.find(s.id);
    if (it == m.end()) it = m.emplace(s.id, CompileSource(s)).first;
    return it->second;
}

// The checks every request passes (mods and core callers alike) and the engine request they give. `explicitKey`: a
// core caller's own key for the source's slot ("" = the player's, through the key provider).
bool BuildRequest(const Source& s, const std::string& path, const std::vector<QueryArg>& query, const std::string& decodeName,
                  double ttl, double maxBytes, const std::string& explicitKey, Request* r, std::string* reason, std::string* detail) {
    const CompiledSource& c = CompiledFor(s);
    if (!c.ok) {
        *reason = "unavailable";
        *detail = c.error;
        return false;
    }
    if (!CheckPath(c, path, &r->path, detail)) {
        *reason = "path";
        return false;
    }
    if (!CheckQuery(c, query, detail)) {
        *reason = "query";
        return false;
    }
    uint8_t bit = 0;
    if (decodeName.empty()) {
        for (const uint8_t b : {kDecodeJson, kDecodeCsv, kDecodeRss, kDecodeText})
            if (s.decode & b) {
                bit = b;
                break;
            }
    } else {
        bit = DecodeBit(decodeName);
    }
    if (!bit || !(s.decode & bit)) {
        *reason = "decode";
        *detail = "decode \"" + decodeName.substr(0, 16) + "\" is not one this source allows";
        return false;
    }
    r->src = &s;
    r->query = query;
    r->decode = bit;
    // ttl: at least the source's minimum (a shorter one is raised), at most a week.
    r->ttl = ttl < 0 || !std::isfinite(ttl) ? s.minTtl : static_cast<int>(std::clamp(ttl, static_cast<double>(s.minTtl), 7.0 * 86400));
    r->maxBytes = maxBytes < 0 || !std::isfinite(maxBytes) ? 0 : static_cast<uint32_t>(std::clamp(maxBytes, 1.0, static_cast<double>(s.maxBytes)));
    if (!explicitKey.empty()) {
        if (!s.keyParam || !rx::Match(s.keyPattern ? s.keyPattern : "", explicitKey)) {
            *reason = "needs-key";
            *detail = "the key does not have the source's key shape";
            return false;
        }
        r->key = explicitKey;
    } else if (!HasKey(s, &r->key) && s.keyRequired) {
        *reason = "needs-key";
        return false;
    }
    // The key travels in the request only; the log and the cache key never see it.
    if (s.contact && *s.contact && !HasContact(s, &r->contact)) {
        *reason = "needs-contact";
        return false;
    }
    return true;
}

bool Unavailable(std::string* reason) {
    if (g_installed && !g_quit) return false;
    *reason = !g_quit && !config::GetBool("NetFeeds", "Enabled", true) ? "disabled" : "unavailable";
    return true;
}

class NetFeeds final : public Module {
public:
    const char* Name() const override { return "NetFeeds"; }
    const char* Description() const override {
        return "Public data for client mods (wum.net): fetches from the reviewed source registry, with the player's consent per mod";
    }
    int Order() const override { return 62; }  // after the Sandbox (50), Media (60) and Spotify (61)
    // Inside DllMain (loader lock): ini keys and registrations only. The engine is made at the first request.
    bool Install() override {
        Bool("AllowInMatch", true);
        Int("MatchKBps", 128);
        Int("CacheMB", 64);
        Float("ConvertMsPerFrame", 1.5f);
        int highRisk = 0;
        for (int i = 0; i < SourceCount(); ++i) {
            const Source& s = SourceAt(i);
            if (!HighRisk(s) || s.internal) continue;
            const std::string key = std::string("Allow.") + s.id;
            config::EnsureKey(Name(), key.c_str(), "0");
            ++highRisk;
        }
        consent::Install();
        keys::Install();
        events::Subscribe(events::Event::Frame, [] { Pump(); });
        testcmd::Register("netfeed.stats", &VerbStats);
        events::Subscribe(events::Event::Shutdown, [] {
            g_quit = true;
            if (g_engine) g_engine->Wake();
        });
        g_installed = true;
        LOG_INFO("[netfeed] installed: %d registry sources (%d high-risk, off until allowed)", SourceCount(), highRisk);
        return true;
    }
    // Reached only from DllMain on FreeLibrary: the workers stop at their next check. No joins, no frees.
    void Uninstall() override {
        g_installed = false;
        g_quit = true;
        if (g_engine) g_engine->Wake();
    }
};
}  // namespace
MELANGE_MODULE(NetFeeds);

// ---------------------------------------------------------------------------------------------------------------- netfeed.h
uint32_t FetchInternal(const std::string& sourceId, const InternalRequest& req, std::function<void(const Outcome&)> cb,
                       std::string* reason) {
    if (Unavailable(reason)) return 0;
    const Source* s = FindSource(sourceId);
    if (!s || !s->internal) {
        *reason = "unknown";
        return 0;
    }
    Request r;
    std::string detail;
    if (!BuildRequest(*s, req.path, req.query, req.decode, req.ttl, static_cast<double>(req.maxBytes ? req.maxBytes : -1), req.key, &r,
                      reason, &detail)) {
        LOG_WARN("[netfeed] internal %s refused: %s (%s)", s->id, reason->c_str(), detail.c_str());
        return 0;
    }
    if (!req.host.empty()) {
        if (!HostMatches(req.host, s->hostPattern && *s->hostPattern ? s->hostPattern : s->host)) {
            *reason = "host";
            return 0;
        }
        r.host = req.host;
    }
    r.prio = req.prio;
    if (!EnsureWorkers()) {
        *reason = "unavailable";
        return 0;
    }
    Waiter w;
    w.internal = cb ? std::move(cb) : [](const Outcome&) {};
    return Eng()->Submit(std::move(r), std::move(w), reason);
}

bool CancelInternal(uint32_t id) { return g_engine && g_engine->Cancel("", id); }

std::string LinkUrl(uint32_t id) { return g_engine ? g_engine->LinkUrl(id) : std::string(); }
void SetKeyProvider(KeyFn fn) { g_keyFn = std::move(fn); }
void SetContactProvider(ContactFn fn) { g_contactFn = std::move(fn); }

// ---------------------------------------------------------------------------------------------------------------- host.h
namespace host {
bool Available(const std::string& mod, std::string* reason) {
    if (Unavailable(reason)) return false;
    if (mod.empty()) {
        *reason = "undeclared";
        return false;
    }
    switch (consent::For(mod)) {
        case consent::Answer::Allowed: return true;
        case consent::Answer::Offline: *reason = "offline"; return false;
        case consent::Answer::Pending: *reason = "consent"; return false;
        default: *reason = "undeclared"; return false;
    }
}

std::vector<SourceInfo> Sources(const std::string& mod) {
    std::vector<SourceInfo> out;
    if (mod.empty()) return out;
    for (const std::string& id : consent::Sources(mod)) {
        SourceInfo i;
        i.id = id;
        const Source* s = FindSource(id);
        if (!s || s->internal) {
            i.state = "unknown";
            out.push_back(std::move(i));
            continue;
        }
        i.name = s->name;
        i.host = s->host;
        i.attribution = s->attribution ? s->attribution : "";
        i.tos = s->tos ? s->tos : "";
        i.risk = RiskName(s->risk);
        i.needsKey = s->keyParam && s->keyRequired;
        i.hasKey = s->keyParam && HasKey(*s, nullptr);
        i.needsContact = s->contact && *s->contact;
        i.hasContact = i.needsContact && HasContact(*s, nullptr);
        i.allowed = SourceAllowed(*s);
        if (!i.allowed) i.state = "not-allowed";
        else if (i.needsKey && !i.hasKey) i.state = "needs-key";
        else if (i.needsContact && !i.hasContact) i.state = "needs-contact";
        else if (g_engine && g_engine->InCooldown(id)) i.state = "cooldown";
        else i.state = "ok";
        out.push_back(std::move(i));
    }
    return out;
}

uint32_t Fetch(const std::string& mod, uint32_t gen, const FetchArgs& a, uint32_t token, std::string* reason, std::string* detail) {
    if (!Available(mod, reason)) return 0;
    const std::vector<std::string> declared = consent::Sources(mod);
    const Source* s = FindSource(a.source);
    if (!s || s->internal || std::find(declared.begin(), declared.end(), a.source) == declared.end()) {
        *reason = "undeclared";
        return 0;
    }
    if (!SourceAllowed(*s)) {
        *reason = "not-allowed";
        return 0;
    }
    Request r;
    if (!BuildRequest(*s, a.path, a.query, a.decode, a.ttl, a.maxBytes, std::string(), &r, reason, detail)) return 0;
    r.prio = a.prio;
    if (!EnsureWorkers()) {
        *reason = "unavailable";
        return 0;
    }
    Waiter w;
    w.mod = mod;
    w.gen = gen;
    w.token = token;
    return Eng()->Submit(std::move(r), std::move(w), reason);
}

bool Cancel(const std::string& mod, uint32_t id) { return g_engine && !mod.empty() && g_engine->Cancel(mod, id); }
void CancelGen(const std::string& mod, uint32_t gen) {
    if (g_engine) g_engine->CancelGen(mod, gen);
}

StatsInfo GetStats(const std::string& mod) {
    StatsInfo out;
    if (!g_engine) return out;
    const Stats s = g_engine->GetStats();
    out.requests = s.requests;
    out.hits = s.hits;
    out.bytes = s.bytes;
    out.inFlight = s.inFlight;
    out.queued = s.queued;
    for (const std::string& id : consent::Sources(mod)) {
        auto it = s.perSource.find(id);
        out.perSource[id] = it == s.perSource.end() ? SourceStats{} : it->second;
    }
    return out;
}

void SetSink(Sink* s) { g_sink = s; }
}  // namespace host
}  // namespace melange::netfeed
