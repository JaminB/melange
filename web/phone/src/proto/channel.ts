// The phone's end of the secure channel. It knows nothing about what carries its frames (the relay now, a WebRTC data
// channel later, section 8): give it a `send`, feed it every binary frame, and use one SecureChannel per transport.
import { b64, type Bytes, concat, unb64, utf8 } from "./bytes";
import * as C from "./crypto";

export type ChannelEvent =
  | { type: "ready" }
  | { type: "refused"; code: string; version: number }
  | { type: "message"; message: Record<string, unknown> };

export interface ChannelOptions {
  identity: C.KeyPair;
  helperPub: Bytes;
  send(frame: Bytes): void;
  on(event: ChannelEvent): void;
}

export class SecureChannel {
  private pending: { eph: C.KeyPair; nonce: Bytes } | null = null;
  private keys: { send: CryptoKey; receive: CryptoKey } | null = null;
  private sent = 0n;
  private received = 0n;
  private queue: Promise<unknown> = Promise.resolve();

  constructor(private readonly o: ChannelOptions) {}

  get ready() {
    return this.keys !== null;
  }

  /** One thing at a time: keeps outgoing counters in order and incoming frames in arrival order. */
  private run(job: () => Promise<void>): Promise<void> {
    const next = this.queue.then(job).catch((e) => console.error("secure channel", e));
    this.queue = next;
    return next;
  }

  /** Starts a new session; `secret` only until the first pairing is confirmed. `extra` goes into the hello as it is. */
  hello(secret?: Bytes, extra?: Record<string, unknown>): Promise<void> {
    return this.run(async () => {
      this.reset();
      const eph = await C.generateKeyPair();
      const nonce = crypto.getRandomValues(new Uint8Array(16));
      this.pending = { eph, nonce };
      const device = this.o.identity.publicRaw;
      const body: Record<string, unknown> = { v: 1, device: b64(device), eph: b64(eph.publicRaw), nonce: b64(nonce), ...extra };
      if (secret) body.pair = b64(await C.pairMac(secret, device, eph.publicRaw, nonce));
      this.o.send(concat(new Uint8Array([1]), utf8(JSON.stringify(body))));
    });
  }

  reset() {
    this.pending = null;
    this.keys = null;
    this.sent = this.received = 0n;
  }

  send(message: object): Promise<void> {
    return this.run(async () => {
      if (!this.keys) return;   // the caller re-sends what was not acknowledged
      this.o.send(await C.seal(this.keys.send, ++this.sent, utf8(JSON.stringify(message))));
    });
  }

  receive(frame: Bytes): Promise<void> {
    return this.run(async () => {
      if (frame[0] === 1) return this.helperHello(frame.slice(1));
      if (!this.keys) return;
      const got = await C.open(this.keys.receive, frame);
      if (!got || got.counter <= this.received) return;
      this.received = got.counter;
      const message = parse(got.plaintext);
      if (message && typeof message.type === "string") this.o.on({ type: "message", message });
    });
  }

  private async helperHello(body: Bytes) {
    const m = parse(body);
    if (!m || !this.pending) return;
    if (typeof m.error === "string") {
      this.o.on({ type: "refused", code: m.error, version: typeof m.v === "number" ? m.v : 1 });
      return;
    }
    const eph = unb64(m.eph, 65), nonce = unb64(m.nonce, 16), confirm = unb64(m.confirm, 32);
    if (m.v !== 1 || !eph || !nonce || !confirm) return;
    const p = this.pending;
    let keys: { kP2H: Bytes; kH2P: Bytes };
    try {
      keys = await C.deriveKeys(await C.ecdh(p.eph.privateKey, eph), await C.ecdh(this.o.identity.privateKey, this.o.helperPub), p.nonce, nonce);
    } catch {
      return;   // not a point on the curve
    }
    const want = await C.confirmMac(keys.kH2P, this.o.identity.publicRaw, p.eph.publicRaw, eph);
    if (!equal(want, confirm)) return;   // a reply to an older hello, or not from the paired PC
    this.keys = { send: await C.aesKey(keys.kP2H), receive: await C.aesKey(keys.kH2P) };
    this.pending = null;
    this.o.on({ type: "ready" });
  }
}

function parse(bytes: Bytes): Record<string, unknown> | null {
  try {
    const v = JSON.parse(new TextDecoder().decode(bytes));
    return v && typeof v === "object" && !Array.isArray(v) ? v : null;
  } catch {
    return null;
  }
}

function equal(a: Bytes, b: Bytes) {
  let d = a.length ^ b.length;
  for (let i = 0; i < a.length; i++) d |= a[i] ^ b[i];
  return d === 0;
}
