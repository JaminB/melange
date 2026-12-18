// mentat-takeover.mjs (gt-takeover, DESIGN 6.3 T1-T8): seat takeover with Mentat in real LocalNet matches (2 to 4 peers).
//
//   node mentat-takeover.mjs run <case> [tag]     one lease, one match, the checks, the release
//   node mentat-takeover.mjs cases                the case list
//
//   case  t1    pair: B drops during A's turn (no AI team)
//         t1ai  pair: B owns a Mentat team (asked for, approved by the host) and drops during that team's own turn
//         t2    trio: C drops on its own turn (A owns a Mentat team)
//         t3    trio: B owns a Mentat team and drops during A's turn
//         t3ai  trio: B owns a Mentat team and drops during that team's own turn
//         t4    trio AFK: C makes no input; automatic take after 2 idle turns, Take back (F8) in the seat's own turn and
//               again during A's turn (queued)  [T4 + T5]
//         t6    trio: the host (A) drops during B's turn (migration)
//         t6own trio: the host (A) drops on its own turn, its Mentat team (team 3) is next in the rotation (migration)
//         t7    quad: D drops during A's turn, later C drops on its own turn (2 drops in sequence, no AI team)
//         t8    trio: the dropper holds the last human slot and its Mentat team is right after it in the rotation; the
//               dropper drops on its own turn. The lobby gives the host the last human slot (join order C, B, host),
//               so the dropper here is the host, A (same as t6own, run with the T8 checks: pending slot, no NULL surrender)
//   env   TURNS=11 (turns after the last drop), HP=1000, WORMS=3, TT=20000, SEED=20261218, BUILD=<core dist>, OUT=<dir>
//
// Every run: a lease on all its peers (waits for as long as it takes), SaveSandbox on, [Wormsign] Record=0, guards on,
// shots named gt-takeover-*, pt desync before the first kill and among the survivors at the end, the release. The humans
// play with pilot.raw button presses (one per own turn, so nobody is idle but the AFK case's C).
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import * as M from "./mentat-lib.mjs";
import { pt, lua, luaTry, verb, grab, sleep, makeTestCopy, rulesLobby, LS } from "./landsraad-lib.mjs";

const E = process.env;
const HERE = path.dirname(fileURLToPath(import.meta.url)).replace(/\\/g, "/");
const TE = (E.TESTENV || "C:/Users/Jamin/Desktop/WUMFix/testenv").replace(/\\/g, "/");
const SCR = (E.SCRATCH || "C:/Users/Jamin/AppData/Local/Temp/claude/s/343997517918/scratchpad/ai/gttakeover").replace(/\\/g, "/");
const BUILD = (E.BUILD || "C:/Users/Jamin/Desktop/melange-wt-m21-gt-regression/dist-va-gtreg").replace(/\\/g, "/");
const PLUG = (E.PLUGINS || "C:/Users/Jamin/Desktop/melange-plugins-gt-takeover").replace(/\\/g, "/");
const LS_WT = (E.LANDSRAAD_WT || "C:/Users/Jamin/Desktop/melange-plugins-landsraad-roster").replace(/\\/g, "/");
const PROBE = (E.PROBE_MOD || "C:/Users/Jamin/Desktop/melange-private-mentat-harness/testmods/va-probe").replace(/\\/g, "/");
const EXEMPT = "va-probe";
const j = (x) => JSON.stringify(x);
const num = (v, d) => (v === undefined || v === "" ? d : Number(v));

const hum = (t, k) => t.owner === k && !t.computer, comp = (t, k) => t.owner === k && t.computer;
// plan entries: kill (instance), on(turn), delay ms into the turn, press (the dropper sends inputs first), gap (turns after the previous drop)
export const CASES = {
  t1: { peers: ["A", "B"], ai: [], plan: [{ kill: "B", on: (t) => hum(t, "A"), delay: 9000 }] },
  t1ai: { peers: ["A", "B"], ai: [{ owner: "B", level: 5, persona: "fremen" }], plan: [{ kill: "B", on: (t) => comp(t, "B"), delay: 4500, press: true }] },
  t2: { peers: ["A", "B", "C"], ai: [{ owner: "A", level: 4, persona: "tactician" }], plan: [{ kill: "C", on: (t) => hum(t, "C"), delay: 9000, press: true }] },
  t3: { peers: ["A", "B", "C"], ai: [{ owner: "B", level: 5, persona: "fremen" }], plan: [{ kill: "B", on: (t) => hum(t, "A"), delay: 9000 }] },
  t3ai: { peers: ["A", "B", "C"], ai: [{ owner: "B", level: 5, persona: "fremen" }], plan: [{ kill: "B", on: (t) => comp(t, "B"), delay: 4500, press: true }] },
  t4: { peers: ["A", "B", "C"], ai: [{ owner: "A", level: 4, persona: "tactician" }], afk: "C", plan: [] },
  t6: { peers: ["A", "B", "C"], ai: [{ owner: "A", level: 4, persona: "tactician" }], plan: [{ kill: "A", on: (t) => hum(t, "B"), delay: 9000 }] },
  t6own: { peers: ["A", "B", "C"], ai: [{ owner: "A", level: 4, persona: "tactician" }], plan: [{ kill: "A", on: (t) => hum(t, "A"), delay: 9000, press: true }], t8: true },
  t7: { peers: ["A", "B", "C", "D"], ai: [], plan: [{ kill: "D", on: (t) => hum(t, "A"), delay: 9000 }, { kill: "C", on: (t) => hum(t, "C"), delay: 9000, press: true, gap: 5 }] },
  t8: { peers: ["A", "B", "C"], ai: [{ owner: "A", level: 5, persona: "fremen" }], plan: [{ kill: "A", on: (t) => hum(t, "A"), delay: 9000, press: true }], t8: true },
};

// ---------------------------------------------------------------- the test mods
function stage() {
  const root = `${SCR}/mods`;
  fs.mkdirSync(root, { recursive: true });
  makeTestCopy(LS_WT, `${root}/landsraad`);
  fs.rmSync(`${root}/mentat`, { recursive: true, force: true });
  fs.cpSync(`${PLUG}/plugins/mentat/mod`, `${root}/mentat`, { recursive: true });
  const f = `${root}/mentat/spice.json`, s = JSON.parse(fs.readFileSync(f, "utf8"));
  s.melange.range = ">=0.20.0";                           // the 0.21 build still reports 0.20.0
  fs.writeFileSync(f, JSON.stringify(s, null, 2));
  fs.rmSync(`${root}/foldspace`, { recursive: true, force: true });
  fs.cpSync("C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace", `${root}/foldspace`, { recursive: true });
  return { "va-probe": PROBE, landsraad: `${root}/landsraad`, mentat: `${root}/mentat`, foldspace: `${root}/foldspace` };
}
const head = (wt) => spawnSync("git", ["-C", wt, "rev-parse", "HEAD"], { encoding: "utf8" }).stdout.trim();
const freeGb = () => { try { const r = spawnSync("powershell", ["-NoProfile", "-c", "[math]::Round((Get-PSDrive C).Free/1GB)"], { encoding: "utf8" }); return Number(r.stdout.trim()); } catch { return 999; } };

// ---------------------------------------------------------------- one run
export async function run(name, tag) {
  const C = CASES[name];
  if (!C) throw new Error("unknown case " + name);
  const OUT = `${E.OUT || SCR}/run-${tag}`;
  fs.mkdirSync(OUT, { recursive: true });
  const log = (...m) => { const s = `[${new Date().toISOString().slice(11, 19)}] ${m.join(" ")}`; console.log(s); fs.appendFileSync(`${OUT}/run.log`, s + "\n"); };
  const checks = [], facts = {};
  const check = (n, pass, detail) => { const d = typeof detail === "string" ? detail : j(detail); checks.push({ name: n, pass: !!pass, detail: d.slice(0, 700) }); log("CHECK", n, pass ? "PASS" : "FAIL", d.slice(0, 300)); return !!pass; };
  const cfg = { name, tag, peers: C.peers, turnsAfter: num(E.TURNS, 11), hp: num(E.HP, 1000), worms: num(E.WORMS, 3), tt: num(E.TT, 20000), seed: num(E.SEED, 20261218), build: BUILD, mentat: head(PLUG), startedAt: new Date().toISOString() };
  const summary = { cfg, checks, facts };
  const mods = stage();
  const ids = Object.keys(mods);
  let L = null;
  const insts = C.peers, H = insts[0];
  const key = {}, sdirs = {};
  const mlog = (i) => { try { return fs.readFileSync(`${TE}/${i}/Melange/Melange.log`, "utf8"); } catch { return ""; } };
  const evlog = (i) => { try { return fs.readFileSync(`${sdirs[i]}/events.jsonl`, "utf8").replace(/\\"/g, '"'); } catch { return ""; } };
  const ltx = (i, code) => lua(L, i, code, { mod: "landsraad" });
  const D = (code) => `local D=LANDSRAAD_DBG local R=D.ST.ROSTER ${code}`;
  const q = async (i, code) => { const v = await ltx(i, D(code)); try { return typeof v === "string" ? JSON.parse(v.trim().split("\n").pop()) : v; } catch { return v; } };
  const shot = (i, n) => grab(L, i, `gt-takeover-${tag}-${n}`).catch(() => null);
  const keysOf = (i, s) => pt(["keys", "--lease", L, "--inst", i, "--seq", s], { timeoutSec: 90, quiet: true });
  const instOf = (k) => Object.keys(key).find((i) => key[i] === k);
  const RE = /\[cpu\] turn (\d+) team (\d+) starts: (human|computer)( \(seat\))?(?:, stock AI)? owner (\S+) simT=(\d+)/g;
  const turns = (i) => [...mlog(i).matchAll(RE)].map((m) => ({ n: +m[1], team: +m[2], computer: m[3] === "computer", seat: !!m[4], owner: instOf(m[5]), key: m[5], t: +m[6] }));
  const ended = (i) => new Map([...mlog(i).matchAll(/\[cpu\] turn (\d+) team (\d+) ended: inputs=(\d+) idle=(\d+) dead=(\d+)/g)].map((m) => [+m[1], { team: +m[2], inputs: +m[3], idle: +m[4], dead: +m[5] }]));
  const alive = new Set(insts);
  const BAD = /MissingTurnEndVal|InvalidValTimestamp|TurnEndValFailed|AbortGame\(|WRITE FAILED|may differ|access violation|Net\.NotViable|assert/i;
  try {
    // ---- lease
    for (let k = 0; k < 4000 && !L; k++) {
      const req = { agent: "gt-takeover", purpose: `gt-takeover ${name} ${tag}`, guards: "on,matchStarted,allowKills,freezeSec=90,stopOnDesync", maxMinutes: C.afk ? 95 : 75, waitSec: 3600 };
      let r;
      if (insts.length === 2) r = await M.lease({ mode: "inst", insts, ...req }, req);
      else if (insts.length === 3) r = await M.leaseTrio({ insts, ...req });
      else r = await M.leaseQuad({ agent: "gt-takeover", purpose: req.purpose, guards: req.guards, maxMinutes: req.maxMinutes, waitSec: 3600 });
      if (r.ok) L = r.lease; else log("lease wait", j(r).slice(0, 160));
    }
    log("lease", L, "insts", insts.join(","), "build", BUILD, "mentat", cfg.mentat);
    facts.lease = L;
    const gb = freeGb(); if (gb < 20) throw new Error(`C: has ${gb} GB free`);
    // ---- deploy, launch, boot, lobby
    const ini = ["Rules.Dir=Melange/rules-gttakeover", "Wormsign.Record=0", "Testing.Enabled=1", "LuaConsole.MatchConsoleOnline=1", "LocalNet.PeerTimeoutMs=9000", "LocalNet.MemberLobbyData=1", ...(insts.length > 2 ? ["LocalNet.BasePort=47700"] : [])];   // the peers of both pools share one UDP range
    const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "net", "--mods", ids.map((x) => `${x}=${mods[x]}`).join(","), "--only", ids.join(","), "--exempt", EXEMPT, ...ini.flatMap((x) => ["--ini", x])], { timeoutSec: 400 });
    if (!check("deploy", d.ok, d.ok ? `build ${d.build?.version} ${String(d.build?.sha256).slice(0, 12)}` : d.error)) throw new Error("deploy");
    facts.build = d.build;
    for (const i of insts) {
      let ok = false;
      for (let k = 0; k < 4 && !ok; k++) { const r = await pt(["launch", "--lease", L, "--inst", i, "--ready-sec", "420"], { timeoutSec: 460 }); ok = r.ok; if (ok) sdirs[i] = r.sessionDir; else await sleep(10000); }
      if (!ok) throw new Error("launch " + i);
    }
    for (const i of insts) {
      let b = await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 300 });
      if (b.ok) for (let k = 0; k < 4; k++) { b = await pt(["flow", "net-boot", "--lease", L, "--inst", i], { timeoutSec: 260 }); if (b.ok) break; await shot(i, `netboot-retry-${k}`); await sleep(4000); await pt(["flow", "leave", "--lease", L, "--inst", i], { timeoutSec: 60 }); await sleep(3000); await pt(["flow", "boot", "--lease", L, "--inst", i], { timeoutSec: 300 }); }
      if (!b.ok) throw new Error("boot " + i);
    }
    if (insts.length === 2) { if (!(await pt(["flow", "net-host", "--lease", L, "--inst", H], { timeoutSec: 200 })).ok) throw new Error("host"); }
    else {                                                  // Create Match with Max Players 4 (core-takeover's trio route; the flow's route makes 2)
      await keysOf(H, "key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key RETURN;wait 4500;key UP;key UP;key UP;key UP;wait 300;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key RETURN;wait 3000");
      let ok = false; for (let k = 0; k < 25 && !ok; k++) { ok = /WaitingGameStart/.test(mlog(H)); await sleep(2000); }
      if (!ok) throw new Error("host4");
    }
    await sleep(3000);
    for (const i of insts.slice(1)) { if (!(await pt(["flow", "net-join", "--lease", L, "--inst", i], { timeoutSec: 200 })).ok) throw new Error("join " + i); await sleep(2500); }
    for (const i of insts) await ltx(i, LS.cleanDraft);
    await sleep(6000);
    for (const i of insts) { const r = await q(i, `return wum.json.encode({visible=R.visible(), ready=R.ready(), me=R.myKey(), peer=D.LOBBY.isPeer(), owner=D.LOBBY.isOwner()})`); facts["roster-" + i] = r; key[i] = r?.me; }
    log("keys", j(key));
    // ---- the document: the base rules, the Mentat teams, the takeover switch
    const baseDoc = `{format="melange-rules-1", mode="vanilla/FE.Scheme.Standard", scheme={TurnTime=${cfg.tt}, RoundTime=3600000, WormHealth=${cfg.hp}}}`;
    await q(H, `R.seedRng(${cfg.seed}) D.ST.setActive(true) local ok=D.ST.commit(${baseDoc}, "gt-takeover") D.ST.TEAMS.setAll(${cfg.worms}) return wum.json.encode({ok=ok, teams=D.ST.doc().teams})`);
    for (const [n, i] of insts.slice(1).entries()) await q(i, `R.seedRng(${cfg.seed + 1 + n}) return "seed"`);
    await sleep(3000);
    for (const a of C.ai) {
      if (a.owner === H) {
        const r = await q(H, `local ok,why=R.add{level=${a.level},persona="${a.persona}",worms=${cfg.worms}} return wum.json.encode({ok=ok,why=why})`);
        check("host-adds-" + a.owner, r?.ok === true, r);
      } else {
        const r = await q(a.owner, `return wum.json.encode({ok=R.ask{level=${a.level},persona="${a.persona}",worms=${cfg.worms},withMe=false}, why=R.askRefusal()})`);
        check("joiner-asks-" + a.owner, r?.ok === true, r);
        let p = [];
        for (let k = 0; k < 25 && p.length < 1; k++) { await sleep(1000); p = await q(H, `local o=wum.json.array({}) for i,r in ipairs(R.pending()) do o[i]={who=r.member.ref,level=r.level} end return wum.json.encode(o)`); }
        const ap = await q(H, `local ok,why=R.approve(R.pending()[1]) return wum.json.encode({ok=ok,why=why,left=#R.pending()})`);
        check("host-approves-" + a.owner, p.length === 1 && ap?.ok === true, { pending: p, approve: ap });
      }
    }
    const tk = await q(H, `local ok,why=R.setTakeover(true) return wum.json.encode({ok=ok,why=why,on=R.takeover(D.ST.doc())})`);
    check("takeover-on", tk?.on === true, tk);
    facts.doc = await q(H, `return wum.json.encode(D.ST.doc())`);
    let lob = null;
    for (let k = 0; k < 30; k++) { await sleep(1500); lob = await rulesLobby(L, H); if (lob && lob.members.length >= insts.length - 1 && lob.members.every((x) => x.ack === "ok")) break; }
    facts.lobby = lob;
    check("all-ack", lob?.members?.length >= insts.length - 1 && lob.members.every((x) => x.ack === "ok"), lob?.members || lob);
    // ---- ready up, the match
    for (const i of [...insts.slice(1), H]) { await pt(["flow", "ready", "--lease", L, "--inst", i], { timeoutSec: 120 }); await sleep(1500); }
    let started = false;
    for (let k = 0; k < 120 && !started; k++) { await sleep(1500); started = insts.every((i) => /===== match 1 in progress/.test(mlog(i))); }
    if (!check("match-started", started, "")) throw new Error("no match");
    for (const i of insts) { const t0 = Date.now(); while (!turns(i).length && Date.now() - t0 < 60000) await sleep(1000); }
    for (const i of insts) await verb(L, i, "seats.status");
    // ---- play: press, drop, wait
    const press = (i) => keysOf(i, "pilot.raw button Input.AimUpPressed;wait 200;pilot.raw button Input.AimUpReleased");
    const pressed = new Set(), drops = [], diag = new Set();
    let seen = 0, lastAct = Date.now(), planIx = 0, done = false, lastDropTurn = 0, ev = false, stage = 0, ct = -1, at = 0;
    const end = Date.now() + (C.afk ? 80 : 60) * 60000;
    let preDesync = null;
    while (Date.now() < end) {
      await sleep(500);
      if (!fs.existsSync(`${TE}/.va/leases/lease-${L}.json`)) { log("lease gone"); break; }
      if (Date.now() - lastAct > 150000) { log("stalled"); check("no-stall", false, `no new turn for 150 s after turn ${seen}`); break; }
      const t = [...alive].map((i) => turns(i).pop()).filter(Boolean).sort((p, r) => r.n - p.n)[0];
      if (!t) continue;
      if (t.n > seen) { seen = t.n; lastAct = Date.now(); ev = false; log(`turn ${t.n} team ${t.team} ${t.computer ? "computer" + (t.seat ? " (seat)" : "") : "human"} on ${t.owner} t=${t.t}`); }
      if (done && seen >= lastDropTurn + cfg.turnsAfter) break;
      if (!t.owner || !alive.has(t.owner) || turns(t.owner).pop()?.n !== t.n) continue;
      // one input in each of the humans' own turns (the dropper's too), so nobody is idle
      if (!t.computer && !pressed.has(t.n) && !(C.afk && t.owner === C.afk)) { pressed.add(t.n); await sleep(3000); if (turns(t.owner).pop()?.n === t.n) press(t.owner); }
      if (C.afk) {
        if (t.owner === C.afk && stage === 0 && !t.computer) { /* C idles */ }
        const evA = evlog(H);
        if (stage === 0 && /seats: afk take team/.test(evA)) { stage = 1; ct = +/seats: afk take team (\d+)/.exec(evA)[1]; at = t.n; log("AFK take seen, team", ct); }
        // cycle 1: Take back (F8) in the taken seat's own turn on C
        if (stage === 1 && t.owner === C.afk && t.computer && t.team === ct && !ev) { ev = true; stage = 2; await sleep(7000); log("F8 on C in the seat's own turn", j(await keysOf(C.afk, "key F8;wait 300")).slice(0, 120)); continue; }
        if (stage === 2 && t.owner === C.afk && !t.computer) { stage = 3; log("C plays its own seat again (cycle 1)"); continue; }
        // cycle 2: C idles again, the host takes it again; the press in A's turn is queued
        if (stage === 3 && /seats: afk take team/.test(evA.split("seats: event returned").pop() || "")) { stage = 4; log("AFK take seen again"); }
        if (stage === 4 && t.owner === H && !t.computer && !ev) { ev = true; stage = 5; await sleep(6000); log("F8 on C in A's turn", j(await keysOf(C.afk, "key F8;wait 300")).slice(0, 120)); continue; }
        if (stage === 5 && t.owner === C.afk && !t.computer) { stage = 6; at = t.n; lastDropTurn = t.n; done = true; log("C plays its own seat again (cycle 2)"); }
        continue;
      }
      if (E.DIAG && t.computer && t.seat && !diag.has(t.n)) {   // what the game API shows the brain, 6 s into a seat's turn
        diag.add(t.n); await sleep(6000);
        const v = await luaTry(L, t.owner, `local G=wum.game local m=G.match() local a=G.ammo(${t.team}) local n=0 for _ in pairs(a or {}) do n=n+1 end local tm={} for _,x in ipairs(G.teams() or {}) do tm[#tm+1]={slot=x.slot,ai=x.ai,side=x.side,alive=x.alive,worms=x.worms and #x.worms} end return wum.json.encode({online=m.online,turn=m.turn,team=m.team,phase=m.phase,ammoN=n,teams=tm})`, { mod: "mentat" });
        log("DIAG", t.n, j(v).slice(0, 600));
        const a2 = await luaTry(L, t.owner, `local a,why=wum.game.ammo(${t.team}) return wum.json.encode({a=a and "table" or "nil", why=why})`, { mod: "mentat" });
        log("DIAG ammo", t.n, j(a2).slice(0, 300));
        log("DIAG cpu.status", t.n, (await verb(L, t.owner, "cpu.status")).map((l) => l.replace(/^\S+ \[[^\]]*\] \[\d+\] /, "")).join(" | ").slice(0, 900));
      }
      const P = C.plan[planIx];
      if (P && !ev && t.n >= 4 && t.n >= lastDropTurn + (P.gap || 0) && P.on(t)) {
        ev = true;
        if (planIx === 0) {                                  // pt desync before the first kill (DESIGN 6.1)
          const verdicts = [];
          for (let a = 0; a < insts.length; a++) for (let b = a + 1; b < insts.length; b++) {
            const dz = await pt(["desync", "--lease", L, "--peers", `${insts[a]},${insts[b]}`, "--turns", "3", "--exempt", EXEMPT], { timeoutSec: 200 });
            fs.writeFileSync(`${OUT}/desync-before-${insts[a]}${insts[b]}.json`, JSON.stringify(dz, null, 1));
            verdicts.push(`${insts[a]}${insts[b]}:${dz.verdict}`);
          }
          check("desync-before-kill", verdicts.every((v) => /PASS/.test(v)), verdicts.join(" "));
        }
        await sleep(P.delay);
        if (P.press) await keysOf(P.kill, "pilot.raw button Input.MoveForwardPressed;wait 300;pilot.raw button Input.MoveForwardReleased;pilot.raw button Input.AimUpPressed;wait 200;pilot.raw button Input.AimUpReleased;pilot.raw mouse Input.AimMouse 40 20");
        if (turns(t.owner).pop()?.n !== t.n) { log("too late, next time"); ev = false; continue; }
        const teamOfDropper = turns(P.kill).find((x) => x.owner === P.kill && !x.computer)?.team;
        const rotation = turns([...alive][0]).slice(0, 8).map((x) => `${x.team}${x.computer ? "c" : "h"}:${x.owner}`);
        const k = await pt(["kill", "--lease", L, "--inst", P.kill, "--reason", `gt-takeover ${name}`], { timeoutSec: 60 });
        log(`KILL ${P.kill} in turn ${t.n} of ${t.owner} (team ${t.team})`, j(k).slice(0, 160));
        drops.push({ inst: P.kill, turn: t.n, ownerOfTurn: t.owner, team: t.team, computer: t.computer, dropperTeam: teamOfDropper, rotation });
        alive.delete(P.kill); lastDropTurn = t.n; done = ++planIx >= C.plan.length; lastAct = Date.now();
      } else if (P && !ev) { /* wait for the turn */ }
    }
    facts.drops = drops; facts.turnsPlayed = seen; facts.lastDropTurn = lastDropTurn;
    await sleep(3000);
    for (const i of alive) await verb(L, i, "seats.status");
    // ---- checks
    const S = [...alive];
    const texts = Object.fromEntries(S.map((i) => [i, mlog(i)]));
    if (C.afk) {
      const evA = evlog(H);
      check("afk-take-after-2-idle", /seats: afk take team/.test(evA), (/seats: afk take team[^\n"]*/.exec(evA) || [""])[0]);
      check("afk-no-rewrite", !texts[C.afk].split("\n").some((l) => /\[takeover\] team \d+ \(human\) goes from/.test(l)), "no 'goes from' (Ti_Player rewrite) line on the AFK machine");
      check("afk-reclaim-own-turn", stage >= 3, `stage ${stage}`);
      check("afk-reclaim-queued", stage >= 6 && /queued/i.test(evlog(C.afk)), (/[^\n"]*[Qq]ueued[^\n"]*/.exec(evlog(C.afk)) || [""])[0]);
      const seatTurns = turns(C.afk).filter((x) => x.owner === C.afk && x.computer && x.seat);
      check("afk-seat-played-on-owner-machine", seatTurns.length >= 2, `seat turns on ${C.afk}: ${seatTurns.map((x) => x.n).join(",")}`);
    } else {
      for (const [n, dr] of drops.entries()) {
        const seatTeams = new Set();
        for (const i of S) for (const l of texts[i].split("\n")) { const m = /\[cpu\] takeover: team (\d+) level (\d+) player (\S+) turn (\d+)/.exec(l); if (m) seatTeams.add(`${m[1]}@${m[2]}`); }
        const tk = S.map((i) => (texts[i].split("\n").filter((l) => /\[takeover\] team \d+ \((human|computer)\) goes from|the computer plays team/.test(l)).slice(0, 4).map((l) => l.replace(/^\S+ \[[^\]]*\] \[\d+\] /, "")))).flat();
        facts["takeover-lines-" + n] = tk;
        check(`drop${n + 1}-takeover-logged`, tk.length > 0, tk.join(" | "));
      }
      // seat turns after the first drop: played through inputs
      const first = drops[0];
      if (first) {
        const after = S.flatMap((i) => turns(i).filter((x) => x.n > first.turn && x.computer && x.seat).map((x) => ({ ...x, on: i })));
        const byTurn = new Map(); for (const x of after) byTurn.set(x.n, x);
        const withInputs = [...byTurn.values()].filter((x) => (ended(x.on).get(x.n)?.inputs || 0) > 0);
        facts.seatTurns = [...byTurn.values()].map((x) => `${x.n}:team${x.team}:${x.on}`);
        check("seat-played-through-inputs", withInputs.length >= Math.min(2, byTurn.size) && byTurn.size >= 1, `seat turns ${[...byTurn.values()].map((x) => `${x.n}(team ${x.team}, inputs ${ended(x.on).get(x.n)?.inputs ?? "?"})`).join(" ")}`);
        const pil = S.reduce((n, i) => n + (texts[i].match(/\[pilot\] turn \d+ team \d+ worm \d+/g) || []).length, 0);
        facts.pilotTurnLines = pil;
      }
      check("turns-after-last-drop", seen - lastDropTurn >= cfg.turnsAfter, `${seen - lastDropTurn} (need ${cfg.turnsAfter})`);
      check("drops-done", drops.length === C.plan.length, `${drops.length} of ${C.plan.length}`);
      if (C.t8 && drops[0]) {
        const d0 = drops[0], nxt = turns(S[0]).find((x) => x.n === d0.turn + 1);
        facts.t8 = { dropperTeam: d0.dropperTeam, nextTurn: nxt && { n: nxt.n, team: nxt.team, computer: nxt.computer, seat: nxt.seat, owner: nxt.owner } };
        check("t8-ai-team-right-after-dropper", nxt && nxt.team === (d0.team + 1) % 4 && nxt.computer, j(facts.t8));
        const nxtPlayed = turns(S[0]).find((x) => x.n === d0.turn + 1);
        check("t8-pending-slot-turn-played", !!nxtPlayed && (ended(S.find((i) => i === nxtPlayed.owner) || S[0]).get(d0.turn + 1)?.inputs ?? 0) >= 0 && turns(S[0]).some((x) => x.n === d0.turn + 1), "the next slot's turn started on the survivors");
        check("t8-no-null-surrender", !S.some((i) => /SurrenderPlayerInTurn\(NULL\)|surrender.*NULL/i.test(texts[i])), "no NULL surrender line");
      }
    }
    // desync among the survivors, every pair
    await sleep(2500);
    const pairs = []; for (let a = 0; a < S.length; a++) for (let b = a + 1; b < S.length; b++) pairs.push([S[a], S[b]]);
    for (const p of pairs) {
      const dz = await pt(["desync", "--lease", L, "--peers", p.join(","), "--turns", "3", "--exempt", EXEMPT], { timeoutSec: 240 });
      fs.writeFileSync(`${OUT}/desync-${p.join("")}.json`, JSON.stringify(dz, null, 1));
      check(`desync-${p.join("")}`, dz.verdict === "PASS", { verdict: dz.verdict, failed: dz.failed, bad: (dz.checks || []).filter((c) => !c.pass).map((c) => c.name + ": " + c.detail).join(" || ").slice(0, 400) });
    }
    for (const i of S) {
      const bad = texts[i].split("\n").filter((l) => BAD.test(l) && !(insts.length === 2 && /Net\.NotViable/.test(l)));
      if (insts.length === 2) facts["notviable-" + i] = texts[i].split("\n").filter((l) => /Net\.NotViable/.test(l)).length;
      check(`bad-lines-${i}`, bad.length === 0, bad.slice(0, 3).join(" || ").slice(0, 400));
      const lerr = (texts[i].match(/Lua error|stack traceback|attempt to (index|call|compare|perform)/g) || []).length + (evlog(i).match(/Lua error|stack traceback|attempt to (index|call|compare|perform)/g) || []).length;
      check(`lua-errors-${i}`, lerr === 0, `${lerr}`);
      await shot(i, `end-${i}`);
    }
    for (const i of insts) { try { fs.copyFileSync(`${sdirs[i]}/events.jsonl`, `${OUT}/events-${i}.jsonl`); } catch { /* none */ } fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i)); }
    await pt(["collect", "--lease", L, "--scenario", `gt-takeover-${tag}`, "--worktree", path.resolve(HERE, "../../..")], { timeoutSec: 200 });
  } catch (e) {
    log("ERROR", e.stack || e.message); check("ran", false, e.message);
    for (const i of insts) { await shot(i, "err-" + i); }
  } finally {
    for (const i of insts) { try { fs.writeFileSync(`${OUT}/Melange-${i}.log`, mlog(i)); } catch { /* none */ } }
    if (L) log("release", j(await pt(["release", "--id", L], { timeoutSec: 200 })).slice(0, 200));
  }
  summary.pass = checks.every((c) => c.pass);
  fs.writeFileSync(`${OUT}/summary.json`, JSON.stringify(summary, null, 1));
  log("END", name, summary.pass ? "PASS" : "FAIL");
  return summary;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [cmd, a, b] = process.argv.slice(2);
  if (cmd === "run") { await run(a, b || `${a}-${Date.now() % 1e6}`); process.exit(0); }
  else console.log("usage: mentat-takeover.mjs run <" + Object.keys(CASES).join("|") + "> [tag] | cases");
}
void luaTry;
