// media_selftest cases for wum.media's player rules (Melange 0.18.0, src/media/player_rules.h): how many players a mod
// may open and how many with a picture, when p:video may switch, which clock p:follow uses, and pack().features.
// Included at file scope; defines players_cases::Run().
#include "media/player_rules.h"

namespace players_cases {
namespace rules = melange::media::rules;
namespace mproto = melange::media::proto;
using melange::media::url::Kind;

inline std::string Why(const char* r) { return r ? r : "ok"; }

inline void Run() {
    CHECK(rules::kMaxPlayersPerMod == 2 && rules::kMaxVideoPlayersPerMod == 1, "players: 2 per mod, 1 of them with a picture");
    // ---- open counts: {others open, others with video} x wants a picture
    struct OpenCase {
        int open, video;
        bool wantVideo;
        const char* want;
    };
    const OpenCase opens[] = {
        {0, 0, true, "ok"},     // the first player, a video
        {0, 0, false, "ok"},    // the first player, audio only
        {1, 1, false, "ok"},    // a video is open: music beside it
        {1, 1, true, "busy"},   // a video is open: no second picture
        {1, 0, true, "ok"},     // music is open: a video beside it
        {1, 0, false, "ok"},    // music is open: a second audio-only player
        {2, 1, false, "busy"},  // two open: no third, even without a picture
        {2, 0, false, "busy"},
        {2, 0, true, "busy"},
    };
    for (const OpenCase& c : opens)
        CHECK(Why(rules::OpenRefusal({c.open, c.video}, c.wantVideo)) == c.want,
              "players: open with " + std::to_string(c.open) + " open (" + std::to_string(c.video) + " video), " +
                  (c.wantVideo ? "video" : "audio only") + " -> " + c.want);
    // A mod opening a video, music, then trying more: a running count as media.cpp keeps it.
    {
        rules::ModPlayers m;
        auto open = [&](bool video) {
            const char* r = rules::OpenRefusal(m, video);
            if (!r) {
                ++m.open;
                m.video += video ? 1 : 0;
            }
            return Why(r);
        };
        CHECK(open(true) == "ok" && open(true) == "busy" && open(false) == "ok" && open(false) == "busy" && open(true) == "busy",
              "players: video, then a second video busy, music ok, then full");
        CHECK(m.open == 2 && m.video == 1, "players: the count ends at 2 players, 1 video");
    }

    // ---- p:video(on): others, on, has a picture now, kind, helper protocol
    struct VideoCase {
        int othersVideo;
        bool on, hasVideo;
        Kind kind;
        int proto;
        const char* want;
    };
    const VideoCase videos[] = {
        {0, true, true, Kind::YouTube, 2, "ok"},              // already on
        {0, false, false, Kind::YouTube, 1, "ok"},            // already off, even on a v1 helper
        {0, true, false, Kind::YouTube, 2, "ok"},             // music video on (the tile)
        {1, true, false, Kind::YouTube, 2, "busy"},           // the party video has the picture
        {1, true, true, Kind::YouTube, 2, "ok"},              // nothing to change
        {0, true, false, Kind::Magnet, 2, "ok"},              // a torrent file has a picture
        {0, true, false, Kind::SoundCloud, 2, "unsupported-url"},
        {0, true, false, Kind::Bandcamp, 2, "unsupported-url"},
        {0, true, false, Kind::Archive, 2, "unsupported-url"},
        {0, true, false, Kind::Jamendo, 2, "unsupported-url"},
        {0, true, false, Kind::Radio, 2, "unsupported-url"},
        {1, true, false, Kind::Radio, 2, "unsupported-url"},  // the kind is checked before the count
        {0, false, true, Kind::YouTube, 2, "ok"},             // picture off: audio only
        {1, false, true, Kind::YouTube, 2, "ok"},             // (others never matter when switching off)
        {0, false, true, Kind::YouTube, 1, "pack-update"},    // a v1 helper has no audio-only open
        {0, false, true, Kind::Magnet, 1, "pack-update"},
    };
    for (const VideoCase& c : videos) {
        const rules::ModPlayers others{c.othersVideo ? 1 : 0, c.othersVideo};
        CHECK(Why(rules::VideoRefusal(others, c.on, c.hasVideo, c.kind, c.proto)) == c.want,
              std::string("players: video(") + (c.on ? "true" : "false") + ") from " + (c.hasVideo ? "video" : "audio") + ", " +
                  melange::media::url::KindName(c.kind) + ", proto " + std::to_string(c.proto) + ", other video " +
                  std::to_string(c.othersVideo) + " -> " + c.want);
    }
    // After a video(true) is refused for "busy", closing the other player (others.video 0) lets it through.
    CHECK(Why(rules::VideoRefusal({1, 1}, true, false, Kind::YouTube, 2)) == "busy" &&
              Why(rules::VideoRefusal({0, 0}, true, false, Kind::YouTube, 2)) == "ok",
          "players: video(true) is busy while the other has video and ok once it closed");

    // ---- p:follow's clock
    const uint64_t me = 76561198000000001ull, host = 76561198000000002ull;
    CHECK(rules::FollowHost(0, me) == 0, "follow: no hostId is my own clock");
    CHECK(rules::FollowHost(me, me) == 0, "follow: my own SteamID is my own clock");
    CHECK(rules::FollowHost(host, me) == host, "follow: another member's SteamID is theirs");
    CHECK(rules::FollowHost(host, 0) == host, "follow: outside a lobby a SteamID stays (no self to compare)");
    CHECK(rules::FollowHost(0, 0) == 0, "follow: no hostId outside a lobby is my own clock");

    // ---- pack().features
    const rules::Features v1 = rules::FeaturesFor(mproto::kProtoV1, true);
    CHECK(!v1.audio && !v1.sources && !v1.search && !v1.radio, "features: media pack v1 has none (even with a station resolver)");
    const rules::Features v2 = rules::FeaturesFor(mproto::kProto, false);
    CHECK(v2.audio && v2.sources && v2.search && !v2.radio, "features: protocol 2 without a station resolver: no radio");
    const rules::Features v2r = rules::FeaturesFor(mproto::kProto, true);
    CHECK(v2r.audio && v2r.sources && v2r.search && v2r.radio, "features: protocol 2 with a station resolver: everything");
}
}  // namespace players_cases
