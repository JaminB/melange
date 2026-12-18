// Every sentence the player can be shown about a problem. Plain words; says what to do.
export const NOT_A_CODE = "That is not a Melange code. Press Connect phone on your PC and use the code it shows.";
export const NEWER = "This code comes from a newer Melange. Close this app completely and open it again to update it.";
export const EXPIRED = "That code has run out. Press Connect phone on your PC again and use the new code.";
export const UNPAIRED = "Your PC no longer knows this phone. Press Connect phone on your PC and scan the new code.";
export const UPDATE_APP = "This app is out of date. Close it completely and open it again to update it.";
export const UPDATE_PC = "Melange on your PC is out of date. Update Melange on your PC, then try again.";
export const REPLACED = "Melange is now open in another window or on another phone.";
export const NO_ROOM = "Can't find your PC yet. Keep Melange open on your PC. If this stays, press Connect phone and scan again.";

export const NO_REPLY = "Your PC didn't answer. Look at what the game is doing, then try again.";

/** What a restart costs, said before it is done. */
export const restartWarning = (online: boolean) =>
  online
    ? "A match in progress is abandoned, and the other players in it are left without you."
    : "If a match is in progress, it is abandoned.";

const ACK: Record<string, string> = {
  stale_turn: "That turn is over.",
  not_your_turn: "It is not your turn.",
  bad_weapon: "That weapon is not available now. Pick another.",
  bad_target: "That target is not available now. Pick another.",
  bad_level: "Your move could not be scored.",
  duplicate: "Already received.",
  too_late: "Too late for this turn.",
};
/** What a refused warm-up request says. */
export const WARM_TEXT: Record<string, string> = {
  not_now: "Your own puzzle is waiting. Warm-ups come after the turn.",
  too_soon: "One moment, then try Another.",
  no_puzzles: "This copy of Melange has no puzzles. Update Melange on your PC.",
};
/** The line after a grade: "Best was Knight to f7. You gave up 12 points." */
export const bestLine = (words: string, gave: number) =>
  gave <= 0 ? `Best was ${words}. You found it!` : `Best was ${words}. You gave up ${gave} ${gave === 1 ? "point" : "points"}.`;
export const WARM_OLD = "Your PC did not answer. If its Melange is older than this app, update it to get warm-ups.";
export const ackText = (code: string, message: string) => message || ACK[code] || "The PC could not use that.";

const REASON: Record<string, string> = {
  ok: "",
  no_order: "No order arrived in time, so your worm stayed put and picked the nearest enemy.",
  self_destruct: "Below zero: your worm fired at its own feet.",
  self_destruct_failed: "Below zero: your worm wanted to blow itself up but had nothing that explodes.",
  no_answer: "No chess move arrived in time, so your worm played at level 1.",
  unreachable: "Your worm could not get all the way to the marker.",
  walk_failed: "Your worm got stuck on the way to the marker.",
  fallback_shot: "The shot you chose was not possible, so your worm took another one.",
  no_shot: "Your worm found nobody it could hit, so it held its fire and skipped the turn.",
  target_gone: "Your target was already gone, so your worm held its fire and skipped the turn.",
  weapon_gone: "That weapon was no longer there, so your worm held its fire and skipped the turn.",
  turn_ended: "The turn ended before your worm could fire.",
  error: "Something went wrong on the PC, so your worm skipped the turn.",
};
/**
 * What was used in place of what was asked for, and why. `asked` and `used`: the names of the weapon and the target, "" when
 * not known; a target is named only when it changed.
 */
export function switchedText(why: string, asked: { weapon: string; target: string }, used: { weapon: string; target: string }, what: { weapon: boolean; target: boolean }): string {
  const did = what.weapon && what.target ? `used the ${used.weapon || "next best weapon"} on ${used.target || "another worm"}`
    : what.weapon ? `used the ${used.weapon || "next best weapon"}` : `went for ${used.target || "another worm"}`;
  const whom = asked.target || "your target", arm = asked.weapon ? `The ${asked.weapon}` : "Your weapon";
  if (why === "gone")
    return `${what.target ? `${whom[0]!.toUpperCase()}${whom.slice(1)} was already gone` : `${arm} was used up`}, so your worm ${did}.`;
  if (why === "own") return `${arm} would have hit your own team, so your worm ${did}.`;
  return `${arm} couldn't reach${what.target ? ` ${whom}` : ""}, so your worm ${did}.`;
}
/** What became of "then hide here"; "" when no hiding place was asked for (or the PC does not say). */
export function hideText(hid: boolean | null, fired: boolean): string {
  if (hid === null) return "";
  if (hid) return "Then it hid where you said.";
  return fired ? "Then it ran for your hiding place and got as far as it could." : "It did not get to hide.";
}
/** An unknown code is not shown to the player. */
export function reasonText(reason: string, move = false, stops = 0): string {
  if (move && reason === "turn_ended") return "The turn ended before your worm finished walking.";
  if (stops > 1 && reason === "unreachable") return "Your worm could not reach every stop.";
  if (stops > 1 && reason === "walk_failed") return "Your worm got stuck on the way.";
  return REASON[reason] ?? "";
}
const listed = (all: string[]) => (all.length > 1 ? `${all.slice(0, -1).join(", ")} and ${all[all.length - 1]}` : all[0] ?? "");
/** Which stops were reached; "" when there is nothing to say (one stop that was not: the reason says it). */
export function stopsText(stops: boolean[]): string {
  if (!stops.length) return "";
  const names = (reached: boolean) => listed(stops.flatMap((s, i) => (s === reached ? [`stop ${i + 1}`] : [])));
  if (stops.every((s) => s)) return stops.length === 1 ? "Your worm got where you sent it." : `Your worm reached all ${stops.length} stops.`;
  if (stops.every((s) => !s)) return stops.length === 1 ? "" : "Your worm reached none of your stops.";
  return `Your worm reached ${names(true)}, but not ${names(false)}.`;
}
/** What the walk brought in, as the game showed it; "" for nothing. */
export function pickupText(r: { crates: number; health: number; gained: { name: string; count: number }[] }): string {
  const got = r.gained.map((g) => (g.count > 1 ? `${g.count} \u00d7 ${g.name}` : g.name));
  if (r.health) got.push(`+${r.health} health`);
  if (!r.crates) return got.length ? `Picked up: ${listed(got)}.` : "";
  const boxes = r.crates === 1 ? "a crate" : `${r.crates} crates`;
  return got.length ? `Picked up ${boxes}: ${listed(got)}.` : `Picked up ${boxes}.`;
}
/** "kWeaponHolyHandGrenade" as "Holy Hand Grenade", for a weapon the list of this turn does not name. */
export const weaponWords = (id: string) => id.replace(/^k[A-Z][a-z]+/, "").replace(/([a-z])([A-Z])/g, "$1 $2") || id;
/** Time kept back at the end of the turn for the worm to walk and shoot (protocol section 6). */
export const ANSWER_RESERVE_MS = 25_000;
/** Also taken off what is shown: a move played as the clock runs out still has to reach the game. */
export const ANSWER_TRAVEL_MS = 5_000;
type Clock = { turn: string; msLeft: number; at: number };
/** The time a player who is ordering is shown. The puzzle's own clock when there is one: the PC took the reserve and the
 * travel off (protocol section 4). Else the turn's, less the same reserve: half the turn when it is shorter than 50 s. */
export function answerClock(turn: Clock, puzzle: Clock | null): { ms: number; at: number } {
  if (puzzle?.turn === turn.turn) return { ms: puzzle.msLeft, at: puzzle.at };
  const reserve = turn.msLeft < 2 * ANSWER_RESERVE_MS ? turn.msLeft / 2 : ANSWER_RESERVE_MS;
  return { ms: turn.msLeft - reserve - ANSWER_TRAVEL_MS, at: turn.at };
}
/** The one table of level names: puzzle, reveal, postcard and shelf all say a level this way. */
export const LEVELS = ["Sleepy", "Wobbly", "Steady", "Sharp", "Ace", "Legend"] as const;
/** Level 0 is "below zero": a move that threw half the winning chances away or more. Only an exact 0 is: anything outside
 *  0..6, or unreadable, counts as 1 (a garbled level never blows a worm up on the phone's screen). */
export const BELOW_ZERO = "Below zero";
export const clampLevel = (level: number) =>
  !Number.isFinite(level) || level < 0 || level > 6 ? 1 : level === 0 ? 0 : Math.max(1, Math.round(level));
export const levelName = (level: number) => { const n = clampLevel(level); return n === 0 ? BELOW_ZERO : LEVELS[n - 1]!; };
/** The game's own name for it, shown small for players who know it. Level 6 is "Expert", as the PC's match setup says it. */
export const cpuName = (level: number) => (clampLevel(level) === 0 ? "Self-destruct" : clampLevel(level) >= 6 ? "Expert" : `CPU ${clampLevel(level)}`);
/** How a level aims, in a few words. */
const AIM = ["wild aim", "shaky aim", "fair aim", "good aim", "sharp aim", "perfect aim"];
const FEET = ["sleepy feet", "wobbly feet", "steady feet", "quick feet", "nimble feet", "dancing feet"];

/** What the level means for this order, in plain words: built from the plan and the level only. */
export function levelMeaning(level: number, plan: { stops: number; weapon: string | null; target: string | null } | null): string[] {
  const n = clampLevel(level);
  if (n === 0) return ["Your worm loses the plot and tries to blow itself up."];
  const out: string[] = [];
  if (plan && plan.stops > 0) out.push(`${plan.stops === 1 ? "Walks to the stop" : plan.stops === 2 ? "Walks to both stops" : `Walks to all ${plan.stops} stops`}, ${FEET[n - 1]}`);
  if (plan?.weapon) out.push(`${plan.weapon}${plan.target ? ` at ${plan.target}` : ""}, ${AIM[n - 1]} (${n} of 6)`);
  else if (plan) out.push(plan.stops ? "No shot this turn" : "Stays put");
  else out.push(`Aims with ${AIM[n - 1]} (${n} of 6)`);
  return out;
}

// Playing with friends (section 11).
const FRIENDS: Record<string, string> = {
  expired: "That invite has run out. Ask your friend to invite you again.",
  cancelled: "Your friend took that invite back.",
  in_match: "You're already in a match. Finish it first.",
  busy: "You're already in another lobby. Leave it first.",
  full: "That lobby is full.",
  off: "Turn on \"Let friends invite me\" first.",
  no_friend: "That friend is not set up for invites any more.",
  rate: "You've only just invited them. Give it a moment.",
  not_hosting: "Host a game first.",
  no_lobby: "Update Melange on your PC to play with friends from your phone.",
  no_game: "The game on your PC isn't ready for that yet.",
};
export const friendsText = (code: string) => FRIENDS[code] ?? "Your PC could not do that.";

/** Playing a local match (section 14): why it did not start or end, with one thing to do. */
const LOCAL: Record<string, string> = {
  in_match: "A match is already on at your PC.",
  online: "A match with other players is on at your PC. Finish it first.",
  in_lobby: "You're in a lobby. Leave it first, then try again.",
  changed: "That match is over already. Try again.",
  busy: "Your PC is still busy with the last thing. Give it a moment, then try again.",
  no_mentat: "Turn on the Mentat plugin in Melange on your PC, then restart the game.",
  no_rules: "Turn on match rules and levels in Melange on your PC, then restart the game.",
  bad_mode: "That kind of match isn't installed any more. Pick another.",
  bad_map: "That map isn't installed any more. Pick another.",
  no_local: "Update Melange on your PC to start matches from your phone.",
  bad_seat: "Somebody who was ticked isn't connected any more. Check who's playing, then try again.",
  old_game: "Update Melange and its Mentat plugin on your PC, then restart the game, to play with more people.",
};
export const localText = (code: string) => LOCAL[code] ?? "That didn't work. Look at your PC, then try again.";

/** Several phones at one PC (section 15): why the PC did not do what was tapped. */
const SEAT: Record<string, string> = {
  not_allowed: "Only the first player's phone can do that.",
  full: "Everybody's in: three more players is the most.",
  bad_seat: "That player has already left.",
  old_game: "Update Melange and its Mentat plugin on your PC, then restart the game, to play with more people.",
  too_soon: "That was quick! Wait a few seconds, then try again.",
};
export const seatText = (code: string) => SEAT[code] ?? "That didn't work. Try again.";
export const SEATS_OLD = "Want to play with other people here? Update Melange on your PC, and its Mentat plugin, then restart the game.";
/** What a guest's phone is told: there is no "Connect phone" for them to press. */
export const GUEST_EXPIRED = "That code has run out, or somebody else used it. Ask the first player to tap Add a player again.";
export const GUEST_GONE = "You're not in this game any more. To play again, ask the first player for a new code.";
export const GUEST_NO_ROOM = "Can't find the PC yet. If this stays, ask the first player for a new code.";
export const GUEST_NOT_A_CODE = "That is not a Melange code. Use the one on the first player's phone.";
export const GUEST_NO_REPLY = "The PC didn't answer. Try again, or ask the first player to look at it.";
export const GUEST_NO_WARM = "No warm-ups here right now. Ask the first player if their Melange is up to date.";
export const GUEST_PC_NEEDS = "Something needs doing on the PC. Ask the first player to look at it.";
export const GUEST_UPDATE_PC = "Melange on this PC is out of date. Ask its owner to update it.";

/** Setting up the lobby with AI (section 13): why the PC did not do what was tapped. */
const AI: Record<string, string> = {
  changed: "That changed on your PC just now. Here is how it is.",
  conflict: "Your rules changed since this was made, so it can't be used as it is. Ask for a change to it instead.",
  invalid: "These rules don't work on your PC any more, maybe because a mod is gone. Ask for a change to them, or say no thanks.",
  busy: "Claude is already working on something. Give it a moment.",
  rate: "That's a lot of asking! Give it a little while, then try again.",
  empty: "Say what kind of match you'd like first.",
  too_long: "That's a bit long. Keep it to 500 characters.",
  not_host: "Only the host can change the rules.",
  in_match: "The match has started. The rules can change again after it.",
  setup: "Claude isn't connected on your PC any more.",
  off: "That's turned off on your PC.",
  no_game: "The game on your PC isn't answering right now.",
};
export const aiText = (code: string) => AI[code] ?? "That didn't work. Try again.";

/** The host's saved matches: why the PC did not do what was tapped. */
const PRESETS: Record<string, string> = {
  changed: "That changed on your PC just now. Here is how it is.",
  invalid: "That saved match doesn't work on your PC right now, maybe because a mod it needs is missing or turned off.",
  conflict: "Your rules changed on your PC just then. Have another look, then try again.",
  rate: "One moment! Try again in a second.",
  not_host: "Only the host can change the rules.",
  in_match: "The match has started. The rules can change again after it.",
  old: "Update Landsraad on your PC to pick saved matches from here.",
  off: "That's turned off on your PC.",
  no_game: "The game on your PC isn't answering right now.",
};
export const presetsText = (code: string) => PRESETS[code] ?? "That didn't work. Try again.";
/** Why a request ended with nothing. */
const AI_ERROR: Record<string, string> = {
  budget: "Claude reached the spending limit set on your PC before it was done. Try something simpler.",
  turns: "That took Claude too many steps. Try something simpler.",
  timeout: "That took too long, so it was stopped. Try again, or ask for something simpler.",
  auth: "Claude needs you to sign in again on your PC.",
  "rate-limit": "Claude has had enough for now. Try again in a few minutes.",
  overloaded: "Claude is very busy. Try again in a few minutes.",
  network: "Your PC couldn't reach Claude. Check its internet connection.",
  refusal: "Claude didn't want to do that one. Try putting it differently.",
};
export const aiError = (code: string) => AI_ERROR[code] ?? "That didn't work. Try again, or put it differently.";

export const INVITE_STATE: Record<string, string> = {
  sent: "Invited",
  accepted: "Coming!",
  starting: "Starting their game…",
  pc_off: "Their PC is off",
  declined: "Not this time",
  in_match: "In a match already",
  busy: "In another lobby",
  full: "Found it full",
  gone: "Couldn't find your lobby",
  failed: "Couldn't join",
  joined: "Joined",
  expired: "No answer",
  cancelled: "Taken back",
};
