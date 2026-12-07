#!/usr/bin/env node
// re-nav test copies (never committed under the copied ids): va-kit + the nav sampler, va-probe + the nav dump.
// usage: node kitcopy.mjs <out dir> [--plan '<va-kit plan JSON>']   -> <out>/va-kit, <out>/va-probe
import fs from "node:fs";
import path from "node:path";
import { execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";
const here = path.dirname(fileURLToPath(import.meta.url));
const PRIV = "C:/Users/Jamin/Desktop/melange-private/testmods";
const out = path.resolve(process.argv[2]);
const pi = process.argv.indexOf("--plan");
const plan = pi > 0 ? process.argv[pi + 1] : '{"default":{},"logState":true}';
fs.rmSync(out, { recursive: true, force: true });
fs.cpSync(`${PRIV}/va-kit`, `${out}/va-kit`, { recursive: true });
fs.cpSync(`${PRIV}/va-probe`, `${out}/va-probe`, { recursive: true });
execFileSync(process.execPath, [`${out}/va-kit/tools/plan.mjs`, "--mod", `${out}/va-kit`, "--json", plan], { stdio: "inherit" });
const lf = (s) => s.replace(/\r\n?/g, "\n");
const main = `${out}/va-kit/sim/main.lua`;
fs.writeFileSync(main, Buffer.from(lf(fs.readFileSync(main, "utf8")) + "\n" + lf(fs.readFileSync(`${here}/nav-sampler.lua`, "utf8")), "utf8"));
const init = `${out}/va-probe/client/init.lua`;
fs.writeFileSync(init, Buffer.from(lf(fs.readFileSync(init, "utf8")) + "\n" + lf(fs.readFileSync(`${here}/nav-dump.lua`, "utf8")), "utf8"));
const sp = JSON.parse(fs.readFileSync(`${out}/va-probe/spice.json`, "utf8"));
sp.permissions = { ...(sp.permissions || {}), unsafe: true };
fs.writeFileSync(`${out}/va-probe/spice.json`, JSON.stringify(sp, null, 2) + "\n");
console.log(JSON.stringify({ ok: true, out }));
