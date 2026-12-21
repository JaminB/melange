#!/usr/bin/env node
// re-arsenal (Mentat build, DESIGN 3.7): use every stock panel item and crate effect that no other RE task owns once,
// offline on a solo instance, by posted inputs only, and record what each one does.
//
//   node re-arsenal.mjs offline [--inst W] [--build <dist>] [--only a,b] [--out <dir>] [--seed n]
//
// Inputs (the item's use) are posted only through:
//   - the core test tool test_select_weapon ([Testing] Enabled=1): Weapon.DelayedPanelChanged <id>, what a panel pick sends;
//   - the private TestInput verbs va.press Input.<Name> <ms> and va.post Input.<MessageName> (the button poster 0x5056b0,
//     what a key or mouse button calls).
// Fixtures (never an item's use): level.test (the Erg Test Quick Game start, a style's plain fields), level.test.roundTime
// (no sudden death), level.test.lua (inventories; a crate of a chosen content at a level knot), level.test.placeWorm (a
// worm stood next to its target), level.test.endTurn (the turn timer's own time-out between cases).
// Evidence per case: bus.names count deltas (every engine message posted or delivered while the case ran), worm health,
// position and weapon before and after, entities.list kinds before and after, the turn phase timeline, and an mt.grab
// shot named re-arsenal-<lease>-<case>. Everything goes to <out>/cases.jsonl and the lease's run folder.
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";

const HERE = path.posix.dirname(fileURLToPath(import.meta.url).replace(/\\/g, "/"));
const PTDIR = path.posix.dirname(HERE);
const PT = `${PTDIR}/pt.mjs`;
const WT = path.posix.dirname(path.posix.dirname(PTDIR));
const NODE = process.execPath;
const DESKTOP = "C:/Users/Jamin/Desktop";

const argv = process.argv.slice(2);
const MODE = argv[0] || "offline";
const A = {};
for (let i = 1; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
}
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/re-arsenal`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  try { fs.appendFileSync(LOGF, line + "\n"); } catch { /* */ }
};
const BUILD = A.build || `${DESKTOP}/melange-wt-aiprobe/dist-va-aiprobe`;
const PROBE = A.probe || `${DESKTOP}/melange-private/testmods/va-probe`;
const INSTS = String(A.inst || "W").split(",");
let INST = INSTS[0];
const SEED = Number(A.seed || 7);   // the Test's logic seed is the engine's; this one only orders nothing yet (recorded)
const MAP = A.map || "Multi.DinerMight";
const TAP = A.tap || "va.post";   // the verb that posts one message with no release
const ONLY = A.only ? String(A.only).split(",") : null;

function pt(args, timeoutSec = 560, ptTimeout = Math.min(540, timeoutSec - 15)) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(ptTimeout)], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}

// ---------------------------------------------------------------- the game
let L = null, g = null, runDir = null;
function gameOf(lease, inst) {
  const info = G.readInfo(cfg, lease, inst);
  const x = { inst, info, conn: null };
  x.connect = async () => { const u = G.oasisUrl(cfg, inst, info)?.url; if (!u) throw new Error("no Oasis URL"); x.conn = await O.open(u); return x; };
  x.call = async (m, p = {}, t = 15000) => {
    for (let i = 0; i < 3; i++) {
      try { if (!x.conn) await x.connect(); return await x.conn.call(m, p, t); }
      catch (e) { if (e instanceof O.RpcError && e.code !== -1 && e.code !== -2) throw e; try { x.conn?.close?.(); } catch { /* */ } x.conn = null; await sleep(1000); }
    }
    throw new Error(`${m} failed 3 times`);
  };
  x.lua = async (code, target = "client") => {
    const r = await x.call("lua.eval", { target, code });
    if (!r.ok) throw new Error(r.text);
    try { return JSON.parse(r.text); } catch { return r.text; }
  };
  x.seq = (lines, waitSec = 30) => G.runSequence(cfg, inst, info, lines, { waitSec });
  x.tool = async (name, args = {}) => {
    const r = await x.call("mcp.call", { name, arguments: args }, 20000);
    const txt = r?.content?.[0]?.text ?? r?.text ?? JSON.stringify(r);
    try { return { ok: !r?.isError, value: JSON.parse(txt) }; } catch { return { ok: !r?.isError, value: txt }; }
  };
  return x;
}

const STATE_LUA = `local o = {worms = {}, ents = nil}
for _, w in ipairs(wum.game.worms() or {}) do o.worms[#o.worms + 1] = {slot = w.slot, team = w.team, hp = w.health, alive = w.alive, x = w.pos.x, y = w.pos.y, z = w.pos.z, yaw = w.yaw, aim = w.aim, weapon = w.weapon, vy = w.vel and w.vel.y or 0} end
local t = wum.game.turn() or {}
o.turn = {index = t.index, team = t.team, worm = t.worm, phase = t.phase, mine = t.mine}
local m = wum.game.match and wum.game.match() or nil
if m then o.match = {turnMsLeft = m.turnMsLeft, roundMsLeft = m.roundMsLeft, water = m.waterLevel, sudden = m.suddenDeath} end
o.tick = wum.game.tick()
return wum.json.encode(o)`;
const state = () => g.lua(STATE_LUA);
async function counts() {
  const r = await g.call("bus.names", {}, 20000);
  const m = {};
  for (const x of r || []) m[x.name] = (x.posts || 0) + (x.deliveries || 0);
  return m;
}
const NOISY = /^(Camera\.|HUD\.|Hud\.|Render|Frame|Sound|Audio|Particle|Gfx|Graphic|Timer\.Update|Input\.Mouse|Input\.SomeInput|GameLogic\.UpdateTurnTime|Wind\.|Water\.Update|FE\.|Draw|Comment\.)/;
function diffCounts(a, b) {
  const out = {};
  for (const [k, v] of Object.entries(b)) { const d = v - (a[k] || 0); if (d > 0 && !NOISY.test(k)) out[k] = d; }
  return out;
}
async function entities() {
  try { const r = await g.call("entities.list", {}, 15000); return Array.isArray(r) ? r : r?.entities || []; } catch (e) { return { error: e.message }; }
}
const kindsOf = (es) => { const m = {}; for (const e of Array.isArray(es) ? es : []) { const k = `${e.kind}:${e.label || e.type || ""}`; m[k] = (m[k] || 0) + 1; } return m; };
async function grabShot(label) {
  const name = `re-arsenal-${L}-${label}`.slice(0, 64);
  const src = `${G.dataDir(cfg, INST)}/m1t/${name}.png`;
  try { fs.unlinkSync(src); } catch { /* none */ }
  await g.seq([`mt.grab ${name}`], 20);
  for (let i = 0; i < 40 && !fs.existsSync(src); i++) await sleep(250);
  if (!fs.existsSync(src)) return null;
  const dest = `${runDir}/shots/${name}.png`;
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.copyFileSync(src, dest);
  try { fs.unlinkSync(src); } catch { /* */ }
  return dest;
}
async function tickLua(code) {
  const before = (await g.call("level.test.lua", {})).seq;
  await g.call("level.test.lua", { code });
  for (let i = 0; i < 50; i++) {
    await sleep(100);
    const q = await g.call("level.test.lua", {});
    if (q.seq > before && !q.pending) { const run = q.runs[q.runs.length - 1]; return { ok: run.ok, text: run.text }; }
  }
  return { ok: false, text: "did not run" };
}
async function groundAt(x, z, from = 2500) {
  const r = await g.call("level.test.landRay", { segments: [[x, from, z, x, -600, z]] }, 20000);
  const ray = r.rays?.[0];
  return ray?.hit ? ray.at[1] : null;
}
async function place(slot, x, z, anchor = false, from = 2500) {
  const y = await groundAt(x, z, from);
  if (y === null) return { ok: false, why: "no ground" };
  await g.call("level.test.placeWorm", { worm: slot, pos: [x, y + 2, z], anchor });
  await sleep(600);
  return { ok: true, y };
}

// The flattest spot near any living worm for a worm facing `yaw`: centre, and the ground ahead to `reach` (with side
// points at 16 and 36 units: the Sentry Gun's own five probe points, table 0x91f9cc), all within a few units of height.
async function rays(list) {
  const out = [];
  for (let i = 0; i < list.length; i += 64) {
    const r = await g.call("level.test.landRay", { segments: list.slice(i, i + 64) }, 20000);
    out.push(...r.rays.map((x) => (x.hit ? x.at[1] : null)));
  }
  return out;
}
async function arena(s, yaw, reach) {
  const water = (s.match?.water || 0) + 15;
  const cand = [];
  for (const w of s.worms.filter((x) => x.alive)) for (let dx = -180; dx <= 180; dx += 30) for (let dz = -180; dz <= 180; dz += 30) cand.push({ x: w.x + dx, z: w.z + dz, top: w.y + 70 });
  const y0 = await rays(cand.map((c) => [c.x, c.top, c.z, c.x, c.top - 200, c.z]));
  const ok = cand.map((c, i) => ({ ...c, y: y0[i] })).filter((c) => c.y !== null && c.y > water && c.y < c.top - 25);
  const pts = [[0, 10], [0, 26], [-10, 16], [10, 16], [-10, 36], [10, 36], [0, -20]];
  for (let d = 50; d <= reach; d += 20) pts.push([0, d]);
  const F = [Math.sin(yaw), Math.cos(yaw)], R = [Math.cos(yaw), -Math.sin(yaw)];
  const segs = [];
  for (const c of ok) for (const [l, f] of pts) { const x = c.x + R[0] * l + F[0] * f, z = c.z + R[1] * l + F[1] * f; segs.push([x, c.y + 35, z, x, c.y - 40, z]); }
  const ys = await rays(segs);
  let best = null;
  ok.forEach((c, i) => {
    let dev = 0;
    for (let k = 0; k < pts.length; k++) { const y = ys[i * pts.length + k]; dev = Math.max(dev, y === null ? 99 : Math.abs(y - c.y)); }
    if (!best || dev < best.dev) best = { x: c.x, y: c.y, z: c.z, dev };
  });
  return best;
}

// ---------------------------------------------------------------- lease
async function takeLease() {
  if (A.lease) {   // reuse a lease this script took earlier (--keep): the game is already up
    L = A.lease; runDir = E.runDir(cfg, L); g = gameOf(L, INST); await g.connect();
    try { await g.call("level.test.quit", {}); } catch { /* none running */ }
    await sleep(5000);
    return;
  }
  const free = Math.round((fs.statfsSync("C:/").bavail * fs.statfsSync("C:/").bsize) / 1e9);
  if (free < 15) throw new Error(`C: has ${free} GB free`);
  for (let k = 0; !L && k < 240; k++) {
    const r = pt(["lease", ...(INSTS[0] === "any" ? ["--solo"] : ["--inst", INST]), "--guards", "on,matchStarted,allowKills,allowWater", "--max-minutes", "45", "--agent", "re-arsenal",
      "--purpose", "re-arsenal: offline item recipes by posted inputs", "--wait", "3600"], 3720, 3700);
    if (r.ok && r.lease) { L = r.lease.id; INST = r.lease.inst || r.lease.insts[0]; } else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 160)); await sleep(500); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L, INST);
  // pt can grant one instance twice within a second (seen 2026-12-07 00:10:32/33): check ours is the one on record
  await sleep(3000);
  const st = pt(["status"], 60);
  if (!(st.leases || []).some((l) => l.id === L && l.agent === "re-arsenal")) { note("lease lost to a race", L); L = null; return takeLease(); }
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", `va-probe=${PROBE}`, "--only", "va-probe", "--exempt", "va-probe",
    "--ini", "Testing.Enabled=1", "--ini", "Wormsign.Record=0", "--ini", "Rules.Dir=Melange/rules-re-arsenal", "--ini", "Erg.ProjectsDir=Melange/erg-re-arsenal"]);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  const la = pt(["launch", "--lease", L, "--inst", INST]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 300)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST]);
  if (!bo.ok) throw new Error(`boot: ${JSON.stringify(bo).slice(0, 300)}`);
  runDir = E.runDir(cfg, L);
  g = gameOf(L, INST);
  await g.connect();
}
async function endLease(checks) {
  if (!L) return;
  if (A.keep) { try { await g.call("level.test.quit", {}); } catch { /* */ } note("kept lease", L); return; }
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", "re-arsenal", "--worktree", WT], 200);
  note("collect", col.ok);
  const r = pt(["release", "--id", L], 200);
  note("release", L, r.ok, JSON.stringify(r.save || r.restored || {}).slice(0, 200));
  const v = pt(["verdict", "--lease", L, "--scenario", "re-arsenal", ...checks.flatMap((c) => ["--check", `${c.name}=${c.pass ? "pass" : "fail"}:${String(c.detail).replace(/[\r\n]+/g, " ").slice(0, 300)}`]), "--finish"], 200);
  note("verdict", L, v.ok, v.verdict?.pass ?? v.pass, v.error || "");
}

// ---------------------------------------------------------------- the Test match
const TEAMS = Number(A.teams || 3), WORMS = Number(A.worms || 2);
async function startTest() {
  const body = {
    base: MAP, teams: Array.from({ length: TEAMS }, () => ({ human: true, worms: WORMS })), spawns: "safe",
    scheme: { name: "re_arsenal", fields: { TurnTime: 90000, RoundTime: 3600000, RandomCrateChancePerTurn: 0, MineFactoryOn: false, TelepadsOn: false, Objects: 0, WormHealth: 400, FallDamage: 0, LandTime: 3000, SuddenDeath: 2 } },
  };
  for (let attempt = 1; attempt <= 3; attempt++) {
    pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
    let r;
    try { r = await g.call("level.test", body, 30000); } catch (e) { note("level.test", e.message); await sleep(3000); continue; }
    note("level.test", JSON.stringify(r).slice(0, 300));
    for (let i = 0; i < 120; i++) {
      await sleep(1000);
      let s = null; try { s = await state(); } catch { /* */ }
      if (s && s.worms?.length === TEAMS * WORMS && s.turn?.phase === "play") { await g.call("level.test.roundTime", { hold: true }); return s; }
    }
    note("no Test match; retry", attempt);
    try { await g.call("level.test.quit", {}); } catch { /* */ }
    await sleep(8000);
  }
  throw new Error("no Test match");
}
const INV_FIELDS = ["Bazooka", "Grenade", "ClusterGrenade", "Airstrike", "Dynamite", "HolyHandGrenade", "BananaBomb", "Landmine", "Shotgun", "BaseballBat", "Prod", "FirePunch",
  "HomingMissile", "Flood", "Sheep", "GasCanister", "OldWoman", "ConcreteDonkey", "SuperSheep", "Starburst", "WeaponFactoryWeapon", "AlienAbduction", "Fatkins", "Scouser",
  "NoMoreNails", "PoisonArrow", "SentryGun", "SniperRifle", "SuperAirstrike", "Girder", "NinjaRope", "Parachute", "Jetpack", "SkipGo", "Surrender", "ChangeWorm", "Redbull",
  "BubbleTrouble", "Binoculars"];
async function giveAll() {
  // one sim tick; pcall per field, so a bad name never leaves a container open (that kills the match script's next turn)
  const r = await tickLua(`for _, t in {${Array.from({ length: TEAMS }, (_, i) => i).join(",")}} do for _, n in {"Inventory.Alliance0" .. t, "Inventory.Team0" .. t} do local lock, inv = EditContainer(n); local ok = pcall(function() ${INV_FIELDS.map((f) => `inv.${f} = 9`).join("; ")} end); CloseContainer(lock) end end return "ok"`);
  return { all: r.ok ? "ok" : r.text };
}

async function waitPlay(afterIndex, maxSec = 90) {
  for (let i = 0; i < maxSec * 2; i++) {
    let s = null; try { s = await state(); } catch { /* */ }
    if (s?.turn?.phase === "play" && s.turn.index > afterIndex && s.turn.worm !== undefined) return s;
    await sleep(500);
  }
  return null;
}
async function endTurnIfPlaying(index) {
  const s = await state();
  if (s.turn?.index === index && s.turn?.phase === "play") { await g.call("level.test.endTurn", {}); return true; }
  return false;
}
const wormOf = (s, slot) => s.worms.find((w) => w.slot === slot);
const fwd = (w, d) => [w.x + d * Math.sin(w.yaw), w.z + d * Math.cos(w.yaw)];
const enemyOf = (s, active) => s.worms.find((w) => w.alive && w.team !== active.team);

// ---------------------------------------------------------------- the cases
// Each case: {id, weapon?, setup(s, active), inputs: [...automation lines], waitMs, expect}.
const P = (n, ms) => `va.press Input.${n} ${ms}`;
const W = (ms) => `wait ${ms}`;
const nearEnemy = (d) => async (s, a) => {
  const at = await arena(s, a.yaw, Math.max(d, 40));
  if (at) { await g.call("level.test.placeWorm", { worm: a.slot, pos: [at.x, at.y + 1, at.z] }); await sleep(500); }
  const e = enemyOf(s, a);
  const c = at || a;
  const [x, z] = [c.x + d * Math.sin(a.yaw), c.z + d * Math.cos(a.yaw)];
  const r = await place(e.slot, x, z, false, c.y + 35);
  return { target: e.slot, dist: d, arena: at, at: [x, z], ...r };
};
const alone = (reach) => async (s, a) => {
  const at = await arena(s, a.yaw, reach);
  if (at) { await g.call("level.test.placeWorm", { worm: a.slot, pos: [at.x, at.y + 1, at.z] }); await sleep(500); }
  return { arena: at, ok: !!at };
};
async function crateAhead(s, a, type, contents) {
  // the crate: at the level knot of a worm slot no worm uses, then the active worm stood 16 units from it, facing it
  const knot = `WORM${TEAMS * WORMS + (Number(s.turn.index) % 2)}`;
  const before = new Set((await entities()).filter?.((e) => e.kind === "Crate").map((e) => e.handle) || []);
  const r = await tickLua(`SendMessage("GameLogic.ResetCrateParameters") SetData("Crate.Type", "${type}") SetData("Crate.Contents", "${contents}") SetData("Crate.NumContents", 1) SetData("Crate.Spawn", "${knot}") SetData("Crate.GroundSnap", 1) SetData("Crate.Parachute", 0) SetData("Crate.RandomSpawnPos", 0) SetData("Crate.Hitpoints", 25) SetData("Crate.Scale", 1.0) SendMessage("GameLogic.CreateCrate") return "crate"`);
  await sleep(2500);
  const es = await entities();
  const crates = (Array.isArray(es) ? es : []).filter((e) => e.kind === "Crate" && e.pos);
  const c = crates.find((x) => !before.has(x.handle)) || crates[crates.length - 1];
  if (!c) return { ok: false, why: "no crate entity", lua: r, entities: kindsOf(es) };
  const [cx, cy, cz] = Array.isArray(c.pos) ? c.pos : [c.pos.x, c.pos.y, c.pos.z];
  const pl = await place(a.slot, cx - 16 * Math.sin(a.yaw), cz - 16 * Math.cos(a.yaw), false, cy + 40);
  return { ok: pl.ok, crate: c, knot, lua: r, placed: pl };
}
const WALK = [P("MoveForward", 1500), P("MoveBackward", 2500), P("MoveLeft", 1500), P("MoveRight", 2500)];
const CASES = [
  { id: "surrender", weapon: 39, inputs: [P("Fire", 150)], waitMs: 9000 },   // first: 3 teams are up, so the match goes on
  { id: "skipgo", weapon: 38, inputs: [P("Fire", 150)], waitMs: 4000, expectEnds: true },
  { id: "shotgun", weapon: 9, setup: nearEnemy(40), inputs: [P("Fire", 120), W(4000), P("Fire", 120)], waitMs: 6000 },
  { id: "poisonarrow", weapon: 26, setup: nearEnemy(90), inputs: [P("Fire", 500)], waitMs: 6000 },
  { id: "gascanister", weapon: 16, setup: nearEnemy(90), inputs: [P("Fire", 450)], waitMs: 9000 },
  { id: "baseballbat", weapon: 10, setup: nearEnemy(12), inputs: [P("Fire", 200)], waitMs: 5000 },
  { id: "firepunch", weapon: 12, setup: nearEnemy(9), inputs: [P("Fire", 200)], waitMs: 5000 },
  { id: "prod", weapon: 11, setup: nearEnemy(9), inputs: [P("Fire", 200)], waitMs: 5000 },
  { id: "nomorenails", weapon: 25, setup: nearEnemy(9), inputs: [P("Fire", 200)], waitMs: 6000 },
  { id: "dynamite", weapon: 5, setup: nearEnemy(25), inputs: [P("Fire", 150), W(600), P("MoveBackward", 3500)], waitMs: 9000 },
  { id: "landmine", weapon: 8, setup: alone(40), inputs: [P("Fire", 150), W(600), P("MoveBackward", 2500)], waitMs: 8000 },
  { id: "sentrygun", weapon: 27, setup: nearEnemy(110), inputs: [P("Fire", 150)], waitMs: 8000 },
  { id: "starburst", weapon: 20, setup: alone(60), inputs: [P("Fire", 150), W(5200), P("Fire", 150)], waitMs: 6000 },
  { id: "factoryweapon", weapon: 21, setup: nearEnemy(120), inputs: [P("Fire", 450)], waitMs: 8000 },
  { id: "redbull", weapon: 41, setup: alone(60), inputs: [P("Fire", 150), W(4000), P("Jump", 100), W(300), P("Jump", 100), W(300), P("Jump", 100), W(300), P("Jump", 100)], waitMs: 4000 },
  { id: "bubbletrouble", weapon: 42, inputs: [P("Fire", 150)], waitMs: 6000 },
  { id: "flood", weapon: 14, inputs: [P("Fire", 150)], waitMs: 12000 },
  { id: "changeworm", weapon: 40, inputs: [P("Fire", 150), W(1500), `${TAP} Input.WormSelectCyclePressed`, W(1200), P("MoveForward", 400)], waitMs: 3000 },
  { id: "crate-doubledamage", crate: ["utility", "kUtilityDoubleDamage"], inputs: WALK, untilCollected: true, waitMs: 3000 },
  { id: "crate-cratespy", crate: ["utility", "kUtilityCrateSpy"], inputs: WALK, untilCollected: true, waitMs: 3000 },
  { id: "crate-crateshower", crate: ["utility", "kUtilityCrateShower"], inputs: WALK, untilCollected: true, waitMs: 8000 },
  { id: "crate-armour", crate: ["utility", "kUtilityArmour"], inputs: WALK, untilCollected: true, waitMs: 3000 },
  { id: "crate-lowgravity", crate: ["mystery", "kMysteryLowGravity"], inputs: WALK, untilCollected: true, waitMs: 4000 },
];
for (const m of ["QuickWalk", "DoubleTurnTime", "Health", "SuperHealth", "SpecialWeapon", "Disarm", "Teleport", "Damage", "GoodPoison", "BadPoison", "MineLayer", "MineTriplet", "BarrelTriplet", "Flood"])
  CASES.push({ id: `mystery-${m.toLowerCase()}`, crate: ["mystery", `kMystery${m}`], inputs: WALK, untilCollected: true, waitMs: 5000, optional: true });

async function runCase(c, s0) {
  const active = wormOf(s0, s0.turn.worm);
  const rec = { id: c.id, lease: L, turn: s0.turn.index, team: s0.turn.team, worm: s0.turn.worm, at: new Date().toISOString() };
  const c0 = c.crate ? await counts() : null;   // a crate can be collected while the worm is put next to it
  if (c.setup) rec.setup = await c.setup(s0, active);
  if (c.crate) rec.setup = await crateAhead(s0, active, c.crate[0], c.crate[1]);
  const s1 = c.crate ? s0 : await state();
  const c1 = await counts();
  const e1 = kindsOf(await entities());
  if (c.weapon) {
    const r = await g.tool("test_select_weapon", { weapon: c.weapon });
    rec.select = r;
    for (let i = 0; i < 20; i++) { await sleep(150); const s = await state(); if (wormOf(s, s.turn.worm)?.weapon === c.weapon) { rec.selectedAfterMs = (i + 1) * 150; break; } }
  }
  const sel = await state();
  rec.weaponHeld = wormOf(sel, sel.turn.worm)?.weapon;
  const t0 = Date.now();
  const logAt = fs.statSync(G.melangeLog(cfg, INST)).size;
  rec.inputs = c.inputs;
  const timeline = [];
  let finished = false;
  const run = (async () => {
    for (const l of c.inputs) {
      const m = /^wait (\d+)$/.exec(l);
      const holdMs = m ? +m[1] : (+(/ (\d+)$/.exec(l)?.[1] || 0) + 250);
      if (!m) await g.seq([l], 20);
      const from = (await state()).tick, until = Date.now() + 25000 + holdMs;
      while (Date.now() < until && (await state()).tick - from < holdMs / 20) await sleep(60);   // sim time: a frame hang does not eat it
      if (c.untilCollected && rec.setup?.crate) { const es = await entities(); if (Array.isArray(es) && !es.some((e) => e.kind === "Crate" && e.handle === rec.setup.crate.handle)) { rec.collectedAfter = l; break; } }
    }
    await sleep(c.waitMs);
    finished = true;
  })();
  const poll = (async () => { while (!finished) { try { const s = await state(); const w = wormOf(s, s.turn.worm); timeline.push({ ms: Date.now() - t0, phase: s.turn.phase, index: s.turn.index, worm: s.turn.worm, tick: s.tick, y: w ? Math.round(w.y) : null, x: w ? Math.round(w.x) : null, z: w ? Math.round(w.z) : null, left: s.match?.turnMsLeft }); } catch { /* */ } await sleep(250); } })();
  await sleep(Math.max(0, c.waitMs - 4000));
  await sleep(1200);
  rec.shot = await grabShot(c.id);
  await run;
  await poll;
  const s2 = await state();
  rec.shot2 = await grabShot(`${c.id}-b`);
  const c2 = await counts();
  const e2 = kindsOf(await entities());
  rec.messages = diffCounts(c0 || c1, c2);
  rec.entitiesBefore = e1; rec.entitiesAfter = e2;
  rec.timeline = timeline;
  if (!Array.isArray(s2.worms)) s2.worms = [];
  rec.worms = s2.worms.map((w) => { const b = wormOf(s1, w.slot) || {}; return { slot: w.slot, team: w.team, hp: [b.hp, w.hp], alive: [b.alive, w.alive], moved: Math.round(Math.hypot(w.x - b.x, w.y - b.y, w.z - b.z)), dy: Math.round(w.y - b.y), weapon: w.weapon }; });
  rec.match = [s1.match, s2.match];
  rec.turnAfter = s2.turn;
  rec.data = (await tickLua(`local o = "" for _, n in {"DoubleDamage", "Worm.VelocityScale", "Low.Gravity.Multiplier", "Gravity", "CurrentTeamIndex"} do local ok, v = pcall(GetData, n) o = o .. n .. "=" .. tostring(ok and v) .. " " end return o`)).text;
  rec.testinput = G.readFrom(G.melangeLog(cfg, INST), logAt).text.split("\n").filter((l) => /\[testinput\]/.test(l)).map(G.logMsg);
  return rec;
}

async function offline() {
  await takeLease();
  const checks = [];
  const recs = [];
  try {
    let s = await startTest();
    note("match", s.turn, s.worms.length);
    const give = await giveAll();
    note("give", Object.values(give).filter((v) => v !== "ok").length ? give : "all ok");
    // inventory read back for the active worm
    const ts = await g.tool("test_state", {});
    fs.writeFileSync(`${OUT}/state-start.json`, JSON.stringify(ts, null, 1));
    let index = s.turn.index - 1, prev = null;
    for (const c of CASES) {
      if (ONLY && !ONLY.includes(c.id)) continue;
      s = await waitPlay(index, 120);
      if (!s) { note("no next turn"); checks.push({ name: `${c.id}`, pass: false, detail: "no turn in play" }); break; }
      index = s.turn.index;
      if (prev) { const d = s.worms.map((w) => [w.slot, prev.hp0[w.slot], w.hp]).filter((x) => x[1] !== x[2]); note("  applied by the next turn", prev.id, d); fs.appendFileSync(`${OUT}/cases.jsonl`, JSON.stringify({ after: prev.id, hp: d, alive: s.worms.filter((w) => w.alive).map((w) => w.slot) }) + "\n"); }
      prev = { id: c.id, hp0: Object.fromEntries(s.worms.map((w) => [w.slot, w.hp])) };
      note("case", c.id, "turn", index, "worm", s.turn.worm);
      let rec;
      try { rec = await runCase(c, s); } catch (e) { rec = { id: c.id, error: e.message }; }
      recs.push(rec);
      fs.appendFileSync(`${OUT}/cases.jsonl`, JSON.stringify(rec) + "\n");
      note("  ->", c.id, "held", rec.weaponHeld, "msgs", JSON.stringify(rec.messages || {}).slice(0, 600));
      note("  worms", JSON.stringify((rec.worms || []).filter((w) => w.hp[0] !== w.hp[1] || w.moved > 2 || w.alive[0] !== w.alive[1])));
      checks.push({ name: c.id, pass: !rec.error, detail: rec.error || `held ${rec.weaponHeld}; ${Object.keys(rec.messages || {}).slice(0, 12).join(" ")}` });
      if (c.last) break;
      try { await endTurnIfPlaying(index); } catch (e) { note("endTurn", e.message); }
    }
  } catch (e) {
    note("FAILED", e.stack || e.message);
    checks.push({ name: "run", pass: false, detail: e.message });
  } finally {
    await endLease(checks);
  }
  fs.writeFileSync(`${OUT}/summary.json`, JSON.stringify({ lease: L, seed: SEED, map: MAP, cases: recs.map((r) => ({ id: r.id, error: r.error, held: r.weaponHeld })) }, null, 1));
}

// ---------------------------------------------------------------- LocalNet: five items by the turn owner's posts
// Each human turn: the owning machine picks the item with test_select_weapon (online: Weapon.DelayedPanelChanged through
// the replicated int sender, owner only) and uses it with va.press / va.post (the button poster, replicated as a key is).
// The spectator only watches. The game style comes from a rules document on the host (the items' ammo), frozen in the lobby.
const NET_ITEMS = [
  { id: "skipgo", weapon: 38, inputs: [P("Fire", 150)] },
  { id: "shotgun", weapon: 9, inputs: [P("AimDown", 300), W(300), P("Fire", 120), W(4000), P("Fire", 120)] },
  { id: "redbull", weapon: 41, inputs: [P("Fire", 150), W(4000), P("Jump", 200), W(600), P("Jump", 200)] },
  { id: "changeworm", weapon: 40, inputs: [P("Fire", 150), W(1500), `${TAP} Input.WormSelectCyclePressed`, W(1000), `${TAP} Input.WormSelectAcceptPressed`] },
  { id: "dynamite", weapon: 5, inputs: [P("Fire", 150), W(300), P("MoveBackward", 2500)] },
  { id: "bubbletrouble", weapon: 42, inputs: [P("Fire", 150)] },
];
// The Steam save can have Foldspace's Caldera as its level; without the plugin the lobby never starts.
const FOLD = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
async function net() {
  const T = await import("../lib/turns.mjs");
  const NBUILD = A.build || BUILD;
  const items = A.only ? NET_ITEMS.filter((x) => String(A.only).split(",").includes(x.id)) : NET_ITEMS;
  const doc = { format: "melange-rules-1", name: "re-arsenal net", mode: "vanilla/FETXT.Scheme.QuickGame",
    scheme: { TurnTime: 45000, RoundTime: 1800000, RandomCrateChancePerTurn: 0, MineFactoryOn: false, WormHealth: 400 },
    weapons: { Shotgun: { ammo: 9 }, SkipGo: { ammo: -1 }, Redbull: { ammo: 9 }, SelectWorm: { ammo: 9 }, Dynamite: { ammo: 9 }, BubbleTrouble: { ammo: 9 }, Bazooka: { ammo: -1 } } };
  let LO = null;
  for (let k = 0; !L && k < 20; k++) {
    const r = pt(["lease", "--pair", "--guards", "on,matchStarted,allowKills", "--max-minutes", "45", "--agent", "re-arsenal",
      "--purpose", "re-arsenal: LocalNet items by the owner's posts", "--wait", "3600"], 3720, 3700);
    if (r.ok && r.lease) { L = r.lease.id; LO = r.lease; } else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 160)); await sleep(500); }
  }
  if (!L) throw new Error("no pair lease");
  await sleep(3000);
  const st = pt(["status"], 60);
  if (!(st.leases || []).some((l) => l.id === L && l.agent === "re-arsenal")) throw new Error(`pair lease ${L} lost to a race`);
  const [H, J] = LO.pair || LO.insts;
  note("pair lease", L, H, J);
  const checks = [];
  const res = { lease: L, host: H, join: J, items: [] };
  try {
    const dep = pt(["deploy", "--lease", L, "--build", NBUILD, "--profile", "net", "--mods", `va-probe=${PROBE},foldspace=${FOLD}`, "--only", "va-probe,foldspace", "--exempt", "va-probe",
      "--ini", "Testing.Enabled=1", "--ini", "Wormsign.Record=0", "--ini", "Rules.Dir=Melange/rules-re-arsenal"]);
    if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
    const lh = pt(["launch", "--lease", L, "--inst", H]), lj = pt(["launch", "--lease", L, "--inst", J]);
    if (!lh.ok || !lj.ok) throw new Error(`launch: ${JSON.stringify([lh, lj]).slice(0, 300)}`);
    const gh = gameOf(L, H), gj = gameOf(L, J);
    pt(["flow", "boot", "--lease", L, "--inst", H], 150);
    const rs = await gh.seq([`rules.set ${JSON.stringify(doc)}`, "rules.local on", "rules.draft"], 30);
    res.rules = (rs.lines || []).filter((l) => /\[rules\]/.test(l)).map(G.logMsg).slice(-6);
    note("rules", res.rules);
    const fl = pt(["flow", "localnet", "--lease", L, "--host", H, "--join", J, "--launched", "--run-id", `re-arsenal-net`]);
    note("flow localnet", { ok: fl.ok, failed: fl.failed, ms: fl.ms });
    if (!fl.ok) throw new Error(`flow localnet: ${JSON.stringify(fl.failed || fl.error).slice(0, 300)}`);
    const drvs = [T.realDrv(cfg, H, gh.info), T.realDrv(cfg, J, gj.info)];
    let after = 0, n = 0;
    const end = Date.now() + 20 * 60000;
    while (n < items.length && Date.now() < end) {
      const w = await T.waitTurn(drvs, { after, sec: 120 });
      if (!w.ok) { note("turn wait", w.why); break; }
      after = w.turn;
      const g = w.local === H ? gh : gj;
      await sleep(1500);
      const it = items[n];
      const c1 = await (async () => { try { const r = await g.call("bus.names", {}, 20000); const m = {}; for (const x of r || []) m[x.name] = (x.posts || 0) + (x.deliveries || 0); return m; } catch { return {}; } })();
      const s1 = await g.lua(STATE_LUA);
      const sel = await g.call("mcp.call", { name: "test_select_weapon", arguments: { weapon: it.weapon } }, 20000);
      let held = null;
      for (let i = 0; i < 20 && held !== it.weapon; i++) { await sleep(200); const s = await g.lua(STATE_LUA); held = s.worms.find((x) => x.slot === s.turn.worm)?.weapon ?? null; }
      const sq = { lines: [] };
      for (const l of it.inputs) {
        const m = /^wait (\d+)$/.exec(l);
        const ms = m ? +m[1] : (+(/ (\d+)$/.exec(l)?.[1] || 0) + 250);
        if (!m) sq.lines.push(...((await g.seq([l], 20)).lines || []));
        const from = (await g.lua(STATE_LUA)).tick, until = Date.now() + 25000 + ms;
        while (Date.now() < until && (await g.lua(STATE_LUA)).tick - from < ms / 20) await sleep(60);
      }
      await sleep(4000);
      const s2 = await g.lua(STATE_LUA);
      const c2 = await (async () => { try { const r = await g.call("bus.names", {}, 20000); const m = {}; for (const x of r || []) m[x.name] = (x.posts || 0) + (x.deliveries || 0); return m; } catch { return {}; } })();
      const shot = pt(["grab", "--lease", L, "--inst", w.local, "--label", `re-arsenal-net-${it.id}`]);
      const specInst = w.local === H ? J : H;
      const shotSpec = pt(["grab", "--lease", L, "--inst", specInst, "--label", `re-arsenal-net-${it.id}-spec`]);
      const rec = { id: it.id, turn: w.turn, owner: w.local, team: w.team, select: sel?.content?.[0]?.text?.slice(0, 200), held,
        testinput: (sq.lines || []).filter((l) => /\[testinput\]/.test(l)).map(G.logMsg), messages: diffCounts(c1, c2),
        worms: s2.worms.map((x) => { const b = s1.worms.find((y) => y.slot === x.slot) || {}; return { slot: x.slot, hp: [b.hp, x.hp], moved: Math.round(Math.hypot(x.x - b.x, x.y - b.y, x.z - b.z)) }; }).filter((x) => x.hp[0] !== x.hp[1] || x.moved > 2),
        turnBefore: s1.turn, turnAfter: s2.turn, shots: [shot.file, shotSpec.file] };
      res.items.push(rec);
      fs.appendFileSync(`${OUT}/net-cases.jsonl`, JSON.stringify(rec) + "\n");
      note("net", it.id, "owner", w.local, "held", held, JSON.stringify(rec.messages).slice(0, 400));
      checks.push({ name: `net-${it.id}`, pass: held === it.weapon, detail: `turn ${w.turn} owner ${w.local} held ${held}` });
      n++;
      for (const d of drvs) await T.settle(d, { turn: w.turn, sec: 60 });
    }
    for (const g of [gh, gj]) await G.runSequence(cfg, g.inst, g.info, ["wormsign.peers"], { waitSec: 20 });
    const ds = pt(["desync", "--lease", L, "--turns", "3", "--exempt", "va-probe"]);
    res.desync = ds;
    note("desync", { verdict: ds.verdict, pass: ds.pass, why: ds.why || ds.failures });
    checks.push({ name: "desync", pass: !!ds.pass, detail: ds.verdict || ds.why || JSON.stringify(ds).slice(0, 200) });
    for (const g of [gh, gj]) res[`log${g.inst}`] = G.readFrom(G.melangeLog(cfg, g.inst), 0).text.split("\n").filter((l) => /\[testinput\]|DESYNC|time-sync|abort|test_select_weapon|\[rules\] (frozen|NOT)/.test(l)).slice(-200);
  } catch (e) {
    note("FAILED", e.stack || e.message);
    checks.push({ name: "run", pass: false, detail: e.message });
  } finally {
    fs.writeFileSync(`${OUT}/net-result.json`, JSON.stringify(res, null, 1));
    const col = pt(["collect", "--lease", L, "--scenario", "re-arsenal-net", "--worktree", WT], 200);
    note("collect", col.ok);
    const r = pt(["release", "--id", L], 200);
    note("release", L, r.ok);
    const v = pt(["verdict", "--lease", L, "--scenario", "re-arsenal-net", ...checks.flatMap((c) => ["--check", `${c.name}=${c.pass ? "pass" : "fail"}:${String(c.detail).replace(/[\r\n]+/g, " ").slice(0, 300)}`]), "--finish"], 200);
    note("verdict", L, v.ok, v.verdict?.pass ?? v.pass);
  }
}

if (MODE === "offline") await offline();
else if (MODE === "net") await net();
else { console.error("usage: re-arsenal.mjs offline|net [--inst W] [--only a,b]"); process.exit(1); }
console.log(JSON.stringify({ ok: true, out: OUT, lease: L }));
