// The watchdog's match guards (lib/guards.mjs) and the save/replays/logs guardian (lib/guardian.mjs), driven in-process:
// a fake OS probe and a hand-written events.jsonl in place of the game and the probe mod.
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
import { parseGuardSpec } from "../lib/guards.mjs";
import * as guardian from "../lib/guardian.mjs";

function mkcfg(extra = {}) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-wg-")).replace(/\\/g, "/");
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/SaveGame.xom`, steamInstallDir: `${root}/steam`,
    documents: `${root}/docs`, checkForeign: false, checkPorts: false, exitGraceSec: 30, staleGraceSec: 60,
    instances: { W: { name: "SoloW", pool: "P3", oasis: 8815, pos: [0, 0] }, A: { name: "HostA", pool: "P1", oasis: 8811, pos: [0, 0] } },
    ...extra,
  };
  for (const i of Object.keys(raw.instances)) {
    fs.mkdirSync(`${raw.testenv}/${i}/Melange`, { recursive: true });
    fs.writeFileSync(`${raw.testenv}/${i}/Melange.ini`, `[LocalNet]\nName=${raw.instances[i].name}\n`);
  }
  fs.mkdirSync(`${root}/docs/replays`, { recursive: true });
  fs.mkdirSync(`${root}/docs/logs`, { recursive: true });
  for (let i = 0; i < 3; i++) fs.writeFileSync(`${root}/docs/replays/r${i}.zip`, "x".repeat(10 + i));
  fs.writeFileSync(raw.steamSave, crypto.randomBytes(256));
  const file = `${root}/pt-config.json`;
  fs.writeFileSync(file, JSON.stringify(raw));
  return loadConfig({ PT_CONFIG: file });
}

let nextPid = 800001;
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
const ended = (cfg, id) => L.readJson(`${cfg.state}/ended/${id}.json`);

/** A leased W with a running fake game and a session folder with an (empty) events.jsonl. */
function setup(guards = {}, extra = {}) {
  guards = { on: true, ...guards };
  const cfg = mkcfg(extra);
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"], guards }, sys);
  assert.ok(r.ok, JSON.stringify(r));
  const id = r.lease.id;
  ownWatchdog(cfg, id);
  const game = sys.spawnGame(instDir(cfg, "W"));
  const sessionDir = `${cfg.testenv}/W/Melange/logs/2026-11-26_00-00-00_pid${game.pid}`;
  fs.mkdirSync(sessionDir, { recursive: true });
  const events = `${sessionDir}/events.jsonl`;
  fs.writeFileSync(events, "");
  fs.mkdirSync(path.dirname(G.infoFile(cfg, id, "W")), { recursive: true });
  L.writeJson(G.infoFile(cfg, id, "W"), { inst: "W", leaseId: id, pid: game.pid, sessionDir, ready: true });
  let seq = 0;
  const wall = () => new Date().toISOString();
  const probe = (st) => fs.appendFileSync(events, JSON.stringify({ v: 1, seq: ++seq, wall: wall(), cat: "mod", msg: JSON.stringify({ v: 1, seq, ...st }), data: { mod: "va-probe" } }) + "\n");
  const line = (msg) => fs.appendFileSync(events, JSON.stringify({ v: 1, seq: ++seq, wall: wall(), cat: "module", msg, data: { tag: "net" } }) + "\n");
  const match = (m = {}, alive = [4, 4, 0, 0]) => probe({ scene: "match", online: false, match: { tick: 100, turn: 1, team: 0, worm: 0, phase: "play", water: 0, sudden: false, ...m }, alive });
  return { cfg, sys, id, game, events, probe, line, match, run: () => runWatchdog(cfg, id, sys, { tickMs: 40 }) };
}
const settle = (ms = 250) => L.sleep(ms);

test("parseGuardSpec: flags, numbers and explicit false", () => {
  assert.deepEqual(parseGuardSpec("allowKills,allow-water=60,stopOnDesync=false"), { allowKills: true, allowWater: 60, stopOnDesync: false });
  assert.deepEqual(parseGuardSpec(""), {});
});

test("guard water: the first water > 0 kills; the ended record names the guard", async () => {
  const t = setup();
  const wd = t.run();
  t.match({ tick: 1 }); await settle();
  assert.equal(t.game.dead, false, "no water, no kill");
  t.match({ tick: 2, water: 1 });
  const t0 = Date.now();
  assert.deepEqual(await wd, { ended: "guard-water" });
  assert.ok(Date.now() - t0 < 1500);
  const e = ended(t.cfg, t.id);
  assert.equal(e.endReason, "guard-water");
  assert.equal(e.guardFired.guard, "water");
  assert.equal(e.guardFired.inst, "W");
  assert.deepEqual(e.survivors, []);
  assert.deepEqual(e.guardKilled, [t.game.pid], "the watchdog kills the tracked game itself, before the teardown's scan");
  assert.deepEqual(e.killed, [t.game.pid]);
  assert.ok(Date.parse(e.killedAt) <= Date.parse(e.ended));
});

test("guard water: a level that starts above 0 is the baseline; a rise above it, or sudden death, kills", async () => {
  const t = setup({ matchStarted: true });
  const wd = t.run();
  t.match({ tick: 0, phase: "intro", water: 20 }); await settle();
  t.match({ tick: 50, water: 20 }); await settle(300);
  assert.equal(t.game.dead, false, "the level's own water (20 on the LocalNet Deathmatch level) is not a rise");
  t.match({ tick: 60, water: 40 });
  assert.deepEqual(await wd, { ended: "guard-water" });
  const g = ended(t.cfg, t.id).guardFired;
  assert.equal(g.waterBase, 20);
  assert.match(g.why, /20 -> 40/);
  assert.equal(typeof g.lagMs, "number");

  const u = setup({ matchStarted: true });
  const wd2 = u.run();
  u.match({ tick: 1, water: 20 }); await settle();
  u.match({ tick: 2, water: 20, sudden: true });
  assert.deepEqual(await wd2, { ended: "guard-water" });
  assert.equal(ended(u.cfg, u.id).guardFired.why, "sudden death");
});

test("a slow background process scan does not delay the guards", async () => {
  const t = setup({ matchStarted: true });
  let scans = 0;
  t.sys.listGamesAsync = () => { scans++; const list = t.sys.listGames(); return new Promise((r) => setTimeout(() => r(list), 3000)); };
  const wd = t.run();
  await settle(300);
  t.match({ tick: 1, water: 0 }); await settle(150);
  t.match({ tick: 2, water: 30 });
  const t0 = Date.now();
  assert.deepEqual(await wd, { ended: "guard-water" });
  assert.ok(Date.now() - t0 < 1500, `fired after ${Date.now() - t0} ms with a 3 s scan in flight`);
  assert.equal(scans, 1, "one scan in flight at a time");
  assert.equal(t.game.dead, true, "the teardown still kills the game");
});

test("a timed-out process scan (empty list) never marks a live game exited", async () => {
  // gt-ch-1 2026-11-27: a 20 s GPU hang stalled WMI, the scan came back empty, and 60 s later the lease ended as
  // game-exited and killed the game that was still running
  const t = setup({ matchStarted: true }, { exitGraceSec: 1 });
  let scans = 0;
  t.sys.listGamesAsync = () => { scans++; return Promise.resolve(scans === 1 ? t.sys.listGames() : []); };
  const wd = t.run();
  // tracked by the first scan; the next one (10 s later) is empty; then well over the 1 s grace
  for (let i = 0; i < 150 && scans < 2; i++) await settle(100);
  assert.ok(scans >= 2, "a second (empty) scan ran");
  await settle(2000);
  assert.equal(t.game.dead, false, "the game is still alive");
  assert.equal(L.readJson(L.leaseFile(t.cfg, t.id))?.state, "running", "the lease still runs");
  t.game.dead = true; // now it really exits
  assert.deepEqual(await wd, { ended: "game-exited" });
});

test("guard water: allowWater=N lets the water rise for N seconds", async () => {
  const t = setup({ allowWater: 2, freezeSec: 60, matchStarted: true }); // matchStarted: the demo guard (3 s) would race the 2 s allowance under load
  const wd = t.run();
  t.match({ tick: 1, water: 0 }); await settle(150);
  t.match({ tick: 2, water: 2 }); await settle(500);
  assert.equal(t.game.dead, false, "inside the allowance");
  assert.deepEqual(await wd, { ended: "guard-water" }); // the allowance runs out on its own
});

test("guard worms: a team down to one living worm kills; allowKills suppresses it", async () => {
  const t = setup();
  const wd = t.run();
  t.match({ tick: 1 }, [4, 4, 0, 0]); await settle();
  assert.equal(t.game.dead, false);
  t.match({ tick: 2 }, [4, 1, 0, 0]);
  assert.deepEqual(await wd, { ended: "guard-worms" });
  const e = ended(t.cfg, t.id);
  assert.equal(e.guardFired.team, 1);
  assert.deepEqual(e.guardFired.alive, [4, 1, 0, 0]);

  const u = setup({ allowKills: true, allowEnd: true, matchStarted: true });
  const wd2 = u.run();
  u.match({ tick: 1 }, [4, 4, 0, 0]); u.match({ tick: 2 }, [4, 0, 0, 0]); await settle(400);
  assert.equal(u.game.dead, false, "allowKills");
  u.line("[net] state InGame -> WaitingUnload"); // the forced results screen is still killed
  assert.deepEqual(await wd2, { ended: "guard-results" });
  assert.match(ended(u.cfg, u.id).guardFired.why, /WaitingUnload/);
});

test("guard results: the net 'state' record (to = WaitingUnload / ProcessWinOrDraw) and match_end kill too", async () => {
  const net = (msg, data) => (t) => fs.appendFileSync(t.events, JSON.stringify({ v: 1, seq: 9000, wall: new Date().toISOString(), cat: "net", msg, data }) + "\n");
  for (const [send, why] of [[net("state", { from: 0x709e5f, to: 0x70b557 }), /WaitingUnload/], [net("state", { from: 0x709e5f, to: 0x70b740 }), /ProcessWinOrDraw/], [net("match_end", {}), /match_end/]]) {
    const t = setup({ allowKills: true, matchStarted: true });
    const wd = t.run();
    t.match({ tick: 1 }); await settle();
    net("state", { from: 0x70b334, to: 0x709e5f })(t); await settle(); // InGame: not an end
    assert.equal(t.game.dead, false);
    send(t);
    assert.deepEqual(await wd, { ended: "guard-results" });
    const g = ended(t.cfg, t.id).guardFired;
    assert.match(g.why, why);
    assert.equal(typeof g.lagMs, "number");
  }
});

test("guard results: a '[net] state ... -> WaitingUnload' line in Melange.log kills before events.jsonl has it", async () => {
  const t = setup({ allowKills: true, matchStarted: true });
  const wd = t.run();
  t.match({ tick: 1 }); await settle();
  fs.appendFileSync(G.melangeLog(t.cfg, "W"), "[12:00:00.000] [info] [net] state InGame -> WaitingUnload\n");
  assert.deepEqual(await wd, { ended: "guard-results" });
  const e = ended(t.cfg, t.id);
  assert.match(e.guardFired.why, /Melange\.log/);
  assert.ok(e.killedAt, "the ended record carries the kill time");
});

test("guard results: a decided match (one team with living worms left) kills even with allowKills; allowEnd waits for the end", async () => {
  const t = setup({ allowKills: true, matchStarted: true });
  const wd = t.run();
  t.match({ tick: 1 }, [4, 4, 0, 0]); await settle();
  t.match({ tick: 2 }, [4, 1, 0, 0]); await settle(300);
  assert.equal(t.game.dead, false, "allowKills: a side at one worm is fine");
  t.match({ tick: 3 }, [4, 0, 0, 0]);
  assert.deepEqual(await wd, { ended: "guard-results" });
  const g = ended(t.cfg, t.id).guardFired;
  assert.match(g.why, /only team 0 has living worms/);
  assert.deepEqual(g.alive, [4, 0, 0, 0]);

  const u = setup({ allowKills: true, matchStarted: true });
  const wd2 = u.run();
  u.match({ tick: 1 }, [4, 0, 0, 0]); await settle(300); // a team whose worms never showed is not counted
  assert.equal(u.game.dead, false);
  L.endLease(u.cfg, u.id, "released", u.sys);
  await wd2;
});

test("guard results: the probe's results scene kills", async () => {
  const t = setup();
  const wd = t.run();
  t.probe({ scene: "results", online: false });
  assert.deepEqual(await wd, { ended: "guard-results" });
});

test("guard freeze: a tick that stops advancing in a match kills after freezeSec", async () => {
  const t = setup({ freezeSec: 0.6 });
  const wd = t.run();
  t.match({ tick: 5 }); await settle(150);
  t.match({ tick: 6 }); await settle(150);
  assert.equal(t.game.dead, false, "the tick advanced");
  t.match({ tick: 6 });
  assert.deepEqual(await wd, { ended: "guard-freeze" });
  assert.equal(ended(t.cfg, t.id).guardFired.tick, 6);
});

test("guard demo: a match nobody started gets ESCAPE once, then the kill", async () => {
  const t = setup({ demoKillSec: 0.4 });
  const wd = t.run();
  t.match({ tick: 1 });
  assert.deepEqual(await wd, { ended: "guard-demo" });
  const auto = fs.readFileSync(G.automationFile(t.cfg, "W", t.game.pid), "ascii");
  assert.equal(auto, "key ESCAPE\n");
});

test("guard demo: a match that starts long after the last driven key is the demo", async () => {
  const t = setup({ demoIdleSec: 0.3, demoKillSec: 0.2 });
  fs.writeFileSync(G.melangeLog(t.cfg, "W"), "03:29:39.889 [+ 3.860] [1] INFO  [auto] exec: key RETURN\n");
  const wd = t.run();
  await settle(700);
  t.match({ tick: 1 });
  assert.deepEqual(await wd, { ended: "guard-demo" });
});

test("guard demo: a match the harness started (a key executed just before, or matchStarted) is left alone", async () => {
  const t = setup({ freezeSec: 5 });
  fs.writeFileSync(G.melangeLog(t.cfg, "W"), "03:29:39.889 [+ 3.860] [1] INFO  [auto] exec: key RETURN\n"); // the harness's own keys
  const wd = t.run();
  t.match({ tick: 1 }); await settle(400);
  assert.equal(t.game.dead, false);
  L.endLease(t.cfg, t.id, "released", t.sys);
  await wd;
  const u = setup({ matchStarted: true, freezeSec: 5, demoKillSec: 0.1 });
  const wd2 = u.run();
  u.match({ tick: 1 }); await settle(400);
  assert.equal(u.game.dead, false, "matchStarted");
  L.endLease(u.cfg, u.id, "released", u.sys);
  await wd2;
});

test("guard freeze: a game the scenario killed is not frozen; its relaunch is guarded afresh", async () => {
  const t = setup({ freezeSec: 0.4, matchStarted: true });
  const wd = t.run();
  t.match({ tick: 5 }); await settle(150);
  t.game.dead = true; // killed by the scenario (taskkill) to test a relaunch: its last probe line says match, tick 5
  await settle(900);
  const rec = L.readJson(L.leaseFile(t.cfg, t.id));
  assert.ok(rec && rec !== "bad" && !rec.guardFired, `no guard on a dead game: ${JSON.stringify(rec && rec.guardFired)}`);
  // the relaunch: a new pid and session; its own frozen tick still fires
  const g2 = t.sys.spawnGame(instDir(t.cfg, "W"));
  const sd2 = `${t.cfg.testenv}/W/Melange/logs/2026-11-26_00-01-00_pid${g2.pid}`;
  fs.mkdirSync(sd2, { recursive: true });
  const ev2 = `${sd2}/events.jsonl`;
  fs.writeFileSync(ev2, JSON.stringify({ v: 1, seq: 1, wall: new Date().toISOString(), cat: "mod", msg: JSON.stringify({ v: 1, seq: 1, scene: "match", online: false, match: { tick: 9, phase: "play", water: 0 }, alive: [4, 4] }), data: { mod: "va-probe" } }) + "\n");
  L.writeJson(G.infoFile(t.cfg, t.id, "W"), { inst: "W", leaseId: t.id, pid: g2.pid, sessionDir: sd2, ready: true });
  assert.deepEqual(await wd, { ended: "guard-freeze" });
  assert.equal(g2.dead, true);
  assert.equal(ended(t.cfg, t.id).guardFired.tick, 9);
});

test("teardown: a game launched while the lease is ending is killed too, and launch refuses an ending lease", async () => {
  const t = setup({ freezeSec: 60, matchStarted: true });
  let late = null;
  const kill = t.sys.killTree;
  t.sys.killTree = (pid) => { kill(pid); if (!late) late = t.sys.spawnGame(instDir(t.cfg, "W")); }; // a relaunch racing the kill
  const r = L.endLease(t.cfg, t.id, "released", t.sys);
  assert.equal(r.ok, true);
  assert.equal(t.game.dead, true);
  assert.ok(late && late.dead, "the game that came up during the teardown is killed");
  assert.deepEqual(r.ended.killed, [t.game.pid, late.pid]);
  assert.deepEqual(r.ended.survivors, []);

  const u = setup({ freezeSec: 60, matchStarted: true });
  fs.writeFileSync(`${u.cfg.state}/leases/ending-${u.id}.json`, JSON.stringify({ pid: process.pid, start: realSys.procStart(process.pid), at: Date.now() }));
  await assert.rejects(G.launch(u.cfg, { lease: u.id, inst: "W", sys: u.sys }), /is ending \(its teardown is running\)/);
  fs.unlinkSync(`${u.cfg.state}/leases/ending-${u.id}.json`);
  const rec = L.readJson(L.leaseFile(u.cfg, u.id));
  L.writeJson(L.leaseFile(u.cfg, u.id), { ...rec, guardFired: { guard: "water" } });
  await assert.rejects(G.launch(u.cfg, { lease: u.id, inst: "W", sys: u.sys }), /is ending \(guard water fired\)/);
  L.endLease(u.cfg, u.id, "released", u.sys);
});

test("guard desync: recorded without stopOnDesync, a kill with it", async () => {
  const t = setup({ freezeSec: 60 });
  const wd = t.run();
  t.match({ tick: 1 }); t.line("[wormsign] DESYNC at tick 412 (mods: x) with JoinB, match 1; reported at our tick 685"); await settle(400);
  assert.equal(t.game.dead, false);
  assert.equal(L.readJson(L.leaseFile(t.cfg, t.id)).guardState.W.desync, 1, "recorded");
  L.writeJson(L.leaseFile(t.cfg, t.id), { ...L.readJson(L.leaseFile(t.cfg, t.id)), guards: { ...L.readJson(L.leaseFile(t.cfg, t.id)).guards, stopOnDesync: true } });
  assert.deepEqual(await wd, { ended: "guard-desync" });
  assert.match(ended(t.cfg, t.id).guardFired.desync[0].msg, /DESYNC at tick 412/);
});

test("guardian: a touched save is restored (bytes and mtime) with no user game, and the run fails", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  const id = r.lease.id;
  const before = fs.readFileSync(cfg.steamSave);
  const mtime = fs.statSync(cfg.steamSave).mtimeMs;
  const sha8 = crypto.createHash("sha256").update(before).digest("hex").slice(0, 8);
  assert.ok(fs.existsSync(`${cfg.state}/save-guard/SaveGame.${sha8}.xom`), "sha-named backup");
  assert.equal(L.readJson(`${cfg.state}/save-guard.json`).sha256.slice(0, 8), sha8);
  fs.appendFileSync(cfg.steamSave, "stats");
  const e = L.endLease(cfg, id, "released", sys).ended;
  assert.equal(e.saveTouched, true);
  assert.equal(e.failed, true);
  assert.match(e.failures[0], /SaveGame\.xom changed/);
  assert.deepEqual(fs.readFileSync(cfg.steamSave), before);
  assert.ok(Math.abs(fs.statSync(cfg.steamSave).mtimeMs - mtime) < 0.01, `mtime put back to the sub-millisecond (${fs.statSync(cfg.steamSave).mtimeMs} vs ${mtime})`);
});

test("guardian: with the user's own game running the save is reported, never restored", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  sys.spawnGame(`${cfg.steamInstallDir}/WormsXHD`);
  fs.appendFileSync(cfg.steamSave, "user progress");
  const mine = fs.readFileSync(cfg.steamSave);
  const e = L.endLease(cfg, r.lease.id, "released", sys).ended;
  assert.equal(e.restored.save.restored, false);
  assert.equal(e.saveTouched, undefined);
  assert.equal(e.failed, true);
  assert.match(e.failures[0], /user's game runs/);
  assert.deepEqual(fs.readFileSync(cfg.steamSave), mine);
});

test("guardian: a game in the testenv launcher folder (the user's own play) also blocks the save restore", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  const g = sys.spawnGame(`${cfg.testenv}/launcher/polish-run`);
  assert.equal(L.userGame(cfg, sys)?.pid, g.pid);
  fs.appendFileSync(cfg.steamSave, "user progress");
  const mine = fs.readFileSync(cfg.steamSave);
  const e = L.endLease(cfg, r.lease.id, "released", sys).ended;
  assert.equal(e.restored.save.restored, false);
  assert.match(e.restored.save.note, /launcher/);
  assert.deepEqual(fs.readFileSync(cfg.steamSave), mine);
  assert.equal(L.userGame({ ...cfg, userGameDirs: [] }, sys), null, "userGameDirs overrides the default");
});

test("guardian: a changed Documents replays or logs listing fails the run and nothing is deleted", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  fs.writeFileSync(`${cfg.documents}/replays/new.zip`, "n");
  fs.unlinkSync(`${cfg.documents}/replays/r0.zip`);
  fs.mkdirSync(`${cfg.documents}/logs/2026-session`);
  const e = L.endLease(cfg, r.lease.id, "released", sys).ended;
  assert.equal(e.failed, true);
  assert.deepEqual(e.docsChanged.replays.added, ["new.zip"]);
  assert.deepEqual(e.docsChanged.replays.removed, ["r0.zip"]);
  assert.deepEqual(e.docsChanged.logs.added, ["2026-session"]);
  assert.ok(fs.existsSync(`${cfg.documents}/replays/new.zip`), "the harness never deletes the user's files");
  const clean = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  const e2 = L.endLease(cfg, clean.lease.id, "released", sys).ended;
  assert.equal(e2.failed, undefined, "an unchanged listing passes");
  assert.deepEqual(guardian.diffDocs(guardian.listDocs(cfg), guardian.listDocs(cfg)), {});
});

test("lease end removes the stale instance oasis_url.txt a killed game leaves behind", () => {
  const cfg = mkcfg();
  const sys = fakeSys();
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["W"] }, sys);
  fs.writeFileSync(`${instDir(cfg, "W")}/Melange/oasis_url.txt`, "http://127.0.0.1:8815/");
  const e = L.endLease(cfg, r.lease.id, "released", sys).ended;
  assert.deepEqual(e.restored.staleUrl, ["W"]);
  assert.equal(fs.existsSync(`${instDir(cfg, "W")}/Melange/oasis_url.txt`), false);
});

test("guards are opt-in: a lease with no guard option is not guarded (until guardsDefault)", async () => {
  const t = setup({ off: false });
  const noOpts = L.readJson(L.leaseFile(t.cfg, t.id));
  noOpts.guards = {};
  L.writeJson(L.leaseFile(t.cfg, t.id), noOpts);
  const wd = t.run();
  t.match({ tick: 1, water: 5 }); await settle(400);
  assert.equal(t.game.dead, false, "no --guards, no guard");
  L.endLease(t.cfg, t.id, "released", t.sys);
  await wd;
});
