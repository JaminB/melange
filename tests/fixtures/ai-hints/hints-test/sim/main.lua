-- hints-test, sim side (Lua 5.0). Reads its own ai block and publishes 50 notes, one every 20 ticks from tick 20.
-- A test copy replaces "local NOTE = true" with "local NOTE = false": the same tables are built and passed to a
-- Lua no-op instead, so the per-tick Wormsign hashes of the two can be compared.
local NOTE = true
local note = NOTE and wum.sim.note or function(k, v) return true end
local h = wum.sim.hints()
local w = h and h.weapons and h.weapons.kWeaponBazooka
wum.log.info("hints-test sim hints", w and w.fire or "nil", w and w.value.kill or "nil",
  "mechanic", h and h.mechanics[1].id or "nil", "bad", tostring(wum.sim.hints("hints-bad")), "note", tostring(NOTE))
local n = 0
wum.sim.every(20, function(tick)
  if n >= 50 then return end
  n = n + 1
  note("n" .. math.mod(n, 8), {n = n, tick = tick, list = {n, tick}, half = n / 2})
end)
