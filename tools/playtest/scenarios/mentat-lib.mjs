// mentat-lib.mjs: the shared test library of the Mentat build (harness-ai; DESIGN 3.6.3, 5.1, 6.1). Scenarios of later
// tasks (calib-stock, gt-calib-equiv, gt-offline-bench, gt-net-*, gt-regression) import it.
//
//   roster      aiTeam, rosterTeams, rosterDoc (DESIGN 3.14), cpuTestIni (core-inject's test-only StockRoster /
//               RosterOnly and trace-stock's StockTrace, [CpuTest] + [Testing] Enabled=1), inventName, checkName
//   leases      leaseSolo, leasePair, leaseTrio (--inst A,B,C), leaseQuad (lease-quad.mjs): wait >= 3600 s, a lease
//               timeout comes back as {ok:false, retry:true} ("retry later", never a failure)
//   guards      GUARDS presets (decided outcome, water rise), MaxTurns (the runner-side max-turns guard)
//   collectors  hookCensus (installed-hook and patch-set lines of Melange.log as JSON, for gt-regression),
//               addressSpace (Melange's `address space:` lines per peer), peersAddressSpace
//   wormsign    recordingIni, listRecordings, takeRecordings (move a match's .wsr into the lease evidence folder
//               under a lock, with an index), countRecordings, folderDigest (byte identity of a folder)
//   statistics  everything of mentat-stats.mjs (re-exported)
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { spawn } from "node:child_process";
import { fileURLToPath } from "node:url";

export * from "./mentat-stats.mjs";
export { FIELDS as AIWATCH_FIELDS, writeAiwatch, readRows as aiwatchRows, validateRow as validateAiwatchRow, toStatRows } from "./aiwatch.mjs";

export const HERE = path.dirname(fileURLToPath(import.meta.url)).replace(/\\/g, "/");
export const PT_HOME = path.resolve(HERE, "..").replace(/\\/g, "/");
export const PT = `${PT_HOME}/pt.mjs`;
const lib = async (n) => import("file:///" + `${PT_HOME}/lib/${n}.mjs`);

// ================================================================ roster documents (DESIGN 3.14)
/**
 * Canonical names that must never name a worm or a team (trademark rule, OWNER-DECISIONS Round 3: invented Dune-style
 * names only). A short guard list; mentat-scaffold carries the long one. Persona LABELS may use faction terms (Round 4),
 * so faction words are not here.
 */
export const DENY_NAMES = ["atreides", "harkonnen", "corrino", "paul", "leto", "jessica", "thufir", "hawat", "piter", "feyd",
  "rabban", "gurney", "halleck", "duncan", "idaho", "stilgar", "chani", "liet", "kynes", "yueh", "shaddam", "irulan", "alia",
  "muad'dib", "muaddib", "usul", "fenring", "nefud", "vladimir", "mohiam", "jamis", "harah", "leto ii", "ghanima", "farad'n",
  "wensicia", "hasimir", "margot", "tuek", "esmar", "otheym", "korba", "bijaz", "scytale", "edric", "hayt", "siona", "moneo",
  "miles teg", "odrade", "murbella", "darwi", "lingar", "sheeana", "hwi noree", "ix"];
/** null when the name is fine, else why not. */
export function checkName(name) {
  const s = String(name || "").trim();
  if (!s) return "empty";
  if (s.length > 32) return "longer than 32";
  const words = s.toLowerCase().split(/[\s\-]+/);
  for (const d of DENY_NAMES) if (d.includes(" ") ? s.toLowerCase().includes(d) : words.includes(d)) return `canonical name '${d}'`;
  return null;
}
const SYL = ["var", "kesh", "mor", "vane", "zan", "dral", "oth", "ren", "sel", "quor", "tam", "ash", "bel", "ith", "kar", "lun", "nev", "orr", "pha", "ryx", "sav", "tor", "ul", "vex"];
/** An invented house name from a seed ("House Varkesh"-style), never a deny-list word. */
export function inventName(seed, { prefix = "House " } = {}) {
  let s = (Number(seed) >>> 0) || 1;
  for (let k = 0; k < 50; k++) {
    s = (Math.imul(s, 1103515245) + 12345) >>> 0;
    const a = SYL[s % SYL.length], b = SYL[(s >>> 8) % SYL.length];
    const n = prefix + (a + b).charAt(0).toUpperCase() + (a + b).slice(1);
    if (!checkName(n)) return n;
  }
  return `${prefix}Unnamed${seed}`;
}
/**
 * One `teams.ai[]` entry (DESIGN 3.14). level 1..6 (6 = God), seed below 2^24, worms 1..8, side 1..4 (absent = a new
 * side), owner a lobby member key (offline: absent = local), persona from the brain mod's aiCatalog, brain default "mentat".
 */
export function aiTeam({ name, owner, level, persona = "neutral", seed, worms = 4, side, brain } = {}) {
  if (!Number.isInteger(level) || level < 1 || level > 6) throw new Error(`level ${level}: 1..6 (6 = God)`);
  if (seed === undefined) seed = (level * 7919 + worms * 104729) % (1 << 24);
  if (!Number.isInteger(seed) || seed < 0 || seed >= 1 << 24) throw new Error(`seed ${seed}: an integer below 2^24`);
  if (!Number.isInteger(worms) || worms < 1 || worms > 8) throw new Error(`worms ${worms}: 1..8`);
  if (side !== undefined && (!Number.isInteger(side) || side < 1 || side > 4)) throw new Error(`side ${side}: 1..4`);
  name ??= inventName(seed);
  const bad = checkName(name);
  if (bad) throw new Error(`team name '${name}': ${bad}`);
  const t = { level, name, persona, seed, worms };
  if (owner !== undefined) t.owner = owner;
  if (side !== undefined) t.side = side;
  if (brain !== undefined && brain !== "mentat") t.brain = brain;
  return Object.fromEntries(Object.entries(t).sort(([a], [b]) => (a < b ? -1 : 1)));
}
/**
 * The `teams` object of a rules document with a roster: canonical (sorted keys, unused members absent so a document
 * without them hashes as in 0.20). humans: count of human teams (for the too_many_teams check), max 4 | 8.
 */
export function rosterTeams({ ai = [], sides, max, takeover, worms, spawns, slots, humans = 0 } = {}) {
  const t = {};
  if (ai.length) t.ai = ai.map((x) => (x.level && x.name ? x : aiTeam(x)));
  if (sides) { if (sides.length > 4) throw new Error("too_many_sides: at most 4"); t.sides = sides; }
  if (max !== undefined) { if (max !== 8 && max !== 4) throw new Error("max: 4 or 8"); if (max === 8) t.max = 8; }
  const cap = t.max || 4;
  if (humans + ai.length > cap) throw new Error(`too_many_teams: ${humans} humans + ${ai.length} AI > ${cap}`);
  if (takeover) t.takeover = { afkTurns: takeover.afkTurns ?? 2, level: takeover.level ?? 3, on: takeover.on !== false };
  if (worms) t.worms = worms;
  if (spawns) t.spawns = spawns;
  if (slots) t.slots = slots;
  return Object.fromEntries(Object.entries(t).sort(([a], [b]) => (a < b ? -1 : 1)));
}
/** A whole rules document (format melange-rules-1) with a roster. base: mode/scheme/mods of the document. */
export function rosterDoc({ mode = "vanilla/FE.Scheme.Standard", scheme, mods, ...teams } = {}) {
  const d = { format: "melange-rules-1", mode };
  if (scheme) d.scheme = scheme;
  if (mods) d.mods = mods;
  d.teams = rosterTeams(teams);
  return d;
}
/**
 * The test-only ini keys (DESIGN C12, R3 critique K15): [CpuTest] StockRoster=1 (roster AI teams injected as stock
 * CPU<L>, God = 5), RosterOnly=1 (the match's teams are exactly the roster's), StockTrace=1 (the `[aitrace]` intent
 * tracer), all offline only and only with [Testing] Enabled=1. Returns pt deploy `--ini` strings.
 */
export function cpuTestIni({ stockRoster = false, rosterOnly = false, stockTrace = false } = {}) {
  const o = [];
  if (stockRoster || rosterOnly || stockTrace) o.push("Testing.Enabled=1");
  if (stockRoster) o.push("CpuTest.StockRoster=1");
  if (rosterOnly) o.push("CpuTest.RosterOnly=1");
  if (stockTrace) o.push("CpuTest.StockTrace=1");
  return o;
}
/** The calibration duel (DESIGN 3.6.2): two AI teams of the same level, 4 worms each, as a StockRoster/RosterOnly document. */
export function duelDoc({ level, seedA, seedB, worms = 4, scheme, mode } = {}) {
  return rosterDoc({ mode, scheme, ai: [aiTeam({ level, seed: seedA, worms, side: 1 }), aiTeam({ level, seed: seedB, worms, side: 2 })] });
}

// ================================================================ leases
export const LEASE_WAIT_SEC = 3600;
/**
 * Take a lease in this process (lib/lease.mjs acquire + the watchdog, as `pt lease` does) waiting up to waitSec (at least
 * 3600 s, DESIGN 6.1). req: {mode: "solo"|"pair"|"inst", insts, agent, purpose, guards (spec string or object),
 * maxMinutes}. A timeout returns {ok:false, retry:true, why:"lease timeout"}: the caller retries later; it is not a test
 * failure.
 */
export async function lease(req, { waitSec = LEASE_WAIT_SEC, onPoll } = {}) {
  const L = await lib("lease"), cfg = (await lib("config")).default, { parseGuardSpec } = await lib("guards");
  const guards = typeof req.guards === "string" ? parseGuardSpec(req.guards) : (req.guards || {});
  const r = await L.acquire(cfg, { ...req, insts: (req.insts || []).map((i) => String(i).toUpperCase()), guards }, { waitSec: Math.max(waitSec, 0), onPoll });
  if (!r.ok) return { ok: false, retry: true, why: "lease timeout", reasons: r.reasons };
  L.startWatchdog(cfg, r.lease.id, PT);
  return { ok: true, lease: r.lease.id, insts: r.lease.insts, record: r.lease };
}
export const leaseSolo = (o = {}) => lease({ mode: o.inst ? "inst" : "solo", insts: o.inst ? [o.inst] : [], ...o }, o);
export const leasePair = (o = {}) => lease({ mode: "pair", insts: [], ...o }, o);
/**
 * A solo lease on the first free instance of `candidates`, waiting up to `waitSec`. Plain `solo` prefers W then X; this
 * keeps a run on instances whose front end it knows (X's boots to the title screen). A full attempt costs 0.2-0.5 s per
 * instance, so between full rounds (every 10 s: they also reclaim stale leases) only instances whose pool file is gone
 * are tried; a slow rotation loses every freed instance to the other waiters.
 */
export async function leaseAnyOf({ candidates, waitSec = LEASE_WAIT_SEC, pollSec = 0.5, ...o } = {}) {
  const cfg = (await lib("config")).default, { dirs } = await lib("lease");
  const held = (i) => fs.existsSync(`${dirs(cfg).leases}/pool-${cfg.instances[i].pool}.json`);
  const t0 = Date.now();
  let full = t0; // the first tries go to free instances only, so a bench keeps its place
  for (;;) {
    const all = Date.now() - full > 10000;
    if (all) full = Date.now();
    for (const inst of candidates) {
      if (!all && held(inst)) continue;
      const r = await lease({ mode: "inst", insts: [inst], ...o }, { waitSec: 0 });
      if (r.ok) return r;
    }
    if (Date.now() - t0 > waitSec * 1000) return { ok: false, retry: true, why: "lease timeout" };
    await new Promise((res) => setTimeout(res, pollSec * 1000));
  }
}
/** A trio: `--inst A,B,C` (both pools' instances; at most one trio at a time, DESIGN 5.1). */
export const leaseTrio = (o = {}) => lease({ mode: "inst", insts: o.insts || ["A", "B", "C"], ...o }, o);
/** A quad through lease-quad.mjs (holds each pair as it frees), retried up to waitSec. */
export async function leaseQuad({ agent = "quad", purpose = "", guards = "on", maxMinutes = 45, waitSec = LEASE_WAIT_SEC } = {}) {
  const t0 = Date.now();
  while (Date.now() - t0 < waitSec * 1000) {
    const sec = Math.min(520, Math.max(30, Math.ceil(waitSec - (Date.now() - t0) / 1000)));
    const out = await new Promise((resolve) => {
      const p = spawn(process.execPath, [`${HERE}/lease-quad.mjs`, "--agent", agent, "--purpose", purpose, "--guards", guards, "--max-minutes", String(maxMinutes), "--sec", String(sec)], { windowsHide: true });
      let so = ""; p.stdout.on("data", (d) => (so += d)); p.on("close", () => resolve(so.trim().split("\n").pop()));
    });
    let j = null; try { j = JSON.parse(out); } catch { /* none */ }
    if (j?.ok) return { ok: true, lease: j.lease, insts: ["A", "B", "C", "D"] };
  }
  return { ok: false, retry: true, why: "lease timeout" };
}
/** End a lease (the restore and the save guardian run), as `pt release`. Returns the ended record's essentials. */
export async function release(id, reason = "released") {
  const L = await lib("lease"), cfg = (await lib("config")).default;
  const r = L.endLease(cfg, id, reason);
  return { ok: r.ok, endReason: r.ended?.endReason ?? null, restored: r.ended?.restored ?? null, already: !!r.already, failures: r.ended?.failures ?? [] };
}

// ================================================================ guards
/**
 * Guard presets (lib/guards.mjs specs; `--guards` of pt lease). Every preset kills at the decided outcome (one team left:
 * guard-results, before the results screen writes statistics), on a frozen sim, and at the first water rise unless
 * allowWater says otherwise. Max turns is not a watchdog guard: MaxTurns below is checked by the scenario between turns.
 */
export const GUARDS = {
  decided: "on,matchStarted,allowKills",                         // a duel to the decided outcome; worms may die
  decidedNet: "on,matchStarted,allowKills,stopOnDesync",         // the same online: a DESYNC stops the run
  water: (sec = 60) => `on,matchStarted,allowKills,allowWater=${sec}`, // sudden death allowed for `sec` after the rise
  calm: "on,matchStarted",                                       // no worm may fall to 1 alive on a side (short checks)
};
/** The runner-side max-turns guard: `done(turn)` is true once `max` turns have started (e.g. DESIGN 3.6.2: 60). */
export class MaxTurns {
  constructor(max = 60) { this.max = max; this.seen = 0; }
  done(turn) { this.seen = Math.max(this.seen, Number(turn) || 0); return this.seen >= this.max; }
}

// ================================================================ collectors
const STRIP = (l) => String(l).replace(/^\d\d:\d\d:\d\d\.\d+ \[\+\s*[\d.]+\] \[\s*\d+\] \w+\s+/, "");
export const CENSUS_TAGS = ["controls", "teams", "w32", "cpu", "pilot", "t8", "aitrace"];
const CENSUS_SETUP = /\b(installed|install|hooks?|patch(?:ed|es)?|armed|ready|trace on|mode|enabled|disabled|refused|skipped)\b/i;
/**
 * The hook census of one Melange.log (gt-regression; DESIGN C11 B4): the Melange version, the core modules and their
 * state (`module <Name> installed|skipped|...`), every `[tag] ... installed`
 * line of any module, and for the AI-related tags (CENSUS_TAGS) every set-up line (installed, hooks, patch, armed,
 * ready, trace on, mode, ...) plus a count of all their lines. Per-turn lines (think start/done, worm N set to CPU) are
 * counted, not listed. Returns {version, modules: {Name: state}, installed: {tag: [text]}, tags: {tag: {count, setup: [text]}}, warnings, errors}.
 */
export function hookCensus(text) {
  const lines = String(text || "").split(/\r?\n/);
  const out = { version: null, modules: {}, installed: {}, tags: Object.fromEntries(CENSUS_TAGS.map((t) => [t, { count: 0, setup: [] }])), errors: 0, warnings: 0 };
  for (const raw of lines) {
    if (!raw) continue;
    const lvl = /\] (INFO|WARN|ERROR)\s/.exec(raw)?.[1];
    if (lvl === "ERROR") out.errors++; else if (lvl === "WARN") out.warnings++;
    const l = STRIP(raw);
    const v = /^Melange (\d+\.\d+\.\d+)\S* starting/.exec(l);
    if (v && !out.version) out.version = v[1];
    const mod = /^module (\S+)\s+(installed|skipped|disabled|failed)\b/.exec(l);
    if (mod) { out.modules[mod[1]] = mod[2]; continue; }
    const m = /^\[([a-z0-9]+)\]\s+(.*)$/.exec(l);
    if (!m) continue;
    const [, tag, body] = m;
    if (/^(hooks )?installed\b|\binstalled:/.test(body)) (out.installed[tag] ??= []).includes(body) || out.installed[tag].push(body);
    if (out.tags[tag]) {
      out.tags[tag].count++;
      if (CENSUS_SETUP.test(body) && !/think (start|done)|set to CPU|\) human$/.test(body) && !out.tags[tag].setup.includes(body)) out.tags[tag].setup.push(body);
    }
  }
  return out;
}
/** Compare two censuses: {same, added: {tag: [...]}, removed: {tag: [...]}} over the installed lines and tag set-ups. */
export function diffCensus(a, b, { ignore = [/\b0x[0-9a-f]+\b/gi, /\b\d+(\.\d+)? ?(ms|MB|s)\b/g] } = {}) {
  const norm = (s) => ignore.reduce((x, re) => x.replace(re, "#"), s);
  const keys = (c) => { const o = { modules: Object.entries(c.modules || {}).map(([k, v]) => `${k} ${v}`) }; for (const [t, ls] of Object.entries(c.installed)) o[`installed:${t}`] = ls.map(norm); for (const [t, v] of Object.entries(c.tags)) o[`tag:${t}`] = v.setup.map(norm); return o; };
  const ka = keys(a), kb = keys(b), added = {}, removed = {};
  for (const k of new Set([...Object.keys(ka), ...Object.keys(kb)])) {
    const x = new Set(ka[k] || []), y = new Set(kb[k] || []);
    const add = [...y].filter((s) => !x.has(s)), rem = [...x].filter((s) => !y.has(s));
    if (add.length) added[k] = add; if (rem.length) removed[k] = rem;
  }
  return { same: !Object.keys(added).length && !Object.keys(removed).length, added, removed };
}
/**
 * Melange's address-space lines (developer-guide.md:117; src/core/mem.cpp): `address space: free F MB, largest block L MB,
 * used U MB, <laa>` (startup, and in every CRASH report), `address space low: F MB free, largest block L MB ...` (the WARN
 * under 128 MB), and `out of memory` ERRORs. Returns {samples: [{wall, free, largest, used, laa, kind}], first, last,
 * minLargest, low, oom}.
 */
export function addressSpace(text) {
  const samples = []; let oom = 0;
  for (const raw of String(text || "").split(/\r?\n/)) {
    const wall = /^(\d\d:\d\d:\d\d\.\d+)/.exec(raw)?.[1] ?? null;
    let m;
    if ((m = /address space: free (\d+) MB, largest block (\d+) MB, used (\d+) MB, (.*)$/.exec(raw))) samples.push({ wall, kind: "line", free: +m[1], largest: +m[2], used: +m[3], laa: m[4].trim() });
    else if ((m = /address space low: (\d+) MB free, largest block (\d+) MB/.exec(raw))) samples.push({ wall, kind: "low", free: +m[1], largest: +m[2], used: null, laa: null });
    if (/out of memory/i.test(raw) && /ERROR/.test(raw)) oom++;
  }
  const largest = samples.map((s) => s.largest);
  return { samples, first: samples[0] ?? null, last: samples[samples.length - 1] ?? null, minLargest: largest.length ? Math.min(...largest) : null, low: samples.filter((s) => s.kind === "low").length, oom };
}
/** addressSpace() for every instance of a lease (the live Melange.log, else the collected copy in the run folder). */
export async function peersAddressSpace(leaseId, insts) {
  const cfg = (await lib("config")).default, G = await lib("game"), { dirs } = await lib("lease");
  const out = {};
  for (const i of insts) {
    const live = G.melangeLog(cfg, i), copy = `${dirs(cfg).runs}/${leaseId}/${i}/Melange.log`;
    const f = fs.existsSync(copy) ? copy : live;
    out[i] = fs.existsSync(f) ? { file: f, ...addressSpace(fs.readFileSync(f, "utf8")) } : { file: null, samples: [] };
  }
  return out;
}

// ================================================================ wormsign recordings
/**
 * The ini of a bench run that records on purpose (DESIGN 6.1: Record=0 in test inis except bench runs): Record=1, the
 * retention limits raised (the library keeps only the newest KeepMatches and prunes at every launch), and the per-instance
 * replay folder ([TestIso] ReplaysDir, which pt's profile already sets to Melange\replays-va), so nothing lands in the
 * user's Documents\Melange\replays.
 */
export const recordingIni = () => ["Wormsign.Record=1", "Wormsign.KeepMatches=100000", "Wormsign.MaxMB=100000", "TestIso.Enabled=1", "TestIso.ReplaysDir=Melange\\replays-va"];
export const noRecordingIni = () => ["Wormsign.Record=0"];
export const replaysDir = (cfg, inst) => `${cfg.testenv}/${inst}/Melange/replays-va`;
/** {name: {size, mtimeMs}} of the .wsr files in an instance's replay folder. */
export function listRecordings(cfg, inst) {
  const d = replaysDir(cfg, inst), o = {};
  try { for (const n of fs.readdirSync(d)) if (/\.wsr$/i.test(n)) { const st = fs.statSync(`${d}/${n}`); o[n] = { size: st.size, mtimeMs: st.mtimeMs }; } } catch { /* none yet */ }
  return o;
}
function withLock(file, fn, { staleMs = 120000, waitMs = 60000 } = {}) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  const t0 = Date.now();
  for (;;) {
    try { const fd = fs.openSync(file, "wx"); fs.writeSync(fd, JSON.stringify({ pid: process.pid, at: Date.now() })); fs.closeSync(fd); break; }
    catch (e) {
      if (e.code !== "EEXIST") throw e;
      try { if (Date.now() - fs.statSync(file).mtimeMs > staleMs) { fs.unlinkSync(file); continue; } } catch { continue; }
      if (Date.now() - t0 > waitMs) throw new Error(`lock ${file} busy`);
      Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 50);
    }
  }
  try { return fn(); } finally { try { fs.unlinkSync(file); } catch { /* gone */ } }
}
const sha256 = (p) => crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex");
/**
 * Move the recordings one match made out of the instance's replay folder into `dest` (default <runs>/<lease>/recordings),
 * under a per-instance lock, and append them to dest/index.json: [{match, setup, inst, lease, file, bytes, sha256,
 * movedAt}]. `before` is listRecordings() taken before the match; only files new since then (or grown) are moved.
 * Returns {moved: [entries], index}.
 */
export function takeRecordings(cfg, { inst, lease: leaseId, before = {}, match = null, setup = null, dest } = {}) {
  dest ??= `${cfg.state}/runs/${leaseId}/recordings`;
  return withLock(`${cfg.state}/locks/wsr-${inst}.lock`, () => {
    fs.mkdirSync(dest, { recursive: true });
    const now = listRecordings(cfg, inst), moved = [];
    for (const [n, st] of Object.entries(now)) {
      if (before[n] && before[n].size === st.size && before[n].mtimeMs === st.mtimeMs) continue;
      const src = `${replaysDir(cfg, inst)}/${n}`;
      let name = n; for (let k = 1; fs.existsSync(`${dest}/${name}`); k++) name = n.replace(/\.wsr$/i, `-${k}.wsr`);
      const dst = `${dest}/${name}`;
      try { fs.renameSync(src, dst); } catch { fs.copyFileSync(src, dst); fs.unlinkSync(src); }
      moved.push({ match, setup, inst, lease: leaseId, file: name, bytes: st.size, sha256: sha256(dst), movedAt: new Date().toISOString() });
    }
    const idxFile = `${dest}/index.json`;
    const idx = fs.existsSync(idxFile) ? JSON.parse(fs.readFileSync(idxFile, "utf8")) : [];
    idx.push(...moved);
    fs.writeFileSync(idxFile, JSON.stringify(idx, null, 1));
    return { moved, index: idxFile };
  });
}
/** Recordings against matches: {matches, recordings, missing: [match ids without a recording], ok}. */
export function countRecordings(indexEntries, matchIds) {
  const have = new Set(indexEntries.map((e) => e.match));
  const missing = matchIds.filter((m) => !have.has(m));
  return { matches: matchIds.length, recordings: indexEntries.length, missing, ok: missing.length === 0 };
}
/** A byte-identity digest of a folder: {files: n, digest, list: {name: sha256}} (recursive). */
export function folderDigest(dir) {
  const list = {};
  const walk = (d, rel) => { let es; try { es = fs.readdirSync(d, { withFileTypes: true }); } catch { return; } for (const e of es) { const p = `${d}/${e.name}`, r = rel ? `${rel}/${e.name}` : e.name; if (e.isDirectory()) walk(p, r); else { try { list[r] = sha256(p); } catch { list[r] = "unreadable"; } } } };
  walk(dir, "");
  const keys = Object.keys(list).sort();
  return { files: keys.length, digest: crypto.createHash("sha256").update(keys.map((k) => `${k}\t${list[k]}`).join("\n")).digest("hex"), list };
}
