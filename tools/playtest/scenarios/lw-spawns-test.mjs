// lw-spawns-test.mjs: worms per team (1..8, 16 at most) and safe spawns in real play, offline Erg Test on W
// (task gt-lw-local-test, MASTER.md section 6 "Local W (recipe A)"). Every run is a `level.test` Quick Game start with
// `teams` and `spawns` ("engine" = the game's own spawns, the baseline; "safe" = the core spawn solver), judged by the
// va-spawns checker (melange-private-wt-lw testmods/va-spawns: SPAWNS.check on the settled table, DEAD/HEALTH/DROWN on
// every snapshot) and by the solver's own report (`level.test.probe` spawnsReport: kept/moved/unsolved, the ladder levels).
//
//   node lw-spawns-test.mjs areas   [--out D]                 land-bounds area of every installed Multi.* base (2x1 engine)
//   node lw-spawns-test.mjs matrix  --maps k1,k2 [--counts 2x1,2x4,...] [--modes engine,safe] [--seeds 3] [--shots]
//   node lw-spawns-test.mjs badknot [--rebuild]               the bad-knot Erg level (erg-mcp): engine, safe, watchdog
//   node lw-spawns-test.mjs round                             2x8 DinerMight safe: one full round of skipped turns
//   node lw-spawns-test.mjs video                             a 10 s video of a 2x8 safe spawn on DinerMight
//   node lw-spawns-test.mjs table   [--out D]                 the pass table from every run recorded in D (no game)
//
// Each mode leases W (`--inst` another solo instance), deploys the build with va-probe, va-spawns, va-kit and foldspace,
// launches, boots, runs, collects, releases and writes the lease's verdict (`pt verdict --finish`); a long queue goes on
// over several leases (a lease is used for at most --lease-min minutes, default 24). Every run is appended to
// <out>/runs.jsonl, so `table` can rebuild the pass table; progress goes to stderr, one JSON summary to stdout.
// Map keys: a base (`Multi.<map>`, level.list) or a pack level (`pack:Multi.foldspace_caldera`), or `project:<slug>`.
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
const WT = path.posix.dirname(path.posix.dirname(PTDIR)); // the Melange worktree this scenario lives in
const NODE = process.execPath;
const DESKTOP = "C:/Users/Jamin/Desktop";
const DEFAULTS = {
  build: `${WT}/dist-va-lw-019`,
  spawnsMod: `${DESKTOP}/melange-private-wt-lw/testmods/va-spawns`,
  probe: `${DESKTOP}/melange-private/testmods/va-probe`,
  kit: `${DESKTOP}/melange-private/testmods/va-kit`,
  foldspace: "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace",
  ergMcp: `${WT}/tools/erg-mcp/dist/erg-mcp.mjs`,
  scenario: "gt-lw-local-test",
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
const OUT = String(A.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/lw-spawns-test`).replace(/\\/g, "/");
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
const TAG = A.tag || "gtA";

function pt(args, timeoutSec = 560) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}
const arr = (x) => (Array.isArray(x) ? x : []);   // an empty Lua table encodes as {}
const codes = (c) => [...new Set(arr(c?.problems).map((p) => p.code))].sort();
const badSlots = (c) => [...new Set(arr(c?.problems).map((p) => p.slot))].sort((a, b) => a - b);

/** The core's cut (teams::Plan, MASTER 2.3): over 16, the largest team drops by one, ties to the highest team. */
export function clamp(counts) {
  const c = counts.map((n) => Math.max(1, Math.min(8, n)));
  while (c.reduce((a, b) => a + b, 0) > 16) {
    let k = 0;
    for (let i = 0; i < c.length; i++) if (c[i] >= c[k]) k = i;
    if (c[k] <= 1) break;
    c[k]--;
  }
  return c;
}
const parseTeams = (s) => (/^\d+x\d+$/.test(s) ? Array(+s.split("x")[0]).fill(+s.split("x")[1]) : s.split("/").map(Number));
const countsTag = (s) => s.replace(/\//g, "-");
// short: a shot is named va-<lease>-<inst>-<label>, 64 characters at most
const mapTag = (k) => k.replace(/^(pack|project):/, "").replace(/^Multi\./, "").replace(/^foldspace_/, "").replace(/[^A-Za-z0-9]/g, "").slice(0, 10);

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
  g.mod = (code) => ev("mod", code, "va-spawns");
  g.mark = () => G.takeMark(cfg, inst, info);
  g.melange = (since, grep, limit = 400) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines;
  g.events = (since, grep, limit = 400) => G.readLogs(cfg, inst, info, { since, src: "events", cat: "mod", mod: "va-spawns", grep, limit }).records;
  return g;
}

// ---------------------------------------------------------------- lease and the queue
let L = null, g = null, leaseAt = 0, runDir = null;
const leases = [];
async function takeLease(purpose) {
  const sf = fs.statfsSync("C:/");
  const free = Math.round((sf.bavail * sf.bsize) / 1e9);
  if (free < 15) throw new Error(`C: has ${free} GB free (< 15): stopped before a lease`);
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", INST, "--guards", "on,matchStarted,allowKills", "--max-minutes", "30", "--agent", A.agent || "lw-gt-lw-local-test", "--purpose", purpose, "--wait", "50"], 90);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(10000); }
  }
  if (!L) throw new Error("no lease");
  leaseAt = Date.now();
  leases.push({ id: L, purpose, checks: [] });
  note("lease", L, purpose);
  const mods = [`va-spawns=${(A.spawns || DEFAULTS.spawnsMod)}`, `va-probe=${DEFAULTS.probe}`, `va-kit=${DEFAULTS.kit}`, `foldspace=${DEFAULTS.foldspace}`].join(",");
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", "va-spawns,va-probe,va-kit,foldspace", "--exempt", "va-spawns,va-probe",
    "--ini", `Rules.Dir=Melange/rules-lw-${A.rules || TAG}`, "--ini", `Erg.ProjectsDir=Melange/erg-lw-${TAG}`]);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  const la = pt(["launch", "--lease", L, "--inst", INST]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 300)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", INST]);
  if (!bo.ok) throw new Error(`boot: ${JSON.stringify(bo).slice(0, 300)}`);
  runDir = E.runDir(cfg, L);
  g = gameOf(L, INST);
  await g.connect();
  const v = await g.lua("return wum.json.encode({v = wum.version and wum.version() or '?'})").catch(() => ({}));
  note("game up", v);
}
const check = (name, pass, detail) => { const l = leases.at(-1); if (l) l.checks.push({ name, pass: !!pass, detail: String(detail ?? "").replace(/[\r\n]+/g, " ").slice(0, 400) }); };
async function endLease() {
  if (!L) return;
  try { await quitMatch(); } catch { /* */ }
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", DEFAULTS.scenario, "--worktree", WT, "--worktree", `${DESKTOP}/melange-private-wt-lw`], 200);
  note("collect", col.ok);
  const r = pt(["release", "--id", L], 200);
  note("release", L, r.ok, r.save?.changed);
  const l = leases.find((x) => x.id === L);
  const checks = (l?.checks || []).flatMap((c) => ["--check", `${c.name.replace(/[=]/g, "-")}=${c.pass ? "pass" : "fail"}:${c.detail}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", DEFAULTS.scenario, ...checks, "--finish"], 200);
  note("verdict", L, v.ok, v.verdict?.pass ?? v.pass, v.error || "");
  if (l) l.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, L)}/verdict.json`, error: v.error };
  L = null; g = null;
}
const leaseOld = () => Date.now() - leaseAt > LEASE_MIN * 60000;
async function ensureLease(purpose) { if (L && leaseOld()) await endLease(); if (!L) await takeLease(purpose); }

// ---------------------------------------------------------------- Test matches
async function quitMatch() {
  try { await g.call("level.test.quit", {}); } catch { /* none playing */ }
  for (let i = 0; i < 40; i++) { await sleep(1000); try { const s = await g.lua("return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); if (s[0] === "menu" && !s[1]) return true; } catch { /* */ } }
  return false;
}
/** body: {base|level|project, teams, spawns, spawnsDebug}. Waits for the match and its full worm table. */
async function startTest(body, total, { onStart } = {}) {
  await quitMatch();
  for (let attempt = 1; attempt <= 3; attempt++) {
    const bo = pt(["flow", "boot", "--lease", L, "--inst", INST], 150);   // a quick start needs the menu ready (not the idle demo)
    if (!bo.ok) note("boot", bo.ok, bo.error || "");
    let r = null;
    try { r = await g.call("level.test", body, 30000); } catch (e) { note("level.test", e.message); if (attempt === 3) return { ok: false, error: e.message }; await sleep(3000); continue; }
    if (onStart) onStart(r);
    for (let i = 0; i < 90; i++) {
      await sleep(1000);
      let st = null, pr = null;
      try { st = await g.mod("return wum.json.encode(SPAWNS.state())"); } catch { /* */ }
      try { pr = await g.call("level.test.probe", {}); } catch { /* */ }
      if (pr?.probe?.playing === true && pr?.probe?.key === r.key && st && st.snaps >= 1) {
        const tb = await g.mod("return wum.json.encode(SPAWNS.table())");
        if (arr(tb.worms).length === total) return { ok: true, start: r, probe: pr };
        if (i > 30) { note("worm table", arr(tb.worms).length, "of", total); }
      }
    }
    note("no Test match; retry", attempt);
    await quitMatch();
  }
  return { ok: false, error: "no Test match" };
}
const CHECK = (counts) => `return wum.json.encode(SPAWNS.check({expect={${counts.join(",")}}}))`;
async function settle(counts, maxSec = 25) {
  let c = null;
  for (let i = 0; i < maxSec * 2; i++) {
    try { c = await g.mod(CHECK(counts)); } catch (e) { c = String(e.message); }
    if (isCheck(c) && !c.pending) return c;
    if (!isCheck(c)) note("checker answer", String(c).slice(0, 200));
    await sleep(500);
  }
  return c;
}
/** A real checker answer (an object with ok); anything else (an error text, a reload) is no verdict. */
const isCheck = (c) => c && typeof c === "object" && typeof c.ok === "boolean";
async function checkNow(counts) {
  let c = null;
  for (let i = 0; i < 10; i++) {
    try { c = await g.mod(CHECK(counts)); } catch (e) { c = String(e.message); }
    if (isCheck(c) && !c.pending) return c;
    await sleep(600);
  }
  return c;
}
/** The solver's report once its watchdog is over (safe), or what the probe has (engine: null). */
async function report(armed, maxSec = 15) {
  let pr = null;
  for (let i = 0; i < maxSec * 2; i++) {
    pr = await g.call("level.test.probe", {});
    const rep = pr.spawnsReport;
    if (!armed || (rep && rep.watch?.over)) break;
    await sleep(500);
  }
  return pr;
}

// ---------------------------------------------------------------- camera and shots
async function overview(label) {
  try {
    const tb = await g.lua("local o={} for _,w in ipairs(wum.game.worms()) do if w.alive then o[#o+1]={w.pos.x,w.pos.y,w.pos.z} end end return wum.json.encode(o)");
    const P = arr(tb);
    if (!P.length) return null;
    const xs = P.map((p) => p[0]), ys = P.map((p) => p[1]), zs = P.map((p) => p[2]);
    const cx = (Math.min(...xs) + Math.max(...xs)) / 2, cz = (Math.min(...zs) + Math.max(...zs)) / 2, cy = ys.reduce((a, b) => a + b, 0) / ys.length;
    const span = Math.max(300, Math.max(...xs) - Math.min(...xs), Math.max(...zs) - Math.min(...zs));
    const d = span * 1.05 + 200;
    const cam = await g.call("render.camera", { pos: [cx, cy + d * 0.8, cz - d * 0.75], target: [cx, cy, cz], fov: 60, frames: 400 });
    await sleep(700);
    const r = await E.grab(cfg, { inst: INST, info: g.info, runId: L, label, via: "render", shotsDir: `${runDir}/shots`, lease: L });
    try { await g.call("render.camera", { clear: true }); } catch { /* */ }
    note("shot", label, r.ok ? path.basename(r.file) : r.error, cam?.set);
    return r.ok ? r.file : null;
  } catch (e) { note("shot failed", label, e.message); return null; }
}

// ---------------------------------------------------------------- one run
const RUNS = `${OUT}/runs.jsonl`;
function bodyFor(mapKey, counts, mode, extra = {}) {
  const teams = counts.map((n) => ({ human: true, worms: n }));
  const b = mapKey.startsWith("pack:") ? { level: mapKey.slice(5) } : mapKey.startsWith("project:") ? { project: mapKey.slice(8) } : { base: mapKey };
  return { ...b, teams, spawns: mode, ...extra };
}
function seedOf(lines) {
  const sim = lines.map((l) => /\[sim\] match (\d+): .*\(seed ([0-9a-f]{8})/.exec(l)).filter(Boolean).at(-1);
  const sp = lines.map((l) => /\[spawns\] pass 1 \(.*seed ([0-9a-f]{8})/.exec(l)).filter(Boolean).at(-1);
  return { logic: sim ? sim[2] : null, simMatch: sim ? Number(sim[1]) : null, solver: sp ? sp[1] : null };
}
/** Compares the checker's settled table with the report's `after` (the solver's landing; a worm placed at g+10 falls to g). */
function compareReport(table, rep) {
  if (!rep || !Array.isArray(rep.worms)) return null;
  const T = Object.fromEntries(arr(table?.worms).map((w) => [w.slot, w]));
  const off = [];
  for (const w of rep.worms) {
    const t = T[w.slot];
    if (!t) { off.push({ slot: w.slot, why: "not in the table" }); continue; }
    const dh = Math.hypot(t.x - w.after[0], t.z - w.after[2]);
    const dy = t.y - w.g;
    if (dh > 6 || Math.abs(dy) > 6) off.push({ slot: w.slot, dh: +dh.toFixed(1), dyFromG: +dy.toFixed(1), level: w.level });
  }
  return { compared: rep.worms.length, off };
}
async function oneRun({ label, mapKey, countsText, mode, extra = {}, shot = null, seedNo = 1, onStart, keep = false }) {
  const t0 = Date.now();
  const counts = parseTeams(countsText);
  const expect = clamp(counts);
  const total = expect.reduce((a, b) => a + b, 0);
  const mark = g.mark();
  const rec = { label, map: mapKey, counts: countsText, expect, mode, seedNo, lease: L, at: new Date().toISOString(), ok: false };
  const st = await startTest(bodyFor(mapKey, counts, mode, extra), total, { onStart });
  if (!st.ok) { rec.error = st.error; fs.appendFileSync(RUNS, JSON.stringify(rec) + "\n"); note("run", label, "NO MATCH", st.error); return rec; }
  rec.start = { key: st.start.key, plannedWorms: st.start.plannedWorms, clamped: st.start.clamped, spawns: st.start.spawns, spawnsDebug: st.start.spawnsDebug, quickStart: st.start.quickStart };
  const c = await settle(expect, 25);
  const pr = await report(mode === "safe", 15);
  const c2 = await checkNow(expect);   // again, after the watchdog: the sticky DEAD/DROWN/HEALTH codes
  if (!isCheck(c2) || !isCheck(c)) { rec.error = `no checker verdict: ${JSON.stringify(c2).slice(0, 300)}`; rec.checkRaw = [c, c2]; }
  const tb = await g.mod("return wum.json.encode(SPAWNS.table())");
  const lines = g.melange(mark, "\\[sim\\] match|\\[spawns\\]|\\[teams\\]|\\[erg\\] test", 200);
  rec.seed = seedOf(lines);
  rec.check = { ok: c2?.ok, settled: c?.settled, pending: c2?.pending, codes: codes(c2), problems: arr(c2?.problems), notes: arr(c2?.notes), counts: c2?.counts };
  rec.invalid = badSlots(c2).length;
  rec.invalidSlots = badSlots(c2);
  const rep = pr?.spawnsReport || null;
  rec.armed = pr?.spawnsArmed;
  rec.deaths = arr(pr?.probe?.deaths).map((d) => ({ slot: d.slot ?? d.worm, cause: d.cause, turn: d.turn, tick: d.tick }));
  if (rep && mode === "safe") {
    rec.report = { ran: rep.ran, pass1At: rep.pass1At, seed: rep.seed, active: rep.active, kept: rep.kept, moved: rep.moved, unsolved: rep.unsolved, sweeps: rep.sweeps, ms: rep.ms,
      digest: rep.digest, watchDigest: rep.watchDigest, gridCells: rep.gridCells, knots: rep.knots, l4Surfaces: rep.l4Surfaces, box: rep.box, watch: rep.watch, world: rep.world,
      worms: arr(rep.worms).map((w) => ({ slot: w.slot, team: w.team, pit: w.posInTeam, codes: w.codes, level: w.level, moved: w.moved, before: w.before, after: w.after, g: w.g, spacing: w.spacing, ledge: w.ledge, sweeps: w.sweeps, state: w.state })),
      moves: arr(rep.moves) };
    rec.compare = compareReport(tb, rep);
  }
  rec.logLines = lines.filter((l) => /\[spawns\] pass|\[spawns\] unsolved|\[spawns\] watch|\[teams\] \d teams|exceed the 16-worm cap|\[sim\] match/.test(l)).map((l) => G.logMsg(l)).slice(0, 12);
  rec.table = tb;
  rec.match = await g.lua("local m=wum.game.match() return wum.json.encode({water=m.waterLevel,min=m.landMin,max=m.landMax})").catch(() => null);
  // verdict for this run
  const unsolved = rec.report ? rec.report.unsolved : null;
  const countOk = JSON.stringify(rec.start.plannedWorms) === JSON.stringify(expect) && !rec.check.codes.includes("COUNT");
  rec.countOk = countOk;
  if (rec.error) rec.ok = false;
  else if (mode === "safe") rec.ok = countOk && rec.invalid === 0 && unsolved === 0 && rec.armed === true;
  else rec.ok = countOk;   // engine: a baseline; its invalid count is recorded
  if (shot) rec.shot = await overview(shot);
  rec.sec = Math.round((Date.now() - t0) / 1000);
  fs.appendFileSync(RUNS, JSON.stringify(rec) + "\n");
  note("run", label, mode, rec.ok ? "PASS" : "FAIL", `invalid ${rec.invalid}`, rec.check.codes, rec.report ? `kept ${rec.report.kept} moved ${rec.report.moved} unsolved ${rec.report.unsolved}` : "", `seed ${rec.seed.logic}`, rec.sec + "s");
  if (!keep) { /* the next start quits it */ }
  return rec;
}

// ---------------------------------------------------------------- modes
async function areas() {
  await ensureLease("lw areas: land bounds of every Multi base");
  const list = await g.call("level.list", {});
  const bases = arr(list.bases).filter((b) => /^Multi\./.test(b.key) && (b.source || "game") === "game");
  note("bases", bases.length, bases.map((b) => b.key).join(","));
  fs.writeFileSync(`${OUT}/bases.json`, JSON.stringify(list.bases, null, 1));
  const out = [];
  for (const b of bases) {
    await ensureLease("lw areas: land bounds of every Multi base");
    const t0 = Date.now();
    // 4 teams of 1, safe: the solver's report names each team's RAND SPAWN VOLUME box, the AI grid and the WORM knots
    const st = await startTest(bodyFor(b.key, [1, 1, 1, 1], "safe"), 4);
    if (!st.ok) { out.push({ key: b.key, stem: b.stem, ok: false, error: st.error }); note("area", b.key, "no match"); continue; }
    const m = await g.lua("local m=wum.game.match() return wum.json.encode({water=m.waterLevel,min=m.landMin,max=m.landMax})");
    const dx = m.max.x - m.min.x, dz = m.max.z - m.min.z;
    const rep = (await report(true, 10))?.spawnsReport;
    const boxes = arr(rep?.boxes).map((x) => (x ? { c: x.c.map(Math.round), h: x.h.map(Math.round) } : null));
    const distinct = new Set(boxes.filter(Boolean).map((x) => JSON.stringify(x))).size;
    out.push({ key: b.key, stem: b.stem, title: b.title, ok: true, min: m.min, max: m.max, water: m.water, dx: +dx.toFixed(1), dz: +dz.toFixed(1), area: Math.round(dx * dz),
      box: rep?.box, boxes, distinctBoxes: distinct, gridCells: rep?.gridCells, knots: rep?.knots, kept: rep?.kept, moved: rep?.moved, unsolved: rep?.unsolved });
    note("area", b.key, Math.round(dx), "x", Math.round(dz), "=", Math.round(dx * dz), `box ${rep?.box} distinct ${distinct} grid ${rep?.gridCells} knots ${rep?.knots}`, `${Math.round((Date.now() - t0) / 1000)}s`);
    fs.writeFileSync(`${OUT}/areas.json`, JSON.stringify(out, null, 1));
  }
  const ok = out.filter((x) => x.ok).sort((a, b) => a.area - b.area);
  check("areas-measured", ok.length >= 10, `${ok.length} of ${bases.length} bases started; smallest ${ok.slice(0, 4).map((x) => `${x.key} ${x.area}`).join(", ")}`);
  return { bases: bases.length, measured: ok.length, smallest: ok.slice(0, 6).map((x) => ({ key: x.key, area: x.area })) };
}

const COUNTS = ["2x1", "2x4", "2x5", "2x8", "8/8/8", "7/1/8", "4x4", "8/8/8/8", "8/3/3/2"];
async function matrix() {
  const maps = String(A.maps || "").split(",").filter(Boolean);
  if (!maps.length) throw new Error("--maps k1,k2 (Multi.<map>, pack:<level>, project:<slug>)");
  const counts = A.counts ? String(A.counts).split(",") : COUNTS;
  const modes = A.modes ? String(A.modes).split(",") : ["engine", "safe"];
  const seeds = Number(A.seeds || 3);
  const plan = [];
  for (const m of maps) for (const c of counts) for (const mode of modes) {
    const n = c === "2x8" || c === "8/8/8/8" ? seeds : 1;
    for (let s = 1; s <= n; s++) plan.push({ mapKey: m, countsText: c, mode, seedNo: s });
  }
  note("matrix plan", plan.length, "runs");
  const res = [];
  for (const p of plan) {
    await ensureLease(`lw matrix ${maps.join(",")}`);
    const big = p.countsText === "2x8" || p.countsText === "8/8/8/8";
    const label = `lw-${TAG}-${countsTag(p.countsText)}-${mapTag(p.mapKey)}-${p.mode}${p.seedNo > 1 ? `-s${p.seedNo}` : ""}`;
    const r = await oneRun({ ...p, label, shot: big && (A.shots !== "off") ? label : null });
    res.push(r);
    check(label, r.ok, r.error || `invalid ${r.invalid}${r.check?.codes?.length ? ` ${r.check.codes.join("+")}` : ""}${r.report ? ` kept ${r.report.kept} moved ${r.report.moved} unsolved ${r.report.unsolved}` : ""} seed ${r.seed?.logic}`);
  }
  return { runs: res.length, pass: res.filter((r) => r.ok).length };
}

// ---------------------------------------------------------------- erg-mcp (stdio MCP client) for the bad-knot level
class Mcp {
  constructor(url) {
    this.child = spawn(NODE, [DEFAULTS.ergMcp], { env: { ...process.env, ERG_MCP_URL: url }, stdio: ["pipe", "pipe", "pipe"], windowsHide: true });
    this.id = 0; this.wait = new Map(); this.buf = "";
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
    this.err = "";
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
  async init() { await this.send("initialize", { protocolVersion: "2024-11-05", capabilities: {}, clientInfo: { name: "lw-spawns-test", version: "1" } }); this.child.stdin.write(JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized" }) + "\n"); }
  async tool(name, args = {}, timeoutMs = 180000) {
    const r = await this.send("tools/call", { name, arguments: args }, timeoutMs);
    const text = r?.content?.map((c) => c.text || "").join("") || "";
    let j; try { j = JSON.parse(text); } catch { j = { text }; }
    if (r?.isError) { const e = new Error(`${name}: ${text.slice(0, 600)}`); e.result = j; throw e; }
    return j;
  }
  close() { try { this.child.kill(); } catch { /* */ } }
}

const BAD_SLUG = "lwbadknot";
// 2 teams of 8 on Erg's knots by team: team 0 = slots 0-7 on WORM0-3 then WORM8-11, team 1 = slots 8-15 on WORM4-7 then
// WORM12-15 (luagen 0.19, two teams borrow the unused teams' knots). Ground spots are DinerMight's open floor (y ~70).
const KNOTS = [
  { worm: 0, slot: 0, kind: "good", xz: [-160, -262] },
  { worm: 1, slot: 1, kind: "solid", xz: [-500, -135], dy: -10 },
  { worm: 2, slot: 2, kind: "water", over: [1040, -300] },          // 15 above the sea, nothing under it
  { worm: 3, slot: 3, kind: "drop150", xz: [-960, -336], dy: 150 },
  { worm: 8, slot: 4, kind: "coincidentA", xz: [-100, -262] },
  { worm: 9, slot: 5, kind: "coincidentB", same: 8 },
  { worm: 10, slot: 6, kind: "good", xz: [-91, 125] },
  { worm: 11, slot: 7, kind: "good", xz: [3, 232] },
  { worm: 4, slot: 8, kind: "offmap", past: 220 },                  // x past Land.MaxBounds
  { worm: 5, slot: 9, kind: "ledge", ledge: [-548, -523] },          // the edge of a 1-unit pole top
  { worm: 6, slot: 10, kind: "good", xz: [-667, 121] },
  { worm: 7, slot: 11, kind: "good", xz: [-890, -65] },
  { worm: 12, slot: 12, kind: "good", xz: [-253, 92] },
  { worm: 13, slot: 13, kind: "good", xz: [-28, 259] },
  { worm: 14, slot: 14, kind: "good", xz: [-120, 176] },
  { worm: 15, slot: 15, kind: "good", xz: [496, 384] },
];
/** The ground under each [x, z] on DinerMight, measured in the game (landRay over a base Test): Erg's own drop sees only
 *  the voxel frames, and DinerMight's floor is not one of them. */
async function measureGround(points) {
  const st = await startTest(bodyFor("Multi.DinerMight", [1, 1], "engine"), 2);
  if (!st.ok) throw new Error("no DinerMight Test to measure the ground");
  const r = await g.lua("local m=wum.game.match() return wum.json.encode({water=m.waterLevel,max=m.landMax,min=m.landMin})");
  r.g = [];
  for (const p of points) {
    let y = false;
    for (let k = 0; k < 3 && y === false; k++) {
      const q = await g.mod(`local r=SPAWNS.ray(${p[0]},250,${p[1]},${p[0]},-300,${p[1]}) return wum.json.encode({t=r and r.t or -1})`);
      if (typeof q?.t === "number" && q.t >= 0) y = 250 - q.t * 550; else await sleep(300);
    }
    r.g.push(y);
  }
  await quitMatch();
  return r;
}
async function buildBadKnot() {
  const pts = KNOTS.filter((k) => k.xz || k.ledge).map((k) => k.xz || k.ledge);
  const meas = await measureGround(pts);
  note("ground", meas);
  const gAt = {};
  KNOTS.filter((k) => k.xz || k.ledge).forEach((k, i) => { gAt[k.worm] = meas.g[i]; });
  if (Object.values(gAt).some((v) => v === false || v == null)) throw new Error(`no ground under a knot: ${JSON.stringify(gAt)}`);
  const mcp = new Mcp(g.url());
  const log = [];
  const T = async (name, args) => { const r = await mcp.tool(name, args); log.push({ tool: name, args, result: r }); return r; };
  try {
    await mcp.init();
    await T("connect", {});
    const lb = await T("list_bases", { search: "DinerMight" });
    if (arr(lb.projects).some((p) => (p.id || p) === BAD_SLUG)) {
      if (!A.rebuild) { note("bad-knot project exists; reusing it (--rebuild to make it again)"); fs.writeFileSync(`${OUT}/badknot-build.json`, JSON.stringify(log, null, 1)); return { reused: true }; }
      await T("delete_project", { id: BAD_SLUG });
    }
    await T("new_project", { base: "Multi.DinerMight", slug: BAD_SLUG, title: "LW bad knots" });
    await T("open_project", { id: BAD_SLUG });
    const d = await T("describe_level", { limit: 3 });
    const water = d.water?.world ?? meas.water ?? 0;
    const lbx = d.landBounds || {};
    note("level", { water: d.water, landBounds: lbx, extent: d.extent });
    // the pole: a 1 x 3 x 1 block (scale 1: 20 x 60 x 20 world units) on the floor
    const ledgeK = KNOTS.find((k) => k.kind === "ledge");
    const blk = await T("add_block", { size: [1, 3, 1], material: 1, at: [ledgeK.ledge[0], gAt[ledgeK.worm] - 5, ledgeK.ledge[1]], units: "world" });
    note("pole", blk.bounds || blk);
    // first pass: every ground knot on the measured ground
    const first = KNOTS.filter((k) => k.xz).map((k) => ({ worm: k.worm, pos: [k.xz[0], gAt[k.worm] + 0.5, k.xz[1]] }));
    const p1 = await T("place_spawn_knots", { mode: "teams", spawns: first, units: "world" });
    const ground = Object.fromEntries(first.map((p) => [p.worm, p.pos]));
    // second pass: the bad ones at their bad points
    const bb = blk.bounds?.world || blk.world || blk.bounds;
    const poleTop = bb?.max ? bb.max[1] : 130, poleCx = bb?.min ? (bb.min[0] + bb.max[0]) / 2 : ledgeK.ledge[0], poleCz = bb?.min ? (bb.min[2] + bb.max[2]) / 2 : ledgeK.ledge[1];
    const halfW = bb?.min ? (bb.max[0] - bb.min[0]) / 2 : 10;
    const maxX = meas.max?.x ?? 1050;
    const second = [];
    for (const k of KNOTS) {
      if (k.dy != null) { const p = ground[k.worm]; second.push({ worm: k.worm, pos: [p[0], p[1] - 0.5 + k.dy, p[2]] }); }
      else if (k.over) second.push({ worm: k.worm, pos: [k.over[0], water + 15, k.over[1]] });
      else if (k.same != null) { const p = ground[k.same]; second.push({ worm: k.worm, pos: [p[0], p[1], p[2]] }); }
      else if (k.past) second.push({ worm: k.worm, pos: [maxX + k.past, 120, 0] });
      else if (k.ledge) second.push({ worm: k.worm, pos: [poleCx + halfW - 1, poleTop, poleCz] });
    }
    let p2;
    try { p2 = await T("place_spawn_knots", { mode: "teams", spawns: second, units: "world" }); }
    catch (e) {
      note("second pass refused, trying the off-map knot nearer", e.message.slice(0, 300));
      const k = second.find((s) => s.worm === 4); if (k) k.pos[0] = maxX + 40;
      p2 = await T("place_spawn_knots", { mode: "teams", spawns: second, units: "world" });
    }
    const sv = await T("save", {});
    await T("close", {});
    const placed = {};
    for (const p of [...arr(p1.placed), ...arr(p2.placed)]) placed[p.worm] = p.pos;
    const knots = KNOTS.map((k) => ({ ...k, pos: placed[k.worm] }));
    fs.writeFileSync(`${OUT}/badknot-build.json`, JSON.stringify({ log, knots, water, pole: blk }, null, 1));
    note("bad-knot level saved", { warnings: sv.warnings?.length, spawns: arr(sv.spawns).length, hash: sv.projectHash });
    return { knots, water, save: { warnings: sv.warnings, spawns: sv.spawns, projectHash: sv.projectHash } };
  } finally { mcp.close(); }
}
async function badknot() {
  await ensureLease("lw bad-knot Erg level: engine, safe, watchdog");
  const b = await buildBadKnot();
  const key = `project:${BAD_SLUG}`;
  const res = {};
  for (const mode of ["engine", "safe"]) {
    await ensureLease("lw bad-knot Erg level: engine, safe, watchdog");
    const label = `lw-${TAG}-2x8-badknot-${mode}`;
    res[mode] = await oneRun({ label, mapKey: key, countsText: "2x8", mode, shot: label });
  }
  // the watchdog: pass 1 leaves the over-water slot alone
  const waterSlot = KNOTS.find((k) => k.kind === "water").slot;
  {
    const label = `lw-${TAG}-2x8-badknot-watchdog`;
    res.watchdog = await oneRun({ label, mapKey: key, countsText: "2x8", mode: "safe", extra: { spawnsDebug: { skipPass1: [waterSlot] } }, shot: label });
    // a little later: the slot is alive and dry
    await sleep(8000);
    const w = await g.lua(`for _,w in ipairs(wum.game.worms()) do if w.slot==${waterSlot} then local m=wum.game.match() return wum.json.encode({alive=w.alive,h=w.health,y=w.pos.y,water=m.waterLevel}) end end return 'null'`);
    const pr = await g.call("level.test.probe", {});
    res.watchdog.later = { worm: w, deaths: arr(pr?.probe?.deaths) };
  }
  const E0 = res.engine, S = res.safe, W = res.watchdog;
  const flagged = (r) => {
    const bad = new Set(arr(r?.check?.problems).map((p) => p.slot));
    const dead = new Set(arr(r?.deaths).map((d) => d.slot));
    return KNOTS.filter((k) => k.kind !== "good" && k.kind !== "coincidentA").map((k) => ({ kind: k.kind, slot: k.slot, checker: bad.has(k.slot) ? arr(r.check.problems).filter((p) => p.slot === k.slot).map((p) => p.code).join("+") : "-", died: dead.has(k.slot) }));
  };
  const engFlags = flagged(E0);
  const solverCodes = Object.fromEntries(arr(S?.report?.worms).map((w) => [w.slot, { codes: w.codes, level: w.level, moved: w.moved }]));
  const levels = arr(S?.report?.worms).filter((w) => w.moved).map((w) => `${w.slot}:${w.codes}->${w.level}`);
  check("badknot-engine-flags", engFlags.filter((f) => f.checker !== "-" || f.died).length >= 4, JSON.stringify(engFlags));
  check("badknot-safe-0-invalid", S?.ok === true, `invalid ${S?.invalid} unsolved ${S?.report?.unsolved} moves ${levels.join(" ")}`);
  const wd = arr(W?.report?.moves).filter((m) => m.pass === "watch" && m.slot === waterSlot);
  const wworm = W?.report?.worms?.find((x) => x.slot === waterSlot);
  const wDeaths = arr(W?.later?.deaths).filter((d) => (d.slot ?? d.worm) === waterSlot);
  const wdOk = wd.length >= 1 && wworm?.level !== undefined && W?.later?.worm?.alive === true && wDeaths.length === 0 && (W?.later?.worm?.y - W?.later?.worm?.water) >= 30;
  check("badknot-watchdog", wdOk, `slot ${waterSlot} skipped in pass 1; watch moves ${JSON.stringify(wd)}; later ${JSON.stringify(W?.later?.worm)}; deaths ${wDeaths.length}; watch ${JSON.stringify(W?.report?.watch)}`);
  const sum = { build: b.knots ? "built" : "reused", knots: b.knots?.map((k) => ({ worm: k.worm, slot: k.slot, kind: k.kind, pos: k.pos })), engineFlags: engFlags, solverCodes, safeMoves: levels, watchdog: { moves: wd, later: W?.later?.worm, deaths: wDeaths } };
  fs.writeFileSync(`${OUT}/badknot.json`, JSON.stringify(sum, null, 1));
  return sum;
}

// The knot drop the engine survives at the match start: an Erg level (knots mode, WORM0-7 over DinerMight's open floor)
// with each knot `drop` above its ground, played on the engine's spawns; each worm's health once it rests.
const DROPS = [0, 60, 100, 150, 200, 300, 450, 600];
const DROP_XZ = [[-160, -262], [-91, 125], [3, 232], [-890, -65], [-253, 92], [-28, 259], [-120, 176], [496, 384]];
async function drops() {
  await ensureLease("lw knot drops at the match start");
  const slug = "lwdrops";
  const meas = await measureGround(DROP_XZ);
  note("ground", meas.g);
  const mcp = new Mcp(g.url());
  const log = [];
  try {
    await mcp.init();
    const T = async (name, args) => { const r = await mcp.tool(name, args); log.push({ tool: name, args, result: r }); return r; };
    await T("connect", {});
    const lb = await T("list_bases", { search: "DinerMight" });
    if (arr(lb.projects).some((p) => (p.id || p) === slug)) await T("delete_project", { id: slug });
    await T("new_project", { base: "Multi.DinerMight", slug, title: "LW knot drops" });
    await T("open_project", { id: slug });
    await T("place_spawn_knots", { mode: "knots", spawns: DROP_XZ.map((p, i) => ({ worm: i, pos: [p[0], meas.g[i] + 0.5 + DROPS[i], p[1]] })), units: "world" });
    await T("save", {});
    await T("close", {});
  } finally { mcp.close(); fs.writeFileSync(`${OUT}/drops-build.json`, JSON.stringify(log, null, 1)); }
  const out = [];
  for (const mode of String(A.modes || "engine").split(",")) {
    const r = await oneRun({ label: `lw-${TAG}-2x4-drops-${mode}`, mapKey: `project:${slug}`, countsText: "2x4", mode });
    await sleep(6000);
    const hp = await g.lua("local o={} for _,w in ipairs(wum.game.worms()) do o[#o+1]={slot=w.slot,h=w.health,alive=w.alive,y=w.pos.y} end return wum.json.encode(o)");
    const rows = arr(hp).filter((w) => w.slot < 8).map((w) => ({ slot: w.slot, drop: DROPS[w.slot], ground: +meas.g[w.slot].toFixed(1), y: +w.y.toFixed(1), health: w.h, alive: w.alive, moved: r.report?.worms?.find((x) => x.slot === w.slot)?.moved }));
    out.push({ mode, rows, deaths: r.deaths });
    note("drops", mode, rows.map((x) => `${x.drop}:${x.health}${x.moved ? "(moved)" : ""}`).join(" "));
    check(`drops-${mode}`, true, rows.map((x) => `drop ${x.drop} -> health ${x.health}${x.alive ? "" : " dead"}${x.moved ? " moved" : ""}`).join("; "));
  }
  fs.writeFileSync(`${OUT}/drops.json`, JSON.stringify(out, null, 1));
  return out;
}

// A close look at one spot (a checker FLOAT: what does the worm stand on?): a 2x1 engine Test on --map, worm 0 written
// at --at x,y,z (it hangs where it is written), the entities within 80, a close shot from two sides.
async function spot() {
  await ensureLease("lw spot check");
  const map = A.map || "Multi.DinerMight";
  const at = String(A.at).split(",").map(Number);
  const st = await startTest(bodyFor(map, [1, 1], "engine"), 2);
  if (!st.ok) throw new Error("no Test");
  await g.call("level.test.placeWorm", { worm: 0, pos: at });
  await sleep(1500);
  const ents = arr((await g.call("entities.list", {}))?.entities ?? (await g.call("entities.list", {})));
  const near = ents.filter((e) => e.pos && Math.hypot(e.pos[0] - at[0], e.pos[2] - at[2]) < 80).map((e) => ({ kind: e.kind, type: e.type, label: e.label, pos: e.pos }));
  const ray = await g.mod(`local x,y,z=${at[0]},${at[1]},${at[2]} return wum.json.encode({down=SPAWNS.ray(x,y+3,z,x,y-60,z),fromTop=SPAWNS.ray(x,y+200,z,x,y-60,z)})`);
  const shots = [];
  for (const [n, off] of [["s", [0, 45, -90]], ["e", [90, 45, 0]], ["top", [0, 140, -20]]]) {
    try {
      await g.call("render.camera", { pos: [at[0] + off[0], at[1] + off[1], at[2] + off[2]], target: at, fov: 50, frames: 300 });
      await sleep(700);
      const r = await E.grab(cfg, { inst: INST, info: g.info, runId: L, label: `lw-${TAG}-spot-${A.label || "x"}-${n}`, via: "render", shotsDir: `${runDir}/shots`, lease: L });
      shots.push(r.ok ? r.file : r.error);
    } catch (e) { shots.push(e.message); }
  }
  try { await g.call("render.camera", { clear: true }); } catch { /* */ }
  const res = { map, at, near, ray, shots };
  fs.writeFileSync(`${OUT}/spot-${A.label || "x"}.json`, JSON.stringify(res, null, 1));
  check(`spot-${A.label || "x"}`, true, `${near.length} entities within 80: ${near.map((e) => e.type).join(",")}`);
  return res;
}

async function round() {
  await ensureLease("lw 2x8 DinerMight: one full round of turns");
  const label = `lw-${TAG}-2x8-DinerMight-safe-round`;
  const r = await oneRun({ label, mapKey: "Multi.DinerMight", countsText: "2x8", mode: "safe", shot: `${label}-t1` });
  const seen = [];
  let last = null, first = null, sentFor = null, sentAt = 0, seenAt = Date.now();
  const t0 = Date.now();
  while (Date.now() - t0 < 9 * 60000) {
    const t = await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m.turnsStarted,team=t.team,worm=t.worm,phase=t.phase})").catch(() => null);
    if (t && t.i !== last) { seen.push(t); last = t.i; seenAt = Date.now(); if (first == null) first = t.i; note("turn", t); }
    if (first != null && last >= first + 16) break;   // turn 17 started: every worm of both teams has had its turn
    // one end per turn, in its play phase (an end sent in the intro or the settle could land in the next turn); again after
    // 15 s; a turn that shows no play phase for 25 s (a Test's first turn can run no clock) is ended all the same
    const stale = Date.now() - seenAt > 25000;
    if (t && (t.phase === "play" || stale) && (sentFor !== t.i || Date.now() - sentAt > 15000)) {
      try { await g.call("level.test.endTurn", {}); sentFor = t.i; sentAt = Date.now(); } catch (e) { note("endTurn", e.message); }
    }
    await sleep(1500);
  }
  const c = await checkNow([8, 8]);
  const pr = await g.call("level.test.probe", {});
  const deaths = arr(pr?.probe?.deaths);
  const worms = new Set(seen.slice(0, 16).map((t) => t.worm));
  const hp = await g.lua("local o={} for _,w in ipairs(wum.game.worms()) do o[#o+1]={w.slot,w.health,w.alive} end return wum.json.encode(o)");
  const rr = { label, turns: seen, distinctWorms: worms.size, check: { ok: c.ok, codes: codes(c), problems: arr(c.problems) }, deaths, health: hp, spawnRun: { ok: r.ok, invalid: r.invalid, report: r.report && { kept: r.report.kept, moved: r.report.moved, unsolved: r.report.unsolved } } };
  rr.shot = await overview(`${label}-end`);
  fs.writeFileSync(`${OUT}/round.json`, JSON.stringify(rr, null, 1));
  fs.appendFileSync(RUNS, JSON.stringify({ label, kind: "round", ...rr }) + "\n");
  const noBad = deaths.filter((d) => /drown|fall/.test(d.cause)).length === 0;
  check("round1-16-turns", first != null && last >= first + 16 && worms.size === 16, `turns ${first}..${last}, ${seen.length} seen, ${worms.size} distinct worms`);
  check("round1-no-drown-fall", noBad && !codes(c).some((x) => /DEAD|DROWN|HEALTH/.test(x)), `deaths ${JSON.stringify(deaths)} codes ${codes(c).join("+")}`);
  check("round1-spawn-run", r.ok, `invalid ${r.invalid} unsolved ${r.report?.unsolved}`);
  return rr;
}

async function video() {
  await ensureLease("lw 2x8 spawn video");
  const label = `lw-${TAG}-2x8-DinerMight-safe-video`;
  let vid = null;
  const r = await oneRun({
    label, mapKey: "Multi.DinerMight", countsText: "2x8", mode: "safe",
    onStart: () => { vid = E.video(cfg, { inst: INST, info: g.info, runId: L, label, seconds: 10, startOn: /\[spawns\] pass 1/, startOnTimeoutSec: 90 }); },
  });
  const v = vid ? await vid : { ok: false, error: "no video started" };
  note("video", v.ok, v.file, v.error || "");
  check("video-2x8-spawn", v.ok && (v.frames || 0) > 100, `${v.file} frames ${v.frames}`);
  check("video-run", r.ok, `invalid ${r.invalid} unsolved ${r.report?.unsolved}`);
  return { video: v.ok ? v.file : null, frames: v.frames, run: r.ok };
}

function table() {
  const runs = fs.existsSync(RUNS) ? fs.readFileSync(RUNS, "utf8").split("\n").filter(Boolean).map((l) => JSON.parse(l)) : [];
  const rows = runs.filter((r) => r.mode);
  const key = (r) => `${r.map}|${r.counts}|${r.mode}`;
  const groups = new Map();
  for (const r of rows) { const k = key(r); if (!groups.has(k)) groups.set(k, []); groups.get(k).push(r); }
  const out = [];
  for (const [k, rs] of groups) {
    const [map, counts, mode] = k.split("|");
    const last = rs.filter((r) => !r.error);
    out.push({ map, counts, mode, runs: rs.length, matched: last.length, ok: last.length > 0 && last.every((r) => r.ok), invalid: last.map((r) => r.invalid), unsolved: last.map((r) => r.report?.unsolved ?? "-"), moved: last.map((r) => r.report?.moved ?? "-"), seeds: last.map((r) => r.seed?.logic), planned: last[0]?.start?.plannedWorms, codes: [...new Set(last.flatMap((r) => r.check?.codes || []))] });
  }
  fs.writeFileSync(`${OUT}/table.json`, JSON.stringify(out, null, 1));
  return { rows: out.length, out: `${OUT}/table.json` };
}

let res = {}, failed = null;
const MODES = { areas, matrix, badknot, round, drops, spot, video, table: async () => table() };
try {
  // several modes in one lease: "badknot,spot,round,video"
  for (const m of String(MODE || "").split(",")) {
    if (!MODES[m]) throw new Error("usage: lw-spawns-test.mjs areas|matrix|badknot|drops|spot|round|video|table[,...] [--maps ..] [--out D]");
    res[m] = await MODES[m]();
  }
} catch (e) {
  failed = e;
  note("FAILED", e.stack || e.message);
  check("scenario-error", false, e.message);
} finally {
  await endLease();
}
const summary = { ok: !failed, mode: MODE, out: OUT, leases: leases.map((l) => ({ id: l.id, checks: l.checks.length, failed: l.checks.filter((c) => !c.pass).map((c) => c.name), verdict: l.verdict })), result: res, error: failed?.message };
fs.writeFileSync(`${OUT}/${String(MODE).replace(/,/g, "+")}-summary.json`, JSON.stringify(summary, null, 1));
console.log(JSON.stringify(summary));
if (failed) process.exitCode = 1;
