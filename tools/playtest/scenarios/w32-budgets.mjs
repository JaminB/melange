// w32-budgets.mjs: the 16-slot identity of the budgets layer (task w32-budgets; docs/w32-re.md "Budgets"). Core.MaxTasks
// and MRS.MaxInterests are boot-time statics, raised in every mode; this records a Quick Game on the 0.19 build and
// replays it on this build, so the sim hash of every tick and the task handles of the match are compared across builds.
//
//   node w32-budgets.mjs rec      0.19 (melange-wt-019/dist-va-lw-019): an Erg Test Quick Game of Multi.DinerMight
//                                 (level.test, 4/4/4/4 humans, engine spawns: a fixed level, unlike the menu's Quick
//                                 Game), 3 fired turns, the worm and service task handles at the first turn, quit; the
//                                 recording path goes to <out>/rec.json
//   node w32-budgets.mjs replay   this build (default dist-va-w32; w32-budgets ran dist-va-w32bud): the recording armed, the same level.test started again:
//                                 compared == matched, the same handles at the same point, the budgets status (1600 / 8192
//                                 / 1000) and no task past slot 799
//
// Flags: --inst W, --out <dir>, --build <dist>, --minutes N, --from <rec tag>, --tag <name>, --ini "K=V;K2=V2" (extra deploy ini), --fires N (rec: fired
// turns, default 3; a drive-fired shot is not replayed faithfully, even by 0.19 itself: use 0 for a full comparison),
// --recsec S (rec with --fires 0: seconds to record). pt is the integration worktree's (melange-wt-020).
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";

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
const PHASE = String(A._[0] || "rec").toLowerCase();
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-budgets`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const TAG = String(A.tag || PHASE);
const LOGF = `${OUT}/progress-${TAG}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const INST = A.inst || "W";
const BUILD = A.build || (PHASE === "rec" ? "C:/Users/Jamin/Desktop/melange-wt-019/dist-va-lw-019" : `${WT}/dist-va-w32`);
const REC = { phase: PHASE, tag: TAG, inst: INST, build: BUILD, checks: {} };
const DESKTOP = "C:/Users/Jamin/Desktop";
const MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
};
const TEST = { base: "Multi.DinerMight", teams: [4, 4, 4, 4].map((n) => ({ human: true, worms: n })), spawns: "engine" };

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
  x.lua = async (code) => { const r = await x.call("lua.eval", { target: "client", code }); if (!r.ok) throw new Error(r.text); try { return JSON.parse(r.text); } catch { return r.text; } };
  x.mark = () => G.takeMark(cfg, inst, info);
  x.melange = (since, grep, limit = 600) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines.map((l) => G.logMsg(l));
  return x;
}
const check = (name, pass, detail) => { REC.checks[name] = { pass: !!pass, detail }; note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${typeof detail === "string" ? detail : JSON.stringify(detail)}`.slice(0, 700)); };
const verb = (v) => pt(["verb", "--lease", L, "--inst", INST, v], 60);
const keysSeq = (seq) => pt(["keys", "--lease", L, "--inst", INST, "--seq", seq], 120);

async function takeLease(purpose) {
  const sf = fs.statfsSync("C:/");
  const free = Math.round((sf.bavail * sf.bsize) / 1e9);
  if (free < 15) throw new Error(`C: has ${free} GB free (< 15): stopped before a lease`);
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", INST, "--guards", "on,matchStarted", "--max-minutes", String(A.minutes || 25), "--agent", "w32-budgets", "--purpose", purpose, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L, purpose);
  REC.lease = L;
  const mods = Object.entries(MODS).map(([k, v]) => `${k}=${v}`).join(",");
  const dep = pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", Object.keys(MODS).join(","), "--exempt", "va-probe,va-spawns",
    "--ini", "Rules.Dir=Melange/rules-w32-budgets", "--ini", "Erg.ProjectsDir=Melange/erg-w32-budgets", "--ini", "Testing.Enabled=1", ...(A.ini ? String(A.ini).split(";").flatMap((x) => ["--ini", x]) : [])]);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  REC.deploy = { version: dep.build?.version, sha: String(dep.build?.sha256 || "").slice(0, 16) };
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
  const col = pt(["collect", "--lease", L, "--scenario", `w32-budgets-${TAG}`, "--worktree", WT], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", L], 240);
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", r.save?.changed);
  REC.release = { ok: r.ok, save: r.save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(REC.checks).flatMap(([k, v]) => ["--check", `${k.replace(/[=]/g, "-")}=${v.pass ? "pass" : "fail"}:${String(typeof v.detail === "string" ? v.detail : JSON.stringify(v.detail)).slice(0, 200).replace(/[\r\n]/g, " ")}`]);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-budgets-${TAG}`, ...checks, "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  REC.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass };
  L = null;
}

async function probe() { try { return (await g.call("level.test.probe", {}))?.probe || null; } catch (e) { note("probe", e.message); return null; } }
async function startTest() {
  const r = await g.call("level.test", TEST, 30000);
  note("level.test", JSON.stringify(r).slice(0, 300));
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = await probe(); if (p?.playing) return { r, p }; }
  return { r, p: null };
}
async function quitTest() {
  try { await g.call("level.test.quit", {}); } catch { /* */ }
  for (let i = 0; i < 40; i++) { await sleep(1000); if ((await inMatch()) === false) return true; }
  return false;
}
async function inMatch() { try { return String(await g.lua("return tostring(wum.game.inMatch())")) === "true"; } catch { return null; } }
async function quitMatch() {
  // the pause menu's Quit and its confirmation (the save is sandboxed by the profile)
  keysSeq("key ESCAPE;wait 2500");
  keysSeq("key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500");
  keysSeq("key DOWN;wait 400;key RETURN;wait 4000");
  for (let i = 0; i < 25; i++) { if ((await inMatch()) === false) return true; await sleep(1000); }
  return false;
}
async function turnNow() { try { return await g.lua("local t=wum.game.turn() return wum.json.encode({team=t.team,worm=t.worm,phase=t.phase,n=t.number})"); } catch { return null; } }
async function waitPlay(maxSec = 70) {
  for (let i = 0; i < maxSec; i++) { const t = await turnNow(); if (t && t.phase === "play") return t; await sleep(1000); }
  return null;
}
// Task handles of the worm and service entities (entities.list): equal handles mean equal slots and generations.
const handles = (e) => (Array.isArray(e) ? e : e?.entities || []).filter((x) => /Worm|Service/.test(x.type)).map((x) => `${x.handle}:${x.type}`).sort();
async function snapHandles() { try { return handles(await g.call("entities.list", {})); } catch (e) { note("entities", e.message); return null; } }
async function w32status() {
  const m = g.mark();
  verb("teams.w32");
  await sleep(1500);
  const l = g.melange(m, "\\[w32\\] status ", 5).at(-1);
  try { return l ? JSON.parse(l.slice(l.indexOf("[w32] status ") + 13)) : null; } catch { return null; }
}

async function phaseRec() {
  await takeLease("w32-budgets rec: a Quick Game recorded on 0.19");
  const m0 = g.mark();
  const st = await startTest();
  check("level.test 4/4/4/4 playing", !!st.p, { slots: st.r?.slots, planned: st.r?.plannedWorms });
  const t0 = await waitPlay();
  REC.firstTurn = t0;
  REC.ents = await snapHandles();
  note("handles", REC.ents?.length);
  const recLines = g.melange(m0, "\\[wormsign\\] recorder: session", 20);
  REC.wsr = ((recLines.map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1] || "").replace(/\\/g, "/");
  note("recording", REC.wsr);
  // three fired turns: the shots' particles and payloads are tasks
  REC.fires = [];
  for (let k = 0; k < Number(A.fires ?? 3); k++) {
    const t = await waitPlay();
    if (!t) break;
    const f = pt(["turn", "fire", "--lease", L, "--inst", INST, "--via", "drive", "--aim", "up:400", "--power", "700", "--max-shots", "1"], 120);
    REC.fires.push({ turn: t, ok: f.ok });
    note("fire", t, f.ok, JSON.stringify(f).slice(0, 200));
    await sleep(14000);
  }
  if (!Number(A.fires ?? 3)) await sleep(Number(A.recsec || 60) * 1000);   // turns run out on their own
  check("recording made", !!REC.wsr && REC.ents?.length > 0, { wsr: REC.wsr, ents: REC.ents?.length });
  check("quit (level.test.quit)", await quitTest(), "menu");
  await sleep(3000);
  REC.recClosed = g.melange(m0, "\\[wormsign\\] recorder: session \\d+ closed", 5);
  check("recording closed", REC.recClosed.length > 0, REC.recClosed.join(" | ").slice(0, 300));
  fs.writeFileSync(`${OUT}/rec.json`, JSON.stringify(REC, null, 1));
}

async function phaseReplay() {
  const rec = JSON.parse(fs.readFileSync(`${OUT}/${A.from || "rec"}.json`, "utf8"));
  REC.from = { wsr: rec.wsr, lease: rec.lease, ents: rec.ents?.length };
  await takeLease("w32-budgets replay: the 0.19 recording on the budgets build");
  const s0 = await w32status();
  REC.statusBoot = s0;
  check("budgets on: 1600 task entries, 8192 interests, 1000 sprite sets", s0?.budgets?.on === true && JSON.stringify(s0?.budgets?.caps) === "[1600,8192,1000]",
    { caps: s0?.budgets?.caps, on: s0?.budgets?.on, why: s0?.why });
  const ml = g.mark();
  verb(`wormsign.replay arm ${rec.wsr}`);
  await sleep(2000);
  REC.armLines = g.melange(ml, "replay|frozen", 20);
  note("arm", REC.armLines.join(" | ").slice(0, 400));
  const st = await startTest();
  note("level.test (replay)", !!st.p);
  await waitPlay();
  REC.ents = await snapHandles();
  let fin = "", fail = "";
  for (let i = 0; i < 100 && !fin && !fail; i++) {
    await sleep(3000);
    const ls2 = g.melange(ml, "replay finished|replay failed|DIVERGENCE|Diverged|diverged", 20);
    fin = ls2.find((x) => /replay finished/.test(x)) || "";
    fail = ls2.find((x) => /replay failed|DIVERGENCE|Diverged|diverged/.test(x)) || "";
  }
  REC.replayLines = g.melange(ml, "\\[wormsign\\]", 200);
  const cm = /compared (\d+), matched (\d+)/.exec(fin);
  check("the 0.19 recording replays clean on this build", !!cm && cm[1] === cm[2] && +cm[1] > 1000 && !fail, (fin || fail || "no finish line").slice(0, 300));
  const same = JSON.stringify(rec.ents) === JSON.stringify(REC.ents);
  let firstDiff = null;
  if (!same && rec.ents && REC.ents) for (let i = 0; i < Math.max(rec.ents.length, REC.ents.length); i++) if (rec.ents[i] !== REC.ents[i]) { firstDiff = { i, rec: rec.ents[i], replay: REC.ents[i] }; break; }
  check("worm and service task handles equal (0.19 recording vs this build's replay)", REC.ents?.length > 0 && same, { n: [rec.ents?.length, REC.ents?.length], firstDiff });
  const s1 = await w32status();
  REC.statusEnd = s1;
  check("no other task past vanilla's slot 799, no double", s1?.budgets?.beyondVanilla === 0 && s1?.budgets?.doubles === 0 && s1?.budgets?.walkGuards === 0,
    { budgets: s1?.budgets });
  await quitTest();
}

try {
  if (PHASE === "rec") await phaseRec();
  else if (PHASE === "replay") await phaseReplay();
  else throw new Error(`unknown phase ${PHASE}`);
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
} finally {
  await endLease();
  fs.writeFileSync(`${OUT}/${TAG}.json`, JSON.stringify(REC, null, 1));
  note("done", TAG, Object.entries(REC.checks).map(([k, v]) => `${k}:${v.pass ? "PASS" : "FAIL"}`).join(", "));
}
