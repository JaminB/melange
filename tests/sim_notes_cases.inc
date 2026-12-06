// wum.sim.hints and wum.sim.note (src/lua/sim/sim_notes.cpp), included by sim_selftest.cpp.
// A mod reads its own and another mod's hints, notes 50 values over 50 ticks, and the same match runs again with the
// note calls replaced by a Lua no-op: the per-tick mods hash, the VM's heap and the mod's random draws must be equal.
#include "lua/sim/sim_notes.h"

namespace {
std::vector<melange::simnotes::Note> g_noteSink;
void NoteSink(const melange::simnotes::Note& n) { g_noteSink.push_back(n); }

const char kNotesModTemplate[] = R"(
local note = @NOTE@
local h = wum.sim.hints()
hintFire = h and h.weapons.kWeaponX.fire or "none"
hintKill = h and h.weapons.kWeaponX.value.kill or -1
hintBurst = h and h.weapons.kWeaponX.extraBursts[2][1] or 0
otherFire = (wum.sim.hints("notes-b") or {weapons = {kWeaponY = {fire = "none"}}}).weapons.kWeaponY.fire
missing = wum.sim.hints("nobody") == nil
okCount = 0
wum.events.on("sim.test.note", function(e, i)
  local t = {i = i, list = {i, i + 1, i + 2}, name = "n" .. i, nested = {deep = {x = i / 4}}, flag = i > 25}
  if note("k" .. math.mod(i, 5), t) then okCount = okCount + 1 end
  lastDraw = wum.sim.random(1000)
end)
wum.events.on("sim.test.clear", function(e)
  note("k1", nil)
end)
)";

std::string NotesMod(bool real) {
    std::string s = kNotesModTemplate;
    const std::string with = real ? "wum.sim.note" : "function(k, v) return true end";
    s.replace(s.find("@NOTE@"), 6, with);
    return s;
}

struct NotesRun {
    std::vector<uint64_t> hashes;
    std::string draw, okCount, fire, kill, burst, other, missing;
    int heapKB = 0;
};

NotesRun RunNotesMatch(bool real) {
    namespace sn = melange::simnotes;
    melange::simhash::Install(melange::simhash::EnvMode::Changed);
    g_noteSink.clear();
    sn::SetSink(&NoteSink);
    sn::SetHints({{"notes-a", R"({"version":1,"weapons":{"kWeaponX":{"extraBursts":[[1,2,3],[40,0,0]],"fire":"tap","value":{"kill":0.5}}}})"},
                  {"notes-b", R"({"version":1,"weapons":{"kWeaponY":{"fire":"hold"}}})"}});
    fake::runState = 1;
    fake::seed = 0x5eed;
    fake::L = fake::NewMatchVM();
    lua_State* S = fake::L;
    const std::string code = NotesMod(real);
    core::SetSources({{"notes-a", "1.0.0", "@notes-a/sim.lua", code}});
    core::ContextCreated(S);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), std::string("notes mod loads (") + (real ? "notes" : "no-op") + ")");
    NotesRun r;
    for (uint32_t t = 1; t <= 50; ++t) {
        melange::simbridge::Dispatch("sim.test.note", {static_cast<float>(t)});
        r.hashes.push_back(ws::contrib::HashTick(t));
    }
    r.draw = Global("notes-a", "lastDraw");
    r.okCount = Global("notes-a", "okCount");
    r.fire = Global("notes-a", "hintFire");
    r.kill = Global("notes-a", "hintKill");
    r.burst = Global("notes-a", "hintBurst");
    r.other = Global("notes-a", "otherFire");
    r.missing = Global("notes-a", "missing");
    r.heapKB = lua_getgccount(S);
    Expect(melange::sim::GetStats().faults == 0 && lua_gettop(S) == 0, "notes mod: no faults, stack clean");
    if (real) {
        // 50 calls over 5 keys: every call changed its key's value, so 50 events in call order.
        Expect(g_noteSink.size() == 50, "50 note events: " + std::to_string(g_noteSink.size()));
        bool ordered = true;
        for (size_t i = 0; i < g_noteSink.size(); ++i)
            ordered = ordered && g_noteSink[i].seq == i + 1 && g_noteSink[i].mod == "notes-a" &&
                      g_noteSink[i].key == "k" + std::to_string((i + 1) % 5);
        Expect(ordered, "note events carry seq 1..50 and the keys in call order");
        Expect(!g_noteSink.empty() && g_noteSink[0].json == R"({"flag":false,"i":1,"list":[1,2,3],"name":"n1","nested":{"deep":{"x":0.25}}})",
               "canonical value JSON: " + (g_noteSink.empty() ? std::string() : g_noteSink[0].json));
        const auto kept = sn::Read("notes-a");
        Expect(kept.size() == 5 && kept[0].key == "k0" && kept[0].json.find("\"i\":50") != std::string::npos &&
                   kept[1].key == "k1" && kept[1].json.find("\"i\":46") != std::string::npos,
               "latest wins per key: " + std::to_string(kept.size()));
        Expect(sn::Read(nullptr).size() == 5 && sn::Read("other").empty(), "Read by mod and for all");

        // Same value again: no event. Clear: one event with no value; clearing again: none.
        g_noteSink.clear();
        melange::simbridge::Dispatch("sim.test.clear", {});
        melange::simbridge::Dispatch("sim.test.clear", {});
        Expect(g_noteSink.size() == 1 && g_noteSink[0].key == "k1" && g_noteSink[0].json.empty() && g_noteSink[0].seq == 51,
               "clearing a key is one event with no value");
        Expect(sn::Read("notes-a").size() == 4, "the cleared key is gone");

        // Refusals and errors through the console (runs as no mod: an error), and limits through a mod.
        auto e = melange::simbridge::EvalMatch("return mods['notes-a'] ~= nil");
        Expect(e.ok, "console ok");
    }
    core::ContextClosing(S);
    lua_close(S);
    fake::L = nullptr;
    melange::simhash::Uninstall();
    sn::EndMatch();
    Expect(sn::Read(nullptr).empty(), "notes cleared when the match ends");
    sn::SetSink(nullptr);
    return r;
}

const char kNotesLimits[] = R"(
results = {}
local function try(k, v)
  local ok, a, b = pcall(wum.sim.note, k, v)
  if not ok then return "error" end
  if a then return "ok" end
  return "refused:" .. tostring(b)
end
wum.events.on("sim.test.limits", function(e)
  results.badKey = try("", 1)
  results.dotKey = try(".x", 1)
  results.numKey = try(5, 1)
  results.fn = try("f", function() end)
  results.big = try("big", string.rep("x", 1100))
  results.mixed = try("mixed", {[1] = 1, [true] = 2})
  results.clash = try("clash", {[1] = "a", ["1"] = "b"})
  local deep = {}
  local cur = deep
  for i = 1, 9 do cur.d = {} cur = cur.d end
  results.deep = try("deep", deep)
  results.sparse = try("sparse", {[1] = 1, [3] = 3})
  results.empty = try("empty", {})
  results.scalar = try("scalar", 7.5)
  local n = 0
  for i = 1, 70 do
    if try("cap" .. i, i) == "ok" then n = n + 1 end
  end
  results.cap = n
  results.afterClear = (try("cap1", nil) == "ok") and try("capNew", 1) or "no"
  results.hintsBad = pcall(wum.sim.hints, 5) and "ok" or "error"
end)
)";

void TestNotes() {
    namespace sn = melange::simnotes;
    melange::simbridge::AddSimFunction("hints", &sn::LHints);
    melange::simbridge::AddSimFunction("note", &sn::LNote);

    const NotesRun with = RunNotesMatch(true), without = RunNotesMatch(false);
    Expect(with.fire == "tap" && with.kill == "0.5" && with.burst == "40" && with.other == "hold" && with.missing == "true",
           "wum.sim.hints: own and another mod's block, nil for none: " + with.fire + " " + with.kill + " " + with.burst + " " +
               with.other + " " + with.missing);
    Expect(with.okCount == "50" && without.okCount == "50", "every note call returned true");
    Expect(with.hashes.size() == 50 && with.hashes == without.hashes,
           "per-tick mods hashes equal with and without 50 note calls");
    Expect(with.draw == without.draw && !with.draw.empty(), "the mod's random draws equal with and without notes: " + with.draw);
    Expect(with.heapKB == without.heapKB, "the match VM heap is the same with and without notes: " + std::to_string(with.heapKB) +
                                              " / " + std::to_string(without.heapKB));

    // Limits and refusals.
    sn::SetHints({});
    fake::runState = 1;
    fake::L = fake::NewMatchVM();
    core::SetSources({{"notes-l", "1.0.0", "@notes-l/sim.lua", kNotesLimits}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), "limits mod loads");
    melange::simbridge::Dispatch("sim.test.limits", {});
    auto R = [](const char* k) {
        lua_State* S = fake::L;
        if (!melange::simbridge::PushModEnv("notes-l")) return std::string("<no env>");
        lua_pushstring(S, "results");
        lua_gettable(S, -2);
        lua_pushstring(S, k);
        lua_gettable(S, -2);
        std::string r = Scalar(S, -1);
        lua_settop(S, 0);
        return r;
    };
    Expect(R("badKey") == "error" && R("dotKey") == "error" && R("numKey") == "error", "bad keys raise: " + R("numKey"));
    Expect(R("fn").rfind("refused:only tables", 0) == 0, "a function is refused: " + R("fn"));
    Expect(R("big").rfind("refused:the value is over 1024", 0) == 0, "over 1 KB is refused: " + R("big"));
    Expect(R("mixed").rfind("refused:table keys", 0) == 0, "a boolean key is refused: " + R("mixed"));
    Expect(R("clash").rfind("refused:two keys", 0) == 0, "1 and \"1\" are refused: " + R("clash"));
    Expect(R("deep").rfind("refused:the value is nested too deep", 0) == 0, "9 levels are refused: " + R("deep"));
    Expect(R("sparse") == "ok" && R("empty") == "ok" && R("scalar") == "ok", "sparse, empty and scalar values are kept");
    std::string sparse, empty, scalar;
    for (const auto& n : sn::Read("notes-l")) {
        if (n.key == "sparse") sparse = n.json;
        if (n.key == "empty") empty = n.json;
        if (n.key == "scalar") scalar = n.json;
    }
    Expect(sparse == R"({"1":1,"3":3})" && empty == "{}" && scalar == "7.5", "sparse as an object, empty {}, scalar: " + sparse + " " + empty + " " + scalar);
    // 3 keys (sparse, empty, scalar) are already used: 61 of the 70 cap keys fit.
    Expect(R("cap") == "61", "64 keys per mod: " + R("cap"));
    Expect(R("afterClear") == "ok", "clearing a key frees a slot: " + R("afterClear"));
    Expect(R("hintsBad") == "error", "wum.sim.hints(5) raises");
    Expect(lua_gettop(fake::L) == 0 && melange::sim::GetStats().faults == 0, "limits: stack clean, no faults");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
    sn::EndMatch();
}
}  // namespace
