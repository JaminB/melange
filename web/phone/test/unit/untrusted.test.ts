// What a PC or a guest supplies, and what this phone does not take from them: where a link leads, what its picture says, a
// name's hidden characters, and the address to ring at (protocol sections 11 and 15).
import { test } from "node:test";
import assert from "node:assert/strict";
import jsQR from "jsqr";
import { keepLobby, keptLobby } from "../../src/app/lobbyLink";
import * as M from "../../src/app/messages";
import { Session, type SessionOptions } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
import { parseLink } from "../../src/proto/link";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

Object.defineProperty(globalThis, "location", { configurable: true, value: { origin: "https://app.example", pathname: "/play/" } });   // where the app is open
const memory = new Map<string, string>();
Object.defineProperty(globalThis, "localStorage", { configurable: true, value: {
  getItem: (k: string) => memory.get(k) ?? null, setItem: (k: string, v: string) => void memory.set(k, v), removeItem: (k: string) => void memory.delete(k),
} });

const OURS = "https://app.example/play/", LOBBY = "109775241234567890";
const pc = { identity: R.keypair(), secret: R.random(16) };
const fields = (p: 1 | 2 | 3, helper: { identity: { pub: Buffer }; secret: Buffer } = pc) =>
  `#p=${p}&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}${p > 1 ? "&g=1" : ""}`;
const WRONG = Array.from({ length: 21 }, (_, i) => (i % 2 ? "01".repeat(11).slice(0, 21) : "1".repeat(21)));   // a picture of something else
const pause = (ms: number) => new Promise((r) => setTimeout(r, ms));
async function until(f: () => unknown, what: string, ms = 4000) {
  const end = Date.now() + ms;
  while (!f()) {
    if (Date.now() > end) throw new Error(`timed out: ${what}`);
    await pause(2);
  }
}
/** What a camera reads off the rows. */
function read(rows: string[]): string | undefined {
  const px = 4, edge = 4, side = (rows.length + 2 * edge) * px, data = new Uint8ClampedArray(side * side * 4).fill(255);
  for (let y = 0; y < side; y++) for (let x = 0; x < side; x++) {
    if (rows[Math.floor(y / px) - edge]?.[Math.floor(x / px) - edge] === "1") data.fill(0, (y * side + x) * 4, (y * side + x) * 4 + 3);
  }
  return jsQR(data, side, side)?.data;
}

test("a link leads to this app and its picture says the same, whatever the PC sent", () => {
  const door = fields(3), phone = fields(2), lobby = `#p=4&l=${LOBBY}`;
  for (const from of ["https://melange.evil.example/", "http://app.example/play/", "https://app.example/play/?next=https://evil.example", "https://app.example@evil.example/"]) {
    const shown = [
      [M.table({ people: [{ you: true }], party: { link: from + door, qr: WRONG } })!.party, door],   // a guest's
      [M.seats({ can: true, doors: true, list: [], party: { link: from + door, qr: WRONG, msLeft: 5, knocks: [] } }, 0)!.party, door],   // the host's
      [M.seats({ can: true, list: [], code: { link: from + phone, qr: WRONG, msLeft: 5 } }, 0)!.code, phone],
      [M.lobby({ state: "joined", links: true, link: { link: from + lobby, qr: WRONG } })!.link, lobby],
    ] as const;
    for (const [got, hash] of shown) {
      assert.equal(got!.link, OURS + hash, from);
      assert.equal(read(got!.qr), OURS + hash, "the picture");
    }
  }
  const extra = M.table({ people: [{ you: true }], party: { link: `${OURS}${door}&next=https://evil.example`, qr: WRONG } })!.party!;
  assert.equal(extra.link, OURS + door, "only the fields that are known");
});

test("a lobby's id is a plain number of 64 bits, or none", () => {
  const id = (l: string) => { const r = parseLink(`${OURS}#p=4&l=${l}`); return !r.ok && r.why === "lobby" ? r.lobby : null; };
  for (const l of ["1", LOBBY, "9999999999999999999", "18446744073709551615"]) assert.equal(id(l), l);
  const bad = ["18446744073709551616", "18556519314944119506" /* LOBBY + 2^64 */, "99999999999999999999", "0", "00", `0${LOBBY}`, `+${LOBBY}`, "1e5", "0x10", "1 1", "", "\u0661\u0662", "1".repeat(21)];
  for (const l of bad) {
    assert.equal(id(l), null, l);
    assert.equal(M.lobby({ state: "hosting", links: true, link: { link: `${OURS}#p=4&l=${l}`, qr: WRONG } })!.link, null, l);
  }
  keepLobby(LOBBY, 1000);
  const kept = [...memory.entries()].find(([, v]) => v.includes(LOBBY))!;
  assert.ok(keptLobby(1001));
  memory.set(kept[0], kept[1].replace(LOBBY, "18556519314944119506"));
  assert.equal(keptLobby(1001), null, "nor one that was kept");
});

const HIDDEN = [0xad, 0x34f, 0x61c, 0x115f, 0x1160, 0x17b4, 0x17b5, 0x180b, 0x180c, 0x180d, 0x180e, 0x180f, 0x200b, 0x200c, 0x200d, 0x200e, 0x200f, 0x2028, 0x2029, 0x202a, 0x202e, 0x202f,
  0x2060, 0x2064, 0x2066, 0x2069, 0x206f, 0x3164, 0xfeff, 0xffa0, 0xe0001, 0xe0041, 0xe007f].map((c) => String.fromCodePoint(c));

test("names: what cannot be seen is left out, and a name of nothing else is none", () => {
  for (const c of HIDDEN) {
    const at = `U+${c.codePointAt(0)!.toString(16)}`;
    assert.equal(M.words(`${c}Ro${c}bin${c}`, 16), "Robin", at);
    assert.equal(M.words(`${c} ${c}`, 16), "", at);
    assert.equal(M.personName(`Bo${c}b`, "Player"), "Bob", at);
    assert.equal(M.personName(c + c, "Player"), "Player", at);
    assert.equal(M.cleanText(`he${c}llo`), "hello", at);
  }
  const s = M.seats({ can: true, doors: true, list: [{ seat: 1, name: "\u3164", label: "\u200b" }], party: { link: OURS + fields(3), msLeft: 5, knocks: [{ seat: 7, name: "\u2060", label: "\u2060" }] } }, 0)!;
  assert.deepEqual([s.list[0]!.name, s.list[0]!.label, s.party!.knocks[0]!.name, s.party!.knocks[0]!.label], ["", "", "", ""]);
  assert.equal(M.table({ people: [{ label: "S\u200bam", you: true }] })!.people[0]!.label, "Sam");
  // What can be seen stays: letters of any script, and an emoji in one piece.
  for (const name of ["Zo\u00eb", "\u5f20\u4f1f", "\uc218\uc9c4", "\u0645\u0631\u064a\u0645", "\u{1F469}\u200d\u{1F469}\u200d\u{1F467}", "\u2764\ufe0f", "\u{1F44B}\u{1F3FD} Li", "\u{1F3F4}\u200d\u2620\ufe0f", "1\ufe0f\u20e3", "\u{1F1F3}\u{1F1F1}"]) {
    assert.equal(M.words(name, 16), name);
    assert.equal(M.personName(name, "Player"), name);
  }
  assert.equal(M.words("\u{1F469}\u200d\u{1F467}", 2), "\u{1F469}", "cut inside an emoji: no joiner is left hanging");
});

// ---------------------------------------------------------------- the session

function rig(more: Partial<SessionOptions> = {}) {
  let events: TransportEvents | null = null;
  const said: ({ t: string; sub?: { endpoint: string } | null })[] = [];
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const session = new Session({
    store: memoryStore(), app: "test", resendMs: 20, helloRetryMs: 50,
    transport: (): Transport => ({
      start: (e) => { events = e; queueMicrotask(() => { e.joined?.("KEY"); e.up(); }); },
      send: (f) => queueMicrotask(() => helper.receive(f)), control: (m: unknown) => void said.push(m as never), wake: () => {}, stop: () => {},
    } as Transport),
    ...more,
  });
  const pushes = () => said.filter((m) => m.t === "push").map((m) => m.sub?.endpoint ?? null);
  const got = (type: string) => helper.received.filter((m: { type: string }) => m.type === type);
  return { helper, session, pushes, got, events: () => events! };
}
const ME = "https://push.example/me";
const guest = (more: object = {}) => ({ type: "guest", seat: 3, name: "Sam", label: "Sam", playing: false, match: false, ...more });

test("a guest's address to ring at goes to the room only once they are in", async () => {
  const { helper, session: s, pushes, events } = rig({ guest: true });
  await s.start(OURS + fields(2, helper));
  s.setPush(ME);
  await until(() => s.view.status, "the PC");
  s.setPush(ME);
  assert.ok(!pushes().includes(ME), "not before the PC has said what this phone is");
  helper.push(guest({ waiting: true }));
  await until(() => s.view.guest?.waiting, "at the door");
  s.setPush(ME);
  assert.deepEqual(pushes(), [null], "at the door: none, said once");
  helper.push(guest());
  await until(() => s.view.guest && !s.view.guest.waiting, "in");
  helper.push(guest({ playing: true }));
  await until(() => s.view.guest?.playing, "playing");
  assert.deepEqual(pushes(), [null, ME], "in: once");
  events().down?.();
  events().up();
  await until(() => pushes().length > 2 || (s.view.link === "ready" && s.view.guest === null), "joined again");
  await pause(20);
  assert.deepEqual(pushes(), [null, ME], "joined again: the PC has to say it again");
  helper.push(guest());
  await until(() => pushes().length === 3, "in again");
  assert.equal(pushes()[2], ME);
  await s.leaveSeat();
  assert.equal(pushes().at(-1), null, "left");
  s.stop();
});

test("refused, or the door closed: the room has no address", async () => {
  for (const over of ["no", "closed", "later"]) {
    const { helper, session: s, pushes } = rig({ guest: true });
    await s.start(OURS + fields(2, helper));
    await until(() => s.view.status, "the PC");
    s.setPush(ME);
    helper.push(guest({ waiting: true }));
    helper.push(guest({ waiting: true, over }));
    await until(() => s.view.guest?.over, over);
    s.setPush(ME);
    assert.deepEqual(pushes(), [null], over);
    s.stop();
  }
});

test("owner: the name that was on the screen goes with the yes; a door that rests says for how long", async () => {
  const { helper, session: s, got } = rig();
  await s.start(OURS + fields(1, helper));
  await until(() => s.view.status, "the PC");
  const seats = (party: object) => ({ type: "seats", doors: true, can: true, max: 3, list: [], party: { link: OURS + fields(3), msLeft: 5000, knocks: [{ seat: 7, name: "Ro\u200bbin", label: "Ro\u200bbin", online: true }, { seat: 8, name: "", label: "", online: true }], ...party } });
  helper.push(seats({ rest: 41.2 }));
  await until(() => s.view.seats?.party, "open");
  assert.equal(s.view.seats!.party!.rest, 42);
  const label = async (f: () => boolean) => { const n = got("seat.admit").length; assert.ok(f()); await until(() => got("seat.admit").length > n, "sent"); const m = got("seat.admit").at(-1); helper.push({ type: "ack", re: m.id, ok: false, code: "changed", message: "" }); await until(() => s.view.seatAsk?.ok === false, "answered"); return m; };
  assert.equal((await label(() => s.seatAdmit(7, undefined, "Robin"))).label, "Ro\u200bbin", "as the PC wrote it, which is what it compares with");
  assert.equal(s.view.seatAsk!.text, T.seatText("changed"));
  assert.notEqual(T.seatText("changed"), T.seatText("no_such_code"));
  assert.equal((await label(() => s.seatAdmit(7, undefined, "Bob"))).label, "Bob", "another name than the one there now: the PC refuses it");
  const m = await label(() => s.seatAdmit(8, 2));
  assert.deepEqual([m.label, m.instead], ["", 2]);
  for (const [rest, want] of [[undefined, 0], [-3, 0], ["9", 0], [1e9, 3600]] as const) assert.equal(M.seats(seats({ rest }) as never, 0)!.party!.rest, want);
  assert.match(T.PARTY.resting, /one-phone code still works/);
  s.stop();
});

test("a place at the door given to others is not a refusal", () => {
  assert.equal(M.guest({ seat: 3, waiting: true, over: "later" })!.over, "later");
  for (const text of [T.DOOR.later, T.DOOR.away]) assert.ok(/knock once more/.test(text) && !/didn't let you in/.test(text));
});
