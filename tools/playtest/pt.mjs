#!/usr/bin/env node
// pt: the playtest harness CLI. Every command prints exactly one JSON object on stdout (logs go to stderr).
// Commands: lease, release, kill, status, build, deploy, watchdog (internal). Run on the portable Node (pt.cmd); no npm.
import { fileURLToPath } from "node:url";
import { loadConfig } from "./lib/config.mjs";
import * as L from "./lib/lease.mjs";
import { runWatchdog } from "./lib/watchdog.mjs";
import { build } from "./lib/build.mjs";
import { deploy, parseMods } from "./lib/deploy.mjs";
import * as D from "./lib/doctor.mjs";
import * as G from "./lib/game.mjs";
import { parseGuardSpec } from "./lib/guards.mjs";
import * as F from "./lib/flows.mjs";
import * as T from "./lib/turns.mjs";
import * as E from "./lib/evidence.mjs";
import { desyncCheck } from "./lib/assert.mjs";
import sys from "./lib/sys.mjs";
import fs from "node:fs";

const BOOL = new Set(["no-wait", "no-ini", "mark", "pair", "solo", "reclaim", "json", "baseline", "normalise", "all", "help", "allow-dist", "docs-url", "no-verb", "launched", "record", "clean", "require-play", "stats", "finish", "force", "allow-six"]);
const MULTI = new Set(["ini", "secret", "check", "worktree"]); // repeatable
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
  watchdogPid: l.watchdogPid, launch: l.launch, guards: l.guards, guardState: l.guardState, guardFired: l.guardFired, state: l.state, games: l.games, heartbeat: l.heartbeat, stale: l.stale,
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
    if (!mode) { out({ ok: false, error: "usage: pt lease --pair|--solo|--inst A,B [--wait s] [--agent id] [--purpose text] [--guards allowKills,allowWater=60,stopOnDesync,matchStarted] [--allow-six] [--max-minutes n] [--timeout s]" }); return 1; }
    const req = {
      mode, insts: a.inst ? a.inst.split(",").map((s) => s.trim().toUpperCase()) : [], agent: a.agent, purpose: a.purpose,
      maxMinutes: a["max-minutes"] ? Number(a["max-minutes"]) : undefined, maxSeconds: a["max-seconds"] ? Number(a["max-seconds"]) : undefined,
      hooks: a["on-end-json"] ? [JSON.parse(a["on-end-json"])] : [], crashAfter: a["test-crash-after"] ? Number(a["test-crash-after"]) : undefined, guards: parseGuardSpec(a.guards), allowSix: !!a["allow-six"] || process.env.PT_ALLOW_SIX === "1", // PT_ALLOW_SIX=1: every lease of this process tree may take slots 5-6 (va-27 parallel waves)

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
  if (cmd === "guards") { // change a lease's guard options while it runs: pt guards --lease <id> --set allowKills,stopOnDesync=false
    const l = L.findLease(cfg, { id: a.lease || a.id, inst: a.inst });
    if (!l) { out({ ok: false, error: "no such lease" }); return 1; }
    const f = L.leaseFile(cfg, l.id), rec = L.readJson(f);
    if (a.set) { rec.guards = { ...(rec.guards || {}), ...parseGuardSpec(a.set) }; L.writeJson(f, rec); }
    out({ ok: true, id: l.id, guards: rec.guards, guardState: rec.guardState, guardFired: rec.guardFired }); return 0;
  }
  if (cmd === "release") {
    const l = L.findLease(cfg, { id: a.id, inst: a.inst });
    if (!l) { out({ ok: false, error: "no such lease", id: a.id, inst: a.inst }); return 1; }
    const r = L.endLease(cfg, l.id, "released");
    out({ ok: r.ok, id: l.id, endReason: r.ended?.endReason ?? null, already: !!r.already, restored: r.ended?.restored, killed: r.ended?.killed });
    return r.ok ? 0 : 1;
  }
  if (cmd === "kill") { // pt kill --lease <id> --inst X [--force] [--reason text]: end one game of a multi-instance lease; the others run on
    const { killPeer } = await import("./lib/peerkill.mjs");
    const l = L.findLease(cfg, { id: a.lease || a.id, inst: undefined });
    if (!l) { out({ ok: false, error: "no such lease: pass --lease <id>" }); return 1; }
    if (!a.inst) { out({ ok: false, error: "usage: pt kill --lease <id> --inst X [--force]" }); return 1; }
    const r = killPeer(cfg, { id: l.id, inst: a.inst, force: !!a.force, reason: a.reason || "pt kill" });
    out({ done: true, ...r }); return r.ok ? 0 : 1;
  }
  if (cmd === "doctor") {
    const res = { ok: true, ...D.census(cfg) };
    if (a.baseline) res.baseline = D.baseline(cfg);
    if (a.normalise) { res.normalised = D.normalise(cfg); Object.assign(res, { after: D.census(cfg).instances }); }
    out(res); return 0;
  }
  if (cmd === "desync") { // pt desync --lease <pair> [--peers X,Y] [--exempt id,id] [--min-ticks 1500] [--turns n] [--lines re,re]: run it BEFORE the kill (it asks both games)
    const r = await desyncCheck(cfg, { lease: a.lease || a.id, inst: a.inst, minTicks: a["min-ticks"] ? Number(a["min-ticks"]) : undefined, minTurns: a.turns ? Number(a.turns) : undefined, lines: a.lines ? a.lines.split(",").filter(Boolean) : [], waitSec: Math.min(Number(a["wait-sec"] ?? 30), timeout - 10), peers: a.peers || null, exempt: a.exempt ? String(a.exempt).split(",").filter(Boolean) : [] });
    out({ done: true, ...r }); return r.ok && r.pass ? 0 : 1;
  }
  if (cmd === "flow") return await flowCommand(a, cfg, timeout);
  if (cmd === "turn") return await turnCommand(a, cfg, timeout);
  if (["grab", "video", "audio", "manifest", "collect", "verdict"].includes(cmd)) {
    let r;
    try { r = await E.command(cmd, a, cfg, timeout); } catch (e) { r = { ok: false, error: String(e.message || e) }; }
    out({ done: true, ...r }); return r.ok ? 0 : 1;
  }
  if (["launch", "keys", "verb", "lua", "rpc", "logs"].includes(cmd) || (cmd === "status" && (a.inst || a.lease))) {
    return await gameCommand(cmd, a, cfg, timeout);
  }
  if (cmd === "status") {
    const leases = L.listLeases(cfg).map(brief);
    const ended = a.id ? L.readJson(`${L.dirs(cfg).ended}/${a.id}.json`) : undefined;
    out({ ok: true, leases, ...(a.id ? { ended } : {}) });
    return 0;
  }
  out({ ok: false, error: "commands: lease, guards, release, kill, status, build, deploy, doctor, launch, keys, verb, lua, rpc, logs, desync, flow, turn, grab, video, audio, manifest, collect, verdict" });
  return 1;
}
const leaseArg = (a) => a.lease || a.id;
const PT = fileURLToPath(import.meta.url);

// Game commands (lib/game.mjs): launch, keys, verb, lua, rpc, logs and `status --inst|--lease`.
async function gameCommand(cmd, a, cfg, timeout) {
  try {
    if (cmd === "launch") {
      const info = await G.launch(cfg, { lease: leaseArg(a), inst: a.inst, size: a.size || "1280x720", ptMjs: PT, noIni: !!a["no-ini"], docsUrl: !!a["docs-url"], readySec: Math.min(Number(a["ready-sec"] ?? 120), timeout - 10) });
      out({ ok: true, ...info, oasis: G.oasisUrl(cfg, info.inst, info)?.source ?? null }); return 0;
    }
    const t = G.resolveTarget(cfg, { lease: leaseArg(a), inst: a.inst });
    const info = t.info;
    const waitSec = Math.min(Number(a["wait-sec"] ?? 60), timeout - 5);
    if (cmd === "status") {
      const alive = info?.pid ? sys.pidExists(info.pid) : false;
      const lf = G.melangeLog(cfg, t.inst);
      const tail = fs.existsSync(lf) ? G.readFrom(lf, Math.max(0, fs.statSync(lf).size - 12000)).text.split("\n").filter((l) => l.includes("[auto] status:")).pop() : null;
      out({ ok: true, lease: brief(t.lease), inst: t.inst, game: info && { ...info, alive }, lastStatus: tail || null, oasis: G.oasisUrl(cfg, t.inst, info)?.source ?? null }); return 0;
    }
    if (!info) { out({ ok: false, error: `${t.inst} has not been launched under ${t.lease.id}` }); return 1; }
    if (cmd === "keys" || cmd === "verb") {
      let lines = [];
      if (cmd === "verb") lines = [a._.join(" ")];
      else { if (a.file) lines.push(fs.readFileSync(a.file, "utf8")); if (a.seq) lines.push(a.seq.split(";").join("\n")); lines.push(...a._); }
      if (!G.cleanLines(lines).length) { out({ ok: false, error: `usage: pt ${cmd} --inst X ${cmd === "verb" ? "<testcmd ...>" : "--file seq.txt | --seq \"key A;wait 200\""}` }); return 1; }
      const r = await G.runSequence(cfg, t.inst, info, lines, { waitSec, wait: !a["no-wait"] });
      out({ ok: r.found !== false, inst: t.inst, ...r }); return r.found === false ? 1 : 0;
    }
    if (cmd === "logs") {
      if (a.mark) { out({ ok: true, mark: G.takeMark(cfg, t.inst, info) }); return 0; }
      const r = G.readLogs(cfg, t.inst, info, { since: a.since, src: a.src || "events", cat: a.cat, mod: a.mod, grep: a.grep, limit: a.limit ? Number(a.limit) : 500 });
      out({ ok: true, inst: t.inst, ...r }); return 0;
    }
    if (cmd === "lua") {
      const code = a._.join(" ");
      if (!code) { out({ ok: false, error: "usage: pt lua --inst X [--mod <id>] [--target client|match|mod] '<code>'" }); return 1; }
      const target = a.target || (a.mod ? "mod" : "client");
      let r;
      try { r = await G.rpc(cfg, t.inst, info, "lua.eval", { target, ...(a.mod ? { mod: a.mod } : {}), code }, { waitSec: 10 }); }
      catch (e) {
        if (a["no-verb"] || e.code !== undefined) throw e;
        // no Oasis: fall back to the testcmd verb `lua.eval @<mod> <code>` through the automation queue
        const v = await G.runSequence(cfg, t.inst, info, [`lua.eval ${a.mod ? "@" + a.mod + " " : ""}${code.replace(/\r?\n/g, " ")}`], { waitSec });
        const res = G.verbLuaResult(v.lines);
        out({ ok: v.found !== false && res.ok !== false, via: "verb", rpcError: String(e.message || e), ...res, lines: v.lines }); return v.found === false || res.ok === false ? 1 : 0;
      }
      const res = r.result || {};
      let value; try { value = JSON.parse(res.text); } catch { value = res.text; }
      out({ ok: res.ok !== false, via: "rpc", source: r.source, text: res.text, value }); return res.ok === false ? 1 : 0;
    }
    if (cmd === "rpc") {
      const [method, json] = a._;
      if (!method) { out({ ok: false, error: "usage: pt rpc --inst X <method> '<json params>'" }); return 1; }
      const r = await G.rpc(cfg, t.inst, info, method, json ? JSON.parse(json) : {}, { waitSec: 10, timeoutMs: Number(a["call-ms"] ?? 15000) });
      out({ ok: true, source: r.source, result: r.result }); return 0;
    }
  } catch (e) {
    out({ ok: false, error: String(e.message || e), ...(e.info ? { game: e.info } : {}), ...(e.code !== undefined ? { code: e.code, data: e.data } : {}) }); return 1;
  }
}

// Menu and lobby flows (lib/flows.mjs): boot, quick, custom, net-boot, net-host, net-join, ready, results, leave, localnet.
async function flowCommand(a, cfg, timeout) {
  const name = a._[0];
  const NAMES = ["boot", "quick", "custom", "net-boot", "net-host", "net-join", "ready", "results", "leave", "localnet", "shot"];
  try {
    if (!NAMES.includes(name)) { out({ ok: false, error: `usage: pt flow <${NAMES.join("|")}> --inst X [--lease id] [--humans n] [--shot-dir dir] [--run-id id]` }); return 1; }
    const shotDir = a["shot-dir"];
    if (name === "localnet") {
      const l = L.findLease(cfg, { id: leaseArg(a), inst: a.host || (a.inst || "").split(",")[0] || undefined });
      if (!l) throw new Error("no such lease: pass --lease <id>");
      const [host, join] = a.host && a.join ? [a.host.toUpperCase(), a.join.toUpperCase()] : l.insts;
      const r = await F.localnetPair(cfg, { lease: l.id, host, join, ptMjs: PT, shotDir, runId: a["run-id"], launched: !!a.launched, deadlineSec: Number(a.budget ?? 180) });
      out(r); return r.ok ? 0 : 1;
    }
    const t = G.resolveTarget(cfg, { lease: leaseArg(a), inst: a.inst });
    if (!t.info) { out({ ok: false, error: `${t.inst} has not been launched under ${t.lease.id}` }); return 1; }
    const ctx = F.makeCtx(cfg, t.inst, t.info, { runId: a["run-id"], shotDir });
    let r;
    if (name === "shot") { const s = await ctx.grab(a._[1] || "shot"); r = { ok: !!s.file || !!s.img, flow: "shot", inst: t.inst, name: s.name, file: s.file }; }
    else if (name === "boot") r = await F.boot(ctx);
    else if (name === "quick") r = await F.quickMatch(ctx, { humans: Number(a.humans ?? 4) });
    else if (name === "custom") r = await F.customMatch(ctx, { humans: Number(a.humans ?? 2) });
    else if (name === "net-boot") r = await F.netBoot(ctx, (a.slot || t.inst).toUpperCase());
    else if (name === "net-host") r = await F.netHost(ctx);
    else if (name === "net-join") r = await F.netJoin(ctx);
    else if (name === "ready") r = await F.readyUp(ctx);
    else if (name === "results") r = await F.dismissResults(ctx);
    else if (name === "leave") r = await F.leaveMatch(ctx);
    out(r); return r.ok ? 0 : 1;
  } catch (e) { out({ ok: false, error: String(e.message || e) }); return 1; }
}

// Turn driving (lib/turns.mjs): wait, select, fire, settle, end, state. --inst picks the machine; a pair lease's wait
// and state look at both machines.
async function turnCommand(a, cfg, timeout) {
  const sub = a._[0];
  const SUBS = ["wait", "select", "fire", "settle", "end", "state"];
  const num = (v, d) => (v === undefined ? d : Number(v));
  try {
    if (!SUBS.includes(sub)) { out({ ok: false, error: `usage: pt turn <${SUBS.join("|")}> --inst X [--lease id] (wait: --after n --team k --local X --ai include|exclude|only; select: --weapon w --via panel|kit|testapi [--opener auto|click|console]; fire: --aim down:<n> --power <ms> --via auto|drive|click|keys [--fallback keys] [--max-shots n] [--force]; end: --via auto|match|testapi|kit|fire)` }); return 1; }
    const budget = Math.max(5, timeout - 10);
    const drvOf = (inst) => { const t = G.resolveTarget(cfg, { lease: leaseArg(a), inst }); if (!t.info) throw new Error(`${t.inst} has not been launched under ${t.lease.id}`); return T.realDrv(cfg, t.inst, t.info); };
    if (sub === "wait" || sub === "state") {
      const l = L.findLease(cfg, { id: leaseArg(a), inst: a.inst });
      if (!l) throw new Error("no such lease: pass --lease <id> or --inst");
      const insts = a.inst ? a.inst.toUpperCase().split(",") : l.insts;
      const drvs = insts.map((i) => { const t = G.resolveTarget(cfg, { lease: l.id, inst: i }); return t.info ? T.realDrv(cfg, t.inst, t.info) : null; }).filter(Boolean);
      if (!drvs.length) throw new Error("no launched game in this lease");
      if (sub === "state") { const by = {}; for (const d of drvs) by[d.inst] = T.brief(d.probe()); out({ ok: true, byInst: by }); return 0; }
      const ai = a.ai || "include";
      if (!["include", "exclude", "only"].includes(ai)) throw new Error("--ai include|exclude|only");
      const r = await T.waitTurn(drvs, { after: a.after !== undefined ? Number(a.after) : null, team: a.team !== undefined ? Number(a.team) : null, local: a.local ? a.local.toUpperCase() : null, sec: Math.min(num(a.sec, 90), budget), ai });
      out(r); return r.ok ? 0 : 1;
    }
    const drv = drvOf(a.inst);
    let r;
    if (sub === "select") r = await T.select(drv, { weapon: a.weapon, via: a.via || "panel", sec: Math.min(num(a.sec, 15), budget), gapMs: num(a["gap-ms"], 250), opener: a.opener || "auto" });
    else if (sub === "fire") r = await T.fire(drv, { via: a.via || "auto", aim: T.parseAim(a.aim), power: num(a.power, 400), refireSec: num(a["refire-sec"], 6), maxShots: num(a["max-shots"], 2), sec: Math.min(num(a.sec, 30), budget), fallback: a.fallback || null, force: !!a.force, fireKey: a["fire-key"] || null });
    else if (sub === "settle") r = await T.settle(drv, { turn: Number(a.turn), sec: Math.min(num(a.sec, 40), budget) });
    else r = await T.endTurn(drv, { via: a.via || "auto", sec: Math.min(num(a.sec, 30), budget), power: num(a.power, 400), aim: T.parseAim(a.aim) });
    out(r); return r.ok ? 0 : 1;
  } catch (e) { out({ ok: false, error: String(e.message || e) }); return 1; }
}

main().then((c) => process.exit(c ?? 0), (e) => { out({ ok: false, error: String(e?.stack || e) }); process.exit(1); });
