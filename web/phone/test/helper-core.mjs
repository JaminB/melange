// The PC helper's side of the protocol: pairing, the secure channel and `status`. No transport: give it `send`, feed
// it every binary frame. Crypto is the node:crypto reference, not the app's code.
import * as R from "../../../tests/fixtures/phone/reference.mjs";

export function createHelper({ send, log = () => {}, now = () => Date.now(), secretLifeMs = 300_000, rejoin = null }) {
  const identity = R.keypair();
  const secret = R.random(16);
  const born = now();
  const devices = new Set();
  let secretUsed = false;
  let ownJoinDue = null;   // the phone just paired: its own J, for `rejoin` once it has sent a message (protocol section 1)
  // The secure channel over the relay.
  const relay = { send, keys: null, sent: 0, received: 0n };

  const h = {
    identity,
    secret,
    received: [],      // every app message from the phone, decrypted
    hellos: [],
    message: "",       // what the PC asks of the player, in `status`
  };

  h.push = (message) => {
    if (relay.keys) relay.send(R.seal(relay.keys.kH2P, ++relay.sent, JSON.stringify(message)));
  };
  const status = () => h.push({ type: "status", ...(h.message ? { message: h.message } : {}) });
  h.sync = () => status();
  /** The PC has something new to ask of the player ("" for nothing). */
  h.say = (message) => {
    h.message = message;
    status();
  };

  function hello(frame) {
    const m = JSON.parse(frame.subarray(1).toString("utf8"));
    h.hellos.push(m);
    const refuse = (error) => relay.send(R.helloFrame({ v: 1, error }));
    if (m.v !== 1) return refuse("version");
    const device = R.unb64(m.device), eph = R.unb64(m.eph), nonce = R.unb64(m.nonce);
    if (!devices.has(m.device)) {
      if (!m.pair || !R.pairMac(secret, device, eph, nonce).equals(R.unb64(m.pair))) return refuse("unpaired");
      if (secretUsed || now() - born > secretLifeMs) return refuse("expired");
      secretUsed = true;
      devices.add(m.device);
      ownJoinDue = R.pairedJoin(identity, device);
      log("paired a phone");
    }
    const mine = R.keypair(), myNonce = R.random(16);
    relay.keys = R.deriveKeys(R.ecdh(mine, eph), R.ecdh(identity, device), nonce, myNonce);
    relay.sent = 0;
    relay.received = 0n;
    relay.send(R.helloFrame({ v: 1, eph: R.b64(mine.pub), nonce: R.b64(myNonce), confirm: R.b64(R.confirmMac(relay.keys.kH2P, device, eph, mine.pub)) }));
  }

  h.receive = (frame) => {
    const buf = Buffer.from(frame);
    if (buf[0] === 1) return hello(buf);
    if (!relay.keys) return;
    let got;
    try { got = R.open(relay.keys.kP2H, buf); } catch { return; }
    if (got.counter <= relay.received) return;
    relay.received = got.counter;
    const m = JSON.parse(got.plaintext.toString("utf8"));
    h.received.push(m);
    if (m.type === "sync") h.sync();
    if (ownJoinDue && rejoin) {
      const j = ownJoinDue;
      ownJoinDue = null;
      rejoin(j);
    }
  };

  h.stop = () => {};
  return h;
}
