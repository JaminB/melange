import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { movesBetween, pieces, squares, targetsFrom } from "../../src/app/chess";
import * as M from "../../src/app/messages";
import { b64, type Bytes, unb64 } from "../../src/proto/bytes";
import * as C from "../../src/proto/crypto";
import { parseLink } from "../../src/proto/link";

const v = JSON.parse(readFileSync(process.env.MELANGE_VECTORS!, "utf8"));
const hex = (b: Uint8Array) => Buffer.from(b).toString("hex");
const bytes = (h: string) => new Uint8Array(Buffer.from(h, "hex")) as Bytes;
const priv = (k: { d: string; x: string; y: string }) =>
  crypto.subtle.importKey("jwk", { kty: "EC", crv: "P-256", d: b64(bytes(k.d)), x: b64(bytes(k.x)), y: b64(bytes(k.y)) },
    { name: "ECDH", namedCurve: "P-256" }, false, ["deriveBits"]);

test("WebCrypto matches the vectors: MACs, ECDH, HKDF and every frame", async () => {
  const device = bytes(v.static.phone.pub);
  for (const s of v.sessions) {
    const nP = bytes(s.noncePhone), nH = bytes(s.nonceHelper), eP = bytes(s.phoneEphemeral.pub), eH = bytes(s.helperEphemeral.pub);
    if (s.pairMac) assert.equal(hex(await C.pairMac(bytes(v.pairing.secret), device, eP, nP)), s.pairMac);
    const ee = await C.ecdh(await priv(s.phoneEphemeral), eH);
    const ss = await C.ecdh(await priv(v.static.phone), bytes(v.static.helper.pub));
    assert.equal(hex(ee), s.ee);
    assert.equal(hex(ss), s.ss);
    const k = await C.deriveKeys(ee, ss, nP, nH);
    assert.equal(hex(k.kP2H), s.kP2H);
    assert.equal(hex(k.kH2P), s.kH2P);
    assert.equal(hex(await C.confirmMac(k.kH2P, device, eP, eH)), s.confirm);
    for (const f of s.frames) {
      const key = await C.aesKey(f.dir === "p2h" ? k.kP2H : k.kH2P);
      assert.equal(hex(await C.seal(key, BigInt(f.counter), new TextEncoder().encode(f.plaintext) as Bytes)), f.frame);
      const got = await C.open(key, bytes(f.frame));
      assert.equal(String(got!.counter), f.counter);
      assert.equal(new TextDecoder().decode(got!.plaintext), f.plaintext);
    }
  }
  assert.equal(b64(await C.pairedJoin(await priv(v.static.phone), bytes(v.static.helper.pub))), v.pairing.pairedJoinB64, "the paired phone's own J");
});

test("the vectors' bad frames are refused", async () => {
  for (const r of v.reject) {
    const s = v.sessions.find((x: { name: string }) => x.name === r.session);
    const got = await C.open(await C.aesKey(bytes(r.dir === "p2h" ? s.kP2H : s.kH2P)), bytes(r.frame));
    assert.ok(got === null || got.counter <= BigInt(r.lastAccepted), r.why);
  }
});

test("pairing links", () => {
  const got = parseLink(v.pairing.link);
  assert.ok(got.ok);
  assert.equal(got.link.r, v.pairing.roomB64);
  assert.equal(got.link.j, v.pairing.JB64);
  assert.deepEqual(parseLink(`  ${v.pairing.link}\n`), got);
  for (const bad of ["", "hello", "https://x.example/", v.pairing.link.replace("&j=", "&x="), v.pairing.link.replace(/r=[^&]+/, "r=abc"),
    "WIFI:S:home;P:x#y;;"]) assert.deepEqual(parseLink(bad), { ok: false, why: "not-a-code" }, bad);
  assert.deepEqual(parseLink(v.pairing.link.replace("p=1", "p=2")), { ok: false, why: "newer" });
});

test("base64url", () => {
  assert.equal(unb64("a b"), null);
  assert.equal(unb64("AAAAA"), null);
  assert.equal(unb64("AAAA", 2), null);
  assert.equal(hex(unb64(b64(bytes("00ff10fb")))!), "00ff10fb");
});

test("chess: drawing and grouping only", () => {
  const p = pieces("8/4P1k1/8/8/8/8/6K1/8 w - - 0 1");
  assert.deepEqual([...p], [["e7", "P"], ["g7", "k"], ["g2", "K"]]);
  assert.equal(squares(true)[0], "a8");
  assert.equal(squares(false)[0], "h1");
  const moves = ["e7e8q", "e7e8n", "g2f1"];
  assert.deepEqual([...targetsFrom(moves, "e7")], ["e8"]);
  assert.equal(movesBetween(moves, "e7", "e8").length, 2);
});

test("messages from the PC are normalised", () => {
  const w = M.world({ worms: [{ slot: 3, team: 1, name: "A", pos: { x: 1, y: 2, z: 3 }, health: 9, alive: true }, { id: 4, pos: null }, { id: 6, hp: 0, pos: [0, 0, 0] }, { id: 5, alive: false, pos: [0, 0, 0] }] });
  assert.deepEqual(w.worms, [{ id: 3, team: 1, name: "A", x: 1, y: 2, z: 3, hp: 9, active: false }]);
  // Whose turn it is: `up`, and never the game's "slot in use", which every worm has.
  const marked = (more: object, ...active: boolean[]) => M.world({ worms: active.map((a, i) => ({ id: i, team: i, name: "w", pos: [0, 0, 0], hp: 1, active: a })), ...more }).worms.filter((x) => x.active).map((x) => x.id);
  assert.deepEqual(marked({ up: 1 }, true, true, true), [1]);
  assert.deepEqual(marked({ up: null }, true, true), []);
  assert.deepEqual(marked({}, true, true, true), [], "an older PC that says nothing of it");
  assert.deepEqual(marked({}, false, true), [1]);
  assert.equal(M.result({ turn: "1:1", weapon: 7 })!.weapon, "7");
  assert.equal(M.turn({ turn: "1:1", phase: "bogus" }, 0), null);
  assert.equal(M.puzzle({ turn: "1:1", fen: "x", moves: ["zz"] }, 0), null);
});
