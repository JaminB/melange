// pt kill --lease <id> --inst X: end ONE game of a multi-instance lease (harness-ai; probe.md "Not done": P3, the owner
// disconnect). Before this, any peer exit ended the whole lease ("peer-exit": a lone survivor could reach the results
// screen and write the save). Now:
//  - the lease must have guards on (a decided match is then killed by guard-results before the results screen), unless
//    --force;
//  - the instance is recorded as DETACHED in <run>/detached.json before the kill, with the pids of its games; the
//    watchdog leaves detached pids out of its peer-exit rule, so the other games keep running under the lease, and
//    keeps every other rule (deadline, guards, the exit grace once every game is gone);
//  - the killed game's evidence (Melange.log, the Net log, its events files, its ini) is copied into
//    <run>/killed-<X>/ once it is gone, with a record killed-<X>/kill.json (pids, times, survivors);
//  - nothing else changes: the lease's end restores the inis, plugin sets and the save as for any lease (the save
//    guardian), and the killed instance stays leased until then (no relaunch is needed or done here).
import fs from "node:fs";
import realSys from "./sys.mjs";
import { instDir } from "./config.mjs";
import { dirs, readJson, writeJson, leaseFile, filterGames, gamesOf, sleepSync } from "./lease.mjs";
import * as G from "./game.mjs";
import { guardsEnabled } from "./guards.mjs";

export const detachedFile = (cfg, id) => `${dirs(cfg).runs}/${id}/detached.json`;
/** {inst: {pids: [..], at, reason}} of a lease, {} when none. */
export function readDetached(cfg, id) {
  const j = readJson(detachedFile(cfg, id));
  return j && j !== "bad" ? j : {};
}
/** The set of pids the watchdog must not count as a peer exit. */
export function detachedPids(cfg, id) {
  const s = new Set();
  for (const v of Object.values(readDetached(cfg, id))) for (const p of v.pids || []) s.add(p);
  return s;
}

function copyIf(src, dst) {
  try { if (src && fs.existsSync(src)) { fs.mkdirSync(dst.replace(/\/[^/]*$/, ""), { recursive: true }); fs.copyFileSync(src, dst); return true; } } catch { /* locked or gone */ }
  return false;
}

/**
 * Kill the game(s) of one instance of a live multi-instance lease. Returns {ok, inst, killed, survivors, evidence} or
 * {ok:false, error}. `reason` is recorded (default "pt kill").
 */
export function killPeer(cfg, { id, inst, force = false, reason = "pt kill" }, sys = realSys) {
  const lf = leaseFile(cfg, id);
  const lease = readJson(lf);
  if (!lease || lease === "bad") return { ok: false, error: `no live lease ${id}` };
  inst = String(inst || "").toUpperCase();
  if (!(lease.insts || []).includes(inst)) return { ok: false, error: `${inst} is not in lease ${id} (${(lease.insts || []).join(",")})` };
  if ((lease.insts || []).length < 2) return { ok: false, error: "a solo lease: use pt release (a single-peer kill is for multi-instance leases)" };
  if (!force && !guardsEnabled(cfg, lease)) return { ok: false, error: "the lease has no guards: a survivor could reach the results screen. Take the lease with --guards on (or pass --force)" };
  const all = sys.listGames();
  const mine = filterGames(cfg, { insts: [inst] }, all);
  const others = filterGames(cfg, { insts: lease.insts.filter((i) => i !== inst) }, all);
  if (!mine.length) return { ok: false, error: `no game of ${inst} is running` };
  if (!others.length) return { ok: false, error: `no other game of the lease runs: release the lease instead` };
  const at = new Date().toISOString();
  // record first: the watchdog must see the pids as detached before it can see them dead
  const det = readDetached(cfg, id);
  det[inst] = { pids: [...new Set([...(det[inst]?.pids || []), ...mine.map((g) => g.pid)])], at, reason };
  fs.mkdirSync(`${dirs(cfg).runs}/${id}`, { recursive: true });
  writeJson(detachedFile(cfg, id), det);
  sleepSync(2500); // > one watchdog tick (1 s) plus its file read, so no pass judges the dead pid without the record
  for (const g of mine) sys.killTree(g.pid);
  let left = mine;
  for (let i = 0; i < 40 && left.length; i++) { sleepSync(250); left = left.filter((g) => sys.pidExists(g.pid)); }
  // the killed game's evidence
  const ev = `${dirs(cfg).runs}/${id}/killed-${inst}`;
  fs.mkdirSync(ev, { recursive: true });
  const copied = [];
  if (copyIf(G.melangeLog(cfg, inst), `${ev}/Melange.log`)) copied.push("Melange.log");
  const nl = G.netLog(cfg, inst);
  if (nl && copyIf(nl, `${ev}/${nl.split("/").pop()}`)) copied.push(nl.split("/").pop());
  const info = G.readInfo(cfg, id, inst);
  if (info?.sessionDir) for (const n of G.eventFiles(info.sessionDir)) if (copyIf(`${info.sessionDir}/${n}`, `${ev}/${n}`)) copied.push(n);
  if (copyIf(`${instDir(cfg, inst)}/Melange.ini`, `${ev}/Melange.ini`)) copied.push("Melange.ini");
  const survivors = gamesOf(cfg, { insts: lease.insts.filter((i) => i !== inst) }, sys).map((g) => g.pid);
  const rec = { inst, lease: id, at, reason, killed: mine.map((g) => g.pid), stillAlive: left.map((g) => g.pid), survivors, copied };
  writeJson(`${ev}/kill.json`, rec);
  return { ok: left.length === 0, ...rec, evidence: ev, ...(left.length ? { error: `pid ${left.map((g) => g.pid).join(",")} did not exit` } : {}) };
}
