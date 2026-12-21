// The whole app logic against the helper core (node:crypto reference), over an in-memory transport.
import { test } from "node:test";
import assert from "node:assert/strict";
import { RelayTransport } from "../../src/app/relay";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import { heightAt, landBox, picture, snap, terrain, underCover } from "../../src/app/terrain";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper, PC_CLOCK } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const tick = () => new Promise((r) => setTimeout(r, 5));
async function until(what: () => unknown, label = "condition") {
  for (let i = 0; i < 400; i++) {
    if (what()) return;
    await tick();
  }
  assert.fail(`timed out waiting for ${label}`);
}

function world(options: Record<string, unknown> = {}) {
  let events: TransportEvents | null = null;
  const sent: Bytes[] = [];
  const helper = createHelper({ actMs: 5, ...options, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const net = { up: true };
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => (net.up ? e.up() : e.down(true))); },
    send: (f) => { sent.push(f); if (net.up) queueMicrotask(() => helper.receive(f)); },
    wake: () => {},
    stop: () => {},
  });
  const store = memoryStore();
  const make = () => new Session({ store, transport, app: "test", resendMs: 20, helloRetryMs: 50 });
  const link = `https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`;
  return { helper, store, make, link, sent, net, transport, events: () => events! };
}

const ready = (s: Session) => until(() => s.view.link === "ready" && s.view.puzzle, "a synced session");

async function paired(options?: Record<string, unknown>) {
  const w = world(options);
  const s = w.make();
  await s.start(w.link);
  await ready(s);
  return { ...w, s };
}

test("pairing, full sync, order, answer, grade and result", async () => {
  const { s, helper, store } = await paired();
  assert.ok(store.value.paired);
  assert.equal(store.value.pending, undefined);
  assert.equal("s" in store.value.paired!, false, "the one-time secret is not kept");
  assert.equal(s.view.status!.game, "match");
  assert.equal(s.view.world!.worms.length, 5);
  assert.equal(s.orderTurn(), "1:1");
  assert.equal(s.sendOrder(null, "holy", 4), false, "a pair not in options is never sent");
  assert.equal(s.sendOrder(null, "shotgun", 1), false, "our own worm is not among the targets here");
  assert.ok(s.sendOrder([1, 2, 3], "bazooka", 5));
  await until(() => s.view.order?.ok, "the order ack");
  assert.deepEqual(helper.orders[0].dest, [1, 2, 3]);
  assert.equal(s.sendAnswer("e2e5"), false);
  assert.ok(s.sendAnswer("e2e4"));
  assert.equal(s.sendAnswer("d2d4"), false, "one answer per turn");
  await until(() => s.view.result, "the result");
  assert.equal(s.view.graded!.level, 6);
  assert.equal(helper.answers.length, 1);
  s.stop();
});

test("an answer says when it was tapped, in the PC's clock, and keeps saying it when re-sent", async () => {
  const { s, helper } = await paired();
  await new Promise((r) => setTimeout(r, 50));   // the ping and its answer
  helper.dropAcks = true;
  const tapped = Date.now();
  assert.ok(s.sendAnswer("e2e4"));
  await until(() => helper.received.filter((m: { type: string }) => m.type === "answer").length >= 3, "re-sends");
  const sent = helper.received.filter((m: { type: string }) => m.type === "answer");
  assert.ok(Math.abs(sent[0].at - (tapped + PC_CLOCK)) < 250, `${sent[0].at - tapped - PC_CLOCK} ms off`);
  assert.ok(sent.every((m: { at: number }) => m.at === sent[0].at), "the first tap's time");
  s.stop();
});

test("an ack that is taken back says so", async () => {
  const { s, helper } = await paired();
  s.sendOrder(null, "bazooka", 4);
  await until(() => s.view.order?.ok, "the ack");
  helper.push({ type: "ack", re: s.view.order!.id, ok: false, code: "too_late", message: "Too late for this turn." });
  await until(() => s.view.order?.ok === false, "the second ack");
  assert.equal(s.view.order!.text, "Too late for this turn.");
  s.stop();
});

test("a restarted app reconnects with no code and no pair field", async () => {
  const { s, make, helper } = await paired();
  s.stop();
  const again = make();
  await again.start();
  await ready(again);
  assert.ok(helper.hellos[0].pair);
  assert.equal(helper.hellos.at(-1).pair, undefined);
  again.stop();
});

test("paired and refused the code's J, the app joins at once with its own; refused that too, it says so", async () => {
  const w = world();
  const tokens: string[] = [];
  const session = () => new Session({ store: w.store, transport: (_r: string, j: string) => (tokens.push(j), w.transport()), app: "test", helloRetryMs: 50 });
  const s = session();
  await s.start(w.link);
  await ready(s);
  const own = R.b64(R.pairedJoin(w.helper.identity, R.unb64(w.helper.hellos[0].device)));
  assert.notEqual(tokens[0], own);
  w.events().problem("bad_token");
  await until(() => tokens.length === 2 && w.helper.hellos.length === 2 && s.view.link === "ready", "back with its own J");
  assert.equal(tokens[1], own);
  assert.equal(w.store.value.paired!.j, own, "kept for next time");
  assert.equal(s.view.problem, null);
  w.events().problem("bad_token");
  await until(() => s.view.problem?.text === T.UNPAIRED, "refused its own J");
  assert.equal(tokens.length, 2);
  s.stop();
  const again = session();
  await again.start();
  await ready(again);
  assert.equal(tokens.at(-1), own);
  again.stop();
});

test("a used code is refused at the relay: it has run out, and the PC paired before is kept", async () => {
  const w = world();
  const s = w.make();
  await s.start(w.link);
  w.events().problem("bad_token");
  await until(() => s.view.problem?.text === T.EXPIRED, "run out");
  assert.equal(s.view.paired, false);
  assert.equal(w.store.value.pending, undefined);
  s.stop();
  const { s: s2, store, link, events } = await paired();
  const before = store.value.paired;
  await s2.pair(link.replace(/r=[^&]+/, `r=${R.b64(R.random(16))}`));
  events().problem("bad_token");
  await until(() => s2.view.problem?.text === T.EXPIRED, "run out");
  assert.deepEqual(store.value.paired, before);
  assert.equal(store.value.pending, undefined);
  s2.stop();
});

test("a lost ack is recovered by re-sending the same id, with one effect", async () => {
  const { s, helper } = await paired();
  helper.dropAcks = true;
  s.sendOrder(null, "bazooka", 4);
  await until(() => helper.received.filter((m: { type: string }) => m.type === "order").length >= 2, "a re-send");
  assert.equal(s.view.order!.ok, null);
  helper.dropAcks = false;
  await until(() => s.view.order?.ok, "the ack");
  assert.equal(helper.orders.length, 1);
  s.stop();
});

test("an order given while the PC is away is delivered after resync", async () => {
  const { s, helper, net, events } = await paired();
  net.up = false;
  s.sendOrder(null, "bazooka", 4);
  events().down(true);
  assert.equal(s.view.link, "no-pc");
  net.up = true;
  events().up();
  await until(() => s.view.order?.ok, "the ack after reconnecting");
  assert.equal(helper.orders.length, 1);
  s.stop();
});

test("out of turn an order goes to the next turn; a new turn clears the old puzzle", async () => {
  const { s, helper } = await paired();
  helper.nextTurn();
  await until(() => s.view.turn?.turn === "1:2", "turn 2");
  assert.equal(s.view.puzzle, null);
  assert.equal(s.view.options!.turn, "1:1", "the last weapons stay for the next turn's order");
  assert.equal(s.orderTurn(), "next");
  s.sendOrder(null, "bazooka", 4);
  await until(() => s.view.order?.ok, "ack");
  assert.equal(helper.orders[0].turn, "next");
  helper.nextTurn();
  await until(() => s.view.puzzle?.turn === "1:3", "turn 3");
  assert.ok(s.view.order, "the next-turn order belongs to this turn");
  s.stop();
});

test("an order for next waits through other teams' turns, unacked or not, and goes with the turn it was for", async () => {
  const { s, helper } = await paired();
  helper.nextTurn();
  await until(() => s.view.turn?.turn === "1:2", "turn 2");
  helper.dropAcks = true;
  assert.ok(s.sendOrder(null, "bazooka", 4));
  const id = s.view.order!.id;
  helper.push({ type: "turn", turn: "1:5", phase: "ordering", yours: false, msLeft: 60000 });
  await until(() => s.view.turn?.turn === "1:5", "a third team's turn");
  assert.equal(s.view.order?.id, id, "still there");
  const sent = helper.received.filter((m: { type: string }) => m.type === "order").length;
  await until(() => helper.received.filter((m: { type: string }) => m.type === "order").length > sent, "still re-sent");
  helper.dropAcks = false;
  await until(() => s.view.order?.ok === true, "acked late");
  helper.push({ type: "turn", turn: "1:6", phase: "ordering", yours: true, msLeft: 60000 });
  await until(() => s.view.turn?.turn === "1:6", "ours");
  assert.equal(s.view.order?.id, id, "it belongs to this turn");
  helper.push({ type: "turn", turn: "1:7", phase: "ordering", yours: false, msLeft: 60000 });
  await until(() => s.view.turn?.turn === "1:7", "after ours");
  assert.equal(s.view.order, null, "and is gone with it");
  s.stop();
});

test("a lobby or friend command is re-sent for a while, and then given up", async () => {
  let late = 0;
  const w = world();
  const s = new Session({ store: w.store, transport: w.transport, app: "test", resendMs: 20, helloRetryMs: 50, now: () => Date.now() + late });
  await s.start(w.link);
  await ready(s);
  w.helper.dropAcks = true;
  w.net.up = false;
  s.host();
  late = 25_000;   // the PC was asleep; it is back much later
  w.net.up = true;
  await until(() => s.view.asks.at(-1)?.ok === false, "given up");
  assert.equal(s.view.asks.at(-1)!.text, T.NO_REPLY);
  const sent = w.helper.received.filter((m: { type: string }) => m.type === "lobby.host").length;
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(w.helper.received.filter((m: { type: string }) => m.type === "lobby.host").length, sent, "and not sent again");
  s.stop();
});

test("an answer sent later than tapped says when it was tapped", async () => {
  const { s, helper } = await paired();
  await new Promise((r) => setTimeout(r, 50));
  const tapped = s.now() - 2500;
  assert.ok(s.sendAnswer("e2e4", tapped));
  await until(() => helper.received.some((m: { type: string }) => m.type === "answer"), "the answer");
  const sent = helper.received.find((m: { type: string }) => m.type === "answer");
  assert.ok(Math.abs(sent.at - (tapped + PC_CLOCK)) < 250, `${sent.at - tapped - PC_CLOCK} ms off`);
  s.stop();
});

test("a next-turn order needs no options of this turn, a current one does", async () => {
  const { s, helper } = await paired();
  helper.nextTurn();
  await until(() => s.view.turn?.turn === "1:2", "turn 2");
  helper.push({ type: "turn", turn: "1:3", phase: "ordering", yours: true, msLeft: 60000 });
  await until(() => s.view.turn?.turn === "1:3", "turn 3");
  assert.equal(s.view.options, null, "old weapons are not offered for a new turn of ours");
  assert.equal(s.orderTurn(), null);
  s.stop();
});

test("the PC's words about what to do reach the app; a match's end forgets its result", async () => {
  const { s, helper } = await paired();
  helper.push({ type: "result", turn: "1:1", level: 6, arrived: true, fired: true, weapon: "kWeaponBazooka", reason: "ok" });
  await until(() => s.view.result, "a result");
  helper.push({ type: "status", game: "closed", controller: false, message: "Close the game and start it again so your phone can connect." });
  await until(() => s.view.status?.game === "closed", "closed");
  assert.match(s.view.status!.message, /start it again/);
  assert.equal(s.view.result, null);
  assert.equal(T.weaponWords("kWeaponHolyHandGrenade"), "Holy Hand Grenade");
  assert.equal(T.reasonText("something_new"), "");
  s.stop();
});

test("an expired code says so and keeps the working PC", async () => {
  const good = await paired();
  good.s.stop();
  const s = good.make();
  await s.start();
  await ready(s);
  const before = good.store.value.paired;
  const other = world({ secretLifeMs: -1 });
  const store = memoryStore();
  const t = new Session({ store, app: "t", transport: (room) => (other.link.includes(room) ? otherTransport() : goodTransport()) });
  function otherTransport(): Transport {
    let e: TransportEvents;
    return {
      start: (ev) => { e = ev; queueMicrotask(() => e.up()); },
      send: (f) => queueMicrotask(() => {
        const m = JSON.parse(Buffer.from(f.subarray(1)).toString());
        assert.ok(m.pair);
        e.frame(new Uint8Array(R.helloFrame({ v: 1, error: "expired" })) as Bytes);
      }),
      wake() {}, stop() {},
    };
  }
  function goodTransport(): Transport { return { start() {}, send() {}, wake() {}, stop() {} }; }
  await store.save({ paired: before });
  await t.start();
  await t.pair(other.link);
  await until(() => t.view.problem, "the refusal");
  assert.equal(t.view.problem!.text, T.EXPIRED);
  assert.equal(store.value.pending, undefined);
  assert.deepEqual(store.value.paired, before);
  t.stop();
  s.stop();
});

const roomOf = (link: string) => new URLSearchParams(link.split("#")[1]).get("r");

test("a refused new code is still said once the working PC answers", async () => {
  const good = await paired();
  good.s.stop();
  const other = world({ secretLifeMs: -1 });
  const t = new Session({
    store: good.store, app: "t", helloRetryMs: 50,
    transport: (room, j) => (room === roomOf(other.link) ? other.transport : good.transport)(room, j),
  });
  await t.start();
  await ready(t);
  const readies = good.helper.received.filter((m: { type: string }) => m.type === "sync").length;
  await t.pair(other.link);
  await until(() => good.helper.received.filter((m: { type: string }) => m.type === "sync").length > readies, "the working PC again");
  await until(() => t.view.link === "ready", "ready");
  assert.equal(t.view.problem?.text, T.EXPIRED, "the refusal is not wiped by the old PC's ready");
  assert.equal(good.store.value.pending, undefined);
  // The note does not hold the connected screen hostage: OK takes the player back to the PC that works.
  t.dismiss();
  assert.equal(t.view.problem, null);
  assert.equal(t.view.link, "ready");
  t.stop();
});

test("a new code that works is not given up when the scan's time runs out", async () => {
  const good = await paired();
  good.s.stop();
  const other = world();
  const t = new Session({
    store: good.store, app: "t", helloRetryMs: 50, pendingMs: 150,
    transport: (room, j) => (room === roomOf(other.link) ? other.transport : good.transport)(room, j),
  });
  await t.start();
  await ready(t);
  await t.pair(other.link);
  await until(() => !good.store.value.pending && t.view.link === "ready", "paired with the new PC");
  assert.equal(good.store.value.paired?.r, roomOf(other.link));
  await new Promise((r) => setTimeout(r, 400));
  assert.equal(t.view.problem, null, "no 'code ran out' after it worked");
  assert.equal(t.view.link, "ready");
  assert.equal(good.store.value.paired?.r, roomOf(other.link));
  t.stop();
});

test("a scanned code nobody answers gives way to the paired PC", async () => {
  const good = await paired();
  good.s.stop();
  const other = world();
  other.net.up = false;   // its helper has gone: the room is joined, nobody answers
  const route = (room: string, j: string) => (room === roomOf(other.link) ? other.transport : good.transport)(room, j);
  const t = new Session({ store: good.store, app: "t", helloRetryMs: 50, pendingMs: 150, transport: route });
  await t.start();
  await ready(t);
  await t.pair(other.link);
  assert.ok(good.store.value.pending);
  await until(() => !good.store.value.pending && t.view.link === "ready", "back on the paired PC");
  assert.equal(t.view.problem?.text, T.EXPIRED);
  t.stop();
  // A restart long after the scan goes straight to the paired PC too.
  await good.store.save({ ...good.store.value, pending: { r: roomOf(other.link)!, h: "x", s: "x", j: "x" }, pendingAt: Date.now() - 3_600_000 });
  const late = new Session({ store: good.store, app: "t", helloRetryMs: 50, transport: route });
  await late.start();
  await until(() => !good.store.value.pending && late.view.link === "ready", "the paired PC after a restart");
  late.stop();
});

test("a code that is not ours says what to do", async () => {
  const { make } = world();
  const s = make();
  await s.start();
  assert.equal(await s.pair("https://example.com"), false);
  assert.equal(s.view.problem!.text, T.NOT_A_CODE);
  assert.equal(s.view.paired, false);
  s.stop();
});

test("a first code is remembered while the PC cannot be reached", async () => {
  const w = world();
  w.net.up = false;
  const s = w.make();
  await s.start(w.link);
  await until(() => s.view.link === "no-pc", "the relay join");
  assert.equal(s.view.paired, true, "not sent back to the scanner");
  s.stop();
  w.net.up = true;
  const again = w.make();
  await again.start();
  await ready(again);
  assert.ok(w.helper.hellos[0].pair);
  again.stop();
});

test("relay transport: joins, backs off, and stops when replaced", async () => {
  const sockets: FakeSocket[] = [];
  class FakeSocket {
    readyState = 0;
    binaryType = "";
    sent: unknown[] = [];
    onopen?: () => void;
    onclose?: () => void;
    onerror?: () => void;
    onmessage?: (e: { data: string }) => void;
    constructor(public url: string) { sockets.push(this); }
    send(d: unknown) { this.sent.push(d); }
    close() { this.readyState = 3; }
    say(m: object) { this.readyState = 1; this.onmessage!({ data: JSON.stringify(m) }); }
  }
  const log: string[] = [];
  const t = new RelayTransport({ url: "wss://r.example", room: "room", token: "J", WebSocket: FakeSocket as unknown as typeof WebSocket, firstRetryMs: 5 });
  t.start({ up: () => log.push("up"), down: (c) => log.push(`down ${c}`), frame: () => {}, problem: (p) => log.push(p) });
  assert.equal(sockets[0].url, "wss://r.example/r/room");
  sockets[0].onopen!();
  assert.deepEqual(JSON.parse(sockets[0].sent[0] as string), { t: "join", v: 1, role: "phone", token: "J" });
  sockets[0].say({ t: "joined", peer: false });
  sockets[0].say({ t: "peer", online: true });
  sockets[0].onclose!();
  await until(() => sockets.length === 2, "a reconnect");
  sockets[1].say({ t: "joined", peer: true });
  sockets[1].say({ t: "error", code: "replaced" });
  await new Promise((r) => setTimeout(r, 40));
  t.wake();
  assert.equal(sockets.length, 2);
  assert.deepEqual(log, ["down true", "up", "down false", "up", "replaced"]);
});


test("the land arrives whole, then by rows, and follows a crater", async () => {
  const { s, helper } = await paired();
  await until(() => s.view.terrain, "the land");
  const before = s.view.terrain!;
  assert.equal(before.data.length, 120 * 120);
  const h = heightAt(before, 61, 62)!;
  helper.crater(before.x0 + 61.5 * before.cell, before.z0 + 62.5 * before.cell, 6);
  await until(() => s.view.terrain!.rev === 2, "the crater");
  assert.ok(heightAt(s.view.terrain!, 61, 62)! < h - 4);
  assert.equal(heightAt(s.view.terrain!, 20, 20), heightAt(before, 20, 20));
  helper.setGame("menu");
  await until(() => s.view.terrain === null, "the land to go with the match");
  s.stop();
});

test("things and explosions on the map; a match's end clears them", async () => {
  const { s, helper } = await paired();
  helper.push({ type: "things", items: [{ id: 1, kind: "crate", pos: [1, 2, 3] }, { id: 2, kind: "drum", pos: [1, 2, 3] }, { id: 3, kind: "shot", pos: [1] }] });
  await until(() => s.view.things.length, "the crate");
  assert.deepEqual(s.view.things, [{ id: 1, kind: "crate", x: 1, y: 2, z: 3 }]);
  helper.push({ type: "boom", pos: [4, 5, 6], radius: 50 });
  await until(() => s.view.booms.length, "the explosion");
  assert.deepEqual([s.view.booms[0].x, s.view.booms[0].z, s.view.booms[0].r], [4, 6, 50]);
  helper.setGame("menu");
  await until(() => !s.view.things.length && !s.view.booms.length, "them to go");
  s.stop();
});

test("terrain that does not add up is left alone; destinations go on the ground", () => {
  // 6 x 3 cells of 10 units; heights -10 + (v - 1): water at 0 is v = 11.
  const rows = [[0, 0, 0, 0, 0, 0], [0, 41, 41, 5, 0, 0], [0, 41, 41, 5, 0, 101]];
  const data = Buffer.from(rows.flat()).toString("base64url");
  const m = { type: "terrain", map: "1:1", rev: 1, cols: 6, rows: 3, cell: 10, x0: 0, z0: 0, base: -10, step: 1, from: 0, data };
  const t = terrain(null, m)!;
  assert.equal(heightAt(t, 1, 1), 30);
  assert.equal(heightAt(t, 0, 0), null);
  for (const bad of [{ data: data.slice(4) }, { data: "!!!!" }, { cols: 7 }, { rows: 1000 }, { from: 1 }, { cell: 0 }, { x0: "1" }])
    assert.equal(terrain(null, { ...m, ...bad }), null, JSON.stringify(bad));
  assert.equal(terrain(t, { ...m, map: "2:1", from: 2, data: data.slice(16) }), t, "part of another map");
  assert.equal(heightAt(terrain(t, { ...m, rev: 2, from: 2, data: Buffer.from([0, 0, 0, 0, 0, 0]).toString("base64url") })!, 1, 2), null);

  assert.deepEqual(snap(t, 0, [], 14, 16), [14, 30, 16], "on land: that point, at the surface");
  assert.deepEqual(snap(t, 0, [], 36, 16), [25, 30, 15], "in water: the nearest land");
  assert.equal(snap({ ...t, data: new Uint8Array(18) }, 0, [], 14, 16), null);
  assert.deepEqual(landBox(t, 0), [10, 10, 60, 30]);
  const worm = { id: 1, team: 0, name: "w", x: 15, y: -40, z: 15, hp: 1, active: true };
  const all = { ...t, data: new Uint8Array(18).fill(41) };
  assert.equal(underCover(all, worm), true);
  assert.equal(underCover(all, { ...worm, y: 30 }), false);
  assert.deepEqual(snap(all, 0, [worm], 18, 18), [18, -40, 18], "beside a worm under cover: its height");
  const p = picture(t, 0);
  assert.equal(p.rgba.length, p.width * p.height * 4);
  // A cell with no surface is sea, also with the water below the lowest land (base -10).
  assert.deepEqual([...picture(t, -20).rgba.slice(0, 3)], [36, 110, 186]);
});

test("stops and a move only are sent only to a PC that knows them", async () => {
  const w = await paired();
  const s = w.s;
  await until(() => s.view.options?.ready === true);
  assert.equal(s.view.options!.stops, 3);
  assert.equal(s.sendStops([], null), false, "a move only needs somewhere to go");
  assert.equal(s.sendStops([[1, 2, 3], [1, 2, 3], [1, 2, 3], [1, 2, 3]], null), false);
  assert.equal(s.sendStops([[1, 2, 3]], { weapon: "holy", target: 4 }), false, "a pair not in options is never sent");
  assert.ok(s.sendStops([[1, 2, 3], [4, 5, 6]], null));
  await until(() => s.view.order?.ok === true);
  const move = w.helper.orders.at(-1);
  assert.deepEqual([move.stops, move.fire, move.weapon, move.target, move.dest], [[[1, 2, 3], [4, 5, 6]], false, null, null, null]);
  assert.ok(s.sendStops([[1, 2, 3]], { weapon: "bazooka", target: 5 }));
  await until(() => s.view.order?.ok === true);
  assert.equal(w.helper.orders.at(-1).fire, undefined);
  assert.equal(w.helper.orders.at(-1).hide, undefined, "no hiding place unless one is chosen");
  // "Then hide here": with a shot only, and only to a PC that takes it
  assert.equal(s.view.options!.hide, true);
  assert.ok(s.sendStops([[1, 2, 3]], { weapon: "bazooka", target: 5 }, [7, 8, 9]));
  await until(() => s.view.order?.ok === true);
  assert.deepEqual(w.helper.orders.at(-1).hide, [7, 8, 9]);
  assert.ok(s.sendStops([[1, 2, 3]], null, [7, 8, 9]));
  await until(() => s.view.order?.ok === true);
  assert.equal(w.helper.orders.at(-1).hide, undefined, "a move only has no shot to hide after");
  s.stop();

  const noHide = await paired({ hide: false });
  await until(() => noHide.s.view.options?.ready === true);
  assert.equal(noHide.s.view.options!.hide, undefined);
  assert.ok(noHide.s.sendStops([[1, 2, 3]], { weapon: "bazooka", target: 5 }, [7, 8, 9]));
  await until(() => noHide.s.view.order?.ok === true);
  assert.equal(noHide.helper.orders.at(-1).hide, undefined, "an older PC never gets one");
  noHide.s.stop();

  const old = await paired({ stops: 0 });
  await until(() => old.s.view.options?.ready === true);
  assert.equal(old.s.view.options!.stops, 0);
  assert.equal(old.s.sendStops([[1, 2, 3]], null), false);
  old.s.stop();
});

test("the best move comes with the grade, and is shown in words only after it", async () => {
  const { s, helper } = await paired();
  assert.equal(s.view.reveal, null);
  assert.equal(s.view.graded, null, "nothing before the answer");
  assert.ok(s.sendAnswer("g1f3"));
  await until(() => s.view.graded, "the grade");
  assert.deepEqual([s.view.graded!.level, s.view.graded!.best, s.view.graded!.gave], [3, "e2e4", 12]);
  assert.equal(s.view.reveal!.words, "Pawn to e4");
  assert.equal(s.view.reveal!.turn, helper.graded.turn);
  assert.equal(T.bestLine("Pawn to e4", 12), "Best was Pawn to e4. You gave up 12 points.");
  assert.equal(T.bestLine("Pawn to e4", 0), "Best was Pawn to e4. You found it!");
  s.stop();
});

test("an older PC sends no best move: nothing is shown", async () => {
  const w = world();
  w.helper.noReveal = true;
  const s = w.make();
  await s.start(w.link);
  await ready(s);
  assert.ok(s.sendAnswer("e2e4"));
  await until(() => s.view.graded, "the grade");
  assert.equal(s.view.graded!.level, 6);
  assert.equal(s.view.graded!.best, undefined);
  assert.equal(s.view.reveal, null);
  s.stop();
});

test("a malformed best move or points are dropped, the grade stays", async () => {
  const { M } = { M: await import("../../src/app/messages") };
  assert.deepEqual(M.graded({ turn: "1:1", level: 4 }), { turn: "1:1", level: 4 });
  assert.deepEqual(M.graded({ turn: "1:1", level: 4, best: "e2e4" }), { turn: "1:1", level: 4 }, "both or neither");
  assert.deepEqual(M.graded({ turn: "1:1", level: 4, best: "x9", gave: 3 }), { turn: "1:1", level: 4 });
  assert.deepEqual(M.graded({ turn: "1:1", level: 4, best: "e2e4", gave: 12.4 }), { turn: "1:1", level: 4, best: "e2e4", gave: 12 });
  assert.equal(M.graded({ turn: "1:1" }), null);
});

test("the best move is named by its square only when two pieces of a kind could go there", async () => {
  const { bestWords } = await import("../../src/app/chess");
  const fen = "4k3/8/8/8/8/8/8/N3K1N1 w - - 0 1";
  assert.equal(bestWords(fen, ["a1b3", "g1f3", "e1e2"], "g1f3"), "Knight to f3");
  assert.equal(bestWords(fen, ["a1c2", "g1e2"], "a1c2"), "Knight to c2");
  assert.equal(bestWords(fen, ["a1c2", "g1e2", "e1e2"], "g1e2"), "Knight to e2", "a king is not a knight");
  assert.equal(bestWords("4k3/8/8/8/8/8/8/N5NK w - - 0 1", ["a1b3", "g1b3"], "a1b3"), "Knight a1 to b3");
  assert.equal(bestWords("4k3/4P3/8/8/8/8/8/4K3 w - - 0 1", ["e7e8q"], "e7e8q"), "Pawn to e8, becomes a queen");
});

test("a warm-up: ask, get a puzzle, play, see the best move; not while the turn's puzzle is open", async () => {
  const { s, helper } = await paired();
  assert.equal(s.warmUp(), false, "the turn's own puzzle is open: no warm-up");
  assert.equal(helper.warmups.length, 0);
  assert.ok(s.sendAnswer("e2e4"));
  await until(() => s.view.graded, "the turn's grade");
  assert.ok(s.warmUp());
  assert.equal(s.warmUp(), false, "one request at a time");
  await until(() => s.view.warm?.puzzle, "the warm-up puzzle");
  assert.equal(s.view.warm!.puzzle!.moves.length, 20);
  assert.equal(s.warmAnswer("e2e5"), false, "only the moves it sent");
  assert.ok(s.warmAnswer("d2d3"));
  await until(() => s.view.warm?.graded, "the warm-up grade");
  assert.deepEqual([s.view.warm!.graded!.level, s.view.warm!.graded!.best, s.view.warm!.graded!.gave], [3, "e2e4", 12]);
  assert.equal(s.view.reveal!.turn !== undefined, true);
  assert.equal(s.warmAnswer("e2e4"), false, "answered once");
  assert.equal(helper.warmAnswers.length, 1);
  assert.ok(s.warmUp(), "Another");
  await until(() => s.view.warm?.puzzle && !s.view.warm.graded, "another puzzle");
  s.warmClose();
  assert.equal(s.view.warm, null);
  s.stop();
});

test("a refused warm-up says why; an older PC that never answers is told so", async () => {
  const busy = await paired();
  await until(() => busy.s.view.graded === null);
  busy.helper.warmBusy = true;
  // Past the app's own guard: answer first, so only the PC's refusal is left.
  assert.ok(busy.s.sendAnswer("e2e4"));
  await until(() => busy.s.view.graded);
  assert.ok(busy.s.warmUp());
  await until(() => busy.s.view.warm?.ask?.ok === false, "the refusal");
  assert.equal(busy.s.view.warm!.ask!.text, T.WARM_TEXT.not_now);
  busy.s.stop();

  const w = world({ });
  w.helper.noWarmup = true;
  const s = new (await import("../../src/app/session")).Session({ store: memoryStore(), transport: w.transport, app: "test", resendMs: 20, helloRetryMs: 50, warmWaitMs: 100 });
  await s.start(w.link);
  await ready(s);
  assert.ok(s.sendAnswer("e2e4"));
  await until(() => s.view.graded);
  assert.ok(s.warmUp());
  await until(() => s.view.warm?.ask?.ok === false, "no answer from an old PC");
  assert.equal(s.view.warm!.ask!.text, T.WARM_OLD);
  s.stop();
});
