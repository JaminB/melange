#!/usr/bin/env node
// choam-net (gt-ch-2): CHOAM on a LocalNet pair, net safety. Pool P2 (C hosts, D joins).
//
//   node choam-net.mjs --run 1 [opts]   only C has CHOAM (D has the folder but the plugin is off): the client-only
//                                       handshake must succeed, C's terminal must not disturb D
//   node choam-net.mjs --run 2 [opts]   both C and D have CHOAM
//   options: --build <dist-va-*>  --choam <melange-plugins worktree>  --out <evidence dir>  --tag <t>  --turns 12
//            --minutes <lease>  --match-sec <hard cap of the match, default 780>
//
// One lease from start to release, always released (the release kills both games before a match end). Flow:
//   deploy (choam copy with a test hook, va-probe, va-kit with a plan that ends turns by itself, foldspace) -> launch -> boot
//   -> net-boot, net-host (C), net-join (D) -> lobby: CHOAM open with 4 panels, commands in all four, typed text,
//   Lua ms sampled on both machines -> CHOAM closed, ready up, match -> per turn: the spectator (a CHOAM machine) opens
//   the terminal and types with REAL keys (keybd_event, so DirectInput sees them), the active machine's worms must not
//   move; the active CHOAM machine's terminal must be collapsed and unfocused; one real WASD walk and one fired
//   bazooka per side -> 12+ turns -> `pt desync` -> collect -> release -> verdict.
// Test hook: the deployed CHOAM copy ends with `CHOAM._ns = {...}`; it is never committed to the plugin.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { fileURLToPath } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url)).split("\\").join("/");
const PT = `${HERE}/../pt.mjs`;
const NODE = process.execPath;
const argv = process.argv.slice(2);
const opt = (k, d) => { const i = argv.indexOf(`--${k}`); return i >= 0 ? argv[i + 1] : d; };
const RUN = Number(opt("run", 1));
const BUILD = opt("build", "C:/Users/Jamin/Desktop/melange-wt-018-fix-choam/dist-va-fxch");
const CHOAM_WT = opt("choam", "C:/Users/Jamin/Desktop/melange-plugins-choam");
const PRIVATE = "C:/Users/Jamin/Desktop/melange-private";
const FOLD = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const TAG = opt("tag", `r${RUN}`);
const TESTENV = "C:/Users/Jamin/Desktop/WUMFix/testenv";
const OUT = opt("out", `${TESTENV}/.va/scenarios/choam-net`).split("\\").join("/");
const TURNS = Number(opt("turns", 12));
const MATCH_SEC = Number(opt("match-sec", 780));
const AGENT = "gt-ch-2";
const HAS = { C: true, D: RUN === 2 };
fs.mkdirSync(OUT, { recursive: true });
const LOG = `${OUT}/net-run${RUN}-${TAG}.log`;
const log = (...m) => { const l = `${new Date().toISOString().slice(11, 19)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`; console.log(l); fs.appendFileSync(LOG, l + "\n"); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// ---------------------------------------------------------------- pt
function ptRaw(args, timeoutSec = 300) {
  return new Promise((resolve) => {
    const child = spawn(NODE, [PT, ...args, "--timeout", String(Math.min(timeoutSec, 540))], { windowsHide: true });
    let so = "", se = "";
    child.stdout.on("data", (d) => { so += d; });
    child.stderr.on("data", (d) => { se += d; });
    const kill = setTimeout(() => { try { child.kill(); } catch { /* gone */ } }, (Math.min(timeoutSec, 540) + 20) * 1000);
    child.on("close", () => {
      clearTimeout(kill);
      const last = so.trim().split("\n").pop();
      try { resolve(JSON.parse(last)); } catch { resolve({ ok: false, raw: (so + se).slice(-600) }); }
    });
  });
}
let LEASE = null;
const pt = (cmd, args = [], t) => ptRaw([cmd, ...(LEASE ? ["--lease", LEASE] : []), ...args], t);
const ptI = (inst, cmd, args = [], t) => pt(cmd, ["--inst", inst, ...args], t);
/** Lua on one machine. mod: "choam" (default where the machine has it) or null (the client target, no mod). */
async function lua(inst, code, { mod = undefined, tries = 2 } = {}) {
  const m = mod === undefined ? (HAS[inst] ? "choam" : null) : mod;
  for (let i = 0; i < tries; i++) {
    const r = await ptI(inst, "lua", [...(m ? ["--mod", m] : []), code], 60);
    if (r.ok) return r.value;
    if (i === tries - 1) return { error: r.error || r.text || r.raw || "lua failed" };
    await sleep(800);
  }
}
const luaJ = async (inst, code, o) => { const v = await lua(inst, `return wum.json.encode((function() ${code} end)())`, o); if (typeof v === "string") { try { return JSON.parse(v); } catch { return v; } } return v; };
const verb = (inst, v, t = 60) => ptI(inst, "verb", [v], t);
const cstate = (inst) => luaJ(inst, "return CHOAM.state()", { mod: "choam" });
async function grab(inst, label, via = "docshot") { const r = await ptI(inst, "grab", ["--label", label, "--via", via], 60); return r.ok ? path.basename(r.file) : null; }
async function stats(inst) {
  const r = await verb(inst, "lua.stats");
  const line = (r.lines || []).filter((l) => /\[sandbox\] lua\.stats/.test(l)).pop() || "";
  const g = (k) => { const m = line.match(new RegExp(`${k}=([\\d.]+)`)); return m ? Number(m[1]) : null; };
  return { faults: g("faults"), disabled: g("disabled"), ms: g("ms"), bytes: g("bytes") };
}

// ---------------------------------------------------------------- real keyboard (bin/keyin.exe)
const HWND = {};
function keyinExe() {
  const exe = `${HERE}/bin/keyin.exe`, src = `${HERE}/native/keyin.cs`;
  if (fs.existsSync(exe) && fs.statSync(exe).mtimeMs >= fs.statSync(src).mtimeMs) return exe;
  fs.mkdirSync(`${HERE}/bin`, { recursive: true });
  const csc = `${(process.env.WINDIR || "C:/Windows").split("\\").join("/")}/Microsoft.NET/Framework64/v4.0.30319/csc.exe`;
  const bs = (p) => p.split("/").join("\\");
  const r = spawnSync(csc, ["/nologo", "/platform:x64", "/optimize", `/out:${bs(exe)}`, bs(src)], { encoding: "utf8", windowsHide: true });
  if (r.status !== 0) throw new Error(`csc: ${r.stdout}${r.stderr}`.slice(0, 400));
  return exe;
}
function keyin(inst, mode, what, arg) {
  const r = spawnSync(keyinExe(), [String(HWND[inst]), mode, what, ...(arg !== undefined ? [arg] : [])], { encoding: "utf8", windowsHide: true, timeout: 30000 });
  try { return JSON.parse(r.stdout.trim().split("\n").pop()); } catch { return { ok: false, raw: (r.stdout + r.stderr).slice(0, 200) }; }
}
async function realText(inst, text) {
  let k = keyin(inst, "real", "text", text);
  for (let i = 0; i < 4 && !k.ok; i++) { await sleep(400); k = keyin(inst, "real", "text", text); } // other games steal the foreground
  return k;
}

// ---------------------------------------------------------------- the deployed copies
function choamCopy() {
  const src = `${CHOAM_WT}/plugins/choam/mod`;
  const dst = `${OUT}/mod-net${RUN}-${TAG}/choam`;
  fs.rmSync(path.dirname(dst), { recursive: true, force: true });
  fs.cpSync(src, dst, { recursive: true });
  fs.appendFileSync(`${dst}/client/init.lua`, "\n-- gt-ch-2 test hook (scenario copy only, never committed)\nCHOAM._ns = {SKIN = SKIN, SHELL = SHELL, NET = NET, MODEL = MODEL, W = W, LAYOUT = LAYOUT}\n");
  return dst;
}
function kitCopy() {
  const kit = `${OUT}/mod-net${RUN}-${TAG}/va-kit`;
  fs.rmSync(kit, { recursive: true, force: true });
  fs.cpSync(`${PRIVATE}/testmods/va-kit`, kit, { recursive: true });
  // turns end by themselves 12 s after the hot seat; turns 3, 4, 7 and 8 last 36 s so a shot can be placed in them
  const plan = { default: { weapon: 1, endAfterTicks: 600 }, logState: true };
  for (const t of [3, 4, 7, 8]) plan[String(t)] = { weapon: 1, endAfterTicks: 1800 };
  const kp = spawnSync(NODE, [`${kit}/tools/plan.mjs`, "--mod", kit, "--json", JSON.stringify(plan)], { encoding: "utf8" });
  if (kp.status !== 0) throw new Error(`kit plan: ${kp.stdout}${kp.stderr}`);
  return kit;
}

const sha = (f) => (fs.existsSync(f) ? crypto.createHash("sha256").update(fs.readFileSync(f)).digest("hex") : "none");
function steamSave() {
  const base = "C:/Program Files (x86)/Steam/userdata";
  try { for (const u of fs.readdirSync(base)) { const f = `${base}/${u}/70600/remote/SaveGame.xom`; if (fs.existsSync(f)) return f; } } catch { /* no steam */ }
  return null;
}

const med = (a) => { const s = a.filter((x) => x != null).sort((x, y) => x - y); return s.length ? s[Math.floor(s.length / 2)] : null; };
const p95 = (a) => { const s = a.filter((x) => x != null).sort((x, y) => x - y); return s.length ? s[Math.min(s.length - 1, Math.floor(s.length * 0.95))] : null; };

// ---------------------------------------------------------------- the run
const checks = [];
const ck = (name, pass, detail) => { checks.push({ name, pass: !!pass, detail: String(detail).replace(/\s+/g, " ").slice(0, 400) }); log(`CHECK ${pass ? "pass" : "FAIL"} ${name}: ${String(detail).slice(0, 200)}`); };
const out = { run: RUN, tag: TAG, turns: [], lobby: {}, samples: { C: [], D: [] } };

async function worms(inst) {
  return await luaJ(inst, "local o = {} for _, w in ipairs(wum.game.worms() or {}) do o[#o + 1] = {slot = w.slot, team = w.team, alive = w.alive, health = w.health, x = w.pos and w.pos.x, y = w.pos and w.pos.y, z = w.pos and w.pos.z} end return o", { mod: null });
}
const moves = (a0, b0) => (Array.isArray(a0) && Array.isArray(b0) ? a0 : []).map((a) => { const b = b0.find((x) => x.slot === a.slot); return { slot: a.slot, team: a.team, d: b && typeof a.x === "number" ? Math.hypot(b.x - a.x, b.y - a.y, b.z - a.z) : 0 }; });

async function main() {
  const saveFile = steamSave();
  out.saveBefore = saveFile ? sha(saveFile) : null;
  log("steam save", saveFile, out.saveBefore);

  // lease: wait in the foreground for the pair
  const t0 = Date.now();
  let l = null;
  while (Date.now() - t0 < 40 * 60 * 1000) {
    l = await ptRaw(["lease", "--inst", "C,D", "--guards", "on,matchStarted,freezeSec=90", "--max-minutes", String(opt("minutes", 40)), "--agent", AGENT, "--purpose", `gt-ch-2 run ${RUN}: CHOAM on LocalNet (${RUN === 1 ? "C only" : "C and D"})`, "--wait", "55"], 70);
    if (l.ok) break;
    log("lease busy:", (l.reasons || [l.error]).join("; ").slice(0, 160));
  }
  if (!l?.ok) throw new Error("no lease");
  LEASE = l.lease.id;
  log("lease", LEASE, "deadline", l.lease.deadline);

  const mod = choamCopy(), kit = kitCopy();
  const d = await pt("deploy", ["--profile", "net", "--build", BUILD, "--mods", `choam=${mod},va-probe=${PRIVATE}/testmods/va-probe,va-kit=${kit},foldspace=${FOLD}`,
    "--only", "choam,va-probe,va-kit,foldspace", "--exempt", "choam", "--ini", "Rules.Dir=Melange/rules-gt-ch-2", "--ini", "NetFeeds.Allow.yahoo-chart=1"], 240);
  log("deploy", d.ok, d.error || "");
  if (!d.ok) throw new Error(`deploy: ${d.error}`);
  if (RUN === 1) {
    // D has the choam folder but the plugin is off, so only C runs CHOAM (the handshake sees a client-only mod on one side)
    const f = `${TESTENV}/D/Mods/thumper-state.json`;
    const st = JSON.parse(fs.readFileSync(f, "utf8"));
    st.enabled.choam = false;
    fs.writeFileSync(f, JSON.stringify(st));
    log("D: choam off in", f);
  }
  const la = await Promise.all(["C", "D"].map((i) => ptI(i, "launch", ["--size", "1280x720"], 300)));
  log("launch", la.map((r) => [r.ok, r.pid, r.hwnd, r.error || ""]));
  if (!la.every((r) => r.ok)) throw new Error("launch failed");
  HWND.C = la[0].hwnd; HWND.D = la[1].hwnd;
  for (const i of ["C", "D"]) if (HAS[i]) await verb(i, "netfeed.consent choam allow");
  // the test hooks (CHOAM.open, .exec, .split) need CHOAM's Debug setting; the first attempt (a1) forgot it and the terminal never opened
  for (const i of ["C", "D"]) if (HAS[i]) log(i, "debug", await lua(i, "wum.config.set('debug', true) return tostring(wum.config.get('debug'))"));
  const bo = await Promise.all(["C", "D"].map((i) => ptI(i, "flow", ["boot", "--run-id", `${TAG}-n${RUN}`], 330)));
  log("boot", bo.map((r) => [r.ok, r.scene, r.error || r.failed || ""]));
  if (!bo.every((r) => r.ok)) throw new Error("boot failed");
  const nb = await Promise.all(["C", "D"].map((i) => ptI(i, "flow", ["net-boot", "--run-id", `${TAG}-n${RUN}`], 240)));
  if (!nb.every((r) => r.ok)) throw new Error("net-boot failed " + JSON.stringify(nb.map((r) => r.failed)));
  const hr = await ptI("C", "flow", ["net-host", "--run-id", `${TAG}-n${RUN}`], 240);
  if (!hr.ok) throw new Error("net-host failed " + JSON.stringify(hr.failed));
  await sleep(3000);
  const jr = await ptI("D", "flow", ["net-join", "--run-id", `${TAG}-n${RUN}`], 240);
  out.joinOk = !!jr.ok;
  log("net-join", jr.ok, jr.failed || "");
  ck("client-only-handshake", jr.ok, `D joined C's lobby with CHOAM ${RUN === 1 ? "on C only" : "on both"}: net-join ok=${jr.ok}`);
  if (!jr.ok) throw new Error("net-join failed");
  await sleep(4000);
  // who has the mod: a Lua probe
  for (const i of ["C", "D"]) {
    const g = await lua(i, "return type(CHOAM) == 'table' and 'present' or 'absent'", { mod: "choam", tries: 1 });
    out.lobby[`mod${i}`] = typeof g === "string" ? g : "absent";
    log(`${i} choam`, out.lobby[`mod${i}`]);
  }
  ck("plugin-set-as-planned", (out.lobby.modC === "present") && (RUN === 1 ? out.lobby.modD !== "present" : out.lobby.modD === "present"), `C ${out.lobby.modC}, D ${out.lobby.modD}`);

  // ---------------------------------------------------------------- lobby: 4 panels, commands, typing, sampling
  const marks = {};
  for (const i of ["C", "D"]) marks[i] = (await ptI(i, "logs", ["--mark"], 60)).mark; // frame hangs are counted from here (start-up and loading hang on this box)
  const cmds = ["WEI", "NVDA US Equity GP 1Y CANDLE", "ECO", "CRYPTO"];
  for (const i of ["C", "D"]) {
    if (!HAS[i]) continue;
    log(i, "open ->", await lua(i, "return tostring(CHOAM.open())"));
    await lua(i, "return tostring(CHOAM.split(4))");
    await sleep(500);
    for (let p = 0; p < 4; p++) await lua(i, `return tostring(CHOAM.exec(${JSON.stringify(cmds[p])}, ${p + 1}))`);
  }
  await sleep(2000);
  for (const i of ["C", "D"]) if (HAS[i]) {
    const s = await cstate(i);
    out.lobby[`state${i}`] = { view: s?.view, focus: s?.focus, panels: s?.panels?.length, fns: (s?.panels || []).map((p) => p.fn) };
    log(`lobby ${i} CHOAM`, out.lobby[`state${i}`]);
    ck(`lobby-${i}-4-panels-open`, s?.view === "open" && s?.panels?.length === 4, `view ${s?.view}, panels ${s?.panels?.length}`);
    out.lobby[`shot${i}`] = await grab(i, `lobby-${i}`);
  }
  // typed text into a panel's command line (posted key messages reach the focused mod)
  for (const i of ["C", "D"]) if (HAS[i]) {
    const a = keyin(i, "post", "text", "GC");
    await sleep(300);
    const mid = await cstate(i);
    const b = keyin(i, "post", "key", "RETURN");
    await sleep(1500);
    out.lobby[`typed${i}`] = { posted: a.ok && b.ok, line: mid?.panels?.[(mid.active || 1) - 1]?.line };
    log(`lobby ${i} typed`, out.lobby[`typed${i}`]);
  }
  // Lua ms on both machines while the panels fetch (a refresh round of 4 panels is in this window)
  const samp = { C: [], D: [] };
  for (let k = 0; k < 14; k++) {
    for (const i of ["C", "D"]) { const s = await stats(i); samp[i].push(s.ms); out.samples[i].push({ phase: "lobby", ...s }); }
    if (k === 6) for (const i of ["C", "D"]) if (HAS[i]) for (let p = 0; p < 4; p++) await lua(i, `return tostring(CHOAM.exec(${JSON.stringify(cmds[p])}, ${p + 1}))`); // force a refetch round mid-window
    await sleep(4000);
  }
  out.lobby.msMedian = { C: med(samp.C), D: med(samp.D) };
  out.lobby.msP95 = { C: p95(samp.C), D: p95(samp.D) };
  log("lobby ms median", out.lobby.msMedian, "p95", out.lobby.msP95);
  const fl = { C: await stats("C"), D: await stats("D") };
  ck("lobby-frame-budget", Object.keys(HAS).every((i) => !HAS[i] || (out.lobby.msMedian[i] != null && out.lobby.msMedian[i] < 1.5)) && fl.C.faults === 0 && fl.D.faults === 0,
    `Lua ms per frame median C ${out.lobby.msMedian.C} (p95 ${out.lobby.msP95.C}), D ${out.lobby.msMedian.D} (p95 ${out.lobby.msP95.D}); faults C ${fl.C.faults} D ${fl.D.faults}`);
  const still = await Promise.all(["C", "D"].map((i) => luaJ(i, "return {m = wum.game.inMatch(), s = (wum.game.ui() or {}).scene}", { mod: null })));
  log("after the lobby window", still);
  for (const i of ["C", "D"]) if (HAS[i]) await lua(i, "return tostring(CHOAM.close())");

  // ---------------------------------------------------------------- ready up, the match
  const rj = await ptI("D", "flow", ["ready", "--run-id", `${TAG}-n${RUN}`], 200);
  log("ready D", rj.ok, rj.failed || "");
  const rh = await ptI("C", "flow", ["ready", "--run-id", `${TAG}-n${RUN}`], 200);
  log("ready C", rh.ok, rh.failed || "");
  let inMatch = false;
  const tm = Date.now();
  while (!inMatch && Date.now() - tm < 150000) {
    await sleep(2000);
    const m = await Promise.all(["C", "D"].map((i) => lua(i, "return tostring(wum.game.inMatch())", { mod: null, tries: 1 })));
    inMatch = m.every((x) => String(x) === "true");
  }
  if (!inMatch) { await grab("C", "route-failed", "mtgrab"); throw new Error("the match did not start on both machines"); }
  const T0 = Date.now();
  log("match started on both");
  for (const i of ["C", "D"]) out.samples[i].push({ phase: "match-start", ...(await stats(i)) });

  // ---------------------------------------------------------------- the turns
  let after = 0, done = 0;
  const walked = {}, fired = {};
  const left = () => MATCH_SEC * 1000 - (Date.now() - T0);
  const abortRe = /time[- ]?sync|MissingTurnEndVal|InvalidValTimestamp|net abort|aborting|DESYNC/i;
  let waitFails = 0;
  while (done < TURNS && left() > 20000) {
    const w = await pt("turn", ["wait", "--after", String(after), "--sec", "110"], 130);
    if (!w.ok) { if (!waitFails) log("turn state:", JSON.stringify(await pt("turn", ["state"], 60)).slice(0, 700)); log("turn wait:", w.why || w.error || JSON.stringify(w).slice(0, 200)); if (left() < 40000 || ++waitFails >= 2) break; continue; } // two misses: the session is gone, stop and release
    waitFails = 0;
    const X = w.local, S = X === "C" ? "D" : "C", T = w.turn;
    const rec = { turn: T, team: w.team, active: X, spectator: S, atSec: Math.round((Date.now() - T0) / 1000) };
    // the active machine: terminal collapsed and without focus (only a CHOAM machine has one)
    if (HAS[X]) {
      await lua(X, "return tostring(CHOAM.open())"); // what a player would do; on its own turn it must collapse by itself
      await sleep(900);
      const s = await cstate(X);
      rec.activeState = { view: s?.view, focus: s?.focus };
    }
    // the spectator: terminal open and focused, real keys typed, no worm of the active machine moves
    if (HAS[S]) {
      await lua(S, "return tostring(CHOAM.open())");
      await sleep(700);
      const s0 = await cstate(S);
      const w0 = await worms(X); await sleep(1500); const w1 = await worms(X);
      const k = await realText(S, "wasd W");
      await sleep(1500);
      const s1 = await cstate(S);
      const w2 = await worms(X);
      const control = moves(w0, w1), typing = moves(w1, w2);
      const known = Array.isArray(w0) && w0.length > 0 && w0.every((x) => typeof x.x === "number");
      const leak = typing.filter((m) => m.d > 1.0 && !control.find((c) => c.slot === m.slot && c.d > 0.5)); // beyond what the world did on its own
      rec.spec = { view: s0?.view, focus: s0?.focus, keyOk: k.ok, line: s1?.panels?.[(s1.active || 1) - 1]?.line || "", known, control: control.map((m) => +m.d.toFixed(2)), typing: typing.map((m) => +m.d.toFixed(2)), leak: leak.map((m) => m.slot) };
      keyin(S, "post", "key", "ESCAPE");
      if (T <= 2 || T === TURNS) rec.spec.shot = await grab(S, `net${RUN}-t${T}-spec`); // few shots: the disk of this box is nearly full
    } else {
      const w0 = await worms(X); await sleep(1500); const w1 = await worms(X);
      rec.spec = { noChoam: true, known: Array.isArray(w0), control: moves(w0, w1).map((m) => +m.d.toFixed(2)) };
    }
    // own-turn WASD walk (first own turn of a CHOAM machine), then the shot (first own turn of each machine in a long turn)
    const longTurn = [3, 4, 7, 8].includes(T);
    if (HAS[X] && !(walked[X]?.dist > 2) && (walked[X]?.tries || 0) < 3) {
      const a = ((await worms(X)) || []).find((q) => q.slot === w.worm);
      await ptI(X, "keys", ["--seq", "down D;wait 900;up D;wait 400;down A;wait 900;up A;wait 300"], 30);
      await sleep(800);
      const b = ((await worms(X)) || []).find((q) => q.slot === w.worm);
      walked[X] = { turn: T, tries: (walked[X]?.tries || 0) + 1, dist: a && b ? Math.hypot(b.x - a.x, b.y - a.y, b.z - a.z) : null };
      rec.walked = walked[X];
    }
    // a shot that missed its turn (gate round 2: on a slow box the turn ended before the press, "C is not the active
    // machine") is tried again on that machine's next long turn, at most twice in all
    if (longTurn && !fired[X]?.fire && (fired[X]?.tries || 0) < 2 && left() > 60000) {
      const sel = await ptI(X, "turn", ["select", "--weapon", "bazooka", "--via", "kit"], 60);
      const f = await ptI(X, "turn", ["fire", "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], 90);
      fired[X] = { turn: T, tries: (fired[X]?.tries || 0) + 1, select: sel.ok, fire: f.ok, why: f.why || sel.why || null };
      rec.fired = fired[X];
      log(`turn ${T}: ${X} select=${sel.ok} fire=${f.ok} ${f.why || sel.why || ""}`);
    }
    for (const i of ["C", "D"]) { const s = await ptI(i, "turn", ["settle", "--turn", String(T), "--sec", "75"], 100); if (!s.ok) { rec.settle = rec.settle || {}; rec.settle[i] = s.why || "no"; } }
    rec.ms = {};
    for (const i of ["C", "D"]) { const s = await stats(i); rec.ms[i] = s.ms; out.samples[i].push({ phase: "match", turn: T, ...s }); }
    out.turns.push(rec);
    log(`turn ${T} team ${w.team} on ${X}: active=${JSON.stringify(rec.activeState || "-")} spec=${JSON.stringify({ ...rec.spec, shot: undefined })} walked=${rec.walked?.dist?.toFixed?.(1) ?? "-"} fired=${rec.fired ? rec.fired.fire : "-"} ms=${JSON.stringify(rec.ms)}`);
    after = T; done++;
  }
  out.elapsedSec = Math.round((Date.now() - T0) / 1000);
  out.fired = fired; out.walked = walked;

  // ---------------------------------------------------------------- verdicts: desync first (before the release)
  const ab = {};
  for (const i of ["C", "D"]) { const r = await ptI(i, "logs", ["--grep", abortRe.source], 60); ab[i] = (r.records || r.lines || []).map((x) => (typeof x === "string" ? x : x.msg)).filter((x) => abortRe.test(String(x))).slice(0, 5); }
  out.aborts = ab;
  const hang = {};
  for (const i of ["C", "D"]) { const r = await ptI(i, "logs", ["--since", marks[i], "--grep", "HANG: no frame"], 60); hang[i] = (r.records || r.lines || []).filter((x) => /no frame presented/.test(typeof x === "string" ? x : JSON.stringify(x))).length; }
  out.hangs = hang;
  const fin = { C: await stats("C"), D: await stats("D") };
  out.finalStats = fin;
  // choam is client-only: run 1 has it on C only, and the sim content hash (checked by the same command) must still match
  const dz = await pt("desync", ["--turns", "3", "--exempt", "choam"], 200);
  out.desync = { verdict: dz.verdict, pass: dz.pass, detail: JSON.stringify(dz).slice(0, 600) };
  log("desync", dz.verdict, JSON.stringify(dz).slice(0, 500));
  const mm = (i, f) => f(out.samples[i].filter((s) => s.phase === "match").map((s) => s.ms));
  const msM = { C: mm("C", med), D: mm("D", med) }, msP = { C: mm("C", p95), D: mm("D", p95) };
  out.matchMs = { median: msM, p95: msP };

  ck("turns-completed", out.turns.length >= TURNS && out.turns.every((t) => !t.settle), `${out.turns.length} turns played and settled on both machines (need ${TURNS}); active on ${[...new Set(out.turns.map((t) => t.active))].join(",")}`);
  ck("fire-on-each-side", !!(fired.C?.fire && fired.D?.fire), `C ${JSON.stringify(fired.C || null)}; D ${JSON.stringify(fired.D || null)}`);
  ck("pt-desync-pass", dz.verdict === "PASS" && dz.pass !== false, `pt desync ${dz.verdict}`);
  ck("no-net-abort", !ab.C.length && !ab.D.length, `abort/time-sync/DESYNC lines C ${JSON.stringify(ab.C)} D ${JSON.stringify(ab.D)}`);
  const specs = out.turns.filter((t) => t.spec && !t.spec.noChoam);
  ck("no-input-leak", specs.length > 0 && specs.every((t) => t.spec.known && t.spec.keyOk && t.spec.leak.length === 0), `${specs.length} spectator turns with real keys typed; worms of the active machine moved by typing: ${specs.map((t) => JSON.stringify(t.spec.leak)).join(" ")}`);
  ck("spectator-terminal-open", specs.length > 0 && specs.every((t) => t.spec.view === "open" && t.spec.focus === true && /^[wasd ]+$/i.test(t.spec.line)), `view/focus/line per spectator turn: ${specs.map((t) => `${t.spec.view}/${t.spec.focus}/[${t.spec.line}]`).join(" ")}`);
  const act = out.turns.filter((t) => t.activeState);
  ck("collapsed-on-own-turn", act.length > 0 && act.every((t) => t.activeState.view !== "open" && t.activeState.focus === false), `own-turn state per turn: ${act.map((t) => `${t.active}:${t.activeState.view}/${t.activeState.focus}`).join(" ")}`);
  ck("wasd-own-turn", Object.keys(HAS).filter((i) => HAS[i]).every((i) => walked[i]?.dist > 2), `walk distance C ${walked.C?.dist?.toFixed?.(1)}, D ${walked.D?.dist?.toFixed?.(1)}`);
  ck("match-frame-budget", [msM.C, ...(HAS.D ? [msM.D] : [])].every((v) => v != null && v < 1.5) && fin.C.faults === 0 && fin.D.faults === 0,
    `(8 s frame hangs are counted, not judged: they happen on this loaded box on a machine without CHOAM too, and a hang that costs the session shows in the abort and desync checks) Lua ms per frame in the match: median C ${msM.C} (p95 ${msP.C}), D ${msM.D} (p95 ${msP.D}); faults C ${fin.C.faults} D ${fin.D.faults}; frame hangs C ${hang.C} D ${hang.D}`);
  ck("hard-kill", out.elapsedSec <= MATCH_SEC + 60, `released ${out.elapsedSec} s after the match start`);
}

async function finish() {
  const saveFile = steamSave();
  if (LEASE) {
    await pt("collect", ["--scenario", `choam-net-run${RUN}`, "--worktree", CHOAM_WT, "--worktree", path.resolve(HERE, "../../..")], 120);
    const rel = await ptRaw(["release", "--id", LEASE], 200);
    log("release", rel.ok, rel.endReason || rel.error || "");
    out.release = { ok: rel.ok, endReason: rel.endReason, save: rel.restored?.save };
    out.saveAfter = saveFile ? sha(saveFile) : null;
    ck("save-unchanged", out.saveBefore === out.saveAfter, `real SaveGame.xom sha256 ${String(out.saveBefore).slice(0, 12)} -> ${String(out.saveAfter).slice(0, 12)}`);
    const args = ["verdict", "--lease", LEASE, "--scenario", `choam-net-run${RUN}`, "--finish"];
    for (const c of checks) args.push("--check", `${c.name}=${c.pass ? "pass" : "fail"}:${c.detail.slice(0, 300)}`);
    const v = await ptRaw(args, 60);
    out.verdict = { pass: v.pass, problems: v.problems, file: v.file };
    log("verdict", v.pass, (v.problems || []).join("; "));
    LEASE = null;
  }
  out.checks = checks;
  fs.writeFileSync(`${OUT}/net-run${RUN}-${TAG}.json`, JSON.stringify(out, null, 1));
}

process.on("SIGINT", async () => { if (LEASE) await ptRaw(["release", "--id", LEASE], 200); process.exit(130); });
try { await main(); } catch (e) { out.error = String(e.stack || e); log("ERROR", out.error); ck("scenario-ran", false, String(e.message || e)); } finally { await finish(); }
