// What the player did in a turn (the step they are at, map or video), kept for this tab: a lost connection takes the
// match off the screen and must not lose it. It is kept by turn key, and keys start over when the game restarts, so it
// goes with the match, and by itself after longer than any turn lasts.
import { keptAs } from "./keep";

const KEYS = ["melange.step", "melange-view"] as const;
type Key = (typeof KEYS)[number];
const LIVES_MS = 10 * 60_000;
/** The game at its menu or in a lobby for this long is a match that ended. For a moment it is only the PC finding the game again. */
export const MATCH_OVER_MS = 3000;

export function note(key: Key, turn: string, value: string, now = Date.now()) {
  try { sessionStorage.setItem(keptAs(key), JSON.stringify({ turn, value, at: now })); } catch { /* this screen only */ }
}
/** What was noted for this turn, or null. */
export function noted(key: Key, turn: string | undefined, now = Date.now()): string | null {
  try {
    const n = JSON.parse(sessionStorage.getItem(keptAs(key)) ?? "null") as { turn: string; value: string; at: number } | null;
    return n && turn !== undefined && n.turn === turn && now - n.at < LIVES_MS ? n.value : null;
  } catch { return null; }
}
export function forgetNotes() {
  try { for (const k of KEYS) sessionStorage.removeItem(keptAs(k)); } catch { /* none kept */ }
}
