import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash, randomBytes } from "node:crypto";
import * as room from "../src/room.mjs";

const sha = (b) => createHash("sha256").update(b).digest("base64url");
const tok = (n) => randomBytes(n).toString("base64url");

function makeRoom() {
  const conns = [];
  let claim = null, t = 1000, alarmAt = null;
  const io = {
    sockets: () => conns,
    info: (c) => c.att && structuredClone(c.att),
    setInfo: (c, i) => { c.att = structuredClone(i); },
    send: (c, d) => c.sent.push(d),
    close: (c, code, reason) => { c.closed = { code, reason }; },
    claim: async () => claim,
    saveClaim: async (c) => { claim = c; },
    sha256: async (b) => sha(b),
    now: () => t,
    setAlarm: (at) => { alarmAt = at; },
  };
  const open = () => {
    const c = { sent: [], closed: null };
    conns.push(c);
    room.accept(io, c);
    return c;
  };
  return {
    io, open,
    advance: (ms) => { t += ms; },
    get alarmAt() { return alarmAt; },
    get claim() { return claim; },
    say: (c, m) => room.message(io, c, typeof m === "string" || m instanceof Uint8Array ? m : JSON.stringify(m)),
  };
}

const msgs = (c) => c.sent.filter((s) => typeof s === "string" && s.startsWith("{")).map((s) => JSON.parse(s));
const last = (c) => msgs(c).at(-1);
const H = tok(32), J = tok(16);
const joinHash = sha(Buffer.from(J, "base64url"));
const hostJoin = (over = {}) => ({ t: "join", v: 1, role: "host", token: H, joinHash, ...over });
const phoneJoin = (over = {}) => ({ t: "join", v: 1, role: "phone", token: J, ...over });

async function paired() {
  const r = makeRoom();
  const host = r.open(), phone = r.open();
  await r.say(host, hostJoin());
  await r.say(phone, phoneJoin());
  return { r, host, phone };
}

test("host claims, phone joins, both learn of each other", async () => {
  const { r, host, phone } = await paired();
  assert.deepEqual(msgs(host), [{ t: "joined", peer: false }, { t: "peer", online: true }]);
  assert.deepEqual(msgs(phone), [{ t: "joined", peer: true }]);
  assert.equal(r.claim.hostHash, sha(Buffer.from(H, "base64url")));
  assert.equal(JSON.stringify(r.claim).includes(H), false, "the token itself is not stored");
});

test("phone before any host is told there is no room", async () => {
  const r = makeRoom(), phone = r.open();
  await r.say(phone, phoneJoin());
  assert.deepEqual(last(phone), { t: "error", code: "no_room" });
  assert.ok(phone.closed);
});

test("wrong tokens, bad shapes and versions are refused", async () => {
  const { r, host } = await paired();
  for (const [m, code] of [
    [hostJoin({ token: tok(32) }), "bad_token"], [phoneJoin({ token: tok(16) }), "bad_token"],
    [phoneJoin({ token: H }), "bad_token"], [hostJoin({ joinHash: "x" }), "bad_token"],
    [phoneJoin({ v: 2 }), "version"], [{ t: "nope" }, "bad_token"], ["{oops", "bad_token"],
  ]) {
    const c = r.open();
    await r.say(c, m);
    assert.deepEqual(last(c), { t: "error", code }, JSON.stringify(m));
    assert.ok(c.closed);
  }
  assert.equal(host.closed, null);
});

test("binary frames are forwarded both ways unchanged", async () => {
  const { r, host, phone } = await paired();
  const a = new Uint8Array([1, 2, 3]), b = new Uint8Array(65536);
  await r.say(phone, a);
  await r.say(host, b);
  assert.equal(host.sent.at(-1), a);
  assert.equal(phone.sent.at(-1), b);
});

test("too big closes the sender and tells the other side", async () => {
  const { r, host, phone } = await paired();
  await r.say(phone, new Uint8Array(65537));
  assert.deepEqual(last(phone), { t: "error", code: "too_big" });
  assert.deepEqual(last(host), { t: "peer", online: false });
});

test("binary before joining is refused", async () => {
  const r = makeRoom(), c = r.open();
  await r.say(c, new Uint8Array([1]));
  assert.equal(last(c).code, "bad_token");
});

test("a newer phone replaces the older one without reporting the phone as gone", async () => {
  const { r, host, phone } = await paired();
  const phone2 = r.open();
  await r.say(phone2, phoneJoin());
  assert.deepEqual(last(phone), { t: "error", code: "replaced" });
  assert.deepEqual(last(host), { t: "peer", online: true });
  room.closed(r.io, phone);
  assert.deepEqual(last(host), { t: "peer", online: true });
  await r.say(host, new Uint8Array([9]));
  assert.ok(phone2.sent.at(-1) instanceof Uint8Array);
  assert.ok(!(phone.sent.at(-1) instanceof Uint8Array));
});

test("a newer host replaces a stale one", async () => {
  const { r, host, phone } = await paired();
  const host2 = r.open();
  await r.say(host2, hostJoin());
  assert.equal(last(host).code, "replaced");
  assert.deepEqual(last(host2), { t: "joined", peer: true });
  assert.deepEqual(last(phone), { t: "peer", online: true });
});

test("leaving is reported; rejoining reports online again", async () => {
  const { r, host, phone } = await paired();
  room.closed(r.io, phone);
  assert.deepEqual(last(host), { t: "peer", online: false });
  await r.say(r.open(), phoneJoin());
  assert.deepEqual(last(host), { t: "peer", online: true });
});

test("a new joinHash revokes the old phone", async () => {
  const { r, host, phone } = await paired();
  const J2 = tok(16);
  const host2 = r.open();
  await r.say(host2, hostJoin({ joinHash: sha(Buffer.from(J2, "base64url")) }));
  assert.equal(last(phone).code, "bad_token");
  assert.equal(last(host).code, "replaced");
  const again = r.open();
  await r.say(again, phoneJoin());
  assert.equal(last(again).code, "bad_token");
  const fresh = r.open();
  await r.say(fresh, phoneJoin({ token: J2 }));
  assert.deepEqual(last(fresh), { t: "joined", peer: true });
});

test("no join within 10 s closes the socket", async () => {
  const r = makeRoom(), c = r.open();
  assert.equal(r.alarmAt, 11000);
  r.advance(9999);
  assert.equal(room.alarm(r.io), 11000);
  assert.equal(c.closed, null);
  r.advance(1);
  assert.equal(room.alarm(r.io), null);
  assert.ok(c.closed);
});

test("too many unjoined sockets are refused", () => {
  const r = makeRoom();
  const open = Array.from({ length: room.LIMITS.maxUnjoined }, () => r.open());
  const extra = r.open();
  assert.equal(last(extra).code, "rate");
  assert.ok(open.every((c) => !c.closed));
});

test("flooding is cut off; a normal pace is not", async () => {
  const { r, host, phone } = await paired();
  for (let i = 0; i < 1000; i++) { r.advance(100); await r.say(host, new Uint8Array([2])); }
  assert.equal(host.closed, null);
  for (let i = 0; i < 200 && !phone.closed; i++) await r.say(phone, new Uint8Array([2]));
  assert.equal(last(phone).code, "rate");
});

test("ping is answered", async () => {
  const { r, phone } = await paired();
  await r.say(phone, "ping");
  assert.equal(phone.sent.at(-1), "pong");
});
