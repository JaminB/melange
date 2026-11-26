// Match guards of the watchdog (validation.md 4.4). Default export: async (lease, {cfg, sys}) => {kill, reason, detail} | null.
// Fed by the probe mod's status line (events.jsonl cat "mod", data.mod = the probe id, msg = JSON) and by log lines of the
// same events files, read by byte offset so each tick only parses what is new. Per-lease options live in lease.guards
// (`pt lease --guards a,b=n`, or `pt guards --lease <id> ...` later):
//   allowWater   true | seconds   water > 0 is allowed (for N s after the first water)         default: kill at the first water
//   allowKills   true             worms may die (no "one or fewer living worms on a side" kill)
//   stopOnDesync true             `[wormsign] DESYNC` kills; otherwise it is only recorded in lease.guardState
//   matchStarted true             the harness started the match itself (disables the CPU demo guard)
//   freezeSec 30, minAlive 1, demoIdleSec 20, demoKillSec 3, probe "va-probe", off true
// The guards run for a lease that names any guard option (`--guards on` is enough) or when the config says guardsDefault:true.
// They are opt-in until the harness smoke (va-14) turns guardsDefault on: leases of agents that drive their own matches
// (and expect kills, a CPU demo or water) must not be killed by a guard they did not ask for.
// Kill reasons (the ended record's endReason): guard-results, guard-water, guard-worms, guard-freeze, guard-demo, guard-desync.
import fs from "node:fs";
import { readInfo, readFrom, eventFiles, automationFile, appendAutomation, melangeLog } from "./game.mjs";

export const DEFAULTS = { freezeSec: 30, minAlive: 1, demoIdleSec: 20, demoKillSec: 3, probe: "va-probe" };
const states = new Map(); // lease id -> {insts: {inst: scan state}}

export const guardsEnabled = (cfg, lease) => !(lease.guards?.off) && (cfg.guardsDefault === true || Object.keys(lease.guards || {}).length > 0);
export const guardOpts = (cfg, lease) => ({ ...DEFAULTS, ...(cfg.guards || {}), ...(lease.guards || {}) });

/** `a,b=n,c=false` -> {a: true, b: 5, c: false} (the --guards option of pt lease / pt guards). */
export function parseGuardSpec(spec) {
  const o = {};
  const camel = (k) => k.replace(/-([a-z])/g, (_, c) => c.toUpperCase());
  for (const part of String(spec || "").split(",").map((s) => s.trim()).filter(Boolean)) {
    const [k, v] = part.split("=");
    o[camel(k)] = v === undefined || v === "true" ? true : v === "false" ? false : Number.isNaN(Number(v)) ? v : Number(v);
  }
  return o;
}

function scan(cfg, lease, inst, info, s, o, now) {
  // automation input: any `[auto] exec:` line of Melange.log counts as the harness driving the game
  const lr = readFrom(melangeLog(cfg, inst), s.logOff || 0);
  s.logOff = lr.next;
  if (lr.text && /\[auto\] exec: (key|down|up|click|mouse|moveto)\b/i.test(lr.text)) s.execAt = now;
  for (const n of eventFiles(info.sessionDir)) {
    const r = readFrom(`${info.sessionDir}/${n}`, s.off[n] || 0);
    s.off[n] = r.next;
    if (!r.text) continue;
    for (const line of r.text.split("\n")) {
      if (!line) continue;
      let j; try { j = JSON.parse(line); } catch { continue; }
      const msg = typeof j.msg === "string" ? j.msg : "";
      if (j.cat === "mod" && j.data?.mod === o.probe) {
        let st; try { st = JSON.parse(msg); } catch { continue; } // "loaded" and other plain lines
        if (!st || typeof st !== "object" || !st.scene) continue;
        s.status = st; s.wall = j.wall;
        const m = st.match;
        if (st.scene === "match" && m) {
          if (!s.matchSince) s.matchSince = now;
          if (m.water > 0 && !s.waterAt) { s.waterAt = now; s.waterWall = j.wall; }
          if (m.tick !== s.tick) { s.tick = m.tick; s.tickAt = now; }
          if (Array.isArray(st.alive)) st.alive.forEach((a, i) => { s.maxAlive[i] = Math.max(s.maxAlive[i] || 0, a); });
        } else { s.tickAt = now; if (st.scene !== "match") s.matchSince = null; }
        continue;
      }
      if (/\[net\] state \S+ -> WaitingUnload/.test(msg)) s.unload ||= { at: now, wall: j.wall };
      else if (/\[wormsign\] DESYNC/.test(msg)) {
        s.desync.push({ wall: j.wall, msg: msg.slice(0, 200) });
        if (s.desync.length > 20) s.desync.shift();
      }
    }
  }
}

export default async function guards(lease, { cfg, sys }) {
  const o = guardOpts(cfg, lease);
  if (!guardsEnabled(cfg, lease)) return null;
  const now = Date.now();
  let st = states.get(lease.id);
  if (!st) states.set(lease.id, (st = { insts: {} }));
  lease.guardState ||= {};
  let verdict = null;

  for (const inst of lease.insts || []) {
    const info = readInfo(cfg, lease.id, inst);
    if (!info?.sessionDir || !info.pid) continue;
    let s = st.insts[inst];
    if (!s || s.pid !== info.pid) s = st.insts[inst] = { pid: info.pid, off: {}, logOff: 0, execAt: 0, status: null, wall: null, tick: null, tickAt: now, matchSince: null, waterAt: 0, waterWall: null, maxAlive: [], unload: null, desync: [], demoAt: 0, demoChecked: false };
    scan(cfg, lease, inst, info, s, o, now);
    const status = s.status;
    const m = status?.match;
    const inMatch = status?.scene === "match";
    lease.guardState[inst] = {
      scene: status?.scene ?? null, tick: s.tick, phase: m?.phase ?? null, water: m?.water ?? null, alive: status?.alive ?? null,
      waterFirstWall: s.waterWall, desync: s.desync.length, probeWall: s.wall, demo: !!s.demoAt,
    };
    const fire = (reason, detail) => { verdict ||= { kill: true, reason: `guard-${reason}`, detail: { inst, guard: reason, probeWall: s.wall, at: new Date(now).toISOString(), ...detail } }; };

    // 1. the match is over: kill before the results screen writes statistics
    if (status?.scene === "results" || s.unload) fire("results", { why: s.unload ? "net state -> WaitingUnload" : "probe scene results", sinceMs: s.unload ? now - s.unload.at : 0 });

    // 2. water: sudden death or the round timer (allowWater true | seconds)
    if (inMatch && s.waterAt && o.allowWater !== true && now - s.waterAt >= (Number(o.allowWater) || 0) * 1000) fire("water", { water: m.water, firstWaterWall: s.waterWall, latencyMs: now - s.waterAt });

    // 3. a side down to one worm (or a team gone)
    if (inMatch && !o.allowKills && Array.isArray(status.alive)) {
      const side = status.alive.findIndex((a, i) => (s.maxAlive[i] || 0) > 0 && a <= o.minAlive);
      if (side >= 0) fire("worms", { team: side, alive: status.alive, health: status.health, minAlive: o.minAlive });
    }

    // 4. frozen simulation
    if (inMatch && now - s.tickAt >= o.freezeSec * 1000) fire("freeze", { tick: s.tick, frozenSec: Math.round((now - s.tickAt) / 1000) });

    // 5. the CPU demo match: a match nobody started (no automation key executed shortly before it began): ESCAPE once, then kill
    if (inMatch && !s.demoChecked && s.matchSince) {
      s.demoChecked = true;
      if (!(o.matchStarted || info.matchStarted)) {
        const idle = s.execAt ? now - s.execAt : Infinity; // seconds since the last driven key: a started match follows within ~5 s, the demo after ~40 s idle
        if (idle > o.demoIdleSec * 1000) {
          s.demoAt = now;
          try { appendAutomation(automationFile(cfg, inst, info.pid), ["key ESCAPE"]); } catch { /* the kill follows anyway */ }
          lease.guardState[inst].demo = true;
        }
      }
    }
    if (s.demoAt && now - s.demoAt >= o.demoKillSec * 1000) fire("demo", { idleSec: o.demoIdleSec });

    // 6. a divergence is recorded; it only stops the run with stopOnDesync
    if (s.desync.length && o.stopOnDesync) fire("desync", { desync: s.desync.slice(-3) });
  }
  if (verdict) lease.guardFired = verdict.detail;
  return verdict;
}

export const forgetLease = (id) => states.delete(id);
