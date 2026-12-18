// What the celebration layer and the app's screens tell each other: the award of a turn (for its postcard's stamp) and
// "open the trophy shelf" from the clubhouse. Nothing here writes to the session.
import type { Award } from "./lines";

const awards = new Map<string, Award>();
const listeners = new Set<() => void>();

export function setAward(turn: string, award: Award) {
  awards.set(turn, award);
  for (const f of listeners) f();
}
export const awardOf = (turn: string | undefined): Award | null => (turn ? awards.get(turn) ?? null : null);
export function onAward(f: () => void) {
  listeners.add(f);
  return () => void listeners.delete(f);
}

export const openShelf = () => dispatchEvent(new Event("melange-shelf"));
/** Opens the match report card (the latest one). */
export const openReport = () => dispatchEvent(new Event("melange-report"));
/** Opens the friends list in the clubhouse ("Again?" on a match report with friends). */
export const FRIENDS_EVENT = "melange-friends";
export const openFriends = () => dispatchEvent(new Event(FRIENDS_EVENT));
