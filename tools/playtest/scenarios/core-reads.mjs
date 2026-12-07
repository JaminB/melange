// core-reads.mjs: the in-game acceptance of the Melange 0.21 world reads (Mentat task core-reads): wum.game.sweep,
// sweepBatch, entities, ammo, var, the worm states. Uses the test-only client mod scenarios/core-reads/cr-reads.
//
//   node core-reads.mjs base     W, the 0.20 build: records a plain Quick Game (level.test, 2x4 humans, no shots, the
//                                turns run out) = a no-AI match the new build must replay unchanged
//   node core-reads.mjs solo     W, this build: (1) the 0.20 recording replays clean with >= 100k extra sweeps; (2) a match
//                                recorded with >= 100k extra sweeps (seeded), then replayed with none: compared ==
//                                matched; (3) a match with 20 fired bazookas: each shell's sweep prediction (from its
//                                p0/v0/a at first sight) against its crater (Land.NewShape) within 1 unit; a Sheep read
//                                every frame of its walk; entity counts against entities.list; the enemy's ammo refused,
//                                the own team's read; the allow-list of wum.game.var
//   node core-reads.mjs pair     a LocalNet pair (P1 or P2), this build on both: a 10-turn match (bazooka via va-kit,
//                                fired by press) with 20k sweeps on the owner and on the spectator each, pt desync PASS
//
// Flags: --out D, --build <dist> (this build, default <wt>/dist-va-corereads), --b20 <0.20 dist>, --seed N, --turns n,
//        --shots n (20), --sweeps n (100000), --netsweeps n (20000), --inst W (default --solo),
//        --only live|replay.
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, probe, waitTurn, argv, HERE } from "./landsraad-lib.mjs";

const a = argv();
const RUN = String(a._[0] || "solo").toLowerCase();
const DESK = "C:/Users/Jamin/Desktop";
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = String(a.build || `${WT}/dist-va-corereads`);
const B20 = String(a.b20 || `${DESK}/melange-wt-020/dist-va-w32-final`);
const CR_MOD = `${HERE.replace(/\\/g, "/")}/core-reads/cr-reads`;
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const KIT_MOD = `${DESK}/melange-private/testmods/va-kit`;
const FOLDSPACE = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/core-reads`).replace(/\\/g, "/");
const AGENT = String(a.agent || "mentat-core-reads");
const DOCS_REPLAYS = "C:/Users/Jamin/Documents/Melange/replays";
const SEED = Number(a.seed || 20261206);
const SHOTS = Number(a.shots || 20);
const SWEEPS = Number(a.sweeps || 100000);
const NETSWEEPS = Number(a.netsweeps || 20000);
const TURNS = Number(a.turns || 10);
const MAP = "Multi.DinerMight";
const PY = process.env.PYTHON || "python";
const STAMP = new Date().toISOString().replace(/\D/g, "").slice(4, 12);
let INST = String(a.inst || "").toUpperCase();   // default: pt lease --solo (W first, else a free A..D)
fs.mkdirSync(OUT, { recursive: true });

let L = null, H = "A", J = "B", c = null;
const J_ = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const asList = (v) => { const x = J_(v); return Array.isArray(x) ? x : []; };   // an empty Lua table encodes as {}
const lbl = (s) => `core-reads-${RUN}-${s}`.slice(0, 44);
const save = (name, v) => fs.writeFileSync(`${OUT}/${RUN}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const listing = (dir) => { try { return fs.readdirSync(dir).sort(); } catch { return []; } };
const freeGb = () => { const sf = fs.statfsSync("C:/"); return +((sf.bavail * sf.bsize) / 1e9).toFixed(1); };
const melange = async (inst, since, grep) => (await logs(L, inst, { since, src: "melange", grep, limit: 20000 })).lines;
const crl = async (inst, code) => J_(await lua(L, inst, code, { mod: "cr-reads" }));
const cl = async (inst, code) => J_(await lua(L, inst, code, { mod: null, target: "client" }));
const rpc = async (inst, method, params = {}, t = 60) => { const r = await pt(["rpc", "--lease", L, "--inst", inst, method, JSON.stringify(params)], { timeoutSec: t, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };
let rng = SEED >>> 0;
const rnd = () => { rng = (Math.imul(rng, 1103515245) + 12345) >>> 0; return (rng >>> 1) / 2147483648; };
const wsrInfo = (file) => {
  const r = spawnSync(PY, ["-I", `${WT}/tools/wsr/wsr.py`, "info", file], { encoding: "utf8", timeout: 60000 });
  const out = String(r.stdout || "");
  const m = /^ticks (\d+)/m.exec(out);
  return { ticks: m ? +m[1] : 0, head: out.split("\n")[0], text: out };
};

// ---------------------------------------------------------------- solo leases (W)
async function soloLease(build, purpose, mods) {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  for (let i = 0; i < 400 && !L; i++) {
    const r = await pt(["lease", ...(INST ? ["--inst", INST] : ["--solo"]), "--guards", "on,matchStarted", "--max-minutes", "50", "--agent", AGENT, "--purpose", purpose, "--wait", "3600"], { timeoutSec: 3640 });
    if (r.ok) { L = r.lease.id; INST = r.lease.inst || r.lease.insts[0]; } else { log("waiting for", INST || "a solo instance", String((r.reasons || [r.error]).join("; ")).slice(0, 160)); await sleep(10000); }
  }
  if (!L) throw new Error("no lease");
  H = J = INST;
  c.fact("lease", { id: L, inst: INST });
  const ids = mods.map((m) => m.split("=")[0]);
  const d = await pt(["deploy", "--lease", L, "--build", build, "--profile", "solo", "--mods", mods.join(","), "--only", ids.join(","), "--exempt", ids.filter((x) => x !== "va-kit").join(","),
    "--ini", `Rules.Dir=Melange/rules-core-reads-${STAMP}`, "--ini", `Erg.ProjectsDir=Melange/erg-core-reads-${STAMP}`, "--ini", "Testing.Enabled=1"]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const la = await pt(["launch", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!c.add("launch", la.ok, la.error || la.pid)) throw new Error("launch");
  const bo = await pt(["flow", "boot", "--lease", L, "--inst", INST], { timeoutSec: 200 });
  c.fact("boot", bo.ok || bo.failed?.why);
}
async function soloEnd() {
  if (!L) return null;
  try { fs.writeFileSync(`${OUT}/${RUN}-${INST}-melange-lines.log`, (await melange(INST, null, "\\[gamestate\\] sweep|\\[wormsign\\]|\\[levels\\]|ASSERT|Lua error|cr-reads|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, String(JSON.stringify(rel.restored?.save ?? rel.error ?? null)));
  const before = new Set(fs.readFileSync(`${OUT}/${RUN}-replays-before.txt`, "utf8").split("\n").filter(Boolean));
  c.add("documents-replays-unchanged", listing(DOCS_REPLAYS).length === before.size && listing(DOCS_REPLAYS).every((f) => before.has(f)), { files: listing(DOCS_REPLAYS).length });
  const out = await finish(L, c, { evDir: OUT });
  save("result.json", { lease: L, pass: out.pass, checks: c.list, facts: c.facts });
  const lease = L; L = null;
  return { lease, pass: out.pass };
}
async function inMatchNow() { try { return await cl(INST, "return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); } catch { return null; } }
async function toMenu() {
  for (let i = 0; i < 30; i++) { const s = await inMatchNow(); if (s && !s[1]) return true; await sleep(1000); }
  return false;
}
async function startTest(body) {
  // A Test pressed within a couple of seconds of the last match's end only arms, and the menu's attract demo then starts
  // first ("test failed ... the attract demo started first"): settle, and try again from the menu.
  let r = null;
  for (let k = 0; k < 3; k++) {
    await sleep(k ? 3000 : 6000);
    const m0 = await mark(L, INST);
    r = await rpc(INST, "level.test", body, 60);
    log("level.test", JSON.stringify(body).slice(0, 160), "->", JSON.stringify(r).slice(0, 300));
    const t0 = Date.now();
    while (Date.now() - t0 < 100000) {
      await sleep(1000);
      const p = (await rpc(INST, "level.test.probe", {}, 20))?.probe;
      if (p?.playing) return { r, p };
      if ((await melange(INST, m0, "\[levels\] test failed")).length) break;
    }
    await rpc(INST, "level.test.quit", {}, 20);
    if (!(await toMenu())) { await keys(L, INST, "key ESCAPE;wait 2500"); await toMenu(); }
  }
  return { r, p: null };
}
async function turnsStarted() { try { return (await cl(INST, "local m=wum.game.match() return wum.json.encode({n=m and m.turnsStarted or 0})"))?.n ?? 0; } catch { return 0; } }
const PLAIN = { base: MAP, teams: [{ human: true, worms: 4 }, { human: true, worms: 4 }], scheme: { name: "corereads", fields: { TurnTime: 15000 } } };

/** Records a level.test match, left by the pause menu's Quit. during(): runs while it plays (returns facts). */
async function record(tag, { turns = 3, capSec = 240, during = null } = {}) {
  await toMenu();
  const m0 = await mark(L, INST);
  const st = await startTest(PLAIN);
  if (!c.add(`rec-${tag}-playing`, !!st.p, { r: st.r })) return null;
  const t0 = Date.now();
  const facts = during ? await during() : null;
  let n = 0;
  while (Date.now() - t0 < capSec * 1000) { n = await turnsStarted(); if (n >= turns) break; await sleep(3000); }
  // level.test.quit (as w32-budgets' recordings, which replayed clean): the pause menu's Quit by keys froze the sim
  // under the menu until the freeze guard killed the game (2026-12-06, W)
  await rpc(INST, "level.test.quit", {});
  await sleep(3000);
  const quit = await toMenu();
  await sleep(3000);
  const recLines = await melange(INST, m0, "\\[wormsign\\] recorder: session");  // at the end: the session begins seconds after "playing"
  const wsr = ((recLines.map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1] || "").replace(/\\/g, "/");
  const info = wsr ? wsrInfo(wsr) : { ticks: 0, head: "", text: "" };
  const copy = `${OUT}/rec-${tag}-${path.basename(wsr || "none.wsr")}`;
  try { fs.copyFileSync(wsr, copy); } catch (e) { log("wsr copy", e.message); }
  fs.writeFileSync(`${OUT}/rec-${tag}-wsr-info.txt`, info.text);
  const rec = { wsr, copy, ticks: info.ticks, head: info.head, turns: n, facts, sweepLines: (await melange(INST, m0, "\\[gamestate\\] sweep")).map((l) => l.replace(/^.*\[gamestate\]/, "[gamestate]")) };
  c.add(`rec-${tag}-recorded`, !!wsr && info.ticks > 1000 && !/INCOMPLETE/.test(info.head) && n >= turns && quit, { ticks: info.ticks, head: info.head, turns: n, quit });
  return rec;
}
async function replay(tag, rec, { during = null } = {}) {
  await toMenu();
  const file = fs.existsSync(rec.wsr) ? rec.wsr : rec.copy;
  const ml = await mark(L, INST);
  await verb(L, INST, `wormsign.replay arm ${file}`);
  await sleep(1500);
  const armLines = (await melange(INST, ml, "replay|frozen|refus")).map((l) => l.replace(/^.*\[wormsign\]/, "[wormsign]"));
  c.add(`replay-${tag}-armed`, armLines.some((x) => /replay armed/.test(x)) && !armLines.some((x) => /refus/.test(x)), armLines.slice(0, 4).join(" | ").slice(0, 400));
  const st = await startTest(PLAIN);
  c.fact(`replay-${tag}-start`, { r: st.r, playing: !!st.p });
  const facts = during ? await during() : null;
  let fin = "", fail = "";
  for (let i = 0; i < 200 && !fin && !fail; i++) {
    await sleep(3000);
    const ls2 = await melange(INST, ml, "replay finished|replay failed|DIVERGENCE|[Dd]iverged");
    fin = ls2.find((x) => /replay finished/.test(x)) || "";
    fail = ls2.find((x) => /replay failed|DIVERGENCE|[Dd]iverged/.test(x)) || "";
  }
  const cm = /compared (\d+), matched (\d+)/.exec(fin);
  const sweepLines = (await melange(INST, ml, "\\[gamestate\\] sweep")).map((l) => l.replace(/^.*\[gamestate\]/, "[gamestate]"));
  const res = { file, fin: fin.replace(/^.*\[wormsign\]/, "[wormsign]").slice(0, 300), fail: fail.slice(0, 300), facts, sweepLines };
  // The recording's last tick is the one level.test.quit tears the match down in. Quit is not a recorded input, so the
  // replay, which plays on, cannot match that one tick; the control (the 0.20 build replaying its own recording, `base`)
  // shows the same. Every tick before it must match, and the sim RNG at the last tick too.
  const dv = /DIVERGENCE at tick (\d+):.*differing: ([\w,]+); rng (\w+)\/(\w+)/.exec(((await melange(INST, ml, "REPLAY DIVERGENCE"))[0]) || "");
  res.divergence = dv ? { tick: +dv[1], differing: dv[2], rngEqual: dv[3] === dv[4] } : null;
  res.compared = cm ? +cm[1] : 0; res.matched = cm ? +cm[2] : 0;
  const teardownOnly = !!cm && !!dv && rec.ticks === +cm[1] && +dv[1] === rec.ticks - 1 && +cm[2] === +cm[1] - 1 && dv[2] === "worms,tasks" && dv[3] === dv[4];
  c.add(`replay-${tag}-all-live-ticks-match`, !!cm && +cm[1] > 1000 && ((cm[1] === cm[2] && !dv) || teardownOnly), { fin: res.fin || fail || "no finish line", divergence: res.divergence, teardownOnly });
  await rpc(INST, "level.test.quit", {});
  await toMenu();
  return res;
}

async function baseMain() {
  c = new Checks(`core-reads-${RUN}`);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  await soloLease(B20, "core-reads base: a plain match recorded on 0.20", [`va-probe=${PROBE_MOD}`]);
  const ver = (await melange(INST, null, "Melange 0\\.\\d+\\.\\d+ starting")).pop() || "";
  c.add("base-build-0.20", /Melange 0\.20\.0/.test(ver), ver.replace(/^.*(Melange \S+).*$/, "$1"));
  const rec = await record("base020", { turns: 4, capSec: 240 });
  fs.writeFileSync(`${OUT}/rec-base020.json`, JSON.stringify(rec, null, 1));
  // the control: 0.20 replays its own recording
  if (rec) c.fact("replay-control020", await replay("control020", rec));
}

// ---------------------------------------------------------------- the solo checks on this build
/** (2) >= SWEEPS extra sweeps while the match records (the turns run out on their own). */
async function stressDuring() {
  const per = 120;
  await crl(INST, "return CR_READS.reset()");
  const r0 = await crl(INST, `return CR_READS.stress(${per}, ${SEED})`);
  const t0 = Date.now();
  let st = null;
  while (Date.now() - t0 < 400000) {
    await sleep(4000);
    st = await crl(INST, "return CR_READS.stats()");
    if (st && st.sweeps >= SWEEPS) break;
  }
  await crl(INST, "return CR_READS.stress(0, 0)");
  c.fact("stress", { per, seed: SEED, set: r0, stats: st });
  c.add("stress-sweeps-run", st && st.sweeps >= SWEEPS && st.errors === 0, { sweeps: st?.sweeps, hits: st?.hits, budget: st?.budget, errors: st?.errors, seed: SEED });
  return st;
}

/** (3) the reads in a live match: honesty, var, ammo, entities against entities.list. */
async function readsChecks() {
  const tm = await cl(INST, "local t=wum.game.turn() return wum.json.encode({team=t.team, worm=t.worm, phase=t.phase})");
  const teams = await cl(INST, "return wum.json.encode(wum.game.teams())");
  c.fact("teams", teams);
  const own = tm?.team ?? 0, enemy = (teams || []).map((t) => t.slot).find((s) => s !== own && (teams.find((t) => t.slot === s)?.alliance !== teams.find((t) => t.slot === own)?.alliance));
  const am = await cl(INST, `local o, ow = wum.game.ammo(${own}) local e, ew = wum.game.ammo(${enemy}) local v, vw = wum.game.ammo(${own}, ${enemy}) return wum.json.encode({own = o and {bazooka = o.kWeaponBazooka, grenade = o.kWeaponGrenade, n = (function() local n = 0 for _ in pairs(o) do n = n + 1 end return n end)()} or ow, enemy = e and "READ" or ew, asEnemy = v and "READ" or vw, enemyAsEnemy = (function() local q, qw = wum.game.ammo(${enemy}, ${enemy}) return q and "READ" or qw end)(), inv = wum.game.weapon("Inventory.Team1") and "READ" or "refused"})`);
  c.fact("ammo", { own, enemy, am });
  c.add("ammo-own-read", am?.own && am.own.bazooka === -1 && am.own.n === 43, am?.own);
  c.add("ammo-enemy-refused", am?.enemy === "not-allied", am?.enemy);
  c.add("ammo-enemy-viewer-refused", [am?.asEnemy, am?.enemyAsEnemy].every((x) => /^not-(local|allied|your-turn)$/.test(x || "")) && am?.inv === "refused", am);
  const vars = await cl(INST, "local r = {} for _, n in ipairs({'Gravity','Gravity.Slow','Low.Gravity.Multiplier','Tweaks.MaxPowerUpTime','Wind.MaxSpeed','Worm.FallDamageRatio','Mine.DudProbability','Mine.MaxFuse','Wind.Speed','RandomSeed'}) do local v, w = wum.game.var(n) r[n] = v or ('nil:' .. tostring(w)) end local m = wum.game.match() r.wind = m.wind return wum.json.encode(r)");
  c.fact("vars", vars);
  c.add("var-allow-list", typeof vars?.Gravity === "number" && typeof vars?.["Gravity.Slow"] === "number" && typeof vars?.["Tweaks.MaxPowerUpTime"] === "number" && typeof vars?.["Wind.MaxSpeed"] === "number" && vars?.["Worm.FallDamageRatio"] > 0 &&
    vars?.["Mine.DudProbability"] === "nil:not-allowed" && vars?.["Mine.MaxFuse"] === "nil:not-allowed" && vars?.["Wind.Speed"] === "nil:not-allowed" && typeof vars?.wind?.speed === "number" && typeof vars?.wind?.dir === "number", vars);
  const wx = await cl(INST, "local w = wum.game.weapon('kWeaponBazooka') return wum.json.encode({dmg = w:get('WormDamageMagnitude'), low = w:get('IsLowGravity'), set = w.set, none = select(2, wum.game.weapon('kWeaponNope'))})");
  c.fact("weapon", wx);
  c.add("weapon-get", typeof wx?.dmg === "number" && wx?.set == null && wx?.none === "unknown weapon", wx);
}
async function entityCounts(tag) {
  const readOurs = () => cl(INST, "local e = wum.game.entities() local n = {} local cr = 0 for _, x in ipairs(e) do n[x.kind] = (n[x.kind] or 0) + 1 if x.kind == 'crate' and x.contents then cr = cr + 1 end end n.withContents = cr n.mineKeys = (function() for _, x in ipairs(e) do if x.kind == 'mine' then local k = {} for q in pairs(x) do k[#k+1] = q end table.sort(k) return table.concat(k, ',') end end return '' end)() return wum.json.encode(n)");
  // the two reads are seconds apart: take a pair with our counts the same before and after
  let ours = null, list = null;
  for (let k = 0; k < 6; k++) {
    ours = await readOurs();
    list = await rpc(INST, "entities.list", {});
    if (JSON.stringify(await readOurs()) === JSON.stringify(ours)) break;
  }
  const arr = Array.isArray(list) ? list : list?.entities || [];
  const theirs = { crate: 0, barrel: 0, mine: 0, sentry: 0, payload: 0 };
  for (const e of arr) {
    if (e.kind === "Crate") theirs.crate++;
    else if (e.kind === "Barrel") theirs.barrel++;
    else if (e.type === "NewSentryGunLogicEntity") theirs.sentry++;
    else if (e.kind === "Projectile") { if (/^Landmine/.test(e.label || "")) theirs.mine++; else theirs.payload++; }
  }
  const pay = (ours?.projectile || 0) + (ours?.walker || 0) + (ours?.flyer || 0);
  c.fact(`entities-${tag}`, { ours, theirs, listed: arr.length });
  c.add(`entities-match-snapshot-${tag}`, (ours?.crate || 0) === theirs.crate && (ours?.barrel || 0) === theirs.barrel && (ours?.mine || 0) === theirs.mine && (ours?.sentry || 0) === theirs.sentry && pay === theirs.payload && (ours?.withContents || 0) === 0,
    { ours, theirs });
  return { ours, theirs };
}

/** One fired turn: the weapon by the test API, fired by input.drive; ends the turn after the blast. */
async function firedTurn(after, weapon, aim, power, { holdSec = 0, endAfter = true } = {}) {
  const w = await waitTurn(L, after, 120, INST);
  if (!w.ok) return { ok: false, why: w.why || w.error };
  const T = w.turn;
  const sel = await pt(["turn", "select", "--lease", L, "--inst", INST, "--weapon", weapon, "--via", "testapi"], { timeoutSec: 60, quiet: true });
  const f = await pt(["turn", "fire", "--lease", L, "--inst", INST, "--via", "drive", "--aim", aim, "--power", String(power), "--max-shots", "1"], { timeoutSec: 90, quiet: true });
  if (holdSec) await sleep(holdSec * 1000);
  const s = await pt(["turn", "settle", "--lease", L, "--inst", INST, "--turn", String(T), "--sec", "40"], { timeoutSec: 60, quiet: true });
  if (endAfter) { await rpc(INST, "level.test.endTurn", {}); }
  return { ok: sel.ok && f.ok, turn: T, team: w.team, select: sel.ok || sel.why, fire: f.ok || f.why, settle: s.ok || s.why };
}

async function bazookas() {
  await crl(INST, "CR_READS.reset() return CR_READS.track(true)");
  const per = [];
  let after = 0, craters = 0;
  for (let k = 0; k < 2 * SHOTS && craters < SHOTS + 4; k++) {
    const up = 100 + Math.floor(rnd() * 350), power = 350 + Math.floor(rnd() * 600);
    const r = await firedTurn(after, "bazooka", `up:${up}`, power);
    per.push({ ...r, up, power });
    log(`bazooka ${k}: turn ${r.turn} up ${up} power ${power} -> ${r.ok} ${r.why || ""}`);
    if (r.turn) after = r.turn;
    if (!r.turn) break;
    craters = new Set(asList(await crl(INST, "return CR_READS.shapes()")).filter((x) => x.pred).map((x) => x.shell)).size;   // a shell into the sea leaves none
  }
  const shells = asList(await crl(INST, "return CR_READS.shells()"));
  const shapes = asList(await crl(INST, "return CR_READS.shapes()"));
  save("bazookas.json", { per, shells, shapes, seed: SEED });
  // each bazooka shell: its prediction against the first crater after it was first seen
  const rows = [];
  for (const s of shells.filter((x) => /Bazooka/i.test(x.label || ""))) {
    const sh = shapes.find((x) => x.shell === s.h);
    if (!sh || !s.hit) { rows.push({ h: s.h, pred: s.hit, crater: sh?.pos ?? null, d: null }); continue; }
    const d = Math.hypot(sh.pos[0] - s.hit[0], sh.pos[1] - s.hit[1], sh.pos[2] - s.hit[2]);
    rows.push({ h: s.h, pred: s.hit.slice(0, 3).map((v) => +v.toFixed(3)), crater: sh.pos.map((v) => +v.toFixed(3)), d: +d.toFixed(4), t: s.hit[3], flewMs: s.lastNow ? s.lastNow - s.t0 : null, near: s.near ?? null, d10s: s.hit10s ? +Math.hypot(sh.pos[0] - s.hit10s[0], sh.pos[1] - s.hit10s[1], sh.pos[2] - s.hit10s[2]).toFixed(4) : null });
  }
  save("bazooka-rows.json", rows);
  // a shell that blew up well before its land contact, beside a worm or an object: the land sweep does not see those
  const onObject = (r) => r.flewMs != null && r.t - r.flewMs > 100 && r.near && r.near.d <= 40;
  const land = rows.filter((r) => r.d != null && !onObject(r));
  // the wind a script reads is the one the shell flies in: a = speed * (cos dir, g, sin dir)
  const windy = shells.filter((s) => /Bazooka/i.test(s.label || "") && s.wind?.speed > 0);
  const werr = windy.map((s) => Math.hypot(s.a[0] - s.wind.speed * Math.cos(s.wind.dir), s.a[2] - s.wind.speed * Math.sin(s.wind.dir)) / s.wind.speed);
  c.add("wind-read-is-the-shells", windy.length >= 5 && Math.max(...werr) < 0.01, { windy: windy.length, worstRel: Math.max(...werr), sample: windy.slice(0, 2).map((s) => ({ a: s.a, wind: s.wind })) });
  const good = land.filter((r) => r.d <= 1);
  c.fact("bazookaRows", rows);
  c.add("bazooka-sweep-within-1-unit", good.length >= SHOTS && good.length === land.length, `${good.length} of ${land.length} land impacts within 1 unit (need ${SHOTS}; ${rows.length} shells, the rest hit the sea, a worm or an object); worst ${Math.max(...land.map((r) => r.d))}; seed ${SEED}`);
  return { rows, per };
}

async function sheep(after) {
  await crl(INST, "CR_READS.reset() return CR_READS.track(true)");
  const r = await firedTurn(after, "sheep", "up:100", 200, { holdSec: 10, endAfter: false });
  await sleep(4000);
  const st = J_(await crl(INST, "return CR_READS.stats()"));
  const ws = (st?.walkers || []).filter((x) => /Sheep/i.test(x.label || ""));
  c.fact("sheep", { turn: r, walkers: st?.walkers });
  const w = ws[0];
  c.add("sheep-read-every-frame", !!w && w.frames > 60 && w.seen === w.frames && w.moved > w.frames * 0.5, w || st);
  const states = (await logs(L, INST, { src: "events", cat: "mod", mod: "cr-reads", grep: "\"ev\":\"state\"", limit: 400 })).records.map((x) => String(x.msg || ""));
  c.fact("states", states.slice(-40));
  await rpc(INST, "level.test.endTurn", {});
  return r.turn || after;
}

async function soloMain() {
  c = new Checks(`core-reads-${RUN}`);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  await soloLease(BUILD, "core-reads solo: sweeps in replays, bazooka predictions, entities, ammo", [`va-probe=${PROBE_MOD}`, `cr-reads=${CR_MOD}`]);
  const ver = (await melange(INST, null, "Melange 0\\.\\d+\\.\\d+ starting")).pop() || "";
  c.fact("version", ver.replace(/^.*(Melange \S+).*$/, "$1"));
  if (String(a.only || "") !== "live") {
  // (1) the 0.20 plain match replays unchanged
  let base = null;
  try { base = JSON.parse(fs.readFileSync(`${OUT}/rec-base020.json`, "utf8")); } catch { /* */ }
  if (base) c.fact("replay-base020", await replay("base020", base, { during: stressDuring }));
  else c.add("replay-base020-all-live-ticks-match", false, "no rec-base020.json: run `base` first");
  if (String(a.only || "") === "replay") return;
  // (2) the stress recording, replayed without sweeps
  const rec = await record("stress", { turns: 3, capSec: 420, during: stressDuring });
  if (rec) {
    fs.writeFileSync(`${OUT}/rec-stress.json`, JSON.stringify(rec, null, 1));
    c.add("stress-engine-count", rec.sweepLines.some((l) => { const m = /sweep: (\d+) calls/.exec(l); return m && +m[1] >= SWEEPS; }), rec.sweepLines.slice(-2));
    c.fact("replay-stress", await replay("stress", rec));
  }
  }
  // (3) a live match
  await toMenu();
  const st = await startTest({ ...PLAIN, scheme: { name: "corereads3", fields: { TurnTime: 45000, WormHealth: 1000, WindMaxStrength: 10 } } });
  if (!c.add("live-playing", !!st.p, { r: st.r })) return;
  await waitTurn(L, 0, 120, INST);
  await readsChecks();
  await entityCounts("start");
  const wp = (await cl(INST, "local r = {} for _, w in ipairs(wum.game.worms()) do if w.alive then r[#r+1] = {w.pos.x + 150, w.pos.y + 60, w.pos.z} end end return wum.json.encode(r)")) || [];
  const drop = await rpc(INST, "level.test.dropMines", { points: wp.slice(0, 3) });
  c.fact("dropMines", drop);
  await sleep(6000);
  await entityCounts("mines");
  const bz = await bazookas();
  const lastTurn = Math.max(0, ...bz.per.map((p) => p.turn || 0));
  await sheep(lastTurn);
  await entityCounts("end");
  c.fact("shot-end", await grab(L, INST, lbl("end"), "mtgrab"));
  await rpc(INST, "level.test.quit", {});
  await toMenu();
  const as = await melange(INST, null, "ASSERT|Lua error");
  c.add("no-assert-or-lua-error", as.length === 0, as.slice(0, 5));
}

// ---------------------------------------------------------------- the LocalNet pair
async function pairMain() {
  c = new Checks(`core-reads-${RUN}`);
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  for (let i = 0; i < 400 && !L; i++) {
    const r = await pt(["lease", "--pair", "--guards", "on,matchStarted", "--max-minutes", "40", "--agent", AGENT, "--purpose", "core-reads LocalNet: 20k sweeps per peer, pt desync", "--wait", "3600"], { timeoutSec: 3640 });
    if (r.ok) { L = r.lease.id; [H, J] = r.lease.pair || r.lease.insts; } else { log("waiting for a pair", String((r.reasons || [r.error]).join("; ")).slice(0, 160)); await sleep(10000); }
  }
  if (!L) throw new Error("no lease");
  c.fact("lease", { id: L, host: H, join: J });
  const mods = [`cr-reads=${CR_MOD}`, `va-probe=${PROBE_MOD}`, `va-kit=${KIT_MOD}`, `foldspace=${FOLDSPACE}`];
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--mods", mods.join(","), "--only", "cr-reads,va-probe,va-kit,foldspace", "--exempt", "cr-reads,va-probe",
    "--ini", `Rules.Dir=Melange/rules-core-reads-${STAMP}`, "--ini", "M6Test.Enabled=1", "--ini", "LuaConsole.MatchConsoleOnline=1"]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const la = await Promise.all([H, J].map((i) => pt(["launch", "--lease", L, "--inst", i], { timeoutSec: 240 })));
  if (!c.add("launch", la.every((x) => x.ok), la.map((x) => x.error || x.pid).join(" "))) throw new Error("launch");
  const b = await pt(["flow", "boot", "--lease", L, "--inst", H], { timeoutSec: 240 });
  if (!c.add("host-boot", b.ok, b.failed?.why || "menu")) throw new Error("boot");
  await verb(L, H, `m6t.post2 WXMsg.SetDataResource WXD.Level.LastPlayed ${MAP}`);
  const f = await pt(["flow", "localnet", "--lease", L, "--launched", "--run-id", `core-reads-${STAMP}`, "--timeout", "530"], { timeoutSec: 540 });
  if (!c.add("flow-localnet", f.ok, f.ok ? `${Math.round((f.ms || 0) / 1000)} s` : JSON.stringify(f.failed || f.error).slice(0, 300))) throw new Error("localnet");
  await sleep(4000);
  // 20k sweeps on each peer, spread over the turns (a different seed per peer; both logged)
  const seeds = { [H]: SEED, [J]: SEED + 1 };
  for (const i of [H, J]) c.fact(`stress-${i}`, await crl(i, `return CR_READS.stress(12, ${seeds[i]})`));
  let after = 0, fired = 0, tries = 0;
  const per = [];
  const stats = {};
  while ((fired < TURNS || [H, J].some((i) => !(stats[i]?.sweeps >= NETSWEEPS))) && tries < TURNS + 10) {
    tries++;
    const w = await waitTurn(L, after, 150);
    if (!w.ok) { per.push({ wait: w.why || w.error }); log("turn wait failed", w.why || w.error); break; }
    const X = w.local, T = w.turn;
    if (per.length < 2) {   // the reading team online: each peer reads its own team's inventory and no other, on its own and on the other's turn
      for (const i of [H, J]) {
        const r = await cl(i, "local r = {cur = wum.game.turn().team, mine = wum.game.turn().mine} for _, t in ipairs(wum.game.teams()) do local x, why = wum.game.ammo(t.slot) r['t' .. t.slot] = x and 'READ' or why end return wum.json.encode(r)");
        c.fact(`viewer-${T}-${i}`, r);
        const own = i === X ? w.team : 1 - w.team;
        c.add(`online-ammo-own-only-turn${T}-${i}`, r?.[`t${own}`] === "READ" && r?.[`t${1 - own}`] === "not-allied", r);
      }
    }
    const sel = await pt(["turn", "select", "--lease", L, "--inst", X, "--weapon", "bazooka", "--via", "kit"], { timeoutSec: 60, quiet: true });
    const fr = await pt(["turn", "fire", "--lease", L, "--inst", X, "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], { timeoutSec: 90, quiet: true });
    if (fr.ok) fired++;
    const st = {};
    for (const i of [H, J]) { const s = await pt(["turn", "settle", "--lease", L, "--inst", i, "--turn", String(T), "--sec", "75"], { timeoutSec: 100, quiet: true }); st[i] = s.ok ? "ok" : s.why || "no"; }
    for (const i of [H, J]) stats[i] = J_(await crl(i, "return CR_READS.stats()"));
    per.push({ turn: T, team: w.team, on: X, select: sel.ok || sel.why, fire: fr.ok || fr.why, settle: st, sweeps: { [H]: stats[H]?.sweeps, [J]: stats[J]?.sweeps } });
    log(`turn ${T} on ${X}: fire ${fr.ok}; sweeps ${H}=${stats[H]?.sweeps} ${J}=${stats[J]?.sweeps}`);
    after = T;
  }
  for (const i of [H, J]) { await crl(i, "return CR_READS.stress(0, 0)"); stats[i] = J_(await crl(i, "return CR_READS.stats()")); }
  save("turns.json", per);
  c.fact("turns", per);
  c.fact("sweepStats", stats);
  c.add("fired-turns", fired >= TURNS, `${fired} fired of ${tries} turns (need ${TURNS}); active machines ${[...new Set(per.map((p) => p.on).filter(Boolean))].join(",")}`);
  c.add("sweeps-per-peer", [H, J].every((i) => stats[i]?.sweeps >= NETSWEEPS && stats[i]?.errors === 0), Object.fromEntries([H, J].map((i) => [i, { sweeps: stats[i]?.sweeps, hits: stats[i]?.hits, budget: stats[i]?.budget, errors: stats[i]?.errors, seed: seeds[i] }])));
  c.fact("shot-end", { [H]: await grab(L, H, lbl(`end-${H}`), "mtgrab"), [J]: await grab(L, J, lbl(`end-${J}`), "mtgrab") });
  const ds = await pt(["desync", "--lease", L, "--turns", "3", "--exempt", "cr-reads,va-probe"], { timeoutSec: 200 });
  save("desync.json", ds);
  c.add("desync", ds.pass === true && ds.verdict === "PASS", { verdict: ds.verdict, failed: ds.failed, checks: (ds.checks || []).map((x) => `${x.name}:${x.pass}:${String(x.detail).slice(0, 110)}`) });
  for (const i of [H, J]) {
    const tev = (await logs(L, i, { src: "net", grep: "TurnEndValFailed|Net\\.Error\\.", limit: 200 })).lines;
    c.add(`no-TurnEndValFailed-${i}`, !tev.some((l) => /TurnEndValFailed/.test(l)), tev.slice(0, 4));
  }
}
async function pairEnd() {
  if (!L) return null;
  for (const i of [H, J]) {
    try { fs.writeFileSync(`${OUT}/${RUN}-${i}-melange-lines.log`, (await melange(i, null, "\\[gamestate\\] sweep|\\[wormsign\\]|ASSERT|Lua error|cr-reads|DESYNC|TurnEndVal|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
  }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.fact("release", { ok: rel.ok, save: rel.restored?.save });
  const out = await finish(L, c, { evDir: OUT });
  save("result.json", { lease: L, pass: out.pass, checks: c.list, facts: c.facts });
  const lease = L; L = null;
  return { lease, pass: out.pass };
}

// ---------------------------------------------------------------- main
let failed = null;
try {
  if (RUN === "base") await baseMain();
  else if (RUN === "solo") await soloMain();
  else if (RUN === "pair") await pairMain();
  else throw new Error("usage: node core-reads.mjs base|solo|pair");
} catch (e) { failed = e; log("stopped:", e.stack || e.message); if (c) c.add("completed", false, String(e.message || e)); }
const res = RUN === "pair" ? await pairEnd() : await soloEnd();
console.log(JSON.stringify({ ok: !!res?.pass && !failed, run: RUN, lease: res?.lease, failed: c ? c.list.filter((x) => !x.pass).map((x) => `${x.name}: ${x.detail}`.slice(0, 300)) : [String(failed)] }));
process.exit(res?.pass && !failed ? 0 : 1);
