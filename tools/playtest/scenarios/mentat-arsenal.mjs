// mentat-arsenal.mjs (gt-arsenal, DESIGN 6.2 O11): every panel item of docs/re/arsenal.json x every Mentat level, forced uses
// on an offline instance, executed through [pilot] inputs only, the effect read from the session log.
//
//   node mentat-arsenal.mjs run <tag>        play forced turns for the items in ITEMS/GROUPS at the level pair LV
//   node mentat-arsenal.mjs matrix <a,b> [passes]  runs until each item has 2 effects at both levels (3 passes per item)
//   node mentat-arsenal.mjs bars <dir>...    God's quality bars from the level-6 family rows
//   node mentat-arsenal.mjs net <tag>        the LocalNet pair: each family forced for 4 AI turns (both owners), pt desync
//   node mentat-arsenal.mjs analyze <dir>... classify every forced turn in the saved logs of run dirs, print the matrix
//
// env (run): LV=3,6 (the two levels a match has; team 0 plays the first)  GRP=shells,strikes,... (default all)  ITEMS=kWeaponX,..
//   STANCE=here (shoot from where the worm stands: for a rerun of an item whose walk used up the turn)
//   ATT=3 attempts per item and level before the item is left (the analysis decides what counts)  SEED=424200  INST=W (else any)
//   BUILD=<core dist dir>  MOD=<mentat mod dir, a copy made by prepareMod>  OUT=<dir for run-<tag>>  ITEMMIN=14 (minutes an item may take)
// Every use is a turn with MENTAT_TEST.exec{weapon = item} (both teams, alternate turns). Melee and placed items run in a Quick
// Game Test with `level.test.placeWorm` parking an enemy beside the user (prepared positions). SaveSandbox is on (pt deploy
// profile), [Wormsign] Record=0, shot names start with "gt-arsenal-". The lease guards are pt's: on,matchStarted,allowKills.
import { execFileSync } from "child_process";
import fs from "fs";
import path from "path";
import { fileURLToPath } from "url";

const E = process.env;
const HERE = path.dirname(fileURLToPath(import.meta.url));
const PT = path.resolve(HERE, "../pt.mjs");
const TE = E.TESTENV || "C:/Users/Jamin/Desktop/WUMFix/testenv";
const BUILD = E.BUILD || "C:/Users/Jamin/Desktop/melange-wt-m21-gt-regression/dist-va-gtreg";
const SCR = E.SCRATCH || "C:/Users/Jamin/AppData/Local/Temp/claude/s/343997517918/scratchpad/ai/gtarsenal";
const PLUGIN_MOD = E.PLUGIN_MOD || "C:/Users/Jamin/Desktop/melange-plugins-gt-arsenal/plugins/mentat/mod";
const PROBE = E.PROBE_MOD || "C:/Users/Jamin/Desktop/melange-private-mentat-harness/testmods/va-probe";

// ---------------------------------------------------------------- the 39 panel items by family group
export const GROUPS = {
  shells: ["kWeaponBazooka", "kWeaponGrenade", "kWeaponClusterGrenade", "kWeaponHolyHandGrenade", "kWeaponBananaBomb",
    "kWeaponGasCanister", "kWeaponFactoryWeapon", "kWeaponPoisonArrow"],
  strikes: ["kWeaponAirstrike", "kWeaponSuperAirstrike", "kWeaponConcreteDonkey", "kWeaponFatkins", "kWeaponAlienAbduction",
    "kWeaponHomingMissile", "kUtilityBinoculars", "kUtilityGirder"],
  guns: ["kWeaponShotgun", "kWeaponSniperRifle"],
  close: ["kWeaponBaseballBat", "kWeaponFirePunch", "kWeaponProd", "kWeaponNoMoreNails", "kWeaponDynamite", "kWeaponLandmine",
    "kWeaponSentryGun"],
  walkers: ["kWeaponSheep", "kWeaponSuperSheep", "kWeaponOldWoman", "kWeaponScouser", "kWeaponStarburst"],
  flight: ["kUtilityNinjaRope", "kUtilityParachute", "kUtilityJetpack"],
  util: ["kUtilitySkipGo", "kUtilityChangeWorm", "kUtilityBubbleTrouble", "kUtilityRedbull", "kWeaponFlood"],
  surr: ["kUtilitySurrender"],
};
export const ALL_ITEMS = Object.values(GROUPS).flat();
// test switches an item needs besides the forced weapon (the girder only builds where it has a use: its lab pose)
const EXTRA = { kUtilityGirder: ",girderLab=true" };
// the family tasks' own test turns: a rope or a flight to a place a plan reaches (the forced item alone rarely finds a use on level ground)
const TESTTURN = {
  kUtilityNinjaRope: (seed) => `,rope={seed=${seed},min=100,max=300}`,
  kUtilityJetpack: (seed) => `,flight={kind="jet",seed=${seed},dist=450,min=120}`,
  kUtilityParachute: (seed) => `,flight={kind="lift",seed=${seed},dist=450,min=120}`,
};
const TESTMODE = new Set(["close", "flight"]);   // Quick Game Test: enemies parked beside the user (close); a map with a nav graph (flight: the rope and the flights plan on it)

// ---------------------------------------------------------------- reading a session log: one record per turn
// Lines are the session's events.jsonl. Returns {turns: Map(index -> record)}; a record has the Mentat lines of the turn
// (team, level, did, used/arsenal verdicts, family lines) and the game's own events inside it.
const COUNT = ["Weapon.Fired", "GameLogic.DecrementInventory", "Explosion", "Worm.Damaged", "Damage.Impulse", "Land.NewShape",
  "Payload.Launched", "Airstrike.UpdateInfo", "LogicEntity.Created", "Weapon.ActivateAccessory", "Weapon.Selected", "Team.Surrender",
  "GameLogic.AboutToWaterRise", "Worm.Jump", "Payload.Detonate", "GameLogic.ActivateNextWorm"];
export function readTurns(text) {
  const turns = new Map();
  let cur = null;
  const rec = (n) => { if (!turns.has(n)) turns.set(n, { turn: n, ev: {}, game: {}, lines: [], team: null, level: null, did: "", item: null }); return turns.get(n); };
  for (const line of text.split("\n")) {
    if (!line) continue;
    let d;
    try { d = JSON.parse(line); } catch { continue; }
    if (d.cat === "game") {
      if (d.msg === "turn_start") cur = rec(d.data.turn);
      else if (d.msg === "turn_end") { if (cur) cur.ended = true; }
      else if (cur) cur.game[d.msg] = (cur.game[d.msg] || 0) + 1;
    } else if (d.cat === "event" && cur) {
      const nm = d.data?.name;
      if (COUNT.includes(nm)) cur.ev[nm] = (cur.ev[nm] || 0) + 1;
    } else if (d.cat === "mod" && typeof d.msg === "string" && d.msg.startsWith("[mentat]")) {
      const m = d.msg.slice(9);
      let x;
      if ((x = /^inputs: turn (\d+) team (\d+) level (\d+) think (-?\d+) first (\S+) overrun -?\d+: (.*)$/s.exec(m))) {
        const r = rec(+x[1]); r.team = +x[2]; r.level = +x[3]; r.did = x[6]; r.thinkMs = +x[4];
        const s = /select (k\w+)/.exec(x[6]); if (s) r.item = s[1];
      } else if ((x = /^used: turn (\d+) team (\d+) (k\w+) ammo (\S+) -> (\S+), appeared: (\S+) level (\d+) \[(ok|no effect seen)\]/.exec(m))) {
        const r = rec(+x[1]); r.used = { item: x[3], appeared: x[6], ok: x[8] === "ok" };
      } else if ((x = /^arsenal: turn (\d+) team (\d+) (k\w+): (.*?) level (\d+)(?: \[(ok|no effect seen)\])?$/s.exec(m))) {
        const r = rec(+x[1]); r.arsenal = { item: x[3], text: x[4], ok: x[6] === "ok" ? true : x[6] ? false : null };
        if (!r.item) r.item = x[3];
      } else if ((x = /^(cursor-result|cursor|rope|rope-after|flight|walker|decision|plan|another plan|error|lua error): (.*)$/s.exec(m))) {
        const j = x[2].startsWith("{") ? (() => { try { return JSON.parse(x[2]); } catch { return null; } })() : null;
        const t = j?.turn;
        if (x[1] === "decision") { const y = /turn (\d+) team (\d+) worm (\d+) level (\d+)/.exec(x[2]); if (y) { const r = rec(+y[1]); r.team ??= +y[2]; r.level ??= +y[4]; r.decision = x[2].slice(0, 200); } }
        else if (t != null) { const r = rec(t); (r.fam ||= {})[x[1]] = j; }
        else if (cur && cur.turn != null) (cur.lines ||= []).push(m.slice(0, 200));
      }
      if (/lua error|Lua error|stack traceback/i.test(m) && cur) (cur.errors ||= []).push(m.slice(0, 300));
    }
  }
  return turns;
}

// What a forced turn did: {item, level, team, executed, effect, why}. The same function decides in the run and in the analysis.
export function classify(r, item) {
  const ev = r.ev, did = r.did || "";
  const out = { turn: r.turn, team: r.team, level: r.level, item, did: did.slice(0, 160), executed: false, effect: false, why: [] };
  const flies = item === "kUtilityParachute" || item === "kUtilityJetpack" || item === "kUtilityNinjaRope";   // judged by the family's own row
  if (!r.item && item !== "kUtilitySkipGo" && !flies) { out.why.push("item not selected"); return out; }
  if (r.item && r.item !== item && item !== "kUtilitySkipGo" && !(item === "kUtilityParachute" && r.item === "kUtilityJetpack")) { out.why.push("other item " + r.item); return out; }
  const acted = /;/.test(did) || item === "kUtilitySkipGo";
  const dec = (ev["GameLogic.DecrementInventory"] || 0) > 0;
  const hit = (ev.Explosion || 0) + (ev["Worm.Damaged"] || 0) + (ev["Damage.Impulse"] || 0) + (ev["Land.NewShape"] || 0) > 0;
  const made = (ev["LogicEntity.Created"] || 0) + (ev["Payload.Launched"] || 0) + (ev["Airstrike.UpdateInfo"] || 0) > 0;
  switch (item) {
    case "kUtilitySkipGo":
      out.executed = /\bskip\b/.test(did); out.effect = out.executed && !!r.ended; break;
    case "kUtilityChangeWorm": case "kUtilityRedbull": case "kUtilityBubbleTrouble": case "kWeaponFlood": case "kUtilitySurrender":
      out.executed = !!r.arsenal; out.effect = r.arsenal?.ok === true || (item === "kUtilitySurrender" && (r.game?.surrender > 0 || ev["Team.Surrender"] > 0)); break;
    case "kUtilityBinoculars":
      out.executed = !!(r.fam?.["cursor-result"] || r.fam?.cursor) || /bino/.test(did); out.effect = !!r.fam?.["cursor-result"] && !(r.errors?.length); break;
    case "kUtilityGirder":
      out.executed = /girder/.test(did); out.effect = out.executed && ((ev["Land.NewShape"] || 0) > 0 || (ev["LogicEntity.Created"] || 0) > 0 || !!r.fam?.cursor); break;
    case "kUtilityNinjaRope": {                     // a rope turn: the family's row says whether it hooked, swung and landed
      const row = r.fam?.rope;
      out.executed = !!row && (/hook/.test(did) || (row.shots || 0) > 0 || row.ok === true); out.effect = !!row && row.ok === true;
      if (row && !out.executed) out.why.push("rope: " + (row.why || "not played")); break;
    }
    case "kUtilityJetpack": case "kUtilityParachute": {
      const row = r.fam?.flight;
      out.executed = !!row && (item === "kUtilityJetpack" ? /select kUtilityJetpack/.test(did) : row.kind === "lift" && row.openedAt != null);
      out.effect = out.executed && row.ok === true; break;
    }
    case "kWeaponShotgun": case "kWeaponSniperRifle":
      out.executed = dec || (ev["Weapon.Fired"] || 0) > 0; out.effect = out.executed; break;      // a pellet that missed still left the gun
    default:
      out.executed = dec || (ev["Weapon.Fired"] || 0) > 0 || r.used?.ok === true;
      out.effect = out.executed && (hit || made || r.used?.ok === true || r.arsenal?.ok === true);
  }
  if (r.errors?.length) { out.why.push("lua error"); out.effect = false; }
  if (!out.executed) out.why.push("not executed");
  else if (!out.effect) out.why.push("no effect seen");
  return out;
}

// ---------------------------------------------------------------- analysis
function analyze(dirs) {
  const rows = {};     // item -> level -> {executed, effect, tried}
  const detail = [];
  for (const dir of dirs) {
    for (const f of fs.readdirSync(dir).filter((n) => /^match-.*\.events\.jsonl$/.test(n))) {
      const meta = (() => { try { return JSON.parse(fs.readFileSync(path.join(dir, f.replace(".events.jsonl", ".json")), "utf8")); } catch { return {}; } })();
      const turns = readTurns(fs.readFileSync(path.join(dir, f), "utf8"));
      for (const r of turns.values()) {
        if (r.level == null) continue;
        const item = (meta.itemOf && meta.itemOf[r.turn]) || r.item || null;
        if (!item || !ALL_ITEMS.includes(item)) continue;
        const c = classify(r, item);
        const cell = ((rows[item] ||= {})[r.level] ||= { tried: 0, executed: 0, effect: 0 });
        cell.tried++; if (c.executed) cell.executed++; if (c.effect) cell.effect++;
        detail.push({ dir: path.basename(dir), file: f, ...c });
      }
    }
  }
  return { rows, detail };
}

// ---------------------------------------------------------------- God's quality bars (spec item 3), from the family rows of level-6 turns
// strike: the cursor row's sent.err (where the strike was called at against the planned centre) <= 10; rope: miss <= 20 of the
// executed traversals; jetpack/lift: miss <= 15 of the executed flights; sheep: the walker's last place within the item's radius of
// its target (Sheep 116.8, Super 111, Old 108; the Scouser min <= 20). Each needs >= 80 %.
const RADIUS = { sheep: 116.8, super: 111, old: 108 };
function bars(dirs, level = 6) {
  const B = { strike: [], rope: [], flight: [], walker: [] };
  for (const dir of dirs) {
    for (const f of fs.readdirSync(dir).filter((n) => /^match-.*\.events\.jsonl$/.test(n))) {
      for (const r of readTurns(fs.readFileSync(path.join(dir, f), "utf8")).values()) {
        const fam = r.fam || {};
        const c = fam.cursor;
        if (c && c.level === level && ["air", "super", "fat", "donkey"].includes(c.kind) && (c.how === "done" || c.how === "placed") && c.sent && c.sent.err != null)
          B.strike.push({ kind: c.kind, err: c.sent.err, ok: c.sent.err <= 10 });
        const ro = fam.rope;
        if (ro && ro.level === level && (ro.ok === true || (ro.shots || 0) > 0) && ro.miss != null) B.rope.push({ miss: ro.miss, ok: ro.ok === true && ro.miss <= 20 });
        const fl = fam.flight;
        if (fl && fl.level === level && fl.miss != null && fl.ok === true) B.flight.push({ kind: fl.kind, miss: fl.miss, ok: fl.miss <= 15 });
        const w = fam.walker;
        if (w && w.level === level && w.dist != null) {
          if (RADIUS[w.kind]) B.walker.push({ kind: w.kind, dist: w.dist, ok: w.dist <= RADIUS[w.kind] });
        }
      }
    }
  }
  const sum = {};
  for (const [k, v] of Object.entries(B)) sum[k] = { n: v.length, ok: v.filter((x) => x.ok).length, share: v.length ? +(v.filter((x) => x.ok).length / v.length).toFixed(3) : null };
  return { sum, B };
}

// ---------------------------------------------------------------- the run (needs a pt lease)
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function run(tag) {
  const OUT = path.join(E.OUT || SCR, `run-${tag}`); fs.mkdirSync(OUT, { recursive: true });
  const log = (...m) => { const s = `[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}`; console.log(s); fs.appendFileSync(OUT + "/run.log", s + "\n"); };
  const pt = (args, t = 120) => {
    let raw = "";
    try { raw = execFileSync(process.execPath, [PT, ...args, "--timeout", String(t)], { encoding: "utf8", maxBuffer: 1 << 26, stdio: ["ignore", "pipe", "ignore"], timeout: (t + 60) * 1000 }); } catch (e) { raw = String(e.stdout || ""); }
    const l = raw.trim().split("\n").pop() || "";
    try { return JSON.parse(l); } catch { return { ok: false, raw: l.slice(0, 300) }; }
  };
  const st = (n, r) => { log(n, JSON.stringify(r).slice(0, 300)); return r; };
  const [l1, l2] = (E.LV || "3,6").split(",").map(Number), seed0 = +(E.SEED || 424200), ATT = +(E.ATT || 3);
  const want = E.ITEMS ? E.ITEMS.split(",") : (E.GRP || Object.keys(GROUPS).join(",")).split(",").flatMap((g) => GROUPS[g]);
  const groupOf = (it) => Object.keys(GROUPS).find((g) => GROUPS[g].includes(it));
  let I = E.INST || "W", L = null, SD = "", mcount = +(E.M0 || 0);
  const verb = (v) => pt(["verb", "--lease", L, "--inst", I, v], 60);
  const keys = (s, t = 90) => pt(["keys", "--lease", L, "--inst", I, "--seq", s], t);
  const lua = (c) => pt(["lua", "--lease", L, "--inst", I, "--mod", "mentat", c], 60);
  const ev = () => { try { return fs.readFileSync(SD + "/events.jsonl", "utf8"); } catch { return ""; } };
  const alive = () => fs.existsSync(`${TE}/.va/leases/lease-${L}.json`);
  const turnsOf = (at) => readTurns(ev().slice(at));

  const doc = (n, g) => {
    const three = g === "surr";
    const teams = three ? [[l1, "House Varkesh"], [l2, "House Morvane"], [l1, "House Ilvane"]] : [[l1, "House Varkesh"], [l2, "House Morvane"]];
    return { format: "melange-rules-1", name: "gt-arsenal " + tag, mode: "vanilla/FETXT.Scheme.QuickGame",
      scheme: { TurnTime: +(E.TT || 45000), RoundTime: 3600000, WormHealth: +(E.HP || 1000), AssistedShotLevel: "AssistedShot.Pro" },
      weapons: { "*": { ammo: 99, crate: 0, delay: 0 } },
      teams: { ai: teams.map(([lv, name], i) => ({ name, level: lv, persona: "neutral", seed: seed0 + n * 10 + i, worms: three ? 2 : 8 })) } };
  };
  const QUICK2 = "moveto 20 740;wait 300;key RETURN;wait 3000;key RETURN;wait 4000;key DOWN;wait 500;key RETURN;wait 2500;key RETURN";
  async function start(test, g) {
    const at = ev().length;
    if (test) for (let k = 0; k < 3; k++) {
      st("level.test", pt(["rpc", "--lease", L, "--inst", I, "level.test", JSON.stringify({ base: E.MAP || (g === "flight" ? "Multi.DinerMight" : "Multi.DesertOasis") })], 60));
      const t = Date.now();
      while (Date.now() - t < 90000) { if (JSON.stringify(pt(["turn", "state", "--lease", L], 40)).includes('"scene":"match"')) { await sleep(3000); return at; } await sleep(2000); }
    }
    else for (let k = 0; k < 3; k++) {
      keys(QUICK2, 120);
      const t = Date.now();
      while (Date.now() - t < 90000) { if (JSON.stringify(pt(["turn", "state", "--lease", L], 40)).includes('"scene":"match"')) { await sleep(3000); return at; } await sleep(2000); }
      keys("key ESCAPE;wait 1500;key ESCAPE;wait 1500");
    }
    throw Error("no match");
  }
  // an enemy parked beside each user (flat ground, level with it): the prepared position of the melee and placed items
  const PAIR = `local act=wum.game.activeWorm() local T={{},{}} local out="" local wl=(wum.game.match() or {}).waterLevel or 0 for _,w in ipairs(wum.game.worms() or {}) do if w.alive and T[w.team+1] then table.insert(T[w.team+1],w) end end local play=wum.game.turn().phase=="play" for k=1,math.min(#T[1],#T[2]) do local a,b=T[1][k],T[2][k] if not (play and (a.slot==act or b.slot==act)) and math.sqrt((a.pos.x-b.pos.x)^2+(a.pos.y-b.pos.y)^2+(a.pos.z-b.pos.z)^2)>28 then for pass=1,2 do local u,v=a,b if pass==2 then u,v=b,a end local done for i=0,7 do local x,z=u.pos.x+18*math.sin(i*0.785),u.pos.z+18*math.cos(i*0.785) local t,nx,ny=wum.game.landRay(x,u.pos.y+20,z,x,u.pos.y-15,z) if type(t)=="number" and t>0.05 then local y=u.pos.y+20-35*t if math.abs(y-u.pos.y)<5 and ny>0.85 and y>wl+12 then out=out.."M"..v.slot..","..string.format("%.2f,%.2f,%.2f",x,y+0.2,z)..";" done=true break end end end if done then break end end end end return out`;
  let told = false;
  const MELEE = new Set(["kWeaponBaseballBat", "kWeaponFirePunch", "kWeaponProd", "kWeaponNoMoreNails"]);
  function pairUp(far, near) {
    const src = near ? PAIR.replaceAll("18*", "10*") : far ? PAIR.replaceAll("18*", "70*").replace(">28", ">130").replace("<5 ", "<14 ").replace("pos.y+20,", "pos.y+30,").replace("x,u.pos.y-15", "x,u.pos.y-25").replaceAll("pos.y+20-35*t", "pos.y+30-55*t") : PAIR;
    const r = JSON.stringify(lua(src)), seen = new Set(); let n = 0;
    for (const m of r.matchAll(/M(\d+),([-\d.]+),([-\d.]+),([-\d.]+);/g)) {
      if (seen.has(m[1])) continue; seen.add(m[1]);
      const q = pt(["rpc", "--lease", L, "--inst", I, "level.test.placeWorm", JSON.stringify({ worm: +m[1], pos: [+m[2], +m[3], +m[4]] })], 30);
      if (n++ === 0 && !told) { told = true; log("place", JSON.stringify(q).slice(0, 200)); }
      if (n >= 4) break;
    }
  }
  async function quit() {
    keys("key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000", 120);
    for (let i = 0; i < 25; i++) { if (JSON.stringify(pt(["turn", "state", "--lease", L], 40)).includes('"scene":"menu"')) { await sleep(4000); return true; } await sleep(1000); }
    log("QUIT FAILED"); pt(["grab", "--lease", L, "--inst", I, "--label", `gt-arsenal-${tag}-quitfail`], 60); return false;
  }
  async function rules(n, g) {
    let r;
    for (let k = 0; k < 10; k++) { r = pt(["rpc", "--lease", L, "--inst", I, "rules.set", JSON.stringify({ doc: doc(n, g), source: "gt-arsenal" })], 60); if (r.ok && r.result?.ok) break; await sleep(2000); }
    st("rules.set", r); if (!r.result?.ok) throw Error("rules"); st("local", verb("rules.local on"));
  }
  // one match's log, kept whole but for the input noise
  const NOISE = /"name":"(Input\.|Land\.GetNormal|Particle|Camera|PiP\.|Stats\.|Achv|WXMsg|Xbox|xo\.|PM\.|CrateSpy|RandomNumber|Land\.GetDetail|Worm\.Track|Payload\.CollideWithLand|Payload\.Rest|AI\.)/;
  const keep = (at) => ev().slice(at).split("\n").filter((l) => l && !NOISE.test(l)).join("\n");

  try {
    if (E.LEASE) L = E.LEASE;
    for (let k = 0; k < 30000 && !L; k++) {
      const r = pt(["lease", ...(E.INST ? ["--inst", I] : ["--solo"]), "--guards", "on,matchStarted,allowKills,allowWater,allowEnd,freezeSec=90", "--max-minutes", E.MIN || "44",
        "--agent", "gt-arsenal", "--purpose", "gt-arsenal " + tag, "--wait", "3600"], 3700);
      if (r.ok && r.lease) { L = r.lease.id; I = r.lease.insts[0]; } else { log("lease wait", JSON.stringify(r).slice(0, 160)); await sleep(5000); }
    }
    log("lease", L, I, "levels", l1, l2, "items", want.length, "build", BUILD);
    const mods = { "va-probe": PROBE, mentat: E.MOD || `${SCR}/mod/mentat` }, ids = ["va-probe", "mentat"];
    if (E.SD) SD = E.SD;
    else {
      if (!st("deploy", pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", ids.map((x) => `${x}=${mods[x]}`).join(","), "--only", ids.join(","), "--exempt", "va-probe",
        "--ini", "Rules.Dir=Melange/rules-gtarsenal", "--ini", "Wormsign.Record=0", "--ini", "Testing.Enabled=1", "--ini", "CpuTest.RosterOnly=1", "--ini", "CpuTest.StockRoster=0", "--ini", "Teams.W32Trace=1"], 400)).ok) throw Error("deploy");
      const r = st("launch", pt(["launch", "--lease", L, "--inst", I, "--ready-sec", "420"], 460)); if (!r.ok) throw Error("launch");
      SD = r.sessionDir; st("boot", pt(["flow", "boot", "--lease", L, "--inst", I], 300));
    }
    const t0 = Date.now(), maxMs = (+(E.MIN || 44) - 4) * 60000, summary = {};
    const groups = [...new Set(want.map(groupOf))];
    for (const g of groups) {
      let todo = want.filter((it) => groupOf(it) === g), tries = 0;
      while (todo.length && alive() && Date.now() - t0 < maxMs && tries++ < (g === "surr" ? 2 * ATT + 4 : 4)) {
        const n = mcount++;
        await rules(n, g);
        const test = TESTMODE.has(g), at = await start(test, g);
        const meta = { n, group: g, seed: seed0 + n * 10, levels: [l1, l2], itemOf: {}, build: BUILD };
        log("MATCH", n, g, "todo", todo.join(","), "seed", meta.seed);
        let item = null, since = Date.now(), swAt = 0, swTurn = 0;
        const lastTurn = () => { const t = ev(); const m = [...t.slice(Math.max(0, t.length - 400000)).matchAll(/"msg":"turn_start","data":\{"turn":(\d+)/g)]; return m.length ? +m[m.length - 1][1] : 0; };
        const setItem = (it) => {
          item = it; since = Date.now(); swAt = ev().length; swTurn = lastTurn();
          let sw;
          if (g === "surr") {
            const tl = lua('local s="" for _,t in ipairs(wum.game.teams()) do s=s.."S"..t.slot.."," end return s');
            const slots = (JSON.stringify(tl).match(/S(\d+),/g) || []).map((x) => parseInt(x.slice(1)));
            const k = E.SURRK != null ? +E.SURRK : (summary[it]?.[l1]?.tried || 0) <= (summary[it]?.[l2]?.tried || 0) ? 0 : 1;      // whose turn it is to surrender
            sw = `{weapon="kUtilitySkipGo",weaponBy={["${slots[k]}"]="${it}"}}`;
          } else sw = `{weapon="${it}"${EXTRA[it] || ""}${E.SWX || ""}${TESTTURN[it] && !E.NATURAL ? TESTTURN[it](seed0 + n * 10 + 5) : ""}${E.STANCE ? `,stance="${E.STANCE}"` : ""}}`;
          st("switch " + it, lua(`return tostring(MENTAT_TEST.exec${sw})`));
        };
        // forced turns of the current item so far: per level {tried, executed, effect}
        const tally = () => {
          const c = {};
          for (const r of turnsOf(swAt).values()) {
            if (r.level == null || !r.did || r.turn <= swTurn) continue;      // the turn running at the switch was planned before it
            meta.itemOf[r.turn] = item;
            const x = classify(r, item);
            if (!x.executed && x.why.includes("item not selected")) { c.idle = (c.idle || 0) + 1; continue; }
            const e = (c[r.level] ||= { tried: 0, executed: 0, effect: 0 });
            e.tried++; if (x.executed) e.executed++; if (x.effect) e.effect++;
          }
          return c;
        };
        const keepTally = () => { const c = tally(); const s = (summary[item] ||= {}); for (const lv of [l1, l2]) { const e = (s[lv] ||= { tried: 0, executed: 0, effect: 0 }); const x = c[lv]; if (x) { e.tried += x.tried; e.executed += x.executed; e.effect += x.effect; } } swAt = ev().length; swTurn = lastTurn(); return c; };
        setItem(todo[0]);
        while (alive() && todo.length && Date.now() - t0 < maxMs) {
          await sleep(test ? 600 : 2500);
          if (test && g === "close" && item !== "kWeaponShotgun") pairUp(item === "kWeaponSentryGun", MELEE.has(item));
          const c = tally();
          const done = [l1, l2].every((lv) => (c[lv]?.tried || 0) >= ATT && (g === "surr" || (c[lv]?.effect || 0) >= Math.min(2, ATT)));
          const give = Date.now() - since > (+E.ITEMMIN || 14) * 60000 || (c.idle || 0) >= (+E.IDLE || 12) + 8 * ATT;
          const doneSurr = g === "surr" && (c[l1]?.effect || c[l2]?.effect);
          if (done || give || doneSurr) {
            keepTally();
            log("ITEM", item, done || doneSurr ? "ENOUGH" : "GAVE UP", JSON.stringify(c));
            todo.shift(); if (g === "surr") { if (todo.length) { /* one item */ } break; }
            if (!todo.length) break;
            setItem(todo[0]); continue;
          }
          const w = lua('local c={} for _,w in ipairs(wum.game.worms() or {}) do if w.alive then c[w.team]=(c[w.team] or 0)+1 end end local s="" for k,v in pairs(c) do s=s.."A"..v.." " end return s');
          const al = (JSON.stringify(w).match(/A(\d+)/g) || []).map((x) => +x.slice(1));
          if (al.length && g !== "surr" && (al.length < 2 || Math.min(...al) <= 1)) { keepTally(); log("few worms", al.join()); break; }
          if (g === "surr" && al.length && al.length <= 2 && Date.now() - since > 20000) { await sleep(2500); keepTally(); log("two teams left", al.join()); break; }
          if (!JSON.stringify(pt(["turn", "state", "--lease", L], 40)).includes('"scene":"match"')) { log("not in a match"); break; }
        }
        if (item && todo[0] === item) keepTally();
        fs.writeFileSync(`${OUT}/match-${n}.events.jsonl`, keep(at));
        fs.writeFileSync(`${OUT}/match-${n}.json`, JSON.stringify({ ...meta, items: want.filter((it) => groupOf(it) === g) }));
        todo = todo.filter((it) => !(summary[it] && [l1, l2].every((lv) => (summary[it][lv]?.tried || 0) >= ATT)));
        if (!alive()) break;
        if (!(await quit())) break;
        await sleep(1500);
      }
    }
    log("SUMMARY", JSON.stringify(summary));
    fs.writeFileSync(`${OUT}/summary.json`, JSON.stringify(summary, null, 1));
    st("collect", pt(["collect", "--lease", L, "--scenario", "gt-arsenal-" + tag, "--worktree", path.resolve(HERE, "../../..")], 200));
  } catch (e) {
    log("ERROR", e.message);
    if (L) pt(["grab", "--lease", L, "--inst", I, "--label", `gt-arsenal-${tag}-err`], 60);
  } finally {
    if (L) { try { fs.writeFileSync(`${OUT}/Melange.log`, fs.readFileSync(`${TE}/${I}/Melange/Melange.log`, "utf8")); } catch {} st("release", pt(["release", "--id", L], 200)); }
  }
  log("END");
}

// matrix <pair> [passes]: runs of the level pair until every item has MINEFF effects at both levels, or 3 passes each. Pass 1 plays
// the items as they come; later passes play the rest from where the worm stands (STANCE=here: a walk that used up the turn).
async function matrix(pair, passes) {
  const lv = pair.split(",").map(Number), MINEFF = +(E.MINEFF || 2), OUT = E.OUT || SCR, tagp = `m${pair.replace(",", "")}`;
  const tried = {};
  for (let k = 1; k <= passes; k++) {
    const dirs = fs.readdirSync(OUT).filter((n) => n.startsWith(`run-${tagp}-`)).map((n) => path.join(OUT, n));
    const { rows } = dirs.length ? analyze(dirs) : { rows: {} };
    const skip = new Set((E.SKIP || "").split(","));
    const need = ALL_ITEMS.filter((it) => !skip.has(it) && lv.some((l) => (rows[it]?.[l]?.effect || 0) < MINEFF) && (tried[it] || 0) < 3);
    console.log(`pass ${k}: ${need.length} items short:`, need.join(","));
    if (!need.length) break;
    const seenBefore = Object.fromEntries(need.map((it) => [it, Object.values(rows[it] || {}).reduce((n, c) => n + c.tried, 0)]));
    const env = { ...E, ...((rows.kUtilitySurrender?.[lv[0]]?.effect || 0) >= 1 ? { SURRK: "1" } : {}), LV: pair, ITEMS: need.join(","), ATT: E.ATT || "3", ...(need.every((it) => (tried[it] || 0) >= 1) && !E.STANCE ? { STANCE: "here" } : {}) };
    const { spawnSync } = await import("child_process");
    spawnSync(process.execPath, [fileURLToPath(import.meta.url), "run", `${tagp}-${Date.now() % 1e7}`], { env, stdio: "inherit" });
    // an item counts as attempted in a pass only if forced turns of it were played (a lease ends before the list does)
    const after = analyze(fs.readdirSync(OUT).filter((n) => n.startsWith(`run-${tagp}-`)).map((n) => path.join(OUT, n))).rows;
    for (const it of need) if (Object.values(after[it] || {}).reduce((n, c) => n + c.tried, 0) > seenBefore[it]) tried[it] = (tried[it] || 0) + 1;
  }
}

// ---------------------------------------------------------------- LocalNet pair: each family used by both owners, pt desync
// net <tag>: two peers, team 0 (level 3) owned by the host's machine and team 1 (level 6) by the joiner's. Every item of NET_ITEMS is
// forced for TURNS_PER AI turns in a row (both teams, so each owner uses it TURNS_PER/2 times). env: PERITEM=4 DESYNT=10 KEY_H KEY_J
export const NET_ITEMS = [
  ["fuse/bounce", "kWeaponGrenade", 8], ["cursor/strike", "kWeaponAirstrike", 8], ["homing", "kWeaponHomingMissile", 8], ["girder", "kUtilityGirder", 8],
  ["walker/flyer", "kWeaponSheep", 8], ["walker/flyer", "kWeaponSuperSheep", 8], ["rope", "kUtilityNinjaRope", 8], ["flight", "kUtilityJetpack", 8],
  ["flight", "kUtilityParachute", 8], ["turn utility", "kUtilityRedbull"], ["turn utility", "kUtilityChangeWorm"], ["turn utility", "kUtilitySkipGo"],
  ["parabolic", "kWeaponBazooka"], ["hitscan", "kWeaponShotgun"], ["melee", "kWeaponBaseballBat"], ["placed", "kWeaponDynamite"],
  ["movement", null, 8],
];
async function net(tag) {
  const OUT = path.join(E.OUT || SCR, `run-${tag}`); fs.mkdirSync(OUT, { recursive: true });
  const log = (...m) => { const s = `[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}`; console.log(s); fs.appendFileSync(OUT + "/run.log", s + "\n"); };
  const pt = (args, t = 120) => {
    let raw = "";
    try { raw = execFileSync(process.execPath, [PT, ...args, "--timeout", String(t)], { encoding: "utf8", maxBuffer: 1 << 26, stdio: ["ignore", "pipe", "ignore"], timeout: (t + 60) * 1000 }); } catch (e) { raw = String(e.stdout || ""); }
    const l = raw.trim().split("\n").pop() || "";
    try { return JSON.parse(l); } catch { return { ok: false, raw: l.slice(0, 300) }; }
  };
  const st = (n, r) => { log(n, JSON.stringify(r).slice(0, 260)); return r; };
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const PER = +(E.PERITEM || 4);
  let L = null, insts = []; const sdirs = {};
  const verb = (i, v) => pt(["verb", "--lease", L, "--inst", i, v], 60);
  const mlog = (i) => { try { return fs.readFileSync(`${TE}/${i}/Melange/Melange.log`, "utf8"); } catch { return ""; } };
  const alive = () => fs.existsSync(`${TE}/.va/leases/lease-${L}.json`);
  const lua = (i, c) => JSON.stringify(pt(["lua", "--lease", L, "--inst", i, "--mod", "mentat", c], 60)).slice(0, 200);
  const mods = { "va-probe": PROBE, "va-pilothold": E.HOLD_MOD || `${SCR}/../pilot/mods/va-pilothold`, foldspace: E.FOLD_MOD || "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace", mentat: E.MOD || `${SCR}/mod/mentat` };
  const ids = Object.keys(mods);
  try {
    for (let k = 0; k < 600 && !L; k++) {
      const r = pt(["lease", "--pair", "--guards", "on,matchStarted,allowKills,allowWater,freezeSec=90", "--max-minutes", E.MIN || "60", "--agent", "gt-arsenal", "--purpose", "gt-arsenal " + tag, "--wait", "3600"], 3600);
      if (r.ok && r.lease) { L = r.lease.id; insts = r.lease.insts; } else { log("lease wait", JSON.stringify(r).slice(0, 160)); await sleep(3000); }
    }
    const [H, J] = insts; log("lease", L, insts.join(), "build", BUILD);
    if (!st("deploy", pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "net", "--mods", ids.map((x) => `${x}=${mods[x]}`).join(","), "--only", ids.join(","), "--exempt", "va-probe",
      "--ini", "Rules.Dir=Melange/rules-gtarsenal", "--ini", "Wormsign.Record=0", "--ini", "LuaConsole.MatchConsoleOnline=1", "--ini", "LocalNet.PeerTimeoutMs=30000", "--ini", "Testing.Enabled=1", "--ini", "CpuTest.StockTrace=0"], 400)).ok) throw Error("deploy");
    for (const i of insts) { let ok = false; for (let k = 0; k < 4 && !ok; k++) { const lr = st("launch " + i, pt(["launch", "--lease", L, "--inst", i, "--ready-sec", "420"], 460)); ok = lr.ok; if (ok) sdirs[i] = lr.sessionDir; if (!ok) await sleep(10000); } if (!ok) throw Error("launch"); }
    const key = { [H]: E.KEY_H || "ST:dbba0", [J]: E.KEY_J || "ST:dbba1" };
    const teams = { ai: [{ name: "House Varkesh", level: 3, persona: "neutral", seed: 917253, worms: 3, owner: key[H] }, { name: "House Morvane", level: 6, persona: "neutral", seed: 55120, worms: 3, owner: key[J] }] };
    const doc = { format: "melange-rules-1", name: "gt-arsenal " + tag, mode: "vanilla/FE.Scheme.Standard", scheme: { TurnTime: 45000, RoundTime: 3600000, WormHealth: 1000 }, weapons: { "*": { ammo: 99, crate: 0, delay: 0 } }, teams };
    let r; for (let k = 0; k < 20; k++) { r = pt(["rpc", "--lease", L, "--inst", H, "rules.set", JSON.stringify({ doc, source: "gt-arsenal" })], 60); if (r.ok && r.result?.ok) break; await sleep(2000); }
    st("rules.set", r); st("local", verb(H, "rules.local on"));
    const f = st("localnet", pt(["flow", "localnet", "--lease", L, "--launched", "--budget", "260", "--run-id", `ga-${tag}`], 530));
    if (!f.ok && !insts.every((i) => /\[cpu\] turn 1/.test(mlog(i)))) throw Error("localnet");
    const startsOf = () => (mlog(H).match(/\[cpu\] turn (\d+) team (\d+) starts/g) || []).map((x) => x.match(/turn (\d+) team (\d+)/).slice(1).map(Number));
    let seen = 0, ain = 0, item = -1, lastNew = Date.now();
    const t0 = Date.now(), plan = [], span = NET_ITEMS.map((x) => x[2] || PER), total = span.reduce((a, b) => a + b, 0), edge = span.map((_, i) => span.slice(0, i + 1).reduce((a, b) => a + b, 0));
    const setItem = (k) => {
      const [fam, it] = NET_ITEMS[k];
      for (const i of insts) lua(i, it ? `return tostring(MENTAT_TEST.exec{weapon="${it}"${it === "kUtilityGirder" ? ",girderLab=true" : ""}${TESTTURN[it] && !E.NATURAL ? TESTTURN[it](424205 + k) : ""}})` : "return tostring(MENTAT_TEST.exec{})");
      log("ITEM", fam, it || "(none: movement and the rest as they come)"); plan.push({ fam, item: it, fromTurn: seen });
    };
    while (alive() && Date.now() - t0 < 100 * 60000 && ain < total) {
      const s = startsOf(), last = s.length ? s[s.length - 1] : null, turn = last ? last[0] : 0;
      if (turn <= seen) { if (Date.now() - lastNew > 240000) { log("no new turn for 240 s"); break; } await sleep(700); continue; }
      lastNew = Date.now(); seen = turn;
      const k = edge.findIndex((e) => ain < e);
      if (k !== item && k < NET_ITEMS.length) { item = k; setItem(k); }
      ain++;
      log("TURN", turn, "team", last[1], "ai turn", ain, "of", total);
    }
    await sleep(25000);                      // the last turn plays out
    for (const i of insts) verb(i, "cpu.status");
    await sleep(1000);
    const d = pt(["desync", "--lease", L, "--turns", E.DESYNT || "10", "--exempt", "va-probe"], 240); fs.writeFileSync(`${OUT}/desync.json`, JSON.stringify(d, null, 1)); log("DESYNC", d.verdict, JSON.stringify(d).slice(0, 400));
    fs.writeFileSync(`${OUT}/plan.json`, JSON.stringify(plan));
    for (const i of insts) { try { const t = fs.readFileSync(sdirs[i] + "/events.jsonl", "utf8"); fs.writeFileSync(`${OUT}/mentat-${i}.jsonl`, t.split("\n").filter((l) => l.includes("[mentat]") || l.includes("turn_start") || /Weapon\.Fired|Explosion|Worm\.Damaged/.test(l)).join("\n")); } catch (e) { log("events copy", i, e.message); } }
    for (const i of insts) { fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i)); const sd = pt(["logs", "--lease", L, "--inst", i], 60); log("logs", i, JSON.stringify(sd).slice(0, 200)); }
    st("collect", pt(["collect", "--lease", L, "--scenario", "gt-arsenal-" + tag, "--worktree", path.resolve(HERE, "../../..")], 200));
  } catch (e) { log("ERROR", e.message); for (const i of insts) pt(["grab", "--lease", L, "--inst", i, "--label", `gt-arsenal-${tag}-err-${i}`], 60); }
  finally { for (const i of insts) { try { fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i)); } catch {} } if (L) st("release", pt(["release", "--id", L], 200)); }
  log("END");
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [cmd, ...rest] = process.argv.slice(2);
  if (cmd === "analyze") {
    const { rows, detail } = analyze(rest);
    const out = E.JSON ? JSON.stringify({ rows, detail }) : JSON.stringify(rows, null, 1);
    console.log(out);
  } else if (cmd === "bars") { const b = bars(rest); console.log(JSON.stringify(E.JSON ? b : b.sum, null, 1)); }
  else if (cmd === "matrix") { await matrix(rest[0], +(rest[1] || 8)); process.exit(0); }
  else if (cmd === "net") { await net(rest[0] || "n1"); process.exit(0); }
  else if (cmd === "run") { await run(rest[0] || "a"); process.exit(0); }
  else console.log("usage: mentat-arsenal.mjs run <tag> | analyze <run dir>...");
}
