// t8-offline.mjs: the offline game test of Melange 0.21's 8 teams (task t8-offline-gt; DESIGN 6.2 O9). Stock CPU teams
// (CpuTest StockRoster, two idle human teams as filler: teams.max 8 counts them; no Mentat brain) in 4 alliances, 30 s turns, 400 health.
//
//   node t8-offline.mjs <phase> --build <dist> [--inst W] [--tag T] [--out DIR] [--turns 26] [--minutes 90]
//
//   guard   [T8Probe] Enabled=1 (a private build): the page-guarded team tables, DR and index breaks, with 8x4 (32 slots) then 8x2;
//           every match: >= turns turns, 0 ASSERT, 0 probe hits, 8 teams had a turn, turn order per alliance, the HUD bars of teams 5..8
//   counts  5, 6 and 7 teams (probe off): the same checks
//   space   probe off, Kindjal + Sandtide + Foldspace loaded, 8x4: the process address space (VirtualQueryEx, vmq.exe) after the
//           load and after the last turn, the Melange "address space:" line, the OOM lines
//   ctl     the control for `space`: 4 teams x 8 (2 humans + 2 stock CPU) with the same mods on the 0.21 build
//   base    the same for a 0.20 build: 4 idle human teams x 8 worms (slots 32), the same mods
//
// Every number is also written to <out>/<phase>-<tag>.json. A match never reaches its results screen; pt's guards end the lease.
// Seeds: the stock AI's teams use roster seeds 1000+i (the match's own seeds are the game's). The lease guardian protects the
// Steam save and the replays (no own backup).
import { execFileSync, spawnSync } from "child_process";
import fs from "fs";
import { fileURLToPath } from "url";

const argv = process.argv.slice(2);
const PHASE = argv[0];
const A = {};
for (let i = 1; i < argv.length; i += 2) A[argv[i].replace(/^--/, "")] = argv[i + 1];
const HERE = fileURLToPath(new URL(".", import.meta.url)).replace(/\/$/, "");
const PT = HERE + "/../pt.mjs";
const TE = "C:/Users/Jamin/Desktop/WUMFix/testenv";
const MODS_DIR = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods";
const TM = A.testmods || "C:/Users/Jamin/Desktop/melange-private-mentat-harness/testmods";
const SPAWNS_MOD = A.spawns || "C:/Users/Jamin/Desktop/melange-private-wt-lw/testmods/va-spawns";
const MENTAT = A.mentat || "C:/Users/Jamin/AppData/Local/Temp/claude/s/343997517918/scratchpad/ai/inject/mods/mentat";
const VMQ = A.vmq || "C:/Users/Jamin/AppData/Local/Temp/claude/f9684bd05625b777/1d28da82-f962-4eca-894f-63ca4bad6d23/scratchpad/w32/gtlocal/tools/vmq.exe";
const TAG = A.tag || PHASE;
const OUT = (A.out || `${process.env.TEMP || "C:/Temp"}/t8-offline`).replace(/\\/g, "/");
const TURNS = +(A.turns || 26);
const BUILD = A.build;
let I = A.inst || "W", L = null;
fs.mkdirSync(OUT, { recursive: true });
const REC = { phase: PHASE, tag: TAG, build: BUILD, startedAt: new Date().toISOString(), matches: [], notes: [] };
const log = (...m) => { const s = `[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}`; console.log(s); fs.appendFileSync(`${OUT}/${PHASE}-${TAG}.log`, s + "\n"); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
function pt(args, t = 120) {
  let raw = "";
  try { raw = execFileSync(process.execPath, [PT, ...args, "--timeout", String(t)], { encoding: "utf8", maxBuffer: 1 << 26, stdio: ["ignore", "pipe", "ignore"], timeout: (t + 60) * 1000 }); }
  catch (e) { raw = String(e.stdout || ""); }
  const l = raw.trim().split("\n").pop() || "";
  try { return JSON.parse(l); } catch { return { ok: false, raw: l.slice(0, 300) }; }
}
const st = (n, r) => { log(n, JSON.stringify(r).slice(0, 260)); return r; };
const verb = (v) => pt(["verb", "--lease", L, "--inst", I, v], 60);
const keys = (s, t = 90) => pt(["keys", "--lease", L, "--inst", I, "--seq", s], t);
const mlog = () => { try { return fs.readFileSync(`${TE}/${I}/Melange/Melange.log`, "utf8"); } catch { return ""; } };
const grep = (re, from = 0) => mlog().slice(from).split("\n").filter((l) => re.test(l));
const alive = () => fs.existsSync(`${TE}/.va/leases/lease-${L}.json`);
const lua = (code, target) => pt(["lua", "--lease", L, "--inst", I, ...(target ? ["--target", target] : ["--mod", "va-spawns"]), code], 60);
const shot = (label) => pt(["grab", "--lease", L, "--inst", I, "--label", `t8-offline-gt-${TAG}-${label}`], 60);

// ---- the matches ----
const AI_SIDE = { 2: [3, 4], 3: [3, 3, 4], 4: [3, 3, 4, 4], 5: [1, 3, 3, 4, 4], 6: [1, 2, 3, 3, 4, 4] }; // alliance of each AI team; the two idle humans are alliances 1 and 2
const NAMES = ["House Varkesh", "House Morvane", "House Ildren", "House Tovash", "House Pellar", "House Qorin", "House Sedrak", "House Yolune"];
// n teams = 2 idle human teams (the frontend's) + (n - 2) stock CPU teams. teams.max 8 counts the humans, so 8 stock teams cannot be had
const doc = (n, w) => ({
  format: "melange-rules-1", name: `t8-offline ${n}x${w}`, mode: "vanilla/FETXT.Scheme.QuickGame",
  scheme: { TurnTime: 30000, WormHealth: 400 },
  teams: { max: 8, slots: 32, spawns: "safe", worms: [w, w], sides: [[1], [2]],
    ai: AI_SIDE[n - 2].map((sd, i) => ({ name: NAMES[i], level: 1 + (i % 5), persona: i % 2 ? "reaver" : "fremen", seed: 1000 + i, worms: w, side: sd })) },
});
const cpu = (n, w) => ({ n, w, name: `${n}x${w}`, doc: doc(n, w) });
const human4 = { n: 4, w: 8, name: "4x8-human", doc: { format: "melange-rules-1", name: "t8-offline 4x8", mode: "vanilla/FETXT.Scheme.QuickGame", scheme: { TurnTime: 15000, WormHealth: 400 }, teams: { slots: 32, spawns: "safe", worms: 8 } } };
const PLAN = {
  guard: { matches: [cpu(8, 4), cpu(8, 2)], ini: ["T8Probe.Enabled=1"], stock: true, mods: ["va-spawns", "mentat"] },
  counts: { matches: [cpu(5, 3), cpu(6, 3), cpu(7, 3)], ini: [], stock: true, mods: ["va-spawns", "mentat"] },
  space: { matches: [cpu(8, 4)], ini: [], stock: true, mods: ["va-spawns", "mentat", "kindjal", "sandtide", "foldspace"], vmq: true },
  ctl: { matches: [cpu(4, 8)], ini: [], stock: true, mods: ["va-spawns", "mentat", "kindjal", "sandtide", "foldspace"], vmq: true }, // control: 4 teams x 8, same mods, stock CPU shooters
  base: { matches: [human4], ini: [], stock: false, mods: ["va-spawns", "kindjal", "sandtide", "foldspace"], vmq: true, human: 4 },
}[PHASE];
if (PLAN && A.only) PLAN.matches = PLAN.matches.filter((m) => A.only.split(",").includes(m.name)); // --only 8x2 reruns one match
if (!PLAN || !BUILD) { console.log("usage: node t8-offline.mjs guard|counts|space|ctl|base --build <dist>"); process.exit(2); }

const QUICK2 = "moveto 20 740;wait 300;key RETURN;wait 3000;key RETURN;wait 4000;key DOWN;wait 500;key RETURN;wait 2500;key RETURN";
const QUICK4 = "moveto 20 740;wait 300;key RETURN;wait 3000;key RETURN;wait 4000;key DOWN;wait 500;key DOWN;wait 500;key DOWN;wait 500;key RETURN;wait 2500;key RETURN";
async function start(seq) {
  const at = mlog().length;
  for (let k = 0; k < 3; k++) {
    keys(seq, 120); const t = Date.now();
    while (Date.now() - t < 90000) { if (JSON.stringify(pt(["turn", "state", "--lease", L], 40)).includes('"scene":"match"')) { await sleep(3000); return at; } await sleep(2000); }
    keys("key ESCAPE;wait 1500;key ESCAPE;wait 1500");
  }
  throw Error("no match");
}
async function quit() {
  keys("key ESCAPE;wait 2500;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 600;key RETURN;wait 2500;key DOWN;wait 400;key RETURN;wait 4000", 120);
  for (let i = 0; i < 25; i++) { if (JSON.stringify(pt(["turn", "state", "--lease", L], 40)).includes('"scene":"menu"')) { await sleep(4000); return true; } await sleep(1000); }
  log("QUIT FAILED"); shot("quitfail"); return false;
}
function vmq(label) {
  let pid = 0;
  try { pid = JSON.parse(fs.readFileSync(`${TE}/.va/leases/lease-${L}.json`, "utf8")).launch?.[I]?.pid || 0; } catch { /* none */ }
  if (!pid || !fs.existsSync(VMQ)) return { label, error: "no pid or vmq" };
  const r = spawnSync(VMQ, [String(pid)], { encoding: "utf8", timeout: 30000 });
  let o; try { o = JSON.parse(String(r.stdout || "").trim()); } catch { o = { error: String(r.stdout || r.stderr || "").slice(0, 200) }; }
  const s = { label, pid, ...o }; log("vmq", JSON.stringify(s)); return s;
}
// turn order per alliance: no two turns in a row on one alliance, and the alliances and each alliance's teams rotate
function checkOrder(seq, all) {
  const bad = [], notes = []; // notes: a team skipped in the round robin (dead teams are skipped, so not a violation by itself)
  const ally = (t) => all[t]; const al = [...new Set(all)].sort((a, b) => a - b);
  for (let i = 1; i < seq.length; i++) if (ally(seq[i]) === ally(seq[i - 1])) bad.push(`turn ${i + 1}: team ${seq[i]} and ${seq[i - 1]} are one alliance`);
  const cyc = []; for (const t of seq) { if (cyc.includes(ally(t))) break; cyc.push(ally(t)); }
  for (let i = 0; i < seq.length; i++) if (ally(seq[i]) !== cyc[i % cyc.length]) { bad.push(`turn ${i + 1}: alliance ${ally(seq[i])}, the cycle says ${cyc[i % cyc.length]}`); break; }
  const last = {};
  for (const t of seq) { const a = ally(t), mem = all.map((x, k) => (x === a ? k : -1)).filter((k) => k >= 0); const p = last[a];
    if (p !== undefined && mem.length > 1) { const want = mem[(mem.indexOf(p) + 1) % mem.length]; if (t !== want) notes.push(`alliance ${a}: team ${t} followed ${p} (round-robin wanted ${want})`); }
    last[a] = t; }
  return { cycle: cyc, alliances: al, violations: bad, rrNotes: notes };
}

try {
  for (let k = 0; k < 2000 && !L; k++) {
    const r = pt(["lease", "--inst", I, "--guards", "on,matchStarted,allowKills,allowWater,allowEnd,freezeSec=90", "--max-minutes", String(A.minutes || 90), "--agent", "t8-offline-gt", "--purpose", `t8-offline-gt ${PHASE} ${TAG}`, "--wait", "3600"], 3700);
    if (r.ok && r.lease) L = r.lease.id; else { log("lease wait", JSON.stringify(r).slice(0, 160)); await sleep(3000); }
  }
  log("lease", L); REC.lease = L;
  const path = { "va-probe": `${TM}/va-probe`, "va-spawns": SPAWNS_MOD, mentat: MENTAT, kindjal: `${MODS_DIR}/kindjal`, sandtide: `${MODS_DIR}/sandtide`, foldspace: `${MODS_DIR}/foldspace` };
  const ids = ["va-probe", ...PLAN.mods];
  const ini = ["Wormsign.Record=0", ...(PLAN.stock ? ["Testing.Enabled=1", "CpuTest.StockRoster=1"] : []), ...PLAN.ini];
  if (!st("deploy", pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", ids.map((x) => `${x}=${path[x]}`).join(","), "--only", ids.join(","), "--exempt", "va-probe,va-spawns", "--ini", "Rules.Dir=Melange/rules-t8off", ...ini.flatMap((x) => ["--ini", x])], 400)).ok) throw Error("deploy");
  if (!st("launch", pt(["launch", "--lease", L, "--inst", I, "--ready-sec", "420"], 460)).ok) throw Error("launch");
  st("boot", pt(["flow", "boot", "--lease", L, "--inst", I], 300));
  REC.boot = grep(/address space:|Melange 0\.|OOM|out of memory/i).slice(0, 8);
  REC.bootVmq = PLAN.vmq ? vmq("boot") : null;
  for (const M of PLAN.matches) {
    const R = { name: M.name, teams: M.n, worms: M.w, problems: [] };
    verb("rules.local off");
    let r; for (let k = 0; k < 10; k++) { r = pt(["rpc", "--lease", L, "--inst", I, "rules.set", JSON.stringify({ doc: M.doc, source: "t8-offline-gt" })], 60); if (r.ok && r.result?.ok) break; await sleep(2000); }
    st("rules.set " + M.name, r); if (!r.result?.ok) throw Error("rules.set");
    st("local", verb("rules.local on"));
    const at = await start(PLAN.human ? QUICK4 : QUICK2);
    verb("teams.status"); verb("teams.t8"); if (PHASE === "guard") verb("teams.t8probe selftest"); await sleep(1500);
    for (const l of grep(/\[teams|\[t8|PROBE|CpuTest|ERROR|ASSERT/, at)) log(l.slice(0, 420));
    let c; for (let k = 0; k < 40; k++) { c = lua("return wum.json.encode(SPAWNS.check({}))"); if (!/"pending\\?":\s*true/.test(JSON.stringify(c))) break; await sleep(1000); }
    R.spawnsCheck = JSON.stringify(c).slice(0, 600); log("SPAWNS", R.spawnsCheck);
    const tj = lua("return wum.json.encode(wum.game.teams())"); const tx = JSON.stringify(tj);
    const ally = []; for (const t of (tj.value || [])) if (Number.isInteger(t.slot)) ally[t.slot] = t.alliance;
    R.alliances = ally; log("alliances", ally.join(" "), "of", tx.slice(0, 200));
    R.worms = lua("local s='' for _,w in ipairs(wum.game.worms()) do s=s..w.slot..':'..w.team..' ' end return s").text ?? null;
    if (PLAN.vmq) R.vmqLoaded = vmq(`${M.name}-loaded`);
    shot(`${M.name}-start`);
    let order = [], last = 0, t0 = Date.now(), shotDone = false;
    while (last < TURNS && alive() && Date.now() - t0 < TURNS * 120000) {
      const tl = grep(/\[testtools\] turn \d+ started|\[m2t\] digest turn\d+ /, at).pop() || ""; const tn = +((tl.match(/turn (\d+) started/) || tl.match(/digest turn(\d+) /) || [])[1] || 0);
      if (tn > last) {
        // the team is the game's own "[testtools] turn N started (team T)" (0.20: no such line, so ask the match VM); a Lua sample can come late
        const tm = (tl.match(/started \(team (\d+)\)/) || [])[1];
        let team = tm === undefined ? NaN : +tm;
        if (!Number.isFinite(team)) { await sleep(1500); const ct = pt(["lua", "--lease", L, "--inst", I, "--target", "match", "return tostring(GetData('CurrentTeamIndex'))"], 60); team = parseInt(String(ct.text ?? ct.value ?? JSON.stringify(ct)).replace(/\D+/g, " ").trim().split(" ")[0], 10); }
        last = tn;
        order.push(Number.isFinite(team) ? team : -1); log("turn", tn, "team", team);
        if (last >= 6 && !shotDone) { shotDone = true; shot(`${M.name}-t6`); }
      }
      await sleep(2000);
    }
    R.turns = last; R.order = order;
    if (!alive()) throw Error("lease gone mid-match");
    if (PLAN.vmq) R.vmqEnd = vmq(`${M.name}-end`);
    if (PHASE === "guard") { verb("teams.t8probe"); verb("teams.t8 dump"); }
    await sleep(1500); shot(`${M.name}-end`);
    R.t8 = grep(/\[t8\]|PROBE|\[t8hud\]/, at).slice(-40).map((l) => l.slice(0, 600));
    R.hud = grep(/\[t8hud\] drawing the bars/).length; // logged once per process, so look at the whole log
    R.asserts = grep(/ASSERT/, at).map((l) => l.slice(0, 300));
    // engine noise that every 0.20 match shows too: cosmetics "must be explicitly loaded", the GameBrowser line. The mods' payload/particle
    // HRESULT asserts and "Store Shots Fired" also show with 4 teams on the same build (phase ctl): counted apart, not a team-index sign
    const HRES = /hRes.*fail: (897|1187) @ ..(PayloadGraphic|ParticleEmitterEffect)Entity/;
    R.hres = R.asserts.filter((l) => HRES.test(l)).length; R.asserts = R.asserts.filter((l) => !HRES.test(l));
    R.storeShots = grep(/Store Shots Fired/, at).length;
    R.errors = grep(/\bERROR\b|out of memory|address space low|EXCEPTION|CRASH|\*\*\*Error/i, at).filter((l) => !/Xrm\s+\| Error creating .* must be explicitly loaded|non-NULL GameBrowser|Store Shots Fired/.test(l)).map((l) => l.slice(0, 300));
    R.addressLine = grep(/address space:/).slice(-3);
    if (ally.length >= M.n && M.n > 4 && order.length) R.order = { seq: order, ...checkOrder(order, ally.slice(0, M.n)), teamsSeen: [...new Set(order)].sort((a, b) => a - b) };
    if (R.turns < TURNS) R.problems.push(`only ${R.turns} turns`);
    if (R.asserts.length) R.problems.push(`${R.asserts.length} ASSERT`);
    if (R.errors.length) R.problems.push(`${R.errors.length} ERROR lines`);
    if (M.n > 4 && PLAN.stock && !R.hud) R.problems.push("no HUD bars log line");
    if (PHASE === "guard") { const hits = R.t8.join("\n"); R.probe = hits.slice(-1500); }
    log("RESULT", JSON.stringify({ ...R, t8: undefined, errors: R.errors.slice(0, 3) }).slice(0, 1500));
    REC.matches.push(R);
    if (!(await quit())) throw Error("quit failed");
  }
  REC.collect = pt(["collect", "--lease", L, "--scenario", `t8-offline-gt-${PHASE}-${TAG}`, "--worktree", HERE + "/../../.."], 200);
  REC.melangeLog = `${OUT}/${PHASE}-${TAG}-Melange.log`;
} catch (e) { if (L && !alive()) L = null; log("ERROR", e.message); REC.error = e.message; if (L) shot("err"); }
finally {
  try { fs.writeFileSync(`${OUT}/${PHASE}-${TAG}-Melange.log`, mlog()); } catch { /* ok */ }
  fs.writeFileSync(`${OUT}/${PHASE}-${TAG}.json`, JSON.stringify(REC, null, 1));
  if (L) st("release", pt(["release", "--id", L], 200));
}
log("END"); process.exit(0);
