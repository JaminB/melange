// Knocking at the door of a party (protocol section 15, "A link for the whole party"): many phones use one room, which has
// place for one at a time, so a try is short and a newer phone may cut it off. What comes back is a room of this phone's own.
import { type Bytes, unb64 } from "../proto/bytes";
import { SecureChannel } from "../proto/channel";
import type { KeyPair } from "../proto/crypto";
import type { PairingLink } from "../proto/link";
import type { Transport } from "./transport";

export type DoorEnd = { ok: true; room: string; wait: boolean } | { ok: false; why: "full" | "resting" | "no" | "over" | "busy" | "old" | "stopped" };

const TRIES = 6, ANSWER_MS = 5000;

export function knock(o: {
  link: PairingLink; identity: KeyPair; transport(room: string, token: string): Transport;
  on(state: "knocking" | "pc-off"): void; visible(): boolean;
  random?(): number; later?(f: () => void, ms: number): () => void;
}): { done: Promise<DoorEnd>; stop(): void } {
  const random = o.random ?? Math.random;
  const later = o.later ?? ((f, ms) => { const t = setTimeout(f, ms); return () => clearTimeout(t); });
  let tries = 0, client = 0, transport: Transport | null = null, cancel = () => {}, said = "", ended = false;
  let finish!: (end: DoorEnd) => void;
  const done = new Promise<DoorEnd>((ok) => { finish = ok; });
  const say = (state: "knocking" | "pc-off") => { if (state !== said) { said = state; o.on(state); } };

  /** Out of the room. Nothing that this client still hears counts. */
  const leave = () => {
    client++;
    cancel();
    const t = transport;
    transport = null;
    t?.stop();
  };
  const end = (e: DoorEnd) => {
    if (ended) return;
    ended = true;
    leave();
    finish(e);
  };
  const wait = (f: () => void, ms: number) => { cancel(); cancel = later(f, ms); };
  const failed = () => {
    if (tries >= TRIES) return end({ ok: false, why: "busy" });
    leave();
    wait(attempt, 1000 + 2000 * random());
  };
  /** Nobody answers at that PC. Not a try; and not stayed for, which would keep the next one out. */
  const off = () => {
    leave();
    tries = 0;
    say("pc-off");
    wait(look, 10_000 + 10_000 * random());
  };
  const look = () => (o.visible() ? attempt() : wait(look, 1000));

  // A transport and a channel for each try: the relay's client stops for good once it was replaced.
  function attempt() {
    leave();
    const me = client, here = () => !ended && me === client;
    const t = o.transport(o.link.r, o.link.j);
    transport = t;
    const channel = new SecureChannel({
      identity: o.identity,
      helperPub: unb64(o.link.h, 65)!,
      send: (f: Bytes) => { if (here()) t.send(f); },
      on: (e) => {
        // A refusal is not authenticated: at a door it is no answer.
        if (!here() || e.type !== "message" || e.message.type !== "door") return;
        const m = e.message;
        if (m.ok === true && unb64(m.r, 16)) end({ ok: true, room: m.r as string, wait: m.wait !== false });
        else if (m.ok === false && (m.code === "full" || m.code === "no"))
          end({ ok: false, why: m.code === "full" && typeof m.rest === "number" && m.rest > 0 ? "resting" : m.code });
      },
    });
    t.start({
      up: () => {
        if (!here()) return;
        if (tries >= TRIES) return end({ ok: false, why: "busy" });
        tries++;
        say("knocking");
        void channel.hello(unb64(o.link.s, 16)!);
        wait(failed, ANSWER_MS);
      },
      // Off the relay (`connected` false) the transport comes back by itself, and says hello again.
      down: (connected) => {
        if (!here()) return;
        channel.reset();
        cancel();
        if (connected) off();
      },
      frame: (f) => { if (here()) void channel.receive(f); },
      problem: (code) => {
        if (!here()) return;
        if (code === "bad_token") end({ ok: false, why: "over" });
        else if (code === "no_room") off();
        else if (code === "replaced") failed();
        else end({ ok: false, why: "old" });   // the relay speaks a newer version: this app has to be updated
      },
    });
  }
  say("knocking");
  attempt();
  return { done, stop: () => end({ ok: false, why: "stopped" }) };
}
