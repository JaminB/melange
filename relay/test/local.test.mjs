// The real Worker and Durable Object in wrangler's local runtime (no Cloudflare account, nothing deployed):
//   npm ci --ignore-scripts && npm run test:local
import { test, before, after } from "node:test";
import assert from "node:assert/strict";
import { createHash, randomBytes } from "node:crypto";
import { startRelay } from "./start.mjs";
import { startPushService, vapidValid } from "./push-service.mjs";
import { newKeys } from "../scripts/vapid.mjs";

let relay;
before(async () => { relay = await startRelay(); });
after(() => relay?.stop());

const tok = (n) => randomBytes(n).toString("base64url");

function client(url) {
  const ws = new WebSocket(url);
  ws.binaryType = "arraybuffer";
  const queue = [], waiting = [];
  const push = (v) => (waiting.length ? waiting.shift()(v) : queue.push(v));
  ws.onmessage = (e) => push(typeof e.data === "string" ? e.data : new Uint8Array(e.data));
  ws.onclose = () => push("closed");
  return {
    ws,
    opened: new Promise((ok, no) => { ws.onopen = ok; ws.onerror = no; }),
    next: () => (queue.length ? Promise.resolve(queue.shift()) : new Promise((r) => waiting.push(r))),
  };
}

test("join, forward, ping, replace and join timeout against the real runtime", { timeout: 60000 }, async () => {
  const room = tok(16), H = tok(32), J = tok(16);
  const url = `${relay.url}/r/${room}`;
  const idle = client(url);
  await idle.opened;
  const t0 = Date.now();

  const host = client(url);
  await host.opened;
  host.ws.send(JSON.stringify({ t: "join", v: 1, role: "host", token: H, joinHash: createHash("sha256").update(Buffer.from(J, "base64url")).digest("base64url") }));
  assert.equal(await host.next(), '{"t":"joined","peer":false}');
  const phone = client(url);
  await phone.opened;
  phone.ws.send(JSON.stringify({ t: "join", v: 1, role: "phone", token: J }));
  assert.equal(await phone.next(), '{"t":"joined","peer":true}');
  assert.equal(await host.next(), '{"t":"peer","online":true}');

  const big = new Uint8Array(65536).fill(7);
  phone.ws.send(big);
  assert.deepEqual(await host.next(), big);
  host.ws.send("ping");
  assert.equal(await host.next(), "pong");

  const phone2 = client(url);
  await phone2.opened;
  phone2.ws.send(JSON.stringify({ t: "join", v: 1, role: "phone", token: J }));
  assert.equal(await phone.next(), '{"t":"error","code":"replaced"}');
  assert.equal(await phone.next(), "closed");
  assert.equal(await phone2.next(), '{"t":"joined","peer":true}');
  assert.equal(await host.next(), '{"t":"peer","online":true}');

  phone2.ws.close();
  assert.equal(await host.next(), '{"t":"peer","online":false}');

  assert.equal(await idle.next(), '{"t":"error","code":"bad_token"}');
  assert.ok(Date.now() - t0 >= 9000, "closed by the join timeout, not earlier");
  host.ws.close();

  const res = await fetch(`${relay.url.replace("ws", "http")}/nope`);
  assert.equal(res.status, 404);
});

test("push: a real VAPID-signed, empty push leaves the real runtime", { timeout: 60000 }, async () => {
  const keys = await newKeys(), service = await startPushService();
  const r = await startRelay({ vars: { VAPID_PUBLIC_KEY: keys.publicKey, VAPID_PRIVATE_KEY: keys.privateKey, PUSH_TEST_ORIGIN: service.origin } });
  try {
    const url = `${r.url}/r/${tok(16)}`, H = tok(32), J = tok(16);
    const host = client(url);
    await host.opened;
    host.ws.send(JSON.stringify({ t: "join", v: 1, role: "host", token: H, joinHash: createHash("sha256").update(Buffer.from(J, "base64url")).digest("base64url") }));
    await host.next();
    const phone = client(url);
    await phone.opened;
    phone.ws.send(JSON.stringify({ t: "join", v: 1, role: "phone", token: J }));
    assert.equal(JSON.parse(await phone.next()).push, keys.publicKey);
    phone.ws.send(JSON.stringify({ t: "push", sub: { endpoint: `${service.origin}/send/1` } }));
    phone.ws.close();
    await host.next();   // peer joined
    await host.next();   // and gone
    host.ws.send(JSON.stringify({ t: "notify" }));
    for (let i = 0; i < 100 && !service.got.length; i++) await new Promise((ok) => setTimeout(ok, 100));
    const [p] = service.got;
    assert.equal(p.path, "/send/1");
    assert.equal(p.size, 0, "no content");
    assert.equal(p.headers.urgency, "high");
    assert.equal(p.headers.ttl, "90");
    assert.ok(vapidValid(p.headers.authorization, keys.publicKey, service.origin), p.headers.authorization);
    host.ws.close();
  } finally {
    r.stop();
    service.close();
  }
});
