// The trophy shelf: what this player has managed on this phone. It only ever adds up; there are no targets, timers,
// daily anything or reminders.
import { keptAs } from "../app/keep";
import type { Happening } from "./events";
import { awardFor } from "./lines";

export interface Shelf {
  /** Trophy or award id to times earned. */
  got: Record<string, number>;
  damage: number;
  kills: number;
  turns: number;
  bestHit: number;
  bestStreak: number;
  /** "Call it" (another team's shots): calls made, right ones, points, the run of right ones now and the best run. */
  callTotal: number;
  callRight: number;
  callPoints: number;
  callStreak: number;
  callBest: number;
  /** The latest match's own tally, for one gentle line on the clubhouse. */
  last?: { match: string; turns: number; damage: number; kills: number };
}

export interface Trophy { id: string; icon: string; name: string; why: string }

export const TROPHIES: Trophy[] = [
  { id: "first-hit", icon: "star", name: "First Bonk", why: "Hurt an enemy worm." },
  { id: "first-kill", icon: "crown", name: "Lawn Mower", why: "Sent an enemy worm home." },
  { id: "god", icon: "brain", name: "Touched the Sky", why: "Found an Expert move." },
  { id: "double", icon: "burst", name: "Two for One", why: "Hurt two worms in one turn." },
  { id: "hundred", icon: "bomb", name: "Demolition Permit", why: "100 damage in one turn." },
  { id: "streak3", icon: "flame", name: "Hot Wiggle", why: "Three turns running with a hit." },
  { id: "trombone", icon: "trumpet", name: "Brass Section", why: "Earned the sad trombone." },
  { id: "oops", icon: "boot", name: "Self-Taught", why: "Hurt your own worm." },
  { id: "victory", icon: "cup", name: "Last Wiggler Standing", why: "Won a match." },
  { id: "call-first", icon: "star", name: "Called It", why: "Called another team's shot right." },
  { id: "call-3", icon: "brain", name: "Crystal Ball", why: "Three calls right in a row." },
  { id: "call-own", icon: "boot", name: "Saw It Coming", why: "Called an own goal." },
];
/** The awards of `awardFor`, for the shelf. */
export const AWARD_NAMES: Record<string, [string, string]> = {
  "own-goal": ["boot", "Golden Own Goal"], crowd: ["burst", "Crowd Pleaser"], bonker: ["crown", "Chief Bonker"],
  "big-bang": ["bomb", "Big Bang Badge"], solid: ["star", "Solid Wallop"], tickle: ["feather", "Gentle Tickle"],
  brain: ["brain", "Wasted Genius"], pacifist: ["daisy", "Peaceful Picnic"], rambler: ["boot", "Country Rambler"],
  "fresh-air": ["cloud", "Fresh Air Award"], "below-zero": ["bomb", "Below Zero Badge"],
};

export const emptyShelf = (): Shelf => ({ got: {}, damage: 0, kills: 0, turns: 0, bestHit: 0, bestStreak: 0, callTotal: 0, callRight: 0, callPoints: 0, callStreak: 0, callBest: 0 });

/** The shelf after `e`, and the trophies earned for the first time. */
export function collect(shelf: Shelf, e: Happening): { shelf: Shelf; fresh: Trophy[] } {
  const next: Shelf = { ...shelf, got: { ...shelf.got } };
  const ids: string[] = [];
  if (e.type === "damage") {
    if (e.who === "enemy") ids.push("first-hit", ...(e.dead ? ["first-kill"] : []));
    if (e.who === "self") ids.push("oops");
  } else if (e.type === "reveal") {
    if (e.level === 6) ids.push("god");
    if (e.level <= 1) ids.push("trombone");
  } else if (e.type === "combo") {
    if (e.count === 2) ids.push("double");
  } else if (e.type === "wipe") {
    if (e.won) ids.push("victory");
  } else if (e.type === "call") {
    next.callTotal++;
    next.callPoints += e.points;
    next.callStreak = e.right ? next.callStreak + 1 : 0;
    next.callBest = Math.max(next.callBest, next.callStreak);
    if (e.right) {
      next.callRight++;
      ids.push("call-first");
      if (next.callStreak >= 3) ids.push("call-3");
      if (e.outcome === "own") ids.push("call-own");
    }
  } else if (e.type === "summary") {
    next.turns++;
    next.damage += e.dealt;
    next.kills += e.kills;
    next.bestHit = Math.max(next.bestHit, e.dealt);
    next.bestStreak = Math.max(next.bestStreak, e.hitStreak);
    const match = e.turn.split(":")[0]!;
    const was = shelf.last?.match === match ? shelf.last : { match, turns: 0, damage: 0, kills: 0 };
    next.last = { match, turns: was.turns + 1, damage: was.damage + e.dealt, kills: was.kills + e.kills };
    if (e.dealt >= 100) ids.push("hundred");
    if (e.hitStreak >= 3) ids.push("streak3");
    ids.push(awardFor(e).id);
  }
  const fresh = TROPHIES.filter((t) => ids.includes(t.id) && !shelf.got[t.id]);
  for (const id of ids) next.got[id] = (next.got[id] ?? 0) + 1;
  return { shelf: next, fresh };
}

const KEY = "melange.trophies";

/** From the phone's storage; anything odd in there is an empty shelf, never a crash. */
export function loadShelf(store: Pick<Storage, "getItem"> | undefined): Shelf {
  try {
    const raw = JSON.parse(store?.getItem(keptAs(KEY)) ?? "null") as Partial<Shelf> | null;
    const shelf = emptyShelf();
    if (!raw || typeof raw !== "object") return shelf;
    for (const k of ["damage", "kills", "turns", "bestHit", "bestStreak", "callTotal", "callRight", "callPoints", "callStreak", "callBest"] as const)
      if (Number.isFinite(raw[k])) shelf[k] = raw[k]!;
    for (const [id, n] of Object.entries(raw.got ?? {})) if (Number.isFinite(n) && n > 0) shelf.got[id] = n;
    const l = raw.last;
    if (l && typeof l.match === "string" && [l.turns, l.damage, l.kills].every(Number.isFinite)) shelf.last = { match: l.match, turns: l.turns, damage: l.damage, kills: l.kills };
    return shelf;
  } catch {
    return emptyShelf();
  }
}

export function saveShelf(store: Pick<Storage, "setItem"> | undefined, shelf: Shelf) {
  try {
    store?.setItem(keptAs(KEY), JSON.stringify(shelf));
  } catch {
    /* no room or a private window: the shelf lasts as long as the page */
  }
}
