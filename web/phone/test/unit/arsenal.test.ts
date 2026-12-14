// Weapon names and pictures (protocol section 12): what is taken from the PC, asked for and kept.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { test } from "node:test";
import { armName, arsenal, IconBook, type Kept, namedGains, picture } from "../../src/app/arsenal";
import { memoryValue } from "../../src/app/kv";

/** Bytes that begin as a 64x64 PNG does; `n` makes each different. */
function png(n: number, side = 64) {
  const b = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, side, 0, 0, 0, side, 8, 6, 0, 0, 0, 1, 2, 3, n & 255]);
  return { b64: b.toString("base64"), hash: createHash("sha256").update(b).digest("hex").slice(0, 32) };
}

test("only the 64x64 PNG a hash names becomes a picture", async () => {
  const a = png(1), big = png(2, 65);
  assert.equal(await picture(a.hash, a.b64), `data:image/png;base64,${a.b64}`);
  assert.equal(await picture(png(3).hash, a.b64), null);
  assert.equal(await picture(big.hash, big.b64), null);
  const svg = Buffer.from("<svg onload=alert(1)>".padEnd(40));
  assert.equal(await picture(createHash("sha256").update(svg).digest("hex").slice(0, 32), svg.toString("base64")), null);
  assert.equal(await picture(a.hash, "javascript:1"), null);
  assert.equal(await picture(a.hash, "A".repeat(50_000)), null);
  assert.equal(await picture(a.hash, 7), null);
});

test("the list is cleaned, and a weapon is found however its id is written", () => {
  const list = arsenal({ list: [{ id: "kWeaponBazooka", name: "Ripper‮", icon: "0".repeat(32) }, { id: "kUtilityGirder", name: "Girder", icon: "../x" }, { id: 4, name: "no" }, null] });
  assert.deepEqual(list, [{ id: "kWeaponBazooka", name: "Ripper", icon: "0".repeat(32) }, { id: "kUtilityGirder", name: "Girder", icon: "" }]);
  assert.equal(armName(list, "Bazooka", "x"), "Ripper");
  assert.equal(armName(list, "kWeaponUzi", "Uzi"), "Uzi");
  assert.equal(namedGains({ gained: [{ id: "kWeaponBazooka", name: "Bazooka", count: 1 }] }, list).gained[0]!.name, "Ripper");
});

test("only what the phone lacks is asked for, a few at a time, and kept", async () => {
  const all = Array.from({ length: 12 }, (_, i) => png(i + 10));
  const store = memoryValue<Kept>({ [all[0]!.hash]: all[0]!.b64, [all[1]!.hash]: all[2]!.b64 });   // the second is damaged
  const asks: string[][] = [];
  let now = 0, changes = 0;
  const book = new IconBook(store, (want) => (asks.push(want), true), () => changes++, () => now);
  await book.want(all.map((p) => p.hash));
  assert.equal(book.urls.size, 1);
  assert.deepEqual(asks, [all.slice(1, 9).map((p) => p.hash)]);
  await book.receive(png(99).hash, png(99).b64);   // not asked for
  assert.equal(book.urls.size, 1);
  for (const p of all.slice(1, 8)) await book.receive(p.hash, p.b64);
  assert.equal(asks.length, 1);
  book.tick();
  assert.equal(asks.length, 1, "not while an answer may still come");
  now = 7000;
  book.tick();
  assert.deepEqual(asks[1], all.slice(8).map((p) => p.hash), "the unanswered one and the rest");
  for (const p of all.slice(8)) await book.receive(p.hash, p.b64);
  assert.equal(book.urls.size, 12);
  assert.equal(Object.keys(store.value!).length, 12);
  assert.ok(changes >= 12);
  const again = new IconBook(store, () => assert.fail("all here already"), () => {}, () => now);
  await again.want(all.map((p) => p.hash));
  assert.equal(again.urls.size, 12);
});

test("a picture that is wrong or never comes is given up", async () => {
  const a = png(1), b = png(2);
  const asks: string[][] = [];
  let now = 0;
  const book = new IconBook(memoryValue<Kept>(), (want) => (asks.push(want), true), () => {}, () => now);
  await book.want([a.hash, b.hash]);
  await book.receive(a.hash, b.b64);
  for (let i = 0; i < 6; i++) { now += 7000; book.tick(); }
  assert.deepEqual(asks, [[a.hash, b.hash], [b.hash], [b.hash]]);
});
