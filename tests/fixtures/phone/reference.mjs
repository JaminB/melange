// Reference implementation of docs/phone-protocol.md sections 2 and 3 on node:crypto. It is deliberately separate from
// the app's WebCrypto code (web/phone/src/proto), so the two check each other. Used by gen-vectors.mjs and by
// web/phone/test/fake-helper.mjs.
import { createCipheriv, createDecipheriv, createECDH, createHash, createHmac, hkdfSync, randomBytes } from "node:crypto";

export const b64 = (buf) => Buffer.from(buf).toString("base64url");
export const unb64 = (s) => Buffer.from(s, "base64url");
export const sha256 = (buf) => createHash("sha256").update(buf).digest();
export const hmac = (key, ...parts) => createHmac("sha256", key).update(Buffer.concat(parts.map((p) => Buffer.from(p)))).digest();
export const random = (n) => randomBytes(n);

/** A P-256 key pair; `priv` (32 bytes) fixes it, otherwise it is random. */
export function keypair(priv) {
  const e = createECDH("prime256v1");
  if (priv) e.setPrivateKey(priv);
  else e.generateKeys();
  const d = e.getPrivateKey();
  return { d: d.length === 32 ? d : Buffer.concat([Buffer.alloc(32 - d.length), d]), pub: e.getPublicKey(), ecdh: e };
}

/** The 32-byte big-endian X coordinate of the shared point. */
export const ecdh = (pair, pub) => pair.ecdh.computeSecret(pub);

export const pairMac = (secret, device, eph, nonce) => hmac(secret, Buffer.from("melange-pair-v1"), device, eph, nonce);
export const confirmMac = (kH2P, device, ephPhone, ephHelper) => hmac(kH2P, Buffer.from("confirm"), device, ephPhone, ephHelper);

/** The paired phone's own join token J' (section 1), from either end's static key and the other's public key. */
export const pairedJoin = (pair, peerPub) =>
  Buffer.from(hkdfSync("sha256", ecdh(pair, peerPub), Buffer.from("melange-join-salt"), Buffer.from("melange-join-v1"), 16));

export function deriveKeys(ee, ss, noncePhone, nonceHelper) {
  const okm = Buffer.from(hkdfSync("sha256", Buffer.concat([ee, ss]), Buffer.concat([noncePhone, nonceHelper]),
    Buffer.from("melange-phone-v1"), 64));
  return { kP2H: okm.subarray(0, 32), kH2P: okm.subarray(32, 64) };
}

export const helloFrame = (obj) => Buffer.concat([Buffer.from([1]), Buffer.from(JSON.stringify(obj), "utf8")]);

export function seal(key, counter, plaintext) {
  const ctr = Buffer.alloc(8);
  ctr.writeBigUInt64BE(BigInt(counter));
  const c = createCipheriv("aes-256-gcm", key, Buffer.concat([Buffer.alloc(4), ctr]));
  c.setAAD(Buffer.from([2]));
  const ct = Buffer.concat([c.update(Buffer.from(plaintext)), c.final()]);
  return Buffer.concat([Buffer.from([2]), ctr, ct, c.getAuthTag()]);
}

/** Returns {counter, plaintext}; throws on a bad frame or tag. The caller enforces the increasing counter. */
export function open(key, frame) {
  if (frame.length < 25 || frame[0] !== 2) throw new Error("not a data frame");
  const ctr = frame.subarray(1, 9);
  const d = createDecipheriv("aes-256-gcm", key, Buffer.concat([Buffer.alloc(4), ctr]));
  d.setAAD(Buffer.from([2]));
  d.setAuthTag(frame.subarray(frame.length - 16));
  const plaintext = Buffer.concat([d.update(frame.subarray(9, frame.length - 16)), d.final()]);
  return { counter: ctr.readBigUInt64BE(), plaintext };
}
