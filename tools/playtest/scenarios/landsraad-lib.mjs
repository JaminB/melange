// Shared helpers of the Landsraad game tests (landsraad-config.mjs, landsraad-weapons.mjs): run pt commands, read
// their JSON, drive the Landsraad panel, record checks. Every scenario step is a pt command, so a person can rerun any
// step by hand; nothing here kills a game except the solo relaunch (killSolo), which is how a solo lease starts a fresh
// match without pressing Quit.
//
// Driving the Landsraad panel. On this machine real input does not reach the games (another program holds the
// foreground, and posted mouse input never moves the frontend cursor), so the scenarios use a TEST COPY of the plugin
// (makeTestCopy) that differs from the shipped mod/client/init.lua in two places only:
//  - the panel's own key handler (the function registered for melange.input.key) is also stored in the global
//    LANDSRAAD_KEY, so `key("DOWN")` runs exactly the code a real key press runs (the tab's key map, Ctrl+Tab, Ctrl+Z);
//  - the panel's namespaces are exposed as LANDSRAAD_DBG for the steps that have no key route (the Rules tab's
//    steppers, the mode cards, the "Use these rules" switch): `stepField` calls what a stepper click calls
//    (ST.setField(name, ST.stepValue(field, value, dir))), `pickMode` what a card click calls (ST.pickMode).
// The copy is never committed anywhere; it is built from the plugin worktree at every run.
import fs from "node:fs";
import path from "node:path";
import { execFile, spawn } from "node:child_process";
import { fileURLToPath } from "node:url";

export const HERE = path.dirname(fileURLToPath(import.meta.url));
export const PT = path.resolve(HERE, "..", "pt.mjs");
export const NODE = process.execPath;
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
export const log = (...m) => process.stderr.write(`[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}\n`);

/** Runs `node pt.mjs <args>` and returns the JSON object of its last stdout line ({ok:false, error} when none). */
export function pt(args, { timeoutSec = 300, quiet = false } = {}) {
  const a = [...args];
  if (!a.includes("--timeout")) a.push("--timeout", String(Math.min(540, timeoutSec)));
  return new Promise((resolve) => {
    execFile(NODE, [PT, ...a], { maxBuffer: 64 << 20, timeout: (timeoutSec + 30) * 1000, windowsHide: true }, (err, stdout) => {
      const last = String(stdout || "").trim().split("\n").pop();
      let j;
      try { j = JSON.parse(last); } catch { j = { ok: false, error: `no JSON from pt ${args[0]}: ${String(err?.message || last).slice(0, 300)}` }; }
      if (!quiet) log(`pt ${args.slice(0, 3).join(" ")} -> ok=${j.ok}${j.ok ? "" : " " + String(j.error || j.why || j.failed?.why || "").slice(0, 200)}`);
      resolve(j);
    });
  });
}

/** Lua in a game (Oasis lua.eval). Returns the decoded value, or throws with the Lua error. */
export async function lua(lease, inst, code, { mod = "landsraad", target } = {}) {
  const args = ["lua", "--lease", lease, "--inst", inst];
  if (target) args.push("--target", target); else if (mod) args.push("--mod", mod);
  args.push(code);
  // a loaded box sometimes leaves one call unanswered (Oasis: "no answer within 15000 ms"): try again, twice
  let r;
  for (let k = 0; k < 3; k++) {
    r = await pt(args, { timeoutSec: 60, quiet: true });
    if (r.ok || !/no answer within|ECONNRESET|socket hang up/i.test(String(r.error || ""))) break;
    log(`lua on ${inst}: no answer, retrying`);
  }
  if (!r.ok) throw new Error(`lua on ${inst}: ${String(r.text || r.error || "").slice(0, 400)}`);
  return r.value;
}
/** Like lua() but returns {ok, value|error} instead of throwing. */
export async function luaTry(lease, inst, code, opt) {
  try { return { ok: true, value: await lua(lease, inst, code, opt) }; } catch (e) { return { ok: false, error: String(e.message || e) }; }
}

/** One automation verb; returns its log lines. */
export async function verb(lease, inst, text) {
  const r = await pt(["verb", "--lease", lease, "--inst", inst, text], { timeoutSec: 60, quiet: true });
  return r.lines || [];
}
/** Automation keys (DirectInput: the game, never a mod's panel). */
export const keys = (lease, inst, seq) => pt(["keys", "--lease", lease, "--inst", inst, "--seq", seq], { timeoutSec: 120, quiet: true });
export async function mark(lease, inst) { return (await pt(["logs", "--lease", lease, "--inst", inst, "--mark"], { quiet: true })).mark; }
/** Log lines since a mark: src melange (Melange.log), events (jsonl, records) or net (Net_*.log). */
export async function logs(lease, inst, { since, src = "melange", grep, cat, mod, limit = 2000 } = {}) {
  const a = ["logs", "--lease", lease, "--inst", inst, "--src", src, "--limit", String(limit)];
  if (since) a.push("--since", since);
  if (grep) a.push("--grep", grep);
  if (cat) a.push("--cat", cat);
  if (mod) a.push("--mod", mod);
  const r = await pt(a, { quiet: true });
  return { lines: r.lines || [], records: r.records || [] };
}
export async function grab(lease, inst, label, via = "docshot") {
  const r = await pt(["grab", "--lease", lease, "--inst", inst, "--label", label, "--via", via], { timeoutSec: 60, quiet: true });
  return r.file || r.shot || null;
}

/** "HH:MM:SS.mmm" at the start of a Melange.log line -> ms since midnight (null when none). */
export function lineMs(l) {
  const m = /(\d\d):(\d\d):(\d\d)\.(\d{3})/.exec(String(l));
  return m ? ((+m[1] * 60 + +m[2]) * 60 + +m[3]) * 1000 + +m[4] : null;
}

// ---------------------------------------------------------------- checks and the verdict
export class Checks {
  constructor(scenario) { this.scenario = scenario; this.list = []; this.facts = {}; }
  add(name, pass, detail) {
    const d = typeof detail === "string" ? detail : JSON.stringify(detail);
    this.list.push({ name, pass: !!pass, detail: d });
    log(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${d.slice(0, 300)}`);
    return !!pass;
  }
  fact(k, v) { this.facts[k] = v; }
  /** pt verdict --check args (detail without '=' trouble: pt splits at the first '=' and ':'). */
  args() { return this.list.flatMap((c) => ["--check", `${c.name}=${c.pass ? "pass" : "fail"}:${c.detail.replace(/\s+/g, " ").slice(0, 400)}`]); }
  get pass() { return this.list.length > 0 && this.list.every((c) => c.pass); }
}

/** Writes the run's checks: the facts file next to the verdict, then pt verdict (after the release). */
export async function finish(lease, checks, { evDir } = {}) {
  const v = await pt(["verdict", "--lease", lease, "--scenario", checks.scenario, ...checks.args(), "--finish"], { timeoutSec: 120 });
  const out = { scenario: checks.scenario, lease, pass: checks.pass && v.ok !== false, checks: checks.list, facts: checks.facts, verdict: v };
  if (evDir) { fs.mkdirSync(evDir, { recursive: true }); fs.writeFileSync(path.join(evDir, `${checks.scenario}-${lease}.json`), JSON.stringify(out, null, 1)); }
  return out;
}

// ---------------------------------------------------------------- the Landsraad test copy
/** Builds the test copy of plugins/landsraad/mod (from a worktree or a mod folder) into outDir; returns outDir. */
export function makeTestCopy(src, outDir) {
  const mod = fs.existsSync(path.join(src, "spice.json")) ? src : path.join(src, "plugins", "landsraad", "mod");
  if (!fs.existsSync(path.join(mod, "spice.json"))) throw new Error(`no Landsraad mod in ${src}`);
  fs.rmSync(outDir, { recursive: true, force: true });
  fs.cpSync(mod, outDir, { recursive: true });
  const f = path.join(outDir, "client", "init.lua");
  let s = fs.readFileSync(f, "utf8");
  const nl = s.includes("\r\n") ? "\r\n" : "\n";
  const open = 'wum.events.on("melange.input.key", U.guard("main.key", function(p)';
  if (s.split(open).length !== 2) throw new Error("the key handler anchor is not unique in init.lua (the plugin changed: update makeTestCopy)");
  const i = s.indexOf(open), close = nl + "  end))", j = s.indexOf(close, i);
  if (j < 0) throw new Error("the end of the key handler was not found");
  s = s.slice(0, i) + "local function __mainKey(p)" + s.slice(i + open.length, j) + nl + "  end" + nl +
    "  LANDSRAAD_KEY = __mainKey" + nl + '  wum.events.on("melange.input.key", U.guard("main.key", __mainKey))' + s.slice(j + close.length);
  s = s.trimEnd() + nl + "-- TEST COPY (pt scenarios only, never shipped): the panel's key handler and namespaces for pt lua" + nl +
    "LANDSRAAD_DBG = {U = U, CFG = CFG, ST = ST, W = W, SHELL = SHELL, WPN = WPN, LOBBY = LOBBY, MAIN = MAIN}" + nl;
  fs.writeFileSync(f, s);
  return outDir;
}

/** Lua snippets over the test copy (each returns JSON text through wum.json). */
export const LS = {
  state: "local D=LANDSRAAD_DBG local d=D.ST.doc() return wum.json.encode({open=D.SHELL.isOpen(), tab=D.SHELL.tab, mode=d.mode, rev=D.ST.rev(), active=D.ST.isActive(), readonly=D.ST.readonly(), scheme=d.scheme, weapons=d.weapons, mods=d.mods})",
  open: "local D=LANDSRAAD_DBG D.SHELL.setOpen(true) return D.SHELL.isOpen()",
  close: "local D=LANDSRAAD_DBG D.SHELL.setOpen(false) return D.SHELL.isOpen()",
  /** n key presses through the panel's own key handler (the same function a real key press runs). */
  keys: (list) => `local out={} for _,k in ipairs(${luaList(list)}) do local p={down=true} for part in string.gmatch(k, "[^+]+") do if part=="CTRL" then p.ctrl=true elseif part=="SHIFT" then p.shift=true else p.key=part end end LANDSRAAD_KEY(p) out[#out+1]=LANDSRAAD_DBG.SHELL.tab end return wum.json.encode({tab=LANDSRAAD_DBG.SHELL.tab, sel=LANDSRAAD_DBG.WPN.selected and LANDSRAAD_DBG.WPN.selected() or nil})`,
  /** A Rules-tab stepper clicked n times (dir -1 or 1): what the stepper's click handler runs. */
  step: (name, dir, n) => `local ST=LANDSRAAD_DBG.ST local seen={} for i=1,${n} do local f=ST.field("${name}") ST.setField("${name}", ST.stepValue(f, ST.fieldState("${name}").value, ${dir})) seen[#seen+1]=ST.fieldState("${name}").value end return wum.json.encode(seen)`,
  pickMode: (id) => `local ST=LANDSRAAD_DBG.ST local ok,why=ST.pickMode("${id}") return wum.json.encode({ok=ok, why=why, mode=ST.modeId()})`,
  setActive: (on) => `local ST=LANDSRAAD_DBG.ST ST.setActive(${on ? "true" : "false"}) return ST.isActive()`,
  cleanDraft: 'local ok,why=wum.rules.setDraft({format="melange-rules-1",mode="vanilla/FE.Scheme.Standard"}) LANDSRAAD_DBG.ST.sync() LANDSRAAD_DBG.ST.setActive(false) return wum.json.encode({ok=ok, why=why, active=LANDSRAAD_DBG.ST.isActive()})',
};
function luaList(list) { return "{" + list.map((k) => JSON.stringify(k)).join(",") + "}"; }

// ---------------------------------------------------------------- core rules lines
/** The [rules] lines of a Melange.log slice that a scenario reads. */
export function rulesFacts(lines) {
  const out = { applied: [], frozen: [], published: [], agreed: [], waiting: [], noRules: [], checks: [], restored: [], mismatch: [], cleared: [] };
  for (const l of lines) {
    let m;
    if ((m = /\[rules\] applied (\w{16}) \(([^,]+), (\d+) overrides\) to GM\.SchemeData; scheme fnv (\w+)/.exec(l))) out.applied.push({ hash16: m[1], mode: m[2], overrides: +m[3], fnv: m[4], ms: lineMs(l) });
    else if ((m = /\[rules\] (?:lobby: )?frozen (\w{16}) \(([^,)]+)/.exec(l))) out.frozen.push({ hash16: m[1], mode: m[2], ms: lineMs(l), line: l.slice(l.indexOf("[rules]")) });
    else if ((m = /\[rules\] lobby: published (\w{16})/.exec(l))) out.published.push({ hash16: m[1], ms: lineMs(l) });
    else if ((m = /\[rules\] lobby: every member \((\d+)\) agreed on (\w{16})/.exec(l))) out.agreed.push({ n: +m[1], hash16: m[2], ms: lineMs(l) });
    else if ((m = /\[rules\] lobby: waiting: (.*)$/.exec(l))) out.waiting.push({ why: m[1].trim(), ms: lineMs(l) });
    else if (/\[rules\] (match VM \d+: no rules|lobby: the match has no rules)/.test(l)) out.noRules.push({ line: l.slice(l.indexOf("[rules]")), ms: lineMs(l) });
    else if ((m = /\[rules\] applied check: (.*)$/.exec(l))) out.checks.push(m[1].trim());
    else if (/\[rules\] GM\.SchemeData put back/.test(l)) out.restored.push(l.slice(l.indexOf("[rules]")));
    else if (/\[rules\] MISMATCH/.test(l)) out.mismatch.push(l.slice(l.indexOf("[rules]")));
    else if (/\[rules\] lobby: the rules are cleared/.test(l)) out.cleared.push({ line: l.slice(l.indexOf("[rules]")), ms: lineMs(l) });
  }
  return out;
}

/** `rules.lobby` verb -> {holding, heldFrames, hash16, why, members:[{name, ack, applied}]} (Melange 0.18 only). */
export async function rulesLobby(lease, inst) {
  const lines = await verb(lease, inst, "rules.lobby");
  const st = lines.map((l) => /\[rules\] lobby state: (.*)$/.exec(l)).filter(Boolean).pop();
  if (!st) return null;
  const s = st[1];
  const num = (k) => Number(new RegExp(`${k}=(\\d+)`).exec(s)?.[1] ?? NaN);
  const members = lines.map((l) => /\[rules\] lobby member: (.*?) ack=(\S+) applied=(\S+)/.exec(l)).filter(Boolean).map((m) => ({ name: m[1], ack: m[2], applied: m[3] }));
  return { raw: s, inLobby: num("inLobby"), owner: num("owner"), holding: num("holding"), heldFrames: num("heldFrames"), pending: num("pending"),
    hash16: /hash16=(\S+)/.exec(s)?.[1], why: / why: (.*)$/.exec(s)?.[1] ?? "", members };
}

/** `rules.applied` verb -> {hash16, ok, fnv, schemeFnv} (the last apply on this machine and GM.SchemeData now). */
export async function rulesApplied(lease, inst) {
  const lines = await verb(lease, inst, "rules.applied");
  const l = lines.find((x) => x.includes("[rules] applied:"));
  if (!l) return null;
  const m = /applied: (\S+) (ok|FAILED) mode (\S+) round (\d+) overrides (\d+) fnv (\S*)/.exec(l);
  return { line: l.slice(l.indexOf("[rules]")), hash16: m?.[1], ok: m?.[2] === "ok", mode: m?.[3], round: +(m?.[4] ?? 0), fnv: m?.[6], schemeFnv: / GM\.SchemeData fnv now (\w+)/.exec(l)?.[1] ?? null };
}

/** The probe's view right now (pt turn state) for one instance. */
export async function probe(lease, inst) {
  const r = await pt(["turn", "state", "--lease", lease, "--inst", inst], { quiet: true });
  return r.byInst?.[inst] || null;
}

/** Waits for the next turn in play after `after` (any machine of the lease); returns pt turn wait's result. */
export const waitTurn = (lease, after, sec = 120, inst) => pt(["turn", "wait", "--lease", lease, "--after", String(after), "--sec", String(sec), ...(inst ? ["--inst", inst] : [])], { timeoutSec: sec + 20, quiet: true });

/** Kills a SOLO lease's game and relaunches it within the watchdog's grace (60 s), so the lease (ini, plugins) lives on. */
export async function killSolo(lease, inst, pid) {
  // The freeze guard reads the probe's last status line: the killed game's last line says "match", and the new game
  // writes none until its probe loads, so the guard would see a 30 s freeze and kill the relaunch (seen once). Widen it
  // for the relaunch; the scenario puts it back (freezeSec=30) once the new game is at its menu.
  await pt(["guards", "--lease", lease, "--set", "freezeSec=900"], { quiet: true });
  await new Promise((r) => execFile("taskkill", ["/F", "/PID", String(pid)], () => r()));
  for (let i = 0; i < 20; i++) { try { process.kill(pid, 0); await sleep(250); } catch { break; } }
  return pt(["launch", "--lease", lease, "--inst", inst], { timeoutSec: 240 });
}

export function argv() {
  const a = { _: [] };
  const v = process.argv.slice(2);
  for (let i = 0; i < v.length; i++) {
    if (v[i].startsWith("--")) { const k = v[i].slice(2); a[k] = v[i + 1] && !v[i + 1].startsWith("--") ? v[++i] : true; } else a._.push(v[i]);
  }
  return a;
}
export { spawn };
