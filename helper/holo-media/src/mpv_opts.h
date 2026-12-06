#pragma once
// The hardened mpv and yt-dlp options (design 1.1.4, Critique S1/S3/Y3), in one place and pure so the logic test pins
// them, per item kind since protocol 2 (ItemOptions). Nothing a mod or a peer sends becomes an option here: the only
// inputs are the core's paths, the core's ini values (range-checked by pipe_codec.h), a height, an item kind from
// url::Classify and a language code that passes url::ValidLang again.
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "media/media_proto.h"
#include "media/url_logic.h"

namespace holo::opts {
namespace url = melange::media::url;

struct MpvOption {
    const char* name;
    std::string value;
    bool optional;  // a built-in script toggle an older (AllowCustomLibmpv) libmpv may not have; missing = no script
};
using Pairs = std::vector<std::pair<std::string, std::string>>;

// [Media] Hwdec values the helper accepts (the copy-back modes the software renderer can use, plus auto and no).
inline std::string SafeHwdec(const std::string& h) {
    for (const char* ok : {"auto-copy", "auto", "no", "d3d11va-copy", "dxva2-copy", "nvdec-copy"})
        if (h == ok) return h;
    return "auto-copy";
}

// Global options, set before mpv_initialize. configDir is <cache>\mpvhome (empty), UTF-8.
// caFile: the PEM bundle of the Windows trusted roots the helper writes into its cache (sandbox::WriteRootBundle). At
// Low integrity libcurl cannot import the Windows store itself (it opens it writable), so without the file every https
// stream fails verification; verification itself is never turned off.
inline std::vector<MpvOption> BaseOptions(const std::string& configDir, const std::string& hwdec, int audioDelayMs,
                                          const std::string& caFile = {}) {
    char delay[32];
    snprintf(delay, sizeof delay, "%+.3f", (audioDelayMs < -500 ? -500 : audioDelayMs > 500 ? 500 : audioDelayMs) / 1000.0);
    std::vector<MpvOption> o = {
        // no user configuration, scripts or files of any kind
        {"config", "no", false},
        {"config-dir", configDir, false},
        {"load-scripts", "no", false},
        {"osc", "no", false},
        {"load-stats-overlay", "no", true},
        {"load-console", "no", true},
        {"load-select", "no", true},
        {"load-commands", "no", true},
        {"load-auto-profiles", "no", true},
        {"load-positioning", "no", true},
        {"load-context-menu", "no", true},
        {"input-default-bindings", "no", false},
        {"input-vo-keyboard", "no", true},
        {"input-ipc-server", "", false},
        {"input-media-keys", "no", true},
        {"terminal", "no", false},
        {"idle", "yes", false},
        {"keep-open", "yes", false},
        {"save-position-on-quit", "no", false},
        {"resume-playback", "no", false},
        {"use-filedir-conf", "no", false},
        {"access-references", "no", false},
        {"ordered-chapters", "no", false},
        {"load-unsafe-playlists", "no", false},
        {"sub-auto", "no", false},
        {"audio-file-auto", "no", false},
        {"cover-art-auto", "no", false},
        {"stop-screensaver", "no", true},
        {"osd-level", "0", false},  // no OSD burned into the frames (subtitles are not OSD)
        {"osd-bar", "no", true},
        // output
        {"vo", "libmpv", false},
        {"hwdec", SafeHwdec(hwdec), false},
        {"cache", "yes", false},
        {"demuxer-max-bytes", "64MiB", false},
        {"demuxer-max-back-bytes", "32MiB", false},
        {"audio-client-name", "Holo (Worms Ultimate Mayhem)", false},
        {"audio-delay", delay, false},
        {"audio-fallback-to-null", "yes", true},  // no audio device: the clock still runs (ao=null), the party stays in sync
        // the built-in ytdl_hook is loaded; each item sets ytdl itself (no for torrent items)
        {"ytdl", "yes", false},
        {"tls-verify", "yes", false},
    };
    if (!caFile.empty()) o.push_back({"tls-ca-file", caFile, false});
    return o;
}

// Per item: "yes" only for an item yt-dlp extracts (mpv's ytdl_hook builds its own edl:// of YouTube's separate video,
// audio and subtitle streams from yt-dlp's answer); every other item, and the global default above, is "no".
inline const char* AccessReferences(bool ytdlItem) { return ytdlItem ? "yes" : "no"; }

// script-opts for the built-in ytdl_hook, as separate pairs (a comma in a path cannot split them).
inline Pairs ScriptOpts(const std::string& ytdlpPath) {
    return {{"ytdl_hook-ytdl_path", ytdlpPath}, {"ytdl_hook-try_ytdl_first", "yes"}};
}

// ---------------------------------------------------------------- per kind (protocol 2)
// yt-dlp's extractors, per url::Kind: each item may use only its own site's (yt-dlp --use-extractors, names matched
// case-insensitively). "" for a kind yt-dlp never sees: torrents and radio streams.
inline const char* Extractors(url::Kind k) {
    switch (k) {
        case url::Kind::YouTube: return "youtube,youtube:tab";
        case url::Kind::SoundCloud: return "soundcloud,soundcloud:set";
        case url::Kind::Bandcamp: return "Bandcamp,Bandcamp:album";
        case url::Kind::Archive: return "archive.org";  // resolve only (an item's file list); a file plays directly
        case url::Kind::Jamendo: return "Jamendo,JamendoAlbum";
        default: return "";
    }
}
inline constexpr const char kSearchExtractors[] = "youtube:search";  // resolve.search: ytsearch<n>:<q>
// Items mpv opens through ytdl_hook (yt-dlp). An archive.org file is a plain https file on archive.org's download path.
inline bool UsesYtdl(url::Kind k) {
    return k == url::Kind::YouTube || k == url::Kind::SoundCloud || k == url::Kind::Bandcamp || k == url::Kind::Jamendo;
}
// Items mpv reads straight over the network (no yt-dlp): their demuxer and stream may use these protocols only, never
// file, data, concat, subfile, pipe or anything else a hostile playlist or stream could point at.
inline bool DirectStream(url::Kind k) { return k == url::Kind::Radio || k == url::Kind::Archive; }
inline constexpr const char kStreamProtocols[] = "http,https,tls,tcp,crypto,hls,httpproxy";

// yt-dlp flags from the fixed whitelist (S1): no config files, plugins, exec hooks or cache; the item's own site's
// extractors only (YouTube's for the kinds that never run yt-dlp in mpv); deno by full path. A subtitle language is
// added only when it is a plain language code.
inline Pairs YtdlRawOptions(const std::string& denoPath, const std::string& slang, url::Kind kind = url::Kind::YouTube) {
    const bool own = UsesYtdl(kind);
    Pairs p = {{"ignore-config", ""},
               {"no-plugin-dirs", ""},
               {"no-exec", ""},
               {"no-cache-dir", ""},
               {"no-mark-watched", ""},
               {"use-extractors", own ? Extractors(kind) : Extractors(url::Kind::YouTube)},
               {"js-runtimes", "deno:" + denoPath}};
    if (!slang.empty() && url::ValidLang(slang)) {
        p.push_back({"sub-langs", slang + ".*"});
        p.push_back({"write-subs", ""});
        p.push_back({"write-auto-subs", ""});
    }
    return p;
}

// The format: every alternative keeps the height cap (Y3); SDR only; no AV1 (the software path decodes it slowly).
inline int CapHeight(int requested, int maxHeight) {
    int h = requested < maxHeight ? requested : maxHeight;
    return h < 144 ? 144 : h > 2160 ? 2160 : h;
}
inline std::string YtdlFormat(int height) {
    const std::string h = std::to_string(height);
    return "bv*[height<=" + h + "][vcodec!^=av01][dynamic_range=SDR]+ba/b[height<=" + h + "]/bv*[height<=" + h +
           "]+ba/wv*+ba/w";
}
// Audio only (protocol 2): AAC or MP3, audio-only first, else in a small format with audio; then any audio but ALAC
// and Vorbis; then anything with audio at a small size. Not plain "ba": mpv's ytdl_hook opens a single yt-dlp format
// as a delayed EDL track that carries the codec but no extradata, which ALAC and Vorbis cannot start without (a
// free-download Bandcamp track lists its lossless downloads as the best audio, then Ogg Vorbis; both failed with
// "extradata missing"). AAC and MP3 decoders start without it. Jamendo's formats report an unknown video codec and
// no height, so they match only the "b[...]" alternatives ("<=?" lets an unknown height through).
inline constexpr const char kAudioFormat[] =
    "ba[acodec^=mp4a]/ba[acodec=aac]/ba[acodec=mp3]/b[acodec=mp3][height<=?360]/b[acodec^=mp4a][height<=?360]/"
    "ba[acodec!=none][acodec!=alac][acodec!=vorbis]/ba/b[height<=?360]";

// Everything one item sets before its loadfile, in this order, so nothing leaks from the item before (every item sets
// every one of these). A value is a string, or a key-value map (set as an mpv node map: a comma or '=' stays inside
// its own pair).
struct ItemProp {
    std::string name, value;
    Pairs map;
    bool isMap = false;
};
struct ItemSpec {
    url::Kind kind = url::Kind::None;  // YouTube, an audio kind, Radio; Magnet for a torrent; None for a local test source
    bool audio = false;                // no video track (vid=no) and the audio format
    int height = 720, maxHeight = 1080;
    std::string deno, slang;
};
inline std::vector<ItemProp> ItemOptions(const ItemSpec& s) {
    const bool ytdl = UsesYtdl(s.kind);
    const std::string slang = !s.audio && url::ValidLang(s.slang) ? s.slang : "";
    std::vector<ItemProp> o;
    auto str = [&](const char* n, std::string v) { o.push_back({n, std::move(v), {}, false}); };
    auto map = [&](const char* n, Pairs p) { o.push_back({n, "", std::move(p), true}); };
    str("ytdl", ytdl ? "yes" : "no");
    str("access-references", AccessReferences(ytdl));
    str("ytdl-format", s.audio ? std::string(kAudioFormat) : YtdlFormat(CapHeight(s.height, s.maxHeight)));
    map("ytdl-raw-options", YtdlRawOptions(s.deno, slang, s.kind));
    str("vid", s.audio ? "no" : "auto");
    str("aid", "auto");
    str("load-unsafe-playlists", "no");
    str("network-timeout", std::to_string(s.kind == url::Kind::Radio ? melange::media::proto::kRadioNetworkTimeoutS
                                                                     : melange::media::proto::kNetworkTimeoutS));
    const Pairs lavf = DirectStream(s.kind) ? Pairs{{"protocol_whitelist", kStreamProtocols}} : Pairs{};
    map("demuxer-lavf-o", lavf);
    map("stream-lavf-o", lavf);
    return o;
}

// yt-dlp for wum.media.resolve: the same whitelist as flags with the given extractors, a list cap, then "--" before
// the canonical URL or the search. The last 7 arguments are always --flat-playlist -J --no-warnings --playlist-end N --
// <target>.
inline std::vector<std::wstring> YtdlpArgv(const std::wstring& ytdlp, const std::wstring& deno, const std::string& extractors,
                                           size_t cap, const std::wstring& target) {
    std::vector<std::wstring> a = {ytdlp};
    for (const auto& [k, v] : YtdlRawOptions("", "")) {
        if (k == "js-runtimes") continue;  // added below with the wide path
        a.push_back(L"--" + std::wstring(k.begin(), k.end()));
        const std::string& val = k == "use-extractors" ? extractors : v;
        if (!val.empty()) a.push_back(std::wstring(val.begin(), val.end()));
    }
    a.push_back(L"--js-runtimes");
    a.push_back(L"deno:" + deno);
    a.insert(a.end(), {L"--flat-playlist", L"-J", L"--no-warnings", L"--playlist-end", std::to_wstring(cap), L"--", target});
    return a;
}
// A set, album or archive.org item lists at most this many tracks (archive.org's entries carry every format, about
// 400 KB of JSON each); a YouTube playlist keeps kMaxResolveItems.
inline constexpr size_t kMaxAudioResolveItems = 50;
inline std::vector<std::wstring> ResolveArgv(const std::wstring& ytdlp, const std::wstring& deno, const std::wstring& canonicalUrl,
                                             url::Kind kind = url::Kind::YouTube) {
    const bool audio = kind != url::Kind::YouTube && *Extractors(kind);
    return YtdlpArgv(ytdlp, deno, Extractors(audio ? kind : url::Kind::YouTube),
                     audio ? kMaxAudioResolveItems : melange::media::proto::kMaxResolveItems, canonicalUrl);
}
// resolve.search: "ytsearch<n>:<q>" after "--", so the query can never become an option; q is already cleaned and
// capped by the decoder (CleanTitle, kMaxSearchBytes), n is clamped to 1..kMaxSearchResults.
inline std::vector<std::wstring> SearchArgv(const std::wstring& ytdlp, const std::wstring& deno, const std::wstring& q, int n) {
    n = n < 1 ? 1 : n > melange::media::proto::kMaxSearchResults ? melange::media::proto::kMaxSearchResults : n;
    return YtdlpArgv(ytdlp, deno, kSearchExtractors, static_cast<size_t>(n), L"ytsearch" + std::to_wstring(n) + L":" + q);
}
}  // namespace holo::opts
