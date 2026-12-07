// re-nav: take a solo lease, deploy the probe build with the test copies, launch, boot, start a Test.
// usage: node session.mjs <mods dir> <build dist> '<level.test params JSON>' [--inst W|A|...]
import { pt, sleep, Game } from "./lib.mjs";
const [mods, build, testJson] = process.argv.slice(2);
const ii = process.argv.indexOf("--inst");
const FOLD = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
let lease; const leaseArgs = ["lease", ...(ii > 0 ? ["--inst", process.argv[ii + 1]] : ["--solo"]), "--guards", "on,matchStarted,allowKills", "--max-minutes", "45",
  "--agent", "re-nav", "--purpose", "re-nav offline: movement, falls, crates, nav dump", "--wait", "3600", "--timeout", "540"];
// pt caps one call at 540 s: a busy answer (the wait ran out) is retried until several hours have passed (the box is shared)
for (let k = 0; k < 40; k++) { lease = pt(leaseArgs, { timeout: 900000 }); if (lease.ok || (lease.error && lease.error !== "busy")) break; console.error(`lease busy, retry ${k + 1}`); }
if (!lease.ok) { console.log(JSON.stringify({ ok: false, step: "lease", lease })); process.exit(1); }
const L = lease.lease.id, I = lease.lease.inst;
console.error(`lease ${L} on ${I}`);
const dep = pt(["deploy", "--lease", L, "--build", build, "--profile", "solo", "--mods", `va-kit=${mods}/va-kit,va-probe=${mods}/va-probe,foldspace=${FOLD}`,
  "--only", "va-kit,va-probe,foldspace", "--ini", "Thumper.AutoGrantDeepDesert=1", "--ini", "Testing.Enabled=1",
  "--ini", "Rules.Dir=Melange/rules-re-nav", "--ini", "Wormsign.Record=0", "--ini", "GameState.Enabled=1"], { timeout: 600000 });
if (!dep.ok) { console.log(JSON.stringify({ ok: false, step: "deploy", L, dep: JSON.stringify(dep).slice(0, 500) })); process.exit(1); }
const la = pt(["launch", "--lease", L, "--inst", I], { timeout: 600000 });
if (!la.ok) { console.log(JSON.stringify({ ok: false, step: "launch", L, la })); process.exit(1); }
let bo;
for (let k = 0; k < 3; k++) { bo = pt(["flow", "boot", "--lease", L, "--inst", I], { timeout: 600000 }); if (bo.ok) break; console.error(`boot try ${k + 1} failed`); }
if (!bo.ok) { console.log(JSON.stringify({ ok: false, step: "boot", L, bo })); process.exit(1); }
const g = new Game(L, I);
const t = g.rpc("level.test", JSON.parse(testJson));
for (let i = 0; i < 60; i++) {
  await sleep(2000);
  try { const tu = g.turn(); if (tu && tu.phase === "play") break; } catch {}
}
console.log(JSON.stringify({ ok: true, L, I, test: t }));
