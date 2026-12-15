// The whole app logic against the helper core (node:crypto reference), over an in-memory transport.
import { test } from "node:test";
import assert from "node:assert/strict";
import { RelayTransport } from "../../src/app/relay";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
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
  const helper = createHelper({ ...options, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const net = { up: true };
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => (net.up ? e.up() : e.down(true))); },
    send: (f) => { sent.push(f); if (net.up) queueMicrotask(() => helper.receive(f)); },
    wake: () => {},
    stop: () => {},
  });
  const store = memoryStore();
  const make = () => new Session({ store, transport, app: "test", helloRetryMs: 50 });
  const link = `https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`;
  return { helper, store, make, link, sent, net, transport, events: () => events! };
}

const ready = (s: Session) => until(() => s.view.link === "ready" && s.view.status, "a synced session");

async function paired(options?: Record<string, unknown>) {
  const w = world(options);
  const s = w.make();
  await s.start(w.link);
  await ready(s);
  return { ...w, s };
}

test("pairing and a full sync", async () => {
  const { s, helper, store } = await paired();
  assert.ok(store.value.paired);
  assert.equal(store.value.pending, undefined);
  assert.equal("s" in store.value.paired!, false, "the one-time secret is not kept");
  assert.equal(s.view.paired, true);
  assert.deepEqual(s.view.status, { message: "" });
  assert.equal(helper.received[0].type, "sync");
  assert.equal(helper.received[0].app, "test");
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

test("the PC's words about what to do reach the app", async () => {
  const { s, helper } = await paired();
  helper.say("Melange isn't installed in your game folder. Open Melange and press Install.");
  await until(() => s.view.status?.message, "the PC's words");
  assert.match(s.view.status!.message, /press Install/);
  helper.say("");
  await until(() => s.view.status?.message === "", "nothing to do");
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


