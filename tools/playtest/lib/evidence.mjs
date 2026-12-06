// Evidence for a leased test run (validation.md 4.8): the run folder, manifest.json, shots, video, per-process audio,
// copied logs (with a secret grep) and verdict.json.
//
//   <state>/runs/<runId>/        runId = the lease id unless --run-id says otherwise
//     manifest.json              build sha256 + version, plugin ids/versions/folder hashes, redacted ini, ports, git heads
//     verdict.json               {scenario, pass, checks[], videos[], shots[], audio[]}
//     shots/va-<runId>-<inst>-<label>.png      copied from the game's own folder; the original is deleted by exact name
//     video/<inst>-<label>.mp4   ffmpeg gfxcapture on the game's hwnd (Windows Graphics Capture: a covered window is fine)
//     video/<inst>-<label>.wav   WASAPI process loopback of the game's pid (native/procaudio.cs, built at first use)
//     <inst>/                    Melange.log, events*.jsonl, Net log, wormsign.peers lines, ini.before / ini.after
//
// Nothing here deletes anything but the exact files this module created (shot originals, the scratch wav of a failed capture).
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { spawn, spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import * as G from "./game.mjs";
import { dirs, readJson, writeJson, sleep, findLease } from "./lease.mjs";
import { instDir } from "./config.mjs";
import { hashDir, listMods } from "./plugins.mjs";
import { validate } from "./schema.mjs";
import realSys from "./sys.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url)).split(String.fromCharCode(92)).join("/");
export const toolsDir = path.posix.dirname(HERE); // tools/playtest
export const manifestSchema = () => JSON.parse(fs.readFileSync(`${toolsDir}/schemas/manifest.schema.json`, "utf8"));
export const verdictSchema = () => JSON.parse(fs.readFileSync(`${toolsDir}/schemas/verdict.schema.json`, "utf8"));
const fwd = (p) => String(p).split(String.fromCharCode(92)).join("/");
const sha = (p) => (fs.existsSync(p) ? crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex") : null);
const safe = (s) => String(s).replace(/[^\w.-]/g, "_");

// ---------------------------------------------------------------- run folder
export const runDir = (cfg, runId) => `${dirs(cfg).runs}/${runId}`;
export const shotName = (runId, inst, label) => safe(`va-${runId}-${inst}-${label}`);

/** The run an evidence command writes into: --run-id, else the lease id. */
export function resolveRun(cfg, { lease: leaseId, inst, runId }, sys = realSys) {
  const t = G.resolveTarget(cfg, { lease: leaseId, inst }, sys);
  const id = safe(runId || t.lease.id);
  const dir = runDir(cfg, id);
  fs.mkdirSync(dir, { recursive: true });
  return { ...t, runId: id, dir };
}

// ---------------------------------------------------------------- secrets
const SENSITIVE_KEY = /key|token|secret|passw|auth|cookie|credential|e-?mail|contact|user[-_]?agent/i;
/** [name, regex, replacement]. Each is applied to text that is copied into a run folder. */
const SECRET_RES = [
  ["oasis-key", /([?&]k=)[A-Za-z0-9_\-%.]{6,}/g, "$1***"],
  ["bearer", /(Bearer\s+)[A-Za-z0-9._~+\/\-]{10,}=*/g, "$1***"],
  // not pt's own masks: a --secret deploy writes "AI.ApiKey=<redacted>" into deploy-manifest.json
  ["assignment", /\b((?:api[_-]?key|access[_-]?token|auth[_-]?token|secret|password|passwd|authorization|cookie)\s*["']?\s*[=:]\s*["']?)(?!<redacted>|\*\*\*)[^\s"',;&]{6,}/gi, "$1***"],
  ["provider-key", /\b(sk-[A-Za-z0-9_\-]{16,}|gh[pousr]_[A-Za-z0-9]{20,}|AIza[0-9A-Za-z_\-]{30,}|xox[abp]-[A-Za-z0-9\-]{10,})/g, "***"],
  ["email", /\b[\w.+-]+@[\w-]+\.[\w.-]+\b/g, "***@***"],
  // a DPAPI-protected ini value (melange::secrets, [Thumper] GrantSalt, [AI] ApiKey): no "dpapi:" text is left behind
  ["dpapi", /dpapi:[A-Za-z0-9+\/=_-]{8,}/g, "<dpapi-protected>"],
];
/** {text, hits:[{kind, count}]} with every secret masked. */
export function redactText(text) {
  const hits = [];
  for (const [kind, re, rep] of SECRET_RES) {
    let n = 0;
    text = text.replace(re, (...m) => { n++; return rep.replace(/\$(\d)/g, (_, d) => m[Number(d)] ?? ""); });
    if (n) hits.push({ kind, count: n });
  }
  return { text, hits };
}
/** Melange.ini text -> {Section: {key: value}} with sensitive keys and values masked (comments and empty keys dropped). */
export function redactIni(text) {
  const out = {};
  let sec = "";
  for (const raw of String(text).split(/\r?\n/)) {
    const line = raw.replace(/\s;.*$/, "").trim();
    if (!line || line.startsWith(";") || line.startsWith("#")) continue;
    const s = /^\[([^\]]+)\]$/.exec(line);
    if (s) { sec = s[1]; out[sec] ??= {}; continue; }
    const i = line.indexOf("=");
    if (i < 0) continue;
    const k = line.slice(0, i).trim();
    let v = line.slice(i + 1).trim();
    if (v === "") continue;
    v = SENSITIVE_KEY.test(k) ? "<redacted>" : redactText(v).text;
    (out[sec || "_"] ??= {})[k] = v;
  }
  return out;
}

const TEXT_EXT = /\.(log|txt|json|jsonl|ini|cfg|xml|csv|md)$/i;
/** Copy a file into the run folder; text files are redacted on the way. Returns {file, bytes, redacted:n}. */
export function copyEvidence(src, dst, { maxBytes = 4 << 20 } = {}) {
  fs.mkdirSync(path.dirname(dst), { recursive: true });
  const st = fs.statSync(src);
  // the ini backups (Melange.ini.before) are text too, whatever their extension
  if (!TEXT_EXT.test(src) && !/\.ini\.(before|after)$/i.test(src)) { fs.copyFileSync(src, dst); return { file: dst, bytes: st.size, redacted: 0 }; }
  let buf = fs.readFileSync(src);
  let cut = false;
  if (buf.length > maxBytes) { buf = buf.subarray(buf.length - maxBytes); const nl = buf.indexOf(10); if (nl >= 0) buf = buf.subarray(nl + 1); cut = true; }
  const r = redactText(buf.toString("utf8"));
  fs.writeFileSync(dst, (cut ? "[... earlier part cut by pt collect ...]\n" : "") + r.text);
  return { file: dst, bytes: Buffer.byteLength(r.text), redacted: r.hits.reduce((a, h) => a + h.count, 0), cut };
}

// ---------------------------------------------------------------- manifest
function gitHead(dir) {
  const run = (...a) => spawnSync("git", ["-C", dir, ...a], { encoding: "utf8", windowsHide: true, timeout: 15000 });
  const h = run("rev-parse", "HEAD");
  if (h.status !== 0) return { head: null, branch: null, dirty: null };
  const b = run("rev-parse", "--abbrev-ref", "HEAD");
  const d = run("status", "--porcelain");
  return { head: h.stdout.trim(), branch: b.stdout.trim(), dirty: d.status === 0 ? d.stdout.trim().length > 0 : null };
}

/** Plugins of an instance: [{id, version, enabled, hash}] (the folder hash is the content identity, plugins.hashDir). */
export function pluginsOf(cfg, inst) {
  const mods = `${instDir(cfg, inst)}/Mods`;
  let enabled = {};
  try { enabled = JSON.parse(fs.readFileSync(`${mods}/thumper-state.json`, "utf8")).enabled || {}; } catch { /* no state file */ }
  return listMods(mods).map((id) => {
    let version = null; try { version = JSON.parse(fs.readFileSync(`${mods}/${id}/spice.json`, "utf8")).version ?? null; } catch { /* unreadable */ }
    let hash = null; try { hash = hashDir(`${mods}/${id}`); } catch { /* locked */ }
    return { id, version, enabled: id in enabled ? !!enabled[id] : null, hash };
  });
}

/** The build identity of an instance: sha256 of melange.asi, the version the last pt deploy recorded for that sha. */
export function buildOf(cfg, inst) {
  const asi = `${instDir(cfg, inst)}/melange.asi`;
  const now = sha(asi);
  const rec = readJson(`${dirs(cfg).state}/deployed/${inst}.json`);
  const same = rec && rec !== "bad" && rec.sha256 === now;
  return { sha256: now, version: same ? rec.version ?? null : null, dist: same ? rec.dist ?? null : null };
}

/** Builds the manifest object (pure reads). `lease` is a live or ended lease record. */
export function buildManifest(cfg, lease, { runId, scenario = null, worktrees = [], endReason, endedAt } = {}) {
  const ended = readJson(`${dirs(cfg).ended}/${lease.id}.json`);
  const e = ended && ended !== "bad" ? ended : null;
  const instances = {};
  for (const inst of lease.insts) {
    const info = G.readInfo(cfg, lease.id, inst);
    let ini = {};
    try { ini = redactIni(fs.readFileSync(`${instDir(cfg, inst)}/Melange.ini`, "utf8")); } catch { /* none */ }
    instances[inst] = {
      name: cfg.instances[inst]?.name ?? inst, dir: instDir(cfg, inst), build: buildOf(cfg, inst), plugins: pluginsOf(cfg, inst), ini,
      ports: { oasis: lease.ports?.[inst]?.oasis ?? cfg.instances[inst]?.oasis ?? null, basePort: lease.ports?.[inst]?.basePort ?? lease.basePort ?? null },
      game: info ? { pid: info.pid, start: info.start, hwnd: info.hwnd, size: info.size, ready: info.ready, sessionDir: info.sessionDir } : null,
    };
  }
  const wts = [...new Set([toolsDir.replace(/\/tools\/playtest$/, ""), ...(cfg.gitWorktrees || []), ...worktrees.map(fwd)])];
  const gitHeads = {};
  for (const w of wts) gitHeads[w] = gitHead(w);
  const m = {
    version: 1, runId, lease: lease.id, scenario, createdAt: new Date().toISOString(), pool: lease.pool ?? null, basePort: lease.basePort ?? null,
    agent: lease.agent ?? null, purpose: lease.purpose ?? null, instances, gitHeads,
    start: lease.acquired ?? null, end: endedAt ?? e?.endedAt ?? e?.ended ?? null, endReason: endReason ?? e?.endReason ?? null,
  };
  return m;
}

export function writeManifest(cfg, lease, opts) {
  const m = buildManifest(cfg, lease, opts);
  const f = `${runDir(cfg, opts.runId)}/manifest.json`;
  const prev = readJson(f);
  if (prev && prev !== "bad") { for (const k of ["redactions", "deleted"]) if (prev[k]) m[k] = prev[k]; if (!opts.scenario && prev.scenario) m.scenario = prev.scenario; }
  fs.mkdirSync(path.dirname(f), { recursive: true });
  fs.writeFileSync(f, JSON.stringify(m, null, 1));
  return { file: f, manifest: m, errors: validate(m, manifestSchema()) };
}

/** Adds fields to manifest.json (redactions, deleted) without rebuilding it. */
function amendManifest(cfg, runId, fn) {
  const f = `${runDir(cfg, runId)}/manifest.json`;
  const m = readJson(f);
  if (!m || m === "bad") return;
  fn(m);
  fs.writeFileSync(f, JSON.stringify(m, null, 1));
}

// ---------------------------------------------------------------- shots
/** Deletes only a file this module created: its name must be exactly va-<runId>-<inst>-<label>.png. */
export function deleteExact(file, expectedName) {
  if (path.basename(file) !== `${expectedName}.png` || !/^va-/.test(expectedName)) return false;
  try { fs.unlinkSync(file); return true; } catch { return false; }
}

const waitFile = async (f, ms = 8000) => { const t0 = Date.now(); while (Date.now() - t0 < ms && !fs.existsSync(f)) await sleep(100); await sleep(150); return fs.existsSync(f); };

/**
 * One screenshot of an instance. via: "mtgrab" (default: mt.grab, HUD included, any scene), "docshot" (the finished frame,
 * overlay included), "render" (Oasis render.shot: clean or camera pose, in a match). Returns {ok, name, file, via, bytes, width, height}.
 */
export async function grab(cfg, { inst, info, runId, label, via = "mtgrab", clean = false, width = 1280, requirePlay = false, shotsDir, lease }, sys = realSys) {
  const name = shotName(runId, inst, label || "shot");
  const dest = `${shotsDir || `${runDir(cfg, runId)}/shots`}/${name}.png`;
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  let src = null;
  if (via === "mtgrab" || via === "docshot") {
    src = `${G.dataDir(cfg, inst)}/${via === "mtgrab" ? "m1t" : "docshot"}/${name}.png`;
    try { fs.unlinkSync(src); } catch { /* none */ }
    await G.runSequence(cfg, inst, info, [`${via === "mtgrab" ? "mt.grab" : "docshot"} ${name}`], { waitSec: 20 });
    if (!(await waitFile(src))) return { ok: false, name, via, error: `${src} did not appear (is the ${via === "mtgrab" ? "m1t" : "DocShot"} module in this build and enabled in the ini?)` };
  } else if (via === "render") {
    let r;
    for (let i = 0; i < 60; i++) {
      const x = await G.rpc(cfg, inst, info, "render.shot", { name, width, clean, ...(requirePlay ? { requirePlay: true } : {}) }, { waitSec: 10 });
      r = x.result && (x.result.text ? safeJson(x.result.text) : x.result);
      if (r?.ready !== false) break;
      await sleep(250);
    }
    if (!r?.path) return { ok: false, name, via, error: `render.shot gave no file: ${JSON.stringify(r)?.slice(0, 200)}` };
    src = fwd(r.path);
  } else return { ok: false, name, via, error: `unknown --via ${via} (mtgrab, docshot, render)` };
  fs.copyFileSync(src, dest);
  // the original goes, by exact name; render.shot's lives in the user's Documents\Melange\shots, ours alone by its name
  const removed = deleteExact(src, name);
  const dim = pngSize(dest);
  amendManifest(cfg, runId, (m) => { if (removed) (m.deleted ??= []).push(fwd(src)); });
  return { ok: true, name, file: dest, via, bytes: fs.statSync(dest).size, ...dim, originalRemoved: removed };
}
const safeJson = (t) => { try { return JSON.parse(t); } catch { return null; } };
function pngSize(f) {
  try { const b = Buffer.alloc(24); const fd = fs.openSync(f, "r"); fs.readSync(fd, b, 0, 24, 0); fs.closeSync(fd); return b.toString("latin1", 1, 4) === "PNG" ? { width: b.readUInt32BE(16), height: b.readUInt32BE(20) } : {}; } catch { return {}; }
}

// ---------------------------------------------------------------- log triggers
/**
 * Resolves when a Melange.log line written from now on matches `re` (or {matched:false} at the timeout / game exit).
 * `read(off) -> {text,next}` is injectable for tests.
 */
export async function waitLog(cfg, inst, re, { timeoutSec = 120, pid, read, alive } = {}) {
  const file = G.melangeLog(cfg, inst);
  const rd = read || ((o) => G.readFrom(file, o));
  let off = read ? (read(0).size ?? 0) : (fs.existsSync(file) ? fs.statSync(file).size : 0);
  const t0 = Date.now();
  for (;;) {
    const r = rd(off);
    off = r.next;
    for (const l of r.text.split("\n")) if (l && re.test(l)) return { matched: true, line: l.replace(/\r$/, ""), ms: Date.now() - t0 };
    if ((alive ? !alive() : pid && !realSys.pidExists(pid))) return { matched: false, error: "game exited" };
    if (Date.now() - t0 > timeoutSec * 1000) return { matched: false, error: `no log line matched ${re} within ${timeoutSec} s` };
    await sleep(40);
  }
}

// ---------------------------------------------------------------- video
export const findFfmpeg = (cfg) => {
  if (cfg.ffmpeg && fs.existsSync(cfg.ffmpeg)) return cfg.ffmpeg;
  const root = `${process.env.LOCALAPPDATA ? fwd(process.env.LOCALAPPDATA) : ""}/Microsoft/WinGet/Packages`;
  try {
    for (const p of fs.readdirSync(root).filter((n) => /^Gyan\.FFmpeg/.test(n))) {
      for (const v of fs.readdirSync(`${root}/${p}`)) { const f = `${root}/${p}/${v}/bin/ffmpeg.exe`; if (fs.existsSync(f)) return f; }
    }
  } catch { /* not installed through winget */ }
  return "ffmpeg";
};

/** ffmpeg arguments for a Windows Graphics Capture of one window: x264 crf 23, 30 fps, even size. */
export function videoArgs({ hwnd, seconds, out, fps = 30, crf = 23, width = 0 }) {
  const scale = width ? `scale=${width}:-2` : "scale=trunc(iw/2)*2:trunc(ih/2)*2";
  return ["-hide_banner", "-loglevel", "error", "-y", "-progress", "pipe:1", "-nostats",
    "-f", "lavfi", "-i", `gfxcapture=hwnd=${hwnd}:capture_cursor=0:max_framerate=${fps}`,
    "-vf", `hwdownload,format=bgra,${scale},format=yuv420p`, "-r", String(fps), "-t", String(seconds),
    "-c:v", "libx264", "-preset", "veryfast", "-crf", String(crf), "-movflags", "+faststart", fwd(out)];
}

/** Records the game's window. startOn (RegExp): wait for that Melange.log line first. Returns {ok, file, seconds, startLagMs, ...}. */
export async function video(cfg, { inst, info, runId, label, seconds = 10, startOn, startOnTimeoutSec = 120, fps = 30, crf = 23, width = 0, outDir, onStarted, startedAfterMs = 1500 }, sys = realSys) {
  const out = `${outDir || `${runDir(cfg, runId)}/video`}/${safe(`${inst}-${label || "video"}`)}.mp4`;
  fs.mkdirSync(path.dirname(out), { recursive: true });
  let hwnd = info?.hwnd;
  if (!hwnd || hwnd === "0") hwnd = sys.mainWindow(info.pid);
  if (!hwnd || hwnd === "0") return { ok: false, error: `${inst}: no window handle for pid ${info?.pid}` };
  let armed = null;
  if (startOn) {
    armed = await waitLog(cfg, inst, startOn instanceof RegExp ? startOn : new RegExp(startOn), { timeoutSec: startOnTimeoutSec, pid: info.pid });
    if (!armed.matched) return { ok: false, error: armed.error, armed };
  }
  const ff = findFfmpeg(cfg);
  const t0 = Date.now();
  const child = spawn(ff, videoArgs({ hwnd, seconds, out, fps, crf, width }), { windowsHide: true, stdio: ["ignore", "pipe", "pipe"] });
  let errText = "", frames = 0;
  child.stdout.on("data", (d) => { const m = /frame=(\d+)/.exec(String(d)); if (m) frames = Number(m[1]); });
  // gfxcapture delivers its first frame ~1 s after the spawn: onStarted runs startedAfterMs (default 1.5 s) in, so the action it triggers is on tape
  if (onStarted) setTimeout(() => { Promise.resolve(onStarted(Date.now())).catch(() => {}); }, startedAfterMs);
  child.stderr.on("data", (d) => { errText += d; });
  const code = await new Promise((res) => { child.on("error", (e) => { errText += String(e); res(-1); }); child.on("close", res); });
  if (code !== 0 || !fs.existsSync(out)) return { ok: false, error: `ffmpeg exited ${code}: ${errText.trim().slice(-400)}`, file: out };
  const probe = probeVideo(ff, out);
  const wallMs = Date.now() - t0;
  return { ok: true, file: out, hwnd, seconds, wallMs, startLagMs: Math.max(0, wallMs - Math.round(seconds * 1000)), frames: probe.frames ?? frames, ...probe, bytes: fs.statSync(out).size, armed: armed && { line: armed.line, ms: armed.ms } };
}

export function probeVideo(ffmpeg, file) {
  const probe = ffmpeg.replace(/ffmpeg(\.exe)?$/i, (m) => m.replace("ffmpeg", "ffprobe"));
  const r = spawnSync(probe, ["-v", "error", "-count_frames", "-select_streams", "v:0", "-show_entries", "stream=width,height,nb_read_frames,duration", "-show_entries", "format=duration", "-of", "json", fwd(file)], { encoding: "utf8", windowsHide: true, timeout: 60000 });
  try {
    const j = JSON.parse(r.stdout), s = j.streams?.[0] || {};
    return { width: s.width, height: s.height, frames: s.nb_read_frames ? Number(s.nb_read_frames) : undefined, duration: Number(j.format?.duration ?? s.duration) || undefined };
  } catch { return {}; }
}

/** The mean luma (0..255) and the number of distinct sampled frames of a video: used to check a clip is not black and moves. */
export function videoStats(ffmpeg, file) {
  const r = spawnSync(ffmpeg, ["-hide_banner", "-loglevel", "error", "-i", fwd(file), "-vf", "fps=2,scale=64:36,format=gray", "-f", "rawvideo", "-"], { maxBuffer: 64 << 20, windowsHide: true, timeout: 120000 });
  const buf = r.stdout || Buffer.alloc(0), fsz = 64 * 36, n = Math.floor(buf.length / fsz);
  let sum = 0, changed = 0;
  for (let i = 0; i < n; i++) {
    let s = 0; for (let k = 0; k < fsz; k++) s += buf[i * fsz + k];
    sum += s / fsz;
    if (i && Buffer.compare(buf.subarray(i * fsz, (i + 1) * fsz), buf.subarray((i - 1) * fsz, i * fsz)) !== 0) changed++;
  }
  return { sampled: n, meanLuma: n ? sum / n : null, changedFrames: changed };
}

// ---------------------------------------------------------------- audio
export const audioExe = () => `${toolsDir}/bin/procaudio.exe`;
export const audioSrc = () => `${toolsDir}/native/procaudio.cs`;
export const findCsc = (cfg) => {
  if (cfg.csc && fs.existsSync(cfg.csc)) return cfg.csc;
  const win = process.env.WINDIR ? fwd(process.env.WINDIR) : "C:/Windows";
  for (const d of ["Framework64", "Framework"]) { const f = `${win}/Microsoft.NET/${d}/v4.0.30319/csc.exe`; if (fs.existsSync(f)) return f; }
  return null;
};
/** Compiles native/procaudio.cs into bin/ when the exe is missing or older than the source. Returns the exe path. */
export function ensureAudioTool(cfg) {
  const exe = audioExe(), src = audioSrc();
  if (fs.existsSync(exe) && fs.statSync(exe).mtimeMs >= fs.statSync(src).mtimeMs) return exe;
  const csc = findCsc(cfg);
  if (!csc) throw new Error("no .NET Framework csc.exe found (needed once to build tools/playtest/bin/procaudio.exe)");
  fs.mkdirSync(path.dirname(exe), { recursive: true });
  const r = spawnSync(csc, ["/nologo", "/platform:x64", "/optimize", `/out:${exe.split("/").join(String.fromCharCode(92))}`, src.split("/").join(String.fromCharCode(92))], { encoding: "utf8", windowsHide: true, timeout: 120000 });
  if (r.status !== 0 || !fs.existsSync(exe)) throw new Error(`csc failed: ${(r.stdout || "") + (r.stderr || "")}`.slice(0, 600));
  return exe;
}

/**
 * Captures the audio of one game process. `onStarted` runs when capture is on (queue the sound there). Returns the tool's
 * result {ok, rms, rmsDb, peak, perSecond[], wav, audible}. `audible`: a peak above `threshold` (default 0.01 = -40 dBFS).
 */
export async function audio(cfg, { inst, info, runId, label, seconds = 10, startOn, startOnTimeoutSec = 120, threshold = 0.01, onStarted, outDir }, sys = realSys) {
  const wav = `${outDir || `${runDir(cfg, runId)}/video`}/${safe(`${inst}-${label || "audio"}`)}.wav`;
  fs.mkdirSync(path.dirname(wav), { recursive: true });
  if (!info?.pid || !sys.pidExists(info.pid)) return { ok: false, error: `${inst}: game pid ${info?.pid} is not running` };
  let exe;
  try { exe = ensureAudioTool(cfg); } catch (e) { return { ok: false, error: String(e.message || e) }; }
  if (startOn) {
    const a = await waitLog(cfg, inst, startOn instanceof RegExp ? startOn : new RegExp(startOn), { timeoutSec: startOnTimeoutSec, pid: info.pid });
    if (!a.matched) return { ok: false, error: a.error };
  }
  const child = spawn(exe, [String(info.pid), String(seconds), wav.split("/").join(String.fromCharCode(92))], { windowsHide: true, stdio: ["ignore", "pipe", "pipe"] });
  let buf = "", errText = "", started = false, res = null;
  const closed = new Promise((r) => { child.on("error", (e) => { errText += String(e); r(-1); }); child.on("close", r); });
  child.stderr.on("data", (d) => { errText += d; });
  child.stdout.on("data", (d) => {
    buf += d;
    let i;
    while ((i = buf.indexOf("\n")) >= 0) {
      const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
      let j; try { j = JSON.parse(line); } catch { continue; }
      if (j.event === "started") { started = true; if (onStarted) Promise.resolve(onStarted(Date.now())).catch(() => {}); }
      else if ("ok" in j) res = j;
    }
  });
  await closed;
  if (!res) return { ok: false, error: `procaudio gave no result${errText ? `: ${errText.trim().slice(-300)}` : ""}`, started };
  if (!res.ok) return { ok: false, error: res.error, started };
  return { ...res, label, inst, audible: res.peak > threshold, threshold, file: wav };
}

/** The loudest second of an audio result: {s, rms, db, peak} (null for an empty result). */
export const peakSecond = (r) => (r?.perSecond || []).reduce((b, s) => (!b || s.peak > b.peak ? s : b), null);

// ---------------------------------------------------------------- collect logs
/** Copies each instance's logs into <run>/<inst>/ (secrets masked) and records the masks in the manifest. */
export function collect(cfg, lease, runId, { maxBytes = 4 << 20 } = {}) {
  const run = runDir(cfg, runId);
  const copied = [], redactions = [];
  const put = (src, dstRel) => {
    if (!src || !fs.existsSync(src)) return;
    const r = copyEvidence(src, `${run}/${dstRel}`, { maxBytes });
    copied.push(dstRel);
    if (r.redacted) redactions.push({ file: dstRel, count: r.redacted });
  };
  for (const inst of lease.insts) {
    const info = G.readInfo(cfg, lease.id, inst);
    put(G.melangeLog(cfg, inst), `${inst}/Melange.log`);
    put(G.netLog(cfg, inst), `${inst}/${path.posix.basename(G.netLog(cfg, inst) || "Net.log")}`);
    if (info?.sessionDir) for (const n of G.eventFiles(info.sessionDir)) put(`${info.sessionDir}/${n}`, `${inst}/${n}`);
    put(`${run}/${inst}/Melange.ini.before`, `${inst}/ini.before`);
    put(`${instDir(cfg, inst)}/Melange.ini`, `${inst}/ini.after`);
    try {
      const txt = fs.readFileSync(G.melangeLog(cfg, inst), "utf8").split("\n").filter((l) => /wormsign\.peers|\[wormsign\]/.test(l)).join("\n");
      if (txt) { const r = redactText(txt); fs.writeFileSync(`${run}/${inst}/wormsign.peers.txt`, r.text); copied.push(`${inst}/wormsign.peers.txt`); }
    } catch { /* no log */ }
  }
  amendManifest(cfg, runId, (m) => { m.redactions = [...(m.redactions || []).filter((x) => !redactions.some((y) => y.file === x.file)), ...redactions]; });
  return { copied, redactions };
}

// ---------------------------------------------------------------- verdict
const listDir = (d, re) => { try { return fs.readdirSync(d).filter((n) => re.test(n)).sort(); } catch { return []; } };

/** Reads, merges and writes verdict.json. checks: [{name, pass, detail}]. pass = every check passes (and at least one). */
export function writeVerdict(cfg, runId, { scenario, checks = [], desync, saveTouched, finish = false } = {}) {
  const run = runDir(cfg, runId);
  const f = `${run}/verdict.json`;
  const prev = readJson(f);
  const v = prev && prev !== "bad" ? prev : { version: 1, runId, scenario: scenario || "unnamed", pass: false, checks: [], videos: [], shots: [] };
  if (scenario) v.scenario = scenario;
  for (const c of checks) {
    const i = v.checks.findIndex((x) => x.name === c.name);
    const rec = { name: c.name, pass: !!c.pass, ...(c.detail !== undefined && c.detail !== null ? { detail: String(c.detail) } : {}) };
    if (i >= 0) v.checks[i] = rec; else v.checks.push(rec);
  }
  if (desync !== undefined) v.desync = desync;
  if (saveTouched !== undefined) v.saveTouched = !!saveTouched;
  // The run of an ended lease: the watchdog's end (which guard fired) and the guardian's findings join the verdict.
  // A touched save or a changed Documents listing fails the run (validation.md 4.7).
  const e = readJson(`${dirs(cfg).ended}/${runId}.json`);
  if (e && e !== "bad") {
    v.end = {
      reason: e.endReason ?? null, guard: e.guardFired?.guard ?? null, killedAt: e.killedAt ?? null,
      ...(e.guardFired ? { guardFired: e.guardFired } : {}), failed: !!e.failed, failures: e.failures || [],
    };
    if (e.saveTouched && saveTouched === undefined) v.saveTouched = true;
  }
  v.shots = listDir(`${run}/shots`, /\.(png|jpg)$/i).map((n) => `shots/${n}`);
  v.videos = listDir(`${run}/video`, /\.mp4$/i).map((n) => `video/${n}`);
  v.audio = listDir(`${run}/video`, /\.wav$/i).map((n) => `video/${n}`);
  v.pass = v.checks.length > 0 && v.checks.every((c) => c.pass) && v.saveTouched !== true && v.end?.failed !== true;
  if (finish) v.finishedAt = new Date().toISOString();
  fs.mkdirSync(run, { recursive: true });
  fs.writeFileSync(f, JSON.stringify(v, null, 1));
  return { file: f, verdict: v, errors: validate(v, verdictSchema()) };
}

/** Parses "--check" values: `name=pass|fail[:detail]` (also `ok`/`true`/`1`). */
export function parseCheck(s) {
  const m = /^([^=]+)=(pass|ok|true|1|fail|false|0)(?::(.*))?$/is.exec(String(s));
  if (!m) throw new Error(`--check must look like name=pass|fail[:detail], got "${s}"`);
  return { name: m[1].trim(), pass: /^(pass|ok|true|1)$/i.test(m[2]), detail: m[3] };
}

/** A run folder's own check: files named in the verdict exist, no secret pattern left in a text file. Returns [] when clean. */
export function auditRun(cfg, runId) {
  const run = runDir(cfg, runId), problems = [];
  const v = readJson(`${run}/verdict.json`), m = readJson(`${run}/manifest.json`);
  if (v && v !== "bad") {
    for (const f of [...(v.shots || []), ...(v.videos || []), ...(v.audio || [])]) if (!fs.existsSync(`${run}/${f}`)) problems.push(`verdict names ${f}, which is not in the run folder`);
    for (const e of validate(v, verdictSchema())) problems.push(`verdict: ${e}`);
  } else problems.push("no verdict.json");
  if (m && m !== "bad") for (const e of validate(m, manifestSchema())) problems.push(`manifest: ${e}`);
  else problems.push("no manifest.json");
  const walk = (d) => { for (const n of fs.readdirSync(d)) { const p = `${d}/${n}`; if (fs.statSync(p).isDirectory()) walk(p); else if (TEXT_EXT.test(n) && !/^(manifest|verdict)\.json$/.test(n) && redactText(fs.readFileSync(p, "utf8")).hits.length) problems.push(`secret pattern in ${p.slice(run.length + 1)}`); } };
  try { walk(run); } catch { /* none */ }
  return problems;
}

// ---------------------------------------------------------------- CLI (called by pt.mjs)
/**
 * grab | video | audio | manifest | collect | verdict. Returns the JSON object to print and an exit code via {ok}.
 * a = the parsed flags (see pt.mjs parse).
 */
export async function command(cmd, a, cfg, timeoutSec, sys = realSys) {
  const rid = a["run-id"];
  if (cmd === "verdict") {
    const l = findLease(cfg, { id: a.lease || a.id, inst: a.inst }, sys);
    const runId = safe(rid || l?.id || a.lease || a.id || a.run || ""); // an ended lease is no longer found: its id still names the run folder
    if (!runId) return { ok: false, error: "usage: pt verdict --lease <id>|--run-id <id> [--scenario name] --check name=pass|fail[:detail] ... [--finish]" };
    const checks = (a.check || []).map(parseCheck);
    const r = writeVerdict(cfg, runId, { scenario: a.scenario, checks, finish: !!a.finish, ...(a["save-touched"] ? { saveTouched: a["save-touched"] === "true" } : {}) });
    const problems = a.finish ? auditRun(cfg, runId) : [];
    return { ok: r.errors.length === 0 && (!a.finish || problems.length === 0), runId, file: r.file, pass: r.verdict.pass, checks: r.verdict.checks, shots: r.verdict.shots, videos: r.verdict.videos, audio: r.verdict.audio, errors: r.errors, problems };
  }
  if (cmd === "manifest" || cmd === "collect") {
    const l = findLease(cfg, { id: a.lease || a.id, inst: a.inst }, sys) || (a.lease || a.id ? readJson(`${dirs(cfg).ended}/${a.lease || a.id}.json`) : null);
    if (!l || l === "bad") return { ok: false, error: "no such lease (live or ended)" };
    const runId = safe(rid || l.id);
    fs.mkdirSync(runDir(cfg, runId), { recursive: true });
    const out = {};
    const w = writeManifest(cfg, l, { runId, scenario: a.scenario, worktrees: a.worktree ? [].concat(a.worktree) : [], endReason: a["end-reason"] });
    out.manifest = { file: w.file, errors: w.errors };
    if (cmd === "collect") out.collect = collect(cfg, l, runId);
    return { ok: w.errors.length === 0, runId, ...out };
  }
  // grab, video, audio: one launched instance
  const t = resolveRun(cfg, { lease: a.lease || a.id, inst: a.inst, runId: rid }, sys);
  if (!t.info) return { ok: false, error: `${t.inst} has not been launched under ${t.lease.id}` };
  if (!a.label) return { ok: false, error: `usage: pt ${cmd} --inst X --label name ${cmd === "grab" ? "[--via mtgrab|docshot|render] [--clean] [--width 1280] [--require-play]" : "--seconds N [--start-on <log regex>] [--then <testcmd line> [--then-after-ms N]]"}` };
  if (cmd === "grab") {
    const r = await grab(cfg, { inst: t.inst, info: t.info, runId: t.runId, label: a.label, via: a.via || "mtgrab", clean: !!a.clean, width: a.width ? Number(a.width) : 1280, requirePlay: !!a["require-play"] }, sys);
    return { ...r, runId: t.runId, inst: t.inst };
  }
  const seconds = Number(a.seconds ?? 10);
  if (!(seconds > 0 && seconds <= 300)) return { ok: false, error: "--seconds must be 1..300" };
  const startOn = a["start-on"] ? new RegExp(a["start-on"]) : undefined;
  if (cmd === "video") {
    const onStarted = a.then ? async () => { await G.runSequence(cfg, t.inst, t.info, a.then.split(";").map((s) => s.trim()).filter(Boolean), { waitSec: 30, wait: false }); } : undefined;
    const r = await video(cfg, { inst: t.inst, info: t.info, runId: t.runId, label: a.label, seconds, startOn, onStarted, startedAfterMs: Number(a["then-after-ms"] ?? 1500), fps: a.fps ? Number(a.fps) : 30, width: a.width ? Number(a.width) : 0, startOnTimeoutSec: Math.min(Number(a["start-timeout"] ?? 120), timeoutSec - seconds - 20) }, sys);
    if (r.ok && a.stats) r.stats = videoStats(findFfmpeg(cfg), r.file);
    return { ...r, runId: t.runId, inst: t.inst };
  }
  if (cmd === "audio") {
    const onStarted = a.then ? async () => { await sleep(Number(a["then-after-ms"] ?? 500)); await G.runSequence(cfg, t.inst, t.info, a.then.split(";").map((s) => s.trim()).filter(Boolean), { waitSec: 30, wait: false }); } : undefined;
    const r = await audio(cfg, { inst: t.inst, info: t.info, runId: t.runId, label: a.label, seconds, startOn, threshold: a.threshold ? Number(a.threshold) : 0.01, onStarted, startOnTimeoutSec: Math.min(Number(a["start-timeout"] ?? 120), timeoutSec - seconds - 20) }, sys);
    return { ...r, runId: t.runId, inst: t.inst, peakSecond: peakSecond(r) };
  }
  return { ok: false, error: `unknown evidence command ${cmd}` };
}
