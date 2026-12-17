// mentat-netpair.mjs (gt-net-pair, DESIGN 6.3 N1-N4, N10, N11 and Performance): Mentat teams in real LocalNet pair matches.
//
//   node mentat-netpair.mjs run <phase> <tag>     one lease, one match (or one gate attempt), the analysis, the release
//   node mentat-netpair.mjs analyze <run dir>     read a saved run directory again (summary.json)
//   node mentat-netpair.mjs stage                 build the test mod set under SCRATCH/mods
//
//   phases  base   no-AI baseline: 2 human teams (same mods, same build; the frame times and PANIC pauses to compare)
//           n1     2 humans + 1 Mentat (LEVEL 1..6, owner = the joiner, asked for and approved through Landsraad's Teams tab)
//           n2     2 humans + 2 Mentats (one per owner), each human allied with its Mentat; LEVELS=a,b (default 3,6)
//           n3     as n1, plus the owner's mouse, keys, panel and weapon hotkey during its AI turns (pilot.raw on every poster)
//           n10    n2 with Kanly, Holo and CHOAM enabled (LEVELS=3,6)
//           n11    n1 at CPU3 with the owner's Mentat silent for FALL=2,5 of its turns (the stock CPU3 clone plays them)
//           gate   a start gate: GATE=a (0.20 joiner) | b (joiner without Mentat) | c (joiner with another Mentat version)
//   env     TURNS=30 (completed turns before the stop), LEVEL=3, LEVELS=3,6, UNFOCUS=1 (owner window behind another one),
//           SEED=20261216 (Landsraad's roster rng), HP=1000, WORMS=3, TT=20000 (turn time ms), INSTS=A,B (a fixed pair),
//           BUILD=<core dist dir>, OUT=<dir>
//
// Every phase: a pair lease (waits for as long as it takes), SaveSandbox on, [Wormsign] Record=0 (n3 records, into the
// instance's own replays-va folder), shot names start with "gt-net-pair-", pt desync before the release. The humans play
// with `pt turn fire` (one shot a turn). The Mentats are asked for by the joiner and approved by the host in Landsraad's
// roster (R.ask / R.approve), or added by the host (R.add) for its own.
import fs from "node:fs";
import path from "node:path";
import { spawn, spawnSync, execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import * as M from "./mentat-lib.mjs";
import { writeAiwatch } from "./aiwatch.mjs";
import { pt, lua, luaTry, verb, grab, sleep, makeTestCopy, rulesLobby, LS } from "./landsraad-lib.mjs";

const E = process.env;
const HERE = path.dirname(fileURLToPath(import.meta.url)).replace(/\\/g, "/");
const TE = (E.TESTENV || "C:/Users/Jamin/Desktop/WUMFix/testenv").replace(/\\/g, "/");
const SCR = (E.SCRATCH || "C:/Users/Jamin/AppData/Local/Temp/claude/s/343997517918/scratchpad/ai/gtnetpair").replace(/\\/g, "/");
const BUILD = (E.BUILD || "C:/Users/Jamin/Desktop/melange-wt-m21-gt-regression/dist-va-gtreg").replace(/\\/g, "/");
const BUILD20 = (E.BUILD20 || "C:/Users/Jamin/Desktop/melange-wt-020/dist-va-w32-final").replace(/\\/g, "/");
const PLUG = (E.PLUGINS || "C:/Users/Jamin/Desktop/melange-plugins-gt-net-pair").replace(/\\/g, "/");
const LS_WT = (E.LANDSRAAD_WT || "C:/Users/Jamin/Desktop/melange-plugins-landsraad-roster").replace(/\\/g, "/");
const PLUGIN_REPO = "C:/Users/Jamin/Desktop/melange-plugins";
const PROBE = (E.PROBE_MOD || "C:/Users/Jamin/Desktop/melange-private-mentat-harness/testmods/va-probe").replace(/\\/g, "/");
const PERSONAS = ["tactician", "fremen", "reaver", "bene-gesserit", "swordmaster", "smuggler", "navigator", "sardaukar"];
const EXEMPT = "va-probe,va-aiwatch,va-frametime";

const j = (x) => JSON.stringify(x);
const num = (v, d) => (v === undefined || v === "" ? d : Number(v));

// ---------------------------------------------------------------- the test mods
function gitArchive(branch, sub, out) {
  fs.rmSync(out, { recursive: true, force: true });
  fs.mkdirSync(out, { recursive: true });
  const tarName = `${path.basename(out)}.tar`, cwd = path.dirname(out);
  execFileSync("git", ["-C", PLUGIN_REPO, "archive", "--format=tar", "-o", `${cwd}/${tarName}`, `${branch}:${sub}`], { stdio: "inherit" });
  execFileSync("tar", ["-xf", tarName, "-C", path.basename(out)], { stdio: "inherit", cwd });
  fs.rmSync(`${cwd}/${tarName}`, { force: true });
  return out;
}
const specOf = (dir) => JSON.parse(fs.readFileSync(`${dir}/spice.json`, "utf8"));
const setSpec = (dir, f) => { const s = specOf(dir); f(s); fs.writeFileSync(`${dir}/spice.json`, JSON.stringify(s, null, 2)); };

// va-frametime: a test-only client mod. The wall time between two frames (wum.peer.now, a monotonic ms clock), kept in
// 1 ms buckets per phase ("ownai" = a turn of an AI team this machine plays, "other" = everything else); the totals go to the
// session log every 15 s, and a frame over 150 ms is logged on its own.
const FRAMETIME_LUA = String.raw`
local B = {ownai = {}, other = {}, all = {}}
local N = {ownai = 0, other = 0, all = 0}
local MAXMS = {ownai = 0, other = 0, all = 0}
local last, phase, turnIdx, inmatch = nil, "other", 0, false
local function put(k, ms)
  local b = math.min(math.floor(ms), 999)
  B[k][b] = (B[k][b] or 0) + 1
  N[k] = N[k] + 1
  if ms > MAXMS[k] then MAXMS[k] = ms end
end
wum.events.on("melange.turn", function(e)
  phase = (e.pilot and e.ai) and "ownai" or "other"
  turnIdx = e.index or 0
  if not inmatch then inmatch = true; last = nil end
  wum.log.info("turnevt " .. wum.json.encode({index = e.index, team = e.team, mine = e.mine, ai = e.ai, pilot = e.pilot, fallback = e.fallback}))
end)
wum.events.on("melange.match.end", function() phase = "other"; inmatch = false; last = nil end)
wum.events.on("melange.frame", function()
  local now = wum.peer.now()
  if last and inmatch then
    local dt = now - last
    if dt >= 0 and dt < 60000 then
      put("all", dt)
      put(phase, dt)
      if dt > 150 then wum.log.info("ft-big " .. string.format("%.1f", dt) .. " " .. phase .. " turn " .. turnIdx) end
    end
  end
  last = now
end)
local function flush()
  local o = {}
  for k, h in pairs(B) do
    local items = {}
    for b, c in pairs(h) do items[#items + 1] = b .. ":" .. c end
    o[k] = {n = N[k], max = MAXMS[k], h = table.concat(items, ",")}
  end
  wum.log.info("ft " .. wum.json.encode(o))
end
wum.timers.every(15, flush)
wum.events.on("melange.match.end", flush)
FRAMETIME = {flush = flush}
`;
function writeFrametime(outDir) {
  const dir = `${outDir}/va-frametime`;
  fs.rmSync(dir, { recursive: true, force: true });
  fs.mkdirSync(`${dir}/client`, { recursive: true });
  fs.writeFileSync(`${dir}/spice.json`, JSON.stringify({ spiceVersion: 1, id: "va-frametime", version: "0.1.0", name: "VA frame times", authors: ["Melange"],
    description: "Test only, never in the Store: wall time between frames per phase (gt-net-pair).", melange: { range: ">=0.17.0" }, kind: "client-only",
    defaultEnabled: false, entry: { client: "client/init.lua" } }, null, 2));
  fs.writeFileSync(`${dir}/client/init.lua`, FRAMETIME_LUA);
  return dir;
}

/** The mod set every phase uses: {id: dir}. Built once into SCR/mods (the Mentat test copy has its range lowered). */
export function stage({ force = false } = {}) {
  const root = `${SCR}/mods`;
  const out = {};
  const mark = `${root}/.stamp`;
  const mentatSrc = `${PLUG}/plugins/mentat/mod`;
  const stamp = j({ ls: gitHead(LS_WT), mentat: gitHead(PLUG), kindjal: gitRev("kindjal-1.6"), fold: "steam-1.1.0" });
  const fresh = !force && fs.existsSync(mark) && fs.readFileSync(mark, "utf8") === stamp;
  fs.mkdirSync(root, { recursive: true });
  if (!fresh) {
    makeTestCopy(LS_WT, `${root}/landsraad`);
    fs.rmSync(`${root}/mentat`, { recursive: true, force: true });
    fs.cpSync(mentatSrc, `${root}/mentat`, { recursive: true });
    setSpec(`${root}/mentat`, (s) => { s.melange.range = ">=0.20.0"; });       // the 0.21 build still reports 0.20.0
    gitArchive("kindjal-1.6", "plugins/kindjal/mod", `${root}/kindjal`);
    // the git branch holds no built levels (assets/levels): the Steam folder's Foldspace 1.1.0 has them
    fs.rmSync(`${root}/foldspace`, { recursive: true, force: true });
    fs.cpSync("C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace", `${root}/foldspace`, { recursive: true });
    for (const p of ["kanly", "holo", "choam"]) { fs.rmSync(`${root}/${p}`, { recursive: true, force: true }); fs.cpSync(`${PLUG}/plugins/${p}/mod`, `${root}/${p}`, { recursive: true }); }
    writeAiwatch(root, { setup: "gt-net-pair", arm: "net", allTurns: true });
    writeFrametime(root);
    fs.writeFileSync(mark, stamp);
  }
  for (const id of ["landsraad", "mentat", "kindjal", "foldspace", "kanly", "holo", "choam", "va-aiwatch", "va-frametime"]) out[id] = `${root}/${id}`;
  out["va-probe"] = PROBE;
  return out;
}
const gitHead = (wt) => spawnSync("git", ["-C", wt, "rev-parse", "HEAD"], { encoding: "utf8" }).stdout.trim();
const gitRev = (b) => spawnSync("git", ["-C", PLUGIN_REPO, "rev-parse", b], { encoding: "utf8" }).stdout.trim();

// ---------------------------------------------------------------- reading the logs
const RE_START = /^(\S+) .*\[cpu\] turn (\d+) team (\d+) starts: (human|computer) owner (\S+) simT=(\d+)/;
const RE_END = /\[cpu\] turn (\d+) team (\d+) ended: inputs=(\d+) idle=(\d+) dead=(\d+) simT=(\d+)/;
export function cpuTurns(text) {
  const t = new Map();
  for (const l of text.split("\n")) {
    let m = RE_START.exec(l);
    if (m) { t.set(+m[2], { ...(t.get(+m[2]) || {}), turn: +m[2], team: +m[3], kind: m[4], owner: m[5], simT: +m[6], at: m[1] }); continue; }
    m = RE_END.exec(l);
    if (m) t.set(+m[1], { ...(t.get(+m[1]) || { turn: +m[1], team: +m[2] }), ended: true, inputs: +m[3], idle: +m[4], dead: +m[5], endT: +m[6] });
  }
  return t;
}

// ---------------------------------------------------------------- one run
export async function run(phase, tag) {
  const OUT = `${E.OUT || SCR}/run-${tag}`;
  fs.mkdirSync(OUT, { recursive: true });
  const log = (...m) => { const s = `[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}`; console.log(s); fs.appendFileSync(`${OUT}/run.log`, s + "\n"); };
  const checks = [];
  const check = (name, pass, detail) => { checks.push({ name, pass: !!pass, detail: typeof detail === "string" ? detail : j(detail).slice(0, 600) }); log("CHECK", name, pass ? "PASS" : "FAIL", String(typeof detail === "string" ? detail : j(detail)).slice(0, 300)); return !!pass; };
  const cfg = {
    phase, tag, turns: num(E.TURNS, 30), level: num(E.LEVEL, 3), levels: (E.LEVELS || "3,6").split(",").map(Number), seed: num(E.SEED, 20261216),
    hp: num(E.HP, 1000), worms: num(E.WORMS, 3), tt: num(E.TT, 20000), unfocus: !!E.UNFOCUS, gate: E.GATE || "a", fall: (E.FALL || "2,5").split(",").map(Number),
    build: BUILD, startedAt: new Date().toISOString(),
  };
  const mods = stage();
  const withOthers = phase === "n10";
  const ids = ["va-probe", "va-aiwatch", "va-frametime", "landsraad", "foldspace", "kindjal", ...(phase === "base" ? [] : ["mentat"]), ...(withOthers ? ["kanly", "holo", "choam"] : [])];
  if (phase === "gate") { if (!ids.includes("mentat")) ids.push("mentat"); }
  let L = null, insts = [], H = null, G = null;
  const key = {};
  const sdirs = {};
  const mlog = (i) => { try { return fs.readFileSync(`${TE}/${i}/Melange/Melange.log`, "utf8"); } catch { return ""; } };
  const alive = () => L && fs.existsSync(`${TE}/.va/leases/lease-${L}.json`);
  const ltx = (i, code) => lua(L, i, code, { mod: "landsraad" });
  const D = (code) => `local D=LANDSRAAD_DBG local R=D.ST.ROSTER ${code}`;
  const q = async (i, code) => { const v = await ltx(i, D(code)); try { return typeof v === "string" ? JSON.parse(v.trim().split("\n").pop()) : v; } catch { return v; } };
  const shot = (i, n) => grab(L, i, `gt-net-pair-${tag}-${n}`).catch(() => null);
  const summary = { cfg, checks, facts: {} };
  const fact = (k, v) => { summary.facts[k] = v; };
  try {
    // ---- lease
    const want = E.INSTS ? E.INSTS.split(",") : null;
    for (let k = 0; k < 4000 && !L; k++) {
      const req = { agent: "gt-net-pair", purpose: `gt-net-pair ${phase} ${tag}`, guards: "on,matchStarted,allowKills,allowWater,freezeSec=90,stopOnDesync", maxMinutes: phase === "gate" ? 25 : 70, waitSec: 3600 };
      const r = want ? await M.lease({ mode: "inst", insts: want, ...req }, req) : await M.leasePair(req);
      if (r.ok) { L = r.lease; insts = r.insts; } else log("lease wait", j(r).slice(0, 160));
    }
    [H, G] = insts;
    log("lease", L, "host", H, "joiner", G, "build", BUILD);
    fact("lease", { id: L, host: H, joiner: G });
    const gb = freeGb(); if (gb < 20) throw new Error(`C: has ${gb} GB free`);
    // ---- deploy
    const modArg = ids.map((x) => `${x}=${mods[x]}`).join(",");
    const ini = ["Rules.Dir=Melange/rules-gtnetpair", `Wormsign.Record=${phase === "n3" ? 1 : 0}`, "LuaConsole.MatchConsoleOnline=1", "LocalNet.PeerTimeoutMs=30000",
      ...(["n3", "n11", "gate"].includes(phase) ? ["Testing.Enabled=1"] : []), "CpuTest.StockTrace=0"];
    const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "net", "--mods", modArg, "--only", ids.join(","), "--exempt", EXEMPT, ...ini.flatMap((x) => ["--ini", x])], { timeoutSec: 400 });
    if (!check("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
    fact("build", d.build);
    fact("mods", Object.fromEntries(ids.filter((x) => x !== "va-probe").map((x) => [x, specOf(mods[x]).version])));
    if (phase === "gate") gatePrep(cfg.gate, G, mods, log);
    // ---- launch, boot, lobby
    for (const i of insts) {
      let ok = false;
      for (let k = 0; k < 4 && !ok; k++) { const r = await pt(["launch", "--lease", L, "--inst", i, "--ready-sec", "420"], { timeoutSec: 460 }); ok = r.ok; if (ok) sdirs[i] = r.sessionDir; else await sleep(10000); }
      if (!ok) throw new Error("launch " + i);
    }
    // CHOAM (n10) asks for network access in a modal that takes the menu's keys: answer "Keep offline" (the button is at 596,683 of the 1280x720 window) before the flow's key presses
    if (withOthers) for (const i of insts) {
      await sleep(5000);
      await shot(i, `consent-before-${i}`);
      const r = await pt(["keys", "--lease", L, "--inst", i, "--seq", "mouse 596 683;wait 400;click left 150;wait 600"], { timeoutSec: 60, quiet: true });
      log("consent click", i, r.ok);
      await sleep(1500);
      await shot(i, `consent-after-${i}`);
    }
    for (const i of insts) {
      let b = await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 300 });
      if (b.ok) for (let k = 0; k < 4; k++) { b = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 260 }); if (b.ok) break; await shot(i, `netboot-retry-${k}`); await sleep(4000); const lv = await pt(["flow", "leave", "--lease", L, "--inst", i], { timeoutSec: 60 }); await sleep(3000); await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 300 }); }
      if (!b.ok) throw new Error("boot " + i);
    }
    if (!(await pt(["flow", "net-host", "--lease", L, "--inst", H], { timeoutSec: 200 })).ok) throw new Error("host");
    await sleep(3000);
    if (!(await pt(["flow", "net-join", "--lease", L, "--inst", G], { timeoutSec: 200 })).ok) throw new Error("join");
    for (const i of insts) await ltx(i, LS.cleanDraft);
    await sleep(6000);
    const rosterReady = async (i) => q(i, `return wum.json.encode({visible=R.visible(), ready=R.ready(), me=R.myKey(), peer=D.LOBBY.isPeer(), owner=D.LOBBY.isOwner()})`);
    for (const i of insts) fact("roster-" + i, await rosterReady(i));
    key[H] = summary.facts["roster-" + H]?.me; key[G] = summary.facts["roster-" + G]?.me;
    log("keys", j(key));
    // ---- the document and the roster
    const baseDoc = `{format="melange-rules-1", mode="vanilla/FE.Scheme.Standard", scheme={TurnTime=${cfg.tt}, RoundTime=3600000, WormHealth=${cfg.hp}}}`;
    await q(H, `R.seedRng(${cfg.seed}) D.ST.setActive(true) local ok=D.ST.commit(${baseDoc}, "gt-net-pair") D.ST.TEAMS.setAll(${cfg.worms}) return wum.json.encode({ok=ok, teams=D.ST.doc().teams})`);
    await q(G, `R.seedRng(${cfg.seed + 1}) return "seed"`);
    await sleep(3000);
    const lvl = (n) => (phase === "n10" || phase === "n2" ? cfg.levels[n] : cfg.level);
    const persona = (n) => PERSONAS[(lvl(n) + n) % PERSONAS.length];
    if (phase !== "base" && phase !== "gate") {
      const ask = async (level, withMe) => {
        const r = await q(G, `return wum.json.encode({ok=R.ask{level=${level},persona="${persona(1)}",worms=${cfg.worms},withMe=${withMe}}, n=#R.asks(), why=R.askRefusal()})`);
        check("joiner-asks", r?.ok === true, r);
        let p = [];
        for (let k = 0; k < 25 && p.length < 1; k++) { await sleep(1000); p = await q(H, `local o=wum.json.array({}) for i,r in ipairs(R.pending()) do o[i]={who=r.member.ref,level=r.level,persona=r.persona,worms=r.worms,withMe=r.withMe} end return wum.json.encode(o)`); }
        check("host-sees-request", p.length === 1 && p[0].who === key[G] && p[0].level === level, p);
        const a = await q(H, `local ok,why=R.approve(R.pending()[1]) return wum.json.encode({ok=ok,why=why,left=#R.pending()})`);
        check("host-approves", a?.ok === true && a.left === 0, a);
      };
      if (phase === "n2" || phase === "n10") {
        const a = await q(H, `local ok,why=R.add{level=${lvl(0)},persona="${persona(0)}",worms=${cfg.worms},withOwner=true} return wum.json.encode({ok=ok,why=why})`);
        check("host-adds-own", a?.ok === true, a);
        await ask(lvl(1), true);
      } else await ask(cfg.level, false);
    }
    if (phase === "gate") {
      const a = await q(H, `local ok,why=R.add{level=3,persona="tactician",worms=${cfg.worms}} return wum.json.encode({ok=ok,why=why})`);
      check("host-adds-own", a?.ok === true, a);
    }
    let doc = await q(H, `return wum.json.encode(D.ST.doc())`);
    fact("doc", doc);
    // both peers must agree on the document before the ready-up (phase gate: the held start is the point)
    let lob = null;
    for (let k = 0; k < 30; k++) { await sleep(1500); lob = await rulesLobby(L, H); if (lob && lob.members.length >= 1 && lob.members.every((x) => x.ack === "ok")) break; }
    fact("lobby", lob);
    const lobG = await rulesLobby(L, G);
    if (phase !== "gate") check("both-ack", lob?.members?.length >= 1 && lob.members.every((x) => x.ack === "ok") && lob.hash16 && lob.hash16 === lobG?.hash16, { host: lob?.hash16, joiner: lobG?.hash16, members: lob?.members });
    else fact("gate-lobby", { host: lob, joiner: lobG });
    if (phase === "gate") return await gateRun(cfg, { L, H, G, log, check, shot, mlog, summary, OUT, fact });
    await shot(H, "lobby-host"); await shot(G, "lobby-joiner");
    // ---- ready up, the match
    const mH = (await pt(["logs", "--lease", L, "--inst", H, "--mark"], { quiet: true })).mark;
    const rj = await pt(["flow", "ready", "--lease", L, "--inst", G], { timeoutSec: 120 });
    const rh = await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
    let started = false;
    for (let k = 0; k < 120 && !started; k++) { await sleep(1500); started = /===== match 1 in progress/.test(mlog(H)) && /===== match 1 in progress/.test(mlog(G)); }
    if (!check("match-started", started, { ready: [rj.ok, rh.ok] })) throw new Error("no match");
    fact("sessionDirs", sdirs);
    const t0 = Date.now();
    // ---- play
    const st = await play(cfg, { L, insts, H, G, key, log, mlog, alive, q, shot, check, OUT });
    fact("play", st);
    await sleep(25000);                                   // the last turn plays out
    for (const i of insts) await verb(L, i, "cpu.status");
    // frame times flush
    for (const i of insts) await luaTry(L, i, "FRAMETIME.flush() return 1", { mod: "va-frametime" });
    await sleep(1500);
    const dz = await pt(["desync", "--lease", L, "--turns", E.DESYNT || "10", "--exempt", EXEMPT], { timeoutSec: 240 });
    fs.writeFileSync(`${OUT}/desync.json`, JSON.stringify(dz, null, 1));
    check("desync", dz.verdict === "PASS" || dz.pass === true, { verdict: dz.verdict, failed: dz.failed });
    fact("desync", { verdict: dz.verdict, failed: dz.failed, checks: dz.checks?.map((c) => `${c.name}:${c.pass ? "ok" : "FAIL"} ${String(c.detail).slice(0, 140)}`) });
    summary.wallMin = +((Date.now() - t0) / 60000).toFixed(1);
    for (const i of insts) { try { fs.copyFileSync(`${sdirs[i]}/events.jsonl`, `${OUT}/events-${i}.jsonl`); } catch (e) { log("events copy", i, e.message); } }
    for (const i of insts) fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i));
    await pt(["collect", "--lease", L, "--scenario", `gt-net-pair-${tag}`, "--worktree", path.resolve(HERE, "../../..")], { timeoutSec: 200 });
  } catch (e) {
    log("ERROR", e.stack || e.message); check("ran", false, e.message);
    for (const i of insts) { await shot(i, "err-" + i); }
  } finally {
    for (const i of insts) { try { fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i)); } catch { /* none */ } }
    if (L) log("release", j(await pt(["release", "--id", L], { timeoutSec: 200 })).slice(0, 200));
  }
  try { const a = analyze(OUT); summary.analysis = a; } catch (e) { log("analyze", e.message); }
  summary.pass = checks.every((c) => c.pass);
  fs.writeFileSync(`${OUT}/summary.json`, JSON.stringify(summary, null, 1));
  log("END", summary.pass ? "PASS" : "FAIL");
}

const freeGb = () => { try { const r = spawnSync("powershell", ["-NoProfile", "-c", "[math]::Round((Get-PSDrive C).Free/1GB)"], { encoding: "utf8" }); return Number(r.stdout.trim()); } catch { return 999; } };

// ---------------------------------------------------------------- the match loop
/** Plays until cfg.turns turns ended: the humans shoot, N3 mashes the owner's inputs, N11 silences its turns, UNFOCUS puts a window over the owner. */
async function play(cfg, c) {
  const { L, insts, H, G, key, log, mlog, alive, q, shot, check, OUT } = c;
  const owner = cfg.phase === "base" ? null : (cfg.phase === "n2" || cfg.phase === "n10" ? null : G);
  const handled = new Set(), baseMap = new Map();
  const st = { shots: 0, shotFails: 0, mash: 0, silent: [], stop: null, aiTurns: 0, humanTurns: 0 };
  let lastNew = Date.now(), lastAlive = 0, lastLoad = 0, seenEnded = 0, unfocused = false, notepad = null;
  const silentTurns = new Set(cfg.fall);
  const t0 = Date.now();
  const maxMs = 66 * 60000 - (Date.now() - t0);
  const fire = async (inst, turn) => {
    for (let k = 0; k < 3; k++) {
      await sleep(k === 0 ? 4000 : 2500);
      if (cfg.phase !== "base") {
        const cur = [...cpuTurns(mlog(inst)).values()].pop();
        if (!cur || cur.turn !== turn || cur.ended) return false;                 // never press after the turn has ended
      }
      const r = await pt(["turn", "fire", "--lease", L, "--inst", inst, "--via", "auto", "--power", String(300 + 300 * ((turn * 7) % 5)), "--max-shots", "1", "--force", "--sec", "30"], { timeoutSec: 80, quiet: true });
      if (r.ok) { st.shots++; return true; }
      if (/not in a match|not the active/.test(r.why || "")) return false;
    }
    st.shotFails++;
    return false;
  };
  const mash = async (inst, turn) => {
    const R = ["button Input.MoveForwardPressed", "button Input.FirePressed", "button Input.FireReleased", "mouse Input.AimMouse 90 70", "mouse Input.MouseMoved 50 50",
      "string Input.SomeInputFrom WormMoving", "int Weapon.DelayedPanelChanged 2", "float Input.AimUpPressed 1", "two-float Input.AimMouse 1 1", "button Input.OpenPanelPressed", "button Input.LeftMousePressed"];
    const seq = R.map((x) => "pilot.raw " + x).join(";") + ";va.press Input.Jump 100;va.press Input.Fire 150;va.press Input.AimUp 200;key W;key SPACE;key 1;key F1;key F2;click right;wait 400;click;mouse 60 40;click left 150;key RETURN;wait 100";
    const r = await pt(["keys", "--lease", L, "--inst", inst, "--seq", seq], { timeoutSec: 90, quiet: true });
    st.mash++;
    st.mashLog = [...(st.mashLog || []), { turn, ok: r.ok }];
    log("MASH", turn, inst, r.ok);
  };
  while (alive() && Date.now() - t0 < maxMs) {
    const logs = { [H]: mlog(H), [G]: mlog(G) };
    const turns = cfg.phase === "base" ? baseMap : cpuTurns(logs[H]);
    if (cfg.phase === "base") await baseTurns(L, H, G, turns, key);     // a match without a roster has no [cpu] lines: the probe says whose turn it is
    const list = [...turns.values()].sort((a, b) => a.turn - b.turn);
    const ended = list.filter((t) => t.ended).length;
    if (ended > seenEnded) { seenEnded = ended; lastNew = Date.now(); }
    if (cfg.phase !== "base" && !st.sawAi && list.some((t) => t.kind === "computer")) st.sawAi = true;
    st.ended = ended;
    if (Date.now() - lastLoad > 120000) {
      lastLoad = Date.now();
      const n = Number(spawnSync("powershell", ["-NoProfile", "-c", "@(Get-Process WormsMayhem -ErrorAction SilentlyContinue).Count"], { encoding: "utf8" }).stdout.trim());
      (st.gamesRunning ||= []).push(n);
    }
    if (ended >= cfg.turns && list.every((t) => t.ended || t.turn === list[list.length - 1].turn)) { st.stop = `${ended} turns ended`; break; }
    if (Date.now() - lastNew > 300000) { st.stop = "no new turn for 300 s"; break; }
    if (Date.now() - lastAlive > 10000) {
      lastAlive = Date.now();
      const alive4 = await aliveTeams(L, H);
      if (alive4 && alive4.alliancesLeft <= 1 && alive4.known) { st.stop = "one alliance left: " + j(alive4); break; }
    }
    const cur = list[list.length - 1];
    if (cur && !cur.ended && !handled.has(cur.turn)) {
      const mine = cur.owner === key[H] ? H : cur.owner === key[G] ? G : null;
      if (cur.kind === "human" && !mine && cfg.phase === "base") { await sleep(500); continue; }    // the probe has not shown whose machine plays it yet
      handled.add(cur.turn);
      if (cur.kind === "human" && mine) {
        st.humanTurns++; log("TURN", cur.turn, "team", cur.team, "human on", mine);
        fire(mine, cur.turn).then((ok) => log("shot", cur.turn, ok));
      } else if (cur.kind === "computer") {
        st.aiTurns++; log("TURN", cur.turn, "team", cur.team, "AI on", mine, "ai turn", st.aiTurns);
        if (cfg.phase === "n3" && mine && [2, 3, 5, 7, 9].includes(st.aiTurns)) { (async () => { let now = null; for (let k = 0; k < 20; k++) { now = [...cpuTurns(mlog(mine)).values()].pop(); if (now && now.turn === cur.turn) break; await sleep(1000); } await sleep(3500); now = [...cpuTurns(mlog(mine)).values()].pop(); if (now && now.turn === cur.turn && !now.ended) await mash(mine, cur.turn); else log("no mash: turn", cur.turn, "is over"); })(); }
        if (cfg.phase === "n11" && mine && silentTurns.has(st.aiTurns + 1)) { st.silent.push(`after turn ${cur.turn}`); await ltxMentat(L, mine, `return tostring(MENTAT_TEST.exec{silent=1})`); log("SILENT is set: the owner's next AI turn (ai turn", st.aiTurns + 1, ") posts nothing"); }
        if (cfg.unfocus && !unfocused && mine && st.aiTurns >= 1) { notepad = await unfocusOwner(mine, log); unfocused = true; st.unfocused = notepad; }
      }
    }
    await sleep(1200);
  }
  if (unfocused && notepad?.pid) { try { process.kill(notepad.pid); } catch { /* gone */ } }
  return st;
}
/** No-roster match: fills `turns` (the cpuTurns shape) from the two probes: a turn is "started" when a probe shows it, "ended" once a later one shows. */
async function baseTurns(L, H, G, turns, key) {
  const r = await pt(["turn", "state", "--lease", L], { quiet: true, timeoutSec: 30 });
  let top = 0;
  for (const [inst, b] of Object.entries(r.byInst || {})) {
    if (!b || b.scene !== "match" || !b.turn) continue;
    top = Math.max(top, b.turn);
    const t = turns.get(b.turn) || { turn: b.turn, team: b.team, kind: "human", owner: null, simT: b.tick };
    if (b.localTurn) t.owner = key[inst];
    t.team = b.team;
    turns.set(b.turn, t);
  }
  for (const t of turns.values()) if (t.turn < top) { t.ended = true; t.inputs = t.inputs ?? 1; }
}
const ltxMentat = (L, i, code) => lua(L, i, code, { mod: "mentat" }).catch((e) => String(e.message));

/** Alive worms per team and the alliances left, from the host's probe. {known, alliancesLeft} (known false when the probe is silent). */
async function aliveTeams(L, H) {
  const r = await pt(["turn", "state", "--lease", L, "--inst", H], { quiet: true, timeoutSec: 30 });
  const b = r.byInst?.[H];
  if (!b || !Array.isArray(b.alive)) return null;
  const sides = await luaTry(L, H, `local o={} for _,t in ipairs(wum.game.teams()) do o[#o+1]=(t.alliance or t.slot) end return wum.json.encode(o)`, { mod: "landsraad" });
  let al = null; try { al = JSON.parse(sides.value); } catch { /* no sides */ }
  const left = new Set();
  b.alive.forEach((n, i) => { if (n > 0) left.add(al ? al[i] ?? i : i); });
  return { known: true, alive: b.alive, alliancesLeft: left.size };
}

/** Another window over the owner's: start notepad (mine; stopped at the end) and activate it. Returns {pid, foreground}. */
async function unfocusOwner(inst, log) {
  const np = spawn("notepad.exe", [], { windowsHide: false, detached: false });
  await sleep(2500);
  const ps = `Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public class FW { [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow(); [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p); }'; $w=New-Object -ComObject WScript.Shell; [void]$w.AppActivate(${np.pid}); Start-Sleep -Milliseconds 800; $p=0; [void][FW]::GetWindowThreadProcessId([FW]::GetForegroundWindow(),[ref]$p); $p`;
  const r = spawnSync("powershell", ["-NoProfile", "-c", ps], { encoding: "utf8" });
  const fg = Number(String(r.stdout).trim().split("\n").pop());
  const game = spawnSync("powershell", ["-NoProfile", "-c", `(Get-CimInstance Win32_Process -Filter "Name='WormsMayhem.exe'" | Where-Object { $_.ExecutablePath -like '*testenv\\${inst}\\*' }).ProcessId`], { encoding: "utf8" }).stdout.trim();
  log("UNFOCUS", inst, "notepad pid", np.pid, "foreground pid", fg, "owner game pid", game, fg === Number(game) ? "(STILL FOCUSED)" : "(unfocused)");
  return { pid: np.pid, foreground: fg, ownerPid: Number(game), unfocused: fg !== Number(game) };
}

// ---------------------------------------------------------------- the gates (N4)
function gatePrep(g, J, mods, log) {
  const dir = `${TE}/${J}`;
  if (g === "a") {
    for (const n of ["melange.asi", "Melange.pdb", "Melange.exe"]) if (fs.existsSync(`${BUILD20}/${n}`)) fs.copyFileSync(`${BUILD20}/${n}`, `${dir}/${n}`);
    log("gate a: the joiner runs the 0.20 build", BUILD20);
  } else if (g === "b") {
    fs.rmSync(`${dir}/Mods/mentat`, { recursive: true, force: true });
    log("gate b: the joiner has no Mentat");
  } else if (g === "c") {
    setSpec(`${dir}/Mods/mentat`, (s) => { s.version = "1.0.1"; });
    log("gate c: the joiner's Mentat is 1.0.1 (the host's 1.0.0)");
  }
}
async function gateRun(cfg, c) {
  const { L, H, G, log, check, shot, mlog, summary, OUT, fact } = c;
  const mH = (mlog(H).length), mG = mlog(G).length;
  const rj = await pt(["flow", "ready", "--lease", L, "--inst", G], { timeoutSec: 120 });
  const rh = await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
  await sleep(45000);
  const inMatch = /===== match 1 in progress/.test(mlog(H)) || /===== match 1 in progress/.test(mlog(G));
  const hl = mlog(H).slice(mH).split("\n"), gl = mlog(G).slice(mG).split("\n");
  const pick = (ls) => ls.filter((l) => /starthold|ai_unavailable|can't use these rules|rules\] lobby: waiting|Handshake|mod.*mismatch|content/i.test(l)).slice(-12).map((l) => l.replace(/^\S+ \[[^\]]*\] \[\d+\] /, "").slice(0, 300));
  const lob = await rulesLobby(L, H);
  fact("gate", { gate: cfg.gate, ready: [rj.ok, rh.ok], inMatch, hostLines: pick(hl), joinerLines: pick(gl), lobby: lob });
  await shot(H, `gate-${cfg.gate}-host`); await shot(G, `gate-${cfg.gate}-joiner`);
  const why = [...pick(hl), ...pick(gl), lob?.why || ""].join(" | ");
  check(`gate-${cfg.gate}-no-match`, !inMatch, { inMatch });
  check(`gate-${cfg.gate}-held-with-reason`, /ai_unavailable|holds the start|can't use these rules|mods|Mentat|mentat/i.test(why), why.slice(0, 500));
  for (const i of [H, G]) { try { fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i)); } catch { /* */ } }
  summary.pass = checks_(summary).every((x) => x.pass);
  fs.writeFileSync(`${OUT}/summary.json`, JSON.stringify(summary, null, 1));
  await pt(["release", "--id", L], { timeoutSec: 200 });
  log("END gate", cfg.gate);
}
const checks_ = (s) => s.checks;

// ---------------------------------------------------------------- analysis of a saved run directory
const readJsonl = (f) => { try { return fs.readFileSync(f, "utf8").split("\n").filter(Boolean).map((l) => { try { return JSON.parse(l); } catch { return null; } }).filter(Boolean); } catch { return []; } };
const pctl = (hist, p) => { const n = hist.reduce((a, [, c]) => a + c, 0); if (!n) return null; let acc = 0; for (const [b, c] of hist) { acc += c; if (acc >= n * p) return b + 0.5; } return null; };
export function frameStats(recs) {
  // the last "ft" line of a session: cumulative per phase
  const last = recs.filter((r) => r.cat === "mod" && typeof r.msg === "string" && r.msg.startsWith("ft {")).pop();
  const big = recs.filter((r) => r.cat === "mod" && typeof r.msg === "string" && r.msg.startsWith("ft-big")).map((r) => r.msg.slice(7));
  if (!last) return null;
  const o = JSON.parse(last.msg.slice(3)), out = {};
  for (const [k, v] of Object.entries(o)) {
    const hist = String(v.h || "").split(",").filter(Boolean).map((x) => x.split(":").map(Number)).sort((a, b) => a[0] - b[0]);
    out[k] = { n: v.n, max: +Number(v.max).toFixed(1), p50: pctl(hist, 0.5), p95: pctl(hist, 0.95), p99: pctl(hist, 0.99), over50: hist.filter(([b]) => b >= 50).reduce((a, [, c]) => a + c, 0), over150: hist.filter(([b]) => b >= 150).reduce((a, [, c]) => a + c, 0) };
  }
  out.big = big.slice(0, 40);
  return out;
}
export function turnEvents(recs) {
  const ev = recs.filter((r) => r.cat === "mod" && typeof r.msg === "string" && r.msg.startsWith("turnevt {")).map((r) => { try { return JSON.parse(r.msg.slice(8)); } catch { return null; } }).filter(Boolean);
  const aiOwn = ev.filter((e) => e.pilot), aiAll = ev.filter((e) => e.ai);
  return { n: ev.length, ai: aiAll.length, ownerAi: aiOwn.length, ownerAiMineFalse: aiOwn.filter((e) => e.mine === false && e.ai === true).length, aiMineTrue: aiAll.filter((e) => e.mine === true).length, fallback: ev.filter((e) => e.fallback).map((e) => e.index) };
}
/** Frames over 150 ms of the owner's AI turns, told apart: inside the planning window (the turn's start to its last "decision:" line) or after it
 *  (the shot, the explosion, the settle). Also whether the other peer logged a big frame in the same turn (a stall both machines share is not the planner's). */
export function bigFrames(recs, otherRecs = []) {
  const win = new Map();
  for (const r of recs) {
    if (r.cat !== "mod" || typeof r.msg !== "string") continue;
    let m = /^turnevt (\{.*\})$/.exec(r.msg);
    if (m) { try { const e = JSON.parse(m[1]); if (e.pilot) win.set(e.index, { t0: r.t, t1: r.t }); } catch { /* */ } continue; }
    m = /^\[mentat\]\tdecision: turn (\d+) /.exec(r.msg);
    if (m && win.has(+m[1])) win.get(+m[1]).t1 = r.t;
  }
  const sharedTurns = new Set(otherRecs.filter((r) => r.cat === "mod" && /^ft-big /.test(r.msg || "")).map((r) => +(/turn (\d+)$/.exec(r.msg)?.[1])));
  const out = { planning: [], afterPlan: [], total: 0 };
  for (const r of recs) {
    const m = r.cat === "mod" && /^ft-big ([\d.]+) (\w+) turn (\d+)$/.exec(r.msg || "");
    if (!m || m[2] !== "ownai") continue;
    const w = win.get(+m[3]);
    const row = { ms: +m[1], turn: +m[3], t: r.t, sinceTurnStart: w ? +(r.t - w.t0).toFixed(2) : null, otherPeerBigSameTurn: sharedTurns.has(+m[3]) };
    out.total++;
    (w && r.t <= w.t1 + 0.05 ? out.planning : out.afterPlan).push(row);
  }
  return out;
}
export function panicCount(text) {
  // [watch] lines that show the throttle going paused=1 (every turn boundary pauses too: compare with the no-AI baseline the same way)
  let n = 0, was = 0, pauses = [];
  for (const l of text.split("\n")) {
    const m = /\[watch\] throttle paused=(\d)/.exec(l);
    if (!m) continue;
    const p = +m[1];
    if (p === 1 && was === 0) { n++; pauses.push(l.slice(0, 12)); }
    was = p;
  }
  return { pauses: n };
}
export function analyze(dir) {
  const out = { dir, peers: {} };
  const insts = fs.readdirSync(dir).filter((f) => /^Melange-[A-D]\.log$/.test(f)).map((f) => f[8]);
  const texts = Object.fromEntries(insts.map((i) => [i, fs.readFileSync(`${dir}/Melange-${i}.log`, "utf8")]));
  for (const i of insts) {
    const turns = cpuTurns(texts[i]);
    const list = [...turns.values()].sort((a, b) => a.turn - b.turn);
    const recs = readJsonl(`${dir}/events-${i}.jsonl`);
    const mentat = recs.filter((r) => r.cat === "mod" && typeof r.msg === "string" && r.msg.startsWith("[mentat]\tinputs:"));
    const ai = list.filter((t) => t.kind === "computer" && t.ended);
    const acted = ai.filter((t) => t.inputs > 0 || mentat.some((r) => new RegExp(`inputs: turn ${t.turn} team `).test(r.msg) && /\bskip\b|\bfall|walk/.test(r.msg)));
    out.peers[i] = {
      turns: list.length, ended: list.filter((t) => t.ended).length, human: list.filter((t) => t.kind === "human").length, computer: list.filter((t) => t.kind === "computer").length,
      aiEnded: ai.length, aiActed: acted.length, aiInputsZero: ai.filter((t) => !t.inputs).map((t) => t.turn),
      frame: frameStats(recs), panic: panicCount(texts[i]),
      luaErrors: recs.filter((r) => (r.lvl === "error" || /lua error|Lua error/.test(r.msg || "")) && r.cat === "mod").length,
      fallbackOn: (texts[i].match(/\[cpu\] fallback on/g) || []).length, fallbackOff: (texts[i].match(/\[cpu\] fallback off/g) || []).length, alive: (texts[i].match(/\[cpu\] alive:/g) || []).length,
      turnEvents: turnEvents(recs),
      bigFrames: bigFrames(recs, readJsonl(`${dir}/events-${insts.find((x) => x !== i)}.jsonl`)),
      lockDrops: (texts[i].match(/\[pilot\] lock: dropped/g) || []).length, lockSummaries: texts[i].split("\n").filter((l) => /\[pilot\] lock: turn/.test(l)).map((l) => l.replace(/^.*lock: /, "")).slice(0, 20),
      bad: texts[i].split("\n").filter((l) => /TurnEndValFailed|MissingTurnEndVal|InvalidValTimestamp|NETWORK TIMES NOT IN SYNC|DESYNC/.test(l)).slice(0, 5).map((l) => l.slice(0, 200)),
      rulesApplied: (texts[i].match(/\[rules\] applied (\w{16})/g) || []).slice(-1),
      turnLines: list.map((t) => `${t.turn}:${t.team}:${t.kind}:${t.inputs ?? "-"}:${t.simT}:${t.endT ?? "-"}`),
    };
  }
  // equal turn digests across peers: the same simT per turn start and end
  const ks = Object.keys(out.peers);
  if (ks.length === 2) {
    const [a, b] = ks, A = out.peers[a].turnLines, B = out.peers[b].turnLines, n = Math.min(A.length, B.length);
    const ignoreInputs = (s) => s.split(":").filter((_, k) => k !== 3).join(":");
    out.turnLinesEqual = A.slice(0, n - 1).every((x, k) => ignoreInputs(x) === ignoreInputs(B[k]));
  }
  // damage by side from the aiwatch rows (every turn of the match, written by the machine that sees it)
  const rows = {};
  for (const i of insts) for (const r of M.aiwatchRows(readJsonl(`${dir}/events-${i}.jsonl`).map((x) => x.msg || ""))) rows[`${r.turn}`] = r;
  const byTeam = {};
  for (const r of Object.values(rows)) {
    const t = (byTeam[r.team] ||= { team: r.team, level: r.level, ai: r.ai, turns: 0, enemy: 0, ally: 0, self: 0, kills: 0 });
    t.turns++; t.enemy += r.dmgEnemy || 0; t.ally += r.dmgAlly || 0; t.self += r.dmgSelf || 0; t.kills += r.kills || 0;
  }
  out.damage = Object.values(byTeam);
  return out;
}

// ---------------------------------------------------------------- command line
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [cmd, a, b] = process.argv.slice(2);
  if (cmd === "run") { await run(a || "n1", b || `${a}-${Date.now() % 1e6}`); process.exit(0); }
  else if (cmd === "analyze") { console.log(JSON.stringify(analyze(a), null, 1)); }
  else if (cmd === "stage") { console.log(JSON.stringify(stage({ force: true }), null, 1)); }
  else console.log("usage: mentat-netpair.mjs run <base|n1|n2|n3|n10|n11|gate> <tag> | analyze <dir> | stage");
}
