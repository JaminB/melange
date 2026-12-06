// OS probes: processes, start times, bound ports. All synchronous; PowerShell only where Node cannot tell.
import { spawnSync, execFile } from "node:child_process";

export function ps(script, timeout = 30000) {
  const r = spawnSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", script], {
    encoding: "utf8", windowsHide: true, timeout,
  });
  return r.stdout || "";
}

const startCache = new Map();
/** ISO start time of a live process, or null. Never cached for dead results. */
export function procStart(pid) {
  if (!pid) return null;
  if (!pidExists(pid)) { startCache.delete(pid); return null; }
  if (startCache.has(pid)) return startCache.get(pid);
  const out = ps(`$ErrorActionPreference='SilentlyContinue'; $p=Get-Process -Id ${Number(pid)}; if($p){$p.StartTime.ToUniversalTime().ToString('o')}`).trim();
  if (out) startCache.set(pid, out);
  return out || null;
}

export function pidExists(pid) {
  try { process.kill(pid, 0); return true; } catch (e) { return e.code === "EPERM"; }
}

/** true when `pid` is running AND started at `start` (a reused PID never counts as alive). */
export function procAlive(pid, start) {
  if (!pid || !pidExists(pid)) return false;
  if (!start) return true;
  return procStart(pid) === start;
}

const GAMES_PS = `$ErrorActionPreference='SilentlyContinue'; $r=@(Get-CimInstance Win32_Process -Filter "Name='WormsMayhem.exe'" | ForEach-Object { [pscustomobject]@{pid=[int]$_.ProcessId;path=[string]$_.ExecutablePath;start=$_.CreationDate.ToUniversalTime().ToString('o')} }); ConvertTo-Json -Compress -InputObject $r`;
function parseGames(out) {
  out = String(out || "").trim();
  if (!out) return [];
  try {
    const j = JSON.parse(out);
    return (Array.isArray(j) ? j : [j]).map((g) => ({ pid: g.pid, start: g.start, path: String(g.path || "").split(String.fromCharCode(92)).join("/").toLowerCase() }));
  } catch { return []; }
}
/** All WormsMayhem.exe processes: [{pid, path, start}] with path normalised to lower-case forward slashes. */
export function listGames() { return parseGames(ps(GAMES_PS)); }

/** listGames without blocking the event loop (the watchdog scans in the background so its guards keep their 1 s tick). */
export function listGamesAsync(timeout = 30000) {
  return new Promise((resolve) => {
    execFile("powershell.exe", ["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", GAMES_PS], { encoding: "utf8", windowsHide: true, timeout },
      (err, stdout) => resolve(parseGames(stdout)));
  });
}

/** Bound local ports: {udp:Set<number>, tcp:Set<number>} (tcp = LISTENING only). */
export function boundPorts() {
  const parse = (proto) => {
    const r = spawnSync("netstat.exe", ["-ano", "-p", proto], { encoding: "utf8", windowsHide: true, timeout: 20000 });
    const set = new Set();
    for (const line of (r.stdout || "").split(/\r?\n/)) {
      const f = line.trim().split(/\s+/);
      if (f[0] !== proto.toUpperCase()) continue;
      if (proto === "TCP" && f[3] !== "LISTENING") continue;
      const a = f[1] || "";
      const p = Number(a.slice(a.lastIndexOf(":") + 1));
      if (p) set.add(p);
    }
    return set;
  };
  return { udp: parse("UDP"), tcp: parse("TCP") };
}

/** Main window handle of a process as a number string ("0" until the window exists). */
export function mainWindow(pid) {
  const out = ps(`$ErrorActionPreference='SilentlyContinue'; $p=Get-Process -Id ${Number(pid)}; if($p){[int64]$p.MainWindowHandle}`, 15000).trim();
  return /^\d+$/.test(out) ? out : "0";
}

/** TerminateProcess right now (no tree walk): the guards' fast path. killTree still sweeps children afterwards. */
export function killNow(pid) {
  try { process.kill(pid, "SIGKILL"); return true; } catch { return false; }
}

/** Kill the processes whose parent was `pid` (after killNow, a dead parent can no longer be walked by taskkill /T). */
export function killChildren(pid) {
  ps(`$ErrorActionPreference='SilentlyContinue'; Get-CimInstance Win32_Process -Filter "ParentProcessId=${Number(pid)}" | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }`, 20000);
}

export function killTree(pid) {
  spawnSync("taskkill.exe", ["/F", "/T", "/PID", String(pid)], { windowsHide: true, timeout: 20000 });
}

export default { procStart, procAlive, pidExists, listGames, listGamesAsync, boundPorts, killTree, killNow, killChildren, mainWindow };
