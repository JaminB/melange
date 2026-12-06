// turns.mjs without a game: the panel table and keys, the log matchers, and wait/select/fire/end against a scripted
// driver (probe lines, Net log, Melange.log, keys and RPC come from the test).
import test from "node:test";
import assert from "node:assert/strict";
import * as T from "../lib/turns.mjs";

test("turns: weapons by id, engine name and short name; cells from the panel table", () => {
  assert.equal(T.weapon(1).name, "kWeaponBazooka");
  assert.equal(T.weapon("kWeaponGrenade").cell, 6);
  assert.equal(T.weapon("shotgun").cell, 2);
  assert.deepEqual([T.weapon("Sheep").row, T.weapon("Sheep").col], [3, 2]);
  assert.equal(T.weapon("supersheep").cell, 23); // row 3 col 5, proven by keys (time-sync memory)
  assert.equal(T.weapon("bat").cell, 14); // DOWN x2 RIGHT x2 (Kindjal run)
  assert.equal(T.weapon("surrender").cell, 38); // e2e FlagNav DOWN x6 RIGHT x2
  assert.equal(T.weapon("nope"), null);
  assert.equal(T.weapon(32), null); // kWeaponOneAfterLast is not on the panel
  assert.equal(new Set(T.PANEL.map((p) => p.cell)).size, T.PANEL.length);
  for (const c of [29, 39, 40]) assert.equal(T.PANEL.find((p) => p.cell === c), undefined);
});

test("turns: panel keys open, home with UP x7 LEFT x6, walk to the cell 250 ms apart, RETURN", () => {
  const k = T.panelKeys(T.weapon("sheep").cell);
  assert.deepEqual(k.slice(0, 2), ["click right", "wait 1000"]);
  const keys = k.filter((x) => x.startsWith("key "));
  assert.deepEqual(keys, [...Array(7).fill("key UP"), ...Array(6).fill("key LEFT"), ...Array(3).fill("key DOWN"), ...Array(2).fill("key RIGHT"), "key RETURN"]);
  assert.ok(k.filter((x) => x.startsWith("wait ")).slice(1, -1).every((x) => x === "wait 250"));
  assert.equal(T.panelKeys(0, { open: false })[0], "key UP");
});

test("turns: Net log selections and kit lines", () => {
  const net = [
    "[10200] WXWeaponPanelLogicEntity.cpp(367):\t\tWXWeaponPanelLogicEntity MsgWeaponDelayedChanged->MsgWeaponSelected : kWeaponGrenade",
    "[10200] LogicalWeaponManagerService.cpp(264):\t\tLogicalWeaponManagerService::WeaponSelected : kWeaponGrenade",
    "[28600] LogicalWeaponManagerService.cpp(264):\t\tLogicalWeaponManagerService::WeaponSelected : kWeaponBazooka",
  ];
  assert.deepEqual(T.selections(net), [{ name: "kWeaponGrenade", stamp: 10200 }, { name: "kWeaponBazooka", stamp: 28600 }]);
  const log = [
    "04:18:49.839 [+ 328.078] [42324] INFO  [mod] va-kit @501: kit: hotseat turn 1 at 501",
    "04:18:50.059 [+ 328.297] [42324] INFO  [mod] va-kit @511: kit: pick turn 1 weapon 2 at 511 -> ok",
    "04:18:50.178 [+ 328.422] [42324] INFO  [mod] va-kit @517: kit: turn 1 tick 517 team 1 slot 4 weapon 2 plan 2 hp: 0=100 1=100 8=0x",
    "04:18:55.842 [+ 334.078] [42324] INFO  [mod] va-kit @801: kit: end turn 1 at 801 -> ok",
    "04:18:58.242 [+ 336.484] [42324] INFO  [mod] va-kit @921: kit: Turn.Ended at 921 turn 1",
    "x [mod] va-kit @1200: kit: end turn 2 skipped at 1200 (turn already ended)",
  ];
  const k = T.kitLines(log);
  assert.deepEqual(k.map((x) => x.k), ["hotseat", "pick", "state", "end", "ended", "end-skipped"]);
  assert.equal(k[1].weapon, 2); assert.equal(k[2].slot, 4); assert.equal(k[2].hp, "0=100 1=100 8=0x"); assert.equal(k[4].tick, 921);
});

test("turns: aim parsing and shot plans per input path", () => {
  assert.deepEqual(T.parseAim("down:700"), { dir: "down", n: 700 });
  assert.equal(T.parseAim(""), null);
  assert.throws(() => T.parseAim("left:3"));
  assert.deepEqual(T.shotPlan("drive", { aim: { dir: "down", n: 600 }, power: 300 }).calls, [{ hold: ["AimDown"], ms: 600 }, { hold: ["Fire"], ms: 300 }]);
  assert.deepEqual(T.shotPlan("drive", { aim: { dir: "down", n: 600 }, power: 300, first: false }).calls, [{ hold: ["Fire"], ms: 300 }]);
  assert.deepEqual(T.shotPlan("click", { aim: { dir: "down", n: 700 }, power: 400 }).keys, ["mouse 0 700", "wait 300", "click left 400", "wait 300"]);
  assert.deepEqual(T.shotPlan("click", { aim: { dir: "up", n: 50 } }).keys.slice(0, 1), ["mouse 0 -50"]);
  assert.deepEqual(T.shotPlan("keys", { aim: { dir: "down", n: 500 }, power: 400, fireKey: "LCONTROL" }).keys, ["key F 500", "wait 300", "key LCONTROL 400", "wait 300"]);
  assert.throws(() => T.shotPlan("keys", { power: 400 }), /left mouse button/);
  assert.deepEqual(T.shotPlan("console", { aim: { dir: "down", n: 300 }, power: 400 }).holds, [{ input: "AimDown", ms: 300 }, { input: "Fire", ms: 400 }]);
  assert.equal(T.consoleMsg("Fire", "Pressed"), "SendMessage('Input.FirePressed')");
  assert.deepEqual(T.shotPlan("press", { aim: { dir: "down", n: 1200 }, power: 400 }).keys, ["va.press Input.AimDown 1200", "wait 1500", "va.press Input.Fire 400", "wait 700"]);
});

// A scripted game: `_d.state` is the probe; onKeys/onRpc move it; `_d.net` and `_d.logLines` are the Net log and Melange.log.
function mk(inst, state, { onKeys, onRpc } = {}) {
  const d = { state, net: [], logLines: [], keysSent: [], rpcs: [], seq: 1 };
  return {
    inst, _d: d,
    probe: () => ({ v: 1, seq: d.seq++, scene: "match", online: !!d.state.online, match: { tick: 0, turn: d.state.turn, team: d.state.team, worm: 0, phase: d.state.phase, localTurn: d.state.localTurn !== false }, health: d.state.health || [[100]], weaponId: d.state.weaponId, weapon: d.state.weapon }),
    keys: async (lines) => { d.keysSent.push(...lines); onKeys?.(lines, d); return { found: true }; },
    rpc: async (m, p) => { d.rpcs.push([m, p]); return onRpc ? onRpc(m, p, d) : { ok: true, text: "" }; },
    mark: () => d.net.length,
    net: (m) => d.net.slice(m ?? 0),
    log: () => d.logLines,
    sleep: async () => {},
  };
}

test("turns: waitTurn finds the machine whose probe says play and localTurn, after a turn number", async () => {
  const A = mk("A", { turn: 3, team: 1, phase: "play", localTurn: false, online: true });
  const B = mk("B", { turn: 3, team: 1, phase: "play", localTurn: true, online: true });
  const r = await T.waitTurn([A, B], { sec: 1 });
  assert.equal(r.ok, true); assert.equal(r.local, "B"); assert.equal(r.turn, 3); assert.equal(r.online, true);
  const r2 = await T.waitTurn([A, B], { after: 3, sec: 0 });
  assert.equal(r2.ok, false); assert.match(r2.why, /after turn 3/);
});

test("turns: select by panel waits for the panel, sends the arrows, verifies WeaponSelected", async () => {
  const W = mk("W", { turn: 1, team: 0, phase: "play" }, {
    onRpc: (m) => (m === "lua.eval" ? { ok: true, text: "true" } : {}),
    onKeys: (lines, d) => { if (lines.includes("key RETURN")) { d.net.push("[5000] LogicalWeaponManagerService.cpp(264):\t\tLogicalWeaponManagerService::WeaponSelected : kWeaponShotgun"); d.state.weaponId = 9; d.state.weapon = "kWeaponShotgun"; } },
  });
  const r = await T.select(W, { weapon: "shotgun", via: "panel", sec: 1 });
  assert.equal(r.ok, true, r.why); assert.equal(r.stamp, 5000); assert.equal(r.probeWeapon, "kWeaponShotgun");
  assert.deepEqual(W._d.keysSent.slice(0, 2), ["click right", "wait 1000"]);
  assert.equal(W._d.keysSent.filter((k) => k === "key RIGHT").length, 2);
  // the panel did not open: no arrows go out (they would walk or aim the worm)
  const X = mk("X", { turn: 1, phase: "play" }, { onRpc: () => ({ ok: true, text: "false" }) });
  const rx = await T.select(X, { weapon: "bazooka", via: "panel", sec: 0 });
  assert.equal(rx.ok, false); assert.match(rx.why, /did not open/); assert.equal(X._d.keysSent.some((k) => k.startsWith("key ")), false);
  // offline, the click does not open it: the match console posts the panel's open message, then the same arrows
  let opened = false;
  const C = mk("C", { turn: 1, phase: "play" }, {
    onRpc: (m, p) => { if (p.target === "match") { opened = true; return { ok: true, text: "" }; } return { ok: true, text: String(opened) }; },
    onKeys: (lines, d) => { if (lines.includes("key RETURN")) d.net.push("[7000] LogicalWeaponManagerService::WeaponSelected : kWeaponSheep"); },
  });
  const rc = await T.select(C, { weapon: "sheep", via: "panel", sec: 0 });
  assert.equal(rc.ok, true, rc.why); assert.equal(rc.opener, "console"); assert.equal(C._d.rpcs.find(([, p]) => p.target === "match")[1].code, "SendMessage('Input.OpenPanelPressed')");
  // online on the spectator: refused
  const S = mk("S", { turn: 1, phase: "play", online: true, localTurn: false });
  assert.match((await T.select(S, { weapon: 1, via: "panel" })).why, /not the active machine/);
});

test("turns: select by kit checks the kit's pick of the latest hot seat and the Net log", async () => {
  const B = mk("B", { turn: 2, phase: "play", online: true, weaponId: 1, weapon: "kWeaponBazooka" });
  B._d.logLines = ["[mod] va-kit @501: kit: hotseat turn 1 at 501", "[mod] va-kit @511: kit: pick turn 1 weapon 2 at 511 -> ok",
    "[mod] va-kit @1421: kit: hotseat turn 2 at 1421", "[mod] va-kit @1431: kit: pick turn 2 weapon 1 at 1431 -> ok"];
  B._d.net = ["[28600] LogicalWeaponManagerService::WeaponSelected : kWeaponBazooka"];
  const r = await T.select(B, { weapon: "bazooka", via: "kit", sec: 0 });
  assert.equal(r.ok, true, r.why); assert.equal(r.kit.tick, 1431);
  const r2 = await T.select(B, { weapon: "grenade", via: "kit", sec: 0 });
  assert.equal(r2.ok, false); assert.match(r2.why, /picked weapon 1/);
});

test("turns: fire drives offline, refires a weapon that stays in play (shotgun), and needs the phase to leave play", async () => {
  let fires = 0;
  const W = mk("W", { turn: 2, phase: "play", weaponId: 9 }, {
    onRpc: (m, p, d) => { if (p.hold?.[0] === "Fire" && ++fires === 2) d.state.phase = "retreat"; return { held: [] }; },
  });
  const r = await T.fire(W, { aim: { dir: "down", n: 500 }, power: 300, refireSec: 0, sec: 0 });
  assert.equal(r.ok, true, r.why); assert.equal(r.via, "drive"); assert.equal(r.shots, 2); assert.equal(r.leftPlay.phase, "retreat");
  assert.deepEqual(W._d.rpcs.map(([, p]) => p.hold[0]), ["AimDown", "Fire", "Fire"]); // aim once
  // online: a click on the active machine
  const A = mk("A", { turn: 1, phase: "play", online: true, weaponId: 1 }, { onKeys: (l, d) => { if (l.some((x) => x.startsWith("click left"))) d.state.phase = "retreat"; } });
  const ra = await T.fire(A, { aim: { dir: "down", n: 700 }, power: 400, refireSec: 0, sec: 0 });
  assert.equal(ra.ok, true, ra.why); assert.equal(ra.via, "click"); assert.deepEqual(A._d.keysSent.slice(0, 3), ["mouse 0 700", "wait 300", "click left 400"]);
  // nothing happens: not ok, the reason says the shot did not fire
  const N = mk("N", { turn: 1, phase: "play", weaponId: 1 }, { onRpc: () => ({}) });
  const rn = await T.fire(N, { refireSec: 0, sec: 0 });
  assert.equal(rn.ok, false); assert.match(rn.why, /did not fire/); assert.equal(rn.shots, 2);
  // input.drive refused online
  const O = mk("O", { turn: 1, phase: "play", online: true, weaponId: 1 });
  assert.match((await T.fire(O, { via: "drive" })).why, /offline matches only/);
  // console: press and release through the match console
  const K = mk("K", { turn: 1, phase: "play", online: true, weaponId: 1 }, { onRpc: (m, p, d) => { if (p.code === "SendMessage('Input.FireReleased')") d.state.phase = "retreat"; return { ok: true, text: "" }; } });
  const rk = await T.fire(K, { via: "console", aim: { dir: "down", n: 300 }, power: 400, maxShots: 1, sec: 0 });
  assert.equal(rk.ok, true, rk.why); assert.deepEqual(K._d.rpcs.map(([, p]) => p.code), ["SendMessage('Input.AimDownPressed')", "SendMessage('Input.AimDownReleased')", "SendMessage('Input.FirePressed')", "SendMessage('Input.FireReleased')"]);
  // online auto: the click first, then va.press when the click did not leave play
  const P2 = mk("P2", { turn: 1, phase: "play", online: true, weaponId: 1 }, { onKeys: (l, d) => { if (l.some((x) => x.startsWith("va.press Input.Fire"))) d.state.phase = "retreat"; } });
  const rp = await T.fire(P2, { aim: { dir: "down", n: 1200 }, power: 400, maxShots: 1, refireSec: 0, sec: 0 });
  assert.equal(rp.ok, true, rp.why); assert.equal(rp.via, "click"); assert.equal(rp.fallbackUsed, "press"); assert.equal(rp.leftPlay.by, "press");
  // no weapon in hand: refused before any input
  const E = mk("E", { turn: 1, phase: "play" });
  assert.match((await T.fire(E, {})).why, /holds no weapon/); assert.equal(E._d.rpcs.length, 0);
  // online fallback: the click does nothing, the keyboard shot (aimed again) leaves play
  const F = mk("F", { turn: 1, phase: "play", online: true, weaponId: 1 }, { onKeys: (l, d) => { if (l.some((x) => x.startsWith("key LCONTROL"))) d.state.phase = "retreat"; } });
  const rf = await T.fire(F, { aim: { dir: "down", n: 700 }, power: 400, maxShots: 1, fallback: "keys", fireKey: "LCONTROL", refireSec: 0, sec: 0 });
  assert.equal(rf.ok, true, rf.why); assert.equal(rf.fallbackUsed, "keys"); assert.equal(rf.leftPlay.by, "keys"); assert.equal(rf.shots, 2);
  assert.deepEqual(F._d.keysSent, ["mouse 0 700", "wait 300", "click left 400", "wait 300", "key F 700", "wait 300", "key LCONTROL 400", "wait 300"]);
});

test("turns: end offline through the match console; online waits for the kit's Turn.Ended", async () => {
  const W = mk("W", { turn: 4, phase: "play" }, { onRpc: (m, p, d) => { d.state.phase = "none"; return { ok: true, text: "" }; } });
  const r = await T.endTurn(W, { sec: 0 });
  assert.equal(r.ok, true, r.why); assert.equal(r.via, "match");
  assert.deepEqual(W._d.rpcs[0], ["lua.eval", { target: "match", code: "SendMessage('Timer.TurnTimedOut')" }]);
  const B = mk("B", { turn: 1, phase: "play", online: true });
  B._d.logLines = ["[mod] va-kit @501: kit: hotseat turn 1 at 501", "[mod] va-kit @801: kit: end turn 1 at 801 -> ok", "[mod] va-kit @921: kit: Turn.Ended at 921 turn 1"];
  const rb = await T.endTurn(B, { sec: 0 });
  assert.equal(rb.ok, true, rb.why); assert.equal(rb.via, "kit"); assert.equal(rb.endedAt, 921);
});
