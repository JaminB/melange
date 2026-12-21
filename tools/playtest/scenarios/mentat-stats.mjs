// mentat-stats.mjs: the statistics of the Mentat calibration (DESIGN 3.6.3, OWNER-DECISIONS Round 4), re-exported by
// mentat-lib.mjs. Pure functions over plain arrays; every random step takes a seeded generator (rng(seed)), so a run can
// be repeated from its recorded seed. No dependencies.
//
//   basics        rng, normalCdf, normalQuantile, chi2Sf, ksSf, mean, variance, median, quantile
//   estimates     proportion (Wilson + bootstrap CI), meanCi (bootstrap CI), bootstrapCi, stratifiedBootstrap
//   equivalence   tostProportions (difference, margin in absolute units), tostRatio (ratio of means, log scale),
//                 tostPowerProportions / tostPowerRatio (analytic, normal approximation)
//   distributions tvd + tvdBootstrap, ksTest, mannWhitney, chiSquare (contingency), orderingProportions /
//                 orderingMeans (one-sided)
//   procedure     o2Metrics (P1 hit rate, P2 damage per hitting attack turn, P3 weapon mix, P4 think time), o2 (one
//                 stage), o2TwoStage (DESIGN 3.6.3 two-stage rule), simulatePower (the whole procedure from a measured
//                 sample), aaCheck (O2 on two disjoint halves of one arm), stratify
//
// Round 4 (binding): P1 = hit rate on attack turns, +-10 pp; P2 = enemy damage per HITTING attack turn, +-20 % (ratio of
// means), as separate primary metrics. Attack turn = a weapon was fired or used. A hitting attack turn = an attack turn
// that damaged at least one enemy.

// ---------------------------------------------------------------- basics
/** Seeded uniform generator in [0, 1) (mulberry32). Same seed, same stream. */
export function rng(seed = 1) {
  let a = (Number(seed) >>> 0) || 0x9e3779b9;
  const f = () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
  f.int = (n) => Math.floor(f() * n);
  f.normal = () => { let u = 0; while (u === 0) u = f(); return Math.sqrt(-2 * Math.log(u)) * Math.cos(2 * Math.PI * f()); };
  f.seed = seed;
  return f;
}

/** Standard normal CDF (Abramowitz-Stegun 7.1.26 on erf would be 1e-7; this uses the W. J. Cody style erfc series via a
 *  high-precision rational approximation, |error| < 1e-12 in practice for |x| < 8). */
export function normalCdf(x) {
  if (!Number.isFinite(x)) return x > 0 ? 1 : 0;
  // erfc by continued fraction for large |x|, series for small
  const z = Math.abs(x) / Math.SQRT2;
  let erfcz;
  if (z < 2.5) {
    // erf series
    let sum = z, term = z, n = 0;
    do { n++; term *= -z * z / n; sum += term / (2 * n + 1); } while (Math.abs(term / (2 * n + 1)) > 1e-17 * Math.abs(sum) && n < 200);
    erfcz = 1 - (2 / Math.sqrt(Math.PI)) * sum;
  } else {
    // continued fraction (Lentz) for erfc
    let f = z, C = z, D = 0;
    const tiny = 1e-300;
    for (let i = 1; i < 300; i++) {
      const an = i / 2;
      D = z + an * D; D = D === 0 ? tiny : D; D = 1 / D;
      C = z + an / C; C = C === 0 ? tiny : C;
      const delta = C * D;
      f *= delta;
      if (Math.abs(delta - 1) < 1e-16) break;
    }
    erfcz = Math.exp(-z * z) / (f * Math.sqrt(Math.PI));
  }
  return x >= 0 ? 1 - erfcz / 2 : erfcz / 2;
}

/** Inverse of normalCdf (Acklam's algorithm with one Newton step; |error| < 1e-12). */
export function normalQuantile(p) {
  if (!(p > 0 && p < 1)) return p === 0 ? -Infinity : p === 1 ? Infinity : NaN;
  const a = [-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00];
  const b = [-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01];
  const c = [-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00];
  const d = [7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00];
  const pl = 0.02425;
  let x;
  if (p < pl) { const q = Math.sqrt(-2 * Math.log(p)); x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1); }
  else if (p <= 1 - pl) { const q = p - 0.5, r = q * q; x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q / (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1); }
  else { const q = Math.sqrt(-2 * Math.log(1 - p)); x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1); }
  const e = normalCdf(x) - p;
  const u = e * Math.sqrt(2 * Math.PI) * Math.exp(x * x / 2);
  return x - u / (1 + x * u / 2);
}

function lnGamma(x) {
  const g = [76.18009172947146, -86.50532032941677, 24.01409824083091, -1.231739572450155, 0.1208650973866179e-2, -0.5395239384953e-5];
  let y = x, tmp = x + 5.5;
  tmp -= (x + 0.5) * Math.log(tmp);
  let ser = 1.000000000190015;
  for (const c of g) ser += c / ++y;
  return -tmp + Math.log(2.5066282746310005 * ser / x);
}
/** Regularized upper incomplete gamma Q(a, x). */
export function gammaQ(a, x) {
  if (x <= 0) return 1;
  if (x < a + 1) {
    let sum = 1 / a, del = sum, ap = a;
    for (let n = 0; n < 1000; n++) { ap++; del *= x / ap; sum += del; if (Math.abs(del) < Math.abs(sum) * 1e-15) break; }
    return 1 - sum * Math.exp(-x + a * Math.log(x) - lnGamma(a));
  }
  let b = x + 1 - a, c = 1 / 1e-300, d = 1 / b, h = d;
  for (let i = 1; i < 1000; i++) {
    const an = -i * (i - a); b += 2;
    d = an * d + b; if (Math.abs(d) < 1e-300) d = 1e-300;
    c = b + an / c; if (Math.abs(c) < 1e-300) c = 1e-300;
    d = 1 / d; const del = d * c; h *= del;
    if (Math.abs(del - 1) < 1e-15) break;
  }
  return Math.exp(-x + a * Math.log(x) - lnGamma(a)) * h;
}
/** Chi-square survival function P(X >= x) with df degrees of freedom. */
export const chi2Sf = (x, df) => gammaQ(df / 2, x / 2);

/** Kolmogorov distribution survival Q_KS(lambda) = 2 sum (-1)^(k-1) exp(-2 k^2 lambda^2). */
export function ksSf(lambda) {
  if (lambda < 0.2) return 1;
  let s = 0;
  for (let k = 1; k < 200; k++) { const t = 2 * (k % 2 ? 1 : -1) * Math.exp(-2 * k * k * lambda * lambda); s += t; if (Math.abs(t) < 1e-16) break; }
  return Math.min(1, Math.max(0, s));
}

export const sum = (xs) => xs.reduce((a, b) => a + b, 0);
export const mean = (xs) => (xs.length ? sum(xs) / xs.length : NaN);
export function variance(xs) { // sample variance (n - 1)
  const n = xs.length; if (n < 2) return NaN;
  const m = mean(xs); let s = 0; for (const x of xs) s += (x - m) * (x - m); return s / (n - 1);
}
/** Quantile with linear interpolation (type 7, as R and numpy's default). */
export function quantile(xs, q) {
  if (!xs.length) return NaN;
  const s = [...xs].sort((a, b) => a - b);
  const h = (s.length - 1) * q, lo = Math.floor(h), hi = Math.ceil(h);
  return s[lo] + (h - lo) * (s[hi] - s[lo]);
}
export const median = (xs) => quantile(xs, 0.5);

// ---------------------------------------------------------------- resampling
/** A bootstrap resample (same size, with replacement). */
export function resample(xs, r) { const n = xs.length, o = new Array(n); for (let i = 0; i < n; i++) o[i] = xs[r.int(n)]; return o; }
/** Percentile bootstrap CI of stat(xs) at level `level` (0.90 = 5th..95th). Returns {est, lo, hi, se, B, seed}. */
export function bootstrapCi(xs, stat, { B = 2000, level = 0.9, seed = 1 } = {}) {
  const r = rng(seed), vals = new Array(B);
  for (let b = 0; b < B; b++) vals[b] = stat(resample(xs, r));
  const a = (1 - level) / 2;
  const ok = vals.filter(Number.isFinite);
  return { est: stat(xs), lo: quantile(ok, a), hi: quantile(ok, 1 - a), se: Math.sqrt(variance(ok)), B, seed };
}
/** Bootstrap that resamples within strata (key(record) -> stratum id), so every resample keeps the set-up mix. */
export function stratifiedBootstrap(records, key, stat, { B = 2000, level = 0.9, seed = 1 } = {}) {
  const groups = Object.values(stratify(records, key));
  const r = rng(seed), vals = new Array(B);
  for (let b = 0; b < B; b++) vals[b] = stat(groups.flatMap((g) => resample(g, r)));
  const a = (1 - level) / 2;
  const ok = vals.filter(Number.isFinite);
  return { est: stat(records), lo: quantile(ok, a), hi: quantile(ok, 1 - a), se: Math.sqrt(variance(ok)), B, seed, strata: groups.length };
}
/** {stratum: [records]} (stratification by set-up, or any key). */
export function stratify(records, key) {
  const k = typeof key === "function" ? key : (x) => x[key];
  const o = {};
  for (const x of records) (o[k(x)] ??= []).push(x);
  return o;
}
/** Per-stratum estimates and their size-weighted combination: {strata: {id: {n, est}}, pooled}. */
export function stratifiedEstimate(records, key, stat) {
  const g = stratify(records, key), out = {};
  let w = 0, s = 0;
  for (const [id, xs] of Object.entries(g)) { const e = stat(xs); out[id] = { n: xs.length, est: e }; if (Number.isFinite(e)) { s += e * xs.length; w += xs.length; } }
  return { strata: out, pooled: w ? s / w : NaN };
}

// ---------------------------------------------------------------- estimates
/** A proportion with the Wilson interval and (when seed is given) a bootstrap interval. xs: booleans or 0/1. */
export function proportion(xs, { level = 0.9, seed = null, B = 2000 } = {}) {
  const n = xs.length, k = xs.filter(Boolean).length, p = n ? k / n : NaN;
  const z = normalQuantile(1 - (1 - level) / 2);
  const den = 1 + z * z / n, centre = (p + z * z / (2 * n)) / den, half = (z / den) * Math.sqrt(p * (1 - p) / n + z * z / (4 * n * n));
  const o = { n, k, p, wilson: [centre - half, centre + half], se: Math.sqrt(p * (1 - p) / n) };
  if (seed !== null) { const b = bootstrapCi(xs.map((x) => (x ? 1 : 0)), mean, { B, level, seed }); o.boot = [b.lo, b.hi]; }
  return o;
}
/** A mean with the normal interval and a bootstrap interval. */
export function meanCi(xs, { level = 0.9, seed = 1, B = 2000 } = {}) {
  const m = mean(xs), se = Math.sqrt(variance(xs) / xs.length), z = normalQuantile(1 - (1 - level) / 2);
  const b = bootstrapCi(xs, mean, { B, level, seed });
  return { n: xs.length, mean: m, sd: Math.sqrt(variance(xs)), se, normal: [m - z * se, m + z * se], boot: [b.lo, b.hi], cv: Math.sqrt(variance(xs)) / m };
}

// ---------------------------------------------------------------- equivalence (TOST)
/**
 * TOST for a difference of proportions, B - A within +-margin (absolute, 0.10 = 10 pp). Normal approximation with the
 * unpooled standard error, as power_sim.py. alpha per side (0.05 -> the 90 % CI lies inside the band).
 * Returns {pass, inside (point estimate inside the band), d, se, ci: [lo, hi], pLower, pUpper, p (max of the two)}.
 */
export function tostProportions(a, b, { margin = 0.1, alpha = 0.05 } = {}) {
  const na = a.n ?? a.length, nb = b.n ?? b.length;
  const pa = a.p ?? a.filter(Boolean).length / na, pb = b.p ?? b.filter(Boolean).length / nb;
  const se = Math.sqrt(pa * (1 - pa) / na + pb * (1 - pb) / nb);
  const d = pb - pa, z = normalQuantile(1 - alpha);
  const pLower = se > 0 ? 1 - normalCdf((d + margin) / se) : (d > -margin ? 0 : 1);
  const pUpper = se > 0 ? normalCdf((d - margin) / se) : (d < margin ? 0 : 1);
  return { pass: d - z * se > -margin && d + z * se < margin, inside: Math.abs(d) <= margin, d, se, ci: [d - z * se, d + z * se], pLower, pUpper, p: Math.max(pLower, pUpper), na, nb, pa, pb };
}
/**
 * TOST for a ratio of means mean(B)/mean(A) within [lo, hi] (0.8, 1.2 for +-20 %), on the log scale with the delta-method
 * standard error se^2 = var(A)/(nA mA^2) + var(B)/(nB mB^2). Returns {pass, inside, ratio, se, ci: [lo, hi] (ratio scale), p}.
 */
export function tostRatio(a, b, { lo = 0.8, hi = 1.2, alpha = 0.05 } = {}) {
  const ma = mean(a), mb = mean(b);
  const se = Math.sqrt(variance(a) / a.length / (ma * ma) + variance(b) / b.length / (mb * mb));
  const d = Math.log(mb / ma), z = normalQuantile(1 - alpha);
  const L = Math.log(lo), H = Math.log(hi);
  const pLower = 1 - normalCdf((d - L) / se), pUpper = normalCdf((d - H) / se);
  return { pass: d - z * se > L && d + z * se < H, inside: d >= L && d <= H, ratio: mb / ma, se, ci: [Math.exp(d - z * se), Math.exp(d + z * se)], pLower, pUpper, p: Math.max(pLower, pUpper), na: a.length, nb: b.length, ma, mb };
}
/** Analytic TOST power for a difference of proportions (normal approximation): P(pass) at the true difference `delta`. */
export function tostPowerProportions({ pA, pB = pA, nA, nB = nA, margin = 0.1, alpha = 0.05 }) {
  const se = Math.sqrt(pA * (1 - pA) / nA + pB * (1 - pB) / nB), z = normalQuantile(1 - alpha), d = pB - pA;
  return Math.max(0, normalCdf((margin - d) / se - z) - normalCdf((-margin - d) / se + z));
}
/** Analytic TOST power for a ratio of means with coefficients of variation cvA, cvB at the true ratio `ratio`. */
export function tostPowerRatio({ cvA, cvB = cvA, nA, nB = nA, lo = 0.8, hi = 1.2, ratio = 1, alpha = 0.05 }) {
  const se = Math.sqrt(cvA * cvA / nA + cvB * cvB / nB), z = normalQuantile(1 - alpha), d = Math.log(ratio);
  return Math.max(0, normalCdf((Math.log(hi) - d) / se - z) - normalCdf((Math.log(lo) - d) / se + z));
}
/** The smallest n per arm (step `step`) with analytic proportion-TOST power >= target, or null up to maxN. */
export function nForPowerProportions({ p, margin = 0.1, alpha = 0.05, target = 0.8, step = 10, maxN = 100000 }) {
  for (let n = step; n <= maxN; n += step) if (tostPowerProportions({ pA: p, nA: n, margin, alpha }) >= target) return n;
  return null;
}

// ---------------------------------------------------------------- distributions
/** Total variation distance between two category samples (arrays of labels) or two {label: count} maps. */
export function tvd(a, b) {
  const ca = Array.isArray(a) ? counts(a) : a, cb = Array.isArray(b) ? counts(b) : b;
  const na = sum(Object.values(ca)), nb = sum(Object.values(cb));
  const keys = new Set([...Object.keys(ca), ...Object.keys(cb)]);
  let s = 0; for (const k of keys) s += Math.abs((ca[k] || 0) / na - (cb[k] || 0) / nb);
  return s / 2;
}
export function counts(xs) { const o = {}; for (const x of xs) o[x] = (o[x] || 0) + 1; return o; }
export function shares(xs) { const c = counts(xs), n = xs.length, o = {}; for (const [k, v] of Object.entries(c)) o[k] = v / n; return o; }
/** TVD with a bootstrap CI (each arm resampled on its own). */
export function tvdBootstrap(a, b, { B = 2000, level = 0.9, seed = 1 } = {}) {
  const r = rng(seed), vals = new Array(B);
  // tvd(resample(a), resample(b)), the same draws, counted on label numbers
  const keys = [...new Set([...a, ...b].map(String))], no = new Map(keys.map((k, i) => [k, i]));
  const ai = Int32Array.from(a, (x) => no.get(String(x))), bi = Int32Array.from(b, (x) => no.get(String(x)));
  const ca = new Int32Array(keys.length), cb = new Int32Array(keys.length);
  for (let i = 0; i < B; i++) {
    ca.fill(0); cb.fill(0);
    for (let k = 0; k < ai.length; k++) ca[ai[r.int(ai.length)]]++;
    for (let k = 0; k < bi.length; k++) cb[bi[r.int(bi.length)]]++;
    let s = 0; for (let k = 0; k < keys.length; k++) s += Math.abs(ca[k] / ai.length - cb[k] / bi.length);
    vals[i] = s / 2;
  }
  const al = (1 - level) / 2;
  return { est: tvd(a, b), lo: quantile(vals, al), hi: quantile(vals, 1 - al), B, seed };
}
/** Two-sample Kolmogorov-Smirnov: {d, p} (asymptotic p with Stephens' small-sample correction). */
export function ksTest(a, b) {
  const x = [...a].sort((p, q) => p - q), y = [...b].sort((p, q) => p - q);
  const n = x.length, m = y.length;
  let i = 0, j = 0, d = 0;
  while (i < n && j < m) {
    const v = Math.min(x[i], y[j]);
    while (i < n && x[i] <= v) i++;
    while (j < m && y[j] <= v) j++;
    d = Math.max(d, Math.abs(i / n - j / m));
  }
  const en = Math.sqrt(n * m / (n + m));
  return { d, p: ksSf((en + 0.12 + 0.11 / en) * d), n, m };
}
/** Mann-Whitney U (two-sided, normal approximation with tie and continuity correction). U is A's statistic. */
export function mannWhitney(a, b) {
  const all = [...a.map((v) => [v, 0]), ...b.map((v) => [v, 1])].sort((p, q) => p[0] - q[0]);
  const N = all.length, n1 = a.length, n2 = b.length;
  const ranks = new Array(N);
  let tie = 0;
  for (let i = 0; i < N;) {
    let j = i; while (j + 1 < N && all[j + 1][0] === all[i][0]) j++;
    const r = (i + j + 2) / 2; for (let k = i; k <= j; k++) ranks[k] = r;
    const t = j - i + 1; tie += t * t * t - t; i = j + 1;
  }
  let r1 = 0; for (let k = 0; k < N; k++) if (all[k][1] === 0) r1 += ranks[k];
  const u1 = r1 - n1 * (n1 + 1) / 2, mu = n1 * n2 / 2;
  const sd = Math.sqrt(n1 * n2 / 12 * ((N + 1) - tie / (N * (N - 1))));
  const z = sd > 0 ? (Math.abs(u1 - mu) - 0.5) / sd : 0;
  return { u: u1, u2: n1 * n2 - u1, z: Math.max(0, z) * Math.sign(u1 - mu || 1), p: Math.min(1, 2 * (1 - normalCdf(Math.max(0, z)))) };
}
/** Chi-square test of independence on a contingency table (rows of counts), or on two label samples (2 x k). */
export function chiSquare(tableOrA, b = null) {
  let table = tableOrA;
  if (b) { const ca = counts(tableOrA), cb = counts(b); const keys = [...new Set([...Object.keys(ca), ...Object.keys(cb)])]; table = [keys.map((k) => ca[k] || 0), keys.map((k) => cb[k] || 0)]; }
  const R = table.length, C = table[0].length;
  const rs = table.map((r) => sum(r)), cs = Array.from({ length: C }, (_, j) => sum(table.map((r) => r[j]))), N = sum(rs);
  let x2 = 0;
  for (let i = 0; i < R; i++) for (let j = 0; j < C; j++) { const e = rs[i] * cs[j] / N; if (e > 0) x2 += (table[i][j] - e) ** 2 / e; }
  const df = (R - 1) * (C - (b ? cs.filter((c) => c === 0).length : 0) - 1);
  return { x2, df, p: chi2Sf(x2, df) };
}
/** One-sided test that proportion B > proportion A (pooled z). Returns {z, p}. */
export function orderingProportions(a, b) {
  const na = a.n ?? a.length, nb = b.n ?? b.length, ka = a.k ?? a.filter(Boolean).length, kb = b.k ?? b.filter(Boolean).length;
  const pa = ka / na, pb = kb / nb, pp = (ka + kb) / (na + nb);
  const se = Math.sqrt(pp * (1 - pp) * (1 / na + 1 / nb));
  const z = se > 0 ? (pb - pa) / se : 0;
  return { z, p: 1 - normalCdf(z), d: pb - pa, se: Math.sqrt(pa * (1 - pa) / na + pb * (1 - pb) / nb) };
}
/** One-sided test that mean B > mean A (Welch z). Returns {z, p, d, se}. */
export function orderingMeans(a, b) {
  const se = Math.sqrt(variance(a) / a.length + variance(b) / b.length), d = mean(b) - mean(a);
  const z = se > 0 ? d / se : 0;
  return { z, p: 1 - normalCdf(z), d, se };
}

// ---------------------------------------------------------------- the O2 procedure
/**
 * Per-turn records -> the arrays the primary metrics need. A record (aiwatch v2 row) has at least: attack (bool), dmgEnemy
 * (number), family (string|null) or item, thinkSec (number|null). Utility turns (utility: true) count in the weapon mix.
 */
export function o2Metrics(rows) {
  const attack = rows.filter((r) => r.attack);
  return {
    hit: attack.map((r) => (r.dmgEnemy || 0) > 0),
    dmgHit: attack.filter((r) => (r.dmgEnemy || 0) > 0).map((r) => r.dmgEnemy),
    mix: rows.filter((r) => r.attack || r.utility).map((r) => String(r.family ?? r.item ?? "unknown")),
    items: rows.filter((r) => r.attack || r.utility).map((r) => String(r.item ?? r.family ?? "unknown")),
    think: rows.map((r) => r.thinkSec).filter((x) => Number.isFinite(x)),
    attackTurns: attack.length,
  };
}
export const DEFAULT_TOLERANCES = {
  p1: { margin: 0.10 },                 // hit rate +-10 pp
  p2: { lo: 0.8, hi: 1.2 },             // damage per hitting attack turn +-20 % (Round 4)
  p3: { tvdMax: 0.15, itemPp: 0.07, itemShare: 0.05 },
  p4: { lo: 0.85, hi: 1.15, ksMax: 0.2 },
};
/**
 * One stage of O2 on stock rows A and Mentat rows B. alpha 0.05 (stage 1) or 0.025 (the top-up re-test): the TOSTs use
 * it per side, the CI-based tests (P3, P4) use a (1 - 2 alpha) interval. Returns {P1, P2, P3, P4} with pass and inside.
 */
export function o2(A, B, { alpha = 0.05, tol = DEFAULT_TOLERANCES, B: nBoot = 1000, seed = 1, metrics = ["P1", "P2", "P3", "P4"] } = {}) {
  const a = o2Metrics(A), b = o2Metrics(B), out = {};
  const level = 1 - 2 * alpha;
  if (metrics.includes("P1")) out.P1 = a.hit.length && b.hit.length ? tostProportions(a.hit, b.hit, { margin: tol.p1.margin, alpha }) : { pass: false, inside: false, why: "no attack turns" };
  if (metrics.includes("P2")) out.P2 = a.dmgHit.length > 1 && b.dmgHit.length > 1 ? tostRatio(a.dmgHit, b.dmgHit, { lo: tol.p2.lo, hi: tol.p2.hi, alpha }) : { pass: false, inside: false, why: "fewer than 2 hitting attack turns" };
  if (metrics.includes("P3")) {
    if (!a.mix.length || !b.mix.length) out.P3 = { pass: false, inside: false, why: "no attack or utility turns" };
    else {
      const t = tvdBootstrap(a.mix, b.mix, { B: nBoot, level, seed });
      const sa = shares(a.items), sb = shares(b.items);
      const big = Object.keys(sa).filter((k) => sa[k] >= tol.p3.itemShare);
      const itemDiffs = Object.fromEntries(big.map((k) => [k, (sb[k] || 0) - sa[k]]));
      const itemsOk = big.every((k) => Math.abs(itemDiffs[k]) <= tol.p3.itemPp);
      out.P3 = { pass: t.hi <= tol.p3.tvdMax && itemsOk, inside: t.est <= tol.p3.tvdMax && itemsOk, tvd: t, itemDiffs, itemsOk };
    }
  }
  if (metrics.includes("P4")) {
    if (a.think.length < 2 || b.think.length < 2) out.P4 = { pass: false, inside: false, why: "no think times" };
    else {
      const r = rng(seed + 7), vals = new Array(nBoot);
      const med = (xs) => { const o = new Float64Array(xs.length); for (let k = 0; k < o.length; k++) o[k] = xs[r.int(o.length)]; o.sort(); const h = (o.length - 1) / 2, lo = Math.floor(h); return o[lo] + (h - lo) * (o[Math.ceil(h)] - o[lo]); }; // median(resample(xs))
      for (let i = 0; i < nBoot; i++) vals[i] = med(b.think) / med(a.think);
      const al = (1 - level) / 2, lo = quantile(vals, al), hi = quantile(vals, 1 - al), est = median(b.think) / median(a.think);
      const ks = ksTest(a.think, b.think);
      out.P4 = { pass: lo >= tol.p4.lo && hi <= tol.p4.hi && ks.d <= tol.p4.ksMax, inside: est >= tol.p4.lo && est <= tol.p4.hi && ks.d <= tol.p4.ksMax, ratio: est, ci: [lo, hi], ks };
    }
  }
  return out;
}
/**
 * DESIGN 3.6.3 two-stage rule: a metric that fails at stage 1 while its point estimate is inside the margin gets one top-up
 * of 50 % more Mentat turns (`topUp`: rows, or a function () => rows) and is re-tested on the pooled sample at alpha 0.025.
 * A point estimate outside the margin is a failure. Returns {pass: {P1..}, stage1, stage2, toppedUp, bundle}.
 */
export function o2TwoStage(A, B, topUp, opt = {}) {
  const s1 = o2(A, B, { ...opt, alpha: opt.alpha ?? 0.05 });
  const res = { stage1: s1, stage2: null, toppedUp: false, pass: {} };
  const need = Object.keys(s1).filter((k) => !s1[k].pass && s1[k].inside);
  for (const k of Object.keys(s1)) res.pass[k] = s1[k].pass;
  if (need.length && topUp) {
    const extra = typeof topUp === "function" ? topUp() : topUp;
    const s2 = o2(A, [...B, ...extra], { ...opt, alpha: 0.025, metrics: need });
    res.stage2 = s2; res.toppedUp = true;
    for (const k of need) res.pass[k] = s2[k].pass;
  }
  res.bundle = Object.values(res.pass).every(Boolean);
  return res;
}
/** Rows of a sample until it holds `nAttack` attack turns (the sample size unit of DESIGN 3.6.3), drawn with replacement. */
export function drawByAttackTurns(rows, nAttack, r) {
  const out = []; let k = 0;
  if (!rows.some((x) => x.attack)) return out;
  while (k < nAttack) { const x = rows[r.int(rows.length)]; out.push(x); if (x.attack) k++; }
  return out;
}
/**
 * The operating characteristics of the whole O2 procedure (two-stage rule included) for a Mentat EQUAL to stock, by
 * simulation from a measured stock sample: each run draws a stock arm and a Mentat arm of `n` attack turns each (and a 50 %
 * top-up) from the sample with replacement. Returns per n: the pass rate of every metric and of the bundle, and `nPick`,
 * the smallest n where every gating metric passes with >= metricTarget and the bundle with >= bundleTarget.
 */
export function simulatePower(rows, { ns = [400, 800, 1600], runs = 200, seed = 1, metrics = ["P1", "P2", "P3", "P4"], gating = metrics, metricTarget = 0.95, bundleTarget = 0.9, tol, nBoot = 300 } = {}) {
  const r = rng(seed), table = [];
  for (const n of ns) {
    const passes = Object.fromEntries(metrics.map((m) => [m, 0])); let bundle = 0;
    for (let i = 0; i < runs; i++) {
      const A = drawByAttackTurns(rows, n, r), B = drawByAttackTurns(rows, n, r);
      const res = o2TwoStage(A, B, () => drawByAttackTurns(rows, Math.ceil(n / 2), r), { metrics, tol: tol || DEFAULT_TOLERANCES, B: nBoot, seed: r.int(1 << 30) });
      for (const m of metrics) if (res.pass[m]) passes[m]++;
      if (gating.every((m) => res.pass[m])) bundle++;
    }
    table.push({ n, runs, pass: Object.fromEntries(metrics.map((m) => [m, passes[m] / runs])), bundle: bundle / runs });
  }
  const pick = table.find((t) => gating.every((m) => t.pass[m] >= metricTarget) && t.bundle >= bundleTarget);
  return { seed, table, nPick: pick ? pick.n : null };
}
/**
 * The A/A check (DESIGN 3.6.3 "Operating characteristics"): split ONE arm's rows into two disjoint random halves, run O2
 * on them, repeat `splits` times; report the pass rate per metric. With twoStage, each half's first `stage1Share` is the
 * stage-1 sample and the rest the top-up (default 2/3, so the top-up is 50 % more). With `strata`, halves are split within
 * each stratum (set-up), so both keep the set-up mix.
 */
export function aaCheck(rows, { splits = 200, seed = 1, metrics = ["P1", "P2", "P3", "P4"], twoStage = true, stage1Share = 2 / 3, strata = null, tol, nBoot = 300 } = {}) {
  const r = rng(seed);
  const passes = Object.fromEntries(metrics.map((m) => [m, 0])); let bundle = 0;
  const groups = strata ? Object.values(stratify(rows, strata)) : [rows];
  for (let s = 0; s < splits; s++) {
    const h1 = [], h2 = [];
    for (const g of groups) {
      const idx = g.map((_, i) => i);
      for (let i = idx.length - 1; i > 0; i--) { const j = r.int(i + 1); [idx[i], idx[j]] = [idx[j], idx[i]]; }
      idx.forEach((ix, k) => (k % 2 ? h2 : h1).push(g[ix]));
    }
    let pass;
    const opt = { metrics, tol: tol || DEFAULT_TOLERANCES, B: nBoot, seed: r.int(1 << 30) };
    if (twoStage) {
      const c1 = Math.round(h1.length * stage1Share), c2 = Math.round(h2.length * stage1Share);
      pass = o2TwoStage(h1.slice(0, c1), h2.slice(0, c2), h2.slice(c2), opt).pass;
    } else {
      const o = o2(h1, h2, opt); pass = Object.fromEntries(metrics.map((m) => [m, o[m].pass]));
    }
    for (const m of metrics) if (pass[m]) passes[m]++;
    if (metrics.every((m) => pass[m])) bundle++;
  }
  return { seed, splits, n: rows.length, twoStage, pass: Object.fromEntries(metrics.map((m) => [m, passes[m] / splits])), bundle: bundle / splits };
}
