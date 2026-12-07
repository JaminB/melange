// harness-ai: the Mentat test library (scenarios/mentat-lib.mjs, mentat-stats.mjs, aiwatch.mjs, mentat-bench.mjs) and
// the AI-turn parts of lib/turns.mjs. Statistics are checked against known values (tables, R/scipy results, closed forms)
// and the A/A function against the analytic TOST power.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import * as S from "../scenarios/mentat-stats.mjs";
import * as M from "../scenarios/mentat-lib.mjs";
import * as A from "../scenarios/aiwatch.mjs";
import * as T from "../lib/turns.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const near = (a, b, tol, msg) => assert.ok(Math.abs(a - b) <= tol, `${msg ?? ""} ${a} vs ${b} (tol ${tol})`);

// ---------------------------------------------------------------- basics
test("stats: normal CDF and quantile against tables", () => {
  near(S.normalCdf(1.959963984540054), 0.975, 1e-12);
  near(S.normalCdf(-1.6448536269514722), 0.05, 1e-12);
  near(S.normalCdf(0), 0.5, 1e-15);
  near(S.normalCdf(3), 0.9986501019683699, 1e-12);
  near(S.normalCdf(-6), 9.865876450376946e-10, 1e-15);
  near(S.normalQuantile(0.95), 1.6448536269514722, 1e-9);
  near(S.normalQuantile(0.001), -3.090232306167813, 1e-9);
});

test("stats: chi-square and Kolmogorov tails at their 5 % critical values", () => {
  near(S.chi2Sf(3.841458820694124, 1), 0.05, 1e-9);
  near(S.chi2Sf(5.991464547107979, 2), 0.05, 1e-9);
  near(S.chi2Sf(18.307038053275146, 10), 0.05, 1e-9);
  near(S.ksSf(1.3580986393225505), 0.05, 1e-9);
  near(S.ksSf(1.2238478702170825), 0.10, 1e-9);
});

test("stats: seeded RNG repeats, quantiles type 7, mean/variance", () => {
  const a = S.rng(42), b = S.rng(42);
  assert.deepEqual([a(), a(), a()], [b(), b(), b()]);
  assert.notEqual(S.rng(1)(), S.rng(2)());
  assert.equal(S.quantile([1, 2, 3, 4], 0.5), 2.5);
  near(S.quantile([1, 2, 3, 4, 5, 6, 7, 8, 9, 10], 0.9), 9.1, 1e-12);
  assert.equal(S.variance([2, 4, 4, 4, 5, 5, 7, 9]), 32 / 7);
});

// ---------------------------------------------------------------- estimates and bootstrap
test("stats: proportion with Wilson interval (known value) and bootstrap CI", () => {
  const xs = [...Array(40).fill(true), ...Array(60).fill(false)];
  const p = S.proportion(xs, { level: 0.95, seed: 7 });
  assert.equal(p.p, 0.4);
  near(p.wilson[0], 0.3094013, 1e-6); near(p.wilson[1], 0.4979974, 1e-6); // R: prop.test(40,100,correct=FALSE)$conf.int
  assert.ok(p.boot[0] < 0.4 && p.boot[1] > 0.4 && p.boot[1] - p.boot[0] < 0.25);
});

test("stats: bootstrap CI of a mean matches the normal theory on a large sample, and is repeatable from its seed", () => {
  const r = S.rng(3), xs = Array.from({ length: 2000 }, () => 10 + 2 * r.normal());
  const b1 = S.bootstrapCi(xs, S.mean, { B: 1500, level: 0.9, seed: 11 }), b2 = S.bootstrapCi(xs, S.mean, { B: 1500, level: 0.9, seed: 11 });
  assert.deepEqual(b1, b2);
  const se = Math.sqrt(S.variance(xs) / xs.length);
  near(b1.se, se, se * 0.1, "bootstrap se");
  near(b1.hi - b1.lo, 2 * 1.6449 * se, 2 * 1.6449 * se * 0.12, "90 % width");
  const m = S.meanCi(xs, { seed: 1 });
  assert.ok(m.normal[0] < m.mean && m.boot[1] > m.mean);
});

test("stats: stratified bootstrap keeps every stratum's size; stratified estimate weights by size", () => {
  const rows = [...Array(30).fill(0).map(() => ({ s: "a", v: 1 })), ...Array(10).fill(0).map(() => ({ s: "b", v: 5 }))];
  const b = S.stratifiedBootstrap(rows, "s", (xs) => S.mean(xs.map((x) => x.v)), { B: 200, seed: 2 });
  assert.equal(b.lo, 2); assert.equal(b.hi, 2); assert.equal(b.strata, 2); // within-stratum resampling: the mix never moves
  const e = S.stratifiedEstimate(rows, "s", (xs) => S.mean(xs.map((x) => x.v)));
  assert.equal(e.pooled, 2); assert.equal(e.strata.a.n, 30);
});

// ---------------------------------------------------------------- TOST and power
test("stats: TOST for proportions, known value", () => {
  // p 0.40 vs 0.42, 400 each: se = sqrt(.24/400 + .2436/400) = 0.0347707; d = 0.02; 90 % CI 0.02 +- 1.6449*se
  const t = S.tostProportions({ n: 400, p: 0.40 }, { n: 400, p: 0.42 }, { margin: 0.1 });
  near(t.se, 0.0347707, 1e-6);
  near(t.ci[0], 0.02 - 1.6448536 * 0.0347707, 1e-6);
  assert.equal(t.pass, true);
  near(t.pUpper, S.normalCdf((0.02 - 0.1) / t.se), 1e-12);
  const f = S.tostProportions({ n: 100, p: 0.40 }, { n: 100, p: 0.50 }, { margin: 0.1 });
  assert.equal(f.pass, false); assert.equal(f.inside, true);
});

test("stats: TOST for a ratio of means (log scale, delta method), known value", () => {
  const a = [10, 12, 8, 11, 9, 10, 13, 7, 10, 10], b = a.map((x) => x * 1.05);
  const t = S.tostRatio(a, b, { lo: 0.8, hi: 1.2 });
  near(t.ratio, 1.05, 1e-12);
  const cv = Math.sqrt(S.variance(a)) / S.mean(a);
  near(t.se, Math.sqrt(2) * cv / Math.sqrt(10), 1e-12);
  assert.equal(t.inside, true);
});

test("stats: analytic TOST power, DESIGN 3.6.3 figures (about 80 % at 400 per arm, p 0.4, +-10 pp)", () => {
  near(S.tostPowerProportions({ pA: 0.4, nA: 400 }), 0.7857, 5e-4);
  near(S.tostPowerProportions({ pA: 0.4, nA: 400, margin: 0.1, pB: 0.5 }), 0.0500, 0.01); // at the margin: about alpha
  near(S.tostPowerRatio({ cvA: 1.6, nA: 400 }), 0.115, 2e-3); // power_sim.py: P2 at CV 1.6 fails ~9 in 10 at N = 400
  const n = S.nForPowerProportions({ p: 0.4, target: 0.9, step: 10 });
  assert.ok(n > 400 && n < 700, `n ${n}`);
});

test("stats: two-stage rule tops up only a metric whose point estimate is inside the margin", () => {
  const r = S.rng(5);
  const mk = (n, p, d) => Array.from({ length: n }, () => ({ attack: true, dmgEnemy: r() < p ? d * (0.5 + r()) : 0, family: "parabolic", item: "1", thinkSec: 3 + r() }));
  const A = mk(300, 0.4, 40), B = mk(120, 0.4, 40);
  const res = S.o2TwoStage(A, B, () => mk(60, 0.4, 40), { B: 200, seed: 3, metrics: ["P1"] });
  assert.equal(res.stage1.P1.inside, true);
  if (!res.stage1.P1.pass) { assert.equal(res.toppedUp, true); assert.ok(res.stage2.P1); }
  const far = S.o2TwoStage(A, mk(300, 0.05, 40), () => mk(150, 0.05, 40), { B: 200, seed: 3, metrics: ["P1"] });
  assert.equal(far.stage1.P1.inside, false); assert.equal(far.toppedUp, false); assert.equal(far.pass.P1, false);
});

// ---------------------------------------------------------------- distributions
test("stats: TVD, known value, and its bootstrap CI", () => {
  near(S.tvd({ a: 5, b: 5 }, { a: 2, b: 8 }), 0.3, 1e-12);
  near(S.tvd(["x", "x", "y"], ["x", "y", "y"]), 1 / 3, 1e-12);
  const r = S.rng(9), A = Array.from({ length: 800 }, () => (r() < 0.5 ? "p" : "f")), B = Array.from({ length: 800 }, () => (r() < 0.5 ? "p" : "f"));
  const t = S.tvdBootstrap(A, B, { B: 400, seed: 1 });
  assert.ok(t.lo >= 0 && t.lo < t.hi && t.hi < 0.12, JSON.stringify(t)); // the bootstrap of a TVD is biased upward: lo may sit above est
});

test("stats: Kolmogorov-Smirnov, known values", () => {
  assert.equal(S.ksTest([1, 2, 3], [4, 5, 6]).d, 1);
  const k = S.ksTest([0.61, 0.29, 0.06, 0.59, -1.73, -0.74, 0.51, -0.56, 0.39, 1.64, 0.05, -0.06, 0.64, -0.82, 0.37, 1.77, 1.09, -1.28, 2.36, 1.31, 1.05, -0.32, -0.4, 1.06, -2.47],
    [2.2, 1.66, 1.38, 0.2, 0.36, 0, 0.96, 1.56, 0.44, 1.5, -0.3, 0.66, 2.31, 3.29, -0.27, -0.37, 0.38, 0.7, 0.52, -0.71]);
  near(k.d, 0.23, 1e-12); // scipy.stats.ks_2samp: statistic 0.23
  near(k.p, 0.5319, 0.03, "p (scipy asymp 0.5319; Stephens' correction here)");
});

test("stats: Mann-Whitney U, known values (scipy asymptotic, continuity corrected)", () => {
  const m = S.mannWhitney([1, 2, 3, 4, 5], [6, 7, 8, 9, 10]);
  assert.equal(m.u, 0); near(m.p, 0.01219, 1e-4);
  const t = S.mannWhitney([1, 2, 2, 3], [2, 3, 3, 4]);
  assert.equal(t.u, 3); // ties: average ranks (scipy U = 3.0)
  near(t.p, 0.17203, 1e-4);
});

test("stats: chi-square of independence, known value", () => {
  const c = S.chiSquare([[10, 20, 30], [20, 20, 10]]);
  near(c.x2, 12.527778, 1e-5); assert.equal(c.df, 2); near(c.p, 0.0019038, 1e-6); // scipy chi2_contingency(correction=False)
  const l = S.chiSquare(["a", "a", "b"], ["b", "b", "c"]);
  assert.equal(l.df, 2);
});

test("stats: one-sided ordering tests", () => {
  const o = S.orderingProportions({ n: 1000, k: 420 }, { n: 1000, k: 460 });
  near(o.z, 0.04 / Math.sqrt(0.44 * 0.56 * 2 / 1000), 1e-9); assert.ok(o.p < 0.05);
  const m = S.orderingMeans([1, 2, 3, 4, 5], [6, 7, 8, 9, 10]);
  assert.ok(m.p < 1e-6 && m.d === 5);
});

// ---------------------------------------------------------------- A/A and the simulated power
test("stats: the A/A function on synthetic data with known variance reproduces the analytic TOST power within 3 pp", () => {
  // P1: 1600 Bernoulli(0.4) attack turns; disjoint halves of 800: analytic power at 800 per arm, single stage
  const r = S.rng(20261206);
  const rows = Array.from({ length: 1600 }, () => ({ attack: true, dmgEnemy: r() < 0.4 ? 30 : 0, family: "parabolic", item: "1", thinkSec: 3 }));
  const aa = S.aaCheck(rows, { splits: 1500, seed: 1, metrics: ["P1"], twoStage: false });
  const an = S.tostPowerProportions({ pA: 0.4, nA: 800 });
  near(aa.pass.P1, an, 0.03, "P1 A/A vs analytic");
  // P2 (Round 4: damage per HITTING attack turn): hits with known CV 0.6; halves of 300 hits each, single stage
  const r2 = S.rng(77), k = 1 / 0.36;
  const gamma = () => { // Marsaglia-Tsang gamma(k, 1) for k >= 1
    const d = k - 1 / 3, c = 1 / Math.sqrt(9 * d);
    for (;;) { let x, v; do { x = r2.normal(); v = 1 + c * x; } while (v <= 0); v = v * v * v; const u = r2(); if (Math.log(u) < 0.5 * x * x + d - d * v + d * Math.log(v)) return d * v; }
  };
  const hits = Array.from({ length: 600 }, () => ({ attack: true, dmgEnemy: (35 / k) * gamma(), family: "parabolic", item: "1", thinkSec: 3 }));
  const aa2 = S.aaCheck(hits, { splits: 1500, seed: 2, metrics: ["P2"], twoStage: false });
  const an2 = S.tostPowerRatio({ cvA: 0.6, nA: 300 });
  near(aa2.pass.P2, an2, 0.03, "P2 A/A vs analytic");
});

test("stats: simulatePower runs the whole two-stage O2 procedure from a measured sample and picks N", () => {
  const r = S.rng(4);
  const rows = Array.from({ length: 600 }, () => ({ attack: true, dmgEnemy: r() < 0.45 ? 20 + 30 * r() : 0, family: r() < 0.7 ? "parabolic" : "fuse", item: r() < 0.7 ? "1" : "2", thinkSec: 2 + 3 * r() }));
  const sim = S.simulatePower(rows, { ns: [100, 400], runs: 40, seed: 9, nBoot: 150 });
  assert.equal(sim.table.length, 2);
  assert.ok(sim.table[1].pass.P1 >= sim.table[0].pass.P1);
  assert.ok(sim.table[1].pass.P1 > 0.8, JSON.stringify(sim.table));
  const again = S.simulatePower(rows, { ns: [100, 400], runs: 40, seed: 9, nBoot: 150 });
  assert.deepEqual(again, sim, "repeatable from the seed");
  const aa = S.aaCheck(rows, { splits: 30, seed: 3, nBoot: 150, strata: (x) => x.family });
  assert.ok(aa.pass.P1 >= 0 && aa.bundle <= Math.min(...Object.values(aa.pass)));
});

// ---------------------------------------------------------------- roster documents
test("roster: AI team entries, canonical teams object, test-only ini keys, invented names only", () => {
  const t = M.aiTeam({ level: 3, seed: 917253, worms: 4, side: 1, persona: "fremen", name: "House Varkesh", owner: "ST:dbba0" });
  assert.deepEqual(Object.keys(t), ["level", "name", "owner", "persona", "seed", "side", "worms"]);
  assert.throws(() => M.aiTeam({ level: 7 }), /1..6/);
  assert.throws(() => M.aiTeam({ level: 3, seed: 1 << 24 }), /2\^24/);
  assert.throws(() => M.aiTeam({ level: 3, name: "House Atreides" }), /canonical/);
  assert.throws(() => M.aiTeam({ level: 3, name: "Thufir" }), /canonical/);
  assert.equal(M.checkName(M.inventName(5)), null);
  assert.notEqual(M.inventName(5), M.inventName(6));
  const doc = M.rosterDoc({ ai: [t, { level: 6, seed: 55120, side: 2 }], sides: [["ST:dbba0"], ["ST:dbba1"]], max: 8, takeover: { on: true }, humans: 2 });
  assert.equal(doc.format, "melange-rules-1");
  assert.deepEqual(Object.keys(doc.teams), ["ai", "max", "sides", "takeover"]);
  assert.deepEqual(doc.teams.takeover, { afkTurns: 2, level: 3, on: true });
  assert.throws(() => M.rosterTeams({ ai: [t, t, t], humans: 2 }), /too_many_teams/);
  assert.equal(M.rosterTeams({}).ai, undefined, "no roster: no ai key (0.20 hash unchanged)");
  assert.deepEqual(M.cpuTestIni({ stockRoster: true, rosterOnly: true }), ["Testing.Enabled=1", "CpuTest.StockRoster=1", "CpuTest.RosterOnly=1"]);
  assert.deepEqual(M.cpuTestIni({}), []);
  const duel = M.duelDoc({ level: 2 });
  assert.equal(duel.teams.ai.length, 2); assert.deepEqual(duel.teams.ai.map((x) => x.side), [1, 2]);
});

test("guards: presets and the max-turns guard", () => {
  assert.match(M.GUARDS.decided, /matchStarted/);
  assert.match(M.GUARDS.water(90), /allowWater=90/);
  const g = new M.MaxTurns(3);
  assert.equal(g.done(1), false); assert.equal(g.done(3), true); assert.equal(g.done(2), true);
});

// ---------------------------------------------------------------- collectors (a real 0.20 Melange.log)
const LOG020 = fs.readFileSync(`${HERE}/fixtures/census/melange-0.20-B.log`, "utf8");
test("census: a 0.20 Melange.log gives the version, modules, installed lines and the AI tags (none of the 0.21 ones)", () => {
  const c = M.hookCensus(LOG020);
  assert.equal(c.version, "0.20.0");
  assert.equal(c.modules.Wormsign, "installed");
  assert.ok(Object.keys(c.modules).length > 30);
  assert.ok(c.installed.controls[0].startsWith("installed: mid hooks at 00505990"));
  assert.ok(c.installed.w32 && c.tags.w32.setup.some((s) => /^trace on/.test(s)));
  assert.ok(c.tags.w32.count > c.tags.w32.setup.length, "per-turn trace lines are counted, not listed");
  for (const t of ["cpu", "pilot", "t8", "aitrace"]) assert.equal(c.tags[t].count, 0, t);
  const d = M.diffCensus(c, c); assert.equal(d.same, true);
  const c2 = M.hookCensus(LOG020 + "13:59:00.000 [+ 1.0] [1] INFO  [pilot] installed: posters 0x5056b0\n");
  const d2 = M.diffCensus(c, c2); assert.equal(d2.same, false); assert.ok(d2.added["installed:pilot"]);
});

test("address space: the 0.20 startup line, a low WARN and an out of memory ERROR", () => {
  const a = M.addressSpace(LOG020);
  assert.equal(a.samples.length, 1);
  assert.deepEqual([a.first.free, a.first.largest, a.first.used], [1290, 368, 757]);
  assert.match(a.first.laa, /not large-address-aware/);
  const b = M.addressSpace(LOG020 + "14:00:00.000 [+ 1] [1] WARN  address space low: 600 MB free, largest block 84 MB (WormsMayhem.exe is a 2 GB process)\n14:00:01.000 [+ 1] [1] ERROR events: out of memory in a frame subscriber\n");
  assert.equal(b.minLargest, 84); assert.equal(b.low, 1); assert.equal(b.oom, 1);
});

// ---------------------------------------------------------------- Wormsign helper
test("wormsign: recordings move under a lock into the evidence folder with an index, counted against matches", () => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-wsr-")).replace(/\\/g, "/");
  const cfg = { testenv: `${root}/testenv`, state: `${root}/state` };
  const rd = M.replaysDir(cfg, "W");
  fs.mkdirSync(rd, { recursive: true });
  fs.writeFileSync(`${rd}/old.wsr`, "old");
  const before = M.listRecordings(cfg, "W");
  fs.writeFileSync(`${rd}/wsr-1.wsr`, "match one");
  const t1 = M.takeRecordings(cfg, { inst: "W", lease: "L-1", before, match: "m1", setup: "s1" });
  assert.deepEqual(t1.moved.map((m) => m.file), ["wsr-1.wsr"]);
  assert.ok(fs.existsSync(`${rd}/old.wsr`) && !fs.existsSync(`${rd}/wsr-1.wsr`));
  fs.writeFileSync(`${rd}/wsr-1.wsr`, "match two, same name");
  const t2 = M.takeRecordings(cfg, { inst: "W", lease: "L-1", before: M.listRecordings(cfg, "nope"), match: "m2", setup: "s2" });
  assert.equal(t2.moved.filter((m) => m.file.startsWith("wsr-1")).length, 1);
  const idx = JSON.parse(fs.readFileSync(t2.index, "utf8"));
  assert.equal(idx.length, 3); // old.wsr was not in the empty 'before' of the second call: moved too
  assert.deepEqual(M.countRecordings(idx, ["m1", "m2", "m3"]).missing, ["m3"]);
  assert.ok(M.recordingIni().includes("Wormsign.KeepMatches=100000"));
  const d1 = M.folderDigest(`${root}/state`), d2 = M.folderDigest(`${root}/state`);
  assert.equal(d1.digest, d2.digest); assert.equal(d1.files, 4);
});

// ---------------------------------------------------------------- aiwatch v2
test("aiwatch: FIELDS cover DESIGN 3.6.3; validateRow wants a value or a reason for every field", () => {
  for (const f of ["setup", "turn", "team", "level", "persona", "who", "simT0", "thinkSec", "actions", "walk", "jumps", "backflips", "fallsDamage", "rope", "jetpack", "parachute", "teleport", "cratesPicked", "cratesInReach", "item", "family", "fuse", "bounce", "target", "impact", "missDist", "dmgEnemy", "dmgAlly", "dmgSelf", "kills", "drowned", "retreat", "skip", "surrender", "utility", "endReason", "snapshot"]) assert.ok(A.FIELDS.includes(f), f);
  const v = A.validateRow({ turn: 1 });
  assert.equal(v.ok, false); assert.ok(v.missing.includes("snapshot"));
  assert.ok(A.aiwatchLua({ setup: "s1", teams: { 2: { level: 3 } } }).includes('["setup"] = "s1"'));
  assert.equal(A.readRows(['{"cat":"mod","msg":"aiwatch2 {\\"turn\\":3}"}', "x [mod] va-aiwatch: aiwatch2 {\"turn\":4}", "noise"]).map((r) => r.turn).join(), "3,4");
});

function findLua() {
  for (const p of [process.env.LUA54, "C:/Users/Jamin/Desktop/bs12-tools/lua.exe", "lua54", "lua"].filter(Boolean)) {
    const r = spawnSync(p, ["-v"], { encoding: "utf8" });
    if (r.status === 0 && /Lua 5\.4/.test(r.stdout + r.stderr)) return p;
  }
  return null;
}
const LUA = findLua();
test("aiwatch: the generated mod in a scripted game writes valid rows (with and without entities)", { skip: !LUA && "no Lua 5.4 interpreter (set LUA54)" }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "pt-aw-"));
  for (const ent of ["1", "0"]) {
    const f = `${dir}/init-${ent}.lua`;
    fs.writeFileSync(f, A.aiwatchLua({ setup: "s1", teams: { 1: { level: 3 } } }));
    const r = spawnSync(LUA, [`${HERE}/fixtures/aiwatch/mock.lua`, f, ent], { encoding: "utf8" });
    assert.equal(r.status, 0, r.stderr);
    const rows = A.readRows(r.stdout.split(/\r?\n/));
    assert.equal(rows.length, 2, "the two AI turns (the human turn is not recorded)");
    for (const row of rows) { const v = A.validateRow(row); assert.ok(v.ok, JSON.stringify(v)); }
    const [t2, t3] = rows;
    assert.equal(t2.turn, 2); assert.equal(t2.level, 3); assert.equal(t2.attack, true); assert.equal(t2.family, "parabolic");
    assert.equal(t2.dmgEnemy, 45); assert.equal(t2.jumps, 1); assert.equal(t2.retreat, true); assert.equal(t2.endReason, "fired");
    // thinkSec runs from the turn start (index change, 5 intro frames = 0.1 s before play) to the first action
    near(t2.introSec, 0.1, 1e-9); near(t2.thinkSec, 3.1, 1e-9); assert.equal(t2.simT0, 460); assert.equal(t2.simTurn0, 360); assert.equal(t2.match, 1);
    assert.equal(t3.skip, true); assert.equal(t3.utility, true); assert.equal(t3.attack, false); assert.equal(t3.endReason, "skip");
    if (ent === "1") { assert.equal(t2.snapshot.wind, 0.25); assert.equal(t2.cratesInReach, 1); near(t2.missDist, 10.2, 0.05); }
    else { assert.equal(t2.cratesInReach, null); assert.match(t2.nulls.cratesInReach, /entities/); assert.match(t2.snapshot.nulls.wind, /wind/); }
  }
});

// ---------------------------------------------------------------- turns: AI turns and [cpu] lines
test("turns: [cpu] lines are read leniently; absent lines leave the fields null", () => {
  const lines = [
    "12:00:00.000 [+ 1] [1] INFO  [cpu] team 2 enter fallback level 3 owner ST:dbba1 (dead turn)",
    "12:00:09.000 [+ 1] [1] INFO  [cpu] team=2 taken=1 owner=ST:dbba0",
    "12:00:10.000 [+ 1] [1] INFO  [cpu] team 2 exit fallback (PilotAlive)",
    "12:00:11.000 [+ 1] [1] INFO  [teams] noise",
  ];
  const c = T.cpuLines(lines);
  assert.equal(c.length, 3);
  assert.deepEqual([c[0].team, c[0].level, c[0].owner, c[0].fallback, c[0].event], [2, 3, "ST:dbba1", true, "enter"]);
  assert.equal(c[1].taken, true); assert.equal(c[2].fallback, false);
  assert.deepEqual(T.cpuFacts(lines, 2), { owner: "ST:dbba0", level: 3, fallback: false, taken: true, lines: 3 });
  assert.deepEqual(T.cpuFacts([], 2), { owner: null, level: null, fallback: null, taken: null, lines: 0 });
});

function mkAi(inst, st) {
  let seq = 1;
  return { inst, probe: () => ({ v: 1, seq: seq++, scene: "match", online: true, match: { tick: 0, turn: st.turn, team: st.team, worm: 0, phase: "play", localTurn: !!st.localTurn, ai: !!st.ai, aiLocal: !!st.aiLocal, cpu: st.cpu ?? null } }), log: () => st.log || [], sleep: async () => {} };
}
test("turns: waitTurn reports an AI turn as localTurn on the machine that plays it, with its [cpu] facts", async () => {
  const A1 = mkAi("A", { turn: 3, team: 2, ai: true, aiLocal: false });
  const B1 = mkAi("B", { turn: 3, team: 2, ai: true, aiLocal: true, cpu: { level: 3 }, log: ["x [cpu] team 2 owner ST:dbba1"] });
  const r = await T.waitTurn([A1, B1], { sec: 1 });
  assert.equal(r.ok, true); assert.equal(r.local, "B"); assert.equal(r.localTurn, true); assert.equal(r.ai, true);
  assert.equal(r.level, 3); assert.equal(r.owner, "ST:dbba1"); assert.equal(r.fallback, null); assert.equal(r.taken, null);
  const x = await T.waitTurn([A1, B1], { sec: 0, ai: "exclude" });
  assert.equal(x.ok, false); assert.match(x.why, /human turn/);
  const H = mkAi("A", { turn: 4, team: 0, localTurn: true });
  assert.equal((await T.waitTurn([H], { sec: 0, ai: "only" })).ok, false);
  assert.equal((await T.waitTurn([H], { sec: 0 })).ai, false);
});

// ---------------------------------------------------------------- the bench runner (pure parts)
test("bench: the done-list resumes (done set-ups skipped, aborted ones retried up to the limit, lease timeouts not counted)", async () => {
  const B = await import("../scenarios/mentat-bench.mjs");
  const setups = [{ id: "s1" }, { id: "s2" }, { id: "s3" }];
  const done = [{ setup: "s1", status: "done" }, { setup: "s2", status: "aborted" }, { setup: "s3", status: "lease-timeout" }];
  assert.deepEqual(B.pending(setups, done, 2).map((s) => s.id), ["s2", "s3"]);
  assert.deepEqual(B.pending(setups, [...done, { setup: "s2", status: "aborted" }, { setup: "s2", status: "aborted" }], 2).map((s) => s.id), ["s3"]);
  const f = B.frameStats(["a [auto] status: fps=58.2 frame=10 focused=0 |", "b [auto] status: fps=30.0 frame=20 focused=1 |", "c"]);
  assert.deepEqual([f.samples, f.min, f.max], [2, 30, 58.2]);
  assert.equal(B.STARTERS["quick-aiprobe"].ini({ levels: [0, 3, 3, 3] }).join(), "AiProbe.Enabled=1,AiProbe.Skill1=0,AiProbe.Skill2=3,AiProbe.Skill3=3,AiProbe.Skill4=3");
  const ap = B.STARTERS["quick-aiprobe"].applied({ levels: [3, 3] });
  assert.equal(ap.map, null); assert.match(ap.nulls.map, /core-inject/);
});
