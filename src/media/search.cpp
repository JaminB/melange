// wum.media.search and the radio station resolver (search.h). Radio Browser, archive.org and Jamendo go through
// netfeed::FetchInternal (the registry's internal sources: one queue, one user agent, one log, the shared cache and
// rate rules); YouTube goes through the media helper (resolve.search). Nothing a search returns is trusted: the parsers
// in search_logic.h cap and clean every string and only keep urls that url::Classify{audio=true} accepts.
#include "media/search.h"

#include <windows.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "media/host.h"
#include "media/search_logic.h"
#include "media/station.h"
#include "melange/testcmd.h"
#include "netfeed/netfeed.h"

namespace melange::media {
namespace {
using search::Page;
using search::Source;
using search::Spec;

json::Value JObj() {
    json::Value v;
    v.type = json::Type::Object;
    return v;
}
json::Value JArr() {
    json::Value v;
    v.type = json::Type::Array;
    return v;
}
json::Value JStr(const std::string& s) {
    json::Value v;
    v.type = json::Type::String;
    v.string = s;
    return v;
}
json::Value JNum(double n) {
    json::Value v;
    v.type = json::Type::Number;
    v.number = n;
    return v;
}
json::Value JBool(bool b) {
    json::Value v;
    v.type = json::Type::Bool;
    v.boolean = b;
    return v;
}
void JSet(json::Value& o, const char* k, json::Value v) { o.members.emplace_back(k, std::move(v)); }

struct Pending {
    std::string mod;
    uint32_t token = 0;
    Source source = Source::YouTube;
    Spec spec;
    uint32_t netId = 0;     // netfeed's request
    uint32_t rid = 0;       // the helper's request (youtube)
    uint64_t deadline = 0;  // GetTickCount64
    bool ready = false;     // an answer already in hand (a cache hit), delivered by the next pump
    json::Value answer;
};

std::map<uint32_t, Pending> g_pending;
uint32_t g_next = 1;
search::Limiter g_limiter;
bool g_installed = false;

// YouTube answers (the helper's yt-dlp is slow): 10 minutes, at most 16.
struct YtCache {
    uint64_t expires = 0;
    Page page;
};
std::map<std::string, YtCache> g_ytCache;
std::set<std::string> g_clicked;  // station uuids whose click was counted this session

uint64_t Now() { return GetTickCount64(); }

json::Value PageJson(Source src, const Page& p, int limit) {
    json::Value o = JObj();
    JSet(o, "source", JStr(search::SourceName(src)));
    json::Value items = JArr();
    for (const search::Item& i : p.items) {
        if (static_cast<int>(items.items.size()) >= limit) break;
        json::Value one = JObj();
        JSet(one, "url", JStr(i.url));
        JSet(one, "kind", JStr(i.kind));
        JSet(one, "title", JStr(i.title));
        if (!i.artist.empty()) JSet(one, "artist", JStr(i.artist));
        if (i.durationMs > 0) JSet(one, "durationMs", JNum(static_cast<double>(i.durationMs)));
        JSet(one, "live", JBool(i.live));
        if (!i.tags.empty()) JSet(one, "tags", JStr(i.tags));
        if (!i.country.empty()) JSet(one, "country", JStr(i.country));
        if (!i.codec.empty()) JSet(one, "codec", JStr(i.codec));
        if (i.bitrate > 0) JSet(one, "bitrate", JNum(i.bitrate));
        if (!i.licence.empty()) JSet(one, "licence", JStr(i.licence));
        items.items.push_back(std::move(one));
    }
    JSet(o, "items", std::move(items));
    JSet(o, "next", JBool(p.next));
    return o;
}
json::Value ErrorJson(const char* code, const std::string& message) {
    json::Value o = JObj();
    JSet(o, "error", JStr(code));
    if (!message.empty()) JSet(o, "message", JStr(url::CleanTitle(message, 200)));
    return o;
}

// The search is over: the Lua callback gets `answer`, the mod's slot frees.
void Finish(uint32_t id, const json::Value& answer) {
    auto it = g_pending.find(id);
    if (it == g_pending.end()) return;
    const Pending p = std::move(it->second);
    g_pending.erase(it);
    g_limiter.Done(p.mod);
    if (host::Sink* s = host::CurrentSink()) s->Callback(p.mod, p.token, answer, true);
}

void FinishPage(uint32_t id, const Page& page) {
    auto it = g_pending.find(id);
    if (it == g_pending.end()) return;
    LOG_INFO("[media] search %s: %zu item(s)", search::SourceName(it->second.source), page.items.size());
    Finish(id, PageJson(it->second.source, page, it->second.spec.limit));
}

std::string Num(int v) { return std::to_string(v); }

// The netfeed request of a non-YouTube search.
bool BuildNet(const Spec& s, const std::string& jamendoId, std::string* source, netfeed::InternalRequest* r) {
    r->ttl = search::kCacheSeconds;
    switch (s.source) {
        case Source::Radio:
            *source = "radio-browser";
            if (!s.uuid.empty()) {
                r->path = "/json/stations/byuuid/" + s.uuid;
                return true;
            }
            r->path = "/json/stations/search";
            if (!url::CleanTitle(s.q, search::kMaxQueryBytes).empty()) r->query.push_back({"name", url::CleanTitle(s.q, search::kMaxQueryBytes)});
            if (!s.tag.empty()) r->query.push_back({"tag", s.tag});
            r->query.push_back({"limit", Num(s.limit)});
            r->query.push_back({"offset", Num(s.offset)});
            r->query.push_back({"hidebroken", "true"});
            r->query.push_back({"order", "clickcount"});
            r->query.push_back({"reverse", "true"});
            return true;
        case Source::Archive:
            *source = "archive-search";
            r->path = "/advancedsearch.php";
            r->query.push_back({"q", search::ArchiveQuery(s.q)});
            for (const char* f : {"identifier", "title", "creator", "date", "collection", "licenseurl"}) r->query.push_back({"fl[]", f});
            r->query.push_back({"sort[]", "downloads desc"});  // the popular recordings first
            r->query.push_back({"rows", Num(s.limit)});
            r->query.push_back({"page", Num(s.offset / s.limit + 1)});
            r->query.push_back({"output", "json"});
            return true;
        case Source::Jamendo:
            *source = "jamendo-api";
            r->path = "/v3.0/tracks/";
            r->query.push_back({"search", url::CleanTitle(s.q, search::kMaxQueryBytes)});
            r->query.push_back({"limit", Num(s.limit)});
            r->query.push_back({"offset", Num(s.offset)});
            r->query.push_back({"format", "json"});
            r->query.push_back({"include", "musicinfo"});
            r->key = jamendoId;
            return true;
        default:
            return false;
    }
}

Page ParseNet(const Spec& s, const netfeed::decode::Tree& t, bool allowHttp) {
    switch (s.source) {
        case Source::Radio: return search::ParseRadio(t, s.uuid.empty() ? s.limit : 1, allowHttp);
        case Source::Archive: return search::ParseArchive(t, s.limit, s.offset);
        default: return search::ParseJamendo(t, s.limit);
    }
}

bool ValidJamendoId(const std::string& id) {
    if (id.size() != 8) return false;
    for (const char c : id)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

std::string YtKey(const Spec& s) { return url::CleanTitle(s.q, search::kMaxQueryBytes) + '\x01' + Num(s.limit); }

void PumpFrame() {
    if (g_pending.empty()) return;
    const uint64_t now = Now();
    std::vector<uint32_t> ready, late;
    for (const auto& [id, p] : g_pending) {
        if (p.ready) ready.push_back(id);
        else if (now >= p.deadline) late.push_back(id);
    }
    for (const uint32_t id : ready) {
        auto it = g_pending.find(id);
        if (it == g_pending.end()) continue;
        const json::Value a = it->second.answer;
        Finish(id, a);
    }
    for (const uint32_t id : late) {
        auto it = g_pending.find(id);
        if (it == g_pending.end()) continue;
        const uint32_t net = it->second.netId, rid = it->second.rid;
        const std::string mod = it->second.mod;
        LOG_WARN("[media] search %s: timed out", search::SourceName(it->second.source));
        Finish(id, ErrorJson("timeout", "the search took too long"));
        if (net) netfeed::CancelInternal(net);
        if (rid) host::CancelResolve(mod, rid);
    }
}

// ---------------------------------------------------------------- the station resolver (radio:<uuid>)
void ResolveStation(const std::string& uuid, station::Done done) {
    if (!search::ValidUuid(uuid)) {
        done(false, "not a station id");
        return;
    }
    netfeed::InternalRequest r;
    r.path = "/json/stations/byuuid/" + uuid;
    r.ttl = 3600;  // a station lookup is cached for the session (and a while longer on disk)
    std::string why;
    const uint32_t id = netfeed::FetchInternal(
        "radio-browser", r,
        [uuid, done](const netfeed::Outcome& o) {
            if (!o.ok || !o.data) {
                done(false, o.ok ? std::string("no answer") : "radio directory: " + o.error);
                return;
            }
            const std::string stream = search::ParseStationStream(o.data->tree, uuid);
            if (stream.empty() || !url::ValidStreamUrl(stream, config::GetBool("Media", "AllowHttpRadio", true))) {
                done(false, stream.empty() ? "station unknown or broken" : "the stream URL is not allowed");
                return;
            }
            if (g_clicked.insert(uuid).second) {  // the directory counts a play once per station per session
                netfeed::InternalRequest c;
                c.path = "/json/url/" + uuid;
                c.ttl = 60;
                c.prio = netfeed::Prio::Low;
                std::string ignore;
                netfeed::FetchInternal("radio-browser", c, nullptr, &ignore);
            }
            done(true, stream);
        },
        &why);
    if (!id) done(false, "radio directory: " + why);
}

// media.station <uuid>: runs the station resolver and logs what it answers (the in-game check of the radio resolver).
bool VerbStation(std::string_view args, void*) {
    std::string uuid(args);
    while (!uuid.empty() && uuid.back() <= ' ') uuid.pop_back();
    while (!uuid.empty() && uuid.front() <= ' ') uuid.erase(uuid.begin());
    ResolveStation(uuid, [uuid](bool ok, const std::string& text) {
        LOG_INFO("[media] station %s: %s %s", uuid.c_str(), ok ? "stream" : "failed", text.c_str());
    });
    return true;
}
}  // namespace

namespace search {
void Install() {
    if (g_installed) return;
    g_installed = true;
    testcmd::Register("media.station", &VerbStation);
    station::SetResolver(ResolveStation);
    events::Subscribe(events::Event::Frame, [] { PumpFrame(); });
}
}  // namespace search

namespace host {
uint32_t Search(const std::string& mod, const SearchSpec& in, uint32_t token, std::string* reason) {
    Spec s;
    if (!search::ParseSource(in.source, &s.source)) {
        *reason = "invalid";
        return 0;
    }
    s.q = in.q;
    s.tag = in.tag;
    s.uuid = in.uuid;
    s.limit = in.limit;
    s.offset = in.offset;
    if (!CurrentSink()) {
        *reason = "unavailable";
        return 0;
    }
    if (!config::GetBool("Media", "AllowSearch", true)) {
        *reason = "disabled";
        return 0;
    }
    if (const char* bad = search::CheckSpec(s)) {
        *reason = bad;
        return 0;
    }
    std::string jamendoId;
    if (s.source == Source::Jamendo) {
        jamendoId = config::GetString("Media", "JamendoClientId", "");
        if (!ValidJamendoId(jamendoId)) {
            *reason = "no-key";
            return 0;
        }
    }
    if (s.source == Source::YouTube && !Available(reason)) return 0;
    if (const char* why = g_limiter.Admit(mod, s.source, Now())) {
        *reason = why;
        return 0;
    }
    const uint32_t id = g_next++;
    Pending& p = g_pending[id];
    p.mod = mod;
    p.token = token;
    p.source = s.source;
    p.spec = s;
    int timeout = config::GetInt("Media", "SearchTimeoutMs", 15000);
    timeout = timeout < 1000 ? 1000 : timeout > 60000 ? 60000 : timeout;
    p.deadline = Now() + static_cast<uint64_t>(timeout);
    auto fail = [&](const std::string& why) -> uint32_t {
        g_limiter.Done(mod);
        g_pending.erase(id);
        *reason = why;
        return 0;
    };

    if (s.source == Source::YouTube) {
        const std::string key = YtKey(s);
        auto hit = g_ytCache.find(key);
        if (hit != g_ytCache.end() && hit->second.expires > Now()) {
            p.ready = true;
            p.answer = PageJson(s.source, hit->second.page, s.limit);
            return id;
        }
        std::string why;
        const uint32_t rid = ResolveSearchTo(
            mod, s.q, s.limit,
            [id, key](const json::Value& arg) {
                if (!g_pending.count(id)) return;
                const json::Value* err = arg.Get("error");
                if (err && err->IsString()) {
                    const std::string& e = err->string;
                    const json::Value* m = arg.Get("message");
                    Finish(id, ErrorJson(e == "timeout" ? "timeout" : e == "network" ? "network" : "ytdlp", m && m->IsString() ? m->string : ""));
                    return;
                }
                std::vector<search::YtRow> rows;
                const json::Value* items = arg.Get("items");
                if (items && items->IsArray())
                    for (const json::Value& i : items->items) {
                        if (!i.IsObject() || rows.size() >= 100) continue;
                        search::YtRow y;
                        auto str = [&](const char* k) {
                            const json::Value* v = i.Get(k);
                            return v && v->IsString() ? v->string : std::string();
                        };
                        y.url = str("url");
                        y.title = str("title");
                        y.artist = str("artist");
                        const json::Value* d = i.Get("duration");
                        y.durationSec = d && d->IsNumber() ? d->number : 0;
                        const json::Value* l = i.Get("live");
                        y.live = l && l->IsBool() && l->boolean;
                        rows.push_back(std::move(y));
                    }
                Page page = search::FromYoutube(rows);
                if (g_ytCache.size() >= 16) g_ytCache.clear();
                g_ytCache[key] = {Now() + static_cast<uint64_t>(search::kCacheSeconds) * 1000, page};
                FinishPage(id, page);
            },
            &why);
        if (!rid) return fail(why == "invalid" ? "invalid" : why == "busy" ? "busy" : "pack");
        p.rid = rid;
        return id;
    }

    std::string source, why;
    netfeed::InternalRequest r;
    if (!BuildNet(s, jamendoId, &source, &r)) return fail("invalid");
    const bool allowHttp = config::GetBool("Media", "AllowHttpRadio", true);
    const uint32_t net = netfeed::FetchInternal(
        source, r,
        [id, s, allowHttp](const netfeed::Outcome& o) {
            if (!g_pending.count(id)) return;
            if (!o.ok) {
                if (o.error == "cancelled") return;
                Finish(id, ErrorJson(search::MapNetError(o.error), o.message));
                return;
            }
            if (!o.data) {
                Finish(id, ErrorJson("network", "no data"));
                return;
            }
            FinishPage(id, ParseNet(s, o.data->tree, allowHttp));
        },
        &why);
    if (!net) return fail(search::MapNetRefusal(why));
    // FetchInternal never calls back inside the call, so the pending entry is still ours.
    g_pending[id].netId = net;
    return id;
}

void CancelSearch(const std::string& mod, uint32_t id) {
    auto it = g_pending.find(id);
    if (it == g_pending.end() || it->second.mod != mod) return;
    const uint32_t net = it->second.netId, rid = it->second.rid;
    g_pending.erase(it);
    g_limiter.Done(mod);
    if (net) netfeed::CancelInternal(net);
    if (rid) CancelResolve(mod, rid);
}
}  // namespace host
}  // namespace melange::media
