// The detached watchdog (`pt watchdog <leaseId>`), spawned by `pt lease`. Survives the agent's turn ending.
// Every 2 s: heartbeat; finds the leased instances' WormsMayhem.exe by ExecutablePath; kills by pid at the deadline;
// a pair dies together; records endReason; runs the restore hook (ini/cfg/save + lease hooks) through endLease.
// Optional lib/guards.mjs (default export async (lease, ctx) => {kill, reason} | null) plugs in match guards.
import realSys from "./sys.mjs";
import { readJson, writeJson, leaseFile, endLease, gamesOf, sleep } from "./lease.mjs";

async function loadGuards() {
  try { return (await import("./guards.mjs")).default; } catch { return null; }
}

export async function runWatchdog(cfg, id, sys = realSys, { tickMs = 2000 } = {}) {
  const file = leaseFile(cfg, id);
  let rec = null;
  for (let i = 0; i < 100; i++) { // wait until the parent has recorded us as the watchdog
    rec = readJson(file);
    if (!rec) return { exited: "no-lease" };
    if (rec !== "bad" && rec.watchdogPid === process.pid) break;
    await sleep(100);
  }
  if (!rec || rec === "bad" || rec.watchdogPid !== process.pid) return { exited: "not-owner" };
  const guards = await loadGuards();
  const tracked = new Map(); // pid -> {pid, start, inst}
  let lastScan = 0;
  let exitedAt = 0;
  const finish = (reason) => { endLease(cfg, id, reason, sys); return { ended: reason }; };

  for (;;) {
    rec = readJson(file);
    if (!rec) return { exited: "lease-gone" };
    if (rec === "bad") { await sleep(tickMs); continue; }
    if (rec.state === "ended") return { exited: "ended" };
    const now = Date.now();

    if (now - lastScan >= (tracked.size ? 10000 : 4000)) {
      lastScan = now;
      const live = gamesOf(cfg, rec, sys);
      const alive = new Set(live.map((g) => g.pid));
      for (const g of live) if (!tracked.has(g.pid)) tracked.set(g.pid, { pid: g.pid, start: g.start, dead: false });
      for (const t of tracked.values()) if (!alive.has(t.pid)) t.dead = true;
    } else {
      for (const t of tracked.values()) if (!t.dead && !sys.pidExists(t.pid)) t.dead = true;
    }

    if (now >= Date.parse(rec.deadline)) return finish("deadline");

    if (guards) {
      try { const g = await guards(rec, { cfg, sys, tracked }); if (g?.kill) return finish(g.reason || "guard"); } catch { /* guards never stop the watchdog */ }
    }

    const live = [...tracked.values()].filter((t) => !t.dead);
    const dead = [...tracked.values()].filter((t) => t.dead);
    if (dead.length && live.length && (rec.insts || []).length > 1) return finish("peer-exit"); // a lone survivor would reach results
    if (tracked.size && !live.length) {
      exitedAt ||= now;
      if (now - exitedAt >= cfg.exitGraceSec * 1000) return finish("game-exited");
    } else exitedAt = 0;

    rec.heartbeat = new Date(now).toISOString();
    rec.games = [...tracked.values()].map(({ pid, start, dead: d }) => ({ pid, start, dead: d }));
    rec.gamePid = live[0]?.pid || 0;
    rec.gameStart = live[0]?.start || null;
    rec.state = live.length ? "running" : "leased";
    try { writeJson(file, rec); } catch { /* retry next tick */ }
    await sleep(tickMs);
  }
}
