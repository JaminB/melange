#pragma once
// wum.media's player rules (Melange 0.18.0, media protocol 2), pure so media_selftest checks them without a helper:
// how many players a mod may hold and how many of them may have video, when p:video may switch the picture on or off,
// which machine p:follow measures time against, and the feature flags of wum.media.pack(). media.cpp applies them.
#include <cstdint>

#include "media/media_proto.h"
#include "media/url_logic.h"

namespace melange::media::rules {
inline constexpr int kMaxPlayersPerMod = proto::kMaxPlayersPerMod;            // 2: e.g. a watch-party video and music
inline constexpr int kMaxVideoPlayersPerMod = proto::kMaxVideoPlayersPerMod;  // 1: a frame section is about 11 MB

// A mod's players other than the one in question.
struct ModPlayers {
    int open = 0;   // players
    int video = 0;  // of them with a picture (a frame section)
};

// wum.media.open: nullptr when the mod may open one more player (with a picture when `video`), else "busy".
inline const char* OpenRefusal(const ModPlayers& others, bool video) {
    if (others.open >= kMaxPlayersPerMod) return "busy";
    if (video && others.video >= kMaxVideoPlayersPerMod) return "busy";
    return nullptr;
}

// p:video(on) for a player of `kind` that has a picture now (`hasVideo`), with the helper at protocol `proto`
// (host::PackProto). nullptr when it may switch (or nothing changes), else the reason:
// - "unsupported-url": only a YouTube video or a torrent file has a picture (the audio kinds and radio never do);
// - "busy": another player of the mod has the picture (one per mod);
// - "pack-update": dropping the picture reopens the item audio only, which a protocol 1 helper cannot do.
inline const char* VideoRefusal(const ModPlayers& others, bool on, bool hasVideo, url::Kind kind, int proto) {
    if (on == hasVideo) return nullptr;
    if (on) {
        if (kind != url::Kind::YouTube && kind != url::Kind::Magnet) return "unsupported-url";
        if (others.video >= kMaxVideoPlayersPerMod) return "busy";
        return nullptr;
    }
    if (proto < proto::kProto) return "pack-update";
    return nullptr;
}

// p:follow(st[, hostId]): the machine whose wum.peer.now() `st.a` is on. 0 means this machine (offset 0: the host
// follows its own clock, a solo listener too): no hostId, or the caller's own SteamID (`me`, 0 outside a lobby).
inline uint64_t FollowHost(uint64_t hostId, uint64_t me) { return hostId == 0 || (me != 0 && hostId == me) ? 0 : hostId; }

// wum.media.pack().features, from the helper's protocol (host::PackProto) and what this build can do.
struct Features {
    bool audio = false;    // open{audioOnly = true} and p:video(false)
    bool sources = false;  // SoundCloud, Bandcamp, Jamendo and archive.org tracks, sets and albums
    bool search = false;   // YouTube search through the helper (resolve.search)
    bool radio = false;    // radio:<uuid>: a station resolver is installed (station.h)
};
inline Features FeaturesFor(int proto, bool haveStationResolver) {
    Features f;
    const bool p2 = proto >= proto::kProto;
    f.audio = f.sources = f.search = p2;
    f.radio = p2 && haveStationResolver;
    return f;
}
}  // namespace melange::media::rules
