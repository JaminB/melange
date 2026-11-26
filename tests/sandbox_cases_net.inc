// sandbox_selftest cases for wum.net (Melange 0.18.0). Included in the test file's anonymous namespace after the helpers
// (SetMod, Eval, Expect, ExpectEq); defines TestNet(), run before the docs check. netfeed's host is a fake
// (sandbox_fakes_net.inc), so these cases cover the binding: the namespace is frozen, the calling mod's id reaches the
// host, and every reason comes back as false plus the reason string.
void TestNet() {
    namespace fn = fake_net;
    auto starts = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
    ExpectEq(Eval(nullptr, "return type(wum.net)"), "table", "wum.net exists");
    Expect(starts(Eval(nullptr, "return pcall(function() wum.net.available = print end)"), "false"), "wum.net is frozen");
    Expect(starts(Eval(nullptr, "return pcall(function() wum.net.x = 1 end)"), "false"), "no new fields in wum.net");
    ExpectEq(Eval(nullptr, "local a, b = wum.net.available() return tostring(a) .. ':' .. tostring(b)"), "false:undeclared",
             "the console is undeclared");

    SetMod("netm", "x = 1");
    SetMod("netn", "x = 1");
    Expect(sandbox::LoadMod("netm") && sandbox::LoadMod("netn"), "net mods load");
    fn::g_reasons["netm"] = "consent";
    fn::g_asked.clear();
    ExpectEq(Eval("netm", "local a, b = wum.net.available() return tostring(a) .. ':' .. tostring(b)"), "false:consent",
             "available() before the player answered");
    Expect(!fn::g_asked.empty() && fn::g_asked.back() == "netm", "the calling mod's id reaches the host");
    ExpectEq(Eval("netn", "local a, b = wum.net.available() return tostring(a) .. ':' .. tostring(b)"), "false:undeclared",
             "a mod without network is undeclared");
    for (const char* reason : {"offline", "consent", "undeclared"}) {
        fn::g_reasons["netm"] = reason;
        ExpectEq(Eval("netm", "local a, b = wum.net.available() return tostring(a) .. ':' .. tostring(b)"),
                 std::string("false:") + reason, std::string("available() passes the reason ") + reason);
    }
    fn::g_reasons["netm"] = "";
    ExpectEq(Eval("netm", "local a, b = wum.net.available() return tostring(a) .. ':' .. tostring(b)"), "true:nil",
             "available() once allowed: true and no reason");
    for (const char* g : {"disabled", "unavailable"}) {
        fn::g_global = g;
        ExpectEq(Eval("netm", "local a, b = wum.net.available() return tostring(a) .. ':' .. tostring(b)"), std::string("false:") + g,
                 std::string("available() when netfeed is ") + g);
    }
    fn::g_global.clear();
    sandbox::UnloadMod("netm");
    sandbox::UnloadMod("netn");
}
