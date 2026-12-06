-- hints-test, client side: logs every melange.note of this mod in arrival order, and exposes what it saw.
local seen = {}
HINTS_TEST = {seen = seen}
wum.events.on("melange.note", function(e)
  if e.mod ~= "hints-test" then return end
  local s = e.seq .. ":" .. e.key .. ":" .. (e.value and wum.json.encode(e.value) or "nil")
  seen[#seen + 1] = s
  wum.log.info("hints-test note " .. s)
end)
