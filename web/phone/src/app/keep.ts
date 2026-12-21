// Where this phone keeps its small notes. While it visits another player's PC as a guest (protocol section 15), what
// belongs to a match or a player goes under names of its own, so nothing of the visit mixes with the phone's own PC. What
// is about the person or the phone (sound, notifications, "how a turn works" seen) is not named through here: it is shared.
const PREFIX = "visit.";
let visiting = false;

export function setVisiting(on: boolean) { visiting = on; }
export const keptAs = (key: string) => (visiting ? PREFIX + key : key);

/** Everything a visit left in the phone's small notes. */
export function forgetVisitNotes() {
  for (const of of [() => localStorage, () => sessionStorage]) {
    try {
      const store = of();
      for (const k of Object.keys(store)) if (k.startsWith(PREFIX)) store.removeItem(k);
    } catch { /* storage off: nothing kept */ }
  }
}

const NAME = "melange.my-name";
/** The name this person gave last, for the next time they are asked. */
export const myName = () => { try { return localStorage.getItem(NAME) ?? ""; } catch { return ""; } };
export const keepMyName = (name: string) => { try { localStorage.setItem(NAME, name); } catch { /* asked again, then */ } };
