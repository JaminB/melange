// Match guards of the watchdog (validation.md 4.4). Default export: async (lease, {cfg, sys}) => {kill, reason, detail} | null.
// Fed by the probe mod's status line (events.jsonl cat "mod", data.mod = the probe id, msg = JSON) and by log lines of the
// same events files, read by byte offset so each tick only parses what is new. Per-lease options live in lease.guards
// (`pt lease --guards a,b=n`, or `pt guards --lease <id> ...` later):
//   allowWater   true | seconds   rising water is allowed (for N s after it first rose)        default: kill at the first rise
//                The probe's `water` is the absolute Water.Level, and a level can start above 0 (20 on the LocalNet
//                Deathmatch level, measured 2026-11-26): "rose" means above the lowest level seen since the match began,
//                or the probe's `sudden` flag (sudden death started; a Raise Water scheme lifts the sea from then on).
//   allowKills   true             worms may die (no "one or fewer living worms on a side" kill)
//   allowEnd     true             the match may be decided (one team left) and reach its end; WaitingUnload / results still kill
//   stopOnDesync true             `[wormsign] DESYNC` kills; otherwise it is only recorded in lease.guardState
//   matchStarted true             the harness started the match itself (disables the CPU demo guard)
//   freezeSec 30, minAlive 1, demoIdleSec 20, demoKillSec 3, probe "va-probe", off true
// The guards run for a lease that names any guard option (`--guards on` is enough) or when the config says guardsDefault:true.
// They stay opt-in (decided at the harness smoke, va-14, which ran every run with `--guards on,matchStarted`): agents
// that drive their own matches (and expect kills, a CPU demo or water) must not be killed by a guard they did not ask
// for, and flipping the default under scenarios already in flight would do that. docs/playtest.md tells every
// scenario to pass `--guards on` (or `--guards off` to say it on purpose). A machine config may still set guardsDefault.
// Kill reasons (the ended record's endReason): guard-results, guard-water, guard-worms, guard-freeze, guard-demo, guard-desync.
// `lagMs` in the fired detail is the time from the log line that showed the condition (its wall clock) to the kill decision.
import { readInfo, readFrom, eventFiles, automationFile, appendAutomation, melangeLog } from "./game.mjs";

// NetService state functions that mean the match is over (src/net/net.h state::ProcessWinOrDraw, state::WaitingUnload).
// The `cat:"net", msg:"state"` record carries them as numbers; the module line reads "[net] state InGame -> WaitingUnload".
// An offline match has no NetService: there the probe's results scene (or the worms guard) is the only end signal.
const NET_OVER = new Map([[0x70b740, "ProcessWinOrDraw"], [0x70b557, "WaitingUnload"]]);
const NET_OVER_RE = /\[net\] state (\S+) -> (WaitingUnload|ProcessWinOrDraw)/;
const lagOf = (wall, now) => { const t = Date.parse(wall || ""); return Number.isFinite(t) ? now - t : null; };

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
  const lm = lr.text && NET_OVER_RE.exec(lr.text); // Melange.log may be ahead of events.jsonl
  if (lm) s.unload ||= { at: now, wall: null, why: `net state ${lm[1]} -> ${lm[2]} (Melange.log)` };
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
          if (typeof m.water === "number" && (s.waterBase === null || m.water < s.waterBase)) s.waterBase = m.water;
          const rose = (typeof m.water === "number" && m.water > s.waterBase) || m.sudden === true;
          if (rose && !s.waterAt) { s.waterAt = now; s.waterWall = j.wall; s.waterWhy = m.sudden === true && !(m.water > s.waterBase) ? "sudden death" : `water ${s.waterBase} -> ${m.water}`; }
          if (m.tick !== s.tick) { s.tick = m.tick; s.tickAt = now; }
          if (Array.isArray(st.alive)) st.alive.forEach((a, i) => { s.maxAlive[i] = Math.max(s.maxAlive[i] || 0, a); });
        } else { s.tickAt = now; if (st.scene !== "match") { s.matchSince = null; s.waterBase = null; s.waterAt = 0; s.waterWall = null; s.maxAlive = []; } } // a new match starts clean
        continue;
      }
      const nm = NET_OVER_RE.exec(msg);
      if (nm) s.unload ||= { at: now, wall: j.wall, why: `net state ${nm[1]} -> ${nm[2]}` };
      else if (j.cat === "net" && msg === "state" && NET_OVER.has(Number(j.data?.to))) s.unload ||= { at: now, wall: j.wall, why: `net state -> ${NET_OVER.get(Number(j.data.to))}` };
      else if (j.cat === "net" && msg === "match_end") s.unload ||= { at: now, wall: j.wall, why: "net match_end" };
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
    // A game that is gone (killed by the scenario before a relaunch, or crashed) cannot freeze, reach results or see
    // water: its last probe line only looks frozen. The watchdog's exit grace handles a game that never comes back.
    // gt-ld-2 f4 (2026-11-27): the scenario killed W to relaunch it, the freeze guard fired on the dead game's stale
    // match tick 33 s later, and the teardown it started ran while the relaunched game came up; that game outlived the lease.
    if (sys?.pidExists && !sys.pidExists(info.pid)) continue;
    let s = st.insts[inst];
    if (!s || s.pid !== info.pid) s = st.insts[inst] = { pid: info.pid, off: {}, logOff: 0, execAt: 0, status: null, wall: null, tick: null, tickAt: now, matchSince: null, waterAt: 0, waterWall: null, waterBase: null, waterWhy: null, maxAlive: [], unload: null, desync: [], demoAt: 0, demoChecked: false };
    scan(cfg, lease, inst, info, s, o, now);
    const status = s.status;
    const m = status?.match;
    const inMatch = status?.scene === "match";
    lease.guardState[inst] = {
      scene: status?.scene ?? null, tick: s.tick, phase: m?.phase ?? null, water: m?.water ?? null, alive: status?.alive ?? null,
      waterBase: s.waterBase, waterFirstWall: s.waterWall, desync: s.desync.length, probeWall: s.wall, demo: !!s.demoAt,
    };
    const fire = (reason, detail) => { verdict ||= { kill: true, reason: `guard-${reason}`, detail: { inst, guard: reason, probeWall: s.wall, at: new Date(now).toISOString(), ...detail } }; };

    // 1. the match is decided or over: kill before the results screen writes statistics.
    //    Measured on P2 (2026-11-26, SaveSandbox off): the game had already written the real SaveGame.xom when
    //    "[net] state InGame -> WaitingUnload" appeared, although the kill followed within 4 ms (the guardian put the
    //    save back). So the guard also fires as soon as at most one team still has living worms (the match is decided
    //    and ends at that team's turn end), unless `allowEnd` lets the match run on to its end screen.
    if (inMatch && !o.allowEnd && Array.isArray(status.alive)) {
      const had = status.alive.map((_, i) => i).filter((i) => (s.maxAlive[i] || 0) > 0);
      const left = had.filter((i) => status.alive[i] > 0);
      if (had.length >= 2 && left.length <= 1) fire("results", { why: left.length ? `match decided: only team ${left[0]} has living worms` : "match decided: no team has living worms", alive: status.alive, lagMs: lagOf(s.wall, now) });
    }
    if (status?.scene === "results" || s.unload) fire("results", { why: s.unload ? s.unload.why : "probe scene results", lineWall: s.unload ? s.unload.wall : s.wall, lagMs: lagOf(s.unload ? s.unload.wall : s.wall, now), sinceMs: s.unload ? now - s.unload.at : 0 });

    // 2. water: sudden death or the round timer (allowWater true | seconds)
    if (inMatch && s.waterAt && o.allowWater !== true && now - s.waterAt >= (Number(o.allowWater) || 0) * 1000) fire("water", { why: s.waterWhy, water: m.water, waterBase: s.waterBase, sudden: m.sudden === true, firstWaterWall: s.waterWall, latencyMs: now - s.waterAt, lagMs: lagOf(s.waterWall, now) });

    // 3. a side down to one worm (or a team gone)
    if (inMatch && !o.allowKills && Array.isArray(status.alive)) {
      const side = status.alive.findIndex((a, i) => (s.maxAlive[i] || 0) > 0 && a <= o.minAlive);
      if (side >= 0) fire("worms", { team: side, alive: status.alive, health: status.health, minAlive: o.minAlive, lagMs: lagOf(s.wall, now) });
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
