// mentat-lease.mjs: a lease for shell drivers that waits up to an hour (pt lease's --wait is capped by its --timeout).
//   node mentat-lease.mjs solo|pair|trio|quad|inst [--inst W] [--agent id] [--purpose text] [--guards spec]
//                         [--max-minutes 30] [--wait 3600]
// Prints one JSON line: {ok, lease, insts} or {ok:false, retry:true, why:"lease timeout"} (wait and retry, not a failure).
import * as M from "./mentat-lib.mjs";

const a = process.argv.slice(2);
const opt = (n, d) => { const i = a.indexOf(`--${n}`); return i >= 0 ? a[i + 1] : d; };
const kind = a[0] || "solo";
const o = { agent: opt("agent", "mentat"), purpose: opt("purpose", ""), guards: opt("guards", M.GUARDS.decided),
  maxMinutes: Number(opt("max-minutes", 30)), waitSec: Math.max(3600, Number(opt("wait", 3600))) };
const inst = opt("inst");
let r;
if (kind === "pair") r = await M.leasePair(o);
else if (kind === "trio") r = await M.leaseTrio({ ...o, insts: inst ? inst.split(",") : undefined });
else if (kind === "quad") r = await M.leaseQuad(o);
else if (kind === "inst") r = await M.lease({ mode: "inst", insts: String(inst).split(","), ...o }, o);
else r = await M.leaseSolo({ ...o, inst });
console.log(JSON.stringify({ ok: r.ok, lease: r.lease ?? null, insts: r.insts ?? null, ...(r.ok ? {} : { retry: !!r.retry, why: r.why }) }));
process.exit(0);
