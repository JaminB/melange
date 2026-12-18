// What the phone has seen of the match so far, for the screens between turns: whose go it is and the turn order, each
// team's health, a short feed of what happened, and the record of the player's own latest turn for its postcard. Built
// only from messages the app already gets (state, things, boom, turn, order); no DOM, so node --test drives it.
import { type Id, same, type World } from "./messages";
import type { View } from "./session";

export interface FeedItem { n: number; kind: "hit" | "out" | "crate" | "water"; text: string; name?: string }
export interface TeamHealth { id: string; name: string; colour: number; yours: boolean; hp: number; max: number }
/** The player's own turn, as seen: where the worm started and went, the booms, the enemy health it took. */
export interface TurnRecord {
  turn: string;
  worm: Id | null;
  start: [number, number] | null;
  trail: [number, number][];
  stops: [number, number][];
  booms: { x: number; z: number; r: number }[];
  dealt: number;
}
export interface MatchSnapshot {
  /** Team ids in their order of play, as far as it has been seen. */
  order: string[];
  /** A whole round has been seen, so the order is known. */
  round: boolean;
  /** The team whose go it is, when known. */
  current: string | null;
  mine: string | null;
  /** Turns until the player's, once a round has been seen; 0 while it is theirs. */
  upIn: number | null;
  teams: TeamHealth[];
  feed: FeedItem[];
  last: TurnRecord | null;
  /** An own turn has started in this match. */
  played: boolean;
}

/** After the turn key moves on, health lost is still the last turn's for this long. */
export const SETTLE_MS = 1500;
const serialOf = (turn: string) => turn.split(":")[0]!;

export class MatchLog {
  private match = "";
  private seq: string[] = [];
  private byTurn = new Map<string, string>();
  private round = false;
  private world: World | null = null;
  private things = new Set<string>();
  private thingsSeen = false;
  private max = new Map<string, number>();
  private feedList: FeedItem[] = [];
  private n = 0;
  private record: TurnRecord | null = null;
  private recordOpen = false;     // the turn it is for is still the current one
  private closedAt = 0;
  private booms = 0;
  private turnKey = "";
  private turnAt = 0;
  private before: string | null = null;   // the team of the turn before this one
  private played = false;

  update(view: View, now: number): MatchSnapshot {
    const t = view.turn, w = view.world;
    if (view.status && view.status.game !== "match") this.reset();
    if (t) {
      if (this.match && serialOf(t.turn) !== this.match) this.reset();
      this.match = serialOf(t.turn);
      if (t.turn !== this.turnKey) {
        if (this.recordOpen) {
          this.recordOpen = false;
          this.closedAt = now;
        }
        this.before = this.byTurn.get(this.turnKey) ?? null;
        this.turnKey = t.turn;
        this.turnAt = now;
      }
    }
    if (t && w) this.learnOrder(t.turn, t.yours, w, now);
    if (t?.yours && t.phase === "ordering" && this.record?.turn !== t.turn) {
      const worm = view.options?.turn === t.turn ? view.options.worm : null;
      const at = w?.worms.find((x) => same(x.id, worm));
      this.record = { turn: t.turn, worm, start: at ? [at.x, at.z] : null, trail: [], stops: [], booms: [], dealt: 0 };
      this.recordOpen = true;
      this.played = true;
    }
    const r = this.record;
    if (r && this.recordOpen && t?.turn === r.turn) {
      // The turn comes before its options: the worm is learnt from them once they are here.
      if (r.worm === null && view.options?.turn === r.turn) r.worm = view.options.worm;
      const order = view.order;
      if (order?.ok && (order.message.turn === r.turn || order.message.turn === "next")) {
        const stops = Array.isArray(order.message.stops) ? order.message.stops as number[][] : order.message.dest ? [order.message.dest as number[]] : [];
        r.stops = stops.map((s) => [s[0]!, s[2]!]);
      }
      const me = w?.worms.find((x) => same(x.id, r.worm));
      if (me && !r.start) r.start = [me.x, me.z];
      if (me && t.phase !== "ordering") {
        const lastAt = r.trail.at(-1) ?? r.start;
        if (!lastAt || Math.hypot(me.x - lastAt[0], me.z - lastAt[1]) > 0.5) r.trail.push([me.x, me.z]);
      }
      for (const b of view.booms) {
        if (b.n <= this.booms) continue;
        if (t.phase !== "ordering") r.booms.push({ x: b.x, z: b.z, r: b.r });
      }
    }
    for (const b of view.booms) this.booms = Math.max(this.booms, b.n);
    if (w) this.diff(w, view, now);
    else this.world = null;
    return this.snapshot(view);
  }

  private reset() {
    this.match = "";
    this.seq = [];
    this.byTurn.clear();
    this.round = false;
    this.world = null;
    this.things.clear();
    this.thingsSeen = false;
    this.max.clear();
    this.feedList = [];
    this.record = null;
    this.recordOpen = false;
    this.turnKey = "";
    this.before = null;
    this.played = false;
  }

  private learnOrder(turn: string, yours: boolean, w: World, now: number) {
    if (this.byTurn.has(turn)) return;
    const mine = w.teams.find((x) => x.yours);
    const active = w.worms.find((x) => x.active);
    let team = active ? String(active.team) : null;
    // A stale "active" from the last turn says nothing: the player's turn is the player's team, anyone else's is not.
    if (yours && mine) team = String(mine.id);
    else if (!yours && mine && team === String(mine.id)) team = null;
    // Nor does anybody else's, just after the turn moved on: the banner would give this turn the last player's name.
    if (!yours && team === this.before && now - this.turnAt < SETTLE_MS) team = null;
    if (team === null) return;
    this.byTurn.set(turn, team);
    if (this.round) return;
    if (this.seq.length >= 2 && this.seq[0] === team) this.round = true;
    else if (!this.seq.includes(team)) this.seq.push(team);
    else this.round = this.seq.length >= 2;
  }

  private diff(w: World, view: View, now: number) {
    const before = this.world;
    this.world = w;
    for (const t of w.teams) {
      const hp = w.worms.filter((x) => same(x.team, t.id)).reduce((a, x) => a + x.hp, 0);
      this.max.set(String(t.id), Math.max(this.max.get(String(t.id)) ?? 0, hp));
    }
    // Crates that appear after the first look are news; the ones there from the start are not.
    const crates = view.things.filter((x) => x.kind === "crate");
    if (this.thingsSeen) {
      for (const c of crates) {
        if (this.things.has(String(c.id))) continue;
        const near = [...w.worms].sort((a, b) => Math.hypot(a.x - c.x, a.z - c.z) - Math.hypot(b.x - c.x, b.z - c.z))[0];
        this.say("crate", near ? `A crate dropped near ${near.name}.` : "A crate dropped.", near?.name);
      }
    }
    if (crates.length || view.things.length) this.thingsSeen = true;
    for (const c of crates) this.things.add(String(c.id));
    if (!before || before === w) return;
    if (before.water !== null && w.water !== null && w.water > before.water + 0.01) this.say("water", "The water rose a little.");
    const old = new Map(before.worms.map((x) => [String(x.id), x]));
    const healed = w.worms.filter((x) => (old.get(String(x.id))?.hp ?? x.hp) < x.hp).length;
    if (healed > 2 || !w.worms.length) return;   // another match loading, not news
    const mine = (team: Id) => !!w.teams.find((x) => same(x.id, team))?.yours;
    const own = this.record && (this.recordOpen || now - this.closedAt < SETTLE_MS) ? this.record : null;
    for (const [id, was] of old) {
      const is = w.worms.find((x) => String(x.id) === id);
      const lost = was.hp - (is?.hp ?? 0);
      if (lost <= 0) continue;
      if (own && !mine(was.team)) own.dealt += lost;
      if (!is) this.say("out", `${was.name} is out!`, was.name);
      else this.say("hit", `${was.name} took ${lost}.`, was.name);
    }
  }

  private say(kind: FeedItem["kind"], text: string, name?: string) {
    this.feedList = [...this.feedList, { n: ++this.n, kind, text, ...(name ? { name } : {}) }].slice(-3);
  }

  private snapshot(view: View): MatchSnapshot {
    const w = view.world, t = view.turn;
    const mine = w?.teams.find((x) => x.yours);
    const mineId = mine ? String(mine.id) : null;
    const current = t ? this.byTurn.get(t.turn) ?? (t.yours ? mineId : null) : null;
    let upIn: number | null = null;
    if (t?.yours) upIn = 0;
    else if (this.round && current && mineId && this.seq.includes(current) && this.seq.includes(mineId)) {
      const n = this.seq.length;
      upIn = (this.seq.indexOf(mineId) - this.seq.indexOf(current) + n) % n;
    }
    const teams: TeamHealth[] = (w?.teams ?? []).map((x) => ({
      id: String(x.id), name: x.name, colour: x.colour, yours: x.yours,
      hp: w!.worms.filter((y) => same(y.team, x.id)).reduce((a, y) => a + y.hp, 0),
      max: this.max.get(String(x.id)) ?? 0,
    }));
    const order = this.round ? this.seq : [...this.seq, ...teams.map((x) => x.id).filter((id) => !this.seq.includes(id))];
    return { order, round: this.round, current, mine: mineId, upIn, teams, feed: this.feedList, last: this.record, played: this.played };
  }
}
