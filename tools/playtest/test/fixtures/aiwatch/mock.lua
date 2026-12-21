-- A scripted game for aiwatch v2 (test/mentat.test.mjs runs it with a Lua 5.4 interpreter when one is found):
-- wum.* stubs, a scripted 3-turn offline match, and the rows the mod logged, printed as JSON lines on stdout.
-- usage: lua mock.lua <generated init.lua> <entities 0|1>
local path, withEnt = arg[1], arg[2] == "1"
local NULL = setmetatable({}, { __tostring = function() return "null" end })
local ARR = {}
local function enc(v)
  if v == nil or v == NULL then return "null" end
  local t = type(v)
  if t == "boolean" then return tostring(v) end
  if t == "number" then if math.type(v) == "integer" then return tostring(v) end return string.format("%.6g", v) end
  if t == "string" then return '"' .. v:gsub('[%c"\\]', function(c) return string.format("\\u%04x", c:byte()) end) .. '"' end
  if ARR[v] or (#v > 0) then local p = {} for i = 1, #v do p[i] = enc(v[i]) end return "[" .. table.concat(p, ",") .. "]" end
  local p, keys = {}, {}
  for k in pairs(v) do keys[#keys + 1] = k end
  table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)
  for _, k in ipairs(keys) do p[#p + 1] = enc(tostring(k)) .. ":" .. enc(v[k]) end
  return "{" .. table.concat(p, ",") .. "}"
end
local handlers, logs = {}, {}
local S = { tick = 0, turn = nil, worms = {}, match = { turnMsLeft = 45000, waterLevel = 0 }, ents = {} }
wum = {
  json = { null = NULL, array = function(t) t = t or {} ARR[t] = true return t end, encode = enc },
  log = { info = function(s) logs[#logs + 1] = s end, warn = function(s) logs[#logs + 1] = "WARN " .. s end },
  events = { on = function(n, f) handlers[n] = f end },
  game = {
    turn = function() return S.turn end, worms = function() return S.worms end, tick = function() return S.tick end,
    match = function() return S.match end,
    teams = function() return { { slot = 0, ai = false }, { slot = 1, ai = true }, { slot = 2, ai = true } } end,
  },
}
if withEnt then
  wum.game.entities = function(kinds)
    local out = {}
    for _, e in ipairs(S.ents) do for _, k in ipairs(kinds) do if e.kind == k then out[#out + 1] = e end end end
    return out
  end
  S.match.wind = 0.25
end
local function W(slot, team, x, y, z, hp) return { slot = slot, team = team, health = hp or 100, alive = (hp or 100) > 0, pos = { x = x, y = y, z = z }, vel = { x = 0, y = 0, z = 0 }, yaw = 0, aim = 0 } end
S.worms = { W(0, 0, 0, 10, 0), W(4, 1, 200, 10, 0), W(8, 2, 400, 10, 0) }
assert(loadfile(path))()
local function frame(n) for _ = 1, n or 1 do S.tick = S.tick + 1; handlers["melange.frame"]() end end
local function worm(slot) for _, w in ipairs(S.worms) do if w.slot == slot then return w end end end

-- turn 1: human (team 0), ends by the timer
S.turn = { index = 1, team = 0, worm = 0, ai = false, phase = "intro" }; frame(5)
S.turn.phase = "play"; frame(10); S.match.turnMsLeft = 500; frame(2)
-- turn 2: AI team 1 (worm 4): thinks 3 s, walks, jumps, fires a bazooka (id 1) at worm 8, retreats
S.match.turnMsLeft = 45000
S.ents = { { handle = 7, kind = "crate", pos = { x = 230, y = 10, z = 0 } }, { handle = 9, kind = "mine", pos = { x = 300, y = 5, z = 0 } } }
S.turn = { index = 2, team = 1, worm = 4, ai = true, phase = "intro" }; frame(5)
S.turn.phase = "play"; frame(150)
local w4 = worm(4)
for _ = 1, 20 do w4.pos.x = w4.pos.x + 1; frame() end                       -- walk 20 units
w4.vel = { x = 0, y = 80, z = 40 }; frame(); w4.pos.y = 30; frame(10)       -- a forward jump
w4.vel = { x = 0, y = 0, z = 0 }; w4.pos.y = 10; frame(3)                   -- lands (drop 20: not a fall)
for i = 1, #S.ents do if S.ents[i].handle == 7 then table.remove(S.ents, i) break end end -- the crate was picked (not near: not counted)
w4.weapon = 1; frame(5); w4.aim = 0.3; frame(5)
S.ents[#S.ents + 1] = { handle = 50, kind = "projectile", pos = { x = 390, y = 12, z = 0 } }
S.turn.phase = "retreat"; frame(2)
for i = 1, #S.ents do if S.ents[i].handle == 50 then table.remove(S.ents, i) break end end
worm(8).health = 55; frame(2)
for _ = 1, 30 do w4.pos.x = w4.pos.x - 1; frame() end                      -- retreats away from worm 8
S.turn.phase = "settle"; frame(5)
-- turn 3: AI team 2 (worm 8): Skip Go
S.turn = { index = 3, team = 2, worm = 8, ai = true, phase = "intro" }; frame(3)
S.turn.phase = "play"; worm(8).weapon = 38; frame(40); S.turn.phase = "retreat"; frame(3)
-- turn 4 starts: turn 3's row is written
S.turn = { index = 4, team = 0, worm = 0, ai = false, phase = "intro" }; frame(2)
for _, l in ipairs(logs) do print(l) end
