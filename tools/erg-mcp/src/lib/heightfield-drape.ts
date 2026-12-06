// A draped heightfield: the field's surface as a skin of blocks `thickness` voxels thick whose corner offsets (the
// .xan's per-frame HeightMap, Frame.corners) carry the true height, so slopes are smooth instead of voxel terraces.
//
// What the game does with the offsets (seen in the game, 2026-11-07): each column's vertices, bottom and top, move up
// by the bilinear offset of the column's corners, for drawing and for collision; offsets of 20 voxels on a 4-high block
// drew and collided as a 40-degree slab. Neighbouring columns share a corner, so a column of a block can only follow the
// surface when every column of the block is the same height: each skin block is a slab of whole columns, sheared.
//
// Under the skin the core (optional, default on) is the usual stepped field cut down to floor(lowest corner - 0.25), so
// its steps stay inside the skin; it is planned and packed by heightfield-plan (its cells, blocks and frames as there).
// The skin's corner heights are the mean of the field's heights of the columns round each corner.
import { AddFrame, CORNER_BIT, Group, LIMITS, blockFrames, cellBudget, filled, material, secondOf, validNewFrameScale, withSecond, type Command, type EditorStore, type Frame, type Vec3 } from "../core";
import { ToolError } from "../registry";
import { floorReport, plan, planCommands, sampleField, SIDE, type Area, type Field, type FieldArgs, type Plan } from "./heightfield-plan";
import { WORLD_PER_MAP, tidy } from "./voxel";

export interface DrapeArgs extends FieldArgs {
  thickness?: number;          // skin voxels, 1-8 (default 2)
  core?: boolean;              // fill under the skin with stepped blocks (default true)
  skirtTo?: number;            // level y (units): the core reaches down to here instead of the floor (a hollow skin gets one)
  skirtTop?: number;           // level y (units): only columns whose skin's lowest corner is at or under it get the core
  steepMaterial?: SteepMaterial;   // cliffs: a skin column this steep takes this material, whatever the rules say
  crestMaterial?: CurveMaterial;   // dune crests: a skin column curving up (a ridge) this much takes this material
  troughMaterial?: CurveMaterial;  // the hollows between: a column curving down this much takes this one
  coast?: CoastMaterial;           // the shore: a skin column that dips to the sea takes the rim's material, before the others
  tileOrigin?: [number, number];   // x, z (units): a corner of the skin's 31 x 31 tiling falls here (snapped to the lattice)
  cornersOff?: CornersOff;         // the tiling shifted so the corners where four skin blocks meet keep off these paths
  refine?: Refine;                 // a finer skin along the trails (or in areas), the coarse one cut out there
}

/** Fine voxels where they matter on a skin (Caldera v2 round 4): with one voxelSize for the whole skin, a 2.5-unit
 * column cannot hold a trail bed 5 wide and its banks, so the banks lean into the bed and narrow ridges form on the
 * steep upper cone. `refine` drapes the same field again at `voxelSize` (finer than the skin's) over the zone within
 * `distance` (default 4 map units) of `paths` (polylines of [x, z] or [x, y, z] in units) and/or inside `clip` areas,
 * and cuts the coarse skin's columns lying wholly inside the zone out, so the two overlap by the coarse columns the
 * zone only partly covers (as the heightfield tools' clip and exclude recipe) and no gap opens. The fine field counts
 * its heights from the coarse skin's lattice floor (keepFloor), its relax passes are scaled by the ratio of the voxel
 * sizes squared so both smooth over the same distance, and its tiling is shifted off the paths (cornersOff) unless
 * tileOrigin says otherwise. One undo step with the coarse skin. */
export interface Refine { voxelSize: number; paths?: number[][][]; distance?: number; clip?: Area[]; }

/** Where four skin blocks meet, the game lets mines and worms through the skin (within about 0.4 map units of the
 * corner, Caldera v2 rounds 1 and 2), which the builders plugged by hand under each corner near a trail. `paths`
 * (polylines of [x, z] or [x, y, z] in units: the trails): the tiling is shifted (0-30 columns along x and z) so every
 * such corner is at least `distance` (default 4 map units) from them where a shift does that, else as far as one can,
 * the fewest skin blocks first. */
export interface CornersOff { paths: number[][][]; distance?: number; }

/** The skin's cliffs. A sheared skin voxel is drawn with its material's texture stretched up the face, so a top
 * material (grass, ash) on a 60-degree face shows as vertical streaks: a column whose skin slope (from its four corners)
 * is at least minSlope (default 50 degrees) takes `material` in every skin voxel instead, and with feather (degrees)
 * the edge is a 4 x 4 ordered dither over minSlope +- feather / 2, not a line. */
export interface SteepMaterial { material: number; minSlope?: number; feather?: number; }

/** Materials by local curvature (heights from the skin's corners): a column's centre height against the mean of its
 * four neighbours `radius` map units away (default one voxel) gives the Laplacian, 4 * (mean - centre) * s / (n * s)^2 per
 * map unit for n columns. A crest (the surface bulging up: Laplacian under -minCurvature) takes crestMaterial, a trough
 * (over +minCurvature) troughMaterial, in every skin voxel; steepMaterial wins over both and a crest over a trough.
 * minCurvature is per map unit (default 0.01: a dune of 6 map units over a 40-unit wavelength reads about 0.07 at its
 * crest). feather (same unit) dithers the edge over minCurvature +- feather / 2 as steepMaterial's does. */
export interface CurveMaterial { material: number; minCurvature?: number; radius?: number; feather?: number;
  /** Soften the rule's edge: a column beside the rule's columns takes the material as its SECOND material on the corners
   * it shares with them (the game's per-corner blend), so the edge is a gradient along the crest line instead of a
   * saw-tooth of whole columns. Default off. */
  blend?: boolean; }

/** The island's rim against a recoloured sea (Dustcrown: an ochre cliff ring round the island in a sand-coloured sea).
 * A skin column whose lowest corner is at or under seaLevel + band (level y, units; band default one voxel) takes
 * rimMaterial in every skin voxel, before steepMaterial and the crest and trough rules: the shore is the sea's colour
 * whatever the slope there. blendToSea: the columns beside the rim, inland, take rimMaterial as their second material on
 * the corners they share with it (the game's per-corner blend), so the rim fades into the land instead of ending on a
 * line of whole columns. */
export interface CoastMaterial { seaLevel: number; rimMaterial: number; band?: number; blendToSea?: boolean; }

/** The coast rule over the corner lattice: `top` is seaLevel + band in voxels above the floor. */
interface Coast { H: ArrayLike<number>; W: number; top: number; m: CoastMaterial; }

const isRim = (c: Coast, i: number, k: number) =>
  Math.min(c.H[k * c.W + i], c.H[k * c.W + i + 1], c.H[(k + 1) * c.W + i], c.H[(k + 1) * c.W + i + 1]) <= c.top;

/** coast.blendToSea: the corner bits (top and bottom) an inland column shares with a rim column, or 0. */
function rimEdge(f: Field, c: Coast, i: number, k: number): number {
  let bits = 0;
  for (let cz = 0; cz < 2; cz++)
    for (let cx = 0; cx < 2; cx++) {
      let touch = false;
      for (let dz = cz - 1; dz <= cz && !touch; dz++)
        for (let dx = cx - 1; dx <= cx && !touch; dx++) {
          const a = i + dx, b = k + dz;
          if ((!dx && !dz) || a < 0 || b < 0 || a >= f.nx || b >= f.nz || !live(f, b * f.nx + a)) continue;
          if (isRim(c, a, b)) touch = true;
        }
      if (touch) bits |= (1 << CORNER_BIT[1][cz][cx]) | (1 << CORNER_BIT[0][cz][cx]);
    }
  return bits;
}

interface Curve { H: ArrayLike<number>; W: number; nx: number; nz: number; s: number; crest?: CurveMaterial; trough?: CurveMaterial; }

/** The column's Laplacian (1 / map unit) at a ring of n columns, heights from the corner lattice. */
export function columnCurvature(c: { H: ArrayLike<number>; W: number; nx: number; nz: number; s: number }, i: number, k: number, radius?: number): number {
  const n = Math.max(1, Math.round((radius ?? c.s) / c.s));
  const at = (a: number, b: number) => {
    a = Math.min(Math.max(a, 0), c.nx - 1); b = Math.min(Math.max(b, 0), c.nz - 1);
    return (c.H[b * c.W + a] + c.H[b * c.W + a + 1] + c.H[(b + 1) * c.W + a] + c.H[(b + 1) * c.W + a + 1]) / 4;
  };
  const m = (at(i - n, k) + at(i + n, k) + at(i, k - n) + at(i, k + n)) / 4;
  return (4 * (m - at(i, k)) * c.s) / ((n * c.s) ** 2);
}

/** The curvature rule a column falls under (crest first), or undefined. */
function curveRule(c: Curve, i: number, k: number): "crest" | "trough" | undefined {
  for (const [r, sign, name] of [[c.crest, -1, "crest"], [c.trough, 1, "trough"]] as const) {
    if (!r) continue;
    const min = r.minCurvature ?? 0.01, fe = r.feather ?? 0, cv = sign * columnCurvature(c, i, k, r.radius);
    if (fe <= 0 ? cv >= min : cv >= min - fe / 2 + (fe * (BAYER[(k % 4) * 4 + (i % 4)] + 0.5)) / 16) return name;
  }
  return undefined;
}

/** CurveMaterial.blend: for a column the curvature rules leave alone, the first blended rule (crest first) that holds on
 * a column sharing a corner with it, and those corners' mask bits (top and bottom), or null. Steep columns are not
 * crest or trough (steepMaterial wins), so they lend no corner. */
function softEdge(f: Field, c: Curve, steep: { H: ArrayLike<number>; W: number; m: SteepMaterial } | undefined, i: number, k: number): { material: number; bits: number } | null {
  for (const name of ["crest", "trough"] as const) {
    const r = c[name];
    if (!r?.blend) continue;
    let bits = 0;
    for (let cz = 0; cz < 2; cz++)
      for (let cx = 0; cx < 2; cx++) {
        let touch = false;
        for (let dz = cz - 1; dz <= cz && !touch; dz++)
          for (let dx = cx - 1; dx <= cx && !touch; dx++) {
            const a = i + dx, b = k + dz;
            if ((!dx && !dz) || a < 0 || b < 0 || a >= f.nx || b >= f.nz || !live(f, b * f.nx + a)) continue;
            if (steep && isSteep(steep, a, b)) continue;
            if (curveRule(c, a, b) === name) touch = true;
          }
        if (touch) bits |= (1 << CORNER_BIT[1][cz][cx]) | (1 << CORNER_BIT[0][cz][cx]);
      }
    if (bits) return { material: r.material, bits };
  }
  return null;
}

// a 4 x 4 ordered (Bayer) pattern, 0..15
const BAYER = [0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5];

interface Tile { x0: number; x1: number; z0: number; z1: number; y0: number; corners: number[]; columns: number; }

const num = (v: number) => tidy([v, 0, 0])[0];
const MAX_OFFSET = LIMITS.cornerOffset;

/** Heights (voxels above the floor) at the field's (nx+1) x (nz+1) lattice corners. */
function cornerHeights(f: Field): Float32Array {
  const W = f.nx + 1, out = new Float32Array(W * (f.nz + 1));
  for (let k = 0; k <= f.nz; k++)
    for (let i = 0; i <= f.nx; i++) {
      let sum = 0, n = 0, all = 0, alln = 0;
      for (const [a, b] of [[i - 1, k - 1], [i, k - 1], [i - 1, k], [i, k]]) {
        if (a < 0 || b < 0 || a >= f.nx || b >= f.nz) continue;
        const c = b * f.nx + a;
        all += f.height[c]; alln++;
        if (f.hi[c] > f.lo[c]) { sum += f.height[c]; n++; }
      }
      out[k * W + i] = n ? sum / n : alln ? all / alln : 0;
    }
  return out;
}

const live = (f: Field, c: number) => f.hi[c] > f.lo[c];

/** The column ranges [from, to) of a tiling of n columns whose tile edges fall on o (mod SIDE). */
export function tileRanges(n: number, o: number): [number, number][] {
  const out: [number, number][] = [], r = ((o % SIDE) + SIDE) % SIDE;
  for (let a = r ? r - SIDE : 0; a < n; a += SIDE) if (Math.min(n, a + SIDE) > Math.max(0, a)) out.push([Math.max(0, a), Math.min(n, a + SIDE)]);
  return out;
}

/** The lattice corners (i, k) where four skin blocks of the tiling meet: an inner tile edge both ways with a live column
 * in each of the four cells round it. */
export function meetCorners(f: Field, ox: number, oz: number): [number, number][] {
  const xs = tileRanges(f.nx, ox).slice(1).map((r) => r[0]), zs = tileRanges(f.nz, oz).slice(1).map((r) => r[0]), out: [number, number][] = [];
  for (const k of zs)
    for (const i of xs) if (live(f, (k - 1) * f.nx + i - 1) && live(f, (k - 1) * f.nx + i) && live(f, k * f.nx + i - 1) && live(f, k * f.nx + i)) out.push([i, k]);
  return out;
}

/** The tiling's shift (columns along x and z) for cornersOff: the meeting corners' distance from the paths at each of
 * the 31 x 31 shifts; the shifts with every corner at least `distance` off first (else the largest least distance),
 * then the fewest blocks, then the smallest shift. Distances in map units. */
export function shiftOff(f: Field, c: CornersOff, k: number): { ox: number; oz: number; least: number | null; corners: number; blocks: number; atZero: number | null } {
  const segs: number[][] = [];
  for (const p of c.paths) for (let i = 0; i + 1 < p.length; i++) { const A = p[i], B = p[i + 1]; segs.push([A[0] * k, A[A.length - 1] * k, B[0] * k, B[B.length - 1] * k]); }
  if (!segs.length || !segs.every((s) => s.every(Number.isFinite))) throw new ToolError("cornersOff.paths: paths of at least two finite points");
  const want = c.distance ?? 4, W = f.nx + 1, dist = new Float64Array(W * (f.nz + 1)).fill(NaN);
  const at = (i: number, kk: number) => {
    const j = kk * W + i;
    if (Number.isNaN(dist[j])) {
      const x = f.t[0] + (f.i0 + i) * f.s, z = f.t[2] + (f.j0 + kk) * f.s;
      let best = Infinity;
      for (const [ax, az, bx, bz] of segs) {
        const dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz, u = l2 ? Math.max(0, Math.min(1, ((x - ax) * dx + (z - az) * dz) / l2)) : 0;
        best = Math.min(best, Math.hypot(x - ax - u * dx, z - az - u * dz));
      }
      dist[j] = best;
    }
    return dist[j];
  };
  const blocksOf = (ox: number, oz: number) => {
    let n = 0;
    for (const [z0, z1] of tileRanges(f.nz, oz))
      for (const [x0, x1] of tileRanges(f.nx, ox)) {
        let any = false;
        for (let b = z0; b < z1 && !any; b++) for (let a = x0; a < x1; a++) if (live(f, b * f.nx + a)) { any = true; break; }
        if (any) n++;
      }
    return n;
  };
  type Pick = { ox: number; oz: number; least: number | null; corners: number; blocks: number; ok: boolean; size: number };
  let best: Pick | null = null, atZero: number | null = null;
  for (let ox = 0; ox < (f.nx > SIDE ? SIDE : 1); ox++)
    for (let oz = 0; oz < (f.nz > SIDE ? SIDE : 1); oz++) {
      const cs = meetCorners(f, ox, oz);
      const least = cs.length ? Math.min(...cs.map(([i, kk]) => at(i, kk))) : null;
      if (ox === 0 && oz === 0) atZero = least;
      const p: Pick = { ox, oz, least, corners: cs.length, blocks: blocksOf(ox, oz), ok: least === null || least >= want, size: Math.min(ox, SIDE - ox) + Math.min(oz, SIDE - oz) };
      const la = least ?? Infinity, lb = best?.least ?? Infinity;
      const better = !best || (p.ok !== best.ok ? p.ok : !p.ok && la !== lb ? la > lb : p.blocks !== best.blocks ? p.blocks < best.blocks : p.size < best.size);
      if (better) best = p;
    }
  return { ox: best!.ox, oz: best!.oz, least: best!.least, corners: best!.corners, blocks: best!.blocks, atZero };
}

/** The skin's tiles: 31 x 31 columns (tile edges on ox, oz mod 31), each a slab `T` thick placed so its offsets are
 * centred. */
function tiles(f: Field, H: Float32Array, T: number, ox = 0, oz = 0): Tile[] {
  const W = f.nx + 1, out: Tile[] = [];
  for (const [tz, tz1] of tileRanges(f.nz, oz))
    for (const [tx, tx1] of tileRanges(f.nx, ox)) {
      let x0 = Infinity, x1 = -Infinity, z0 = Infinity, z1 = -Infinity, columns = 0;
      for (let b = tz; b < tz1; b++)
        for (let a = tx; a < tx1; a++)
          if (live(f, b * f.nx + a)) { x0 = Math.min(x0, a); x1 = Math.max(x1, a + 1); z0 = Math.min(z0, b); z1 = Math.max(z1, b + 1); columns++; }
      if (!columns) continue;
      let lo = Infinity, hi = -Infinity;
      for (let k = z0; k <= z1; k++) for (let i = x0; i <= x1; i++) { lo = Math.min(lo, H[k * W + i]); hi = Math.max(hi, H[k * W + i]); }
      // The slab's top before the offsets, in scene y: the middle of the tile's heights.
      const top = f.floor + Math.round((lo + hi) / 2), y0 = top - T;
      const corners: number[] = [];
      for (let k = z0; k <= z1; k++)
        for (let i = x0; i <= x1; i++) {
          const d = f.floor + H[k * W + i] - top;
          if (Math.abs(d) > MAX_OFFSET)
            throw new ToolError(`the field rises ${num((hi - lo) * f.s)} map units across one skin block (${x1 - x0} x ${z1 - z0} voxels): a corner offset is at most ${MAX_OFFSET} voxels; use a larger voxelSize or lower heights`);
          corners.push(Math.round(d * 1000) / 1000);
        }
      out.push({ x0, x1, z0, z1, y0, corners, columns });
    }
  return out;
}

function skinWords(f: Field, t: Tile, T: number, steep?: { H: ArrayLike<number>; W: number; m: SteepMaterial }, curve?: Curve, coast?: Coast): Uint32Array {
  const X = t.x1 - t.x0, Z = t.z1 - t.z0, w = new Uint32Array(X * T * Z);
  for (let z = 0; z < Z; z++)
    for (let x = 0; x < X; x++) {
      const c = (t.z0 + z) * f.nx + t.x0 + x;
      if (!live(f, c)) continue;
      if (coast && isRim(coast, t.x0 + x, t.z0 + z)) {
        const word = filled(coast.m.rimMaterial);
        for (let y = 0; y < T; y++) w[(z * X + x) * T + y] = word;
        continue;
      }
      // blendToSea: a column beside the rim carries the rim's material on the corners it shares with it, whatever rule
      // gives it its own
      const rimBits = coast?.m.blendToSea ? rimEdge(f, coast, t.x0 + x, t.z0 + z) : 0;
      const toSea = (word: number) => (rimBits && material(word) !== coast!.m.rimMaterial && secondOf(word) < 0 ? withSecond(word, coast!.m.rimMaterial, rimBits) : word);
      if (steep && isSteep(steep, t.x0 + x, t.z0 + z)) {
        const word = toSea(filled(steep.m.material));
        for (let y = 0; y < T; y++) w[(z * X + x) * T + y] = word;
        continue;
      }
      const rule = curve && curveRule(curve, t.x0 + x, t.z0 + z);
      if (rule) {
        const word = toSea(filled(curve![rule]!.material));
        for (let y = 0; y < T; y++) w[(z * X + x) * T + y] = word;
        continue;
      }
      // Materials as the stepped field would give its top T voxels, so height bands and surface rules carry over.
      const soft = curve && softEdge(f, curve, steep, t.x0 + x, t.z0 + z);
      for (let y = 0; y < T; y++) {
        const own = f.wordAt(c, f.hi[c] - T + y, true);
        // a voxel the field already blends keeps its own second material
        w[(z * X + x) * T + y] = rimBits ? toSea(own) : soft && material(own) !== soft.material && secondOf(own) < 0 ? withSecond(own, soft.material, soft.bits) : own;
      }
    }
  return w;
}

/** A skin column's slope in degrees, from its four corners' heights (voxels, so the rise over one voxel's run). */
export function columnSlope(H: ArrayLike<number>, W: number, i: number, k: number): number {
  const a = H[k * W + i], b = H[k * W + i + 1], c = H[(k + 1) * W + i], d = H[(k + 1) * W + i + 1];
  return (Math.atan(Math.hypot((b - a + d - c) / 2, (c - a + d - b) / 2)) * 180) / Math.PI;
}

function isSteep(st: { H: ArrayLike<number>; W: number; m: SteepMaterial }, i: number, k: number): boolean {
  const min = st.m.minSlope ?? 50, fe = st.m.feather ?? 0, sl = columnSlope(st.H, st.W, i, k);
  if (fe <= 0) return sl >= min;
  return sl >= min - fe / 2 + (fe * (BAYER[(k % 4) * 4 + (i % 4)] + 0.5)) / 16;
}

export interface DrapePlan { field: Field; T: number; tiles: Tile[]; core: Plan | null; report: Record<string, unknown>; steep?: { H: ArrayLike<number>; W: number; m: SteepMaterial }; curve?: Curve; coast?: Coast;
  parts?: DrapePlan[];   // with refine: the coarse skin (cut out over the zone) and the fine one, applied together
}

/** The refine zone (map units): within `distance` of one of the paths' segments, or inside one of the clip areas. */
export function refineZone(r: Refine, k: number): (x: number, z: number) => boolean {
  const segs: number[][] = [];
  for (const p of r.paths ?? []) for (let i = 0; i + 1 < p.length; i++) { const A = p[i], B = p[i + 1]; segs.push([A[0] * k, A[A.length - 1] * k, B[0] * k, B[B.length - 1] * k]); }
  if ((r.paths ?? []).some((p) => p.length < 2) || !segs.every((s) => s.every(Number.isFinite))) throw new ToolError("refine.paths: paths of at least two finite points");
  const d = (r.distance ?? 4) * k;
  const areas = (r.clip ?? []).map((ar, i) => {
    const circle = ar.radius !== undefined;
    if (circle ? ar.x === undefined || ar.z === undefined || !(ar.radius! > 0) : !ar.min || !ar.max) throw new ToolError(`refine.clip[${i}]: give either x, z and radius (a circle) or min and max (a rectangle)`);
    return circle ? (x: number, z: number) => (x - ar.x! * k) ** 2 + (z - ar.z! * k) ** 2 <= (ar.radius! * k) ** 2
      : (x: number, z: number) => x >= Math.min(ar.min![0], ar.max![0]) * k && x <= Math.max(ar.min![0], ar.max![0]) * k && z >= Math.min(ar.min![1], ar.max![1]) * k && z <= Math.max(ar.min![1], ar.max![1]) * k;
  });
  if (!segs.length && !areas.length) throw new ToolError("refine: give paths (with distance) and/or clip areas");
  return (x, z) => {
    for (const [ax, az, bx, bz] of segs) {
      const dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz, u = l2 ? Math.max(0, Math.min(1, ((x - ax) * dx + (z - az) * dz) / l2)) : 0;
      if (Math.hypot(x - ax - u * dx, z - az - u * dz) <= d) return true;
    }
    return areas.some((f) => f(x, z));
  };
}

/** The drape, with `refine` the coarse skin cut out over the zone and a fine skin over it (one undo step). */
export function planDrape(store: EditorStore, a: DrapeArgs): DrapePlan {
  if (!a.refine) return planDrapeOne(store, a);
  const { refine, ...rest } = a, s = a.voxelSize ?? 1, fs = refine.voxelSize;
  if (!validNewFrameScale(fs)) throw new ToolError(`refine.voxelSize is ${LIMITS.newFrameScale.min}-${LIMITS.newFrameScale.max} map units per voxel`);
  if (!(fs < s)) throw new ToolError(`refine.voxelSize (${fs}) must be finer than the skin's voxelSize (${s})`);
  const k = a.units === "world" ? 1 / WORLD_PER_MAP : 1, zone = refineZone(refine, k);
  // the fine skin first, so the coarse one gets what the budget leaves; its heights count from the coarse lattice's floor
  const coarseField = sampleField(store, { ...rest, keepColumn: undefined });
  const floorUnits = (coarseField.floor * coarseField.s + coarseField.t[1]) / k;
  const passes = Math.min(50, Math.round((a.relax ?? 0) * (s / fs) ** 2));
  const fineArgs: DrapeArgs = { ...rest, voxelSize: fs, floor: floorUnits, keepFloor: true, ...(a.relax ? { relax: passes } : {}),
    ...(a.tileOrigin ? {} : { cornersOff: a.cornersOff ?? (refine.paths?.length ? { paths: refine.paths, distance: refine.distance ?? 4 } : undefined) }),
    keepColumn: (mx, mz) => zone(mx, mz) };
  if (!fineArgs.cornersOff) delete fineArgs.cornersOff;
  const fine = planDrapeOne(store, fineArgs);
  const fineBlocks = fine.tiles.length + (fine.core?.kept.length ?? 0), fineCells = Number((fine.report.skin as { cells: number }).cells) + ((fine.report.core as { cells: number } | null)?.cells ?? 0);
  // a coarse column lying wholly in the zone (its four corners) is left to the fine skin; the coarse skin gets the
  // blocks and cells the fine one leaves of the budget
  const cells = cellBudget(store.scene), used = blockFrames(store.scene).length;
  const coarse = planDrapeOne(store, { ...rest, maxBlocks: Math.max(0, Math.min(a.maxBlocks ?? Infinity, LIMITS.newFrames - used) - fineBlocks), maxCells: Math.max(0, Math.min(a.maxCells ?? Infinity, cells.free) - fineCells),
    keepColumn: (mx, mz, sz) => ![-1, 1].every((dx) => [-1, 1].every((dz) => zone(mx + (dx * sz) / 2, mz + (dz * sz) / 2))) });
  const why = fine.report.why ? `the fine skin (refine): ${fine.report.why}` : coarse.report.why ? `the coarse skin, after the fine one's ${fineBlocks} blocks and ${fineCells} cells: ${coarse.report.why}` : undefined;
  const c = (p: DrapePlan) => ({ skin: p.report.skin as { blocks: number; cells: number; meetingCorners: number[][]; tiling?: unknown }, core: p.report.core as { blocks: number; cells: number } | null, region: p.report.region as { columns: number } });
  const cc = c(coarse), fc = c(fine);
  const blocks = cc.skin.blocks + (cc.core?.blocks ?? 0) + fc.skin.blocks + (fc.core?.blocks ?? 0), total = cc.skin.cells + (cc.core?.cells ?? 0) + fc.skin.cells + (fc.core?.cells ?? 0);
  const report = { ...coarse.report, fits: !why, ...(why ? { why } : {}),
    refine: { voxelSize: fs, ...(refine.paths ? { paths: refine.paths.length, distance: refine.distance ?? 4 } : {}), ...(refine.clip ? { clip: refine.clip.length } : {}), columns: fc.region.columns,
      floor: { map: num(floorUnits * k), note: "the fine skin's heights count from the coarse skin's lattice floor (keepFloor), so the two surfaces meet" },
      ...(a.relax ? { relax: passes, note2: `the coarse skin's ${a.relax} relax passes scaled by (${s} / ${fs})^2, so both smooth over the same distance` } : {}),
      skin: fc.skin, core: fc.core, coarseColumnsCut: (coarse.report.region as { columns: number }).columns, fineReport: { fits: fine.report.fits, ...(fine.report.why ? { why: fine.report.why } : {}) },
      note: "a second skin at refine.voxelSize over the zone (within distance of the paths, or the clip areas), the coarse skin's columns wholly inside the zone left out; they overlap by the coarse columns the zone only partly covers, as clip and exclude do, so no gap opens; check_trail the trails and probe the fine skin's meetingCorners with game_mine_drop" },
    budget: { blocks: { before: used, after: used + blocks, max: LIMITS.newFrames }, cells: { before: cells.used, after: cells.used + total, max: cells.max } },
    note: `${coarse.report.note}; with refine the answer's skin and core are the coarse skin's and refine's the fine one's` };
  return { ...coarse, report, parts: [coarse, fine] };
}

function planDrapeOne(store: EditorStore, a: DrapeArgs): DrapePlan {
  const T = Math.round(a.thickness ?? 2);
  if (!(T >= 1 && T <= 8)) throw new ToolError("thickness is 1-8 voxels");
  const f = sampleField(store, a);
  if (f.sceneId === null) throw new ToolError("this level has no Scene frame, so no block can be added: a drape needs blocks");
  const H = cornerHeights(f), W = f.nx + 1;
  const sm = a.steepMaterial;
  if (sm && (!Number.isInteger(sm.material) || sm.material < 0 || sm.material > 63)) throw new ToolError("steepMaterial.material is a material index 0-63");
  for (const [r, what] of [[a.crestMaterial, "crestMaterial"], [a.troughMaterial, "troughMaterial"]] as const) {
    if (!r) continue;
    if (!Number.isInteger(r.material) || r.material < 0 || r.material > 63) throw new ToolError(`${what}.material is a material index 0-63`);
    for (const [v, n] of [[r.minCurvature, "minCurvature"], [r.radius, "radius"], [r.feather, "feather"]] as const)
      if (v !== undefined && !(Number.isFinite(v) && v >= 0 && (n !== "radius" || v > 0))) throw new ToolError(`${what}.${n} is a ${n === "radius" ? "positive" : "non-negative"} number`);
  }
  // the tiling's origin: tileOrigin's lattice column, or the shift that keeps the meeting corners off cornersOff's paths
  if (a.tileOrigin && a.cornersOff) throw new ToolError("tileOrigin and cornersOff both place the tiling: give one");
  const ku = a.units === "world" ? 1 / WORLD_PER_MAP : 1;
  let ox = 0, oz = 0, tiling: Record<string, unknown> | undefined;
  if (a.tileOrigin) {
    if (a.tileOrigin.length !== 2 || !a.tileOrigin.every(Number.isFinite)) throw new ToolError("tileOrigin: [x, z]");
    ox = Math.round((a.tileOrigin[0] * ku - f.t[0]) / f.s - f.i0);
    oz = Math.round((a.tileOrigin[1] * ku - f.t[2]) / f.s - f.j0);
    tiling = { origin: { columns: [ox, oz], map: [num(f.t[0] + (f.i0 + ox) * f.s), num(f.t[2] + (f.j0 + oz) * f.s)] },
      note: "a corner of the skin's tiling falls on origin (tileOrigin snapped to the lattice); tiles are 31 columns from there both ways" };
  } else if (a.cornersOff) {
    const sh = shiftOff(f, a.cornersOff, ku), want = a.cornersOff.distance ?? 4;
    ox = sh.ox; oz = sh.oz;
    tiling = { shift: [ox, oz], meetingCorners: sh.corners, leastDistance: sh.least === null ? null : num(sh.least), unshifted: sh.atZero === null ? null : num(sh.atZero), wanted: want,
      ...(sh.least !== null && sh.least < want ? { warning: `no shift keeps every meeting corner ${want} map units off the paths: the nearest is ${num(sh.least)} off (plug under it, or another voxelSize)` } : {}),
      note: "the skin's tiling shifted this many columns along x and z, so the corners where four skin blocks meet (where the game lets mines and worms through) keep off the paths; leastDistance: the nearest such corner's distance from a path (unshifted: the same without the shift), map units" };
  }
  const ts = tiles(f, H, T, ox, oz);
  const corners4 = meetCorners(f, ox, oz).map(([i, kk]) => [num(f.t[0] + (f.i0 + i) * f.s), num(f.t[2] + (f.j0 + kk) * f.s)]);
  const skinCells = ts.reduce((n, t) => n + (t.x1 - t.x0) * T * (t.z1 - t.z0), 0);
  const used = blockFrames(store.scene).length, cells = cellBudget(store.scene);
  const slots = Math.min(LIMITS.newFrames - used, a.maxBlocks ?? Infinity), room = Math.min(cells.free, a.maxCells ?? Infinity);
  let why: string | undefined;
  if (ts.length > slots) why = `the skin needs ${ts.length} blocks and ${slots} may be added`;
  else if (skinCells > room) why = `the skin needs ${skinCells} cells and ${room} are left`;
  // The skirt: the core's bottom moved to skirtTo (scene voxels), and only under columns whose skin dips to skirtTop.
  const k = a.units === "world" ? 1 / WORLD_PER_MAP : 1;
  for (const [v, what] of [[a.skirtTo, "skirtTo"], [a.skirtTop, "skirtTop"]] as const)
    if (v !== undefined && !Number.isFinite(v)) throw new ToolError(`${what} is a level y`);
  if (a.skirtTop !== undefined && a.skirtTo === undefined) throw new ToolError("skirtTop limits a skirt: give skirtTo too");
  const skirt = a.skirtTo !== undefined;
  const skirtLo = skirt ? Math.round((a.skirtTo! * k - f.t[1]) / f.s) : 0;
  const skirtHi = a.skirtTop !== undefined ? (a.skirtTop * k - f.t[1]) / f.s : Infinity;
  let core: Plan | null = null, skirtColumns = 0;
  if (!why && (a.core !== false || skirt)) {
    // The core: each column cut to under its lowest corner, so the skin hides its steps.
    core = plan(store, { ...a, maxBlocks: slots - ts.length, maxCells: room - skinCells, partial: false }, (g) => {
      for (let b = 0; b < g.nz; b++)
        for (let i = 0; i < g.nx; i++) {
          const c = b * g.nx + i;
          if (!live(g, c)) continue;
          const m = Math.min(H[b * W + i], H[b * W + i + 1], H[(b + 1) * W + i], H[(b + 1) * W + i + 1]);
          g.hi[c] = Math.min(g.hi[c], g.floor + Math.floor(m - 0.25));
          if (!skirt) continue;
          // the skin's lowest corner, less its thickness: its underside there
          if (g.floor + m - T > skirtHi) { g.hi[c] = g.lo[c]; continue; }
          g.lo[c] = skirtLo;
          if (g.hi[c] > g.lo[c]) skirtColumns++;
        }
    });
    if (!core.fits) why = skirt ? `the skirt under the skin does not fit: ${core.why ?? ""} (raise skirtTo, lower skirtTop, or raise voxelSize)`
      : `the core under the skin does not fit: ${core.why ?? ""} (core: false leaves the skin hollow)`;
  }
  const s = f.s, top = Math.max(...ts.map((t) => t.y0 + T + Math.max(...t.corners)));
  const report = {
    fits: !why, ...(why ? { why } : {}),
    region: { voxelSize: s, size: [f.nx, f.nz], columns: ts.reduce((n, t) => n + t.columns, 0),
      ...(f.limited ? { slopeLimit: { relax: a.relax ?? 0, ...(a.maxGradient !== undefined ? { maxGradient: a.maxGradient } : {}), passes: f.limited.passes, steepestDegrees: Math.round(f.limited.steepest * 10) / 10,
        note: "the field's heights smoothed (relax) and slope-limited (maxGradient) before the skin and its core are cut, so both follow the same surface" } } : {}),
      ...(f.basins ? { basins: f.basins } : {}),
      peak: ts.length ? { map: num(top * s + f.t[1]), world: num((top * s + f.t[1]) * WORLD_PER_MAP) } : null,
      // where the skin's walking surface stands for a field height: the floor snapped to the lattice moves it (Caldera's
      // floor -9 at voxel 2.5 snapped to -10, which builders took for the skin standing 1 under the grid)
      floor: floorReport(f) },
    skin: { thickness: T, blocks: ts.length, cells: skinCells, meetingCorners: corners4.slice(0, 64), ...(tiling ? { tiling } : {}),
      list: ts.map((t) => ({ size: [t.x1 - t.x0, T, t.z1 - t.z0], columns: t.columns, offsets: [num(Math.min(...t.corners)), num(Math.max(...t.corners))] })) },
    core: core ? { blocks: core.kept.length, cells: core.kept.reduce((n, p) => n + (p.x1 - p.x0) * (p.y1 - p.y0) * (p.z1 - p.z0), 0), inFrames: core.report.voxels,
      neededCells: core.pieces.reduce((n, p) => n + (p.x1 - p.x0) * (p.y1 - p.y0) * (p.z1 - p.z0), 0) } : null,
    ...(skirt ? { skirt: { to: { map: num(skirtLo * s + f.t[1]), world: num((skirtLo * s + f.t[1]) * WORLD_PER_MAP) },
      ...(a.skirtTop !== undefined ? { top: { map: num(a.skirtTop * k), world: num(a.skirtTop * k * WORLD_PER_MAP) } } : {}), columns: skirtColumns,
      note: "the core is filled from skirtTo up to just under the skin" + (a.skirtTop !== undefined ? " in the columns whose skin dips to skirtTop" : "") +
        ", so a rising sea shows solid ground, not the skin's underside; core.cells is its cost" } } : {}),
    budget: { blocks: { before: used, after: used + ts.length + (core?.kept.length ?? 0), max: LIMITS.newFrames },
      cells: { before: cells.used, after: cells.used + skinCells + (core ? core.kept.reduce((n, p) => n + (p.x1 - p.x0) * (p.y1 - p.y0) * (p.z1 - p.z0), 0) : 0), max: cells.max } },
    note: "the skin's blocks carry corner offsets: the game draws and collides their columns at the field's height; the Erg panel's 3D view shows them unsheared",
  };
  let steepCols = 0;
  const steep = sm ? { H, W, m: sm } : undefined;
  if (steep) for (const t of ts) for (let k = t.z0; k < t.z1; k++) for (let i = t.x0; i < t.x1; i++) if (live(f, k * f.nx + i) && isSteep(steep, i, k)) steepCols++;
  if (steep) Object.assign(report, { steepMaterial: { material: sm!.material, minSlope: sm!.minSlope ?? 50, ...(sm!.feather ? { feather: sm!.feather } : {}), columns: steepCols,
    note: "skin columns at least minSlope steep (from their corners) take this material in every skin voxel, so a cliff shows rock instead of a top texture stretched up the face" } });
  const curve: Curve | undefined = a.crestMaterial || a.troughMaterial ? { H, W, nx: f.nx, nz: f.nz, s: f.s, crest: a.crestMaterial, trough: a.troughMaterial } : undefined;
  if (curve) {
    const count = { crest: 0, trough: 0 };
    for (const t of ts) for (let k = t.z0; k < t.z1; k++) for (let i = t.x0; i < t.x1; i++) {
      if (!live(f, k * f.nx + i) || (steep && isSteep(steep, i, k))) continue;
      const r = curveRule(curve, i, k);
      if (r) count[r]++;
    }
    const part = (r: CurveMaterial | undefined, n: number) => r ? { material: r.material, minCurvature: r.minCurvature ?? 0.01, radius: num(r.radius ?? f.s), ...(r.feather ? { feather: r.feather } : {}), ...(r.blend ? { blend: true } : {}), columns: n } : undefined;
    let blended = 0;
    if (curve.crest?.blend || curve.trough?.blend)
      for (const t of ts) for (let k = t.z0; k < t.z1; k++) for (let i = t.x0; i < t.x1; i++)
        if (live(f, k * f.nx + i) && !(steep && isSteep(steep, i, k)) && !curveRule(curve, i, k) && softEdge(f, curve, steep, i, k)) blended++;
    Object.assign(report, { curveMaterials: { ...(curve.crest ? { crest: part(curve.crest, count.crest) } : {}), ...(curve.trough ? { trough: part(curve.trough, count.trough) } : {}),
      ...(blended ? { blendedEdge: blended } : {}),
      note: "skin columns whose surface curves up (crest) or down (trough) by at least minCurvature per map unit take that material in every skin voxel, steepMaterial first" + (blended ? "; blendedEdge: the columns beside them that take it as their second material on the shared corners (blend: a gradient instead of a step)" : "") } });
  }
  // coast: the rim's columns (and, with blendToSea, the ones that share a corner with them)
  let coast: Coast | undefined;
  if (a.coast) {
    const cm = a.coast;
    if (!Number.isInteger(cm.rimMaterial) || cm.rimMaterial < 0 || cm.rimMaterial > 63) throw new ToolError("coast.rimMaterial is a material index 0-63");
    if (!Number.isFinite(cm.seaLevel) || (cm.band !== undefined && !(cm.band >= 0))) throw new ToolError("coast: seaLevel is a level y, band 0 or more");
    const band = cm.band === undefined ? f.s : cm.band * ku;
    coast = { H, W, top: (cm.seaLevel * ku + band - f.t[1]) / f.s - f.floor, m: cm };
    let rim = 0, edge = 0;
    for (const t of ts) for (let k = t.z0; k < t.z1; k++) for (let i = t.x0; i < t.x1; i++) {
      if (!live(f, k * f.nx + i)) continue;
      if (isRim(coast, i, k)) rim++;
      else if (cm.blendToSea && rimEdge(f, coast, i, k)) edge++;
    }
    Object.assign(report, { coast: { rimMaterial: cm.rimMaterial, seaLevel: { map: num(cm.seaLevel * ku), world: num(cm.seaLevel * ku * WORLD_PER_MAP) }, band: num(band / ku), columns: rim,
      ...(cm.blendToSea ? { blendToSea: true, blendedEdge: edge } : {}),
      note: "skin columns that dip to seaLevel + band take rimMaterial in every skin voxel, before steepMaterial and the crest and trough rules" + (cm.blendToSea ? "; blendedEdge: the columns inland of them that take it as their second material on the shared corners" : "") +
        (rim ? "" : "; no column dips that low: the skin does not reach the sea here") } });
  }
  return { field: f, T, tiles: ts, core, report, steep, curve, coast };
}

/** The skin's AddFrame commands for one plan, the block ids and names in `taken` extended. */
function skinCommands(store: EditorStore, p: DrapePlan, taken: { ids: Set<number>; names: Set<string> }, made: { id: number; name: string; skin: boolean }[]): Command[] {
  const f = p.field, s = f.s, { ids, names } = taken, cmds: Command[] = [];
  let n = 0, tmp = -1;
  for (const t of p.tiles) {
    while (names.has(`ergdrape_${n}`)) n++;
    while (ids.has(tmp)) tmp--;
    if (tmp < -LIMITS.newFrames) throw new ToolError(`a level holds at most ${LIMITS.newFrames} added blocks`);
    const name = `ergdrape_${n}`, size: Vec3 = [t.x1 - t.x0, p.T, t.z1 - t.z0];
    names.add(name);
    ids.add(tmp);
    const frame: Frame = { id: tmp, new: true, parent: f.sceneId!, name,
      pos: [(f.i0 + t.x0 + size[0] / 2) * s, (t.y0 + size[1] / 2) * s, (f.j0 + t.z0 + size[2] / 2) * s],
      rot: [0, 0, 0], scale: [s, s, s], size, voxels: store.freshRef(), heightMap: null, folder: false, corners: t.corners };
    cmds.push(new AddFrame(store.voxels, frame, skinWords(f, t, p.T, p.steep, p.curve, p.coast)));
    made.push({ id: tmp, name, skin: true });
  }
  return cmds;
}

/** Applies the drape as one undo step: each part's core (frame fills, then blocks) and skin; with refine the coarse
 * part and the fine one together. */
export function applyDrape(store: EditorStore, p: DrapePlan): { blocks: { id: number; name: string; skin: boolean }[] } {
  if (p.report.why) throw new ToolError(String(p.report.why));
  const made: { id: number; name: string; skin: boolean }[] = [], cmds: Command[] = [];
  const taken = { ids: new Set(blockFrames(store.scene).map((x) => x.id)), names: new Set(store.scene.frames.map((x) => x.name.toLowerCase())) };
  for (const part of p.parts ?? [p]) {
    if (part.core) {
      if (!part.core.fits) throw new ToolError(part.core.why ?? "the core under the skin does not fit");
      const r = planCommands(store, part.core, taken);
      cmds.push(...r.cmds);
      made.push(...r.blocks.map((b) => ({ ...b, skin: false })));
    }
    cmds.push(...skinCommands(store, part, taken, made));
  }
  if (!cmds.length) throw new ToolError("the field has no columns: nothing to drape");
  const before = new Set(store.problems());
  store.exec(new Group("Heightfield drape", cmds));
  const fresh = store.problems().filter((x) => !before.has(x));
  if (fresh.length) {
    store.undo();
    throw Object.assign(new ToolError("the drape would make the patch invalid, so it was not applied"), { details: fresh });
  }
  return { blocks: made };
}
