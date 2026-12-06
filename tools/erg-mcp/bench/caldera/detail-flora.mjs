// Round 9 (the round-8 judge: "at oblique and flank distance there is no flora at all, because 213 pieces at this scale come
// out as sub-pixel green dots"; "fewer, bigger clumps (0.4-0.6 of a worm's height, not specks) on the lower green slopes,
// with lush to scrub to bare ash by height"; the focus: lush grass, weeds and flowers on the castle greens, aprons and the
// lower shore, sparse hardy tufts and cacti on the dry mid slopes, nothing near the crater):
//   - CLUMPS, not sprinkles: every cluster is a tight mass (its members within 0.5-1.6 of the core, overlapping) with a few
//     satellites, and the clusters stand further apart (SEP up, CAP down); the tile-edge sprinkles ("edge") are gone (the
//     lawn tint does that job: detail-lawn.mjs)
//   - no specks: every plant is drawn at least MIN_H tall (0.36, about half a worm), the low sprouts only on the lawns
//   - one colour ramp by height instead of three palettes: lush green on the shore, greens and aprons, olive scrub on the
//     lower slopes, straw over 16, grey-straw ash over 22, nothing over 27 (FLORA_TOP); copies jittered in value and hue
//   - the lower shore is lush (grass and flowers), not dune tufts; an ASH zone (20-27) has single sparse straw tufts
// Detail layer round 8: FLORA, the volcanic island's plant community (round 7 brought the first clustered masses; the
// round-7 judge: every bush the same saturated dark-green ball with no size falloff or tint variance; the bright lawn tiles
// still bare checkerboard squares; bushes on a 60-degree bare lava face; a hedge of bushes on walkable beach sand in front of
// Seawall's wall; no flora on the mid-slope ash fields; the flora greens not matching the terrain's grass green).
//
// Pieces: each was checked once in the game in this PREHISTORIC level (another theme's resource can draw as something else
// here: scratchpad caldet/r7/caldet_r7_flora_check_sheet.png and caldet/r8/caldet_r8_flora_check_sheet.png). Out: GhostHill
// WILDWEST18 (a dinosaur skull), EndOfTheLine WILDWEST15 (a turtle shell) and WILDWEST16 (stacked bulbs), LandWormsForgot
// PREHISTORIC8 (a blue bulb: reads as a pickup), JoustAboutIt CAMELOT10 and WindyWizard CAMELOT3 (invisible), ENGLAND7
// daisies (invisible at gameplay distance).
//   bush     leafy bushes about 1.3-1.8 tall: GhostHill / DoomCanyon WILDWEST2 (with a trunk), StormTheCastle CAMELOT2 (a
//            dense round bush) and CAMELOT3 (a looser bush with brown leaves): three silhouettes, so a hedge is not one ball
//   shrub    W3DEarnYourCrust ENGLAND2/3: low round dark bushes, a mass's first ring
//   flower   ThisGameDoesDragon / JoustAboutIt CAMELOT3 (a leafy plant in flower) and JoustAboutIt CAMELOT4 (low leafy
//            ground cover with flowers): left UNTINTED, so their own colours are the accents in the greens
//   leaf     low two-leaf sprouts: W3DAppleCoreIsland Pirate3, W3DNobodyRidesForFree Pirate1, W3DAppleCoreIsland PIRATE1
//   tuft     spiky grass: JoustAboutIt CAMELOT1, RobInTheHood CAMELOT1 (a larger clump)
//   tussock  Escape PREHISTORIC1: a big flat spiky grass
//   agave    GhostHill / DoomCanyon WILDWEST1 (a "cactus" that draws as an agave-like spiky clump here): the hardy dry-slope plant
// Where (a volcanic island: lush low, hardy higher, nothing near the crater, nothing on bare rock faces):
//   wall       hedges tight against a castle's outer walls (a bush's footprint about 0.6-0.9 from the wall: the judge's
//              "<= 0.6" gap past the plants' 0.6 keep-out), low plants fanning out in front of them
//   edge       the bright lawn tiles' edges (erg-mcp surface_material: where a grass or olive cell meets another material on the
//              same surface): small groups of low leaves and tufts straddling the edge, so the tile squares break up
//   lawn       the painted lawns and castle aprons (4-9.5, under 24 degrees, walkable): LOW plants only (under 0.65 tall:
//              flowers, leaves, tufts, flat tussock), never a bush
//   cliff foot / rock base   masses (bush cores) at the foot of a steep face or a big crag, on gentle ground, under 14; higher
//              up the same places get hardy clumps (agave, tussock, tufts) instead
//   green      the lower slopes, 3.5-12: shrubs, tussocks, flowers and tufts in noise patches
//   shore      the dry ground over the beach, under 3.5: sparse low dune tufts only (no bush on walkable sand)
//   dry        the mid slopes and their ash fields, 12-30: sparse hardy clumps (agave, straw tufts and tussock), thinning upward
// No plant on ground over 42 degrees (bare lava faces stay bare; low grass only up to 55 on the sand slopes under 4), none within RC + 10 of the crater's centre, none on lava.
// Each cluster is a core and rings falling in size and density outward; every copy's tint is jittered in hue, saturation and
// value (erg-mcp tint_variants), darker and greyer toward the cluster's rim. One palette tied to the terrain's grass tile
// green (yellow-green), sage and straw higher. Tagged _flo.
import * as T from "./terrain.mjs";
import { keepOutFlora, FLORA_WALL } from "./detail-keepout.mjs";
import { rng, onTongue } from "./detail-rock.mjs";

const WATER = 1;
// round 10: the nearest point of any trail centreline (the pockets' outer-kerb test)
let TRAIL_LINES = null;
function nearestTrail(x, z) {
  TRAIL_LINES ??= T.TRAILS.flatMap((t) => [t.pts, ...(t.branches ?? []).map((b) => b.pts).filter(Boolean)]);
  let best = { d: Infinity, p: [x, z] };
  for (const pl of TRAIL_LINES) for (let i = 1; i < pl.length; i++) {
    const a = pl[i - 1], b = pl[i], dx = b[0] - a[0], dz = b[1] - a[1], L = dx * dx + dz * dz;
    const t = L ? Math.max(0, Math.min(1, ((x - a[0]) * dx + (z - a[1]) * dz) / L)) : 0, px = a[0] + t * dx, pz = a[1] + t * dz, d = Math.hypot(x - px, z - pz);
    if (d < best.d) best = { d, p: [px, pz] };
  }
  return best;
}
export const FLORA = {
  bush: [{ base: "Multi.GhostHill", resource: "WILDWEST2", mul: 0.95 }, { base: "Multi.DoomCanyon", resource: "WILDWEST2", mul: 1.5 },
    { base: "Multi.StormTheCastle", resource: "CAMELOT2", mul: 1.3 }, { base: "Multi.StormTheCastle", resource: "CAMELOT3", mul: 1.25 }],
  shrub: [{ base: "Multi.W3DEarnYourCrust", resource: "ENGLAND2", mul: 1.9 }, { base: "Multi.W3DEarnYourCrust", resource: "ENGLAND3", mul: 1.9 }],
  flower: [{ base: "Multi.ThisGameDoesDragon", resource: "CAMELOT3", mul: 1.1 }, { base: "Multi.JoustAboutIt", resource: "CAMELOT3", mul: 1.1 },
    { base: "Multi.JoustAboutIt", resource: "CAMELOT4", mul: 1.4 }],
  leaf: [{ base: "Multi.W3DAppleCoreIsland", resource: "Pirate3", mul: 1.3 }, { base: "Multi.W3DNobodyRidesForFree", resource: "Pirate1", mul: 1.1 },
    { base: "Multi.W3DAppleCoreIsland", resource: "PIRATE1", mul: 1.6 }],
  tuft: [{ base: "Multi.JoustAboutIt", resource: "CAMELOT1", mul: 1.1 }, { base: "Multi.RobInTheHood", resource: "CAMELOT1", mul: 0.75 }],
  tussock: [{ base: "Multi.Escape", resource: "PREHISTORIC1", mul: 1.2 }],
  agave: [{ base: "Multi.GhostHill", resource: "WILDWEST1", mul: 0.85 }, { base: "Multi.DoomCanyon", resource: "WILDWEST1", mul: 0.8 }],
  // round 10 (each checked once in game: scratchpad caldet/r10/caldet_r10_flora_check_sheet.png): StormTheCastle CAMELOT4 draws
  // as a low sprawling leafy weed; WindyWizard CAMELOT10 (a "mushroom" by its name) as a spiky succulent with red tips; the
  // CAMELOT1 of ThisGameDoesDragon / StormTheCastle as a fine spiky grass. Out: W3DTreeVillageTrouble ENGLAND1 and
  // W3DHelterSkelter ENGLAND3 (tiny tufts: specks at gameplay distance).
  weed: [{ base: "Multi.StormTheCastle", resource: "CAMELOT4", mul: 1.35 }],
  succulent: [{ base: "Multi.WindyWizard", resource: "CAMELOT10", mul: 1.0 }],
  grass: [{ base: "Multi.ThisGameDoesDragon", resource: "CAMELOT1", mul: 0.95 }, { base: "Multi.StormTheCastle", resource: "CAMELOT1", mul: 0.5 }],
};
const UNTINTED = new Set(["flower"]);
// one palette: the tint draws as colour x the texel's luminance / 0.5; the lush greens lean yellow-green like the grass tiles
export const GREENS = {
  bush: ["#5c9f3a", "#66a842", "#539336"], shrub: ["#6aac44", "#74b34a"], leaf: ["#86c740", "#7cbf3c"], tuft: ["#92cb4c", "#9ccf52"],
  tussock: ["#88c447", "#80bd43"], agave: ["#8fae5a", "#97b35f"], weed: ["#6aa83e"], grass: ["#94c84e"], succulent: ["#8fa86a"],
};
export const DRY = { tussock: ["#a9b05c", "#9ea656"], tuft: ["#bdb46e", "#b0aa66"], agave: ["#9aa86a", "#8f9f62", "#a6ad70"], leaf: ["#a3ad60"] };
export const DUNE = { tussock: ["#a8b860", "#9db058"], tuft: ["#b3be68", "#a9b862"], leaf: ["#9fb35c"] };

// cluster recipes: rings [kind, count range, radius range, keep chance]
// round 10 (the round-9 judge: the flora is all on edges, "single fern sprites sprinkled on open sand read as debris"; the
// focus: lush grass, weeds and flowers on the castle greens, aprons and the lower shore, sparse hardy tufts and cacti on the
// dry mid slopes): the weeds and fine grass join the lush recipes, the succulent the hardy ones, the shore clumps are tight
// (no satellite further than 1.1 from the core), and POCKETS of planting sit on the 20-42 degree benches just below the
// trails' outer kerbs (the downhill side, off the kerb band)
const RECIPES = {
  pocket: [["tussock", [1, 2], [0, 0.6], 1], ["grass", [1, 2], [0.4, 1.0], 0.85], ["weed", [0, 1], [0.5, 1.1], 0.6], ["succulent", [0, 1], [0.7, 1.3], 0.5], ["flower", [0, 1], [0.6, 1.2], 0.4]],
  // round 9: tight masses (members overlapping within 0.5-1.6 of the core), one or two satellites
  mass: [["bush", [1, 2], [0, 0.6], 1], ["shrub", [2, 3], [0.6, 1.3], 0.9], ["tussock", [1, 2], [0.9, 1.6], 0.8], ["flower", [0, 1], [0.8, 1.5], 0.7], ["tuft", [1, 2], [1.4, 2.4], 0.6]],
  hardy: [["agave", [1, 2], [0, 0.6], 1], ["succulent", [1, 2], [0.5, 1.1], 0.8], ["tussock", [1, 2], [0.6, 1.4], 0.8], ["tuft", [1, 2], [1.0, 2.0], 0.6]],
  ash: [["tuft", [1, 2], [0, 0.6], 1], ["tussock", [0, 1], [0.5, 1.1], 0.5]],
  hedge: [["bush", [2, 4], [0, 0], 1], ["shrub", [1, 2], [1.0, 1.8], 0.85], ["flower", [1, 2], [1.4, 2.4], 0.7], ["tuft", [2, 3], [1.8, 3.2], 0.6], ["leaf", [1, 2], [1.6, 3.0], 0.5]],
  green: [["shrub", [1, 2], [0, 0.5], 1], ["weed", [1, 2], [0.4, 1.0], 0.85], ["tussock", [1, 2], [0.5, 1.2], 0.85], ["grass", [1, 2], [0.7, 1.4], 0.75], ["flower", [1, 2], [0.6, 1.3], 0.7]],
  lawn: [["grass", [1, 2], [0, 0.6], 1], ["weed", [1, 1], [0.3, 0.8], 0.85], ["flower", [1, 2], [0.3, 0.9], 0.85], ["tussock", [1, 1], [0.6, 1.1], 0.7], ["tuft", [0, 1], [0.7, 1.1], 0.5]],
  edge: [["leaf", [1, 2], [0, 0.5], 1], ["tuft", [1, 2], [0.3, 0.9], 0.85], ["leaf", [0, 1], [0.5, 1.1], 0.5]],
  shore: [["tussock", [1, 1], [0, 0.4], 1], ["grass", [2, 3], [0.2, 0.8], 1], ["weed", [1, 1], [0.4, 0.9], 0.8], ["flower", [0, 1], [0.5, 1.0], 0.6], ["tuft", [0, 1], [0.6, 1.1], 0.5]],
  dry: [["succulent", [1, 1], [0, 0.4], 1], ["agave", [0, 1], [0.4, 0.9], 0.6], ["tuft", [1, 2], [0.6, 1.3], 0.65], ["tussock", [0, 1], [0.7, 1.3], 0.5]],
};
// round 9: clumps further apart and fewer of them; no edge sprinkles
// round 10: more clumps where the ground allows (the shore, the greens, the cliff feet and the dry belt), still clumps apart
// round 11 (the round-10 judge: "total ~350-450 pieces, clustered"; every zone but the shore ran out of candidates, the shore
// hit its cap): clumps closer together in every zone, the shore's cap up, and the lawn tiles' edges planted again (a low
// grass-and-leaf group straddling each edge, "to mask the hard edges")
const SEP = { wall: 3.2, cliff: 4.2, rock: 4.5, edge: 2.4, lawn: 3.4, green: 3.6, shore: 3.3, dry: 4.5, ash: 5.5, pocket: 5 };
const CAP = { wall: 50, cliff: 30, rock: 24, edge: 26, lawn: 30, green: 40, shore: 75, dry: 30, ash: 16, pocket: 30 };
const MIN_H = 0.36;                                    // no plant drawn shorter (about half a worm)
const FLORA_TOP = 27;                                  // bare ash and rock above
// the height ramp: [y, colour] (the plants' tint drawn as colour x texel luminance / 0.5)
export const FLORA_RAMP = [[0, "#6c9c40"], [6, "#6a9a3e"], [10, "#7a9846"], [14, "#8c9c52"], [18, "#a09f62"], [22, "#a59f80"], [27, "#9c998c"]];
const LOW_ONLY = new Set(["lawn", "edge", "shore"]);
// round 10: the trails' outer-kerb pockets: this far from a trail's centreline (past the kerb band and the plants' 0.5 pad)
const POCKET = [6.8, 11];
const HARDY_SLOPE = 48;
const HARDY = new Set(["succulent", "agave", "tuft", "tussock", "grass"]);   // walkable ground: nothing over 0.65 tall
const LUSH_Y = 14;
const SAND_Y = 4;                                     // under this the slopes are the sand ring, not lava rock                                    // masses above this are hardy (agave and grass), not bushes
const HEDGE_AT = 1.5;                                 // a hedge bush's centre from the wall (its footprint ~0.7 from it)

const hx = (c) => [1, 3, 5].map((i) => parseInt(c.slice(i, i + 2), 16));
const toHex = (v) => "#" + v.map((x) => Math.max(0, Math.min(255, Math.round(x))).toString(16).padStart(2, "0")).join("");
/** The ramp's colour at height y, jittered (value +-8%, a little warmth), darker and greyer at a clump's rim (f over 0.55). */
export function rampTint(y, f, R) {
  let i = 0;
  while (i + 1 < FLORA_RAMP.length && FLORA_RAMP[i + 1][0] <= y) i++;
  const [y0, c0] = FLORA_RAMP[i], [y1, c1] = FLORA_RAMP[Math.min(i + 1, FLORA_RAMP.length - 1)];
  const t = y1 > y0 ? Math.max(0, Math.min(1, (y - y0) / (y1 - y0))) : 0;
  const a = hx(c0), b = hx(c1), c = a.map((v, k) => v + (b[k] - v) * t);
  const v = 1 + (R() - 0.5) * 0.16, warm = (R() - 0.5) * 10, rim = f > 0.55 ? 0.9 : 1;
  const grey = (c[0] + c[1] + c[2]) / 3, sat = f > 0.55 ? 0.85 : 1;
  return toHex(c.map((x, k) => (grey + (x - grey) * sat) * v * rim + (k === 0 ? warm : k === 2 ? -warm : 0)));
}

export async function floraPass(ctx) {
  const { call } = ctx, R = rng(20261216);
  const stats = { clusters: {}, pieces: 0, byKind: {}, byBase: {}, byZone: {}, rejected: {}, candidates: {}, edgePoints: 0 };
  const rej = (why) => { stats.rejected[why] = (stats.rejected[why] ?? 0) + 1; };
  const ids = {};
  for (const [kind, list] of Object.entries(FLORA)) for (const p of list) {
    const row = (await call("scenery_catalog", { bases: [p.base], roles: ["scenery"], search: p.resource, limit: 10 })).json.list.find((r) => r.resource === p.resource);
    if (!row) throw new Error(`no ${p.resource} in ${p.base}`);
    const sz = row.size ?? row.meshSize ?? [1, 1, 1];
    (ids[kind] ??= []).push({ ...p, id: row.example.id, sc: row.example.scale ?? [1, 1, 1], r: 0.5 * Math.max(sz[0], sz[2]), h: sz[1] });
  }
  const sample = async (pts) => {
    const res = [];
    for (let i = 0; i < pts.length; i += 3500) res.push(...(await call("surface_sample", { points: pts.slice(i, i + 3500), units: "map", step: 0.8 })).json.samples);
    return res;
  };
  // the rock already placed (its footprints: plants grow round them, not inside them)
  const rocks = [];
  for (const q of ["_dtl", "_cpl", "_slb"]) for (const d of (await call("list_scenery", { search: q, units: "map", limit: 2000 })).json.details) {
    const s = d.scale ?? [1, 1, 1];
    rocks.push({ x: d.at[0], y: d.at[1], z: d.at[2], r: 0.7 * 1.55 * Math.max(Math.abs(s[0]), Math.abs(s[2])), h: 2.05 * Math.abs(s[1]) });
  }
  const inRock = (x, z, pad = 0) => rocks.some((k) => Math.hypot(k.x - x, k.z - z) < k.r * 0.85 + pad);
  const lava = (x, z, m) => onTongue(x, z, m) || Math.hypot(x - T.LAKE.c[0], z - T.LAKE.c[1]) < T.LAKE.R + 2 + m;
  // ---- candidate centres on a 1.5 grid
  const grid = [];
  for (let x = -114; x <= 114; x += 1.5) for (let z = -114; z <= 114; z += 1.5) {
    if (T.rhoAt(x, z) < T.RC + 10) continue;
    grid.push([x + (R() - 0.5) * 0.9, z + (R() - 0.5) * 0.9]);
  }
  const gs = await sample(grid);
  const pts = [];
  // round 10: the hardy zones (dry, ash, the trail pockets) take ground up to HARDY_SLOPE (succulents and grass cling to steeper
  // ash than the lush recipes); every other zone keeps its own limit under 42
  grid.forEach(([x, z], i) => { const g = gs[i]; if (g && g.y > WATER + 0.6 && g.y < FLORA_TOP && g.slope < (g.y < SAND_Y ? 55 : HARDY_SLOPE)) pts.push({ x, z, g }); });
  // cliff feet: the ground 2.5 uphill (against the horizontal normal) is a steep face
  const low = pts.filter((p) => p.g.y < 30);
  const up = await sample(low.map((p) => { const n = p.g.normal, l = Math.hypot(n[0], n[2]) || 1; return [p.x - n[0] / l * 2.5, p.z - n[2] / l * 2.5]; }));
  low.forEach((p, i) => { if (up[i] && up[i].slope > 46 && up[i].y > p.g.y + 1) p.cliff = true; });
  const bigRocks = rocks.filter((k) => k.h >= 1.6 && k.y < 26);
  // ---- the lawn tiles' edges: grass (0) or olive (2) cells beside another material on the same surface (1.25 grid)
  const edgeCands = [];
  {
    const S = 1.25, mg = [];
    for (let x = -100; x <= 100; x += S) for (let z = -100; z <= 100; z += S) { const rho = T.rhoAt(x, z); if (rho > T.RC + 10 && rho < 112) mg.push([x, z]); }
    const mat = new Map(), key = (x, z) => `${x.toFixed(2)},${z.toFixed(2)}`;
    for (let i = 0; i < mg.length; i += 4000) {
      const r = (await call("surface_material", { points: mg.slice(i, i + 4000) })).json.samples;
      r.forEach((s, k) => mat.set(key(...mg[i + k]), s));
    }
    const lawnMat = (m) => m === 0 || m === 2;
    for (const [x, z] of mg) {
      const s = mat.get(key(x, z));
      if (!s || !lawnMat(s.material) || s.y < 3 || s.y > 10) continue;
      for (const [dx, dz] of [[S, 0], [0, S], [-S, 0], [0, -S]]) {
        const t = mat.get(key(x + dx, z + dz));
        if (t && !lawnMat(t.material) && Math.abs(t.y - s.y) < 1) edgeCands.push({ x: x + dx / 2, z: z + dz / 2 });
      }
    }
    stats.edgePoints = edgeCands.length;
  }
  const es = await sample(edgeCands.map((e) => [e.x, e.z]));
  const cands = [];
  edgeCands.forEach((e, i) => {
    const g = es[i];
    if (!g || g.slope > 30) return;
    if (lava(e.x, e.z, 1) || inRock(e.x, e.z) || keepOutFlora(e.x, e.z, 0.5, 0.5, 0, ctx.spawns, 0.2)) return;
    stats.candidates.edge = (stats.candidates.edge ?? 0) + 1;
    cands.push({ x: e.x, z: e.z, g, zone: "edge", w: (0.9 + 0.3 * T.noise(e.x * 0.11, e.z * 0.11, 919)) * (0.7 + 0.3 * R()) });
  });
  for (const p of pts) {
    const { x, z, g } = p;
    if (lava(x, z, 1.5) || inRock(x, z)) continue;
    if (keepOutFlora(x, z, 1.0, 1.0, 0, ctx.spawns, 0.4)) continue;
    const wallD = Math.min(...T.CASTLES.map((c) => T.footDist(c, x, z, 0)));
    const tn = nearestTrail(x, z);
    const rockD = Math.min(Infinity, ...bigRocks.map((k) => Math.hypot(k.x - x, k.z - z) - k.r));
    const n = T.noise(x * 0.07, z * 0.07, 733);
    let zone = null, w = 0;
    if (wallD > 1.2 && wallD < 2.2 && g.y < 14 && g.slope < 35) { zone = "wall"; w = 1.5 - wallD * 0.1; }
    else if (tn.d > POCKET[0] && tn.d < POCKET[1] && g.slope >= 20 && g.slope < 46 && g.y > 4 && g.y < 24 && wallD > 3) { zone = "pocket"; w = (1.2 - g.y / 60) * (n > -0.3 ? 1 : 0.4); }
    else if (p.cliff && g.slope < 38 && wallD > 3) { zone = "cliff"; w = 1.3 - g.y / 60; }
    else if (rockD > 0 && rockD < 2.5 && g.y < 26 && g.slope < 38) { zone = "rock"; w = 1.15 - g.y / 60; }
    else if (g.y >= 4 && g.y < 9.5 && g.slope < 24) { zone = "lawn"; w = (n > -0.35 ? 1 : 0.35) * 0.95; }
    else if (g.y >= 3.5 && g.y < 12 && g.slope < 40) { zone = "green"; w = (n > -0.15 ? 1 : 0.2) * (1.05 - (g.y - 3.5) / 20); }
    else if (g.y < 3.5 && g.slope < 55) { zone = "shore"; w = (0.45 + 0.45 * (g.y - WATER - 0.6) / 2.9) * (n > -0.1 ? 1 : 0.25); }
    else if (g.y >= 12 && g.y < 20 && g.slope < HARDY_SLOPE) { zone = "dry"; w = 0.75 * (1 - (g.y - 12) / 16) * (n > -0.05 ? 1 : 0.2); }
    else if (g.y >= 20 && g.y < FLORA_TOP && g.slope < 46) { zone = "ash"; w = 0.45 * (1 - (g.y - 20) / 9) * (n > 0.1 ? 1 : 0.15); }
    if (!zone) continue;
    stats.candidates[zone] = (stats.candidates[zone] ?? 0) + 1;
    cands.push({ x, z, g, zone, w: w * (0.65 + 0.35 * R()), wallD, tn });
  }
  // round 10: a pocket is on the trail's OUTER (downhill) side: the bed at the nearest centreline point stands over it
  {
    const pk = cands.filter((c) => c.zone === "pocket"), bed = await sample(pk.map((c) => c.tn.p));
    pk.forEach((c, i) => { if (!bed[i] || bed[i].y < c.g.y + 0.6) c.w = 0; });
    stats.candidates.pocketOuter = pk.filter((c) => c.w > 0).length;
  }
  cands.sort((a, b) => b.w - a.w);
  const centres = [];
  for (const c of cands) {
    if (c.w < 0.12 || (stats.clusters[c.zone] ?? 0) >= CAP[c.zone]) continue;
    // edge groups are small: they keep 2.2 from each other and only 1.6 from other clusters
    if (centres.some((o) => Math.hypot(o.x - c.x, o.z - c.z) < ((o.zone === "edge") !== (c.zone === "edge") ? 1.6 : Math.min(SEP[o.zone], SEP[c.zone])))) continue;
    centres.push(c); stats.clusters[c.zone] = (stats.clusters[c.zone] ?? 0) + 1;
  }
  // round 9: the budget is shared out by zone in turn (the walls' hedges, the lush shore, the greens and lawns, then the
  // cliff feet, rock bases and the hardy belt), each zone's best sites first, so no zone takes it all
  {
    const ORDER = ["wall", "shore", "green", "lawn", "pocket", "cliff", "rock", "dry", "ash", "edge"], byZ = new Map(ORDER.map((z) => [z, []]));
    for (const c of centres) byZ.get(c.zone)?.push(c);
    const out = [];
    for (let k = 0; out.length < centres.length; k++) for (const z of ORDER) { const c = byZ.get(z)[k]; if (c) out.push(c); }
    centres.splice(0, centres.length, ...out);
  }
  // ---- members
  const recipeOf = (c) => c.zone === "wall" ? "hedge" : (c.zone === "cliff" || c.zone === "rock") ? (c.g.y < LUSH_Y ? "mass" : c.g.y < 20 ? "hardy" : "ash") : c.zone;
  const clusters = centres.map((c) => {
    const recipe = RECIPES[recipeOf(c)], mem = [];
    // a hedge runs along the wall: its bushes step along the wall's tangent; the rest fans out away from the wall
    let tx = 1, tz = 0, inx = 0, inz = 0, castle = null;
    if (c.zone === "wall") {
      castle = T.CASTLES.reduce((a, k) => (T.footDist(k, c.x, c.z, 0) < T.footDist(a, c.x, c.z, 0) ? k : a));
      const e = 0.3, d0 = T.footDist(castle, c.x, c.z, 0);
      const gx = (T.footDist(castle, c.x + e, c.z, 0) - d0) / e, gz = (T.footDist(castle, c.x, c.z + e, 0) - d0) / e, gl = Math.hypot(gx, gz) || 1;
      inx = -gx / gl; inz = -gz / gl; tx = -inz; tz = inx;
    }
    const maxR = Math.max(...recipe.map((r) => r[2][1]), 1);
    for (const [kind, [n0, n1], [r0, r1], keep] of recipe) {
      const n = n0 + Math.floor(R() * (n1 - n0 + 1));
      for (let i = 0; i < n; i++) {
        if (R() > keep) continue;
        let x, z;
        if (c.zone === "wall" && kind === "bush") { const d = (i - (n - 1) / 2) * 1.35 + (R() - 0.5) * 0.3; x = c.x + tx * d; z = c.z + tz * d; }
        else if (c.zone === "wall") {
          const a = Math.atan2(-inz, -inx) + (R() - 0.5) * 2.2, d = r0 + (r1 - r0) * Math.sqrt(R()); x = c.x + Math.cos(a) * d; z = c.z + Math.sin(a) * d;
        } else { const a = R() * Math.PI * 2, d = r0 + (r1 - r0) * Math.sqrt(R()); x = c.x + Math.cos(a) * d; z = c.z + Math.sin(a) * d; }
        // size and tint fall off outward
        const f = Math.min(1, Math.hypot(x - c.x, z - c.z) / maxR);
        mem.push({ x, z, kind, f, s: (0.85 + R() * 0.35) * (1 - 0.4 * f) });
      }
    }
    // seat each hedge bush against the wall (HEDGE_AT from the footprint)
    if (castle) for (const m of mem) if (m.kind === "bush") for (let it = 0; it < 6; it++) {
      const step = T.footDist(castle, m.x, m.z, 0) - HEDGE_AT;
      if (Math.abs(step) < 0.05) break;
      m.x += inx * step; m.z += inz * step;
    }
    return { c, mem, castle };
  });
  const ms = await sample(clusters.flatMap((k) => k.mem.map((m) => [m.x, m.z])));
  const room0 = ctx.floraMax ?? (process.env.DTL_FLORA_MAX ? +process.env.DTL_FLORA_MAX : Infinity);
  const byBase = new Map();
  let room = room0, k0 = 0;
  for (const cl of clusters) {
    const list = [];
    const zone = cl.c.zone;
    for (let i = 0; i < cl.mem.length; i++) {
      const m = cl.mem[i], g = ms[k0 + i];
      if (!g || g.y < WATER + 0.5) { rej("water"); continue; }
      let kind = m.kind;
      // bare faces stay bare: nothing over 42 degrees, but for low grass on the sand slopes just over the beach (under 55)
      if (g.slope > 42 && !(g.y < SAND_Y && g.slope <= 55 && ["tuft", "leaf", "tussock"].includes(kind)) && !(["dry", "ash", "pocket"].includes(zone) && g.slope <= HARDY_SLOPE && HARDY.has(kind))) { rej("bare face (over 42 degrees)"); continue; }
      // no bush out on the flat beach (the castle walls count as a steep face uphill: those are the hedges' job)
      if (kind === "bush" && zone !== "wall" && g.y < 3.5 && g.slope < 15) kind = "shrub";
      // walkable ground gets low plants only; a bush only at a wall, a cliff foot or a rock base (never on an open slope or sand)
      if (LOW_ONLY.has(zone) && (kind === "bush" || kind === "shrub" || kind === "agave" || kind === "succulent")) kind = "leaf";
      if (kind === "bush" && !(zone === "wall" || zone === "cliff" || zone === "rock")) kind = "shrub";
      if (zone === "dry" && !["agave", "succulent", "tuft", "tussock"].includes(kind)) kind = "tuft";
      // round 10: the pockets high up are hardy (no weed or flower over 16)
      if (zone === "pocket" && g.y > 16 && (kind === "weed" || kind === "flower")) kind = "tussock";
      if (zone === "ash" && kind !== "tussock") kind = "tuft";
      // round 9: the low sprouts only on the lawns (elsewhere they read as specks)
      if (kind === "leaf" && zone !== "lawn") kind = "grass";
      const opts = ids[kind], p = opts[Math.floor(R() * opts.length)];
      let mul = (p.mul ?? 1) * m.s * (kind === "bush" ? 0.85 + R() * 0.4 : 1);
      // a hedge bush's footprint must clear the plants' wall keep-out: shrink a big one to fit its seat
      if (zone === "wall" && kind === "bush" && p.r * mul > HEDGE_AT - FLORA_WALL - 0.08) mul = (HEDGE_AT - FLORA_WALL - 0.08) / p.r;
      // round 9: no specks: at least MIN_H tall (walkable ground still caps it at 0.65)
      if (p.h * mul < MIN_H) mul = MIN_H / p.h;
      const rad = p.r * mul, height = p.h * mul;
      if (LOW_ONLY.has(zone) && height > 0.65) { rej("too tall for walkable ground"); continue; }
      if (lava(m.x, m.z, rad + 0.5)) { rej("lava"); continue; }
      if (inRock(m.x, m.z, -0.2)) { rej("in a rock"); continue; }
      const why = keepOutFlora(m.x, m.z, rad, rad, 0, ctx.spawns, 0.5);
      if (why) { rej(why); continue; }
      // round 9: one colour ramp by height (lush, scrub, straw, ash), jittered per copy, darker and greyer toward the rim
      const tint = UNTINTED.has(kind) ? null : rampTint(g.y, m.f, R);
      list.push({ base: p.base, kind, copy: { id: p.id, xz: [+m.x.toFixed(2), +m.z.toFixed(2)], seat: g.slope > 30 ? 0.3 : g.slope > 18 ? 0.22 : 0.12,
        rot: [Math.round((R() - 0.5) * (kind === "bush" ? 6 : 10)), Math.round(R() * 360), Math.round((R() - 0.5) * (kind === "bush" ? 6 : 10))],
        scale: p.sc.map((v) => +(v * mul).toFixed(3)), ...(tint ? { tint } : {}) } });
    }
    k0 += cl.mem.length;
    if (list.length > room) { rej("over the detail budget"); continue; }
    room -= list.length;
    for (const it of list) {
      if (!byBase.has(it.base)) byBase.set(it.base, []);
      byBase.get(it.base).push(it.copy);
      stats.byKind[it.kind] = (stats.byKind[it.kind] ?? 0) + 1;
      stats.byBase[it.base] = (stats.byBase[it.base] ?? 0) + 1;
      stats.byZone[zone] = (stats.byZone[zone] ?? 0) + 1;
    }
  }
  for (const [base, copies] of byBase) for (let i = 0; i < copies.length; i += 200) {
    const r = (await call("copy_base_details", { base, allowOtherTheme: true, units: "map", tag: "flo", copies: copies.slice(i, i + 200) })).json;
    stats.pieces += r.placed.length;
  }
  ctx.say?.("flora", JSON.stringify({ clusters: stats.clusters, pieces: stats.pieces, byKind: stats.byKind, byZone: stats.byZone, edgePoints: stats.edgePoints }));
  return stats;
}
