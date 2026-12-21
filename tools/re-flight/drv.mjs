#!/usr/bin/env node
// re-flight driver: one bounded command against a leased game (offline Erg Test on W, or one peer of a LocalNet pair),
// over the shared pt harness's libraries. Every command prints one JSON line.
//   node drv.mjs <lease> <inst> state                         turn, phase, worms (client wum.game)
//   node drv.mjs <lease> <inst> lua '<client lua>'            client lua.eval (wum.json.encode the result)
//   node drv.mjs <lease> <inst> rpc <method> '<json>'         any Oasis method
//   node drv.mjs <lease> <inst> waitplay [--after <turn>] [--sec n]   until a turn is in its play phase
//   node drv.mjs <lease> <inst> seq '<line>;<line>;...'       automation lines (va.press ..., wait <ms>) in game time
//   node drv.mjs <lease> <inst> rest [--sec n]                until the active worm rests (fl lines stop)
//   node drv.mjs <lease> <inst> ground --out ground.json      the land's height grid, for plan.py and fit.py
//   node drv.mjs <lease> <inst> fl [--from <byte offset>]     the recorder's fl/flw lines since an offset
import fs from "node:fs";
import { pathToFileURL } from "node:url";

const PTDIR = process.env.PT_DIR || "C:/Users/Jamin/Desktop/melange-wt-playtest/tools/playtest";
const imp = (p) => import(pathToFileURL(`${PTDIR}/${p}`).href);
const { loadConfig } = await imp("lib/config.mjs");
const G = await imp("lib/game.mjs");
const O = await imp("lib/oasis.mjs");
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const [lease, inst, cmd, ...rest] = process.argv.slice(2);
const opt = {};
const pos = [];
for (let i = 0; i < rest.length; i++) if (rest[i].startsWith("--")) opt[rest[i].slice(2)] = rest[++i]; else pos.push(rest[i]);
const out = (o) => { console.log(JSON.stringify(o)); };

const info = G.readInfo(cfg, lease, inst);
const LOG = G.melangeLog(cfg, inst);
let conn = null;
async function call(m, p = {}, t = 15000) {
  for (let i = 0; i < 3; i++) {
    try { if (!conn) { const u = G.oasisUrl(cfg, inst, info); conn = await O.open(u.url); } return await conn.call(m, p, t); }
    catch (e) { if (e instanceof O.RpcError && e.code !== -1) throw e; try { conn?.close?.(); } catch { /* */ } conn = null; await sleep(800); }
  }
  throw new Error(`${inst}: ${m} failed 3 times`);
}
async function lua(code) { const r = await call("lua.eval", { target: "client", code }); if (!r.ok) throw new Error(r.text); try { return JSON.parse(r.text); } catch { return r.text; } }
const STATE = `local t = wum.game.turn() or {} local m = wum.game.match() or {} local ws = {}
for _, w in ipairs(wum.game.worms() or {}) do ws[#ws + 1] = {slot = w.slot, team = w.team, alive = w.alive, hp = w.health, x = w.pos.x, y = w.pos.y, z = w.pos.z, yaw = w.yaw, weapon = w.weapon} end
return wum.json.encode({tick = wum.game.tick(), idx = t.index, team = t.team, worm = t.worm, phase = t.phase, ttr = m.turnMsLeft, water = m.waterLevel, worms = ws})`;
const size = () => { try { return fs.statSync(LOG).size; } catch { return 0; } };
const flLines = (from) => G.readFrom(LOG, from).text.split("\n").filter((l) => / va-kit @\d+: flw? /.test(l)).map((l) => l.replace(/\r$/, "").replace(/^.* va-kit @\d+: /, ""));

try {
  if (cmd === "state") out({ ok: true, ...(await lua(STATE)), logSize: size() });
  else if (cmd === "lua") out({ ok: true, value: await lua(pos[0]) });
  else if (cmd === "rpc") out({ ok: true, result: await call(pos[0], pos[1] ? JSON.parse(pos[1]) : {}, 60000) });
  else if (cmd === "waitplay") {
    const after = Number(opt.after ?? -1), end = Date.now() + Number(opt.sec ?? 120) * 1000;
    let s;
    while (Date.now() < end) { try { s = await lua(STATE); if (s.phase === "play" && s.idx > after) break; } catch { /* */ } await sleep(400); }
    out({ ok: !!s && s.phase === "play" && s.idx > after, ...(s || {}), logSize: size() });
  } else if (cmd === "seq") {
    const lines = pos[0].split(";").map((x) => x.trim()).filter(Boolean);
    const from = size();
    const r = await G.runSequence(cfg, inst, info, lines, { waitSec: Number(opt.sec ?? 60) });
    out({ ok: r.found !== false, from, ...r });
  } else if (cmd === "rest") {
    const end = Date.now() + Number(opt.sec ?? 40) * 1000, quiet = Number(opt.quiet ?? 1500);
    let last = size(), lastChange = Date.now(), n0 = flLines(Number(opt.from ?? last)).length;
    while (Date.now() < end) { await sleep(250); const n = flLines(Number(opt.from ?? last)).length; if (n !== n0) { n0 = n; lastChange = Date.now(); } else if (Date.now() - lastChange > quiet) break; }
    out({ ok: true, lines: n0, logSize: size() });
  } else if (cmd === "ground") {
    // a ground height grid by wum.game.landRay straight down (at most 256 rays a frame: two rows a call)
    const [X0, Z0, STEP, NX, NZ] = [opt.x0 ?? -600, opt.z0 ?? -700, 10, 110, 100].map(Number);
    const h = [];
    while (h.length < NZ) {
      const rows = await lua(`local out = {} for iz = ${h.length}, ${h.length + 1} do local r = {} for ix = 0, ${NX - 1} do local x, z = ${X0} + ix * ${STEP}, ${Z0} + iz * ${STEP}
        local t = wum.game.landRay(x, 900, z, x, -100, z) r[ix + 1] = t and string.format("%.1f", 900 - t * 1000) or "-200" end out[#out + 1] = "[" .. table.concat(r, ",") .. "]" end return "[" .. table.concat(out, ",") .. "]"`);
      h.push(...rows);
    }
    fs.writeFileSync(opt.out, JSON.stringify({ x0: X0, z0: Z0, step: STEP, h }));
    out({ ok: true, rows: h.length });
  } else if (cmd === "fl") out({ ok: true, lines: flLines(Number(opt.from ?? 0)) });
  else out({ ok: false, error: "commands: state, lua, rpc, waitplay, seq, rest, fl" });
} catch (e) { out({ ok: false, error: String(e.message || e) }); }
try { conn?.close?.(); } catch { /* */ }
process.exit(0);
