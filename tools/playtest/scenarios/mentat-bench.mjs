// mentat-bench.mjs: the offline bench runner of the Mentat build (harness-ai; DESIGN 3.6.2, 5.1 R4, 6.1). It plays a
// set-up catalogue (map, spawn mirror, wind seed, scheme, levels, arm) over up to 4 offline instances, one SOLO LEASE PER
// MATCH (taken with --wait >= 3600 s and released after the match), so other tasks' leases interleave and a long bench
// never holds instances another task waits for. Resumable from a done-list: a crash, a killed game or a lease timeout
// loses at most the match in flight.
//
//   node mentat-bench.mjs --catalogue <cat.json> --out <dir> [--insts W,A|B|D] [--build <dist>] [--agent id]
//   (--insts: one worker per comma item; an item "A|B|D" leases whichever of them is free first)
//                         [--worktree <core worktree of the build>] [--max-matches n] [--retries 2] [--minutes 25] [--record 1|0]
//                         [--nudge 1|0] (default 1: one automation key shortly after turn 1 starts; the unfocused game's input service
//                         held a stale pause flag until the first input (fixed in core 0.21, docs/re/pilot-input.md); --nudge 0 or a set-up's
//                         "nudge": false tests the untouched first turn)
//                         [--yield 10] (seconds left free between two matches, so a waiting task gets the instance)
//
// Catalogue (JSON): {"id": "...", "defaults": {...}, "setups": [{"id": "s01", "starter": "quick-aiprobe",
//   "map": null, "mirror": false, "windSeed": 1, "scheme": null, "levels": [3, 3, 3, 3], "arm": "stock",
//   "maxTurns": 60, "mods": {"kindjal": "<path>"}, "ini": ["Sec.Key=V"], "rules": {...}, "aiwatch": {...}}]}
// A set-up field the starter cannot apply on this build is recorded in the match's `applied` map as null with a reason
// (the map and wind seed need core-inject's roster start; levels go through the probe build's [AiProbe] keys).
//
// Per match (one line in <out>/done.jsonl): setup, match id, status (done | aborted | lease-timeout), lease, instance,
// gamesOnBox at start and end, frame statistics from the `[auto] status: fps=` lines, turns, aiwatch rows (also in
// <out>/rows.jsonl), recordings moved into the lease evidence folder (Wormsign helper: mentat-lib takeRecordings), the
// guard that ended it. Only `done` counts as done; anything else is retried (up to --retries) on the next pass or run.
import fs from "node:fs";
import zlib from "node:zlib";
import path from "node:path";
import { pt, keys, probe, sleep, log } from "./landsraad-lib.mjs";
import * as M from "./mentat-lib.mjs";
import { writeAiwatch, readRows, validateRow } from "./aiwatch.mjs";

const args = process.argv.slice(2);
const opt = (n, d) => { const i = args.indexOf(`--${n}`); return i >= 0 ? args[i + 1] : d; };
const DESK = "C:/Users/Jamin/Desktop";
const cfg = (await import("file:///" + `${M.PT_HOME}/lib/config.mjs`)).default;
const G = await import("file:///" + `${M.PT_HOME}/lib/game.mjs`);
const L = await import("file:///" + `${M.PT_HOME}/lib/lease.mjs`);
const sys = (await import("file:///" + `${M.PT_HOME}/lib/sys.mjs`)).default;

export const STARTERS = {
  /**
   * The scratch probe build (dist-va-aiprobe, probe.md "Setup"): Local Game > Quick Game > 4 Players with
   * [AiProbe] Skill<i> = levels[i-1] (0 = human), so an offline all-CPU match needs no roster code. map, windSeed and
   * mirror are not applied (the quick game picks its own map): recorded as null with a reason.
   */
  "quick-aiprobe": {
    ini: (s) => ["AiProbe.Enabled=1", ...(s.levels || []).map((l, i) => `AiProbe.Skill${i + 1}=${l}`)],
    applied: (s) => ({ levels: s.levels ?? null, scheme: s.scheme ? null : "default", map: null, windSeed: null, mirror: null,
      nulls: { map: "quick game picks its own map (roster start: core-inject)", windSeed: "no wind seed control before core-inject", mirror: "no spawn control before core-inject", ...(s.scheme ? { scheme: "the quick game uses the default scheme" } : {}) } }),
    start: async (lease, inst) => {
      await keys(lease, inst, ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key RETURN", "wait 4000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2500", "key RETURN"].join(";"));
      for (let i = 0; i < 60; i++) { await sleep(2000); if ((await probe(lease, inst))?.scene === "match") return { ok: true }; }
      return { ok: false, why: "no match scene in 120 s" };
    },
  },
  /**
   * The production calibration start (DESIGN 3.6.2): a roster document with [CpuTest] StockRoster/RosterOnly (core-inject)
   * set as the instance's local rules, then the quick game route. Needs core-inject; until then it is untested.
   */
  roster: {
    ini: (s) => [...M.cpuTestIni({ stockRoster: s.arm === "stock", rosterOnly: true, stockTrace: !!s.stockTrace })],
    applied: (s) => ({ levels: s.levels ?? null, scheme: s.scheme ?? "default", map: s.map ?? null, windSeed: s.windSeed ?? null, mirror: !!s.mirror, nulls: {} }),
    start: async (lease, inst, s) => {
      const doc = s.rules || M.duelDoc({ level: (s.levels || [3])[0], seedA: s.seedA, seedB: s.seedB, scheme: s.scheme });
      const r = await pt(["rpc", "--lease", lease, "--inst", inst, "rules.set", JSON.stringify({ doc })], { timeoutSec: 60 });
      if (!r.ok) return { ok: false, why: `rules.set: ${r.error}` };
      return STARTERS["quick-aiprobe"].start(lease, inst, s);
    },
  },
  /**
   * The calibration start (calib-stock): the set-up's rules document (a roster duel) set as local rules, then level.test on a
   * game level (`map`, "Multi.<name>") by day. [CpuTest] Seed = windSeed fixes the spawns and the wind; StartAlly = mirror
   * makes the second team start (equal teams: the same as swapping their spawns). Arm "stock": the game's own AI plays
   * (StockRoster, StockTrace); any other arm needs its brain mod in `mods`.
   */
  level: {
    ini: (s) => [...M.cpuTestIni({ stockRoster: s.arm === "stock", rosterOnly: true, stockTrace: s.arm === "stock" }),
      "CpuTest.HoldEnd=1", `CpuTest.Seed=${s.windSeed}`, `CpuTest.StartAlly=${s.mirror ? 1 : 0}`, "Rules.Dir=Melange/rules-mentat-bench"],
    applied: (s) => ({ levels: s.levels, scheme: s.scheme, map: s.map, windSeed: s.windSeed, mirror: !!s.mirror, nulls: {} }),
    start: async (lease, inst, s) => {
      let r = null;
      for (let k = 0; k < 8; k++) {
        r = await pt(["rpc", "--lease", lease, "--inst", inst, "rules.set", JSON.stringify({ doc: s.rules, source: "mentat-bench" })], { timeoutSec: 60 });
        if (r.ok && r.result?.ok !== false) break;
        await sleep(2000);
      }
      if (!r.ok || r.result?.ok === false) return { ok: false, why: `rules.set: ${r.error || JSON.stringify(r.result).slice(0, 300)}` };
      await pt(["verb", "--lease", lease, "--inst", inst, "rules.local on"], { timeoutSec: 60 });
      for (let k = 0; k < 4; k++) {
        r = await pt(["rpc", "--lease", lease, "--inst", inst, "level.test", JSON.stringify({ base: s.map, tod: "DAY", teams: [{ human: true }, { human: true }], spawns: "engine" })], { timeoutSec: 60 });
        if (r.ok) break;
        await sleep(4000);
      }
      if (!r.ok) return { ok: false, why: `level.test: ${r.error}` };
      for (let i = 0; i < 80; i++) { await sleep(2000); if ((await probe(lease, inst))?.scene === "match") return { ok: true }; }
      return { ok: false, why: "no match scene in 160 s" };
    },
  },
};

/** One turn phase lasting longer than this is a stuck match (the longest turn is under 2 minutes): aborted and retried. */
export const STUCK_SEC = 240;

export function frameStats(lines) {
  const fps = [];
  for (const l of lines) { const m = /\[auto\] status: fps=([\d.]+) frame=(\d+) focused=(\d)/.exec(l); if (m) fps.push(+m[1]); }
  const s = [...fps].sort((a, b) => a - b);
  const q = (p) => (s.length ? s[Math.min(s.length - 1, Math.floor(p * (s.length - 1)))] : null);
  return { samples: fps.length, median: q(0.5), p10: q(0.1), min: s[0] ?? null, max: s[s.length - 1] ?? null };
}
export function readDone(file) {
  if (!fs.existsSync(file)) return [];
  return fs.readFileSync(file, "utf8").split(/\r?\n/).filter(Boolean).map((l) => { try { return JSON.parse(l); } catch { return null; } }).filter(Boolean);
}
/** The set-ups still to run: not done, and tried fewer than `retries + 1` times. */
export function pending(setups, done, retries = 2) {
  const ok = new Set(done.filter((d) => d.status === "done").map((d) => d.setup));
  const tries = {}; for (const d of done) if (d.status !== "lease-timeout") tries[d.setup] = (tries[d.setup] || 0) + 1;
  return setups.filter((s) => !ok.has(s.id) && (tries[s.id] || 0) <= retries);
}

async function runMatch(setup, inst, ctx) {
  const st = STARTERS[setup.starter || "quick-aiprobe"];
  if (!st) return { status: "aborted", why: `unknown starter ${setup.starter}` };
  const matchId = `${setup.id}-${Date.now().toString(36)}`;
  const mdir = `${ctx.out}/matches/${matchId}`;
  fs.mkdirSync(mdir, { recursive: true });
  const rec = { setup: setup.id, match: matchId, inst, startedAt: new Date().toISOString(), status: "aborted" };
  // `inst` is one instance, or "A|B|D": the first of them that is free (mentat-lib leaseAnyOf)
  const lreq = { agent: ctx.agent, purpose: `mentat-bench ${ctx.catId} ${setup.id}`, guards: setup.guards || M.GUARDS.decided, maxMinutes: setup.minutes || ctx.minutes, waitSec: ctx.waitSec };
  const l = inst.includes("|") ? await M.leaseAnyOf({ ...lreq, candidates: inst.split("|") }) : await M.leaseSolo({ inst, ...lreq });
  if (!l.ok) return { ...rec, status: "lease-timeout", why: l.why };
  const lease = l.lease;
  inst = l.insts[0];
  rec.inst = inst;
  rec.lease = lease;
  rec.gamesOnBoxStart = sys.listGames().length;
  let info = null;
  try {
    const aw = writeAiwatch(mdir, { setup: setup.id, arm: setup.arm || null, allTurns: !!setup.allTurns, teams: setup.teams || {} });
    const mods = { "va-probe": ctx.probeMod, "va-aiwatch": aw, ...(setup.mods || {}) };
    const ini = [...(ctx.record ? M.recordingIni() : M.noRecordingIni()), ...st.ini(setup), ...(setup.ini || [])];
    const d = await pt(["deploy", "--lease", lease, "--build", setup.build || ctx.build, ...(ctx.worktree ? ["--worktree", ctx.worktree] : []), "--profile", "solo",
      "--mods", Object.entries(mods).map(([k, v]) => `${k}=${v}`).join(","), "--only", Object.keys(mods).join(","),
      "--exempt", Object.keys(mods).join(","), ...ini.flatMap((x) => ["--ini", x])], { timeoutSec: 300 });
    if (!d.ok) throw new Error(`deploy: ${d.error}`);
    rec.build = { version: d.build?.version, sha256: d.build?.sha256 };
    rec.before = M.listRecordings(cfg, inst);
    const la = await pt(["launch", "--lease", lease, "--inst", inst], { timeoutSec: 240 });
    if (!la.ok) throw new Error(`launch: ${la.error}`);
    info = G.readInfo(cfg, lease, inst);
    const bo = await pt(["flow", "boot", "--lease", lease, "--inst", inst], { timeoutSec: 240 });
    if (!bo.ok) throw new Error(`boot: ${bo.failed?.why || bo.error}`);
    const s = await st.start(lease, inst, setup);
    if (!s.ok) throw new Error(`start: ${s.why}`);
    rec.applied = st.applied(setup);
    // the turns: until the decided outcome (the lease's guard ends it), max turns, the time cap, or a dead game
    if (setup.starter === "level") { // whose AIParams each worm has, and the level the match really plays
      await sleep(3000);
      await pt(["verb", "--lease", lease, "--inst", inst, "teams.ai"], { timeoutSec: 60 });
      await sleep(1000);
    }
    const maxT = new M.MaxTurns(setup.maxTurns ?? ctx.maxTurns);
    // the cap: 3 minutes before the lease's deadline (deploy, launch and boot take 2-8 minutes on a loaded box)
    const deadline = Date.parse(L.findLease(cfg, { id: lease })?.deadline || "") || Date.now() + (setup.minutes || ctx.minutes) * 60000;
    const t0 = Date.now(), capMs = Math.max(60000, deadline - 3 * 60000 - t0);
    let nudged = false, last = null, decidedAt = null, endedBy = null, mark = null, markAt = Date.now();
    for (;;) {
      if (!L.findLease(cfg, { id: lease })) { endedBy = "lease-ended"; break; }
      const p = await probe(lease, inst);
      if (p?.scene === "match" && p.turn != null) { // pt turn state's brief: {scene, turn, team, phase, localTurn, ai, ...}
        last = p;
        if (`${p.turn}/${p.phase}` !== mark) { mark = `${p.turn}/${p.phase}`; markAt = Date.now(); }
        if (maxT.done(p.turn) && p.phase !== "play") { endedBy = "max-turns"; break; }
        if (setup.starter === "level" && Array.isArray(p.alive) && p.alive.filter((n) => n > 0).length <= 1) { // HoldEnd: it stands still there
          decidedAt ??= Date.now();
          if (Date.now() - decidedAt > 15000) { endedBy = "decided"; break; }
        }
        if (!nudged && p.turn === 1 && p.phase === "play" && (setup.nudge ?? ctx.nudge) !== false) { // one key, so the first turn does not depend on the engine's stale pause flag
          nudged = true;
          await sleep(2000);
          await pt(["keys", "--lease", lease, "--inst", inst, "--seq", "key LSHIFT"], { timeoutSec: 60, quiet: true });
          rec.nudged = true;
        }
        if (setup.stopAtSuddenDeath && p.sudden) { endedBy = "sudden-death"; break; }
        if (p.localTurn && !p.ai && p.phase === "play") await pt(["turn", "end", "--lease", lease, "--inst", inst, "--via", "match"], { timeoutSec: 60, quiet: true });
      } else if (p && p.scene !== "match" && last) { endedBy = `scene ${p.scene}`; break; }
      // a turn that never settles (seen: a stock turn left in "retreat" for 15 minutes, the sim still running) ends the match
      if (Date.now() - markAt > STUCK_SEC * 1000) { endedBy = "stuck-turn"; rec.stuckAt = mark; break; }
      if (Date.now() - t0 > capMs) { endedBy = "time-cap"; break; }
      if (info?.pid && !sys.pidExists(info.pid)) { endedBy = "game-exited"; break; }
      await sleep(2000);
    }
    rec.endedBy = endedBy;
    rec.turns = last?.turn ?? null;
    rec.status = ["max-turns", "lease-ended", "time-cap", "sudden-death", "decided"].includes(endedBy) && (last?.turn ?? 0) >= 1 ? "done" : "aborted";
    if (endedBy === "lease-ended") {
      const e = L.readJson(`${cfg.state}/ended/${lease}.json`);
      rec.leaseEnd = e && e !== "bad" ? e.endReason : null;
      if (!/^guard-(results|water|worms)$/.test(rec.leaseEnd || "")) rec.status = "aborted"; // a freeze, a crash or game-exited is not a finished match
    }
  } catch (e) { rec.why = String(e.message || e); }
  // evidence that survives the game: the aiwatch rows and the frame lines (files persist after the lease ends)
  try {
    info ??= G.readInfo(cfg, lease, inst);
    const ev = G.readLogs(cfg, inst, info, { src: "events", cat: "mod", mod: "va-aiwatch", limit: 100000 });
    let rows = readRows(ev.records.map((r) => r.msg));
    if (setup.starter === "level" && rows.length) { // a slow boot lets the game's attract demo start: its match comes before ours
      const last = Math.max(...rows.map((r) => r.match));
      rec.demoRows = rows.filter((r) => r.match !== last).length;
      rows = rows.filter((r) => r.match === last);
    }
    rec.rows = rows.length;
    rec.rowsValid = rows.filter((r) => validateRow(r).ok).length;
    for (const r of rows) fs.appendFileSync(`${ctx.out}/rows.jsonl`, JSON.stringify({ ...r, match: matchId, matchSeq: r.match }) + "\n");
    if (setup.starter === "level") {
      const lines = G.readLogs(cfg, inst, info, { src: "melange", grep: String.raw`\[aitrace\]|\[teams\]|\[rules\] (applied|frozen)|\[erg\] test|ASSERT|HANG|\[wormsign\] rec`, limit: 200000 }).lines;
      fs.writeFileSync(`${mdir}/melange-lines.log.gz`, zlib.gzipSync(lines.join("\n")));
      rec.traceLines = lines.slice(lines.findLastIndex((x) => /\[aitrace\] match \d/.test(x))).filter((x) => x.includes("[aitrace]")).length; // our match only
      rec.aiParams = (lines.filter((x) => x.includes("AIParams:")).pop() || "").replace(/^.*AIParams:\s*/, "") || null;
      rec.rulesApplied = (lines.find((x) => x.includes("[rules] applied")) || "").replace(/^.*\[rules\] applied /, "") || null;
    }
    rec.frames = frameStats(G.readLogs(cfg, inst, info, { src: "melange", grep: "\\[auto\\] status: fps=", limit: 100000 }).lines);
  } catch (e) { rec.evidenceError = String(e.message || e); }
  rec.gamesOnBoxEnd = sys.listGames().length;
  if (L.findLease(cfg, { id: lease })) {
    try { await pt(["collect", "--lease", lease, "--scenario", `mentat-bench-${ctx.catId}`], { timeoutSec: 200, quiet: true }); } catch { /* evidence is best effort */ }
    const r = await M.release(lease);
    rec.saveChanged = r.restored?.save?.changed ?? null;
  } else { // the watchdog ended it (a guard, the deadline, a dead game): its ended record appears once the restore is done
    let e = null;
    for (let i = 0; i < 60; i++) { e = L.readJson(`${cfg.state}/ended/${lease}.json`); if (e && e !== "bad" && e.restored) break; await sleep(2000); }
    rec.leaseEnd ??= e && e !== "bad" ? e.endReason : null;
    rec.saveChanged = e && e !== "bad" ? e.restored?.save?.changed ?? null : null;
  }
  // the recordings: moved out of the instance's replay folder into the lease evidence folder, under a lock
  if (ctx.record) {
    try { const t = M.takeRecordings(cfg, { inst, lease, before: rec.before || {}, match: matchId, setup: setup.id }); rec.recordings = t.moved.map((m) => m.file); rec.recording = rec.recordings.sort().at(-1) ?? null; rec.recordingIndex = t.index; }
    catch (e) { rec.recordingError = String(e.message || e); }
  }
  delete rec.before;
  rec.endedAt = new Date().toISOString();
  return rec;
}

export async function runBench({ catalogue, out, insts = ["W"], build, agent = "mentat-bench", maxMatches = Infinity, retries = 2, minutes = 25, maxTurns = 60, record = true, yieldSec = 10, waitSec = M.LEASE_WAIT_SEC, worktree = null, nudge = true, probeMod = `${DESK}/melange-private-mentat-harness/testmods/va-probe` } = {}) {
  const cat = JSON.parse(fs.readFileSync(catalogue, "utf8"));
  const setups = cat.setups.map((s) => ({ ...(cat.defaults || {}), ...s }));
  fs.mkdirSync(out, { recursive: true });
  const doneFile = `${out}/done.jsonl`;
  const ctx = { out, agent, build, worktree, minutes, maxTurns, record, waitSec, nudge, probeMod, catId: cat.id || path.basename(catalogue, ".json") };
  let started = 0;
  const queue = pending(setups, readDone(doneFile), retries);
  log(`bench ${ctx.catId}: ${setups.length} set-ups, ${queue.length} to run on ${insts.join(",")}`);
  const claimed = new Set();
  const worker = async (inst) => {
    for (;;) {
      if (started >= maxMatches) return;
      const next = pending(setups, readDone(doneFile), retries).find((s) => !claimed.has(s.id));
      if (!next) return;
      claimed.add(next.id); started++;
      log(`${inst}: ${next.id}`);
      const r = await runMatch(next, inst, ctx);
      fs.appendFileSync(doneFile, JSON.stringify(r) + "\n");
      log(`${inst}: ${next.id} -> ${r.status}${r.why ? " (" + r.why + ")" : ""}${r.endedBy ? " " + r.endedBy : ""}`);
      claimed.delete(next.id);
      if (r.status === "lease-timeout") await sleep(30000);
      else await sleep(yieldSec * 1000); // pt's waiters poll every 2 s or so: without a pause this process always wins the instance back
    }
  };
  await Promise.all(insts.map((i) => worker(i)));
  const done = readDone(doneFile);
  const left = pending(setups, done, retries);
  return { catalogue: ctx.catId, setups: setups.length, done: setups.filter((s) => done.some((d) => d.setup === s.id && d.status === "done")).length, left: left.map((s) => s.id), doneFile };
}

if (process.argv[1] && path.resolve(process.argv[1]) === path.resolve(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1"))) {
  const r = await runBench({
    catalogue: opt("catalogue"), out: opt("out"), insts: String(opt("insts", "W")).split(",").map((s) => s.trim().toUpperCase()),
    build: opt("build", `${DESK}/melange-wt-aiprobe/dist-va-aiprobe`), agent: opt("agent", "mentat-bench"),
    maxMatches: Number(opt("max-matches", Infinity)), retries: Number(opt("retries", 2)), minutes: Number(opt("minutes", 25)),
    maxTurns: Number(opt("max-turns", 60)), record: opt("record", "1") !== "0", yieldSec: Number(opt("yield", 10)), waitSec: Math.max(3600, Number(opt("wait", 3600))),
    worktree: opt("worktree", `${DESK}/melange-wt-aiprobe`), nudge: opt("nudge", "1") !== "0",
    probeMod: opt("probe", `${DESK}/melange-private-mentat-harness/testmods/va-probe`),
  });
  console.log(JSON.stringify(r));
}
