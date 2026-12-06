// w32-net-quad.mjs: Melange 0.20's 32 worms on a 4-peer LocalNet match (task gt-w32-net-quad; MASTER section 8 tests 11
// and 12, the net half). Based on lw-net-quad.mjs (the quad lobby) and w32-net-pair.mjs (the 32-slot checks). One
// exclusive A+B+C+D lease per run (lease-quad.mjs), all four on the same 0.20 build with the Landsraad 1.2 test copy:
//
//   node w32-net-quad.mjs quad   A hosts, B, C, D join. The host's Landsraad 1.2 sets All teams 8 in the lobby (4
//                                members, so it writes {worms 8, spawns safe, slots 32} by itself); every peer's preview
//                                reads "With 4 teams: 8/8/8/8 - 32 worms (every player needs Melange 0.20)." and its
//                                document carries slots 32; every member acks; the start is not held. At the match start
//                                teams.w32 is mode 32 with 32 active on every peer, va-spawns says 0 problems of 32 and
//                                the tables are equal, spawns.report digests and the applied forms are equal. Then >= 12
//                                turns (round 1 = slots 0, 8, 16, 24), a bazooka fired by the active machine only
//                                (va.press), pt desync per pair, no TurnEndValFailed, actors low-water >= 8 on every peer.
//
// Multi-round (MASTER test 12, online half) is NOT run, because an online match has one round whatever Wins says [V]:
// GameLogicService::HandleEndOfGame (0x4fb880) reads Wins from GM.SchemeData (0x4fbfdf: mov ebp, [esi+0x114]), bumps the
// winner's rounds won (0x4f51f0: inc [team+0x14]), and then, when AppDataService::IsLocalGame (0x4d3ed0) is false,
// sets ebp = 1 (0x4fc10d) before `cmp ebx, ebp; jb next-round` (0x4fc157). So deciding round 1 online always ends the
// match on the results screen, which these runs must never reach. docs/w32-re.md has the listing.
//
// Deploy: --ini LocalNet.BasePort=47700, LocalNet.MemberLobbyData=1, LocalNet.PeerTimeoutMs=30000 (the loaded box stalls
// 8-15 s), M6Test.Enabled=1 (the host picks the map through WXD.Level.LastPlayed), LuaConsole.MatchConsoleOnline=1
// (GameInitData read in the match VM), a clean Rules.Dir per run; mods landsraad (test copy), va-spawns (the 32-slot
// checker), va-probe, va-kit, foldspace. Lease: --guards on,matchStarted, --max-minutes 45, --agent w32-gt-w32-net-quad.
// Flags: --out D (evidence), --build <dist> (default dist-va-w32ai), --landsraad <plugin worktree>, --turns n (12),
//        --map Multi.<name>, --rules <tag>.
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
const BUILD = String(a.build || `${WT}/dist-va-w32ai`);
const LSWT = String(a.landsraad || `${DESK}/melange-plugins-landsraad-12`);
const SPAWNS_MOD = `${DESK}/melange-private-wt-w32/testmods/va-spawns`;
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const KIT_MOD = `${DESK}/melange-private/testmods/va-kit`;
const FOLDSPACE = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/w32-net-quad`).replace(/\\/g, "/");
const AGENT = String(a.agent || "w32-gt-w32-net-quad");
const DOCS_REPLAYS = "C:/Users/Jamin/Documents/Melange/replays";
const TURNS = Number(a.turns || 12);
const MAP = String(a.map || "Multi.DinerMight");
const STAMP = new Date().toISOString().replace(/\D/g, "").slice(4, 12);
fs.mkdirSync(OUT, { recursive: true });

const RUNS = {
  quad: { peers: ["A", "B", "C", "D"], expect: [8, 8, 8, 8], round1: [0, 8, 16, 24] },
};
const R = RUNS[RUN];
if (!R) { console.error(`usage: node w32-net-quad.mjs ${Object.keys(RUNS).join("|")} [--out D]`); process.exit(1); }
const H = "A", PEERS = R.peers, JOIN = PEERS.slice(1), N = PEERS.length;
const TOTAL = R.expect.reduce((x, y) => x + y, 0);

let L = null, c = null;
const J_ = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const lbl = (s) => `w32-gtnq-${RUN}-${s}`.slice(0, 44);
const save = (name, v) => fs.writeFileSync(`${OUT}/${RUN}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const listing = (dir) => { try { return fs.readdirSync(dir).sort(); } catch { return []; } };
const freeGb = () => { const sf = fs.statfsSync("C:/"); return +((sf.bavail * sf.bsize) / 1e9).toFixed(1); };
const melange = async (inst, since, grep) => (await logs(L, inst, { since, src: "melange", grep, limit: 20000 })).lines;
const nameOf = (inst) => cfg.instances?.[inst]?.name || inst;
const lsj = async (inst, code) => J_(await lua(L, inst, code, { mod: "landsraad" }));
const spj = async (inst, code) => { for (let k = 0; k < 4; k++) { const r = await luaTry(L, inst, code, { mod: "va-spawns" }); const v = J_(r.value); if (r.ok && v && typeof v === "object") return v; await sleep(700); } return null; };
const rpc = async (inst, method, params = {}) => { const r = await pt(["rpc", "--lease", L, "--inst", inst, method, JSON.stringify(params)], { timeoutSec: 60, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };
const each = async (insts, fn) => Object.fromEntries(await Promise.all(insts.map(async (i) => [i, await fn(i)])));
const none = (p) => p == null || p === 0 || (typeof p === "object" && Object.keys(p).length === 0);
const seq = async (insts, fn) => { const o = {}; for (const i of insts) o[i] = await fn(i); return o; };

const PEER_VIEW = "local D=LANDSRAAD_DBG local v=D.ST.view() or {} local t=v.teams return wum.json.encode({readonly=D.ST.readonly(), peer=D.LOBBY.isPeer(), members=D.ST.TEAMS.memberCount(), teams=t or 'none', slots=(type(t)=='table' and t.slots) or 0, worms=D.ST.TEAMS.worms(v), preview=D.ST.TEAMS.preview(v), cap32=D.ST.TEAMS.cap32()})";
const PLAN = (n) => `local p=wum.rules.teamPlan({worms=8, spawns='safe', slots=32}, ${n}) return wum.json.encode(p)`;
const WANT_PREVIEW = `With ${N} teams: ${R.expect.join("/")} - ${TOTAL} worms (every player needs Melange 0.20).`;

// ---------------------------------------------------------------- the 0.20 layer and the logs
async function w32status(inst) {
  for (let i = 0; i < 3; i++) {
    const lines = await verb(L, inst, "teams.w32");
    const l = [...lines].reverse().find((s) => s.includes("[w32] status "));
    if (l) { try { return JSON.parse(l.slice(l.indexOf("[w32] status ") + 13)); } catch { /* */ } }
    await sleep(1500);
  }
  return null;
}
const wbrief = (s) => s && { ready: s.ready, mode: s.mode, active: s.active, activeMask: s.activeMask, active16plus: s.active16plus,
  actors: s.actors && { cap: s.actors.cap, free: s.actors.free, lowWater: s.actors.lowWater, overflows: s.actors.overflows }, fnv: s.fnv ?? s.patchFnv ?? s.sets?.fnv };
async function w32all(when) {
  const out = await seq(PEERS, async (i) => wbrief(await w32status(i)));
  c.fact(`w32-${when}`, out);
  save(`w32-${when}.json`, out);
  return out;
}
function w32Check(when, st) {
  const ok = PEERS.every((i) => st[i] && st[i].ready === true && st[i].mode === 32 && (when !== "start" || st[i].active === TOTAL) && !(st[i].actors?.overflows > 0));
  c.add(`w32-status-${when}`, ok, st);
  if (when === "end") {
    c.add("actors-lowWater-ge-8", PEERS.every((i) => typeof st[i]?.actors?.lowWater === "number" && st[i].actors.lowWater >= 8 && !(st[i].actors.overflows > 0)),
      Object.fromEntries(PEERS.map((i) => [i, st[i]?.actors])));
    c.add("patch-set-equal", PEERS.every((i) => st[i]?.fnv != null && st[i].fnv === st[H]?.fnv), Object.fromEntries(PEERS.map((i) => [i, st[i]?.fnv])));
  }
}
/** ASSERT lines of each game's whole Melange.log (every game was launched by this lease), the fatal ones, TurnEndValFailed. */
async function healthChecks() {
  const out = {};
  for (const i of PEERS) {
    const as = await melange(i, null, "ASSERT");
    const fatal = as.filter((l) => /kMaxWorms|m_nFreeActorListIndex|CommentService/.test(l));
    const tev = [...await melange(i, null, "TurnEndValFailed|Net\\.Error\\."), ...(await logs(L, i, { src: "net", grep: "TurnEndValFailed|Net\\.Error\\.", limit: 200 })).lines];
    out[i] = { asserts: as.length, fatal: fatal.map((l) => l.slice(l.indexOf("ASSERT")).slice(0, 200)), sample: [...new Set(as.map((l) => (/ASSERT.{0,90}/.exec(l) || [""])[0]))].slice(0, 6), netErrors: tev.slice(0, 6) };
  }
  save("health.json", out);
  c.add("no-kMaxWorms-or-actor-assert", PEERS.every((i) => out[i].fatal.length === 0), Object.fromEntries(PEERS.map((i) => [i, { asserts: out[i].asserts, fatal: out[i].fatal, sample: out[i].sample }])));
  c.add("no-TurnEndValFailed", PEERS.every((i) => !out[i].netErrors.some((l) => /TurnEndValFailed/.test(l))), Object.fromEntries(PEERS.map((i) => [i, out[i].netErrors])));
  return out;
}

// ---------------------------------------------------------------- lease (A+B+C+D), deploy, launch
function leaseQuad() {
  let held = { P1: null, P2: null };
  for (let k = 0; k < 6; k++) {
    let line = "";
    try {
      line = execFileSync(NODE, [path.join(HERE, "lease-quad.mjs"), "--agent", AGENT, "--purpose", `32 worms LocalNet 4 peers: ${RUN} (gt-w32-net-quad)`,
        "--guards", "on,matchStarted", "--max-minutes", "45", "--sec", "400", ...(held.P1 ? ["--p1", held.P1] : []), ...(held.P2 ? ["--p2", held.P2] : [])],
        { encoding: "utf8", env: { ...process.env, PT_MJS: path.join(HERE, "..", "pt.mjs") }, stdio: ["ignore", "pipe", "inherit"], timeout: 460000 });
    } catch (e) { line = String(e.stdout || ""); }
    const j = J_(line.trim().split("\n").pop() || "{}") || {};
    if (j.ok && j.lease) return j.lease;
    log("lease-quad:", JSON.stringify(j).slice(0, 200));
    held = j.held ? { P1: j.held.P1 || null, P2: j.held.P2 || null } : { P1: null, P2: null };
  }
  for (const id of Object.values(held)) if (id) execFileSync(NODE, [path.join(HERE, "..", "pt.mjs"), "release", "--id", id], { stdio: "ignore" });
  return null;
}

async function begin() {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`w32-net-quad-${RUN}`);
  c.fact("freeGbAtStart", gb);
  c.fact("run", { ...R, map: MAP, build: BUILD, landsraad: LSWT, turns: TURNS });
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  L = leaseQuad();
  if (!L) throw new Error("no 4-instance lease");
  log("lease", L, "peers", PEERS.join(","));
  c.fact("lease", { id: L, peers: PEERS });
  const copy = makeTestCopy(LSWT, `${OUT}/landsraad12-${RUN}`);
  const mods = [`landsraad=${copy}`, `va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, `va-kit=${KIT_MOD}`, `foldspace=${FOLDSPACE}`];
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--mods", mods.join(","), "--only", "landsraad,va-spawns,va-probe,va-kit,foldspace", "--exempt", "va-spawns,va-probe,landsraad",
    "--ini", "LocalNet.BasePort=47700", "--ini", "LocalNet.MemberLobbyData=1", "--ini", "LocalNet.PeerTimeoutMs=30000",
    "--ini", `Rules.Dir=Melange/rules-w32-gtnq-${a.rules || RUN}-${STAMP}`, "--ini", "M6Test.Enabled=1", "--ini", "LuaConsole.MatchConsoleOnline=1"], { timeoutSec: 400 });
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const iniOk = PEERS.every((i) => { const s = fs.readFileSync(`${instDir(cfg, i)}/Melange.ini`, "utf8"); return /BasePort=47700/.test(s) && /MemberLobbyData=1/.test(s) && /PeerTimeoutMs=30000/.test(s); });
  c.add("ini-localnet", iniOk, "BasePort 47700, MemberLobbyData 1, PeerTimeoutMs 30000 on every peer");
  const lsv = Object.fromEntries(PEERS.map((i) => [i, J_(fs.readFileSync(`${instDir(cfg, i)}/Mods/landsraad/spice.json`, "utf8"))?.version]));
  c.add("landsraad-1.2-every-peer", PEERS.every((i) => /^1\.2\./.test(String(lsv[i]))), lsv);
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

// Create Match with Max Players left at 4 (holo-queue.mjs host4; pt's net-host route makes Max Players 2).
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
  const vers = await seq(PEERS, async (i) => ((await melange(i, null, "Melange 0\\.\\d+\\.\\d+ starting")).pop() || "").replace(/^.*(Melange 0\.\d+\.\d+).*$/, "$1"));
  c.add("builds-0.20-every-peer", PEERS.every((i) => vers[i] === "Melange 0.20.0"), vers);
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
  const e = await lsj(H, "local T=LANDSRAAD_DBG.ST.TEAMS local ok,why=T.setAll(8) LANDSRAAD_DBG.ST.setActive(true) local d=wum.rules.draft() return wum.json.encode({ok=ok, why=why, members=T.memberCount(), teams=(d and d.teams) or 'none'})");
  c.add("host-doc-slots-32", e?.ok !== false && e?.teams?.worms === 8 && e?.teams?.slots === 32 && e?.teams?.spawns === "safe" && e?.members === N, e);
  // every member acks the published hash
  let hf = null;
  const t0 = Date.now();
  while (Date.now() - t0 < 40000) {
    hf = rulesFacts(await melange(H, mh, "\\[rules\\]"));
    const pub = hf.published[hf.published.length - 1]?.hash16;
    if (pub && hf.agreed.some((x) => x.hash16 === pub && x.n === N)) break;
    await sleep(2000);
  }
  const pub = hf.published[hf.published.length - 1]?.hash16;
  const st = await rulesLobby(L, H).catch(() => null);
  save("lobby-state.json", st);
  c.add("every-peer-acks", !!pub && hf.agreed.some((x) => x.hash16 === pub && x.n === N) && (st?.members || []).length === N && (st?.members || []).every((m) => m.ack === "ok"),
    { published: pub, agreed: hf.agreed.slice(-2), waiting: hf.waiting.slice(-2), members: st?.members, holding: st?.holding });
  // the core's plan for the lobby and the Landsraad preview line on every peer
  const plan = J_((await luaTry(L, H, PLAN(N), { mod: "landsraad" })).value);
  c.fact("teamPlan", plan);
  c.add("teamplan-32", plan?.clamped === false && JSON.stringify((plan.counts || []).slice(0, N)) === JSON.stringify(R.expect) && plan.total === TOTAL && plan.cap === 32, plan);
  const views = await seq(PEERS, async (i) => J_((await luaTry(L, i, PEER_VIEW, { mod: "landsraad" })).value));
  save("views.json", views);
  c.add("preview-every-peer", PEERS.every((i) => views[i]?.members === N && Array.isArray(views[i].preview) && views[i].preview.length === 1 && views[i].preview[0] === WANT_PREVIEW),
    Object.fromEntries(PEERS.map((i) => [i, views[i] && { members: views[i].members, preview: views[i].preview, ro: views[i].readonly }])));
  c.add("doc-slots-32-every-peer", PEERS.every((i) => views[i]?.slots === 32 && views[i]?.cap32 === true && (views[i].worms || []).every((n) => n === 8)),
    Object.fromEntries(PEERS.map((i) => [i, views[i] && { slots: views[i].slots, cap32: views[i].cap32, worms: views[i].worms }])));
  c.add("joiners-readonly", JOIN.every((i) => views[i]?.readonly === true && views[i]?.peer === true), Object.fromEntries(JOIN.map((i) => [i, views[i] && { ro: views[i].readonly, peer: views[i].peer }])));
  // the look: the host's Teams tab and one joiner's (docshot shows mod UI), then the panels closed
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
  const mh = await mark(L, H);
  const rs = {};
  for (const i of [...JOIN, H]) { rs[i] = await pt(["flow", "ready", "--lease", L, "--inst", i], { timeoutSec: 120 }); await sleep(1500); }
  const t0 = Date.now();
  let started = {};
  while (Date.now() - t0 < 180000) {
    started = await seq(PEERS, async (i) => (await probe(L, i))?.scene === "match");
    if (PEERS.every((i) => started[i])) break;
    await sleep(3000);
  }
  const hold = (await melange(H, mh, "\\[starthold\\]|start was attempted|lobby: waiting")).map((l) => l.replace(/^.*\[(starthold|rules)\]/, "[$1]"));
  save("start-hold-lines.txt", hold.join("\n"));
  c.add("start-not-held", !hold.some((l) => /\[starthold\] rules|holding|can't use these rules/.test(l)), hold.slice(-4));
  return c.add("match-started", PEERS.every((i) => started[i]), { ready: Object.fromEntries(Object.entries(rs).map(([k, v]) => [k, v.ok ? v.result || true : v.failed?.why || v.error])), started });
}

// ---------------------------------------------------------------- the match checks
const appliedOf = (lines) => {
  const rep = lines.map((l, k) => ({ k, m: /\[rules\] lobby: reported applied (\S+)/.exec(l) })).filter((x) => x.m).pop();
  const pass1 = lines.findIndex((l) => /\[spawns\] pass 1/.test(l));
  const teamsLine = lines.find((l) => /\[teams\] applied: teams fnv/.test(l));
  const tm = teamsLine && /teams fnv (\w+) \((\d+) teams, ([\d/]+) worms, solver digest (\w+)\)/.exec(teamsLine);
  return { raw: rep?.m[1] || null, fields: rep ? rep.m[1].split(";").length : 0, afterPass1: rep && pass1 >= 0 ? rep.k > pass1 : null, pass1: pass1 >= 0,
    teamsFnv: tm?.[1] || null, teamsN: tm ? +tm[2] : null, teamsWorms: tm?.[3] || null, solverDigest: tm?.[4] || null,
    armed: lines.some((l) => /safe spawns armed/.test(l)), requested: (lines.find((l) => /\[teams\] \d+ teams?: requested/.test(l)) || "").replace(/^.*\[teams\]/, "[teams]"),
    mode: lines.filter((l) => /\[w32\] mode /.test(l)).map((l) => l.replace(/^.*\[w32\]/, "[w32]")) };
};

async function matchChecks(m0) {
  const expect = R.expect;
  const lvl = await seq(PEERS, async (i) => /current='([^']*)'/.exec((await verb(L, i, "m6t.state")).join(" "))?.[1] ?? null);
  c.add("match-map", PEERS.every((i) => lvl[i] === MAP), lvl);
  // the checker on the settled table, every peer
  const chk = {};
  for (const i of PEERS) {
    let r = null;
    for (let k = 0; k < 60; k++) { r = await spj(i, `return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`); if (r && typeof r.ok === "boolean" && !r.pending) break; await sleep(1000); }
    chk[i] = r;
  }
  save("checker.json", chk);
  c.add("checker-0-invalid-of-32", PEERS.every((i) => chk[i]?.ok === true && chk[i].worms === TOTAL && chk[i].slots === 32 && JSON.stringify(chk[i].counts) === JSON.stringify(expect) && none(chk[i].problems)),
    Object.fromEntries(PEERS.map((i) => [i, chk[i] ? { ok: chk[i].ok, worms: chk[i].worms, slots: chk[i].slots, counts: chk[i].counts, problems: chk[i].problems, notes: chk[i].notes, tick: chk[i].tick } : null])));
  // the worm tables equal on every peer (each against the host's; before any shot: the worms rest)
  const tab = await seq(PEERS, (i) => spj(i, "return wum.json.encode(SPAWNS.table())"));
  save("tables.json", tab);
  const rows = (t) => (t?.worms || []).map((w) => ({ slot: w.slot, team: w.team, pip: w.pip, x: w.x, y: w.y, z: w.z })).sort((p, q) => p.slot - q.slot);
  const th = rows(tab[H]);
  const diff = {};
  for (const i of JOIN) {
    const tj = rows(tab[i]);
    diff[i] = { worms: tj.length, differ: th.filter((w) => { const o = tj.find((x) => x.slot === w.slot); return !o || o.team !== w.team || o.pip !== w.pip || Math.hypot(o.x - w.x, o.y - w.y, o.z - w.z) > 0.05; }).map((w) => w.slot), tick: tab[i]?.tick };
  }
  c.add("checker-tables-equal", th.length === TOTAL && th.some((w) => w.slot >= 16) && JOIN.every((i) => diff[i].worms === TOTAL && diff[i].differ.length === 0), { host: th.length, slots: th.map((w) => w.slot).join(","), joiners: diff });
  // spawns.report on every peer: the same digest, 0 unsolved
  const rep = {};
  for (const i of PEERS) {
    let x = null;
    for (let k = 0; k < 30; k++) { const r = await rpc(i, "spawns.report"); x = r?.report || r; if (x?.watch?.over || x?.ran === false || x?.error) break; await sleep(1000); }
    rep[i] = x;
  }
  save("spawns-report.json", rep);
  const brief = (r) => r && { ran: r.ran, active: r.active, kept: r.kept, moved: r.moved, unsolved: r.unsolved, digest: r.digest, watchDigest: r.watchDigest, ms: r.ms, seed: r.seed, watch: r.watch && { over: r.watch.over, ticks: r.watch.ticks, moves: r.watch.moves } };
  c.add("spawns-digests-equal", !!rep[H]?.digest && PEERS.every((i) => rep[i]?.digest === rep[H].digest && rep[i]?.watchDigest === rep[H].watchDigest && rep[i]?.unsolved === 0 && rep[i]?.active === TOTAL),
    Object.fromEntries(PEERS.map((i) => [i, brief(rep[i])])));
  // the applied lines, the teams line, the mode switch, the host's applied check
  const lines = {}, ap = {};
  for (const i of PEERS) { lines[i] = await melange(i, m0[i], "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[w32\\] mode"); ap[i] = appliedOf(lines[i]); }
  save("applied.json", ap);
  c.add("applied-forms-equal", PEERS.every((i) => ap[i].fields === 4 && ap[i].afterPass1 === true && ap[i].armed && ap[i].raw === ap[H].raw && ap[i].teamsFnv === ap[H].teamsFnv && ap[i].solverDigest === ap[H].solverDigest && ap[i].teamsN === N && ap[i].teamsWorms === expect.join("/")),
    Object.fromEntries(PEERS.map((i) => [i, { raw: ap[i].raw, fields: ap[i].fields, afterPass1: ap[i].afterPass1, armed: ap[i].armed, teams: `${ap[i].teamsN} ${ap[i].teamsWorms}`, digest: ap[i].solverDigest, requested: ap[i].requested.slice(0, 140) }])));
  const hf = rulesFacts(lines[H]);
  const mism = PEERS.flatMap((i) => rulesFacts(lines[i]).mismatch);
  c.add("applied-check-ok-no-mismatch", JOIN.every((i) => hf.checks.some((x) => x.startsWith(`${nameOf(i)} ok`))) && mism.length === 0, { hostChecks: hf.checks, mismatch: mism });
  c.add("w32-mode-16-to-32-every-peer", PEERS.every((i) => ap[i].mode.some((l) => /mode 16 -> 32/.test(l))), Object.fromEntries(PEERS.map((i) => [i, ap[i].mode])));
  // the team order (the game's deal) the same on every peer, and GameInitData's counts per team index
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
  while (fired < TURNS && tries < TURNS + 6) {
    tries++;
    const w = await waitTurn(L, after, 150);
    if (!w.ok) { per.push({ wait: w.why || w.error }); log("turn wait failed", w.why || w.error); break; }
    const X = w.local, T = w.turn;
    const others = Object.entries(w.byInst || {}).filter(([i, b]) => i !== X && b?.localTurn).map(([i]) => i);
    const sel = await pt(["turn", "select", "--lease", L, "--inst", X, "--weapon", "bazooka", "--via", "kit"], { timeoutSec: 60, quiet: true });
    const f = await pt(["turn", "fire", "--lease", L, "--inst", X, "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], { timeoutSec: 90, quiet: true });
    if (f.ok) fired++;
    const st = {};
    for (const i of PEERS) { const s = await pt(["turn", "settle", "--lease", L, "--inst", i, "--turn", String(T), "--sec", "75"], { timeoutSec: 100, quiet: true }); st[i] = s.ok ? "ok" : s.why || "no"; }
    per.push({ turn: T, team: w.team, worm: w.worm ?? null, on: X, othersLocal: others, select: sel.ok || sel.why, fire: f.ok || f.why, settle: st });
    log(`turn ${T} team ${w.team} worm ${w.worm} on ${X}: select ${sel.ok} fire ${f.ok} ${f.why || sel.why || ""}`);
    after = T;
  }
  c.fact("turns", per);
  save("turns.json", per);
  const played = per.filter((p) => p.turn != null);
  c.add("fired-turns", fired >= TURNS, `${fired} fired of ${tries} turns (need ${TURNS}); on ${per.map((p) => p.on || "-").join(",")}; worms ${played.map((p) => p.worm).join(",")}`);
  const r1 = played.slice(0, N).map((p) => p.worm).sort((x, y) => x - y);
  c.add("round1-slots-0-8-16-24", JSON.stringify(r1) === JSON.stringify(R.round1), { round1: played.slice(0, N).map((p) => ({ turn: p.turn, team: p.team, worm: p.worm, on: p.on })) });
  c.add("every-machine-active-once", PEERS.every((i) => played.some((p) => p.on === i)) && played.every((p) => p.othersLocal.length === 0), { on: played.map((p) => p.on).join(","), othersLocal: played.filter((p) => p.othersLocal.length).map((p) => ({ turn: p.turn, others: p.othersLocal })) });
  c.add("slots-16-plus-played", played.some((p) => p.worm >= 16 && p.worm < 24) && played.some((p) => p.worm >= 24), played.map((p) => p.worm).join(","));
  return per;
}

async function desyncPairs() {
  const res = {};
  for (const x of JOIN) {
    const ds = await pt(["desync", "--lease", L, "--peers", `${H},${x}`, "--turns", "3", "--exempt", "va-spawns,va-probe,landsraad"], { timeoutSec: 240 });
    res[x] = { verdict: ds.verdict, pass: ds.pass, failed: ds.failed, checks: (ds.checks || []).map((k) => `${k.name}:${k.pass}:${String(k.detail).slice(0, 110)}`), error: ds.error };
  }
  save("desync.json", res);
  c.add("desync-per-pair", JOIN.every((x) => res[x].pass === true && res[x].verdict === "PASS"), Object.fromEntries(JOIN.map((x) => [`${H}-${x}`, { verdict: res[x].verdict, failed: res[x].failed, error: res[x].error, checks: res[x].checks.slice(0, 6) }])));
}

async function end() {
  if (!L) return null;
  for (const i of PEERS) {
    try { fs.writeFileSync(`${OUT}/${RUN}-${i}-melange-lines.log`, (await melange(i, null, "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[starthold\\]|\\[w32\\]|\\[wormsign\\]|LocalNet:|ASSERT|Lua error|DESYNC|HANG|TurnEndVal|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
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
  w32Check("start", await w32all("start"));
  c.fact("shot-spawn", await seq(PEERS, (i) => grab(L, i, lbl(`spawn-${i}`), "mtgrab")));
  await matchChecks(m0);
  await playTurns();
  c.fact("shot-end", await seq(PEERS, (i) => grab(L, i, lbl(`end-${i}`), "mtgrab")));
  w32Check("end", await w32all("end"));
  await healthChecks();
  await desyncPairs();
}

let failed = null;
try { await main(); } catch (e) { failed = e; log("stopped:", e.stack || e.message); if (c) c.add("completed", false, String(e.message || e)); }
const res = await end();
console.log(JSON.stringify({ ok: !!res?.pass && !failed, run: RUN, lease: res?.lease, failed: c ? c.list.filter((x) => !x.pass).map((x) => `${x.name}: ${x.detail}`.slice(0, 300)) : [String(failed)] }));
process.exit(res?.pass && !failed ? 0 : 1);
