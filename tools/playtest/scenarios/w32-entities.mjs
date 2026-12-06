// w32-entities.mjs: in-game checks of the 32-worm entities layer (task w32-entities; docs/w32-re.md "Entities layer").
// One solo lease (W by default) with the entities build ([Teams] W32Trace=1: logging mid hooks on the entity sites),
// va-probe, va-spawns and va-kit; an Erg Test Quick Game (level.test, human teams) on DinerMight. Per-worm state comes
// from `teams.w32` ([w32] status {...}: poison / bubble per slot, trace counters) and the `[w32] trace` lines.
//
// Step commands (one lease held across several calls; state in <out>/<tag>.state.json):
//   node w32-entities.mjs lease  [--tag t] [--slots 32|16] [--counts 8,8,8,8]   lease, deploy, launch, boot, start the Test
//   node w32-entities.mjs status --tag t                                         teams.w32 status, turn, worms (short)
//   node w32-entities.mjs give --tag t                                           BubbleTrouble, SentryGun, GasCanister x9, all teams
//   node w32-entities.mjs place --tag t --slots 16,24 [--dx 1.2] [--dz 0] [--y 0.3] [--near <slot>]   park worms beside a worm
//   node w32-entities.mjs weapon --tag t --name kUtilityBubbleTrouble            select for the active worm
//   node w32-entities.mjs fire --tag t [--ms 300] [--input Fire]                  hold an input
//   node w32-entities.mjs drive --tag t --hold AimUp --ms 400
//   node w32-entities.mjs watch --tag t --sec 12                                 poll status, collect trace lines
//   node w32-entities.mjs endturn --tag t ; waitplay --tag t [--human]           end the turn; wait for the next play phase
//   node w32-entities.mjs shot --tag t --label scanner
//   node w32-entities.mjs check --tag t --name n --pass 1 --detail "..."         record a check
//   node w32-entities.mjs release --tag t                                        asserts, quit, collect, release, verdict
//
// pt is the integration worktree's (melange-wt-020). Build default: melange-wt-020's dist-va-w32 (the integration build; w32-entities ran dist-va-w32ent).
import fs from "node:fs";
import { spawnSync } from "node:child_process";
import { loadConfig } from "../lib/config.mjs";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import * as E from "../lib/evidence.mjs";

const PT = "C:/Users/Jamin/Desktop/melange-wt-020/tools/playtest/pt.mjs";
const NODE = process.execPath;
const argv = process.argv.slice(2);
const A = { _: [] };
for (let i = 0; i < argv.length; i++) {
  if (argv[i].startsWith("--")) { const k = argv[i].slice(2); A[k] = argv[i + 1] !== undefined && !argv[i + 1].startsWith("--") ? argv[++i] : true; }
  else A._.push(argv[i]);
}
const CMD = String(A._[0] || "status");
const TAG = String(A.tag || "a");
const cfg = loadConfig();
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const OUT = String(A.out || `${process.env.TEMP || "C:/Temp"}/w32-entities`).replace(/\\/g, "/");
fs.mkdirSync(OUT, { recursive: true });
const LOGF = `${OUT}/progress-${TAG}.log`;
const STATE = `${OUT}/${TAG}.state.json`;
const note = (...m) => {
  const line = `${new Date().toISOString().slice(11, 23)} [${CMD}] ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`;
  console.error(line);
  fs.appendFileSync(LOGF, line + "\n");
};
const DESKTOP = "C:/Users/Jamin/Desktop";
const WT = `${DESKTOP}/melange-wt-020`;
const BUILD = String(A.build || `${WT}/dist-va-w32`);
const MODS = {
  "va-probe": `${DESKTOP}/melange-private/testmods/va-probe`,
  "va-spawns": `${DESKTOP}/melange-private-wt-w32/testmods/va-spawns`,
  "va-kit": `${DESKTOP}/melange-private/testmods/va-kit`,
};
const S = fs.existsSync(STATE) ? JSON.parse(fs.readFileSync(STATE, "utf8")) : { tag: TAG, checks: {}, log: [] };
const save = () => fs.writeFileSync(STATE, JSON.stringify(S, null, 1));
const out = (o) => { console.log(JSON.stringify(o)); };

function pt(args, timeoutSec = 300) {
  const r = spawnSync(NODE, [PT, ...args, "--timeout", String(Math.min(540, timeoutSec - 15))], { encoding: "utf8", windowsHide: true, timeout: timeoutSec * 1000, maxBuffer: 64 << 20 });
  const line = String(r.stdout || "").trim().split("\n").pop() || "";
  try { return JSON.parse(line); } catch { return { ok: false, error: `pt ${args[0]}: no JSON (${String(r.stderr || "").trim().slice(-300)})` }; }
}

function gameOf(lease, inst) {
  const info = G.readInfo(cfg, lease, inst);
  const x = { inst, info, conn: null };
  x.connect = async () => { const u = G.oasisUrl(cfg, inst, info)?.url; if (!u) throw new Error("no Oasis URL"); x.conn = await O.open(u); return x; };
  x.call = async (m, p = {}, t = 20000) => {
    for (let i = 0; i < 3; i++) {
      try { if (!x.conn) await x.connect(); return await x.conn.call(m, p, t); }
      catch (e) { if (e instanceof O.RpcError && e.code !== -1) throw e; try { x.conn?.close?.(); } catch { /* */ } x.conn = null; await sleep(1500); }
    }
    throw new Error(`${m} failed 3 times`);
  };
  const ev = async (target, code, mod) => {
    const r = await x.call("lua.eval", { target, code, ...(mod ? { mod } : {}) });
    if (!r.ok) throw new Error(r.text);
    try { return JSON.parse(r.text); } catch { return r.text; }
  };
  x.lua = (code) => ev("client", code);
  x.spawns = (code) => ev("mod", code, "va-spawns");
  x.mark = () => G.takeMark(cfg, inst, info);
  x.melange = (since, grep, limit = 600) => G.readLogs(cfg, inst, info, { since, src: "melange", grep, limit }).lines.map((l) => G.logMsg(l));
  x.w32 = async () => {
    for (let i = 0; i < 3; i++) {
      try {
        const r = await G.runSequence(cfg, inst, info, ["teams.w32"], { waitSec: 30 });
        const l = (r.lines || []).map((s) => G.logMsg(s)).reverse().find((s) => s.includes("[w32] status "));
        if (l) return JSON.parse(l.slice(l.indexOf("[w32] status ") + 13));
      } catch (e) { note("teams.w32", e.message); }
      await sleep(1500);
    }
    return null;
  };
  x.close = () => { try { x.conn?.close?.(); } catch { /* */ } };
  return x;
}

const check = (name, pass, detail) => {
  S.checks[name] = { pass: !!pass, detail };
  note(`CHECK ${name}: ${pass ? "PASS" : "FAIL"} ${typeof detail === "string" ? detail : JSON.stringify(detail)}`.slice(0, 900));
  save();
};
async function turnNow(g) {
  try { return await g.lua("local t=wum.game.turn() local m=wum.game.match() return wum.json.encode({i=m.turnsStarted,team=t.team,worm=t.worm,phase=t.phase,left=t.timeLeft})"); }
  catch (e) { note("turn read", e.message); return null; }
}
async function worms(g) {
  try { return await g.lua("local r={} for _,w in ipairs(wum.game.worms() or {}) do r[#r+1]={s=w.slot,t=w.team,h=w.health,a=w.alive,p={w.pos.x,w.pos.y,w.pos.z}} end return wum.json.encode(r)"); }
  catch (e) { note("worms read", e.message); return []; }
}
const FATAL = /kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|Unhandled|exception/;
const assertsSince = (g, mark) => g.melange(mark, "ASSERT|[Aa]ssert|kMaxWorms|m_nFreeActorListIndex|CommentService|ACTOR POOL|Unhandled|exception|HANG", 300);
async function shot(label) {
  const r = pt(["grab", "--lease", S.lease, "--inst", S.inst, "--label", `w32-entities-${TAG}-${label}`], 90);
  note("shot", label, r.file || r.error || JSON.stringify(r).slice(0, 200));
  (S.shots ||= []).push({ label, file: r.file || null });
  save();
  return r.file || null;
}

async function cmdLease() {
  const sf = fs.statfsSync("C:/");
  const free = Math.round((sf.bavail * sf.bsize) / 1e9);
  if (free < 15) throw new Error(`C: has ${free} GB free (< 15): stopped before a lease`);
  const inst = String(A.inst || "W");
  let L = null;
  for (let k = 0; !L && k < 120; k++) {
    const r = pt(["lease", "--inst", inst, "--guards", A.guards || "on,matchStarted", "--max-minutes", String(A.minutes || 30), "--agent", "w32-entities", "--purpose", `w32-entities ${TAG}`, "--wait", "40"], 80);
    if (r.ok && r.lease) L = r.lease.id; else { note("lease busy", String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(15000); }
  }
  if (!L) throw new Error("no lease");
  Object.assign(S, { lease: L, inst, build: BUILD, startedAt: new Date().toISOString(), checks: {}, shots: [] });
  save();
  note("lease", L);
  const mods = Object.entries(MODS).map(([k, v]) => `${k}=${v}`).join(",");
  const dargs = ["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", mods, "--only", Object.keys(MODS).join(","), "--exempt", "va-probe,va-spawns",
    "--ini", `Rules.Dir=Melange/rules-w32-entities-${TAG}`, "--ini", "Erg.ProjectsDir=Melange/erg-w32-entities", "--ini", "Testing.Enabled=1", "--ini", "Teams.W32Trace=1"];
  if (A.worms32 !== undefined) dargs.push("--ini", `Teams.Worms32=${A.worms32}`);
  const dep = pt(dargs);
  if (!dep.ok) throw new Error(`deploy: ${JSON.stringify(dep).slice(0, 400)}`);
  const la = pt(["launch", "--lease", L, "--inst", inst]);
  if (!la.ok) throw new Error(`launch: ${JSON.stringify(la).slice(0, 400)}`);
  const bo = pt(["flow", "boot", "--lease", L, "--inst", inst], 200);
  if (!bo.ok) note("boot flow said", JSON.stringify(bo).slice(0, 300));
  const g = gameOf(L, inst);
  await g.connect();
  const boot = await g.w32();
  S.statusBoot = boot;
  check("boot: ready, entities installed, trace on", boot?.ready === true && boot?.trace?.on === true && boot?.sites?.checks >= 185, { ready: boot?.ready, checks: boot?.sites?.checks, fnv: boot?.fnv, trace: boot?.trace?.on });
  S.mark = g.mark();
  save();
  const counts = String(A.counts || "8,8,8,8").split(",").map(Number);
  const slots = Number(A.slots || 32);
  const body = { base: A.map || "Multi.DinerMight", teams: counts.map((n) => ({ human: true, worms: n })), spawns: "safe", ...(slots === 32 ? { slots: 32 } : {}) };
  const r = await g.call("level.test", body, 30000);
  note("level.test", JSON.stringify(r).slice(0, 300));
  let playing = false;
  for (let i = 0; i < 100 && !playing; i++) { await sleep(1000); try { playing = !!(await g.call("level.test.probe", {}))?.probe?.playing; } catch { /* */ } }
  await sleep(4000);
  const st = await g.w32();
  S.statusStart = st;
  const want = counts.reduce((a, b) => a + b, 0);
  check(`start: mode ${slots}, ${want} active`, playing && st?.mode === slots && st?.active === want, { mode: st?.mode, active: st?.active, mask: st?.activeMask, teams: st?.teams });
  g.close();
  out({ ok: true, lease: L, status: st });
}

async function withGame(fn) {
  if (!S.lease) throw new Error("no lease in the state file: run lease first");
  const g = gameOf(S.lease, S.inst);
  await g.connect();
  try { return await fn(g); } finally { g.close(); }
}

const short = (st) => st && ({ mode: st.mode, active: st.active, activeWorm: st.activeWorm, teams: st.teams, poison: st.poison, bubble: st.bubble, health: st.health, trace: st.trace });

async function main() {
  if (CMD === "lease") return cmdLease();
  if (CMD === "check") { check(String(A.name), A.pass === "1" || A.pass === true, String(A.detail || "")); return out({ ok: true }); }
  if (CMD === "shot") { const f = await shot(String(A.label || "shot")); return out({ ok: !!f, file: f }); }
  if (CMD === "release") return cmdRelease();
  return withGame(async (g) => {
    if (CMD === "status") {
      const st = await g.w32();
      const t = await turnNow(g);
      const w = A.worms ? await worms(g) : undefined;
      return out({ turn: t, status: short(st), worms: w });
    }
    if (CMD === "give") {
      const names = String(A.names || "BubbleTrouble,SentryGun,GasCanister").split(",");
      const set = names.map((n) => `inv.${n} = 9`).join("; ");
      const r = await g.call("level.test.lua", { code: `for _, t in {0, 1, 2, 3} do for _, n in {"Inventory.Alliance0" .. t, "Inventory.Team0" .. t} do local lock, inv = EditContainer(n); ${set}; CloseContainer(lock) end end return "given"` });
      await sleep(1500);
      const r2 = await g.call("level.test.lua", {});
      note("give", JSON.stringify(r2?.runs?.slice(-1)).slice(0, 300));
      return out({ queued: r, runs: r2?.runs?.slice(-1) });
    }
    if (CMD === "place") {
      const ws = await worms(g);
      const st = await g.w32();
      const near = A.near !== undefined ? Number(A.near) : st?.activeWorm;
      const base = ws.find((w) => w.s === near);
      if (!base) throw new Error(`no worm ${near}`);
      const slots = String(A.slots).split(",").map(Number);
      const dx = Number(A.dx ?? 1.2), dz = Number(A.dz ?? 0), dy = Number(A.y ?? 0.3);
      const res = [];
      for (let k = 0; k < slots.length; k++) {
        const side = k % 2 === 0 ? 1 : -1, ring = Math.floor(k / 2) + 1;
        const pos = [base.p[0] + side * dx * ring, base.p[1] + dy, base.p[2] + dz * ring];
        const r = await g.call("level.test.placeWorm", { worm: slots[k], pos });
        res.push({ slot: slots[k], pos: pos.map((v) => +v.toFixed(2)), queued: r?.queued });
        await sleep(300);
      }
      await sleep(1500);
      const after = (await worms(g)).filter((w) => slots.includes(w.s) || w.s === near).map((w) => ({ s: w.s, p: w.p.map((v) => +v.toFixed(2)), h: w.h }));
      note("place", near, JSON.stringify(res), JSON.stringify(after));
      return out({ near, base: base.p, res, after });
    }
    if (CMD === "weapon") {
      const r = await g.call("level.test.selectWeapon", { weapon: String(A.name) });
      note("weapon", A.name, JSON.stringify(r).slice(0, 300));
      return out(r);
    }
    if (CMD === "fire" || CMD === "drive") {
      const hold = String(A.hold || A.input || "Fire").split(",");
      const r = await g.call("input.drive", { hold, ms: Number(A.ms || 300) });
      note(CMD, hold, A.ms || 300, JSON.stringify(r).slice(0, 200));
      return out(r);
    }
    if (CMD === "endturn") { const r = await g.call("level.test.endTurn", {}); note("endturn", JSON.stringify(r)); return out(r); }
    if (CMD === "waitplay") {
      const t0 = await turnNow(g);
      for (let i = 0; i < 90; i++) {
        await sleep(1000);
        const t = await turnNow(g);
        if (t && t.phase === "play" && (A.same || t.i !== t0?.i)) { const st = await g.w32(); note("waitplay", JSON.stringify(t), st?.activeWorm); return out({ turn: t, activeWorm: st?.activeWorm }); }
      }
      return out({ ok: false, error: "no play phase in 90 s" });
    }
    if (CMD === "watch") {
      const mark = g.mark();
      const sec = Number(A.sec || 12);
      const t0 = Date.now();
      const seen = { bubble: new Set(), poison: new Set(), pending: new Set() };
      let st = null;
      while (Date.now() - t0 < sec * 1000) {
        st = await g.w32();
        if (st) for (let i = 0; i < 32; i++) {
          if (st.bubble?.[i] === "B") seen.bubble.add(i);
          if (st.poison?.[i] === "P") seen.poison.add(i);
          if (st.poison?.[i] === "p") seen.pending.add(i);
        }
        await sleep(1000);
      }
      const trace = g.melange(mark, "\\[w32\\] trace", 200);
      const res = { bubble: [...seen.bubble], poison: [...seen.poison], pending: [...seen.pending], trace: st?.trace, lines: trace.slice(-30) };
      (S.watches ||= []).push({ at: new Date().toISOString(), label: A.label || "", ...res, health: st?.health });
      save();
      note("watch", JSON.stringify(res).slice(0, 1500));
      return out(res);
    }
    if (CMD === "bubble") {
      // Bubble Trouble by the active worm with two enemies straight in front (7 and 12 units)
      const me = (await turnNow(g))?.worm;
      const w = await g.lua("local t=wum.game.turn() for _,w in ipairs(wum.game.worms()) do if w.slot==t.worm then return wum.json.encode({p={w.pos.x,w.pos.y,w.pos.z},yaw=w.yaw,team=w.team}) end end");
      const ws = await worms(g);
      const foes = ws.filter((x) => x.t !== w.team && x.a).map((x) => x.s).slice(0, 2);
      for (const [k, d] of [[0, 7], [1, 12]]) await g.call("level.test.placeWorm", { worm: foes[k], pos: [w.p[0] + d * Math.sin(w.yaw), w.p[1] + 0.5, w.p[2] + d * Math.cos(w.yaw)] });
      await sleep(1500);
      await g.call("level.test.selectWeapon", { weapon: "kUtilityBubbleTrouble" });
      await sleep(2000);
      const kinds = async () => ((await g.call("entities.list", {}, 30000)) || []).filter((e) => /ubble/.test(e.type)).map((e) => e.type);
      const seen = new Set();
      for (const inp of [["Fire", 300], ["FireUtil", 300], ["Fire", 2500]]) {
        await g.call("input.drive", { hold: [inp[0]], ms: inp[1] });
        for (let i = 0; i < 4; i++) { await sleep(1000); (await kinds()).forEach((k) => seen.add(k)); }
      }
      const st = await g.w32();
      note("bubble", me, foes, [...seen], st?.bubble);
      return out({ worm: me, foes, entities: [...seen], bubble: st?.bubble, trace: st?.trace });
    }
    if (CMD === "sentry") {
      // the active worm to the diner floor, the sentry gun, then turn / aim / fire until a NewSentryGunLogicEntity exists
      const st = await g.w32();
      const me = st?.activeWorm;
      const at = (A.at ? String(A.at) : "-612,70.6,86").split(",").map(Number);
      await g.call("level.test.placeWorm", { worm: me, pos: at });
      await sleep(1500);
      await g.call("level.test.selectWeapon", { weapon: "kWeaponSentryGun" });
      await sleep(1500);
      const has = async () => ((await g.call("entities.list", {}, 30000)) || []).some((e) => e.type === "NewSentryGunLogicEntity");
      let placed = await has(), tries = 0;
      while (!placed && tries < 6) {
        tries++;
        await g.call("input.drive", { hold: ["TurnLeft"], ms: 600 }); await sleep(900);
        await g.call("input.drive", { hold: ["AimDown"], ms: 500 }); await sleep(800);
        await g.call("input.drive", { hold: ["Fire"], ms: 300 }); await sleep(3000);
        placed = await has();
      }
      note("sentry", me, "placed", placed, "tries", tries);
      return out({ owner: me, placed, tries });
    }
    if (CMD === "rpc") { const r = await g.call(String(A.method), JSON.parse(String(A.params || "{}")), 30000); return out(r); }
    if (CMD === "lua") { const r = await g.call("level.test.lua", { code: String(A.code) }); await sleep(1200); const r2 = await g.call("level.test.lua", {}); return out(r2?.runs?.slice(-1)); }
    if (CMD === "asserts") { const a = assertsSince(g, S.mark); return out({ n: a.length, fatal: a.filter((l) => FATAL.test(l)), sample: a.slice(0, 10) }); }
    throw new Error(`unknown command ${CMD}`);
  });
}

async function cmdRelease() {
  if (!S.lease) throw new Error("no lease");
  try {
    await withGame(async (g) => {
      const a = assertsSince(g, S.mark);
      S.asserts = a;
      check("no kMaxWorms/actor/CommentService assert, no exception", a.filter((l) => FATAL.test(l)).length === 0, { asserts: a.length, fatal: a.filter((l) => FATAL.test(l)).slice(0, 4), sample: a.slice(0, 6) });
      S.traceLines = g.melange(S.mark, "\\[w32\\] trace", 400);
      S.statusEnd = await g.w32();
      try { await g.call("level.test.quit", {}); } catch { /* */ }
      for (let i = 0; i < 40; i++) {
        await sleep(1000);
        try { const s = await g.lua("return wum.json.encode({wum.game.scene(), wum.game.inMatch()})"); if (s[0] === "menu" && !s[1]) break; } catch { /* */ }
      }
      await sleep(2500);
      const q = await g.w32();
      S.statusQuit = q;
      check("quit: mode 16, Active 16..31 cleared", q?.mode === 16 && q?.active16plus === 0, { mode: q?.mode, active16plus: q?.active16plus });
    });
  } catch (e) { note("release pre-checks", e.message); }
  const col = pt(["collect", "--lease", S.lease, "--scenario", `w32-entities-${TAG}`, "--worktree", WT], 200);
  note("collect", col.ok, col.error || "");
  const r = pt(["release", "--id", S.lease], 240);
  note("release", S.lease, r.ok, "endReason", r.endReason || r.lease?.endReason, "save changed:", r.save?.changed);
  S.release = { ok: r.ok, save: r.save, endReason: r.endReason || r.lease?.endReason };
  const checks = Object.entries(S.checks).flatMap(([k, v]) => ["--check", `${k.replace(/[=]/g, "-")}=${v.pass ? "pass" : "fail"}:${String(typeof v.detail === "string" ? v.detail : JSON.stringify(v.detail)).slice(0, 200).replace(/[\r\n]/g, " ")}`]);
  const v = pt(["verdict", "--lease", S.lease, "--scenario", `w32-entities-${TAG}`, ...checks, "--finish"], 240);
  note("verdict", v.ok, JSON.stringify(v.verdict?.pass ?? v.pass ?? v.error ?? "").slice(0, 200));
  S.verdict = { ok: v.ok, pass: v.verdict?.pass ?? v.pass, file: `${E.runDir(cfg, S.lease)}/verdict.json` };
  save();
  out({ ok: true, release: S.release, verdict: S.verdict, checks: Object.fromEntries(Object.entries(S.checks).map(([k, v]) => [k, v.pass])) });
}

try { await main(); } catch (e) { note("FAILED", e.stack || e.message); out({ ok: false, error: e.message }); process.exitCode = 1; }
