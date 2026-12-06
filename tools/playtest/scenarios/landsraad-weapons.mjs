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

// TURN_BOUND (va-27 fix, measured on the gate's loaded box 2026-11-27): every pt call took 5-6 s there, so the old
// sequence (mark, open, panelIsOpen, docshot, keys: five calls) ran past the end of a 20 s turn. In the failed run the
// panel opened 9 s into turn 2 and the keys ran in turn 3, where no panel was open: no WeaponSelected at all, not even
// the control's, and the try proved nothing. Now the key sequence itself reads the turn and the panel at its first and
// its last step (the automation `lua.eval` verb, in the game's own frame). A try whose keys did not all run inside the
// turn it was opened in, with the panel up, is LATE: it counts for nothing, and the caller tries again on a later turn.
// The marks and the open run together, and the separate panelIsOpen call is gone (the sequence reads the panel).
// No ';' in this code: pt keys --seq splits on it.
const SEQ_STATE = "lua.eval local t = wum.game.turn() or {} local u = wum.game.ui() or {} return wum.json.encode({turn = t.index, phase = t.phase, panel = u.weaponPanel == true})";
function seqStates(lines) {
  const out = [];
  for (const l of lines || []) {
    const m = /\[sandbox\] lua\.eval (ok|error): ?(.*)$/.exec(l);
    if (!m) continue;
    let v = null;
    if (m[1] === "ok") { try { v = JSON.parse(m[2]); if (typeof v === "string") v = JSON.parse(v); } catch { v = null; } }
    out.push(v);
  }
  return out;
}

/**
 * One try of the real panel on the machine whose turn it is: open it, walk to the weapon's cell, RETURN.
 * Returns {weapon, selected (bool), names: [WeaponSelected names on `inst` since the try], peerNames, panelOpen, shot,
 * late, at: {start, end}}. `peers` lists other instances whose Net log must not name it either (online: the pick
 * travels to every peer). `turn`: the turn the try belongs to; `late` is true when the keys did not all run inside one
 * turn in play (that turn, when given) with the panel open (see TURN_BOUND), and then the try proves nothing.
 */
export async function panelTry(lease, inst, weapon, { online = false, peers = [], shotLabel = null, settleMs = 1500, control = null, from = null, turn = null } = {}) {
  const [cell, name] = CELL[weapon];
  const marks = {};
  // the marks (before any key) and the open together: the open selects nothing, so it may land before a mark
  await Promise.all([
    ...[inst, ...peers].map(async (i) => { marks[i] = await mark(lease, i); }),
    // one console post opens it (the panel is closed at a turn's start: every try ends with a pick or the turn's end)
    lua(lease, inst, "SendMessage('Input.OpenPanelPressed')", { target: "match" }).catch(() => null),
  ]);
  await sleep(300);
  let shot = null;
  if (shotLabel) shot = await grab(lease, inst, shotLabel, "docshot");
  // The try and, in the same panel session and the same key sequence (turns can be 20 s), the control: a weapon the
  // rules allow. Its WeaponSelected line proves the panel was up and took the keys while the refused cell was tried
  // (a refused RETURN leaves the panel open). No ESCAPE ever: in a match it opens the pause menu, which freezes the sim.
  const [ccell, cname] = control ? CELL[control] : [null, null];
  // the control's keys walk from the tried cell (a refused RETURN leaves the panel's cursor there): a few arrows, so
  // the try and its control fit in one 20 s turn. `from`: the cell the cursor is known to be on (see PANEL_CURSOR).
  // The sequence starts and ends with the turn/panel read (TURN_BOUND); the end read follows the last RETURN's wait.
  const k = await keys(lease, inst, [SEQ_STATE, (from === null ? panelSeq(cell) : stepSeq(from, cell)) + (control ? ";" + stepSeq(cell, ccell) : ""), SEQ_STATE].join(";"));
  const st = seqStates(k?.lines);
  const at = { start: st[0] ?? null, end: st.length > 1 ? st[st.length - 1] : null };
  const panelOpen = at.start ? at.start.panel === true : null;
  const inTurn = (s) => !!s && s.phase === "play" && (turn === null || s.turn === turn);
  const late = !(k?.ok && inTurn(at.start) && inTurn(at.end) && at.start.turn === at.end.turn && panelOpen === true);
  await sleep(settleMs);
  const names = (await logs(lease, inst, { since: marks[inst], src: "net", grep: "WeaponSelected" })).lines.map((l) => SELECTED.exec(l)?.[1]).filter(Boolean);
  const peerNames = {};
  for (const p of peers) peerNames[p] = (await logs(lease, p, { since: marks[p], src: "net", grep: "WeaponSelected" })).lines.map((l) => SELECTED.exec(l)?.[1]).filter(Boolean);
  const selected = names.includes(name) || Object.values(peerNames).some((n) => n.includes(name));
  const controlSelected = control ? names.includes(cname) : null;
  log(`panel try ${weapon} on ${inst}: open=${panelOpen} selected=${selected} names=${names.join(",") || "-"}${control ? ` control ${control}=${controlSelected}` : ""} keys ${JSON.stringify(at.start)} -> ${JSON.stringify(at.end)}${late ? " LATE" : ""}`);
  return { weapon, name, selected, names, peerNames, panelOpen, shot, control, controlSelected, late, at };
}

/**
 * A local try bound to its turn (TURN_BOUND): on a LATE try, wait for a turn after the one the keys ended in and try
 * again, while turns up to `lastTurn` remain. A selection of the tried weapon in ANY try, late or not, is kept in
 * `selected` (a refused weapon picked even once fails its check). Returns {t, r}.
 */
async function boundTry(lease, inst, t, weapon, opt, lastTurn, triesLog) {
  let r, anySelected = false;
  for (;;) {
    r = await panelTry(lease, inst, weapon, { ...opt, turn: t.turn, shotLabel: opt.shotLabel ? `${opt.shotLabel}${t.turn}` : null });
    anySelected ||= r.selected;
    triesLog.push({ weapon, turn: t.turn, late: r.late, selected: r.selected, controlSelected: r.controlSelected, names: r.names, at: r.at });
    if (!r.late) break;
    const ended = Math.max(t.turn, r.at.end?.turn ?? 0, r.at.start?.turn ?? 0);
    if (ended + 1 > lastTurn) break;
    log(`${weapon} try on turn ${t.turn} was LATE (keys ${JSON.stringify(r.at.start)} -> ${JSON.stringify(r.at.end)}): again on a turn after ${ended}`);
    const n = await waitTurn(lease, ended, 120, inst);
    if (!n.ok || n.turn > lastTurn) break;
    t = n;
  }
  return { t, r: { ...r, selected: anySelected } };
}

/**
 * The local weapon turns of a quick match with Bazooka delay 1 and Sheep ammo 0 (4 hot-seat teams, so turns 1-4 are
 * round 1 and turn 5 starts round 2). Adds checks to `c`. Returns the last turn played.
 */
export async function weaponsLocalTurns(lease, inst, c, { prefix = "w", after = 0 } = {}) {
  // `after`: start on the turn after it (the caller skipped a first turn that ran no clock); round 1 lasts to turn 4
  let t = await waitTurn(lease, after, 120, inst);
  if (!c.add(`${prefix}.turn1`, t.ok, t.ok ? `turn ${t.turn} team ${t.team}` : t.why)) return 0;
  const tries = [];
  // round 1 (turns 1-4): the panel as the player sees it, then the delayed Bazooka by keys, then the control in the
  // same panel. A LATE try (TURN_BOUND) is tried again on a later round-1 turn, leaving one for the Sheep.
  const B = await boundTry(lease, inst, t, "bazooka", { shotLabel: `${prefix}-panel-turn`, control: "grenade" }, 3, tries);
  t = B.t;
  const b1 = B.r;
  c.add(`${prefix}.panel-shot-turn1`, !!b1.shot && b1.panelOpen === true, b1.shot || "no docshot");
  c.add(`${prefix}.bazooka-refused-round1`, !b1.late && b1.panelOpen === true && !b1.selected && b1.controlSelected === true,
    `turn ${t.turn}: WeaponSelected names [${b1.names.join(",")}], then the control Grenade selected=${b1.controlSelected}${b1.late ? "; every try was LATE (keys outside the turn)" : ""}`);
  // a later round-1 turn: the disabled Sheep's cell (the panel leaves it empty), then the control (Shotgun) in the same panel
  t = await waitTurn(lease, Math.max(t.turn, b1.at?.end?.turn ?? 0), 120, inst);
  if (!t.ok) { c.add(`${prefix}.turn2`, false, t.why); c.fact(`${prefix}.panelTries`, tries); return 1; }
  const S = await boundTry(lease, inst, t, "sheep", { shotLabel: `${prefix}-panel-turn`, control: "shotgun" }, 4, tries);
  t = S.t;
  const s2 = S.r;
  c.add(`${prefix}.sheep-refused`, !s2.late && s2.panelOpen === true && !s2.selected && s2.controlSelected === true,
    `turn ${t.turn}: names [${s2.names.join(",")}], then the control Shotgun selected=${s2.controlSelected}${s2.late ? "; every try was LATE (keys outside the turn)" : ""}`);
  // round 2 (turn 5 of 4 teams): Bazooka delay 1 is over
  let last = Math.max(t.turn, s2.at?.end?.turn ?? 0);
  while (last < 4) { const n = await waitTurn(lease, last, 120, inst); if (!n.ok) break; last = n.turn; }
  t = await waitTurn(lease, last, 150, inst);
  if (!t.ok) { c.add(`${prefix}.turn5`, false, t.why); c.fact(`${prefix}.panelTries`, tries); return last; }
  const R = await boundTry(lease, inst, t, "bazooka", { shotLabel: `${prefix}-panel-turn` }, 8, tries);
  t = R.t;
  const b5 = R.r;
  c.add(`${prefix}.bazooka-allowed-round2`, !b5.late && b5.selected, `turn ${t.turn}: names [${b5.names.join(",")}]${b5.late ? "; every try was LATE (keys outside the turn)" : ""}`);
  c.fact(`${prefix}.panelTries`, tries);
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
