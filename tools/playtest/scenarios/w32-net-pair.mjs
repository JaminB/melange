// w32-net-pair.mjs: Melange 0.20's 32 worms on a LocalNet pair and against 0.19 (task gt-w32-net-pair; MASTER 3.4 and
// section 8 tests 9 and 10). Based on lw-net-pair.mjs. Every pair run is its own pair lease (P1 or P2; a LocalNet match
// is never quit, the lease is released right after the checks); the replay runs are solo leases on W.
//
//   node w32-net-pair.mjs gate    host 0.20 (Landsraad 1.2 test copy) + joiner 0.19 (Landsraad 1.1 test copy). At the
//                                 main menu Landsraad's All teams 8 writes {worms 8, spawns safe, slots 32} (4 teams could
//                                 start there, so the counts need 32). In the lobby the 0.19 joiner acks err:unknown_field
//                                 and the host's start is held with that reason. Then the host lowers the counts (All teams
//                                 4: with 2 lobby members Landsraad drops `slots`), the joiner acks, the held start goes
//                                 ahead, and the match is the 0.20 host / 0.19 joiner half of the 16-slot equivalence:
//                                 2x4 teams without the key, >= 10 fired turns, pt desync, applied forms equal
//   node w32-net-pair.mjs eq      host 0.19 (Landsraad 1.1) + joiner 0.20 (Landsraad 1.2): the other half. teams {worms 4,
//                                 spawns safe} set at the menu, pt flow localnet --launched, >= 10 fired turns, the same
//                                 checks
//   node w32-net-pair.mjs m32     both 0.20: the host's Landsraad 1.2 All teams 7 at the menu ({worms 7, slots 32}), in
//                                 the lobby the host's edit to 8 (slots 32 kept); the JOINER runs Landsraad 1.1 (phase 4:
//                                 the slots-32 document reaches it, a toast with raw keys is fine, no Lua error). The
//                                 match: 2x8 in 32-mode (teams.w32 mode 32 on both), >= 10 fired turns, checker tables
//                                 equal, spawns digests equal, pt desync clean, no TurnEndValFailed
//   node w32-net-pair.mjs rec     W on 0.19 (dist-va-lw-019): two offline recordings, `teams` (level.test 6/3 safe, turn
//                                 time 15 s: core feature teams-1) and `plain` (2 teams, no counts, engine spawns: no
//                                 feature), each left by the pause menu's Quit (a level.test.quit would be a sim message
//                                 inside the recording); paths to <out>/rec-019.json
//   node w32-net-pair.mjs replay  W on 0.20: both recordings armed and replayed by the same level.test: compared ==
//                                 matched, no divergence, mode 16 throughout, the teams recording's spawns digest equal
//
// Phase 6 of the spec (one machine fielding two teams online) is not run: docs/w32-re.md Q6 says a LocalNet player owns
// exactly one team, so a pair plays at most 2 teams (slots 0..15); slots 16+ online need the quad (lw-net-quad style).
//
// Every run reads `teams.w32` (0.20 peers) at the match start and end, counts the ASSERT lines of each Melange.log and
// fails on kMaxWorms / m_nFreeActorListIndex, and greps the net logs for TurnEndValFailed.
// Flags: --out D, --b20 <0.20 dist>, --b19 <0.19 dist>, --ls12 <worktree>, --ls11 <worktree>, --turns n (10),
//        --agent <id>, --rules <tag>, --inst W (rec/replay).
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, rulesFacts, rulesLobby, probe, waitTurn, argv, HERE, lineMs } from "./landsraad-lib.mjs";
import { instDir, loadConfig } from "../lib/config.mjs";

const cfg = loadConfig();
const a = argv();
const RUN = String(a._[0] || "gate").toLowerCase();
const DESK = "C:/Users/Jamin/Desktop";
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const B20 = String(a.b20 || `${WT}/dist-va-w32ai`);
const B19 = String(a.b19 || `${DESK}/melange-wt-019/dist-va-lw-019`);
const LS12 = String(a.ls12 || `${DESK}/melange-plugins-landsraad-12`);
const LS11 = String(a.ls11 || `${DESK}/melange-plugins-landsraad-11`);
const SPAWNS_MOD = `${DESK}/melange-private-wt-w32/testmods/va-spawns`;
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const KIT_MOD = `${DESK}/melange-private/testmods/va-kit`;
const FOLDSPACE = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/w32-net-pair`).replace(/\\/g, "/");
const AGENT = String(a.agent || "w32-gt-w32-net-pair");
const DOCS_REPLAYS = "C:/Users/Jamin/Documents/Melange/replays";
const TURNS = Number(a.turns || 10);
const MAP = "Multi.DinerMight";
const PY = process.env.PYTHON || "python";
const STAMP = new Date().toISOString().replace(/\D/g, "").slice(4, 12);
fs.mkdirSync(OUT, { recursive: true });

/** The pair runs: builds and Landsraad per role, the counts the match must play, the mode, how the lobby is reached. */
const RUNS = {
  gate: { host: "020", join: "019", hostLS: "12", joinLS: "11", expect: [4, 4], mode: 16, lobby: "gate" },
  eq: { host: "019", join: "020", hostLS: "11", joinLS: "12", expect: [4, 4], mode: 16, lobby: "flow" },
  m32: { host: "020", join: "020", hostLS: "12", joinLS: "11", expect: [8, 8], mode: 32, lobby: "m32" },
};
const SOLO = new Set(["rec", "replay"]);
const R = RUNS[RUN];
if (!R && !SOLO.has(RUN)) { console.error(`usage: node w32-net-pair.mjs ${[...Object.keys(RUNS), ...SOLO].join("|")} [--out D]`); process.exit(1); }

let L = null, H = "A", J = "B", c = null;
const J_ = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const lbl = (s) => `w32-gtnp-${RUN}-${s}`.slice(0, 44);
const save = (name, v) => fs.writeFileSync(`${OUT}/${RUN}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const listing = (dir) => { try { return fs.readdirSync(dir).sort(); } catch { return []; } };
const freeGb = () => { const sf = fs.statfsSync("C:/"); return +((sf.bavail * sf.bsize) / 1e9).toFixed(1); };
const melange = async (inst, since, grep) => (await logs(L, inst, { since, src: "melange", grep, limit: 20000 })).lines;
const nameOf = (inst) => cfg.instances?.[inst]?.name || inst;
const lsj = async (inst, code) => J_(await lua(L, inst, code, { mod: "landsraad" }));
const cl = async (inst, code) => J_(await lua(L, inst, code, { mod: null, target: "client" }));
const spj = async (inst, code) => { for (let k = 0; k < 4; k++) { const r = await luaTry(L, inst, code, { mod: "va-spawns" }); const v = J_(r.value); if (r.ok && v && typeof v === "object") return v; await sleep(700); } return null; };
const rpc = async (inst, method, params = {}, t = 60) => { const r = await pt(["rpc", "--lease", L, "--inst", inst, method, JSON.stringify(params)], { timeoutSec: t, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };
const verOf = (role) => (role === "019" ? "0.19" : "0.20");
const roleOf = (inst) => (inst === H ? R.host : R.join);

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
/** {inst: brief} for the 0.20 peers of the pair. */
async function w32all(when) {
  const out = {};
  for (const i of [H, J]) if (roleOf(i) === "020") out[i] = wbrief(await w32status(i));
  c.fact(`w32-${when}`, out);
  return out;
}
/** ASSERT lines of each game's whole Melange.log, the fatal ones, TurnEndValFailed in the net and Melange logs. */
async function healthChecks() {
  const out = {};
  for (const i of [H, J]) {
    const as = await melange(i, null, "ASSERT");
    const fatal = as.filter((l) => /kMaxWorms|m_nFreeActorListIndex|CommentService/.test(l));
    const tev = [...await melange(i, null, "TurnEndValFailed|Net\\.Error\\."), ...(await logs(L, i, { src: "net", grep: "TurnEndValFailed|Net\\.Error\\.", limit: 200 })).lines];
    out[i] = { asserts: as.length, fatal: fatal.map((l) => l.slice(l.indexOf("ASSERT")).slice(0, 200)), sample: [...new Set(as.map((l) => (/ASSERT.{0,90}/.exec(l) || [""])[0]))].slice(0, 6), netErrors: tev.slice(0, 6) };
  }
  save("health.json", out);
  c.add("no-kMaxWorms-or-actor-assert", [H, J].every((i) => out[i].fatal.length === 0), Object.fromEntries([H, J].map((i) => [i, { asserts: out[i].asserts, fatal: out[i].fatal, sample: out[i].sample }])));
  c.add("no-TurnEndValFailed", [H, J].every((i) => !out[i].netErrors.some((l) => /TurnEndValFailed/.test(l))), Object.fromEntries([H, J].map((i) => [i, out[i].netErrors])));
  return out;
}

// ---------------------------------------------------------------- lease, deploy, the mixed builds
async function begin() {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`w32-net-pair-${RUN}`);
  c.fact("freeGbAtStart", gb);
  c.fact("run", R);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  for (let i = 0; i < 90 && !L; i++) {
    const r = await pt(["lease", "--pair", "--guards", "on,matchStarted", "--max-minutes", "30", "--agent", AGENT, "--purpose", `32 worms LocalNet: ${RUN} (gt-w32-net-pair)`, "--wait", "50"], { timeoutSec: 70 });
    if (r.ok) { L = r.lease.id; [H, J] = r.lease.pair || r.lease.insts; } else log("waiting for a pair", String((r.reasons || [r.error]).join("; ")).slice(0, 160));
  }
  if (!L) throw new Error("no lease");
  log("lease", L, "host", H, "join", J);
  c.fact("lease", { id: L, host: H, join: J });
  const copy = { "12": makeTestCopy(LS12, `${OUT}/landsraad12-${RUN}`), "11": makeTestCopy(LS11, `${OUT}/landsraad11-${RUN}`) };
  const mods = [`landsraad=${copy[R.hostLS]}`, `va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, `va-kit=${KIT_MOD}`, `foldspace=${FOLDSPACE}`];
  const only = ["landsraad", "va-spawns", "va-probe", "va-kit", "foldspace"];
  const base = R.host === "020" || R.join === "020" ? B20 : B19;
  const d = await pt(["deploy", "--lease", L, "--build", base, "--mods", mods.join(","), "--only", only.join(","), "--exempt", "va-spawns,va-probe,landsraad",
    "--ini", `Rules.Dir=Melange/rules-w32-gtnp-${a.rules || RUN}-${STAMP}`, "--ini", "M6Test.Enabled=1", "--ini", "LuaConsole.MatchConsoleOnline=1"]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  // the other build and the other Landsraad onto the instance that needs them (the lease end restores the plugin set;
  // the build is not put back, the next deploy replaces it)
  const builds = {};
  for (const [inst, role, ls] of [[H, R.host, R.hostLS], [J, R.join, R.joinLS]]) {
    const dir = instDir(cfg, inst);
    const want = role === "019" ? B19 : B20;
    if (want !== base) for (const n of ["melange.asi", "Melange.pdb", "Melange.exe"]) if (fs.existsSync(`${want}/${n}`)) fs.copyFileSync(`${want}/${n}`, `${dir}/${n}`);
    if (ls !== R.hostLS) { fs.rmSync(`${dir}/Mods/landsraad`, { recursive: true, force: true }); fs.cpSync(copy[ls], `${dir}/Mods/landsraad`, { recursive: true }); }
    const sha = spawnSync("certutil", ["-hashfile", `${dir}/melange.asi`.replace(/\//g, "\\"), "SHA256"], { encoding: "utf8" }).stdout.split(/\r?\n/)[1]?.trim();
    builds[inst] = { role: verOf(role), dist: want, asiSha256: sha, landsraad: JSON.parse(fs.readFileSync(`${dir}/Mods/landsraad/spice.json`, "utf8")).version };
  }
  c.fact("builds", builds);
  const la = await Promise.all([H, J].map((i) => pt(["launch", "--lease", L, "--inst", i], { timeoutSec: 240 })));
  if (!c.add("launch", la.every((x) => x.ok), la.map((x) => x.error || x.pid).join(" "))) throw new Error("launch");
  await sleep(3000);
  const vers = {};
  for (const i of [H, J]) vers[i] = ((await melange(i, null, "Melange 0\\.\\d+\\.\\d+ starting")).pop() || "").replace(/^.*(Melange 0\.\d+\.\d+).*$/, "$1");
  c.add("builds-as-planned", [H, J].every((i) => vers[i] === `Melange ${verOf(roleOf(i))}.0`), { vers, builds });
}

async function end() {
  if (!L) return null;
  for (const i of [H, J]) {
    try { fs.writeFileSync(`${OUT}/${RUN}-${i}-melange-lines.log`, (await melange(i, null, "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[starthold\\]|\\[w32\\]|\\[wormsign\\]|ASSERT|Lua error|landsraad|DESYNC|TurnEndVal|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
  }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT, "--worktree", LS12], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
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

// ---------------------------------------------------------------- lobby
async function bootBoth(beforeNetBoot) {
  const b = await Promise.all([H, J].map((i) => pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 240 })));
  if (!c.add("boot", b.every((x) => x.ok), b.map((x) => x.failed?.why || "menu").join(" | "))) return false;
  if (beforeNetBoot) await beforeNetBoot();
  const nbs = await Promise.all([H, J].map(async (i) => {
    let nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 240 });
    if (!nb.ok) { c.fact(`net-boot-retry-${i}`, nb.failed?.why || nb.error || "failed"); nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 240 }); }
    return nb;
  }));
  return c.add("net-boot", nbs.every((x) => x.ok), nbs.map((x) => x.failed?.why || "ok").join(" | "));
}
async function hostAndJoin() {
  await pickMap();
  const h = await pt(["flow", "net-host", "--lease", L, "--inst", H], { timeoutSec: 200 });
  if (!c.add("net-host", h.ok, h.failed?.why || "ok")) return false;
  await sleep(3000);
  const j = await pt(["flow", "net-join", "--lease", L, "--inst", J], { timeoutSec: 200 });
  if (!c.add("net-join", j.ok, j.failed?.why || "ok")) return false;
  const cur = {};
  for (const i of [H, J]) cur[i] = /= "([^"]*)"/.exec((await verb(L, i, "m6t.var WXD.Level.Current")).find((l) => l.includes("[m6t] var")) || "")?.[1];
  c.add("lobby-map", cur[H] === MAP && cur[J] === MAP, cur);
  return true;
}
async function pickMap() {
  const lines = await verb(L, H, `m6t.post2 WXMsg.SetDataResource WXD.Level.LastPlayed ${MAP}`);
  const back = /= "([^"]*)"/.exec((await verb(L, H, "m6t.var WXD.Level.LastPlayed")).find((l) => l.includes("[m6t] var")) || "")?.[1];
  c.fact("pickMap", { post: lines.find((l) => l.includes("post2")) || null, lastPlayed: back });
}
async function matchStarted(inst, sec = 150) {
  const t0 = Date.now();
  while (Date.now() - t0 < sec * 1000) { const p = await probe(L, inst); if (p?.scene === "match") return true; await sleep(2000); }
  return false;
}
const SET_ALL = (n) => `local T=LANDSRAAD_DBG.ST.TEAMS local ok,why=T.setAll(${n}) LANDSRAAD_DBG.ST.setActive(true) local d=wum.rules.draft() return wum.json.encode({ok=ok, why=why, teams=(d and d.teams) or 'none', members=T.memberCount and T.memberCount() or 'n/a'})`;
const PEER_VIEW = "local D=LANDSRAAD_DBG local v=D.ST.view() or {} return wum.json.encode({readonly=D.ST.readonly(), peer=D.LOBBY.isPeer(), open=D.SHELL.isOpen(), tab=D.SHELL.tab, teams=v.teams or 'none', worms=D.ST.TEAMS.worms(v), preview=D.ST.TEAMS.preview(v)})";
const toastsSince = async (inst, since) => (await logs(L, inst, { since, src: "events", cat: "mod", mod: "landsraad", grep: "toast" })).records.map((r) => ({ wall: r.wall, text: String(r.msg || JSON.stringify(r)).slice(0, 240) }));
async function landsraadErrors(inst, since) {
  const ml = await melange(inst, since, "landsraad|Lua error|stack traceback");
  const bad = ml.filter((l) => /(ERROR|WARN).*landsraad|landsraad.*(error|traceback)|Lua error/i.test(l) && !/toast/.test(l));
  const ev = (await logs(L, inst, { since, src: "events", mod: "landsraad", limit: 4000 })).records;
  const evBad = ev.filter((r) => r.lvl === "error" || /traceback|attempt to|error/i.test(String(r.msg || "")));
  return [...bad, ...evBad.map((r) => `${r.lvl} ${r.cat} ${String(r.msg).slice(0, 200)}`)];
}

// ---------------------------------------------------------------- the match checks (lw-net-pair's, plus the w32 layer)
const appliedOf = (lines) => {
  const rep = lines.map((l, k) => ({ k, m: /\[rules\] lobby: reported applied (\S+)/.exec(l) })).filter((x) => x.m).pop();
  const pass1 = lines.findIndex((l) => /\[spawns\] pass 1/.test(l));
  const teamsLine = lines.find((l) => /\[teams\] applied: teams fnv/.test(l));
  const tm = teamsLine && /teams fnv (\w+) \((\d+) teams, ([\d/]+) worms, solver digest (\w+)\)/.exec(teamsLine);
  return { raw: rep?.m[1] || null, fields: rep ? rep.m[1].split(";").length : 0, afterPass1: rep && pass1 >= 0 ? rep.k > pass1 : null, pass1: pass1 >= 0,
    teamsFnv: tm?.[1] || null, teamsN: tm ? +tm[2] : null, teamsWorms: tm?.[3] || null, solverDigest: tm?.[4] || null,
    armed: (lines.find((l) => /safe spawns armed/.test(l)) || "").replace(/^.*\[spawns\]/, "[spawns]") || null,
    requested: (lines.find((l) => /\[teams\] \d+ teams?: requested/.test(l)) || "").replace(/^.*\[teams\]/, "[teams]"),
    mode: lines.filter((l) => /\[w32\] mode /.test(l)).map((l) => l.replace(/^.*\[w32\]/, "[w32]")) };
};

async function matchChecks(m0) {
  const expect = R.expect, n = expect.length, total = expect.reduce((x, y) => x + y, 0);
  const lvl = {};
  for (const i of [H, J]) lvl[i] = /current='([^']*)'/.exec((await verb(L, i, "m6t.state")).join(" "))?.[1] ?? null;
  c.add("match-map", lvl[H] === MAP && lvl[J] === MAP, lvl);
  // the checker on the settled table, both peers
  const chk = {};
  for (const i of [H, J]) {
    let r = null;
    for (let k = 0; k < 60; k++) { r = await spj(i, `return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`); if (r && typeof r.ok === "boolean" && !r.pending) break; await sleep(1000); }
    chk[i] = r;
  }
  save("checker.json", chk);
  c.add("checker-0-problems", [H, J].every((i) => chk[i]?.ok === true && chk[i].worms === total && JSON.stringify(chk[i].counts) === JSON.stringify(expect)),
    Object.fromEntries([H, J].map((i) => [i, chk[i] ? { ok: chk[i].ok, worms: chk[i].worms, slots: chk[i].slots, counts: chk[i].counts, problems: chk[i].problems, tick: chk[i].tick } : null])));
  // the worm tables equal on both peers
  const tab = {};
  for (const i of [H, J]) tab[i] = await spj(i, "return wum.json.encode(SPAWNS.table())");
  save("tables.json", tab);
  const rows = (t) => (t?.worms || []).map((w) => ({ slot: w.slot, team: w.team, pip: w.pip, x: w.x, y: w.y, z: w.z })).sort((p, q) => p.slot - q.slot);
  const th = rows(tab[H]), tj = rows(tab[J]);
  const differ = th.filter((w) => { const o = tj.find((x) => x.slot === w.slot); return !o || o.team !== w.team || o.pip !== w.pip || Math.hypot(o.x - w.x, o.y - w.y, o.z - w.z) > 0.05; }).map((w) => w.slot);
  c.add("checker-tables-equal", th.length === total && tj.length === total && differ.length === 0, { worms: [th.length, tj.length], slots: th.map((w) => w.slot).join(","), differ, ticks: [tab[H]?.tick, tab[J]?.tick] });
  // spawns.report on both
  const rep = {};
  for (const i of [H, J]) {
    let x = null;
    for (let k = 0; k < 30; k++) { const r = await rpc(i, "spawns.report"); x = r?.report || r; if (x?.watch?.over || x?.ran === false || x?.error) break; await sleep(1000); }
    rep[i] = x;
  }
  save("spawns-report.json", rep);
  const brief = (r) => r && { ran: r.ran, active: r.active, kept: r.kept, moved: r.moved, unsolved: r.unsolved, digest: r.digest, watchDigest: r.watchDigest, ms: r.ms, seed: r.seed, watch: r.watch && { over: r.watch.over, ticks: r.watch.ticks, moves: r.watch.moves } };
  c.add("spawns-digests-equal", !!rep[H]?.digest && rep[H].digest === rep[J]?.digest && rep[H].watchDigest === rep[J]?.watchDigest && rep[H].unsolved === 0 && rep[J].unsolved === 0 && rep[H].active === total,
    { [H]: brief(rep[H]), [J]: brief(rep[J]) });
  // the applied lines, the teams line, the host's applied check
  const lines = {}, ap = {};
  for (const i of [H, J]) { lines[i] = await melange(i, m0[i], "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[w32\\] mode"); ap[i] = appliedOf(lines[i]); }
  save("applied.json", ap);
  const hf = rulesFacts(lines[H]), jf = rulesFacts(lines[J]);
  const mism = [...hf.mismatch, ...jf.mismatch];
  const checkOk = hf.checks.some((x) => x.startsWith(`${nameOf(J)} ok`));
  c.add("applied-forms-equal", [H, J].every((i) => ap[i].fields === 4 && ap[i].afterPass1 === true && ap[i].armed) && ap[H].raw === ap[J].raw && ap[H].teamsFnv === ap[J].teamsFnv && ap[H].solverDigest === ap[J].solverDigest && ap[H].teamsWorms === expect.join("/"),
    { [H]: ap[H], [J]: ap[J] });
  c.add("applied-check-ok-no-mismatch", checkOk && mism.length === 0, { hostChecks: hf.checks, mismatch: mism });
  // the 32-slot layer: mode switch lines on the 0.20 peers
  const modeOk = [H, J].every((i) => roleOf(i) !== "020" || (R.mode === 32 ? ap[i].mode.some((l) => /mode 16 -> 32/.test(l)) : !ap[i].mode.some((l) => /-> 32/.test(l))));
  c.add(`w32-mode-${R.mode}-lines`, modeOk, Object.fromEntries([H, J].map((i) => [i, roleOf(i) === "020" ? ap[i].mode : "0.19 (no layer)"])));
  // the game's team order, the same on both peers, and GameInitData's counts per index
  const teams = {};
  for (const i of [H, J]) teams[i] = J_((await luaTry(L, i, "return wum.json.encode(wum.game.teams())", { mod: null, target: "client" })).value);
  const gid = J_((await luaTry(L, H, 'local g = QueryContainer("GM.GameInitData") return tostring(g.NumberOfTeams) .. "|" .. tostring(g.T1_Name) .. "|" .. tostring(g.T2_Name) .. "|" .. tostring(g.T1_NumOfWorms) .. "|" .. tostring(g.T2_NumOfWorms) .. "|" .. tostring(g.T1_FirstWorm) .. "|" .. tostring(g.T2_FirstWorm)', { target: "match" })).value);
  const order = (teams[H] || []).map((t) => t.name);
  const g = String(gid || "").split("|");
  c.fact("teamOrder", { teams, gameInitData: gid });
  c.add("team-index-counts", JSON.stringify(order) === JSON.stringify((teams[J] || []).map((t) => t.name)) && order.length === n && +g[3] === expect[0] && +g[4] === expect[1],
    { match: order, joiner: (teams[J] || []).map((t) => t.name), gameInitData: gid, expect });
  return { chk, rep, ap };
}

/** The 0.20 peers' layer at a point of the match: ready, the mode, every planned worm active. */
function w32Check(when, st) {
  const total = R.expect.reduce((x, y) => x + y, 0);
  // every planned worm active at the start; at the end only the layer (worms may have died)
  const ok = Object.values(st).length >= 1 && Object.values(st).every((s) => s && s.ready === true && s.mode === R.mode && (when !== "start" || s.active == null || s.active === total) && !(s.actors?.overflows > 0));
  c.add(`w32-status-${when}`, ok, st);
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
    const sel = await pt(["turn", "select", "--lease", L, "--inst", X, "--weapon", "bazooka", "--via", "kit"], { timeoutSec: 60, quiet: true });
    const f = await pt(["turn", "fire", "--lease", L, "--inst", X, "--via", "press", "--aim", "down:1200", "--power", "400", "--max-shots", "1"], { timeoutSec: 90, quiet: true });
    if (f.ok) fired++;
    const st = {};
    for (const i of [H, J]) { const s = await pt(["turn", "settle", "--lease", L, "--inst", i, "--turn", String(T), "--sec", "75"], { timeoutSec: 100, quiet: true }); st[i] = s.ok ? "ok" : s.why || "no"; }
    per.push({ turn: T, team: w.team, worm: w.worm ?? w.slot ?? null, on: X, select: sel.ok || sel.why, fire: f.ok || f.why, settle: st });
    log(`turn ${T} team ${w.team} on ${X}: select ${sel.ok} fire ${f.ok} ${f.why || sel.why || ""}`);
    after = T;
  }
  c.fact("turns", per);
  save("turns.json", per);
  c.add("fired-turns", fired >= TURNS, `${fired} fired of ${tries} turns (need ${TURNS}); active machines ${[...new Set(per.map((p) => p.on).filter(Boolean))].join(",")}`);
  return per;
}

async function desync() {
  const ds = await pt(["desync", "--lease", L, "--turns", "3", "--exempt", "va-spawns,va-probe,landsraad"], { timeoutSec: 200 });
  save("desync.json", ds);
  c.add("desync", ds.pass === true && ds.verdict === "PASS", { verdict: ds.verdict, failed: ds.failed, checks: (ds.checks || []).map((x) => `${x.name}:${x.pass}:${String(x.detail).slice(0, 110)}`) });
  // the Wormsign hash exchange each peer logged (the versions it saw)
  const ex = {};
  for (const i of [H, J]) ex[i] = (await melange(i, null, "\\[wormsign\\] (exchanging hashes|desync detector ready)")).map((l) => l.replace(/^.*\[wormsign\]/, "[wormsign]")).slice(-2);
  c.fact("wormsignExchange", ex);
  c.add("wormsign-exchange-matched", [H, J].every((i) => ex[i].some((l) => /exchanging hashes with/.test(l))) && ds.checks?.some((x) => /^peers /.test(x.name)) && ds.checks.filter((x) => /^peers /.test(x.name)).every((x) => x.pass),
    { exchange: ex, peers: (ds.checks || []).filter((x) => /^peers /.test(x.name)).map((x) => x.detail) });
  return ds;
}

// ---------------------------------------------------------------- the pair runs
/** gate: the 0.19 joiner holds the start on slots 32 (unknown_field); the host's lower counts drop slots; it starts. */
async function gateRun() {
  let menuDoc = null;
  const ok = await bootBoth(async () => {
    await lsj(H, LS.cleanDraft);
    menuDoc = await lsj(H, SET_ALL(8));
    c.add("menu-doc-slots-32", menuDoc?.teams?.slots === 32 && menuDoc?.teams?.worms === 8 && menuDoc?.teams?.spawns === "safe", menuDoc);
  });
  if (!ok || !(await hostAndJoin())) throw new Error("lobby");
  await sleep(5000);
  const mh = await mark(L, H), mj0 = await mark(L, J);
  // the lobby state: the joiner's ack of the slots-32 document
  const st0 = await rulesLobby(L, H);
  const rj = await pt(["flow", "ready", "--lease", L, "--inst", J], { timeoutSec: 120 });
  const rh = await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
  await sleep(7000);
  const st = await rulesLobby(L, H);
  const all = rulesFacts(await melange(H, null, "\\[rules\\]|\\[starthold\\]"));
  const holdLines = (await melange(H, null, "\\[starthold\\] rules|start was attempted")).slice(-4);
  const inMatch = (await probe(L, H))?.scene === "match";
  const jAck = (await melange(J, null, "\\[rules\\]")).filter((l) => /ack|unknown|refus|can't|cannot|slots/i.test(l)).slice(-6).map((l) => l.replace(/^.*\[rules\]/, "[rules]"));
  c.fact("shot-held", await grab(L, H, lbl("held"), "mtgrab"));
  c.fact("shot-held-doc", await grab(L, H, lbl("held-doc"), "docshot"));
  c.fact("held", { before: st0, rulesLobby: st, waiting: all.waiting.slice(-3), holdLines, ready: { join: rj.result || rj.failed?.why, host: rh.result || rh.failed?.why }, joinerLines: jAck });
  const name = nameOf(J);
  const member = (st?.members || []).find((m) => m.name === name) || (st0?.members || []).find((m) => m.name === name);
  c.add("joiner-acks-unknown_field", /unknown_field/.test(`${member?.ack} ${all.waiting.map((w) => w.why).join(" ")} ${jAck.join(" ")}`),
    { member, waiting: all.waiting.map((w) => w.why).slice(-2), joinerLines: jAck });
  c.add("start-held", !inMatch && (st?.holding === 1 || st?.heldFrames > 0 || holdLines.length > 0) && all.waiting.some((w) => w.why.includes(name) && /can't use these rules \(unknown_field\)/.test(w.why)),
    { inMatch, holding: st?.holding, heldFrames: st?.heldFrames, why: st?.why, waiting: all.waiting.map((w) => w.why).slice(-1), holdLines });
  // the host lowers the counts (with 2 lobby members, All teams 4 plans 8 worms): Landsraad drops slots
  const low = await lsj(H, SET_ALL(4));
  c.add("lower-counts-drop-slots", low?.ok === true && low?.teams?.worms === 4 && low?.teams?.slots == null, low);
  await sleep(4000);
  let started = await matchStarted(H, 90);
  if (!started) { c.fact("host-ready-again", true); await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 }); started = await matchStarted(H, 120); }
  const js = started && (await matchStarted(J, 60));
  const after = rulesFacts(await melange(H, mh, "\\[rules\\]|\\[starthold\\]"));
  c.add("held-start-goes-ahead", started && js && after.agreed.length > 0, { started, joiner: js, agreed: after.agreed.slice(-1), frozen: after.frozen.slice(-1).map((f) => f.line) });
  c.fact("joinerAfter", (await melange(J, mj0, "\\[rules\\]")).slice(-6).map((l) => l.replace(/^.*\[rules\]/, "[rules]")));
  if (!(started && js)) throw new Error("no match");
}

/** eq: host 0.19 with teams {worms 4, spawns safe} from the menu, pt flow localnet --launched. */
async function flowRun() {
  const b = await pt(["flow", "boot", "--lease", L, "--inst", H], { timeoutSec: 240 });
  if (!c.add("host-boot", b.ok, b.failed?.why || "menu")) throw new Error("boot");
  await lsj(H, LS.cleanDraft);
  const e = await lsj(H, SET_ALL(4));
  c.add("menu-doc-4-no-slots", e?.teams?.worms === 4 && e?.teams?.slots == null, e);
  await pickMap();
  let f = await pt(["flow", "localnet", "--lease", L, "--launched", "--run-id", `w32-gtnp-${RUN}`, "--timeout", "530"], { timeoutSec: 540 });
  if (!c.add("flow-localnet", f.ok, f.ok ? `${Math.round((f.ms || 0) / 1000)} s` : JSON.stringify(f.failed || f.error).slice(0, 300))) throw new Error("localnet");
}

/** m32: both 0.20; the slots-32 document reaches a Landsraad 1.1 joiner; the match plays 2x8 in 32-mode. */
async function m32Run() {
  let menuDoc = null;
  const ok = await bootBoth(async () => {
    await lsj(H, LS.cleanDraft);
    menuDoc = await lsj(H, SET_ALL(7));
    c.add("menu-doc-slots-32", menuDoc?.teams?.slots === 32 && menuDoc?.teams?.worms === 7, menuDoc);
  });
  if (!ok || !(await hostAndJoin())) throw new Error("lobby");
  await sleep(4000);
  const mj = await mark(L, J), mh = await mark(L, H);
  // the host's edit in the lobby, slots kept (a 2-member lobby would make Landsraad's own stepper drop it: the edit
  // goes through the core draft, which is what the panel commits)
  const ed = await lsj(H, 'local d=wum.rules.draft() d.teams.worms=8 d.teams.slots=32 local ok,why=wum.rules.setDraft(d) LANDSRAAD_DBG.ST.sync() local n=wum.rules.draft() return wum.json.encode({ok=ok, why=why, teams=n.teams})');
  c.add("lobby-edit-8-slots-32", ed?.ok === true && ed?.teams?.worms === 8 && ed?.teams?.slots === 32, ed);
  await sleep(5000);
  const pub = rulesFacts(await melange(H, mh, "\\[rules\\]"));
  const toasts = await toastsSince(J, mj);
  const jl = (await melange(J, mj, "\\[rules\\]")).map((l) => l.replace(/^.*\[rules\]/, "[rules]")).slice(-6);
  c.fact("lobbyEdit", { published: pub.published.slice(-1), agreed: pub.agreed.slice(-1), waiting: pub.waiting.slice(-2), toasts, joinerLines: jl });
  c.add("ls11-joiner-toast", toasts.some((t) => /host-changed|Host (changed|switched|turned)/.test(t.text)), toasts.map((t) => t.text).slice(-3));
  // the 1.1 joiner's Teams tab with the slots-32 document
  await lsj(J, LS.open);
  await lsj(J, 'LANDSRAAD_DBG.SHELL.selectTab("teams") return "ok"');
  await sleep(1500);
  const v = await luaTry(L, J, PEER_VIEW, { mod: "landsraad" });
  c.fact("ls11PeerView", v.ok ? J_(v.value) : v.error);
  c.fact("shot-ls11-peer", await grab(L, J, lbl("ls11-peer"), "docshot"));
  await lsj(J, LS.close);
  const errs = await landsraadErrors(J, null);
  c.add("ls11-joiner-no-lua-error", errs.length === 0 && v.ok, { errors: errs.slice(0, 6), peerView: v.ok ? "read" : v.error });
  c.add("lobby-agreed-slots-32", pub.agreed.length > 0 && pub.agreed.at(-1).hash16 === pub.published.at(-1)?.hash16, { agreed: pub.agreed.slice(-1), published: pub.published.slice(-1) });
  const rj = await pt(["flow", "ready", "--lease", L, "--inst", J], { timeoutSec: 120 });
  const rh = await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
  const started = (await matchStarted(H, 150)) && (await matchStarted(J, 60));
  if (!c.add("match-started", started, { join: rj.result || rj.failed?.why, host: rh.result || rh.failed?.why })) throw new Error("no match");
}

async function pairMain() {
  await begin();
  const m0 = { [H]: await mark(L, H), [J]: await mark(L, J) };
  if (R.lobby === "gate") await gateRun();
  else if (R.lobby === "m32") await m32Run();
  else await flowRun();
  await sleep(4000);
  w32Check("start", await w32all("start"));
  c.fact("shot-spawn", { [H]: await grab(L, H, lbl(`spawn-${H}`), "mtgrab"), [J]: await grab(L, J, lbl(`spawn-${J}`), "mtgrab") });
  await matchChecks(m0);
  await playTurns();
  c.fact("shot-end", { [H]: await grab(L, H, lbl(`end-${H}`), "mtgrab"), [J]: await grab(L, J, lbl(`end-${J}`), "mtgrab") });
  w32Check("end", await w32all("end"));
  await healthChecks();
  await desync();
}

// ---------------------------------------------------------------- the replay runs (W)
const INST = String(a.inst || "W").toUpperCase();
const REC_SCHEME = { name: "w32np", fields: { TurnTime: 15000 } };
const RECS = {
  teams: { body: { base: MAP, teams: [{ human: true, worms: 6 }, { human: true, worms: 3 }], spawns: "safe", scheme: REC_SCHEME }, turns: 6, capSec: 180, feature: true },
  plain: { body: { base: MAP, teams: [{ human: true }, { human: true }] }, turns: 3, capSec: 240, feature: false },
};
const wsrInfo = (file) => {
  const r = spawnSync(PY, ["-I", `${WT}/tools/wsr/wsr.py`, "info", file], { encoding: "utf8", timeout: 60000 });
  const out = String(r.stdout || "");
  const m = /^ticks (\d+)/m.exec(out);
  return { ticks: m ? +m[1] : 0, head: out.split("\n")[0], text: out };
};
async function soloLease(build, purpose) {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  for (let i = 0; i < 120 && !L; i++) {
    const r = await pt(["lease", "--inst", INST, "--guards", "on,matchStarted", "--max-minutes", "25", "--agent", AGENT, "--purpose", purpose, "--wait", "40"], { timeoutSec: 60 });
    if (r.ok) L = r.lease.id; else { log("waiting for", INST, String((r.reasons || [r.error]).join("; ")).slice(0, 160)); await sleep(10000); }
  }
  if (!L) throw new Error("no lease");
  H = J = INST;
  c.fact("lease", { id: L, inst: INST });
  const mods = [`va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, `va-kit=${KIT_MOD}`];
  const d = await pt(["deploy", "--lease", L, "--build", build, "--profile", "solo", "--mods", mods.join(","), "--only", "va-spawns,va-probe,va-kit", "--exempt", "va-spawns,va-probe",
    "--ini", `Rules.Dir=Melange/rules-w32-gtnp-${RUN}-${STAMP}`, "--ini", `Erg.ProjectsDir=Melange/erg-w32-gtnp-${STAMP}`, "--ini", "Testing.Enabled=1"]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const la = await pt(["launch", "--lease", L, "--inst", INST], { timeoutSec: 240 });
  if (!c.add("launch", la.ok, la.error || la.pid)) throw new Error("launch");
  const bo = await pt(["flow", "boot", "--lease", L, "--inst", INST], { timeoutSec: 200 });
  c.fact("boot", bo.ok || bo.failed?.why);
}
async function soloEnd() {
  if (!L) return null;
  try { fs.writeFileSync(`${OUT}/${RUN}-${INST}-melange-lines.log`, (await melange(INST, null, "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[w32\\]|\\[wormsign\\]|\\[levels\\]|ASSERT|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save));
  const before = new Set(fs.readFileSync(`${OUT}/${RUN}-replays-before.txt`, "utf8").split("\n").filter(Boolean));
  c.add("documents-replays-unchanged", listing(DOCS_REPLAYS).length === before.size && listing(DOCS_REPLAYS).every((f) => before.has(f)), { files: listing(DOCS_REPLAYS).length });
  const out = await finish(L, c, { evDir: OUT });
  save("result.json", { lease: L, pass: out.pass, checks: c.list, facts: c.facts });
  const lease = L; L = null;
  return { lease, pass: out.pass };
}
async function inMatchNow() { try { const s = await cl(INST, "return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); return s; } catch { return null; } }
async function toMenu() {
  for (let i = 0; i < 30; i++) { const s = await inMatchNow(); if (s && !s[1]) return true; await sleep(1000); }
  return false;
}
async function startTest(body) {
  const r = await rpc(INST, "level.test", body, 60);
  log("level.test", JSON.stringify(body).slice(0, 160), "->", JSON.stringify(r).slice(0, 300));
  for (let i = 0; i < 100; i++) { await sleep(1000); const p = (await rpc(INST, "level.test.probe", {}))?.probe; if (p?.playing) return { r, p }; }
  return { r, p: null };
}
async function turnsStarted() { try { return (await cl(INST, "local m=wum.game.match() return wum.json.encode({n=m and m.turnsStarted or 0})"))?.n ?? 0; } catch { return 0; } }
async function spawnsReportOver() {
  let x = null;
  for (let k = 0; k < 40; k++) { const r = await rpc(INST, "spawns.report"); x = r?.report || r; if (x?.watch?.over || x?.ran === false || x?.error) break; await sleep(800); }
  return x;
}
const quitByMenu = () => keys(L, INST, "key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000");

async function recMain() {
  c = new Checks(`w32-net-pair-${RUN}`);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  await soloLease(B19, "gt-w32-net-pair rec: two 0.19 recordings (teams, plain)");
  const ver = (await melange(INST, null, "Melange 0\\.\\d+\\.\\d+ starting")).pop() || "";
  c.add("rec-build-0.19", /Melange 0\.19\.0/.test(ver), ver.replace(/^.*(Melange \S+).*$/, "$1"));
  const out = {};
  for (const [k, spec] of Object.entries(RECS)) {
    await toMenu();
    const m0 = await mark(L, INST);
    const st = await startTest(spec.body);
    if (!c.add(`rec-${k}-playing`, !!st.p, { r: st.r })) continue;
    const rep = spec.feature ? await spawnsReportOver() : null;
    const recLines = await melange(INST, m0, "\\[wormsign\\] recorder: session|\\[spawns\\] report|\\[teams\\] applied");
    const wsr = ((recLines.map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1] || "").replace(/\\/g, "/");
    let n = 0;
    const t0 = Date.now();
    while (Date.now() - t0 < spec.capSec * 1000) { n = await turnsStarted(); if (n >= spec.turns) break; await sleep(3000); }
    await quitByMenu();
    await sleep(9000);
    const quit = await toMenu();
    await sleep(3000);
    const info = wsr ? wsrInfo(wsr) : { ticks: 0, head: "", text: "" };
    const copy = `${OUT}/rec-${k}-${path.basename(wsr || "none.wsr")}`;
    try { fs.copyFileSync(wsr, copy); } catch (e) { log("wsr copy", e.message); }
    fs.writeFileSync(`${OUT}/rec-${k}-wsr-info.txt`, info.text);
    const hasTeams = /teams-1/.test(info.text);
    out[k] = { wsr, copy, ticks: info.ticks, head: info.head, turns: n, digest: rep?.digest || null, watchDigest: rep?.watchDigest || null, features: hasTeams ? ["teams-1"] : [], body: spec.body };
    c.add(`rec-${k}-recorded`, !!wsr && info.ticks > 1000 && !/INCOMPLETE/.test(info.head) && n >= spec.turns && quit && hasTeams === spec.feature,
      { ticks: info.ticks, head: info.head, turns: n, quit, teams1: hasTeams });
  }
  fs.writeFileSync(`${OUT}/rec-019.json`, JSON.stringify(out, null, 1));
}

async function replayMain() {
  c = new Checks(`w32-net-pair-${RUN}`);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  const recs = JSON.parse(fs.readFileSync(`${OUT}/rec-019.json`, "utf8"));
  await soloLease(B20, "gt-w32-net-pair replay: 0.19 recordings on 0.20");
  const ver = (await melange(INST, null, "Melange 0\\.\\d+\\.\\d+ starting")).pop() || "";
  c.add("replay-build-0.20", /Melange 0\.20\.0/.test(ver), ver.replace(/^.*(Melange \S+).*$/, "$1"));
  H = J = INST;
  const st0 = wbrief(await w32status(INST));
  c.fact("w32-boot", st0);
  const res = {};
  for (const [k, rec] of Object.entries(recs)) {
    await toMenu();
    const file = fs.existsSync(rec.wsr) ? rec.wsr : rec.copy;
    const ml = await mark(L, INST);
    await verb(L, INST, `wormsign.replay arm ${file}`);
    await sleep(1500);
    const armLines = (await melange(INST, ml, "replay|frozen|refus")).map((l) => l.replace(/^.*\[wormsign\]/, "[wormsign]"));
    c.add(`replay-${k}-armed`, armLines.some((x) => /replay armed/.test(x)) && !armLines.some((x) => /refus/.test(x)), armLines.slice(0, 4).join(" | ").slice(0, 400));
    const st = await startTest(rec.body);
    c.fact(`replay-${k}-start`, { r: st.r, playing: !!st.p });
    const rep = rec.digest ? await spawnsReportOver() : null;
    const stMid = wbrief(await w32status(INST));
    let fin = "", fail = "";
    for (let i = 0; i < 160 && !fin && !fail; i++) {
      await sleep(3000);
      const ls2 = await melange(INST, ml, "replay finished|replay failed|DIVERGENCE|[Dd]iverged");
      fin = ls2.find((x) => /replay finished/.test(x)) || "";
      fail = ls2.find((x) => /replay failed|DIVERGENCE|[Dd]iverged/.test(x)) || "";
    }
    const rl = await melange(INST, ml, "\\[spawns\\] (pass|report)|\\[teams\\]|\\[w32\\] mode|\\[wormsign\\] replay");
    fs.writeFileSync(`${OUT}/replay-${k}-lines.log`, rl.join("\n"));
    const cm = /compared (\d+), matched (\d+)/.exec(fin);
    res[k] = { file, fin: fin.replace(/^.*\[wormsign\]/, "[wormsign]").slice(0, 300), fail: fail.slice(0, 300), recDigest: rec.digest, repDigest: rep?.digest || null, w32: stMid, modeLines: rl.filter((l) => /\[w32\] mode/.test(l)).map((l) => l.replace(/^.*\[w32\]/, "[w32]")) };
    c.add(`replay-${k}-compared-equals-matched`, !!cm && cm[1] === cm[2] && +cm[1] > 1000 && !fail, res[k].fin || fail || "no finish line");
    c.add(`replay-${k}-mode-16`, stMid?.ready === true && stMid?.mode === 16 && !res[k].modeLines.some((l) => /-> 32/.test(l)), { w32: stMid, modeLines: res[k].modeLines });
    if (rec.digest) c.add(`replay-${k}-spawns-digest`, rep?.digest === rec.digest, { rec: rec.digest, replay: rep?.digest });
    await rpc(INST, "level.test.quit", {});
    await toMenu();
  }
  const as = await melange(INST, null, "ASSERT");
  c.add("no-kMaxWorms-or-actor-assert", !as.some((l) => /kMaxWorms|m_nFreeActorListIndex|CommentService/.test(l)), { asserts: as.length });
  fs.writeFileSync(`${OUT}/replay-020.json`, JSON.stringify(res, null, 1));
}

// ---------------------------------------------------------------- main
let failed = null;
try {
  if (RUN === "rec") await recMain();
  else if (RUN === "replay") await replayMain();
  else await pairMain();
} catch (e) { failed = e; log("stopped:", e.stack || e.message); if (c) c.add("completed", false, String(e.message || e)); }
const res = SOLO.has(RUN) ? await soloEnd() : await end();
console.log(JSON.stringify({ ok: !!res?.pass && !failed, run: RUN, lease: res?.lease, failed: c ? c.list.filter((x) => !x.pass).map((x) => `${x.name}: ${x.detail}`.slice(0, 300)) : [String(failed)] }));
process.exit(res?.pass && !failed ? 0 : 1);
