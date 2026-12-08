import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import crypto from "node:crypto";
import { spawn, spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const PT = path.join(HERE, "..", "pt.mjs");
const ACQ = path.join(HERE, "..", "testlib", "acquirer.mjs");
const sha = (p) => crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex");

function mkenv(extra = {}) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-test-")).replace(/\\/g, "/");
  const inst = (name, pool, oasis) => ({ name, pool, oasis, pos: [0, 0] });
  const cfg = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/SaveGame.xom`, steamInstallDir: `${root}/steam`,
    documents: `${root}/docs`, checkForeign: false, checkPorts: false, exitGraceSec: 3, staleGraceSec: 60,
    instances: { A: inst("HostA", "P1", 8811), B: inst("JoinB", "P1", 8812), C: inst("HostC", "P2", 8813), D: inst("JoinD", "P2", 8814), W: inst("SoloW", "P3", 8815) },
    ...extra,
  };
  for (const i of Object.keys(cfg.instances)) {
    fs.mkdirSync(`${cfg.testenv}/${i}`, { recursive: true });
    fs.writeFileSync(`${cfg.testenv}/${i}/Melange.ini`, `[LocalNet]\nName=${cfg.instances[i].name}\n`);
  }
  fs.writeFileSync(cfg.steamSave, crypto.randomBytes(512));
  const file = `${root}/pt-config.json`;
  fs.writeFileSync(file, JSON.stringify(cfg));
  return { root, cfg, env: { ...process.env, PT_CONFIG: file } };
}
const pt = (env, ...args) => {
  const r = spawnSync(process.execPath, [PT, ...args], { env, encoding: "utf8", timeout: 120000 });
  return { code: r.status, json: JSON.parse(r.stdout.trim().split("\n").pop() || "{}"), stderr: r.stderr };
};
const resourceFiles = (cfg) => fs.readdirSync(`${cfg.state}/leases`).filter((n) => n.endsWith(".json") && !n.startsWith("lease-"));
function acquirer(env, req) {
  const child = spawn(process.execPath, [ACQ, JSON.stringify(req)], { env, stdio: ["pipe", "pipe", "inherit"] });
  const result = new Promise((res) => {
    let b = "";
    child.stdout.on("data", (d) => { b += d; if (b.includes("\n")) res(JSON.parse(b.split("\n")[0])); });
    child.on("exit", () => res(b ? JSON.parse(b.split("\n")[0]) : { ok: false, crashed: true }));
  });
  return { child, result, release: () => child.stdin.end(), exited: new Promise((r) => child.on("exit", r)) };
}

test("8 parallel pair acquirers: exactly 2 win (P1, P2), nothing leaks", async () => {
  const { cfg, env } = mkenv();
  const all = Array.from({ length: 8 }, () => acquirer(env, { mode: "pair", insts: [] }));
  const res = await Promise.all(all.map((a) => a.result));
  const wins = res.filter((r) => r.ok);
  assert.equal(wins.length, 2, JSON.stringify(res));
  assert.deepEqual(wins.map((w) => w.pool).sort(), ["P1", "P2"]);
  assert.equal(resourceFiles(cfg).length, 10, resourceFiles(cfg).join()); // 2 pools + 4 instances + 4 slots
  all.forEach((a) => a.release());
  await Promise.all(all.map((a) => a.exited));
});

test("8 parallel solo acquirers: no instance twice, slots match the winners", async () => {
  const { cfg, env } = mkenv();
  const all = Array.from({ length: 8 }, () => acquirer(env, { mode: "solo", insts: [] }));
  const res = await Promise.all(all.map((a) => a.result));
  const wins = res.filter((r) => r.ok);
  assert.equal(wins.length, 3, "one solo per port pool (P1, P2, P3): " + JSON.stringify(res)); // a solo takes its pool too
  const slots = resourceFiles(cfg).filter((n) => n.startsWith("slot-"));
  assert.equal(slots.length, wins.length);
  assert.ok(slots.length <= 4);
  const insts = wins.map((r) => r.insts[0]);
  assert.equal(new Set(insts).size, insts.length, "an instance was leased twice");
  all.forEach((a) => a.release());
  await Promise.all(all.map((a) => a.exited));
});

test("a crash in the middle of an acquire leaves orphans that the next acquirer reclaims", async () => {
  const { cfg, env } = mkenv();
  const crash = acquirer(env, { mode: "pair", insts: [], crashAfter: 3 });
  const r = await crash.result;
  assert.equal(r.ok, false);
  await crash.exited;
  assert.equal(resourceFiles(cfg).length, 3, "pool-P1, A, B should be orphaned");
  const next = acquirer(env, { mode: "pair", insts: [] });
  const n = await next.result;
  assert.equal(n.ok, true, JSON.stringify(n));
  assert.equal(n.pool, "P1", "the orphaned pool must be reclaimed, not skipped");
  next.release();
  await next.exited;
});

test("a stale lease (dead pids, reused pid, past deadline) is reclaimed and restored; a live one is not", async () => {
  const { env } = mkenv();
  process.env.PT_CONFIG = env.PT_CONFIG;
  const L = await import("../lib/lease.mjs");
  const { loadConfig } = await import("../lib/config.mjs");
  const c = loadConfig();
  const patchRes = (fn) => { for (const f of ["pool-P3", "W", "slot-1"]) { const p = `${c.state}/leases/${f}.json`; const o = L.readJson(p); fn(o); L.writeJson(p, o); } };
  const patchLease = (id, fn) => { const p = L.leaseFile(c, id); const o = L.readJson(p); fn(o); L.writeJson(p, o); };

  const r1 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.ok(r1.ok);
  patchLease(r1.lease.id, (o) => { o.harnessPid = 2147483000; o.harnessStart = "x"; });
  patchRes((o) => { o.pid = 2147483000; });
  fs.writeFileSync(`${c.testenv}/W/Melange.ini`, "[Changed]\n"); // the "game" rewrote the ini
  const r2 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.ok(r2.ok, JSON.stringify(r2));
  assert.equal(fs.readFileSync(`${c.testenv}/W/Melange.ini`, "utf8"), "[LocalNet]\nName=SoloW\n", "stale reclaim restores the ini");
  assert.equal(L.readJson(`${c.state}/ended/${r1.lease.id}.json`).endReason, "stale");

  const old = "1999-01-01T00:00:00.0000000Z"; // our own pid is alive, but this start time says it is another process
  patchLease(r2.lease.id, (o) => { o.harnessStart = old; });
  patchRes((o) => { o.start = old; });
  const r3 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.ok(r3.ok, "a reused PID must not keep a lease alive");

  patchLease(r3.lease.id, (o) => { o.deadline = new Date(Date.now() - 120000).toISOString(); });
  const r4 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.ok(r4.ok, "a lease past its deadline + grace is stale");

  const r5 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.equal(r5.ok, false);
  assert.equal(r5.error, "busy");
  assert.deepEqual(L.reclaim(c).filter((x) => x.id), []);
  L.endLease(c, r4.lease.id, "released");
  assert.equal(resourceFiles(c).length, 0);
});

test("pt CLI: 6 parallel `lease --pair`: exactly 2 succeed, the rest fail cleanly, release leaves nothing", async () => {
  const { cfg, env } = mkenv();
  const runs = await Promise.all(Array.from({ length: 6 }, () => new Promise((res) => {
    const c = spawn(process.execPath, [PT, "lease", "--pair", "--agent", "t", "--max-seconds", "90"], { env });
    let o = "";
    c.stdout.on("data", (d) => (o += d));
    c.on("exit", (code) => res({ code, j: JSON.parse(o.trim().split("\n").pop()) }));
  })));
  const ok = runs.filter((r) => r.j.ok);
  assert.equal(ok.length, 2, JSON.stringify(runs.map((r) => r.j)));
  assert.deepEqual(ok.map((r) => r.j.lease.pool).sort(), ["P1", "P2"]);
  assert.ok(ok.every((r) => r.j.lease.watchdogPid > 0));
  for (const r of runs.filter((r) => !r.j.ok)) { assert.equal(r.code, 1); assert.equal(r.j.error, "busy"); }
  for (const r of ok) { const rel = pt(env, "release", "--id", r.j.lease.id); assert.equal(rel.json.ok, true); assert.equal(rel.json.endReason, "released"); }
  assert.equal(resourceFiles(cfg).length, 0);
  assert.equal(fs.readdirSync(`${cfg.state}/leases`).filter((n) => n.startsWith("lease-") || n.startsWith("ending-")).length, 0);
});

test("an ended lease id never resolves to the lease that now holds the instance (release, flow)", async () => {
  const { cfg, env } = mkenv();
  const mine = pt(env, "lease", "--inst", "C,D", "--agent", "t", "--max-seconds", "90");
  assert.equal(mine.json.ok, true, JSON.stringify(mine.json));
  const id = mine.json.lease.id;
  const rel = pt(env, "release", "--id", "L-20000101-000000-dead", "--inst", "C");
  assert.equal(rel.json.ok, false); assert.equal(rel.json.error, "no such lease");
  const fl = pt(env, "flow", "localnet", "--lease", "L-20000101-000000-dead", "--host", "C", "--join", "D");
  assert.equal(fl.json.ok, false); assert.match(fl.json.error, /no such lease/);
  assert.equal(pt(env, "status").json.leases.map((l) => l.id).join(), id, "the live lease is untouched");
  assert.equal(pt(env, "release", "--inst", "C").json.ok, true, "inst alone still finds the holder");
  assert.equal(resourceFiles(cfg).length, 0);
});

test("watchdog kills the game at the deadline after the leasing process is gone, restores ini and save", async (t) => {
  const { cfg, env } = mkenv();
  let standIn = 0; // a failed run must not leave its stand-in WormsMayhem.exe behind (five were found running, 2026-11-26)
  t.after(() => { if (standIn) { try { process.kill(standIn, "SIGKILL"); } catch { /* already gone */ } } });
  const lease = pt(env, "lease", "--inst", "W", "--max-seconds", "8", "--agent", "t");
  assert.equal(lease.json.ok, true, JSON.stringify(lease.json));
  const id = lease.json.lease.id;
  // a stand-in WormsMayhem.exe (a copy of node) run from the instance folder
  const exe = `${cfg.testenv}/W/WormsMayhem.exe`;
  fs.copyFileSync(process.execPath, exe);
  const game = spawn(exe, ["-e", "setInterval(()=>{},1000)"], { cwd: `${cfg.testenv}/W`, detached: true, stdio: "ignore", windowsHide: true });
  game.unref();
  standIn = game.pid;
  const iniBefore = fs.readFileSync(`${cfg.testenv}/W/Melange.ini`);
  const saveBefore = sha(cfg.steamSave);
  fs.writeFileSync(`${cfg.testenv}/W/Melange.ini`, "[Rewritten by the game]\n");
  fs.appendFileSync(cfg.steamSave, "stats");
  let ended = null;
  for (let i = 0; i < 60 && !ended; i++) {
    await new Promise((r) => setTimeout(r, 1000));
    try { ended = JSON.parse(fs.readFileSync(`${cfg.state}/ended/${id}.json`, "utf8")); } catch { /* not yet */ }
  }
  assert.ok(ended, "watchdog did not end the lease");
  assert.equal(ended.endReason, "deadline");
  assert.ok(ended.killed.includes(game.pid), `killed ${ended.killed} expected ${game.pid}`);
  assert.throws(() => process.kill(game.pid, 0), "the game is still alive");
  assert.deepEqual(fs.readFileSync(`${cfg.testenv}/W/Melange.ini`), iniBefore);
  assert.equal(sha(cfg.steamSave), saveBefore);
  assert.equal(resourceFiles(cfg).length, 0);
});

test("--allow-six: two pairs fill the 4 slots, a solo gets slot 5 only with allowSix", async () => {
  const { env } = mkenv();
  process.env.PT_CONFIG = env.PT_CONFIG;
  const L = await import("../lib/lease.mjs");
  const { loadConfig } = await import("../lib/config.mjs");
  const c = loadConfig();
  const p1 = L.tryAcquire(c, { mode: "inst", insts: ["A", "B"] });
  const p2 = L.tryAcquire(c, { mode: "inst", insts: ["C", "D"] });
  assert.ok(p1.ok && p2.ok);
  assert.deepEqual([...p1.lease.slots, ...p2.lease.slots].sort(), [1, 2, 3, 4]);
  const capped = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.equal(capped.ok, false);
  assert.match(capped.reasons.join(), /slot held by all slots busy/);
  assert.equal(fs.existsSync(`${c.state}/leases/W.json`), false, "a refused acquire gives everything back");
  const six = L.tryAcquire(c, { mode: "inst", insts: ["W"], allowSix: true });
  assert.ok(six.ok, JSON.stringify(six));
  assert.deepEqual(six.lease.slots, [5]);
  for (const r of [p1, p2, six]) L.endLease(c, r.lease.id, "released");
});

test("a slow teardown of a stale lease is never taken over while its process lives (gt-ld-2 r3 race)", async () => {
  const { env } = mkenv();
  process.env.PT_CONFIG = env.PT_CONFIG;
  const L = await import("../lib/lease.mjs");
  const { loadConfig } = await import("../lib/config.mjs");
  const c = loadConfig();
  const r1 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.ok(r1.ok);
  // the old lease is stale (its harness and watchdog are gone) and another live process is tearing it down slowly
  const lf = L.leaseFile(c, r1.lease.id);
  const o = L.readJson(lf); o.harnessPid = 2147483000; o.harnessStart = "x"; L.writeJson(lf, o);
  const mark = `${c.state}/leases/ending-${r1.lease.id}.json`;
  const me = L.self();
  fs.writeFileSync(mark, JSON.stringify({ pid: me.pid, start: me.start, at: Date.now() - 600000 }));
  const old = new Date(Date.now() - 600000); // 10 min old: the 120 s age rule took such a teardown over
  fs.utimesSync(mark, old, old);
  assert.equal(L.markStale(c, mark), false, "a live teardown is not stale by age alone");
  const r2 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.equal(r2.ok, false, "W must stay busy until the teardown finishes");
  assert.equal(r2.error, "busy");
  assert.ok(fs.existsSync(mark), "the live teardown's claim is kept");
  assert.equal(L.readJson(`${c.state}/ended/${r1.lease.id}.json`), null, "nobody else ended it");

  // a claim whose writer is gone (or reused its pid) is taken over at once; a hung one after markStaleSec
  fs.writeFileSync(mark, JSON.stringify({ pid: me.pid, start: "1999-01-01T00:00:00.0000000Z", at: Date.now() }));
  assert.equal(L.markStale(c, mark), true, "a reused pid does not keep a claim");
  fs.writeFileSync(mark, JSON.stringify({ pid: me.pid, start: me.start, at: Date.now() }));
  const hung = new Date(Date.now() - 16 * 60000);
  fs.utimesSync(mark, hung, hung);
  assert.equal(L.markStale(c, mark), true, "a claim not refreshed for 15 min is abandoned");
  fs.writeFileSync(mark, JSON.stringify({ pid: 2147483000, start: "x", at: Date.now() }));
  const r3 = L.tryAcquire(c, { mode: "inst", insts: ["W"] });
  assert.ok(r3.ok, "a dead teardown is taken over and the lease reclaimed: " + JSON.stringify(r3));
  assert.equal(L.readJson(`${c.state}/ended/${r1.lease.id}.json`).endReason, "stale");
  assert.equal(fs.existsSync(mark), false);
  L.endLease(c, r3.lease.id, "released");
  assert.equal(resourceFiles(c).length, 0);
});

test("the waiting list: one-instance leases leave a pool to a waiting pair, and multi-instance requests go oldest first", async () => {
  const L = await import("../lib/lease.mjs");
  const { env } = mkenv();
  const { loadConfig } = await import("../lib/config.mjs");
  const c = loadConfig(env);
  assert.ok(c.state.includes("/pt-test-"), "never the real lease folder: " + c.state);
  const now = Date.now();
  const pair = { mode: "pair", insts: [], agent: "p", purpose: "" };
  const trio = { mode: "inst", insts: ["A", "B", "C"], agent: "t", purpose: "" };
  const one = (i) => ({ mode: "inst", insts: [i], agent: "s", purpose: "" });
  const ahead = (req, i = 0, at = now) => L.waitingAhead(c, req, L.candidates(c, req.mode, req.insts)[i], at);
  assert.equal(ahead(one("C")), null, "nobody waits");
  L.refreshTicket(c, one("C"), now);
  assert.equal(ahead({ ...one("C"), agent: "x" }), null, "a one-instance request leaves no ticket");
  L.refreshTicket(c, pair, now - 50000);
  assert.deepEqual(["A", "C", "D", "W"].map((i) => ahead(one(i))), [null, "p", "p", null]);
  L.refreshTicket(c, trio, now - 40000);
  assert.deepEqual(["A", "C", "W"].map((i) => ahead(one(i)) !== null), [true, true, false]);
  assert.equal(ahead(pair), null, "the oldest goes first");
  assert.equal(ahead(trio), "p");
  L.refreshTicket(c, pair, now); // refreshed: keeps its place
  assert.equal(ahead(trio, 0, now + 1), "p");
  const r = L.tryAcquire(c, one("C"));
  assert.equal(r.ok, false); assert.equal(r.error, "busy");
  const got = await L.acquire(c, pair, { waitSec: 5 });
  assert.ok(got.ok, JSON.stringify(got));
  assert.equal(ahead({ ...one("C"), agent: "t" }), null, "the pair's ticket is gone once it has its lease");
  assert.equal(ahead(one("A"), 0, now + L.TICKET_MS + 1000), null, "an abandoned ticket expires");
  L.endLease(c, got.lease.id, "released");
});
