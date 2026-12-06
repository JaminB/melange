// netfeed_selftest, part 2 (ch-core-fetch): the decoders on the fixtures in tests/fixtures/netfeed (as the sources
// served them), the feed date and text helpers, and the engine against a fake transport and a fake clock: cache hits,
// stale copies, joins, the per-mod and queue limits, cooldowns, daily quotas, token buckets, the match gate, cancels,
// link ids, the disk cache and the log line (never with a key). Included by netfeed_selftest.cpp inside its anonymous
// namespace, after the helpers.

namespace dec = netfeed::decode;

std::string Fixture(const char* name) { return ReadAll(W(MELANGE_SOURCE_DIR) + L"\\tests\\fixtures\\netfeed\\" + W(name)); }

// Tree navigation for the checks: a member, an array item (1-based like Lua), a string, a number.
int64_t At(const dec::Tree& t, int64_t idx, const char* key) { return idx < 0 ? -1 : t.Get(static_cast<uint32_t>(idx), key); }
int64_t Nth(const dec::Tree& t, int64_t idx, uint32_t k) {
    if (idx < 0) return -1;
    const dec::Node& n = t.At(static_cast<uint32_t>(idx));
    if (n.type != dec::NodeType::Arr || k < 1 || k > n.n) return -1;
    return t.Item(n, k - 1);
}
uint32_t Len(const dec::Tree& t, int64_t idx) {
    if (idx < 0) return 0;
    const dec::Node& n = t.At(static_cast<uint32_t>(idx));
    return n.type == dec::NodeType::Arr || n.type == dec::NodeType::Obj ? n.n : 0;
}
std::string Str(const dec::Tree& t, int64_t idx) {
    if (idx < 0 || t.At(static_cast<uint32_t>(idx)).type != dec::NodeType::Str) return "<not a string>";
    return std::string(t.Str(t.At(static_cast<uint32_t>(idx))));
}
double Num(const dec::Tree& t, int64_t idx) {
    if (idx < 0) return NAN;
    const dec::Node& n = t.At(static_cast<uint32_t>(idx));
    return n.type == dec::NodeType::Int ? static_cast<double>(n.i) : n.type == dec::NodeType::Num ? n.d : NAN;
}
dec::NodeType TypeOf(const dec::Tree& t, int64_t idx) {
    return idx < 0 ? dec::NodeType::Null : t.At(static_cast<uint32_t>(idx)).type;
}

// ---------------------------------------------------------------------------------------------------------------
void TestDecoders() {
    std::string why;
    // Treasury daily par yield curve CSV (home.treasury.gov, 2026-11-26).
    {
        const std::string body = Fixture("treasury-rates.csv");
        Expect(!body.empty(), "fixture treasury-rates.csv");
        dec::Decoded d;
        Expect(dec::DecodeCsv(body, &d, &why), "treasury CSV decodes: " + why);
        const dec::Tree& t = d.tree;
        const int64_t header = At(t, t.root, "header"), rows = At(t, t.root, "rows");
        ExpectEq(Len(t, header), 15u, "treasury: 15 columns");
        ExpectEq(Str(t, Nth(t, header, 1)), std::string("Date"), "treasury: header Date");
        ExpectEq(Str(t, Nth(t, header, 2)), std::string("1 Mo"), "treasury: quoted header \"1 Mo\" unquoted");
        ExpectEq(Str(t, Nth(t, header, 15)), std::string("30 Yr"), "treasury: last header");
        ExpectEq(Len(t, rows), 12u, "treasury: 12 rows");
        const int64_t r1 = Nth(t, rows, 1);
        ExpectEq(Str(t, Nth(t, r1, 1)), std::string("11/25/2026"), "treasury: a date stays a string");
        Expect(TypeOf(t, Nth(t, r1, 2)) == dec::NodeType::Num && std::fabs(Num(t, Nth(t, r1, 2)) - 4.27) < 1e-9, "treasury: 4.27 is a number");
        Expect(std::fabs(Num(t, Nth(t, r1, 15)) - 5.24) < 1e-9, "treasury: the last cell of the row");
        ExpectEq(Len(t, Nth(t, rows, 12)), 15u, "treasury: every row has 15 cells");
    }
    // Yahoo chart JSON (query1.finance.yahoo.com /v8/finance/chart/NVDA?interval=1d&range=1mo).
    {
        const std::string body = Fixture("yahoo-chart-nvda.json");
        Expect(!body.empty(), "fixture yahoo-chart-nvda.json");
        dec::Decoded d;
        Expect(dec::DecodeJson(body, &d, &why), "yahoo JSON decodes: " + why);
        const dec::Tree& t = d.tree;
        const int64_t chart = At(t, t.root, "chart");
        Expect(TypeOf(t, At(t, chart, "error")) == dec::NodeType::Null, "yahoo: chart.error is null (wum.json.null in Lua)");
        const int64_t r = Nth(t, At(t, chart, "result"), 1);
        const int64_t meta = At(t, r, "meta");
        ExpectEq(Str(t, At(t, meta, "symbol")), std::string("NVDA"), "yahoo: meta.symbol");
        ExpectEq(Str(t, At(t, meta, "longName")), std::string("NVIDIA Corporation"), "yahoo: meta.longName");
        Expect(std::fabs(Num(t, At(t, meta, "regularMarketPrice")) - 149.3) < 1e-9, "yahoo: regularMarketPrice");
        const int64_t ts = At(t, r, "timestamp");
        ExpectEq(Len(t, ts), 23u, "yahoo: 23 timestamps");
        Expect(TypeOf(t, Nth(t, ts, 1)) == dec::NodeType::Int && Num(t, Nth(t, ts, 1)) == 1793021400.0, "yahoo: timestamps are integers");
        const int64_t close = At(t, Nth(t, At(t, At(t, r, "indicators"), "quote"), 1), "close");
        ExpectEq(Len(t, close), 23u, "yahoo: 23 closes");
        Expect(TypeOf(t, Nth(t, close, 1)) == dec::NodeType::Num && Num(t, Nth(t, close, 1)) == 216.0, "yahoo: 216.0 stays a float");
        Expect(std::fabs(Num(t, Nth(t, close, 2)) - 217.94000244140625) < 1e-12, "yahoo: a close to the last digit");
    }
    // Federal Reserve press releases RSS (a BOM, CDATA everywhere).
    {
        const std::string body = Fixture("rss-fed.xml");
        Expect(!body.empty(), "fixture rss-fed.xml");
        dec::Decoded d;
        Expect(dec::DecodeRss(body, &d, &why), "Fed RSS decodes: " + why);
        const dec::Tree& t = d.tree;
        ExpectEq(Str(t, At(t, t.root, "title")), std::string("FRB: Press Release - All Releases"), "fed: feed title");
        const int64_t items = At(t, t.root, "items");
        ExpectEq(Len(t, items), 6u, "fed: 6 items");
        const int64_t i1 = Nth(t, items, 1);
        Expect(Str(t, At(t, i1, "title")).rfind("Agencies announce dollar thresholds for applicability of truth in lending", 0) == 0, "fed: item title");
        ExpectEq(Str(t, At(t, i1, "link")), std::string("https://www.federalreserve.gov/newsevents/pressreleases/bcreg20261125b.htm"),
                 "fed: CDATA link");
        ExpectEq(Num(t, At(t, i1, "published")), 1795636800.0, "fed: pubDate (CDATA) as unix UTC");
        Expect(TypeOf(t, At(t, i1, "linkId")) == dec::NodeType::Int, "fed: an https link gets a linkId slot");
        Expect(Str(t, At(t, i1, "summary")).rfind("Agencies announce", 0) == 0, "fed: summary from the description");
        ExpectEq(d.links.size(), static_cast<size_t>(6), "fed: one link slot per item");
        Expect(At(t, i1, "source") < 0, "fed: no source element, no source");
    }
    // CNBC top news RSS (entities in titles, pubDate without seconds at the channel).
    {
        const std::string body = Fixture("rss-cnbc.xml");
        Expect(!body.empty(), "fixture rss-cnbc.xml");
        dec::Decoded d;
        Expect(dec::DecodeRss(body, &d, &why), "CNBC RSS decodes: " + why);
        const dec::Tree& t = d.tree;
        ExpectEq(Str(t, At(t, t.root, "title")), std::string("US Top News and Analysis"), "cnbc: the channel title, not feed_asset's");
        const int64_t items = At(t, t.root, "items");
        ExpectEq(Len(t, items), 6u, "cnbc: 6 items");
        const int64_t i1 = Nth(t, items, 1);
        ExpectEq(Str(t, At(t, i1, "title")),
                 std::string("S&P warns Nvidia credit rating could be cut over 'rising' management and governance risk"), "cnbc: entities decoded");
        ExpectEq(Num(t, At(t, i1, "published")), 1795663184.0, "cnbc: pubDate");
        ExpectEq(Str(t, At(t, i1, "link")), std::string("https://www.cnbc.com/2026/11/26/nvidia-market-governance-risk.html"), "cnbc: link");
        for (uint32_t k = 1; k <= 6; ++k) {
            const std::string s = Str(t, At(t, Nth(t, items, k), "summary"));
            Expect(s.size() <= dec::kMaxSummaryBytes && s.find('<') == std::string::npos, "cnbc: summary " + std::to_string(k) + " clean and short");
        }
    }
    // GDELT DOC 2.0 ArtList JSON (the documented shape: GDELT answered 429 while the fixtures were captured, so the
    // articles are example.com stand-ins): https "url" members are collected for link ids.
    {
        const std::string body = Fixture("gdelt-doc-artlist.json");
        Expect(!body.empty(), "fixture gdelt-doc-artlist.json");
        dec::Decoded d;
        Expect(dec::DecodeJson(body, &d, &why, true), "GDELT JSON decodes: " + why);
        const dec::Tree& t = d.tree;
        const int64_t arts = At(t, t.root, "articles");
        ExpectEq(Len(t, arts), 4u, "gdelt: 4 articles");
        ExpectEq(Str(t, At(t, Nth(t, arts, 2), "title")), std::string("Chipmakers rally into the close \xE2\x80\x94 \xC3\xA9t\xC3\xA9 edition"),
                 "gdelt: \\u escapes to UTF-8");
        ExpectEq(Str(t, At(t, Nth(t, arts, 1), "seendate")), std::string("20261125T214500Z"), "gdelt: seendate");
        ExpectEq(d.links.size(), static_cast<size_t>(3), "gdelt: the 3 https urls are collected (http is not, url_mobile is not)");
    }
    // Refusals and limits.
    {
        dec::Decoded d;
        Expect(!dec::DecodeJson("{\"a\": 1,}", &d, &why), "JSON: a trailing comma is refused");
        Expect(!dec::DecodeJson("{\"a\": \"\xC3\x28\"}", &d, &why), "JSON: invalid UTF-8 is refused");
        Expect(!dec::DecodeJson("[1] x", &d, &why), "JSON: trailing data is refused");
        std::string deep(65, '[');
        deep += std::string(65, ']');
        Expect(!dec::DecodeJson(deep, &d, &why) && why.find("64") != std::string::npos, "JSON: deeper than 64 is refused");
        Expect(dec::DecodeJson("{\"big\": 12345678901234567890, \"i\": -9007199254740993, \"e\": 1e400}", &d, &why), "JSON: big numbers decode");
        Expect(TypeOf(d.tree, At(d.tree, d.tree.root, "big")) == dec::NodeType::Num, "JSON: an integer beyond int64 is a float");
        Expect(TypeOf(d.tree, At(d.tree, d.tree.root, "i")) == dec::NodeType::Int && d.tree.At(static_cast<uint32_t>(At(d.tree, d.tree.root, "i"))).i == -9007199254740993LL,
               "JSON: an integer past 2^53 stays exact");
        Expect(std::isfinite(Num(d.tree, At(d.tree, d.tree.root, "e"))), "JSON: 1e400 is clamped, never inf");
        Expect(dec::DecodeJson("\"\\ud83d\\ude00 \\udc00\"", &d, &why) && Str(d.tree, d.tree.root) == "\xF0\x9F\x98\x80 \xEF\xBF\xBD",
               "JSON: a surrogate pair, a lone surrogate becomes U+FFFD");
        std::string many = "[";
        for (int i = 0; i < 260000; ++i) many += i ? ",0" : "0";
        many += "]";
        Expect(!dec::DecodeJson(many, &d, &why) && why.find("too large") != std::string::npos, "JSON: more than 250000 values is refused");

        Expect(dec::DecodeCsv("a,b\r\n\"x, \"\"y\"\"\",2\r\n\r\n3,-4.5e1\n", &d, &why), "CSV: quoting, CRLF, a blank line");
        const int64_t rows = At(d.tree, d.tree.root, "rows");
        ExpectEq(Len(d.tree, rows), 2u, "CSV: the blank line is skipped");
        ExpectEq(Str(d.tree, Nth(d.tree, Nth(d.tree, rows, 1), 1)), std::string("x, \"y\""), "CSV: a quoted cell with a comma and quotes");
        Expect(Num(d.tree, Nth(d.tree, Nth(d.tree, rows, 1), 2)) == 2 && Num(d.tree, Nth(d.tree, Nth(d.tree, rows, 2), 2)) == -45,
               "CSV: numbers");
        Expect(dec::DecodeCsv("h\nN/A\n1.\n.5\n-\n1e\n007\n", &d, &why), "CSV: number edge cases");
        const int64_t r2 = At(d.tree, d.tree.root, "rows");
        Expect(TypeOf(d.tree, Nth(d.tree, Nth(d.tree, r2, 1), 1)) == dec::NodeType::Str && TypeOf(d.tree, Nth(d.tree, Nth(d.tree, r2, 2), 1)) == dec::NodeType::Num &&
                   TypeOf(d.tree, Nth(d.tree, Nth(d.tree, r2, 3), 1)) == dec::NodeType::Num && TypeOf(d.tree, Nth(d.tree, Nth(d.tree, r2, 4), 1)) == dec::NodeType::Str &&
                   TypeOf(d.tree, Nth(d.tree, Nth(d.tree, r2, 5), 1)) == dec::NodeType::Str && Num(d.tree, Nth(d.tree, Nth(d.tree, r2, 6), 1)) == 7,
               "CSV: N/A, 1., .5, -, 1e, 007");
        std::string wide;
        for (int r = 0; r < 1001; ++r) {
            for (int c = 0; c < 100; ++c) wide += c ? ",1" : "1";
            wide += "\n";
        }
        Expect(!dec::DecodeCsv(wide, &d, &why) && why.find("100000") != std::string::npos, "CSV: more than 100000 cells is refused");

        // RSS: no DTD, no entity definitions, depth, item cap, Atom.
        const std::string xxe = "<?xml version=\"1.0\"?><!DOCTYPE rss [<!ENTITY x SYSTEM \"file:///c:/windows/win.ini\"><!ENTITY y \"boom\">]>"
                                "<rss><channel><title>T &x; &y;</title><item><title>A &amp; B &#x263A; &#9731;</title>"
                                "<link>https://a.example/1</link></item></channel></rss>";
        Expect(dec::DecodeRss(xxe, &d, &why), "RSS with a DOCTYPE decodes: " + why);
        ExpectEq(Str(d.tree, At(d.tree, d.tree.root, "title")), std::string("T &x; &y;"), "RSS: entities a DTD defines are never expanded");
        ExpectEq(Str(d.tree, At(d.tree, Nth(d.tree, At(d.tree, d.tree.root, "items"), 1), "title")), std::string("A & B \xE2\x98\xBA \xE2\x98\x83"),
                 "RSS: the XML and numeric entities");
        std::string deepXml = "<rss><channel>";
        for (int i = 0; i < 40; ++i) deepXml += "<x>";
        Expect(!dec::DecodeRss(deepXml, &d, &why) && why.find("32") != std::string::npos, "RSS: deeper than 32 is refused");
        std::string lots = "<rss><channel><title>many</title>";
        for (int i = 0; i < 250; ++i) lots += "<item><title>t" + std::to_string(i) + "</title><link>http://x.example/" + std::to_string(i) + "</link></item>";
        lots += "</channel></rss>";
        Expect(dec::DecodeRss(lots, &d, &why) && Len(d.tree, At(d.tree, d.tree.root, "items")) == 200, "RSS: at most 200 items");
        Expect(TypeOf(d.tree, At(d.tree, Nth(d.tree, At(d.tree, d.tree.root, "items"), 1), "linkId")) == dec::NodeType::Null &&
                   Str(d.tree, At(d.tree, Nth(d.tree, At(d.tree, d.tree.root, "items"), 1), "link")) == "http://x.example/0",
               "RSS: an http link is shown but gets no linkId");
        const std::string atom = "<?xml version=\"1.0\" encoding=\"utf-8\"?><feed xmlns=\"http://www.w3.org/2005/Atom\"><title type=\"text\">Atom feed</title>"
                                 "<link href=\"https://a.example/\" rel=\"self\"/><entry><title type=\"html\">&lt;b&gt;Bold&lt;/b&gt; news</title>"
                                 "<link rel=\"self\" href=\"https://a.example/self\"/><link href=\"https://a.example/post?a=1&amp;b=2\"/>"
                                 "<id>tag:a.example,2026:1</id><updated>2026-11-25T15:30:00+01:00</updated>"
                                 "<summary type=\"html\">&lt;p&gt;One&amp;nbsp;two&lt;/p&gt;  three</summary>"
                                 "<source><id>s</id><title>Wire</title></source></entry></feed>";
        Expect(dec::DecodeRss(atom, &d, &why), "Atom decodes: " + why);
        const int64_t e1 = Nth(d.tree, At(d.tree, d.tree.root, "items"), 1);
        ExpectEq(Str(d.tree, At(d.tree, d.tree.root, "title")), std::string("Atom feed"), "Atom: feed title");
        ExpectEq(Str(d.tree, At(d.tree, e1, "title")), std::string("Bold news"), "Atom: escaped HTML in a title is stripped");
        ExpectEq(Str(d.tree, At(d.tree, e1, "link")), std::string("https://a.example/post?a=1&b=2"), "Atom: the alternate link, not self");
        ExpectEq(Num(d.tree, At(d.tree, e1, "published")), 1795617000.0, "Atom: updated with an offset");
        ExpectEq(Str(d.tree, At(d.tree, e1, "summary")), std::string("One two three"), "Atom: summary tags, &nbsp; and spaces");
        ExpectEq(Str(d.tree, At(d.tree, e1, "source")), std::string("Wire"), "Atom: source/title");
        Expect(!dec::DecodeRss("{\"not\": \"xml\"}", &d, &why), "RSS: JSON is not a feed");
        const std::string latin = std::string("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><rss><channel><title>Caf\xE9</title></channel></rss>");
        Expect(dec::DecodeRss(latin, &d, &why) && Str(d.tree, At(d.tree, d.tree.root, "title")) == "Caf\xC3\xA9", "RSS: a Latin-1 feed becomes UTF-8");
    }
    // Dates and text.
    {
        int64_t u = 0;
        Expect(dec::ParseFeedDate("Wed, 25 Nov 2026 20:00:00 GMT", &u) && u == 1795636800, "date: RFC 1123 GMT");
        Expect(dec::ParseFeedDate("Thu, 26 Nov 2026 07:07 GMT", &u) && u == 1795676820, "date: no seconds");
        Expect(dec::ParseFeedDate("25 Nov 2026 15:00:00 -0500", &u) && u == 1795636800, "date: no weekday, numeric zone");
        Expect(dec::ParseFeedDate("Wed, 25 Nov 2026 15:00:00 EST", &u) && u == 1795636800, "date: EST");
        Expect(dec::ParseFeedDate("2026-11-25T20:00:00Z", &u) && u == 1795636800, "date: RFC 3339 Z");
        Expect(dec::ParseFeedDate("2026-11-25T20:00:00.123+00:00", &u) && u == 1795636800, "date: fraction and offset");
        Expect(dec::ParseFeedDate("2026-11-25", &u) && u == 1795564800, "date: a date only");
        Expect(!dec::ParseFeedDate("yesterday", &u) && !dec::ParseFeedDate("", &u) && !dec::ParseFeedDate("Wed, 32 Foo 2026 25:00 GMT", &u),
               "date: nonsense is refused");
        const std::string longText(1000, 'a');
        const std::string cut = dec::CleanText(longText, 400);
        Expect(cut.size() <= 400 && cut.size() >= 390, "text: cut to 400 bytes with an ellipsis");
        std::string multi;
        for (int i = 0; i < 200; ++i) multi += "\xC3\xA9";  // 400 bytes of a 2-byte character, plus one more
        multi += "\xC3\xA9";
        const std::string cut2 = dec::CleanText(multi, 400);
        Expect(cut2.size() <= 400 && dec::SanitizeUtf8(cut2) == cut2, "text: the cut never splits a character");
        ExpectEq(dec::SanitizeUtf8("a\xFF" "b"), std::string("a\xEF\xBF\xBD" "b"), "text: invalid UTF-8 becomes U+FFFD");
        ExpectEq(dec::CleanText("  a <br/>b &lt; c\n\n d  ", 400), std::string("a b < c d"), "text: tags, entities, whitespace");
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The engine against a fake transport.
struct FakeNet final : netfeed::Transport {
    struct Script {
        bool answered = true;
        int status = 200;
        std::string body = "{\"v\": 1}";
        std::string retryAfter, kind, message;
    };
    Script next;  // every call gets this
    int calls = 0;
    std::vector<std::string> urls, agents;
    std::vector<uint64_t> caps;
    std::vector<uint32_t> timeouts;
    bool Get(const std::string& url, const std::string& ua, uint64_t cap, uint32_t totalMs, const std::atomic<bool>*, netfeed::HttpAnswer* out,
             std::string* kind, std::string* message) override {
        timeouts.push_back(totalMs);
        ++calls;
        urls.push_back(url);
        agents.push_back(ua);
        caps.push_back(cap);
        if (!next.answered) {
            *kind = next.kind;
            *message = next.message;
            return false;
        }
        out->status = next.status;
        out->body = next.body;
        out->retryAfter = next.retryAfter;
        return true;
    }
};

struct Rig {
    FakeNet net;
    uint64_t ms = 5000000;
    int64_t unix = 1795636800;
    std::vector<std::string> log;
    std::unique_ptr<netfeed::Engine> e;
    explicit Rig(const std::wstring& dir = L"", size_t memBytes = 16u << 20) {
        netfeed::Engine::Config c;
        c.dir = dir;
        c.memBytes = memBytes;
        c.userAgent = "Melange/0.18.0 (+https://github.com/JaminB/melange)";
        netfeed::Engine::Clock clock;
        clock.ms = [this] { return ms; };
        clock.unix = [this] { return unix; };
        e = std::make_unique<netfeed::Engine>(&net, c, clock);
        e->SetLog([this](const std::string& l) { log.push_back(l); });
    }
    netfeed::Request Req(const char* src, const std::string& path, std::vector<QueryArg> q = {}, uint8_t decode = netfeed::kDecodeJson) {
        netfeed::Request r;
        r.src = netfeed::FindSource(src);
        r.path = path;
        r.query = std::move(q);
        r.decode = decode;
        r.ttl = r.src ? r.src->minTtl : 0;
        return r;
    }
    uint32_t Submit(netfeed::Request r, const std::string& mod = "m", uint32_t gen = 1, std::string* reason = nullptr) {
        netfeed::Waiter w;
        w.mod = mod;
        w.gen = gen;
        w.token = 1;
        std::string why;
        const uint32_t id = e->Submit(std::move(r), std::move(w), &why);
        if (reason) *reason = why;
        return id;
    }
    // The workers until nothing is runnable now (the clock does not move).
    void Work() {
        for (int i = 0; i < 1000 && e->Step() == 0; ++i) {
        }
    }
    std::vector<netfeed::Ready> Take() {
        std::vector<netfeed::Ready> out;
        netfeed::Ready r;
        while (e->TakeOne(&r)) out.push_back(r);
        return out;
    }
    std::vector<netfeed::Ready> Run() {
        Work();
        return Take();
    }
};

void TestEngine() {
    const std::wstring dir = g_root + L"\\netcache";
    {
        // ---- hit: the second request inside the ttl is answered from memory without the network, still through Take
        Rig rig(dir);
        const uint32_t id1 = rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "USD"}}));
        Expect(id1 != 0 && rig.e->ReadyCount() == 0, "a submitted request is not answered inside Submit");
        auto r1 = rig.Run();
        Expect(r1.size() == 1 && r1[0].waiter.id == id1 && r1[0].outcome->ok && !r1[0].outcome->cached && r1[0].outcome->status == 200,
               "the first answer comes from the network");
        ExpectEq(rig.net.calls, 1, "one GET");
        Expect(!rig.net.urls.empty() && rig.net.urls[0] == "https://api.frankfurter.dev/v1/latest?base=USD", "the URL");
        Expect(!rig.net.agents.empty() && rig.net.agents[0] == "Melange/0.18.0 (+https://github.com/JaminB/melange)", "the User-Agent");
        Expect(!rig.net.caps.empty() && rig.net.caps[0] == netfeed::FindSource("frankfurter")->maxBytes, "the cap is the source's");
        Expect(!rig.net.timeouts.empty() && rig.net.timeouts[0] == 20000, "the request limit is 20 s by default");
        rig.unix += 10;
        const uint32_t id2 = rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "USD"}}));
        Expect(rig.e->ReadyCount() == 1, "a fresh memory copy is queued at once");
        auto r2 = rig.Take();
        Expect(r2.size() == 1 && r2[0].waiter.id == id2 && r2[0].outcome->ok && r2[0].outcome->cached && r2[0].outcome->age == 10 &&
                   r2[0].outcome->data && r2[0].outcome->data == r1[0].outcome->data,
               "the second answer: cached = true, age 10, the same decoded tree");
        ExpectEq(rig.net.calls, 1, "the hit cost no GET");
        Expect(rig.e->DiskHas(netfeed::CacheKey("frankfurter", "/v1/latest", {{"base", "USD"}})), "the answer is on disk");
        ExpectEq(rig.log.size(), static_cast<size_t>(2), "one log line per answer");
        // ---- the ttl ran out: fetched again
        rig.unix += 400;
        rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "USD"}}));
        auto r3 = rig.Run();
        Expect(r3.size() == 1 && r3[0].outcome->ok && !r3[0].outcome->cached, "after the ttl the network is asked again");
        ExpectEq(rig.net.calls, 2, "a second GET");
    }
    {
        // ---- the disk cache serves a new engine (a restart) while fresh
        Rig rig(dir);
        rig.unix += 415;  // the first rig's last copy was fetched at +410 s on the same clock: 5 s old
        rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "USD"}}));
        auto r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->ok && r[0].outcome->cached && r[0].outcome->data, "a fresh disk copy answers after a restart");
        ExpectEq(rig.net.calls, 0, "no GET for the disk hit");
    }
    {
        // ---- stale: the source fails, a copy younger than 24 h stands in; a 404 is a real answer; older than 24 h is not served
        Rig rig;
        rig.Submit(rig.Req("coinbase", "/products/BTC-USD/ticker"));
        rig.Run();
        rig.unix += 60;  // past the 10 s ttl
        rig.net.next.answered = false;
        rig.net.next.kind = "network";
        rig.net.next.message = "the server name could not be resolved (offline?)";
        rig.Submit(rig.Req("coinbase", "/products/BTC-USD/ticker"));
        auto r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->ok && r[0].outcome->stale && r[0].outcome->cached && r[0].outcome->age == 60 &&
                   r[0].outcome->message.find("network") != std::string::npos,
               "a network error serves the stale copy");
        rig.net.next = FakeNet::Script{};
        rig.net.next.status = 503;
        rig.unix += 60;
        rig.Submit(rig.Req("coinbase", "/products/BTC-USD/ticker"));
        r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->ok && r[0].outcome->stale, "a 503 serves the stale copy");
        Expect(rig.e->InCooldown("coinbase"), "a 503 rests the source");
        rig.unix += 31;  // the 30 s minimum rest is over
        rig.net.next.status = 404;
        rig.Submit(rig.Req("coinbase", "/products/BTC-USD/ticker"));
        r = rig.Run();
        Expect(r.size() == 1 && !r[0].outcome->ok && r[0].outcome->error == "status" && r[0].outcome->status == 404, "a 404 is an error, not stale");
        rig.unix += 24 * 3600;
        rig.net.next.answered = false;
        rig.net.next.kind = "timeout";
        rig.Submit(rig.Req("coinbase", "/products/BTC-USD/ticker"));
        r = rig.Run();
        Expect(r.size() == 1 && !r[0].outcome->ok && r[0].outcome->error == "timeout", "a copy older than 24 h is not served");
    }
    {
        // ---- join: waiters of one key share one request; another decoder of the same key is a separate one
        Rig rig;
        const uint32_t a = rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "EUR"}}), "m1");
        const uint32_t b = rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "EUR"}}), "m2");
        const uint32_t c = rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "EUR"}}), "m1");
        Expect(a && b && c && a != b && b != c, "three ids");
        auto r = rig.Run();
        Expect(r.size() == 3 && r[0].outcome == r[1].outcome && r[1].outcome == r[2].outcome && r[0].outcome->ok && !r[0].outcome->cached,
               "every waiter gets the one answer");
        ExpectEq(rig.net.calls, 1, "joined waiters cost one GET");
        ExpectEq(rig.log.size(), static_cast<size_t>(1), "one log line for the joined request");
        Expect(rig.log[0].find("m1,m2,m1") != std::string::npos, "the log line names the waiters");
    }
    {
        // ---- limits: 16 waiting per mod, 64 queued in all
        Rig rig;
        std::string why;
        int ok = 0;
        for (int i = 0; i < 16; ++i) ok += rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"amount", std::to_string(i + 1)}}), "busy", 1, &why) != 0;
        ExpectEq(ok, 16, "16 requests of one mod are queued");
        Expect(rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"amount", "99"}}), "busy", 1, &why) == 0 && why == "busy", "the 17th is busy");
        Expect(rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"amount", "1"}}), "busy", 1, &why) == 0 && why == "busy",
               "joining counts for the mod too");
        Expect(rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"amount", "99"}}), "other", 1, &why) != 0, "another mod is not held back");
        for (int m = 0; m < 3; ++m)
            for (int i = 0; i < 16; ++i) rig.Submit(rig.Req("kraken", "/0/public/Ticker", {{"pair", "P" + std::to_string(m * 16 + i)}}), "q" + std::to_string(m));
        const netfeed::Stats s = rig.e->GetStats();
        ExpectEq(s.queued, 64, "64 requests queued");
        Expect(rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"amount", "77"}}), "late", 1, &why) == 0 && why == "busy", "the 65th is busy");
        ExpectEq(rig.e->Pending("busy"), 16, "Pending counts the mod's waiters");
        rig.e->CancelGen("busy", 1);
        ExpectEq(rig.e->Pending("busy"), 0, "CancelGen drops them");
        Expect(rig.Take().empty(), "without a callback");
    }
    {
        // ---- cooldowns: 429 with Retry-After, 403; later requests are refused without a GET until the rest is over
        Rig rig;
        rig.net.next.status = 429;
        rig.net.next.retryAfter = "120";
        rig.Submit(rig.Req("coingecko", "/api/v3/global"));
        auto r = rig.Run();
        Expect(r.size() == 1 && !r[0].outcome->ok && r[0].outcome->error == "rate" && r[0].outcome->retryAfter == 120 && r[0].outcome->status == 429,
               "429: error rate, retryAfter 120");
        int64_t until = 0;
        Expect(rig.e->InCooldown("coingecko", &until) && until == rig.unix + 120, "the source rests 120 s");
        rig.net.next = FakeNet::Script{};
        rig.Submit(rig.Req("coingecko", "/api/v3/simple/price", {{"ids", "bitcoin"}, {"vs_currencies", "usd"}}));
        r = rig.Run();
        Expect(r.size() == 1 && !r[0].outcome->ok && r[0].outcome->error == "rate" && r[0].outcome->retryAfter == 120, "refused while resting");
        ExpectEq(rig.net.calls, 1, "without a GET");
        rig.unix += 121;
        rig.ms += 121000;
        rig.Submit(rig.Req("coingecko", "/api/v3/simple/price", {{"ids", "bitcoin"}, {"vs_currencies", "usd"}}));
        r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->ok, "after the rest the source answers");
        rig.net.next.status = 451;
        rig.Submit(rig.Req("hn-algolia", "/api/v1/search", {{"query", "x"}}));
        r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->error == "blocked" && r[0].outcome->retryAfter == 600, "451: blocked for 10 minutes");
        const netfeed::Stats s = rig.e->GetStats();
        Expect(s.perSource.count("hn-algolia") && s.perSource.at("hn-algolia").nextAt == rig.unix + 600 && s.perSource.at("hn-algolia").errors == 1 &&
                   s.perSource.at("hn-algolia").lastError == "blocked",
               "stats: nextAt, errors and lastError");
    }
    {
        // ---- token bucket (treasury-rates: 6/min, burst 2) and the daily quota (bls keyless: 10 a day, in quota.json)
        Rig rig(dir);
        for (int y = 2024; y <= 2026; ++y)
            rig.Submit(rig.Req("treasury-rates", "/resource-center/data-chart-center/interest-rates/daily-treasury-rates.csv/" + std::to_string(y) + "/all", {},
                               netfeed::kDecodeCsv));
        rig.net.next.body = "Date,x\n1/1/2026,1\n";
        rig.Work();
        ExpectEq(rig.net.calls, 2, "the burst of 2 goes at once");
        Expect(rig.net.timeouts.size() == 2 && rig.net.timeouts[0] == 45000, "treasury-rates allows its slow host 45 s (timeoutSec)");
        uint64_t waited = 0;
        while (rig.net.calls < 3 && waited < 60000) {
            const uint64_t w = rig.e->Step();  // a worker waits at most 1 s at a time
            Expect(w <= 1000, "a worker never sleeps more than 1 s");
            rig.ms += w;
            waited += w;
        }
        Expect(waited >= 9000 && waited <= 10000, "the third waited about 10 s for its token: " + std::to_string(waited));
        ExpectEq(rig.net.calls, 3, "then it goes");
        rig.Work();
        Expect(rig.Take().size() == 3, "three answers");
        rig.net.next.body = "{}";
        int refused = 0;
        for (int i = 0; i < 11; ++i) {
            rig.ms += 7000;  // keep the bucket (10/min) out of the way
            rig.Submit(rig.Req("bls", "/publicAPI/v2/timeseries/data/CUUR0000SA0" + std::string(1, static_cast<char>('A' + i))));
            for (const auto& x : rig.Run()) refused += !x.outcome->ok && x.outcome->error == "rate";
        }
        ExpectEq(rig.net.calls, 13, "10 bls requests reach the network");
        ExpectEq(refused, 1, "the 11th is refused: the daily quota is used up");
        const std::string q = ReadAll(dir + L"\\quota.json");
        Expect(q.find("\"bls\": 10") != std::string::npos, "quota.json counts 10 bls requests: " + q);
        Rig again(dir);  // a restart keeps the count
        again.unix = rig.unix;
        again.Submit(again.Req("bls", "/publicAPI/v2/timeseries/data/CUUR0000SA0Z"));
        auto r = again.Run();
        Expect(r.size() == 1 && r[0].outcome->error == "rate" && again.net.calls == 0, "the quota survives a restart");
        again.unix += 86400;
        again.Submit(again.Req("bls", "/publicAPI/v2/timeseries/data/CUUR0000SA0Z"));
        r = again.Run();
        Expect(r.size() == 1 && r[0].outcome->ok, "a new UTC day has a new quota");
    }
    {
        // ---- the match gate
        Rig rig;
        rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "GBP"}}));
        rig.Run();
        netfeed::Engine::Gate g;
        g.inMatch = true;
        g.allowInMatch = false;
        rig.e->SetGate(g);
        rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "CAD"}}));
        rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "GBP"}}));
        auto r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->cached, "AllowInMatch=0: a cached copy still answers");
        ExpectEq(rig.net.calls, 1, "AllowInMatch=0: the network waits");
        g.allowInMatch = true;
        g.myTurn = true;
        rig.e->SetGate(g);
        netfeed::Request low = rig.Req("frankfurter", "/v1/latest", {{"base", "AUD"}});
        low.prio = netfeed::Prio::Low;
        rig.Submit(std::move(low));
        r = rig.Run();
        Expect(r.size() == 1 && rig.net.calls == 2, "on my turn a normal request goes");
        ExpectEq(rig.e->GetStats().queued, 1, "and a low-priority one waits");
        g.myTurn = false;
        g.matchKBps = 1;
        rig.e->SetGate(g);
        rig.net.next.body = std::string(4096, ' ') + "{}";
        r = rig.Run();
        ExpectEq(rig.net.calls, 3, "after my turn it goes");
        rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "NZD"}}));
        uint64_t held = 0;
        while (rig.net.calls == 3 && held < 60000) {
            const uint64_t w = rig.e->Step();
            rig.ms += w;
            held += w;
        }
        Expect(held >= 1500 && held <= 3000, "MatchKBps: a 4 KB answer at 1 KB/s held the next request about 2 s: " + std::to_string(held));
        ExpectEq(rig.net.calls, 4, "then it goes");
        rig.e->SetGate(netfeed::Engine::Gate{});
    }
    {
        // ---- cancel, keys never logged, the SEC contact only for sec hosts, link ids
        Rig rig;
        const uint32_t id = rig.Submit(rig.Req("frankfurter", "/v1/latest", {{"base", "SEK"}}), "c");
        Expect(!rig.e->Cancel("other", id), "another mod cannot cancel");
        Expect(rig.e->Cancel("c", id), "the mod cancels its request");
        Expect(!rig.e->Cancel("c", id), "only once");
        auto r = rig.Run();
        Expect(r.size() == 1 && !r[0].outcome->ok && r[0].outcome->error == "cancelled", "the callback learns it was cancelled");
        ExpectEq(rig.net.calls, 0, "a cancelled request is never sent");

        netfeed::Request k = rig.Req("twelvedata", "/price", {{"symbol", "NVDA"}});
        k.key = "0123456789abcdef0123456789abcdef";
        rig.Submit(std::move(k));
        rig.Run();
        Expect(!rig.net.urls.empty() && rig.net.urls.back() == "https://api.twelvedata.com/price?apikey=0123456789abcdef0123456789abcdef&symbol=NVDA",
               "the key goes on the wire under its slot");
        bool leaked = false;
        for (const std::string& l : rig.log) leaked |= l.find("0123456789abcdef") != std::string::npos;
        Expect(!leaked && !rig.log.empty() && rig.log.back().find("<key>") != std::string::npos, "the log line never holds the key");
        Expect(netfeed::CacheKey("twelvedata", "/price", {{"symbol", "NVDA"}}) != std::string(), "the cache key has no key");

        netfeed::Request sec = rig.Req("rss-sec", "/news/pressreleases.rss", {}, netfeed::kDecodeRss);
        sec.contact = "Jane Player jane@example.com";
        rig.net.next.body = Fixture("rss-fed.xml");
        rig.Submit(std::move(sec));
        r = rig.Run();
        Expect(!rig.net.agents.empty() && rig.net.agents.back() == "Melange/0.18.0 (+https://github.com/JaminB/melange) Jane Player jane@example.com",
               "the SEC contact is appended for www.sec.gov");
        Expect(r.size() == 1 && r[0].outcome->ok && r[0].outcome->linkIds.size() == 6, "an RSS answer lists its link ids");
        if (r.size() == 1 && !r[0].outcome->linkIds.empty()) {
            const auto& [url, lid] = r[0].outcome->linkIds[0];
            ExpectEq(rig.e->LinkUrl(lid), url, "LinkUrl gives the link back");
            const dec::Tree& t = r[0].outcome->data->tree;
            ExpectEq(Num(t, At(t, Nth(t, At(t, t.root, "items"), 1), "linkId")), static_cast<double>(lid), "the item carries its linkId");
        }
        Expect(rig.e->LinkUrl(999999).empty(), "an unknown link id gives nothing");
        // The same link again (GDELT and a refetch) keeps its id.
        rig.net.next.body = Fixture("gdelt-doc-artlist.json");
        rig.Submit(rig.Req("gdelt-doc", "/api/v2/doc/doc", {{"query", "rates"}, {"mode", "artlist"}, {"format", "json"}}));
        r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->ok && r[0].outcome->linkIds.size() == 3 &&
                   r[0].outcome->linkIds[0].second == r[0].outcome->linkIds[2].second,
               "GDELT: 3 https urls, the repeated one with the same id");

        rig.net.next.body = "<html>not json</html>";
        rig.Submit(rig.Req("kraken", "/0/public/Ticker", {{"pair", "XBTUSD"}}));
        r = rig.Run();
        Expect(r.size() == 1 && !r[0].outcome->ok && r[0].outcome->error == "decode", "a body that does not decode is error = decode");
        rig.net.next.body = "{\"ok\": true}";
        rig.Submit(rig.Req("kraken", "/0/public/Ticker", {{"pair", "XBTUSD"}}));
        r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->ok && !r[0].outcome->cached, "and it was not cached");
        rig.net.next.status = 302;
        rig.Submit(rig.Req("kraken", "/0/public/OHLC", {{"pair", "XBTUSD"}}));
        r = rig.Run();
        Expect(r.size() == 1 && r[0].outcome->error == "status" && r[0].outcome->status == 302, "a redirect is an error with its status");
    }
    {
        // ---- the memory LRU stays within its size
        Rig rig(L"", 20000);
        rig.net.next.body = "{\"pad\": \"" + std::string(6000, 'x') + "\"}";
        for (int i = 0; i < 10; ++i) rig.Submit(rig.Req("kraken", "/0/public/Ticker", {{"pair", "P" + std::to_string(i)}}));
        rig.ms += 600000;
        for (int i = 0; i < 40; ++i) {
            rig.ms += 3000;
            rig.Work();
        }
        Expect(rig.Take().size() == 10, "ten answers");
        Expect(rig.e->MemBytes() <= 20000, "the memory cache stays under its size: " + std::to_string(rig.e->MemBytes()));
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
