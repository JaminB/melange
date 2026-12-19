// The switch between the relay and the direct channel (protocol section 8), with a fake data channel in place of WebRTC.
import { test, type TestContext } from "node:test";
import assert from "node:assert/strict";
import type { Peer, PeerEvents } from "../../src/app/direct";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
/** Silence for three of these gives the channel up: room for a stall of the event loop on a busy machine. */
const PING = 250;
async function until(what: () => unknown, label = "condition") {
  // By the clock: on a busy machine a count of short sleeps says little about the time given.
  for (const end = Date.now() + 10_000; Date.now() < end; ) {
    if (what()) return;
    await sleep(5);
  }
  assert.fail(`timed out waiting for ${label}`);
}

/** `mute`: what the phone sends is lost. `deaf`: what the PC sends is lost. */
interface FakePeer extends Peer { mute: boolean; deaf: boolean; closed: boolean; events: PeerEvents }

async function paired(t: TestContext, { direct = true } = {}) {
  let events!: TransportEvents;
  const helper = createHelper({ direct, actMs: 5, send: (f: Buffer) => queueMicrotask(() => events.frame(new Uint8Array(f) as Bytes)) });
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => e.up()); },
    send: (f) => queueMicrotask(() => helper.receive(f)),
    wake: () => {},
    stop: () => {},
  });
  const peers: FakePeer[] = [];
  const peer = (): Peer => {
    let toPc: (f: Bytes) => void;
    const p: FakePeer = {
      mute: false, deaf: false, closed: false, events: null!,
      start(e) {
        p.events = e;
        toPc = helper.directPath((f: Buffer) => queueMicrotask(() => { if (!p.closed && !p.deaf) e.frame(new Uint8Array(f) as Bytes); }));
        queueMicrotask(() => e.signal({ type: "rtc.offer", sdp: "offer" }));
      },
      answer: () => queueMicrotask(() => p.events.open()),
      candidate: () => {},
      send: (f) => queueMicrotask(() => { if (!p.closed && !p.mute) toPc(f); }),
      close: () => { p.closed = true; },
    };
    peers.push(p);
    return p;
  };
  const s = new Session({
    // resendMs well past the 3 to 4 pings a deaf channel takes to be given up: a resend then goes by the relay.
    store: memoryStore(), transport, peer, app: "test", resendMs: 2000, helloRetryMs: 500, pingMs: PING, directRetryMs: 150,
  });
  // Also when an assertion fails: a session left running keeps the test runner alive for good.
  t.after(() => s.stop());
  await s.start(`https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`);
  await until(() => s.view.puzzle, "a synced session");
  const onDirect = () => until(() => s.view.path === "direct" && s.view.puzzle, "the direct path");
  const sent = (type: string, on: string) => helper.received.filter((m: { type: string; on: string }) => m.type === type && m.on === on).length;
  return { s, helper, peers, onDirect, sent, events: () => events };
}

test("direct: without the PC's say-so there is no attempt", async (t) => {
  const { s, peers } = await paired(t, { direct: false });
  await sleep(150);
  assert.equal(peers.length, 0);
  assert.equal(s.view.path, "relay");
});

test("direct: the messages move to the channel, and the view is kept", async (t) => {
  const { s, helper, onDirect, sent } = await paired(t);
  await onDirect();
  assert.equal(s.view.link, "ready");
  await until(() => sent("sync", "direct") >= 1, "the sync on the channel");   // sent just after the path changes
  assert.ok(s.sendOrder(null, "bazooka", 4));
  await until(() => s.view.order?.ok, "the ack");
  assert.equal(sent("order", "direct"), 1);
  assert.equal(sent("order", "relay"), 0);
  assert.equal(helper.orders.length, 1);
  await sleep(5 * PING);
  assert.equal(s.view.path, "direct", "pings keep it up");
});

test("direct: a command lost as the channel dies is delivered once by the relay, and direct is tried again", async (t) => {
  const { s, helper, peers, onDirect, sent } = await paired(t);
  await onDirect();
  peers[0].mute = true;
  s.sendOrder(null, "bazooka", 4);
  await until(() => s.view.order?.ok, "the ack over the relay");
  assert.equal(s.view.path, "relay");
  assert.equal(s.view.link, "ready");
  assert.equal(helper.orders.length, 1);
  // Once or more: the resend timer may fire before the ack is back; the PC acts on the id once.
  assert.ok(sent("order", "relay") >= 1);
  assert.ok(sent("rtc.leave", "relay") === 1 && sent("sync", "relay") >= 2);
  await onDirect();
  assert.equal(peers.length, 2);
});

test("direct: an answer whose ack is lost is re-sent by the relay with one effect", async (t) => {
  const { s, helper, peers, onDirect, sent } = await paired(t);
  await onDirect();
  peers[0].deaf = true;
  assert.ok(s.sendAnswer("e2e4"));
  await until(() => s.view.answer?.ok, "the ack over the relay");
  assert.equal(helper.answers.length, 1);
  assert.equal(sent("answer", "direct"), 1);
  assert.ok(sent("answer", "relay") >= 1);
  await until(() => s.view.graded?.level === 6, "the grade, from the resync");
});

test("direct: the channel failing or the PC giving up goes back at once", async (t) => {
  const { s, helper, peers, onDirect } = await paired(t);
  await onDirect();
  peers[0].events.failed();
  assert.equal(s.view.path, "relay");
  assert.equal(s.view.link, "ready");
  await onDirect();
  helper.pushRelay({ type: "rtc.down", n: 1 });
  await sleep(20);
  assert.equal(s.view.path, "direct", "an old attempt's notice is ignored");
  helper.pushRelay({ type: "rtc.down", n: 2 });
  await until(() => s.view.path === "relay", "the fallback");
  assert.ok(peers[1].closed);
});

test("direct: a relay that drops and returns leaves a live channel alone", async (t) => {
  const { s, helper, onDirect, events } = await paired(t);
  await onDirect();
  events().down(false);
  assert.equal(s.view.link, "ready");
  events().up();
  await until(() => helper.hellos.at(-1).direct === 1, "the hello that keeps the channel");
  await sleep(100);
  assert.equal(s.view.path, "direct");
  assert.ok(s.view.puzzle, "nothing was cleared");
});

test("direct: a picture that turns up after the channel is asked for when the screen already watches", async (t) => {
  const { s, helper, peers, onDirect, sent } = await paired(t);
  s.watch(true);
  await onDirect();
  assert.equal(sent("video", "direct"), 0, "no picture yet: nothing to ask for");
  peers.at(-1)!.events.video?.({} as MediaStream);
  await until(() => sent("video", "direct") === 1, "the ask for the picture");
  assert.ok(s.view.video);
  assert.equal(helper.received.filter((m: { type: string }) => m.type === "video").length, 1);
});
