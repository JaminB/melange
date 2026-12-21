// The chat of a phone party (protocol section 15, "The party's chat"): who somebody is, what a guest's phone takes and when,
// and mutes that outlast the pause while the host is in a lobby.
import assert from "node:assert/strict";
import { test } from "node:test";
import { markOf, shown, unseen } from "../../src/app/chat";
import { chat, world } from "../../src/app/messages";
import { Session, type View } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
import { atTable, isMuted, kept, leaveTable } from "../../src/ui/TableTalk";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const HOST = 1_000_001, SAM = 1_000_002, MIA = 1_000_003;
const line = (n: number, from: number, seat: number, name: string, l = "tea") => ({ n, from, seat, name, k: "line", l });

test("who somebody is: no name is the host, and nobody else; one who has gone stays, with a mark", () => {
  const c = chat({ table: "p", peers: 2, items: [
    line(1, HOST, 0, ""), line(2, SAM, 1, "Sam"), line(3, MIA, -1, "Mia"), line(4, 0, 2, "Jo"),
    line(5, SAM, 1, "\u2066\u200b"), line(6, SAM, 1, ""), { ...line(7, SAM, 1, ""), name: undefined }, line(8, 3, 1, ""),
  ] });
  const s = shown(c.items, "all", () => false);
  assert.deepEqual(s.map((x) => x.who), ["Host", "Sam", "Mia", "You", "Somebody", "Somebody", "Somebody", "A friend"]);
  assert.deepEqual(s.map((x) => x.gone), [false, false, true, false, false, false, false, false]);
  assert.equal(s[2]!.words, "One sec, tea.", "what they said can still be read");
  assert.equal(shown(chat({ items: [line(1, 3, -1, "Ben")] }).items, "all", () => false)[0]!.gone, false, "in a lobby -1 only means not known");
});

test("marks: a seat's without a match; in one the team's, and never somebody else's", () => {
  const w = world({ teams: [{ id: 0, name: "Sam", colour: 3 }, { id: 2, name: "Sam", colour: 0, yours: true }, { id: 3, name: "C", colour: 1 }], worms: [] });
  const [host, sam, mia, me, gone] = chat({ table: "p", peers: 3, items: [
    { ...line(1, HOST, 0, ""), team: 0 }, { ...line(2, SAM, 1, "Sam"), team: 3 }, { ...line(3, MIA, 2, "Mia"), team: -1 }, { ...line(4, 0, 3, "Jo"), team: 2 }, { ...line(5, 1_000_009, -1, "Al"), team: -1 },
  ] }).items as [any, any, any, any, any];
  assert.deepEqual([host, sam, mia, me, gone].map((i) => markOf(i, null)), [0, 1, 2, 3, -1], "no match: the seats");
  assert.deepEqual([host, sam, mia, me, gone].map((i) => markOf(i, w)), [3, 1, -1, 0, -1], "a match: the teams' colours by id, whatever they are called, and none for who sits out or has gone");
  for (const team of [null, 1, 99, "x"]) {
    assert.equal(markOf({ ...sam, team }, w), -1, `${team}: nobody's, and not the seat's`);
    assert.equal(markOf({ ...me, team }, w), 0, `${team}: the player's own team is known from the state`);
  }
  assert.equal(markOf({ ...me, team: null }, world({ teams: [{ id: 0, colour: 1 }], worms: [] })), -1, "one who looks on has none");
  assert.equal(markOf({ ...me, team: -1 }, w), -1);
  assert.equal(chat({ items: [line(1, SAM, 1, "Sam")] }).items[0]!.team, null, "a PC that does not say");
  assert.deepEqual(shown([sam, mia], "all", () => false, w).map((s) => [s.mark, s.gone]), [[1, false], [-1, false]], "the dashed mark is not \"not here any more\"");
});

test("mutes of a party: for this table, through the pause, and never a Steam friend's", () => {
  const view = (friends: object[] = []) => ({ social: { on: true, mail: null, friends, blocked: [] } }) as unknown as View;
  leaveTable();
  atTable("party-1");
  kept.muted.add(SAM);
  atTable("");
  assert.ok(!isMuted(view(), SAM), "paused: nobody is at this table");
  atTable("party-1");
  assert.ok(isMuted(view(), SAM), "a guest's phone: the same table again");
  atTable("lobby-9");
  assert.ok(!kept.muted.size, "the host's phone, at the lobby's table");
  kept.muted.add(7);
  atTable("party-1");
  assert.deepEqual([...kept.muted], [SAM], "and back: the party's, and not the friend muted in the lobby");
  atTable("lobby-9");
  assert.ok(!kept.muted.size, "a lobby's goes with it, as before");
  atTable("party-2");
  assert.ok(!kept.muted.size, "another party: nobody is muted");
  atTable("party-1");
  kept.muted.delete(SAM);
  atTable("");
  atTable("party-1");
  assert.ok(!kept.muted.size, "unmuted stays unmuted");
  kept.muted.add(SAM);
  leaveTable();
  atTable("party-1");
  assert.ok(!kept.muted.size, "the visit is over: nothing is kept");
  assert.ok(isMuted(view([{ id: 7, mute: true }]), 7), "a friend's Mute counts in a lobby");
  assert.ok(!isMuted(view([{ id: SAM, mute: true }]), SAM), "and never for somebody of a party");
  leaveTable();
});

function rig(guest = true) {
  let events: TransportEvents | null = null;
  const helper = createHelper({ actMs: 5, guest, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const transport = (): Transport => ({ start: (e) => { events = e; queueMicrotask(() => e.up()); }, send: (f) => queueMicrotask(() => helper.receive(f)), wake: () => {}, stop: () => {} });
  const s = new Session({ store: memoryStore(), transport, app: "test", guest, resendMs: 20, helloRetryMs: 50 });
  const link = `https://app.example/#p=${guest ? 2 : 1}&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}${guest ? "&g=1" : ""}`;
  return { helper, s, link };
}
const until = async (what: () => unknown, label: string) => {
  for (let i = 0; i < 400; i++) { if (what()) return; await new Promise((r) => setTimeout(r, 5)); }
  assert.fail(`timed out waiting for ${label}`);
};
let reads = 0;
/** Everything sent so far has been read. */
const read = async (r: ReturnType<typeof rig>) => {
  const n = ++reads;
  r.helper.push({ type: "status", game: "menu", controller: false, message: `read ${n}` });
  await until(() => r.s.view.status?.message === `read ${n}`, "the messages so far");
};
test("a guest's phone: nothing at the door, the party's chat and no other once in, and nothing of it after", async () => {
  const r = rig(), { helper, s } = r;
  const party = { type: "chat", table: "party-1", peers: 2, items: [line(1, HOST, 0, ""), line(2, 7, 1, "Ben"), line(3, 0, 1, "Jo")] };
  await s.start(r.link);
  await until(() => s.view.link === "ready" && s.view.status, "a session");
  helper.push(party);
  await read(r);
  assert.equal(s.view.chat, null, "before the PC has said that they are in");
  helper.push({ type: "guest", seat: 1, waiting: true });
  helper.push(party);
  await read(r);
  assert.equal(s.view.chat, null, "at the door");
  assert.equal(s.say({ line: "tea" }), false);
  helper.push({ type: "guest", seat: 1 });
  helper.push(party);
  await until(() => s.view.chat, "the party's chat");
  assert.deepEqual(s.view.chat!.items.map((i) => i.n), [1, 3], "the number of a Steam friend has no place here");
  helper.push({ type: "social", on: true, mail: null, friends: [], blocked: [] });
  helper.push({ type: "lobby", available: true, state: "hosting", members: [] });
  await read(r);
  assert.ok(!s.view.social && !s.view.lobby, "the rest of the host's is still not taken");

  // Said, and not answered before they are out again: never said later.
  helper.deaf = true;
  assert.ok(s.say({ text: "wait for me" }));
  assert.equal(s.view.talk!.message.table, "party-1");
  helper.push({ type: "guest", seat: 1, over: "no" });
  await until(() => s.view.guest?.over, "the end of the visit");
  assert.deepEqual([s.view.chat, s.view.talk], [null, null]);
  helper.push(party);
  await read(r);
  assert.equal(s.view.chat, null, "nor taken any more");
  helper.deaf = false;
  await new Promise((ok) => setTimeout(ok, 80));   // a few rounds of sending again
  assert.ok(!helper.received.some((m: { type: string }) => m.type === "chat.send"), "nothing goes after the end");
  s.stop();
});

test("the pause: nothing to say at no table, then the same table again; the host hears either chat", async () => {
  const r = rig(), { helper, s } = r;
  const party = { type: "chat", table: "party-1", peers: 1, items: [line(1, HOST, 0, "")] };
  await s.start(r.link);
  await until(() => s.view.link === "ready" && s.view.status, "a session");
  helper.push({ type: "guest", seat: 1 });
  helper.push(party);
  await until(() => s.view.chat?.peers, "the chat");
  helper.push({ type: "chat", table: "", peers: 0, items: [] });
  await until(() => s.view.chat?.peers === 0, "the pause");
  assert.deepEqual([s.view.chat!.items.length, s.say({ line: "tea" })], [0, false]);
  helper.push(party);
  await until(() => s.view.chat?.peers === 1, "the chat again");
  assert.equal(s.view.chat!.items.length, 1);
  s.stop();

  const h = rig(false);
  await h.s.start(h.link);
  await until(() => h.s.view.link === "ready" && h.s.view.status, "the host's session");
  h.helper.push({ type: "chat", table: "lobby", peers: 1, items: [line(1, 7, 1, "Ben")] });
  await until(() => h.s.view.chat?.table === "lobby", "the lobby's chat");
  assert.equal(h.s.view.chat!.items[0]!.name, "Ben");
  h.helper.push({ type: "chat", table: "party-1", peers: 1, items: [line(2, SAM, 1, "Sam")] });
  await until(() => h.s.view.chat?.table === "party-1", "the party's chat");
  assert.equal(unseen(h.s.view.chat!.items, 0, () => false), 1);
  h.s.stop();
});
