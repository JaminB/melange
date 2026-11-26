#!/usr/bin/env node
// pt: the playtest harness CLI. Every command prints exactly one JSON object on stdout (logs go to stderr).
// Commands: lease, release, status, build, deploy, watchdog (internal). Run on the portable Node (pt.cmd); no npm.
import { fileURLToPath } from "node:url";
import { loadConfig } from "./lib/config.mjs";
import * as L from "./lib/lease.mjs";
import { runWatchdog } from "./lib/watchdog.mjs";
import { build } from "./lib/build.mjs";
import { deploy, parseMods } from "./lib/deploy.mjs";
import * as D from "./lib/doctor.mjs";

const BOOL = new Set(["pair", "solo", "reclaim", "json", "baseline", "normalise", "all", "help", "allow-dist"]);
const MULTI = new Set(["ini", "secret"]); // repeatable
function parse(argv) {
  const a = { _: [] };
  for (let i = 0; i < argv.length; i++) {
    const t = argv[i];
    if (t.startsWith("--")) {
      const k = t.slice(2);
      if (BOOL.has(k)) a[k] = true;
      else if (MULTI.has(k)) (a[k] ??= []).push(argv[++i]);
      else a[k] = argv[++i];
    } else a._.push(t);
  }
  return a;
}
const out = (o) => { process.stdout.write(JSON.stringify(o) + "\n"); };
const log = (...m) => process.stderr.write(m.join(" ") + "\n");
const brief = (l) => l && ({
  id: l.id, mode: l.mode, inst: l.inst, insts: l.insts, pair: l.pair, pool: l.pool, basePort: l.basePort, oasisPort: l.oasisPort,
  ports: l.ports, slots: l.slots, agent: l.agent, purpose: l.purpose, acquired: l.acquired, deadline: l.deadline,
  watchdogPid: l.watchdogPid, state: l.state, games: l.games, heartbeat: l.heartbeat, stale: l.stale,
});

async function main() {
  const [cmd, ...rest] = process.argv.slice(2);
  const a = parse(rest);
  const cfg = loadConfig();
  const timeout = Math.min(Number(a.timeout ?? 300), 540);
  if (cmd === "watchdog") { await runWatchdog(cfg, a._[0]); return 0; }

  const timer = setTimeout(() => { out({ ok: false, done: false, error: "timeout", timeoutSec: timeout }); process.exit(2); }, timeout * 1000);
  timer.unref?.();

  if (cmd === "lease" && a.reclaim) {
    const r = L.reclaim(cfg, undefined, a._[0] || a.id || a.inst || null);
    out({ ok: true, reclaimed: r }); return 0;
  }
  if (cmd === "lease") {
    const mode = a.pair ? "pair" : a.solo ? "solo" : a.inst ? "inst" : null;
    if (!mode) { out({ ok: false, error: "usage: pt lease --pair|--solo|--inst A,B [--wait s] [--agent id] [--purpose text] [--max-minutes n] [--timeout s]" }); return 1; }
    const req = {
      mode, insts: a.inst ? a.inst.split(",").map((s) => s.trim().toUpperCase()) : [], agent: a.agent, purpose: a.purpose,
      maxMinutes: a["max-minutes"] ? Number(a["max-minutes"]) : undefined, maxSeconds: a["max-seconds"] ? Number(a["max-seconds"]) : undefined,
      hooks: a["on-end-json"] ? [JSON.parse(a["on-end-json"])] : [], crashAfter: a["test-crash-after"] ? Number(a["test-crash-after"]) : undefined,
    };
    const r = await L.acquire(cfg, req, { waitSec: Math.min(Number(a.wait ?? 0), timeout - 5), onPoll: (x) => log("busy:", x.reasons.join("; ")) });
    if (!r.ok) { out({ ok: false, error: r.error, reasons: r.reasons, done: true }); return 1; }
    L.startWatchdog(cfg, r.lease.id, fileURLToPath(import.meta.url));
    out({ ok: true, lease: brief(L.readJson(L.leaseFile(cfg, r.lease.id))) });
    return 0;
  }
  if (cmd === "build") {
    const r = await build(cfg, { worktree: a.worktree, out: a.out, privateDir: a["private-dir"], version: a.version, skip: a["skip-markers"] ? a["skip-markers"].split(",") : [], timeoutMs: (timeout - 15) * 1000 });
    out({ done: true, ...r }); return r.ok ? 0 : 1;
  }
  if (cmd === "deploy") {
    let r;
    try {
      r = deploy(cfg, {
        lease: a.lease || a.id, inst: a.inst, build: a.build, version: a.version, worktree: a.worktree, allowDist: !!a["allow-dist"],
        skipMarkers: a["skip-markers"] ? a["skip-markers"].split(",") : [], mods: parseMods(a.mods),
        only: a.only ? a.only.split(",").map((s) => s.trim()).filter(Boolean) : null, always: a.always ? a.always.split(",") : undefined,
        exempt: a.exempt ? a.exempt.split(",") : undefined, ini: a.ini, secret: a.secret, profile: a.profile,
      });
    } catch (e) { r = { ok: false, error: String(e.message || e) }; }
    out({ done: true, ...r }); return r.ok ? 0 : 1;
  }
  if (cmd === "release") {
    const l = L.findLease(cfg, { id: a.id, inst: a.inst });
    if (!l) { out({ ok: false, error: "no such lease", id: a.id, inst: a.inst }); return 1; }
    const r = L.endLease(cfg, l.id, "released");
    out({ ok: r.ok, id: l.id, endReason: r.ended?.endReason ?? null, already: !!r.already, restored: r.ended?.restored, killed: r.ended?.killed });
    return r.ok ? 0 : 1;
  }
  if (cmd === "doctor") {
    const res = { ok: true, ...D.census(cfg) };
    if (a.baseline) res.baseline = D.baseline(cfg);
    if (a.normalise) { res.normalised = D.normalise(cfg); Object.assign(res, { after: D.census(cfg).instances }); }
    out(res); return 0;
  }
  if (cmd === "status") {
    const leases = L.listLeases(cfg).map(brief);
    const ended = a.id ? L.readJson(`${L.dirs(cfg).ended}/${a.id}.json`) : undefined;
    out({ ok: true, leases, ...(a.id ? { ended } : {}) });
    return 0;
  }
  out({ ok: false, error: "commands: lease, release, status, build, deploy, doctor" });
  return 1;
}
main().then((c) => process.exit(c ?? 0), (e) => { out({ ok: false, error: String(e?.stack || e) }); process.exit(1); });
