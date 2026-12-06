// w32-merge.mjs: the integration smoke of Melange 0.20's 32-worm layers after the w32 branches were merged into
// release-0.20.0 (task w32-merge). One solo lease (W by default) with va-probe, va-spawns (the 32-slot checker) and
// va-kit, two Erg Test Quick Games (level.test, human teams) on DinerMight, quit between them with level.test.quit:
//
//   1. 8/8/8/8 with slots 32 (safe spawns): teams.w32 ready, mode 32, 32 active (mask ffffffff), the checker counts 32
//      worms and finds 0 invalid, a few turns, no kMaxWorms / m_nFreeActorListIndex / CommentService assert; the actor
//      free ids and the task/pool budgets at start and end; after the quit: mode 16, Active 16..31 cleared
//   2. 4/4/4/4 without slots (engine spawns): mode 16, 16 active, a few turns, no fatal assert
//
// A match never reaches its results screen: the lease is released after the last check.
//
//   node w32-merge.mjs [smoke] [--build <dist>] [--inst W] [--tag <name>] [--out <dir>] [--turns N] [--minutes N]
//
// Default build: melange-wt-020/dist-va-w32 (pt build --out va-w32). pt is the integration worktree's.
import fs from "node:fs";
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
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const PHASE = String(A._[0] || "smoke").toLowerCase();
const TAG = String(A.tag || PHASE);
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-merge`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${TAG}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const INST = String(A.inst || "W");
const BUILD = String(A.build || `${WT}/dist-va-w32`);
const MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
};
const REC = { phase: PHASE, tag: TAG, inst: INST, build: BUILD, checks: {} };
const check = (name, pass, detail) => {
  REC.checks[name] = { pass: !!pass, detail };
  note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${typeof detail === "string" ? detail : JSON.stringify(detail)}`.slice(0, 700));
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
  x.spawns = (code) => ev("mod", code, "va-spawns");
  x.mark = () => G.takeMark(cfg, inst, info);
  x.melange = (since, grep, limit = 600) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines.map((l) => G.logMsg(l));
  /** [w32] status {...} through the automation verb */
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
    const r = pt(["lease", "--inst", INST, "--guards", A.guards || "on,matchStarted", "--max-minutes", String(A.minutes || 30), "--agent", "w32-merge", "--purpose", purpose, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L, purpose);
  REC.lease = L;
  const mods = Object.entries(MODS).map(([k, v]) => `${k}=${v}`).join(",");
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", Object.keys(MODS).join(","), "--exempt", "va-probe,va-spawns",
    "--ini", `Rules.Dir=Melange/rules-w32-merge-${TAG}`, "--ini", "Erg.ProjectsDir=Melange/erg-w32-merge", "--ini", "Testing.Enabled=1"]);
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
  try { await g.call("level.test.quit", {}); } catch { /* */ }
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", `w32-merge-${TAG}`, "--worktree", WT], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", L], 240);
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", r.save?.changed ?? r.restored?.save?.changed ?? r.lease?.restored?.save?.changed);
  REC.release = { ok: r.ok, save: r.save ?? r.restored?.save ?? r.lease?.restored?.save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(REC.checks).flatMap(([k, v]) => ["--check", `${k.replace(/[=]/g, "-")}=${v.pass ? "pass" : "fail"}:${String(typeof v.detail === "string" ? v.detail : JSON.stringify(v.detail)).slice(0, 200).replace(/[\r\n]/g, " ")}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-merge-${TAG}`, ...checks, "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  REC.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, L)}/verdict.json` };
  L = null;
}

async function probe() { try { return (await g.call("level.test.probe", {}))?.probe || null; } catch (e) { note("probe", e.message); return null; } }
async function quitMatch() {
  try { await g.call("level.test.quit", {}); } catch { /* none playing */ }
  for (let i = 0; i < 40; i++) {
    await sleep(1000);
    try { const s = await g.lua("return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); if (s[0] === "menu" && !s[1]) return true; } catch { /* */ }
  }
  return false;
}
async function startTest(counts, extra = {}) {
  await quitMatch();
  pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  const body = { base: A.map || "Multi.DinerMight", teams: counts.map((n) => ({ human: true, worms: n })), spawns: "safe", ...extra };
  const r = await g.call("level.test", body, 30000);
  note("level.test", JSON.stringify(r).slice(0, 400));
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = await probe(); if (p?.playing) return { r, p }; }
  return { r, p: null };
}
async function turnNow() {
  try { return await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m.turnsStarted,team=t.team,worm=t.worm,phase=t.phase})"); }
  catch (e) { note("turn read", e.message); return null; }
}
const assertLines = (mark) => g.melange(mark, "ASSERT|[Aa]ssert|kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|Unhandled|exception|HANG", 300);
const fatal = (lines) => lines.filter((l) => /kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|EXHAUSTED|Unhandled|exception/.test(l));
async function shot(label) {
  const r = pt(["grab", "--lease", L, "--inst", INST, "--label", `w32-merge-${label}`], 90);
  note("shot", label, r.file || r.error || JSON.stringify(r).slice(0, 200));
  return r.file || null;
}
async function turns(want) {
  const seen = [];
  let last = null, sentFor = null, sentAt = 0, seenAt = Date.now();
  const t0 = Date.now();
  while (Date.now() - t0 < Number(A.tmin || 8) * 60000) {
    const t = await turnNow();
    if (t && t.i !== last && t.phase !== "between") {
      const st = await g.w32();
      last = t.i; seenAt = Date.now();
      const row = { i: t.i, team: t.team, phase: t.phase, activeWorm: st?.activeWorm, active: st?.active, mode: st?.mode, actorsFree: st?.actors?.free };
      seen.push(row);
      note("turn", row);
      if (seen.length >= want) break;
    }
    const stale = Date.now() - seenAt > 25000;
    if (t && (t.phase === "play" || stale) && (sentFor !== t.i || Date.now() - sentAt > 15000)) {
      try { await g.call("level.test.endTurn", {}); sentFor = t.i; sentAt = Date.now(); } catch (e) { note("endTurn", e.message); }
    }
    await sleep(1200);
  }
  return seen;
}
async function spawnsCheck(counts) {
  for (let i = 0; i < 20; i++) {
    try {
      const c = await g.spawns(`return wum.json.encode(SPAWNS.check({expect={${counts.join(",")}}}))`);
      if (c && typeof c === "object" && typeof c.ok === "boolean" && !c.pending) return c;
    } catch (e) { note("checker", e.message); }
    await sleep(800);
  }
  return null;
}
// the checker's problems: a Lua array (an empty one encodes as {})
const probs = (c) => (Array.isArray(c?.problems) ? c.problems.slice(0, 4) : []);
const brief = (s) => s && { ready: s.ready, mode: s.mode, fnv: s.fnv, sites: s.sites, active: s.active, activeMask: s.activeMask, active16plus: s.active16plus,
  actors: s.actors && { cap: s.actors.cap, free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows },
  budgets: s.budgets && { live: s.budgets.live, matchPeak: s.budgets.matchPeak, beyondVanilla: s.budgets.beyondVanilla, doubles: s.budgets.doubles, walkGuards: s.budgets.walkGuards, statsRows: s.budgets.statsRows } };

async function smoke() {
  await takeLease("w32-merge smoke: 8/8/8/8 slots 32, then 4/4/4/4 without slots");
  const boot = await g.w32();
  REC.statusBoot = boot;
  note("status boot", brief(boot));
  check("ready at boot", boot?.ready === true && boot?.handles === 48 && boot?.mode === 16 && boot?.actors?.cap === 125, brief(boot));

  // 1. 8/8/8/8 with slots 32
  let mark = g.mark();
  let { r, p } = await startTest([8, 8, 8, 8], { slots: 32 });
  check("32: level.test slots 32 playing", r?.slots === 32 && !!p, { slots: r?.slots, planned: r?.plannedWorms, playing: !!p });
  if (p) {
    await sleep(4000);
    const s0 = await g.w32();
    REC.status32Start = s0;
    check("32: ready, mode 32, 32 active", s0?.ready === true && s0?.mode === 32 && s0?.active === 32 && s0?.activeMask === "ffffffff", brief(s0));
    REC.lines32 = g.melange(mark, "\\[w32\\]|\\[teams\\]|\\[spawns\\] pass|late switch", 80);
    check("32: no late switch", !REC.lines32.some((l) => /late switch/.test(l)), REC.lines32.filter((l) => /w32/.test(l)).slice(0, 6).join(" | "));
    REC.checker32 = await spawnsCheck([8, 8, 8, 8]);
    note("checker", JSON.stringify(REC.checker32).slice(0, 600));
    check("32: checker 32 worms, 0 invalid", REC.checker32?.ok === true && REC.checker32?.worms === 32 && REC.checker32?.slots === 32,
      { ok: REC.checker32?.ok, worms: REC.checker32?.worms, slots: REC.checker32?.slots, counts: REC.checker32?.counts, problems: probs(REC.checker32) });
    await shot(`${TAG}-32-start`);
    REC.turns32 = await turns(Number(A.turns || 6));
    check("32: turns go on", REC.turns32.length >= Number(A.turns || 6), { turns: REC.turns32.length, workers: REC.turns32.map((x) => x.activeWorm) });
    const s1 = await g.w32();
    REC.status32End = s1;
    note("status 32 end", brief(s1));
    const errs = assertLines(mark);
    REC.asserts32 = errs;
    check("32: no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4), first: errs.slice(0, 3) });
    check("32: actors and budgets sane", s1?.actors?.overflows === 0 && (s1?.budgets ? s1.budgets.doubles === 0 && s1.budgets.walkGuards === 0 : true),
      { actors: brief(s1)?.actors, budgets: brief(s1)?.budgets });
  }
  const q = await quitMatch();
  await sleep(2500);
  const sq = await g.w32();
  REC.statusQuit = sq;
  check("quit: mode 16, Active 16..31 cleared", q && sq?.mode === 16 && sq?.active16plus === 0, { mode: sq?.mode, active16plus: sq?.active16plus, switches: sq?.switches });

  // 2. 4/4/4/4 without slots
  mark = g.mark();
  ({ r, p } = await startTest([4, 4, 4, 4], { spawns: "engine" }));
  check("16: level.test 4x4 playing, no slots", !!p && (r?.slots === undefined || r?.slots === 16), { slots: r?.slots, planned: r?.plannedWorms, playing: !!p });
  if (p) {
    await sleep(4000);
    const s = await g.w32();
    REC.status16 = s;
    check("16: mode 16, 16 active", s?.mode === 16 && s?.active === 16 && s?.active16plus === 0, brief(s));
    REC.lines16 = g.melange(mark, "\\[teams\\]|\\[rules\\]|\\[w32\\]", 80);
    REC.checker16 = await spawnsCheck([4, 4, 4, 4]);
    check("16: checker 16 worms (slots 16)", REC.checker16?.worms === 16 && REC.checker16?.slots === 16,
      { ok: REC.checker16?.ok, worms: REC.checker16?.worms, slots: REC.checker16?.slots, problems: probs(REC.checker16) });
    REC.turns16 = await turns(3);
    const errs = assertLines(mark);
    REC.asserts16 = errs;
    check("16: no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4), first: errs.slice(0, 3) });
    await shot(`${TAG}-16`);
  }
}

try {
  if (PHASE === "smoke") await smoke();
  else throw new Error(`unknown phase ${PHASE}`);
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
  check("scenario ran to the end", false, e.message);
} finally {
  await endLease();
  fs.writeFileSync(`${OUT}/${TAG}.json`, JSON.stringify(REC, null, 1));
  note("done", TAG, Object.entries(REC.checks).map(([k, v]) => `${k}:${v.pass ? "PASS" : "FAIL"}`).join(", "));
}
