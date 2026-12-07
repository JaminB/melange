-- re-flight recorder (Lua 5.0, sim, test only). Appended by tools/re-flight/kit.mjs to a COPY of the private va-kit's
-- sim/kit.lua (same mod id, never shipped), so it runs in the match VM on every peer at the same ticks.
-- It reads simulation state only (wum.sim.worm, wum.sim.getData) and never acts, so its lines are identical on every
-- peer of a LocalNet match and can be compared like the kit's own lines.
--   flw <tick> turn <n> slot <s> wind <speed> <dir> grav <g> lowg <m> water <y>    at each Timer.HotSeatTimedOut (+1 tick)
--   fl <tick> <slot> <state> <x> <y> <z> <vx> <vy> <vz> <yaw> <fuel> <weapon> <hp>
--        every tick while the active worm moves, is not standing (state ~= 0) or its jetpack fuel changes, plus
--        FL_TAIL ticks after it comes to rest. Positions in world units, velocity in world units per ms (as
--        wum.sim.worm:vel), yaw in radians, fuel = the data value Jetpack.Fuel (-1 when unreadable).
local FL = { last = -1, tail = 0, fuel = -999, slot = -1 }
local FL_TAIL = 10

local function flData(id)
    local v = wum.sim.getData(id)
    if type(v) == "number" then return v end
    return -1
end

-- the flight constants, once per match: flc <name>=<value> ... (stock: Data/Tweak/TWEAK.XOM)
local FL_CONST = { "Jetpack.MaxAltitude", "Jetpack.InitFuel", "Jetpack.FwdThrustRotation", "Jetpack.TurnRotationSpeed",
    "Jetpack.ThrustScale", "Jetpack.OverCeilingThrustMod", "Jetpack.SuperThrustMod", "Jetpack.SuperThrustAccel",
    "Jetpack.SuperThrustReduct", "Jetpack.SuperThrustShutOff", "Jetpack.XZWindResThrust", "Jetpack.XZWindResNoThrust",
    "Jetpack.SuperThrustMax", "Water.Level", "Wind.MaxSpeed", "Gravity", "Low.Gravity.Multiplier" }

local function f3(v) return string.format("%.3f", v) end
local function f6(v) return string.format("%.6f", v) end

wum.events.on("Timer.HotSeatTimedOut", function()
    wum.sim.after(1, function()
        if not FL.const then
            FL.const = true
            local l = "flc"
            local i = 1
            while FL_CONST[i] do l = l .. " " .. FL_CONST[i] .. "=" .. string.format("%.8g", flData(FL_CONST[i])); i = i + 1 end
            wum.log.info(l)
        end
        wum.log.info("flw " .. wum.sim.tick() .. " turn " .. wum.sim.turn() .. " slot " .. flData("ActiveWormIndex") ..
            " wind " .. f6(flData("Wind.Speed")) .. " " .. f6(flData("Wind.Direction")) .. " grav " .. f6(flData("Gravity")) ..
            " lowg " .. f6(flData("Low.Gravity.Multiplier")) .. " water " .. f3(flData("Water.Level")))
    end)
end)

wum.events.on("tick", function()
    local slot = flData("ActiveWormIndex")
    if slot < 0 then return end
    local w = wum.sim.worm(slot)
    if not w then return end
    local st = w:state()
    local vx, vy, vz = w:vel()
    local fuel = flData("Jetpack.Fuel")
    local moving = st ~= 0 or math.abs(vx) + math.abs(vy) + math.abs(vz) > 0.0000001 or fuel ~= FL.fuel or slot ~= FL.slot
    FL.fuel = fuel
    FL.slot = slot
    if moving then
        FL.tail = FL_TAIL
    elseif FL.tail > 0 then
        FL.tail = FL.tail - 1
    else
        return
    end
    local x, y, z = w:pos()
    wum.log.info("fl " .. wum.sim.tick() .. " " .. slot .. " " .. st .. " " .. f3(x) .. " " .. f3(y) .. " " .. f3(z) .. " " ..
        f6(vx) .. " " .. f6(vy) .. " " .. f6(vz) .. " " .. f6(w:yaw()) .. " " .. fuel .. " " .. w:weapon() .. " " .. w:health())
end)
