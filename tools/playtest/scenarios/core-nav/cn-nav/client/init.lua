-- cn-nav: test-only client mod for core-nav.mjs. Nothing runs until CN_NAV.start() (a control match never calls nav).
CN_NAV = {}
local on, graph, calls, whys, slowest = false, nil, 0, {}, 0

function CN_NAV.start() on, graph, calls, whys, slowest = true, nil, 0, {}, 0 return 1 end
function CN_NAV.stop() on, graph = false, nil return 1 end

wum.events.on("melange.frame", function()
  if not on or graph then return end
  local t0 = os.clock()
  local g, why = wum.game.nav()
  slowest = math.max(slowest, os.clock() - t0)
  calls = calls + 1
  if g then graph = g else whys[why] = (whys[why] or 0) + 1 end
end)

function CN_NAV.stats()
  return wum.json.encode({ready = graph ~= nil, calls = calls, whys = whys, slowestMs = slowest * 1000, heapKb = collectgarbage("count"),
    nodes = graph and #graph.nodes, links = graph and #graph.links, cell = graph and graph.cell,
    same = graph and wum.game.nav() == graph, now = not graph and select(2, wum.game.nav()) or nil})
end

-- rows first..first+n-1 of "nodes" or "links", "a,b,c,d;..."
function CN_NAV.rows(what, first, n)
  local o = {}
  for i = first, math.min(first + n - 1, #graph[what]) do
    local r = graph[what][i]
    if what == "nodes" then o[#o + 1] = string.format("%.3f,%.3f,%.3f,%d", r[1], r[2], r[3], r[4])
    else o[#o + 1] = string.format("%d,%d,%s,%.0f", r[1], r[2], r[3], r[4]) end
  end
  return wum.json.encode({rows = table.concat(o, ";")})
end
