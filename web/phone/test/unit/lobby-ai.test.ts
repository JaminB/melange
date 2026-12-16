// Setting up the lobby with AI on the phone (protocol section 13): what the PC sends is checked and cleaned, and every
// command names what was on the screen.
import { test } from "node:test";
import assert from "node:assert/strict";
import { ai, words } from "../../src/app/messages";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import { aiError, aiText } from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const ITEM = { id: 4, rev: "w-4-ab-7", status: "waiting", from: "assistant", title: "Crate\u202e rush", summary: "a\nb", changes: [{ label: "Turn time", from: "60 s", to: "20 s" }], more: 0, stale: false, live: false, undo: false };

test("words: controls become spaces, bidi goes, cut by characters", () => {
  assert.equal(words("  a\n\tb\u0000 \u202ec\u2069 ", 20), "a b c");
  assert.equal(words("\u{1F389}".repeat(9), 4), "\u{1F389}".repeat(4));
  assert.equal(words("ab cd", 3), "ab");
  assert.equal(words({}, 5), "");
});

test("the ai message: nothing to show unless the PC says what can be done; a proposal without a name is none", () => {
  for (const can of ["off", "maybe", 1, undefined]) assert.equal(ai({ can }), null);
  const a = ai({ can: "setup", item: ITEM, error: "<b>", said: "x".repeat(400) })!;
  assert.equal(a.item!.title, "Crate rush");
  assert.equal(a.item!.summary, "a b");
  assert.equal(a.error, "");
  assert.equal(a.said.length, 300);
  for (const bad of [{ id: 0 }, { id: "4" }, { rev: "" }, { rev: 5 }, { rev: "r".repeat(129) }, { status: "x" }, { from: "Steam" }]) assert.equal(ai({ can: "ok", item: { ...ITEM, ...bad } })!.item, null, JSON.stringify(bad));
  const many = ai({ can: "ok", item: { ...ITEM, changes: [...Array(45)].map(() => ({ label: "x", to: "y" })).concat({ label: "", to: "z" }), more: 2 } })!.item!;
  assert.equal(many.changes.length, 40);
  assert.equal(many.more, 7);
  assert.deepEqual(ai({ can: "ok", item: { ...ITEM, changes: {} } })!.item!.changes, [], "Lua's empty table");
  const job = ai({ can: "ok", job: { n: 3, steps: [...Array(14)].map((_, i) => `s${i}`).concat(5 as never) } })!.job!;
  assert.equal(job.steps.length, 11, "the last twelve, less what is not words");
});

test("every refusal and failure has plain words, also one this app does not know", () => {
  for (const code of ["changed", "conflict", "busy", "rate", "not_host", "in_match", "setup", "off", "no_game", "invalid", "failed", "<b>"]) assert.match(aiText(code), /^[A-Z][^<]+[.!]$/);
  for (const code of ["budget", "auth", "claude-exit"]) assert.match(aiError(code), /^[A-Z][^<]+[.!]$/);
});

const until = async (what: () => unknown, label: string) => {
  for (let i = 0; i < 400; i++) {
    if (what()) return;
    await new Promise((r) => setTimeout(r, 5));
  }
  assert.fail(`timed out waiting for ${label}`);
};

test("session: a command names the proposal on the screen, one at a time; a new connection starts with nothing shown", async () => {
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
  assert.equal(s.view.ai, null);
  assert.equal(s.aiAsk("hello"), "", "nothing can be asked before the PC offers it");
  helper.push({ type: "ai", can: "ok" });
  await until(() => s.view.ai, "the offer");
  assert.equal(s.aiAsk("  \u202e "), "");
  assert.equal(s.aiAsk("x".repeat(501)), "");
  const id = s.aiAsk(" short\nturns ");
  assert.ok(id);
  await until(() => got("ai.ask").length, "the request");
  const { text, seen, follow } = got("ai.ask")[0];
  assert.deepEqual({ text, seen, follow }, { text: "short turns", seen: 0, follow: undefined });
  assert.equal(s.aiAsk("again"), "", "one command at a time");
  helper.push({ type: "ack", re: id, ok: false, code: "busy", message: "" });
  await until(() => s.view.asks.at(-1)?.ok === false, "the refusal");
  assert.equal(s.view.asks.at(-1)!.text, aiText("busy"));
  const refused = () => s.view.asks.some((c) => c.ok === false);
  // The refusal stands while the PC shows the same (also its job going on), and goes once that has ended.
  const push = async (m: object) => { helper.push({ type: "ai", can: "ok", ...m }); await new Promise((r) => setTimeout(r, 30)); };
  await push({});
  assert.ok(refused(), "nothing has changed");
  await push({ error: "auth" });
  assert.ok(!refused() && s.view.ai!.error === "auth", "what the PC says since is not hidden");
  await push({ job: { n: 7, steps: ["a"] } });
  const again = s.aiAsk("again");
  await until(() => got("ai.ask").some((m: { id: string }) => m.id === again), "the second request");
  helper.push({ type: "ack", re: again, ok: false, code: "busy", message: "" });
  await until(refused, "the second refusal");
  await push({ job: { n: 7, steps: ["a", "b"] } });
  assert.ok(refused(), "the same job");
  await push({});
  assert.ok(!refused(), "the job is over");
  helper.push({ type: "ai", can: "ok", item: ITEM });
  await until(() => s.view.ai?.item, "a proposal");
  const shown = s.view.ai!.item!;
  helper.push({ type: "ai", can: "ok", item: { ...ITEM, id: 5, rev: "w-5-cd-7" } });
  await until(() => s.view.ai?.item?.id === 5, "another");
  s.aiDecide("use", shown);
  await until(() => got("ai.decide").length, "the decision");
  const d = got("ai.decide")[0];
  assert.deepEqual([d.do, d.item, d.rev], ["use", 4, "w-4-ab-7"], "what the player saw, not what came meanwhile");
  helper.push({ type: "ack", re: d.id, ok: false, code: "changed", message: "" });
  await until(() => s.view.asks.at(-1)?.ok === false, "the decision's refusal");
  const f = s.aiAsk("more health", s.view.ai!.item!);
  await until(() => got("ai.ask").some((m: { id: string }) => m.id === f), "the follow-up");
  const m = got("ai.ask").find((x: { id: string }) => x.id === f);
  assert.deepEqual([m.seen, m.follow], [5, "w-5-cd-7"]);
  helper.push({ type: "ai", can: "off" });
  await until(() => s.view.ai === null, "taken away");
  helper.push({ type: "ai", can: "ok" });
  await until(() => s.view.ai, "back");
  events!.down(true);
  events!.up();
  await until(() => s.view.link === "ready" && s.view.ai === null, "a new connection");
  s.stop();
  helper.stop();
});
