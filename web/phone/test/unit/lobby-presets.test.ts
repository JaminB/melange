// The host's saved matches on the phone (protocol section 13, "Saved matches"): what the PC sends is checked and cleaned,
// only an id of the list goes back, and an older Landsraad is said in plain words.
import { test } from "node:test";
import assert from "node:assert/strict";
import { presets } from "../../src/app/messages";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import { presetsText } from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const LIST = [
  { id: "short-turns", name: "Short\u202e turns", about: "Standard, 2 changes", ok: true },
  { id: "sandy", name: "Sandy", ok: false, why: "mod", needs: "Sandtide", about: "not shown" },
  { id: "odd", name: "Odd", ok: false, why: "<b>" },
];
const USED = { id: "short-turns", name: "Short turns", rev: "p-short-turns-7", changes: [{ label: "Turn time", from: "60 s", to: "20 s" }], more: 0, live: true, undo: true };

test("the presets message: nothing unless the PC says so; entries checked and cleaned", () => {
  for (const can of ["off", "maybe", 1, undefined]) assert.equal(presets({ can, list: LIST }), null);
  const old = presets({ can: "old", list: LIST })!;
  assert.deepEqual([old.can, old.list.length, old.used], ["old", 0, null], "an older Landsraad: no list, only a line");
  const p = presets({ can: "ok", list: LIST, more: 2 })!;
  assert.equal(p.list.length, 3);
  assert.deepEqual(p.list[0], { id: "short-turns", name: "Short turns", ok: true, about: "Standard, 2 changes", why: "", needs: "" });
  assert.deepEqual([p.list[1].ok, p.list[1].why, p.list[1].needs, p.list[1].about], [false, "mod", "Sandtide", ""]);
  assert.equal(p.list[2].why, "broken", "a reason this app does not know");
  assert.equal(p.more, 2);
  assert.equal(p.used, null);
  for (const bad of [{ id: "Bad Id" }, { id: "" }, { id: 5 }, { id: "x".repeat(65) }, { name: "" }, { name: "\u202a " }])
    assert.equal(presets({ can: "ok", list: [{ ...LIST[0], ...bad }] })!.list.length, 0, JSON.stringify(bad));
  assert.equal(presets({ can: "ok", list: [LIST[0], { ...LIST[0], name: "Again" }] })!.list.length, 1, "an id once");
  const many = presets({ can: "ok", list: [...Array(25)].map((_, i) => ({ id: `m${i}`, name: `M ${i}`, ok: true })), more: 1 })!;
  assert.deepEqual([many.list.length, many.more], [20, 6]);
  assert.deepEqual(presets({ can: "ok", list: {} })!.list, [], "Lua's empty table");
  const u = presets({ can: "ok", list: LIST, used: { ...USED, changes: [...Array(42)].map(() => ({ label: "x", to: "y" })) } })!.used!;
  assert.deepEqual([u.id, u.rev, u.changes.length, u.more, u.live, u.undo], ["short-turns", "p-short-turns-7", 40, 2, true, true]);
  for (const bad of [{ id: "A B" }, { rev: "" }, { rev: "r".repeat(129) }]) assert.equal(presets({ can: "ok", list: LIST, used: { ...USED, ...bad } })!.used, null, JSON.stringify(bad));
});

test("every refusal has plain words, also one this app does not know", () => {
  for (const code of ["changed", "invalid", "conflict", "rate", "not_host", "in_match", "old", "off", "no_game", "failed", "<b>"]) assert.match(presetsText(code), /^[A-Z][^<]+[.!]$/);
  assert.match(presetsText("old"), /update Landsraad/i);
});

const until = async (what: () => unknown, label: string) => {
  for (let i = 0; i < 400; i++) {
    if (what()) return;
    await new Promise((r) => setTimeout(r, 5));
  }
  assert.fail(`timed out waiting for ${label}`);
};

test("session: only an id of the list, one command at a time; a refusal goes once the PC shows something else", async () => {
  let events: TransportEvents | null = null;
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => e.up()); },
    send: (f) => queueMicrotask(() => helper.receive(f)),
    wake: () => {},
    stop: () => {},
  });
  const s = new Session({ store: memoryStore(), transport, app: "test", resendMs: 20, helloRetryMs: 50 });
  await s.start(`https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`);
  await until(() => s.view.link === "ready" && s.view.status, "a synced session");
  const got = (type: string) => helper.received.filter((m: { type: string }) => m.type === type);
  try {
    const short = { id: "short-turns", name: "Short turns", ok: true, about: "", why: "", needs: "" } as const;
    s.presetUse(short);
    await new Promise((r) => setTimeout(r, 30));
    assert.equal(got("presets.use").length, 0, "nothing before the PC offers it");
    helper.push({ type: "presets", can: "ok", list: LIST });
    await until(() => s.view.presets, "the list");
    s.presetUse({ ...short, id: "nothere" });
    s.presetUse({ ...s.view.presets!.list[1] });
    await new Promise((r) => setTimeout(r, 30));
    assert.equal(got("presets.use").length, 0, "neither one not listed nor one that cannot be played");
    s.presetUse(s.view.presets!.list[0]);
    s.presetUse(s.view.presets!.list[0]);
    await until(() => got("presets.use").length, "the use");
    await new Promise((r) => setTimeout(r, 30));
    const use = got("presets.use");
    assert.equal(new Set(use.map((m: { id: string }) => m.id)).size, 1, "one at a time");
    assert.deepEqual(Object.keys(use[0]).filter((k) => k !== "on").sort(), ["id", "preset", "type"], "the preset's id, and nothing else");
    helper.push({ type: "ack", re: use[0].id, ok: false, code: "invalid", message: "" });
    await until(() => s.view.asks.at(-1)?.ok === false, "the refusal");
    assert.equal(s.view.asks.at(-1)!.text, presetsText("invalid"));
    helper.push({ type: "presets", can: "ok", list: LIST });
    await new Promise((r) => setTimeout(r, 30));
    assert.ok(s.view.asks.some((c) => c.ok === false), "the same list: the refusal stands");
    helper.push({ type: "presets", can: "ok", list: LIST, used: USED });
    await until(() => s.view.presets?.used && !s.view.asks.some((c) => c.ok === false), "the refusal goes");
    s.presetUndo(s.view.presets!.used!);
    await until(() => got("presets.undo").length, "the undo");
    const undo = got("presets.undo")[0];
    assert.deepEqual([undo.preset, undo.rev], ["short-turns", "p-short-turns-7"], "names what was shown");
    helper.push({ type: "presets", can: "old" });
    await until(() => s.view.presets?.can === "old", "an older Landsraad");
    helper.push({ type: "presets", can: "off" });
    await until(() => s.view.presets === null, "taken away");
  } finally {
    s.stop();
    helper.stop();
  }
});
