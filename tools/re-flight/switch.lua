
-- re-flight LocalNet part (kit.mjs --switch): on even turns the kit picks the Parachute (36) once, on every peer at the
-- same tick, when the jetpack's fuel falls to FLS_FUEL: the jet ends in the air and the owner's posts open the canopy.
local FLS_FUEL = 6560
local FLS = { turn = -1 }
wum.events.on("tick", function()
    local n = wum.sim.turn()
    if n == FLS.turn or math.mod(n, 2) ~= 0 then return end
    local slot = flData("ActiveWormIndex")
    local w = slot >= 0 and wum.sim.worm(slot)
    if not w or w:state() ~= 5 or w:weapon() ~= 37 then return end
    local fuel = flData("Jetpack.Fuel")
    if fuel > FLS_FUEL or fuel < 1000 then return end
    FLS.turn = n
    local ok, why = wum.sim.sendInt("Weapon.DelayedPanelChanged", 36)
    wum.log.info("kit: fls turn " .. n .. " parachute at " .. wum.sim.tick() .. " -> " .. (ok and "ok" or tostring(why)))
end)
