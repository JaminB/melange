// pt desync: the desync and network-health check of a pair (validation.md 4.9). `evaluate` is pure (text in, verdict out) and is
// unit-tested on recorded logs; `desyncCheck` gathers the evidence from a leased pair: wormsign.peers on both games (run it before
// the kill), both Melange.logs, the jsonl events, the desync bundles and the two Mods folders.
import fs from "node:fs";
import { instDir } from "./config.mjs";
import { dirs, writeJson, findLease } from "./lease.mjs";
import * as G from "./game.mjs";
import * as plugins from "./plugins.mjs";
import realSys from "./sys.mjs";

export const DEFAULT_MIN_TICKS = 1500; // 30 s of sim
const KIT = /\[mod\] va-kit @/;

const lines = (t) => String(t || "").split("\n").map((l) => l.replace(/\r$/, "")).filter(Boolean);
export const msgOf = (l) => G.logMsg(l);

// ---------------------------------------------------------------- parsers
/** `[wormsign]   <peer>: <state> mods=N compared=N lastCommon=N theirs=N lag=N diverged=N apart=N [| note]` rows (VerbPeers). */
export function parsePeers(text) {
  const out = [];
  const re = /\[wormsign\]\s{3}(\S.*?): (\S+) mods=(\d+) compared=(\d+) lastCommon=(\d+) theirs=(\d+) lag=(-?\d+) diverged=(\d+) apart=(\d+)(?: \| (.*))?$/;
  for (const l of lines(text)) {
    const m = re.exec(l);
    if (m) out.push({ peer: m[1], state: m[2], mods: +m[3], compared: +m[4], lastCommon: +m[5], theirs: +m[6], lag: +m[7], diverged: +m[8], apart: +m[9], note: m[10] || "" });
  }
  return out;
}

/** The peer rows of the LAST `[wormsign] peers:` block in a log (when the game is gone and the verb cannot run). */
export function lastPeersBlock(text) {
  const ls = lines(text);
  let at = -1;
  ls.forEach((l, i) => { if (/\[wormsign\] peers: /.test(l)) at = i; });
  return at < 0 ? [] : parsePeers(ls.slice(at + 1, at + 12).join("\n"));
}

const ABORTS = [
  ["AbortGame", /\bAbortGame\b/],
  ["NETWORK TIMES NOT IN SYNC", /NETWORK TIMES NOT IN SYNC/],
  ["time-sync abort", /time-sync check.*-> abort/],
  ["MissingTurnEndVal", /MissingTurnEndVal/],
  ["InvalidValTimestamp", /InvalidValTimestamp/],
];
/** Abort lines: [{kind, line}] */
export function scanAborts(text) {
  const out = [];
  for (const l of lines(text)) for (const [kind, re] of ABORTS) if (re.test(l)) out.push({ kind, line: msgOf(l).slice(0, 200) });
  return out;
}

/** DESYNC lines of Melange.log and the jsonl wormsign/divergence records: [{tick, what, with, comps, contrib, via}] */
export function scanDesync(text, records = []) {
  const out = [];
  for (const l of lines(text)) {
    const m = /\[wormsign\] DESYNC at tick (\d+) \((.*?)\) with (.*?), match (\d+)/.exec(l);
    if (m) out.push({ via: "log", tick: +m[1], what: m[2], with: m[3] });
    else if (/\[wormsign\] tick \d+ differs from /.test(l)) out.push({ via: "log", tick: +/tick (\d+)/.exec(l)[1], what: msgOf(l).slice(0, 160) });
  }
  for (const r of records) {
    if (r?.cat === "wormsign" && r.msg === "divergence") out.push({ via: "jsonl", tick: r.data?.tick, comps: r.data?.comps, contrib: r.data?.contrib || "", what: r.data?.comps });
  }
  return out;
}

/** Turn bookkeeping of one peer: turns started, Turn.Ended ticks from the kit lines and from the net `turn end at t=` lines. */
export function turnsOf(text) {
  const t = { started: 0, kitEnded: [], netEnded: [] };
  for (const l of lines(text)) {
    if (/\[net\] turn started:/.test(l)) t.started++;
    let m = /\[mod\] va-kit @\d+: kit: Turn\.Ended at (\d+) turn (\d+)/.exec(l);
    if (m) t.kitEnded.push(+m[1]);
    m = /\[net\] turn end at t=(\d+)/.exec(l);
    if (m) t.netEnded.push(+m[1]);
  }
  t.ended = t.kitEnded.length ? t.kitEnded : t.netEnded;
  t.endedFrom = t.kitEnded.length ? "kit" : "net";
  return t;
}

/** The feature's lines without the wall-clock prefix. re: RegExp. */
export const featureLines = (text, re) => lines(text).filter((l) => re.test(l)).map(msgOf);

/** The content hash each peer logged for the other: `exchanging hashes with X (Melange v, content H, same contributors)`. */
export function contentHashes(text) {
  const out = [];
  for (const l of lines(text)) {
    const m = /\[wormsign\] exchanging hashes with (.*?) \((.*?), content (\S+?), (.*?)\)/.exec(l);
    if (m) out.push({ peer: m[1], version: m[2], content: m[3], contributors: m[4] });
  }
  return out;
}

// ---------------------------------------------------------------- the verdict
const chk = (name, pass, detail) => ({ name, pass: !!pass, detail });
const tickList = (a) => (a.length > 12 ? `${a.slice(0, 12).join(",")},...(${a.length})` : a.join(",")) || "none";

/**
 * Pure verdict. a, b: {name, melange (text), peers (rows) | null, jsonl (records), bundles (names)}; modDiffs: ["id: A x vs B y"].
 * opt: minTicks, minTurns, lines: [string] (extra per-feature line patterns, each required to match on both peers).
 */
export function evaluate(a, b, { minTicks = DEFAULT_MIN_TICKS, minTurns = 1, lines: extra = [], modDiffs = [], requirePeers = true } = {}) {
  const checks = [];
  const P = [a, b];

  // 1 wormsign.peers. requirePeers=false is for a recorded log of a run that never asked `wormsign.peers` (older runs): the peer
  // then needs the detector's hash exchange in its log (the exchange ran all match; a divergence would have logged DESYNC).
  for (const x of P) {
    if (!x.peers || !x.peers.length) {
      const ex = !requirePeers && /\[wormsign\] desync detector ready \(exchange on/.test(x.melange) && contentHashes(x.melange).length > 0;
      checks.push(chk(`peers ${x.name}`, ex, ex ? "no `wormsign.peers` rows in this recorded log; the detector's hash exchange ran (allowed: requirePeers off)"
        : x.peersFrom === "verb" ? "`wormsign.peers` answered with no peer rows: no online match with a peer is running"
          : "no `wormsign.peers` rows: the verb did not run and the log has no earlier block"));
      continue;
    }
    const bad = x.peers.filter((r) => r.diverged !== 0 || r.compared < minTicks || r.state === "diverged");
    checks.push(chk(`peers ${x.name}`, !bad.length, x.peers.map((r) => `${r.peer}: ${r.state} mods=${r.mods} compared=${r.compared} diverged=${r.diverged}${r.note ? " | " + r.note : ""}`).join("; ") + (bad.length ? ` (want diverged=0, compared>=${minTicks})` : "")));
  }
  const ma = a.peers?.[0]?.mods, mb = b.peers?.[0]?.mods;
  if (ma !== undefined && mb !== undefined) checks.push(chk("modsCompared", ma === mb, `${a.name} compared ${ma} mods, ${b.name} ${mb}`));

  // 2 desync lines, records, bundles
  const dl = P.flatMap((x) => scanDesync(x.melange, x.jsonl).map((d) => ({ ...d, peer: x.name })));
  checks.push(chk("noDesync", !dl.length, dl.length ? dl.map((d) => `${d.peer} ${d.via} tick ${d.tick}: ${d.what || d.comps || ""}${d.contrib ? " mods: " + d.contrib : ""}`).join("; ") : "no DESYNC line and no wormsign/divergence record"));
  const bundles = P.flatMap((x) => (x.bundles || []).map((n) => `${x.name}:${n}`));
  checks.push(chk("noBundle", !bundles.length, bundles.length ? bundles.join(", ") : "no new desync-*.zip"));

  // 3 abort lines
  const ab = P.flatMap((x) => scanAborts(x.melange).map((s) => ({ ...s, peer: x.name })));
  checks.push(chk("noAbort", !ab.length, ab.length ? ab.map((s) => `${s.peer} ${s.kind}: ${s.line}`).join("; ") : "no abort, time-sync, MissingTurnEndVal or InvalidValTimestamp line"));

  // 4 turns: same count, same Turn.Ended ticks. One peer may be a turn ahead while the other still logs (live read): that is not a mismatch.
  const ta = turnsOf(a.melange), tb = turnsOf(b.melange);
  const n = Math.min(ta.ended.length, tb.ended.length);
  const endedSame = ta.ended.slice(0, n).every((t, i) => t === tb.ended[i]);
  const endedGap = Math.abs(ta.ended.length - tb.ended.length), startedGap = Math.abs(ta.started - tb.started);
  // "in flight" only for a live match on both peers (no online turn at all on one peer is not a turn in flight)
  const inflight = ta.started > 0 && tb.started > 0 && (endedGap === 1 || startedGap === 1) ? " (one turn in flight on one peer)" : "";
  checks.push(chk("turnsStarted", startedGap <= 1 && Math.max(ta.started, tb.started) >= minTurns, `${a.name} ${ta.started}, ${b.name} ${tb.started}${inflight}; want >= ${minTurns}`));
  checks.push(chk("turnEnds", endedSame && endedGap <= 1 && n >= 1,
    `${a.name} [${tickList(ta.ended)}] ${b.name} [${tickList(tb.ended)}] from ${ta.endedFrom}/${tb.endedFrom}${inflight}${endedSame ? "" : " DIFFERENT"}`));

  // 5 per-feature lines, byte-identical (the kit's own lines when present)
  const pats = [...extra.map((s) => ({ s, re: new RegExp(s), required: true }))];
  if (KIT.test(a.melange) || KIT.test(b.melange)) pats.unshift({ s: "va-kit", re: KIT, required: true });
  for (const p of pats) {
    let la = featureLines(a.melange, p.re), lb = featureLines(b.melange, p.re);
    if (p.s === "va-kit") {
      // a peer that sat in the main menu long enough ran the attract demo, whose sim started the kit once before the match
      // (its own lines, on one peer only): compare from each peer's last kit start, the match's
      const from = (l) => { const k = l.map((x, i) => (/kit: plan /.test(x) ? i : -1)).filter((i) => i >= 0).pop(); return k > 0 ? l.slice(k) : l; };
      la = from(la); lb = from(lb);
    }
    const m = Math.min(la.length, lb.length);
    let at = -1;
    for (let i = 0; i < m; i++) if (la[i] !== lb[i]) { at = i; break; }
    // a peer read a moment earlier than the other lacks the trailing lines: allowed when each extra line is stamped after the
    // shorter peer's last stamp (`@<tick>`), else at most one unstamped line
    const [short, long] = la.length <= lb.length ? [la, lb] : [lb, la];
    const stamp = (l) => { const t = /@(\d+)/.exec(l); return t ? +t[1] : null; };
    const lastStamp = short.length ? stamp(short[short.length - 1]) : -1;
    const extraLines = long.slice(short.length);
    const trailingOk = !extraLines.length || (lastStamp !== null && extraLines.every((l) => stamp(l) !== null && stamp(l) >= lastStamp)) || extraLines.length <= 1;
    const ok = at < 0 && trailingOk && (m > 0 || !p.required);
    checks.push(chk(`lines:${p.s}`, ok, at >= 0 ? `line ${at + 1} differs: ${a.name} '${la[at].slice(0, 120)}' vs ${b.name} '${lb[at].slice(0, 120)}'`
      : m === 0 ? `no line matched ${p.s} on ${la.length ? b.name : a.name}` : `${m} lines identical${la.length !== lb.length ? " (one trailing line in flight)" : ""}`));
  }

  // 6 the mods: the lobby's content hash and the two Mods folders
  const ca = contentHashes(a.melange).at(-1), cb = contentHashes(b.melange).at(-1);
  if (ca && cb) checks.push(chk("contentHash", ca.content === cb.content && ca.contributors === cb.contributors, `${a.name} sees ${ca.content} (${ca.contributors}), ${b.name} sees ${cb.content} (${cb.contributors})`));
  const named = new Set(modDiffs);
  for (const d of dl) if (d.contrib) named.add(`contributors: ${d.contrib}`);
  for (const x of P) for (const r of x.peers || []) if (/mods?/i.test(r.note || "")) named.add(`${x.name} sees ${r.peer}: ${r.note}`);
  checks.push(chk("mods", !modDiffs.length, modDiffs.length ? `the mods differ: ${modDiffs.join("; ")}` : "both Mods folders hold the same enabled plugin content"));

  const failed = checks.filter((c) => !c.pass);
  return { pass: !failed.length, verdict: failed.length ? "FAIL" : "PASS", checks, failed: failed.map((c) => c.name), mods: [...named] };
}

// ---------------------------------------------------------------- the pair's Mods folders
/** ["id: A <hash> vs B <hash>"] for enabled plugins whose content differs between two instance Mods folders. */
export function modDiffsOf(cfg, ia, ib, extraExempt = []) {
  const exempt = new Set([...(cfg.exemptPlugins || []), ...extraExempt]);
  const pa = plugins.plan(`${instDir(cfg, ia)}/Mods`, {}).enabled, pb = plugins.plan(`${instDir(cfg, ib)}/Mods`, {}).enabled;
  const out = [];
  for (const id of [...new Set([...Object.keys(pa), ...Object.keys(pb)])].sort()) {
    if (exempt.has(id) || pa[id] === pb[id]) continue;
    out.push(`${id}: ${ia} ${pa[id] ? pa[id].slice(0, 10) : "off"} vs ${ib} ${pb[id] ? pb[id].slice(0, 10) : "off"}`);
  }
  return out;
}

// ---------------------------------------------------------------- gathering
function bundlesOf(cfg, inst, info) {
  let rel = "Melange\\replays-va";
  try { rel = G.getIni(fs.readFileSync(`${instDir(cfg, inst)}/Melange.ini`, "utf8"), "TestIso", "ReplaysDir") || rel; } catch { /* default */ }
  const isolated = /^[A-Za-z]:/.test(rel) ? rel.split(String.fromCharCode(92)).join("/") : `${instDir(cfg, inst)}/${rel.split(String.fromCharCode(92)).join("/")}`;
  const found = new Set();
  for (const [dir, byTime] of [[isolated, true], [`${cfg.documents}/replays`, false]]) {
    let names = [];
    try { names = fs.readdirSync(dir).filter((n) => /^desync-.*\.zip$/i.test(n)); } catch { continue; }
    for (const n of names) {
      const mine = info?.pid && n.includes(`-p${info.pid}-`);
      let fresh = false;
      try { fresh = byTime && fs.statSync(`${dir}/${n}`).mtimeMs >= (info?.startedMs ?? 0) - 2000; } catch { /* gone */ }
      if (mine || fresh) found.add(n);
    }
  }
  return [...found].sort();
}

function jsonlOf(info) {
  const recs = [];
  if (!info?.sessionDir) return recs;
  for (const n of G.eventFiles(info.sessionDir)) {
    for (const l of G.readFrom(`${info.sessionDir}/${n}`, 0).text.split("\n")) {
      if (!l || !l.includes("divergence")) continue;
      try { const j = JSON.parse(l); if (j.cat === "wormsign") recs.push(j); } catch { /* partial */ }
    }
  }
  return recs;
}

/**
 * pt desync --lease <pair>: gather and judge. Runs `wormsign.peers` on both live games first (a killed game cannot answer: its
 * last logged block is used then and `peersFrom` says so).
 */
export async function desyncCheck(cfg, { lease: id, inst, minTicks = DEFAULT_MIN_TICKS, minTurns = 1, lines: extra = [], waitSec = 30, write = true, peers = null, exempt = [] } = {}, sys = realSys) {
  const lease = findLease(cfg, { id, inst: inst ? String(inst).split(",")[0].toUpperCase() : undefined }, sys);
  if (!lease) return { ok: false, error: id ? `no such lease ${id} (a killed pair's evidence is gone with its lease: run the check before the release)` : "no lease: pass --lease <pair lease>" };
  // peers: two instances of a larger lease (a 3- or 4-peer LocalNet match is judged pair by pair: --peers A,B then A,C ...)
  const pick = peers ? String(peers).toUpperCase().split(",").map((s) => s.trim()).filter(Boolean) : null;
  if (pick && (pick.length !== 2 || pick[0] === pick[1] || !pick.every((i) => lease.insts.includes(i)))) return { ok: false, error: `--peers ${peers}: name two different instances of lease ${lease.id} (${lease.insts.join("+")})` };
  const insts = pick || lease.insts;
  if (insts.length !== 2) return { ok: false, error: `lease ${lease.id} holds ${insts.join("+") || "nothing"}: pt desync compares exactly two peers (pass --peers X,Y for a larger lease)` };
  const gather = async (i) => {
    const info = G.readInfo(cfg, lease.id, i);
    if (!info) throw new Error(`${i} has not been launched under ${lease.id}`);
    let verb = null, peersFrom = "log";
    if (sys.pidExists(info.pid)) {
      try { verb = await G.runSequence(cfg, i, info, ["wormsign.peers"], { waitSec }); if (verb.found) peersFrom = "verb"; } catch { /* fall back to the log */ }
    }
    const melange = G.readFrom(G.melangeLog(cfg, i), 0).text;
    const rows = peersFrom === "verb" ? parsePeers((verb.lines || []).join("\n")) : lastPeersBlock(melange);
    return { name: i, info, melange, peers: rows, peersFrom, jsonl: jsonlOf(info), bundles: bundlesOf(cfg, i, info) };
  };
  let ga, gb;
  try { [ga, gb] = await Promise.all(insts.map(gather)); } catch (e) { return { ok: false, error: String(e.message || e), lease: lease.id }; }
  let modDiffs = [];
  try { modDiffs = modDiffsOf(cfg, insts[0], insts[1], Array.isArray(exempt) ? exempt : String(exempt || "").split(",").filter(Boolean)); } catch (e) { modDiffs = [`cannot read the Mods folders: ${e.message}`]; }
  const v = evaluate(ga, gb, { minTicks, minTurns, lines: extra, modDiffs });
  const res = { ok: true, ...v, lease: lease.id, insts, peersFrom: { [ga.name]: ga.peersFrom, [gb.name]: gb.peersFrom }, minTicks, minTurns };
  if (write) { try { writeJson(`${dirs(cfg).runs}/${lease.id}/desync${pick ? "-" + insts.join("") : ""}.json`, { at: new Date().toISOString(), ...res }); } catch { /* the verdict is on stdout anyway */ } }
  return res;
}
