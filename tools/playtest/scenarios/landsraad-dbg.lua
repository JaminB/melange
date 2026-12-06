-- TEST ONLY: landsraad-prompt.mjs appends this to a COPY of Landsraad's client/init.lua, never to the plugin itself.
-- It exposes the panel's namespaces to lua.eval, runs queued functions inside the mod's own frame, and (while gest is
-- set) claims a small region under the frontend cursor, so a posted automation click there is a real click delivered
-- to this mod (the gesture wum.ai.ask needs) and runs D.onClick.
LANDSRAAD_DBG = {AI = AI, ST = ST, SHELL = SHELL, W = W, LOBBY = LOBBY, U = U, MAIN = MAIN, q = {}, log = {}, gest = false}
wum.draw.on("screen", function()
  local D = LANDSRAAD_DBG
  if D.gest then
    if not D.gx then
      local x, y = wum.input.cursor()
      if not x then
        local ww, wh = wum.render.windowSize()
        x, y = ww / 2, wh / 2
      end
      D.gx, D.gy = x, y
    end
    wum.input.region("dbg.gesture", D.gx - 40, D.gy - 20, D.gx + 40, D.gy + 20, {frames = 2})
  end
  if #D.q > 0 then
    local q = D.q
    D.q = {}
    for _, f in ipairs(q) do
      local ok, a, b = pcall(f)
      D.log[#D.log + 1] = "q " .. tostring(ok) .. " " .. tostring(a) .. " " .. tostring(b)
    end
  end
end)
wum.events.on("melange.input.mouse", function(p)
  local D = LANDSRAAD_DBG
  if p.down == false and D.onClick then
    local f = D.onClick
    D.onClick = nil
    local ok, a, b = pcall(f)
    D.log[#D.log + 1] = "click " .. tostring(p.region) .. " " .. tostring(ok) .. " " .. tostring(a) .. " " .. tostring(b)
  end
end)
