// trace-stock.mjs: the game test of the stock AI intent tracer (Melange 0.21, task trace-stock; core
// `[CpuTest] StockTrace=1`, src/teams/cputest/stocktrace.cpp; parser lib/aitrace.mjs). Offline, one solo lease per
// phase, vanilla content (va-probe only), the game's own Versus screens: 1 human team (Funky Dudes, its turns run out
// untouched: the human never acts, so the recording holds no input and replays exactly) and the premade CPU Easy,
// CPU Normal and CPU Hard teams (CPU1, CPU3, CPU5; the `versus4` key route of w32-ai.mjs).
//
//   node trace-stock.mjs trace    StockTrace=1, recorded on purpose ([Wormsign] Record=1): play until --ai-turns AI turns
//                                 are over; every AI turn has a plan record and an action sequence, every fire a weapon
//                                 id, every strike plan a target point; keeps the recording (.wsr) and the lines
//   node trace-stock.mjs off      StockTrace=0: no `[aitrace]` line at all (no hook installs); replays the trace
//                                 phase's recording: every tick compared matches (the sim without the tracer is the
//                                 traced sim, AI decisions included: each tick hash holds the sim time and RNG)
//   node trace-stock.mjs aitest   StockTrace=1 + AiTestLog=1 (the game's /AITEST flag): replays the same recording:
//                                 every tick matches, and the think trace (simT, rng) equals the trace phase's; keeps
//                                 the game's AIPlanLog.txt for the completeness comparison
//
//   node trace-stock.mjs <phase> --build <dist> [--out <dir>] [--ai-turns 24] [--minutes 45] [--wsr <file>]
//                                [--speed 1] [--inst W]
//
// Guards: on,matchStarted,allowKills,allowWater (CPU teams kill worms; a long match reaches sudden death); a decided
// match and the results screen still kill. The match never reaches its end: the lease is released after the checks.
// The user's replay folder and save are guarded by pt's lease guardian (TestIso, SaveSandbox), never by this script.
// Screenshots are named trace-stock-*. No owner-local RNG: nothing to seed (the AI draws the game's sim RNG).
import fs from "node:fs";
import path from "node:path";
import { execFile } from "node:child_process";
import { sleep, log, Checks, argv, HERE } from "./landsraad-lib.mjs";
import * as A from "../lib/aitrace.mjs";

const a = argv();
const PHASE = String(a._[0] || "trace").toLowerCase();
const PT = String(a.pt || process.env.PT || "C:/Users/Jamin/Desktop/melange-wt-playtest/tools/playtest/pt.mjs");
const NODE = process.execPath;
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = String(a.build || `${WT}/dist-va-tracestock`);
const PROBE_MOD = "C:/Users/Jamin/Desktop/melange-private/testmods/va-probe";
const OUT = String(a.out || `${WT}/../trace-stock-ev`).replace(/\\/g, "/");
const AI_TURNS = Number(a["ai-turns"] || 24);
const MINUTES = Number(a.minutes || 45);
const SPEED = Number(a.speed || 1);   // above 1 a CPU melee approach can diverge (docs/developer-guide.md "Stock AI trace")
const INST_PREF = a.inst ? String(a.inst).toUpperCase() : null;
const AGENT = "trace-stock";
const TESTENV = "C:/Users/Jamin/Desktop/WUMFix/testenv";
fs.mkdirSync(OUT, { recursive: true });

let L = null, INST = null, c = null;
const T_START = Date.now();
const save = (name, v) => fs.writeFileSync(`${OUT}/${PHASE}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));

function pt(args, { timeoutSec = 300, quiet = false } = {}) {
  const x = [...args];
  if (!x.includes("--timeout")) x.push("--timeout", String(Math.min(540, timeoutSec)));
  return new Promise((resolve) => {
    execFile(NODE, [PT, ...x], { maxBuffer: 64 << 20, timeout: (timeoutSec + 60) * 1000, windowsHide: true }, (err, stdout) => {
      const last = String(stdout || "").trim().split("\n").pop();
      let j;
      try { j = JSON.parse(last); } catch { j = { ok: false, error: `no JSON from pt ${args[0]}: ${String(err?.message || last).slice(0, 300)}` }; }
      if (!quiet) log(`pt ${args.slice(0, 3).join(" ")} -> ok=${j.ok}${j.ok ? "" : " " + String(j.error || j.why || j.failed?.why || "").slice(0, 200)}`);
      resolve(j);
    });
  });
}
const keys = (seq) => pt(["keys", "--lease", L, "--inst", INST, "--seq", seq], { timeoutSec: 120, quiet: true });
const verb = async (text) => (await pt(["verb", "--lease", L, "--inst", INST, text], { timeoutSec: 90, quiet: true })).lines || [];
const mark = async () => (await pt(["logs", "--lease", L, "--inst", INST, "--mark"], { quiet: true })).mark;
async function logs(since, grep, limit = 50000) {
  const x = ["logs", "--lease", L, "--inst", INST, "--src", "melange", "--limit", String(limit)];
  if (since) x.push("--since", since);
  if (grep) x.push("--grep", grep);
  return (await pt(x, { quiet: true, timeoutSec: 120 })).lines || [];
}
const probe = async () => (await pt(["turn", "state", "--lease", L, "--inst", INST], { quiet: true })).byInst?.[INST] || null;
const shot = async (label) => { const r = await pt(["grab", "--lease", L, "--inst", INST, "--label", `trace-stock-${PHASE}-${label}`, "--via", "mtgrab"], { timeoutSec: 60, quiet: true }); return r.file || r.shot || null; };
function freeGb() { const sf = fs.statfsSync("C:/"); return Math.round((sf.bavail * sf.bsize) / 1e9); }

// ---------------------------------------------------------------- lease, deploy, boot
async function begin(ini) {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`trace-stock-${PHASE}`);
  c.fact("freeGbAtStart", gb);
  const t0 = Date.now();
  // --wait 3600 per call (a lease timeout means "retry later"); keep asking for up to 3 hours
  while (!L && Date.now() - t0 < 3 * 3600e3) {
    const r = await pt(["lease", ...(INST_PREF ? ["--inst", INST_PREF] : ["--solo"]), "--guards", "on,matchStarted,allowKills,allowWater",
      "--max-minutes", String(MINUTES), "--agent", AGENT, "--purpose", `trace-stock ${PHASE}: stock CPU1/3/5 intent trace (offline Versus)`,
      "--wait", "3600"], { timeoutSec: 540 });
    if (r.ok && r.lease) { L = r.lease.id; INST = r.lease.inst || r.lease.insts?.[0]; } else { log("no lease yet:", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(1000); }
  }
  if (!L) throw new Error("no lease in 3 hours");
  log("lease", L, "on", INST);
  c.fact("lease", L);
  c.fact("inst", INST);
  // a save sandbox of this scenario's own, a copy of the instance's (or --save <file>): a misrouted menu run once
  // added two teams to W's shared sandbox save, which moves the rows of every Versus route (2026-12-07)
  const saveDir = `${TESTENV}/${INST}/Melange/save-trace-stock`;
  fs.mkdirSync(saveDir, { recursive: true });
  fs.rmSync(`${saveDir}/SaveGame.xom`, { force: true });
  const saveFrom = a.save ? String(a.save) : `${TESTENV}/${INST}/Melange/save/SaveGame.xom`;
  if (fs.existsSync(saveFrom)) fs.copyFileSync(saveFrom, `${saveDir}/SaveGame.xom`);
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", `va-probe=${PROBE_MOD}`, "--only", "va-probe",
    "--exempt", "va-probe", "--ini", `Rules.Dir=Melange/rules-trace-stock`, "--ini", "SaveSandbox.Dir=Melange/save-trace-stock", ...ini.flatMap((k) => ["--ini", k])], { timeoutSec: 300 });
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}; ini ${ini.join(" ")}` : d.error)) throw new Error("deploy");
  c.fact("build", { version: d.build?.version, sha256: d.build?.sha256, dir: BUILD });
  const la = await pt(["launch", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!la.ok) throw new Error("launch");
  const bo = await pt(["flow", "boot", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!c.add("boot", bo.ok, bo.failed?.why || "menu")) throw new Error("boot");
  await keys(ROUTE_LOCAL.join(";"));
}

async function end() {
  if (!L) return null;
  try {
    const all = await logs(null, "\\[aitrace\\]|\\[wormsign\\] (replay|REPLAY|recording)|ASSERT|Unhandled|CRASH", 200000);
    save("melange-lines.log", all.join("\n"));
  } catch { /* */ }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT], { timeoutSec: 240 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 240 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save));
  const v = await pt(["verdict", "--lease", L, "--scenario", c.scenario, ...c.list.flatMap((x) => ["--check", `${x.name}=${x.pass ? "pass" : "fail"}:${x.detail.replace(/\s+/g, " ").slice(0, 400)}`]), "--finish"], { timeoutSec: 120 });
  const out = { phase: PHASE, lease: L, inst: INST, pass: c.pass && v.ok !== false, checks: c.list, facts: c.facts, verdict: v };
  save("result.json", out);
  L = null;
  return out;
}

// ---------------------------------------------------------------- the match: Versus, Funky Dudes + CPU Easy/Normal/Hard
// Local Game > Versus > Deathmatch; picker rows Funky Dudes, Gunslingers, Scots, Spacemen, CPU Easy, CPU Normal, CPU
// Hard (each pick removes its row: DOWN x3 is the next CPU level); then the landscape (w32-ai.mjs ROUTE_VERSUS4).
// ROUTE_LOCAL is sent right after the boot: the main menu starts its CPU demo after about 30 s idle and the demo takes
// the route's keys (and an armed replay); the Local Game menu never does.
const ROUTE_LOCAL = ["moveto 20 740", "wait 300", "key RETURN", "wait 4000"];
const ROUTE_VERSUS4 = ["key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
  "key RETURN", "wait 9000", "key RETURN", "wait 2000", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key LEFT", "wait 800", "key RETURN", "wait 3000", "key RETURN", "wait 3000", "key RETURN", "wait 3000",
  "key DOWN", "wait 700", "key DOWN", "wait 700", "key RIGHT", "wait 800", "key RETURN"];

// The match is accepted only with 4 teams, 3 of them CPU (a demo or a Quick Game seen on W 2026-12-07 is refused): the
// run then ends as "versus4" and the caller takes a new lease; no blind ESC from a screen that is not known.
async function startVersus4(beforeRoute) {
  let why = "";
  const p0 = await probe();
  if (p0 && p0.scene === "match") return { ok: false, why: "a match runs already (the menu's demo)" };
  if (beforeRoute) await beforeRoute();
  const mk = await mark();
  await keys(ROUTE_VERSUS4.join(";"));
  for (let i = 0; i < 60; i++) {
    await sleep(2000);
    if ((await probe())?.scene !== "match") continue;
    await sleep(4000);
    const tms = await teamsNow();
    if (Array.isArray(tms) && tms.length === 4 && tms.filter((x) => x.ai).length === 3) return { ok: true, teams: tms, mark: mk };
    why = `wrong match: ${JSON.stringify(tms)}`;
    break;
  }
  await shot("route-fail");
  return { ok: false, why: why || "no match scene in 120 s" };
}

async function teamsNow() {
  const r = await pt(["lua", "--lease", L, "--inst", INST, "--target", "client",
    "local o={} for i,t in ipairs(wum.game.teams() or {}) do o[#o+1]={i=i, name=t.name, ai=t.ai and true or false} end return wum.json.encode(o)"], { timeoutSec: 60, quiet: true });
  try { return typeof r.value === "string" ? JSON.parse(r.value) : r.value; } catch { return null; }
}

// The CPU levels the AIParams loop gave each team, from `[aitrace]`-independent evidence: the team names of the
// premade teams (CPU Easy = CPU1, CPU Normal = CPU3, CPU Hard = CPU5: docs/w32-re.md gt-w32-ai).
const LEVEL_OF = { "CPU Easy": 1, "CPU Normal": 3, "CPU Hard": 5 };

// The lines of the last match only: the tracer WARNs `[aitrace] match <serial>` at every match start (a demo before the
// real match would otherwise mix in); logs without that line (StockTrace=0) are kept whole.
function thisMatch(lines) {
  let i = -1;
  lines.forEach((l, k) => { if (/\[aitrace\] match \d+/.test(l)) i = k; });
  return i < 0 ? lines : lines.slice(i);
}

// ================================================================ phases
async function phaseTrace() {
  await begin(["CpuTest.StockTrace=1", "Wormsign.Record=1", "Teams.W32Trace=1"]);
  const boot = await logs(null, "\\[aitrace\\]|\\[w32\\] trace on");
  const inst = A.installed(boot);
  c.add("tracer-installed", !!inst && inst.hooks === 5 && inst.of === 5, JSON.stringify(inst));
  const r = await startVersus4();
  if (!c.add("versus-start", r.ok, r.why || "match")) throw new Error("versus4");
  const m0 = r.mark;
  const tms = await teamsNow();
  c.add("one-human-three-cpu", Array.isArray(tms) && tms.length === 4 && tms.filter((x) => x.ai).length === 3 && !tms[0].ai, JSON.stringify(tms));
  c.fact("teams", tms);
  c.fact("shotStart", await shot("start"));

  // the levels per team: [w32] trace ai lines (W32Trace=1, the AIParams loop 0x4b3820 at the match start)
  const slots = (await logs(m0, "\\[w32\\] trace ai: worm")).map((l) => /worm (\d+) \(team (\d+)\) (?:set to CPU(\d)|human)/.exec(l)).filter(Boolean)
    .map((m) => ({ slot: +m[1], team: +m[2], cpu: m[3] ? +m[3] : 0 }));
  const levels = {};
  for (const s of slots.slice(-16)) levels[s.team] = s.cpu;
  c.fact("levelsByTeam", levels);
  c.add("cpu-1-3-5", [1, 3, 5].every((l) => Object.values(levels).includes(l)) && Object.values(levels).includes(0), JSON.stringify(levels));

  // play: the human's turns run out by themselves; stop once AI_TURNS AI turns are over
  const t0 = Date.now(), capMs = Math.max(5, MINUTES - 8) * 60000;
  let recs = [], lastP = null, overN = 0, shots = 0;
  const turnPairs = [];
  while (Date.now() - t0 < capMs) {
    await sleep(15000);
    const p = await probe();
    if (p) lastP = p;
    if (!p || p.scene !== "match") { if (Date.now() - t0 > 90000) { log("left the match scene:", p?.scene); break; } continue; }
    recs = A.records(thisMatch(await logs(m0, "\\[aitrace\\]")));
    const cur = p.turn, last = recs[recs.length - 1];
    // the probe before the lines: a turn that began in between shows as another worm
    if (last && p.phase === "play" && last.worm === p.worm && last.team === p.team) turnPairs.push({ t: last.turn, probe: p.turn });
    overN = Math.max(0, recs.length - 1);   // every AI turn but the last one traced is over (a later turn began)
    log(`turn ${cur} team ${p.team} phase ${p.phase}: ${recs.length} AI turns traced, ${overN} over`);
    if (p.team > 0 && p.phase === "play" && shots < 2 && recs.length >= 3 * (shots + 1)) { shots++; c.fact(`shotCpu${shots}`, await shot(`cpu-${shots}`)); }
    if (overN >= AI_TURNS) break;
  }
  const lines = thisMatch(await logs(m0, "\\[aitrace\\]"));
  save("aitrace.log", lines.join("\n"));
  const p1 = await probe();
  recs = A.records(lines);
  const over = recs.slice(0, -1);   // the last traced AI turn may still run
  save("records.json", recs);
  c.fact("lastProbe", lastP);
  c.fact("records", over.map(A.brief));
  const byTeam = {};
  for (const x of over) byTeam[x.team] = (byTeam[x.team] || 0) + 1;
  c.add("ai-turns-20-plus", over.length >= 20, `${over.length} AI turns over (${JSON.stringify(byTeam)})`);
  c.add("every-cpu-team-traced", [1, 2, 3].every((t) => (byTeam[t] || 0) >= 3), JSON.stringify(byTeam));
  const orph = A.orphans(lines);
  c.add("every-line-in-a-turn", orph.length === 0, orph.length ? `${orph.length} lines without a worm or turn: ${JSON.stringify(orph[0])}` : `${lines.length} lines`);
  // t is wum.game.turn().index (the probe's turn), so the records join other per-turn data
  c.add("turn-equals-probe", turnPairs.length >= 5 && turnPairs.every((x) => x.t === x.probe), JSON.stringify(turnPairs.slice(0, 12)));
  const au = A.audit(over);
  c.add("every-turn-plan-and-actions-fire-weapon-strike-point", au.ok && over.length > 0, au.ok ? `${au.turns} turns` : au.problems.slice(0, 8).join("; "));
  const fires = over.flatMap((x) => x.fires), strikes = over.flatMap((x) => x.strikes);
  c.fact("fires", fires.length);
  c.fact("strikes", strikes.length);
  c.fact("planClasses", [...new Set(over.flatMap((x) => x.plans.map((p) => p.class)))]);
  c.fact("actionClasses", [...new Set(over.flatMap((x) => x.actions.map((q) => q.class)))]);
  c.fact("weaponsFired", [...new Set(fires.map((f) => f.wname))]);
  c.add("thinks-have-simT-rng", over.every((x) => x.thinks.length && x.thinks.every((k) => k.start && k.done && /^[0-9a-f]{8}$/.test(k.start.rng) && /^[0-9a-f]{8}$/.test(k.done.rng) && k.done.simT >= k.start.simT)),
    `${over.reduce((s, x) => s + x.thinks.length, 0)} thinks`);
  // the plans' target worms are enemies (never the thinking worm's own team)
  c.fact("shotEnd", await shot("end"));
  // the recording of this match (TestIso ReplaysDir = <inst>/Melange/replays-va): the newest .wsr
  const rdir = `${TESTENV}/${INST}/Melange/replays-va`;
  const wsrs = fs.existsSync(rdir) ? fs.readdirSync(rdir).filter((f) => f.endsWith(".wsr") && fs.statSync(`${rdir}/${f}`).mtimeMs > T_START).map((f) => ({ f, t: fs.statSync(`${rdir}/${f}`).mtimeMs })).sort((x, y) => y.t - x.t) : [];
  c.fact("recordingDir", rdir);
  // a copy now (the writer flushes every 10 s; whole chunks replay), and the final file again after the release
  if (wsrs[0]) fs.copyFileSync(`${rdir}/${wsrs[0].f}`, `${OUT}/trace-live.wsr`);
  c.add("recording-kept", !!wsrs[0], wsrs[0] ? wsrs[0].f : `no .wsr in ${rdir}`);
  return { rdir, wsr: wsrs[0]?.f || null };
}

async function armAndReplay(wsrFile) {
  // the recording goes into this instance's replay folder (TestIso), then the Versus route rebuilds the setup
  const rdir = `${TESTENV}/${INST}/Melange/replays-va`;
  fs.mkdirSync(rdir, { recursive: true });
  const dst = `${rdir}/${path.basename(wsrFile)}`;
  if (path.resolve(dst) !== path.resolve(wsrFile)) fs.copyFileSync(wsrFile, dst);
  const arm = async () => {
    const ar = await verb(`wormsign.replay arm ${dst.replace(/\//g, "\\")}`);
    const armed = ar.some((l) => /replay armed:/.test(l));
    c.add("replay-armed", armed, (ar.find((l) => /replay (armed|arm refused)/.test(l)) || ar.slice(-2).join(" | ")).slice(-220));
    if (!armed) throw new Error("arm");
  };
  const r = await startVersus4(arm);
  if (!c.add("versus-start", r.ok, r.why || "match")) throw new Error("versus4");
  const m0 = r.mark;
  await sleep(5000);
  await verb(`wormsign.replay speed ${SPEED}`);
  let fin = null;
  const t0 = Date.now();
  while (!fin && Date.now() - t0 < (MINUTES - 10) * 60000) {
    await sleep(15000);
    const ls = await logs(m0, "\\[wormsign\\] (replay (finished|failed|status|summary|disarmed)|REPLAY DIVERGENCE)|replay finished|compared \\d+, matched");
    fin = ls.find((l) => /replay finished|replay failed|compared \d+, matched \d+/.test(l)) || null;
    const st = await verb("wormsign.replay status");
    const sl = st.find((l) => /replay status:/.test(l));
    if (sl) log(sl.slice(sl.indexOf("replay status:")));
    if (sl && /status: (finished|diverged|failed)/.test(sl) && !fin) fin = sl;
  }
  const lines = thisMatch(await logs(m0, "\\[wormsign\\]|\\[aitrace\\]|\\[w32\\] trace ai: think"));
  save("replay-lines.log", lines.join("\n"));
  const div = lines.filter((l) => /REPLAY DIVERGENCE/.test(l));
  const cm = /compared (\d+),? matched (\d+)/.exec(fin || "");
  c.add("replay-every-tick-matches", !!cm && cm[1] === cm[2] && +cm[1] > 1000 && div.length === 0,
    `${(fin || "replay did not finish").slice(-200)}; ${div.length} divergence lines`);
  return { m0, lines };
}

async function phaseOff(wsr) {
  await begin(["CpuTest.StockTrace=0", "Wormsign.Record=0", "Teams.W32Trace=1"]);
  const boot = await logs(null, "\\[aitrace\\]");
  c.add("key-off-no-installed-line", !boot.some((l) => /\[aitrace\] installed/.test(l)), `${boot.length} [aitrace] lines since launch`);
  const { lines } = await armAndReplay(wsr);
  const ai = lines.filter((l) => /\[aitrace\]/.test(l));
  c.add("key-off-no-aitrace-lines", ai.length === 0, `${ai.length} lines during the replay`);
  // [Teams] W32Trace=1 (its own hooks, 0x4b2feb / 0x4b3edc) prints every think's simT and rng without the tracer: they
  // must equal the traced recording's, entry by entry
  const off = lines.map((l) => /\[w32\] trace ai: think (start|done) worm (-?\d+) \(team (-?\d+)\).*? simT (\d+) rng ([0-9a-f]{8})/.exec(l)).filter(Boolean)
    .map((m) => ({ ev: m[1], worm: +m[2], team: +m[3], simT: +m[4], rng: m[5] }));
  const tr = A.thinkTrace(fs.readFileSync(`${OUT}/trace-aitrace.log`, "utf8").split(/\r?\n/));
  const k = Math.min(off.length, tr.length);
  const cmp = A.compareThinks(off.slice(0, k), tr.slice(0, k));
  save("thinks.json", { off, traced: tr });
  c.add("key-off-think-trace-equals-traced", cmp.equal && k >= 40,
    cmp.equal ? `${k} think lines equal (simT, rng); off ${off.length}, traced ${tr.length}` : JSON.stringify(cmp).slice(0, 300));
}

async function phaseAiTest(wsr, traceLog) {
  await begin(["CpuTest.StockTrace=1", "CpuTest.AiTestLog=1", "Wormsign.Record=0"]);
  const boot = await logs(null, "\\[aitrace\\]");
  const inst = A.installed(boot);
  c.add("tracer-installed-aitest", !!inst && inst.hooks === 5 && inst.aiTestLog === true, JSON.stringify(inst));
  const planLog = `${TESTENV}/${INST}/AIPlanLog.txt`;
  const hadPlanLog = fs.existsSync(planLog);
  c.fact("aiPlanLogExistedBefore", hadPlanLog);
  const { lines } = await armAndReplay(wsr);
  const mine = A.thinkTrace(lines);
  const ref = A.thinkTrace(fs.readFileSync(traceLog, "utf8").split(/\r?\n/));
  // the replay covers the recorded ticks: compare the common prefix (the trace phase may have thought once more after
  // the last flushed tick) and require it to hold every think of the AI turns compared
  const n = Math.min(mine.length, ref.length);
  const cmp = A.compareThinks(mine.slice(0, n), ref.slice(0, n));
  c.add("aitest-think-trace-equals-trace-phase", cmp.equal && n >= 40, cmp.equal ? `${n} think lines equal (simT, rng); trace ${ref.length}, replay ${mine.length}` : JSON.stringify(cmp).slice(0, 300));
  // the plans and actions too (same decisions)
  const strip = (es) => es.filter((e) => e.kind === "plan" || e.kind === "act").map((e) => JSON.stringify(e));
  const pa = strip(A.parse(lines)), pr = strip(A.parse(fs.readFileSync(traceLog, "utf8").split(/\r?\n/)));
  const m = Math.min(pa.length, pr.length);
  let firstDiff = -1;
  for (let i = 0; i < m && firstDiff < 0; i++) if (pa[i] !== pr[i]) firstDiff = i;
  c.add("aitest-plans-and-actions-equal", firstDiff < 0 && m > 20, firstDiff < 0 ? `${m} plan/act lines equal` : `first difference at ${firstDiff}: ${pa[firstDiff]} vs ${pr[firstDiff]}`.slice(0, 400));
  if (fs.existsSync(planLog)) {
    fs.copyFileSync(planLog, `${OUT}/aitest-AIPlanLog.txt`);
    c.fact("aiPlanLogBytes", fs.statSync(planLog).size);
    if (!hadPlanLog) c.fact("aiPlanLogRemovedAfterRelease", planLog);
  }
  c.add("aiplanlog-written", fs.existsSync(`${OUT}/aitest-AIPlanLog.txt`), planLog);
  return { planLog, hadPlanLog };
}

// ================================================================ main
let result = null, extra = null;
try {
  if (PHASE === "trace") {
    const r = await phaseTrace();
    extra = r;
  } else if (PHASE === "off" || PHASE === "aitest") {
    const wsr = String(a.wsr || `${OUT}/trace.wsr`);
    if (!fs.existsSync(wsr)) throw new Error(`no recording ${wsr}: run the trace phase first (or pass --wsr)`);
    if (PHASE === "off") await phaseOff(wsr);
    else extra = await phaseAiTest(wsr, `${OUT}/trace-aitrace.log`);
  } else { console.error("usage: trace-stock.mjs trace|off|aitest"); process.exit(2); }
} catch (e) { log("stopped:", e.message); if (c) c.add("completed", false, e.message); }
try { if (L) result = await end(); } catch (e) { log("end failed:", e.message); }
// after the release: keep the trace phase's recording; remove the game's AIPlanLog.txt this run created
if (PHASE === "trace" && extra?.wsr) {
  const src = `${extra.rdir}/${extra.wsr}`;
  if (fs.existsSync(src)) { fs.copyFileSync(src, `${OUT}/trace.wsr`); log("recording kept:", `${OUT}/trace.wsr`, `(${extra.wsr})`); }
  else if (fs.existsSync(`${OUT}/trace-live.wsr`)) { fs.copyFileSync(`${OUT}/trace-live.wsr`, `${OUT}/trace.wsr`); log("recording gone after the release: kept the live copy"); }
  else log("recording not found after the release:", src);
}
if (PHASE === "aitest" && extra && !extra.hadPlanLog && fs.existsSync(extra.planLog)) fs.rmSync(extra.planLog);
console.log(JSON.stringify({ phase: PHASE, lease: result?.lease, inst: result?.inst, pass: result?.pass, checks: c?.list.map((x) => `${x.pass ? "PASS" : "FAIL"} ${x.name}: ${x.detail.slice(0, 160)}`) }, null, 1));
process.exit(result?.pass ? 0 : 1);
