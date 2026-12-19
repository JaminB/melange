// Table talk (protocol section 11): the quick lines, which three to offer, what the banner counts while the player is
// busy, and how a received item is shown. Lines travel as ids; the words are this app's own. No DOM, so node --test
// drives it.
import type { Happening } from "../juice/events";
import { cleanText, type ChatItem, PARTY_FROM, type World } from "./messages";
import { PARTY } from "./text";

export type Mood = "lobby" | "idle" | "hurt" | "selfhit" | "hit" | "whiff" | "over";

/** Our own words, in the announcer's voice: they tease the worm, the wind and the luck, never the person. */
export const LINES: Record<string, string> = {
  // at the picnic table
  ready: "Ready when you are!", tea: "One sec, tea.", snacks: "Bring snacks.", "go-easy": "Go easy on me.",
  kettle: "Kettle's on!", scone: "Saved you a scone.",
  // their worm hit mine
  rude: "Rude!", felt: "I felt that from here.", "lucky-wind": "Lucky wind.", grumpy: "My worm is grumpy now.",
  "best-hat": "That was my best hat.",
  // they hurt their own
  bold: "Bold tactic.", "thank-you": "Thank you kindly.", "saw-nothing": "We saw nothing.", "bit-back": "The bazooka bit back!",
  // I hit them
  delivery: "Special delivery!", "not-sorry": "Sorry. Not sorry.", "mind-lawn": "Mind the lawn.", timber: "Timber!",
  // I missed
  "meant-it": "Meant to do that.", "blame-wind": "Blame the wind.", "nobody-saw": "Nobody saw that.", "wind-stole": "The wind stole it!",
  // nothing special
  "your-go": "Your go!", thinking: "Thinking music…", nice: "Nice one!", "good-luck": "Good luck!", "take-time": "Take your time!",
  // the match is over
  gg: "Good game!", again: "Again?", "one-more": "One more.", "after-tea": "Rematch after tea?", "hats-off": "Hats off, both worms.",
};

const SETS: Record<Mood, string[]> = {
  lobby: ["ready", "tea", "snacks", "go-easy", "kettle", "scone"],
  idle: ["your-go", "thinking", "nice", "good-luck", "take-time"],
  hurt: ["rude", "felt", "lucky-wind", "grumpy", "best-hat"],
  selfhit: ["bold", "thank-you", "saw-nothing", "bit-back"],
  hit: ["delivery", "not-sorry", "mind-lawn", "timber"],
  whiff: ["meant-it", "blame-wind", "nobody-saw", "wind-stole"],
  over: ["gg", "again", "one-more", "after-tea", "hats-off"],
};

/** This app's words for a line id, or undefined for an id it does not know (a friend's newer line, or "constructor",
 *  which is not one of ours either). */
export const lineWords = (id: string): string | undefined => (Object.hasOwn(LINES, id) ? LINES[id] : undefined);

/** Three lines for the moment, never the one just sent; always three, topped up from the neutral set. */
export function chips(mood: Mood, lastSent: string | null, seed = 0): string[] {
  const pick = (ids: string[]) => {
    const fresh = ids.filter((id) => id !== lastSent);
    const start = fresh.length ? seed % fresh.length : 0;
    return [...fresh.slice(start), ...fresh.slice(0, start)];
  };
  const out = pick(SETS[mood]).slice(0, 3);
  for (const id of pick(SETS[mood === "lobby" ? "lobby" : "idle"])) if (out.length < 3 && !out.includes(id)) out.push(id);
  return out;
}

/** What just happened decides the mood. The end of the match outlasts everything; a hit on me outranks the rest of a turn. */
export function nextMood(mood: Mood, h: Happening): Mood {
  if (mood === "over") return mood;
  switch (h.type) {
    case "wipe": return "over";
    case "damage":
      if (h.who === "mine") return "hurt";
      if (h.who === "other") return mood === "hurt" ? mood : "selfhit";
      return mood;
    case "summary":
      return h.dealt > 0 ? "hit" : h.fired !== null || h.selfHurt > 0 ? "whiff" : mood;
    case "turnStart":
      return "idle";
    default:
      return mood;
  }
}

export type Mode = "all" | "quick" | "off";
const MODE = "melange.table-talk";
export function loadMode(): Mode {
  try {
    const m = localStorage.getItem(MODE);
    return m === "quick" || m === "off" ? m : "all";
  } catch {
    return "all";
  }
}
export function saveMode(m: Mode) {
  try { localStorage.setItem(MODE, m); } catch { /* kept for this visit only */ }
}

export interface Shown {
  n: number;
  /** "You" or the friend's name, from the PC's own records. */
  who: string;
  /** The shape and colour (0 to 3) that go with them; -1: the neutral mark, nobody's. */
  mark: number;
  /** The words, as plain text; "…" for typed text while only quick lines are taken. */
  words: string;
  /** Muted sender: folded behind "<name> said something". */
  folded: boolean;
  mine: boolean;
  /** Said in a phone party by somebody who is not in any more. */
  gone: boolean;
}

/** Who said it, as it is written: in a phone party the host has no name of their own there. */
export const sayer = (i: Pick<ChatItem, "from" | "name">) => (i.from === 0 ? "You" : i.name || PARTY.host);

/**
 * Who somebody is in shape and colour. In a match it is their team's, as on the map, and never that of their seat: that would
 * be somebody else's. Their name does not tell which team is theirs, since two can be called the same.
 */
export function markOf(i: Pick<ChatItem, "from" | "seat" | "team">, world: World | null): number {
  if (!world) return i.seat < 0 ? -1 : i.seat & 3;
  if (i.team === -1) return -1;
  const team = (i.team === null ? undefined : world.teams.find((t) => String(t.id) === String(i.team))) ?? (i.from === 0 ? world.teams.find((t) => t.yours) : undefined);
  return team ? team.colour : -1;
}

/**
 * The items as the card shows them, oldest first: unknown lines left out (a newer friend's new line), text cleaned
 * again, typed words hidden in "quick lines only".
 */
export function shown(items: ChatItem[], mode: Mode, muted: (from: number) => boolean, world: World | null = null): Shown[] {
  const out: Shown[] = [];
  for (const i of items) {
    const mine = i.from === 0;
    const words = i.k === "line" ? lineWords(i.l) : mode === "quick" && !mine ? "…" : cleanText(i.x);
    if (!words) continue;
    out.push({ n: i.n, who: sayer(i), mark: markOf(i, world), words, folded: !mine && muted(i.from), mine, gone: i.from > PARTY_FROM && i.seat < 0 });
  }
  return out;
}

/** What arrived from others after `seen`: the banner's count while the player is busy. */
export const unseen = (items: ChatItem[], seen: number, muted: (from: number) => boolean) =>
  items.filter((i) => i.n > seen && i.from !== 0 && !muted(i.from) && (i.k !== "line" || lineWords(i.l))).length;

export const TALK_TEXT: Record<string, string> = {
  rate: "Easy! Give it a second.",
  nobody: "Nobody at the table can hear you yet.",
  too_long: "That's a bit long. 120 letters at most.",
  bad_request: "That couldn't be sent.",
  moved: "That was for the last table, so it wasn't sent.",
};
