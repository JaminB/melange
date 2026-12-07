#!/usr/bin/env node
// re-flight experiment runner (offline Erg Test on a leased solo game). One persistent Oasis connection; one experiment
// per turn: wait for a fresh turn in play, park the active worm at the start point, take the item, run the scripted
// presses (TestInput va.seq through the automation queue, logic-timed), wait until the worm rests, end the turn.
// usage: node fly.mjs <lease> <inst> <plan.json> <out.jsonl>
// plan.json: {"start":[x,y,z] or "parks":[[x,y,z] per worm slot], "give":true, "experiments":[{"id":"j01","item":"kUtilityJetpack",
//             "press":[{"in":"Input.FireUtil","at":0,"ms":1500}], "start":[x,y,z]?, "restSec":20, "lead":800}]}
// Each experiment writes one JSON line: id, turn, slot, the log offsets of its recorder lines, the automation lines.
import fs from "node:fs";
import { pathToFileURL } from "node:url";
import { spawn } from "node:child_process";

const PTDIR = process.env.PT_DIR || "C:/Users/Jamin/Desktop/melange-wt-playtest/tools/playtest";
const imp = (p) => import(pathToFileURL(`${PTDIR}/${p}`).href);
const { loadConfig } = await imp("lib/config.mjs");
const G = await imp("lib/game.mjs");
const O = await imp("lib/oasis.mjs");
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const [lease, inst, planFile, outFile] = process.argv.slice(2);
const plan = JSON.parse(fs.readFileSync(planFile, "utf8"));
const info = G.readInfo(cfg, lease, inst);
const LOG = G.melangeLog(cfg, inst);
const size = () => { try { return fs.statSync(LOG).size; } catch { return 0; } };
const note = (...m) => console.error(new Date().toISOString().slice(11, 23), ...m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))));
let conn = null;
async function call(m, p = {}, t = 15000) {
  for (let i = 0; i < 4; i++) {
    try { if (!conn) { const u = G.oasisUrl(cfg, inst, info); conn = await O.open(u.url); } return await conn.call(m, p, t); }
    catch (e) { if (e instanceof O.RpcError && e.code !== -1) throw e; try { conn?.close?.(); } catch { /* */ } conn = null; await sleep(600); }
  }
  throw new Error(`${inst}: ${m} failed`);
}
async function lua(code) { const r = await call("lua.eval", { target: "client", code }); if (!r.ok) throw new Error(r.text); try { return JSON.parse(r.text); } catch { return r.text; } }
const STATE = `local t = wum.game.turn() or {} local m = wum.game.match() or {} local a = nil
for _, w in ipairs(wum.game.worms() or {}) do if w.slot == t.worm then a = {x = w.pos.x, y = w.pos.y, z = w.pos.z, yaw = w.yaw, weapon = w.weapon, hp = w.health} end end
local c = wum.render.gameCamera and wum.render.gameCamera() local cam = c and math.atan(c.fwd.x, c.fwd.z)
return wum.json.encode({cam = cam, tick = wum.game.tick(), idx = t.index, worm = t.worm, phase = t.phase, ttr = m.turnMsLeft, a = a})`;
const flCount = (from) => G.readFrom(LOG, from).text.split("\n").filter((l) => / va-kit @\d+: fl /.test(l)).length;

// One va.seq line (private TestInput, re-rope): presses and releases timed in logic time (the sim's own 20 ms steps).
function lines(press) {
  if (!press.length) return [];
  return ["va.seq " + [...press].sort((x, y) => x.at - y.at).map((p) => `${p.in}:${p.ms}@${p.at}`).join(",")];
}

let lastTurn = -1;
const gave = new Set();
for (const ex of plan.experiments) {
  // a fresh turn in play with time for the experiment
  let s;
  const end = Date.now() + 240000;
  for (;;) {
    try { s = await lua(STATE); } catch (e) { s = null; }
    if (s && s.phase === "play" && s.idx > lastTurn && (s.ttr ?? 0) > (ex.minTtr ?? 30000)) break;
    if (s && s.phase === "play" && s.idx > lastTurn && (s.ttr ?? 0) <= (ex.minTtr ?? 30000)) { lastTurn = s.idx; await call("level.test.endTurn", {}); }
    if (Date.now() > end) { note("no fresh turn"); process.exit(1); }
    await sleep(250);
  }
  lastTurn = s.idx;
  if (plan.give && !gave.has(s.idx)) {
    await call("level.test.lua", { code: 'for _, t in {0, 1} do for _, n in {"Inventory.Alliance0" .. t, "Inventory.Team0" .. t} do local lock, inv = EditContainer(n); inv.Jetpack = -1; inv.Parachute = -1; CloseContainer(lock) end end return "given"' });
    gave.add(s.idx);
  }
  const park = plan.parks?.[s.worm];
  const start = ex.start || plan.start || park;
  if (park && !gave.has("parked")) { for (let i = 0; i < plan.parks.length; i++) await call("level.test.placeWorm", { worm: i, pos: plan.parks[i] }); gave.add("parked"); await sleep(1500); }
  if (start) await call("level.test.placeWorm", { worm: s.worm, pos: start });
  if (ex.item) await call("level.test.selectWeapon", { weapon: ex.item });
  // the park and the pick land at the next sim tick
  let a = null;
  for (let i = 0; i < 40; i++) { await sleep(150); const q = await lua(STATE); a = q.a; if ((!ex.item || (a && a.weapon >= 0)) && (!start || (a && Math.abs(a.x - start[0]) < 1 && Math.abs(a.z - start[2]) < 1))) break; }
  await sleep(ex.lead ?? 800);
  const from = size();
  const q0 = await lua(STATE), t0 = q0.tick;
  if (ex.pre) note(ex.id, "pre", await call("level.test.lua", { code: ex.pre }));
  const seq = lines(ex.press || []);
  // a screenshot during the sequence (ms after its start) or after the rest, through pt grab (labels start re-flight-)
  const grabs = [];
  const grab = (label) => new Promise((res) => {
    const c = spawn(process.execPath, [`${PTDIR}/pt.mjs`, "grab", "--lease", lease, "--inst", inst, "--label", `re-flight-${label}`], { stdio: ["ignore", "pipe", "ignore"] });
    let o = ""; c.stdout.on("data", (d) => (o += d)); c.on("close", () => { const l = o.trim().split(/\r?\n/).pop(); try { res(JSON.parse(l).file); } catch { res(l); } });
  });
  if (ex.grabAt != null) grabs.push(sleep(ex.grabAt).then(() => grab(`${ex.id}-mid`)));
  // RPCs at wall-clock offsets from the sequence start (e.g. a weapon pick in flight): {"at": ms, "m": method, "p": {}}
  for (const r of ex.rpcAt || []) grabs.push(sleep(r.at).then(() => call(r.m, r.p || {}).then((x) => ({ rpc: r.m, at: r.at, x }), (e) => ({ rpc: r.m, err: e.message }))));
  note(ex.id, "turn", s.idx, "worm", s.worm, "tick", t0, seq.join("; "));
  // "up": the worm is dropped from this height over its park as the sequence starts (a test-tool fall, posted steering)
  if (ex.up) await call("level.test.placeWorm", { worm: s.worm, pos: [start[0], start[1] + ex.up, start[2]] });
  if (seq.length) await G.runSequence(cfg, inst, info, seq, { waitSec: 60 });
  await sleep(1000 + Math.max(0, ...(ex.press || []).map((p) => p.at + p.ms)));
  // until the recorder goes quiet (the worm rests)
  const rEnd = Date.now() + (ex.restSec ?? 20) * 1000;
  let n0 = flCount(from), quietSince = Date.now();
  while (Date.now() < rEnd) { await sleep(300); const n = flCount(from); if (n !== n0) { n0 = n; quietSince = Date.now(); } else if (Date.now() - quietSince > 1500) break; }
  const after = await lua(STATE);
  if (ex.grabAfter) grabs.push(grab(`${ex.id}-after`));
  const shots = await Promise.all(grabs);
  const rec = { id: ex.id, item: ex.item, press: ex.press, windSet: ex.windSet, start, turn: s.idx, slot: s.worm, tickBefore: t0, cam0: q0.cam, cam1: after.cam, from, to: size(), seq, before: a, after: after.a, afterTick: after.tick, shots };
  fs.appendFileSync(outFile, JSON.stringify(rec) + "\n");
  note(ex.id, "done", after.a, shots);
  if (!after.a || !Number.isFinite(after.a.x) || (after.a.x === 0 && after.a.z === 0)) { note("bad worm state, stop"); process.exit(3); }
  // back to the worm's own park, so that no later flight meets it
  if (park) await call("level.test.placeWorm", { worm: s.worm, pos: park }).catch((e) => note("park", e.message));
  await sleep(400);
  if (!ex.keepTurn) { try { await call("level.test.endTurn", {}); } catch (e) { note("endTurn", e.message); } }
}
try { conn?.close?.(); } catch { /* */ }
process.exit(0);
