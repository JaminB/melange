#!/usr/bin/env node
// landsraad-presets (gt-ld-2): the Landsraad presets round trip, the replay, the peer UX and the owner change.
//
//   node landsraad-presets.mjs --phase local|net|all [--ev <dir>] [--run <tag>] [--net-wsr <LocalNet recording>]
//
// "all" runs the LocalNet phase first, so the local phase can try to replay the LocalNet recording.
// Local (instance W, one lease; the game is killed and relaunched inside it):
//   L1  draft + "use these rules" -> Quick Game (the rules freeze and apply) -> save the presets va-<runId> and a keep
//       preset -> paste invalid text (the path errors are listed, nothing is saved) -> Your settings change -> two
//       turns recorded (Record=1, isolated replays dir) -> the game is killed.
//   L2  relaunch -> the draft is changed to other rules -> load the preset -> its canonical JSON equals the saved one
//       byte for byte -> Your settings persisted -> try to replay the LocalNet recording (Melange 0.18.0 refuses it: the
//       check fails with the core's reason) -> replay the local recording (rules applied from the recording, compared ==
//       matched, no divergence) -> delete only the test preset -> release.
// LocalNet (pool P2, C hosts and D joins): see landsraad-presets-net.mjs.
//
// Everything goes through `pt`. Test-only: the plugin is deployed from a COPY of its folder with an appendix that
// exposes the panel's own namespaces as the global LANDSRAAD_DBG (the panel's functions are the unit under test, and
// the mouse cannot reach it on the test box) and a watcher that records every change of the lobby state and the pill
// (LANDSRAAD_WATCH, for the owner change); the plugin worktree itself is never changed. Needs `pt` from the playtest
// worktree, a build with the private test modules, and the plugin worktree.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { fileURLToPath } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const PT = process.env.PT || path.resolve(HERE, "..", "pt.mjs");
const DESK = "C:/Users/Jamin/Desktop";
const BUILD = process.env.BUILD || `${DESK}/melange-wt-018/dist-va-smoke`;
const PLUGIN = process.env.LANDSRAAD || `${DESK}/melange-plugins-landsraad/plugins/landsraad/mod`;
const PLUGIN_WT = process.env.LANDSRAAD_WT || `${DESK}/melange-plugins-landsraad`;
const PRIVATE = process.env.PRIVATE || `${DESK}/melange-private`;
const FOLD = process.env.FOLDSPACE || "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const TESTENV = process.env.TESTENV || `${DESK}/WUMFix/testenv`;
const SAVE = process.env.SAVE || "C:/Program Files (x86)/Steam/userdata/81963364/70600/remote/SaveGame.xom";
const DOCS = process.env.DOCS_MELANGE || "C:/Users/Jamin/Documents/Melange";

const argv = process.argv.slice(2);
const opt = (k, d) => { const i = argv.indexOf(`--${k}`); return i >= 0 ? argv[i + 1] : d; };
const PHASE = opt("phase", "all");
const TAG = opt("run", `gtld2-${Date.now().toString(36)}`);
const EV = path.resolve(opt("ev", path.join(process.env.TEMP || ".", "pt-scenarios", "landsraad-presets", TAG)));
fs.mkdirSync(EV, { recursive: true });

// ------------------------------------------------------------------ small helpers
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const log = (...a) => { const l = `${new Date().toISOString().slice(11, 19)} ${a.join(" ")}`; console.error(l); fs.appendFileSync(path.join(EV, "run.log"), l + "\n"); };
const sha = (f) => crypto.createHash("sha256").update(fs.readFileSync(f)).digest("hex");
const rd = (f) => { try { return fs.readFileSync(f, "utf8"); } catch { return ""; } };

/** Run pt, return the last JSON line. Never throws: a failure is {ok:false, error}. */
function pt(args, { timeoutSec = 300 } = {}) {
  return new Promise((resolve) => {
    const a = [PT, ...args.map(String)];
    if (!args.includes("--timeout")) a.push("--timeout", String(timeoutSec));
    const p = spawn(process.execPath, a, { windowsHide: true });
    let out = "";
    p.stdout.on("data", (d) => { out += d; });
    p.stderr.on("data", () => {});
    const to = setTimeout(() => p.kill(), (timeoutSec + 60) * 1000);
    p.on("close", () => {
      clearTimeout(to);
      const line = out.trim().split("\n").pop();
      try { resolve(JSON.parse(line)); } catch { resolve({ ok: false, error: "no-json", raw: out.slice(-300) }); }
    });
  });
}

const checks = [];
function check(name, pass, detail = "") {
  checks.push({ name, pass: !!pass, detail: String(detail).replace(/\s+/g, " ").slice(0, 300) });
  log(pass ? "PASS" : "FAIL", name, String(detail).slice(0, 200));
}

function save(name, obj) { fs.writeFileSync(path.join(EV, name), typeof obj === "string" ? obj : JSON.stringify(obj, null, 1)); }

/** The mod copy with the test-only handle (never the plugin worktree itself). */
function makeDbgCopy() {
  const dst = path.join(EV, "mods", "landsraad");
  fs.rmSync(dst, { recursive: true, force: true });
  fs.cpSync(PLUGIN, dst, { recursive: true });
  fs.appendFileSync(path.join(dst, "client", "init.lua"),
    "\nLANDSRAAD_DBG = {U=U, CFG=CFG, SKIN=SKIN, W=W, ST=ST, LOBBY=LOBBY, SHELL=SHELL, WPN=WPN, MAIN=MAIN, AI=AI}\n" +
    // The owner-change watcher: every 50 ms, the core's lobby state and the pill the plugin would draw for it (its own
    // poll first, so the pill reflects that state, not one up to 250 ms old). A row is kept when it differs from the
    // last one: "<ms>|<inLobby>|<owner>|<hash16>|<doc>|<pill>". Reset it by assigning a new table to LANDSRAAD_WATCH.
    "LANDSRAAD_WATCH = {}\n" +
    "do local last, lastT = nil, nil\n" +
    "  wum.timers.every(0.05, function()\n" +
    "    local W = LANDSRAAD_WATCH\n" +
    "    if W ~= lastT then lastT, last = W, nil end\n" +
    "    local okl, l = pcall(wum.rules.lobby)\n" +
    "    if not okl or type(l) ~= 'table' then return end\n" +
    "    pcall(LOBBY.poll)\n" +
    "    local okp, pill = pcall(LOBBY.pillText)\n" +
    "    local row = tostring(l.inLobby) .. '|' .. tostring(l.owner) .. '|' .. tostring(l.hash16) .. '|' .. tostring(l.doc ~= nil) .. '|' .. tostring(okp and pill or 'none')\n" +
    "    if row ~= last and #W < 400 then last = row; W[#W + 1] = string.format('%.0f', U.now()) .. '|' .. row end\n" +
    "  end)\n" +
    "end\n");
  return dst;
}

/** pt lua on the landsraad mod; returns {ok, text}. */
async function lua(lease, inst, code, timeoutSec = 90) {
  const r = await pt(["lua", "--lease", lease, "--inst", inst, "--mod", "landsraad", code], { timeoutSec });
  return { ok: r.ok === true, text: typeof r.text === "string" ? r.text : (r.value != null ? String(r.value) : ""), raw: r };
}
const kv = (text) => { const o = {}; for (const l of String(text).split("\n")) { const m = l.match(/^([A-Za-z0-9_.-]+)=(.*)$/); if (m) o[m[1]] = m[2]; } return o; };
const after = (text, marker) => { const i = text.indexOf(marker); return i < 0 ? "" : text.slice(i + marker.length).replace(/^\n/, ""); };

// ------------------------------------------------------------------ the document under test
// Quick Game's style with five overrides: the same document the Landsraad panel edits.
const DOC_LUA = `{format="melange-rules-1", mode="vanilla/FETXT.Scheme.QuickGame", scheme={TurnTime=20000, WormHealth=150}, weapons={Bazooka={ammo=2, delay=1}, Sheep={ammo=0}}}`;
const RULES_DIR = `Melange/rules-${TAG}`;

async function lease(args) {
  // no pool is free on a busy box: wait up to about 90 minutes, polling every 5
  for (let k = 0; k < 18; k++) {
    const r = await pt(["lease", ...args, "--agent", "gt-ld-2", "--wait", "300"], { timeoutSec: 330 });
    if (r.ok) return r.lease;
    log("lease not granted", JSON.stringify(r).slice(0, 200));
    if (r.error !== "busy" && r.error !== "refused") return null;
    if (r.error === "refused") await sleep(240000);   // a foreign game on the instance returns at once: poll slowly
  }
  return null;
}

/** The common end of a lease: collect, release, verdict. */
async function finishLease(L, name, myChecks) {
  const col = await pt(["collect", "--lease", L.id, "--scenario", name, "--worktree", "C:/Users/Jamin/Desktop/melange-wt-playtest-gt-ld-2", "--worktree", PLUGIN_WT], { timeoutSec: 120 });
  log("collect", L.id, col.ok);
  const rel = await pt(["release", "--id", L.id], { timeoutSec: 120 });
  log("release", L.id, rel.endReason, JSON.stringify(rel.killed));
  const args = ["verdict", "--lease", L.id, "--scenario", name];
  for (const c of myChecks) args.push("--check", `${c.name}=${c.pass ? "pass" : "fail"}:${c.detail.replace(/[\r\n]+/g, " ").slice(0, 200)}`);
  args.push("--finish");
  const v = await pt(args, { timeoutSec: 120 });
  save(`verdict-${L.id}.json`, v);
  log("verdict", L.id, v.verdict || v.ok, JSON.stringify(v.failed || v.errors || ""));
  return { rel, verdict: v };
}

function userState() {
  const list = (d) => { try { return fs.readdirSync(d).sort().map((n) => `${n} ${fs.statSync(path.join(d, n)).size}`).join("\n"); } catch { return ""; } };
  // Documents oasis_url.txt: the user's file (any port outside the harness instances' Oasis ports 8811-8830) must not
  // change. A file of a harness instance's game (another agent's run without TestIso) is not the user's: `pt launch`
  // and lease ends delete those, so it counts as absent here.
  const urlState = () => {
    const f = `${DOCS}/oasis_url.txt`;
    if (!fs.existsSync(f)) return "absent";
    const txt = rd(f).trim();
    let port = 0;
    try { port = Number(new URL(txt).port); } catch { /* not a URL */ }
    return port >= 8811 && port <= 8830 ? "absent" : sha(f);
  };
  return { save: fs.existsSync(SAVE) ? sha(SAVE) : "absent", url: urlState(), replays: list(`${DOCS}/replays`), logs: list(`${DOCS}/logs`) };
}

// ------------------------------------------------------------------ local phase
async function localPhase(dbg, netWsr) {
  const name = `va-${TAG}`;
  const keepName = `va-${TAG}-keep`;
  const slugOf = (n) => n.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "").slice(0, 48);
  const dir = `${TESTENV}/W/${RULES_DIR}`;
  const presetFile = (n) => `${dir}/presets/${slugOf(n)}.json`;
  const wlog = `${TESTENV}/W/Melange/Melange.log`;
  const out = {};

  // ---- L1
  let L = await lease(["--inst", "W", "--guards", "on,matchStarted", "--max-minutes", "40", "--purpose", "gt-ld-2 presets local 1"]);
  if (!L) return check("local.lease1", false, "no lease");
  const c1 = [];
  const ck = (n, p, d) => { check(n, p, d); c1.push(checks[checks.length - 1]); };
  try {
    const dep = await pt(["deploy", "--lease", L.id, "--profile", "solo", "--build", BUILD, "--mods", `landsraad=${dbg},va-probe=${PRIVATE}/testmods/va-probe`,
      "--only", "landsraad,va-probe", "--ini", `Rules.Dir=${RULES_DIR}`], { timeoutSec: 200 });
    if (!dep.ok) throw new Error("deploy: " + JSON.stringify(dep).slice(0, 200));
    const la = await pt(["launch", "--lease", L.id, "--inst", "W"], { timeoutSec: 240 });
    if (!la.ok) throw new Error("launch: " + JSON.stringify(la).slice(0, 200));
    out.pid1 = la.pid;
    const bo = await pt(["flow", "boot", "--lease", L.id, "--inst", "W", "--run-id", `${TAG}-l1`], { timeoutSec: 300 });
    if (!bo.ok) throw new Error("boot: " + JSON.stringify(bo.failed));
    // the idle menu starts the CPU demo within about a minute: one call, then straight into the match
    const a = await lua(L.id, "W", `local D = LANDSRAAD_DBG
local ok = D.ST.commit(${DOC_LUA}, "scenario")
D.ST.setActive(true)
local r, h, canon = wum.rules.resolve(D.ST.view())
return "commit=" .. tostring(ok) .. "\\nhash=" .. tostring(h) .. "\\nactive=" .. tostring(wum.rules.isActive()) .. "\\nCANON\\n" .. tostring(canon)`);
    const ka = kv(a.text);
    out.hash = ka.hash; out.canon1 = after(a.text, "CANON");
    ck("local.draft-set", a.ok && /^[0-9a-f]{16}$/.test(ka.hash || "") && ka.active === "true", a.text.slice(0, 120));
    const q = await pt(["flow", "quick", "--lease", L.id, "--inst", "W", "--run-id", `${TAG}-l1`], { timeoutSec: 300 });
    if (!q.ok) throw new Error("quick: " + JSON.stringify(q.failed));
    await sleep(8000);
    const lg = rd(wlog);
    ck("local.rules-frozen-and-applied", lg.includes(`frozen ${out.hash}`) && new RegExp(`applied ${out.hash}`).test(lg), (lg.match(/\[rules\] applied [^\n]*/) || ["no applied line"])[0]);
    ck("local.rules-changed-line", /changed: WormHealth 100->150, TurnTime 45000->20000, Bazooka.ammo -1->2, Bazooka.delay 0->1, Sheep.ammo 1->0/.test(lg), "the five overrides");

    // ---- presets, paste, Your settings (in the match: the panel's functions work there too)
    const b = await lua(L.id, "W", `local PRE = LANDSRAAD_DBG.ST.PRESETS
local a, sa = PRE.saveAs("${keepName}", false)
local b, sb = PRE.saveAs("${name}", false)
local o = {"keep=" .. tostring(a) .. "," .. tostring(sa), "test=" .. tostring(b) .. "," .. tostring(sb)}
for _, p in ipairs(wum.rules.presets.list()) do o[#o + 1] = "preset=" .. p.slug .. "," .. tostring(p.valid) .. "," .. tostring(p.changes) end
return table.concat(o, "\\n")`);
    ck("local.preset-saved", b.ok && b.text.includes(`test=true,${slugOf(name)}`) && b.text.includes(`keep=true,${slugOf(keepName)}`), b.text.replace(/\n/g, " | "));
    ck("local.preset-file", fs.existsSync(presetFile(name)) && fs.existsSync(presetFile(keepName)), presetFile(name));
    out.testBytes = fs.existsSync(presetFile(name)) ? fs.readFileSync(presetFile(name)) : null;
    out.testSha = out.testBytes ? crypto.createHash("sha256").update(out.testBytes).digest("hex") : "";
    out.keepSha = fs.existsSync(presetFile(keepName)) ? sha(presetFile(keepName)) : "";

    const bad = JSON.stringify({ format: "melange-rules-1", mode: "vanilla/Nope", scheme: { TurnTime: "abc", Bogus: 1 }, weapons: { Bazooka: { ammo: 999 } } });
    const p = await lua(L.id, "W", `local PRE = LANDSRAAD_DBG.ST.PRESETS
local MODE = LANDSRAAD_DBG.ST.MODE
local o = {}
local n0 = #wum.rules.presets.list()
local ok1, why1 = PRE.paste('${bad}')
o[#o + 1] = "paste1=" .. tostring(ok1) .. "," .. tostring(why1)
local m = PRE.message
o[#o + 1] = "msg1=" .. tostring(m and m.kind) .. "|" .. tostring(m and m.text)
for _, l in ipairs(m and m.lines or {}) do o[#o + 1] = "line1=" .. l end
local ok2, why2 = PRE.paste('this is not json')
o[#o + 1] = "paste2=" .. tostring(ok2) .. "," .. tostring(why2)
m = PRE.message
for _, l in ipairs(m and m.lines or {}) do o[#o + 1] = "line2=" .. l end
o[#o + 1] = "count=" .. n0 .. "," .. #wum.rules.presets.list()
for _, g in ipairs(MODE.playerGroups()) do
  if g.mod == "landsraad" then
    for _, s in ipairs(g.settings) do
      if s.key == "uiScale" then o[#o + 1] = "setScale=" .. tostring(MODE.setPlayer("landsraad", s, 115)) end
      if s.key == "confirmDelete" then o[#o + 1] = "setConfirm=" .. tostring(MODE.setPlayer("landsraad", s, false)) end
    end
  end
end
o[#o + 1] = "scale=" .. tostring(wum.config.getFor("landsraad", "uiScale"))
o[#o + 1] = "confirm=" .. tostring(wum.config.getFor("landsraad", "confirmDelete"))
return table.concat(o, "\\n")`);
    save("paste-l1.txt", p.text);
    const lines1 = p.text.split("\n").filter((l) => l.startsWith("line1="));
    ck("local.paste-invalid-refused", p.ok && /paste1=false,invalid/.test(p.text) && /paste2=false,invalid/.test(p.text) && /count=2,2/.test(p.text), p.text.split("\n").slice(0, 3).join(" | "));
    ck("local.paste-lists-path-errors", lines1.length === 4 && lines1.some((l) => /^line1=mode: /.test(l)) && lines1.some((l) => /scheme\.TurnTime/.test(l)) && lines1.some((l) => /scheme\.Bogus/.test(l)) && lines1.some((l) => /weapons\.Bazooka\.ammo/.test(l)), lines1.join(" ; "));
    ck("local.your-settings-set", /scale=115/.test(p.text) && /confirm=false/.test(p.text), "uiScale 115, confirmDelete false");

    // ---- two recorded turns
    let t = 0;
    for (let n = 0; n < 2; n++) {
      const w = await pt(["turn", "wait", "--lease", L.id, "--after", t, "--sec", 120], { timeoutSec: 150 });
      if (!w.ok) break;
      t = w.turn;
    }
    ck("local.two-turns", t >= 2, `turn ${t}`);
    await sleep(6000);
    const m = await lua(L.id, "W", `local d, h, src = wum.rules.match()
return "hash=" .. tostring(h) .. "\\nsource=" .. tostring(src) .. "\\nmode=" .. tostring(d and d.mode)`);
    ck("local.match-rules-hash", kv(m.text).hash === out.hash, m.text.replace(/\n/g, " "));
    const wsr = fs.readdirSync(`${TESTENV}/W/Melange/replays-va`).filter((f) => f.endsWith(".wsr")).map((f) => ({ f, t: fs.statSync(`${TESTENV}/W/Melange/replays-va/${f}`).mtimeMs })).sort((x, y) => y.t - x.t);
    out.wsr = wsr.length ? `${TESTENV}/W/Melange/replays-va/${wsr[0].f}` : "";
    ck("local.recorded", !!out.wsr && /recorder: session \d+ -> /.test(rd(wlog)), out.wsr);
    // The kill leaves only the TICK chunks already on disk (500 ticks each), and the replay check wants more than 1000
    // compared ticks. On a loaded box two 20 s turns gave just 0..999 (g1, 2026-11-27): keep the match running, under
    // its guards, until the file holds 1500 ticks or 90 s have passed.
    for (let i = 0; i < 18 && out.wsr; i++) {
      const r = spawnSync(process.env.PYTHON || "python", ["-I", path.resolve(HERE, "..", "..", "wsr", "wsr.py"), "info", out.wsr], { encoding: "utf8", timeout: 60000 });
      const tm = /^ticks (\d+)/m.exec(r.stdout || "");
      out.wsrTicks = tm ? +tm[1] : 0;
      if (out.wsrTicks >= 1500) break;
      await sleep(5000);
    }
    log("L1 recording ticks on disk before the kill:", out.wsrTicks);
  } catch (e) { ck("local.l1-error", false, String(e.message || e)); }

  if (!out.testSha || !out.wsr) {   // the first half did not finish: nothing to reload
    check("local.second-half-skipped", false, "the first half did not save a preset and a recording");
    await finishLease(L, "landsraad-presets-local-1", c1);
    fs.rmSync(dir, { recursive: true, force: true });
    return;
  }

  // ---- kill the game and relaunch. Inside the same lease when the harness allows it: the lease end restores the ini,
  // and the Your-settings values live in the ini ([Mod.landsraad]), so a new lease would erase them.
  const c2 = [];
  const ck2 = (n, p, d) => { check(n, p, d); c2.push(checks[checks.length - 1]); };
  let sameLease = false;
  if (out.pid1) {
    await new Promise((r) => spawn("taskkill", ["/F", "/PID", String(out.pid1)], { windowsHide: true }).on("close", r));
    await sleep(3000);
    const ini = rd(`${TESTENV}/W/Melange.ini`);
    const mm = ini.match(/\[Mod\.landsraad\]([^[]*)/);
    out.iniScale = mm ? ((mm[1].match(/uiScale\s*=\s*(\d+)/) || [])[1] || "") : "";
    ck2("local.your-settings-written-to-ini", out.iniScale === "115", `[Mod.landsraad] uiScale=${out.iniScale || "absent"} in W's Melange.ini after the kill`);
    const again = await pt(["launch", "--lease", L.id, "--inst", "W"], { timeoutSec: 240 });
    sameLease = again.ok === true;
    log("relaunch in the same lease:", sameLease, JSON.stringify(again).slice(0, 160));
  }
  if (!sameLease) {
    await finishLease(L, "landsraad-presets-local-1", c1);
    L = await lease(["--inst", "W", "--guards", "on,matchStarted", "--max-minutes", "40", "--purpose", "gt-ld-2 presets local 2"]);
    if (!L) return check("local.lease2", false, "no lease");
  }
  let keepAwake = null;
  try {
    if (!sameLease) {
      const dep = await pt(["deploy", "--lease", L.id, "--profile", "solo", "--build", BUILD, "--mods", `landsraad=${dbg},va-probe=${PRIVATE}/testmods/va-probe`,
        "--only", "landsraad,va-probe", "--ini", `Rules.Dir=${RULES_DIR}`], { timeoutSec: 200 });
      if (!dep.ok) throw new Error("deploy: " + JSON.stringify(dep).slice(0, 200));
      const la = await pt(["launch", "--lease", L.id, "--inst", "W"], { timeoutSec: 240 });
      if (!la.ok) throw new Error("launch: " + JSON.stringify(la).slice(0, 200));
    }
    ck2("local.preset-file-survived-relaunch", fs.existsSync(presetFile(name)) && sha(presetFile(name)) === out.testSha, "same bytes after the kill");
    const bo = await pt(["flow", "boot", "--lease", L.id, "--inst", "W", "--run-id", `${TAG}-l2`], { timeoutSec: 300 });
    if (!bo.ok) throw new Error("boot: " + JSON.stringify(bo.failed));
    // The idle CPU demo starts ~58 s after the last input and would eat the armed replay (f4: a 20 s hang on a loaded box
    // stretched the idle menu to 94 s): keep moving the mouse until the replay is armed.
    keepAwake = setInterval(() => { pt(["keys", "--lease", L.id, "--inst", "W", "moveto 20 740"], { timeoutSec: 30 }); }, 15000);
    const slug = slugOf(name);
    // The draft persists across the relaunch (it holds the same document): change it first, so only loading the preset
    // can bring the saved document back (r3 passed the canonical check with a failed load).
    const a = await lua(L.id, "W", `local D = LANDSRAAD_DBG
local o = {}
local n0 = #wum.rules.presets.list()
o[#o + 1] = "listed=" .. n0
D.ST.commit({format="melange-rules-1", mode="vanilla/FETXT.Scheme.QuickGame", scheme={TurnTime=60000}}, "other")
local r0, h0 = wum.rules.resolve(wum.rules.draft())
o[#o + 1] = "otherhash=" .. tostring(h0)
local ok, why = D.ST.PRESETS.load("${slug}")
o[#o + 1] = "load=" .. tostring(ok) .. "," .. tostring(why)
local r, h, canon = wum.rules.resolve(D.ST.view())
o[#o + 1] = "hash=" .. tostring(h)
local d2 = wum.rules.draft()
local r2, h2, canon2 = wum.rules.resolve(d2)
o[#o + 1] = "drafthash=" .. tostring(h2)
o[#o + 1] = "loadedName=" .. tostring(D.ST.preset and D.ST.preset.name)
o[#o + 1] = "scale=" .. tostring(wum.config.getFor("landsraad", "uiScale"))
o[#o + 1] = "confirm=" .. tostring(wum.config.getFor("landsraad", "confirmDelete"))
o[#o + 1] = "CANON"
o[#o + 1] = tostring(canon2)
return table.concat(o, "\\n")`);
    const k2 = kv(a.text);
    const canon2 = after(a.text, "CANON");
    save("canon-l1.json", out.canon1 || ""); save("canon-l2.json", canon2);
    ck2("local.reload-load-ok", a.ok && /^load=true/m.test(a.text), a.text.split("\n").slice(0, 4).join(" | "));
    ck2("local.reload-canonical-identical", /^load=true/m.test(a.text) && /^[0-9a-f]{16}$/.test(k2.otherhash || "") && k2.otherhash !== out.hash &&
      !!out.canon1 && canon2 === out.canon1 && k2.hash === out.hash && k2.drafthash === out.hash,
      `draft changed to ${k2.otherhash} before the load; loaded ${k2.hash} vs saved ${out.hash}; ${canon2.length} bytes`);
    ck2("local.reload-file-byte-identical", fs.existsSync(presetFile(name)) && sha(presetFile(name)) === out.testSha, out.testSha.slice(0, 16));
    ck2("local.your-settings-persist", k2.scale === "115" && k2.confirm === "false", `uiScale ${k2.scale}, confirmDelete ${k2.confirm}${sameLease ? "" : " (new lease: its end restored the ini)"}`);

    // ---- the LocalNet recording: a replay must apply its rules with no divergence. Melange 0.18.0 refuses to arm one
    // (ArmRefusal: the agreed online sim fixes, or "online matches cannot be replayed yet"), so this check fails with the
    // core's own reason until the core can replay LocalNet recordings. Tried first: a refused arm changes nothing.
    if (netWsr) {
      const an = await pt(["verb", "--lease", L.id, "--inst", "W", `wormsign.replay arm ${netWsr}`], { timeoutSec: 60 });
      save("replay-arm-localnet.json", an);
      const lines = (an.lines || []).join("\n");
      const refused = (lines.match(/replay arm refused: ([^\n]*)/) || [])[1];
      const armed = /replay armed:/.test(lines);
      ck2("net.replay-localnet-recording", false, refused ? `core refuses to arm the LocalNet recording: ${refused}` :
        armed ? "armed, but the Quick Game route cannot start a LocalNet match's setup: not replayed" : `no answer: ${lines.slice(0, 150)}`);
      if (armed) await pt(["verb", "--lease", L.id, "--inst", "W", "wormsign.replay disarm"], { timeoutSec: 60 });
    } else ck2("net.replay-localnet-recording", false, "no LocalNet recording from this run (run --phase all, or pass --net-wsr)");

    // ---- replay: arm, Quick Game, rules from the recording
    clearInterval(keepAwake);
    const ar = await pt(["verb", "--lease", L.id, "--inst", "W", `wormsign.replay arm ${out.wsr}`], { timeoutSec: 60 });
    save("replay-arm.json", ar);
    const q = await pt(["flow", "quick", "--lease", L.id, "--inst", "W", "--run-id", `${TAG}-l2`], { timeoutSec: 300 });
    if (!q.ok) throw new Error("quick: " + JSON.stringify(q.failed));
    // delete only the test preset while the replay runs
    const del = await lua(L.id, "W", `local o = {}
local ok, why = LANDSRAAD_DBG.ST.PRESETS.delete("${slug}")
o[#o + 1] = "delete=" .. tostring(ok) .. "," .. tostring(why)
for _, p in ipairs(wum.rules.presets.list()) do o[#o + 1] = "left=" .. p.slug end
return table.concat(o, "\\n")`);
    save("delete-l2.txt", del.text);
    const left = del.text.split("\n").filter((l) => l.startsWith("left=")).map((l) => l.slice(5));
    ck2("local.delete-only-test-preset", /delete=true/.test(del.text) && left.length === 1 && left[0] === slugOf(keepName) && !fs.existsSync(presetFile(name)) && fs.existsSync(presetFile(keepName)) && sha(presetFile(keepName)) === out.keepSha, `left ${left.join(",")}`);
    // wait for the replay to finish (about 50 s of ticks, longer on a loaded box)
    let fin = "";
    for (let i = 0; i < 100 && !fin; i++) { await sleep(3000); fin = (rd(wlog).match(/replay finished:[^\n]*/) || [""])[0]; }
    const lg = rd(wlog);
    save("replay-lines.txt", lg.split("\n").filter((l) => /\[rules\]|\[wormsign\] replay|DIVERGENCE/.test(l) && !/registry:|\[rules\] mode /.test(l)).slice(-30).join("\n"));
    ck2("local.replay-rules-applied", lg.includes(`frozen ${out.hash}`) && /from replay/.test(lg) && new RegExp(`replay: rules applied ${out.hash}`).test(lg), `hash ${out.hash}`);
    const cm = fin.match(/compared (\d+), matched (\d+)/);
    ck2("local.replay-no-divergence", !!cm && cm[1] === cm[2] && +cm[1] > 1000 && !/DIVERGENCE/.test(lg), fin.slice(0, 160) || "replay did not finish");
  } catch (e) { clearInterval(keepAwake); ck2("local.l2-error", false, String(e.message || e)); }
  await finishLease(L, sameLease ? "landsraad-presets-local" : "landsraad-presets-local-2", sameLease ? [...c1, ...c2] : c2);
  fs.rmSync(dir, { recursive: true, force: true });   // my own rules folder (the keep preset and the draft)
}

// ------------------------------------------------------------------ LocalNet phase
async function netPhase(dbg) {
  const { netPhaseImpl } = await import("./landsraad-presets-net.mjs");
  return netPhaseImpl({ pt, lua, kv, after, check, checks, save, log, sleep, lease, finishLease, sha, rd, EV, TAG, BUILD, PRIVATE, FOLD, TESTENV, DOC_LUA, RULES_DIR, dbg, fs, path });
}

// ------------------------------------------------------------------ main
const before = userState();
save("user-state-before.json", before);
const dbg = makeDbgCopy();
let net = null;
if (PHASE === "net" || PHASE === "all") net = await netPhase(dbg);
if (PHASE === "local" || PHASE === "all") await localPhase(dbg, opt("net-wsr", net && net.wsr ? net.wsr[0] : null));
const afterState = userState();
save("user-state-after.json", afterState);
check("user-state-unchanged", JSON.stringify(before) === JSON.stringify(afterState), `save ${afterState.save.slice(0, 12)}, replays ${afterState.replays.split("\n").length} files`);
save("checks.json", checks);
const failed = checks.filter((c) => !c.pass);
console.log(JSON.stringify({ ok: failed.length === 0, run: TAG, ev: EV, checks: checks.length, failed }));
process.exit(failed.length ? 1 : 0);
