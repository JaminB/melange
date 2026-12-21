#!/usr/bin/env node
// re-flight: builds the test-only kit copy for the flight experiments: a copy of the private va-kit (same mod id, never
// shipped) with a plan, and tools/re-flight/flight-rec.lua appended to its sim/main.lua (--switch: and
// switch.lua, the LocalNet run's in-flight parachute pick).
// usage: node kit.mjs --out <dir> [--va-kit <private va-kit dir>] [--plan '<plan JSON for va-kit tools/plan.mjs>'] [--switch]
// Prints one JSON line {ok, out, sha256}.
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const a = process.argv.slice(2);
const opt = { vaKit: "C:/Users/Jamin/Desktop/melange-private/testmods/va-kit", plan: '{"logState":true}' };
for (let i = 0; i < a.length; i++) {
  if (a[i] === "--out") opt.out = path.resolve(a[++i]);
  else if (a[i] === "--va-kit") opt.vaKit = a[++i];
  else if (a[i] === "--switch") opt.sw = true;
  else if (a[i] === "--plan") opt.plan = a[++i];
  else { console.log(JSON.stringify({ ok: false, error: `unknown argument ${a[i]}` })); process.exit(2); }
}
if (!opt.out) { console.log(JSON.stringify({ ok: false, error: "--out <dir>" })); process.exit(2); }
fs.rmSync(opt.out, { recursive: true, force: true });
fs.cpSync(opt.vaKit, opt.out, { recursive: true });
execFileSync(process.execPath, [path.join(opt.out, "tools", "plan.mjs"), "--mod", opt.out, "--json", opt.plan], { stdio: "pipe" });
const main = path.join(opt.out, "sim", "main.lua");
const read = (f) => fs.readFileSync(path.join(here, f), "utf8").replace(/^\uFEFF/, "").replace(/\r\n?/g, "\n");
const rec = read("flight-rec.lua") + (opt.sw ? read("switch.lua") : "");
fs.writeFileSync(main, Buffer.from(fs.readFileSync(main, "utf8") + "\n" + rec, "utf8"));
const sha = crypto.createHash("sha256").update(fs.readFileSync(main)).digest("hex");
console.log(JSON.stringify({ ok: true, out: opt.out, sha256: sha }));
