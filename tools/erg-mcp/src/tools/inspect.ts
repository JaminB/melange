// Tool group "inspect": read-only looks at the open level. heightmap_ascii, render_topdown and render_side show the ground
// (text and PNG), query_ground answers one column, list_materials lists the material and object palettes. None of them
// edits the project.
import type { EditorStore, ServerPaletteEntry as PaletteEntry, Vec3 } from "../core";
import { extentXZ, markers, sampleField, spansAt, waterMap, type Field, type MarkerKind, type Region } from "../lib/inspect-field";
import { Raster, SKY, VOID, WATER, hex, materialTint, shade, type Rgb } from "../lib/inspect-png";
import { findHoles } from "../lib/holes";
import { EDGE_DROP, FREE_REACH, MIN_FREE_WIDTH, checkTrail, classifyDrops, trailReach, walkTrail } from "../lib/trail-check";

/** The middle value of a list (0 for none). */
const median = (v: number[]) => { if (!v.length) return 0; const s = [...v].sort((a, b) => a - b); return s[Math.floor(s.length / 2)]; };
import { UTILITY_REACH, WORM_WIDTH, centredPath, classify, nodeAt, ownTurn, pathStats, pathTo, search, standableAt, standing, surfaces, turnAt, type FloodRules, type ReachOptions, type Surfaces } from "../lib/reach";
import { findTraps, type Trap } from "../lib/pits";
import { applyPlan } from "../lib/structures-apply";
import type { Shape } from "../lib/structures-shapes";
import { rotation, slotOf } from "../lib/turns";
import { waterByTurn, type WaterSchedule } from "../lib/flood";
import { checkSupport, type SupportColumn } from "../lib/support";
import { scriptWater, type ScriptWater } from "../lib/script-water";
import { pieces } from "../lib/islets";
import { gradeMaterial } from "../lib/grade";
import { loadGrade } from "../lib/grade-file";
import { facesOf, landTintPreview, loadMaterials, nearestMaterials, projectMaterials, resolveFile, themeFile, tintFor, type MaterialSet, type PaletteMode } from "../lib/materials";
import { WORLD_PER_MAP, grids, isSolid, material, tidy, type Grid } from "../lib/voxel";
import { ExprError, compile } from "../lib/heightfield-expr";
import { ToolError, image, type Content, type Schema, type Tool } from "../registry";
import type { Session } from "../session";

// ------------------------------------------------------------------ arguments

const units = { type: "string", enum: ["map", "world"], description: "Unit of the coordinates you give and of the lengths in the answer: map (a voxel; the default) or world (map x 20, as the Erg panel shows)." } as const;
const num = (d: string) => ({ type: "number", description: d }) as const;
const regionProps = {
  x0: num("Region west edge (default: the level's extent)."), z0: num("Region north edge."),
  x1: num("Region east edge."), z1: num("Region south edge."), units,
  region: { type: "object", additionalProperties: false, description: "The region as one object {x0, z0, x1, z1} (render_view's form), instead of the flat x0, z0, x1, z1; an edge given both ways must agree.",
    properties: { x0: { type: "number" }, z0: { type: "number" }, x1: { type: "number" }, z1: { type: "number" } } },
} as const;

type Units = "map" | "world" | undefined;
interface RegionArgs { x0?: number; z0?: number; x1?: number; z1?: number; units?: "map" | "world"; region?: { x0?: number; z0?: number; x1?: number; z1?: number }; }

/** The flat edges of a region given flat (x0, z0, x1, z1) or as region {x0, z0, x1, z1} (render_view's form, which the
 * docs and render_view use and render_topdown refused in the Caldera v2 round-2 run). */
export function flatRegion(a: RegionArgs): RegionArgs {
  if (!a.region) return a;
  const out: RegionArgs = { ...a };
  for (const k of ["x0", "z0", "x1", "z1"] as const) {
    const v = a.region[k];
    if (v === undefined) continue;
    if (a[k] !== undefined && a[k] !== v) throw new ToolError(`${k} is given twice (${a[k]} and region.${k} ${v}): give one`);
    out[k] = v;
  }
  delete out.region;
  return out;
}

/** Map units from the caller's. */
const inMap = (v: number, u: Units) => (u === "world" ? v / WORLD_PER_MAP : v);
/** The caller's units from map units. */
const outUnit = (v: number, u: Units) => (u === "world" ? v * WORLD_PER_MAP : v);
const r2 = (v: number) => Math.round(v * 100) / 100;

/** The region asked for; an edge left out is the level's extent on that side. */
function region(gs: Grid[], a0: RegionArgs): Region {
  const a = flatRegion(a0);
  const ext = extentXZ(gs);
  if (!ext) throw new ToolError("the level has no voxel frames");
  const r: Region = {
    x0: a.x0 === undefined ? ext.x0 : inMap(a.x0, a.units), z0: a.z0 === undefined ? ext.z0 : inMap(a.z0, a.units),
    x1: a.x1 === undefined ? ext.x1 : inMap(a.x1, a.units), z1: a.z1 === undefined ? ext.z1 : inMap(a.z1, a.units),
  };
  if (r.x0 > r.x1) [r.x0, r.x1] = [r.x1, r.x0];
  if (r.z0 > r.z1) [r.z0, r.z1] = [r.z1, r.z0];
  if (r.x1 - r.x0 < 1e-6 || r.z1 - r.z0 < 1e-6) throw new ToolError("the region is empty");
  return r;
}

/** Material record names of the open project's material file, or null when the server cannot say. */
async function materialNames(s: Session): Promise<string[] | null> {
  return (await projectMaterials(s))?.names ?? null;
}

const paletteSchema = { type: "string", enum: ["real", "index"], description: "Material colours: real (default; each material's texture colour, from the server) or index (a distinct hue per material index, to tell neighbouring materials apart)." } as const;

/** How the renders tint materials, and what to say about it. */
async function renderTint(s: Session, mode: PaletteMode | undefined, tints = false, grade?: string) {
  const set = await projectMaterials(s);
  const lt = tints ? landTintPreview(s.store, set, tintFor(set, mode)) : null;
  const tint0 = lt?.tint ?? tintFor(set, mode);
  // grade: the colours as the game shows them (render_view's)
  const g = grade === undefined ? null : loadGrade(grade).grade;
  const tintedSet = new Set((lt?.materials ?? []).map((m) => m.material));
  const tint = g ? (m: number) => gradeMaterial(g, m, tint0(m), tintedSet.has(m)) : tint0;
  const real = mode !== "index" && !!set?.colors;
  const note = real ? "real: each material's texture colour (the server's average of its surface texture)" : mode === "index" ? "index: a distinct hue per material index" : "index: a distinct hue per material index (the server gave no material colours)";
  return { set, tint, note: lt ? `${note}; landscape tints previewed on ${lt.materials.map((m) => `${m.name} ${m.color}`).join(", ")}` : note };
}

const regionInfo = (r: Region, u: Units) => ({
  x: [r2(outUnit(r.x0, u)), r2(outUnit(r.x1, u))], z: [r2(outUnit(r.z0, u)), r2(outUnit(r.z1, u))], units: u ?? "map",
});

const MARK_CHAR: Record<MarkerKind, string> = { spawn: "S", crate: "C", telepad: "T", trigger: "R", minefactory: "F", object: "O" };
const MARK_RGB: Record<MarkerKind, Rgb> = {
  spawn: [60, 220, 60], crate: [250, 220, 40], telepad: [40, 220, 230], trigger: [230, 60, 220], minefactory: [250, 120, 20], object: [250, 250, 250],
};

/** Indented JSON with each array or object of plain values on one line (positions, ranges and list entries stay readable). */
const compact = (v: unknown) => JSON.stringify(v, null, 1).replace(/[[{][^[\]{}]*[\]}]/g, (m) => m.replace(/\s*\n\s*/g, " "));

const frameName = (store: EditorStore, id: number) => store.scene.frames.find((f) => f.id === id)?.name;

// ------------------------------------------------------------------ heightmap_ascii

const BANDS = "0123456789abcdefghijklmnopqrstuvwxyz";

export function heightmapAscii(s: Session, a: RegionArgs & { step?: number; markers?: boolean }): string {
  const store = s.store, gs = grids(store);
  const r = region(gs, a);
  const MAXC = 200;
  const step = a.step === undefined ? Math.max(1, Math.ceil(Math.max(r.x1 - r.x0, r.z1 - r.z0) / 120)) : inMap(a.step, a.units);
  const cols = Math.ceil((r.x1 - r.x0) / step), rows = Math.ceil((r.z1 - r.z0) / step);
  if (cols > MAXC || rows > MAXC) throw new ToolError(`${cols}x${rows} cells is too many (at most ${MAXC} each way): use a smaller region or a larger step`);
  const f = sampleField(gs, r, step);
  const water = waterMap(store);
  // bands of equal height, in whole or half voxels so the legend reads simply
  const band = f.solid ? Math.max(1, Math.ceil((f.max - f.min) / (BANDS.length - 1) / 0.5) * 0.5) : 1;
  const bandOf = (t: number) => Math.min(BANDS.length - 1, Math.floor((t - f.min) / band));
  const cells: string[][] = [];
  for (let j = 0; j < f.h; j++) {
    const row: string[] = [];
    for (let i = 0; i < f.w; i++) {
      const t = f.top[j * f.w + i];
      row.push(t === -Infinity ? "." : BANDS[bandOf(t)]);
    }
    cells.push(row);
  }
  const drawn: { ch: string; kind: MarkerKind; name: string; pos: number[] }[] = [];
  for (const m of a.markers === false ? [] : markers(store)) {
    const i = Math.floor((m.pos[0] - f.x0) / step), j = Math.floor((m.pos[2] - f.z0) / step);
    if (i < 0 || j < 0 || i >= f.w || j >= f.h) continue;
    cells[j][i] = MARK_CHAR[m.kind];
    drawn.push({ ch: MARK_CHAR[m.kind], kind: m.kind, name: m.name, pos: tidy(m.pos, 2) });
  }
  const labels = cells.map((_, j) => String(r2(outUnit(f.z0 + (j + 0.5) * step, a.units))));
  const pad = Math.max(...labels.map((l) => l.length));
  const tick = 10;
  let head = " ".repeat(pad + 1), ruler = " ".repeat(pad + 1);
  for (let i = 0; i < f.w; i += tick) {
    head += String(r2(outUnit(f.x0 + (i + 0.5) * step, a.units))).padEnd(tick).slice(0, tick);
    ruler += "|" + " ".repeat(tick - 1);
  }
  const lines = [head.trimEnd(), ruler.slice(0, pad + 1 + f.w).trimEnd(), ...cells.map((row, j) => `${labels[j].padStart(pad)} ${row.join("")}`)];
  const used = new Set<number>();
  for (const t of f.top) if (t > -Infinity) used.add(bandOf(t));
  const u = a.units ?? "map";
  const legend = [...used].sort((x, y) => x - y).map((b) => {
    const lo = f.min + b * band, hi = lo + band;
    return `${BANDS[b]}  top y ${r2(outUnit(lo, a.units))} to ${r2(outUnit(hi, a.units))}${water !== null && hi <= water + 1e-9 ? " (under water)" : ""}`;
  });
  const top = [
    `Top-down map of ${f.solid} of ${f.w * f.h} cells with ground. x grows right, z grows down; one character is ${r2(outUnit(step, a.units))} ${u} units.`,
    `Region x ${r2(outUnit(r.x0, a.units))}..${r2(outUnit(r.x1, a.units))}, z ${r2(outUnit(r.z0, a.units))}..${r2(outUnit(r.z1, a.units))} (${u} units). Axis numbers are the centre of the cell.`,
    water === null ? "Water: the level's own height (not known here)." : `Water at y ${r2(outUnit(water, a.units))} ${u} units.`,
  ];
  if (!f.solid) return [...top, "", "No ground in this region."].join("\n");
  const key = [
    ".  no ground in the column", ...legend,
    ...[...new Set(drawn.map((d) => `${d.ch}  ${d.kind === "object" ? "other placed object" : d.kind}`))],
  ];
  const where = drawn.map((d) => `${d.ch} ${d.name} at x ${r2(outUnit(d.pos[0], a.units))}, y ${r2(outUnit(d.pos[1], a.units))}, z ${r2(outUnit(d.pos[2], a.units))}`);
  return [...top, "", ...lines, "", "Key (height bands are equal steps of the top y):", ...key,
    ...(where.length ? ["", "Markers:", ...where.slice(0, 60), ...(where.length > 60 ? [`... ${where.length - 60} more`] : [])] : [])].join("\n");
}

// ------------------------------------------------------------------ render_topdown

const MARGIN = 14;

/** A height-shaded, material-tinted top view of the field, with the pixel of a map x and z. */
export function drawTopdown(f: Field, scale: number, opts: { water: number | null; shading: "both" | "height" | "material"; tint?: (m: number) => Rgb }) {
  const tint = opts.tint ?? materialTint;
  const img = new Raster(f.w * scale + MARGIN, f.h * scale + MARGIN, [12, 12, 14]);
  const span = f.solid ? Math.max(1e-6, f.max - f.min) : 1;
  const topAt = (i: number, j: number) => (i < 0 || j < 0 || i >= f.w || j >= f.h ? -Infinity : f.top[j * f.w + i]);
  for (let j = 0; j < f.h; j++)
    for (let i = 0; i < f.w; i++) {
      const t = f.top[j * f.w + i];
      let c: Rgb;
      if (t === -Infinity) c = opts.water !== null ? (WATER.map((v) => Math.round(v * 0.55)) as Rgb) : VOID;
      else {
        const base = opts.shading === "height" ? ([150, 150, 150] as Rgb) : tint(f.mat[j * f.w + i]);
        let light = 1;
        if (opts.shading !== "material") {
          // a ramp with height, and relief from the slope toward the south-east
          const e = topAt(i + 1, j), w = topAt(i - 1, j), n = topAt(i, j - 1), so = topAt(i, j + 1);
          const dx = (e > -Infinity ? e : t) - (w > -Infinity ? w : t), dz = (so > -Infinity ? so : t) - (n > -Infinity ? n : t);
          light = Math.max(0.55, Math.min(1.35, (0.55 + 0.45 * ((t - f.min) / span)) * (1 - (0.12 * (dx + dz)) / (2 * f.step))));
        }
        c = shade(base, light);
        if (opts.water !== null && t <= opts.water) c = c.map((v, k) => Math.round(v * 0.45 + WATER[k] * 0.55)) as Rgb;
      }
      img.rect(MARGIN + i * scale, MARGIN + j * scale, scale, scale, c);
    }
  return { img, px: (x: number) => MARGIN + Math.round(((x - f.x0) / f.step) * scale), pz: (z: number) => MARGIN + Math.round(((z - f.z0) / f.step) * scale) };
}

export type TopdownArgs = RegionArgs & { step?: number; scale?: number; shading?: "both" | "height" | "material"; palette?: PaletteMode; tints?: boolean; grade?: string };

/** render_topdown's picture of region r without its markers: the ground, the water and the axis ticks. */
export async function topdownView(s: Session, gs: Grid[], r: Region, a: TopdownArgs) {
  const store = s.store;
  const longest = Math.max(r.x1 - r.x0, r.z1 - r.z0);
  const step = a.step === undefined ? (longest > 400 ? Math.ceil(longest / 400) : 1) : inMap(a.step, a.units);
  const cols = Math.ceil((r.x1 - r.x0) / step), rows = Math.ceil((r.z1 - r.z0) / step);
  if (cols > 1500 || rows > 1500) throw new ToolError(`${cols}x${rows} cells is too many (at most 1500 each way): use a smaller region or a larger step`);
  const scale = a.scale ?? Math.max(1, Math.min(8, Math.floor(900 / Math.max(cols, rows))));
  if ((cols * scale + MARGIN) * (rows * scale + MARGIN) > 4_500_000) throw new ToolError("the image would be too large: lower scale or use a smaller region");
  const f = sampleField(gs, r, step);
  const water = waterMap(store);
  const shading = a.shading ?? "both";
  const pal = await renderTint(s, a.palette, a.tints, a.grade);
  const { img, px, pz } = drawTopdown(f, scale, { water, shading, tint: pal.tint });
  // axis ticks at a whole number of units, at least 36 pixels apart
  const tickStep = [1, 2, 5, 10, 20, 50, 100, 200, 500].find((t) => (t / step) * scale >= 36) ?? 1000;
  const LAB: Rgb = [230, 230, 230];
  for (let x = Math.ceil(r.x0 / tickStep) * tickStep; x < r.x1; x += tickStep) {
    img.rect(px(x), MARGIN - 3, 1, 3, LAB);
    img.text(px(x) + 2, 1, String(r2(outUnit(x, a.units))), LAB);
  }
  for (let z = Math.ceil(r.z0 / tickStep) * tickStep; z < r.z1; z += tickStep) {
    img.rect(MARGIN - 3, pz(z), 3, 1, LAB);
    img.text(1, pz(z) + 2, String(r2(outUnit(z, a.units))).slice(-3), LAB);
  }
  return { f, step, scale, water, shading, pal, img, px, pz };
}

export async function renderTopdown(s: Session, a: TopdownArgs & { markers?: boolean }): Promise<{ content: Content[] }> {
  const store = s.store, gs = grids(store);
  const r = region(gs, a);
  const { f, step, scale, water, shading, pal, img, px, pz } = await topdownView(s, gs, r, a);
  const placed: object[] = [];
  const mr = Math.max(2, Math.min(5, Math.round(scale / 2) + 1));
  for (const m of a.markers === false ? [] : markers(store)) {
    if (m.pos[0] < r.x0 || m.pos[0] >= r.x1 || m.pos[2] < r.z0 || m.pos[2] >= r.z1) continue;
    img.marker(px(m.pos[0]), pz(m.pos[2]), mr, MARK_RGB[m.kind]);
    placed.push({ kind: m.kind, name: m.name, at: m.pos.map((v) => r2(outUnit(v, a.units))) });
  }
  const usedMat = new Map<number, number>();
  for (let k = 0; k < f.mat.length; k++) if (f.mat[k] >= 0) usedMat.set(f.mat[k], (usedMat.get(f.mat[k]) ?? 0) + 1);
  const names = pal.set?.names ?? null;
  const u = a.units ?? "map";
  const info = {
    image: { width: img.w, height: img.h, pixelsPerCell: scale, cellSize: `${r2(outUnit(step, a.units))} ${u} units`, margin: MARGIN },
    palette: pal.note,
    region: regionInfo(r, a.units),
    reading: `pixel (px, py) is x ${r2(outUnit(f.x0, a.units))} + (px - ${MARGIN}) / ${scale} * ${r2(outUnit(step, a.units))}, and z likewise with py; x grows right, z grows down. Ticks are labelled in ${u} units.`,
    ground: f.solid ? { cells: f.solid, of: f.w * f.h, topY: { min: r2(outUnit(f.min, a.units)), max: r2(outUnit(f.max, a.units)) } } : "none in this region",
    shading: shading === "height" ? "grey relief: brighter = higher" : shading === "material" ? "flat material tints" : "material tint, brighter = higher, with relief",
    water: water === null ? "the level's own height (not known here, so not drawn); columns with no ground are dark grey" : { y: r2(outUnit(water, a.units)), drawn: "ground at or under it is tinted blue; columns with no ground are dark blue" },
    materials: [...usedMat].sort((x, y) => y[1] - x[1]).map(([m, n]) => ({ index: m, name: names?.[m] ?? null, colour: hex(pal.tint(m)), cells: n })),
    markers: { legend: Object.fromEntries(Object.entries(MARK_RGB).map(([k, c]) => [k, hex(c)])), placed },
  };
  return { content: [image(img.png()), { type: "text", text: compact(info) }] };
}

// ------------------------------------------------------------------ render_side

/** A colour given as "#rrggbb" or [r, g, b]. */
export function rgbOf(c: string | number[] | undefined, fallback: Rgb): Rgb {
  if (c === undefined) return fallback;
  if (typeof c === "string") {
    const m = /^#?([0-9a-f]{6})$/i.exec(c.trim());
    if (!m) throw new ToolError(`a colour is "#rrggbb" or [r, g, b], not "${c}"`);
    return [parseInt(m[1].slice(0, 2), 16), parseInt(m[1].slice(2, 4), 16), parseInt(m[1].slice(4, 6), 16)];
  }
  if (c.length !== 3 || c.some((v) => !(v >= 0 && v <= 255))) throw new ToolError("a colour is \"#rrggbb\" or [r, g, b] with each 0-255");
  return [Math.round(c[0]), Math.round(c[1]), Math.round(c[2])];
}

/** A height line render_side draws over the cut: a sand line, a flood cap, a design height. */
export interface SideLine { y: number; colour?: string | number[]; label?: string; dash?: boolean }

export async function renderSide(s: Session, a: { x0: number; z0: number; x1: number; z1: number; units?: "map" | "world"; y0?: number; y1?: number; scale?: number; palette?: PaletteMode; lines?: SideLine[] }) {
  const store = s.store, gs = grids(store);
  const pal = await renderTint(s, a.palette);
  const ax = inMap(a.x0, a.units), az = inMap(a.z0, a.units), bx = inMap(a.x1, a.units), bz = inMap(a.z1, a.units);
  const len = Math.hypot(bx - ax, bz - az);
  if (len < 1e-6) throw new ToolError("the line has no length");
  if (len > 2000) throw new ToolError("the line is longer than 2000 map units");
  const n = Math.max(2, Math.ceil(len * 2));    // two samples per voxel along the line
  const cols: ReturnType<typeof spansAt>[] = [];
  let lo = Infinity, hi = -Infinity;
  for (let k = 0; k < n; k++) {
    const t = (k + 0.5) / n;
    const sp = spansAt(gs, ax + (bx - ax) * t, az + (bz - az) * t);
    cols.push(sp);
    for (const q of sp) { lo = Math.min(lo, q.bottom); hi = Math.max(hi, q.top); }
  }
  const water = waterMap(store);
  if (a.y0 !== undefined) lo = inMap(a.y0, a.units);
  else if (lo === Infinity) lo = 0;
  if (a.y1 !== undefined) hi = inMap(a.y1, a.units);
  else if (hi === -Infinity) hi = lo + 10;
  if (hi <= lo) hi = lo + 1;
  const yScale = a.scale ?? Math.max(1, Math.min(12, Math.floor(700 / (hi - lo))));
  const xPer = Math.max(1, Math.min(yScale, Math.floor(1400 / n)));   // pixels per sample column
  const left = 28;
  const img = new Raster(left + n * xPer, Math.ceil((hi - lo) * yScale) + MARGIN, SKY);
  const yPix = (y: number) => MARGIN + Math.round((hi - y) * yScale);
  if (water !== null && water > lo) img.rect(left, yPix(Math.min(water, hi)), n * xPer, yPix(lo) - yPix(Math.min(water, hi)), WATER);
  const profile: (number | null)[][] = [];
  const usedMat = new Set<number>();
  const every = Math.max(1, Math.round(n / 80));
  for (let k = 0; k < n; k++) {
    // Spans of stacked or overlapping frames (a block on the block under it) are one stretch of ground: only the top
    // of a stretch, where air is above it, gets the light edge, so block boundaries leave no seam.
    const lit: { y: number; c: Rgb }[] = [];
    let reach = Infinity;
    for (const q of cols[k]) {
      const top = Math.min(q.top, hi), bot = Math.max(q.bottom, lo);
      if (top <= bot) continue;
      const c = pal.tint(q.material);
      usedMat.add(q.material);
      img.rect(left + k * xPer, yPix(top), xPer, Math.max(1, yPix(bot) - yPix(top)), c);
      // spans come highest top first: one whose top is under everything drawn so far starts a new stretch
      if (top < reach - 1e-6) lit.push({ y: top, c });
      reach = Math.min(reach, bot);

    }
    for (const e of lit) img.rect(left + k * xPer, yPix(e.y), xPer, 1, shade(e.c, 1.3));

    if (k % every === 0) profile.push([r2(outUnit(((k + 0.5) / n) * len, a.units)), cols[k].length ? r2(outUnit(cols[k][0].top, a.units)) : null]);
  }
  // markers within 1.5 voxels of the line
  const dx = (bx - ax) / len, dz = (bz - az) / len, near: object[] = [];
  for (const m of markers(store)) {
    const along = (m.pos[0] - ax) * dx + (m.pos[2] - az) * dz, off = Math.abs((m.pos[0] - ax) * dz - (m.pos[2] - az) * dx);
    if (along < 0 || along > len || off > 1.5 || m.pos[1] < lo || m.pos[1] > hi) continue;
    img.marker(left + Math.round((along / len) * n * xPer), yPix(m.pos[1]), 3, MARK_RGB[m.kind]);
    near.push({ kind: m.kind, name: m.name, along: r2(outUnit(along, a.units)), y: r2(outUnit(m.pos[1], a.units)) });
  }
  const LAB: Rgb = [20, 20, 20];
  // height lines over the cut (after the ground, so a line under the surface still shows): 2 pixels, dashed 8 on 8 off
  // unless dash is false, the label at the right end above the line
  const drawn: object[] = [];
  for (const [i, l] of (a.lines ?? []).entries()) {
    const y = inMap(l.y, a.units), c = rgbOf(l.colour, [220, 40, 30]);
    const shown = y >= lo && y <= hi;
    if (shown) {
      const row = yPix(y);
      for (let p = 0; p < n * xPer; p += 8) if (l.dash === false || (p >> 3) % 2 === 0) img.rect(left + p, row - 1, Math.min(8, n * xPer - p), 2, c);
      if (l.label) { const t = l.label.slice(0, 40); img.text(Math.max(left + 2, left + n * xPer - 6 * t.length - 4), row - 10 < MARGIN ? row + 3 : row - 9, t, c); }
    }
    drawn.push({ index: i, y: r2(outUnit(y, a.units)), ...(l.label ? { label: l.label } : {}), colour: hex(c), ...(shown ? { row: yPix(y) } : { shown: false, why: `outside the y shown (${r2(outUnit(lo, a.units))} to ${r2(outUnit(hi, a.units))})` }) });
  }
  const tickY = [1, 2, 5, 10, 20, 50, 100, 200].find((t) => t * yScale >= 24) ?? 500;
  for (let y = Math.ceil(lo / tickY) * tickY; y <= hi; y += tickY) {
    img.rect(left - 3, yPix(y), 3, 1, LAB);
    img.text(1, yPix(y) - 2, String(r2(outUnit(y, a.units))).slice(-6), LAB);
  }
  const tickX = [1, 2, 5, 10, 20, 50, 100, 200, 500].find((t) => t * 2 * xPer >= 36) ?? 1000;
  for (let d = 0; d < len; d += tickX) {
    const p = left + Math.round((d / len) * n * xPer);
    img.rect(p, MARGIN - 3, 1, 3, LAB);
    img.text(p + 2, 1, String(r2(outUnit(d, a.units))), LAB);
  }
  const names = pal.set?.names ?? null;
  const u = a.units ?? "map";
  const info = {
    image: { width: img.w, height: img.h, pixelsPerVoxelY: yScale, pixelsPerSample: xPer, leftMargin: left, topMargin: MARGIN },
    palette: pal.note,
    line: { from: [r2(outUnit(ax, a.units)), r2(outUnit(az, a.units))], to: [r2(outUnit(bx, a.units)), r2(outUnit(bz, a.units))], length: r2(outUnit(len, a.units)), units: u },
    reading: `left to right is the distance along the line from the first point (top ruler); the left ruler is y (${u} units). Light blue is sky, blue is water${water === null ? " (the level's own height is not known here, so none is drawn)" : ` (y ${r2(outUnit(water, a.units))})`}.`,
    y: [r2(outUnit(lo, a.units)), r2(outUnit(hi, a.units))],
    topProfile: { note: "[distance along the line, highest ground y] (null: none), about 80 samples", points: profile },
    materials: [...usedMat].map((m) => ({ index: m, name: names?.[m] ?? null, colour: hex(pal.tint(m)) })),
    markersNearLine: near,
    ...(a.lines?.length ? { lines: drawn } : {}),
  };
  return { content: [image(img.png()), { type: "text", text: compact(info) }] };
}

// ------------------------------------------------------------------ query_ground

/** The air of a column between its merged solid stretches (spans highest first): each opening's floor (the top of the
 * stretch under it), its ceiling (the bottom of the one over it; null: open sky) and height, map units, highest first. */
export function openings(sp: { top: number; bottom: number }[]): { floor: number; ceiling: number | null; height: number }[] {
  const merged: { top: number; bottom: number }[] = [];
  for (const q of [...sp].sort((a, b) => b.top - a.top)) {
    const last = merged[merged.length - 1];
    if (last && q.top >= last.bottom - 1e-6) last.bottom = Math.min(last.bottom, q.bottom);
    else merged.push({ top: q.top, bottom: q.bottom });
  }
  return merged.map((m, i) => {
    const ceiling = i === 0 ? null : merged[i - 1].bottom;
    return { floor: m.top, ceiling, height: ceiling === null ? Infinity : ceiling - m.top };
  });
}

export async function queryGround(s: Session, a: { x: number; z: number; units?: "map" | "world"; below?: number; maxSpans?: number; y?: number; headroom?: number; mode?: "top" | "atOrBelow" }) {
  const store = s.store;
  const px = inMap(a.x, a.units), pz = inMap(a.z, a.units);
  const all = spansAt(grids(store), px, pz);
  if (a.mode === "atOrBelow" && a.y === undefined) throw new ToolError("mode atOrBelow answers the floor under a height: give y");
  if (a.mode === "atOrBelow" && a.below !== undefined) throw new ToolError("mode atOrBelow and below both pick the ground under a height: give one");
  let sp = a.below === undefined ? all : spansAt(grids(store), px, pz, inMap(a.below, a.units));
  const head = a.headroom === undefined ? 1.5 : inMap(a.headroom, a.units);
  const gaps = openings(all);
  const gapOut = (g: (typeof gaps)[number]) => ({ floor: { map: r2(g.floor), world: r2(g.floor * WORLD_PER_MAP) }, ceiling: g.ceiling === null ? null : { map: r2(g.ceiling), world: r2(g.ceiling * WORLD_PER_MAP) },
    height: g.ceiling === null ? null : { map: r2(g.height), world: r2(g.height * WORLD_PER_MAP) }, passable: g.height >= head });
  // at a height: the opening whose floor is the ground under y (within half a map unit over it, a step), and whether a worm fits
  let atY: object | undefined;
  if (a.y !== undefined) {
    const y = inMap(a.y, a.units), g = gaps.find((q) => q.floor <= y + 0.5 && (q.ceiling === null || q.ceiling > y));
    atY = g ? { y: { map: r2(y), world: r2(y * WORLD_PER_MAP) }, ...gapOut(g), note: g.height >= head ? "a worm fits here: an opening at least headroom high over this floor" : "too low for a worm: the opening is under headroom" }
      : { y: { map: r2(y), world: r2(y * WORLD_PER_MAP) }, passable: false, note: "solid at this height (inside a wall or the ground)" };
  }
  // atOrBelow: the stretches from the one whose top is the floor of the opening at y down, so ground and standOn are that floor
  let modeNote: string | undefined;
  if (a.mode === "atOrBelow") {
    const y = inMap(a.y!, a.units), g = gaps.find((q) => q.floor <= y + 0.5 && (q.ceiling === null || q.ceiling > y));
    sp = g ? all.filter((q) => q.top <= g.floor + 1e-6) : [];
    modeNote = g ? `atOrBelow: ground and standOn are the floor under y (${g.ceiling === null ? "open sky above" : `air up to ${r2(outUnit(g.ceiling, a.units))}`}), not the column's highest top` : "atOrBelow: y is inside solid ground (a wall or the ground), so there is no floor there";
  }
  const extra = {
    ...(modeNote ? { mode: modeNote } : {}),
    openings: { listed: gaps.slice(0, a.maxSpans ?? 6).map(gapOut), headroom: { map: r2(head), world: r2(head * WORLD_PER_MAP) },
      note: "highest first: the air over each merged solid stretch up to the stretch above it (ceiling null: open sky); passable when at least headroom high, so a gate under a lintel shows as a passable opening below the lintel's top" },
    ...(atY ? { passableAt: atY } : {}),
  };
  const water = waterMap(store);
  const names = await materialNames(s);
  const out = (y: number) => ({ map: r2(y), world: r2(y * WORLD_PER_MAP) });
  const span = (q: (typeof sp)[number]) => ({ top: out(q.top), bottom: out(q.bottom), frame: q.frame, frameName: frameName(store, q.frame) ?? null, material: q.material, materialName: names?.[q.material] ?? null });
  const at = { map: [r2(px), r2(pz)], world: [r2(px * WORLD_PER_MAP), r2(pz * WORLD_PER_MAP)] };
  if (!sp.length) return { at, frame: null, frameName: null, material: null, ground: null, note: a.mode === "atOrBelow" ? "no floor at or under y in this column" : a.below === undefined ? "no voxel frame has ground in this column" : "no ground under that height in this column", ...extra };
  const top = span(sp[0]);
  return {
    at, ground: top, ...extra,
    // the top stretch's frame and material at the top level too, where the other tools name a frame (frame, frameName)
    frame: top.frame, frameName: top.frameName, material: top.material, materialName: top.materialName,
    standOn: out(sp[0].top),    // the y a thing placed here rests on
    water: water === null ? "the level's own height (not known here)" : { map: r2(water), world: r2(water * WORLD_PER_MAP), groundIsUnderWater: sp[0].top <= water },
    spans: { count: sp.length, listed: sp.slice(0, a.maxSpans ?? 6).map(span), note: "highest first: every stretch of solid voxels in the column over all frames (below asks for the ground under a height)" },
  };
}

// ------------------------------------------------------------------ check_pits

interface PitArgs extends RegionArgs { step?: number; maxStep?: number; maxSlope?: number; slopeOver?: "tread" | "riser" | "segment" | "skin"; headroom?: number; water?: boolean; maxGap?: number;
  maxArea?: number; minClimb?: number; from?: number[][]; bodyWidth?: number; islets?: boolean; limit?: number; maxDrop?: number; shore?: "list" | "skip";
  fix?: boolean; fixMaxDepth?: number; fixPlace?: "existing" | "auto"; dryRun?: boolean;
  at?: number[]; radius?: number; exclude?: PitZone[]; enclosed?: "list" | "skip"; fixEnclosed?: boolean; }
/** A zone check_pits leaves out: a box, or a disc round a point. */
interface PitZone { x0?: number; z0?: number; x1?: number; z1?: number; at?: number[]; radius?: number; name?: string }

/** check_pits' filters as a test on a pit's lowest point (map units): inside `at` + `radius` when given, and in no
 * `exclude` zone. The pits are still found over the whole region, so one cut by a filter's edge is whole or left out. */
function pitFilter(a: PitArgs): { keep(t: Trap): boolean; said: Record<string, unknown> | null } {
  const k = a.units === "world" ? 1 / WORLD_PER_MAP : 1;
  if (a.at !== undefined && (a.at.length < 2 || a.at.length > 3 || !a.at.every(Number.isFinite))) throw new ToolError("at: [x, z] or [x, y, z]");
  if (a.radius !== undefined && a.at === undefined) throw new ToolError("radius goes with at");
  const c = a.at ? [a.at[0] * k, a.at[a.at.length - 1] * k] : null, cr = (a.radius ?? 10 / k) * k;
  const zones = (a.exclude ?? []).map((z, i) => {
    if (z.at !== undefined) {
      if (z.at.length < 2 || z.at.length > 3 || !z.at.every(Number.isFinite)) throw new ToolError(`exclude[${i}].at: [x, z] or [x, y, z]`);
      const r = (z.radius ?? 5 / k) * k, x = z.at[0] * k, zz = z.at[z.at.length - 1] * k;
      return (p: Vec3) => Math.hypot(p[0] - x, p[2] - zz) <= r;
    }
    if (z.x0 === undefined || z.x1 === undefined || z.z0 === undefined || z.z1 === undefined) throw new ToolError(`exclude[${i}]: {x0, z0, x1, z1} or {at, radius}`);
    const x0 = Math.min(z.x0, z.x1) * k, x1 = Math.max(z.x0, z.x1) * k, z0 = Math.min(z.z0, z.z1) * k, z1 = Math.max(z.z0, z.z1) * k;
    return (p: Vec3) => p[0] >= x0 && p[0] <= x1 && p[2] >= z0 && p[2] <= z1;
  });
  return { keep: (t) => (!c || Math.hypot(t.at[0] - c[0], t.at[2] - c[1]) <= cr) && !zones.some((z) => z(t.at)),
    said: c || zones.length ? { ...(c ? { at: a.at, radius: a.radius ?? 10 / k } : {}), ...(zones.length ? { exclude: zones.length } : {}), note: "a pit is kept or left out whole, by its lowest point" } : null };
}

/** Whether a pit is an enclosed room: under a roof all over, and (when there are starts) no start's walk gets into it. */
const isEnclosed = (t: Trap, reached: boolean) => !!t.roofed && !reached;

/** The starts' walks into the traps: per trap, the names of the starts (spawn knots or `from`) that reach it. */
function trapsReached(store: EditorStore, S: Surfaces, o: ReachOptions, gs: Grid[], found: { trapOf: Int32Array; traps: Trap[] }, a: PitArgs): { starts: { name: string; at: Vec3 }[]; by: string[][] } {
  const u = a.units;
  const starts: { name: string; at: Vec3 }[] = a.from
    ? a.from.map((p, i) => {
      if (p.length !== 3 || !p.every(Number.isFinite)) throw new ToolError(`from[${i}]: [x, y, z]`);
      return { name: `from[${i}]`, at: [inMap(p[0], u), inMap(p[1], u), inMap(p[2], u)] as Vec3 };
    })
    : markers(store).filter((m) => m.kind === "spawn").map((m) => ({ name: m.name, at: m.pos }));
  const by: string[][] = found.traps.map(() => []);
  if (found.traps.length) for (const st of starts) {
    const n0 = standing(S, st.at, o, gs);
    if (n0 < 0) continue;
    const q = search(S, n0, o), hit = new Set<number>();
    for (let n = 0; n < S.nodes; n++) if (q.reached[n] && found.trapOf[n] >= 0) hit.add(found.trapOf[n]);
    for (const id of hit) by[id].push(st.name);
  }
  return { starts, by };
}

/** check_pits {fix}: fills the level's pits as it stands now, whatever was built since the terrain's own fillBasins ran
 * (a structure's wall closing a trough, a boulder field ringing a hollow). Each pit's columns are filled from their
 * ground up to its rim (the ground its least climb out reaches), in each column's own top material, into the frames
 * that are there (a draped skin's cells where the game draws them), one undo step a pass; a pit a pass leaves (coarse
 * voxels end short of the rim, a frame has no room over the pit) is filled a half voxel higher in the next, three
 * passes at most. Shore perches are not pits to fill (their way out is the sea) and a pit deeper than fixMaxDepth is
 * left for a look. */
export function fixPits(store: EditorStore, a: PitArgs) {
  const u = a.units, L = (v: number | undefined, d: number) => (v === undefined ? d : inMap(v, u));
  const step = L(a.step, 1), maxStep = L(a.maxStep, 0.5), maxDepth = L(a.fixMaxDepth, 4);
  const first = checkPits(store, { ...a, fix: false }) as { pits: unknown[]; summary: string };
  const passes: Record<string, unknown>[] = [];
  let added = 0, left: { summary: string; pits: unknown[] } = first;
  const skipped: { at: number[]; why: string }[] = [];
  for (let pass = 0; pass < 3; pass++) {
    const gs = grids(store), r = region(gs.filter((g) => g.words.some(isSolid)), a);
    const o: ReachOptions = { step, maxStep, maxSlope: a.maxSlope ?? 45, maxDrop: L(a.maxDrop, 8), maxGap: L(a.maxGap, 0), headroom: L(a.headroom, 1.5), water: a.water === false ? null : waterMap(store),
      slopeOver: a.slopeOver ?? "skin", ...(a.bodyWidth ? { bodyWidth: L(a.bodyWidth, 0) } : {}) };
    const S = surfaces(gs, r, step, o.headroom);
    const k2 = u === "world" ? WORLD_PER_MAP * WORLD_PER_MAP : 1;
    const found = findTraps(S, o, { maxArea: a.maxArea === undefined ? TRAP_AREA : a.maxArea / k2, minClimb: a.minClimb === undefined ? o.maxStep + 0.01 : inMap(a.minClimb, u) });
    // the same pits check_pits lists: the call's filters, and an enclosed room (a keep's hall: roofed, and no start
    // walks into it) is never filled unless fixEnclosed says so (round 5 held the hall with a fixMaxDepth hack)
    const flt = pitFilter(a), by = trapsReached(store, S, o, gs, found, a).by;
    const cand = found.traps.map((t, i) => ({ t, i })).filter((x) => x.t.kind === "pit" && !x.t.shore && x.t.exitAt && flt.keep(x.t));
    const pits = cand.filter((x) => a.fixEnclosed || !isEnclosed(x.t, by[x.i].length > 0)).map((x) => x.t);
    const shapes: Shape[] = [];
    skipped.length = 0;
    for (const x of cand) if (!pits.includes(x.t)) skipped.push({ at: x.t.at.map((v) => r2(outUnit(v, u))), why: "an enclosed room (roofed, and no start walks into it): fixEnclosed fills it" });
    for (const t of pits) {
      if (t.climbOut! > maxDepth) { skipped.push({ at: t.at.map((v) => r2(outUnit(v, u))), why: `its climb out is ${r2(outUnit(t.climbOut!, u))}, over fixMaxDepth` }); continue; }
      for (const n of t.nodes) {
        const c = S.cell[n], cx = c % S.w, cz = (c - cx) / S.w, x = r.x0 + (cx + 0.5) * step, z = r.z0 + (cz + 0.5) * step;
        // to the rim, and a half voxel more each further pass
        const to = t.exitAt![1] - 1e-3 + pass * 0.5 * S.voxel[n];
        if (to <= S.y[n]) continue;
        const mat = S.material[n] >= 0 ? S.material[n] : 0, y0 = S.y[n] - 1e-3;
        shapes.push({ op: "fill", mat, keep: true, min: [x - step / 2, y0, z - step / 2], max: [x + step / 2, to, z + step / 2], hit: () => true });
      }
    }
    if (!shapes.length) break;
    const res = applyPlan(store, { label: "Fill pits", shapes, info: {}, notes: [] }, { place: a.fixPlace ?? "existing", dryRun: !!a.dryRun, drape: "sheared", onSkin: true });
    added += res.voxels.added;
    passes.push({ pass: pass + 1, pits: pits.length, columns: shapes.length, voxelsAdded: res.voxels.added, frames: res.frames, ...(res.newBlocks.length ? { newBlocks: res.newBlocks.map((b) => ({ id: b.id, name: b.name, cells: b.cells })) } : {}) });
    if (a.dryRun || !res.voxels.added) break;
    left = checkPits(store, { ...a, fix: false }) as typeof left;
    if (!(left.pits as { enclosed?: boolean }[]).some((p) => a.fixEnclosed || !p.enclosed)) break;
  }
  if (!a.dryRun && passes.length) left = checkPits(store, { ...a, fix: false }) as typeof left;
  return { ...left, fix: { before: first.pits.length, after: a.dryRun ? null : left.pits.length, voxelsAdded: added, passes, ...(skipped.length ? { skipped } : {}), dryRun: !!a.dryRun,
    place: a.fixPlace ?? "existing",
    undo: a.dryRun || !added ? undefined : `${passes.filter((p) => p.voxelsAdded).length} undo step(s): one a pass`,
    note: "each pit's columns were filled from their ground to its rim in the column's own material, into the frames that are there" + ((a.fixPlace ?? "existing") === "existing" ? " (a pit under no frame's cells is left: fixPlace \"auto\" plugs it with a new block)" : "") + "; shore perches are not filled (their way out is the sea)" } };
}

/** The pits of the open level (lib/pits): closed hollows a worm walks or drops into and cannot walk out of. */
export function checkPits(store: EditorStore, a: PitArgs) {
  const gs = grids(store), u = a.units;
  const L = (v: number | undefined, d: number) => (v === undefined ? d : inMap(v, u));
  const r = region(gs.filter((g) => g.words.some(isSolid)), a);
  const step = L(a.step, 1);
  const cols = Math.ceil((r.x1 - r.x0) / step) * Math.ceil((r.z1 - r.z0) / step);
  if (cols > 1_000_000) throw new ToolError(`${cols} columns is too many (at most 1000000): use a larger step or a smaller region`);
  const water = a.water === false ? null : waterMap(store);
  const o: ReachOptions = { step, maxStep: L(a.maxStep, 0.5), maxSlope: a.maxSlope ?? 45, maxDrop: L(a.maxDrop, 8), maxGap: L(a.maxGap, 0), headroom: L(a.headroom, 1.5), water,
    slopeOver: a.slopeOver ?? "skin", ...(a.bodyWidth ? { bodyWidth: L(a.bodyWidth, 0) } : {}) };
  const S = surfaces(gs, r, step, o.headroom);
  if (!S.nodes) throw new ToolError("no ground in the region");
  const k2 = u === "world" ? WORLD_PER_MAP * WORLD_PER_MAP : 1;
  if (a.maxArea !== undefined && !(a.maxArea > 0)) throw new ToolError("maxArea is an area over 0");
  // a "pit" whose least climb out is no more than a step is not held by its height (a shoreline column whose only dry
  // neighbours are diagonal, a slot narrower than the body): left out unless minClimb asks for less
  const found = findTraps(S, o, { maxArea: a.maxArea === undefined ? TRAP_AREA : a.maxArea / k2, minClimb: a.minClimb === undefined ? o.maxStep + 0.01 : inMap(a.minClimb, u) });
  const out = (p: Vec3) => p.map((v) => r2(outUnit(v, u)));
  // which starts (the spawn knots, or from) walk or drop into each: the walk from each under the caller's rules
  const { starts, by: reachedBy } = trapsReached(store, S, o, gs, found, a);
  const flt = pitFilter(a);
  const rows = found.traps.map((t, i) => ({ t, by: reachedBy[i] }));
  let pitRows = rows.filter((x) => x.t.kind === "pit" && flt.keep(x.t)).sort((x, y) => (y.by.length ? 1 : 0) - (x.by.length ? 1 : 0) || y.t.climbOut! - x.t.climbOut!);
  const isl = rows.filter((x) => x.t.kind === "islet");
  const row = (x: { t: Trap; by: string[] }) => ({ at: out(x.t.at), floorY: r2(outUnit(x.t.floor, u)), ...(x.t.kind === "pit" ? { climbOut: r2(outUnit(x.t.climbOut!, u)), rimAt: out(x.t.exitAt!) } : {}),
    area: r2(x.t.area * k2), columns: x.t.nodes.length, box: { min: x.t.min.map((v) => r2(outUnit(v, u))), max: x.t.max.map((v) => r2(outUnit(v, u))) },
    ...(x.t.shore ? { shore: true } : {}),
    ...(x.t.roofed ? { roofed: true } : {}), ...(x.t.kind === "pit" && isEnclosed(x.t, x.by.length > 0) ? { enclosed: true } : {}),
    ...(x.by.length ? { reachedFrom: x.by.slice(0, 16) } : {}) });
  // shore: "skip" leaves the shore perches out (their way out is the sea); the default lists them, tagged
  const shoreN = pitRows.filter((x) => x.t.shore).length;
  if (a.shore === "skip") pitRows = pitRows.filter((x) => !x.t.shore);
  // enclosed: "skip" leaves the sealed rooms out (roofed, and no start walks into them); the default lists them, tagged
  const enclosedN = pitRows.filter((x) => isEnclosed(x.t, x.by.length > 0)).length;
  if (a.enclosed === "skip") pitRows = pitRows.filter((x) => !isEnclosed(x.t, x.by.length > 0));
  const limit = a.limit ?? 30, entered = pitRows.filter((x) => x.by.length).length;
  return {
    ok: pitRows.length === 0,
    summary: pitRows.length ? `${pitRows.length} pit${pitRows.length === 1 ? "" : "s"} a worm cannot walk out of` + (starts.length ? `, ${entered} of them walked or dropped into from a start` : "") +
      `; the deepest needs a climb of ${r2(outUnit(Math.max(...pitRows.map((x) => x.t.climbOut!)), u))}` : "no pit: every hollow has a walk out",
    pits: pitRows.slice(0, limit).map(row), ...(pitRows.length > limit ? { more: pitRows.length - limit } : {}),
    ...(shoreN ? { shore: { count: shoreN, listed: a.shore !== "skip", note: "pits tagged shore have wet ground beside them a step away: a perch on a steep shore whose way out is the sea, not a closed hollow. fillBasins does not fill them (the sea is their outlet); limit the shore's slope (maxGradient, a gentler coast) or pass shore: \"skip\"" } } : {}),
    ...(enclosedN ? { enclosed: { count: enclosedN, listed: a.enclosed !== "skip", note: "pits tagged enclosed are rooms: under a roof all over (solid over every column of the floor) and walked into by no start, so nothing falls or walks in (a keep's sealed hall). fix leaves them (fixEnclosed fills them); enclosed: \"skip\" leaves them out of pits, ok and the summary" } } : {}),
    ...(flt.said ? { filter: flt.said } : {}),
    islets: a.islets ? isl.slice(0, limit).map(row) : { count: isl.length, note: "ground with no other ground beside it (a rock in the sea, a ledge over the void): islets: true lists them" },
    rules: { step: r2(outUnit(step, u)), maxStep: r2(outUnit(o.maxStep, u)), maxSlope: o.maxSlope, slopeOver: o.slopeOver, maxGap: r2(outUnit(o.maxGap, u)), headroom: r2(outUnit(o.headroom, u)),
      maxArea: r2((a.maxArea === undefined ? TRAP_AREA : a.maxArea / k2) * k2), water: water === null ? "not used" : r2(outUnit(water, u)), units: u ?? "map",
      note: "the walk graph check_reachability builds (the same steps, stairs and gaps), read as a directed graph with every drop allowed: a pit is ground from which every walk stays inside maxArea, each of its exits a climb over the limit (climbOut: the least of them, onto rimAt); a plateau is no pit (a worm drops off it); slopeOver defaults to skin here (a draped skin's face is judged at its own slope), so a hollow whose sides a staircase rule would pass is still found; reachedFrom: the starts (spawn knots, or from) whose walk under these rules (drops up to maxDrop) gets into it. Fill it (heightfield fillBasins, a brush), cut a ramp, or leave it on purpose" },
    graph: { columns: S.w * S.h, surfaces: S.nodes },
  };
}

/** save's advisory lists pits whose least climb out is at least this (map units): a worm's own jump clears less. */
export const ADVISORY_CLIMB = 1.5;

/** save's `pitsMinor`: the pits between a step and ADVISORY_CLIMB that a spawn's walk gets into, counted (a worm jumps
 * out of them; a walk test or a CPU worm can still sit in one), with the shore perches apart. Null when there is none. */
export function minorPits(store: EditorStore): { count: number; shore: number; deepest: number; examples: number[][]; note: string } | null {
  try {
    const r = checkPits(store, { units: "map" }) as { pits: { at: number[]; climbOut?: number; shore?: boolean; reachedFrom?: string[] }[] };
    const knots = markers(store).some((m) => m.kind === "spawn");
    const minor = r.pits.filter((p) => (p.climbOut ?? 0) < ADVISORY_CLIMB && (!knots || p.reachedFrom?.length));
    if (!minor.length) return null;
    return { count: minor.length, shore: minor.filter((p) => p.shore).length, deepest: Math.max(...minor.map((p) => p.climbOut ?? 0)), examples: minor.slice(0, 4).map((p) => p.at),
      note: `pits a step (0.5) to ${ADVISORY_CLIMB} map units deep that a spawn's walk gets into: a jump leaves them, a walk does not (check_pits lists them; shore: perches on a steep shore, whose way out is the sea)` };
  } catch { return null; }
}

/** save's advisory: the pits of the level as warning lines (at most `limit`), nothing when there is none or the level
 * is too large to read quickly. */
export function pitWarnings(store: EditorStore, limit = 6, onlyReached = true): string[] {
  try {
    const r = checkPits(store, { units: "map", minClimb: ADVISORY_CLIMB }) as { pits: { at: number[]; climbOut?: number; area: number; reachedFrom?: string[] }[]; more?: number };
    // with spawn knots, only the pits a worm's walk gets into (a sealed room nobody enters is no trap); without, all
    const knots = onlyReached && markers(store).some((m) => m.kind === "spawn");
    if (knots) r.pits = r.pits.filter((p) => p.reachedFrom?.length);
    const lines = r.pits.slice(0, limit).map((p) => `a pit at (${p.at[0]}, ${p.at[2]}), floor y ${p.at[1]}: ${p.area} map units squared, the least climb out is ${p.climbOut}` +
      (p.reachedFrom?.length ? `; a worm from ${p.reachedFrom.slice(0, 4).join(", ")} walks or drops into it` : "") + " (check_pits; heightfield fillBasins fills such hollows)");
    const rest = r.pits.length - lines.length + (knots ? 0 : r.more ?? 0);
    return rest > 0 ? [...lines, `${rest} more pit${rest === 1 ? "" : "s"}: check_pits lists them`] : lines;
  } catch {
    return [];
  }
}

// ------------------------------------------------------------------ check_reachability

interface FloodArgs {
  schedule?: WaterSchedule | "script"; levels?: { turn: number; level: number }[]; rounds?: { round: number; level: number }[]; start?: number; every?: number; firstTurn?: number; maxTurns?: number;
  teams?: number; wormsPerTeam?: number; margin?: number; minMoves?: number; turnOrder?: number[]; minOwnTurns?: number; minDryMargin?: number;
  capMargin?: number; escape?: boolean; solve?: { from: number; step: number; cap: number; rounds?: number };
}
/** The verdict's default margin over the water, map units: a worm is knocked about and the computer team's worms walk,
 * so ground just over the water is not dry (in the Caldera iteration-8 Test a worm drowned from ground 1.7 map units up). */
const DRY_MARGIN = 1.5;
/** capReport's default: spawns whose ground is within this of the water's highest level (map units) are listed. */
const CAP_MARGIN = 3;
interface TargetArg { x: number; z: number; radius?: number; name?: string; }
interface ReachArgs extends RegionArgs {
  from?: number[][]; target?: { x: number; z: number; radius?: number } | "nearest"; targets?: TargetArg[]; targetMode?: "nearest" | "each"; step?: number; maxStep?: number; maxSlope?: number; maxDrop?: number;
  maxGap?: number; headroom?: number; water?: boolean; render?: boolean; palette?: PaletteMode; slopeOver?: "tread" | "riser" | "segment" | "skin";
  walkSpeed?: number; turnTime?: number; flood?: FloodArgs; islets?: boolean;
  via?: ViaArgs; materialSlopes?: { materials: number[]; maxSlope: number }[];
  bodyWidth?: number; bodyHeight?: number; route?: boolean;
  traps?: "report" | "avoid"; trapArea?: number; centre?: boolean;
}

/** A closed area up to this size (map units squared) is a trap; larger is a part of the map (a walled court). */
export const TRAP_AREA = 400;

/** A route constraint: the ground "on the route" is where the top voxel's material is one of `materials` (when given)
 * and `mask` is above 0 (when given); `only` walks on it alone, `avoid` never on it; within `near` of a start or the
 * target the ground is always walkable (a spawn in a courtyard, the summit). */
interface ViaArgs { materials?: number[]; mask?: string; mode?: "only" | "avoid"; near?: number; }

/** The per-node route constraint and material slope caps, or nothing when neither is asked for. Map units in. */
function routeRules(S: Surfaces, a: ReachArgs, u: Units, starts: Vec3[], target: { x: number; z: number; r: number }, more: { x: number; z: number; r: number }[] = []):
  { allow?: Uint8Array; allowFor?: (start: Vec3) => Uint8Array; slopeCap?: Float32Array; info?: object } {
  const out: { allow?: Uint8Array; allowFor?: (start: Vec3) => Uint8Array; slopeCap?: Float32Array; info?: Record<string, unknown> } = {};
  if (a.materialSlopes?.length) {
    const cap = new Float32Array(S.nodes).fill(90), byMat = new Map<number, number>();
    a.materialSlopes.forEach((m, i) => {
      if (!m.materials.length) throw new ToolError(`materialSlopes[${i}]: give at least one material`);
      for (const k of m.materials) byMat.set(k, Math.min(byMat.get(k) ?? 90, m.maxSlope));
    });
    for (let n = 0; n < S.nodes; n++) cap[n] = byMat.get(S.material[n]) ?? 90;
    out.slopeCap = cap;
    out.info = { materialSlopes: Object.fromEntries([...byMat].map(([k, v]) => [k, v])),
      materialSlopesNote: "any climb onto ground whose top voxel is one of these materials steeper than its maxSlope is refused, small steps too (a scree or ash flank a worm slides down)" };
  }
  const v = a.via;
  if (v) {
    if (!v.materials?.length && !v.mask) throw new ToolError("via: give materials, a mask, or both");
    let fn: ((x: Record<string, number>) => number) | null = null;
    if (v.mask) {
      try {
        fn = compile(v.mask, ["h", "material"]) as unknown as (x: Record<string, number>) => number;
      } catch (e) {
        if (e instanceof ExprError) throw new ToolError(`via.mask: ${e.message}`);
        throw e;
      }
    }
    const mats = v.materials?.length ? new Set(v.materials) : null, mode = v.mode ?? "only", near = v.near === undefined ? 3 : inMap(v.near, u);
    const vars: Record<string, number> = { x: 0, z: 0, u: 0, v: 0, r: 0, theta: 0, W: 0, D: 0, R: 0, pi: Math.PI, e: Math.E, h: 0, material: 0 };
    const allow = new Uint8Array(S.nodes), base = new Uint8Array(S.nodes);
    let on = 0;
    for (let n = 0; n < S.nodes; n++) {
      const p = nodeAt(S, n);
      let inRoute = !mats || mats.has(S.material[n]);
      if (inRoute && fn) {
        vars.x = outUnit(p[0], u); vars.z = outUnit(p[2], u); vars.h = outUnit(p[1], u); vars.material = S.material[n];
        vars.r = Math.hypot(vars.x, vars.z); vars.theta = Math.atan2(vars.z, vars.x);
        inRoute = fn(vars) > 0;
      }
      if (inRoute) on++;
      base[n] = [target, ...more].some((t) => Math.hypot(t.x - p[0], t.z - p[2]) <= t.r + near) || (mode === "only" ? inRoute : !inRoute) ? 1 : 0;
      const free = starts.some((q) => Math.hypot(q[0] - p[0], q[2] - p[2]) <= near);
      allow[n] = free || base[n] ? 1 : 0;
    }
    out.allow = allow;
    // each start walks with its own free zone only: with every start's zone free, a zone round one start bridged a gap
    // off the route on another's walk, so a check from several starts passed where the single spawn failed (Caldera v2
    // round 2)
    out.allowFor = (q: Vec3) => {
      const own = base.slice();
      for (let n = 0; n < S.nodes; n++) if (!own[n]) { const p = nodeAt(S, n); if (Math.hypot(q[0] - p[0], q[2] - p[2]) <= near) own[n] = 1; }
      return own;
    };
    out.info = { ...(out.info ?? {}), via: { mode, ...(v.materials ? { materials: v.materials } : {}), ...(v.mask ? { mask: v.mask } : {}), near: r2(outUnit(near, u)), routeSurfaces: on, of: S.nodes,
      note: (mode === "only" ? "the walk may step only onto ground on the route (and anywhere within near of its own start or the target): reachable proves a route along it"
        : "the walk never steps onto ground on the route (except within near of its own start or the target): not reachable proves the route is the only way") +
        "; each start is walked on its own, with only its own start's near zone free, so another start's zone never bridges its walk" } };
  }
  return out;
}

/** A worm's walking speed on level ground, map units a second (measured in a Test on 2026-11-08: worms walked 55-58
 * world units a second over level stretches, 2.75-2.9 map), and the turn time the turn counts assume (the Quick Game's
 * 45 s): see WALK_NOTE. */
export const WALK_SPEED = 2.75, TURN_TIME = 45;
const WALK_NOTE = "turns = the walk over walkSpeed x turnTime per own turn, a worm walking the whole turn without stopping (the least turns; " +
  "jumps, aiming and the retreat time are not counted)";

const ROUTE_RGB: Rgb[] = [[255, 70, 70], [70, 150, 255], [255, 210, 40], [200, 90, 255], [60, 230, 120], [255, 140, 30], [40, 230, 230], [255, 110, 200]];

/** One start's routes for the picture: the walk (to the target, or to the closest point reached), the route with the
 * utility it needs, where that is used, and where the walk is stopped. Map units. */
interface Route { name: string; start: Vec3; walk: number[]; utility: number[]; usedAt: Vec3 | null; blocked: Vec3[]; }

async function drawRoutes(s: Session, gs: Grid[], r: Region, S: Surfaces, routes: Route[], target: Vec3, u: Units, palette?: PaletteMode) {
  const v = await topdownView(s, gs, r, { units: u, palette });
  const { img, px, pz } = v, w = Math.max(1, Math.min(3, Math.round(v.scale / 3)));
  const poly = (path: number[], c: Rgb, dash: number) => {
    for (let k = 1; k < path.length; k++) {
      const a = nodeAt(S, path[k - 1]), b = nodeAt(S, path[k]);
      img.line(px(a[0]), pz(a[2]), px(b[0]), pz(b[2]), c, w, dash);
    }
  };
  const ring = (x: number, z: number, rad: number, c: Rgb) => {
    for (let k = 0; k < 48; k++) {
      const t0 = (k / 48) * Math.PI * 2, t1 = ((k + 1) / 48) * Math.PI * 2;
      img.line(px(x) + Math.round(rad * Math.cos(t0)), pz(z) + Math.round(rad * Math.sin(t0)), px(x) + Math.round(rad * Math.cos(t1)), pz(z) + Math.round(rad * Math.sin(t1)), c, 2);
    }
  };
  const legend: object[] = [];
  routes.forEach((rt, i) => {
    const c = ROUTE_RGB[i % ROUTE_RGB.length];
    poly(rt.utility, c, 4);
    poly(rt.walk, c, 0);
    for (const b of rt.blocked) img.cross(px(b[0]), pz(b[2]), 4, c);
    if (rt.usedAt) ring(rt.usedAt[0], rt.usedAt[2], 5, c);
    img.marker(px(rt.start[0]), pz(rt.start[2]), 3, c);
    legend.push({ name: rt.name, colour: hex(c) });
  });
  ring(target[0], target[2], 8, [255, 255, 255]);
  return {
    image: img.png(),
    info: { width: img.w, height: img.h, pixelsPerCell: v.scale, cellSize: `${r2(outUnit(v.step, u))} ${u ?? "map"} units`, margin: MARGIN,
      reading: `pixel (px, py) is x ${r2(outUnit(v.f.x0, u))} + (px - ${MARGIN}) / ${v.scale} * ${r2(outUnit(v.step, u))}, and z likewise with py; x grows right, z grows down`,
      drawn: "per start (its colour): a square at the start, a solid line for the walk (to the target, or to the closest point reached), a dashed line for the route with the utility it needs, a ring where that utility is first used, an X where the walk is blocked; the white ring is the target",
      palette: v.pal.note, routes: legend },
  };
}

/** The teams a flood check assumes when the call gives none: with spawns.mode teams the teams that have knots (team t's
 * are WORM4t..4t+3), else 2 (the Quick Game's). */
function defaultTeams(store: EditorStore): number {
  if (store.scene.spawns.mode !== "teams") return 2;
  const ks = markers(store).filter((m) => m.kind === "spawn").map((m) => /^WORM(\d{1,2})$/.exec(m.name)).filter((m): m is RegExpExecArray => !!m).map((m) => Number(m[1]));
  return ks.length ? Math.max(...ks.map((k) => Math.floor(k / 4))) + 1 : 2;
}

/** The flood a check runs with: the water by game turn and when a worm walks. */
async function floodRules(s: Session, f: FloodArgs, u: Units, perTurn: number): Promise<{ rules: FloodRules; info: object; horizon: number; top: number }> {
  const store = s.store, own = waterMap(store);
  const start = f.start !== undefined ? inMap(f.start, u) : own;
  if (start === null) throw new ToolError("flood: the project keeps the level's own water height, which is not known here: pass flood.start (the water before the schedule)");
  if ([f.schedule, f.levels, f.rounds].filter((x) => x !== undefined).length !== 1) throw new ToolError("flood: give one of schedule (as wum.sim.waterSchedule's options, or \"script\" to read the project's script), levels ([{turn, level}]) or rounds ([{round, level}])");
  // rounds: wum.sim.round()'s rounds (sim.turnStarted's round), which go up once every team has had a turn: round r starts
  // at game turn (r - 1) x teams + 1 while every team is alive
  const teamsN = f.teams ?? defaultTeams(store);
  const byRound = f.rounds?.map((e) => ({ turn: (e.round - 1) * teamsN + 1, level: e.level }));
  // levels and start are the call's units (map by default), unlike a schedule's (world by default): a value over every
  // ground of the level by far is world units given as map, which drowns every spawn at turn 1 (Caldera, iteration 6)
  if (u !== "world") {
    let ground = -Infinity;
    for (const g of grids(store)) ground = Math.max(ground, g.bounds.max[1]);
    const over = [...(f.start !== undefined ? [f.start] : []), ...(f.levels ?? byRound ?? []).map((e) => e.level)].filter((v) => Number.isFinite(ground) && v > ground + 40);
    if (over.length)
      throw new ToolError(`flood: ${over.length > 1 ? "levels" : "a level"} of ${over.slice(0, 3).join(", ")} map units is far over the level's highest ground (${r2(ground)} map): levels and start are in the call's units, map unless units: "world" (a schedule's are world unless its units say map); pass units: "world" or divide by 20`);
  }
  let schedule: WaterSchedule | undefined, from = "the call", sim: ScriptWater | null = null;
  if (f.schedule === "script") {
    sim = await scriptWater(s, start, f.maxTurns ?? 200, teamsN, true).catch((e: unknown) => {
      if (e instanceof ToolError) throw e;
      throw new ToolError(`flood: could not read or run the project's script: ${e instanceof Error ? e.message : String(e)}`);
    });
    if (!sim) throw new ToolError("flood: the project's script sets no water (no wum.sim.waterSchedule, no Water.Level write): pass schedule or levels");
    from = sim.from;
    schedule = sim.schedule;
  } else if (f.schedule) {
    if (typeof f.schedule !== "object" || Array.isArray(f.schedule)) throw new ToolError("flood.schedule: an object of wum.sim.waterSchedule's options, or \"script\"");
    for (const [k, v] of Object.entries(f.schedule)) {
      if (!["startTurn", "every", "step", "cap", "from", "units"].includes(k)) throw new ToolError(`flood.schedule.${k}: the options are startTurn, every, step, cap, from and units`);
      if (k === "units" ? v !== "map" && v !== "world" : typeof v !== "number" || !Number.isFinite(v)) throw new ToolError(`flood.schedule.${k}: ${k === "units" ? "map or world" : "a number"}`);
    }
    if (f.schedule.step === undefined || f.schedule.cap === undefined) throw new ToolError("flood.schedule: step and cap are required (as for wum.sim.waterSchedule)");
    schedule = f.schedule;
  }
  const levels = (f.levels ?? byRound)?.map((e) => ({ turn: e.turn, level: inMap(e.level, u) }));
  const waterAt = sim ? sim.waterAt : waterByTurn(start, { schedule, levels });
  const scriptInfo = sim ? { ...(sim.schedules ? { scriptSchedules: sim.schedules } : {}), ...(sim.errors ? { scriptErrors: sim.errors } : {}), ...(sim.warnings.length ? { scriptWarnings: sim.warnings } : {}) } : {};
  const every = f.every ?? 2, firstTurn = f.firstTurn ?? 1, horizon = f.maxTurns ?? 200;
  const rules: FloodRules = { waterAt, perTurn, firstTurn, every };
  const sample = [1, 2, 3, 5, 10, 20, 50].filter((t) => t <= horizon).map((t) => ({ turn: t, water: r2(outUnit(waterAt(t), u)), map: r2(waterAt(t)), world: r2(waterAt(t) * WORLD_PER_MAP) }));
  let top = start;
  for (let t = 1; t <= horizon; t++) top = Math.max(top, waterAt(t));
  return { rules, horizon, top, info: {
    from, start: r2(outUnit(start, u)), ...(schedule ? { schedule, scheduleUnits: `${schedule.units === "map" ? "map" : "world"} (wum.sim.waterSchedule's own); the answer's other lengths are ${u ?? "map"} units, and water levels are given in both` }
      : sim ? {} : { levels: f.levels ?? byRound, levelsUnits: `${u ?? "map"} (the call's units)`,
        ...(byRound ? { rounds: f.rounds, roundTurns: `round r from game turn (r - 1) x ${teamsN} + 1 (teams ${teamsN}: wum.sim.round goes up once every team has had a turn; a team wiped out makes the rounds shorter)` } : {}) }), ...scriptInfo,
    every, firstTurn, maxTurns: horizon, perOwnTurn: r2(outUnit(perTurn, u)), waterByTurn: sample, highestWater: { map: r2(top), world: r2(top * WORLD_PER_MAP) },
    turnIndex: "game turns count from 1: game turn n is the match's n-th turn start, wum.sim.turnStarted's turn n, game_state's turn n and a waterSchedule's startTurn n (its step lands at that turn's start)",
    note: `floodsAtTurn and floods.turn are game turns (each team's turn counts one). escapes walks each start's worm perOwnTurn in each of its turns, the first in game turn ${firstTurn}, then every ${every} turns (its team picking it every time: the best case). ` +
      "moves (spawn knots) counts its own moves instead, in the engine's rotation (the teams alternate from team 0, each moves its living worms in turn, a drowned worm is skipped so its team's others move sooner; or turnOrder as given): ownTurns gives the water at each of its first own turns, and escapesOnOwnMoves walks it on those. " +
      "A place counts only while it is dry in the turn the worm gets there",
  } };
}

/** A spawn knot's worm in the rotation (lib/turns.ts): its team and index, and the game turns it moves on. */
interface WormMoves { team: number; worm: number; turns: number[]; every: number; teams: number; }

/** The worm's way off its spawn under the rising sea, own turn by own turn while its spawn is still dry at the start of
 * the turn: the walk (over the ground dry at that turn's start) to the nearest floor more than `margin` over the sea of
 * the NEXT round (the water the worm must be clear of when its team's next turn comes round), its length, the own turns
 * and seconds it takes, and whether it fits in that one turn. The latest legal round is the last own turn's round whose
 * walk fits: a schedule may flood the spawn's ground from the round after it. Rounds count as wum.sim.round does: round r
 * starts at game turn (r - 1) x teams + 1. */
function escapeRows(S: Surfaces, n0: number, o: ReachOptions, f: FloodRules, mv: WormMoves, margin: number, walkSpeed: number, out: (p: Vec3) => number[], u: Units) {
  const roundOf = (t: number) => Math.ceil(t / mv.teams), roundStart = (r: number) => (r - 1) * mv.teams + 1;
  const rows: { own: number; gameTurn: number; round: number; water: number; nextRoundWater: number; floor: number[] | null; floorY?: number; walk?: number;
    ownTurnsToWalk?: number; seconds?: number; inOneTurn: boolean }[] = [];
  for (let k = 0; k < Math.min(mv.turns.length, 8); k++) {
    const g = mv.turns[k], w = f.waterAt(g);
    if (S.y[n0] - w < margin - 1e-9) break;                 // the spawn is no longer dry when this turn starts
    const r = roundOf(g), next = f.waterAt(roundStart(r + 1));
    const floor = new Uint8Array(S.nodes);
    let any = false;
    for (let n = 0; n < S.nodes; n++) if (S.y[n] > next + margin) { floor[n] = 1; any = true; }
    const q = any ? search(S, n0, { ...o, water: Math.max(o.water ?? -Infinity, w), flood: undefined }, floor) : null;
    let hit = -1;
    if (q) for (let n = 0; n < S.nodes; n++) if (q.reached[n] && floor[n] && (hit < 0 || q.dist[n] < q.dist[hit])) hit = n;
    const d = hit >= 0 ? q!.dist[hit] : Infinity;
    rows.push({ own: k + 1, gameTurn: g, round: r, water: r2(outUnit(w, u)), nextRoundWater: r2(outUnit(next, u)), floor: hit >= 0 ? out(nodeAt(S, hit)) : null,
      ...(hit >= 0 ? { floorY: r2(outUnit(S.y[hit], u)), walk: r2(outUnit(d, u)), ownTurnsToWalk: Math.max(1, Math.ceil(d / f.perTurn - 1e-9)), seconds: Math.round((d / walkSpeed) * 10) / 10 } : {}),
      inOneTurn: d <= f.perTurn + 1e-9 });
  }
  const legal = [...rows].reverse().find((x) => x.inOneTurn);
  return { latestLegalRound: legal ? legal.round : null, ...(legal ? { latestLegalOwnTurn: legal.own, latestLegalGameTurn: legal.gameTurn } : {}),
    perOwnTurn: r2(outUnit(f.perTurn, u)), rows,
    rule: "own turns while the spawn is dry (minDryMargin) at the turn's start: the walk over the ground dry then to the nearest floor minDryMargin over the next round's water; latestLegalRound is the last such turn's round whose walk fits in the one turn (perOwnTurn): the spawn's ground may go under from the round after it" };
}

/** One start under the flood: when its ground goes under, and whether a walk gets it to the target dry in time. */
function floodFor(S: Surfaces, n0: number, goal: Uint8Array, o: ReachOptions, f: { rules: FloodRules; horizon: number }, out: (p: Vec3) => number[], u: Units,
  mv: WormMoves | null, need: { ownTurns: number; margin: number }, walkSpeed?: number) {
  let floods: number | null = null;
  for (let t = 1; t <= f.horizon; t++) if (S.y[n0] <= f.rules.waterAt(t)) { floods = t; break; }
  const both = (v: number) => ({ map: r2(v), world: r2(v * WORLD_PER_MAP) });
  const extra = {
    ground: both(S.y[n0]),
    ...(floods !== null ? { floods: { turn: floods, water: both(f.rules.waterAt(floods)), ground: both(S.y[n0]) } } : {}),
    ...(mv ? { moves: ownMoves(S, n0, goal, o, f.rules, mv, floods, need) } : {}),
    ...(mv && walkSpeed ? { escape: escapeRows(S, n0, o, { ...f.rules, firstTurn: mv.turns[0] ?? 1, every: mv.every, turns: mv.turns }, mv, need.margin, walkSpeed, out, u) } : {}),
  };
  return { ...floodWalk(S, n0, goal, o, f, out, u, floods), ...extra };
}

/** The worm's own moves before its ground floods, the water at the start of each of its first own turns (at least 2,
 * `need.ownTurns`) and whether its ground stays `need.margin` over it there, and whether a walk on its own moves alone
 * gets it to the target dry. */
function ownMoves(S: Surfaces, n0: number, goal: Uint8Array, o: ReachOptions, f: FloodRules, mv: WormMoves, floods: number | null, need: { ownTurns: number; margin: number }) {
  const rules: FloodRules = { ...f, firstTurn: mv.turns[0] ?? 1, every: mv.every, turns: mv.turns };
  const own = floods === null ? null : mv.turns.filter((t) => t < floods).length;
  const teamMoves = floods === null ? null : Math.max(0, Math.ceil((floods - (1 + mv.team)) / mv.teams));
  const both = (v: number) => ({ map: r2(v), world: r2(v * WORLD_PER_MAP) });
  const rows = mv.turns.length ? Array.from({ length: Math.max(2, need.ownTurns) }, (_, k) => {
    const t = ownTurn(rules, k), w = f.waterAt(t), clear = S.y[n0] - w;
    return { own: k + 1, gameTurn: t, water: both(w), clearance: both(clear), ok: clear > 0 && clear >= need.margin - 1e-9 };
  }) : [];
  let escapes = false, arrives: number | undefined;
  if (mv.turns.length && S.y[n0] > rules.waterAt(mv.turns[0])) {
    const q = search(S, n0, { ...o, flood: rules });
    let hit = -1;
    for (let n = 0; n < S.nodes; n++) if (q.reached[n] && goal[n] && (hit < 0 || q.dist[n] < q.dist[hit])) hit = n;
    if (hit >= 0) { escapes = true; arrives = turnAt(rules, q.dist[hit]); }
  }
  return { team: mv.team, worm: mv.worm, firstMove: mv.turns[0] ?? null, secondMove: mv.turns[1] ?? null, every: mv.every, turns: mv.turns.slice(0, 6),
    ...(own !== null ? { ownMovesBeforeFlood: own, teamMovesBeforeFlood: teamMoves } : {}),
    ownTurns: rows.length ? rows : "it gets no turn in the turns checked (maxTurns)",
    escapesOnOwnMoves: escapes, ...(arrives !== undefined ? { arrivesTurn: arrives } : {}) };
}

function floodWalk(S: Surfaces, n0: number, goal: Uint8Array, o: ReachOptions, f: { rules: FloodRules; horizon: number }, out: (p: Vec3) => number[], u: Units, floods: number | null) {
  const startDry = S.y[n0] > f.rules.waterAt(f.rules.firstTurn);
  if (!startDry) return { floodsAtTurn: floods, escapes: false, why: `its ground is under the water by its first turn (${f.rules.firstTurn})` };
  const q = search(S, n0, { ...o, flood: f.rules });
  let hit = -1;
  for (let n = 0; n < S.nodes; n++) if (q.reached[n] && goal[n] && (hit < 0 || q.dist[n] < q.dist[hit])) hit = n;
  // its own turns that start before the water reaches its ground
  const ownLeft = floods === null ? null : Math.max(0, Math.ceil((floods - f.rules.firstTurn) / f.rules.every));
  if (hit >= 0) {
    const own = Math.max(1, Math.ceil(q.dist[hit] / f.rules.perTurn - 1e-9));
    return { floodsAtTurn: floods, escapes: true, ownTurns: own, arrivesTurn: turnAt(f.rules, q.dist[hit]), ...(ownLeft !== null ? { ownTurnsBeforeItFloods: ownLeft } : {}),
      walk: r2(outUnit(q.dist[hit], u)) };
  }
  // the dry ground reached that is highest: where the worm can wait longest
  let best = n0;
  for (let n = 0; n < S.nodes; n++) if (q.reached[n] && S.y[n] > S.y[best]) best = n;
  let safeUntil: number | null = null;
  for (let t = 1; t <= f.horizon; t++) if (S.y[best] <= f.rules.waterAt(t)) { safeUntil = t; break; }
  return { floodsAtTurn: floods, escapes: false, ...(ownLeft !== null ? { ownTurnsBeforeItFloods: ownLeft } : {}),
    why: "no walk reaches the target before the water covers the way (or the walk alone does not get there)",
    highestDry: { at: out(nodeAt(S, best)), floodsAtTurn: safeUntil } };
}

/** The pieces of terrain that are not the main landmass: debris under `small` map units cubed, offshore chunks, specks. */
function isletSummary(gs: Grid[], r: Region, step: number, water: number | null, u: Units, small = 50, limit = 20) {
  const ps = pieces(gs, r, step);
  if (!ps.length) return { pieces: 0 };
  const main = ps[0], rest = ps.slice(1);
  const box = (p: { min: number[]; max: number[] }) => ({ min: p.min.map((v) => r2(outUnit(v, u))), max: p.max.map((v) => r2(outUnit(v, u))) });
  return {
    pieces: ps.length, main: { volume: r2(main.volume), columns: main.columns, ...box(main) },
    detached: rest.length, small: rest.filter((p) => p.volume < small).length, smallBelow: small,
    list: [...rest].sort((a, b) => a.volume - b.volume).slice(0, limit).map((p) => ({
      volume: r2(p.volume), columns: p.columns, ...box(p), top: r2(outUnit(p.top, u)), ...(water !== null && p.top <= water ? { underWater: true } : {}),
      ...(p.volume < small ? { debris: true } : {}), frames: p.frames.slice(0, 4) })),
    note: "volume is map units cubed (voxels at scale 1); a piece is solid ground joined side by side (not by a corner only) to nothing of the main landmass; the smallest are listed first: carve them (fill_box_raw state empty, or clear_base_terrain with a box) or join them",
  };
}

interface OwnTurnRow { own: number; gameTurn: number; water: { map: number; world: number }; clearance: { map: number; world: number }; ok: boolean; }
interface FloodSpawn { name: string; why?: string; flood?: { floodsAtTurn: number | null; ground?: { map: number; world: number };
  moves?: { ownMovesBeforeFlood?: number; firstMove: number | null; ownTurns?: OwnTurnRow[] | string } } }

/** The flood's hard warnings: the water's top reaching a spawn's ground (within `margin`), and a spawn that floods before
 * its worm's 2nd move (it cannot leave in time), or before its `minMoves`-th (default 3). */
function floodChecks(spawns: FloodSpawn[], top: number, f: FloodArgs, u: Units): string[] {
  const out: string[] = [];
  const margin = f.margin === undefined ? 1 : inMap(f.margin, u), minMoves = f.minMoves ?? 3;
  const both = (v: number) => `${r2(v)} map (${r2(v * WORLD_PER_MAP)} world)`;
  for (const sp of spawns) {
    const g = sp.flood?.ground?.map;
    if (g === undefined) continue;
    if (top >= g - margin) out.push(`${sp.name}: the water's top ${both(top)} reaches ${top >= g ? "over" : "within " + both(margin) + " of"} the ground it stands on (${both(g)}): it drowns there; keep the cap under ${both(g - margin)} or move the spawn up`);
    const mv = sp.flood?.moves, own = mv?.ownMovesBeforeFlood;
    if (own === undefined) continue;
    if (own < 2) out.push(`${sp.name}: its ground floods in game turn ${sp.flood!.floodsAtTurn}, before its worm's 2nd move (its first is game turn ${mv!.firstMove}): ${own} move${own === 1 ? "" : "s"} to leave`);
    else if (own < minMoves) out.push(`${sp.name}: its ground floods in game turn ${sp.flood!.floodsAtTurn}, before its worm's move ${minMoves}: only ${own} moves to leave`);
  }
  return out;
}

/** The spawns against the water's highest level: each spawn's ground over it (map and world), nearest first, and the
 * ones within capMargin (default CAP_MARGIN map units) of it, which knock-back or a walk puts in the water. */
function capReport(spawns: FloodSpawn[], top: number, f: FloodArgs, u: Units) {
  const m = f.capMargin === undefined ? CAP_MARGIN : inMap(f.capMargin, u);
  const rows = spawns.filter((sp) => sp.flood?.ground?.map !== undefined).map((sp) => {
    const over = sp.flood!.ground!.map - top;
    return { name: sp.name, overCap: { map: r2(over), world: r2(over * WORLD_PER_MAP) }, within: over <= m + 1e-9 };
  }).sort((a, b) => a.overCap.map - b.overCap.map);
  const within = rows.filter((r) => r.within).map((r) => r.name);
  return { cap: { map: r2(top), world: r2(top * WORLD_PER_MAP) }, capMargin: r2(outUnit(m, u)), within, spawns: rows,
    note: "each spawn's ground over the water's highest level (the cap); within: at most capMargin over it, where knock-back, a slide or the computer team's walking puts a worm in the water before the verdict's turns are over" };
}

/** The flood's verdict: every spawn knot's ground must stay more than minDryMargin over the water (over it, with 0) at
 * the start of each of its worm's first minOwnTurns own turns (default 2: in its 2nd it can still move away), in the
 * rotation modelled. A spawn that fails is named with its own turn, the game turn and the water. */
function floodVerdict(spawns: FloodSpawn[], f: FloodArgs, u: Units, played: (name: string) => boolean) {
  const need = f.minOwnTurns ?? 2, margin = f.minDryMargin === undefined ? DRY_MARGIN : inMap(f.minDryMargin, u);
  const failures: string[] = [];
  let checked = 0;
  for (const sp of spawns) {
    if (!sp.flood) {
      // a start with no ground (or under the water) fails, unless it is a knot no worm of the match stands on
      if (sp.why && played(sp.name)) { checked++; failures.push(`${sp.name}: ${sp.why}`); }
      continue;
    }
    const rows = sp.flood.moves?.ownTurns;
    if (rows === undefined) continue;
    checked++;
    if (typeof rows === "string") { failures.push(`${sp.name}: ${rows}`); continue; }
    const bad = rows.slice(0, need).find((r) => !r.ok);
    if (bad) failures.push(`${sp.name}: ${bad.clearance.map <= 0 ? `${r2(outUnit(-bad.clearance.map, u))} under the water` : `only ${r2(outUnit(bad.clearance.map, u))} over the water (minDryMargin ${r2(outUnit(margin, u))})`} at its own turn ${bad.own} (game turn ${bad.gameTurn}: water ${bad.water.map} map, ${bad.water.world} world)`);
  }
  return { pass: failures.length === 0, checked, minOwnTurns: need, minDryMargin: r2(outUnit(margin, u)), ...(failures.length ? { failures } : {}),
    rule: `each spawn knot's ground stays more than minDryMargin over the water at the start of each of its worm's first ${need} own turns, in the engine's rotation (or turnOrder); a spawn with no ground under it fails` };
}

/** flood.solve: the fastest per-round sea that keeps every played spawn's ground more than minDryMargin over the water
 * through the round of its worm's minOwnTurns-th own turn (in the rotation modelled): from round `from` it rises by at
 * most `step` a round up to `cap`, and in each round it is held under the lowest ground of the spawns that still need it
 * dry. Non-decreasing (the set of spawns holding it only shrinks). Answers the levels by round, ready for rounds, and
 * which spawn holds each held round. Call units; map by default. */
function solveSchedule(sv: { from: number; step: number; cap: number; rounds?: number }, spawns: { name: string; ground: number | null; mv: WormMoves | null }[],
  start: number, teams: number, need: { ownTurns: number; margin: number }, u: Units) {
  if (!(Number.isInteger(sv.from) && sv.from >= 1)) throw new ToolError("flood.solve.from: the first round the water rises, a whole number of 1 or more");
  if (!(sv.step > 0)) throw new ToolError("flood.solve.step: the most the water rises in a round, above 0");
  const step = inMap(sv.step, u), cap = inMap(sv.cap, u), roundOf = (t: number) => Math.ceil(t / teams);
  if (!(cap > start)) throw new ToolError(`flood.solve.cap (${sv.cap}) is not over the water at the start (${r2(outUnit(start, u))})`);
  // each played spawn's hold: dry by the margin through the round of its worm's need.ownTurns-th own turn
  const holds = spawns.flatMap((sp) => {
    if (sp.ground === null || !sp.mv || !sp.mv.turns.length) return [];
    const t = sp.mv.turns[Math.min(need.ownTurns, sp.mv.turns.length) - 1];
    return [{ name: sp.name, under: sp.ground - need.margin, through: roundOf(t), ownTurn: Math.min(need.ownTurns, sp.mv.turns.length) }];
  });
  if (!holds.length) throw new ToolError("flood.solve needs the spawn knots' worms in the rotation (no from points, teams x wormsPerTeam covering them)");
  const bad = holds.filter((h) => h.under <= start);
  const last = Math.max(sv.rounds ?? 0, ...holds.map((h) => h.through + 1));
  const levels: { round: number; level: number; heldBy?: string }[] = [];
  let level = start;
  for (let r = 1; r <= Math.min(last + Math.ceil((cap - start) / step) + 1, 500); r++) {
    let want = r < sv.from ? start : Math.min(cap, level + step), heldBy: string | undefined;
    for (const h of holds) if (h.through >= r && h.under < want) { want = h.under; heldBy = h.name; }
    level = Math.max(level, want);
    levels.push({ round: r, level: r2(outUnit(level, u)), ...(heldBy ? { heldBy } : {}) });
    if (r >= last && level >= cap - 1e-9) break;
  }
  const capRound = levels.find((x) => inMap(x.level, u) >= cap - 1e-9)?.round ?? null;
  return { from: sv.from, step: sv.step, cap: sv.cap, start: r2(outUnit(start, u)), levels, rounds: levels.map((x) => ({ round: x.round, level: x.level })),
    reachesCapInRound: capRound,
    holds: holds.map((h) => ({ spawn: h.name, dryThroughRound: h.through, ownTurn: h.ownTurn, groundLessMargin: r2(outUnit(h.under, u)) })),
    ...(bad.length ? { warnings: bad.map((h) => `${h.name}: its ground is within minDryMargin of the water before the sea rises at all (${r2(outUnit(h.under + need.margin, u))}): move the spawn up`) } : {}),
    note: `levels by wum.sim.round (round r from game turn (r - 1) x ${teams} + 1), in the call's units: give them back as rounds to check this schedule; heldBy names the spawn that keeps a round's sea down (its worm must still stand there dry until its own turn ${need.ownTurns})` };
}

export async function checkReachability(s: Session, a: ReachArgs) {
  const store = s.store, gs = grids(store), u = a.units;
  const L = (v: number | undefined, d: number) => (v === undefined ? d : inMap(v, u));
  const r = region(gs, a);
  const step = L(a.step, 1);
  const cols = Math.ceil((r.x1 - r.x0) / step) * Math.ceil((r.z1 - r.z0) / step);
  if (cols > 1_000_000) throw new ToolError(`${cols} columns is too many (at most 1000000): use a larger step or a smaller region`);
  const water = a.water === false ? null : waterMap(store);
  const o: ReachOptions = { step, maxStep: L(a.maxStep, 0.5), maxSlope: a.maxSlope ?? 45, maxDrop: L(a.maxDrop, 8), maxGap: L(a.maxGap, 0), headroom: L(a.headroom, 1.5), water,
    slopeOver: a.slopeOver ?? "tread", ...(a.bodyWidth ? { bodyWidth: L(a.bodyWidth, 0) } : {}), ...(a.bodyHeight ? { bodyHeight: L(a.bodyHeight, 1.5) } : {}) };
  const perTurn = L(a.walkSpeed, WALK_SPEED) * (a.turnTime ?? TURN_TIME);
  const flood = a.flood ? await floodRules(s, a.flood, u, perTurn) : null;
  const S = surfaces(gs, r, step, o.headroom);
  if (!S.nodes) throw new ToolError("no ground in the region");
  const out = (p: Vec3) => p.map((v) => r2(outUnit(v, u)));
  // the target: the highest ground (in the circle, when one is given) and every surface within 1.5 of that height there
  // several targets (targets, or target "nearest" with them): the goal is any of them, each start answering the one its
  // walk reaches first; the first is the target of the picture and of the flood's summary
  if (a.target !== undefined && a.target !== "nearest" && (typeof a.target !== "object" || !Number.isFinite(a.target.x) || !Number.isFinite(a.target.z))) throw new ToolError("target: {x, z, radius?} or \"nearest\"");
  if (a.target === "nearest" && !a.targets?.length) throw new ToolError("target \"nearest\" picks the nearest of `targets`: give targets");
  const single = a.target && a.target !== "nearest" ? a.target : undefined;
  if (single && a.targets?.length) throw new ToolError("give target or targets, not both (target \"nearest\" goes with targets)");
  const list: TargetArg[] | null = a.targets?.length ? a.targets : null;
  const inCircleR = (n: number, x: number, z: number, rad: number) => { const p = nodeAt(S, n); return Math.hypot(p[0] - x, p[2] - z) <= rad; };
  const goalOf = (t: { x: number; z: number; r: number } | null, what: string) => {
    let x = 0, z = 0, hi = -Infinity;
    if (t) {
      x = t.x; z = t.z;
      for (let n = 0; n < S.nodes; n++) if (S.y[n] > hi && inCircleR(n, x, z, t.r)) hi = S.y[n];
      if (hi === -Infinity) throw new ToolError(`no ground within ${what}'s radius`);
    } else {
      let best = 0;
      for (let n = 1; n < S.nodes; n++) if (S.y[n] > S.y[best]) best = n;
      [x, hi, z] = nodeAt(S, best);
    }
    const g = new Uint8Array(S.nodes);
    let count = 0;
    for (let n = 0; n < S.nodes; n++) if (S.y[n] >= hi - 1.5 && inCircleR(n, x, z, t ? t.r : 3) && (water === null || S.y[n] > water)) { g[n] = 1; count++; }
    if (!count) throw new ToolError(`${what} is under the water`);
    return { x, z, top: hi, r: t ? t.r : 3, g, count };
  };
  const tgs = list ? list.map((t, i) => ({ name: t.name ?? `targets[${i}]`, ...goalOf({ x: inMap(t.x, u), z: inMap(t.z, u), r: L(t.radius, 3) }, t.name ?? `targets[${i}]`) }))
    : [{ name: "target", ...goalOf(single ? { x: inMap(single.x, u), z: inMap(single.z, u), r: L(single.radius, 3) } : null, "the target") }];
  const tr = tgs[0].r, tx = tgs[0].x, tz = tgs[0].z, top = tgs[0].top;
  const goal = new Uint8Array(S.nodes), goalOwner = new Int16Array(S.nodes).fill(-1);
  let goals = 0;
  tgs.forEach((t, i) => { for (let n = 0; n < S.nodes; n++) if (t.g[n] && !goal[n]) { goal[n] = 1; goalOwner[n] = i; goals++; } });
  // the starts: the given points, else the spawn knots
  const starts: { name: string; at: Vec3 }[] = a.from
    ? a.from.map((p, i) => {
      if (p.length !== 3 || !p.every(Number.isFinite)) throw new ToolError(`from[${i}]: [x, y, z]`);
      return { name: `from[${i}]`, at: [inMap(p[0], u), inMap(p[1], u), inMap(p[2], u)] as Vec3 };
    })
    : markers(store).filter((m) => m.kind === "spawn").map((m) => ({ name: m.name, at: m.pos }));
  if (!starts.length) throw new ToolError("the level has no spawn knots: pass from");
  const rr = routeRules(S, a, u, starts.map((st) => st.at), { x: tx, z: tz, r: tr }, tgs.slice(1));
  // spawns.mode teams: team t's knots are WORM4t..4t+3 (place_spawn_knots), so the teams default to the teams with knots
  // and the worms a team to its knots (4); the match's own worms per team are the test's (wormsPerTeam)
  const teamKnots = !a.from && store.scene.spawns.mode === "teams";
  const teamsN = a.flood?.teams ?? (teamKnots ? defaultTeams(store) : 2);
  const perTeam = a.flood?.wormsPerTeam ?? (teamKnots ? 4 : Math.max(1, Math.ceil(starts.length / teamsN)));
  if (rr.allow) o.allow = rr.allow;
  if (rr.slopeCap) o.slopeCap = rr.slopeCap;
  // traps (lib/pits): pits a worm walks into and not out of, under the same rules with every drop allowed; reported on
  // the routes that cross one (report) or kept off the routes (avoid: the start's own and the targets' stay walkable)
  if (a.traps !== undefined && a.traps !== "report" && a.traps !== "avoid") throw new ToolError("traps: \"report\" or \"avoid\"");
  if (a.trapArea !== undefined && !(a.trapArea > 0)) throw new ToolError("trapArea is an area over 0");
  const tp = a.traps ? findTraps(S, o, { maxArea: a.trapArea === undefined ? TRAP_AREA : a.trapArea / (u === "world" ? WORLD_PER_MAP * WORLD_PER_MAP : 1), minClimb: o.maxStep + 0.01 }) : null;
  const pits = tp ? tp.traps.map((t, i) => ({ i, t })).filter((x) => x.t.kind === "pit") : [];
  const trapOut = (t: Trap) => ({ at: out(t.at), floorY: r2(outUnit(t.floor, u)), climbOut: r2(outUnit(t.climbOut!, u)), rimAt: out(t.exitAt!), area: r2(t.area * (u === "world" ? WORLD_PER_MAP * WORLD_PER_MAP : 1)), columns: t.nodes.length });
  const crossed = (path: number[]) => {
    if (!tp) return [] as number[];
    const ids = new Set<number>();
    for (const n of path) { const id = tp.trapOf[n]; if (id >= 0 && tp.traps[id].kind === "pit") ids.add(id); }
    return [...ids];
  };
  const allow0 = o.allow;
  /** `allow` with the pits' nodes taken out, but for the pits of `keep` (nodes: the start, the goals). */
  const offTraps = (allow: Uint8Array | undefined, keep: number[]) => {
    if (!tp || a.traps !== "avoid" || !pits.length) return allow;
    const kept = new Set(keep.map((n) => tp.trapOf[n]).filter((id) => id >= 0));
    const m = allow ? Uint8Array.from(allow) : new Uint8Array(S.nodes).fill(1);
    for (const { i, t } of pits) if (!kept.has(i)) for (const n of t.nodes) m[n] = 0;
    return m;
  };
  // openings narrower than twice a worm's width, and the route's points through the middle of each gap (centre)
  const NARROW = 2 * (o.bodyWidth || WORM_WIDTH);
  const pointsOf = (path: number[]) => (a.centre ? centredPath(S, path, o, NARROW).points : path.map((n) => nodeAt(S, n)));
  const statsOut = (path: number[]) => {
    const st = pathStats(S, path, o);
    const ops = centredPath(S, path, o, NARROW).openings, tc = crossed(path);
    return { length: r2(outUnit(st.length, u)), maxSlope: Math.round(st.maxSlope * 10) / 10, maxStairSlope: Math.round(st.maxStairSlope! * 10) / 10,
      maxStepUp: r2(outUnit(st.maxStepUp, u)), maxDrop: r2(outUnit(st.maxDrop, u)), jumps: st.jumps,
      // the narrowest gap walked through (spanAcross: the free width across the move at body height), null when the
      // route is open all the way (gaps of OPEN_SPAN or more)
      narrowest: st.narrowest ? { width: r2(outUnit(st.narrowest.width, u)), at: out(nodeAt(S, st.narrowest.node)) } : null,
      // openings under twice a worm's width on the route (walls both sides): the gap's width and its middle
      ...(ops.length ? { narrowOpenings: ops.slice(0, 12).map((op) => ({ width: r2(outUnit(op.width, u)), centre: out(op.centre) })) } : {}),
      ...(tc.length ? { crossesPits: tc.map((id) => trapOut(tp!.traps[id])) } : {}) };
  };
  // the whole route, column by column (game_walk's `path`): at most 2000 points
  const routeOut = (path: number[]) => (a.route ? { route: pointsOf(path).slice(0, 2000).map((p) => out(p)) } : {});
  // the least own turns a walk of `d` (horizontal, map units) takes, and the game turn it ends in from the first own turn
  const turnsFor = (d: number) => {
    const own = Math.max(1, Math.ceil(d / perTurn - 1e-9));
    return { ownTurns: own, ...(flood ? { arrivesTurn: turnAt(flood.rules, d) } : {}) };
  };
  const thin = (path: number[]) => { const every = Math.max(1, Math.ceil(path.length / 12)); return pointsOf(path).filter((_, i) => i % every === 0 || i === path.length - 1).map((p) => out(p)); };
  const routes: Route[] = [];
  // the worm rotation (lib/turns.ts) for the spawn knots: a worm whose ground is under the water at a turn start is dead
  // from then on, so its team's others move sooner
  const stand = starts.map((st) => standing(S, st.at, o, gs));
  // a knot's worm: its slot in the match (WORMn as game_state names the worms); a teams knot WORMk is team floor(k / 4)'s
  // worm k % 4, which is slot team x wormsPerTeam + k % 4, and not in the match past wormsPerTeam
  const knotOf = (name: string) => {
    const m = /^WORM(\d{1,2})$/.exec(name);
    if (!m || Number(m[1]) > 15) return null;
    const k = Number(m[1]);
    if (!teamKnots) return k;
    const team = Math.floor(k / 4), place = k % 4;
    return team < teamsN && place < perTeam ? team * perTeam + place : -1;
  };
  let rot: ReturnType<typeof rotation> | null = null;
  if (flood && !a.from) {
    const order = a.flood?.turnOrder;
    if (order?.some((w) => !Number.isInteger(w) || w < 0 || w > 15)) throw new ToolError("turnOrder: worm numbers 0-15 (WORMn, the worms' slots as game_state names them), in the order the game moved them from game turn 1");
    const ground = new Map<number, number>();
    starts.forEach((st, i) => { const w = knotOf(st.name); if (w !== null && w >= 0 && stand[i] >= 0) ground.set(w, S.y[stand[i]]); });
    const drownsAt = (w: number) => {
      const g = ground.get(w);
      if (g === undefined) return 1;
      for (let t = 1; t <= flood.horizon; t++) if (g <= flood.rules.waterAt(t)) return t;
      return null;
    };
    // the match has teams x wormsPerTeam worms: knots past them are not played
    rot = rotation({ worms: starts.map((st) => knotOf(st.name)).filter((w): w is number => w !== null && w >= 0 && w < teamsN * perTeam).sort((x, y) => x - y), teams: teamsN, perTeam,
      horizon: flood.horizon, order, drownsAt });
  }
  const movesOf = (name: string): WormMoves | null => {
    const w = knotOf(name);
    // a knot whose worm is not in the match (past teams x wormsPerTeam, or not in turnOrder) has no moves
    if (w === null || w < 0 || !rot || !rot.own.has(w) || (a.flood?.turnOrder?.length && !a.flood.turnOrder.includes(w))) return null;
    const sl = slotOf(w, perTeam, teamsN);
    return { team: sl.team, worm: sl.index, turns: rot.own.get(w) ?? [], every: a.flood?.turnOrder?.length ?? teamsN * perTeam, teams: teamsN };
  };
  const need = { ownTurns: a.flood?.minOwnTurns ?? 2, margin: a.flood?.minDryMargin === undefined ? DRY_MARGIN : inMap(a.flood.minDryMargin, u) };
  const spawns = starts.map((st, si) => {
    // via: this start's own near zone only (rr.allowFor), never the other starts'
    if (rr.allowFor && starts.length > 1) o.allow = rr.allowFor(st.at);
    const n0 = stand[si];
    if (tp && a.traps === "avoid") {
      const keep = n0 >= 0 ? [n0] : [];
      for (let n = 0; n < S.nodes; n++) if (goal[n] && tp.trapOf[n] >= 0) keep.push(n);
      o.allow = offTraps(rr.allowFor && starts.length > 1 ? o.allow : allow0, keep);
    }
    if (n0 < 0) {
      if (water !== null && standing(S, st.at, { ...o, water: null }, gs) >= 0) return { name: st.name, at: out(st.at), reachable: false, why: "it stands at or under the water" };
      const sa = standableAt(gs, st.at, 1.5, o.headroom);
      return { name: st.name, at: out(st.at), reachable: false, why: sa.ok ? "its ground is not in the walk graph (outside the region, or a ledge narrower than a step)" : `${sa.why} (within 1.5 map units of its y ${r2(outUnit(st.at[1], u))}, as build_castle's spawnSpots check)` };
    }
    const q = search(S, n0, o);
    // the pits this start's walk gets into (a walk never crosses one: there is no way out of it)
    const entered = new Set<number>();
    if (tp) for (let n = 0; n < S.nodes; n++) if (q.reached[n] && tp.trapOf[n] >= 0 && tp.traps[tp.trapOf[n]].kind === "pit") entered.add(tp.trapOf[n]);
    const pitsOut = entered.size ? { pitsReached: [...entered].slice(0, 8).map((id) => trapOut(tp!.traps[id])) } : {};
    const floodOut = flood ? floodFor(S, n0, goal, o, flood, out, u, movesOf(st.name), need, a.flood?.escape === false ? undefined : perTurn / (a.turnTime ?? TURN_TIME)) : undefined;
    let hit = -1, near = -1, nearD = Infinity, high = n0;
    for (let n = 0; n < S.nodes; n++) {
      if (!q.reached[n]) continue;
      if (goal[n] && (hit < 0 || q.dist[n] < q.dist[hit])) hit = n;
      const p = nodeAt(S, n), d = Math.hypot(p[0] - tx, p[2] - tz);
      if (d < nearD) { nearD = d; near = n; }
      if (S.y[n] > S.y[high]) high = n;
    }
    let reached = 0;
    for (let n = 0; n < S.nodes; n++) reached += q.reached[n];
    const base = { name: st.name, at: out(st.at), standsOn: r2(outUnit(S.y[n0], u)), reachable: hit >= 0, reachedColumns: reached, highestReached: out(nodeAt(S, high)), ...pitsOut };
    // with several targets: the one reached first, and each target's own walk (mode each)
    const which = list && hit >= 0 ? { reachedTarget: tgs[goalOwner[hit]].name } : {};
    const each = list && a.targetMode === "each" ? { perTarget: tgs.map((t) => {
      let h = -1;
      for (let n = 0; n < S.nodes; n++) if (q.reached[n] && t.g[n] && (h < 0 || q.dist[n] < q.dist[h])) h = n;
      return { target: t.name, reachable: h >= 0, ...(h >= 0 ? { walk: r2(outUnit(q.dist[h], u)), turns: turnsFor(q.dist[h]) } : {}) };
    }) } : {};
    if (hit >= 0) {
      const path = pathTo(q, hit);
      routes.push({ name: st.name, start: st.at, walk: path, utility: [], usedAt: null, blocked: [] });
      return { ...base, ...which, walk: r2(outUnit(q.dist[hit], u)), turns: turnsFor(q.dist[hit]), waypoints: thin(path), along: thin(path).map((p) => [p[0], p[2]]), path: statsOut(path), ...routeOut(path), ...each, ...(floodOut ? { flood: floodOut } : {}) };
    }
    // where it is stopped: the reached ground nearest the target with a climb too high next to it
    const stops: { n: number; d: number }[] = [];
    for (let n = 0; n < S.nodes; n++) if (q.reached[n] && q.blocked[n] < Infinity) { const p = nodeAt(S, n); stops.push({ n, d: Math.hypot(p[0] - tx, p[2] - tz) }); }
    stops.sort((x, y) => x.d - y.d);
    const blockedAt: object[] = [], blockedMap: Vec3[] = [];
    for (const st2 of stops) {
      const p = nodeAt(S, st2.n);
      if (blockedAt.some((b) => Math.hypot((b as { x: number }).x - p[0], (b as { z: number }).z - p[2]) < 4 * step)) continue;
      blockedAt.push({ x: p[0], z: p[2], at: out(p), climbNeeded: r2(outUnit(q.blocked[st2.n], u)) });
      blockedMap.push(p);
      if (blockedAt.length >= 3) break;
    }
    // the cheapest utility that gets there: the walk widened to what each adds (a heuristic, rules.utilities)
    const c = classify(S, n0, goal, o);
    let needs: object;
    if (c.utility) {
      const [fa, fb] = c.at ?? [n0, n0], pa = nodeAt(S, fa), pb = nodeAt(S, fb);
      needs = { utility: c.utility, usedAt: { from: out(pa), to: out(pb), rise: r2(outUnit(pb[1] - pa[1], u)), across: r2(outUnit(Math.hypot(pb[0] - pa[0], pb[2] - pa[2]), u)) },
        path: statsOut(c.path), waypoints: thin(c.path), ...routeOut(c.path) };
    } else needs = { utility: null, note: "not within a jetpack's reach either (rules.utilities)" };
    routes.push({ name: st.name, start: st.at, walk: pathTo(q, near), utility: c.path, usedAt: c.at ? nodeAt(S, c.at[0]) : null, blocked: blockedMap });
    return { ...base, closest: { at: out(nodeAt(S, near)), distance: r2(outUnit(nearD, u)) },
      blockedAt: blockedAt.map((b) => { const { x: _x, z: _z, ...rest } = b as { x: number; z: number }; return rest; }), needs, ...each, ...(floodOut ? { flood: floodOut } : {}) };
  });
  const solved = flood && a.flood?.solve ? solveSchedule(a.flood.solve, starts.map((st, i) => ({ name: st.name, ground: stand[i] >= 0 ? S.y[stand[i]] : null, mv: movesOf(st.name) })),
    flood.rules.waterAt(1), teamsN, need, u) : null;
  const floodWarnings = flood ? floodChecks(spawns as FloodSpawn[], flood.top, a.flood!, u) : [];
  const cap = flood ? capReport(spawns as FloodSpawn[], flood.top, a.flood!, u) : null;
  const ok = spawns.filter((x) => x.reachable).length;
  const escaped = flood ? spawns.filter((x) => (x as { flood?: { escapes: boolean } }).flood?.escapes).length : 0;
  const onOwn = flood && rot ? spawns.filter((x) => (x as { flood?: { moves?: { escapesOnOwnMoves?: boolean } } }).flood?.moves?.escapesOnOwnMoves).length : null;
  const played = (name: string) => { const w = knotOf(name); return w === null || (w >= 0 && (a.flood?.turnOrder?.length ? a.flood.turnOrder.includes(w) : w < teamsN * perTeam)); };
  const verdict = flood ? floodVerdict(spawns as FloodSpawn[], a.flood!, u, played) : null;
  // the spawns that do not get there, by name, with why (no ground under it, under the water, or blocked)
  const notOk = spawns.filter((x) => !x.reachable).map((x) => `${x.name}${(x as { why?: string }).why ? ` (${(x as { why?: string }).why})` : ""}`);
  // routes through a gap narrower than a worm (WORM_WIDTH, an assumption) when the body is not enforced
  const tight = o.bodyWidth ? [] : spawns.flatMap((x) => {
    const nw = (x as { path?: { narrowest?: { width: number } | null } }).path?.narrowest;
    return nw && inMap(nw.width, u) < WORM_WIDTH - 1e-6 ? [`${x.name} ${nw.width}`] : [];
  });
  const answer = {
    summary: `${ok} of ${spawns.length} reach the target on foot` + (notOk.length ? ` (not: ${notOk.slice(0, 8).join(", ")})` : "") +
      (flood ? `; ${escaped} of ${spawns.length} reach it dry with the flood (best case: a turn every ${flood.rules.every})` + (onOwn !== null ? `, ${onOwn} on their own moves in the rotation` : "") : "") +
      (verdict ? `; flood ${verdict.pass ? "PASS" : "FAIL"}${verdict.failures ? `: ${verdict.failures.join("; ")}` : ` (${verdict.checked} spawns dry through their own turn ${verdict.minOwnTurns})`}` : "") +
      (cap && cap.within.length ? `; within ${cap.capMargin} ${u ?? "map"} of the water's cap: ${cap.within.join(", ")}` : "") +
      (tight.length ? `; through gaps narrower than a worm (${r2(outUnit(WORM_WIDTH, u))}): ${tight.join(", ")} (bodyWidth enforces it)` : "") +
      (tp ? `; ${pits.length} pit${pits.length === 1 ? "" : "s"} a worm cannot walk out of` + (a.traps === "avoid" ? " (kept off the routes)"
        : (() => { const on = spawns.filter((x) => (x as { pitsReached?: unknown[] }).pitsReached?.length).map((x) => x.name); return on.length ? `, walked or dropped into from ${on.slice(0, 8).join(", ")}` : ""; })()) : ""),
    ...(tp ? { traps: { mode: a.traps, pits: pits.length, islets: tp.traps.length - pits.length, list: pits.slice(0, 12).map((x) => trapOut(x.t)),
      note: "a pit: ground from which every walk under these rules (any drop allowed) stays within trapArea, all its exits being climbs over the limit; climbOut is the least of them (to rimAt); a start's pitsReached are the pits its walk gets into (a route never crosses one: there is no way out, so a target past a pit is reached round it or not at all); islets (no ground beside them at all) are counted, not listed; check_pits lists them all" } } : {}),
    ...(verdict ? { floodVerdict: verdict } : {}),
    target: { at: out([tx, top, tz]), radius: r2(outUnit(tr, u)), surfaces: goals, note: single || list ? "the highest ground within the radius" : "the highest ground of the region" },
    ...(list ? { targets: tgs.map((t) => ({ name: t.name, at: out([t.x, t.top, t.z]), radius: r2(outUnit(t.r, u)), surfaces: t.count })),
      targetMode: a.targetMode ?? "nearest", targetsNote: "the goal is any of the targets: each start answers reachedTarget, the one its walk gets to first (target is the first, for the picture and the flood); targetMode each adds perTarget, every target's own walk" } : {}),
    rules: { step: r2(outUnit(step, u)), maxStep: r2(outUnit(o.maxStep, u)), maxSlope: o.maxSlope, maxDrop: r2(outUnit(o.maxDrop, u)), maxGap: r2(outUnit(o.maxGap, u)),
      headroom: r2(outUnit(o.headroom, u)), water: water === null ? "not used (the level's own height is unknown, or water: false)" : r2(outUnit(water, u)), units: u ?? "map",
      slopeOver: o.slopeOver, walkSpeed: r2(outUnit(perTurn / (a.turnTime ?? TURN_TIME), u)), turnTime: a.turnTime ?? TURN_TIME,
      body: { width: o.bodyWidth ? r2(outUnit(o.bodyWidth, u)) : null, height: r2(outUnit(o.bodyHeight ?? o.headroom, u)),
        note: `every route's narrowest gap is the free width across its moves at the worm's body height (between walls over its ground + maxStep and under + the height); with width set, a gap narrower is not walked; without, routes through gaps under ${r2(outUnit(WORM_WIDTH, u))} (a worm's width, an assumption) are named in the summary` },
      note: "walking only (no rope, jetpack or girders): a climb is taken when it is at most maxStep, or when it is a riser of at most one voxel of the ground it climbs onto and no steeper than maxSlope " +
        (o.slopeOver === "riser" ? "over one voxel of that ground" : o.slopeOver === "segment" ? "over the move itself (the rise over its horizontal length: every climb at its own slope, a skin's cliff face a barrier)"
          : o.slopeOver === "skin" ? "over the move itself where either end is a draped skin's (a skin's 62-78 degree cliff face is a barrier, not a stair), else over the tread above it"
          : "over the tread above it (the flat run to the next riser, up to 8 voxels: a staircase is judged at its average slope, the game draws voxel steps as a slope)") +
        "; drops up to maxDrop; jumps over gaps up to maxGap (0: none); ground at or under the water is not used",
      turns: WALK_NOTE, ...(rr.info ?? {}) },
    ...(flood ? { flood: { ...flood.info, teams: teamsN, wormsPerTeam: perTeam,
      ...(rot ? { turnOrder: { source: a.flood?.turnOrder?.length ? "turnOrder (as given, repeated)" : "the engine's rotation: the teams alternate from team 0, each moves its living worms in turn (WORM0 game turn 1, WORM4 turn 2, WORM1 turn 3 for two teams of four); a worm drowned at a turn start is skipped",
        firstTurns: rot.byTurn.slice(0, 32).map((w, i) => ({ turn: i + 1, worm: w < 0 ? null : `WORM${w}` })) } } : {}),
      ...(cap ? { capReport: cap } : {}),
      ...(solved ? { solvedSchedule: solved } : {}),
      ...(floodWarnings.length ? { warnings: floodWarnings } : {}) } } : {}),
    graph: { columns: S.w * S.h, surfaces: S.nodes },
    spawns,
  };
  const U = UTILITY_REACH, lu = (v: number) => r2(outUnit(v, u));
  Object.assign(answer.rules, { utilities: {
    note: "a heuristic: for a start that does not walk there, the search is run again with the rules widened to each utility in turn, cheapest first; needs names the first that gets there, usedAt its first move that walking refuses",
    jump: `gaps up to ${lu(U.jump)} to ground no higher than maxStep`, girder: `gaps up to ${lu(U.girder)}, steps and far sides up to ${lu(U.girder / 2)} higher`,
    rope: `a climb up to ${lu(U.rope)} up the wall beside the worm (the wall is the anchor), and girder gaps`, jetpack: `up to ${lu(U.jetpackUp)} higher and ${lu(U.jetpackAcross)} across, any drop`,
    path: "length along the ground, the steepest walked segment (degrees), the highest step up and the deepest drop on the route, and its jumps" } });
  if (a.islets) Object.assign(answer, { islets: isletSummary(gs, r, step, water, u) });
  if (!a.render) return compact(answer);
  const pic = await drawRoutes(s, gs, r, S, routes, [tx, top, tz], u, a.palette);
  return { content: [image(pic.image), { type: "text", text: compact({ ...answer, image: pic.info }) }] };
}

// ------------------------------------------------------------------ list_materials

/** materialFile "theme" (any case): the theme's own file, Theme<Name>\Theme<Name>.txt, of `theme`, else of `base`'s theme,
 * else of the open project's theme; without any of them an error that names the path to give. Other values are kept. */
export async function themeKeyword(s: Session, a: { materialFile?: string; theme?: string; base?: string }): Promise<{ materialFile?: string; theme?: string; note?: string }> {
  let theme = a.theme;
  if (a.base) {
    const b = (await (await s.levels()).list()).bases.find((x) => x.key.toLowerCase() === a.base!.toLowerCase());
    if (!b) throw new ToolError(`base: no base level '${a.base}' (list_bases lists them)`);
    theme = theme ?? b.theme;
  }
  if (a.materialFile === undefined || a.materialFile.trim().toLowerCase() !== "theme") return { materialFile: a.materialFile, theme };
  const t = theme ?? s.project?.store.scene.databank.theme;
  if (!t) throw new ToolError(`materialFile "theme" is the theme's own material file, Theme<Name>\\Theme<Name>.txt (for PREHISTORIC: ${themeFile("PREHISTORIC")}): pass theme, or base (a base level, whose theme is used), or give that path as materialFile, or open a project`);
  return { materialFile: themeFile(t), theme: t, note: `materialFile "theme": the ${t.toUpperCase()} theme's own file, ${themeFile(t)}${a.base && !a.theme ? ` (${a.base}'s theme)` : ""}` };
}

export async function listMaterials(s: Session, a0: { materialFile?: string; theme?: string; base?: string; search?: string; role?: string; limit?: number; only?: "materials" | "palette"; like?: string; face?: "top" | "side"; nearest?: number }) {
  const kw = await themeKeyword(s, a0);
  const a = { ...a0, materialFile: kw.materialFile, theme: kw.theme };
  const levels = await s.levels();
  const store = s.project?.store;
  const theme = a.theme ?? store?.scene.databank.theme;
  // the file: the one asked for (its separators repaired), the open project's, else the theme's own
  const asked = a.materialFile !== undefined ? await resolveFile(s, a.materialFile) : null;
  const file = asked?.file ?? (store?.scene.databank.materialFile || (a.theme ? themeFile(a.theme) : undefined));
  if (!file && !theme) {
    const t = await levels.themes();
    return { note: "no project is open: pass theme and/or materialFile, or open_project", themes: t.themes, materialFiles: t.materialFiles, timesOfDay: t.timesOfDay };
  }
  const q = a.search?.toLowerCase();
  let materials: unknown = null;
  if (file && a.only !== "palette") {
    const own = !!store && !a.materialFile && file === store.scene.databank.materialFile;   // the open project's own file: its base can resolve it, and its voxels can be counted
    const base = store?.scene.base;
    const m = await loadMaterials(s, file, theme, own && base ? { key: base.key, source: base.source } : undefined)
      .catch((e: unknown) => ({ file, names: null as string[] | null, colors: null, resolved: null, error: e instanceof Error ? e.message : String(e) }));
    const counts = new Map<number, number>();
    if (own) for (const g of grids(store!)) for (const w of g.words) if (isSolid(w)) counts.set(material(w), (counts.get(material(w)) ?? 0) + 1);
    if (!m.names) {
      const files = await levels.themes().then((t) => t.materialFiles, () => [] as string[]);
      materials = { file, error: `the server could not read the material file: ${(m as { error?: string }).error}`, materialFiles: files };
    } else {
      const tint = tintFor(m as MaterialSet), set = m as MaterialSet;
      // like: the materials nearest a colour on a face (side: what a cliff, a wall or a mesa's strata band shows)
      let nearest: unknown;
      if (a.like !== undefined) {
        if (!/^#[0-9a-f]{6}$/i.test(a.like)) throw new ToolError("like: a colour #rrggbb");
        const to = [1, 3, 5].map((i) => parseInt(a.like!.slice(i, i + 2), 16)) as Rgb, face = a.face ?? "side";
        const found = nearestMaterials(set, to, face, a.nearest ?? 8);
        nearest = { like: a.like.toLowerCase(), face, materials: found.map((x) => ({ index: x.index, name: x.name, colour: hex(x.colour), distance: x.distance })),
          ...(found.length ? {} : { note: face === "side" && !set.side ? "this server gives no side colours (Melange 0.15+): face \"top\" compares the tops" : "the server gave no colours to compare" }),
          reading: "distance: how far the face's mean colour is from `like` (0 the same; under about 60 reads as the same family). A mean colour says nothing of the pattern: game_material_shots shows each in the game" };
      }
      materials = {
        file: m.file, ...(asked?.note || kw.note ? { note: [kw.note, asked?.note].filter(Boolean).join("; ") } : {}), ...(!a.materialFile && !store ? { from: `the theme's own file (${file})` } : {}),
        list: m.names.map((name, index) => {
          const f = facesOf(set, index);
          return { index, name, ...(own ? { solidVoxels: counts.get(index) ?? 0 } : {}), colour: hex(tint(index)),
            ...(m.resolved ? { textured: m.resolved[index] ?? false } : {}),
            ...(f.side ? { sideColour: hex(f.side), ...(f.sideDiffers ? { sideDiffers: true } : {}) } : {}) };
        }).filter((e) => !q || e.name.toLowerCase().includes(q)),
        ...(set.side ? { sides: "sideColour: the colour of the texture the material's SIDES draw (a cliff, a wall, a mesa's strata band); sideDiffers: it reads as another material than the top (grass01's sides are rock), so pick a band's material by sideColour" } : {}),
        ...(nearest ? { nearest } : {}),
        colours: m.colors ? "each material's texture colour (the average of its surface texture; textured: false is a stand-in colour); the renders use them"
          : "distinct hues per index (the server gave no texture colours); the renders use them",
        ...(own ? { solidVoxels: "counts the open project" } : {}),
      };
    }
  }

  let palette: unknown = null;
  if (theme && a.only !== "materials") {
    // the server answers { theme, entries }; the e2e mock answers the bare array
    const reply = await (await s.client()).call<{ entries?: PaletteEntry[] } | PaletteEntry[]>("level.palette", { theme }, 30000);
    const all = Array.isArray(reply) ? reply : reply.entries ?? [];
    const kept = all.filter((e) => (!q || `${e.name} ${e.resource}`.toLowerCase().includes(q)) && (!a.role || e.role === a.role));
    const limit = a.limit ?? 200;
    palette = {
      theme, total: all.length, matching: kept.length, entries: kept.slice(0, limit).map(({ name, resource, role }) => ({ name, resource, role })),
      ...(kept.length > limit ? { note: `first ${limit}: narrow with search or role, or raise limit` } : {}),
    };
  }
  return compact({ materials, palette });
}

// ------------------------------------------------------------------ tools

const floodSchema = {
  type: "object" as const, additionalProperties: false,
  description: "A rising sea: each start also gets the turn its ground goes under and whether a dry walk reaches the target in time (see check_flood).",
  properties: {
    schedule: { description: "wum.sim.waterSchedule's options {startTurn, every, step, cap, from, units (world default, or map)}, or \"script\": the project's script, run turn by turn by Melange.exe's server (every waterSchedule call, phases set from turnStarted handlers, every/after timers, Water.Level writes); on the game's own server its first waterSchedule call." },
    levels: { type: "array", maxItems: 1000, items: { type: "object", additionalProperties: false, required: ["turn", "level"], properties: { turn: { type: "integer", minimum: 1 }, level: { type: "number" } } },
      description: "Or the water by turn: [{turn, level}], each level from that turn on, in the call's units: MAP unless units: \"world\" (unlike a schedule, world by default). A level far over every ground in map units is refused as world units." },
    rounds: { type: "array", maxItems: 1000, items: { type: "object", additionalProperties: false, required: ["round", "level"], properties: { round: { type: "integer", minimum: 1 }, level: { type: "number" } } },
      description: "Or the water by round: [{round, level}], each from that round on (wum.sim.round, sim.turnStarted's round: it goes up once every team has had a turn, so round r starts at game turn (r - 1) x teams + 1), in the call's units as levels. A script that sets the water by round from a turnStarted handler is also run as it is by schedule \"script\" on Melange.exe's server." },
    start: { type: "number", description: "The water before the flood, in the call's units (map unless units: \"world\"; default the project's water level)." },
    every: { type: "integer", minimum: 1, maximum: 64, description: "Game turns between a worm's own turns (default 2: two teams)." },
    firstTurn: { type: "integer", minimum: 1, maximum: 1000, description: "The game turn of the worm's first own turn (default 1)." },
    maxTurns: { type: "integer", minimum: 1, maximum: 10000, description: "Turns looked ahead for floodsAtTurn (default 200)." },
    teams: { type: "integer", minimum: 1, maximum: 8, description: "Teams in the match, for each spawn's own moves (default 2, the Quick Game; with spawns.mode teams, the teams that have knots)." },
    wormsPerTeam: { type: "integer", minimum: 1, maximum: 8, description: "Worms per team (default the spawn knots / teams; with spawns.mode teams 4, the knots a team has): WORMn is worm n % wormsPerTeam of team floor(n / wormsPerTeam). With spawns.mode teams the knots are the teams' (WORM4t..4t+3 for team t, place_spawn_knots): knot WORMk stands for team floor(k / 4)'s worm k % 4, the match's worm (slot) floor(k / 4) x wormsPerTeam + k % 4, and a knot past wormsPerTeam is not in the match (give the Test's own, e.g. 2 for test {teams: [{human: true, worms: 2}, ...]})." },
    margin: { type: "number", minimum: 0, description: "Warn when the water's top comes within this of a spawn's ground (the call's units; default 1 map unit, 20 world)." },
    minMoves: { type: "integer", minimum: 2, maximum: 20, description: "Warn when a spawn floods before its worm's move this many (default 3; before the 2nd move is always warned)." },
    turnOrder: { type: "array", minItems: 1, maxItems: 64, items: { type: "integer", minimum: 0, maximum: 15 },
      description: "The worms in the order the game moved them, from game turn 1 (WORMn numbers, repeated as a cycle), instead of the engine's rotation modelled (teams alternating from team 0, each moving its living worms in turn): an order game_state's turnLog observed in a Test." },
    minOwnTurns: { type: "integer", minimum: 1, maximum: 20, description: "The verdict (floodVerdict, and PASS or FAIL in the summary): each spawn knot's ground must stay more than minDryMargin over the water at the start of each of its worm's first minOwnTurns own turns (default 2)." },
    minDryMargin: { type: "number", minimum: 0, description: "How far over the water a spawn's ground must stay through its first minOwnTurns own turns (the call's units; default 1.5 map units, 30 world: knock-back and the computer team's walking move worms, and a Test worm drowned from ground 1.7 map units up; 0: over it at all)." },
    capMargin: { type: "number", minimum: 0, description: "flood.capReport lists every spawn's ground over the water's highest level and names those within this of it (the call's units; default 3 map units, 60 world)." },
    escape: { type: "boolean", description: "Each spawn knot's escape under the flood (default true; false leaves it out): per own turn of its worm while its spawn is dry at the turn's start, the walk to the nearest floor minDryMargin over the NEXT round's water, its length, own turns and seconds (walkSpeed), and whether it fits in that one turn; latestLegalRound is the last such turn's round whose walk fits, so its ground may flood from the round after. Team sizes come from teams and wormsPerTeam (2 teams of 4: a worm moves every 8 game turns, every 4 rounds)." },
    solve: { type: "object", additionalProperties: false, required: ["from", "step", "cap"], description: "Also solve a schedule: the fastest per-round sea that rises from round `from` by at most `step` a round to `cap` (the call's units) while every played spawn knot's ground stays minDryMargin over it through the round of its worm's minOwnTurns-th own turn (in the rotation modelled). Answers flood.solvedSchedule: the levels by round (ready to pass back as rounds), the round it reaches the cap, and which spawn holds each held round.",
      properties: { from: { type: "integer", minimum: 1 }, step: { type: "number", minimum: 0 }, cap: { type: "number" }, rounds: { type: "integer", minimum: 1, maximum: 500, description: "Rounds to answer at least (default until every hold is past and the cap is reached)." } } },
  } as Record<string, Schema>,
};

export const tools: Tool[] = [
  {
    name: "heightmap_ascii",
    description: "Top-down ASCII map of the open level: for each cell the height of the highest solid voxel, as a character from 0-9a-z (equal height bands, listed in the legend); '.' is no ground. Spawns (S), crates (C), telepads (T), triggers (R), the mine factory (F) and other placed objects (O) are overlaid. Rows are labelled with z, a ruler gives x. At most 200x200 cells: pick a region or a step. Cheap on tokens; use render_topdown for a picture.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: { ...regionProps, step: { type: "number", minimum: 0.01, maximum: 4000, description: "Size of a character in the same units as the coordinates (default: the level fits in about 120 columns)." }, markers: { type: "boolean", description: "Overlay spawns and objects (default true)." } },
    },
    handler: (s, a) => heightmapAscii(s, a),
  },
  {
    name: "render_topdown",
    description: "PNG top view of the open level (image content): height-shaded and tinted by material, water shown (ground under it blue), spawns, crates, telepads, triggers, the mine factory and other objects marked, axis ticks in the margin. The text part gives the region, how to read pixels as coordinates, the material colours and the marker list.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        ...regionProps,
        step: { type: "number", minimum: 0.01, maximum: 4000, description: "Size of a sample in the same units as the coordinates (default 1 voxel, or more for a level wider than 400)." },
        scale: { type: "integer", minimum: 1, maximum: 32, description: "Pixels per sample (default fits about 900 pixels)." },
        shading: { type: "string", enum: ["both", "height", "material"], description: "both (default): material tint with relief; height: grey relief only; material: flat tints." },
        markers: { type: "boolean", description: "Draw spawns and objects (default true)." },
        palette: paletteSchema,
        tints: { type: "boolean", description: "Preview the level's landscape tints (tint_landscape): a material whose top tile is tinted draws in the tint's colour (default false)." },
        grade: { type: "string", description: "Draw the colours as the game shows them: a built-in grade's name or a grade file (render_view's `grade`). Default none." },
      },
    },
    handler: (s, a) => renderTopdown(s, a),
  },
  {
    name: "render_side",
    description: "PNG cross-section of the open level along a line from (x0, z0) to (x1, z1): the solid voxels (tinted by material, overhangs and caves included), water, objects within 1.5 voxels of the line, a y ruler and a distance ruler. The text part adds the top profile (highest ground along the line) and the material colours.",
    inputSchema: {
      type: "object", additionalProperties: false, required: ["x0", "z0", "x1", "z1"],
      properties: {
        x0: num("Start x."), z0: num("Start z."), x1: num("End x."), z1: num("End z."), units,
        y0: num("Lowest y shown (default: the lowest ground on the line)."), y1: num("Highest y shown (default: the highest)."),
        scale: { type: "integer", minimum: 1, maximum: 32, description: "Pixels per voxel in y (default fits about 700 pixels)." },
        palette: paletteSchema,
        lines: { type: "array", maxItems: 16, description: "Height lines drawn across the cut, over the ground: a sand line, a flood cap, a design height. The answer's `lines` gives each one's pixel row (or says it is outside the y shown).",
          items: { type: "object", additionalProperties: false, required: ["y"], properties: {
            y: num("The line's height, in the call's units."),
            colour: { description: "\"#rrggbb\" or [r, g, b] (default red).", anyOf: [{ type: "string" }, { type: "array", items: { type: "number", minimum: 0, maximum: 255 }, minItems: 3, maxItems: 3 }] },
            label: { type: "string", description: "Text drawn at the line's right end (at most 40 characters are drawn)." },
            dash: { type: "boolean", description: "Dashed (default true); false draws it solid." } } } },
      },
    },
    handler: (s, a) => renderSide(s, a),
  },
  {
    name: "query_ground",
    description: "The ground at a column (x, z): the top of the highest solid voxel (map and world y, the frame and the material, under ground; frame, frameName, material and materialName are also at the top level, as other tools name them), the y to stand on, whether it is under water, every solid stretch of the column over all frames (so bridges and overhangs show; `below` asks for the ground under a given height), and the openings between them (floor, ceiling, passable at headroom). `y` answers passableAt: whether a worm fits in the opening at that height, so an open gate under a lintel is told from a wall.",
    inputSchema: {
      type: "object", additionalProperties: false, required: ["x", "z"],
      properties: {
        x: num("x of the column."), z: num("z of the column."), units,
        below: num("Only ground under this y (in the same units), e.g. the floor under a bridge."),
        maxSpans: { type: "integer", minimum: 1, maximum: 100, description: "Stretches and openings to list (default 6)." },
        y: num("Also answer passableAt: the opening at this height (its floor the ground under y, within half a map unit over it), and whether a worm fits (at least headroom of air): an open gate under a lintel is passable, a wall is not."),
        headroom: { type: "number", minimum: 0.1, description: "The air a worm needs over a floor, for openings' passable (the call's units; default 1.5 map units, as check_reachability)." },
        mode: { type: "string", enum: ["top", "atOrBelow"], description: "top (default): ground, standOn, frame and material are the column's highest ground. atOrBelow (needs y): they are the floor a worm at y stands on, the top of the ground at or under y (within half a map unit over it) with the air over it, so a gate's floor under its lintel is the answer, not the lintel's top; null when y is inside solid." },
      },
    },
    handler: async (s, a) => compact(await queryGround(s, a)),
  },
  {
    name: "list_materials",
    description: "The level's material file (the names of its up to 64 materials in index order, with how many solid voxels of each the open project has, the colour the renders use and, on Melange 0.15+, `sideColour`: the colour of the texture its sides draw, with `sideDiffers` where a wall of it reads as another material than its top; `like` finds the materials nearest a colour) and the theme's object palette (the names, resources and roles that can be placed). With no project open, pass theme and/or materialFile; with none at all, lists the themes and material files.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        materialFile: { type: "string", description: "A material file from the themes listing (default: the open project's), or \"theme\": the theme's own file (Theme<Name>\\Theme<Name>.txt) of `theme`, of `base`'s theme or of the open project's." },
        theme: { type: "string", description: "Theme for the palette (default: the open project's)." },
        base: { type: "string", description: "A base level key (list_bases): with no project open, its theme is the theme used (for the palette and materialFile \"theme\")." },
        search: { type: "string", description: "Keep entries whose name (or resource) contains this (any case)." },
        role: { type: "string", enum: ["scenery", "spawn", "object", "camera", "light", "emitter", "sound", "collision", "marker", "other"], description: "Palette entries of this role." },
        limit: { type: "integer", minimum: 1, maximum: 2000, description: "Palette entries to list (default 200)." },
        only: { type: "string", enum: ["materials", "palette"], description: "Leave out the other half." },
        like: { type: "string", description: "A colour #rrggbb: also answer `nearest`, the materials whose `face` is nearest it, nearest first (a palette of one family: the sandstones for a mesa's strata)." },
        face: { type: "string", enum: ["top", "side"], description: "With like: the face compared. side (default): what a cliff, a wall and a strata band show; top: what the ground shows." },
        nearest: { type: "integer", minimum: 1, maximum: 64, description: "With like: how many to answer (default 8)." },
      },
    },
    handler: (s, a) => listMaterials(s, a),
  },
  {
    name: "preview_materials",
    description: "A swatch sheet of a material file (image content): one tile per material in P01-P64 order (the material file's record order, index 0-63: tile i is record P(i + 1)), each in its real colour (the average of its texture, from the server; the server gives no texture image, so a tile is the texture's mean colour, not a thumbnail), labelled with its index and its P slot, and the list of names, slots, colours and whether the texture was found. Default: the open project's material file; or a materialFile, or a theme's own file (theme). Use it to choose materials for heightfield bands, trails and structures; render_view draws the voxels in these colours, per-corner blends included.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        materialFile: { type: "string", description: "A material file from list_materials' listing, e.g. Maps\\dinermight.txt or ThemeCamelot\\ThemeCamelot.txt, or \"theme\" (the theme's own file, as list_materials)." },
        base: { type: "string", description: "A base level key: with no project open, its theme is the theme used." },
        theme: { type: "string", description: "The theme whose folder the textures are looked up in first, and whose own file is shown when no materialFile is given and no project is open." },
      },
    },
    async handler(s, a0: { materialFile?: string; theme?: string; base?: string }) {
      const kw = await themeKeyword(s, a0);
      const a = { ...a0, materialFile: kw.materialFile, theme: kw.theme };
      const store = s.project?.store;
      const theme = a.theme ?? store?.scene.databank.theme;
      const asked = a.materialFile !== undefined ? await resolveFile(s, a.materialFile) : null;
      const file = asked?.file ?? (store?.scene.databank.materialFile || (theme ? themeFile(theme) : undefined));
      if (!file) throw new ToolError("pass materialFile or theme, or open a project");
      const own = !!store && file === store.scene.databank.materialFile;
      const m = await loadMaterials(s, file, theme, own ? { key: store!.scene.base.key, source: store!.scene.base.source } : undefined);
      if (!m.names.length) throw new ToolError(`${file} has no material records`);
      const tint = tintFor(m), TW = 72, TH = 44, COLS = 8, rows = Math.ceil(m.names.length / COLS), SIDE_H = 9;
      const img = new Raster(COLS * TW + 2, rows * TH + 2, [30, 30, 34]);
      m.names.forEach((_, i) => {
        const x = 2 + (i % COLS) * TW, y = 2 + Math.floor(i / COLS) * TH, c = tint(i);
        img.rect(x, y, TW - 2, TH - 2, c);
        const sd = m.side?.[i];
        if (sd) img.rect(x, y + TH - 2 - SIDE_H, TW - 2, SIDE_H, sd);
        const light = c[0] * 0.3 + c[1] * 0.59 + c[2] * 0.11 > 140;
        img.text(x + 3, y + 3, String(i), light ? [0, 0, 0] : [255, 255, 255]);
        const lightFoot = sd ? sd[0] * 0.3 + sd[1] * 0.59 + sd[2] * 0.11 > 140 : light;
        img.text(x + 3, y + TH - 13, `P${String(i + 1).padStart(2, "0")}`, lightFoot ? [0, 0, 0] : [255, 255, 255]);
        if (m.resolved && !m.resolved[i]) img.text(x + TW - 14, y + TH - 13, "?", light ? [0, 0, 0] : [255, 255, 255]);
      });
      const info = {
        file: m.file, theme: theme ?? null, ...(asked?.note ? { note: asked.note } : {}),
        reading: `tiles in P01-P64 order (the file's record order): tile i (record P${"${String(i + 1).padStart(2, '0')}"}) is at column i % ${COLS}, row floor(i / ${COLS}); a '?' marks a material whose texture the server did not find (a stand-in colour); the colour is the texture's mean, the server serves no texture image`,
        colours: m.colors ? "each material's texture colour" : "the server gave no texture colours: distinct hues per index",
        ...(m.side ? { sides: "the strip along a tile's foot is the colour of the texture the material's sides draw (a cliff, a wall, a strata band); sideDiffers: it reads as another material than the top" } : {}),
        materials: m.names.map((name, index) => {
          const f = facesOf(m, index);
          return { index, slot: `P${String(index + 1).padStart(2, "0")}`, name, colour: hex(tint(index)), ...(m.resolved ? { textured: m.resolved[index] ?? false } : {}),
            ...(f.side ? { sideColour: hex(f.side), ...(f.sideDiffers ? { sideDiffers: true } : {}) } : {}) };
        }),
      };
      return { content: [image(img.png()), { type: "text", text: compact(info) }] };
    },
  },

  {
    name: "check_reachability",
    description: "Can each spawn walk to the summit? Builds a worm-walk graph over the voxels (the tops of solid ground with headroom, a column every `step`, joined where a worm can step up maxStep or climb a one-voxel riser whose stair, the rise over the tread above it, is no steeper than maxSlope, drop maxDrop, or optionally jump a gap of maxGap) and searches it from every spawn knot (or the `from` points) to the target (default: the highest ground; or `target` x, z, radius). Answers per spawn whether it gets there, the walk, the least turns it takes (walkSpeed x turnTime a turn), waypoints and path (length along the ground, steepest slope, the steepest stair as judged, highest step, deepest drop), or the closest point reached, where it is blocked (the climb that stops it) and needs: the cheapest utility (jump, girder, rope, jetpack; a heuristic) that gets there and where it is first used. Ground at or under the water is not walked. `flood` checks a rising sea (as check_flood); `islets` lists detached terrain (as check_islets). `via` constrains the walk to (or away from) a route such as the roads, and `materialSlopes` caps the climb onto given materials, to prove the roads are the way up. render: true adds a PNG of the routes.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        ...regionProps,
        from: { type: "array", maxItems: 64, items: { type: "array", items: { type: "number" }, minItems: 3, maxItems: 3 }, description: "Start points [x, y, z] instead of the spawn knots." },
        target: { anyOf: [{ type: "object", additionalProperties: false, required: ["x", "z"], properties: { x: { type: "number" }, z: { type: "number" }, radius: { type: "number", minimum: 0.1 } } },
          { type: "string", enum: ["nearest"] }], description: "The goal: the highest ground within radius (default 3 map units) of x, z; or \"nearest\" with targets: the nearest of them." },
        targets: { type: "array", minItems: 1, maxItems: 32, description: "Several goals instead of target: the walk may end at any (each start answers reachedTarget, the one it gets to first); each the highest ground within radius (default 3 map units) of x, z, with an optional name. target \"nearest\" says the same.",
          items: { type: "object", additionalProperties: false, required: ["x", "z"], properties: { x: { type: "number" }, z: { type: "number" }, radius: { type: "number", minimum: 0.1 }, name: { type: "string" } } } },
        targetMode: { type: "string", enum: ["nearest", "each"], description: "With targets: nearest (default) answers the target each start reaches first; each also answers every target's own walk (perTarget)." },
        step: { type: "number", minimum: 0.25, maximum: 8, description: "Column spacing in the call's units (default 1 map unit)." },
        maxStep: { type: "number", minimum: 0, description: "A step up always taken (default 0.5 map units, 10 world)." },
        maxSlope: { type: "number", minimum: 0, maximum: 89, description: "Degrees: a riser of at most one voxel is walked when its stair is no steeper than this (default 45): the rise over the tread above it (slopeOver tread), or over one voxel of the upper ground (riser)." },
        slopeOver: { type: "string", enum: ["tread", "riser", "segment", "skin"], description: "What a riser's slope is judged over: tread (default; the flat run above it to the next riser, up to 8 voxels, so a voxel staircase is walked at its average slope), riser (one voxel of the upper ground: the rule before, under which every voxel staircase is 45 degrees or more), segment (every climb over its own move: the rise over the horizontal step, so a smooth skin's steep face is a barrier) or skin (segment where either end is a draped skin's, tread elsewhere: terraces as stairs, skin cliffs of 62-78 degrees as barriers)." },
        walkSpeed: { type: "number", minimum: 0.01, description: `A worm's walking speed in the call's units a second, for the turn counts (default ${WALK_SPEED} map units, ${WALK_SPEED * 20} world).` },
        turnTime: { type: "number", minimum: 1, maximum: 600, description: `Seconds of a turn spent walking, for the turn counts (default ${TURN_TIME}, the Quick Game's turn).` },
        flood: floodSchema,
        islets: { type: "boolean", description: "Also report the terrain not joined to the main landmass: offshore chunks, specks and floating debris (as check_islets)." },
        maxDrop: { type: "number", minimum: 0, description: "The longest drop taken (default 8 map units)." },
        maxGap: { type: "number", minimum: 0, description: "Jump gaps up to this wide to ground no higher than maxStep above (default 0: walking only)." },
        headroom: { type: "number", minimum: 0.5, description: "Air a worm needs above the ground (default 1.5 map units)." },
        bodyWidth: { type: "number", minimum: 0, description: "The worm's width in the call's units: a move into a gap narrower than this (the free width across it at body height: a gate, a keep's door, the slot between tower pillars) is not walked. Default 0: not enforced, but every route reports its narrowest gap and the summary names routes through gaps under 0.6 map units (a worm's body, about 11 world units)." },
        bodyHeight: { type: "number", minimum: 0.5, description: "The worm's height for the gap widths: walls are solid between its ground + maxStep and this over it (default headroom)." },
        route: { type: "boolean", description: "Also answer each start's whole route column by column (`route`, at most 2000 points; for game_walk's path)." },
        traps: { type: "string", enum: ["report", "avoid"], description: "Pits a worm walks or drops into and cannot walk out of (check_pits' rule under this call's rules: ground from which every walk, any drop allowed, stays inside trapArea). report: the answer's `traps` lists them, each start says the pits its walk gets into (pitsReached) and the summary names those starts. avoid: the pits are also taken out of the graph (the start's own and a target's stay), so reachedColumns and the routes count only ground a worm can leave again. A route never crosses a pit (there is no way out of one): what this adds is knowing that a worm walking the area can end in one. Default: not looked for." },
        trapArea: { type: "number", minimum: 0.01, description: "traps: a closed area up to this size is a pit, in the call's units squared (default 400 map units squared); a larger one is a part of the map (a walled court)." },
        centre: { type: "boolean", description: "Answer waypoints and route through the middle of each opening (walls both sides within 6 map units, the narrowest of the four directions) instead of on the walked columns: the shortest walk cuts a gate's corner along its jamb, a steered worm should aim for the middle. Default false. Every path also lists narrowOpenings: the openings under twice a worm's width (bodyWidth, else 0.6) with their width and middle; widths are whole columns of `step`." },
        water: { type: "boolean", description: "Treat ground at or under the project's water level as impassable (default true; the level's own water height is not known)." },
        render: { type: "boolean", description: "Also answer a top-down PNG (render_topdown's) with each start's route drawn in its colour: the walk, the route with the utility it needs (dashed), where that is used and where the walk is blocked (default false)." },
        palette: paletteSchema,
        via: { type: "object", additionalProperties: false, description: "A route constraint, to prove the roads are the climb: the ground on the route is where its top voxel's material is one of `materials` and/or `mask` is above 0 (the heightfield expression language of x, z, r, theta in the call's units, h the ground's height and material, its index). mode only (default): walk on it alone (reachable: there is a way up along the roads); avoid: never on it (not reachable: the roads are the only way). Ground within `near` (default 3 map units) of a start or the target is always walkable.",
          properties: { materials: { type: "array", items: { type: "integer", minimum: 0, maximum: 63 }, maxItems: 64 }, mask: { type: "string" }, mode: { type: "string", enum: ["only", "avoid"] }, near: { type: "number", minimum: 0 } } },
        materialSlopes: { type: "array", maxItems: 32, description: "The steepest climb onto ground of these materials (the top voxel's), degrees: any rise onto it steeper is refused, small steps too, so ash or scree flanks are not walked up while the paved road is. [{materials: [24, 36], maxSlope: 20}].",
          items: { type: "object", additionalProperties: false, required: ["materials", "maxSlope"], properties: { materials: { type: "array", items: { type: "integer", minimum: 0, maximum: 63 }, minItems: 1, maxItems: 64 }, maxSlope: { type: "number", minimum: 0, maximum: 89 } } } },
      },
    },
    handler: (s, a) => checkReachability(s, a),
  },
  {
    name: "check_pits",
    description: "Pits a worm cannot walk out of: closed hollows of the ground whose every exit is a climb over the walking limit (a sheer-sided hole in a dune field, a sunken court with no stair, a moat floor). It reads check_reachability's walk graph the other way: the same steps, stairs and gaps as a directed graph with every drop allowed (a worm can always jump off a ledge, so a plateau is no pit), and a pit is ground from which every walk stays inside `maxArea`. check_reachability alone passes a route across such a hollow (each move is a legal drop or step) and a steered worm then sits in it. Answers `ok`, the pits (the lowest point, the floor, climbOut: the least climb that would get out and rimAt where, the area, the box, and reachedFrom: the spawn knots or `from` points whose walk gets into it), islets counted apart (ground with nothing beside it), and the rules. slopeOver defaults to skin (a draped skin's face at its own slope). save runs it with the defaults and lists what it finds as `pits` warnings (advisory: the level is saved all the same). Read-only.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        ...regionProps,
        step: { type: "number", minimum: 0.25, maximum: 8, description: "Column spacing in the call's units (default 1 map unit)." },
        maxStep: { type: "number", minimum: 0, description: "A step up a worm always takes (default 0.5 map units): raise it to the height a jump or backflip clears to list only pits those do not get out of." },
        maxSlope: { type: "number", minimum: 0, maximum: 89, description: "Degrees, as check_reachability (default 45)." },
        slopeOver: { type: "string", enum: ["tread", "riser", "segment", "skin"], description: "As check_reachability; default skin here." },
        maxGap: { type: "number", minimum: 0, description: "Jumps over gaps up to this wide (default 0)." },
        headroom: { type: "number", minimum: 0.5, description: "Air a worm needs above the ground (default 1.5 map units)." },
        bodyWidth: { type: "number", minimum: 0, description: "The worm's width: gaps narrower are not walked (default: not enforced)." },
        water: { type: "boolean", description: "Ground at or under the project's water level is not ground (default true)." },
        maxArea: { type: "number", minimum: 0.01, description: "A closed area up to this size is a pit, in the call's units squared (default 400 map units squared)." },
        minClimb: { type: "number", minimum: 0, description: "Leave out pits whose least climb out is under this (the call's units; default just over maxStep: a hollow no higher than a step is held by something else, a waterline column or a slot narrower than the body, and is not a pit)." },
        maxDrop: { type: "number", minimum: 0, description: "The longest drop a start's walk takes for reachedFrom (default 8 map units); the pits themselves are found with every drop allowed." },
        from: { type: "array", maxItems: 64, items: { type: "array", items: { type: "number" }, minItems: 3, maxItems: 3 }, description: "Start points [x, y, z] for reachedFrom, instead of the spawn knots." },
        islets: { type: "boolean", description: "List the islets too (default: only their count)." },
        shore: { type: "string", enum: ["list", "skip"], description: "Shore perches (a pit with wet ground a step away: its way out is the sea, a steep shore rather than a hollow): list (default; each tagged `shore: true`, counted under `shore`) or skip (left out of pits, ok and the summary)." },
        limit: { type: "integer", minimum: 1, maximum: 200, description: "Pits listed (default 30), those a start reaches first, then the deepest." },
        fix: { type: "boolean", description: "Fill the pits found, as the level stands now (so it sees what was built after the terrain's own fillBasins ran: a wall that closes a trough, boulders ringing a hollow): each pit's columns are filled from their ground up to its rim (the ground its least climb out reaches) in the column's own top material, into the frames that are there (a draped skin's cells where the game draws them), then the level is read again; up to three passes, one undo step each. Shore perches are left (their way out is the sea). The answer is the check after the fill, with `fix` (before, after, voxelsAdded, passes). Default false: nothing is edited." },
        fixMaxDepth: { type: "number", minimum: 0, description: "With fix: leave a pit whose climb out is over this (default 4 map units: a sunken court is not a pit to fill)." },
        fixEnclosed: { type: "boolean", description: "With fix: fill the enclosed rooms too (default false: a pit tagged `enclosed` is left and named under fix.skipped)." },
        at: { type: "array", items: { type: "number" }, minItems: 2, maxItems: 3, description: "Only the pits whose lowest point is within `radius` of this [x, z] (or [x, y, z]); the pits are found over the whole region all the same, so none is cut by the edge." },
        radius: { type: "number", minimum: 0.01, description: "With at (the call's units; default 10 map units)." },
        exclude: { type: "array", maxItems: 32, description: "Zones whose pits are left out (of the list, ok, the summary and fix), each a box {x0, z0, x1, z1} or a disc {at: [x, z], radius (default 5 map units)}: a court sunk on purpose, a moat.",
          items: { type: "object", additionalProperties: false, properties: { x0: { type: "number" }, z0: { type: "number" }, x1: { type: "number" }, z1: { type: "number" }, at: { type: "array", items: { type: "number" }, minItems: 2, maxItems: 3 }, radius: { type: "number", minimum: 0.01 }, name: { type: "string" } } } },
        enclosed: { type: "string", enum: ["list", "skip"], description: "Enclosed rooms (a pit under a roof all over that no start's walk gets into: a keep's sealed hall): list (default; each tagged `enclosed: true`, counted under `enclosed`) or skip (left out of pits, ok and the summary). `roofed: true` alone marks a pit under a roof that a start does walk into." },
        fixPlace: { type: "string", enum: ["existing", "auto"], description: "With fix: existing (default) fills only cells of frames that exist; auto also adds a block where a pit lies under no frame's cells." },
        dryRun: { type: "boolean", description: "With fix: plan the first pass and edit nothing." },
      },
    },
    handler: (s, a) => (a.fix ? fixPits(s.store, a) : checkPits(s.store, a)),
  },
  {
    name: "check_flood",
    description: "A rising sea against the spawns: for each spawn knot (or `from` point), the turn the water reaches the ground it stands on (floodsAtTurn), and whether a dry walk gets it to the summit (or `target`) in time: a place counts only while it is dry in the turn the worm gets there, the worm walking walkSpeed x turnTime in each of its own turns (the first in game turn firstTurn, then every `every` turns). The flood is `schedule` (wum.sim.waterSchedule's options: startTurn, every, step, cap, from, units; or \"script\" to read the project's script), or `levels` ([{turn, level}] in the call's units). Each spawn knot also gets `floods` (the game turn, the water and its ground in map and world units both) and `moves`: its worm's own moves (teams x wormsPerTeam game turns apart), how many it gets before its ground floods and whether a walk on those alone escapes, in the engine's worm rotation (teams alternating from team 0, each moving its living worms in turn, drowned worms skipped; or turnOrder) with `ownTurns`: the water and the ground's clearance at the start of each of its first own turns; `floodVerdict` (PASS or FAIL in the summary, naming each failing spawn, its own turn and the game turn) holds every spawn's ground more than minDryMargin over the water through its first minOwnTurns own turns (default 2, margin 1.5 map units), and `flood.capReport` gives every spawn's ground over the water's highest level, naming those within capMargin (default 3 map units). Game turns count from 1, as wum.sim.turnStarted, game_state's turn and waterSchedule's startTurn do. `flood.warnings` names a spawn whose ground the water's top reaches (within margin) and one that floods before its worm's 2nd (or minMoves-th) move. It is check_reachability with the flood given; the other arguments are the same.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        ...regionProps,
        schedule: floodSchema.properties.schedule, levels: floodSchema.properties.levels, rounds: floodSchema.properties.rounds, start: floodSchema.properties.start, every: floodSchema.properties.every,
        firstTurn: floodSchema.properties.firstTurn, maxTurns: floodSchema.properties.maxTurns, teams: floodSchema.properties.teams, wormsPerTeam: floodSchema.properties.wormsPerTeam,
        margin: floodSchema.properties.margin, minMoves: floodSchema.properties.minMoves, turnOrder: floodSchema.properties.turnOrder,
        minOwnTurns: floodSchema.properties.minOwnTurns, minDryMargin: floodSchema.properties.minDryMargin, capMargin: floodSchema.properties.capMargin,
        escape: floodSchema.properties.escape, solve: floodSchema.properties.solve,
        from: { type: "array", maxItems: 64, items: { type: "array", items: { type: "number" }, minItems: 3, maxItems: 3 }, description: "Start points [x, y, z] instead of the spawn knots." },
        target: { anyOf: [{ type: "object", additionalProperties: false, required: ["x", "z"], properties: { x: { type: "number" }, z: { type: "number" }, radius: { type: "number", minimum: 0.1 } } },
          { type: "string", enum: ["nearest"] }], description: "The goal: the highest ground within radius (default 3 map units) of x, z; or \"nearest\" with targets: the nearest of them." },
        targets: { type: "array", minItems: 1, maxItems: 32, description: "Several goals instead of target: the walk may end at any (each start answers reachedTarget, the one it gets to first); each the highest ground within radius (default 3 map units) of x, z, with an optional name. target \"nearest\" says the same.",
          items: { type: "object", additionalProperties: false, required: ["x", "z"], properties: { x: { type: "number" }, z: { type: "number" }, radius: { type: "number", minimum: 0.1 }, name: { type: "string" } } } },
        targetMode: { type: "string", enum: ["nearest", "each"], description: "With targets: nearest (default) answers the target each start reaches first; each also answers every target's own walk (perTarget)." },
        step: { type: "number", minimum: 0.25, maximum: 8, description: "Column spacing in the call's units (default 1 map unit)." },
        maxStep: { type: "number", minimum: 0 }, maxSlope: { type: "number", minimum: 0, maximum: 89 }, maxDrop: { type: "number", minimum: 0 }, maxGap: { type: "number", minimum: 0 },
        slopeOver: { type: "string", enum: ["tread", "riser", "segment", "skin"] }, walkSpeed: { type: "number", minimum: 0.01 }, turnTime: { type: "number", minimum: 1, maximum: 600 },
        render: { type: "boolean" }, palette: paletteSchema,
        bodyWidth: { type: "number", minimum: 0, description: "The worm's width in the call's units: a move into a gap narrower than this (the free width across it at body height: a gate, a keep's door, the slot between tower pillars) is not walked. Default 0: not enforced, but every route reports its narrowest gap and the summary names routes through gaps under 0.6 map units (a worm's body, about 11 world units)." },
        bodyHeight: { type: "number", minimum: 0.5, description: "The worm's height for the gap widths: walls are solid between its ground + maxStep and this over it (default headroom)." },
        route: { type: "boolean", description: "Also answer each start's whole route column by column (`route`, at most 2000 points; for game_walk's path)." },
        traps: { type: "string", enum: ["report", "avoid"], description: "Pits a worm walks or drops into and cannot walk out of (check_pits' rule under this call's rules: ground from which every walk, any drop allowed, stays inside trapArea). report: the answer's `traps` lists them, each start says the pits its walk gets into (pitsReached) and the summary names those starts. avoid: the pits are also taken out of the graph (the start's own and a target's stay), so reachedColumns and the routes count only ground a worm can leave again. A route never crosses a pit (there is no way out of one): what this adds is knowing that a worm walking the area can end in one. Default: not looked for." },
        trapArea: { type: "number", minimum: 0.01, description: "traps: a closed area up to this size is a pit, in the call's units squared (default 400 map units squared); a larger one is a part of the map (a walled court)." },
        centre: { type: "boolean", description: "Answer waypoints and route through the middle of each opening (walls both sides within 6 map units, the narrowest of the four directions) instead of on the walked columns: the shortest walk cuts a gate's corner along its jamb, a steered worm should aim for the middle. Default false. Every path also lists narrowOpenings: the openings under twice a worm's width (bodyWidth, else 0.6) with their width and middle; widths are whole columns of `step`." },
        via: { type: "object", additionalProperties: false, description: "A route constraint, to prove the roads are the climb: the ground on the route is where its top voxel's material is one of `materials` and/or `mask` is above 0 (the heightfield expression language of x, z, r, theta in the call's units, h the ground's height and material, its index). mode only (default): walk on it alone (reachable: there is a way up along the roads); avoid: never on it (not reachable: the roads are the only way). Ground within `near` (default 3 map units) of a start or the target is always walkable.",
          properties: { materials: { type: "array", items: { type: "integer", minimum: 0, maximum: 63 }, maxItems: 64 }, mask: { type: "string" }, mode: { type: "string", enum: ["only", "avoid"] }, near: { type: "number", minimum: 0 } } },
        materialSlopes: { type: "array", maxItems: 32, description: "The steepest climb onto ground of these materials (the top voxel's), degrees: any rise onto it steeper is refused, small steps too, so ash or scree flanks are not walked up while the paved road is. [{materials: [24, 36], maxSlope: 20}].",
          items: { type: "object", additionalProperties: false, required: ["materials", "maxSlope"], properties: { materials: { type: "array", items: { type: "integer", minimum: 0, maximum: 63 }, minItems: 1, maxItems: 64 }, maxSlope: { type: "number", minimum: 0, maximum: 89 } } } },
      },
    },
    handler(s, a: ReachArgs & FloodArgs) {
      const { schedule, levels, rounds, start, every, firstTurn, maxTurns, teams, wormsPerTeam, margin, minMoves, turnOrder, minOwnTurns, minDryMargin, capMargin, escape, solve, ...rest } = a;
      // solve alone: the flood is the level's water held still (the solver makes the schedule)
      const still = !schedule && !levels && !rounds && solve ? [{ round: 1, level: start ?? (waterMap(s.store) !== null ? outUnit(waterMap(s.store)!, a.units) : 0) }] : undefined;
      if (!schedule && !levels && !rounds && !still) throw new ToolError("give schedule (wum.sim.waterSchedule's options, or \"script\"), levels or rounds (or solve alone)");
      return checkReachability(s, { ...rest, flood: { schedule, levels, rounds: rounds ?? still, start, every, firstTurn, maxTurns, teams, wormsPerTeam, margin, minMoves, turnOrder, minOwnTurns, minDryMargin, capMargin, escape, solve } });
    },
  },
  {
    name: "check_islets",
    description: "Terrain not joined to the main landmass: the solid voxels of every frame merged per column (a column every `step`), joined where side-by-side columns' stretches overlap in height, and split into pieces. The largest is the main landmass; every other piece is listed smallest first (its volume in map units cubed, columns, bounds, top, the frames it is in, whether it is under the water), and those under `minVolume` are flagged debris: the coastal speckle and the offshore chunks a top view shows. Read-only.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        ...regionProps,
        step: { type: "number", minimum: 0.25, maximum: 8, description: "Column spacing in the call's units (default 1 map unit)." },
        minVolume: { type: "number", minimum: 0, description: "Pieces smaller than this (map units cubed) are flagged debris (default 50)." },
        limit: { type: "integer", minimum: 1, maximum: 500, description: "Pieces to list (default 20)." },
      },
    },
    handler(s, a: RegionArgs & { step?: number; minVolume?: number; limit?: number }) {
      const gs = grids(s.store), r = region(gs, a);
      const step = a.step === undefined ? 1 : inMap(a.step, a.units);
      const cols = Math.ceil((r.x1 - r.x0) / step) * Math.ceil((r.z1 - r.z0) / step);
      if (cols > 1_000_000) throw new ToolError(`${cols} columns is too many (at most 1000000): use a larger step or a smaller region`);
      return compact({ region: regionInfo(r, a.units), step: r2(outUnit(step, a.units)), ...isletSummary(gs, r, step, waterMap(s.store), a.units, a.minVolume ?? 50, a.limit ?? 20) });
    },
  },
  {
    name: "check_holes",
    description: "See-through holes in the ground of a region: a ray straight down every `step` (default 0.5 map units) over the region (x0, z0, x1, z1, or `around` {x, z, radius}: a circle such as the crater floor under the mine factory); a column whose ray hits no solid voxel over `above` (default the project's water level, else 0) is a hole, where the camera sees through the island (a plug cut out of a draped skin, a gap between a skin and an undraped block, a crater floor carved through). Draped skins are read at their sheared height and rotated frames sampled, as the other inspect tools read them. Answers the hole columns and their share, the holes grouped (largest first: cells, area, centre, box, and `through`: low ground under `above`, or the void with no voxel under it) and the seams: side-by-side columns whose top stretches do not overlap in height (ground, but a crack seen from the side: a thin skin stepping more than its thickness), with `ok` true when there is neither. Read-only.",
    inputSchema: {
      type: "object", additionalProperties: false,
      properties: {
        ...regionProps,
        around: { type: "object", additionalProperties: false, required: ["x", "z", "radius"], properties: { x: { type: "number" }, z: { type: "number" }, radius: { type: "number", minimum: 0.1 } },
          description: "A circle instead of (or inside) the region, in the call's units." },
        along: { type: "array", minItems: 2, maxItems: 4000, items: { type: "array", items: { type: "number" }, minItems: 2, maxItems: 3 },
          description: "A walk instead of a region: waypoints ([x, z] or [x, y, z] in the call's units, e.g. check_reachability's `waypoints` or the route a tester steers). Only the corridor within `width` / 2 of the polyline is read, at a `step` of 0.25 map units unless given: finer than any skin's voxels, so a seam between two skin blocks or a one-cell hole on the walk shows. Each hole and seam answers `alongAt`, its distance along the walk." },
        width: { type: "number", minimum: 0.1, maximum: 40, description: "along: the corridor's width in the call's units (default 2 map units: a worm's body and a little either side)." },
        step: { type: "number", minimum: 0.1, maximum: 8, description: "Ray spacing in the call's units (default 0.5 map units; 0.25 with along)." },
        above: { type: "number", description: "A ray must hit ground over this height (the call's units; default the project's water level, else 0)." },
        seams: { type: "boolean", description: "Also look for seams (default true)." },
        limit: { type: "integer", minimum: 1, maximum: 200, description: "Hole groups to list (default 20)." },
      },
    },
    handler(s, a: RegionArgs & { around?: { x: number; z: number; radius: number }; along?: number[][]; width?: number; step?: number; above?: number; seams?: boolean; limit?: number }) {
      const gs = grids(s.store), u = a.units;
      const c = a.around && { x: inMap(a.around.x, u), z: inMap(a.around.z, u), r: inMap(a.around.radius, u) };
      const fa = flatRegion(a);
      // along: the walk's corridor, in map units ([x, z] or [x, y, z] waypoints)
      const path = a.along?.map((q, i) => {
        if (!q.every(Number.isFinite)) throw new ToolError(`along[${i}]: [x, z] or [x, y, z]`);
        return [inMap(q[0], u), inMap(q[q.length - 1], u)] as [number, number];
      });
      if (path && c) throw new ToolError("give along or around, not both");
      if (a.width !== undefined && !path) throw new ToolError("width goes with along");
      const half = path ? (a.width === undefined ? 2 : inMap(a.width, u)) / 2 : 0;
      // the nearest point of the walk: its distance from (x, z) and how far along the walk it is
      const nearPath = (x: number, z: number): { d: number; along: number } => {
        let best = { d: Infinity, along: 0 }, run = 0;
        for (let i = 1; i < path!.length; i++) {
          const [ax, az] = path![i - 1], [bx, bz] = path![i], ex = bx - ax, ez = bz - az, len = Math.hypot(ex, ez);
          const t = len ? Math.max(0, Math.min(1, ((x - ax) * ex + (z - az) * ez) / (len * len))) : 0;
          const d = Math.hypot(x - (ax + ex * t), z - (az + ez * t));
          if (d < best.d) best = { d, along: run + len * t };
          run += len;
        }
        return best;
      };
      const r = path
        ? { x0: Math.min(...path.map((q) => q[0])) - half, z0: Math.min(...path.map((q) => q[1])) - half, x1: Math.max(...path.map((q) => q[0])) + half, z1: Math.max(...path.map((q) => q[1])) + half }
        : c && fa.x0 === undefined && fa.x1 === undefined && fa.z0 === undefined && fa.z1 === undefined
        ? { x0: c.x - c.r, z0: c.z - c.r, x1: c.x + c.r, z1: c.z + c.r } : region(gs, a);
      const step = a.step === undefined ? (path ? 0.25 : 0.5) : inMap(a.step, u);
      const cols = Math.ceil((r.x1 - r.x0) / step) * Math.ceil((r.z1 - r.z0) / step);
      if (cols > 1_000_000) throw new ToolError(`${cols} columns is too many (at most 1000000): use a larger step or a smaller region`);
      const water = waterMap(s.store), above = a.above !== undefined ? inMap(a.above, u) : water ?? 0;
      const rep = findHoles(gs, r, step, above, path ? (x, z) => nearPath(x, z).d <= half : c ? (x, z) => Math.hypot(x - c.x, z - c.z) <= c.r : undefined);
      const o = (v: number) => r2(outUnit(v, u)), xz = (p: [number, number]) => [o(p[0]), o(p[1])];
      const seams = a.seams !== false;
      return compact({
        ok: rep.holes === 0 && (!seams || rep.seamCount === 0),
        summary: `${rep.holes} of ${rep.columns} rays (${Math.round(rep.fraction * 1000) / 10} %) hit no ground over ${o(above)}` +
          (rep.clusters.length ? `, in ${rep.clusters.length} hole${rep.clusters.length > 1 ? "s" : ""} (largest ${o(rep.clusters[0].area * (u === "world" ? WORLD_PER_MAP : 1))} ${u === "world" ? "world" : "map"} units square at ${xz(rep.clusters[0].centre).join(", ")})` : "") +
          (seams ? `; ${rep.seamCount} seam${rep.seamCount === 1 ? "" : "s"}` : ""),
        region: regionInfo(r, u), ...(c ? { around: a.around } : {}), ...(path ? { along: { waypoints: path.length, width: o(half * 2), note: "only the corridor round the walk was read; alongAt is the distance along it" } } : {}), step: o(step), above: o(above),
        aboveNote: a.above !== undefined ? "as given" : water !== null ? "the project's water level" : "0 (the project keeps the level's own water height)",
        holes: { columns: rep.holes, of: rep.columns, groups: rep.clusters.slice(0, a.limit ?? 20).map((h) => ({ cells: h.cells, area: r2(h.area * (u === "world" ? WORLD_PER_MAP * WORLD_PER_MAP : 1)),
          centre: xz(h.centre), min: xz(h.min), max: xz(h.max), through: h.through, ...(path ? { alongAt: o(nearPath(h.centre[0], h.centre[1]).along) } : {}) })), groupCount: rep.clusters.length },
        ...(seams ? { seams: { count: rep.seamCount, examples: rep.seams.slice(0, 20).map((m) => ({ at: xz(m.at), gap: o(m.gap), tops: m.tops.map(o), ...(path ? { alongAt: o(nearPath(m.at[0], m.at[1]).along) } : {}) })) } } : {}),
      });
    },
  },
  {
    name: "check_trail",
    description: "The ground across walking trails, column by column, and the trail walked: along each trail (`trails`, points [x, z] or [x, y, z] in `units`; give y on a switchback so the leg under or over is not taken for it) every `spacing` (default 0.25 map units) the trail's ground (the top at or under its own height) is compared with every column across the bed (`width`, default 5.2) and `margin` (default 1) either side: a column more than `maxDrop` (default 3) under it, or with no ground, is an edge a worm walks or is knocked off (a drop), and a column within `holeRadius` (default 1.5) of the centreline whose ray straight down meets no solid over the water (`above`, default the project's water level) is a hole. Each drop's landing is told apart (`landing`): trail (it lands back on the trail's bed: a harmless V-drop onto the leg under a hairpin), exit (a walk back onto the trail by the walking rules, with its length), trap (no walkable way back within 14 map units: a trough a worm stays in, which FAILS the trail; the NW 6.1 drop of Caldera v2 round 3 is where team 3 got stuck) or unknown. With `walk` (default true) the trail is also walked on its centreline and at walkOffsets (default +-1.5) with the worm's body width and the game's step and stair rules, so a ridge between two legs every column of which has ground is caught as a refused move (fails the trail). mineSuspects lists ground of the kinds that let mines through in Tests. check_reachability's walk graph keeps to ground it can stand on, so it passes a trail with a broken edge or a pit in the bed; this reads every column. Answers per trail `ok` (no drop, hole or bare centreline), the runs of each finding (kind, side, from/to along the trail, the worst drop and where), and `skinCorners`: corners within holeRadius + 0.6 of the centreline where four draped skin blocks meet (in the Caldera v2 Test mines and worms fell through the skin within about 0.4 map units of each corner of the crater's skin block though the voxels are solid there; a test island's corners held: probe such a corner in the game with game_mine_drop {trails}). Read-only.",
    inputSchema: {
      type: "object", additionalProperties: false, required: ["trails"],
      properties: {
        trails: { type: "array", minItems: 1, maxItems: 16, items: { type: "array", minItems: 2, maxItems: 4000, items: { type: "array", items: { type: "number" }, minItems: 2, maxItems: 3 } },
          description: "Trails: polylines of [x, z] or [x, y, z] points in `units` (game_play_turns' trails)." },
        names: { type: "array", items: { type: "string" }, description: "A name per trail for the answer (default trail0, trail1, ...)." },
        width: { type: "number", minimum: 0.5, description: "The bed's width in `units` (default 5.2 map units)." },
        margin: { type: "number", minimum: 0, description: "Looked at past each edge of the bed, in `units` (default 1 map unit)." },
        spacing: { type: "number", minimum: 0.1, maximum: 2, description: "Sample spacing along and across, in `units` (default 0.25 map units)." },
        maxDrop: { type: "number", minimum: 0.5, description: "A column this far under the trail's ground is a drop, in `units` (default 3 map units)." },
        holeRadius: { type: "number", minimum: 0, description: "See-through holes within this of the centreline are reported, in `units` (default 1.5 map units)." },
        above: { type: "number", description: "A ray must meet ground over this height (default the project's water level, else 0)." },
        limit: { type: "integer", minimum: 1, maximum: 200, description: "Runs listed per trail (default 30)." },
        edgeDrop: { type: "number", minimum: 0.25, description: "The free width: at each sample the distance from the centreline, either side, to the first column more than this under the trail's ground (or with no ground), in `units` (default 1.5 map units). A worm walks or is knocked off there; a bed 5.2 wide has 2.6 each side." },
        freeReach: { type: "number", minimum: 1, description: "How far out the free width is measured, in `units` (default 8 map units; wider is answered as this)." },
        minFreeWidth: { type: "number", minimum: 0, description: "A stretch whose free width, left and right together, is under this is a knife edge (`narrows`; the summary names them), in `units` (default 2 map units: a worm's body is 0.6 and the game slides it on a ridge). The SW summit leg a worm walked off in Caldera v2 round 4 was such a ridge, which no drop over maxDrop showed." },
        walk: { type: "boolean", description: "Also walk the trail with the walking rules (default true): a worm on the centreline and on each of walkOffsets, moved sample by sample over the ground at the trail's own height, each move judged as check_reachability's (a step of maxStep, a riser whose stair is no steeper than maxSlope, a drop of 8, a gap no narrower than bodyWidth); a refused move is a block (a ridge between legs, a kerb, a slot), listed per line with where, the rise and why. A trail with a block is not ok." },
        walkOffsets: { type: "array", items: { type: "number" }, minItems: 1, maxItems: 9, description: "The lines walked, as offsets from the centreline in `units` (left negative; default [-1.5, 0, 1.5] map units: the centre and the worm's shoulders)." },
        maxStep: { type: "number", minimum: 0, description: "The walk's step up always taken, in `units` (default 0.5 map units, the game's 10 world)." },
        maxSlope: { type: "number", minimum: 0, maximum: 89, description: "The walk's steepest stair, degrees (default 45)." },
        bodyWidth: { type: "number", minimum: 0, description: "The worm's width for the walk, in `units` (default 0.6 map units, its collision radius 0.3 either side)." },
        units,
      },
    },
    handler(s, a: { trails: number[][][]; names?: string[]; width?: number; margin?: number; spacing?: number; maxDrop?: number; holeRadius?: number; above?: number; limit?: number; units?: Units;
      walk?: boolean; walkOffsets?: number[]; maxStep?: number; maxSlope?: number; bodyWidth?: number; edgeDrop?: number; freeReach?: number; minFreeWidth?: number }) {
      const u = a.units, gs = grids(s.store), water = waterMap(s.store);
      const reach = trailReach(water, { maxStep: a.maxStep === undefined ? undefined : inMap(a.maxStep, u), maxSlope: a.maxSlope, bodyWidth: a.bodyWidth === undefined ? undefined : inMap(a.bodyWidth, u) });
      const offsets = (a.walkOffsets ?? [-1.5, 0, 1.5]).map((v) => (a.walkOffsets ? inMap(v, u) : v));
      const o = { halfWidth: (a.width === undefined ? 5.2 : inMap(a.width, u)) / 2, margin: a.margin === undefined ? 1 : inMap(a.margin, u), spacing: a.spacing === undefined ? 0.25 : inMap(a.spacing, u),
        maxDrop: a.maxDrop === undefined ? 3 : inMap(a.maxDrop, u), holeRadius: a.holeRadius === undefined ? 1.5 : inMap(a.holeRadius, u),
        above: a.above !== undefined ? inMap(a.above, u) : water ?? 0, headroom: 1.5,
        edgeDrop: a.edgeDrop === undefined ? EDGE_DROP : inMap(a.edgeDrop, u), freeReach: a.freeReach === undefined ? FREE_REACH : inMap(a.freeReach, u), minFreeWidth: a.minFreeWidth === undefined ? MIN_FREE_WIDTH : inMap(a.minFreeWidth, u) };
      const len = a.trails.reduce((n, t) => n + t.length, 0);
      if (!a.trails.every((t) => t.every((p) => p.every(Number.isFinite)))) throw new ToolError("trails: finite numbers");
      if (len > 16000) throw new ToolError(`${len} trail points: at most 16000`);
      const ov = (v: number) => r2(outUnit(v, u)), xz = (p: [number, number]) => [ov(p[0]), ov(p[1])];
      const per = a.trails.map((t, i) => {
        const pts = t.map((p) => p.map((v) => inMap(v, u)));
        const rep = checkTrail(gs, pts, o);
        classifyDrops(gs, rep, o, reach);
        const walk = a.walk === false ? null : walkTrail(gs, pts, offsets, o, reach);
        const count = (k: string) => rep.runs.filter((r) => r.kind === k).length;
        const landing = (k: string) => rep.runs.filter((r) => r.kind === "drop" && r.landing?.kind === k).length;
        const traps = landing("trap"), blocks = walk ? walk.reduce((n, w) => n + w.blockedCount, 0) : 0;
        const name = a.names?.[i] ?? `trail${i}`;
        // a trail is ok without a trap, a hole, a bare stretch or a refused move on the walk: a drop that lands back on
        // the trail or has a walk back up is told, not failed
        const bad = traps + count("hole") + count("noGround") + blocks + (walk ? walk.filter((w) => w.noFooting > 0).length : 0);
        // the knife edges: stretches whose free width (to a drop of edgeDrop either side) is under minFreeWidth
        const knives = rep.narrows.length ? `; ${rep.narrows.length} knife-edge stretch${rep.narrows.length === 1 ? "" : "es"} (free width under ${ov(o.minFreeWidth)}: the narrowest ${ov(rep.narrowest!.width)} at [${xz(rep.narrowest!.at).join(", ")}], ${ov(rep.narrowest!.along)} along)` : "";
        return {
          name, ok: bad === 0, length: ov(rep.length), samples: rep.samples, columns: rep.columns,
          summary: (rep.runs.length || blocks ? `${name}: ${count("drop")} drop run${count("drop") === 1 ? "" : "s"} (worst ${rep.worstDrop === null ? "no ground" : ov(rep.worstDrop)}; ${traps} trap${traps === 1 ? "" : "s"}, ${landing("trail")} back on the trail, ${landing("exit")} with a way back), ${count("hole")} hole run${count("hole") === 1 ? "" : "s"}, ${count("noGround")} bare stretch${count("noGround") === 1 ? "" : "es"} of the centreline${walk ? `, ${blocks} refused move${blocks === 1 ? "" : "s"} on the walk` : ""}`
            : `${name}: no drop over ${ov(o.maxDrop)} within ${ov(o.halfWidth + o.margin)} of the centreline, no hole within ${ov(o.holeRadius)}${walk ? ", walked on every line" : ""}`) + knives,
          drops: { runs: count("drop"), traps, backOnTrail: landing("trail"), withExit: landing("exit"), unknown: landing("unknown") },
          freeWidth: rep.narrowest ? { narrowest: { along: ov(rep.narrowest.along), at: xz(rep.narrowest.at), width: ov(rep.narrowest.width), left: ov(rep.narrowest.left), right: ov(rep.narrowest.right) },
            median: ov(median(rep.freeWidths.map((f) => f[1] + f[2]))), knifeEdges: rep.narrows.length,
            narrows: rep.narrows.slice(0, a.limit ?? 30).map((n) => ({ from: ov(n.from), to: ov(n.to), at: xz(n.at), trailY: ov(n.trailY), width: ov(n.width), left: ov(n.left), right: ov(n.right) })),
            note: `at each sample the distance from the centreline to the first column more than ${ov(o.edgeDrop)} under the trail's ground (or with no ground), left and right, up to ${ov(o.freeReach)}; a stretch under ${ov(o.minFreeWidth)} both sides together is a knife edge (narrows): widen the bed or fence it` } : null,
          runs: rep.runs.slice(0, a.limit ?? 30).map((r) => ({ kind: r.kind, side: r.side, from: ov(r.from), to: ov(r.to), at: xz(r.at), ...(r.worst !== undefined ? { worstDrop: ov(r.worst) } : r.kind === "drop" ? { worstDrop: "no ground" } : {}),
            ...(r.trailY !== undefined && r.trailY !== null ? { trailY: ov(r.trailY) } : {}),
            ...(r.landing ? { landing: { kind: r.landing.kind, at: r.landing.at.map(ov), ...(r.landing.legAlong !== undefined ? { legAlong: ov(r.landing.legAlong) } : {}), ...(r.landing.exitLength !== undefined ? { exitLength: ov(r.landing.exitLength) } : {}),
              ...(r.landing.climbRefused !== undefined ? { climbRefused: ov(r.landing.climbRefused) } : {}), why: r.landing.why } } : {}) })),
          ...(rep.runs.length > (a.limit ?? 30) ? { runsCount: rep.runs.length } : {}),
          ...(rep.banks ? { banks: rep.banks } : {}),
          ...(walk ? { walk: walk.map((w) => ({ offset: ov(w.offset), ok: w.ok, segments: w.segments, ...(w.noFooting ? { noFooting: w.noFooting } : {}), ...(w.turns ? { turns: w.turns } : {}), ...(w.blockedCount ? { blockedCount: w.blockedCount, blocked: w.blocked.map((b) => ({ along: ov(b.along), at: xz(b.at), rise: ov(b.rise), run: ov(b.run), why: b.why })) } : {}) })) } : {}),
          ...(rep.mineSuspects.length ? { mineSuspects: rep.mineSuspects.slice(0, 40).map((m) => ({ kind: m.kind, from: ov(m.from), to: ov(m.to), at: xz(m.at), frame: m.frame, detail: m.detail })), mineSuspectsNote: "ground of the kinds that let mines through in Tests (a block of a non-whole scale; a skin cell sheared more than a voxel across itself): not proven causes; game_mine_drop {trails} there says whether it holds" } : {}),
          ...(rep.skinCorners.length ? { skinCorners: rep.skinCorners.map((c) => ({ at: xz(c.at), along: ov(c.along), off: ov(c.off), blocks: c.blocks })) } : {}),
        };
      });
      return { ok: per.every((p) => p.ok), summary: per.map((p) => p.summary).join("; "), trails: per, rules: { width: ov(o.halfWidth * 2), margin: ov(o.margin), spacing: ov(o.spacing), maxDrop: ov(o.maxDrop), holeRadius: ov(o.holeRadius), above: ov(o.above),
        freeWidth: { edgeDrop: ov(o.edgeDrop), freeReach: ov(o.freeReach), minFreeWidth: ov(o.minFreeWidth) },
        walk: a.walk === false ? null : { offsets: offsets.map(ov), maxStep: ov(reach.maxStep), maxSlope: reach.maxSlope, bodyWidth: ov(reach.bodyWidth ?? 0), maxDrop: ov(reach.maxDrop) } },
        units: u ?? "map", note: "side: left or right of the direction the trail runs; from/to: along the trail from its first point; a drop is a column more than maxDrop under the trail's ground (or with no ground) within the bed and its margin (banks: columns with no ground under the trail's but a bank rising from within 3 map units over it, a cut wall, which are not drops); each drop's landing is told apart: trail (back on the trail's bed, a V-drop under a hairpin), exit (a walk back onto the trail by the walking rules), trap (no way back within 14 map units: fails the trail), unknown; a hole meets no solid over `above` within holeRadius of the centreline; walk: the trail walked on each offset line with the walking rules, a refused move (a ridge, a kerb, a slot) fails the trail" };
    },
  },
  {
    name: "check_support",
    description: "Whether the ground under a point is solid down to the base or a skin over a void, for the mine factory's knot and the mines' landing zones: every column within `radius` of `at` [x, z] (a column every `step`, default 0.5 map units) is read straight down (a draped skin at its sheared height); its top stretch (stacked or touching stretches merged) is solid when it reaches `downTo` (default the project's water level, else the bottom of the lowest voxel frame), else hollow: a shell with air under it (check_holes passes it, since its rays hit the skin). Answers the counts, the thinnest and the deepest hollow columns, the column at the point, and up to `limit` hollow columns. Read-only.",
    inputSchema: {
      type: "object", additionalProperties: false, required: ["at"],
      properties: {
        at: { type: "array", items: { type: "number" }, minItems: 2, maxItems: 3, description: "[x, z] (or [x, y, z], y unused) in the call's units." },
        radius: { type: "number", minimum: 0, description: "The circle read round the point (the call's units; default 2 map units). 0 reads the point's column alone." },
        step: { type: "number", minimum: 0.1, maximum: 8, description: "Column spacing (the call's units; default 0.5 map units)." },
        downTo: { type: "number", description: "The height a column's top stretch must reach to be solid (the call's units; default the water level, else the bottom of the lowest voxel frame)." },
        limit: { type: "integer", minimum: 0, maximum: 200, description: "Hollow columns to list (default 20)." },
        units,
      },
    },
    handler(s, a: { at: number[]; radius?: number; step?: number; downTo?: number; limit?: number; units?: "map" | "world" }) {
      const u = a.units, gs = grids(s.store);
      const [x, z] = a.at.length === 3 ? [a.at[0], a.at[2]] : [a.at[0], a.at[1]];
      if (![x, z].every(Number.isFinite)) throw new ToolError("at: finite numbers");
      const radius = a.radius === undefined ? 2 : inMap(a.radius, u), step = a.step === undefined ? 0.5 : inMap(a.step, u);
      if ((Math.PI * radius * radius) / (step * step) > 200_000) throw new ToolError("too many columns: use a larger step or a smaller radius");
      const water = waterMap(s.store);
      const downTo = a.downTo !== undefined ? inMap(a.downTo, u) : water ?? undefined;
      const rep = checkSupport(gs, inMap(x, u), inMap(z, u), radius, step, downTo, a.limit ?? 20);
      const o = (v: number) => r2(outUnit(v, u));
      const col = (c: SupportColumn | null) => c && { at: [o(c.x), o(c.z)], top: o(c.top), thickness: o(c.thickness), ...(c.solid ? {} : { voidBelow: o(c.voidBelow) }), solid: c.solid };
      const looked = rep.columns - rep.empty;
      return compact({
        ok: rep.hollow === 0 && rep.empty === 0,
        summary: !looked ? "no ground under the point or round it" : rep.hollow === 0
          ? `${rep.solid} of ${rep.columns} columns are solid down to ${o(rep.downTo)}${rep.empty ? `; ${rep.empty} have no ground` : ""}`
          : `${rep.hollow} of ${rep.columns} columns are a shell over a void (the thinnest ${o(rep.thinnest!.thickness)} thick at ${[rep.thinnest!.x, rep.thinnest!.z].map(o).join(", ")}, the deepest void ${o(rep.deepest!.voidBelow)} at ${[rep.deepest!.x, rep.deepest!.z].map(o).join(", ")})${rep.empty ? `; ${rep.empty} have no ground` : ""}: fill under it (fill_box_raw, add_block, build_tower {hollow: false}) before standing the factory or mines on it`,
        downTo: o(rep.downTo), downToNote: a.downTo !== undefined ? "as given" : water !== null ? "the project's water level" : "the bottom of the lowest voxel frame",
        columns: rep.columns, solid: rep.solid, hollow: rep.hollow, empty: rep.empty, centre: col(rep.centre), thinnest: col(rep.thinnest), deepest: col(rep.deepest),
        hollowColumns: rep.hollowColumns.map(col),
      });
    },
  },
];

