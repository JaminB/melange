// lease-quad: an exclusive lease on A, B, C and D (both pair pools) on a busy box. An all-or-nothing `pt lease --inst
// A,B,C,D` almost never finds both pools free at once while other agents cycle pair leases, so this holds each pair as
// it frees (idle, no game), and once both are held ends the two holds and takes the 4-instance lease in the same
// process (a window of milliseconds). Prints one JSON line: {ok, lease} or {ok:false, held}.
//
//   node lease-quad.mjs --agent <task> --purpose "<text>" [--guards on] [--max-minutes 45] [--sec 520]
import { fileURLToPath } from "node:url";
const PT_HOME = decodeURIComponent(new URL("..", import.meta.url).pathname).replace(/^\/([A-Za-z]:)/, "$1"); // tools/playtest/ of this worktree
const PT = process.env.PT_MJS || PT_HOME + "pt.mjs";
const LIB = PT_HOME + "lib";
const L = await import("file:///" + LIB + "/lease.mjs");
const cfg = (await import("file:///" + LIB + "/config.mjs")).default;
const argv = process.argv.slice(2);
const arg = (n, d) => { const i = argv.indexOf("--" + n); return i >= 0 ? argv[i + 1] : d; };
const agent = arg("agent", "quad"), purpose = arg("purpose", ""), sec = Number(arg("sec", 520));
const guards = arg("guards", "on") === "off" ? {} : Object.fromEntries(arg("guards", "on").split(",").filter(Boolean).map((g) => (g.includes("=") ? [g.split("=")[0], Number(g.split("=")[1])] : [g, true])));
const maxMinutes = Number(arg("max-minutes", 45));
const held = { P1: arg("p1") || null, P2: arg("p2") || null };
const PAIRS = { P1: ["A", "B"], P2: ["C", "D"] };
const t0 = Date.now();
const alive = (id) => { const l = L.findLease(cfg, { id }); return l && l.state !== "ended" ? l : null; };
for (const k of Object.keys(held)) if (held[k] && !alive(held[k])) held[k] = null;
while (Date.now() - t0 < sec * 1000) {
  for (const k of Object.keys(PAIRS)) {
    if (held[k] && !alive(held[k])) held[k] = null;
    if (held[k]) continue;
    const r = L.tryAcquire(cfg, { mode: "inst", insts: PAIRS[k], agent, purpose: `${agent}: held idle until the other pair is free (4-instance exclusive run)`, maxMinutes: 45, guards: {} });
    if (r.ok) { held[k] = r.lease.id; L.startWatchdog(cfg, r.lease.id, PT); console.error(`${new Date().toISOString()} holding ${k} ${r.lease.id}`); }
  }
  if (held.P1 && held.P2) {
    // free the two holds' resource files first (instant), take the 4-instance lease, and only then end the holds
    // properly (their restore and guardian pass take seconds, long enough for another agent's poll to win a pool).
    // Nothing runs on the held instances, so ending them after the new lease changes nothing there.
    L.sweepLease(cfg, held.P1);
    L.sweepLease(cfg, held.P2);
    let r = null;
    for (let i = 0; i < 20 && !(r && r.ok); i++) {
      r = L.tryAcquire(cfg, { mode: "inst", insts: ["A", "B", "C", "D"], agent, purpose, maxMinutes, guards });
      if (!r.ok) L.sleepSync(50);
    }
    L.endLease(cfg, held.P1, "released");
    L.endLease(cfg, held.P2, "released");
    if (r && r.ok) {
      L.startWatchdog(cfg, r.lease.id, PT);
      console.log(JSON.stringify({ ok: true, lease: r.lease.id, deadline: r.lease.deadline }));
      process.exit(0);
    }
    console.log(JSON.stringify({ ok: false, error: "both pairs were held but the 4-instance lease failed", reasons: r && r.reasons }));
    process.exit(1);
  }
  await L.sleep(400);
}
console.log(JSON.stringify({ ok: false, error: "timeout", held }));
process.exit(2);
void fileURLToPath;
