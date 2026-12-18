// mentat-offline.mjs: the offline game tests of the Mentat build that gt-offline-bench runs (DESIGN 6.2 O4-O8, O10, O12, O13).
//
//   node mentat-offline.mjs plan   <test> --out <dir> [--n 10]      write <dir>/bench-catalogue.json (the set-ups, with their seeds)
//   node mentat-offline.mjs run    <test> --out <dir> --insts 'A|B,W' [--build <dist>] [--mod <mentat mod copy>] [--max-matches n]
//   node mentat-offline.mjs analyze <test> --out <dir> [--json file]
//
// tests: o4 (God vs Mentat CPU5 and vs a vanilla CPU5: [CpuTest] StockTeams), more are added below as they are written.
// Every set-up is one match: a rules document with the roster (map, wind seed and mirror as in calib-stock's catalogue), played by
// mentat-bench (one solo lease per match, --wait >= 3600 s, guards "on,matchStarted,allowKills,...", SaveSandbox by the profile,
// [Wormsign] Record=0 unless a test records on purpose). Every seed (the game's [CpuTest] Seed = windSeed, each team's seed) is in the
// bench catalogue file, so a failed run can be repeated.
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import * as T from "./mentat-stats.mjs";
import { readCatalogue } from "./calib-stock.mjs";
import * as M from "./mentat-lib.mjs";
import { pt, lua as luaCall, sleep, log, keys as ptKeys, probe } from "./landsraad-lib.mjs";

const DESK = "C:/Users/Jamin/Desktop";
const HERE = path.dirname(fileURLToPath(import.meta.url)).replace(/\\/g, "/");
const WT = path.resolve(HERE, "../../..").replace(/\\/g, "/");
const DATA = `${DESK}/melange-private-mentat-harness/data/mentat-calibration`;
const TE = `${DESK}/WUMFix/testenv`;
const SCR = "C:/Users/Jamin/AppData/Local/Temp/claude/s/343997517918/scratchpad/ai/gtoff";
const a = process.argv.slice(2);
const opt = (n, d) => { const i = a.indexOf(`--${n}`); return i >= 0 ? a[i + 1] : d; };

export const NAMES = ["House Varkesh", "House Morvane", "House Ilvane", "House Tovash"];
/** Mean health and alive worms per team, read at the end of a match (the mentat mod's environment). */
export const FINAL_LUA = `local a,h={},{} for _,w in ipairs(wum.game.worms() or {}) do if w.alive then a[w.team]=(a[w.team] or 0)+1 h[w.team]=(h[w.team] or 0)+w.health end end local s="" for k=0,7 do s=s..(a[k] or 0)..":"..math.floor(h[k] or 0).."," end return s`;

/** One duel set-up in mentat-bench's `level` starter form. teams: [{level, persona, seed, worms, name}] (the first starts unless mirror). */
export function duel(cat, { id, cell, schemeName = "allItems", teams, maxTurns = 60, mods = {}, ini = [], minutes = 45, extra = {} }) {
  const sc = cat.schemes[schemeName];
  const doc = { format: "melange-rules-1", mode: sc.mode, ...(sc.scheme ? { scheme: sc.scheme } : {}), ...(extra.weapons ? { weapons: extra.weapons } : sc.weapons ? { weapons: sc.weapons } : {}), ...(extra.docMods ? { mods: extra.docMods } : {}),
    teams: { spawns: "engine", ai: teams.map((t, i) => ({ level: t.level, name: t.name || NAMES[i], persona: t.persona || "neutral", seed: t.seed, side: i + 1, worms: t.worms || 4 })) } };
  return { id, starter: "level", arm: "duel", map: cell.map, windSeed: cell.windSeed, mirror: !!cell.mirror, scheme: schemeName, levels: teams.map((t) => t.level),
    teams: Object.fromEntries(teams.map((t, i) => [i, { level: t.level, ...(t.persona ? { persona: t.persona } : {}) }])), rules: doc, maxTurns, stopAtSuddenDeath: true, allTurns: true,
    guards: "on,matchStarted,allowKills,allowWater,allowEnd,freezeSec=90", minutes, mods, ini: ["Testing.Enabled=1", ...ini], finalLua: FINAL_LUA, seeds: teams.map((t) => t.seed), ...extra.setup };
}
export const QUICK2 = "moveto 20 740;wait 300;key RETURN;wait 3000;key RETURN;wait 4000;key DOWN;wait 500;key RETURN;wait 2500;key RETURN";
export const MAPS = ["Multi.DinerMight", "Multi.RiverBoatHarbour", "Multi.MineAllMine", "Multi.RobInTheHood", "Multi.DesertOasis", "Multi.LandWormsForgot"];

// ================================================================ reading a finished run
const jl = (f) => (fs.existsSync(f) ? fs.readFileSync(f, "utf8").split("\n").filter(Boolean).map((l) => { try { return JSON.parse(l); } catch { return null; } }).filter(Boolean) : []);
/** {matches: done matches (last record per set-up), rows: aiwatch rows with their match record} */
export function readRun(out) {
  const done = new Map();
  for (const d of jl(`${out}/done.jsonl`)) if (d.status === "done") done.set(d.setup, d);   // a replayed set-up replaces its aborted try
  const byMatch = new Map([...done.values()].map((d) => [d.match, d]));
  const rows = [];
  for (const r of jl(`${out}/rows.jsonl`)) { const d = byMatch.get(r.match); if (d) rows.push({ ...r, rec: d }); }
  return { matches: [...done.values()], rows };
}
/** The session's events.jsonl of a match (the lease's evidence folder), as lines. */
export function eventLines(d) {
  const f = `${TE}/.va/runs/${d.lease}/${d.inst}/events.jsonl`;
  return fs.existsSync(f) ? fs.readFileSync(f, "utf8").split("\n").filter(Boolean) : [];
}
/** Mentat's log lines of one match as {msg, t}: the [mentat] messages from the mod category. The session holds this match only
 *  (one match per game process), so no cut is needed. */
export function mentatMsgs(d) {
  const o = [];
  for (const l of eventLines(d)) {
    let j; try { j = JSON.parse(l); } catch { continue; }
    if (j.cat === "mod" && typeof j.msg === "string" && j.msg.startsWith("[mentat]")) o.push(j.msg.slice(9));
  }
  return o;
}
/** Per turn and team: what the plan predicted (damage per enemy worm slot), from the decision and prediction lines. */
export function predictions(msgs) {
  const o = new Map(); let cur = null;
  for (const m of msgs) {
    let x;
    if ((x = /^decision: turn (\d+) team (\d+) worm (\d+) level (\d+)/.exec(m))) cur = `${x[1]}:${x[2]}`;
    else if (cur && m.startsWith("prediction: ")) {
      const dm = {}; let any = false;
      for (const y of m.slice(12).matchAll(/w(\d+) (-?\d+)(?: drown ([\d.]+))?( kill)?/g)) { dm[y[1]] = +y[2]; any = true; }
      o.set(cur, { slots: dm, any }); cur = null;
    }
  }
  return o;
}
/** Whose win: the team alive when only one is, else the larger sum of health (from the bench's final snapshot "a:h,..."). */
export function winner(rec, nTeams = 2) {
  const fin = String(rec.final || "").split(",").filter(Boolean).map((x) => x.split(":").map(Number));
  const alive = fin.length ? fin.map((x) => x[0]) : rec.alive || [];
  const live = alive.map((n, i) => [n, i]).filter(([n]) => n > 0);
  if (live.length === 1) return { team: live[0][1], by: "decided" };
  const hp = fin.map((x) => x[1]);
  if (hp.length && hp.slice(0, nTeams).some((v) => v > 0)) { const m = Math.max(...hp.slice(0, nTeams)); const best = hp.slice(0, nTeams).map((v, i) => [v, i]).filter(([v]) => v === m); if (best.length === 1) return { team: best[0][1], by: "health" }; }
  return { team: null, by: "unknown" };
}

// ================================================================ O4: God
function planO4(cat, n, mod, seed0 = 600000) {
  const setups = [];
  for (const opp of ["mentat5", "stock5"]) {
    for (let i = 0; i < n; i++) {
      const cell = { map: MAPS[i % MAPS.length], windSeed: 201 + i, mirror: i % 2 === 1 };
      const sA = seed0 + i * 10, sB = sA + 5;
      setups.push(duel(cat, { id: `O4-${opp}-${String(i).padStart(2, "0")}`, cell, teams: [{ level: 6, seed: sA }, { level: 5, seed: sB }], mods: { mentat: mod },
        ini: opp === "stock5" ? ["CpuTest.StockTeams=2"] : [] }));
      setups.at(-1).opp = opp;
    }
  }
  // the two arms alternate, so a stopped bench leaves them level
  const order = []; for (let i = 0; i < n; i++) for (const opp of ["mentat5", "stock5"]) order.push(setups.find((s) => s.id === `O4-${opp}-${String(i).padStart(2, "0")}`));
  return order;
}
const hp = (x) => (x == null ? null : +x.toFixed(3));
function analyzeO4(out) {
  const { matches, rows } = readRun(out);
  const res = { test: "O4", arms: {} };
  for (const opp of ["mentat5", "stock5"]) {
    const ms = matches.filter((m) => m.setup.includes(`-${opp}-`));
    const ids = new Set(ms.map((m) => m.match));
    const R = rows.filter((r) => ids.has(r.match));
    const god = R.filter((r) => r.team === 0 || r.level === 6), oth = R.filter((r) => !(r.team === 0 || r.level === 6));
    const gm = T.o2Metrics(god), om = T.o2Metrics(oth);
    // predicted-hit turns: the plan's prediction of the God team's turn lists damage on an enemy worm
    let predTurns = 0, predHits = 0;
    const msgsOf = new Map(ms.map((m) => [m.match, predictions(mentatMsgs(m))]));
    for (const r of god) {
      const p = msgsOf.get(r.match)?.get(`${r.simTurn ?? r.turn}:${r.team}`) ?? msgsOf.get(r.match)?.get(`${r.turn}:${r.team}`);
      if (!p || !p.any) continue;
      const mine = new Set((r.snapshot?.worms || []).filter((w) => w.team === r.team).map((w) => String(w.slot)));
      if (!Object.entries(p.slots).some(([s, d]) => !mine.has(s) && d > 0)) continue;
      predTurns++; if ((r.dmgEnemy || 0) > 0) predHits++;
    }
    const wins = ms.map((m) => ({ setup: m.setup, ...winner(m), turns: m.turns }));
    const godWins = wins.filter((w) => w.team === 0).length;
    const meanAll = (rs) => T.mean(rs.filter((r) => r.attack).map((r) => r.dmgEnemy || 0));
    const p1 = T.orderingProportions(om.hit, gm.hit), p2 = T.orderingMeans(om.dmgHit, gm.dmgHit);
    res.arms[opp] = { matches: ms.length, godWins, wins, godTurns: god.length, godAttack: gm.attackTurns, oppAttack: om.attackTurns,
      hitRateAll: hp(T.mean(gm.hit.map(Number))), oppHitRate: hp(T.mean(om.hit.map(Number))),
      predictedHitTurns: predTurns, predictedHitRate: predTurns ? hp(predHits / predTurns) : null,
      dmgPerAttackTurn: hp(meanAll(god)), oppDmgPerAttackTurn: hp(meanAll(oth)), dmgRatio: hp(meanAll(god) / meanAll(oth)),
      dmgPerHit: hp(T.mean(gm.dmgHit)), oppDmgPerHit: hp(T.mean(om.dmgHit)),
      p1: { z: hp(p1.z), p: p1.p }, p2: { z: hp(p2.z), p: p2.p },
      selfDamageTurns: god.filter((r) => (r.dmgSelf || 0) > 0).length, selfDamageShare: hp(god.filter((r) => (r.dmgSelf || 0) > 0).length / Math.max(1, god.length)),
      thinkMedian: hp(T.median(gm.think)), thinkN: gm.think.length, thinkMax: hp(Math.max(...gm.think)) };
  }
  const A = res.arms;
  const all = ["mentat5", "stock5"].map((o) => A[o]).filter(Boolean);
  res.criteria = {
    wins9of10: Object.fromEntries(Object.entries(A).map(([k, v]) => [k, `${v.godWins}/${v.matches}`])),
    hitRatePredicted: all.map((v) => v.predictedHitRate), hitRateAll: all.map((v) => v.hitRateAll),
    dmgRatio: all.map((v) => v.dmgRatio), pValues: all.map((v) => [v.p1.p, v.p2.p]), selfDamage: all.map((v) => v.selfDamageShare), thinkMedian: all.map((v) => v.thinkMedian),
  };
  return res;
}


// ================================================================ O8: personality
export const PERSONAS = ["sardaukar", "tactician", "fremen", "reaver", "bene-gesserit", "swordmaster", "smuggler", "navigator"];
/**
 * 9 players (neutral and the 8 personas) at CPU3, 8 worms a side, every player in 6 matches (the 27 pairs i vs i+d, d = 1..3 mod 9), the
 * maps dealt so that each player meets as many different maps as the graph allows. Every player's turns in 6 matches of up to 60 turns
 * come to 150 or more. Seeds: windSeed 401 + match, team seeds 700000 + 10 match (+5).
 */
export function planO8(cat, mod, seed0 = 700000, round = 1) {
  const who = ["neutral", ...PERSONAS], pairs = [];
  for (let d = 1; d <= 3; d++) for (let i = 0; i < 9; i++) pairs.push([i, (i + d) % 9]);
  // map dealing: hill climb on the number of repeated maps per player
  let r = T.rng(8), best = null, bestCost = 1e9;
  const cost = (m) => { let c = 0; for (let p = 0; p < 9; p++) { const seen = new Set(); pairs.forEach(([x, y], k) => { if (x === p || y === p) { if (seen.has(m[k])) c++; seen.add(m[k]); } }); } return c; };
  let m = pairs.map((_, k) => k % MAPS.length);
  for (let it = 0; it < 20000; it++) { const k = r.int(m.length), v = r.int(MAPS.length), old = m[k]; const c0 = cost(m); m[k] = v; const c1 = cost(m); if (c1 <= c0) { if (c1 < bestCost) { bestCost = c1; best = [...m]; } } else m[k] = old; }
  m = best || m;
  return pairs.map(([x, y], k) => {
    const cell = { map: MAPS[m[k]], windSeed: 401 + k + 100 * (round - 1), mirror: k % 2 === 1 };
    const s = duel(cat, { id: `O8${round > 1 ? "r" + round : ""}-${String(k).padStart(2, "0")}-${who[x]}-${who[y]}`, cell, teams: [{ level: 3, persona: who[x], seed: seed0 + k * 10, worms: 8 }, { level: 3, persona: who[y], seed: seed0 + k * 10 + 5, worms: 8 }], mods: { mentat: mod } });
    s.personas = [who[x], who[y]]; s.mapCost = bestCost;
    return s;
  });
}
function analyzeO8(outs) {
  const parts = String(outs).split(",").map((o) => ({ run: readRun(o), cat: JSON.parse(fs.readFileSync(`${o}/bench-catalogue.json`, "utf8")) }));
  const matches = parts.flatMap((p) => p.run.matches), rows = parts.flatMap((p) => p.run.rows);
  const bySetup = new Map(parts.flatMap((p) => p.cat.setups).map((s) => [s.id, s]));
  const matchInfo = new Map(matches.map((m) => [m.match, bySetup.get(m.setup)]));
  const by = {};
  for (const r of rows) {
    const s = matchInfo.get(r.match); if (!s) continue;
    // the persona of the team: its position in the roster (team 0 is the first listed, whatever the mirror does)
    const per = s.personas[r.team] ?? null; if (!per) continue;
    (by[per] ??= []).push(r);
  }
  const res = { test: "O8", matches: matches.length, personas: {}, pairs: {} };
  const mix = {};
  for (const [p, R] of Object.entries(by)) {
    const mt = T.o2Metrics(R), att = R.filter((r) => r.attack || r.utility);
    mix[p] = T.counts(mt.items);
    res.personas[p] = { turns: R.length, attackTurns: mt.attackTurns, matches: new Set(R.map((r) => r.match)).size, hitRate: hp(T.mean(mt.hit.map(Number))), thinkMedian: hp(T.median(mt.think)),
      meleeShare: hp(att.filter((r) => r.family === "melee").length / Math.max(1, att.length)), crates: R.reduce((n, r) => n + (r.cratesPicked || 0), 0), cratesPerTurn: hp(R.reduce((n, r) => n + (r.cratesPicked || 0), 0) / Math.max(1, R.length)),
      items: mix[p] };
  }
  const ps = PERSONAS.filter((p) => by[p]);
  let sig = 0, tot = 0;
  for (let i = 0; i < ps.length; i++) for (let j = i + 1; j < ps.length; j++) {
    const keys = [...new Set([...Object.keys(mix[ps[i]]), ...Object.keys(mix[ps[j]])])];
    // merge items under 5 expected in both into "other" so the chi-square is valid
    const tab = [keys.map((k) => mix[ps[i]][k] || 0), keys.map((k) => mix[ps[j]][k] || 0)];
    const c = T.chiSquare(tab); tot++; if (c.p < 0.01) sig++;
    res.pairs[`${ps[i]}|${ps[j]}`] = { x2: hp(c.x2), df: c.df, p: c.p };
  }
  const ne = res.personas.neutral;
  res.criteria = { pairsDifferP01: `${sig}/${tot}`, share: tot ? hp(sig / tot) : null,
    meleeVsTactician: Object.fromEntries(["sardaukar", "swordmaster"].map((p) => [p, [res.personas[p]?.meleeShare, res.personas.tactician?.meleeShare]])),
    cratesSmugglerNavigator: [res.personas.smuggler?.cratesPerTurn, res.personas.navigator?.cratesPerTurn],
    hitRateWithin15pp: ne ? Object.fromEntries(PERSONAS.filter((p) => res.personas[p]).map((p) => [p, hp(res.personas[p].hitRate - ne.hitRate)])) : null,
    thinkWithin20pct: ne ? Object.fromEntries(PERSONAS.filter((p) => res.personas[p]).map((p) => [p, hp(res.personas[p].thinkMedian / ne.thinkMedian)])) : null };
  return res;
}


// ================================================================ one game process, many matches (short tests)
const cfgP = import(`file:///${M.PT_HOME}/lib/config.mjs`), gameP = import(`file:///${M.PT_HOME}/lib/game.mjs`), leaseP = import(`file:///${M.PT_HOME}/lib/lease.mjs`);
/**
 * One solo lease and one game process on which several matches are played one after another (deploy, launch and boot are
 * 3 to 8 minutes, so short tests share them). The lease is taken with --wait >= 3600 s; the guards are pt's. A match is
 * started from the rules document through `level.test`, left through the pause menu.
 */
export const GAME_CANDS = ["W", "A", "B", "C", "D"];
export class Game {
  constructor(o) {
    this.o = { tag: "t", cands: GAME_CANDS, build: `${WT}/dist-va-gtoff`, mods: {}, ini: [], minutes: 44, guards: "on,matchStarted,allowKills,allowWater,allowEnd,freezeSec=90", out: SCR, probeMod: `${DESK}/melange-private-mentat-harness/testmods/va-probe`, ...o };
    this.lease = null; this.inst = null; this.sd = null; this.log = [];
  }
  say(...m) { const l = `[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}`; console.log(l); try { fs.appendFileSync(`${this.o.out}/${this.o.tag}.log`, l + "\n"); } catch { /* none */ } }
  async open() {
    const cfg = (await cfgP).default, G = await gameP;
    fs.mkdirSync(this.o.out, { recursive: true });
    const cands = this.o.cands.flatMap((c) => c.split("|"));
    const l = await M.leaseAnyOf({ candidates: cands, agent: "gt-offline-bench", purpose: `gt-offline-bench ${this.o.tag}`, guards: this.o.guards, maxMinutes: this.o.minutes, waitSec: 3600 });
    if (!l.ok) throw new Error("lease timeout (retry later)");
    this.lease = l.lease; this.inst = l.insts[0]; this.cfg = cfg; this.G = G;
    this.say("lease", this.lease, this.inst, "games on box", (await import(`file:///${M.PT_HOME}/lib/sys.mjs`)).default.listGames().length);
    const mods = { "va-probe": this.o.probeMod, ...this.o.mods };
    const ini = [...(this.o.record ? M.recordingIni() : M.noRecordingIni()), "Testing.Enabled=1", "CpuTest.RosterOnly=1", "CpuTest.StockRoster=0", "CpuTest.HoldEnd=1", "Teams.W32Trace=0", ...this.o.ini];
    const d = await pt(["deploy", "--lease", this.lease, "--build", this.o.build, "--worktree", WT, "--profile", "solo", "--mods", Object.entries(mods).map(([k, v]) => `${k}=${v}`).join(","),
      "--only", Object.keys(mods).join(","), "--exempt", "va-probe,va-aiwatch", ...ini.flatMap((x) => ["--ini", x])], { timeoutSec: 400 });
    if (!d.ok) throw new Error(`deploy: ${d.error}`);
    this.say("deployed", JSON.stringify(d.build || {}));
    const la = await pt(["launch", "--lease", this.lease, "--inst", this.inst, "--ready-sec", "420"], { timeoutSec: 460 });
    if (!la.ok) throw new Error(`launch: ${la.error}`);
    this.sd = la.sessionDir;
    const bo = await pt(["flow", "boot", "--lease", this.lease, "--inst", this.inst], { timeoutSec: 300 });
    if (!bo.ok) throw new Error(`boot: ${bo.failed?.why || bo.error}`);
    this.say("booted", this.sd);
    return this;
  }
  alive() { return fs.existsSync(`${TE}/.va/leases/lease-${this.lease}.json`); }
  verb(v) { return pt(["verb", "--lease", this.lease, "--inst", this.inst, v], { timeoutSec: 90, quiet: true }); }
  rpc(m, params, t = 90) { return pt(["rpc", "--lease", this.lease, "--inst", this.inst, m, JSON.stringify(params ?? {})], { timeoutSec: t, quiet: true }); }
  lua(code, mod = "mentat") { return luaCall(this.lease, this.inst, code, { mod }); }
  keys(seq) { return ptKeys(this.lease, this.inst, seq); }
  state() { return probe(this.lease, this.inst); }
  events() { try { return fs.readFileSync(`${this.sd}/events.jsonl`, "utf8"); } catch { return ""; } }
  /** Mentat's messages after byte offset `at` of the events file. */
  msgs(at = 0) {
    const o = [];
    for (const l of this.events().slice(at).split("\n")) { if (!l.includes("[mentat]")) continue; try { const j = JSON.parse(l); if (j.cat === "mod" && String(j.msg).startsWith("[mentat]")) o.push(j.msg.slice(9)); } catch { /* none */ } }
    return o;
  }
  /** Start a match from a rules document on a game level; returns the events offset it started at. */
  async match(doc, { map = "Multi.DesertOasis", source = "gt-offline-bench" } = {}) {
    const at = this.events().length;
    let r;
    for (let k = 0; k < 10; k++) { r = await this.rpc("rules.set", { doc, source }, 60); if (r.ok && r.result?.ok !== false) break; await sleep(2000); }
    if (!r.ok || r.result?.ok === false) throw new Error(`rules.set: ${r.error || JSON.stringify(r.result).slice(0, 300)}`);
    await this.verb("rules.local on");
    for (let k = 0; k < 4; k++) {
      r = await this.rpc("level.test", { base: map, tod: "DAY", teams: [{ human: true }, { human: true }], spawns: "engine" }, 60);
      if (r.ok) break; await sleep(4000);
    }
    if (!r.ok) throw new Error(`level.test: ${r.error}`);
    for (let i = 0; i < 80; i++) { await sleep(2000); if ((await this.state())?.scene === "match") return at; }
    throw new Error("no match scene in 160 s");
  }
  /** Kill this game and start it again (same lease, same files): what a mod keeps on disk must survive. */
  /** A new game process: the lease is released (which kills the game; a solo lease cannot be killed and kept) and a new one is taken on the same
   *  inst, deployed with the same mods (the mods' storage files are not part of the deploy) and booted. */
  async restart() {
    const inst = this.inst, st = `${TE}/${inst}/Melange/mods`;
    this.storageBefore = Object.fromEntries((fs.existsSync(st) ? fs.readdirSync(st) : []).filter((d) => fs.existsSync(`${st}/${d}/storage.json`)).map((d) => [d, fs.readFileSync(`${st}/${d}/storage.json`, "utf8")]));
    await this.close(); await sleep(3000);
    this.o.cands = [inst];
    await this.open();
    this.say("restarted", this.sd);
  }
  /** The Quick Game route (a recording that is to be replayed must come from it: the replay player starts the same Quick Game). */
  async quickMatch(doc, { source = "gt-offline-bench" } = {}) {
    const at = this.events().length;
    let r;
    for (let k = 0; k < 10; k++) { r = await this.rpc("rules.set", { doc, source }, 60); if (r.ok && r.result?.ok !== false) break; await sleep(2000); }
    if (!r.ok || r.result?.ok === false) throw new Error(`rules.set: ${r.error || JSON.stringify(r.result).slice(0, 300)}`);
    await this.verb("rules.local on");
    for (let k = 0; k < 3; k++) {
      await this.keys(QUICK2);
      const t = Date.now();
      while (Date.now() - t < 90000) { if ((await this.state())?.scene === "match") { await sleep(3000); return at; } await sleep(2000); }
      await this.keys("key ESCAPE;wait 1500;key ESCAPE;wait 1500");
    }
    throw new Error("no match (quick game route)");
  }
  /** Leave the match by the pause menu (the lease keeps running); true when the menu is reached. */
  async quit() {
    await this.keys("key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000");
    for (let i = 0; i < 25; i++) { if ((await this.state())?.scene === "menu") { await sleep(4000); return true; } await sleep(1000); }
    this.say("QUIT FAILED"); await pt(["grab", "--lease", this.lease, "--inst", this.inst, "--label", `gt-offline-bench-${this.o.tag}-quitfail`], { timeoutSec: 60, quiet: true });
    return false;
  }
  async grab(label, via) { return pt(["grab", "--lease", this.lease, "--inst", this.inst, "--label", `gt-offline-bench-${label}`, ...(via ? ["--via", via] : [])], { timeoutSec: 90, quiet: true }); }
  /** pt desync is for pairs; here: collect the evidence and release. */
  async close(scenario = "gt-offline-bench") {
    if (!this.lease) return;
    try { await pt(["collect", "--lease", this.lease, "--scenario", `${scenario}-${this.o.tag}`, "--worktree", WT], { timeoutSec: 200, quiet: true }); } catch { /* best effort */ }
    try { fs.copyFileSync(`${TE}/${this.inst}/Melange/Melange.log`, `${this.o.out}/${this.o.tag}.Melange.log`); } catch { /* none */ }
    const r = await M.release(this.lease); this.say("released", this.lease, JSON.stringify({ endReason: r.endReason, saveChanged: r.restored?.save?.changed }));
    this.lease = null; return r;
  }
}

// ================================================================ the short tests (one game process each)
const mlogOf = (g) => { try { return fs.readFileSync(`${TE}/${g.inst}/Melange/Melange.log`, "utf8"); } catch { return ""; } };
const grepLog = (g, re, from = 0) => mlogOf(g).slice(from).split("\n").filter((l) => re.test(l));
/** Game events per turn from an events.jsonl text: {turn: {name: n}} for the names that say a turn was played. */
export function turnEventCounts(text, names = ["Weapon.Selected", "Weapon.Fired", "Worm.Damaged", "Worm.Jump"]) {
  const out = {}; let cur = null;
  for (const l of text.split("\n")) {
    if (!l) continue; let j; try { j = JSON.parse(l); } catch { continue; }
    if (j.cat === "game" && j.msg === "turn_start") cur = j.data.turn;
    else if (j.cat === "event" && cur !== null && names.includes(j.data?.name)) { const o = (out[cur] ??= {}); o[j.data.name] = (o[j.data.name] || 0) + 1; }
  }
  return out;
}
const qdoc = (cat, teams, extra = {}) => ({ format: "melange-rules-1", mode: "vanilla/FETXT.Scheme.QuickGame", scheme: { TurnTime: 45000, RoundTime: 3600000, WormHealth: 1000, AssistedShotLevel: "AssistedShot.Pro" },
  teams: { ai: teams.map((t, i) => ({ name: t.name || NAMES[i], level: t.level, persona: t.persona || "neutral", seed: t.seed, worms: t.worms || 4 })) }, ...extra });
const countAlive = async (g) => { const r = await g.lua('local c={} for _,w in ipairs(wum.game.worms() or {}) do if w.alive then c[w.team]=(c[w.team] or 0)+1 end end local s="" for k=0,7 do s=s..(c[k] or 0).."," end return s'); return String(r).split(",").filter(Boolean).map(Number); };

/** O12: forceSilent for one turn of team 0 at `level`; the next own turn is the stock AI's; PilotAlive returns control. */
async function o12(level, out, mod, seed = 812000) {
  const g = new Game({ tag: `o12-L${level}`, out, mods: { mentat: mod }, ini: ["CpuTest.Seed=512"], record: false });
  const res = { test: "O12", level, seed, checks: {} };
  try {
    await g.open();
    const ml0 = mlogOf(g).length;
    res.switches = await g.lua('return tostring(MENTAT_TEST.exec{silent = 1})');
    const at = await g.quickMatch(qdoc(null, [{ level, seed }, { level: 3, seed: seed + 5 }]));
    g.say("match started, silent switch", res.switches);
    const t0 = Date.now();
    let step = "";
    for (;;) {
      await sleep(4000);
      if (!g.alive()) { res.ended = "lease ended"; break; }
      const m = g.msgs(at), cp = grepLog(g, /\[cpu\]/, ml0);
      const silent = m.find((x) => /^silent \(test\): turn \d+ team 0/.test(x)), alive = m.find((x) => /^alive: team 0 turn \d+: ok/.test(x));
      const fb = cp.find((x) => /fallback on: team 0/.test(x)), fbOff = cp.find((x) => /fallback off: team 0/.test(x));
      const turnAfter = alive ? m.filter((x) => /^inputs: turn \d+ team 0 /.test(x)).find((x) => +/turn (\d+)/.exec(x)[1] > +/turn (\d+)/.exec(alive)[1]) : null;
      const now = [silent ? "S" : "", fb ? "F" : "", alive ? "A" : "", fbOff ? "O" : "", turnAfter ? "T" : ""].join("");
      if (now !== step) { step = now; g.say("progress", now); }
      if (turnAfter && fbOff) break;
      if (Date.now() - t0 > 22 * 60000) { res.ended = "time-cap"; break; }
      if (res.alive = await countAlive(g).catch(() => null)) { if (res.alive.filter((n) => n > 0).length < 2) { res.ended = "decided"; break; } }
    }
    const m = g.msgs(at), cp = grepLog(g, /\[cpu\]|\[teams\] ai|AIParams/, ml0);
    res.mentatLines = m.filter((x) => /^(silent|alive|inputs: turn \d+ team 0|decision: turn \d+ team 0)/.test(x)).map((x) => x.slice(0, 160)).slice(0, 40);
    res.cpuLines = cp.map((x) => x.replace(/^\S+ /, "").slice(0, 200)).slice(0, 80);
    res.turnEvents = turnEventCounts(g.events().slice(at));
    await g.grab(`o12-L${level}-fallback`);
    // the match is left; AIParams must be put back
    const q = await g.quit(); res.quit = q; await sleep(3000);
    const after = grepLog(g, /AIParams (kept|put back)/, ml0);
    res.aiParams = after.map((x) => x.replace(/^\S+ /, "").slice(0, 200));
    const kept = /digest (\w+)/.exec(after.find((x) => /kept/.test(x)) || "")?.[1], back = /digest (\w+)/.exec(after.find((x) => /put back/.test(x)) || "")?.[1];
    res.checks = { silentTurnSeen: !!m.find((x) => /^silent \(test\)/.test(x)), fallbackOn: !!cp.find((x) => /fallback on: team 0/.test(x)),
      fallbackPlaysAs: (cp.find((x) => /fallback on: team 0/.test(x)) || "").match(/plays as (CPU\d)/)?.[1] ?? null,
      aliveOk: !!m.find((x) => /^alive: team 0 turn \d+: ok/.test(x)), fallbackOff: !!cp.find((x) => /fallback off: team 0/.test(x)),
      mentatPlaysAgain: res.mentatLines.some((x) => /^inputs: turn \d+ team 0/.test(x)), paramsKeptDigest: kept, paramsBackDigest: back, paramsRestored: !!kept && kept === back };
  } catch (e) { res.error = String(e.message || e); g.say("ERROR", res.error); }
  finally { await g.close(); }
  fs.writeFileSync(`${out}/o12-L${level}.json`, JSON.stringify(res, null, 1));
  return res;
}

/** O10: record a Mentat match (one fallback turn in it) from the Quick Game route, leave it, replay it; 0 divergences. */
async function o10(out, mod, seed = 810000, { shadow = false } = {}) {
  const g = new Game({ tag: `o10${shadow ? "s" : ""}`, out, mods: { mentat: mod }, ini: ["CpuTest.Seed=510"], record: true });
  const res = { test: "O10", seed, shadow };
  try {
    await g.open();
    const ml0 = mlogOf(g).length;
    await g.lua('return tostring(MENTAT_TEST.exec{silent = 1})');
    const at = await g.quickMatch(qdoc(null, [{ level: 3, seed }, { level: 3, seed: seed + 5 }]));
    const t0 = Date.now(); let last = 0, fb = false;
    for (;;) {
      await sleep(5000);
      const cp = grepLog(g, /\[cpu\] turn \d+ team \d+ starts/, ml0), n = cp.length ? +/turn (\d+)/.exec(cp.at(-1))[1] : 0;
      fb = fb || grepLog(g, /fallback off: team/, ml0).length > 0;
      if (n !== last) { last = n; g.say("turn", n, "fallback done", fb); }
      const al = await countAlive(g).catch(() => null);
      if ((n >= 14 && fb) || (al && al.filter((x) => x > 0).length < 2) || Date.now() - t0 > 25 * 60000 || !g.alive()) break;
    }
    res.turns = last; res.fallbackInRecording = fb;
    res.cpuLines = grepLog(g, /\[cpu\] (fallback|alive)/, ml0).map((x) => x.replace(/^\S+ /, "").slice(0, 180));
    const wsr = (grepLog(g, /recorder: session \d+ -> /, ml0).pop() || "").replace(/^.* -> /, "").replace(/\.wsr.*$/, ".wsr").trim();
    res.wsr = wsr;
    await g.quit(); await sleep(2000);
    if (wsr && fs.existsSync(wsr)) { fs.copyFileSync(wsr, `${out}/o10-rec.wsr`); res.recSize = fs.statSync(wsr).size; }
    else throw new Error(`no recording file (${wsr})`);
    // the replay: local rules off, arm, the same Quick Game
    const a2 = mlogOf(g).length;
    await g.lua(`return tostring(MENTAT_TEST.exec${shadow ? "{shadow = true, level = 3}" : "{}"})`);
    await g.verb("rules.local off");
    const arm = await g.verb(`wormsign.replay arm ${wsr}`); res.arm = JSON.stringify(arm).slice(0, 200);
    await sleep(1500);
    await g.keys(QUICK2);
    let fin = "";
    const t1 = Date.now();
    while (!fin && g.alive() && Date.now() - t1 < 20 * 60000) { await sleep(3000); fin = grepLog(g, /replay finished|replay failed|arm refused|DIVERGE|diverged at/i, a2)[0] || ""; }
    res.replayVerdict = fin.slice(0, 300);
    res.replayLines = grepLog(g, /\[wormsign\].*replay|DIVERG|refus/i, a2).map((x) => x.replace(/^\S+ /, "").slice(0, 260)).slice(0, 40);
    res.pilotPostsInReplay = grepLog(g, /\[pilot\].*(post|applied)/, a2).length;
    const cmp = /compared (\d+).*matched (\d+)/i.exec(fin) || res.replayLines.map((l) => /compared (\d+)[^\d]+matched (\d+)/i.exec(l)).find(Boolean);
    if (cmp) { res.compared = +cmp[1]; res.matched = +cmp[2]; res.divergences = res.compared - res.matched; }
    await g.grab(`o10${shadow ? "s" : ""}-replay`);
  } catch (e) { res.error = String(e.message || e); g.say("ERROR", res.error); }
  finally { await g.close(); }
  fs.writeFileSync(`${out}/o10${shadow ? "s" : ""}.json`, JSON.stringify(res, null, 1));
  return res;
}

/**
 * O13: two idle human teams (the quick game's) and a Mentat ally on one side against a Mentat team; the one guarded offline
 * results-screen run (SaveSandbox by the profile, [DocShot] Enabled=1, shots with --via docshot).
 */
async function o13(out, mod, seed = 813000) {
  const g = new Game({ tag: "o13", out, mods: { mentat: mod }, ini: ["CpuTest.RosterOnly=0", "CpuTest.HoldEnd=0", "CpuTest.Seed=513", "DocShot.Enabled=1"], record: false, minutes: 50 });
  const res = { test: "O13", seed };
  try {
    await g.open();
    const ml0 = mlogOf(g).length;
    const doc = { format: "melange-rules-1", mode: "vanilla/FETXT.Scheme.QuickGame", scheme: { TurnTime: 45000, RoundTime: 3600000, WormHealth: 100, AssistedShotLevel: "AssistedShot.Pro" },
      teams: { worms: [1, 1], sides: [[1, 2]], ai: [{ name: "House Varkesh", level: 5, persona: "neutral", seed, worms: 4, side: 1 }, { name: "House Morvane", level: 3, persona: "neutral", seed: seed + 5, worms: 2, side: 2 }] } };
    const at = await g.match(doc, { map: "Multi.DesertOasis" });
    await sleep(3000);
    res.teamsLines = grepLog(g, /\[teams\] ai: team \d/, ml0).map((x) => x.replace(/^\S+ /, "").slice(0, 200));
    const t0 = Date.now(); let decidedAt = 0, endHuman = 0;
    for (;;) {
      await sleep(2500);
      if (!g.alive()) { res.ended = "lease ended (a guard or the watchdog)"; break; }
      const st = await g.state();
      if (st?.scene === "match" && st.localTurn && !st.ai && st.phase === "play") { await pt(["turn", "end", "--lease", g.lease, "--inst", g.inst, "--via", "match"], { timeoutSec: 60, quiet: true }); endHuman++; }
      const al = await countAlive(g).catch(() => null);
      if (al) { res.alive = al; if (!decidedAt && al[3] === 0 && (al[0] + al[1] + al[2]) > 0) { decidedAt = Date.now(); g.say("enemy team dead; ally side alive", JSON.stringify(al)); } if (!decidedAt && al[0] + al[1] + al[2] === 0) { res.ended = "ally side dead"; break; } }
      if (decidedAt && Date.now() - decidedAt > 8000) break;
      if (st && st.scene !== "match" && decidedAt) break;
      if (Date.now() - t0 > 40 * 60000) { res.ended = "time-cap"; break; }
    }
    res.humanTurnsEnded = endHuman; res.aliveAtEnd = res.alive;
    // the results page: shots a few seconds apart, by DocShot (the Screen stage is only in those)
    for (let k = 0; k < 4 && g.alive(); k++) { await sleep(4000); const r = await g.grab(`o13-results-${k}`, "docshot"); res[`shot${k}`] = r.file || r.path || JSON.stringify(r).slice(0, 200); }
    res.state = await g.state().catch(() => null);
    res.logLines = grepLog(g, /match over|WaitingUnload|results|\[nostats\]|stats/i, ml0).map((x) => x.replace(/^\S+ /, "").slice(0, 200)).slice(0, 30);
  } catch (e) { res.error = String(e.message || e); g.say("ERROR", res.error); }
  finally { const r = await g.close(); res.release = r ? { endReason: r.endReason, saveChanged: r.restored?.save?.changed } : null; }
  fs.writeFileSync(`${out}/o13.json`, JSON.stringify(res, null, 1));
  return res;
}

/** O7: adaptation to va-novel's clones (an unhinted grenade clone with radii x2; a hinted bazooka clone), without Kindjal. */
async function o7(cat, out, mod, level = 4, seed = 807000) {
  const novel = `${DESK}/melange-private-mentat-harness/testmods/va-novel`;
  const g = new Game({ tag: `o7-L${level}`, out, mods: { mentat: mod, "va-novel": novel }, ini: ["CpuTest.Seed=507"], minutes: 85 });
  const res = { test: "O7", level, seed, matches: [], knowledge: null, samples: [] };
  const NG = "kWeaponNovelGrenade", NL = "kWeaponNovelLance";
  // pt's lua value: a string, or already parsed JSON; with the mod's log lines in front
  const J = async (code) => {
    let v; try { v = await g.lua(code); } catch (e) { return { error: String(e.message || e).slice(0, 200) }; }
    if (v && typeof v === "object") return v;
    const t = String(v ?? ""), i = t.search(/[\[{]/);
    try { return JSON.parse(i >= 0 ? t.slice(i) : t); } catch { return { raw: t.slice(0, 300) }; }
  };
  try {
    await g.open();
    await g.lua("return tostring(MENTAT_TEST.learning{reset = true})");
    let uses = 0, lance = 0, own = 0, firstUse = null;
    const t0 = Date.now();
    for (let mi = 0; mi < 8 && uses < 7 && g.alive() && Date.now() - t0 < 45 * 60000; mi++) {
      const map = MAPS[mi % MAPS.length];
      const setup = duel(cat, { id: `o7-${mi}`, cell: { map, windSeed: 507 + mi, mirror: mi % 2 === 1 }, teams: [{ level, seed: seed + mi * 10, worms: 6 }, { level, seed: seed + mi * 10 + 5, worms: 6 }] });
      let at;
      try { at = await g.match(setup.rules, { map }); } catch (e) { g.say("match failed", String(e.message)); if (!(await g.quit())) break; continue; }
      if (mi === 0) await g.lua("return tostring(MENTAT_TEST.learning{})");
      const mrec = { map, uses: 0, lance: 0, ownTurns: [0, 0], lines: [] };
      const tm = Date.now();
      for (;;) {
        await sleep(2500);
        if (!g.alive()) break;
        if (!res.knowledge) {
          const list = await J("return wum.json.encode(MENTAT_TEST.knowledge())");
          if (Array.isArray(list)) res.knowledge = list.filter((x) => x.name === NG || x.name === NL).map((x) => ({ name: x.name, layer: x.layer, confidence: x.confidence, hintMod: x.hintMod, family: x.family, multiplier: x.multiplier, clone: x.clone, base: x.base, cell: x.cell }));
          else res.knowledgeRaw = JSON.stringify(list).slice(0, 300);
        }
        const m = g.msgs(at);
        mrec.ownTurns = [0, 1].map((t) => m.filter((x) => new RegExp(`^inputs: turn \\d+ team ${t} `).test(x)).length);
        const u = m.filter((x) => /^inputs: turn \d+ team \d/.test(x) && new RegExp(`select ${NG}`).test(x));
        mrec.uses = u.length; mrec.lance = m.filter((x) => /^inputs: turn \d+ team \d/.test(x) && new RegExp(`select ${NL}`).test(x)).length; mrec.lines = u.slice(0, 6).map((x) => x.slice(0, 200));
        if (u.length && firstUse === null) { firstUse = { match: mi, turn: +/turn (\d+)/.exec(u[0])[1], ownTurnsBefore: mrec.ownTurns[+/team (\d)/.exec(u[0])[1]] + own }; g.say("first use", JSON.stringify(firstUse)); }
        const al = await countAlive(g).catch(() => null);
        if ((al && al.filter((x) => x > 0).length < 2) || Date.now() - tm > 14 * 60000) break;
      }
      // the store while the match is still up
      const L = await J("return wum.json.encode(MENTAT_TEST.learned())");
      if (L && L.stats) { res.samples.push({ afterMatch: mi, stats: L.stats[NG] ?? null, store: Object.fromEntries(Object.entries(L.store || {}).filter(([k]) => k.startsWith("kWeaponNovel"))) }); res.store = Object.fromEntries(Object.entries(L.store || {}).filter(([k]) => k.startsWith("kWeaponNovel"))); }
      else res.samples.push({ afterMatch: mi, raw: JSON.stringify(L).slice(0, 200) });
      uses += mrec.uses; lance += mrec.lance; own += Math.max(...mrec.ownTurns);
      res.matches.push(mrec); g.say("match", mi, "uses", mrec.uses, "lance", mrec.lance, "total", uses);
      if (uses >= 7) break;
      if (!(await g.quit())) break;
    }
    res.uses = uses; res.lanceUses = lance; res.firstUse = firstUse;
    res.learnedBefore = res.store ?? null;
    const mu = await J(`local o={} for _,k in ipairs(MENTAT_TEST.knowledge() or {}) do if k.name=="${NG}" or k.name=="${NL}" then o[#o+1]={name=k.name,multiplier=k.multiplier} end end return wum.json.encode(o)`);
    res.mult = mu;
    await g.quit();
    await g.restart();
    const L3 = await J("return wum.json.encode(MENTAT_TEST.learned())");
    res.storageFileBefore = g.storageBefore?.mentat ?? null;
    res.learnedAfterRestart = L3?.store ? Object.fromEntries(Object.entries(L3.store).filter(([k]) => k.startsWith("kWeaponNovel"))) : L3;
    const kk = (o) => JSON.stringify(Object.entries(o || {}).filter(([k]) => k.startsWith(NG)).map(([, v]) => v));
    res.persisted = !!res.learnedBefore && kk(res.learnedBefore) !== "[]" && kk(res.learnedBefore) === kk(res.learnedAfterRestart);
  } catch (e) { res.error = String(e.message || e); g.say("ERROR", res.error); }
  finally { await g.close(); }
  fs.writeFileSync(`${out}/o7-L${level}.json`, JSON.stringify(res, null, 1));
  return res;
}

/** O8, first turns: the same persona and start position with two team seeds; does the first turn's choice differ? */
async function o8first(cat, out, mod, { windSeed = 508, seeds = [1, 2], maps = MAPS, personas = PERSONAS, from = 0, to = 1e9 } = {}) {
  const g = new Game({ tag: `o8first-w${windSeed}`, out, mods: { mentat: mod }, ini: [`CpuTest.Seed=${windSeed}`], minutes: 58 });
  const rows = [];
  const file = `${out}/o8first-w${windSeed}.jsonl`;
  const done = new Set(fs.existsSync(file) ? fs.readFileSync(file, "utf8").split("\n").filter(Boolean).map((l) => JSON.parse(l)).map((r) => `${r.map}|${r.persona}|${r.seed}`) : []);
  try {
    await g.open();
    let n = 0;
    outer: for (const map of maps) for (const persona of personas) for (const sd of seeds) {
      if (n++ < from || n > to || done.has(`${map}|${persona}|${sd}`)) continue;
      if (!g.alive()) break outer;
      const teamSeed = 900000 + sd * 1000 + PERSONAS.indexOf(persona) * 10;
      const setup = duel(cat, { id: "o8f", cell: { map, windSeed, mirror: false }, teams: [{ level: 3, persona: "neutral", seed: teamSeed + 5 }, { level: 3, persona, seed: teamSeed }], maxTurns: 1 });
      let at;
      try { at = await g.match(setup.rules, { map }); } catch (e) { g.say("match failed", String(e.message)); if (!(await g.quit())) break outer; continue; }
      const pos = await g.lua('local s="" for _,w in ipairs(wum.game.worms() or {}) do s=s..string.format("%d:%.1f,%.1f;", w.slot, w.pos.x, w.pos.z) end return s').catch(() => "");
      let first = null; const t0 = Date.now();
      while (Date.now() - t0 < 240000 && g.alive()) {
        await sleep(1500);
        const m = g.msgs(at), d = m.find((x) => /^decision: turn \d+ team 1 /.test(x));
        if (d) { first = d; break; }
      }
      const m = g.msgs(at);
      const dec = first ? /: (\w+) (k\w+|-) (\S+) from (\S+)/.exec(first.replace(/^decision: [^:]*:\s*/, ": ")) : null;
      const sel = m.find((x) => /^inputs: turn \d+ team 1 .*select (k\w+)/.test(x));
      const row = { map, persona, seed: sd, teamSeed, windSeed, pos: pos.length, posHash: [...pos].reduce((h, c) => (h * 31 + c.charCodeAt(0)) | 0, 7), decision: first ? first.slice(0, 220) : null, kind: dec?.[1] ?? null, item: dec?.[2] ?? null, target: dec?.[3] ?? null, stance: dec?.[4] ?? null, selected: sel ? /select (k\w+)/.exec(sel)[1] : null };
      fs.appendFileSync(file, JSON.stringify(row) + "\n"); rows.push(row);
      g.say("first turn", map, persona, sd, row.item, row.target, row.stance);
      if (!(await g.quit())) break outer;
    }
  } catch (e) { g.say("ERROR", String(e.message || e)); }
  finally { await g.close(); }
  return rows;
}
function analyzeO8first(out) {
  const rows = fs.readdirSync(out).filter((f) => /^o8first-.*\.jsonl$/.test(f)).flatMap((f) => jl(`${out}/${f}`));
  const by = new Map();
  for (const r of rows) { const k = `${r.windSeed}|${r.map}|${r.persona}`; (by.get(k) ?? by.set(k, []).get(k)).push(r); }
  const pairs = [...by.values()].filter((v) => v.length >= 2 && v.every((x) => x.item));
  const same = pairs.filter((v) => new Set(v.map((x) => x.posHash)).size === 1);
  const diffItem = same.filter((v) => new Set(v.map((x) => x.item)).size > 1);
  const diffPlan = same.filter((v) => new Set(v.map((x) => `${x.item}|${x.target}|${x.stance}`)).size > 1);
  return { test: "O8-first", rows: rows.length, pairs: pairs.length, samePositionPairs: same.length, itemDiffers: diffItem.length, itemDiffShare: same.length ? +(diffItem.length / same.length).toFixed(3) : null,
    planDiffers: diffPlan.length, planDiffShare: same.length ? +(diffPlan.length / same.length).toFixed(3) : null, byPersona: Object.fromEntries(PERSONAS.map((p) => { const v = same.filter((x) => x[0].persona === p); return [p, `${v.filter((x) => new Set(x.map((y) => y.item)).size > 1).length}/${v.length}`]; })) };
}

// ================================================================ O5: Kindjal 1.6 (Grave Spade, Acid Flask, Acid Spitter, Crucible)
export const KINDJAL = `${DESK}/melange-plugins-plugin-hints/plugins/kindjal/mod`;
/** A small kit for the Spade tests: the stock melee Bat (the Spade shares its ammo), Bazooka, Grenade and the Holy Hand Grenade only. */
export const SPADE_KIT = { "*": { ammo: 0, crate: 0, delay: 0 }, Bazooka: { ammo: -1, delay: 0 }, Grenade: { ammo: -1, delay: 0 }, HolyHandGrenade: { ammo: 1, delay: 0 }, BaseballBat: { ammo: 1, delay: 0 } };
export const CLONES = ["kWeaponGraveSpade", "kWeaponAcidFlask", "kWeaponAcidSpitter", "kWeaponCrucible"];
/** Part A: duels at every level with Kindjal on (the clones share their bases' ammo in the allItems scheme): what share of the weapon uses the clones have. */
export function planO5a(cat, mod, perLevel = 4, seed0 = 650000) {
  const out = [];
  for (let k = 0; k < perLevel; k++) for (let level = 1; level <= 6; level++) {
    const cell = { map: MAPS[(k + level) % MAPS.length], windSeed: 601 + k, mirror: k % 2 === 1 };
    const s = duel(cat, { id: `O5A-L${level}-${String(k).padStart(2, "0")}`, cell, teams: [{ level, seed: seed0 + level * 100 + k * 10, worms: 6 }, { level, seed: seed0 + level * 100 + k * 10 + 5, worms: 6 }], mods: { mentat: mod, kindjal: KINDJAL }, maxTurns: 60 });
    s.level = level; out.push(s);
  }
  return out;
}
/** The select lines of Mentat's inputs: [{turn, team, level, item, think}] */
export function selects(msgs) {
  const by = new Map(), order = [];
  const at = (t, k) => { const key = `${t}:${k}`; if (!by.has(key)) { by.set(key, { turn: +t, team: +k, level: null, think: null, item: null, used: null }); order.push(key); } return by.get(key); };
  for (const m of msgs) {
    let x = /^decision: turn (\d+) team (\d+) worm \d+ level (\d+) .*?: (?:attack|use|play) (k\w+)/.exec(m);
    if (x) { const o = at(x[1], x[2]); o.level = +x[3]; o.item = x[4]; continue; }
    x = /^inputs: turn (\d+) team (\d+) level (\d+) think (-?\d+) first (\S+) overrun -?\d+: (.*)$/s.exec(m);
    if (x) { const o = at(x[1], x[2]); o.level = +x[3]; o.think = +x[4]; if (!o.item) { const sel = /select (k\w+)/.exec(x[6]); o.item = sel ? sel[1] : null; } continue; }
    x = /^used: turn (\d+) team (\d+) (k\w+)/.exec(m);
    if (x) at(x[1], x[2]).used = x[3];
  }
  return order.map((k) => by.get(k));
}
function analyzeO5a(out) {
  const { matches, rows } = readRun(out);
  const res = { test: "O5a", levels: {} };
  for (let level = 1; level <= 6; level++) {
    const ms = matches.filter((m) => new RegExp(`^O5A-L${level}-`).test(m.setup));
    let turns = 0; const used = Object.fromEntries(CLONES.map((c) => [c, 0])); let sel = 0; const items = {}; const preds = [];
    for (const m of ms) {
      const S = selects(mentatMsgs(m)); turns += S.length;
      for (const x of S) { if (x.item) { sel++; items[x.item] = (items[x.item] || 0) + 1; if (used[x.item] !== undefined) used[x.item]++; } }
      // Acid Flask: predicted against observed damage per turn
      const P = predictions(mentatMsgs(m));
      for (const r of rows.filter((q) => q.match === m.match)) {
        const sx = S.find((x) => x.turn === (r.simTurn ?? r.turn) && x.team === r.team) ?? S.find((x) => x.turn === r.turn && x.team === r.team);
        if (sx?.item !== "kWeaponAcidFlask") continue;
        const p = P.get(`${sx.turn}:${sx.team}`); if (!p) continue;
        const mine = new Set((r.snapshot?.worms || []).filter((w) => w.team === r.team).map((w) => String(w.slot)));
        const pred = Object.entries(p.slots).filter(([k]) => !mine.has(k)).reduce((n, [, d]) => n + d, 0);
        preds.push({ match: m.match, turn: sx.turn, pred, obs: r.dmgEnemy || 0 });
      }
    }
    const R = rows.filter((r) => ms.some((m) => m.match === r.match)), mt = T.o2Metrics(R);
    const clones = CLONES.reduce((n, c) => n + used[c], 0);
    const err = preds.filter((x) => x.pred > 0).map((x) => Math.abs(x.obs - x.pred) / x.pred);
    res.levels[level] = { matches: ms.length, aiTurns: turns, weaponSelections: sel, cloneUses: used, cloneShare: sel ? +(clones / sel).toFixed(3) : null, hitRate: hp(T.mean(mt.hit.map(Number))), dmgPerHit: hp(T.mean(mt.dmgHit)), attackTurns: mt.attackTurns,
      flask: { shots: preds.length, medianRelError: err.length ? hp(T.median(err)) : null, samples: preds.slice(0, 20) }, items };
  }
  const order = [1, 2, 3, 4, 5].map((l) => res.levels[l]?.hitRate);
  res.hitRateOrder = order; res.hitRateIncreasing = order.every((v, i) => i === 0 || v == null || order[i - 1] == null || v >= order[i - 1] - 0.0001);
  return res;
}

/** Part B: prepared positions. An enemy is parked beside the active worm at each of its turns (until its team has used the Spade); counts the turns that were opportunities and those in which the Spade was used. */
const PARK = `local act=wum.game.activeWorm() local W=wum.game.worms() or {} local A for _,w in ipairs(W) do if w.slot==act then A=w end end if not A then return "" end local Y=1-A.team local ys,hs={},{} for _,w in ipairs(W) do if w.alive and w.team==Y then ys[#ys+1]=w elseif w.alive and w.team==A.team and w.slot~=act then hs[#hs+1]=w end end local out="X"..A.team..",A"..act..";" local wl=(wum.game.match() or {}).waterLevel or 0 for i,B in ipairs(ys) do local E=hs[i] if E then local d=math.sqrt((B.pos.x-E.pos.x)^2+(B.pos.y-E.pos.y)^2+(B.pos.z-E.pos.z)^2) if d>20 then for k=0,7 do local x,z=B.pos.x+14*math.sin(k*0.785),B.pos.z+14*math.cos(k*0.785) local t,nx,ny=wum.game.landRay(x,B.pos.y+20,z,x,B.pos.y-15,z) if type(t)=="number" and t>0.05 then local y=B.pos.y+20-35*t if math.abs(y-B.pos.y)<5 and ny>0.85 and y>wl+12 then out=out.."M"..E.slot..","..string.format("%.2f,%.2f,%.2f",x,y+0.2,z)..";" break end end end end end end return out`;
/** Is an enemy within 20 units of the active worm now (an execution opportunity for this turn)? */
const OPPCHK = `local act=wum.game.activeWorm() local W=wum.game.worms() or {} local A for _,w in ipairs(W) do if w.slot==act then A=w end end if not A then return "NO" end for _,e in ipairs(W) do if e.alive and e.team~=A.team and math.sqrt((A.pos.x-e.pos.x)^2+(A.pos.y-e.pos.y)^2+(A.pos.z-e.pos.z)^2)<=20 then return "OPP" end end return "NO"`;
async function o5b(cat, out, mod, level, target = 25, seed0 = 660000) {
  const g = new Game({ tag: `o5b-L${level}`, out, mods: { mentat: mod, kindjal: KINDJAL }, ini: ["CpuTest.Seed=605"], minutes: 58 });
  const res = { test: "O5b", level, target, matches: [], opportunities: 0, taken: 0, notes: [] };
  try {
    await g.open();
    const t0 = Date.now();
    for (let mi = 0; mi < 40 && res.opportunities < target && g.alive() && Date.now() - t0 < 50 * 60000; mi++) {
      const setup = duel(cat, { id: `o5b${mi}`, cell: { map: MAPS[mi % MAPS.length], windSeed: 605, mirror: false }, teams: [{ level, seed: seed0 + level * 100 + mi * 10, worms: 4 }, { level, seed: seed0 + level * 100 + mi * 10 + 5, worms: 4 }], extra: { weapons: SPADE_KIT } });
      let at;
      try { at = await g.match(setup.rules, { map: MAPS[mi % MAPS.length] }); } catch (e) { g.say("match failed", String(e.message)); if (!(await g.quit())) break; continue; }
      const m = { map: MAPS[mi % MAPS.length], seeds: setup.seeds, opps: [], used: [false, false], last: {} };
      if (mi === 0) {
        res.diagAmmo = String(await g.lua('local a=wum.game.ammo(0) or {} return "spade="..tostring(a.kWeaponGraveSpade).." bat="..tostring(a.kWeaponBaseballBat).." flask="..tostring(a.kWeaponAcidFlask).." spitter="..tostring(a.kWeaponAcidSpitter).." crucible="..tostring(a.kWeaponCrucible)').catch((e) => "err " + e.message)).slice(-200);
        res.diagKnow = String(await g.lua('local o={} for _,k in ipairs(MENTAT_TEST.knowledge() or {}) do if k.name=="kWeaponGraveSpade" then o[#o+1]=wum.json.encode(k) end end return table.concat(o,"|")').catch((e) => "err " + e.message)).slice(0, 900);
      }
      let lastTurn = 0; const tm = Date.now();
      while (g.alive() && Date.now() - tm < 14 * 60000) {
        await sleep(300);
        const ev = g.events(); const ms = [...ev.slice(Math.max(0, ev.length - 60000)).matchAll(/"msg":"turn_start","data":\{"turn":(\d+)/g)];
        const turn = ms.length ? +ms[ms.length - 1][1] : 0;
        if (turn > lastTurn) {
          lastTurn = turn;
          // settle the previous turns' outcome: the Spade used?
          const S = selects(g.msgs(at));
          for (const o of m.opps) if (o.taken === undefined && S.find((x) => x.turn === o.turn && x.team === o.team && x.item === "kWeaponGraveSpade")) { o.taken = true; m.used[o.team] = true; }
          const team = (await g.lua('local a=wum.game.activeWorm() for _,w in ipairs(wum.game.worms() or {}) do if w.slot==a then return w.team end end return -1').catch(() => -1));
          if (team >= 0) {
            // an opportunity of THIS turn: an enemy beside the active worm now (parked one turn ahead; Mentat plans 0.2 s after the turn start, too early for the harness)
            if (!m.used[team] && String(await g.lua(OPPCHK).catch(() => "")) === "OPP") m.opps.push({ turn, team, parked: true });
            // park for the next turn: every other worm of this team beside one worm of the other team (the next worm is not predictable)
            const r = String(await g.lua(PARK).catch(() => ""));
            const xa = /X(\d),A(\d+);/.exec(r);
            if (xa && !m.used[1 - team]) for (const mm of r.matchAll(/M(\d+),([-\d.]+),([-\d.]+),([-\d.]+);/g)) { const q = await g.rpc("level.test.placeWorm", { worm: +mm[1], pos: [+mm[2], +mm[3], +mm[4]] }, 30); if (!q.ok) g.say("place", JSON.stringify(q).slice(0, 160)); }
          }
        }
        const al = await countAlive(g).catch(() => null);
        if ((m.used[0] && m.used[1]) || lastTurn >= 16 || (al && al.filter((x) => x > 0).length < 2)) break;
      }
      const S = selects(g.msgs(at));
      for (const o of m.opps) if (o.taken === undefined) o.taken = !!S.find((x) => x.turn === o.turn && x.team === o.team && x.item === "kWeaponGraveSpade");
      res.matches.push(m);
      res.opportunities = res.matches.reduce((n, x) => n + x.opps.length, 0); res.taken = res.matches.reduce((n, x) => n + x.opps.filter((o) => o.taken).length, 0);
      g.say("match", mi, "opps", res.opportunities, "taken", res.taken);
      if (!(await g.quit())) break;
    }
  } catch (e) { res.error = String(e.message || e); g.say("ERROR", res.error); }
  finally { await g.close(); }
  fs.writeFileSync(`${out}/o5b-L${level}.json`, JSON.stringify(res, null, 1));
  return res;
}

// ================================================================ O6: Sandtide
export const SANDTIDE = `${DESK}/melange-plugins-sandtide-12/plugins/sandtide/mod`;
export function planO6(cat, mod, perLevel = 3, seed0 = 680000, levels = [1, 2, 3, 4, 5, 6], k0 = 0, { clockMs = 180000, noStop = false, maxTurns = 44, tag = "O6" } = {}) {
  const out = [], maps = ["Multi.DesertOasis", "Multi.LandWormsForgot", "Multi.RobInTheHood", "Multi.DinerMight"];
  for (let k = k0; k < k0 + perLevel; k++) for (const level of levels) {
    const cell = { map: maps[(k + level) % maps.length], windSeed: 701 + k, mirror: k % 2 === 1 };
    const s = duel(cat, { id: `${tag}-L${level}-${k}`, cell, teams: [{ level, seed: seed0 + level * 100 + k * 10, worms: 4 }, { level, seed: seed0 + level * 100 + k * 10 + 5, worms: 4 }], mods: { mentat: mod, kindjal: KINDJAL, sandtide: SANDTIDE }, maxTurns: maxTurns });
    if (noStop) s.stopAtSuddenDeath = false;
    s.rules.mode = "sandtide/sandworms"; delete s.rules.scheme; delete s.rules.weapons;
    s.rules.mods = { sandtide: { teamClockMs: clockMs, hungry: true, breakout: true, technique: "player" } };
    s.level = level; out.push(s);
  }
  return out;
}
/** safe lines: turn, team -> {reach, here, line, clock} */
export function safeLines(msgs) {
  const o = new Map();
  for (const m of msgs) { const x = /^safe: turn (\d+) team (\d+) reach (\d+) here (\w+) line ([-\d.]+) clock (\S+)/.exec(m); if (x && !o.has(`${x[1]}:${x[2]}`)) o.set(`${x[1]}:${x[2]}`, { reach: +x[3], here: x[4] === "true", line: +x[5], clock: x[6] === "nil" ? null : +x[6] }); }
  return o;
}
function analyzeO6(outs) {
  const runs = String(outs).split(",").map((o) => readRun(o)), matches = runs.flatMap((r) => r.matches), rows = runs.flatMap((r) => r.rows);
  const res = { test: "O6", levels: {} };
  for (let level = 1; level <= 6; level++) {
    const ms = matches.filter((m) => new RegExp(`^O6[a-z]*-L${level}-`).test(m.setup));
    let turns = 0, eligible = 0, above = 0, aboveAll = 0, clockMin = Infinity, clockEmptyTurns = 0, breakouts = 0, anchoredTurns = 0; const sandEvents = {}; const think = [], perTurn = [];
    for (const m of ms) {
      const msgs = mentatMsgs(m), safe = safeLines(msgs), S = selects(msgs);
      for (const ln of eventLines(m)) { const q = /sandtide: clock team=(\d+) ms=(-?\d+)/.exec(ln); if (q) { clockMin = Math.min(clockMin, +q[2]); if (+q[2] <= 0) clockEmptyTurns++; } const k = /sandtide: .*(break|curse|cursed|anchor)/i.exec(ln); if (k && !/mentat/.test(ln)) sandEvents[k[1].toLowerCase()] = (sandEvents[k[1].toLowerCase()] || 0) + 1; }
      const R = rows.filter((r) => r.match === m.match);
      const byTurn = new Map(R.map((r) => [r.turn, r]));
      breakouts += msgs.filter((x) => /break/i.test(x) && !/^(candidate|dump)/.test(x)).length;
      for (const r of R) {
        const sf = safe.get(`${r.turn}:${r.team}`), nx = byTurn.get(r.turn + 1);
        if (!sf) continue;
        turns++;
        const w = (nx?.snapshot?.worms || []).find((x) => x.slot === r.worm);
        if (sf.clock != null) { clockMin = Math.min(clockMin, sf.clock); if (sf.clock <= 0) clockEmptyTurns++; }
        const t = S.find((x) => x.turn === r.turn && x.team === r.team); if (t) think.push(t.think / 1000);
        if (!w) continue;
        const up = w.pos.y >= sf.line, elig = sf.reach > 0 || sf.here;
        perTurn.push({ match: m.match, turn: r.turn, team: r.team, here: sf.here, reach: sf.reach, up, elig, clock: sf.clock });
        if (elig) { eligible++; if (up) above++; }
      }
    }
    res.levels[level] = { matches: ms.length, aiTurnsWithLine: turns, eligibleTurns: eligible, endedAbove: above, shareAbove: eligible ? hp(above / eligible) : null, clockMinMs: Number.isFinite(clockMin) ? clockMin : null, sandEvents, clockEmptyAtTurnStart: clockEmptyTurns,
      thinkMedianSec: think.length ? hp(T.median(think)) : null, thinkSumSec: hp(T.sum(think)), breakoutLines: breakouts, perTurn: perTurn.slice(0, 400) };
  }
  return res;
}

// ================================================================ main
async function main() {
  const cmd = a[0], test = a[1], out = opt("out");
  const cat = readCatalogue(opt("cat", `${DATA}/catalogue.json`));
  if (cmd === "game") {
    const o = opt("out"), modp = opt("mod", `${SCR}/mod-plain2`);
    if (opt("insts")) GAME_CANDS.splice(0, GAME_CANDS.length, ...opt("insts").split(/[,|]/));
    fs.mkdirSync(o, { recursive: true });
    if (test === "o12") console.log(JSON.stringify(await o12(Number(opt("level", 3)), o, modp, Number(opt("seed", 812000))), null, 1));
    else if (test === "o10") console.log(JSON.stringify(await o10(o, modp, Number(opt("seed", 810000)), { shadow: opt("shadow", "0") === "1" }), null, 1));
    else if (test === "o13") console.log(JSON.stringify(await o13(o, modp, Number(opt("seed", 813000))), null, 1));
    else if (test === "o7") console.log(JSON.stringify(await o7(cat, o, modp, Number(opt("level", 4)), Number(opt("seed", 807000))), null, 1));
    else if (test === "o8first") console.log(JSON.stringify(await o8first(cat, o, modp, { windSeed: Number(opt("wind", 508)), from: Number(opt("from", 0)), to: Number(opt("to", 1e9)) }), null, 1));
    else if (test === "o5b") console.log(JSON.stringify(await o5b(cat, o, modp, Number(opt("level", 3)), Number(opt("target", 25))), null, 1));
    else { console.error("game o12|o10|o13|o7|o8first|o5b ..."); process.exit(2); }
    process.exit(0);
  }
  if (!cmd || !test || !out) { console.error("mentat-offline.mjs plan|run|analyze <test> --out <dir> ..."); process.exit(2); }
  const mod = opt("mod", `${SCR}/mod-census2`);
  const builders = { o4: () => planO4(cat, Number(opt("n", 10)), mod), o8: () => planO8(cat, mod, 700000 + 100000 * (Number(opt("round", 1)) - 1), Number(opt("round", 1))), o5a: () => planO5a(cat, mod, Number(opt("n", 4))), o6: () => planO6(cat, mod, Number(opt("n", 3)), 680000, String(opt("levels", "1,2,3,4,5,6")).split(",").map(Number), Number(opt("k0", 0)), { clockMs: Number(opt("clock", 180000)), noStop: opt("nostop", "0") === "1", maxTurns: Number(opt("maxturns", 44)), tag: opt("tag", "O6") }) };
  const analyzers = { o6: analyzeO6, o5a: analyzeO5a, o4: analyzeO4, o8: analyzeO8, o8first: analyzeO8first };
  if (cmd !== "analyze") fs.mkdirSync(out, { recursive: true });
  if (cmd === "plan" || cmd === "run") {
    const setups = builders[test]();
    const file = `${out}/bench-catalogue.json`;
    if (!fs.existsSync(file) || cmd === "plan") fs.writeFileSync(file, JSON.stringify({ id: `gt-offline-bench-${test}`, catalogue: cat.sha256, setups }, null, 1));
    if (cmd === "plan") { console.log(JSON.stringify({ file, setups: setups.length })); return; }
    const { runBench } = await import("./mentat-bench.mjs");
    const r = await runBench({ catalogue: file, out, insts: opt("insts", "W").split(","), build: opt("build", `${WT}/dist-va-gtoff`), worktree: WT, agent: "gt-offline-bench",
      maxMatches: Number(opt("max-matches", Infinity)), retries: Number(opt("retries", 2)), minutes: 45, yieldSec: 10, waitSec: 3600, record: opt("record", "0") === "1" });
    console.log(JSON.stringify({ ...r, left: r.left.length }));
    process.exit(0);
  } else if (cmd === "analyze") {
    const r = analyzers[test](out);
    if (opt("json")) fs.writeFileSync(opt("json"), JSON.stringify(r, null, 1));
    console.log(JSON.stringify(r, null, 1));
  }
}
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) await main();
