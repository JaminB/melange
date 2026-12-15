// The mailbox rules (docs/phone-protocol.md section 11), driven without Cloudflare.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { test } from "node:test";
import { idle, mail, MAIL } from "../src/mail.mjs";

const hash = async (s) => createHash("sha256").update(s).digest("base64url");
const OWNER = "o".repeat(43), ANNA = "a".repeat(22), BEN = "b".repeat(22);
const DATA = "d".repeat(64);
const PUSH = "https://fcm.googleapis.com/fcm/send/x";

async function box() {
  let stored = null, n = 0;
  const b = {
    now: 1_000_000,
    pushed: [],
    pushAnswer: "ok",
    io: {
      load: async () => structuredClone(stored),
      save: async (v) => { stored = structuredClone(v); },
      now: () => b.now,
      sha256: hash,
      random: () => `item-${++n}`,
      push: async (endpoint) => { b.pushed.push(endpoint); return b.pushAnswer; },
      setAlarm: () => {},
    },
    stored: () => stored,
    call: (method, bearer, body) => mail(b.io, { method, bearer, body }),
    post: (who, more = {}) => b.call("POST", who, { data: DATA, ttl: 300, ring: true, ...more }),
    grants: async (mute = false) => b.call("PUT", OWNER, { grants: [{ h: await hash(ANNA), mute }, { h: await hash(BEN) }] }),
  };
  await b.grants();
  await b.call("PUT", OWNER, { push: { endpoint: PUSH } });
  return b;
}

test("only a granted token can post, and only the owner can read", async () => {
  const b = await box();
  assert.equal((await b.post("x".repeat(22))).status, 403);
  assert.equal((await b.post(OWNER)).status, 403);
  assert.equal((await b.post(ANNA)).status, 200);
  assert.equal((await b.call("GET", ANNA)).status, 403);
  assert.equal((await b.call("DELETE", ANNA)).status, 403);
  assert.equal((await b.call("PUT", ANNA, { grants: [] })).status, 403);
  const got = await b.call("GET", OWNER);
  assert.equal(got.body.items.length, 1);
  assert.equal(got.body.items[0].from, await hash(ANNA));
  assert.deepEqual(b.pushed, [PUSH]);
});

test("no box and no grant look alike to a sender", async () => {
  const empty = await box();
  await empty.call("DELETE", OWNER);
  assert.deepEqual(await empty.post(ANNA), await (await box()).post("z".repeat(22)));
});

test("items expire, and a revoked sender's go with the grant", async () => {
  const b = await box();
  await b.post(ANNA, { ttl: 60 });
  await b.post(BEN);
  b.now += 61_000;
  assert.equal((await b.call("GET", OWNER)).body.items.length, 1);
  await b.call("PUT", OWNER, { grants: [{ h: await hash(ANNA) }] });
  assert.equal((await b.call("GET", OWNER)).body.items.length, 0);
  assert.equal((await b.post(BEN)).status, 403);
});

test("a sender is rate limited and cannot fill the box or keep ringing", async () => {
  const b = await box();
  for (let i = 0; i < MAIL.perMinute; i++) assert.equal((await b.post(ANNA)).status, 200);
  assert.equal((await b.post(ANNA)).status, 429);
  assert.equal((await b.post(BEN)).status, 200);
  assert.equal(b.pushed.length, 2, "one push each, however many posts");
  assert.equal((await b.call("GET", OWNER)).body.items.length, MAIL.perSender + 1);
  let ok = MAIL.perMinute;
  for (let i = 0; i < 80; i++) {
    b.now += 15_000;
    if ((await b.post(ANNA)).status === 200) ok++;
  }
  assert.ok(ok <= MAIL.perHour, `${ok} in twenty minutes`);
});

test("a muted sender is kept and never rings", async () => {
  const b = await box();
  await b.grants(true);
  assert.equal((await b.post(ANNA)).status, 200);
  assert.equal(b.pushed.length, 0);
});

test("bad posts and addresses are refused, a gone subscription dropped, an idle box forgotten", async () => {
  const b = await box();
  assert.equal((await b.post(ANNA, { data: "x" })).status, 400);
  assert.equal((await b.post(ANNA, { ttl: 100_000 })).status, 400);
  assert.equal((await b.call("PUT", OWNER, { push: { endpoint: "https://evil.example/" } })).status, 400);
  b.pushAnswer = "gone";
  await b.post(ANNA);
  assert.equal(b.stored().push, null);
  b.now += MAIL.idleMs + 1;
  await idle(b.io);
  assert.equal(b.stored(), null);
});
