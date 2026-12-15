// Table talk on the phone (protocol section 11): normalising what the PC sends, the lines and chips, the hold-back
// count, and the session's chat.send against the helper core.
import { test } from "node:test";
import assert from "node:assert/strict";
import { chips, LINES, nextMood, shown, unseen } from "../../src/app/chat";
import { chat, type ChatItem, cleanText } from "../../src/app/messages";
import { atTable, kept } from "../../src/ui/TableTalk";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

test("text from the PC is cleaned and capped again: controls and bidi out, 120 characters, 400 bytes", () => {
  assert.equal(cleanText("  hi\u0000 there‮!⁦\u0085  "), "hi there!");
  assert.equal(cleanText("x".repeat(120)), "x".repeat(120));
  assert.equal(cleanText("x".repeat(121)), "");
  assert.equal(cleanText("\u{1F389}".repeat(101)), "", "404 bytes");
  assert.equal(cleanText("\u{1F389}".repeat(100)), "\u{1F389}".repeat(100), "100 characters, 400 bytes");
  assert.equal(cleanText(42), "");
});

test("the chat message: unknown kinds, bad ids, bad numbers and oversized text are left out", () => {
  const c = chat({
    peers: 2,
    items: [
      { n: 1, from: 3, seat: 1, name: "Ben", k: "line", l: "ready" },
      { n: 2, from: 3, seat: 1, name: "Ben", k: "text", x: "<img src=x onerror=alert(1)>" },
      { n: 3, from: 3, k: "honk" },
      { n: 4, from: 3, k: "line", l: "<b>" },
      { n: 5, from: 3, k: "text", x: "y".repeat(500) },
      { n: "6", from: 3, k: "line", l: "tea" },
      { n: 7, from: -1, k: "line", l: "tea" },
      { n: 8, from: 0, seat: 0, k: "line", l: "tea" },
    ],
  });
  assert.equal(c.peers, 2);
  assert.deepEqual(c.items.map((i) => i.n), [1, 2, 8]);
  assert.equal(c.items[1]!.x, "<img src=x onerror=alert(1)>", "kept as words: the card draws it as text, never as markup");
  assert.equal(chat({}).peers, 0);
});

test("lines are our own words, short, with ids the PC accepts; the chips change with the mood and skip the last one", () => {
  for (const [id, words] of Object.entries(LINES)) {
    assert.match(id, /^[a-z0-9-]{1,24}$/);
    assert.ok(words.length <= 34, words);
  }
  for (const mood of ["lobby", "idle", "hurt", "selfhit", "hit", "whiff", "over"] as const) {
    const c = chips(mood, null);
    assert.equal(c.length, 3, mood);
    assert.equal(new Set(c).size, 3);
    for (const id of c) assert.ok(LINES[id]);
    assert.ok(!chips(mood, c[0]!).includes(c[0]!), "never the line just sent");
  }
  assert.notDeepEqual(chips("hurt", null), chips("hit", null));
  assert.equal(nextMood("idle", { type: "damage", who: "mine", worm: 1, name: "a", amount: 5, dead: false }), "hurt");
  assert.equal(nextMood("hurt", { type: "damage", who: "other", worm: 2, name: "b", amount: 5, dead: false }), "hurt");
  assert.equal(nextMood("idle", { type: "wipe", won: true }), "over");
  assert.equal(nextMood("over", { type: "turnStart", turn: "1:2" }), "over", "the match's end stays");
});

test("what is shown: unknown lines dropped, quick-lines-only hides typed words, muted senders folded; the busy count", () => {
  const items: ChatItem[] = [
    { n: 1, from: 3, seat: 1, name: "Ben", k: "line", l: "rude", x: "" },
    { n: 2, from: 3, seat: 1, name: "Ben", k: "line", l: "from-the-future", x: "" },
    { n: 3, from: 3, seat: 1, name: "Ben", k: "text", x: "tea?" },
    { n: 4, from: 0, seat: 0, name: "", k: "text", x: "yes please" },
    { n: 5, from: 4, seat: 2, name: "Cleo", k: "line", l: "gg", x: "" },
  ];
  const all = shown(items, "all", () => false);
  assert.deepEqual(all.map((s) => [s.who, s.words]), [["Ben", "Rude!"], ["Ben", "tea?"], ["You", "yes please"], ["Cleo", "Good game!"]]);
  assert.deepEqual(shown(items, "quick", () => false).map((s) => s.words), ["Rude!", "…", "yes please", "Good game!"]);
  assert.deepEqual(shown(items, "all", (f) => f === 4).map((s) => s.folded), [false, false, false, true]);
  assert.equal(unseen(items, 0, () => false), 3, "own words and unknown lines are not counted");
  assert.equal(unseen(items, 3, () => false), 1);
  assert.equal(unseen(items, 0, (f) => f === 3), 1);
});

test("a line id that names something of every object (constructor) is no line of ours; a sender's name is plain text", () => {
  const items: ChatItem[] = [
    { n: 1, from: 3, seat: 1, name: "Ben", k: "line", l: "constructor", x: "" },
    { n: 2, from: 3, seat: 1, name: "Ben", k: "line", l: "tea", x: "" },
  ];
  assert.deepEqual(shown(items, "all", () => false).map((s) => s.words), ["One sec, tea."]);
  assert.equal(unseen(items, 0, () => false), 1);
  const c = chat({ items: [{ n: 1, from: 3, name: "\u202eBen\u0007", k: "line", l: "tea" }] });
  assert.equal(c.items[0].name, "Ben");
});

function world(late = { ms: 0 }) {
  let events: TransportEvents | null = null;
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => e.up()); },
    send: (f) => queueMicrotask(() => helper.receive(f)),
    wake: () => {},
    stop: () => {},
  });
  const s = new Session({ store: memoryStore(), transport, app: "test", resendMs: 20, helloRetryMs: 50, now: () => Date.now() + late.ms });
  const link = `https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`;
  return { helper, s, link };
}
const until = async (what: () => unknown, label: string) => {
  for (let i = 0; i < 400; i++) {
    if (what()) return;
    await new Promise((r) => setTimeout(r, 5));
  }
  assert.fail(`timed out waiting for ${label}`);
};

test("session: lines not yet answered are all re-sent, a late refusal is said, a late answer is heard, and none is said at another table", async () => {
  const late = { ms: 0 };
  const { helper, s, link } = world(late);
  await s.start(link);
  await until(() => s.view.link === "ready" && s.view.status, "a synced session");
  helper.chatFrom(7, "Ben", { k: "line", l: "ready" });
  await until(() => s.view.chat?.peers === 1, "a friend at the table");
  helper.dropAcks = true;
  assert.ok(s.say({ text: "typed first" }));
  const typed = s.view.talk!.id;
  assert.ok(s.say({ line: "tea" }));
  const sent = (id: string) => helper.received.filter((m: { id: string }) => m.id === id).length;
  await until(() => sent(typed) >= 3, "the first, re-sent though a second came after it");
  helper.dropAcks = false;
  await until(() => s.view.talk?.ok === true, "both answered");
  // A refusal of the earlier one, after the later one was taken: it is on the screen.
  helper.dropAcks = true;
  assert.ok(s.say({ text: "again" }));
  const again = s.view.talk!.id;
  assert.ok(s.say({ line: "gg" }));
  helper.push({ type: "ack", re: again, ok: false, code: "nobody", message: "" });
  await until(() => s.view.talk?.id === again && s.view.talk.ok === false, "the earlier refusal said");
  // Said, and the answer lost: much later (the phone was away) it is asked again, and the PC's answer is heard. It is
  // not called failed, nor said twice.
  await until(() => s.view.talk?.ok !== null, "the last one answered");
  assert.ok(s.say({ text: "hello" }));
  const hello = s.view.talk!.id;
  await until(() => helper.chat.items.some((i: { x?: string }) => i.x === "hello"), "hello said at the PC");
  late.ms = 60_000;
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(s.view.talk?.ok, null, "not given up while the PC has not answered");
  helper.dropAcks = false;
  await until(() => s.view.talk?.id === hello && s.view.talk.ok === true, "the late answer");
  assert.equal(helper.chat.items.filter((i: { x?: string }) => i.x === "hello").length, 1, "said once");
  // Not answered, and the PC has moved to another table meanwhile: refused there, not said to the new table.
  helper.deaf = true;
  await new Promise((r) => setTimeout(r, 20));
  assert.ok(s.say({ text: "for table one" }));
  const first = s.view.talk!.id;
  await new Promise((r) => setTimeout(r, 60));
  helper.newTable();
  helper.deaf = false;
  await until(() => s.view.talk?.id === first && s.view.talk.ok === false, "refused at the new table");
  assert.equal(s.view.talk!.code, "moved");
  assert.ok(!helper.chat.items.some((i: { x?: string }) => i.x === "for table one"), "not said there");
  const count = helper.received.filter((m: { type: string }) => m.type === "chat.send").length;
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(helper.received.filter((m: { type: string }) => m.type === "chat.send").length, count, "and not re-sent once answered");
  s.stop();
});

test("what is kept for a table (match mutes, a draft) stays at that table, and goes at another or none", () => {
  atTable("t1");
  kept.muted.add(7);
  (kept as { draft: string }).draft = "half typ";
  atTable("t1");
  assert.ok(kept.muted.has(7) && kept.draft === "half typ", "the same table, named again after a reconnect");
  atTable("t2");
  assert.ok(!kept.muted.size && !kept.draft, "another table, met straight from the last (the phone was away)");
  kept.muted.add(7);
  atTable("");
  assert.ok(!kept.muted.size, "no table");
  assert.equal(chat({ table: "t9", peers: 1, items: [] }).table, "t9");
  assert.equal(chat({ peers: 1, items: [] }).table, "");
});

test("session: nothing to say with nobody at the table; lines and text go as chat.send; refusals in plain words; a resync has no duplicates", async () => {
  const { helper, s, link } = world();
  await s.start(link);
  await until(() => s.view.link === "ready" && s.view.status, "a synced session");
  assert.equal(s.view.chat, null);
  assert.equal(s.say({ line: "ready" }), false, "no chat before the PC says there is somebody");
  helper.chatFrom(7, "Ben", { k: "line", l: "ready" });
  await until(() => s.view.chat?.peers === 1, "a friend at the table");
  assert.equal(s.say({ line: "<b>" }), false);
  assert.equal(s.say({ text: "   " }), false);
  assert.equal(s.say({ text: "x".repeat(121) }), false);
  assert.ok(s.say({ line: "tea" }));
  await until(() => s.view.talk?.ok === true, "the ack");
  assert.ok(s.say({ text: " ‮hello " }));
  await until(() => s.view.chat?.items.at(-1)?.x === "hello", "the text, cleaned before it left");
  for (let i = 0; i < 3; i++) s.say({ line: "nice" });
  await until(() => s.view.talk?.ok !== null, "the fifth");
  s.say({ line: "nice" });
  await until(() => s.view.talk?.ok === false, "a refusal");
  assert.equal(s.view.talk!.text, "Easy! Give it a second.");
  const before = s.view.chat!.items.map((i) => i.n);
  s.wake();
  (s as unknown as { message(m: Record<string, unknown>): void }).message({ type: "chat", ...helper.chat });
  assert.deepEqual(s.view.chat!.items.map((i) => i.n), before, "the same items, once each");
  const ids = new Set(helper.received.filter((m: { type: string }) => m.type === "chat.send").map((m: { id: string }) => m.id));
  assert.equal(ids.size, 5, "the sixth was refused on the phone, before it went");
  s.stop();
});
