// calib-profile.mjs: the calibration runs' per-turn data, the secondary metrics of DESIGN 3.6.3 and the stock reference's
// profile. gt-calib-equiv and mentat-calibrate use the same functions, so both arms are measured alike.
//
//   node calib-profile.mjs --run <bench out dir> --data <data/mentat-calibration> [--runs 300] [--seed 20261207] [--target 400]
//
// Reads catalogue.json of --data and the bench's done.jsonl, rows.jsonl and matches/; writes into --data turns.jsonl.gz (one
// line per AI turn: the aiwatch row, its set-up and its joined [aitrace] intent), split.json, recordings.json and
// stock-profile.json.
import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";
import * as T from "./mentat-stats.mjs";
import { toStatRows } from "./aiwatch.mjs";
import { records } from "../lib/aitrace.mjs";
import { readCatalogue } from "./calib-stock.mjs";

const jsonl = (f) => fs.readFileSync(f, "utf8").split("\n").filter(Boolean).map((l) => JSON.parse(l));

/** The finished matches of a bench run (one per set-up) and their AI turns with intent: {matches, turns, problems}. */
export function load(run, cat) {
  const bySetup = new Map(cat.setups.map((s) => [s.id, s]));
  const matches = new Map();
  for (const d of jsonl(`${run}/done.jsonl`)) if (d.status === "done" && !matches.has(d.setup)) matches.set(d.setup, d);
  const ids = new Map([...matches.values()].map((d) => [d.match, d]));
  const rows = {};
  for (const r of jsonl(`${run}/rows.jsonl`)) if (ids.has(r.match)) (rows[r.match] ??= []).push(r);
  const turns = [], problems = [];
  for (const d of ids.values()) {
    const m = /^L(\d)-(.+)$/.exec(d.setup), level = Number(m[1]), s = bySetup.get(m[2]);
    const own = String(d.aiParams || "").split(" ").slice(0, 2 * cat.wormsPerTeam); // the duel's worm slots
    d.aiParamsOk = own.length === 2 * cat.wormsPerTeam && own.every((x, i) => x === `${i}=CPU${level}`);
    if (!d.aiParamsOk) problems.push(`${d.match}: AIParams ${d.aiParams}`);
    let lines = [];
    try { lines = zlib.gunzipSync(fs.readFileSync(`${run}/matches/${d.match}/melange-lines.log.gz`)).toString().split("\n"); } catch { problems.push(`${d.match}: no trace file`); }
    lines = lines.slice(Math.max(0, lines.findLastIndex((x) => /\[aitrace\] match \d/.test(x))));
    const intent = new Map(records(lines).map((r) => [r.key, r]));
    for (const r of rows[d.match] || []) {
      const i = intent.get(`${r.turn}:${r.team}:${r.worm}`);
      turns.push({ ...r, level, map: s.map, windSeed: s.windSeed, mirror: s.mirror, scheme: s.scheme, half: s.half, phase: s.phase,
        intent: i ? { plans: i.plans, fires: i.fires, strikes: i.strikes, moves: i.moves, targetWorms: i.targetWorms, thinks: i.thinks } : null });
    }
  }
  return { matches: [...ids.values()], turns, problems };
}

// ---------------------------------------------------------------- secondary metrics (DESIGN 3.6.3)
const rate = (xs, f) => (xs.length ? xs.filter(f).length / xs.length : NaN);
const per10 = (xs, f) => (xs.length ? 10 * T.sum(xs.map(f)) / xs.length : NaN);
export const MOVE_MIN = 5; // units: less is the shuffle of a turn on the spot
export const moved = (r) => r.walk > MOVE_MIN || r.jumps > 0 || r.backflips > 0;
const pp = (t) => (a, b) => Math.abs(b - a) / t;                       // absolute difference over its tolerance
const ratio = (t) => (a, b) => (a === 0 ? (b === 0 ? 0 : Infinity) : Math.abs(b / a - 1) / t);
/** {id: {stat(rows), dev(a, b): the deviation in units of its tolerance (1 = at the limit)}} for the components of S2..S8. */
export const SECONDARY = {
  "S2.moveShare": { stat: (R) => rate(R, moved), dev: pp(0.1) },
  "S2.walk": { stat: (R) => T.mean(R.filter(moved).map((r) => r.walk)), dev: ratio(0.25) },
  "S3.jumps": { stat: (R) => per10(R, (r) => r.jumps), dev: ratio(0.3) },
  "S3.backflips": { stat: (R) => per10(R, (r) => r.backflips), dev: ratio(0.3) },
  "S4.fallsDamage": { stat: (R) => per10(R, (r) => r.fallsDamage), dev: (a, b) => (a < 3 ? pp(1)(a, b) : ratio(0.3)(a, b)) },
  "S5.crates": { stat: (R) => { const n = T.sum(R.map((r) => r.cratesInReach || 0)); return n ? T.sum(R.map((r) => r.cratesPicked || 0)) / n : NaN; }, dev: pp(0.1) },
  "S6.utility": { stat: (R) => rate(R, (r) => r.utility), dev: pp(0.05) },
  "S7.retreat": { stat: (R) => rate(R.filter((r) => r.attack && r.retreat !== null), (r) => r.retreat), dev: pp(0.1) },
  "S8.selfDamage": { stat: (R) => rate(R, (r) => r.dmgSelf > 0), dev: pp(0.05) },
  "S8.skip": { stat: (R) => rate(R, (r) => r.skip), dev: pp(0.05) },
  "S8.kills": { stat: (R) => per10(R, (r) => r.kills), dev: ratio(0.25) },
};
const shotsOf = (R, f) => R.filter((r) => r.attack && r.family === f && Number.isFinite(r.missDist)).map((r) => r.missDist);
export const missFamilies = (R) => [...new Set(R.map((r) => r.family).filter(Boolean))].sort().filter((f) => shotsOf(R, f).length >= 30);
export const utilitiesUsed = (R) => Object.entries(T.counts(R.filter((r) => r.utility).map((r) => r.itemName))).filter(([, n]) => n / R.length >= 0.01).map(([k]) => k).sort();
/** Every secondary component of reference rows A against B: {id: {a, b, dev}}. A NaN on the reference side is left out. */
export function secondaries(A, B, { families = missFamilies(A), utilities = utilitiesUsed(A) } = {}) {
  const out = {};
  for (const [id, m] of Object.entries(SECONDARY)) { const a = m.stat(A), b = m.stat(B); if (Number.isFinite(a)) out[id] = { a, b, dev: Number.isFinite(b) ? m.dev(a, b) : Infinity }; }
  for (const f of families) { const x = shotsOf(A, f), y = shotsOf(B, f); if (x.length) out[`S1.${f}`] = { a: T.median(x), b: T.median(y), dev: y.length ? ratio(0.25)(T.median(x), T.median(y)) : Infinity }; }
  const used = new Set(B.filter((r) => r.utility).map((r) => r.itemName));
  for (const u of utilities) out[`S6.uses.${u}`] = { a: 1, b: used.has(u) ? 1 : 0, dev: used.has(u) ? 0 : Infinity };
  return out;
}
/** The secondary rule: at most one gating component misses, none by more than twice its tolerance. */
export function secondaryRule(sec, gating) {
  const misses = gating.filter((id) => !(sec[id]?.dev <= 1));
  return { pass: misses.length <= 1 && misses.every((id) => sec[id]?.dev <= 2), misses };
}

// ---------------------------------------------------------------- operating characteristics
const PRIMARY = ["P1", "P2", "P3", "P4"];
/** Whole matches drawn with replacement until nAttack attack turns: keeps the likeness of turns of one match. */
function drawMatches(groups, n, r) {
  const out = []; let k = 0;
  while (k < n) { const g = groups[r.int(groups.length)]; for (const x of g) { out.push(x); if (x.attack && ++k >= n) break; } }
  return out;
}
/** The whole level procedure for a Mentat equal to stock, `runs` times at n attack turns per arm (nStock in the stock arm). */
export function simulateLevel(rows, n, { runs, seed, nBoot = 200, byMatch = true, nStock = n }) {
  const r = T.rng(seed), groups = Object.values(T.stratify(rows, "match"));
  const draw = (k) => (byMatch ? drawMatches(groups, k, r) : T.drawByAttackTurns(rows, k, r));
  const opt = { families: missFamilies(rows), utilities: utilitiesUsed(rows) };
  const prim = Object.fromEntries(PRIMARY.map((m) => [m, 0])), secPass = {}, secs = [];
  for (let i = 0; i < runs; i++) {
    const A = draw(nStock), B = draw(n);
    let top = null;
    const res = T.o2TwoStage(A, B, () => (top = draw(Math.ceil(n / 2))), { B: nBoot, seed: r.int(1 << 30) });
    for (const m of PRIMARY) if (res.pass[m]) prim[m]++;
    const sec = secondaries(A, top ? [...B, ...top] : B, opt);
    for (const [id, x] of Object.entries(sec)) { secPass[id] ??= 0; if (x.dev <= 1) secPass[id]++; }
    secs.push({ ok: res.bundle, sec });
  }
  const sp = Object.fromEntries(Object.entries(secPass).map(([k, v]) => [k, v / runs]));
  const gating = Object.keys(sp).filter((k) => sp[k] >= 0.95);
  return { n, nStock, runs, primary: Object.fromEntries(PRIMARY.map((m) => [m, prim[m] / runs])), primaryBundle: secs.filter((x) => x.ok).length / runs, secondary: sp, gating,
    bundle: secs.filter((x) => x.ok && secondaryRule(x.sec, gating).pass).length / runs };
}
export const meetsTarget = (s) => PRIMARY.every((m) => s.primary[m] >= 0.95) && s.bundle >= 0.9;
/** O2 and the secondaries on disjoint halves of the measured stock matches (the A/A check on real, not redrawn, data). */
export function aaByMatch(rows, { splits, seed, gating = null }) {
  const r = T.rng(seed), groups = Object.values(T.stratify(rows, "match")), pass = Object.fromEntries(PRIMARY.map((m) => [m, 0])), sec = {};
  let bundle = 0, nA = 0;
  for (let s = 0; s < splits; s++) {
    const g = [...groups];
    for (let i = g.length - 1; i > 0; i--) { const j = r.int(i + 1); [g[i], g[j]] = [g[j], g[i]]; }
    const h = Math.floor(g.length / 2), A = g.slice(0, h).flat(), B = g.slice(h).flat();
    nA += A.filter((x) => x.attack).length;
    const o = T.o2(A, B, { B: 200, seed: r.int(1 << 30) }), q = secondaries(A, B, { families: missFamilies(rows), utilities: utilitiesUsed(rows) });
    for (const m of PRIMARY) if (o[m].pass) pass[m]++;
    for (const [k, x] of Object.entries(q)) { sec[k] ??= 0; if (x.dev <= 1) sec[k]++; }
    if (PRIMARY.every((m) => o[m].pass) && (!gating || secondaryRule(q, gating).pass)) bundle++;
  }
  return { splits, seed, attackTurnsPerArm: Math.round(nA / splits), stage: "one stage", primary: Object.fromEntries(PRIMARY.map((m) => [m, pass[m] / splits])), secondary: Object.fromEntries(Object.entries(sec).map(([k, v]) => [k, v / splits])), bundle: bundle / splits };
}

// ---------------------------------------------------------------- the profile
/** Cluster (match) bootstrap of a statistic over rows. */
function boot(rows, stat, seed, B = 1000) {
  const groups = Object.values(T.stratify(rows, "match")), est = stat(rows);
  if (!Number.isFinite(est)) return null;
  const c = T.bootstrapCi(groups, (gs) => stat(gs.flat()), { B, level: 0.9, seed });
  return { est, ci90: [c.lo, c.hi], se: c.se };
}
export function metrics(rows, seed) {
  const attack = (R) => R.filter((r) => r.attack), hits = (R) => attack(R).filter((r) => r.dmgEnemy > 0);
  const dmg = hits(rows).map((r) => r.dmgEnemy), all = attack(rows).map((r) => r.dmgEnemy), m = T.o2Metrics(rows);
  const out = {
    turns: rows.length, matches: new Set(rows.map((r) => r.match)).size, attackTurns: attack(rows).length, hittingTurns: dmg.length,
    P1: { hitRate: boot(rows, (R) => hits(R).length / attack(R).length, seed), variance: (() => { const p = dmg.length / all.length; return p * (1 - p); })() },
    P2: { damagePerHit: boot(rows, (R) => T.mean(hits(R).map((r) => r.dmgEnemy)), seed), variance: T.variance(dmg), cv: Math.sqrt(T.variance(dmg)) / T.mean(dmg),
      perAttackTurn: { mean: T.mean(all), cv: Math.sqrt(T.variance(all)) / T.mean(all) } },
    P3: { familyShares: T.shares(m.mix), itemShares: T.shares(m.items), n: m.mix.length },
    P4: { medianThink: boot(rows, (R) => T.median(R.map((r) => r.thinkSec).filter(Number.isFinite)), seed), variance: T.variance(m.think), quantiles: [0.1, 0.25, 0.5, 0.75, 0.9].map((q) => T.quantile(m.think, q)), n: m.think.length },
    secondary: {}, nulls: {},
  };
  for (const [id, s] of Object.entries(SECONDARY)) { out.secondary[id] = boot(rows, s.stat, seed); if (!out.secondary[id]) out.nulls[id] = "no turn of this sample can show it"; }
  out.secondary.S1 = Object.fromEntries(missFamilies(rows).map((f) => [f, { n: shotsOf(rows, f).length, ...boot(rows, (R) => (shotsOf(R, f).length ? T.median(shotsOf(R, f)) : NaN), seed) }]));
  out.secondary["S6.utilities"] = utilitiesUsed(rows);
  if (!out.secondary["S6.utilities"].length) out.nulls["S6.utilities"] = "no utility on 1 % of the turns";
  out.secondary.S9 = null; out.nulls.S9 = "needs Mentat's scoring in shadow mode over these recordings (mentat-calibrate)";
  return out;
}
/** Every pair of levels, higher against lower: significant (one-sided p < 0.05) in P1 and P2, in either direction. */
export function orderings(byLevel) {
  const lv = Object.keys(byLevel).map(Number).sort(), out = { P1: [], P2: [] };
  for (const a of lv) for (const b of lv) if (a !== b) {
    const A = T.o2Metrics(byLevel[a]), B = T.o2Metrics(byLevel[b]);
    const p1 = T.orderingProportions(A.hit, B.hit), p2 = T.orderingMeans(A.dmgHit, B.dmgHit);
    if (p1.p < 0.05) out.P1.push({ lower: a, higher: b, p: p1.p, gap: p1.d, se: p1.se });
    if (p2.p < 0.05) out.P2.push({ lower: a, higher: b, p: p2.p, gap: p2.d, se: p2.se });
  }
  return out;
}

/** The one-stage pass probability of P1 and P2 for a Mentat off by a true difference (turns taken as independent). */
function passAt(L, n) {
  const pA = L.all.P1.hitRate.est, nA = L.heldOut.attackTurns, hit = L.heldOut.hittingTurns, cvA = L.all.P2.cv;
  return { P1: Object.fromEntries([0, 0.03, 0.05, 0.08, 0.1].map((d) => [`+${d}`, T.tostPowerProportions({ pA, pB: pA + d, nA, nB: n })])),
    P2: Object.fromEntries([0.8, 0.9, 0.95, 1, 1.05, 1.1, 1.2].map((ratio) => [`x${ratio}`, T.tostPowerRatio({ cvA, nA: hit, nB: n * pA, ratio })])) };
}

/** A match's minutes from its lease (the id holds the UTC time it was taken; startedAt is before the wait) to its end. */
const gameMinutes = (d) => { const m = /^L-(\d{4})(\d\d)(\d\d)-(\d\d)(\d\d)(\d\d)-/.exec(d.lease); return (Date.parse(d.endedAt) - Date.UTC(+m[1], m[2] - 1, +m[3], +m[4], +m[5], +m[6])) / 60000; };

async function main() {
  const a = process.argv.slice(2), opt = (n, d) => { const i = a.indexOf(`--${n}`); return i >= 0 ? a[i + 1] : d; };
  const run = opt("run"), data = opt("data"), runs = Number(opt("runs", 300)), seed = Number(opt("seed", 20261207)), target = Number(opt("target", 400));
  const cat = readCatalogue(`${data}/catalogue.json`), { matches, turns, problems } = load(run, cat);
  const rows = toStatRows(turns), levels = cat.levels.filter((l) => rows.some((r) => r.level === l));
  const of = (l, h = null) => rows.filter((r) => r.level === l && (!h || r.half === h));
  const ns = String(opt("ns", "400,500,600,800,1000,1200,1600")).split(",").map(Number);
  const mins = matches.map(gameMinutes);
  const prof = { format: "mentat-stock-profile-1", catalogue: cat.sha256, seed, runs, target, generatedAt: new Date().toISOString(),
    matches: matches.length, turns: turns.length, joined: turns.filter((t) => t.intent).length / turns.length, aiParamsOk: matches.filter((d) => d.aiParamsOk).length, recordings: matches.filter((d) => d.recording).length,
    builds: [...new Set(matches.map((d) => d.build?.sha256))], problems, levels: {} };
  for (const l of levels) {
    const L = prof.levels[l] = { all: metrics(of(l), seed), fit: metrics(of(l, "fit"), seed), heldOut: metrics(of(l, "held-out"), seed) };
    L.h1 = { jumps: T.sum(of(l).map((r) => r.jumps)), backflips: T.sum(of(l).map((r) => r.backflips)) };
    L.simulation = []; L.n = null;
    for (const n of ns) { const s = simulateLevel(of(l), n, { runs, seed: seed + l * 1000 + n }); L.simulation.push(s); if (meetsTarget(s)) { L.n = n; break; } }
    // the size played (OWNER-DECISIONS Round 8: about `target` attack turns per side): what it passes, and what gates there
    L.planned = simulateLevel(of(l), target, { runs, seed: seed + l * 1000 + 1, nStock: L.heldOut.attackTurns });
    L.gatingSecondaries = L.planned.gating;
    L.planned.passAt = passAt(L, target);
    L.perMetricN = Object.fromEntries(PRIMARY.map((m) => [m, L.simulation.find((s) => s.primary[m] >= 0.95)?.n ?? null]));
    L.iid = L.n ? (({ primary, bundle }) => ({ n: L.n, primary, bundle }))(simulateLevel(of(l), L.n, { runs, seed: seed + l, byMatch: false })) : null;
    L.aa = aaByMatch(of(l), { splits: runs, seed: seed + l, gating: L.gatingSecondaries });
    console.error(`L${l}: n=${L.n} held-out attack turns ${L.heldOut.attackTurns}`);
  }
  prof.orderings = { all: orderings(Object.fromEntries(levels.map((l) => [l, of(l)]))), heldOut: orderings(Object.fromEntries(levels.map((l) => [l, of(l, "held-out")]))) };
  // G7: game-hours at the measured rate (lease to release)
  const per = Object.fromEntries(levels.map((l) => { const d = matches.filter((x) => x.setup.startsWith(`L${l}-`)), min = T.sum(d.map(gameMinutes)); return [l, min / 60 / Math.max(1, prof.levels[l].all.attackTurns)]; }));
  const more = T.sum(levels.map((l) => Math.max(0, target - prof.levels[l].heldOut.attackTurns) * per[l]));
  const equiv = T.sum(levels.map((l) => target * per[l]));
  prof.g7 = { hoursSoFar: T.sum(mins) / 60, phase2Hours: more, equivHours: equiv, equivHoursAllToppedUp: equiv * 1.5, projected: T.sum(mins) / 60 + more + equiv * 1.5, limit: 300, hoursPerAttackTurn: per, note: "from the lease to its release" };
  fs.writeFileSync(`${data}/stock-profile.json`, JSON.stringify(prof, null, 1) + "\n");
  fs.writeFileSync(`${data}/turns.jsonl.gz`, zlib.gzipSync(turns.map((t) => JSON.stringify(t)).join("\n") + "\n", { level: 9 }));
  fs.writeFileSync(`${data}/split.json`, JSON.stringify({ catalogue: cat.sha256, by: "(map, wind seed), both mirrors together, the same for every level", fit: cat.setups.filter((s) => s.half === "fit").map((s) => s.id), heldOut: cat.setups.filter((s) => s.half === "held-out").map((s) => s.id) }, null, 1) + "\n");
  fs.writeFileSync(`${data}/recordings.json`, JSON.stringify(matches.map((d) => ({ setup: d.setup, match: d.match, lease: d.lease, inst: d.inst, recording: d.recording ? `testenv/.va/runs/${d.lease}/recordings/${d.recording}` : null, endedBy: d.endedBy, turns: d.rows })), null, 1) + "\n");
  console.log(JSON.stringify({ matches: matches.length, turns: turns.length, joined: prof.joined, problems: problems.length, n: Object.fromEntries(levels.map((l) => [l, prof.levels[l].n])), g7: prof.g7 }));
}
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) await main();
