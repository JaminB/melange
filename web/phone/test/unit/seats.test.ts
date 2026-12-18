// Several phones at one PC (protocol section 15) as the app sees it: what the PC says is checked, a guest's link never
// reaches the phone's own pairing, the match fits the people, and one phone learns nothing of another's turn.
import { test } from "node:test";
import assert from "node:assert/strict";
import { forgetVisitNotes, keptAs, setVisiting } from "../../src/app/keep";
import { choose, DEFAULTS, fit, keepPlays, opponentChoices, picksWords, playersOf, seatWords, setPlays, sizes } from "../../src/app/localPicks";
import { MatchLog } from "../../src/app/match";
import * as M from "../../src/app/messages";
import { Session, type SessionOptions } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import { sideFor } from "../../src/app/visit";
import type { Bytes } from "../../src/proto/bytes";
import { parseLink } from "../../src/proto/link";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const QR = Array.from({ length: 21 }, (_, i) => (i % 2 ? "01".repeat(11).slice(0, 21) : "1".repeat(21)));
const linkOf = (helper: { identity: { pub: Buffer }; secret: Buffer }, guest = true) =>
  `https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}${guest ? "&g=1" : ""}`;
const other = { identity: R.keypair(), secret: R.random(16) };

test("links: only g=1 is a guest's", () => {
  const guest = parseLink(linkOf(other)), own = parseLink(linkOf(other, false));
  assert.ok(guest.ok && guest.guest);
  assert.ok(own.ok && !own.guest);
  const odd = parseLink(`${linkOf(other, false)}&g=2`);
  assert.ok(odd.ok && !odd.guest);
});

test("seats: checked and cleaned; a code that is not a guest's link is never shown", () => {
  const link = linkOf(other), code = { link, qr: QR, msLeft: 300_000 };
  for (const bad of [{}, { can: true }, { can: "yes", list: [] }, { can: true, list: "x" }]) assert.equal(M.seats(bad, 0), null, JSON.stringify(bad));
  const s = M.seats({ can: true, max: 99, code, list: [{ seat: 1, name: " Sam\u202e\n ", online: true, playing: 1 }, { seat: 1, name: "twice" }, { seat: "2" }, { seat: -1 }, null, { seat: 2, name: "A".repeat(40) }] }, 5)!;
  assert.deepEqual(s.list, [{ seat: 1, name: "Sam", online: true, playing: false }, { seat: 2, name: "A".repeat(16), online: false, playing: false }]);
  assert.equal(s.max, 3);
  assert.deepEqual(s.code, { link, qr: QR, msLeft: 300_000, at: 5 });
  const only = (c: object) => M.seats({ can: true, list: [], code: { ...code, ...c } }, 0)!.code;
  for (const bad of [{ link: linkOf(other, false) }, { link: `javascript:alert(1)#${link.split("#")[1]}` }, { link: "https://x.example/" }, { link: 5 }, { msLeft: 0 }, { msLeft: "x" }]) assert.equal(only(bad), null, JSON.stringify(bad));
  for (const qr of [null, QR.slice(1), [...QR.slice(1), "2".repeat(21)], Array(23).fill("1".repeat(23)), Array(500).fill("1".repeat(500))]) assert.deepEqual(only({ qr })!.qr, [], "no code to draw, but still a link");
  assert.equal(M.guest({}), null);
  assert.deepEqual(M.guest({ seat: 2, name: 7, playing: "x" }), { seat: 2, name: "", playing: false, match: false });
});

test("the match fits the people: two to four teams, and playing alone is as before", () => {
  assert.deepEqual([0, 1, 2, 3].map(opponentChoices), [[1, 2, 3], [0, 1, 2], [0, 1], [0]]);
  for (const guests of [0, 1, 2, 3]) for (const party of [0, 1, 2, 3, 9, -1]) {
    const teams = fit({ party, opponents: party }, null, guests).opponents + guests + 1;
    assert.ok(teams >= 2 && teams <= 4, `${guests} guests, ${party} asked`);
  }
  assert.deepEqual(sizes(2, null, 2), [1, 2, 3, 4]);
  assert.deepEqual(sizes(0, null, 2), [1, 2, 3, 4, 6, 8]);
  assert.equal(fit({ worms: 8, party: 2 }, null, 1).worms, 4);
  // Three people's limits do not become the choices for playing alone.
  let kept = choose({ ...DEFAULTS, opponents: 3 }, { skill: 3 }, null, 3);
  assert.deepEqual(fit(kept, null), { ...DEFAULTS, opponents: 3, skill: 3 });
  kept = choose(kept, { opponents: 1 }, null, 2);
  assert.equal(fit(kept, null, 2).opponents, 1);
  assert.equal(fit(kept, null).opponents, 3);
  kept = choose(kept, { opponents: 2 }, null, 0);
  assert.equal(fit(kept, null, 2).opponents, 1, "and the other way round");
  assert.equal(picksWords(fit(null, null, 1), null, ["Sam"]), "You and Sam · just us · 4 worms each · surprise map");
  assert.equal(picksWords(fit({ party: 1 }, null, 2), null, ["Sam", "Mia"]), "You, Sam and Mia · 1 opponent, medium · 4 worms each · surprise map");
});

test("who plays: everybody connected, unless unticked; nobody on a PC that cannot", () => {
  const list = [{ seat: 1, name: "Sam", online: true, playing: false }, { seat: 2, name: "", online: false, playing: false }, { seat: 4, name: "Mia", online: true, playing: false }];
  const seats = { can: true, max: 3, list, code: null };
  assert.deepEqual(playersOf(seats).map((s) => s.seat), [1, 4]);
  setPlays(1, false);
  assert.deepEqual(playersOf(seats).map((s) => s.seat), [4]);
  keepPlays(list);
  assert.deepEqual(playersOf(seats).map((s) => s.seat), [4], "still sits out");
  keepPlays(list.slice(1));
  assert.deepEqual(playersOf(seats).map((s) => s.seat), [1, 4], "a new player with an old one's number plays");
  assert.deepEqual(playersOf({ ...seats, can: false }), []);
  assert.deepEqual(playersOf(null), []);
  assert.equal(seatWords(list[1]!, list), "Player 3");
});

test("which side opens", () => {
  const base = { code: null, join: false, stay: false, visit: false, tab: false } as const;
  assert.equal(sideFor(base), "own");
  assert.equal(sideFor({ ...base, visit: true }), "visit");
  assert.equal(sideFor({ ...base, visit: true, stay: true }), "own", "back to my own PC");
  assert.equal(sideFor({ ...base, visit: true, join: true }), "own", "a friend's invite");
  assert.equal(sideFor({ ...base, visit: true, code: "own" }), "own");
  assert.equal(sideFor({ ...base, stay: true, code: "guest" }), "visit");
  assert.equal(sideFor({ ...base, tab: true }), "install");
  assert.equal(sideFor({ ...base, tab: true, visit: true, code: "own" }), "install", "the owner's code is kept for the installed app");
  assert.equal(sideFor({ ...base, tab: true, code: "guest" }), "visit");
  assert.equal(sideFor({ ...base, tab: true, visit: true }), "visit");
});

test("a visit's notes have names of their own and go with it", () => {
  const store = new Map<string, string>([["melange.team", "Mine"]]);
  const fake = new Proxy({} as Storage, {
    get: (_, k) => ({ removeItem: (x: string) => store.delete(x) } as Record<string, unknown>)[k as string],
    ownKeys: () => [...store.keys()], getOwnPropertyDescriptor: () => ({ enumerable: true, configurable: true }),
  });
  const was = Object.getOwnPropertyDescriptor(globalThis, "localStorage");
  Object.defineProperty(globalThis, "localStorage", { configurable: true, value: fake });
  try {
    setVisiting(true);
    store.set(keptAs("melange.team"), "Theirs");
    setVisiting(false);
    assert.equal(store.get(keptAs("melange.team")), "Mine");
    forgetVisitNotes();
    assert.deepEqual([...store], [["melange.team", "Mine"]]);
  } finally {
    setVisiting(false);
    if (was) Object.defineProperty(globalThis, "localStorage", was); else delete (globalThis as { localStorage?: unknown }).localStorage;
  }
});

test("the turn after somebody else's is never given their name", () => {
  const log = new MatchLog();
  const world = (active: number) => ({ teams: ["Me", "Sam", "Mia"].map((name, i) => ({ id: i, name, colour: i, yours: i === 0 })), water: 0, wind: null,
    worms: [0, 1, 2].map((i) => ({ id: i, team: i, name: `w${i}`, x: 0, y: 0, z: 0, hp: 100, active: i === active })) });
  const at = (n: number, active: number, now: number) => log.update({ status: { game: "match", controller: true, message: "" }, turn: { turn: `1:${n}`, phase: "waiting", yours: false, msLeft: 0, at: 0 },
    world: world(active), things: [], booms: [], options: null, order: null } as never, now).current;
  assert.equal(at(1, 1, 0), "1");
  assert.equal(at(2, 1, 5000), null, "Sam's worm is still marked for a moment");
  assert.equal(at(2, 2, 5200), "2");
  assert.equal(at(3, 2, 9000), null);
  assert.equal(at(3, 2, 11_000), "2", "marked for good: it is their turn again");
});

const until = async (what: () => unknown, label: string) => {
  for (let i = 0; i < 600; i++) {
    if (what()) return;
    await new Promise((r) => setTimeout(r, 5));
  }
  assert.fail(`timed out waiting for ${label}`);
};

function rig(more: Partial<SessionOptions> = {}) {
  let events: TransportEvents | null = null;
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const store = memoryStore(), rooms: string[] = [];
  const session = new Session({
    store, app: "test", resendMs: 20, helloRetryMs: 50,
    transport: (room): Transport => ({
      start: (e) => { rooms.push(room); events = e; queueMicrotask(() => e.up()); },
      send: (f) => queueMicrotask(() => helper.receive(f)), wake: () => {}, stop: () => {},
    }),
    ...more,
  });
  const got = (type: string) => helper.received.filter((m: { type: string }) => m.type === type);
  return { helper, session, store, rooms, got, events: () => events! };
}

test("owner: invite, somebody comes in, start with them, remove; nothing without `seats`", async () => {
  const { helper, session: s, got } = rig();
  await s.start(linkOf(helper, false));
  await until(() => s.view.link === "ready" && s.view.status, "a synced session");
  assert.equal(s.view.seats, null);
  assert.equal(s.seatInvite(), false);
  assert.equal(s.seatCancel(), false);
  helper.push({ type: "seats", can: true, max: 3, list: [{ seat: 1, name: "Sam", online: true }] });
  await until(() => s.view.seats, "seats");
  assert.equal(s.view.seatIn, null, "who was there already is no news");
  assert.ok(s.seatInvite());
  await until(() => got("seat.invite").length >= 2, "re-sends");
  helper.push({ type: "ack", re: got("seat.invite")[0].id, ok: false, code: "full", message: "" });
  await until(() => s.view.seatAsk?.ok === false, "the refusal");
  assert.equal(s.view.seatAsk!.text, T.seatText("full"));
  helper.push({ type: "seats", can: true, max: 3, list: [{ seat: 1, name: "Sam", online: true }, { seat: 2, name: "", online: true }] });
  await until(() => s.view.seatIn === 2, "the newcomer");
  assert.equal(s.view.seatAsk, null, "the refusal is old news");
  s.seatSeen();
  assert.equal(s.view.seatIn, null);
  helper.push({ type: "local", available: true, state: "menu", match: "" });
  await until(() => s.view.local, "local");
  assert.ok(s.localStart(fit({ party: 0 }, null, 2), "", [1, 2]));
  await until(() => got("local.start").length, "the start");
  assert.deepEqual(got("local.start")[0].guests, [1, 2]);
  assert.equal(got("local.start")[0].opponents, 0);
  assert.equal(s.seatRemove(9), false, "only one on the list");
  assert.ok(s.seatRemove(2));
  await until(() => got("seat.remove").length, "the removal");
  assert.equal(got("seat.remove")[0].seat, 2);
  s.stop();
});

test("a guest's link is never taken for the phone's own PC, nor the other way round", async () => {
  const routed: string[] = [], { helper, session: s, store, rooms } = rig({ reroute: (l) => void routed.push(l) });
  await s.start(linkOf(helper, false));
  await until(() => s.view.status, "the own PC");
  const before = JSON.stringify(store.value.paired), link = linkOf(other);
  assert.equal(await s.pair(link), false);
  assert.deepEqual(routed, [link]);
  assert.equal(JSON.stringify(store.value.paired), before);
  assert.equal(store.value.pending, undefined);
  assert.equal(rooms.length, 1);
  s.stop();
});

test("guest: the owner's things are not taken in, a name goes, and another's puzzle and level are not shown", async () => {
  const { helper, session: s, got } = rig({ guest: true });
  await s.start(linkOf(helper));
  await until(() => s.view.status, "a synced session");
  assert.equal(s.giveName("Sam"), false, "not before the PC says who this is");
  helper.push({ type: "guest", seat: 1, name: "", playing: false, match: true });
  for (const m of [{ type: "game", state: "running", rev: 1, canRestart: true }, { type: "local", available: true, state: "menu" }, { type: "social", on: true }, { type: "seats", can: true, list: [] },
    { type: "lobby", state: "hosting" }, { type: "chat", table: "t", peers: 1, items: [] }, { type: "ai", can: "ok" }, { type: "presets", can: "ok" }]) helper.push(m);
  helper.push({ type: "turn", turn: "1:2", phase: "ordering", yours: false, msLeft: 90_000 });
  helper.push({ type: "puzzle", turn: "1:2", puzzle: "x", fen: "8/8/8/8/8/8/8/8 w - - 0 1", moves: ["e2e4"], msLeft: 1000 });
  helper.push({ type: "graded", turn: "1:2", level: 5 });
  helper.push({ type: "guest", seat: 1, name: "", playing: true, match: true });
  await until(() => s.view.guest?.playing, "the last of them");
  const v = s.view;
  assert.deepEqual([v.game, v.local, v.social, v.seats, v.lobby, v.chat, v.ai, v.presets], Array(8).fill(null));
  assert.equal(v.puzzle, null);
  assert.equal(v.graded, null);
  assert.equal(s.giveName("  "), false);
  assert.ok(s.giveName("  Samantha the Great of York "));
  await until(() => got("seat.name").length, "the name");
  assert.equal(got("seat.name")[0].name, "Samantha the Gre");
  assert.equal(s.localStart(DEFAULTS), false);
  assert.equal(s.seatInvite(), false);
  s.stop();
});

test("guest: removed is said so; a used code too, in a guest's words", async () => {
  const { helper, session: s, events } = rig({ guest: true });
  await s.start(linkOf(helper));
  await until(() => s.view.status, "a synced session");
  for (let i = 0; i < 2 && s.view.problem?.action !== "gone"; i++) {   // the link's J first, then the phone's own
    events().problem("bad_token");
    await new Promise((r) => setTimeout(r, 60));
  }
  assert.deepEqual(s.view.problem, { text: T.GUEST_GONE, action: "gone" });
  s.stop();
  const used = rig({ guest: true });
  await used.session.start(linkOf(other));   // the PC does not know this code
  used.events().problem("bad_token");
  await until(() => used.session.view.problem, "the note");
  assert.equal(used.session.view.problem!.text, T.GUEST_EXPIRED);
  assert.equal(used.session.view.paired, false);
  used.session.stop();
});

test("guest: scanning a second code at the PC they are at takes no second seat; once removed it does", async () => {
  const { helper, session: s, store, rooms } = rig({ guest: true });
  await s.start(linkOf(helper));
  await until(() => s.view.status, "in");
  const room = store.value.paired!.r;
  assert.equal(await s.pair(linkOf(helper)), true);
  assert.equal(rooms.length, 1, "still the first one");
  s.stop();
  const again = rig({ guest: true, store, spareMs: 40, transport: (r): Transport => ({ start: () => void seen.push(r), send: () => {}, wake: () => {}, stop: () => {} }) });
  const seen: string[] = [], link = linkOf(helper);
  await again.session.start(link);
  assert.deepEqual(seen, [room], "the seat it has is tried first");
  await until(() => seen.length === 2, "then the new code");
  const p = parseLink(link);
  assert.equal(seen[1], p.ok && p.link.r);
  again.session.stop();
});

test("guest: leaving waits for the PC, but not for ever", async () => {
  const { helper, session: s, got } = rig({ guest: true });
  await s.start(linkOf(helper));
  await until(() => s.view.status, "in");
  const told = s.leaveSeat(5000);
  await until(() => got("seat.leave").length, "the leave");
  helper.push({ type: "ack", re: got("seat.leave")[0].id, ok: true, code: "ok", message: "" });
  await told;
  await s.leaveSeat(30);   // unanswered
  s.stop();
});
