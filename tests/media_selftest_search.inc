// media_selftest cases for wum.media.search (Melange 0.18.0, src/media/search_logic.h): the argument rules, the archive.org
// query sanitiser, the per-mod limiter and the parsers on canned Radio Browser, archive.org and Jamendo answers, hostile
// bodies included (deep nesting, a 2 MB body, bad UTF-8, wrong types). Included at file scope; defines search_cases::Run().
#include "media/search_logic.h"
#include "netfeed/decode.h"

namespace search_cases {
namespace sr = melange::media::search;
namespace nd = melange::netfeed::decode;
using melange::media::url::Classify;
using melange::media::url::Options;
using melange::media::url::Classified;

inline bool Dec(const std::string& body, nd::Decoded* d) {
    std::string why;
    return nd::DecodeJson(body, d, &why);
}

inline std::string Station(const std::string& uuid, const std::string& name, const std::string& url, int ok = 1) {
    return std::string("{\"stationuuid\":\"") + uuid + "\",\"name\":\"" + name + "\",\"url_resolved\":\"" + url + "\",\"url\":\"" + url +
           "\",\"tags\":\"jazz,smooth\",\"country\":\"Germany\",\"codec\":\"MP3\",\"bitrate\":128,\"lastcheckok\":" + std::to_string(ok) + "}";
}
inline std::string Uuid(int n) {
    char b[40];
    snprintf(b, sizeof b, "%08x-0601-11e8-ae97-52543be04c81", 0x9617a958u + static_cast<unsigned>(n));
    return b;
}

inline void Sanitiser() {
    CHECK(sr::SanitizeArchiveQuery("grateful dead 1977") == "grateful dead 1977", "search: a plain query is kept");
    CHECK(sr::SanitizeArchiveQuery("  grateful   dead\t1977 \n") == "grateful dead 1977", "search: whitespace collapses");
    CHECK(sr::SanitizeArchiveQuery("a (b) \"c\" d:e f* g? h\\i") == "a b c d e f g h i", "search: ( ) \" : * ? \\ become spaces");
    CHECK(sr::SanitizeArchiveQuery("dead AND jazz OR blues NOT rock") == "dead jazz blues rock", "search: AND, OR and NOT are removed");
    CHECK(sr::SanitizeArchiveQuery("dead and Or not blues") == "dead blues", "search: the operators in any case");
    CHECK(sr::SanitizeArchiveQuery("dead TO jazz") == "dead jazz", "search: TO (a range operator) is removed");
    CHECK(sr::SanitizeArchiveQuery("-bad +good ~fuzzy^2 !x [a] {b} a/b a&&b c||d <e> f;g") == "bad good fuzzy 2 x a b a b a b c d e f g",
          "search: Lucene syntax characters and a leading minus go");
    CHECK(sr::SanitizeArchiveQuery("rock-n-roll") == "rock-n-roll", "search: an inner hyphen stays");
    CHECK(sr::SanitizeArchiveQuery("AND OR NOT") == "", "search: only operators leaves nothing");
    CHECK(sr::SanitizeArchiveQuery("()\"\":::***") == "", "search: only syntax leaves nothing");
    CHECK(sr::SanitizeArchiveQuery("") == "", "search: empty");
    CHECK(sr::SanitizeArchiveQuery(std::string("a\x01\x02" "b\x7f" "c")) == "abc", "search: control characters are removed");
    CHECK(sr::SanitizeArchiveQuery("caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac") == "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac", "search: UTF-8 is kept");
    const std::string repaired = sr::SanitizeArchiveQuery("a\xff" "b");
    CHECK(repaired.find('\xff') == std::string::npos && !repaired.empty(), "search: a stray byte is repaired, not passed on");
    const std::string longq = sr::SanitizeArchiveQuery(std::string(500, 'x') + " tail");
    CHECK(longq.size() <= 100, "search: the query is cut to 100 bytes");
    std::string cjk;
    for (int i = 0; i < 80; ++i) cjk += "\xe6\x97\xa5";
    const std::string cut = sr::SanitizeArchiveQuery(cjk);
    CHECK(cut.size() <= 100 && cut.size() % 3 == 0 && melange::media::url::ValidUtf8(cut), "search: the cut is on a character boundary");
    CHECK(sr::ArchiveQuery("grateful dead 1977") ==
              "(grateful AND dead AND 1977) AND (mediatype:audio OR mediatype:etree) AND collection:(etree OR netlabels OR opensource_audio OR audio_music)",
          "search: the fixed archive template");
    CHECK(sr::ArchiveQuery("x) OR (collection:secret") == "(x AND collection AND secret) AND (mediatype:audio OR mediatype:etree) AND collection:(etree OR netlabels OR opensource_audio OR audio_music)",
          "search: an injected clause cannot leave the template");
    CHECK(sr::ArchiveQuery("AND").empty(), "search: an empty sanitised query gives no template");
    for (const char* hostile : {"a\" OR 1=1", "mediatype:video", "title:(x)", "*:*", "x\\\" y", "a AND NOT b"}) {
        const std::string q = sr::ArchiveQuery(hostile);
        if (q.empty()) continue;  // nothing left: no search at all
        const std::string inner = q.substr(1, q.find(") AND (mediatype:audio") - 1);
        CHECK(inner.find_first_of("()\":*?\\") == std::string::npos, std::string("search: no syntax survives in: ") + hostile);
    }
}

inline void Spec() {
    auto spec = [](sr::Source s, const char* q, const char* tag = "", const char* uuid = "", int limit = 20, int offset = 0) {
        sr::Spec x;
        x.source = s;
        x.q = q;
        x.tag = tag;
        x.uuid = uuid;
        x.limit = limit;
        x.offset = offset;
        return x;
    };
    using S = sr::Source;
    CHECK(!sr::CheckSpec(spec(S::YouTube, "lofi hip hop")), "spec: a youtube query");
    CHECK(sr::CheckSpec(spec(S::YouTube, "")), "spec: youtube needs a query");
    CHECK(sr::CheckSpec(spec(S::YouTube, "x", "", "", 20, 5)), "spec: youtube has no offset");
    CHECK(!sr::CheckSpec(spec(S::Radio, "", "jazz")), "spec: a radio tag alone");
    CHECK(!sr::CheckSpec(spec(S::Radio, "bayern", "")), "spec: a radio name alone");
    CHECK(sr::CheckSpec(spec(S::Radio, "", "")), "spec: radio needs a name or a tag");
    CHECK(sr::CheckSpec(spec(S::Radio, "", "Jazz")), "spec: a tag is lowercase");
    CHECK(sr::CheckSpec(spec(S::Radio, "", "jazz;rm")), "spec: a tag has no punctuation");
    CHECK(sr::CheckSpec(spec(S::Radio, "", std::string(33, 'a').c_str())), "spec: a tag is at most 32");
    CHECK(!sr::CheckSpec(spec(S::Radio, "", "drum & bass")), "spec: & and a space are allowed in a tag");
    CHECK(!sr::CheckSpec(spec(S::Radio, "", "", Uuid(0).c_str())), "spec: a station uuid lookup");
    CHECK(sr::CheckSpec(spec(S::Radio, "", "", "not-a-uuid")), "spec: a bad uuid");
    CHECK(sr::CheckSpec(spec(S::Radio, "x", "", Uuid(0).c_str())), "spec: a uuid lookup has no q");
    CHECK(!sr::CheckSpec(spec(S::Archive, "grateful dead 1977")), "spec: an archive query");
    CHECK(sr::CheckSpec(spec(S::Archive, "AND OR")), "spec: an archive query that sanitises to nothing");
    CHECK(sr::CheckSpec(spec(S::Archive, "x", "jazz")), "spec: archive has no tag");
    CHECK(!sr::CheckSpec(spec(S::Jamendo, "x", "", "", 30, 90)), "spec: a jamendo query at the limits");
    CHECK(sr::CheckSpec(spec(S::Jamendo, "x", "", "", 31)), "spec: limit 31");
    CHECK(sr::CheckSpec(spec(S::Jamendo, "x", "", "", 0)), "spec: limit 0");
    CHECK(sr::CheckSpec(spec(S::Jamendo, "x", "", "", 20, -1)), "spec: a negative offset");
    CHECK(sr::CheckSpec(spec(S::Jamendo, std::string(101, 'x').c_str())), "spec: q over 100 bytes");
    sr::Source out;
    CHECK(sr::ParseSource("radio", &out) && out == S::Radio && sr::ParseSource("youtube", &out) && sr::ParseSource("archive", &out) &&
              sr::ParseSource("jamendo", &out),
          "spec: the four sources");
    CHECK(!sr::ParseSource("spotify", &out) && !sr::ParseSource("", &out) && !sr::ParseSource("Radio", &out), "spec: nothing else");
}

inline void Limits() {
    sr::Limiter l;
    using S = sr::Source;
    CHECK(!l.Admit("m", S::Radio, 1000), "limiter: the first search");
    CHECK(std::string(l.Admit("m", S::Radio, 1500)) == "rate", "limiter: the same source within a second is rate");
    CHECK(!l.Admit("m", S::Archive, 1500), "limiter: another source is not");
    CHECK(std::string(l.Admit("m", S::YouTube, 1600)) == "busy", "limiter: a third in flight is busy");
    CHECK(!l.Admit("other", S::Radio, 1600), "limiter: another mod has its own limits");
    l.Done("m");
    CHECK(l.InFlight("m") == 1, "limiter: Done frees a slot");
    CHECK(std::string(l.Admit("m", S::Radio, 1900)) == "rate", "limiter: still within the second");
    CHECK(!l.Admit("m", S::Radio, 2000), "limiter: a second later it is fine");
    l.Done("m");
    l.Done("m");
    l.Done("m");
    CHECK(l.InFlight("m") == 0, "limiter: Done never goes below zero");
}

inline void Radio() {
    std::string body = "[" + Station(Uuid(1), "Jazz FM", "https://stream.example.org/jazz") + "," + Station(Uuid(2), "Plain http", "http://radio.example.net:8000/live") +
                       "," + Station(Uuid(3), "Broken", "https://stream.example.org/b", 0) + "," +
                       Station(Uuid(4), "Local", "http://127.0.0.1/x") + "," + Station(Uuid(5), "Private", "http://192.168.1.5/x") + "," +
                       Station("NOT-A-UUID", "Bad id", "https://stream.example.org/z") + "," + Station(Uuid(1), "Duplicate", "https://stream.example.org/jazz") +
                       "," + Station(Uuid(6), "", "https://stream.example.org/noname") + ",42,null,{\"x\":1}]";
    nd::Decoded d;
    CHECK(Dec(body, &d), "radio: the canned answer decodes");
    sr::Page p = sr::ParseRadio(d.tree, 20, true);
    CHECK(p.items.size() == 2, "radio: only the playable, distinct, named stations are kept (" + std::to_string(p.items.size()) + ")");
    if (p.items.size() == 2) {
        CHECK(p.items[0].url == "radio:" + Uuid(1) && p.items[0].kind == "radio" && p.items[0].title == "Jazz FM" && p.items[0].live, "radio: the first item");
        CHECK(p.items[0].tags == "jazz,smooth" && p.items[0].country == "Germany" && p.items[0].codec == "MP3" && p.items[0].bitrate == 128, "radio: its fields");
        Classified c;
        CHECK(Classify(p.items[1].url, &c, Options{true}) && c.kind == melange::media::url::Kind::Radio, "radio: every url classifies as radio");
    }
    CHECK(sr::ParseRadio(d.tree, 20, false).items.size() == 1, "radio: plain http is dropped when AllowHttpRadio=0");
    CHECK(!p.next, "radio: fewer items than the limit means no next page");
    CHECK(sr::ParseRadio(d.tree, 2, true).next, "radio: as many items as the limit means a next page");

    // the station lookup
    nd::Decoded one;
    Dec("[" + Station(Uuid(7), "X", "https://stream.example.org/x") + "]", &one);
    CHECK(sr::ParseStationStream(one.tree, Uuid(7)) == "https://stream.example.org/x", "station: its stream URL");
    CHECK(sr::ParseStationStream(one.tree, Uuid(8)).empty(), "station: another uuid finds nothing");
    nd::Decoded broken;
    Dec("[" + Station(Uuid(7), "X", "https://stream.example.org/x", 0) + "]", &broken);
    CHECK(sr::ParseStationStream(broken.tree, Uuid(7)).empty(), "station: a broken station has no stream");
    nd::Decoded noResolved;
    Dec("[{\"stationuuid\":\"" + Uuid(9) + "\",\"url_resolved\":\"\",\"url\":\"https://stream.example.org/u\"}]", &noResolved);
    CHECK(sr::ParseStationStream(noResolved.tree, Uuid(9)) == "https://stream.example.org/u", "station: falls back to url");

    // 40 stations: at most 30 items
    std::string many = "[";
    for (int i = 0; i < 40; ++i) many += (i ? "," : "") + Station(Uuid(100 + i), "S" + std::to_string(i), "https://stream.example.org/" + std::to_string(i));
    many += "]";
    nd::Decoded m;
    Dec(many, &m);
    CHECK(sr::ParseRadio(m.tree, 30, true).items.size() == 30, "radio: at most 30 items");

    // long and dirty strings
    const std::string longName(1000, 'n'), longTags(1000, 't');
    nd::Decoded dirty;
    Dec("[{\"stationuuid\":\"" + Uuid(1) + "\",\"name\":\"" + longName + "\",\"tags\":\"" + longTags + "\",\"url_resolved\":\"https://stream.example.org/a\"}," +
            "{\"stationuuid\":\"" + Uuid(2) + "\",\"name\":\"Ctl\\u0001\\u0007 \\u0085name\",\"url_resolved\":\"https://stream.example.org/b\"}]",
        &dirty);
    sr::Page dp = sr::ParseRadio(dirty.tree, 20, true);
    CHECK(dp.items.size() == 2 && dp.items[0].title.size() == 200 && dp.items[0].tags.size() == 120, "radio: title 200 bytes, tags 120");
    CHECK(dp.items.size() == 2 && dp.items[1].title == "Ctl name", "radio: control characters removed");
}

inline void Archive() {
    const std::string body =
        R"({"responseHeader":{"status":0},"response":{"numFound":120,"start":0,"docs":[)"
        R"({"identifier":"gd77-05-08.sbd.hicks.4982.sbeok.shnf","title":"Grateful Dead Live at Barton Hall 1977-05-08","creator":"Grateful Dead","collection":["etree","GratefulDead"],"licenseurl":"http://creativecommons.org/licenses/by-nc-sa/3.0/"},)"
        R"({"identifier":"gd1977-06-09","title":["A Title In A List"],"creator":["Grateful Dead","Other"],"collection":"etree"},)"
        R"({"identifier":"../../evil","title":"path escape"},)"
        R"({"identifier":"has space","title":"space"},)"
        R"({"identifier":"gd77-05-08.sbd.hicks.4982.sbeok.shnf","title":"duplicate"},)"
        R"({"title":"no id"}, 7, null, [1,2])"
        R"(]}})";
    nd::Decoded d;
    CHECK(Dec(body, &d), "archive: the canned answer decodes");
    sr::Page p = sr::ParseArchive(d.tree, 20, 0);
    CHECK(p.items.size() == 2, "archive: only the valid, distinct identifiers are kept (" + std::to_string(p.items.size()) + ")");
    if (p.items.size() == 2) {
        CHECK(p.items[0].url == "https://archive.org/details/gd77-05-08.sbd.hicks.4982.sbeok.shnf" && p.items[0].kind == "archive", "archive: the item url");
        CHECK(p.items[0].artist == "Grateful Dead" && p.items[0].tags == "etree, GratefulDead" && p.items[0].licence.find("creativecommons") != std::string::npos,
              "archive: creator, collections and licence");
        CHECK(p.items[1].title == "A Title In A List" && p.items[1].artist == "Grateful Dead", "archive: a list title and creator use the first entry");
        Classified c;
        CHECK(Classify(p.items[0].url, &c, Options{true}) && c.kind == melange::media::url::Kind::Archive, "archive: ids classify as archive");
    }
    CHECK(p.next, "archive: 120 found, 20 shown: a next page");
    CHECK(!sr::ParseArchive(d.tree, 20, 100).next, "archive: the last page has no next");
    nd::Decoded empty;
    Dec(R"({"response":{"numFound":0,"docs":[]}})", &empty);
    CHECK(sr::ParseArchive(empty.tree, 20, 0).items.empty(), "archive: no docs");
}

inline void Jamendo() {
    const std::string body =
        R"({"headers":{"status":"success","code":0,"results_count":3},"results":[)"
        R"({"id":"1234","name":"Track One","duration":215,"artist_name":"The Band","license_ccurl":"http://creativecommons.org/licenses/by/3.0/","musicinfo":{"tags":{"genres":["rock","pop"]}}},)"
        R"({"id":99,"name":"Two","duration":"61"},)"
        R"({"id":"x","name":"bad id"},{"id":0,"name":"zero"},{"name":"none"}, 5, "s"]})";
    nd::Decoded d;
    CHECK(Dec(body, &d), "jamendo: the canned answer decodes");
    sr::Page p = sr::ParseJamendo(d.tree, 20);
    CHECK(p.items.size() == 2, "jamendo: only valid ids are kept (" + std::to_string(p.items.size()) + ")");
    if (p.items.size() == 2) {
        CHECK(p.items[0].url == "https://www.jamendo.com/track/1234" && p.items[0].artist == "The Band" && p.items[0].durationMs == 215000 &&
                  p.items[0].tags == "rock, pop",
              "jamendo: the first item");
        CHECK(p.items[1].url == "https://www.jamendo.com/track/99" && p.items[1].durationMs == 61000, "jamendo: a string id and duration");
    }
    nd::Decoded failed;
    Dec(R"({"headers":{"status":"failed","code":5,"error_message":"x"},"results":[{"id":1,"name":"a"}]})", &failed);
    CHECK(sr::ParseJamendo(failed.tree, 20).items.empty(), "jamendo: a failed status gives nothing");
}

inline void YouTube() {
    std::vector<sr::YtRow> rows = {{"https://www.youtube.com/watch?v=dQw4w9WgXcQ", "Never Gonna", "Rick", 212, false},
                                   {"https://youtu.be/aaaaaaaaaaa", "", "", 0, true},
                                   {"https://evil.example/watch?v=bbbbbbbbbbb", "evil", "", 1, false},
                                   {"https://www.youtube.com/playlist?list=PL0123456789ab", "list", "", 1, false},
                                   {"https://www.youtube.com/watch?v=dQw4w9WgXcQ", "dup", "", 1, false}};
    const sr::Page p = sr::FromYoutube(rows);
    CHECK(p.items.size() == 2, "youtube: foreign urls, playlists and duplicates are dropped (" + std::to_string(p.items.size()) + ")");
    if (p.items.size() == 2) {
        CHECK(p.items[0].url == "https://www.youtube.com/watch?v=dQw4w9WgXcQ" && p.items[0].durationMs == 212000 && p.items[0].artist == "Rick", "youtube: the first item");
        CHECK(p.items[1].title == "aaaaaaaaaaa" && p.items[1].live, "youtube: an empty title falls back to the id; live is kept");
    }
    std::vector<sr::YtRow> big;
    for (int i = 0; i < 50; ++i) {
        char id[16];
        snprintf(id, sizeof id, "%011d", i);
        big.push_back({std::string("https://www.youtube.com/watch?v=") + id, "t", "", 1, false});
    }
    CHECK(sr::FromYoutube(big).items.size() == 30, "youtube: at most 30 items");
}

inline void Errors() {
    CHECK(std::string(sr::MapNetError("timeout")) == "timeout" && std::string(sr::MapNetError("rate")) == "rate" && std::string(sr::MapNetError("blocked")) == "rate",
          "errors: timeout and rate");
    for (const char* e : {"network", "status", "size", "decode", "nonsense"})
        CHECK(std::string(sr::MapNetError(e)) == "network", std::string("errors: ") + e + " is network");
    CHECK(std::string(sr::MapNetRefusal("needs-key")) == "no-key" && std::string(sr::MapNetRefusal("disabled")) == "disabled" &&
              std::string(sr::MapNetRefusal("busy")) == "busy" && std::string(sr::MapNetRefusal("unavailable")) == "unavailable" &&
              std::string(sr::MapNetRefusal("query")) == "invalid",
          "errors: the refusals of FetchInternal");
}

// Hostile bodies: every parser must come back without a crash, with no items or with sane ones.
inline void Hostile() {
    auto all = [](const std::string& body, const std::string& what) {
        nd::Decoded d;
        std::string why;
        const bool ok = nd::DecodeJson(body, &d, &why);
        if (!ok) return;  // the decoder refused it: the search then answers "network" and parses nothing
        const sr::Page a = sr::ParseRadio(d.tree, 20, true), b = sr::ParseArchive(d.tree, 20, 0), c = sr::ParseJamendo(d.tree, 20);
        CHECK(a.items.size() <= 30 && b.items.size() <= 30 && c.items.size() <= 30, "hostile: at most 30 items: " + what);
        for (const sr::Page* p : {&a, &b, &c})
            for (const sr::Item& i : p->items) {
                Classified cl;
                CHECK(Classify(i.url, &cl, Options{true}), "hostile: every item url classifies: " + what);
                CHECK(i.title.size() <= 200 && i.tags.size() <= 120 && melange::media::url::ValidUtf8(i.title), "hostile: capped, valid titles: " + what);
            }
    };
    // deep nesting: arrays, objects, and at the 64 level of the decoder
    for (const int depth : {10, 63, 64, 65, 200, 100000}) {
        std::string open, close;
        for (int i = 0; i < depth; ++i) {
            open += "[";
            close += "]";
        }
        all(open + close, "arrays " + std::to_string(depth));
        std::string o2, c2;
        for (int i = 0; i < depth; ++i) {
            o2 += "{\"response\":";
            c2 += "}";
        }
        all(o2 + "{\"docs\":[]}" + c2, "objects " + std::to_string(depth));
    }
    // a 2 MB body: one huge array of stations, a huge string, a huge number of tiny elements
    {
        std::string station = Station(Uuid(1), "S", "https://stream.example.org/s");
        std::string body = "[";
        while (body.size() < (2u << 20)) body += station + ",";
        body += station + "]";
        all(body, "2 MB array of stations");
        std::string str = "[{\"stationuuid\":\"" + Uuid(1) + "\",\"name\":\"" + std::string(2u << 20, 'A') + "\",\"url_resolved\":\"https://stream.example.org/s\"}]";
        all(str, "2 MB string");
        std::string nums = "[";
        for (int i = 0; i < 700000; ++i) nums += "1,";
        nums += "1]";
        all(nums, "700000 numbers");
        std::string docs = R"({"response":{"numFound":1e308,"docs":[)";
        for (int i = 0; i < 20000; ++i) docs += "{\"identifier\":\"id" + std::to_string(i) + "\",\"title\":\"t\"},";
        docs += "{}]}}";
        all(docs, "20000 archive docs");
        nd::Decoded d;
        if (Dec(docs, &d)) CHECK(sr::ParseArchive(d.tree, 20, 0).items.size() == 30, "hostile: 20000 docs give 30 items");
    }
    // bad UTF-8 in strings (raw bytes the JSON decoder may repair or refuse), lone surrogates, overlong forms
    const std::string pre = "[{\"stationuuid\":\"" + Uuid(1) + "\",\"url_resolved\":\"https://stream.example.org/s\",\"name\":\"";
    for (const char* bad : {"\xff\xfe\xfd", "\xc0\xaf", "\xed\xa0\x80", "\xf8\x88\x80\x80\x80", "ok\xe6\x97", "\\ud800", "\\udc00\\ud800", "\\u0000x"}) {
        all(pre + bad + "\"}]", std::string("bad utf-8 ") + std::to_string(static_cast<unsigned char>(bad[0])));
        nd::Decoded d;
        if (Dec(pre + bad + "\"}]", &d)) {
            const sr::Page p = sr::ParseRadio(d.tree, 20, true);
            for (const sr::Item& i : p.items) CHECK(melange::media::url::ValidUtf8(i.title), "hostile: a title is valid UTF-8 after bad bytes");
        }
    }
    // wrong types everywhere
    all(R"({"response":[],"headers":3,"results":{"a":1}})", "wrong containers");
    all(R"([{"stationuuid":5,"name":{},"url_resolved":[],"bitrate":"x","lastcheckok":"no"}])", "wrong member types");
    all(R"({"response":{"docs":[{"identifier":{"a":1},"title":[[1]],"creator":[[],{}],"collection":[1,2,3]}],"numFound":"many"}})", "wrong archive types");
    all(R"({"results":[{"id":1e999,"name":"x"},{"id":-5,"name":"y"},{"id":1.5,"name":"z"}]})", "weird ids");
    all("null", "null");
    all("true", "true");
    all("\"text\"", "a string");
    all("", "empty");
    all("[", "truncated");
}

inline void Run() {
    Sanitiser();
    Spec();
    Limits();
    Radio();
    Archive();
    Jamendo();
    YouTube();
    Errors();
    Hostile();
}
}  // namespace search_cases
