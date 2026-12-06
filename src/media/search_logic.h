#pragma once
// wum.media.search, the pure part (Melange 0.18.0, Holo): the argument rules, the archive.org query sanitiser, the
// per-mod limiter and the parsers that turn a decoded Radio Browser, archive.org or Jamendo answer (and the helper's
// YouTube rows) into at most 30 trimmed items. No game, no network, no globals: media_selftest runs it on canned JSON,
// hostile bodies included. search.cpp does the fetching through netfeed::FetchInternal.
//
// Every string out of here is cut with url::CleanTitle (control characters out, bad UTF-8 repaired, cut on a
// character boundary): title 200 bytes, tags 120. Every item url is one url::Classify{audio=true} accepts, so nothing
// a server sends can become a URL the helper opens without passing the same check again.
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "media/url_logic.h"
#include "netfeed/decode.h"

namespace melange::media::search {
inline constexpr size_t kMaxQueryBytes = 100;
inline constexpr size_t kMaxTitleBytes = 200;
inline constexpr size_t kMaxTagBytes = 120;
inline constexpr size_t kMaxShortBytes = 60;
inline constexpr int kMaxItems = 30;
inline constexpr int kDefaultLimit = 20;
inline constexpr int kInFlightPerMod = 2;
inline constexpr uint64_t kRateWindowMs = 1000;  // one search per source per mod per second
inline constexpr int kCacheSeconds = 600;

enum class Source : uint8_t { YouTube, Radio, Archive, Jamendo };
inline const char* SourceName(Source s) {
    switch (s) {
        case Source::YouTube: return "youtube";
        case Source::Radio: return "radio";
        case Source::Archive: return "archive";
        default: return "jamendo";
    }
}
inline bool ParseSource(std::string_view n, Source* out) {
    for (const Source s : {Source::YouTube, Source::Radio, Source::Archive, Source::Jamendo})
        if (n == SourceName(s)) {
            *out = s;
            return true;
        }
    return false;
}

struct Item {
    std::string kind, url, title, artist, tags, country, codec, licence;
    int64_t durationMs = 0;
    int bitrate = 0;
    bool live = false;
};
struct Page {
    std::vector<Item> items;
    bool next = false;
};

// ---------------------------------------------------------------- arguments
struct Spec {
    Source source = Source::YouTube;
    std::string q, tag, uuid;
    int limit = kDefaultLimit, offset = 0;
};

// A radio tag: [a-z0-9 &-]{1,32} (the registry's pattern).
inline bool ValidTag(std::string_view t) {
    if (t.empty() || t.size() > 32) return false;
    for (const char c : t)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '&' || c == '-')) return false;
    return true;
}
// A station uuid: 8-4-4-4-12 lowercase hex.
inline bool ValidUuid(std::string_view u) {
    if (u.size() != 36) return false;
    for (size_t i = 0; i < u.size(); ++i) {
        const char c = u[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

// What the archive.org query may hold. The Lucene syntax characters ( ) " : * ? \ [ ] { } ^ ~ ! + / & | < > ; and a
// leading '-' go (a space replaces them), the words AND, OR, NOT and TO go (any case), whitespace collapses, and the
// result is cut to 100 bytes on a character boundary. "" when nothing is left.
inline std::string SanitizeArchiveQuery(std::string_view in) {
    const std::string clean = url::CleanTitle(in, 400);
    std::string spaced;
    spaced.reserve(clean.size());
    for (const char c : clean) {
        switch (c) {
            case '(': case ')': case '"': case ':': case '*': case '?': case '\\': case '[': case ']': case '{': case '}':
            case '^': case '~': case '!': case '+': case '/': case '&': case '|': case '<': case '>': case ';': case '\'':
                spaced.push_back(' ');
                break;
            default:
                spaced.push_back(c == '\t' || c == '\n' || c == '\r' ? ' ' : c);
        }
    }
    std::string out;
    size_t i = 0;
    while (i < spaced.size()) {
        while (i < spaced.size() && spaced[i] == ' ') ++i;
        size_t j = i;
        while (j < spaced.size() && spaced[j] != ' ') ++j;
        std::string w = spaced.substr(i, j - i);
        i = j;
        while (!w.empty() && w.front() == '-') w.erase(w.begin());
        if (w.empty()) continue;
        std::string up;
        for (const char c : w) up.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c);
        if (up == "AND" || up == "OR" || up == "NOT" || up == "TO") continue;
        if (!out.empty()) out.push_back(' ');
        out += w;
    }
    return url::CleanTitle(out, kMaxQueryBytes);
}
// The full q of the advancedsearch request: the fixed template around the sanitised words, each required ("" when empty).
inline std::string ArchiveQuery(std::string_view q) {
    const std::string s = SanitizeArchiveQuery(q);
    if (s.empty()) return {};
    // Every word is required ("grateful dead 1977" must not match every item that says 1977): the AND comes from here,
    // never from the user.
    std::string all;
    for (size_t i = 0; i < s.size();) {
        size_t j = s.find(' ', i);
        if (j == std::string::npos) j = s.size();
        if (!all.empty()) all += " AND ";
        all.append(s, i, j - i);
        i = j + 1;
    }
    return "(" + all + ") AND (mediatype:audio OR mediatype:etree) AND collection:(etree OR netlabels OR opensource_audio OR audio_music)";
}

// Checks the arguments of one search. nullptr, or "invalid". `q` is already a string of at most 100 bytes.
inline const char* CheckSpec(const Spec& s) {
    if (s.q.size() > kMaxQueryBytes) return "invalid";
    if (s.limit < 1 || s.limit > kMaxItems || s.offset < 0 || s.offset > 99999) return "invalid";
    switch (s.source) {
        case Source::YouTube:
            if (url::CleanTitle(s.q, kMaxQueryBytes).empty() || s.offset != 0 || !s.tag.empty() || !s.uuid.empty()) return "invalid";
            return nullptr;
        case Source::Radio:
            if (!s.uuid.empty()) return ValidUuid(s.uuid) && s.q.empty() && s.tag.empty() ? nullptr : "invalid";
            if (!s.tag.empty() && !ValidTag(s.tag)) return "invalid";
            if (s.tag.empty() && url::CleanTitle(s.q, kMaxQueryBytes).empty()) return "invalid";
            return nullptr;
        case Source::Archive:
        case Source::Jamendo:
            if (!s.tag.empty() || !s.uuid.empty()) return "invalid";
            if (s.source == Source::Archive ? SanitizeArchiveQuery(s.q).empty() : url::CleanTitle(s.q, kMaxQueryBytes).empty()) return "invalid";
            return nullptr;
    }
    return "invalid";
}

// ---------------------------------------------------------------- limiter
// At most 2 searches in flight per mod, and one per source per second per mod ("busy" and "rate", at the call).
class Limiter {
public:
    const char* Admit(const std::string& mod, Source s, uint64_t nowMs) {
        auto last = last_.find({mod, s});
        if (last != last_.end() && nowMs < last->second + kRateWindowMs) return "rate";
        if (inFlight_[mod] >= kInFlightPerMod) return "busy";
        last_[{mod, s}] = nowMs;
        ++inFlight_[mod];
        return nullptr;
    }
    void Done(const std::string& mod) {
        auto it = inFlight_.find(mod);
        if (it == inFlight_.end()) return;
        if (--it->second <= 0) inFlight_.erase(it);
    }
    int InFlight(const std::string& mod) const {
        auto it = inFlight_.find(mod);
        return it == inFlight_.end() ? 0 : it->second;
    }

private:
    std::map<std::pair<std::string, Source>, uint64_t> last_;
    std::map<std::string, int> inFlight_;
};

// ---------------------------------------------------------------- reading a decoded tree
namespace detail {
using netfeed::decode::Node;
using netfeed::decode::NodeType;
using netfeed::decode::Tree;

struct R {
    const Tree& t;
    bool Obj(int64_t i) const { return i >= 0 && static_cast<size_t>(i) < t.nodes.size() && t.nodes[static_cast<size_t>(i)].type == NodeType::Obj; }
    bool Arr(int64_t i) const { return i >= 0 && static_cast<size_t>(i) < t.nodes.size() && t.nodes[static_cast<size_t>(i)].type == NodeType::Arr; }
    int64_t Get(int64_t obj, std::string_view key) const { return Obj(obj) ? t.Get(static_cast<uint32_t>(obj), key) : -1; }
    uint32_t Count(int64_t arr) const { return Arr(arr) ? t.nodes[static_cast<size_t>(arr)].n : 0; }
    int64_t Item(int64_t arr, uint32_t k) const { return t.Item(t.nodes[static_cast<size_t>(arr)], k); }
    // A string member; an array's first string (archive.org's creator may be a list).
    std::string Str(int64_t i, size_t cap) const {
        if (i < 0 || static_cast<size_t>(i) >= t.nodes.size()) return {};
        const Node& n = t.nodes[static_cast<size_t>(i)];
        if (n.type == NodeType::Str) return url::CleanTitle(t.Str(n), cap);
        if (n.type == NodeType::Arr && n.n > 0) {
            const Node& f = t.nodes[t.Item(n, 0)];
            if (f.type == NodeType::Str) return url::CleanTitle(t.Str(f), cap);
        }
        return {};
    }
    // Every string of an array joined by ", " (cut to cap).
    std::string Join(int64_t i, size_t cap) const {
        std::string out;
        if (!Arr(i)) return Str(i, cap);
        const uint32_t n = std::min<uint32_t>(Count(i), 64);
        for (uint32_t k = 0; k < n && out.size() < cap; ++k) {
            const std::string s = Str(Item(i, k), 40);
            if (s.empty()) continue;
            if (!out.empty()) out += ", ";
            out += s;
        }
        return url::CleanTitle(out, cap);
    }
    // A number member: Int, Num, or a decimal string. `def` when it is none of them.
    double Num(int64_t i, double def = 0) const {
        if (i < 0 || static_cast<size_t>(i) >= t.nodes.size()) return def;
        const Node& n = t.nodes[static_cast<size_t>(i)];
        if (n.type == NodeType::Int) return static_cast<double>(n.i);
        if (n.type == NodeType::Num) return n.d;
        if (n.type == NodeType::True) return 1;
        if (n.type == NodeType::False) return 0;
        if (n.type == NodeType::Str) {
            const std::string_view s = t.Str(n);
            if (s.empty() || s.size() > 18) return def;
            double v = 0;
            bool any = false, dot = false;
            double scale = 1;
            for (const char c : s) {
                if (c == '.' && !dot) {
                    dot = true;
                } else if (c >= '0' && c <= '9') {
                    any = true;
                    if (dot) {
                        scale /= 10;
                        v += (c - '0') * scale;
                    } else {
                        v = v * 10 + (c - '0');
                    }
                } else {
                    return def;
                }
            }
            return any ? v : def;
        }
        return def;
    }
    // The root as an array (Radio Browser) or the array at root.<key>.
    int64_t RootArray(std::string_view key) const {
        const int64_t root = t.root;
        if (Arr(root)) return root;
        if (!key.empty()) {
            const int64_t m = Get(root, key);
            if (Arr(m)) return m;
        }
        return -1;
    }
};
inline bool Push(Page* p, Item it) {
    if (static_cast<int>(p->items.size()) >= kMaxItems) return false;
    for (const Item& o : p->items)
        if (o.url == it.url) return true;  // a duplicate is dropped
    p->items.push_back(std::move(it));
    return true;
}
}  // namespace detail

// ---------------------------------------------------------------- parsers (each: a page, possibly empty, never a crash)
// Radio Browser: an array of stations. A station with no valid uuid, one marked broken (lastcheckok 0) or whose stream
// URL the core would refuse (url::ValidStreamUrl) is left out, so every item can be opened.
inline Page ParseRadio(const netfeed::decode::Tree& t, int limit, bool allowHttp) {
    detail::R r{t};
    Page p;
    const int64_t arr = r.RootArray("");
    if (arr < 0) return p;
    const uint32_t n = std::min<uint32_t>(r.Count(arr), 200);
    for (uint32_t k = 0; k < n; ++k) {
        const int64_t s = r.Item(arr, k);
        if (!r.Obj(s)) continue;
        const std::string uuid = r.Str(r.Get(s, "stationuuid"), 40);
        if (!ValidUuid(uuid)) continue;
        const int64_t ok = r.Get(s, "lastcheckok");
        if (ok >= 0 && r.Num(ok, 1) == 0) continue;
        std::string stream = r.Str(r.Get(s, "url_resolved"), proto::kMaxStreamUrlBytes + 1);
        if (stream.empty()) stream = r.Str(r.Get(s, "url"), proto::kMaxStreamUrlBytes + 1);
        if (!url::ValidStreamUrl(stream, allowHttp)) continue;
        Item it;
        it.kind = "radio";
        it.url = "radio:" + uuid;
        it.title = r.Str(r.Get(s, "name"), kMaxTitleBytes);
        if (it.title.empty()) continue;
        it.tags = r.Str(r.Get(s, "tags"), kMaxTagBytes);
        it.country = r.Str(r.Get(s, "country"), kMaxShortBytes);
        it.codec = r.Str(r.Get(s, "codec"), 16);
        it.bitrate = static_cast<int>(std::clamp(r.Num(r.Get(s, "bitrate")), 0.0, 100000.0));
        it.live = true;
        url::Classified c;
        if (!url::Classify(it.url, &c, url::Options{true}) || c.kind != url::Kind::Radio) continue;
        if (!detail::Push(&p, std::move(it))) break;
    }
    p.next = static_cast<int>(p.items.size()) >= limit;
    return p;
}

// The stream URL of the first station in a byuuid answer ("" when there is none, or the station is broken).
inline std::string ParseStationStream(const netfeed::decode::Tree& t, std::string_view uuid) {
    detail::R r{t};
    const int64_t arr = r.RootArray("");
    if (arr < 0) return {};
    const uint32_t n = std::min<uint32_t>(r.Count(arr), 8);
    for (uint32_t k = 0; k < n; ++k) {
        const int64_t s = r.Item(arr, k);
        if (!r.Obj(s) || r.Str(r.Get(s, "stationuuid"), 40) != uuid) continue;
        const int64_t ok = r.Get(s, "lastcheckok");
        if (ok >= 0 && r.Num(ok, 1) == 0) return {};
        std::string stream = r.Str(r.Get(s, "url_resolved"), proto::kMaxStreamUrlBytes + 1);
        if (stream.empty()) stream = r.Str(r.Get(s, "url"), proto::kMaxStreamUrlBytes + 1);
        return stream;
    }
    return {};
}

// archive.org advancedsearch: {response: {numFound, start, docs: [{identifier, title, creator, ...}]}}.
inline Page ParseArchive(const netfeed::decode::Tree& t, int limit, int offset) {
    detail::R r{t};
    Page p;
    const int64_t resp = r.Get(t.root, "response");
    if (!r.Obj(resp)) return p;
    const int64_t docs = r.Get(resp, "docs");
    if (!r.Arr(docs)) return p;
    const uint32_t n = std::min<uint32_t>(r.Count(docs), 200);
    for (uint32_t k = 0; k < n; ++k) {
        const int64_t d = r.Item(docs, k);
        if (!r.Obj(d)) continue;
        const std::string id = r.Str(r.Get(d, "identifier"), 120);
        if (id.empty()) continue;
        Item it;
        it.kind = "archive";
        it.url = "https://archive.org/details/" + id;
        url::Classified c;
        if (!url::Classify(it.url, &c, url::Options{true}) || c.kind != url::Kind::Archive) continue;
        it.url = c.url;
        it.title = r.Str(r.Get(d, "title"), kMaxTitleBytes);
        if (it.title.empty()) it.title = id;
        it.artist = r.Str(r.Get(d, "creator"), kMaxTitleBytes);
        it.tags = r.Join(r.Get(d, "collection"), kMaxTagBytes);
        it.licence = r.Str(r.Get(d, "licenseurl"), 200);
        if (!detail::Push(&p, std::move(it))) break;
    }
    const double found = r.Num(r.Get(resp, "numFound"), 0);
    p.next = static_cast<double>(offset) + static_cast<double>(limit) < found;
    return p;
}

// Jamendo /v3.0/tracks: {headers: {status, code}, results: [{id, name, duration, artist_name, license_ccurl, ...}]}.
inline Page ParseJamendo(const netfeed::decode::Tree& t, int limit) {
    detail::R r{t};
    Page p;
    const int64_t hd = r.Get(t.root, "headers");
    const int64_t status = r.Get(hd, "status");
    if (status >= 0 && r.Str(status, 20) != "success") return p;
    const int64_t res = r.Get(t.root, "results");
    if (!r.Arr(res)) return p;
    const uint32_t n = std::min<uint32_t>(r.Count(res), 200);
    for (uint32_t k = 0; k < n; ++k) {
        const int64_t d = r.Item(res, k);
        if (!r.Obj(d)) continue;
        const double id = r.Num(r.Get(d, "id"), -1);
        if (id < 1 || id > 999999999999.0) continue;
        Item it;
        it.kind = "jamendo";
        it.url = "https://www.jamendo.com/track/" + std::to_string(static_cast<long long>(id));
        url::Classified c;
        if (!url::Classify(it.url, &c, url::Options{true}) || c.kind != url::Kind::Jamendo) continue;
        it.url = c.url;
        it.title = r.Str(r.Get(d, "name"), kMaxTitleBytes);
        if (it.title.empty()) continue;
        it.artist = r.Str(r.Get(d, "artist_name"), kMaxTitleBytes);
        it.durationMs = static_cast<int64_t>(std::clamp(r.Num(r.Get(d, "duration")), 0.0, 86400.0) * 1000.0);
        it.licence = r.Str(r.Get(d, "license_ccurl"), 200);
        const int64_t tags = r.Get(r.Get(r.Get(d, "musicinfo"), "tags"), "genres");
        it.tags = r.Join(tags, kMaxTagBytes);
        if (!detail::Push(&p, std::move(it))) break;
    }
    p.next = static_cast<int>(p.items.size()) >= limit;
    return p;
}

// One row of the helper's YouTube search (media.cpp's resolved event): url, title, artist, duration in seconds, live.
struct YtRow {
    std::string url, title, artist;
    double durationSec = 0;
    bool live = false;
};
inline Page FromYoutube(const std::vector<YtRow>& rows) {
    Page p;
    for (const YtRow& y : rows) {
        url::Classified c;
        if (!url::Classify(y.url, &c, url::Options{true}) || c.kind != url::Kind::YouTube || c.yt.id.empty() || c.audio.list) continue;
        Item it;
        it.kind = "youtube";
        it.url = url::CanonicalVideoUrl(c.yt.id);
        it.title = url::CleanTitle(y.title, kMaxTitleBytes);
        if (it.title.empty()) it.title = c.yt.id;
        it.artist = url::CleanTitle(y.artist, kMaxTitleBytes);
        it.durationMs = static_cast<int64_t>(std::clamp(y.durationSec, 0.0, 86400.0 * 7) * 1000.0);
        it.live = y.live || c.yt.live;
        if (!detail::Push(&p, std::move(it))) break;
    }
    return p;
}

// The request error of a netfeed outcome as wum.media.search names it.
inline const char* MapNetError(std::string_view e) {
    if (e == "timeout") return "timeout";
    if (e == "rate" || e == "blocked") return "rate";
    return "network";  // network, status, size, decode
}
// The immediate refusal of FetchInternal as wum.media.search names it.
inline const char* MapNetRefusal(std::string_view e) {
    if (e == "busy") return "busy";
    if (e == "needs-key") return "no-key";
    if (e == "disabled") return "disabled";
    if (e == "path" || e == "query" || e == "decode" || e == "host" || e == "unknown") return "invalid";
    return "unavailable";
}
}  // namespace melange::media::search
