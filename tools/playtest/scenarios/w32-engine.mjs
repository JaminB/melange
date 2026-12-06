// w32-engine.mjs: in-game checks of the 32-worm engine layer (task w32-engine; docs/w32-re.md "Engine layer"). Each
// phase takes one solo lease (W by default), deploys a build with va-probe, va-spawns (the 32-slot checker) and va-kit,
// and drives an Erg Test Quick Game (level.test, human teams) on DinerMight. The engine state comes from the
// `teams.w32` verb ([w32] status {...}: ready, mode, handles, active mask, team digits, ActiveWormIndex).
//
//   node w32-engine.mjs a   8/8/8/8 with slots 32: 32 active, ActiveWormIndex covers 0..31 over >= 33 turns
//                           (level.test.endTurn), no kMaxWorms / CommentService / actor assert, the camera on slots 16+
//                           (shots), the test_state ammo read in 32-mode, then quit: mode 16 and Active 16..31 cleared
//   node w32-engine.mjs b   4/4/4/4 without slots (engine spawns): mode 16, the [teams] / [rules] lines and the jlog
//                           applied records for a comparison (--build <0.19 dist> and --worms32 0 give the baselines),
//                           the test_state ammo read in 16-mode
//   node w32-engine.mjs c   2x8 with slots 32: mode 32, 16 active, 12 turns
//
// Flags: --build <dist> (default melange-wt-020's dist-va-w32, the integration build; w32-engine ran dist-va-w32eng), --inst W, --worms32 0|1, --tag <name>,
// --out <dir>, --turns N, --minutes N, --spawns safe|engine. pt is the integration worktree's (melange-wt-020).
import fs from "node:fs";
import { spawnSync } from "node:child_process";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";

const PT = "C:/Users/Jamin/Desktop/melange-wt-020/tools/playtest/pt.mjs";
const NODE = process.execPath;
const argv = process.argv.slice(2);
const A = { _: [] };
for (let i = 0; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const PHASE = String(A._[0] || "a").toLowerCase();
const TAG = String(A.tag || PHASE);
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-engine`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${TAG}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const INST = String(A.inst || "W");
const DESKTOP = "C:/Users/Jamin/Desktop";
const BUILD = String(A.build || `${DESKTOP}/melange-wt-020/dist-va-w32`);
const MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
};
const REC = { phase: PHASE, tag: TAG, inst: INST, build: BUILD, worms32: A.worms32 ?? "1", checks: {} };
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
  x.events = (since, cat, grep, limit = 200) => G.readLogs(cfg, inst, info, { since, src: "events", cat, grep, limit }).records;
  /** [w32] status {...} through the automation verb (in process, no pt spawn) */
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
    const r = pt(["lease", "--inst", INST, "--guards", A.guards || "on,matchStarted", "--max-minutes", String(A.minutes || 30), "--agent", "w32-engine", "--purpose", purpose, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L, purpose);
  REC.lease = L;
  const mods = Object.entries(MODS).map(([k, v]) => `${k}=${v}`).join(",");
  const dargs = ["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", Object.keys(MODS).join(","), "--exempt", "va-probe,va-spawns",
    "--ini", `Rules.Dir=Melange/rules-w32-engine-${TAG}`, "--ini", "Erg.ProjectsDir=Melange/erg-w32-engine", "--ini", "Testing.Enabled=1"];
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
  try { await g.call("level.test.quit", {}); } catch { /* */ }
  try { g?.conn?.close?.(); } catch { /* */ }
  const col = pt(["collect", "--lease", L, "--scenario", `w32-engine-${TAG}`, "--worktree", `${DESKTOP}/melange-wt-020`], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", L], 240);
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", r.save?.changed);
  REC.release = { ok: r.ok, save: r.save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(REC.checks).flatMap(([k, v]) => ["--check", `${k.replace(/[=]/g, "-")}=${v.pass ? "pass" : "fail"}:${String(typeof v.detail === "string" ? v.detail : JSON.stringify(v.detail)).slice(0, 200).replace(/[\r\n]/g, " ")}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-engine-${TAG}`, ...checks, "--finish"], 240);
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
  const body = { base: A.map || "Multi.DinerMight", teams: counts.map((n) => ({ human: true, worms: n })), spawns: A.spawns || "safe", ...extra };
  const r = await g.call("level.test", body, 30000);
  note("level.test", JSON.stringify(r).slice(0, 400));
  REC.levelTest = r;
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = await probe(); if (p?.playing) return { r, p }; }
  return { r, p: null };
}
async function turnNow() {
  try { return await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m.turnsStarted,team=t.team,worm=t.worm,phase=t.phase})"); }
  catch (e) { note("turn read", e.message); return null; }
}
const asserts = (mark) => g.melange(mark, "ASSERT|[Aa]ssert|kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|Unhandled|exception|HANG", 200);
const fatal = (lines) => lines.filter((l) => /kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|Unhandled|exception/.test(l));
async function testState() {
  try {
    const r = await g.call("mcp.call", { name: "test_state", arguments: {} }, 20000);
    const t = r?.content?.[0]?.text ?? r?.text ?? JSON.stringify(r);
    try { return JSON.parse(t); } catch { return { raw: String(t).slice(0, 400) }; }
  } catch (e) { return { error: e.message }; }
}
async function shot(label) {
  const r = pt(["grab", "--lease", L, "--inst", INST, "--label", `w32-engine-${label}`], 90);
  note("shot", label, r.file || r.error || JSON.stringify(r).slice(0, 200));
  return r.file || null;
}

// Ends turns with level.test.endTurn until `want` turns were seen; reads teams.w32 at each new turn.
async function turns(want, shotsAt = [], onTurn = null) {
  const seen = [];
  let last = null, sentFor = null, sentAt = 0, seenAt = Date.now();
  const t0 = Date.now();
  const shots = [];
  while (Date.now() - t0 < Number(A.tmin || 14) * 60000) {
    const t = await turnNow();
    if (t && t.i !== last && t.phase !== "between") {
      const st = await g.w32();
      last = t.i; seenAt = Date.now();
      const row = { i: t.i, team: t.team, phase: t.phase, activeWorm: st?.activeWorm, active: st?.active, mode: st?.mode };
      seen.push(row);
      note("turn", row);
      if (onTurn) await onTurn(row);
      if (shotsAt.length && st && st.activeWorm >= 16 && shots.length < shotsAt.length && st.activeWorm >= shotsAt[shots.length]) {
        await sleep(2500);
        const f = await shot(`${TAG}-slot${st.activeWorm}`);
        shots.push({ slot: st.activeWorm, file: f });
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

// ------------------------------------------------------------------------------------------------------------ phases
async function phaseA() {
  await takeLease("w32-engine a: 8/8/8/8 slots 32 rotation");
  const boot = await g.w32();
  REC.statusBoot = boot;
  check("ready-at-boot", boot?.ready === true && boot?.handles === 48 && boot?.mode === 16, boot);
  const mark = g.mark();
  const { r, p } = await startTest([8, 8, 8, 8], { slots: 32 });
  check("level.test slots 32", r?.slots === 32 && !!p, { slots: r?.slots, planned: r?.plannedWorms, playing: !!p });
  if (!p) return;
  await sleep(4000);
  const s0 = await g.w32();
  REC.statusStart = s0;
  check("32 active at start", s0?.mode === 32 && s0?.active === 32 && s0?.activeMask === "ffffffff", { mode: s0?.mode, active: s0?.active, mask: s0?.activeMask, teams: s0?.teams });
  REC.startLines = g.melange(mark, "\\[w32\\]|\\[teams\\]|\\[spawns\\] pass|late switch", 80);
  check("no late switch", !REC.startLines.some((l) => /late switch/.test(l)), REC.startLines.filter((l) => /w32/.test(l)).slice(0, 6).join(" | "));
  REC.checker = await spawnsCheck([8, 8, 8, 8]);
  note("checker", JSON.stringify(REC.checker).slice(0, 600));
  await shot(`${TAG}-start`);
  const want = Number(A.turns || 34);
  // the test_state ammo read needs an active worm the snapshot knows (slots 0..15 on a core without the w32 sim layer)
  const T = await turns(want, [16, 24], async (row) => {
    if (REC.testState32 || !(row.activeWorm >= 0 && row.activeWorm < 16)) return;
    await sleep(1500);
    REC.testState32 = await testState();
    const inv = REC.testState32?.inventory;
    check("test_state ammo 32-mode", Array.isArray(inv) && inv.length > 0,
      { worm: row.activeWorm, inventory: Array.isArray(inv) ? inv.length : inv, err: REC.testState32?.error || REC.testState32?.raw });
  });
  REC.turns = T.seen;
  REC.shots = T.shots;
  const workers = new Set(T.seen.map((x) => x.activeWorm).filter((x) => typeof x === "number" && x >= 0));
  const missing = [...Array(32).keys()].filter((k) => !workers.has(k));
  check("ActiveWormIndex covers 0..31", T.seen.length >= 33 && missing.length === 0, { turns: T.seen.length, missing });
  check("camera on slot 16+ (shot)", T.shots.some((s) => s.slot >= 16 && s.file), T.shots);
  const errs = asserts(mark);
  REC.asserts = errs;
  check("no kMaxWorms/CommentService/actor assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
  REC.statusEnd = await g.w32();
  const q = await quitMatch();
  await sleep(2500);
  const sQuit = await g.w32();
  REC.statusQuit = sQuit;
  check("quit: mode 16, Active 16..31 cleared", q && sQuit?.mode === 16 && sQuit?.active16plus === 0, { mode: sQuit?.mode, active16plus: sQuit?.active16plus, switches: sQuit?.switches });
}

async function phaseB() {
  await takeLease(`w32-engine b (${TAG}): 4/4/4/4 without slots`);
  const boot = await g.w32();
  REC.statusBoot = boot;
  const mark = g.mark();
  const { r, p } = await startTest([4, 4, 4, 4], { spawns: A.spawns || "engine" });
  check("level.test 4x4", !!p && (r?.slots === undefined || r?.slots === 16), { slots: r?.slots, planned: r?.plannedWorms });
  if (!p) return;
  await sleep(5000);
  const s = await g.w32();
  REC.status = s;
  check("w32 mode 16 (or no layer)", !s || s.mode === 16, { mode: s?.mode, ready: s?.ready, off: s?.off, active: s?.active });
  REC.lines = g.melange(mark, "\\[teams\\]|\\[rules\\]|\\[spawns\\]|\\[w32\\]|\\[erg\\] test|\\[sim\\] match", 120);
  REC.jlog = g.events(mark, "teams", null, 50);
  REC.testState16 = await testState();
  const inv = REC.testState16?.inventory;
  check("test_state ammo 16-mode", Array.isArray(inv) && inv.length > 0, { inventory: Array.isArray(inv) ? inv.length : inv, err: REC.testState16?.error || REC.testState16?.raw });
  const T = await turns(Number(A.turns || 4));
  REC.turns = T.seen;
  const errs = asserts(mark);
  REC.asserts = errs;
  check("no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
}

async function phaseC() {
  await takeLease("w32-engine c: 2x8 slots 32");
  const mark = g.mark();
  const { r, p } = await startTest([8, 8], { slots: 32 });
  check("level.test 2x8 slots 32", r?.slots === 32 && !!p, { slots: r?.slots, planned: r?.plannedWorms });
  if (!p) return;
  await sleep(4000);
  const s = await g.w32();
  REC.statusStart = s;
  check("mode 32, 16 active", s?.mode === 32 && s?.active === 16, { mode: s?.mode, active: s?.active, mask: s?.activeMask, teams: s?.teams });
  REC.checker = await spawnsCheck([8, 8]);
  note("checker", JSON.stringify(REC.checker).slice(0, 600));
  check("checker 0 invalid", REC.checker?.ok === true, { ok: REC.checker?.ok, problems: Array.isArray(REC.checker?.problems) ? REC.checker.problems.slice(0, 4) : [] });
  const T = await turns(Number(A.turns || 12));
  REC.turns = T.seen;
  check("12 turns", T.seen.length >= 12, { turns: T.seen.length, workers: [...new Set(T.seen.map((x) => x.activeWorm))] });
  const errs = asserts(mark);
  REC.asserts = errs;
  check("no fatal assert", fatal(errs).length === 0, { asserts: errs.length, fatal: fatal(errs).slice(0, 4) });
}

try {
  if (PHASE === "a") await phaseA();
  else if (PHASE === "b") await phaseB();
  else if (PHASE === "c") await phaseC();
  else throw new Error(`unknown phase ${PHASE}`);
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
} finally {
  await endLease();
  fs.writeFileSync(`${OUT}/${TAG}.json`, JSON.stringify(REC, null, 1));
  note("done", TAG, Object.entries(REC.checks).map(([k, v]) => `${k}:${v.pass ? "PASS" : "FAIL"}`).join(", "));
}
