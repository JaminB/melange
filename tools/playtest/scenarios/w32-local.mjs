// w32-local.mjs: the offline game test of Melange 0.20's 32 worms (task gt-w32-local; MASTER 8 tests 1, 2, 3, 8, 12
// offline and 13). Every phase drives an Erg Test Quick Game (level.test, human teams) on Multi.DinerMight from one solo
// lease (W by default) with va-probe, va-spawns (the 32-slot checker) and va-kit. Phases are picked by the first
// argument, comma-separated to share one lease (except `refuse`, which deploys the 0.19 build):
//
//   calib     8/8/8/8 slots 32: the checker's controls on slots 16+: the unmoved table passes, a worm placed inside solid
//             land (SOLID), one hung over the water (DRY), one parked on open ground (no code)
//   rotation  8/8/8/8 slots 32, safe spawns: 32 active, checker 0 invalid of 32, spawns.report 0 unsolved, >= 33 turns by
//             level.test.endTurn with ActiveWormIndex visiting 0..31, shots of slots 16, 24 and 31 (energy bars, scanner,
//             name labels), wum.game.worms() 32 entries, wum.game.turn().worm on slots 16+
//   stress    (--counts 8,8,8,8 slots 32 by default; --counts 4,4,4,4 plays 16-mode) gas by/over slots 16+, the sentry gun,
//             Bubble Trouble, 15 single mines, mines in groups of 4, crates, a cluster grenade and an air strike: no crash,
//             hang or actor assert, a worm 16+ poisoned (32-mode), actors low-water >= 8; pools, interests, tasks and the
//             process address space (VirtualQueryEx, scratchpad vmq.exe) at the start and after the load
//   mixed     slots 32: 8/7/6/5, 8/8/8, 1/8/1/8 and 8/8: the planned counts play, checker 0 invalid
//   rec       8/8/8/8 slots 32 with a 15 s turn time, recorded by Wormsign (the solo profile records), >= 6 turns, quit;
//             then the recording armed and the same level.test started: compared == matched, the same spawns.report digest
//   refuse    (--build <0.19 dist>) the recording of `rec` armed on 0.19: refused, naming worms-32
//   perf      the same camera on DinerMight at 4/4/4/4 then 8/8/8/8 (both safe spawns): the Oasis `stats` stream for 60 s
//             (busyMs p50/p95, fps), the solver's wall ms, HANG lines; pass: p95 at 32 <= 1.3x the 16 baseline
//   rounds    Wins = 2 (level.test scheme): round 1 decided by drowning teams 2-4 in team 1's play phase, round 2 starts
//             with 32 worms and 0 invalid; released before any results (guards ...,allowKills,allowEnd)
//   results   the owner's one guarded results-screen run (2026-12-02): Wins = 1, teams 2-4 drowned, the match runs to its
//             results screen at 32 worms; the real Steam save is hashed before and after (SaveSandbox on)
//
//   node w32-local.mjs <phases> [--build <dist>] [--inst W] [--tag <name>] [--out <dir>] [--minutes N] [--counts a,b,c,d]
//
// Default build: melange-wt-020/dist-va-w32. pt is the integration worktree's. A match never reaches its results screen
// except in `results`; the lease is released after the last check.
import fs from "node:fs";
import crypto from "node:crypto";
import { spawnSync } from "node:child_process";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";

const DESKTOP = "C:/Users/Jamin/Desktop";
const WT = `${DESKTOP}/melange-wt-020`;
const PT = `${WT}/tools/playtest/pt.mjs`;
const NODE = process.execPath;
const argv = process.argv.slice(2);
const A = { _: [] };
for (let i = 0; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] !== undefined && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const PHASES = String(A._[0] || "rotation").toLowerCase().split(",").filter(Boolean);
const TAG = String(A.tag || PHASES.join("-"));
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-local`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${TAG}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const INST = String(A.inst || "W");
const BUILD = String(A.build || `${WT}/dist-va-w32`);
const VMQ = String(A.vmq || "C:/Users/Jamin/AppData/Local/Temp/claude/f9684bd05625b777/1d28da82-f962-4eca-894f-63ca4bad6d23/scratchpad/w32/gtlocal/tools/vmq.exe");
const MAP = String(A.map || "Multi.DinerMight");
const MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
};
for (const kv of String(A.mods || "").split(",").filter(Boolean)) { const i = kv.indexOf("="); MODS[kv.slice(0, i)] = kv.slice(i + 1); }   // gt-regression: --mods id=dir,id=dir adds mods
const REC = { phases: PHASES, tag: TAG, inst: INST, build: BUILD, checks: {}, shots: [] };
const check = (name, pass, detail) => {
  REC.checks[name] = { pass: !!pass, detail };
  note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${typeof detail === "string" ? detail : JSON.stringify(detail)}`.slice(0, 900));
};
const arr = (x) => (Array.isArray(x) ? x : []);   // an empty Lua table encodes as {}
const sum = (a) => a.reduce((x, y) => x + y, 0);

function pt(args, timeoutSec = 300) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}

// ------------------------------------------------------------------------------------------------- game connection
let L = null, g = null;
function gameOf(lease, inst) {
  const info = G.readInfo(cfg, lease, inst);
  const x = { inst, info, conn: null };
  x.url = () => G.oasisUrl(cfg, inst, info)?.url;
  x.connect = async () => { const u = x.url(); if (!u) throw new Error("no Oasis URL"); x.conn = await O.open(u); return x; };
  x.call = async (m, p = {}, t = 20000) => {
    for (let i = 0; i < 3; i++) {
      try { if (!x.conn) await x.connect(); return await x.conn.call(m, p, t); }
      catch (e) { if (e instanceof O.RpcError && e.code !== -1 && e.code !== -2) throw e; try { x.conn?.close?.(); } catch { /* */ } x.conn = null; await sleep(1500); }
    }
    throw new Error(`${m} failed 3 times`);
  };
  const ev = async (target, code, mod) => {
    const r = await x.call("lua.eval", { target, code, ...(mod ? { mod } : {}) });
    if (!r.ok) throw new Error(r.text);
    try { return JSON.parse(r.text); } catch { return r.text; }
  };
  x.lua = (code) => ev("client", code);
  x.spawns = (code) => ev("mod", code, "va-spawns");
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
  x.verb = async (v, waitSec = 30) => { try { const r = await G.runSequence(cfg, inst, info, [v], { waitSec }); return (r.lines || []).map((s) => G.logMsg(s)); } catch (e) { note("verb", v, e.message); return []; } };
  return x;
}

function freeGB() { const sf = fs.statfsSync("C:/"); return Math.round((sf.bavail * sf.bsize) / 1e9); }

async function takeLease(purpose, guards) {
  const free = freeGB();
  if (free < 15) throw new Error(`C: has ${free} GB free (< 15): stopped before a lease`);
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", INST, "--guards", String(A.guards || guards || "on,matchStarted"), "--max-minutes", String(A.minutes || 30), "--agent", "w32-gt-w32-local", "--purpose", purpose, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L, purpose, "guards", A.guards || guards);
  REC.lease = L;
  REC.diskGB = free;
  const mods = Object.entries(MODS).map(([k, v]) => `${k}=${v}`).join(",");
  const extra = A.ini ? String(A.ini).split(";").flatMap((x) => ["--ini", x]) : [];
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", Object.keys(MODS).join(","), "--exempt", "va-probe,va-spawns",
    "--ini", `Rules.Dir=Melange/rules-w32-gtlocal-${TAG}`, "--ini", "Erg.ProjectsDir=Melange/erg-w32-gtlocal", "--ini", "Testing.Enabled=1", ...extra]);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  REC.deploy = { version: dep.build?.version, sha: String(dep.build?.sha256 || "").slice(0, 16) };
  note("deploy", REC.deploy);
  const la = pt(["launch", "--lease", L, "--inst", INST]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 400)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST], 200);
  if (!bo.ok) note("boot flow said", JSON.stringify(bo).slice(0, 300));
  g = gameOf(L, INST);
  await g.connect();
  REC.mark0 = g.mark();
}

async function endLease() {
  if (!L) return;
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", `w32-local-${TAG}`, "--worktree", WT], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", L], 240);
  const save = r.save ?? r.restored?.save ?? r.lease?.restored?.save;
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", save?.changed);
  REC.release = { ok: r.ok, save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(REC.checks).flatMap(([k, v]) => ["--check", `${k.replace(/[=]/g, "-")}=${v.pass ? "pass" : "fail"}:${String(typeof v.detail === "string" ? v.detail : JSON.stringify(v.detail)).slice(0, 200).replace(/[\r\n]/g, " ")}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-local-${TAG}`, ...checks, "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  REC.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, L)}/verdict.json` };
  L = null;
}

// ------------------------------------------------------------------------------------------------------- helpers
async function probe() { try { return (await g.call("level.test.probe", {}))?.probe || null; } catch (e) { note("probe", e.message); return null; } }
async function inMatch() { try { const s = await g.lua("return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); return s; } catch { return null; } }
async function quitMatch() {
  try { await g.call("level.test.quit", {}); } catch { /* none playing */ }
  for (let i = 0; i < 40; i++) {
    await sleep(1000);
    const s = await inMatch();
    if (s && s[0] === "menu" && !s[1]) return true;
  }
  return false;
}
async function startTest(counts, extra = {}) {
  await quitMatch();
  pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  const body = { base: MAP, teams: counts.map((n) => ({ human: true, worms: n })), spawns: "safe", ...extra };
  let r = null;
  try { r = await g.call("level.test", body, 30000); } catch (e) { r = { error: e.message }; }
  note("level.test", JSON.stringify(body).slice(0, 200), "->", JSON.stringify(r).slice(0, 400));
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = await probe(); if (p?.playing) return { r, p }; }
  return { r, p: null };
}
async function turnNow() {
  try { return await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m and m.turnsStarted,idx=t.index,team=t.team,worm=t.worm,phase=t.phase})"); }
  catch (e) { note("turn read", e.message); return null; }
}
async function waitPlay(maxSec = 60, notTurn = null) {
  for (let i = 0; i < maxSec; i++) {
    const t = await turnNow();
    if (t && t.phase === "play" && (notTurn === null || t.i !== notTurn)) return t;
    await sleep(1000);
  }
  return null;
}
async function worms() {
  try { return arr(await g.lua("local o={} for _,w in ipairs(wum.game.worms() or {}) do o[#o+1]={s=w.slot,t=w.team,h=w.health,a=w.alive,x=w.pos.x,y=w.pos.y,z=w.pos.z,n=w.name} end return wum.json.encode(o)")); }
  catch (e) { note("worms", e.message); return []; }
}
async function matchInfo() {
  try { return await g.lua("local m=wum.game.match() return wum.json.encode({water=m.waterLevel,min=m.landMin,max=m.landMax,turns=m.turnsStarted,slots=wum.game.slots and wum.game.slots()})"); }
  catch (e) { note("match", e.message); return null; }
}
const SCAN = "ASSERT|[Aa]ssert|kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|actors EXHAUSTED|\\[w32\\] pool|task table EXHAUSTED|Unhandled|exception|CRASH|HANG|address space low";
const FATAL = /kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|actors EXHAUSTED|EXHAUSTED|Unhandled|exception|CRASH/;
const assertLines = (mark) => g.melange(mark, SCAN, 400);
const fatal = (lines) => lines.filter((l) => FATAL.test(l));
const hangs = (lines) => lines.filter((l) => /HANG/.test(l));
async function shot(label, via) {
  const r = pt(["grab", "--lease", L, "--inst", INST, "--label", `w32-gtlocal-${label}`, ...(via ? ["--via", via] : [])], 90);
  note("shot", label, r.file || r.error || JSON.stringify(r).slice(0, 200));
  REC.shots.push({ label, file: r.file || null });
  return r.file || null;
}
async function spawnsCheck(counts, { now = false, tries = 24 } = {}) {
  let c = null;
  for (let i = 0; i < tries; i++) {
    try {
      c = await g.spawns(`return wum.json.encode(SPAWNS.check({expect={${counts.join(",")}}${now ? ",now=true" : ""}}))`);
      if (c && typeof c === "object" && typeof c.ok === "boolean" && !c.pending) return c;
    } catch (e) { note("checker", e.message); }
    await sleep(800);
  }
  return c && typeof c === "object" ? c : null;
}
const probs = (c) => arr(c?.problems);
const codes = (c) => [...new Set(probs(c).map((p) => p.code))].sort();
async function spawnsReport(waitOver = true) {
  let rep = null;
  for (let i = 0; i < 40; i++) {
    try { rep = (await g.call("spawns.report", {}))?.report || null; } catch (e) { note("spawns.report", e.message); }
    if (rep && (!waitOver || rep.watch?.over)) break;
    await sleep(700);
  }
  return rep;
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
function addrSpace() {
  const pid = g?.info?.pid;
  if (!pid || !fs.existsSync(VMQ)) return null;
  const r = spawnSync(VMQ, [String(pid)], { encoding: "utf8", timeout: 30000 });
  try { return JSON.parse(String(r.stdout || "").trim()); } catch { return { error: String(r.stdout || r.stderr || "").slice(0, 200) }; }
}
const brief = (s) => s && { ready: s.ready, mode: s.mode, active: s.active, activeMask: s.activeMask, active16plus: s.active16plus, activeWorm: s.activeWorm,
  actors: s.actors && { cap: s.actors.cap, free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows },
  budgets: s.budgets && { live: s.budgets.live, matchPeak: s.budgets.matchPeak, beyondVanilla: s.budgets.beyondVanilla, doubles: s.budgets.doubles, walkGuards: s.budgets.walkGuards, statsRows: s.budgets.statsRows } };
// the resource snapshot the stress phase records (pools: [cap, free, low-water]; interests [cap, free, low]; tasks [svc, logic, other now, maxes, cap])
async function resources(label) {
  const s = await g.w32();
  const r = { label, at: new Date().toISOString(), actors: s?.actors && { cap: s.actors.cap, free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows },
    pools: s?.pools, budgets: s?.budgets && { caps: s.budgets.caps, live: s.budgets.live, matchPeak: s.budgets.matchPeak, beyondVanilla: s.budgets.beyondVanilla, doubles: s.budgets.doubles }, addressSpace: addrSpace() };
  note("resources", r);
  (REC.resources ||= []).push(r);
  return { s, r };
}
/** Ends turns with level.test.endTurn until `want` turns were seen; reads teams.w32 at each new turn. */
async function endTurns(want, { shotSlots = [], onTurn = null, minutes = 14 } = {}) {
  const seen = [], shots = [];
  let last = null, sentFor = null, sentAt = 0, seenAt = Date.now();
  const t0 = Date.now();
  while (Date.now() - t0 < minutes * 60000) {
    const t = await turnNow();
    if (t && t.i !== last && t.phase !== "between" && t.phase !== "none") {
      const st = await g.w32();
      last = t.i; seenAt = Date.now();
      const row = { i: t.i, team: t.team, worm: t.worm, phase: t.phase, activeWorm: st?.activeWorm, active: st?.active, mode: st?.mode, actorsFree: st?.actors?.free };
      seen.push(row);
      note("turn", row);
      if (onTurn) await onTurn(row, st);
      if (shotSlots.includes(st?.activeWorm) && !shots.some((s) => s.slot === st.activeWorm)) {
        // the intro shows the name banner; the energy bars and the scanner draw in the play phase
        await sleep(2500);
        const f1 = await shot(`${TAG}-slot${st.activeWorm}`);
        const tp = await waitPlay(20);
        await sleep(1500);
        const f2 = tp ? await shot(`${TAG}-slot${st.activeWorm}-play`) : null;
        shots.push({ slot: st.activeWorm, file: f1, play: f2 });
      }
      if (seen.length >= want) break;
    }
    const stale = Date.now() - seenAt > 25000;
    if (t && (t.phase === "play" || stale) && (sentFor !== t.i || Date.now() - sentAt > 15000)) {
      try { await g.call("level.test.endTurn", {}); sentFor = t.i; sentAt = Date.now(); } catch (e) { note("endTurn", e.message); }
    }
    await sleep(1200);
  }
  return { seen, shots };
}
/** Team health sums from the status line (health per slot, team digit per slot). */
function teamHealth(st) {
  const h = arr(st?.health), t = String(st?.teams || "");
  const out = [0, 0, 0, 0];
  for (let i = 0; i < h.length; i++) { const k = Number(t[i]); if (t[i] !== "-" && k >= 0 && k < 4 && (st.activeMask ? (parseInt(st.activeMask, 16) >>> i) & 1 : 1)) out[k] += h[i]; }
  return out;
}

// ------------------------------------------------------------------------------------------------------------ phases
async function phaseCalib() {
  const counts = [8, 8, 8, 8];
  const mark = g.mark();
  const { r, p } = await startTest(counts, { slots: 32 });
  check("calib: level.test 8/8/8/8 slots 32 playing", r?.slots === 32 && !!p, { slots: r?.slots, planned: r?.plannedWorms });
  if (!p) return;
  await sleep(4000);
  const c0 = await spawnsCheck(counts);
  check("calib: negative, the unmoved table passes (32 worms, slots 32)", c0?.ok === true && c0?.worms === 32 && c0?.slots === 32, { ok: c0?.ok, worms: c0?.worms, slots: c0?.slots, codes: codes(c0) });
  const mi = await matchInfo();
  const W = Object.fromEntries((await worms()).map((w) => [w.s, w]));
  REC.calibLand = mi;
  const turn = await turnNow();
  const busy = new Set([turn?.worm]);
  const pick = (cands) => cands.find((s) => !busy.has(s) && W[s]?.a);
  const place = async (slot, q) => g.call("level.test.placeWorm", { worm: slot, pos: [q.x, q.y, q.z] });
  const restore = async (slot) => { await place(slot, W[slot]); await sleep(900); try { await g.spawns("return wum.json.encode(SPAWNS.reset())"); } catch { /* */ } };
  const control = async (name, expect, forbid, slot, mover) => {
    try { await g.spawns("return wum.json.encode(SPAWNS.reset())"); } catch { /* */ }
    await mover();
    await sleep(900);
    const c = await spawnsCheck(counts, { tries: 30 });
    const got = codes(c);
    const mine = probs(c).filter((x) => x.slot === slot).map((x) => x.code);
    const pass = expect.every((x) => mine.includes(x)) && forbid.every((x) => !got.includes(x)) && (expect.length > 0 || got.length === 0);
    const rec = { name, slot, expect, got, slotCodes: mine, pass, problems: probs(c).slice(0, 6) };
    (REC.calib ||= []).push(rec);
    check(`calib: ${name}`, pass, { slot, expect, got, slotCodes: mine });
    return rec;
  };
  // 1. inside solid land: the engine's own sweep is the oracle that the point is inside land (a segment starting in land hits at t=0)
  const sSolid = pick([17, 18, 19, 20, 21, 22]);
  {
    const w = W[sSolid];
    const gy = (await g.spawns(`local r=SPAWNS.ray(${w.x},${w.y + 40},${w.z},${w.x},${w.y - 60},${w.z}) return wum.json.encode({gy=${w.y + 40}-(r and r.t or 0)*100})`)).gy;
    let depth = null;
    for (const d of [8, 6, 10, 5, 15, 4]) {
      const py = gy - d;
      const pre = await g.spawns(`local r=SPAWNS.ray(${w.x},${py + 3},${w.z},${w.x},${py - 1},${w.z}) return wum.json.encode({inside=(r~=nil and r.t==0)})`);
      if (pre?.inside) { depth = d; break; }
    }
    note("solid depth", depth, "ground", gy);
    if (depth === null) check("calib: solid (slot 16+) placed inside land -> SOLID", false, "no depth under this worm is inside land (thin slab)");
    else {
      await control(`solid: slot ${sSolid} placed ${depth} inside the land -> SOLID`, ["SOLID"], [], sSolid, () => place(sSolid, { x: w.x, y: gy - depth, z: w.z }));
      await shot(`${TAG}-calib-solid`);
      await restore(sSolid);
    }
  }
  // 2. over the water: hung 10 above the sea, far from land (lw-checker's drown x, 10 above instead of 40 under)
  const sWater = pick([25, 26, 27, 28, 29]);
  {
    const w = W[sWater];
    const q = { x: mi.max.x - 5, y: mi.water + 10, z: w.z };
    await control(`over water: slot ${sWater} hung 10 above the water -> DRY`, ["DRY"], [], sWater, () => place(sWater, q));
    await shot(`${TAG}-calib-water`);
    await restore(sWater);
  }
  // 3. open ground: a land point 40+ over the water, 35+ from every worm, head clear: no code
  const sOpen = pick([30, 31, 23, 24]);
  {
    const ws = Object.values(W);
    const spot = await g.spawns(`local m=wum.game.match() local lo,hi=m.landMin,m.landMax local W={${ws.map((w) => `{${w.x.toFixed(1)},${w.z.toFixed(1)}}`).join(",")}}
      local out={}
      for i=0,23 do for j=0,23 do local x=lo.x+(hi.x-lo.x)*(i+0.5)/24 local z=lo.z+(hi.z-lo.z)*(j+0.5)/24
        local t=wum.game.landRay(x,hi.y+50,z,x,lo.y-5,z)
        if t and t>0 then local y=hi.y+50-t*(hi.y+55-lo.y)
          if y>m.waterLevel+40 then local far=true for _,p in ipairs(W) do local dx,dz=p[1]-x,p[2]-z if dx*dx+dz*dz<35*35 then far=false break end end
            if far and not wum.game.landRay(x,y+2,z,x,y+22,z) then out[#out+1]={x=x,y=y,z=z} end end end end end
      return wum.json.encode({n=#out, s=out[math.floor(#out/2)+1]})`);
    note("open spot", spot);
    if (!spot?.s) check("calib: open ground (slot 16+) -> no code", false, "no open-ground spot found");
    else {
      await control(`open ground: slot ${sOpen} parked on open ground -> no code`, [], [], sOpen, () => place(sOpen, { x: spot.s.x, y: spot.s.y + 0.2, z: spot.s.z }));
      await shot(`${TAG}-calib-open`);
      await restore(sOpen);
    }
  }
  const c1 = await spawnsCheck(counts);
  check("calib: the table passes again after the controls", c1?.ok === true && c1?.worms === 32, { ok: c1?.ok, codes: codes(c1), problems: probs(c1).slice(0, 4) });
  const errs = assertLines(mark);
  check("calib: no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
}

async function phaseRotation() {
  const counts = [8, 8, 8, 8];
  const mark = g.mark();
  const boot = await g.w32();
  check("rotation: ready at boot (mode 16, actors cap 125)", boot?.ready === true && boot?.actors?.cap === 125, brief(boot));
  const { r, p } = await startTest(counts, { slots: 32 });
  check("rotation: level.test 8/8/8/8 slots 32 playing", r?.slots === 32 && !!p, { slots: r?.slots, planned: r?.plannedWorms, clamped: r?.clamped });
  if (!p) return;
  await sleep(4000);
  const s0 = await g.w32();
  REC.rotationStart = brief(s0);
  check("rotation: mode 32, 32 active", s0?.mode === 32 && s0?.active === 32 && s0?.activeMask === "ffffffff", brief(s0));
  const c = await spawnsCheck(counts);
  REC.rotationChecker = c;
  check("rotation: checker 0 invalid of 32", c?.ok === true && c?.worms === 32 && c?.slots === 32 && probs(c).length === 0, { ok: c?.ok, worms: c?.worms, slots: c?.slots, counts: c?.counts, codes: codes(c) });
  const rep = await spawnsReport();
  REC.rotationReport = rep && { active: rep.active, kept: rep.kept, moved: rep.moved, unsolved: rep.unsolved, ms: rep.ms, digest: rep.digest };
  check("rotation: spawns.report 0 unsolved of 32", rep?.unsolved === 0 && rep?.active === 32, REC.rotationReport);
  const ws = await worms();
  check("rotation: wum.game.worms() has 32 entries (slots 0..31)", ws.length === 32 && new Set(ws.map((w) => w.s)).size === 32 && Math.max(...ws.map((w) => w.s)) === 31, { n: ws.length, max: Math.max(...ws.map((w) => w.s)) });
  REC.names16plus = ws.filter((w) => w.s >= 16).map((w) => w.n).slice(0, 16);
  const th = teamHealth(s0);
  check("rotation: four teams' energy non-zero (status health)", th.every((h) => h > 0), { teamHealth: th });
  await shot(`${TAG}-start`);
  const turnWorm = [];
  const T = await endTurns(Number(A.turns || 34), {
    shotSlots: [16, 24, 31],
    onTurn: async (row) => { if (row.activeWorm >= 16 && turnWorm.length < 6) { const t = await turnNow(); turnWorm.push({ activeWorm: row.activeWorm, turnWorm: t?.worm, team: t?.team }); } },
  });
  REC.turns = T.seen;
  REC.rotationShots = T.shots;
  REC.turnWorm16 = turnWorm;
  const visited = new Set(T.seen.map((x) => x.activeWorm).filter((x) => typeof x === "number" && x >= 0));
  const missing = [...Array(32).keys()].filter((k) => !visited.has(k));
  check("rotation: >= 33 turns, ActiveWormIndex visits 0..31", T.seen.length >= 33 && missing.length === 0, { turns: T.seen.length, missing });
  check("rotation: shots of slots 16, 24 and 31", [16, 24, 31].every((s) => T.shots.some((x) => x.slot === s && x.file)), T.shots);
  check("rotation: wum.game.turn().worm set on slots 16+", turnWorm.length > 0 && turnWorm.every((x) => x.turnWorm === x.activeWorm), turnWorm);
  const s1 = await g.w32();
  REC.rotationEnd = brief(s1);
  const errs = assertLines(mark);
  REC.rotationAsserts = errs;
  check("rotation: no fatal assert, no HANG", fatal(errs).length === 0 && hangs(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4), hangs: hangs(errs).length, first: errs.slice(0, 3) });
  check("rotation: actors and budgets sane at the end", s1?.actors?.overflows === 0 && s1?.budgets?.doubles === 0 && s1?.budgets?.walkGuards === 0, brief(s1));
}

// ---- stress
async function mines(points, label) {
  try { const r = await g.call("level.test.dropMines", { points }); note(`mines ${label}`, JSON.stringify(r).slice(0, 160)); return r; }
  catch (e) { note(`mines ${label} failed`, e.message); return null; }
}
async function fireCluster() {
  let s = null, f = null;
  for (let k = 0; k < 2 && !f?.ok; k++) {
    if (!(await waitPlay(60))) break;
    s = await g.call("level.test.selectWeapon", { weapon: "kWeaponClusterGrenade" }).catch((e) => ({ error: e.message }));
    await sleep(1500);
    f = pt(["turn", "fire", "--lease", L, "--inst", INST, "--via", "drive", "--aim", "up:500", "--power", "900", "--max-shots", "1", ...(k ? ["--force"] : [])], 120);
    note("cluster fire", JSON.stringify(f).slice(0, 300));
    if (!f?.ok) await sleep(3000);
  }
  return { ok: !!f?.ok, select: s, fire: f && { ok: f.ok, error: f.error } };
}
async function airstrike() {
  const p0 = await probe();
  for (const knot of ["WORM1", "Target1", "WORM5"]) {
    const r = await tickLua(`SetData("Airstrike.Direction.Radians", 0); SetData("Airstrike.TargetEntity", "${knot}"); SetData("Airstrike.WeaponProperties", "kWeaponAirstrike"); SendMessage("GameLogic.CreateAirstrike"); return "sent"`);
    note(`airstrike on ${knot}`, JSON.stringify(r).slice(0, 200));
    await sleep(12000);
    const p1 = await probe();
    const ex = (p1?.explosionsSeen ?? 0) - (p0?.explosionsSeen ?? 0);
    if (ex > 0) return { knot, explosions: ex };
  }
  return { knot: null, explosions: 0 };
}
async function give() {
  const set = ["BubbleTrouble", "SentryGun", "GasCanister", "ClusterGrenade"].map((n) => `inv.${n} = 9`).join("; ");
  const r = await tickLua(`for _, t in {0, 1, 2, 3} do for _, n in {"Inventory.Alliance0" .. t, "Inventory.Team0" .. t} do local lock, inv = EditContainer(n); ${set}; CloseContainer(lock) end end return "given"`);
  note("give", JSON.stringify(r).slice(0, 200));
  return r;
}
/** Poison gas thrown at the active worm's feet with worms of slots 16+ parked beside it. */
async function gas(slots32) {
  const t = await waitPlay(60);
  if (!t) return { ok: false, why: "no play phase" };
  const st = await g.w32();
  const me = st?.activeWorm;
  const ws = await worms();
  const base = ws.find((w) => w.s === me);
  const parked = ws.filter((w) => w.a && w.s !== me && w.t !== base?.t && (slots32 ? w.s >= 16 : true)).map((w) => w.s).slice(0, 2);
  const res = { me, parked };
  for (let k = 0; k < parked.length && base; k++) {
    const side = k % 2 === 0 ? 1 : -1;
    await g.call("level.test.placeWorm", { worm: parked[k], pos: [base.x + side * 12, base.y + 0.3, base.z] });
    await sleep(400);
  }
  await sleep(1500);
  res.select = await g.call("level.test.selectWeapon", { weapon: "kWeaponGasCanister" }).catch((e) => ({ error: e.message }));
  await sleep(1500);
  res.fire = await g.call("input.drive", { hold: ["Fire"], ms: 150 }).catch((e) => ({ error: e.message }));
  // watch the poison flags for 14 s
  const poisoned = new Set();
  for (let i = 0; i < 12; i++) {
    await sleep(1200);
    const s = await g.w32();
    for (let k = 0; k < 32; k++) if (s?.poison?.[k] === "P" || s?.poison?.[k] === "p") poisoned.add(k);
  }
  res.poisoned = [...poisoned].sort((a, b) => a - b);
  note("gas", res);
  return res;
}
async function sentry() {
  const t = await waitPlay(60);
  if (!t) return { placed: false, why: "no play phase" };
  const st = await g.w32();
  const me = st?.activeWorm;
  const at = String(A.sentryAt || "-612,70.6,86").split(",").map(Number);
  await g.call("level.test.placeWorm", { worm: me, pos: at });
  await sleep(1500);
  await g.call("level.test.selectWeapon", { weapon: "kWeaponSentryGun" }).catch(() => null);
  await sleep(1500);
  const has = async () => arr(await g.call("entities.list", {}, 30000).catch(() => [])).some((e) => e.type === "NewSentryGunLogicEntity");
  let placed = await has(), tries = 0;
  while (!placed && tries < 6) {
    tries++;
    await g.call("input.drive", { hold: ["TurnLeft"], ms: 600 }).catch(() => null); await sleep(900);
    await g.call("input.drive", { hold: ["AimDown"], ms: 500 }).catch(() => null); await sleep(800);
    await g.call("input.drive", { hold: ["Fire"], ms: 300 }).catch(() => null); await sleep(3000);
    placed = await has();
  }
  const res = { owner: me, placed, tries };
  note("sentry", res);
  return res;
}
/**
 * Bubble Trouble by the active worm. Its fire check 0x5504b0 wants the worm at rest (+0xf0 == 0), five down-rays ahead
 * of it that hit ground with an upward normal (> 0.707), and a clear 16-unit sphere above that ground: flat open land.
 * The worm is parked on such a spot (a landRay grid search with a flatness test), foes of slots 16+ ahead of it.
 */
async function bubble() {
  const t = await waitPlay(60);
  if (!t) return { ok: false, why: "no play phase" };
  const ws0 = await worms();
  const spots = await g.spawns(`local m=wum.game.match() local lo,hi=m.landMin,m.landMax local W={${ws0.map((w) => `{${w.x.toFixed(1)},${w.z.toFixed(1)}}`).join(",")}}
    local function gy(x,z) local t=wum.game.landRay(x,hi.y+50,z,x,lo.y-5,z) if t and t>0 then return hi.y+50-t*(hi.y+55-lo.y) end end
    local out={} local nLand,nFlat,nFar=0,0,0
    for i=0,29 do for j=0,29 do local x=lo.x+(hi.x-lo.x)*(i+0.5)/30 local z=lo.z+(hi.z-lo.z)*(j+0.5)/30
      local y=gy(x,z)
      if y and y>m.waterLevel+30 then
        nLand=nLand+1
        -- the fire check's five down-rays sit 16 to 36 units ahead (and 10 to the side): flat ground all round 40 units
        local flat=true
        for _,d in ipairs({{16,0},{-16,0},{0,16},{0,-16},{36,10},{36,-10},{-36,10},{-36,-10},{10,36},{-10,36},{10,-36},{-10,-36}}) do local y2=gy(x+d[1],z+d[2]) if not y2 or math.abs(y2-y)>8 then flat=false break end end
        if flat then nFlat=nFlat+1 end
        local far=true for _,p in ipairs(W) do local dx,dz=p[1]-x,p[2]-z if dx*dx+dz*dz<20*20 then far=false break end end
        if flat and far then nFar=nFar+1 end
        if flat and far and not wum.game.landRay(x,y+2,z,x,y+40,z) then out[#out+1]={x=x,y=y,z=z} end end end end
    return wum.json.encode({n=#out, land=nLand, flat=nFlat, far=nFar, list={out[1],out[math.floor(#out/3)+1],out[math.floor(2*#out/3)+1]}})`).catch((e) => ({ error: e.message }));
  note("bubble spots", spots);
  const st = await g.w32();
  const me = st?.activeWorm;
  const team = ws0.find((w) => w.s === me)?.t;
  const foes = ws0.filter((x) => x.t !== team && x.a && x.s >= 16).map((x) => x.s).slice(0, 2);
  const kinds = async () => arr(await g.call("entities.list", {}, 30000).catch(() => [])).filter((e) => /ubble/.test(e.type)).map((e) => e.type);
  const seen = new Set();
  let inBubble = [], tries = 0, spotUsed = null;
  for (const sp of arr(spots?.list).filter(Boolean)) {
    spotUsed = sp;
    await g.call("level.test.placeWorm", { worm: me, pos: [sp.x, sp.y + 0.2, sp.z] });
    await sleep(1500);
    const w = await g.lua(`for _,w in ipairs(wum.game.worms()) do if w.slot==${me} then return wum.json.encode({p={w.pos.x,w.pos.y,w.pos.z},yaw=w.yaw}) end end return '{}'`);
    for (const [k, d] of [[0, 55], [1, 65]]) if (foes[k] !== undefined && w.p) await g.call("level.test.placeWorm", { worm: foes[k], pos: [w.p[0] + d * Math.sin(w.yaw), w.p[1] + 0.3, w.p[2] + d * Math.cos(w.yaw)] });
    await sleep(1500);
    await g.call("level.test.selectWeapon", { weapon: "kUtilityBubbleTrouble" }).catch(() => null);
    await sleep(2000);
    for (const inp of [["Fire", 300], ["Fire", 1500]]) {
      tries++;
      await g.call("input.drive", { hold: [inp[0]], ms: inp[1] }).catch(() => null);
      for (let i = 0; i < 4; i++) { await sleep(1000); (await kinds()).forEach((k) => seen.add(k)); }
      const s2 = await g.w32();
      inBubble = [...String(s2?.bubble || "")].map((c, i) => (c === "B" ? i : -1)).filter((i) => i >= 0);
      if (inBubble.length || [...seen].some((k) => !/Utility/.test(k))) break;
    }
    if (inBubble.length || [...seen].some((k) => !/Utility/.test(k))) break;
    if ((await turnNow())?.phase !== "play") break;
  }
  // a bubble may take a few seconds to reach a worm
  for (let i = 0; i < 8 && !inBubble.length; i++) {
    await sleep(1000);
    (await kinds()).forEach((k) => seen.add(k));
    const s2 = await g.w32();
    inBubble = [...String(s2?.bubble || "")].map((c, i) => (c === "B" ? i : -1)).filter((i) => i >= 0);
  }
  const res = { worm: me, foes, spot: spotUsed, spots: spots?.n, tries, entities: [...seen], inBubble, bubbleMade: [...seen].some((k) => !/Utility/.test(k)) };
  note("bubble", res);
  return res;
}
async function phaseBubble() {
  const counts = [8, 8, 8, 8];
  const mark = g.mark();
  const { r, p } = await startTest(counts, { slots: 32 });
  check("bubble: level.test 8/8/8/8 slots 32 playing", r?.slots === 32 && !!p, { slots: r?.slots });
  if (!p) return;
  await sleep(3000);
  await give();
  REC.bubbleTries = [];
  for (let k = 0; k < Number(A.bubbleTurns || 4); k++) {
    // the bubble takes the worm that fires it: fire from a worm of slot 16+ (end turns until one plays)
    for (let skip = 0; skip < 6; skip++) {
      const tp = await waitPlay(60);
      const st0 = await g.w32();
      if (!tp || st0?.activeWorm >= 16) break;
      try { await g.call("level.test.endTurn", {}); } catch { /* */ }
      await sleep(4000);
    }
    const b = await bubble();
    REC.bubbleTries.push(b);
    if (b.bubbleMade || b.inBubble?.length) { await shot(`${TAG}-bubble`); break; }
    try { await g.call("level.test.endTurn", {}); } catch { /* */ }
    await sleep(4000);
  }
  const ok = REC.bubbleTries.some((b) => b.bubbleMade || b.inBubble?.length);
  const in16 = REC.bubbleTries.some((b) => b.inBubble?.some((x) => x >= 16));
  await sleep(4000);
  const st = await g.w32();
  const errs = assertLines(mark);
  check("bubble: Bubble Trouble fired (a bubble entity made)", ok, REC.bubbleTries.map((b) => ({ worm: b.worm, spot: !!b.spot, ents: b.entities, inBubble: b.inBubble })));
  check("bubble: a worm of slot 16+ inside a bubble", in16, REC.bubbleTries.map((b) => b.inBubble));
  check("bubble: no fatal assert, the game answers", fatal(errs).length === 0 && !!st, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
}
async function phaseStress() {
  const counts = String(A.counts || "8,8,8,8").split(",").map(Number);
  const total = sum(counts);
  const slots = total > 16 ? 32 : 16;
  const lbl = counts.join("/");
  const mark = g.mark();
  const { r, p } = await startTest(counts, slots === 32 ? { slots: 32 } : {});
  check(`stress ${lbl}: playing`, !!p && (slots === 32 ? r?.slots === 32 : true), { slots: r?.slots, planned: r?.plannedWorms });
  if (!p) return;
  await sleep(4000);
  const { s: s0 } = await resources(`${lbl} start`);
  check(`stress ${lbl}: mode ${slots}, ${total} active`, s0?.mode === slots && s0?.active === total, brief(s0));
  REC.stressGive = await give();
  // gas over worms of slots 16+ (32-mode), the sentry gun, Bubble Trouble: one turn each
  // the canister can bounce off: up to three turns until a worm of slot 16+ (32-mode) or any worm is poisoned
  REC.gasTries = [];
  for (let k = 0; k < 3; k++) {
    REC.gas = await gas(slots === 32);
    REC.gasTries.push(REC.gas);
    if (slots === 32 ? REC.gas.poisoned?.some((x) => x >= 16) : REC.gas.poisoned?.length > 0) break;
    try { await g.call("level.test.endTurn", {}); } catch { /* */ }
    await sleep(4000);
  }
  if (slots === 32) check(`stress ${lbl}: poison gas reaches a worm in slot 16+`, REC.gas.poisoned?.some((k) => k >= 16), REC.gas);
  else check(`stress ${lbl}: poison gas poisons a worm`, REC.gas.poisoned?.length > 0, REC.gas);
  await shot(`${TAG}-gas`);
  try { await g.call("level.test.endTurn", {}); } catch { /* */ }
  await sleep(3000);
  REC.sentry = await sentry();
  if (REC.sentry.placed) await shot(`${TAG}-sentry`);
  try { await g.call("level.test.endTurn", {}); } catch { /* */ }
  await sleep(6000);
  const sAfterSentry = await g.w32();
  REC.sentryTrace = sAfterSentry?.trace;
  check(`stress ${lbl}: sentry gun placed and turns go on`, REC.sentry.placed && !!sAfterSentry, { sentry: REC.sentry, trace: sAfterSentry?.trace });
  await sleep(3000);
  REC.bubble = await bubble();
  // recorded only: the `bubble` phase judges Bubble Trouble on its own
  note(`stress ${lbl}: Bubble Trouble try`, REC.bubble);
  if (REC.bubble.inBubble?.length || REC.bubble.bubbleMade) await shot(`${TAG}-bubble`);
  // 15 single mines over 15 worms (every team, slots 16+ included), then groups of 4
  const W = (await worms()).filter((w) => w.a);
  const pick15 = [];
  for (let k = 0; pick15.length < 15 && k < W.length * 2; k++) { const w = W[(k * 7) % W.length]; if (!pick15.includes(w)) pick15.push(w); }
  for (const w of pick15) { await mines([[w.x + 22, w.y + 120, w.z + 22]], `single slot ${w.s}`); await sleep(700); }
  await sleep(8000);
  const trace = [{ at: "after 15 singles", ...(await resources(`${lbl} after 15 single mines`)).r.actors }];
  let dropped = 0;
  const W2 = (await worms()).filter((w) => w.a);
  const pos = W2.map((w) => [w.x + 25, w.y + 120, w.z + 25]);
  while (dropped < 16 && pos.length) {
    const s = await g.w32();
    if (!(s?.actors?.free > 18)) { note(`groups stop at ${dropped}: free ${s?.actors?.free}`); break; }
    const pts = [0, 1, 2, 3].map((k) => pos[(dropped + k * 5) % pos.length]);
    await mines(pts, `group ${dropped / 4 + 1}`);
    dropped += 4;
    await sleep(7000);
    const s2 = await g.w32();
    trace.push({ at: `after group ${dropped / 4}`, free: s2?.actors?.free, lowWater: s2?.actors?.lowWater });
    if (!s2) { REC.lost = true; break; }
  }
  REC.groupMines = dropped;
  for (let i = 0; i < 6; i++) { const c = await tickLua(`SendMessage("GameLogic.DropRandomCrate") return "sent"`); note("crate", JSON.stringify(c?.text ?? c).slice(0, 80)); await sleep(1500); }
  await sleep(4000);
  REC.cluster = await fireCluster();
  await sleep(10000);
  REC.airstrike = await airstrike();
  await sleep(4000);
  const pEnd = await probe();
  const { s: s1, r: rEnd } = await resources(`${lbl} after the load`);
  REC.stressTrace = trace;
  const errs = assertLines(mark);
  REC.stressAsserts = errs;
  check(`stress ${lbl}: load applied (15 singles, groups, crates, cluster, air strike)`, dropped >= 4 && REC.cluster.ok && REC.airstrike.explosions > 0,
    { groups: dropped, cluster: REC.cluster.ok, strike: REC.airstrike });
  check(`stress ${lbl}: no crash, no hang, no actor/kMaxWorms assert (probe and status answer)`, fatal(errs).length === 0 && hangs(errs).length === 0 && !!pEnd && !!s1,
    { asserts: errs.length, fatal: fatal(errs).slice(0, 4), hangs: hangs(errs).slice(0, 2), probe: !!pEnd });
  check(`stress ${lbl}: actors low-water >= 8`, s1?.actors?.lowWater >= 8 && s1?.actors?.overflows === 0, { actors: rEnd.actors, trace });
  check(`stress ${lbl}: no pool exhausted, no task double`, !errs.some((l) => /\[w32\] pool \S+ exhausted/.test(l)) && s1?.budgets?.doubles === 0 && s1?.budgets?.walkGuards === 0,
    { pools: rEnd.pools, budgets: rEnd.budgets });
  const kinds = {};
  for (const l of errs.filter((x) => /ASSERT/.test(x))) { const m = /ASSERT\((.*?)\) fail: (\d+) @ (\S+)/.exec(l); const k = m ? `${m[3]}:${m[2]} ${m[1]}` : l.slice(-80); kinds[k] = (kinds[k] || 0) + 1; }
  REC.assertKinds = kinds;
  note("assert kinds", kinds);
}

async function phaseMixed() {
  const sets = (A.sets ? String(A.sets).split(";") : ["8,7,6,5", "8,8,8", "1,8,1,8", "8,8"]).map((s) => s.split(",").map(Number));
  REC.mixed = [];
  for (const counts of sets) {
    const lbl = counts.join("/");
    const mark = g.mark();
    const { r, p } = await startTest(counts, { slots: 32 });
    const row = { counts: lbl, slots: r?.slots, planned: r?.plannedWorms, clamped: r?.clamped, playing: !!p };
    if (p) {
      await sleep(4000);
      const s = await g.w32();
      const c = await spawnsCheck(counts);
      const rep = await spawnsReport();
      Object.assign(row, { mode: s?.mode, active: s?.active, mask: s?.activeMask, teams: s?.teams, checker: { ok: c?.ok, worms: c?.worms, counts: c?.counts, codes: codes(c) },
        report: rep && { active: rep.active, unsolved: rep.unsolved, moved: rep.moved, digest: rep.digest } });
      await shot(`${TAG}-${counts.join("")}`);
      const T = await endTurns(Number(A.mixedTurns || 4), { minutes: 4 });
      row.turns = T.seen.map((x) => x.activeWorm);
      const errs = assertLines(mark);
      row.asserts = errs.length;
      row.fatal = fatal(errs).slice(0, 3);
    }
    REC.mixed.push(row);
    note("mixed", row);
    const total = sum(counts);
    check(`mixed ${lbl}: planned counts play (${total} worms, mode 32, no clamp)`, row.playing && row.slots === 32 && JSON.stringify(row.planned) === JSON.stringify(counts) && !row.clamped && row.mode === 32 && row.active === total,
      { planned: row.planned, clamped: row.clamped, mode: row.mode, active: row.active, mask: row.mask });
    check(`mixed ${lbl}: checker 0 invalid, spawns.report 0 unsolved`, row.checker?.ok === true && row.checker?.worms === total && row.report?.unsolved === 0, { checker: row.checker, report: row.report });
    check(`mixed ${lbl}: turns go on, no fatal assert`, (row.turns?.length || 0) >= 3 && (row.fatal?.length || 0) === 0, { turns: row.turns, asserts: row.asserts, fatal: row.fatal });
  }
}

/** Diagnostic: what wum.game.worms() lists for each count set ("8,7,6,5@32;5,5@16;..."), in order, in one process. */
async function phaseListing() {
  const sets = String(A.sets || "8,7,6,5@32;5,5@16;8,8,8,8@32;5,5@16;8,7,6,5@32").split(";");
  REC.listing = [];
  for (const set of sets) {
    const [c, sl] = set.split("@");
    const counts = c.split(",").map(Number);
    const { r, p } = await startTest(counts, sl === "32" ? { slots: 32 } : {});
    if (!p) { REC.listing.push({ set, error: "no match" }); continue; }
    await sleep(4000);
    const ws = arr(await g.lua("local o={} for _,w in ipairs(wum.game.worms() or {}) do o[#o+1]={s=w.slot,t=w.team,n=w.name,a=w.alive,h=w.health} end return wum.json.encode(o)").catch(() => []));
    const st = await g.w32();
    const row = { set, planned: r?.plannedWorms, mask: st?.activeMask, teams: st?.teams, listed: ws.length, inactiveListed: ws.filter((w) => !w.a).map((w) => `${w.s}:${w.t}:${w.n}`) };
    REC.listing.push(row);
    note("listing", row);
  }
}

// ---- Wormsign record and replay
const PY = process.env.PYTHON || "python";
const wsrInfo = (file) => {
  const r = spawnSync(PY, ["-I", `${WT}/tools/wsr/wsr.py`, "info", file], { encoding: "utf8", timeout: 60000 });
  const out = String(r.stdout || "");
  const m = /^ticks (\d+)/m.exec(out);
  return { ticks: m ? +m[1] : 0, head: out.split("\n")[0], text: out };
};
const REC_SCHEME = { name: "w32rec", fields: { TurnTime: 15000 } };
async function phaseRec() {
  const counts = [8, 8, 8, 8];
  const m0 = g.mark();
  const { r, p } = await startTest(counts, { slots: 32, scheme: REC_SCHEME });
  check("rec: level.test 8/8/8/8 slots 32 (turn time 15 s) playing", r?.slots === 32 && !!p, { slots: r?.slots, scheme: r?.scheme });
  if (!p) return;
  const rep = await spawnsReport();
  const recLines = g.melange(m0, "\\[wormsign\\] recorder: session|\\[spawns\\] report|\\[teams\\] applied", 40);
  const wsr = ((recLines.map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1] || "").replace(/\\/g, "/");
  const recDigest = rep?.digest || ((recLines.join("\n").match(/\[spawns\] report[^\n]*digest (\w+)/) || [])[1]);
  REC.recording = { wsr, recDigest, seed: rep?.seed, active: rep?.active, unsolved: rep?.unsolved };
  note("recording", REC.recording);
  check("rec: recorder file", !!wsr && fs.existsSync(wsr), wsr);
  // turns run out on their own (no input: the replay compares a clean stream)
  const want = Number(A.recTurns || 7);
  let t = null;
  for (let i = 0; i < 200; i++) { t = await turnNow(); if ((t?.i ?? 0) >= want) break; await sleep(3000); }
  const info = wsrInfo(wsr);
  check(`rec: >= 6 turns recorded`, (t?.i ?? 0) >= want && info.ticks > 1000, { turnsStarted: t?.i, ticks: info.ticks });
  // --recQuit menu: the pause menu's Quit (keys), so the quit is not a sim message inside the recording (a level.test.quit
  // at tick N leaves tick N-1 different on replay, in 0.19 too: w32-budgets)
  if (String(A.recQuit || "test") === "menu") {
    pt(["keys", "--lease", L, "--inst", INST, "--seq", "key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000"], 120);
    let out = false;
    for (let i = 0; i < 30 && !out; i++) { const s = await inMatch(); out = !!s && !s[1]; if (!out) await sleep(1000); }
    check("rec: quit (pause menu)", out, "menu");
  } else check("rec: quit (level.test.quit)", await quitMatch(), "menu");
  await sleep(3000);
  const fin = wsrInfo(wsr);
  REC.recording.ticks = fin.ticks;
  REC.recording.head = fin.head;
  fs.writeFileSync(`${OUT}/${TAG}-wsr-info.txt`, fin.text);
  try { fs.copyFileSync(wsr, `${OUT}/${TAG}-${wsr.split("/").pop()}`); } catch (e) { note("wsr copy", e.message); }
  check("rec: recording complete with feature worms-32", /worms-32/.test(fin.text) && !/INCOMPLETE/.test(fin.head), { head: fin.head, features: (fin.text.match(/"features"[^\]]*\]/) || [""])[0] });
  fs.writeFileSync(`${OUT}/rec-last.json`, JSON.stringify({ ...REC.recording, lease: L }, null, 1));
  // ---- replay: arm, then the same level.test
  const ml = g.mark();
  const arm = await g.verb(`wormsign.replay arm ${wsr}`);
  await sleep(1500);
  const armLines = g.melange(ml, "replay|frozen|refus", 30);
  check("replay: armed", armLines.some((x) => /replay armed/.test(x)) && !armLines.some((x) => /refus/.test(x)), armLines.slice(0, 6).join(" | ").slice(0, 400));
  const st = await startTest(counts, { slots: 32, scheme: REC_SCHEME });
  check("replay: the same level.test starts", !!st.p, { slots: st.r?.slots });
  let finLine = "", failLine = "";
  for (let i = 0; i < 160 && !finLine && !failLine; i++) {
    await sleep(3000);
    const ls2 = g.melange(ml, "replay finished|replay failed|DIVERGENCE|[Dd]iverged", 20);
    finLine = ls2.find((x) => /replay finished/.test(x)) || "";
    failLine = ls2.find((x) => /replay failed|DIVERGENCE|[Dd]iverged/.test(x)) || "";
  }
  const rl = g.melange(ml, "\\[spawns\\] (pass|report)|\\[teams\\]|\\[w32\\] mode|\\[wormsign\\] replay", 200);
  fs.writeFileSync(`${OUT}/${TAG}-replay-lines.log`, rl.join("\n"));
  const repDigest = ((rl.join("\n").match(/\[spawns\] report \([^)]*\)[^\n]*digest (\w+)/) || [])[1]);
  const cm = /compared (\d+), matched (\d+)/.exec(finLine);
  const divLine = g.melange(ml, "REPLAY DIVERGENCE", 5)[0] || "";
  const divTick = Number((/DIVERGENCE at tick (\d+)/.exec(divLine) || [])[1]);
  REC.replay = { finLine: finLine.slice(0, 300), failLine: failLine.slice(0, 300), repDigest, divLine: divLine.slice(0, 300), divTick, lastTick: fin.ticks - 1 };
  if (divLine) check("replay: info: a divergence only at the recording's last tick (the quit)", divTick === fin.ticks - 1 && cm && +cm[2] === +cm[1] - 1, REC.replay.divLine);
  check("replay: compared == matched (> 1000 ticks)", !!cm && cm[1] === cm[2] && +cm[1] > 1000 && !failLine, (finLine || failLine || "no finish line").slice(0, 300));
  check("replay: the same spawns.report digest", !!recDigest && repDigest === recDigest, { recDigest, repDigest });
  check("replay: mode 32 in the replay", rl.some((l) => /\[w32\] mode 16 -> 32/.test(l)), rl.filter((l) => /\[w32\]/.test(l)).slice(0, 3));
  await shot(`${TAG}-replay`);
}
// gt-regression: replay a recording made by ANOTHER build (--wsr <file>, optional --digest <spawns digest>): the same
// level.test as the `rec` phase (8/8/8/8 slots 32, 15 s turn), armed first. Passes with 0 divergences.
async function phaseReplayOld() {
  const wsr = String(A.wsr || "").split("\\").join("/");
  check("replay-old: --wsr given and present", !!wsr && fs.existsSync(wsr), wsr);
  if (!wsr) return;
  const info = wsrInfo(wsr);
  fs.writeFileSync(`${OUT}/${TAG}-wsr-info.txt`, info.text);
  const ml = g.mark();
  await g.verb(`wormsign.replay arm ${wsr}`);
  await sleep(1500);
  const armLines = g.melange(ml, "replay|frozen|refus", 30);
  check("replay-old: armed (not refused)", armLines.some((x) => /replay armed/.test(x)) && !armLines.some((x) => /refus/.test(x)), armLines.slice(0, 6).join(" | ").slice(0, 400));
  const rc = String(A.counts || "8,8,8,8").split(",").map(Number);
  const st = await startTest(rc, { ...(A.slots === "16" ? {} : { slots: 32 }), scheme: REC_SCHEME });
  check("replay-old: the same level.test starts", !!st.p, { slots: st.r?.slots });
  let finLine = "", failLine = "";
  for (let i = 0; i < 200 && !finLine && !failLine; i++) {
    await sleep(3000);
    const ls2 = g.melange(ml, "replay finished|replay failed|DIVERGENCE|[Dd]iverged", 20);
    finLine = ls2.find((x) => /replay finished/.test(x)) || "";
    failLine = ls2.find((x) => /replay failed|DIVERGENCE|[Dd]iverged/.test(x)) || "";
  }
  const divLine = g.melange(ml, "REPLAY DIVERGENCE", 5)[0] || "";
  const divTick = Number((/DIVERGENCE at tick (\d+)/.exec(divLine) || [])[1]);
  const cm = /compared (\d+), matched (\d+)/.exec(finLine);
  REC.replayOld = { wsr, ticks: info.ticks, finLine: finLine.slice(0, 300), failLine: failLine.slice(0, 300), divLine: divLine.slice(0, 300), divTick };
  fs.writeFileSync(`${OUT}/${TAG}-replay-lines.log`, g.melange(ml, "teams. applied|spawns. report|w32. mode|mentat|Mentat|wormsign. replay", 400).join(String.fromCharCode(10)));
  note("replay-old", REC.replayOld);
  const lastOnly = !!divLine && divTick === info.ticks - 1 && cm && +cm[2] === +cm[1] - 1;
  check("replay-old: 0 divergences (compared == matched, or only the recording's last tick)", !!cm && +cm[1] > 1000 && (cm[1] === cm[2] || lastOnly), (finLine || failLine || "no finish line").slice(0, 300));
  await shot(`${TAG}-replay-old`);
}
// gt-regression: a plain no-AI 4-team match (--counts, default 4,4,4,4; the 16-slot default, no plugins but the test mods)
// for the hook census: the whole Melange.log is saved to OUT/<tag>-census.log and the Wormsign recording is kept.
async function phaseCensus() {
  const rc = String(A.counts || "4,4,4,4").split(",").map(Number);
  const m0 = g.mark();
  const { r, p } = await startTest(rc, { scheme: REC_SCHEME });
  check("census: level.test plays", !!p, { slots: r?.slots });
  if (!p) return;
  const want = Number(A.recTurns || 5);
  let t = null;
  for (let i = 0; i < 200; i++) { t = await turnNow(); if ((t?.i ?? 0) >= want) break; await sleep(3000); }
  check("census: turns played", (t?.i ?? 0) >= want, { turns: t?.i });
  if (A.t8check) {   // gt-regression: the 4-team patch set is byte-identical: `teams.t8` reports the live bytes' fnv next to #1077's
    const mt = g.mark();
    await g.verb("teams.t8");
    await sleep(1500);
    const sl = g.melange(mt, "t8. status", 3)[0] || "";
    fs.writeFileSync(`${OUT}/${TAG}-t8-status.log`, sl);
    const js = (() => { try { return JSON.parse(sl.slice(sl.indexOf("{"))); } catch { return null; } })();
    check("census: t8 bytesFnv == vanillaFnv in mode 4", !!js && js.bytesFnv === js.vanillaFnv && Number(js.mode) === 4, sl.slice(0, 400));
  }
  fs.copyFileSync(`C:/Users/Jamin/Desktop/WUMFix/testenv/${INST}/Melange/Melange.log`, `${OUT}/${TAG}-census.log`);
  const ap = g.melange(m0, "teams. applied|.w32.|patch set|PatchSet|fnv", 100);
  fs.writeFileSync(`${OUT}/${TAG}-census-teams-lines.log`, ap.join(String.fromCharCode(10)));
  note("census lines", ap.slice(0, 12));
  check("census: quit", await quitMatch(), "menu");
}
async function phaseRefuse() {
  const recf = String(A.from || `${OUT}/rec-last.json`);
  const rec = JSON.parse(fs.readFileSync(recf, "utf8"));
  const ml = g.mark();
  const ver = g.melange(null, "Melange \\d+\\.\\d+\\.\\d+ starting", 3);
  REC.refuseBuild = ver.slice(-1)[0];
  const lines = await g.verb(`wormsign.replay arm ${rec.wsr}`);
  await sleep(1500);
  const after = g.melange(ml, "replay|refus|worms-32|wormsign", 30);
  REC.refuse = { wsr: rec.wsr, verbLines: lines.slice(-5), lines: after.slice(0, 10) };
  note("refuse", REC.refuse);
  const all = [...lines, ...after].join("\n");
  check("refuse: the 0.19 build refuses the 32-worm recording, naming worms-32", /worms-32/.test(all) && !/replay armed:/.test(all), after.concat(lines).filter((l) => /replay|worms-32/.test(l)).slice(0, 4).join(" | ").slice(0, 400));
}

// ---- performance
function statsWindow(sec) {
  return new Promise((resolve) => {
    const out = [];
    let ws;
    try { ws = new WebSocket(O.socketUrl(g.url())); } catch (e) { resolve({ error: e.message, samples: out }); return; }
    const stop = setTimeout(() => { try { ws.close(); } catch { /* */ } resolve({ samples: out }); }, sec * 1000);
    ws.onopen = () => ws.send(JSON.stringify({ t: "hello", proto: O.PROTOCOL, build: "dev", client: "w32-local" }));
    ws.onmessage = (ev) => {
      let m; try { m = JSON.parse(String(ev.data)); } catch { return; }
      if (m.t === "welcome") ws.send(JSON.stringify({ t: "sub", ch: "stats" }));
      else if (m.t === "ev" && m.ch === "stats") { for (const d of m.b || [m.d]) out.push({ at: Date.now(), busyMsP50: d.busyMsP50, busyMsP95: d.busyMsP95, fps: d.fps, frames: d.frames }); }
    };
    ws.onerror = () => {};
    ws.onclose = () => { clearTimeout(stop); resolve({ samples: out }); };
  });
}
const med = (a) => { const b = a.filter((x) => typeof x === "number").sort((x, y) => x - y); return b.length ? b[Math.floor(b.length / 2)] : null; };
const pct = (a, q) => { const b = a.filter((x) => typeof x === "number").sort((x, y) => x - y); return b.length ? b[Math.min(b.length - 1, Math.floor(b.length * q))] : null; };
async function perfOne(counts) {
  const lbl = counts.join("/");
  const total = sum(counts);
  const mark = g.mark();
  const { r, p } = await startTest(counts, total > 16 ? { slots: 32 } : {});
  if (!p) return { lbl, error: "no match" };
  await waitPlay(90);
  await sleep(3000);
  const mi = await matchInfo();
  // one pose from the land box (the same map, so the same pose at 16 and 32): above the middle, looking down at it
  const cx = Number(A.camX ?? ((mi.min.x + mi.max.x) / 2)), cy = Number(A.camY ?? (mi.water + 40)), cz = Number(A.camZ ?? ((mi.min.z + mi.max.z) / 2));
  const pose = { pos: [cx, cy + 700, cz - 900], target: [cx, cy, cz], fov: 60, frames: 600 };
  const cam = setInterval(() => { g.call("render.camera", pose).catch(() => null); }, 7000);
  await g.call("render.camera", pose).catch((e) => note("camera", e.message));
  await sleep(1500);
  await shot(`${TAG}-perf-${counts.join("")}`, "render");
  const sw = await statsWindow(Number(A.perfSec || 60));
  clearInterval(cam);
  await g.call("render.camera", { clear: true }).catch(() => null);
  const S = sw.samples.filter((x) => x.frames > 0);
  const lines = g.melange(mark, "\\[spawns\\] (pass 1|report)|HANG|address space", 40);
  const solverMs = Number(((lines.join("\n").match(/\[spawns\] report \([^)]*\)[^\n]*?, ([\d.]+) ms;/) || [])[1]) || NaN);
  const res = { lbl, samples: S.length, busyP50: med(S.map((x) => x.busyMsP50)), busyP95: med(S.map((x) => x.busyMsP95)), busyP95max: pct(S.map((x) => x.busyMsP95), 0.95),
    fps: med(S.map((x) => x.fps)), solverMs, hangs: lines.filter((l) => /HANG/.test(l)).length, land: mi && { min: mi.min, max: mi.max }, addressSpace: addrSpace() };
  note("perf", res);
  fs.writeFileSync(`${OUT}/${TAG}-perf-${counts.join("")}.json`, JSON.stringify({ res, samples: sw.samples, lines }, null, 1));
  return res;
}
async function phasePerf() {
  const order = String(A.perfOrder || "16,32").split(",");
  REC.perf = [];
  for (const k of order) REC.perf.push(await perfOne(k === "32" ? [8, 8, 8, 8] : [4, 4, 4, 4]));
  const p16 = REC.perf.filter((x) => x.lbl === "4/4/4/4" && x.samples), p32 = REC.perf.filter((x) => x.lbl === "8/8/8/8" && x.samples);
  const b16 = med(p16.map((x) => x.busyP95)), b32 = med(p32.map((x) => x.busyP95));
  check("perf: busy p95 at 32 <= 1.3x the 16 baseline", b16 > 0 && b32 > 0 && b32 <= 1.3 * b16, { p95_16: b16, p95_32: b32, ratio: b16 ? +(b32 / b16).toFixed(3) : null, runs: REC.perf.map((x) => ({ lbl: x.lbl, p50: x.busyP50, p95: x.busyP95, fps: x.fps, n: x.samples })) });
  check("perf: no HANG line", REC.perf.every((x) => x.hangs === 0), REC.perf.map((x) => x.hangs));
  check("perf: solver < 300 ms at 32", p32.every((x) => x.solverMs < 300), REC.perf.map((x) => ({ lbl: x.lbl, solverMs: x.solverMs })));
}

// ---- rounds and the results screen
/** Drowns every worm of the teams other than the active one: placed 40 under the water, far from land. */
async function drownOthers() {
  const mi = await matchInfo();
  const t = await turnNow();
  const ws = (await worms()).filter((w) => w.a && w.t !== t.team);
  let k = 0;
  for (const w of ws) {
    await g.call("level.test.placeWorm", { worm: w.s, pos: [mi.max.x - 5 - (k % 4) * 15, mi.water - 40, mi.min.z + 30 + Math.floor(k / 4) * 25] });
    k++;
    await sleep(150);
  }
  note("drowned", { team: t.team, n: ws.length, slots: ws.map((w) => w.s) });
  return { team: t.team, n: ws.length };
}
/**
 * 21 kills in one turn: 7 worms of each team other than the active one drown (one of each stays, so nothing is decided).
 * Vanilla's kill-comment switch (0x5e2a40) has cases 1..15 only; 16+ took its default (ASSERT 1402, then a NULL read).
 */
async function phaseMasskill() {
  const counts = [8, 8, 8, 8];
  const mark = g.mark();
  const { r, p } = await startTest(counts, { slots: 32 });
  check("masskill: level.test 8/8/8/8 slots 32 playing", r?.slots === 32 && !!p, { slots: r?.slots });
  if (!p) return;
  const t = await waitPlay(90);
  const mi = await matchInfo();
  const ws = (await worms()).filter((w) => w.a && w.t !== t.team);
  const victims = [];
  for (const team of [0, 1, 2, 3].filter((x) => x !== t.team)) victims.push(...ws.filter((w) => w.t === team).slice(0, 7));
  let k = 0;
  for (const w of victims) {
    await g.call("level.test.placeWorm", { worm: w.s, pos: [mi.max.x - 5 - (k % 4) * 15, mi.water - 40, mi.min.z + 30 + Math.floor(k / 4) * 25] });
    k++;
    await sleep(150);
  }
  note("masskill victims", victims.map((w) => w.s));
  await sleep(6000);
  const alive1 = await aliveByTeam();
  try { await g.call("level.test.endTurn", {}); } catch { /* */ }
  const next = await waitPlay(90, t.i);
  await sleep(3000);
  const st = await g.w32();
  const errs = assertLines(mark);
  const c1402 = errs.filter((l) => /CommentService\.cpp/.test(l) && /1402|1405/.test(l));
  const queue = errs.filter((l) => /kuMaxAssert/.test(l)).length;
  REC.masskill = { activeTeam: t.team, killed: victims.length, alive: alive1, next, mode: st?.mode, asserts: errs.length, c1402: c1402.length, queueAsserts: queue };
  check("masskill: 21 kills in one turn, the next turn plays, no crash", victims.length === 21 && sum(alive1) === 11 && !!next && !!st, REC.masskill);
  check("masskill: no kill-comment default (CommentService.cpp:1402/1405)", c1402.length === 0, { c1402: c1402.slice(0, 2), queueAsserts: queue });
  check("masskill: no crash/actor/kMaxWorms line", !errs.some((l) => /CRASH|Unhandled|kMaxWorms|m_nFreeActorListIndex|EXHAUSTED/.test(l)), { asserts: errs.length, kinds: [...new Set(errs.map((l) => l.replace(/^.*ASSERT/, "ASSERT").slice(0, 80)))].slice(0, 5) });
  await shot(`${TAG}-masskill`);
}
async function aliveByTeam() { const ws = await worms(); const a = [0, 0, 0, 0]; for (const w of ws) if (w.a) a[w.t]++; return a; }
async function phaseRounds() {
  const counts = [8, 8, 8, 8];
  const mark = g.mark();
  const { r, p } = await startTest(counts, { slots: 32, scheme: { name: "w32rounds", fields: { Wins: 2 } } });
  check("rounds: level.test 8/8/8/8 slots 32, Wins 2 playing", r?.slots === 32 && !!p, { slots: r?.slots, scheme: r?.scheme });
  if (!p) return;
  const t1 = await waitPlay(90);
  const rep1 = await spawnsReport();
  REC.round1 = { turn: t1, report: rep1 && { active: rep1.active, unsolved: rep1.unsolved, digest: rep1.digest }, applied: await g.call("level.test.applied", {}).catch(() => null) };
  const d = await drownOthers();
  await sleep(6000);
  REC.round1.alive = await aliveByTeam();
  note("round 1 alive after drowning", REC.round1.alive);
  try { await g.call("level.test.endTurn", {}); } catch { /* */ }
  // round 2: a new deal (all 32 alive again)
  let round2 = null;
  const t0 = Date.now();
  let lastScene = null;
  while (Date.now() - t0 < 5 * 60000) {
    await sleep(3000);
    const sc = await inMatch();
    if (JSON.stringify(sc) !== JSON.stringify(lastScene)) { note("scene", sc); lastScene = sc; }
    if (sc && sc[0] === "match") {
      const a = await aliveByTeam();
      if (sum(a) === 32 && a.every((x) => x === 8)) { round2 = { alive: a, at: Date.now() - t0 }; break; }
    }
    if (Date.now() - t0 > 40000 && Date.now() - t0 < 44000) await shot(`${TAG}-round-break`);
  }
  check("rounds: round 1 decided by the drowning, round 2 starts with 32 living worms", !!round2 && d.n === 24, { drowned: d, round1Alive: REC.round1.alive, round2 });
  if (!round2) return;
  await waitPlay(90);
  await sleep(3000);
  const s = await g.w32();
  const c = await spawnsCheck(counts);
  const rep2 = await spawnsReport();
  REC.round2 = { status: brief(s), checker: { ok: c?.ok, worms: c?.worms, slots: c?.slots, codes: codes(c) }, report: rep2 && { active: rep2.active, unsolved: rep2.unsolved, digest: rep2.digest } };
  check("rounds: round 2 mode 32, 32 active, checker 0 invalid of 32", s?.mode === 32 && s?.active === 32 && c?.ok === true && c?.worms === 32, REC.round2);
  await shot(`${TAG}-round2`);
  REC.roundLines = g.melange(mark, "\\[w32\\] (mode|stats rows)|\\[teams\\]|\\[spawns\\] (pass|report)|\\[rules\\]", 80);
  const errs = assertLines(mark);
  check("rounds: no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
}
function saveState() {
  const dir = "C:/Program Files (x86)/Steam/userdata";
  const out = {};
  for (const u of fs.readdirSync(dir)) {
    const f = `${dir}/${u}/70600/remote/SaveGame.xom`;
    if (fs.existsSync(f)) { const b = fs.readFileSync(f); out[f] = { sha256: crypto.createHash("sha256").update(b).digest("hex"), size: b.length, mtime: fs.statSync(f).mtime.toISOString() }; }
  }
  return out;
}
async function phaseResults() {
  const counts = [8, 8, 8, 8];
  const before = REC.saveBefore || saveState();
  const sandbox = `${DESKTOP}/WUMFix/testenv/${INST}/Melange/save/SaveGame.xom`;
  const sbBefore = fs.existsSync(sandbox) ? fs.statSync(sandbox).mtime.toISOString() : null;
  const mark = g.mark();
  const { r, p } = await startTest(counts, { slots: 32, scheme: { name: "w32results", fields: { Wins: 1 } } });
  check("results: level.test 8/8/8/8 slots 32, Wins 1 playing", r?.slots === 32 && !!p, { slots: r?.slots, scheme: r?.scheme });
  if (!p) return;
  await waitPlay(90);
  await sleep(2000);
  const d = await drownOthers();
  await sleep(6000);
  try { await g.call("level.test.endTurn", {}); } catch { /* */ }
  const t0 = Date.now();
  let left = null, shots = 0;
  while (Date.now() - t0 < 4 * 60000) {
    await sleep(4000);
    const sc = await inMatch();
    const lines = g.melange(mark, "\\[w32\\] stats rows|GameOver|results|Results|RoundStats|MatchStats|ASSERT", 60);
    if (!left && sc && !sc[1]) { left = { scene: sc, at: Date.now() - t0 }; note("left the match", left); }
    if (Date.now() - t0 > 20000 && shots < 3) { await shot(`${TAG}-results-${shots}`); await shot(`${TAG}-results-doc-${shots}`, "docshot"); shots++; }
    if (shots >= 3) break;
    if (lines.length) note("results lines", lines.slice(-3));
  }
  const errs = assertLines(mark);
  REC.resultsAsserts = errs;
  REC.resultsLines = g.melange(mark, "\\[w32\\]|stats|Stats|GameOver", 120);
  const s = await g.w32();
  REC.resultsStatus = brief(s);
  const sbAfter = fs.existsSync(sandbox) ? fs.statSync(sandbox).mtime.toISOString() : null;
  REC.sandboxSave = { before: sbBefore, after: sbAfter };
  check("results: the match ran to its end (24 drowned)", d.n === 24, { drowned: d, left });
  check("results: no crash, no fatal assert on the way to and on the results screen", fatal(errs).length === 0 && !!s, { asserts: errs.length, fatal: fatal(errs).slice(0, 4), first: errs.slice(0, 4) });
  check("results: stats rows were 32 in this match", REC.resultsLines.some((l) => /stats rows.*32/.test(l)), REC.resultsLines.filter((l) => /stats rows/.test(l)).slice(0, 4));
  REC.saveAfter = saveState();
  check("results: the real Steam save is untouched (the sandbox took the write)", JSON.stringify(before) === JSON.stringify(REC.saveAfter), { before, after: REC.saveAfter, sandbox: REC.sandboxSave });
}

// ------------------------------------------------------------------------------------------------------------ main
const RUN = { masskill: phaseMasskill, listing: phaseListing, bubble: phaseBubble, calib: phaseCalib, rotation: phaseRotation, stress: phaseStress, mixed: phaseMixed, rec: phaseRec, "replay-old": phaseReplayOld, census: phaseCensus, refuse: phaseRefuse, perf: phasePerf, rounds: phaseRounds, results: phaseResults };
// `rounds` and `results` can end a match (rd2 did: a level.test Quick Game ignores Wins and ended after round 1): the
// owner allowed one guarded results-screen run (2026-12-02), spent by gt-w32-local rd2. Both need --mayEnd now.
if (PHASES.some((p) => p === "rounds" || p === "results") && !A.mayEnd) { console.error("rounds/results can reach the results screen: pass --mayEnd only with the owner's leave (see the header)"); process.exit(2); }
for (const ph of PHASES) if (!RUN[ph]) { console.error(`unknown phase ${ph}; phases: ${Object.keys(RUN).join(", ")}`); process.exit(2); }
const GUARDS = PHASES.includes("results") || PHASES.includes("rounds") ? "on,matchStarted,allowKills,allowEnd" : PHASES.some((p) => ["stress", "bubble", "mixed", "masskill"].includes(p)) ? "on,matchStarted,allowKills" : "on,matchStarted";
try {
  if (PHASES.includes("results")) { REC.saveBefore = saveState(); note("save before", REC.saveBefore); fs.writeFileSync(`${OUT}/${TAG}-save-before.json`, JSON.stringify(REC.saveBefore, null, 1)); }
  await takeLease(`gt-w32-local ${PHASES.join(",")}`, GUARDS);
  for (const ph of PHASES) {
    note("=== phase", ph);
    try { await RUN[ph](); } catch (e) { note("phase failed", ph, e.stack || e.message); check(`${ph}: ran to the end`, false, e.message); }
  }
  REC.asserts = assertLines(REC.mark0);
  REC.w32End = brief(await g.w32());
  note("all asserts in the lease", REC.asserts.length, "fatal", fatal(REC.asserts).length);
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
  check("scenario ran to the end", false, e.message);
} finally {
  await endLease();
  if (REC.saveBefore) { REC.saveAfterRelease = saveState(); REC.saveUntouched = JSON.stringify(REC.saveBefore) === JSON.stringify(REC.saveAfterRelease); note("save after release untouched:", REC.saveUntouched); }
  fs.writeFileSync(`${OUT}/${TAG}.json`, JSON.stringify(REC, null, 1));
  note("done", TAG, Object.entries(REC.checks).map(([k, v]) => `${k}:${v.pass ? "PASS" : "FAIL"}`).join(", "));
}
