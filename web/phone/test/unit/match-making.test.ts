// The two ways to play together, under the screens (protocol sections 11 and 15): what the PC says of the door and the table,
// what the session sends, the cards that are dealt, and the yes to a lobby's link that waits for the PC.
import { test } from "node:test";
import assert from "node:assert/strict";
import { type Card, cardWords, dealCards } from "../../src/app/deal";
import { dropLobby, followLobby, keepLobby, keptLobby, LOBBY_WAIT_MS, lobbyHref } from "../../src/app/lobbyLink";
import * as M from "../../src/app/messages";
import { qrRows } from "../../src/app/qr";
import { Session, type SessionOptions } from "../../src/app/session";
import { share } from "../../src/app/share";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

Object.defineProperty(globalThis, "location", { configurable: true, value: { origin: "https://app.example", pathname: "/" } });   // where the app is open
const QR = Array.from({ length: 21 }, (_, i) => (i % 2 ? "01".repeat(11).slice(0, 21) : "1".repeat(21)));
const pc = { identity: R.keypair(), secret: R.random(16) };
const linkOf = (p: 1 | 2 | 3, helper: { identity: { pub: Buffer }; secret: Buffer } = pc) =>
  `https://app.example/#p=${p}&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}${p > 1 ? "&g=1" : ""}`;
const LOBBY = "109775241234567890", lobbyLink = `https://app.example/#p=4&l=${LOBBY}`;
const pause = (ms: number) => new Promise((r) => setTimeout(r, ms));

async function until(f: () => unknown, what: string, ms = 3000) {
  const end = Date.now() + ms;
  while (!f()) {
    if (Date.now() > end) throw new Error(`timed out: ${what}`);
    await pause(2);
  }
}

const memory = new Map<string, string>();
Object.defineProperty(globalThis, "localStorage", { configurable: true, value: {
  getItem: (k: string) => memory.get(k) ?? null, setItem: (k: string, v: string) => void memory.set(k, v), removeItem: (k: string) => void memory.delete(k),
} });

// ---------------------------------------------------------------- the messages

test("seats: the door, who is at it, and only links of the right kind", () => {
  const door = { link: linkOf(3), qr: QR, msLeft: 43_000_000, knocks: [{ seat: 7, name: " Robin\u202e ", label: "Robin", online: true }, { seat: 7 }, { seat: 8 }, { seat: "x" }, { seat: 9 }, { seat: 10 }] };
  const s = (party: unknown, doors = true) => M.seats({ can: true, doors, list: [{ seat: 1, name: "Sam", online: true, ready: true, wish: 2 }, { seat: 2, wish: 3 }], party }, 5)!;
  assert.deepEqual(s(door).list.map((g) => [g.ready, g.wish]), [[true, 2], [false, -1]]);
  assert.deepEqual(s(door).party, { link: door.link, qr: qrRows(door.link), msLeft: 43_000_000, at: 5, closed: "", rest: 0, knocks: [
    { seat: 7, name: "Robin", label: "Robin", online: true, said: "Robin" }, { seat: 8, name: "", label: "", online: false, said: "" }, { seat: 9, name: "", label: "", online: false, said: "" }] });
  assert.equal(s({ ...door, msLeft: 1e12 }).party!.msLeft, 12 * 3_600_000);
  for (const link of [linkOf(1), linkOf(2), lobbyLink, "https://x/", "javascript:1"]) assert.equal(s({ ...door, link }).party, null, link);
  assert.equal(s(door, false).party, null, "a PC that does not say it knows doors");
  assert.deepEqual([s({ closed: "tries" }).party!.closed, s({ closed: "time" }).party!.link, s({ closed: "x" }).party, s(undefined).party], ["tries", "", null, null]);
  assert.equal(M.seats({ can: true, doors: true, list: [], code: { link: linkOf(3), qr: QR, msLeft: 5000 } }, 0)!.code, null, "a door's link is not a one-phone code");
  const g = M.guest({ seat: 3, waiting: true, over: "no" })!;
  assert.deepEqual([g.waiting, g.over, M.guest({ seat: 3, over: "x" })!.over], [true, "no", ""]);
});

test("the table and the lobby's link, checked and cleaned", () => {
  const raw = { people: [{ label: "", host: true, online: true, plays: true, wish: -1 }, { label: "Sam\u202e\n", you: true, online: true, ready: true, plays: true, wish: 0 }], max: 4, n: 3,
    deal: [{ map: "Green hills", mode: "", worms: 4, opponents: 0 }, { map: 7, mode: "Crate rush", worms: 99, opponents: -4 }], pick: 1, state: "open", party: { link: linkOf(3), qr: QR } };
  const t = M.table(raw)!;
  assert.deepEqual(t.people[1], { label: "Sam", host: false, you: true, online: true, ready: true, plays: true, wish: 0 });
  assert.deepEqual(t.deal, [{ map: "Green hills", mode: "", worms: 4, opponents: 0 }, { map: "", mode: "Crate rush", worms: 8, opponents: 0 }]);
  assert.deepEqual([t.pick, t.starting, t.match, t.party!.link], [1, false, null, raw.party.link]);
  assert.equal(M.table({ ...raw, party: { link: linkOf(2), qr: QR } })!.party, null);
  assert.equal(M.table({ ...raw, pick: 2 })!.pick, -1);
  assert.equal(M.table({ ...raw, match: raw.deal[0] })!.match, null, "only while it starts");
  assert.equal(M.table({ ...raw, state: "starting", match: raw.deal[0] })!.match!.map, "Green hills");
  assert.equal(M.table({ people: [] }), null);
  const l = (link: string) => M.lobby({ state: "hosting", host: true, links: true, link: { link, qr: QR } })!;
  assert.deepEqual([l(lobbyLink).links, l(lobbyLink).link], [true, { link: lobbyLink, qr: qrRows(lobbyLink) }]);
  assert.equal(l(linkOf(3)).link, null);
  assert.equal(M.lobby({ state: "none" })!.links, false);
});

// ---------------------------------------------------------------- the session

function rig(more: Partial<SessionOptions> = {}) {
  let events: TransportEvents | null = null;
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const store = memoryStore(), rooms: string[] = [], relay = { revoked: false };
  const session = new Session({
    store, app: "test", resendMs: 20, helloRetryMs: 50,
    transport: (room): Transport => ({
      start: (e) => { rooms.push(room); events = e; queueMicrotask(() => (relay.revoked ? e.problem("bad_token") : e.up())); },
      send: (f) => queueMicrotask(() => helper.receive(f)), wake: () => {}, stop: () => {},
    }),
    ...more,
  });
  const got = (type: string) => helper.received.filter((m: { type: string }) => m.type === type);
  return { helper, session, store, rooms, relay, got, events: () => events! };
}
/** A guest's phone, in at its PC. */
async function guestRig(more: Partial<SessionOptions> = {}) {
  const r = rig({ guest: true, ...more });
  await r.session.start(linkOf(2, r.helper));
  await until(() => r.session.view.link === "ready" && r.store.value.paired, "in");
  return r;
}
const seatsWith = (more: object = {}) => ({ type: "seats", doors: true, can: true, max: 3, list: [], ...more });
const CARDS: Card[] = [{ map: "a", mode: "", worms: 4, opponents: 0, skill: 3 }, { map: "", mode: "x", worms: 2, opponents: 1, skill: 3 }];

test("owner: the door has an answer of its own; a PC without doors is sent nothing", async () => {
  const { helper, session: s, got } = rig();
  await s.start(linkOf(1, helper));
  await until(() => s.view.status, "the PC");
  helper.push({ type: "seats", can: true, max: 3, list: [] });
  await until(() => s.view.seats, "an older PC's seats");
  assert.deepEqual([s.seatDoor(true), s.deal({ cards: CARDS, pick: 0, out: [] }), s.seatAdmit(7), s.view.doorAsk], [false, false, false, null]);
  helper.push(seatsWith());
  await until(() => s.view.seats?.doors, "doors");
  assert.ok(s.seatDoor(true) && s.seatInvite());
  await until(() => got("seat.door").length && got("seat.invite").length, "both");
  assert.equal(got("seat.door")[0].open, true);
  helper.push({ type: "ack", re: got("seat.door")[0].id, ok: false, code: "old_game", message: "" });
  await until(() => s.view.doorAsk?.ok === false, "the door's answer");
  assert.equal(s.view.doorAsk!.text, T.seatText("old_game"));
  assert.equal(s.view.seatAsk!.ok, null, "the code's is still to come");
  helper.push(seatsWith({ party: { link: linkOf(3), qr: QR, msLeft: 5000, knocks: [{ seat: 7, name: "Robin", online: true }] } }));
  await until(() => s.view.seats?.party, "open");
  assert.equal(s.view.doorAsk, null, "old news");
  assert.equal(s.view.seatIn, null, "somebody at the door is not in");
  assert.equal(s.seatAdmit(8), false);
  assert.ok(s.seatAdmit(7, 2));
  await until(() => got("seat.admit").length, "let in");
  assert.deepEqual([got("seat.admit")[0].seat, got("seat.admit")[0].instead], [7, 2]);
  assert.ok(s.seatRemove(7), "or sent away");
  s.stop();
});

test("owner: the deal goes without the computer's strength, and again after a reconnect or once the PC knows its maps", async () => {
  const { helper, session: s, got, events } = rig();
  await s.start(linkOf(1, helper));
  await until(() => s.view.status, "the PC");
  helper.push(seatsWith());
  await until(() => s.view.seats, "seats");
  assert.ok(s.deal({ cards: CARDS, pick: 1, out: [4] }));
  await until(() => got("table.deal").length >= 2, "said again until it is answered");
  const first = got("table.deal")[0];
  assert.deepEqual([first.cards, first.pick, first.out], [[{ map: "a", mode: "", worms: 4, opponents: 0 }, { map: "", mode: "x", worms: 2, opponents: 1 }], 1, [4]]);
  assert.ok(got("table.deal").every((m: { id: string }) => m.id === first.id), "the same one");
  const ack = (code: string) => helper.push({ type: "ack", re: got("table.deal").at(-1).id, ok: code === "ok", code, message: "" });
  ack("no_game");
  await pause(60);
  const count = got("table.deal").length;
  await pause(60);
  assert.equal(got("table.deal").length, count, "answered");
  helper.push({ type: "local.options", modes: [], maps: [{ id: "a", title: "A" }] });
  await until(() => got("table.deal").length > count, "with the maps");
  ack("ok");
  await pause(60);
  const before = got("table.deal").length;
  events().down(true);
  events().up();
  await until(() => s.view.link === "ready" && s.view.status && !s.view.seats, "back");
  helper.push(seatsWith());
  await until(() => got("table.deal").length > before, "dealt again");
  assert.deepEqual(got("table.deal").at(-1).cards, first.cards);
  s.stop();
});

test("guest: the table, a wish for these cards only, ready; nothing of it at the door", async () => {
  const { helper, session: s, got } = await guestRig();
  const table = (n: number) => ({ type: "table", people: [{ host: true, online: true, plays: true }, { label: "Sam", you: true, online: true, plays: true }], max: 4, n, deal: [{ map: "A", worms: 4 }, { map: "", worms: 2 }], pick: -1, state: "open" });
  helper.push({ type: "guest", seat: 7, waiting: true });
  helper.push(table(3));
  await until(() => s.view.guest?.waiting, "at the door");
  await pause(10);
  assert.equal(s.view.table, null);
  assert.deepEqual([s.wish(0), s.setReady(true)], [false, false]);
  helper.push({ type: "guest", seat: 7 });
  helper.push(table(3));
  await until(() => s.view.table, "the table");
  assert.deepEqual([s.wish(2), s.wish(-2), s.wish(0.5)], [false, false, false]);
  assert.ok(s.wish(1) && s.setReady(true));
  await until(() => got("seat.wish").length && got("seat.ready").length, "both");
  assert.deepEqual([got("seat.wish")[0].card, got("seat.wish")[0].n, got("seat.ready")[0].ready], [1, 3, true]);
  helper.push(table(4));
  await until(() => s.view.table?.n === 4, "other cards");
  await pause(10);
  const n = got("seat.wish").length;
  await pause(60);
  assert.equal(got("seat.wish").length, n, "a wish for the last ones is not said again");
  assert.equal(s.view.seatAsk, null, "quiet");
  s.stop();
});

test("guest: why the room is gone, as far as it is known", async () => {
  const said = async (over: string | null) => {
    const r = await guestRig();
    if (over !== null) {
      r.helper.push({ type: "guest", seat: 7, waiting: true, ...(over ? { over } : {}) });
      await until(() => r.session.view.guest, "told");
    }
    r.relay.revoked = true;
    r.events().problem("bad_token");   // it joins with its own J once more, and that is refused too
    await until(() => r.session.view.problem, "a problem");
    const { problem } = r.session.view;
    r.session.stop();
    return [problem!.action, problem!.text];
  };
  assert.deepEqual(await said("no"), ["gone", T.DOOR.no]);
  assert.deepEqual(await said("closed"), ["gone", T.DOOR.over]);
  assert.deepEqual(await said(""), ["gone", T.DOOR.away]);
  assert.deepEqual(await said(null), ["gone", T.GUEST_GONE]);
});

test("guest: that it was waiting is kept until it hears that it was let in", async () => {
  const r = await guestRig();
  r.session.stop();
  const store = memoryStore({ ...r.store.value, waiting: true });
  const s = rig({ guest: true, store, transport: (): Transport => ({ start: (e) => queueMicrotask(() => e.problem("bad_token")), send: () => {}, wake: () => {}, stop: () => {} }) }).session;
  await s.start();
  await until(() => s.view.problem, "refused");
  assert.equal(s.view.problem!.text, T.DOOR.away);
  s.stop();
  let events: TransportEvents | null = null;
  const again = new Session({ store, app: "t", guest: true, resendMs: 20, helloRetryMs: 50,
    transport: (): Transport => ({ start: (e) => { events = e; queueMicrotask(() => e.up()); }, send: (f) => queueMicrotask(() => r.helper.receive(f)), wake: () => {}, stop: () => {} }) });
  const pass = r.events();
  pass.frame = (f) => events?.frame(f);   // the same PC, now talking to this one
  await again.start();
  await until(() => again.view.link === "ready", "in again");
  r.helper.push({ type: "guest", seat: 7 });
  await until(() => store.value.waiting === undefined, "let in");
  assert.ok(store.value.paired && store.value.identity);
  again.stop();
});

test("a party's link is knocked with, not paired with; where this phone is in already, its own room comes first", async () => {
  const doors: string[] = [], r = await guestRig({ door: (l) => void doors.push(l) });
  const same = linkOf(3, r.helper), room = r.store.value.paired!.r;
  assert.equal(await r.session.pair(same), true, "in already");
  assert.equal(await r.session.pair(linkOf(3)), false);
  assert.equal(doors.length, 1);
  assert.equal(r.store.value.pending, undefined);
  r.session.stop();
  // Opened again with the party's link: the seat first, however long the PC is away; the door once that seat is refused.
  const later: string[] = [], rooms: string[] = [];
  let events: TransportEvents | null = null;
  const s = new Session({ store: memoryStore(r.store.value), app: "t", guest: true, door: (l) => void later.push(l), spareMs: 20,
    transport: (x): Transport => ({ start: (e) => { rooms.push(x); events = e; queueMicrotask(() => e.down(true)); }, send: () => {}, wake: () => {}, stop: () => {} }) });
  await s.start(same);
  await pause(60);
  assert.deepEqual([rooms, later], [[room], []], "the PC is off: that is no refusal");
  events!.problem("bad_token");
  await until(() => rooms.length === 2, "its own J");
  events!.problem("bad_token");
  await until(() => later.length, "the door");
  assert.deepEqual(later, [same]);
  s.stop();
  // In the phone's own app both kinds go to where they belong.
  const routed: string[] = [], o = rig({ reroute: (l) => void routed.push(l) });
  await o.session.start(linkOf(1, o.helper));
  await until(() => o.session.view.status, "the own PC");
  assert.deepEqual([await o.session.pair(same), await o.session.pair(lobbyLink)], [false, false]);
  assert.deepEqual(routed, [same, lobbyLink]);
  assert.equal(o.session.view.problem, null);
  o.session.stop();
});

// ---------------------------------------------------------------- a link to a lobby

test("a kept yes to a lobby lasts ten minutes by this phone's clock", (t) => {
  t.mock.timers.enable({ apis: ["Date"], now: 1_000_000_000 });
  keepLobby(LOBBY);
  t.mock.timers.tick(LOBBY_WAIT_MS - 1);
  assert.equal(keptLobby(), LOBBY);
  t.mock.timers.tick(1);
  assert.equal(keptLobby(), null);
  assert.equal(memory.size, 0, "and is deleted");
  keepLobby(LOBBY);
  t.mock.timers.setTime(900_000_000);
  assert.equal(keptLobby(), null, "a clock that was put back");
  keepLobby("12x");
  assert.equal(keptLobby(), null);
  memory.set("melange.lobby-link", "{oops");
  assert.equal(keptLobby(), null);
  keepLobby(LOBBY);
  dropLobby();
  assert.equal(keptLobby(), null);
  assert.equal(lobbyHref(LOBBY, "https://app.example/"), lobbyLink);
  memory.clear();
});

test("a kept yes goes to the PC once it can join by a link, and is done with when it is answered", async () => {
  const { helper, session: s, got } = rig();
  keepLobby(LOBBY);
  followLobby(s);
  await s.start(linkOf(1, helper));
  await until(() => s.view.status, "the PC");
  helper.push({ type: "lobby", state: "none" });
  await until(() => s.view.lobby, "a PC without links");
  assert.equal(s.lobbyJoin(LOBBY), false);
  assert.equal(keptLobby(), LOBBY, "still waiting");
  helper.push({ type: "lobby", state: "none", links: true });
  await until(() => got("lobby.join").length, "sent");
  assert.equal(got("lobby.join")[0].lobby, LOBBY);
  helper.push({ type: "ack", re: got("lobby.join")[0].id, ok: false, code: "duplicate", message: "" });
  await until(() => s.view.asks.at(-1)?.ok === true, "there already is as good as joined");
  assert.equal(keptLobby(), null);
  helper.push({ type: "lobby", state: "joined", links: true });
  await until(() => s.view.lobby?.state === "joined", "the lobby");
  assert.equal(new Set(got("lobby.join").map((m: { id: string }) => m.id)).size, 1, "asked once");
  s.stop();
  for (const [code, text] of [["in_match", T.friendsText("in_match")], ["no_lobby", T.JOIN_OLD], ["what", T.JOIN_FAILED]] as const) assert.equal(T.joinText(code), text);
});

// ---------------------------------------------------------------- dealing

const OPTIONS: M.LocalOptions = { ready: true, code: "", left: [], wormsMax: 8, wormsTotal: 16, modes: [{ id: "std", title: "Standard", blurb: "" }, { id: "rush", title: "Crate rush", blurb: "" }],
  maps: Array.from({ length: 9 }, (_, i) => ({ id: `m${i}`, title: `Map ${i}`, mod: false })) };
/** The same numbers every time. */
const dice = (seed: number) => () => { seed = (seed * 1103515245 + 12345) % 2147483648; return seed / 2147483648; };

test("dealing: three different cards of what the PC has, within its limits, for any number of people", () => {
  for (let seed = 1; seed <= 300; seed++) for (const guests of [0, 1, 2, 3]) {
    const o = seed % 3 ? OPTIONS : { ...OPTIONS, wormsMax: 1 + (seed % 5), wormsTotal: 4 + (seed % 13) }, random = dice(seed);
    const first = dealCards(o, guests, [], random), second = dealCards(o, guests, first, random);
    for (const cards of [first, second]) {
      assert.equal(cards.length, 3);
      assert.equal(new Set(cards.map((c) => JSON.stringify(c))).size, 3, "no card twice");
      assert.equal(cards[0]!.mode, "", "the standard kind first");
      assert.equal(cards[2]!.map, "", "a surprise map last");
      for (const c of cards) {
        const teams = guests + 1 + c.opponents;
        assert.ok(c.map === "" || o.maps.some((m) => m.id === c.map), c.map);
        assert.ok(c.mode === "" || o.modes.some((m) => m.id === c.mode), c.mode);
        assert.ok(teams >= 2 && teams <= 4 && c.worms >= 1 && c.worms <= o.wormsMax && teams * c.worms <= o.wormsTotal, JSON.stringify([c, guests, o.wormsMax, o.wormsTotal]));
      }
    }
    const maps = first.map((c) => c.map).filter(Boolean);
    assert.ok(!second.some((c) => c.map && maps.includes(c.map)), "other maps than the last time");
  }
});

test("dealing with little or nothing to choose from, and the words for a card", () => {
  for (const guests of [0, 1, 2, 3]) for (const o of [null, { ...OPTIONS, maps: [], modes: [] }]) {
    const cards = dealCards(o, guests);
    assert.equal(cards.length, 1);
    assert.deepEqual([cards[0]!.map, cards[0]!.mode], ["", ""]);
    assert.ok((guests + 1 + cards[0]!.opponents) * cards[0]!.worms <= 16 && guests + 1 + cards[0]!.opponents >= 2);
  }
  const one = { ...OPTIONS, maps: OPTIONS.maps.slice(0, 1), modes: OPTIONS.modes.slice(0, 1) };
  for (const r of [() => 0, () => 0.999999, Math.random]) for (const c of dealCards(one, 3, dealCards(one, 3), r)) assert.ok(["", "m0"].includes(c.map) && c.mode === "" && c.opponents === 0);
  assert.deepEqual(cardWords({ map: "m2", mode: "rush", worms: 4, opponents: 1, skill: 2 }, OPTIONS), { map: "Map 2", mode: "Crate rush", worms: 4, opponents: 1 });
  assert.deepEqual(cardWords({ map: "gone", mode: "std", worms: 4, opponents: 0, skill: 2 }, OPTIONS), { map: "", mode: "", worms: 4, opponents: 0 });
  assert.equal(cardWords(dealCards(null, 1)[0]!, null).map, "");
  assert.equal(T.matchWords({ worms: 1, opponents: 2 }), "1 worm each · 2 computer teams");
  assert.equal(T.matchWords({ worms: 4, opponents: 0 }), "4 worms each · just us");
  assert.deepEqual([T.whoPlays([], 1), T.whoPlays(["Sam"], 1), T.whoPlays(["Sam", "Mia"], 0)], ["Just you, against 1 computer team.", "You and Sam, and 1 computer team.", "You, Sam and Mia, just us."]);
});

// ---------------------------------------------------------------- words and links

test("the words a guest is told never speak of their PC", () => {
  const all = (v: unknown): string[] => (typeof v === "string" ? [v] : typeof v === "function" ? [String((v as (s: string) => string)("Sam"))] : v && typeof v === "object" ? Object.values(v).flatMap(all) : []);
  for (const s of [...all(T.DOOR), ...all(T.TABLE), ...all(T.START)]) assert.doesNotMatch(s, /your PC|Connect phone/i, s);
});

test("sharing: the phone's sheet with the link apart from the words, or the clipboard with both", async () => {
  const given: unknown[] = [];
  const as = (nav: object) => Object.defineProperty(globalThis, "navigator", { configurable: true, value: nav });
  const was = Object.getOwnPropertyDescriptor(globalThis, "navigator")!;
  const clipboard = { writeText: async (t: string) => void given.push(t) };
  const fails = (name: string) => async () => { throw Object.assign(new Error(name), { name }); };
  try {
    as({ share: async (d: unknown) => void given.push(d), clipboard });
    assert.equal(await share("Come:", "https://x/#1"), "sent");
    as({ share: fails("AbortError"), clipboard });
    assert.equal(await share("Come:", "https://x/#1"), "closed");
    as({ share: fails("NotAllowedError"), clipboard });
    assert.equal(await share("Come:", "https://x/#1"), "copied");
    as({ clipboard: { writeText: fails("NotAllowedError") } });
    assert.equal(await share("Come:", "https://x/#1"), "failed");
    as({ share: async (d: unknown) => void given.push(d) });
    assert.equal(await share("Please?", ""), "sent");
    assert.deepEqual(given, [{ text: "Come:", url: "https://x/#1" }, "Come: https://x/#1", { text: "Please?" }]);
  } finally { Object.defineProperty(globalThis, "navigator", was); }
});
