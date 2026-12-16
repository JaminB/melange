// sandbox_selftest cases for wum.ai (Melange 0.18). Included in the test file's anonymous namespace after the helpers
// (SetMod, Eval, Frames, Expect, ExpectEq); defines TestAi(), run before the docs check. The host is a fake
// (sandbox_fakes_ai.inc), so these cases cover the binding: the [AI] ToolMods gate, argument types and sizes, the click
// (needed and used up by ask and registerClaude, kept when the host refuses), owner-only melange.ai events, cancel,
// status and connectInfo.
void TestAi() {
    namespace fa = fake_ai;
    auto starts = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
    auto has = [](const std::string& s, const char* p) { return s.find(p) != std::string::npos; };

    // ---- the namespace
    ExpectEq(Eval(nullptr, "return type(wum.ai)"), "table", "wum.ai exists");
    Expect(starts(Eval(nullptr, "return pcall(function() wum.ai.ask = print end)"), "false"), "wum.ai is frozen");
    fa::g_status.backend = "claude-code";
    fa::g_status.model = "claude-opus-5-5";
    fa::g_status.claudeFound = true;
    fa::g_status.claudeVersion = "2.1.332 (Claude Code)";
    fa::g_status.claudePath = "C:\\Users\\p\\.local\\bin\\claude.exe";
    fa::g_status.oasis = true;
    ExpectEq(Eval(nullptr, "local s = wum.ai.status() return s.backend .. ' ' .. s.model .. ' ' .. tostring(s.claude.found) .. ' ' .. "
                           "s.claude.version .. ' ' .. s.apiKey .. ' ' .. tostring(s.busy) .. ' ' .. tostring(s.oasis) .. ' ' .. "
                           "tostring(s.reason)"),
             "claude-code claude-opus-5-5 true 2.1.332 (Claude Code) unset false true nil", "status() in the console");
    for (const char* fn : {"ask({prompt = 'x'})", "cancel(1)", "registerClaude()", "requestKey()"})
        Expect(has(Eval(nullptr, std::string("return pcall(function() return wum.ai.") + fn + " end)"), "needs a mod context"),
               std::string(fn) + " needs a mod context");

    SetMod("aimod", "evs = {} wum.events.on('melange.ai', function(e) evs[#evs + 1] = e.type .. ':' .. tostring(e.job) .. ':' .. "
                    "tostring(e.kind or e.reason or e.text) end)");
    SetMod("ainot", "evs = {} wum.events.on('melange.ai', function(e) evs[#evs + 1] = e.type end)");
    Expect(sandbox::LoadMod("aimod") && sandbox::LoadMod("ainot"), "ai mods load");

    // ---- only [AI] ToolMods
    const size_t asks0 = fa::g_asks.size();
    input::gesture::Mark("ainot", true);
    for (const char* call :
         {"wum.ai.status()", "wum.ai.ask{prompt = 'x'}", "wum.ai.cancel(1)", "wum.ai.connectInfo()", "wum.ai.registerClaude()", "wum.ai.requestKey()"})
        ExpectEq(Eval("ainot", std::string("local a, b = ") + call + " return tostring(a) .. ':' .. tostring(b)"), "nil:not-allowed",
                 std::string(call) + " outside ToolMods: not-allowed");
    Expect(fa::g_asks.size() == asks0 && fa::g_registers.empty(), "the host never saw them");
    ExpectEq(Eval("aimod", "return wum.ai.status().backend"), "claude-code", "status() for a ToolMods mod");

    // ---- argument types raise, bad values are nil, reason
    for (const char* bad : {"wum.ai.ask('x')", "wum.ai.ask{}", "wum.ai.ask{prompt = 5}", "wum.ai.ask{prompt = 'x', system = {}}",
                            "wum.ai.ask{prompt = 'x', tools = 'landsraad_'}", "wum.ai.ask{prompt = 'x', tools = {5}}",
                            "wum.ai.ask{prompt = 'x', maxTurns = 'many'}", "wum.ai.cancel('x')"})
        Expect(starts(Eval("aimod", std::string("return pcall(function() return ") + bad + " end)"), "false"),
               std::string(bad) + " raises");
    input::gesture::Mark("aimod", true);
    for (const char* inv : {"{prompt = ''}", "{prompt = '   '}", "{prompt = 'x', tools = {'Bash'}}", "{prompt = 'x', tools = {'a,b'}}",
                            "{prompt = 'x', maxTurns = 0}", "{prompt = 'x', maxTurns = 1.5}", "{prompt = 'x', maxTurns = 101}"})
        ExpectEq(Eval("aimod", std::string("local a, b = wum.ai.ask") + inv + " return tostring(a) .. ':' .. tostring(b)"),
                 "nil:invalid", std::string("ask") + inv + ": invalid");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = string.rep('x', 4001)} return tostring(a) .. ':' .. tostring(b)"),
             "nil:too-long", "a prompt over 4000 bytes");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = 'x', system = string.rep('s', 16385)} "
                           "return tostring(a) .. ':' .. tostring(b)"),
             "nil:too-long", "a system text over 16 KB");
    Expect(fa::g_asks.size() == asks0, "invalid asks never reach the host");

    // ---- the click
    input::gesture::Clear("aimod");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = 'only melee'} return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "ask without a click");
    Expect(!fa::g_asks.empty() && !fa::g_asks.back().gesture, "the host was told there was no click");
    input::gesture::Mark("aimod", false);
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = 'only melee'} return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "a click that is not consent-grade does not count");
    input::gesture::Mark("aimod", true);
    fa::g_askReason = "in-match";
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = 'only melee'} return tostring(a) .. ':' .. tostring(b)"), "nil:in-match",
             "the host's reason comes back");
    Expect(input::gesture::Recent("aimod", 2000), "a refused ask keeps the click");
    fa::g_askReason.clear();
    const std::string job = Eval("aimod", "return wum.ai.ask{prompt = 'only melee for 3 turns', system = 'Rules text.', "
                                          "tools = {'landsraad_', 'test_state'}, maxTurns = 8}");
    ExpectEq(job, "1", "ask right after a click: the job id");
    const ai::AskReq& r = fa::g_asks.back();
    Expect(r.mod == "aimod" && r.prompt == "only melee for 3 turns" && r.system == "Rules text." && r.maxTurns == 8 && r.gesture &&
               r.tools == std::vector<std::string>{"landsraad_", "test_state"},
           "the host got the request as given");
    Expect(!input::gesture::Recent("aimod", 60000, false), "ask used up the click");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = 'again'} return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "one click, one job");

    // ---- events go to the asking mod only
    fa::Emit("aimod", R"({"type":"started","job":1,"backend":"claude-code","model":"claude-opus-5-5"})");
    fa::Emit("aimod", R"({"type":"step","job":1,"kind":"tool","tool":"landsraad_get_rules","summary":"{}"})");
    fa::Emit("aimod",
             R"({"type":"done","job":1,"text":"Done.","usage":{"inputTokens":10,"outputTokens":5,"cacheRead":0,"costUSD":0.12},"turns":3})");
    Frames(1);
    ExpectEq(Eval("aimod", "return table.concat(evs, ' ')"), "started:1:nil step:1:tool done:1:Done.", "melange.ai events in order");
    ExpectEq(Eval("ainot", "return #evs"), "0", "other mods get none");

    // ---- cancel
    ExpectEq(Eval("aimod", "return tostring(wum.ai.cancel(1))"), "true", "cancel the running job");
    ExpectEq(Eval("aimod", "return tostring(wum.ai.cancel(99))"), "false", "cancel an unknown job");
    Expect(fa::g_cancels.size() == 2 && fa::g_cancels[0] == std::make_pair(std::string("aimod"), 1u), "cancel passed the mod and the id");

    // ---- connectInfo, registerClaude
    fa::g_connect.command = "claude mcp add --scope user melange -- \"C:\\G\\Melange.exe\" --mcp";
    fa::g_connect.melangeExe = "C:\\G\\Melange.exe";
    fa::g_connect.claudeFound = true;
    fa::g_connect.claudeVersion = "2.1.332 (Claude Code)";
    fa::g_connect.registered = -1;
    ExpectEq(Eval("aimod", "local c = wum.ai.connectInfo() return c.command .. '|' .. c.melangeExe .. '|' .. tostring(c.claudeFound) .. "
                           "'|' .. tostring(c.registered)"),
             "claude mcp add --scope user melange -- \"C:\\G\\Melange.exe\" --mcp|C:\\G\\Melange.exe|true|nil",
             "connectInfo, registered unknown");
    fa::g_connect.registered = 0;
    ExpectEq(Eval("aimod", "return tostring(wum.ai.connectInfo().registered)"), "false", "connectInfo, not registered");
    input::gesture::Clear("aimod");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.registerClaude() return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "registerClaude without a click");
    input::gesture::Mark("aimod", true);
    ExpectEq(Eval("aimod", "return tostring(wum.ai.registerClaude())"), "true", "registerClaude after a click");
    Expect(!input::gesture::Recent("aimod", 60000, false), "registerClaude used up the click");
    fa::Emit("aimod", R"({"type":"register","ok":true,"message":"Added stdio MCP server melange"})");
    Frames(1);
    Expect(has(Eval("aimod", "return evs[#evs]"), "register:nil:"), "the register event arrives");

    // ---- requestKey: gated by the click like ask(), the text never passes through Lua
    ExpectEq(Eval("ainot", "local a, b = wum.ai.requestKey() return tostring(a) .. ':' .. tostring(b)"), "nil:not-allowed",
             "requestKey for a mod outside ToolMods");
    input::gesture::Clear("aimod");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.requestKey() return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "requestKey without a click");
    input::gesture::Mark("aimod", true);
    fa::g_keyReason = "busy";
    ExpectEq(Eval("aimod", "local a, b = wum.ai.requestKey() return tostring(a) .. ':' .. tostring(b)"), "nil:busy",
             "requestKey while another modal is open");
    Expect(input::gesture::Recent("aimod", 60000, false), "a refused requestKey keeps the click");
    fa::g_keyReason.clear();
    ExpectEq(Eval("aimod", "return tostring(wum.ai.requestKey())"), "true", "requestKey after a click");
    Expect(!input::gesture::Recent("aimod", 60000, false), "requestKey used up the click");
    fa::Emit("aimod", R"({"type":"key","state":"set"})");
    Frames(1);
    Expect(has(Eval("aimod", "return evs[#evs]"), "key:nil:"), "the key event arrives");

    // ---- a tap on the paired phone counts as the click of one ask(), inside the mod's phone method and nowhere else
    namespace oa = melange::oasis;
    auto tap = [&](const char* name, int client = oa::kFakePhone) { return oa::FakeCall(name, client); };
    auto body = [](const oa::Result& r) { return r.ok ? r.json : "!" + std::to_string(r.code); };
    auto gestured = [&] { return !fa::g_asks.empty() && fa::g_asks.back().gesture; };
    input::gesture::Clear("aimod");
    input::gesture::Clear("ainot");
    fa::g_askReason.clear();
    fa::g_status.phone = true;
    ExpectEq(Eval("aimod", "return tostring(wum.ai.status().phone)"), "true", "status().phone");
    const std::string ask = "local function try(p) local a, b = wum.ai.ask{prompt = p or 'x'} return tostring(b or 'job') end ";
    Eval("aimod", ask + "wum.web.phoneMethod('one', function() return {r = try()} end, {ask = true}) "
                        "wum.web.phoneMethod('two', function() return {r = try() .. ' ' .. try()} end, {ask = true}) "
                        "wum.web.phoneMethod('plain', function() return {r = try()} end) "
                        "wum.web.method('open', function() return {r = try()} end) "
                        "wum.web.phoneMethod('keep', function() "
                        "  kept = coroutine.create(function() coroutine.yield() late = try() end) coroutine.resume(kept) "
                        "  wum.timers.after(0, function() timed = try() end) return {} end, {ask = true}) "
                        "wum.web.phoneMethod('other', function() "
                        "  local a, b = wum.ai.registerClaude() local c, d = wum.ai.requestKey() return {r = tostring(b) .. ' ' .. tostring(d)} end, {ask = true}) "
                        "wum.web.phoneMethod('boom', function() error('x') end, {ask = true}) "
                        "wum.web.phoneMethod('media', function() local a, b = wum.media.install() return {r = tostring(b)} end, {ask = true})");
    Eval("ainot", ask + "wum.web.phoneMethod('one', function() return {r = try()} end, {ask = true})");
    Expect((oa::FakeFlags("mod.aimod.one") & oa::kRpcMutating) != 0, "a phone method is refused while Oasis is read-only");
    Expect((oa::FakeFlags("mod.aimod.open") & oa::kRpcMutating) == 0, "an ordinary method is as before");
    const size_t asks1 = fa::g_asks.size();
    for (const char* m : {"mod.aimod.one", "mod.aimod.plain"}) ExpectEq(body(tap(m, 3)), "!-32000", std::string(m) + ": another Oasis client is refused");
    Expect(fa::g_asks.size() == asks1, "and the mod never saw it");
    ExpectEq(body(tap("mod.aimod.one")), R"({"r":"job"})", "the phone's tap starts a job");
    Expect(gestured(), "the host was told there was a click");
    ExpectEq(body(tap("mod.aimod.two")), R"({"r":"job gesture"})", "one tap, one ask");
    fa::g_askReason = "busy";
    ExpectEq(body(tap("mod.aimod.two")), R"({"r":"busy gesture"})", "a refused ask uses the tap up too");
    fa::g_askReason.clear();
    ExpectEq(body(tap("mod.aimod.plain")), R"({"r":"gesture"})", "a phone method without ask is no click");
    ExpectEq(body(tap("mod.aimod.open")), R"({"r":"gesture"})", "an ordinary method is no click, even called by the phone");
    ExpectEq(Eval("aimod", "return (try or function() local a, b = wum.ai.ask{prompt = 'x'} return tostring(b) end)()"), "gesture", "nothing is left after the call");
    tap("mod.aimod.keep");
    Frames(2);
    ExpectEq(Eval("aimod", "coroutine.resume(kept) return tostring(late) .. ' ' .. tostring(timed)"), "gesture gesture", "not kept for a coroutine or a timer");
    ExpectEq(body(tap("mod.ainot.one")), R"({"r":"not-allowed"})", "a mod outside ToolMods gains nothing");
    ExpectEq(body(tap("mod.aimod.other")), R"({"r":"gesture gesture"})", "registerClaude and requestKey still need the mouse");
    const auto pack = fake_media::g_packState;
    fake_media::g_packState = media::pack::State::Missing;
    ExpectEq(body(tap("mod.aimod.media")), R"({"r":"gesture"})", "so does wum.media.install");
    fake_media::g_packState = pack;
    tap("mod.aimod.boom");
    ExpectEq(Eval("aimod", "local a, b = wum.ai.ask{prompt = 'x'} return tostring(b)"), "gesture", "nothing is left after an error");
    {
        sandbox::phonetap::Grant g("aimod");
        ExpectEq(Eval("ainot", "local a, b = wum.ai.ask{prompt = 'x'} return tostring(b)"), "not-allowed", "another mod, while a tap is out");
        Expect(!sandbox::phonetap::Take("ainot") && !sandbox::phonetap::Take(""), "a tap is for one mod");
        sandbox::phonetap::g_at -= 2001;
        Expect(!sandbox::phonetap::Take("aimod"), "a tap older than 2 s is none");
    }
    fa::g_status.phone = false;
    const size_t asks2 = fa::g_asks.size();
    ExpectEq(body(tap("mod.aimod.one")), "!-32000", "[AI] Phone=0: the method is refused");
    Expect(fa::g_asks.size() == asks2, "and nothing is asked");
    Expect(starts(Eval("aimod", "return pcall(wum.web.phoneMethod, 'bad', function() end, 'ask')"), "false"), "phoneMethod options must be a table");
    Expect(starts(Eval(nullptr, "return pcall(wum.web.phoneMethod, 'bad', function() end)"), "false"), "phoneMethod needs a mod context");
    sandbox::UnloadMod("aimod");
    sandbox::UnloadMod("ainot");
    ExpectEq(body(tap("mod.aimod.one")), "!-32601", "unloading takes the methods away");
}
