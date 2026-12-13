// lw-net-pair.mjs: worms per team on a LocalNet pair (task gt-lw-net-pair, MASTER.md section 6 "LocalNet pair (recipe C)").
// The host's Landsraad 1.1 (a test copy, landsraad-lib.mjs makeTestCopy) writes `teams` into the rules document; the
// lobby agreement carries it to the joiner, every peer applies it at the match VM's creation and solves the spawns.
// Each run is its own pair lease (a LocalNet match is never quit; the lease is released right after the checks):
//
//   node lw-net-pair.mjs diner     2x8 on Multi.DinerMight, with the lobby checks: the host edits in the lobby (7, then 8
//                                  right before its Start); the joiner's toast within 2 s of the publish; the joiner's
//                                  Teams tab read-only with the host's counts (docshot lw-gtC-peer) and an edit refused;
//                                  the start held until the joiner re-acks; the Teams rows say "Team n" (the game deals the
//                                  online start order at the start: run ls10 saw it differ from the name order)
//   node lw-net-pair.mjs cramp     8/3 on Multi.CrateEscape (the smallest map by land area), the joiner renamed "Atreides"
//                                  so the name sort puts the JOINER first; team index 1 gets the 8 worms in the match
//   node lw-net-pair.mjs caldera   2x8 on Multi.foldspace_caldera (8 WORM knots, the Pharos tower), by `pt flow localnet`
//   node lw-net-pair.mjs safe4     2x4 safe regression (teams {worms 4, spawns safe}) on Diner Might, by `pt flow localnet`
//   node lw-net-pair.mjs ls10      the joiner on Landsraad 1.0.0 (released, origin/main) and Melange 0.19: the host's teams
//                                  arrive (toast, raw "worms.N" accepted), no Lua error from Landsraad; then the host
//                                  removes `teams` and the match plays 2x4 with rules but no teams: the 3-field applied form
//   node lw-net-pair.mjs old       the joiner on Melange 0.18 (melange-wt-018/dist-va-gate3, Landsraad 1.0.0): with teams
//                                  the host's start is held with a reason naming the joiner; with teams removed it starts
//
// In every match: the va-spawns checker on both peers (0 problems on the settled table, the expected counts), the
// worm tables equal on both peers, spawns.report digests equal, `mlg.rules.applied` equal (4 fields after pass 1 with
// teams, 3 without), the host's applied check ok and no rules.mismatch, >= 4 fired turns (pt turn select --via kit,
// fire --via press on the active machine only), then pt desync --turns 3 before the release.
// The map is picked on the host before it creates the match: WXD.Level.LastPlayed (the value the game makes the
// network mode's current level when the host enters Create Match) is set through the M6Test verb m6t.post2; both peers'
// WXD.Level.Current and the level that loads are read back (m6t.state current='...').
// Flags: --out D (evidence), --build <dist>, --old <0.18 dist>, --landsraad <plugin wt>, --turns n (4).
import fs from "node:fs";
import path from "node:path";
import { pt, lua, luaTry, verb, keys, mark, logs, grab, sleep, log, Checks, finish, makeTestCopy, LS, rulesFacts, rulesLobby, probe, waitTurn, argv, HERE, lineMs } from "./landsraad-lib.mjs";
import { instDir, loadConfig } from "../lib/config.mjs";
import { setIni } from "../lib/game.mjs";
import { makeCtx, lobbyLook } from "../lib/flows.mjs";

const cfg = loadConfig();
const a = argv();
const RUN = String(a._[0] || "diner").toLowerCase();
const DESK = "C:/Users/Jamin/Desktop";
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = a.build || `${WT}/dist-va-lw-019`;
const B20 = a.b20 || "C:/Users/Jamin/Desktop/melange-wt-020/dist-va-w32-final";
const LS12 = a.ls12 || `${DESK}/melange-plugins-landsraad-12`;
const OLD = a.old || `${DESK}/melange-wt-018/dist-va-gate3`;
const LSWT = a.landsraad || `${DESK}/melange-plugins-landsraad-11`;
const SPAWNS_MOD = a.spawns || `${DESK}/melange-private-wt-lw/testmods/va-spawns`; // --spawns: the 32-slot checker on 0.20
const PROBE_MOD = `${DESK}/melange-private/testmods/va-probe`;
const KIT_MOD = `${DESK}/melange-private/testmods/va-kit`;
const FOLDSPACE = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const OUT = String(a.out || `${process.env.TEMP?.replace(/\\/g, "/") || "C:/Temp"}/lw-net-pair`).replace(/\\/g, "/");
const AGENT = a.agent || "lw-gt-lw-net-pair";
const DOCS_REPLAYS = "C:/Users/Jamin/Documents/Melange/replays";
const TURNS = Number(a.turns || 4);
fs.mkdirSync(OUT, { recursive: true });

/** The runs: map, the Landsraad edit, the expected counts, how the lobby is reached. */
const RUNS = {
  diner: { map: "Multi.DinerMight", expect: [8, 8], edit: { all: 8 }, lobby: "manual", ux: true },
  cramp: { map: "Multi.CrateEscape", expect: [8, 3], edit: { team: [8, 3] }, lobby: "manual", rename: "Atreides" },
  caldera: { map: "Multi.foldspace_caldera", expect: [8, 8], edit: { all: 8 }, lobby: "flow", foldspace: true },
  safe4: { map: "Multi.DinerMight", expect: [4, 4], edit: { all: 4 }, lobby: "flow" },
  ls10: { map: "Multi.DinerMight", expect: [4, 4], edit: { all: 8 }, lobby: "manual", joinLandsraad: "1.0.0", removeTeams: true },
  old: { map: "Multi.DinerMight", expect: [4, 4], edit: { all: 8 }, lobby: "manual", joinLandsraad: "1.0.0", joinBuild: "old", removeTeams: true },
  // gt-regression N9: host Melange 0.21 + Landsraad 1.3 (--build, --landsraad), joiner Melange 0.20 (--b20) + Landsraad 1.2 (--ls12)
  mixed: { map: "Multi.CrateEscape", expect: [8, 5], edit: { team: [8, 5] }, lobby: "manual", rename: "Aardvark", joinBuild: "b20", joinLS12: true, mixed: true },
  // the control: both peers 0.20 + Landsraad 1.2 (--build <0.20 dist> --landsraad <1.2 worktree>), the same settings
  ctl: { map: "Multi.CrateEscape", expect: [8, 5], edit: { team: [8, 5] }, lobby: "manual", rename: "Aardvark", mixed: true },
};
const R = RUNS[RUN];
if (!R) { console.error(`usage: node lw-net-pair.mjs ${Object.keys(RUNS).join("|")} [--out D]`); process.exit(1); }

let L = null, H = "A", J = "B", c = null;
const J_ = (v) => { if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return v; } };
const lbl = (s) => `lw-gtC-${RUN}-${s}`.slice(0, 44);
const save = (name, v) => fs.writeFileSync(`${OUT}/${RUN}-${name}`, typeof v === "string" ? v : JSON.stringify(v, null, 1));
const listing = (dir) => { try { return fs.readdirSync(dir).sort(); } catch { return []; } };
const freeGb = () => { const sf = fs.statfsSync("C:/"); return +((sf.bavail * sf.bsize) / 1e9).toFixed(1); };
const melange = async (inst, since, grep) => (await logs(L, inst, { since, src: "melange", grep, limit: 20000 })).lines;
const gameInfo = (inst) => JSON.parse(fs.readFileSync(`${cfg.state}/runs/${L}/${inst}/game.json`, "utf8"));
const nameOf = (inst) => (inst === J && R.rename) || cfg.instances?.[inst]?.name || inst;
const lsj = async (inst, code) => J_(await lua(L, inst, code, { mod: "landsraad" }));
const spj = async (inst, code) => { for (let k = 0; k < 4; k++) { const r = await luaTry(L, inst, code, { mod: "va-spawns" }); const v = J_(r.value); if (r.ok && v && typeof v === "object") return v; await sleep(700); } return null; };
const rpc = async (inst, method, params = {}) => { const r = await pt(["rpc", "--lease", L, "--inst", inst, method, JSON.stringify(params)], { timeoutSec: 60, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };

// ---------------------------------------------------------------- Landsraad (the test copy on the host)
const TEAMS_EDIT = (e) => e.all != null
  ? `local T=LANDSRAAD_DBG.ST.TEAMS local ok,why=T.setAll(${e.all}) return wum.json.encode({ok=ok, why=why, teams=LANDSRAAD_DBG.ST.doc().teams})`
  : `local T=LANDSRAAD_DBG.ST.TEAMS local out={} ${e.team.map((n, i) => `out[#out+1]={T.setTeam(${i + 1}, ${n})}`).join(" ")} return wum.json.encode({res=out, teams=LANDSRAAD_DBG.ST.doc().teams})`;
// the member gone entirely: Safe spawns off first, then "Reset to lobby count" (TEAMS.reset drops a member that only has a switch)
const TEAMS_REMOVE = "local T=LANDSRAAD_DBG.ST.TEAMS local a1,w1=T.setSafe(false) local a2,w2=T.reset() return wum.json.encode({safeOff={a1,w1}, reset={a2,w2}, teams=LANDSRAAD_DBG.ST.doc().teams or 'none'})";
const TEAMS_ROWS = "local D=LANDSRAAD_DBG local it=D.ST.TEAMS.items('') local rows={} local notes={} for _,x in ipairs(it) do if x.team then rows[#rows+1]={team=x.team, label=x.label, help=x.help, dim=x.dim, value=x.value} elseif x.kind=='note' then notes[#notes+1]=x.text end end return wum.json.encode({rows=rows, members=D.ST.TEAMS.memberCount and D.ST.TEAMS.memberCount() or 'n/a', notes=notes})";
const PEER_VIEW = "local D=LANDSRAAD_DBG local v=D.ST.view() or {} return wum.json.encode({readonly=D.ST.readonly(), peer=D.LOBBY.isPeer(), open=D.SHELL.isOpen(), tab=D.SHELL.tab, teams=v.teams or 'none', worms=D.ST.TEAMS.worms(v), preview=D.ST.TEAMS.preview(v)})";

// ---------------------------------------------------------------- lease, deploy, lobby
async function begin() {
  const gb = freeGb();
  if (gb < 15) throw new Error(`C: has ${gb} GB free (< 15)`);
  c = new Checks(`lw-net-pair-${RUN}`);
  c.fact("freeGbAtStart", gb);
  c.fact("run", R);
  save("replays-before.txt", listing(DOCS_REPLAYS).join("\n"));
  for (let i = 0; i < 90 && !L; i++) {
    const r = await pt(["lease", "--pair", "--guards", "on,matchStarted", "--max-minutes", "30", "--agent", AGENT, "--purpose", `worms per team LocalNet: ${RUN} (gt-lw-net-pair)`, "--wait", "50"], { timeoutSec: 70 });
    if (r.ok) { L = r.lease.id; [H, J] = r.lease.pair || r.lease.insts; } else log("waiting for a pair", String((r.reasons || [r.error]).join("; ")).slice(0, 160));
  }
  if (!L) throw new Error("no lease");
  log("lease", L, "host", H, "join", J);
  c.fact("lease", { id: L, host: H, join: J });
  const copy = makeTestCopy(LSWT, `${OUT}/landsraad-copy-${RUN}`);
  const mods = [`landsraad=${copy}`, `va-spawns=${SPAWNS_MOD}`, `va-probe=${PROBE_MOD}`, `va-kit=${KIT_MOD}`, ...(R.foldspace ? [`foldspace=${FOLDSPACE}`] : [])];
  const only = ["landsraad", "va-spawns", "va-probe", "va-kit", ...(R.foldspace ? ["foldspace"] : [])];
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--mods", mods.join(","), "--only", only.join(","), "--exempt", "va-spawns,va-probe,landsraad",
    "--ini", `Rules.Dir=Melange/rules-lw-${a.rules || "gtC"}-${RUN}`, "--ini", "M6Test.Enabled=1", "--ini", "LuaConsole.MatchConsoleOnline=1", ...(a.peerTimeout ? ["--ini", `LocalNet.PeerTimeoutMs=${a.peerTimeout}`] : [])]);
  if (!c.add("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
  c.fact("build", d.build);
  const jdir = instDir(cfg, J);
  if (R.joinLandsraad) {
    // Landsraad 1.0.0 as released, on the joiner only (client-only: the lobby's content hash does not see it)
    const src = `${OUT}/../ls100/plugins/landsraad/mod`;
    if (!fs.existsSync(`${src}/spice.json`)) throw new Error(`no Landsraad 1.0.0 at ${src} (git archive origin/main plugins/landsraad/mod)`);
    fs.rmSync(`${jdir}/Mods/landsraad`, { recursive: true, force: true });
    fs.cpSync(src, `${jdir}/Mods/landsraad`, { recursive: true });
    c.fact("joinerLandsraad", JSON.parse(fs.readFileSync(`${jdir}/Mods/landsraad/spice.json`, "utf8")).version);
  }
  if (R.joinLS12) {
    fs.rmSync(`${jdir}/Mods/landsraad`, { recursive: true, force: true });
    fs.cpSync(makeTestCopy(LS12, `${OUT}/landsraad12-copy-${RUN}`), `${jdir}/Mods/landsraad`, { recursive: true });
    c.fact("joinerLandsraad", JSON.parse(fs.readFileSync(`${jdir}/Mods/landsraad/spice.json`, "utf8")).version);
  }
  if (R.joinBuild === "b20") {
    for (const n of ["melange.asi", "Melange.pdb", "Melange.exe"]) if (fs.existsSync(`${B20}/${n}`)) fs.copyFileSync(`${B20}/${n}`, `${jdir}/${n}`);
    c.fact("joinerBuild", B20);
  }
  if (R.joinBuild === "old") {
    for (const n of ["melange.asi", "Melange.pdb", "Melange.exe"]) if (fs.existsSync(`${OLD}/${n}`)) fs.copyFileSync(`${OLD}/${n}`, `${jdir}/${n}`);
    c.fact("joinerBuild", OLD);
  }
  if (R.rename) fs.writeFileSync(`${jdir}/Melange.ini`, setIni(fs.readFileSync(`${jdir}/Melange.ini`, "utf8"), "LocalNet", "Name", R.rename));
  const la = await Promise.all([H, J].map((i) => pt(["launch", "--lease", L, "--inst", i, ...(i === J && R.rename ? ["--no-ini"] : [])], { timeoutSec: 240 })));
  if (!c.add("launch", la.every((x) => x.ok), la.map((x) => x.error || x.pid).join(" "))) throw new Error("launch");
}

async function end() {
  if (!L) return null;
  for (const i of [H, J]) {
    try { fs.writeFileSync(`${OUT}/${RUN}-${i}-melange-lines.log`, (await melange(i, null, "\\[rules\\]|\\[teams\\]|\\[spawns\\]|\\[starthold\\]|\\[levels\\]|ASSERT|Lua error|landsraad|DESYNC|Melange 0\\.\\d+\\.\\d+ starting")).join("\n")); } catch { /* */ }
  }
  await pt(["collect", "--lease", L, "--scenario", c.scenario, "--worktree", WT, "--worktree", LSWT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save));
  // my own desync bundles (pid-named) out of the user's Documents folder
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

/** Boot, the NETWORK GAME menu (one retry each), the map on the host, then host and join. */
async function pairToLobby() {
  const boots = await Promise.all([H, J].map(async (i) => {
    const b = await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 240 });
    if (!b.ok) return b;
    let nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 240 });
    if (!nb.ok) { c.fact(`net-boot-retry-${i}`, nb.failed?.why || nb.error || "failed"); nb = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 240 }); }
    return nb;
  }));
  if (!c.add("net-boot", boots.every((x) => x.ok), boots.map((x) => x.failed?.why || "ok").join(" | "))) return false;
  await pickMap();
  const h = await pt(["flow", "net-host", "--lease", L, "--inst", H], { timeoutSec: 200 });
  if (!c.add("net-host", h.ok, h.failed?.why || "ok")) return false;
  await sleep(3000);
  const j = await pt(["flow", "net-join", "--lease", L, "--inst", J], { timeoutSec: 200 });
  if (!c.add("net-join", j.ok, j.failed?.why || "ok")) return false;
  const cur = {};
  for (const i of [H, J]) cur[i] = /= "([^"]*)"/.exec((await verb(L, i, "m6t.var WXD.Level.Current")).find((l) => l.includes("[m6t] var")) || "")?.[1];
  c.add("lobby-map", cur[H] === R.map && cur[J] === R.map, cur);
  return true;
}
async function pickMap() {
  const lines = await verb(L, H, `m6t.post2 WXMsg.SetDataResource WXD.Level.LastPlayed ${R.map}`);
  const back = /= "([^"]*)"/.exec((await verb(L, H, "m6t.var WXD.Level.LastPlayed")).find((l) => l.includes("[m6t] var")) || "")?.[1];
  c.fact("pickMap", { post: lines.find((l) => l.includes("post2")) || null, lastPlayed: back });
}
async function matchStarted(inst, sec = 150) {
  const t0 = Date.now();
  while (Date.now() - t0 < sec * 1000) { const p = await probe(L, inst); if (p?.scene === "match") return true; await sleep(2000); }
  return false;
}
const toastsSince = async (inst, since) => (await logs(L, inst, { since, src: "events", cat: "mod", mod: "landsraad", grep: "toast" })).records.map((r) => ({ wall: r.wall, text: String(r.msg || JSON.stringify(r)).slice(0, 240) }));
const dayMs = (ms) => { const d0 = new Date(); d0.setHours(0, 0, 0, 0); return d0.getTime() + ms; };

/** The host's edit in the lobby, then the joiner's toast (its panel closed): {pub, toasts, lagMs, joinerLine}. */
async function editAndToast(code, label) {
  const mj = await mark(L, J), mh = await mark(L, H);
  const res = await lsj(H, code);
  await sleep(4500);
  const pub = rulesFacts(await melange(H, mh, "\\[rules\\]")).published;
  const toasts = await toastsSince(J, mj);
  const joinerLine = (await melange(J, mj, "\\[rules\\] lobby: rules \\w+ from")).pop() || null;
  const pubMs = pub.length ? pub[pub.length - 1].ms : null;
  const pubAt = pubMs != null ? dayMs(pubMs) : NaN;
  const host = toasts.filter((t) => /host-changed|Host (changed|switched|turned)/.test(t.text)).map((t) => Date.parse(t.wall)).filter((t) => t >= pubAt - 100).sort((x, y) => x - y);
  const lagMs = host.length && Number.isFinite(pubAt) ? host[0] - pubAt : null;
  const joinLagMs = joinerLine && pubMs != null ? lineMs(joinerLine) - pubMs : null;
  const r = { label, edit: res, published: pub.pop() || null, toasts, lagMs, joinerLine: joinerLine && joinerLine.slice(joinerLine.indexOf("[rules]")), joinLagMs };
  c.fact(`edit-${label}`, r);
  return r;
}

// ---------------------------------------------------------------- the match checks
const appliedOf = (lines) => {
  const rep = lines.map((l, k) => ({ k, m: /\[rules\] lobby: reported applied (\S+)/.exec(l) })).filter((x) => x.m).pop();
  const pass1 = lines.findIndex((l) => /\[spawns\] pass 1/.test(l));
  const teamsLine = lines.find((l) => /\[teams\] applied: teams fnv/.test(l));
  const tm = teamsLine && /teams fnv (\w+) \((\d+) teams, ([\d/]+) worms, solver digest (\w+)\)/.exec(teamsLine);
  return { raw: rep?.m[1] || null, fields: rep ? rep.m[1].split(";").length : 0, afterPass1: rep && pass1 >= 0 ? rep.k > pass1 : null, pass1: pass1 >= 0,
    teamsFnv: tm?.[1] || null, teamsN: tm ? +tm[2] : null, teamsWorms: tm?.[3] || null, solverDigest: tm?.[4] || null,
    armed: lines.some((l) => /safe spawns armed/.test(l)), requested: (lines.find((l) => /\[teams\] \d+ teams?: requested/.test(l)) || "").replace(/^.*\[teams\]/, "[teams]") };
};

async function matchChecks(m0) {
  const expect = R.expect, n = expect.length, total = expect.reduce((x, y) => x + y, 0);
  // 1. the level both peers loaded
  const lvl = {};
  for (const i of [H, J]) lvl[i] = /current='([^']*)'/.exec((await verb(L, i, "m6t.state")).join(" "))?.[1] ?? null;
  c.add("match-map", lvl[H] === R.map && lvl[J] === R.map, lvl);
  // 2. the checker on the settled table, both peers
  const chk = {};
  for (const i of [H, J]) {
    let r = null;
    for (let k = 0; k < 60; k++) { r = await spj(i, `return wum.json.encode(SPAWNS.check({expect={${expect.join(",")}}}))`); if (r && typeof r.ok === "boolean" && !r.pending) break; await sleep(1000); }
    chk[i] = r;
  }
  save("checker.json", chk);
  c.add("checker-0-problems", [H, J].every((i) => chk[i]?.ok === true && chk[i].worms === total && JSON.stringify(chk[i].counts) === JSON.stringify(expect)),
    Object.fromEntries([H, J].map((i) => [i, chk[i] ? { ok: chk[i].ok, worms: chk[i].worms, counts: chk[i].counts, problems: chk[i].problems, notes: chk[i].notes, tick: chk[i].tick } : null])));
  // 3. the worm tables equal on both peers (before any shot: the worms rest)
  const tab = {};
  for (const i of [H, J]) tab[i] = await spj(i, "return wum.json.encode(SPAWNS.table())");
  save("tables.json", tab);
  const rows = (t) => (t?.worms || []).map((w) => ({ slot: w.slot, team: w.team, pip: w.pip, x: w.x, y: w.y, z: w.z })).sort((p, q) => p.slot - q.slot);
  const th = rows(tab[H]), tj = rows(tab[J]);
  const differ = th.filter((w) => { const o = tj.find((x) => x.slot === w.slot); return !o || o.team !== w.team || o.pip !== w.pip || Math.hypot(o.x - w.x, o.y - w.y, o.z - w.z) > 0.05; }).map((w) => w.slot);
  c.add("tables-equal", th.length === total && tj.length === total && differ.length === 0, { worms: [th.length, tj.length], differ, ticks: [tab[H]?.tick, tab[J]?.tick] });
  // 4. spawns.report on both
  const rep = {};
  for (const i of [H, J]) {
    let x = null;
    for (let k = 0; k < 30; k++) { const r = await rpc(i, "spawns.report"); x = r?.report || r; if (x?.watch?.over || x?.ran === false || x?.error) break; await sleep(1000); }
    rep[i] = x;
  }
  save("spawns-report.json", rep);
  const brief = (r) => r && { ran: r.ran, active: r.active, kept: r.kept, moved: r.moved, unsolved: r.unsolved, digest: r.digest, watchDigest: r.watchDigest, sweeps: r.sweeps, ms: r.ms, seed: r.seed, watch: r.watch && { over: r.watch.over, ticks: r.watch.ticks, moves: r.watch.moves } };
  c.fact("spawnsReport", { [H]: brief(rep[H]), [J]: brief(rep[J]) });
  // 5. the applied lines, the teams line, the host's applied check
  const lines = {}, ap = {};
  for (const i of [H, J]) { lines[i] = await melange(i, m0[i], "\\[rules\\]|\\[teams\\]|\\[spawns\\]"); ap[i] = appliedOf(lines[i]); }
  save("applied.json", ap);
  const hasTeams = !R.removeTeams;
  const hf = rulesFacts(lines[H]), jf = rulesFacts(lines[J]);
  const mism = [...hf.mismatch, ...jf.mismatch];
  const checkOk = hf.checks.some((x) => x.startsWith(`${nameOf(J)} ok`));
  if (hasTeams) {
    c.add("spawns-report-equal", !!rep[H]?.digest && rep[H].digest === rep[J]?.digest && rep[H].watchDigest === rep[J]?.watchDigest && rep[H].unsolved === 0 && rep[J].unsolved === 0 && rep[H].active === total,
      { [H]: brief(rep[H]), [J]: brief(rep[J]) });
    c.add("applied-4-field-after-pass1", [H, J].every((i) => ap[i].fields === 4 && ap[i].afterPass1 === true && ap[i].armed) && ap[H].raw === ap[J].raw && ap[H].teamsFnv === ap[J].teamsFnv && ap[H].teamsWorms === expect.join("/"),
      { [H]: ap[H], [J]: ap[J] });
  } else {
    c.add("applied-3-field-no-teams", [H, J].every((i) => ap[i].fields === 3 && !ap[i].pass1 && !ap[i].teamsFnv && !ap[i].armed) && ap[H].raw === ap[J].raw && ap[H].raw?.split(";")[1] !== "-",
      { [H]: ap[H], [J]: ap[J] });
  }
  c.add("applied-check-ok-no-mismatch", checkOk && mism.length === 0, { hostChecks: hf.checks, mismatch: mism });
  // 6. the team order in the match (the game's deal), the same on both peers, and GameInitData's counts per index
  const teams = {};
  for (const i of [H, J]) teams[i] = J_((await luaTry(L, i, "return wum.json.encode(wum.game.teams())", { mod: null, target: "client" })).value);
  const gid = J_((await luaTry(L, H, 'local g = QueryContainer("GM.GameInitData") return tostring(g.NumberOfTeams) .. "|" .. tostring(g.T1_Name) .. "|" .. tostring(g.T2_Name) .. "|" .. tostring(g.T1_NumOfWorms) .. "|" .. tostring(g.T2_NumOfWorms) .. "|" .. tostring(g.T1_FirstWorm) .. "|" .. tostring(g.T2_FirstWorm)', { target: "match" })).value);
  const sorted = [nameOf(H), nameOf(J)].sort((x, y) => (x < y ? -1 : x > y ? 1 : 0));
  const order = (teams[H] || []).map((t) => t.name);
  c.fact("teamOrder", { teams, gameInitData: gid, nameSort: sorted });
  // the order itself is the game's deal (a fact: it is not the name order every time); both peers must agree on it and
  // team index k must hold the k-th planned count (GameInitData Tn_NumOfWorms, read in the match VM)
  c.fact("orderIsNameSort", JSON.stringify(order) === JSON.stringify(sorted));
  const g = String(gid || "").split("|");
  c.add("team-index-counts", JSON.stringify(order) === JSON.stringify((teams[J] || []).map((t) => t.name)) && order.length === n && +g[3] === expect[0] && +g[4] === expect[1],
    { match: order, joiner: (teams[J] || []).map((t) => t.name), nameSort: sorted, gameInitData: gid, expect });
  return { order, chk, rep, ap };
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
    for (const i of [H, J]) { const s = await pt(["turn", "settle", "--lease", L, "--inst", i, "--turn", String(T), "--sec", "75"], { timeoutSec: 100, quiet: true }); st[i] = s.ok ? "ok" : s.why || "no"; }
    per.push({ turn: T, team: w.team, on: X, select: sel.ok || sel.why, fire: f.ok || f.why, settle: st });
    log(`turn ${T} team ${w.team} on ${X}: select ${sel.ok} fire ${f.ok} ${f.why || sel.why || ""}`);
    after = T;
  }
  c.fact("turns", per);
  c.add("fired-turns", fired >= TURNS, `${fired} fired of ${tries} turns (need ${TURNS})`);
  return per;
}

async function desync(exempt) {
  const ds = await pt(["desync", "--lease", L, "--turns", "3", "--exempt", exempt], { timeoutSec: 200 });
  save("desync.json", ds);
  c.add("desync", ds.pass === true && ds.verdict === "PASS", { verdict: ds.verdict, failed: ds.failed, checks: (ds.checks || []).map((x) => `${x.name}:${x.pass}:${String(x.detail).slice(0, 80)}`) });
  return ds;
}

// ---------------------------------------------------------------- the runs
async function lobbyEditRun() {
  if (!(await pairToLobby())) throw new Error("lobby");
  await lsj(H, LS.cleanDraft);
  // the Teams rows in the lobby
  const ux = !!R.ux;
  const first = ux ? { all: 7 } : R.edit;
  const e1 = await editAndToast(`${TEAMS_EDIT(first).replace(/ return wum/, " LANDSRAAD_DBG.ST.setActive(true) return wum")}`, "first");
  const rows = await lsj(H, TEAMS_ROWS);
  c.fact("labels", rows);
  // the game deals the online start order at the start (gt-lw-net-pair run ls10 saw JoinB as team 1 against HostA), so
  // the rows say "Team n" and name nobody; rows past the member count are dimmed
  const rr = rows?.rows || [];
  c.add("labels-team-n", rr.length === 4 && rr.every((r, k) => r.label === `Team ${k + 1}` && !/predicted|HostA|JoinB|Atreides/.test(`${r.label} ${r.help}`)) && rr.slice(2).every((r) => r.dim === true) && rr.slice(0, 2).every((r) => !r.dim),
    { rows: rr.map((r) => `${r.label} | ${r.help} | dim ${r.dim}`), members: rows?.members, notes: rows?.notes });
  await lsj(H, LS.open);
  await lsj(H, 'LANDSRAAD_DBG.SHELL.selectTab("teams") return "ok"');
  await sleep(1200);
  c.fact("shot-host-teams", await grab(L, H, lbl("host-teams"), "docshot"));
  await lsj(H, LS.close);
  if (R.joinLandsraad === "1.0.0") return ls10Lobby(e1);
  // the joiner: its toast (panel closed), then its Teams tab read-only with the host's counts
  c.add("joiner-toast-within-2s", e1.toasts.some((t) => /host-changed/.test(t.text)) && e1.lagMs != null && e1.lagMs <= 2000,
    { lagMs: e1.lagMs, joinLagMs: e1.joinLagMs, toast: e1.toasts.map((t) => t.text).pop(), published: e1.published?.hash16, joinerLine: e1.joinerLine });
  await lsj(J, LS.open);
  await lsj(J, 'LANDSRAAD_DBG.SHELL.selectTab("teams") return "ok"');
  await sleep(1500);
  const v1 = await lsj(J, PEER_VIEW);
  c.fact("shot-peer", await grab(L, J, "lw-gtC-peer", "docshot"));
  const tryEdit = await luaTry(L, J, "local ok,why=LANDSRAAD_DBG.ST.TEAMS.setAll(3) return wum.json.encode({ok=ok, why=why})", { mod: "landsraad" });
  const v2 = await lsj(J, PEER_VIEW);
  const wantWorms = ux ? [7, 7] : R.expect;
  c.add("joiner-readonly-host-counts", v1?.readonly === true && v1?.peer === true && v1?.tab === "teams" && wantWorms.every((n, i) => v1.worms?.[i] === n) && J_(tryEdit.value)?.ok === false && JSON.stringify(v2?.worms) === JSON.stringify(v1?.worms),
    { view: v1, editTry: tryEdit.ok ? J_(tryEdit.value) : tryEdit.error, after: v2?.worms });
  await lsj(J, LS.close);
  // ready the joiner; for the UX run the host's last edit (7 -> 8) lands right before its Start
  const rj = await pt(["flow", "ready", "--lease", L, "--inst", J], { timeoutSec: 120 });
  c.add("joiner-ready", rj.ok, rj.failed?.why || rj.result);
  const mh2 = await mark(L, H);
  if (ux) {
    const HC = makeCtx(cfg, H, gameInfo(H), { runId: `${L}-focus` });
    let focused = false;
    for (let i = 0; i < 8 && !focused; i++) { const g = await HC.grab(`focus${i}`); if (g.img && lobbyLook(g.img).grenade === "yellow") focused = true; else await HC.keys(["key DOWN", "wait 1200"]); }
    c.add("host-focus-on-ready", focused, "the grenade (ready) button is focused");
    await lsj(H, TEAMS_EDIT({ all: 8 }).replace(/ return wum/, " LANDSRAAD_DBG.SHELL.setOpen(false) return wum"));
    await HC.keys(["key RETURN"], { waitSec: 20 });
    let held = null, maxHeld = 0;
    for (let i = 0; i < 10; i++) { const s = await rulesLobby(L, H); if (!s || !s.inLobby) break; if (s.heldFrames > maxHeld) { maxHeld = s.heldFrames; held = s; } await sleep(200); }
    const started = (await matchStarted(H, 150)) && (await matchStarted(J, 60));
    const hl = rulesFacts(await melange(H, mh2, "\\[rules\\]|\\[starthold\\]"));
    const holdLines = (await melange(H, mh2, "\\[starthold\\] rules|start was attempted")).slice(0, 6);
    const lastPub = hl.published[hl.published.length - 1]?.hash16, lastAgreed = hl.agreed[hl.agreed.length - 1]?.hash16;
    const frozen = hl.frozen[hl.frozen.length - 1]?.hash16;
    c.add("start-held-until-reack", maxHeld > 0 && !!lastPub && lastAgreed === lastPub && frozen === lastPub,
      { heldFrames: maxHeld, why: held?.why, waiting: hl.waiting.map((w) => w.why).slice(-2), agreed: lastAgreed, published: lastPub, frozen, holdLines });
    if (!c.add("match-started", started, "both peers in the match")) throw new Error("no match");
  } else {
    const rh = await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
    const started = (await matchStarted(H, 150)) && (await matchStarted(J, 60));
    if (!c.add("match-started", started, `host ready ${rh.ok ? rh.result : rh.failed?.why}`)) throw new Error("no match");
  }
  return { mh: mh2 };
}

/** ls10: the Landsraad 1.0.0 joiner's toast and log, then the host removes teams and the match starts without them. */
async function ls10Lobby(e1) {
  const errs = await joinerLandsraadErrors(null);
  c.add("ls10-toast", e1.toasts.some((t) => /host-changed/.test(t.text)) && e1.lagMs != null && e1.lagMs <= 2000, { lagMs: e1.lagMs, toasts: e1.toasts.map((t) => t.text), joinerLine: e1.joinerLine });
  c.fact("shot-ls10-toast", await grab(L, J, lbl("toast"), "docshot"));
  // a second edit (team 2 to 6) so the 1.0.0 joiner shows a one-change toast with its raw key ("worms.2 ...")
  const e2 = await editAndToast("local T=LANDSRAAD_DBG.ST.TEAMS local ok,why=T.setTeam(2, 6) return wum.json.encode({ok=ok, why=why, teams=LANDSRAAD_DBG.ST.doc().teams})", "second");
  c.fact("shot-ls10-toast2", await grab(L, J, lbl("toast2"), "docshot"));
  c.add("ls10-second-toast", e2.toasts.some((t) => /host-changed/.test(t.text)), e2.toasts.map((t) => t.text));
  // (the joiner's panel is not opened: automation F8 opens it but cannot close it, and an open panel swallows the
  // lobby's ready key; 1.0.0 is the released plugin, with no test hooks to close it)
  const errs2 = await joinerLandsraadErrors(null);
  c.add("ls10-no-lua-error", errs.length === 0 && errs2.length === 0, { errors: errs2.slice(0, 6) });
  return removeTeamsAndStart({ readied: false });
}
async function joinerLandsraadErrors(since) {
  const ml = await melange(J, since, "landsraad|Lua error|stack traceback");
  const bad = ml.filter((l) => /(ERROR|WARN).*landsraad|landsraad.*(error|traceback)|Lua error/i.test(l) && !/toast/.test(l));
  const ev = (await logs(L, J, { since, src: "events", mod: "landsraad", limit: 4000 })).records;
  const evBad = ev.filter((r) => r.lvl === "error" || /traceback|attempt to|error/i.test(String(r.msg || "")));
  return [...bad, ...evBad.map((r) => `${r.lvl} ${r.cat} ${String(r.msg).slice(0, 200)}`)];
}

/** Teams removed (rules still on, Standard): the joiner acks the new hash and the start goes ahead. */
async function removeTeamsAndStart({ readied }) {
  const mh = await mark(L, H);
  const rm = await lsj(H, TEAMS_REMOVE);
  c.fact("removeTeams", rm);
  await sleep(4000);
  // both readied already (the held start): the start goes ahead by itself once the joiner acks; else ready them now
  // (the ready button is a toggle: pressing it again on a ready peer would take its ready back)
  const rj = readied ? { result: "was ready" } : await pt(["flow", "ready", "--lease", L, "--inst", J], { timeoutSec: 120 });
  const rh = readied ? { result: "was ready" } : await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
  let started = await matchStarted(H, 90);
  if (!started) { await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 }); started = await matchStarted(H, 120); }
  const js = started && (await matchStarted(J, 60));
  c.add("teams-removed-match-starts", rm?.teams === "none" && started && js, { teams: rm?.teams, ready: { join: rj.result || rj.failed?.why, host: rh.result || rh.failed?.why }, started, joiner: js });
  if (!(started && js)) throw new Error("no match");
  return { mh };
}

/** old: the 0.18 joiner holds the host's start while the document has teams; removing them lets it start. */
async function oldPeerRun() {
  if (!(await pairToLobby())) throw new Error("lobby");
  const jl = await melange(J, null, "Melange 0\\.\\d+\\.\\d+ starting");
  c.add("old-peer-is-0.18", jl.some((l) => /Melange 0\.18\.\d+ starting/.test(l)), jl.pop() || "no start line");
  await lsj(H, LS.cleanDraft);
  const mh = await mark(L, H);
  await lsj(H, `${TEAMS_EDIT(R.edit).replace(/ return wum/, " LANDSRAAD_DBG.ST.setActive(true) return wum")}`);
  await sleep(4000);
  const rj = await pt(["flow", "ready", "--lease", L, "--inst", J], { timeoutSec: 120 });
  const rh = await pt(["flow", "ready", "--lease", L, "--inst", H], { timeoutSec: 120 });
  await sleep(6000);
  const st = await rulesLobby(L, H);
  const hl = rulesFacts(await melange(H, mh, "\\[rules\\]|\\[starthold\\]"));
  const holdLines = (await melange(H, mh, "\\[starthold\\] rules")).slice(-3);
  const inMatch = (await probe(L, H))?.scene === "match";
  c.fact("shot-held", await grab(L, H, lbl("held"), "mtgrab"));
  c.fact("shot-held-doc", await grab(L, H, lbl("held-doc"), "docshot"));
  const name = nameOf(J);
  const ackLine = (await melange(J, mh, "\\[rules\\]")).filter((l) => /ack|unknown|refus|can't|cannot/i.test(l)).slice(-4);
  c.fact("held", { rulesLobby: st, waiting: hl.waiting.slice(-3), holdLines, ready: { join: rj.result || rj.failed?.why, host: rh.result || rh.failed?.why }, joinerLines: ackLine });
  c.add("old-peer-start-held-with-reason", !inMatch && (st?.holding === 1 || st?.heldFrames > 0) && hl.waiting.some((w) => w.why.includes(name) && /can't use these rules|Melange 0\.18/.test(w.why)),
    { holding: st?.holding, heldFrames: st?.heldFrames, why: st?.why, waiting: hl.waiting.map((w) => w.why).slice(-1), members: st?.members, holdLines });
  return removeTeamsAndStart({ readied: true });
}

async function flowRun() {
  // the host's teams set before the lobby (main menu), then pt flow localnet --launched (boot, team, host, join, ready)
  const b = await pt(["flow", "boot", "--lease", L, "--inst", H], { timeoutSec: 240 });
  if (!c.add("host-boot", b.ok, b.failed?.why || "menu")) throw new Error("boot");
  await lsj(H, LS.cleanDraft);
  const e = await lsj(H, `${TEAMS_EDIT(R.edit).replace(/ return wum/, " LANDSRAAD_DBG.ST.setActive(true) return wum")}`);
  c.fact("edit", e);
  await pickMap();
  const mh = await mark(L, H);
  let f = await pt(["flow", "localnet", "--lease", L, "--launched", "--run-id", `lw-gtC-${RUN}`, "--timeout", "530"], { timeoutSec: 540 });
  if (!c.add("flow-localnet", f.ok, f.ok ? `${Math.round((f.ms || 0) / 1000)} s` : JSON.stringify(f.failed || f.error).slice(0, 300))) throw new Error("localnet");
  const cur = {};
  for (const i of [H, J]) cur[i] = /= "([^"]*)"/.exec((await verb(L, i, "m6t.var WXD.Level.Current")).find((l) => l.includes("[m6t] var")) || "")?.[1];
  c.fact("levelCurrent", cur);
  return { mh };
}

async function main() {
  await begin();
  const m0 = { [H]: await mark(L, H), [J]: await mark(L, J) };
  if (R.joinBuild === "old") await oldPeerRun();
  else if (R.lobby === "flow") await flowRun();
  else await lobbyEditRun();
  // the spawn moment on both peers (HUD shot), one video on the host
  await sleep(4000);
  c.fact("shot-spawn", { [H]: await grab(L, H, lbl(`spawn-${H}`), "mtgrab"), [J]: await grab(L, J, lbl(`spawn-${J}`), "mtgrab") });
  if (RUN === "diner" || RUN === "caldera") {
    const v = await pt(["video", "--lease", L, "--inst", H, "--label", lbl("video"), "--seconds", "10"], { timeoutSec: 90, quiet: true });
    c.fact("video", v.file || v.error || null);
  }
  if (R.mixed) {
    const sh = await melange(H, m0[H], "starthold");
    // The host's own "the latest rules edit is being published" hold lasts a few hundred ms after its last edit and
    // ends with "rules released"; it is on 0.20 too (the ctl run). A hold that names a peer or never releases is a failure.
    const holds = sh.filter((l) => /holds the start/.test(l)), rels = sh.filter((l) => /released/.test(l));
    const held = holds.filter((l) => !/latest rules edit is being published/.test(l));
    c.add("start-not-held", held.length === 0 && rels.length >= holds.length, sh.slice(0, 4));
    const ap = {};
    for (const i of [H, J]) ap[i] = (await melange(i, m0[i], "applied|Melange 0\.\d+\.\d+ starting")).slice(-6);
    c.fact("applied-lines", ap);
  }
  await matchChecks(m0);
  await playTurns();
  const exempt = ["va-spawns", "va-probe", "landsraad"].join(",");
  await desync(exempt);
  if (R.joinBuild === "old") {
    // the 0.18 joiner's own view of the match: no teams, the 3-field applied it wrote
    const jl = await melange(J, m0[J], "\\[rules\\] lobby: reported applied|\\[teams\\]");
    c.fact("oldJoinerApplied", jl.slice(-3));
  }
}

let failed = null;
try { await main(); } catch (e) { failed = e; log("stopped:", e.stack || e.message); if (c) c.add("completed", false, String(e.message || e)); }
const res = await end();
console.log(JSON.stringify({ ok: !!res?.pass && !failed, run: RUN, lease: res?.lease, failed: c ? c.list.filter((x) => !x.pass).map((x) => `${x.name}: ${x.detail}`.slice(0, 300)) : [String(failed)] }));
process.exit(res?.pass && !failed ? 0 : 1);
