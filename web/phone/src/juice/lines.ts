// What the announcer says. Our own lines: short, silly, never at the player's expense.
import type { Summary } from "./events";

export const LINES = {
  turn: [
    "You're up! Aim with your heart.", "Your go! The crowd holds its sandwiches.", "Showtime, wiggly friend!",
    "It's your turn! Make it noisy.", "Stretch those segments!", "All eyes on you. Even the seagull's.",
    "Your move, maestro!", "The stage is yours. Mind the edge.",
  ],
  level0: [
    "BELOW ZERO! Your worm has lit its own trousers.", "Oh no. The fuse is pointing the wrong way.",
    "Your worm has read the map upside down and sat on the dynamite.", "The pawns have left the building. Quickly.",
    "That move came with a free self-service explosion.", "Below zero! The chess club needs a lie down.",
    "Your worm is looking at its own boots. Hungrily.", "A bold plan: blow up the planner.",
  ],
  level1: [
    "Oh. Oh dear. Level one.", "The pawn would like a word.", "A bold choice. A very bold choice.",
    "Your worm is holding the map upside down.", "Somewhere, a chess club sighs.", "That move fell down the stairs.",
    "Level one: all enthusiasm, no plan.", "The crowd cannot bear to look.",
  ],
  level2: [
    "Level two. It's a start!", "Not nothing! Technically.", "Your worm shrugs and has a go.",
    "Wobbly, but upright.", "A move was definitely made.", "Two is one better than one!",
  ],
  level3: [
    "Level three: solid middle sandwich.", "Respectable! The judges nod politely.", "Decent! Nobody panicked.",
    "Your worm found the right end of the bazooka.", "Fair move, fair worm.", "Three! A tidy number.",
  ],
  level4: [
    "Level four! Now we're cooking.", "Oh, that's sharp!", "Your worm feels clever today.",
    "Very nice. Very nice indeed.", "The knight approves.", "Somebody did their homework!",
  ],
  level5: [
    "LEVEL FIVE! Big brain alert!", "Magnificent! Ring the small bell!", "Your worm just grew a monocle.",
    "That was disgustingly good.", "Splendid! Frame that move.", "Almost divine. Almost!",
  ],
  level6: [
    "GOD MOVE! THE HEAVENS ARE TAKING NOTES!", "PERFECT! SOMEBODY CALL THE MAYOR!", "ABSOLUTE GALAXY BRAIN!",
    "GOD MODE! THE PAWNS ARE WEEPING!", "FLAWLESS! THE ANNOUNCER HAS FAINTED!", "THE BEST MOVE! THE VERY BEST ONE!",
    "UNBELIEVABLE! A STATUE IS PLANNED!", "DIVINE! EVEN THE WIND STOPPED TO LOOK!",
  ],
  hit: [
    "BONK! {name} takes {n}!", "Kaboom! {n} off {name}!", "{name} felt that one! {n}!", "Direct delivery to {name}: {n}!",
    "Oof! {name} is {n} lighter!", "Special post for {name}! {n}!", "{name} has been rearranged. {n}!", "Crunchy! {n} on {name}!",
  ],
  kill: [
    "{name} has left the lawn!", "Goodnight, {name}!", "{name} is off to the great compost heap!", "Timber! {name} is out!",
    "{name} has retired, effective immediately.", "Farewell {name}, we barely wiggled.", "{name} went pop!", "That's all for {name}!",
  ],
  self: [
    "That was YOU. {n} off {name}.", "{name} has met the enemy, and it's {name}. {n}.", "Own goal! {n}!",
    "Nobody saw that. ({n}, though.)", "Bold tactic: soften yourself up. {n}.", "{name} stood a bit close. {n}.",
  ],
  friend: [
    "Friendly fire! Sorry, {name}! {n}.", "{name} would like a word about that. {n}.", "Wrong team! {n} off {name}.",
    "{name} is reconsidering the friendship. {n}.", "That one was ours. {n}.",
  ],
  ouch: [
    "Ouch! {name} takes {n}.", "Rude! {n} off {name}!", "{name} got clobbered for {n}.", "Hey! That's our {name}! {n}.",
    "{name} says that stung. {n}.", "Incoming landed on {name}: {n}.",
  ],
  lost: [
    "{name} is gone! A moment of silence.", "Brave {name}. Gone to the big garden.", "We've lost {name}!",
    "{name} has wiggled their last this match.", "Pour one out for {name}.",
  ],
  other: ["{name} took a knock: {n}.", "Somebody else's problem! {name}, {n}.", "{name} is having a day. {n}.", "The crowd winces for {name}. {n}."],
  heal: ["{name} perks up! +{n}.", "Snack time for {name}: +{n}.", "{name} is feeling juicy: +{n}."],
  pickup: ["LOOT! Finders keepers!", "Ooh, a present!", "Shopping done!", "Your worm has pockets full!", "Treasure wiggled up!", "Snatched it!"],
  order: ["Orders received!", "Aye aye, captain!", "Wiggling into position!", "Copy that, boss!", "Plan locked in!"],
  refused: ["The PC said no. Have another look.", "That didn't take. Try again!", "Hmm, not that one."],
  won: ["LAST TEAM WIGGLING! YOU WIN THE LAWN!", "TOTAL LAWN DOMINATION!", "THEY'RE ALL COMPOST! VICTORY!"],
  wiped: ["What a match. The lawn remembers.", "Flattened! But flattened with style.", "Every worm has its day. Not today."],
} as const;

export type Category = keyof typeof LINES;

const last = new Map<Category, number>();

/** A line of the category, never the same one twice running. */
export function say(category: Category, words: { name?: string; n?: number } = {}, random = Math.random): string {
  const all: readonly string[] = LINES[category];
  let i = Math.floor(random() * all.length) % all.length;
  if (i === last.get(category)) i = (i + 1) % all.length;
  last.set(category, i);
  return all[i].replace(/\{name\}/g, words.name ?? "").replace(/\{n\}/g, String(words.n ?? ""));
}

export const comboName = (count: number) =>
  count >= 5 ? "COMPLETE PANDEMONIUM" : count === 4 ? "QUADRUPLE KERFUFFLE" : count === 3 ? "TRIPLE TROUBLE" : "DOUBLE BONK";

export const streakName = (n: number) =>
  n >= 6 ? "Legend of the Lawn" : n === 5 ? "Ridiculous" : n === 4 ? "Unstoppable-ish" : n === 3 ? "On a Roll" : n === 2 ? "Warming Up" : "";

export interface Award { id: string; icon: string; name: string; why: string }

/** The one silly award of a turn, from what really happened. */
export function awardFor(s: Summary): Award {
  const a = (id: string, icon: string, name: string, why: string): Award => ({ id, icon, name, why });
  // Below zero first: a self-destruct nearly always hurts only your own side, which would otherwise make it an own goal.
  if (s.level === 0) return a("below-zero", "bomb", "Below Zero Badge", "Your worm aimed at its own boots.");
  if (s.selfHurt + s.friendHurt > s.dealt) return a("own-goal", "boot", "Golden Own Goal", "More bother for your side than theirs.");
  if (s.victims > 1) return a("crowd", "burst", "Crowd Pleaser", `${s.victims} worms bothered at once.`);
  if (s.kills) return a("bonker", "crown", "Chief Bonker", "Somebody went home early.");
  if (s.dealt >= 50) return a("big-bang", "bomb", "Big Bang Badge", `${s.dealt} damage in one go.`);
  if (s.dealt > 15) return a("solid", "star", "Solid Wallop", `${s.dealt} damage, neatly served.`);
  if (s.dealt > 0) return a("tickle", "feather", "Gentle Tickle", `${s.dealt} damage. They barely giggled.`);
  if (s.level === 6) return a("brain", "brain", "Wasted Genius", "A perfect move and nothing to show for it.");
  if (s.fired === false) return a("pacifist", "daisy", "Peaceful Picnic", "No shot fired. Lovely weather though.");
  if (s.arrived) return a("rambler", "boot", "Country Rambler", "A very nice walk.");
  return a("fresh-air", "cloud", "Fresh Air Award", "The sky has been taught a lesson.");
}
