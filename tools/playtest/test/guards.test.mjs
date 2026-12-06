// Refusal and watchdog end paths, driven in-process with a fake OS probe (no real games, ports or processes).
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import crypto from "node:crypto";
import realSys from "../lib/sys.mjs";
import * as L from "../lib/lease.mjs";
import { loadConfig, instDir } from "../lib/config.mjs";
import { runWatchdog } from "../lib/watchdog.mjs";

function mkcfg(extra = {}) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-guard-")).replace(/\\/g, "/");
  const inst = (name, pool, oasis) => ({ name, pool, oasis, pos: [0, 0] });
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/SaveGame.xom`, steamInstallDir: `${root}/steam`,
    documents: `${root}/docs`, checkForeign: true, checkPorts: true, exitGraceSec: 1, staleGraceSec: 60,
    instances: { A: inst("HostA", "P1", 8811), B: inst("JoinB", "P1", 8812), C: inst("HostC", "P2", 8813), D: inst("JoinD", "P2", 8814), W: inst("SoloW", "P3", 8815) },
    ...extra,
  };
  for (const i of Object.keys(raw.instances)) {
    fs.mkdirSync(`${raw.testenv}/${i}`, { recursive: true });
    fs.writeFileSync(`${raw.testenv}/${i}/Melange.ini`, `[LocalNet]\nName=${raw.instances[i].name}\n`);
  }
  fs.writeFileSync(raw.steamSave, crypto.randomBytes(256));
  const file = `${root}/pt-config.json`;
  fs.writeFileSync(file, JSON.stringify(raw));
  return loadConfig({ PT_CONFIG: file });
}

let nextPid = 900001;
function fakeSys() {
  const s = {
    games: [], udp: new Set(), tcp: new Set(), killed: [],
    spawnGame(dir) { const g = { pid: nextPid++, start: `t${nextPid}`, path: `${L.norm(dir)}/wormsmayhem.exe`, dead: false }; s.games.push(g); return g; },
    listGames: () => s.games.filter((g) => !g.dead).map(({ pid, start, path: p }) => ({ pid, start, path: p })),
    boundPorts: () => ({ udp: s.udp, tcp: s.tcp }),
    procStart: (pid) => (pid === process.pid ? realSys.procStart(pid) : s.games.find((g) => g.pid === pid && !g.dead)?.start ?? null),
    pidExists: (pid) => pid === process.pid || s.games.some((g) => g.pid === pid && !g.dead),
    procAlive: (pid, start) => s.pidExists(pid) && (!start || s.procStart(pid) === start),
    killTree: (pid) => { s.killed.push(pid); for (const g of s.games) if (g.pid === pid) g.dead = true; },
  };
  return s;
}
const resources = (cfg) => fs.readdirSync(`${cfg.state}/leases`).filter((n) => n.endsWith(".json") && !n.startsWith("lease-")).sort();
const ownWatchdog = (cfg, id) => { const f = L.leaseFile(cfg, id); const o = L.readJson(f); o.watchdogPid = process.pid; L.writeJson(f, o); };
const ended = (cfg, id) => L.readJson(`${cfg.state}/ended/${id}.json`);

test("config defaults: pools, Oasis ports, maxGames", () => {
  const c = loadConfig({});
  assert.deepEqual(c.pools, { P1: 47700, P2: 47800, P3: 47900 });
  assert.deepEqual(Object.fromEntries(Object.entries(c.instances).filter(([, v]) => v.provisioned !== false).map(([k, v]) => [k, [v.pool, v.oasis]])),
    { A: ["P1", 8811], B: ["P1", 8812], C: ["P2", 8813], D: ["P2", 8814], W: ["P3", 8815] });
  assert.equal(c.maxGames, 4);
  assert.equal(c.instances.D.name, "JoinD");
});

test("an instance with a foreign WormsMayhem running is refused; the pair moves on to P2", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  sys.spawnGame(instDir(cfg, "A")); // the user's own run from A, with no lease
  const exact = L.tryAcquire(cfg, { mode: "inst", insts: ["A"] }, sys);
  assert.equal(exact.ok, false);
  assert.equal(exact.error, "refused");
  assert.match(exact.reasons.join(), /foreign WormsMayhem\.exe .* instance A/);
  assert.deepEqual(resources(cfg), [], "a refusal must give everything back");
  const pair = L.tryAcquire(cfg, { mode: "pair", insts: [] }, sys);
  assert.equal(pair.ok, true, JSON.stringify(pair));
  assert.equal(pair.lease.pool, "P2");
  assert.deepEqual(resources(cfg), ["C.json", "D.json", "pool-P2.json", "slot-1.json", "slot-2.json"]);
  L.endLease(cfg, pair.lease.id, "released", sys);
  assert.deepEqual(resources(cfg), []);
});

test("a pool with a bound UDP port, or an instance whose Oasis TCP port listens, is refused", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  sys.udp.add(47703);
  const pair = L.tryAcquire(cfg, { mode: "pair", insts: [] }, sys);
  assert.equal(pair.ok, true);
  assert.equal(pair.lease.pool, "P2", "P1 has 47703 bound");
  L.endLease(cfg, pair.lease.id, "released", sys);
  sys.udp.add(47807);
  const none = L.tryAcquire(cfg, { mode: "pair", insts: [] }, sys);
  assert.equal(none.ok, false);
  assert.equal(none.error, "refused");
  assert.match(none.reasons.join(";"), /UDP port 47703 of pool P1/);
  assert.match(none.reasons.join(";"), /UDP port 47807 of pool P2/);
  assert.deepEqual(resources(cfg), []);
  sys.udp.clear();
  sys.tcp.add(8815);
  const solo = L.tryAcquire(cfg, { mode: "solo", insts: [] }, sys);
  assert.equal(solo.ok, true);
  assert.deepEqual(solo.lease.insts, ["A"], "W's Oasis port 8815 is taken, so solo falls through to A");
  L.endLease(cfg, solo.lease.id, "released", sys);
  assert.deepEqual(resources(cfg), []);
});

test("watchdog: when one peer of a pair exits, the other is killed (peer-exit)", async () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "pair", insts: [] }, sys);
  assert.ok(r.ok);
  ownWatchdog(cfg, r.lease.id);
  const a = sys.spawnGame(instDir(cfg, "A"));
  const b = sys.spawnGame(instDir(cfg, "B"));
  const wd = runWatchdog(cfg, r.lease.id, sys, { tickMs: 50 });
  await L.sleep(400);
  assert.equal(L.readJson(L.leaseFile(cfg, r.lease.id)).games.length, 2, "both games tracked");
  b.dead = true; // B crashed or was closed
  assert.deepEqual(await wd, { ended: "peer-exit" });
  assert.equal(a.dead, true);
  const e = ended(cfg, r.lease.id);
  assert.equal(e.endReason, "peer-exit");
  assert.deepEqual(e.killed, [a.pid]);
  assert.deepEqual(e.survivors, []);
  assert.deepEqual(resources(cfg), []);
});

test("watchdog: the lease ends with game-exited once the game has been gone for exitGraceSec", async () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  ownWatchdog(cfg, r.lease.id);
  const g = sys.spawnGame(instDir(cfg, "W"));
  fs.writeFileSync(`${instDir(cfg, "W")}/Melange.ini`, "[rewritten at exit]\n");
  const t0 = Date.now();
  const wd = runWatchdog(cfg, r.lease.id, sys, { tickMs: 50 });
  await L.sleep(300);
  g.dead = true;
  assert.deepEqual(await wd, { ended: "game-exited" });
  assert.ok(Date.now() - t0 >= 1000, "waited the grace period");
  assert.equal(ended(cfg, r.lease.id).endReason, "game-exited");
  assert.equal(fs.readFileSync(`${instDir(cfg, "W")}/Melange.ini`, "utf8"), "[LocalNet]\nName=SoloW\n", "restored on this path too");
  assert.deepEqual(resources(cfg), []);
});

test("watchdog: a lease record deleted under a live game still kills it and frees everything (lease-gone)", async () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  ownWatchdog(cfg, r.lease.id);
  const g = sys.spawnGame(instDir(cfg, "W"));
  const wd = runWatchdog(cfg, r.lease.id, sys, { tickMs: 50 });
  await L.sleep(300);
  fs.unlinkSync(L.leaseFile(cfg, r.lease.id));
  assert.deepEqual(await wd, { ended: "lease-gone" });
  assert.equal(g.dead, true);
  assert.equal(ended(cfg, r.lease.id).endReason, "lease-gone");
  assert.deepEqual(resources(cfg), []);
});

test("watchdog: after `pt release` the watchdog stops and never recreates the record", async () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  ownWatchdog(cfg, r.lease.id);
  sys.spawnGame(instDir(cfg, "W"));
  const wd = runWatchdog(cfg, r.lease.id, sys, { tickMs: 50 });
  await L.sleep(300);
  L.endLease(cfg, r.lease.id, "released", sys);
  assert.deepEqual(await wd, { exited: "lease-gone" });
  await L.sleep(200);
  assert.equal(fs.existsSync(L.leaseFile(cfg, r.lease.id)), false);
  assert.equal(ended(cfg, r.lease.id).endReason, "released");
});

test("save guard: a changed save is restored, except while a game from the Steam install runs", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const sha = () => crypto.createHash("sha256").update(fs.readFileSync(cfg.steamSave)).digest("hex");
  const before = sha();
  const r1 = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  fs.appendFileSync(cfg.steamSave, "match stats");
  const e1 = L.endLease(cfg, r1.lease.id, "released", sys).ended;
  assert.deepEqual(e1.restored.save, { changed: true, restored: true });
  assert.equal(sha(), before);

  const r2 = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  fs.appendFileSync(cfg.steamSave, "the user's own progress");
  const user = sys.spawnGame(`${cfg.steamInstallDir}/Worms Ultimate Mayhem`);
  const changed = sha();
  const e2 = L.endLease(cfg, r2.lease.id, "released", sys).ended;
  assert.equal(e2.restored.save.restored, false);
  assert.equal(sha(), changed, "never clobber the user's save while they play");
  assert.equal(user.dead, false, "the user's game is not ours to kill");
});
