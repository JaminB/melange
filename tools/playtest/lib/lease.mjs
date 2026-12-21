// Leases: instances, port pools and game slots taken all-or-nothing with atomic "wx" files under <state>/leases.
//   leases/<inst>.json       one per leased instance          leases/pool-<P>.json   port pool
//   leases/slot-<n>.json     game-process semaphore            leases/lease-<id>.json the lease record (state, deadline, games)
//   leases/ending-<id>.json  teardown claim                    ended/<id>.json        record of an ended lease (endReason)
// Fixed acquisition order: pool(s), instances alphabetically, slots ascending. On any failure everything taken is
// released, so two agents can never deadlock. A lease is stale when its deadline + grace has passed, or neither the
// harness process nor the watchdog is alive (PID plus start time, so a reused PID never counts).
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { spawn, spawnSync } from "node:child_process";
import realSys from "./sys.mjs";
import { instDir } from "./config.mjs";
import * as plugins from "./plugins.mjs";
import * as guardian from "./guardian.mjs";

export const norm = (p) => path.resolve(p).replace(/\\/g, "/").toLowerCase();
/**
 * The user's own running game, if any: a WormsMayhem under the Steam install or one of cfg.userGameDirs (default: the
 * testenv launcher folder, where the user plays the public build). The save and the Documents oasis_url.txt are never
 * restored while it runs: its writes are the user's.
 */
export function userGame(cfg, sys = realSys) {
  const roots = [cfg.steamInstallDir, ...(cfg.userGameDirs ?? [`${cfg.testenv}/launcher`])].filter(Boolean).map((r) => norm(r) + "/");
  return sys.listGames().find((g) => roots.some((r) => norm(g.path).startsWith(r))) || null;
}
export const sleepSync = (ms) => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const sha256 = (p) => crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex");

export function dirs(cfg) {
  return { state: cfg.state, leases: `${cfg.state}/leases`, ended: `${cfg.state}/ended`, runs: `${cfg.state}/runs` };
}
export const leaseFile = (cfg, id) => `${dirs(cfg).leases}/lease-${id}.json`;
const isResource = (n) => n.endsWith(".json") && !/^(lease-|ending-|reclaim)/.test(n);

export function readJson(p) {
  for (let i = 0; i < 6; i++) {
    try { return JSON.parse(fs.readFileSync(p, "utf8")); }
    catch (e) {
      if (e.code === "ENOENT") return null;
      sleepSync(15 + i * 10); // partially written / briefly locked
    }
  }
  return "bad";
}
export function writeJson(p, obj) {
  const tmp = `${p}.${process.pid}.tmp`;
  fs.writeFileSync(tmp, JSON.stringify(obj, null, 1));
  for (let i = 0; ; i++) {
    try { fs.renameSync(tmp, p); return; }
    catch (e) { if (i >= 8 || !["EPERM", "EBUSY", "EACCES"].includes(e.code)) throw e; sleepSync(20); }
  }
}
function claimFile(p, obj) {
  let fd;
  try { fd = fs.openSync(p, "wx"); } catch (e) { if (e.code === "EEXIST") return false; throw e; }
  try { fs.writeSync(fd, JSON.stringify(obj)); } finally { fs.closeSync(fd); }
  return true;
}
const unlink = (p) => { try { fs.unlinkSync(p); } catch { /* gone */ } };

let selfStart;
export function self(sys = realSys) {
  selfStart ??= sys.procStart(process.pid);
  return { pid: process.pid, start: selfStart };
}

export function newId() {
  const d = new Date().toISOString().replace(/[-:]/g, "").replace("T", "-").slice(0, 15);
  return `L-${d}-${crypto.randomBytes(2).toString("hex")}`;
}

// ---------------------------------------------------------------- staleness
export function leaseStale(cfg, lease, sys = realSys, now = Date.now()) {
  if (!lease || lease === "bad") return true;
  if (lease.state === "ended") return true;
  if (lease.deadline && now > Date.parse(lease.deadline) + cfg.staleGraceSec * 1000) return true;
  const hAlive = sys.procAlive(lease.harnessPid, lease.harnessStart);
  const wAlive = lease.watchdogPid ? sys.procAlive(lease.watchdogPid, lease.watchdogStart) : false;
  return !hAlive && !wAlive;
}

function resourceStale(cfg, rec, f, sys) {
  if (rec === "bad") { try { return Date.now() - fs.statSync(f).mtimeMs > 5000; } catch { return false; } }
  // Judge twice from fresh reads: between our read and the pid probe the holder may write its record (or its
  // watchdogPid) and exit, so a verdict drawn from the first copy alone would steal a live lease.
  const once = () => {
    const lf = leaseFile(cfg, rec.leaseId);
    const lease = readJson(lf);
    if (lease === "bad") { try { return Date.now() - fs.statSync(lf).mtimeMs > 5000; } catch { return false; } } // mid-write, or truncated by a crash
    if (lease) return leaseStale(cfg, lease, sys);
    return !sys.procAlive(rec.pid, rec.start); // no lease record: orphan of a crashed acquire unless its harness lives
  };
  return once() && once();
}

function withReclaimLock(cfg, fn) {
  const lock = `${dirs(cfg).leases}/reclaim.lock`;
  const t0 = Date.now();
  for (;;) {
    if (claimFile(lock, { pid: process.pid, at: Date.now() })) break;
    let stale = false;
    try { const st = fs.statSync(lock); const o = readJson(lock); stale = Date.now() - st.mtimeMs > 20000 || (o && o !== "bad" && o.pid && !realSys.pidExists(o.pid)); } catch { stale = false; }
    if (stale) unlink(lock);
    else if (Date.now() - t0 > 30000) throw new Error("reclaim lock timeout");
    else sleepSync(25);
  }
  try { return fn(); } finally { unlink(lock); }
}

/** Remove every resource file that names this lease id. */
export function sweepLease(cfg, id) {
  const d = dirs(cfg).leases;
  for (const n of fs.existsSync(d) ? fs.readdirSync(d) : []) {
    if (!isResource(n)) continue;
    const r = readJson(`${d}/${n}`);
    if (r && r !== "bad" && r.leaseId === id) unlink(`${d}/${n}`);
  }
}

function claimResource(cfg, name, content, sys) {
  const f = `${dirs(cfg).leases}/${name}.json`;
  for (let attempt = 0; attempt < 4; attempt++) {
    if (claimFile(f, content)) return { ok: true };
    const rec = readJson(f);
    if (rec === null) continue; // vanished meanwhile
    if (resourceStale(cfg, rec, f, sys)) {
      const id = rec !== "bad" && rec.leaseId;
      if (id && readJson(leaseFile(cfg, id))) endLease(cfg, id, "stale", sys);
      else withReclaimLock(cfg, () => {
        const again = readJson(f);
        if (again === "bad" || (again && again.leaseId === id && resourceStale(cfg, again, f, sys))) { if (id) sweepLease(cfg, id); unlink(f); }
      });
      continue;
    }
    return { ok: false, holder: rec === "bad" ? "?" : rec.leaseId, name };
  }
  return { ok: false, holder: "?", name };
}

// ---------------------------------------------------------------- planning
function provisioned(cfg) { return Object.entries(cfg.instances).filter(([, v]) => v.provisioned !== false).map(([k]) => k); }

export function candidates(cfg, mode, insts) {
  const all = provisioned(cfg);
  const pools = Object.keys(cfg.pools);
  const mk = (list) => ({ insts: [...list].sort(), pools: [...new Set(list.map((i) => cfg.instances[i].pool))].sort() });
  if (mode === "inst") {
    for (const i of insts) if (!cfg.instances[i]) throw new Error(`unknown instance ${i}`);
    return [mk(insts)];
  }
  if (mode === "pair") {
    return pools.map((p) => all.filter((i) => cfg.instances[i].pool === p)).filter((m) => m.length >= 2).map((m) => mk(m.slice(0, 2)));
  }
  // solo: P3 members first (W, X), then the rest in listing order
  const order = [...all.filter((i) => cfg.instances[i].pool === "P3"), ...all.filter((i) => cfg.instances[i].pool !== "P3")];
  return order.map((i) => mk([i]));
}

function preflight(cfg, cand, sys) {
  if (cfg.checkForeign) {
    for (const g of sys.listGames()) for (const i of cand.insts) {
      if (g.path.startsWith(norm(instDir(cfg, i)) + "/")) return `foreign WormsMayhem.exe (pid ${g.pid}) is running from instance ${i}`;
    }
  }
  if (cfg.checkPorts) {
    const b = sys.boundPorts();
    for (const p of cand.pools) for (let k = 0; k < cfg.poolSize; k++) {
      if (b.udp.has(cfg.pools[p] + k)) return `UDP port ${cfg.pools[p] + k} of pool ${p} is bound`;
    }
    for (const i of cand.insts) if (b.tcp.has(cfg.instances[i].oasis)) return `Oasis TCP port ${cfg.instances[i].oasis} of ${i} is listening`;
  }
  return null;
}

// ---------------------------------------------------------------- waiting list
// First come, first served: without it a request for 2 or more instances, which needs them free at the same moment,
// starves (2026-12-08: a pair waited over 4 h), and the fastest poller wins every one-instance hand-over. A request that
// finds its instances busy leaves a ticket in <state>/waiting and keeps its age while it polls; tryAcquire stays off
// the pools an older ticket of another agent asks for. A ticket not refreshed for TICKET_MS is ignored.
export const TICKET_MS = 60000;
const ticketKey = (req) => crypto.createHash("sha1").update(`${req.agent}|${req.purpose}`).digest("hex").slice(0, 16); // one request; its alternatives differ below
const ticketFile = (cfg, req) => `${cfg.state}/waiting/${ticketKey(req)}-${req.mode}${(req.insts || []).join("")}.json`;
const usable = (t, now) => t && t !== "bad" && now - t.seen < TICKET_MS;

export function refreshTicket(cfg, req, now = Date.now()) {
  if (!req.agent) return;
  const f = ticketFile(cfg, req);
  const old = readJson(f);
  const pools = [...new Set(candidates(cfg, req.mode, req.insts || []).flatMap((c) => c.pools))];
  fs.mkdirSync(path.dirname(f), { recursive: true });
  try { writeJson(f, { agent: req.agent, mode: req.mode, pools, since: usable(old, now) ? old.since : now, seen: now }); } catch { /* best effort */ }
}
/** Forget the request and its alternatives (the same agent and purpose on other instances). */
export function dropTicket(cfg, req) {
  if (!req.agent) return;
  let names; try { names = fs.readdirSync(`${cfg.state}/waiting`); } catch { return; }
  for (const n of names) if (n.startsWith(`${ticketKey(req)}-`) && n.endsWith(".json")) unlink(`${cfg.state}/waiting/${n}`);
}

/** The agent whose older request goes before `req` on one of cand's pools, or null. */
export function waitingAhead(cfg, req, cand, now = Date.now()) {
  let names; try { names = fs.readdirSync(`${cfg.state}/waiting`).filter((n) => n.endsWith(".json")); } catch { return null; }
  const mine = req.agent ? readJson(ticketFile(cfg, req)) : null;
  const since = usable(mine, now) ? mine.since : now;
  for (const n of names) {
    const t = readJson(`${cfg.state}/waiting/${n}`);
    if (usable(t, now) && t.agent !== req.agent && t.since < since && t.pools.some((p) => cand.pools.includes(p))) return t.agent;
  }
  return null;
}

// ---------------------------------------------------------------- acquire
/** One all-or-nothing attempt. req: {mode, insts, agent, purpose, maxMinutes|maxSeconds, hooks, guards, allowSix, crashAfter(test only)} */
export function tryAcquire(cfg, req, sys = realSys) {
  const D = dirs(cfg);
  for (const d of [D.leases, D.ended, D.runs]) fs.mkdirSync(d, { recursive: true });
  const me = self(sys);
  const need = req.mode === "pair" ? 2 : req.mode === "solo" ? 1 : req.insts.length;
  const cands = candidates(cfg, req.mode, req.insts || []);
  const reasons = [];
  let busy = false;
  for (const cand of cands) {
    if (cand.insts.length !== need && req.mode !== "inst") continue;
    const ahead = waitingAhead(cfg, req, cand);
    if (ahead) { busy = true; reasons.push(`${cand.insts.join("+")}: kept for ${ahead}, which asked first`); continue; }
    const id = newId();
    const content = (kind) => ({ leaseId: id, kind, pid: me.pid, start: me.start, at: new Date().toISOString() });
    const taken = [];
    let claims = 0;
    const take = (name, kind) => {
      const r = claimResource(cfg, name, content(kind), sys);
      if (r.ok) { taken.push(name); claims++; if (req.crashAfter && claims >= req.crashAfter) process.exit(9); }
      return r;
    };
    const giveBack = () => { for (const n of taken) { const f = `${D.leases}/${n}.json`; const r = readJson(f); if (r && r !== "bad" && r.leaseId === id) unlink(f); } };
    let fail = null;
    for (const p of cand.pools) { const r = take(`pool-${p}`, "pool"); if (!r.ok) { fail = r; break; } }
    if (!fail) for (const i of cand.insts) { const r = take(i, "inst"); if (!r.ok) { fail = r; break; } }
    const slots = [];
    // allowSix (--allow-six): this lease may also take slots maxGames+1..6, for load-insensitive checks such as the
    // harness smoke's two pairs plus a solo. Leases without it still stop at maxGames, so they never pass the cap.
    const cap = req.allowSix ? Math.max(cfg.maxGames, cfg.allowSixGames ?? 6) : cfg.maxGames;
    if (!fail) {
      for (let k = 0; k < cand.insts.length && !fail; k++) {
        let got = false;
        for (let n = 1; n <= cap && !got; n++) { if (slots.includes(n)) continue; const r = take(`slot-${n}`, "slot"); if (r.ok) { slots.push(n); got = true; } }
        if (!got) fail = { name: "slot", holder: "all slots busy" };
      }
    }
    if (fail) { giveBack(); busy = true; reasons.push(`${cand.insts.join("+")}: ${fail.name} held by ${fail.holder}`); continue; }
    const pf = preflight(cfg, cand, sys);
    if (pf) { giveBack(); reasons.push(`${cand.insts.join("+")}: ${pf}`); continue; }

    const maxMin = Math.min(req.maxMinutes ?? cfg.defaultMaxMinutes, cfg.capMaxMinutes);
    const durMs = req.maxSeconds ? req.maxSeconds * 1000 : maxMin * 60000;
    const now = Date.now();
    const pool = cand.pools[0];
    const ports = Object.fromEntries(cand.insts.map((i) => [i, { name: cfg.instances[i].name, oasis: cfg.instances[i].oasis, basePort: cfg.pools[cfg.instances[i].pool], dir: instDir(cfg, i), pos: cfg.instances[i].pos }]));
    const lease = {
      id, mode: req.mode, inst: cand.insts[0], insts: cand.insts, pair: cand.insts.length > 1 ? cand.insts : null,
      pool, pools: cand.pools, basePort: cfg.pools[pool], oasisPort: cfg.instances[cand.insts[0]].oasis, ports, slots,
      agent: req.agent || "", purpose: req.purpose || "",
      harnessPid: me.pid, harnessStart: me.start, watchdogPid: 0, watchdogStart: null, gamePid: 0, gameStart: null, games: [],
      acquired: new Date(now).toISOString(), deadline: new Date(now + durMs).toISOString(), heartbeat: null,
      restore: snapshot(cfg, id, cand.insts), hooks: req.hooks || [], guards: req.guards || {}, state: "leased", endReason: null,
    };
    claimFile(leaseFile(cfg, id), lease);
    dropTicket(cfg, req);
    return { ok: true, lease };
  }
  if (busy) refreshTicket(cfg, req); // a caller that gives up and retries within TICKET_MS keeps its place
  return { ok: false, error: busy ? "busy" : "refused", reasons };
}

function snapshot(cfg, id, insts) {
  const run = `${dirs(cfg).runs}/${id}`;
  fs.mkdirSync(run, { recursive: true });
  const r = { run, files: [], save: null };
  for (const i of insts) {
    for (const rel of ["Melange.ini", "local.cfg"]) {
      const src = `${instDir(cfg, i)}/${rel}`;
      if (!fs.existsSync(src)) continue;
      fs.mkdirSync(`${run}/${i}`, { recursive: true });
      const bak = `${run}/${i}/${rel}.before`;
      fs.copyFileSync(src, bak);
      r.files.push({ inst: i, path: src, backup: bak, sha256: sha256(src) });
    }
  }
  if (cfg.steamSave && fs.existsSync(cfg.steamSave)) {
    const bak = `${run}/SaveGame.xom.before`;
    fs.copyFileSync(cfg.steamSave, bak);
    const st = fs.statSync(cfg.steamSave);
    r.save = { path: cfg.steamSave, backup: bak, sha256: sha256(cfg.steamSave), size: st.size, mtimeMs: st.mtimeMs };
    // the durable sha-named backup; the first lease of a session (no other lease open) refreshes save-guard.json
    const others = fs.readdirSync(dirs(cfg).leases).filter((n) => /^lease-.*\.json$/.test(n) && n !== `lease-${id}.json`).length;
    try { r.save.guard = guardian.ensureSaveBackup(cfg, { freshSession: others === 0 }).backup; } catch { /* the per-lease copy still stands */ }
  }
  try { const f = `${run}/docs-before.json`; writeJson(f, guardian.listDocs(cfg)); r.docs = f; } catch { /* the listing is best effort */ }
  return r;
}

export async function acquire(cfg, req, { waitSec = 0, sys = realSys, onPoll } = {}) {
  const t0 = Date.now();
  for (;;) {
    const r = tryAcquire(cfg, req, sys);
    if (r.ok || Date.now() - t0 >= waitSec * 1000) return r;
    onPoll?.(r);
    await sleep(1500 + Math.random() * 500);
  }
}

// ---------------------------------------------------------------- watchdog start
export function startWatchdog(cfg, id, ptMjs, sys = realSys) {
  const child = spawn(process.execPath, [ptMjs, "watchdog", id], { detached: true, stdio: "ignore", windowsHide: true, env: process.env });
  child.unref();
  const f = leaseFile(cfg, id);
  const rec = readJson(f);
  if (!rec || rec === "bad") return null;
  rec.watchdogPid = child.pid;
  rec.watchdogStart = sys.procStart(child.pid);
  writeJson(f, rec);
  return child.pid;
}

// ---------------------------------------------------------------- end / release / reclaim
/** The games (from a listGames list) that run from one of the lease's instance folders. */
export function filterGames(cfg, lease, list) {
  const roots = (lease.insts || []).map((i) => norm(instDir(cfg, i)) + "/");
  return list.filter((g) => roots.some((r) => g.path.startsWith(r)));
}
export function gamesOf(cfg, lease, sys = realSys) {
  return filterGames(cfg, lease, sys.listGames());
}

function restoreAll(cfg, lease, sys, touch = () => {}) {
  const out = { files: [], save: null, hooks: [], plugins: [] };
  const r = lease.restore || {};
  for (const i of lease.insts || []) { // plugin sets from `pt deploy`: put back once the game is closed
    touch();
    try { const x = plugins.restore(`${instDir(cfg, i)}/Mods`, plugins.backupDirOf(r.run || `${dirs(cfg).runs}/${lease.id}`, i)); if (x.restored) out.plugins.push({ inst: i, ...x }); }
    catch (e) { out.plugins.push({ inst: i, error: String(e.message || e) }); }
  }
  for (const f of r.files || []) {
    try {
      const now = fs.existsSync(f.path) ? sha256(f.path) : null;
      if (now !== f.sha256) { fs.copyFileSync(f.backup, f.path); out.files.push({ path: f.path, restored: true }); }
    } catch (e) { out.files.push({ path: f.path, error: String(e.message || e) }); }
  }
  if (r.save) {
    try {
      const now = fs.existsSync(r.save.path) ? sha256(r.save.path) : null;
      if (now === r.save.sha256) out.save = { changed: false };
      else {
        const user = userGame(cfg, sys);
        if (user) out.save = { changed: true, restored: false, note: `user game running (${user.path}): save left alone` };
        else { guardian.restoreSave({ backup: r.save.backup, path: r.save.path, mtimeMs: r.save.mtimeMs }); out.save = { changed: true, restored: true }; }
      }
    } catch (e) { out.save = { error: String(e.message || e) }; }
  }
  // `pt launch` may have saved the user's Documents oasis_url.txt (the game deletes and rewrites it at every launch).
  try {
    const uf = readJson(`${r.run || `${dirs(cfg).runs}/${lease.id}`}/urlfile.json`);
    if (uf && uf !== "bad") {
      if (userGame(cfg, sys)) out.urlfile = { restored: false, note: "user game running: left alone" };
      else if (uf.backup && fs.existsSync(uf.backup)) { fs.copyFileSync(uf.backup, uf.path); out.urlfile = { restored: true }; }
      else { unlink(uf.path); out.urlfile = { restored: false, removed: true }; }
    }
  } catch (e) { out.urlfile = { error: String(e.message || e) }; }
  for (const i of lease.insts || []) { // a killed game never runs its own cleanup: its URL file would point at a dead port
    const uf = `${instDir(cfg, i)}/Melange/oasis_url.txt`;
    try { if (fs.existsSync(uf)) { fs.unlinkSync(uf); (out.staleUrl ??= []).push(i); } } catch { /* locked */ }
  }
  for (const h of lease.hooks || []) {
    try {
      const x = spawnSync(h[0], h.slice(1), { env: { ...process.env, PT_LEASE: lease.id }, timeout: 60000, windowsHide: true, encoding: "utf8" });
      out.hooks.push({ cmd: h, status: x.status });
    } catch (e) { out.hooks.push({ cmd: h, error: String(e.message || e) }); }
  }
  return out;
}

/** The guardian's verdict at the end of a lease: a touched save or a changed Documents listing fails the run. */
function guardVerdict(cfg, lease, restored, sys) {
  const v = {};
  const failures = [];
  if (restored.save?.changed) {
    if (restored.save.restored) {
      v.saveTouched = true;
      failures.push("the real SaveGame.xom changed with no user game running (restored from backup)");
      for (const o of listLeases(cfg, sys)) { // every open run of the session is suspect
        if (o.id === lease.id) continue;
        try { fs.mkdirSync(`${dirs(cfg).runs}/${o.id}`, { recursive: true }); writeJson(`${dirs(cfg).runs}/${o.id}/save-touched.json`, { by: lease.id, at: new Date().toISOString() }); } catch { /* best effort */ }
      }
    } else failures.push("the real SaveGame.xom changed while the user's game runs: left alone, not restored");
  } else if (restored.save?.error) failures.push(`save guard error: ${restored.save.error}`);
  try {
    const before = lease.restore?.docs && readJson(lease.restore.docs);
    if (before && before !== "bad") {
      const diff = guardian.diffDocs(before, guardian.listDocs(cfg));
      if (Object.keys(diff).length) {
        v.docsChanged = { ...diff, userGameRunning: !!userGame(cfg, sys), otherLeases: listLeases(cfg, sys).filter((o) => o.id !== lease.id).map((o) => o.id) };
        failures.push(`Documents replays/logs changed: ${Object.entries(diff).map(([k, x]) => `${k} +${x.counts.added} -${x.counts.removed} ~${x.counts.changed}`).join(", ")}`);
      }
    }
  } catch (e) { failures.push(`docs guard error: ${String(e.message || e)}`); }
  if (failures.length) { v.failed = true; v.failures = failures; }
  return v;
}

/**
 * Is a teardown claim (ending-<id>.json) abandoned? Only when the process that wrote it is gone (PID plus start time, so a
 * reused PID never counts), or the claim has not been refreshed for markStaleSec (default 15 min: a hung teardown).
 * A live teardown refreshes its claim at every step. It used to be judged by age alone (120 s): on 2026-11-26 a slow
 * teardown of gt-st-2's W lease (kill 23:09:20, end 23:13:30) was taken over by gt-ld-2's acquire at 23:12:29. The new
 * lease deployed and launched while the old teardown was still restoring, which put back W's old Melange.ini (Rules.Dir,
 * the Your-settings keys), removed the new lease's va-probe and half-copied the earlier kindjal folder into Mods. The game
 * then loaded Kindjal's clones with missing meshes and crashed (c0000005 at WormsMayhem.exe+0x2b6b69) at its first turn.
 */
export function markStale(cfg, mark, sys = realSys, now = Date.now()) {
  let st;
  try { st = fs.statSync(mark); } catch { return false; } // gone: nothing to take over
  const m = readJson(mark);
  if (now - st.mtimeMs > (cfg.markStaleSec ?? 900) * 1000) return true;
  if (!m || m === "bad") return now - st.mtimeMs > 5000; // mid-write, or truncated by a crash
  if (!m.pid) return false;
  return m.start ? !sys.procAlive(m.pid, m.start) : !sys.pidExists(m.pid);
}

/** Idempotent teardown: kill the games, restore, record endReason, free every file. Safe to call from anywhere. */
export function endLease(cfg, id, reason, sys = realSys, { fallback = null } = {}) {
  const D = dirs(cfg);
  const mark = `${D.leases}/ending-${id}.json`;
  const me = self(sys);
  const claim = () => claimFile(mark, { pid: me.pid, start: me.start, at: Date.now() });
  if (!claim()) {
    if (!markStale(cfg, mark, sys)) return { ok: true, already: true };
    unlink(mark); if (!claim()) return { ok: true, already: true };
  }
  const touch = () => { try { const t = new Date(); fs.utimesSync(mark, t, t); } catch { /* gone */ } };
  try {
    let lease = readJson(leaseFile(cfg, id));
    if ((!lease || lease === "bad") && fallback && !fs.existsSync(`${D.ended}/${id}.json`)) lease = fallback; // record deleted under a live game
    if (!lease || lease === "bad") { sweepLease(cfg, id); return { ok: true, orphan: true }; }
    const games = gamesOf(cfg, lease, sys);
    const killed = games.map((g) => g.pid);
    for (const g of games) sys.killTree(g.pid);
    touch();
    const killedAt = lease.killedAt || (games.length ? new Date().toISOString() : null); // the watchdog's fast guard kill sets lease.killedAt
    // The lease's games still running once `pids` are gone or 15 s have passed (one process scan per poll).
    const waitGone = (pids) => {
      let now = gamesOf(cfg, lease, sys);
      for (let i = 0; i < 30 && now.some((g) => pids.includes(g.pid)); i++) { touch(); sleepSync(500); now = gamesOf(cfg, lease, sys); }
      return now;
    };
    // A game of the lease's instances that is still (or newly) there is killed too: a launch that raced the teardown is
    // the lease's game. gt-ld-2 f4 (2026-11-27): the freeze guard's teardown started 7 s before the scenario's relaunch
    // of W; that game was recorded as a survivor, never killed, played 13 CPU demo matches and kept W busy for an hour.
    const killAll = (list) => {
      for (const g of list) { sys.killTree(g.pid); if (!killed.includes(g.pid)) killed.push(g.pid); }
      return waitGone(list.map((g) => g.pid));
    };
    let left = waitGone(killed);
    for (let r = 0; r < 3 && left.length; r++) left = killAll(left);
    touch();
    let restored = restoreAll(cfg, lease, sys, touch);
    touch();
    const after = gamesOf(cfg, lease, sys); // a launch that passed its ending check just before the claim
    if (after.length) { left = killAll(after); restored = restoreAll(cfg, lease, sys, touch); touch(); } // it wrote its ini at launch: restore again
    const verdict = guardVerdict(cfg, lease, restored, sys);
    const det = readJson(`${D.runs}/${id}/detached.json`); // peers ended on purpose by `pt kill` (lib/peerkill.mjs)
    const ended = { ...lease, state: "ended", endReason: reason, ended: new Date().toISOString(), killed: [...new Set([...(lease.guardKilled || []), ...killed])], killedAt, survivors: left.map((g) => g.pid), restored, ...(det && det !== "bad" ? { detached: det } : {}), ...verdict };
    writeJson(`${D.ended}/${id}.json`, ended);
    sweepLease(cfg, id);
    unlink(leaseFile(cfg, id));
    return { ok: true, ended };
  } finally { unlink(mark); }
}

export function listLeases(cfg, sys = realSys) {
  const d = dirs(cfg).leases;
  const out = [];
  for (const n of fs.existsSync(d) ? fs.readdirSync(d) : []) {
    if (!/^lease-.*\.json$/.test(n)) continue;
    const l = readJson(`${d}/${n}`);
    if (l && l !== "bad") out.push({ ...l, stale: leaseStale(cfg, l, sys) });
  }
  return out;
}

/** End every stale lease and delete orphan resource files. Returns what was reclaimed. */
export function reclaim(cfg, sys = realSys, filter = null) {
  const done = [];
  for (const l of listLeases(cfg, sys)) {
    if (!l.stale) continue;
    if (filter && l.id !== filter && !l.insts.includes(filter)) continue;
    if (!leaseStale(cfg, readJson(leaseFile(cfg, l.id)), sys)) continue; // fresh read: it may have just recorded its watchdog
    const r = endLease(cfg, l.id, "stale", sys);
    done.push({ id: l.id, insts: l.insts, ok: r.ok, restored: r.ended?.restored });
  }
  const d = dirs(cfg).leases;
  for (const n of fs.existsSync(d) ? fs.readdirSync(d) : []) {
    if (!isResource(n)) continue;
    const f = `${d}/${n}`;
    const rec = readJson(f);
    if (rec === null) continue;
    if (filter && !(rec !== "bad" && (rec.leaseId === filter || n === `${filter}.json`))) continue;
    if (resourceStale(cfg, rec, f, sys)) { withReclaimLock(cfg, () => { if (resourceStale(cfg, readJson(f) ?? "bad", f, sys)) unlink(f); }); done.push({ orphan: n }); }
  }
  return done;
}

/**
 * The live lease named by `id`, else (no id given) the one holding `inst`. A given id never falls back to the instance:
 * an ended lease id plus `--inst C` used to resolve to whichever lease holds C now (seen 2026-11-26: another agent's
 * `pt flow` with its ended lease launched and drove C and D under va-10's new lease 4 s after it was acquired).
 */
export function findLease(cfg, { id, inst }, sys = realSys) {
  return listLeases(cfg, sys).find((l) => (id ? l.id === id : !!inst && l.insts.includes(inst))) || null;
}
