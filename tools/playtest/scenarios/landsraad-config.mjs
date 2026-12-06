// landsraad-config: Landsraad lobby rules applied, locally and on both LocalNet peers, and refused by old peers
// (validation.md 6.3; gt-ld-1). Phases, each its own lease:
//
//   node landsraad-config.mjs local  --build <0.18 dist> [--inst W]       (solo)
//     1. Landsraad installed, its rules off: the quick match is vanilla (turn time, health, panel, scheme fnv recorded).
//     2. Landsraad edits Standard (Turn time 20 s, Worm health 150 by the Rules steppers; Bazooka delay 1 and Sheep
//        ammo 0 by the Weapons tab's keys); "Use these rules" on; quick match: a 20 s turn, 150 hp, the Bazooka greyed
//        on turn 1 and the Sheep absent in the real panel (docshot), WeaponSelected never names them (landsraad-weapons).
//     3. No bank leak: in ONE game session, the same document is armed for the attract demo (`rules.test demo`, a match
//        that can be left with a key, unlike a player's match, which the harness never quits), the demo is left, the
//        rules are switched off, and the next quick match must be vanilla again: equal turn time, health, panel and
//        GM.SchemeData fnv as step 1, plus the core's "put back" line.
//     4. The Sandworms card (Sandtide) with teamClockMs 60000 and a 90 s turn: wum.sim.scheme() is FETXT.Scheme.Sandworms
//        and the first team's glass empties after 60 s of its own turn ("sandtide: empty"), then its curse line.
//     5. The Kanly card: the match's round is 5:00.
//     Steps 1-5 each need a fresh match; a solo lease relaunches its game inside the watchdog's 60 s grace (killSolo).
//
//   node landsraad-config.mjs net    --build <0.18 dist> [--host A --join B]   (pair)
//     The host edits in the lobby; the joiner's view is read-only and its toast comes within 2 s of the publish; an edit
//     made right before Start holds the start (HeldFrames('rules') > 0) until the joiner re-acks; both peers apply the
//     same hash16 and fnv (and the host's applied check says ok); 6 turns where the joiner's real panel never selects a
//     disabled or delayed weapon (landsraad-weapons); pt desync PASS.
//
//   node landsraad-config.mjs compat --build <0.18 dist> --old <0.17 dist> [--host C --join D]
//     D on the old build joins C (0.18, rules on): C's start is held and its banner names D and the reason; clearing the
//     rules lets the match start, and it plays vanilla. Also: Kanly (1.4) loads on the old build.
//   node landsraad-config.mjs compat-off --build <0.18 dist> [--host C --join D]
//     D on 0.18 with [Rules] Enabled=0: held with that reason; clearing the rules plays vanilla.
//
// Common flags: --landsraad <plugin worktree> --sandtide <worktree> --kindjal <mod dir> --kanly <worktree>
//   --probe <va-probe dir> --foldspace <mod dir> --ev <evidence dir> --agent <task id>.
// The Landsraad panel is driven through its test copy (landsraad-lib.mjs: the panel's own key handler and functions).
import fs from "node:fs";
import path from "node:path";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, rulesFacts, rulesLobby, rulesApplied, probe, waitTurn, killSolo, argv, HERE, lineMs } from "./landsraad-lib.mjs";
import { panelTry, weaponsLocalTurns, weaponsNetTurns } from "./landsraad-weapons.mjs";
import { instDir, loadConfig } from "../lib/config.mjs";
import { setIni } from "../lib/game.mjs";
import { makeCtx, lobbyLook } from "../lib/flows.mjs";

const cfg = loadConfig();
const a = argv();
const EV = a.ev || path.join(HERE, "..", ".tmp", "ev");
const TMP = a.tmp || path.join(HERE, "..", ".tmp");
const AGENT = a.agent || "landsraad-config";

async function leaseOf(insts, purpose, minutes) {
  for (let i = 0; i < 60; i++) {
    const r = await pt(["lease", "--inst", insts, "--guards", "on,matchStarted", "--max-minutes", String(minutes), "--agent", AGENT, "--purpose", purpose, "--wait", "50"], { timeoutSec: 70 });
    if (r.ok) return r.lease.id;
    log("waiting for", insts, (r.reasons || [r.error]).join("; ").slice(0, 200));
  }
  throw new Error(`no lease for ${insts} in 60 tries`);
}
const melangeLines = async (L, inst, since, grep) => (await logs(L, inst, { since, src: "melange", grep, limit: 20000 })).lines;
const gameInfo = (L, inst) => JSON.parse(fs.readFileSync(`${cfg.state}/runs/${L}/${inst}/game.json`, "utf8"));

/** Match facts on the turn-1 start: turn time left, health, the scheme. */
async function turnOneFacts(L, inst, after = 0) {
  const t = await waitTurn(L, after, 120, inst);
  let p = t.ok ? t.byInst?.[inst] : await probe(L, inst);
  // the probe's line can come from the frame the turn clock is set (0 left): read it again a moment later
  for (let k = 0; k < 3 && p && !(p.turnLeftMs > 0); k++) { await sleep(1200); p = (await probe(L, inst)) || p; }
  const m = await luaTry(L, inst, "local m = wum.game.match() return m and wum.json.encode(m) or 'nil'", { mod: null });
  let match = null;
  try { match = typeof m.value === "string" ? JSON.parse(m.value) : m.value; } catch { /* nil */ }
  return { ok: t.ok, turn: t.turn, turnLeftMs: p?.turnLeftMs ?? null, health: p?.health ?? null, match, why: t.why };
}
/**
 * turnOneFacts on the match's first turn whose clock runs. A quick match's first turn sometimes runs no turn clock (the
 * probe reads 0 left the whole turn; seen in gt-st-1 and in fx-ld's rerun of this scenario, 2026-11-27) and that turn
 * takes no panel input either (the panel opens but no arrow or RETURN lands): its values and panel tries prove nothing.
 * Such turns are skipped (at most 2) and recorded as a fact; every check is then judged on the clocked turn.
 */
async function clockedTurnFacts(L, inst, c, label) {
  let v = await turnOneFacts(L, inst);
  const skipped = [];
  for (let k = 0; k < 2 && v.ok && !(v.turnLeftMs > 0); k++) {
    skipped.push(v.turn);
    log(`turn ${v.turn} runs no turn clock: judging the next turn`);
    v = await turnOneFacts(L, inst, v.turn);
  }
  if (skipped.length) c.fact(`${label}.noClockTurns`, skipped);
  return v;
}
/** A quick match from the main menu: first leaves the attract demo if it started meanwhile (about 60 s idle). */
async function quickFromMenu(L, inst) {
  let q = null;
  for (let attempt = 0; attempt < 2; attempt++) {
    // two menu readings 3 s apart: the demo may be loading when the first one is taken
    for (let k = 0, calm = 0; k < 6 && calm < 2; k++) {
      await sleep(3000);
      const p = await probe(L, inst);
      if (p?.scene !== "match") { calm++; continue; }
      calm = 0;
      log("the attract demo is running: leaving it");
      await pt(["flow", "leave", "--lease", L, "--inst", inst], { timeoutSec: 60 });
      await sleep(10000);
    }
    q = await pt(["flow", "quick", "--lease", L, "--inst", inst], { timeoutSec: 200 });
    if (q.ok) return q;
    log("quick match failed; once more from the menu:", String(q.failed?.why || q.error).slice(0, 120));
  }
  return q;
}
const allHp = (h, v) => Array.isArray(h) && h.flat().length > 0 && h.flat().every((x) => x === v);

// ================================================================ local (W)
async function local() {
  const inst = (a.inst || "W").toUpperCase();
  const c = new Checks("landsraad-config-local");
  const L = await leaseOf(inst, "landsraad config local (gt-ld-1)", 45);
  log("lease", L);
  const copy = makeTestCopy(a.landsraad, path.join(TMP, `landsraad-${L}`));
  let pid;
  try {
    const mods = [`va-probe=${a.probe}`, `landsraad=${copy}`, `sandtide=${a.sandtide}`, `kindjal=${a.kindjal}`, `kanly=${a.kanly}`].join(",");
    const d = await pt(["deploy", "--lease", L, "--build", a.build, "--profile", "solo", "--mods", mods, "--only", "va-probe,landsraad,sandtide,kindjal,kanly", "--ini", `Rules.Dir=Melange/rules-${L}`]);
    if (!c.add("deploy", d.ok, d.error || `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}`)) throw new Error("deploy");
    const boot = async () => {
      const b = await pt(["flow", "boot", "--lease", L, "--inst", inst], { timeoutSec: 240 });
      pid = gameInfo(L, inst).pid;
      await pt(["guards", "--lease", L, "--set", "freezeSec=30"], { quiet: true });
      return b;
    };
    let la = await pt(["launch", "--lease", L, "--inst", inst], { timeoutSec: 240 });
    if (!la.ok) throw new Error("launch");
    await boot();
    await lua(L, inst, LS.cleanDraft);

    // ---- 1. Landsraad off: vanilla
    let m0 = await mark(L, inst);
    let q = await quickFromMenu(L, inst);
    if (!c.add("1.quick-match", q.ok, q.failed?.why || "ok")) throw new Error("quick 1");
    const v1 = await clockedTurnFacts(L, inst, c, "1");
    const r1 = rulesFacts(await melangeLines(L, inst, m0, "\\[rules\\]"));
    const ap1 = await rulesApplied(L, inst);
    c.fact("vanilla1", { ...v1, schemeFnv: ap1?.schemeFnv });
    c.add("1.vanilla-no-rules", r1.noRules.length > 0 && r1.applied.length === 0, r1.noRules[0]?.line || "no 'no rules' line");
    c.add("1.vanilla-values", v1.ok && v1.turnLeftMs > 40000 && allHp(v1.health, 100), { turnLeftMs: v1.turnLeftMs, turnMs: v1.match?.turnMs, roundMs: v1.match?.roundMs, health: v1.health?.[0] });
    const pv1 = await panelTry(L, inst, "bazooka", { shotLabel: "1-vanilla-panel" });
    c.add("1.vanilla-bazooka-selectable", pv1.selected, `names [${pv1.names}]`);

    // ---- 2. modified Standard through the panel
    la = await killSolo(L, inst, pid);
    if (!la.ok) throw new Error("relaunch 2");
    await boot();
    await lua(L, inst, LS.cleanDraft);
    await lua(L, inst, LS.open);
    await grab(L, inst, "2-rules-before", "docshot");
    const tt = await lua(L, inst, LS.step("TurnTime", -1, 5));
    const hp = await lua(L, inst, LS.step("WormHealth", 1, 5));
    await grab(L, inst, "2-rules-after", "docshot");
    const wk = await lua(L, inst, LS.keys(["CTRL+TAB", "RBRACKET", "DOWN", "DOWN", "DOWN", "RIGHT", "RIGHT", "0"]));
    await grab(L, inst, "2-weapons-after", "docshot");
    await lua(L, inst, LS.setActive(true));
    const st2 = await lua(L, inst, LS.state);
    c.fact("draft2", st2);
    c.add("2.panel-edits", st2.scheme?.TurnTime === 20000 && st2.scheme?.WormHealth === 150 && st2.weapons?.Bazooka?.delay === 1 && st2.weapons?.Sheep?.ammo === 0 && st2.active === true,
      { turnSteps: tt, hpSteps: hp, weaponsKeys: wk, scheme: st2.scheme, weapons: st2.weapons, active: st2.active });
    await grab(L, inst, "2-use-on", "docshot");
    await lua(L, inst, LS.close);
    m0 = await mark(L, inst);
    q = await quickFromMenu(L, inst);
    if (!c.add("2.quick-match", q.ok, q.failed?.why || "ok")) throw new Error("quick 2");
    const v2 = await clockedTurnFacts(L, inst, c, "2");
    const r2 = rulesFacts(await melangeLines(L, inst, m0, "\\[rules\\]"));
    c.fact("rules2", { ...v2, applied: r2.applied, frozen: r2.frozen });
    c.add("2.applied", r2.applied.length > 0 && r2.applied[0].mode === "vanilla/FE.Scheme.Standard", r2.applied[0] || "no applied line");
    c.add("2.turn-20s", v2.ok && v2.turnLeftMs > 15000 && v2.turnLeftMs <= 20000 && v2.match?.turnMs === 20000, { turnLeftMs: v2.turnLeftMs, turnMs: v2.match?.turnMs });
    c.add("2.health-150", allHp(v2.health, 150), v2.health);
    await weaponsLocalTurns(L, inst, c, { prefix: "2.w", after: (v2.turn || 1) - 1 });

    // ---- 3. no bank leak: the same document on the attract demo, leave it, then a vanilla quick match (one session)
    la = await killSolo(L, inst, pid);
    if (!la.ok) throw new Error("relaunch 3");
    await boot();
    const doc2 = JSON.stringify({ format: "melange-rules-1", mode: st2.mode, scheme: st2.scheme, weapons: st2.weapons });
    await lua(L, inst, LS.setActive(false));
    m0 = await mark(L, inst);
    const armed = (await verb(L, inst, `rules.test demo ${doc2}`)).find((l) => l.includes("[rules] test: armed"));
    c.add("3.demo-armed", !!armed, armed || "rules.test refused");
    // the attract demo starts by itself after about a minute at the menu
    let demo = null;
    for (let i = 0; i < 40 && !demo; i++) {
      await sleep(3000);
      demo = rulesFacts(await melangeLines(L, inst, m0, "\\[rules\\]")).applied[0] || null;
    }
    c.add("3.demo-applied", !!demo && demo.hash16 === r2.applied[0]?.hash16, demo ? `${demo.hash16} fnv ${demo.fnv} (quick match 2 had ${r2.applied[0]?.hash16})` : "the demo did not start with the rules");
    await sleep(4000);
    const lv = await pt(["flow", "leave", "--lease", L, "--inst", inst], { timeoutSec: 60 });
    c.add("3.demo-left", lv.ok, lv.failed?.why || "back at the menu");
    await sleep(10000);   // the front end settles after the demo (keys sent earlier walked the wrong menus)
    q = await quickFromMenu(L, inst);
    if (!c.add("3.quick-match", q.ok, q.failed?.why || "ok")) throw new Error("quick 3");
    const v3 = await clockedTurnFacts(L, inst, c, "3");
    const r3 = rulesFacts(await melangeLines(L, inst, m0, "\\[rules\\]"));
    const ap3 = await rulesApplied(L, inst);
    c.fact("vanilla3", { ...v3, schemeFnv: ap3?.schemeFnv, restored: r3.restored, noRules: r3.noRules });
    c.add("3.next-match-vanilla", v3.ok && v3.match?.turnMs === 45000 && allHp(v3.health, 100) && v3.match?.turnMs === v1.match?.turnMs && v3.match?.roundMs === v1.match?.roundMs,
      { turnLeftMs: v3.turnLeftMs, turnMs: v3.match?.turnMs, roundMs: v3.match?.roundMs, health: v3.health?.[0], vanilla1: { turnMs: v1.match?.turnMs, roundMs: v1.match?.roundMs } });
    c.add("3.scheme-fnv-equal", !!ap1?.schemeFnv && ap1.schemeFnv === ap3?.schemeFnv, `match 1 ${ap1?.schemeFnv} vs match 3 ${ap3?.schemeFnv}; restore lines: ${r3.restored.join(" | ").slice(0, 300)}`);
    const pv3 = await panelTry(L, inst, "bazooka", { shotLabel: "3-vanilla-panel" });
    c.add("3.bazooka-selectable-again", pv3.selected, `names [${pv3.names}]`);
    // the Sheep is back in the panel too (picked by the same route on the next turn)
    const t3b = await waitTurn(L, v3.turn || 1, 120, inst);
    if (t3b.ok) { const s3 = await panelTry(L, inst, "sheep"); c.add("3.sheep-selectable-again", s3.selected, `names [${s3.names}]`); }

    // ---- 4. the Sandworms card, teamClockMs 60000, a 90 s turn
    la = await killSolo(L, inst, pid);
    if (!la.ok) throw new Error("relaunch 4");
    await boot();
    await lua(L, inst, LS.cleanDraft);
    await lua(L, inst, LS.open);
    const pm = await lua(L, inst, LS.pickMode("sandtide/sandworms"));
    // the Mode tab's own setter for a match setting, and the Rules stepper for the featured TurnTime
    const ms = await lua(L, inst, 'local ST=LANDSRAAD_DBG.ST local s=ST.setting("sandtide", "teamClockMs") local ok,why=ST.MODE.setMatch("sandtide", s, 60000) return wum.json.encode({ok=ok, why=why, decl=s and s.key})');
    const tt4 = await lua(L, inst, LS.step("TurnTime", 1, 5));
    await lua(L, inst, LS.keys(["CTRL+TAB", "CTRL+TAB"]));
    await grab(L, inst, "4-sandworms-mode", "docshot");
    await lua(L, inst, LS.setActive(true));
    const st4 = await lua(L, inst, LS.state);
    c.fact("draft4", st4);
    c.add("4.sandworms-draft", st4.mode === "sandtide/sandworms" && st4.mods?.sandtide?.teamClockMs === 60000, { pick: pm, set: ms, turnSteps: tt4, mods: st4.mods, scheme: st4.scheme });
    await lua(L, inst, LS.close);
    m0 = await mark(L, inst);
    q = await quickFromMenu(L, inst);
    if (!c.add("4.quick-match", q.ok, q.failed?.why || "ok")) throw new Error("quick 4");
    await pt(["guards", "--lease", L, "--set", "allowKills"], { quiet: true });   // the curse may anchor worms; water stays guarded
    const v4 = await turnOneFacts(L, inst);
    // wum.sim.scheme() exists in a mod's sim only (the match console has no wum): Sandtide's sim logs what it returned,
    // "sandtide: game style <wum.sim.scheme()> - ..." (mod/sim/main.lua, sandworms())
    const styleLines = (await logs(L, inst, { since: m0, src: "events", cat: "mod", mod: "sandtide", grep: "sandtide: game style" })).records.map((r) => String(r.msg));
    const simScheme = styleLines.map((l) => /game style (\S+)/.exec(l)?.[1]).filter(Boolean).pop() || null;
    const r4 = rulesFacts(await melangeLines(L, inst, m0, "\\[rules\\]"));
    c.fact("sandworms4", { ...v4, simScheme, styleLines, applied: r4.applied });
    c.add("4.sim-scheme", r4.applied[0]?.mode === "sandtide/sandworms" && simScheme === "FETXT.Scheme.Sandworms",
      `applied ${JSON.stringify(r4.applied[0])}; wum.sim.scheme() = ${simScheme} ('${styleLines.pop() || "no game style line"}')`);
    // the first team plays its whole 90 s turn: its glass empties at 60 s of its own clock
    let empty = null, curse = null, first = null;
    const t0 = Date.now();
    while (Date.now() - t0 < 160000 && !curse) {
      await sleep(4000);
      const lines = (await logs(L, inst, { since: m0, src: "events", cat: "mod", mod: "sandtide", grep: "sandtide: (turn start|empty|curse|clock)" })).records.map((r) => r.msg || r.text || JSON.stringify(r));
      first ||= lines.map((l) => /turn start team=(\d+) tick=(\d+)/.exec(l)).find(Boolean);
      empty ||= lines.map((l) => /empty team=(\d+) tick=(\d+)/.exec(l)).find(Boolean);
      curse ||= lines.map((l) => /curse team=(\d+) seq=(\d+) slots=(\S*) hold=(\d+) status=(\w+) tick=(\d+)/.exec(l)).find(Boolean);
    }
    const emptyAfterMs = first && empty ? (Number(empty[2]) - Number(first[2])) * 20 : null;
    c.fact("sandworms4.lines", { first: first?.[0], empty: empty?.[0], curse: curse?.[0], emptyAfterMs });
    c.add("4.glass-empties-at-1:00", !!empty && first && empty[1] === first[1], `team ${empty?.[1]} empty ${emptyAfterMs} ms of sim after its turn start (60 s clock + intro), line '${empty?.[0] || "none"}'`);
    c.add("4.curse", !!curse && curse[1] === empty?.[1], curse ? curse[0] : "no curse line within 160 s");

    // ---- 5. the Kanly card: a 5:00 round
    la = await killSolo(L, inst, pid);
    if (!la.ok) throw new Error("relaunch 5");
    await boot();
    await lua(L, inst, LS.cleanDraft);
    await lua(L, inst, LS.open);
    const pk = await lua(L, inst, LS.pickMode("kanly/kanly"));
    await grab(L, inst, "5-kanly-card", "docshot");
    await lua(L, inst, LS.setActive(true));
    await lua(L, inst, LS.close);
    m0 = await mark(L, inst);
    q = await quickFromMenu(L, inst);
    if (!c.add("5.quick-match", q.ok, q.failed?.why || "ok")) throw new Error("quick 5");
    const v5 = await turnOneFacts(L, inst);
    const r5 = rulesFacts(await melangeLines(L, inst, m0, "\\[rules\\]"));
    c.fact("kanly5", { ...v5, pick: pk, applied: r5.applied });
    c.add("5.kanly-round-5:00", r5.applied[0]?.mode === "kanly/kanly" && v5.match?.roundMs === 300000, { mode: r5.applied[0]?.mode, roundMs: v5.match?.roundMs, roundMsLeft: v5.match?.roundMsLeft });
  } catch (e) { log("stopped:", e.message); c.add("completed", false, e.message); }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", path.resolve(HERE, "..", "..", "..")], { timeoutSec: 120 });
  await pt(["release", "--id", L]);
  return finish(L, c, { evDir: EV });
}

// ================================================================ LocalNet pair: boot, host, join (no ready yet)
async function pairToLobby(L, host, join, c, { noIni = {} } = {}) {
  const la = await Promise.all([host, join].map((i) => pt(["launch", "--lease", L, "--inst", i, ...(noIni[i] ? ["--no-ini"] : [])], { timeoutSec: 240 })));
  if (!c.add("launch", la.every((x) => x.ok), la.map((x) => x.error || x.pid).join(" "))) return false;
  const boots = await Promise.all([host, join].map(async (i) => {
    const b = await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 240 });
    if (!b.ok) return b;
    // a failed net-boot verification on the loaded box passes when net-boot runs again (memory: never ESC at the main
    // menu to recover, rerun the flow); one retry, recorded as a fact
    let nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 240 });
    if (!nb.ok) {
      c.fact(`net-boot-retry-${i}`, nb.failed?.why || nb.error || "failed");
      nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 240 });
    }
    return nb;
  }));
  if (!c.add("net-boot", boots.every((x) => x.ok), boots.map((x) => x.failed?.why || "ok").join(" | "))) return false;
  const h = await pt(["flow", "net-host", "--lease", L, "--inst", host], { timeoutSec: 200 });
  if (!c.add("net-host", h.ok, h.failed?.why || "ok")) return false;
  await sleep(3000);
  const j = await pt(["flow", "net-join", "--lease", L, "--inst", join], { timeoutSec: 200 });
  return c.add("net-join", j.ok, j.failed?.why || "ok");
}
async function matchStarted(L, inst, sec = 150) {
  const t0 = Date.now();
  while (Date.now() - t0 < sec * 1000) { const p = await probe(L, inst); if (p?.scene === "match") return true; await sleep(2000); }
  return false;
}

// ================================================================ net (P1)
async function net() {
  const host = (a.host || "A").toUpperCase(), join = (a.join || "B").toUpperCase();
  const c = new Checks("landsraad-config-net");
  const L = await leaseOf(`${host},${join}`, "landsraad config + weapons LocalNet (gt-ld-1)", 40);
  log("lease", L);
  const copy = makeTestCopy(a.landsraad, path.join(TMP, `landsraad-${L}`));
  let desyncVerdict = null;
  try {
    const d = await pt(["deploy", "--lease", L, "--build", a.build, "--mods", `va-probe=${a.probe},foldspace=${a.foldspace},landsraad=${copy}`, "--only", "va-probe,foldspace,landsraad", "--ini", `Rules.Dir=Melange/rules-${L}`, "--ini", "LuaConsole.MatchConsoleOnline=1"]);
    if (!c.add("deploy", d.ok, d.error || "ok")) throw new Error("deploy");
    if (!(await pairToLobby(L, host, join, c))) throw new Error("lobby");
    await lua(L, host, LS.cleanDraft);
    // the host edits in the lobby: Worm health 150 (stepper), Bazooka delay 1 and Sheep off (Weapons keys), rules on
    await lua(L, host, LS.open);
    const mj = await mark(L, join), mh = await mark(L, host);
    await lua(L, host, LS.step("WormHealth", 1, 5));
    await lua(L, host, LS.keys(["CTRL+TAB", "RBRACKET", "DOWN", "DOWN", "DOWN", "RIGHT", "RIGHT", "0"]));
    await lua(L, host, LS.setActive(true));
    await grab(L, host, "host-edit", "docshot");
    await sleep(4000);
    const pub = rulesFacts(await melangeLines(L, host, mh, "\\[rules\\]")).published;
    const toasts = (await logs(L, join, { since: mj, src: "events", cat: "mod", mod: "landsraad", grep: "toast" })).records;
    const toastMsg = toasts.map((r) => ({ wall: r.wall, text: r.msg || JSON.stringify(r).slice(0, 200) }));
    const pubMs = pub.length ? pub[pub.length - 1].ms : null;
    const toastLine = (await melangeLines(L, join, mj, "\\[rules\\] lobby: rules \\w+ from")).pop();
    c.fact("toast", { published: pub, toasts: toastMsg, joinerRulesLine: toastLine });
    // the toast's own time (jsonl) against the host's publish line: both machines share the clock
    // the first host-change toast after the host's last publish (Melange.log time of day, local clock; jsonl wall time)
    const pubAt = pubMs != null ? (() => { const d0 = new Date(); d0.setHours(0, 0, 0, 0); return d0.getTime() + pubMs; })() : NaN;
    const hostToast = toasts.filter((r) => /host-changed|Host (changed|switched)/.test(String(r.msg))).map((r) => Date.parse(r.wall)).filter((t) => t >= pubAt - 100).sort((x, y) => x - y);
    const toastAt = hostToast.length ? hostToast[0] : NaN;
    const lagMs = Number.isFinite(toastAt) && Number.isFinite(pubAt) ? toastAt - pubAt : null;
    c.add("toast-within-2s", toasts.some((r) => /host-changed|Host (changed|switched)/.test(JSON.stringify(r))) && lagMs !== null && lagMs <= 2000,
      { lagMs, toast: toastMsg.pop(), published: pub.pop() });
    // the joiner's view: read-only, with the host's document
    await keys(L, join, "key F8;wait 1500");
    const jv = await lua(L, join, "local D=LANDSRAAD_DBG local d=D.ST.view() return wum.json.encode({readonly=D.ST.readonly(), peer=D.LOBBY.isPeer(), open=D.SHELL.isOpen(), scheme=d and d.scheme, weapons=d and d.weapons})");
    await grab(L, join, "joiner-readonly", "docshot");
    const tryEdit = await luaTry(L, join, LS.step("WormHealth", 1, 1));
    const jv2 = await lua(L, join, "local d=LANDSRAAD_DBG.ST.view() return wum.json.encode({hp=d and d.scheme and d.scheme.WormHealth})");
    c.add("joiner-readonly", jv.readonly === true && jv.peer === true && jv.scheme?.WormHealth === 150 && jv2.hp === 150, { view: jv, afterEditTry: jv2, editTry: tryEdit.ok ? tryEdit.value : tryEdit.error });
    // the joiner's Weapons tab shows the host's values: the lobby hands a peer the RESOLVED document (every weapon
    // [ammo, crate, delay]), which the grid once read as "no override" and drew the mode's base values (gt-ai, fx-ld)
    await lua(L, join, `local D=LANDSRAAD_DBG D.SHELL.selectTab("weapons") return D.SHELL.tab`);
    await sleep(1500);
    const wv = await lua(L, join, `local D=LANDSRAAD_DBG local d=D.ST.view() local function e(k) local r=D.ST.weapon(k) if not (r and d) then return nil end local a,c,dl=D.WPN.effective(d,r) return {ammo=a,crate=c,delay=dl,base=r.base,changed=D.WPN.isChanged(d,r),off=D.WPN.rowMatches(r,d,"","off"),delayed=D.WPN.rowMatches(r,d,"","delayed")} end return wum.json.encode({tab=D.SHELL.tab, bazooka=e("Bazooka"), sheep=e("Sheep"), rawBazooka=d and d.weapons and d.weapons.Bazooka, rawSheep=d and d.weapons and d.weapons.Sheep})`);
    await grab(L, join, "joiner-weapons", "docshot");
    c.add("joiner-weapons-view", wv.tab === "weapons" && wv.bazooka?.delay === 1 && wv.bazooka?.changed === true && wv.bazooka?.delayed === true &&
      wv.sheep?.ammo === 0 && wv.sheep?.changed === true && wv.sheep?.off === true, wv);
    await lua(L, join, LS.close);
    // joiner ready, then an edit on the host right before its Start: the start must hold until the joiner re-acks
    const rj = await pt(["flow", "ready", "--lease", L, "--inst", join], { timeoutSec: 120 });
    c.add("joiner-ready", rj.ok, rj.failed?.why || rj.result);
    const mh2 = await mark(L, host);
    // walk the host's lobby focus to the ready (grenade) button without pressing it
    const H = makeCtx(cfg, host, gameInfo(L, host), { runId: `${L}-focus` });
    let focused = false;
    for (let i = 0; i < 8 && !focused; i++) {
      const g = await H.grab(`focus${i}`);
      if (g.img && lobbyLook(g.img).grenade === "yellow") focused = true; else await H.keys(["key DOWN", "wait 1200"]);
    }
    c.add("host-focus-on-ready", focused, "the grenade (ready) button is focused");
    // the last edit (Turn time 45 s -> 50 s) and the host's Start right behind it, before the joiner can re-ack
    // (the panel holds the keyboard while it is open, so the same Lua call closes it right after the edit)
    await lua(L, host, LS.step("TurnTime", 1, 1).replace(/return wum\.json\.encode\(seen\)$/, "LANDSRAAD_DBG.SHELL.setOpen(false) return wum.json.encode(seen)"));
    // Start GAP ms after the edit (default 0: the Start lands about 50 ms after the edit, inside the host's 6-frame lobby
    // poll). Before fix-rules (lobby.cpp HoldReason reads the draft every frame) a Start that early left the lobby on the
    // previous document with no hold (gt-ld-1 run 4: 46 ms, the edit was dropped). --gap-ms 300 is the old variant.
    await sleep(Number(a["gap-ms"] ?? 0));
    await H.keys(["key RETURN"], { waitSec: 20 });
    let held = null, maxHeld = 0;
    for (let i = 0; i < 10; i++) {
      const s = await rulesLobby(L, host);
      if (!s || !s.inLobby) break;
      if (s.heldFrames > maxHeld) { maxHeld = s.heldFrames; held = s; }
      await sleep(200);
    }
    const started = await matchStarted(L, host, 150) && await matchStarted(L, join, 60);
    const hl = rulesFacts(await melangeLines(L, host, mh2, "\\[rules\\]|\\[starthold\\]"));
    const holdLines = (await melangeLines(L, host, mh2, "\\[starthold\\] rules|start was attempted")).slice(0, 6);
    c.fact("hold", { rulesLobby: held, maxHeld, waiting: hl.waiting, agreed: hl.agreed, published: hl.published, holdLines });
    const lastPub = hl.published[hl.published.length - 1]?.hash16, lastAgreed = hl.agreed[hl.agreed.length - 1]?.hash16;
    c.add("start-held-until-reack", maxHeld > 0 && !!lastPub && lastAgreed === lastPub,
      { heldFrames: maxHeld, why: held?.why, waiting: hl.waiting.map((w) => w.why).slice(-2), agreed: lastAgreed, published: lastPub, holdLines });
    if (!c.add("match-started", started, "both peers in the match")) throw new Error("no match");
    await pt(["guards", "--lease", L, "--set", "allowKills"], { quiet: true });
    await sleep(5000);
    // equal applied values
    const fh = rulesFacts(await melangeLines(L, host, mh2, "\\[rules\\]")), fj = rulesFacts(await melangeLines(L, join, mj, "\\[rules\\]"));
    const ah = fh.applied.pop(), aj = fj.applied.pop();
    c.fact("applied", { host: ah, join: aj, checks: fh.checks, mismatch: [...fh.mismatch, ...fj.mismatch] });
    c.add("equal-hash16-fnv", !!ah && !!aj && ah.hash16 === aj.hash16 && ah.fnv === aj.fnv && fh.mismatch.length === 0 && fj.mismatch.length === 0,
      { host: ah && `${ah.hash16} fnv ${ah.fnv}`, join: aj && `${aj.hash16} fnv ${aj.fnv}`, hostCheck: fh.checks.pop() });
    // six turns: the joiner's real panel never selects the delayed Bazooka (round 1) or the disabled Sheep; on the first
    // turn the applied values as the game shows them (both machines)
    const onFirstTurn = async (t) => {
      const by = {};
      for (const i of [host, join]) {
        const m = await luaTry(L, i, "local m = wum.game.match() return m and m.turnMs or -1", { mod: null });
        by[i] = { health: t.byInst?.[i]?.health?.[0], turnMs: m.value };
      }
      c.add("net-values", [host, join].every((i) => by[i].turnMs === 50000 && Array.isArray(by[i].health) && by[i].health.every((h) => h === 150)), by);
    };
    const played = await weaponsNetTurns(L, host, join, c, { turns: 6, onFirstTurn });
    c.add("six-turns", played >= 6, `${played} turns`);
    const ds = await pt(["desync", "--lease", L, "--turns", String(Math.max(3, played - 1))], { timeoutSec: 120 });
    desyncVerdict = ds;
    c.add("desync", ds.pass === true || ds.verdict === "PASS", { verdict: ds.verdict, pass: ds.pass, why: ds.why || ds.failures || ds.problems });
  } catch (e) { log("stopped:", e.message); c.add("completed", false, e.message); }
  await pt(["collect", "--lease", L, "--scenario", c.scenario], { timeoutSec: 120 });
  await pt(["release", "--id", L]);
  const out = await finish(L, c, { evDir: EV });
  out.desync = desyncVerdict;
  return out;
}

// ================================================================ compat (P2): an old or rules-off peer
async function compat(off) {
  const host = (a.host || "C").toUpperCase(), join = (a.join || "D").toUpperCase();
  const c = new Checks(off ? "landsraad-config-compat-off" : "landsraad-config-compat");
  const L = await leaseOf(`${host},${join}`, off ? "landsraad compat: [Rules] Enabled=0 peer (gt-ld-1)" : "landsraad compat: 0.17 peer (gt-ld-1)", 30);
  log("lease", L);
  const copy = makeTestCopy(a.landsraad, path.join(TMP, `landsraad-${L}`));
  try {
    const mods = [`va-probe=${a.probe}`, `foldspace=${a.foldspace}`, `landsraad=${copy}`, `kanly=${a.kanly}`].join(",");
    const d = await pt(["deploy", "--lease", L, "--build", a.build, "--mods", mods, "--only", "va-probe,foldspace,landsraad,kanly", "--ini", `Rules.Dir=Melange/rules-${L}`]);
    if (!c.add("deploy", d.ok, d.error || "ok")) throw new Error("deploy");
    const noIni = {};
    if (off) {
      const f = `${instDir(cfg, join)}/Melange.ini`;
      fs.writeFileSync(f, setIni(fs.readFileSync(f, "utf8"), "Rules", "Enabled", "0"));
      noIni[join] = true;
    } else {
      // the old peer: the private v0.17.0 build on the joiner only (copied while its game is closed, as pt deploy does)
      for (const n of ["melange.asi", "Melange.pdb", "Melange.exe"]) if (fs.existsSync(path.join(a.old, n))) fs.copyFileSync(path.join(a.old, n), path.join(instDir(cfg, join), n));
    }
    if (!(await pairToLobby(L, host, join, c, { noIni }))) throw new Error("lobby");
    const mh = await mark(L, host);
    await lua(L, host, LS.cleanDraft);
    await lua(L, host, LS.step("WormHealth", 1, 5));
    await lua(L, host, LS.setActive(true));
    await sleep(4000);
    const rj = await pt(["flow", "ready", "--lease", L, "--inst", join], { timeoutSec: 120 });
    const rh = await pt(["flow", "ready", "--lease", L, "--inst", host], { timeoutSec: 120 });
    c.fact("ready", { join: rj.result || rj.failed?.why, host: rh.result || rh.failed?.why });
    await sleep(6000);
    const st = await rulesLobby(L, host);
    const name = cfg.instances?.[join]?.name || join;
    const reason = off ? /has the rules turned off/ : /runs Melange 0\.17\.\d+, which can't apply rules/;
    const hl = rulesFacts(await melangeLines(L, host, mh, "\\[rules\\]|\\[starthold\\]"));
    const holdLines = (await melangeLines(L, host, mh, "\\[starthold\\] rules")).slice(-3);
    const inMatch = (await probe(L, host))?.scene === "match";
    await grab(L, host, off ? "held-banner-off" : "held-banner-017", "mtgrab");
    c.fact("held", { rulesLobby: st, waiting: hl.waiting, holdLines, inMatch });
    c.add("start-held-with-reason", !inMatch && (st?.holding === 1 || st?.heldFrames > 0) && hl.waiting.some((w) => w.why.includes(name) && reason.test(w.why)),
      { heldFrames: st?.heldFrames, holding: st?.holding, why: st?.why, waiting: hl.waiting.map((w) => w.why).slice(-1), holdLines });
    // clear the rules: the start goes ahead and the match is vanilla
    const mh2 = await mark(L, host), mj2 = await mark(L, join);
    await lua(L, host, LS.setActive(false));
    let started = await matchStarted(L, host, 60);
    if (!started) { await pt(["flow", "ready", "--lease", L, "--inst", host], { timeoutSec: 120 }); started = await matchStarted(L, host, 120); }
    const joinStarted = started && await matchStarted(L, join, 60);
    if (!c.add("cleared-match-starts", started && joinStarted, `host ${started} joiner ${joinStarted}`)) throw new Error("no match");
    const v = await turnOneFacts(L, host);
    const fh = rulesFacts(await melangeLines(L, host, mh2, "\\[rules\\]"));
    c.add("cleared-plays-vanilla", fh.applied.length === 0 && (fh.cleared.length > 0 || fh.noRules.length > 0) && allHp(v.health, 100),
      { cleared: fh.cleared[0]?.line, noRules: fh.noRules.map((x) => x.line), health: v.health?.[0], turnMs: v.match?.turnMs });
    if (!off) {
      // Kanly 1.4 on the old build: its client loaded (sandbox "loaded"), its two schemes went into the bank, no
      // warning or error names it, and the installed manifest is 1.4.0
      const kl = await melangeLines(L, join, null, "Melange 0\\.17\\.0 starting|\\[schemes\\].*kanly");
      const ev = (await logs(L, join, { src: "events", grep: "kanly", limit: 400 })).records;
      const loaded = ev.filter((r) => r.cat === "sandbox" && r.msg === "loaded" && r.data?.mod === "kanly");
      const bad = ev.filter((r) => (r.lvl === "warn" || r.lvl === "error") && /kanly/i.test(JSON.stringify(r)));
      let ver = null;
      try { ver = JSON.parse(fs.readFileSync(`${instDir(cfg, join)}/Mods/kanly/spice.json`, "utf8")).version; } catch { /* none */ }
      c.fact("old-peer-log", { lines: kl.slice(0, 10), kanlyEvents: ev.slice(0, 8).map((r) => `${r.lvl} ${r.cat} ${String(r.msg).slice(0, 120)}`) });
      c.add("old-peer-is-0.17", kl.some((l) => /Melange 0\.17\.0 starting/.test(l)), kl.find((l) => /starting/.test(l)) || "no start line");
      c.add("kanly-1.4-loads-on-0.17", ver === "1.4.0" && loaded.length > 0 && kl.some((l) => /2 from mods \(kanly\)/.test(l)) && bad.length === 0,
        { version: ver, clientLoaded: loaded.length, schemes: kl.filter((l) => /\[schemes\]/.test(l)).slice(0, 2).map((l) => l.slice(l.indexOf("[schemes]"))), warnings: bad.length });
    }
    // two vanilla turns, then the network health of the pair (an old peer has no rules contributor: report only)
    let after = 0;
    for (let n = 0; n < 2; n++) {
      const t = await waitTurn(L, after, 150);
      if (!t.ok) break;
      await pt(["turn", "fire", "--lease", L, "--inst", t.local, "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], { timeoutSec: 90 });
      for (const i of [host, join]) await pt(["turn", "settle", "--lease", L, "--inst", i, "--turn", String(t.turn), "--sec", "60"], { timeoutSec: 90, quiet: true });
      after = t.turn;
    }
    const ds = await pt(["desync", "--lease", L, "--turns", "2", "--min-ticks", "500"], { timeoutSec: 120 });
    c.fact("desync", ds);
  } catch (e) { log("stopped:", e.message); c.add("completed", false, e.message); }
  await pt(["collect", "--lease", L, "--scenario", c.scenario], { timeoutSec: 120 });
  await pt(["release", "--id", L]);
  return finish(L, c, { evDir: EV });
}

const phase = a._[0];
const run = { local, net, compat: () => compat(false), "compat-off": () => compat(true) }[phase];
if (!run) { console.error("usage: node landsraad-config.mjs local|net|compat|compat-off --build <dist> [--old <0.17 dist>] --landsraad <wt> --probe <dir> ... (see the header)"); process.exit(1); }
run().then((v) => { console.log(JSON.stringify({ ok: v.pass, scenario: v.scenario, lease: v.lease, failed: v.checks.filter((x) => !x.pass).map((x) => `${x.name}: ${x.detail}`.slice(0, 300)) })); process.exit(v.pass ? 0 : 1); },
  (e) => { log(e.stack || e); process.exit(1); });
