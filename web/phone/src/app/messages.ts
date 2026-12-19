// Section 4 messages. Everything from the PC is normalised here, so the screens never see a malformed value.
import { lobbyHref, parseLink, partyHref } from "../proto/link";
import { qrRows } from "./qr";
import { cut, visible } from "./visible";

export type Game = "closed" | "menu" | "lobby" | "match";
export type Phase = "waiting" | "ordering" | "acting" | "done";
export type Id = string | number;

export interface Worm { id: Id; team: Id; name: string; x: number; y: number; z: number; hp: number; active: boolean }
/** `colour`: 0 red, 1 blue, 2 green, 3 yellow, as the PC shows the team. */
export interface Team { id: Id; name: string; colour: number; yours: boolean }
export interface World { teams: Team[]; worms: Worm[]; water: number | null; wind: { speed: number; dir: number } | null }
/** What lies or flies on the map besides the worms: only its kind and place. */
export interface Thing { id: Id; kind: "shot" | "mine" | "crate"; x: number; y: number; z: number }
/** An explosion, at the moment `at` it was heard of. */
export interface Boom { n: number; x: number; z: number; r: number; at: number }
export interface Turn { turn: string; phase: Phase; yours: boolean; msLeft: number; at: number }
/**
 * `targets`: every enemy that can be ordered. `here`: those with a shot from where the worm stands; null while unknown.
 * From a PC that finds shots by itself also `walk`: those it can hit after walking, with the level each asks for, and
 * `none`: those it cannot hit. A target in none of the lists is still being looked at;
 * once `searched`, it is not known whether it can be hit, and it is never shown as impossible.
 */
/** `blast`: the radius of its one blast (a grenade, not a gun, bomblets or a strike), from a PC that says; the map rings the target with it. */
export interface Weapon { id: Id; name: string; ammo: number; targets: Id[]; here: Id[] | null; walk?: { id: Id; level: number }[]; none?: Id[]; blast?: number }
/**
 * `stops`: how many an order may hold; 0 when the PC knows neither stops nor a move only. `finds`: an attack order finds its
 * shot by itself: the worm walks for it, or something else is used.
 */
/** `reach`: from a PC that says, how far the worm may walk at each level, 1 to 6 (index 0 is level 1); a straight line at best.
 * `hide`: an attack order may say where the worm hides after its shot. */
export interface Options { turn: string; worm: Id; ready: boolean; weapons: Weapon[]; stops: number; finds?: boolean; searched?: boolean; reach?: number[]; hide?: boolean }
/**
 * `best` and `gave` come with a grade the player's own answer earned (protocol section 4): the best move (UCI) and the points
 * the answer gave up. A PC from before them sends neither, and nothing about the best move is shown. `words`: the best move said
 * in words, worked out here from the puzzle on screen when the grade arrives.
 */
export interface Graded { turn: string; level: number; best?: string; gave?: number; words?: string }
export interface Puzzle { turn: string; puzzle: string; fen: string; moves: string[]; msLeft: number; at: number }
/** `move`: a move only. `stops`: which were reached, in order. The rest is what the walk brought in, as the player saw it. */
export interface Result {
  turn: string; level: number; arrived: boolean; fired: boolean; weapon: string; reason: string;
  move: boolean; stops: boolean[]; crates: number; health: number; gained: { id?: string; name: string; count: number }[];
  /** Who was shot at; whether it walked to get the shot; and what was asked for when something else was used, and why. */
  target: Id | null; closer: boolean; asked: { weapon: string; target: Id | null } | null; why: string;
  /** Whether the worm got to where it was told to hide after the shot; null when no such place was asked for (or the PC does not say). */
  hid: boolean | null;
}

/** The game on the PC (section 10). `rev` goes back with a command: it is good only for what was on the screen. */
export interface Power {
  state: "closed" | "starting" | "running" | "unresponsive" | "crashed";
  rev: number;
  canStart: boolean;
  canRestart: boolean;
  match: boolean;
  online: boolean;
  note: string;
}

type Raw = Record<string, unknown>;
const obj = (v: unknown): Raw => (v && typeof v === "object" ? (v as Raw) : {});
const list = (v: unknown): Raw[] => (Array.isArray(v) ? v.map(obj) : []);
const str = (v: unknown, d = ""): string => (typeof v === "string" ? v : d);
const num = (v: unknown, d = 0): number => (typeof v === "number" && Number.isFinite(v) ? v : d);
/** A name or a sentence for the screen. */
const shown = (v: unknown, d = ""): string => visible(str(v)).trim() || d;
const id = (v: unknown): Id | null => (typeof v === "string" || typeof v === "number" ? v : null);

export const same = (a: Id | null | undefined, b: Id | null | undefined) => a != null && b != null && String(a) === String(b);

/** The `state` message (protocol section 4); anything unusable is left out rather than drawn wrong. */
export function world(m: Raw): World {
  const s = m.state && typeof m.state === "object" ? obj(m.state) : m;
  const teams = list(s.teams).map((t, i) => ({
    id: id(t.id) ?? id(t.slot) ?? i,
    name: shown(t.name, `Team ${i + 1}`),
    colour: num(t.colour, i) & 3,
    yours: t.yours === true,
  }));
  const worms: Worm[] = [];
  // A worm's `active` is the game's "this slot is in use", true for all of them: whose turn it is comes as `up`. Without it
  // (an older PC) only a mark that one worm alone has can mean that.
  const all = list(s.worms), one = all.filter((w) => w.active === true).length === 1;
  for (const w of all) {
    const wid = id(w.id) ?? id(w.slot);
    const p = Array.isArray(w.pos) ? w.pos : [obj(w.pos).x, obj(w.pos).y, obj(w.pos).z];
    const hp = num(w.hp, num(w.health));
    if (wid === null || w.alive === false || hp <= 0 || !p.every((c) => typeof c === "number" && Number.isFinite(c))) continue;
    const [x, y, z] = p as number[];
    worms.push({ id: wid, team: id(w.team) ?? 0, name: shown(w.name, "Worm"), x, y, z, hp, active: "up" in s ? same(wid, id(s.up)) : one && w.active === true });
  }
  const wind = obj(s.wind);
  return {
    teams,
    worms,
    water: typeof s.water === "number" ? s.water : null,
    wind: "speed" in wind ? { speed: num(wind.speed), dir: num(wind.dir) } : null,
  };
}

/** A guest is answered `off` outside a local match: nothing is wrong and nothing is on its way, so the map is simply there. */
export const noVideo = (guest: boolean, video: { on: boolean; why?: string } | null) => guest && !!video && !video.on && video.why === "off";

const place = (v: unknown): [number, number] | null =>
  Array.isArray(v) && v.length === 3 && v.every((c) => typeof c === "number" && Number.isFinite(c)) ? [v[0] as number, v[2] as number] : null;

/** What the app holds before any `things` message (pairing, a resync, out of a match): the one array that means "not heard",
 *  so "nothing there" (a `things` message with no items) can be told from it. */
export const NO_THINGS: Thing[] = [];

export function things(m: Raw): Thing[] {
  const out: Thing[] = [];
  for (const t of list(m.items).slice(0, 96)) {
    const tid = id(t.id), p = place(t.pos), kind = str(t.kind);
    if (tid !== null && p && (kind === "shot" || kind === "mine" || kind === "crate")) out.push({ id: tid, kind, x: p[0], y: (t.pos as number[])[1]!, z: p[1] });
  }
  return out;
}

export function boom(m: Raw, n: number, now: number): Boom | null {
  const p = place(m.pos);
  return p && { n, x: p[0], z: p[1], r: Math.max(0, num(m.radius)), at: now };
}

export function turn(m: Raw, now: number): Turn | null {
  const phase = str(m.phase) as Phase;
  if (typeof m.turn !== "string" || !["waiting", "ordering", "acting", "done"].includes(phase)) return null;
  return { turn: m.turn, phase, yours: m.yours === true, msLeft: num(m.msLeft), at: now };
}

export function options(m: Raw): Options | null {
  const worm = id(m.worm);
  if (typeof m.turn !== "string" || worm === null) return null;
  const weapons: Weapon[] = [];
  for (const w of list(m.weapons)) {
    const wid = id(w.id);
    if (wid === null) continue;
    const ids = (v: unknown) => (Array.isArray(v) ? v : []).map(id).filter((t): t is Id => t !== null);
    const targets = ids(w.targets);
    // A PC that does not say offers only shots it has confirmed, once it is ready.
    const here = m.ready !== true ? null : w.here === undefined ? targets : ids(w.here);
    const levels = Array.isArray(w.walkLevel) ? w.walkLevel : [];
    const walk = w.walk === undefined ? {} : { walk: ids(w.walk).map((t, i) => ({ id: t, level: Math.min(6, Math.max(1, num(levels[i], 1))) })) };
    const blast = num(w.blast);
    weapons.push({ id: wid, name: shown(w.name, String(wid)), ammo: num(w.ammo, -1), targets, here, ...walk, ...(w.none === undefined ? {} : { none: ids(w.none) }),
      ...(blast > 0 ? { blast } : {}) });
  }
  // All six levels or nothing: a ring for the wrong level would be worse than none.
  const reach = Array.isArray(m.reach) && m.reach.length === 6 && m.reach.every((x) => typeof x === "number" && Number.isFinite(x) && x >= 0)
    ? { reach: m.reach as number[] } : {};
  return { turn: m.turn, worm, ready: m.ready === true, weapons, stops: Math.min(3, Math.max(0, Math.floor(num(m.stops)))), finds: m.finds === true, searched: m.searched === true, ...reach,
    ...(m.hide === true ? { hide: true } : {}) };
}

export function puzzle(m: Raw, now: number): Puzzle | null {
  const moves = (Array.isArray(m.moves) ? m.moves : []).filter((u): u is string => typeof u === "string" && /^[a-h][1-8][a-h][1-8][qrbn]?$/.test(u));
  if (typeof m.turn !== "string" || typeof m.fen !== "string" || !moves.length) return null;
  return { turn: m.turn, puzzle: String(m.puzzle ?? ""), fen: m.fen, moves, msLeft: num(m.msLeft), at: now };
}

/** The `graded` message, with the best move and the points given up only when both are well-formed. */
export function graded(m: Raw): Graded | null {
  if (typeof m.turn !== "string" || typeof m.level !== "number" || !Number.isFinite(m.level)) return null;
  const best = typeof m.best === "string" && /^[a-h][1-8][a-h][1-8][qrbn]?$/.test(m.best) ? m.best : null;
  const gave = typeof m.gave === "number" && Number.isFinite(m.gave) ? Math.min(100, Math.max(0, Math.round(m.gave))) : null;
  return { turn: m.turn, level: m.level, ...(best !== null && gave !== null ? { best, gave } : {}) };
}

/** A warm-up puzzle (`warmup`): the same board as a turn's, with no turn. `re` is the request it answers. */
export function warmup(m: Raw, now: number): (Puzzle & { re: string }) | null {
  const p = puzzle({ ...m, turn: "warmup" }, now);
  return p && typeof m.re === "string" && typeof m.puzzle === "string" && m.puzzle ? { ...p, re: m.re } : null;
}

/** A warm-up's grade (`warmup.graded`): level, and the best move with the points given up. */
export function warmGraded(m: Raw): { puzzle: string; level: number; best: string; gave: number } | null {
  const g = graded({ ...m, turn: "warmup" });
  return g && g.best !== undefined && typeof m.puzzle === "string" ? { puzzle: m.puzzle, level: g.level, best: g.best, gave: g.gave! } : null;
}

export function power(m: Raw): Power | null {
  const state = str(m.state) as Power["state"];
  if (!["closed", "starting", "running", "unresponsive", "crashed"].includes(state) || typeof m.rev !== "number") return null;
  return { state, rev: m.rev, canStart: m.canStart === true, canRestart: m.canRestart === true, match: m.match === true, online: m.online === true, note: shown(m.note) };
}

export function result(m: Raw): Result | null {
  if (typeof m.turn !== "string") return null;
  const asked = m.asked && typeof m.asked === "object" ? m.asked as Raw : null;
  return {
    target: id(m.target), closer: m.closer === true, why: str(m.why), hid: typeof m.hid === "boolean" ? m.hid : null,
    asked: asked && { weapon: String(id(asked.weapon) ?? ""), target: id(asked.target) },
    turn: m.turn, level: num(m.level, 1), arrived: m.arrived === true, fired: m.fired === true, weapon: String(id(m.weapon) ?? ""), reason: str(m.reason),
    move: m.move === true,
    stops: (Array.isArray(m.stops) ? m.stops : []).slice(0, 3).map((s) => s === true),
    crates: Math.max(0, num(m.crates)),
    health: Math.max(0, num(m.health)),
    gained: list(m.gained).slice(0, 8).map((g) => ({ id: String(id(g.id) ?? ""), name: shown(g.name, "Something"), count: num(g.count, 1) })),
  };
}

// ---------------------------------------------------------------- playing with friends (section 11)
/** A linked friend as the PC knows them; the last four are what the phone needs to read and answer invites by itself. */
export interface Pal { id: number; name: string; online: boolean; inGame: boolean; mute: boolean; hash: string; box: string; send: string; key: string }
export interface Social { on: boolean; mail: { box: string; owner: string } | null; friends: Pal[]; blocked: { id: number; name: string }[] }
export type LobbyState = "none" | "starting" | "hosting" | "joined" | "ingame";
export interface Lobby {
  /** false: the game on the PC has no lobbies to offer. */
  available: boolean;
  state: LobbyState;
  host: boolean;
  max: number;
  ready: boolean;
  members: { name: string; ready: boolean; you: boolean; host: boolean }[];
  invites: { friend: number; state: string }[];
  note: string;
  /** This PC can join a lobby by a link, and make one. */
  links: boolean;
  /** The link to this lobby, for its host. */
  link: { link: string; qr: string[] } | null;
}

/** A person's name as Steam has it, which they choose themselves: without the control characters and what
 *  cannot be seen or would turn the words around it (visible.ts), trimmed, at most 64 characters. */
export function personName(v: unknown, fallback: string): string {
  const text = typeof v === "string" ? v.replace(/[\u0000-\u001f\u007f-\u009f]/g, "").trim() : "";
  return cut(visible(text).trim(), 64) || fallback;
}

const pal = (v: Raw): Pal | null =>
  typeof v.id === "number" ? {
    id: v.id, name: personName(v.name, "A friend"), online: v.online === true, inGame: v.inGame === true, mute: v.mute === true,
    hash: str(v.hash), box: str(v.box), send: str(v.send), key: str(v.key),
  } : null;

export function social(m: Raw): Social {
  const mail = obj(m.mail);
  return {
    on: m.on === true,
    mail: typeof mail.box === "string" && typeof mail.owner === "string" ? { box: mail.box, owner: mail.owner } : null,
    friends: list(m.friends).map(pal).filter((p): p is Pal => p !== null),
    blocked: list(m.blocked).flatMap((b) => (typeof b.id === "number" ? [{ id: b.id, name: personName(b.name, "A friend") }] : [])),
  };
}

export function lobby(m: Raw): Lobby | null {
  const state = str(m.state) as LobbyState;
  if (!["none", "starting", "hosting", "joined", "ingame"].includes(state)) return null;
  return {
    available: m.available !== false,
    state,
    host: m.host === true,
    max: num(m.max, 4),
    ready: m.ready === true,
    members: list(m.members).slice(0, 16).map((x) => ({ name: personName(x.name, "Player"), ready: x.ready === true, you: x.you === true, host: x.host === true })),
    invites: list(m.invites).flatMap((i) => (typeof i.friend === "number" ? [{ friend: i.friend, state: str(i.state) }] : [])),
    note: shown(m.note),
    links: m.links === true,
    link: coded(m.link, "lobby"),
  };
}

// ---------------------------------------------------------------- Table talk (section 11)
/** One thing said at this table. `from`: the friend's number, 0 for this player. `seat`: place in the lobby, -1 unknown. */
/** `team`: the id, in `World`, of the team its sender plays in the match that is on; -1: none. null: the PC does not say. */
export interface ChatItem { n: number; from: number; seat: number; team: Id | null; name: string; k: "line" | "text"; l: string; x: string }
/** `peers`: friends at the table who can hear this player. None: no Table talk at all. */
/** Numbers of the people of a phone party (section 15, "The party's chat") are above this; those of Steam friends never are. */
export const PARTY_FROM = 1_000_000;
/** `table`: the PC's name for this table, "" for none; a line is sent naming it. */
export interface Chat { table: string; peers: number; items: ChatItem[] }

/** Words from another person reach the screen only through here: cleaned and capped again, whatever the PC let by. */
export function cleanText(v: unknown): string {
  if (typeof v !== "string") return "";
  // C0 and C1 controls, and what cannot be seen or turns the words around it.
  const text = visible(v.replace(/[\u0000-\u001f\u007f-\u009f]/g, "")).replace(/^ +| +$/g, "");
  return [...text].length > 120 || new TextEncoder().encode(text).length > 400 ? "" : text;
}

export function chat(m: Raw): Chat {
  const items: ChatItem[] = [];
  for (const i of list(m.items).slice(-30)) {
    const k = i.k, n = num(i.n, -1), from = num(i.from, -1);
    if ((k !== "line" && k !== "text") || n < 0 || from < 0) continue;
    const l = k === "line" && typeof i.l === "string" && /^[a-z0-9-]{1,24}$/.test(i.l) ? i.l : "";
    const x = k === "text" ? cleanText(i.x) : "";
    if (!l && !x) continue;
    const seat = Math.floor(num(i.seat, -1));
    // In a party the one without a name is the host, and only the host: a name with nothing to see in it is not.
    const name = from > PARTY_FROM ? (i.name === "" && seat === 0 ? "" : personName(i.name, "Somebody")) : personName(i.name, "A friend");
    items.push({ n, from, seat, team: id(i.team), name, k, l, x });
  }
  return { table: str(m.table).slice(0, 64), peers: Math.max(0, Math.floor(num(m.peers))), items };
}

// ---------------------------------------------------------------- playing a local match (section 14)
export interface LocalMode { id: string; title: string; blurb: string }
/** What can be played on this PC, as it told last. */
export interface LocalOptions {
  /** `ready` and `code` are as the game said last, perhaps long ago: whether it is up, `Local.state` says. */
  ready: boolean;
  code: string;
  modes: LocalMode[];
  left: { title: string; why: string }[];
  maps: { id: string; title: string; mod: boolean }[];
  wormsMax: number;
  wormsTotal: number;
}
export type LocalState = "closed" | "menu" | "lobby" | "match" | "starting" | "ending";
/** `match` names the match that runs, "" for none. `played`: one started from a phone has ended. */
export interface Local { state: LocalState; match: string; ours: boolean; online: boolean; played: boolean; note: string }
/** What the player picked: ids and small numbers, as they are sent. `map` "": surprise me. */
export interface LocalPicks { opponents: number; skill: number; worms: number; mode: string; map: string }

export function localOptions(m: Raw): LocalOptions | null {
  if (!Array.isArray(m.modes) || !Array.isArray(m.maps)) return null;
  const named = (v: unknown) => list(v).map((x) => ({ raw: x, id: str(x.id), title: words(x.title, 48) })).filter((x) => x.title);
  const n = (v: unknown, or: number) => Math.max(1, Math.min(64, Math.floor(num(v, or))));
  return {
    ready: m.ready === true, code: str(m.code),
    modes: named(m.modes).filter((x) => x.id).slice(0, 40).map((x) => ({ id: x.id, title: x.title, blurb: words(x.raw.blurb, 160) })),
    left: named(m.left).slice(0, 40).map((x) => ({ title: x.title, why: words(x.raw.why, 200) })),
    maps: named(m.maps).filter((x) => x.id).slice(0, 400).map((x) => ({ id: x.id, title: x.title, mod: x.raw.mod === true })),
    wormsMax: n(m.wormsMax, 8), wormsTotal: n(m.wormsTotal, 16),
  };
}

/** null: this PC cannot, and nothing is shown. */
export function local(m: Raw): Local | null {
  const state = str(m.state) as LocalState;
  if (m.available !== true || !["closed", "menu", "lobby", "match", "starting", "ending"].includes(state)) return null;
  return { state, match: str(m.match), ours: m.ours === true, online: m.online === true, played: m.played === true, note: words(m.note, 300) };
}

// ---------------------------------------------------------------- several phones at one PC (section 15)
/** A guest's phone. `name`: "" until they have given one. `playing`: in the match that is on. */
/** `label`: what they are called on every screen, as the PC says ("" from one that does not). */
/** `ready` and `wish` (a card of the deal, -1 for none): what they say before a match. */
export interface Seat { seat: number; name: string; label: string; online: boolean; playing: boolean; ready: boolean; wish: number }
/** The open invite. `link` is on this app's own address, whatever the PC said; `qr` is drawn from it here: rows of 0 and 1 with
 *  no border, [] when it cannot be drawn (the link still works). */
export interface SeatCode { link: string; qr: string[]; msLeft: number; at: number }
/** Somebody at the door, with no seat yet. `label`: "" until they have given a name. `said`: the same as the PC wrote it. */
export interface Knock { seat: number; name: string; label: string; online: boolean; said: string }
/** The door. `closed`: it closed by itself, after too many knocks or its time; then there is no link. `rest`: for so many seconds
 *  from `at` it takes no new phones; 0 for a door that does. */
export interface Party { link: string; qr: string[]; msLeft: number; at: number; knocks: Knock[]; closed: "" | "tries" | "time"; rest: number }
/** `doors`: this PC knows doors and the table. Nothing of them is sent to one that does not. */
export interface Seats { can: boolean; max: number; list: Seat[]; code: SeatCode | null; doors: boolean; party: Party | null }
/** What this phone is to the PC when it is a guest's. */
/** `waiting`: at the door, not let in yet. `over`: the last word to one who is not let in, whose door has
 *  closed, or ("later") whose place went to others who wait: that one may knock again. */
export interface Guest { seat: number; name: string; label: string; playing: boolean; match: boolean; waiting: boolean; over: "" | "no" | "closed" | "later" }
/** One at the table. The host's `label` is "". `plays`: in the next match, or in the one that is starting or on. */
export interface Person { label: string; host: boolean; you: boolean; online: boolean; ready: boolean; plays: boolean; wish: number }
/** A match on offer, in titles: "" is a surprise map and the standard kind. */
export interface TableCard { map: string; mode: string; worms: number; opponents: number }
/** What a guest sees of the table. `n` counts the deals. `match`: the one that is starting. `party`: the open door, to bring somebody. */
export interface Table { people: Person[]; max: number; n: number; deal: TableCard[]; pick: number; starting: boolean; match: TableCard | null; party: { link: string; qr: string[] } | null }

const seatNo = (v: unknown): number | null => (Number.isInteger(v) && (v as number) >= 0 && (v as number) < 100 ? (v as number) : null);
/** A guest's name as it is sent and shown: cleaned, at most 16 characters. */
export const seatName = (v: unknown) => words(v, 16);
const seatLabel = (v: unknown) => words(v, 24);

/** A link with its code. Only a link of the kind that belongs there is ever shown or shared, and of it only the fields: the
 *  address and the picture are this app's own. (The PC's `qr` is not looked at.) */
function coded(v: unknown, kind: "phone" | "door" | "lobby"): { link: string; qr: string[] } | null {
  const c = obj(v), link = str(c.link), parsed = parseLink(link);
  const is = parsed.ok ? (parsed.door ? "door" : parsed.guest ? "phone" : "") : parsed.why;
  if (link.length > 1000 || !/^https?:\/\/[^\s#]+#[^\s#]+$/.test(link) || is !== kind) return null;
  const own = parsed.ok ? partyHref(parsed.link, parsed.door) : parsed.why === "lobby" ? lobbyHref(parsed.lobby) : "";
  return { link: own, qr: qrRows(own) };
}

function seatCode(c: Raw, now: number): SeatCode | null {
  const code = coded(c, "phone"), msLeft = num(c.msLeft);
  return code && msLeft > 0 ? { ...code, msLeft: Math.min(msLeft, 600_000), at: now } : null;
}

function party(p: Raw, now: number): Party | null {
  if (p.closed === "tries" || p.closed === "time") return { link: "", qr: [], msLeft: 0, at: now, knocks: [], closed: p.closed, rest: 0 };
  const code = coded(p, "door"), msLeft = num(p.msLeft);
  if (!code || msLeft <= 0) return null;
  const seen = new Set<number>(), knocks: Knock[] = [];
  for (const k of list(p.knocks)) {
    const seat = seatNo(k.seat);
    if (seat === null || seen.has(seat)) continue;
    seen.add(seat);
    knocks.push({ seat, name: seatName(k.name), label: seatLabel(k.label), online: k.online === true, said: str(k.label) });
  }
  return { ...code, msLeft: Math.min(msLeft, 12 * 3_600_000), at: now, knocks: knocks.slice(0, 3), closed: "", rest: Math.min(3600, Math.max(0, Math.ceil(num(p.rest)))) };
}

const cardNo = (v: unknown): number => (Number.isInteger(v) && (v as number) >= 0 && (v as number) <= 2 ? (v as number) : -1);
const tableCard = (v: unknown): TableCard => {
  const c = obj(v), n = (x: unknown, from: number, to: number) => Math.max(from, Math.min(to, Math.floor(num(x, from))));
  return { map: words(c.map, 48), mode: words(c.mode, 48), worms: n(c.worms, 1, 8), opponents: n(c.opponents, 0, 3) };
};

/** null: not a table. */
export function table(m: Raw): Table | null {
  const people = list(m.people).slice(0, 4).map((p) => ({
    label: seatLabel(p.label), host: p.host === true, you: p.you === true, online: p.online === true, ready: p.ready === true, plays: p.plays === true, wish: cardNo(p.wish),
  }));
  if (!people.length) return null;
  const deal = list(m.deal).slice(0, 3).map(tableCard), pick = cardNo(m.pick), starting = m.state === "starting";
  return {
    people, max: Math.min(4, Math.max(people.length, Math.floor(num(m.max, 4)))), n: num(m.n), deal, pick: pick < deal.length ? pick : -1,
    starting, match: starting && m.match && typeof m.match === "object" ? tableCard(m.match) : null, party: m.party ? coded(m.party, "door") : null,
  };
}

/** null: nothing of section 15 is shown. */
export function seats(m: Raw, now: number): Seats | null {
  if (typeof m.can !== "boolean" || !Array.isArray(m.list)) return null;
  const seen = new Set<number>(), all: Seat[] = [];
  for (const g of list(m.list)) {
    const seat = seatNo(g.seat);
    if (seat === null || seen.has(seat)) continue;
    seen.add(seat);
    all.push({ seat, name: seatName(g.name), label: seatLabel(g.label), online: g.online === true, playing: g.playing === true, ready: g.ready === true, wish: cardNo(g.wish) });
  }
  return { can: m.can, max: Math.min(3, Math.max(0, Math.floor(num(m.max, 3)))), list: all.slice(0, 3), code: m.code ? seatCode(obj(m.code), now) : null,
    doors: m.doors === true, party: m.doors === true && m.party ? party(obj(m.party), now) : null };
}

export function guest(m: Raw): Guest | null {
  const seat = seatNo(m.seat);
  return seat === null ? null : { seat, name: seatName(m.name), label: seatLabel(m.label), playing: m.playing === true, match: m.match === true,
    waiting: m.waiting === true, over: m.over === "no" || m.over === "closed" || m.over === "later" ? m.over : "" };
}

// ---------------------------------------------------------------- setting up the lobby with AI (section 13)
export interface AiChange { label: string; from: string; to: string; names: string }
/** A proposal of rules. `id` and `rev` name exactly what is shown: a decision carries both. */
export interface AiItem {
  id: number;
  rev: string;
  status: "waiting" | "inuse";
  /** "claude": the host asked, here or on the PC. "assistant": one connected to the game by itself. */
  from: "claude" | "assistant";
  title: string;
  summary: string;
  changes: AiChange[];
  /** Changes left out of `changes`. */
  more: number;
  stale: boolean;
  live: boolean;
  undo: boolean;
}
export interface Ai {
  can: "ok" | "setup" | "checking";
  job: { n: number; steps: string[] } | null;
  item: AiItem | null;
  said: string;
  error: string;
}

/** Words of any length: control characters become spaces, what cannot be seen goes (visible.ts); trimmed and cut at `max` characters. */
export function words(v: unknown, max: number): string {
  if (typeof v !== "string") return "";
  const text = visible(v).replace(/[\u0000-\u0020\u007f-\u009f]+/g, " ").trim();
  return cut(text, max);
}
const count = (v: unknown) => Math.max(0, Math.floor(num(v)));

/** Change rows, checked and cut at 40; `more` adds the ones left out. */
function changeRows(i: Raw): { changes: AiChange[]; more: number } {
  const rows = list(i.changes).map((c) => ({ label: words(c.label, 80), from: words(c.from, 40), to: words(c.to, 40), names: words(c.names, 160) })).filter((c) => c.label);
  return { changes: rows.slice(0, 40), more: count(i.more) + Math.max(0, rows.length - 40) };
}

function aiItem(i: Raw): AiItem | null {
  const n = num(i.id), rev = str(i.rev);
  if (!(n >= 1) || !rev || rev.length > 128) return null;
  if ((i.status !== "waiting" && i.status !== "inuse") || (i.from !== "claude" && i.from !== "assistant")) return null;
  return {
    id: n, rev, status: i.status, from: i.from, title: words(i.title, 80), summary: words(i.summary, 600), ...changeRows(i),
    stale: i.stale === true, live: i.live === true, undo: i.undo === true,
  };
}

/** null: nothing to show. */
export function ai(m: Raw): Ai | null {
  if (m.can !== "ok" && m.can !== "setup" && m.can !== "checking") return null;
  const job = m.job && typeof m.job === "object" ? (m.job as Raw) : null;
  return {
    can: m.can,
    job: job && { n: count(job.n), steps: (Array.isArray(job.steps) ? job.steps : []).slice(-12).map((s) => words(s, 80)).filter(Boolean) },
    item: aiItem(obj(m.item)),
    said: words(m.said, 300),
    error: /^[a-z_-]{1,24}$/.test(str(m.error)) ? str(m.error) : "",
  };
}

// ---------------------------------------------------------------- the host's saved matches (section 13, "Saved matches")
/** One saved match. `ok` false: it cannot be played on this PC, `why` says so ("mod": `needs` names the missing one). */
export interface Preset { id: string; name: string; ok: boolean; about: string; why: "" | "mod" | "broken"; needs: string }
/** The saved match put in use from the phone, while it is still the host's rules. */
export interface PresetUsed { id: string; name: string; rev: string; changes: AiChange[]; more: number; live: boolean; undo: boolean }
export interface Presets {
  /** "old": Landsraad on the PC is too old for this; nothing but a line saying so. */
  can: "ok" | "old";
  list: Preset[];
  more: number;
  used: PresetUsed | null;
}
const SLUG = /^[a-z0-9_-]{1,64}$/;

/** null: nothing to show. */
export function presets(m: Raw): Presets | null {
  if (m.can === "old") return { can: "old", list: [], more: 0, used: null };
  if (m.can !== "ok") return null;
  const seen = new Set<string>();
  const all = list(m.list).map((p): Preset => ({
    id: str(p.id), name: words(p.name, 60), ok: p.ok === true, about: p.ok === true ? words(p.about, 120) : "",
    why: p.ok === true ? "" : p.why === "mod" ? "mod" : "broken", needs: p.ok === true ? "" : words(p.needs, 40),
  })).filter((p) => SLUG.test(p.id) && p.name && !seen.has(p.id) && seen.add(p.id));
  const u = obj(m.used), id = str(u.id), rev = str(u.rev);
  const used = SLUG.test(id) && rev && rev.length <= 128
    ? { id, name: words(u.name, 60), rev, ...changeRows(u), live: u.live === true, undo: u.undo === true } : null;
  return { can: "ok", list: all.slice(0, 20), more: count(m.more) + Math.max(0, all.length - 20), used };
}
