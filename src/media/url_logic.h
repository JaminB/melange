#pragma once
// wum.media.classify and the URL rules every media path applies: which links are accepted, their canonical form, and
// magnet canonicalisation (Critique S5). Pure and header-only; compiled into the x86 core and the x64 helper, which
// both re-classify every URL they are given, so a raw string from Lua or a peer never reaches yt-dlp, mpv or
// libtorrent. The protocol 1 rules are frozen since Melange 0.12.0. Melange 0.18.0 (protocol 2) adds the audio kinds,
// which only Classify(text, out, {audio = true}) returns, so a caller without the option sees 0.17 exactly.
//
// Accepted (always):
//   https://(www.|m.|music.)youtube.com/watch?v=<id>[&list=<list>]   https://(...)youtube.com/playlist?list=<list>
//   https://(...)youtube.com/shorts/<id>   https://(...)youtube.com/live/<id>   https://youtu.be/<id>[?list=<list>]
//   magnet:?xt=urn:btih:<40 hex | 32 base32>  or  magnet:?xt=urn:btmh:1220<64 hex>
// Accepted with Options::audio (protocol 2; each kind is a row of kAudioKinds):
//   https://(www.|m.)soundcloud.com/<user>/<track>   https://(...)soundcloud.com/<user>/sets/<set>
//   https://<artist>.bandcamp.com/track/<slug>   https://<artist>.bandcamp.com/album/<slug>
//   https://(www.)archive.org/details/<identifier>[/<file .mp3 .ogg .flac .m4a .opus>]
//   https://(www.)jamendo.com/track/<n>[/<slug>]   https://(www.)jamendo.com/album/<n>[/<slug>]
//   radio:<station uuid>   (built by Holo from a search result; the core resolves the stream, never a peer)
// For the https audio kinds the query and the fragment are dropped. Refused: every other scheme (http:, file:, ...),
// host, port, user info and path. ValidStreamUrl is the separate rule for a radio station's resolved stream URL.
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "media/media_proto.h"

namespace melange::media::url {
enum class Kind : uint8_t { None, YouTube, Magnet, SoundCloud, Bandcamp, Archive, Jamendo, Radio };

struct YouTube {
    std::string id;        // 11 chars, or empty for a playlist link
    std::string playlist;  // list id, or empty
    bool shorts = false, live = false;
};

struct Magnet {
    std::string infohash;  // lowercase hex: 40 chars (v1, btih) or 64 (v2, btmh sha2-256)
    std::string name;      // dn, at most kMaxNameBytes, control characters removed
    std::vector<std::string> trackers;  // udp/http/https only, at most kMaxTrackers
    bool v2() const { return infohash.size() == 64; }
};

// The audio kinds (protocol 2).
struct Audio {
    bool list = false;  // a SoundCloud set, a Bandcamp or Jamendo album, an archive.org item without a file
    std::string uuid;   // radio: the station UUID, lowercase
};

struct Classified {
    Kind kind = Kind::None;
    std::string url;  // canonical: the only form stored, sent or given to the helper
    YouTube yt;
    Magnet bt;
    Audio audio;
};

struct Options {
    bool audio = false;  // also accept the audio kinds (wum.media.classify(text, {audio = true}))
};

// Why Classify refused a link, as the Lua reason string.
enum class Refusal : uint8_t { Unsupported, ShortLink };
inline const char* RefusalName(Refusal r) { return r == Refusal::ShortLink ? "short-link" : "unsupported-url"; }

// ---------------------------------------------------------------- character rules
inline bool IdChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
inline bool ValidVideoId(std::string_view s) {  // ^[A-Za-z0-9_-]{11}$
    if (s.size() != 11) return false;
    for (char c : s)
        if (!IdChar(c)) return false;
    return true;
}
inline bool ValidPlaylistId(std::string_view s) {  // ^[A-Za-z0-9_-]{10,64}$
    if (s.size() < 10 || s.size() > 64) return false;
    for (char c : s)
        if (!IdChar(c)) return false;
    return true;
}
inline bool IsHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
inline char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
inline bool IEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (Lower(a[i]) != Lower(b[i])) return false;
    return true;
}
inline bool IStarts(std::string_view s, std::string_view pre) { return s.size() >= pre.size() && IEquals(s.substr(0, pre.size()), pre); }

// A lowercase 40- or 64-char hex infohash (the form bt.* messages carry).
inline bool ValidInfohash(std::string_view s) {
    if (s.size() != 40 && s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// Audio and subtitle language codes: ^[a-z]{2,3}(-[A-Za-z0-9]{2,8})?$ (checked in core and in the helper; anything
// else is dropped, never passed on to yt-dlp or mpv).
inline bool ValidLang(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && s[i] >= 'a' && s[i] <= 'z') ++i;
    if (i < 2 || i > 3) return false;
    if (i == s.size()) return true;
    if (s[i] != '-') return false;
    const size_t tail = s.size() - i - 1;
    if (tail < 2 || tail > 8) return false;
    for (size_t j = i + 1; j < s.size(); ++j) {
        const char c = s[j];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

inline std::string_view Trim(std::string_view s) {
    auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; };
    while (!s.empty() && ws(s.front())) s.remove_prefix(1);
    while (!s.empty() && ws(s.back())) s.remove_suffix(1);
    return s;
}

// Percent-decoding of one query value; false on a broken escape. plusIsSpace for dn (form encoding).
inline bool PercentDecode(std::string_view in, std::string* out, bool plusIsSpace) {
    out->clear();
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        if (c == '%') {
            if (i + 2 >= in.size() || !IsHex(in[i + 1]) || !IsHex(in[i + 2])) return false;  // "%4" at the end too
            auto nib = [](char h) { return h <= '9' ? h - '0' : Lower(h) - 'a' + 10; };
            out->push_back(static_cast<char>(nib(in[i + 1]) * 16 + nib(in[i + 2])));
            i += 2;
        } else if (c == '+' && plusIsSpace) {
            out->push_back(' ');
        } else {
            out->push_back(c);
        }
    }
    return true;
}

// RFC 3986 unreserved characters stay, everything else becomes %XX (uppercase).
inline std::string PercentEncode(std::string_view in) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        }
    }
    return out;
}

// Splits "a=1&b=2" into pairs (raw, still encoded). Empty segments are skipped.
inline std::vector<std::pair<std::string_view, std::string_view>> SplitQuery(std::string_view q) {
    std::vector<std::pair<std::string_view, std::string_view>> out;
    while (!q.empty()) {
        const size_t amp = q.find('&');
        const std::string_view part = q.substr(0, amp);
        q = amp == std::string_view::npos ? std::string_view{} : q.substr(amp + 1);
        if (part.empty()) continue;
        const size_t eq = part.find('=');
        if (eq == std::string_view::npos) out.emplace_back(part, std::string_view{});
        else out.emplace_back(part.substr(0, eq), part.substr(eq + 1));
        if (out.size() > 64) break;  // a link with more parameters than this is not one we accept anyway
    }
    return out;
}

// ---------------------------------------------------------------- torrent file types (Critique S3)
inline std::string_view Extension(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    return dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
}
// Files the picker may offer and the helper may open: mkv, mp4, m4v, webm, avi, mov, ts, ogv.
inline bool IsVideoFile(std::string_view path) {
    const std::string_view e = Extension(path);
    for (const char* x : {"mkv", "mp4", "m4v", "webm", "avi", "mov", "ts", "ogv"})
        if (IEquals(e, x)) return true;
    return false;
}
// Playlist-like files that could make mpv open other files or URLs: never opened, never listed as video.
inline bool IsRefusedFile(std::string_view path) {
    const std::string_view e = Extension(path);
    for (const char* x : {"m3u", "m3u8", "pls", "edl", "cue", "url", "txt", "xspf", "asx", "wpl"})
        if (IEquals(e, x)) return true;
    return false;
}

// ---------------------------------------------------------------- canonical forms
inline std::string CanonicalVideoUrl(std::string_view id) { return "https://www.youtube.com/watch?v=" + std::string(id); }
inline std::string CanonicalPlaylistUrl(std::string_view list) {
    return "https://www.youtube.com/playlist?list=" + std::string(list);
}

// Drops trackers from the end, then shortens dn, until the result fits kMaxMagnetBytes (it always fits without
// both, since an infohash link is under 100 bytes).
inline std::string CanonicalMagnet(Magnet* m) {
    auto build = [&] {
        std::string s = m->v2() ? "magnet:?xt=urn:btmh:1220" + m->infohash : "magnet:?xt=urn:btih:" + m->infohash;
        if (!m->name.empty()) s += "&dn=" + PercentEncode(m->name);
        for (const std::string& t : m->trackers) s += "&tr=" + PercentEncode(t);
        return s;
    };
    std::string s = build();
    while (s.size() > proto::kMaxMagnetBytes && !m->trackers.empty()) {
        m->trackers.pop_back();
        s = build();
    }
    while (s.size() > proto::kMaxMagnetBytes && !m->name.empty()) {
        size_t n = m->name.size() > 16 ? m->name.size() - 16 : 0;
        while (n > 0 && (static_cast<unsigned char>(m->name[n]) & 0xC0) == 0x80) --n;  // whole UTF-8 sequences only
        m->name.resize(n);
        s = build();
    }
    return s;
}

// ---------------------------------------------------------------- parts
// Cuts a name to at most `cap` bytes on a UTF-8 boundary and removes control characters.
inline std::string CleanName(std::string_view in, size_t cap) {
    std::string out;
    for (unsigned char c : in)
        if (c >= 0x20 && c != 0x7F) out.push_back(static_cast<char>(c));
    if (out.size() > cap) {
        size_t n = cap;
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) --n;
        out.resize(n);
    }
    return out;
}

inline bool Base32ToHex(std::string_view b32, std::string* hex) {  // 32 chars -> 20 bytes -> 40 hex
    if (b32.size() != 32) return false;
    uint8_t bytes[20] = {};
    uint64_t acc = 0;
    int bits = 0;
    size_t n = 0;
    for (char ch : b32) {
        const char c = Lower(ch);
        int v;
        if (c >= 'a' && c <= 'z') v = c - 'a';
        else if (c >= '2' && c <= '7') v = c - '2' + 26;
        else return false;
        acc = (acc << 5) | static_cast<uint64_t>(v);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            bytes[n++] = static_cast<uint8_t>(acc >> bits);
        }
    }
    static const char kHex[] = "0123456789abcdef";
    hex->clear();
    for (uint8_t b : bytes) {
        hex->push_back(kHex[b >> 4]);
        hex->push_back(kHex[b & 15]);
    }
    return n == 20;
}

inline bool ValidTracker(std::string_view t) {
    if (t.empty() || t.size() > proto::kMaxTrackerBytes) return false;
    if (!IStarts(t, "udp://") && !IStarts(t, "http://") && !IStarts(t, "https://")) return false;
    for (unsigned char c : t)
        if (c <= 0x20 || c == 0x7F || c == '"' || c == '\\' || c == '<' || c == '>') return false;
    return true;
}

inline bool ParseMagnet(std::string_view text, Magnet* out) {
    if (!IStarts(text, "magnet:?")) return false;
    Magnet m;
    std::string v;
    for (const auto& [k, raw] : SplitQuery(text.substr(8))) {
        const bool xt = IEquals(k, "xt") || (k.size() > 3 && IStarts(k, "xt."));
        if (xt) {
            if (!PercentDecode(raw, &v, false)) continue;
            if (IStarts(v, "urn:btih:") && (m.infohash.empty() || m.v2())) {
                const std::string_view h = std::string_view(v).substr(9);
                std::string hex;
                if (h.size() == 40) {
                    bool ok = true;
                    for (char c : h) ok = ok && IsHex(c);
                    if (!ok) continue;
                    for (char c : h) hex.push_back(Lower(c));
                } else if (!Base32ToHex(h, &hex)) {
                    continue;
                }
                m.infohash = hex;  // v1 wins over v2 for a hybrid link: every client can join the v1 swarm
            } else if (IStarts(v, "urn:btmh:") && m.infohash.empty()) {
                const std::string_view h = std::string_view(v).substr(9);
                if (h.size() != 68 || !IStarts(h, "1220")) continue;
                std::string hex;
                bool ok = true;
                for (char c : h.substr(4)) {
                    ok = ok && IsHex(c);
                    hex.push_back(Lower(c));
                }
                if (ok) m.infohash = hex;
            }
        } else if (IEquals(k, "dn")) {
            if (m.name.empty() && PercentDecode(raw, &v, true)) m.name = CleanName(v, proto::kMaxNameBytes);
        } else if (IEquals(k, "tr")) {
            if (m.trackers.size() >= proto::kMaxTrackers || !PercentDecode(raw, &v, false) || !ValidTracker(v)) continue;
            bool dup = false;
            for (const std::string& t : m.trackers) dup = dup || t == v;
            if (!dup) m.trackers.push_back(v);
        }
        // Everything else is dropped: ws, as, xs (HTTP fetches), x.pe (direct peers), so, kt, mt, ...
    }
    if (m.infohash.empty()) return false;
    *out = std::move(m);
    return true;
}

inline bool ParseYouTube(std::string_view text, YouTube* out) {
    if (!IStarts(text, "https://")) return false;
    std::string_view rest = text.substr(8);
    if (const size_t hash = rest.find('#'); hash != std::string_view::npos) rest = rest.substr(0, hash);
    const size_t slash = rest.find_first_of("/?");
    const std::string_view host = rest.substr(0, slash);
    std::string_view pathq = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash);
    const bool shortHost = IEquals(host, "youtu.be");
    if (!shortHost && !IEquals(host, "youtube.com") && !IEquals(host, "www.youtube.com") && !IEquals(host, "m.youtube.com") &&
        !IEquals(host, "music.youtube.com"))
        return false;  // also refuses user info ("a@youtube.com") and ports ("youtube.com:443")
    const size_t q = pathq.find('?');
    const std::string_view path = pathq.substr(0, q);
    const std::string_view query = q == std::string_view::npos ? std::string_view{} : pathq.substr(q + 1);
    std::string v, list, dec;
    for (const auto& [k, raw] : SplitQuery(query)) {
        if (k == "v" && v.empty() && PercentDecode(raw, &dec, false)) v = dec;
        if (k == "list" && list.empty() && PercentDecode(raw, &dec, false)) list = dec;
    }
    YouTube y;
    auto seg = [&](std::string_view pre) -> std::string_view {
        std::string_view s = path.substr(pre.size());
        if (!s.empty() && s.back() == '/') s.remove_suffix(1);
        return s;
    };
    if (shortHost) {
        if (path.size() < 2) return false;
        y.id = std::string(seg("/"));
    } else if (path == "/watch" || path == "/watch/") {
        y.id = v;
        if (v.empty() && !ValidPlaylistId(list)) return false;
    } else if (path == "/playlist" || path == "/playlist/") {
        if (!ValidPlaylistId(list)) return false;
    } else if (IStarts(path, "/shorts/")) {
        y.id = std::string(seg("/shorts/"));
        y.shorts = true;
    } else if (IStarts(path, "/live/")) {
        y.id = std::string(seg("/live/"));
        y.live = true;
    } else {
        return false;
    }
    if (!y.id.empty() && !ValidVideoId(y.id)) return false;
    if (path.rfind("/playlist", 0) == 0) y.id.clear();
    if (ValidPlaylistId(list)) y.playlist = list;  // an invalid list next to a valid video is ignored
    if (y.id.empty() && y.playlist.empty()) return false;
    *out = std::move(y);
    return true;
}

// ---------------------------------------------------------------- audio kinds (protocol 2)
// The https link of an audio kind split into its parts: lowercase host, path segments (no empty segment, one trailing
// slash allowed), with the query and fragment dropped. false for anything but a plain https link of printable ASCII:
// user info, ports, backslashes and spaces never reach the per-kind rules.
struct HttpsLink {
    std::string host;
    std::vector<std::string_view> segs;
};
inline bool UrlByteOk(unsigned char c) {
    return c > 0x20 && c < 0x7F && c != '\\' && c != '"' && c != '<' && c != '>' && c != '`' && c != '{' && c != '}' &&
           c != '|' && c != '^';
}
inline bool SplitHttps(std::string_view text, HttpsLink* out) {
    if (!IStarts(text, "https://")) return false;
    for (unsigned char c : text)
        if (!UrlByteOk(c)) return false;
    std::string_view rest = text.substr(8);
    rest = rest.substr(0, rest.find_first_of("?#"));
    const size_t slash = rest.find('/');
    const std::string_view host = rest.substr(0, slash);
    if (host.empty() || host.size() > 253) return false;
    out->host.clear();
    for (char c : host) {
        const char l = Lower(c);
        if (!((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9') || l == '.' || l == '-')) return false;  // '@', ':', '%'
        out->host.push_back(l);
    }
    std::string_view path = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash);
    if (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
    out->segs.clear();
    if (path.empty() || path == "/") return true;
    path.remove_prefix(1);
    while (true) {
        const size_t s = path.find('/');
        const std::string_view seg = path.substr(0, s);
        if (seg.empty() || out->segs.size() >= 8) return false;
        out->segs.push_back(seg);
        if (s == std::string_view::npos) break;
        path = path.substr(s + 1);
    }
    return true;
}

// ^[a-z0-9_-]{1,max}$ after lowercasing (underscore only when allowed).
inline bool Slug(std::string_view s, size_t max, bool underscore, std::string* out) {
    if (s.empty() || s.size() > max) return false;
    out->clear();
    for (char ch : s) {
        const char c = Lower(ch);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || (underscore && c == '_'))) return false;
        out->push_back(c);
    }
    return true;
}
inline bool OneOf(std::string_view s, std::initializer_list<const char*> set) {
    for (const char* x : set)
        if (IEquals(s, x)) return true;
    return false;
}
// Well-formed UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF.
inline bool ValidUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t n;
        uint32_t cp;
        if (c < 0x80) n = 0, cp = c;
        else if ((c & 0xE0) == 0xC0) n = 1, cp = c & 0x1Fu;
        else if ((c & 0xF0) == 0xE0) n = 2, cp = c & 0x0Fu;
        else if ((c & 0xF8) == 0xF0) n = 3, cp = c & 0x07u;
        else return false;
        if (i + n >= s.size()) return false;  // a truncated sequence
        for (size_t k = 1; k <= n; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + k]);
            if ((d & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3Fu);
        }
        if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += n + 1;
    }
    return true;
}

// A parser answers No (not this kind: the next row is tried), Yes (out->url and out->audio filled) or ShortLink.
enum class Match : uint8_t { No, Yes, ShortLink };

// https://(www.|m.)soundcloud.com/<user>/<track> | /<user>/sets/<set>; on.soundcloud.com short links are refused with
// their own reason (the UI asks for the full link). A user's own pages (likes, reposts, ...), the site's own pages and
// secret links (a third segment) are not public tracks and are refused.
inline Match ParseSoundCloud(std::string_view text, Classified* out) {
    HttpsLink l;
    if (!SplitHttps(text, &l)) return Match::No;
    if (l.host == "on.soundcloud.com") return Match::ShortLink;
    if (l.host != "soundcloud.com" && l.host != "www.soundcloud.com" && l.host != "m.soundcloud.com") return Match::No;
    std::string user, a;
    if (l.segs.size() < 2 || l.segs.size() > 3 || !Slug(l.segs[0], 100, true, &user)) return Match::No;
    if (OneOf(user, {"discover", "search", "stream", "you", "upload", "charts", "stations", "pages", "settings", "messages",
                     "notifications", "terms-of-use", "mobile", "people", "jobs", "imprint", "tags", "signin", "feed", "home"}))
        return Match::No;
    if (l.segs.size() == 2) {
        if (!Slug(l.segs[1], 100, true, &a)) return Match::No;
        if (OneOf(a, {"sets", "likes", "tracks", "albums", "reposts", "followers", "following", "popular-tracks", "playlists",
                      "comments", "spotlight", "toptracks", "recommended"}))
            return Match::No;
        out->url = "https://soundcloud.com/" + user + "/" + a;
        out->audio.list = false;
        return Match::Yes;
    }
    if (!IEquals(l.segs[1], "sets") || !Slug(l.segs[2], 100, true, &a)) return Match::No;
    out->url = "https://soundcloud.com/" + user + "/sets/" + a;
    out->audio.list = true;
    return Match::Yes;
}

// https://<artist>.bandcamp.com/track/<slug> | /album/<slug>. Custom domains are refused: the host is the proof.
inline Match ParseBandcamp(std::string_view text, Classified* out) {
    HttpsLink l;
    if (!SplitHttps(text, &l)) return Match::No;
    constexpr std::string_view kSuffix = ".bandcamp.com";
    if (l.host.size() <= kSuffix.size() || std::string_view(l.host).substr(l.host.size() - kSuffix.size()) != kSuffix)
        return Match::No;
    const std::string artist = l.host.substr(0, l.host.size() - kSuffix.size());
    std::string tmp, slug;
    if (!Slug(artist, 63, false, &tmp) || artist.front() == '-' || artist.back() == '-') return Match::No;  // one DNS label
    if (OneOf(artist, {"www", "m", "daily", "blog", "get", "api", "s4", "f4"})) return Match::No;
    if (l.segs.size() != 2 || !Slug(l.segs[1], 200, false, &slug)) return Match::No;
    const bool album = IEquals(l.segs[0], "album");
    if (!album && !IEquals(l.segs[0], "track")) return Match::No;
    out->url = "https://" + artist + ".bandcamp.com/" + (album ? "album/" : "track/") + slug;
    out->audio.list = album;
    return Match::Yes;
}

// https://(www.)archive.org/details/<identifier>[/<file>]. The identifier keeps its case (archive.org's ids are case
// sensitive); the file is one path segment, at most 255 bytes once decoded, an audio extension, and re-encoded.
inline bool ValidArchiveId(std::string_view s) {  // ^[A-Za-z0-9._-]{1,100}$, not starting with '.'
    if (s.empty() || s.size() > 100 || s.front() == '.') return false;
    for (char c : s)
        if (!(IdChar(c) || c == '.')) return false;
    return true;
}
inline bool IsAudioFile(std::string_view name) {
    const std::string_view e = Extension(name);
    for (const char* x : {"mp3", "ogg", "flac", "m4a", "opus"})
        if (IEquals(e, x)) return true;
    return false;
}
inline Match ParseArchive(std::string_view text, Classified* out) {
    HttpsLink l;
    if (!SplitHttps(text, &l)) return Match::No;
    if (l.host != "archive.org" && l.host != "www.archive.org") return Match::No;
    if (l.segs.size() < 2 || l.segs.size() > 3 || !IEquals(l.segs[0], "details") || !ValidArchiveId(l.segs[1])) return Match::No;
    std::string url = "https://archive.org/details/" + std::string(l.segs[1]);
    if (l.segs.size() == 3) {
        std::string file;
        if (l.segs[2].size() > 3 * 255 || !PercentDecode(l.segs[2], &file, false)) return Match::No;
        if (file.empty() || file.size() > 255 || file.front() == '.' || !ValidUtf8(file) || !IsAudioFile(file)) return Match::No;
        for (unsigned char c : file)
            if (c < 0x20 || c == 0x7F || c == '/' || c == '\\') return Match::No;
        url += "/" + PercentEncode(file);
    }
    out->url = std::move(url);
    out->audio.list = l.segs.size() == 2;
    return Match::Yes;
}

// https://(www.)jamendo.com/track/<n>[/<slug>] | /album/<n>[/<slug>]; the slug is dropped.
inline Match ParseJamendo(std::string_view text, Classified* out) {
    HttpsLink l;
    if (!SplitHttps(text, &l)) return Match::No;
    if (l.host != "jamendo.com" && l.host != "www.jamendo.com") return Match::No;
    if (l.segs.size() < 2 || l.segs.size() > 3) return Match::No;
    const bool album = IEquals(l.segs[0], "album");
    if (!album && !IEquals(l.segs[0], "track")) return Match::No;
    const std::string_view n = l.segs[1];
    if (n.empty() || n.size() > 12 || n.front() == '0') return Match::No;
    for (char c : n)
        if (c < '0' || c > '9') return Match::No;
    if (l.segs.size() == 3) {
        const std::string_view slug = l.segs[2];
        if (slug.size() > 200) return Match::No;
        for (char c : slug)
            if (!(IdChar(c) || c == '.' || c == '~' || c == '%')) return Match::No;
    }
    out->url = "https://www.jamendo.com/" + std::string(album ? "album/" : "track/") + std::string(n);
    out->audio.list = album;
    return Match::Yes;
}

// radio:<uuid>, the UUID ^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$ (lowercase only: Holo builds it
// from a search result, never from typed text). The core resolves the stream from the UUID; a peer never sends a URL.
inline bool ValidStationUuid(std::string_view s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}
inline Match ParseRadio(std::string_view text, Classified* out) {
    if (text.substr(0, 6) != "radio:" || !ValidStationUuid(text.substr(6))) return Match::No;
    out->audio.uuid = std::string(text.substr(6));
    out->url = "radio:" + out->audio.uuid;
    return Match::Yes;
}

// The audio kinds that ship (owner decision OD-3). Removing a row turns that source off everywhere: the core and the
// helper both classify with this table, and the shared tests expect a refusal for a kind without a row.
struct AudioKind {
    Kind kind;
    const char* name;
    Match (*parse)(std::string_view text, Classified* out);
};
inline constexpr AudioKind kAudioKinds[] = {
    {Kind::SoundCloud, "soundcloud", ParseSoundCloud},  // OD-3 (a): links only, no search
    {Kind::Bandcamp, "bandcamp", ParseBandcamp},        // OD-3 (a): links only, no search
    {Kind::Archive, "archive", ParseArchive},
    {Kind::Jamendo, "jamendo", ParseJamendo},
    {Kind::Radio, "radio", ParseRadio},
};
inline bool KindEnabled(Kind k) {
    if (k == Kind::YouTube || k == Kind::Magnet) return true;
    for (const AudioKind& a : kAudioKinds)
        if (a.kind == k) return true;
    return false;
}
// The Lua and wire name of a kind ("" for None).
inline const char* KindName(Kind k) {
    switch (k) {
        case Kind::YouTube: return "youtube";
        case Kind::Magnet: return "magnet";
        case Kind::SoundCloud: return "soundcloud";
        case Kind::Bandcamp: return "bandcamp";
        case Kind::Archive: return "archive";
        case Kind::Jamendo: return "jamendo";
        case Kind::Radio: return "radio";
        default: return "";
    }
}

// ---------------------------------------------------------------- archive.org files (protocol 2)
// An archive.org file plays straight from archive.org's download path (no yt-dlp): the canonical
// https://archive.org/details/<id>/<file> becomes https://archive.org/download/<id>/<file>, rebuilt from the parsed
// parts. "" for anything that is not a canonical archive file link.
inline std::string ArchiveDownloadUrl(std::string_view canonical) {
    Classified c;
    if (ParseArchive(canonical, &c) != Match::Yes || c.audio.list) return {};
    constexpr std::string_view kDetails = "https://archive.org/details/";
    return "https://archive.org/download/" + c.url.substr(kDetails.size());
}
// The other way round, for yt-dlp's archive.org entries (their url is the download path): the canonical file link, or
// false (a file in a subfolder, a non-audio file, another host).
inline bool ArchiveFromDownload(std::string_view u, Classified* out) {
    std::string_view rest;
    for (const char* pre : {"https://archive.org/download/", "https://www.archive.org/download/"})
        if (IStarts(u, pre)) rest = u.substr(std::string_view(pre).size());
    if (rest.empty()) return false;
    Classified c;
    if (ParseArchive("https://archive.org/details/" + std::string(rest), &c) != Match::Yes || c.audio.list) return false;
    c.kind = Kind::Archive;
    *out = std::move(c);
    return true;
}

// A display line from a source we do not control (a radio station's ICY title, yt-dlp metadata): control characters
// removed, bytes that are not UTF-8 read as Latin-1 (what most Shoutcast servers send), spaces trimmed, then cut to
// `cap` bytes on a UTF-8 boundary.
inline std::string CleanTitle(std::string_view in, size_t cap) {
    std::string out;
    out.reserve(in.size() < cap ? in.size() : cap);
    for (size_t i = 0; i < in.size() && out.size() <= cap + 4;) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (n > 1 && (i + n > in.size() || !ValidUtf8(in.substr(i, n)))) n = 0;
        if (n == 0) {  // not UTF-8 here: the byte as Latin-1 (C1 controls dropped)
            if (c >= 0xA0) {
                out.push_back(static_cast<char>(0xC0 | (c >> 6)));
                out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
            }
            ++i;
            continue;
        }
        if (n == 1) {
            if (c >= 0x20 && c != 0x7F) out.push_back(static_cast<char>(c));
            else if (c == '\t') out.push_back(' ');
        } else if (!(n == 2 && c == 0xC2 && static_cast<unsigned char>(in[i + 1]) < 0xA0)) {  // U+0080..U+009F
            out.append(in.data() + i, n);
        }
        i += n;
    }
    size_t a = 0, b = out.size();
    while (a < b && out[a] == ' ') ++a;
    while (b > a && out[b - 1] == ' ') --b;
    out = out.substr(a, b - a);
    if (out.size() > cap) {
        size_t n = cap;
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) --n;
        out.resize(n);
        while (!out.empty() && out.back() == ' ') out.pop_back();
    }
    return out;
}

// ---------------------------------------------------------------- stream URLs (protocol 2, radio)
// The resolved stream URL of a radio station, checked by the core before it sends it and again by the helper before
// mpv opens it: http(s) only (http only with allowHttp, [Media] AllowHttpRadio), at most kMaxStreamUrlBytes, printable
// ASCII, no user info, and a public host: a DNS name with a dot, or a public dotted-quad IPv4 literal. IPv6 literals,
// other IPv4 spellings ("127.1", "0x7f.0.0.1", "2130706433", "010.0.0.1"), localhost and the local-only suffixes are
// refused. A port is allowed (many Icecast servers use 8000). The canonical form lowercases the scheme and the host
// and drops the fragment. DNS rebinding to a LAN address is out of scope here (the helper runs at Low integrity and
// only plays what it gets).
inline bool ParseIPv4(std::string_view host, uint8_t ip[4]) {
    size_t i = 0;
    for (int part = 0; part < 4; ++part) {
        size_t j = i;
        uint32_t v = 0;
        while (j < host.size() && j - i < 4 && host[j] >= '0' && host[j] <= '9') v = v * 10 + static_cast<uint32_t>(host[j++] - '0');
        const size_t len = j - i;
        if (len == 0 || len > 3 || v > 255 || (len > 1 && host[i] == '0')) return false;  // no leading zeros (octal)
        ip[part] = static_cast<uint8_t>(v);
        if (part < 3) {
            if (j >= host.size() || host[j] != '.') return false;
            i = j + 1;
        } else if (j != host.size()) {
            return false;
        }
    }
    return true;
}
inline bool PublicIPv4(const uint8_t ip[4]) {
    const uint8_t a = ip[0], b = ip[1], c = ip[2];
    if (a == 0 || a == 10 || a == 127 || a >= 224) return false;  // this network, private, loopback, multicast, reserved
    if (a == 100 && (b & 0xC0) == 64) return false;               // 100.64.0.0/10 CGNAT
    if (a == 169 && b == 254) return false;                       // link-local
    if (a == 172 && (b & 0xF0) == 16) return false;               // 172.16.0.0/12
    if (a == 192 && b == 168) return false;                       // 192.168.0.0/16
    if (a == 192 && b == 0 && (c == 0 || c == 2)) return false;   // IETF protocol assignments, TEST-NET-1
    if (a == 198 && (b == 18 || b == 19)) return false;           // benchmarking
    if (a == 198 && b == 51 && c == 100) return false;            // TEST-NET-2
    if (a == 203 && b == 0 && c == 113) return false;             // TEST-NET-3
    return true;
}
inline bool EndsWith(std::string_view s, std::string_view suf) {
    return s.size() >= suf.size() && s.substr(s.size() - suf.size()) == suf;
}
// host: already lowercase.
inline bool PublicHost(std::string_view host) {
    if (host.empty() || host.size() > 253 || host.front() == '.' || host.back() == '.' || host.find("..") != std::string_view::npos)
        return false;
    const size_t lastDot = host.rfind('.');
    if (lastDot == std::string_view::npos) return false;  // "localhost", "intranet", "2130706433"
    for (char c : host)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) return false;
    const std::string_view tld = host.substr(lastDot + 1);
    bool numeric = true;
    for (char c : tld) numeric = numeric && c >= '0' && c <= '9';
    if (numeric || IStarts(tld, "0x")) {  // an address, not a name: only a strict public dotted quad
        uint8_t ip[4];
        return ParseIPv4(host, ip) && PublicIPv4(ip);
    }
    for (size_t start = 0; start <= host.size();) {
        size_t end = host.find('.', start);
        if (end == std::string_view::npos) end = host.size();
        const std::string_view label = host.substr(start, end - start);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        start = end + 1;
    }
    for (const char* suf : {".localhost", ".local", ".localdomain", ".internal", ".lan", ".home.arpa", ".onion"})
        if (EndsWith(host, suf)) return false;
    return true;
}
inline bool ValidStreamUrl(std::string_view s, bool allowHttp, std::string* canonical = nullptr) {
    if (s.empty() || s.size() > proto::kMaxStreamUrlBytes) return false;
    for (unsigned char c : s)
        if (!UrlByteOk(c)) return false;
    size_t schemeLen;
    if (IStarts(s, "https://")) schemeLen = 8;
    else if (allowHttp && IStarts(s, "http://")) schemeLen = 7;
    else return false;
    std::string_view rest = s.substr(schemeLen);
    rest = rest.substr(0, rest.find('#'));
    const size_t authEnd = rest.find_first_of("/?");
    const std::string_view auth = rest.substr(0, authEnd);
    const std::string_view tail = authEnd == std::string_view::npos ? std::string_view{} : rest.substr(authEnd);
    if (auth.empty() || auth.find('@') != std::string_view::npos || auth.front() == '[') return false;  // user info, IPv6
    std::string_view hostPart = auth, port;
    if (const size_t colon = auth.find(':'); colon != std::string_view::npos) {
        hostPart = auth.substr(0, colon);
        port = auth.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.front() == '0') return false;
        uint32_t v = 0;
        for (char c : port) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + static_cast<uint32_t>(c - '0');
        }
        if (v > 65535) return false;
    }
    std::string host;
    for (char c : hostPart) host.push_back(Lower(c));
    if (!PublicHost(host)) return false;
    if (canonical) {
        *canonical = schemeLen == 8 ? "https://" : "http://";
        *canonical += host;
        if (!port.empty()) *canonical += ":" + std::string(port);
        *canonical += tail;
    }
    return true;
}

// The whole rule: trims, refuses more than kMaxUrlBytes, and fills `out` (url = the canonical form). For a video
// link that also names a list, url is the video and yt.playlist the list (CanonicalPlaylistUrl builds that link).
// With opts.audio the rows of kAudioKinds are tried too; without it the result is exactly protocol 1's (Melange 0.17).
inline bool Classify(std::string_view text, Classified* out, const Options& opts, Refusal* why = nullptr) {
    if (why) *why = Refusal::Unsupported;
    text = Trim(text);
    if (text.empty() || text.size() > proto::kMaxUrlBytes) return false;
    Classified c;
    if (ParseYouTube(text, &c.yt)) {
        c.kind = Kind::YouTube;
        c.url = c.yt.id.empty() ? CanonicalPlaylistUrl(c.yt.playlist) : CanonicalVideoUrl(c.yt.id);
    } else if (ParseMagnet(text, &c.bt)) {
        c.kind = Kind::Magnet;
        c.url = CanonicalMagnet(&c.bt);
    } else if (opts.audio) {
        for (const AudioKind& k : kAudioKinds) {
            Classified a;
            const Match m = k.parse(text, &a);
            if (m == Match::ShortLink) {
                if (why) *why = Refusal::ShortLink;
                return false;
            }
            if (m == Match::Yes) {
                c = std::move(a);
                c.kind = k.kind;
                break;
            }
        }
        if (c.kind == Kind::None) return false;
    } else {
        return false;
    }
    *out = std::move(c);
    return true;
}
inline bool Classify(std::string_view text, Classified* out) { return Classify(text, out, Options{}); }
}  // namespace melange::media::url
