// erg-scene/1|2 and erg-patch/1|2: the scene the level service sends and the patch the editor saves (the C++ model is
// src/erg/scene.h and patch.h; the JSON Schemas are docs/erg-{scene,patch}-{1,2}.schema.json). A document is /2 only when
// it uses a /2 feature (objects, a Survivor twin, a level script, new frames, a painted surround, trims).
// Positions, scales and voxel coordinates are .xan units; water is in world units (20 per .xan unit), sea level 0.

export const SCENE_FORMAT = "erg-scene/1";
export const PATCH_FORMAT = "erg-patch/1";
export const SCENE_FORMAT_2 = "erg-scene/2";
export const PATCH_FORMAT_2 = "erg-patch/2";
export type SceneFormat = typeof SCENE_FORMAT | typeof SCENE_FORMAT_2;
export type PatchFormat = typeof PATCH_FORMAT | typeof PATCH_FORMAT_2;
export const WORLD_PER_XAN = 20;
export const KNOT_RESOURCE = "CheesyGrinWorm";   // the non-visual marker every knot detail uses (spawns and objects)
/** newFrameSide: the game asserts on a frame side over 31; legacyNewFrameSide: blocks of 32 made before that was known
 * still load (level.save warns). voxelCells: the game counts X*Y*Z of every voxel frame in 16 bits and crashes past it.
 * newFrameScale: an added block's uniform scale, map units per voxel. */
export const LIMITS = {
  frames: 4096, details: 65536, frameVoxels: 262144, ops: 20000, patchBytes: 4 << 20, runsPerFrame: 2000, runVoxels: 1 << 23,
  objects: 256, newFrames: 64, newFrameSide: 31, legacyNewFrameSide: 32, voxelCells: 65535, newFrameScale: { min: 0.5, max: 4 }, cornerOffset: 64,
  telepadGroups: 8, hmpSide: 100, hmpCells: 10000, hmpBytes: 50000,
};

export type Vec3 = [number, number, number];
export type Role = "scenery" | "spawn" | "object" | "camera" | "light" | "emitter" | "sound" | "collision" | "marker" | "other";
export const ROLES: readonly Role[] = ["scenery", "spawn", "object", "camera", "light", "emitter", "sound", "collision", "marker", "other"];
export const THEMES = ["ARABIAN", "WILDWEST", "CAMELOT", "PREHISTORIC", "BUILDING", "ARCTIC", "ENGLAND", "HORROR", "LUNAR", "PIRATE", "WAR"] as const;
export const TIMES_OF_DAY = ["DAY", "EVENING", "NIGHT"] as const;
/** random: the game places the worms; knots: worm slot i on the knot WORMi (WORM0-7); teams: each worm on
 * WORM<4 x team + its place in the team> (WORM0-15), so a team's worms stand at its own four knots; areas: the match
 * deals each team one of spawns.areas from its seed (SpawnAreas), and a team's worms stand on its area's knots. */
export type SpawnMode = "random" | "knots" | "teams" | "areas";
/** spawns.mode areas. Area i's knots are the next `knots` WORM<n> after the earlier areas' (area 0 on WORM0..). At
 * match start Melange deals the pattern's steps in order, each an unused area of its group picked by the match's seed
 * ("group:opposite": the partner, by `opposite`, of an area dealt earlier when it has one), then the rest in a seeded
 * order, and shuffles the match's teams over the dealt areas. A team past the areas, or a worm past its area's knots,
 * keeps the game's random spawn. */
export interface SpawnArea { name: string; group: string; knots: number; }
export interface Spawns { mode: SpawnMode; areas?: SpawnArea[]; pattern?: string[]; opposite?: [number, number][]; }
export const SPAWN_AREA_LIMITS = { areas: 8, knotsPerArea: 8, knots: 32, steps: 8 } as const;
const GROUP_RE = /^[a-z][a-z0-9_]{0,15}$/;
/** The first WORM<n> of area i (the earlier areas' knots). */
export function areaFirstKnot(areas: readonly SpawnArea[], i: number): number {
  let n = 0;
  for (let k = 0; k < i && k < areas.length; k++) n += areas[k].knots;
  return n;
}
export type HmpMode = "copy" | "none" | "flat" | "paint";

export interface Sha256Set { xan: string; xom: string; hmp: string | null; }
export interface SceneBase { key: string; source: "game" | "pack"; file: string; sha256: Sha256Set; }
export interface PatchBase { key: string; source: "game" | "pack"; sha256: Sha256Set; }
export interface Registry { levelType: number; themeType: number; scripts: string[]; previewType: number; }
export interface Databank { theme: string; timeOfDay: string; materialFile: string; heightmapBase: string; heightmapSecond: string; }

export interface Frame {
  id: number; parent: number | null; name: string;
  pos: Vec3; rot: Vec3; scale: Vec3;           // rot: Euler radians
  size: Vec3;                                   // X, Y, Z voxels
  voxels: number | null; heightMap: number | null;   // blob refs
  folder: boolean;
  new?: boolean;                                // an added block: id -1..-64, under the Scene frame
  /** An added block's corner offsets, voxels: (X+1)*(Z+1) numbers row by row along x. The engine moves each column's
   * vertices (its bottom too) up by the bilinear offset of its corners, drawn and for collision. Absent: zeros. */
  corners?: number[];
}
export interface Detail {
  id: number; src: number | null; frame: number; name: string; resource: string;
  pos: Vec3; rot: Vec3; scale: Vec3; voxelPos: Vec3; role: Role;
}
export interface Blob { ref: number; kind: "voxels" | "heightMap" | "hmp"; frame: number; bytes: number; }

export type CrateKind = "weapon" | "health" | "utility";
export type CrateSpec =
  | { kind: "weapon" | "utility"; contents: string; count?: number; hitpoints?: number; parachute?: boolean }
  | { kind: "health"; amount: number; hitpoints?: number; parachute?: boolean };
export interface TriggerSpec { index: number; radius?: number; teamCollect?: number; teamDestroy?: number; hitpoints?: number; wormCollect?: boolean; }
/** The mine factory's settings (all optional; absent = the game's kMineFactoryData). `activation`: it fires when fewer
 * than this many mines are in the level (0-255, game 20); `inactiveTurns`: turn starts it waits after it is placed
 * and after each fire (0-255, game 7); `schemeMines: false`: the scheme's 15 random start mines are not placed;
 * `keepKnot: true`: when the factory's drop from its knot hits no land, it stays at its knot instead of the match's
 * stale sweep point (Melange 0.13+; an older game ignores it); `launchHeight` (1-255) and `launchRadius` (0-255), map
 * units: each mine it fires appears that high over it and within that radius round it and falls from there, instead of
 * the game's placement over random worms and objects (Melange 0.13+; an older game ignores them). `launchers` (1-8
 * [x, y, z] points, whole world units within 100000): a fire's mines are shared out over them and each erupts straight
 * up from a spot within `launchRadius` of its launcher, `launchHeight` high, and falls back there (the engine runs one
 * factory a match, so these are the one factory's launch points; Melange 0.13+). `throw`: each fired mine is lobbed
 * from its launcher (or the factory) at a landing point `minRange`-`maxRange` map units out, chosen by `pattern`
 * (random: any bearing; ring: a fire's mines spread round the compass; targets: `targetShare` % of them within
 * `scatter` map units of one of `targets`, [x, z] whole world units, the rest random), the arc topping out `apex` map
 * units over the higher end; `avoidWater` (default true) draws a landing point in the sea again; Melange lands each
 * mine where its flight first meets the land (the erg-mcp branch's Melange; an older game ignores it). `volley` (1-10):
 * at most that many mines a fire, whatever the engine's min(target - mines, 10) asked; `avoid` (up to 8 polylines of
 * 2-32 [x, z] whole world units) with `avoidRadius` (1-50 map units): a landing point within the radius of one of the
 * lines (a trail) is drawn again. */
export interface ThrowSpec { minRange?: number; maxRange: number; apex?: number; pattern?: "random" | "ring" | "targets"; avoidWater?: boolean; targets?: [number, number][]; scatter?: number; targetShare?: number;
  volley?: number; avoidRadius?: number; avoid?: [number, number][][]; }
export interface FactorySpec { activation?: number; inactiveTurns?: number; schemeMines?: boolean; keepKnot?: boolean; launchHeight?: number; launchRadius?: number; launchers?: [number, number, number][]; throw?: ThrowSpec; }
export type ObjectSpec =
  | { knot: string; type: "crate"; crate: CrateSpec }
  | { knot: string; type: "telepad"; group: number }
  | { knot: string; type: "trigger"; trigger: TriggerSpec }
  | { knot: string; type: "minefactory"; factory?: FactorySpec };
export type ObjectType = ObjectSpec["type"];
export interface ScriptMeta { present: boolean; sha256: string | null; }
/** scale: map units per voxel on every axis (1-4); absent is 1, and 1 is written by leaving it out. */
export interface NewFrame { tmp: number; parent: number; name: string; pos: Vec3; size: Vec3; scale?: number; corners?: number[]; }
/** A base frame's voxel box cut down to the cells [min, min + size) in the built level (scene.h FrameTrim): the scene
 * keeps the whole grid, so voxel edits still address it, and only the game's cell count sees the kept box. Every cell
 * outside it must be empty; a box with solid cells moves the frame by its offset from the grid's centre (its details
 * and child frames back), an empty box keeps the frame where it is (a base frame out of the cell count for one cell). */
export interface FrameTrim { frame: number; min: Vec3; size: Vec3; }
/** [start, count, value] over the 100x100 surround cells, row-major: heights 0..1, blend 0..255. */
export type HmpRun = [start: number, count: number, value: number];
export interface HmpRuns { heights?: HmpRun[]; blend?: HmpRun[]; }

export interface Scene {
  format: SceneFormat;
  stem: string; title: string;
  base: SceneBase;
  registry: Registry;
  databank: Databank;
  water: { level: number | null };
  spawns: Spawns;
  hmp: { mode: HmpMode; ref?: number };
  units: { worldPerXan: number };
  frames: Frame[];
  details: Detail[];
  blobs: Blob[];
  kind?: { survivor: boolean };
  objects?: ObjectSpec[];
  script?: ScriptMeta;
  /** erg-scene/2: base frames cut down in the build; absent or empty for none. */
  trims?: FrameTrim[];
  /** level.load only: resource -> preview key (preview.h DetailKey), for every distinct detail resource in the
   * scene, in any theme's bundle. Not part of the saved document. */
  previews?: Record<string, string>;
}

export interface DetailFields { name?: string; resource?: string; pos?: Vec3; rot?: Vec3; scale?: Vec3; voxelPos?: Vec3; }
export type VoxelRun = [start: number, count: number, value: number];
export type Op =
  | ({ op: "set"; src: number } & DetailFields)
  | { op: "add"; frame: number; detail: DetailFields & { name: string; resource: string; pos: Vec3 } }
  | { op: "remove"; src: number }
  | { op: "voxels"; frame: number; runs: VoxelRun[] }
  | ({ op: "addFrame" } & NewFrame)
  | ({ op: "hmp" } & HmpRuns)
  | ({ op: "trimFrame" } & FrameTrim);

export interface Patch {
  format: PatchFormat;
  stem: string; title: string;
  base: PatchBase;
  databank?: Partial<Databank>;
  water?: { level: number | null };
  spawns?: Spawns;
  hmp?: { mode: HmpMode };
  ops: Op[];
  kind?: { survivor: boolean };
  objects?: ObjectSpec[];
  script?: ScriptMeta;
}

export interface Validation { ok: boolean; errors: string[]; }

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === "object" && v !== null && !Array.isArray(v);
const isInt = (v: unknown, lo: number, hi: number) => typeof v === "number" && Number.isInteger(v) && v >= lo && v <= hi;
const isNum = (v: unknown, lim: number) => typeof v === "number" && Number.isFinite(v) && Math.abs(v) <= lim;
const isVec = (v: unknown, lim = 1e6): v is Vec3 => Array.isArray(v) && v.length === 3 && v.every((c) => isNum(c, lim));
export const printable = (s: unknown, min: number, max: number): s is string =>
  typeof s === "string" && s.length >= min && s.length <= max && /^[\x20-\x7e]*$/.test(s);
const isHex64 = (s: unknown) => typeof s === "string" && /^[0-9a-f]{64}$/.test(s);

class Checker {
  errors: string[] = [];
  fail(path: string, why: string): false {
    if (this.errors.length < 50) this.errors.push(`${path}: ${why}`);
    return false;
  }
  keys(o: Obj, allowed: readonly string[], path: string): boolean {
    for (const k of Object.keys(o)) if (!allowed.includes(k)) return this.fail(path, `unknown key '${k}'`);
    return true;
  }
}

/** Knot rules: CRATE_<n>, TP_<g>_<n> (g = the group), TRIG_<n> (n 0-255, no leading zeros) and minefactory. */
export function validKnot(knot: string, type: ObjectType, group = 0): boolean {
  const n = "(0|[1-9][0-9]{0,2})";
  const idx = (m: RegExpMatchArray | null) => !!m && Number(m[1]) <= 255;
  switch (type) {
    case "crate": return idx(knot.match(new RegExp(`^CRATE_${n}$`)));
    case "trigger": return idx(knot.match(new RegExp(`^TRIG_${n}$`)));
    case "telepad": return Number.isInteger(group) && group >= 1 && group <= LIMITS.telepadGroups && idx(knot.match(new RegExp(`^TP_${group}_${n}$`)));
    case "minefactory": return knot === "minefactory";
  }
  return false;
}

/** CRATE_<n>, TP_<g>_<n>, TRIG_<n> or minefactory: the knot of a level object. */
export function isObjectKnot(name: string): boolean {
  const g = /^TP_([1-8])_/.exec(name);
  return name === "minefactory" || validKnot(name, "crate") || validKnot(name, "trigger") || (!!g && validKnot(name, "telepad", Number(g[1])));
}

export const validContentsName = (s: unknown): s is string => typeof s === "string" && /^[A-Za-z][A-Za-z0-9_]{0,62}$/.test(s);

export const validNewFrameScale = (v: unknown): v is number =>
  typeof v === "number" && Number.isFinite(v) && v >= LIMITS.newFrameScale.min && v <= LIMITS.newFrameScale.max;
/** A new frame's corner offsets for a frame of `size`: (X+1)*(Z+1) finite numbers within ±LIMITS.cornerOffset. */
export const validCorners = (v: unknown, size: number[]): v is number[] =>
  Array.isArray(v) && v.length === (size[0] + 1) * (size[2] + 1) &&
  v.every((x) => typeof x === "number" && Number.isFinite(x) && Math.abs(x) <= LIMITS.cornerOffset);

/** X*Y*Z over every frame with voxels, base and added (a trimmed frame's kept box): the count the game keeps in 16 bits
 * (LIMITS.voxelCells). */
export function voxelCells(s: Pick<Scene, "frames" | "trims">): number {
  const trims = new Map((s.trims ?? []).map((t) => [t.frame, t.size]));
  let n = 0;
  for (const f of s.frames) {
    if (f.voxels === null) continue;
    const size = trims.get(f.id) ?? f.size;
    n += size[0] * size[1] * size[2];
  }
  return n;
}

/** A trim's shape against the scene: a base frame with voxels, the box at least a cell a side and inside its grid. */
export function trimProblem(s: Pick<Scene, "frames">, t: FrameTrim): string | null {
  const f = s.frames.find((x) => x.id === t.frame);
  if (!f || f.new) return `frame ${t.frame} is not a frame of the base`;
  if (f.voxels === null) return `frame ${t.frame} has no voxels`;
  for (let k = 0; k < 3; k++)
    if (!Number.isInteger(t.min[k]) || !Number.isInteger(t.size[k]) || t.min[k] < 0 || t.size[k] < 1 || t.min[k] + t.size[k] > f.size[k])
      return `frame ${t.frame}: the box must be at least 1 cell a side and inside the frame's ${f.size.join("x")} grid`;
  return null;
}

/** What the game would assert or crash on in a scene that still loads here: added blocks over 31 a side (made before
 * the limit was known; a warning) and more cells than LIMITS.voxelCells (export, build and Test refuse). The server's
 * level.save sends the same warnings (scene.cpp EngineWarnings). */
export function engineWarnings(s: Pick<Scene, "frames" | "trims">): string[] {
  const out: string[] = [];
  for (const f of s.frames)
    if (f.new && Math.max(...f.size) > LIMITS.newFrameSide)
      out.push(`block '${f.name}' is ${f.size.join("x")}: the game asserts on a side over ${LIMITS.newFrameSide} voxels (remove it and add it again at ${LIMITS.newFrameSide})`);
  const cells = voxelCells(s);
  if (cells > LIMITS.voxelCells)
    out.push(`the level's voxel frames hold ${cells} cells (X*Y*Z, solid or empty) and the game crashes loading more than ${LIMITS.voxelCells}`);
  return out;
}

export function sceneUsesV2(s: Scene): boolean {
  return !!s.kind?.survivor || !!s.objects?.length || !!s.script?.present || s.hmp.mode === "paint" || s.hmp.ref !== undefined ||
    s.frames.some((f) => f.new) || s.blobs.some((b) => b.kind === "hmp") || !!s.trims?.length;
}

export function patchUsesV2(p: Patch): boolean {
  return !!p.kind?.survivor || !!p.objects?.length || !!p.script?.present || p.hmp?.mode === "paint" ||
    p.ops.some((o) => o.op === "addFrame" || o.op === "hmp" || o.op === "trimFrame" || (o.op === "voxels" && o.frame < 0));
}

/** A /1 scene as a /2 one in memory (no /2 feature is added, so it still saves as /1). */
export function upgrade(s: Scene): Scene {
  const out: Scene = structuredClone(s);
  out.format = SCENE_FORMAT_2;
  out.kind = out.kind ?? { survivor: false };
  out.objects = out.objects ?? [];
  out.script = out.script ?? { present: false, sha256: null };
  return out;
}

export function validRunValue(v: number): boolean {
  return Number.isInteger(v) && v >= 0 && v <= 0xffffff && ((v & 3) === 0 || (v & 3) === 3);
}

/** Derived exactly as the server does (src/erg/scene.cpp DeriveRole). */
export function deriveRole(name: string, resource: string): Role {
  const n = name.toUpperCase(), r = resource.toUpperCase();
  if (isObjectKnot(name)) return "object";
  if (/^WORM\d/.test(n) || r === "CHEESYGRINWORM") return "spawn";
  if (["MINE", "OILDRUM", "MINEFACTORY", "TELEPAD"].includes(n) || r.includes("MINE") || r.includes("OILDRUM") ||
      r.includes("OIL DRUM") || r === "TELEPAD" || r.includes("CRATE") || r === "TARGET") return "object";
  if (r === "CAMERA" || r === "LOOKAT POINT") return "camera";
  if (r === "LIGHT" || n.includes("PNTLGHT")) return "light";
  if (r.includes("PARTICLE EMITTER") || n.includes("EMITTER")) return "emitter";
  if (r === "SOUND EFFECT") return "sound";
  if (r.includes("COLLISION SPHERE") || n.includes("RAND SPAWN VOLUME")) return "collision";
  if (r === "AXIS" || r === "UNIT" || r === "WATER" || n.includes("STATUE SPAWN")) return "marker";
  if (n.includes("VISIBLE") || n.includes("PROP") || n.includes("STANDIN")) return "scenery";
  return "other";
}

function checkDatabank(c: Checker, db: Obj, partial: boolean) {
  if (!c.keys(db, ["theme", "timeOfDay", "materialFile", "heightmapBase", "heightmapSecond"], "databank")) return;
  for (const [k, v] of Object.entries(db)) if (typeof v !== "string") c.fail(`databank.${k}`, "must be a string");
  const theme = db.theme as string | undefined, tod = db.timeOfDay as string | undefined, mf = db.materialFile as string | undefined;
  if ((!partial || theme) && !THEMES.includes(theme as (typeof THEMES)[number])) c.fail("databank.theme", "not one of the eleven themes");
  if ((!partial || tod) && !TIMES_OF_DAY.includes(tod as (typeof TIMES_OF_DAY)[number])) c.fail("databank.timeOfDay", "must be DAY, EVENING or NIGHT");
  if (mf && (!printable(mf, 1, 120) || mf.includes("..") || mf.includes(":") || /^[\\/]/.test(mf) || !/\.txt$/i.test(mf)))
    c.fail("databank.materialFile", "must be a relative .txt path inside the install");
  for (const k of ["heightmapBase", "heightmapSecond"]) if (db[k] && !printable(db[k], 1, 64)) c.fail(`databank.${k}`, "must be 1-64 printable characters");
}

function checkBase(c: Checker, b: unknown, withFile: boolean) {
  if (!isObj(b)) return c.fail("base", "must be an object");
  if (!c.keys(b, withFile ? ["key", "source", "file", "sha256"] : ["key", "source", "sha256"], "base")) return;
  if (!printable(b.key, 1, 79)) c.fail("base.key", "must be 1-79 printable characters");
  if (b.source !== "game" && b.source !== "pack") c.fail("base.source", "must be \"game\" or \"pack\"");
  if (withFile && !printable(b.file, 1, 63)) c.fail("base.file", "must be 1-63 printable characters");
  const sha = b.sha256;
  if (!isObj(sha) || !c.keys(sha, ["xan", "xom", "hmp"], "base.sha256")) return c.fail("base.sha256", "must be an object");
  if (!isHex64(sha.xan) || !isHex64(sha.xom) || (sha.hmp != null && !isHex64(sha.hmp)))
    c.fail("base.sha256", "each hash must be 64 lower-case hex digits");
}

function checkMode(c: Checker, v: unknown, path: string, modes: readonly string[], extra: readonly string[] = []) {
  if (!isObj(v) || !c.keys(v, ["mode", ...extra], path) || !modes.includes(v.mode as string)) c.fail(`${path}.mode`, `must be one of ${modes.join(", ")}`);
}

/** The spawns block (the server's jsonio ParseSpawns): mode, and with mode areas the areas, pattern and opposite pairs. */
function checkSpawns(c: Checker, v: unknown) {
  if (!isObj(v) || !c.keys(v, ["mode", "areas", "pattern", "opposite"], "spawns")) return c.fail("spawns", "must be an object");
  const modes = ["random", "knots", "teams", "areas"];
  if (!modes.includes(v.mode as string)) return c.fail("spawns.mode", `must be one of ${modes.join(", ")}`);
  if (v.mode !== "areas") {
    for (const k of ["areas", "pattern", "opposite"]) if (v[k] !== undefined) c.fail(`spawns.${k}`, "is only for spawns.mode \"areas\"");
    return;
  }
  const L = SPAWN_AREA_LIMITS;
  if (!Array.isArray(v.areas) || v.areas.length < 1 || v.areas.length > L.areas) return c.fail("spawns.areas", `must be an array of 1-${L.areas} areas`);
  const names = new Set<string>(), groups = new Set<string>();
  let knots = 0;
  v.areas.forEach((a: unknown, i: number) => {
    const p = `spawns.areas[${i}]`;
    if (!isObj(a) || !c.keys(a, ["name", "group", "knots"], p)) return c.fail(p, "must be {name, group, knots}");
    if (!printable(a.name, 1, 24)) c.fail(`${p}.name`, "must be 1-24 printable characters");
    else if (names.has(a.name as string)) c.fail(`${p}.name`, `'${a.name}' is used twice`);
    names.add(a.name as string);
    if (typeof a.group !== "string" || !GROUP_RE.test(a.group)) c.fail(`${p}.group`, "must match [a-z][a-z0-9_]{0,15}");
    else groups.add(a.group);
    if (!isInt(a.knots, 1, L.knotsPerArea)) c.fail(`${p}.knots`, `must be an integer in 1..${L.knotsPerArea}`);
    else knots += a.knots as number;
  });
  if (knots > L.knots) c.fail("spawns.areas", `the areas hold ${knots} knots, more than ${L.knots} (WORM0-WORM${L.knots - 1})`);
  if (v.pattern !== undefined) {
    if (!Array.isArray(v.pattern) || v.pattern.length > L.steps) c.fail("spawns.pattern", `must be an array of at most ${L.steps} steps`);
    else v.pattern.forEach((st: unknown, i: number) => {
      const g = typeof st === "string" ? st.replace(/:opposite$/, "") : "";
      if (!GROUP_RE.test(g)) c.fail(`spawns.pattern[${i}]`, "must be \"<group>\" or \"<group>:opposite\"");
      else if (!groups.has(g)) c.fail(`spawns.pattern[${i}]`, `no area is in group '${g}'`);
    });
  }
  if (v.opposite !== undefined) {
    if (!Array.isArray(v.opposite) || v.opposite.length > L.areas) return c.fail("spawns.opposite", `must be an array of at most ${L.areas} pairs`);
    const paired = new Set<number>(), n = v.areas.length;
    v.opposite.forEach((pr: unknown, i: number) => {
      const p = `spawns.opposite[${i}]`;
      if (!Array.isArray(pr) || pr.length !== 2 || !pr.every((x) => isInt(x, 0, n - 1)) || pr[0] === pr[1])
        return c.fail(p, `must be two different area indexes in 0..${n - 1}`);
      if (paired.has(pr[0]) || paired.has(pr[1])) return c.fail(p, "an area is in at most one pair");
      paired.add(pr[0]); paired.add(pr[1]);
    });
  }
}

/** The spawns block's problems ("path: why"), none when the server would take it. */
export function spawnsProblems(v: unknown): string[] {
  const c = new Checker();
  checkSpawns(c, v);
  return c.errors;
}

const OBJ_TYPES = ["crate", "telepad", "trigger", "minefactory"];

function checkObject(c: Checker, o: unknown, p: string) {
  if (!isObj(o) || typeof o.knot !== "string" || !OBJ_TYPES.includes(o.type as string)) return c.fail(p, "knot and type (crate, telepad, trigger, minefactory) are required");
  const int = (v: unknown, lo: number, hi: number, path: string, optional = true) =>
    (optional && v === undefined) || isInt(v, lo, hi) || c.fail(path, `must be an integer ${lo}-${hi}`);
  switch (o.type) {
    case "crate": {
      if (!c.keys(o, ["knot", "type", "crate"], p)) return;
      const cr = o.crate;
      if (!isObj(cr)) return c.fail(`${p}.crate`, "must be an object");
      if (cr.kind === "health") {
        if (!c.keys(cr, ["kind", "amount", "hitpoints", "parachute"], `${p}.crate`)) return;
        int(cr.amount, 1, 500, `${p}.crate.amount`, false);
      } else if (cr.kind === "weapon" || cr.kind === "utility") {
        if (!c.keys(cr, ["kind", "contents", "count", "hitpoints", "parachute"], `${p}.crate`)) return;
        if (!validContentsName(cr.contents)) c.fail(`${p}.crate.contents`, "must be a weapon or utility name");
        int(cr.count, 1, 99, `${p}.crate.count`);
      } else return c.fail(`${p}.crate.kind`, "must be weapon, health or utility");
      int(cr.hitpoints, 1, 1000, `${p}.crate.hitpoints`);
      if (cr.parachute !== undefined && typeof cr.parachute !== "boolean") c.fail(`${p}.crate.parachute`, "must be a boolean");
      break;
    }
    case "telepad":
      if (!c.keys(o, ["knot", "type", "group"], p)) return;
      int(o.group, 1, LIMITS.telepadGroups, `${p}.group`, false);
      break;
    case "trigger": {
      if (!c.keys(o, ["knot", "type", "trigger"], p)) return;
      const t = o.trigger;
      if (!isObj(t) || !c.keys(t, ["index", "radius", "teamCollect", "teamDestroy", "hitpoints", "wormCollect"], `${p}.trigger`)) return c.fail(`${p}.trigger`, "must be an object");
      int(t.index, 0, 255, `${p}.trigger.index`, false);
      if (t.radius !== undefined && (!isNum(t.radius, 1000) || (t.radius as number) < 1)) c.fail(`${p}.trigger.radius`, "must be 1-1000");
      int(t.teamCollect, 0, 8, `${p}.trigger.teamCollect`);
      int(t.teamDestroy, 0, 8, `${p}.trigger.teamDestroy`);
      int(t.hitpoints, 0, 1000, `${p}.trigger.hitpoints`);
      if (t.wormCollect !== undefined && typeof t.wormCollect !== "boolean") c.fail(`${p}.trigger.wormCollect`, "must be a boolean");
      break;
    }
    case "minefactory": {
      if (!c.keys(o, ["knot", "type", "factory"], p) || o.factory === undefined) break;
      const f = o.factory;
      if (!isObj(f) || !c.keys(f, ["activation", "inactiveTurns", "schemeMines", "keepKnot", "launchHeight", "launchRadius", "launchers", "throw"], `${p}.factory`)) return c.fail(`${p}.factory`, "must be an object");
      int(f.activation, 0, 255, `${p}.factory.activation`);
      int(f.inactiveTurns, 0, 255, `${p}.factory.inactiveTurns`);
      if (f.schemeMines !== undefined && typeof f.schemeMines !== "boolean") c.fail(`${p}.factory.schemeMines`, "must be a boolean");
      if (f.keepKnot !== undefined && typeof f.keepKnot !== "boolean") c.fail(`${p}.factory.keepKnot`, "must be a boolean");
      int(f.launchHeight, 1, 255, `${p}.factory.launchHeight`);
      int(f.launchRadius, 0, 255, `${p}.factory.launchRadius`);
      if (f.launchers !== undefined) {
        const ls = f.launchers;
        if (!Array.isArray(ls) || ls.length < 1 || ls.length > 8) c.fail(`${p}.factory.launchers`, "must be 1-8 [x, y, z] points");
        else ls.forEach((pt, i) => {
          if (!Array.isArray(pt) || pt.length !== 3 || !pt.every((v) => Number.isInteger(v) && Math.abs(v as number) <= 100000))
            c.fail(`${p}.factory.launchers[${i}]`, "must be [x, y, z], whole world units within 100000");
        });
      }
      if (f.throw !== undefined) {
        const t = f.throw, tp = `${p}.factory.throw`;
        if (!isObj(t) || !c.keys(t, ["minRange", "maxRange", "apex", "pattern", "avoidWater", "targets", "scatter", "targetShare", "volley", "avoidRadius", "avoid"], tp)) c.fail(tp, "must be an object");
        else {
          int(t.minRange, 0, 500, `${tp}.minRange`);
          if (t.maxRange === undefined) c.fail(`${tp}.maxRange`, "is required");
          else int(t.maxRange, 1, 500, `${tp}.maxRange`);
          if (typeof t.minRange === "number" && typeof t.maxRange === "number" && t.maxRange < t.minRange) c.fail(`${tp}.maxRange`, "must not be under minRange");
          int(t.apex, 1, 255, `${tp}.apex`);
          int(t.scatter, 0, 255, `${tp}.scatter`);
          int(t.targetShare, 0, 100, `${tp}.targetShare`);
          int(t.volley, 0, 10, `${tp}.volley`);
          int(t.avoidRadius, 0, 50, `${tp}.avoidRadius`);
          if (t.avoid !== undefined) {
            if (!Array.isArray(t.avoid) || t.avoid.length > 8) c.fail(`${tp}.avoid`, "must be at most 8 lines");
            else t.avoid.forEach((ln, i) => {
              if (!Array.isArray(ln) || ln.length < 2 || ln.length > 32) c.fail(`${tp}.avoid[${i}]`, "must be 2-32 [x, z] points");
              else ln.forEach((pt, k) => {
                if (!Array.isArray(pt) || pt.length !== 2 || !pt.every((v) => Number.isInteger(v) && Math.abs(v as number) <= 100000))
                  c.fail(`${tp}.avoid[${i}][${k}]`, "must be [x, z], whole world units within 100000");
              });
            });
            if (Array.isArray(t.avoid) && t.avoid.length && !t.avoidRadius) c.fail(`${tp}.avoid`, "needs avoidRadius");
          }
          if (t.pattern !== undefined && !["random", "ring", "targets"].includes(t.pattern as string)) c.fail(`${tp}.pattern`, "must be random, ring or targets");
          if (t.avoidWater !== undefined && typeof t.avoidWater !== "boolean") c.fail(`${tp}.avoidWater`, "must be a boolean");
          if (t.targets !== undefined) {
            if (!Array.isArray(t.targets) || t.targets.length > 16) c.fail(`${tp}.targets`, "must be at most 16 [x, z] points");
            else t.targets.forEach((pt, i) => {
              if (!Array.isArray(pt) || pt.length !== 2 || !pt.every((v) => Number.isInteger(v) && Math.abs(v as number) <= 100000))
                c.fail(`${tp}.targets[${i}]`, "must be [x, z], whole world units within 100000");
            });
          }
          if (t.pattern === "targets" && !(Array.isArray(t.targets) && t.targets.length)) c.fail(tp, "pattern targets needs targets");
        }
      }
      break;
    }
  }
  if (!validKnot(o.knot as string, o.type as ObjectType, o.type === "telepad" ? (o.group as number) : 0))
    c.fail(`${p}.knot`, `'${String(o.knot)}' is not a ${String(o.type)} knot name`);
}

/** Knots against the details (after the ops): each object needs exactly one added detail of its name. */
function checkObjects(c: Checker, objects: unknown, details: { src: number | null; name: string }[]) {
  if (!Array.isArray(objects) || objects.length > LIMITS.objects) return c.fail("objects", "must be an array of at most 256 objects");
  const added = new Map<string, number>(), based = new Set<string>();
  for (const d of details) {
    if (d.src === null) added.set(d.name, (added.get(d.name) ?? 0) + 1);
    else based.add(d.name);
  }
  const knots = new Set<string>(), groups = new Set<number>();
  let factories = 0;
  objects.forEach((o, i) => {
    const p = `objects[${i}]`;
    checkObject(c, o, p);
    if (!isObj(o) || typeof o.knot !== "string") return;
    if (knots.has(o.knot)) c.fail(`${p}.knot`, `'${o.knot}' is used by another object`);
    knots.add(o.knot);
    if (based.has(o.knot)) c.fail(`${p}.knot`, `the base level already has a detail named '${o.knot}'`);
    else if (added.get(o.knot) !== 1) c.fail(`${p}.knot`, `needs exactly one added detail named '${o.knot}'`);
    if (o.type === "telepad") groups.add(o.group as number);
    if (o.type === "minefactory" && ++factories > 1) c.fail(p, "at most one mine factory");
  });
  if (groups.size > LIMITS.telepadGroups) c.fail("objects", "at most 8 telepad groups");
}

function checkScript(c: Checker, v: unknown) {
  if (!isObj(v) || !c.keys(v, ["present", "sha256"], "script") || typeof v.present !== "boolean") return c.fail("script", "present is required");
  if (v.sha256 !== null && v.sha256 !== undefined && !isHex64(v.sha256)) c.fail("script.sha256", "must be 64 lower-case hex digits");
  if (v.present !== (typeof v.sha256 === "string")) c.fail("script", "sha256 is set exactly when present is true");
}

function checkPreviews(c: Checker, v: unknown) {
  if (!isObj(v)) return c.fail("previews", "must be an object");
  for (const [k, val] of Object.entries(v)) if (typeof val !== "string") c.fail(`previews.${k}`, "must be a string");
}

function checkKind(c: Checker, v: unknown) {
  if (!isObj(v) || !c.keys(v, ["survivor"], "kind") || (v.survivor !== undefined && typeof v.survivor !== "boolean")) c.fail("kind", "survivor must be a boolean");
}

const underScene = (frames: Map<number, Obj>, id: number) => {
  let cur: unknown = id;
  for (let hops = 0; typeof cur === "number" && hops <= frames.size; hops++) {
    const f = frames.get(cur);
    if (!f) return false;
    if (f.name === "Scene") return true;
    cur = f.parent;
  }
  return false;
};

function checkWater(c: Checker, v: unknown) {
  if (!isObj(v) || !c.keys(v, ["level"], "water")) return c.fail("water", "must be an object");
  if (v.level !== null && v.level !== undefined && !isNum(v.level, 1000)) c.fail("water.level", "must be -1000..1000 world units");
}

export function validateScene(s: unknown): Validation {
  const c = new Checker();
  if (!isObj(s)) return { ok: false, errors: ["scene: must be an object"] };
  const v2 = s.format === SCENE_FORMAT_2;
  c.keys(s, v2 ? ["format", "stem", "title", "base", "registry", "kind", "databank", "water", "spawns", "hmp", "units", "frames", "details", "blobs", "objects", "script", "trims", "previews"]
    : ["format", "stem", "title", "base", "registry", "databank", "water", "spawns", "hmp", "units", "frames", "details", "blobs", "previews"], "scene");
  if (s.format !== SCENE_FORMAT && !v2) c.fail("scene.format", `must be "${SCENE_FORMAT}" or "${SCENE_FORMAT_2}" (a newer format needs a newer Melange)`);
  if (!printable(s.stem, 1, 48) || (s.stem as string).includes(".")) c.fail("scene.stem", "must be 1-48 printable characters without '.'");
  if (!printable(s.title, 1, 40)) c.fail("scene.title", "must be 1-40 printable ASCII characters");
  checkBase(c, s.base, true);
  const reg = s.registry;
  if (!isObj(reg) || !c.keys(reg, ["levelType", "themeType", "scripts", "previewType"], "registry") || !isInt(reg.levelType, 0, 16) ||
      !isInt(reg.themeType, 0, 11) || (reg.previewType !== undefined && !isInt(reg.previewType, 0, 16)) || !Array.isArray(reg.scripts) ||
      reg.scripts.length < 1 || reg.scripts.length > 8 || !reg.scripts.every((n) => printable(n, 1, 63) && !n.includes(",")))
    c.fail("registry", "levelType, themeType, previewType and 1-8 script names are required");
  if (isObj(s.databank)) checkDatabank(c, s.databank, true);
  else c.fail("databank", "must be an object");
  checkWater(c, s.water);
  if (s.previews !== undefined) checkPreviews(c, s.previews);
  checkSpawns(c, s.spawns);
  checkMode(c, s.hmp, "hmp", v2 ? ["copy", "none", "flat", "paint"] : ["copy", "none", "flat"], v2 ? ["ref"] : []);
  if (v2) {
    if (s.kind !== undefined) checkKind(c, s.kind);
    if (s.script !== undefined) checkScript(c, s.script);
  }
  if (!isObj(s.units) || s.units.worldPerXan !== WORLD_PER_XAN) c.fail("units.worldPerXan", "must be 20");
  const frames = s.frames, details = s.details, blobs = s.blobs;
  if (!Array.isArray(frames) || frames.length > LIMITS.frames) return { ok: false, errors: [...c.errors, "frames: must be an array of at most 4096 frames"] };
  if (!Array.isArray(details) || details.length > LIMITS.details) return { ok: false, errors: [...c.errors, "details: must be an array of at most 65536 details"] };
  if (!Array.isArray(blobs) || blobs.length > 2 * LIMITS.frames) return { ok: false, errors: [...c.errors, "blobs: must be an array"] };

  const blobByRef = new Map<number, Obj>();
  blobs.forEach((b, i) => {
    const p = `blobs[${i}]`;
    if (!isObj(b) || !c.keys(b, ["ref", "kind", "frame", "bytes"], p)) return c.fail(p, "must be an object");
    if (v2 && b.kind === "hmp") {
      if (!isInt(b.ref, 0, 1 << 24) || b.frame !== 0 || b.bytes !== LIMITS.hmpBytes || (s.hmp as Obj | undefined)?.ref !== b.ref)
        return c.fail(p, "the hmp blob must be the surround (frame 0, 50000 bytes, hmp.ref)");
    } else if (!isInt(b.ref, 0, 1 << 24) || (b.kind !== "voxels" && b.kind !== "heightMap") || !isInt(b.frame, v2 ? -LIMITS.newFrames : 1, 1 << 24) ||
        b.frame === 0 || !isInt(b.bytes, 0, 4 * LIMITS.frameVoxels))
      return c.fail(p, "ref, kind (voxels or heightMap), frame and bytes are required");
    if (blobByRef.has(b.ref as number)) return c.fail(p, `duplicate ref ${b.ref}`);
    blobByRef.set(b.ref as number, b);
  });
  const frameById = new Map<number, Obj>();
  let roots = 0;
  frames.forEach((f, i) => {
    const p = `frames[${i}]`;
    if (!isObj(f) || !c.keys(f, v2 ? ["id", "new", "parent", "name", "pos", "rot", "scale", "size", "voxels", "heightMap", "folder", "corners"]
      : ["id", "parent", "name", "pos", "rot", "scale", "size", "voxels", "heightMap", "folder"], p)) return c.fail(p, "must be an object");
    if (f.new !== undefined && typeof f.new !== "boolean") c.fail(`${p}.new`, "must be a boolean");
    if (f.new ? !isInt(f.id, -LIMITS.newFrames, -1) : !isInt(f.id, 1, 1 << 24)) return c.fail(`${p}.id`, f.new ? "a new frame's id is -1..-64" : "must be a positive integer");
    if (frameById.has(f.id as number)) return c.fail(p, `duplicate id ${f.id}`);
    frameById.set(f.id as number, f);
    if (f.parent === null) roots++;
    else if (!isInt(f.parent, 1, 1 << 24)) c.fail(`${p}.parent`, "must be a frame id or null");
    if (typeof f.name !== "string" || f.name.length > 127) c.fail(`${p}.name`, "must be a string of at most 127 characters");
    if (!isVec(f.pos) || !isVec(f.rot, 1e3) || !isVec(f.scale)) c.fail(p, "pos, rot and scale must be 3 finite numbers");
    const size = f.size;
    if (!Array.isArray(size) || size.length !== 3 || !size.every((v) => isInt(v, 0, 255)) || size[0] * size[1] * size[2] > LIMITS.frameVoxels)
      return c.fail(`${p}.size`, "must be 3 integers 0..255, at most 262144 voxels");
    const cells = size[0] * size[1] * size[2];
    if (f.voxels !== null) {
      const b = blobByRef.get(f.voxels as number);
      if (!b || b.kind !== "voxels" || b.frame !== f.id || b.bytes !== cells * 4) c.fail(p, "the voxels blob does not match the frame size");
    }
    if (f.heightMap !== null) {
      const b = blobByRef.get(f.heightMap as number);
      const corners = cells ? (size[0] + 1) * (size[2] + 1) : 0;
      if (!b || b.kind !== "heightMap" || b.frame !== f.id || b.bytes !== corners * 4) c.fail(p, "the heightMap blob does not match the frame size");
    }
    if (typeof f.folder !== "boolean") c.fail(`${p}.folder`, "must be a boolean");
    if (f.corners !== undefined && (!f.new || !validCorners(f.corners, size))) c.fail(`${p}.corners`, "only a new frame has corners: (X+1)*(Z+1) numbers within ±64");
  });
  if (frames.length && roots !== 1) c.fail("frames", "exactly one root frame (parent null) is required");
  let newFrames = 0;
  for (const f of frameById.values()) {
    if (!f.new) continue;
    const p = `frame ${f.id}`;
    if (++newFrames > LIMITS.newFrames) c.fail("frames", "at most 64 new frames");
    const par = frameById.get(f.parent as number);
    if (!par || par.new || !underScene(frameById, f.parent as number)) c.fail(p, "a new frame's parent must be the Scene frame or under it");
    const size = f.size as number[];
    const sc = f.scale as number[];
    if (!isVec(f.rot) || !(f.rot as number[]).every((v) => v === 0) || !isVec(f.scale) || !validNewFrameScale(sc[0]) || sc[1] !== sc[0] || sc[2] !== sc[0] ||
      f.folder || f.heightMap !== null)
      c.fail(p, "a new frame has no rotation, one scale 0.5..4 on every axis, no heightMap, and is not a folder");
    if (!size.every((v) => v >= 1 && v <= LIMITS.legacyNewFrameSide)) c.fail(`${p}.size`, "each size must be 1..32");
  }
  if (v2) {
    const hmp = s.hmp as Obj | undefined;
    if (hmp?.mode === "paint" && !blobs.some((b) => isObj(b) && b.kind === "hmp")) c.fail("hmp.ref", "hmp.mode paint needs the painted surround's blob");
    if (hmp?.ref !== undefined && hmp.mode !== "paint" && hmp.mode !== "copy") c.fail("hmp.ref", "needs hmp.mode paint or copy");
    if (s.trims !== undefined) {
      if (!Array.isArray(s.trims) || s.trims.length > LIMITS.frames) c.fail("trims", "must be an array of at most 4096 trims");
      else {
        const seen = new Set<unknown>();
        s.trims.forEach((t, i) => {
          const p = `trims[${i}]`;
          if (!isObj(t) || !c.keys(t, ["frame", "min", "size"], p)) return c.fail(p, "must be an object");
          const before = c.errors.length;
          checkTrimShape(c, t, p);
          if (c.errors.length === before) {
            const why = trimProblem({ frames: frames.filter(isObj) as unknown as Frame[] }, t as unknown as FrameTrim);
            if (why) c.fail(p, why);
          }
          if (seen.has(t.frame)) c.fail(p, `frame ${String(t.frame)} is trimmed twice`);
          seen.add(t.frame);
        });
      }
    }
  }
  for (const f of frameById.values()) {
    let cur: unknown = f.id;
    for (let hops = 0; cur !== null && cur !== undefined; hops++) {
      const fr = frameById.get(cur as number);
      if (!fr) { c.fail(`frame ${f.id}`, "parent is not a frame"); break; }
      if (hops > frames.length) { c.fail(`frame ${f.id}`, "the parent chain has a cycle"); break; }
      cur = fr.parent;
    }
  }
  for (const b of blobByRef.values()) if (b.kind !== "hmp" && !frameById.has(b.frame as number)) c.fail(`blob ${b.ref}`, "names a missing frame");
  const ids = new Set<number>(), srcs = new Set<number>();
  details.forEach((d, i) => {
    const p = `details[${i}]`;
    if (!isObj(d) || !c.keys(d, ["id", "src", "frame", "name", "resource", "pos", "rot", "scale", "voxelPos", "role"], p)) return c.fail(p, "must be an object");
    if (!isInt(d.id, 1, 1 << 24) || ids.has(d.id as number)) c.fail(`${p}.id`, "must be a unique positive integer");
    ids.add(d.id as number);
    if (d.src !== null) {
      if (!isInt(d.src, 1, 1 << 24) || srcs.has(d.src as number)) c.fail(`${p}.src`, "must be a unique object index or null");
      srcs.add(d.src as number);
    }
    if (!frameById.has(d.frame as number)) c.fail(`${p}.frame`, `frame ${String(d.frame)} is not in the scene`);
    if (typeof d.name !== "string" || typeof d.resource !== "string" || d.name.length > 127 || d.resource.length > 127)
      c.fail(p, "name and resource must be strings of at most 127 characters");
    if (!isVec(d.pos) || !isVec(d.rot, 1e3) || !isVec(d.scale) || !isVec(d.voxelPos)) c.fail(p, "pos, rot, scale and voxelPos must be 3 finite numbers");
    if (!ROLES.includes(d.role as Role)) c.fail(`${p}.role`, `unknown role '${String(d.role)}'`);
    if (d.src === null && d.name === "telepad") c.fail(p, "an added detail may not be named 'telepad' (place a telepad pair)");
  });
  if (v2 && s.objects !== undefined) checkObjects(c, s.objects, details.filter(isObj) as unknown as Detail[]);
  return { ok: c.errors.length === 0, errors: c.errors };
}

function checkFields(c: Checker, o: Obj, p: string, add: boolean) {
  if (!c.keys(o, ["name", "resource", "pos", "rot", "scale", "voxelPos"], p)) return;
  for (const k of ["name", "resource"]) {
    if (o[k] === undefined) { if (add) c.fail(`${p}.${k}`, "is required"); continue; }
    if (!printable(o[k], 1, 63)) c.fail(`${p}.${k}`, "must be 1-63 printable ASCII characters");
  }
  if (add && o.pos === undefined) c.fail(`${p}.pos`, "is required");
  for (const k of ["pos", "rot", "scale", "voxelPos"])
    if (o[k] !== undefined && !isVec(o[k], k === "rot" ? 1e3 : 1e6)) c.fail(`${p}.${k}`, "must be 3 finite numbers");
}

export function validatePatch(p: unknown, sizeBytes?: number): Validation {
  const c = new Checker();
  if (!isObj(p)) return { ok: false, errors: ["patch: must be an object"] };
  if (sizeBytes !== undefined && sizeBytes > LIMITS.patchBytes) c.fail("patch", "larger than 4 MB");
  const v2 = p.format === PATCH_FORMAT_2;
  c.keys(p, v2 ? ["format", "stem", "title", "base", "kind", "databank", "water", "spawns", "hmp", "ops", "objects", "script"]
    : ["format", "stem", "title", "base", "databank", "water", "spawns", "hmp", "ops"], "patch");
  if (p.format !== PATCH_FORMAT && !v2) c.fail("patch.format", `must be "${PATCH_FORMAT}" or "${PATCH_FORMAT_2}" (a newer format needs a newer Melange)`);
  if (v2) {
    if (p.kind !== undefined) checkKind(c, p.kind);
    if (p.script !== undefined) checkScript(c, p.script);
    if (p.objects !== undefined) {
      if (!Array.isArray(p.objects) || p.objects.length > LIMITS.objects) c.fail("objects", "must be an array of at most 256 objects");
      else p.objects.forEach((o, i) => checkObject(c, o, `objects[${i}]`));
    }
  }
  const tmps = new Set<number>();
  if (typeof p.stem !== "string" || !/^[a-z0-9_]{1,48}$/.test(p.stem) || !p.stem.includes("_"))
    c.fail("patch.stem", "must be <prefix>_<slug> (a-z, 0-9, '_', at most 48)");
  if (!printable(p.title, 1, 40)) c.fail("patch.title", "must be 1-40 printable ASCII characters");
  checkBase(c, p.base, false);
  if (p.databank !== undefined) {
    if (!isObj(p.databank)) c.fail("databank", "must be an object");
    else {
      for (const [k, v] of Object.entries(p.databank)) if (typeof v !== "string" || !v) c.fail(`databank.${k}`, "must be a non-empty string");
      checkDatabank(c, p.databank, true);
    }
  }
  if (p.water !== undefined) checkWater(c, p.water);
  if (p.spawns !== undefined) checkSpawns(c, p.spawns);
  if (p.hmp !== undefined) checkMode(c, p.hmp, "hmp", v2 ? ["copy", "none", "flat", "paint"] : ["copy", "none", "flat"]);
  if (!Array.isArray(p.ops)) return { ok: false, errors: [...c.errors, "ops: must be an array"] };
  if (p.ops.length > LIMITS.ops) c.fail("ops", "at most 20000 ops");
  const runsPerFrame = new Map<number, number>();
  const trimmed = new Set<unknown>();
  let covered = 0;
  p.ops.forEach((o, i) => {
    const path = `ops[${i}]`;
    if (!isObj(o)) return c.fail(path, "must be an object");
    switch (o.op) {
      case "set": {
        if (!isInt(o.src, 1, 1 << 24)) c.fail(`${path}.src`, "must be an object index");
        const { op: _op, src: _src, ...fields } = o;
        checkFields(c, fields, path, false);
        if (!Object.keys(fields).length) c.fail(path, "a set changes at least one field");
        break;
      }
      case "add":
        if (!c.keys(o, ["op", "frame", "detail"], path)) break;
        if (!isInt(o.frame, 1, 1 << 24)) c.fail(`${path}.frame`, "must be a frame id");
        if (!isObj(o.detail)) c.fail(`${path}.detail`, "must be an object");
        else {
          checkFields(c, o.detail, `${path}.detail`, true);
          if (o.detail.name === "telepad") c.fail(`${path}.detail.name`, "a detail may not be named 'telepad' (place a telepad pair)");
        }
        break;
      case "remove":
        if (c.keys(o, ["op", "src"], path) && !isInt(o.src, 1, 1 << 24)) c.fail(`${path}.src`, "must be an object index");
        break;
      case "voxels": {
        if (!c.keys(o, ["op", "frame", "runs"], path)) break;
        if (!isInt(o.frame, v2 ? -LIMITS.newFrames : 1, 1 << 24) || o.frame === 0 || ((o.frame as number) < 0 && !tmps.has(o.frame as number))) {
          c.fail(`${path}.frame`, "must be a frame id or a frame added by an earlier op");
          break;
        }
        if (!Array.isArray(o.runs) || !o.runs.length) { c.fail(`${path}.runs`, "must be a non-empty array"); break; }
        const total = (runsPerFrame.get(o.frame as number) ?? 0) + o.runs.length;
        runsPerFrame.set(o.frame as number, total);
        if (total > LIMITS.runsPerFrame) c.fail(`${path}.runs`, `more than 2000 runs for frame ${o.frame}`);
        o.runs.forEach((r: unknown, j: number) => {
          const rp = `${path}.runs[${j}]`;
          if (!Array.isArray(r) || r.length !== 3 || !r.every((v) => isInt(v, 0, 0xffffffff))) return c.fail(rp, "must be [start, count, value]");
          if (r[1] === 0 || r[0] + r[1] > LIMITS.frameVoxels) return c.fail(rp, "the run is empty or past 262144 voxels");
          covered += r[1];
          if (covered > LIMITS.runVoxels) return c.fail(rp, `the runs of a patch cover more than ${LIMITS.runVoxels} voxels`);
          if (!validRunValue(r[2])) c.fail(rp, "the value must keep bits 24-31 at 0 and the solid bits at 0 or 3");
        });
        break;
      }
      case "addFrame":
        if (!v2) { c.fail(`${path}.op`, "unknown op 'addFrame'"); break; }
        if (!c.keys(o, ["op", "tmp", "parent", "name", "pos", "size", "scale", "corners"], path)) break;
        if (!isInt(o.tmp, -LIMITS.newFrames, -1) || tmps.has(o.tmp as number)) c.fail(`${path}.tmp`, "must be an unused id -1..-64");
        else tmps.add(o.tmp as number);
        if (!isInt(o.parent, 1, 1 << 24)) c.fail(`${path}.parent`, "must be a frame of the base");
        if (typeof o.name !== "string" || !/^[A-Za-z0-9_]{1,31}$/.test(o.name)) c.fail(`${path}.name`, "must be 1-31 letters, digits or '_'");
        else if (/SLIPPY|PERM|TEAMBASE/i.test(o.name)) c.fail(`${path}.name`, "may not hold SLIPPY, PERM or TEAMBASE (the engine reads them as tags)");
        if (!isVec(o.pos)) c.fail(`${path}.pos`, "must be 3 finite numbers");
        if (!Array.isArray(o.size) || o.size.length !== 3 || !o.size.every((v) => isInt(v, 1, LIMITS.legacyNewFrameSide))) c.fail(`${path}.size`, "each size must be 1..32");
        if (o.scale !== undefined && !validNewFrameScale(o.scale)) c.fail(`${path}.scale`, "must be a number 0.5..4 (map units per voxel)");
        if (o.corners !== undefined && (!Array.isArray(o.size) || !validCorners(o.corners, o.size as number[]))) c.fail(`${path}.corners`, "must be (X+1)*(Z+1) numbers within ±64");
        break;
      case "hmp": {
        if (!v2) { c.fail(`${path}.op`, "unknown op 'hmp'"); break; }
        if (!c.keys(o, ["op", "heights", "blend"], path)) break;
        if ((p.hmp as Obj | undefined)?.mode !== "paint") c.fail(path, "hmp ops need hmp.mode paint");
        let cells = 0;
        for (const [k, blend] of [["heights", false], ["blend", true]] as const) {
          const runs = o[k];
          if (runs === undefined) continue;
          if (!Array.isArray(runs)) { c.fail(`${path}.${k}`, "must be an array of runs"); continue; }
          runs.forEach((r: unknown, j: number) => {
            const rp = `${path}.${k}[${j}]`;
            if (!Array.isArray(r) || r.length !== 3 || !isInt(r[0], 0, LIMITS.hmpCells) || !isInt(r[1], 1, LIMITS.hmpCells) || r[0] + r[1] > LIMITS.hmpCells)
              return c.fail(rp, "must be [start, count, value] within the 10000 cells");
            if (blend ? !isInt(r[2], 0, 255) : !(isNum(r[2], 1) && r[2] >= 0)) c.fail(rp, blend ? "a blend value is an integer 0..255" : "a height is 0..1");
            cells++;
          });
        }
        if (!cells) c.fail(path, "an hmp op changes at least one cell");
        break;
      }
      case "trimFrame":
        if (!v2) { c.fail(`${path}.op`, "unknown op 'trimFrame'"); break; }
        if (c.keys(o, ["op", "frame", "min", "size"], path)) checkTrimShape(c, o, path);
        if (trimmed.has(o.frame)) c.fail(`${path}.frame`, `${String(o.frame)} is trimmed by an earlier op`);
        trimmed.add(o.frame);
        break;
      default:
        c.fail(`${path}.op`, `unknown op '${String(o.op)}'`);
    }
  });
  return { ok: c.errors.length === 0, errors: c.errors };
}

function checkTrimShape(c: Checker, o: Obj, path: string) {
  if (!isInt(o.frame, 1, 1 << 24)) c.fail(`${path}.frame`, "must be a frame of the base");
  for (const [k, lo] of [["min", 0], ["size", 1]] as const)
    if (!Array.isArray(o[k]) || (o[k] as unknown[]).length !== 3 || !(o[k] as unknown[]).every((v) => isInt(v, lo, 255)))
      c.fail(`${path}.${k}`, `must be 3 integers ${lo}..255`);
}

/** The patch's objects against the details the patch leaves on its base (knots, limits, one added detail per knot). */
export function validatePatchObjects(p: Patch, base: Scene): Validation {
  const c = new Checker();
  const names = base.details.filter((d) => d.src !== null).map((d) => ({ src: d.src, name: d.name }));
  for (const op of p.ops) {
    if (op.op === "remove") {
      const at = names.findIndex((n) => n.src === op.src);
      if (at >= 0) names.splice(at, 1);
    }
    else if (op.op === "set" && op.name !== undefined) { const n = names.find((x) => x.src === op.src); if (n) n.name = op.name; }
    else if (op.op === "add") names.push({ src: null, name: op.detail.name });
  }
  checkObjects(c, p.objects ?? [], names);
  return { ok: c.errors.length === 0, errors: c.errors };
}

export function validate(doc: unknown): Validation {
  if (isObj(doc) && (doc.format === PATCH_FORMAT || doc.format === PATCH_FORMAT_2)) return validatePatch(doc);
  return validateScene(doc);
}

/** Row-major 3x4 affine matrix (.xan units). */
export type Mat3x4 = [number, number, number, number, number, number, number, number, number, number, number, number];

/** T(pos) * Rz(rot.z) * Ry(rot.y) * Rx(rot.x) * S(scale): the composition the engine's detail placement matches. */
export function frameLocal(f: Pick<Frame, "pos" | "rot" | "scale">): Mat3x4 {
  const [cx, sx, cy, sy, cz, sz] = [Math.cos(f.rot[0]), Math.sin(f.rot[0]), Math.cos(f.rot[1]), Math.sin(f.rot[1]), Math.cos(f.rot[2]), Math.sin(f.rot[2])];
  const r = [
    [cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx],
    [sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx],
    [-sy, cy * sx, cy * cx],
  ];
  const m = new Array(12).fill(0) as Mat3x4;
  for (let j = 0; j < 3; j++) {
    for (let k = 0; k < 3; k++) m[j * 4 + k] = r[j][k] * f.scale[k];
    m[j * 4 + 3] = f.pos[j];
  }
  return m;
}

export function multiply(a: Mat3x4, b: Mat3x4): Mat3x4 {
  const m = new Array(12).fill(0) as Mat3x4;
  for (let i = 0; i < 3; i++)
    for (let j = 0; j < 4; j++) {
      let v = j === 3 ? a[i * 4 + 3] : 0;
      for (let k = 0; k < 3; k++) v += a[i * 4 + k] * b[k * 4 + j];
      m[i * 4 + j] = v;
    }
  return m;
}

export function apply(m: Mat3x4, p: Vec3): Vec3 {
  return [0, 1, 2].map((i) => m[i * 4] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2] + m[i * 4 + 3]) as Vec3;
}

/** The frame's world matrix, composed up to the root (whose own transform is ignored); null for a missing frame. */
export function frameWorld(frames: Map<number, Frame>, id: number): Mat3x4 | null {
  let acc: Mat3x4 = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0];
  let cur: number | null = id;
  for (let hops = 0; cur !== null; hops++) {
    const f = frames.get(cur);
    if (!f || hops > frames.size) return null;
    if (f.parent === null) break;
    acc = multiply(frameLocal(f), acc);
    cur = f.parent;
  }
  return acc;
}

/** Where a frame's voxels sit: the engine centres the grid on the frame's position, so voxel (x, y, z) fills
 * [x, x+1] x [y, y+1] x [z, z+1] under frameWorld * T(-size/2). Details use frameWorld alone. */
export function voxelWorld(frames: Map<number, Frame>, id: number): Mat3x4 | null {
  const w = frameWorld(frames, id), f = frames.get(id);
  if (!w || !f) return null;
  return multiply(w, [1, 0, 0, -f.size[0] / 2, 0, 1, 0, -f.size[1] / 2, 0, 0, 1, -f.size[2] / 2]);
}
