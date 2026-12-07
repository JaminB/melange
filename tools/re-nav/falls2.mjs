// re-nav fall trials, active worm: placed at ground + h over flat ground (placeWorm leaves a worm hanging until it
// moves), nudged with a 150 ms Input.MoveForward so the Ambulatory step finds no ground and goes ballistic, then the
// turn is ended (the damage ends it anyway) so the engine applies the pending fall damage; health read at the next turn.
// usage: node falls2.mjs <inst> <out.json> <h1,h2,...> [cx cz]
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
const fpts = [];
for (let x = cx - 220; x <= cx + 220; x += 10) for (let z = cz - 220; z <= cz + 220; z += 10) fpts.push([x, z]);
const fr = await g.rays(fpts.map(([x, z]) => [x, 400, z, x, -100, z]));
const fine = fpts.map(([x, z], i) => ({ x, z, y: fr[i].hit ? fr[i].at[1] : null, ny: fr[i].hit ? fr[i].normal[1] : 0 })).filter((p) => p.y !== null && p.ny > 0.995 && Math.abs(p.y - 70) < 2);
console.error(`fine flat ${fine.length}`);
// park every worm on the ground first (earlier placements left some hanging)
{ const ws = await g.worms(); let k = 0; for (const w of ws) { const sp = spots[(k += 3) % spots.length]; if (w.y > sp.y + 5) await g.place(w.slot, [sp.x, sp.y + 1, sp.z]); } }
let lastTurn = -1, si = 5;
for (const h of heights) {
  let t;
  for (let k = 0; k < 60; k++) { t = await g.turn(); if (t.phase === "play" && t.index !== lastTurn) break; await sleep(1000); }
  lastTurn = t.index;
  await g.simLua("SendMessage('GameLogic.TurnTime.Pause')");
  const w0 = (await g.worms()).find((w) => w.slot === t.worm);
  // a spot whose line along the facing is flat for the drift (walk speed 0.049 u/ms times the fall time) and whose
  // column and drift path are clear of land
  const dx = Math.sin(w0.yaw), dz = Math.cos(w0.yaw);
  const T = Math.sqrt((2 * h) / 0.00025), drift = 0.05 * T;
  let sp = null;
  for (const c of fine.sort(() => 0.5 - Math.random()).slice(0, 60)) {
    const segs = [];
    for (let d = 0; d <= drift + 25; d += 6) segs.push([c.x + dx * d, c.y + 40, c.z + dz * d, c.x + dx * d, c.y - 40, c.z + dz * d]);
    for (let k = 0; k < 8; k++) { const a = (drift * k) / 8, b = (drift * (k + 1)) / 8;
      const ya = c.y + h * (1 - (a / drift) ** 2), yb = c.y + h * (1 - (b / drift) ** 2) + 3;
      segs.push([c.x + dx * a, ya + 3, c.z + dz * a, c.x + dx * b, yb, c.z + dz * b]); }
    const rr = await g.rays(segs);
    const nl = segs.length - 8;
    if (rr.slice(0, nl).every((q) => q.hit && Math.abs(q.at[1] - c.y) < 1 && q.normal[1] > 0.99) && rr.slice(nl).every((q) => !q.hit)) { sp = c; break; }
  }
  if (!sp) { console.error(`h ${h}: no clear spot for yaw ${w0.yaw.toFixed(2)}`); out.skipped = (out.skipped || 0) + 1; save(); try { await g.rpc("level.test.endTurn", {}); } catch {} await sleep(3000); continue; }
  await g.place(t.worm, [sp.x, sp.y + h, sp.z]);
  await sleep(600);
  const m = g.mark();
  await g.drive(["Input.MoveForward"], 150);
  await sleep(Math.sqrt((2 * h) / 0.00025) + 2500);
  const L = g.nav(m).filter((l) => l.slot === t.worm);
  const fall = L.filter((l) => l.kind === "w" && l.st === 2);
  const last = fall[fall.length - 1];
  const land = L.find((l) => l.kind === "s" && l.from === 2);
  let groundAtLand = null, near = null;
  if (land) {
    const rr = (await g.rays([[land.p[0], land.p[1] + 200, land.p[2], land.p[0], land.p[1] - 200, land.p[2]]]))[0];
    groundAtLand = rr.hit ? +rr.at[1].toFixed(2) : null;
    try { const e = await g.rpc("entities.list", {}); near = (e.entities || e || []).filter((q) => q.pos && Math.hypot(q.pos.x - land.p[0], q.pos.z - land.p[2]) < 30).map((q) => ({ kind: q.kind, type: q.type, pos: [q.pos.x, q.pos.y, q.pos.z] })); } catch (e) { near = String(e).slice(0, 100); }
  }
  try { await g.rpc("level.test.endTurn", {}); } catch {}
  await sleep(4000);
  let a;
  for (let k = 0; k < 30; k++) { const tt = await g.turn(); if (tt.index !== lastTurn) break; await sleep(1000); }
  await sleep(1500);
  a = (await g.worms()).find((w) => w.slot === t.worm);
  const d = { turn: t.index, slot: t.worm, h, spot: sp, hp0: w0.hp, hp1: a.hp, dmg: w0.hp - a.hp, lastBallistic: last, land, ticks: fall.length, groundAtLand, near };
  out.drops.push(d); save();
  console.error(`turn ${t.index} slot ${t.worm} h ${h} dmg ${d.dmg} vy ${last && last.v[1]} land ${land && land.to}@${land && land.t} ticks ${fall.length}`);
  if (a.hp < 35) console.error(`slot ${t.worm} low hp`);
}
g.close();
console.log(JSON.stringify({ ok: true, drops: out.drops.length }));
