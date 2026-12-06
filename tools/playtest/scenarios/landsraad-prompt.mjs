#!/usr/bin/env node
// gt-ai: the Landsraad MCP tools and the in-lobby prompt end to end (validation.md 6.6, landsraad-ai.md 13 V1-V5).
//
//   node landsraad-prompt.mjs net   [--tag t]   P1 (A hosts, B joins), LocalNet:
//        1 MCP protocol through Melange.exe --mcp (no LLM): initialize, tools/list, a proposal tool round trip
//        5 security: B's propose and proposal_patch answer not-host; [AI] ToolMods="" lists no mod tools
//        3 the in-lobby prompt on A (claude-code backend): Ask, Reject, Refine, Accept (B sees it), Undo
//        stale: r2's leftover (va-27): the Accept spends the proposal; a leftover the draft moved past is flagged and refused
//          by propose; proposal_set over it, propose and Accept apply; then a stale leftover is left for the next step
//        2 external `claude -p` with a throwaway --mcp-config: the example prompt, the proposal card on A, Accept,
//          B's rules; then the match: turns played with the test_* tools, the inventory per turn, the digests, pt desync
//   node landsraad-prompt.mjs local [--tag t]   W, the Local Game menu: the in-lobby prompt (claude-code) with Reject,
//        Refine, Accept and Undo, and the claude child of the game (process tree) that exits
//   node landsraad-prompt.mjs api   [--tag t] [--with-local]   W: Claude Code hidden from the game (PATH and
//        USERPROFILE; when the game still finds it, [AI] Backend=api is set live), the Messages API backend against a
//        local replay ([AI] DevApiBase, private builds), then an invalid key against the real API (auth error, no
//        crash); Oasis masks the key; no key text in logs, events, a log export or evidence; the ini key is gone after
//        the lease ends. --with-local runs the local steps first in the same lease (no hiding then).
//   --inst W,A,B: solo instances tried in turn; --pair A,B: the net pair; --landsraad: a plugins worktree or mod folder
//
// Text entry and clicks: automation keys go to DirectInput and never reach a mod's text box, and the frontend cursor
// does not follow injected mouse input on this box. So the scenario deploys a TEST-ONLY copy of Landsraad, made in the
// evidence folder: the plugin's mod folder with landsraad-dbg.lua appended to client/init.lua, which exposes its
// namespaces as LANDSRAAD_DBG and claims a small region under the frontend cursor while D.gest is set.
// Typing calls the text box's own key handler W.textKey(box, {kind = "char"}) once per character, as a
// melange.input.char event would; Ask is a posted automation click on that region (a real click delivered to the mod,
// the consent-grade gesture wum.ai.ask needs) whose handler runs the panel's own Ask (AI.ui.ask). Accept, Reject,
// Refine and Undo call the panel's own functions (AI.ui.accept/reject/refine/undo).
//
// Every launch holds a pt lease; the match is killed by the release (never played to its end).
import { spawn, spawnSync, execFileSync } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import crypto from "node:crypto";
import { fileURLToPath } from "node:url";
import { loadConfig, instDir } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const cfg = loadConfig();
const NODE = process.execPath;
const PT = process.env.PT || path.resolve(HERE, "../pt.mjs");
const argv = process.argv.slice(2);
const part = argv[0];
const opt = (k, d) => { const i = argv.indexOf(`--${k}`); return i >= 0 ? argv[i + 1] : d; };
const TAG = opt("tag", Date.now().toString(36));
const EV = opt("ev", process.env.GTAI_EV || path.resolve(HERE, `../../../../gtai-ev`));
const OUT = `${EV}/${part}-${TAG}`;
const BUILD = opt("build", "C:/Users/Jamin/Desktop/melange-wt-018/dist-va-smoke");
let LANDSRAAD = opt("landsraad", null);
const PROBE = opt("probe", "C:/Users/Jamin/Desktop/melange-private/testmods/va-probe");
const FOLD = opt("foldspace", "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace");
const CLAUDE = opt("claude", `${process.env.USERPROFILE}/.local/bin/claude.exe`);
const MODEL = opt("model", "claude-opus-5-5");
const WAIT_LEASE_MIN = Number(opt("wait-min", 30));
const EXAMPLE = "a mode where only melee weapons exist for 3 turns, then airstrikes unlock, worms have 50 hp";
const PROMPT1 = "Set the turn time to 30 seconds and turn off the Holy Hand Grenade";
const REFINE1 = "Also give every worm 150 health";
const MELEE = new Set(["kWeaponBaseballBat", "kWeaponFirePunch", "kWeaponProd", "kWeaponNoMoreNails"]);
const isAir = (n) => /airstrike|fatkins|abduction|donkey/i.test(n);
if (!["net", "local", "api"].includes(part)) { console.error("usage: landsraad-prompt.mjs net|local|api --landsraad <test copy> [--tag t] [--build dist]"); process.exit(1); }
// --landsraad: the plugin's mod folder or a melange-plugins worktree. Without the debug appendix, a test copy is made in
// the evidence folder (the mod folder plus landsraad-dbg.lua appended to client/init.lua); the plugin is never changed.
if (LANDSRAAD && fs.existsSync(`${LANDSRAAD}/plugins/landsraad/mod/spice.json`)) LANDSRAAD = `${LANDSRAAD}/plugins/landsraad/mod`;
if (!LANDSRAAD || !fs.existsSync(`${LANDSRAAD}/spice.json`)) { console.error("--landsraad <Landsraad mod folder or melange-plugins worktree> is required"); process.exit(1); }
fs.mkdirSync(OUT, { recursive: true });
if (!fs.readFileSync(`${LANDSRAAD}/client/init.lua`, "utf8").includes("LANDSRAAD_DBG")) {
  const copy = `${OUT}/mods/landsraad`;
  fs.cpSync(LANDSRAAD, copy, { recursive: true });
  fs.appendFileSync(`${copy}/client/init.lua`, "\n" + fs.readFileSync(`${HERE}/landsraad-dbg.lua`, "utf8"));
  LANDSRAAD = copy;
}

// ---------------------------------------------------------------- small helpers
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const t0 = Date.now();
const el = () => ((Date.now() - t0) / 1000).toFixed(1);
const logFile = `${OUT}/run.log`;
const say = (...m) => { const l = `${new Date().toISOString().slice(11, 19)} +${el()}s ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`; console.error(l); fs.appendFileSync(logFile, l + "\n"); };
const save = (name, obj) => fs.writeFileSync(`${OUT}/${name}`, typeof obj === "string" ? obj : JSON.stringify(obj, null, 1));
const checks = []; // {name, pass, detail}
const check = (name, pass, detail = "") => { checks.push({ name, pass: !!pass, detail: String(detail).slice(0, 300) }); say(`CHECK ${name} ${pass ? "PASS" : "FAIL"}`, detail); return !!pass; };

/** Runs pt; returns the parsed last JSON line ({ok:false,...} when there is none). env: extra environment. */
function pt(args, { timeout = 300, env } = {}) {
  let e = process.env;
  if (env) { // Windows names are case-insensitive: drop every spelling of an overridden name first
    const low = new Set(Object.keys(env).map((k) => k.toLowerCase()));
    e = Object.fromEntries(Object.entries(process.env).filter(([k]) => !low.has(k.toLowerCase())));
    Object.assign(e, env);
  }
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(timeout)], { encoding: "utf8", maxBuffer: 64 << 20, env: e, timeout: (timeout + 30) * 1000 });
  fs.appendFileSync(`${OUT}/pt.log`, `\n### ${args.slice(0, 4).join(" ")}\n${(r.stderr || "").slice(-3000)}\n${(r.stdout || "").slice(-3000)}\n`);
  const line = (r.stdout || "").trim().split("\n").pop();
  try { return JSON.parse(line); } catch { return { ok: false, error: `no JSON from pt ${args[0]}: ${(r.stderr || "").slice(-400)}` }; }
}
let LEASE = null;
const infoOf = (inst) => G.readInfo(cfg, LEASE, inst);
async function rpc(inst, method, params = {}, timeoutMs = 20000) { return (await G.rpc(cfg, inst, infoOf(inst), method, params, { timeoutMs, waitSec: 30 })).result; }
/** mcp.call through the game's Oasis (the same registry Melange.exe --mcp forwards to). */
async function tool(inst, name, args = {}) {
  const r = await rpc(inst, "mcp.call", { name, arguments: args }, 30000);
  const text = r?.content?.find((c) => c.type === "text")?.text || "";
  let sc = r?.structuredContent;
  if (sc === undefined) { try { sc = JSON.parse(text); } catch { sc = null; } }
  return { isError: !!r?.isError, text, s: sc };
}
/** Lua in Landsraad's own environment (the test copy's LANDSRAAD_DBG is a mod global). Returns the value. */
// lua.eval describes a table in Lua syntax, so a table result is returned as JSON (wum.json.encode) and parsed by pt.
function lua(inst, code, timeout = 60) {
  const wrapped = `local __v = (function() ${code} end)(); if type(__v) == "table" then return wum.json.encode(__v) end; return __v`;
  const r = pt(["lua", "--lease", LEASE, "--inst", inst, "--mod", "landsraad", wrapped], { timeout });
  if (!r.ok) say(`lua ${inst} failed`, r.error || r.text);
  return r.ok ? r.value : undefined;
}
const luaStr = (s) => JSON.stringify(String(s)); // a JSON string literal is a valid Lua string literal for ASCII text
function shot(inst, label) {
  const r = pt(["grab", "--lease", LEASE, "--inst", inst, "--label", label, "--via", "docshot"], { timeout: 90 });
  if (r.ok && r.file) { say(`shot ${inst} ${label}`, r.file); return r.file; }
  say(`shot ${inst} ${label} failed`, r.error); return null;
}
const keys = (inst, seq) => pt(["keys", "--lease", LEASE, "--inst", inst, "--seq", seq], { timeout: 90 });
function gameLogSince(inst, off) { const f = G.melangeLog(cfg, inst); try { const b = fs.readFileSync(f); return b.subarray(Math.min(off, b.length)).toString("utf8"); } catch { return ""; } }
const logSize = (inst) => { try { return fs.statSync(G.melangeLog(cfg, inst)).size; } catch { return 0; } };
function procs() {
  // every process with its parent, through CIM (one call)
  const out = execFileSync("powershell.exe", ["-NoProfile", "-Command", "Get-CimInstance Win32_Process | ForEach-Object { \"$($_.ProcessId)|$($_.ParentProcessId)|$($_.Name)\" }"], { encoding: "utf8", maxBuffer: 16 << 20 });
  return out.split(/\r?\n/).filter(Boolean).map((l) => { const [pid, ppid, name] = l.split("|"); return { pid: Number(pid), ppid: Number(ppid), name }; });
}
const alive = (pid) => { try { process.kill(pid, 0); return true; } catch (e) { return e.code === "EPERM"; } };

async function lease(spec, purpose) {
  const end = Date.now() + WAIT_LEASE_MIN * 60000;
  for (;;) {
    const r = pt(["lease", ...spec, "--max-minutes", "45", "--agent", "gt-ai", "--purpose", purpose, "--wait", "50"], { timeout: 70 });
    if (r.ok) { LEASE = r.lease.id; say("lease", LEASE, r.lease.insts); save("lease.json", r); return r.lease; }
    if (Date.now() > end) throw new Error(`no lease within ${WAIT_LEASE_MIN} min: ${r.error} ${JSON.stringify(r.reasons || [])}`);
    say("lease busy, waiting", (r.reasons || []).join("; ").slice(0, 200));
    await sleep(10000);
  }
}
function release() { if (!LEASE) return null; const r = pt(["release", "--id", LEASE], { timeout: 120 }); say("release", r.endReason, r.ok); return r; }

// ---------------------------------------------------------------- Melange.exe --mcp (stdio MCP client)
class McpStdio {
  constructor(exe, gameDir, logName) {
    this.p = spawn(exe, ["--mcp", "--game", gameDir], { stdio: ["pipe", "pipe", "pipe"] });
    this.buf = ""; this.id = 1; this.waiters = new Map(); this.notes = [];
    this.err = fs.createWriteStream(`${OUT}/${logName}.stderr.txt`);
    this.p.stderr.on("data", (d) => this.err.write(d));
    this.p.stdout.setEncoding("utf8");
    this.p.stdout.on("data", (s) => {
      this.buf += s; let i;
      while ((i = this.buf.indexOf("\n")) >= 0) {
        const l = this.buf.slice(0, i); this.buf = this.buf.slice(i + 1);
        let m; try { m = JSON.parse(l); } catch { continue; }
        if (m.id !== undefined && this.waiters.has(m.id)) { this.waiters.get(m.id)(m); this.waiters.delete(m.id); } else if (m.method) this.notes.push(m.method);
      }
    });
  }
  call(method, params, ms = 30000) {
    return new Promise((res, rej) => {
      const i = this.id++;
      const t = setTimeout(() => { this.waiters.delete(i); rej(new Error(`${method}: no answer in ${ms} ms`)); }, ms);
      this.waiters.set(i, (m) => { clearTimeout(t); res(m); });
      this.p.stdin.write(JSON.stringify({ jsonrpc: "2.0", id: i, method, params }) + "\n");
    });
  }
  notify(method, params) { this.p.stdin.write(JSON.stringify({ jsonrpc: "2.0", method, ...(params ? { params } : {}) }) + "\n"); }
  async close() { try { this.p.stdin.end(); } catch { /* gone */ } await sleep(1500); if (this.p.exitCode === null) this.p.kill(); this.err.end(); return this.p.exitCode; }
}
async function mcpSession(inst, logName) {
  const m = new McpStdio(`${instDir(cfg, inst)}/Melange.exe`, instDir(cfg, inst), logName);
  const init = await m.call("initialize", { protocolVersion: "2025-06-18", capabilities: {}, clientInfo: { name: "gt-ai", version: "1" } });
  m.notify("notifications/initialized");
  return { m, init };
}
const toolText = (r) => r?.result?.content?.find((c) => c.type === "text")?.text || r?.error?.message || "";
const toolJson = (r) => { const sc = r?.result?.structuredContent; if (sc) return sc; try { return JSON.parse(toolText(r)); } catch { return null; } };

// The expected tool names: Landsraad's manifest (landsraad_<name>) plus the core test tools when [Testing] Enabled=1.
const manifestTools = () => JSON.parse(fs.readFileSync(`${LANDSRAAD}/mcp/tools.json`, "utf8")).tools.map((t) => `landsraad_${t.name}`);
const TEST_TOOLS = ["test_state", "test_select_weapon", "test_fire", "test_skip_turn", "test_shot", "test_quit_now"];

// ---------------------------------------------------------------- the panel (test copy functions)
const DBG = "local D = LANDSRAAD_DBG; if not D then return 'no LANDSRAAD_DBG (not the test copy)' end; ";
function openAiTab(inst) { return lua(inst, DBG + "D.SHELL.setOpen(true); D.SHELL.selectTab('ai'); return D.SHELL.isOpen()"); }
function uiState(inst) {
  return lua(inst, DBG + `local S = D.AI.ui.S; local p = D.AI.pending(); local r = S.result
    return {job = S.job and S.job.id or false, backend = S.job and S.job.backend or false, refining = S.refining, box = D.AI.ui.box.text,
      pending = p and {id = p.id, title = p.title, status = p.status} or false,
      result = r and {ok = r.ok, reason = r.reason, message = r.message and tostring(r.message):sub(1, 200) or false, cost = r.cost, turns = r.turns, itemId = r.itemId} or false,
      notice = S.notice and S.notice.text or false, undo = S.undo and true or false, rows = #S.rows, log = D.log[#D.log] or false}`);
}
/** Types `text` into the prompt box through the box's own char handler, one character at a time. */
function typeText(inst, text) {
  return lua(inst, DBG + `local b = D.AI.ui.box; local s = ${luaStr(text)}; for i = 1, #s do D.W.textKey(b, {kind = "char", text = s:sub(i, i)}) end; return b.text`);
}
/** Ask (or the Refine follow-up): a posted click on the test region under the cursor runs the panel's own Ask. */
async function clickAsk(inst) {
  lua(inst, DBG + "D.gx = nil; D.gest = true; return true");
  await sleep(900); // the region must be claimed for 500 ms before the button goes down (consent grade)
  for (let k = 0; k < 4; k++) {
    lua(inst, DBG + "D.onClick = function() return D.AI.ui.ask(D.AI.ui.box.text, D.AI.ui.S.refining) end; return true");
    const clickAt = Date.now();
    keys(inst, "click");
    await sleep(800);
    const st = uiState(inst);
    say(`ask click ${k + 1} on ${inst}`, st?.log, "job", st?.job, "notice", st?.notice);
    // Ask empties the box when the job starts (a job that fails at once is already over: no second click)
    if (st?.job || (st && st.box === "")) { lua(inst, DBG + "D.gest = false; D.onClick = nil; return true"); st.at = clickAt; return st; }
  }
  lua(inst, DBG + "D.gest = false; D.onClick = nil; return true");
  return uiState(inst);
}
/** Waits for the job to end (proposal pending or an error). Samples the process tree for the game's claude child. */
async function waitJob(inst, { sec = 200, label, from } = {}) {
  const gamePid = infoOf(inst).pid;
  const kids = new Map(); // pid -> name, descendants of the game seen while the job ran
  const t1 = from || Date.now(); // the click that started the job
  let st;
  for (;;) {
    st = uiState(inst);
    try {
      const ps = procs();
      const desc = new Set([gamePid]);
      for (let grow = true; grow;) { grow = false; for (const p of ps) if (desc.has(p.ppid) && !desc.has(p.pid)) { desc.add(p.pid); grow = true; } }
      for (const p of ps) if (desc.has(p.pid) && p.pid !== gamePid && /claude|melange/i.test(p.name)) kids.set(p.pid, p.name);
    } catch { /* CIM busy */ }
    if (st && !st.job) break;
    if (Date.now() - t1 > sec * 1000) { say(`job on ${inst} still running after ${sec} s`); break; }
    await sleep(3000);
  }
  const ms = Date.now() - t1;
  await sleep(2000);
  const exited = [...kids.keys()].map((pid) => ({ pid, name: kids.get(pid), alive: alive(pid) }));
  say(`job ${label || ""} on ${inst} ended after ${(ms / 1000).toFixed(0)} s`, st?.result, "pending", st?.pending, "children", exited);
  return { st, ms, children: exited };
}

// ---------------------------------------------------------------- external Claude Code (claude -p)
function runClaude(prompt, inst, label, allowed, { budget = "1.50", sec = 240 } = {}) {
  const work = `${OUT}/claude-work`; fs.mkdirSync(work, { recursive: true }); // empty cwd: no project CLAUDE.md
  const cfgFile = `${OUT}/mcp-${label}.json`; // throwaway: never `claude mcp add`, never the user's config
  fs.writeFileSync(cfgFile, JSON.stringify({ mcpServers: { melange: { command: `${instDir(cfg, inst)}/Melange.exe`, args: ["--mcp", "--game", instDir(cfg, inst)] } } }));
  const args = ["-p", "--output-format", "stream-json", "--verbose", "--model", MODEL, "--mcp-config", cfgFile, "--strict-mcp-config",
    "--tools", "", "--allowedTools", allowed.map((t) => `mcp__melange__${t}`).join(","), "--permission-mode", "dontAsk",
    "--max-turns", "24", "--max-budget-usd", budget, "--no-session-persistence"];
  say(`claude -p (${label})`, prompt);
  const r = spawnSync(CLAUDE, args, { cwd: work, input: prompt, encoding: "utf8", timeout: sec * 1000, maxBuffer: 64 << 20 });
  fs.writeFileSync(`${OUT}/claude-${label}.jsonl`, r.stdout || "");
  if (r.stderr) fs.writeFileSync(`${OUT}/claude-${label}.stderr.txt`, r.stderr);
  const lines = (r.stdout || "").split(/\r?\n/).filter(Boolean).map((l) => { try { return JSON.parse(l); } catch { return null; } }).filter(Boolean);
  const init = lines.find((m) => m.type === "system" && m.subtype === "init");
  const calls = [];
  for (const m of lines) if (m.type === "assistant") for (const c of m.message?.content || []) if (c.type === "tool_use") calls.push(c.name);
  const result = lines.find((m) => m.type === "result");
  return { exit: r.status, signal: r.signal, mcp: init?.mcp_servers, calls, result: result && { is_error: result.is_error, cost: result.total_cost_usd, turns: result.num_turns, text: String(result.result || "").slice(0, 600) } };
}

// ---------------------------------------------------------------- secrets
const SECRET_RE = /sk-ant|dpapi:/;
function scanSecrets(roots) {
  const hits = [];
  const walk = (p) => {
    let st; try { st = fs.statSync(p); } catch { return; }
    if (st.isDirectory()) { for (const n of fs.readdirSync(p)) walk(`${p}/${n}`); return; }
    if (st.size > 64 << 20 || /\.(png|jpg|mp4|xom|wsr|dll|exe|asi|pdb)$/i.test(p)) return;
    const t = fs.readFileSync(p).toString("latin1");
    if (SECRET_RE.test(t)) hits.push(p);
  };
  for (const r of roots) walk(r);
  return hits;
}

// ---------------------------------------------------------------- deploy and boot
function deploy(profile, extraIni = [], secrets = []) {
  const mods = `va-probe=${PROBE},landsraad=${LANDSRAAD}` + (profile === "net" ? `,foldspace=${FOLD}` : "");
  const only = profile === "net" ? "va-probe,foldspace,landsraad" : "va-probe,landsraad";
  const ini = [`Rules.Dir=Melange/rules-gtai-${TAG}`, "Testing.Enabled=1", ...extraIni];
  const r = pt(["deploy", "--lease", LEASE, "--build", BUILD, "--profile", profile, "--mods", mods, "--only", only, "--exempt", "va-probe",
    ...ini.flatMap((x) => ["--ini", x]), ...secrets.flatMap((x) => ["--secret", x])], { timeout: 240 });
  save("deploy.json", r);
  if (!r.ok) throw new Error(`deploy: ${r.error || JSON.stringify(r).slice(0, 400)}`);
  say("deployed", profile, ini.join(" "));
}
function launch(inst, env) {
  const r = pt(["launch", "--lease", LEASE, "--inst", inst], { timeout: 240, env });
  save(`launch-${inst}.json`, r);
  if (!r.ok) throw new Error(`launch ${inst}: ${r.error}`);
  say("launched", inst, r.pid);
  return r;
}
function flow(name, inst, timeout = 200) {
  const r = pt(["flow", name, "--lease", LEASE, "--inst", inst, "--run-id", `gtai-${TAG}`], { timeout });
  save(`flow-${name}-${inst}.json`, r);
  say(`flow ${name} ${inst}`, r.ok, r.failed || "");
  return r;
}

// ---------------------------------------------------------------- part 1: the MCP protocol, no LLM
async function partMcp(inst) {
  const { m, init } = await mcpSession(inst, `mcp1-${inst}`);
  const list = await m.call("tools/list", {});
  const names = (list.result?.tools || []).map((t) => t.name).sort();
  save("mcp1-tools.json", list.result);
  const want = [...manifestTools(), ...TEST_TOOLS].sort();
  const missing = want.filter((n) => !names.includes(n)), extra = names.filter((n) => !want.includes(n));
  check("mcp.initialize", init.result?.serverInfo?.name === "melange" && !!init.result?.capabilities?.tools, JSON.stringify(init.result?.serverInfo));
  check("mcp.tools-list-matches", missing.length === 0 && extra.length === 0, `${names.length} tools; missing ${missing.join(",") || "none"}; extra ${extra.join(",") || "none"}`);
  // Landsraad keeps its proposal in the instance's mod storage (Melange/mods/landsraad/storage.json), which no lease
  // restores: va-27 round 2 found one left on A by another agent's session (mode sandtide/sandworms, a plugin this run
  // does not deploy), so the patch below was refused as invalid. Start from no proposal and record what was there.
  const d0 = await m.call("tools/call", { name: "landsraad_proposal_discard", arguments: {} });
  save("mcp1-stale-proposal-discard.json", toolJson(d0));
  // a proposal round trip: read, patch, read back through the MCP server and through the mod itself
  const g1 = await m.call("tools/call", { name: "landsraad_get_rules", arguments: { which: "proposal" } });
  const p1 = toolJson(g1);
  const rev = p1?.rev ?? 0;
  const hasScheme = !!(p1?.doc?.scheme);
  const ops = hasScheme ? [{ op: "add", path: "/scheme/TurnTime", value: 33000 }] : [{ op: "add", path: "/scheme", value: { TurnTime: 33000 } }];
  const pr = await m.call("tools/call", { name: "landsraad_proposal_patch", arguments: { baseRev: rev, ops, note: "gt-ai protocol check" } });
  const pj = toolJson(pr);
  const g2 = toolJson(await m.call("tools/call", { name: "landsraad_get_rules", arguments: { which: "proposal" } }));
  const inMod = lua(inst, DBG + "local p = D.AI.proposal(); return {rev = p.rev, tt = p.doc and p.doc.scheme and p.doc.scheme.TurnTime or false}");
  save("mcp1-calls.json", { get1: p1, patch: pj, get2: g2, inMod });
  check("mcp.tool-call-changes-proposal", !pr.result?.isError && g2?.doc?.scheme?.TurnTime === 33000 && inMod?.tt === 33000 && inMod?.rev === g2?.rev,
    `patch rev ${pj?.rev}; MCP reads TurnTime ${g2?.doc?.scheme?.TurnTime} rev ${g2?.rev}; the mod holds ${JSON.stringify(inMod)}`);
  const d = await m.call("tools/call", { name: "landsraad_proposal_discard", arguments: {} });
  say("discard", toolText(d).slice(0, 120));
  const code = await m.close();
  say("Melange.exe --mcp exited", code);
  return { names };
}

// ---------------------------------------------------------------- part 5: security on a pair
async function partSecurityPair(host, guest) {
  const p = await tool(guest, "landsraad_propose", { title: "guest try", summary: "should be refused" });
  const pp = await tool(guest, "landsraad_proposal_patch", { baseRev: 0, ops: [{ op: "add", path: "/scheme", value: { WormHealth: 1 } }] });
  save("sec-guest.json", { propose: p, patch: pp });
  const nh = (r) => /not-host/.test(r.text) || r.s?.status === "not-host" || r.s?.error === "not-host";
  check("sec.guest-propose-not-host", nh(p), p.text.slice(0, 200));
  check("sec.guest-patch-not-host", nh(pp), pp.text.slice(0, 200));
  // [AI] ToolMods empty: Melange.exe --mcp lists no mod tool
  const s1 = await rpc(host, "ini.set", { section: "AI", key: "ToolMods", value: "" });
  await sleep(1500);
  const { m } = await mcpSession(host, `mcp-toolmods-${host}`);
  const names = ((await m.call("tools/list", {})).result?.tools || []).map((t) => t.name);
  await m.close();
  const s2 = await rpc(host, "ini.set", { section: "AI", key: "ToolMods", value: "landsraad" });
  save("sec-toolmods.json", { set: s1, names, restore: s2 });
  check("sec.toolmods-empty-no-mod-tools", names.every((n) => !n.startsWith("landsraad_")) && names.length > 0, `listed: ${names.join(",")}`);
}

// ---------------------------------------------------------------- part 3: the in-lobby prompt
async function lobbyPrompt(inst, peer, label) {
  openAiTab(inst);
  await sleep(1500);
  const st0 = uiState(inst);
  save(`${label}-ui0.json`, st0);
  shot(inst, `${label}-tab`);
  const typed = typeText(inst, PROMPT1);
  check(`${label}.typed`, typed === PROMPT1, typed);
  const off = logSize(inst);
  const a1 = await clickAsk(inst);
  check(`${label}.ask-started`, !!a1?.job, JSON.stringify(a1).slice(0, 200));
  if (!a1?.job) return false;
  await sleep(4000);
  shot(inst, `${label}-running`);
  const j1 = await waitJob(inst, { label: "ask", from: a1.at });
  const lg = gameLogSince(inst, off);
  save(`${label}-ask1-log.txt`, lg.split("\n").filter((l) => /\[ai\]|landsraad/i.test(l)).join("\n"));
  const via = /\[ai\] job \d+: claude .* model (\S+)/.exec(lg);
  const cpid = /\[ai\] job \d+: claude started \(pid (\d+)\)/.exec(lg);
  check(`${label}.via-claude-code`, !!via && !!cpid, via ? `model ${via[1]}, claude pid ${cpid?.[1]}` : "no '[ai] job N: claude' line");
  check(`${label}.done-within-180s`, !!j1.st?.pending && j1.ms <= 180000, `${(j1.ms / 1000).toFixed(0)} s, pending ${JSON.stringify(j1.st?.pending)}, result ${JSON.stringify(j1.st?.result)}`);
  const kidClaude = j1.children.filter((c) => /claude/i.test(c.name));
  check(`${label}.claude-child-exited`, kidClaude.length > 0 && j1.children.every((c) => !c.alive) && (!cpid || !alive(Number(cpid[1]))), JSON.stringify(j1.children));
  shot(inst, `${label}-card1`);
  if (!j1.st?.pending) return false;
  // Reject, then Refine
  const rj = lua(inst, DBG + "return D.AI.ui.reject()");
  await sleep(1500);
  const st2 = uiState(inst);
  check(`${label}.reject`, rj === true && !st2?.pending, JSON.stringify(st2?.notice));
  shot(inst, `${label}-rejected`);
  lua(inst, DBG + "D.AI.ui.refine(); return D.AI.ui.S.refining");
  typeText(inst, REFINE1);
  const a2 = await clickAsk(inst);
  check(`${label}.refine-started`, !!a2?.job && a2?.refining === false, JSON.stringify(a2).slice(0, 200));
  if (!a2?.job) return false;
  const j2 = await waitJob(inst, { label: "refine", from: a2.at });
  check(`${label}.refine-done-within-180s`, !!j2.st?.pending && j2.ms <= 180000, `${(j2.ms / 1000).toFixed(0)} s ${JSON.stringify(j2.st?.pending)}`);
  shot(inst, `${label}-card2`);
  if (!j2.st?.pending) return false;
  const before = lua(inst, DBG + "local d = D.ST.doc(); return d and d.scheme or {}");
  const tA = Date.now();
  const ac = lua(inst, DBG + "return D.AI.ui.accept()");
  await sleep(1000);
  const after = lua(inst, DBG + "local d = D.ST.doc(); local w = d and d.weapons or {}; local h = w.HolyHandGrenade or {}; return {scheme = d and d.scheme or {}, hhg = h.ammo, active = D.ST.isActive()}");
  save(`${label}-accepted.json`, { before, after });
  const tt = after?.scheme?.TurnTime, hp = after?.scheme?.WormHealth;
  check(`${label}.accept-applied`, ac === true && tt === 30000 && after?.hhg === 0 && hp === 150, `TurnTime ${tt}, WormHealth ${hp}, HHG ammo ${after?.hhg}, active ${after?.active}`);
  shot(inst, `${label}-accepted`);
  if (peer) {
    let seen = null;
    for (let k = 0; k < 20 && !seen; k++) {
      const v = lua(peer, "local l = wum.rules.lobby(); local d = l and l.doc; if type(d) ~= 'table' then return false end; local s = d.scheme or {}; return {tt = s.TurnTime, hp = s.WormHealth}");
      if (v && v.tt === 30000 && v.hp === 150) seen = { ...v, ms: Date.now() - tA };
      else await sleep(1000);
    }
    check(`${label}.peer-sees-accepted`, !!seen, JSON.stringify(seen));
    lua(peer, DBG + "D.SHELL.setOpen(true); D.SHELL.selectTab('rules'); return true");
    await sleep(1200);
    shot(peer, `${label}-peer-rules`);
  }
  // Undo
  const un = lua(inst, DBG + "return D.AI.ui.undo()");
  await sleep(1200);
  const back = lua(inst, DBG + "local d = D.ST.doc(); local s = d and d.scheme or {}; return {tt = s.TurnTime or false, hp = s.WormHealth or false, active = D.ST.isActive()}");
  check(`${label}.undo`, un === true && back?.tt !== 30000 && back?.hp !== 150, JSON.stringify(back));
  shot(inst, `${label}-undone`);
  if (peer) {
    let gone = false;
    for (let k = 0; k < 15 && !gone; k++) {
      const v = lua(peer, "local l = wum.rules.lobby(); local d = l and l.doc; if type(d) ~= 'table' then return 'none' end; local s = d.scheme or {}; return tostring(s.TurnTime) .. '/' .. tostring(s.WormHealth)");
      gone = v !== "30000/150"; if (!gone) await sleep(1000);
    }
    check(`${label}.peer-sees-undo`, gone, "");
  }
  return true;
}

// ---------------------------------------------------------------- the stale leftover (va-27 gate r2), no LLM
// r2 (L-20261127-211649-0ea8): after the in-lobby Accept and Undo, an external client ran proposal_set and propose without a
// discard; the stored leftover's old draftRev made the host's Accept a conflict. This replays that sequence through the
// game's MCP registry (mcp.call, the registry Melange.exe --mcp forwards to), then leaves a stale leftover in place for
// the external claude -p of the next step, so that step always meets r2's state instead of only by chance.
/** The host's draft moves on (a host edit): the same document written again, which bumps its revision. */
function bumpDraft(host) {
  return lua(host, "local d, r = wum.rules.draft(); if type(d) ~= 'table' then return {ok = false, why = 'no draft'} end; local ok, nr = wum.rules.setDraft(d, {baseRev = r}); return {ok = ok and true or false, from = r, rev = nr}");
}
async function makeStaleLeftover(host, label) {
  const g0 = (await tool(host, "landsraad_get_rules", { which: "proposal" })).s;
  const ops = g0?.doc?.scheme ? [{ op: "add", path: "/scheme/TurnTime", value: 45000 }] : [{ op: "add", path: "/scheme", value: { TurnTime: 45000 } }];
  const pa = (await tool(host, "landsraad_proposal_patch", { baseRev: g0?.rev ?? 0, ops })).s;
  const b = bumpDraft(host);
  const g1 = (await tool(host, "landsraad_get_rules", { which: "proposal" })).s;
  save(`${label}.json`, { g0: g0 && { exists: g0.exists, rev: g0.rev, draftRev: g0.draftRev }, patch: pa, bump: b, g1: g1 && { exists: g1.exists, rev: g1.rev, draftRev: g1.draftRev, stale: g1.stale } });
  return { pa, b, g1 };
}
async function staleLeftover(host, guest) {
  // 1. the in-lobby Accept spent the stored proposal (before the fix it stayed, with the old draftRev)
  const g = (await tool(host, "landsraad_get_rules", { which: "proposal" })).s;
  check("stale.accept-spends-proposal", g && g.exists === false && !g.stale, JSON.stringify(g && { exists: g.exists, rev: g.rev, draftRev: g.draftRev, stale: g.stale }));
  // 2. a leftover the host's draft moved past says stale, and propose refuses it (the AI can still act on it)
  const pend0 = lua(host, DBG + "local p = D.AI.pending(); return p and p.id or 0");
  const m1 = await makeStaleLeftover(host, "stale-leftover1");
  check("stale.leftover-flagged", m1.pa?.ok && m1.b?.ok && m1.g1?.exists && m1.g1?.stale === true && m1.g1?.draftRev === m1.b.from, JSON.stringify({ patch: m1.pa?.status, bump: m1.b, g1: m1.g1 && { rev: m1.g1.rev, draftRev: m1.g1.draftRev, stale: m1.g1.stale } }));
  const sp = (await tool(host, "landsraad_propose", { title: "Stale leftover", summary: "gt-ai: must be refused" })).s;
  const pend1 = lua(host, DBG + "local p = D.AI.pending(); return p and p.id or 0");
  check("stale.propose-refused", sp?.ok === false && sp?.status === "conflict" && sp?.draftRev === m1.b.rev && pend1 === pend0, JSON.stringify(sp).slice(0, 300));
  // 3. r2's sequence: proposal_set over the leftover (no discard), propose, the host's Accept applies it
  const cur = (await tool(host, "landsraad_get_rules", { which: "proposal" })).s;
  const draft = (await tool(host, "landsraad_get_rules", { which: "draft" })).s;
  const doc = JSON.parse(JSON.stringify(draft?.doc || { format: "melange-rules-1", mode: "vanilla/FE.Scheme.Standard" }));
  doc.scheme = { ...(doc.scheme || {}), WormHealth: 75 };
  const set = (await tool(host, "landsraad_proposal_set", { doc, baseRev: cur?.rev })).s;
  const g2 = (await tool(host, "landsraad_get_rules", { which: "proposal" })).s;
  check("stale.set-starts-from-draft", set?.ok && g2?.draftRev === draft?.rev && !g2?.stale, JSON.stringify({ set: set?.status, rev: set?.rev, draftRev: g2?.draftRev, draft: draft?.rev, stale: g2?.stale }));
  const pr = (await tool(host, "landsraad_propose", { title: "75 hp", summary: "gt-ai: r2's proposal_set without a discard" })).s;
  openAiTab(host);
  await sleep(1500);
  const st = uiState(host);
  const tA = Date.now();
  const ac = lua(host, DBG + "return D.AI.ui.accept()");
  await sleep(1500);
  const after = lua(host, DBG + "local d = D.ST.doc(); local s = d and d.scheme or {}; return {hp = s.WormHealth or false, notice = D.AI.ui.S.notice and D.AI.ui.S.notice.text or false}");
  check("stale.set-accept-applied", pr?.status === "awaiting-host" && !!st?.pending && ac === true && after?.hp === 75, JSON.stringify({ propose: pr?.status, pending: st?.pending, accept: ac, after }));
  shot(host, "stale-set-accepted");
  let seen = null;
  for (let k = 0; k < 20 && !seen; k++) {
    const v = lua(guest, "local l = wum.rules.lobby(); local d = l and l.doc; return {hp = d and d.scheme and d.scheme.WormHealth or false}");
    if (v && v.hp === 75) seen = { ...v, ms: Date.now() - tA }; else await sleep(1000);
  }
  check("stale.peer-sees-set", !!seen, JSON.stringify(seen));
  const un = lua(host, DBG + "return D.AI.ui.undo()");
  await sleep(1200);
  const back = lua(host, DBG + "local d = D.ST.doc(); local s = d and d.scheme or {}; return {hp = s.WormHealth or false}");
  check("stale.undo", un === true && back?.hp !== 75, JSON.stringify(back));
  // 4. a fresh stale leftover for the external claude -p (r2's state, on purpose)
  const m2 = await makeStaleLeftover(host, "stale-leftover2");
  check("stale.leftover-for-ext", m2.pa?.ok && m2.b?.ok && m2.g1?.stale === true, JSON.stringify(m2.g1 && { rev: m2.g1.rev, draftRev: m2.g1.draftRev, stale: m2.g1.stale }));
}

// ---------------------------------------------------------------- part 2 + the match on the pair
async function externalAndMatch(host, guest, toolNames) {
  const allowed = toolNames.filter((n) => n.startsWith("landsraad_"));
  const pend0 = lua(host, DBG + "local p = D.AI.pending(); return p and p.id or 0");
  const c = runClaude(EXAMPLE, host, "example", allowed);
  save("claude-example-summary.json", c);
  check("ext.claude-mcp-connected", (c.mcp || []).some((s) => s.name === "melange" && s.status === "connected"), JSON.stringify(c.mcp));
  check("ext.claude-used-tools", c.calls.some((n) => /landsraad_propose$/.test(n)) && c.calls.some((n) => /proposal_(patch|set)$/.test(n)), c.calls.join(","));
  check("ext.claude-exit", c.exit === 0 && c.result && !c.result.is_error, `exit ${c.exit}, cost ${c.result?.cost}, turns ${c.result?.turns}`);
  openAiTab(host);
  await sleep(1500);
  const st = uiState(host);
  check("ext.proposal-card", !!st?.pending && st.pending.id !== pend0, JSON.stringify(st?.pending));
  shot(host, "ext-card");
  if (!st?.pending) return false;
  const prop = lua(host, DBG + "local p = D.AI.pending(); return p and p.doc");
  save("ext-proposal-doc.json", prop);
  const tA = Date.now();
  const ac = lua(host, DBG + "return D.AI.ui.accept()");
  await sleep(1500);
  const hostDoc = lua(host, "local l = wum.rules.lobby(); local d = l and l.doc; return {hash16 = l and l.hash16 or false, hp = d and d.scheme and d.scheme.WormHealth or false}");
  check("ext.accept", ac === true, JSON.stringify(hostDoc));
  shot(host, "ext-accepted");
  let peer = null;
  for (let k = 0; k < 20 && !peer; k++) {
    const v = lua(guest, "local l = wum.rules.lobby(); local d = l and l.doc; return {hash16 = l and l.hash16 or false, ack = l and l.ourAck or false, hp = d and d.scheme and d.scheme.WormHealth or false}");
    if (v && v.hp === 50) peer = { ...v, ms: Date.now() - tA }; else await sleep(1000);
  }
  check("ext.peer-sees-rules", !!peer, JSON.stringify(peer));
  check("ext.hash16-equal", !!peer && !!hostDoc?.hash16 && peer.hash16 === hostDoc.hash16, `host ${hostDoc?.hash16} guest ${peer?.hash16} ack ${peer?.ack}`);
  lua(guest, DBG + "D.SHELL.setOpen(true); D.SHELL.selectTab('weapons'); return true");
  await sleep(1200);
  shot(guest, "ext-peer-weapons");
  lua(guest, DBG + "D.SHELL.setOpen(false); return true");
  lua(host, DBG + "D.SHELL.setOpen(false); return true");
  return true;
}

async function matchPlay(host, guest, { maxTurns = 8 } = {}) {
  const insts = [host, guest];
  const table = [];
  const stOf = async (i) => (await tool(i, "test_state")).s;
  // the match must be running on both
  let s0;
  for (let k = 0; k < 60; k++) {
    try { s0 = { [host]: await stOf(host), [guest]: await stOf(guest) }; } catch { s0 = null; }
    if (s0 && s0[host]?.phase === "match" && s0[guest]?.phase === "match" && s0[host]?.turn >= 1) break;
    await sleep(2000);
  }
  save("match-state0.json", s0);
  const hps = (s0?.[host]?.worms || []).map((w) => w.hp);
  check("match.worms-50hp", hps.length > 0 && hps.every((h) => h === 50), hps.join(","));
  let lastTurn = -1, airAt = null, fails = 0;
  const tEnd = Date.now() + 9 * 60000;
  while (table.length < maxTurns && Date.now() < tEnd) {
    let s;
    try { s = { [host]: await stOf(host), [guest]: await stOf(guest) }; } catch (e) { say("test_state failed", e.message); if (++fails > 5) break; await sleep(2000); continue; }
    const active = insts.find((i) => s[i].canAct);
    if (!active || s[active].turn === lastTurn) { await sleep(800); continue; }
    const a = s[active];
    const inv = (a.inventory || []).map((x) => x.name);
    const nonMelee = inv.filter((n) => !MELEE.has(n));
    const air = inv.filter(isAir);
    const row = { turn: a.turn, team: a.team, active, teamTurn: Math.ceil(a.turn / 2), inventory: inv, melee: inv.filter((n) => MELEE.has(n)), nonMelee, air, hp: (a.worms || []).map((w) => w.hp) };
    if (air.length && airAt === null) airAt = row.turn;
    // play: a melee weapon (the prod) ends the turn; a skip when Skip Go is free
    const before = a.turn;
    let r;
    if (inv.includes("kUtilitySkipGo")) r = await tool(active, "test_skip_turn");
    else r = await tool(active, "test_fire", { weapon: 11, aimUpMs: 0, aimDownMs: 0, fireMs: 150 });
    row.action = inv.includes("kUtilitySkipGo") ? "skip" : "prod";
    row.actionError = r.isError ? r.text.slice(0, 120) : null;
    const other = insts.find((i) => i !== active);
    const ro = await tool(other, "test_fire", { weapon: 11 });
    row.otherRefused = ro.isError;
    lastTurn = before;
    let advanced = false;
    for (const end = Date.now() + 75000; Date.now() < end;) {
      await sleep(1500);
      try { const x = await stOf(host), y = await stOf(guest); if (x.turn > before && y.turn > before) { advanced = true; break; } } catch { /* retry */ }
    }
    row.advanced = advanced;
    table.push(row);
    say("turn", JSON.stringify(row));
    if (!advanced) break;
    if (airAt !== null && table.length >= 5 && table.filter((t) => t.air.length).length >= 2) break;
  }
  const sEnd = { [host]: await stOf(host), [guest]: await stOf(guest) };
  const dh = sEnd[host].turnDigests || [], dg = sEnd[guest].turnDigests || [];
  const digests = dh.map((d) => ({ turn: d.turn, [host]: d.digest, [guest]: dg.find((x) => x.turn === d.turn)?.digest, equal: d.digest === dg.find((x) => x.turn === d.turn)?.digest }));
  save("match-table.json", { table, digests, airAt });
  // the table as text
  save("match-table.txt", table.map((t) => `turn ${t.turn} team ${t.team} (${t.active}) action ${t.action}${t.actionError ? " ERR " + t.actionError : ""} | melee ${t.melee.join(" ")} | non-melee ${t.nonMelee.join(" ") || "-"} | hp ${t.hp.join(",")}`).join("\n"));
  // Delays count each team's own turns ("delay 3" greys a weapon for that team's first 3 turns), so "melee only for 3
  // turns, then airstrikes" means: team turns 1-3 (match turns 1-6 with two teams) no kWeapon* but the four melee ones,
  // and airstrikes in the active inventory from team turn 4. Utilities (kUtility*) are listed in the table, not judged.
  const early = table.filter((t) => t.teamTurn <= 3), t4 = table.filter((t) => t.teamTurn === 4);
  check("match.team-turns1-3-melee-only", early.length >= 3 && early.every((t) => t.nonMelee.filter((n) => /^kWeapon/.test(n)).length === 0 && t.melee.length > 0), early.map((t) => `${t.turn}/${t.teamTurn}:${t.nonMelee.filter((n) => /^kWeapon/.test(n)).join("+") || "melee"}`).join(" "));
  check("match.airstrikes-from-team-turn-4", airAt !== null && t4.length > 0 && t4.every((t) => t.air.length > 0) && early.every((t) => t.air.length === 0), `first airstrike at match turn ${airAt} (team turn ${airAt ? Math.ceil(airAt / 2) : "-"}); team-turn-4 rows ${t4.map((t) => `${t.turn}:${t.air.length}`).join(" ")}`);
  check("match.both-peers-acted-only-on-own-turn", table.every((t) => t.otherRefused), "");
  check("match.digests-equal", digests.length >= table.length && digests.every((d) => d.equal), digests.map((d) => `${d.turn}:${d.equal}`).join(" "));
  return table;
}

// ---------------------------------------------------------------- the API backend: a Messages API replay
function startReplay(dummyKey) {
  const sent = new Map();
  const reqLog = `${OUT}/replay.jsonl`;
  const usage = { input_tokens: 1200, output_tokens: 120, cache_read_input_tokens: 2000, cache_creation_input_tokens: 400 };
  const msg = (content, stop) => `{"id":"msg_gtai","type":"message","role":"assistant","model":"${MODEL}","content":${content},"stop_reason":"${stop}","stop_sequence":null,"usage":${JSON.stringify(usage)}}`;
  const srv = http.createServer((req, res) => {
    let body = ""; req.setEncoding("utf8"); req.on("data", (c) => (body += c));
    req.on("end", () => {
      let j = null; try { j = JSON.parse(body); } catch { /* bad */ }
      const msgs = j?.messages || [];
      const assistants = msgs.filter((m) => m.role === "assistant").length;
      const keyOk = req.headers["x-api-key"] === dummyKey;
      const rec = { path: req.url, n: assistants, key: keyOk ? "dummy" : "other", model: j?.model, effort: j?.output_config?.effort, tools: (j?.tools || []).map((t) => t.name).length, landsraadTools: (j?.tools || []).filter((t) => /^landsraad_/.test(t.name)).length, keyInBody: SECRET_RE.test(body) };
      const reply = (status, text) => { res.writeHead(status, { "content-type": "application/json" }); res.end(text); fs.appendFileSync(reqLog, JSON.stringify({ ...rec, status, reply: text.slice(0, 160) }) + "\n"); };
      if (req.method !== "POST" || req.url !== "/v1/messages") return reply(404, "{}");
      if (!keyOk) return reply(401, `{"type":"error","error":{"type":"authentication_error","message":"invalid x-api-key"}}`);
      const last = msgs[msgs.length - 1];
      const results = Array.isArray(last?.content) ? last.content.filter((b) => b.type === "tool_result") : [];
      const resText = (r) => (typeof r?.content === "string" ? r.content : (r?.content || []).map((b) => b.text || "").join(""));
      if (assistants === 0) return reply(200, msg(`[{"type":"text","text":"Reading the proposal."},{"type":"tool_use","id":"toolu_gtai_1","name":"landsraad_get_rules","input":{"which":"proposal"}}]`, "tool_use"));
      if (assistants === 1) {
        let doc = null, rev = 0; try { const o = JSON.parse(resText(results[0])); doc = o.doc; rev = o.rev || 0; } catch { /* default */ }
        const ops = doc && doc.scheme ? [{ op: "add", path: "/scheme/WormHealth", value: 50 }, { op: "add", path: "/scheme/TurnTime", value: 30000 }] : [{ op: "add", path: "/scheme", value: { WormHealth: 50, TurnTime: 30000 } }];
        return reply(200, msg(JSON.stringify([{ type: "tool_use", id: "toolu_gtai_2", name: "landsraad_proposal_patch", input: { baseRev: rev, ops } }]), "tool_use"));
      }
      if (assistants === 2) return reply(200, msg(JSON.stringify([{ type: "tool_use", id: "toolu_gtai_3", name: "landsraad_propose", input: { title: "Replay: 50 hp, 30 s turns", summary: "Worms start with 50 health; turns last 30 seconds." } }]), "tool_use"));
      return reply(200, msg(JSON.stringify([{ type: "text", text: "Proposed: 50 hp worms and 30 s turns. It waits for the host." }]), "end_turn"));
    });
  });
  return new Promise((res) => srv.listen(0, "127.0.0.1", () => res({ srv, port: srv.address().port, reqLog })));
}

// ---------------------------------------------------------------- parts
// --steps mcp,sec,lobby,ext,match picks steps (default all); --reuse <lease> continues in a live lobby of that lease
// (no deploy, launch or lobby flows); --keep leaves the lease running at the end (for a later --reuse).
const STEPS = new Set((opt("steps", "mcp,sec,lobby,stale,ext,match")).split(","));
const REUSE = opt("reuse", null), KEEP = argv.includes("--keep");
// the instance of the local and api parts: W, or a list tried in turn ("W,B") when W is busy (any idle instance works solo)
const SOLOS = opt("inst", "W").toUpperCase().split(",");
const WITH_LOCAL = argv.includes("--with-local"); // api: run the local prompt steps first in the same lease
let SOLO = SOLOS[0];
async function leaseSolo(purpose) {
  const end = Date.now() + WAIT_LEASE_MIN * 60000;
  for (;;) {
    for (const i of SOLOS) {
      const r = pt(["lease", "--inst", i, "--guards", "on", "--max-minutes", "45", "--agent", "gt-ai", "--purpose", purpose, "--wait", "20"], { timeout: 40 });
      if (r.ok) { LEASE = r.lease.id; SOLO = i; say("lease", LEASE, i); save("lease.json", r); return; }
      say(`lease ${i} busy`, (r.reasons || []).join("; ").slice(0, 160));
    }
    if (Date.now() > end) throw new Error(`no solo lease on ${SOLOS.join(",")} within ${WAIT_LEASE_MIN} min`);
    await sleep(15000);
  }
}
async function runNet() {
  if (REUSE) { LEASE = REUSE; say("reusing lease", LEASE); }
  const [A, B] = opt("pair", "A,B").toUpperCase().split(","); // the host first (A or C), the joiner second (B or D)
  if (!REUSE) await lease(["--inst", `${A},${B}`, "--guards", "on,matchStarted"], "gt-ai net: MCP, security, in-lobby prompt, external claude -p, match_play");
  let keep = KEEP;
  try {
    if (!REUSE) {
      deploy("net");
      launch(A); launch(B);
      for (const i of [A, B]) { const b = flow("boot", i); if (!b.ok) throw new Error(`boot ${i}`); }
      for (const i of [A, B]) { let r = flow("net-boot", i); if (!r.ok) r = flow("net-boot", i); if (!r.ok) throw new Error(`net-boot ${i}`); }
      if (!flow("net-host", A).ok) throw new Error("net-host");
      await sleep(3000);
      if (!flow("net-join", B).ok) throw new Error("net-join");
      await sleep(3000);
      shot(A, "lobby"); shot(B, "lobby");
    }
    let names = [...manifestTools(), ...TEST_TOOLS];
    if (STEPS.has("mcp")) names = (await partMcp(A)).names;
    if (STEPS.has("sec")) await partSecurityPair(A, B);
    if (STEPS.has("lobby")) await lobbyPrompt(A, B, "lobby-net");
    if (STEPS.has("stale")) await staleLeftover(A, B);
    if (STEPS.has("ext")) await externalAndMatch(A, B, names);
    if (STEPS.has("match")) {
      keep = false;
      // ready and start the match (the joiner first: the host's ready starts the countdown)
      const rb = flow("ready", B), ra = flow("ready", A);
      check("match.ready", rb.ok && ra.ok, `${rb.failed?.why || ""} ${ra.failed?.why || ""}`);
      await matchPlay(A, B);
      pt(["grab", "--lease", LEASE, "--inst", A, "--label", "match-end"], { timeout: 90 });
      const d = pt(["desync", "--lease", LEASE, "--turns", "3"], { timeout: 120 });
      save("desync.json", d);
      check("match.pt-desync", d.verdict === "PASS", `${d.verdict} failed ${JSON.stringify(d.failed || [])} ${JSON.stringify((d.checks || []).filter((c) => !c.pass)).slice(0, 300)}`);
    }
    pt(["collect", "--lease", LEASE, "--scenario", "landsraad-prompt-net"], { timeout: 120 });
  } catch (e) { check("net.flow", false, e.stack || e.message); } finally { if (!keep) release(); else say("lease kept", LEASE); }
  if (keep) LEASE_KEPT = true;
}
let LEASE_KEPT = false;

async function toLocalMenu(inst) {
  const b = flow("boot", inst); if (!b.ok) throw new Error("boot");
  keys(inst, "key RETURN;wait 3000"); // Local Game: no attract demo here
  await sleep(1500);
}

// The local prompt steps on a booted solo game in the Local Game menu (Claude Code found: the claude-code backend).
async function localSteps() {
  shot(SOLO, "local-menu");
  let s; // the first status() starts the Claude Code detection ("checking"): ask again until it is done
  for (let k = 0; k < 12; k++) { s = lua(SOLO, "local s = wum.ai.status(); return {backend = s.backend, reason = s.reason or false, model = s.model, claude = s.claude and s.claude.found or false, version = s.claude and s.claude.version or false}"); if (s && s.reason !== "checking") break; await sleep(1500); }
  save("ai-status-local.json", s);
  check("local.status-claude-code", s?.backend === "claude-code", JSON.stringify(s));
  await lobbyPrompt(SOLO, null, "lobby-local");
}

async function runLocal() {
  await leaseSolo("gt-ai local: in-lobby prompt (claude-code), no peer");
  try {
    deploy("solo");
    launch(SOLO);
    await toLocalMenu(SOLO);
    await localSteps();
    pt(["collect", "--lease", LEASE, "--scenario", "landsraad-prompt-local"], { timeout: 120 });
  } catch (e) { check("local.flow", false, e.stack || e.message); } finally { release(); }
}

async function runApi() {
  const dummy = process.env.GTAI_DUMMY; // set by the re-exec below; never written anywhere but the instance ini
  const invalid = `sk-ant-api03-gtai${crypto.randomBytes(20).toString("hex")}`;
  const rp = await startReplay(dummy);
  say("replay listening", rp.port);
  await leaseSolo("gt-ai api: Messages API replay, invalid key, secrets");
  const iniFile = `${instDir(cfg, SOLO)}/Melange.ini`;
  try {
    deploy("solo", ["AI.Backend=auto", `AI.DevApiBase=http://127.0.0.1:${rp.port}`], ["AI.ApiKey=env:GTAI_DUMMY"]);
    // Claude Code hidden from the game: no ~\.local\bin in PATH and a USERPROFILE without it. With --with-local the game
    // starts normally instead, and the local prompt steps (which need Claude Code) run first.
    const prof = `${OUT}/profile`; fs.mkdirSync(prof, { recursive: true });
    const PATH = (process.env.PATH || process.env.Path || "").split(";").filter((p) => !/\.local[\\/]bin/i.test(p) && !/claude/i.test(p)).join(";");
    if (WITH_LOCAL) launch(SOLO); else launch(SOLO, { Path: PATH, USERPROFILE: prof.replace(/\//g, "\\") });
    await toLocalMenu(SOLO);
    if (WITH_LOCAL) await localSteps();
    const status = async () => {
      let v;
      for (let k = 0; k < 10; k++) { v = lua(SOLO, "local s = wum.ai.status(); return {backend = s.backend, reason = s.reason or false, apiKey = s.apiKey, claude = s.claude and s.claude.found or false, path = s.claude and s.claude.path or false, checking = s.checking or false}"); if (v && !v.checking && v.reason !== "checking") break; await sleep(1500); }
      return v;
    };
    let s = await status();
    save("ai-status.json", { hidden: !WITH_LOCAL, launchPathHasLocalBin: /\.local[\\/]bin/i.test(PATH), status: s });
    if (!WITH_LOCAL) check("api.auto-picks-api-with-claude-hidden", s?.backend === "api" && s?.claude === false && s?.apiKey === "set", JSON.stringify(s));
    if (s?.backend !== "api") {
      // Claude Code is found (or could not be hidden from this launch): force the Messages API backend
      await rpc(SOLO, "ini.set", { section: "AI", key: "Backend", value: "api" });
      await sleep(1500);
      s = await status();
      save("ai-status-forced.json", s);
      check("api.backend-api-forced", s?.backend === "api" && s?.apiKey === "set", JSON.stringify(s));
    }
    // Oasis masks the key
    const ig = await rpc(SOLO, "ini.get", {});
    const k = (ig.keys || []).find((x) => x.section === "AI" && x.key === "ApiKey");
    save("ini-get-ai.json", { key: k, textLine: (ig.text || "").split(/\r?\n/).filter((l) => /^ApiKey/i.test(l)) });
    check("sec.oasis-masks-key", k?.current === "********" && !SECRET_RE.test(ig.text || ""), JSON.stringify(k));
    // the replay job
    openAiTab(SOLO);
    await sleep(1200);
    typeText(SOLO, "Give every worm 50 health and make turns 30 seconds");
    const off = logSize(SOLO);
    const a = await clickAsk(SOLO);
    // the replay answers in milliseconds: the job may be over (a proposal or a result) before the first look
    check("api.ask-started", !!(a?.job || a?.pending || a?.result), JSON.stringify(a).slice(0, 200));
    const j = await waitJob(SOLO, { sec: 90, label: "api", from: a?.at });
    const lg = gameLogSince(SOLO, off);
    save("api-log.txt", lg.split("\n").filter((l) => /\[ai\]/.test(l)).join("\n"));
    const reqs = fs.existsSync(rp.reqLog) ? fs.readFileSync(rp.reqLog, "utf8").trim().split("\n").map((l) => JSON.parse(l)) : [];
    check("api.via-messages-api", /\[ai\] job \d+: started on the Messages API/.test(lg) && reqs.length >= 4 && reqs.every((r) => r.key === "dummy" && !r.keyInBody), `${reqs.length} requests; ${JSON.stringify(reqs.map((r) => [r.n, r.status, r.landsraadTools]))}`);
    check("api.proposal-card", !!j.st?.pending, JSON.stringify(j.st?.pending));
    shot(SOLO, "api-card");
    if (j.st?.pending) {
      const ac = lua(SOLO, DBG + "return D.AI.ui.accept()");
      await sleep(1000);
      const d = lua(SOLO, DBG + "local d = D.ST.doc(); local s = d and d.scheme or {}; return {hp = s.WormHealth or false, tt = s.TurnTime or false}");
      check("api.accept-applied", ac === true && d?.hp === 50 && d?.tt === 30000, JSON.stringify(d));
      shot(SOLO, "api-accepted");
    }
    // the invalid key against the real API: an error in the UI, no crash
    await rpc(SOLO, "ini.set", { section: "AI", key: "DevApiBase", value: "" });
    const sk = await rpc(SOLO, "ini.set", { section: "AI", key: "ApiKey", value: invalid });
    say("ini.set ApiKey", JSON.stringify(sk));
    await sleep(1500);
    lua(SOLO, DBG + "D.AI.ui.dismiss(); return true");
    typeText(SOLO, "Make turns 45 seconds");
    const off2 = logSize(SOLO);
    const a2 = await clickAsk(SOLO);
    const j2 = await waitJob(SOLO, { sec: 90, label: "invalid-key", from: a2?.at });
    const lg2 = gameLogSince(SOLO, off2);
    save("api-invalid-log.txt", lg2.split("\n").filter((l) => /\[ai\]/.test(l)).join("\n"));
    const r2 = j2.st?.result;
    // the real API refuses the key in about 0.2 s: the job may be over before the first look
    check("api.invalid-key-error", !!(a2?.job || a2?.result) && r2 && r2.ok === false && r2.reason === "auth" && !!j2.st?.notice && alive(infoOf(SOLO).pid) && /\[ai\] job \d+: Messages API, /.test(lg2),
      `${JSON.stringify(r2)} notice ${j2.st?.notice}`);
    shot(SOLO, "api-invalid-key");
    // a log export (the in-game Save logs contents) for the secret scan
    const zip = `${OUT}/export.zip`.replace(/\//g, "\\");
    pt(["verb", "--lease", LEASE, "--inst", SOLO, `savelogs ${zip}`], { timeout: 120 });
    for (let k2 = 0; k2 < 30 && !fs.existsSync(zip); k2++) await sleep(1000);
    await sleep(2000);
    if (fs.existsSync(zip)) {
      fs.mkdirSync(`${OUT}/export`, { recursive: true });
      try { execFileSync("powershell.exe", ["-NoProfile", "-Command", `Expand-Archive -Force -LiteralPath '${zip}' -DestinationPath '${OUT.replace(/\//g, "\\")}\\export'`]); } catch (e) { say("unzip failed", e.message); }
    }
    check("sec.export-made", fs.existsSync(zip), zip);
    // the game's logs and events: no key text
    const info = infoOf(SOLO);
    const logRoots = [G.melangeLog(cfg, SOLO), `${instDir(cfg, SOLO)}/Melange/logs-va`, `${OUT}/export`, `${G.dataDir(cfg, SOLO)}/Net_${info?.pid}.log`];
    const hits = scanSecrets(logRoots);
    check("sec.no-key-in-logs-events-export", hits.length === 0, hits.join(",") || `scanned ${logRoots.length} roots`);
    pt(["collect", "--lease", LEASE, "--scenario", "landsraad-prompt-api"], { timeout: 120 });
  } catch (e) { check("api.flow", false, e.stack || e.message); } finally {
    release();
    rp.srv.close();
  }
  await sleep(3000);
  const ini = fs.readFileSync(iniFile, "utf8");
  check("sec.ini-key-removed-after-run", !/^\s*ApiKey\s*=\s*\S/im.test(ini) && !SECRET_RE.test(ini), (ini.match(/^\s*ApiKey.*$/im) || ["no ApiKey line"])[0].replace(/=.*/, "=<value>"));
}

// ---------------------------------------------------------------- main
const run = { net: runNet, local: runLocal, api: runApi }[part];
if (part === "api" && !process.env.GTAI_DUMMY) {
  // the deploy reads the dummy key from the environment (pt deploy --secret ... =env:VAR): re-exec with it set
  const dummy = `sk-ant-gtai-${crypto.randomBytes(12).toString("hex")}`;
  const r = spawnSync(NODE, [fileURLToPath(import.meta.url), ...argv], { stdio: "inherit", env: { ...process.env, GTAI_DUMMY: dummy } });
  process.exit(r.status ?? 1);
}
try { await run(); } catch (e) { check(`${part}.error`, false, e.stack || e.message); }
// the run's own evidence must not carry key text either
// (and pt's run folder, after collect; Melange.ini.before is pt's restore backup of the instance ini, never evidence)
const evHits = scanSecrets([OUT, ...(LEASE ? [`${cfg.state}/runs/${LEASE}`] : [])]).filter((p) => !/[\\/]profile[\\/]/.test(p) && !/Melange\.ini\.before$/.test(p));
check("sec.no-key-in-evidence", evHits.length === 0, evHits.join(","));
if (LEASE && !LEASE_KEPT) {
  const v = pt(["verdict", "--lease", LEASE, "--scenario", `landsraad-prompt-${part}`, ...checks.flatMap((c) => ["--check", `${c.name}=${c.pass ? "pass" : "fail"}:${c.detail.replace(/[\r\n]/g, " ").slice(0, 200)}`]), "--finish"], { timeout: 120 });
  save("verdict.json", v);
  say("verdict", v.pass, (v.problems || []).join("; "));
}
save("checks.json", checks);
const failed = checks.filter((c) => !c.pass);
console.log(JSON.stringify({ ok: failed.length === 0, part, tag: TAG, lease: LEASE, out: OUT, failed: failed.map((c) => c.name), checks: checks.length }));
process.exit(failed.length ? 1 : 0);
