// sandbox_selftest cases for wum.net (Melange 0.18.0). Included in the test file's anonymous namespace after the helpers
// (SetMod, Eval, Expect, ExpectEq); defines TestNet(), run before the docs check. netfeed's host is a fake
// (sandbox_fakes_net.inc) over a real engine with a fake transport, so these cases cover the binding: the namespace is
// frozen, the calling mod's id reaches the host, every refusal comes back as nil plus the reason, answers arrive as
// decoded tables once, a reload drops the old generation's callbacks, and the 17th waiting request of a mod is "busy".
void TestNet() {
    namespace fn = fake_net;
    auto starts = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
    auto pair = [](const std::string& expr) { return "local a, b = " + expr + " return tostring(a) .. ':' .. tostring(b)"; };
    // A refusal with a detail also writes a warning to the mod's log, which Eval captures above the result.
    auto last = [](const std::string& s) {
        const size_t nl = s.rfind('\n');
        return nl == std::string::npos ? s : s.substr(nl + 1);
    };
    fn::Reset();
    ExpectEq(Eval(nullptr, "return type(wum.net)"), "table", "wum.net exists");
    for (const char* f : {"available", "sources", "fetch", "cancel", "stats", "pasteKey", "clearKey", "setContact", "openLink"})
        ExpectEq(Eval(nullptr, std::string("return type(wum.net.") + f + ")"), "function", std::string("wum.net.") + f);
    Expect(starts(Eval(nullptr, "return pcall(function() wum.net.available = print end)"), "false"), "wum.net is frozen");
    Expect(starts(Eval(nullptr, "return pcall(function() wum.net.x = 1 end)"), "false"), "no new fields in wum.net");
    ExpectEq(Eval(nullptr, pair("wum.net.available()")), "false:undeclared", "the console is undeclared");
    ExpectEq(Eval(nullptr, "return #wum.net.sources()"), "0", "the console has no sources");
    Expect(starts(Eval(nullptr, "return wum.net.fetch('frankfurter', {path = '/v1/latest'})"), "ERR:"), "fetch needs a mod context");

    SetMod("netm", "x = 1");
    SetMod("netn", "x = 1");
    Expect(sandbox::LoadMod("netm") && sandbox::LoadMod("netn"), "net mods load");
    fn::g_reasons["netm"] = "consent";
    fn::g_asked.clear();
    ExpectEq(Eval("netm", pair("wum.net.available()")), "false:consent", "available() before the player answered");
    Expect(!fn::g_asked.empty() && fn::g_asked.back() == "netm", "the calling mod's id reaches the host");
    ExpectEq(Eval("netn", pair("wum.net.available()")), "false:undeclared", "a mod without network is undeclared");
    for (const char* reason : {"offline", "consent", "undeclared"}) {
        fn::g_reasons["netm"] = reason;
        ExpectEq(Eval("netm", pair("wum.net.available()")), std::string("false:") + reason, std::string("available() passes the reason ") + reason);
        ExpectEq(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest'})")), std::string("nil:") + reason,
                 std::string("fetch() refuses with ") + reason);
    }
    fn::g_reasons["netm"] = "";
    ExpectEq(Eval("netm", pair("wum.net.available()")), "true:nil", "available() once allowed: true and no reason");
    for (const char* g : {"disabled", "unavailable"}) {
        fn::g_global = g;
        ExpectEq(Eval("netm", pair("wum.net.available()")), std::string("false:") + g, std::string("available() when netfeed is ") + g);
        ExpectEq(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest'})")), std::string("nil:") + g,
                 std::string("fetch() when netfeed is ") + g);
    }
    fn::g_global.clear();

    // ---- sources()
    fn::g_declared["netm"] = {"frankfurter", "rss-fed", "yahoo-chart", "twelvedata"};
    ExpectEq(Eval("netm", "local s = wum.net.sources() local o = {} for i, v in ipairs(s) do o[i] = v.id .. '=' .. v.state end "
                          "return table.concat(o, ' ')"),
             "frankfurter=ok rss-fed=ok yahoo-chart=not-allowed twelvedata=needs-key", "sources(): declared order and states");
    ExpectEq(Eval("netm", "local s = wum.net.sources()[1] return s.host .. ' ' .. s.risk .. ' ' .. tostring(s.allowed) .. ' ' .. "
                          "tostring(s.needsKey) .. ' ' .. type(s.attribution) .. ' ' .. tostring(s.key)"),
             "api.frankfurter.dev low true false string nil", "a source row: host, risk, allowed, no key");

    // ---- refusals: nil plus the reason, never a Lua error
    ExpectEq(Eval("netm", pair("wum.net.fetch('coinbase', {path = '/products/BTC-USD/ticker'})")), "nil:undeclared",
             "a registry source the mod did not declare");
    ExpectEq(Eval("netm", pair("wum.net.fetch('no-such-source', {path = '/'})")), "nil:undeclared", "an unknown source");
    ExpectEq(Eval("netm", pair("wum.net.fetch('radio-browser', {path = '/json/stations/search'})")), "nil:undeclared",
             "an internal source is never a mod's");
    ExpectEq(Eval("netm", pair("wum.net.fetch('yahoo-chart', {path = '/v8/finance/chart/NVDA'})")), "nil:not-allowed",
             "a high-risk source the player has not turned on");
    ExpectEq(Eval("netm", pair("wum.net.fetch('twelvedata', {path = '/price', query = {symbol = 'NVDA'}})")), "nil:needs-key",
             "a key-required source without a key");
    ExpectEq(last(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v2/latest'})"))), "nil:path", "a path no pattern matches");
    ExpectEq(last(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/../latest'})"))), "nil:path", "a traversal path");
    ExpectEq(last(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'usd'}})"))), "nil:query",
             "a query value its pattern refuses");
    ExpectEq(last(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest', query = {url = 'https://evil.example'}})"))),
             "nil:query", "a query key the source does not list");
    ExpectEq(last(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest', query = {amount = 0/0}})"))), "nil:query",
             "a NaN query value");
    Expect(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v2/latest'})")).find("[warn] wum.net.fetch frankfurter: path (") == 0,
           "a refusal's detail goes to the mod's log");
    ExpectEq(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest', decode = 'csv'})")), "nil:decode",
             "a decoder the source does not allow");
    ExpectEq(Eval("netm", pair("wum.net.fetch('frankfurter', {path = '/v1/latest', decode = 'xml'})")), "nil:decode", "an unknown decoder");
    // wrong argument types raise
    for (const char* bad : {"wum.net.fetch(1, {path = '/v1/latest'})", "wum.net.fetch('frankfurter', '/v1/latest')",
                            "wum.net.fetch('frankfurter', {path = 5})", "wum.net.fetch('frankfurter', {path = '/v1/latest', query = 'base=USD'})",
                            "wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = {}}})",
                            "wum.net.fetch('frankfurter', {path = '/v1/latest', ttl = '60'})",
                            "wum.net.fetch('frankfurter', {path = '/v1/latest', priority = 'urgent'})",
                            "wum.net.fetch('frankfurter', {path = '/v1/latest'}, 'callback')", "wum.net.cancel('x')"})
        Expect(starts(Eval("netm", std::string("return pcall(function() ") + bad + " end)"), "false"), std::string("raises: ") + bad);
    Expect(fn::g_transport.calls == 0, "no refused request reached the transport");

    // ---- an answer: decoded once, on the main thread; the second call is a cache hit
    ExpectEq(Eval("netm", "R1 = nil ID1 = wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'USD', amount = 10}}, "
                          "function(r) R1 = r end) return type(ID1) .. ' ' .. tostring(R1)"),
             "number nil", "fetch() returns an id; the callback never runs inside fetch()");
    fn::Run();
    ExpectEq(Eval("netm", "return tostring(R1.ok) .. ' ' .. R1.status .. ' ' .. tostring(R1.cached) .. ' ' .. tostring(R1.stale) .. ' ' .. "
                          "R1.source .. ' ' .. R1.data.base .. ' ' .. R1.data.rates.EUR .. ' ' .. math.type(R1.data.rates.JPY)"),
             "true 200 false false frankfurter USD 0.91 integer", "the decoded answer");
    ExpectEq(Eval("netm", "return tostring(R1.data.note == wum.json.null) .. ' ' .. wum.json.encode(R1.data.list) .. ' ' .. "
                          "type(R1.linkIds) .. ' ' .. type(R1.fetchedAt) .. ' ' .. R1.bytes"),
             "true [] table number " + std::to_string(fn::g_transport.body.size()), "JSON null is wum.json.null, [] stays an array");
    Expect(fn::g_transport.calls == 1 && !fn::g_transport.urls.empty() &&
               fn::g_transport.urls.back() == "https://api.frankfurter.dev/v1/latest?amount=10&base=USD",
           "one GET to the source's host, the query canonical");
    ExpectEq(Eval("netm", "R2 = nil wum.net.fetch('frankfurter', {path = '/v1/latest', query = {amount = 10, base = 'USD'}}, "
                          "function(r) R2 = r end) return tostring(R2)"),
             "nil", "a cache hit is still delivered later, never re-entrantly");
    fn::Run();
    ExpectEq(Eval("netm", "return tostring(R2.ok) .. ' ' .. tostring(R2.cached) .. ' ' .. R2.data.rates.EUR"), "true true 0.91",
             "the second call reports cached = true");
    Expect(fn::g_transport.calls == 1, "the cache hit cost no request");

    // ---- two waiters for one key share one request (a join)
    ExpectEq(Eval("netm", "J1, J2 = nil, nil wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'EUR'}}, function(r) J1 = r end) "
                          "wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'EUR'}}, function(r) J2 = r end) return 'ok'"),
             "ok", "two fetches of one key");
    fn::Run();
    ExpectEq(Eval("netm", "return tostring(J1 and J1.ok) .. ' ' .. tostring(J2 and J2.ok) .. ' ' .. tostring(J1.cached)"), "true true false",
             "both waiters get the answer");
    Expect(fn::g_transport.calls == 2, "the joined waiters cost one request");

    // ---- cancel(): only the mod's own waiting request, and its callback learns it
    ExpectEq(Eval("netm", "C1 = nil CID = wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'JPY'}}, function(r) C1 = r end) "
                          "return tostring(wum.net.cancel(CID)) .. ' ' .. tostring(wum.net.cancel(CID)) .. ' ' .. tostring(wum.net.cancel(999999))"),
             "true false false", "cancel(): true once, false for an unknown id");
    fn::Run();
    ExpectEq(Eval("netm", "return C1.ok == false and C1.error or 'no'"), "cancelled", "the cancelled callback gets error = \"cancelled\"");
    ExpectEq(Eval("netm", "CX = wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'CHF'}}) return 'ok'"), "ok",
             "a fetch without a callback");
    fn::g_reasons["netn"] = "";
    fn::g_declared["netn"] = {"frankfurter"};
    ExpectEq(Eval("netn", "return tostring(wum.net.cancel(" + Eval("netm", "return CX") + "))"), "false", "another mod cannot cancel it");
    fn::Run();

    // ---- stats()
    ExpectEq(Eval("netm", "local s = wum.net.stats() return s.requests .. ' ' .. s.hits .. ' ' .. s.inFlight .. ' ' .. "
                          "s.perSource.frankfurter.requests .. ' ' .. tostring(s.perSource['rss-fed'] ~= nil) .. ' ' .. tostring(s.perSource.coinbase)"),
             "6 1 0 6 true nil", "stats(): totals and the mod's own sources");

    // ---- the 17th waiting request of one mod is "busy"; another mod is not held back
    fn::g_reasons["netb"] = "";
    fn::g_declared["netb"] = {"frankfurter"};
    SetMod("netb", "x = 1");
    Expect(sandbox::LoadMod("netb"), "netb loads");
    ExpectEq(Eval("netb", "local codes = {} local out = {} for i = 1, 17 do "
                          "  local base = string.char(65 + (i - 1) // 26, 65 + (i - 1) % 26, 65) "
                          "  local id, why = wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = base}}, function() end) "
                          "  out[i] = id and 'id' or why end return out[16] .. ' ' .. out[17]"),
             "id busy", "16 waiting requests are accepted, the 17th is busy");
    ExpectEq(Eval("netm", pair("type(wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'SEK'}}))")), "number:nil",
             "another mod still fetches");
    ExpectEq(Eval("netb", pair("wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'AAA'}}, function() end)")),
             "nil:busy", "joining a waiting request still counts for the mod");
    sandbox::UnloadMod("netb");
    ExpectEq(std::to_string(fn::Eng().Pending("netb")), "0", "unloading drops the mod's waiting requests");
    fn::Run();

    // ---- a reload drops the old generation's callbacks; the new generation's still arrive
    fn::g_reasons["netr"] = "";
    fn::g_declared["netr"] = {"frankfurter"};
    SetMod("netr", "OLD = 'waiting' wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'NOK'}}, function(r) OLD = 'ran' "
                   "_G.LEAK = 'old callback ran' end)");
    Expect(sandbox::LoadMod("netr"), "netr loads");
    const size_t gensBefore = fn::g_cancelGens.size();
    SetMod("netr", "NEW = 'waiting' wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'NOK'}}, function(r) "
                   "NEW = r.ok and 'ran' or r.error end)");
    Expect(sandbox::ReloadMod("netr"), "netr reloads");
    Expect(fn::g_cancelGens.size() == gensBefore + 1 && fn::g_cancelGens.back().first == "netr", "the reload calls CancelGen for the old generation");
    fn::Run();
    ExpectEq(Eval("netr", "return tostring(NEW) .. ' ' .. tostring(OLD) .. ' ' .. tostring(LEAK)"), "ran nil nil",
             "the new generation's answer arrives, the old callback never runs");
    // the same after the answer is already queued: an unload between the worker and the pump drops it
    ExpectEq(Eval("netr", "LATE = 'waiting' wum.net.fetch('frankfurter', {path = '/v1/latest', query = {base = 'DKK'}}, function(r) LATE = 'ran' end) return 'ok'"),
             "ok", "a request just before the unload");
    fn::Work();
    Expect(fn::Eng().ReadyCount() >= 1, "its answer is waiting for the pump");
    sandbox::UnloadMod("netr");
    Expect(fn::Eng().ReadyCount() == 0, "the unload removed the queued answer");
    fn::Run();

    // ---- keys, the SEC contact and links: every one needs a click; the key and the clipboard never reach Lua
    {
        const std::string dummy = "0123456789abcdefghijklmnopqrstuv";  // a dummy 32-character FRED-shaped key
        fn::g_reasons["netk"] = "";
        fn::g_declared["netk"] = {"fred-api", "rss-fed", "sec-data"};
        SetMod("netk", "x = 1");
        Expect(sandbox::LoadMod("netk"), "netk loads");
        fn::g_clipboard = dummy;
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('fred-api')")), "nil:gesture", "pasteKey without a click");
        ExpectEq(Eval("netk", pair("wum.net.clearKey('fred-api')")), "nil:gesture", "clearKey without a click");
        ExpectEq(Eval("netk", pair("wum.net.setContact('sec')")), "nil:gesture", "setContact without a click");
        ExpectEq(Eval("netk", pair("wum.net.openLink(1)")), "nil:gesture", "openLink without a click");
        Expect(fn::g_keys.empty() && fn::g_contactOpened == 0 && fn::g_opened.empty(), "nothing happened without a click");
        input::gesture::Mark("netk", false);
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('fred-api')")), "nil:gesture", "a click that is not consent-grade is no click");
        input::gesture::Mark("netk2", true);
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('fred-api')")), "nil:gesture", "another mod's click does not count");
        input::gesture::Mark("netk", true);
        // pasteKey
        ExpectEq(Eval("netk", "local r, why = wum.net.pasteKey('fred-api') return type(r) .. ' ' .. tostring(r and r.hint) .. ' ' .. tostring(why)"),
                 std::string("table \xE2\x80\xA6stuv nil"), "pasteKey after a click returns the hint");
        ExpectEq(fn::g_keys["fred-api"], dummy, "core stored the key");
        ExpectEq(Eval("netk", "local r = wum.net.pasteKey('fred-api') local o = {} for k, v in pairs(r) do o[#o + 1] = k end return table.concat(o, ',')"),
                 "hint", "the answer holds the hint only");
        ExpectEq(Eval("netk", "local r = wum.net.pasteKey('fred-api') return tostring(string.find(wum.json.encode(r), '" + dummy.substr(0, 12) + "', 1, true))"),
                 "nil", "the key is nowhere in what Lua got");
        Expect(Eval("netk", pair("wum.net.pasteKey('fred-api')")).find(dummy) == std::string::npos, "nor in its other results");
        ExpectEq(Eval("netk", "return tostring(wum.net.sources()[1].key)"), "nil", "sources() has no key field");
        fn::g_clipboard = "nothing like a key in here";
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('fred-api')")), "nil:invalid", "a clipboard with no key of the source's shape is refused");
        fn::g_clipboard.clear();
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('fred-api')")), "nil:clipboard", "an empty clipboard is refused");
        fn::g_clipboard = dummy;
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('rss-fed')")), "nil:undeclared", "a source without a key slot");
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('twelvedata')")), "nil:undeclared", "a source the mod did not declare");
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('no-such')")), "nil:undeclared", "an unknown source");
        Expect(starts(Eval("netk", "return wum.net.pasteKey(42)"), "ERR:"), "a source that is not a string raises");
        fn::g_reasons["netk"] = "consent";
        ExpectEq(Eval("netk", pair("wum.net.pasteKey('fred-api')")), "nil:consent", "no key before the player allowed the mod");
        fn::g_reasons["netk"] = "";
        ExpectEq(Eval("netk", pair("wum.net.clearKey('fred-api')")), "true:nil", "clearKey");
        Expect(fn::g_keys.empty(), "the key is gone");
        // setContact
        ExpectEq(Eval("netk", pair("wum.net.setContact('sec')")), "true:nil", "setContact opens the modal");
        Expect(fn::g_contactOpened == 1, "once");
        ExpectEq(Eval("netk", pair("wum.net.setContact('other')")), "nil:undeclared", "only 'sec' is a contact kind");
        fn::g_contactBusy = true;
        ExpectEq(Eval("netk", pair("wum.net.setContact('sec')")), "nil:unavailable", "another entry modal is open");
        fn::g_contactBusy = false;
        // openLink: an id core handed out opens (once per click); anything else is refused
        fn::g_transport.body = "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel><title>T</title>"
                               "<item><title>One</title><link>https://example.com/one</link></item></channel></rss>";
        ExpectEq(Eval("netk", "LINK = nil wum.net.fetch('rss-fed', {path = '/feeds/press_all.xml', decode = 'rss'}, function(r) "
                              "LINK = r.ok and r.data.items[1].linkId or tostring(r.error) end) return 'ok'"), "ok", "an rss fetch");
        fn::Run();
        ExpectEq(Eval("netk", "return type(LINK)"), "number", "the item carries a linkId");
        input::gesture::Mark("netk", true);
        ExpectEq(Eval("netk", pair("wum.net.openLink(999999)")), "nil:unknown", "an id core never handed out");
        ExpectEq(Eval("netk", pair("wum.net.openLink('https://evil.example/')")), "nil:unknown", "a URL is not an id");
        ExpectEq(Eval("netk", pair("wum.net.openLink(-1)")), "nil:unknown", "a negative id");
        ExpectEq(Eval("netk", pair("wum.net.openLink(0)")), "nil:unknown", "id 0");
        Expect(fn::g_opened.empty(), "no browser was started by a refusal");
        ExpectEq(Eval("netk", pair("wum.net.openLink(LINK)")), "true:nil", "a minted id opens");
        Expect(fn::g_opened.size() == 1 && fn::g_opened[0] == "https://example.com/one", "the https URL behind the id was opened");
        ExpectEq(Eval("netk", pair("wum.net.openLink(LINK)")), "nil:gesture", "openLink uses the click up");
        sandbox::UnloadMod("netk");
    }

    sandbox::UnloadMod("netm");
    sandbox::UnloadMod("netn");
    fn::Reset();
}
