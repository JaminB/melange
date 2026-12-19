// The player's choices for a local match (protocol section 14), kept on this phone. The defaults are a match that starts
// with one tap; a choice that the PC no longer offers falls back to them.
import type { LocalOptions, LocalPicks, Seat, Seats } from "./messages";

export const DEFAULTS: LocalPicks = { opponents: 1, skill: 2, worms: 4, mode: "", map: "" };
/** What is kept: the choices, and apart from them `party`, the opponents when others play along (0: just us). */
export type KeptPicks = Partial<LocalPicks> & { party?: number };
export const SKILLS = ["Easy", "Medium", "Hard"] as const;
/** Sizes of a team that are offered; what does not fit the match is left out. */
const SIZES = [1, 2, 3, 4, 6, 8];
const KEY = "melange.local-match";

const whole = (v: unknown, from: number, to: number, or: number) => (Number.isInteger(v) && (v as number) >= from && (v as number) <= to ? (v as number) : or);

/** Sizes that fit a match of `people` (one per phone) and `opponents` teams. */
export function sizes(opponents: number, o: LocalOptions | null, people = 1): number[] {
  const most = Math.min(o?.wormsMax ?? 8, Math.floor((o?.wormsTotal ?? 16) / (opponents + people)));
  return SIZES.filter((n) => n <= most);
}

/** How many teams the computer can play: at least one against a person alone, and four teams in all. */
export const opponentChoices = (guests: number) => [0, 1, 2, 3].filter((n) => n >= (guests ? 0 : 1) && n + guests + 1 <= 4);

/** What can be sent: every field in range, and only a map and a mode the PC named (when it has). */
export function fit(p: KeptPicks | null | undefined, o: LocalOptions | null, guests = 0): LocalPicks {
  const q = p && typeof p === "object" ? p : {};
  const opponents = guests ? Math.min(whole(q.party, 0, 3, 0), 3 - guests) : whole(q.opponents, 1, 3, DEFAULTS.opponents);
  const some = sizes(opponents, o, guests + 1), asked = whole(q.worms, 1, 8, DEFAULTS.worms);
  const id = (v: unknown, all: { id: string }[] | undefined) => (typeof v === "string" && v && (!all || all.some((x) => x.id === v)) ? v : "");
  return {
    opponents, skill: whole(q.skill, 1, 3, DEFAULTS.skill), worms: some.filter((n) => n <= asked).at(-1) ?? 1,
    mode: id(q.mode, o?.modes), map: id(q.map, o?.maps),
  };
}

/** A choice made while `guests` play along, put with what is kept. The choices for playing alone are not touched by what
 *  had to fit more people. */
export function choose(kept: KeptPicks | null, patch: Partial<LocalPicks>, o: LocalOptions | null, guests: number): KeptPicks {
  const { party } = kept ?? {};
  if (!guests) return { ...fit({ ...fit(kept, o), ...patch }, o), ...(party === undefined ? {} : { party }) };
  const { opponents, ...rest } = patch;
  return { ...kept, ...rest, ...(opponents === undefined ? {} : { party: opponents }) };
}

// Guests who sit the next match out, until this page is closed. Everybody else who is connected plays.
const out = new Set<number>();
export const setPlays = (seat: number, on: boolean) => void (on ? out.delete(seat) : out.add(seat));
/** Those who are gone are forgotten: whoever gets their number next plays, like everybody new. */
export const keepPlays = (all: Seat[]) => { for (const n of out) if (!all.some((s) => s.seat === n)) out.delete(n); };
export const plays = (s: Seat) => s.online && !out.has(s.seat);
/** Who plays along in the next match; nobody on a PC that cannot. */
export const playersOf = (seats: Seats | null): Seat[] => (seats?.can ? seats.list.filter(plays).slice(0, 3) : []);
/** A guest in words: as the PC calls them (the same as on their team), or by an older PC's list. */
export const seatWords = (s: Seat, all: Seat[]) => s.label || s.name || `Player ${all.findIndex((x) => x.seat === s.seat) + 2}`;

// Who played along in the last match started from here, so that the same again is not quietly another match.
const PARTY = "melange.last-party";
export interface Player { seat: number; name: string }
export function keepParty(all: Player[]) {
  try { if (all.length) localStorage.setItem(PARTY, JSON.stringify(all)); else localStorage.removeItem(PARTY); } catch { /* not asked about, then */ }
}
export function lastParty(): Player[] {
  try {
    const v: unknown = JSON.parse(localStorage.getItem(PARTY) ?? "[]");
    return Array.isArray(v) ? v.filter((p) => Number.isInteger(p?.seat) && typeof p.name === "string").slice(0, 3) : [];
  } catch { return []; }
}
/** Somebody the first player sent away is not missed. */
export const unmiss = (seat: number) => keepParty(lastParty().filter((p) => p.seat !== seat));
/** Who of the last match is not connected now, by name. Somebody who came in again has another seat, and is the same player. */
export function missing(party: Player[], seats: Seats | null): string[] {
  if (!seats) return [];
  const here = new Set(seats.list.filter((s) => s.online).map((s) => seatWords(s, seats.list)));
  return party.flatMap((p) => {
    const now = seats.list.find((s) => s.seat === p.seat);
    const name = now ? seatWords(now, seats.list) : p.name;
    return now?.online || here.has(name) ? [] : [name];
  });
}
/** "Sam isn't connected. Start without them?" */
export const missingWords = (names: string[]) =>
  `${names.length > 1 ? `${names.slice(0, -1).join(", ")} and ${names.at(-1)} aren't` : `${names[0]} isn't`} connected. Start without them?`;

export function loadPicks(): KeptPicks | null {
  try { return JSON.parse(localStorage.getItem(KEY) ?? "null") as KeptPicks | null; } catch { return null; }
}
export function savePicks(p: KeptPicks) {
  try { localStorage.setItem(KEY, JSON.stringify(p)); } catch { /* this time only */ }
}

/** The match in one line. `names`: who plays along. */
export function picksWords(p: LocalPicks, o: LocalOptions | null, names: string[] = []): string {
  const mode = o?.modes.find((m) => m.id === p.mode)?.title;
  const map = o?.maps.find((m) => m.id === p.map)?.title;
  const who = names.length ? [`You${names.length > 1 ? `, ${names.slice(0, -1).join(", ")}` : ""} and ${names.at(-1)}`] : [];
  return [...who, p.opponents ? `${p.opponents} ${p.opponents === 1 ? "opponent" : "opponents"}, ${SKILLS[p.skill - 1]!.toLowerCase()}` : "just us", `${p.worms} ${p.worms === 1 ? "worm" : "worms"} each`,
    ...(mode && mode !== o!.modes[0]?.title ? [mode] : []), map ?? "surprise map"].join(" · ");
}
