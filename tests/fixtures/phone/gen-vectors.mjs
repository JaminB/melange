// Generates tests/fixtures/phone/vectors.json, which the C++ and JavaScript tests both check against.
//   node tests/fixtures/phone/gen-vectors.mjs           writes vectors.json
//   node tests/fixtures/phone/gen-vectors.mjs --check   fails if vectors.json differs from a fresh generation
// Every input is derived from a fixed label, so the output is the same on every run. Test keys only.
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import assert from "node:assert/strict";
import { createCipheriv } from "node:crypto";
import * as R from "./reference.mjs";

const file = join(dirname(fileURLToPath(import.meta.url)), "vectors.json");
const fixed = (label, n) => R.sha256(Buffer.from(`melange phone test vector: ${label}`)).subarray(0, n);
const hex = (b) => Buffer.from(b).toString("hex");

function key(label) {
  const k = R.keypair(fixed(label, 32));
  return { k, json: { d: hex(k.d), x: hex(k.pub.subarray(1, 33)), y: hex(k.pub.subarray(33)), pub: hex(k.pub), pubB64: R.b64(k.pub) } };
}

const device = key("phone static"), helper = key("helper static");
assert.deepEqual(R.pairedJoin(device.k, helper.k.pub), R.pairedJoin(helper.k, device.k.pub));
const secret = fixed("pairing secret", 16), room = fixed("room", 16), J = fixed("join token J", 16), H = fixed("host token H", 32);

function session(name, { first, counters }) {
  const eP = key(`${name} phone ephemeral`), eH = key(`${name} helper ephemeral`);
  const nP = fixed(`${name} phone nonce`, 16), nH = fixed(`${name} helper nonce`, 16);
  const ee = R.ecdh(eP.k, eH.k.pub), ss = R.ecdh(device.k, helper.k.pub);
  assert.deepEqual(ee, R.ecdh(eH.k, eP.k.pub));
  assert.deepEqual(ss, R.ecdh(helper.k, device.k.pub));
  const { kP2H, kH2P } = R.deriveKeys(ee, ss, nP, nH);
  const confirm = R.confirmMac(kH2P, device.k.pub, eP.k.pub, eH.k.pub);
  const phoneHello = { v: 1, device: R.b64(device.k.pub), eph: R.b64(eP.k.pub), nonce: R.b64(nP) };
  const pair = first ? R.pairMac(secret, device.k.pub, eP.k.pub, nP) : null;
  if (pair) phoneHello.pair = R.b64(pair);
  const helperHello = { v: 1, eph: R.b64(eH.k.pub), nonce: R.b64(nH), confirm: R.b64(confirm) };
  const frames = counters.map(([dir, counter, plaintext]) => {
    const k = dir === "p2h" ? kP2H : kH2P;
    const frame = R.seal(k, counter, plaintext);
    assert.equal(R.open(k, frame).plaintext.toString(), plaintext);
    const ctr = Buffer.alloc(8);
    ctr.writeBigUInt64BE(BigInt(counter));
    return { dir, counter: String(counter), plaintext, iv: hex(Buffer.concat([Buffer.alloc(4), ctr])), aad: "02", frame: hex(frame) };
  });
  return {
    name,
    phoneEphemeral: eP.json, helperEphemeral: eH.json,
    noncePhone: hex(nP), nonceHelper: hex(nH),
    pairMac: pair ? hex(pair) : null,
    ee: hex(ee), ss: hex(ss),
    hkdf: { ikm: hex(Buffer.concat([ee, ss])), salt: hex(Buffer.concat([nP, nH])), info: "melange-phone-v1", length: 64 },
    kP2H: hex(kP2H), kH2P: hex(kH2P),
    confirm: hex(confirm),
    phoneHello: { json: phoneHello, frame: hex(R.helloFrame(phoneHello)) },
    helperHello: { json: helperHello, frame: hex(R.helloFrame(helperHello)) },
    frames,
  };
}

const sync = `{"type":"sync","app":"0.1.0"}`;
const order = `{"type":"order","id":"a1b2c3","turn":"3:7","dest":[12.5,4,-30],"weapon":"Bazooka","target":5}`;
const status = `{"type":"status","game":"match","controller":true}`;
const ack = `{"type":"ack","re":"a1b2c3","ok":true,"code":"ok","message":"Order received."}`;
const utf8 = `{"type":"ack","re":"z","ok":false,"code":"too_late","message":"Trop tard – désolé"}`;

const vectors = {
  note: "Test keys only. Hex unless the name says B64 (base64url, unpadded). Hello frames are 0x01 + JSON: receivers parse the JSON, so key order and spacing are not part of the contract; data frames are byte exact.",
  static: { phone: device.json, helper: helper.json },
  pairing: {
    secret: hex(secret), secretB64: R.b64(secret),
    room: hex(room), roomB64: R.b64(room),
    J: hex(J), JB64: R.b64(J), joinHashB64: R.b64(R.sha256(J)),
    H: hex(H), HB64: R.b64(H), hostHashB64: R.b64(R.sha256(H)),
    pairedJoinB64: R.b64(R.pairedJoin(device.k, helper.k.pub)),
    link: `https://app.example/#p=1&r=${R.b64(room)}&h=${helper.json.pubB64}&s=${R.b64(secret)}&j=${R.b64(J)}`,
  },
  sessions: [
    session("first-pairing", { first: true, counters: [["p2h", 1, sync], ["h2p", 1, status], ["p2h", 2, order], ["h2p", 2, ack]] }),
    session("reconnect", { first: false, counters: [["p2h", 1, sync], ["h2p", 1, utf8], ["h2p", "4294967301", status]] }),
  ],
};

// Frames a receiver must refuse, all in the first session's phone-to-helper direction.
const s0 = vectors.sessions[0];
const good = Buffer.from(s0.frames[0].frame, "hex");
const flipped = Buffer.from(good);
flipped[flipped.length - 1] ^= 1;
const counterChanged = Buffer.from(good);
counterChanged[8] = 9;
vectors.reject = [
  { session: "first-pairing", dir: "p2h", lastAccepted: "0", why: "tag changed", frame: hex(flipped) },
  { session: "first-pairing", dir: "p2h", lastAccepted: "0", why: "counter changed, so the tag no longer matches", frame: hex(counterChanged) },
  { session: "first-pairing", dir: "p2h", lastAccepted: "1", why: "replay: counter not above the last accepted", frame: hex(good) },
  { session: "first-pairing", dir: "h2p", lastAccepted: "0", why: "frame of the other direction", frame: hex(good) },
];

// Table talk between two PCs (protocol section 11): AES-256-GCM under the link's pair key, AAD naming sender then receiver.
{
  const pairKey = fixed("chat pair key", 32), iv = fixed("chat iv", 12);
  const from = R.b64(fixed("chat sender box", 16)), to = R.b64(fixed("chat receiver box", 16));
  const plaintext = `{"sid":"${R.b64(fixed("chat sid", 16))}","n":3,"lobby":"109775241234567890","k":"text","x":"Gr\u00fc\u00dfe! <b>hi</b>"}`;
  const c = createCipheriv("aes-256-gcm", pairKey, iv);
  c.setAAD(Buffer.from(`melange-chat-v1|${from}|${to}`));
  const sealed = Buffer.concat([c.update(plaintext), c.final(), c.getAuthTag()]);
  const data = R.b64(Buffer.concat([iv, sealed]));
  vectors.chat = {
    pairKey: hex(pairKey), from, to, aad: `melange-chat-v1|${from}|${to}`, plaintext, data,
    card: `{"m":"melange-chat","v":1,"box":"${from}","d":"${data}"}`,
    // Opened the other way round (receiver's box first) it must fail: a packet cannot be turned round.
    reject: [{ why: "turned round", from: to, to: from, data }],
  };
}

const out = JSON.stringify(vectors, null, 2) + "\n";
if (process.argv.includes("--check")) {
  assert.equal(readFileSync(file, "utf8").replace(/\r\n/g, "\n"), out, "vectors.json is stale or was edited");
  console.log("vectors.json: ok");
} else {
  writeFileSync(file, out);
  console.log(`wrote ${file}`);
}
