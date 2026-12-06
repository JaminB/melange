// sim_selftest: Melange 0.18.0's scripted damage (worm:damage) against the FakeWorms backend: the clamp at 1 health,
// the refusals, argument checks, the ledger behind "melange.wormdamage" and the in-hit refusal through wum.sim.melee.
// Included by tests/sim_selftest.cpp (after sim_spade_cases.inc, whose FakeMelee it reuses).
const char kDamageMod[] = R"(
local s = wum.sim.storage
local function r(...) local t = {} for i = 1, arg.n do t[i] = tostring(arg[i]) end return table.concat(t, ",") end
s.claim = r(wum.sim.melee.claim("kWeaponBaseballBat"))
wum.sim.melee.on("hit", "kWeaponBaseballBat", function(ev, w, tick, a, v)
  s.inHit = r(wum.sim.worm(v):damage(10))
end)
wum.events.on("tick", function(t)
  if t == 2 then
    local w = wum.sim.worm(0)
    s.half = r(w:damage(50)) .. "/" .. r(w:health())
    s.shown = r(wum.sim.worm(1):damage(30, {show = true}))
    s.quiet = r(wum.sim.worm(1):damage(5, {show = false})) .. "/" .. r(wum.sim.worm(1):damage(5, {}))
  end
  if t == 3 then
    local w = wum.sim.worm(0)
    s.huge = r(w:damage(999)) .. "/" .. r(w:health()) .. "/" .. r(w:alive())
    s.atOne = r(w:damage(5)) .. "/" .. r(w:damage(0))
    s.zero = r(wum.sim.worm(1):damage(0))
    s.drown = r(wum.sim.worm(2):damage(5))
    s.throes = r(wum.sim.worm(3):damage(5))
    s.waiting = r(wum.sim.worm(4):damage(5))
    s.gone = r(wum.sim.worm(5):damage(5))
    s.hp0 = r(wum.sim.worm(6):damage(5))
    s.bad = tostring(pcall(function() return w:damage(-1) end)) .. "," ..
            tostring(pcall(function() return w:damage(1.5) end)) .. "," ..
            tostring(pcall(function() return w:damage("5") end)) .. "," ..
            tostring(pcall(function() return w:damage() end)) .. "," ..
            tostring(pcall(function() return w:damage(16777218) end)) .. "," ..
            tostring(pcall(function() return w:damage(5, {show = 1}) end)) .. "," ..
            tostring(pcall(function() return w:damage(5, 3) end)) .. "," ..
            tostring(pcall(function() return w.damage(5) end))
    s.max = r(wum.sim.worm(1):damage(16777216))
  end
end)
)";

void TestDamage() {
    FakeWorms worms;
    worms.Set(0, 0, 0, 0, 0, 100, sw::kAmbulatory, "Halved");
    worms.Set(1, 10, 0, 0, 0, 100, sw::kAmbulatory, "Shown");
    worms.Set(2, 20, 0, 0, 1, 80, sw::kDrownFloat, "Drowning");
    worms.Set(3, 30, 0, 0, 1, 50, sw::kDeathThroes, "Throes");
    worms.Set(4, 40, 0, 0, 1, 0, sw::kAmbulatory, "Waiting");
    worms.slots[4].w.health = 60;
    worms.slots[4].w.flags = 0x4;  // waiting to die (0x5a70e0)
    worms.Set(5, 50, 0, 0, 1, 70, sw::kAmbulatory, "Gone");
    worms.slots[5].w.active = false;
    worms.Set(6, 60, 0, 0, 1, 0, sw::kAmbulatory, "Zero");
    worms.Set(7, 70, 0, 0, 1, 90, sw::kAmbulatory, "Victim");
    worms.Set(8, 80, 0, 0, 1, 100, sw::kAmbulatory, "Spare");
    sw::SetBackend(&worms);
    FakeMelee melee;
    sm::SetBackend(&melee);
    sm::ResetMatch();
    sw::ResetMatch();

    fake::runState = 1;
    fake::halts.clear();
    fake::L = fake::NewMatchVM();
    core::SetSources({{"dmg", "1.0.0", "@dmg/sim.lua", kDamageMod}});
    core::ContextCreated(fake::L);
    Expect(core::Init({"GameLogic.Turn.Ended"}, true), "damage mod loaded");
    Expect(Storage("dmg", "claim") == "true", "damage mod claims the Bat");
    const int th = melange::sim::AddTickHook([](uint32_t, void*) { sm::Tick(); }, nullptr, 12);

    core::Update();  // tick 1
    core::Update();  // tick 2
    Expect(Storage("dmg", "half") == "50/50", "damage(50) on 100 hp leaves 50, returned and read back: " + Storage("dmg", "half"));
    Expect(Storage("dmg", "shown") == "70", "damage(30, {show = true}): " + Storage("dmg", "shown"));
    Expect(Storage("dmg", "quiet") == "65/60", "show = false and an empty opts table: " + Storage("dmg", "quiet"));
    Expect(worms.damages == std::vector<std::string>({"0:100-50:quiet", "1:100-30:show", "1:70-5:quiet", "1:65-5:quiet"}),
           "the backend gets the read health, the amount and show");
    const sw::DamageLedger d0 = sw::DamageOf(0);
    Expect(d0.points == 50 && d0.calls == 1 && d0.last == 50 && d0.lastTick == 2, "ledger after one call");

    core::Update();  // tick 3
    Expect(Storage("dmg", "huge") == "1/1/true", "damage(999) leaves 1 and the worm alive: " + Storage("dmg", "huge"));
    Expect(Storage("dmg", "atOne") == "1/1", "at 1 health, damage(5) and damage(0) change nothing: " + Storage("dmg", "atOne"));
    Expect(Storage("dmg", "zero") == "60", "damage(0) answers the health: " + Storage("dmg", "zero"));
    Expect(Storage("dmg", "drown") == "nil,drowning", "a drowning worm is refused: " + Storage("dmg", "drown"));
    Expect(Storage("dmg", "throes") == "nil,dying" && Storage("dmg", "waiting") == "nil,dying" &&
               Storage("dmg", "hp0") == "nil,dying",
           "dying, waiting to die and 0 health are refused: " + Storage("dmg", "waiting") + " " + Storage("dmg", "hp0"));
    Expect(Storage("dmg", "gone") == "nil,dead", "an inactive worm is refused: " + Storage("dmg", "gone"));
    Expect(Storage("dmg", "bad") == "false,false,false,false,false,false,false,false",
           "bad points, bad opts and a call without self raise: " + Storage("dmg", "bad"));
    Expect(Storage("dmg", "max") == "1", "points up to 2^24 are accepted (and clamped): " + Storage("dmg", "max"));
    const sw::DamageLedger d0b = sw::DamageOf(0);
    Expect(d0b.points == 99 && d0b.calls == 2 && d0b.last == 49 && d0b.lastTick == 3,
           "ledger: only health actually taken counts (no-ops leave it)");
    Expect(worms.damages.size() == 6 && worms.damages[4] == "0:50-49:quiet" && worms.damages[5] == "1:60-59:quiet",
           "the clamp reaches the backend: " + worms.damages[4]);

    // Inside a wum.sim.melee hit handler: refused (the engine is iterating its hit records).
    sm::OnStrike(1);
    const float at[3] = {70, 0, 0};
    sm::OnHit(1, 7, at, 30, 0.12f);
    Expect(Storage("dmg", "inHit") == "nil,in hit" && worms.slots[7].w.health == 90, "damage inside a hit is refused: " + Storage("dmg", "inHit"));
    sm::OnDone(1);

    // C++ entry: an empty slot, a posted kill, a backend that fails.
    const char* why = nullptr;
    uint16_t hp = 0;
    Expect(!sw::Damage(9, 5, false, &hp, &why) && std::string(why) == "no worm", "an empty slot: no worm");
    Expect(!sw::Damage(16, 5, false, &hp, &why) && std::string(why) == "no worm", "slot 16: no worm");
    Expect(sw::Kill(7, sw::KillOpts{}, &why) && !sw::Damage(7, 5, false, &hp, &why) && std::string(why) == "dying",
           "a worm with a posted kill is dying");
    worms.refuseDamage = true;
    Expect(!sw::Damage(8, 5, false, &hp, &why) && std::string(why) == "unavailable" && sw::DamageOf(8).calls == 0 &&
               worms.slots[8].w.health == 100,
           "a backend that cannot write: unavailable, no ledger entry");
    worms.refuseDamage = false;
    Expect(sw::Damage(8, 5, true, &hp, &why) && hp == 95 && sw::DamageOf(8).calls == 1, "the C++ entry: 100 - 5");

    uint8_t h1[sw::kDamageHashBytes], h2[sw::kDamageHashBytes];
    uint32_t pts0 = 0, pts1 = 0, calls1 = 0;
    Expect(sw::DamageHashBytes(h1, sizeof h1) == sw::DamageHashLen(16) && sw::DamageHashBytes(h2, sizeof h2) == sw::DamageHashLen(16) &&
               memcmp(h1, h2, sw::DamageHashLen(16)) == 0,
           "damage hash: deterministic");
    memcpy(&pts0, h1, 4);
    memcpy(&pts1, h1 + 14, 4);
    memcpy(&calls1, h1 + 18, 4);
    Expect(pts0 == 99 && pts1 == 99 && calls1 == 4 && h1[14 * 7] == 0, "damage hash: per slot points, calls, tick and last");
    Expect(sw::DamageHashBytes(h1, 10) == 0, "damage hash refuses a short buffer");
    sw::ResetMatch();
    Expect(sw::DamageOf(0).points == 0 && sw::DamageOf(1).calls == 0, "ResetMatch clears the ledger");

    melange::sim::RemoveTickHook(th);
    Expect(lua_gettop(fake::L) == 0 && fake::halts.empty(), "stack balanced");
    core::ContextClosing(fake::L);
    lua_close(fake::L);
    fake::L = nullptr;
    sm::ResetMatch();
    sm::SetBackend(nullptr);
    sw::SetBackend(nullptr);
    Expect(!sw::Damage(0, 5, false, &hp, &why) && std::string(why) == "unavailable", "no backend: unavailable");
    core::SetSources({});
}
