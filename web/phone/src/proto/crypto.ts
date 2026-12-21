// docs/phone-protocol.md section 3 on WebCrypto. Checked against tests/fixtures/phone/vectors.json.
import { type Bytes, concat, utf8 } from "./bytes";

const subtle = () => globalThis.crypto.subtle;
const P256 = { name: "ECDH", namedCurve: "P-256" } as const;

export interface KeyPair {
  privateKey: CryptoKey;
  /** 65-byte uncompressed point. */
  publicRaw: Bytes;
}

export async function generateKeyPair(): Promise<KeyPair> {
  const k = await subtle().generateKey(P256, false, ["deriveBits"]);
  return { privateKey: k.privateKey, publicRaw: new Uint8Array(await subtle().exportKey("raw", k.publicKey)) };
}

/** The 32-byte big-endian X coordinate. */
export async function ecdh(privateKey: CryptoKey, publicRaw: Bytes): Promise<Bytes> {
  const pub = await subtle().importKey("raw", publicRaw, P256, false, []);
  return new Uint8Array(await subtle().deriveBits({ name: "ECDH", public: pub }, privateKey, 256));
}

/** The paired phone's own relay join token J' (docs/phone-protocol.md section 1): only this phone and its PC can make it. */
export async function pairedJoin(privateKey: CryptoKey, helperPub: Bytes): Promise<Bytes> {
  const ikm = await subtle().importKey("raw", await ecdh(privateKey, helperPub), "HKDF", false, ["deriveBits"]);
  return new Uint8Array(await subtle().deriveBits(
    { name: "HKDF", hash: "SHA-256", salt: utf8("melange-join-salt"), info: utf8("melange-join-v1") }, ikm, 128));
}

async function hmac(key: Bytes, data: Bytes): Promise<Bytes> {
  const k = await subtle().importKey("raw", key, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  return new Uint8Array(await subtle().sign("HMAC", k, data));
}

export const pairMac = (secret: Bytes, device: Bytes, eph: Bytes, nonce: Bytes) =>
  hmac(secret, concat(utf8("melange-pair-v1"), device, eph, nonce));

export const confirmMac = (kH2P: Bytes, device: Bytes, ephPhone: Bytes, ephHelper: Bytes) =>
  hmac(kH2P, concat(utf8("confirm"), device, ephPhone, ephHelper));

export async function deriveKeys(ee: Bytes, ss: Bytes, noncePhone: Bytes, nonceHelper: Bytes): Promise<{ kP2H: Bytes; kH2P: Bytes }> {
  const ikm = await subtle().importKey("raw", concat(ee, ss), "HKDF", false, ["deriveBits"]);
  const okm = new Uint8Array(await subtle().deriveBits(
    { name: "HKDF", hash: "SHA-256", salt: concat(noncePhone, nonceHelper), info: utf8("melange-phone-v1") }, ikm, 512));
  return { kP2H: okm.slice(0, 32), kH2P: okm.slice(32) };
}

export const aesKey = (raw: Bytes) => subtle().importKey("raw", raw, "AES-GCM", false, ["encrypt", "decrypt"]);

const gcm = (counter: Bytes) => ({ name: "AES-GCM", iv: concat(new Uint8Array(4), counter), additionalData: new Uint8Array([2]) });

export async function seal(key: CryptoKey, counter: bigint, plaintext: Bytes): Promise<Bytes> {
  const ctr = new Uint8Array(8);
  new DataView(ctr.buffer).setBigUint64(0, counter);
  const ct = new Uint8Array(await subtle().encrypt(gcm(ctr), key, plaintext));
  return concat(new Uint8Array([2]), ctr, ct);
}

/** null for anything that is not an authentic data frame. The caller enforces the increasing counter. */
export async function open(key: CryptoKey, frame: Bytes): Promise<{ counter: bigint; plaintext: Bytes } | null> {
  if (frame.length < 25 || frame[0] !== 2) return null;
  const ctr = frame.slice(1, 9);
  try {
    const plaintext = new Uint8Array(await subtle().decrypt(gcm(ctr), key, frame.slice(9)));
    return { counter: new DataView(ctr.buffer).getBigUint64(0), plaintext };
  } catch {
    return null;
  }
}
