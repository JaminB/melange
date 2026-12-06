#pragma once
// netfeed's engine (Melange 0.18.0): the request queue, the per-host and per-source rate rules, the memory and disk
// caches, request joins and the decoders' scheduling. No game, no Lua, no WinHTTP: the transport is an interface, the
// clock can be replaced, and Step() does one unit of work, so tests/netfeed_selftest.cpp drives it synchronously against
// a fake transport. netfeed.cpp runs it on two worker threads with WinHTTP (store::fetch::Send).
//
// Rules (choam.md 3.5):
// - one request in flight per host; a priority queue of at most 64 requests, at most 16 per mod (waiters that joined a
//   request in flight count for their mod too);
// - a token bucket per source shared by every mod on this machine (a request waits for its token, for at most 120 s);
//   daily quotas counted in quota.json;
// - 429 and 503 rest the source for Retry-After (30 s..15 min), 403 and 451 for 10 min ("cooldown");
// - a fresh copy in the memory LRU (16 MB) or the disk cache (CacheMB) answers without the network; a request for the
//   key and decoder of one already queued or in flight joins it; on a transport error, a 5xx, a 429 or a cooldown a
//   copy younger than 24 h is served as stale;
// - the match gate: in a match, AllowInMatch=0 holds network requests (cache hits still answer), a byte bucket of
//   MatchKBps paces them, and low-priority ones wait out this machine's own turns.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "netfeed/decode.h"
#include "netfeed/logic.h"
#include "netfeed/registry_types.h"

namespace melange::netfeed {

// ---- the transport (WinHTTP in the game, a fake in the self-test)
struct HttpAnswer {
    int status = 0;
    std::string body, retryAfter, contentType;
};
class Transport {
public:
    virtual ~Transport() = default;
    // One https GET. true: an HTTP answer arrived (any status). false: *kind = "network" | "timeout" | "size" |
    // "cancelled" and *message says what happened.
    // gzip is asked for and undone by the transport; redirects are never followed (a 3xx is an answer). `totalMs`
    // bounds the whole request, the wait for the headers included; 10 s without a byte of the body is a timeout too.
    virtual bool Get(const std::string& url, const std::string& userAgent, uint64_t cap, uint32_t totalMs, const std::atomic<bool>* cancel,
                     HttpAnswer* out, std::string* kind, std::string* message) = 0;
};

enum class Prio : uint8_t { Low = 0, Normal = 1, High = 2 };

// A request after validation (the caller checked the path, the query, the decoder and the ttl against the source).
struct Request {
    const Source* src = nullptr;
    std::string host;              // "" = src->host (an internal caller may pick a discovered host matching hostPattern)
    std::string path;              // canonical (CheckPath)
    std::vector<QueryArg> query;   // checked (CheckQuery); the key slot is never in here
    uint8_t decode = kDecodeJson;  // one Decode bit
    int ttl = 0;                   // seconds; >= src->minTtl
    uint32_t maxBytes = 0;         // 0 = the source's cap
    Prio prio = Prio::Normal;
    std::string key;               // the player's key for src->keyParam ("" = none); added on the wire only
    std::string contact;           // the User-Agent contact for "sec" sources ("" = none)
};

// What happened, shared by every waiter of one request.
struct Outcome {
    bool ok = false;
    int status = 0;
    std::string error;     // "network" | "timeout" | "status" | "size" | "decode" | "rate" | "blocked" | "cancelled"
    std::string message;
    int64_t retryAfter = -1;  // seconds, for "rate" and "blocked"
    std::shared_ptr<const decode::Decoded> data;  // json, csv, rss
    std::shared_ptr<const std::string> body;      // text
    int64_t fetchedAt = 0;  // unix seconds of the copy
    int64_t age = 0;        // seconds
    bool cached = false, stale = false;
    uint64_t bytes = 0;     // the body's size
    std::string source;
    std::vector<std::pair<std::string, uint32_t>> linkIds;  // https links in the answer and their ids
};

// Who gets the outcome: a mod generation's Lua callback (token != 0), or a core caller (internal).
struct Waiter {
    uint32_t id = 0;
    std::string mod;   // "" for core callers
    uint32_t gen = 0;
    uint32_t token = 0;
    std::function<void(const Outcome&)> internal;
};
struct Ready {
    Waiter waiter;
    std::shared_ptr<const Outcome> outcome;
};

struct SourceStats {
    uint64_t requests = 0, hits = 0, errors = 0;
    std::string lastError;
    int64_t nextAt = 0;  // unix seconds when the source may be asked again (cooldown or bucket), 0 = now
};
struct Stats {
    uint64_t requests = 0, hits = 0, bytes = 0;
    int inFlight = 0, queued = 0;
    std::map<std::string, SourceStats> perSource;
};

class Engine {
public:
    struct Config {
        size_t memBytes = 16u << 20;
        uint64_t diskBytes = 64ull << 20;
        std::filesystem::path dir;  // the disk cache and quota.json; empty = no disk cache
        int maxQueued = 64, perMod = 16;
        std::string userAgent = "Melange";
        int maxLinks = 10000;
        int64_t staleSec = 24 * 3600;
        uint64_t maxTokenWaitMs = 120000;
        // A server for a source with DNS discovery (radio-browser), picked on a worker; "" = the source's host.
        std::function<std::string(const Source&)> discover;
    };
    struct Clock {
        std::function<uint64_t()> ms;   // monotonic
        std::function<int64_t()> unix;  // wall clock
    };
    // What the main thread tells the engine about the match each frame.
    struct Gate {
        bool inMatch = false, myTurn = false;
        bool allowInMatch = true;
        int matchKBps = 128;
    };
    // One line per answered request (Melange.log): never the key.
    using LogFn = std::function<void(const std::string& line)>;

    Engine(Transport* t, Config c, Clock clock = {});
    ~Engine();

    // Main thread (any thread is safe). Queues `r` for `w` (w.id is set here). Returns the id (never 0), or 0 and
    // "busy". A fresh copy in memory is delivered without a job (still through Take, never re-entrantly).
    uint32_t Submit(Request r, Waiter w, std::string* reason);
    // This mod's waiting request: removed, and its callback gets {ok = false, error = "cancelled"}. false if unknown
    // or another mod's.
    bool Cancel(const std::string& mod, uint32_t id);
    // Every waiter of generation `gen` of `mod`, dropped without a callback (a reload).
    void CancelGen(const std::string& mod, uint32_t gen);

    // Worker: one unit of work (a cache lookup, a decode, a request). 0 when work was done, else the milliseconds
    // until something may become ready (the caller waits on the condition variable at most that long).
    uint64_t Step();
    // Worker loop for a thread: Step until quit, waiting on the engine's condition variable in between.
    void RunWorker(const std::atomic<bool>* quit);
    void Wake();

    // Main thread: the next answer to deliver (false: none).
    bool TakeOne(Ready* out);
    size_t ReadyCount();

    void SetGate(const Gate& g);
    void SetLog(LogFn fn);
    Stats GetStats();
    // "ok" | "cooldown"; *untilUnix: when the cooldown ends.
    bool InCooldown(const std::string& sourceId, int64_t* untilUnix = nullptr);
    // The URL behind a link id this session handed out, or "".
    std::string LinkUrl(uint32_t id);
    // Requests queued or in flight for `mod` (its waiters).
    int Pending(const std::string& mod);

    // Exposed for the self-test.
    size_t MemBytes();
    bool DiskHas(const std::string& cacheKey);

private:
    struct MemEntry {
        std::shared_ptr<const std::string> body;
        int status = 200;
        int64_t fetchedAt = 0;
        std::string source;
        std::shared_ptr<const decode::Decoded> decoded[4];  // by decoder index (json, csv, rss, text unused)
        std::vector<std::pair<std::string, uint32_t>> links[4];
        size_t bytes = 0;
        bool inMem = false;
    };
    struct Job {
        uint64_t seq = 0;
        Request req;
        std::string cacheKey, joinKey, logText;
        std::vector<Waiter> waiters;
        bool cachePhase = true;  // the caches are looked at first
        bool running = false;
        uint64_t queuedMs = 0;
        std::shared_ptr<MemEntry> stale;  // a copy younger than 24 h, for an error
    };
    struct SourceState {
        TokenBucket bucket;
        DayQuota quota;
        int64_t cooldownUntilUnix = 0;
        int cooldownStatus = 0;
        SourceStats stats;
        bool configured = false;
    };

    std::shared_ptr<MemEntry> MemGet(const std::string& key);   // mx_ held
    void MemPut(const std::string& key, std::shared_ptr<MemEntry> e);  // mx_ held
    void Evict();                                                      // mx_ held: the LRU back to memBytes
    void PushReady(Ready r);                                           // mx_ held
    std::shared_ptr<MemEntry> DiskGet(const std::string& key);  // no lock held
    void DiskPut(const std::string& key, const MemEntry& e);     // no lock held
    void DiskIndex();                                            // diskMx_ held
    SourceState& Src(const Source* s);                           // mx_ held
    void QuotaLoad();                                            // mx_ held
    void QuotaSave();                                            // mx_ held
    // The outcome served from a cached copy (decoded now if this decoder has not read it yet). No lock held; nullptr
    // and *why when the copy does not decode.
    std::shared_ptr<Outcome> Build(const Request& r, const std::shared_ptr<MemEntry>& e, bool stale, std::string* why);
    std::shared_ptr<Outcome> StaleOr(Job* j, std::shared_ptr<Outcome> err);  // no lock held
    void Finish(Job* j, std::shared_ptr<Outcome> o, const char* how, uint64_t ms);  // mx_ held; j is gone after
    void FinishUnlocked(Job* j, std::shared_ptr<Outcome> o, const char* how, uint64_t ms);
    void RunJob(Job* j);
    bool Fresh(const MemEntry& e, int ttl, int64_t nowUnix) const;
    uint32_t AddLink(const std::string& url);  // mx_ held

    Transport* transport_;
    Config cfg_;
    Clock clock_;
    LogFn log_;

    std::mutex mx_;
    std::condition_variable cv_;
    uint64_t seq_ = 0;
    uint32_t nextId_ = 1;
    std::list<std::unique_ptr<Job>> jobs_;
    std::deque<Ready> ready_;
    std::atomic<size_t> readyCount_{0};  // ready_.size(), read without the lock by TakeOne's fast path
    std::map<std::string, bool> hostBusy_;
    std::unordered_map<std::string, SourceState> sources_;
    std::list<std::string> lru_;  // front = most recent
    std::unordered_map<std::string, std::pair<std::shared_ptr<MemEntry>, std::list<std::string>::iterator>> mem_;
    size_t memBytes_ = 0;
    Gate gate_;
    double matchBytes_ = 0;  // the match byte bucket (may go negative after a big answer)
    uint64_t matchLastMs_ = 0;
    Stats stats_;
    bool quotaLoaded_ = false;
    std::map<uint32_t, std::string> links_;
    std::unordered_map<std::string, uint32_t> linkByUrl_;
    uint32_t nextLink_ = 1;

    std::mutex diskMx_;
    bool diskIndexed_ = false;
    std::map<std::string, std::pair<uint64_t, int64_t>> diskIndex_;  // key -> (bytes, fetchedAt)
    uint64_t diskBytes_ = 0;
};

// The URL a request goes to (key added under its slot) and the same text for the log (the key masked).
std::string RequestUrl(const Request& r, bool forLog);
// The decoder name of a Decode bit and back ("json" | "csv" | "rss" | "text"; 0 for an unknown name).
const char* DecodeName(uint8_t bit);
uint8_t DecodeBit(std::string_view name);
}  // namespace melange::netfeed
