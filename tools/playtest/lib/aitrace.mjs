// aitrace.mjs: the stock AI intent tracer's `[aitrace]` lines (core `[CpuTest] StockTrace=1`, Melange 0.21,
// src/teams/cputest/stocktrace.cpp) turned into per-turn intent records keyed by (turn, team, worm). Pure: no game,
// no files. docs/developer-guide.md "Stock AI trace" has the line format; tools/playtest/test/aitrace.test.mjs runs it
// on lines recorded in the game.
//
//   import { records, thinkTrace, compareThinks, audit } from "../lib/aitrace.mjs";
//   const recs = records(melangeLogLines);   // [{ key: "12:2:9", turn: 12, team: 2, worm: 9, thinks, plans, actions, ... }]
//
// Line kinds (all but `installed` and `match` carry t=<turn> simT=<ms> worm=<w> team=<t>):
//   [aitrace] installed: <n> of <m> hooks ([CpuTest] StockTrace=1, test only; AiTestLog=<0|1>)
//   [aitrace] match <serial>: ...                       (a WARN at every match start)
//   [aitrace] think-start ... rng=<hex>
//   [aitrace] think-done  ... rng=<hex> tworm=<w> tteam=<t>
//   [aitrace] plan ... class=<CAIPlan...|none> score=<f> family=attack|move|skip|other|noplan [wep=<id> wname=<name>]
//                      [tgt=<i> tworm=<w>] [tpos=x,y,z] [bestmiss=0|1] [movefirst=1 mpos=x,y,z] [crate=<type>] [why=<w> locked=<id>]
//   [aitrace] act  ... n=<i> class=<SetWeapon|Path|FireWeapon|...> type=<the game's type name> <parameters> [ptworm=<w>]

const LINE = /\[aitrace\] (\S+?):? (.*)$/;
const VEC_KEYS = new Set(["tpos", "mpos", "at", "vel", "dir", "pos"]);
const INT_KEYS = new Set(["t", "simT", "worm", "team", "tworm", "tteam", "wep", "tgt", "bestmiss", "movefirst", "n", "delay", "check",
  "ms", "nodes", "ptworm", "locked"]);
const FLOAT_KEYS = new Set(["score", "angle", "fuse", "f"]);
const FIRE_TYPES = new Set(["SetFireWeapon", "SendFireWeaponDirect"]);
// Plans whose execution needs a strike target point (AIActionSetStrikeTarget): the strike classes of vtables.tsv.
export const STRIKE_PLANS = /^CAIPlanAttack(Airstrike|SuperAirstrike|ConcreteDonkey|Fatkins|StrikeActionable|Strike)$/;

const vec = (s) => {
  const v = String(s).split(",").map(Number);
  return v.length === 3 && v.every(Number.isFinite) ? v : null;
};

/** Path nodes "walk-keep@1,2,3;jump@4,5,6" -> [{ kind, pos }]. */
export function parsePath(s) {
  if (!s) return [];
  return String(s).split(";").filter((x) => x && x !== "...").map((x) => {
    const at = x.indexOf("@");
    return at < 0 ? { kind: x, pos: null } : { kind: x.slice(0, at), pos: vec(x.slice(at + 1)) };
  });
}

/** One Melange.log line (any prefix) -> { kind, ...fields } or null. */
export function parseLine(line) {
  const m = LINE.exec(String(line));
  if (!m) return null;
  const kind = m[1], rest = m[2];
  if (kind === "installed") {
    const h = /(\d+) of (\d+) hooks/.exec(rest);
    const at = /AiTestLog=(\d)/.exec(rest);
    return { kind, hooks: h ? +h[1] : 0, of: h ? +h[2] : 0, aiTestLog: at ? at[1] === "1" : false };
  }
  if (kind === "match" || kind === "hook") return { kind, text: rest.trim() };
  const out = { kind };
  for (const tok of rest.trim().split(/\s+/)) {
    const eq = tok.indexOf("=");
    if (eq <= 0) continue;
    const k = tok.slice(0, eq), v = tok.slice(eq + 1);
    if (k === "kind") continue;
    if (k === "path") out.path = parsePath(v);
    else if (k === "rng") out.rng = v.toLowerCase();
    else if (VEC_KEYS.has(k)) out[k] = vec(v);
    else if (INT_KEYS.has(k)) out[k] = Number.parseInt(v, 10);
    else if (FLOAT_KEYS.has(k)) out[k] = Number(v);
    else out[k] = v;
  }
  return out;
}

/** Every [aitrace] line of a log (array of lines or one text) -> parsed entries, in order. */
export function parse(lines) {
  const arr = Array.isArray(lines) ? lines : String(lines || "").split(/\r?\n/);
  const out = [];
  for (const l of arr) {
    const p = parseLine(l);
    if (p) out.push(p);
  }
  return out;
}

/** The `installed` line, if any: { hooks, of, aiTestLog }. */
export function installed(lines) {
  return parse(lines).find((e) => e.kind === "installed") || null;
}

/**
 * Per-turn intent records keyed by (turn, team, worm), in the order the turns started. A record holds every think
 * (start and done, simT and rng), every plan the turn actioned (a turn can plan more than once: a Rethink, a move or a
 * weapon that does not end the turn), and every action in the order AITurnEntity applied it, plus views: fires (with
 * the weapon), strikes (target point and direction), weapons (SetWeapon ids), moves (path nodes), targetWorms.
 */
export function records(lines) {
  const es = Array.isArray(lines) && lines.length && typeof lines[0] === "object" ? lines : parse(lines);
  const byKey = new Map();
  const get = (e) => {
    const k = `${e.t}:${e.team}:${e.worm}`;
    let r = byKey.get(k);
    if (!r) {
      r = { key: k, turn: e.t, team: e.team, worm: e.worm, thinks: [], plans: [], actions: [], fires: [], strikes: [], weapons: [],
        moves: [], targetWorms: [] };
      byKey.set(k, r);
    }
    return r;
  };
  const target = (r, w) => { if (Number.isInteger(w) && w >= 0 && !r.targetWorms.includes(w)) r.targetWorms.push(w); };
  for (const e of es) {
    if (!["think-start", "think-done", "plan", "act"].includes(e.kind) || !Number.isInteger(e.worm) || e.worm < 0) continue;
    const r = get(e);
    if (e.kind === "think-start") r.thinks.push({ start: { simT: e.simT, rng: e.rng }, done: null });
    else if (e.kind === "think-done") {
      const open = [...r.thinks].reverse().find((x) => x.start && !x.done);
      if (open) open.done = { simT: e.simT, rng: e.rng };
      else r.thinks.push({ start: null, done: { simT: e.simT, rng: e.rng } });
    } else if (e.kind === "plan") {
      const { kind, t, ...p } = e;
      r.plans.push(p);
      target(r, e.tworm);
    } else {
      const { kind, t, ...a } = e;
      r.actions.push(a);
      if (FIRE_TYPES.has(e.type)) r.fires.push({ simT: e.simT, type: e.type, wep: e.wep, wname: e.wname, wsrc: e.wsrc, ptworm: e.ptworm ?? null });
      if (e.type === "SetStrikeTarget") r.strikes.push({ simT: e.simT, pos: e.pos, dir: null });
      if (e.type === "SetStrikeDirection") {
        const s = r.strikes[r.strikes.length - 1];
        if (s && !s.dir) s.dir = e.dir;
      }
      if (e.type === "SetWeapon") r.weapons.push(e.wep);
      if (e.type === "SetMove") r.moves.push(...(e.path || []));
      target(r, e.tworm);
      target(r, e.ptworm);
    }
  }
  return [...byKey.values()];
}

/** Think, plan and act entries that belong to no turn (no worm, or before turn 1): records() leaves them out. */
export function orphans(lines) {
  return parse(lines).filter((e) => ["think-start", "think-done", "plan", "act"].includes(e.kind) && !(e.worm >= 0 && e.team >= 0 && e.t >= 1));
}

/** The think trace: [{ ev: "start"|"done", t, worm, team, simT, rng }] in log order (for run-to-run comparison). */
export function thinkTrace(lines) {
  const es = Array.isArray(lines) && lines.length && typeof lines[0] === "object" ? lines : parse(lines);
  return es.filter((e) => e.kind === "think-start" || e.kind === "think-done")
    .map((e) => ({ ev: e.kind === "think-start" ? "start" : "done", t: e.t, worm: e.worm, team: e.team, simT: e.simT, rng: e.rng }));
}

/** Two think traces equal in (ev, worm, team, simT, rng), entry by entry? -> { equal, n, at, a, b }. */
export function compareThinks(a, b) {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) {
    const x = a[i], y = b[i];
    if (x.ev !== y.ev || x.worm !== y.worm || x.team !== y.team || x.simT !== y.simT || x.rng !== y.rng)
      return { equal: false, n, at: i, a: x, b: y };
  }
  if (a.length !== b.length) return { equal: false, n, at: n, a: a[n] || null, b: b[n] || null, why: `lengths ${a.length} vs ${b.length}` };
  return { equal: true, n };
}

/**
 * The trace-stock acceptance on a record list: every AI turn has a plan record and an action sequence, every fire a
 * weapon id, every strike plan a target point (a SetStrikeTarget with a point after the plan, in the same turn).
 */
export function audit(recs) {
  const problems = [];
  for (const r of recs) {
    if (!r.plans.length) problems.push(`${r.key}: no plan record`);
    if (!r.actions.length) problems.push(`${r.key}: no actions`);
    for (const f of r.fires) if (!(Number.isInteger(f.wep) && f.wep >= 1)) problems.push(`${r.key}: fire at ${f.simT} without a weapon id (${f.wep})`);
    for (const p of r.plans) {
      if (!STRIKE_PLANS.test(p.class || "")) continue;
      const st = r.strikes.find((s) => s.simT >= p.simT);
      if (!st || !st.pos) problems.push(`${r.key}: strike plan ${p.class} at ${p.simT} without a SetStrikeTarget point`);
    }
  }
  return { ok: problems.length === 0, turns: recs.length, problems };
}

/** One line per record, for scenario logs. */
export function brief(r) {
  const pl = r.plans.map((p) => `${String(p.class || "?").replace(/^CAIPlan/, "")}${p.tworm >= 0 ? `>w${p.tworm}` : ""}`).join("+");
  const fires = r.fires.map((f) => f.wname || f.wep).join(",");
  return `t${r.turn} team${r.team} w${r.worm}: ${r.thinks.length} think, plan ${pl || "-"}, ${r.actions.length} acts` +
    `${fires ? `, fire ${fires}` : ""}${r.strikes.length ? `, strike ${r.strikes.length}` : ""}`;
}
