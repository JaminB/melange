// lw-modes.mjs: worms per team (2x8, 16 at most) and safe spawns in the game modes and Erg spawn modes, offline on W
// (task gt-lw-modes, MASTER.md section 6 "Modes" and the Erg rows of the map matrix). Each run is 2x8 (or 8/8/8/8 cut to
// 4/4/4/4) in spawns "engine" (the game's own, the baseline) and "safe" (the core solver), judged by the va-spawns checker
// (SPAWNS.check on the settled table), the solver's report (Oasis spawns.report), the [teams]/[spawns]/[rules] log lines,
// a scan of Melange.log for Lua errors, and one full round of turns (every active worm one turn) with no worm lost.
//
//   node lw-modes.mjs survivor   [--modes engine,safe]   Local Game > Versus > Survivor (the strict "Survivor" script
//                                list, no stdvs), 2 human teams, the rules document's teams {worms 8}: the core's set-up
//                                wrap must make 8 worms a team under Survivor's own Initialise (Survivor.WormsLeft0n = 8);
//                                Survivor keeps one worm a team active, so the spawn checks judge the active worms
//   node lw-modes.mjs sandtide   Sandtide 1.1.0 as released (Steam Mods: sandtide + kindjal), the Sandworms mode through
//                                the rules document (mode sandtide/sandworms), Quick Game 2 players
//   node lw-modes.mjs kanly      Kanly 1.4.0 as released (Steam Mods), mode kanly/kanly, Quick Game 2 players
//   node lw-modes.mjs ergbuild   two Erg projects on Diner Might from 16 valid spots (read off base Tests): `lwknots16`
//                                (spawns knots by team, WORM0-15, place_spawn_knots {mode: "teams"}) and `lwareas4`
//                                (4 areas of 4 knots, place_spawn_knots {mode: "areas"}); --rebuild makes them again
//   node lw-modes.mjs knots      lwknots16 in an Erg Test, 2x8: team 0 on WORM0-3 + WORM8-11, team 1 on WORM4-7 + WORM12-15
//   node lw-modes.mjs areas      lwareas4 in an Erg Test, 8/8/8/8 -> 4/4/4/4, the [levels] spawn areas line and the deal
//   node lw-modes.mjs table      the pass table from <out>/runs.jsonl (no game)
// Several phases run in one call ("survivor,sandtide"); a phase whose plugin set differs takes a new lease.
// The RoundTime of the Sandworms and Kanly styles is raised to 30 minutes (rules scheme override) so the water of a
// 5-minute round never rises during the test; nothing else of either mode is changed.
// Flags: --out D (evidence; default %TEMP%/lw-modes), --build <dist>, --inst W, --modes engine,safe, --lease-min 24.
import fs from "node:fs";
import path from "node:path";
import { spawn, spawnSync } from "node:child_process";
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
const STEAM_MODS = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods";
const DEFAULTS = {
  build: `${WT}/dist-va-lw-019`,
  spawnsMod: `${DESKTOP}/melange-private-wt-lw/testmods/va-spawns`,
  probe: `${DESKTOP}/melange-private/testmods/va-probe`,
  ergMcp: `${WT}/tools/erg-mcp/dist/erg-mcp.mjs`,
  scenario: "gt-lw-modes",
};

// ---------------------------------------------------------------- args, pt, notes
const argv = process.argv.slice(2);
const MODE = argv[0];
const A = {};
for (let i = 1; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
}
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/lw-modes`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  try { fs.appendFileSync(LOGF, line + "\n"); } catch { /* */ }
};
const BUILD = A.build || DEFAULTS.build;
const INST = A.inst || "W";
const LEASE_MIN = Number(A["lease-min"] || 24);
const SPAWN_MODES = A.modes ? String(A.modes).split(",") : ["engine", "safe"];
const TAG = "gtM";
const RUNS = `${OUT}/runs.jsonl`;

function pt(args, timeoutSec = 560) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}
const arr = (x) => (Array.isArray(x) ? x : []);   // an empty Lua table encodes as {}
const codes = (ps) => [...new Set(arr(ps).map((p) => p.code))].sort();
const total = (e) => e.reduce((a, b) => a + b, 0);

/** The core's cut (teams::Plan): over 16, the largest team drops by one, ties to the highest team. */
function clamp(counts) {
  const c = counts.map((n) => Math.max(1, Math.min(8, n)));
  while (total(c) > 16) {
    let k = 0;
    for (let i = 0; i < c.length; i++) if (c[i] >= c[k]) k = i;
    if (c[k] <= 1) break;
    c[k]--;
  }
  return c;
}
/** Knots by team for a match of at most two teams (luagen 0.19): worm p of team t on WORM(4t+p), p >= 4 on WORM(4(t+2)+p-4). */
export const teamKnot = (t, p) => (p < 4 ? 4 * t + p : 4 * (t + 2) + p - 4);

// ---------------------------------------------------------------- the game (Oasis)
function gameOf(lease, inst) {
  const info = G.readInfo(cfg, lease, inst);
  const g = { inst, info, conn: null, lease };
  g.url = () => G.oasisUrl(cfg, inst, info)?.url;
  g.connect = async () => { const u = g.url(); if (!u) throw new Error(`${inst}: no Oasis URL`); g.conn = await O.open(u); return g; };
  g.call = async (m, p = {}, t = 15000) => {
    for (let i = 0; i < 3; i++) {
      try { if (!g.conn) await g.connect(); return await g.conn.call(m, p, t); }
      catch (e) { if (e instanceof O.RpcError && e.code !== -1) throw e; try { g.conn?.close?.(); } catch { /* */ } g.conn = null; await sleep(1000); }
    }
    throw new Error(`${inst}: ${m} failed 3 times`);
  };
  const ev = async (target, code, mod) => {
    const r = await g.call("lua.eval", { target, code, ...(mod ? { mod } : {}) });
    if (!r.ok) throw new Error(r.text);
    try { return JSON.parse(r.text); } catch { return r.text; }
  };
  g.lua = (code) => ev("client", code);
  g.match = (code) => ev("match", code);
  g.mod = (code) => ev("mod", code, "va-spawns");
  g.mark = () => G.takeMark(cfg, inst, info);
  g.melange = (since, grep, limit = 4000) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines;
  return g;
}

// ---------------------------------------------------------------- leases (one per plugin set)
const SETS = {
  vanilla: { mods: [], ini: [] },
  sandtide: { mods: [`sandtide=${STEAM_MODS}/sandtide`, `kindjal=${STEAM_MODS}/kindjal`], ini: [] },
  kanly: { mods: [`kanly=${STEAM_MODS}/kanly`], ini: [] },
};
let L = null, g = null, leaseAt = 0, runDir = null, leaseSet = null;
const leases = [];
async function takeLease(set, purpose) {
  const sf = fs.statfsSync("C:/");
  const free = Math.round((sf.bavail * sf.bsize) / 1e9);
  if (free < 14) throw new Error(`C: has ${free} GB free (< 14): stopped before a lease`);
  for (let k = 0; !L && k < 120; k++) {
    // allowKills: Survivor keeps one worm a team alive in play, which the "side with one worm" guard would take for an end
    const r = pt(["lease", "--inst", INST, "--guards", "on,matchStarted,allowKills", "--max-minutes", "30", "--agent", A.agent || "lw-gt-lw-modes", "--purpose", purpose, "--wait", "50"], 90);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(10000); }
  }
  if (!L) throw new Error("no lease");
  leaseAt = Date.now();
  leaseSet = set;
  leases.push({ id: L, purpose, set, checks: [] });
  note("lease", L, set, purpose);
  const S = SETS[set];
  const mods = [`va-spawns=${(A.spawns || DEFAULTS.spawnsMod)}`, `va-probe=${DEFAULTS.probe}`, ...S.mods];
  const only = mods.map((m) => m.split("=")[0]);
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods.join(","), "--only", only.join(","), "--exempt", "va-spawns,va-probe",
    "--ini", `Rules.Dir=Melange/rules-lw-${A.rules || TAG}-${set}`, "--ini", `Erg.ProjectsDir=Melange/erg-lw-${TAG}`, ...S.ini.flatMap((x) => ["--ini", x])]);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  leases.at(-1).build = { version: dep.build?.version, sha256: dep.build?.sha256 };
  const la = pt(["launch", "--lease", L, "--inst", INST]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 300)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST]);
  if (!bo.ok) throw new Error(`boot: ${JSON.stringify(bo).slice(0, 300)}`);
  runDir = E.runDir(cfg, L);
  g = gameOf(L, INST);
  await g.connect();
  // a clean draft, rules off (the rules dir is this set's own)
  try { await g.call("rules.set", { doc: { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard" }, source: "lw-gtM-clean" }); } catch (e) { note("clean draft", e.message); }
  pt(["verb", "--lease", L, "--inst", INST, "rules.local off"], 60);
}
const check = (name, pass, detail) => {
  const l = leases.at(-1);
  const d = String(typeof detail === "string" ? detail : JSON.stringify(detail) ?? "").replace(/[\r\n]+/g, " ");
  if (l) l.checks.push({ name, pass: !!pass, detail: d.slice(0, 400) });
  note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${d.slice(0, 260)}`);
  return !!pass;
};
async function endLease() {
  if (!L) return;
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", DEFAULTS.scenario, "--worktree", WT, "--worktree", `${DESKTOP}/melange-private-wt-lw`], 200);
  note("collect", col.ok);
  const r = pt(["release", "--id", L], 200);
  note("release", L, r.ok, JSON.stringify(r.restored?.save));
  const l = leases.find((x) => x.id === L);
  if (l) l.checks.push({ name: "save-unchanged", pass: r.ok && r.restored?.save?.changed === false, detail: JSON.stringify(r.restored?.save || r.error).slice(0, 300) });
  const checks = (l?.checks || []).flatMap((c) => ["--check", `${c.name.replace(/[=]/g, "-")}=${c.pass ? "pass" : "fail"}:${c.detail}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", DEFAULTS.scenario, ...checks, "--finish"], 200);
  note("verdict", L, v.ok, v.verdict?.pass ?? v.pass, v.error || "");
  if (l) l.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, L)}/verdict.json`, error: v.error };
  L = null; g = null; leaseSet = null;
}
async function ensureLease(set, purpose) {
  if (L && (leaseSet !== set || Date.now() - leaseAt > LEASE_MIN * 60000)) await endLease();
  if (!L) await takeLease(set, purpose);
}

// ---------------------------------------------------------------- shared steps
const sceneNow = async () => { try { return await g.lua("return wum.json.encode({wum.game.scene(), wum.game.inMatch(), #wum.game.worms()})"); } catch { return null; } };
async function toMenu() {
  const s = await sceneNow();
  if (Array.isArray(s) && s[1]) { note("a match is running (the attract demo?): leaving it"); pt(["flow", "leave", "--lease", L, "--inst", INST], 60); await sleep(8000); }
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  if (!bo.ok) note("boot", bo.error || bo.failed?.why || "");
  return bo.ok;
}
async function waitMatch(n, sec = 120) {
  for (let i = 0; i < sec / 2; i++) {
    const s = await sceneNow();
    if (Array.isArray(s) && s[0] === "match" && s[1] && s[2] >= n) return true;
    await sleep(2000);
  }
  return false;
}
const isCheck = (c) => c && typeof c === "object" && typeof c.ok === "boolean";
async function settle(expect, maxSec = 40) {
  let c = null;
  for (let i = 0; i < maxSec * 2; i++) {
    try { c = await g.mod(`return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`); } catch (e) { c = String(e.message); }
    if (isCheck(c) && !c.pending) return c;
    await sleep(500);
  }
  return c;
}
async function spawnsReport(armed) {
  let rep = null;
  for (let i = 0; i < 40; i++) {
    let r = null;
    try { r = await g.call("spawns.report", {}); } catch (e) { r = { error: e.message }; }
    rep = r?.report || null;
    if (!armed || (rep && rep.watch?.over)) break;
    await sleep(500);
  }
  return rep;
}
const wormTable = () => g.lua("local o={} for _,w in ipairs(wum.game.worms()) do o[#o+1]={slot=w.slot,team=w.team,name=w.name,alive=w.alive,h=w.health,x=w.pos.x,y=w.pos.y,z=w.pos.z} end return wum.json.encode(o)").then(arr).catch(() => []);
async function overview(label, slots = null) {
  try {
    const P = (await wormTable()).filter((w) => (slots ? slots.includes(w.slot) : w.alive)).map((w) => [w.x, w.y, w.z]);
    if (!P.length) return null;
    const xs = P.map((p) => p[0]), ys = P.map((p) => p[1]), zs = P.map((p) => p[2]);
    const cx = (Math.min(...xs) + Math.max(...xs)) / 2, cz = (Math.min(...zs) + Math.max(...zs)) / 2, cy = ys.reduce((a, b) => a + b, 0) / ys.length;
    const span = Math.max(300, Math.max(...xs) - Math.min(...xs), Math.max(...zs) - Math.min(...zs));
    const d = span * 1.05 + 200;
    await g.call("render.camera", { pos: [cx, cy + d * 0.8, cz - d * 0.75], target: [cx, cy, cz], fov: 60, frames: 400 });
    await sleep(700);
    const r = await E.grab(cfg, { inst: INST, info: g.info, runId: L, label, via: "render", shotsDir: `${runDir}/shots`, lease: L });
    try { await g.call("render.camera", { clear: true }); } catch { /* */ }
    note("shot", label, r.ok ? path.basename(r.file) : r.error);
    return r.ok ? r.file : null;
  } catch (e) { note("shot failed", label, e.message); return null; }
}
async function hudShot(label) {
  try {
    const r = await E.grab(cfg, { inst: INST, info: g.info, runId: L, label, via: "docshot", shotsDir: `${runDir}/shots`, lease: L });
    note("docshot", label, r.ok ? path.basename(r.file) : r.error);
    return r.ok ? r.file : null;
  } catch (e) { note("docshot failed", label, e.message); return null; }
}
/** Lua error lines of Melange.log since mark: script errors, tracebacks, a mod's error. */
function luaErrors(mark) {
  const lines = g.melange(mark, "error|traceback|attempt to|ASSERT|FAIL", 4000).map((l) => G.logMsg(l));
  const lua = lines.filter((l) => /traceback|attempt to|\.lua:\d+|\blua\b.*error|error.*\blua\b|\[mod\].*\berror\b|\[sim\].*\berror\b|script error|Redefinition of library|ACCESS DENIED/i.test(l));
  return { lua, all: lines.slice(0, 40) };
}
/**
 * One round: `turns` turns ended in their play phase (endFn), each seen to start. Returns the turns seen
 * [{i, team, worm}] (wum.game.turn + match().turnsStarted).
 */
async function playRound(turns, endFn, maxMin = 9) {
  const seen = [];
  let last = null, first = null, sentFor = null, sentAt = 0, seenAt = Date.now();
  const t0 = Date.now();
  while (Date.now() - t0 < maxMin * 60000) {
    let t = null;
    try { t = await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m.turnsStarted,team=t and t.team,worm=t and t.worm,phase=t and t.phase})"); } catch { /* */ }
    if (t && typeof t.i === "number" && t.i !== last) { seen.push({ i: t.i, team: t.team, worm: t.worm }); last = t.i; seenAt = Date.now(); if (first == null) first = t.i; note("turn", t); }
    if (first != null && last >= first + turns) break;   // the turn after the round started: every turn of the round ended
    const stale = Date.now() - seenAt > 25000;
    if (t && (t.phase === "play" || stale) && (sentFor !== t.i || Date.now() - sentAt > 15000)) {
      try { await endFn(); sentFor = t.i; sentAt = Date.now(); } catch (e) { note("end turn", e.message); }
    }
    await sleep(1200);
  }
  return { seen, first, last, complete: first != null && last >= first + turns };
}
const endByMatch = () => g.match("SendMessage('Timer.TurnTimedOut') return 'ok'");
const endByTest = () => g.call("level.test.endTurn", {});
/** The pause menu's Quit (offline; the save is sandboxed): back at the menu, or false. */
async function quitReal() {
  pt(["keys", "--lease", L, "--inst", INST, "--seq", "key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000"], 90);
  for (let i = 0; i < 25; i++) { const s = await sceneNow(); if (Array.isArray(s) && s[0] === "menu" && !s[1]) return true; await sleep(1000); }
  return false;
}
async function quitTest() {
  try { await g.call("level.test.quit", {}); } catch { /* none playing */ }
  for (let i = 0; i < 40; i++) { await sleep(1000); const s = await sceneNow(); if (Array.isArray(s) && s[0] === "menu" && !s[1]) return true; }
  return false;
}
function seedOf(lines) {
  const sim = lines.map((l) => /\[sim\] match (\d+): .*\(seed ([0-9a-f]{8})/.exec(l)).filter(Boolean).at(-1);
  const sp = lines.map((l) => /\[spawns\] pass 1 \(.*seed ([0-9a-f]{8})/.exec(l)).filter(Boolean).at(-1);
  return { logic: sim ? sim[2] : null, solver: sp ? sp[1] : null };
}
const pick = (lines, re) => lines.map((l) => G.logMsg(l)).filter((l) => re.test(l));
function writeRun(rec) { fs.appendFileSync(RUNS, JSON.stringify(rec) + "\n"); }
const brief = (rep) => (rep ? { ran: rep.ran, pass1At: rep.pass1At, seed: rep.seed, active: rep.active, kept: rep.kept, moved: rep.moved, unsolved: rep.unsolved, sweeps: rep.sweeps, ms: rep.ms, digest: rep.digest, watchDigest: rep.watchDigest, knots: rep.knots, gridCells: rep.gridCells, watch: rep.watch,
  worms: arr(rep.worms).map((w) => ({ slot: w.slot, team: w.team, pit: w.posInTeam, codes: w.codes, level: w.level, moved: w.moved, before: w.before, after: w.after, g: w.g })), moves: arr(rep.moves) } : null);

/**
 * The judgement every run shares, on a match that has just started. `active`: the worm slots in play at the start
 * (Survivor: each team's first); the checker's problems are judged on those. Returns the run record (not yet written).
 */
async function judgeStart(rec, { expect, mode, active = null, shotLabel }) {
  const chk = await settle(expect);
  // spawns.report answers the last match that ran the solver: an engine match keeps an earlier match's report
  const rep = mode === "safe" ? await spawnsReport(true) : null;
  if (mode !== "safe") { try { rec.staleReport = !!(await g.call("spawns.report", {}))?.report; } catch { /* */ } }
  const tb = await wormTable();
  rec.table = tb.map((w) => ({ slot: w.slot, team: w.team, name: w.name, alive: w.alive, h: w.h, p: [+w.x.toFixed(1), +w.y.toFixed(1), +w.z.toFixed(1)] }));
  const act = active || tb.map((w) => w.slot);
  rec.active = act;
  const probs = isCheck(chk) ? arr(chk.problems) : [];
  rec.check = { ok: chk?.ok, settled: chk?.settled, counts: chk?.counts, worms: chk?.worms, problemsAll: probs, notes: arr(chk?.notes) };
  rec.problems = probs.filter((p) => p.slot === -1 || act.includes(p.slot));
  rec.invalidSlots = [...new Set(rec.problems.map((p) => p.slot))].sort((a, b) => a - b);
  rec.report = brief(rep);
  rec.shot = shotLabel ? await overview(shotLabel, active) : null;
  const countsOk = isCheck(chk) && JSON.stringify(chk.counts) === JSON.stringify(expect) && chk.worms === total(expect);
  rec.countsOk = countsOk;
  return { chk, rep };
}
function judgeRound(rec, round, before, after, deaths = null) {
  rec.round = { turns: round.seen, complete: round.complete, first: round.first, last: round.last };
  const B = Object.fromEntries(before.map((w) => [w.slot, w]));
  const lost = after.filter((w) => rec.active.includes(w.slot) && (!w.alive || (B[w.slot] && w.h < B[w.slot].h)));
  rec.round.lost = lost.map((w) => ({ slot: w.slot, alive: w.alive, h: w.h, was: B[w.slot]?.h }));
  if (deaths) rec.round.deaths = deaths;
  return round.complete && lost.length === 0 && (!deaths || deaths.length === 0);
}

// ---------------------------------------------------------------- real-path runs (rules document + the game's screens)
const ROUTE_QUICK2 = ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key RETURN", "wait 4000", "key DOWN", "wait 500", "key RETURN", "wait 2500", "key RETURN"];
// Local Game > Versus > the game type popup (Deathmatch, Homelands, Destruction, Statue Defend, Survivor, Game Rules) >
// Survivor (recorded on W 2026-12-01, shots lw-gtM-x-*): the landscape box is filled from the save (a castle map), two
// human teams are inserted as in the Deathmatch route; DOWN x4 from the second team reaches the wormpot (start).
const ROUTE_SURVIVOR = ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
  "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 9000",
  "key RETURN", "wait 2000", "key RETURN", "wait 2000", "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 700", "key RETURN", "wait 2000"];
const ROUTE_SURVIVOR_START = ["key DOWN", "wait 700", "key DOWN", "wait 700", "key DOWN", "wait 700", "key DOWN", "wait 700", "key RETURN"];

async function realRun({ phase, mode, doc, kind, extra }) {
  const t0 = Date.now();
  const label = `lw-${TAG}-${phase}-2x8-${mode}`;
  const expect = [8, 8];
  const rec = { label, phase, mode, counts: "2x8", expect, lease: L, at: new Date().toISOString(), ok: false, path: "real" };
  await toMenu();
  const mark = g.mark();
  let set = null;
  try { set = await g.call("rules.set", { doc, source: `lw-${TAG}` }); } catch (e) { set = { ok: false, error: e.message }; }
  const on = pt(["verb", "--lease", L, "--inst", INST, "rules.local on"], 60);
  rec.rules = { set, localOn: on.ok, doc };
  if (!set?.ok) { rec.error = `rules.set: ${JSON.stringify(set).slice(0, 300)}`; writeRun(rec); check(`${label}.rules`, false, rec.error); return rec; }
  let started = false;
  for (let attempt = 1; attempt <= 2 && !started; attempt++) {
    if (kind === "survivor") {
      pt(["keys", "--lease", L, "--inst", INST, "--seq", ROUTE_SURVIVOR.join(";")], 150);
      await E.grab(cfg, { inst: INST, info: g.info, runId: L, label: `${label}-setup${attempt}`, via: "mtgrab", shotsDir: `${runDir}/shots`, lease: L }).catch(() => null);
      pt(["keys", "--lease", L, "--inst", INST, "--seq", ROUTE_SURVIVOR_START.join(";")], 60);
    } else pt(["keys", "--lease", L, "--inst", INST, "--seq", ROUTE_QUICK2.join(";")], 120);
    started = await waitMatch(16, 120);
    if (!started) { note("no match; back to the menu, once more"); pt(["keys", "--lease", L, "--inst", INST, "--seq", "key ESCAPE;wait 2500;key ESCAPE;wait 2500;key ESCAPE;wait 2500"], 60); await toMenu(); }
  }
  if (!started) { rec.error = "the match did not start"; writeRun(rec); check(`${label}.start`, false, rec.error); return rec; }
  rec.match = await g.lua("local m=wum.game.match() return wum.json.encode(m)").catch(() => null);
  // Survivor: each team's first worm is active (the others wait to respawn); the active slots are the alive ones now
  let active = null;
  if (kind === "survivor") {
    await sleep(3000);
    active = (await wormTable()).filter((w) => w.alive).map((w) => w.slot);
  }
  await judgeStart(rec, { expect, mode, active, shotLabel: `${label}-spawn` });
  const lines = g.melange(mark, "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[sim\\] match|\\[mod\\] sandtide|\\[levels\\]");
  rec.seed = seedOf(lines);
  const RE = /\[rules\] (applied|frozen)|\[teams\]|\[spawns\] (pass|report|unsolved|watch)|\[sim\] match|sandtide 1\.\d|sandtide: game style|\[levels\] spawn areas/;
  rec.lines = pick(lines, RE).slice(0, 80);
  const text = rec.lines.join("\n");
  // one round (Survivor: its two active worms, twice), then a HUD shot (the mode's own screen: Kanly's, Sandtide's)
  const before = await wormTable();
  const round = await playRound(kind === "survivor" ? 4 : 16, endByMatch);
  rec.hud = await hudShot(`${label}-hud`);
  const after = await wormTable();
  const late = pick(g.melange(mark, "\\[mod\\] sandtide|\\[teams\\]|\\[spawns\\]"), RE).join("\n");
  const ex = extra ? await extra(rec, `${text}\n${late}`) : {};
  rec.extra = ex;
  const roundOk = judgeRound(rec, round, before, after);
  const errs = luaErrors(mark);
  rec.luaErrors = errs.lua; rec.errorLines = errs.all;
  // verdicts
  const planOk = /\[teams\] 2 teams: requested 8\/8 -> 8\/8/.test(text);
  const wrapOk = (text.match(/a team was set up with 8 worms \(worms 7\.\.8 added/g) || []).length === 2;
  const appliedOk = /\[teams\] applied: teams fnv \w+ \(2 teams, 8\/8 worms/.test(text);
  const rulesOk = new RegExp(`\\[rules\\] applied \\w{16} \\(${doc.mode.replace(/[/.]/g, (c) => "\\" + c)}`).test(text);
  const armedOk = mode === "safe" ? /safe spawns armed/.test(text) && !!rec.report && rec.report.unsolved === 0 : !/safe spawns armed/.test(text);
  const names = new Set(rec.table.map((w) => w.name));
  check(`${label}.rules-applied`, rulesOk, (text.match(/\[rules\] applied[^\n]*/) || ["none"])[0]);
  check(`${label}.teams-plan`, planOk && appliedOk, (text.match(/\[teams\] 2 teams:[^\n]*/) || ["none"])[0] + " | " + (text.match(/\[teams\] applied:[^\n]*/) || ["none"])[0]);
  check(`${label}.wrap-8-worms`, wrapOk && rec.table.length === 16 && names.size === 16 && rec.table.filter((w) => / II$/.test(w.name)).length === 4, `${(text.match(/a team was set up with 8 worms/g) || []).length} wrap lines, ${rec.table.length} worms, II names ${rec.table.filter((w) => / II$/.test(w.name)).map((w) => w.name).join(",")}`);
  check(`${label}.counts`, rec.countsOk, JSON.stringify({ counts: rec.check.counts, worms: rec.check.worms }));
  check(`${label}.spawns-${mode}`, armedOk && (mode === "engine" || rec.problems.length === 0),
    `${mode}: invalid ${rec.invalidSlots.length} of ${rec.active.length} active ${codes(rec.problems).join("+")} ${rec.report ? `kept ${rec.report.kept} moved ${rec.report.moved} unsolved ${rec.report.unsolved} active ${rec.report.active}` : "no report"}`);
  check(`${label}.round`, roundOk, `turns ${round.first}..${round.last} (${round.seen.length} seen), worms ${round.seen.map((t) => t.worm).join(",")}, lost ${JSON.stringify(rec.round.lost)}`);
  check(`${label}.no-lua-error`, errs.lua.length === 0, errs.lua.length ? errs.lua.slice(0, 3).join(" | ") : `none (${errs.all.length} other error/assert lines)`);
  for (const [k, v] of Object.entries(ex)) check(`${label}.${k}`, v.pass, v.detail);
  rec.ok = rulesOk && planOk && appliedOk && wrapOk && rec.countsOk && armedOk && (mode === "engine" || rec.problems.length === 0) && roundOk && errs.lua.length === 0 && Object.values(ex).every((v) => v.pass);
  rec.quit = await quitReal();
  if (rec.quit) {
    const back = g.melange(mark, "\\[teams\\] restored");
    rec.restored = back.map((l) => G.logMsg(l)).slice(-1)[0] || null;
    check(`${label}.restored`, !!rec.restored, rec.restored || "no restore line");
  } else note("the pause menu's Quit did not reach the menu: the next run takes a new lease");
  rec.sec = Math.round((Date.now() - t0) / 1000);
  writeRun(rec);
  note("run", label, rec.ok ? "PASS" : "FAIL", `invalid ${rec.invalidSlots.length}`, codes(rec.problems), rec.report ? `kept ${rec.report.kept} moved ${rec.report.moved} unsolved ${rec.report.unsolved}` : "", `seed ${rec.seed.logic}`, rec.sec + "s");
  if (!rec.quit) await endLease();
  return rec;
}

const docOf = (mode, extraDoc = {}) => ({ format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard", ...extraDoc, teams: { worms: 8, spawns: mode } });

async function survivor() {
  const out = [];
  for (const mode of SPAWN_MODES) {
    await ensureLease("vanilla", "lw-modes: Survivor 2x8 (engine, safe)");
    out.push(await realRun({
      phase: "survivor", mode, kind: "survivor", doc: docOf(mode),
      extra: async (rec, text) => {
        // Survivor's own Initialise read the 8 (Survivor.WormsLeft0n = GM.Tn_NumOfWorms) and the strict list held
        let v = null;
        try { v = await g.match("local G=QueryContainer('GM.GameInitData') return GetData('Survivor.WormsLeft00')..','..GetData('Survivor.WormsLeft01')..','..G.T1_NumOfWorms..','..G.T2_NumOfWorms"); } catch (e) { v = `error ${e.message}`; }
        const parts = String(v).split(",").map(Number);
        const inMenu = /melangeInitialise: the level's Initialise returned ok \(under pcall\); mines hook ran; 2 team\(s\) given worms 7-8/.test(text);
        const act = rec.active;
        return {
          "survivor-reads-8": { pass: parts.length === 4 && parts.every((n) => n === 8), detail: `Survivor.WormsLeft00,01, T1/T2_NumOfWorms = ${v}` },
          "survivor-initialise": { pass: inMenu, detail: (text.match(/melangeInitialise:[^\n]*/) || ["none"])[0] },
          "survivor-active": { pass: act.length === 2 && act.includes(0) && act.includes(8), detail: `active slots ${act.join(",")} (one a team; the rest wait for Survivor's respawns, which the solver does not cover)` },
        };
      },
    }));
  }
  return out.map((r) => ({ label: r.label, ok: r.ok }));
}
async function sandtide() {
  const out = [];
  for (const mode of SPAWN_MODES) {
    await ensureLease("sandtide", "lw-modes: Sandtide 1.1.0 Sandworms 2x8 (engine, safe)");
    out.push(await realRun({
      phase: "sandtide", mode, kind: "quick", doc: docOf(mode, { mode: "sandtide/sandworms", scheme: { RoundTime: 1800000 } }),
      extra: async (rec, text) => {
        const loaded = /sandtide 1\.1\.0 sim loaded; settings from rules:\w{16}/.test(text);
        const style = /sandtide: game style FETXT\.Scheme\.Sandworms - the Sandworms rules are on/.test(text);
        return {
          "sandtide-loaded": { pass: loaded, detail: (text.match(/sandtide 1\.1\.0 sim loaded[^\n]*/) || ["none"])[0].slice(0, 200) },
          "sandtide-style": { pass: style, detail: (text.match(/sandtide: game style[^\n]*/) || ["none (the style line comes at the first hook)"])[0] },
        };
      },
    }));
  }
  return out.map((r) => ({ label: r.label, ok: r.ok }));
}
async function kanly() {
  const out = [];
  for (const mode of SPAWN_MODES) {
    await ensureLease("kanly", "lw-modes: Kanly 1.4.0 2x8 (engine, safe)");
    out.push(await realRun({ phase: "kanly", mode, kind: "quick", doc: docOf(mode, { mode: "kanly/kanly", scheme: { RoundTime: 1800000 } }) }));
  }
  return out.map((r) => ({ label: r.label, ok: r.ok }));
}

// ---------------------------------------------------------------- Erg levels (erg-mcp, Erg Test)
class Mcp {
  constructor(url) {
    this.child = spawn(NODE, [DEFAULTS.ergMcp], { env: { ...process.env, ERG_MCP_URL: url }, stdio: ["pipe", "pipe", "pipe"], windowsHide: true });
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
  async init() { await this.send("initialize", { protocolVersion: "2024-11-05", capabilities: {}, clientInfo: { name: "lw-modes", version: "1" } }); this.child.stdin.write(JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized" }) + "\n"); }
  async tool(name, args = {}, timeoutMs = 180000) {
    const r = await this.send("tools/call", { name, arguments: args }, timeoutMs);
    const text = r?.content?.map((c) => c.text || "").join("") || "";
    let j; try { j = JSON.parse(text); } catch { j = { text }; }
    if (r?.isError) { const e = new Error(`${name}: ${text.slice(0, 600)}`); e.result = j; throw e; }
    return j;
  }
  close() { try { this.child.kill(); } catch { /* */ } }
}

/** level.test body -> the match running with its full worm table. */
async function startTest(body, totalWorms) {
  await quitTest();
  for (let attempt = 1; attempt <= 3; attempt++) {
    await toMenu();
    let r = null;
    try { r = await g.call("level.test", body, 30000); } catch (e) { note("level.test", e.message); if (attempt === 3) return { ok: false, error: e.message }; await sleep(3000); continue; }
    for (let i = 0; i < 90; i++) {
      await sleep(1000);
      let pr = null, st = null;
      try { pr = await g.call("level.test.probe", {}); } catch { /* */ }
      try { st = await g.mod("return wum.json.encode(SPAWNS.state())"); } catch { /* */ }
      if (pr?.probe?.playing === true && pr?.probe?.key === r.key && st && st.snaps >= 1) {
        const n = (await wormTable()).length;
        if (n === totalWorms) return { ok: true, start: r };
      }
    }
    note("no Test match; retry", attempt);
    await quitTest();
  }
  return { ok: false, error: "no Test match" };
}

const SPOTS = `${OUT}/erg-spots.json`;
const KNOTS_SLUG = "lwknots16", AREAS_SLUG = "lwareas4";
/** 16 spots on Diner Might a worm stands on (the land under it, no prop), at least 45 apart, from base 2x8 safe Tests. */
async function collectSpots() {
  const got = [];
  for (let run = 1; run <= 4 && got.length < 16; run++) {
    const st = await startTest({ base: "Multi.DinerMight", teams: [{ human: true, worms: 8 }, { human: true, worms: 8 }], spawns: "safe" }, 16);
    if (!st.ok) continue;
    const c = await settle([8, 8]);
    const rep = await spawnsReport(true);
    const G0 = Object.fromEntries(arr(rep?.worms).map((w) => [w.slot, w.g]));
    const propSlots = new Set(arr(c?.notes).map((n) => n.slot));
    const badSlots = new Set(arr(c?.problems).map((p) => p.slot));
    for (const w of await wormTable()) {
      if (got.length >= 16 || !w.alive || propSlots.has(w.slot) || badSlots.has(w.slot)) continue;
      if (G0[w.slot] != null && Math.abs(w.y - G0[w.slot]) > 1.5) continue;   // standing on something the land sweep cannot see
      if (got.some((p) => Math.hypot(p[0] - w.x, p[2] - w.z) < 45)) continue;
      got.push([+w.x.toFixed(1), +w.y.toFixed(2), +w.z.toFixed(1)]);
    }
    note("spots", run, got.length);
  }
  if (got.length < 16) throw new Error(`only ${got.length} spots`);
  fs.writeFileSync(SPOTS, JSON.stringify(got, null, 1));
  return got;
}
/** knots by team: the west eight for team 0 (WORM0-3, 8-11), the east eight for team 1 (WORM4-7, 12-15). */
function knotsLayout(spots) {
  const s = [...spots].sort((a, b) => a[0] - b[0]);
  const west = s.slice(0, 8), east = s.slice(8);
  const k = {};
  for (let p = 0; p < 8; p++) { k[teamKnot(0, p)] = west[p]; k[teamKnot(1, p)] = east[p]; }
  return k;   // WORM index -> [x, y, z]
}
/** 4 areas of 4 knots: the spots by angle round their centre, in quarters. */
function areasLayout(spots) {
  const cx = spots.reduce((a, p) => a + p[0], 0) / spots.length, cz = spots.reduce((a, p) => a + p[2], 0) / spots.length;
  const s = [...spots].sort((a, b) => Math.atan2(a[2] - cz, a[0] - cx) - Math.atan2(b[2] - cz, b[0] - cx));
  return [0, 1, 2, 3].map((i) => ({ name: `LW ${["A", "B", "C", "D"][i]}`, group: "base", knots: s.slice(4 * i, 4 * i + 4) }));
}
async function ergbuild() {
  await ensureLease("vanilla", "lw-modes: Erg knots-by-team and areas levels (build)");
  const spots = !A.rebuild && fs.existsSync(SPOTS) ? JSON.parse(fs.readFileSync(SPOTS, "utf8")) : await collectSpots();
  await quitTest();
  await toMenu();
  const mcp = new Mcp(g.url());
  const log = [];
  const T = async (name, args) => { const r = await mcp.tool(name, args); log.push({ tool: name, args, result: r }); return r; };
  const layout = { knots: knotsLayout(spots), areas: areasLayout(spots) };
  try {
    await mcp.init();
    await T("connect", {});
    const lb = await T("list_bases", { search: "DinerMight" });
    const have = new Set(arr(lb.projects).map((p) => p.id || p));
    for (const slug of [KNOTS_SLUG, AREAS_SLUG]) if (have.has(slug)) await T("delete_project", { id: slug });
    // knots by team, 16 knots
    await T("new_project", { base: "Multi.DinerMight", slug: KNOTS_SLUG, title: "LW knots by team 16" });
    await T("open_project", { id: KNOTS_SLUG });
    const pk = await T("place_spawn_knots", { mode: "teams", spawns: Object.entries(layout.knots).map(([w, p]) => ({ worm: +w, pos: [p[0], p[1] + 0.5, p[2]] })), units: "world" });
    const sk = await T("save", {});
    await T("close", {});
    // areas: 4 areas of 4 knots, one group, a pattern of four
    await T("new_project", { base: "Multi.DinerMight", slug: AREAS_SLUG, title: "LW areas 4x4" });
    await T("open_project", { id: AREAS_SLUG });
    const pa = await T("place_spawn_knots", { mode: "areas", areas: layout.areas.map((a) => ({ name: a.name, group: a.group, knots: a.knots.map((p) => ({ pos: [p[0], p[1] + 0.5, p[2]] })) })), pattern: ["base", "base", "base", "base"], units: "world" });
    const sa = await T("save", {});
    await T("close", {});
    fs.writeFileSync(`${OUT}/erg-build.json`, JSON.stringify({ spots, layout, log }, null, 1));
    check("ergbuild-knots", arr(pk.placed).length === 16 || arr(pk.spawns).length === 16 || !!sk, `placed ${arr(pk.placed).length}, missing ${JSON.stringify(pk.missingKnots)}, warnings ${arr(pk.warnings).length}, save spawns ${arr(sk.spawns).length}`);
    check("ergbuild-areas", arr(pa.areas).length === 4, `areas ${arr(pa.areas).map((a) => `${a.name}:${arr(a.knots).join("/")}`).join(" ")}, deal4 ${JSON.stringify(pa.deal?.["4"] || pa.deal?.[4] || "").slice(0, 160)}`);
    return { spots: spots.length, knotsWarnings: arr(pk.warnings).length, areas: arr(pa.areas).length };
  } finally { mcp.close(); }
}
function layoutFromBuild() {
  const f = `${OUT}/erg-build.json`;
  if (!fs.existsSync(f)) throw new Error("no erg-build.json: run ergbuild first");
  return JSON.parse(fs.readFileSync(f, "utf8")).layout;
}
/** The compiled chunk of the Test's build (Melange/erg/test/ergtest_<slug>.lub): what the generator put in. */
function chunkFacts(slug) {
  const f = `${G.dataDir(cfg, INST)}/erg/test/ergtest_${slug}.lub`;
  try {
    const s = fs.readFileSync(f).toString("latin1");
    const knots = [...new Set([...s.matchAll(/WORM\d+/g)].map((m) => m[0]))];
    return { file: f, bytes: s.length, ergSpare: s.includes("ergSpare"), ergSpawnDeal: s.includes("ergSpawnDeal"), knotNames: knots.length };
  } catch (e) { return { file: f, error: e.message }; }
}

async function ergRun({ phase, slug, countsText, counts, mode, mapCheck }) {
  const t0 = Date.now();
  const label = `lw-${TAG}-${phase}-${countsText.replace(/\//g, "-")}-${mode}`;
  const expect = clamp(counts);
  const rec = { label, phase, mode, counts: countsText, expect, lease: L, at: new Date().toISOString(), ok: false, path: "test", project: slug };
  const mark = g.mark();
  const st = await startTest({ project: slug, teams: counts.map((n) => ({ human: true, worms: n })), spawns: mode }, total(expect));
  if (!st.ok) { rec.error = st.error; writeRun(rec); check(`${label}.start`, false, rec.error); return rec; }
  rec.start = { key: st.start.key, plannedWorms: st.start.plannedWorms, clamped: st.start.clamped, spawns: st.start.spawns };
  rec.chunk = chunkFacts(slug);
  await judgeStart(rec, { expect, mode, shotLabel: `${label}-spawn` });
  const lines = g.melange(mark, "\\[teams\\]|\\[spawns\\]|\\[sim\\] match|\\[levels\\]|\\[erg\\] test");
  rec.seed = seedOf(lines);
  rec.lines = pick(lines, /\[teams\]|\[spawns\] (pass|report|unsolved|watch)|\[sim\] match|\[levels\] spawn areas|exceed the 16-worm cap|\[erg\] test: (worms|the Test)/).slice(0, 80);
  const text = rec.lines.join("\n");
  const map = mapCheck(rec, text);
  rec.mapping = map;
  const before = await wormTable();
  const round = await playRound(total(expect), endByTest);
  let deaths = [];
  try { deaths = arr((await g.call("level.test.probe", {}))?.probe?.deaths); } catch { /* */ }
  const after = await wormTable();
  const roundOk = judgeRound(rec, round, before, after, deaths.map((d) => ({ slot: d.slot ?? d.worm, cause: d.cause, tick: d.tick })));
  const errs = luaErrors(mark);
  rec.luaErrors = errs.lua; rec.errorLines = errs.all;
  const planOk = JSON.stringify(rec.start.plannedWorms?.slice(0, expect.length)) === JSON.stringify(expect) && (total(counts) > 16 ? rec.start.clamped === true && /exceed the 16-worm cap/.test(text) : true);
  let armed = null;
  try { armed = (await g.call("level.test.probe", {}))?.spawnsArmed; } catch { /* */ }
  rec.spawnsArmed = armed;
  const armedOk = mode === "safe" ? armed === true && !!rec.report && rec.report.unsolved === 0 : armed === false;
  check(`${label}.plan`, planOk && rec.countsOk, `planned ${JSON.stringify(rec.start.plannedWorms)} clamped ${rec.start.clamped}; checker counts ${JSON.stringify(rec.check.counts)}; ${(text.match(/[^\n]*exceed the 16-worm cap[^\n]*/) || [""])[0].slice(0, 160)}`);
  check(`${label}.spawns-${mode}`, armedOk && (mode === "engine" || rec.problems.length === 0),
    `${mode}: invalid ${rec.invalidSlots.length} ${codes(rec.problems).join("+")} ${rec.report ? `kept ${rec.report.kept} moved ${rec.report.moved} unsolved ${rec.report.unsolved} knots ${rec.report.knots}` : "no report"}`);
  check(`${label}.mapping`, map.pass, map.detail);
  check(`${label}.round`, roundOk, `turns ${round.first}..${round.last} (${round.seen.length} seen), deaths ${deaths.length}, lost ${JSON.stringify(rec.round.lost)}`);
  check(`${label}.no-lua-error`, errs.lua.length === 0, errs.lua.length ? errs.lua.slice(0, 3).join(" | ") : `none (${errs.all.length} other error/assert lines)`);
  rec.ok = planOk && rec.countsOk && armedOk && (mode === "engine" || rec.problems.length === 0) && map.pass && roundOk && errs.lua.length === 0;
  await quitTest();
  rec.sec = Math.round((Date.now() - t0) / 1000);
  writeRun(rec);
  note("run", label, rec.ok ? "PASS" : "FAIL", `invalid ${rec.invalidSlots.length}`, codes(rec.problems), rec.report ? `kept ${rec.report.kept} moved ${rec.report.moved} unsolved ${rec.report.unsolved}` : "", `seed ${rec.seed.logic}`, rec.sec + "s");
  return rec;
}
/**
 * Settled worms against their knot: a worm starts on its knot when that knot is the nearest of all the level's knots
 * (`all`) and within tol (a worm dropped onto a slope slides a little); a worm the solver moved is judged by the report.
 */
function onKnots(rec, want, all, tol = 20) {
  const moved = new Set(arr(rec.report?.worms).filter((w) => w.moved).map((w) => w.slot));
  const rows = [];
  for (const w of rec.table) {
    const k = want(w);
    if (!k) { rows.push({ slot: w.slot, knot: null }); continue; }
    const d = Math.hypot(w.p[0] - k.pos[0], w.p[2] - k.pos[2]);
    const near = all.reduce((b, q) => { const e = Math.hypot(w.p[0] - q.pos[0], w.p[2] - q.pos[2]); return !b || e < b.d ? { name: q.name, d: e } : b; }, null);
    rows.push({ slot: w.slot, team: w.team, knot: k.name, d: +d.toFixed(1), nearest: near?.name, moved: moved.has(w.slot) });
  }
  const off = rows.filter((r) => r.knot && (r.d > tol || r.nearest !== r.knot) && !r.moved);
  const none = rows.filter((r) => !r.knot);
  return { rows, off, none };
}
async function knots() {
  await ensureLease("vanilla", "lw-modes: Erg knots by team 2x8 (engine, safe)");
  const lay = layoutFromBuild();
  const out = [];
  for (const mode of SPAWN_MODES) {
    await ensureLease("vanilla", "lw-modes: Erg knots by team 2x8 (engine, safe)");
    out.push(await ergRun({
      phase: "knots", slug: KNOTS_SLUG, countsText: "2x8", counts: [8, 8], mode,
      mapCheck: (rec) => {
        // posInTeam = rank by slot in its team (the game deals team 0 slots 0-7, team 1 slots 8-15)
        const rank = {};
        const byTeam = {};
        for (const w of [...rec.table].sort((a, b) => a.slot - b.slot)) { byTeam[w.team] = (byTeam[w.team] ?? -1) + 1; rank[w.slot] = byTeam[w.team]; }
        const all = Object.entries(lay.knots).map(([k, p]) => ({ name: `WORM${k}`, pos: p }));
        const r = onKnots(rec, (w) => { const k = teamKnot(w.team, rank[w.slot]); const p = lay.knots[k]; return p ? { name: `WORM${k}`, pos: p } : null; }, all);
        const team0 = r.rows.filter((x) => x.team === 0).map((x) => x.knot).join(","), team1 = r.rows.filter((x) => x.team === 1).map((x) => x.knot).join(",");
        const chunkOk = rec.chunk?.ergSpare === true;
        return { pass: r.off.length === 0 && r.none.length === 0 && chunkOk, detail: `team 0 on ${team0}; team 1 on ${team1}; off ${JSON.stringify(r.off)}; moved ${r.rows.filter((x) => x.moved).map((x) => x.slot).join(",") || "none"}; compiled chunk has ergSpare: ${rec.chunk?.ergSpare}` };
      },
    }));
  }
  return out.map((r) => ({ label: r.label, ok: r.ok }));
}
async function areas() {
  const lay = layoutFromBuild();
  const out = [];
  for (const mode of SPAWN_MODES) {
    await ensureLease("vanilla", "lw-modes: Erg areas 8/8/8/8 -> 4/4/4/4 (engine, safe)");
    out.push(await ergRun({
      phase: "areas", slug: AREAS_SLUG, countsText: "8/8/8/8", counts: [8, 8, 8, 8], mode,
      mapCheck: (rec, text) => {
        const m = /\[levels\] spawn areas: seed ([0-9a-f]{8}), 4 teams -> areas \[([\d, ]+)\]/.exec(text);
        if (!m) return { pass: false, detail: `no "[levels] spawn areas" line for 4 teams: ${text.split("\n").filter((l) => /spawn areas/.test(l)).join(" | ") || "none"}` };
        const deal = m[2].split(",").map((x) => Number(x.trim()));
        const rank = {}, byTeam = {};
        for (const w of [...rec.table].sort((a, b) => a.slot - b.slot)) { byTeam[w.team] = (byTeam[w.team] ?? -1) + 1; rank[w.slot] = byTeam[w.team]; }
        const all = lay.areas.flatMap((a) => a.knots.map((p, i) => ({ name: `${a.name}#${i}`, pos: p })));
        const r = onKnots(rec, (w) => { const a = lay.areas[deal[w.team]]; const p = a?.knots[rank[w.slot]]; return p ? { name: `${a.name}#${rank[w.slot]}`, pos: p } : null; }, all);
        const distinct = new Set(deal).size === 4;
        return { pass: distinct && r.off.length === 0 && r.none.length === 0 && rec.chunk?.ergSpawnDeal === true, detail: `${m[0].slice(m[0].indexOf("[levels]"))}; teams -> ${deal.map((d, t) => `t${t}:${lay.areas[d]?.name}`).join(" ")}; off ${JSON.stringify(r.off)}; moved ${r.rows.filter((x) => x.moved).map((x) => x.slot).join(",") || "none"}` };
      },
    }));
  }
  return out.map((r) => ({ label: r.label, ok: r.ok }));
}

function table() {
  const runs = fs.existsSync(RUNS) ? fs.readFileSync(RUNS, "utf8").split("\n").filter(Boolean).map((l) => JSON.parse(l)) : [];
  const last = new Map();
  for (const r of runs) last.set(r.label, r);   // the newest run of each label
  const rows = [...last.values()].map((r) => ({
    label: r.label, phase: r.phase, mode: r.mode, counts: r.counts, plays: (r.expect || []).join("/"), ok: r.ok, lease: r.lease,
    active: arr(r.active).length, invalid: arr(r.invalidSlots).length, codes: codes(r.problems), unsolved: r.report?.unsolved ?? "-", moved: r.report?.moved ?? "-",
    round: r.round ? `${arr(r.round.turns).length - 1} turns${r.round.complete ? "" : " (incomplete)"}, lost ${arr(r.round.lost).length}` : "-",
    luaErrors: arr(r.luaErrors).length, seed: r.seed?.logic, shot: r.shot, error: r.error,
  }));
  fs.writeFileSync(`${OUT}/table.json`, JSON.stringify(rows, null, 1));
  return { rows: rows.length, pass: rows.filter((r) => r.ok).length, out: `${OUT}/table.json` };
}

let res = {}, failed = null;
const PHASES = { survivor, sandtide, kanly, ergbuild, knots, areas, table: async () => table() };
try {
  for (const m of String(MODE || "").split(",")) {
    if (!PHASES[m]) throw new Error("usage: lw-modes.mjs survivor|sandtide|kanly|ergbuild|knots|areas|table[,...] [--modes engine,safe] [--out D]");
    res[m] = await PHASES[m]();
  }
} catch (e) {
  failed = e;
  note("FAILED", e.stack || e.message);
  check("scenario-error", false, e.message);
} finally {
  await endLease();
}
const summary = { ok: !failed, mode: MODE, out: OUT, leases: leases.map((l) => ({ id: l.id, set: l.set, build: l.build, checks: l.checks.length, failed: l.checks.filter((c) => !c.pass).map((c) => c.name), verdict: l.verdict })), result: res, error: failed?.message };
fs.writeFileSync(`${OUT}/${String(MODE).replace(/,/g, "+")}-summary.json`, JSON.stringify(summary, null, 1));
console.log(JSON.stringify(summary));
if (failed) process.exitCode = 1;
