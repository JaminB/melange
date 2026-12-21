-- cr-reads: test-only client mod for the core-reads game tests (Melange 0.21 world reads).
-- Everything is driven from lua.eval through the CR table; results go to wum.log (events.jsonl, category "mod").
--   CR.stress(n, seed)   n extra random sweeps every frame from live worm positions (owner-local LCG, seeded), 0 = off
--   CR.track(on)         watch payloads: log each parabolic shell's p0/v0/a/t0 and its sweep prediction at first sight,
--                        and each walker's per-frame live position count; also logs every frame's worm states
--   CR.stats()           counters as JSON
local CR = {}
CR_READS = CR

local S = {
  stressN = 0, seed = 0, rng = 0, sweeps = 0, hits = 0, budget = 0, errors = 0, frames = 0, stressFrames = 0,
  track = false, shells = {}, walkers = {}, states = {}, lastNow = nil, log = {},
}

local function enc(v) return wum.json.encode(v) end
local function out(kind, t) t.ev = kind wum.log.info("cr " .. enc(t)) end

-- 31-bit LCG (owner-local; never wum.sim.random): the seed is logged so a run can be repeated.
local function rnd()
  S.rng = (S.rng * 1103515245 + 12345) % 2147483648
  return S.rng / 2147483648
end

function CR.stress(n, seed)
  S.stressN = n or 0
  S.seed = seed or 1
  S.rng = S.seed
  out("stress", {n = S.stressN, seed = S.seed})
  return S.stressN
end

function CR.track(on)
  S.track = on and true or false
  return S.track
end

function CR.stats()
  local w = {}
  for h, x in pairs(S.walkers) do w[#w + 1] = {h = h, label = x.label, frames = x.frames, seen = x.seen, gaps = x.gaps, moved = x.moved} end
  return enc({sweeps = S.sweeps, hits = S.hits, budget = S.budget, errors = S.errors, frames = S.frames,
              stressFrames = S.stressFrames, seed = S.seed, n = S.stressN, walkers = w, shells = #S.log})
end

function CR.shells() return enc(S.log) end

local function v3(t) return {t.x, t.y, t.z} end

local function stressFrame()
  local worms = wum.game.worms()
  if not worms or #worms == 0 then return end
  local g = wum.game.var("Gravity.Slow") or -0.00015
  local m = wum.game.match()
  local wind = m and m.wind or {speed = 0, dir = 0}
  for i = 1, S.stressN do
    local w = worms[1 + math.floor(rnd() * #worms)]
    local ang = rnd() * 2 * math.pi
    local yaw = rnd() * 2 * math.pi
    local speed = 0.2 + rnd() * 0.8
    local p = {x = w.pos.x, y = w.pos.y + 20, z = w.pos.z}
    local v = {x = speed * math.cos(ang) * math.sin(yaw), y = speed * math.sin(ang), z = speed * math.cos(ang) * math.cos(yaw)}
    local ws = (rnd() * 2 - 1) * wind.speed
    local a = {x = ws * math.cos(wind.dir), y = g, z = ws * math.sin(wind.dir)}
    local h, why = wum.game.sweep(p, v, a, 10000)
    if h then S.sweeps = S.sweeps + 1 S.hits = S.hits + 1
    elseif why == "budget" then S.budget = S.budget + 1 break
    elseif why then S.errors = S.errors + 1 break
    else S.sweeps = S.sweeps + 1 end
  end
  S.stressFrames = S.stressFrames + 1
end

local function trackFrame()
  local ents = wum.game.entities({"projectile", "walker", "flyer", "mine"})
  if not ents then return end
  local now = ents.now
  local seen = {}
  for _, e in ipairs(ents) do
    seen[e.handle] = true
    if (e.kind == "projectile") and e.motion == "parabolic" and not S.shells[e.handle] then
      local h, hl = wum.game.sweep(e.p0, e.v0, e.a), wum.game.sweep(e.p0, e.v0, e.a, 10000)
      local rec = {h = #S.log + 1, handle = e.handle, label = e.label, now = now, wind = (wum.game.match() or {}).wind, t0 = e.t0, p0 = v3(e.p0), v0 = v3(e.v0), a = v3(e.a),
                   hit = h and {h.x, h.y, h.z, h.t, h.frame} or false,
                   hit10s = hl and {hl.x, hl.y, hl.z, hl.t, hl.frame} or false, water = (wum.game.match() or {}).waterLevel}
      S.shells[e.handle] = rec
      S.log[#S.log + 1] = rec
      out("shell", rec)
    elseif (e.kind == "projectile") and S.shells[e.handle] then
      local rec = S.shells[e.handle]
      -- the nearest worm or object, for a shell that ends on something the land sweep does not see
      rec.near = nil
      local function near(what, p)
        local d = math.sqrt((p.x - e.pos.x) ^ 2 + (p.y - e.pos.y) ^ 2 + (p.z - e.pos.z) ^ 2)
        if not rec.near or d < rec.near.d then rec.near = {what = what, d = d} end
      end
      for _, w in ipairs(wum.game.worms() or {}) do if w.alive then near("worm" .. w.slot, w.pos) end end
      for _, o in ipairs(wum.game.entities({"mine", "barrel", "crate", "sentry"}) or {}) do if o.pos then near(o.kind, o.pos) end end
      rec.last = v3(e.pos) rec.lastP0 = e.p0 and v3(e.p0) or nil rec.lastNow = now
    end
    if e.kind == "walker" or e.kind == "flyer" then
      local x = S.walkers[e.handle]
      if not x then
        x = {label = e.label, kind = e.kind, frames = 0, seen = 0, gaps = 0, moved = 0, last = nil, lastNow = now}
        S.walkers[e.handle] = x
        out("walker+", {h = e.handle, label = e.label, kind = e.kind, motion = e.motion, now = now})
      end
      x.seen = x.seen + 1
      if x.last and (x.last[1] ~= e.pos.x or x.last[3] ~= e.pos.z or x.last[2] ~= e.pos.y) then x.moved = x.moved + 1 end
      x.last = v3(e.pos)
      x.motion = e.motion
    end
  end
  for h, x in pairs(S.walkers) do
    if not x.gone then
      x.frames = x.frames + 1
      if not seen[h] then
        x.gone = true
        x.frames = x.frames - 1
        out("walker-", {h = h, label = x.label, frames = x.frames, seen = x.seen, moved = x.moved, last = x.last})
      end
    end
  end
  for h, rec in pairs(S.shells) do
    if not rec.gone and not seen[h] then
      rec.gone = true
      S.shells[h] = nil  -- the engine reuses handles: a later shell may come with this one
      out("shell-", {h = rec.h, last = rec.last, lastP0 = rec.lastP0, lastNow = rec.lastNow, hit = rec.hit})
    end
  end
  -- worm states: log each change of the active worm's state
  local slot = wum.game.activeWorm()
  for _, w in ipairs(wum.game.worms() or {}) do
    if w.slot == slot and S.states[slot] ~= w.state then
      S.states[slot] = w.state
      out("state", {slot = slot, state = w.state, ps = w.physicsState, now = now})
    end
  end
end

wum.events.on("melange.frame", function()
  if not wum.game.inMatch() then return end
  S.frames = S.frames + 1
  if S.stressN > 0 then stressFrame() end
  if S.track then trackFrame() end
end)

-- Every land change (an explosion's crater): paired with the last shell seen, for the sweep-vs-impact check.
S.shapes = {}
wum.events.on("Land.NewShape", function(e)
  local p = e.pos or {}
  local last = S.log[#S.log]
  local rec = {pos = {p[1], p[2], p[3]}, radius = e.radius, shell = last and last.h or nil, pred = last and last.hit or nil}
  S.shapes[#S.shapes + 1] = rec
  out("shape", rec)
end)
function CR.shapes() return enc(S.shapes) end
function CR.reset() S.shells, S.log, S.shapes, S.walkers, S.states = {}, {}, {}, {}, {} S.sweeps, S.hits, S.budget, S.errors = 0, 0, 0, 0 return true end
