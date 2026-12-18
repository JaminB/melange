import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash, randomBytes } from "node:crypto";
import * as room from "../src/room.mjs";
import { allowedEndpoint } from "../src/push.mjs";

const sha = (b) => createHash("sha256").update(b).digest("base64url");
const tok = (n) => randomBytes(n).toString("base64url");

function makeRoom({ pushKey } = {}) {
  const conns = [], pushes = [];
  let claim = null, t = 1000, alarmAt = null, sub = null, pushedAt, pushResult = "ok";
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
    pushKey,
    sub: async () => sub,
    saveSub: async (s) => { sub = s; },
    pushedAt: async () => pushedAt,
    savePushedAt: async (at) => { pushedAt = at; },
    push: async (endpoint) => { pushes.push(endpoint); return pushResult; },
  };
  const open = () => {
    const c = { sent: [], closed: null };
    conns.push(c);
    room.accept(io, c);
    return c;
  };
  return {
    io, open, pushes,
    get sub() { return sub; },
    answerPush: (r) => { pushResult = r; },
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

// A party's door (docs/phone-protocol.md section 15) is a room whose link many phones use, one after the other.
test("a door: phones take turns in one room, and the PC always has the newest", async () => {
  const r = makeRoom(), host = r.open();
  await r.say(host, hostJoin());
  const answer = (n) => new Uint8Array([1, n]);
  let before = null;
  for (let n = 1; n <= 5; n++) {
    const phone = r.open();
    await r.say(phone, phoneJoin());
    assert.deepEqual(msgs(phone), [{ t: "joined", peer: true }], `phone ${n} is let in with the same link`);
    if (before) {
      assert.deepEqual(last(before), { t: "error", code: "replaced" });
      assert.equal(before.closed.reason, "replaced");
      // It was on its way when they changed places: the newcomer gets what was meant for the one before, and must ignore it.
      const had = before.sent.length;
      await r.say(host, answer(n - 1));
      assert.deepEqual(phone.sent.at(-1), answer(n - 1));
      assert.equal(before.sent.length, had, "nothing more reaches the one who was replaced");
    }
    assert.deepEqual(last(host), { t: "peer", online: true });
    await r.say(phone, new Uint8Array([1, 100 + n]));
    assert.deepEqual(host.sent.at(-1), new Uint8Array([1, 100 + n]));
    room.closed(r.io, before ?? { att: null });   // the old socket's close comes late, and says nothing
    assert.equal(msgs(host).some((m) => m.online === false), false);
    before = phone;
  }
  assert.equal(host.closed, null);
  room.closed(r.io, before);
  assert.deepEqual(last(host), { t: "peer", online: false });
});

test("a door: with the PC away a phone is told so, and hears when it is back", async () => {
  const r = makeRoom(), host = r.open();
  await r.say(host, hostJoin());
  room.closed(r.io, host);
  const phone = r.open();
  await r.say(phone, phoneJoin());
  assert.deepEqual(msgs(phone), [{ t: "joined", peer: false }]);
  await r.say(r.open(), hostJoin());
  assert.deepEqual(last(phone), { t: "peer", online: true });
});

test("a door: closed, its link lets nobody in, and whoever was at it is told", async () => {
  const { r, phone } = await paired();
  await r.say(r.open(), hostJoin({ joinHash: sha(randomBytes(16)) }));
  assert.deepEqual(last(phone), { t: "error", code: "bad_token" });
  for (let n = 0; n < 3; n++) {
    const late = r.open();
    await r.say(late, phoneJoin());
    assert.deepEqual(msgs(late), [{ t: "error", code: "bad_token" }]);
  }
});

const EP = "https://fcm.googleapis.com/fcm/send/abc";

async function pushing() {
  const r = makeRoom({ pushKey: "KEY" });
  const host = r.open(), phone = r.open();
  await r.say(host, hostJoin());
  await r.say(phone, phoneJoin());
  await r.say(phone, { t: "push", sub: { endpoint: EP } });
  await r.say(phone, { t: "visible", on: false });
  return { r, host, phone };
}

test("push: the key goes to the phone only, and a hidden or absent phone is notified, not too often", async () => {
  const { r, host, phone } = await pushing();
  assert.equal(msgs(phone)[0].push, "KEY");
  assert.equal(msgs(host)[0].push, undefined);
  await r.say(host, { t: "notify" });
  assert.deepEqual(r.pushes, [EP]);
  await r.say(host, { t: "notify" });
  assert.equal(r.pushes.length, 1, "within the gap");
  r.advance(room.LIMITS.pushGapMs);
  room.closed(r.io, phone);
  await r.say(host, { t: "notify" });
  assert.equal(r.pushes.length, 2);
});

test("push: not while the app is on the screen, not from a phone, not after 'no'", async () => {
  const { r, host, phone } = await pushing();
  await r.say(phone, { t: "visible", on: true });
  await r.say(host, { t: "notify" });
  await r.say(phone, { t: "visible", on: false });
  await r.say(phone, { t: "notify" });
  await r.say(phone, { t: "push", sub: null });
  await r.say(host, { t: "notify" });
  assert.deepEqual(r.pushes, []);
});

test("push: a phone that said it was visible and then went silent is notified", async () => {
  const { r, host, phone } = await pushing();
  await r.say(phone, { t: "visible", on: true });
  r.advance(room.LIMITS.heardMs - 1000);
  await r.say(host, { t: "notify" });
  assert.deepEqual(r.pushes, [], "still heard from lately");
  r.advance(2000);
  await r.say(host, { t: "notify" });
  assert.deepEqual(r.pushes, [EP], "its network went with the app open: the visible flag is stale");
  r.advance(room.LIMITS.pushGapMs);
  await r.say(phone, "ping");
  await r.say(host, { t: "notify" });
  assert.equal(r.pushes.length, 1, "heard again: believed again");
  r.advance(room.LIMITS.heardMs + 1000);
  r.io.pinged = () => r.io.now() - 1000;   // pings the runtime answered by itself count too
  await r.say(host, { t: "notify" });
  assert.equal(r.pushes.length, 1);
});

test("push: a gone subscription and a revoked pairing are forgotten", async () => {
  const { r, host } = await pushing();
  r.answerPush("gone");
  await r.say(host, { t: "notify" });
  assert.equal(r.sub, null);

  const again = await pushing();
  const host2 = again.r.open();
  await again.r.say(host2, hostJoin({ joinHash: sha(randomBytes(16)) }));
  assert.equal(again.r.sub, null);
});

test("push: only the browsers' push services are posted to", () => {
  for (const ok of [EP, "https://web.push.apple.com/Q", "https://updates.push.services.mozilla.com/wpush/v2/x", "https://db5p.notify.windows.com/w/?token=1"])
    assert.ok(allowedEndpoint(ok), ok);
  for (const no of ["http://fcm.googleapis.com/x", "https://fcm.googleapis.com.evil.example/x", "https://evil.example/", "https://push.apple.com.evil.example/",
    "https://a@fcm.googleapis.com/x", "https://fcm.googleapis.com:8443/x", "http://127.0.0.1:9/x", "file:///etc/passwd", 7, "x".repeat(2000)])
    assert.ok(!allowedEndpoint(no), String(no));
  assert.ok(allowedEndpoint("http://127.0.0.1:9/x", "http://127.0.0.1:9"));
});

test("push: without keys nothing is said or kept", async () => {
  const r = makeRoom();
  const host = r.open(), phone = r.open();
  await r.say(host, hostJoin());
  await r.say(phone, phoneJoin());
  assert.equal(msgs(phone)[0].push, undefined);
  await r.say(phone, { t: "push", sub: { endpoint: EP } });
  await r.say(host, { t: "notify" });
  assert.equal(r.sub, null);
  assert.deepEqual(r.pushes, []);
});
