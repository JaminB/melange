// w32-modes.mjs: the game modes and cramped maps at 32 worms (task gt-w32-modes; MASTER 8 tests 4, 5 and 6). Every run is
// an Erg Test Quick Game (level.test, 4 human teams of 8, `slots: 32`) from one solo lease (W by default) with va-probe,
// va-spawns (the 32-slot checker), va-kit and foldspace; the sandtide and kanly phases add their plugins on a lease of
// their own. Phases, comma-separated (phases of one plugin set share a lease; a lease is renewed after --leaseMin):
//
//   cramped     4x8 engine then safe on NoRoomForError, WindyWizard, CrateEscape and foldspace's Caldera (`--maps` to
//               pick): the engine baseline's invalid count; safe: checker 0 invalid and 0 unsolved, or L6 with the solver's
//               candidate counts (a map limit; DinerMight and Caldera get no such exception). The RAND SPAWN VOLUME maps
//               (the MultiMode templates) are the game's random landscapes, which a Test cannot load (see destruction):
//               the destruction and statue runs are those maps (their report's per-team boxes)
//   mines       4x8 on DinerMight with the scheme's MineFactoryOn (stdvs makes the game's random factory, no Erg launch):
//               level.test.fireFactory runs the vanilla PlaceMines (0x5d05c0); each mine appears at the factory's radius
//               from the target it drew, so the worms at that radius are the targets: one must be in slot 16+
//   ergspots    32 spots on DinerMight from base 4x8 safe Tests (no problem, no prop, 45 apart) and the ground under the
//               bad knots (the engine's land sweep)
//   ergbuild    erg-mcp builds w32k32 (32 WORM knots, mode knots), w32t32 (the same, mode teams) and w32bad32 (knots,
//               with slot 17 inside solid, 20 over the water, 22 on 21's point, 26 past the land, 28 150 over its ground
//               and 31 on the edge of a 1-unit pole)
//   ergknots    each level at 4x8, engine and safe: every worm on its own knot (WORMi = slot i; teams: WORM(8t+p));
//               the bad level: engine flags the bad knots, safe moves 17, 20, 22, 26 and 31, keeps 28, 0 invalid
//   ergold      Caldera (16 WORM knots, published with the 0.19 chunk) twice at 4x8 safe: 0 invalid, the knot worms in
//               the same places both times
//   survivor    Multi.StormTheCastle.S (the Survivor list): one active worm a team (slots 0, 8, 16, 24); team 2's active
//               worm (slot 16) drowned in team 0's play phase: Survivor respawns slot 17; no Lua error
//   destruction MultiplayerDestruction through the game's own Versus route (its levels are random landscapes, which a
//               Test's Quick Game cannot load): rules teams {8, slots 32, safe}, 4 human teams; a team that is not playing
//               (3, or 2) has its land made "not enough" (IsEnoughLandRemaining in the script's environment), and the next
//               DoOncePerTurnFunctions must unspawn all its worms (slots 16+); then the pause menu's Quit
//   statue      StatueDefend the same way: the team's statue count set to 0 (g_TeamStatues)
//   loadcheck   --keys k1,k2 --counts 4,4 [--slots 16|32]: does a level load through level.test (a crash control)
//   wormpot     DinerMight (stdvs,wormpot) 4x8: OneShotOneKill (every worm's Energy 1, 0..31), EnergyOrEnemy (every
//               worm's PoisonRate, 0..31), SpecialistWorms (SetSpecialistTeam(8, t) for the 4 teams through the clamp, no
//               error, turns go on). A Quick Game keeps the reels at "Nothing", so the start path is tried and the script
//               path (stdvs' own SetWormpotModes in the running match) judges; see phaseWormpot
//   sandtide    Sandtide 1.1.1 (a staged copy with teamClockMs 20000, lineHeight 500) on the Sandworms style at 4x8:
//               team 2's worms parked below the line, its glass runs out in its turn, the curse takes slots 16..23; on
//               its next turn the active cursed worm breaks out (JUMP, JUMP): freed; the Sandtide.State message lists
//               the slot 16+ as freed and cursed
//   kanly       Kanly (Steam Mods) on its style at 4x8: starts, 4 turns, no Lua error
//
//   node w32-modes.mjs <phases> [--build <dist>] [--inst W] [--tag T] [--out D] [--leaseMin 24] [--maps k1,k2]
//
// Default build: melange-wt-020/dist-va-w32. A match never reaches its results screen; the lease is released after the
// last check. Every run counts the new ASSERT lines and fails on kMaxWorms, m_nFreeActorListIndex or CommentService.
import fs from "node:fs";
import path from "node:path";
import { spawn, spawnSync } from "node:child_process";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";

const DESKTOP = "C:/Users/Jamin/Desktop";
const WT = `${DESKTOP}/melange-wt-020`;
const PT = `${WT}/tools/playtest/pt.mjs`;
const NODE = process.execPath;
const STEAM_MODS = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods";
const argv = process.argv.slice(2);
const A = { _: [] };
for (let i = 0; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] !== undefined && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const PHASES = String(A._[0] || "").toLowerCase().split(",").filter(Boolean);
const TAG = String(A.tag || PHASES.join("-"));
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-modes`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${TAG}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const INST = String(A.inst || "W");
const BUILD = String(A.build || `${WT}/dist-va-w32`);
const LEASE_MIN = Number(A.leaseMin || 24);
const SHOT = "w32-gtmodes-";   // shot labels: va-<lease>-<inst>-<label> is capped at 64 characters
const COUNTS = [8, 8, 8, 8];
const ERG_MCP = `${WT}/tools/erg-mcp/dist/erg-mcp.mjs`;
const SANDTIDE_SRC = String(A.sandtide || `${DESKTOP}/melange-plugins-sandtide-111/plugins/sandtide`);
const STAGE = `${OUT}/stage`;
const BASE_MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
  foldspace: `${STEAM_MODS}/foldspace`,
};
const SETS = {
  vanilla: {},
  sandtide: { sandtide: `${STAGE}/sandtide`, kindjal: `${STEAM_MODS}/kindjal` },
  kanly: { kanly: `${STEAM_MODS}/kanly` },
};
const REC = { phases: PHASES, tag: TAG, inst: INST, build: BUILD, leases: [], checks: {}, runs: [], shots: [] };
const arr = (x) => (Array.isArray(x) ? x : []);   // an empty Lua table encodes as {}
const sum = (a) => a.reduce((x, y) => x + y, 0);
const save = () => fs.writeFileSync(`${OUT}/${TAG}.json`, JSON.stringify(REC, null, 1));

function pt(args, timeoutSec = 300) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}

// ------------------------------------------------------------------------------------------------- game connection
let L = null, g = null, leaseAt = 0, leaseSet = null, runDir = null, leaseRec = null;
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
  x.match = (code) => ev("match", code);
  x.spawns = (code) => ev("mod", code, "va-spawns");
  x.mark = () => G.takeMark(cfg, inst, info);
  x.melange = (since, grep, limit = 800) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines.map((l) => G.logMsg(l));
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

const check = (name, pass, detail) => {
  const d = typeof detail === "string" ? detail : JSON.stringify(detail) ?? "";
  REC.checks[name] = { pass: !!pass, detail: d.slice(0, 1500), lease: L };
  leaseRec?.checks.push({ name, pass: !!pass, detail: d.replace(/[\r\n]+/g, " ").slice(0, 200) });
  note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${d}`.slice(0, 1000));
  save();
  return !!pass;
};

function freeGB() { const sf = fs.statfsSync("C:/"); return Math.round((sf.bavail * sf.bsize) / 1e9); }

async function takeLease(set, purpose) {
  const free = freeGB();
  if (free < 15) throw new Error(`C: has ${free} GB free (< 15): stopped before a lease`);
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", INST, "--guards", "on,matchStarted", "--max-minutes", String(A.minutes || 30), "--agent", "w32-gt-w32-modes", "--purpose", purpose, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  leaseAt = Date.now();
  leaseSet = set;
  leaseRec = { id: L, set, purpose, checks: [], diskGB: free };
  REC.leases.push(leaseRec);
  note("lease", L, set, purpose);
  const mods = { ...BASE_MODS, ...SETS[set] };
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", Object.entries(mods).map(([k, v]) => `${k}=${v}`).join(","), "--only", Object.keys(mods).join(","),
    "--exempt", "va-probe,va-spawns,va-kit", "--ini", `Rules.Dir=Melange/rules-w32-gtmodes-${TAG}-${REC.leases.length}`, "--ini", "Erg.ProjectsDir=Melange/erg-w32-gtmodes", "--ini", "Testing.Enabled=1", "--ini", "M6Test.Enabled=1"]);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  leaseRec.deploy = { version: dep.build?.version, sha: String(dep.build?.sha256 || "").slice(0, 16), plugins: Object.keys(mods) };
  note("deploy", leaseRec.deploy);
  const la = pt(["launch", "--lease", L, "--inst", INST]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 400)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST], 200);
  if (!bo.ok) note("boot flow said", JSON.stringify(bo).slice(0, 300));
  g = gameOf(L, INST);
  await g.connect();
  runDir = E.runDir(cfg, L);
  leaseRec.mark0 = g.mark();
  leaseRec.w32Boot = brief(await g.w32());
  note("w32 at boot", leaseRec.w32Boot);
  save();
}

async function endLease() {
  if (!L) return;
  leaseRec.ended = leaseEnded();
  if (!leaseRec.ended) try { leaseRec.asserts = assertLines(leaseRec.mark0).length; leaseRec.fatal = fatal(assertLines(leaseRec.mark0)).slice(0, 6); leaseRec.w32End = brief(await g.w32()); } catch (e) { note("end status", e.message); }
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", `w32-modes-${TAG}`, "--worktree", WT], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", L], 240);
  const sv = r.save ?? r.restored?.save ?? r.lease?.restored?.save;
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", sv?.changed);
  leaseRec.release = { ok: r.ok, save: sv, endReason: r.endReason || r.lease?.endReason };
  const checks = leaseRec.checks.flatMap((c) => ["--check", `${c.name.replace(/[=]/g, "-")}=${c.pass ? "pass" : "fail"}:${c.detail}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-modes-${TAG}`, ...checks, "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  leaseRec.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, L)}/verdict.json` };
  L = null; g = null; leaseSet = null; leaseRec = null;
  save();
}
async function ensure(set, purpose) {
  if (L && leaseEnded()) { note("lease", L, "ended under us: verdict, then a new one"); await endLease(); }
  if (L && (leaseSet !== set || Date.now() - leaseAt > LEASE_MIN * 60000)) await endLease();
  if (!L) await takeLease(set, purpose);
}
/** allowKills off: the match is quit first (a side of Survivor or an eliminated team would trip the worms guard). */
async function killsOff() {
  if (!L) return;
  const sc = await inMatch();
  if (sc && sc[1]) { if (!(await quitMatch())) await quitMenu(); }
  guards("allowKills=false");
}
function guards(spec) { const r = pt(["guards", "--lease", L, "--set", spec], 60); note("guards", spec, r.ok ? JSON.stringify(r.guards) : r.error); return r.ok; }

// ------------------------------------------------------------------------------------------------------- helpers
const brief = (s) => s && { ready: s.ready, mode: s.mode, active: s.active, activeMask: s.activeMask, activeWorm: s.activeWorm,
  actors: s.actors && { cap: s.actors.cap, free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows },
  budgets: s.budgets && { doubles: s.budgets.doubles, walkGuards: s.budgets.walkGuards, statsRows: s.budgets.statsRows } };
const SCAN = "ASSERT|[Aa]ssert|kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|actors EXHAUSTED|\\[w32\\] pool|task table EXHAUSTED|Unhandled|exception|CRASH|HANG|address space low";
const FATAL = /kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|actors EXHAUSTED|EXHAUSTED|Unhandled|exception|CRASH/;
const assertLines = (mark) => g.melange(mark, SCAN, 600);
const fatal = (lines) => lines.filter((l) => FATAL.test(l));
/** Lua error lines since mark: script errors, tracebacks, a mod's error, the strict loader. */
function luaErrors(mark) {
  const lines = g.melange(mark, "error|traceback|attempt to|FAIL|ACCESS DENIED", 2000);
  return lines.filter((l) => /traceback|attempt to|\.lua:\d+|\blua\b.*error|error.*\blua\b|\[mod\].*\berror\b|\[sim\].*\berror\b|script error|Redefinition of library|ACCESS DENIED|SetSpecialistTeam/i.test(l) && !/LAST ERROR/.test(l));
}
async function inMatch() { try { return await g.lua("return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); } catch { return null; } }
let probeFails = 0;
/** The lease ended under us (the game crashed or exited): the ended record's reason, else null. */
function leaseEnded() {
  if (!L) return "no lease";
  const r = pt(["status", "--id", L], 60);
  return r.ended && !arr(r.leases).some((x) => x.id === L) ? (r.ended.endReason || "ended") : null;
}
async function probe() {
  try { const r = (await g.call("level.test.probe", {})) || null; probeFails = 0; return r; }
  catch (e) {
    note("probe", e.message);
    if (++probeFails >= 4) {
      probeFails = 0;
      const why = leaseEnded();
      if (why) { const err = new Error(`the lease ended (${why}): the game is gone`); err.leaseEnded = true; throw err; }
    }
    return null;
  }
}
async function quitMatch() {
  try { await g.call("level.test.quit", {}); } catch { /* none playing */ }
  for (let i = 0; i < 40; i++) {
    await sleep(1000);
    const s = await inMatch();
    if (s && s[0] === "menu" && !s[1]) return true;
  }
  return false;
}
/** level.test -> the match playing (the probe says so for this Test's key). */
async function startTest(body) {
  for (let attempt = 1; attempt <= 2; attempt++) {
    await quitMatch();
    pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
    let r = null;
    try { r = await g.call("level.test", body, 30000); } catch (e) { r = { error: e.message }; }
    note("level.test", JSON.stringify(body).slice(0, 240), "->", JSON.stringify(r).slice(0, 300));
    if (r?.error) {
      if (/must|give|not|bad/i.test(r.error)) return { r, p: null };
      const why = leaseEnded();
      if (why) { const err = new Error(`the lease ended (${why}): the game is gone`); err.leaseEnded = true; throw err; }
      await sleep(3000);
      continue;
    }
    for (let i = 0; i < 110; i++) {
      await sleep(1000);
      const pr = await probe();
      if (pr?.probe?.playing && (!r?.key || pr.probe.key === r.key)) return { r, p: pr.probe };
      if (i > 20 && pr?.probe?.state === "failed") break;
    }
    note("no Test match; attempt", attempt);
  }
  return { r: null, p: null };
}
async function turnNow() {
  try { return await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m and m.turnsStarted,team=t.team,worm=t.worm,phase=t.phase})"); }
  catch { return null; }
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
  try { return await g.lua("local m=wum.game.match() return wum.json.encode({water=m.waterLevel,min=m.landMin,max=m.landMax,turns=m.turnsStarted})"); }
  catch (e) { note("match", e.message); return null; }
}
async function spawnsCheck(counts, { tries = 30 } = {}) {
  let c = null;
  for (let i = 0; i < tries; i++) {
    try {
      c = await g.spawns(`return wum.json.encode(SPAWNS.check({expect={${counts.join(",")}}}))`);
      if (c && typeof c === "object" && typeof c.ok === "boolean" && !c.pending) return c;
    } catch (e) { note("checker", e.message); }
    await sleep(800);
  }
  return c && typeof c === "object" ? c : null;
}
const probs = (c) => arr(c?.problems);
const codes = (ps) => [...new Set(arr(ps).map((p) => p.code))].sort();
/** The solver's report of THIS match: waits for its "[spawns] report" line after mark, then the RPC (watch over). */
async function spawnsReport(mark) {
  for (let i = 0; i < 60; i++) {
    if (g.melange(mark, "\\[spawns\\] report", 5).length) break;
    await sleep(700);
  }
  let rep = null;
  for (let i = 0; i < 40; i++) {
    try { rep = (await g.call("spawns.report", {}))?.report || null; } catch (e) { note("spawns.report", e.message); }
    if (rep?.watch?.over) break;
    await sleep(700);
  }
  return rep;
}
const repBrief = (rep) => rep && { active: rep.active, kept: rep.kept, moved: rep.moved, unsolved: rep.unsolved, sweeps: rep.sweeps, l4Sweeps: rep.l4Sweeps, ms: rep.ms, digest: rep.digest,
  gridCells: rep.gridCells, knots: rep.knots, l4Surfaces: rep.l4Surfaces, box: rep.box, boxes: arr(rep.boxes).filter(Boolean).length, distinctBoxes: new Set(arr(rep.boxes).filter(Boolean).map((b) => JSON.stringify(b))).size, seed: rep.seed };
async function shot(label, via) {
  const r = pt(["grab", "--lease", L, "--inst", INST, "--label", `${SHOT}${label}`.slice(0, 36), ...(via ? ["--via", via] : [])], 90);
  note("shot", label, r.file || r.error || JSON.stringify(r).slice(0, 200));
  REC.shots.push({ lease: L, label, file: r.file || null });
  return r.file || null;
}
/** An overview of the worms from above (render.camera, then a render shot). */
async function overview(label, slots = null) {
  try {
    const P = (await worms()).filter((w) => (slots ? slots.includes(w.s) : w.a)).map((w) => [w.x, w.y, w.z]);
    if (!P.length) return null;
    const xs = P.map((p) => p[0]), ys = P.map((p) => p[1]), zs = P.map((p) => p[2]);
    const cx = (Math.min(...xs) + Math.max(...xs)) / 2, cz = (Math.min(...zs) + Math.max(...zs)) / 2, cy = sum(ys) / ys.length;
    const span = Math.max(300, Math.max(...xs) - Math.min(...xs), Math.max(...zs) - Math.min(...zs));
    const d = span * 1.05 + 200;
    await g.call("render.camera", { pos: [cx, cy + d * 0.8, cz - d * 0.75], target: [cx, cy, cz], fov: 60, frames: 400 });
    await sleep(700);
    const r = await E.grab(cfg, { inst: INST, info: g.info, runId: L, label: `${SHOT}${label}`.slice(0, 36), via: "render", shotsDir: `${runDir}/shots`, lease: L });
    try { await g.call("render.camera", { clear: true }); } catch { /* */ }
    note("overview", label, r.ok ? path.basename(r.file) : r.error);
    REC.shots.push({ lease: L, label, file: r.ok ? r.file : null });
    return r.ok ? r.file : null;
  } catch (e) { note("overview failed", label, e.message); return null; }
}
const endTurn = async () => { try { await g.call("level.test.endTurn", {}); return true; } catch (e) { note("endTurn", e.message); return false; } };
/** Ends turns by level.test.endTurn until `want` new turns have started. */
async function playTurns(want, maxMin = 6) {
  const seen = [];
  let last = null, sentFor = null, sentAt = 0;
  const t0 = Date.now();
  while (Date.now() - t0 < maxMin * 60000) {
    const t = await turnNow();
    if (t && typeof t.i === "number" && t.i !== last && t.phase !== "between" && t.phase !== "none") { seen.push(t); last = t.i; note("turn", t); if (seen.length > want) break; }
    if (t && t.phase === "play" && (sentFor !== t.i || Date.now() - sentAt > 15000)) { if (await endTurn()) { sentFor = t.i; sentAt = Date.now(); } }
    await sleep(1200);
  }
  return seen;
}
const BODY = (key, counts, mode, extra = {}) => ({ ...(key.startsWith("pack:") ? { level: key.slice(5) } : key.startsWith("project:") ? { project: key.slice(8) } : { base: key }),
  teams: counts.map((n) => ({ human: true, worms: n })), spawns: mode, slots: 32, ...extra });
/** Lines of the run's own Melange log worth keeping. */
const keyLines = (mark) => g.melange(mark, "\\[teams\\]|\\[spawns\\] (pass|report|unsolved)|\\[w32\\] mode|\\[rules\\] applied|\\[levels\\] test (starting|playing|failed)|\\[erg\\] test: (worms|the Test|tick)", 200);

/**
 * The checks every 4x8 run shares at its start: mode 32, the planned counts, the checker on the active worms, the
 * solver's report (safe), and the asserts since mark. `active`: slots judged (Survivor: each team's first).
 */
async function judgeStart(label, { mark, r, counts = COUNTS, mode, active = null, shotLabel = null }) {
  await sleep(3500);
  const s = await g.w32();
  const c = await spawnsCheck(counts);
  const rep = mode === "safe" ? await spawnsReport(mark) : null;
  const ws = await worms();
  const act = active || ws.filter((w) => w.a).map((w) => w.s);
  const ps = probs(c).filter((p) => p.slot === -1 || act.includes(p.slot));
  const run = { label, mode, lease: L, at: new Date().toISOString(), slots: r?.slots, planned: r?.plannedWorms, clamped: r?.clamped, w32: brief(s),
    checker: { ok: c?.ok, worms: c?.worms, counts: c?.counts, codes: codes(ps), invalidSlots: [...new Set(ps.map((p) => p.slot))].sort((a, b) => a - b), problems: ps.slice(0, 40), notes: arr(c?.notes).slice(0, 12) },
    report: repBrief(rep), unsolvedWorms: arr(rep?.worms).filter((w) => w.level === "L6" || /unsolved/i.test(w.level)).map((w) => ({ slot: w.slot, codes: w.codes, sweeps: w.sweeps, before: w.before })),
    moved: arr(rep?.worms).filter((w) => w.moved).map((w) => ({ slot: w.slot, codes: w.codes, level: w.level })),
    table: ws.map((w) => ({ s: w.s, t: w.t, a: w.a, h: w.h, p: [+w.x.toFixed(1), +w.y.toFixed(1), +w.z.toFixed(1)] })) };
  // where the engine put each worm at turn 1 (the probe's levels/test.spawns record), before any fall or slide
  try { run.spawns = arr((await probe())?.probe?.spawns).map((w) => ({ s: w.slot, p: w.posWorld })); } catch { run.spawns = []; }
  if (shotLabel) run.shot = await overview(shotLabel, active);
  const errs = assertLines(mark);
  run.asserts = errs.length;
  run.fatal = fatal(errs).slice(0, 4);
  run.lines = keyLines(mark).slice(0, 60);
  REC.runs.push(run);
  save();
  note("run", label, { mode, w32: run.w32?.mode, active: run.w32?.active, invalid: run.checker.invalidSlots.length, codes: run.checker.codes, report: run.report && { kept: run.report.kept, moved: run.report.moved, unsolved: run.report.unsolved } });
  return { run, s, c, rep, ws };
}

// ------------------------------------------------------------------------------------------------------------ cramped
// "RSV" (only with --maps): the random-landscape keys of --rsv through level.test, which crash the landscape set-up
const CRAMPED = ["Multi.NoRoomForError", "Multi.WindyWizard", "Multi.CrateEscape", "pack:Multi.foldspace_caldera"];
const RSV = String(A.rsv || "Multi.Multi.ARABIAN,Multi.Fort.ARABIAN,Multi.Multi.BUILDING,Multi.Multi.CAMELOT").split(",");
const NO_EXCEPTION = /DinerMight|caldera/i;
async function crampedOne(key, mode) {
  await ensure("vanilla", "gt-w32-modes cramped maps 4x8");
  const tagk = key.replace(/^pack:Multi\.|^Multi\./, "").replace(/[^A-Za-z0-9]/g, "").slice(0, 12);
  const mark = g.mark();
  let r = null, p = null;
  try { ({ r, p } = await startTest(BODY(key, COUNTS, mode))); }
  catch (e) { if (!e.leaseEnded) throw e; await endLease(); return { key, mode, started: false, error: e.message }; }
  if (!p) return { key, mode, started: false, error: r?.error || "no Test match" };
  const { run } = await judgeStart(`cramped ${key} ${mode}`, { mark, r, mode, shotLabel: `cr-${tagk}-${mode[0]}` });
  return { key, mode, started: true, run };
}
async function phaseCramped() {
  const maps = A.maps ? String(A.maps).split(",") : CRAMPED;
  REC.cramped = [];
  for (const m of maps) {
    let key = m;
    if (m === "RSV") {
      // the game's random-landscape levels load a MultiMode template with a RAND SPAWN VOLUME (a box per team)
      key = null;
      for (const k of RSV) {
        const e = await crampedOne(k, "safe");
        REC.cramped.push(e);
        if (e.started && e.run?.report?.box && e.run.report.boxes >= 2) { key = k; break; }
        note("RSV candidate", k, e.started ? `box ${e.run?.report?.box} boxes ${e.run?.report?.boxes}` : e.error);
      }
      check("cramped: a RAND SPAWN VOLUME level found (per-team boxes in the solver's report)", !!key, REC.cramped.filter((x) => RSV.includes(x.key)).map((x) => ({ key: x.key, started: x.started, box: x.run?.report?.box, boxes: x.run?.report?.boxes })));
      if (!key) continue;
      const eng = await crampedOne(key, "engine");
      REC.cramped.push(eng);
      judgeCramped(key, eng, REC.cramped.find((x) => x.key === key && x.mode === "safe"));
      continue;
    }
    const eng = await crampedOne(key, "engine");
    REC.cramped.push(eng);
    const safe = await crampedOne(key, "safe");
    REC.cramped.push(safe);
    judgeCramped(key, eng, safe);
  }
}
function judgeCramped(key, eng, safe) {
  const e = eng?.run, s = safe?.run;
  check(`cramped ${key}: engine baseline (recorded)`, !!eng?.started && e?.w32?.mode === 32 && e?.w32?.active === 32 && e.fatal.length === 0,
    { started: eng?.started, mode: e?.w32?.mode, active: e?.w32?.active, invalid: e?.checker?.invalidSlots?.length, slots: e?.checker?.invalidSlots, codes: e?.checker?.codes, fatal: e?.fatal });
  if (!safe?.started) { check(`cramped ${key}: safe 4x8 starts`, false, safe?.error); return; }
  const inv = s.checker.invalidSlots, un = s.report?.unsolved ?? -1;
  const clean = s.checker.ok === true && inv.length === 0 && un === 0;
  // a documented map limit: L6 only, every invalid worm one the solver reported unsolved, and not DinerMight / Caldera
  const unsolvedSlots = s.unsolvedWorms.map((w) => w.slot);
  const limit = !NO_EXCEPTION.test(key) && un > 0 && inv.every((x) => unsolvedSlots.includes(x));
  check(`cramped ${key}: safe 4x8 mode 32, 0 invalid / 0 unsolved${NO_EXCEPTION.test(key) ? "" : " (or L6 documented)"}`, s.w32?.mode === 32 && s.w32?.active === 32 && (clean || limit) && s.fatal.length === 0,
    { invalid: inv.length, slots: inv, codes: s.checker.codes, report: s.report, unsolved: s.unsolvedWorms, limit, fatal: s.fatal });
}

// ------------------------------------------------------------------------------------------------------------ mines
async function phaseMines() {
  await ensure("vanilla", "gt-w32-modes mine factory 4x8");
  guards("allowKills");
  const mark = g.mark();
  const { r, p } = await startTest(BODY("Multi.DinerMight", COUNTS, "safe", { scheme: { name: "w32mines", fields: { MineFactoryOn: true } } }));
  if (!check("mines: 4x8 slots 32 with MineFactoryOn plays", !!p && r?.slots === 32, { slots: r?.slots, scheme: r?.scheme })) { await killsOff(); return; }
  await judgeStart("mines start", { mark, r, mode: "safe" });
  await waitPlay(90);
  await sleep(2000);
  const fires = [];
  for (let k = 0; k < 3; k++) {
    const ws = (await worms()).filter((w) => w.a);
    const pr0 = await probe();
    const n0 = arr(pr0?.factory?.fires).length;
    const m1 = g.mark();
    let q = null;
    try { q = await g.call("level.test.fireFactory", { count: 10 }); } catch (e) { q = { error: e.message }; }
    note("fireFactory", q);
    let fire = null;
    for (let i = 0; i < 40 && !fire; i++) {
      await sleep(1000);
      const pr = await probe();
      const fs2 = arr(pr?.factory?.fires);
      if (fs2.length > n0) fire = fs2[fs2.length - 1];
    }
    const why = g.melange(m1, "mine factory did not fire|factory", 10);
    if (!fire) { fires.push({ k, queued: q, why }); note("no fire", why); break; }
    // each mine appears at the factory's radius R (+0x20 + 1) from the target it drew: find R as the distance most mines
    // share with some worm, then the worms at R from each mine are its target
    const ms = arr(fire.mines).map((m) => ({ x: m.spawn[0] * 20, z: m.spawn[2] * 20 }));
    const hist = new Map();
    for (const m of ms) for (const w of ws) { const d = Math.round(Math.hypot(w.x - m.x, w.z - m.z) * 2) / 2; hist.set(d, (hist.get(d) || 0) + 1); }
    const R = [...hist.entries()].filter(([d]) => d > 1).sort((a, b) => b[1] - a[1])[0]?.[0] ?? null;
    const targets = ms.map((m) => ws.filter((w) => R !== null && Math.abs(Math.hypot(w.x - m.x, w.z - m.z) - R) <= 0.6).map((w) => w.s));
    const f = { k, asked: fire.asked, launch: fire.launch, thrown: fire.thrown, mines: ms.length, R, targets, spawns: ms.map((m) => [+m.x.toFixed(1), +m.z.toFixed(1)]) };
    fires.push(f);
    note("fire", f);
    if (targets.some((t) => t.some((s) => s >= 16))) break;
    await sleep(8000);
    await endTurn();
    await waitPlay(60);
  }
  REC.mines = fires;
  const t16 = fires.flatMap((f) => arr(f.targets).flat()).filter((s) => s >= 16);
  check("mines: the vanilla PlaceMines fired (no Erg launch) at 4x8", fires.some((f) => f.mines > 0 && f.launch === false), fires.map((f) => ({ asked: f.asked, launch: f.launch, mines: f.mines, R: f.R, why: f.why })));
  check("mines: a mine's target is a worm in slot 16+", t16.length > 0, { targets: fires.map((f) => f.targets), slots16plus: [...new Set(t16)] });
  await shot("mines");
  const errs = assertLines(mark);
  check("mines: no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 3) });
  await killsOff();
}

// ------------------------------------------------------------------------------------------------------------ Erg
class Mcp {
  constructor(url) {
    this.child = spawn(NODE, [ERG_MCP], { env: { ...process.env, ERG_MCP_URL: url }, stdio: ["pipe", "pipe", "pipe"], windowsHide: true });
    this.id = 0; this.wait = new Map(); this.buf = ""; this.err = "";
    this.child.stdout.on("data", (d) => {
      this.buf += d;
      let i;
      while ((i = this.buf.indexOf("\n")) >= 0) {
        const line = this.buf.slice(0, i); this.buf = this.buf.slice(i + 1);
        if (!line.trim()) continue;
        let j; try { j = JSON.parse(line); } catch { continue; }
        const w = this.wait.get(j.id); if (w) { this.wait.delete(j.id); w(j); }
      }
    });
    this.child.stderr.on("data", (d) => { this.err = (this.err + d).slice(-4000); });
  }
  send(method, params, timeoutMs = 120000) {
    const id = ++this.id;
    return new Promise((res, rej) => {
      const t = setTimeout(() => { this.wait.delete(id); rej(new Error(`erg-mcp ${method} timed out (${this.err.slice(-300)})`)); }, timeoutMs);
      this.wait.set(id, (j) => { clearTimeout(t); j.error ? rej(new Error(`${method}: ${j.error.message}`)) : res(j.result); });
      this.child.stdin.write(JSON.stringify({ jsonrpc: "2.0", id, method, params }) + "\n");
    });
  }
  async init() { await this.send("initialize", { protocolVersion: "2024-11-05", capabilities: {}, clientInfo: { name: "w32-modes", version: "1" } }); this.child.stdin.write(JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized" }) + "\n"); }
  async tool(name, args = {}, timeoutMs = 180000) {
    const r = await this.send("tools/call", { name, arguments: args }, timeoutMs);
    const text = r?.content?.map((c) => c.text || "").join("") || "";
    let j; try { j = JSON.parse(text); } catch { j = { text }; }
    if (r?.isError) { const e = new Error(`${name}: ${text.slice(0, 600)}`); e.result = j; throw e; }
    return j;
  }
  close() { try { this.child.kill(); } catch { /* */ } }
}
const SPOTS = `${OUT}/erg32-spots.json`;
// the bad knots (knots mode: WORMi is slot i), DinerMight world units (lw-spawns-test's measured spots)
const BAD = [
  { slot: 17, kind: "solid", xz: [-500, -135], dy: -10 },
  { slot: 20, kind: "water", over: [1040, -300] },
  { slot: 22, kind: "coincident", same: 21 },
  { slot: 26, kind: "offmap", past: 220 },
  { slot: 28, kind: "drop150", xz: [-960, -336], dy: 150 },
  { slot: 31, kind: "ledge", ledge: [-548, -523] },
];
const AVOID = [[-500, -135], [1040, -300], [-960, -336], [-548, -523]];
const ERG = { knots: "w32k32", teams: "w32t32", bad: "w32bad32" };
async function phaseErgSpots() {
  await ensure("vanilla", "gt-w32-modes Erg: spots for 32 knots");
  const got = [];
  let ground = null, land = null;
  for (let run = 1; run <= 4 && got.length < 32; run++) {
    const mark = g.mark();
    const { r, p } = await startTest(BODY("Multi.DinerMight", COUNTS, "safe"));
    if (!p) continue;
    await sleep(4000);
    const c = await spawnsCheck(COUNTS);
    const rep = await spawnsReport(mark);
    const G0 = Object.fromEntries(arr(rep?.worms).map((w) => [w.slot, w.g]));
    const bad = new Set([...probs(c), ...arr(c?.notes)].map((x) => x.slot));
    for (const w of await worms()) {
      if (got.length >= 32 || !w.a || bad.has(w.s)) continue;
      if (G0[w.s] != null && Math.abs(w.y - G0[w.s]) > 1.5) continue;
      // the main floor only: a knot on the diner's roof (y about 310) held its worm at the start, but in some runs the
      // worm slid off within seconds (final: slot 16, 600-1000 away, the watchdog's "fell")
      if (w.y > 150) continue;
      if (got.some((q) => Math.hypot(q[0] - w.x, q[2] - w.z) < 45)) continue;
      if (AVOID.some((q) => Math.hypot(q[0] - w.x, q[1] - w.z) < 60)) continue;
      got.push([+w.x.toFixed(1), +w.y.toFixed(2), +w.z.toFixed(1)]);
    }
    if (!ground) {
      land = await matchInfo();
      ground = {};
      for (const b of BAD.filter((x) => x.xz || x.ledge)) {
        const q = b.xz || b.ledge;
        let y = null;
        for (let k = 0; k < 3 && y === null; k++) {
          const v = await g.spawns(`local r=SPAWNS.ray(${q[0]},250,${q[1]},${q[0]},-300,${q[1]}) return wum.json.encode({t=r and r.t or -1})`).catch(() => null);
          if (typeof v?.t === "number" && v.t >= 0) y = 250 - v.t * 550; else await sleep(400);
        }
        ground[b.slot] = y;
      }
    }
    note("spots", run, got.length, "ground", ground);
  }
  fs.writeFileSync(SPOTS, JSON.stringify({ spots: got, ground, land }, null, 1));
  check("ergspots: 32 spots 45 apart and the ground under the bad knots", got.length >= 32 && ground && Object.values(ground).every((y) => typeof y === "number"), { spots: got.length, ground });
}
async function phaseErgBuild() {
  await ensure("vanilla", "gt-w32-modes Erg: build the 32-knot levels");
  const S = JSON.parse(fs.readFileSync(SPOTS, "utf8"));
  if (S.spots.length < 32) throw new Error(`only ${S.spots.length} spots`);
  await quitMatch();
  pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  // west to east, so team t's worms (slots 8t..8t+7) stand together
  const spots = [...S.spots].sort((a, b) => a[0] - b[0] || a[2] - b[2]).slice(0, 32);
  const mcp = new Mcp(g.url());
  const log = [];
  const T = async (name, args) => { const r = await mcp.tool(name, args); log.push({ tool: name, args, result: r }); return r; };
  const out = {};
  try {
    await mcp.init();
    await T("connect", {});
    const lb = await T("list_bases", { search: "DinerMight" });
    const have = new Set(arr(lb.projects).map((p) => p.id || p));
    for (const slug of Object.values(ERG)) if (have.has(slug)) await T("delete_project", { id: slug });
    const good = spots.map((p, i) => ({ worm: i, pos: [p[0], p[1] + 0.5, p[2]] }));
    for (const [kind, slug] of [["knots", ERG.knots], ["teams", ERG.teams]]) {
      await T("new_project", { base: "Multi.DinerMight", slug, title: `W32 ${kind} 32` });
      await T("open_project", { id: slug });
      const pk = await T("place_spawn_knots", { mode: kind, spawns: good, units: "world" });
      const sv = await T("save", {});
      await T("close", {});
      out[kind] = { placed: arr(pk.spawns || pk.placed).length, missing: pk.missingKnots, warnings: arr(pk.warnings).length, saveSpawns: arr(sv.spawns).length, hash: sv.projectHash };
      note("built", slug, out[kind]);
    }
    // the bad-knot level: the good knots, then the bad ones moved to their bad points
    await T("new_project", { base: "Multi.DinerMight", slug: ERG.bad, title: "W32 bad knots 32" });
    await T("open_project", { id: ERG.bad });
    const d = await T("describe_level", { limit: 3 });
    const water = d.water?.world ?? S.land?.water ?? 0;
    const ledgeK = BAD.find((b) => b.kind === "ledge");
    const blk = await T("add_block", { size: [1, 3, 1], material: 1, at: [ledgeK.ledge[0], S.ground[ledgeK.slot] - 5, ledgeK.ledge[1]], units: "world" });
    await T("place_spawn_knots", { mode: "knots", spawns: good, units: "world" });
    const bb = blk.bounds?.world || blk.world || blk.bounds;
    const poleTop = bb?.max ? bb.max[1] : 130, poleCx = bb?.min ? (bb.min[0] + bb.max[0]) / 2 : ledgeK.ledge[0], poleCz = bb?.min ? (bb.min[2] + bb.max[2]) / 2 : ledgeK.ledge[1];
    const halfW = bb?.min ? (bb.max[0] - bb.min[0]) / 2 : 10;
    const maxX = S.land?.max?.x ?? 1050;
    const second = [];
    for (const b of BAD) {
      if (b.dy != null) second.push({ worm: b.slot, pos: [b.xz[0], S.ground[b.slot] + b.dy, b.xz[1]] });
      else if (b.over) second.push({ worm: b.slot, pos: [b.over[0], water + 15, b.over[1]] });
      else if (b.same != null) second.push({ worm: b.slot, pos: good[b.same].pos });
      else if (b.past) second.push({ worm: b.slot, pos: [maxX + b.past, 120, 0] });
      else if (b.ledge) second.push({ worm: b.slot, pos: [poleCx + halfW - 1, poleTop, poleCz] });
    }
    let p2;
    try { p2 = await T("place_spawn_knots", { mode: "knots", spawns: second, units: "world" }); }
    catch (e) {
      note("bad knots refused, the off-map one nearer", e.message.slice(0, 300));
      const k = second.find((s) => s.worm === 26); if (k) k.pos[0] = maxX + 40;
      p2 = await T("place_spawn_knots", { mode: "knots", spawns: second, units: "world" });
    }
    const sv = await T("save", {});
    await T("close", {});
    out.bad = { second, warnings: arr(p2.warnings).length, saveSpawns: arr(sv.spawns).length, hash: sv.projectHash, pole: bb };
    const knots = {};
    for (const k of good) knots[k.worm] = k.pos;
    for (const k of second) knots[k.worm] = k.pos;
    out.layout = { good: Object.fromEntries(good.map((k) => [k.worm, k.pos])), bad: knots };
    fs.writeFileSync(`${OUT}/erg32-build.json`, JSON.stringify({ out, log }, null, 1));
  } finally { mcp.close(); }
  REC.ergBuild = { knots: out.knots, teams: out.teams, bad: out.bad && { warnings: out.bad.warnings, saveSpawns: out.bad.saveSpawns, second: out.bad.second } };
  check("ergbuild: three 32-knot levels saved (knots, teams, bad knots)", !!out.knots && !!out.teams && !!out.bad, REC.ergBuild);
}
function chunkFacts(slug) {
  const f = `${G.dataDir(cfg, INST)}/erg/test/ergtest_${slug}.lub`;
  try {
    const s = fs.readFileSync(f).toString("latin1");
    return { bytes: s.length, melangeWormSlots: s.includes("melangeWormSlots"), teamIndex: s.includes("TeamIndex"), ergSpare: s.includes("ergSpare"), knotNames: new Set([...s.matchAll(/WORM\d+/g)].map((m) => m[0])).size };
  } catch (e) { return { error: e.message }; }
}
/** Every worm on its own knot: its nearest knot of the level is WORM<slot> (within tol), unless the solver moved it. */
function onKnots(run, knots, skip = [], tol = 20, atSpawn = false) {
  const moved = new Set(run.moved.map((m) => m.slot));
  const all = Object.entries(knots).map(([k, p]) => ({ k: +k, p }));
  const rows = [];
  for (const w of atSpawn && arr(run.spawns).length ? run.spawns : run.table) {
    if (skip.includes(w.s)) continue;
    const own = knots[w.s];
    const near = all.reduce((b, q) => { const e = Math.hypot(w.p[0] - q.p[0], w.p[2] - q.p[2]); return !b || e < b.d ? { k: q.k, d: e } : b; }, null);
    rows.push({ s: w.s, d: own ? +Math.hypot(w.p[0] - own[0], w.p[2] - own[2]).toFixed(1) : null, nearest: near?.k, moved: moved.has(w.s) });
  }
  const off = rows.filter((r) => !r.moved && (r.d === null || r.d > tol || r.nearest !== r.s));
  return { rows, off, used: rows.filter((r) => !r.moved && r.d !== null && r.d <= tol && r.nearest === r.s).map((r) => r.s) };
}
async function ergRun(slug, mode, label) {
  await ensure("vanilla", "gt-w32-modes Erg 32-knot levels 4x8");
  const mark = g.mark();
  const { r, p } = await startTest(BODY(`project:${slug}`, COUNTS, mode));
  if (!p) return { started: false, error: r?.error || "no Test match" };
  const { run } = await judgeStart(label, { mark, r, mode, shotLabel: `${slug.slice(3)}-${mode[0]}` });
  run.chunk = chunkFacts(slug);
  return { started: true, run };
}
async function phaseErgKnots() {
  const B = JSON.parse(fs.readFileSync(`${OUT}/erg32-build.json`, "utf8")).out;
  REC.erg = {};
  for (const kind of ["knots", "teams"]) {
    for (const mode of ["engine", "safe"]) {
      const e = await ergRun(ERG[kind], mode, `erg ${kind} ${mode}`);
      REC.erg[`${kind}-${mode}`] = e;
      if (!e.started) { check(`erg ${kind} ${mode}: 4x8 starts`, false, e.error); continue; }
      // engine: where the engine put each worm at turn 1 (a worm may slide off its knot later: knots engine, 2026-12-03,
      // slot 16 on a 319-high roof edge slid 760 away within 5 s); safe: the settled table (the solver keeps a valid knot)
      const k = onKnots(e.run, B.layout.good, [], 20, mode === "engine");
      const used = k.used;
      check(`erg ${kind} ${mode}: knots used for slots 0..31 (WORMi = slot i), mode 32${mode === "safe" ? ", 0 invalid" : ""}`,
        e.run.w32?.mode === 32 && e.run.w32?.active === 32 && k.off.length === 0 && used.length >= (mode === "engine" ? 32 : 28) && used.some((s) => s >= 16) && (mode === "engine" || (e.run.checker.invalidSlots.length === 0 && e.run.report?.unsolved === 0)),
        { used: used.length, used16plus: used.filter((s) => s >= 16).length, off: k.off.slice(0, 6), moved: e.run.moved, invalid: e.run.checker.invalidSlots, chunk: e.run.chunk });
      check(`erg ${kind}: the compiled chunk is the 0.20 form (${kind === "teams" ? "TeamIndex*8+p" : "W-bounded loop"})`, e.run.chunk?.melangeWormSlots === true && (kind === "teams" ? e.run.chunk.teamIndex === true : true), e.run.chunk);
    }
  }
  // the bad knots
  for (const mode of ["engine", "safe"]) {
    const e = await ergRun(ERG.bad, mode, `erg bad ${mode}`);
    REC.erg[`bad-${mode}`] = e;
    if (!e.started) { check(`erg bad ${mode}: 4x8 starts`, false, e.error); continue; }
    const badSlots = BAD.map((b) => b.slot);
    const deaths = arr((await probe())?.probe?.deaths);
    if (mode === "engine") {
      const flagged = BAD.filter((b) => b.kind !== "drop150").map((b) => ({ slot: b.slot, kind: b.kind, codes: e.run.checker.problems.filter((p) => p.slot === b.slot).map((p) => p.code), died: deaths.some((d) => (d.slot ?? d.worm) === b.slot) }));
      check("erg bad engine: the engine's own spawns leave the bad knots invalid (baseline)", flagged.filter((f) => f.codes.length || f.died).length >= 4, flagged);
    } else {
      const moved = new Set(e.run.moved.map((m) => m.slot));
      const must = [17, 20, 22, 26, 31];
      const t28 = e.run.table.find((w) => w.s === 28);
      const k = onKnots(e.run, B.layout.bad, [22]);
      check("erg bad safe: 17 (solid), 20 (water), 22 (coincident), 26 (off map), 31 (ledge) moved; 28 (150 drop) not moved for its drop (only a G5/G6 neighbour move) and alive; 0 invalid",
        must.every((s) => moved.has(s)) && (!moved.has(28) || e.run.moved.find((m) => m.slot === 28).codes.split(",").every((c) => c === "G5" || c === "G6")) && t28?.a === true && e.run.checker.invalidSlots.length === 0 && e.run.report?.unsolved === 0,
        { moved: e.run.moved, slot28: t28, invalid: e.run.checker.invalidSlots, codes: e.run.checker.codes, report: e.run.report, deaths: deaths.filter((d) => badSlots.includes(d.slot ?? d.worm)) });
      check("erg bad safe: the good knots used for every other slot", k.off.filter((r) => !badSlots.includes(r.s)).length === 0, { off: k.off.slice(0, 8), used: k.used.length });
    }
  }
}
async function phaseErgOld() {
  const res = [];
  for (let i = 1; i <= 2; i++) {
    await ensure("vanilla", "gt-w32-modes Erg: Caldera (16 knots) at 4x8 twice");
    const mark = g.mark();
    const { r, p } = await startTest(BODY("pack:Multi.foldspace_caldera", COUNTS, "safe"));
    if (!p) { res.push({ started: false, error: r?.error }); continue; }
    const { run } = await judgeStart(`caldera old 16-knot run ${i}`, { mark, r, mode: "safe", shotLabel: i === 1 ? "caldera-old" : null });
    res.push({ started: true, run });
  }
  REC.ergOld = res.map((x) => x.started ? { invalid: x.run.checker.invalidSlots, report: x.run.report } : x);
  const [a, b] = res;
  if (!a?.started || !b?.started) { check("ergold: Caldera 4x8 runs twice", false, REC.ergOld); return; }
  for (const [i, x] of [a, b].entries()) check(`ergold run ${i + 1}: Caldera 4x8 mode 32, 0 invalid, 0 unsolved`, x.run.w32?.mode === 32 && x.run.w32?.active === 32 && x.run.checker.invalidSlots.length === 0 && x.run.report?.unsolved === 0, { invalid: x.run.checker.invalidSlots, codes: x.run.checker.codes, report: x.run.report });
  // the knot worms (slots 0..15, the published chunk's loop) stand where they stood before; 16..31 come from the engine
  const movedA = new Set(a.run.moved.map((m) => m.slot)), movedB = new Set(b.run.moved.map((m) => m.slot));
  const same = [], diff = [];
  for (let s = 0; s < 32; s++) {
    const pa = a.run.table.find((w) => w.s === s)?.p, pb = b.run.table.find((w) => w.s === s)?.p;
    if (!pa || !pb) continue;
    const d = Math.hypot(pa[0] - pb[0], pa[2] - pb[2]);
    (d <= 2 ? same : diff).push({ s, d: +d.toFixed(1), movedA: movedA.has(s), movedB: movedB.has(s) });
  }
  // teams mode with 16 knots: each team's worms 0..3 stand on WORM<4 x team + place> (slots 8t..8t+3, the chunk upgraded
  // to the 0.20 loop covers teams 2 and 3 too); a team's worms 4..7 have no knot: the engine's random spawn
  const knotSlots = [0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 24, 25, 26, 27];
  const unmoved = knotSlots.filter((s) => !movedA.has(s) && !movedB.has(s));
  const knotSame = unmoved.filter((s) => same.some((x) => x.s === s));
  check("ergold: deterministic: the knot worms (team t's first four, all 4 teams) the solver kept stand in the same places in both runs",
    unmoved.length >= 12 && knotSame.length === unmoved.length,
    { knotSame, movedByTheSolver: knotSlots.filter((s) => movedA.has(s) || movedB.has(s)), sameSlots: same.map((x) => x.s), otherSlotsDiffer: diff.map((x) => x.s) });
}

// ------------------------------------------------------------------------------------------------------------ modes
/** The level script's identity in the match VM. */
async function scriptKind() {
  try {
    return await g.match("local function t(x) if x then return 1 end return 0 end return wum and '' or (t(UpdateCounter)..t(Land_NewShape)..t(Crate_Destroyed)..t(g_TeamStatues)..t(g_nInitialLand)..t(SetWormpotModes)..t(w32done))");
  } catch (e) { return `error ${e.message}`; }
}
async function containerWorms(field) {
  // Lua 5.0 (the match VM): no '#'
  try {
    return await g.match(`local o = '' for i = 0, 31 do local c = QueryContainer(lib_GetWormContainerName(i)) if c then o = o .. i .. ':' .. tostring(c.Active) .. ':' .. tostring(c.TeamIndex) .. ':' .. tostring(c['${field}']) .. ';' end end return o`);
  } catch (e) { return `error ${e.message}`; }
}
const parseC = (s) => String(s || "").split(";").filter(Boolean).map((x) => { const [i, a, t, v] = x.split(":"); return { s: +i, active: a === "true", team: +t, v }; });
async function modeStart(keys, kind, purpose) {
  await ensure("vanilla", purpose);
  guards("allowKills");
  for (const key of keys) {
    await ensure("vanilla", purpose);
    guards("allowKills");
    const mark = g.mark();
    let r = null, p = null;
    try { ({ r, p } = await startTest(BODY(key, COUNTS, "safe"))); }
    catch (e) { if (!e.leaseEnded) throw e; (REC.crashes ||= []).push({ key, kind, lease: L, why: e.message }); check(`${kind}: ${key} at 4x8 loads`, false, `${e.message}; see the lease's Melange.log and dumps`); await endLease(); continue; }
    if (!p) { note(kind, key, "did not start", r?.error); continue; }
    await sleep(2500);
    const sk = await scriptKind();
    const installed = g.melange(mark, "\\[teams\\] w32 Lua installed", 3);
    note(kind, key, "script flags (UpdateCounter Land_NewShape Crate_Destroyed g_TeamStatues g_nInitialLand SetWormpotModes w32done)", sk, installed);
    const want = { survivor: /^100/, destruction: /^11/, statue: /^101/ }[kind];
    if (want.test(String(sk))) return { key, mark, r, p, sk, installed };
  }
  return null;
}
async function phaseSurvivor() {
  const keys = String(A.survivor || "Multi.StormTheCastle.S,Multi.Survivor.ARABIAN,Multi.Survivor.CAMELOT").split(",");
  const m = await modeStart(keys, "survivor", "gt-w32-modes Survivor 4x8");
  if (!check("survivor: a Survivor-list level starts at 4x8 slots 32", !!m && m.r?.slots === 32, m ? { key: m.key, script: m.sk, installed: m.installed } : keys)) { await killsOff(); return; }
  const { run, ws } = await judgeStart(`survivor ${m.key}`, { mark: m.mark, r: m.r, mode: "safe", active: [0, 8, 16, 24], shotLabel: "survivor" });
  const alive = ws.filter((w) => w.a).map((w) => w.s).sort((a, b) => a - b);
  const cw = parseC(await containerWorms("Energy"));
  const activeC = cw.filter((x) => x.active).map((x) => x.s);
  REC.survivor = { key: m.key, alive, activeContainers: activeC, w32: run.w32, installed: m.installed };
  check("survivor: exactly one active worm a team at the start (slots 0, 8, 16, 24)", JSON.stringify(alive) === "[0,8,16,24]" && JSON.stringify(activeC) === "[0,8,16,24]" && run.w32?.active === 4,
    { alive, activeContainers: activeC, w32: run.w32, installedLine: m.installed });
  check("survivor: the active worms' spawns are valid (checker on 0, 8, 16, 24)", run.checker.invalidSlots.length === 0, { invalid: run.checker.invalidSlots, codes: run.checker.codes });
  const left0 = await g.match("return GetData('Survivor.WormsLeft00')..','..GetData('Survivor.WormsLeft01')..','..GetData('Survivor.WormsLeft02')..','..GetData('Survivor.WormsLeft03')").catch((e) => `error ${e.message}`);
  // drown team 2's active worm (slot 16) in the play phase of another team
  let t = await waitPlay(90);
  for (let k = 0; k < 4 && t && t.team === 2; k++) { await endTurn(); t = await waitPlay(60, t.i); }
  const mi = await matchInfo();
  const mk = g.mark();
  await g.call("level.test.placeWorm", { worm: 16, pos: [mi.max.x - 10, mi.water - 40, mi.min.z + 40] });
  let respawn = null;
  for (let i = 0; i < 25 && !respawn; i++) {
    await sleep(1000);
    const w = await worms();
    const w16 = w.find((x) => x.s === 16), w17 = w.find((x) => x.s === 17);
    if (w16 && !w16.a && w17?.a) respawn = { at: i, w16: { a: w16.a, h: w16.h }, w17: { a: w17.a, h: w17.h, p: [w17.x, w17.y, w17.z] } };
    if (i === 12 && !respawn) { note("no respawn yet: ending the turn"); await endTurn(); }
  }
  await sleep(2000);
  const cw2 = parseC(await containerWorms("Energy"));
  const left1 = await g.match("return GetData('Survivor.WormsLeft00')..','..GetData('Survivor.WormsLeft01')..','..GetData('Survivor.WormsLeft02')..','..GetData('Survivor.WormsLeft03')").catch((e) => `error ${e.message}`);
  const errs = luaErrors(m.mark);
  REC.survivor.kill = { turn: t, respawn, wormsLeftBefore: left0, wormsLeftAfter: left1, activeAfter: cw2.filter((x) => x.active).map((x) => x.s), deaths: arr((await probe())?.probe?.deaths).slice(-3) };
  await shot("survivor-respawn");
  check("survivor: slot 16 killed in another team's play phase, the respawn takes slot 17", !!respawn && cw2.find((x) => x.s === 17)?.active === true, REC.survivor.kill);
  check("survivor: no Lua error, no fatal assert", errs.length === 0 && fatal(assertLines(m.mark)).length === 0, { lua: errs.slice(0, 3), fatal: fatal(assertLines(m.mark)).slice(0, 3) });
  await killsOff();
}
// The game's MultiplayerDestruction and StatueDefend levels are random landscapes (Multi.Destruction.*, Multi.Statue.*:
// the MultiMode templates with a RAND SPAWN VOLUME); a Test's Quick Game cannot load them (the landscape set-up crashes
// at 0x477108, at 2x4 and 16 slots too), so these runs take the game's own route: the rules document's teams
// {worms 8, slots 32, safe}, then Local Game > Versus > the game type (Destruction is the third entry, Statue Defend the
// fourth), four human teams (each picker's top row) and the Wormpot button (recorded on W 2026-12-03, shots
// w32-gtmodes-vx1..6 of L-20261203-114117-c28d).
const VS_TYPE = { destruction: 2, statue: 3 };
const versusRoute = (k) => ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
  ...Array(k).fill(["key DOWN", "wait 400"]).flat(), "key RETURN", "wait 9000",
  "key RETURN", "wait 2000", "key RETURN", "wait 2000",
  ...Array(3).fill(["key DOWN", "wait 700", "key RETURN", "wait 2000", "key RETURN", "wait 2000"]).flat(),
  "key DOWN", "wait 700", "key DOWN", "wait 900", "key RETURN"];
const VERSUS_DOC = { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard", teams: { worms: 8, spawns: "safe", slots: 32 } };
/** Pause menu > Quit (offline, the save is sandboxed): back at the menu. */
async function quitMenu() {
  pt(["keys", "--lease", L, "--inst", INST, "--seq", "key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000"], 90);
  for (let i = 0; i < 25; i++) { const sc = await inMatch(); if (sc && sc[0] === "menu" && !sc[1]) return true; await sleep(1000); }
  return false;
}
async function versusStart(kind) {
  await ensure("vanilla", `gt-w32-modes ${kind} 4x8 (Versus)`);
  guards("allowKills");
  await quitMatch();
  pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  let set = null;
  try { set = await g.call("rules.set", { doc: VERSUS_DOC, source: `w32-gtmodes-${kind}` }); } catch (e) { set = { error: e.message }; }
  pt(["verb", "--lease", L, "--inst", INST, "rules.local on"], 60);
  const mark = g.mark();
  for (let attempt = 1; attempt <= 2; attempt++) {
    pt(["keys", "--lease", L, "--inst", INST, "--seq", versusRoute(VS_TYPE[kind]).join(";")], 200);
    for (let i = 0; i < 60; i++) {
      await sleep(2000);
      const sc = await inMatch();
      if (sc && sc[0] === "match" && sc[1] && (await worms()).length >= 32) {
        await sleep(2500);
        return { key: `Versus ${kind}`, mark, r: { slots: (await g.w32())?.mode }, set, sk: await scriptKind(), installed: g.melange(mark, "\\[teams\\] w32 Lua installed", 3) };
      }
    }
    note(kind, "no match from the Versus route; back to the menu, once more");
    pt(["keys", "--lease", L, "--inst", INST, "--seq", "key ESCAPE;wait 2500;key ESCAPE;wait 2500;key ESCAPE;wait 2500"], 60);
    pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  }
  return null;
}
async function rulesOff() {
  try { await g.call("rules.set", { doc: { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard" }, source: "w32-gtmodes-clean" }); } catch { /* */ }
  pt(["verb", "--lease", L, "--inst", INST, "rules.local off"], 60);
}
async function eliminate(kind) {
  const m = await versusStart(kind);
  const want = { destruction: /^11/, statue: /^101/ }[kind];
  if (!check(`${kind}: a ${kind === "destruction" ? "MultiplayerDestruction" : "StatueDefend"} match starts at 4x8 slots 32 (Versus, a random landscape)`, !!m && m.r?.slots === 32 && want.test(String(m.sk)), m ? { key: m.key, mode: m.r?.slots, script: m.sk, installed: m.installed, rules: m.set } : "no match")) { await killsOff(); if (L) await rulesOff(); return; }
  const { run } = await judgeStart(`${kind} ${m.key}`, { mark: m.mark, r: m.r, mode: "safe", shotLabel: kind.slice(0, 6) });
  check(`${kind}: mode 32, 32 active, 0 invalid at the start (RAND SPAWN VOLUME: ${run.report?.distinctBoxes ?? "?"} team boxes)`, run.w32?.mode === 32 && run.w32?.active === 32 && run.checker.invalidSlots.length === 0 && run.report?.unsolved === 0,
    { w32: run.w32, invalid: run.checker.invalidSlots, codes: run.checker.codes, report: run.report, unsolved: run.unsolvedWorms });
  const t = await waitPlay(90);
  const team = t?.team === 3 ? 2 : 3;   // eliminate a team that is not playing now
  const slots = [...Array(8).keys()].map((p) => team * 8 + p);
  // the trigger: the script's own rule says the team is out at its next DoOncePerTurnFunctions (the level script's
  // environment: the console chunk's own globals are not the script's)
  const trig = kind === "destruction"
    ? `local E = getfenv(UpdateCounter) local o = E.IsEnoughLandRemaining E.IsEnoughLandRemaining = function(t) if t == ${team} then return false end return o(t) end return 'ok ' .. tostring(GetData('DestructionTeamDied.${team}'))`
    : `g_TeamStatues[${team + 1}] = 0 return 'ok ' .. tostring(g_TeamStatues[1]) .. ',' .. tostring(g_TeamStatues[2]) .. ',' .. tostring(g_TeamStatues[3]) .. ',' .. tostring(g_TeamStatues[4])`;
  const tr = await g.match(trig).catch((e) => `error ${e.message}`);
  note(kind, "trigger", team, tr);
  const before = await worms();
  await endTurn();
  let gone = null;
  for (let i = 0; i < 40 && !gone; i++) {
    await sleep(1500);
    const w = await worms();
    const left = w.filter((x) => slots.includes(x.s) && x.a).map((x) => x.s);
    if (left.length === 0 && i > 2) gone = { at: i, w: w.filter((x) => slots.includes(x.s)).map((x) => ({ s: x.s, a: x.a, h: x.h })) };
    if (i === 15 && !gone) await endTurn();
  }
  const st = await g.w32();
  const cw = parseC(await containerWorms("Energy"));
  const flag = await g.match(kind === "destruction" ? `return tostring(GetData('DestructionTeamDied.${team}'))` : `return tostring(g_TeamStatues[${team + 1}])`).catch((e) => `error ${e.message}`);
  const errs = luaErrors(m.mark);
  const mask = parseInt(st?.activeMask || "0", 16) >>> 0;
  const inMask = slots.filter((s) => (mask >>> s) & 1);
  REC[kind] = { key: m.key, team, trigger: tr, flag, gone, w32: brief(st), stillAliveInTable: (await worms()).filter((x) => slots.includes(x.s) && x.a).map((x) => x.s), activeMaskSlots: inMask, containers: cw.filter((x) => slots.includes(x.s)), before: before.filter((x) => slots.includes(x.s)).map((x) => ({ s: x.s, a: x.a })) };
  await shot(`${kind.slice(0, 6)}-gone`);
  check(`${kind}: team ${team} eliminated: all its worms (slots ${slots[0]}..${slots[7]}) unspawned`, !!gone && REC[kind].stillAliveInTable.length === 0 && (kind === "destruction" ? String(flag) === "1" : String(flag) === "-1"),
    { flag, gone, stillAlive: REC[kind].stillAliveInTable, activeMaskSlots: inMask });
  const others = (await worms()).filter((x) => !slots.includes(x.s) && x.a).length;
  check(`${kind}: the other teams play on (no Lua error, no fatal assert)`, others === 24 && errs.length === 0 && fatal(assertLines(m.mark)).length === 0, { others, lua: errs.slice(0, 3), fatal: fatal(assertLines(m.mark)).slice(0, 3) });
  REC[kind].quit = await quitMenu();
  await rulesOff();
  await killsOff();
}
const phaseDestruction = () => eliminate("destruction");
const phaseStatue = () => eliminate("statue");

// ---- Wormpot. The start path: the WormpotService's SetupModes (0x5d6bc0) reads FE.Wormpot.Reel1..3 when the setup's
// reel (the frontend's own, +0xa0) is "Nothing" (1); the reel is posted at the frontend (M6Test's WXMsg.SetDataResource)
// and also written by SetData in the match before. When the start does not take it (a Quick Game's reels are not
// "Nothing"), the script path: in the running 4x8 match VM the WormPot container's flag is set, SetupModes is held
// back (it would refill the container) and stdvs' own SetWormpotModes runs under pcall: its "until the name is empty"
// loops and its SetSpecialistTeam(T<n>_NumOfWorms, n-1) calls run as at the start, with the 32-slot helpers and the clamp.
const WP = { OneShotOneKill: 37, EnergyOrEnemy: 16, SpecialistWorms: 12 };
const readReel = () => g.match("return tostring(GetData('FE.Wormpot.Reel1'))").catch((e) => `error ${e.message}`);
// the level script's own globals (the console chunk may run in an environment of its own): getfenv of the function
const SCRIPT_PATH = (name) => `local E = getfenv(SetWormpotModes)
local l, w = EditContainer('WormPot') w.${name} = true CloseContainer(l)
local sm = E.SendMessage
E.SendMessage = function(m, a, b, c) if m == 'Wormpot.SetupModes' then return end return sm(m, a, b, c) end
local sp = E.SetSpecialistTeam
local rec = ''
E.SetSpecialistTeam = function(n, t) rec = rec .. tostring(n) .. ':' .. tostring(t) .. ',' return sp(n, t) end
local ok, err = pcall(SetWormpotModes)
E.SendMessage = sm
E.SetSpecialistTeam = sp
local G = QueryContainer('GM.GameInitData')
return tostring(ok) .. '|' .. tostring(err) .. '|' .. rec .. '|' .. tostring(QueryContainer('WormPot').${name}) .. '|' .. tostring(G.NumberOfTeams) .. ':' .. tostring(G.T1_NumOfWorms) .. ',' .. tostring(G.T2_NumOfWorms) .. ',' .. tostring(G.T3_NumOfWorms) .. ',' .. tostring(G.T4_NumOfWorms)`;
async function wormpotState(name) {
  const field = name === "EnergyOrEnemy" ? "PoisonRate" : "Energy";
  const worms0 = parseC(await containerWorms(field));
  return { flag: await g.match(`return tostring(QueryContainer('WormPot').${name})`).catch((e) => `error ${e.message}`), worms: worms0, table: (await worms()).map((w) => ({ s: w.s, h: w.h, a: w.a })) };
}
async function phaseWormpot() {
  await ensure("vanilla", "gt-w32-modes Wormpot 4x8");
  guards("allowKills");
  REC.wormpot = {};
  let { r, p } = await startTest(BODY("Multi.DinerMight", COUNTS, "safe"));
  if (!check("wormpot: DinerMight 4x8 plays", !!p, { slots: r?.slots })) { await killsOff(); return; }
  const orig = await readReel();
  REC.wormpot.orig = orig;
  note("FE.Wormpot.Reel1 at the start", orig);
  for (const [name, v] of Object.entries(WP)) {
    const res = {};
    res.setInMatch = await g.match(`SetData('FE.Wormpot.Reel1', ${v}) return tostring(GetData('FE.Wormpot.Reel1'))`).catch((e) => `error ${e.message}`);
    await quitMatch();
    pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
    const post = pt(["verb", "--lease", L, "--inst", INST, `m6t.post2 WXMsg.SetDataResource FE.Wormpot.Reel1 ${v}`], 60);
    res.post = post.ok ? (post.lines || []).slice(-2) : post.error;
    const mark = g.mark();
    ({ r, p } = await startTest(BODY("Multi.DinerMight", COUNTS, "safe")));
    res.started = !!p;
    if (p) {
      await sleep(3000);
      res.reelAtStart = await readReel();
      res.w32 = brief(await g.w32());
      res.start = await wormpotState(name);
      res.path = /^true/.test(String(res.start.flag)) ? "start" : "script";
      if (res.path === "script") {
        res.script = await g.match(SCRIPT_PATH(name)).catch((e) => `error ${e.message}`);
        await sleep(2500);
        res.after = await wormpotState(name);
      }
      const st = res.after || res.start;
      res.lines = g.melange(mark, "\\[teams\\] (Wormpot|w32 Lua)|SetSpecialistTeam", 10);
      res.lua = luaErrors(mark);
      res.fatal = fatal(assertLines(mark)).slice(0, 3);
      if (name === "EnergyOrEnemy") { const s2 = await g.w32(); res.poison = String(s2?.poison || ""); }
      res.turns = (await playTurns(2, 2)).map((t) => t.worm);
      const all = st.worms.filter((x) => x.active);
      const sp = String(res.script || "").split("|");
      const how = res.path === "start" ? "the start path" : `the script path (the start kept the reel: ${res.reelAtStart}; SetWormpotModes ran ${sp[0]})`;
      if (name === "OneShotOneKill") {
        const one = all.filter((x) => Number(x.v) === 1).map((x) => x.s);
        check(`wormpot OneShotOneKill: every worm 0..31 has Energy 1 (${res.path} path)`, all.length === 32 && one.length === 32 && (res.path === "start" || sp[0] === "true"),
          { how, flag: st.flag, energy1: one.length, notOne: all.filter((x) => Number(x.v) !== 1).map((x) => `${x.s}:${x.v}`).slice(0, 8), health1: st.table.filter((w) => w.h === 1).length, script: res.script });
      } else if (name === "EnergyOrEnemy") {
        const pois = all.filter((x) => Number(x.v) > 0).map((x) => x.s);
        check(`wormpot EnergyOrEnemy: every worm 0..31 poisoned (${res.path} path)`, all.length === 32 && pois.length === 32 && (res.path === "start" || sp[0] === "true"),
          { how, flag: st.flag, poisoned: pois.length, missing: all.filter((x) => !(Number(x.v) > 0)).map((x) => x.s), statusPoison: res.poison, script: res.script });
      } else {
        const calls = (sp[2] || "").split(",").filter(Boolean);
        const clampLine = res.lines.some((l) => /SetSpecialistTeam clamped to 6/.test(l));
        check(`wormpot SpecialistWorms at 8/8/8/8: no SetSpecialistTeam error, the match plays on (${res.path} path)`,
          clampLine && res.lua.length === 0 && res.w32?.active === 32 && (res.turns?.length || 0) >= 2 && (res.path === "start" || (sp[0] === "true" && calls.length === 4 && calls.every((c) => c.startsWith("8:")))),
          { how, flag: st.flag, calls, clampLine, script: res.script, lua: res.lua.slice(0, 3), turns: res.turns });
      }
      check(`wormpot ${name}: no Lua error, no fatal assert`, res.lua.length === 0 && res.fatal.length === 0, { lua: res.lua.slice(0, 3), fatal: res.fatal });
    } else check(`wormpot ${name}: 4x8 starts`, false, r?.error);
    REC.wormpot[name] = res;
    save();
  }
  // the reel back as it was
  const back = /^\d+$/.test(String(orig)) ? Number(orig) : 1;
  REC.wormpot.restoredInMatch = await g.match(`SetData('FE.Wormpot.Reel1', ${back}) return tostring(GetData('FE.Wormpot.Reel1'))`).catch((e) => `error ${e.message}`);
  await quitMatch();
  pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  const pb = pt(["verb", "--lease", L, "--inst", INST, `m6t.post2 WXMsg.SetDataResource FE.Wormpot.Reel1 ${back}`], 60);
  REC.wormpot.restored = pb.ok;
  note("reel restored", back, REC.wormpot.restoredInMatch, pb.ok);
  await killsOff();
}

// ---- Sandtide
function stageSandtide() {
  fs.rmSync(`${STAGE}/sandtide`, { recursive: true, force: true });
  fs.mkdirSync(STAGE, { recursive: true });
  fs.cpSync(`${SANDTIDE_SRC}/mod`, `${STAGE}/sandtide`, { recursive: true });
  let tuning = fs.readFileSync(`${SANDTIDE_SRC}/mod/sim/tuning.lua`, "utf8")
    .replace(/^(\s*)teamClockMs(\s*)=\s*\d+,/m, "$1teamClockMs$2= 20000,").replace(/^(\s*)lineHeight(\s*)=\s*\d+,/m, "$1lineHeight$2= 500,");
  if (!/teamClockMs\s*= 20000,/.test(tuning) || !/lineHeight\s*= 500,/.test(tuning)) throw new Error("tuning.lua: no teamClockMs / lineHeight line");
  fs.writeFileSync(`${STAGE}/tuning-w32.lua`, tuning);
  const r = spawnSync("python", [`${SANDTIDE_SRC}/tools/sync_tuning.py`, "--mod", `${STAGE}/sandtide`, "--tuning", `${STAGE}/tuning-w32.lua`], { encoding: "utf8" });
  if (r.status !== 0) throw new Error(`sync_tuning.py: ${r.stderr || r.stdout}`);
  return JSON.parse(fs.readFileSync(`${STAGE}/sandtide/schemes/sandworms.json`, "utf8"));
}
const LISTEN = `W32ST = W32ST or {state = {}, curse = {}}
if not W32ST.on then
  W32ST.on = true
  wum.events.on('Sandtide.State', function(p) local v = tostring(p and p.value or '') table.insert(W32ST.state, v) end)
  wum.events.on('Sandtide.Curse', function(p) local v = tostring(p and p.value or '') table.insert(W32ST.curse, v) end)
end
return 'listening'`;
async function phaseSandtide() {
  const scheme = stageSandtide();
  await ensure("sandtide", "gt-w32-modes Sandtide 1.1.1 at 4x8");
  const lis = await g.spawns(LISTEN).catch((e) => `error ${e.message}`);
  note("listen", lis);
  const mark = g.mark();
  const fields = { ...scheme.fields, RoundTime: 1800000 };
  const { r, p } = await startTest(BODY("Multi.DinerMight", COUNTS, "safe", { scheme: { name: scheme.key, fields } }));
  if (!check("sandtide: Sandworms 4x8 slots 32 plays", !!p && r?.slots === 32, { slots: r?.slots, scheme: r?.scheme })) return;
  const { run } = await judgeStart("sandtide start", { mark, r, mode: "safe" });
  const sl = g.melange(mark, "sandtide", 40);
  const loaded = sl.find((l) => /sandtide 1\.1\.1 sim loaded/.test(l));
  check("sandtide: 1.1.1 sim loaded on the Sandworms style, mode 32, 32 active", !!loaded && sl.some((l) => /game style FETXT\.Scheme\.Sandworms - the Sandworms rules are on/.test(l)) && run.w32?.mode === 32 && run.w32?.active === 32, { loaded, w32: run.w32 });
  // the line, then team 2's worms parked below it (and every other worm above it: only team 2 is cursed)
  let line = null;
  for (let k = 0; k < 60 && !line; k++) {
    const m = g.melange(mark, "sand line at Y", 3).map((l) => /sand line at Y (-?[\d.]+) .*base (-?[\d.]+)\)/.exec(l)).find(Boolean);
    if (m) line = { y: +m[1], base: +m[2] }; else await sleep(500);
  }
  if (!check("sandtide: the sand line is set", !!line, line)) return;
  const pts = arr((await g.lua(`local m = wum.game.match() local a, b = m.landMin, m.landMax local out = {}
for i = 0, 40 do for j = 0, 40 do local x, z = a.x + (b.x - a.x) * i / 40, a.z + (b.z - a.z) * j / 40
 local y0, y1 = b.y + 100, a.y local t, nx, ny, nz = wum.game.landRay(x, y0, z, x, y1, z)
 if t and ny and ny > 0.95 then local y = y0 + t * (y1 - y0) if not wum.game.landRay(x, y + 2, z, x, y + 40, z) then out[#out + 1] = {x = x, z = z, y = y} end end end end
return wum.json.encode({pts = out, water = m.waterLevel})`).catch(() => ({})))?.pts);
  const water = (await matchInfo())?.water ?? -1e9;
  const below = pts.filter((q) => q.y < line.y - 12 && q.y > water + 40);
  const ws = await worms();
  const used = [];
  const team2 = ws.filter((w) => w.t === 2).map((w) => w.s);
  for (const s of team2) {
    const q = below.find((c) => used.every((u) => Math.hypot(c.x - u[0], c.z - u[1]) > 60) && ws.every((w) => w.t === 2 || Math.hypot(c.x - w.x, c.z - w.z) > 40));
    if (!q) { note("no spot below the line for slot", s); continue; }
    used.push([q.x, q.z]);
    await g.call("level.test.placeWorm", { worm: s, pos: [q.x, q.y + 4, q.z] });
  }
  const others = ws.filter((w) => w.t !== 2 && w.y < line.y).map((w) => w.s);
  REC.sandtide = { line, below: below.length, parked: used.length, othersBelow: others, team2 };
  note("parked", REC.sandtide);
  // turns: other teams end at once; team 2 lets its glass (20 s of its turn clock) run out, then the turn ends: curse
  let curse = null, t = null, lastI = null, team2Turns = 0, freed = null, brk = null;
  const t0 = Date.now();
  while (Date.now() - t0 < 12 * 60000 && !freed) {
    t = await waitPlay(90, lastI);
    if (!t) break;
    lastI = t.i;
    if (t.team !== 2) { await sleep(1500); await endTurn(); continue; }
    team2Turns++;
    const st = await g.w32();
    const me = st?.activeWorm;
    if (!curse) {
      note("team 2's turn", t, "slot", me, ": its glass runs out");
      await sleep(26000);
      await endTurn();
      for (let i = 0; i < 30 && !curse; i++) {
        await sleep(1000);
        curse = g.melange(mark, "sandtide: curse team=2 ", 5).find((l) => /status=ok/.test(l)) || null;
      }
      note("curse", curse);
      continue;
    }
    // a later team-2 turn: the active worm is cursed (slots 16..23 all are): JUMP, JUMP
    note("team 2's turn after the curse", t, "slot", me);
    await sleep(2500);
    for (let attempt = 1; attempt <= 3 && !brk; attempt++) {
      const m1 = g.mark();
      await g.call("input.drive", { hold: ["Jump"], ms: 90 }).catch(() => null);
      await sleep(1500);
      const a = g.melange(m1, `sandtide: break (a|refused) tick=\\d+ slot=${me} `, 3)[0];
      if (!a || /refused/.test(a)) { note("no window", attempt, a || "none"); await sleep(800); continue; }
      await sleep(400);
      const m2 = g.mark();
      await g.call("input.drive", { hold: ["Jump"], ms: 90 }).catch(() => null);
      for (let i = 0; i < 12 && !brk; i++) { await sleep(1000); brk = g.melange(m2, `sandtide: break s tick=\\d+ slot=${me} `, 3)[0] || null; }
    }
    if (!brk) { note("no break-out started"); await endTurn(); if (team2Turns > 3) break; continue; }
    for (let i = 0; i < 30 && !freed; i++) { await sleep(1000); freed = g.melange(mark, `sandtide: break t tick=\\d+ slot=${me} `, 3)[0] || null; }
    REC.sandtide.breakSlot = me;
  }
  // the next turn start sends Sandtide.State
  await waitPlay(90, lastI);
  await sleep(2000);
  const msgs = await g.spawns("return wum.json.encode({state = W32ST and W32ST.state or {}, curse = W32ST and W32ST.curse or {}})").catch((e) => ({ error: e.message }));
  const states = arr(msgs?.state), curses = arr(msgs?.curse);
  const lastState = states[states.length - 1] || "";
  const freedSlots = ((/freed=([^|]*)/.exec(lastState) || [])[1] || "").split(",").filter(Boolean).map((x) => +x.split(":")[0]);
  const cursedSlots = ((/cursed=([^|]*)/.exec(lastState) || [])[1] || "").split(",").filter(Boolean).map(Number);
  Object.assign(REC.sandtide, { curse, brk, freed, lastState, states: states.length, curses: curses.slice(-2), freedSlots, cursedSlots });
  await shot("sandtide");
  check("sandtide: team 2's curse takes worms in slots 16..23", !!curse && /slots=(1[6-9]|2[0-3])/.test(curse) && cursedSlots.some((s) => s >= 16), { curse, cursedSlots });
  check("sandtide: a cursed worm of slot 16+ breaks out and is freed", !!freed && REC.sandtide.breakSlot >= 16, { brk, freed, slot: REC.sandtide.breakSlot });
  check("sandtide: the Sandtide.State message lists the slot 16+ as freed and the curse", freedSlots.some((s) => s >= 16) && cursedSlots.some((s) => s >= 16), { lastState, states: states.length });
  const errs = luaErrors(mark);
  check("sandtide: no Lua error, no fatal assert", errs.length === 0 && fatal(assertLines(mark)).length === 0, { lua: errs.slice(0, 3), fatal: fatal(assertLines(mark)).slice(0, 3) });
}

// ---- Kanly
async function phaseKanly() {
  await ensure("kanly", "gt-w32-modes Kanly at 4x8");
  let scheme = null;
  try { scheme = JSON.parse(fs.readFileSync(`${STEAM_MODS}/kanly/schemes/kanly.json`, "utf8")); } catch (e) { note("kanly scheme", e.message); }
  const mark = g.mark();
  const { r, p } = await startTest(BODY("Multi.DinerMight", COUNTS, "safe", { scheme: { name: scheme?.key || "FETXT.Scheme.Kanly", fields: { ...(scheme?.fields || {}), RoundTime: 1800000 } } }));
  if (!check("kanly: the Kanly style at 4x8 slots 32 plays", !!p && r?.slots === 32, { slots: r?.slots, scheme: r?.scheme })) return;
  const { run } = await judgeStart("kanly start", { mark, r, mode: "safe", shotLabel: "kanly" });
  const turns = await playTurns(4, 5);
  await shot("kanly-hud", "docshot");
  const kl = g.melange(mark, "\\[mod\\] kanly|kanly|game style", 20);
  const errs = luaErrors(mark);
  REC.kanly = { w32: run.w32, turns: turns.map((t) => ({ i: t.i, team: t.team, worm: t.worm })), lines: kl.slice(0, 10) };
  check("kanly: the Kanly style set, mode 32, 32 active, 0 invalid, 4 turns played", kl.some((l) => /game style FETXT\.Scheme\.Kanly set/.test(l)) && run.w32?.mode === 32 && run.w32?.active === 32 && run.checker.invalidSlots.length === 0 && turns.length >= 5, REC.kanly);
  check("kanly: no Lua error, no fatal assert", errs.length === 0 && fatal(assertLines(mark)).length === 0, { lua: errs.slice(0, 3), fatal: fatal(assertLines(mark)).slice(0, 3) });
}

/** --keys k1,k2 --counts 4,4 [--slots 16|32]: does each level load and play (a control for a load crash). */
async function phaseLoadcheck() {
  const keys = String(A.keys || "").split(",").filter(Boolean);
  const counts = String(A.counts || "4,4").split(",").map(Number);
  const slots = Number(A.slots || 16);
  REC.loadcheck = [];
  for (const key of keys) {
    await ensure("vanilla", "gt-w32-modes load check");
    const body = BODY(key, counts, "safe");
    if (slots !== 32) delete body.slots;
    let r = null, p = null, err = null;
    try { ({ r, p } = await startTest(body)); } catch (e) { if (!e.leaseEnded) throw e; err = e.message; await endLease(); }
    let sk = null;
    if (p) { await sleep(2500); sk = await scriptKind(); }
    const row = { key, counts: counts.join("/"), slots, loaded: !!p, error: err || r?.error, script: sk, w32: p ? brief(await g.w32()) : null };
    REC.loadcheck.push(row);
    check(`loadcheck ${key} ${counts.join("/")} slots ${slots}: loads and plays`, !!p, row);
  }
}

// ------------------------------------------------------------------------------------------------------------ main
const RUN = { cramped: phaseCramped, mines: phaseMines, ergspots: phaseErgSpots, ergbuild: phaseErgBuild, ergknots: phaseErgKnots, ergold: phaseErgOld,
  loadcheck: phaseLoadcheck, survivor: phaseSurvivor, destruction: phaseDestruction, statue: phaseStatue, wormpot: phaseWormpot, sandtide: phaseSandtide, kanly: phaseKanly };
if (!PHASES.length) { console.error(`usage: w32-modes.mjs <phases> (${Object.keys(RUN).join(", ")})`); process.exit(2); }
for (const ph of PHASES) if (!RUN[ph]) { console.error(`unknown phase ${ph}; phases: ${Object.keys(RUN).join(", ")}`); process.exit(2); }
try {
  for (const ph of PHASES) {
    note("=== phase", ph);
    try { await RUN[ph](); } catch (e) { note("phase failed", ph, e.stack || e.message); check(`${ph}: ran to the end`, false, e.message); }
  }
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
} finally {
  await endLease();
  save();
  note("done", TAG, Object.entries(REC.checks).map(([k, v]) => `${k}:${v.pass ? "PASS" : "FAIL"}`).join(", "));
  console.log(JSON.stringify({ ok: Object.values(REC.checks).every((c) => c.pass), tag: TAG, out: `${OUT}/${TAG}.json`, leases: REC.leases.map((l) => ({ id: l.id, set: l.set, verdict: l.verdict?.pass })), failed: Object.entries(REC.checks).filter(([, v]) => !v.pass).map(([k]) => k) }));
}
