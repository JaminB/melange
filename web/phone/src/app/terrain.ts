// The land seen from above (protocol section 4, "Terrain"): one top surface height per cell. No DOM here.
import { unb64 } from "../proto/bytes";
import type { Worm } from "./messages";

export interface Terrain {
  map: string;
  rev: number;
  cols: number;
  rows: number;
  cell: number;
  x0: number;
  z0: number;
  base: number;
  step: number;
  /** A byte per cell, row by row: 0 nothing, else a surface at base + (v - 1) * step. */
  data: Uint8Array;
}

export type Point = [number, number, number];

const MAX_SIDE = 168;
/** A destination on water goes to land this many cells away at most. */
const NEAR = 6;
/** A worm this far under everything around it is under an overhang or in a cave. */
const COVER = 40;

/** A `terrain` message laid over what is held. What does not add up changes nothing. */
export function terrain(old: Terrain | null, m: Record<string, unknown>): Terrain | null {
  const n = (k: string) => (typeof m[k] === "number" && Number.isFinite(m[k]) ? (m[k] as number) : NaN);
  const cols = n("cols"), rows = n("rows"), cell = n("cell"), x0 = n("x0"), z0 = n("z0"), base = n("base"), step = n("step"), from = n("from"), rev = n("rev");
  const side = (v: number) => Number.isInteger(v) && v >= 1 && v <= MAX_SIDE;
  if (typeof m.map !== "string" || typeof m.data !== "string" || !side(cols) || !side(rows) || !(cell > 0 && step > 0)) return old;
  if ([x0, z0, base, rev].some(Number.isNaN) || !Number.isInteger(from) || from < 0 || m.data.length > (MAX_SIDE * MAX_SIDE * 4) / 3) return old;
  const bytes = unb64(m.data);
  if (!bytes || !bytes.length || bytes.length % cols || from * cols + bytes.length > cols * rows) return old;
  const same = old && old.map === m.map && old.cols === cols && old.rows === rows;
  if (!same && (from !== 0 || bytes.length !== cols * rows)) return old;
  const data = same ? old.data.slice() : new Uint8Array(cols * rows);
  data.set(bytes, from * cols);
  return { map: m.map, rev, cols, rows, cell, x0, z0, base, step, data };
}

/** The surface height of a cell, or null where there is nothing (or outside the grid). */
export function heightAt(t: Terrain, i: number, j: number): number | null {
  if (i < 0 || j < 0 || i >= t.cols || j >= t.rows) return null;
  const v = t.data[j * t.cols + i]!;
  return v ? t.base + (v - 1) * t.step : null;
}

const cellOf = (t: Terrain, x: number, z: number) => [Math.floor((x - t.x0) / t.cell), Math.floor((z - t.z0) / t.cell)] as const;
const dry = (h: number | null, water: number | null): h is number => h !== null && (water === null || h >= water);
const round = (v: number) => Math.round(v * 100) / 100;

/** Well below the top of the land all around it: the map cannot show where it stands. */
export function underCover(t: Terrain, w: Worm): boolean {
  const [i, j] = cellOf(t, w.x, w.z);
  for (let dj = -1; dj <= 1; dj++)
    for (let di = -1; di <= 1; di++) {
      const h = heightAt(t, i + di, j + dj);
      if (h === null || h <= w.y + COVER) return false;
    }
  return true;
}

/**
 * A tapped point put on the ground: its cell's surface; on water, the nearest land within a few cells; null when there
 * is none. Beside a worm under cover, that worm's height: the player means the cave it stands in.
 */
export function snap(t: Terrain, water: number | null, worms: Worm[], x: number, z: number): Point | null {
  const hidden = worms.find((w) => Math.hypot(w.x - x, w.z - z) <= 3 * t.cell && underCover(t, w));
  if (hidden) return [round(x), round(hidden.y), round(z)];
  const [i, j] = cellOf(t, x, z);
  const here = heightAt(t, i, j);
  if (dry(here, water)) return [round(x), round(here), round(z)];
  let best: Point | null = null, bestD = NEAR * t.cell;
  for (let dj = -NEAR; dj <= NEAR; dj++)
    for (let di = -NEAR; di <= NEAR; di++) {
      const h = heightAt(t, i + di, j + dj);
      if (!dry(h, water)) continue;
      const cx = t.x0 + (i + di + 0.5) * t.cell, cz = t.z0 + (j + dj + 0.5) * t.cell;
      const d = Math.hypot(cx - x, cz - z);
      if (d <= bestD) [best, bestD] = [[round(cx), round(h), round(cz)], d];
    }
  return best;
}

/** The box round the land above water, [x0, z0, x1, z1], or null when there is none. */
export function landBox(t: Terrain, water: number | null): [number, number, number, number] | null {
  let i0 = t.cols, j0 = t.rows, i1 = -1, j1 = -1;
  for (let j = 0; j < t.rows; j++)
    for (let i = 0; i < t.cols; i++)
      if (dry(heightAt(t, i, j), water)) [i0, j0, i1, j1] = [Math.min(i0, i), Math.min(j0, j), Math.max(i1, i), Math.max(j1, j)];
  return i1 < 0 ? null : [t.x0 + i0 * t.cell, t.z0 + j0 * t.cell, t.x0 + (i1 + 1) * t.cell, t.z0 + (j1 + 1) * t.cell];
}

// Colours by height above the water, low to high, as fractions of the land's own range.
const RAMP: [number, number, number, number][] = [
  [0, 250, 214, 120], [0.12, 112, 208, 56], [0.4, 66, 170, 48], [0.65, 176, 110, 52], [0.85, 138, 82, 40], [1, 255, 244, 214],
];
const SEA = [36, 110, 186], SHORE = [255, 255, 255];

/**
 * The picture of the land, `scale` pixels a cell, as RGBA: colour by height, lit from the upper left (-x, -z), water flat
 * with a light line along the shore.
 */
export function picture(t: Terrain, water: number | null, scale = 3): { width: number; height: number; rgba: Uint8ClampedArray<ArrayBuffer> } {
  const width = t.cols * scale, height = t.rows * scale;
  const sea = water ?? t.base;
  // A cell with no surface is never land, even when the water is below the lowest land.
  const empty = Math.min(t.base, sea - 1);
  const at = (i: number, j: number) => heightAt(t, Math.min(t.cols - 1, Math.max(0, i)), Math.min(t.rows - 1, Math.max(0, j))) ?? empty;
  let top = sea + 1;
  for (let j = 0; j < t.rows; j++) for (let i = 0; i < t.cols; i++) top = Math.max(top, at(i, j));
  // Heights between cell centres, so the coast and the slopes are not blocks.
  const h = new Float32Array(width * height);
  for (let y = 0; y < height; y++) {
    const v = (y + 0.5) / scale - 0.5, j = Math.floor(v), fz = v - j;
    for (let x = 0; x < width; x++) {
      const u = (x + 0.5) / scale - 0.5, i = Math.floor(u), fx = u - i;
      h[y * width + x] = (at(i, j) * (1 - fx) + at(i + 1, j) * fx) * (1 - fz) + (at(i, j + 1) * (1 - fx) + at(i + 1, j + 1) * fx) * fz;
    }
  }
  const rgba = new Uint8ClampedArray(width * height * 4);
  const px = (x: number, y: number) => h[Math.min(height - 1, Math.max(0, y)) * width + Math.min(width - 1, Math.max(0, x))]!;
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const e = h[y * width + x]!, k = (y * width + x) * 4;
      let c: number[];
      if (e < sea) {
        const shore = px(x - 1, y) >= sea || px(x + 1, y) >= sea || px(x, y - 1) >= sea || px(x, y + 1) >= sea;
        c = shore ? SHORE : SEA;
      } else {
        const f = (e - sea) / (top - sea);
        const n = Math.max(1, RAMP.findIndex((r) => r[0] >= f));
        const a = RAMP[n - 1]!, b = RAMP[n]!, m = Math.min(1, Math.max(0, (f - a[0]) / (b[0] - a[0])));
        // Slope in height units per unit of ground; a wall saturates.
        const slope = (px(x + 1, y) - px(x - 1, y) + px(x, y + 1) - px(x, y - 1)) / ((2 * t.cell) / scale);
        const light = 1 + Math.max(-0.4, Math.min(0.35, slope * 0.22));
        c = [1, 2, 3].map((q) => (a[q]! + (b[q]! - a[q]!) * m) * light);
      }
      rgba.set([c[0]!, c[1]!, c[2]!, 255], k);
    }
  return { width, height, rgba };
}
