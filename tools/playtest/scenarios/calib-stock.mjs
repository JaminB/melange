// calib-stock.mjs: the calibration reference of the Mentat build: the game's own CPU1..CPU5, measured offline in equal duels
// (DESIGN 3.6.2 step 1). Every Mentat level is tuned to it (mentat-calibrate, fit half) and tested against it
// (gt-calib-equiv, held-out half).
//
//   node calib-stock.mjs catalogue --dir <data dir> [--extra-seeds n]   write (or extend) catalogue.json; frozen set-ups stay
//   node calib-stock.mjs run --dir <data dir> --out <run dir> --build <dist> [--insts W,A|B] [--only <regex>] ...
//                            play its stock arm through mentat-bench (resumable: run it again)
//
// The catalogue holds whole rules documents, so every reader plays identical set-ups. A set-up is a map, a wind seed
// ([CpuTest] Seed: the spawns and the wind), a mirror (the second team starts) and a scheme; the level is the arm's. Cells
// (map, wind seed) are dealt to the fit or the held-out half, both mirrors together, the same for every level.
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { fileURLToPath } from "node:url";

export const LEVELS = [1, 2, 3, 4, 5];
// DESIGN 3.6.2 names 3 wind seeds; a match lasts 10 to 20 turns, so 1000 turns per level take 6
export const PHASE1_SEEDS = [101, 102, 103, 104, 105, 106];
export const DEFAULT_STYLE = "vanilla/FE.Scheme.Beginner"; // GS.DefaultScheme = 'Beginner' (docs/re/arsenal.json defaultScheme)
const WT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../../..").replace(/\\/g, "/");

/** The catalogue's identity: the sha256 of everything in it but the hash. */
export function catalogueHash(cat) {
  const { sha256, ...rest } = cat;
  return crypto.createHash("sha256").update(JSON.stringify(rest)).digest("hex");
}
export function readCatalogue(file) {
  const cat = JSON.parse(fs.readFileSync(file, "utf8"));
  if (catalogueHash(cat) !== cat.sha256) throw new Error(`${file}: its content does not match its hash`);
  return cat;
}
/** The two schemes' weapon entries. all-items: every panel item; the default style's ammo where it gives any, else 2. */
export function allItems(arsenal) {
  const w = {};
  for (const i of arsenal.items) {
    if (!i.panelItem || ["SkipGo", "Surrender"].includes(i.schemeKey)) continue; // those two ignore the style
    const a = i.defaultScheme?.Ammo;
    w[i.schemeKey] = { ammo: a ? a : 2, delay: 0 };
  }
  return w;
}
const doc = ({ scheme, weapons }, level) => ({
  format: "melange-rules-1", mode: DEFAULT_STYLE, ...(scheme ? { scheme } : {}), ...(weapons ? { weapons } : {}),
  teams: { spawns: "engine", ai: [["House Varkesh", 1], ["House Morvane", 2]].map(([name, side]) => ({ level, name, persona: "neutral", seed: 7000 + side, side, worms: 4 })) },
});
/** One set-up at one level, as mentat-bench plays it. arm "stock" is the reference; a Mentat arm passes its own. */
export function benchSetup(cat, s, level, arm = "stock") {
  return { id: `L${level}-${s.id}`, starter: "level", arm, map: s.map, windSeed: s.windSeed, mirror: s.mirror, scheme: s.scheme, levels: [level, level],
    teams: { 0: { level }, 1: { level } }, rules: doc(cat.schemes[s.scheme], level), maxTurns: cat.maxTurns, stopAtSuddenDeath: true,
    // HoldEnd keeps a decided match from ending; the results guard still kills at WaitingUnload or the results screen
    guards: "on,matchStarted,allowKills,allowWater,allowEnd,freezeSec=90", minutes: 45 };
}

export function buildCatalogue({ maps, arsenal, seeds = PHASE1_SEEDS, previous = null }) {
  const cat = previous ?? {
    id: "mentat-calibration", version: 1, levels: LEVELS, wormsPerTeam: 4, maxTurns: 60, maps,
    schemes: { default: { mode: DEFAULT_STYLE, weapons: null }, allItems: { mode: DEFAULT_STYLE, weapons: allItems(arsenal), scheme: { WindMaxStrength: 10 } } }, // the default style has no wind: this scheme brings the full wind
    mirrorMeans: "the second team starts ([CpuTest] StartAlly=1)", setups: [],
  };
  const have = new Set(cat.setups.map((s) => s.id));
  // seeds first, so that a bench stopped early has played every map about equally often
  for (const windSeed of seeds) cat.maps.forEach((m, i) => {
    const j = windSeed - 101, phase = PHASE1_SEEDS.includes(windSeed) ? 1 : 2;
    for (const mirror of [false, true]) {
      const id = `${m.key.replace(/^Multi\./, "")}-w${windSeed}-m${mirror ? 1 : 0}`;
      if (have.has(id)) continue;
      cat.setups.push({ id, map: m.key, windSeed, mirror, scheme: (i + j) % 3 === 0 ? "allItems" : "default", half: phase === 2 || (i + j) % 2 === 0 ? "held-out" : "fit", phase });
    }
  });
  cat.sha256 = catalogueHash(cat);
  return cat;
}

async function main() {
  const a = process.argv.slice(2), cmd = a[0];
  const opt = (n, d) => { const i = a.indexOf(`--${n}`); return i >= 0 ? a[i + 1] : d; };
  const dir = opt("dir"), file = `${dir}/catalogue.json`;
  if (cmd === "catalogue") {
    const previous = fs.existsSync(file) ? readCatalogue(file) : null;
    const extra = Number(opt("extra-seeds", 0));
    const cat = buildCatalogue({ previous, maps: previous ? previous.maps : JSON.parse(fs.readFileSync(opt("maps"), "utf8")), arsenal: JSON.parse(fs.readFileSync(`${WT}/docs/re/arsenal.json`, "utf8")),
      seeds: Array.from({ length: PHASE1_SEEDS.length + extra }, (_, k) => 101 + k) });
    fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(file, JSON.stringify(cat, null, 1) + "\n");
    console.log(JSON.stringify({ file, setups: cat.setups.length, sha256: cat.sha256 }));
  } else if (cmd === "run") {
    const { runBench } = await import("./mentat-bench.mjs");
    const cat = readCatalogue(file), out = opt("out"), only = opt("only") ? new RegExp(opt("only")) : null;
    const maxPhase = Number(opt("phase", 1)), levels = String(opt("levels", LEVELS.join())).split(",").map(Number);
    // the levels take turns, so a bench that is stopped early leaves them about equal
    const setups = cat.setups.filter((s) => s.phase <= maxPhase).flatMap((s) => levels.map((l) => benchSetup(cat, s, l))).filter((s) => !only || only.test(s.id));
    fs.mkdirSync(out, { recursive: true });
    const bench = `${out}/bench-catalogue.json`;
    fs.writeFileSync(bench, JSON.stringify({ id: "calib-stock", catalogue: cat.sha256, setups }));
    const r = await runBench({ catalogue: bench, out, insts: String(opt("insts", "W")).split(","), build: opt("build"), worktree: opt("worktree", WT), agent: "calib-stock",
      maxMatches: Number(opt("max-matches", Infinity)), retries: Number(opt("retries", 3)), minutes: 45, yieldSec: Number(opt("yield", 10)), waitSec: 3600 });
    console.log(JSON.stringify({ ...r, left: r.left.length }));
    process.exit(0);
  } else { console.error("calib-stock.mjs catalogue | run"); process.exit(2); }
}
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) await main();
