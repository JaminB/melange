// re-nav LocalNet pair: walking, a jump and flips by the turn owner's posted inputs (TestInput va.press, replicated as a
// key press), sampled by the va-kit copy's nav sampler on BOTH machines, then pt desync (before any kill), collect, release.
// usage: node netrun.mjs <mods dir> <build dist> <out dir>
import fs from "node:fs";
import { pt, sleep } from "./lib.mjs";
import { Live } from "./live.mjs";
const [mods, build, outDir] = process.argv.slice(2);
fs.mkdirSync(outDir, { recursive: true });
const FOLD = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const log = (...m) => { const l = `${new Date().toISOString().slice(11, 19)} ${m.map((x) => (typeof x === "string" ? x : JSON.stringify(x))).join(" ")}`; console.error(l); fs.appendFileSync(`${outDir}/netrun.log`, l + "\n"); };
let lease; const leaseArgs = ["lease", "--pair", "--guards", "on,matchStarted,freezeSec=120", "--max-minutes", "50", "--agent", "re-nav",
  "--purpose", "re-nav LocalNet: replicated walk/jump/flip by va.press", "--wait", "3600", "--timeout", "540"];
// pt caps one call at 540 s: a busy answer (the wait ran out) is retried until several hours have passed (the box is shared)
for (let k = 0; k < 40; k++) { lease = pt(leaseArgs, { timeout: 900000 }); if (lease.ok || (lease.error && lease.error !== "busy")) break; console.error(`lease busy, retry ${k + 1}`); }
if (!lease.ok) { log("lease failed", lease); process.exit(1); }
const L = lease.lease.id, [H, J] = lease.lease.insts;
log("lease", L, H, J);
let result = { L, H, J };
try {
  const dep = pt(["deploy", "--lease", L, "--profile", "net", "--build", build, "--mods", `va-kit=${mods}/va-kit,va-probe=${mods}/va-probe,foldspace=${FOLD}`,
    "--only", "va-kit,va-probe,foldspace", "--ini", "Thumper.AutoGrantDeepDesert=1", "--ini", "TestInput.Enabled=1", "--ini", "Testing.Enabled=1", "--ini", "Wormsign.Record=0",
    "--ini", "Rules.Dir=Melange/rules-re-nav", "--timeout", "540"], { timeout: 600000 });
  log("deploy", dep.ok, dep.error || "");
  if (!dep.ok) throw new Error("deploy");
  let ln;
  for (let k = 0; k < 2; k++) { ln = pt(["flow", "localnet", "--lease", L, "--budget", "400", "--timeout", "540"], { timeout: 900000 }); log("localnet", ln.ok, JSON.stringify(ln.failed || "")); if (ln.ok) break; }
  if (!ln.ok) throw new Error("localnet");
  const live = {}; for (const i of [H, J]) live[i] = await Live.connect(i);
  const turn = async (i) => { try { return await live[i].turn(); } catch { return {}; } };
  const presses = [];
  // A press that lands after the turn ended is applied on this machine only and desyncs: a sequence starts only in a play
  // phase seen to begin (polled twice a second), so it has the whole turn ahead of it. Turns until both sides moved twice.
  const started = new Map(); const t00 = Date.now();
  for (let n = 0; n < 4 && Date.now() - t00 < 12 * 60000; n++) {
    let owner = null, t = null;
    while (!owner && Date.now() - t00 < 12 * 60000) {
      for (const i of [H, J]) {
        const tt = await turn(i); if (tt.index === undefined) continue;
        const key = `${i}:${tt.index}`;
        if (!started.has(key)) started.set(key, { phase0: tt.phase, play: null });
        const st = started.get(key); if (tt.phase === "play" && st.play === null) st.play = st.phase0 === "play" ? -1 : Date.now();
        if (tt.phase === "play" && tt.mine && st.play > 0 && Date.now() - st.play < 6000) { owner = i; t = tt; break; }
      }
      if (!owner) await sleep(500);
    }
    if (!owner) break;
    if (presses.length && presses[presses.length - 1].turn === t.index) { await sleep(2000); n--; continue; }
    log("turn", t.index, "owner", owner, "worm", t.worm);
    const seq = ["va.press Input.MoveForward 1500", "wait 2200", "va.press Input.Jump 80", "wait 2600",
      "va.press Input.JumpBack 60", "wait 120", "va.press Input.JumpBack 60", "wait 2900", "va.press Input.MoveBackward 400", "wait 900"];
    const f = `${outDir}/seq-${n}.txt`; fs.writeFileSync(f, seq.join("\n") + "\n");
    const r = pt(["keys", "--lease", L, "--inst", owner, "--file", f, "--wait-sec", "60"], { timeout: 180000 });
    log("keys", r.ok, (r.lines || []).filter((l) => /testinput/.test(l)).slice(-12));
    presses.push({ turn: t.index, owner, worm: t.worm, ok: r.ok, lines: (r.lines || []).filter((l) => /testinput|nav: s/.test(l)) });
    // end the turn the way a key-less player would: let the timer run out (45 s) - wait for the turn to change
    for (let k = 0; k < 90; k++) { const tt = await turn(owner); if (tt.index !== t.index) break; await sleep(1000); }
  }
  result.presses = presses; if (presses.length < 2) throw new Error("fewer than 2 owner turns");
  const dz = pt(["desync", "--lease", L, "--turns", String(presses.length)], { timeout: 300000 });
  result.desync = dz; log("desync", dz.verdict, JSON.stringify(dz).slice(0, 400));
  for (const i of [H, J]) fs.copyFileSync(`C:/Users/Jamin/Desktop/WUMFix/testenv/${i}/Melange/Melange.log`, `${outDir}/${i}-Melange.log`);
  const c = pt(["collect", "--lease", L, "--scenario", "re-nav-net", "--worktree", "C:/Users/Jamin/Desktop/melange-wt-m21-re-nav"], { timeout: 300000 });
  log("collect", c.ok);
} catch (e) { log("error", String(e.message || e)); result.error = String(e.message || e); }
finally {
  
  const rel = pt(["release", "--id", L], { timeout: 300000 }); log("release", rel.ok);
  fs.writeFileSync(`${outDir}/netrun.json`, JSON.stringify(result, null, 1));
  console.log(JSON.stringify({ ok: !result.error && result.desync && result.desync.verdict === "PASS", L, desync: result.desync && result.desync.verdict }));
}
process.exit(0);
