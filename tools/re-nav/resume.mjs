// re-nav: on a lease whose game is already up, boot to the menu (if needed) and start the Test.
// usage: node resume.mjs <lease> <inst> '<level.test params JSON>' [--noboot]
import { pt, sleep, Game } from "./lib.mjs";
const [L, I, testJson] = process.argv.slice(2);
if (!process.argv.includes("--noboot")) {
  const bo = pt(["flow", "boot", "--lease", L, "--inst", I], { timeout: 600000 });
  if (!bo.ok) { console.log(JSON.stringify({ ok: false, step: "boot", bo })); process.exit(1); }
}
const g = new Game(L, I);
const t = g.rpc("level.test", JSON.parse(testJson));
for (let i = 0; i < 90; i++) {
  await sleep(2000);
  try { const tu = g.turn(); if (tu && tu.phase === "play") break; } catch {}
}
console.log(JSON.stringify({ ok: true, L, I, test: t }));
