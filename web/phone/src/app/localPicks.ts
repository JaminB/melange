// The player's choices for a local match (protocol section 14), kept on this phone. The defaults are a match that starts
// with one tap; a choice that the PC no longer offers falls back to them.
import type { LocalOptions, LocalPicks } from "./messages";

export const DEFAULTS: LocalPicks = { opponents: 1, skill: 2, worms: 4, mode: "", map: "" };
export const SKILLS = ["Easy", "Medium", "Hard"] as const;
/** Sizes of a team that are offered; what does not fit the match is left out. */
const SIZES = [1, 2, 3, 4, 6, 8];
const KEY = "melange.local-match";

const whole = (v: unknown, from: number, to: number, or: number) => (Number.isInteger(v) && (v as number) >= from && (v as number) <= to ? (v as number) : or);

export function sizes(opponents: number, o: LocalOptions | null): number[] {
  const most = Math.min(o?.wormsMax ?? 8, Math.floor((o?.wormsTotal ?? 16) / (opponents + 1)));
  return SIZES.filter((n) => n <= most);
}

/** What can be sent: every field in range, and only a map and a mode the PC named (when it has). */
export function fit(p: Partial<LocalPicks> | null | undefined, o: LocalOptions | null): LocalPicks {
  const q = p && typeof p === "object" ? p : {};
  const opponents = whole(q.opponents, 1, 3, DEFAULTS.opponents);
  const some = sizes(opponents, o), asked = whole(q.worms, 1, 8, DEFAULTS.worms);
  const id = (v: unknown, all: { id: string }[] | undefined) => (typeof v === "string" && v && (!all || all.some((x) => x.id === v)) ? v : "");
  return {
    opponents, skill: whole(q.skill, 1, 3, DEFAULTS.skill), worms: some.filter((n) => n <= asked).at(-1) ?? 1,
    mode: id(q.mode, o?.modes), map: id(q.map, o?.maps),
  };
}

export function loadPicks(): Partial<LocalPicks> | null {
  try { return JSON.parse(localStorage.getItem(KEY) ?? "null") as Partial<LocalPicks> | null; } catch { return null; }
}
export function savePicks(p: LocalPicks) {
  try { localStorage.setItem(KEY, JSON.stringify(p)); } catch { /* this time only */ }
}

/** The match in one line. */
export function picksWords(p: LocalPicks, o: LocalOptions | null): string {
  const mode = o?.modes.find((m) => m.id === p.mode)?.title;
  const map = o?.maps.find((m) => m.id === p.map)?.title;
  return [`${p.opponents} ${p.opponents === 1 ? "opponent" : "opponents"}, ${SKILLS[p.skill - 1]!.toLowerCase()}`, `${p.worms} ${p.worms === 1 ? "worm" : "worms"} each`,
    ...(mode && mode !== o!.modes[0]?.title ? [mode] : []), map ?? "surprise map"].join(" · ");
}
