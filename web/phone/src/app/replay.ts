// Replay and "what did I miss". The phone keeps the last few turns as a short list of frames (where everything was, the
// shells in the air, the booms) so a turn can be watched again at double speed, and it remembers what it last saw so that
// coming back to it can say in words what changed. Built only from the messages the app already gets; no DOM, so
// node --test drives it. The buffer is capped: a few turns, a few frames each, and nothing is kept while the app is hidden.
import { type Boom, same, type Thing, type World } from "./messages";
import type { View } from "./session";

/** One moment of a turn. `t`: milliseconds into the turn, with long quiet stretches squeezed (see GAP_MS). */
export interface Frame { t: number; world: World; shots: Thing[]; booms: Boom[] }
export interface TurnFrames { turn: string; label: string; frames: Frame[] }

/** How many turns are kept, and the most frames in one turn. Together they are the whole memory cap. */
export const KEEP_TURNS = 4;
export const MAX_FRAMES = 150;
/** At most this many shells in one frame. */
const MAX_SHOTS = 12;
/** A quiet stretch longer than this is played as this long: nobody wants to watch a worm think. */
export const GAP_MS = 500;
/** The speed of a replay. */
export const SPEED = 2;
/** The pause between two turns of a replay, in replay time. */
export const BETWEEN_MS = 600;

const serialOf = (turn: string) => turn.split(":")[0]!;

/** Whether `b` shows something that `a` does not: a worm moved or lost health, a shell moved, a new boom. */
function differs(a: Frame, w: World, shots: Thing[], booms: Boom[]): boolean {
  if (booms.length) return true;
  if (a.world.worms.length !== w.worms.length || a.shots.length !== shots.length) return true;
  const old = new Map(a.world.worms.map((x) => [String(x.id), x]));
  for (const x of w.worms) {
    const o = old.get(String(x.id));
    if (!o || o.hp !== x.hp || Math.hypot(o.x - x.x, o.z - x.z) > 0.03) return true;
  }
  return shots.some((s, i) => Math.hypot(s.x - a.shots[i]!.x, s.z - a.shots[i]!.z) > 0.03);
}

export class ReplayBuffer {
  private match = "";
  private list: (TurnFrames & { last: number; booms: number })[] = [];
  private boomSeen = 0;

  /** Call with every new view. `label` says whose turn it is. Nothing is recorded while the app is not on screen. */
  record(view: View, now: number, visible: boolean, label = ""): void {
    const t = view.turn, w = view.world;
    if (!t || !w || !w.worms.length) return;
    if (this.match && serialOf(t.turn) !== this.match) this.clear();
    this.match = serialOf(t.turn);
    const fresh = view.booms.filter((b) => b.n > this.boomSeen);
    for (const b of view.booms) this.boomSeen = Math.max(this.boomSeen, b.n);
    if (!visible || view.link !== "ready") return;
    let cur = this.list.at(-1);
    if (!cur || cur.turn !== t.turn) {
      cur = { turn: t.turn, label, frames: [], last: now, booms: 0 };
      this.list.push(cur);
      if (this.list.length > KEEP_TURNS) this.list.shift();
    }
    if (label) cur.label = label;
    const shots = view.things.filter((x) => x.kind === "shot").slice(0, MAX_SHOTS);
    const last = cur.frames.at(-1);
    if (last && !differs(last, w, shots, fresh)) return;
    const at = last ? last.t + Math.min(GAP_MS, Math.max(0, now - cur.last)) : 0;
    cur.last = now;
    cur.frames.push({ t: at, world: w, shots, booms: fresh });
    if (cur.frames.length > MAX_FRAMES) cur.frames = thin(cur.frames);
  }

  /** The turns worth replaying (two frames or more), oldest first. */
  turns(): TurnFrames[] {
    return this.list.filter((x) => x.frames.length >= 2).map(({ turn, label, frames }) => ({ turn, label, frames }));
  }

  /** How many frames are held, for tests and the memory cap. */
  size(): number { return this.list.reduce((n, x) => n + x.frames.length, 0); }

  clear() {
    this.list = [];
    this.match = "";
    this.boomSeen = 0;
  }
}

/** Every other frame goes, but the first and last stay and booms are never lost: a thinned frame hands its booms on. */
function thin(frames: Frame[]): Frame[] {
  const out: Frame[] = [];
  let carry: Boom[] = [];
  frames.forEach((f, i) => {
    if (i % 2 === 0 || i === frames.length - 1) {
      out.push(carry.length ? { ...f, booms: [...carry, ...f.booms] } : f);
      carry = [];
    } else carry = [...carry, ...f.booms];
  });
  return out;
}

/** A replay as one timeline in replay time: which turn and which frame are showing at `ms`, and when it is over. */
export function timeline(turns: TurnFrames[]) {
  const starts: number[] = [];
  let total = 0;
  for (const t of turns) {
    starts.push(total);
    total += (t.frames.at(-1)?.t ?? 0) + BETWEEN_MS;
  }
  return {
    total,
    at(ms: number): { turn: number; frame: Frame; into: number } | null {
      if (!turns.length || ms >= total) return null;
      let i = starts.length - 1;
      while (i > 0 && starts[i]! > ms) i--;
      const into = ms - starts[i]!, frames = turns[i]!.frames;
      let k = 0;
      while (k + 1 < frames.length && frames[k + 1]!.t <= into) k++;
      return { turn: i, frame: frames[k]!, into };
    },
  };
}

// ---------------------------------------------------------------- "While you were away"

/** What was last seen of the match: each team's health and every worm still standing. */
export interface Seen {
  teams: { id: string; name: string; yours: boolean; hp: number }[];
  worms: { id: string; name: string; team: string; hp: number }[];
}

export function seenOf(w: World): Seen {
  return {
    teams: w.teams.map((t) => ({ id: String(t.id), name: t.name, yours: t.yours, hp: w.worms.filter((x) => same(x.team, t.id)).reduce((a, x) => a + x.hp, 0) })),
    worms: w.worms.map((x) => ({ id: String(x.id), name: x.name, team: String(x.team), hp: x.hp })),
  };
}

/**
 * What changed since `before`, as short phrases: "Red lost 40", "Blue's Paul is out". Empty when nothing did, or when the
 * match looks like another one (worms healing all over, or a different set of teams).
 */
export function awayPhrases(before: Seen, now: World): string[] {
  const after = seenOf(now);
  if (!after.worms.length) return [];
  const same_ = before.teams.length === after.teams.length && before.teams.every((t) => after.teams.some((u) => u.id === t.id && u.name === t.name));
  if (!same_) return [];
  const was = new Map(before.worms.map((x) => [x.id, x]));
  if (after.worms.filter((x) => (was.get(x.id)?.hp ?? x.hp) < x.hp).length > 2) return [];
  const name = (id: string) => before.teams.find((t) => t.id === id);
  const out: string[] = [];
  for (const t of before.teams) {
    const lost = t.hp - (after.teams.find((u) => u.id === t.id)?.hp ?? 0);
    if (lost > 0) out.push(`${t.yours ? "You" : t.name} lost ${lost}`);
  }
  const standing = new Set(after.worms.filter((x) => x.hp > 0).map((x) => x.id));
  for (const x of before.worms) {
    if (x.hp <= 0 || standing.has(x.id)) continue;
    const t = name(x.team);
    out.push(t?.yours ? `Your ${x.name} is out` : `${t ? `${t.name}'s ` : ""}${x.name} is out`);
  }
  return out;
}

/** The words for the card, or null when there is nothing to say. */
export function awayText(phrases: string[]): string | null {
  return phrases.length ? `While you were away: ${phrases.join(", ")}.` : null;
}
