// pt kill (lib/peerkill.mjs): one game of a pair ends, the other keeps running under the lease, the evidence is copied,
// the save guardian still restores at the end. Driven in-process with a fake OS probe, as guards.test.mjs.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import crypto from "node:crypto";
import realSys from "../lib/sys.mjs";
import * as L from "../lib/lease.mjs";
import * as G from "../lib/game.mjs";
import { loadConfig, instDir } from "../lib/config.mjs";
import { runWatchdog } from "../lib/watchdog.mjs";
import { killPeer, readDetached, detachedPids } from "../lib/peerkill.mjs";

function mkcfg() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-kill-")).replace(/\\/g, "/");
  const inst = (name, pool, oasis) => ({ name, pool, oasis, pos: [0, 0] });
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/SaveGame.xom`, steamInstallDir: `${root}/steam`,
    documents: `${root}/docs`, checkForeign: false, checkPorts: false, exitGraceSec: 1, staleGraceSec: 60,
    instances: { A: inst("HostA", "P1", 8811), B: inst("JoinB", "P1", 8812), C: inst("HostC", "P2", 8813) },
  };
  for (const i of Object.keys(raw.instances)) {
    fs.mkdirSync(`${raw.testenv}/${i}/Melange`, { recursive: true });
    fs.writeFileSync(`${raw.testenv}/${i}/Melange.ini`, `[LocalNet]\nName=${raw.instances[i].name}\n`);
    fs.writeFileSync(`${raw.testenv}/${i}/Melange/Melange.log`, `log of ${i}\n`);
  }
  fs.writeFileSync(raw.steamSave, crypto.randomBytes(256));
  const file = `${root}/pt-config.json`;
  fs.writeFileSync(file, JSON.stringify(raw));
  return loadConfig({ PT_CONFIG: file });
}
let nextPid = 700001;
function fakeSys() {
  const s = {
    games: [], killed: [],
    spawnGame(dir) { const g = { pid: nextPid++, start: `t${nextPid}`, path: `${L.norm(dir)}/wormsmayhem.exe`, dead: false }; s.games.push(g); return g; },
    listGames: () => s.games.filter((g) => !g.dead).map(({ pid, start, path: p }) => ({ pid, start, path: p })),
    boundPorts: () => ({ udp: new Set(), tcp: new Set() }),
    procStart: (pid) => (pid === process.pid ? realSys.procStart(pid) : s.games.find((g) => g.pid === pid && !g.dead)?.start ?? null),
    pidExists: (pid) => pid === process.pid || s.games.some((g) => g.pid === pid && !g.dead),
    procAlive: (pid, start) => s.pidExists(pid) && (!start || s.procStart(pid) === start),
    killTree: (pid) => { s.killed.push(pid); for (const g of s.games) if (g.pid === pid) g.dead = true; },
  };
  return s;
}
const ownWatchdog = (cfg, id) => { const f = L.leaseFile(cfg, id); const o = L.readJson(f); o.watchdogPid = process.pid; L.writeJson(f, o); };

function pair(guards = { on: true }) {
  const cfg = mkcfg(), sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["A", "B"], guards }, sys);
  assert.ok(r.ok, JSON.stringify(r));
  ownWatchdog(cfg, r.lease.id);
  const a = sys.spawnGame(instDir(cfg, "A")), b = sys.spawnGame(instDir(cfg, "B"));
  return { cfg, sys, id: r.lease.id, a, b };
}

test("pt kill: refused without guards, on a solo lease, for an instance outside the lease", () => {
  const { cfg, sys, id } = pair({});
  assert.match(killPeer(cfg, { id, inst: "B" }, sys).error, /no guards/);
  assert.match(killPeer(cfg, { id, inst: "C" }, sys).error, /not in lease/);
  const s = L.tryAcquire(cfg, { mode: "inst", insts: ["C"], guards: { on: true } }, sys);
  assert.match(killPeer(cfg, { id: s.lease.id, inst: "C" }, sys).error, /solo lease/);
});

test("pt kill: B ends, A runs on under the lease (no peer-exit), evidence copied, the lease end restores the save", async () => {
  const { cfg, sys, id, a, b } = pair();
  const wd = runWatchdog(cfg, id, sys, { tickMs: 50 });
  await L.sleep(300);
  assert.equal(L.readJson(L.leaseFile(cfg, id)).games.length, 2);
  const r = killPeer(cfg, { id, inst: "b" }, sys);
  assert.equal(r.ok, true, JSON.stringify(r));
  assert.deepEqual(r.killed, [b.pid]);
  assert.deepEqual(r.survivors, [a.pid]);
  assert.equal(b.dead, true);
  assert.ok(fs.existsSync(`${r.evidence}/Melange.log`) && fs.existsSync(`${r.evidence}/kill.json`));
  assert.deepEqual([...detachedPids(cfg, id)], [b.pid]);
  assert.equal(readDetached(cfg, id).B.reason, "pt kill");
  await L.sleep(800); // many watchdog ticks: the lease must stay alive
  const live = L.readJson(L.leaseFile(cfg, id));
  assert.ok(live && live !== "bad" && live.state !== "ended", "lease intact");
  assert.equal(a.dead, false, "A still runs");
  // the save changes under the lease (a stray write): the end restores it, as for any lease
  const before = fs.readFileSync(cfg.steamSave);
  fs.writeFileSync(cfg.steamSave, crypto.randomBytes(256));
  const e = L.endLease(cfg, id, "released", sys);
  await wd;
  assert.equal(e.ended.restored.save.changed, true);
  assert.equal(e.ended.restored.save.restored, true);
  assert.deepEqual(fs.readFileSync(cfg.steamSave), before);
  assert.deepEqual(e.ended.detached.B.pids, [b.pid]);
  assert.equal(a.dead, true, "the end kills the survivor");
});

test("pt kill: after a planned kill of C, an unplanned crash of B is still a peer-exit", async () => {
  const cfg = mkcfg(), sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["A", "B", "C"], guards: { on: true } }, sys);
  ownWatchdog(cfg, r.lease.id);
  const a = sys.spawnGame(instDir(cfg, "A")), b = sys.spawnGame(instDir(cfg, "B")), c = sys.spawnGame(instDir(cfg, "C"));
  const wd = runWatchdog(cfg, r.lease.id, sys, { tickMs: 50 });
  await L.sleep(300);
  assert.equal(killPeer(cfg, { id: r.lease.id, inst: "C" }, sys).ok, true);
  await L.sleep(300);
  assert.notEqual(L.readJson(L.leaseFile(cfg, r.lease.id)), null);
  b.dead = true; // an unplanned crash of B
  assert.deepEqual(await wd, { ended: "peer-exit" });
  assert.equal(a.dead, true);
  void c; void G;
});
