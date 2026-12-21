// The detached watchdog (`pt watchdog <leaseId>`), spawned by `pt lease`. Survives the agent's turn ending.
// Every 2 s: heartbeat; finds the leased instances' WormsMayhem.exe by ExecutablePath; kills by pid at the deadline;
// a pair dies together (unless one peer was ended on purpose by `pt kill`); records endReason; runs the restore hook (ini/cfg/save + lease hooks) through endLease.
// lib/guards.mjs (default export async (lease, ctx) => {kill, reason} | null) holds the match guards; the tick is 1 s so a
// guard (water, worms, results) fires within about 2 s of the probe line that shows it. A guard kill is written into the
// lease record (guardFired, guardState) before the teardown, so the ended record names the guard that fired.
import fs from "node:fs";
import os from "node:os";
import realSys from "./sys.mjs";
import { readJson, writeJson, leaseFile, endLease, gamesOf, filterGames, sleep, dirs } from "./lease.mjs";
import { detachedPids } from "./peerkill.mjs";

async function loadGuards() {
  try { return (await import("./guards.mjs")).default; } catch { return null; }
}

export async function runWatchdog(cfg, id, sys = realSys, { tickMs = 1000 } = {}) {
  const file = leaseFile(cfg, id);
  let rec = null;
  for (let i = 0; i < 100; i++) { // wait until the parent has recorded us as the watchdog
    rec = readJson(file);
    if (!rec) return { exited: "no-lease" };
    if (rec !== "bad" && rec.watchdogPid === process.pid) break;
    await sleep(100);
  }
  if (!rec || rec === "bad" || rec.watchdogPid !== process.pid) return { exited: "not-owner" };
  // Above normal priority: with every core busy (four games, builds) a normal-priority pass took 8.8 s on 2026-11-26,
  // and the guards are only as quick as this loop. The watchdog sleeps most of the time, so it costs the games nothing.
  try { os.setPriority(0, os.constants.priority.PRIORITY_ABOVE_NORMAL); } catch { /* not allowed: run at normal */ }
  const guards = await loadGuards();
  const tracked = new Map(); // pid -> {pid, start, inst}
  let lastScan = 0;
  let scanning = null; // a background process scan in flight
  let maxTickMs = 0;
  let guardMs = 0;
  let exitedAt = 0;
  const finish = (reason, fallback = null) => { endLease(cfg, id, reason, sys, { fallback }); return { ended: reason }; };
  const endedFile = `${dirs(cfg).ended}/${id}.json`;
  const ending = () => fs.existsSync(`${dirs(cfg).leases}/ending-${id}.json`) || fs.existsSync(endedFile);
  let last = rec;

  for (;;) {
    rec = readJson(file);
    if (!rec) {
      // Released or reclaimed by someone else (an ended record exists): nothing to do. Otherwise the record was deleted
      // under us: tear down from the last copy we saw, so a leased game never outlives its lease.
      if (ending()) return { exited: "lease-gone" };
      await sleep(200);
      if (ending() || readJson(file)) continue;
      return finish("lease-gone", last);
    }
    if (rec === "bad") { await sleep(tickMs); continue; }
    if (rec.state === "ended") return { exited: "ended" };
    last = rec;
    const now = Date.now();

    const applyScan = (live) => {
      const alive = new Set(live.map((g) => g.pid));
      for (const g of live) if (!tracked.has(g.pid)) tracked.set(g.pid, { pid: g.pid, start: g.start, dead: false });
      // A scan that times out on a loaded box (a GPU hang stalls WMI) comes back empty: it must not mark a live game
      // dead, or the lease ends as "game-exited" 60 s later and kills the game it thought gone (gt-ch-1, 2026-11-27).
      for (const t of tracked.values()) if (!alive.has(t.pid) && !sys.pidExists(t.pid)) t.dead = true;
    };
    if (!scanning && now - lastScan >= (tracked.size ? 10000 : 4000)) {
      lastScan = now;
      // The process scan is a PowerShell call (0.5 s idle, several seconds on a loaded machine). Run it in the background
      // when the OS probe can, so a slow scan never delays the guards (measured on W: a water line seen 4 s late).
      if (sys.listGamesAsync) {
        const lease = rec;
        scanning = sys.listGamesAsync().then((all) => applyScan(filterGames(cfg, lease, all)), () => { /* next scan */ }).finally(() => { scanning = null; });
      } else applyScan(gamesOf(cfg, rec, sys));
    }
    for (const t of tracked.values()) if (!t.dead && !sys.pidExists(t.pid)) t.dead = true;

    if (now >= Date.parse(rec.deadline)) return finish("deadline");

    if (guards) {
      let g = null;
      const g0 = Date.now();
      try { g = await guards(rec, { cfg, sys, tracked }); } catch { /* guards never stop the watchdog */ }
      guardMs = Date.now() - g0;
      if (g?.kill) {
        // Fast path: kill the games this watchdog already matched by path (listGames, at most 10 s ago, and alive now)
        // before the teardown's own process scan, which costs about a second of PowerShell. TerminateProcess directly: taskkill /T
        // took 3.6 s on a loaded machine (W, 2026-11-26). endLease still runs killTree on anything left.
        const fast = [];
        for (const t of tracked.values()) if (!t.dead && sys.pidExists(t.pid)) { try { (sys.killNow || sys.killTree)(t.pid); fast.push(t.pid); } catch { /* the teardown retries */ } }
        if (fast.length) { rec.killedAt = new Date().toISOString(); rec.guardKilled = fast; }
        if (sys.killNow && sys.killChildren) for (const pid of fast) { try { sys.killChildren(pid); } catch { /* best effort */ } } // helpers the game started
        try { writeJson(file, rec); } catch { /* the ended record falls back to the last tick */ }
        return finish(g.reason || "guard");
      }
    }

    const live = [...tracked.values()].filter((t) => !t.dead);
    const dead = [...tracked.values()].filter((t) => t.dead);
    // a lone survivor would reach results; a peer ended on purpose by `pt kill` (lib/peerkill.mjs, its pids recorded in
    // <run>/detached.json before the kill) is not a peer exit: the others run on under the lease and its guards
    if (dead.length && live.length && (rec.insts || []).length > 1) {
      const det = dead.length ? detachedPids(cfg, id) : new Set();
      if (dead.some((t) => !det.has(t.pid))) return finish("peer-exit");
    }
    if (tracked.size && !live.length) {
      exitedAt ||= now;
      if (now - exitedAt >= cfg.exitGraceSec * 1000) return finish("game-exited");
    } else exitedAt = 0;

    rec.heartbeat = new Date(now).toISOString();
    const passMs = Date.now() - now;
    if (passMs > maxTickMs) { maxTickMs = passMs; rec.slowestPass = { ms: passMs, guardMs, at: new Date(now).toISOString() }; }
    rec.maxTickMs = maxTickMs; // the slowest watchdog pass so far (a guard can be late by this much)
    rec.games = [...tracked.values()].map(({ pid, start, dead: d }) => ({ pid, start, dead: d }));
    rec.gamePid = live[0]?.pid || 0;
    rec.gameStart = live[0]?.start || null;
    rec.state = live.length ? "running" : "leased";
    // Never resurrect a record that `pt release` (another process) is tearing down or has just deleted.
    if (!ending() && fs.existsSync(file)) {
      try { writeJson(file, rec); last = rec; } catch { /* retry next tick */ }
      if (fs.existsSync(endedFile)) { try { fs.unlinkSync(file); } catch { /* gone */ } }
    }
    await sleep(tickMs);
  }
}
