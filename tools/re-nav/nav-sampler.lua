-- re-nav sampler (Lua 5.0, sim). Appended to a TEST COPY of va-kit's sim/main.lua by tools/re-nav/kitcopy.mjs; never
-- shipped. It reads sim state only and logs only, so every peer logs the same lines at the same tick.
--   nav: data <name>=<value> ...                                    once, the engine data the models use
--   nav: w <slot> st <state> p <x> <y> <z> v <vx> <vy> <vz> h <hp> yaw <yaw>
--        every tick for each worm whose state is not 0 (standing) or 6 (passive) or that moved more than 0.001 or whose health
--        changed since the previous tick; plus one line on each state change ("nav: s <slot> <from>-><to> ...").
-- Velocities are the container's (world units per ms). The tick is in the [mod] prefix (@<tick>).
local NAV = { last = {} }

local function f3(x) return string.format("%.3f", x or 0) end

local function dataLine()
    local names = { "Gravity", "Worm.FallDamageRatio", "Worm.Walk.Speed", "WXWorm.JumpHeight", "WXWorm.JumpDistance",
        "WXWorm.ForwardFlipHeight", "WXWorm.ForwardFlipDistance", "WXWorm.BackflipHeight", "WXWorm.BackflipDistance",
        "WXWorm.VerticalJumpHeight", "WXWorm.SlideAngle_Default", "WXWorm.SlideAngle_Slippy",
        "WXWorm.StartSlideVel_Default", "WXWorm.StopSlideVel_Default", "WXWorm.SlideFriction_Default",
        "WXWorm.AftertouchStrength", "WXWorm.AftertouchDelta", "Worm.Drown.HeightOffset", "Water.Level",
        "Land.MaxHeight", "TurnTime" }
    local s = "nav: data"
    local i = 1
    while i <= table.getn(names) do
        local v, why = wum.sim.getData(names[i])
        if type(v) == "number" then s = s .. " " .. names[i] .. "=" .. string.format("%.6g", v)
        else s = s .. " " .. names[i] .. "=" .. tostring(v) .. "/" .. tostring(why) end
        i = i + 1
    end
    wum.log.info(s)
end

local function sample()
    local list, n = wum.sim.worms()
    if not list then return end
    local i = 1
    while i <= n do
        local slot = list[i]
        local w = wum.sim.worm(slot)
        if w and w:active() then
            local x, y, z = w:pos()
            local vx, vy, vz = w:vel()
            local st = w:state()
            local hp = w:health()
            local L = NAV.last[slot]
            local moved = (not L) or math.abs(x - L.x) > 0.001 or math.abs(y - L.y) > 0.001 or math.abs(z - L.z) > 0.001
            if L and L.st ~= st then
                wum.log.info("nav: s " .. slot .. " " .. L.st .. "->" .. st .. " p " .. f3(x) .. " " .. f3(y) .. " " .. f3(z) ..
                    " v " .. string.format("%.5f %.5f %.5f", vx, vy, vz) .. " h " .. hp)
            end
            if (st ~= 0 and st ~= 6) or moved or (L and L.hp ~= hp) then
                wum.log.info("nav: w " .. slot .. " st " .. st .. " p " .. f3(x) .. " " .. f3(y) .. " " .. f3(z) ..
                    " v " .. string.format("%.5f %.5f %.5f", vx, vy, vz) .. " h " .. hp .. " yaw " .. f3(w:yaw()))
            end
            NAV.last[slot] = { x = x, y = y, z = z, st = st, hp = hp }
        end
        i = i + 1
    end
end

dataLine()
wum.events.on("tick", function() sample() end)
wum.events.on("Crate.Collected", function() wum.log.info("nav: Crate.Collected at " .. wum.sim.tick()) end)
wum.events.on("Worm.Damaged", function() wum.log.info("nav: Worm.Damaged at " .. wum.sim.tick()) end)
