// tailbreak.mjs: the Sandtide break-out ("Breaking out", sandtide.md section 2) in real play (validation.md 6.2, task
// gt-st-2). Two scenarios, each one lease from start to release, with a verdict.json in the lease's run folder:
//
//   node tailbreak.mjs local --tag r1 [--blood on|off] [--map Multi.DesertOasis] [--wait 1800]
//     W (solo): an offline Erg Test match on the Sandworms style, 2 human teams of 2 worms, a tuning copy with
//     teamClockMs=20000 (lineHeight 500, so a placed worm is below the line). Turns:
//       1 a0 walks a measured route at full speed (baseline), every worm is put below the line, team 0's glass runs out
//       2 team 1's glass runs out (both teams cursed)
//       3 a1: JUMP then BACKFLIP (the window closes, why=backflip); a shotgun shot, then JUMP (refused, why=fired)
//       4 b1 rend, 5 a0 heave, 6 b0 gnaw, 7 a1 shard: each by the aim pitch (JUMP, aim, JUMP), video armed on the sim's
//         's' line, mt.grab at the client's strain, tear and reveal beats
//       8 b1 (freed at turn 4): the stumps of b1 and a0 still on, b1 walks the same route (speed ratio and trail), then the
//         Grave Spade (Kindjal) executes a0, a freed and stumped worm
//     --blood on deploys Bloodsand 1.7 (red at the tear); --blood off leaves it out (no red pixel in the tear shots).
//
//   node tailbreak.mjs net --tag n1 [--wait 1800]
//     P2 (C hosts, D joins) on LocalNet with every other pool held idle (no other game runs), the Rules core's
//     sandtide/sandworms mode (teamClockMs 30000, lineHeight 500), the va-kit ending the glass turns, a break-out on the
//     host's team's turn (C presses) and one on the joiner's (D presses) through the TestInput module's va.press, which
//     travels like a key. Checks: identical s/t/e and hold lines on both peers, the next turn starts on both, the
//     spectator's tick moves on within 10 s of the release, pt desync PASS, videos on both peers.
//
// Every in-match action is offline-only where it says so (level.test.*, input.drive). Nothing here quits a match: the
// release kills it. Paths of the build and the plugin sources are flags (see DEFAULTS).
import fs from "node:fs";
import path from "node:path";
import { spawn, spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";
import * as T from "../lib/turns.mjs";
import { decode } from "../lib/png.mjs";

const HERE = path.posix.dirname(fileURLToPath(import.meta.url).replace(/\\/g, "/"));
const PT = `${path.posix.dirname(HERE)}/pt.mjs`;
const NODE = process.execPath;
const DESKTOP = "C:/Users/Jamin/Desktop";
const DEFAULTS = {
  build: `${DESKTOP}/melange-wt-018/dist-va-smoke`,
  sandtide: `${DESKTOP}/melange-plugins-scratch-gtst2/plugins/sandtide/mod`,
  kindjal: `${DESKTOP}/melange-plugins-scratch-gtst2/plugins/kindjal/mod`,
  bloodsand: `${DESKTOP}/melange-plugins-bs17/plugins/bloodsand/mod`,
  syncTuning: `${DESKTOP}/melange-plugins-scratch-gtst2/plugins/sandtide/tools/sync_tuning.py`,
  probe: `${DESKTOP}/melange-private/testmods/va-probe`,
  kit: `${DESKTOP}/melange-private/testmods/va-kit`,
  foldspace: "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace",
  worktrees: [`${DESKTOP}/melange-wt-018`, `${DESKTOP}/melange-plugins-scratch-gtst2`, `${DESKTOP}/melange-plugins-bs17`, `${DESKTOP}/melange-wt-playtest-gt-st-2`],
};

// ---------------------------------------------------------------- args, pt, notes
const argv = process.argv.slice(2);
const MODE = argv[0];
const A = {};
for (let i = 1; i < argv.length; i++) if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
const TAG = A.tag || `t${Date.now().toString(36)}`;
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const scratch = A.scratch || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/tailbreak-${TAG}`;
fs.mkdirSync(scratch, { recursive: true });
const noteFile = fs.createWriteStream(`${scratch}/drive.txt`, { flags: "a" });
const note = (...m) => { const s = `${new Date().toISOString().slice(11, 23)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`; console.error(s); noteFile.write(s + "\n"); };

/** Runs pt.mjs with an argument array; returns the last JSON line of its stdout (or {ok:false}). */
function pt(args, { timeoutSec = 560 } = {}) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}
function ptAsync(args, timeoutSec = 560) {
  return new Promise((res) => {
    const c = spawn(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { windowsHide: true });
    let out = "";
    c.stdout.on("data", (d) => { out += d; });
    c.stderr.on("data", () => {});
    c.on("close", () => { const line = out.trim().split("\n").pop() || ""; try { res(JSON.parse(line)); } catch { res({ ok: false, error: "no JSON" }); } });
  });
}
async function leaseWait(args, waitSec) {
  const end = Date.now() + waitSec * 1000;
  for (;;) {
    const r = pt(["lease", ...args, "--wait", "50"], { timeoutSec: 90 });
    if (r.ok && r.lease) return r.lease;
    if (Date.now() > end) return null;
    note("lease busy:", (r.reasons || [r.error]).join("; ").slice(0, 200));
    await sleep(5000);
  }
}

// ---------------------------------------------------------------- one game: rpc, lua, logs
function gameOf(lease, inst) {
  const info = G.readInfo(cfg, lease, inst);
  const LOG = G.melangeLog(cfg, inst);
  const from = fs.existsSync(LOG) ? fs.statSync(LOG).size : 0;
  const g = { inst, info, LOG, from, conn: null };
  g.text = () => G.readFrom(LOG, from).text;
  g.grep = (re) => g.text().split("\n").filter((l) => re.test(l)).map((l) => l.replace(/\r$/, ""));
  g.connect = async () => { const u = G.oasisUrl(cfg, inst, info); if (!u) throw new Error(`${inst}: no Oasis URL`); g.conn = await O.open(u.url); return g; };
  g.call = async (m, p = {}, t = 10000) => {
    for (let i = 0; i < 3; i++) {
      try { if (!g.conn) await g.connect(); return await g.conn.call(m, p, t); }
      catch (e) { if (e instanceof O.RpcError && e.code !== -1) throw e; try { g.conn?.close?.(); } catch { /* */ } g.conn = null; await sleep(800); }
    }
    throw new Error(`${inst}: ${m} failed 3 times`);
  };
  g.lua = async (code) => { const r = await g.call("lua.eval", { target: "client", code }); if (!r.ok) throw new Error(r.text); try { return JSON.parse(r.text); } catch { return r.text; } };
  g.luaMod = async (mod, code) => { try { const r = await g.call("lua.eval", { target: "mod", mod, code }); return r.ok ? r.text : `ERR ${r.text}`; } catch (e) { return `ERR ${e.message}`; } };
  g.keys = (lines) => G.appendAutomation(G.automationFile(cfg, inst, info.pid), lines);
  g.seq = (lines, waitSec = 30) => G.runSequence(cfg, inst, info, lines, { waitSec });
  g.waitLog = async (re, ms) => { const end = Date.now() + ms; while (Date.now() < end) { const l = g.grep(re); if (l.length) return l.at(-1); await sleep(100); } return null; };
  // the same over the lines written after `off` (g.off() now): a step must never match an older step's line
  g.off = () => { try { return fs.statSync(LOG).size; } catch { return from; } };
  g.grepFrom = (off, re) => G.readFrom(LOG, off).text.split("\n").filter((l) => re.test(l)).map((l) => l.replace(/\r$/, ""));
  g.waitFrom = async (off, re, ms) => { const end = Date.now() + ms; while (Date.now() < end) { const l = g.grepFrom(off, re); if (l.length) return l.at(-1); await sleep(100); } return null; };
  g.events = (since, grep) => G.readLogs(cfg, inst, info, { since, src: "events", cat: "mod", grep, limit: 5000 });
  g.mark = () => G.takeMark(cfg, inst, info);
  g.alive = () => { try { process.kill(info.pid, 0); return true; } catch (e) { return e.code === "EPERM"; } };
  return g;
}

const STATE = `local t = wum.game.turn() or {} local m = wum.game.match() or {} local ws = {}
for _, w in ipairs(wum.game.worms() or {}) do ws[#ws + 1] = {slot = w.slot, team = w.team, alive = w.alive, hp = w.health, x = w.pos.x, y = w.pos.y, z = w.pos.z, yaw = w.yaw, aim = w.aim, weapon = w.weapon, clone = w.clone} end
return wum.json.encode({tick = wum.game.tick(), idx = t.index, team = t.team, worm = t.worm, phase = t.phase, ttr = m.turnMsLeft, water = m.waterLevel, worms = ws})`;
// Flat open spots: the land's top faces on a 35-unit grid round the worms.
const SPOTS = `local m = wum.game.match() local a, b = m.landMin, m.landMax local out = {}
local cx, cz, n = 0, 0, 0 for _, w in ipairs(wum.game.worms()) do cx = cx + w.pos.x cz = cz + w.pos.z n = n + 1 end
cx, cz = cx / n, cz / n
for i = -12, 12 do for j = -12, 12 do local x, z = cx + i * 35, cz + j * 35
 local y0, y1 = b.y + 100, a.y local t, nx, ny, nz = wum.game.landRay(x, y0, z, x, y1, z)
 if t and ny and ny > 0.95 then out[#out + 1] = {x = x, z = z, y = y0 + t * (y1 - y0), d = i * i + j * j} end end end
return wum.json.encode({pts = out})`;
// A straight flat route from (X, Y, Z): for 16 headings, the ground under every 8 units out to 96 within 3 units of Y.
const ROUTE = (x, y, z) => `local x0, y0, z0 = ${x}, ${y}, ${z} local best, bestN = nil, -1
for k = 0, 15 do local yaw = k * math.pi / 8 local fx, fz = math.sin(yaw), math.cos(yaw) local n = 0
 for s = 1, 12 do local px, pz = x0 + fx * s * 8, z0 + fz * s * 8
  local t, nx, ny = wum.game.landRay(px, y0 + 30, pz, px, y0 - 30, pz)
  if not (t and ny and ny > 0.9 and math.abs((y0 + 30 - t * 60) - y0) < 3) then break end
  local tw = wum.game.landRay(x0 + fx * (s - 1) * 8, y0 + 6, z0 + fz * (s - 1) * 8, px, y0 + 6, pz)
  if tw then break end
  n = s end
 if n > bestN then best, bestN = yaw, n end end
return wum.json.encode({yaw = best, n = bestN})`;

// ---------------------------------------------------------------- pixels
/** Blood-red pixels of a PNG: hue within 10 degrees of red, saturation over 0.6, value 0.2..0.9, the letterbox bars and
 * the caption box (centred at 0.33 H) left out. Returns {n, of, pct}. Measured 2026-11-26 on Desert Oasis: Bloodsand's
 * blood has hue 0..11 (median 0.5..5), saturation 0.7..0.93, value 0.24..0.71; the scene's orange-red props sit at hue
 * 11..12, so 10 degrees keeps the blood and drops the props. */
function redPixels(file) {
  const img = decode(fs.readFileSync(file));
  let n = 0, of = 0;
  for (let y = Math.floor(img.h * 0.1); y < Math.floor(img.h * 0.9); y++) {
    const inBanner = Math.abs(y - 0.33 * img.h) < 0.085 * img.h;
    for (let x = 0; x < img.w; x++) {
      if (inBanner && Math.abs(x - img.w / 2) < 0.25 * img.w) continue;
      const o = (y * img.w + x) * 4;
      const r = img.data[o] / 255, g = img.data[o + 1] / 255, b = img.data[o + 2] / 255;
      of++;
      const mx = Math.max(r, g, b), mn = Math.min(r, g, b), d = mx - mn;
      if (mx !== r || d <= 0 || mx < 0.2 || mx > 0.9 || d / mx < 0.6) continue;
      const hue = ((60 * (g - b)) / d + 360) % 360;
      if (hue <= 10 || hue >= 350) n++;
    }
  }
  return { n, of, pct: +(100 * n / Math.max(1, of)).toFixed(3) };
}

// ---------------------------------------------------------------- mods
function prepSandtide(dir, tuning) {
  fs.rmSync(dir, { recursive: true, force: true });
  fs.cpSync(A.sandtide || DEFAULTS.sandtide, dir, { recursive: true });
  if (tuning) {
    const tf = `${scratch}/tuning.lua`;
    let t = fs.readFileSync(`${dir}/sim/tuning.lua`, "utf8");
    for (const [k, v] of Object.entries(tuning)) {
      const re = new RegExp(`(\\n\\s*${k}\\s*=\\s*)([^,]+)(,)`);
      if (!re.test(t)) throw new Error(`tuning.lua has no ${k}`);
      t = t.replace(re, `$1${typeof v === "string" ? `"${v}"` : v}$3`);
    }
    fs.writeFileSync(tf, t);
    const r = spawnSync("python", [DEFAULTS.syncTuning, "--mod", dir, "--tuning", tf], { encoding: "utf8" });
    if (r.status !== 0) throw new Error(`sync_tuning: ${r.stdout}${r.stderr}`);
  }
  return dir;
}

// ---------------------------------------------------------------- the break-out, driven on one machine
const BAND = { rend: [-0.05, 0.05], heave: [0.4, 0.5], shard: [0.85, 1.0], gnaw: [-0.85, -0.7] };
// Online every TestInput press only nudges the aim (11 presses, 8 s, to move 0.1 rad on 2026-11-27), so the net scenario
// accepts the whole of each sim band (pitch <= -25 deg gnaw, <= +10 rend, <= +40 heave, above shard) less 0.03 rad.
const BAND_WIDE = { rend: [-0.40, 0.15], heave: [0.21, 0.66], shard: [0.73, 1.5], gnaw: [-1.5, -0.47] };
const aimOf = (st, slot) => st.worms.find((w) => w.slot === slot)?.aim;

/** Steers the aim of `slot` into the technique's band. press(input, ms) holds an input on the active machine. */
async function aimTo(g, slot, tech, press, bands = BAND) {
  const [lo, hi] = bands[tech];
  let a = null;
  for (let i = 0; i < 24; i++) {
    let st; try { st = await g.lua(STATE); } catch { await sleep(300); continue; }
    a = aimOf(st, slot);
    if (typeof a !== "number") return { ok: false, aim: a, why: "no aim read" };
    if (a >= lo && a <= hi) return { ok: true, aim: a };
    const dist = a < lo ? lo - a : a - hi;
    const ms = Math.max(60, Math.min(1500, Math.round(dist * 1400)));
    await press(a < lo ? "AimUp" : "AimDown", ms);
    await sleep(ms + 250);
  }
  return { ok: false, aim: a, why: "aim never reached the band" };
}

/** Client beat lines (events.jsonl) -> grabs at the strain, tear and reveal beats. Resolves with the shots it took. */
function beatGrabber(g, lease, runId, label, shotsDir, untilMs) {
  const mark = g.mark();
  const shots = {};
  let stop = false;
  const p = (async () => {
    const want = [["strain", /sandtide: brk shot strain at/, 700], ["tear", /sandtide: brk tear id=/, 400], ["reveal", /sandtide: brk shot reveal at/, 900]];
    const end = Date.now() + untilMs;
    while (!stop && Date.now() < end && want.length) {
      let recs = [];
      try { recs = g.events(mark, "sandtide: brk").records; } catch { /* rolling */ }
      const msgs = recs.map((r) => String(r.msg || ""));
      for (let k = 0; k < want.length; k++) {
        const [name, re, delay] = want[k];
        if (msgs.some((m) => re.test(m))) {
          want.splice(k, 1); k--;
          await sleep(delay);
          try {
            const r = await E.grab(cfg, { inst: g.inst, info: g.info, runId, label: `${label}-${name}`, via: "mtgrab", shotsDir, lease });
            shots[name] = r.ok ? r.file : `ERR ${r.error}`;
            note("grab", label, name, r.ok ? path.basename(r.file) : r.error);
          } catch (e) { shots[name] = `ERR ${e.message}`; }
        }
      }
      await sleep(120);
    }
  })();
  return { done: p.then(() => shots), stop: () => { stop = true; } };
}

/** One break-out on the active worm `slot` of machine g (the presser), with videos armed on the 's' line of every
 * machine in `watch`. press(input, ms) is the machine's input route (input.drive offline, va.press online). */
async function breakOut(g, watch, { lease, runId, slot, tech, label, press: rawPress, shotsDir, videoDir, specProbe = null, guard = null, bands = BAND }) {
  // guard (online): no press may leave the presser once its turn is over. A press sent from the machine that is not the
  // current player's is applied on that machine only (Melange logs "replicated msg send ... while the current player is
  // not local: applied here"), and the anchor then folds it into melange.wormanchor on one peer: DESYNC (n4, tick 8905).
  const press = async (input, ms) => { if (guard && !(await guard())) throw new Error("turn over: press withheld"); return rawPress(input, ms); };
  try { return await breakOutInner(g, watch, { lease, runId, slot, tech, label, press, shotsDir, videoDir, specProbe, bands }); }
  catch (e) { if (/turn over/.test(String(e.message))) return { ok: false, why: e.message }; throw e; }
}
async function breakOutInner(g, watch, { lease, runId, slot, tech, label, press, shotsDir, videoDir, specProbe, bands }) {
  const sRe = new RegExp(`sandtide: break s tick=\\d+ slot=${slot} `);
  const vids = watch.map((w) => E.video(cfg, { inst: w.inst, info: w.info, runId, label: `${label}-${w.inst}`, seconds: 17, startOn: sRe, startOnTimeoutSec: 40, outDir: videoDir }));
  const beats = beatGrabber(g, lease, runId, label, shotsDir, 40000);
  const aim = await aimTo(g, slot, tech, press, bands);
  note("aim", label, aim);
  // JUMP opens the window ('a'); a second JUMP 25+ ticks later confirms ('s'). On a loaded box a press can land late:
  // each step waits for its own line, written after the step began, and the pair is redone if the window closed.
  let s = null;
  for (let attempt = 1; attempt <= 3 && !s; attempt++) {
    const off = g.off();
    await press("Jump", 90);
    const a = await g.waitFrom(off, new RegExp(`sandtide: break (a|refused) tick=\\d+ slot=${slot} `), 8000);
    if (!a || /refused/.test(a)) { note("no window", attempt, a || "no line"); await sleep(800); continue; }
    await sleep(900);
    const off2 = g.off();
    await press("Jump", 90);
    s = await g.waitFrom(off2, sRe, 12000);
    if (!s) note("no s line after the confirm", attempt, g.grepFrom(off, /sandtide: break (refused|c|early) /).slice(-2));
  }
  if (!s) { beats.stop(); return { ok: false, why: "no break-out started", aim, lines: g.grep(/sandtide: break /).slice(-4) }; }
  const e = await g.waitLog(new RegExp(`sandtide: break [ex] tick=\\d+ slot=${slot} `), 25000);
  const eAt = Date.now();
  // online: the spectator's probe tick must pass the release tick within 10 s of the release (polled now, while the
  // videos still record: waiting for them first would start this clock late)
  let spec = null;
  if (specProbe && e) {
    const eTick = +(/ tick=(\d+)/.exec(e)?.[1] ?? 0);
    spec = { eTick, tick: null, ms: null };
    for (let k = 0; k < 100; k++) {
      const p = T.brief(specProbe());
      if (p?.tick > eTick) { spec.tick = p.tick; spec.ms = Date.now() - eAt; break; }
      await sleep(150);
    }
  }
  const shots = await beats.done;
  const videos = await Promise.all(vids);
  return { ok: !!e, s, e, eAt, spec, aim, shots, videos: videos.map((v) => (v.ok ? { file: v.file, frames: v.frames, dur: v.duration, lag: v.startLagMs } : { error: v.error })) };
}

// ---------------------------------------------------------------- local (W)
async function runLocal() {
  const blood = (A.blood || "on") !== "off";
  const map = A.map || "Multi.DesertOasis";
  const scen = `tailbreak-local-${blood ? "blood" : "noblood"}`;
  // 90 s turns: turn 3 (backflip, two shotgun shots, presses) must fit in one turn on a loaded box; the glass turns are
  // ended by level.test.endTurn as soon as the glass is empty
  const TURN_MS = 90000;
  let planIdx = 0;
  const mods = `${scratch}/mods`;
  const st = prepSandtide(`${mods}/sandtide`, { teamClockMs: 20000, lineHeight: 500 });
  // W is the solo pool; when it is busy, --inst W,C,D also takes a pair instance as a solo one (an offline match)
  const insts = String(A.inst || "W").split(",");
  let lease = null;
  const leaseEnd = Date.now() + Number(A.wait || 1800) * 1000;
  for (let k = 0; !lease && Date.now() < leaseEnd; k++) lease = await leaseWait(["--inst", insts[k % insts.length], "--guards", "on,matchStarted,allowKills", "--max-minutes", "16", "--agent", "gt-st-2",
    "--purpose", `gt-st-2 break-out local (${blood ? "Bloodsand on" : "Bloodsand off"}), Erg Test match killed early`], 1);
  if (!lease) { note("no lease for", insts.join(",")); return 2; }
  const I = lease.insts[0];
  const L = lease.id;
  note("lease", L);
  const runId = L;
  const run = E.runDir(cfg, runId);
  const shotsDir = `${run}/shots`, videoDir = `${run}/video`;
  const checks = [];
  const res = { tag: TAG, blood, map, lease: L, inst: I, turns: {}, brk: {}, notes: [] };
  const check = (name, pass, detail) => { checks.push({ name, pass: !!pass, detail: String(detail).slice(0, 400) }); note("CHECK", name, pass ? "PASS" : "FAIL", detail); };
  let g = null;
  try {
    const modList = [`va-probe=${DEFAULTS.probe}`, `sandtide=${st}`, `kindjal=${A.kindjal || DEFAULTS.kindjal}`];
    if (blood) modList.push(`bloodsand=${A.bloodsand || DEFAULTS.bloodsand}`);
    const only = ["va-probe", "sandtide", "kindjal", ...(blood ? ["bloodsand"] : [])].join(",");
    const dep = pt(["deploy", "--lease", L, "--build", A.build || DEFAULTS.build, "--profile", "solo", "--mods", modList.join(","), "--only", only, "--ini", "Rules.Dir=Melange/rules-gtst2"]);
    note("deploy", { ok: dep.ok, error: dep.error });
    if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
    const la = pt(["launch", "--lease", L, "--inst", I]);
    note("launch", { ok: la.ok, pid: la.pid, error: la.error });
    if (!la.ok) throw new Error("launch failed");
    const bo = pt(["flow", "boot", "--lease", L, "--inst", I]);
    note("boot", { ok: bo.ok, failed: bo.failed });
    if (!bo.ok) throw new Error("boot failed");
    g = gameOf(L, I);
    await g.connect();
    // the Erg Test match (offline): 2 human teams of 2, the Sandworms style, water far away
    let s = null;
    for (let attempt = 1; attempt <= 3 && !(s && s.idx >= 1); attempt++) {
      const mark = fs.statSync(g.LOG).size;
      const r = await g.call("level.test", { base: map, teams: [{ human: true, worms: 2 }, { human: true, worms: 2 }],
        scheme: { name: "FETXT.Scheme.Sandworms", fields: { TurnTime: TURN_MS, RoundTime: 900000, SuddenDeath: 1, WaterSpeed: 2 } } }, 15000);
      note("level.test", attempt, r);
      for (let i = 0; i < 240; i++) {
        const t = G.readFrom(g.LOG, mark).text;
        if (/\[levels\] test failed/.test(t)) { note("test failed"); break; }
        if (/sandtide: game style FETXT\.Scheme\.Sandworms/.test(t)) { try { s = await g.lua(STATE); } catch { s = null; } if (s && s.idx >= 1) break; }
        await sleep(250);
      }
      if (!(s && s.idx >= 1)) { g.keys(["key ESCAPE"]); await sleep(3000); }
    }
    if (!(s && s.idx >= 1)) throw new Error("no Sandworms Test match");
    const t0 = s.worms.filter((w) => w.team === 0).map((w) => w.slot).sort((a, b) => a - b);
    const t1 = s.worms.filter((w) => w.team === 1).map((w) => w.slot).sort((a, b) => a - b);
    note("match", { t0, t1, worms: s.worms.map((w) => [w.slot, w.team, w.hp]) });
    const [a0, a1] = t0, [b0, b1] = t1;
    const drive = async (input, ms) => { try { await g.call("input.drive", { hold: [input], ms }); } catch (e) { note("drive failed", input, e.message); } };
    const place = async (slot, p) => { let r; try { r = await g.call("level.test.placeWorm", { worm: slot, pos: [p.x, p.y + 4, p.z] }); } catch (e) { r = { error: e.message }; } note("place", slot, [Math.round(p.x), +p.y.toFixed(1), Math.round(p.z)], r?.queued ?? r); };
    // ends the plan's own turn only: a step that overran its turn must never end the next one
    const endTurn = async () => {
      try { const q = await g.lua(STATE); if (q.idx !== planIdx) { note("endTurn skipped: turn", q.idx, "is not the plan's turn", planIdx); return; } } catch { /* slow: end it */ }
      try { note("endTurn", await g.call("level.test.endTurn", {})); } catch (e) { note("endTurn failed", e.message); }
    };
    const select = async (w) => { try { const r = await g.call("level.test.selectWeapon", { weapon: w }); note("select", w, r); return r; } catch (e) { note("select failed", w, e.message); return null; } };
    const grab = async (label) => { const r = await E.grab(cfg, { inst: I, info: g.info, runId, label, via: "mtgrab", shotsDir, lease: L }); note("grab", label, r.ok ? path.basename(r.file) : r.error); return r.ok ? r.file : null; };
    const brkState = async () => g.luaMod("sandtide", "return SANDTIDE_BRK()");

    // the sand line, the low spots, the walk route
    let line = null, base = null;
    for (let i = 0; i < 60 && line === null; i++) {
      const l = g.grep(/sandtide: sand line at Y/);
      if (l.length) { const m = /sand line at Y (-?[\d.]+) .*base (-?[\d.]+)\)/.exec(l.at(-1)); if (m) { line = +m[1]; base = +m[2]; } }
      if (line === null) await sleep(500);
    }
    if (line === null) throw new Error("the sand line was never logged");
    const pts = (await g.lua(SPOTS)).pts.sort((p, q) => p.d - q.d);
    const lo = pts.filter((p) => p.y > base + 25 && p.y < line - 12);
    note("line", line, "base", base, "spots", pts.length, "low", lo.length);
    let walk = null;
    const wantWalk = A.walk ? A.walk.split(",").map(Number) : [24, 60.1, 142];
    for (const c of [{ x: wantWalk[0], y: wantWalk[1], z: wantWalk[2] }, ...pts.slice(0, 40)]) {
      const r = await g.lua(ROUTE(c.x, c.y, c.z));
      if (r.n >= 10) { walk = { ...c, yaw: r.yaw, n: r.n }; break; }
    }
    note("walk route", walk);
    res.line = { line, base, low: lo.length, walk };
    const used = [];
    // a low spot per worm, 110 units apart; checked 2.5 s later (alive, within 12 units, still below the line), else the next
    const placeLow = async (slot) => {
      for (const p of lo) {
        if (!used.every((u) => (p.x - u[0]) ** 2 + (p.z - u[1]) ** 2 > 110 ** 2)) continue;
        used.push([p.x, p.z]);
        await place(slot, p); await sleep(2500);
        let w = null; try { w = (await g.lua(STATE)).worms.find((q) => q.slot === slot); } catch { /* slow */ }
        if (w && w.alive && Math.hypot(w.x - p.x, w.z - p.z) < 12 && w.y < line - 5 && w.y > base + 10) return p;
        note("placement did not hold", slot, w && { x: Math.round(w.x), y: +w.y.toFixed(1), z: Math.round(w.z), alive: w.alive });
      }
      note("no low spot for", slot); return null;
    };
    // turn the active worm to a heading (TurnLeft/TurnRight, closed loop on the client's yaw)
    const turnTo = async (slot, yaw) => {
      const wrap = (d) => Math.atan2(Math.sin(d), Math.cos(d));
      let sign = 1;
      for (let i = 0; i < 20; i++) {
        const st0 = await g.lua(STATE); const w = st0.worms.find((q) => q.slot === slot);
        if (!w || typeof w.yaw !== "number") return null;
        const d = wrap(yaw - w.yaw);
        if (Math.abs(d) < 0.08) return w.yaw;
        const ms = Math.max(40, Math.min(900, Math.round(Math.abs(d) * 260)));
        await drive(d * sign > 0 ? "TurnRight" : "TurnLeft", ms); await sleep(ms + 300);
        const st1 = await g.lua(STATE); const w1 = st1.worms.find((q) => q.slot === slot);
        if (Math.abs(wrap(yaw - w1.yaw)) > Math.abs(d) + 0.02) sign = -sign;
      }
      return null;
    };
    // walk `slot` along the route for 2.6 s: speed in world units per second of game time (ticks / 50)
    const walkSpeed = async (slot, label) => {
      await place(slot, walk); await sleep(1600);
      const y0 = await turnTo(slot, walk.yaw);
      await sleep(500);
      const samples = [];
      const t = Date.now();
      await drive("MoveForward", 2600);
      while (Date.now() - t < 3000) {
        try { const q = await g.lua(STATE); const w = q.worms.find((x) => x.slot === slot); samples.push({ ms: Date.now() - t, tick: q.tick, x: w.x, y: w.y, z: w.z }); } catch { /* slow */ }
        await sleep(120);
      }
      // the steady part: from 0.6 s to 2.5 s of the hold
      const st2 = samples.filter((p) => p.ms >= 600 && p.ms <= 2500);
      let dist = 0;
      for (let i = 1; i < st2.length; i++) dist += Math.hypot(st2[i].x - st2[i - 1].x, st2[i].z - st2[i - 1].z);
      const dt = st2.length > 1 ? (st2.at(-1).tick - st2[0].tick) / 50 : 0;
      const v = dt > 0 ? dist / dt : 0;
      const dy = st2.length > 1 ? Math.abs(st2.at(-1).y - st2[0].y) : 0;
      note("walk", label, { slot, yaw: y0, v: +v.toFixed(2), dist: +dist.toFixed(1), dt, dy: +dy.toFixed(1), n: st2.length });
      fs.writeFileSync(`${scratch}/walk-${label}.json`, JSON.stringify(samples));
      return { v, dist, dt, dy, n: st2.length };
    };

    const plans = {};
    plans[1] = async () => {
      res.baseline = walk ? await walkSpeed(a0, "baseline") : null;
      for (const sl of [a0, a1, b0, b1]) await placeLow(sl);
      note("empty 0:", !!(await g.waitLog(/sandtide: empty team=0/, 40000)));
      await sleep(1500); await endTurn();
    };
    plans[2] = async () => { note("empty 1:", !!(await g.waitLog(/sandtide: empty team=1/, 40000))); await sleep(1200); await endTurn(); };
    plans[3] = async () => {
      // BACKFLIP closes the window
      await sleep(800);
      let a = null, c = null;
      for (let k = 0; k < 3 && !c; k++) {
        const off = g.off();
        await drive("Jump", 90);
        a = await g.waitFrom(off, new RegExp(`sandtide: break a tick=\\d+ slot=${a1} `), 8000);
        if (!a) continue;
        await sleep(700);
        await drive("JumpBack", 90);
        c = await g.waitFrom(off, new RegExp(`sandtide: break c tick=\\d+ slot=${a1} id=\\d+ why=\\w+`), 8000);
        if (c && !/why=backflip/.test(c)) { note("window closed otherwise", c); c = null; }
      }
      res.backflip = { a, c };
      // a press after firing: the shotgun turned away from the other worms and aimed steeply up
      try {
        const q0 = await g.lua(STATE); const me0 = q0.worms.find((w) => w.slot === a1);
        const others = q0.worms.filter((w) => w.slot !== a1 && w.alive);
        const ox = others.reduce((t, w) => t + w.x, 0) / others.length, oz = others.reduce((t, w) => t + w.z, 0) / others.length;
        await turnTo(a1, Math.atan2(me0.x - ox, me0.z - oz));
      } catch (e) { note("turn away failed", e.message); }
      // The shotgun (Kindjal's slug gun) fires twice a turn, and the engine posts Weapon.Fired only once the weapon is done
      // (r1b: at the turn end), so after the FIRST shot the turn clock still runs. Recorded, not judged here: JUMP after
      // shot 1, and JUMPBACK if a window opened. Then shot 2, and the judged press comes after the engine's Weapon.Fired.
      await select(9); await sleep(900);
      BAND.steep = [1.0, 1.25];
      note("aim steep", await aimTo(g, a1, "steep", drive));
      const offF = g.off();
      await drive("Fire", 120);
      const shot1 = await g.waitFrom(offF, /Store Shots Fired - Worm Index/, 8000);
      await sleep(1500);
      const offJ1 = g.off();
      await drive("Jump", 90);
      const first = await g.waitFrom(offJ1, new RegExp(`sandtide: break (refused tick=\\d+ slot=${a1} why=\\w+|a tick=\\d+ slot=${a1} )`), 6000);
      let firstCancel = null;
      if (first && / break a /.test(first)) { await sleep(700); await drive("JumpBack", 90); firstCancel = await g.waitFrom(offJ1, new RegExp(`sandtide: break c tick=\\d+ slot=${a1} `), 6000); }
      res.shotgunFirstShot = { shot1, first, firstCancel };
      note("after the first shotgun shot", res.shotgunFirstShot);
      await sleep(800);
      const mark2 = g.mark();
      await drive("Fire", 120);
      let fired = null;
      for (let k = 0; k < 60 && !fired; k++) {
        try { fired = G.readLogs(cfg, I, g.info, { since: mark2, src: "events", cat: "event", grep: "\"name\":\"Weapon.Fired\"", limit: 5 }).records[0] || null; } catch { /* rolling */ }
        if (!fired) await sleep(200);
      }
      await sleep(300);
      const offJ = g.off();
      await drive("Jump", 90);
      const ref = await g.waitFrom(offJ, new RegExp(`sandtide: break (refused tick=\\d+ slot=${a1} why=\\w+|a tick=\\d+ slot=${a1} )`), 8000);
      await sleep(1000);
      await drive("Jump", 90);
      await sleep(2500);
      res.fired = { fired: fired ? `Weapon.Fired at ${fired.wall}` : null, ref, s: g.grepFrom(offF, new RegExp(`sandtide: break s tick=\\d+ slot=${a1} `)).length };
      await grab(`${TAG}-t3-after-fire`);
      await endTurn();
    };
    const brkTurn = (slot, tech) => async () => {
      await sleep(900);
      const r = await breakOut(g, [g], { lease: L, runId, slot, tech, label: `${TAG}-${tech}`, press: drive, shotsDir, videoDir });
      res.brk[tech] = { slot, ...r };
      note("break-out", tech, { ok: r.ok, s: r.s?.replace(/^.*sandtide: /, ""), e: r.e?.replace(/^.*sandtide: /, ""), shots: r.shots, videos: r.videos });
    };
    plans[4] = brkTurn(b1, "rend");
    plans[5] = brkTurn(a0, "heave");
    plans[6] = brkTurn(b0, "gnaw");
    plans[7] = brkTurn(a1, "shard");
    plans[8] = async () => {
      await sleep(2500);
      res.t8 = { brk: await brkState(), shotStumps: await grab(`${TAG}-t8-stumps`) };
      res.freedWalk = walk ? await walkSpeed(b1, "freed") : null;
      await sleep(400);
      res.t8.trail = await brkState();
      res.t8.shotTrail = await grab(`${TAG}-t8-trail`);
      // the Grave Spade: b1 at the route's start facing along it, a0 (freed, stumped) 11 units ahead
      await place(b1, walk); await sleep(1500);
      await turnTo(b1, walk.yaw);
      const q = await g.lua(STATE); const me = q.worms.find((w) => w.slot === b1);
      const fx = Math.sin(me.yaw), fz = Math.cos(me.yaw);
      await place(a0, { x: me.x + fx * 11, y: me.y, z: me.z + fz * 11 }); await sleep(1600);
      // the Grave Spade is a clone (cell 41): the panel selects it by its virtual id, kVidBase + k ("[weapons] clone k=.. vid ..")
      const cl = g.grep(/\[weapons\] clone k=\d+ kWeaponGraveSpade .*vid ([0-9a-f]+)/).at(-1);
      const vid = cl ? parseInt(/vid ([0-9a-f]+)/.exec(cl)[1], 16) : 0x103;
      try { note("select spade", vid, await g.call("level.test.lua", { code: `SendIntMessage('Weapon.DelayedPanelChanged', ${vid})` })); } catch (e) { note("spade select failed", e.message); }
      await sleep(1200);
      const q2 = await g.lua(STATE);
      res.t8.spadeHeld = q2.worms.find((w) => w.slot === b1)?.clone || null;
      note("held", res.t8.spadeHeld);
      const deathRe = new RegExp(`\\[worms\\] slot ${a0}: scripted death`);
      const holdRe = /\[sim\] turn hold: kindjal armed/;
      for (let k = 0; k < 3 && !g.grep(holdRe).length; k++) {
        await drive("Fire", 120);
        await sleep(2200);
        if (!g.grep(holdRe).length) { note("no execution yet: nudge closer"); await place(a0, { x: me.x + fx * (8 - k), y: me.y, z: me.z + fz * (8 - k) }); await sleep(1500); }
      }
      const exAt = Date.now();
      const v = E.video(cfg, { inst: I, info: g.info, runId, label: `${TAG}-spade-${I}`, seconds: 11, outDir: videoDir });
      await sleep(1500); res.t8.shotMount = await grab(`${TAG}-spade-mount`);
      res.t8.brkDuring = await brkState();
      const death = await g.waitLog(deathRe, 9000);
      await sleep(400); res.t8.shotChop = await grab(`${TAG}-spade-chop`);
      res.t8.brkAfterChop = await brkState();
      res.t8.death = death; res.t8.exMs = Date.now() - exAt;
      const vr = await v; res.t8.video = vr.ok ? vr.file : vr.error;
    };

    // ---- the turn loop
    let last = null, running = null, hardAt = Date.now() + 9 * 60000;
    const done = new Set();
    res.stumpByTurn = {};
    while (Date.now() < hardAt) {
      try { s = await g.lua(STATE); } catch { await sleep(800); continue; }
      const { idx, team, phase, ttr } = s;
      if (idx !== last) {
        note("turn", idx, "team", team, "worm", s.worm, phase, "tick", s.tick, s.worms.map((w) => [w.slot, w.team, w.hp, w.alive]));
        res.turns[idx] = { team, worm: s.worm, tick: s.tick, worms: s.worms.map((w) => ({ slot: w.slot, hp: w.hp, alive: w.alive })) };
        last = idx;
      }
      if (phase === "play" && ttr > 0 && ttr < TURN_MS - 300 && !done.has(idx) && !running) {
        done.add(idx);
        res.stumpByTurn[idx] = await brkState();
        if (idx >= 9) { await sleep(1500); res.final = { brk: await brkState(), state: s }; break; }
        const f = plans[idx];
        if (f) { note("plan turn", idx); planIdx = idx; running = f().catch((e) => note("plan error", String(e.stack || e).slice(0, 400))).finally(() => { running = null; }); }
      }
      await sleep(200);
    }
    if (running) await running;
    // ---- evidence while the game still runs
    const stats = await g.seq(["lua.stats"], 20);
    res.luaStats = (stats.lines || []).filter((l) => /lua\.stats/.test(l)).map(G.logMsg);
    res.simLines = g.grep(/sandtide: (break|no curse|curse|empty|turn (start|end))|\[sim\] turn hold|\[worms\] slot \d+: (scripted|move scale)/).map(G.logMsg);
    try { res.client = g.events(null, "sandtide: (brk|stump)").records.map((r) => r.msg).slice(-400); } catch { res.client = []; }
    res.faults = g.grep(/\bfault(s|ed)?\b|Lua error|stack traceback|attempt to (index|call|perform|compare|concatenate)/i).filter((l) => !/lua\.stats/.test(l)).map(G.logMsg).slice(-40);
  } catch (e) {
    note("ERROR", String(e.stack || e).slice(0, 600));
    res.error = String(e.message || e);
  } finally {
    try { g?.conn?.close?.(); } catch { /* */ }
    const col = pt(["collect", "--lease", L, "--scenario", scen, ...DEFAULTS.worktrees.flatMap((w) => ["--worktree", w])]);
    note("collect", { ok: col.ok, error: col.error });
    const rel = pt(["release", "--id", L]);
    note("release", rel);
  }

  // ---- checks
  const sim = res.simLines || [];
  const brkL = (k, slot) => sim.filter((l) => new RegExp(`sandtide: break ${k} tick=\\d+ slot=${slot} `).test(l));
  for (const tech of ["rend", "heave", "gnaw", "shard"]) {
    const b = res.brk[tech];
    if (!b) { check(`technique-${tech}`, false, "not played"); continue; }
    const sL = brkL("s", b.slot)[0] || "", tL = brkL("t", b.slot)[0] || "", eL = brkL("e", b.slot)[0] || "";
    const techOk = new RegExp(`tech=${tech} `).test(sL) && /how=aim/.test(sL);
    check(`technique-${tech}`, techOk && tL && eL, `s: ${sL.replace(/^.*sandtide: /, "")} | t: ${tL.replace(/^.*sandtide: /, "")} | e: ${eL.replace(/^.*sandtide: /, "")}`);
    const st0 = +(/ tick=(\d+)/.exec(sL)?.[1] ?? NaN);
    // the confirm ends the turn (wum.sim.endTurn); the engine's Turn.Ended follows once the worms settle, inside the hold
    const en = +(/ tick=(\d+)/.exec(eL)?.[1] ?? NaN);
    const te = sim.find((l) => { const m = /sandtide: turn end team=\d+ tick=(\d+)/.exec(l); return m && +m[1] >= st0 && +m[1] <= en; });
    check(`turn-ends-${tech}`, !!te, te ? `${te.replace(/^.*sandtide: /, "")}, ${+(/tick=(\d+)/.exec(te)[1]) - st0} ticks after s at ${st0} (e at ${en})` : `no turn end between s at ${st0} and e at ${en}`);
    const hp = /hp=(\d+)->(\d+)/.exec(tL);
    check(`health-${tech}`, hp && hp[1] === "100" && hp[2] === "50", tL ? `t line hp=${hp?.[1]}->${hp?.[2]}` : "no t line");
    const hold = sim.find((l) => /\[sim\] turn hold: next turn start deferred/.test(l) && +(/at tick (\d+)/.exec(l)?.[1] ?? -1) >= st0 && +(/at tick (\d+)/.exec(l)?.[1] ?? -1) <= st0 + 250);
    res.brk[tech].hold = hold || null;
    check(`shots-${tech}`, b.shots && ["strain", "tear", "reveal"].every((k) => b.shots[k] && !String(b.shots[k]).startsWith("ERR")), JSON.stringify(Object.fromEntries(Object.entries(b.shots || {}).map(([k, v]) => [k, path.basename(String(v))]))));
    check(`video-${tech}`, b.videos?.[0]?.file && b.videos[0].frames > 300, JSON.stringify(b.videos?.[0] || {}).slice(0, 200));
    const tear = b.shots?.tear && !String(b.shots.tear).startsWith("ERR") ? redPixels(b.shots.tear) : null;
    const strain = b.shots?.strain && !String(b.shots.strain).startsWith("ERR") ? redPixels(b.shots.strain) : null;
    res.brk[tech].red = { tear, strain };
    if (res.blood) check(`red-at-tear-${tech}`, tear && tear.n >= 150, `tear shot ${JSON.stringify(tear)} (strain ${JSON.stringify(strain)})`);
    else check(`no-red-${tech}`, tear && tear.n === 0, `tear shot ${JSON.stringify(tear)} (strain ${JSON.stringify(strain)})`);
  }
  check("backflip-cancels", res.backflip?.a && res.backflip?.c, `${res.backflip?.a?.replace(/^.*sandtide: /, "")} | ${res.backflip?.c?.replace(/^.*sandtide: /, "")}`);
  check("press-after-fire-ignored", res.fired && res.fired.fired && /refused .*why=fired/.test(res.fired.ref || "") && res.fired.s === 0, `${(res.fired?.ref || "no refused line").replace(/^.*sandtide: /, "")}; s lines that turn: ${res.fired?.s}`);
  // stumps: every freed slot reads "<slot>:ok" in SANDTIDE_BRK for 3 turns after its tear
  const freedAt = {}; for (const tech of ["rend", "heave", "gnaw", "shard"]) { const b = res.brk[tech]; if (b?.ok) freedAt[b.slot] = Object.keys(res.turns).map(Number).find((i) => res.turns[i].worm !== undefined && res.turns[i].tick > +(/ tick=(\d+)/.exec(b.s || "")?.[1] ?? 1e9)); }
  const stumpRows = [];
  let stumpOk = Object.keys(freedAt).length > 0;
  for (const [slot, ti] of Object.entries(freedAt)) {
    for (let k = 0; k < 3; k++) {
      const row = res.stumpByTurn[ti + k];
      if (row === undefined) continue;
      const ok = new RegExp(`freed=[^ ]*\\b${slot}:ok`).test(row);
      stumpRows.push(`slot ${slot} turn ${ti + k}: ${ok ? "ok" : "MISSING"}`);
      if (!ok) stumpOk = false;
    }
  }
  check("stump-persists-3-turns", stumpOk && stumpRows.length >= 6, stumpRows.join("; "));
  const ratio = res.baseline?.v ? res.freedWalk?.v / res.baseline.v : NaN;
  const trailN = +(/trail=(\d+)/.exec(res.t8?.trail || "")?.[1] ?? 0);
  const trailRed = res.t8?.shotTrail ? redPixels(res.t8.shotTrail) : null;
  res.trailRed = trailRed;
  check("freed-walk-0.35x", ratio >= 0.35 * 0.85 && ratio <= 0.35 * 1.15, `freed ${res.freedWalk?.v?.toFixed(2)} u/s vs baseline ${res.baseline?.v?.toFixed(2)} u/s = ${ratio.toFixed?.(3)}x`);
  // Bloodsand on: the trail is Bloodsand's forced smear and drips (mod.sandtide.maimed), red on the ground behind the worm;
  // Bloodsand off: Sandtide's own sand trail (its ring of streak meshes, SANDTIDE_BRK trail=n)
  if (res.blood) check("freed-trail", trailRed && trailRed.n > 0, `blood smear: red pixels in the trail shot ${JSON.stringify(trailRed)}; sand ring ${trailN} (Sandtide draws no sand trail while Bloodsand bleeds)`);
  else check("freed-trail", trailN > 0, `sand trail pieces ${trailN}; SANDTIDE_BRK after the walk: ${(res.t8?.trail || "").slice(0, 200)}`);
  const victim = res.brk.heave?.slot;
  const during = res.t8?.brkDuring || "";
  check("grave-spade-on-stumped-worm", res.t8?.spadeHeld === "kWeaponGraveSpade" && !!res.t8?.death && new RegExp(`freed=[^ ]*\\b${victim}:ok`).test(during),
    `held ${res.t8?.spadeHeld}; death: ${(res.t8?.death || "none").replace(/^.*\[worms\] /, "")}; during: ${during.slice(0, 160)}`);
  const faults = (res.luaStats || []).filter((l) => /faults=/.test(l)).map((l) => +/faults=(\d+)/.exec(l)[1]);
  check("zero-lua-faults", faults.length && faults.every((n) => n === 0) && !(res.faults || []).length, `${(res.luaStats || []).join(" | ")}; fault lines: ${(res.faults || []).length} ${(res.faults || []).slice(0, 2).join(" | ")}`);
  if (res.error) check("scenario-ran", false, res.error);
  fs.writeFileSync(`${scratch}/result.json`, JSON.stringify(res, null, 1));
  const v = pt(["verdict", "--lease", L, "--scenario", scen, ...checks.flatMap((c) => ["--check", `${c.name}=${c.pass ? "pass" : "fail"}:${c.detail.replace(/[\r\n]+/g, " ")}`]), "--finish"]);
  note("verdict", { ok: v.ok, pass: v.pass ?? v.verdict?.pass, file: v.file });
  console.log(JSON.stringify({ ok: true, lease: L, pass: checks.every((c) => c.pass), checks, scratch, verdict: v.file || null }));
  return 0;
}

// ---------------------------------------------------------------- LocalNet (P2, every other pool held idle)
async function runNet() {
  const H = "C", J = "D";
  const scen = "tailbreak-net";
  const mods = `${scratch}/mods`;
  const st = prepSandtide(`${mods}/sandtide`, null);   // the shipped tuning: the rules document carries the settings
  // the kit ends the two glass turns at 32 s and any other turn nobody breaks out of at 24 s
  const kit = `${mods}/va-kit`;
  fs.rmSync(kit, { recursive: true, force: true }); fs.cpSync(DEFAULTS.kit, kit, { recursive: true });
  const kp = spawnSync(NODE, [`${kit}/tools/plan.mjs`, "--mod", kit, "--json", JSON.stringify({ default: { endAfterTicks: 1200 }, 1: { endAfterTicks: 1600 }, 2: { endAfterTicks: 1600 }, logState: true })], { encoding: "utf8" });
  if (kp.status !== 0) throw new Error(`kit plan: ${kp.stdout}${kp.stderr}`);
  const doc = { format: "melange-rules-1", name: "gt-st-2 sandworms", mode: "sandtide/sandworms", scheme: { RoundTime: 1800000, TurnTime: 45000 }, mods: { sandtide: { teamClockMs: 30000, lineHeight: 500 } } };
  // No other game may run during this run (validation.md 6.2: holds and cinematics are timing-sensitive). So the scenario
  // holds every pool: P2 for the match, and P1 (A+B) and P3 (W) as leases that launch nothing. Each is taken as soon as it
  // is free and kept (max 45 min); the run starts once all three are held, or gives up after --wait seconds.
  const want = {
    pair: ["--inst", `${H},${J}`, "--guards", "on,matchStarted", "--allow-six", "--max-minutes", "45", "--purpose", "gt-st-2 break-out LocalNet P2 (host's and joiner's turn), killed early"],
    p1: ["--inst", "A,B", "--allow-six", "--max-minutes", "45", "--purpose", "gt-st-2: held idle so no other game runs during the LocalNet break-out run"],
    p3: ["--inst", "W", "--allow-six", "--max-minutes", "45", "--purpose", "gt-st-2: held idle so no other game runs during the LocalNet break-out run"],
  };
  const held = {}, backoff = {};
  const holdEnd = Date.now() + Number(A.wait || 1800) * 1000;
  while (Object.keys(held).length < 3 && Date.now() < holdEnd) {
    for (const k of Object.keys(want)) {
      if (held[k] || (backoff[k] && Date.now() < backoff[k])) continue;
      const r = pt(["lease", ...want[k], "--agent", "gt-st-2", "--wait", "15"], { timeoutSec: 60 });
      if (r.ok && r.lease) { held[k] = r.lease; note("held", k, r.lease.id); }
    }
    // a lease held too long without the rest is given back, so the run never starts near a deadline
    for (const k of Object.keys(held)) if (Date.parse(held[k].deadline) - Date.now() < 13 * 60000) { note("giving back", k, held[k].id); pt(["release", "--id", held[k].id]); delete held[k]; backoff[k] = Date.now() + 180000; }
    // another agent holding pools idle for its own exclusive run is waiting for ours: after 15 min without the rest, give
    // everything back for 3 min so one of the two runs can go first
    if (Object.keys(held).length && Object.keys(held).length < 3 && Object.values(held).every((l) => Date.now() - Date.parse(l.acquired) > 15 * 60000)) {
      note("15 min without every pool: giving all back for 3 min");
      for (const k of Object.keys(held)) { pt(["release", "--id", held[k].id]); delete held[k]; backoff[k] = Date.now() + 180000; }
    }
  }
  const releaseHeld = () => { for (const k of Object.keys(held)) if (k !== "pair") note("release", k, pt(["release", "--id", held[k].id])); };
  if (Object.keys(held).length < 3) { note("could not hold every pool", Object.keys(held)); for (const k of Object.keys(held)) pt(["release", "--id", held[k].id]); return 2; }
  const pair = held.pair, L = pair.id;
  const block = { id: `${held.p1.id},${held.p3.id}` };
  note("pair lease", L, "blockers", block.id);
  const runId = L, run = E.runDir(cfg, runId), shotsDir = `${run}/shots`, videoDir = `${run}/video`;
  const checks = [];
  const check = (name, pass, detail) => { checks.push({ name, pass: !!pass, detail: String(detail).slice(0, 400) }); note("CHECK", name, pass ? "PASS" : "FAIL", detail); };
  const res = { tag: TAG, lease: L, blocker: block.id, brk: [], notes: [] };
  let gh = null, gj = null, desync = null;
  try {
    const modList = [`va-probe=${DEFAULTS.probe}`, `va-kit=${kit}`, `foldspace=${DEFAULTS.foldspace}`, `sandtide=${st}`, `kindjal=${DEFAULTS.kindjal}`, `bloodsand=${DEFAULTS.bloodsand}`];
    const dep = pt(["deploy", "--lease", L, "--build", A.build || DEFAULTS.build, "--profile", "net", "--mods", modList.join(","), "--only", "va-probe,va-kit,foldspace,sandtide,kindjal,bloodsand", "--ini", "Rules.Dir=Melange/rules-gtst2"]);
    note("deploy", { ok: dep.ok, error: dep.error });
    if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
    const preLaunch = (() => { try { return fs.statSync(G.melangeLog(cfg, H)).size; } catch { return 0; } })();
    const [lh, lj] = await Promise.all([ptAsync(["launch", "--lease", L, "--inst", H]), ptAsync(["launch", "--lease", L, "--inst", J])]);
    note("launch", { H: lh.ok, J: lj.ok });
    if (!lh.ok || !lj.ok) throw new Error("launch failed");
    gh = gameOf(L, H); gj = gameOf(L, J);
    // the host's rules: the Sandworms mode, switched on before the lobby exists
    // the registry is built during the launch, before gh started reading: look from the size before the launch
    if (!(await gh.waitFrom(preLaunch, /\[rules\] registry:/, 90000))) throw new Error("no rules registry on the host");
    await sleep(1500);
    const rs = await gh.seq([`rules.set ${JSON.stringify(doc)}`, "rules.local on", "rules.draft"], 30);
    res.rulesSet = (rs.lines || []).filter((l) => /\[rules\]/.test(l)).map(G.logMsg).slice(-6);
    note("rules", res.rulesSet);
    const fl = pt(["flow", "localnet", "--lease", L, "--host", H, "--join", J, "--launched", "--run-id", `gtst2-${TAG}`]);
    note("flow localnet", { ok: fl.ok, failed: fl.failed, ms: fl.ms });
    if (!fl.ok) throw new Error(`flow localnet: ${JSON.stringify(fl.failed || fl.error).slice(0, 300)}`);
    res.rulesLobby = gh.grep(/\[rules\] (lobby|frozen)/).map(G.logMsg).slice(-6).concat(gj.grep(/\[rules\] (lobby|frozen)/).map(G.logMsg).slice(-4));
    const style = await gh.waitLog(/sandtide: game style FETXT\.Scheme\.Sandworms/, 30000);
    note("style", !!style);
    if (!style) throw new Error("the match is not on the Sandworms style");
    const vpress = (g) => async (input, ms) => { const r = await g.seq([`va.press Input.${input} ${ms}`], 15); if (!r.found) note("va.press not run", g.inst, input); };
    const drvs = [T.realDrv(cfg, H, gh.info), T.realDrv(cfg, J, gj.info)];
    const owners = { [H]: null, [J]: null };
    let after = 0;
    const hardAt = Date.now() + 11 * 60000;
    while (Date.now() < hardAt && !(owners[H] && owners[J])) {
      const w = await T.waitTurn(drvs, { after, sec: 100 });
      if (!w.ok) { note("turn wait", w.why); break; }
      after = w.turn;
      const g = w.local === H ? gh : gj, spec = w.local === H ? gj : gh;
      const kitTurn = g.grep(/kit: turn \d+ tick \d+ team -?\d+ slot -?\d+/).at(-1) || "";
      const slot = +(/ slot (-?\d+)/.exec(kitTurn)?.[1] ?? -1);
      const curses = g.grep(/sandtide: curse team=\d+ seq=\d+ slots=([\d,]*)/).flatMap((l) => (/slots=([\d,]*)/.exec(l)[1] || "").split(",").filter(Boolean).map(Number));
      const freed = res.brk.map((b) => b.slot);
      note("turn", w.turn, "team", w.team, "local", w.local, "slot", slot, "cursed", curses, "freed", freed);
      if (owners[w.local] || slot < 0 || !curses.includes(slot) || freed.includes(slot)) continue;   // the kit ends it at 12 s
      await sleep(1200);
      const tech = owners[H] || owners[J] ? "heave" : "rend";   // the first break-out rends, the second heaves
      const specDrv = drvs.find((d) => d.inst === spec.inst);
      const myDrv = drvs.find((d) => d.inst === w.local);
      const hot = +(/kit: hotseat turn \d+ at (\d+)/.exec(g.grep(/kit: hotseat turn \d+ at/).at(-1) || "")?.[1] ?? 0);
      // the presser's probe must show its own turn in play, and the kit's turn end (hot seat + 1200 ticks) 150 ticks away
      const guard = async () => { const p = T.brief(myDrv.probe()); return !!(p && p.localTurn && p.turn === w.turn && p.phase === "play" && (!hot || p.tick < hot + 1050)); };
      const r = await breakOut(g, [gh, gj], { lease: L, runId, slot, tech, label: `${TAG}-t${w.turn}-${tech}`, press: vpress(g), shotsDir, videoDir, specProbe: () => specDrv.probe(), guard, bands: BAND_WIDE });
      note("break-out", w.local, tech, { ok: r.ok, s: r.s?.replace(/^.*sandtide: /, ""), e: r.e?.replace(/^.*sandtide: /, ""), why: r.why, spec: r.spec });
      if (!r.ok) { res.brk.push({ owner: w.local, slot, tech, ...r }); continue; }
      // the spectator: its probe tick passed the release tick within 10 s of the release on the presser's machine
      const eTick = r.spec?.eTick ?? 0, specTick = r.spec?.tick ?? null, specMs = r.spec?.ms ?? null;
      const next = await T.waitTurn(drvs, { after: w.turn, sec: 60 });
      // the spectator runs about 5 s behind: give its probe 20 s to show the next turn in play too
      let nextBoth = false, nextBy = null;
      for (let k = 0; next.ok && k < 100 && !nextBoth; k++) {
        nextBy = Object.fromEntries(drvs.map((d) => [d.inst, T.brief(d.probe())]));
        nextBoth = [H, J].every((i) => nextBy[i]?.turn > w.turn && nextBy[i]?.phase === "play");
        if (!nextBoth) await sleep(200);
      }
      if (nextBy) next.byInst = nextBy;
      res.brk.push({ owner: w.local, spectator: spec.inst, slot, tech, ...r, eTick, specTick, specMs, next: next.ok ? { turn: next.turn, both: nextBoth, byInst: next.byInst } : next.why });
      owners[w.local] = tech;
      if (next.ok) after = next.turn - 1;
    }
    for (const g of [gh, gj]) await G.runSequence(cfg, g.inst, g.info, ["wormsign.peers"], { waitSec: 20 });
    desync = pt(["desync", "--lease", L, "--turns", "3", "--lines", "sandtide: break,sandtide: curse,sandtide: turn ,sandtide: clock,turn hold: (next|released|sandtide|kindjal)"]);
    note("desync", { verdict: desync.verdict, pass: desync.pass, why: desync.why || desync.failures });
    for (const g of [gh, gj]) {
      const stats = await g.seq(["lua.stats"], 20);
      res[`luaStats${g.inst}`] = (stats.lines || []).filter((l) => /lua\.stats/.test(l)).map(G.logMsg);
      res[`lines${g.inst}`] = g.grep(/sandtide: (break|curse|empty|turn (start|end))|\[sim\] turn hold|kit: (turn|Turn\.Ended|hotseat)/).map(G.logMsg);
      res[`faults${g.inst}`] = g.grep(/\bfault(s|ed)?\b|Lua error|stack traceback|attempt to (index|call|perform|compare|concatenate)/i).filter((l) => !/lua\.stats/.test(l)).map(G.logMsg).slice(-20);
    }
  } catch (e) {
    note("ERROR", String(e.stack || e).slice(0, 600));
    res.error = String(e.message || e);
  } finally {
    const col = pt(["collect", "--lease", L, "--scenario", scen, ...DEFAULTS.worktrees.flatMap((w) => ["--worktree", w])]);
    note("collect", { ok: col.ok });
    note("release", pt(["release", "--id", L]));
    releaseHeld();
  }
  // ---- checks
  const strip = (ls) => (ls || []).filter((l) => /sandtide: break [ste] |\[sim\] turn hold: (next turn start deferred|released|sandtide)/.test(l)).map((l) => l.replace(/\(round clock [^)]*\)/, ""));
  const hl = strip(res[`lines${H}`]), jl = strip(res[`lines${J}`]);
  const same = hl.length > 0 && hl.length === jl.length && hl.every((l, i) => l === jl[i]);
  check("ste-and-hold-identical", same, same ? `${hl.length} lines identical: ${hl.map((l) => l.replace(/^.*?(sandtide: |turn hold: )/, "")).join(" | ").slice(0, 300)}` : `host ${hl.length} vs joiner ${jl.length}: first diff ${hl.find((l, i) => l !== jl[i]) || jl[hl.length] || "-"}`);
  for (const owner of [H, J]) {
    const b = res.brk.find((x) => x.owner === owner && x.ok);
    const role = owner === H ? "host" : "joiner";
    check(`breakout-on-${role}-turn`, !!b, b ? `${b.tech} slot ${b.slot}: ${b.s?.replace(/^.*sandtide: /, "")}` : JSON.stringify(res.brk.filter((x) => x.owner === owner).map((x) => x.why || x.lines)).slice(0, 300));
    if (!b) continue;
    check(`next-turn-both-${role}`, b.next?.both, JSON.stringify(b.next && b.next.byInst ? Object.fromEntries(Object.entries(b.next.byInst).map(([k, v]) => [k, v?.turn])) : b.next).slice(0, 200));
    check(`spectator-moves-${role}`, b.specMs !== null && b.specMs <= 10000, `spectator ${b.spectator} probe tick ${b.specTick} > release tick ${b.eTick} after ${b.specMs} ms`);
    check(`videos-${role}`, (b.videos || []).filter((v) => v.file && v.frames > 300).length === 2, JSON.stringify(b.videos).slice(0, 300));
  }
  check("pt-desync", desync?.pass === true || desync?.verdict === "PASS", JSON.stringify({ verdict: desync?.verdict, why: desync?.why || desync?.failures, peers: desync?.peers }).slice(0, 380));
  const faults = [H, J].flatMap((i) => (res[`luaStats${i}`] || []).filter((l) => /faults=/.test(l)).map((l) => +/faults=(\d+)/.exec(l)[1]));
  check("zero-lua-faults", faults.length === 2 && faults.every((n) => n === 0) && ![H, J].some((i) => (res[`faults${i}`] || []).length), `${[H, J].map((i) => (res[`luaStats${i}`] || []).join(" ")).join(" | ")}`);
  if (res.error) check("scenario-ran", false, res.error);
  fs.writeFileSync(`${scratch}/result.json`, JSON.stringify({ ...res, desync }, null, 1));
  const v = pt(["verdict", "--lease", L, "--scenario", scen, ...checks.flatMap((c) => ["--check", `${c.name}=${c.pass ? "pass" : "fail"}:${c.detail.replace(/[\r\n]+/g, " ")}`]), "--finish"]);
  note("verdict", { ok: v.ok, file: v.file });
  console.log(JSON.stringify({ ok: true, lease: L, pass: checks.every((c) => c.pass), checks, scratch, verdict: v.file || null }));
  return 0;
}

const main = MODE === "local" ? runLocal : MODE === "net" ? runNet : null;
if (!main) { console.log(JSON.stringify({ ok: false, error: "usage: tailbreak.mjs local --tag <t> [--blood on|off] | net --tag <t>" })); process.exit(1); }
main().then((c) => { noteFile.end(); setTimeout(() => process.exit(c), 300); }).catch((e) => { note("FATAL", String(e.stack || e)); noteFile.end(); setTimeout(() => process.exit(3), 300); });
