// The app: pairing, the secure session over a transport, and the messages of section 4.
// No DOM here, so node --test drives it whole.
import { b64, type Bytes, unb64 } from "../proto/bytes";
import { type ChannelEvent, SecureChannel } from "../proto/channel";
import { generateKeyPair, pairedJoin } from "../proto/crypto";
import { parseLink } from "../proto/link";
import type { Saved, Store } from "./store";
import * as T from "./text";
import type { Transport, TransportProblem } from "./transport";

export type Link = "offline" | "no-pc" | "securing" | "ready";

export interface Problem {
  text: string;
  action: "scan" | "use-here" | "reload" | "none";
}

export interface View {
  loaded: boolean;
  /** There is a PC to talk to: paired, or a code waiting to be confirmed. */
  paired: boolean;
  link: Link;
  problem: Problem | null;
  /** `message`: something the player should do on the PC, in the PC's words. */
  status: { message: string } | null;
}

export interface SessionOptions {
  store: Store;
  transport(room: string, joinToken: string): Transport;
  app: string;
  helloRetryMs?: number;
  /** How long a scanned code may stay unanswered before the app goes back to the PC it was paired with. */
  pendingMs?: number;
}

/** Longer than a code lives on the PC (five minutes): a code still unanswered by then never will be. */
const PENDING_MS = 6 * 60_000;

const EMPTY: View = { loaded: false, paired: false, link: "offline", problem: null, status: null };

export class Session {
  view: View = EMPTY;
  private saved: Saved = {};
  private transport: Transport | null = null;
  private channel: SecureChannel | null = null;
  private listeners = new Set<() => void>();
  private helloTimer: ReturnType<typeof setTimeout> | undefined;
  private pendingTimer: ReturnType<typeof setTimeout> | undefined;
  /** Why a new code was given up, said again when the PC fallen back to answers (its `ready` clears problems). */
  private kept: Problem | null = null;
  private generation = 0;
  /** The join token the current transport was made with. */
  private joinUsed = "";

  constructor(private readonly o: SessionOptions) {}

  subscribe(f: () => void) {
    this.listeners.add(f);
    return () => void this.listeners.delete(f);
  }

  private set(patch: Partial<View>) {
    this.view = { ...this.view, ...patch };
    for (const f of this.listeners) f();
  }

  /** `link` is what the app was opened with, if it was opened from a code. */
  async start(link?: string) {
    this.saved = await this.o.store.load();
    this.set({ loaded: true, paired: !!(this.saved.paired || this.saved.pending) });
    if (link && (await this.pair(link))) return;
    this.connect();
  }

  /** A scanned or pasted code. Returns false (and says why) if it is not one. */
  async pair(text: string): Promise<boolean> {
    const parsed = parseLink(text);
    if (!parsed.ok) {
      this.set({ problem: { text: parsed.why === "newer" ? T.NEWER : T.NOT_A_CODE, action: "scan" } });
      return false;
    }
    this.kept = null;
    this.saved = { ...this.saved, identity: this.saved.identity ?? (await generateKeyPair()), pending: parsed.link, pendingAt: Date.now() };
    await this.o.store.save(this.saved);
    this.set({ ...EMPTY, loaded: true, paired: true });
    this.connect();
    return true;
  }

  /** After "open in another window": take the connection back. */
  useHere() {
    this.set({ problem: null });
    this.connect();
  }

  /** "OK" on a note that leaves the app connected (a new code given up for the PC that works): back to the PC. */
  dismiss() {
    if (this.view.link === "ready" && this.view.problem?.action === "scan") this.set({ problem: null });
  }

  wake() {
    this.transport?.wake();
  }

  stop() {
    this.generation++;
    clearTimeout(this.helloTimer);
    clearTimeout(this.pendingTimer);
    this.transport?.stop();
    this.transport = null;
    this.channel = null;
  }

  private connect() {
    this.stop();
    if (this.saved.pending && this.saved.paired) {
      // A code that no helper answers (its window closed, or it ran out) must not hold the app off the working PC.
      const left = (this.saved.pendingAt ?? 0) + (this.o.pendingMs ?? PENDING_MS) - Date.now();
      if (left <= 0) return void this.giveUpPending({ text: T.EXPIRED, action: "scan" });
      const gen = this.generation;
      this.pendingTimer = setTimeout(() => { if (gen === this.generation) void this.giveUpPending({ text: T.EXPIRED, action: "scan" }); }, left);
    }
    const target = this.saved.pending ?? this.saved.paired;
    const identity = this.saved.identity;
    if (!target || !identity) return;
    const gen = this.generation;
    const current = () => gen === this.generation;
    this.joinUsed = target.j;
    const transport = this.o.transport(target.r, target.j);
    const channel = new SecureChannel({
      identity,
      helperPub: unb64(target.h, 65)!,
      send: (f: Bytes) => { if (current()) transport.send(f); },
      on: (e) => { if (current()) void this.event(e); },
    });
    this.transport = transport;
    this.channel = channel;
    this.set({ link: "offline" });
    transport.start({
      up: () => {
        if (!current()) return;
        if (this.view.problem?.action === "none") this.set({ problem: null });
        this.set({ link: "securing" });
        this.hello(0);
      },
      down: (connected) => {
        if (!current()) return;
        clearTimeout(this.helloTimer);
        channel.reset();
        if (connected && this.view.problem?.text === T.NO_ROOM) this.set({ problem: null });
        this.set({ link: connected ? "no-pc" : "offline" });
      },
      frame: (f) => { if (current()) void channel.receive(f); },
      problem: (code) => { if (current()) this.transportProblem(code); },
    });
  }

  private hello(attempt: number) {
    clearTimeout(this.helloTimer);
    void this.channel?.hello(this.saved.pending ? unb64(this.saved.pending.s, 16)! : undefined);
    const wait = Math.min((this.o.helloRetryMs ?? 6000) * 2 ** attempt, 30_000);
    this.helloTimer = setTimeout(() => this.hello(attempt + 1), wait);
  }

  private transportProblem(code: TransportProblem) {
    // A code's J is let in only until a phone has paired with it: refused, the code was used (or replaced).
    if (code === "bad_token" && this.saved.pending) return void this.giveUpPending({ text: T.EXPIRED, action: "scan" });
    if (code === "bad_token" && this.saved.paired) return void this.refusedJoin();
    this.sayTransportProblem(code);
  }

  /** Refused into the room while paired: after pairing, the PC shuts the code's J out and lets in only this phone's own
   *  (docs/phone-protocol.md section 1). Joined with anything else, switch to it at once. */
  private async refusedJoin() {
    const gen = this.generation;
    const paired = this.saved.paired!;
    let own = "";
    try {
      if (this.saved.identity) own = b64(await pairedJoin(this.saved.identity.privateKey, unb64(paired.h, 65)!));
    } catch { /* no key to make it with: said as unpaired below */ }
    if (gen !== this.generation) return;
    if (!own || own === this.joinUsed) return this.sayTransportProblem("bad_token");
    this.saved = { ...this.saved, paired: { ...paired, j: own } };
    await this.o.store.save(this.saved);
    if (gen === this.generation) this.connect();
  }

  private sayTransportProblem(code: TransportProblem) {
    const problem: Problem =
      code === "replaced" ? { text: T.REPLACED, action: "use-here" }
      : code === "version" ? { text: T.UPDATE_APP, action: "reload" }
      : code === "bad_token" ? { text: T.UNPAIRED, action: "scan" }
      : { text: T.NO_ROOM, action: "none" };
    this.set({ problem, link: "offline" });
  }

  private async event(e: ChannelEvent) {
    if (e.type === "refused") return this.refused(e.code, e.version);
    if (e.type === "ready") {
      clearTimeout(this.helloTimer);
      if (this.saved.pending) {
        clearTimeout(this.pendingTimer);   // the code worked: nothing to give up
        const { s: _used, ...paired } = this.saved.pending;
        this.saved = { identity: this.saved.identity, paired };
        await this.o.store.save(this.saved);
      }
      // Full resync: the PC says again how it is. A new code that was just given up is still said, once.
      const problem = this.kept;
      this.kept = null;
      this.set({ link: "ready", paired: true, problem, status: null });
      void this.channel?.send({ type: "sync", app: this.o.app });
      return;
    }
    this.message(e.message);
  }

  private async refused(code: string, version: number) {
    clearTimeout(this.helloTimer);
    if (code === "version") {
      this.set({ problem: version > 1 ? { text: T.UPDATE_APP, action: "reload" } : { text: T.UPDATE_PC, action: "none" } });
      return;
    }
    const problem: Problem = { text: code === "expired" ? T.EXPIRED : T.UNPAIRED, action: "scan" };
    if (this.saved.pending) return this.giveUpPending(problem);
    // Not forgotten: this reply is not authenticated, so keep trying quietly and offer a new scan.
    this.set({ problem });
    this.helloTimer = setTimeout(() => this.hello(3), 30_000);
  }

  /** The new code failed: fall back to the PC that already works, if any. */
  private async giveUpPending(problem: Problem) {
    if (!this.saved.pending) return;   // confirmed meanwhile
    this.saved = { identity: this.saved.identity, paired: this.saved.paired };
    await this.o.store.save(this.saved);
    this.kept = this.saved.paired ? problem : null;
    if (this.saved.paired) this.connect();
    else this.stop();
    this.set({ problem, paired: !!this.saved.paired });
  }

  private message(m: Record<string, unknown>) {
    if (m.type === "status") this.set({ status: { message: typeof m.message === "string" ? m.message : "" } });
  }
}
