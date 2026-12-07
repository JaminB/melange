// Turn driving for a leased, launched game (validation.md 4.11): wait for the next turn in play (its team and the
// machine it is local to), select a weapon (the real panel by keys, the va-kit plan, or level.test in an Erg Test),
// fire (offline: Oasis input.drive; online: an Automation click on the active machine, then the press fallback), and
// end a turn. The proof comes from the logs: the engine's Net_*.log "LogicalWeaponManagerService::WeaponSelected :
// <name>" for a selection, the va-probe phase leaving "play" for a shot. Nothing here kills; the lease owns kill and
// restore. Every function takes a driver (realDrv, or a scripted one in the tests) and returns a plain result object
// with ok and a `why` when it did not work: a game that did not do what was asked is a result, not a throw.
//
// Input facts measured for this (va-11, 2026-11-26, Melange 0.17.0 private builds on W, A and B):
//  - Injected mouse input does not reach the game: it creates no DirectInput mouse (Automation status "mouse polls=0")
//    and the posted button messages never passed its window-message path ("focusFake=0"). `click right` did not open
//    the panel (centred cursor too) and `click left` fired 0 of 4 online turns.
//  - The default controls (Data/Tweak/DEFSAVE.XOM) bind Fire to the left mouse button only, the panel to a mouse
//    button only, Jump to SPACE, AimUp/AimDown to R/F: no keyboard key fires.
//  - A match-console SendMessage('Input.FirePressed') fires offline but is a local post: online it showed on the
//    active machine only (wormsign DESYNC at the shot, then the time-sync abort). Offline-only.
//  - The input service's button poster (0x5056b0) sends an input replicated as a key press does: the private TestInput
//    module's `va.press Input.Fire <ms>` fired 4 of 4 LocalNet turns with equal damage, Turn.Ended ticks and diverged=0.
import * as G from "./game.mjs";
import { probeLast } from "./flows.mjs";
import { sleep } from "./lease.mjs";

// ---------------------------------------------------------------- the weapon panel
/**
 * The weapon panel's 7 rows of 6 cells (cell = row * 6 + col) with each cell's WeaponNameEnum id and engine name, as
 * #1077's table (weapons::engine::kPanel) holds them; the cells are the ones the rules catalog (ld-02, src/rules/
 * fields.inc) measured. Cells 29, 39 and 40 are free (clones); 41 holds the Binoculars. Ids match the kit's plan and
 * level.test.selectWeapon. Proven cells by keys: 14 bat, 23 Super Sheep, 38 Surrender (memory notes, e2e FlagNav).
 */
export const PANEL = [
  [1, "kWeaponBazooka", 0], [13, "kWeaponHomingMissile", 1], [9, "kWeaponShotgun", 2], [26, "kWeaponPoisonArrow", 3],
  [27, "kWeaponSentryGun", 4], [28, "kWeaponSniperRifle", 5],
  [2, "kWeaponGrenade", 6], [3, "kWeaponClusterGrenade", 7], [16, "kWeaponGasCanister", 8], [6, "kWeaponHolyHandGrenade", 9],
  [7, "kWeaponBananaBomb", 10], [23, "kWeaponFatkins", 11],
  [12, "kWeaponFirePunch", 12], [11, "kWeaponProd", 13], [10, "kWeaponBaseballBat", 14], [4, "kWeaponAirstrike", 15],
  [29, "kWeaponSuperAirstrike", 16], [22, "kWeaponAlienAbduction", 17],
  [8, "kWeaponLandmine", 18], [5, "kWeaponDynamite", 19], [15, "kWeaponSheep", 20], [17, "kWeaponOldWoman", 21],
  [24, "kWeaponScouser", 22], [19, "kWeaponSuperSheep", 23],
  [14, "kWeaponFlood", 24], [25, "kWeaponNoMoreNails", 25], [20, "kWeaponStarburst", 26], [18, "kWeaponConcreteDonkey", 27],
  [21, "kWeaponFactoryWeapon", 28],
  [36, "kUtilityParachute", 30], [35, "kUtilityNinjaRope", 31], [41, "kUtilityRedbull", 32], [37, "kUtilityJetpack", 33],
  [34, "kUtilityGirder", 34], [42, "kUtilityBubbleTrouble", 35],
  [38, "kUtilitySkipGo", 36], [40, "kUtilityChangeWorm", 37], [39, "kUtilitySurrender", 38], [43, "kUtilityBinoculars", 41],
].map(([id, name, cell]) => ({ id, name, cell, row: Math.floor(cell / 6), col: cell % 6 }));

const ALIAS = { selectworm: 40, factory: 21, weaponfactory: 21, weaponfactoryweapon: 21, bat: 10, hhg: 6, holy: 6, rope: 35, banana: 7 };
/** A weapon by id (1), engine name (kWeaponBazooka) or short name (bazooka, case-insensitive). Null when unknown. */
export function weapon(w) {
  if (w === undefined || w === null || w === "") return null;
  const n = Number(w);
  if (Number.isInteger(n) && String(w).trim() !== "") return PANEL.find((p) => p.id === n) || null;
  const s = String(w).trim().toLowerCase();
  const id = ALIAS[s];
  if (id) return PANEL.find((p) => p.id === id);
  return PANEL.find((p) => p.name.toLowerCase() === s || p.name.toLowerCase().replace(/^k(weapon|utility)/, "") === s) || null;
}

/**
 * Keys that pick a panel cell: open the panel (click right), home the cursor (UP x7, LEFT x6: the panel remembers the
 * last cell), walk DOWN `row` and RIGHT `col` times, RETURN. Arrows go `gapMs` apart (250 ms proven; faster keys were
 * lost). `open: false` leaves out the click (the caller opened the panel and checked it is up).
 */
export function panelKeys(cell, { gapMs = 250, open = true } = {}) {
  const row = Math.floor(cell / 6), col = cell % 6;
  const k = open ? ["click right", "wait 1000"] : [];
  const press = (key, n) => { for (let i = 0; i < n; i++) k.push(`key ${key}`, `wait ${gapMs}`); };
  press("UP", 7); press("LEFT", 6); press("DOWN", row); press("RIGHT", col);
  k.push("key RETURN", "wait 800");
  return k;
}

// ---------------------------------------------------------------- log matchers
const SELECTED = /LogicalWeaponManagerService::WeaponSelected : (\w+)/;
/** Weapon names the engine's Net log selected, in order, with the sim stamp ("[10200] ..."). */
export function selections(lines) {
  const out = [];
  for (const l of lines) { const m = SELECTED.exec(l); if (m) out.push({ name: m[1], stamp: Number(/^\[(\d+)\]/.exec(l)?.[1] ?? NaN) }); }
  return out;
}
/** The va-kit lines of a Melange.log slice: hotseat, pick, end and Turn.Ended records with turn and tick. */
export function kitLines(lines) {
  const out = [];
  for (const l of lines) {
    if (!l.includes("[mod] va-kit @")) continue;
    let m;
    if ((m = /kit: hotseat turn (\d+) at (\d+)/.exec(l))) out.push({ k: "hotseat", turn: +m[1], tick: +m[2] });
    else if ((m = /kit: pick turn (\d+) weapon (\d+) at (\d+) -> (.*)$/.exec(l))) out.push({ k: "pick", turn: +m[1], weapon: +m[2], tick: +m[3], res: m[4].trim() });
    else if ((m = /kit: end turn (\d+) at (\d+) -> (.*)$/.exec(l))) out.push({ k: "end", turn: +m[1], tick: +m[2], res: m[3].trim() });
    else if ((m = /kit: end turn (\d+) skipped at (\d+)/.exec(l))) out.push({ k: "end-skipped", turn: +m[1], tick: +m[2] });
    else if ((m = /kit: Turn\.Ended at (\d+) turn (\d+)/.exec(l))) out.push({ k: "ended", tick: +m[1], turn: +m[2] });
    else if ((m = /kit: turn (\d+) tick (\d+) team (-?\d+) slot (-?\d+) weapon (-?\d+) plan (\S+) hp:(.*)$/.exec(l)))
      out.push({ k: "state", turn: +m[1], tick: +m[2], team: +m[3], slot: +m[4], weapon: +m[5], plan: m[6], hp: m[7].trim() });
  }
  return out;
}

// ---------------------------------------------------------------- drivers
/** The status of one probe as the scenario sees it: {scene, online, turn, team, worm, phase, localTurn, health, weaponId, seq}. */
export function brief(p) {
  if (!p) return null;
  const m = p.match || {};
  return { seq: p.seq, scene: p.scene, online: !!p.online, tick: m.tick, turn: m.turn, team: m.team, worm: m.worm, phase: m.phase ?? null,
    localTurn: !!m.localTurn, own: m.own, ai: !!m.ai, aiLocal: !!m.aiLocal, cpu: m.cpu ?? null, turnLeftMs: m.turnLeftMs, health: p.health || null, alive: p.alive || null, sudden: m.sudden === true, weapon: p.weapon ?? null, weaponId: p.weaponId ?? null };
}

// ---------------------------------------------------------------- [cpu] lines
/**
 * Melange's `[cpu]` lines (core-aiteam, Melange 0.21: the AI team facts on fallback enter/exit and takeover) as records
 * {team, owner, level, fallback, taken, event, line}. The format is read leniently, key by key, so a later wording still
 * parses: `team <n>` / `team=<n>`, `owner <key>`, `level <n>` (CPU<n> also counts), `fallback` (a bare word, `enter`/`exit`
 * around it, or `fallback=0|1|true|false`), `taken` likewise. A build without the lines gives [] and the fields stay null.
 */
export function cpuLines(lines) {
  const out = [];
  const flag = (l, k) => {
    const m = new RegExp(`\\b${k}[ =:](0|1|true|false|on|off|yes|no)\\b`, "i").exec(l);
    if (m) return /^(1|true|on|yes)$/i.test(m[1]);
    if (new RegExp(`\\b(enter|start|begin)\\w*\\s+${k}\\b|\\b${k}\\s+(enter|start|on)\\b`, "i").test(l)) return true;
    if (new RegExp(`\\b(exit|leave|end)\\w*\\s+${k}\\b|\\b${k}\\s+(exit|leave|end|off)\\b`, "i").test(l)) return false;
    return new RegExp(`\\b${k}\\b`, "i").test(l) ? true : null;
  };
  for (const l of lines) {
    const i = l.indexOf("[cpu]");
    if (i < 0) continue;
    const t = l.slice(i + 5);
    const team = /\bteam[ =:#]?(\d+)/i.exec(t);
    const owner = /\bowner[ =:]([^\s,;]+)/i.exec(t);
    const level = /\blevel[ =:](\d+)/i.exec(t) || /\bCPU(\d)\b/.exec(t);
    const ev = /\b(enter|exit|apply|applied|flip|takeover|reclaim|alive)\b/i.exec(t);
    out.push({ team: team ? +team[1] : null, owner: owner ? owner[1] : null, level: level ? +level[1] : null, fallback: flag(t, "fallback"), taken: flag(t, "taken"), event: ev ? ev[1].toLowerCase() : null, line: t.trim().slice(0, 240) });
  }
  return out;
}
/** The latest [cpu] facts of one team ({owner, level, fallback, taken}, null fields when no line said so). */
export function cpuFacts(lines, team) {
  const f = { owner: null, level: null, fallback: null, taken: null, lines: 0 };
  for (const r of cpuLines(lines)) {
    if (r.team !== team) continue;
    f.lines++;
    for (const k of ["owner", "level", "fallback", "taken"]) if (r[k] !== null) f[k] = r[k];
  }
  return f;
}

/** The real driver of one launched instance (cfg, inst, info from game.mjs resolveTarget). */
export function realDrv(cfg, inst, info) {
  return {
    inst,
    keys: async (lines, { waitSec = 60 } = {}) => {
      const r = await G.runSequence(cfg, inst, info, lines, { waitSec });
      if (r.found === false) throw new Error(`${inst}: keys not run (${r.error || "marker not seen"})`);
      return r;
    },
    rpc: async (method, params, { waitSec = 8, timeoutMs = 10000 } = {}) => (await G.rpc(cfg, inst, info, method, params, { waitSec, timeoutMs })).result,
    probe: () => probeLast(cfg, info),
    mark: () => G.takeMark(cfg, inst, info),
    net: (mark) => G.readLogs(cfg, inst, info, { since: mark, src: "net", limit: 5000 }).lines,
    log: (mark) => G.readLogs(cfg, inst, info, { since: mark, src: "melange", limit: 20000 }).lines,
    alive: () => { try { process.kill(info.pid, 0); return true; } catch (e) { return e.code === "EPERM"; } },
    sleep,
  };
}

async function poll(drv, pred, sec, everyMs = 300) {
  const end = Date.now() + sec * 1000;
  for (;;) {
    const v = await pred();
    if (v) return v;
    if (Date.now() >= end || (drv.alive && !drv.alive())) return null;
    await drv.sleep(everyMs);
  }
}

/** Lua in the instance's UI state: the weapon panel's open flag from wum.game.ui() (null when the build has no ui read). */
async function panelOpen(drv) {
  try {
    const r = await drv.rpc("lua.eval", { target: "client", code: "local u = wum.game.ui() if not u then return 'nil' end return tostring(u.weaponPanel)" }, { waitSec: 3, timeoutMs: 4000 });
    const t = String(r?.text ?? "").replace(/"/g, "");
    return t === "true" ? true : t === "false" ? false : null;
  } catch { return null; }
}

// ---------------------------------------------------------------- wait
/**
 * The next turn in play over one or more instances (a pair lease passes both): a probe status with phase "play", a turn
 * number above `after` (when given), the team asked (when given) and, online, the machine that plays it. A human turn
 * counts on the machine whose probe says localTurn; an AI turn (va-probe 0.3.0 `ai`) on the machine whose probe says
 * `aiLocal` (offline: the one machine; online: the owner, or a takeover successor: probe V10 found the old waiter
 * skipped CPU turns whose team carried a member's name). `ai`: "include" (default) | "exclude" (human turns only, the
 * old behaviour) | "only". An AI turn's result has ai: true, localTurn: true (local to `local`) and the team's AI facts:
 * owner, level, fallback, taken from the probe's `cpu` object and the latest `[cpu]` lines of that machine's Melange.log
 * (`cpuLog(inst)` in the driver; both may be absent before core-aiteam: the fields are then null).
 * Returns {ok, turn, team, worm, local, online, localTurn, ai, owner, level, fallback, taken, byInst} or {ok:false, why}.
 */
export async function waitTurn(drvs, { after = null, team = null, local = null, sec = 90, ai = "include" } = {}) {
  let last = null;
  const hit = await poll(drvs[0], async () => {
    const by = {};
    for (const d of drvs) by[d.inst] = brief(d.probe());
    last = by;
    for (const d of drvs) {
      const b = by[d.inst];
      if (!b || b.scene !== "match" || b.phase !== "play") continue;
      const isAi = !!b.ai;
      const here = isAi ? b.aiLocal : b.localTurn;
      if (!here) continue;
      if (isAi && ai === "exclude") continue;
      if (!isAi && ai === "only") continue;
      if (after !== null && !(b.turn > after)) continue;
      if (team !== null && b.team !== team) continue;
      if (local && d.inst !== local) continue;
      return { inst: d.inst, b, by, d };
    }
    return null;
  }, sec, 400);
  if (!hit) return { ok: false, why: `no ${ai === "only" ? "AI " : ai === "exclude" ? "human " : ""}turn in play${after !== null ? ` after turn ${after}` : ""}${team !== null ? ` for team ${team}` : ""}${local ? ` local to ${local}` : ""} within ${sec} s`, byInst: last };
  const b = hit.b;
  const res = { ok: true, turn: b.turn, team: b.team, worm: b.worm, local: hit.inst, online: b.online, localTurn: true, ai: !!b.ai, byInst: hit.by };
  if (b.ai) {
    let f = { owner: null, level: null, fallback: null, taken: null, lines: 0 };
    try { if (hit.d.log) f = cpuFacts(hit.d.log(hit.d.cpuMark ?? null), b.team); } catch { /* no log: probe fields only */ }
    const c = b.cpu || {};
    res.owner = f.owner ?? c.owner ?? null;
    res.level = f.level ?? c.level ?? null;
    res.fallback = f.fallback ?? c.fallback ?? null;
    res.taken = f.taken ?? c.taken ?? null;
    res.cpuLines = f.lines;
  }
  return res;
}

// ---------------------------------------------------------------- select
/**
 * Select a weapon on the active machine. via:
 *  - panel: the real weapon panel by keys (click right, home, arrows 250 ms apart, RETURN), on the machine whose turn it
 *    is; when wum.game.ui() can tell, the arrows are sent only once the panel is open.
 *  - kit: the va-kit plan already picked it (Weapon.DelayedPanelChanged 10 ticks after the hot seat, every peer): waits
 *    for the kit's pick line of the latest hot seat and checks it picked this weapon.
 *  - testapi: level.test.selectWeapon (offline Erg Test matches only).
 * Verified: a new Net log "WeaponSelected : <name>" (panel, testapi) or the latest one (kit), and the probe's weaponId.
 */
export async function select(drv, { weapon: w, via = "panel", sec = 15, gapMs = 250, opener = "auto" } = {}) {
  const wp = weapon(w);
  if (!wp) return { ok: false, why: `unknown weapon '${w}' (an id, kWeapon<Name> or a short name such as bazooka)` };
  const res = { ok: false, inst: drv.inst, via, weapon: wp.name, id: wp.id, cell: wp.cell };
  const p0 = brief(drv.probe());
  res.turn = p0?.turn ?? null;
  if (via === "kit") {
    const pick = await poll(drv, async () => {
      const k = kitLines(drv.log(null));
      const hs = k.filter((x) => x.k === "hotseat").pop();
      if (!hs) return null;
      return k.filter((x) => x.k === "pick" && x.turn === hs.turn).pop() || null;
    }, sec);
    if (!pick) return { ...res, why: `no kit pick line for the latest hot seat within ${sec} s (is va-kit on with a weapon in its plan?)` };
    res.kit = pick;
    if (pick.weapon !== wp.id || pick.res !== "ok") return { ...res, why: `the kit picked weapon ${pick.weapon} (-> ${pick.res}), not ${wp.id}` };
    const sel = await poll(drv, async () => selections(drv.net(null)).pop()?.name === wp.name || null, sec);
    res.netSelected = selections(drv.net(null)).pop() || null;
    if (!sel) return { ...res, why: `the Net log's latest WeaponSelected is ${res.netSelected?.name ?? "none"}, not ${wp.name}` };
  } else if (via === "panel" || via === "testapi") {
    const mark = drv.mark();
    if (via === "testapi") {
      try { res.api = await drv.rpc("level.test.selectWeapon", { weapon: wp.id }); }
      catch (e) { return { ...res, why: `level.test.selectWeapon: ${e.message || e} (an Erg Test match only)` }; }
    } else {
      if (p0 && p0.scene === "match" && p0.phase !== "play") return { ...res, why: `the turn is not in play on ${drv.inst} (phase ${p0.phase})` };
      if (p0 && p0.online && !p0.localTurn) return { ...res, why: `${drv.inst} is not the active machine (localTurn false)` };
      // Open: the right click first (the player's route). The game reads the mouse without DirectInput on current builds
      // (Automation's status: mouse polls=0, no DI mouse device), so an injected click may not arrive; offline the panel's
      // own open message is then posted through the match console (Input.OpenPanelPressed, what the click posts). The
      // navigation and the pick are always real keys. Online there is no console: use --via kit.
      res.opener = "click";
      if (opener !== "console") {
        await drv.keys(["click right", "wait 1000"]);
        res.panelOpen = await panelOpen(drv);
        if (res.panelOpen === false) { await drv.sleep(600); res.panelOpen = await panelOpen(drv); }
      }
      if (opener === "console" || (res.panelOpen === false && !p0?.online && opener === "auto")) {
        res.opener = "console";
        try { await drv.rpc("lua.eval", { target: "match", code: "SendMessage('Input.OpenPanelPressed')" }); }
        catch (e) { return { ...res, why: `opening the panel through the match console: ${e.message || e}` }; }
        await drv.sleep(500);
        res.panelOpen = await panelOpen(drv);
      }
      if (res.panelOpen === false) return { ...res, why: `the weapon panel did not open (${res.opener}${p0?.online ? "; online the injected click is the only opener: use --via kit" : ""}); no arrows sent` };
      await drv.keys(panelKeys(wp.cell, { gapMs, open: false }), { waitSec: 60 });
    }
    const got = await poll(drv, async () => selections(drv.net(mark)).find((s) => s.name === wp.name) || null, sec);
    res.netSelected = selections(drv.net(mark));
    if (!got) return { ...res, why: `no "WeaponSelected : ${wp.name}" in the Net log within ${sec} s (saw ${res.netSelected.map((s) => s.name).join(", ") || "none"})` };
    res.stamp = got.stamp;
  } else return { ...res, why: `--via ${via}: panel, kit or testapi` };
  const pw = await poll(drv, async () => { const b = brief(drv.probe()); return b && b.weaponId === wp.id ? b : null; }, 4, 400);
  res.probeWeapon = pw ? pw.weapon : brief(drv.probe())?.weapon ?? null;
  res.ok = true;
  return res;
}

// ---------------------------------------------------------------- fire
/** "down:700" -> {dir: "down", n: 700}; "" -> null. */
export function parseAim(s) {
  if (!s) return null;
  const m = /^(up|down):(\d+)$/i.exec(String(s).trim());
  if (!m) throw new Error(`--aim '${s}': up:<n> or down:<n>`);
  return { dir: m[1].toLowerCase(), n: Number(m[2]) };
}

/**
 * The input for one shot. drive (offline): input.drive AimUp/AimDown for n ms, then Fire held `power` ms. click (online,
 * the vanilla input path the game's net input sends): Automation `mouse 0 <+-n>` aims (n mouse units), then
 * `click left <power>`. keys (keyboard fallback): the default controls (Data/Tweak/DEFSAVE.XOM InputEventMappingContainer)
 * bind Input.AimUp to R and Input.AimDown to F, Input.Jump to SPACE, and Input.Fire to the left mouse button only, so
 * a keyboard shot needs a key the player bound to Fire (`fireKey`).
 */
export const KEYS = { aimUp: "R", aimDown: "F", jump: "SPACE", fireSecond: "BACK" };
/**
 * console: the engine's own input messages (Input.FirePressed / Released, Input.AimDownPressed / Released) posted through
 * the match console (lua.eval target match), a press and its release `ms` apart. Offline it fires (proven on W: a
 * bazooka payload launched). Online the match console needs [LuaConsole] MatchConsoleOnline=1 on the active machine,
 * and the shot must then show on the spectator too (pt desync).
 */
export const consoleMsg = (input, phase) => `SendMessage('Input.${input}${phase}')`;
/**
 * press: the melange-private TestInput module's verb `va.press Input.<Name> <ms>` ([TestInput] Enabled=1), which posts
 * the input through the game's own button poster (0x5056b0, what a key or mouse button press calls; it sends the input
 * replicated online). The online fallback when injected clicks do not reach the game.
 */
export function shotPlan(via, { aim = null, power = 400, first = true, fireKey = null } = {}) {
  if (via === "press") {
    const keys = [];
    if (aim && first) keys.push(`va.press Input.${aim.dir === "down" ? "AimDown" : "AimUp"} ${Math.min(aim.n, 5000)}`, `wait ${Math.min(aim.n, 5000) + 300}`);
    const p = Math.max(1, Math.min(power, 5000));
    keys.push(`va.press Input.Fire ${p}`, `wait ${p + 300}`);
    return { keys };
  }
  if (via === "console") {
    const holds = [];
    if (aim && first) holds.push({ input: aim.dir === "down" ? "AimDown" : "AimUp", ms: Math.min(aim.n, 5000) });
    holds.push({ input: "Fire", ms: Math.max(1, Math.min(power, 5000)) });
    return { holds };
  }
  if (via === "drive") {
    const calls = [];
    if (aim && first) calls.push({ hold: [aim.dir === "down" ? "AimDown" : "AimUp"], ms: Math.min(aim.n, 5000) });
    calls.push({ hold: ["Fire"], ms: Math.max(1, Math.min(power, 5000)) });
    return { calls };
  }
  const keys = [];
  if (via === "keys" && !fireKey) throw new Error("no keyboard key fires by default (Input.Fire is the left mouse button): pass --fire-key <KEY> bound to Fire");
  if (aim && first) keys.push(via === "keys" ? `key ${aim.dir === "down" ? KEYS.aimDown : KEYS.aimUp} ${aim.n}` : `mouse 0 ${aim.dir === "down" ? aim.n : -aim.n}`, "wait 300");
  keys.push(via === "keys" ? `key ${fireKey} ${power}` : `click left ${power}`, "wait 300");
  return { keys };
}

const sum = (h) => (Array.isArray(h) ? h.flat().reduce((a, b) => a + (Number(b) || 0), 0) : null);

/**
 * Fire on the active machine and verify the shot by the probe's phase leaving "play" (retreat, settle, or the next
 * turn). A weapon that stays in play after a shot (shotgun: two shots; a walking sheep: the second press detonates) is
 * fired again after `refireSec`, up to `maxShots`. via: auto (drive offline, click online), drive, click or keys.
 * Returns {ok, via, shots, leftPlay: {phase, ms}, before, after, hpBefore, hpAfter}.
 */
export async function fire(drv, { via = "auto", aim = null, power = 400, refireSec = 6, maxShots = 2, sec = 30, fallback = null, force = false, fireKey = null } = {}) {
  const p0 = brief(drv.probe());
  const res = { ok: false, inst: drv.inst, via, shots: 0, before: p0 };
  if (!p0 || p0.scene !== "match") return { ...res, why: `${drv.inst} is not in a match (probe ${p0 ? p0.scene : "silent"})` };
  if (p0.phase !== "play") return { ...res, why: `the turn is not in play on ${drv.inst} (phase ${p0.phase})` };
  if (!p0.localTurn) return { ...res, why: `${drv.inst} is not the active machine` };
  if (!force && p0.weaponId == null) return { ...res, why: `the active worm holds no weapon (select one first; --force fires anyway)` };
  // Online the click goes first (the player's input path); on builds where injected clicks do not reach the game (W, A
  // and B on 0.17: no DirectInput mouse) the press path follows: the TestInput module's va.press, replicated as a key.
  if (via === "auto") { if (p0.online && fallback === null) fallback = "press"; via = p0.online ? "click" : "drive"; }
  res.via = via;
  if (p0.online && via === "drive") return { ...res, why: "input.drive works in offline matches only: use --via click, keys or console" };
  // A shot that does not leave play goes again by the fallback path (online: the keyboard, when injected clicks do not
  // reach the game), aimed again: the failed path's aim did not arrive either.
  if (fallback && fallback !== via) maxShots = Math.max(maxShots, 2);
  res.hpBefore = sum(p0.health);
  const t0 = Date.now();
  let path = via, aimed = false;
  const shoot = async () => {
    if (res.shots > 0 && fallback && fallback !== path && path === via) { path = fallback; res.fallbackUsed = fallback; aimed = false; }
    const pl = shotPlan(path, { aim, power, first: !aimed, fireKey });
    aimed = true;
    if (pl.holds) {
      for (const h of pl.holds) {
        for (const [ph, wait] of [["Pressed", h.ms], ["Released", 200]]) {
          let r;
          try { r = await drv.rpc("lua.eval", { target: "match", code: consoleMsg(h.input, ph) }); }
          catch (e) { throw new Error(`match console ${h.input}${ph}: ${e.message || e}`); }
          if (r && r.ok === false) throw new Error(`match console ${h.input}${ph}: ${r.text}`);
          await drv.sleep(wait);
        }
      }
    } else if (pl.calls) {
      for (const c of pl.calls) {
        try { await drv.rpc("input.drive", c); }
        catch (e) { throw new Error(`input.drive ${c.hold[0]}: ${e.message || e}`); }
        await drv.sleep(c.ms + 200);
      }
    } else await drv.keys(pl.keys, { waitSec: 30 });
    res.shots++;
  };
  try { await shoot(); } catch (e) { return { ...res, why: String(e.message || e) }; }
  const seq0 = brief(drv.probe())?.seq ?? p0.seq;
  const left = (from) => { const b = brief(drv.probe()); return b && b.seq > from && (b.phase !== "play" || b.turn !== p0.turn) ? b : null; };
  let out = null, from = seq0;
  for (;;) {
    out = await poll(drv, async () => left(from), res.shots < maxShots ? refireSec : sec, 300);
    if (out || res.shots >= maxShots) break;
    const now = brief(drv.probe());
    if (!now || now.phase !== "play" || now.turn !== p0.turn) continue; // it left play between polls
    try { await shoot(); } catch (e) { return { ...res, why: String(e.message || e) }; }
    from = brief(drv.probe())?.seq ?? from;
  }
  if (!out) return { ...res, after: brief(drv.probe()), why: `the turn did not leave play within ${refireSec * (maxShots - 1) + sec} s after ${res.shots} shot(s): the shot did not fire` };
  res.leftPlay = { phase: out.phase, turn: out.turn, ms: Date.now() - t0, by: path };
  res.ok = true;
  return res;
}

/**
 * After a shot: wait until the turn is over on this machine (the probe's turn moved on or the phase is "none"/intro of
 * the next turn), then read the health once the probe has a fresh line. Returns {ok, after, hp}.
 */
export async function settle(drv, { turn, sec = 40 } = {}) {
  const b = await poll(drv, async () => { const x = brief(drv.probe()); return x && (x.turn !== turn || x.phase === "none" || x.phase === "intro") ? x : null; }, sec, 400);
  if (!b) return { ok: false, after: brief(drv.probe()), why: `turn ${turn} did not end within ${sec} s` };
  return { ok: true, after: b, hp: sum(b.health) };
}

// ---------------------------------------------------------------- end
/**
 * End the turn in play. via: match (offline: Timer.TurnTimedOut through the match console), testapi (level.test.endTurn,
 * Erg Test), kit (online: the kit's endAfterTicks sends it on every peer; this waits for its line), fire (a shot ends
 * the turn through the retreat timer). Verified: the probe's phase leaves play (or the kit logged Turn.Ended).
 */
export async function endTurn(drv, { via = "auto", sec = 30, power = 400, aim = null } = {}) {
  const p0 = brief(drv.probe());
  const res = { ok: false, inst: drv.inst, via, before: p0 };
  if (!p0 || p0.scene !== "match") return { ...res, why: `${drv.inst} is not in a match` };
  if (via === "auto") via = p0.online ? "kit" : "match";
  res.via = via;
  if (via === "fire") { const f = await fire(drv, { aim, power, sec }); return { ...res, ok: f.ok, fire: f, why: f.why }; }
  if (via === "kit") {
    const k0 = kitLines(drv.log(null)).filter((x) => x.k === "hotseat").pop();
    if (!k0) return { ...res, why: "no kit hot seat line: is va-kit on?" };
    const e = await poll(drv, async () => kitLines(drv.log(null)).find((x) => x.k === "ended" && x.turn === k0.turn && x.tick >= k0.tick) || null, sec, 400);
    res.kit = kitLines(drv.log(null)).filter((x) => x.turn === k0.turn && ["end", "end-skipped", "ended"].includes(x.k));
    if (!e) return { ...res, why: `the kit logged no Turn.Ended for turn ${k0.turn} within ${sec} s (no endAfterTicks in the plan?)` };
    res.ok = true; res.endedAt = e.tick;
    return res;
  }
  if (p0.phase !== "play") return { ...res, why: `the turn is not in play (phase ${p0.phase})` };
  try {
    if (via === "match") res.api = await drv.rpc("lua.eval", { target: "match", code: "SendMessage('Timer.TurnTimedOut')" });
    else if (via === "testapi") res.api = await drv.rpc("level.test.endTurn", {});
    else return { ...res, why: `--via ${via}: match, testapi, kit or fire` };
  } catch (e) { return { ...res, why: `${via}: ${e.message || e}` }; }
  if (res.api && res.api.ok === false) return { ...res, why: `${via}: ${res.api.text}` };
  const seq0 = p0.seq;
  const out = await poll(drv, async () => { const b = brief(drv.probe()); return b && b.seq > seq0 && (b.phase !== "play" || b.turn !== p0.turn) ? b : null; }, sec, 300);
  if (!out) return { ...res, after: brief(drv.probe()), why: `the turn stayed in play for ${sec} s` };
  res.ok = true; res.after = out;
  return res;
}
