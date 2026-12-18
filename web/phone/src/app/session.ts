// The app: pairing, the secure session over a transport, the messages of section 4, resync and command re-sending.
// No DOM here, so node --test drives it whole.
import { b64, type Bytes, unb64 } from "../proto/bytes";
import { type ChannelEvent, SecureChannel } from "../proto/channel";
import { generateKeyPair, pairedJoin } from "../proto/crypto";
import { type Arm, armOf, arsenal, IconBook, type Kept } from "./arsenal";
import { parseLink } from "../proto/link";
import type { Peer, Signal } from "./direct";
import { TALK_TEXT } from "./chat";
import { memoryValue, type Value } from "./kv";
import type { Card } from "./deal";
import { keepParty, keepPlays, type Player, seatWords, unmiss } from "./localPicks";
import * as M from "./messages";
import type { Saved, Store } from "./store";
import { type Terrain, terrain } from "./terrain";
import { bestWords } from "./chess";
import * as T from "./text";
import type { Transport, TransportProblem } from "./transport";
import { visible } from "./visible";

export type Link = "offline" | "no-pc" | "securing" | "ready";

export interface Problem {
  text: string;
  /** "gone": a guest whose seat is no more (protocol section 15). */
  action: "scan" | "use-here" | "reload" | "gone" | "none";
}

export interface Command {
  id: string;
  message: Record<string, unknown>;
  /** null until the PC answers. */
  ok: boolean | null;
  text: string;
  /** The ack's code, once there is one. */
  code?: string;
  /** When it was first sent, by `now()`, for what is re-sent only for a while. */
  sent?: number;
  /** An order for "next": the turn of this phone's own that it was given to, once that turn has started. */
  for?: string;
  /** Of an answered `ai.*`: what the PC showed then (`aiState`). */
  at?: string;
}
/** What the PC shows of section 13, less the steps of a job. */
const aiState = (a: M.Ai | null) => JSON.stringify(a && [a.can, a.job?.n, a.item?.id, a.item?.rev, a.item?.status, a.said, a.error]);

/** A command of section 13: its card says how it went, not the lobby's. */
export const isAi = (c: Command) => String(c.message.type).startsWith("ai.");
/** What the PC shows of the saved matches. */
const presetsState = (p: M.Presets | null) => JSON.stringify(p && [p.can, p.list.map((x) => [x.id, x.ok]), p.used?.id, p.used?.rev, p.used?.undo]);
/** A command about the saved matches: its card says how it went. */
export const isPresets = (c: Command) => String(c.message.type).startsWith("presets.");
/** About the lobby's rules (section 13), not the lobby itself. */
export const isRules = (c: Command) => isAi(c) || isPresets(c);
/** What the PC showed when a command of these was answered. */
const shownAt = (c: Command, v: { ai: M.Ai | null; presets: M.Presets | null }) => (isAi(c) ? { at: aiState(v.ai) } : isPresets(c) ? { at: presetsState(v.presets) } : {});

export interface View {
  loaded: boolean;
  /** There is a PC to talk to: paired, or a code waiting to be confirmed. */
  paired: boolean;
  link: Link;
  /** What carries the app messages. The player sees no difference; tests do. */
  path: "relay" | "direct";
  /** Live video of the game window (section 9), only ever over the direct path; `on`: the PC says it is sending. */
  video: { stream: MediaStream; on: boolean; why?: string } | null;
  /** The PC says it can send video (`status.video`), whether or not there is a direct connection for it yet. */
  videoPc: boolean;
  problem: Problem | null;
  /** `message`: something the player should do on the PC, in the PC's words. */
  status: { game: M.Game; controller: boolean; message: string } | null;
  world: M.World | null;
  things: M.Thing[];
  /** The relay can send "your turn" notifications: subscribe with this. */
  pushKey: string | null;
  /** The latest explosions; old ones are dropped as new ones come. */
  booms: M.Boom[];
  /** The land, once the PC has mapped it. */
  terrain: Terrain | null;
  turn: M.Turn | null;
  options: M.Options | null;
  puzzle: M.Puzzle | null;
  graded: M.Graded | null;
  /** The best move of this phone's last graded puzzle, kept for the postcard of that turn (gone with the result). */
  reveal: (M.Graded & { best: string; gave: number; words: string }) | null;
  /** A warm-up (protocol section 7): practice with no match. null when none was asked for. */
  warm: Warm | null;
  result: M.Result | null;
  order: Command | null;
  answer: Command | null;
  /** The game on the PC; null until the PC says, or for good with a PC that cannot start it. */
  game: M.Power | null;
  /** `about`, once refused or unanswered: the `game` rev the refusal is about. A later one makes it old news. */
  power: (Command & { sent: number; about?: number }) | null;
  /** Playing with friends (section 11); null until the PC says. */
  social: M.Social | null;
  lobby: M.Lobby | null;
  /** The latest lobby or friend commands, newest last. */
  asks: Command[];
  /** "Join" of an invite: kept, and re-sent, until the PC answers. */
  join: Command | null;
  /** Table talk at this table, as the PC holds it (memory only); null until the PC says. */
  chat: M.Chat | null;
  /** The last thing this player said, until the PC answers. */
  talk: Command | null;
  /** Setting up the lobby with AI (section 13), for the host; null for nothing to show. */
  ai: M.Ai | null;
  /** The host's saved matches (section 13), for the host; null for nothing to show. */
  presets: M.Presets | null;
  /** Playing a local match (section 14); null: nothing of it is shown. */
  local: M.Local | null;
  /** What this PC can play, as it told last. */
  localOptions: M.LocalOptions | null;
  /** The latest start or end of a local match. */
  localAsk: Command | null;
  /** Several phones at this PC (section 15), for the owner's phone; null: nothing of it is shown. */
  seats: M.Seats | null;
  /** Said to a guest's phone only: it shows a guest's screens. */
  guest: M.Guest | null;
  /** The latest `seat.*` command, but for the door's. */
  seatAsk: Command | null;
  /** The latest `seat.door`: it goes out together with a `seat.invite`. */
  doorAsk: Command | null;
  /** The table (section 15), on a guest's phone; null with a PC that does not say. */
  table: M.Table | null;
  /** The guest who came in last, until that has been seen. */
  seatIn: number | null;
  /** Every weapon's name as this player's game has it (section 12); empty with a PC that does not say. */
  arsenal: Arm[];
  /** The pictures this phone has, by hash, as data URLs. */
  icons: ReadonlyMap<string, string>;
}

export interface SessionOptions {
  store: Store;
  transport(room: string, joinToken: string): Transport;
  app: string;
  now?(): number;
  helloRetryMs?: number;
  resendMs?: number;
  /** How long a warm-up request may go unanswered (tests shorten it). */
  warmWaitMs?: number;
  /** One attempt at the direct connection (section 8); null or left out: the relay only. */
  peer?(): Peer | null;
  /** Its keep-alive: given up after three of these in silence. */
  pingMs?: number;
  /** How long a scanned code may stay unanswered before the app goes back to the PC it was paired with. */
  pendingMs?: number;
  /** An attempt that has not come up by then is dropped. */
  setupMs?: number;
  /** The wait before the next attempt, doubling to 5 min. */
  directRetryMs?: number;
  /** Where the weapon pictures are kept; left out: in memory. */
  icons?: Value<Kept>;
  /** Where what this PC can play is kept, for while its game is closed; left out: in memory. */
  localOptions?: Value<unknown>;
  /** This session is a visit to another player's PC, with a store of its own (protocol section 15). */
  guest?: boolean;
  /** A code for the other kind of session: a guest's link in the phone's own app, or the other way round. */
  reroute?(link: string): void;
  /** On a visit: a party's link that has to be knocked with (app/door.ts), which is not this session's business. */
  door?(link: string): void;
  /** A new code for the PC this guest is at already: how long the seat it has may take to answer before the code is used. */
  spareMs?: number;
}

/**
 * A warm-up. `ask`: the request, until the puzzle comes. `puzzle`: the board; `answer`: the move sent; `graded`: what it
 * earned. Nothing is kept between visits: no count, no streak.
 */
export interface Warm {
  ask: Command | null;
  puzzle: (M.Puzzle & { re: string }) | null;
  answer: Command | null;
  graded: { puzzle: string; level: number; best: string; gave: number } | null;
  sent: number;
}

/** One attempt at the direct connection. `active`: the app messages are on it. */
interface Direct {
  n: number;
  peer: Peer;
  channel: SecureChannel;
  active: boolean;
  started: number;
  heard: number;
  stream: MediaStream | null;
}

/** Longer than a code lives on the PC (five minutes): a code still unanswered by then never will be. */
const PENDING_MS = 6 * 60_000;

const EMPTY: View = {
  loaded: false, paired: false, link: "offline", path: "relay", video: null, videoPc: false, problem: null, status: null, world: null, things: M.NO_THINGS, booms: [], pushKey: null, terrain: null, turn: null,
  options: null, puzzle: null, graded: null, reveal: null, warm: null, result: null, order: null, answer: null, game: null, power: null,
  social: null, lobby: null, asks: [], join: null, chat: null, talk: null, ai: null, presets: null, local: null, localOptions: null, localAsk: null,
  seats: null, guest: null, seatAsk: null, doorAsk: null, table: null, seatIn: null, arsenal: [], icons: new Map(),
};

/** Never for a guest's phone, whatever a PC sends: sections 10, 11, 13, 14 and the owner's part of 15. */
const OWNERS = new Set(["game", "social", "lobby", "ai", "presets", "local", "local.options", "seats"]);

/** A start or restart is re-sent this long and no longer: after that the player looks and decides again. */
const POWER_RESEND_MS = 20_000;
/** Lobby and friend commands too: one that reaches the PC much later is no longer what the player wants. */
const ASK_RESEND_MS = 20_000;
/** A warm-up request nobody answers in this long is given up on. */
const WARM_WAIT_MS = 8_000;
/** Table talk is of the moment, and of one table: re-sent only briefly. */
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
  private resendTimer: ReturnType<typeof setInterval> | undefined;
  private generation = 0;
  /** The join token the current transport was made with. */
  private joinUsed = "";
  private direct: Direct | null = null;
  private directTimer: ReturnType<typeof setInterval> | undefined;
  private attempts = 0;
  private offered = false;            // the PC said "direct": true
  private videoOffered = false;       // and "video": true
  private watching = false;           // the screen that shows it is up and not hidden
  private retryAt = 0;
  private retryWait = 0;
  private relayLink: Link = "offline";   // the state of the relay path, whichever path is in use
  private clock: { trip: number; offset: number }[] = [];   // what the last pings said of the PC's clock
  private pingedAt = 0;
  private boomed = 0;
  private pushTo: string | null | undefined;   // this phone's push endpoint; undefined until known
  private rung: string | null | undefined;   // what the room was told last of `pushTo`, since the PC in it proved itself
  private quieted = false;   // the PC is being left: its room gets no address of this phone any more
  private visible = true;
  private said: number[] = [];          // when this player last said something (Table talk's limit)
  /** Table talk sent and not yet answered, oldest first (`view.talk` is only the latest, for the screen). */
  private talks: Command[] = [];

  private party: Player[] = [];   // who was asked for in the latest start
  private known: Set<number> | null = null;   // the guests the PC named last
  /** A new code for the PC this guest is at, unused while the seat it has may still answer. */
  private spare = "";
  private spareTimer: ReturnType<typeof setTimeout> | undefined;
  /** What the owner's phone deals, to be said again to a PC that may have lost it. `due`: at the next `seats`, or (the PC did
   *  not know its maps yet) with the next `local.options`. */
  private dealt: Record<string, unknown> | null = null;
  private dealDue: "" | "seats" | "options" = "";
  /** The last deal, wish and "ready", each until it is answered. The screen shows what the PC tells, so these are not in the view. */
  private quietly = new Map<string, Command>();
  private readonly words;

  private readonly book: IconBook;

  constructor(private readonly o: SessionOptions) {
    this.words = o.guest
      ? { expired: T.GUEST_EXPIRED, unpaired: T.GUEST_GONE, noRoom: T.GUEST_NO_ROOM, updatePc: T.GUEST_UPDATE_PC, notACode: T.GUEST_NOT_A_CODE, noReply: T.GUEST_NO_REPLY, warmOld: T.GUEST_NO_WARM, noPuzzles: T.GUEST_NO_WARM }
      : { expired: T.EXPIRED, unpaired: T.UNPAIRED, noRoom: T.NO_ROOM, updatePc: T.UPDATE_PC, notACode: T.NOT_A_CODE, noReply: T.NO_REPLY, warmOld: T.WARM_OLD, noPuzzles: T.WARM_TEXT.no_puzzles! };
    this.book = new IconBook(o.icons ?? memoryValue<Kept>(), (want) => {
      const channel = this.current();
      if (!channel?.ready) return false;
      void channel.send({ type: "icons", want });
      return true;
    }, () => this.set({ icons: this.book.urls }), () => this.now());
  }

  /** The weapons the player is choosing between first, then what else the PC named. */
  private wantIcons() {
    const { arsenal: list, options } = this.view;
    if (!list.length) return;
    const first = (options?.weapons ?? []).map((w) => armOf(list, w.id)?.icon ?? "");
    void this.book.want([...first, ...list.map((a) => a.icon)].filter(Boolean));
  }

  /** This phone is a guest's: by its link, or because the PC says so. */
  get asGuest() { return !!this.o.guest || !!this.view.guest; }

  subscribe(f: () => void) {
    this.listeners.add(f);
    return () => void this.listeners.delete(f);
  }

  private set(patch: Partial<View>) {
    this.view = { ...this.view, ...patch };
    for (const f of this.listeners) f();
  }

  now() {
    return this.o.now?.() ?? Date.now();
  }

  /** `link` is what the app was opened with, if it was opened from a code. */
  async start(link?: string) {
    this.saved = await this.o.store.load();
    void this.book.load();
    void this.o.localOptions?.load().then((v) => {
      const kept = v && typeof v === "object" ? M.localOptions(v as Record<string, unknown>) : null;
      if (kept && !this.view.localOptions) this.set({ localOptions: kept });
    }, () => {});
    this.set({ loaded: true, paired: !!(this.saved.paired || this.saved.pending) });
    const code = link ? parseLink(link) : null;
    if (link && this.o.guest && code?.ok && code.guest && this.saved.paired?.h === code.link.h && !this.saved.pending) {
      // At this PC already: the code may be meant for somebody else, and would take a second seat.
      // A party's link is only for when that seat is gone, however long the PC is away.
      this.spare = link;
      if (!code.door) this.spareTimer = setTimeout(() => void this.useSpare(), this.o.spareMs ?? 8000);
      return this.connect();
    }
    if (link && (await this.pair(link))) return;
    this.connect();
  }

  private async useSpare() {
    const link = this.dropSpare();
    if (link) await this.pair(link);
  }
  private dropSpare(): string {
    const link = this.spare;
    this.spare = "";
    clearTimeout(this.spareTimer);
    return link;
  }

  /** A scanned or pasted code. Returns false (and says why) if it is not one. */
  async pair(text: string): Promise<boolean> {
    const parsed = parseLink(text);
    if (!parsed.ok && parsed.why === "lobby" && this.o.reroute) {
      this.o.reroute(text);
      return false;
    }
    if (!parsed.ok) {
      this.set({ problem: { text: parsed.why === "newer" ? T.NEWER : this.words.notACode, action: "scan" } });
      return false;
    }
    if (parsed.guest !== !!this.o.guest && this.o.reroute) {
      this.o.reroute(text);
      return false;
    }
    if (this.o.guest && this.view.link === "ready" && this.saved.paired?.h === parsed.link.h) return true;   // in already
    this.dropSpare();
    if (parsed.door) {
      if (this.o.door) this.o.door(text);
      else this.set({ problem: { text: this.words.notACode, action: "scan" } });
      return false;
    }
    this.unring();   // (said again once the new code has worked, or has not and this PC is the one after all)
    this.quieted = false;
    this.kept = null;
    this.known = null;
    this.talks = [];
    this.dealt = null;
    this.dealDue = "";
    this.quietly.clear();
    this.saved = { ...this.saved, identity: this.saved.identity ?? (await generateKeyPair()), pending: parsed.link, pendingAt: Date.now() };
    await this.o.store.save(this.saved);
    void this.o.localOptions?.save(undefined).catch(() => {});   // the last PC's maps and modes
    this.set({ ...EMPTY, loaded: true, paired: true, icons: this.book.urls });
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
    this.tick();
  }

  stop() {
    this.generation++;
    this.direct?.peer.close();
    this.direct = null;
    clearInterval(this.directTimer);
    this.offered = this.videoOffered = false;
    this.retryAt = this.retryWait = 0;
    this.relayLink = "offline";
    clearTimeout(this.helloTimer);
    clearTimeout(this.pendingTimer);
    clearInterval(this.resendTimer);
    this.transport?.stop();
    this.transport = null;
    this.channel = null;
  }

  private connect() {
    this.stop();
    if (this.saved.pending && this.saved.paired) {
      // A code that no helper answers (its window closed, or it ran out) must not hold the app off the working PC.
      const left = (this.saved.pendingAt ?? 0) + (this.o.pendingMs ?? PENDING_MS) - Date.now();
      if (left <= 0) return void this.giveUpPending({ text: this.words.expired, action: "scan" });
      const gen = this.generation;
      this.pendingTimer = setTimeout(() => { if (gen === this.generation) void this.giveUpPending({ text: this.words.expired, action: "scan" }); }, left);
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
    this.set({ link: "offline", path: "relay", video: null });
    transport.start({
      joined: (pushKey) => {
        if (!current()) return;
        this.set({ pushKey });
        this.setVisible(this.visible);
      },
      up: () => {
        if (!current()) return;
        if (this.view.problem?.action === "none") this.set({ problem: null });
        this.relayLink = "securing";
        // A live direct channel carries on; this hello names it, so the PC keeps it.
        if (!this.direct?.active) this.set({ link: "securing" });
        this.hello(0);
      },
      down: (connected) => {
        if (!current()) return;
        clearTimeout(this.helloTimer);
        channel.reset();
        if (connected && this.view.problem?.text === this.words.noRoom) this.set({ problem: null });
        this.relayLink = connected ? "no-pc" : "offline";
        if (this.direct?.active) return;
        this.leaveDirect();
        this.set({ link: this.relayLink });
      },
      frame: (f) => { if (current()) void channel.receive(f); },
      problem: (code) => { if (current()) this.transportProblem(code); },
    });
    this.resendTimer = setInterval(() => this.resend(), this.o.resendMs ?? 5000);
    this.directTimer = setInterval(() => this.tick(), this.o.pingMs ?? 2000);
  }

  // ---------------------------------------------------------------- the direct path

  private tryDirect() {
    const identity = this.saved.identity, target = this.saved.paired;
    if (!this.offered || this.direct || !this.channel?.ready || !identity || !target || this.now() < this.retryAt) return;
    const peer = this.o.peer?.();
    if (!peer) return;
    const gen = this.generation, n = ++this.attempts;
    const current = () => gen === this.generation && this.direct?.n === n;
    const channel = new SecureChannel({
      identity,
      helperPub: unb64(target.h, 65)!,
      send: (f: Bytes) => { if (current()) peer.send(f); },
      on: (e) => { if (current()) this.directEvent(e); },
    });
    this.direct = { n, peer, channel, active: false, started: this.now(), heard: 0, stream: null };
    peer.start({
      signal: (s: Signal) => { if (current()) void this.channel?.send({ ...s, n }); },
      open: () => { if (current()) void channel.hello(); },
      frame: (f) => { if (current()) void channel.receive(f); },
      failed: () => { if (current()) this.leaveDirect(); },
      video: (stream) => {
        if (!current()) return;
        const d = this.direct!;
        d.stream = stream;
        if (!d.active) return;
        this.set({ video: { stream, on: false } });
        // A picture that turns up after the channel: the PC is asked for it now if the screen is already watching.
        if (this.watching) void d.channel.send({ type: "video", on: true });
      },
    }, this.videoOffered);
  }

  /** Where "your turn" goes: an endpoint, or nowhere. The room gets an address only once the PC in it has proved that it is
   *  the one this phone is paired with: whoever else made a link has no way to ring this phone. A guest's gets it only when the
   *  PC says that they are in: not at the door, and not from one that sent them away. */
  setPush(endpoint: string | null) {
    this.pushTo = endpoint;
    this.ring();
  }
  private ring() {
    const { guest, pushKey } = this.view;
    if (!pushKey || this.pushTo === undefined) return;
    const out = !!guest && (guest.waiting || !!guest.over);
    const to = out ? null : this.pushTo;
    if (to !== null && (this.quieted || this.relayLink !== "ready" || (!!this.o.guest && !guest))) return;
    if (to === this.rung) return;
    this.rung = to;
    this.transport?.control?.({ t: "push", sub: to === null ? null : { endpoint: to } });
  }
  /** Before this PC is left: its room forgets where to ring. The relay keeps an address for as long as the room lasts, and
   *  the room is the PC's. */
  private unring() {
    this.rung = null;
    if (this.view.pushKey) this.transport?.control?.({ t: "push", sub: null });
  }
  /** The app is done with this PC for good. */
  quiet() {
    this.quieted = true;
    this.unring();
  }

  /** The app is on the screen, or not: nothing is pushed to one that is. */
  setVisible(on: boolean) {
    this.visible = on;
    if (this.view.pushKey) this.transport?.control?.({ t: "visible", on });
  }

  /** The screen that shows the video is in front, or no longer. The PC only captures while it is. */
  watch(on: boolean) {
    if (on === this.watching) return;
    this.watching = on;
    if (this.direct?.active && this.direct.stream) void this.direct.channel.send({ type: "video", on });
  }

  private directEvent(e: ChannelEvent) {
    const d = this.direct!;
    if (e.type === "refused") return this.leaveDirect();
    d.heard = this.now();
    if (e.type === "message") {
      this.message(e.message);
      return;
    }
    d.active = true;
    this.retryWait = 0;
    this.set({ link: "ready", path: "direct", video: d.stream && { stream: d.stream, on: false } });
    void d.channel.send({ type: "sync", app: this.o.app });
    if (d.stream && this.watching) void d.channel.send({ type: "video", on: true });
    this.resend();
  }

  /** Back to the relay, at once. The relay socket was kept open for this. */
  private leaveDirect() {
    const d = this.direct;
    if (!d) return;
    this.direct = null;
    d.peer.close();
    this.retryWait = Math.min(this.retryWait ? this.retryWait * 2 : this.o.directRetryMs ?? 10_000, 300_000);
    this.retryAt = this.now() + this.retryWait;
    const relay = this.channel?.ready ? this.channel : null;
    void relay?.send({ type: "rtc.leave", n: d.n });
    if (!d.active) return;
    this.set({ path: "relay", link: relay ? "ready" : this.relayLink, video: null });
    if (!relay) return this.transport?.wake();   // its next hello brings a full resync
    void relay.send({ type: "sync", app: this.o.app });
    this.resend();
  }

  private tick() {
    const d = this.direct;
    const ping = this.o.pingMs ?? 2000;
    if (this.view.arsenal.length) this.book.tick();
    if (!d?.active && (this.clock.length < 5 || this.now() - this.pingedAt >= 5 * ping)) this.ping();
    if (!d) return this.tryDirect();
    if (d.active) {
      if (this.now() - d.heard > 3 * ping) this.leaveDirect();
      else this.ping();
    } else if (this.now() - d.started > (this.o.setupMs ?? 15_000)) this.leaveDirect();
  }

  // ---------------------------------------------------------------- the PC's clock (section 4, "Deadline and delivery")

  private ping() {
    const channel = this.current();
    if (!channel?.ready) return;
    this.pingedAt = this.now();
    void channel.send({ type: "ping", t: this.pingedAt });
  }

  private pong(m: Record<string, unknown>) {
    const now = this.now();
    if (typeof m.t !== "number" || typeof m.pc !== "number" || !(now >= m.t)) return;
    this.clock = [...this.clock.slice(-7), { trip: now - m.t, offset: m.pc - (m.t + now) / 2 }];
  }

  /** `time` on the PC's clock, by the quickest of the last pings; null before the first answer. */
  private onPc(time: number): number | null {
    if (!this.clock.length) return null;
    return Math.round(time + this.clock.reduce((a, b) => (b.trip < a.trip ? b : a)).offset);
  }

  /** The path in use. */
  private current(): SecureChannel | null {
    return this.direct?.active ? this.direct.channel : this.channel;
  }

  private hello(attempt: number) {
    clearTimeout(this.helloTimer);
    void this.channel?.hello(this.saved.pending ? unb64(this.saved.pending.s, 16)! : undefined,
      this.direct?.active ? { direct: this.direct.n } : undefined);
    const wait = Math.min((this.o.helloRetryMs ?? 6000) * 2 ** attempt, 30_000);
    this.helloTimer = setTimeout(() => this.hello(attempt + 1), wait);
  }

  private transportProblem(code: TransportProblem) {
    this.leaveDirect();
    // A code's J is let in only until a phone has paired with it: refused, the code was used (or replaced).
    if (code === "bad_token" && this.saved.pending) return void this.giveUpPending({ text: this.words.expired, action: "scan" });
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

  /** Why this phone's room is no more, as far as it was told. */
  private gone(): string {
    const { guest } = this.view;
    if (!this.o.guest) return this.words.unpaired;
    return guest?.over === "no" ? T.DOOR.no : guest?.over === "closed" ? T.DOOR.over : guest?.over === "later" ? T.DOOR.later : guest?.waiting || this.saved.waiting ? T.DOOR.away : this.words.unpaired;
  }

  private sayTransportProblem(code: TransportProblem) {
    if (code === "bad_token" && this.spare) return void this.useSpare();   // that seat is gone: the new code is for this phone
    const problem: Problem =
      code === "replaced" ? { text: T.REPLACED, action: "use-here" }
      : code === "version" ? { text: T.UPDATE_APP, action: "reload" }
      : code === "bad_token" ? { text: this.gone(), action: this.o.guest ? "gone" : "scan" }
      : { text: this.words.noRoom, action: "none" };
    this.set({ problem, link: "offline" });
  }

  private async event(e: ChannelEvent) {
    if (e.type === "refused") return this.refused(e.code, e.version);
    if (e.type === "ready") {
      clearTimeout(this.helloTimer);
      this.dropSpare();
      this.relayLink = "ready";
      this.rung = undefined;
      if (!this.o.guest) this.ring();   // a guest's, with the PC's word that they are in
      if (this.saved.pending) {
        clearTimeout(this.pendingTimer);   // the code worked: nothing to give up
        const { s: _used, ...paired } = this.saved.pending;
        this.saved = { identity: this.saved.identity, paired };
        await this.o.store.save(this.saved);
      }
      // The relay came back under a live direct channel: it is only the fallback again.
      if (this.direct?.active) return this.set({ problem: null });
      this.clock = [];   // perhaps another run of the PC's clock
      // Full resync: what belongs to the moment is asked for again. A new code that was just given up is still said, once.
      const problem = this.kept;
      this.kept = null;
      this.set({ link: "ready", paired: true, problem, status: null, things: M.NO_THINGS, booms: [], terrain: null, options: null, puzzle: null, game: null, lobby: null, chat: null, ai: null, presets: null, local: null, seats: null, guest: null, table: null, arsenal: [],
        power: this.view.power?.ok === false ? null : this.view.power });
      this.book.reset();
      if (this.dealt) this.dealDue = "seats";
      void this.channel?.send({ type: "sync", app: this.o.app });
      this.ping();
      this.resend();
      return;
    }
    const m = e.message;
    if (this.signalled(m)) return;
    // While direct, what else comes by the relay is older than what the channel said; answers to commands still count.
    if (this.direct?.active && !["ack", "graded", "result"].includes(m.type as string)) return;
    this.message(m);
  }

  /** rtc.* from the PC (relay only). */
  private signalled(m: Record<string, unknown>): boolean {
    if (typeof m.type !== "string" || !m.type.startsWith("rtc.")) return false;
    const d = this.direct;
    if (!d || m.n !== d.n) return true;
    if (m.type === "rtc.answer" && typeof m.sdp === "string") d.peer.answer(m.sdp);
    else if (m.type === "rtc.ice" && typeof m.candidate === "string") d.peer.candidate(m.candidate, String(m.mid ?? "0"));
    else if (m.type === "rtc.down") this.leaveDirect();
    return true;
  }

  private async refused(code: string, version: number) {
    clearTimeout(this.helloTimer);
    this.leaveDirect();
    if (code === "version") {
      this.set({ problem: version > 1 ? { text: T.UPDATE_APP, action: "reload" } : { text: this.words.updatePc, action: "none" } });
      return;
    }
    if (this.saved.pending) return this.giveUpPending({ text: code === "expired" ? this.words.expired : this.o.guest ? T.GUEST_EXPIRED : T.UNPAIRED, action: "scan" });
    if (this.spare) return this.useSpare();
    const problem: Problem = { text: code === "expired" ? this.words.expired : this.gone(), action: this.o.guest ? "gone" : "scan" };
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
    const v = this.view;
    if (this.o.guest && OWNERS.has(m.type as string)) return;
    switch (m.type) {
      case "status": {
        const game = m.game as M.Game;
        if (!["closed", "menu", "lobby", "match"].includes(game)) return;
        const patch: Partial<View> = { status: { game, controller: m.controller === true, message: visible(typeof m.message === "string" ? m.message : "") } };
        if (game !== "match") Object.assign(patch, { world: null, things: M.NO_THINGS, booms: [], terrain: null, turn: null, options: null, puzzle: null, graded: null, reveal: null, result: null, order: null, answer: null, arsenal: [] });
        patch.videoPc = m.video === true;
        this.set(patch);
        this.offered = m.direct === true;
        this.videoOffered = m.video === true;
        this.tryDirect();
        return;
      }
      case "game": {
        const game = M.power(m);
        // A refusal is about the state it was given in: once the game has moved on, it says nothing true.
        const old = v.power?.ok === false && !!game && game.rev > (v.power.about ?? Infinity);
        this.set(old ? { game, power: null } : { game });
        return;
      }
      case "pong":
        return this.pong(m);
      case "video":
        // Nothing to say to the player: without frames the map is simply what there is.
        if (v.video) {
          // "off" to being asked again after it was given up on: what was wrong is still what is wrong.
          const why = m.why === "off" && (v.video.why === "failed" || v.video.why === "slow") ? v.video.why : m.why;
          this.set({ video: { stream: v.video.stream, on: m.on === true, ...(typeof why === "string" ? { why } : {}) } });
        }
        return;
      case "state":
        this.set({ world: M.world(m) });
        return;
      case "things":
        this.set({ things: M.things(m) });
        return;
      case "boom": {
        const now = this.now(), b = M.boom(m, ++this.boomed, now);
        if (b) this.set({ booms: [...v.booms.filter((x) => now - x.at < 2000), b] });
        return;
      }
      case "terrain":
        this.set({ terrain: terrain(v.terrain, m) });
        return;
      case "turn": {
        const turn = M.turn(m, this.now());
        if (!turn) return;
        const patch: Partial<View> = { turn };
        // A guest is refused the picture outside a local match, and may have asked a moment before the PC knew of it.
        if (v.guest && v.turn?.turn !== turn.turn && this.watching && this.direct?.active && this.direct.stream && !v.video?.on) void this.direct.channel.send({ type: "video", on: true });
        if (v.turn && v.turn.turn !== turn.turn) {
          patch.puzzle = v.puzzle?.turn === turn.turn ? v.puzzle : null;
          // The PC only has weapons for this phone's own turn. The last ones stay, to order the next turn with.
          if (turn.yours && v.options?.turn !== turn.turn) patch.options = null;
          if (v.graded && v.graded.turn !== turn.turn) patch.graded = null;
          if (v.answer && v.answer.message.turn !== turn.turn) patch.answer = null;
          // An order given for "next" waits through other teams' turns (it is still resent until acked), and belongs to
          // the first turn of this phone's own that starts; once that turn is over it is gone too.
          if (v.order && v.order.message.turn !== turn.turn) {
            if (v.order.message.turn !== "next" || (v.order.for && v.order.for !== turn.turn)) patch.order = null;
            else if (turn.yours && !v.order.for) patch.order = { ...v.order, for: turn.turn };
          }
          if (turn.yours) Object.assign(patch, { result: null, reveal: null });
        }
        this.set(patch);
        return;
      }
      case "options":
        this.set({ options: M.options(m) });
        this.wantIcons();
        return;
      case "weapons":
        this.set({ arsenal: arsenal(m) });
        this.wantIcons();
        return;
      case "icon":
        void this.book.receive(m.hash, m.png);
        return;
      case "puzzle":
        if (this.others(m.turn)) return;
        this.set({ puzzle: M.puzzle(m, this.now()) });
        return;
      case "graded": {
        const g = M.graded(m);
        if (!g || this.others(g.turn)) return;
        // The best move in words, while the puzzle it is about is still on the screen.
        const words = g.best !== undefined ? (v.puzzle?.turn === g.turn ? bestWords(v.puzzle.fen, v.puzzle.moves, g.best) : `${g.best.slice(0, 2)} to ${g.best.slice(2, 4)}`) : undefined;
        const full = words === undefined ? g : { ...g, words };
        this.set({ graded: full, ...(full.best !== undefined && full.gave !== undefined && words !== undefined ? { reveal: { ...full, best: full.best, gave: full.gave, words } } : {}) });
        return;
      }
      case "warmup": {
        const p = M.warmup(m, this.now());
        // Only the one that was asked for: a late one from an earlier ask is not what is on the screen.
        if (p && v.warm?.ask?.id === p.re) this.set({ warm: { ...v.warm, ask: null, puzzle: p, answer: null, graded: null } });
        return;
      }
      case "warmup.graded": {
        const g = M.warmGraded(m);
        if (g && v.warm?.puzzle?.puzzle === g.puzzle) this.set({ warm: { ...v.warm, graded: g } });
        return;
      }
      case "result":
        this.set({ result: M.result(m) });
        return;
      case "social":
        this.set({ social: M.social(m) });
        return;
      case "lobby": {
        this.set({ lobby: M.lobby(m) });
        return;
      }
      case "chat":
        this.heard(M.chat(m));
        return;
      case "ai": {
        // A refusal is about how things were: once the PC has moved on, it would only hide what there is to say now.
        const ai = M.ai(m), at = aiState(ai);
        this.set({ ai, asks: v.asks.filter((c) => !(isAi(c) && c.ok === false && c.at !== at)) });
        return;
      }
      case "presets": {
        const presets = M.presets(m), at = presetsState(presets);
        this.set({ presets, asks: v.asks.filter((c) => !(isPresets(c) && c.ok === false && c.at !== at)) });
        return;
      }
      case "local": {
        // A refusal is about how things were: once the PC has moved on, it would only hide what there is to say now.
        const local = M.local(m), moved = local?.state !== v.local?.state || local?.match !== v.local?.match;
        this.set({ local, ...(moved && v.localAsk?.ok === false ? { localAsk: null } : {}) });
        return;
      }
      case "local.options": {
        const localOptions = M.localOptions(m);
        if (!localOptions) return;
        this.set({ localOptions });
        void this.o.localOptions?.save(m).catch(() => {});
        if (this.dealDue === "options") this.dealAgain();
        return;
      }
      case "seats": {
        const seats = M.seats(m, this.now());
        if (!seats) return this.set({ seats });
        const came = this.known && seats.list.find((s) => !this.known!.has(s.seat));
        this.known = new Set(seats.list.map((s) => s.seat));
        keepPlays(seats.list);
        // A refusal is about how things were.
        const moved = seats.list.length !== v.seats?.list.length || seats.code?.link !== v.seats?.code?.link || seats.can !== v.seats?.can || seats.party?.knocks.length !== v.seats?.party?.knocks.length;
        const door = seats.party?.link !== v.seats?.party?.link || seats.party?.closed !== v.seats?.party?.closed;
        this.set({ seats, ...(door && v.seats && v.doorAsk?.ok === false ? { doorAsk: null } : {}), ...(came ? { seatIn: came.seat } : {}), ...(moved && v.seats && v.seatAsk?.ok === false ? { seatAsk: null } : {}) });
        if (this.dealDue === "seats") this.dealAgain();
        return;
      }
      case "guest": {
        const guest = M.guest(m);
        if (!guest) return;
        this.set({ guest, ...(guest.waiting ? { table: null } : {}) });
        if (guest.waiting || guest.over) this.hush();
        this.ring();
        if (this.saved.waiting && !guest.waiting) {
          const { waiting: _in, ...saved } = this.saved;
          this.saved = saved;
          void this.o.store.save(saved).catch(() => {});
        }
        return;
      }
      case "table": {
        if (!this.asGuest || v.guest?.waiting) return;
        const table = M.table(m);
        if (table && table.n !== v.table?.n) this.quietly.delete("seat.wish");   // it was for the cards before
        if (table) this.set({ table });
        return;
      }
      case "ack": {
        for (const [type, c] of this.quietly) {
          if (c.id !== m.re) continue;
          this.quietly.delete(type);
          if (type === "table.deal" && m.ok !== true && m.code === "no_game") this.dealDue = "options";
          return;
        }
        if (m.ok === true && v.localAsk?.ok === null && v.localAsk.id === m.re && v.localAsk.message.type === "local.start") keepParty(this.party);
        const done = (c: Command | null): Command | null => {
          if (!c || c.id !== m.re) return c;
          const ok = m.ok === true || m.code === "duplicate";
          const friendly = c.message.type === "invite.accept" || /^(lobby\.|friend|invites\.)/.test(String(c.message.type));
          const why = c.message.type === "chat.send" ? TALK_TEXT[String(m.code)] ?? TALK_TEXT.bad_request!
            : isAi(c) ? T.aiText(String(m.code ?? ""))
            : isPresets(c) ? T.presetsText(String(m.code ?? ""))
            : /^local\./.test(String(c.message.type)) ? T.localText(String(m.code ?? ""))
            : /^seat\./.test(String(c.message.type)) ? T.seatText(String(m.code ?? ""))
            : /^warmup/.test(String(c.message.type)) ? (m.code === "no_puzzles" ? this.words.noPuzzles : T.WARM_TEXT[String(m.code)]) ?? T.ackText(String(m.code ?? ""), String(m.message ?? ""))
            : c.message.type === "lobby.join" ? T.joinText(String(m.code ?? ""))
            : friendly ? T.friendsText(String(m.code ?? "")) : T.ackText(String(m.code ?? ""), String(m.message ?? ""));
          return { ...c, ok, code: String(m.code ?? ""), text: visible(ok ? String(m.message ?? "") : why), ...shownAt(c, v) };
        };
        const power = done(v.power);
        // An earlier line than the one on the screen can be refused too: that is said, not lost.
        const said = this.talks.find((c) => c.id === m.re);
        this.talks = this.talks.filter((c) => c !== said);
        const answered = said && done(said);
        const talk = answered && answered.ok === false && v.talk?.id !== said.id ? answered : done(v.talk);
        this.set({
          ...(v.warm ? { warm: { ...v.warm, ask: done(v.warm.ask), answer: done(v.warm.answer) } } : {}),
          // "replaced": a newer order of this phone's has its place. Nothing for the player to hear of.
          order: m.code === "replaced" && v.order?.id === m.re ? null : done(v.order), answer: done(v.answer), join: done(v.join), localAsk: done(v.localAsk), seatAsk: done(v.seatAsk), doorAsk: done(v.doorAsk), talk, asks: v.asks.map((c) => done(c)!),
          // "changed": the PC's rev has already moved on from the command's, by one at least.
          power: power && { ...power, sent: v.power!.sent, ...(power.ok === false ? { about: this.about(power, power.code === "changed" ? 1 : 0) } : {}) },
        });
      }
    }
  }

  private command(message: Record<string, unknown>): Command {
    const id = b64(crypto.getRandomValues(new Uint8Array(12)));
    const command: Command = { id, message: { ...message, id }, ok: null, text: "" };
    void this.current()?.send(command.message);
    return command;
  }

  private resend() {
    const channel = this.current();
    if (!channel?.ready) return;
    for (const c of [this.view.order, this.view.answer, this.view.join]) if (c && c.ok === null) void channel.send(c.message);
    // Re-sent until the PC answers: it answers a line it has taken again as it did, and refuses one named for a table it
    // has left ("moved"), so none is lost, said twice or said at the next table.
    for (const c of this.talks) void channel.send(c.message);
    const now = this.now(), stale = (c: Command) => c.ok === null && now - (c.sent ?? now) >= ASK_RESEND_MS;
    for (const c of this.view.asks) if (c.ok === null && !stale(c)) void channel.send(c.message);
    if (this.view.asks.some(stale)) this.set({ asks: this.view.asks.map((c) => (stale(c) ? { ...c, ok: false, text: T.NO_REPLY, ...shownAt(c, this.view) } : c)) });
    const local = this.view.localAsk;
    if (local && stale(local)) this.set({ localAsk: { ...local, ok: false, text: T.NO_REPLY } });
    else if (local?.ok === null) void channel.send(local.message);
    const seat = this.view.seatAsk;
    if (seat && stale(seat)) this.set({ seatAsk: { ...seat, ok: false, text: this.words.noReply } });
    else if (seat?.ok === null) void channel.send(seat.message);
    const door = this.view.doorAsk;
    if (door && stale(door)) this.set({ doorAsk: { ...door, ok: false, text: this.words.noReply } });
    else if (door?.ok === null) void channel.send(door.message);
    for (const [type, c] of this.quietly) {
      if (stale(c)) this.quietly.delete(type);
      else void channel.send(c.message);
    }
    // A warm-up request is asked again for a short while. A PC from before warm-ups never answers it: that is said.
    const warm = this.view.warm;
    if (warm) {
      const late = (c: Command | null) => c !== null && c.ok === null && now - (c.sent ?? now) >= (this.o.warmWaitMs ?? WARM_WAIT_MS);
      if (late(warm.ask) || late(warm.answer)) {
        const stop = (c: Command | null): Command | null => (late(c) ? { ...c!, ok: false, text: this.words.warmOld } : c);
        this.set({ warm: { ...warm, ask: stop(warm.ask), answer: stop(warm.answer) } });
      } else {
        for (const c of [warm.ask, warm.answer]) if (c?.ok === null) void channel.send(c.message);
      }
    }
    const power = this.view.power;
    if (power?.ok === null) {
      if (this.now() - power.sent < POWER_RESEND_MS) void channel.send(power.message);
      else this.set({ power: { ...power, ok: false, text: T.NO_REPLY, about: this.about(power, 0) } });
    }
  }

  /** The `game` rev a refused or unanswered command is about: its own, moved on by `ahead`, or the newest known. */
  private about(c: Command, ahead: number): number {
    const rev = typeof c.message.rev === "number" ? c.message.rev + ahead : 0;
    return Math.max(rev, this.view.game?.rev ?? 0);
  }

  /** Start or restart the game. A restart has been confirmed by the player by the time this is called. `rev`: the `game`
   *  the player decided about (when the question was put), so the PC refuses with "changed" if it is no longer so. */
  sendGame(action: "start" | "restart", rev?: number): boolean {
    const { game, power } = this.view;
    if (!game || !(action === "start" ? game.canStart : game.canRestart) || power?.ok === null || !this.current()?.ready) return false;
    this.set({ power: { ...this.command({ type: "game", action, rev: rev ?? game.rev, ...(action === "restart" ? { confirm: true } : {}) }), sent: this.now() } });
    return true;
  }

  // ---------------------------------------------------------------- playing with friends (section 11)

  private ask(message: Record<string, unknown>): string {
    const c = { ...this.command(message), sent: this.now() };
    this.set({ asks: [...this.view.asks.slice(-7), c] });
    return c.id;
  }

  friendsOn(on: boolean) { this.ask({ type: "invites.set", on }); }
  setFriend(friend: number, patch: { mute?: boolean; block?: boolean }) { this.ask({ type: "friend.set", friend, ...patch }); }
  host(max = 4) { this.ask({ type: "lobby.host", max }); }
  invite(friend: number) { this.ask({ type: "lobby.invite", friend }); }
  ready(ready: boolean) { this.ask({ type: "lobby.ready", ready }); }
  startMatch() { this.ask({ type: "lobby.start" }); }
  leaveLobby() { this.ask({ type: "lobby.leave" }); }
  /** The lobby of a link the player said yes to. false: this PC cannot (or is not there), and is not asked. */
  lobbyJoin(lobby: string): boolean {
    if (!this.view.lobby?.links || !/^[0-9]{1,20}$/.test(lobby) || !this.current()?.ready) return false;
    this.ask({ type: "lobby.join", lobby });
    return true;
  }

  // Playing a local match (section 14). One command at a time.
  private localAsk(message: Record<string, unknown>): boolean {
    if (!this.view.local || this.view.localAsk?.ok === null || !this.current()?.ready) return false;
    this.set({ localAsk: { ...this.command(message), sent: this.now() } });
    return true;
  }
  /** `replace`: the running match the player said to end, as it was named when they were asked. `guests`: who plays along. */
  localStart(p: M.LocalPicks, replace = "", guests: number[] = []): boolean {
    const list = this.view.seats?.list ?? [];
    this.party = list.filter((s) => guests.includes(s.seat)).map((s) => ({ seat: s.seat, name: seatWords(s, list) }));
    return this.localAsk({ type: "local.start", opponents: p.opponents, skill: p.skill, worms: p.worms, mode: p.mode, map: p.map, ...(guests.length ? { guests } : {}), ...(replace ? { replace } : {}) });
  }
  /** Only after the player confirmed. */
  localEnd(match: string): boolean { return !!match && this.localAsk({ type: "local.end", match }); }

  // ---------------------------------------------------------------- several phones at one PC (section 15)

  /** The newest is the one that counts: a cancel right after an invite takes its place. */
  private seatCommand(message: Record<string, unknown>): boolean {
    if (!this.current()?.ready) return false;
    this.set({ seatAsk: { ...this.command(message), sent: this.now() } });
    return true;
  }
  /** The owner: a code for one more phone. */
  seatInvite(): boolean { return this.view.seats?.can === true && this.seatCommand({ type: "seat.invite" }); }
  seatCancel(): boolean { return !!this.view.seats && this.seatCommand({ type: "seat.cancel" }); }
  /** Sends away a guest, only after the player confirmed, or somebody at the door. */
  seatRemove(seat: number): boolean {
    const { list, party } = this.view.seats ?? {};
    if (![...(list ?? []), ...(party?.knocks ?? [])].some((s) => s.seat === seat) || !this.seatCommand({ type: "seat.remove", seat })) return false;
    unmiss(seat);
    return true;
  }
  /** The owner opens or closes the party's door. Nothing goes to a PC that knows none. */
  seatDoor(open: boolean): boolean {
    if (!this.view.seats?.doors || !this.current()?.ready) return false;
    this.set({ doorAsk: { ...this.command({ type: "seat.door", open }), sent: this.now() } });
    return true;
  }
  /** Lets in somebody at the door. `instead`: the guest who makes room, when the list is full. `label`: the name that was on the
   *  screen when it was tapped, "" for none. If they have another one by now the PC says `changed` and lets nobody in. */
  seatAdmit(seat: number, instead?: number, label?: string): boolean {
    const k = this.view.seats?.party?.knocks.find((x) => x.seat === seat);
    // The PC compares with the name as it wrote it, which may hold more than a screen shows.
    return !!k && this.seatCommand({ type: "seat.admit", seat, label: label === undefined || label === k.label ? k.said : label, ...(instead === undefined ? {} : { instead }) });
  }
  /** The owner's cards, which of them is picked (-1: none) and who sits out, for the guests to see. */
  deal(d: { cards: Card[]; pick: number; out: number[] }): boolean {
    if (!this.view.seats?.doors || !this.current()?.ready) return false;
    this.dealt = { type: "table.deal", cards: d.cards.slice(0, 3).map(({ map, mode, worms, opponents }) => ({ map, mode, worms, opponents })), pick: d.pick, out: d.out.slice(0, 16) };
    this.dealAgain();
    return true;
  }
  private dealAgain() {
    if (!this.dealt || !this.view.seats?.doors) return;
    this.dealDue = "";
    this.tell(this.dealt);
  }
  /** Sent, and sent again until it is answered, for a while: only the last one of its kind counts. */
  private tell(message: Record<string, unknown>) {
    this.quietly.set(String(message.type), { ...this.command(message), sent: this.now() });
  }
  /** A guest's: the card they would like, -1 for none. */
  wish(card: number): boolean {
    const t = this.view.table;
    if (!t || !Number.isInteger(card) || card < -1 || card >= t.deal.length || !this.current()?.ready) return false;
    this.tell({ type: "seat.wish", card, n: t.n });
    return true;
  }
  setReady(ready: boolean): boolean {
    if (!this.view.table || !this.current()?.ready) return false;
    this.tell({ type: "seat.ready", ready });
    return true;
  }
  /** That somebody came in has been seen. */
  seatSeen() { if (this.view.seatIn !== null) this.set({ seatIn: null }); }
  /** A guest's own name. */
  giveName(text: string): boolean {
    const name = M.seatName(text);
    return !!name && !!this.view.guest && this.seatCommand({ type: "seat.name", name });
  }
  /** A guest gives up their seat. Done when the PC knows, or after a moment: they leave whether it can be told or not. */
  async leaveSeat(waitMs = 3000): Promise<void> {
    this.quiet();   // first: what comes after it may not get through any more
    if (!this.seatCommand({ type: "seat.leave" })) return;
    await new Promise<void>((done) => {
      const end = () => { off(); clearTimeout(timer); done(); };
      const off = this.subscribe(() => { if (this.view.seatAsk?.ok !== null || this.view.problem) end(); });
      const timer = setTimeout(end, waitMs);
    });
  }
  /** Forgets the PC. */
  async forget(): Promise<void> {
    this.quiet();
    this.stop();
    this.saved = { identity: this.saved.identity };
    await this.o.store.save(this.saved);
    this.set({ ...EMPTY, loaded: true });
  }
  /** `turn` is on and it is somebody else's: their puzzle and level are not this phone's to show. */
  private others(turn: unknown) { return this.view.turn?.turn === turn && this.view.turn?.yours === false; }

  // Setting up the lobby with AI (section 13). What is on the screen goes with every command, so the PC can refuse one
  // about something that has changed. One at a time.
  private aiReady() { return !!this.view.ai && !!this.current()?.ready && !this.view.asks.some((c) => isAi(c) && c.ok === null); }

  /** Describe the match; `follow`: a change to the proposal on the screen. Returns the command's id, "" when not sent. */
  aiAsk(text: string, follow?: M.AiItem): string {
    const said = M.words(text, 501);
    if (!said || [...said].length > 500 || !this.aiReady()) return "";
    return this.ask({ type: "ai.ask", text: said, seen: follow?.id ?? this.view.ai?.item?.id ?? 0, ...(follow ? { follow: follow.rev } : {}) });
  }
  aiStop() { if (this.aiReady()) this.ask({ type: "ai.stop" }); }
  /** `item`: the proposal as the player saw it when they tapped. */
  aiDecide(what: "use" | "no" | "undo", item: M.AiItem) { if (this.aiReady()) this.ask({ type: "ai.decide", do: what, item: item.id, rev: item.rev }); }

  // The host's saved matches (section 13). Only an id the PC listed goes, one command at a time.
  private presetsReady() { return this.view.presets?.can === "ok" && !!this.current()?.ready && !this.view.asks.some((c) => isPresets(c) && c.ok === null); }
  /** Put a saved match of the list in use. */
  presetUse(p: M.Preset) {
    if (p.ok && this.presetsReady() && this.view.presets!.list.some((x) => x.id === p.id && x.ok)) this.ask({ type: "presets.use", preset: p.id });
  }
  /** Undo the one put in use, as the player saw it. */
  presetUndo(u: M.PresetUsed) { if (this.presetsReady()) this.ask({ type: "presets.undo", preset: u.id, rev: u.rev }); }

  private talkNow(message: Record<string, unknown>) {
    const c = { ...this.command(message), sent: this.now() };
    this.talks = [...this.talks.slice(-7), c];
    this.set({ talk: c });
  }

  /** On a guest's phone only the party's own chat is taken, and only while they are in (section 15). */
  private heard(chat: M.Chat) {
    const guest = this.view.guest;
    if (this.asGuest) {
      if (!guest || guest.waiting || guest.over) return;
      chat = { ...chat, items: chat.items.filter((i) => i.from === 0 || i.from > M.PARTY_FROM) };
    }
    this.set({ chat });
  }
  /** Not in any more, or not yet: nothing of the chat stays, and nothing is said later. */
  private hush() {
    this.talks = [];
    if (this.view.chat || this.view.talk) this.set({ chat: null, talk: null });
  }

  /** Table talk: a quick line by its id, or typed text. Checked here as the PC and the friend's phone check it again. */
  say(what: { line: string } | { text: string }): boolean {
    if (!this.current()?.ready || !this.view.chat?.peers) return false;
    // The first of the four checks of the limit: 5 in any 10 s.
    const now = this.now();
    this.said = this.said.filter((t) => now - t < 10_000);
    if (this.said.length >= 5) {
      this.set({ talk: { id: "", message: { type: "chat.send" }, ok: false, code: "rate", text: TALK_TEXT.rate! } });
      return false;
    }
    if ("line" in what) {
      if (!/^[a-z0-9-]{1,24}$/.test(what.line)) return false;
      this.said.push(now);
      this.talkNow({ type: "chat.send", table: this.view.chat.table, k: "line", l: what.line });
      return true;
    }
    const x = M.cleanText(what.text);
    if (!x) return false;
    this.said.push(now);
    this.talkNow({ type: "chat.send", table: this.view.chat.table, k: "text", x });
    return true;
  }

  /** Join the invite in this mailbox item. With the PC off it waits, and goes when the PC is reached. */
  join(item: string) {
    const c = this.view.join;
    if (c && c.message.item === item && c.ok !== false) return;   // tapped twice
    this.set({ join: this.command({ type: "invite.accept", item }) });
  }

  /** The turn an order given now is for, or null if none can be given. */
  orderTurn(): string | null {
    const { turn, options } = this.view;
    if (!turn || !options || !options.weapons.length) return null;
    if (turn.yours && turn.phase === "ordering") return options.turn === turn.turn ? turn.turn : null;
    if (turn.yours && turn.phase === "acting") return null;
    return "next";
  }

  /** Only a weapon and target pair found in `options` is ever sent. */
  /** `hide`: where the worm runs to after its shot, for a PC whose options say it takes one. */
  sendOrder(dest: [number, number, number] | null, weapon: M.Id, target: M.Id, hide: [number, number, number] | null = null): boolean {
    const turn = this.orderTurn();
    const w = this.view.options?.weapons.find((x) => M.same(x.id, weapon));
    const t = w?.targets.find((x) => M.same(x, target));
    if (turn === null || !w || t === undefined) return false;
    this.set({ order: this.command({ type: "order", turn, dest, weapon: w.id, target: t, ...this.hiding(hide) }) });
    return true;
  }

  /** Stops walked in order, and then a shot; with no weapon, a move only, which shoots nothing. For a PC that knows stops. */
  sendStops(stops: [number, number, number][], shot: { weapon: M.Id; target: M.Id } | null, hide: [number, number, number] | null = null): boolean {
    const turn = this.orderTurn(), options = this.view.options;
    if (turn === null || !options || stops.length > options.stops || !options.stops) return false;
    if (!shot) {
      if (!stops.length) return false;
      this.set({ order: this.command({ type: "order", turn, dest: null, stops, weapon: null, target: null, fire: false }) });
      return true;
    }
    const w = options.weapons.find((x) => M.same(x.id, shot.weapon));
    const t = w?.targets.find((x) => M.same(x, shot.target));
    if (!w || t === undefined) return false;
    this.set({ order: this.command({ type: "order", turn, dest: null, stops, weapon: w.id, target: t, ...this.hiding(hide) }) });
    return true;
  }

  /** Asks the PC for a warm-up puzzle (protocol section 7). Not while a turn's puzzle is open: the PC would refuse it. */
  warmUp(): boolean {
    const { warm, puzzle, graded, turn, status } = this.view;
    if (status?.game === "match" && status.controller && turn?.yours && turn.phase === "ordering" && puzzle && graded?.turn !== puzzle.turn) return false;
    if (warm?.ask?.ok === null) return false;   // one at a time
    this.set({ warm: { ask: this.command({ type: "warmup" }), puzzle: null, answer: null, graded: null, sent: this.now() } });
    // `command` stamps no time: the wait for an answer counts from here.
    const ask = this.view.warm!.ask!;
    this.set({ warm: { ...this.view.warm!, ask: { ...ask, sent: this.now() } } });
    return true;
  }

  /** Plays the warm-up's move. */
  warmAnswer(uci: string): boolean {
    const warm = this.view.warm;
    if (!warm?.puzzle || warm.graded || !warm.puzzle.moves.includes(uci) || (warm.answer && warm.answer.ok !== false)) return false;
    const answer = this.command({ type: "warmup.answer", puzzle: warm.puzzle.puzzle, uci });
    this.set({ warm: { ...warm, answer: { ...answer, sent: this.now() } } });
    return true;
  }

  /** Leaves the warm-up: the board goes and nothing is kept. */
  warmClose() {
    if (this.view.warm) this.set({ warm: null });
  }

  /** The hiding place of an order, only to a PC that takes one. */
  private hiding(hide: [number, number, number] | null): { hide?: [number, number, number] } {
    return hide && this.view.options?.hide ? { hide } : {};
  }

  /** `tappedAt`: when the player played it, by `now()`, if it is sent later than that. */
  sendAnswer(uci: string, tappedAt?: number): boolean {
    const { puzzle, answer, graded } = this.view;
    if (!puzzle || !puzzle.moves.includes(uci)) return false;
    if (graded?.turn === puzzle.turn || (answer && answer.message.turn === puzzle.turn && answer.ok !== false)) return false;
    // When the player tapped, in the PC's time: the move is judged by that, not by when it gets there.
    const at = this.onPc(tappedAt ?? this.now());
    this.set({ answer: this.command({ type: "answer", turn: puzzle.turn, uci, ...(at === null ? {} : { at }) }) });
    return true;
  }
}
