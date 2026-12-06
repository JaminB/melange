// Test helper: acquires a lease with the config in PT_CONFIG, prints the result as one JSON line, then stays alive
// (a live harness process keeps its lease from going stale) until its stdin closes.
import { loadConfig } from "../lib/config.mjs";
import { tryAcquire } from "../lib/lease.mjs";
const req = JSON.parse(process.argv[2]);
const r = tryAcquire(loadConfig(), req);
process.stdout.write(JSON.stringify(r.ok ? { ok: true, id: r.lease.id, insts: r.lease.insts, pool: r.lease.pool } : r) + "\n");
if (!r.ok) process.exit(1);
process.stdin.resume();
process.stdin.on("end", () => process.exit(0));
setTimeout(() => process.exit(3), 120000).unref();
