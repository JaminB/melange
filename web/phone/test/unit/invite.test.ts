// Invites on the phone (protocol section 11): what is sealed, which invites are live, and Join held until the PC answers.
import { test } from "node:test";
import assert from "node:assert/strict";
import { Inbox, type Stored, toTell } from "../../src/app/inbox";
import { cancelledLately, liveInvites, type Mail, open, seal } from "../../src/app/invite";
import { memoryValue } from "../../src/app/kv";
import { lobby, social } from "../../src/app/messages";
import { b64 } from "../../src/proto/bytes";

const raw = new Uint8Array(32).fill(7);
const key = () => crypto.subtle.importKey("raw", raw, "AES-GCM", false, ["encrypt", "decrypt"]);
const PC = {
  type: "social", on: true, mail: { box: "mine".padEnd(22, "x"), owner: "o".repeat(43) },
  friends: [{ id: 1, name: "Anna", online: true, inGame: true, mute: false, hash: "h-anna", box: "anna".padEnd(22, "x"), send: "s".repeat(22), key: b64(raw) }],
};

/** The relay's mailbox, as far as the phone can tell. */
function relay() {
  const r = {
    now: 1_000_000,
    items: [] as { id: string; from: string; at: number; exp: number; data: string }[],
    posts: [] as { url: string; data: string }[],
    puts: [] as string[],
    fetch: (async (url: string, init: RequestInit) => {
      if (init.method === "GET") return new Response(JSON.stringify({ now: r.now, items: r.items }));
      if (init.method === "PUT") r.puts.push(String(init.body));
      if (init.method === "POST") r.posts.push({ url, data: JSON.parse(String(init.body)).data });
      return new Response("{}");
    }) as unknown as typeof fetch,
    async add(id: string, payload: object, from = "h-anna", ttl = 300_000) {
      r.items.push({ id, from, at: r.now, exp: r.now + ttl, data: await seal(await key(), PC.friends[0].box, PC.mail.box, payload) });
    },
  };
  return r;
}

const invite = (inv: string) => ({ t: "invite", inv, lobby: "L1", players: 1, max: 4 });

test("an item opens only for the pair it was sealed for, in that direction", async () => {
  const k = await key();
  const data = await seal(k, "a", "b", { t: "invite" });
  assert.equal((await open(k, "a", "b", data))?.t, "invite");
  assert.equal(await open(k, "b", "a", data), null, "not turned round");
  assert.equal(await open(k, "a", "c", data), null, "not moved");
  assert.equal(await open(k, "a", "b", "short"), null);
});

test("live invites: a friend's, unexpired, not cancelled, named from this phone's own records", async () => {
  const r = relay();
  const mail: Mail = { url: "http://relay", box: PC.mail.box, owner: PC.mail.owner, friends: [{ ...PC.friends[0], key: await key() }] };
  await r.add("i1", { ...invite("a"), name: "Somebody Else" });
  await r.add("i2", invite("b"));
  await r.add("i3", { t: "cancel", inv: "b" });
  await r.add("i4", invite("c"), "h-stranger");
  await r.add("i5", invite("d"), "h-anna", -1);
  const live = await liveInvites(mail, { now: r.now, items: r.items });
  assert.deepEqual(live.map((i) => [i.inv, i.name, i.item]), [["a", "Anna", "i1"]]);
});

test("a muted friend's invite is there, and never told", async () => {
  const r = relay();
  const mail: Mail = { url: "http://relay", box: PC.mail.box, owner: PC.mail.owner, friends: [{ ...PC.friends[0], mute: true, key: await key() }] };
  await r.add("i1", invite("a"));
  await r.add("i2", { t: "cancel", inv: "z" });
  const live = await liveInvites(mail, { now: r.now, items: r.items });
  assert.deepEqual(live.map((i) => [i.inv, i.mute]), [["a", true]], "shown in the app");
  assert.equal(toTell(live, { done: [], told: [] }), undefined, "a push about something else does not tell it");
  assert.equal(await cancelledLately(mail, { now: r.now, items: r.items }), false, "nor its taking back");
  const unmuted = await liveInvites({ ...mail, friends: [{ ...mail.friends[0]!, mute: false }] }, { now: r.now, items: r.items });
  assert.equal(toTell(unmuted, { done: [], told: [] })?.inv, "a");
  assert.equal(toTell(unmuted, { done: [], told: ["1:a"] }), undefined, "told once");
});

test("the inbox: join is kept until the PC answers, decline tells the friend, off forgets", async () => {
  const r = relay();
  const store = memoryValue<Stored>();
  let now = 0;
  const inbox = new Inbox({ store, url: "http://relay", fetch: r.fetch, now: () => now });
  await inbox.update(social(PC));
  await inbox.setPush("https://fcm.googleapis.com/x");
  assert.match(r.puts.at(-1)!, /fcm\.googleapis/);
  await r.add("i1", invite("a"));
  await inbox.refresh();
  assert.equal(inbox.view.invites.length, 1);
  assert.deepEqual(store.value!.told, ["1:a"], "seen in the app: the service worker need not ring");
  assert.equal(await inbox.join("1:a"), "i1");
  // The app is closed and opened again: the invite is still waiting for the PC.
  const again = new Inbox({ store, url: "http://relay", fetch: r.fetch, now: () => now });
  assert.equal(await again.pending(), "i1");
  await again.refresh();
  await again.pcOff("1:a");
  assert.equal(r.posts.length, 1);
  await again.settled();
  assert.equal(again.view.invites.length, 0);
  assert.equal(await again.pending(), null);
  await r.add("i2", invite("b"));
  await again.refresh();
  await again.decline("1:b");
  assert.equal(r.posts.length, 2);
  assert.equal(again.view.invites.length, 0);
  await again.update(social({ type: "social", on: false, friends: [] }));
  assert.equal(store.value, undefined);
  now += 1;
});

test("the inbox and the service worker write the same record: neither loses the other's", async () => {
  const r = relay();
  const store = memoryValue<Stored>();
  const inbox = new Inbox({ store, url: "http://relay", fetch: r.fetch, now: () => 0 });
  await inbox.update(social(PC));
  await r.add("i1", invite("a"));
  await inbox.refresh();
  assert.equal(inbox.view.invites.length, 1);
  // "No thanks" on the notification, while the app runs in the background.
  await store.save({ ...store.value!, done: [...store.value!.done, "1:a"] });
  await inbox.refresh();
  assert.equal(inbox.view.invites.length, 0, "declined there: not offered here again");
  await r.add("i2", invite("b"));
  await inbox.refresh();
  assert.equal(await inbox.join("1:b"), "i2");
  assert.deepEqual(store.value!.done, ["1:a"], "the app's own writes keep it");
  // The PC is busy: the invite stays, and Join can be tapped again; it is not "done".
  await inbox.released();
  assert.equal(inbox.view.joining, null);
  assert.equal(inbox.view.invites.length, 1);
  assert.deepEqual(store.value!.done, ["1:a"]);
});

test("'that invite is over' only for a cancel, not for a friend's answer", async () => {
  const r = relay();
  const mail: Mail = { url: "http://relay", box: PC.mail.box, owner: PC.mail.owner, friends: [{ ...PC.friends[0], key: await key() }] };
  await r.add("i1", { t: "reply", inv: "x", r: "joined" });
  assert.equal(await cancelledLately(mail, { now: r.now, items: r.items }), false);
  await r.add("i2", { t: "cancel", inv: "a" });
  assert.equal(await cancelledLately(mail, { now: r.now, items: r.items }), true);
  assert.equal(await cancelledLately(mail, { now: r.now + 120_000, items: r.items }), false, "only lately");
});

test("malformed social and lobby messages are made harmless", () => {
  assert.deepEqual(social({ friends: [{ name: 3 }, null], blocked: "no" }), { on: false, mail: null, friends: [], blocked: [] });
  assert.equal(lobby({ state: "nonsense" }), null);
  assert.deepEqual(lobby({ state: "none", members: 4 })?.members, []);
});

test("names are text a friend chose: no controls or bidi overrides, at most 64 characters", () => {
  const s = social({ friends: [{ id: 1, name: "Bob\u202e\u0007 yalp ot stnaw\u2066" }, { id: 2, name: "\u202e " }], blocked: [{ id: 3, name: "x".repeat(80) }] });
  assert.deepEqual(s.friends.map((f) => f.name), ["Bob yalp ot stnaw", "A friend"]);
  assert.equal(s.blocked[0].name, "x".repeat(64));
  assert.deepEqual(lobby({ state: "joined", members: [{ name: "\u2067Eve\u0000" }, { name: 5 }] })?.members.map((m) => m.name), ["Eve", "Player"]);
});
