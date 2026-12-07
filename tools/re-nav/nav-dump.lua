
-- re-nav nav dump (Lua 5.4, client). Appended to a TEST COPY of va-probe's client/init.lua by tools/re-nav/kitcopy.mjs
-- (the copy also gets "permissions": {"unsafe": true}; the instance runs with [Thumper] AutoGrantDeepDesert=1). Never
-- shipped. Pure reads of AISceneGraphService (this = [0x959a5c]) through wum.unsafe.read, called by `pt lua --mod va-probe`.
-- Layout: docs/re/hands-nav.md "Nav layout" (grids +0x60/+0x64, cell +0x6c, origin +0x78/+0x80, jump tables +0x34..+0x40).
NAVDUMP = {}
local U = wum.unsafe
local function rd(a, t, n) return U.read(a, t, n) end

function NAVDUMP.info()
  local s = rd(0x959a5c, "u32")
  if not s or s == 0 then return { svc = 0 } end
  local gb, ge = rd(s + 0x60, "u32"), rd(s + 0x64, "u32")
  local o = {
    svc = s, vt = rd(s, "u32"), grids = (ge - gb) // 4, cell = rd(s + 0x6c, "f32"), dy = rd(s + 0x70, "f32"),
    ox = rd(s + 0x78, "f32"), oy = rd(s + 0x7c, "f32"), oz = rd(s + 0x80, "f32"), area = rd(s + 0x90, "f32"),
    safeFall = rd(s + 0x9c, "f32"), jumpN = { rd(s + 0x34, "i32"), rd(s + 0x38, "i32") },
    jumpPtr = { rd(s + 0x3c, "u32"), rd(s + 0x40, "u32") }, first = rd(s + 0x20, "u32"), b30 = rd(s + 0x30, "u8"),
    startYOffset = rd(0x959a64, "f32"), collisionStep = rd(0x90ec0c, "f32"), mapUpd = rd(0x959ac0, "i32"),
    list = {},
  }
  for i = 0, o.grids - 1 do
    local g = rd(gb + 4 * i, "u32")
    local b = rd(g, "f32", 6)
    local q = { rd(g + 0x18, "i16"), rd(g + 0x1a, "i16"), rd(g + 0x1c, "i16"), rd(g + 0x1e, "i16") }
    local L = {}
    for l = 0, 1 do
      local ob, oe = rd(g + 0x2c + 0x18 * l, "u32"), rd(g + 0x30 + 0x18 * l, "u32")
      local pa, pae = rd(g + 0x5c + 0x18 * l, "u32"), rd(g + 0x60 + 0x18 * l, "u32")
      local pb, pbe = rd(g + 0x8c + 0x18 * l, "u32"), rd(g + 0x90 + 0x18 * l, "u32")
      L[l + 1] = { occ = ob, nOcc = oe - ob, a = pa, nA = (pae - pa) // 4, b = pb, nB = (pbe - pb) // 4 }
    end
    o.list[i + 1] = { g = g, min = { b[1], b[2], b[3] }, max = { b[4], b[5], b[6] }, x0 = q[1], z0 = q[2], x1 = q[3], z1 = q[4], layers = L }
  end
  return o
end

-- The cells of grid gi (1-based), layer l (1 or 2), indexes [from, from+count): "i:flag:a:b;" for every cell, or only
-- the clear ones (flag 0) when onlyClear. Heights rounded to 0.01.
function NAVDUMP.cells(gi, l, from, count, onlyClear)
  local info = NAVDUMP.info()
  local G = info.list[gi]
  local L = G.layers[l]
  local n = math.min(count, L.nOcc - from)
  if n <= 0 then return "" end
  local occ = rd(L.occ + from, "bytes", n)
  local A = rd(L.a + 4 * from, "f32", n)
  local B = rd(L.b + 4 * from, "f32", n)
  if n == 1 then A = { A }; B = { B } end
  local out = {}
  for k = 1, n do
    local f = occ:byte(k)
    if not onlyClear or f == 0 then
      out[#out + 1] = string.format("%d:%d:%.2f:%.2f", from + k - 1, f, A[k], B[k])
    end
  end
  return table.concat(out, ";")
end

-- Flag histogram of every grid and layer.
function NAVDUMP.flags()
  local info = NAVDUMP.info()
  local h = {}
  for gi, G in ipairs(info.list) do
    for l = 1, 2 do
      local L = G.layers[l]
      if L.nOcc > 0 then
        local occ = rd(L.occ, "bytes", L.nOcc)
        for k = 1, #occ do local f = occ:byte(k); local key = gi .. "/" .. l .. "/" .. f; h[key] = (h[key] or 0) + 1 end
      end
    end
  end
  return h
end

-- Jump table t (1 forward, 2 backflip): "dx,dz:flag:max:min;" for entries with max >= min (reachable).
function NAVDUMP.jump(t)
  local s = rd(0x959a5c, "u32")
  local n, p = rd(s + 0x34 + 4 * (t - 1), "i32"), rd(s + 0x3c + 4 * (t - 1), "u32")
  local out = {}
  for j = 0, n - 1 do
    for i = 0, n - 1 do
      local e = p + (n * j + i) * 12
      local f, mx, mn = rd(e, "u8"), rd(e + 4, "f32"), rd(e + 8, "f32")
      if mx >= mn then out[#out + 1] = string.format("%d,%d:%d:%.2f:%.2f", i, j, f, mx, mn) end
    end
  end
  return n .. "|" .. table.concat(out, ";")
end
