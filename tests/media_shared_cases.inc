// Cases for the media headers shared by the x86 core and the x64 helper (url_logic.h, shm_logic.h, pipe_codec.h),
// included by tests/media_selftest.cpp and helper/holo-media/tests/shared_headers_test.cpp so both architectures run
// the same checks. The includer defines CHECK(cond, what) and includes <atomic>, <chrono>, <string>, <thread>, <vector>.
// Frozen with the headers (Melange 0.12.0 C0); UrlAudio covers protocol 2 (Melange 0.18.0).

namespace shared_cases {
namespace url = melange::media::url;
namespace shm = melange::media::shm;
namespace pipe = melange::media::pipe;
namespace proto = melange::media::proto;

inline std::string Cls(const std::string& s) {
    url::Classified c;
    return url::Classify(s, &c) ? c.url : std::string("-");
}

inline void Url() {
    const std::string v = "https://www.youtube.com/watch?v=dQw4w9WgXcQ";
    CHECK(Cls("https://www.youtube.com/watch?v=dQw4w9WgXcQ") == v, "watch link");
    CHECK(Cls("  https://youtube.com/watch?v=dQw4w9WgXcQ&t=42s#x \n") == v, "trimmed, extra params and fragment dropped");
    CHECK(Cls("https://m.youtube.com/watch?feature=share&v=dQw4w9WgXcQ") == v, "m. host, v not first");
    CHECK(Cls("https://music.youtube.com/watch?v=dQw4w9WgXcQ") == v, "music. host");
    CHECK(Cls("HTTPS://WWW.YOUTUBE.COM/watch?v=dQw4w9WgXcQ") == v, "scheme and host are case-insensitive");
    CHECK(Cls("https://youtu.be/dQw4w9WgXcQ?si=abc") == v, "youtu.be");
    CHECK(Cls("https://www.youtube.com/shorts/dQw4w9WgXcQ") == v, "shorts");
    CHECK(Cls("https://www.youtube.com/live/dQw4w9WgXcQ/") == v, "live");
    CHECK(Cls("https://www.youtube.com/playlist?list=PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG") ==
              "https://www.youtube.com/playlist?list=PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG",
          "playlist");
    url::Classified c;
    CHECK(url::Classify("https://www.youtube.com/watch?v=dQw4w9WgXcQ&list=PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG", &c) &&
              c.url == v && c.yt.playlist == "PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG",
          "video with a list: url is the video, playlist the list");
    CHECK(url::Classify("https://www.youtube.com/watch?v=dQw4w9WgXcQ&list=WL", &c) && c.yt.playlist.empty(), "a too-short list is ignored");
    for (const char* bad : {"http://www.youtube.com/watch?v=dQw4w9WgXcQ", "https://www.youtube.com:443/watch?v=dQw4w9WgXcQ",
                            "https://a@www.youtube.com/watch?v=dQw4w9WgXcQ", "https://evil.com/watch?v=dQw4w9WgXcQ",
                            "https://www.youtube.com.evil.com/watch?v=dQw4w9WgXcQ", "https://www.youtube.com/watch?v=dQw4w9WgXc",
                            "https://www.youtube.com/watch?v=dQw4w9WgXcQQ", "https://www.youtube.com/watch?v=dQw4w9Wg%22cQ",
                            "https://www.youtube.com/embed/dQw4w9WgXcQ", "https://youtu.be/", "file:///C:/x.mp4", "C:\\x.mp4",
                            "javascript:alert(1)", "", "   ", "https://www.youtube.com/watch", "magnet:?dn=x",
                            "magnet:?xt=urn:btih:123", "https://youtu.be/dQw4w9WgXcQ/extra"})
        CHECK(Cls(bad) == "-", std::string("refused: ") + bad);
    CHECK(Cls(v + "&x=" + std::string(4100, 'a')) == "-", "longer than 4096 bytes is refused");

    // Magnets
    const std::string ih = "c9e15763f722f23e98a29decdfae341b98d53056";
    CHECK(Cls("magnet:?xt=urn:btih:C9E15763F722F23E98A29DECDFAE341B98D53056") == "magnet:?xt=urn:btih:" + ih, "hex infohash lowercased");
    CHECK(Cls("magnet:?xt=urn:btih:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA") == "magnet:?xt=urn:btih:" + std::string(40, '0'), "base32 zeros");
    CHECK(Cls("magnet:?xt=urn:btih:77777777777777777777777777777777") == "magnet:?xt=urn:btih:" + std::string(40, 'f'), "base32 ones");
    CHECK(Cls("magnet:?xt=urn:btmh:1220" + std::string(64, 'A')) == "magnet:?xt=urn:btmh:1220" + std::string(64, 'a'), "v2 btmh");
    CHECK(url::Classify("magnet:?xt=urn:btih:" + ih + "&dn=Big+Buck%20Bunny&tr=udp%3A%2F%2Ftracker.example%3A1337&tr=ftp://x/"
                        "&tr=udp%3A%2F%2Ftracker.example%3A1337&ws=http%3A%2F%2F192.168.0.1%2F&xs=http://x/&x.pe=10.0.0.1:6881&as=http://a/",
                        &c) &&
              c.kind == url::Kind::Magnet && c.bt.name == "Big Buck Bunny" && c.bt.trackers.size() == 1 &&
              c.url == "magnet:?xt=urn:btih:" + ih + "&dn=Big%20Buck%20Bunny&tr=udp%3A%2F%2Ftracker.example%3A1337",
          "magnet: dn decoded, ftp and duplicate trackers dropped, ws/xs/x.pe/as dropped");
    std::string many = "magnet:?xt=urn:btih:" + ih + "&dn=" + std::string(300, 'n');
    for (int i = 0; i < 12; ++i) many += "&tr=https://tracker" + std::to_string(i) + ".example/" + std::string(200, 'p') + "/announce";
    CHECK(url::Classify(many, &c) && c.url.size() <= proto::kMaxMagnetBytes && c.bt.name.size() <= proto::kMaxNameBytes &&
              c.bt.trackers.size() <= proto::kMaxTrackers,
          "a long magnet is cut to the caps and to 1024 bytes");
    CHECK(url::Classify("magnet:?xt=urn:btih:" + ih + "&dn=a%01b%7Fc", &c) && c.bt.name == "abc", "control characters leave dn");

    CHECK(url::ValidLang("en") && url::ValidLang("pt-BR") && url::ValidLang("zh-Hans") && url::ValidLang("deu"), "language codes");
    CHECK(!url::ValidLang("en,exec=calc") && !url::ValidLang("e") && !url::ValidLang("EN") && !url::ValidLang("en-") &&
              !url::ValidLang("en=x") && !url::ValidLang("english"),
          "bad language codes");
    CHECK(url::IsVideoFile("a/b/Movie.MKV") && url::IsVideoFile("x.webm") && !url::IsVideoFile("x.m3u8") && !url::IsVideoFile("mkv"),
          "video file extensions");
    CHECK(url::IsRefusedFile("list.M3U") && url::IsRefusedFile("a.edl") && !url::IsRefusedFile("a.mp4"), "refused file types");
}

// ---------------------------------------------------------------- protocol 2: audio kinds and stream URLs
inline std::string ClsA(const std::string& s, url::Refusal* why = nullptr) {
    url::Classified c;
    return url::Classify(s, &c, url::Options{true}, why) ? c.url : std::string("-");
}

inline void UrlAudio() {
    using K = url::Kind;
    CHECK(proto::kProto == 2 && proto::kProtoV1 == 1, "protocol 2, protocol 1 kept as kProtoV1");

    // Accepted with {audio = true}: input, kind, canonical url, list.
    struct Acc {
        const char* in;
        K kind;
        const char* url;
        bool list;
    };
    const Acc acc[] = {
        {"https://soundcloud.com/forss/flickermood", K::SoundCloud, "https://soundcloud.com/forss/flickermood", false},
        {"https://www.soundcloud.com/forss/flickermood", K::SoundCloud, "https://soundcloud.com/forss/flickermood", false},
        {"https://m.soundcloud.com/forss/flickermood/", K::SoundCloud, "https://soundcloud.com/forss/flickermood", false},
        {"HTTPS://SoundCloud.com/Forss/FlickerMood?in=x&si=abc#t=1:00", K::SoundCloud, "https://soundcloud.com/forss/flickermood", false},
        {"https://soundcloud.com/the_user-1/a_b-2", K::SoundCloud, "https://soundcloud.com/the_user-1/a_b-2", false},
        {"https://soundcloud.com/forss/sets/soulhack", K::SoundCloud, "https://soundcloud.com/forss/sets/soulhack", true},
        {"https://soundcloud.com/forss/SETS/soulhack/", K::SoundCloud, "https://soundcloud.com/forss/sets/soulhack", true},
        {"https://ytdl.bandcamp.com/track/my-track", K::Bandcamp, "https://ytdl.bandcamp.com/track/my-track", false},
        {"https://Artist-9.BandCamp.com/album/Some-Album-2?from=fan", K::Bandcamp, "https://artist-9.bandcamp.com/album/some-album-2", true},
        {"https://a.bandcamp.com/track/x/", K::Bandcamp, "https://a.bandcamp.com/track/x", false},
        {"https://archive.org/details/gd1977-05-08.sbd.hicks.4982.sbeok.shnf", K::Archive,
         "https://archive.org/details/gd1977-05-08.sbd.hicks.4982.sbeok.shnf", true},
        {"https://www.archive.org/details/Item_ID-1/?sort=title", K::Archive, "https://archive.org/details/Item_ID-1", true},
        {"https://archive.org/details/gd77/gd77d1t01.mp3", K::Archive, "https://archive.org/details/gd77/gd77d1t01.mp3", false},
        {"https://archive.org/details/gd77/Track%20One.FLAC", K::Archive, "https://archive.org/details/gd77/Track%20One.FLAC", false},
        {"https://archive.org/details/x/a(1)+b.ogg", K::Archive, "https://archive.org/details/x/a%281%29%2Bb.ogg", false},
        {"https://archive.org/details/x/%C3%A9t%C3%A9.opus", K::Archive, "https://archive.org/details/x/%C3%A9t%C3%A9.opus", false},
        {"https://archive.org/details/x/a.m4a", K::Archive, "https://archive.org/details/x/a.m4a", false},
        {"https://www.jamendo.com/track/1234567/some-song", K::Jamendo, "https://www.jamendo.com/track/1234567", false},
        {"https://jamendo.com/track/42", K::Jamendo, "https://www.jamendo.com/track/42", false},
        {"https://www.jamendo.com/album/98765/an-album/?x=1", K::Jamendo, "https://www.jamendo.com/album/98765", true},
        {"radio:9617a958-0601-11e8-ae97-52543be04c81", K::Radio, "radio:9617a958-0601-11e8-ae97-52543be04c81", false},
        {"  radio:00000000-0000-0000-0000-000000000000\n", K::Radio, "radio:00000000-0000-0000-0000-000000000000", false},
    };
    for (const Acc& a : acc) {
        const bool on = url::KindEnabled(a.kind);
        url::Classified c;
        const bool ok = url::Classify(a.in, &c, url::Options{true});
        if (!on) {
            CHECK(!ok, std::string("kind switched off (OD-3), refused: ") + a.in);
            continue;
        }
        CHECK(ok && c.kind == a.kind && c.url == a.url && c.audio.list == a.list,
              std::string("audio accepts: ") + a.in + " -> " + (ok ? c.url : "refused"));
        CHECK(ClsA(c.url) == c.url, std::string("canonical form is idempotent: ") + a.url);
        CHECK(c.url.size() <= proto::kMaxMagnetBytes, std::string("canonical form fits the peer string cap: ") + a.url);
        CHECK(Cls(a.in) == "-", std::string("without {audio = true} refused as in 0.17: ") + a.in);
        CHECK(std::string(url::KindName(c.kind)).size() > 0, std::string("kind has a name: ") + a.in);
    }
    url::Classified c;
    CHECK(url::Classify("radio:9617a958-0601-11e8-ae97-52543be04c81", &c, url::Options{true}) &&
              c.audio.uuid == "9617a958-0601-11e8-ae97-52543be04c81" && std::string(url::KindName(c.kind)) == "radio",
          "radio carries its uuid");

    // The 0.17 table gives the same answer with {audio = true}: a YouTube or magnet link never becomes an audio kind.
    const std::string ih = "c9e15763f722f23e98a29decdfae341b98d53056";
    for (const std::string& old :
         {std::string("https://www.youtube.com/watch?v=dQw4w9WgXcQ"), std::string("  https://youtube.com/watch?v=dQw4w9WgXcQ&t=42s#x \n"),
          std::string("https://music.youtube.com/watch?v=dQw4w9WgXcQ"), std::string("https://youtu.be/dQw4w9WgXcQ?si=abc"),
          std::string("https://www.youtube.com/playlist?list=PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG"),
          std::string("https://www.youtube.com/live/dQw4w9WgXcQ/"), std::string("magnet:?xt=urn:btih:") + ih,
          std::string("magnet:?xt=urn:btmh:1220") + std::string(64, 'A'), std::string("http://www.youtube.com/watch?v=dQw4w9WgXcQ"),
          std::string("https://www.youtube.com/embed/dQw4w9WgXcQ"), std::string("file:///C:/x.mp4"), std::string("javascript:alert(1)")}) {
        url::Classified a, b;
        const bool oa = url::Classify(old, &a), ob = url::Classify(old, &b, url::Options{true});
        CHECK(oa == ob && a.url == b.url && a.kind == b.kind && b.kind != K::SoundCloud && b.kind != K::Radio,
              "0.17 table unchanged with {audio = true}: " + old);
    }
    CHECK(url::Classify("https://www.youtube.com/watch?v=dQw4w9WgXcQ", &c, url::Options{false}) && c.kind == K::YouTube,
          "Options{} is protocol 1");

    // Short links: their own reason with {audio = true}, the plain refusal without.
    url::Refusal why = url::Refusal::Unsupported;
    if (url::KindEnabled(K::SoundCloud)) {
        CHECK(ClsA("https://on.soundcloud.com/AbCdEf123", &why) == "-" && why == url::Refusal::ShortLink &&
                  std::string(url::RefusalName(why)) == "short-link",
              "on.soundcloud.com is refused as a short link");
    }
    CHECK(ClsA("https://evil.example/x", &why) == "-" && why == url::Refusal::Unsupported &&
              std::string(url::RefusalName(why)) == "unsupported-url",
          "an unknown link is unsupported-url");
    CHECK(!url::Classify("https://on.soundcloud.com/AbCdEf123", &c, url::Options{}, &why) && why == url::Refusal::Unsupported,
          "without {audio = true} a short link is just unsupported");

    // Refused even with {audio = true}: hostile and look-alike inputs.
    const std::string longSeg(101, 'a');
    for (const std::string& bad : {
             // SoundCloud
             std::string("http://soundcloud.com/forss/flickermood"), std::string("https://soundcloud.com:443/forss/flickermood"),
             std::string("https://user@soundcloud.com/forss/flickermood"), std::string("https://soundcloud.com@evil.com/forss/flickermood"),
             std::string("https://soundcloud.com.evil.com/forss/flickermood"), std::string("https://evil.com/soundcloud.com/forss/x"),
             std::string("https://api.soundcloud.com/tracks/123"), std::string("https://soundcloud.com/forss"),
             std::string("https://soundcloud.com/forss/likes"), std::string("https://soundcloud.com/forss/sets"),
             std::string("https://soundcloud.com/discover/sets"), std::string("https://soundcloud.com/forss/flickermood/s-AbC123"),
             std::string("https://soundcloud.com/forss/sets/x/s-AbC123"), std::string("https://soundcloud.com/forss//flickermood"),
             std::string("https://soundcloud.com/forss/../flickermood"), std::string("https://soundcloud.com/for%73s/flickermood"),
             std::string("https://soundcloud.com/forss/flicker mood"), std::string("https://soundcloud.com/forss/flicker\nmood"),
             std::string("https://soundcloud.com/forss/flickermood\\x"), std::string("https://soundcloud.com/") + longSeg + "/x",
             std::string("https://soundcloud.com/forss/\xC3\xA9t\xC3\xA9"), std::string("https://soundcloud.com/forss/\"--exec=calc\""),
             // Bandcamp
             std::string("https://bandcamp.com/track/x"), std::string("https://www.bandcamp.com/track/x"),
             std::string("https://a.b.bandcamp.com/track/x"), std::string("https://-a.bandcamp.com/track/x"),
             std::string("https://a_b.bandcamp.com/track/x"), std::string("https://a.bandcamp.com.evil.com/track/x"),
             std::string("https://music.custom-domain.com/track/x"), std::string("https://a.bandcamp.com/track"),
             std::string("https://a.bandcamp.com/music"), std::string("https://a.bandcamp.com/track/x/y"),
             std::string("https://a.bandcamp.com/track/x_y"), std::string("https://a.bandcamp.com:8080/track/x"),
             std::string("https://a.bandcamp.com/merch/x"), std::string("https://") + std::string(64, 'a') + ".bandcamp.com/track/x",
             // archive.org
             std::string("https://archive.org/details/"), std::string("https://archive.org/details/../etc"),
             std::string("https://archive.org/details/.hidden"), std::string("https://archive.org/details/a@b"),
             std::string("https://archive.org/download/gd77/gd77d1t01.mp3"), std::string("https://archive.org/details/gd77/a.m3u"),
             std::string("https://archive.org/details/gd77/a.mp3.exe"), std::string("https://archive.org/details/gd77/a"),
             std::string("https://archive.org/details/gd77/disc1/a.mp3"), std::string("https://archive.org/details/gd77/..%2Fx.mp3"),
             std::string("https://archive.org/details/gd77/a%2Fb.mp3"), std::string("https://archive.org/details/gd77/a%5Cb.mp3"),
             std::string("https://archive.org/details/gd77/a%00.mp3"), std::string("https://archive.org/details/gd77/%2E.mp3"),
             std::string("https://archive.org/details/gd77/a%ZZ.mp3"), std::string("https://archive.org/details/gd77/a%C3.mp3"),
             std::string("https://archive.org/details/gd77/%C0%AF.mp3"), std::string("https://archive.org/details/gd77/%ED%A0%80.mp3"),
             std::string("https://archive.org/details/gd77/") + std::string(252, 'n') + ".mp3",
             std::string("https://archive.org/details/") + longSeg, std::string("https://archive.org.evil.com/details/gd77"),
             std::string("https://web.archive.org/details/gd77"), std::string("https://archive.org/details/gd77/a.mp3/b.mp3"),
             // Jamendo
             std::string("https://www.jamendo.com/track/"), std::string("https://www.jamendo.com/track/abc"),
             std::string("https://www.jamendo.com/track/0123"), std::string("https://www.jamendo.com/track/1234567890123"),
             std::string("https://www.jamendo.com/track/12/slug/extra"), std::string("https://www.jamendo.com/artist/12"),
             std::string("https://www.jamendo.com/track/12/sl\"ug"), std::string("https://evil.jamendo.com.example/track/12"),
             std::string("https://www.jamendo.com/track/-12"), std::string("https://www.jamendo.com/track/1%32"),
             // radio
             std::string("radio:"), std::string("radio:9617A958-0601-11E8-AE97-52543BE04C81"), std::string("RADIO:9617a958-0601-11e8-ae97-52543be04c81"),
             std::string("radio:9617a958-0601-11e8-ae97-52543be04c8"), std::string("radio:9617a958-0601-11e8-ae97-52543be04c811"),
             std::string("radio:9617a958x0601-11e8-ae97-52543be04c81"), std::string("radio:9617a958-0601-11e8-ae97-52543be04c8g"),
             std::string("radio:9617a958-0601-11e8-ae97-52543be04c81?x"), std::string("radio:http://evil/stream"),
             std::string("radio: 9617a958-0601-11e8-ae97-52543be04c81"), std::string("radio://9617a958-0601-11e8-ae97-52543be04c81"),
             // other schemes and shapes
             std::string("http://archive.org/details/gd77"), std::string("ftp://archive.org/details/gd77"), std::string("file:///C:/a.mp3"),
             std::string("https://"), std::string("https:///details/gd77"), std::string("C:\\music\\a.mp3"), std::string("data:audio/mp3;base64,AAAA"),
             std::string("https://soundcloud.com/forss/flickermood") + std::string(4100, 'a')}) {
        CHECK(ClsA(bad) == "-", "audio refuses: " + bad.substr(0, 120));
    }
    std::string nul = "https://soundcloud.com/forss/flicker";
    nul.push_back('\0');
    nul += "mood";
    CHECK(ClsA(nul) == "-", "an embedded NUL is refused");

    // Stream URLs (radio, checked by the core and again by the helper).
    struct Su {
        const char* in;
        bool http;
        const char* out;  // nullptr = refused
    };
    const Su su[] = {
        {"https://stream.example.com/live.mp3", false, "https://stream.example.com/live.mp3"},
        {"HTTPS://Stream.Example.COM/Live.mp3?x=1#frag", false, "https://stream.example.com/Live.mp3?x=1"},
        {"http://ice1.somafm.com:8000/groovesalad-128-mp3", true, "http://ice1.somafm.com:8000/groovesalad-128-mp3"},
        {"http://ice1.somafm.com/groovesalad-128-mp3", false, nullptr},
        {"https://8.8.8.8/stream", false, "https://8.8.8.8/stream"},
        {"https://93.184.216.34:443/a.aac", false, "https://93.184.216.34:443/a.aac"},
        {"https://a-b.c-d.example/hls/index.m3u8?token=abc%20def", false, "https://a-b.c-d.example/hls/index.m3u8?token=abc%20def"},
        {"https://stream.example.com", false, "https://stream.example.com"},
        {"https://stream.example.com?x", false, "https://stream.example.com?x"},
        {"https://127.0.0.1/x", true, nullptr},
        {"https://127.1/x", true, nullptr},
        {"https://0x7f.0.0.1/x", true, nullptr},
        {"https://2130706433/x", true, nullptr},
        {"https://017700000001/x", true, nullptr},
        {"https://010.0.0.1/x", true, nullptr},
        {"https://10.1.2.3/x", true, nullptr},
        {"https://172.16.0.1/x", true, nullptr},
        {"https://172.31.255.255/x", true, nullptr},
        {"https://172.32.0.1/x", true, "https://172.32.0.1/x"},
        {"https://192.168.1.1/x", true, nullptr},
        {"https://169.254.169.254/latest/meta-data", true, nullptr},
        {"https://100.64.0.1/x", true, nullptr},
        {"https://100.128.0.1/x", true, "https://100.128.0.1/x"},
        {"https://0.0.0.0/x", true, nullptr},
        {"https://224.0.0.1/x", true, nullptr},
        {"https://255.255.255.255/x", true, nullptr},
        {"https://198.18.0.1/x", true, nullptr},
        {"https://1.2.3.256/x", true, nullptr},
        {"https://1.2.3/x", true, nullptr},
        {"https://1.2.3.4.5/x", true, nullptr},
        {"https://[::1]/x", true, nullptr},
        {"https://[2001:db8::1]:8000/x", true, nullptr},
        {"https://localhost/x", true, nullptr},
        {"https://LOCALHOST:8000/x", true, nullptr},
        {"https://foo.localhost/x", true, nullptr},
        {"https://nas.local/x", true, nullptr},
        {"https://router.lan/x", true, nullptr},
        {"https://intranet/x", true, nullptr},
        {"https://svc.internal/x", true, nullptr},
        {"https://user:pw@stream.example.com/x", true, nullptr},
        {"https://stream.example.com@127.0.0.1/x", true, nullptr},
        {"https://stream.example.com:0/x", true, nullptr},
        {"https://stream.example.com:65536/x", true, nullptr},
        {"https://stream.example.com:08000/x", true, nullptr},
        {"https://stream.example.com:/x", true, nullptr},
        {"https://stream.example.com:80a/x", true, nullptr},
        {"https://stream.example.com./x", true, nullptr},
        {"https://.example.com/x", true, nullptr},
        {"https://a..example.com/x", true, nullptr},
        {"https://-a.example.com/x", true, nullptr},
        {"https://st%72eam.example.com/x", true, nullptr},
        {"https://stream.example.com/a b", true, nullptr},
        {"https://stream.example.com/a\\b", true, nullptr},
        {"https://stream.example.com/\"x", true, nullptr},
        {"https://str\xC3\xA9\x61m.example.com/x", true, nullptr},
        {"file:///C:/Windows/win.ini", true, nullptr},
        {"rtmp://stream.example.com/x", true, nullptr},
        {"concat:https://stream.example.com/a|file:x", true, nullptr},
        {"https:/stream.example.com/x", true, nullptr},
        {"", true, nullptr},
    };
    for (const Su& t : su) {
        std::string out;
        const bool ok = url::ValidStreamUrl(t.in, t.http, &out);
        CHECK(t.out ? (ok && out == t.out) : !ok,
              std::string("stream url ") + (t.out ? "accepted: " : "refused: ") + t.in + (ok ? " -> " + out : std::string()));
        std::string again;
        if (ok) CHECK(url::ValidStreamUrl(out, t.http, &again) && again == out, std::string("stream url canonical is stable: ") + t.in);
    }
    std::string longUrl = "https://stream.example.com/" + std::string(proto::kMaxStreamUrlBytes, 'a');
    CHECK(!url::ValidStreamUrl(longUrl, true), "a stream url over 1024 bytes is refused");
    longUrl.resize(proto::kMaxStreamUrlBytes);
    CHECK(url::ValidStreamUrl(longUrl, true), "a stream url of exactly 1024 bytes is accepted");
    std::string nulUrl = "https://stream.example.com/a";
    nulUrl.push_back('\0');
    CHECK(!url::ValidStreamUrl(nulUrl, true), "a stream url with a NUL is refused");
    CHECK(!url::ValidStreamUrl("https://" + std::string(254, 'a') + ".com/x", true), "a host over 253 bytes is refused");
    CHECK(!url::ValidStreamUrl("https://" + std::string(64, 'a') + ".com/x", true), "a DNS label over 63 bytes is refused");

    // UTF-8 rule used for archive.org file names.
    CHECK(url::ValidUtf8("abc") && url::ValidUtf8("\xC3\xA9") && url::ValidUtf8("\xE2\x82\xAC") && url::ValidUtf8("\xF0\x9F\x8E\xB5"),
          "well-formed UTF-8");
    CHECK(!url::ValidUtf8("\xC3") && !url::ValidUtf8("\xC0\xAF") && !url::ValidUtf8("\xE0\x80\xAF") && !url::ValidUtf8("\xED\xA0\x80") &&
              !url::ValidUtf8("\xF4\x90\x80\x80") && !url::ValidUtf8("\xFF") && !url::ValidUtf8("\x80"),
          "broken, overlong, surrogate and out-of-range UTF-8");
}

inline void ShmRules() {
    shm::SlotMeta m{640, 360, 2560, shm::kFmtBgr0, 1, 0, 0.5};
    CHECK(shm::ValidMeta(m), "a normal frame is valid");
    shm::SlotMeta bad = m;
    bad.w = 100000;
    bad.stride = 400000;
    CHECK(!shm::ValidMeta(bad), "a huge width is refused");
    bad = m;
    bad.stride = 2561;
    CHECK(!shm::ValidMeta(bad), "a stride that is not w*4 is refused");
    bad = m;
    bad.h = 721;
    CHECK(!shm::ValidMeta(bad), "a height over 720 is refused");
    bad = m;
    bad.fmt = 7;
    CHECK(!shm::ValidMeta(bad), "an unknown format is refused");
    bad = m;
    bad.w = 0;
    CHECK(!shm::ValidMeta(bad), "an empty frame is refused");
    CHECK(shm::SectionBytes() == 4096 + 3ull * 1280 * 720 * 4, "section size");

    std::vector<uint8_t> mem(shm::SectionBytes());
    void* base = mem.data();
    shm::InitHeader(base);
    shm::Reader r(base);
    shm::Frame f;
    CHECK(r.Acquire(&f) == shm::ReadResult::None, "nothing published yet");
    shm::Writer w(base);
    CHECK(w.HeaderOk(), "the writer sees the core's header");
    uint32_t s = w.Begin();
    w.Publish(s, m);
    CHECK(r.Acquire(&f) == shm::ReadResult::New && f.slot == s && f.meta.w == 640, "a published frame is read");
    const uint32_t held = f.slot;
    for (int i = 0; i < 5; ++i) {
        const uint32_t n = w.Begin();
        CHECK(n != held, "the writer never picks the slot being read");
        w.Publish(n, m);
    }
    r.Release();
    CHECK(r.Acquire(&f) == shm::ReadResult::New, "the newest frame after release");
    r.Release();
    CHECK(r.Acquire(&f) == shm::ReadResult::Same, "no newer frame: Same");

    // A hostile writer: a bad meta, a bogus latest slot, a broken magic.
    shm::Header* h = static_cast<shm::Header*>(base);
    s = w.Begin();
    shm::SlotMeta evil = m;
    evil.w = 0xFFFFFFFFu;
    evil.stride = 4;
    w.Publish(s, evil);
    const uint64_t before = r.BadFrames();
    CHECK(r.Acquire(&f) == shm::ReadResult::Bad && r.BadFrames() == before + 1, "a hostile meta is skipped and counted");
    CHECK(h->reading == shm::kNone, "a skipped frame holds no slot");
    h->latest = 3u | (99u << 2);
    CHECK(r.Acquire(&f) == shm::ReadResult::None, "latest slot 3 is no frame");
    h->magic = 0;
    h->latest = 0u | (100u << 2);
    CHECK(r.Acquire(&f) == shm::ReadResult::Bad, "a broken magic is refused");
}

// A writer thread fills each frame with one byte value; the reader checks every frame it holds is uniform. A torn
// read (the writer reusing a held slot) shows as a mixed frame.
inline void ShmThreads() {
    std::vector<uint8_t> mem(shm::SectionBytes());
    void* base = mem.data();
    shm::InitHeader(base);
    std::atomic<bool> stop{false};
    std::thread wt([&] {
        shm::Writer w(base);
        uint32_t n = 0;
        while (!stop.load()) {
            const uint32_t s = w.Begin();
            const uint8_t v = static_cast<uint8_t>(++n);
            uint8_t* d = w.Data(s);
            for (size_t i = 0; i < 64 * 64 * 4; ++i) d[i] = v;
            w.Publish(s, shm::SlotMeta{64, 64, 256, shm::kFmtBgr0, n, 0, 0});
        }
    });
    shm::Reader r(base);
    int frames = 0, torn = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (frames < 3000 && std::chrono::steady_clock::now() < until) {
        shm::Frame f;
        if (r.Acquire(&f) != shm::ReadResult::New) continue;
        ++frames;
        const uint8_t v = f.data[0];
        for (size_t k = 0; k < 64 * 64 * 4; k += 61)
            if (f.data[k] != v) {
                ++torn;
                break;
            }
        r.Release();
    }
    stop = true;
    wt.join();
    CHECK(frames > 0, "the reader saw frames from the writer thread");
    CHECK(torn == 0, "no torn frame across " + std::to_string(frames) + " reads");
}

inline bool RoundTrip(const pipe::Message& m, pipe::Dir d) {
    const std::string line = pipe::Encode(m);
    if (line.empty() || line.back() != '\n') return false;
    pipe::Message back;
    std::string why;
    if (!pipe::Decode(std::string_view(line).substr(0, line.size() - 1), d, &back, &why)) {
        printf("  round trip failed: %s (%s)\n", line.c_str(), why.c_str());
        return false;
    }
    return pipe::Encode(back) == line && back.index() == m.index();
}

inline bool Dec(const std::string& line, pipe::Dir d, pipe::Message* out = nullptr) {
    pipe::Message m;
    return pipe::Decode(line, d, out ? out : &m);
}

inline void Pipe() {
    using D = pipe::Dir;
    const std::string ih(40, 'a');
    pipe::OpenCmd o;
    o.id = 1;
    o.gen = 3;
    o.shm = "Local\\melange-holo-1234-00ff-1";
    o.url = "https://www.youtube.com/watch?v=dQw4w9WgXcQ";
    o.start = 12.5;
    o.alang = "en";
    pipe::OpenCmd ob = o;
    ob.url.clear();
    ob.ih = ih;
    ob.file = 2;
    pipe::SetCmd sb{1, "pause", true, true, 0}, sn{1, "volume", false, false, 55.5}, so{1, "sid", true, false, 0};
    pipe::PropEvt pt;
    pt.id = 1;
    pt.name = "time-pos";
    pt.kind = pipe::PropEvt::Kind::Number;
    pt.number = 3.25;
    pt.qpcMs = 123456.5;
    pipe::PropEvt pl;
    pl.id = 1;
    pl.name = "track-list";
    pl.kind = pipe::PropEvt::Kind::Tracks;
    pl.tracks = {{1, "audio", "en", "English", true}, {2, "sub", "de", "Deutsch \"forced\"", false}};
    pipe::PropEvt pv;
    pv.id = 1;
    pv.name = "video-params";
    pv.kind = pipe::PropEvt::Kind::Video;
    pv.video = {1920, 1080, 1.7777777777777777};
    pipe::PropEvt pn;
    pn.id = 1;
    pn.name = "duration";
    pipe::ResolvedEvt rs;
    rs.rid = 9;
    rs.title = "Mix";
    rs.items = {{"https://www.youtube.com/watch?v=dQw4w9WgXcQ", "dQw4w9WgXcQ", "Never", 212}};
    pipe::ResolvedEvt re;
    re.rid = 9;
    re.error = "private";
    re.message = "Video unavailable";
    pipe::BtFilesEvt bf{ih, "Sintel", {{0, "Sintel/sintel.mp4", 129241752, true}, {1, "Sintel/sintel.srt", 1652, false}}};
    pipe::BtStatusEvt bs{ih, 1.5e6, 2e4, 17, 0.25, 32e6, true};

    CHECK(RoundTrip(pipe::HelloCmd{}, D::ToHelper), "hello (core)");
    CHECK(RoundTrip(o, D::ToHelper), "open url");
    CHECK(RoundTrip(ob, D::ToHelper), "open bt");
    CHECK(RoundTrip(sb, D::ToHelper) && RoundTrip(sn, D::ToHelper) && RoundTrip(so, D::ToHelper), "set");
    CHECK(RoundTrip(pipe::SeekCmd{1, 30.25, "keyframes"}, D::ToHelper) && RoundTrip(pipe::SeekCmd{1, -10, "relative"}, D::ToHelper), "seek");
    CHECK(RoundTrip(pipe::SizeCmd{1, 960, 540}, D::ToHelper) && RoundTrip(pipe::CloseCmd{1}, D::ToHelper), "size, close");
    CHECK(RoundTrip(pipe::ResolveCmd{4, "https://www.youtube.com/playlist?list=PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG"}, D::ToHelper), "resolve");
    CHECK(RoundTrip(pipe::BtAddCmd{ih, "magnet:?xt=urn:btih:" + ih, 512, false, 0}, D::ToHelper), "bt.add");
    CHECK(RoundTrip(pipe::BtSelectCmd{ih, 3}, D::ToHelper) && RoundTrip(pipe::BtRemoveCmd{ih}, D::ToHelper), "bt.select, bt.remove");
    CHECK(RoundTrip(pipe::QuitCmd{}, D::ToHelper) && RoundTrip(pipe::PingCmd{}, D::ToHelper), "quit, ping");
    CHECK(RoundTrip(pipe::HelloEvt{1, "mpv v0.40", "n7.1", "2.0.11", "d3d11va"}, D::ToCore), "hello (helper)");
    CHECK(RoundTrip(pt, D::ToCore) && RoundTrip(pl, D::ToCore) && RoundTrip(pv, D::ToCore) && RoundTrip(pn, D::ToCore), "props");
    CHECK(RoundTrip(pipe::EventEvt{1, 3, "end-file", "eof"}, D::ToCore), "event");
    CHECK(RoundTrip(pipe::ErrorEvt{1, 3, 0, "", "load", "no such file"}, D::ToCore), "error");
    CHECK(RoundTrip(rs, D::ToCore) && RoundTrip(re, D::ToCore), "resolved");
    CHECK(RoundTrip(bf, D::ToCore) && RoundTrip(bs, D::ToCore) && RoundTrip(pipe::BtRemovedEvt{ih}, D::ToCore), "bt events");
    CHECK(RoundTrip(pipe::PongEvt{}, D::ToCore), "pong");

    // Direction: a helper line is not a command, and the other way round.
    CHECK(!Dec(R"({"t":"pong"})", D::ToHelper) && !Dec(R"({"t":"ping"})", D::ToCore), "direction is enforced");
    CHECK(!Dec(R"({"t":"exec","cmd":"calc"})", D::ToHelper), "unknown messages are refused");
    // Hostile values.
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"x","url":"https://evil.com/watch?v=dQw4w9WgXcQ"})", D::ToHelper), "open: a foreign url");
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"a b","url":"https://youtu.be/dQw4w9WgXcQ"})", D::ToHelper), "open: a bad section name");
    pipe::Message m;
    CHECK(Dec(R"({"t":"open","id":1,"gen":0,"shm":"x","url":" https://youtu.be/dQw4w9WgXcQ?x=1","slang":"en,exec=calc","alang":"en"})",
              D::ToHelper, &m) &&
              std::get<pipe::OpenCmd>(m).slang.empty() && std::get<pipe::OpenCmd>(m).alang == "en" &&
              std::get<pipe::OpenCmd>(m).url == "https://www.youtube.com/watch?v=dQw4w9WgXcQ",
          "open: a crafted language is dropped and the url rebuilt");
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"x","url":"https://youtu.be/dQw4w9WgXcQ","bt":{"ih":"aa","index":0}})", D::ToHelper),
          "open: both sources");
    CHECK(!Dec(R"({"t":"set","id":1,"prop":"input-ipc-server","value":"x"})", D::ToHelper), "set: an unknown property");
    CHECK(!Dec(R"({"t":"set","id":1,"prop":"volume","value":1000})", D::ToHelper), "set: volume out of range");
    CHECK(!Dec(R"({"t":"seek","id":1,"pos":-5,"mode":"exact"})", D::ToHelper), "seek: a negative absolute time");
    CHECK(!Dec(R"({"t":"bt.add","ih":")" + ih + R"(","magnet":"magnet:?xt=urn:btih:)" + std::string(40, 'b') + R"("})", D::ToHelper),
          "bt.add: magnet and ih disagree");
    CHECK(!Dec(R"({"t":"prop","id":1,"gen":0,"name":"time-pos","value":1e300})", D::ToCore), "prop: a number out of range");
    CHECK(!Dec(R"({"t":"prop","id":1,"gen":0,"name":"time-pos","value":"x"})", D::ToCore), "prop: a wrong type");
    CHECK(!Dec(R"({"t":"prop","id":1,"gen":0,"name":"secret","value":1})", D::ToCore), "prop: an unknown name");
    CHECK(!Dec(R"({"t":"bt.status","ih":"../../x"})", D::ToCore), "bt.status: a bad infohash");
    CHECK(Dec(R"({"t":"resolved","rid":2,"items":[{"url":"https://evil.com/","id":"dQw4w9WgXcQ","title":"a"},{"id":"bad","title":"b"}]})",
              D::ToCore, &m) &&
              std::get<pipe::ResolvedEvt>(m).items.size() == 1 &&
              std::get<pipe::ResolvedEvt>(m).items[0].url == "https://www.youtube.com/watch?v=dQw4w9WgXcQ",
          "resolved: urls are rebuilt from ids and bad items skipped");
    CHECK(Dec(R"({"t":"prop","id":1,"gen":0,"name":"media-title","value":"a\u0001b\ud83d\ude00"})", D::ToCore, &m) &&
              std::get<pipe::PropEvt>(m).str == "ab\xF0\x9F\x98\x80",
          "a title loses control characters and keeps a surrogate pair");
    CHECK(!Dec(R"({"t":"pong","x":"\ud800"})", D::ToCore), "a lone surrogate is malformed");
    CHECK(!Dec(R"({"t":"pong","t":"pong"})", D::ToCore), "duplicate keys are malformed");
    std::string deep = R"({"t":"pong","x":)";
    for (int i = 0; i < 20; ++i) deep += "[";
    for (int i = 0; i < 20; ++i) deep += "]";
    CHECK(!Dec(deep + "}", D::ToCore), "nesting deeper than kMaxDepth is refused");
    CHECK(!Dec(R"({"t":"pong","x":")" + std::string(proto::kMaxLine, 'a') + R"("})", D::ToCore), "a line over 64 KB is refused");
    CHECK(!Dec("[1,2]", D::ToCore) && !Dec("", D::ToCore) && !Dec("{", D::ToCore) && !Dec(R"({"t":1})", D::ToCore), "malformed lines");

    // Line splitting.
    pipe::LineSplitter sp;
    std::vector<std::string> got;
    const std::string stream = "{\"t\":\"pong\"}\r\n\n" + std::string(proto::kMaxLine + 10, 'x') + "\n{\"t\":\"pong\"}\n{\"t\":";
    for (size_t i = 0; i < stream.size(); i += 7)
        sp.Feed(stream.data() + i, std::min<size_t>(7, stream.size() - i), [&](std::string_view l) { got.emplace_back(l); });
    CHECK(got.size() == 2 && got[0] == "{\"t\":\"pong\"}" && got[1] == got[0], "lines split across reads, CR stripped, empty lines skipped");
    CHECK(sp.Dropped() == 1 && sp.Pending() == 5, "an oversized line is dropped whole; a partial line waits");

    // Mutation fuzz: no input may crash the decoder or make it accept a value outside the caps.
    const std::string seeds[] = {pipe::Encode(o), pipe::Encode(pl), pipe::Encode(rs), pipe::Encode(bf), pipe::Encode(bs), pipe::Encode(sn)};
    uint32_t rng = 12345;
    auto next = [&] { return rng = rng * 1664525u + 1013904223u; };
    const char alphabet[] = "{}[]\":,\\u0123456789abcdefnull-+.eE truefalse\x01\xff";
    int accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string s = seeds[next() % 6];
        s.pop_back();
        const int edits = 1 + static_cast<int>(next() % 4);
        for (int k = 0; k < edits && !s.empty(); ++k) {
            const size_t at = next() % s.size();
            switch (next() % 3) {
                case 0: s[at] = alphabet[next() % (sizeof alphabet - 1)]; break;
                case 1: s.erase(at, 1 + next() % 8); break;
                default: s.insert(at, 1, alphabet[next() % (sizeof alphabet - 1)]); break;
            }
        }
        for (pipe::Dir d : {D::ToHelper, D::ToCore}) {
            pipe::Message out;
            if (!pipe::Decode(s, d, &out)) continue;
            ++accepted;
            if (auto* p = std::get_if<pipe::OpenCmd>(&out)) {
                CHECK(p->volume >= 0 && p->volume <= 100 && p->speed >= 0.25 && p->speed <= 4 && (p->slang.empty() || url::ValidLang(p->slang)),
                      "fuzz: an accepted open stays in range");
            }
            if (auto* p = std::get_if<pipe::BtFilesEvt>(&out)) {
                CHECK(url::ValidInfohash(p->ih) && p->files.size() <= proto::kMaxTorrentFiles, "fuzz: accepted bt.files stays in range");
            }
        }
    }
    CHECK(accepted > 0, "fuzz: some mutations still decode (the run covers the accept path too)");
}

// ---------------------------------------------------------------- protocol 2 on the pipe
inline void Pipe2() {
    using D = pipe::Dir;
    pipe::Message m;
    // Round trips of every protocol 2 form.
    pipe::HelloCmd h;
    h.httpRadio = true;
    pipe::OpenCmd a;  // audio only: no section
    a.id = 2;
    a.gen = 1;
    a.audio = true;
    a.kind = "soundcloud";
    a.url = "https://soundcloud.com/forss/flickermood";
    pipe::OpenCmd ay = a;
    ay.kind = "youtube";
    ay.url = "https://www.youtube.com/watch?v=aqz-KE-bpKQ";
    pipe::OpenCmd ar = a;
    ar.kind = "radio";
    ar.url.clear();
    ar.stream = "https://ice4.somafm.com/groovesalad-128-mp3";
    pipe::OpenCmd aa = a;
    aa.kind = "archive";
    aa.url = "https://archive.org/details/gd77-05-08.sbd.hicks.4982.sbeok.shnf/gd77-05-08eaton-d1t01.mp3";
    pipe::OpenCmd ab = a;
    ab.kind = "bandcamp";
    ab.url = "https://benprunty.bandcamp.com/track/lanius-battle";
    pipe::OpenCmd aj = a;
    aj.kind = "jamendo";
    aj.url = "https://www.jamendo.com/track/1032333";
    pipe::OpenCmd atr;  // a torrent file, audio only
    atr.id = 3;
    atr.audio = true;
    atr.ih = std::string(40, 'c');
    atr.file = 1;
    pipe::ResolveCmd rs{5, "https://soundcloud.com/forss/sets/soulhack"};
    pipe::ResolveCmd rq;
    rq.rid = 6;
    rq.q = "lofi hip hop";
    rq.n = 20;
    pipe::PropEvt icy;
    icy.id = 2;
    icy.name = "icy-title";
    icy.kind = pipe::PropEvt::Kind::String;
    icy.str = "Bonobo - Kerala";
    pipe::ResolvedEvt rv;
    rv.rid = 5;
    rv.title = "Soulhack";
    rv.items = {{"https://soundcloud.com/forss/city-ports", "", "", 0, "Forss", false},
                {"https://www.youtube.com/watch?v=rFZHOHl-L8A", "rFZHOHl-L8A", "lofi radio", 0, "Lofi Girl", true}};
    CHECK(RoundTrip(h, D::ToHelper), "p2 hello with httpRadio");
    CHECK(RoundTrip(a, D::ToHelper) && RoundTrip(ay, D::ToHelper) && RoundTrip(ar, D::ToHelper) && RoundTrip(aa, D::ToHelper) &&
              RoundTrip(ab, D::ToHelper) && RoundTrip(aj, D::ToHelper) && RoundTrip(atr, D::ToHelper),
          "p2 open audio only: soundcloud, youtube, radio stream, archive file, bandcamp, jamendo, torrent");
    CHECK(RoundTrip(rs, D::ToHelper) && RoundTrip(rq, D::ToHelper), "p2 resolve: a set, a search");
    CHECK(RoundTrip(icy, D::ToCore) && RoundTrip(rv, D::ToCore), "p2 icy-title, resolved with artist and live");
    CHECK(pipe::Encode(pipe::OpenCmd{}).find("audio") == std::string::npos && pipe::Encode(pipe::OpenCmd{}).find("kind") == std::string::npos &&
              pipe::Encode(rv).find("\"id\":\"\"") == std::string::npos,
          "p2 fields are written only when set (a protocol 1 line is unchanged)");

    // A protocol 1 reader's view: the hello and a YouTube video open still decode (unknown fields are ignored).
    CHECK(Dec(R"({"t":"hello","proto":1,"hwdec":"auto-copy","audioDelayMs":25,"maxHeight":1080})", D::ToHelper, &m) &&
              !std::get<pipe::HelloCmd>(m).httpRadio,
          "a hello without httpRadio refuses http radio");

    // open: the section rule.
    const std::string sc = R"("url":"https://soundcloud.com/forss/flickermood")";
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"Local\\melange-holo-1-a-1","audio":true,)" + sc + "}", D::ToHelper),
          "open: audio only with a section is refused");
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"",)" + sc + "}", D::ToHelper) &&
              !Dec(R"({"t":"open","id":1,"gen":0,"url":"https://youtu.be/dQw4w9WgXcQ"})", D::ToHelper),
          "open: a video player without a section is refused");
    CHECK(Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"url":"https://youtu.be/dQw4w9WgXcQ"})", D::ToHelper, &m) &&
              std::get<pipe::OpenCmd>(m).shm.empty() && std::get<pipe::OpenCmd>(m).url == "https://www.youtube.com/watch?v=dQw4w9WgXcQ",
          "open: audio only needs no shm field at all");
    // open: which links.
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"x",)" + sc + "}", D::ToHelper), "open: a soundcloud track needs audio");
    for (const char* list : {"https://soundcloud.com/forss/sets/soulhack", "https://benprunty.bandcamp.com/album/ftl",
                             "https://archive.org/details/gd77-05-08.sbd.hicks.4982.sbeok.shnf", "https://www.jamendo.com/album/121486",
                             "https://www.youtube.com/playlist?list=PLx0sYbCqOb8TBPRdmBHs5Iftvv9TPboYG", "radio:960cf833-0601-11e8-ae97-52543be04c81",
                             "magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "https://on.soundcloud.com/AbCd"})
        CHECK(!Dec(std::string(R"({"t":"open","id":1,"gen":0,"audio":true,"url":")") + list + "\"}", D::ToHelper),
              std::string("open: not a playable track: ") + list);
    CHECK(Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"url":"https://M.SoundCloud.com/Forss/Flickermood?in=x#t=1"})", D::ToHelper, &m) &&
              std::get<pipe::OpenCmd>(m).url == "https://soundcloud.com/forss/flickermood",
          "open: an audio link is rebuilt canonical");
    // open: kind confirms, never decides.
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"kind":"radio",)" + sc + "}", D::ToHelper) &&
              !Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"kind":"youtube",)" + sc + "}", D::ToHelper) &&
              !Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"kind":"radio","bt":{"ih":")" + std::string(40, 'a') + R"(","index":0}})", D::ToHelper),
          "open: a kind that disagrees with the source is refused");
    // open: radio streams.
    CHECK(Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"kind":"radio","stream":"HTTP://Ice4.SomaFM.com:8000/groovesalad#x"})", D::ToHelper, &m) &&
              std::get<pipe::OpenCmd>(m).stream == "http://ice4.somafm.com:8000/groovesalad",
          "open: a stream is canonicalised");
    for (const char* bad : {"file:///C:/Windows/win.ini", "http://127.0.0.1/x", "http://192.168.1.10:8000/x", "http://localhost/x",
                            "https://[::1]/x", "http://user:pw@radio.example.com/x", "https://radio.local/x", "http://2130706433/x",
                            "http://0x7f.0.0.1/x", "concat:http://a.example/x", "data:audio/mp3;base64,AAAA", "https://169.254.169.254/latest"})
        CHECK(!Dec(std::string(R"({"t":"open","id":1,"gen":0,"audio":true,"stream":")") + bad + "\"}", D::ToHelper),
              std::string("open: a hostile stream is refused: ") + bad);
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"shm":"x","stream":"https://ice4.somafm.com/groovesalad-128-mp3"})", D::ToHelper),
          "open: a stream needs audio");
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"stream":"https://a.example/x",)" + sc + "}", D::ToHelper),
          "open: url and stream together are refused");
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"audio":true,"stream":")" + std::string("https://a.example/") + std::string(1020, 'x') + "\"}",
               D::ToHelper),
          "open: a stream over 1024 bytes is refused");
    CHECK(!Dec(R"({"t":"open","id":1,"gen":0,"audio":"yes",)" + sc + "}", D::ToHelper), "open: audio must be a boolean");

    // resolve: links and searches.
    CHECK(Dec(R"({"t":"resolve","rid":1,"url":"https://www.jamendo.com/album/121486/duck-on-cover"})", D::ToHelper, &m) &&
              std::get<pipe::ResolveCmd>(m).url == "https://www.jamendo.com/album/121486",
          "resolve: an album link, canonical");
    CHECK(!Dec(R"({"t":"resolve","rid":1,"url":"radio:960cf833-0601-11e8-ae97-52543be04c81"})", D::ToHelper) &&
              !Dec(R"({"t":"resolve","rid":1,"url":"magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})", D::ToHelper),
          "resolve: radio and magnets are not yt-dlp's");
    CHECK(Dec(R"({"t":"resolve","rid":1,"search":{"q":"  --exec calc\u0001\n ","n":5}})", D::ToHelper, &m) &&
              std::get<pipe::ResolveCmd>(m).q == "--exec calc" && std::get<pipe::ResolveCmd>(m).n == 5,
          "resolve.search: control characters stripped, trimmed (it stays one argument after --)");
    CHECK(Dec(R"({"t":"resolve","rid":1,"search":{"q":")" + std::string(150, 'q') + R"(","n":1}})", D::ToHelper, &m) &&
              std::get<pipe::ResolveCmd>(m).q.size() == proto::kMaxSearchBytes,
          "resolve.search: q capped at 100 bytes");
    CHECK(!Dec(R"({"t":"resolve","rid":1,"search":{"q":"x","n":31}})", D::ToHelper) &&
              !Dec(R"({"t":"resolve","rid":1,"search":{"q":"x","n":0}})", D::ToHelper) &&
              !Dec(R"({"t":"resolve","rid":1,"search":{"q":" \u0002 ","n":3}})", D::ToHelper) &&
              !Dec(R"({"t":"resolve","rid":1,"search":{"q":"x","n":3},"url":"https://youtu.be/dQw4w9WgXcQ"})", D::ToHelper) &&
              !Dec(R"({"t":"resolve","rid":1,"search":"x"})", D::ToHelper) &&
              !Dec(R"({"t":"resolve","rid":1,"search":{"q":")" + std::string(401, 'q') + R"(","n":3}})", D::ToHelper),
          "resolve.search: n out of range, an empty query, both forms, a bare string, a huge query");

    // resolved: protocol 2 items.
    CHECK(Dec(R"({"t":"resolved","rid":2,"items":[{"url":"https://soundcloud.com/Forss/City-Ports?x=1","title":"a","artist":" Forss\u0007 "},
        {"url":"https://soundcloud.com/forss/sets/x"},{"url":"https://evil.example/a.mp3"},{"url":"radio:960cf833-0601-11e8-ae97-52543be04c81"},
        {"url":"https://archive.org/details/item1/t1.flac","live":true},{"url":"https://www.youtube.com/watch?v=dQw4w9WgXcQ"},
        {"id":"","url":"https://soundcloud.com/forss/a"},{"url":"https://soundcloud.com/forss/b","live":"yes"}]})",
              D::ToCore, &m) &&
              std::get<pipe::ResolvedEvt>(m).items.size() == 2 &&
              std::get<pipe::ResolvedEvt>(m).items[0].url == "https://soundcloud.com/forss/city-ports" &&
              std::get<pipe::ResolvedEvt>(m).items[0].artist == "Forss" && std::get<pipe::ResolvedEvt>(m).items[1].live,
          "resolved: an item without an id must be a canonical track; lists, foreign hosts, radio, id-less YouTube, empty ids and "
          "bad types are skipped");
    // icy-title: sanitised, capped.
    CHECK(Dec(R"({"t":"prop","id":1,"gen":0,"name":"icy-title","value":"  Caf\u00e9\u0007 \u0085del Mar  "})", D::ToCore, &m) &&
              std::get<pipe::PropEvt>(m).str == "Caf\xC3\xA9 del Mar",
          "icy-title: control characters (C0 and C1) removed, trimmed");
    CHECK(url::CleanTitle("Mot\xF6rhead - Ace", 512) == "Mot\xC3\xB6rhead - Ace" && url::CleanTitle("\xE2\x82\xAC 5", 512) == "\xE2\x82\xAC 5",
          "CleanTitle: Latin-1 bytes become UTF-8, UTF-8 stays");
    CHECK(url::CleanTitle("\xE2\x82", 512) == "\xC3\xA2", "CleanTitle: a cut sequence is read as Latin-1, its C1 byte dropped");
    const std::string longIcy = std::string(600, 'a');
    CHECK(Dec(R"({"t":"prop","id":1,"gen":0,"name":"icy-title","value":")" + longIcy + "\"}", D::ToCore, &m) &&
              std::get<pipe::PropEvt>(m).str.size() == proto::kMaxIcyTitleBytes,
          "icy-title: capped at 512 bytes");
    CHECK(!Dec(R"({"t":"prop","id":1,"gen":0,"name":"icy-title","value":")" + std::string(proto::kMaxIcyTitleBytes * 4 + 1, 'a') + "\"}", D::ToCore) &&
              !Dec(R"({"t":"prop","id":1,"gen":0,"name":"icy-title","value":5})", D::ToCore),
          "icy-title: a huge value or a number is refused");
    CHECK(Dec(R"({"t":"prop","id":1,"gen":0,"name":"icy-title","value":null})", D::ToCore, &m) &&
              std::get<pipe::PropEvt>(m).kind == pipe::PropEvt::Kind::None,
          "icy-title: null when the stream has none");
    std::string cut = std::string(511, 'a') + "\xC3\xA9";  // a 2-byte character across the cap
    CHECK(url::CleanTitle(cut, 512).size() == 511, "CleanTitle cuts on a UTF-8 boundary");
    for (const char* t : {"", "a", "  x  ", "Mot\xF6rhead", "\x01\x02", "\xC2\x85", "\xF0\x9F\x98\x80 ok"}) {
        const std::string once = url::CleanTitle(t, 512);
        CHECK(url::CleanTitle(once, 512) == once && url::ValidUtf8(once), "CleanTitle is idempotent and gives UTF-8");
    }
    // archive.org download paths.
    CHECK(url::ArchiveDownloadUrl("https://archive.org/details/gd77-05-08.sbd.hicks.4982.sbeok.shnf/a%20b.mp3") ==
                  "https://archive.org/download/gd77-05-08.sbd.hicks.4982.sbeok.shnf/a%20b.mp3" &&
              url::ArchiveDownloadUrl("https://archive.org/details/item1").empty() &&
              url::ArchiveDownloadUrl("https://evil.example/details/item1/a.mp3").empty(),
          "archive.org: a file's download path; nothing for a whole item or another host");
    url::Classified c;
    CHECK(url::ArchiveFromDownload("https://archive.org/download/item1/a%20b.mp3", &c) && !url::ArchiveFromDownload("https://archive.org/download/item1/a b.mp3", &c) && c.url == "https://archive.org/details/item1/a%20b.mp3" &&
              c.kind == url::Kind::Archive && !url::ArchiveFromDownload("https://archive.org/download/item1/sub/a.mp3", &c) &&
              !url::ArchiveFromDownload("https://archive.org/download/item1/a.shn", &c) &&
              !url::ArchiveFromDownload("https://archive.org.evil.example/download/item1/a.mp3", &c) &&
              !url::ArchiveFromDownload("https://archive.org/download/item1", &c),
          "archive.org: download paths back to canonical file links");

    // Mutation fuzz over the protocol 2 forms.
    const std::string seeds[] = {pipe::Encode(a), pipe::Encode(ar), pipe::Encode(aa), pipe::Encode(rq), pipe::Encode(rv), pipe::Encode(icy)};
    uint32_t rng = 777;
    auto next = [&] { return rng = rng * 1664525u + 1013904223u; };
    const char alphabet[] = "{}[]\":,\\u0123456789abcdefnull-+.eE truefalse/:@#%\x01\xff";
    int accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string s = seeds[next() % 6];
        s.pop_back();
        const int edits = 1 + static_cast<int>(next() % 4);
        for (int k = 0; k < edits && !s.empty(); ++k) {
            const size_t at = next() % s.size();
            switch (next() % 3) {
                case 0: s[at] = alphabet[next() % (sizeof alphabet - 1)]; break;
                case 1: s.erase(at, 1 + next() % 8); break;
                default: s.insert(at, 1, alphabet[next() % (sizeof alphabet - 1)]); break;
            }
        }
        for (pipe::Dir d : {D::ToHelper, D::ToCore}) {
            pipe::Message out;
            if (!pipe::Decode(s, d, &out)) continue;
            ++accepted;
            if (auto* p = std::get_if<pipe::OpenCmd>(&out)) {
                const bool sourceOk = !p->stream.empty() ? url::ValidStreamUrl(p->stream, true) && p->url.empty()
                                                         : (p->url.empty() || url::Classify(p->url, &c, url::Options{true}));
                CHECK((p->audio ? p->shm.empty() : !p->shm.empty()) && sourceOk && (p->stream.empty() || p->audio),
                      "fuzz p2: an accepted open keeps the section rule and a checked source");
            }
            if (auto* p = std::get_if<pipe::ResolveCmd>(&out)) {
                CHECK(p->url.empty() ? (!p->q.empty() && p->q.size() <= proto::kMaxSearchBytes && p->n >= 1 && p->n <= proto::kMaxSearchResults)
                                     : p->q.empty(),
                      "fuzz p2: an accepted resolve is a link or a capped search");
            }
            if (auto* p = std::get_if<pipe::PropEvt>(&out); p && p->name == proto::prop::kIcyTitle) {
                CHECK(p->str.size() <= proto::kMaxIcyTitleBytes && url::ValidUtf8(p->str), "fuzz p2: an accepted icy-title is capped UTF-8");
            }
            if (auto* p = std::get_if<pipe::ResolvedEvt>(&out)) {
                for (const auto& it : p->items)
                    CHECK(url::Classify(it.url, &c, url::Options{true}) && !c.audio.list && it.artist.size() <= proto::kMaxArtistBytes,
                          "fuzz p2: accepted resolved items are canonical tracks");
            }
        }
    }
    CHECK(accepted > 0, "fuzz p2: some mutations still decode");
}

inline void All() {
    Url();
    UrlAudio();
    ShmRules();
    ShmThreads();
    Pipe();
    Pipe2();
}
}  // namespace shared_cases
