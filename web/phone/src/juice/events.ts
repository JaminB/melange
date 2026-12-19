// What happened in the match, worked out from successive views of the session. Nothing is guessed: damage and deaths
// come from real hp changes, a level only from the PC after this phone's answer (or a finished turn without one), and
// "no damage" only once the next turn has started. No DOM, so node --test drives it.
import { type Id, same, type World } from "../app/messages";
import { namedGains } from "../app/arsenal";
import { pickupText } from "../app/text";
import type { CallEvent } from "../app/callit";
import type { View } from "../app/session";

/** enemy/self/friend: on this phone's turn. mine/other: on somebody else's. */
export type Who = "enemy" | "self" | "friend" | "mine" | "other";

export interface Summary {
  type: "summary";
  turn: string;
  /** Enemy hp taken on this turn. */
  dealt: number;
  kills: number;
  /** Distinct enemy worms hurt. */
  victims: number;
  selfHurt: number;
  friendHurt: number;
  /** null: the PC sent no result, so nothing is said about the shot. */
  fired: boolean | null;
  arrived: boolean;
  level: number | null;
  /** Own turns in a row with enemy damage, this one included. */
  hitStreak: number;
}

export type Happening =
  | { type: "turnStart"; turn: string }
  | { type: "reveal"; turn: string; level: number; streak: number }
  | { type: "damage"; who: Who; worm: Id; name: string; amount: number; dead: boolean }
  | { type: "heal"; worm: Id; name: string; amount: number; mine: boolean }
  | { type: "combo"; count: number }
  | { type: "wipe"; won: boolean }
  | { type: "order"; ok: boolean }
  | { type: "pickup"; turn: string; text: string; health: number; gained: string }
  | CallEvent
  | Summary;

/** After the next turn starts, the last one's tally is closed this much later. */
export const SETTLE_MS = 1500;
/** With no next turn (the last one of a match), this long after the result. */
export const DONE_MS = 12_000;

interface Seen { team: Id; name: string; hp: number; mine: boolean }

interface Tally {
  turn: string;
  yours: boolean;
  worm: Id | null;
  dealt: number;
  kills: number;
  victims: Set<string>;
  selfHurt: number;
  friendHurt: number;
  fired: boolean | null;
  arrived: boolean;
  level: number | null;
  /** The worms were seen while this turn ran, so "nothing was hit" can be said. */
  watched: boolean;
  /** When to close it; null while it is still running. */
  due: number | null;
}

const serialOf = (turn: string) => turn.split(":")[0];

export class Tracker {
  private worms: Map<string, Seen> | null = null;
  private world: World | null = null;
  private current: Tally | null = null;
  private closing: Tally | null = null;
  private switched = 0;
  private match = "";
  private live = new Set<string>();     // turns seen before they were over
  private revealed = new Set<string>();
  private order = "";
  private picked = new Set<string>();   // turns whose pickup has been told
  private started = "";                 // the last turn announced as the player's
  private hitStreak = 0;
  private goodStreak = 0;
  private wiped = false;

  /** Call with every new view. */
  feed(view: View, now: number): Happening[] {
    const out: Happening[] = [];
    // Out of touch, or out of the match: what changes meanwhile cannot be laid at any turn's door.
    if (view.link !== "ready" || (view.status && view.status.game !== "match")) {
      this.forget(view.status !== null && view.status.game !== "match");
      return out;
    }
    this.turns(view, now, out);
    this.damage(view, now, out);
    this.grade(view, out);
    const o = view.order;
    if (o && o.ok !== null && this.order !== o.id) {
      this.order = o.id;
      out.push({ type: "order", ok: o.ok });
    }
    out.push(...this.tick(now));
    return out;
  }

  /** Call now and then: closes the tally of a turn that has ended. */
  tick(now: number): Happening[] {
    const out: Happening[] = [];
    if (this.closing && now >= this.closing.due!) {
      this.summarise(this.closing, out);
      this.closing = null;
    }
    const c = this.current;
    if (c && c.due !== null && now >= c.due) {
      this.summarise(c, out);
      this.current = { ...c, yours: false, due: null };
    }
    return out;
  }

  private forget(matchOver: boolean) {
    this.worms = null;
    this.world = null;
    this.current = this.closing = null;
    if (matchOver) {
      this.match = "";
      this.hitStreak = this.goodStreak = 0;
      this.wiped = false;
      this.started = "";
      this.live.clear();
      this.revealed.clear();
      this.picked.clear();
    }
  }

  private turns(view: View, now: number, out: Happening[]) {
    const t = view.turn;
    if (!t) return;
    if (this.match && serialOf(t.turn) !== this.match) this.forget(true);
    this.match = serialOf(t.turn);
    if (t.phase !== "done") this.live.add(t.turn);
    if (!this.current || this.current.turn !== t.turn) {
      const before = this.current;
      if (before?.yours) {
        if (this.closing) this.summarise(this.closing, out);
        this.closing = { ...before, due: now + SETTLE_MS };
      }
      this.current = {
        turn: t.turn, yours: t.yours, worm: null, dealt: 0, kills: 0, victims: new Set(), selfHurt: 0, friendHurt: 0,
        fired: null, arrived: false, level: null, watched: false, due: null,
      };
      this.switched = before ? now : 0;
    }
    if (t.yours && t.phase === "ordering" && this.started !== t.turn) {
      this.started = t.turn;
      out.push({ type: "turnStart", turn: t.turn });
    }
    const c = this.current;
    if (c.yours && view.options?.turn === c.turn) c.worm = view.options.worm;
    if (c.yours && t.phase === "done" && c.due === null && this.live.has(c.turn)) c.due = now + DONE_MS;
    const r = view.result;
    if (r && this.live.has(r.turn) && !this.picked.has(r.turn) && pickupText(r)) {
      this.picked.add(r.turn);
      const got = r.gained[0];
      out.push({ type: "pickup", turn: r.turn, text: pickupText(namedGains(r, view.arsenal ?? [])), health: r.health, gained: got ? got.id || got.name : "" });
    }
    if (r) {
      for (const tally of [this.current, this.closing]) {
        if (!tally || tally.turn !== r.turn) continue;
        tally.fired = r.fired;
        tally.arrived = r.arrived;
        tally.level = r.level;
      }
    }
  }

  private damage(view: View, now: number, out: Happening[]) {
    const world = view.world;
    if (!world) {
      this.worms = null;
      this.world = null;
      return;
    }
    if (this.current && this.worms) this.current.watched = true;
    if (world === this.world) return;
    this.world = world;
    const mine = (team: Id) => world.teams.some((t) => t.yours && same(t.id, team));
    const next = new Map<string, Seen>(world.worms.map((w) => [String(w.id), { team: w.team, name: w.name, hp: w.hp, mine: mine(w.team) }]));
    const before = this.worms;
    this.worms = next;
    if (!before || !next.size) return;
    // Several worms healing at once, or a slot changing hands, is another match: start again from here.
    const healed = [...next].filter(([id, w]) => before.has(id) && w.hp > before.get(id)!.hp).length;
    const renamed = [...next].some(([id, w]) => before.has(id) && before.get(id)!.name !== w.name);
    if (healed > 2 || renamed) return;

    // Just after the turn key moves on, what arrives is still the last turn's doing.
    const late = this.closing && this.switched && now - this.switched < SETTLE_MS && view.turn?.phase !== "acting";
    const tally = late ? this.closing : this.current;
    for (const [id, was] of before) {
      const is = next.get(id);
      const amount = was.hp - (is?.hp ?? 0);
      if (amount < 0) out.push({ type: "heal", worm: id, name: was.name, amount: -amount, mine: was.mine });
      if (amount <= 0) continue;
      const dead = !is;
      let who: Who = was.mine ? "mine" : "other";
      if (tally?.yours) who = !was.mine ? "enemy" : same(id, tally.worm) ? "self" : "friend";
      out.push({ type: "damage", who, worm: id, name: was.name, amount, dead });
      if (!tally?.yours) continue;
      if (who === "enemy") {
        tally.dealt += amount;
        if (dead) tally.kills++;
        if (!tally.victims.has(id)) {
          tally.victims.add(id);
          if (tally.victims.size > 1) out.push({ type: "combo", count: tally.victims.size });
        }
      } else if (who === "self") tally.selfHurt += amount;
      else tally.friendHurt += amount;
    }
    const alive = (m: Map<string, Seen>, own: boolean) => [...m.values()].some((w) => w.mine === own);
    if (!this.wiped && alive(before, true) && alive(before, false) && alive(next, true) !== alive(next, false)) {
      this.wiped = true;
      out.push({ type: "wipe", won: alive(next, true) });
    }
  }

  private grade(view: View, out: Happening[]) {
    const reveal = (turn: string, level: number) => {
      if (this.revealed.has(turn)) return;
      this.revealed.add(turn);
      this.goodStreak = level >= 5 ? this.goodStreak + 1 : 0;
      out.push({ type: "reveal", turn, level, streak: this.goodStreak });
    };
    // Only after this phone's own answer: after a reload the PC repeats the level, and that is not news.
    const g = view.graded;
    if (g && view.answer?.message.turn === g.turn) reveal(g.turn, g.level);
    const r = view.result;
    if (r && r.reason === "no_answer" && this.live.has(r.turn) && view.turn?.turn === r.turn) reveal(r.turn, r.level);
  }

  private summarise(t: Tally, out: Happening[]) {
    // Nothing seen of the turn (it was over before the app looked): say nothing about it.
    if (t.fired === null && !t.dealt && !t.selfHurt && !t.friendHurt) return;
    if (!t.watched) return;
    this.hitStreak = t.dealt ? this.hitStreak + 1 : 0;
    out.push({
      type: "summary", turn: t.turn, dealt: t.dealt, kills: t.kills, victims: t.victims.size, selfHurt: t.selfHurt,
      friendHurt: t.friendHurt, fired: t.fired, arrived: t.arrived, level: t.level, hitStreak: this.hitStreak,
    });
  }
}
