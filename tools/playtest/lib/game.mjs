// Launching and driving a leased game instance: launch, automation queue with markers, verbs, log tails by byte
// offset, and the Oasis URL of the instance. The lease (lib/lease.mjs) owns kill and restore; nothing here kills.
import fs from "node:fs";
import crypto from "node:crypto";
import { spawn } from "node:child_process";
import realSys from "./sys.mjs";
import { norm, sleep, sleepSync, readJson, writeJson, leaseFile, findLease, startWatchdog, dirs, gamesOf } from "./lease.mjs";
import { instDir } from "./config.mjs";
import * as oasis from "./oasis.mjs";

const BS = String.fromCharCode(92);
const fwd = (p) => String(p).split(BS).join("/");

// ---------------------------------------------------------------- paths and run info
export const dataDir = (cfg, inst) => `${instDir(cfg, inst)}/Melange`;
export const melangeLog = (cfg, inst) => `${dataDir(cfg, inst)}/Melange.log`;
export const infoFile = (cfg, id, inst) => `${dirs(cfg).runs}/${id}/${inst}/game.json`;
export const readInfo = (cfg, id, inst) => { const j = readJson(infoFile(cfg, id, inst)); return j && j !== "bad" ? j : null; };

/** Why the lease is past its use ("" while it is live): a teardown claim, an ended record, or a guard that fired. */
export function endingOf(cfg, lease) {
  const D = dirs(cfg);
  if (fs.existsSync(`${D.leases}/ending-${lease.id}.json`)) return "its teardown is running";
  if (lease.state === "ended" || fs.existsSync(`${D.ended}/${lease.id}.json`)) return "it has ended";
  if (lease.guardFired) return `guard ${lease.guardFired.guard} fired`;
  return "";
}

/** The lease and instance a command targets: --lease/--id and/or --inst; --inst alone finds its lease. */
export function resolveTarget(cfg, { lease: id, inst }, sys = realSys) {
  inst = inst ? String(inst).toUpperCase() : undefined;
  const lease = findLease(cfg, { id, inst }, sys);
  if (!lease) throw new Error(id ? `no such lease ${id}` : `instance ${inst || "?"} holds no lease: run pt lease first`);
  if (!inst) {
    if (lease.insts.length !== 1) throw new Error(`lease ${lease.id} has ${lease.insts.join("+")}: pass --inst`);
    inst = lease.insts[0];
  }
  if (!lease.insts.includes(inst)) throw new Error(`instance ${inst} is not part of lease ${lease.id}`);
  return { lease, inst, info: readInfo(cfg, lease.id, inst) };
}

// ---------------------------------------------------------------- ini and local.cfg
/** Set [section] key=value in ini text, keeping the line's trailing `; comment`. Adds the key or section when missing. */
export function setIni(text, section, key, value) {
  const nl = text.includes("\r\n") ? "\r\n" : "\n";
  const lines = text.split(/\r?\n/);
  const hdr = (l) => /^\s*\[([^\]]+)\]/.exec(l)?.[1];
  let s = -1;
  for (let i = 0; i < lines.length; i++) if (hdr(lines[i])?.toLowerCase() === section.toLowerCase()) { s = i; break; }
  if (s < 0) {
    while (lines.length && lines[lines.length - 1] === "") lines.pop();
    lines.push("", `[${section}]`, `${key}=${value}`, "");
    return lines.join(nl);
  }
  let e = lines.length;
  for (let i = s + 1; i < lines.length; i++) if (hdr(lines[i]) !== undefined) { e = i; break; }
  const re = new RegExp(`^(\\s*${key.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")}\\s*=)[^;]*?(\\s*(;.*)?)$`, "i");
  for (let i = s + 1; i < e; i++) {
    const m = re.exec(lines[i]);
    if (m) { lines[i] = `${m[1]}${value}${m[3] ? "  " + m[3] : ""}`; return lines.join(nl); }
  }
  let at = e;
  while (at > s + 1 && lines[at - 1].trim() === "") at--;
  lines.splice(at, 0, `${key}=${value}`);
  return lines.join(nl);
}
export function getIni(text, section, key) {
  let inSec = false;
  for (const l of text.split(/\r?\n/)) {
    const h = /^\s*\[([^\]]+)\]/.exec(l);
    if (h) { inSec = h[1].toLowerCase() === section.toLowerCase(); continue; }
    if (!inSec) continue;
    const m = new RegExp(`^\\s*${key}\\s*=([^;]*)`, "i").exec(l);
    if (m) return m[1].trim();
  }
  return undefined;
}

/** Ini keys a driven game needs (restored by the lease's snapshot at the end). */
export function requiredIni(cfg, inst, dir) {
  return [
    ["Automation", "Enabled", "1"],
    // PortRange=1: the instance owns exactly its port, so its URL in the shared Documents file can be told apart
    ["Oasis", "Enabled", "1"], ["Oasis", "AutoStart", "1"], ["Oasis", "Port", String(cfg.instances[inst].oasis)], ["Oasis", "PortRange", "1"],
    ["Logging", "Dir", `${dir}/Melange/logs`], // never the user's Documents logs (MaxSessions would prune them)
  ];
}
/**
 * TestIso keys of a launch: Enabled=1 always, the others only where the ini has no value (pt deploy's profile writes
 * them too). A build with the TestIso module then writes <inst>/Melange/oasis_url.txt even before 0.18.0 and keeps its
 * replays out of Documents. Builds without the module ignore the section.
 */
export const testIsoIni = (inst) => [["TestIso", "Enabled", "1"], ["TestIso", "UrlFile", "Melange\\oasis_url.txt"], ["TestIso", "ReplaysDir", "Melange\\replays-va"], ["TestIso", "Tag", inst]];
export function applyIni(cfg, inst, notes) {
  const f = `${instDir(cfg, inst)}/Melange.ini`;
  if (!fs.existsSync(f)) { notes.push(`${inst}: no Melange.ini (game not provisioned?)`); return; }
  let t = fs.readFileSync(f, "utf8"), n = t;
  for (const [sec, k, v] of requiredIni(cfg, inst, instDir(cfg, inst))) {
    if (sec === "Logging" && k === "Dir" && (getIni(n, sec, k) || "")) continue; // already redirected: leave it
    n = setIni(n, sec, k, v);
  }
  for (const [sec, k, v] of testIsoIni(inst)) if (k === "Enabled" ? getIni(n, sec, k) !== v : !getIni(n, sec, k)) n = setIni(n, sec, k, v);
  // Wormsign retention runs at every launch, even with Record=0, and would prune the user's replays: only ever raise the limits
  for (const [k, v] of [["KeepMatches", 100000], ["MaxMB", 100000]]) {
    const cur = Number(getIni(n, "Wormsign", k));
    if (getIni(n, "Wormsign", k) === undefined || cur < v) n = setIni(n, "Wormsign", k, String(v));
  }
  if (n !== t) { fs.writeFileSync(f, n); notes.push(`${inst}: Melange.ini adjusted (Automation/Oasis/Logging.Dir/TestIso); the lease restores it`); }
}

export function writeLocalCfg(dir, w, h) {
  const f = `${dir}/local.cfg`;
  let t = fs.existsSync(f) ? fs.readFileSync(f, "utf8").trim() : "/REFRESH:59 /SSAA:1 /SHADOWMAP:1024 /CONFIG:user.cfg";
  t = t.replace(/\/W:\d+/gi, "").replace(/\/H:\d+/gi, "").replace(/\s+/g, " ").trim();
  fs.writeFileSync(f, `/W:${w} /H:${h} ${t}`); // ASCII, no BOM
}

// ---------------------------------------------------------------- log tails
/** Reads whole lines from byte `off`. Returns {text, next, size}; `next` stops before an unfinished last line. */
export function readFrom(file, off = 0) {
  let fd;
  try { fd = fs.openSync(file, "r"); } catch { return { text: "", next: off, size: 0, missing: true }; }
  try {
    const size = fs.fstatSync(fd).size;
    if (size < off) off = 0; // truncated or rolled over
    if (size === off) return { text: "", next: off, size };
    const buf = Buffer.alloc(size - off);
    let got = 0;
    while (got < buf.length) { const n = fs.readSync(fd, buf, got, buf.length - got, off + got); if (!n) break; got += n; }
    const end = buf.lastIndexOf(10, got - 1);
    if (end < 0) return { text: "", next: off, size };
    return { text: buf.subarray(0, end + 1).toString("utf8"), next: off + end + 1, size };
  } finally { fs.closeSync(fd); }
}

const NET_RE = /^Net_.*\.log$/i;
const EV_RE = /^events(\.\d+)?\.jsonl$/i;
const evOrder = (n) => (n === "events.jsonl" ? 1e9 : Number(/\.(\d+)\./.exec(n)?.[1] ?? 0));
export function eventFiles(sessionDir) {
  try { return fs.readdirSync(sessionDir).filter((n) => EV_RE.test(n)).sort((a, b) => evOrder(a) - evOrder(b)); } catch { return []; }
}
export function netLog(cfg, inst) {
  const d = instDir(cfg, inst);
  try {
    const l = fs.readdirSync(d).filter((n) => NET_RE.test(n)).map((n) => ({ n, t: fs.statSync(`${d}/${n}`).mtimeMs })).sort((a, b) => b.t - a.t);
    return l[0] ? `${d}/${l[0].n}` : null;
  } catch { return null; }
}

/** An opaque mark: the current end of Melange.log, every events file of the session, and the Net log. */
export function takeMark(cfg, inst, info) {
  const m = { m: readFrom(melangeLog(cfg, inst), 0).size, e: {}, n: {} };
  if (info?.sessionDir) for (const n of eventFiles(info.sessionDir)) m.e[n] = fs.statSync(`${info.sessionDir}/${n}`).size;
  const nl = netLog(cfg, inst);
  if (nl) m.n[nl.split("/").pop()] = fs.statSync(nl).size;
  return Buffer.from(JSON.stringify(m)).toString("base64url");
}
const parseMark = (s) => { try { return JSON.parse(Buffer.from(String(s), "base64url").toString("utf8")); } catch { return { m: 0, e: {}, n: {} }; } };

/** New lines since a mark. src: events (events.jsonl + rollovers, filtered by cat/mod) | melange | net. Returns {lines|records, mark}. */
export function readLogs(cfg, inst, info, { since, src = "events", cat, mod, grep, limit = 500 } = {}) {
  const from = since ? parseMark(since) : { m: 0, e: {}, n: {} };
  const re = grep ? new RegExp(grep) : null;
  const out = { src, cat: cat || null, lines: [], records: [] };
  const next = { m: from.m, e: { ...from.e }, n: { ...from.n } };
  if (src === "melange") {
    const r = readFrom(melangeLog(cfg, inst), from.m);
    next.m = r.next;
    for (const l of r.text.split("\n")) if (l && (!re || re.test(l))) out.lines.push(l.replace(/\r$/, ""));
  } else if (src === "net") {
    const nl = netLog(cfg, inst);
    if (nl) {
      const name = nl.split("/").pop();
      const r = readFrom(nl, from.n[name] || 0);
      next.n[name] = r.next;
      for (const l of r.text.split("\n")) if (l && (!re || re.test(l))) out.lines.push(l.replace(/\r$/, ""));
    }
  } else {
    if (!info?.sessionDir) throw new Error("no session folder yet: pt launch first");
    for (const n of eventFiles(info.sessionDir)) {
      const r = readFrom(`${info.sessionDir}/${n}`, from.e[n] || 0);
      next.e[n] = r.next;
      for (const l of r.text.split("\n")) {
        if (!l) continue;
        let j; try { j = JSON.parse(l); } catch { continue; }
        if (cat && j.cat !== cat) continue; // events.jsonl category: session, core, mod, net, wormsign, ...
        if (mod && j.data?.mod !== mod && j.mod !== mod) continue;
        if (re && !re.test(l)) continue;
        out.records.push(j);
      }
    }
  }
  out.count = out.lines.length + out.records.length;
  if (out.lines.length > limit) out.lines = out.lines.slice(-limit);
  if (out.records.length > limit) out.records = out.records.slice(-limit);
  out.mark = Buffer.from(JSON.stringify(next)).toString("base64url");
  return out;
}

// ---------------------------------------------------------------- Oasis URL
export function oasisPortRange(cfg, inst) {
  let t = ""; try { t = fs.readFileSync(`${instDir(cfg, inst)}/Melange.ini`, "utf8"); } catch { /* none */ }
  const p = Number(getIni(t, "Oasis", "Port")) || cfg.instances[inst].oasis;
  const r = Number(getIni(t, "Oasis", "PortRange")) || 1; // a missing key is read as 1 (pt launch writes PortRange=1)
  return [p, p + r - 1];
}

/** True when this run may read the shared Documents oasis_url.txt (opt-in, for pre-0.18 builds only). */
export const docsFallbackOn = (cfg, info) => cfg.oasisDocumentsFallback === true || info?.docsUrl === true;

/**
 * The launch URL of one instance: <inst>/Melange/oasis_url.txt, written by Melange 0.18.0+ (and TestIso UrlFile).
 * Never Documents by default: that file is shared by every instance (the last one to start wins). Builds older than
 * 0.18.0 write only the Documents file; for those, `pt launch --docs-url` (or config oasisDocumentsFallback=true)
 * accepts it ONLY when it was written after this instance launched and its port lies in this instance's own [Oasis]
 * range, and caches it per run (reported as source documents-fallback / cached-fallback). Without a URL, `pt lua`
 * falls back to the lua.eval verb.
 */
export function oasisUrl(cfg, inst, info) {
  const own = oasis.readUrlFile(`${dataDir(cfg, inst)}/oasis_url.txt`);
  if (own) return { url: own, source: "instance" };
  if (!docsFallbackOn(cfg, info)) return null;
  // The shared Documents file is deleted by every later launch, so a URL captured from it at launch is cached per run.
  const cached = info?.leaseId && oasis.readUrlFile(`${dirs(cfg).runs}/${info.leaseId}/${inst}/oasis.url`);
  if (cached) return { url: cached, source: "cached-fallback" };
  const doc = `${cfg.documents}/oasis_url.txt`;
  const t = oasis.readUrlFile(doc);
  if (t) {
    try {
      const port = Number(new URL(t).port);
      const [lo, hi] = oasisPortRange(cfg, inst);
      const fresh = !info?.startedMs || fs.statSync(doc).mtimeMs >= info.startedMs - 1000;
      if (port >= lo && port <= hi && fresh) {
        if (info?.leaseId) { try { fs.writeFileSync(`${dirs(cfg).runs}/${info.leaseId}/${inst}/oasis.url`, t); } catch { /* run folder gone */ } }
        return { url: t, source: "documents-fallback" };
      }
    } catch { /* unreadable */ }
  }
  return null;
}

export async function rpc(cfg, inst, info, method, params = {}, { timeoutMs = 15000, waitSec = 20 } = {}) {
  const t0 = Date.now();
  let u = null;
  while (!(u = oasisUrl(cfg, inst, info))) {
    if (Date.now() - t0 > waitSec * 1000) throw new Error(`no Oasis URL for ${inst}: is [Oasis] AutoStart=1 and the game up? (looked in ${dataDir(cfg, inst)}/oasis_url.txt)`);
    await sleep(500);
  }
  let lastErr;
  for (let i = 0; i < 6; i++) {
    try {
      const r = await oasis.rpcOnce(u.url, method, params, { timeoutMs });
      return { result: r, source: u.source };
    } catch (e) {
      lastErr = e;
      if (e instanceof oasis.RpcError && e.code !== -1) throw e; // a real answer
      await sleep(1000);
      u = oasisUrl(cfg, inst, info) || u;
    }
  }
  throw new Error(oasis.maskUrl(lastErr?.message || String(lastErr)));
}

// ---------------------------------------------------------------- automation queue
export const automationFile = (cfg, inst, pid) => `${dataDir(cfg, inst)}/automation.${pid}.txt`;

/** Normalise a command list: drop blanks and #comments, one command per line, ASCII. */
export function cleanLines(lines) {
  return lines.flatMap((l) => String(l).split(/\r?\n/)).map((l) => l.trim()).filter((l) => l && !l.startsWith("#"));
}

/** Append a whole sequence in ONE write (a second writer could otherwise interleave lines), retrying on sharing violations. */
export function appendAutomation(file, lines) {
  const text = lines.join("\n") + "\n";
  for (let i = 0; ; i++) {
    try { fs.appendFileSync(file, text, "ascii"); return; }
    catch (e) { if (i >= 100 || !["EBUSY", "EPERM", "EACCES"].includes(e.code)) throw e; sleepSync(20); }
  }
}

export const newNonce = () => `va-${Date.now().toString(36)}-${crypto.randomBytes(2).toString("hex")}`;

/**
 * Queue lines + a `log <nonce>` marker for one game and wait until Melange.log shows the marker.
 * Returns {nonce, found, lines}: lines = what the game logged between our append and the marker (status lines dropped).
 */
export async function runSequence(cfg, inst, info, lines, { waitSec = 60, wait = true } = {}) {
  const cmds = cleanLines(lines);
  if (!info?.pid) throw new Error(`${inst} has not been launched (no game.json)`);
  if (!realSys.pidExists(info.pid)) throw new Error(`game pid ${info.pid} of ${inst} is not running`);
  const nonce = newNonce();
  const log = melangeLog(cfg, inst);
  let off = readFrom(log, 0).size;
  appendAutomation(automationFile(cfg, inst, info.pid), [...cmds, `log ${nonce}`]);
  if (!wait) return { nonce, queued: cmds.length, found: null, lines: [] };
  const t0 = Date.now(), got = [];
  const marker = new RegExp(`\\[auto\\] LOG ${nonce}\\b`);
  for (;;) {
    const r = readFrom(log, off);
    off = r.next;
    for (const l of r.text.split("\n")) {
      if (!l) continue;
      if (marker.test(l)) return { nonce, queued: cmds.length, found: true, ms: Date.now() - t0, lines: got.slice(-200) };
      if (!/\[auto\] status:/.test(l)) got.push(l.replace(/\r$/, ""));
    }
    if (!realSys.pidExists(info.pid)) return { nonce, queued: cmds.length, found: false, ms: Date.now() - t0, lines: got.slice(-200), error: "game exited before the marker" };
    if (Date.now() - t0 > waitSec * 1000) return { nonce, queued: cmds.length, found: false, ms: Date.now() - t0, lines: got.slice(-200), error: `marker not seen within ${waitSec} s` };
    await sleep(100);
  }
}

/** The result of a `lua.eval` verb from the lines before its marker: "[sandbox] lua.eval ok|error: <text>" (sandbox_module.cpp). */
export function verbLuaResult(lines) {
  for (const l of [...lines].reverse()) {
    const m = /\[sandbox\] lua\.eval (ok|error): ?(.*)$/.exec(l);
    if (!m) continue;
    if (m[1] === "error") return { ok: false, text: m[2] };
    let value; try { value = JSON.parse(m[2]); } catch { value = m[2]; }
    return { ok: true, text: m[2], value };
  }
  return { text: null };
}

// ---------------------------------------------------------------- launch
/** Strip the log timestamp/level prefix from a Melange.log line. */
// The thread id is padded to 5 characters ("[ 9492]" for a 4-digit one), so the pattern allows leading spaces.
export const logMsg = (l) => l.replace(/^\S+ \[[^\]]*\] \[\s*\d+\] \w+\s+/, "");

export async function launch(cfg, { lease: id, inst, size = "1280x720", ptMjs, readySec = 120, noIni = false, docsUrl = false, sys = realSys } = {}) {
  const t = resolveTarget(cfg, { lease: id, inst }, sys);
  const { lease } = t; inst = t.inst;
  // Never start a game in a lease whose teardown has begun (a guard or the deadline ended it): the teardown would miss
  // it, and its restore would run under the new game. gt-ld-2 f4, 2026-11-27.
  const ending = endingOf(cfg, lease);
  if (ending) throw new Error(`lease ${lease.id} is ending (${ending}): take a new lease`);
  const dir = instDir(cfg, inst);
  const exe = `${dir}/WormsMayhem.exe`;
  if (!fs.existsSync(exe)) throw new Error(`${exe} does not exist`);
  const mine = gamesOf(cfg, lease, sys).filter((g) => g.path.startsWith(norm(dir) + "/"));
  if (mine.length) throw new Error(`${inst} already runs a game (pid ${mine[0].pid}); kill it first or release the lease`);
  const m = /^(\d+)x(\d+)$/.exec(size);
  if (!m) throw new Error("--size must look like 1280x720");
  const notes = [];

  // stale automation files, config, ini
  const dd = dataDir(cfg, inst);
  fs.mkdirSync(dd, { recursive: true });
  for (const n of fs.readdirSync(dd)) if (/^automation.*\.txt$/i.test(n)) { try { fs.unlinkSync(`${dd}/${n}`); } catch { /* locked */ } }
  writeLocalCfg(dir, m[1], m[2]);
  if (!noIni) applyIni(cfg, inst, notes);
  const own = `${dd}/oasis_url.txt`;
  if (fs.existsSync(own)) fs.unlinkSync(own);

  // keep the user's Documents oasis_url.txt: the game deletes it at every launch (restored by the lease end)
  const run = `${dirs(cfg).runs}/${lease.id}`;
  const docUrl = `${cfg.documents}/oasis_url.txt`;
  if (!fs.existsSync(`${run}/urlfile.json`)) {
    let backup = null;
    // only a file that is not another harness instance's (its port outside every instance's [Oasis] range) is the user's
    const mineOf = (txt) => { try { const port = Number(new URL(txt).port); return Object.keys(cfg.instances).some((i) => { const [lo, hi] = oasisPortRange(cfg, i); return port >= lo && port <= hi; }); } catch { return false; } };
    const prev = oasis.readUrlFile(docUrl);
    if (prev && !mineOf(prev)) { backup = `${run}/oasis_url.documents.before`; fs.copyFileSync(docUrl, backup); }
    writeJson(`${run}/urlfile.json`, { path: docUrl, backup });
  }
  try { if (fs.existsSync(docUrl)) fs.unlinkSync(docUrl); } catch { /* shared; fine */ } // so a fresh file is unambiguous

  const pos = lease.ports[inst].pos;
  const t0 = Date.now();
  const child = spawn(exe, ["/WIN", "/W", m[1], "/H", m[2], "/XPOS", String(pos[0]), "/YPOS", String(pos[1])], { cwd: dir, detached: true, stdio: "ignore" });
  child.unref();

  // the game process: found by its path (the spawned pid may be a launcher), newest start at/after our launch
  let game = null;
  for (let i = 0; i < 60 && !game; i++) {
    await sleep(500);
    game = sys.listGames().filter((g) => g.path.startsWith(norm(dir) + "/") && Date.parse(g.start) >= t0 - 3000).sort((a, b) => Date.parse(b.start) - Date.parse(a.start))[0] || null;
  }
  if (!game) throw new Error(`${inst}: no WormsMayhem.exe appeared under ${dir} within 30 s`);

  // watchdog: armed at lease time; re-arm if it is gone
  const lf = leaseFile(cfg, lease.id);
  const cur = readJson(lf);
  if (cur && cur !== "bad" && !sys.procAlive(cur.watchdogPid, cur.watchdogStart) && ptMjs) { startWatchdog(cfg, lease.id, ptMjs, sys); notes.push("watchdog was not alive: restarted"); }

  const info = { inst, leaseId: lease.id, pid: game.pid, start: game.start, startedMs: t0, hwnd: "0", sessionDir: null, size, pos, oasisPort: cfg.instances[inst].oasis, ready: false, notes, ...(docsUrl ? { docsUrl: true } : {}) };
  const save = () => writeJson(infoFile(cfg, lease.id, inst), info);
  fs.mkdirSync(`${run}/${inst}`, { recursive: true });
  save();
  // the lease record carries the launch too; the watchdog rewrites the record each tick, so verify after a moment
  const stamp = () => { const r = readJson(lf); if (r && r !== "bad") { r.launch = { ...(r.launch || {}), [inst]: { pid: game.pid, start: game.start, hwnd: info.hwnd } }; try { writeJson(lf, r); } catch { /* next time */ } } };
  stamp();

  // ready: ImGui line from THIS process's log, then the session folder; hwnd meanwhile
  const log = melangeLog(cfg, inst);
  const t1 = Date.now();
  let ready = false;
  while (Date.now() - t1 < readySec * 1000) {
    if (!sys.pidExists(game.pid)) throw new Error(`${inst}: the game exited during startup (see ${log})`);
    if (info.hwnd === "0") info.hwnd = sys.mainWindow ? sys.mainWindow(game.pid) : "0";
    if (!info.oasisSource) { const u = oasisUrl(cfg, inst, info); if (u) info.oasisSource = u.source; } // capture the URL while the Documents file is ours
    const txt = readFrom(log, 0).text;
    const sm = new RegExp(`logging: session (\\S+), root ([^\\r\\n]+)`).exec(txt);
    if (sm && sm[1].includes(`_pid${game.pid}`) && /\[overlay\] ImGui .* ready/.test(txt)) {
      info.sessionDir = `${fwd(sm[2]).replace(/\/+$/, "")}/${sm[1]}`;
      ready = true; break;
    }
    await sleep(info.oasisSource ? 500 : 150);
  }
  for (let i = 0; i < 40 && !info.oasisSource; i++) { const u = oasisUrl(cfg, inst, info); if (u) info.oasisSource = u.source; else await sleep(150); }
  if (info.hwnd === "0" && sys.mainWindow) info.hwnd = sys.mainWindow(game.pid);
  info.ready = ready; info.readyMs = Date.now() - t1;
  save(); stamp();
  await sleep(2500); stamp(); // the watchdog's next tick may have overwritten the record
  if (!ready) throw Object.assign(new Error(`${inst}: not ready within ${readySec} s (no [overlay] ImGui ready for pid ${game.pid})`), { info });
  return info;
}
