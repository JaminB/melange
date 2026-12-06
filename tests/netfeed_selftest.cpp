// Offline self-test for src/netfeed (wum.net, Melange 0.18.0): the source registry and that sources_table.h is current,
// the pattern matcher, path and query accept/refuse cases, the canonical cache key, token buckets and daily quotas,
// Retry-After and cooldowns, the consent grant hash, and spice.json "network" parsing; then (netfeed_selftest_fetch.inc) the
// decoders on the fixtures and the engine (cache, joins, limits, cooldowns, quotas, the match gate) against a fake
// transport. No game, no network.
// Exit code 0 = all passed.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <atomic>
#include <filesystem>
#include <memory>

#include "core/secrets.h"
#include "mods/spice.h"
#include "netfeed/decode.h"
#include "netfeed/engine.h"
#include "netfeed/keys_logic.h"
#include "netfeed/logic.h"
#include "netfeed/registry.h"
#include "tools/hash.h"

using namespace melange;
using netfeed::QueryArg;

namespace {
int g_fail = 0, g_pass = 0;
int g_pathCases = 0, g_queryCases = 0;

void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}
template <class A, class B>
void ExpectEq(const A& a, const B& b, const std::string& what) {
    const bool ok = a == b;
    Expect(ok, what);
}

std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }

std::string ReadAll(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return {};
    std::string s;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}

netfeed::CompiledSource Compiled(const char* id) {
    const netfeed::Source* s = netfeed::FindSource(id);
    if (!s) {
        Expect(false, std::string("source ") + id + " exists");
        static netfeed::CompiledSource none;
        return none;
    }
    return netfeed::CompileSource(*s);
}

// ---------------------------------------------------------------------------------------------------------------
void TestRegistry() {
    // sources_table.h was generated from this sources.json (line ends normalised, as the generator does).
    std::string json = ReadAll(W(MELANGE_SOURCE_DIR) + L"\\src\\netfeed\\sources.json");
    Expect(!json.empty(), "src/netfeed/sources.json is readable");
    std::string lf;
    for (size_t i = 0; i < json.size(); ++i)
        if (!(json[i] == '\r' && i + 1 < json.size() && json[i + 1] == '\n')) lf += json[i];
    const std::string digest = hashutil::Sha256Hex(lf.data(), lf.size());
    Expect(digest == netfeed::table::kSourcesJsonSha256,
           "sources_table.h matches sources.json (else run: python scripts/gen_net_sources.py)");

    std::set<std::string> ids;
    int internal = 0, high = 0;
    for (int i = 0; i < netfeed::SourceCount(); ++i) {
        const netfeed::Source& s = netfeed::SourceAt(i);
        Expect(netfeed::ValidSourceId(s.id), std::string("valid id ") + s.id);
        Expect(ids.insert(s.id).second, std::string("unique id ") + s.id);
        const netfeed::CompiledSource c = netfeed::CompileSource(s);
        Expect(c.ok, std::string(s.id) + ": every pattern compiles " + c.error);
        Expect(!c.paths.empty(), std::string(s.id) + ": at least one path");
        Expect(s.perMin >= 1 && s.burst >= 1 && s.maxBytes >= 1024 && s.decode != 0, std::string(s.id) + ": limits");
        Expect(std::strncmp(s.tos, "https://", 8) == 0, std::string(s.id) + ": https terms link");
        if (s.contact[0]) {
            const std::string h = s.host;
            Expect(h.size() > 8 && h.compare(h.size() - 8, 8, ".sec.gov") == 0, std::string(s.id) + ": the SEC contact only to *.sec.gov");
        }
        if (s.hostPattern[0]) Expect(s.internal, std::string(s.id) + ": only internal sources discover hosts");
        if (s.internal) ++internal;
        if (netfeed::HighRisk(s)) ++high;
    }
    for (const char* id : {"yahoo-chart", "twelvedata", "sec-data", "sec-files", "treasury-rates", "treasury-fiscal", "frankfurter",
                           "ecb-data", "nyfed-rates", "fred-graph", "fred-api", "bls", "coinbase", "kraken", "coingecko", "gdelt-doc",
                           "wikipedia-summary", "hn-algolia", "rss-fed", "rss-sec", "rss-cnbc", "rss-marketwatch"}) {
        const netfeed::Source* s = netfeed::FindSource(id);
        Expect(s && !s->internal, std::string("declarable source ") + id);
    }
    Expect(!netfeed::FindSource("rss-googlenews"), "rss-googlenews is not in the registry");
    for (const char* id : {"radio-browser", "archive-search", "jamendo-api"}) {
        const netfeed::Source* s = netfeed::FindSource(id);
        Expect(s && s->internal, std::string("internal source ") + id);
    }
    const netfeed::Source* rb = netfeed::FindSource("radio-browser");
    Expect(rb && std::string(rb->hostPattern) == "*.api.radio-browser.info" && std::string(rb->discover) == "all.api.radio-browser.info",
           "radio-browser: host pattern and DNS discovery");
    const netfeed::Source* ja = netfeed::FindSource("jamendo-api");
    Expect(ja && ja->keyParam && std::string(ja->keyParam) == "client_id" && ja->keyRequired, "jamendo-api needs a client_id");
    const netfeed::Source* y = netfeed::FindSource("yahoo-chart");
    Expect(y && netfeed::HighRisk(*y) && y->perMin == 30 && y->burst == 4 && y->minTtl == 15, "yahoo-chart: high risk, 30/min burst 4");
    Expect(internal == 3 && high == 1, "3 internal sources and 1 high-risk one");
    Expect(netfeed::SourceCount() == 25, "25 sources");
    Expect(!netfeed::ValidSourceId("a") && !netfeed::ValidSourceId("-ab") && !netfeed::ValidSourceId("Ab") &&
               !netfeed::ValidSourceId(std::string(33, 'a')) && netfeed::ValidSourceId("a1") && netfeed::ValidSourceId("rss-fed"),
           "ValidSourceId");
}

// ---------------------------------------------------------------------------------------------------------------
void TestRx() {
    using netfeed::rx::Compile;
    using netfeed::rx::Match;
    Expect(Match("^abc$", "abc") && !Match("^abc$", "abcd") && !Match("^abc$", "ab"), "rx: literal, full match only");
    Expect(Match("^a(b|cd)*e$", "abcdbe") && Match("^a(b|cd)*e$", "ae") && !Match("^a(b|cd)*e$", "ace"), "rx: groups and *");
    Expect(Match("^[A-Za-z0-9.^=%-]{1,24}$", "^GSPC") && Match("^[A-Za-z0-9.^=%-]{1,24}$", "GC=F") &&
               !Match("^[A-Za-z0-9.^=%-]{1,24}$", "a/b"), "rx: classes with a literal ^ and a trailing -");
    Expect(Match("^\\d{4}-\\d\\d$", "2026-11") && !Match("^\\d{4}-\\d\\d$", "2026-1"), "rx: \\d and {n}");
    Expect(Match("^[^\\x00-\\x1f\\x7f]{0,5}$", "a\xc3\xa9") && !Match("^[^\\x00-\\x1f\\x7f]{0,5}$", "a\nb"), "rx: \\x ranges, negation");
    Expect(Match("^(1d|5d|ytd)$", "ytd") && !Match("^(1d|5d|ytd)$", "1d5d"), "rx: alternation inside a group");
    Expect(Match("^[0-9]{1,3}(,[0-9]{1,3}){0,2}$", "1,22,333") && !Match("^[0-9]{1,3}(,[0-9]{1,3}){0,2}$", "1,2,3,4"), "rx: bounded group");
    Expect(Match("^/v3\\.0/tracks/?$", "/v3.0/tracks/") && Match("^/v3\\.0/tracks/?$", "/v3.0/tracks") &&
               !Match("^/v3\\.0/tracks/?$", "/v3x0/tracks"), "rx: escaped dot and ?");
    Expect(Match("^a+b?$", "aaa") && !Match("^a+b?$", "b"), "rx: + and ?");
    for (const char* bad : {"^(ab$", "^ab)$", "^[ab$", "^a{2,1}$", "^a{5000}$", "^\\q$", "^a**$", "^a^b$", "^a$b$"})
        Expect(!Compile(bad).ok, std::string("rx: refuses ") + bad);
    // A pathological pattern stops at the step budget instead of stalling.
    const std::string many(40, 'a');
    Expect(!Match("^(a|a)*(a|a)*(a|a)*b$", many), "rx: the step budget ends a pathological match");
}

// ---------------------------------------------------------------------------------------------------------------
void PathCase(const netfeed::CompiledSource& c, const std::string& path, bool accept, const std::string& canonical = {}) {
    ++g_pathCases;
    std::string canon, why;
    const bool ok = netfeed::CheckPath(c, path, &canon, &why);
    Expect(ok == accept, std::string(c.src ? c.src->id : "?") + (accept ? " accepts " : " refuses ") + "path '" + path.substr(0, 80) +
                             "'" + (ok ? "" : " (" + why + ")"));
    if (ok && accept && !canonical.empty()) Expect(canon == canonical, "canonical form of '" + path + "' is " + canonical + ", got " + canon);
}

void TestPaths() {
    const auto y = Compiled("yahoo-chart");
    PathCase(y, "/v8/finance/chart/NVDA", true, "/v8/finance/chart/NVDA");
    PathCase(y, "/v8/finance/chart/ANT", true);
    PathCase(y, "/v8/finance/chart/^GSPC", true, "/v8/finance/chart/%5EGSPC");
    PathCase(y, "/v8/finance/chart/%5eN225", true, "/v8/finance/chart/%5EN225");
    PathCase(y, "/v8/finance/chart/GC=F", true);
    PathCase(y, "/v8/finance/chart/EURUSD=X", true);
    PathCase(y, "/v8/finance/spark", true);
    PathCase(y, "/v1/finance/screener/predefined/saved", true);
    // traversal, raw and encoded
    PathCase(y, "/v8/finance/chart/..", false);
    PathCase(y, "/v8/finance/chart/../../../etc/passwd", false);
    PathCase(y, "/v8/finance/chart/NVDA/../x", false);
    PathCase(y, "/v8/finance/./chart/NVDA", false);
    PathCase(y, "/v8/finance/chart/a%2Fb", false);
    PathCase(y, "/v8/finance/chart/a%2fb", false);
    PathCase(y, "/v8/finance/chart/%2e%2e", false);
    PathCase(y, "/v8/finance/chart/%2E%2E%2Fx", false);
    PathCase(y, "/v8/finance/chart/a%252F", false);  // double encoding
    PathCase(y, "/v8/finance/chart/a%5Cb", false);
    PathCase(y, "/v8/finance/chart/a\\b", false);
    PathCase(y, "/v8/finance/chart/NVDA%00", false);
    // malformed escapes and characters
    PathCase(y, "/v8/finance/chart/%G1", false);
    PathCase(y, "/v8/finance/chart/AB%4", false);
    PathCase(y, "/v8/finance/chart/NVDA?interval=1d", false);
    PathCase(y, "/v8/finance/chart/NVDA#x", false);
    PathCase(y, "/v8/finance/chart/NV DA", false);
    PathCase(y, "/v8/finance/chart/NV\tDA", false);
    PathCase(y, "/v8/finance/chart/\xc3\x89", false);
    PathCase(y, "/v8/finance/chart/<x>", false);
    // shape
    PathCase(y, "v8/finance/chart/NVDA", false);
    PathCase(y, "", false);
    PathCase(y, "//v8/finance/chart/NVDA", false);
    PathCase(y, "/v8/finance//chart/NVDA", false);
    PathCase(y, "/v8/finance/chart/" + std::string(24, 'A'), true);
    PathCase(y, "/v8/finance/chart/" + std::string(25, 'A'), false);  // overlong for {1,24}
    PathCase(y, "/v8/finance/chart/" + std::string(600, 'A'), false);  // over 512 bytes
    PathCase(y, "/v8/finance/chart/", false);
    PathCase(y, "/v7/finance/quote", false);
    PathCase(y, "/V8/finance/chart/NVDA", false);
    PathCase(y, "/v8/finance/chart/NVDA/", false);

    const auto wiki = Compiled("wikipedia-summary");
    PathCase(wiki, "/api/rest_v1/page/summary/Anthropic", true);
    PathCase(wiki, "/api/rest_v1/page/summary/Caf%C3%A9", true);
    PathCase(wiki, "/api/rest_v1/page/summary/Nvidia_(company)", true);
    PathCase(wiki, "/api/rest_v1/page/summary/..", false);
    PathCase(wiki, "/api/rest_v1/page/summary/a/b", false);
    PathCase(wiki, "/api/rest_v1/page/summary/a%2Fb", false);

    const auto sec = Compiled("sec-data");
    PathCase(sec, "/submissions/CIK0001045810.json", true);
    PathCase(sec, "/api/xbrl/companyconcept/CIK0001045810/us-gaap/Revenues.json", true);
    PathCase(sec, "/api/xbrl/frames/us-gaap/AccountsPayableCurrent/USD/CY2025Q1I.json", true);
    PathCase(sec, "/submissions/CIK1045810.json", false);
    PathCase(sec, "/submissions/CIK0001045810.json.exe", false);
    PathCase(sec, "/api/xbrl/companyconcept/CIK0001045810/xx-gaap/Revenues.json", false);

    const auto fx = Compiled("frankfurter");
    PathCase(fx, "/v1/latest", true);
    PathCase(fx, "/v1/2026-01-02", true);
    PathCase(fx, "/v1/2026-01-02..", true);
    PathCase(fx, "/v1/2026-01-02..2026-11-25", true);
    PathCase(fx, "/v1/2026-1-02", false);

    PathCase(Compiled("treasury-rates"), "/resource-center/data-chart-center/interest-rates/daily-treasury-rates.csv/2026/all", true);
    PathCase(Compiled("treasury-rates"), "/resource-center/data-chart-center/interest-rates/daily-treasury-rates.csv/26/all", false);
    PathCase(Compiled("coinbase"), "/products/BTC-USD/candles", true);
    PathCase(Compiled("coinbase"), "/products/BTC-USD/orders", false);
    PathCase(Compiled("jamendo-api"), "/v3.0/tracks/", true);
    PathCase(Compiled("radio-browser"), "/json/stations/byuuid/96062a7b-0601-11e8-ae97-52543be04c81", true);
    PathCase(Compiled("radio-browser"), "/json/stations/byuuid/../../url", false);
}

// ---------------------------------------------------------------------------------------------------------------
void QueryCase(const netfeed::CompiledSource& c, const std::vector<QueryArg>& q, bool accept, const std::string& what) {
    ++g_queryCases;
    std::string why;
    const bool ok = netfeed::CheckQuery(c, q, &why);
    Expect(ok == accept, std::string(c.src ? c.src->id : "?") + (accept ? " accepts " : " refuses ") + what + (ok ? "" : " (" + why + ")"));
}

void TestQueries() {
    const auto y = Compiled("yahoo-chart");
    QueryCase(y, {}, true, "no query");
    QueryCase(y, {{"range", "1y"}, {"interval", "1d"}}, true, "range and interval");
    QueryCase(y, {{"symbols", "NVDA,ANT,^GSPC,GC=F"}}, true, "a symbol list");
    QueryCase(y, {{"symbols", "%5EGSPC"}}, true, "an encoded index symbol");
    QueryCase(y, {{"count", "25"}, {"scrIds", "most_actives"}}, true, "a screener");
    QueryCase(y, {{"events", "div,split"}, {"includePrePost", "false"}}, true, "events and pre/post");
    QueryCase(y, {{"crumb", "abc"}}, false, "an unknown key");
    QueryCase(y, {{"Range", "1y"}}, false, "a key in the wrong case");
    QueryCase(y, {{"range%20", "1y"}}, false, "an encoded key");
    QueryCase(y, {{"range", "1y"}, {"range", "5d"}}, false, "a key given twice");
    QueryCase(y, {{"range", "2w"}}, false, "a value outside its pattern");
    QueryCase(y, {{"range", "1y;x"}}, false, "a value with a trailing extra");
    QueryCase(y, {{"range", ""}}, false, "an empty value");
    QueryCase(y, {{"interval", "1d&range=max"}}, false, "a value smuggling a second key");
    QueryCase(y, {{"count", "1000"}}, false, "count too long");
    QueryCase(y, {{"symbols", std::string(600, 'A')}}, true, "symbols of exactly 600 bytes");
    QueryCase(y, {{"symbols", std::string(601, 'A')}}, false, "an overlong value (601 bytes)");
    QueryCase(y, {{"symbols", "NVDA\xff"}}, false, "invalid UTF-8");
    std::vector<QueryArg> many;
    for (int i = 0; i < 17; ++i) many.push_back({"k" + std::to_string(i), "1"});
    QueryCase(y, many, false, "17 keys");

    const auto g = Compiled("gdelt-doc");
    QueryCase(g, {{"query", "\"nvidia\" sourcelang:english"}, {"mode", "artlist"}, {"maxrecords", "50"}, {"format", "json"}}, true,
              "a GDELT article search");
    QueryCase(g, {{"query", "a\nb"}}, false, "a control byte in free text");
    QueryCase(g, {{"maxrecords", "51"}}, false, "maxrecords over 50");
    QueryCase(g, {{"mode", "timelinevol"}}, false, "another GDELT mode");

    const auto td = Compiled("twelvedata");
    QueryCase(td, {{"symbol", "NVDA"}, {"interval", "1day"}, {"outputsize", "30"}}, true, "a time series");
    QueryCase(td, {{"apikey", "0123456789abcdef0123456789abcdef"}}, false, "the key slot from the caller");

    const auto rb = Compiled("radio-browser");
    QueryCase(rb, {{"name", "Bayern 3 \xc3\x84"}, {"limit", "20"}, {"hidebroken", "true"}}, true, "a UTF-8 station name");
    QueryCase(rb, {{"limit", "31"}}, false, "limit over 30");
    QueryCase(Compiled("archive-search"), {{"fl[]", "identifier"}, {"rows", "20"}, {"output", "json"}, {"q", "(jazz) AND mediatype:audio"}},
              true, "an archive search with fl[]");
    QueryCase(Compiled("sec-data"), {{"x", "1"}}, false, "any key on a source without a query");
    // wum.media.search's archive request: fl[] is a list key (it repeats with different values, never the same twice)
    QueryCase(Compiled("archive-search"),
              {{"q", "(grateful dead 1977) AND mediatype:audio"}, {"fl[]", "identifier"}, {"fl[]", "title"}, {"fl[]", "creator"}, {"sort[]", "downloads desc"}, {"rows", "20"}, {"page", "1"}, {"output", "json"}},
              true, "fl[] may repeat with different values");
    QueryCase(Compiled("archive-search"), {{"fl[]", "title"}, {"fl[]", "title"}}, false, "fl[] twice with the same value");
    QueryCase(Compiled("archive-search"), {{"rows", "20"}, {"rows", "10"}}, false, "a plain key still may not repeat");

    // canonical form and the cache key
    ExpectEq(netfeed::CanonicalQuery({{"range", "1y"}, {"interval", "1d"}}), std::string("interval=1d&range=1y"), "canonical query is sorted");
    ExpectEq(netfeed::PercentEncode("^GSPC,ANT"), std::string("%5EGSPC%2CANT"), "percent-encoding of a value");
    ExpectEq(netfeed::PercentEncode("fl[]"), std::string("fl%5B%5D"), "percent-encoding of a key");
    ExpectEq(netfeed::PercentEncode("a b~-._"), std::string("a%20b~-._"), "unreserved bytes stay");
    const std::string k1 = netfeed::CacheKey("yahoo-chart", "/v8/finance/chart/NVDA", {{"range", "1y"}, {"interval", "1d"}});
    const std::string k2 = netfeed::CacheKey("yahoo-chart", "/v8/finance/chart/NVDA", {{"interval", "1d"}, {"range", "1y"}});
    Expect(k1.size() == 64 && k1 == k2, "cache key: 64 hex, independent of query order");
    Expect(k1 != netfeed::CacheKey("yahoo-chart", "/v8/finance/chart/ANT", {{"range", "1y"}, {"interval", "1d"}}), "cache key: path");
    Expect(k1 != netfeed::CacheKey("yahoo-chart", "/v8/finance/chart/NVDA", {{"range", "5d"}, {"interval", "1d"}}), "cache key: value");
    Expect(k1 != netfeed::CacheKey("twelvedata", "/v8/finance/chart/NVDA", {{"range", "1y"}, {"interval", "1d"}}), "cache key: source");
    ExpectEq(netfeed::CacheText("a", "/p", {{"b", "2"}, {"a", "1"}}), std::string("a|/p|a=1&b=2"), "cache text shape");
    std::string s;
    Expect(netfeed::FormatNumber(25, &s) && s == "25", "number 25");
    Expect(netfeed::FormatNumber(-3, &s) && s == "-3", "number -3");
    Expect(netfeed::FormatNumber(1.5, &s) && s == "1.5", "number 1.5");
    Expect(!netfeed::FormatNumber(std::nan(""), &s) && !netfeed::FormatNumber(INFINITY, &s), "NaN and inf are refused");
}

// ---------------------------------------------------------------------------------------------------------------
void TestBuckets() {
    netfeed::TokenBucket b(30, 4);  // yahoo-chart: one token per 2 s, 4 at once
    int took = 0;
    for (int i = 0; i < 6; ++i) took += b.TryTake(1000) ? 1 : 0;
    Expect(took == 4, "a full bucket gives its burst (4) and no more");
    Expect(b.WaitMs(1000) == 2000, "then the next token is 2000 ms away");
    Expect(!b.TryTake(2999), "not after 1999 ms");
    Expect(b.TryTake(3000), "a token after 2000 ms");
    Expect(!b.TryTake(3000), "and only one");
    Expect(b.WaitMs(3500) == 1500, "WaitMs counts down");
    took = 0;
    for (int i = 0; i < 6; ++i) took += b.TryTake(1000000) ? 1 : 0;
    Expect(took == 4, "a long rest refills to the burst, not beyond");
    Expect(!b.TryTake(999999), "time going backwards adds nothing");

    netfeed::TokenBucket gd(10, 1);  // gdelt-doc: 1 per 6 s
    Expect(gd.TryTake(0) && !gd.TryTake(5999) && gd.TryTake(6000) && !gd.TryTake(6001), "gdelt: one request per 6 s");

    netfeed::DayQuota q;
    const int64_t day = 20000LL * 86400;
    Expect(q.TryUse(2, day + 10) && q.TryUse(2, day + 20) && !q.TryUse(2, day + 30), "a daily quota of 2");
    Expect(q.TryUse(2, day + 86400 + 1), "the quota resets on the next UTC day");
    netfeed::DayQuota none;
    bool all = true;
    for (int i = 0; i < 1000; ++i) all = all && none.TryUse(0, day);
    Expect(all, "limit 0 is no quota");
}

// ---------------------------------------------------------------------------------------------------------------
void TestRetry() {
    const int64_t at = 1445412480;  // Wed, 21 Oct 2015 07:28:00 GMT
    Expect(netfeed::DaysFromCivil(2015, 10, 21) * 86400 + 7 * 3600 + 28 * 60 == at, "civil date to unix time");
    ExpectEq(netfeed::ParseRetryAfter("120", 0), int64_t(120), "Retry-After: delta seconds");
    ExpectEq(netfeed::ParseRetryAfter("  5 \r\n", 0), int64_t(5), "Retry-After: trimmed");
    ExpectEq(netfeed::ParseRetryAfter("Wed, 21 Oct 2015 07:28:00 GMT", at - 60), int64_t(60), "Retry-After: an HTTP date");
    ExpectEq(netfeed::ParseRetryAfter("Wed, 21 Oct 2015 07:28:00 GMT", at + 60), int64_t(0), "Retry-After: a past date is 0");
    for (const char* bad : {"", "abc", "-5", "12a", "99999999999", "Wed, 21 Oct 2015 07:28:00 UTC", "Wed, 32 Oct 2015 07:28:00 GMT",
                            "Wed, 21 Foo 2015 07:28:00 GMT"})
        ExpectEq(netfeed::ParseRetryAfter(bad, at), int64_t(-1), std::string("Retry-After: unreadable '") + bad + "'");
    ExpectEq(netfeed::CooldownMs(429, -1), int64_t(30000), "429 without Retry-After rests 30 s");
    ExpectEq(netfeed::CooldownMs(429, 5), int64_t(30000), "429: at least 30 s");
    ExpectEq(netfeed::CooldownMs(429, 120), int64_t(120000), "429: honours Retry-After");
    ExpectEq(netfeed::CooldownMs(503, 99999), int64_t(900000), "503: at most 15 min");
    ExpectEq(netfeed::CooldownMs(403, -1), int64_t(600000), "403 rests 10 min");
    ExpectEq(netfeed::CooldownMs(451, 5), int64_t(600000), "451 rests 10 min");
    ExpectEq(netfeed::CooldownMs(500, 10), int64_t(0), "500 does not rest");
    ExpectEq(netfeed::CooldownMs(200, -1), int64_t(0), "200 does not rest");
}

// ---------------------------------------------------------------------------------------------------------------
void TestGrantHash() {
    using netfeed::GrantHash;
    const std::vector<std::string> au = {"Ann", "Bo"};
    const std::vector<std::string> src = {"treasury-rates", "frankfurter", "yahoo-chart"};
    const std::string h = GrantHash("salt1", "choam", au, src);
    Expect(h.size() == 64, "grant hash: 64 hex");
    Expect(h == GrantHash("salt1", "choam", au, {"yahoo-chart", "treasury-rates", "frankfurter"}), "grant hash: source order does not matter");
    Expect(h == GrantHash("salt1", "choam", au, {"yahoo-chart", "treasury-rates", "frankfurter", "frankfurter"}), "grant hash: duplicates do not matter");
    Expect(h != GrantHash("salt1", "choam", au, {"treasury-rates", "frankfurter", "yahoo-chart", "rss-fed"}), "grant hash: an added source changes it");
    Expect(h != GrantHash("salt1", "choam", au, {"treasury-rates", "frankfurter"}), "grant hash: a removed source changes it");
    Expect(h != GrantHash("salt1", "choam", {"Ann"}, src), "grant hash: authors change it");
    Expect(h != GrantHash("salt1", "choam", {"Bo", "Ann"}, src), "grant hash: author order changes it");
    Expect(h != GrantHash("salt1", "choam2", au, src), "grant hash: the mod id changes it");
    Expect(h != GrantHash("salt2", "choam", au, src), "grant hash: the per-install salt changes it");
    Expect(GrantHash("s", "m", {"a,b"}, {"x"}) != GrantHash("s", "m", {"a", "b"}, {"x"}), "grant hash: an author with a comma is not two authors");
    Expect(netfeed::GrantText("s", "m", {"Ann"}, {"y", "x"}) == "net1;salt=s;mod=m;authors=3:Ann;sources=x,y", "grant text shape");
}

// ---------------------------------------------------------------------------------------------------------------
std::wstring g_root;

std::wstring Fixture(const std::string& folder, const std::string& json) {
    const std::wstring dir = g_root + L"\\" + W(folder);
    CreateDirectoryW(dir.c_str(), nullptr);
    FILE* f = _wfopen((dir + L"\\spice.json").c_str(), L"wb");
    if (f) {
        fwrite(json.data(), 1, json.size(), f);
        fclose(f);
    }
    return dir;
}

bool ParseNet(const std::string& kind, const std::string& network, spice::Manifest* m, std::vector<spice::Error>* errs) {
    static int n = 0;
    const std::string folder = "net-mod" + std::to_string(++n);
    std::string json = R"({"spiceVersion": 1, "id": ")" + folder + R"(", "version": "1.0.0", "name": "N", "authors": ["Ann"],
        "melange": {"range": ">=0.18.0"}, "kind": ")" + kind + R"(", "entry": {})";
    if (!network.empty()) json += R"(, "network": )" + network;
    json += "}";
    return spice::Parse(Fixture(folder, json), m, errs);
}

bool Fails(const std::string& kind, const std::string& network, const char* field) {
    spice::Manifest m;
    std::vector<spice::Error> errs;
    const bool ok = ParseNet(kind, network, &m, &errs);
    bool has = false;
    for (const spice::Error& e : errs) has |= e.field == field;
    return !ok && has;
}

void TestSpice() {
    {
        spice::Manifest m;
        std::vector<spice::Error> errs;
        Expect(ParseNet("client-only", R"({"sources": ["treasury-rates", "frankfurter", "yahoo-chart"]})", &m, &errs), "a good network block parses");
        Expect(m.netDeclared && m.netSources == std::vector<std::string>{"treasury-rates", "frankfurter", "yahoo-chart"} && m.netDropped.empty(),
               "netSources in declared order, nothing dropped");
    }
    {
        spice::Manifest m;
        std::vector<spice::Error> errs;
        Expect(ParseNet("client-only", R"({"sources": ["treasury-rates", "made-up-source", "rss-googlenews"]})", &m, &errs),
               "unknown ids do not fail the manifest");
        Expect(m.netSources == std::vector<std::string>{"treasury-rates"} &&
                   m.netDropped == std::vector<std::string>{"made-up-source", "rss-googlenews"},
               "unknown ids (and rss-googlenews) are dropped and listed");
    }
    {
        spice::Manifest m;
        std::vector<spice::Error> errs;
        Expect(ParseNet("client-only", R"({"sources": ["made-up-source"]})", &m, &errs) && m.netDeclared && m.netSources.empty(),
               "only unknown ids: declared, but no source");
    }
    {
        spice::Manifest m;
        std::vector<spice::Error> errs;
        Expect(ParseNet("client-only", R"({"sources": ["rss-fed"], "later": 1})", &m, &errs) && m.netSources.size() == 1,
               "an unknown key inside network is ignored");
    }
    {
        spice::Manifest m;
        std::vector<spice::Error> errs;
        Expect(ParseNet("client-only", "", &m, &errs) && !m.netDeclared && m.netSources.empty(), "no network block: nothing declared");
    }
    Expect(Fails("client-only", R"({"sources": ["radio-browser"]})", "network.sources"), "an internal id (radio-browser) is refused");
    Expect(Fails("client-only", R"({"sources": ["rss-fed", "archive-search"]})", "network.sources"), "an internal id (archive-search) is refused");
    Expect(Fails("client-only", R"({"sources": ["jamendo-api"]})", "network.sources"), "an internal id (jamendo-api) is refused");
    Expect(Fails("content", R"({"sources": ["rss-fed"]})", "network"), "a content-kind mod with network is refused");
    Expect(Fails("client-only", R"(["rss-fed"])", "network"), "network must be an object");
    Expect(Fails("client-only", R"({})", "network.sources"), "network needs sources");
    Expect(Fails("client-only", R"({"sources": []})", "network.sources"), "sources may not be empty");
    Expect(Fails("client-only", R"({"sources": "rss-fed"})", "network.sources"), "sources must be an array");
    Expect(Fails("client-only", R"({"sources": ["rss-fed", "rss-fed"]})", "network.sources"), "a duplicate id is refused");
    Expect(Fails("client-only", R"({"sources": ["Bad_ID"]})", "network.sources"), "a malformed id is refused");
    Expect(Fails("client-only", R"({"sources": [5]})", "network.sources"), "a non-string id is refused");
    std::string big = "[";
    for (int i = 0; i < 33; ++i) big += std::string(i ? "," : "") + "\"src-" + std::to_string(i) + "\"";
    big += "]";
    Expect(Fails("client-only", R"({"sources": )" + big + "}", "network.sources"), "more than 32 ids are refused");
}
#include "netfeed_selftest_fetch.inc"
#include "netfeed_selftest_keys.inc"
}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    g_root = std::wstring(tmp) + L"melange_netfeed_selftest_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(g_root.c_str(), nullptr);

    const std::pair<const char*, void (*)()> tests[] = {{"registry", TestRegistry}, {"rx", TestRx},           {"paths", TestPaths},
                                                        {"queries", TestQueries},   {"buckets", TestBuckets}, {"retry", TestRetry},
                                                        {"grant hash", TestGrantHash}, {"spice", TestSpice},
                                                        {"decoders", TestDecoders}, {"engine", TestEngine}, {"keys", TestKeys}};
    for (const auto& [name, fn] : tests) {
        const int before = g_fail;
        fn();
        printf("  %-12s %s\n", name, g_fail == before ? "ok" : "FAILED");
    }
    Expect(g_pathCases + g_queryCases >= 40, "at least 40 path/query cases");
    printf("  %d path cases, %d query cases\n", g_pathCases, g_queryCases);

    // Remove the fixtures (one level of folders, each with a spice.json).
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_root + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) {
                const std::wstring d = g_root + L"\\" + fd.cFileName;
                DeleteFileW((d + L"\\spice.json").c_str());
                RemoveDirectoryW(d.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(g_root.c_str());
    printf("netfeed_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
