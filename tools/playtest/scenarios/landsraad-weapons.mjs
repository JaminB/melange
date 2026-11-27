// landsraad-weapons: weapon availability and delays from Landsraad rules, honoured by the REAL weapon panel
// (validation.md 6.4). Never the kit's Weapon.DelayedPanelChanged: the panel's own message may bypass the ammo and delay
// checks. The proof is the engine's Net log: "LogicalWeaponManagerService::WeaponSelected : <name>" must never name a
// weapon the rules disabled (ammo 0) or delayed, while a control weapon picked by the same key route does show up.
//
// The functions here are used by landsraad-config.mjs inside its matches, and by this file's own run:
//   node landsraad-weapons.mjs local --build <dist> --landsraad <plugin worktree> [--inst W]
// which leases one solo instance, sets Bazooka delay 1 and Sheep ammo 0 through the panel's key route (test copy, see
// landsraad-lib.mjs), plays a quick match and tries the panel on turns 1, 2 (refused) and 5 (round 2: Bazooka allowed).
//
// Panel route. Offline: open the panel through the match console (Input.OpenPanelPressed, what the right click posts),
// then automation arrow keys and RETURN (pt turn select --via panel --opener console). Online: the same opener on the
// active machine, the same arrow keys and RETURN; the pick itself travels by the vanilla protocol. Online the panel opens the same way: Input.OpenPanelPressed has no Released twin, so the
// TestInput module's va.press cannot post it (measured: "Input.OpenPanelPressed/Released are not registered messages");
// the match console post is local to the active machine, which is what opening a panel is (the net phase deploys
// [LuaConsole] MatchConsoleOnline=1, without which the console refuses online matches). pt desync then proves that
// nothing of it diverged the peers.
import path from "node:path";
import { pt, lua, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, waitTurn, probe, argv, HERE } from "./landsraad-lib.mjs";

/** Panel cells (row * 6 + col) of the weapons these scenarios use (lib/turns.mjs PANEL). */
export const CELL = { bazooka: [0, "kWeaponBazooka"], grenade: [6, "kWeaponGrenade"], sheep: [20, "kWeaponSheep"], hhg: [9, "kWeaponHolyHandGrenade"], shotgun: [2, "kWeaponShotgun"] };
const SELECTED = /WeaponSelected : (\w+)/;

// PANEL_CURSOR (gt-ld-1 fix, measured on the LocalNet runs of 2026-11-27): the panel is 7 rows of 6 cells and its cursor
// WRAPS at the edges, so the "home" walk below (UP x7, LEFT x6) is one full lap and leaves the cursor where it was. It
// only homes because a turn's first panel session opens on cell 0. A second session in the same turn opens on the
// weapon picked in the first one: the "home" walk then picked that weapon again (the Bazooka tries of rounds 2-3 picked
// the Shotgun, the previous control). A second session must walk from the known cell (panelTry's `from`).
function panelSeq(cell, gap = 250) {
  const k = [];
  const press = (key, n) => { for (let i = 0; i < n; i++) k.push(`key ${key}`, `wait ${gap}`); };
  press("UP", 7); press("LEFT", 6); press("DOWN", Math.floor(cell / 6)); press("RIGHT", cell % 6);
  k.push("key RETURN", "wait 900");
  return k.join(";");
}

/** Arrow keys from one panel cell to another, then RETURN. */
function stepSeq(from, to, gap = 250) {
  const k = [];
  const dr = Math.floor(to / 6) - Math.floor(from / 6), dc = (to % 6) - (from % 6);
  for (let i = 0; i < Math.abs(dr); i++) k.push(`key ${dr > 0 ? "DOWN" : "UP"}`, `wait ${gap}`);
  for (let i = 0; i < Math.abs(dc); i++) k.push(`key ${dc > 0 ? "RIGHT" : "LEFT"}`, `wait ${gap}`);
  k.push("key RETURN", "wait 900");
  return k.join(";");
}

async function panelIsOpen(lease, inst) {
  try { return String(await lua(lease, inst, "local u = wum.game.ui() return u and tostring(u.weaponPanel) or 'nil'", { mod: null })) === "true"; } catch { return null; }
}

/**
 * One try of the real panel on the machine whose turn it is: open it, walk to the weapon's cell, RETURN.
 * Returns {weapon, selected (bool), names: [WeaponSelected names on `inst` since the try], peerNames, panelOpen, shot}.
 * `peers` lists other instances whose Net log must not name it either (online: the pick travels to every peer).
 */
export async function panelTry(lease, inst, weapon, { online = false, peers = [], shotLabel = null, settleMs = 1500, control = null, from = null } = {}) {
  const [cell, name] = CELL[weapon];
  const marks = {};
  for (const i of [inst, ...peers]) marks[i] = await mark(lease, i);
  // one console post opens it (the panel is closed at a turn's start: every try ends with a pick or the turn's end)
  await lua(lease, inst, "SendMessage('Input.OpenPanelPressed')", { target: "match" }).catch(() => null);
  await sleep(500);
  const panelOpen = await panelIsOpen(lease, inst);
  let shot = null;
  if (shotLabel) shot = await grab(lease, inst, shotLabel, "docshot");
  // The try and, in the same panel session and the same key sequence (turns can be 20 s), the control: a weapon the
  // rules allow. Its WeaponSelected line proves the panel was up and took the keys while the refused cell was tried
  // (a refused RETURN leaves the panel open). No ESCAPE ever: in a match it opens the pause menu, which freezes the sim.
  const [ccell, cname] = control ? CELL[control] : [null, null];
  // the control's keys walk from the tried cell (a refused RETURN leaves the panel's cursor there): a few arrows, so
  // the try and its control fit in one 20 s turn. `from`: the cell the cursor is known to be on (see PANEL_CURSOR).
  await keys(lease, inst, (from === null ? panelSeq(cell) : stepSeq(from, cell)) + (control ? ";" + stepSeq(cell, ccell) : ""));
  await sleep(settleMs);
  const names = (await logs(lease, inst, { since: marks[inst], src: "net", grep: "WeaponSelected" })).lines.map((l) => SELECTED.exec(l)?.[1]).filter(Boolean);
  const peerNames = {};
  for (const p of peers) peerNames[p] = (await logs(lease, p, { since: marks[p], src: "net", grep: "WeaponSelected" })).lines.map((l) => SELECTED.exec(l)?.[1]).filter(Boolean);
  const selected = names.includes(name) || Object.values(peerNames).some((n) => n.includes(name));
  const controlSelected = control ? names.includes(cname) : null;
  log(`panel try ${weapon} on ${inst}: open=${panelOpen} selected=${selected} names=${names.join(",") || "-"}${control ? ` control ${control}=${controlSelected}` : ""}`);
  return { weapon, name, selected, names, peerNames, panelOpen, shot, control, controlSelected };
}

/**
 * The local weapon turns of a quick match with Bazooka delay 1 and Sheep ammo 0 (4 hot-seat teams, so turns 1-4 are
 * round 1 and turn 5 starts round 2). Adds checks to `c`. Returns the last turn played.
 */
export async function weaponsLocalTurns(lease, inst, c, { prefix = "w", after = 0 } = {}) {
  // `after`: start on the turn after it (the caller skipped a first turn that ran no clock); round 1 lasts to turn 4
  let t = await waitTurn(lease, after, 120, inst);
  if (!c.add(`${prefix}.turn1`, t.ok, t.ok ? `turn ${t.turn} team ${t.team}` : t.why)) return 0;
  // turn 1: the panel as the player sees it, then the delayed Bazooka by keys, then the control in the same panel
  const b1 = await panelTry(lease, inst, "bazooka", { shotLabel: `${prefix}-panel-turn1`, control: "grenade" });
  c.add(`${prefix}.panel-shot-turn1`, !!b1.shot && b1.panelOpen !== false, b1.shot || "no docshot");
  c.add(`${prefix}.bazooka-refused-round1`, b1.panelOpen !== false && !b1.selected && b1.controlSelected === true,
    `turn ${t.turn}: WeaponSelected names [${b1.names.join(",")}], then the control Grenade selected=${b1.controlSelected}`);
  // turn 2: the disabled Sheep's cell (the panel leaves it empty), then the control (Shotgun) in the same panel
  t = await waitTurn(lease, t.turn, 120, inst);
  if (!t.ok) { c.add(`${prefix}.turn2`, false, t.why); return 1; }
  const s2 = await panelTry(lease, inst, "sheep", { shotLabel: `${prefix}-panel-turn${t.turn}`, control: "shotgun" });
  c.add(`${prefix}.sheep-refused`, s2.panelOpen !== false && !s2.selected && s2.controlSelected === true,
    `turn ${t.turn}: names [${s2.names.join(",")}], then the control Shotgun selected=${s2.controlSelected}`);
  // round 2 (turn 5 of 4 teams): Bazooka delay 1 is over
  let last = t.turn;
  while (last < 4) { const n = await waitTurn(lease, last, 120, inst); if (!n.ok) break; last = n.turn; }
  t = await waitTurn(lease, last, 150, inst);
  if (!t.ok) { c.add(`${prefix}.turn5`, false, t.why); return last; }
  const b5 = await panelTry(lease, inst, "bazooka", { shotLabel: `${prefix}-panel-turn${t.turn}` });
  c.add(`${prefix}.bazooka-allowed-round2`, b5.selected, `turn ${t.turn}: names [${b5.names.join(",")}]`);
  return t.turn;
}

/**
 * The online weapon turns: on each turn of the JOINER, try the delayed and the disabled weapon with the real panel
 * (refused on both peers' Net logs), then pick a control weapon and fire; the host's turns pick the control weapon and
 * fire. Round 2 (from turn 3 with 2 teams) tries the Bazooka again: allowed. Returns the turns played.
 */
export async function weaponsNetTurns(lease, host, join, c, { turns = 6, prefix = "net", onFirstTurn = null } = {}) {
  let after = 0, played = 0, refusedTries = 0, joinerTurns = 0;
  const bad = [];
  for (let n = 1; n <= turns; n++) {
    const t = await waitTurn(lease, after, 150);
    if (!t.ok) { c.add(`${prefix}.turn${n}`, false, t.why); break; }
    const me = t.local, peer = me === host ? join : host, round = Math.ceil(t.turn / 2);
    log(`turn ${t.turn} (round ${round}) on ${me}`);
    if (n === 1 && onFirstTurn) await onFirstTurn(t);
    let picked = false;
    if (me === join) {
      joinerTurns++;
      if (round === 1) {
        const b = await panelTry(lease, me, "bazooka", { online: true, peers: [peer], shotLabel: `${prefix}-joiner-panel-t${t.turn}`, control: "grenade" });
        refusedTries++;
        if (b.selected) bad.push(`turn ${t.turn}: Bazooka selected in round 1`);
        c.add(`${prefix}.joiner-bazooka-refused-t${t.turn}`, b.panelOpen !== false && !b.selected && b.controlSelected === true,
          `names ${me} [${b.names}] ${peer} [${b.peerNames[peer]}], then the control Grenade selected=${b.controlSelected}`);
        picked ||= b.controlSelected;
      }
      // the Sheep (disabled) from round 2 on: a round-1 turn has no time left for a second try and its control
      const s = round >= 2 ? await panelTry(lease, me, "sheep", { online: true, peers: [peer], control: "shotgun" }) : null;
      if (s) {
      refusedTries++;
      if (s.selected) bad.push(`turn ${t.turn}: Sheep selected`);
      c.add(`${prefix}.joiner-sheep-refused-t${t.turn}`, s.panelOpen !== false && !s.selected && s.controlSelected === true,
        `names ${me} [${s.names}] ${peer} [${s.peerNames[peer]}], then the control Shotgun selected=${s.controlSelected}`);
      picked ||= s.controlSelected;
      }
      if (round >= 2) {
        // a second panel session in this turn: it opens on the Shotgun the Sheep try's control picked (PANEL_CURSOR)
        const b = await panelTry(lease, me, "bazooka", { online: true, peers: [peer], from: s?.controlSelected ? CELL.shotgun[0] : null });
        c.add(`${prefix}.joiner-bazooka-allowed-t${t.turn}`, b.selected, `round ${round}: names ${me} [${b.names}] ${peer} [${b.peerNames[peer]}]`);
        picked ||= b.selected;
      }
    }
    if (me === host && round === 2 && !c.facts.panelCursor) {
      // PANEL_CURSOR, measured: the host's turn opens the panel on cell 0; one LEFT then RETURN picks the Sniper Rifle
      // (cell 5) if the cursor wraps, the Bazooka (cell 0) if it stops at the edge. Both are allowed here.
      const m0 = await mark(lease, me);
      await lua(lease, me, "SendMessage('Input.OpenPanelPressed')", { target: "match" }).catch(() => null);
      await sleep(500);
      const open = await panelIsOpen(lease, me);
      await keys(lease, me, "key LEFT;wait 250;key RETURN;wait 900");
      await sleep(1500);
      const names = (await logs(lease, me, { since: m0, src: "net", grep: "WeaponSelected" })).lines.map((l) => SELECTED.exec(l)?.[1]).filter(Boolean);
      const wraps = names.includes("kWeaponSniperRifle") ? true : names.includes("kWeaponBazooka") ? false : null;
      c.fact("panelCursor", { turn: t.turn, open, names, wraps });
      log(`panel cursor probe on ${me}: open=${open} names=${names.join(",") || "-"} wraps=${wraps}`);
      picked = names.length > 0;
      if (!picked) { log("panel cursor probe picked nothing: no control try (the panel may still be open); fire as is"); picked = true; }
    }
    if (!picked) {
      const g = await panelTry(lease, me, "grenade", { online: true, peers: [peer] });
      if (!g.selected) log(`control pick did not show on turn ${t.turn}`);
    }
    const f = await pt(["turn", "fire", "--lease", lease, "--inst", me, "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], { timeoutSec: 90 });
    for (const i of [host, join]) await pt(["turn", "settle", "--lease", lease, "--inst", i, "--turn", String(t.turn), "--sec", "60"], { timeoutSec: 90, quiet: true });
    log(`turn ${t.turn} fired=${f.ok}`);
    after = t.turn; played++;
  }
  c.add(`${prefix}.no-disabled-or-delayed-selection`, bad.length === 0 && refusedTries > 0, bad.length ? bad.join("; ") : `${refusedTries} refused tries on ${joinerTurns} joiner turns`);
  return played;
}

// ---------------------------------------------------------------- standalone run
async function mainLocal(a) {
  const inst = (a.inst || "W").toUpperCase();
  const c = new Checks("landsraad-weapons-local");
  const lt = await pt(["lease", "--inst", inst, "--guards", "on,matchStarted", "--max-minutes", "20", "--agent", a.agent || "landsraad-weapons", "--purpose", "landsraad weapons local", "--wait", String(a.wait || 60)]);
  if (!lt.ok) { log("no lease:", JSON.stringify(lt).slice(0, 300)); process.exit(1); }
  const L = lt.lease.id;
  try {
    const copy = makeTestCopy(a.landsraad, path.join(a.tmp || path.join(HERE, "..", ".tmp"), `landsraad-${L}`));
    const d = await pt(["deploy", "--lease", L, "--build", a.build, "--profile", "solo", "--mods", `va-probe=${a.probe},landsraad=${copy}`, "--only", "va-probe,landsraad", "--ini", `Rules.Dir=Melange/rules-${L}`]);
    if (!c.add("deploy", d.ok, d.error || "ok")) throw new Error("deploy");
    await pt(["launch", "--lease", L, "--inst", inst], { timeoutSec: 240 });
    await pt(["flow", "boot", "--lease", L, "--inst", inst], { timeoutSec: 240 });
    await lua(L, inst, LS.cleanDraft);
    await lua(L, inst, LS.open);
    await lua(L, inst, LS.keys(["CTRL+TAB", "RBRACKET", "DOWN", "DOWN", "DOWN", "RIGHT", "RIGHT", "0"]));
    await lua(L, inst, LS.setActive(true));
    const st = await lua(L, inst, LS.state);
    c.add("draft", st.weapons?.Bazooka?.delay === 1 && st.weapons?.Sheep?.ammo === 0 && st.active, st);
    await grab(L, inst, "weapons-tab", "docshot");
    await lua(L, inst, LS.close);
    const q = await pt(["flow", "quick", "--lease", L, "--inst", inst], { timeoutSec: 200 });
    if (!c.add("quick-match", q.ok, q.failed?.why || "ok")) throw new Error("quick");
    await weaponsLocalTurns(L, inst, c);
  } catch (e) { log("stopped:", e.message); }
  await pt(["collect", "--lease", L, "--scenario", c.scenario]);
  await pt(["release", "--id", L]);
  const v = await finish(L, c, { evDir: a.ev });
  console.log(JSON.stringify({ ok: v.pass, lease: L, checks: c.list.length, failed: c.list.filter((x) => !x.pass).map((x) => x.name) }));
}

if (process.argv[1] && path.resolve(process.argv[1]) === path.resolve(HERE, "landsraad-weapons.mjs")) {
  const a = argv();
  if (a._[0] === "local") mainLocal(a).catch((e) => { log(e.stack); process.exit(1); });
  else { console.error("usage: node landsraad-weapons.mjs local --build <dist> --landsraad <plugin worktree> --probe <va-probe> [--inst W] [--ev <dir>]\n(the LocalNet weapon turns run inside landsraad-config.mjs net)"); process.exit(1); }
}
