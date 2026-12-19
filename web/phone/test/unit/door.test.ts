// The links of a party and of a lobby, and knocking at a party's door with its retries (protocol sections 11 and 15).
import { test } from "node:test";
import assert from "node:assert/strict";
import { type DoorEnd, knock } from "../../src/app/door";
import type { Transport, TransportEvents } from "../../src/app/transport";
import { sideFor } from "../../src/app/visit";
import type { Bytes } from "../../src/proto/bytes";
import { generateKeyPair } from "../../src/proto/crypto";
import { parseLink } from "../../src/proto/link";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const pc = { identity: R.keypair(), secret: R.random(16) };
const linkOf = (p: 1 | 2 | 3, helper: { identity: { pub: Buffer }; secret: Buffer } = pc) =>
  `https://app.example/#p=${p}&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}${p > 1 ? "&g=1" : ""}`;
const LOBBY = "109775241234567890";

async function until(f: () => unknown, what: string, ms = 3000) {
  const end = Date.now() + ms;
  while (!f()) {
    if (Date.now() > end) throw new Error(`timed out: ${what}`);
    await new Promise((r) => setTimeout(r, 2));
  }
}

test("links: the door's, the lobby's, the old kinds and junk", () => {
  const kind = (l: string) => { const p = parseLink(l); return p.ok ? [p.guest, p.door] : p.why; };
  assert.deepEqual(kind(linkOf(1)), [false, false]);
  assert.deepEqual(kind(linkOf(2)), [true, false]);
  assert.deepEqual(kind(linkOf(3)), [true, true]);
  assert.deepEqual(parseLink(` https://app.example/#p=4&l=${LOBBY}\n`), { ok: false, why: "lobby", lobby: LOBBY });
  for (const l of ["1", "1".repeat(20)]) assert.equal(kind(`https://x/#p=4&l=${l}`), "lobby");
  for (const l of ["", "1".repeat(21), "12a", "-1", "%201", "1 2", "0x1"]) assert.equal(kind(`https://x/#p=4&l=${l}`), "not-a-code", l);
  assert.equal(kind("https://x/#p=4"), "not-a-code");
  for (const p of ["5", "12", "x"]) assert.equal(kind(linkOf(2).replace("#p=2", `#p=${p}`)), "newer", p);
  for (const bad of ["", "https://x/", "#p=3&g=1", linkOf(3).replace(/&r=[^&]+/, "&r=abc"), linkOf(3).replace(/&s=[^&]+/, ""), linkOf(3).replace(/&h=./, "&h=A")])
    assert.equal(kind(bad), "not-a-code", bad);
});

test("which side a link opens: a lobby's is the own PC's, also in a tab and on a visit", () => {
  for (const tab of [true, false]) for (const visit of [true, false]) for (const stay of [true, false])
    assert.equal(sideFor({ code: "lobby", join: false, stay, visit, tab }), "own");
  assert.equal(sideFor({ code: "guest", join: false, stay: true, visit: false, tab: true }), "visit");
  assert.equal(sideFor({ code: "own", join: false, stay: false, visit: true, tab: true }), "install");
});

/** What each try meets. An object: the door's word; "silent": none. */
type Try = object | "silent" | "replaced" | "pc-off" | "no_room" | "bad_token" | "version" | "offline" | "refuse";
/** The door's room with time turned by hand: `ring` sets off the next timer. */
async function doorRig(plan: Try[], { visible = () => true, random = () => 0.5 } = {}) {
  const identity = await generateKeyPair(), states: string[] = [], timers: { f: () => void; ms: number }[] = [], devices: string[] = [];
  let inside = 0, most = 0, made = 0, last: TransportEvents | null = null;
  const parsed = parseLink(linkOf(3));
  if (!parsed.ok) throw new Error("no link");
  const visitor = knock({
    link: parsed.link, identity, visible, random,
    on: (s) => void states.push(s),
    later: (f, ms) => { const t = { f, ms }; timers.push(t); return () => { const i = timers.indexOf(t); if (i >= 0) timers.splice(i, 1); }; },
    transport: (room, token): Transport => {
      assert.deepEqual([room, token], [parsed.link.r, parsed.link.j]);
      const now = plan[made++] ?? "silent";
      let here = true, e!: TransportEvents;
      const frame = (f: Buffer) => queueMicrotask(() => { if (here) e.frame(new Uint8Array(f) as Bytes); });
      const helper = createHelper({ send: frame, door: true, identity: pc.identity });
      pc.secret.copy(helper.secret);
      helper.onKnock = (device: string, say: (a: object) => void) => { devices.push(device); if (typeof now === "object") say(now); };
      return {
        start: (events) => {
          last = e = events;
          most = Math.max(most, ++inside);
          queueMicrotask(() => {
            if (now === "pc-off") return e.down(true);
            if (now === "offline") return e.down(false);
            if (now === "no_room" || now === "bad_token" || now === "version") { e.down(false); return e.problem(now); }
            e.up();
            if (now === "replaced") e.problem("replaced");
          });
        },
        send: (f) => { if (now === "refuse") frame(R.helloFrame({ v: 1, error: "expired" })); else queueMicrotask(() => helper.receive(f)); },
        wake: () => {},
        stop: () => { if (here) inside--; here = false; },
      };
    },
  });
  let end: DoorEnd | null = null;
  void visitor.done.then((v) => { end = v; });
  const ring = async () => { await until(() => timers.length, "a timer"); const t = timers.shift()!; t.f(); await new Promise((r) => setTimeout(r, 10)); return t.ms; };
  return { visitor, states, timers, devices, identity, ring, end: () => end, made: () => made, inside: () => inside, most: () => most, events: () => last! };
}
const ROOM = R.b64(R.random(16)), IN = { ok: true, r: ROOM, wait: true };

test("door: to wait, or straight in; the room is left before that is told", async () => {
  for (const wait of [true, false]) {
    const d = await doorRig([{ ...IN, wait }]);
    await until(() => d.end(), "an answer");
    assert.deepEqual(d.end(), { ok: true, room: ROOM, wait });
    assert.equal(d.inside(), 0);
    assert.equal(d.timers.length, 0, "nothing left to ring");
    assert.deepEqual(d.states, ["knocking"]);
    assert.deepEqual(d.devices, [R.b64(Buffer.from(d.identity.publicRaw))], "with the key it visits with");
  }
  for (const code of ["full", "no"]) {
    const d = await doorRig([{ ok: false, code }]);
    await until(() => d.end(), code);
    assert.deepEqual(d.end(), { ok: false, why: code });
  }
  const d = await doorRig([{ ok: false, code: "full", rest: 540 }]);
  await until(() => d.end(), "resting");
  assert.deepEqual(d.end(), { ok: false, why: "resting" }, "a door that rests is not a full party");
});

test("door: replaced, it tries again after 1 to 3 s with a new client, and stops after six", async () => {
  const d = await doorRig(Array(9).fill("replaced"), { random: () => 0 });
  for (let i = 0; i < 5; i++) assert.equal(await d.ring(), 1000);
  await until(() => d.end(), "the end");
  assert.deepEqual(d.end(), { ok: false, why: "busy" });
  assert.equal(d.made(), 6);
  assert.equal(d.most(), 1, "never two at once");
  assert.equal(d.timers.length, 0);
  const late = await doorRig(["replaced", "replaced", IN], { random: () => 0.999 });
  const ms = await late.ring();
  assert.ok(ms > 2900 && ms < 3000, String(ms));
  await late.ring();
  await until(() => late.end(), "in at last");
  assert.deepEqual(late.end(), { ok: true, room: ROOM, wait: true });
});

test("door: the knock that closes it gets no answer, and the next try finds it over", async () => {
  const d = await doorRig(["silent", "bad_token"]);
  assert.equal(await d.ring(), 5000);
  assert.equal(await d.ring(), 2000);
  await until(() => d.end(), "the end");
  assert.deepEqual(d.end(), { ok: false, why: "over" });
});

test("door: a relay that wants a newer app is no busy door", async () => {
  const d = await doorRig(["version"]);
  await until(() => d.end(), "the end");
  assert.deepEqual(d.end(), { ok: false, why: "old" });
  assert.equal(d.made(), 1, "no second try");
  assert.equal(d.timers.length, 0);
});

test("door: no answer in 5 s is a try; an unsigned refusal, and an answer that makes no sense, are no answers", async () => {
  const d = await doorRig(["silent", "refuse", { ok: true, r: "short" }, { ok: false, code: "what" }, "silent", "silent"]);
  for (let i = 0; i < 6; i++) {
    assert.equal(await d.ring(), 5000, `try ${i + 1}`);
    if (i === 5) break;
    assert.equal(d.end(), null);
    assert.equal(await d.ring(), 2000);
  }
  await until(() => d.end(), "the end");
  assert.deepEqual(d.end(), { ok: false, why: "busy" });
  assert.equal(new Set(d.devices).size, 1, "the same phone every time");
});

test("door: the PC off is no try; it leaves and looks again, only while the page is on the screen", async () => {
  let visible = true;
  const d = await doorRig([...Array(8).fill("pc-off"), "no_room", IN], { visible: () => visible });
  for (let i = 0; i < 8; i++) {
    await until(() => d.timers.length, "the next look");
    assert.equal(d.inside(), 0, "it does not stay in the room");
    assert.equal(await d.ring(), 15_000);
  }
  assert.deepEqual(d.states, ["knocking", "pc-off"]);
  visible = false;
  const made = d.made();
  assert.equal(await d.ring(), 15_000);
  for (let i = 0; i < 3; i++) assert.equal(await d.ring(), 1000);
  assert.equal(d.made(), made, "nothing while it is hidden");
  visible = true;
  await d.ring();
  await until(() => d.end(), "in");
  assert.deepEqual(d.end(), { ok: true, room: ROOM, wait: true });
  assert.deepEqual(d.states, ["knocking", "pc-off", "knocking"]);
});

test("door: over, stopped, and the phone itself offline", async () => {
  const over = await doorRig(["bad_token"]);
  await until(() => over.end(), "over");
  assert.deepEqual(over.end(), { ok: false, why: "over" });
  const stopped = await doorRig(["silent"]);
  await until(() => stopped.devices.length, "a knock");
  stopped.visitor.stop();
  await until(() => stopped.end(), "stopped");
  assert.deepEqual(stopped.end(), { ok: false, why: "stopped" });
  assert.equal(stopped.inside(), 0);
  stopped.events().up();   // a late word from the relay
  assert.equal(stopped.timers.length, 0);
  const offline = await doorRig(["offline"]);
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(offline.end(), null);
  assert.equal(offline.inside(), 1, "the transport comes back by itself");
  offline.visitor.stop();
});
