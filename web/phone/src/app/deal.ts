// The matches dealt on the party screen (protocol section 15, "The table"): three to pick from, never anything the PC did not
// name, and never more worms than it lets into a match.
import { DEFAULTS, opponentChoices, sizes } from "./localPicks";
import type { LocalOptions, TableCard } from "./messages";

/** Ids, as `local.start` takes them; "" is a surprise map and the standard kind. */
export interface Card { map: string; mode: string; worms: number; opponents: number; skill: number }

const key = (c: Card) => [c.map, c.mode, c.worms, c.opponents].join("\n");

/**
 * Three cards, or one surprise card while it is not known what the PC can play. The first is the standard kind, the last one
 * has a surprise map; another kind turns up on the others now and then. `last`: the cards before these, which do not come
 * again as long as there are others. `skill` is the middle one: the screen puts the host's own choice there.
 */
export function dealCards(o: LocalOptions | null, guests: number, last: Card[] = [], random: () => number = Math.random): Card[] {
  const pick = <T,>(all: T[]): T => all[Math.min(all.length - 1, Math.floor(random() * all.length))]!;
  const people = Math.max(0, Math.min(3, guests));
  const teams = opponentChoices(people);
  const card = (map: string, mode: string): Card => {
    // Mostly the fewest computer teams; now and then one more.
    const opponents = teams.length > 1 && random() < 0.3 ? teams[1]! : teams[0]!;
    const fit = sizes(opponents, o, people + 1);
    const usual = fit.filter((n) => n >= 2 && n <= 4);
    return { map, mode, worms: pick(usual.length ? usual : fit.length ? fit : [1]), opponents, skill: DEFAULTS.skill };
  };
  if (!o || (!o.maps.length && !o.modes.length)) {
    const c = card("", "");
    return [{ ...c, opponents: teams[0]!, worms: sizes(teams[0]!, o, people + 1).filter((n) => n <= DEFAULTS.worms).at(-1) ?? 1 }];
  }
  const maps = new Set(o.maps.map((m) => m.id)), before = new Set(last.map(key));
  for (const c of last) maps.delete(c.map);
  const fresh = [...maps], all = o.maps.map((m) => m.id), kinds = o.modes.slice(1).map((m) => m.id);
  const out: Card[] = [];
  for (let i = 0; i < 3; i++) {
    let c: Card | null = null;
    // A few tries at one that is neither on the table nor was just now; with little to choose from, what there is.
    for (let t = 0; t < 12; t++) {
      const left = fresh.filter((m) => !out.some((x) => x.map === m));
      const map = i === 2 || !all.length ? "" : pick(left.length ? left : all);
      const next = card(map, i > 0 && kinds.length && random() < 0.5 ? pick(kinds) : "");
      c = next;
      if (!before.has(key(next)) && !out.some((x) => key(x) === key(next))) break;
    }
    out.push(c!);
  }
  return out;
}

/** With titles, as the table shows it. */
export function cardWords(c: Card, o: LocalOptions | null): TableCard {
  const mode = o?.modes.find((m) => m.id === c.mode);
  return {
    map: o?.maps.find((m) => m.id === c.map)?.title ?? "",
    mode: mode && mode.id !== o!.modes[0]?.id ? mode.title : "",
    worms: c.worms, opponents: c.opponents,
  };
}
