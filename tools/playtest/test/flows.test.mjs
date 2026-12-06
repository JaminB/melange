// png.mjs and flows.mjs without a game: PNG round trip, pixel classes, lobby look, the step runner and flows against a
// scripted fake driver (keys, grab, log lines and probe come from the test).
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import zlib from "node:zlib";
import * as P from "../lib/png.mjs";
import * as F from "../lib/flows.mjs";
import * as G from "../lib/game.mjs";
import { loadConfig } from "../lib/config.mjs";

const tmp = () => fs.mkdtempSync(path.join(os.tmpdir(), "pt-flows-")).replace(/\\/g, "/");

test("png: encode/decode round trip and pixel access", () => {
  const img = P.blank(16, 9, [10, 20, 30]);
  P.setPixel(img, 3, 4, [255, 128, 0]);
  const back = P.decode(P.encode(img));
  assert.equal(back.w, 16); assert.equal(back.h, 9);
  assert.deepEqual(P.pixel(back, 3, 4), [255, 128, 0]);
  assert.deepEqual(P.pixel(back, 0, 0), [10, 20, 30]);
  assert.deepEqual(P.pixel(back, 99, 99), [10, 20, 30]); // clamped
});

test("png: decodes the Sub, Up, Average and Paeth filters and RGB / gray / palette images", () => {
  const mk = (ctype, ch, filter, rows) => {
    const w = rows[0].length / ch, h = rows.length;
    const raw = Buffer.concat(rows.map((r) => Buffer.concat([Buffer.from([filter]), Buffer.from(r)])));
    const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = ctype;
    const enc = P.encode(P.blank(1, 1)); // reuse its signature and chunk framing through a manual build
    const sig = enc.subarray(0, 8);
    const chunk = (type, body) => { const b = Buffer.alloc(12 + body.length); b.writeUInt32BE(body.length, 0); b.write(type, 4, "latin1"); body.copy(b, 8); return b; }; // CRC unchecked by the reader
    return Buffer.concat([sig, chunk("IHDR", ihdr), chunk("IDAT", zlib.deflateSync(raw)), chunk("IEND", Buffer.alloc(0))]);
  };
  // RGB, filter Sub: second pixel = first + delta
  let img = P.decode(mk(2, 3, 1, [[10, 20, 30, 1, 1, 1]]));
  assert.deepEqual(P.pixel(img, 1, 0), [11, 21, 31]);
  // RGB, filter Up on a second row
  img = P.decode(Buffer.concat([mk(2, 3, 2, [[5, 5, 5], [1, 2, 3]])]));
  assert.deepEqual(P.pixel(img, 0, 1), [6, 7, 8]);
  // gray, filter Average then Paeth
  img = P.decode(mk(0, 1, 3, [[100, 10], [0, 0]]));
  assert.equal(P.pixel(img, 0, 0)[0], 100);
  assert.equal(P.pixel(img, 1, 0)[0], 60); // 10 + floor((100 + 0) / 2)
  img = P.decode(mk(0, 1, 4, [[50, 1]]));
  assert.equal(P.pixel(img, 1, 0)[0], 51); // Paeth with only a left neighbour = left
  assert.throws(() => P.decode(Buffer.from("nope")), /not a PNG/);
});

test("pixel classes: yellow focus, orange ready, purple lobby icon, blue results screen is other", () => {
  assert.equal(P.pixelClass([240, 230, 60]), "yellow");
  assert.equal(P.pixelClass([240, 150, 40]), "orange");
  assert.equal(P.pixelClass([120, 80, 200]), "purple");
  assert.equal(P.pixelClass([60, 100, 200]), "other");
  assert.equal(P.pixelClass([0, 0, 0]), "other");
});

// A synthetic 1280x720 lobby frame: rows' icon colours and the grenade colour at the e2e half-scale coordinates.
const ORANGE = [240, 150, 40], PURPLE = [120, 80, 200], YELLOW = [240, 230, 60];
function lobbyFrame(rows, grenade, w = 1280, h = 720) {
  const img = P.blank(w, h, [20, 20, 20]);
  const s = w / 640;
  const paint = (x, y, c) => { for (let dy = -3; dy <= 3; dy++) for (let dx = -3; dx <= 3; dx++) P.setPixel(img, Math.round(x * s) + dx, Math.round(y * s) + dy, c); };
  rows.forEach((c, i) => paint(F.LOBBY.rowsX, F.LOBBY.rowsY[i], c));
  paint(F.LOBBY.grenade[0], F.LOBBY.grenade[1], grenade);
  return img;
}

test("lobbyLook: rows, orange count, lobby test, grenade focus, any client size", () => {
  for (const [w, h] of [[1280, 720], [1920, 1080], [640, 360]]) {
    const l = F.lobbyLook(lobbyFrame([ORANGE, PURPLE, PURPLE, PURPLE], YELLOW, w, h));
    assert.deepEqual(l.rows, ["orange", "purple", "purple", "purple"]);
    assert.equal(l.orange, 1); assert.equal(l.lobby, true); assert.equal(l.grenade, "yellow");
  }
  // a row sampled onto a highlight reads "other": two icon rows are enough for the lobby look
  const hl = F.lobbyLook(lobbyFrame([ORANGE, PURPLE, [171, 149, 176], PURPLE], YELLOW));
  assert.equal(hl.lobby, true); assert.equal(hl.orange, 1);
  const res = F.lobbyLook(lobbyFrame([[60, 100, 200], [60, 100, 200], [60, 100, 200], [60, 100, 200]], [60, 100, 200]));
  assert.equal(res.lobby, false); // results screen: not the lobby
});

// ---------------------------------------------------------------- fake driver
/** A scripted game: `on(line)` reacts to queued key lines and may append log lines / set the probe / change the frame. */
function fake(script = {}) {
  const st = { lines: [], keys: [], probe: null, frame: lobbyFrame([PURPLE, PURPLE, PURPLE, PURPLE], PURPLE), grabs: [], teams: { n: 4, humans: 4 } };
  const drv = {
    lines: () => st.lines,
    probe: () => st.probe,
    keys: async (l) => { for (const k of l) { st.keys.push(k); script.onKey?.(k, st); } return { found: true, lines: [] }; },
    grab: async (name) => { st.grabs.push(name); script.onGrab?.(name, st); return P.encode(st.frame); },
  };
  return { st, drv };
}
const mkctx = (f, dir) => {
  const cfg = tmp(); void cfg;
  const c = F.makeCtx({ testenv: dir, instances: {} }, "W", { startedMs: Date.now() - 100000, pid: process.pid }, { runId: "t1", shotDir: dir, drv: f.drv });
  c.drvTeams = async () => f.st.teams;
  return c;
};
const CONTINUE = "07:52:36.984 [+  37.343] [18216] ENG   XomOnline[info] XomOnlinePlugInService::ProxyHandleMessage: xo.msgContinue";
const ONLINE = "07:48:31.060 [+  45.297] [56068] ENG   XomOnline[info] XomOnlinePlugInService::ProxyHandleMessage: xo.msgReqOnlineMainScreen";
// makeCtx calls G.melangeLog(cfg, inst) = instDir(cfg, inst)/Melange/Melange.log: the fake never reads it
const mcfg = (dir) => ({ testenv: dir, instances: { W: { oasis: 1 } } });

test("step: a failed verification returns the step name and a shot, and ends the flow", async () => {
  const dir = tmp();
  const f = fake();
  const ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "t2", shotDir: dir, drv: f.drv });
  const r = await F.runFlow(ctx, "demo", async () => { await F.step(ctx, "one", async () => true); await F.step(ctx, "two", async () => false); await F.step(ctx, "three", async () => true); });
  assert.equal(r.ok, false); assert.equal(r.failed.step, "two");
  assert.match(r.failed.shot, /va-t2-W-fail-two\.png$/); assert.ok(fs.existsSync(r.failed.shot));
  assert.deepEqual(r.steps.map((s) => s.step), ["one", "two"]); // "three" never ran
});

test("step: a thrown error is a failure with its message", async () => {
  const dir = tmp(); const f = fake();
  const ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "t3", shotDir: dir, drv: f.drv });
  const r = await F.runFlow(ctx, "demo", async () => { await F.step(ctx, "boom", async () => { throw new Error("bad thing"); }); });
  assert.equal(r.ok, false); assert.match(r.failed.why, /bad thing/);
});

test("quickMatch: keys sent, scene match + 4 human teams verified; wrong team count fails at 'teams'", async () => {
  const dir = tmp();
  let f = fake({ onKey: (k, st) => { if (k === "key RETURN") st.probe = { scene: "match" }; } });
  let ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "q1", shotDir: dir, drv: f.drv }); ctx.drvTeams = async () => f.st.teams;
  let r = await F.quickMatch(ctx, { matchSec: 3 });
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.deepEqual(r.teams, { n: 4, humans: 4 });
  assert.deepEqual(f.st.keys.filter((k) => /key (RETURN|DOWN)/.test(k)), ["key RETURN", "key RETURN", "key DOWN", "key DOWN", "key DOWN", "key RETURN", "key RETURN"]);
  f = fake({ onKey: (k, st) => { if (k === "key RETURN") st.probe = { scene: "match" }; } }); f.st.teams = { n: 4, humans: 1 };
  ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "q2", shotDir: dir, drv: f.drv }); ctx.drvTeams = async () => f.st.teams;
  r = await F.quickMatch(ctx, { matchSec: 3 });
  assert.equal(r.ok, false); assert.equal(r.failed.step, "teams");
  // the scene never becomes a match: 'scene-match' fails
  f = fake(); ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "q3", shotDir: dir, drv: f.drv }); ctx.drvTeams = async () => f.st.teams;
  r = await F.quickMatch(ctx, { matchSec: 1 });
  assert.equal(r.failed.step, "scene-match");
});

test("customMatch: refuses without a recorded route; checkpoints after each step; a black or unchanged checkpoint fails the step", async () => {
  const dir = tmp();
  let f = fake();
  let ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "c1", shotDir: dir, drv: f.drv });
  let r = await F.customMatch(ctx, { steps: null });
  assert.equal(r.failed.step, "route-known");
  const steps = [{ name: "a", keys: ["key DOWN"] }, { name: "b", keys: ["key DOWN"] }, { name: "go", keys: ["key F5"] }];
  let n = 0;
  f = fake({ onKey: (k, st) => { if (k === "key DOWN") st.frame = P.blank(64, 36, [30 + 40 * ++n, 20, 20]); if (k === "key F5") st.probe = { scene: "match" }; } }); f.st.teams = { n: 2, humans: 2 };
  ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "c2", shotDir: dir, drv: f.drv }); ctx.drvTeams = async () => f.st.teams;
  r = await F.customMatch(ctx, { steps, matchSec: 3 });
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.deepEqual(r.teams, { n: 2, humans: 2 });
  assert.deepEqual(f.st.grabs, ["va-c2-W-c1-a", "va-c2-W-c2-b"]);
  // second screen identical to the first: the step did not change the screen
  f = fake({ onKey: (k, st) => { if (k === "key DOWN") st.frame = P.blank(64, 36, [90, 20, 20]); } });
  ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "c3", shotDir: dir, drv: f.drv });
  r = await F.customMatch(ctx, { steps, matchSec: 1 });
  assert.equal(r.failed.step, "b");
  // a black frame
  f = fake({ onKey: (k, st) => { if (k === "key DOWN") st.frame = P.blank(64, 36, [0, 0, 0]); } });
  ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "c4", shotDir: dir, drv: f.drv });
  r = await F.customMatch(ctx, { steps, matchSec: 1 });
  assert.equal(r.failed.step, "a");
  // the recorded route is complete: every step has keys, ends with the start
  assert.ok(F.CUSTOM.steps.length >= 6 && F.CUSTOM.steps.every((s) => s.keys.length && s.name));
});

test("boot: the demo match is left with ESCAPE and the menu scene verified", async () => {
  const dir = tmp();
  const f = fake({ onKey: (k, st) => { if (k === "key ESCAPE") st.probe = { scene: "menu" }; } });
  f.st.probe = { scene: "match" };
  f.st.lines.push("03:00 [+ 40] [1] INFO  [auto] status: fps=30 frame=1400 focused=0", CONTINUE);
  const ctx = F.makeCtx(mcfg(dir), "W", { startedMs: Date.now() - 100000, pid: process.pid }, { runId: "b1", shotDir: dir, drv: f.drv });
  const r = await F.boot(ctx, { settleMs: 10 });
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.ok(f.st.keys.includes("key ESCAPE")); assert.equal(r.scene, "menu");
  assert.equal(r.menuReady, "continue");
});

test("boot: no key before the front end's xo.msgContinue line, then a settle; without the line it falls back to frames", async () => {
  const dir = tmp();
  let f = fake({}); f.st.probe = { scene: "menu" };
  f.st.lines.push("03:00 [+ 35] [1] INFO  [auto] status: fps=60 frame=1346 focused=0"); // frames passed during the loading screen
  let ctx = F.makeCtx(mcfg(dir), "W", { startedMs: Date.now() - 100000, pid: process.pid }, { runId: "bc", shotDir: dir, drv: f.drv });
  let keysAtContinue = null;
  setTimeout(() => { keysAtContinue = f.st.keys.length; f.st.lines.push(CONTINUE); }, 1200);
  const t = Date.now();
  let r = await F.boot(ctx, { settleMs: 800 });
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.equal(r.menuReady, "continue");
  assert.equal(keysAtContinue, 0, "no key was sent during the loading screen");
  assert.ok(Date.now() - t >= 2000 - 50, "waited for the line and the settle");
  f = fake({}); f.st.probe = { scene: "menu" }; f.st.lines.push("03:00 [+ 35] [1] INFO  [auto] status: fps=60 frame=1346 focused=0");
  ctx = F.makeCtx(mcfg(dir), "W", { startedMs: Date.now() - 100000, pid: process.pid }, { runId: "bd", shotDir: dir, drv: f.drv });
  r = await F.boot(ctx, { readySec: 1, settleMs: 10 });
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.equal(r.menuReady, "frames");
});

test("netBoot: the team step needs the online screen line, not only a screen change (lost DOWN walked into Local Game)", async () => {
  const dir = tmp();
  let n = 0;
  // every key changes the screen, but the online main screen never opens
  let f = fake({ onKey: (k, st) => { if (/^key /.test(k)) st.frame = P.blank(64, 36, ++n % 2 ? [200, 200, 200] : [40, 40, 40]); } });
  let ctx = F.makeCtx(mcfg(dir), "A", { startedMs: 0, pid: process.pid }, { runId: "nt", shotDir: dir, drv: f.drv });
  let r = await F.runFlow(ctx, "net-boot", async () => { await F.actSteps(ctx, F.ROUTES.bootNet.A, "boot", { logSec: 1 }); });
  assert.equal(r.ok, false); assert.equal(r.failed.step, "boot-team");
  f = fake({ onKey: (k, st) => { if (/^key /.test(k)) st.frame = P.blank(64, 36, ++n % 2 ? [200, 200, 200] : [40, 40, 40]); if (k === "key RETURN" && st.keys.length > 2) st.lines.push(ONLINE); } });
  ctx = F.makeCtx(mcfg(dir), "A", { startedMs: 0, pid: process.pid }, { runId: "nu", shotDir: dir, drv: f.drv });
  r = await F.runFlow(ctx, "net-boot", async () => { await F.actSteps(ctx, F.ROUTES.bootNet.A, "boot", { logSec: 1 }); });
  assert.equal(r.ok, true, JSON.stringify(r.failed));
});

test("netHost / netJoin: the lobby is verified by the net state line; a missing line fails with a shot", async () => {
  const dir = tmp();
  const f = fake({ onKey: (k, st) => { if (k === "wait 5000") st.lines.push("02:46:00.000 [+  1.0] [1] INFO  [net] state WaitingSimChannel -> WaitingGameStart(lobby)"); } });
  const ctx = F.makeCtx(mcfg(dir), "A", { startedMs: 0, pid: process.pid }, { runId: "h1", shotDir: dir, drv: f.drv });
  let r = await F.netHost(ctx, { sec: 2 });
  assert.equal(r.ok, true, JSON.stringify(r.failed));
  assert.deepEqual(r.steps.map((s) => s.step), ["keys", "lobby"]);
  assert.equal(f.st.keys.filter((k) => k === "key RETURN").length, 4); // e2e host route
  const f2 = fake(); const ctx2 = F.makeCtx(mcfg(dir), "B", { startedMs: 0, pid: process.pid }, { runId: "h2", shotDir: dir, drv: f2.drv });
  r = await F.netJoin(ctx2, { sec: 1 });
  assert.equal(r.failed.step, "lobby"); assert.ok(fs.existsSync(r.failed.shot));
});

test("netBoot: a step whose keys do not change the screen fails (a lost key press is caught, not skipped)", async () => {
  const dir = tmp();
  const f = fake(); // the screen never changes
  const ctx = F.makeCtx(mcfg(dir), "B", { startedMs: 0, pid: process.pid }, { runId: "nb", shotDir: dir, drv: f.drv });
  const orig = ctx.keys; void orig;
  const r = await F.runFlow(ctx, "x", async () => { await F.step(ctx, "boot-team", async () => !!(await F.act(ctx, ["key DOWN"], { maxSec: 2, name: "t" }))); });
  assert.equal(r.failed.step, "boot-team");
});

test("netBoot: team keys per slot A..D", () => {
  assert.deepEqual(Object.keys(F.ROUTES.bootNet), ["A", "B", "C", "D"]);
  const downs = (sl) => F.ROUTES.bootNet[sl][1][1].filter((k) => k === "key DOWN").length;
  assert.deepEqual(["A", "B", "C", "D"].map(downs), [0, 1, 2, 3]);
});

test("readyUp: DOWN walks the focus to the grenade, RETURN adds an orange icon", async () => {
  const dir = tmp();
  let downs = 0;
  const f = fake({
    onKey: (k, st) => {
      if (k === "key DOWN") { downs++; if (downs >= 2) st.frame = lobbyFrame([PURPLE, PURPLE, PURPLE, PURPLE], YELLOW); }
      if (k === "key RETURN" && downs >= 2) st.frame = lobbyFrame([ORANGE, PURPLE, PURPLE, PURPLE], YELLOW);
    },
  });
  f.st.frame = lobbyFrame([PURPLE, PURPLE, PURPLE, PURPLE], PURPLE);
  const ctx = F.makeCtx(mcfg(dir), "B", { startedMs: 0, pid: process.pid }, { runId: "r1", shotDir: dir, drv: f.drv });
  const r = await F.readyUp(ctx);
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.equal(r.result, "ready"); assert.equal(downs, 2);
});

test("readyUp: a results screen is dismissed with RETURN, then the lobby is walked; a stuck screen fails", async () => {
  const dir = tmp();
  const RES = [60, 100, 200];
  const results = lobbyFrame([RES, RES, RES, RES], RES);
  let f = fake({ onKey: (k, st) => { if (k === "key RETURN" && st.frame === results) st.frame = lobbyFrame([PURPLE, PURPLE, PURPLE, PURPLE], YELLOW); else if (k === "key RETURN") st.frame = lobbyFrame([ORANGE, PURPLE, PURPLE, PURPLE], YELLOW); } });
  f.st.frame = results;
  let ctx = F.makeCtx(mcfg(dir), "B", { startedMs: 0, pid: process.pid }, { runId: "r2", shotDir: dir, drv: f.drv });
  let r = await F.readyUp(ctx);
  assert.equal(r.ok, true, JSON.stringify(r.failed));
  f = fake(); f.st.frame = results;
  ctx = F.makeCtx(mcfg(dir), "B", { startedMs: 0, pid: process.pid }, { runId: "r3", shotDir: dir, drv: f.drv });
  r = await F.readyUp(ctx);
  assert.equal(r.ok, false); assert.equal(r.failed.step, "ready-icon");
});

test("readyUp: the net state leaving the lobby counts as ready (match loading)", async () => {
  const dir = tmp();
  const f = fake({ onKey: (k, st) => { if (k === "key RETURN") st.lines.push("02:46:00.676 [+ 98.3] [1] INFO  [net] state WaitingGameStart(lobby) -> WaitingLoad"); } });
  f.st.frame = lobbyFrame([PURPLE, PURPLE, PURPLE, PURPLE], YELLOW);
  const ctx = F.makeCtx(mcfg(dir), "A", { startedMs: 0, pid: process.pid }, { runId: "r4", shotDir: dir, drv: f.drv });
  const r = await F.readyUp(ctx);
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.equal(r.result, "loading");
});

test("probeLast: newest va-probe status line of the session's events.jsonl", () => {
  const dir = tmp();
  const rec = (t, o) => JSON.stringify({ v: 1, t, cat: "mod", msg: JSON.stringify(o), data: { mod: "va-probe" } });
  const other = JSON.stringify({ v: 1, t: 9, cat: "mod", msg: "{\"scene\":\"x\"}", data: { mod: "other" } });
  fs.writeFileSync(`${dir}/events.jsonl`, [rec(1, { scene: "menu" }), rec(2, { scene: "match", online: false }), other, "{broken"].join("\n") + "\n");
  const p = F.probeLast({}, { sessionDir: dir });
  assert.equal(p.scene, "match"); assert.equal(p._t, 2);
  assert.equal(F.probeLast({}, { sessionDir: `${dir}/none` }), null);
  assert.equal(F.probeLast({}, null), null);
});

test("shots: grab keeps unique names va-<run>-<inst>-<label> and writes into shotDir", async () => {
  const dir = tmp(); const f = fake();
  const ctx = F.makeCtx(mcfg(dir), "W", { startedMs: 0, pid: process.pid }, { runId: "run9", shotDir: `${dir}/shots`, drv: f.drv });
  const s = await ctx.grab("a b/c");
  assert.equal(s.name, "va-run9-W-a_b_c"); assert.ok(fs.existsSync(s.file)); assert.equal(s.img.w, 1280);
});

test("lobbyIsolation: own pair names pass; a foreign peer name or a second lobby is a sighting", () => {
  const own = [
    '03:26:03.934 [+ 0.1] [1] INFO  LocalNet: slot 0 is "HostC" (7656)',
    '03:26:04.780 [+ 0.9] [1] INFO  LocalNet status: slot 1 "JoinD"; peers: [slot 0 HostC held 0 tx 0/0B rx 0/0B lost 0 delayed 0 stalls 0]',
    '03:27:17.098 [+ 73.2] [1] INFO  LocalNet: RequestLobbyList -> 1 lobbies',
  ];
  let r = F.lobbyIsolation(own, ["HostC", "JoinD"]);
  assert.equal(r.ok, true); assert.deepEqual(r.lobbyCounts, [1]); assert.deepEqual(r.foreign, []);
  r = F.lobbyIsolation([...own, '03:27:18 [+ 1] [1] INFO  LocalNet: slot 2 is "HostA" (7657)'], ["HostC", "JoinD"]);
  assert.equal(r.ok, false); assert.deepEqual(r.foreign, ["HostA"]);
  r = F.lobbyIsolation([...own, '03:27:19 [+ 1] [1] INFO  LocalNet: RequestLobbyList -> 2 lobbies'], ["HostC", "JoinD"]);
  assert.equal(r.ok, false);
});

test("matchStartWhy: a lifted start hold is not the cause; a member timeout and the abort are (va-10 run d3, 2026-11-26)", () => {
  const host = [
    "07:33:35.065 [+ 133.187] [50728] INFO  [starthold] levels holds the start: Caldera is a mod map; JoinB doesn't have foldspace",
    "07:33:35.372 [+ 133.531] [50728] INFO  [starthold] levels released",
    "07:34:02.639 [+ 160.797] [55748] WARN  LocalNet: lobby member JoinB timed out",
    "07:34:09.990 [+ 168.156] [50728] ERROR [net] ===== AbortGame(8021012d Net.NotViable) from 0070ad01 WormsMayhem.exe+0x30ad01  [site B: session not viable] match 1",
  ];
  const w = F.matchStartWhy(host);
  assert.deepEqual(w.holds, []);
  assert.deepEqual(w.timeouts, ["LocalNet: lobby member JoinB timed out"]);
  assert.match(w.aborts[0], /^\[net\] ===== AbortGame\(8021012d Net\.NotViable\)  \[site B/);
  const still = F.matchStartWhy(host.slice(0, 1));
  assert.equal(still.holds.length, 1);
  const why = F.matchStartReason({ A: still, B: F.matchStartWhy(["07:34:31 [+ 1] [4120] WARN  LocalNet: P2P session with HostA timed out -> P2PSessionConnectFail"]) });
  assert.match(why, /^A: start held: \[starthold\] levels holds the start: Caldera/);
  assert.match(why, /\| B: LocalNet: P2P session with HostA timed out/);
  assert.equal(F.matchStartReason({ A: F.matchStartWhy([]) }), "");
});

test("lastFrame: newest status frame counter; boot waits for the menu frame count", async () => {
  assert.equal(F.lastFrame(["x", "03:00 [+ 1] [1] INFO  [auto] status: fps=34.7 frame=1078 focused=0 | kb"]), 1078);
  assert.equal(F.lastFrame(["03:00 [+ 1] [1] INFO  [auto] status: fps=34.7 frame=900 focused=0", "03:00 [+ 6] [1] INFO  [auto] status: fps=11.2 frame=1829 focused=0"]), 1829);
  assert.equal(F.lastFrame([]), 0);
  const dir = tmp();
  const f = fake({}); f.st.probe = { scene: "menu" };
  f.st.lines.push("03:00 [+ 6] [1] INFO  [auto] status: fps=11.2 frame=500 focused=0");
  const ctx = F.makeCtx(mcfg(dir), "W", { startedMs: Date.now() - 100000, pid: process.pid }, { runId: "bf", shotDir: dir, drv: f.drv });
  setTimeout(() => f.st.lines.push("03:00 [+ 11] [1] INFO  [auto] status: fps=11.2 frame=1400 focused=0", CONTINUE), 1500);
  const t = Date.now();
  const r = await F.boot(ctx, { settleMs: 10 });
  assert.equal(r.ok, true, JSON.stringify(r.failed)); assert.ok(Date.now() - t >= 1000, "waited for the frame counter");
});
