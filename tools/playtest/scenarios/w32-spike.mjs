// w32-spike.mjs: the w32 RE spike's live runs (docs/w32-re.md). It drives the SCRATCH probe build of the spike
// (melange-wt-w32probe, src/teams/w32probe.cpp with the spike instrumentation: verbs w32.actors, w32.pools, w32.reset,
// w32.clone, w32.dump; [W32Probe] Patches / Clones), so it is evidence for the spike, not a regression test.
//
//   node w32-spike.mjs A   creation order (Q1), actors (Q2) and pools (Q3): level.test 4x4 then 4x8 on DinerMight, with
//                          a cluster grenade and a scripted air strike; 4x8 stops adding load while fewer than 8 ids are free
//   node w32-spike.mjs B   Q7: Patches=0, Clones=0. Quick Game recorded without the clones, the clones made by verb, the
//                          recording armed and replayed: compared == matched means the clones are not sim-visible
//   node w32-spike.mjs C   Q5: Wormpot Specialist Worms at 6, 7 and 8 worms per team on the 0.19 build (dist-va-lw-019)
//
// Flags: --inst W, --out <dir>, --build <dist>, --minutes N.
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";

const PT = "C:/Users/Jamin/Desktop/melange-wt-020/tools/playtest/pt.mjs";
const NODE = process.execPath;
const argv = process.argv.slice(2);
const A = { _: [] };
for (let i = 0; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const PHASE = String(A._[0] || "A").toUpperCase();
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-spike`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${PHASE}.log`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const INST = A.inst || "W";
const PROBE_BUILD = "C:/Users/Jamin/Desktop/melange-wt-w32probe/dist-w32";
const BUILD = A.build || (PHASE === "C" ? "C:/Users/Jamin/Desktop/melange-wt-019/dist-va-lw-019" : PROBE_BUILD);
const PROBE = "C:/Users/Jamin/Desktop/melange-private/testmods/va-probe";
const REC = { phase: PHASE, inst: INST, build: BUILD, checks: {} };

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
async function takeLease(guards, inis, mods = true) {
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", INST, "--guards", guards, "--max-minutes", String(A.minutes || 30), "--agent", "w32-spike", "--purpose", `w32 RE spike phase ${PHASE}`, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  note("lease", L);
  REC.lease = L;
  const dargs = ["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--ini", "Rules.Dir=Melange/rules-w32-spike", "--ini", "Erg.ProjectsDir=Melange/erg-w32-spike"];
  if (mods) dargs.push("--mods", `va-probe=${PROBE}`, "--only", "va-probe", "--exempt", "va-probe");
  for (const i of inis) dargs.push("--ini", i);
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
  const r = pt(["release", "--id", L], 240);
  note("release", L, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", r.save?.changed);
  REC.release = { ok: r.ok, save: r.save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(REC.checks).map(([k, v]) => `--check=${k}=${v.pass ? "pass" : "fail"}:${String(v.detail).slice(0, 160).replace(/[\r\n]/g, " ")}`);
  const v = pt(["verdict", "--lease", L, "--scenario", `w32-spike-${PHASE}`, ...checks.flatMap((c) => ["--check", c.slice(8)]), "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  REC.verdict = v.verdict || v;
  L = null;
}
const check = (name, pass, detail) => { REC.checks[name] = { pass: !!pass, detail }; note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${typeof detail === "string" ? detail : JSON.stringify(detail)}`.slice(0, 600)); };
const verb = (v) => pt(["verb", "--lease", L, "--inst", INST, v], 60);
function verbLine(mark, v, re) {
  verb(v);
  const lines = g.melange(mark, re, 400);
  return lines.at(-1) || "";
}
const actors = (mark, tag) => { const l = verbLine(mark, "w32.actors", "\\[w32spike\\] actors:"); note(`actors ${tag}:`, l.slice(0, 1600)); return l; };
const pools = (mark, tag) => { const l = verbLine(mark, "w32.pools", "\\[w32spike\\] pools:"); note(`pools ${tag}:`, l.slice(0, 1600)); return l; };
const freeOf = (l) => Number((/actors: free (-?\d+)/.exec(l) || [])[1]);
const lowOf = (l) => Number((/lowFree (-?\d+)/.exec(l) || [])[1]);
async function probe() { try { return (await g.call("level.test.probe", {}))?.probe || null; } catch (e) { note("probe", e.message); return null; } }
async function startTest(counts, map = "Multi.DinerMight", extra = {}) {
  try { await g.call("level.test.quit", {}); } catch { /* */ }
  await sleep(3000);
  pt(["flow", "boot", "--lease", L, "--inst", INST], 150);
  const body = { base: map, teams: counts.map((n) => ({ human: true, worms: n })), spawns: "safe", ...extra };
  const r = await g.call("level.test", body, 30000);
  note("level.test", JSON.stringify(r).slice(0, 300));
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = await probe(); if (p?.playing) return p; }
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
async function tickLua(code) {
  const r = await g.call("level.test.lua", { code });
  const s0 = r.seq;
  for (let i = 0; i < 30; i++) {
    await sleep(500);
    const q = await g.call("level.test.lua", {});
    if (q.seq > s0 && !q.pending) {
      const mine = [...(q.runs || [])].reverse().find((x) => x.code === code.slice(0, 200));
      return mine || q.runs?.at(-1) || null;
    }
  }
  return null;
}
async function cluster(tag) {
  const t = await waitPlay(60);
  note(`cluster ${tag}: play`, t);
  const s = await g.call("level.test.selectWeapon", { weapon: "kWeaponClusterGrenade" });
  note("select", JSON.stringify(s).slice(0, 200));
  await sleep(1500);
  const f = pt(["turn", "fire", "--lease", L, "--inst", INST, "--via", "drive", "--aim", "up:500", "--power", "900", "--max-shots", "1"], 120);
  note("fire", JSON.stringify(f).slice(0, 300));
}
async function airstrike(tag, target) {
  const r = await tickLua(`SetData("Airstrike.Direction.Radians", 0); SetData("Airstrike.TargetEntity", "${target}"); SetData("Airstrike.WeaponProperties", "kWeaponAirstrike"); SendMessage("GameLogic.CreateAirstrike"); return "sent"`);
  note(`airstrike ${tag} on ${target}:`, JSON.stringify(r).slice(0, 300));
  return r;
}
function sampleLoop(mark, ms, tag) {
  // fast samples of the free count while a weapon's pieces fly (the low-water is kept by the hook anyway)
  return (async () => { const t0 = Date.now(); let min = 999; while (Date.now() - t0 < ms) { const l = actors(mark, tag); const f = freeOf(l); if (f < min) min = f; await sleep(2500); } return min; })();
}

async function phaseA() {
  await takeLease("on,matchStarted,allowKills", ["W32Probe.Patches=1", "W32Probe.Clones=1"]);
  const boot = g.melange(null, "\\[w32spike\\]|\\[w32\\] (install|installed|boot)|\\[rules\\] frozen|\\[teams\\]", 400);
  REC.bootLines = boot;
  note("boot lines", boot.join("\n  "));
  for (const counts of [[4, 4, 4, 4], [8, 8, 8, 8]]) {
    const tag = counts.join("x").replace(/x/g, "/");
    const mark = g.mark();
    const p = await startTest(counts);
    const lines = g.melange(mark, "\\[w32spike\\]|\\[w32\\]|\\[rules\\] frozen|\\[teams\\]|ASSERT|kMaxWorms|m_nFreeActorListIndex", 400);
    REC[`lines ${tag}`] = lines;
    note(`start lines ${tag}`, lines.slice(0, 80).join("\n  "));
    if (!p) { check(`playing ${tag}`, false, "no match"); break; }
    check(`playing ${tag}`, true, `probe ${JSON.stringify(p).slice(0, 120)}`);
    verb("w32.dump");
    const a0 = actors(mark, `${tag} start`);
    const p0 = pools(mark, `${tag} start`);
    REC[`actors ${tag} start`] = a0; REC[`pools ${tag} start`] = p0;
    verb("w32.reset");
    const free0 = freeOf(a0);
    // cluster grenade (only while at least 8 ids are free)
    if (free0 >= 8) {
      const s = sampleLoop(mark, 14000, `${tag} cluster`);
      await cluster(tag);
      REC[`cluster min ${tag}`] = await s;
      const a1 = actors(mark, `${tag} after cluster`);
      REC[`actors ${tag} after cluster`] = a1;
    } else note(`${tag}: only ${free0} free: no cluster`);
    // air strike: try a worm container, then the WORM0 knot
    const a1 = actors(mark, `${tag} before strike`);
    if (freeOf(a1) >= 10 || counts[0] <= 4) {
      verb("w32.reset");
      const s2 = sampleLoop(mark, 16000, `${tag} strike`);
      let r = await airstrike(tag, "Worm.Data00");
      if (!r || r.ok === false) r = await airstrike(tag, "WORM0");
      REC[`strike ${tag}`] = r;
      REC[`strike min ${tag}`] = await s2;
      REC[`actors ${tag} after strike`] = actors(mark, `${tag} after strike`);
    } else note(`${tag}: ${freeOf(a1)} free: no air strike (would pass 100 ids)`);
    if (counts[0] <= 4) {
      // 15 more mines dropped over worms at 4x4: the payload cost per mine
      const d = verbLine(mark, "w32.dump", "\\[w32\\] dump");
      const pos = [...d.matchAll(/ (\d+):A [^(]*\((-?\d+),(-?\d+),(-?\d+)\)/g)].map((m) => [Number(m[2]) + 20, Number(m[3]) + 150, Number(m[4]) + 20]);
      const before = freeOf(actors(mark, `${tag} before drop`));
      try { const r = await g.call("level.test.dropMines", { points: pos.slice(0, 15) }); note("dropMines", JSON.stringify(r).slice(0, 200)); } catch (e) { note("dropMines failed", e.message); }
      await sleep(5000);
      const after = actors(mark, `${tag} after 15 mines`);
      REC[`mines15 ${tag}`] = { before, after: freeOf(after), line: after };
    }
    const pEnd = pools(mark, `${tag} end`);
    const aEnd = actors(mark, `${tag} end`);
    REC[`pools ${tag} end`] = pEnd; REC[`actors ${tag} end`] = aEnd;
    const errs = g.melange(mark, "ASSERT|kMaxWorms|m_nFreeActorListIndex|ACTOR POOL EMPTY|HANG", 100);
    REC[`asserts ${tag}`] = errs;
    check(`no actor overflow ${tag}`, !errs.some((l) => /m_nFreeActorListIndex|ACTOR POOL EMPTY/.test(l)), `${errs.length} assert/hang lines; low-water ${lowOf(aEnd)}`);
    fs.writeFileSync(`${OUT}/A-${tag.replace(/\//g, "-")}.json`, JSON.stringify(REC, null, 1));
  }
  // back to the frontend: are the services destroyed? (Q1)
  const mq = g.mark();
  try { await g.call("level.test.quit", {}); } catch { /* */ }
  await sleep(12000);
  REC.quitLines = g.melange(mq, "\\[w32spike\\]", 100);
  note("after quit", REC.quitLines.join("\n  "));
}

const keysSeq = (seq) => pt(["keys", "--lease", L, "--inst", INST, "--seq", seq], 120);
async function inMatch() { try { return String(await g.lua("return tostring(wum.game.inMatch())")) === "true"; } catch { return null; } }
async function quitMatch() {
  // the pause menu's Quit and its confirmation (the gt-lw-local-real ltC route; the save is sandboxed by the profile)
  keysSeq("key ESCAPE;wait 2500");
  keysSeq("key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500");
  keysSeq("key DOWN;wait 400;key RETURN;wait 4000");
  for (let i = 0; i < 25; i++) { if ((await inMatch()) === false) return true; await sleep(1000); }
  return false;
}
const worms = (e) => (Array.isArray(e) ? e : e?.entities || []).filter((x) => /Worm|Service/.test(x.type)).map((x) => `${x.handle}:${x.type}`).sort();
async function phaseB() {
  // Q7: the clones made at runtime between a recording and its replay, with no code patch
  await takeLease("on,matchStarted", ["W32Probe.Patches=0", "W32Probe.Clones=0"]);
  const m0 = g.mark();
  const q = pt(["flow", "quick", "--lease", L, "--inst", INST], 240);
  note("quick 1", JSON.stringify(q).slice(0, 300));
  await sleep(6000);
  try { REC.ents1 = worms(await g.call("entities.list", {})); } catch (e) { note("entities 1", e.message); }
  const recLines = g.melange(m0, "\\[wormsign\\] recorder: session", 20);
  const wsr = ((recLines.map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1] || "").replace(/\\/g, "/");
  REC.wsr = wsr;
  note("recording", wsr, recLines.join(" | ").slice(0, 300));
  await sleep(50000);
  check("quit by the pause menu", await quitMatch(), "menu");
  await sleep(3000);
  REC.recClosed = g.melange(m0, "\\[wormsign\\] recorder: session \\d+ closed", 5);
  note("recorder", REC.recClosed.join(" | "));
  const mc = g.mark();
  verb("w32.clone");
  await sleep(1500);
  REC.cloneLines = g.melange(mc, "\\[w32\\]|\\[w32spike\\]", 50);
  note("clone", REC.cloneLines.join("\n  "));
  const ml = g.mark();
  verb(`wormsign.replay arm ${wsr}`);
  await sleep(2000);
  REC.armLines = g.melange(ml, "replay|frozen", 20);
  note("arm", REC.armLines.join(" | ").slice(0, 400));
  const keep = setInterval(() => { keysSeq("moveto 20 740"); }, 15000);
  const q2 = pt(["flow", "quick", "--lease", L, "--inst", INST], 240);
  clearInterval(keep);
  note("quick 2 (replay)", JSON.stringify(q2).slice(0, 300));
  await sleep(6000);
  try { REC.ents2 = worms(await g.call("entities.list", {})); } catch (e) { note("entities 2", e.message); }
  let fin = "", fail = "";
  for (let i = 0; i < 80 && !fin && !fail; i++) {
    await sleep(3000);
    const ls2 = g.melange(ml, "replay finished|replay failed|DIVERGENCE|Diverged", 20);
    fin = ls2.find((x) => /replay finished/.test(x)) || "";
    fail = ls2.find((x) => /replay failed|DIVERGENCE|Diverged/.test(x)) || "";
  }
  REC.replayLines = g.melange(ml, "\\[wormsign\\]", 200);
  const cm = /compared (\d+), matched (\d+)/.exec(fin);
  check("replay with the clones compares clean", !!cm && cm[1] === cm[2] && +cm[1] > 1000 && !fail, (fin || fail || "no finish line").slice(0, 300));
  check("worm and service handles equal (recording vs replay)", REC.ents1?.length > 0 && JSON.stringify(REC.ents1) === JSON.stringify(REC.ents2), `n ${REC.ents1?.length} vs ${REC.ents2?.length}`);
  fs.writeFileSync(`${OUT}/B.json`, JSON.stringify(REC, null, 1));
}

async function phaseC() {
  // Q5: Wormpot Specialist Worms at 7 and 8 per team on 0.19 (owner question 3)
  await takeLease("on,matchStarted", [], true);
  for (const n of [8, 7, 6]) {
    const mark = g.mark();
    const p = await startTest([n, n]);
    if (!p) { check(`playing ${n}/${n}`, false, "no match"); continue; }
    // the real call path needs the WormPot container's SpecialistWorms before Initialise: set it now, it holds for the next VM
    const set = await tickLua("local h, t = EditContainer('WormPot') local was = t.SpecialistWorms t.SpecialistWorms = true CloseContainer(h) return tostring(was)");
    note(`WormPot.SpecialistWorms was ${JSON.stringify(set)}`);
    REC[`set ${n}`] = set;
    // direct: call SetSpecialistTeam(n, 0) in this VM (team 0 has n worms)
    const direct = await tickLua(`SetSpecialistTeam(${n}, 0) return "ok"`);
    REC[`direct ${n}`] = direct;
    note(`direct SetSpecialistTeam(${n}, 0):`, JSON.stringify(direct));
    // the real path: a new match VM with SpecialistWorms on
    const mark2 = g.mark();
    const p2 = await startTest([n, n]);
    const lines = g.melange(mark2, "Lua|lua|error|Error|SetSpecialist|Wormpot|Init returned|\\[teams\\]", 200);
    REC[`real ${n}`] = { playing: !!p2, lines };
    note(`real path ${n}/${n} playing ${!!p2}:`, lines.slice(0, 40).join("\n  "));
    let sp = null;
    if (p2) { try { sp = await tickLua("local h, t = EditContainer('WormPot') local v = t.SpecialistWorms CloseContainer(h) return tostring(v)"); } catch { /* */ } }
    REC[`specialist after ${n}`] = sp;
    const errored = direct && direct.ok === false;
    check(`SetSpecialistTeam(${n}) ${n > 6 ? "errors" : "works"}`, n > 6 ? errored : !errored, JSON.stringify(direct).slice(0, 300));
    fs.writeFileSync(`${OUT}/C.json`, JSON.stringify(REC, null, 1));
  }
  // put the container back for the instance (the lease restarts the game anyway)
  try { await tickLua("local h, t = EditContainer('WormPot') t.SpecialistWorms = false CloseContainer(h) return 'reset'"); } catch { /* */ }
}

async function phaseD() {
  // the quit after dropped mines (phase A saw the actor table empty and interests at 3 free across it): same steps on
  // the vanilla code path (Patches=0, no clones), 4x4 -> 15 mines dropped -> quit -> 4x4
  const patches = A.patches || "0";
  await takeLease("on,matchStarted,allowKills", [`W32Probe.Patches=${patches}`, `W32Probe.Clones=${patches}`]);
  const mark = g.mark();
  const p = await startTest([4, 4, 4, 4]);
  check("playing 4x4", !!p, "probe");
  await sleep(3000);
  const d = verbLine(mark, "w32.dump", "\[w32\] dump");
  REC.start = { actors: actors(mark, "start"), pools: pools(mark, "start") };
  const pos = [...d.matchAll(/ (\d+):A [^(]*\((-?\d+),(-?\d+),(-?\d+)\)/g)].map((m) => [Number(m[2]) + 20, Number(m[3]) + 150, Number(m[4]) + 20]);
  let pts = pos.slice(0, 15);
  if (pts.length < 15) {
    // Patches=0: the dump has no positions (Worm.Data 16..31 handles unset): use the probe's spawns
    pts = (p.spawns || []).map((s) => [s.x ?? s.pos?.[0] ?? 0, (s.y ?? s.pos?.[1] ?? 0) + 150, s.z ?? s.pos?.[2] ?? 0]).slice(0, 15);
  }
  REC.points = pts;
  try { const r = await g.call("level.test.dropMines", { points: pts }); note("dropMines", JSON.stringify(r).slice(0, 200)); } catch (e) { note("dropMines failed", e.message); }
  await sleep(6000);
  REC.afterDrop = { actors: actors(mark, "after drop"), pools: pools(mark, "after drop") };
  verb("w32.reset");
  const mq = g.mark();
  const p2 = await startTest([4, 4, 4, 4]);
  await sleep(3000);
  REC.second = { actors: actors(mq, "second start"), pools: pools(mq, "second start"), empty: g.melange(mq, "ACTOR POOL EMPTY|ASSERT|HANG", 50) };
  check("second 4x4 plays", !!p2, "probe");
  check("no actor exhaustion across the quit", !REC.second.empty.some((l) => /ACTOR POOL EMPTY|m_nFreeActorListIndex/.test(l)), `${REC.second.empty.length} lines`);
  fs.writeFileSync(`${OUT}/D-${patches}.json`, JSON.stringify(REC, null, 1));
}

try {
  if (PHASE === "A") await phaseA();
  else if (PHASE === "B") await phaseB();
  else if (PHASE === "C") await phaseC();
  else if (PHASE === "D") await phaseD();
} catch (e) {
  note("FAILED", e.stack || e.message);
  REC.error = e.message;
} finally {
  await endLease();
  fs.writeFileSync(`${OUT}/${PHASE}.json`, JSON.stringify(REC, null, 1));
}
