// netfeed's engine (Melange 0.18.0); see engine.h. Lock order: mx_, then diskMx_ (never the other way). Decoding, the
// transport and disk reads run with no lock held.
#include "netfeed/engine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <process.h>
#include <sstream>
#include <system_error>

#include "tools/hash.h"

namespace melange::netfeed {
namespace fs = std::filesystem;

namespace {
int DecodeIndex(uint8_t bit) {
    switch (bit) {
        case kDecodeJson: return 0;
        case kDecodeCsv: return 1;
        case kDecodeRss: return 2;
        default: return 3;
    }
}
uint64_t SteadyMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
int64_t WallUnix() {
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
bool SecHost(const std::string& host) {
    return host == "sec.gov" || (host.size() > 8 && host.compare(host.size() - 8, 8, ".sec.gov") == 0);
}
std::shared_ptr<Outcome> Error(const char* error, std::string message, int status = 0, int64_t retryAfter = -1) {
    auto o = std::make_shared<Outcome>();
    o->ok = false;
    o->error = error;
    o->message = std::move(message);
    o->status = status;
    o->retryAfter = retryAfter;
    return o;
}
// Errors a stale copy may stand in for: the source could not answer, not "your request is wrong".
bool StaleCovers(const Outcome& o) {
    return o.error == "network" || o.error == "timeout" || o.error == "rate" || o.error == "blocked" ||
           (o.error == "status" && o.status >= 500);
}
}  // namespace

const char* DecodeName(uint8_t bit) {
    switch (bit) {
        case kDecodeJson: return "json";
        case kDecodeCsv: return "csv";
        case kDecodeRss: return "rss";
        case kDecodeText: return "text";
        default: return "?";
    }
}
uint8_t DecodeBit(std::string_view name) {
    if (name == "json") return kDecodeJson;
    if (name == "csv") return kDecodeCsv;
    if (name == "rss") return kDecodeRss;
    if (name == "text") return kDecodeText;
    return 0;
}

std::string RequestUrl(const Request& r, bool forLog) {
    std::string url = "https://";
    url += r.host.empty() ? r.src->host : r.host;
    url += r.path;
    std::vector<QueryArg> q = r.query;
    if (!forLog && !r.key.empty() && r.src->keyParam) q.push_back({r.src->keyParam, r.key});
    const std::string qs = CanonicalQuery(q);
    if (!qs.empty()) url += "?" + qs;
    if (forLog && !r.key.empty()) url += qs.empty() ? "?<key>" : "&<key>";
    return url;
}

Engine::Engine(Transport* t, Config c, Clock clock) : transport_(t), cfg_(std::move(c)), clock_(std::move(clock)) {
    if (!clock_.ms) clock_.ms = SteadyMs;
    if (!clock_.unix) clock_.unix = WallUnix;
}
Engine::~Engine() = default;

void Engine::SetLog(LogFn fn) {
    std::lock_guard lk(mx_);
    log_ = std::move(fn);
}

bool Engine::Fresh(const MemEntry& e, int ttl, int64_t nowUnix) const {
    const int64_t age = nowUnix - e.fetchedAt;
    return age >= -60 && age < ttl;  // a clock that moved back a little still counts as fresh
}

Engine::SourceState& Engine::Src(const Source* s) {
    SourceState& st = sources_[s->id];
    if (!st.configured) {
        st.bucket.Configure(s->perMin, s->burst);
        st.configured = true;
    }
    return st;
}

// ---------------------------------------------------------------------------------------------------------------- links
uint32_t Engine::AddLink(const std::string& url) {
    auto it = linkByUrl_.find(url);
    if (it != linkByUrl_.end()) return it->second;
    const uint32_t id = nextLink_++;
    links_[id] = url;
    linkByUrl_[url] = id;
    while (static_cast<int>(links_.size()) > cfg_.maxLinks) {
        linkByUrl_.erase(links_.begin()->second);
        links_.erase(links_.begin());
    }
    return id;
}
std::string Engine::LinkUrl(uint32_t id) {
    std::lock_guard lk(mx_);
    auto it = links_.find(id);
    return it == links_.end() ? std::string() : it->second;
}

// ---------------------------------------------------------------------------------------------------------------- memory
std::shared_ptr<Engine::MemEntry> Engine::MemGet(const std::string& key) {
    auto it = mem_.find(key);
    if (it == mem_.end()) return nullptr;
    lru_.splice(lru_.begin(), lru_, it->second.second);
    return it->second.first;
}
void Engine::MemPut(const std::string& key, std::shared_ptr<MemEntry> e) {
    auto it = mem_.find(key);
    if (it != mem_.end()) {
        memBytes_ -= it->second.first->bytes;
        it->second.first->inMem = false;
        lru_.erase(it->second.second);
        mem_.erase(it);
    }
    if (e->bytes > cfg_.memBytes) return;  // never cached in memory (the disk still has it)
    e->inMem = true;
    lru_.push_front(key);
    mem_[key] = {e, lru_.begin()};
    memBytes_ += e->bytes;
    Evict();
}
void Engine::Evict() {
    while (memBytes_ > cfg_.memBytes && !lru_.empty()) {
        const std::string victim = lru_.back();
        auto v = mem_.find(victim);
        memBytes_ -= v->second.first->bytes;
        v->second.first->inMem = false;
        mem_.erase(v);
        lru_.pop_back();
    }
}
size_t Engine::MemBytes() {
    std::lock_guard lk(mx_);
    return memBytes_;
}

// ---------------------------------------------------------------------------------------------------------------- disk
// A cache file is "<key>.nc": the line "MNC1 <fetchedAt> <status> <source>\n", then the body.
void Engine::DiskIndex() {
    if (diskIndexed_) return;
    diskIndexed_ = true;
    if (cfg_.dir.empty()) return;
    std::error_code ec;
    fs::create_directories(cfg_.dir, ec);
    const int64_t now = clock_.unix();
    std::vector<fs::path> old;
    for (fs::directory_iterator it(cfg_.dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        if (p.extension() != L".nc") {
            if (p.extension() == L".tmp") old.push_back(p);
            continue;
        }
        std::ifstream f(p, std::ios::binary);
        std::string head;
        std::getline(f, head);
        long long at = 0;
        int status = 0;
        char src[64] = {};
        if (sscanf_s(head.c_str(), "MNC1 %lld %d %63s", &at, &status, src, static_cast<unsigned>(sizeof src)) != 3 ||
            now - at > cfg_.staleSec) {
            f.close();
            old.push_back(p);
            continue;
        }
        const uint64_t size = static_cast<uint64_t>(it->file_size(ec));
        diskIndex_[p.stem().string()] = {size, at};
        diskBytes_ += size;
    }
    for (const fs::path& p : old) fs::remove(p, ec);
}

std::shared_ptr<Engine::MemEntry> Engine::DiskGet(const std::string& key) {
    if (cfg_.dir.empty()) return nullptr;
    std::lock_guard lk(diskMx_);
    DiskIndex();
    if (!diskIndex_.count(key)) return nullptr;
    std::ifstream f(cfg_.dir / (key + ".nc"), std::ios::binary);
    if (!f) return nullptr;
    std::string head;
    std::getline(f, head);
    long long at = 0;
    int status = 0;
    char src[64] = {};
    if (sscanf_s(head.c_str(), "MNC1 %lld %d %63s", &at, &status, src, static_cast<unsigned>(sizeof src)) != 3) return nullptr;
    std::ostringstream ss;
    ss << f.rdbuf();
    auto e = std::make_shared<MemEntry>();
    auto body = std::make_shared<std::string>(ss.str());
    e->bytes = body->size();
    e->body = std::move(body);
    e->status = status;
    e->fetchedAt = at;
    e->source = src;
    return e;
}

void Engine::DiskPut(const std::string& key, const MemEntry& e) {
    if (cfg_.dir.empty() || !e.body) return;
    std::lock_guard lk(diskMx_);
    DiskIndex();
    std::error_code ec;
    fs::create_directories(cfg_.dir, ec);
    const fs::path tmp = cfg_.dir / (key + "." + std::to_string(_getpid()) + ".tmp");  // two game copies may share the cache
    const fs::path dst = cfg_.dir / (key + ".nc");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        char head[128];
        snprintf(head, sizeof head, "MNC1 %lld %d %s\n", static_cast<long long>(e.fetchedAt), e.status, e.source.c_str());
        f << head;
        f.write(e.body->data(), static_cast<std::streamsize>(e.body->size()));
        if (!f) {
            f.close();
            fs::remove(tmp, ec);
            return;
        }
    }
    fs::rename(tmp, dst, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return;
    }
    auto old = diskIndex_.find(key);
    if (old != diskIndex_.end()) diskBytes_ -= old->second.first;
    const uint64_t size = e.body->size() + 40;
    diskIndex_[key] = {size, e.fetchedAt};
    diskBytes_ += size;
    while (diskBytes_ > cfg_.diskBytes && !diskIndex_.empty()) {
        auto victim = std::min_element(diskIndex_.begin(), diskIndex_.end(),
                                       [](const auto& a, const auto& b) { return a.second.second < b.second.second; });
        fs::remove(cfg_.dir / (victim->first + ".nc"), ec);
        diskBytes_ -= victim->second.first;
        diskIndex_.erase(victim);
    }
}

bool Engine::DiskHas(const std::string& key) {
    std::lock_guard lk(diskMx_);
    DiskIndex();
    return diskIndex_.count(key) != 0;
}

// ---------------------------------------------------------------------------------------------------------------- quota
void Engine::QuotaLoad() {
    if (quotaLoaded_) return;
    quotaLoaded_ = true;
    if (cfg_.dir.empty()) return;
    std::ifstream f(cfg_.dir / "quota.json", std::ios::binary);
    if (!f) return;
    std::ostringstream ss;
    ss << f.rdbuf();
    decode::Decoded d;
    std::string why;
    if (!decode::DecodeJson(ss.str(), &d, &why)) return;
    const decode::Tree& t = d.tree;
    const int64_t day = t.Get(t.root, "day"), used = t.Get(t.root, "used");
    if (day < 0 || used < 0 || t.At(static_cast<uint32_t>(day)).type != decode::NodeType::Int ||
        t.At(static_cast<uint32_t>(used)).type != decode::NodeType::Obj)
        return;
    const decode::Node& u = t.At(static_cast<uint32_t>(used));
    for (uint32_t k = 0; k < u.n; ++k) {
        const decode::Node& v = t.At(t.Val(u, k));
        if (v.type != decode::NodeType::Int) continue;
        const std::string id(t.Str(t.At(t.Key(u, k))));
        SourceState& st = sources_[id];
        st.quota.day = t.At(static_cast<uint32_t>(day)).i;
        st.quota.used = static_cast<int>(v.i);
    }
}
void Engine::QuotaSave() {
    if (cfg_.dir.empty()) return;
    const int64_t today = clock_.unix() / 86400;
    std::string out = "{\"day\": " + std::to_string(today) + ", \"used\": {";
    bool first = true;
    for (const auto& [id, st] : sources_) {
        if (st.quota.day != today || st.quota.used <= 0) continue;
        out += (first ? "\"" : ", \"") + id + "\": " + std::to_string(st.quota.used);
        first = false;
    }
    out += "}}\n";
    std::error_code ec;
    fs::create_directories(cfg_.dir, ec);
    std::ofstream f(cfg_.dir / "quota.json", std::ios::binary | std::ios::trunc);
    f << out;
}

// ---------------------------------------------------------------------------------------------------------------- submit
uint32_t Engine::Submit(Request r, Waiter w, std::string* reason) {
    const std::string cacheKey = CacheKey(r.src->id, r.path, r.query);
    const std::string joinKey = cacheKey + "|" + DecodeName(r.decode);
    std::shared_ptr<Outcome> memHit;
    {
        std::lock_guard lk(mx_);
        w.id = nextId_++;
        if (!nextId_) nextId_ = 1;
        // A fresh copy this decoder already read: answered without a job.
        if (auto e = MemGet(cacheKey); e && Fresh(*e, r.ttl, clock_.unix())) {
            const int idx = DecodeIndex(r.decode);
            if (r.decode == kDecodeText || e->decoded[idx]) {
                auto o = std::make_shared<Outcome>();
                o->ok = true;
                o->status = e->status;
                o->data = e->decoded[idx];
                if (r.decode == kDecodeText) o->body = e->body;
                o->linkIds = e->links[idx];
                o->fetchedAt = e->fetchedAt;
                o->age = std::max<int64_t>(0, clock_.unix() - e->fetchedAt);
                o->cached = true;
                o->bytes = e->body ? e->body->size() : 0;
                o->source = r.src->id;
                ++stats_.requests;
                ++stats_.hits;
                SourceState& st = Src(r.src);
                ++st.stats.requests;
                ++st.stats.hits;
                PushReady({w, o});
                if (log_)
                    log_("[netfeed] " + std::string(r.src->id) + " " + RequestUrl(r, true) + " -> cache " + std::to_string(o->status) +
                         " " + std::to_string(o->bytes) + " B age " + std::to_string(o->age) + " s (" + (w.mod.empty() ? "core" : w.mod) + ")");
                return w.id;
            }
        }
        if (!w.mod.empty()) {
            int mine = 0;
            for (const auto& j : jobs_)
                for (const Waiter& x : j->waiters) mine += x.mod == w.mod;
            if (mine >= cfg_.perMod) {
                *reason = "busy";
                return 0;
            }
        }
        ++stats_.requests;
        ++Src(r.src).stats.requests;
        for (auto& j : jobs_)
            if (j->joinKey == joinKey) {
                // A higher priority lifts the shared request; a later, longer ttl does not matter (it is fetched now).
                if (r.prio > j->req.prio) j->req.prio = r.prio;
                j->waiters.push_back(w);
                return w.id;
            }
        if (static_cast<int>(jobs_.size()) >= cfg_.maxQueued) {
            --stats_.requests;
            --Src(r.src).stats.requests;
            *reason = "busy";
            return 0;
        }
        auto j = std::make_unique<Job>();
        j->seq = ++seq_;
        j->cacheKey = cacheKey;
        j->joinKey = joinKey;
        j->logText = RequestUrl(r, true);
        j->req = std::move(r);
        j->queuedMs = clock_.ms();
        j->waiters.push_back(w);
        jobs_.push_back(std::move(j));
    }
    cv_.notify_one();
    return w.id;
}

bool Engine::Cancel(const std::string& mod, uint32_t id) {
    std::lock_guard lk(mx_);
    for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
        Job& j = **it;
        for (size_t k = 0; k < j.waiters.size(); ++k) {
            if (j.waiters[k].id != id) continue;
            if (j.waiters[k].mod != mod) return false;
            Waiter w = std::move(j.waiters[k]);
            j.waiters.erase(j.waiters.begin() + static_cast<ptrdiff_t>(k));
            PushReady({std::move(w), Error("cancelled", "cancelled by the mod")});
            if (j.waiters.empty() && !j.running) jobs_.erase(it);
            return true;
        }
    }
    for (Ready& r : ready_)
        if (r.waiter.id == id) {
            if (r.waiter.mod != mod) return false;
            if (r.outcome->error == "cancelled") return false;
            r.outcome = Error("cancelled", "cancelled by the mod");
            return true;
        }
    return false;
}

void Engine::PushReady(Ready r) {
    ready_.push_back(std::move(r));
    readyCount_.store(ready_.size(), std::memory_order_release);
}

void Engine::CancelGen(const std::string& mod, uint32_t gen) {
    std::lock_guard lk(mx_);
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        Job& j = **it;
        j.waiters.erase(std::remove_if(j.waiters.begin(), j.waiters.end(), [&](const Waiter& w) { return w.mod == mod && w.gen == gen; }),
                        j.waiters.end());
        if (j.waiters.empty() && !j.running) it = jobs_.erase(it);
        else ++it;
    }
    ready_.erase(std::remove_if(ready_.begin(), ready_.end(), [&](const Ready& r) { return r.waiter.mod == mod && r.waiter.gen == gen; }),
                 ready_.end());
    readyCount_.store(ready_.size(), std::memory_order_release);
}

int Engine::Pending(const std::string& mod) {
    std::lock_guard lk(mx_);
    int n = 0;
    for (const auto& j : jobs_)
        for (const Waiter& w : j->waiters) n += w.mod == mod;
    return n;
}

// ---------------------------------------------------------------------------------------------------------------- work
std::shared_ptr<Outcome> Engine::Build(const Request& r, const std::shared_ptr<MemEntry>& e, bool stale, std::string* why) {
    const int idx = DecodeIndex(r.decode);
    std::shared_ptr<const decode::Decoded> d;
    std::vector<std::pair<std::string, uint32_t>> links;
    {
        std::lock_guard lk(mx_);
        d = e->decoded[idx];
        links = e->links[idx];
    }
    if (!d && r.decode != kDecodeText) {
        auto fresh = std::make_shared<decode::Decoded>();
        bool ok = false;
        if (r.decode == kDecodeJson) ok = decode::DecodeJson(*e->body, fresh.get(), why, std::string_view(r.src->id) == "gdelt-doc");
        else if (r.decode == kDecodeCsv) ok = decode::DecodeCsv(*e->body, fresh.get(), why);
        else if (r.decode == kDecodeRss) ok = decode::DecodeRss(*e->body, fresh.get(), why);
        if (!ok) return nullptr;
        std::lock_guard lk(mx_);
        if (e->decoded[idx]) {  // another worker decoded it meanwhile
            d = e->decoded[idx];
            links = e->links[idx];
        } else {
            links.clear();
            for (size_t k = 0; k < fresh->links.size(); ++k) {
                if (fresh->links[k].empty()) continue;
                const uint32_t id = AddLink(fresh->links[k]);
                if (fresh->linkSlots[k]) fresh->tree.nodes[fresh->linkSlots[k]].i = id;
                links.emplace_back(fresh->links[k], id);
            }
            e->decoded[idx] = fresh;
            e->links[idx] = links;
            const size_t add = fresh->tree.Bytes();
            e->bytes += add;
            if (e->inMem) {
                memBytes_ += add;
                Evict();
            }
            d = fresh;
        }
    }
    auto o = std::make_shared<Outcome>();
    o->ok = true;
    o->status = e->status;
    o->data = d;
    if (r.decode == kDecodeText) o->body = e->body;
    o->linkIds = std::move(links);
    o->fetchedAt = e->fetchedAt;
    o->age = std::max<int64_t>(0, clock_.unix() - e->fetchedAt);
    o->cached = true;
    o->stale = stale;
    o->bytes = e->body ? e->body->size() : 0;
    o->source = r.src->id;
    return o;
}

std::shared_ptr<Outcome> Engine::StaleOr(Job* j, std::shared_ptr<Outcome> err) {
    if (!j->stale || !StaleCovers(*err)) return err;
    if (clock_.unix() - j->stale->fetchedAt >= cfg_.staleSec) return err;
    std::string why;
    auto o = Build(j->req, j->stale, true, &why);
    if (!o) return err;
    o->message = err->error + ": " + err->message;  // why the copy is stale
    return o;
}

void Engine::Finish(Job* j, std::shared_ptr<Outcome> o, const char* how, uint64_t ms) {
    if (!o->ok || o->stale) {
        SourceState& st = Src(j->req.src);
        if (!o->ok) {
            ++st.stats.errors;
            st.stats.lastError = o->error;
        }
    }
    if (o->ok && o->cached && !o->stale) {
        stats_.hits += j->waiters.size();
        Src(j->req.src).stats.hits += j->waiters.size();
    }
    if (log_) {
        std::string who;
        for (const Waiter& w : j->waiters) {
            if (!who.empty()) who += ",";
            who += w.mod.empty() ? "core" : w.mod;
        }
        std::string line = "[netfeed] " + std::string(j->req.src->id) + " " + j->logText + " -> " + how + " ";
        if (o->ok) line += std::to_string(o->status) + " " + std::to_string(o->bytes) + " B" + (o->stale ? " stale" : "");
        else line += o->error + (o->status ? " " + std::to_string(o->status) : std::string()) + " (" + o->message.substr(0, 160) + ")";
        line += " " + std::to_string(ms) + " ms";
        line += " (" + (who.empty() ? std::string("no waiters") : who) + ")";
        log_(line);
    }
    for (Waiter& w : j->waiters) PushReady({std::move(w), o});
    for (auto it = jobs_.begin(); it != jobs_.end(); ++it)
        if (it->get() == j) {
            jobs_.erase(it);
            break;
        }
}

void Engine::FinishUnlocked(Job* j, std::shared_ptr<Outcome> o, const char* how, uint64_t ms) {
    std::lock_guard lk(mx_);
    Finish(j, std::move(o), how, ms);
}

uint64_t Engine::Step() {
    Job* pick = nullptr;
    std::shared_ptr<Outcome> failNow;
    {
        std::lock_guard lk(mx_);
        const uint64_t now = clock_.ms();
        const int64_t nowUnix = clock_.unix();
        // The match byte bucket: MatchKBps, at most 2 s of credit.
        const double rate = std::max(1, gate_.matchKBps) * 1024.0;
        if (matchLastMs_ && now > matchLastMs_) matchBytes_ = std::min(rate * 2, matchBytes_ + (now - matchLastMs_) * rate / 1000.0);
        matchLastMs_ = now;
        uint64_t wait = 1000;
        Job* best = nullptr;
        auto better = [](const Job* a, const Job* b) {
            if (!b) return true;
            if (a->req.prio != b->req.prio) return a->req.prio > b->req.prio;
            return a->seq < b->seq;
        };
        for (auto& up : jobs_) {
            Job* j = up.get();
            if (j->running) continue;
            if (j->cachePhase) {
                if (better(j, best)) best = j;
                continue;
            }
            SourceState& st = Src(j->req.src);
            if (st.cooldownUntilUnix > nowUnix) {
                const int64_t left = st.cooldownUntilUnix - nowUnix;
                const bool blocked = st.cooldownStatus == 403 || st.cooldownStatus == 451;
                failNow = Error(blocked ? "blocked" : "rate",
                                std::string(j->req.src->id) + " is resting after HTTP " + std::to_string(st.cooldownStatus), 0, left);
                pick = j;
                break;
            }
            const std::string& host = j->req.host.empty() ? std::string(j->req.src->host) : j->req.host;
            if (hostBusy_[host]) continue;
            if (gate_.inMatch) {
                if (!gate_.allowInMatch || (gate_.myTurn && j->req.prio == Prio::Low)) {
                    wait = std::min<uint64_t>(wait, 250);
                    continue;
                }
                if (matchBytes_ < 0) {
                    wait = std::min<uint64_t>(wait, static_cast<uint64_t>(-matchBytes_ * 1000 / rate) + 1);
                    continue;
                }
            }
            const int limit = !j->req.key.empty() && j->req.src->perDayKeyed ? j->req.src->perDayKeyed : j->req.src->perDay;
            if (limit > 0) {
                QuotaLoad();
                if (st.quota.day == nowUnix / 86400 && st.quota.used >= limit) {
                    failNow = Error("rate", std::string(j->req.src->id) + ": the daily quota of " + std::to_string(limit) + " is used up", 0,
                                    86400 - nowUnix % 86400);
                    pick = j;
                    break;
                }
            }
            const uint64_t w = st.bucket.WaitMs(now);
            if (w > 0) {
                if (now - j->queuedMs + w > cfg_.maxTokenWaitMs) {
                    failNow = Error("rate", std::string(j->req.src->id) + ": too many requests queued for its rate", 0,
                                    static_cast<int64_t>(w / 1000 + 1));
                    pick = j;
                    break;
                }
                wait = std::min(wait, w);
                continue;
            }
            if (better(j, best)) best = j;
        }
        if (!pick) {
            if (!best) return std::max<uint64_t>(wait, 1);
            pick = best;
            if (!pick->cachePhase) {
                const std::string host = pick->req.host.empty() ? std::string(pick->req.src->host) : pick->req.host;
                hostBusy_[host] = true;
                SourceState& st = Src(pick->req.src);
                st.bucket.TryTake(now);
                const int limit = !pick->req.key.empty() && pick->req.src->perDayKeyed ? pick->req.src->perDayKeyed : pick->req.src->perDay;
                if (limit > 0) {
                    st.quota.TryUse(limit, nowUnix);
                    QuotaSave();
                }
            }
        }
        pick->running = true;
    }
    if (failNow) {
        FinishUnlocked(pick, StaleOr(pick, failNow), "refused", 0);
        return 0;
    }
    RunJob(pick);
    return 0;
}

void Engine::RunJob(Job* j) {
    const uint64_t t0 = clock_.ms();
    if (j->cachePhase) {
        std::shared_ptr<MemEntry> e;
        {
            std::lock_guard lk(mx_);
            e = MemGet(j->cacheKey);
        }
        if (!e) {
            e = DiskGet(j->cacheKey);
            if (e) {
                std::lock_guard lk(mx_);
                if (auto again = MemGet(j->cacheKey)) e = again;
                else MemPut(j->cacheKey, e);
            }
        }
        if (e && Fresh(*e, j->req.ttl, clock_.unix())) {
            std::string why;
            if (auto o = Build(j->req, e, false, &why)) {
                FinishUnlocked(j, o, "cache", clock_.ms() - t0);
                return;
            }
        }
        {
            std::lock_guard lk(mx_);
            j->stale = e && clock_.unix() - e->fetchedAt < cfg_.staleSec ? e : nullptr;
            j->cachePhase = false;
            j->running = false;
        }
        cv_.notify_one();
        return;
    }

    const Request& r = j->req;
    const std::string host = r.host.empty() ? std::string(r.src->host) : r.host;  // the one-in-flight key
    Request wire = r;
    if (wire.host.empty() && r.src->discover && *r.src->discover && cfg_.discover) wire.host = cfg_.discover(*r.src);
    std::string ua = cfg_.userAgent;
    const std::string wireHost = wire.host.empty() ? std::string(r.src->host) : wire.host;
    if (r.src->contact && std::string_view(r.src->contact) == "sec" && !r.contact.empty() && SecHost(wireHost)) ua += " " + r.contact;
    const uint64_t cap = std::min<uint64_t>(r.maxBytes ? r.maxBytes : r.src->maxBytes, r.src->maxBytes);
    HttpAnswer a;
    std::string kind, message;
    const uint32_t totalMs = static_cast<uint32_t>(std::clamp(r.src->timeoutSec > 0 ? r.src->timeoutSec : 20, 5, 60)) * 1000u;
    const bool answered = transport_->Get(RequestUrl(wire, false), ua, cap, totalMs, nullptr, &a, &kind, &message);
    const int64_t nowUnix = clock_.unix();
    {
        std::lock_guard lk(mx_);
        hostBusy_[host] = false;
        stats_.bytes += a.body.size();
        if (gate_.inMatch) matchBytes_ -= static_cast<double>(a.body.size());
    }
    cv_.notify_one();
    const uint64_t ms = clock_.ms() - t0;
    if (!answered) {
        if (kind.empty()) kind = "network";
        FinishUnlocked(j, StaleOr(j, Error(kind.c_str(), message)), "net", ms);
        return;
    }
    if (a.status >= 200 && a.status < 300) {
        auto e = std::make_shared<MemEntry>();
        e->body = std::make_shared<std::string>(std::move(a.body));
        e->bytes = e->body->size();
        e->status = a.status;
        e->fetchedAt = nowUnix;
        e->source = r.src->id;
        std::string why;
        auto o = Build(r, e, false, &why);
        if (!o) {
            FinishUnlocked(j, Error("decode", why, a.status), "net", ms);
            return;
        }
        o->cached = false;
        DiskPut(j->cacheKey, *e);
        std::lock_guard lk(mx_);
        MemPut(j->cacheKey, e);
        Finish(j, o, "net", ms);
        return;
    }
    const int64_t cd = CooldownMs(a.status, ParseRetryAfter(a.retryAfter, nowUnix));
    std::shared_ptr<Outcome> err;
    if (cd > 0) {
        {
            std::lock_guard lk(mx_);
            SourceState& st = Src(r.src);
            st.cooldownUntilUnix = nowUnix + cd / 1000;
            st.cooldownStatus = a.status;
        }
        const bool blocked = a.status == 403 || a.status == 451;
        err = Error(blocked ? "blocked" : "rate", "HTTP " + std::to_string(a.status), a.status, cd / 1000);
    } else if (a.status >= 300 && a.status < 400) {
        err = Error("status", "HTTP " + std::to_string(a.status) + " (redirects are not followed)", a.status);
    } else {
        err = Error("status", "HTTP " + std::to_string(a.status), a.status);
    }
    FinishUnlocked(j, StaleOr(j, err), "net", ms);
}

void Engine::RunWorker(const std::atomic<bool>* quit) {
    while (!quit->load()) {
        const uint64_t wait = Step();
        if (!wait) continue;
        std::unique_lock lk(mx_);
        cv_.wait_for(lk, std::chrono::milliseconds(std::min<uint64_t>(wait, 1000)));
    }
}
void Engine::Wake() { cv_.notify_all(); }

bool Engine::TakeOne(Ready* out) {
    if (readyCount_.load(std::memory_order_acquire) == 0) return false;  // the frame pump's common case: no lock
    std::lock_guard lk(mx_);
    if (ready_.empty()) return false;
    *out = std::move(ready_.front());
    ready_.pop_front();
    readyCount_.store(ready_.size(), std::memory_order_release);
    return true;
}
size_t Engine::ReadyCount() {
    std::lock_guard lk(mx_);
    return ready_.size();
}

void Engine::SetGate(const Gate& g) {
    bool wake = false;
    {
        std::lock_guard lk(mx_);
        if (g.inMatch && !gate_.inMatch) matchBytes_ = std::max(1, g.matchKBps) * 1024.0;
        wake = g.inMatch != gate_.inMatch || g.myTurn != gate_.myTurn || g.allowInMatch != gate_.allowInMatch;
        gate_ = g;
    }
    if (wake) cv_.notify_all();
}

Stats Engine::GetStats() {
    std::lock_guard lk(mx_);
    Stats s = stats_;
    s.inFlight = 0;
    s.queued = 0;
    for (const auto& j : jobs_) {
        if (j->running && !j->cachePhase) ++s.inFlight;
        else ++s.queued;
    }
    const uint64_t now = clock_.ms();
    const int64_t nowUnix = clock_.unix();
    for (auto& [id, st] : sources_) {
        if (!st.configured) continue;
        SourceStats ss = st.stats;
        if (st.cooldownUntilUnix > nowUnix) ss.nextAt = st.cooldownUntilUnix;
        else if (const uint64_t w = st.bucket.WaitMs(now)) ss.nextAt = nowUnix + static_cast<int64_t>((w + 999) / 1000);
        s.perSource[id] = ss;
    }
    return s;
}

bool Engine::InCooldown(const std::string& sourceId, int64_t* untilUnix) {
    std::lock_guard lk(mx_);
    auto it = sources_.find(sourceId);
    if (it == sources_.end() || it->second.cooldownUntilUnix <= clock_.unix()) return false;
    if (untilUnix) *untilUnix = it->second.cooldownUntilUnix;
    return true;
}
}  // namespace melange::netfeed
