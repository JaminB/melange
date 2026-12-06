// lw-landsraad-teams.mjs: worms per team through the REAL Landsraad path, offline on W (task gt-lw-local-real,
// MASTER.md section 6 "Local W (recipe B)"). Landsraad 1.1 (plugins/landsraad on landsraad-1.1) edits `teams` in the
// rules document; the match is started by the game's own Quick Game and Versus screens, so the core's teams hook, the
// spawn solver and the restore at the VM's close run exactly as a player gets them. Each phase is its own lease:
//
//   node lw-landsraad-teams.mjs A    baseline Quick 4x4 (rules off: scheme fnv); the Teams tab (F8, Ctrl+Tab, all teams 8,
//                                    preview text, docshots); the Landsraad MCP (validate, proposal_set, propose);
//                                    Versus 2 humans 8/8; quit by the pause menu and Team Settings (no assert, x4);
//                                    Quick Game 4 teams with 8 each -> 4/4/4/4; Versus per team 8/2; rules off -> Quick
//                                    4x4 vanilla (same scheme fnv, no [teams] line)
//   node lw-landsraad-teams.mjs B    Versus 1 human + 3 CPU with 8/3/3/2 (the CPU teams play); a preset with teams saved,
//                                    reset, loaded; mode switch and a built-in preset keep doc.teams
//   node lw-landsraad-teams.mjs C    Wormsign: a Quick Game 2 players 8/8 is recorded, the recording is armed and the
//                                    Quick Game started again: the replay applies the same rules, solves the same spawns
//                                    (spawns.report digest) and compares clean
//
// Every check is a `pt verdict --check`; the verdict is written with --finish after the release. The Landsraad panel is
// driven through the test copy (landsraad-lib.mjs makeTestCopy): the real F8 key opens it, Ctrl+Tab goes through the
// panel's own key handler, and a stepper click is the same ST.TEAMS call the panel makes. The pause menu is the quit
// route (the Steam save is sandboxed by the pt profile; pt release reports save.changed).
// Flags: --out D (evidence), --build <dist>, --landsraad <plugin worktree>, --inst W, --spawns <va-spawns folder>,
// --shots <label prefix>. With Landsraad 1.2 on a 32-slot core (Melange 0.20) All teams 8 carries `slots: 32` and the
// Quick Game with 4 teams plays 8/8/8/8 in 32-mode; with Landsraad 1.1 the 0.19 expectations hold (cut to 4/4/4/4).
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, rulesApplied, probe, waitTurn, argv, HERE } from "./landsraad-lib.mjs";

const a = argv();
const PHASE = String(a._[0] || "A").toUpperCase();
const DESK = "C:/Users/Jamin/Desktop";
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = a.build || `${WT}/dist-va-lw-019`;
const LSWT = a.landsraad || `${DESK}/melange-plugins-landsraad-11`;
// --spawns: another va-spawns (the 32-slot checker of melange-private-wt-w32 for a Melange 0.20 gate)
const SPAWNS_MOD = a.spawns || `${DESK}/melange-private-wt-lw/testmods/va-spawns`;
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const INST = String(a.inst || "W").toUpperCase();
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/lw-landsraad-teams`).replace(/\\/g, "/");
const TESTENV = `${DESK}/WUMFix/testenv`;
const AGENT = a.agent || "lw-gt-lw-local-real";
const STEAM_MODS = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods";
const SAVE_DOCS = "C:/Users/Jamin/Documents/Melange/replays";
fs.mkdirSync(OUT, { recursive: true });

let L = null, c = null, copy = null, m0 = null, shotN = 0;
const arr = (x) => (Array.isArray(x) ? x : []);
// pt lua gives back the JSON-decoded value of a wum.json.encode result: an object already, or a string
const J = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const lbl = (s) => `${a.shots || "lw-gtB"}-${s}`.slice(0, 40);
// Landsraad 1.2 on a core that holds 32 worms (TEAMS.cap32) writes `slots: 32` itself when the counts of the teams that
// could start need more than 16 (offline: 4 teams), so All teams 8 is {worms 8, spawns safe, slots 32}, its preview says
// "8/8/8/8 - 32 worms" and a Quick Game with 4 teams plays 8/8/8/8 in 32-mode. Landsraad 1.1 (or a 16-slot core) keeps
// the 0.19 texts and the cut to 4/4/4/4. CAP32 is read from the test copy at the first panel use.
let CAP32 = null;
const canon = (x) => (x && typeof x === "object" && !Array.isArray(x) ? Object.fromEntries(Object.keys(x).sort().map((k) => [k, canon(x[k])])) : x);
const sameDoc = (x, y) => JSON.stringify(canon(x)) === JSON.stringify(canon(y));
const ALL8 = () => (CAP32 ? { slots: 32, spawns: "safe", worms: 8 } : { spawns: "safe", worms: 8 });
async function readCap32() {
  if (CAP32 !== null) return CAP32;
  const v = await lsj("local T=LANDSRAAD_DBG.ST.TEAMS return wum.json.encode({cap=(T.cap32 and T.cap32()) and true or false})");
  CAP32 = v?.cap === true;
  c.fact("landsraadCap32", CAP32);
  return CAP32;
}
const saveJson = (name, v) => fs.writeFileSync(`${OUT}/${PHASE}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const total = (e) => e.reduce((x, y) => x + y, 0);
const sumOf = (o) => Object.values(o || {}).reduce((x, y) => x + y, 0);
const MELANGE_LOG = `${TESTENV}/${INST}/Melange/Melange.log`;

// ---------------------------------------------------------------- lease and game
function freeGb() { const sf = fs.statfsSync("C:/"); return Math.round((sf.bavail * sf.bsize) / 1e9); }
function listing(dir) { try { return fs.readdirSync(dir).map((f) => `${f}:${fs.statSync(`${dir}/${f}`).size}`).sort().join("\n"); } catch { return ""; } }

async function begin(purpose, { kills = false, extra = [] } = {}) {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`lw-landsraad-teams-${PHASE}`);
  c.fact("freeGbAtStart", gb);
  c.fact("replaysBefore", listing(SAVE_DOCS).split("\n").length);
  fs.writeFileSync(`${OUT}/${PHASE}-replays-before.txt`, listing(SAVE_DOCS));
  for (let i = 0; i < 90 && !L; i++) {
    const r = await pt(["lease", "--inst", INST, "--guards", `on,matchStarted${kills ? ",allowKills" : ""}`, "--max-minutes", "30", "--agent", AGENT, "--purpose", purpose, "--wait", "50"], { timeoutSec: 70 });
    if (r.ok) L = r.lease.id; else log("waiting for", INST, String((r.reasons || [r.error]).join("; ")).slice(0, 160));
  }
  if (!L) throw new Error("no lease");
  log("lease", L);
  copy = makeTestCopy(LSWT, `${OUT}/landsraad-copy-${PHASE}`);
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", [`landsraad=${copy}`, `va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, ...extra.map((n) => `${n}=${STEAM_MODS}/${n}`)].join(","),
    "--only", ["landsraad", "va-spawns", "va-probe", ...extra].join(","), "--exempt", "va-spawns,va-probe", "--ini", `Rules.Dir=Melange/rules-lw-${a.rules || "gtB"}-${PHASE}`]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const la = await pt(["launch", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!la.ok) throw new Error("launch");
  const bo = await pt(["flow", "boot", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!c.add("boot", bo.ok, bo.failed?.why || "menu")) throw new Error("boot");
  m0 = await mark(L, INST);
}
async function end() {
  if (!L) return null;
  // keep the rules lines of this lease as evidence (the lease's logs are collected too)
  try {
    const lg = await logs(L, INST, { since: m0, src: "melange", grep: "\\[rules\\]|\\[teams\\]|\\[spawns\\]|ASSERT|wormsign\\] (replay|recorder)", limit: 20000 });
    fs.writeFileSync(`${OUT}/${PHASE}-melange-lines.log`, lg.lines.join("\n"));
  } catch { /* */ }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT, "--worktree", LSWT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save));
  const after = listing(SAVE_DOCS);
  fs.writeFileSync(`${OUT}/${PHASE}-replays-after.txt`, after);
  c.add("documents-replays-unchanged", after === fs.readFileSync(`${OUT}/${PHASE}-replays-before.txt`, "utf8"), `${after.split("\n").length} files`);
  const out = await finish(L, c, { evDir: OUT });
  fs.writeFileSync(`${OUT}/${PHASE}-result.json`, JSON.stringify({ lease: L, pass: out.pass, checks: c.list, facts: c.facts }, null, 1));
  const lease = L; L = null;
  return { lease, pass: out.pass };
}

const scene = async () => { const r = await luaTry(L, INST, "return wum.json.encode({wum.game.scene(), wum.game.inMatch()})", { mod: null, target: "client" }); return J(r.value); };
const rpc = async (method, params = {}) => { const r = await pt(["rpc", "--lease", L, "--inst", INST, method, JSON.stringify(params)], { timeoutSec: 60, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };
const mcp = async (name, args = {}) => {
  const r = await rpc("mcp.call", { name, arguments: args });
  const text = r?.content?.find((x) => x.type === "text")?.text || r?.error || "";
  return { isError: !!r?.isError, s: r?.structuredContent ?? (() => { try { return JSON.parse(text); } catch { return null; } })(), text };
};
const ls = (code) => lua(L, INST, code, { mod: "landsraad" });
const lsj = async (code) => { const v = await ls(code); try { return typeof v === "string" ? JSON.parse(v) : v; } catch { return v; } };
const spj = async (code) => { const r = await luaTry(L, INST, code, { mod: "va-spawns" }); return J(r.value); };
const shot = (name, via = "docshot") => grab(L, INST, lbl(name), via);
const melangeSince = async (mk, grep) => (await logs(L, INST, { since: mk, src: "melange", grep, limit: 20000 })).lines;

// ---------------------------------------------------------------- the panel (test copy)
const panelOpen = async () => (await lsj("return wum.json.encode({open=LANDSRAAD_DBG.SHELL.isOpen(), tab=LANDSRAAD_DBG.SHELL.tab})"));
async function openPanelF8() {
  // the real hotkey; the test copy's setOpen is the fallback and is recorded
  await keys(L, INST, "moveto 20 740;wait 200;key F8;wait 1500");
  let st = await panelOpen();
  if (!st.open) { c.fact("f8-fallback", true); await ls(LS.open); st = await panelOpen(); }
  return st;
}
async function teamsTab() {
  // Ctrl+Tab through the panel's own key handler (LANDSRAAD_KEY), until the Teams tab shows
  return lsj('local D=LANDSRAAD_DBG local seen={D.SHELL.tab} for i=1,8 do if D.SHELL.tab=="teams" then break end LANDSRAAD_KEY({down=true,key="TAB",ctrl=true}) seen[#seen+1]=D.SHELL.tab end return wum.json.encode({tab=D.SHELL.tab, seen=seen})');
}
const closePanel = () => ls(LS.close);
/** One stepper click on the All teams row: nil -> 4, then +-1 (what the row's + / - run). */
const CLICK_ALL = (dir) => `local D=LANDSRAAD_DBG local T=D.ST.TEAMS local _,cur=T.worms(D.ST.doc()) local ok,why=T.setAll(cur and (cur+(${dir})) or 4) local _,now=T.worms(D.ST.doc()) return wum.json.encode({ok=ok, why=why, all=now})`;
const CLICK_TEAM = (i, dir) => `local D=LANDSRAAD_DBG local T=D.ST.TEAMS local arr=T.worms(D.ST.doc()) local ok,why=T.setTeam(${i}, arr[${i}]+(${dir})) return wum.json.encode({ok=ok, why=why, arr=T.worms(D.ST.doc())})`;
const docTeams = () => lsj("return wum.json.encode({teams=LANDSRAAD_DBG.ST.doc().teams or 'none', mode=LANDSRAAD_DBG.ST.modeId(), active=LANDSRAAD_DBG.ST.isActive(), rev=LANDSRAAD_DBG.ST.rev(), prev=LANDSRAAD_DBG.ST.TEAMS.preview(LANDSRAAD_DBG.ST.doc())})");
const cleanDraft = () => lsj(LS.cleanDraft);
const useRules = (on) => ls(LS.setActive(on));
const sameJson = (x, y) => JSON.stringify(x) === JSON.stringify(y);

// ---------------------------------------------------------------- matches
const ROUTE_QUICK2 = ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key RETURN", "wait 4000", "key DOWN", "wait 500", "key RETURN", "wait 2500", "key RETURN"];
const ROUTE_VERSUS4 = ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
  "key RETURN", "wait 9000", "key RETURN", "wait 2000", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key LEFT", "wait 800", "key RETURN", "wait 3000", "key RETURN", "wait 3000", "key RETURN", "wait 3000",
  "key DOWN", "wait 700", "key DOWN", "wait 700", "key RIGHT", "wait 800", "key RETURN"];
const ROUTE_TEAMSET = ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
  "key RETURN", "wait 9000", "key RETURN", "wait 2000", "key RETURN", "wait 2000", "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 700", "key RETURN", "wait 2500"];

async function leaveDemo() {
  const s = await scene();
  if (Array.isArray(s) && s[0] === "match") { log("a match is running (the attract demo): leaving it"); await closePanel(); await pt(["flow", "leave", "--lease", L, "--inst", INST], { timeoutSec: 60 }); await sleep(8000); }
}
/** Starts a match from the main menu: kind q4 | q2 | vs2 | vs4. Returns {ok, why}. */
async function startMatch(kind) {
  await closePanel();
  await leaveDemo();
  let r;
  for (let attempt = 0; attempt < 2; attempt++) {
    if (kind === "q4") r = await pt(["flow", "quick", "--lease", L, "--inst", INST], { timeoutSec: 200 });
    else if (kind === "vs2") r = await pt(["flow", "custom", "--lease", L, "--inst", INST], { timeoutSec: 300 });
    else {
      await keys(L, INST, (kind === "q2" ? ROUTE_QUICK2 : ROUTE_VERSUS4).join(";"));
      r = { ok: false, flow: kind };
      for (let i = 0; i < 60 && !r.ok; i++) { await sleep(2000); if ((await probe(L, INST))?.scene === "match") r = { ok: true }; }
      if (!r.ok) r.failed = { why: "no match scene in 120 s" };
    }
    if (r.ok) return r;
    log(`start ${kind} failed (${r.failed?.step || ""} ${r.failed?.why || r.error || ""}): once more`);
    await keys(L, INST, "key ESCAPE;wait 2500;key ESCAPE;wait 2500");
  }
  return r;
}
/** The pause menu's Quit and its confirmation (the harness route; the save is sandboxed). */
async function quitMatch() {
  await closePanel();
  await keys(L, INST, "key ESCAPE;wait 2500");
  await keys(L, INST, "key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500");
  await keys(L, INST, "key DOWN;wait 400;key RETURN;wait 4000");
  for (let i = 0; i < 25; i++) { const s = await scene(); if (Array.isArray(s) && s[0] === "menu" && !s[1]) return true; await sleep(1000); }
  return false;
}
/** SPAWNS.check on the settled table (va-spawns), waiting for `settled`. */
async function settle(expect, maxSec = 40) {
  let r = null;
  for (let i = 0; i < maxSec * 2; i++) {
    r = await spj(`return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`);
    if (r && typeof r === "object" && typeof r.ok === "boolean" && !r.pending) return r;
    await sleep(500);
  }
  return r;
}
async function spawnsReport(armed = true) {
  let rep = null;
  for (let i = 0; i < 40; i++) {
    const r = await rpc("spawns.report");
    rep = r?.report || null;
    if (rep && (!armed || rep.watch?.over)) break;
    await sleep(500);
  }
  return rep;
}
async function overview(label) {
  const tb = await luaTry(L, INST, "local o={} for _,w in ipairs(wum.game.worms()) do if w.alive then o[#o+1]={w.pos.x,w.pos.y,w.pos.z} end end return wum.json.encode(o)", { mod: null, target: "client" });
  const P = arr(J(tb.value));
  if (!P.length) return null;
  const xs = P.map((p) => p[0]), ys = P.map((p) => p[1]), zs = P.map((p) => p[2]);
  const cx = (Math.min(...xs) + Math.max(...xs)) / 2, cz = (Math.min(...zs) + Math.max(...zs)) / 2, cy = ys.reduce((x, y) => x + y, 0) / ys.length;
  const span = Math.max(300, Math.max(...xs) - Math.min(...xs), Math.max(...zs) - Math.min(...zs)), d = span * 1.05 + 200;
  await rpc("render.camera", { pos: [cx, cy + d * 0.8, cz - d * 0.75], target: [cx, cy, cz], fov: 60, frames: 400 });
  await sleep(800);
  const f = await grab(L, INST, lbl(label), "render");
  await rpc("render.camera", { clear: true });
  return f;
}
const parseCounts = (s) => s.split("/").map(Number);
/**
 * Judges the match that just started: the checker (counts + valid worms), the solver's report (armed, 0 unsolved), the
 * [rules]/[teams] log lines, an overview shot and a re-check after the first clocked turn.
 */
async function judge(tag, expect, { planRe, shotName, secondLook = true, armed = true } = {}) {
  const mk = m0;
  const chk = await settle(expect);
  const rep = await spawnsReport(armed);
  const lines = await melangeSince(mk, "\\[rules\\] (applied|frozen)|\\[teams\\]|\\[spawns\\] (pass|report|unsolved)|\\[wormsign\\] replay");
  const tail = lines.slice(-60);
  const text = tail.join("\n");
  c.add(`${tag}.counts-and-valid`, !!chk?.ok && sameJson(chk.counts, expect) && chk.worms === total(expect) && Object.keys(chk.problems || {}).length === 0,
    JSON.stringify({ counts: chk?.counts, worms: chk?.worms, ok: chk?.ok, problems: chk?.problems, notes: chk?.notes }));
  c.add(`${tag}.spawns-report`, !!rep && rep.unsolved === 0 && rep.active === total(expect),
    rep ? `active ${rep.active} kept ${rep.kept} moved ${rep.moved} unsolved ${rep.unsolved} digest ${rep.digest} seed ${rep.seed}` : "no report");
  c.add(`${tag}.rules-applied-line`, /\[rules\] applied \w{16} .* to GM\.SchemeData/.test(text), (text.match(/\[rules\] applied[^\n]*/) || ["none"])[0].slice(0, 200));
  if (planRe) c.add(`${tag}.teams-plan-line`, planRe.test(text), (text.match(/\[teams\] \d teams:[^\n]*/) || ["none"])[0].slice(0, 200));
  c.add(`${tag}.teams-applied-line`, /\[teams\] applied: teams fnv \w+ \(\d teams, [\d/]+ worms, solver digest \w+\)/.test(text), (text.match(/\[teams\] applied:[^\n]*/) || ["none"])[0].slice(0, 200));
  let chk2 = null;
  if (secondLook) {
    const t = await waitTurn(L, 0, 120, INST);
    await sleep(2000);
    chk2 = await spj(`return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`);
    c.add(`${tag}.valid-at-first-turn`, t.ok && !!chk2?.ok && Object.keys(chk2.problems || {}).length === 0, JSON.stringify({ turn: t.turn, team: t.team, ok: chk2?.ok, problems: chk2?.problems }));
  }
  const file = shotName ? await overview(shotName) : null;
  saveJson(`${tag}-judge.json`, { expect, chk, chk2, rep, lines: tail, shot: file });
  return { chk, rep, lines, text };
}

// ================================================================ phase A
async function phaseA() {
  await begin("gt-lw-local-real A: Teams tab, MCP, Versus 8/8, Team Settings, Quick clamp, per team, no leak");
  let ap0 = null;

  // ---- 0. baseline: rules off, Quick Game 4x4
  await cleanDraft();
  m0 = await mark(L, INST);
  let r = await startMatch("q4");
  if (!c.add("0.quick-4x4-vanilla-start", r.ok, r.failed?.why || "match")) throw new Error("q4");
  const chk0 = await settle([4, 4, 4, 4]);
  ap0 = await rulesApplied(L, INST);
  const l0 = await melangeSince(m0, "\\[rules\\]|\\[teams\\]");
  // the vanilla game's own spawns are the baseline: the checker's verdict is recorded, not required
  c.add("0.vanilla-4x4-no-rules", !!chk0 && sameJson(chk0.counts, [4, 4, 4, 4]) && chk0.worms === 16 && l0.some((l) => /no rules|the match has no rules/.test(l)) && !l0.some((l) => /\[teams\] applied/.test(l)),
    JSON.stringify({ counts: chk0?.counts, worms: chk0?.worms, ok: chk0?.ok, problems: chk0?.problems, notes: chk0?.notes, schemeFnv: ap0?.schemeFnv }));
  saveJson("0-baseline-check.json", { chk0, lines: l0 });
  c.fact("schemeFnvVanilla", ap0?.schemeFnv);
  await shot("0-vanilla", "mtgrab");
  c.add("0.quit", await quitMatch(), "menu");

  // ---- 1. the panel: F8, Ctrl+Tab to Teams, all teams 8, the preview
  await sleep(2000);
  const st = await openPanelF8();
  c.add("1.f8-opens-panel", !!st.open, JSON.stringify({ ...st, fallback: c.facts["f8-fallback"] === true }));
  const tab = await teamsTab();
  c.add("1.ctrl-tab-to-teams", tab.tab === "teams", JSON.stringify(tab.seen));
  await shot("tab");
  await readCap32();
  const clicks = [];
  for (let i = 0; i < 5; i++) clicks.push((await lsj(CLICK_ALL(1))).all);
  const d1 = await docTeams();
  c.add("1.all-teams-8", sameJson(clicks, [4, 5, 6, 7, 8]) && sameDoc(d1.teams, ALL8()), JSON.stringify({ clicks, teams: d1.teams, cap32: CAP32 }));
  const want = CAP32
    ? ["With 2 teams: 8/8 - 16 worms (every player needs Melange 0.20).", "With 3 teams: 8/8/8 - 24 worms (every player needs Melange 0.20).", "With 4 teams: 8/8/8/8 - 32 worms (every player needs Melange 0.20)."]
    : ["With 2 teams: 8/8 (16 worms).", "With 3 teams: 6/5/5 (asked 8/8/8) - the game holds 16 worms.", "With 4 teams: 4/4/4/4 (asked 8/8/8/8) - the game holds 16 worms."];
  // with slots 32 the 2-team line may also take the plain 16-worm form (the core's plan cap for 2 teams)
  const prevOk = sameJson(d1.prev, want) || (CAP32 && sameJson(d1.prev, ["With 2 teams: 8/8 (16 worms).", want[1], want[2]]));
  c.add("1.preview-text", prevOk, JSON.stringify(d1.prev));
  await shot("all8");
  await ls('LANDSRAAD_DBG.SHELL.setQuery("preview") return true');
  await sleep(600);
  await shot("clamp-preview");
  await ls('LANDSRAAD_DBG.SHELL.setQuery("") return true');
  // MCP: the same field is expressible, validated and proposed
  const v8 = await mcp("landsraad_validate", { doc: { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard", teams: { worms: 8, spawns: "safe" } } });
  const v9 = await mcp("landsraad_validate", { doc: { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard", teams: { worms: 9 } } });
  c.add("1.mcp-validate", v8.s?.ok === true && v9.s?.ok === false && v9.s?.problems?.[0]?.path === "teams.worms" && v9.s?.problems?.[0]?.code === "range", JSON.stringify({ ok8: v8.s?.ok, ok9: v9.s?.ok, p9: v9.s?.problems?.[0] }));
  await useRules(true);
  await closePanel();
  const ps = await mcp("landsraad_proposal_set", { doc: { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard", teams: { worms: [8, 2], spawns: "safe" } } });
  const pp = await mcp("landsraad_propose", { title: "Teams 8 and 2", summary: "worms per team test" });
  const pst = await mcp("landsraad_proposal_status", {});
  c.add("1.mcp-propose", ps.s?.ok === true && pp.s?.status === "awaiting-host" && pst.s?.status === "pending",
    JSON.stringify({ set: ps.s?.changes?.map((x) => x.path), setOk: ps.s?.ok ?? null, propose: pp.s?.status ?? null, status: pst.s?.status ?? null,
      texts: [ps, pp, pst].map((x) => `${x.isError ? "ERR " : ""}${String(x.text).slice(0, 200)}`) }));
  await mcp("landsraad_proposal_discard", {});
  const d1b = await docTeams();
  c.add("1.draft-untouched-by-proposal", sameDoc(d1b.teams, ALL8()) && d1b.active === true, JSON.stringify({ teams: d1b.teams, active: d1b.active }));

  // ---- 1b. Versus, 2 human teams, 8/8
  m0 = await mark(L, INST);
  r = await startMatch("vs2");
  if (!c.add("1.versus-2-humans-start", r.ok, r.failed?.why || "match")) throw new Error("vs2");
  const j1 = await judge("1.versus-8x8", [8, 8], { planRe: /\[teams\] 2 teams: requested 8\/8 -> 8\/8/, shotName: "2x8" });
  const ap1 = await rulesApplied(L, INST);
  c.fact("schemeFnvRules2x8", ap1?.schemeFnv);
  c.add("1.scheme-differs-while-rules-on", !!ap1?.schemeFnv && ap1.schemeFnv !== ap0?.schemeFnv, `${ap1?.schemeFnv} (vanilla ${ap0?.schemeFnv})`);
  const mq = await mark(L, INST);
  c.add("1.quit", await quitMatch(), "menu");

  // ---- 5. after the match: the restore and Team Settings
  await sleep(1500);
  const rest = await melangeSince(mq, "\\[teams\\] restored|ASSERT|\\[teams\\] status");
  c.add("5.restored-line", rest.some((l) => /\[teams\] restored \(the match VM closed\): worms per team 4\/4\/0\/0/.test(l)), (rest.find((l) => /restored/.test(l)) || "no line").slice(0, 200));
  const ts = await verb(L, INST, "teams.status");
  c.add("5.teams-status", ts.some((l) => /backup held no \(orig 4\/4\/0\/0/.test(l)), (ts.find((l) => /status:/.test(l)) || "").slice(0, 300));
  const mt = await mark(L, INST);
  await keys(L, INST, ROUTE_TEAMSET.join(";"));
  await sleep(500);
  await shot("teamset-table", "mtgrab");
  await keys(L, INST, "key RETURN;wait 2500");
  const popup = await shot("teamset-popup", "mtgrab");
  const as = await melangeSince(mt, "ASSERT|\\[teams\\]");
  const newAsserts = as.filter((l) => /ASSERT/.test(l) && !/WXFE_LandscapeEntity\.cpp/.test(l));
  c.add("5.team-settings-no-assert", newAsserts.length === 0 && !as.some((l) => /\[teams\] (applied|\d teams)/.test(l)), JSON.stringify({ asserts: as.filter((l) => /ASSERT/.test(l)).map((l) => l.slice(-60)), unexpected: newAsserts.length }));
  c.fact("teamSettingsShots", { table: lbl("teamset-table"), popup: lbl("teamset-popup") });
  // back to the main menu: close the popup, leave the screen (lose changes: Yes), leave Local Game
  await keys(L, INST, "key ESCAPE;wait 2500;key ESCAPE;wait 3000;key DOWN;wait 500;key RETURN;wait 4000;key ESCAPE;wait 3500");

  // ---- 2. Quick Game, 4 teams, all teams 8 -> 4/4/4/4 (Landsraad 1.2 on a 32-slot core: 8/8/8/8 in 32-mode)
  const d2 = await docTeams();
  c.add("2.draft-still-8-and-on", sameDoc(d2.teams, ALL8()) && d2.active === true, JSON.stringify(d2.teams));
  m0 = await mark(L, INST);
  r = await startMatch("q4");
  if (!c.add("2.quick-4-teams-start", r.ok, r.failed?.why || "match")) throw new Error("q4 clamp");
  if (CAP32) {
    await judge("2.quick-4x8", [8, 8, 8, 8], { planRe: /\[teams\] 4 teams: requested 8\/8\/8\/8 -> 8\/8\/8\/8/, shotName: "4x8-32" });
    let s = null;
    for (let i = 0; i < 3 && !s; i++) {
      const w = await verb(L, INST, "teams.w32");
      const l = [...w].reverse().find((x) => x.includes("[w32] status "));
      if (l) { try { s = JSON.parse(l.slice(l.indexOf("[w32] status ") + 13)); } catch { /* */ } }
      if (!s) await sleep(1500);
    }
    c.add("2.w32-mode-32", s?.ready === true && s?.mode === 32 && s?.active === 32, JSON.stringify(s && { ready: s.ready, mode: s.mode, active: s.active, activeMask: s.activeMask, actors: s.actors && { free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows } }));
  } else {
    await judge("2.quick-clamp", [4, 4, 4, 4], { planRe: /\[teams\] 4 teams: requested 8\/8\/8\/8 -> 4\/4\/4\/4 \(16-worm cap\)/, shotName: "4x4-clamp" });
  }
  c.add("2.quit", await quitMatch(), "menu");

  // ---- 4. per team 8/2, Versus
  await cleanDraft();
  await openPanelF8(); await teamsTab();
  for (let i = 0; i < 8; i++) await lsj(CLICK_TEAM(1, 1));
  for (let i = 0; i < 2; i++) await lsj(CLICK_TEAM(2, 1));
  await useRules(true);
  const d4 = await docTeams();
  c.add("4.per-team-8-2", sameJson(d4.teams, { spawns: "safe", worms: [8, 2, 0, 0] }), JSON.stringify(d4.teams));
  await shot("per-team");
  await closePanel();
  m0 = await mark(L, INST);
  r = await startMatch("vs2");
  if (!c.add("4.versus-start", r.ok, r.failed?.why || "match")) throw new Error("vs2 8/2");
  await judge("4.versus-8-2", [8, 2], { planRe: /\[teams\] 2 teams: requested 8\/2 -> 8\/2/, shotName: "8-2" });
  c.add("4.quit", await quitMatch(), "menu");

  // ---- 6. rules off: the next Quick Game is vanilla, same scheme fnv
  await sleep(1500);
  await cleanDraft();
  const doff = await docTeams();
  c.add("6.rules-off", doff.active === false && doff.teams === "none", JSON.stringify({ active: doff.active, teams: doff.teams }));
  m0 = await mark(L, INST);
  r = await startMatch("q4");
  if (!c.add("6.quick-after-rules-off-start", r.ok, r.failed?.why || "match")) throw new Error("q4 final");
  const chk6 = await settle([4, 4, 4, 4]);
  const ap6 = await rulesApplied(L, INST);
  const l6 = await melangeSince(m0, "\\[rules\\]|\\[teams\\]");
  // rules off: the game's own spawns, so the checker's verdict is recorded, not required (the engine baseline has invalid worms too)
  c.add("6.vanilla-4x4", !!chk6 && sameJson(chk6.counts, [4, 4, 4, 4]) && chk6.worms === 16, JSON.stringify({ counts: chk6?.counts, worms: chk6?.worms, ok: chk6?.ok, problems: chk6?.problems, notes: chk6?.notes }));
  saveJson("6-vanilla-check.json", chk6);
  c.add("6.no-teams-lines", !l6.some((l) => /\[teams\] (applied|\d teams:)/.test(l)) && l6.some((l) => /no rules|the match has no rules/.test(l)), l6.slice(-4).join(" | ").slice(0, 300));
  c.add("6.scheme-fnv-equals-vanilla", !!ap0?.schemeFnv && ap6?.schemeFnv === ap0.schemeFnv, `${ap6?.schemeFnv} vs baseline ${ap0?.schemeFnv}`);
  await shot("6-vanilla", "mtgrab");
}

// ================================================================ phase B
async function phaseB() {
  await begin("gt-lw-local-real B: 1 human + 3 CPU 8/3/3/2, preset with teams, mode switch", { kills: true, extra: ["kanly", "sandtide"] });
  // ---- 3. 1 human + 3 CPU, 8/3/3/2
  await cleanDraft();
  await openPanelF8(); await teamsTab();
  const cnt = [8, 3, 3, 2];
  for (let t = 0; t < 4; t++) for (let i = 0; i < cnt[t]; i++) await lsj(CLICK_TEAM(t + 1, 1));
  await useRules(true);
  const d3 = await docTeams();
  c.add("3.per-team-8-3-3-2", sameJson(d3.teams, { spawns: "safe", worms: cnt }), JSON.stringify(d3.teams));
  await shot("8332");
  await closePanel();
  m0 = await mark(L, INST);
  const r = await startMatch("vs4");
  if (!c.add("3.versus-1-human-3-cpu-start", r.ok, r.failed?.why || "match")) throw new Error("vs4");
  const tms = await luaTry(L, INST, 'local o={} for i,t in ipairs(wum.game.teams() or {}) do o[#o+1]={i=i, ai=t.ai and true or false} end return wum.json.encode(o)', { mod: null, target: "client" });
  const teams = arr(J(tms.value));
  c.add("3.one-human-three-cpu", teams.length === 4 && teams.filter((x) => !x.ai).length === 1, JSON.stringify(teams));
  const j = await judge("3.versus-8-3-3-2", cnt, { planRe: /\[teams\] 4 teams: requested 8\/3\/3\/2 -> 8\/3\/3\/2/, shotName: "8332-match", secondLook: false });
  // the CPU teams of 3 (and 2) take their turns: poll the rotation (the human team's turns are ended at once) until
  // teams 1, 2 and 3 have each had a turn in play
  const seen = [], bad = [], ended = new Set();
  const t0 = Date.now();
  while (Date.now() - t0 < 300000) {
    const p = await probe(L, INST);
    if (!p || p.scene !== "match") { await sleep(2000); continue; }
    if (p.phase === "play" && !seen.some((x) => x.turn === p.turn)) {
      const wt = await luaTry(L, INST, "local o={} for _,w in ipairs(wum.game.worms()) do o[#o+1]={slot=w.slot, team=w.team, alive=w.alive} end return wum.json.encode(o)", { mod: null, target: "client" });
      const W = arr(J(wt.value));
      const mine = W.find((x) => x.slot === p.worm);
      seen.push({ turn: p.turn, team: p.team, worm: p.worm, wormTeam: mine?.team, weapon: p.weapon ?? null, at: Math.round((Date.now() - t0) / 1000) });
      if (!mine || mine.team !== p.team) bad.push({ turn: p.turn, team: p.team, worm: p.worm, wormTeam: mine?.team });
    }
    if (p.team === 0 && p.phase === "play" && !ended.has(p.turn)) { ended.add(p.turn); await pt(["turn", "end", "--lease", L, "--inst", INST, "--via", "match"], { timeoutSec: 60, quiet: true }); }
    if ([1, 2, 3].every((x) => seen.some((y) => y.team === x))) break;
    await sleep(1200);
  }
  const teamsSeen = [...new Set(seen.map((x) => x.team))].sort();
  c.add("3.cpu-teams-play", [1, 2, 3].every((x) => teamsSeen.includes(x)) && bad.length === 0, JSON.stringify({ seen, bad }));
  const alive = await luaTry(L, INST, "local n={0,0,0,0} for _,w in ipairs(wum.game.worms()) do if w.alive then n[w.team+1]=n[w.team+1]+1 end end return wum.json.encode(n)", { mod: null, target: "client" });
  c.fact("3.alivePerTeamAfterRotation", J(alive.value));
  saveJson("3-rotation.json", { seen, bad, alive: alive.value, judge: j.rep?.digest });
  await shot("8332-turn", "mtgrab");
  c.add("3.quit", await quitMatch(), "menu");

  // ---- 7. a preset with teams: save, reset, load, the tab shows it
  const name = "lw-gtb-teams";
  await sleep(1500);
  await openPanelF8();
  await teamsTab();
  const before = await docTeams();
  const sv = await lsj(`local ok,slug=LANDSRAAD_DBG.ST.PRESETS.saveAs("${name}") return wum.json.encode({ok=ok, slug=slug})`);
  c.add("7.preset-saved", sv.ok === true, JSON.stringify(sv));
  await lsj("return wum.json.encode({ok=LANDSRAAD_DBG.ST.TEAMS.reset()})");
  const reset = await docTeams();
  c.add("7.reset-no-counts", reset.teams === "none" || !reset.teams?.worms, JSON.stringify(reset.teams));
  await shot("preset-reset");
  const ld = await lsj(`local ok,why=LANDSRAAD_DBG.ST.PRESETS.load("${sv.slug || name}") return wum.json.encode({ok=ok, why=why})`);
  await sleep(500);
  const after = await docTeams();
  c.add("7.preset-loaded-shows-teams", ld.ok === true && sameJson(after.teams, before.teams) && sameJson(after.teams?.worms, cnt), JSON.stringify({ load: ld, teams: after.teams }));
  await shot("preset-loaded");
  const dl = await lsj(`local ok,why=LANDSRAAD_DBG.ST.PRESETS.delete("${sv.slug || name}") local n=0 for _,p in ipairs(wum.rules.presets.list()) do if p.slug=="${sv.slug || name}" then n=n+1 end end return wum.json.encode({ok=ok, why=why, left=n})`);
  c.add("7.own-preset-deleted", dl.ok === true && dl.left === 0, JSON.stringify(dl));

  // ---- 9. mode switch and a built-in preset keep doc.teams
  await cleanDraft();
  await readCap32();
  await lsj(CLICK_ALL(1)); for (let i = 0; i < 4; i++) await lsj(CLICK_ALL(1));
  const keep = await docTeams();
  const want9 = ALL8();
  c.add("9.draft-all-8", sameDoc(keep.teams, want9), JSON.stringify(keep.teams));
  const modes = await lsj("local o={} for _,m in ipairs(LANDSRAAD_DBG.ST.modes and LANDSRAAD_DBG.ST.modes() or {}) do o[#o+1]=m.id end return wum.json.encode(o)").catch(() => []);
  const ids = ["kanly/kanly", "sandtide/sandworms", "vanilla/FE.Scheme.Pro", "vanilla/FE.Scheme.Standard"];
  const sw = [];
  for (const id of ids) {
    const s = await lsj(`local ST=LANDSRAAD_DBG.ST local ok=ST.rebase("${id}","keep") return wum.json.encode({ok=ok, mode=ST.modeId(), teams=ST.doc().teams or "none"})`).catch((e) => ({ err: String(e.message || e).slice(0, 100) }));
    sw.push({ id, ...s });
  }
  const swOk = sw.every((x) => x.ok === true && sameDoc(x.teams, want9));
  c.add("9.mode-switch-keeps-teams", swOk, JSON.stringify(sw));
  const bp = await lsj('local ST=LANDSRAAD_DBG.ST local l=ST.builtinPresets() local o={} for _,p in ipairs(l) do o[#o+1]=p.id end return wum.json.encode({mode=ST.modeId(), ids=o})');
  const sw2 = [];
  for (const mode of ["vanilla/FE.Scheme.Standard", "sandtide/sandworms", "kanly/kanly"]) {
    const o = await lsj(`local ST=LANDSRAAD_DBG.ST ST.rebase("${mode}","reset") local l=ST.builtinPresets() local res={} for _,p in ipairs(l) do local ok=ST.loadBuiltin(p.id) res[#res+1]={id=p.id, ok=ok, teams=ST.doc().teams or "none"} end return wum.json.encode({mode="${mode}", n=#l, res=res})`).catch(() => ({ mode, n: -1, res: [] }));
    sw2.push(o);
  }
  const loaded = sw2.flatMap((x) => arr(x.res));
  c.add("9.builtin-preset-keeps-teams", loaded.length > 0 && loaded.every((x) => x.ok === true && sameDoc(x.teams, want9)), JSON.stringify({ perMode: sw2.map((x) => `${x.mode}:${x.n}`), loaded: loaded.length, bad: loaded.filter((x) => !(x.ok === true && sameDoc(x.teams, want9))) }));
  const rs = await lsj(`local ST=LANDSRAAD_DBG.ST local ok=ST.resetToMode() return wum.json.encode({ok=ok, teams=ST.doc().teams or "none"})`);
  c.add("9.reset-to-mode-keeps-teams", rs.ok === true && sameDoc(rs.teams, want9), JSON.stringify(rs));
  c.fact("modesListed", modes);
  c.fact("builtinPresets", bp);
  await openPanelF8(); await teamsTab();
  await shot("after-switch");
  await closePanel();
  await cleanDraft();
}

// ================================================================ phase C
const wsrTicks = (file) => {
  const r = spawnSync(process.env.PYTHON || "python", ["-I", `${WT}/tools/wsr/wsr.py`, "info", file], { encoding: "utf8", timeout: 60000 });
  const m = /^ticks (\d+)/m.exec(r.stdout || "");
  return { ticks: m ? +m[1] : 0, complete: /complete/.test(String(r.stdout || "").split("\n")[0]) && !/INCOMPLETE/.test(String(r.stdout || "").split("\n")[0]), head: String(r.stdout || "").split("\n")[0] };
};
async function phaseC() {
  await begin("gt-lw-local-real C: Wormsign replay of a 2x8 Quick Game");
  await cleanDraft();
  await openPanelF8(); await teamsTab();
  await readCap32();
  for (let i = 0; i < 5; i++) await lsj(CLICK_ALL(1));
  await useRules(true);
  const d = await docTeams();
  c.add("8.draft-all-8", sameDoc(d.teams, ALL8()), JSON.stringify(d.teams));
  await closePanel();
  // ---- record: Quick Game, 2 players, 8/8
  m0 = await mark(L, INST);
  let r = await startMatch("q2");
  if (!c.add("8.quick-2-players-start", r.ok, r.failed?.why || "match")) throw new Error("q2");
  const j = await judge("8.recorded-2x8", [8, 8], { planRe: /\[teams\] 2 teams: requested 8\/8 -> 8\/8/, shotName: "q2x8", secondLook: false });
  const recDigest = j.rep?.digest, recSeed = j.rep?.seed;
  const recLines = await melangeSince(m0, "\\[wormsign\\] recorder: session|\\[teams\\] applied");
  const wsr = ((recLines.map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1] || "").replace(/\\/g, "/");
  const recTeamsFnv = (j.text.match(/\[teams\] applied: teams fnv (\w+)/) || [])[1];
  c.fact("recording", { wsr, recDigest, recSeed, recTeamsFnv });
  c.add("8.recorder-file", !!wsr && fs.existsSync(wsr), wsr);
  // the replay check wants more than 1000 ticks: keep the match running until 1600 are on disk
  let info = { ticks: 0 };
  for (let i = 0; i < 24 && wsr; i++) { info = wsrTicks(wsr); if (info.ticks >= 1600) break; await sleep(5000); }
  c.add("8.recording-ticks", info.ticks >= 1600, `${info.ticks} ticks on disk`);
  c.add("8.quit", await quitMatch(), "menu");
  await sleep(2000);
  const fin = wsrTicks(wsr);
  const hdr = spawnSync(process.env.PYTHON || "python", ["-I", `${WT}/tools/wsr/wsr.py`, "info", wsr], { encoding: "utf8", timeout: 60000 }).stdout || "";
  saveJson("8-wsr-info.txt", hdr);
  c.add("8.recording-complete-teams-1", fin.complete && /"fixes": \[[^\]]*"teams-1"/.test(hdr) && /"teams": \[\{"name": "[^"]+", "worms": 8\}, \{"name": "[^"]+", "worms": 8\}\]/.test(hdr), `${fin.ticks} ticks, complete ${fin.complete}`);
  // ---- replay: arm, then the same Quick Game start
  await cleanDraft();     // the draft must not be needed: the replay brings its own rules
  const ml = await mark(L, INST);
  const arm = await verb(L, INST, `wormsign.replay arm ${wsr}`);
  c.add("8.replay-armed", arm.some((x) => /replay armed:/.test(x)) && arm.some((x) => /\[rules\] frozen \w+ .* from replay/.test(x)), arm.filter((x) => /replay|frozen/.test(x)).map((x) => x.slice(x.indexOf("[") > 0 ? x.indexOf("[") : 0, 200)).join(" | ").slice(0, 400));
  const keep = setInterval(() => { keys(L, INST, "moveto 20 740"); }, 15000);
  r = await startMatch("q2");
  clearInterval(keep);
  if (!c.add("8.replay-quick-start", r.ok, r.failed?.why || "match")) throw new Error("replay start");
  let finLine = "", failLine = "";
  for (let i = 0; i < 120 && !finLine && !failLine; i++) {
    await sleep(3000);
    const ls2 = await melangeSince(ml, "replay finished|replay failed|DIVERGENCE");
    finLine = ls2.find((x) => /replay finished/.test(x)) || "";
    failLine = ls2.find((x) => /replay failed|DIVERGENCE/.test(x)) || "";
  }
  const rl = await melangeSince(ml, "\\[spawns\\] (pass|report)|\\[teams\\]|\\[rules\\]|\\[wormsign\\] replay");
  saveJson("8-replay-lines.log", rl.join("\n"));
  const rtext = rl.join("\n");
  const repDigest = ((rtext.match(/\[spawns\] report \(passes 1 and 1b\)[^\n]*digest (\w+)/) || [])[1]);
  const repSeed = ((rtext.match(/\[spawns\] pass 1 \([^)]*seed (\w+)\)/) || [])[1]);
  const repTeamsFnv = ((rtext.match(/\[teams\] applied: teams fnv (\w+)/) || [])[1]);
  const cm = /compared (\d+), matched (\d+)/.exec(finLine);
  c.add("8.replay-applies-rules", /\[rules\] applied \w{16}/.test(rtext) && /replay: rules applied/.test(rtext) && /\[teams\] 2 teams: requested 8\/8 -> 8\/8/.test(rtext), (rtext.match(/replay: rules applied[^\n]*/) || ["none"])[0].slice(0, 200));
  c.add("8.replay-same-spawns-digest", !!recDigest && repDigest === recDigest && repSeed === recSeed, `recorded digest ${recDigest} seed ${recSeed}; replay digest ${repDigest} seed ${repSeed}`);
  c.add("8.replay-same-teams-fnv", !!recTeamsFnv && repTeamsFnv === recTeamsFnv, `${recTeamsFnv} vs ${repTeamsFnv}`);
  c.add("8.replay-no-divergence", !!cm && cm[1] === cm[2] && +cm[1] > 1000 && !failLine, finLine ? finLine.slice(finLine.indexOf("replay"), 220) : (failLine || "the replay did not finish in 6 min").slice(0, 300));
  c.fact("replay", { repDigest, repSeed, repTeamsFnv, finLine: finLine.slice(0, 250) });
  await shot("replay-end", "mtgrab");
}

// ================================================================ main
const RUN = { A: phaseA, B: phaseB, C: phaseC }[PHASE];
if (!RUN) { console.error("usage: lw-landsraad-teams.mjs A|B|C"); process.exit(2); }
let result = null;
try { await RUN(); } catch (e) { log("stopped:", e.message); if (c) c.add("completed", false, e.message); }
try { if (L) result = await end(); } catch (e) { log("end failed:", e.message); }
console.log(JSON.stringify({ phase: PHASE, lease: result?.lease, pass: result?.pass, checks: c?.list.map((x) => `${x.pass ? "PASS" : "FAIL"} ${x.name}`) }, null, 1));
