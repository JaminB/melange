// Which side of the app opens: the phone's own PC, or the visit to another player's (protocol section 15). Each has a store
// and a key of its own, and a page is only ever one of them: going to the other side loads the page again.
import type { Saved } from "./store";

export type Side = "own" | "visit" | "install";

export const holds = (s: Saved) => !!(s.paired || s.pending);

/**
 * `code`: the kind of link the app was opened with. `join`: Join was tapped on a friend's invite, which is the own PC's
 * business, and so is a link to a lobby (asked about first, also in a tab). `stay`: the player went back to their own PC in this tab. `visit`: there is one. `tab`: an iPhone's browser tab,
 * which cannot hold the phone's own PC (it only explains how to install) but is fine for a visit.
 */
export function sideFor({ code, join, stay, visit, tab }: { code: "guest" | "own" | "lobby" | null; join: boolean; stay: boolean; visit: boolean; tab: boolean }): Side {
  if (code === "guest") return "visit";
  if (code === "lobby") return "own";
  if (tab) return code === null && visit ? "visit" : "install";
  return code === "own" || join || stay || !visit ? "own" : "visit";
}

const STAY = "melange.stay-own";
export const staying = () => { try { return sessionStorage.getItem(STAY) === "1"; } catch { return false; } };
export function setStaying(on: boolean) {
  try { if (on) sessionStorage.setItem(STAY, "1"); else sessionStorage.removeItem(STAY); } catch { /* the visit opens, then */ }
}

// A guest's link from outside the app (the Camera, a message) joins only after a tap: it must not be enough to open one.
// One read by the app's own scanner was the player's doing, and is let through once, by this tab's own note of it.
const SCANNED = "melange.scanned";
export function markScanned(hash: string) { try { sessionStorage.setItem(SCANNED, hash); } catch { /* asked, then */ } }
export function wasScanned(hash: string): boolean {
  try {
    const is = !!hash && sessionStorage.getItem(SCANNED) === hash;
    sessionStorage.removeItem(SCANNED);
    return is;
  } catch { return false; }
}

// The link of this phone's own party was opened on it: it opens the party screen, and makes nobody a guest of their own PC.
const PARTY = "melange.open-party";
export function wantParty() { try { sessionStorage.setItem(PARTY, "1"); } catch { /* it is a tap away */ } }
/** Once true, for the screen that opens it. */
export function partyWanted(): boolean {
  try {
    const is = sessionStorage.getItem(PARTY) === "1";
    sessionStorage.removeItem(PARTY);
    return is;
  } catch { return false; }
}

/** What the screens of a visit can do. */
export interface Visit {
  /** The phone has a PC of its own to go back to. */
  own: boolean;
  back(): void;
  /** The visit is over: everything of it is deleted. */
  end(): void;
}
