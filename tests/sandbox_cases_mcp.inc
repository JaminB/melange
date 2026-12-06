// sandbox_selftest cases for wum.web.tool and the manifest loader (Melange 0.18). Included in the test file's anonymous
// namespace after the helpers; defines TestMcp(), run before the docs check. The Lua binding and the registry are real,
// Oasis is faked: the cases cover declared-only binding, results (structured, text, errors), argument checks, the call
// context, hot reload, unload, a bad manifest (tools off, mod loads) and the availability rules.
namespace mcpcase {
const char* kTools = R"json({"format":"melange-mcp-tools-1","tools":[
 {"name":"peek","title":"Peek","description":"Reads a thing.","inputSchema":{"type":"object","additionalProperties":false,
   "properties":{"which":{"enum":["applied","draft"]}}}},
 {"name":"poke","description":"Writes a thing.","mutating":true,"phases":["menu","lobby"],"inputSchema":{"type":"object",
   "additionalProperties":false,"required":["n"],"properties":{"n":{"type":"integer","minimum":0,"maximum":9}}}},
 {"name":"spin","description":"Never ends.","inputSchema":{"type":"object","additionalProperties":false}}]})json";

const char* kLua = R"lua(
wum.web.tool("peek", function(args, ctx)
  return {which = args.which or "none", caller = ctx.caller, client = ctx.client, job = ctx.job or "nojob",
          empty = wum.json.array{}, big = 9007199254740993}
end)
wum.web.tool("poke", function(args)
  if args.n == 7 then error("seven is unlucky") end
  if args.n == 8 then return nil, "eight refused" end
  if args.n == 6 then return {1, 2, 3} end
  return "poked " .. args.n
end)
wum.web.tool("spin", function() while true do end end)
)lua";

const char* kManifest = R"json(,"mcp":{"tools":"mcp/tools.json","instructions":"mcp/instructions.md"})json";

const mcp::registry::ToolInfo* Find(const mcp::registry::Listing& l, const std::string& name) {
    for (const auto& t : l.tools)
        if (t.name == name) return &t;
    return nullptr;
}

mcp::registry::CallCtx Ctx(const char* client = "mcp", const char* caller = "external", const char* job = "") {
    mcp::registry::CallCtx c;
    c.client = client;
    c.caller = caller;
    c.job = job;
    return c;
}
}  // namespace mcpcase

std::string g_mcpPhase = "menu";
bool g_mcpAllowed = true;

void TestMcp() {
    namespace reg = mcp::registry;
    using namespace mcpcase;
    reg::ResetForTest();
    g_mcpPhase = "menu";
    g_mcpAllowed = true;
    reg::Env env;
    env.phase = [] { return g_mcpPhase; };
    env.modAllowed = [](const std::string&) { return g_mcpAllowed; };
    reg::SetEnv(env);

    const std::wstring dir = fake::g_modsDir + L"\\mcpmod";
    CreateDirectoryW(dir.c_str(), nullptr);
    WriteText(dir + L"\\mcp\\tools.json", kTools);
    WriteText(dir + L"\\mcp\\instructions.md", "Peek before you poke.");
    SetMod("mcpmod", kLua, kManifest);

    // ---- a mod that declares tools loads, and they are listed
    const uint64_t rev0 = reg::Rev();
    Expect(sandbox::LoadMod("mcpmod"), "mcpmod loads: " + StatusOf("mcpmod").error);
    ExpectEq(StatusOf("mcpmod").mcpError, "", "no manifest error");
    Expect(reg::Rev() > rev0, "loading bumps the revision");
    reg::Listing l = reg::List();
    const reg::ToolInfo* peek = Find(l, "mcpmod_peek");
    const reg::ToolInfo* poke = Find(l, "mcpmod_poke");
    Expect(l.tools.size() == 3 && peek && poke, "three tools listed under <modid>_<name>");
    Expect(peek && peek->available && peek->readOnly && !peek->mutating, "peek is available and read-only");
    Expect(poke && poke->available && poke->mutating, "poke is available and mutating");
    Expect(peek && peek->schemaJson.find("\"applied\"") != std::string::npos, "the schema is served");
    Expect(l.instructions.find("Peek before you poke.") != std::string::npos, "instructions are served");
    bool m = false;
    Expect(!reg::IsMutating("mcpmod_peek") && reg::IsMutating("mcpmod_poke"), "IsMutating follows the manifest");

    // ---- results: a table is a structured result, with exact integers and an empty array kept
    mcp::ToolResult r = reg::Call("mcpmod_peek", R"({"which":"draft"})", Ctx(), &m);
    Expect(!r.isError && !m, "peek runs: " + r.text);
    Expect(r.structuredJson.find("\"which\":\"draft\"") != std::string::npos, "structured result: " + r.structuredJson);
    Expect(r.structuredJson.find("\"empty\":[]") != std::string::npos, "an empty array stays an array");
    Expect(r.structuredJson.find("9007199254740993") != std::string::npos, "integers are exact");
    Expect(r.structuredJson.find("\"caller\":\"external\"") != std::string::npos && r.structuredJson.find("\"client\":\"mcp\"") != std::string::npos &&
               r.structuredJson.find("\"job\":\"nojob\"") != std::string::npos,
           "ctx for an external client: " + r.structuredJson);
    r = reg::Call("mcpmod_peek", "{}", Ctx("ai", "lobby-prompt", "j7"));
    Expect(r.structuredJson.find("\"caller\":\"lobby-prompt\"") != std::string::npos && r.structuredJson.find("\"job\":\"j7\"") != std::string::npos,
           "ctx for the lobby prompt: " + r.structuredJson);
    const std::string rj = reg::ResultJson(r);
    Expect(rj.find("\"structuredContent\":{") != std::string::npos && rj.find("\"isError\":false") != std::string::npos &&
               rj.find("\"type\":\"text\"") != std::string::npos,
           "the mcp.call result shape: " + rj);
    r = reg::Call("mcpmod_poke", R"({"n":3})", Ctx(), &m);
    Expect(!r.isError && m && r.text == "poked 3" && r.structuredJson.empty(), "a string is a text result: " + r.text);
    r = reg::Call("mcpmod_poke", R"({"n":6})", Ctx());
    Expect(!r.isError && r.text == "[1,2,3]" && r.structuredJson.empty(), "an array is text only: " + r.text);

    // ---- errors: error(...), nil + message, and the core's argument checks with hints
    r = reg::Call("mcpmod_poke", R"({"n":7})", Ctx());
    Expect(r.isError && r.text.find("seven is unlucky") != std::string::npos, "error() is an isError result: " + r.text);
    r = reg::Call("mcpmod_poke", R"({"n":8})", Ctx());
    Expect(r.isError && r.text == "eight refused", "nil, message is an isError result: " + r.text);
    Expect(StatusOf("mcpmod").disabledCallbacks == 0 && StatusOf("mcpmod").faults == 0, "an error() answer is not a fault");
    r = reg::Call("mcpmod_poke", R"({"n":12})", Ctx());
    ExpectEq(r.text, "args.n: must be at most 9", "range check");
    r = reg::Call("mcpmod_poke", R"({"n":"3"})", Ctx());
    ExpectEq(r.text, "args.n: must be an integer", "type check");
    r = reg::Call("mcpmod_poke", "{}", Ctx());
    ExpectEq(r.text, "args.n: is required", "required check");
    r = reg::Call("mcpmod_poke", R"({"n":3,"nn":1})", Ctx());
    Expect(r.isError && r.text.find("is not a known argument (did you mean n?)") != std::string::npos, "did-you-mean hint: " + r.text);
    r = reg::Call("mcpmod_peek", R"({"which":"other"})", Ctx());
    ExpectEq(r.text, "args.which: must be one of applied, draft", "enum check");
    r = reg::Call("mcpmod_peeek", "{}", Ctx());
    Expect(r.isError && r.text.find("unknown tool 'mcpmod_peeek'") != std::string::npos && r.text.find("did you mean mcpmod_peek") != std::string::npos,
           "unknown tool hint: " + r.text);
    r = reg::Call("mcpmod_peek", "[]", Ctx());
    Expect(r.isError && r.text.find("must be a JSON object") != std::string::npos, "arguments must be an object");

    // ---- a runaway handler is stopped; the answer says so
    r = reg::Call("mcpmod_spin", "{}", Ctx());
    Expect(r.isError && r.text.find("budget") != std::string::npos, "a runaway handler is an isError result: " + r.text);
    Frames(1);

    // ---- availability: phase, ToolMods
    g_mcpPhase = "match";
    l = reg::List();
    poke = Find(l, "mcpmod_poke");
    Expect(poke && !poke->available && poke->why.find("works in: menu, lobby") != std::string::npos, "phase rules: " + (poke ? poke->why : ""));
    r = reg::Call("mcpmod_poke", R"({"n":1})", Ctx());
    Expect(r.isError && r.text.find("not available") != std::string::npos, "an unavailable tool is refused: " + r.text);
    Expect(Find(l, "mcpmod_peek")->available, "peek works in a match");
    g_mcpPhase = "menu";
    g_mcpAllowed = false;
    l = reg::List();
    Expect(!Find(l, "mcpmod_peek")->available && Find(l, "mcpmod_peek")->why.find("[AI] ToolMods") != std::string::npos, "a mod outside ToolMods is unavailable");
    Expect(l.instructions.empty(), "its instructions are not served");
    g_mcpAllowed = true;

    // ---- hot reload: handlers are revoked and rebound, the revision moves
    const uint64_t rev1 = reg::Rev();
    SetMod("mcpmod", std::string(kLua) + "reloaded = true\n", kManifest);
    Expect(sandbox::ReloadMod("mcpmod"), "mcpmod reloads");
    Expect(reg::Rev() > rev1, "reload bumps the revision");
    r = reg::Call("mcpmod_poke", R"({"n":2})", Ctx());
    Expect(!r.isError && r.text == "poked 2", "the rebound handler works: " + r.text);
    // A failed reload keeps the old tools and handlers.
    SetMod("mcpmod", "x = = 1\n", kManifest);
    Expect(!sandbox::ReloadMod("mcpmod"), "a bad reload fails");
    r = reg::Call("mcpmod_poke", R"({"n":2})", Ctx());
    Expect(!r.isError && r.text == "poked 2", "a failed reload keeps the old handler");

    // ---- an undeclared name raises; a double bind raises
    SetMod("mcpmod2", "wum.web.tool('nope', function() end)\n", kManifest);
    WriteText(fake::g_modsDir + L"\\mcpmod2\\mcp\\tools.json", kTools);
    WriteText(fake::g_modsDir + L"\\mcpmod2\\mcp\\instructions.md", "x");
    Expect(!sandbox::LoadMod("mcpmod2"), "binding an undeclared tool fails the load");
    const std::string e2 = StatusOf("mcpmod2").error;
    Expect(e2.find("'nope' is not declared") != std::string::npos && e2.find("declared: peek, poke, spin") != std::string::npos, "the error names the declared tools: " + e2);
    SetMod("mcpmod2", "wum.web.tool('peek', function() end)\nwum.web.tool('peek', function() end)\n", kManifest);
    Expect(!sandbox::LoadMod("mcpmod2") && StatusOf("mcpmod2").error.find("already has a handler") != std::string::npos, "a second handler is refused");
    SetMod("mcpmod2", "wum.web.tool('peek', function() end)\n");  // no "mcp" block at all
    Expect(!sandbox::LoadMod("mcpmod2") && StatusOf("mcpmod2").error.find("declares no MCP tools") != std::string::npos, "a mod with no mcp block cannot bind tools");
    Expect(Find(reg::List(), "mcpmod2_peek") == nullptr, "nothing was published by the failed loads");

    // ---- two mods, one name ("clash" + a_b and "clash-a" + b are both clash_a_b): the second one's tools are off
    auto oneTool = [&](const char* id, const char* tool) {
        const std::wstring d = fake::g_modsDir + L"\\" + W(id);
        CreateDirectoryW(d.c_str(), nullptr);
        WriteText(d + L"\\mcp\\tools.json", std::string(R"json({"format":"melange-mcp-tools-1","tools":[{"name":")json") + tool +
                                                R"json(","description":"d","inputSchema":{"type":"object"}}]})json");
        SetMod(id, "x = 1\n", R"(,"mcp":{"tools":"mcp/tools.json"})");
    };
    oneTool("clash", "a_b");
    Expect(sandbox::LoadMod("clash") && StatusOf("clash").mcpError.empty(), "clash loads");
    oneTool("clash-a", "b");
    Expect(sandbox::LoadMod("clash-a"), "a mod with a clashing tool name still loads");
    Expect(StatusOf("clash-a").mcpError.find("already taken by mod 'clash'") != std::string::npos, "the clash is a Mods-page error: " + StatusOf("clash-a").mcpError);
    Expect(Find(reg::List(), "clash_a_b") && Find(reg::List(), "clash_a_b")->mod == "clash", "the first mod keeps the name");
    sandbox::UnloadMod("clash-a");
    sandbox::UnloadMod("clash");

    // ---- a bad manifest: the mod loads, its tools are off, wum.web.tool is a no-op
    const std::wstring dir3 = fake::g_modsDir + L"\\mcpbad";
    CreateDirectoryW(dir3.c_str(), nullptr);
    WriteText(dir3 + L"\\mcp\\tools.json", R"json({"format":"melange-mcp-tools-9","tools":[]})json");
    SetMod("mcpbad", "wum.web.tool('whatever', function() end)\nalive = true\n", R"(,"mcp":{"tools":"mcp/tools.json"})");
    Expect(sandbox::LoadMod("mcpbad"), "a mod with a bad tools.json still loads: " + StatusOf("mcpbad").error);
    ExpectEq(Eval("mcpbad", "return alive"), "true", "its code ran");
    Expect(StatusOf("mcpbad").mcpError.find("format must be") != std::string::npos, "the Mods page gets the reason: " + StatusOf("mcpbad").mcpError);
    Expect(Find(reg::List(), "mcpbad_whatever") == nullptr, "no tools from a bad manifest");
    // a missing tools file is the same kind of error
    SetMod("mcpbad", "alive = true\n", R"(,"mcp":{"tools":"mcp/missing.json"})");
    Expect(sandbox::ReloadMod("mcpbad") && StatusOf("mcpbad").mcpError.find("cannot read mcp.tools") != std::string::npos, "a missing tools file: " + StatusOf("mcpbad").mcpError);
    // fixing the file and reloading turns the tools on
    WriteText(dir3 + L"\\mcp\\tools.json", R"json({"format":"melange-mcp-tools-1","tools":[{"name":"ok","description":"d","inputSchema":{"type":"object","additionalProperties":false}}]})json");
    SetMod("mcpbad", "wum.web.tool('ok', function() return 'fine' end)\n", R"(,"mcp":{"tools":"mcp/tools.json"})");
    Expect(sandbox::ReloadMod("mcpbad") && StatusOf("mcpbad").mcpError.empty(), "fixed manifest loads");
    r = reg::Call("mcpbad_ok", "{}", Ctx());
    Expect(!r.isError && r.text == "fine", "the fixed tool answers: " + r.text);

    // ---- unload removes everything
    sandbox::UnloadMod("mcpbad");
    sandbox::UnloadMod("mcpmod");
    Expect(reg::List().tools.empty(), "unload removes the tools");
    r = reg::Call("mcpmod_peek", "{}", Ctx());
    Expect(r.isError && r.text.find("unknown tool") != std::string::npos, "a call after unload is an unknown tool");
    reg::ResetForTest();
}
