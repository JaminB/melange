// Menu and lobby flows for a leased, launched game: boot to the main menu, quick match, local custom match,
// LocalNet host / join / ready up, results screen, idle demo. Ported from the private e2e.ps1 and the m1 scripts.
//
// Every step is verified by a log line (Melange.log) or by the va-probe scene (events.jsonl). A failing step returns
// {ok:false, failed:{step, why, shot}} with a screenshot (mt.grab) taken at the failure: flows never throw for a game
// that did not do what was asked. Nothing here kills; the lease owns kill and restore.
import fs from "node:fs";
import * as G from "./game.mjs";
import * as P from "./png.mjs";
import { sleep } from "./lease.mjs";
import { instDir } from "./config.mjs";

// ---------------------------------------------------------------- routes (keys; each carries its own verification)
/** Key routes recorded from e2e.ps1 and the m1 scripts. `wait N` is milliseconds. */
export const ROUTES = {
  // main menu -> Local Game > Quick Game > 4 Players (QuickStartHvHvHvH): RETURN, RETURN, DOWN x3, RETURN, RETURN
  quick4: ["key RETURN", "wait 3000", "key RETURN", "wait 4000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2500", "key RETURN"],
  // main menu -> Network Game -> team pick (A: 1st, B: 2nd, C: 3rd, D: 4th) -> NETWORK GAME submenu.
  // One screen change per step: a loaded machine (several games running) can take 4+ s to open a popup, and keys sent
  // before it opens are lost (measured 2026-11-26: B's team pick went to the main menu and the popup opened after it).
  // The team step also needs the front end's "xo.msgReqOnlineMainScreen" line: a screen change alone also passed when the
  // first step's DOWN was lost and the RETURNs walked Local Game > Quick Game instead (run d5, 2026-11-26).
  bootNet: {
    A: [["network-game", ["key DOWN", "key RETURN"]], ["team", ["key RETURN"], "online"]],
    B: [["network-game", ["key DOWN", "key RETURN"]], ["team", ["key DOWN", "key RETURN"], "online"]],
    C: [["network-game", ["key DOWN", "key RETURN"]], ["team", ["key DOWN", "wait 300", "key DOWN", "key RETURN"], "online"]],
    D: [["network-game", ["key DOWN", "key RETURN"]], ["team", ["key DOWN", "wait 300", "key DOWN", "wait 300", "key DOWN", "key RETURN"], "online"]],
  },
  // NETWORK GAME submenu -> Create Match (Deathmatch / Standard / Max Players 2) -> lobby. Fixed waits as in e2e.ps1: the
  // screens between these keys cannot be told apart by a screen-change test (measured: settling took 40 s a step on a
  // loaded machine and the host's lobby closed before the joiner arrived). Verified by the net state line.
  host: ["key DOWN", "key DOWN", "key DOWN", "key RETURN", "wait 4000", "key UP", "key UP", "key UP", "key UP",
    "key DOWN", "key DOWN", "key RETURN", "wait 2000", "key RETURN", "wait 1500", "key DOWN", "key DOWN", "key RETURN", "wait 5000"],
  // NETWORK GAME submenu -> Custom Match (any) -> search -> join the first result
  join: ["key DOWN", "key DOWN", "key RETURN", "wait 4000", "key RETURN", "wait 7000", "key RETURN", "wait 5000"],
};
/**
 * Local Game > Versus > Deathmatch setup for 2 human teams, recorded on W (2026-11-26) with a screenshot after every step.
 * Each step lists its keys and what the screen after it shows (checkpoint shot `c<n>-<name>`).
 * Notes from the recording:
 *  - The picker lists the teams not yet inserted, so after "Funky Dudes" the first entry is "Gunslingers" and one DOWN
 *    picks "Scots"; either is a human team (CPU teams are further down the list).
 *  - A landscape MUST be chosen: with the Steam save's current level pointing at 'Multi.foldspace_caldera' (not installed)
 *    the empty Landscape box starts the match load, which fails ("Could not read level") and crashes the game (c0000005 at
 *    WormsMayhem.exe+0x10a8ac, the NetSession-free local path). Picking "Arabian" asks for a seed code: Accept.
 *  - Focus: Landscape box -> DOWN -> Game Style -> DOWN -> Back arrow; RIGHT from the Back arrow is the wormpot start.
 */
export const CUSTOM = {
  steps: [
    { name: "local-game", shows: "LOCAL GAME menu", keys: ["key RETURN", "wait 3000"] },
    { name: "versus", shows: "game type popup (Deathmatch, Homelands, ...)", keys: ["key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000"] },
    { name: "deathmatch", shows: "DEATHMATCH setup, four Insert Team slots (a front-end section load: ~8 s; input sent during it is lost or misrouted)", keys: ["key RETURN", "wait 9000"] },
    { name: "picker1", shows: "Select a team popup", keys: ["key RETURN", "wait 2000"] },
    { name: "team1", shows: "Funky Dudes in slot 1", keys: ["key RETURN", "wait 2000"] },
    { name: "picker2", shows: "Select a team popup for slot 2", keys: ["key DOWN", "wait 700", "key RETURN", "wait 2000"] },
    { name: "team2", shows: "second human team in slot 2", keys: ["key DOWN", "wait 700", "key RETURN", "wait 2000"] },
    { name: "landscape", shows: "landscape picker then the seed code dialog", keys: ["key LEFT", "wait 800", "key RETURN", "wait 3000", "key RETURN", "wait 3000"] },
    { name: "accept", shows: "Landscape box filled", keys: ["key DOWN", "wait 700", "key DOWN", "wait 700", "key RETURN", "wait 4000"] },
    { name: "start", shows: "the wormpot focused, then the match loads", keys: ["key DOWN", "wait 700", "key DOWN", "wait 700", "key RIGHT", "wait 800", "key RETURN"] },
  ],
};

const sleepMs = sleep;
const BS = String.fromCharCode(92);

export class FlowError extends Error {
  constructor(step, why) { super(`${step}: ${why}`); this.step = step; this.why = why; }
}

// ---------------------------------------------------------------- context
/**
 * A driving context for one launched instance. `drv` can replace the real game access (tests): keys(lines, {waitSec}),
 * grab(name) -> png Buffer|null, lines() -> Melange.log lines so far, probe() -> latest va-probe status | null.
 */
export function makeCtx(cfg, inst, info, { runId, shotDir, drv } = {}) {
  runId = runId || `f${Date.now().toString(36)}`;
  const log = G.melangeLog(cfg, inst);
  const ctx = {
    cfg, inst, info, runId, shotDir: shotDir || null, steps: [], t0: Date.now(), shots: [],
    base: 0, off: 0, all: [],
  };
  ctx.pump = () => {
    if (drv?.lines) { ctx.all = drv.lines(); return; }
    const r = G.readFrom(log, ctx.off);
    ctx.off = r.next;
    if (r.text) for (const l of r.text.split("\n")) if (l) ctx.all.push(l.replace(/\r$/, ""));
  };
  /** Melange.log lines since the flow mark (ctx.mark()) matching re. */
  ctx.since = (re, from = ctx.base) => { ctx.pump(); const out = []; for (let i = from; i < ctx.all.length; i++) if (re.test(ctx.all[i])) out.push(ctx.all[i]); return out; };
  ctx.mark = () => { ctx.pump(); ctx.base = ctx.all.length; return ctx.base; };
  ctx.keys = async (lines, { waitSec = 90 } = {}) => {
    if (drv?.keys) return drv.keys(lines, { waitSec });
    const r = await G.runSequence(cfg, inst, info, lines, { waitSec });
    if (r.found === false) throw new FlowError("keys", r.error || "marker not seen");
    return r;
  };
  ctx.probe = () => (drv?.probe ? drv.probe() : probeLast(cfg, info));
  ctx.alive = () => (drv?.alive ? drv.alive() : info?.pid ? realAlive(info.pid) : true);
  /** mt.grab a screenshot; returns {name, file, img}. File lands in <inst>/Melange/m1t (and in shotDir when given). */
  ctx.grab = async (label) => {
    const name = `va-${runId}-${inst}-${label}`.replace(/[^\w.-]/g, "_");
    let buf = null, file = null;
    if (drv?.grab) buf = await drv.grab(name);
    else {
      file = `${G.dataDir(cfg, inst)}/m1t/${name}.png`;
      try { fs.unlinkSync(file); } catch { /* none yet */ }
      await G.runSequence(cfg, inst, info, [`mt.grab ${name}`], { waitSec: 15 });
      for (let i = 0; i < 40 && !fs.existsSync(file); i++) await sleepMs(150);
      await sleepMs(150); // the file is written at the next frame event: let it finish
      if (fs.existsSync(file)) buf = fs.readFileSync(file);
    }
    if (!buf) return { name, file: null, img: null };
    if (ctx.shotDir) { fs.mkdirSync(ctx.shotDir, { recursive: true }); file = `${ctx.shotDir}/${name}.png`; fs.writeFileSync(file, buf); }
    ctx.shots.push(file || name);
    let img = null; try { img = P.decode(buf); } catch { /* not a PNG we read */ }
    return { name, file, img };
  };
  return ctx;
}

const realAlive = (pid) => { try { process.kill(pid, 0); return true; } catch (e) { return e.code === "EPERM"; } };

// ---------------------------------------------------------------- probe
/** The latest va-probe status line of this session (events.jsonl tail), or null (probe not loaded / no line yet). */
export function probeLast(cfg, info) {
  if (!info?.sessionDir) return null;
  const files = G.eventFiles(info.sessionDir);
  for (let k = files.length - 1; k >= 0; k--) {
    const f = `${info.sessionDir}/${files[k]}`;
    let size = 0; try { size = fs.statSync(f).size; } catch { continue; }
    const r = G.readFrom(f, Math.max(0, size - 60000));
    const ls = r.text.split("\n");
    for (let i = ls.length - 1; i >= 0; i--) {
      const l = ls[i];
      if (!l || !l.includes("va-probe") || !l.includes('"cat":"mod"')) continue;
      let j; try { j = JSON.parse(l); } catch { continue; }
      if (j.data?.mod !== "va-probe" || typeof j.msg !== "string") continue;
      let s; try { s = JSON.parse(j.msg); } catch { continue; }
      if (s && s.scene) return { ...s, _t: j.t, _wall: j.wall };
    }
  }
  return null;
}

/** Poll until pred() is truthy or sec elapse. Returns the truthy value or null. */
export async function until(pred, sec, everyMs = 400) {
  const end = Date.now() + sec * 1000;
  for (;;) {
    const v = await pred();
    if (v) return v;
    if (Date.now() >= end) return null;
    await sleepMs(everyMs);
  }
}

// ---------------------------------------------------------------- step runner
/**
 * Run one named step. `fn` returns truthy/data when its verification passed, falsy when it did not; a throw is a
 * failure too. A failed step takes a screenshot and ends the flow (FlowError carrying it).
 */
export async function step(ctx, name, fn) {
  const t = Date.now();
  let res, err = null;
  try { res = await fn(); } catch (e) { err = e; }
  const ok = !err && !!res;
  ctx.steps.push({ step: name, ok, ms: Date.now() - t, ...(err ? { error: String(err.message || err) } : {}) });
  if (ok) return res;
  let shot = null;
  try { shot = (await ctx.grab(`fail-${name}`)).file; } catch { /* the game may be gone */ }
  const e = new FlowError(name, err ? String(err.message || err) : "verification did not pass");
  e.shot = shot;
  throw e;
}

/** Wrap a flow body: returns {ok, flow, inst, steps, ms, ...result} or {ok:false, failed:{step, why, shot}}. */
export async function runFlow(ctx, flow, body) {
  const t = Date.now();
  try {
    const extra = await body();
    return { ok: true, flow, inst: ctx.inst, ms: Date.now() - t, steps: ctx.steps, ...(extra || {}) };
  } catch (e) {
    if (!(e instanceof FlowError)) throw e;
    return { ok: false, flow, inst: ctx.inst, ms: Date.now() - t, steps: ctx.steps, failed: { step: e.step, why: e.why, shot: e.shot || null } };
  }
}

// ---------------------------------------------------------------- flows
/** Seconds after process start at which the main menu takes input (measured ~35 s; the idle demo starts ~60 s). */
export const MENU_AT_SEC = 36;
export const DEMO_AT_SEC = 58;
export const MENU_FRAME = 1300;
/**
 * The front end's own "menu is up" line: the boot loading screen ends with XomOnline's xo.msgContinue. Keys sent before
 * it, or in the first moments after it, are lost (measured 2026-11-26, run d5: on an idle machine the frame count passed
 * 1300 during the loading screen, keys went 0.13 s after msgContinue, the DOWN was lost and the RETURN opened Local
 * Game). In good runs the first key came 3.4 s after it.
 */
export const MENU_READY = /ProxyHandleMessage: xo\.msgContinue/;
export const MENU_SETTLE_MS = 3000;
/** The newest "[auto] status: fps=.. frame=N" frame counter in the log lines (0 when none yet; the game logs one every 5 s). */
export function lastFrame(lines) {
  for (let i = lines.length - 1; i >= 0; i--) { const m = /\[auto\] status: fps=\S+ frame=(\d+)/.exec(lines[i]); if (m) return Number(m[1]); }
  return 0;
}

/** Teams of the current match as {n, humans} from the va-probe hooks (null when it cannot be read). */
export async function teamCounts(ctx) {
  const code = 'local n,h=0,0 for _,t in ipairs(PROBE.teams() or {}) do n=n+1 if not t.ai then h=h+1 end end return n..","..h';
  let text = null;
  if (ctx.drvTeams) return ctx.drvTeams();
  try { text = (await G.rpc(ctx.cfg, ctx.inst, ctx.info, "lua.eval", { target: "mod", mod: "va-probe", code }, { waitSec: 8 })).result?.text; }
  catch {
    const v = await G.runSequence(ctx.cfg, ctx.inst, ctx.info, [`lua.eval @va-probe ${code}`], { waitSec: 20 });
    text = G.verbLuaResult(v.lines).text;
  }
  const m = /(\d+),(\d+)/.exec(String(text ?? ""));
  return m ? { n: Number(m[1]), humans: Number(m[2]) } : null;
}

/**
 * Main menu, ready for input. The menu takes input ~36 s after process start and a CPU-vs-CPU demo match starts ~58 s
 * without input: the flow waits until the menu is up, then moves the mouse (that counts as input and keeps the demo
 * away). If the probe already reports a match (the demo won the race), ESCAPE leaves it. Verified: probe scene menu.
 */
export async function boot(ctx, { menuAtSec = MENU_AT_SEC, readySec = 60, settleMs = MENU_SETTLE_MS } = {}) {
  return runFlow(ctx, "boot", async () => {
    ctx.mark();
    let menuReady = null;
    await step(ctx, "menu-wait", async () => {
      // The menu takes input after ~1300 rendered frames (36 s at the usual 35 fps, much later on a loaded machine where
      // the frame rate drops: keys sent at 36 s of wall time reached a half-built menu and opened the wrong screen).
      const sinceStart = () => (Date.now() - (ctx.info?.startedMs ?? ctx.t0)) / 1000;
      const left = menuAtSec - sinceStart();
      if (left > 0) await sleepMs(left * 1000);
      await until(() => { ctx.pump(); return lastFrame(ctx.all) >= MENU_FRAME || !ctx.alive(); }, 120, 1000);
      if (!ctx.alive()) return false;
      // ...and only after the front end's own ready line, plus a settle (the frame count alone passed during the loading
      // screen on an idle machine). A build that never logs it falls back to the frame count (menuReady "frames").
      if (await until(() => ctx.since(MENU_READY, 0).length > 0 || !ctx.alive(), readySec, 300)) {
        if (!ctx.alive()) return false;
        menuReady = "continue";
        await sleepMs(settleMs); // the line may be only a moment old
      } else menuReady = "frames";
      return ctx.alive();
    });
    await ctx.keys(["moveto 20 740", "wait 500"]);
    await step(ctx, "menu-scene", async () => {
      const p = ctx.probe();
      if (!(p && p.scene === "match")) {
        const ok = await until(() => { const q = ctx.probe(); return q && (q.scene === "menu" || q.scene === "match") ? q : null; }, 20);
        if (ok && ok.scene === "menu") return ok;
      }
      const p2 = ctx.probe();
      if (p2 && p2.scene === "match") { // the demo started: leave it
        await ctx.keys(["key ESCAPE", "wait 2500"]);
        return until(() => { const q = ctx.probe(); return q && q.scene === "menu" ? q : null; }, 15);
      }
      return !p2; // no probe loaded: cannot verify by scene, the menu is assumed (the next flow verifies its own result)
    });
    return { scene: ctx.probe()?.scene ?? null, menuReady };
  });
}

/** Menu -> Local Game > Quick Game > 4 Players. Verified: probe scene match and (probe hook) 4 teams, 4 human. */
export async function quickMatch(ctx, { humans = 4, matchSec = 60 } = {}) {
  return runFlow(ctx, "quick", async () => {
    ctx.mark();
    await step(ctx, "keys", async () => { await ctx.keys(["moveto 20 740", "wait 300", ...ROUTES.quick4], { waitSec: 60 }); return true; });
    const p = await step(ctx, "scene-match", () => until(() => { const q = ctx.probe(); return q && q.scene === "match" ? q : null; }, matchSec));
    await sleepMs(1500);
    const tc = await teamCounts(ctx);
    await step(ctx, "teams", async () => tc && tc.n === humans && tc.humans === humans);
    return { scene: p.scene, teams: tc };
  });
}

/**
 * Menu -> Local Game > Versus > Deathmatch with 2 human teams (CUSTOM.steps), a checkpoint shot after every step (the
 * screen must not be black and must differ from the previous checkpoint). Verified: probe scene match, 2 teams, 2 human.
 */
export async function customMatch(ctx, { humans = 2, matchSec = 60, steps = CUSTOM.steps } = {}) {
  return runFlow(ctx, "custom", async () => {
    ctx.mark();
    await step(ctx, "route-known", async () => Array.isArray(steps) && steps.length > 0);
    await ctx.keys(["moveto 20 740", "wait 300"], { waitSec: 30 });
    let prev = null;
    for (let i = 0; i < steps.length; i++) {
      const st = steps[i], last = i === steps.length - 1;
      await step(ctx, st.name, async () => {
        await ctx.keys(st.keys, { waitSec: 90 });
        if (last) return true; // the checkpoint of the last step is the match itself (scene-match below)
        const shot = await ctx.grab(`c${i + 1}-${st.name}`);
        if (!shot.img || P.isBlack(shot.img)) return false;
        const changed = !prev || P.diff(prev, shot.img) > 1;
        prev = shot.img;
        return changed;
      });
    }
    const p = await step(ctx, "scene-match", () => until(() => { const q = ctx.probe(); return q && q.scene === "match" ? q : null; }, matchSec));
    await sleepMs(1500);
    const tc = await teamCounts(ctx);
    await step(ctx, "teams", async () => tc && tc.humans === humans && tc.n === humans);
    return { scene: p.scene, teams: tc };
  });
}

/** Screen-change test (mean abs channel difference, sampled): the animated menu background alone stays under ~15. */
export const CHANGED = 22, SETTLED = 20;

/**
 * Send one key list that should change the screen, wait until it has (poll a shot every ~1 s, up to `maxSec`), then until
 * two shots in a row agree (the transition finished). Returns the settled image, or null when the screen never changed.
 * `grab` failures (black frames during loads) count as "not settled yet".
 */
export async function act(ctx, keys, { maxSec = 40, expect = "change", name = "act" } = {}) {
  const before = (await ctx.grab(`${name}-0`)).img;
  await ctx.keys(keys, { waitSec: 60 });
  if (expect !== "change" || !before) return before;
  const end = Date.now() + maxSec * 1000;
  let changed = false, prev = null;
  while (Date.now() < end) {
    await sleepMs(700);
    const img = (await ctx.grab(`${name}-1`)).img;
    if (!img || P.isBlack(img)) { prev = null; continue; }
    if (!changed) { if (P.diff(before, img) > CHANGED) { changed = true; prev = img; } continue; }
    if (prev && P.diff(prev, img) < SETTLED) return img;
    prev = img;
  }
  return null;
}

/** Log lines that verify a step on top of the screen change (STEP_LOG[key] is looked for since the step began). */
export const STEP_LOG = { online: /ProxyHandleMessage: xo\.msgReqOnlineMainScreen/ };

/** Run [name, keys, logKey?] steps through act(); each must change the screen, and show its STEP_LOG line when given. */
export async function actSteps(ctx, steps, prefix, { logSec = 15 } = {}) {
  for (const [name, keys, logKey] of steps) {
    await step(ctx, `${prefix}-${name}`, async () => {
      const from = ctx.mark();
      if (!(await act(ctx, keys, { name: `${prefix}-${name}` }))) return false;
      if (!logKey) return true;
      return !!(await until(() => ctx.since(STEP_LOG[logKey], from).length > 0, logSec, 300));
    });
  }
}

const STATE_HOSTED = /\[net\] state WaitingSimChannel -> WaitingGameStart/;

/** Boot keys for the instance's team slot (A..D) into the NETWORK GAME submenu; each step verified by a screen change. */
export async function netBoot(ctx, slot) {
  return runFlow(ctx, "net-boot", async () => {
    ctx.mark();
    const steps = ROUTES.bootNet[slot];
    await step(ctx, "known-slot", async () => !!steps);
    await ctx.keys(["moveto 20 740", "wait 300"], { waitSec: 30 });
    await actSteps(ctx, steps, "boot");
    return {};
  });
}

/** Host: Create Match -> lobby. Verified: net state WaitingSimChannel -> WaitingGameStart on the host. */
export async function netHost(ctx, { sec = 75 } = {}) {
  return runFlow(ctx, "net-host", async () => {
    ctx.mark();
    await step(ctx, "keys", async () => { await ctx.keys(ROUTES.host, { waitSec: 120 }); return true; });
    await step(ctx, "lobby", () => until(() => ctx.since(STATE_HOSTED).length > 0, sec));
    return {};
  });
}

/** Join: Custom Match -> first result. Verified: the same net state line on the joiner. */
export async function netJoin(ctx, { sec = 75 } = {}) {
  return runFlow(ctx, "net-join", async () => {
    ctx.mark();
    await step(ctx, "keys", async () => { await ctx.keys(ROUTES.join, { waitSec: 120 }); return true; });
    await step(ctx, "lobby", () => until(() => ctx.since(STATE_HOSTED).length > 0, sec));
    return {};
  });
}

// Lobby look (half-scale coordinates, ported from e2e.ps1): own and other teams' ready icons at x=333, y=95/127/161/195
// (orange = ready, purple = not ready or an empty slot); the grenade (ready) button at (515, 299) is yellow when focused.
export const LOBBY = { rowsX: 333, rowsY: [95, 127, 161, 195], grenade: [515, 299] };

/** Classify a lobby frame: {rows, orange, lobby, grenade}. `lobby` is true when all four icon rows are orange or purple. */
export function lobbyLook(img) {
  const rows = LOBBY.rowsY.map((y) => P.pixelClass(P.sample640(img, LOBBY.rowsX, y)));
  return {
    rows,
    orange: rows.filter((r) => r === "orange").length,
    // an icon sample can land on a highlight (a purple icon read as "other"): the lobby look needs at least two icon rows
    lobby: rows.filter((r) => r === "orange" || r === "purple").length >= 2,
    grenade: P.pixelClass(P.sample640(img, LOBBY.grenade[0], LOBBY.grenade[1])),
  };
}

const LEFT_LOBBY = /\[net\] state WaitingGameStart\(lobby\) ->/;

/**
 * Ready up: walk the focus to the grenade button (DOWN), then RETURN. Verified: the number of orange ready icons goes up
 * or the net state leaves the lobby (match loading). A results screen in the way is dismissed (RETURN, then ESCAPE).
 */
export async function readyUp(ctx, { maxSteps = 8 } = {}) {
  return runFlow(ctx, "ready", async () => {
    ctx.mark();
    const left0 = () => ctx.since(LEFT_LOBBY).length;
    let dismissed = 0, final = null;
    await step(ctx, "ready-icon", async () => {
      for (let i = 0; i < maxSteps; i++) {
        if (left0() > 0) { final = "loading"; return true; }
        const shot = await ctx.grab(`ready${i}`);
        if (!shot.img || P.isBlack(shot.img)) { await sleepMs(1000); continue; }
        const look = lobbyLook(shot.img);
        if (!look.lobby) {
          if (++dismissed > 2) return false;
          await ctx.keys([`key ${dismissed === 1 ? "RETURN" : "ESCAPE"}`, "wait 3000"]);
          continue;
        }
        if (look.grenade === "yellow") {
          const before = look.orange;
          await ctx.keys(["key RETURN", "wait 2500"]);
          if (left0() > 0) { final = "loading"; return true; }
          const after = lobbyLook((await ctx.grab(`ready${i}b`)).img || shot.img);
          if (after.orange > before) { final = "ready"; return true; }
          return false;
        }
        await ctx.keys(["key DOWN", "wait 1200"]);
      }
      return false;
    });
    return { result: final };
  });
}

/** Results screen ("<team> wins the match!") up: dismiss it (RETURN, then ESCAPE) until the lobby look returns. */
export async function dismissResults(ctx) {
  return runFlow(ctx, "results", async () => {
    await step(ctx, "dismiss", async () => {
      for (let k = 0; k < 3; k++) {
        const shot = await ctx.grab(`res${k}`);
        if (shot.img && lobbyLook(shot.img).lobby) return true;
        await ctx.keys([`key ${k === 0 ? "RETURN" : "ESCAPE"}`, "wait 3000"]);
      }
      return false;
    });
    return {};
  });
}

/** Leave an unwanted match (the idle demo, or a finished test match view) by ESCAPE until the probe scene is the menu. */
export async function leaveMatch(ctx) {
  return runFlow(ctx, "leave", async () => {
    await step(ctx, "menu", async () => {
      for (let k = 0; k < 3; k++) {
        const p = ctx.probe();
        if (p && p.scene === "menu") return true;
        await ctx.keys(["key ESCAPE", "wait 2500"]);
      }
      const p = ctx.probe();
      return p && p.scene === "menu";
    });
    return {};
  });
}

/** "[starthold] <holder> holds the start: <why>" lines of this instance (for example a level that is not installed). */
export const startHolds = (ctx) => ctx.since(/\[starthold\] .*holds the start/, 0).map((l) => G.logMsg(l));

/**
 * Why a LocalNet match did not start, from one instance's Melange.log lines. A start hold counts only while it is still
 * on: a hold that a later "[starthold] <holder> released" lifted (the host checks the joiner's mod list a moment before
 * the joiner publishes it, measured 0.3 s) is not the cause. Also reports a timed-out lobby member or P2P session and
 * the net abort, which is what a peer frozen during the level load (a loaded machine) looks like.
 * Returns {holds: [still-on hold messages], timeouts: [...], aborts: [...]}.
 */
export function matchStartWhy(lines) {
  const on = new Map(), timeouts = [], aborts = [];
  for (const l of lines) {
    let m = /\[starthold\] (\S+) holds the start/.exec(l);
    if (m) { on.set(m[1], G.logMsg(l)); continue; }
    m = /\[starthold\] (\S+) released/.exec(l);
    if (m) { on.delete(m[1]); continue; }
    if (/LocalNet: lobby member \S+ timed out|LocalNet: P2P session with \S+ timed out/.test(l)) timeouts.push(G.logMsg(l));
    else if (/\[net\] ===== AbortGame\(/.test(l)) aborts.push(G.logMsg(l).replace(/ from \S+ WormsMayhem\.exe\+\S+/, ""));
  }
  return { holds: [...on.values()], timeouts, aborts };
}

/** One line for a failed match start: the still-on holds first, then timeouts, then aborts, per instance. */
export function matchStartReason(byInst) {
  const parts = [];
  for (const [inst, w] of Object.entries(byInst)) {
    const x = [...w.holds.map((h) => `start held: ${h}`), ...w.timeouts.slice(0, 2), ...w.aborts.slice(0, 1)];
    if (x.length) parts.push(`${inst}: ${x.join("; ")}`);
  }
  return parts.join(" | ");
}

/** True when this instance's match is in progress by the net log: "===== match N in progress" seen since launch. */
export const matchStarted = (ctx, n = 1) => ctx.since(new RegExp(`\\[net\\] ===== match ${n} in progress`), 0).length > 0;

/**
 * Cross-lobby sighting check from one instance's Melange.log: every LocalNet peer name seen ("LocalNet: slot N is "X"")
 * must belong to `allowed` (this pair's LocalNet names), and a lobby search must list exactly the pair's own lobby
 * ("RequestLobbyList -> N lobbies", N <= 1 for a pair). Returns {ok, peers, lobbyCounts, foreign}.
 */
export function lobbyIsolation(lines, allowed) {
  const peers = new Set(), counts = [];
  for (const l of lines) {
    let m = /LocalNet: slot \d+ is "([^"]+)"/.exec(l); if (m) peers.add(m[1]);
    m = /LocalNet status: slot \d+ "([^"]+)"; peers: \[(.*)\]\s*$/.exec(l);
    if (m) { peers.add(m[1]); for (const q of m[2].matchAll(/slot \d+ (\S+) /g)) peers.add(q[1]); }
    m = /LocalNet: RequestLobbyList -> (\d+) lobbies/.exec(l); if (m) counts.push(Number(m[1]));
  }
  const foreign = [...peers].filter((n) => !allowed.includes(n));
  return { ok: foreign.length === 0 && counts.every((n) => n <= 1), peers: [...peers], lobbyCounts: counts, foreign };
}

/**
 * One LocalNet pair from launch to match start: launch both (in parallel), boot keys, host on the first instance, join on
 * the second, ready both, wait for "===== match 1 in progress" on both. Returns per-instance flow results and timings.
 * The lease must be a pair lease (or hold both instances). Nothing is killed here: the caller releases the lease before
 * the match can end.
 */
export async function localnetPair(cfg, { lease, host, join, ptMjs, shotDir, runId, readySec = 120, launched = false, deadlineSec = 180 } = {}) {
  const t0 = Date.now();
  runId = runId || `n${Date.now().toString(36)}`;
  const out = { ok: false, flow: "localnet", host, join, runId, phases: {} };
  const mark = (k) => { out.phases[k] = Date.now() - t0; };
  let infos;
  try {
    infos = launched
      ? [host, join].map((i) => G.readInfo(cfg, lease, i))
      : await Promise.all([host, join].map((i) => G.launch(cfg, { lease, inst: i, ptMjs, readySec })));
  } catch (e) { out.failed = { step: "launch", why: String(e.message || e), shot: null }; return out; }
  mark("launched");
  const H = makeCtx(cfg, host, infos[0], { runId, shotDir }), J = makeCtx(cfg, join, infos[1], { runId, shotDir });
  const fail = (r) => { out.failed = { ...r.failed, inst: r.inst, flow: r.flow }; out.steps = { [host]: H.steps, [join]: J.steps }; out.ms = Date.now() - t0; return out; };
  // boot both menus at the same time (each waits for its own menu time), then host, then join
  const slot = (i) => i.toUpperCase();
  const boots = await Promise.all([
    boot(H).then((r) => (r.ok ? netBoot(H, slot(host)) : r)),
    boot(J).then((r) => (r.ok ? netBoot(J, slot(join)) : r)),
  ]);
  for (const r of boots) if (!r.ok) return fail(r);
  mark("booted");
  const hr = await netHost(H); if (!hr.ok) return fail(hr);
  mark("hosted");
  await sleepMs(3000);
  const jr = await netJoin(J); if (!jr.ok) return fail(jr);
  mark("joined");
  await sleepMs(3000);
  // ready: joiner then host, as the host's ready starts the countdown
  const rj = await readyUp(J); if (!rj.ok) return fail(rj);
  const rh = await readyUp(H); if (!rh.ok) return fail(rh);
  mark("readied");
  const start = await until(() => matchStarted(H) && matchStarted(J), Math.max(10, deadlineSec - (Date.now() - t0) / 1000 + 60));
  mark("match");
  out.steps = { [host]: H.steps, [join]: J.steps };
  out.ms = Date.now() - t0;
  H.pump(); J.pump();
  const names = [host, join].map((i) => cfg.instances?.[i]?.name).filter(Boolean);
  out.isolation = { [host]: lobbyIsolation(H.all, names), [join]: lobbyIsolation(J.all, names) };
  if (!start) {
    let shot = null; try { shot = (await H.grab("fail-match-start")).file; } catch { /* gone */ }
    const reason = matchStartReason({ [host]: matchStartWhy(H.all), [join]: matchStartWhy(J.all) });
    out.failed = { step: "match-start", why: `match 1 did not start on both (host ${matchStarted(H)}, joiner ${matchStarted(J)})${reason ? "; " + reason : ""}`, shot, flow: "localnet" };
    return out;
  }
  if (!out.isolation[host].ok || !out.isolation[join].ok) { out.failed = { step: "isolation", why: `a foreign LocalNet peer or lobby was seen: ${JSON.stringify(out.isolation)}`, shot: null, flow: "localnet" }; return out; }
  out.ok = true;
  out.underBudget = out.ms < deadlineSec * 1000;
  return out;
}

export { BS, instDir };
