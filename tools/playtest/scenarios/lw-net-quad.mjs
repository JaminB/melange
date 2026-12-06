// lw-net-quad.mjs: worms per team on a 3- and 4-peer LocalNet match (task gt-lw-net-quad, MASTER.md section 6
// "LocalNet quad (recipe D)", research-testing.md 4D). The host's Landsraad 1.1 (a test copy, landsraad-lib.mjs
// makeTestCopy) sets All teams to 8; with 3 or 4 teams that is over the 16-worm cap, so the core cuts it down (the
// largest team drops by one, ties to the highest team number): 8/8/8/8 -> 4/4/4/4, 8/8/8 -> 6/5/5. The start is never
// held for it; the Landsraad preview and the log show the cut. One exclusive A+B+C+D lease per run (lease-quad.mjs):
//
//   node lw-net-quad.mjs quad   4 peers (A hosts, B, C, D join): preview "4/4/4/4 (asked 8/8/8/8)" on every peer, the
//                               match plays 4/4/4/4; va-spawns on all four, the tables and spawns.report digests equal,
//                               mlg.rules.applied equal (spawn-only: no turns)
//   node lw-net-quad.mjs tri    3 peers (D stays out, not launched): preview and match 6/5/5, the same spawn checks, then
//                               >= 4 fired turns and pt desync --peers A,B and A,C
//
// Deploy: --ini LocalNet.BasePort=47700 (all four on one port range), LocalNet.MemberLobbyData=1, LocalNet.PeerTimeoutMs=
// 30000 (the loaded box stalls 8-15 s), M6Test.Enabled=1 (the map is picked through WXD.Level.LastPlayed on the host),
// LuaConsole.MatchConsoleOnline=1 (GameInitData read in the match VM). The host makes Create Match with Max Players 4
// (host4, from holo-queue.mjs: pt's net-host route makes Max Players 2); the joiners join one at a time.
// Flags: --out D (evidence), --build <dist>, --landsraad <plugin wt>, --turns n (4, tri only), --map Multi.<name>.
import fs from "node:fs";
import path from "node:path";
import { execFileSync } from "node:child_process";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, rulesFacts, rulesLobby, probe, waitTurn, argv, HERE, NODE } from "./landsraad-lib.mjs";
import { loadConfig, instDir } from "../lib/config.mjs";

const cfg = loadConfig();
const a = argv();
const RUN = String(a._[0] || "quad").toLowerCase();
const DESK = "C:/Users/Jamin/Desktop";
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = a.build || `${WT}/dist-va-lw-019`;
const LSWT = a.landsraad || `${DESK}/melange-plugins-landsraad-11`;
const SPAWNS_MOD = a.spawns || `${DESK}/melange-private-wt-lw/testmods/va-spawns`; // --spawns: the 32-slot checker on 0.20
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const KIT_MOD = `${DESK}/melange-private/testmods/va-kit`;
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/lw-net-quad`).replace(/\\/g, "/");
const AGENT = a.agent || "lw-gt-lw-net-quad";
const DOCS_REPLAYS = "C:/Users/Jamin/Documents/Melange/replays";
const TURNS = Number(a.turns || 4);
const MAP = a.map || "Multi.DinerMight";
fs.mkdirSync(OUT, { recursive: true });

const RUNS = {
  quad: { peers: ["A", "B", "C", "D"], expect: [4, 4, 4, 4], asked: "8/8/8/8", turns: false },
  tri: { peers: ["A", "B", "C"], expect: [6, 5, 5], asked: "8/8/8", turns: true },
};
const R = RUNS[RUN];
if (!R) { console.error(`usage: node lw-net-quad.mjs ${Object.keys(RUNS).join("|")} [--out D]`); process.exit(1); }
const H = "A", PEERS = R.peers, JOIN = PEERS.slice(1), N = PEERS.length;
const TOTAL = R.expect.reduce((x, y) => x + y, 0);

let L = null, c = null;
const J_ = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const lbl = (s) => `lw-gtD-${RUN}-${s}`.slice(0, 44);
const save = (name, v) => fs.writeFileSync(`${OUT}/${RUN}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const listing = (dir) => { try { return fs.readdirSync(dir).sort(); } catch { return []; } };
const freeGb = () => { const sf = fs.statfsSync("C:/"); return +((sf.bavail * sf.bsize) / 1e9).toFixed(1); };
const melange = async (inst, since, grep) => (await logs(L, inst, { since, src: "melange", grep, limit: 20000 })).lines;
const nameOf = (inst) => cfg.instances?.[inst]?.name || inst;
const lsj = async (inst, code) => J_(await lua(L, inst, code, { mod: "landsraad" }));
const spj = async (inst, code) => { for (let k = 0; k < 4; k++) { const r = await luaTry(L, inst, code, { mod: "va-spawns" }); const v = J_(r.value); if (r.ok && v && typeof v === "object") return v; await sleep(700); } return null; };
const rpc = async (inst, method, params = {}) => { const r = await pt(["rpc", "--lease", L, "--inst", inst, method, JSON.stringify(params)], { timeoutSec: 60, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };
const each = async (insts, fn) => Object.fromEntries(await Promise.all(insts.map(async (i) => [i, await fn(i)])));
const seq = async (insts, fn) => { const o = {}; for (const i of insts) o[i] = await fn(i); return o; };

const PEER_VIEW = "local D=LANDSRAAD_DBG local v=D.ST.view() or {} return wum.json.encode({readonly=D.ST.readonly(), peer=D.LOBBY.isPeer(), members=D.ST.TEAMS.memberCount(), teams=v.teams or 'none', worms=D.ST.TEAMS.worms(v), preview=D.ST.TEAMS.preview(v)})";
const PLAN = (n) => `local p=wum.rules.teamPlan({worms=8, spawns='safe'}, ${n}) return wum.json.encode(p)`;

// ---------------------------------------------------------------- lease (A+B+C+D), deploy, launch
function leaseQuad() {
  // lease-quad.mjs holds each pair as it frees and swaps the two holds for one 4-instance lease; on its timeout it hands
  // back the holds, which the next call continues with (and which are released if no lease comes of it)
  let held = { P1: null, P2: null };
  for (let k = 0; k < 6; k++) {
    let line = "";
    try {
      line = execFileSync(NODE, [path.join(HERE, "lease-quad.mjs"), "--agent", AGENT, "--purpose", `worms per team LocalNet ${N} peers: ${RUN} (gt-lw-net-quad)`,
        "--guards", "on,matchStarted", "--max-minutes", "30", "--sec", "400", ...(held.P1 ? ["--p1", held.P1] : []), ...(held.P2 ? ["--p2", held.P2] : [])],
        { encoding: "utf8", env: { ...process.env, PT_MJS: path.join(HERE, "..", "pt.mjs") }, stdio: ["ignore", "pipe", "inherit"], timeout: 460000 });
    } catch (e) { line = String(e.stdout || ""); }
    const j = J_(line.trim().split("\n").pop() || "{}") || {};
    if (j.ok && j.lease) return j.lease;
    log("lease-quad:", JSON.stringify(j).slice(0, 200));
    if (j.held) held = { P1: j.held.P1 || null, P2: j.held.P2 || null };
    else held = { P1: null, P2: null };
  }
  for (const id of Object.values(held)) if (id) execFileSync(NODE, [path.join(HERE, "..", "pt.mjs"), "release", "--id", id], { stdio: "ignore" });
  return null;
}

async function begin() {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`lw-net-quad-${RUN}`);
  c.fact("freeGbAtStart", gb);
  c.fact("run", { ...R, map: MAP });
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  L = leaseQuad();
  if (!L) throw new Error("no 4-instance lease");
  log("lease", L, "peers", PEERS.join(","));
  c.fact("lease", { id: L, peers: PEERS, out: ["A", "B", "C", "D"].filter((i) => !PEERS.includes(i)) });
  const copy = makeTestCopy(LSWT, `${OUT}/landsraad-copy-${RUN}`);
  const mods = [`landsraad=${copy}`, `va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, `va-kit=${KIT_MOD}`];
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--mods", mods.join(","), "--only", "landsraad,va-spawns,va-probe,va-kit", "--exempt", "va-spawns,va-probe,landsraad",
    "--ini", "LocalNet.BasePort=47700", "--ini", "LocalNet.MemberLobbyData=1", "--ini", "LocalNet.PeerTimeoutMs=30000",
    "--ini", `Rules.Dir=Melange/rules-lw-${a.rules || "gtD"}-${RUN}`, "--ini", "M6Test.Enabled=1", "--ini", "LuaConsole.MatchConsoleOnline=1"], { timeoutSec: 400 });
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const iniOk = PEERS.every((i) => { const s = fs.readFileSync(`${instDir(cfg, i)}/Melange.ini`, "utf8"); return /BasePort=47700/.test(s) && /MemberLobbyData=1/.test(s) && /PeerTimeoutMs=30000/.test(s); });
  c.add("ini-localnet", iniOk, "BasePort 47700, MemberLobbyData 1, PeerTimeoutMs 30000 on every peer");
}

/** Launch, boot to the main menu and go on into the NETWORK GAME menu at once (one net-boot retry). */
async function bootNet(i) {
  const l = await pt(["launch", "--lease", L, "--inst", i], { timeoutSec: 300 });
  if (!l.ok) return { launch: l.error || false };
  const b = await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 300 });
  if (!b.ok) return { launch: true, boot: b.failed?.why || b.error || false };
  let nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 300 });
  if (!nb.ok) { c.fact(`net-boot-retry-${i}`, nb.failed?.why || nb.error || "failed"); nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 300 }); }
  return { launch: true, pid: l.pid, boot: true, netBoot: nb.ok || nb.failed?.why || nb.error || false };
}

// Create Match with Max Players left at 4: Game Type, Game Style, Max Players, Private Slots, then the tick
// (holo-queue.mjs host4). Verified by LocalNet's "created lobby ... max 4" and WaitingGameStart.
async function host4() {
  const m = await mark(L, H);
  await keys(L, H, "key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key RETURN;wait 4500;key UP;key UP;key UP;key UP;wait 300;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key RETURN;wait 3000");
  const t0 = Date.now();
  let lines = [];
  while (Date.now() - t0 < 45000) {
    lines = await melange(H, m, "LocalNet: created lobby|WaitingGameStart");
    if (lines.some((l) => /WaitingGameStart/.test(l))) break;
    await sleep(2000);
  }
  return { ok: lines.some((l) => /created lobby .*max 4/.test(l)) && lines.some((l) => /WaitingGameStart/.test(l)), lines: lines.slice(-4) };
}

async function pickMap() {
  const lines = await verb(L, H, `m6t.post2 WXMsg.SetDataResource WXD.Level.LastPlayed ${MAP}`);
  const back = /= "([^"]*)"/.exec((await verb(L, H, "m6t.var WXD.Level.LastPlayed")).find((l) => l.includes("[m6t] var")) || "")?.[1];
  c.fact("pickMap", { post: lines.find((l) => l.includes("post2")) || null, lastPlayed: back });
}

async function members(inst) {
  const r = await luaTry(L, inst, "local s=wum.lobby.state() return wum.json.encode({n=#(s.members or {}), owner=s.owner, inSession=s.inSession, names=(function() local o={} for _,m in ipairs(s.members or {}) do o[#o+1]=m.name end return o end)()})", { mod: "landsraad" });
  return r.ok ? J_(r.value) : { error: r.error };
}

async function toLobby() {
  const boots = await each(PEERS, bootNet);
  c.fact("boots", boots);
  if (!c.add("launch-net-boot", PEERS.every((i) => boots[i].netBoot === true), boots)) return false;
  await pickMap();
  const h = await host4();
  if (!c.add("host4", h.ok, h.lines)) return false;
  await sleep(2500);
  const joins = {};
  for (const i of JOIN) {
    let j = await pt(["flow", "net-join", "--lease", L, "--inst", i], { timeoutSec: 200 });
    if (!j.ok) { c.fact(`net-join-retry-${i}`, j.failed?.why || j.error); await sleep(3000); j = await pt(["flow", "net-join", "--lease", L, "--inst", i], { timeoutSec: 200 }); }
    joins[i] = j.ok || j.failed?.why || j.error;
    await sleep(2500);
  }
  let mem = {};
  const t0 = Date.now();
  while (Date.now() - t0 < 60000) {
    mem = await seq(PEERS, members);
    if (PEERS.every((i) => mem[i]?.n === N)) break;
    await sleep(2500);
  }
  if (!c.add("lobby-members", PEERS.every((i) => mem[i]?.n === N), { joins, members: mem })) return false;
  const cur = await seq(PEERS, async (i) => /= "([^"]*)"/.exec((await verb(L, i, "m6t.var WXD.Level.Current")).find((l) => l.includes("[m6t] var")) || "")?.[1]);
  c.add("lobby-map", PEERS.every((i) => cur[i] === MAP), cur);
  return true;
}

// ---------------------------------------------------------------- the lobby: the host's edit, the preview on every peer
async function lobbyEdit() {
  const mh = await mark(L, H);
  await lsj(H, LS.cleanDraft);
  const e = await lsj(H, "local T=LANDSRAAD_DBG.ST.TEAMS local ok,why=T.setAll(8) LANDSRAAD_DBG.ST.setActive(true) return wum.json.encode({ok=ok, why=why, teams=LANDSRAAD_DBG.ST.doc().teams})");
  c.fact("edit", e);
  // every member acks the published hash
  let hf = null;
  const t0 = Date.now();
  while (Date.now() - t0 < 30000) {
    hf = rulesFacts(await melange(H, mh, "\\[rules\\]"));
    const pub = hf.published[hf.published.length - 1]?.hash16;
    if (pub && hf.agreed.some((x) => x.hash16 === pub && x.n === N)) break;
    await sleep(2000);
  }
  const pub = hf.published[hf.published.length - 1]?.hash16;
  c.add("lobby-agreed", !!pub && hf.agreed.some((x) => x.hash16 === pub && x.n === N), { published: pub, agreed: hf.agreed.slice(-2), waiting: hf.waiting.slice(-2) });
  // the core's plan (the one the apply will use) and the Landsraad preview line for the lobby's team count
  const plan = J_((await luaTry(L, H, PLAN(N), { mod: "landsraad" })).value);
  c.fact("teamPlan", plan);
  const want = `With ${N} teams: ${R.expect.join("/")} (asked ${R.asked}) - the game holds 16 worms.`;
  const views = await seq(PEERS, async (i) => J_((await luaTry(L, i, PEER_VIEW, { mod: "landsraad" })).value));
  save("views.json", views);
  c.add("teamplan-clamp", plan?.clamped === true && JSON.stringify((plan.counts || []).slice(0, N)) === JSON.stringify(R.expect) && plan.total === TOTAL, plan);
  c.add("preview-every-peer", PEERS.every((i) => views[i]?.members === N && Array.isArray(views[i].preview) && views[i].preview.length === 1 && views[i].preview[0] === want),
    Object.fromEntries(PEERS.map((i) => [i, views[i] && { members: views[i].members, preview: views[i].preview, ro: views[i].readonly }])));
  c.add("joiners-readonly-host-counts", JOIN.every((i) => views[i]?.readonly === true && views[i]?.peer === true && (views[i].worms || []).every((n) => n === 8)),
    Object.fromEntries(JOIN.map((i) => [i, views[i] && { ro: views[i].readonly, peer: views[i].peer, worms: views[i].worms }])));
  // the look: the host's Teams tab and one joiner's (docshot shows mod UI), then the panels closed (an open panel
  // swallows the lobby's ready key)
  for (const i of [H, JOIN[JOIN.length - 1]]) {
    await lsj(i, LS.open);
    await lsj(i, 'LANDSRAAD_DBG.SHELL.selectTab("teams") return "ok"');
    await sleep(1500);
    c.fact(`shot-teams-${i}`, await grab(L, i, lbl(`teams-${i}`), "docshot"));
    await lsj(i, LS.close);
  }
  return { mh, pub };
}

async function startMatch() {
  const rs = {};
  for (const i of [...JOIN, H]) { rs[i] = await pt(["flow", "ready", "--lease", L, "--inst", i], { timeoutSec: 120 }); await sleep(1500); }
  const t0 = Date.now();
  let started = {};
  while (Date.now() - t0 < 180000) {
    started = await seq(PEERS, async (i) => (await probe(L, i))?.scene === "match");
    if (PEERS.every((i) => started[i])) break;
    await sleep(3000);
  }
  const st = await rulesLobby(L, H).catch(() => null);
  return c.add("match-started", PEERS.every((i) => started[i]), { ready: Object.fromEntries(Object.entries(rs).map(([k, v]) => [k, v.ok ? v.result || true : v.failed?.why || v.error])), started, hostLobby: st && st.raw });
}

// ---------------------------------------------------------------- the match checks
const appliedOf = (lines) => {
  const rep = lines.map((l, k) => ({ k, m: /\[rules\] lobby: reported applied (\S+)/.exec(l) })).filter((x) => x.m).pop();
  const pass1 = lines.findIndex((l) => /\[spawns\] pass 1/.test(l));
  const teamsLine = lines.find((l) => /\[teams\] applied: teams fnv/.test(l));
  const tm = teamsLine && /teams fnv (\w+) \((\d+) teams, ([\d/]+) worms, solver digest (\w+)\)/.exec(teamsLine);
  const req = lines.find((l) => /\[teams\] \d+ teams?: requested/.test(l)) || "";
  return { raw: rep?.m[1] || null, fields: rep ? rep.m[1].split(";").length : 0, afterPass1: rep && pass1 >= 0 ? rep.k > pass1 : null, pass1: pass1 >= 0,
    teamsFnv: tm?.[1] || null, teamsN: tm ? +tm[2] : null, teamsWorms: tm?.[3] || null, solverDigest: tm?.[4] || null,
    armed: lines.some((l) => /safe spawns armed/.test(l)), requested: req.replace(/^.*\[teams\]/, "[teams]"),
    pass1Line: (lines[pass1] || "").replace(/^.*\[spawns\]/, "[spawns]") };
};

async function matchChecks(m0) {
  const expect = R.expect;
  // 1. the level every peer loaded
  const lvl = await seq(PEERS, async (i) => /current='([^']*)'/.exec((await verb(L, i, "m6t.state")).join(" "))?.[1] ?? null);
  c.add("match-map", PEERS.every((i) => lvl[i] === MAP), lvl);
  // 2. the checker on the settled table, every peer
  const chk = {};
  for (const i of PEERS) {
    let r = null;
    for (let k = 0; k < 60; k++) { r = await spj(i, `return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`); if (r && typeof r.ok === "boolean" && !r.pending) break; await sleep(1000); }
    chk[i] = r;
  }
  save("checker.json", chk);
  c.add("checker-0-problems", PEERS.every((i) => chk[i]?.ok === true && chk[i].worms === TOTAL && JSON.stringify(chk[i].counts) === JSON.stringify(expect)),
    Object.fromEntries(PEERS.map((i) => [i, chk[i] ? { ok: chk[i].ok, worms: chk[i].worms, counts: chk[i].counts, problems: chk[i].problems, notes: chk[i].notes, tick: chk[i].tick } : null])));
  // 3. the worm tables equal on every peer (each against the host's; before any shot: the worms rest)
  const tab = await seq(PEERS, (i) => spj(i, "return wum.json.encode(SPAWNS.table())"));
  save("tables.json", tab);
  const rows = (t) => (t?.worms || []).map((w) => ({ slot: w.slot, team: w.team, pip: w.pip, x: w.x, y: w.y, z: w.z })).sort((p, q) => p.slot - q.slot);
  const th = rows(tab[H]);
  const diff = {};
  for (const i of JOIN) {
    const tj = rows(tab[i]);
    diff[i] = { worms: tj.length, differ: th.filter((w) => { const o = tj.find((x) => x.slot === w.slot); return !o || o.team !== w.team || o.pip !== w.pip || Math.hypot(o.x - w.x, o.y - w.y, o.z - w.z) > 0.05; }).map((w) => w.slot), tick: tab[i]?.tick };
  }
  c.add("tables-equal", th.length === TOTAL && JOIN.every((i) => diff[i].worms === TOTAL && diff[i].differ.length === 0), { host: th.length, joiners: diff });
  // 4. spawns.report on every peer: the same digest, 0 unsolved
  const rep = {};
  for (const i of PEERS) {
    let x = null;
    for (let k = 0; k < 30; k++) { const r = await rpc(i, "spawns.report"); x = r?.report || r; if (x?.watch?.over || x?.ran === false || x?.error) break; await sleep(1000); }
    rep[i] = x;
  }
  save("spawns-report.json", rep);
  const brief = (r) => r && { ran: r.ran, active: r.active, kept: r.kept, moved: r.moved, unsolved: r.unsolved, digest: r.digest, watchDigest: r.watchDigest, sweeps: r.sweeps, ms: r.ms, seed: r.seed, watch: r.watch && { over: r.watch.over, ticks: r.watch.ticks, moves: r.watch.moves } };
  c.add("spawns-report-equal", !!rep[H]?.digest && PEERS.every((i) => rep[i]?.digest === rep[H].digest && rep[i]?.watchDigest === rep[H].watchDigest && rep[i]?.unsolved === 0 && rep[i]?.active === TOTAL),
    Object.fromEntries(PEERS.map((i) => [i, brief(rep[i])])));
  // 5. the clamp and applied lines, the host's applied check for every member
  const lines = {}, ap = {};
  for (const i of PEERS) { lines[i] = await melange(i, m0[i], "\\[rules\\]|\\[teams\\]|\\[spawns\\]"); ap[i] = appliedOf(lines[i]); }
  save("applied.json", ap);
  const wantReq = new RegExp(`^\\[teams\\] ${N} teams: requested ${R.asked} -> ${expect.join("/")} \\(16-worm cap\\)`);
  c.add("clamp-logged-every-peer", PEERS.every((i) => wantReq.test(ap[i].requested)), Object.fromEntries(PEERS.map((i) => [i, ap[i].requested.slice(0, 160)])));
  c.add("applied-4-field-after-pass1", PEERS.every((i) => ap[i].fields === 4 && ap[i].afterPass1 === true && ap[i].armed && ap[i].raw === ap[H].raw && ap[i].teamsFnv === ap[H].teamsFnv && ap[i].teamsN === N && ap[i].teamsWorms === expect.join("/")),
    Object.fromEntries(PEERS.map((i) => [i, { raw: ap[i].raw, fields: ap[i].fields, afterPass1: ap[i].afterPass1, armed: ap[i].armed, teams: `${ap[i].teamsN} ${ap[i].teamsWorms}`, digest: ap[i].solverDigest }])));
  const hf = rulesFacts(lines[H]);
  const mism = PEERS.flatMap((i) => rulesFacts(lines[i]).mismatch);
  c.add("applied-check-ok-no-mismatch", JOIN.every((i) => hf.checks.some((x) => x.startsWith(`${nameOf(i)} ok`))) && mism.length === 0, { hostChecks: hf.checks, mismatch: mism });
  // 6. the team order (the game's deal) the same on every peer, and GameInitData's counts per team index
  const teams = await seq(PEERS, async (i) => J_((await luaTry(L, i, "return wum.json.encode(wum.game.teams())", { mod: null, target: "client" })).value));
  // the match VM runs Lua 5.0 (no `#`): build the string by concatenation
  const gidCode = 'local g = QueryContainer("GM.GameInitData") return tostring(g.NumberOfTeams) .. "|" .. tostring(g.T1_Name) .. ":" .. tostring(g.T1_NumOfWorms) .. "|" .. tostring(g.T2_Name) .. ":" .. tostring(g.T2_NumOfWorms) .. "|" .. tostring(g.T3_Name) .. ":" .. tostring(g.T3_NumOfWorms) .. "|" .. tostring(g.T4_Name) .. ":" .. tostring(g.T4_NumOfWorms)';
  const gidRaw = await seq(PEERS, (i) => luaTry(L, i, gidCode, { target: "match" }));
  const gid = Object.fromEntries(PEERS.map((i) => [i, gidRaw[i].ok ? J_(gidRaw[i].value) : `error: ${String(gidRaw[i].error).slice(0, 200)}`]));
  const order = (t) => (t || []).map((x) => x.name);
  c.fact("teamOrder", { teams, gameInitData: gid });
  const counts = (g) => String(g || "").split("|").slice(1, N + 1).map((s) => +s.split(":").pop());
  c.add("team-index-counts", PEERS.every((i) => JSON.stringify(order(teams[i])) === JSON.stringify(order(teams[H])) && order(teams[i]).length === N && JSON.stringify(counts(gid[i])) === JSON.stringify(expect) && String(gid[i]).split("|")[0] === String(N)),
    { order: Object.fromEntries(PEERS.map((i) => [i, order(teams[i])])), gameInitData: gid, expect });
}

/** >= TURNS fired turns: select by va-kit (every peer at one tick), fire by va.press on the active machine only. */
async function playTurns() {
  let after = 0, fired = 0, tries = 0;
  const per = [];
  while (fired < TURNS && tries < TURNS + 5) {
    tries++;
    const w = await waitTurn(L, after, 150);
    if (!w.ok) { per.push({ wait: w.why || w.error }); break; }
    const X = w.local, T = w.turn;
    const sel = await pt(["turn", "select", "--lease", L, "--inst", X, "--weapon", "bazooka", "--via", "kit"], { timeoutSec: 60, quiet: true });
    const f = await pt(["turn", "fire", "--lease", L, "--inst", X, "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], { timeoutSec: 90, quiet: true });
    if (f.ok) fired++;
    const st = {};
    for (const i of PEERS) { const s = await pt(["turn", "settle", "--lease", L, "--inst", i, "--turn", String(T), "--sec", "75"], { timeoutSec: 100, quiet: true }); st[i] = s.ok ? "ok" : s.why || "no"; }
    per.push({ turn: T, team: w.team, on: X, select: sel.ok || sel.why, fire: f.ok || f.why, settle: st });
    log(`turn ${T} team ${w.team} on ${X}: select ${sel.ok} fire ${f.ok} ${f.why || sel.why || ""}`);
    after = T;
  }
  c.fact("turns", per);
  c.add("fired-turns", fired >= TURNS, `${fired} fired of ${tries} turns (need ${TURNS}); on ${per.map((p) => p.on || "-").join(",")}`);
}

async function desyncPairs() {
  const res = {};
  for (const x of JOIN) {
    const ds = await pt(["desync", "--lease", L, "--peers", `${H},${x}`, "--turns", "3", "--exempt", "va-spawns,va-probe,landsraad"], { timeoutSec: 220 });
    res[x] = { verdict: ds.verdict, pass: ds.pass, failed: ds.failed, checks: (ds.checks || []).map((k) => `${k.name}:${k.pass}:${String(k.detail).slice(0, 100)}`), error: ds.error };
  }
  save("desync.json", res);
  c.add("desync-per-pair", JOIN.every((x) => res[x].pass === true && res[x].verdict === "PASS"), Object.fromEntries(JOIN.map((x) => [`${H}-${x}`, { verdict: res[x].verdict, failed: res[x].failed, error: res[x].error }])));
}

async function end() {
  if (!L) return null;
  for (const i of PEERS) {
    try { fs.writeFileSync(`${OUT}/${RUN}-${i}-melange-lines.log`, (await melange(i, null, "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[starthold\\]|LocalNet:|ASSERT|Lua error|DESYNC|HANG|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
  }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT, "--worktree", LSWT], { timeoutSec: 240 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 240 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save));
  const before = new Set(fs.readFileSync(`${OUT}/${RUN}-replays-before.txt`, "utf8").split("\n").filter(Boolean));
  const added = listing(DOCS_REPLAYS).filter((f) => !before.has(f));
  const moved = [];
  for (const f of added) if (/^desync-.*\.zip$/.test(f)) { fs.mkdirSync(`${OUT}/bundles`, { recursive: true }); fs.renameSync(`${DOCS_REPLAYS}/${f}`, `${OUT}/bundles/${f}`); moved.push(f); }
  const left = listing(DOCS_REPLAYS).filter((f) => !before.has(f));
  c.add("documents-replays-unchanged", left.length === 0 && listing(DOCS_REPLAYS).length === before.size, { added, movedOut: moved, files: listing(DOCS_REPLAYS).length });
  const out = await finish(L, c, { evDir: OUT });
  save("result.json", { lease: L, pass: out.pass, checks: c.list, facts: c.facts });
  const lease = L; L = null;
  return { lease, pass: out.pass };
}

async function main() {
  await begin();
  if (!(await toLobby())) throw new Error("lobby");
  const m0 = await seq(PEERS, (i) => mark(L, i));
  await lobbyEdit();
  if (!(await startMatch())) throw new Error("no match");
  await sleep(4000);
  c.fact("shot-spawn", await seq(PEERS, (i) => grab(L, i, lbl(`spawn-${i}`), "mtgrab")));
  await matchChecks(m0);
  if (R.turns) { await playTurns(); await desyncPairs(); }
}

let failed = null;
try { await main(); } catch (e) { failed = e; log("stopped:", e.stack || e.message); if (c) c.add("completed", false, String(e.message || e)); }
const res = await end();
console.log(JSON.stringify({ ok: !!res?.pass && !failed, run: RUN, lease: res?.lease, failed: c ? c.list.filter((x) => !x.pass).map((x) => `${x.name}: ${x.detail}`.slice(0, 300)) : [String(failed)] }));
process.exit(res?.pass && !failed ? 0 : 1);
