// Playing a local match (protocol section 14) as the app sees it: what the PC says is checked, the player's choices fit
// what it offers, and a match is only ended by its name.
import { test } from "node:test";
import assert from "node:assert/strict";
import { DEFAULTS, fit, picksWords, sizes } from "../../src/app/localPicks";
import { local, localOptions } from "../../src/app/messages";
import { Session } from "../../src/app/session";
import { memoryValue } from "../../src/app/kv";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const OPTIONS = {
  type: "local.options", ready: true, code: "", wormsMax: 8, wormsTotal: 16,
  modes: [{ id: "std", title: "Standard", blurb: "" }, { id: "duel", title: "Long Duel", blurb: "More health" }],
  left: [{ title: "Sandworms", why: "One clock for the whole match." }],
  maps: [{ id: "a", title: "Diner Might", mod: false }, { id: "b", title: "Dust\u202eBowl", mod: true }, { id: "", title: "No id" }, { id: "c" }],
};

test("what the PC offers is checked and cleaned; one that cannot shows nothing", () => {
  const o = localOptions(OPTIONS)!;
  assert.deepEqual(o.maps, [{ id: "a", title: "Diner Might", mod: false }, { id: "b", title: "DustBowl", mod: true }]);
  assert.equal(localOptions({ ...OPTIONS, maps: "x" }), null);
  for (const bad of [{}, { available: false, state: "menu" }, { state: "menu" }, { available: true, state: "paused" }]) assert.equal(local(bad), null, JSON.stringify(bad));
  assert.deepEqual(local({ available: true, state: "menu", note: 5 }), { state: "menu", match: "", ours: false, online: false, played: false, note: "" });
});

test("the choices: the defaults are a match; what is gone or does not fit falls back", () => {
  const o = localOptions(OPTIONS)!;
  assert.deepEqual(fit(null, null), DEFAULTS);
  assert.deepEqual(fit(null, o), DEFAULTS);
  assert.deepEqual(fit({ opponents: 3, skill: 3, worms: 8, mode: "duel", map: "b" }, o), { opponents: 3, skill: 3, worms: 4, mode: "duel", map: "b" }, "sixteen worms at most");
  assert.deepEqual(fit({ opponents: 9, skill: 1.5, worms: 0, mode: "gone", map: "gone" } as never, o), DEFAULTS);
  assert.equal(fit({ map: "kept" }, null).map, "kept", "not known yet: the PC checks it");
  assert.deepEqual(sizes(1, o), [1, 2, 3, 4, 6, 8]);
  assert.deepEqual(sizes(2, o), [1, 2, 3, 4]);
  assert.equal(picksWords(DEFAULTS, o), "1 opponent, medium · 4 worms each · surprise map");
  assert.equal(picksWords({ opponents: 2, skill: 1, worms: 1, mode: "duel", map: "a" }, o), "2 opponents, easy · 1 worm each · Long Duel · Diner Might");
});

test("every refusal has plain words, also one this app does not know", () => {
  for (const code of ["in_match", "online", "in_lobby", "changed", "busy", "no_mentat", "bad_mode", "bad_map", "no_local", "failed", "<b>"]) assert.match(T.localText(code), /^[A-Z][^<]+\.$/);
});

const until = async (what: () => unknown, label: string) => {
  for (let i = 0; i < 400; i++) {
    if (what()) return;
    await new Promise((r) => setTimeout(r, 5));
  }
  assert.fail(`timed out waiting for ${label}`);
};

test("session: start and end, one at a time, re-sent for a while; the offer is kept for a closed game", async () => {
  let events: TransportEvents | null = null, late = 0;
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => e.up()); },
    send: (f) => queueMicrotask(() => helper.receive(f)),
    wake: () => {},
    stop: () => {},
  });
  const kept = memoryValue<unknown>(), store = memoryStore();
  const options = { store, transport, app: "test", resendMs: 20, helloRetryMs: 50, localOptions: kept, now: () => Date.now() + late };
  const s = new Session(options);
  await s.start(`https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`);
  await until(() => s.view.link === "ready" && s.view.status, "a synced session");
  const got = (type: string) => helper.received.filter((m: { type: string }) => m.type === type);
  assert.equal(s.localStart(DEFAULTS), false, "an older PC says nothing: nothing is offered or sent");

  helper.push({ type: "local", available: true, state: "menu", match: "" });
  helper.push(OPTIONS);
  await until(() => s.view.local && s.view.localOptions, "the offer");
  assert.ok(s.localStart(DEFAULTS));
  assert.equal(s.localStart(DEFAULTS), false, "one at a time");
  await until(() => got("local.start").length >= 2, "re-sends while unanswered");
  const { type, id, on, ...sent } = got("local.start")[0];
  assert.deepEqual(sent, DEFAULTS, "ids and small numbers, and no replace that was not asked for");
  assert.equal(new Set(got("local.start").map((m: { id: string }) => m.id)).size, 1);
  helper.push({ type: "ack", re: id, ok: false, code: "in_match", message: "" });
  await until(() => s.view.localAsk?.ok === false, "the refusal");
  assert.equal(s.view.localAsk!.text, T.localText("in_match"));
  helper.push({ type: "local", available: true, state: "match", match: "7-2" });
  await until(() => s.view.local?.match === "7-2", "the match");
  assert.equal(s.view.localAsk, null, "the PC has moved on: the refusal is old news");

  assert.equal(s.localEnd(""), false);
  assert.ok(s.localStart(DEFAULTS, "7-2"));
  await until(() => got("local.start").at(-1).replace === "7-2", "the match it replaces is named");
  late = 25_000;
  await until(() => s.view.localAsk?.ok === false, "giving up");
  assert.equal(s.view.localAsk!.text, T.NO_REPLY);
  assert.ok(s.localEnd("7-2"));
  await until(() => got("local.end").length, "the end");
  assert.equal(got("local.end")[0].match, "7-2");
  s.stop();

  const again = new Session(options);
  await again.start();
  await until(() => again.view.localOptions, "the offer, kept");
  assert.equal(again.view.localOptions!.maps.length, 2);
  again.stop();
});
