// The turn's plan, worked out without the DOM so node --test drives it: sensible defaults, the target list, which map
// labels fit, and which graded level belongs to which turn.
import { type Id, type Options, same, type Team, type Weapon, type World, type Worm } from "./messages";

/** A weapon that can be used now: ammo left (or endless) and somebody alive in reach. */
export function usable(w: Weapon, world: World | null): boolean {
  if (w.ammo === 0) return false;
  return w.targets.some((t) => !world || world.worms.some((x) => same(x.id, t)));
}

/** Whether the weapon has a shot from where the worm stands at this target (or at anyone alive); null while unknown. */
export function clearShot(w: Weapon, world: World | null, target?: Id | null): boolean | null {
  if (!w.here) return null;
  return w.here.some((t) => (target === undefined || same(t, target)) && (!world || world.worms.some((x) => same(x.id, t))));
}

/** How a weapon gets at this target (or at anyone alive): from here, after a walk, not at all, "look" while that is still
 * being worked out (or the PC never says), null while nothing is known. */
export type Reach = "clear" | "walk" | "none" | "look" | null;
export function reachOf(w: Weapon, world: World | null, target?: Id | null): Reach {
  const clear = clearShot(w, world, target);
  if (clear === null) return null;
  if (clear) return "clear";
  const alive = w.targets.filter((t) => (target === undefined || same(t, target)) && (!world || world.worms.some((x) => same(x.id, t))));
  if (w.walk?.some((x) => alive.some((t) => same(t, x.id)))) return "walk";
  return w.none && alive.every((t) => w.none!.some((n) => same(n, t))) ? "none" : "look";
}
const RANK = { clear: 0, walk: 1, look: 2, none: 3 };
const rank = (r: Reach) => RANK[r ?? "look"];

/** The level a worm has to play at to get to its shot at this target; 1 when any will do, or nothing is known. */
export const walkLevel = (w: Weapon, target: Id | null | undefined) => w.walk?.find((x) => same(x.id, target ?? null))?.level ?? 1;

/** The weapons as they are offered: those with a shot from here first, then those that walk for it, the rest last. */
export function offered(weapons: Weapon[], world: World | null): Weapon[] {
  const at = new Map(weapons.map((w) => [w, usable(w, world) ? rank(reachOf(w, world)) : 4]));
  return [...weapons].sort((a, b) => at.get(a)! - at.get(b)!);   // (a stable sort: by name, as they came, within each)
}

/** Why a weapon cannot be chosen just now, or "". One that can hit nobody is kept back only while another can, and not when
 * the player sends the worm somewhere first: from there it may. */
export function barred(w: Weapon, weapons: Weapon[], world: World | null, stops: number): string {
  if (!usable(w, world)) return w.ammo === 0 ? "none left" : "nobody to aim at";
  if (stops || reachOf(w, world) !== "none") return "";
  return weapons.some((x) => usable(x, world) && ["clear", "walk"].includes(reachOf(x, world) ?? "")) ? "can't reach" : "";
}

/**
 * The weapon a turn starts with: one with a shot from here, else one that can walk to its shot, else any; of those the last
 * one used this match, else the Bazooka (the list is in name order, and its first may only reach whom it can touch), else the first.
 */
export function defaultWeapon(options: Options, last: Id | null, world: World | null): Id | null {
  const ok = options.weapons.filter((w) => usable(w, world));
  const best = Math.min(...ok.map((w) => rank(reachOf(w, world))));
  const from = ok.filter((w) => rank(reachOf(w, world)) === best);
  return (from.find((w) => same(w.id, last)) ?? from.find((w) => /bazooka$/i.test(String(w.id))) ?? from[0])?.id ?? null;
}

const teamOf = (world: World, worm: Worm): Team | undefined => world.teams.find((t) => same(t.id, worm.team));
const isOurs = (world: World, worm: Worm) => !!teamOf(world, worm)?.yours;

/** The nearest living enemy with a shot from here, else with one after a walk, else the nearest; a worm of ours only when there is nobody else. */
export function defaultTarget(weapon: Weapon, world: World | null, me: Id | null): Id | null {
  if (!world) return weapon.targets[0] ?? null;
  const from = world.worms.find((w) => same(w.id, me));
  const alive = weapon.targets.map((t) => world.worms.find((w) => same(w.id, t))).filter((w): w is Worm => !!w);
  if (!alive.length) return null;
  const d = (w: Worm) => (from ? Math.hypot(w.x - from.x, w.z - from.z) : 0);
  const walk = (w: Worm) => rank(reachOf(weapon, world, w.id));
  const sorted = [...alive].sort((a, b) => Number(isOurs(world, a)) - Number(isOurs(world, b)) || walk(a) - walk(b) || d(a) - d(b) || String(a.id).localeCompare(String(b.id)));
  return sorted[0]!.id;
}

/** The levels whose walk is ringed round the worm: the least, the middle and the most. */
export const RING_LEVELS = [1, 3, 6];
/**
 * The walk rings round the worm, from the PC's walk limit for each level: [] from a PC that does not say. A walk is measured
 * along the ground, round what is in the way, so a straight line is the most it can come to: each ring is "at best".
 */
export function walkRings(options: Options | null): { level: number; r: number }[] {
  const reach = options?.reach;
  if (!reach || reach.length !== 6) return [];
  return RING_LEVELS.map((level) => ({ level, r: reach[level - 1]! })).filter((x) => x.r > 0);
}

export interface Caught { id: Id; name: string; ours: boolean }
/**
 * The worms that a blast of `radius` on the target could reach as well, nearest first; the target itself is not one of them.
 * Measured from where they stand now, without walls or the ground in between: at best (or at worst).
 */
export function inBlast(world: World | null, target: Id | null | undefined, radius: number | undefined): Caught[] {
  if (!world || target === null || target === undefined || !radius || radius <= 0) return [];
  const at = world.worms.find((w) => same(w.id, target));
  if (!at) return [];
  const d = (w: Worm) => Math.hypot(w.x - at.x, w.y - at.y, w.z - at.z);
  return world.worms.filter((w) => !same(w.id, at.id) && w.hp > 0 && d(w) <= radius)
    .sort((a, b) => d(a) - d(b) || String(a.id).localeCompare(String(b.id)))
    .map((w) => ({ id: w.id, name: w.name, ours: isOurs(world, w) }));
}

/** One line about who else the blast could catch: "" when nobody. Our own are marked. */
export function blastWords(caught: Caught[]): string {
  if (!caught.length) return "";
  const names = caught.map((c) => (c.ours ? `${c.name} (ours!)` : c.name));
  const list = names.length === 1 ? names[0] : `${names.slice(0, -1).join(", ")} and ${names.at(-1)}`;
  return `The blast could also catch ${list}.`;
}

export interface TargetRow { id: Id; name: string; hp: number; colour: number; dist: number; near: boolean }
/**
 * What becomes of the plan's shot, in plain words; "" when there is nothing to say. `clear`: from clearShot. `finds`: from a
 * PC that finds the shot by itself, how the weapon gets at the target and the level its walk asks for; null from one that skips.
 * `searched`: its search is over, and what it did not find is not known.
 */
export function shotWords(clear: boolean | null, stops: number, anyClear: boolean, finds: { reach: Reach; level: number; searched?: boolean } | null = null): { text: string; walk: boolean } {
  if (finds && (stops || clear === false)) {
    if (stops) return { text: "Shoots after the walk. With no clear shot from there, it looks for one close by.", walk: false };
    if (finds.reach === "walk")
      return { text: finds.level > 1 ? `Walks closer to shoot. That takes level ${finds.level} or better; below it, your worm takes another shot.`
        : "Walks closer first, then shoots.", walk: false };
    if (finds.reach === "none") return { text: "Can't hit this one. Your worm will use another weapon or go for another target.", walk: true };
    if (finds.searched) return { text: "May not reach. Your worm looks again on its turn, and takes another shot if it can't.", walk: false };
    return { text: "No clear shot from here. Looking for a spot to shoot from…", walk: false };
  }
  if (stops) return { text: "Shoots after the walk, if it can see the target from there. If not, it skips the turn.", walk: false };
  if (clear === null) return { text: "Checking for a clear shot from here…", walk: false };
  if (clear) return { text: "Clear shot from here.", walk: false };
  return { text: anyClear ? "No clear shot from here: walk closer, or pick another. As it is, it skips the shot."
    : "Nothing has a clear shot from here: tap the map to walk closer first.", walk: true };
}
export interface TargetGroup { name: string; colour: number; ours: boolean; rows: TargetRow[] }

/** Enemies first, a team at a time (nearest team first), each sorted by distance; our own worms last. Deterministic. */
export function targetGroups(targets: Id[], world: World | null, me: Id | null): TargetGroup[] {
  if (!world) return [{ name: "Targets", colour: 0, ours: false, rows: targets.map((id) => ({ id, name: `Worm ${id}`, hp: 0, colour: 0, dist: 0, near: false })) }];
  const from = world.worms.find((w) => same(w.id, me));
  // "Near": within a third of the widest gap between two worms on this map.
  let widest = 1;
  for (const a of world.worms) for (const b of world.worms) widest = Math.max(widest, Math.hypot(a.x - b.x, a.z - b.z));
  const groups = new Map<string, TargetGroup>();
  for (const id of targets) {
    const w = world.worms.find((x) => same(x.id, id));
    if (!w) continue;
    const team = teamOf(world, w);
    const key = String(w.team);
    const dist = from ? Math.hypot(w.x - from.x, w.z - from.z) : 0;
    const g = groups.get(key) ?? { name: team?.name ?? `Team ${key}`, colour: team?.colour ?? (Number(w.team) || 0) & 3, ours: !!team?.yours, rows: [] };
    g.rows.push({ id: w.id, name: w.name, hp: w.hp, colour: g.colour, dist, near: !!from && dist <= widest / 3 });
    groups.set(key, g);
  }
  const all = [...groups.values()];
  for (const g of all) g.rows.sort((a, b) => a.dist - b.dist || String(a.id).localeCompare(String(b.id)));
  return all.sort((a, b) => Number(a.ours) - Number(b.ours) || a.rows[0]!.dist - b.rows[0]!.dist || a.name.localeCompare(b.name));
}

/** A text label on the map: its box, and how much it matters (higher wins). */
export interface Label { id: string; x: number; y: number; w: number; h: number; priority: number }

/** A box on the map: left, top, width, height. */
export type Box = Pick<Label, "x" | "y" | "w" | "h">;
const overlaps = (a: Box, b: Box) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;

/** Round a ring, where its label is tried: straight up first, then the upper slants, the sides, and last below. */
const RING_LABEL_ANGLES = [-90, -60, -120, -30, -150, 0, 180, 30, 150, 60, 120, 90].map((d) => (d * Math.PI) / 180);
/**
 * Where each walk ring's "Lv N" goes, its middle: just outside its ring, at the first angle where it stays clear of `avoid`
 * (the worms' name tags and tokens), of the labels placed before it and of the map's edges (`view`: x, y, width, height).
 * A label with no such place is left out: a ring says enough without it.
 */
export function ringLabels(at: { x: number; z: number }, rings: { level: number; r: number }[], font: number, avoid: Box[],
  view: [number, number, number, number]): { level: number; x: number; y: number }[] {
  const placed: { level: number; x: number; y: number }[] = [];
  const taken = [...avoid];
  const [vx, vy, vw, vh] = view;
  for (const ring of rings) {
    const w = `Lv ${ring.level}`.length * font * 0.56, h = font, gap = font * 0.3;
    for (const a of RING_LABEL_ANGLES) {
      const c = Math.cos(a), s = Math.sin(a);
      // Far enough out along that angle for the whole box to clear the ring.
      const d = ring.r + gap + Math.abs(c) * w / 2 + Math.abs(s) * h / 2;
      const x = at.x + c * d, y = at.z + s * d;
      const box = { x: x - w / 2, y: y - h / 2, w, h };
      if (box.x < vx || box.y < vy || box.x + w > vx + vw || box.y + h > vy + vh) continue;
      if (taken.some((t) => overlaps(box, t))) continue;
      placed.push({ level: ring.level, x, y });
      taken.push(box);
      break;
    }
  }
  return placed;
}

/** The labels that can be drawn without any two overlapping: the more important one stays. */
export function declutter(labels: Label[]): Set<string> {
  const kept: Label[] = [];
  for (const l of [...labels].sort((a, b) => b.priority - a.priority)) {
    const hits = kept.some((k) => overlaps(l, k));
    if (!hits) kept.push(l);
  }
  return new Set(kept.map((l) => l.id));
}

/** The level graded for `turn`, or null: a level is never shown for another turn than the one it belongs to. */
export function gradedFor(graded: { turn: string; level: number } | null, turn: string | null | undefined): number | null {
  return graded && turn && graded.turn === turn ? graded.level : null;
}

/** How long a map hint stays up when nothing else clears it. */
export const HINT_MS = 3000;

/** The view box for a map element of `aspect` (width / height) that holds `box` with an 8% margin, centred. */
export function fitBox(box: [number, number, number, number], aspect: number): [number, number, number, number] {
  const [x0, z0, x1, z1] = box;
  let w = Math.max(1, x1 - x0) * 1.08, h = Math.max(1, z1 - z0) * 1.08;
  const a = aspect > 0 && Number.isFinite(aspect) ? aspect : 1;
  if (w / h > a) h = w / a;
  else w = h * a;
  const cx = (x0 + x1) / 2, cz = (z0 + z1) / 2;
  return [cx - w / 2, cz - h / 2, w, h];
}
