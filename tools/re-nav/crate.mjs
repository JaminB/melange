// re-nav crate pickup by walking: spawn a weapon crate at a random spot (the game's own CreateCrate with
// RandomSpawnPos), read where it settled (entities.list), stand the active worm on the ground behind it on its facing
// line and walk forward (Input.MoveForward) until Crate.Collected. usage: node crate.mjs <inst> <out.json> [n]
import fs from "node:fs";
import { Live, sleep } from "./live.mjs";
const [inst, outFile, nS = "3"] = process.argv.slice(2);
const g = await Live.connect(inst);
const out = fs.existsSync(outFile) ? JSON.parse(fs.readFileSync(outFile, "utf8")) : { trials: [] };
const save = () => fs.writeFileSync(outFile, JSON.stringify(out, null, 1));
const crates = async () => { const e = await g.rpc("entities.list", { kinds: ["Crate"] }, 90000); return (e.entities || e || []).filter((q) => q.kind === "Crate" && q.pos).map((q) => ({ ...q, pos: [q.pos.x, q.pos.y, q.pos.z] })); };
const spawn = (x) => g.simLua(`SendMessage("GameLogic.ResetCrateParameters")
SetData("Crate.Type", "weapon") SetData("Crate.Contents", "kWeaponBazooka") SetData("Crate.NumContents", 1)
SetData("Crate.Spawn", "${x}") SetData("Crate.GroundSnap", 1) SetData("Crate.Parachute", 0) SetData("Crate.RandomSpawnPos", 1)
SetData("Crate.Hitpoints", 25) SetData("Crate.Scale", 1.0) SendMessage("GameLogic.CreateCrate")`);
let got = 0;
for (let tries = 0; got < +nS && tries < 25; tries++) {
  const t = await g.turn(); if (t.phase !== "play") { await sleep(2000); continue; }
  await g.simLua("SendMessage('GameLogic.TurnTime.Pause')");
  const before = new Set((await crates()).map((c) => c.handle));
  const r = await spawn(""); await sleep(4000);
  const runs = (await g.simLua("local _ = 1")).runs || []; 
  const all = await crates(); const c = all.find((q) => !before.has(q.handle));
  if (!c) { console.error("no new crate", JSON.stringify(runs.slice(-1)), all.length); out.spawnFail = runs.slice(-2); save(); continue; }
  await sleep(2500);
  const c2 = (await crates()).find((q) => q.handle === c.handle) || c;
  const w0 = (await g.worms()).find((w) => w.slot === t.worm);
  const dx = Math.sin(w0.yaw), dz = Math.cos(w0.yaw);
  const sx = c2.pos[0] - dx * 40, sz = c2.pos[2] - dz * 40;
  const prof = await g.rays([0, 8, 16, 24, 32, 40].map((k) => [sx + dx * k, c2.pos[1] + 40, sz + dz * k, sx + dx * k, c2.pos[1] - 40, sz + dz * k]));
  const gr = prof[0];
  if (!prof.every((q) => q.hit && Math.abs(q.at[1] - c2.pos[1]) < 8 && q.normal[1] > 0.85)) { console.error("approach not flat", JSON.stringify(c2.pos)); out.rejected = (out.rejected || 0) + 1; save(); continue; }
  await g.place(t.worm, [sx, gr.at[1] + 0.5, sz]); await sleep(1200);
  try { await g.rpc("render.shot", { name: `re-nav-crate-before-${Date.now() % 100000}` }); } catch (e) { console.error(String(e)); }
  const m = g.mark();
  await g.drive(["Input.MoveForward"], 2400); await sleep(3000);
  const L = g.nav(m);
  const col = L.find((l) => l.kind === "x" && /Crate\.Collected/.test(l.text));
  const ws = L.filter((l) => l.kind === "w" && l.slot === t.worm);
  const at = col ? ws.filter((l) => l.t <= col.t).pop() : null;
  const left = (await crates()).find((q) => q.handle === c.handle);
  const d = at ? Math.hypot(at.p[0] - c2.pos[0], at.p[2] - c2.pos[2]) : null;
  const tr = { turn: t.index, slot: t.worm, crate: c2, start: [sx, gr.at[1], sz], collected: col || null, wormAt: at, distXZ: d, dy: at ? at.p[1] - c2.pos[1] : null, crateGone: !left };
  out.trials.push(tr); save();
  console.error(`crate ${c2.pos.map((v) => v.toFixed(1))} collected ${!!col} dist ${d && d.toFixed(2)} gone ${!left}`);
  if (col) { got++; try { const s = await g.rpc("render.shot", { name: `re-nav-crate-${got}` }); console.error(JSON.stringify(s).slice(0, 200)); } catch (e) { console.error(String(e)); } }
  try { await g.rpc("level.test.endTurn", {}); } catch {} await sleep(5000);
}
g.close(); console.log(JSON.stringify({ ok: true, got }));
