// re-nav walking on slopes: find straight ground profiles along the active worm's facing whose grade is near each
// target angle (positive uphill), stand the worm at the foot and walk 1500 ms; logs speed, climb and states.
// usage: node slope.mjs <inst> <out.json> [angles e.g. 5,15,25,35,45,55,-15,-30,-45]
import fs from "node:fs";
import { Live, sleep } from "./live.mjs";
const [inst, outFile, angS = "5,10,20,30,35,40,45,50,60,-20,-35", boundS = "-1400,1000,-1050,1100"] = process.argv.slice(2);
const [BX0, BX1, BZ0, BZ1] = boundS.split(",").map(Number);
const MINY = Number(process.argv[6] ?? 40);   // starts and profiles above this height only: a walk must not end in the sea
const g = await Live.connect(inst);
const out = fs.existsSync(outFile) ? JSON.parse(fs.readFileSync(outFile, "utf8")) : { trials: [] };
const save = () => fs.writeFileSync(outFile, JSON.stringify(out, null, 1));
let t0, dx, dz;
async function facing() {
  for (let k = 0; k < 60; k++) { t0 = await g.turn(); if (t0.phase === "play") break; await sleep(1000); }
  await g.simLua("SendMessage('GameLogic.TurnTime.Pause')");
  const w = (await g.worms()).find((q) => q.slot === t0.worm);
  dx = Math.sin(w.yaw); dz = Math.cos(w.yaw);
}
const STEP = 8;
const grid = new Map();
const pts = [];
for (let x = BX0; x <= BX1; x += STEP * 3) for (let z = BZ0; z <= BZ1; z += STEP * 3) pts.push([x, z]);
const rr = await g.rays(pts.map(([x, z]) => [x, 600, z, x, -250, z]));
// coarse grade along facing from neighbouring coarse points
const cands = [];
const idx = new Map();
pts.forEach(([x, z], i) => { idx.set(`${x},${z}`, i); if (rr[i].hit) grid.set(`${x},${z}`, rr[i].at[1]); });
for (const [x, z] of pts) {
  const y0 = grid.get(`${x},${z}`); if (y0 === undefined) continue;
  const n = rr[idx.get(`${x},${z}`)];
  const ny = n.normal[1]; const ang = Math.acos(Math.min(1, ny)) * 180 / Math.PI;
  if (ang > 3 && y0 > MINY) cands.push({ x, z, y: y0, ang, nx: n.normal[0], nz: n.normal[2] });
}
console.error(`cands ${cands.length}`);
const targets = angS.split(",").map(Number);
for (const ta of targets) {
  await facing();
  // the grade along the facing of a plane with normal n: uphill when n's horizontal part points against the facing
  const pool = cands.filter((c) => { const along = -(c.nx * dx + c.nz * dz); const g_ = Math.atan2(along, Math.sqrt(Math.max(0, 1 - c.nx * c.nx - c.nz * c.nz))) * 180 / Math.PI; c.grade = g_; return Math.abs(g_ - ta) < 4; }).sort(() => 0.5 - Math.random());
  let done = 0;
  for (const c of pool.slice(0, 40)) {
    if (done >= 1) break;
    // profile 0..90 along the facing from 20 back
    const segs = []; for (let d = -20; d <= 90; d += 5) segs.push([c.x + dx * d, c.y + 150, c.z + dz * d, c.x + dx * d, c.y - 150, c.z + dz * d]);
    const pr = await g.rays(segs);
    if (!pr.every((q) => q.hit && q.at[1] > MINY)) continue;
    const ys = pr.map((q) => q.at[1]); const ds = segs.map((_, k) => -20 + 5 * k);
    // fit a line over 0..60 and require it straight
    const sel = ds.map((d, k) => [d, ys[k]]).filter(([d]) => d >= -10 && d <= 60);
    const n = sel.length, sx = sel.reduce((a, [d]) => a + d, 0), sy = sel.reduce((a, [, y]) => a + y, 0);
    const sxx = sel.reduce((a, [d]) => a + d * d, 0), sxy = sel.reduce((a, [d, y]) => a + d * y, 0);
    const k = (n * sxy - sx * sy) / (n * sxx - sx * sx), b = (sy - k * sx) / n;
    const res = Math.max(...sel.map(([d, y]) => Math.abs(y - (k * d + b))));
    const grade = Math.atan(k) * 180 / Math.PI;
    if (res > 2.5 || Math.abs(grade - ta) > 5) continue;
    let t = await g.turn(); if (t.phase !== "play" || t.worm !== t0.worm) { console.error("turn changed"); break; }
    await g.place(t0.worm, [c.x, c.y + 0.5, c.z]); await sleep(1200);
    const m = g.mark();
    await g.drive(["Input.MoveForward"], 1500); await sleep(2500);
    const L = g.nav(m).filter((l) => l.slot === t0.worm && (l.kind === "w" || l.kind === "s"));
    const ws = L.filter((l) => l.kind === "w");
    const first = ws[0], last = ws[ws.length - 1];
    const movingTicks = ws.filter((l) => Math.hypot(l.v[0], l.v[2]) > 0.001).length;
    const horiz = first && last ? (last.p[0] - first.p[0]) * dx + (last.p[2] - first.p[2]) * dz : null;
    const tr = { target: ta, slot: t0.worm, facing: [dx, dz], grade: +grade.toFixed(1), residual: +res.toFixed(2), start: [c.x, c.y, c.z], profile: ys.map((y) => +y.toFixed(2)),
      along: horiz, dy: last && first ? +(last.p[1] - first.p[1]).toFixed(2) : null, ticks: last && first ? last.t - first.t : null, movingTicks,
      states: [...new Set(ws.map((l) => l.st))], trans: L.filter((l) => l.kind === "s").map((l) => `${l.from}->${l.to}`), lines: L };
    out.trials.push(tr); save(); done++;
    console.error(`target ${ta} grade ${tr.grade} along ${horiz && horiz.toFixed(1)} dy ${tr.dy} moving ${movingTicks} states ${tr.states} ${tr.trans.join(" ")}`);
  }
  if (!done) console.error(`target ${ta}: no straight profile`);
}
g.close(); console.log(JSON.stringify({ ok: true, n: out.trials.length }));
