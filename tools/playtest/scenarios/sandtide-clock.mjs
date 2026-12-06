#!/usr/bin/env node
// sandtide-clock: the game test of Sandtide 1.1's per-team chess clock (validation.md 6.1, task gt-st-1).
//
// Owner rule under test: each team has its own hourglass that runs only during that team's own turns (ending a turn
// early stops it); the water rise stays global (the scheme's RoundTime). Three runs:
//
//   --run scaled   W, offline: a staged Sandtide whose tuning.lua says teamClockMs=40000 and whose Sandworms scheme copy
//                  says RoundTime=150000; an Erg Test Quick Game (level.test) with 2 human teams of 3 worms. Every worm
//                  is parked below the sand line. Team 0 plays full turns (no input: its 45 s timer runs out), team 1
//                  fires a bazooka at once. Ends at the first water rise or after 8 minutes.
//   --run real     W, offline, the shipped defaults (teamClockMs 180000, RoundTime 300000), same play. Ends at the
//                  5:00 water.
//   --run flagfall W (or --inst), offline (fx-st): the scaled run with flagFall on and teamClockMs=20000 in the tuning
//                  copy: team 0's first idle turn must end the moment its glass empties (wum.sim.endTurn from the sim's
//                  clock poll, "[sim] end turn: sandtide ..."), its worms are cursed at that turn end, the tour hold runs
//                  and the game plays on. Ends two turns after the curse or after 6 minutes.
//   --run net      P1 (A hosts, B joins), LocalNet: the Sandworms mode through Landsraad's rules (the only way a
//                  LocalNet lobby plays the Sandworms style; with rules active the sim reads wum.sim.settings(), not
//                  tuning.lua): RoundTime 150000, teamClockMs 30000, lineHeight 500. Team 0 idles, team 1's machine
//                  fires (the va-kit picks the bazooka on both peers, the active machine fires with va.press, the
//                  replicated input path; injected clicks do not reach the game on current builds). pt desync with the
//                  Sandtide clock, curse and hold lines byte-identical on both peers, plus a tour video on each peer.
//
// Every run holds a pt lease (guards on, allowWater for the measurement), backs up and checks the save through the
// lease's guardian, and is killed by the release: a match never reaches its end.
//
// usage: node sandtide-clock.mjs --run scaled|real|net|flagfall --build <dist dir> --plugins <melange-plugins worktree>
//          [--kindjal <mod dir>] [--map Multi.DinerMight] [--tag <t>] [--ev <dir to copy the evidence summary to>]
//          [--max-minutes <n>] [--wait-lease <s>]
// Environment: PT_MJS (the pt CLI it runs; default: the pt.mjs next to this folder). The analysis uses ../lib.
// Prints one JSON object (the verdict summary) on stdout; progress goes to stderr.
import fs from "node:fs";
import path from "node:path";
import { spawn, spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as T from "../lib/turns.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const PT = (process.env.PT_MJS || path.join(HERE, "..", "pt.mjs")).split(String.fromCharCode(92)).join("/");

// ---------------------------------------------------------------- pure analysis (exported for the unit test)
/** Sandtide sim lines of one Melange.log: [{tick (the line's @tick), msg}] for the "sandtide: ..." lines. */
export function sandtideLines(text) {
  const out = [];
  for (const raw of String(text || "").split("\n")) {
    const m = /\[mod\] sandtide @(\d+): (sandtide: .*?)\r?$/.exec(raw);
    if (m) out.push({ at: Number(m[1]), msg: m[2] });
  }
  return out;
}

/**
 * Turns from the sim lines: [{n, team, start, end, startMs: {k: ms}, endMs: {k: ms}}], plus empties and curses.
 * "turn start team=k tick=t" is followed by one "clock team=j ms=x running=r tick=t" per team, the same at "turn end".
 */
export function parseClock(lines) {
  const turns = [], empties = [], curses = [], holds = [];
  let cur = null, at = null;
  for (const { msg } of lines) {
    let m;
    if ((m = /^sandtide: turn start team=(-?\d+) tick=(\d+)/.exec(msg))) { cur = { n: turns.length + 1, team: +m[1], start: +m[2], end: null, startMs: {}, endMs: {} }; turns.push(cur); at = "startMs"; continue; }
    if ((m = /^sandtide: turn end team=(-?\d+) tick=(\d+)/.exec(msg))) {
      if (!cur || cur.end !== null) { cur = { n: turns.length + 1, team: +m[1], start: null, end: null, startMs: {}, endMs: {} }; turns.push(cur); }
      cur.end = +m[2]; at = "endMs"; continue;
    }
    if ((m = /^sandtide: clock team=(\d+) ms=(-?\d+) running=([01]) tick=(\d+)/.exec(msg))) { if (cur && at) cur[at][+m[1]] = { ms: +m[2], running: +m[3], tick: +m[4] }; continue; }
    if ((m = /^sandtide: empty team=(\d+) tick=(\d+)/.exec(msg))) { empties.push({ team: +m[1], tick: +m[2] }); continue; }
    if ((m = /^sandtide: curse team=(\d+) seq=(\d+) slots=(\S*) hold=(\d+) status=(\S+) tick=(\d+)/.exec(msg))) { curses.push({ team: +m[1], seq: +m[2], slots: m[3], hold: +m[4], status: m[5], tick: +m[6] }); continue; }
    if ((m = /^sandtide: the turn hold ended after (\d+) ticks/.exec(msg))) holds.push({ ticks: +m[1] });
  }
  return { turns, empties, curses, holds };
}

/**
 * Probe status lines (va-probe, events.jsonl) of one session: [{wall, tick, turn, team, phase, left, round, water, sudden, scene}].
 */
export function probeRows(records) {
  const out = [];
  for (const j of records) {
    if (j?.data?.mod !== "va-probe" || typeof j.msg !== "string") continue;
    let s; try { s = JSON.parse(j.msg); } catch { continue; }
    if (!s || !s.scene) continue;
    const m = s.match || {};
    out.push({ wall: j.wall ?? j.t ?? null, seq: s.seq, scene: s.scene, tick: m.tick ?? null, turn: m.turn ?? null, team: m.team ?? null, phase: m.phase ?? null,
      left: m.turnLeftMs ?? null, round: m.roundElapsedMs ?? null, water: m.water ?? null, sudden: m.sudden === true, local: !!m.localTurn, alive: s.alive || null });
  }
  return out;
}

/**
 * The checks of the clock rule, from the sim turns and the probe rows:
 *  - own: a team's clock changes only inside its own turns (start..end); between turns nothing moves;
 *  - debit: the active team's debit equals the probe's play time, min(TurnTime - leftover, the clock at turn start), within tol ms.
 *    The leftover is the probe's lowest turnLeftMs after the turn's play began (its retreat and settle lines, and the next
 *    turn's "Ready?" intro, which still shows it: TurnTimeRemaining holds the previous turn's leftover there).
 * Returns {own: {ok, bad: [...]}, debit: {ok, rows: [...]}}.
 */
export function clockChecks(turns, probe, { turnTime = 45000, tol = 200 } = {}) {
  const bad = [];
  const done = turns.filter((t) => t.start !== null && t.end !== null);
  for (let i = 0; i < done.length; i++) {
    const t = done[i];
    for (const k of Object.keys(t.startMs)) {
      const s = t.startMs[k], e = t.endMs[k];
      if (!e) { bad.push(`turn ${t.n}: no end clock line for team ${k}`); continue; }
      if (+k !== t.team && s.ms !== e.ms) bad.push(`turn ${t.n} (team ${t.team}): team ${k}'s clock moved ${s.ms} -> ${e.ms}`);
      if (+k === t.team && e.ms > s.ms) bad.push(`turn ${t.n}: team ${k}'s clock went up ${s.ms} -> ${e.ms}`);
    }
    const nx = done[i + 1];
    if (nx) for (const k of Object.keys(t.endMs)) if (nx.startMs[k] && nx.startMs[k].ms !== t.endMs[k].ms) bad.push(`between turns ${t.n} and ${nx.n}: team ${k}'s clock moved ${t.endMs[k].ms} -> ${nx.startMs[k].ms}`);
  }
  const rows = [];
  for (let i = 0; i < done.length; i++) {
    const t = done[i], nx = done[i + 1] || null;
    const s = t.startMs[t.team], e = t.endMs[t.team];
    if (!s || !e) continue;
    const inTurn = probe.filter((r) => r.tick !== null && r.tick >= t.start && r.tick <= t.end && r.scene === "match");
    const firstPlay = inTurn.findIndex((r) => r.phase === "play");
    let lows = firstPlay >= 0 ? inTurn.slice(firstPlay).filter((r) => r.phase !== "intro" && typeof r.left === "number").map((r) => r.left) : [];
    const nextIntro = nx ? probe.filter((r) => r.tick !== null && r.tick >= nx.start && r.tick <= nx.end && r.phase === "intro" && typeof r.left === "number").map((r) => r.left) : [];
    const leftover = [...lows, ...nextIntro.slice(0, 2)].reduce((a, b) => Math.min(a, b), Infinity);
    // the turn clock ran in this turn when a play-phase line shows it above the leftover (or at TurnTime); a turn whose
    // clock never ran (it read the same value on every line: the first turn of an Erg Test once read 0 throughout and
    // the game ended it from "play" through "settle") played no time at all
    const playLefts = firstPlay >= 0 ? inTurn.slice(firstPlay).filter((r) => r.phase === "play" && typeof r.left === "number").map((r) => r.left) : [];
    const ran = playLefts.some((x) => x > leftover || x === turnTime);
    const played = !Number.isFinite(leftover) ? null : ran ? Math.max(0, turnTime - leftover) : 0;
    const debit = s.ms - e.ms;
    const expect = played === null ? null : Math.min(played, s.ms);
    const ok = expect !== null && Math.abs(debit - expect) <= tol;
    rows.push({ n: t.n, team: t.team, start: t.start, end: t.end, clockStart: s.ms, clockEnd: e.ms, debit, played, ran, expect, diff: expect === null ? null : debit - expect, ok, probeLines: inTurn.length });
  }
  return { own: { ok: bad.length === 0, bad }, debit: { ok: rows.length > 0 && rows.every((r) => r.ok), rows } };
}

/** The first water rise in the probe rows (absolute level above the match's starting level, or the sudden flag). */
export function waterRise(probe, roundMs) {
  const m = probe.filter((r) => r.scene === "match" && r.tick !== null);
  if (!m.length) return null;
  const base = m.map((r) => r.water).filter((w) => typeof w === "number").reduce((a, b) => Math.min(a, b), Infinity);
  const firstBase = m.find((r) => typeof r.water === "number")?.water ?? null;
  const rise = m.find((r) => (typeof r.water === "number" && firstBase !== null && r.water > firstBase) || r.sudden);
  const cross = m.find((r) => typeof r.round === "number" && r.round >= roundMs);
  return { base: Number.isFinite(base) ? base : null, firstBase, rise: rise || null, cross: cross || null };
}

// ---------------------------------------------------------------- harness plumbing

function log(...m) { process.stderr.write(`${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}\n`); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const lastJson = (s) => { const ls = String(s || "").trim().split("\n"); for (let i = ls.length - 1; i >= 0; i--) { try { return JSON.parse(ls[i]); } catch { /* not json */ } } return null; };
function pt(args, timeoutSec = 300) {
  const r = spawnSync(process.execPath, [PT, ...args, "--timeout", String(timeoutSec)], { encoding: "utf8", maxBuffer: 64 << 20, timeout: (timeoutSec + 30) * 1000 });
  const j = lastJson(r.stdout);
  return j || { ok: false, error: `pt ${args[0]}: no JSON (exit ${r.status}) ${String(r.stderr || "").slice(-300)}` };
}
const children = new Set();
function ptBg(args, timeoutSec = 300) {
  return new Promise((res) => {
    const c = spawn(process.execPath, [PT, ...args, "--timeout", String(timeoutSec)], { stdio: ["ignore", "pipe", "pipe"] });
    children.add(c);
    c.on("exit", () => children.delete(c));
    let o = "", e = "";
    c.stdout.on("data", (d) => { o += d; });
    c.stderr.on("data", (d) => { e += d; });
    c.on("close", (code) => res(lastJson(o) || { ok: false, error: `pt ${args[0]}: no JSON (exit ${code}) ${e.slice(-300)}` }));
  });
}
const copyDir = (src, dst) => fs.cpSync(src, dst, { recursive: true, force: true });

// The client Lua that finds flat ground spots around the worms (st-09's driver): [{x, y, z, d}].
const SPOTS = `local m = wum.game.match() local a, b = m.landMin, m.landMax local out = {}
local cx, cz, n = 0, 0, 0 for _, w in ipairs(wum.game.worms()) do cx = cx + w.pos.x cz = cz + w.pos.z n = n + 1 end
cx, cz = cx / n, cz / n
for i = -9, 9 do for j = -9, 9 do local x, z = cx + i * 35, cz + j * 35
 local y0, y1 = b.y + 100, a.y local t, nx, ny, nz = wum.game.landRay(x, y0, z, x, y1, z)
 if t and ny and ny > 0.95 then out[#out + 1] = {x = x, z = z, y = y0 + t * (y1 - y0), d = i * i + j * j} end end end
return wum.json.encode({pts = out})`;
const WORMS = `local o = {} for _, w in ipairs(wum.game.worms() or {}) do o[#o + 1] = {slot = w.slot, team = w.team, alive = w.alive, hp = w.health, y = w.pos.y} end return wum.json.encode(o)`;

async function main(a) {
  const run = a.run;
  if (!["scaled", "real", "net", "flagfall"].includes(run)) { log("usage: --run scaled|real|net|flagfall --build <dist> --plugins <melange-plugins worktree>"); return 1; }
  const cfg = loadConfig();
  const net = run === "net";
  const flag = run === "flagfall" || (net && a.flagfall === true);  // --run net --flagfall: the rules say flagFall
  const tag = String(a.tag || `${run}-${Date.now().toString(36)}`);
  const plugins = String(a.plugins || "").split(String.fromCharCode(92)).join("/");
  const build = String(a.build || "");
  const kindjal = String(a.kindjal || `${plugins}/plugins/kindjal/mod`);
  const probeMod = String(a.probe || "C:/Users/Jamin/Desktop/melange-private/testmods/va-probe");
  const kitMod = String(a.kit || "C:/Users/Jamin/Desktop/melange-private/testmods/va-kit");
  const fold = String(a.foldspace || "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace");
  const map = String(a.map || "Multi.DinerMight");
  const ev = a.ev ? String(a.ev) : null;
  const limitMin = Number(a["max-minutes"] || (run === "scaled" ? 8 : run === "real" ? 10 : flag ? 6 : 10));
  if (!fs.existsSync(`${plugins}/plugins/sandtide/mod/spice.json`)) { log("no plugins/sandtide in", plugins); return 1; }
  if (!fs.existsSync(`${build}/melange.asi`)) { log("no melange.asi in", build); return 1; }

  // ---- 1. stage Sandtide (a scaled tuning and scheme copy for the scaled run; the shipped mod otherwise)
  const stage = `${cfg.state}/stage/gt-st-1-${tag}`;
  fs.rmSync(stage, { recursive: true, force: true });
  fs.mkdirSync(stage, { recursive: true });
  const st = `${stage}/sandtide`;
  copyDir(`${plugins}/plugins/sandtide/mod`, st);
  const schemeFile = `${st}/schemes/sandworms.json`;
  const scheme = JSON.parse(fs.readFileSync(schemeFile, "utf8"));
  const P = { teamClockMs: 180000, roundMs: scheme.fields.RoundTime, turnTime: scheme.fields.TurnTime, lineHeight: 250, how: "shipped defaults" };
  if (run === "scaled" || run === "flagfall") {
    const glass = flag ? 20000 : 40000;
    let tuning = fs.readFileSync(`${plugins}/plugins/sandtide/mod/sim/tuning.lua`, "utf8").replace(/^(\s*)teamClockMs(\s*)=\s*\d+,/m, `$1teamClockMs$2= ${glass},`);
    if (!new RegExp(`^\\s*teamClockMs\\s*= ${glass},`, "m").test(tuning)) throw new Error("tuning.lua: no teamClockMs line");
    if (flag) {
      tuning = tuning.replace(/^(\s*)flagFall(\s*)=\s*false,/m, "$1flagFall$2= true,");
      if (!/^\s*flagFall\s*= true,/m.test(tuning)) throw new Error("tuning.lua: no flagFall line");
    }
    fs.writeFileSync(`${stage}/tuning-scaled.lua`, tuning);
    const r = spawnSync("python", [`${plugins}/plugins/sandtide/tools/sync_tuning.py`, "--mod", st, "--tuning", `${stage}/tuning-scaled.lua`], { encoding: "utf8" });
    if (r.status !== 0) throw new Error(`sync_tuning.py: ${r.stderr || r.stdout}`);
    scheme.fields.RoundTime = 150000;
    fs.writeFileSync(schemeFile, JSON.stringify(scheme, null, 2) + "\n");
    Object.assign(P, { teamClockMs: glass, roundMs: 150000, flagFall: flag, how: `tuning copy teamClockMs=${glass}${flag ? " flagFall=true" : ""}, scheme copy RoundTime=150000` });
  }
  const rulesDoc = { format: "melange-rules-1", name: "gt-st-1 scaled", mode: "sandtide/sandworms", scheme: { RoundTime: 150000 }, mods: { sandtide: { teamClockMs: 30000, lineHeight: 500 } } };
  if (net && flag) { rulesDoc.name = "fx-st flag fall"; rulesDoc.mods.sandtide.flagFall = true; }
  if (net) Object.assign(P, { teamClockMs: 30000, roundMs: 150000, lineHeight: 500, flagFall: flag, how: `rules mode sandtide/sandworms: RoundTime 150000, teamClockMs 30000, lineHeight 500${flag ? ", flagFall true" : ""}` });
  log("stage", st, P);

  // ---- 2. lease (all or nothing; poll while the box is busy, up to --wait-lease s)
  // a local run takes the first free instance of --inst (W, or a list such as W,A,B: each is tried in turn)
  const cands = net ? null : String(a.inst || "W").toUpperCase().split(",").filter(Boolean);
  const insts = net ? String(a.insts || "A,B").toUpperCase().split(",") : [cands[0]];
  let solo = net ? null : cands[0];
  const guards = `on,matchStarted,allowWater=${net ? 90 : 60}`;
  let lease = null;
  const waitUntil = Date.now() + Number(a["wait-lease"] || 1800) * 1000;
  while (!lease) {
    for (const want of net ? [insts.join(",")] : cands) {
      const r = pt(["lease", "--inst", want, "--guards", guards, "--max-minutes", String(limitMin + 12), "--agent", String(a.agent || "gt-st-1"), "--purpose", `sandtide clock ${run} (${tag})`, "--wait", net || cands.length === 1 ? "50" : "5"], 60);
      if (r.ok && r.lease) { lease = r.lease.id; if (!net) { solo = want; insts[0] = want; } break; }
      log("lease busy:", want, (r.reasons || [r.error]).join("; ").slice(0, 200));
    }
    if (lease) break;
    if (Date.now() > waitUntil) { log("no lease"); return 1; }
    await sleep(1000);
  }
  log("lease", lease);
  const runDir = `${cfg.state}/runs/${lease}`;
  let released = false;
  const release = () => { if (released) return null; released = true; const r = pt(["release", "--id", lease], 120); log("release", r.endReason || r.error); return r; };
  process.on("SIGINT", () => { release(); process.exit(130); });
  const res = { scenario: "sandtide-clock", run, tag, lease, params: P, map: net ? "(lobby)" : map, checks: {}, notes: [] };
  const chk = (name, pass, detail) => { res.checks[name] = { pass: !!pass, detail: String(detail).slice(0, 600) }; log(`CHECK ${name}: ${pass ? "pass" : "FAIL"} - ${String(detail).slice(0, 300)}`); };
  let exitCode = 1;
  try {
    // ---- 3. deploy
    const mods = [`va-probe=${probeMod}`, `sandtide=${st}`, `kindjal=${kindjal}`];
    const only = ["va-probe", "sandtide", "kindjal"];
    if (net) { mods.push(`va-kit=${kitMod}`, `foldspace=${fold}`); only.push("va-kit", "foldspace"); }
    const d = pt(["deploy", "--lease", lease, "--build", build, "--profile", net ? "net" : "solo", "--mods", mods.join(","), "--only", only.join(","), "--ini", "Rules.Dir=Melange/rules-gtst1"], 240);
    if (!d.ok) throw new Error(`deploy: ${d.error || JSON.stringify(d).slice(0, 300)}`);
    log("deployed", build);

    // ---- 4. to the match
    const infos = {};
    if (!net) {
      const l = pt(["launch", "--lease", lease, "--inst", solo, "--ready-sec", "170"], 200);
      if (!l.ok) throw new Error(`launch: ${l.error}`);
      infos[solo] = G.readInfo(cfg, lease, solo);
      const b = pt(["flow", "boot", "--lease", lease, "--inst", solo, "--run-id", `gtst1-${tag}`], 200);
      if (!b.ok) throw new Error(`boot: ${JSON.stringify(b.failed || b.error)}`);
      const fields = { ...scheme.fields };
      let started = false;
      for (let attempt = 1; attempt <= 3 && !started; attempt++) {
        const mark = G.readFrom(G.melangeLog(cfg, solo), 0).size;
        const r = await G.rpc(cfg, solo, infos[solo], "level.test", { base: map, teams: [{ human: true, worms: 3 }, { human: true, worms: 3 }], scheme: { name: scheme.key, fields } }, { timeoutMs: 20000 });
        log("level.test", attempt, JSON.stringify(r.result).slice(0, 200));
        for (let i = 0; i < 360 && !started; i++) {
          const t = G.readFrom(G.melangeLog(cfg, solo), mark).text;
          if (/\[levels\] test failed/.test(t)) { log("level.test failed:", (t.match(/\[levels\] test failed.*/) || [""])[0]); break; }
          if (/sandtide: game style (?!FETXT\.Scheme\.Sandworms)\S+ - not Sandworms/.test(t)) { log("another style started: ESCAPE"); pt(["keys", "--lease", lease, "--inst", solo, "--seq", "key ESCAPE;wait 2500"], 60); break; }
          if (/sandtide: game style FETXT\.Scheme\.Sandworms - the Sandworms rules are on/.test(t)) started = true;
          else await sleep(250);
        }
      }
      if (!started) throw new Error("no Sandworms Test match started");
    } else {
      const ls = await Promise.all(insts.map((i) => ptBg(["launch", "--lease", lease, "--inst", i, "--ready-sec", "170"], 200)));
      for (const [k, l] of ls.entries()) if (!l.ok) throw new Error(`launch ${insts[k]}: ${l.error}`);
      for (const i of insts) infos[i] = G.readInfo(cfg, lease, i);
      // the host's draft and its "use these rules" switch, before the lobby exists (the owner publishes on the lobby screen)
      let set = null;
      for (let k = 0; k < 40; k++) {
        try { set = (await G.rpc(cfg, insts[0], infos[insts[0]], "rules.set", { doc: rulesDoc, source: "gt-st-1" }, { timeoutMs: 15000 })).result; } catch (e) { set = { ok: false, error: String(e.message || e) }; }
        if (set && set.ok) break;
        await sleep(1500);
      }
      if (!set || !set.ok) throw new Error(`rules.set on ${insts[0]}: ${JSON.stringify(set).slice(0, 300)}`);
      const on = pt(["verb", "--lease", lease, "--inst", insts[0], "rules.local on"], 60);
      res.rules = { set, local: on.ok, hash16: set.hash16 };
      log("rules", set.hash16, "local on", on.ok);
      const f = pt(["flow", "localnet", "--lease", lease, "--launched", "--run-id", `gtst1-${tag}`], 530);
      if (!f.ok) throw new Error(`flow localnet: ${JSON.stringify(f.failed || f.error).slice(0, 400)}`);
      for (const i of insts) {
        let ok = false;
        for (let k = 0; k < 120 && !ok; k++) { ok = /sandtide: game style FETXT\.Scheme\.Sandworms - the Sandworms rules are on/.test(G.readFrom(G.melangeLog(cfg, i), 0).text); if (!ok) await sleep(250); }
        if (!ok) throw new Error(`${i}: the Sandworms rules did not come on (no style line)`);
      }
    }
    log("match up");
    const watch = net ? insts : [solo];
    const drvs = Object.fromEntries(watch.map((i) => [i, T.realDrv(cfg, i, infos[i])]));
    const logOf = (i) => G.readFrom(G.melangeLog(cfg, i), 0).text;

    // ---- 5. offline: park every worm below the sand line, so only the clock decides who is cursed
    if (!net) {
      let line = null;
      for (let k = 0; k < 80 && line === null; k++) {
        const m = /sandtide: sand line at Y (-?[\d.]+) .*base (-?[\d.]+)\)/.exec(logOf(solo));
        if (m) line = { y: +m[1], base: +m[2] }; else await sleep(250);
      }
      if (line) {
        const sp = JSON.parse((await G.rpc(cfg, solo, infos[solo], "lua.eval", { target: "client", code: SPOTS })).result.text);
        const lo = sp.pts.filter((p) => p.y > line.base + 40 && p.y < line.y - 12).sort((x, y) => x.d - y.d);
        const ws = JSON.parse((await G.rpc(cfg, solo, infos[solo], "lua.eval", { target: "client", code: WORMS })).result.text);
        const used = [];
        for (const w of ws) {
          const p = lo.find((q) => used.every((u) => (q.x - u[0]) ** 2 + (q.z - u[1]) ** 2 > 70 ** 2));
          if (!p) { res.notes.push(`no spot below the line for slot ${w.slot}`); continue; }
          used.push([p.x, p.z]);
          await G.rpc(cfg, solo, infos[solo], "level.test.placeWorm", { worm: w.slot, pos: [p.x, p.y + 4, p.z] });
        }
        res.line = { ...line, parked: used.length, worms: ws.length };
        log("parked", used.length, "of", ws.length, "worms below the line", line);
      } else res.notes.push("the sand line line was not seen: worms not parked");
    }

    // ---- 6. the tour video(s), armed on the curse of team 0
    const vids = watch.map((i) => ptBg(["video", "--lease", lease, "--inst", i, "--label", `tour-${i}`, "--seconds", "18", "--start-on", "sandtide: curse team=0 ", "--start-timeout", "480"], 520));

    // ---- 7. play: team 0 idles (full turns), team 1 fires at once on its machine
    const hardAt = Date.now() + limitMin * 60000;
    const handled = new Set();
    const acts = [];
    let curseSeen = 0, riseAt = 0, stopAt = 0, lastSeq = {}, silentSince = Date.now(), grabs = [];
    const firstWater = {};
    while (Date.now() < hardAt && !(stopAt && Date.now() >= stopAt)) {
      let fresh = false;
      for (const i of watch) {
        const b = T.brief(drvs[i].probe());
        if (!b) continue;
        if (b.seq !== lastSeq[i]) { lastSeq[i] = b.seq; fresh = true; }
        const p = drvs[i].probe()?.match;
        if (p && typeof p.water === "number" && firstWater[i] === undefined) firstWater[i] = p.water;
        if (p && !riseAt && ((typeof p.water === "number" && p.water > firstWater[i]) || p.sudden === true)) {
          riseAt = Date.now(); log("WATER", i, JSON.stringify({ water: p.water, sudden: p.sudden, round: p.roundElapsedMs, turn: p.turn }));
          grabs.push(ptBg(["grab", "--lease", lease, "--inst", i, "--label", "water"], 60));
          stopAt = Date.now() + 4000;
        }
        if (b.scene === "match" && b.phase === "play" && b.localTurn && b.team === 1 && !handled.has(b.turn)) {
          handled.add(b.turn);
          const drv = drvs[i];
          const sel = await T.select(drv, { weapon: "bazooka", via: net ? "kit" : "testapi", sec: 12 });
          const f = await T.fire(drv, { via: net ? "press" : "drive", aim: { dir: "up", n: 450 }, power: 900, maxShots: 1, sec: 20 });
          acts.push({ turn: b.turn, inst: i, team: b.team, select: sel.ok ? "ok" : sel.why, fire: f.ok ? `ok ${f.leftPlay?.phase} after ${f.leftPlay?.ms} ms` : f.why });
          log("team 1 turn", b.turn, "on", i, "select", sel.ok ? "ok" : sel.why, "fire", f.ok ? "ok" : f.why);
        } else if (b.scene === "match" && b.phase === "play" && b.team === 0 && !handled.has(b.turn)) {
          handled.add(b.turn); acts.push({ turn: b.turn, inst: i, team: 0, idle: true }); log("team 0 turn", b.turn, "idles");
        }
      }
      if (fresh) silentSince = Date.now();
      if (Date.now() - silentSince > 60000) { res.notes.push("the probe went silent for 60 s"); break; }
      if (!watch.every((i) => drvs[i].alive())) { res.notes.push("a game exited during the play"); break; }
      // the curse: two shots of the tour on the first watcher (the video records the rest)
      const cur = parseClock(sandtideLines(logOf(watch[0]))).curses.filter((c) => c.team === 0 && c.status === "ok");
      if (cur.length > curseSeen) {
        curseSeen = cur.length;
        if (curseSeen === 1) {
          const who = watch;
          grabs.push((async () => { await sleep(1500); for (const i of who) await ptBg(["grab", "--lease", lease, "--inst", i, "--label", `tour1-${i}`], 60); await sleep(3500); for (const i of who) await ptBg(["grab", "--lease", lease, "--inst", i, "--label", `tour2-${i}`], 60); })());
        }
      }
      // the flag-fall run ends two turns after the curse (the tour hold ran and the game played on)
      if (flag && !stopAt && curseSeen) {
        const P0 = parseClock(sandtideLines(logOf(watch[0])));
        const c0 = P0.curses.find((c) => c.team === 0 && c.status === "ok");
        if (c0 && P0.turns.filter((t) => t.start !== null && t.start > c0.tick).length >= 2) { log("two turns after the curse: stop"); stopAt = Date.now() + 3000; }
      }
      // the real-time run ends at the water; the scaled ones too (or at the limit)
      await sleep(300);
    }
    res.acts = acts;
    res.stoppedBy = riseAt ? "water" : Date.now() >= hardAt ? "time limit" : "other";
    await Promise.all(grabs);
    for (const i of watch) await ptBg(["grab", "--lease", lease, "--inst", i, "--label", `end-${i}`], 60);

    // ---- 8. the network check, before the release (it asks both games); the spectator runs a few seconds behind, so
    // first let both peers reach the same turn
    if (net) {
      for (let k = 0; k < 40; k++) { const t = insts.map((i) => T.brief(drvs[i].probe())?.turn); if (t[0] === t[1]) break; await sleep(500); }
      await sleep(2000);
      const pats = ["\\[mod\\] sandtide @\\d+: sandtide: (turn start|turn end|clock|empty|curse|the turn hold)", "\\[sim\\] turn hold: (\\S+ armed|next turn start deferred|released at)"];
      if (flag) pats.push("\\[sim\\] end turn: ");
      const dz = pt(["desync", "--lease", lease, "--turns", "3", "--lines", pats.join(",")], 150);
      res.desync = { verdict: dz.verdict, pass: dz.pass, checks: (dz.checks || []).map((c) => `${c.name}: ${c.pass ? "ok" : "FAIL"} ${String(c.detail || "").slice(0, 160)}`) };
      chk("desync", dz.ok && dz.pass, `${dz.verdict ?? dz.error}: ${(dz.checks || []).filter((c) => !c.pass).map((c) => c.name + " " + c.detail).join("; ").slice(0, 400) || "every check ok"}`);
    }
    // the logs, from every watched instance, before the release rotates nothing (collect copies them into the run)
    const per = {};
    for (const i of watch) {
      const text = logOf(i);
      const recs = [];
      for (const n of G.eventFiles(infos[i].sessionDir)) for (const l of fs.readFileSync(`${infos[i].sessionDir}/${n}`, "utf8").split("\n")) { if (l.includes("va-probe")) { try { recs.push(JSON.parse(l)); } catch { /* partial */ } } }
      per[i] = { lines: sandtideLines(text), probe: probeRows(recs), text };
    }
    const col = pt(["collect", "--lease", lease, "--scenario", "sandtide-clock", "--worktree", plugins, "--worktree", path.dirname(build)], 200);
    if (!col.ok) res.notes.push(`collect: ${col.error}`);
    const vr = await Promise.race([Promise.all(vids), sleep(30000).then(() => null)]);
    res.videos = vr ? vr.map((v) => (v.ok ? { file: v.file, seconds: v.seconds, startLagMs: v.startLagMs } : { error: v.error || v.why })) : "still recording";

    // ---- 9. release (kills the match before its end), then the checks
    const rel = release();
    res.release = rel && { endReason: rel.endReason, killed: rel.killed };

    const main0 = watch[0];
    const S = parseClock(per[main0].lines);
    const C = clockChecks(S.turns, per[main0].probe, { turnTime: P.turnTime, tol: 200 });
    res.turns = C.debit.rows;
    res.empties = S.empties; res.curses = S.curses; res.holdsEnded = S.holds;
    chk("clock-own-turns", C.own.ok && S.turns.length >= 3, C.own.ok ? `${S.turns.length} turns: every clock moved only inside its own team's turns` : C.own.bad.slice(0, 6).join("; "));
    chk("clock-debit-vs-probe", C.debit.ok, C.debit.rows.map((r) => `t${r.n}/team${r.team} debit ${r.debit} played ${r.played} diff ${r.diff}`).join("; "));
    const t1 = C.debit.rows.filter((r) => r.team === 1);
    const early = t1.filter((r) => r.played !== null && r.played < P.turnTime - 1000);
    if (run !== "real" || t1.length) chk("early-shot-stops-clock", t1.length >= 1 && early.length === t1.length && t1.every((r) => r.ok), t1.map((r) => `t${r.n}: played ${r.played} ms, debit ${r.debit} ms`).join("; ") || "no team 1 turn");
    const e0 = S.empties.find((e) => e.team === 0), e1 = S.empties.find((e) => e.team === 1);
    if (run === "real") {
      // team 0 reaches 3:00 (its glass empties) while team 1 has used less than 1:00
      const at = e0 ? S.turns.find((t) => t.start !== null && t.start <= e0.tick && (t.end === null || t.end >= e0.tick)) : null;
      const t1left = at ? (at.endMs[1] || at.startMs[1])?.ms : null;
      chk("team0-empties-team1-under-1min", !!e0 && t1left !== null && P.teamClockMs - t1left < 60000, e0 ? `team 0 empty at tick ${e0.tick}; team 1 then had ${t1left} ms left (used ${P.teamClockMs - t1left} ms)` : "team 0's glass never emptied");
    } else {
      const c0 = S.curses.find((c) => c.team === 0);
      const endTurn = e0 ? S.turns.find((t) => t.start !== null && t.start <= e0.tick && t.end !== null && t.end >= e0.tick) : null;
      chk("team0-first-and-cursed-at-turn-end", !!e0 && (!e1 || e1.tick > e0.tick) && !!c0 && !!endTurn && c0.tick === endTurn.end && endTurn.team === 0 && c0.status === "ok",
        `empty0 ${e0 ? e0.tick : "-"}, empty1 ${e1 ? e1.tick : "-"}, curse ${c0 ? `team ${c0.team} seq ${c0.seq} slots ${c0.slots} hold ${c0.hold} status ${c0.status} tick ${c0.tick}` : "-"}, turn end ${endTurn ? endTurn.end : "-"}`);
      chk("team1-not-cursed", !S.curses.some((c) => c.team === 1) && !e1, `curses: ${S.curses.map((c) => `team${c.team}@${c.tick}/${c.status}`).join(", ") || "none"}; team 1 empty: ${e1 ? e1.tick : "never"}`);
    }
    if (flag) {
      // the glass's empty transition ends the turn from the sim at once (wum.sim.endTurn), and nothing refuses it
      const text = per[main0].text;
      const e0f = S.empties.find((e) => e.team === 0);
      const tf = e0f ? S.turns.find((t) => t.start !== null && t.start <= e0f.tick && t.end !== null && t.end >= e0f.tick) : null;
      const ends = [...text.matchAll(/\[sim\] end turn: (\S+) ended turn (\d+) at tick (\d+) \(.*?, (-?\d+) ms of turn time left\)/g)].map((m) => ({ mod: m[1], turn: +m[2], tick: +m[3], left: +m[4] }));
      const refused = [...text.matchAll(/\[sim\] end turn: sandtide refused .*/g)].map((m) => m[0]);
      const ef = e0f ? ends.find((x) => x.mod === "sandtide" && x.tick === e0f.tick) : null;
      // the play stops at the empty tick: the probe (1 line a second) shows no "play" after it in that turn and the turn
      // clock frozen; the engine then settles the turn as after its own timer (measured: ~120 ticks to Turn.Ended)
      const after = e0f && tf ? per[main0].probe.filter((r) => r.tick !== null && r.tick > e0f.tick && r.tick <= tf.end) : [];
      const playAfter = after.filter((r) => r.phase === "play" && r.tick > e0f.tick + 10);
      const frozen = after.filter((r) => typeof r.left === "number").map((r) => r.left);
      res.flagFall = { empty: e0f, turn: tf && { team: tf.team, start: tf.start, end: tf.end }, endTurns: ends, refused, after: after.map((r) => `${r.tick}:${r.phase}:${r.left}`) };
      chk("flagfall-ends-turn", !!e0f && !!tf && tf.team === 0 && !!ef && ef.left > 10000 && refused.length === 0 && after.length > 0 && playAfter.length === 0 &&
        frozen.every((x) => x === frozen[0]) && tf.end - e0f.tick <= 1500,
        `empty team 0 at ${e0f ? e0f.tick : "-"}; sim end turn ${ef ? `turn ${ef.turn} tick ${ef.tick} with ${ef.left} ms left` : "-"}; probe after: ${res.flagFall.after.join(" ")}; turn end ${tf ? tf.end : "-"} (+${tf && e0f ? tf.end - e0f.tick : "-"} ticks); refused ${refused.length}`);
      const warns = text.split("\n").filter((l) => /sandtide: flag ?fall|flagFall needs/i.test(l)).map((l) => l.replace(/^.*\] /, "").trim());
      chk("flagfall-no-warning", warns.length === 0, warns.slice(0, 3).join(" | ") || "none");
      const c0f = S.curses.find((c) => c.team === 0 && c.status === "ok" && c.hold > 0);
      const nextStart = c0f ? S.turns.find((t) => t.start !== null && t.start > c0f.tick) : null;
      chk("flagfall-tour-then-play-on", !!c0f && !!nextStart && nextStart.start >= c0f.tick + c0f.hold - 2 && S.holds.length > 0,
        `curse ${c0f ? `tick ${c0f.tick} hold ${c0f.hold}` : "-"}; next turn start ${nextStart ? nextStart.start : "-"}; holds ended ${JSON.stringify(S.holds)}`);
    }
    const W = waterRise(per[main0].probe, P.roundMs);
    res.water = W;
    if (flag) { /* stopped two turns after the curse, long before the water */ } else if (W && W.rise) {
      const sim = S.turns.filter((t) => t.start !== null);
      const crossTick = W.cross ? W.cross.tick : null;
      const after = crossTick === null ? [] : sim.filter((t) => t.start > crossTick);
      const okTurn = crossTick !== null && W.rise.tick >= crossTick && (after.length < 2 || W.rise.tick <= after[1].start);
      chk("water-at-roundtime", okTurn && Math.abs((W.cross?.round ?? 0) - P.roundMs) <= 1500,
        `round clock reached ${P.roundMs} ms (probe ${W.cross?.round} ms) at tick ${crossTick}; first rise at tick ${W.rise.tick} (round ${W.rise.round} ms, water ${W.firstBase} -> ${W.rise.water}, sudden ${W.rise.sudden}); turn starts after the crossing: ${after.slice(0, 2).map((t) => t.start).join(", ") || "none"}`);
    } else chk("water-at-roundtime", false, `no water rise seen (stopped by ${res.stoppedBy}; last round ${per[main0].probe.filter((r) => typeof r.round === "number").pop()?.round ?? "-"} ms)`);

    if (net) {
      // clock and curse lines, hold ticks: byte-identical on both peers (also part of pt desync's --lines)
      const norm = (i) => per[i].lines.filter((l) => /^sandtide: (turn start|turn end|clock|empty|curse|the turn hold)/.test(l.msg)).map((l) => `@${l.at} ${l.msg}`);
      const [la, lb] = insts.map(norm);
      const n = Math.min(la.length, lb.length);
      const diffAt = la.slice(0, n).findIndex((x, k) => x !== lb[k]);
      chk("clock-lines-identical", n > 0 && diffAt < 0 && Math.abs(la.length - lb.length) <= 2, diffAt < 0 ? `${n} lines identical (A ${la.length}, B ${lb.length})` : `line ${diffAt + 1}: '${la[diffAt]}' vs '${lb[diffAt]}'`);
      const holdLines = (i) => per[i].text.split("\n").filter((l) => /\[sim\] turn hold: (\S+ armed|next turn start deferred|released at)/.test(l)).map((l) => l.replace(/^.*\[sim\] /, "").trim());
      const [ha, hb] = insts.map(holdLines);
      const SB = parseClock(per[insts[1]].lines);
      const cursesSame = JSON.stringify(S.curses) === JSON.stringify(SB.curses);
      chk("curse-and-hold-ticks-identical", S.curses.length > 0 && cursesSame && ha.length > 0 && JSON.stringify(ha) === JSON.stringify(hb.slice(0, ha.length)),
        `curses A ${JSON.stringify(S.curses)} B ${JSON.stringify(SB.curses)}; holds A [${ha.join(" | ")}] B [${hb.join(" | ")}]`);
      // no freeze in the tour hold: on both peers the sim ran through the hold and the next turn started
      const c0 = S.curses.find((c) => c.team === 0 && c.hold > 0);
      const nf = insts.map((i) => {
        if (!c0) return { i, ok: false, why: "no curse with a hold" };
        const P2 = parseClock(per[i].lines);
        const nextStart = P2.turns.find((t) => t.start !== null && t.start > c0.tick);
        const ended = P2.holds.length > 0;
        const ticks = per[i].probe.filter((r) => r.tick !== null && r.tick > c0.tick).map((r) => r.tick);
        return { i, ok: !!nextStart && ended && ticks.some((t) => t >= c0.tick + c0.hold), nextStart: nextStart?.start ?? null, holdEnded: ended, maxTick: ticks.length ? Math.max(...ticks) : null };
      });
      chk("no-freeze-in-tour-hold", nf.every((x) => x.ok) && res.release?.endReason === "released", JSON.stringify(nf) + ` end ${res.release?.endReason}`);
    }
    // the shots and the video of the tour
    const shots = fs.existsSync(`${runDir}/shots`) ? fs.readdirSync(`${runDir}/shots`) : [];
    res.shots = shots;
    if (run !== "real") chk("curse-evidence", shots.some((s) => /tour1/.test(s)) && Array.isArray(res.videos) && res.videos.some((v) => v.file), `shots ${shots.filter((s) => /tour/.test(s)).join(", ")}; videos ${JSON.stringify(res.videos)}`);
    exitCode = 0;
  } catch (e) {
    res.error = String(e.stack || e).slice(0, 800);
    log("ERROR", res.error);
  } finally {
    for (const c of children) { try { c.kill(); } catch { /* gone */ } }
    const rel = release();
    if (rel && !res.release) res.release = { endReason: rel.endReason, killed: rel.killed };
  }
  // ---- 10. the verdict (the lease's end and the guardian's findings join it)
  const checks = Object.entries(res.checks).map(([k, v]) => `${k}=${v.pass ? "pass" : "fail"}:${v.detail.replace(/\s+/g, " ").slice(0, 300)}`);
  if (res.error) checks.push(`scenario=fail:${res.error.replace(/\s+/g, " ").slice(0, 300)}`);
  const vargs = ["verdict", "--lease", lease, "--scenario", `sandtide-clock-${run}`];
  for (const c of checks) vargs.push("--check", c);
  vargs.push("--finish");
  const v = pt(vargs, 120);
  res.verdict = { pass: v.pass, ok: v.ok, file: v.file, errors: v.errors, problems: v.problems };
  try { fs.writeFileSync(`${runDir}/sandtide-clock.json`, JSON.stringify(res, null, 1)); } catch { /* run folder gone */ }
  if (ev) { fs.mkdirSync(ev, { recursive: true }); fs.writeFileSync(`${ev}/${run}-${tag}.json`, JSON.stringify(res, null, 1)); }
  process.stdout.write(JSON.stringify({ ok: exitCode === 0 && v.pass === true, run, lease, pass: v.pass, checks: res.checks, error: res.error || null, runDir }) + "\n");
  return exitCode === 0 && v.pass === true ? 0 : 1;
}

// ---------------------------------------------------------------- entry
const argv = process.argv.slice(2);
const isMain = process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const a = {};
  for (let i = 0; i < argv.length; i++) if (argv[i].startsWith("--")) a[argv[i].slice(2)] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true;
  main(a).catch((e) => { process.stderr.write(String(e?.stack || e) + "\n"); return 1; }).then((code) => process.exit(code));
}
