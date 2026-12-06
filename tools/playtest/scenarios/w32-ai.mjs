// w32-ai.mjs: the AI game test of Melange 0.20's 32 worms (task gt-w32-ai; MASTER 8 test 7). The real path: Landsraad
// 1.2 sets the worms per team in the rules draft (its Teams tab, through the test copy of landsraad-lib.mjs), and the
// game's own Versus screens start a Deathmatch with 1 human and 3 CPU teams (Funky Dudes, CPU Easy, CPU Normal, CPU
// Hard: the `versus4` key route measured on W, docs/w32-re.md Q6). The CPU teams fight; the human team's turns are
// ended at once. One solo lease on W per phase:
//
//   node w32-ai.mjs ai32    all teams 8: the preview says 8/8/8/8 with 32 worms and the draft gets `teams.slots: 32`;
//                           the match plays mode 32 with 32 worms, 0 invalid spawns; AIService's AIParams loop visits
//                           all 32 slots and sets the 24 CPU worms (slots 8..31) to their level; the CPU turns of teams
//                           2 and 3 (slots 16..31) think and act (move, weapon change or fire), each thinking time is
//                           logged; no AITurnAction / kMaxWorms / m_nFreeActorListIndex assert
//   node w32-ai.mjs ai16    the same at all teams 4 (no `slots` key): mode 16, 16 slots visited, 12 CPU worms set
//   node w32-ai.mjs compare the CPU thinking times of the last ai32 and ai16 runs side by side (no lease)
//
// Evidence of the AI comes from `[Teams] W32Trace=1` (Melange 0.20, src/teams/w32/w32.cpp): `[w32] trace ai: worm <n>
// (team <t>) set to CPU<l>` / `human` for every slot the AIParams loop of 0x4b3820 visits (retail formats its "Worm '%s'
// (index %u, team %u) set to CPU%u" only into AIPlanLog.txt under /AITEST), and `think start` / `think done ... in <ms>`
// around each CPU turn's planning (FUN_004b2fe0 to the first "thinking finished" frame of 0x4b3da0). What a CPU worm
// does in its turn is recorded every frame by a test-only client mod this scenario writes into its output folder
// (va-aiwatch: start position and weapon, the first move and weapon change, the retreat phase that follows a shot, the
// damage the turn dealt).
//
// Guards: on,matchStarted (the default "a side down to 1 worm" kill bounds the CPU fight), --max-minutes 20. The match
// never reaches its results screen: the lease is released after the last check.
//
//   node w32-ai.mjs <ai32|ai16|compare> [--build <dist>] [--landsraad <worktree>] [--inst W] [--out <dir>]
//                   [--rounds 3] [--minutes 20]
import fs from "node:fs";
import path from "node:path";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, probe, argv, HERE } from "./landsraad-lib.mjs";

const a = argv();
const PHASE = String(a._[0] || "ai32").toLowerCase();
const DESK = "C:/Users/Jamin/Desktop";
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = String(a.build || `${WT}/dist-va-w32`);
const LSWT = String(a.landsraad || `${DESK}/melange-plugins-landsraad-12`);
const SPAWNS_MOD = `${DESK}/melange-private-wt-w32/testmods/va-spawns`;
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const INST = String(a.inst || "W").toUpperCase();
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/w32-ai`).replace(/\\/g, "/");
const ROUNDS = Number(a.rounds || 3);           // CPU turns wanted per CPU team
const MINUTES = Number(a.minutes || 20);
const AGENT = String(a.agent || "w32-gt-w32-ai");
const SAVE_DOCS = "C:/Users/Jamin/Documents/Melange/replays";
fs.mkdirSync(OUT, { recursive: true });

const WORMS = PHASE === "ai16" ? 4 : 8;
const SLOTS = PHASE === "ai16" ? 16 : 32;
const EXPECT = [WORMS, WORMS, WORMS, WORMS];

let L = null, c = null, m0 = null;

const arr = (x) => (Array.isArray(x) ? x : []);
const J = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const lbl = (s) => `w32-gtai-${PHASE}-${s}`.slice(0, 48);
const saveJson = (name, v) => fs.writeFileSync(`${OUT}/${PHASE}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const sameJson = (x, y) => JSON.stringify(x) === JSON.stringify(y);
function freeGb() { const sf = fs.statfsSync("C:/"); return Math.round((sf.bavail * sf.bsize) / 1e9); }
function listing(dir) { try { return fs.readdirSync(dir).map((f) => `${f}:${fs.statSync(`${dir}/${f}`).size}`).sort().join("\n"); } catch { return ""; } }
const median = (xs) => { const s = [...xs].sort((p, q) => p - q); return s.length ? (s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2) : null; };

// ---------------------------------------------------------------- the va-aiwatch test mod (written per run, never shipped)
const AIWATCH_LUA = String.raw`-- va-aiwatch: test-only client mod written by tools/playtest/scenarios/w32-ai.mjs. Every frame it records what the
-- active worm of each turn does: its start position and weapon, the first move (more than 3 units from the start), the
-- first weapon change, the retreat phase (the turn's weapon was used), the damage the turn dealt to other teams.
local T, order = {}, {}
local cur = nil
local function hpOthers(worms, team)
  local s = 0
  for _, w in ipairs(worms) do if w.team ~= team and w.alive then s = s + (w.health or 0) end end
  return s
end
local function find(worms, slot)
  for _, w in ipairs(worms) do if w.slot == slot then return w end end
end
wum.events.on("melange.frame", function()
  local ok, t = pcall(wum.game.turn)
  if not ok or type(t) ~= "table" or not t.index or t.worm == nil or t.team == nil then return end
  local worms = wum.game.worms() or {}
  local w = find(worms, t.worm)
  if not w then return end
  local now = os.clock()
  local r = T[t.index]
  if not r then
    r = { i = t.index, team = t.team, worm = t.worm, ai = t.ai == true, t0 = now, tick0 = wum.game.tick(),
          x0 = w.pos.x, y0 = w.pos.y, z0 = w.pos.z, wep0 = w.weapon or -1, hp0 = hpOthers(worms, t.team), maxDist = 0,
          phases = t.phase }
    T[t.index] = r
    order[#order + 1] = t.index
    cur = r
  end
  if r.worm ~= t.worm then return end
  local dx, dy, dz = w.pos.x - r.x0, w.pos.y - r.y0, w.pos.z - r.z0
  local d = math.sqrt(dx * dx + dy * dy + dz * dz)
  if d > r.maxDist then r.maxDist = d end
  if d > 3 and not r.tMove then r.tMove = now - r.t0 end
  local wep = w.weapon or -1
  if wep ~= r.wep0 and not r.tWeapon then r.tWeapon = now - r.t0; r.wep1 = wep end
  if wep ~= -1 then r.wepLast = wep end
  if t.phase == "play" and not r.tPlay then r.tPlay = now - r.t0 end
  if t.phase == "retreat" and not r.tRetreat then r.tRetreat = now - r.t0 end
  if t.phase ~= r.lastPhase then r.phases = (r.lastPhase and (r.phases .. ">") or "") .. t.phase; r.lastPhase = t.phase end
  r.hp1 = hpOthers(worms, t.team)
  r.dt = now - r.t0
  r.tick1 = wum.game.tick()
end)
AIWATCH = {
  json = function()
    local out = {}
    for _, i in ipairs(order) do
      local r = T[i]
      out[#out + 1] = { i = r.i, team = r.team, worm = r.worm, ai = r.ai, wep0 = r.wep0, wep1 = r.wep1, wepLast = r.wepLast,
        tPlay = r.tPlay, tMove = r.tMove, tWeapon = r.tWeapon, tRetreat = r.tRetreat, maxDist = math.floor(r.maxDist * 10 + 0.5) / 10,
        dmg = (r.hp0 or 0) - (r.hp1 or r.hp0 or 0), dt = r.dt, ticks = (r.tick1 or r.tick0) - r.tick0, phases = r.phases }
    end
    return wum.json.encode(out)
  end,
  reset = function() T, order, cur = {}, {}, nil return true end,
}
wum.log.info("va-aiwatch 0.1.0 loaded")
`;
function writeAiwatch() {
  const dir = `${OUT}/va-aiwatch`;
  fs.rmSync(dir, { recursive: true, force: true });
  fs.mkdirSync(`${dir}/client`, { recursive: true });
  fs.writeFileSync(`${dir}/spice.json`, JSON.stringify({
    spiceVersion: 1, id: "va-aiwatch", version: "0.1.0", name: "VA AI watch", authors: ["Melange"],
    description: "Test only, never in the Store: records what the active worm of each turn does (w32-ai.mjs).",
    melange: { range: ">=0.17.0" }, kind: "client-only", defaultEnabled: false, entry: { client: "client/init.lua" },
  }, null, 2));
  fs.writeFileSync(`${dir}/client/init.lua`, AIWATCH_LUA);
  return dir;
}

// ---------------------------------------------------------------- lease and game
async function begin(purpose) {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`w32-ai-${PHASE}`);
  // a detail must be a string (JSON.stringify(undefined) is undefined, and the verdict needs text)
  const add0 = c.add.bind(c);
  c.add = (name, pass, detail) => add0(name, pass, typeof detail === "string" ? detail : String(JSON.stringify(detail ?? null)));
  c.fact("freeGbAtStart", gb);
  fs.writeFileSync(`${OUT}/${PHASE}-replays-before.txt`, listing(SAVE_DOCS));
  for (let i = 0; i < 90 && !L; i++) {
    const r = await pt(["lease", "--inst", INST, "--guards", "on,matchStarted", "--max-minutes", String(MINUTES), "--agent", AGENT, "--purpose", purpose, "--wait", "45"], { timeoutSec: 70 });
    if (r.ok) L = r.lease.id; else { log("waiting for", INST, String((r.reasons || [r.error]).join("; ")).slice(0, 160)); await sleep(10000); }
  }
  if (!L) throw new Error("no lease");
  log("lease", L);
  c.fact("lease", L);
  const copy = makeTestCopy(LSWT, `${OUT}/landsraad-copy-${PHASE}`);
  const watch = writeAiwatch();
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo",
    "--mods", [`landsraad=${copy}`, `va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, `va-aiwatch=${watch}`].join(","),
    "--only", "landsraad,va-spawns,va-probe,va-aiwatch", "--exempt", "va-spawns,va-probe,va-aiwatch",
    "--ini", `Rules.Dir=Melange/rules-w32-gtai-${PHASE}-${L.slice(-4)}`, "--ini", "Teams.W32Trace=1"]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", { version: d.build?.version, sha256: d.build?.sha256, dir: BUILD });
  const la = await pt(["launch", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!la.ok) throw new Error("launch");
  const bo = await pt(["flow", "boot", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!c.add("boot", bo.ok, bo.failed?.why || "menu")) throw new Error("boot");
  m0 = await mark(L, INST);
}
async function end() {
  if (!L) return null;
  try {
    const lg = await logs(L, INST, { since: m0, src: "melange", grep: "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[w32\\]|ASSERT|address space", limit: 20000 });
    fs.writeFileSync(`${OUT}/${PHASE}-melange-lines.log`, lg.lines.join("\n"));
  } catch { /* */ }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT, "--worktree", LSWT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save));
  const after = listing(SAVE_DOCS);
  c.add("documents-replays-unchanged", after === fs.readFileSync(`${OUT}/${PHASE}-replays-before.txt`, "utf8"), `${after.split("\n").length} files`);
  const out = await finish(L, c, { evDir: OUT });
  fs.writeFileSync(`${OUT}/${PHASE}-result.json`, JSON.stringify({ lease: L, pass: out.pass, checks: c.list, facts: c.facts }, null, 1));
  const lease = L; L = null;
  return { lease, pass: out.pass };
}

const ls = (code) => lua(L, INST, code, { mod: "landsraad" });
const lsj = async (code) => J(await ls(code));
const spj = async (code) => J((await luaTry(L, INST, code, { mod: "va-spawns" })).value);
const client = async (code) => J((await luaTry(L, INST, code, { mod: null, target: "client" })).value);
const scene = () => client("return wum.json.encode({wum.game.scene(), wum.game.inMatch()})");
const melangeSince = async (mk, grep) => (await logs(L, INST, { since: mk, src: "melange", grep, limit: 20000 })).lines;
const shot = (name, via = "docshot") => grab(L, INST, lbl(name), via);
async function w32status() {
  for (let i = 0; i < 3; i++) {
    const lines = await verb(L, INST, "teams.w32");
    const l = [...lines].reverse().find((s) => s.includes("[w32] status "));
    if (l) { try { return JSON.parse(l.slice(l.indexOf("[w32] status ") + 13)); } catch { /* */ } }
    await sleep(1500);
  }
  return null;
}
const brief = (s) => s && { ready: s.ready, mode: s.mode, active: s.active, activeMask: s.activeMask, active16plus: s.active16plus,
  actors: s.actors && { cap: s.actors.cap, free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows },
  trace: s.trace && { on: s.trace.on, aiSlots: s.trace.aiSlots, aiSet: s.trace.aiSet, aiSetHigh: s.trace.aiSetHigh, aiThink: s.trace.aiThink, aiDone: s.trace.aiDone, aiDoneHigh: s.trace.aiDoneHigh, aiMaxMs: s.trace.aiMaxMs } };

// ---------------------------------------------------------------- the panel (test copy) and the route
const CLICK_ALL = (dir) => `local D=LANDSRAAD_DBG local T=D.ST.TEAMS local _,cur=T.worms(D.ST.doc()) local ok,why=T.setAll(cur and (cur+(${dir})) or 4) local _,now=T.worms(D.ST.doc()) return wum.json.encode({ok=ok, why=why, all=now})`;
const docTeams = () => lsj("local D=LANDSRAAD_DBG return wum.json.encode({teams=D.ST.doc().teams or 'none', active=D.ST.isActive(), cap32=D.ST.TEAMS.cap32(), prev=D.ST.TEAMS.preview(D.ST.doc())})");
async function openPanelF8() {
  await keys(L, INST, "moveto 20 740;wait 200;key F8;wait 1500");
  let st = await lsj("return wum.json.encode({open=LANDSRAAD_DBG.SHELL.isOpen(), tab=LANDSRAAD_DBG.SHELL.tab})");
  if (!st.open) { c.fact("f8-fallback", true); await ls(LS.open); st = await lsj("return wum.json.encode({open=LANDSRAAD_DBG.SHELL.isOpen(), tab=LANDSRAAD_DBG.SHELL.tab})"); }
  return st;
}
const teamsTab = () => lsj('local D=LANDSRAAD_DBG local seen={D.SHELL.tab} for i=1,8 do if D.SHELL.tab=="teams" then break end LANDSRAAD_KEY({down=true,key="TAB",ctrl=true}) seen[#seen+1]=D.SHELL.tab end return wum.json.encode({tab=D.SHELL.tab, seen=seen})');
const closePanel = () => ls(LS.close);

// Local Game > Versus > Deathmatch; picker rows: slot 1 Funky Dudes (human), 2 CPU Easy, 3 CPU Normal, 4 CPU Hard
// (each pick removes its row: DOWN x3 is the next CPU level); then the landscape. Measured on W (gt-lw-final ltB).
const ROUTE_VERSUS4 = ["moveto 20 740", "wait 300", "key RETURN", "wait 3000", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
  "key RETURN", "wait 9000", "key RETURN", "wait 2000", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
  "key LEFT", "wait 800", "key RETURN", "wait 3000", "key RETURN", "wait 3000", "key RETURN", "wait 3000",
  "key DOWN", "wait 700", "key DOWN", "wait 700", "key RIGHT", "wait 800", "key RETURN"];

async function startVersus4() {
  await closePanel();
  const s = await scene();
  if (Array.isArray(s) && s[0] === "match") { log("the attract demo runs: leaving it"); await pt(["flow", "leave", "--lease", L, "--inst", INST], { timeoutSec: 60 }); await sleep(8000); }
  let r = null;
  for (let attempt = 0; attempt < 2; attempt++) {
    await keys(L, INST, ROUTE_VERSUS4.join(";"));
    r = { ok: false };
    for (let i = 0; i < 60 && !r.ok; i++) { await sleep(2000); if ((await probe(L, INST))?.scene === "match") r = { ok: true, attempt }; }
    if (r.ok) return r;
    log("versus4 start failed: once more");
    await shot(`route-fail-${attempt}`, "mtgrab");
    await keys(L, INST, "key ESCAPE;wait 2500;key ESCAPE;wait 2500;key ESCAPE;wait 2500");
  }
  return { ok: false, why: "no match scene in 120 s (twice)" };
}
async function settle(expect, maxSec = 45) {
  let r = null;
  for (let i = 0; i < maxSec * 2; i++) {
    r = await spj(`return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`);
    if (r && typeof r === "object" && typeof r.ok === "boolean" && !r.pending) return r;
    await sleep(500);
  }
  return r;
}
async function spawnsReport() {
  let rep = null;
  for (let i = 0; i < 40; i++) {
    const r = await pt(["rpc", "--lease", L, "--inst", INST, "spawns.report", "{}"], { timeoutSec: 60, quiet: true });
    rep = r.ok ? r.result?.report || null : null;
    if (rep && rep.watch?.over) break;
    await sleep(700);
  }
  return rep;
}

// ---------------------------------------------------------------- the AI lines
const SCAN = "ASSERT|[Aa]ssert|kMaxWorms|m_nFreeActorListIndex|AITurn|CommentService|actors EXHAUSTED|EXHAUSTED|Unhandled|exception|CRASH|HANG|address space low";
const FATAL = /kMaxWorms|m_nFreeActorListIndex|AITurnAction|AITurn.*Worm|CommentService|EXHAUSTED|Unhandled|exception|CRASH/;
function aiLines(lines) {
  const slots = [], starts = [], dones = [];
  for (const l of lines) {
    let m;
    if ((m = /\[w32\] trace ai: worm (\d+) \(team (\d+)\) (set to CPU(\d)|human)/.exec(l))) slots.push({ slot: +m[1], team: +m[2], cpu: m[4] ? +m[4] : 0 });
    else if ((m = /\[w32\] trace ai: think start worm (-?\d+) \(team (-?\d+)\)/.exec(l))) starts.push({ worm: +m[1], team: +m[2] });
    else if ((m = /\[w32\] trace ai: think done worm (-?\d+) \(team (-?\d+)\) in ([\d.]+) ms/.exec(l))) dones.push({ worm: +m[1], team: +m[2], ms: +m[3] });
  }
  return { slots, starts, dones };
}

// ================================================================ the phase
async function phaseAi() {
  await begin(`gt-w32-ai ${PHASE}: Versus 1 human + 3 CPU at ${EXPECT.join("/")} through Landsraad 1.2`);
  const st0 = await w32status();
  c.add("w32-ready", st0?.ready === true && st0?.trace?.on === true, JSON.stringify(brief(st0)));

  // ---- Landsraad: a clean draft, the Teams tab, all teams N, rules on
  await ls(LS.cleanDraft);
  const op = await openPanelF8();
  const tab = await teamsTab();
  c.add("panel-teams-tab", !!op.open && tab.tab === "teams", JSON.stringify({ open: op, seen: tab.seen, fallback: c.facts["f8-fallback"] === true }));
  const clicks = [];
  for (let i = 0; i < (WORMS === 8 ? 5 : 1); i++) clicks.push((await lsj(CLICK_ALL(1))).all);
  await ls(LS.setActive(true));
  const d = await docTeams();
  const wantTeams = WORMS === 8 ? { slots: 32, spawns: "safe", worms: 8 } : { spawns: "safe", worms: 4 };
  const keysSorted = (o) => (o && typeof o === "object" ? Object.fromEntries(Object.entries(o).sort()) : o);
  c.add("draft-teams", sameJson(keysSorted(d.teams), keysSorted(wantTeams)) && d.active === true && d.cap32 === true, JSON.stringify({ clicks, teams: d.teams, active: d.active, cap32: d.cap32 }));
  const want4 = WORMS === 8 ? "With 4 teams: 8/8/8/8 - 32 worms (every player needs Melange 0.20)." : "With 4 teams: 4/4/4/4 (16 worms).";
  c.add("preview-4-teams", arr(d.prev).includes(want4), JSON.stringify(d.prev));
  // the core's own view of the draft (what the match will freeze)
  const draftCore = await lsj("local d=wum.rules.draft() return wum.json.encode(d and d.teams or 'none')").catch((e) => ({ error: String(e.message || e).slice(0, 200) }));
  c.add("core-draft-teams", sameJson(keysSorted(draftCore), keysSorted(wantTeams)), String(JSON.stringify(draftCore)));
  await sleep(800);
  c.fact("shotTeamsTab", await shot("teams-tab"));
  await closePanel();

  // ---- the match: Versus, 1 human + 3 CPU
  await luaTry(L, INST, "return AIWATCH.reset()", { mod: "va-aiwatch" });
  m0 = await mark(L, INST);
  const r = await startVersus4();
  if (!c.add("versus-1-human-3-cpu-start", r.ok, r.why || `match (attempt ${r.attempt})`)) throw new Error("versus4");
  const tms = arr(await client('local o={} for i,t in ipairs(wum.game.teams() or {}) do o[#o+1]={i=i, name=t.name, ai=t.ai and true or false} end return wum.json.encode(o)'));
  c.add("one-human-three-cpu", tms.length === 4 && tms.filter((x) => !x.ai).length === 1 && tms[0] && !tms[0].ai, JSON.stringify(tms));
  const chk = await settle(EXPECT);
  c.add("checker-counts-0-invalid", !!chk?.ok && sameJson(chk.counts, EXPECT) && chk.worms === SLOTS && arr(chk.problems).length === 0 && Object.keys(chk.problems || {}).length === 0,
    JSON.stringify({ counts: chk?.counts, worms: chk?.worms, slots: chk?.slots, ok: chk?.ok, problems: chk?.problems }));
  const rep = await spawnsReport();
  c.add("spawns-report", !!rep && rep.unsolved === 0 && rep.active === SLOTS, rep ? `active ${rep.active} moved ${rep.moved} unsolved ${rep.unsolved} digest ${rep.digest}` : "no report");
  const slotsNow = await client("return wum.game.slots and wum.game.slots() or 16");
  const st1 = await w32status();
  c.fact("w32AtStart", brief(st1));
  c.add("mode-and-active", st1?.mode === SLOTS && st1?.active === SLOTS && Number(slotsNow) === SLOTS, JSON.stringify({ slots: slotsNow, ...brief(st1) }));
  const plan = await melangeSince(m0, "\\[teams\\] (\\d teams|applied)|\\[rules\\] applied|\\[w32\\] mode");
  c.fact("teamsLines", plan.slice(-8));
  c.add("teams-plan-line", plan.some((l) => new RegExp(`\\[teams\\] 4 teams: requested ${EXPECT.join("/")} -> ${EXPECT.join("/")}`).test(l)), (plan.find((l) => /\[teams\] 4 teams/.test(l)) || "none").slice(-160));

  // ---- the AIParams loop (at the match start)
  const startLines = await melangeSince(m0, "\\[w32\\] trace ai");
  const ai0 = aiLines(startLines);
  // the loop runs once per match load; take the last pass (SLOTS lines)
  const pass = ai0.slots.slice(-SLOTS);
  const setSlots = pass.filter((x) => x.cpu > 0).map((x) => x.slot);
  const humanSlots = pass.filter((x) => x.cpu === 0).map((x) => x.slot);
  const wantSet = Array.from({ length: SLOTS - WORMS }, (_, k) => WORMS + k);
  const visited = pass.map((x) => x.slot);
  c.add("aiparams-loop-visits-every-slot", pass.length === SLOTS && sameJson(visited, Array.from({ length: SLOTS }, (_, k) => k)),
    `${ai0.slots.length} lines in all; last pass ${pass.length}: ${visited.join(",")}`);
  c.add("set-to-cpu", sameJson(setSlots, wantSet) && sameJson(humanSlots, Array.from({ length: WORMS }, (_, k) => k)),
    `set ${setSlots.length} (${setSlots.join(",")}), human ${humanSlots.join(",")}; levels ${[...new Set(pass.filter((x) => x.cpu).map((x) => `t${x.team}:CPU${x.cpu}`))].join(" ")}`);
  saveJson("aiparams.json", ai0.slots);
  c.fact("shotStart", await shot("start", "mtgrab"));

  // ---- the CPU turns: end the human turns at once, record each CPU turn, until every CPU team had ROUNDS turns
  const seen = [], ended = new Set();
  const t0 = Date.now();
  const capMs = Math.max(4, MINUTES - 7) * 60000;
  let lastP = null;
  while (Date.now() - t0 < capMs) {
    const p = await probe(L, INST);
    if (!p || p.scene !== "match") { await sleep(2000); if (p && p.scene !== "match" && Date.now() - t0 > 60000) { log("left the match scene:", p.scene); break; } continue; }
    lastP = p;
    if (p.turn != null && !seen.some((x) => x.turn === p.turn) && p.team != null) seen.push({ turn: p.turn, team: p.team, worm: p.worm, at: Math.round((Date.now() - t0) / 1000) });
    if (p.team === 0 && (p.phase === "play" || p.phase === "intro") && !ended.has(p.turn)) {
      ended.add(p.turn);
      await pt(["turn", "end", "--lease", L, "--inst", INST, "--via", "match"], { timeoutSec: 60, quiet: true });
    }
    const per = [1, 2, 3].map((t) => seen.filter((x) => x.team === t).length);
    // done when every CPU team had ROUNDS turns and the last one is over (the next turn started)
    if (per.every((n) => n >= ROUNDS) && seen.length && seen[seen.length - 1].team === 0) break;
    if (Number(p.match?.water ?? p.water ?? 0) > 0 && p.sudden) { log("sudden death: stopping"); break; }
    await sleep(1500);
  }
  c.fact("turnsSeen", seen);
  c.fact("minutesInTurns", Math.round((Date.now() - t0) / 6000) / 10);
  const watch = arr(J((await luaTry(L, INST, "return AIWATCH.json()", { mod: "va-aiwatch" })).value));
  saveJson("aiwatch.json", watch);
  const aiAll = aiLines(await melangeSince(m0, "\\[w32\\] trace ai: think"));
  saveJson("think.json", aiAll);
  // pair each CPU turn of the watch with its thinking: a turn can think more than once (a move or a weapon that does
  // not end the turn starts a new plan), and a worm's next turn is a whole team rotation away, so every thinking line
  // of the worm before its next turn belongs to this one (thinkMs = the first plan, thinkAll = every plan)
  const doneQ = [...aiAll.dones];
  const cpuTurns = watch.filter((x) => x.ai && x.team > 0).map((x) => {
    const mine = [];
    for (let k = doneQ.findIndex((dd) => dd.worm === x.worm); k >= 0 && mine.length < 8; k = doneQ.findIndex((dd) => dd.worm === x.worm)) {
      const nextTurnOfWorm = watch.find((y) => y.i > x.i && y.worm === x.worm);
      if (nextTurnOfWorm && mine.length) break;
      mine.push(doneQ.splice(k, 1)[0]);
    }
    const think = mine[0] || null;
    const acted = x.tMove != null || x.tWeapon != null || x.tRetreat != null || x.dmg > 0;
    const firstAct = Math.min(...[x.tMove, x.tWeapon, x.tRetreat].filter((v) => v != null));
    return { turn: x.i, team: x.team, worm: x.worm, thinkMs: think ? think.ms : null, thinkAll: mine.map((dd) => dd.ms), firstActMs: Number.isFinite(firstAct) ? Math.round(firstAct * 1000) : null,
      moved: x.maxDist, wep0: x.wep0, wep1: x.wep1 ?? null, retreat: x.tRetreat != null, dmg: x.dmg, acted, phases: x.phases, dt: x.dt };
  });
  // the last record can be a turn still running: judge only the turns that are over
  const over = cpuTurns.filter((x) => watch.some((y) => y.i > x.turn));
  saveJson("cpu-turns.json", cpuTurns);
  c.fact("cpuTurns", over);
  const high = over.filter((x) => x.worm >= 16);
  const t2 = over.filter((x) => x.team === 2), t3 = over.filter((x) => x.team === 3);
  if (SLOTS === 32) {
    c.add("cpu-turns-16plus-on-their-slots", t2.length >= 1 && t3.length >= 1 && t2.every((x) => x.worm >= 16 && x.worm <= 23) && t3.every((x) => x.worm >= 24 && x.worm <= 31),
      JSON.stringify({ team2: t2.map((x) => x.worm), team3: t3.map((x) => x.worm) }));
    c.add("cpu-turns-16plus-act", high.length >= 2 && high.every((x) => x.acted),
      JSON.stringify(high.map((x) => ({ w: x.worm, moved: x.moved, wep: [x.wep0, x.wep1], retreat: x.retreat, dmg: x.dmg }))));
  } else {
    c.add("cpu-turns-on-their-slots", t2.length >= 1 && t3.length >= 1 && t2.every((x) => x.worm >= 8 && x.worm <= 11) && t3.every((x) => x.worm >= 12 && x.worm <= 15),
      JSON.stringify({ team2: t2.map((x) => x.worm), team3: t3.map((x) => x.worm) }));
    c.add("cpu-turns-act", over.length >= 2 && over.every((x) => x.acted), JSON.stringify(over.map((x) => ({ w: x.worm, moved: x.moved, wep: [x.wep0, x.wep1], retreat: x.retreat, dmg: x.dmg }))));
  }
  c.add("cpu-thinking-logged", over.length > 0 && over.every((x) => x.thinkMs != null) && aiAll.starts.length >= over.length,
    `${aiAll.starts.length} starts, ${aiAll.dones.length} done; per turn ${over.map((x) => `${x.worm}:${x.thinkMs}`).join(" ")}`);
  c.add("cpu-turns-per-team", [1, 2, 3].every((t) => over.filter((x) => x.team === t).length >= Math.min(ROUNDS, 2)),
    JSON.stringify([1, 2, 3].map((t) => over.filter((x) => x.team === t).length)));

  // ---- asserts and the layer at the end
  const scan = await melangeSince(m0, SCAN);
  const asserts = scan.filter((l) => /ASSERT|[Aa]ssert/.test(l));
  const fatal = scan.filter((l) => FATAL.test(l));
  saveJson("scan.log", scan.join("\n"));
  c.add("no-fatal-asserts", fatal.length === 0, JSON.stringify({ asserts: asserts.length, fatal: fatal.slice(0, 5).map((l) => l.slice(-160)), kinds: [...new Set(asserts.map((l) => (/ASSERT[^:]*:?\s*(.{0,80})/.exec(l) || [])[1] || l.slice(-60)))].slice(0, 8) }));
  c.fact("hangs", scan.filter((l) => /HANG/.test(l)).length);
  c.fact("addressSpaceLow", scan.filter((l) => /address space low/.test(l)).map((l) => l.slice(-120)));
  const st2 = await w32status();
  c.fact("w32AtEnd", brief(st2));
  c.add("w32-at-end", st2?.mode === SLOTS && (st2?.actors?.overflows ?? 0) === 0 && (st2?.actors?.lowWater ?? 0) >= 8, JSON.stringify(brief(st2)));
  c.fact("shotEnd", await shot("end", "mtgrab"));
  // thinking time summary per team
  const byTeam = {};
  for (const t of [1, 2, 3]) {
    const xs = over.filter((x) => x.team === t && x.thinkMs != null).map((x) => x.thinkMs);
    const fa = over.filter((x) => x.team === t && x.firstActMs != null).map((x) => x.firstActMs);
    byTeam[t] = { n: xs.length, thinkMs: xs, median: median(xs), max: xs.length ? Math.max(...xs) : null, firstActMedian: median(fa) };
  }
  c.fact("thinkByTeam", byTeam);
  saveJson("timing.json", { slots: SLOTS, byTeam, all: over.map((x) => ({ worm: x.worm, team: x.team, thinkMs: x.thinkMs, thinkAll: x.thinkAll, firstActMs: x.firstActMs })) });
  c.fact("lastProbe", lastP);
}

function compare() {
  const rd = (p) => { try { return JSON.parse(fs.readFileSync(`${OUT}/${p}-timing.json`, "utf8")); } catch { return null; } };
  const x = rd("ai32"), y = rd("ai16");
  if (!x || !y) { console.log(JSON.stringify({ ok: false, error: "run ai32 and ai16 first" })); return; }
  const all = (t) => t.all.filter((v) => v.thinkMs != null).map((v) => v.thinkMs);
  const out = { ai32: { byTeam: x.byTeam, median: median(all(x)), max: Math.max(...all(x)) }, ai16: { byTeam: y.byTeam, median: median(all(y)), max: Math.max(...all(y)) } };
  out.ratioMedian = out.ai16.median ? Math.round((out.ai32.median / out.ai16.median) * 100) / 100 : null;
  fs.writeFileSync(`${OUT}/compare.json`, JSON.stringify(out, null, 1));
  console.log(JSON.stringify(out, null, 1));
}

// ================================================================ main
if (PHASE === "compare") { compare(); process.exit(0); }
if (PHASE !== "ai32" && PHASE !== "ai16") { console.error("usage: w32-ai.mjs ai32|ai16|compare"); process.exit(2); }
let result = null;
try { await phaseAi(); } catch (e) { log("stopped:", e.message); if (c) c.add("completed", false, e.message); }
try { if (L) result = await end(); } catch (e) { log("end failed:", e.message); }
console.log(JSON.stringify({ phase: PHASE, lease: result?.lease, pass: result?.pass, checks: c?.list.map((x) => `${x.pass ? "PASS" : "FAIL"} ${x.name}`) }, null, 1));
