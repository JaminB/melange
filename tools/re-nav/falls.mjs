// re-nav fall trials: inactive worms dropped from heights over flat ground, one drop per worm per turn; the turn is then
// ended (level.test.endTurn) so the engine applies the pending fall damage (GameLogic.ApplyDamage) and the health is read.
// usage: node falls.mjs <inst> <out.json> <h1,h2,...> [cx cz]
import fs from "node:fs";
import { Live, sleep } from "./live.mjs";
const [inst, outFile, hs, xs, zs] = process.argv.slice(2);
const g = await Live.connect(inst);
const heights = hs.split(",").map(Number);
const out = fs.existsSync(outFile) ? JSON.parse(fs.readFileSync(outFile, "utf8")) : { drops: [] };
const save = () => fs.writeFileSync(outFile, JSON.stringify(out, null, 1));
const cx = xs ? +xs : 60, cz = zs ? +zs : 210;
const pts = [];
for (let x = cx - 100; x <= cx + 100; x += 25) for (let z = cz - 100; z <= cz + 100; z += 25) pts.push([x, z]);
const r = await g.rays(pts.map(([x, z]) => [x, 400, z, x, -100, z]));
const spots = pts.map(([x, z], i) => ({ x, z, y: r[i].hit ? r[i].at[1] : null, ny: r[i].hit ? r[i].normal[1] : 0 })).filter((p) => p.y !== null && p.ny > 0.995 && Math.abs(p.y - 70) < 2);
console.error(`flat spots ${spots.length}`);
let hi = 0, si = 0;
while (hi < heights.length) {
  let t;
  for (let k = 0; k < 40; k++) { t = await g.turn(); if (t.phase === "play") break; await sleep(1500); }
  await g.simLua("SendMessage('GameLogic.TurnTime.Pause')");
  const ws = (await g.worms()).filter((w) => w.alive && w.slot !== t.worm);
  const batch = [];
  for (const w of ws) {
    if (hi >= heights.length) break;
    const sp = spots[si++ % spots.length];
    const h = heights[hi++];
    batch.push({ slot: w.slot, hp0: w.hp, h, spot: sp, mark: g.mark() });
    await g.place(w.slot, [sp.x, sp.y + h, sp.z]);
    await sleep(300);
  }
  await sleep(4500);
  const m0 = Math.min(...batch.map((b) => b.mark));
  const lines = g.nav(m0);
  await g.rpc("level.test.endTurn", {});
  await sleep(6000);
  const after = await g.worms();
  for (const b of batch) {
    const L = lines.filter((l) => l.slot === b.slot);
    const fall = L.filter((l) => l.kind === "w" && l.st === 2);
    const last = fall[fall.length - 1];
    const land = L.find((l) => l.kind === "s" && l.from === 2);
    const a = after.find((w) => w.slot === b.slot);
    const d = { ...b, hp1: a ? a.hp : null, dmg: a ? b.hp0 - a.hp : null, lastBallistic: last, land, ticks: fall.length, lines: L.length };
    out.drops.push(d); save();
    console.error(`slot ${b.slot} h ${b.h} dmg ${d.dmg} vy ${last && last.v[1]} land ${land && land.to} ticks ${fall.length}`);
  }
}
g.close();
console.log(JSON.stringify({ ok: true, drops: out.drops.length }));
