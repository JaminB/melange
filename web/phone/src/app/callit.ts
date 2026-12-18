// "Call it": while another team plays, the player calls what the shot will do (Hit, Miss or Own goal). The call locks the
// moment the first shell appears, and is scored afterwards from the real health changes, never from a guess. Built only from
// messages the app already gets; no DOM, so node --test drives it.
import { type Id, same, type World } from "./messages";
import type { View } from "./session";

export type Call = "hit" | "miss" | "own";
export const CALLS: Call[] = ["hit", "miss", "own"];
export const CALL_NAMES: Record<Call, string> = { hit: "Hit", miss: "Miss", own: "Own goal" };
/** What really happened, as words after "Not this time": "it was a hit", "it missed", "it was an own goal". */
export const OUTCOME_WORDS: Record<Call, string> = { hit: "it was a hit", miss: "it missed", own: "it was an own goal" };
/** An own goal is rare, so a right call on one is worth more. */
export const POINTS: Record<Call, number> = { hit: 1, miss: 1, own: 3 };
/** After the turn key moves on, health lost is still the last turn's for this long. */
export const SETTLE_MS = 1500;

/** A call that has been scored. `outcome`: what really happened. */
export interface CallEvent { type: "call"; turn: string; call: Call; outcome: Call; right: boolean; points: number }

export interface CallState {
  /** The other team's turn that can be called, or null: nothing to call now. */
  turn: string | null;
  call: Call | null;
  /** The first shot has appeared (or damage has been seen): the call cannot change. */
  locked: boolean;
  /** The latest scored call, until the next one is scored. */
  last: CallEvent | null;
}

interface Tally {
  turn: string;
  call: Call | null;
  shooter: string | null;
  own: number;       // health the shooter's own team lost
  other: number;     // health the other teams lost
  due: number | null;
}

const serialOf = (turn: string) => turn.split(":")[0]!;

/** What a turn came to: any other team hurt is a hit, only the shooter's own team hurt an own goal, nothing a miss. */
export function outcomeOf(own: number, other: number): Call {
  return other > 0 ? "hit" : own > 0 ? "own" : "miss";
}

export class CallIt {
  private match = "";
  private cur: Tally | null = null;
  private closing: Tally | null = null;
  private switched = 0;
  private locked = false;
  private boomBase = 0;
  private world: World | null = null;
  private hp: Map<string, { team: Id; name: string; hp: number }> | null = null;
  private last: CallEvent | null = null;
  private listeners = new Set<() => void>();
  private shown = "";

  get state(): CallState {
    const c = this.cur;
    return { turn: this.open() ? c!.turn : null, call: c?.call ?? null, locked: this.locked, last: this.last };
  }

  subscribe(f: () => void) {
    this.listeners.add(f);
    return () => void this.listeners.delete(f);
  }

  /** The player's call for the turn that is on. False when it cannot be taken: no turn to call, or the shot is away. */
  choose(call: Call): boolean {
    if (!this.open() || this.locked || !CALLS.includes(call)) return false;
    this.cur!.call = call;
    this.changed();
    return true;
  }

  private canCall = false;
  private open() { return !!this.cur && this.canCall; }

  /** Call with every new view. Returns the calls scored by it. */
  feed(view: View, now: number): CallEvent[] {
    const out: CallEvent[] = [];
    if (view.link !== "ready" || (view.status && view.status.game !== "match")) {
      if (view.status && view.status.game !== "match") this.leave(out);
      this.tickInto(now, out);
      this.render();
      return out;
    }
    const t = view.turn, w = view.world;
    if (t && this.match && serialOf(t.turn) !== this.match) this.reset();
    if (t) this.match = serialOf(t.turn);
    if (t && (!this.cur || this.cur.turn !== t.turn)) {
      if (this.cur?.call) this.closing = { ...this.cur, due: now + SETTLE_MS };
      this.cur = { turn: t.turn, call: null, shooter: null, own: 0, other: 0, due: null };
      this.switched = now;
      this.locked = false;
      this.boomBase = Math.max(0, ...view.booms.map((b) => b.n));
    }
    const c = this.cur;
    if (t && c && w) this.watch(view, w, t.yours, t.phase, now);
    this.tickInto(now, out);
    this.render();
    return out;
  }

  /** Call now and then: scores a call whose turn has ended. */
  tick(now: number): CallEvent[] {
    const out: CallEvent[] = [];
    this.tickInto(now, out);
    return out;
  }

  private tickInto(now: number, out: CallEvent[]) {
    const c = this.closing;
    if (c && c.due !== null && now >= c.due) {
      this.closing = null;
      const e = this.score(c);
      if (e) out.push(e);
    }
  }

  private score(c: Tally): CallEvent | null {
    if (!c.call) return null;
    // Health was lost but nobody knows who played: nothing to say about it.
    if (c.shooter === null && (c.own || c.other)) return null;
    const outcome = outcomeOf(c.own, c.other);
    const right = outcome === c.call;
    const e: CallEvent = { type: "call", turn: c.turn, call: c.call, outcome, right, points: right ? POINTS[outcome] : 0 };
    this.last = e;
    this.changed();
    return e;
  }

  private watch(view: View, w: World, yours: boolean, phase: string, now: number) {
    const c = this.cur!;
    this.canCall = !yours && phase !== "done";
    // The team that plays: the worm whose turn it is, unless that is the player's team (a stale mark from their last turn).
    if (!yours && !this.locked) {
      const mine = w.teams.find((x) => x.yours);
      const active = w.worms.find((x) => x.active);
      if (active && !(mine && same(active.team, mine.id))) c.shooter = String(active.team);
    }
    const before = this.world;
    this.world = w;
    const next = new Map(w.worms.map((x) => [String(x.id), { team: x.team, name: x.name, hp: x.hp }]));
    const old = this.hp;
    this.hp = next;
    if (!yours && !this.locked && !this.canCall) this.locked = true;
    // The first shell in the air, or a boom, closes the call.
    if (!yours && !this.locked && (view.things.some((x) => x.kind === "shot") || view.booms.some((b) => b.n > this.boomBase))) {
      this.locked = true;
      this.changed();
    }
    if (!old || before === w || !next.size) return;
    const healed = [...next].filter(([id, x]) => old.has(id) && x.hp > old.get(id)!.hp).length;
    const renamed = [...next].some(([id, x]) => old.has(id) && old.get(id)!.name !== x.name);
    if (healed > 2 || renamed) return;
    // Just after the turn key moves on, what arrives is still the last turn's doing.
    const late = this.closing && now - this.switched < SETTLE_MS && phase !== "acting";
    const tally = late ? this.closing! : c;
    let hurt = false;
    for (const [id, was] of old) {
      const lost = was.hp - (next.get(id)?.hp ?? 0);
      if (lost <= 0) continue;
      hurt = true;
      if (tally.shooter !== null && same(was.team, tally.shooter)) tally.own += lost;
      else tally.other += lost;
    }
    if (hurt && tally === c && !yours && !this.locked) { this.locked = true; this.changed(); }
  }

  private render() {
    const key = `${this.cur?.turn}|${this.cur?.call}|${this.locked}|${this.canCall}|${this.last?.turn}`;
    if (key !== this.shown) this.changed();
  }

  private changed() {
    this.shown = `${this.cur?.turn}|${this.cur?.call}|${this.locked}|${this.canCall}|${this.last?.turn}`;
    for (const f of this.listeners) f();
  }

  /** The match is over: its last calls are scored with what was seen of them (the turn that ended it has no next turn to
   *  close it), a call still open is dropped, then everything is forgotten. */
  private leave(out: CallEvent[]) {
    const ended = [this.closing, this.cur?.call && this.locked ? this.cur : null];
    for (const c of ended) {
      const e = c && this.score(c);
      if (e) out.push(e);
    }
    this.reset();
  }

  private reset() {
    this.match = "";
    this.last = null;
    this.cur = this.closing = null;
    this.locked = false;
    this.world = null;
    this.hp = null;
    this.canCall = false;
  }
}

/** The one the app uses: the juice layer feeds it, the waiting screen reads it. */
export const callIt = new CallIt();
