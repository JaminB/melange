// w32-actors.mjs: in-game checks of the grown scene actor table (task w32-actors; docs/w32-re.md "Scene actor table").
// Each phase takes one solo lease (W by default), deploys a build with va-probe, va-spawns and va-kit and
// `[Teams] W32ActorLog=1` (every actor alloc and free logged as `[w32] actors log <seq>: +id/type -id ...`), and drives an
// Erg Test Quick Game (level.test, human teams) on DinerMight. The table state comes from `teams.w32` (actors {cap,
// free, lowWater, ...}).
//
//   node w32-actors.mjs a --worms32 1|0 --tag a1|a0
//        4/4/4/4 without slots: the logged id stream against a model of the allocator (vanilla stack, or the 125-id fill),
//        load: 4 single mines, 6 random crates, 2 worms under 4 mines each (the turn ended), groups of mines and crates
//        until 135 allocations, a cluster grenade, 4 more crates. The first 120 ids
//        after the match start go to <out>/<tag>.json; `node w32-actors.mjs compare a1 a0` compares two runs.
//   node w32-actors.mjs b   8/8/8/8 slots 32: free at start >= 35, mines in groups of 4 (until 16 or free <= 18), a cluster
//                           grenade, a scripted air strike on a spawn knot: no assert, no crash, no hang, low-water >= 8
//   node w32-actors.mjs c   4/4/4/4 (16 worms) control with the same load
// With a build that has the budgets set (status `budgets`, task w32-budgets), b and c also check: no PersistStatsStorage
// or ParticleEmitterGraphicEntity assert, no task-table double hand-out or walk guard, no pool exhausted, the stats
// rows reset to 32 (b) / 16 (c), and record every low-water mark (REC.lowWater).
//
// Flags: --build <dist> (default this worktree's dist-va-w32, the integration build; w32-actors ran dist-va-w32act), --inst W, --worms32 0|1, --tag <name>, --out <dir>,
// --minutes N. pt is the integration worktree's (melange-wt-020).
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";

const PT = "C:/Users/Jamin/Desktop/melange-wt-020/tools/playtest/pt.mjs";
const NODE = process.execPath;
const HERE = path.dirname(fileURLToPath(import.meta.url));
const WT = path.resolve(HERE, "../../..").replace(/\\/g, "/");
const argv = process.argv.slice(2);
const A = { _: [] };
for (let i = 0; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const PHASE = String(A._[0] || "a").toLowerCase();
const TAG = String(A.tag || PHASE);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-actors`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${TAG}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};

// ---------------------------------------------------------------------------------------------- the allocator model
// 0x60c020 pops stack[count--], 0x60c0a0 pushes stack[++count] = id. Vanilla: stack[i] = i, count 99. Grown (125 ids):
// stack[0..24] = 100..124, stack[25..124] = 0..99, count 124.
function modelCheck(events, grown) {
  const stack = new Array(128).fill(0);
  let count;
  if (grown) { for (let i = 0; i < 25; i++) stack[i] = 100 + i; for (let i = 0; i < 100; i++) stack[25 + i] = i; count = 124; }
  else { for (let i = 0; i < 100; i++) stack[i] = i; count = 99; }
  const cap = grown ? 125 : 100;
  const live = new Set();
  let allocs = 0, frees = 0, mismatches = 0, firstMismatch = null, maxLive = 0, dupLive = 0, outOfRange = 0, overflow = 0, freeUnknown = 0;
  let allocsAt100 = 0, mismatchAt100 = 0;
  for (const e of events) {
    if (e.op === "+") {
      const want = count >= 0 ? stack[count] : null;
      if (count < 0) overflow++;
      count--;
      allocs++;
      if (live.size < 100) allocsAt100++;
      if (want !== e.id) { mismatches++; if (live.size < 100) mismatchAt100++; if (!firstMismatch) firstMismatch = { seq: e.seq, want, got: e.id, live: live.size }; }
      if (live.has(e.id)) dupLive++;
      if (e.id < 0 || e.id >= cap) outOfRange++;
      live.add(e.id);
      maxLive = Math.max(maxLive, live.size);
    } else {
      count++;
      if (count >= 0 && count < 128) stack[count] = e.id;
      if (!live.delete(e.id)) freeUnknown++;
      frees++;
    }
  }
  return { allocs, frees, mismatches, mismatchWhileAtMost100Live: mismatchAt100, allocsWhileAtMost100Live: allocsAt100, firstMismatch, maxLive, dupLive, outOfRange, overflow, freeUnknown, liveAtEnd: live.size, freeAtEnd: count + 1 };
}
function parseLog(lines) {
  const ev = [];
  let gaps = 0, next = null;
  for (const l of lines) {
    const m = /\[w32\] actors log (\d+):(.*)$/.exec(l);
    if (!m) continue;
    let seq = Number(m[1]);
    if (next !== null && seq !== next) gaps++;
    for (const t of m[2].trim().split(/\s+/)) {
      const a = /^([+-])(-?\d+)(?:\/(\d+))?$/.exec(t);
      if (!a) continue;
      ev.push({ seq, op: a[1], id: Number(a[2]), type: a[3] !== undefined ? Number(a[3]) : undefined });
      seq++;
    }
    next = seq;
  }
  return { ev, gaps };
}

if (PHASE === "compare") {
  const [x, y] = A._.slice(1);
  const X = JSON.parse(fs.readFileSync(`${OUT}/${x}.json`, "utf8")), Y = JSON.parse(fs.readFileSync(`${OUT}/${y}.json`, "utf8"));
  const res = {};
  for (const k of ["bootAllocIds", "first120"]) {
    const a = X[k] || [], b = Y[k] || [];
    const n = Math.min(a.length, b.length);
    let d = -1;
    for (let i = 0; i < n; i++) if (a[i] !== b[i]) { d = i; break; }
    res[k] = { [x]: a.length, [y]: b.length, identical: d < 0 && a.length === b.length, firstDiff: d < 0 ? null : { at: d, [x]: a[d], [y]: b[d] } };
  }
  const ea = X.matchEvents || [], eb = Y.matchEvents || [];
  let d = -1;
  for (let i = 0; i < Math.min(ea.length, eb.length); i++) if (ea[i] !== eb[i]) { d = i; break; }
  res.matchEvents = { [x]: ea.length, [y]: eb.length, commonPrefix: d < 0 ? Math.min(ea.length, eb.length) : d, firstDiff: d < 0 ? null : { at: d, [x]: ea.slice(d, d + 6), [y]: eb.slice(d, d + 6) } };
  console.log(JSON.stringify(res, null, 1));
  fs.writeFileSync(`${OUT}/compare-${x}-${y}.json`, JSON.stringify(res, null, 1));
  process.exit(res.first120.identical ? 0 : 1);
}

const cfg = loadConfig();
const INST = String(A.inst || "W");
const DESKTOP = "C:/Users/Jamin/Desktop";
const BUILD = String(A.build || `${WT}/dist-va-w32`);
const MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
};
const REC = { phase: PHASE, tag: TAG, inst: INST, build: BUILD, worms32: A.worms32 ?? "1", checks: {} };
const check = (name, pass, detail) => {
  REC.checks[name] = { pass: !!pass, detail };
  note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${typeof detail === "string" ? detail : JSON.stringify(detail)}`.slice(0, 900));
};

function pt(args, timeoutSec = 300) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}

let L = null, g = null;
function gameOf(lease, inst) {
  const info = G.readInfo(cfg, lease, inst);
  const x = { inst, info, conn: null };
  x.connect = async () => { const u = G.oasisUrl(cfg, inst, info)?.url; if (!u) throw new Error("no Oasis URL"); x.conn = await O.open(u); return x; };
  x.call = async (m, p = {}, t = 20000) => {
    for (let i = 0; i < 3; i++) {
      try { if (!x.conn) await x.connect(); return await x.conn.call(m, p, t); }
      catch (e) { if (e instanceof O.RpcError && e.code !== -1) throw e; try { x.conn?.close?.(); } catch { /* */ } x.conn = null; await sleep(1500); }
    }
    throw new Error(`${m} failed 3 times`);
  };
  const ev = async (target, code, mod) => {
    const r = await x.call("lua.eval", { target, code, ...(mod ? { mod } : {}) });
    if (!r.ok) throw new Error(r.text);
    try { return JSON.parse(r.text); } catch { return r.text; }
  };
  x.lua = (code) => ev("client", code);
  x.mark = () => G.takeMark(cfg, inst, info);
  x.melange = (since, grep, limit = 600) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines.map((l) => G.logMsg(l));
  x.w32 = async () => {
    for (let i = 0; i < 3; i++) {
      try {
        const r = await G.runSequence(cfg, inst, info, ["teams.w32"], { waitSec: 30 });
        const l = (r.lines || []).map((s) => G.logMsg(s)).reverse().find((s) => s.includes("[w32] status "));
        if (l) return JSON.parse(l.slice(l.indexOf("[w32] status ") + 13));
      } catch (e) { note("teams.w32", e.message); }
      await sleep(1500);
    }
    return null;
  };
  return x;
}

async function takeLease(purpose) {
  const sf = fs.statfsSync("C:/");
  const free = Math.round((sf.bavail * sf.bsize) / 1e9);
  if (free < 15) throw new Error(`C: has ${free} GB free (< 15): stopped before a lease`);
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", INST, "--guards", A.guards || "on,matchStarted,allowKills", "--max-minutes", String(A.minutes || 30), "--agent", "w32-actors", "--purpose", purpose, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L, purpose);
  REC.lease = L;
  const mods = Object.entries(MODS).map(([k, v]) => `${k}=${v}`).join(",");
  const dargs = ["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", Object.keys(MODS).join(","), "--exempt", "va-probe,va-spawns",
    "--ini", `Rules.Dir=Melange/rules-w32-actors-${TAG}`, "--ini", "Erg.ProjectsDir=Melange/erg-w32-actors", "--ini", "Testing.Enabled=1", "--ini", "Teams.W32ActorLog=1"];
  if (A.worms32 !== undefined) dargs.push("--ini", `Teams.Worms32=${A.worms32}`);
  const dep = pt(dargs);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  const la = pt(["launch", "--lease", L, "--inst", INST]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 400)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST], 200);
  if (!bo.ok) note("boot flow said", JSON.stringify(bo).slice(0, 300));
  g = gameOf(L, INST);
  await g.connect();
}

async function endLease() {
  if (!L) return;
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", `w32-actors-${TAG}`, "--worktree", WT], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", L], 240);
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", r.save?.changed);
  REC.release = { ok: r.ok, save: r.save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(REC.checks).flatMap(([k, v]) => ["--check", `${k.replace(/[=]/g, "-")}=${v.pass ? "pass" : "fail"}:${String(typeof v.detail === "string" ? v.detail : JSON.stringify(v.detail)).slice(0, 200).replace(/[\r\n]/g, " ")}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-actors-${TAG}`, ...checks, "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  REC.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, L)}/verdict.json` };
  L = null;
}

async function probe() { try { return (await g.call("level.test.probe", {}))?.probe || null; } catch (e) { note("probe", e.message); return null; } }
async function startTest(counts, extra = {}) {
  const body = { base: A.map || "Multi.DinerMight", teams: counts.map((n) => ({ human: true, worms: n })), spawns: A.spawns || "safe", ...extra };
  const r = await g.call("level.test", body, 30000);
  note("level.test", JSON.stringify(r).slice(0, 400));
  REC.levelTest = r;
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = await probe(); if (p?.playing) return { r, p }; }
  return { r, p: null };
}
async function tickLua(code) {
  const r = await g.call("level.test.lua", { code });
  const s0 = r.seq;
  for (let i = 0; i < 30; i++) {
    await sleep(500);
    const q = await g.call("level.test.lua", {});
    if (q.seq > s0 && !q.pending) return [...(q.runs || [])].reverse().find((x) => x.code === code.slice(0, 200)) || q.runs?.at(-1) || null;
  }
  return null;
}
async function waitPlay(maxSec = 60) {
  for (let i = 0; i < maxSec; i++) {
    let t = null;
    try { t = await g.lua("local t=wum.game.turn() return wum.json.encode({team=t.team,worm=t.worm,phase=t.phase})"); } catch { /* */ }
    if (t && t.phase === "play") return t;
    await sleep(1000);
  }
  return null;
}
async function worms() {
  try { return await g.lua("local o={} for _,w in ipairs(wum.game.worms() or {}) do o[#o+1]={s=w.slot,t=w.team,h=w.health,a=w.alive,x=w.pos.x,y=w.pos.y,z=w.pos.z} end return wum.json.encode(o)"); }
  catch (e) { note("worms", e.message); return []; }
}
const assertLines = (mark) => g.melange(mark, "ASSERT|kMaxWorms|m_nFreeActorListIndex|actors EXHAUSTED|actors low|\\[w32\\] pool|\\[w32\\] task table|CRASH|Unhandled|HANG", 400);
const fatal = (lines) => lines.filter((l) => /kMaxWorms|m_nFreeActorListIndex|actors EXHAUSTED|CRASH|Unhandled/.test(l));

async function mines(points, label) {
  try { const r = await g.call("level.test.dropMines", { points }); note(`mines ${label}`, JSON.stringify(r).slice(0, 160)); return r; }
  catch (e) { note(`mines ${label} failed`, e.message); return null; }
}
async function cluster() {
  const t = await waitPlay(60);
  note("cluster: play", t);
  if (!t) return { ok: false, why: "no play phase" };
  let s = null, f = null;
  for (let k = 0; k < 2 && !f?.ok; k++) {
    if (k) { await sleep(3000); if (!(await waitPlay(40))) break; }
    s = await g.call("level.test.selectWeapon", { weapon: "kWeaponClusterGrenade" });
    note("select", JSON.stringify(s).slice(0, 200));
    await sleep(1500);
    // the probe sees slots 0..15 only (before w32/sim): for a worm of slot 16+ it reads no weapon, so the retry forces
    f = pt(["turn", "fire", "--lease", L, "--inst", INST, "--via", "drive", "--aim", "up:500", "--power", "900", "--max-shots", "1", ...(k ? ["--force"] : [])], 120);
    note("fire", JSON.stringify(f).slice(0, 300));
  }
  return { ok: !!f?.ok, select: s, fire: f };
}
async function airstrike() {
  const p0 = await probe();
  for (const knot of ["WORM1", "Target1", "WORM5"]) {   // DinerMight details: WORM0..7, Target1..4
    const r = await tickLua(`SetData("Airstrike.Direction.Radians", 0); SetData("Airstrike.TargetEntity", "${knot}"); SetData("Airstrike.WeaponProperties", "kWeaponAirstrike"); SendMessage("GameLogic.CreateAirstrike"); return "sent"`);
    note(`airstrike on ${knot}`, JSON.stringify(r).slice(0, 200));
    await sleep(12000);
    const p1 = await probe();
    const ex = (p1?.explosionsSeen ?? 0) - (p0?.explosionsSeen ?? 0);
    note(`airstrike ${knot}: explosions seen since`, ex);
    if (ex > 0) return { knot, explosions: ex, run: r };
  }
  return { knot: null, explosions: 0 };
}
const freeOf = (s) => s?.actors?.free;

function logEvents() {
  const lines = g.melange(null, "\\[w32\\] actors log|\\[w32\\] actors at the match load|scene actor table built|actor log on", 20000);
  return lines;
}
function analyse(grown, matchMarkLine) {
  const lines = logEvents();
  const { ev, gaps } = parseLog(lines);
  const loadIdx = lines.findIndex((l) => l === matchMarkLine);
  const m = modelCheck(ev, grown);
  REC.logLines = lines.length;
  REC.logGaps = gaps;
  REC.model = m;
  REC.bootAllocIds = [];
  // the boot (frontend) allocations: those logged before the level.test call (REC.startSeq)
  for (const e of ev) if (e.op === "+" && e.seq < (REC.startSeq ?? 0)) REC.bootAllocIds.push(e.id);
  const after = ev.filter((e) => e.seq >= (REC.startSeq ?? 0));
  REC.first120 = after.filter((e) => e.op === "+").slice(0, 120).map((e) => e.id);
  REC.matchEvents = after.slice(0, 600).map((e) => `${e.op}${e.id}${e.type !== undefined ? "/" + e.type : ""}`);
  REC.idsAbove99 = [...new Set(ev.filter((e) => e.op === "+" && e.id >= 100).map((e) => e.id))].sort((a, b) => a - b);
  note("model", m, "gaps", gaps, "loadLine", loadIdx);
  return m;
}
function seqNow() {
  const lines = logEvents();
  const { ev } = parseLog(lines);
  return ev.length ? ev.at(-1).seq + 1 : 0;
}

// ------------------------------------------------------------------------------------------------------------ phases
async function phaseA() {
  await takeLease(`w32-actors a (${TAG}): 4/4/4/4, the id stream, Worms32=${A.worms32 ?? 1}`);
  const boot = await g.w32();
  REC.statusBoot = boot;
  const grown = boot?.actors?.grown === true;
  check("telemetry hooks in", boot?.actors?.hooks === true && boot?.actors?.log === true, boot?.actors);
  check(`table ${A.worms32 === "0" ? "vanilla (off)" : "grown (125)"}`, A.worms32 === "0" ? (boot?.off === true && boot?.actors?.cap === 100 && !grown) : (grown && boot?.actors?.cap === 125), boot?.actors);
  await sleep(2500);
  REC.startSeq = seqNow();
  const mark = g.mark();
  const { r, p } = await startTest([4, 4, 4, 4]);
  check("level.test 4x4 playing", !!p, { slots: r?.slots, planned: r?.plannedWorms });
  if (!p) return;
  await sleep(4000);
  REC.statusStart = await g.w32();
  note("status start actors", REC.statusStart?.actors);
  const W = (await worms()).filter((w) => w.a);
  REC.worms = W;
  const above = (w, dx = 20, dz = 20) => [w.x + dx, w.y + 120, w.z + dz];
  // The same steps on both builds: 4 single mines, 6 random crates, two worms of two non-active teams under 4 mines
  // each and the turn ended, groups of 4 mines and 2 crates until 135 allocations or 90 live, a cluster grenade, 4 crates.
  const one = [0, 1, 2, 3].map((t) => W.find((w) => w.t === t)).filter(Boolean);
  await mines(one.map((w) => above(w)), "4 single");
  await sleep(9000);
  for (let i = 0; i < 6; i++) { const c = await tickLua(`SendMessage("GameLogic.DropRandomCrate") return "sent"`); note("crate", JSON.stringify(c?.text ?? c).slice(0, 80)); await sleep(2000); }
  await sleep(5000);
  const turn = await g.lua("local t=wum.game.turn() return wum.json.encode({team=t.team})").catch(() => ({}));
  REC.kills = [];
  const before = (await worms()).filter((w) => w.a).length;
  // two worms of two teams other than the active one under 4 mines each (spread round them, as the groups that did
  // hurt in the earlier runs); deaths happen at the turn end, so the turn is ended after
  const ws0 = (await worms()).filter((w) => w.a);
  const victims = [1, 2, 3, 0].filter((t) => t !== turn?.team).slice(0, 2).map((t) => ws0.filter((w) => w.t === t).at(-1)).filter(Boolean);
  for (const v of victims) await mines([[15, 0], [-15, 0], [0, 15], [0, -15]].map(([dx, dz]) => above(v, dx, dz)), `4 round slot ${v.s}`);
  await sleep(12000);
  try { await g.call("level.test.endTurn", {}); } catch (e) { note("endTurn", e.message); }
  await sleep(15000);
  const ws1 = await worms();
  for (const v of victims) { const w = ws1.find((x) => x.s === v.s); note(`victim ${v.s}`, w); if (w && !w.a) REC.kills.push({ slot: v.s, team: v.t, how: "mines" }); }
  note("kills", REC.kills, "alive", ws1.filter((w) => w.a).length, "of", before);
  // more load until 130 allocations after the start (or 90 live): crates and groups of 4 mines, alternating
  const live = (st) => (st?.actors ? st.actors.cap - st.actors.free : 999);
  for (let k = 0; k < 8; k++) {
    const st = await g.w32();
    const since = (st?.actors?.allocs ?? 0) - (REC.statusBoot?.actors?.allocs ?? 0);
    if (since >= 135 || live(st) > 90) { note(`load stop: ~${since} allocs since the start, ${live(st)} live`); break; }
    const ws = (await worms()).filter((w) => w.a);
    await mines([0, 1, 2, 3].map((j) => above(ws[(k * 4 + j * 3) % ws.length], 10 * j - 15, 12)), `group ${k + 1}`);
    await sleep(5000);
    for (let i = 0; i < 2; i++) { await tickLua(`SendMessage("GameLogic.DropRandomCrate") return "sent"`); await sleep(1500); }
    await sleep(3000);
  }
  REC.wormsAfterKills = (await worms()).map((w) => ({ s: w.s, t: w.t, h: w.h, a: w.a }));
  REC.cluster = await cluster();
  await sleep(10000);
  for (let i = 0; i < 4; i++) { await tickLua(`SendMessage("GameLogic.DropRandomCrate") return "sent"`); await sleep(2000); }
  await sleep(4000);
  REC.statusEnd = await g.w32();
  note("status end actors", REC.statusEnd?.actors);
  const dead = REC.wormsAfterKills.filter((w) => !w.a).length;
  REC.aliveBefore = before;
  note("dead worms", dead);
  const m = analyse(grown);
  check("log complete (no seq gaps)", REC.logGaps === 0 && m.allocs > 0, { gaps: REC.logGaps, allocs: m.allocs, frees: m.frees });
  check("ids follow the vanilla order while <= 100 live", m.mismatchWhileAtMost100Live === 0 && m.allocsWhileAtMost100Live === m.allocs,
    { mismatches: m.mismatches, at100: m.mismatchWhileAtMost100Live, first: m.firstMismatch, maxLive: m.maxLive });
  check("no live duplicate, no id >= cap, no unknown free", m.dupLive === 0 && m.outOfRange === 0 && m.freeUnknown === 0 && m.overflow === 0, m);
  check("frees interleaved in the match, worms killed", REC.matchEvents.some((e) => e.startsWith("-")) && dead >= 1, { matchFrees: REC.matchEvents.filter((e) => e.startsWith("-")).length, dead, kills: REC.kills });
  check("first 120 ids after the start logged", REC.first120.length >= 120, { n: REC.first120.length, head: REC.first120.slice(0, 12) });
  const errs = assertLines(mark);
  REC.asserts = errs;
  check("no actor/kMaxWorms assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
}

async function loadPhase(counts, extra, label) {
  await takeLease(`w32-actors ${PHASE}: ${label}`);
  const boot = await g.w32();
  REC.statusBoot = boot;
  check("ready, table grown", boot?.ready === true && boot?.actors?.grown === true && boot?.actors?.cap === 125, { ready: boot?.ready, actors: boot?.actors });
  const mark = g.mark();
  REC.startSeq = seqNow();
  const { r, p } = await startTest(counts, extra);
  check(`level.test ${label} playing`, !!p, { slots: r?.slots, planned: r?.plannedWorms });
  if (!p) return;
  await sleep(4000);
  const s0 = await g.w32();
  REC.statusStart = s0;
  note("status start", { mode: s0?.mode, active: s0?.active, actors: s0?.actors, pools: s0?.pools });
  const total = counts.reduce((a, b) => a + b, 0);
  check("mode and active", s0?.active === total && s0?.mode === (extra.slots === 32 ? 32 : 16), { mode: s0?.mode, active: s0?.active, mask: s0?.activeMask });
  if (PHASE === "b") check("free at start >= 35", freeOf(s0) >= 35, s0?.actors);
  REC.freeTrace = [{ at: "start", free: freeOf(s0) }];
  const W = (await worms()).filter((w) => w.a);
  const pos = W.map((w) => [w.x + 25, w.y + 120, w.z + 25]);
  let dropped = 0;
  while (dropped < 16 && pos.length) {
    const s = await g.w32();
    const fr = freeOf(s);
    if (!(fr > 18)) { note(`mines stop at ${dropped}: free ${fr}`); break; }
    const pts = [];
    for (let k = 0; k < 4; k++) pts.push(pos[(dropped + k) % pos.length]);
    await mines(pts, `group ${dropped / 4 + 1}`);
    dropped += 4;
    await sleep(7000);
    const s2 = await g.w32();
    REC.freeTrace.push({ at: `after ${dropped} mines`, free: freeOf(s2), lowWater: s2?.actors?.lowWater, pools: s2?.pools });
    note("free", REC.freeTrace.at(-1));
    if (!s2) { REC.lost = true; break; }
  }
  REC.minesDropped = dropped;
  let s = await g.w32();
  if (freeOf(s) >= 14) { REC.cluster = await cluster(); await sleep(10000); } else note(`no cluster: free ${freeOf(s)}`);
  s = await g.w32();
  REC.freeTrace.push({ at: "after cluster", free: freeOf(s), lowWater: s?.actors?.lowWater, pools: s?.pools });
  if (freeOf(s) >= 14) REC.airstrike = await airstrike(); else note(`no air strike: free ${freeOf(s)}`);
  s = await g.w32();
  REC.freeTrace.push({ at: "after air strike", free: freeOf(s), lowWater: s?.actors?.lowWater, pools: s?.pools });
  await sleep(4000);
  const pEnd = await probe();
  REC.statusEnd = await g.w32();
  note("status end", { mode: REC.statusEnd?.mode, actors: REC.statusEnd?.actors, pools: REC.statusEnd?.pools });
  const errs = assertLines(mark);
  REC.asserts = errs;
  const lw = REC.statusEnd?.actors?.lowWater;
  check("load applied (mines, cluster, air strike)", dropped >= 8 && REC.cluster?.ok && (REC.airstrike?.explosions ?? 0) > 0,
    { mines: dropped, cluster: REC.cluster?.ok, strike: REC.airstrike });
  check("no assert, no crash, no hang (probe and status answer)", fatal(errs).length === 0 && !!pEnd && !!REC.statusEnd, { asserts: errs.length, fatal: fatal(errs).slice(0, 4), probe: !!pEnd });
  check("low-water >= 8 (reported)", lw >= 8, { lowWater: lw, bootLowWater: REC.statusEnd?.actors?.bootLowWater, overflows: REC.statusEnd?.actors?.overflows, trace: REC.freeTrace });
  if (REC.statusEnd?.budgets || REC.statusStart?.budgets) budgetChecks(mark, errs, extra.slots === 32 ? 32 : 16);
  const m = analyse(true);
  check("id stream consistent with the 125-id model", m.mismatches === 0 && m.dupLive === 0 && m.outOfRange === 0 && m.overflow === 0 && REC.logGaps === 0,
    { allocs: m.allocs, frees: m.frees, maxLive: m.maxLive, ids100plus: REC.idsAbove99, first: m.firstMismatch });
}

// The budgets layer (w32-budgets): the asserts the 32-worm load used to raise, the task table, the pools, the stats rows.
function budgetChecks(mark, errs, rows) {
  const bad = errs.filter((l) => /PersistStatsStorage|ParticleEmitterGraphicEntity/.test(l));
  check("no PersistStatsStorage / ParticleEmitterGraphicEntity assert", bad.length === 0, { n: bad.length, first: bad.slice(0, 3) });
  REC.assertKinds = {};
  for (const l of errs.filter((x) => /ASSERT/.test(x))) {
    const m = /ASSERT\((.*?)\) fail: (\d+) @ (\S+)/.exec(l);
    const k = m ? `${m[3]}:${m[2]} ${m[1]}` : l.slice(-80);
    REC.assertKinds[k] = (REC.assertKinds[k] || 0) + 1;
  }
  const b = REC.statusEnd?.budgets || {};
  const taskLines = errs.filter((l) => /task table EXHAUSTED|not in its parent's child list|last free/.test(l));
  check("task table: no double hand-out, no walk guard, no last-free", b.doubles === 0 && b.walkGuards === 0 && taskLines.length === 0,
    { doubles: b.doubles, walkGuards: b.walkGuards, lastFree: b.lastFree, lines: taskLines.slice(0, 3), caps: b.caps });
  const pools = REC.statusEnd?.pools || {};
  const exhausted = errs.filter((l) => /\[w32\] pool \S+ exhausted/.test(l));
  const gfx = Object.entries(pools).filter(([k]) => !["particleset", "interests", "tasks"].includes(k));
  check("no pool exhausted (sprite sets, meshes, bitmaps, text, custom)", exhausted.length === 0 && gfx.every(([, v]) => v[2] !== 0),
    { lines: exhausted, pools });
  const rowsLines = g.melange(mark, "\\[w32\\] stats rows", 40);
  REC.statsRows = rowsLines;
  const want = `reset to ${rows} worm rows`;
  check(`stats rows reset to ${rows}`, rowsLines.some((l) => l.includes(want)) && rowsLines.every((l) => l.includes(want)),
    { lines: rowsLines.slice(0, 4), statusRows: b.statsRows, resets: b.statsResets });
  REC.lowWater = {
    actorsFree: REC.statusEnd?.actors?.lowWater, actorsCap: REC.statusEnd?.actors?.cap,
    tasksMatchPeak: b.matchPeak, tasksPeak: b.peak, tasksCaps: b.caps, beyondVanilla: b.beyondVanilla, firstBeyondSlot: b.firstBeyondSlot,
    interestsMinFree: pools.interests?.[2], interestsCap: pools.interests?.[0],
    spritesetMinFree: pools.spriteset?.[2], spritesetCap: pools.spriteset?.[0],
    meshMinFree: pools.mesh?.[2], bitmapMinFree: pools.bitmap?.[2], textMinFree: pools.text?.[2], customMinFree: pools.custom?.[2],
  };
  note("low-water", REC.lowWater);
}

try {
  if (PHASE === "a") await phaseA();
  else if (PHASE === "b") await loadPhase([8, 8, 8, 8], { slots: 32 }, "8/8/8/8 slots 32 under load");
  else if (PHASE === "c") await loadPhase([4, 4, 4, 4], {}, "4/4/4/4 control under load");
  else throw new Error(`unknown phase ${PHASE}`);
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
} finally {
  await endLease();
  fs.writeFileSync(`${OUT}/${TAG}.json`, JSON.stringify(REC, null, 1));
  note("done", TAG, Object.entries(REC.checks).map(([k, v]) => `${k}:${v.pass ? "PASS" : "FAIL"}`).join(", "));
}
