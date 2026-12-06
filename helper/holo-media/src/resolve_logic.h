#pragma once
// The pure half of wum.media.resolve in the helper: yt-dlp's --flat-playlist -J output to a `resolved` message (YouTube
// videos, a search's results, and since protocol 2 the tracks of a SoundCloud set, a Bandcamp album, an archive.org item
// or a Jamendo album), the error class of a failed run, and fitting the message into one pipe line. The runner is
// resolve.cpp.
#include <algorithm>
#include <string>
#include <string_view>

#include "json_lite.h"
#include "mpv_opts.h"
#include "media/pipe_codec.h"
#include "media/url_logic.h"

namespace holo::resolve {
namespace pipe = melange::media::pipe;
namespace proto = melange::media::proto;
namespace url = melange::media::url;

inline double CleanDuration(double d) { return d > 0 && d < 1e7 ? d : 0; }

// One entry's video id: its own id, or the id in its url (yt-dlp's flat entries carry both).
inline std::string EntryId(const json::Value& e) {
    std::string id = e.Str("id");
    if (url::ValidVideoId(id)) return id;
    url::Classified c;
    if (url::Classify(e.Str("url"), &c) && c.kind == url::Kind::YouTube && url::ValidVideoId(c.yt.id)) return c.yt.id;
    return {};
}

// Protocol 2 metadata of one entry (or of the whole answer as a fallback): who made it, and whether it is live.
inline std::string EntryArtist(const json::Value& e, const json::Value* parent) {
    for (const json::Value* v : {&e, parent}) {
        if (!v) continue;
        for (const char* k : {"artist", "uploader", "channel", "creator"}) {
            std::string a = url::CleanTitle(v->Str(k), proto::kMaxArtistBytes);
            if (!a.empty() && a.find('@') == std::string::npos) return a;  // archive.org's uploader is the taper's e-mail
        }
    }
    return {};
}
inline bool EntryLive(const json::Value& e) {
    const json::Value* l = e.Get("is_live");
    return e.Str("live_status") == "is_live" || (l && l->type == json::Type::Bool && l->b);
}

// archive.org lists every format of a track (the original and its derivatives), and yt-dlp's entry url is the best of
// them, often a FLAC original. Streamed, the lossy derivative wins: archive.org serves about 0.5 MB/s, and starting a
// FLAC original mid-track (Holo resumes songs) took 12 to 30 s of silence against 3.5 s for the VBR MP3 of the same
// track. Lower is preferred: MP3, then Ogg and Opus, then M4A, then FLAC.
inline int ArchiveFormatRank(std::string_view canonical) {
    const size_t dot = canonical.rfind('.');
    if (dot == std::string_view::npos) return 9;
    std::string ext(canonical.substr(dot + 1));
    for (char& ch : ext) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
    return ext == "mp3" ? 0 : ext == "ogg" || ext == "opus" ? 1 : ext == "m4a" ? 2 : ext == "flac" ? 3 : 9;
}

// One entry of an audio kind's answer as a canonical track of that kind ("" when it is not one): the entry's url (a
// track page for SoundCloud, Bandcamp and Jamendo), else its page. For archive.org: the download path of the most
// streamable format among the entry's url and its formats (ArchiveFormatRank).
inline std::string AudioEntryUrl(const json::Value& e, url::Kind kind) {
    auto track = [&](const std::string& u) -> std::string {
        url::Classified c;
        if (kind == url::Kind::Archive && url::ArchiveFromDownload(u, &c)) return c.url;
        if (url::Classify(u, &c, url::Options{true}) && c.kind == kind && !c.audio.list) return c.url;
        return {};
    };
    if (kind == url::Kind::Archive) {
        std::string best;
        auto consider = [&](const std::string& u) {
            std::string t = track(u);
            if (!t.empty() && (best.empty() || ArchiveFormatRank(t) < ArchiveFormatRank(best))) best = std::move(t);
        };
        consider(e.Str("url"));
        if (const json::Value* f = e.Get("formats"); f && f->type == json::Type::Array)
            for (const json::Value& x : f->items) consider(x.Str("url"));
        if (!best.empty()) return best;
    }
    for (const char* k : {"url", "webpage_url", "original_url"})
        if (std::string t = track(e.Str(k)); !t.empty()) return t;
    return {};
}

// False when the output is not yt-dlp JSON at all. `kind` is the request's (url::Classify of its link; YouTube for a
// search): YouTube entries are rebuilt from their video ids, every other kind's from its own canonical track links.
inline bool ParseOutput(std::string_view out, pipe::ResolvedEvt* r, url::Kind kind = url::Kind::YouTube) {
    json::Value v;
    if (!json::Parse(out, &v) || v.type != json::Type::Object) return false;
    r->title = url::CleanName(v.Str("title"), proto::kMaxTitleBytes);
    const json::Value* entries = v.Get("entries");
    const bool list = entries && entries->type == json::Type::Array;
    const size_t cap = kind == url::Kind::YouTube ? proto::kMaxResolveItems : opts::kMaxAudioResolveItems;
    auto add = [&](const json::Value& e) {
        if (r->items.size() >= cap || e.type != json::Type::Object) return;
        pipe::ResolveItem it;
        if (kind == url::Kind::YouTube) {
            it.id = EntryId(e);
            if (it.id.empty()) return;  // a deleted or private entry has no usable id
            it.url = url::CanonicalVideoUrl(it.id);
        } else {
            it.url = AudioEntryUrl(e, kind);
            if (it.url.empty()) return;
        }
        it.title = url::CleanName(e.Str("title"), proto::kMaxTitleBytes);
        it.duration = CleanDuration(e.Num("duration"));
        it.artist = EntryArtist(e, list ? &v : nullptr);
        it.live = EntryLive(e);
        r->items.push_back(std::move(it));
    };
    if (list) {
        for (const json::Value& e : entries->items) add(e);
    } else {
        add(v);
    }
    return true;
}

// The resolve error code for a failed run, from yt-dlp's stderr.
inline std::string ErrorCode(std::string_view err) {
    auto has = [&](std::string_view s) { return err.find(s) != std::string_view::npos; };
    if (has("Private video") || has("Sign in to confirm your age") || has("age-restricted") || has("Video unavailable") ||
        has("This video is unavailable") || has("members-only") || has("has been removed") || has("account associated with this video") ||
        has("This playlist does not exist") || has("The playlist does not exist"))
        return proto::err::kPrivate;
    if (has("getaddrinfo failed") || has("Unable to download webpage") || has("Failed to resolve") || has("timed out") ||
        has("Connection refused") || has("Network is unreachable") || has("urlopen error") || has("Connection reset") ||
        has("Temporary failure in name resolution") || has("No route to host"))
        return proto::err::kNetwork;
    return proto::err::kYtdlp;
}

// The last "ERROR:" line (or the last line), for error.message.
inline std::string ErrorMessage(std::string_view err) {
    std::string_view best;
    size_t i = 0;
    while (i < err.size()) {
        size_t j = err.find('\n', i);
        if (j == std::string_view::npos) j = err.size();
        std::string_view line = err.substr(i, j - i);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (!line.empty() && (line.starts_with("ERROR:") || best.empty() || !best.starts_with("ERROR:"))) best = line;
        i = j + 1;
    }
    return url::CleanName(best, proto::kMaxMessageBytes);
}

// Shrinks titles and artists, then drops items from the end, until the message fits one pipe line.
inline void FitLine(pipe::ResolvedEvt* r) {
    size_t cap = proto::kMaxTitleBytes;
    for (;;) {
        if (pipe::Encode(*r).size() - 1 <= proto::kMaxLine) return;
        if (cap > 16) {
            cap /= 2;
            for (auto& it : r->items) {
                it.title = url::CleanName(it.title, cap);
                it.artist = url::CleanName(it.artist, cap);
            }
            r->title = url::CleanName(r->title, cap);
        } else if (!r->items.empty()) {
            r->items.pop_back();
        } else {
            r->title.clear();
            return;
        }
    }
}
}  // namespace holo::resolve
