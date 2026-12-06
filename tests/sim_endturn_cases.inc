// sim_selftest: Melange 0.18.0's wum.sim.endTurn (src/lua/sim/endturn_core.cpp) against the shape of the game's own
// turn: Timer.HotSeatTimedOut opens the play phase, the mod's call sends Timer.TurnTimedOut, the match script settles
// and ends the turn (DoPostActivity), and a holdTurn armed in the same tick defers the next StartTurn.
// Included by tests/sim_selftest.cpp after the turn-hold cases (it reuses kGameTurns, HoldGlobal, HoldCall, SentFrom).
namespace et = melange::endturn;

const char kEndGameTurns[] = R"(
timedOut = 0
function Timer_TurnTimedOut() timedOut = timedOut + 1 end
)";

const char kEnder[] = R"(
local s = wum.sim.storage
local function r(...) local t = {} for i = 1, arg.n do t[i] = tostring(arg[i]) end return table.concat(t, ",") end
s.log = ""
local function add(t) s.log = s.log .. t .. ";" end
s.top = r(wum.sim.endTurn())
wum.events.on("Timer.TurnTimedOut", function() add("tto@" .. wum.sim.tick()) end)
wum.events.on("Timer.HotSeatTimedOut", function()
  if s.atHotSeat then s.hs = r(wum.sim.endTurn()) end
end)
wum.events.on("tick", function(t)
  if s.callAt == t then
    if s.hold then s.holdR = r(wum.sim.holdTurn(s.hold)) end
    s.r1 = r(wum.sim.endTurn())
    s.r2 = r(wum.sim.endTurn())
    add("call@" .. t .. ":" .. s.r1 .. ":" .. s.r2)
  end
end)
)";

std::string EndEval(const std::string& code) {
    const auto e = melange::simbridge::EvalMatch(code);
    return e.ok ? e.text : "<error> " + e.text;
}

// Runs n ticks; the turn clock falls `step` ms per tick (0: it stands still).
void EndTicks(int n, float step) {
    for (int i = 0; i < n; ++i) {
        fake::data["TurnTimeRemaining"].num -= step;
        core::Update();
    }
}

// A turn's intro ends: the clock is set to the turn time and Timer.HotSeatTimedOut reaches the sim.
void EndHotSeat() {
    fake::data["TurnTimeRemaining"].num = 45000;
    fake::Deliver("Timer.HotSeatTimedOut");
}

void TestEndTurn() {
    const char* names[] = {"Timer.TurnTimedOut", "Timer.HotSeatTimedOut", "Timer.PostActivityTimedOut"};
    for (const char* n : names) fake::forwarded.insert(n);
    fake::data = {{"RoundTimeRemaining", {0, 290000, ""}}, {"FCS.GameOver", {0, 0, ""}},
                  {"TurnTimeRemaining", {0, 0, ""}},       {"ActiveWormIndex", {0, 0, ""}}};
    fake::sent.clear();
    fake::halts.clear();
    fake::runState = 1;
    fake::allowAll = false;
    fake::L = fake::NewMatchVM();
    luaL_loadbuffer(fake::L, kGameTurns, sizeof kGameTurns - 1, "=stdlib");
    lua_pcall(fake::L, 0, 0, 0);
    luaL_loadbuffer(fake::L, kEndGameTurns, sizeof kEndGameTurns - 1, "=stdlib2");
    lua_pcall(fake::L, 0, 0, 0);
    lua_settop(fake::L, 0);
    core::SetSources({{"ender", "1.0.0", "@ender/sim/main.lua", kEnder}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended", "GameLogic.Turn.Started", "Weapon.Fired", "Timer.TurnTimedOut",
                       "Timer.HotSeatTimedOut", "Timer.PostActivityTimedOut"},
                      true),
           "end turn: ender loaded");
    Expect(Storage("ender", "top") == "nil,no turn", "endTurn in the top-level chunk: no turn: " + Storage("ender", "top"));
    const char* kCall = "return mods.ender.wum.sim.endTurn()";

    // 1. The intro (before Timer.HotSeatTimedOut): no turn in play.
    EndTicks(5, 0);
    Expect(EndEval(kCall) == "nil\tno turn", "intro: refused");
    Expect(!et::GetStatus().playing, "intro: not playing");

    // 2. Mid-turn: the call sends Timer.TurnTimedOut at once and ends the play phase; a second call is refused.
    EndHotSeat();
    EndTicks(10, 20);
    Expect(et::GetStatus().playing && et::GetStatus().clockRan && et::GetStatus().still == 0, "play: the clock runs");
    size_t mark = fake::sent.size();
    g_log.clear();
    const uint32_t callTick = melange::sim::Tick();
    Expect(EndEval(kCall) == "true", "mid-turn: endTurn answers true");
    Expect(SentFrom(mark) == "Timer.EndTurn;Timer.TurnTimedOut;", "mid-turn: Timer.EndTurn, then Timer.TurnTimedOut, sent in the tick: " + SentFrom(mark));
    Expect(HoldGlobal("timedOut") == 1, "the match script's own Timer.TurnTimedOut handler ran");
    Expect(Storage("ender", "log") == "tto@" + std::to_string(callTick) + ";",
           "subscribers see the timer's message in the same tick: " + Storage("ender", "log"));
    Expect(Logged("end turn: ? ended turn") || Logged("end turn: ender ended turn"), "the call is logged");
    Expect(EndEval(kCall) == "nil\tno turn", "a second call in the same turn is refused");
    {
        const auto st = et::GetStatus();
        Expect(!st.playing && st.calls == 1 && st.lastTick == callTick, "status after the call");
        uint8_t hb[et::kHashBytes], hb2[et::kHashBytes];
        uint32_t w[3];
        Expect(et::HashBytes(hb, sizeof hb) == sizeof hb && et::HashBytes(hb2, sizeof hb2) == sizeof hb2 &&
                   memcmp(hb, hb2, sizeof hb) == 0 && et::HashBytes(hb, 4) == 0,
               "endturn hash bytes: deterministic, short buffer refused");
        memcpy(w, hb, sizeof w);
        Expect(w[0] == 1 && w[1] == callTick, "endturn hash bytes: 1 call at its tick");
    }
    // The settle runs, the turn ends, the next turn starts at once (no hold).
    EndTicks(3, 0);
    Expect(EndEval(kCall) == "nil\tno turn", "settle: refused");
    mark = fake::sent.size();
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 1, "the turn ends and the next one starts");
    Expect(SentFrom(mark) == "GameLogic.Turn.Ended;GameLogic.Turn.Started;", "no hold: nothing deferred: " + SentFrom(mark));
    EndTicks(1, 0);
    Expect(EndEval(kCall) == "nil\tno turn", "the next intro: refused");

    // 3. The clock stops (the fire press, before Weapon.Fired): refused after 2 still tick ends; runs again: allowed.
    EndHotSeat();
    EndTicks(5, 20);
    EndTicks(1, 0);
    Expect(et::GetStatus().still == 1, "one still tick");
    Expect(EndEval(kCall) == "true", "one still tick is not a stopped clock");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 2, "turn 3 ends");
    EndHotSeat();
    EndTicks(5, 20);
    EndTicks(2, 0);
    Expect(et::GetStatus().still == 2, "two still ticks");
    Expect(EndEval(kCall) == "nil\tno turn", "a stopped clock: refused");
    EndTicks(1, 20);
    Expect(EndEval(kCall) == "true", "the clock runs again: allowed");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 3, "turn 4 ends");

    // 4. A clock that never ran (an endless turn time) is not a stopped one.
    EndHotSeat();
    EndTicks(6, 0);
    Expect(!et::GetStatus().clockRan && et::GetStatus().still == 5, "an endless clock never ran");
    Expect(EndEval(kCall) == "true", "endless turn time: allowed");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 4, "turn 5 ends");

    // 5. Weapon.Fired ends the play phase; so does the timer running out (0 left, before its message).
    EndHotSeat();
    EndTicks(4, 20);
    fake::Deliver("Weapon.Fired");
    Expect(EndEval(kCall) == "nil\tno turn", "after Weapon.Fired: refused");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 5, "turn 6 ends");
    EndHotSeat();
    EndTicks(4, 20);
    fake::data["TurnTimeRemaining"].num = 0;
    Expect(EndEval(kCall) == "nil\tno turn", "the clock reads 0: refused");
    fake::Deliver("Timer.PostActivityTimedOut");
    Expect(!et::GetStatus().playing, "Timer.PostActivityTimedOut ends the play phase");
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 6, "turn 7 ends");

    // 6. ActiveWormIndex -1, a halted script, an unregistered message, an unreadable ActiveWormIndex.
    EndHotSeat();
    EndTicks(3, 20);
    fake::data["ActiveWormIndex"].num = -1;
    Expect(EndEval(kCall) == "nil\tno turn", "ActiveWormIndex -1: refused");
    fake::data["ActiveWormIndex"].num = 2;
    fake::runState = 2;
    Expect(EndEval(kCall) == "nil\thalted", "halted: refused");
    fake::runState = 1;
    const uint16_t ttoId = fake::registry["Timer.TurnTimedOut"];
    fake::registry.erase("Timer.TurnTimedOut");
    mark = fake::sent.size();
    Expect(EndEval(kCall) == "nil\tunavailable", "Timer.TurnTimedOut not registered: unavailable");
    Expect(fake::sent.size() == mark && fake::halts.empty() && fake::runState == 1, "nothing sent, nothing halted");
    fake::registry["Timer.TurnTimedOut"] = ttoId;
    const uint16_t etId = fake::registry["Timer.EndTurn"];
    fake::registry.erase("Timer.EndTurn");
    Expect(EndEval(kCall) == "nil	unavailable" && fake::sent.size() == mark, "Timer.EndTurn not registered: unavailable, nothing sent");
    fake::registry["Timer.EndTurn"] = etId;
    fake::data.erase("ActiveWormIndex");
    Expect(EndEval(kCall) == "nil\tunavailable", "ActiveWormIndex unreadable: unavailable");
    fake::data["ActiveWormIndex"] = {0, 2, ""};
    Expect(et::GetStatus().playing && et::GetStatus().calls == 4, "the refusals changed nothing");

    // 7. holdTurn(300) and endTurn in the same tick (from the mod's tick handler): the turn ends at once, StartTurn is
    // swallowed at the turn end, and the next turn starts 300 ticks after it.
    lua_settop(fake::L, 0);
    Expect(EndEval("mods.ender.wum.sim.storage.hold = 300 mods.ender.wum.sim.storage.callAt = " +
                   std::to_string(melange::sim::Tick() + 1)) == "",
           "console arms the same-tick hold and call");
    EndTicks(1, 20);
    Expect(Storage("ender", "holdR") == "true" && Storage("ender", "r1") == "true" && Storage("ender", "r2") == "nil,no turn",
           "same tick: hold armed, turn ended, second call refused: " + Storage("ender", "r1") + " " + Storage("ender", "r2"));
    Expect(melange::sim::GetTurnHold().armed == 300, "the hold is armed for the next turn start");
    EndTicks(120, 0);  // the post-activity settle
    mark = fake::sent.size();
    Expect(HoldCall("DoPostActivity").empty() && HoldGlobal("starts") == 6, "StartTurn swallowed at the turn end");
    Expect(SentFrom(mark) == "GameLogic.Turn.Ended;GameLogic.RoundTime.Pause;", "held: " + SentFrom(mark));
    Expect(EndEval(kCall) == "nil\tno turn", "during the hold: refused");
    EndTicks(299, 0);
    Expect(HoldGlobal("starts") == 6 && melange::sim::GetTurnHold().remaining == 1, "still held after 299 ticks");
    EndTicks(1, 0);
    Expect(HoldGlobal("starts") == 7, "the next turn starts 300 ticks after StartTurn was swallowed");
    EndHotSeat();
    EndTicks(3, 20);
    Expect(EndEval(kCall) == "true", "the held turn's successor can be ended too");
    Expect(et::GetStatus().calls == 6, "6 calls ended turns");
    Expect(lua_gettop(fake::L) == 0 && fake::runState == 1 && fake::halts.empty(), "stack balanced, script running");

    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
    {
        uint8_t hb[et::kHashBytes], zero[et::kHashBytes] = {};
        Expect(et::HashBytes(hb, sizeof hb) == sizeof hb && memcmp(hb, zero, sizeof hb) == 0, "endturn hash bytes zero outside a match");
        Expect(!et::GetStatus().playing && et::GetStatus().calls == 0, "status zero outside a match");
    }
    for (const char* n : names) fake::forwarded.erase(n);
}
