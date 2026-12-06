// pt build: runs a worktree's build.ps1 into dist-<out> (never dist\), under a per-worktree+out lock, then proves the asi
// has the markers a test instance needs and records its sha256. verifyAsi is also used by pt deploy.
import fs from "node:fs";
import crypto from "node:crypto";
import { spawn } from "node:child_process";
import realSys from "./sys.mjs";
import { dirs, readJson, writeJson } from "./lease.mjs";

export const DEFAULT_PRIVATE = "C:/Users/Jamin/Desktop/melange-private";
const OUT_RE = /^[A-Za-z0-9_-]{1,32}$/;
const fwd = (p) => String(p).split(String.fromCharCode(92)).join("/").replace(/\/+$/, "");

/** The version string a build of this worktree must carry: "Melange X.Y.Z" from CMakeLists.txt. */
export function expectedVersion(worktree) {
  const t = fs.readFileSync(`${fwd(worktree)}/CMakeLists.txt`, "utf8");
  const m = /project\(\s*Melange\s+VERSION\s+(\d+\.\d+\.\d+)/i.exec(t);
  if (!m) throw new Error("no project(Melange VERSION x.y.z) in CMakeLists.txt");
  return `Melange ${m[1]}`;
}

// Marker name -> the text that must be in melange.asi (ASCII or UTF-16LE).
export const markerTable = (version) => ({
  version,
  localnet: "Steam lobby/P2P over localhost",
  automation: "RunInBackground",
  testiso: "[testiso]",
  savesandbox: "[savesandbox]",
});

const utf16 = (s) => Buffer.from(s, "utf16le");

/** Check the asi at `file`. skip: marker names to leave out (recorded). Returns {ok, sha256, size, found, missing, skipped}. */
export function verifyAsi(file, { version, skip = [] }) {
  const buf = fs.readFileSync(file);
  const found = {}, missing = [];
  for (const [name, text] of Object.entries(markerTable(version))) {
    if (skip.includes(name)) continue;
    const hit = buf.includes(Buffer.from(text, "latin1")) || buf.includes(utf16(text));
    found[name] = hit;
    if (!hit) missing.push(name);
  }
  return { ok: missing.length === 0, file, size: buf.length, sha256: crypto.createHash("sha256").update(buf).digest("hex"), version, found, missing, skipped: skip };
}

function lock(cfg, key, sys) {
  const d = `${dirs(cfg).state}/locks`;
  fs.mkdirSync(d, { recursive: true });
  const f = `${d}/build-${key}.lock`;
  for (let i = 0; i < 2; i++) {
    try {
      const fd = fs.openSync(f, "wx");
      fs.writeSync(fd, JSON.stringify({ pid: process.pid, at: new Date().toISOString() }));
      fs.closeSync(fd);
      return () => { try { fs.unlinkSync(f); } catch { /* gone */ } };
    } catch (e) {
      if (e.code !== "EEXIST") throw e;
      const o = readJson(f);
      const dead = o && o !== "bad" && o.pid && !sys.pidExists(o.pid);
      if (!dead) return null;
      try { fs.unlinkSync(f); } catch { /* raced */ }
    }
  }
  return null;
}

export async function build(cfg, { worktree, out, privateDir = DEFAULT_PRIVATE, version, skip = [], timeoutMs = 25 * 60000, sys = realSys, run = null }) {
  if (!worktree) return { ok: false, error: "usage: pt build --worktree <wt> --out va-<name>" };
  const wt = fwd(worktree);
  if (!out || !OUT_RE.test(out)) return { ok: false, error: "--out: a short name of letters, digits, - and _ (the public dist\\ is never built into)" };
  if (!fs.existsSync(`${wt}/build.ps1`)) return { ok: false, error: `no build.ps1 in ${wt}` };
  const key = crypto.createHash("sha1").update(`${wt.toLowerCase()}|${out}`).digest("hex").slice(0, 12);
  const release = lock(cfg, key, sys);
  if (!release) return { ok: false, error: "busy", reason: `a build of ${wt} -> ${out} is already running` };
  const t0 = Date.now();
  try {
    const dist = `${wt}/dist-${out}`;
    const ver = version || expectedVersion(wt);
    const logFile = `${dirs(cfg).state}/builds/${out}.log`;
    fs.mkdirSync(`${dirs(cfg).state}/builds`, { recursive: true });
    const code = await (run ?? defaultRun)(["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", `${wt}/build.ps1`, "-PrivateDir", privateDir, "-Out", out], logFile, timeoutMs);
    if (code !== 0) {
      const tail = fs.existsSync(logFile) ? fs.readFileSync(logFile, "utf8").split(/\r?\n/).slice(-15).join("\n") : "";
      return { ok: false, error: code === "timeout" ? "build timed out" : `build.ps1 exit ${code}`, log: logFile, tail };
    }
    const asi = `${dist}/melange.asi`;
    if (!fs.existsSync(asi)) return { ok: false, error: `build.ps1 succeeded but ${asi} is missing`, log: logFile };
    const v = verifyAsi(asi, { version: ver, skip });
    const rec = { worktree: wt, out, dist, builtAt: new Date().toISOString(), seconds: Math.round((Date.now() - t0) / 1000), ...v, log: logFile };
    writeJson(`${dirs(cfg).state}/builds/${out}.json`, rec);
    if (!v.ok) return { ok: false, error: `build lacks markers: ${v.missing.join(", ")}`, ...rec };
    return { ok: true, ...rec };
  } finally { release(); }
}

function defaultRun(args, logFile, timeoutMs) {
  return new Promise((resolve) => {
    const log = fs.openSync(logFile, "w");
    const c = spawn("powershell.exe", args, { stdio: ["ignore", log, log], windowsHide: true });
    const t = setTimeout(() => { realSys.killTree(c.pid); resolve("timeout"); }, timeoutMs);
    c.on("exit", (code) => { clearTimeout(t); try { fs.closeSync(log); } catch { /* */ } resolve(code ?? 1); });
    c.on("error", () => { clearTimeout(t); resolve(1); });
  });
}
