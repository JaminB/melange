#!/usr/bin/env node
// choam-terminal (gt-ch-1): the CHOAM market terminal in the real game, local on W (validation.md 6.7, choam.md 13).
//
//   node choam-terminal.mjs online  [opts]   menu: every HELP mnemonic (12 typed with keys), a hot reload, then the
//                                             network lobby: every mnemonic again (10 typed), then 4 panels for 5 min
//                                             (lua.stats, render timing, wum.net.stats, the mod's memory)
//   node choam-terminal.mjs offline [opts]   a cold start with [NetFeeds] Enabled=0: every mnemonic shows a message
//   node choam-terminal.mjs match   [opts]   a local match with CPU teams: the terminal open on the CPU's turns (real keys
//                                             typed, worm positions unchanged), collapsed on mine (WASD walks), HOUSE after
//                                             a real bazooka hit; hard kill at 5:00
//   node choam-terminal.mjs brand   [opts]   git grep for the two forbidden marks over the plugin, its store.json,
//                                             README and CHANGELOG, plus the user-facing "Worms" name in the mod strings
//   options: --inst W  --build <dist-va-*>  --choam <melange-plugins worktree>  --out <evidence dir>  --tag <t>
//            --route versus4|quick1 (match: the 1 human + 3 CPU Versus route, or Quick Game 1 Player)  --minutes <lease>
//
// Each in-game phase takes its own lease (one cold start each), deploys, plays, writes <out>/<phase>-<tag>.json and the
// run's verdict, and always releases. Only pt commands drive the game, plus bin/keyin.exe (native/keyin.cs) for
// keyboard input into the focused mod: automation keys feed DirectInput and never reach a mod's text box (MASTER 14).
// Route used for typing: posted WM_KEYDOWN/WM_CHAR/WM_KEYUP to the game window (Melange's window procedure routes them
// to the focused mod) in the menu and lobby; real keybd_event keys in the match leak check (DirectInput sees those too).
//
// Test instrumentation, never committed to the plugin: the deployed CHOAM is a copy whose client/init.lua ends with
// `CHOAM._ns = {...}` so the scenario can record the text each panel draws (SKIN.text) and judge "real data or a
// clear source message" per function. The recorder is removed before the performance samples.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url)).split("\\").join("/");
const PT = `${HERE}/../pt.mjs`;
const NODE = process.execPath;
const argv = process.argv.slice(2);
const PHASE = argv[0];
const opt = (k, d) => { const i = argv.indexOf(`--${k}`); return i >= 0 ? argv[i + 1] : d; };
let INST = opt("inst", "W").toUpperCase(); // --inst solo: the first free solo instance (W first), pt lease --solo
const BUILD = opt("build", "C:/Users/Jamin/Desktop/melange-wt-018/dist-va-smoke");
const CHOAM_WT = opt("choam", "C:/Users/Jamin/Desktop/melange-plugins-choam");
const PROBE = opt("probe", "C:/Users/Jamin/Desktop/melange-private/testmods/va-probe");
const TAG = opt("tag", new Date().toISOString().replace(/[-:T]/g, "").slice(4, 12));
const TESTENV = "C:/Users/Jamin/Desktop/WUMFix/testenv";
const OUT = opt("out", `${TESTENV}/.va/scenarios/choam-terminal`).split("\\").join("/");
const ROUTE = opt("route", "versus4");
const AGENT = opt("agent", "gt-ch-1");
fs.mkdirSync(OUT, { recursive: true });

const LOG = `${OUT}/${PHASE}-${TAG}.log`;
const log = (...m) => { const l = `${new Date().toISOString().slice(11, 19)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`; console.log(l); fs.appendFileSync(LOG, l + "\n"); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// ---------------------------------------------------------------- pt
function ptRaw(args, timeoutSec = 300) {
  return new Promise((resolve) => {
    const child = spawn(NODE, [PT, ...args, "--timeout", String(Math.min(timeoutSec, 540))], { windowsHide: true });
    let so = "", se = "";
    child.stdout.on("data", (d) => { so += d; });
    child.stderr.on("data", (d) => { se += d; });
    const kill = setTimeout(() => { try { child.kill(); } catch { /* gone */ } }, (Math.min(timeoutSec, 540) + 20) * 1000);
    child.on("close", () => {
      clearTimeout(kill);
      const last = so.trim().split("\n").pop();
      try { resolve(JSON.parse(last)); } catch { resolve({ ok: false, raw: (so + se).slice(-600) }); }
    });
  });
}
let LEASE = null;
const pt = (cmd, args = [], t) => ptRaw([cmd, ...(LEASE ? ["--lease", LEASE] : []), ...args], t);
const ptI = (cmd, args = [], t) => pt(cmd, ["--inst", INST, ...args], t);

async function lua(code, { mod = "choam", tries = 2 } = {}) {
  for (let i = 0; i < tries; i++) {
    const r = await ptI("lua", ["--mod", mod, code], 60);
    if (r.ok) return r.value;
    if (i === tries - 1) return { error: r.error || r.text || r.raw || "lua failed" };
    await sleep(800);
  }
}
const luaJ = async (code) => { const v = await lua(`return wum.json.encode((function() ${code} end)())`); if (typeof v === "string") { try { return JSON.parse(v); } catch { return v; } } return v; };
const verb = (v, t = 60) => ptI("verb", [v], t);
const keys = (seq, t = 60) => ptI("keys", ["--seq", seq], t);
const state = () => luaJ("return CHOAM.state()");
async function grab(label, via = "docshot") { const r = await ptI("grab", ["--label", label, "--via", via], 60); return r.ok ? r.file : null; }

// ---------------------------------------------------------------- keyboard into the focused mod (bin/keyin.exe)
let HWND = null;
function keyinExe() {
  const exe = `${HERE}/bin/keyin.exe`, src = `${HERE}/native/keyin.cs`;
  if (fs.existsSync(exe) && fs.statSync(exe).mtimeMs >= fs.statSync(src).mtimeMs) return exe;
  fs.mkdirSync(`${HERE}/bin`, { recursive: true });
  const csc = `${(process.env.WINDIR || "C:/Windows").split("\\").join("/")}/Microsoft.NET/Framework64/v4.0.30319/csc.exe`;
  const bs = (p) => p.split("/").join("\\");
  const r = spawnSync(csc, ["/nologo", "/platform:x64", "/optimize", `/out:${bs(exe)}`, bs(src)], { encoding: "utf8", windowsHide: true });
  if (r.status !== 0) throw new Error(`csc: ${r.stdout}${r.stderr}`.slice(0, 400));
  return exe;
}
function keyin(mode, what, arg) {
  const r = spawnSync(keyinExe(), [String(HWND), mode, what, ...(arg !== undefined ? [arg] : [])], { encoding: "utf8", windowsHide: true, timeout: 30000 });
  try { return JSON.parse(r.stdout.trim().split("\n").pop()); } catch { return { ok: false, raw: r.stdout + r.stderr }; }
}

// ---------------------------------------------------------------- the deployed copy (test hook appended)
function testCopy() {
  const src = `${CHOAM_WT}/plugins/choam/mod`;
  const dst = `${OUT}/mod-test-${TAG}/choam`;
  fs.rmSync(dst, { recursive: true, force: true });
  fs.cpSync(src, dst, { recursive: true });
  fs.appendFileSync(`${dst}/client/init.lua`, "\n-- gt-ch-1 test hook (scenario copy only, never committed)\nCHOAM._ns = {SKIN = SKIN, SHELL = SHELL, NET = NET, MODEL = MODEL, W = W, LAYOUT = LAYOUT}\n");
  return dst;
}

// ---------------------------------------------------------------- the text recorder: what a panel's body drew
const REC_INSTALL = `local S = CHOAM._ns and CHOAM._ns.SKIN
if not S then return 'no test hook' end
if CHOAM._rec then return 'ok' end
local R = {orig = S.text, on = false, seen = {}, items = {}}
CHOAM._rec = R
S.text = function(x, y, t, ...)
  if R.on then local s = tostring(t) if not R.seen[s] and #R.items < 1500 then R.seen[s] = true R.items[#R.items + 1] = {x, y, s} end end
  return R.orig(x, y, t, ...)
end
return 'ok'`;
const REC_REMOVE = "local R = CHOAM._rec if R and CHOAM._ns then CHOAM._ns.SKIN.text = R.orig end CHOAM._rec = nil return 'removed'";
const REC_START = "local R = CHOAM._rec if not R then return 'none' end R.seen = {} R.items = {} R.on = true return 'on'";
const REC_READ = (i) => `local R = CHOAM._rec if not R then return {err = 'no recorder'} end
R.on = false
local function rc(id) local s = CHOAM.rect(id) if not s then return nil end local a, b, c, d = s:match('([%-%d]+),([%-%d]+),([%-%d]+),([%-%d]+)') return tonumber(a), tonumber(b), tonumber(c), tonumber(d) end
local x0, y0, x1, y1 = rc('panel.${i}')
local _, _, _, cy = rc('pcmd.${i}')
if not x0 then return {err = 'no panel rect'} end
local top = cy or y0
local out = {}
for _, it in ipairs(R.items) do if it[1] >= x0 - 2 and it[1] <= x1 and it[2] >= top - 2 and it[2] <= y1 then out[#out + 1] = it[3] end end
return {texts = out, rect = {x0, y0, x1, y1}, top = top}`;

const MSG = /shows a match|Start a game|set up|SRC <GO>|SRC|contact|needs|not allowed|allow|turned off|\boff\b|disabled|offline|no free source|cool|unavailable|no data|not available|in a match|only during|outside|key\b|consent|blocked|error|failed|limit|rate|delayed|no source|enable|network/i;
const LOADING = /loading|fetching|waiting|connecting|requesting/i;
const NUM = /[-+]?\d[\d,]*\.\d+%?|\b\d{1,3}(?:,\d{3})+\b/g;
const FOOTER = /^Information only\. Delayed public data\. Not investment advice\.$/;
function judge(fn, texts0) {
  if (!Array.isArray(texts0)) texts0 = texts0 && typeof texts0 === "object" ? Object.values(texts0) : [];
  const texts = texts0.filter((t) => !FOOTER.test(t.trim())); // the footer every panel draws is not a source message
  const all = texts.join(" | ");
  const nums = (all.match(NUM) || []).length;
  const msgs = texts.filter((t) => MSG.test(t));
  const loading = texts.filter((t) => LOADING.test(t));
  let kind = "unclear";
  if (fn === "HELP" && texts.length >= 8) kind = "content";
  else if (nums >= 3) kind = "data";
  else if (loading.length && texts.length <= 3) kind = "loading";
  else if (msgs.length) kind = "message";
  else if (texts.length >= 6) kind = "content";
  else if (texts.length === 0) kind = "empty";
  return { kind, nums, msgs: msgs.slice(0, 4), loading: loading.slice(0, 2), n: texts.length, sample: texts.slice(0, 12), texts: texts.slice(0, 80) };
}

// The HELP list (45_cmd.lua def order) with each sample command; `typed` ones go in through the keyboard.
const FUNCS = [
  ["HELP", "HELP", true], ["W", "W", true], ["DES", "NVDA US Equity DES"], ["GP", "NVDA US Equity GP 1Y CANDLE"],
  ["GIP", "NVDA US Equity GIP 5"], ["GPO", "NVDA US Equity GPO 6M"], ["GPC", "NVDA US Equity GPC 6M"],
  ["HP", "NVDA US Equity HP W"], ["COMP", "NVDA US Equity COMP AMD INTC 1Y"], ["FA", "NVDA US Equity FA Q"],
  ["CF", "NVDA US Equity CF 10-K"], ["N", "NVDA US Equity N"], ["CN", "NVDA US Equity CN"], ["TOP", "TOP", true],
  ["WEI", "WEI", true], ["ECO", "ECO", true], ["FXC", "FXC", true], ["FX", "EURUSD Curncy FX"], ["GC", "GC", true],
  ["MMKT", "MMKT", true], ["CMDTY", "CMDTY", true], ["CRYPTO", "CRYPTO", true], ["MOST", "MOST", true],
  ["PEER", "NVDA US Equity PEER"], ["RV", "NVDA US Equity RV"], ["IMAP", "IMAP", true], ["HOUSE", "HOUSE", true],
  ["SRC", "SRC", true],
];

async function faults() {
  const r = await verb("lua.stats");
  const line = (r.lines || []).filter((l) => /\[sandbox\] lua\.stats/.test(l)).pop() || "";
  const g = (k) => { const m = line.match(new RegExp(`${k}=([\\d.]+)`)); return m ? Number(m[1]) : null; };
  return { faults: g("faults"), disabled: g("disabled"), ms: g("ms"), bytes: g("bytes"), line: line.slice(-160) };
}
async function perModStats() {
  const mk = await ptI("logs", ["--mark"]);
  const s = await faults();
  const r = await ptI("logs", ["--since", mk.mark, "--cat", "sandbox", "--grep", "perMod"]);
  const rec = (r.records || []).pop();
  const d = rec ? (rec.data || rec) : null;
  const choam = d && Array.isArray(d.perMod) ? d.perMod.find((m) => m.id === "choam") : null;
  return { ...s, msLastFrame: d?.msLastFrame ?? s.ms, choamBytes: choam?.bytes ?? null, choamInstr: choam?.instructions ?? null, choamFaults: choam?.faults ?? null };
}

async function leaveDemo({ reopen = true } = {}) {
  const st = await luaJ("return {m = wum.game.inMatch(), a = (wum.game.ui() or {}).attract}");
  if (st && st.m && !(PHASE === "match")) {
    log("attract demo: leaving it");
    await lua("return tostring(CHOAM.close())");
    await keys("key ESCAPE;wait 2500");
    if (reopen) await lua("return tostring(CHOAM.open())");
    await sleep(800);
    return true;
  }
  return false;
}

// net-boot fails at boot-team while the attract demo plays (memory: harness notes): leave the demo first, and once
// more and retry should the demo have started meanwhile.
async function netBoot() {
  for (let attempt = 1; ; attempt++) {
    await leaveDemo({ reopen: false });
    const nb = await ptI("flow", ["net-boot", "--slot", "A"], 300);
    if (nb.ok || attempt >= 2) return nb;
    log("net-boot failed at", nb.failedStep || nb.error || "?", "- leaving the demo and retrying");
    await keys("key ESCAPE;wait 1500;key ESCAPE;wait 1500");
  }
}

// One function into panel 1 (split 1): typed with keys, or CHOAM.exec. Waits for data or a settled message.
async function runFn([fn, cmd, typed], { scene, allowTyped = true, waitSec = 20, ap = 1 } = {}) {
  await leaveDemo();
  let route = "exec", typedOk = null, execText = null, typedLine = null;
  const typedLines = [];
  if (typed && allowTyped) {
    route = "keys";
    // The menu's attract demo restarts about every 35 s; keys typed while its scene loads are lost (the line comes out
    // empty or short), so a failed attempt is retried once after leaving the demo. Every attempt's line is kept for the
    // demo-key check.
    for (let attempt = 1; attempt <= 2 && !typedOk; attempt++) {
      if (attempt > 1) { await sleep(2500); await leaveDemo(); await lua("return tostring(CHOAM.open())"); await sleep(500); }
      const st0 = await state();
      if (st0?.view !== "open" || !st0?.focus) await lua("return tostring(CHOAM.open())");
      const pre = st0?.panels?.[(st0.active || 1) - 1]?.line ?? "";
      if (attempt > 1 && pre) { typedLines.push(pre); keyin("post", "key", "ESCAPE"); await sleep(300); }   // a lost attempt's line
      const a = keyin("post", "text", cmd);
      await sleep(300);
      const mid = await state();
      const b = keyin("post", "key", "RETURN");
      await sleep(900);
      const st = await state();
      const p = st?.panels?.[(st.active || 1) - 1];
      typedLine = mid?.panels?.[(mid.active || 1) - 1]?.line ?? null;
      typedLines.push(typedLine);
      typedOk = !!(a.ok && b.ok && p && p.fn === fn && (typedLine || "").toUpperCase().includes(cmd.toUpperCase()));
      log(`  typed ${cmd}${attempt > 1 ? " (retry)" : ""}: posted=${a.ok}/${b.ok} line=[${mid?.panels?.[ap - 1]?.line}] -> fn=${p?.fn} ok=${typedOk}`);
    }
    if (!typedOk) { route = "exec(after typing failed)"; execText = await lua(`return tostring(CHOAM.exec(${JSON.stringify(cmd)}, ${ap}))`); }
  } else execText = await lua(`return tostring(CHOAM.exec(${JSON.stringify(cmd)}, ${ap}))`);
  const t0 = Date.now();
  let j = null, texts = [];
  while (Date.now() - t0 < waitSec * 1000) {
    await lua(REC_START);
    await sleep(700);
    const r = await luaJ(REC_READ(ap));
    texts = (r && r.texts) || [];
    j = judge(fn, texts);
    const el = (Date.now() - t0) / 1000;
    if (j.kind === "data" || j.kind === "content") break;
    if (j.kind === "message" && el >= 8) break;
    await sleep(1500);
  }
  const st = await state();
  const p = st?.panels?.[ap - 1];
  const shot = await grab(`${scene}-${fn}`);
  log(`  ${scene} ${fn.padEnd(6)} via=${route} kind=${j.kind} nums=${j.nums} msgs=${JSON.stringify(j.msgs)} fn=${p?.fn} err=${p?.err ?? ""} t=${((Date.now() - t0) / 1000).toFixed(0)}s`);
  return { fn, cmd, scene, route, typedOk, typedLine, typedLines, execText, panelFn: p?.fn, err: p?.err ?? null, ...j, shot: shot ? path.basename(shot) : null };
}

const SLOW_FNS = new Set(["N", "CN"]);

async function runAll(scene, { typedMax = 99 } = {}) {
  await lua(REC_INSTALL);
  await lua("return tostring(CHOAM.open())");
  await lua("return tostring(CHOAM.split(1))");
  await sleep(500);
  const ap = (await state())?.active || 1;
  const res = [];
  let typed = 0;
  for (const f of FUNCS) {
    const allowTyped = f[2] && typed < typedMax;
    // GDELT answers this box in about 21 s (a timed-out fetch, then the stale cache): the news functions get longer
    const r = await runFn(f, { scene, allowTyped, ap, waitSec: SLOW_FNS.has(f[0]) ? 45 : 20 });
    if (r.typedOk) typed++;
    res.push(r);
  }
  const fl = await faults();
  log(`${scene}: ${res.length} functions, typed ok ${typed}, faults ${fl.faults}`);
  return { scene, results: res, typed, faults: fl };
}

// ---------------------------------------------------------------- lease / deploy / launch / release
async function begin(purpose, { ini = [], minutes = 30 } = {}) {
  // --attach <lease>: use a lease this agent already holds, whose game is launched and booted (deployed by this script
  // or by hand with the same pt deploy line); nothing is deployed or launched again
  if (opt("attach")) {
    const st = await ptRaw(["status"], 60);
    LEASE = opt("attach");
    const l = (st.leases || []).find((x) => x.id === LEASE) || {};
    INST = l.inst || (l.insts || [])[0] || INST;
    HWND = l.launch?.[INST]?.hwnd;
    log("attached to", LEASE, INST, "hwnd", HWND);
    if (!HWND) throw new Error("attach: no launched game in that lease");
    return { lease: LEASE, attached: true };
  }
  const t0 = Date.now();
  let l = null;
  while (Date.now() - t0 < 35 * 60 * 1000) {
    l = await ptRaw(["lease", ...(INST === "SOLO" ? ["--solo"] : ["--inst", INST]), "--guards", "on,matchStarted,freezeSec=90", "--max-minutes", String(opt("minutes", minutes)), "--agent", AGENT, "--purpose", purpose, "--wait", "55"], 70);
    if (l.ok) break;
    log("lease busy:", (l.reasons || [l.error]).join("; ").slice(0, 160));
  }
  if (!l?.ok) throw new Error("no lease");
  LEASE = l.lease.id;
  INST = l.lease.inst || l.lease.insts[0];
  log("lease", LEASE, "deadline", l.lease.deadline);
  const mod = testCopy();
  const d = await pt("deploy", ["--build", BUILD, "--profile", "solo", "--mods", `choam=${mod},va-probe=${PROBE}`, "--only", "choam,va-probe",
    "--ini", "Wormsign.Record=0", "--ini", "Rules.Dir=Melange/rules-gt-ch-1", "--ini", "NetFeeds.Allow.yahoo-chart=1", ...ini.flatMap((x) => ["--ini", x])], 200);
  log("deploy", d.ok, d.error || "");
  if (!d.ok) throw new Error(`deploy: ${d.error}`);
  const g = await ptI("launch", ["--size", "1920x1080"], 240);
  log("launch", g.ok, g.pid, g.hwnd, g.error || "");
  if (!g.ok) throw new Error(`launch: ${g.error}`);
  HWND = g.hwnd;
  const b = await ptI("flow", ["boot"], 300);
  log("boot", b.ok, b.scene, b.error || "");
  if (!b.ok) throw new Error(`boot: ${b.error || b.failedStep}`);
  return { lease: LEASE, pid: g.pid, hwnd: g.hwnd };
}
async function end(scenario, checks) {
  if (!LEASE) return null;
  await pt("collect", ["--scenario", scenario, "--worktree", CHOAM_WT, "--worktree", path.resolve(HERE, "../../..")], 120);
  const rel = await ptRaw(["release", "--id", LEASE], 200);
  log("release", rel.ok, rel.endReason || rel.error || "");
  const args = ["verdict", "--lease", LEASE, "--scenario", scenario, "--finish"];
  for (const c of checks) args.push("--check", `${c.name}=${c.pass ? "pass" : "fail"}:${String(c.detail).replace(/\s+/g, " ").slice(0, 300)}`);
  const v = await ptRaw(args, 60);
  log("verdict", v.pass, (v.problems || []).join("; "));
  const id = LEASE; LEASE = null;
  return { lease: id, release: rel, verdict: v };
}

const okKind = (r) => ["data", "message", "content"].includes(r.kind) && !r.err;

// ---------------------------------------------------------------- phases
async function phaseOnline() {
  const out = { phase: "online", tag: TAG };
  const checks = [];
  try {
    out.run = await begin("gt-ch-1 online: CHOAM every mnemonic in menu + lobby, hot reload, 4 panels 5 min");
    out.consent = (await verb("netfeed.consent choam allow")).ok;
    out.debug = await lua("wum.config.set('debug', true) return tostring(wum.config.get('debug'))");
    out.netAvail = await luaJ("local ok, why = wum.net.available() return {ok = ok, why = why}");
    log("consent", out.consent, "debug", out.debug, "net", out.netAvail);
    await sleep(4000);
    // menu
    out.menu = await runAll("menu", { typedMax: 12 });
    // hot reload: rewrite the deployed init.lua with the same bytes (file time changes, the mod reloads)
    const f = `${TESTENV}/${INST}/Mods/choam/client/init.lua`;
    const mk = await ptI("logs", ["--mark"]);
    fs.writeFileSync(f, fs.readFileSync(f));
    await sleep(6000);
    // the sandbox records the reload in the session's events.jsonl: {cat: "sandbox", msg: "reloaded", data: {mod}}
    const rl = await ptI("logs", ["--since", mk.mark, "--cat", "sandbox", "--grep", "reloaded"]);
    const relLines = (rl.records || []).filter((r) => r.msg === "reloaded" && r.data?.mod === "choam").map((r) => `${r.wall} reloaded ${r.data.detail}`);
    await lua("wum.config.set('debug', true) return 'ok'");
    const after = await state();
    await lua(REC_INSTALL);
    await lua("return tostring(CHOAM.open())");
    const wAfter = await runFn(["W", "W"], { scene: "reload", ap: (await state())?.active || 1 });
    const fr = await faults();
    out.reload = { lines: relLines, stateAfter: after, w: wAfter, faults: fr };
    log("reload", relLines, "view", after?.view, "W", wAfter.kind, "faults", fr.faults);
    checks.push({ name: "hot-reload", pass: relLines.length > 0 && okKind(wAfter) && fr.faults === 0, detail: `${relLines.join(" / ")}; W after: ${wAfter.kind}` });
    // lobby: Network Game > team 1 > Create Match (LocalNet on W, no peer)
    await leaveDemo();
    await lua("return tostring(CHOAM.close())");
    await lua(REC_REMOVE);
    await sleep(1500);
    const nb = await netBoot();
    log("net-boot", nb.ok, nb.error || nb.failedStep || "");
    const nh = nb.ok ? await ptI("flow", ["net-host"], 300) : { ok: false };
    log("net-host", nh.ok, nh.error || nh.failedStep || "");
    const sc = await luaJ("return {online = wum.game.online(), scene = wum.game.scene()}");
    out.lobbyScene = sc;
    log("lobby scene", sc);
    if (nh.ok) {
      await lua("wum.config.set('debug', true) return 'ok'");
      out.lobby = await runAll("lobby", { typedMax: 10 });
      out.perf = await perf("lobby");
    }
    // checks
    const all = [...(out.menu?.results || []), ...(out.lobby?.results || [])];
    const bad = all.filter((r) => !okKind(r));
    checks.push({ name: "every-function", pass: !!out.lobby && bad.length === 0, detail: bad.length ? bad.map((r) => `${r.scene}:${r.fn}=${r.kind}${r.err ? "(" + r.err + ")" : ""}`).join(",") : `${all.length} runs: data ${all.filter((r) => r.kind === "data").length}, message ${all.filter((r) => r.kind === "message").length}` });
    const typed = (out.menu?.typed || 0) + (out.lobby?.typed || 0);
    checks.push({ name: "typed-with-keys", pass: typed >= 10, detail: `menu ${out.menu?.typed}, lobby ${out.lobby?.typed} (posted WM_KEYDOWN/WM_KEYUP, keyin.exe)` });
    // the attract demo's own control keys must not pile up in the command line (fx-ch 386559d, 1ca5fbc): every typed
    // line holds exactly what was typed
    // line holds only what was typed. A line that is empty or short (keys lost while the demo's scene loaded, then
    // retried) holds no stray key and is listed apart; any character the command does not have, or a line longer than
    // it, is a leak.
    const typedRuns = all.filter((r) => r.route !== "exec");
    const lines = typedRuns.flatMap((r) => (r.typedLines && r.typedLines.length ? r.typedLines : [r.typedLine]).map((l) => ({ r, l: String(l ?? "").trim() })));
    const leaks = lines.filter(({ r, l }) => l.length > r.cmd.length || [...l.toUpperCase()].some((ch) => !r.cmd.toUpperCase().includes(ch)));
    const lost = lines.filter(({ r, l }) => !leaks.some((x) => x.l === l && x.r === r) && l.toUpperCase() !== r.cmd.toUpperCase());
    checks.push({ name: "no-demo-keys-in-line", pass: typedRuns.length > 0 && leaks.length === 0, detail: (leaks.length ? "leaked: " + leaks.map(({ r, l }) => `${r.scene}:${r.fn}=[${l}]`).join(", ") : `${lines.length} typed lines held no stray key`) + (lost.length ? `; keys lost (retried): ${lost.map(({ r, l }) => `${r.scene}:${r.fn}=[${l}]`).join(", ")}` : "") });
    const fz = [out.menu?.faults?.faults, out.reload?.faults?.faults, out.lobby?.faults?.faults, out.perf?.end?.faults];
    checks.push({ name: "lua-faults", pass: fz.every((x) => x === 0), detail: `menu/reload/lobby/perf faults ${fz.join("/")}` });
    if (out.perf) for (const c of out.perf.checks) checks.push(c);
  } catch (e) {
    out.error = String(e.stack || e);
    log("ERROR", out.error);
    checks.push({ name: "phase-ran", pass: false, detail: String(e.message || e) });
  } finally {
    out.end = await end("choam-terminal-online", checks);
    out.checks = checks;
    fs.writeFileSync(`${OUT}/online-${TAG}.json`, JSON.stringify(out, null, 1));
  }
}

// 4 panels (GP candle 1Y, W, WEI, N) for 5 minutes against a closed baseline in the same scene.
async function perf(scene, { seconds = 300, every = 20 } = {}) {
  await lua(REC_REMOVE); // the text recorder wraps SKIN.text: never measured with it
  const P = { scene, closed: [], open: [], closedAfter: [] };
  const sample = async (arr) => {
    const s = await perModStats();
    const t = await luaJ("return wum.render.timing()");
    const n = await luaJ("return wum.net.stats()");
    const row = { at: Date.now(), ms: s.msLastFrame, faults: s.faults, bytes: s.choamBytes, instr: s.choamInstr, gpu: t?.gpuMs || null, fps: t?.fps, busyP50: t?.busyMsP50, net: n ? { requests: n.requests, hits: n.hits, bytes: n.bytes, inFlight: n.inFlight } : null };
    arr.push(row);
    return row;
  };
  await lua("return tostring(CHOAM.close())");
  await sleep(4000);
  for (let i = 0; i < 5; i++) { await sample(P.closed); await sleep(3000); }
  await lua("return tostring(CHOAM.open())");
  await lua("return tostring(CHOAM.split(4))");
  const cmds = ["NVDA US Equity GP 1Y CANDLE", "W", "WEI", "NVDA US Equity N"];
  for (let i = 0; i < 4; i++) await lua(`return tostring(CHOAM.exec(${JSON.stringify(cmds[i])}, ${i + 1}))`);
  await sleep(15000); // first fetches land
  await grab(`${scene}-perf-4panels-start`);
  await lua("return tostring(CHOAM.debugPerf(true))");
  const t0 = Date.now();
  const n0 = await luaJ("return wum.net.stats()");
  while (Date.now() - t0 < seconds * 1000) {
    const r = await sample(P.open);
    log(`  perf t=${((Date.now() - t0) / 1000).toFixed(0)}s ms=${r.ms} bytes=${r.bytes} gpu=${JSON.stringify(r.gpu)} req=${r.net?.requests}`);
    const left = every * 1000 - ((Date.now() - t0) % (every * 1000));
    await sleep(Math.max(1000, left));
  }
  const n1 = await luaJ("return wum.net.stats()");
  const tN = Date.now(); // the request count covers t0..tN only (the closed baseline after it fetches nothing)
  P.choamPerf = await lua("return tostring(CHOAM.debugPerf())");
  await lua("return tostring(CHOAM.debugPerf(false))");
  P.netEnd = n1;
  // a second closed baseline right after (the box's load drifts; both baselines bracket the open window)
  await grab(`${scene}-perf-4panels-end`);
  await lua("return tostring(CHOAM.close())");
  await sleep(4000);
  for (let i = 0; i < 5; i++) { await sample(P.closedAfter); await sleep(3000); }
  P.end = await faults();
  P.state = await state();
  const med = (a) => { const s = a.filter((x) => typeof x === "number").sort((x, y) => x - y); return s.length ? s[Math.floor(s.length / 2)] : null; };
  const mins = (tN - t0) / 60000;
  P.summary = {
    luaMsClosed: med([...P.closed, ...P.closedAfter].map((r) => r.ms)), luaMsOpen: med(P.open.map((r) => r.ms)),
    gpuFrameClosed: med([...P.closed, ...P.closedAfter].map((r) => r.gpu?.frame)), gpuFrameOpen: med(P.open.map((r) => r.gpu?.frame)),
    gpuHudClosed: med([...P.closed, ...P.closedAfter].map((r) => r.gpu?.hud)), gpuHudOpen: med(P.open.map((r) => r.gpu?.hud)),
    // Melange 0.18 fix-choam: gpuMs.screen is the GPU drawing of the "screen" stage alone (CHOAM draws there); the
    // swap-to-swap frame also counts the GPU idling while the screen stage's Lua runs on the CPU at present time.
    gpuScreenClosed: med([...P.closed, ...P.closedAfter].map((r) => r.gpu?.screen ?? 0)), gpuScreenOpen: med(P.open.map((r) => r.gpu?.screen)),
    fpsClosed: med([...P.closed, ...P.closedAfter].map((r) => r.fps)), fpsOpen: med(P.open.map((r) => r.fps)),
    bytesMax: Math.max(...P.open.map((r) => r.bytes || 0)), requests: (n1?.requests ?? 0) - (n0?.requests ?? 0), minutes: mins,
    choamPerf: P.choamPerf,
  };
  const S = P.summary;
  S.reqPerMin = S.requests / mins;
  const drawMs = (() => { const m = String(P.choamPerf).match(/draw=([\d.]+)/); return m ? Number(m[1]) : null; })();
  S.choamDrawMs = drawMs;
  S.gpuFrameAdded = S.gpuFrameOpen != null && S.gpuFrameClosed != null ? S.gpuFrameOpen - S.gpuFrameClosed : null;
  // the GPU's own added time: the screen region where the core times it, else (older cores) the frame difference
  S.gpuAdded = S.gpuScreenOpen != null ? S.gpuScreenOpen - (S.gpuScreenClosed || 0) : S.gpuFrameAdded;
  S.gpuBasis = S.gpuScreenOpen != null ? "screen region" : "frame difference";
  log("perf summary", S);
  P.checks = [
    { name: "perf-lua", pass: S.luaMsOpen != null && S.luaMsOpen < 1.5, detail: `lua.stats ms median open ${S.luaMsOpen} (closed ${S.luaMsClosed}); CHOAM draw ${drawMs} ms/frame` },
    { name: "perf-gpu", pass: S.gpuAdded != null && S.gpuAdded < 0.3, detail: `gpu added ${S.gpuAdded} (${S.gpuBasis}: screen ${S.gpuScreenOpen} vs ${S.gpuScreenClosed}); frame ${S.gpuFrameOpen} vs ${S.gpuFrameClosed} = +${S.gpuFrameAdded} incl. CPU time in the frame (hud ${S.gpuHudOpen} vs ${S.gpuHudClosed})` },
    { name: "perf-memory", pass: S.bytesMax > 0 && S.bytesMax < 8 * 1024 * 1024, detail: `choam bytes max ${S.bytesMax}` },
    { name: "perf-network", pass: S.reqPerMin <= 4.5, detail: `${S.requests} requests in ${mins.toFixed(1)} min = ${S.reqPerMin.toFixed(2)}/min` },
  ];
  return P;
}

async function phaseOffline() {
  const out = { phase: "offline", tag: TAG };
  const checks = [];
  try {
    out.run = await begin("gt-ch-1 offline: cold start with [NetFeeds] Enabled=0", { ini: ["NetFeeds.Enabled=0"], minutes: 15 });
    out.debug = await lua("wum.config.set('debug', true) return tostring(wum.config.get('debug'))");
    out.netAvail = await luaJ("local ok, why = wum.net.available() return {ok = ok, why = why}");
    log("net available", out.netAvail);
    out.menu = await runAll("offline", { typedMax: 2 });
    const net = await luaJ("return wum.net.stats()");
    out.net = net;
    const bad = out.menu.results.filter((r) => !["message", "content"].includes(r.kind) && !(r.kind === "data" && ["ECO", "HELP", "HOUSE"].includes(r.fn)));
    checks.push({ name: "net-off", pass: out.netAvail && out.netAvail.ok === false, detail: JSON.stringify(out.netAvail) });
    checks.push({ name: "offline-messages", pass: bad.length === 0, detail: bad.length ? bad.map((r) => `${r.fn}=${r.kind}`).join(",") : `${out.menu.results.length} functions show a message or bundled content` });
    checks.push({ name: "offline-faults", pass: out.menu.faults.faults === 0, detail: `faults ${out.menu.faults.faults}` });
    checks.push({ name: "offline-no-requests", pass: !net || !net.requests, detail: JSON.stringify(net) });
  } catch (e) {
    out.error = String(e.stack || e); log("ERROR", out.error);
    checks.push({ name: "phase-ran", pass: false, detail: String(e.message || e) });
  } finally {
    out.end = await end("choam-terminal-offline", checks);
    out.checks = checks;
    fs.writeFileSync(`${OUT}/offline-${TAG}.json`, JSON.stringify(out, null, 1));
  }
}

// ---------------------------------------------------------------- the match
// Local Game > Versus > Deathmatch: slot 1 a human team, slots 2-4 CPU teams (picker rows measured on W, see notes in
// the route), then the landscape and start. quick1: Local Game > Quick Game > 1 Player (Human vs CPU, 2 teams).
const ROUTES = {
  // recorded on W 2026-11-26 (gt-ch-1): picker rows Funky Dudes, Gunslingers, Scots, Spacemen, CPU Easy, CPU Normal,
  // CPU Hard (inserted teams leave the list); slot 1 Funky Dudes (human), 2 CPU Easy, 3 CPU Normal, 4 CPU Hard; then
  // the landscape (Random > Arabian, seed Accept) and, from the landscape box, DOWN DOWN (back arrow), RIGHT (start)
  versus4: ["key RETURN", "wait 3000", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key DOWN", "wait 400", "key RETURN", "wait 4000",
    "key RETURN", "wait 9000", "key RETURN", "wait 2000", "key RETURN", "wait 2000",
    "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
    "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
    "key DOWN", "wait 700", "key RETURN", "wait 2000", "key DOWN", "wait 500", "key DOWN", "wait 500", "key DOWN", "wait 500", "key RETURN", "wait 2000",
    "key LEFT", "wait 800", "key RETURN", "wait 3000", "key RETURN", "wait 3000", "key RETURN", "wait 3000",
    "key DOWN", "wait 700", "key DOWN", "wait 700", "key RIGHT", "wait 800", "key RETURN"],
  quick1: ["key RETURN", "wait 3000", "key RETURN", "wait 4000", "key RETURN", "wait 2500", "key RETURN"],
};
const turn = () => luaJ("return wum.game.turn() or {}");
const worms = () => luaJ("local o = {} for _, w in ipairs(wum.game.worms() or {}) do o[#o + 1] = {slot = w.slot, team = w.team, alive = w.alive, health = w.health, x = w.pos and w.pos.x, y = w.pos and w.pos.y, z = w.pos and w.pos.z} end return o");
const teamHp = (ws) => { const t = {}; for (const w of ws || []) if (w.alive !== false) t[w.team] = (t[w.team] || 0) + (w.health || 0); return t; };

async function phaseMatch() {
  const out = { phase: "match", tag: TAG, route: ROUTE, turns: [] };
  const checks = [];
  const HARD = Number(opt("match-sec", 300)) * 1000;
  try {
    out.run = await begin("gt-ch-1 match: CHOAM open on CPU turns, collapsed on mine, HOUSE after a hit; 5 min hard kill", { minutes: 25 });
    await verb("netfeed.consent choam allow");
    await lua("wum.config.set('debug', true) return 'ok'");
    const routeFile = opt("route-file", null);
    const seq = routeFile ? fs.readFileSync(routeFile, "utf8").trim().split(/\r?\n/) : ROUTES[ROUTE];
    if (!seq) throw new Error(`no route ${ROUTE} (pass --route-file for versus4)`);
    await keys([...(opt("attach") ? [] : ["moveto 20 740", "wait 300"]), ...seq].join(";"), 200);
    let inMatch = false;
    const tm = Date.now();
    while (!inMatch && Date.now() - tm < 120000) { await sleep(1500); inMatch = String(await lua("return tostring(wum.game.inMatch())")) === "true"; }
    if (!inMatch) { await grab("route-failed", "mtgrab"); throw new Error("the match did not start"); }
    const T0 = Date.now();
    out.teams = await luaJ("local o = {} for _, t in ipairs(wum.game.teams() or {}) do o[#o + 1] = {name = t.name, ai = t.ai, slot = t.slot or t.index} end return o");
    log("match started; teams", out.teams);
    await lua("wum.config.set('debug', true) return 'ok'");
    let lastIdx = null, walked = null, fired = null, house = null, others = [], fireTries = 0;
    const tries = [];
    const left = () => HARD - (Date.now() - T0);
    let errs = 0;
    while (left() > 8000) {
      const t = await turn();
      if (t && t.error) { if (++errs > 5) { log("the game stopped answering:", t.error); break; } await sleep(1500); continue; }
      errs = 0;
      if (!t || t.index == null) { await sleep(1500); continue; }
      if (t.index !== lastIdx && t.phase === "play") {
        lastIdx = t.index;
        const rec = { index: t.index, team: t.team, mine: t.mine, ai: t.ai, worm: t.worm, atSec: Math.round((Date.now() - T0) / 1000) };
        if (!t.mine) {
          // someone else's turn: open, type with real keys, check that no worm but the active one moved
          await lua("return tostring(CHOAM.open())");
          await sleep(600);
          const s0 = await state();
          rec.windows = [];
          let k = null, line = "";
          // BLAST_WINDOW (va-27 fix): the CPU often fires within seconds of its turn's start, and a blast in the typing
          // window flings worms of every team (gate r1: one team-0 worm 13 units; r3: a team-0 worm 40 units and a team-1
          // worm 109 units, with explosion and damage events inside the window, health only at the turn's end). Such a
          // window cannot tell a key from a blast: it is DISTURBED, counted for nothing, and measured again once, in the
          // same turn, after the blasts. Only undisturbed windows judge, and the check needs at least MIN_CLEAN of them.
          for (let attempt = 1; attempt <= 2; attempt++) {
            const m0 = (await ptI("logs", ["--mark"], 30)).mark;
            // a control window first (the CPU's own turn moves worms: its walk, shots, knockback), then the same
            // window while real keys are typed; a leak shows as a worm of this machine's team (team 0) leaving rest
            const w0 = await worms();
            await sleep(1500);
            const tW1 = Date.now();
            const w1 = await worms();
            k = keyin("real", "text", "wasd W");
            for (let i = 0; i < 3 && !k.ok; i++) { await sleep(300); k = keyin("real", "text", "wasd W"); } // other games steal the foreground
            await sleep(1500);
            const s1 = await state();
            const w2 = await worms();
            const tW2 = Date.now();
            // LATE (va-27 round 2): a window that ran past its turn proves nothing. Gate r2 (L-20261127-203747-1cfc):
            // turn 7's re-measure began in its end phase, the keys landed 5 s into turn 8, a turn of mine, and walked
            // my own worm (Input.MoveForwardPressed, slot 1 moved 37.5) while CHOAM was collapsed (line []). A window
            // whose turn is no longer this other turn when it ends counts for nothing.
            const tEnd = await turn();
            const late = !tEnd || !!tEnd.error || tEnd.index !== t.index || !!tEnd.mine;
            const positionsKnown = (w0 || []).length > 0 && (w0 || []).every((w) => typeof w.x === "number");
            const movedIn = (a0, b0) => (a0 || []).map((a) => { const b = (b0 || []).find((x) => x.slot === a.slot); return { slot: a.slot, team: a.team, d: b ? Math.hypot(b.x - a.x, b.y - a.y, b.z - a.z) : 0, hp: b ? (b.health ?? 0) - (a.health ?? 0) : 0 }; }).filter((m) => m.slot !== t.worm && m.d > 0.5);
            const control = movedIn(w0, w1), typing = movedIn(w1, w2);
            const atRest = (w1 || []).filter((w) => w.team === 0 && !control.find((m) => m.slot === w.slot)).map((w) => w.slot);
            // A worm that lost health in the window was hit, and one that went further than a walk can in 1.5 s
            // (over 60 units; a held key walks it about 10-35) was flung by a blast; neither is a key reaching the game.
            // Health often drops only at the turn's end, so the distance rule carries most of the weight.
            const leak = typing.filter((m) => m.team === 0 && atRest.includes(m.slot) && m.hp === 0 && m.d <= 60);
            // the blasts of the game's own event log from just before the window's first read to its last read
            const ev = await ptI("logs", ["--src", "events", "--cat", "game", "--since", m0, "--grep", "\"msg\":\"(explosion|damage)\"", "--limit", "200"], 30);
            const blasts = (ev.records || []).filter((r) => { const w = Date.parse(r.wall); return w >= tW1 - 500 && w <= tW2; }).map((r) => `${r.msg}@${String(r.wall).slice(11, 23)}`);
            const winLine = s1?.panels?.[(s1.active || 1) - 1]?.line || "";
            if (!late || attempt === 1) line = winLine; // a late window's line (the terminal collapsed) does not replace an in-turn one
            const win = { attempt, positionsKnown, control, typing, leak, moved: leak.map((m) => m.slot), blasts, disturbed: blasts.length > 0, late, endTurn: tEnd ? { index: tEnd.index, mine: tEnd.mine, phase: tEnd.phase } : null, eventsRead: ev.ok !== false };
            rec.windows.push(win);
            log(`turn ${t.index} team ${t.team} (other) window ${attempt}: typed=${k.ok} line=[${winLine}] control=${JSON.stringify(control.map((m) => m.slot + "/t" + m.team + ":" + m.d.toFixed(1)))} typing=${JSON.stringify(typing.map((m) => m.slot + "/t" + m.team + ":" + m.d.toFixed(1) + (m.hp ? " hp" + m.hp : "")))} leak=${JSON.stringify(win.moved)} blasts=${JSON.stringify(blasts)}${win.disturbed ? " DISTURBED" : ""}${late ? ` LATE (ended in turn ${tEnd?.index}${tEnd?.mine ? ", mine" : ""})` : ""}`);
            keyin("post", "key", "ESCAPE"); // clears the line (does not close: the line is not empty)
            if (!win.disturbed || late || attempt === 2) break;
            // again in the same turn once the blasts are over (2 s without one), if the turn is still someone else's;
            // at most about 12 s of waiting and never into the match's last 30 s (the hard kill stays the hard kill)
            let quiet = false;
            const waitUntil = Date.now() + 12000;
            while (!quiet && Date.now() < waitUntil && left() > 30000) {
              await sleep(1000);
              const tt = await turn();
              if (!tt || tt.index !== t.index || tt.mine) break;
              const ev2 = await ptI("logs", ["--src", "events", "--cat", "game", "--since", m0, "--grep", "\"msg\":\"(explosion|damage)\"", "--limit", "200"], 30);
              const lastBlast = Math.max(0, ...(ev2.records || []).map((r) => Date.parse(r.wall)));
              quiet = Date.now() - lastBlast > 2000;
            }
            if (!quiet) break;
            await lua("return tostring(CHOAM.open())");
            await sleep(300);
          }
          // the turn's verdict: its last undisturbed window (null when every window was disturbed)
          const clean = rec.windows.filter((w) => !w.disturbed && !w.late && w.eventsRead).pop() || null;
          await lua(`return tostring(CHOAM.exec("HOUSE", 2))`);
          rec.open = { positionsKnown: clean ? clean.positionsKnown : rec.windows.every((w) => w.positionsKnown), view: s0?.view, focus: s0?.focus, keyin: k, lineAfter: line, windows: rec.windows, conclusive: !!clean, leak: clean ? clean.leak : [], moved: clean ? clean.moved : [], disturbedMoved: rec.windows.filter((w) => w.disturbed).map((w) => w.moved), shot: path.basename((await grab(`match-other-${t.index}`)) || "") };
          others.push(rec.open);
          log(`turn ${t.index} team ${t.team} (other): view=${s0?.view} focus=${s0?.focus} typed=${k?.ok} line=[${line}] conclusive=${!!clean} leak=${JSON.stringify(rec.open.moved)}${clean ? "" : ` (disturbed windows moved ${JSON.stringify(rec.open.disturbedMoved)})`}`);
        } else {
          // my turn: the terminal collapses at once; WASD walks; then a real bazooka hit for HOUSE
          await sleep(500);
          const s = await state();
          rec.collapsed = { view: s?.view, focus: s?.focus, pointer: s?.pointer };
          // the walk comes after the HOUSE hit (or two fire tries), or now when no time is left for another fire
          if (!walked && (house || fireTries >= 2 || left() <= 60000)) {
            const a = (await worms()).find((w) => w.slot === t.worm);
            await keys("down D;wait 900;up D;wait 400;down A;wait 900;up A;wait 300", 30);
            await sleep(800);
            const b = (await worms()).find((w) => w.slot === t.worm);
            walked = { before: a, after: b, dist: a && b ? Math.hypot(b.x - a.x, b.y - a.y, b.z - a.z) : null, turn: t.index };
            rec.walked = walked;
          }
          else if (!fired && !house && fireTries < 2 && left() > 60000) {
            fireTries++;
            const h0 = await luaJ("return CHOAM.house()");
            const w0 = teamHp(await worms());
            const sel = await ptI("turn", ["select", "--weapon", "bazooka", "--via", "panel"], 90);
            const f = await ptI("turn", ["fire", "--via", "drive", "--aim", "down:500", "--power", "300", "--max-shots", "1"], 90);
            fired = { turn: t.index, select: sel.ok, fire: f.ok, h0, w0 };
            log(`turn ${t.index} (mine): select=${sel.ok} fire=${f.ok}`);
          }
          log(`turn ${t.index} team ${t.team} (mine): collapsed view=${s?.view} focus=${s?.focus} walked=${walked?.dist?.toFixed?.(1)}`);
        }
        out.turns.push(rec);
      }
      if (fired && !house) {
        const tt = await turn();
        if (tt.index !== fired.turn) {
          await sleep(2500);
          const h1 = await luaJ("return CHOAM.house()");
          const w1 = teamHp(await worms());
          const rows = [];
          for (const hb of (fired.h0?.houses || [])) {
            const ha = (h1?.houses || []).find((x) => x.slot === hb.slot);
            const team = hb.slot;
            rows.push({ sym: hb.sym, team, lost: (fired.w0[team] || 0) - (w1[team] || 0), drop: ha ? hb.price - ha.price : null });
          }
          const attempt = { rows, h1, turn: fired.turn };
          await lua(`return tostring(CHOAM.exec("HOUSE", 1))`);
          attempt.shot = path.basename((await grab(`match-house-after-shot-${fireTries}`)) || "");
          log("HOUSE after the shot", rows);
          tries.push(attempt);
          if (rows.some((r) => r.lost > 0)) house = attempt; else fired = null; // a miss: fire again on the next own turn
        }
      }
      await sleep(1500);
    }
    out.walked = walked; out.fired = fired; out.house = house; out.houseTries = tries; out.others = others;
    out.faults = await faults();
    out.elapsedSec = Math.round((Date.now() - T0) / 1000);
    const mineRecs = out.turns.filter((r) => r.mine);
    checks.push({ name: "open-on-others", pass: others.length > 0 && others.every((o) => o.view === "open" && o.focus === true && o.keyin?.ok && /wasd/i.test(o.lineAfter)), detail: `${others.length} other turns: ${others.map((o) => `${o.view}/${o.focus}/[${o.lineAfter}]`).join(", ")}` });
    const conclusive = others.filter((o) => o.conclusive);
    const MIN_CLEAN = Number(opt("min-clean", 3));
    checks.push({ name: "no-input-leak", pass: conclusive.length >= MIN_CLEAN && conclusive.every((o) => o.positionsKnown && o.moved.length === 0), detail: `${conclusive.length} of ${others.length} other turns had a window without a blast (need ${MIN_CLEAN}); moved worms per undisturbed window: ${conclusive.map((o) => JSON.stringify(o.moved)).join(" ")}; turns with only disturbed windows: ${others.filter((o) => !o.conclusive).length}` });
    checks.push({ name: "collapsed-on-mine", pass: mineRecs.length > 0 && mineRecs.every((r) => r.collapsed && r.collapsed.view !== "open" && r.collapsed.focus === false), detail: mineRecs.map((r) => `${r.collapsed?.view}/${r.collapsed?.focus}`).join(", ") });
    checks.push({ name: "wasd-own-turn", pass: !!walked && walked.dist > 2, detail: `active worm moved ${walked?.dist}` });
    const hit = house?.rows?.filter((r) => r.lost > 0) || [];
    checks.push({ name: "house-drop", pass: hit.length > 0 && house.rows.every((r) => r.drop === r.lost), detail: JSON.stringify(house?.rows || null) });
    checks.push({ name: "match-faults", pass: out.faults.faults === 0, detail: `faults ${out.faults.faults}` });
    checks.push({ name: "hard-kill", pass: out.elapsedSec <= HARD / 1000 + 30, detail: `released ${out.elapsedSec} s after the match start` });
  } catch (e) {
    out.error = String(e.stack || e); log("ERROR", out.error);
    checks.push({ name: "phase-ran", pass: false, detail: String(e.message || e) });
  } finally {
    out.end = await end("choam-terminal-match", checks);
    out.checks = checks;
    fs.writeFileSync(`${OUT}/match-${TAG}.json`, JSON.stringify(out, null, 1));
  }
}

// ---------------------------------------------------------------- brand
function phaseBrand() {
  const g = (args) => spawnSync("git", ["-C", CHOAM_WT, ...args], { encoding: "utf8" });
  const marks = g(["grep", "-n", "-i", "-I", "-E", "blo{2}mberg|team17", "--", "plugins/choam", "plugins/choam/store.json", "plugins/choam/README.md", "plugins/choam/CHANGELOG.md"]);
  const hits = (marks.stdout || "").trim().split("\n").filter(Boolean);
  // user-facing strings: quoted Lua strings in the mod and the manifest text that name the game ("Worms" as a word);
  // code identifiers (wum.game.worms, w:damage) and comments do not count.
  const lua = fs.readFileSync(`${CHOAM_WT}/plugins/choam/mod/client/init.lua`, "utf8").split("\n");
  const ui = [];
  lua.forEach((l, i) => {
    const code = l.replace(/--.*$/, "");
    for (const m of code.matchAll(/"([^"\\]*(?:\\.[^"\\]*)*)"/g)) if (/\bWorms\b|Team17|Mayhem/.test(m[1])) ui.push(`init.lua:${i + 1}: ${m[1].slice(0, 100)}`);
  });
  const spice = fs.readFileSync(`${CHOAM_WT}/plugins/choam/mod/spice.json`, "utf8");
  const store = fs.readFileSync(`${CHOAM_WT}/plugins/choam/store.json`, "utf8");
  for (const [n, t] of [["spice.json", spice], ["store.json", store]]) for (const m of t.matchAll(/[^\n]*\b(Worms|Team17|Mayhem)\b[^\n]*/g)) ui.push(`${n}: ${m[0].trim().slice(0, 120)}`);
  const out = { phase: "brand", tag: TAG, grepExit: marks.status, hits, userFacing: ui };
  out.pass = hits.length === 0 && ui.length === 0;
  fs.writeFileSync(`${OUT}/brand-${TAG}.json`, JSON.stringify(out, null, 1));
  log("brand", out.pass ? "PASS" : "FAIL", hits.length, "mark hits;", ui.length, "user-facing game-name strings", ui.slice(0, 8));
}

process.on("SIGINT", async () => { if (LEASE) await ptRaw(["release", "--id", LEASE], 200); process.exit(130); });
// fx-ch: how many symbols one Yahoo spark answers (CHOAM batches 20); one request each for 20, 30 and 40 symbols.
async function probeYahoo() {
  const syms = ["NVDA", "ANT", "AMD", "MSFT", "AAPL", "GOOGL", "AMZN", "META", "TSLA", "JPM", "V", "MA", "UNH", "HD", "PG",
    "XOM", "KO", "PEP", "COST", "WMT", "^GSPC", "^NDX", "^DJI", "^IXIC", "^RUT", "^FTSE", "^GDAXI", "^FCHI", "^N225", "^HSI",
    "EURUSD=X", "USDJPY=X", "GC=F", "CL=F", "BTC-USD", "ETH-USD", "^STOXX50E", "^AXJO", "^KS11", "^BVSP"];
  const res = {};
  for (const n of [20, 30, 40]) {
    const list = syms.slice(0, n).join(",");
    await lua(`CHOAM._probe = nil
local id, why = wum.net.fetch("yahoo-chart", {path = "/v8/finance/spark", query = {symbols = "${list}", range = "1d", interval = "15m"}, decode = "json", ttl = 15}, function(r)
  local got = 0
  local sp = type(r.data) == "table" and r.data.spark
  if type(sp) == "table" and type(sp.result) == "table" then got = #sp.result end
  local desc = type(sp) == "table" and type(sp.error) == "table" and tostring(sp.error.description) or nil
  CHOAM._probe = {ok = r.ok, status = r.status, error = r.error, got = got, desc = desc}
end)
return tostring(id) .. " " .. tostring(why)`);
    let v = null;
    for (let i = 0; i < 20 && !v; i++) { await sleep(1500); v = await luaJ("return CHOAM._probe"); if (v && typeof v !== "object") v = null; }
    res[n] = v;
    log("yahoo probe", n, JSON.stringify(v));
    await sleep(2500);
  }
  return res;
}

async function phasePerf() {
  const out = { phase: "perf", tag: TAG };
  const checks = [];
  try {
    out.run = await begin("gt-ch-1 perf: CHOAM 4 panels 5 min in the lobby against closed baselines");
    await verb("netfeed.consent choam allow");
    await lua("wum.config.set('debug', true) return 'ok'");
    const nb = await netBoot();
    const nh = nb.ok ? await ptI("flow", ["net-host"], 300) : { ok: false };
    log("net-boot", nb.ok, "net-host", nh.ok);
    if (!nh.ok) throw new Error("no lobby");
    await lua("wum.config.set('debug', true) return 'ok'");
    if (argv.includes("--probe-yahoo")) out.yahooProbe = await probeYahoo();
    out.perf = await perf("lobby");
    for (const c of out.perf.checks) checks.push(c);
    checks.push({ name: "perf-faults", pass: out.perf.end.faults === 0, detail: `faults ${out.perf.end.faults}` });
  } catch (e) {
    out.error = String(e.stack || e); log("ERROR", out.error);
    checks.push({ name: "phase-ran", pass: false, detail: String(e.message || e) });
  } finally {
    out.end = await end("choam-terminal-perf", checks);
    out.checks = checks;
    fs.writeFileSync(`${OUT}/perf-${TAG}.json`, JSON.stringify(out, null, 1));
  }
}

const PH = { perf: phasePerf, online: phaseOnline, offline: phaseOffline, match: phaseMatch, brand: async () => phaseBrand() };
if (!PH[PHASE]) { console.log("usage: choam-terminal.mjs online|offline|match|brand [--inst W] [--out dir] [--tag t]"); process.exit(1); }
await PH[PHASE]();
