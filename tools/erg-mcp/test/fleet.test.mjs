// Tool group "fleet" against the mock Oasis server and a scratch test environment: no game runs. The harness lib is the
// real tools/playtest (PT_CONFIG points it at temp instance folders), so the lease, deploy, restore and save checks are
// the harness's own; the two "games" are mock Oasis servers whose mcp.tools / mcp.call answer like the core test_* tools,
// plus a va-probe status file the mocks append to, as the game's probe does.
import assert from "node:assert/strict";
import { test } from "node:test";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import { fileURLToPath } from "node:url";
import { startMock } from "../../../web/test/e2e/mock-server.mjs";
import { spawnMcp } from "./harness.mjs";

const root = fileURLToPath(new URL("../../../web/dist", import.meta.url));
const sha = (p) => crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex");

const NAMES = ["fleet_prepare", "fleet_launch", "fleet_status", "fleet_restore", "game_tools", "game_tool", "lobby_boot", "lobby_host", "lobby_join", "lobby_ready", "match_start_local", "match_play", "match_end"];

function scratch() {
  const dir = fs.mkdtempSync(`${os.tmpdir()}/fleet-test-`).replace(/\\/g, "/");
  const inst = (name, pool, oasis) => ({ name, pool, oasis, pos: [0, 0] });
  const cfg = {
    testenv: `${dir}/testenv`, state: `${dir}/testenv/.va`, steamSave: `${dir}/SaveGame.xom`, steamInstallDir: `${dir}/steam`, documents: `${dir}/docs`,
    checkForeign: false, checkPorts: false, exitGraceSec: 3600, staleGraceSec: 60,
    instances: { A: inst("HostA", "P1", 8811), B: inst("JoinB", "P1", 8812), W: inst("SoloW", "P3", 8815) },
  };
  for (const i of Object.keys(cfg.instances)) {
    fs.mkdirSync(`${cfg.testenv}/${i}/Melange`, { recursive: true });
    fs.writeFileSync(`${cfg.testenv}/${i}/Melange.ini`, `[LocalNet]\nName=${cfg.instances[i].name}\n`);
  }
  fs.mkdirSync(cfg.documents, { recursive: true });
  fs.writeFileSync(cfg.steamSave, crypto.randomBytes(256));
  fs.writeFileSync(`${dir}/pt-config.json`, JSON.stringify(cfg));
  return { dir, cfg, env: { PT_CONFIG: `${dir}/pt-config.json` } };
}

/** Two fake peers: probe status lines in <inst>/Melange/session/events.jsonl, and mock servers answering mcp.*. */
async function fakePair(cfg, leaseId, { mismatchAt = 0, startTurn = 1, noState = false } = {}) {
  const st = { turn: startTurn, seq: 0, calls: [] };
  const insts = ["A", "B"];
  const session = (i) => `${cfg.testenv}/${i}/Melange/session`;
  const probe = (i) => {
    st.seq++;
    const status = {
      seq: st.seq, scene: "match", online: true, health: [100, 100], alive: [1, 1], weaponId: null,
      match: { tick: 1000 + st.turn * 500, turn: st.turn, team: st.turn % 2, worm: 0, phase: "play", localTurn: insts[st.turn % 2] === i, turnLeftMs: 30000 },
    };
    fs.appendFileSync(`${session(i)}/events.jsonl`, JSON.stringify({ cat: "mod", t: st.seq, wall: new Date().toISOString(), data: { mod: "va-probe" }, msg: JSON.stringify(status) }) + "\n");
  };
  const digest = (i, turn) => (mismatchAt && turn === mismatchAt && i === "B" ? "bbbb" : `d${turn}`);
  const surface = {
    available: true, rev: 1, phase: "match",
    tools: ["test_state", "test_skip_turn", "test_fire"].filter((n) => !(noState && n === "test_state")).map((name) => ({ name, mod: "core", mutating: name !== "test_state", available: true })),
  };
  const mocks = {};
  for (const i of insts) {
    fs.mkdirSync(session(i), { recursive: true });
    mocks[i] = await startMock({
      root,
      extra: {
        methods: ["mcp.tools", "mcp.call"],
        handlers: {
          "mcp.tools": () => surface,
          "mcp.call": ({ name, arguments: args }) => {
            st.calls.push({ inst: i, name, args });
            const text = (o) => ({ content: [{ type: "text", text: JSON.stringify(o) }], structuredContent: o, isError: false });
            if (name === "test_state") {
              return text({ inMatch: true, turn: st.turn, water: 0, turnDigests: Array.from({ length: st.turn }, (_, k) => ({ turn: k + 1, team: (k + 1) % 2, tick: 1000, digest: digest(i, k + 1) })) });
            }
            if (name === "test_skip_turn") {
              st.turn++;
              for (const j of insts) probe(j);
              return text({ started: true, turn: st.turn - 1 });
            }
            return { content: [{ type: "text", text: "no such tool" }], isError: true };
          },
        },
      },
    });
    fs.writeFileSync(`${cfg.testenv}/${i}/Melange/oasis_url.txt`, mocks[i].url);
    fs.mkdirSync(`${cfg.state}/runs/${leaseId}/${i}`, { recursive: true });
    fs.writeFileSync(`${cfg.state}/runs/${leaseId}/${i}/game.json`, JSON.stringify({ inst: i, leaseId, pid: process.pid, start: "", startedMs: Date.now(), hwnd: "0", sessionDir: session(i), ready: true, oasisSource: "instance" }));
  }
  for (const i of insts) probe(i);
  return { st, close: () => Promise.all(Object.values(mocks).map((m) => m.close?.())) };
}

test("the fleet tools are listed with schemas", async () => {
  const m = spawnMcp({ PT_CONFIG: scratch().env.PT_CONFIG });
  try {
    await m.initialize();
    const list = (await m.request("tools/list", {})).result.tools;
    for (const n of NAMES) {
      const t = list.find((x) => x.name === n);
      assert.ok(t, `tools/list has ${n}`);
      assert.ok(t.description.length > 60, `${n} is described`);
    }
    const noLease = await m.tool("fleet_status");
    assert.ok(!noLease.isError && Array.isArray(noLease.json.leases), noLease.text);
    const bad = await m.tool("game_tools", { instance: "A" });
    assert.ok(bad.isError && /no lease/.test(bad.text), bad.text);
  } finally {
    await m.close();
  }
});

test("prepare, status, game tools, play turns, a mismatch, end", async () => {
  const { dir, cfg, env } = scratch();
  const m = spawnMcp(env);
  let fake;
  try {
    await m.initialize();
    const saveBefore = sha(cfg.steamSave);

    // lease + deploy (no build: the profile and the ini only)
    const p = await m.tool("fleet_prepare", { mode: "pair", maxMinutes: 5, purpose: "fleet unit test" });
    assert.ok(!p.isError, p.text);
    const id = p.json.lease;
    assert.deepEqual(p.json.insts, ["A", "B"]);
    assert.equal(p.json.saveSha256, saveBefore);
    const ini = fs.readFileSync(`${cfg.testenv}/A/Melange.ini`, "utf8");
    assert.match(ini, /\[Testing\]/);
    assert.match(ini, /Enabled=1/);
    assert.match(ini, /\[LocalNet\]/);

    // a second pair cannot take the pool
    const busy = await m.tool("fleet_prepare", { mode: "pair" });
    assert.ok(busy.isError && busy.json.error === "busy", busy.text);

    // launching a game that is not there fails by name
    const l = await m.tool("fleet_launch", { instances: ["A"] });
    assert.ok(l.isError && /WormsMayhem\.exe/.test(l.text), l.text);

    // the games are not launched yet
    const s0 = await m.tool("fleet_status");
    assert.equal(s0.json.leases[0].id, id);
    assert.equal(s0.json.leases[0].mine, true);
    assert.equal(s0.json.leases[0].games[0].launched, false);
    const noGame = await m.tool("game_tools", { instance: "A" });
    assert.ok(noGame.isError && /not been launched/.test(noGame.text), noGame.text);

    fake = await fakePair(cfg, id);
    const s1 = await m.tool("fleet_status", { lease: id });
    assert.equal(s1.json.leases[0].games[0].launched, true);
    assert.equal(s1.json.leases[0].games[0].probe.turn, 1);

    const gt = await m.tool("game_tools", { instance: "A" });
    assert.ok(!gt.isError, gt.text);
    assert.deepEqual(gt.json.tools.map((x) => x.name), ["test_state", "test_skip_turn", "test_fire"]);
    const st = await m.tool("game_tool", { instance: "B", name: "test_state" });
    assert.ok(!st.isError, st.text);
    assert.match(st.text, /turnDigests/);
    const nope = await m.tool("game_tool", { instance: "B", name: "nothing" });
    assert.ok(nope.isError);

    // three turns, skipping, digests equal each turn (from test_state)
    const play = await m.tool("match_play", { turns: 3, action: "skip", waitSec: 20 });
    assert.ok(!play.isError, play.text);
    assert.equal(play.json.played, 3);
    assert.equal(play.json.digestSource, "test_state");
    assert.equal(play.json.allEqual, true);
    assert.deepEqual(play.json.turns.map((t) => t.turn), [1, 2, 3]);
    assert.deepEqual(play.json.turns.map((t) => t.local), ["B", "A", "B"]);
    assert.ok(play.json.turns.every((t) => t.action.via === "test_skip_turn" && t.equal), play.text);
    assert.equal(fake.st.calls.filter((c) => c.name === "test_skip_turn").length, 3);

    // a digest that differs on one peer stops the run and says so
    await fake.close();
    fake = await fakePair(cfg, id, { startTurn: 4, mismatchAt: 5 });
    const bad = await m.tool("match_play", { turns: 2, action: "skip", waitSec: 20 });
    assert.ok(bad.isError, bad.text);
    assert.equal(bad.json.mismatch, true);
    assert.match(bad.json.error, /DIGEST MISMATCH/);

    // end: killed, restored, the save unchanged, and the lease is gone
    await fake.close();
    fake = null;
    const e = await m.tool("match_end");
    assert.ok(!e.isError, e.text);
    assert.equal(e.json.endReason, "released");
    assert.equal(e.json.save.unchanged, true);
    assert.equal(e.json.save.sha256Before, saveBefore);
    assert.deepEqual(e.json.survivors, []);
    assert.equal(sha(cfg.steamSave), saveBefore);
    const again = await m.tool("fleet_restore", { lease: id });
    assert.ok(!again.isError && again.json.already, again.text);
    assert.deepEqual((await m.tool("fleet_status")).json.leases, []);
    assert.ok(!fs.readFileSync(`${cfg.testenv}/A/Melange.ini`, "utf8").includes("Testing"), "the ini is restored");
  } finally {
    await fake?.close();
    await m.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("a build without test_state compares the probe's health and alive lists", async () => {
  const { dir, cfg, env } = scratch();
  const m = spawnMcp(env);
  let fake;
  try {
    await m.initialize();
    const p = await m.tool("fleet_prepare", { mode: "pair", maxMinutes: 5 });
    assert.ok(!p.isError, p.text);
    fake = await fakePair(cfg, p.json.lease, { noState: true });
    const play = await m.tool("match_play", { turns: 2, action: "skip", waitSec: 20 });
    assert.ok(!play.isError, play.text);
    assert.equal(play.json.digestSource, "probe");
    assert.equal(play.json.allEqual, true);
    assert.ok(play.json.turns.every((t) => Object.values(t.digests).every((d) => /^[0-9a-f]{16}$/.test(d))), play.text);
    await fake.close();
    fake = null;
    const e = await m.tool("match_end");
    assert.ok(!e.isError && e.json.save.unchanged, e.text);
  } finally {
    await fake?.close();
    await m.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
