// re-nav analysis of a session's Melange.log (nav sampler lines) and the falls JSON.
// usage: node analyze.mjs jumps <Melange.log> <slot>   |   node analyze.mjs falls <falls.json>
import fs from "node:fs";
const G = -0.00025, TICK = 20;
const [mode, file, slotS] = process.argv.slice(2);
function parse(file) {
  const out = [];
  for (const ln of fs.readFileSync(file, "latin1").split(/\r?\n/)) {
    const m = /\[mod\] va-kit @(\d+): nav: (.*)$/.exec(ln); if (!m) continue;
    const t = +m[1], s = m[2]; let k;
    if ((k = /^w (\d+) st (\d+) p (\S+) (\S+) (\S+) v (\S+) (\S+) (\S+) h (\d+) yaw (\S+)/.exec(s))) out.push({ t, kind: "w", slot: +k[1], st: +k[2], p: [+k[3], +k[4], +k[5]], v: [+k[6], +k[7], +k[8]], hp: +k[9], yaw: +k[10] });
    else if ((k = /^s (\d+) (\d+)->(\d+) p (\S+) (\S+) (\S+) v (\S+) (\S+) (\S+) h (\d+)/.exec(s))) out.push({ t, kind: "s", slot: +k[1], from: +k[2], to: +k[3], p: [+k[4], +k[5], +k[6]], v: [+k[7], +k[8], +k[9]], hp: +k[10] });
    else if ((k = /^data (.*)$/.exec(s))) out.push({ t, kind: "data", text: k[1] });
  }
  return out;
}
// The model (docs/re/hands-nav.md): launch from the spot the worm stood on when its state went 1 -> 2, velocity
// (sin yaw * vh, vy, cos yaw * vh) with (vh, vy) from the WXWorm data and Gravity; positions follow the exact parabola at
// every 20 ms tick; the worm lands at the first tick whose y is at or below the ground there.
export function model(kind, d = {}) {
  const g = d.g ?? G, Hj = d.Hj ?? 50, Dj = d.Dj ?? 80, Hb = d.Hb ?? 80, Db = d.Db ?? 40;
  const vyj = Math.sqrt(-2 * g * Hj), Tj = (2 * vyj) / -g;
  if (kind === "jump") return { vh: Dj / Tj, vy: vyj };
  const vyb = Math.sqrt(-2 * g * Hb);
  // both flips: vx = distance / the JUMP's flight time (0x5a5d30 divides by it), so a flip lands about 50.6 units away
  return { vh: kind === "fwdflip" ? Db / Tj : -Db / Tj, vy: vyb };
}
export function predictLanding(p0, yaw, kind, groundY, d) {
  const { vh, vy } = model(kind, d); const g = (d && d.g) ?? G;
  const vx = Math.sin(yaw) * vh, vz = Math.cos(yaw) * vh;
  for (let k = 1; k < 1000; k++) {
    const t = k * TICK, y = p0[1] + vy * t + 0.5 * g * t * t;
    if (vy + g * t < 0 && y <= groundY) return { k, p: [p0[0] + vx * t, y, p0[2] + vz * t] };
  }
}
if (mode === "jumps") {
  const slot = +slotS;
  const L = parse(file).filter((l) => l.slot === slot);
  const rows = [];
  for (let i = 0; i < L.length; i++) {
    const a = L[i];
    if (!(a.kind === "s" && a.from === 1 && a.to === 2)) continue;
    const pre = L.slice(0, i).reverse().find((l) => l.kind === "s" && l.from === 0 && l.to === 1);
    const land = L.slice(i + 1).find((l) => l.kind === "s" && l.from === 2);
    if (!land) continue;
    const traj = L.slice(i, L.indexOf(land)).filter((l) => l.kind === "w" && l.st === 2);
    const yaw = traj[0] ? traj[0].yaw : NaN;
    const vh = Math.hypot(a.v[0], a.v[2]);
    const fwd = (a.v[0] * Math.sin(yaw) + a.v[2] * Math.cos(yaw)) > 0;
    const kind = Math.abs(a.v[1] - 0.15811) < 0.002 ? "jump" : (fwd ? "fwdflip" : "backflip");
    const apex = Math.max(...traj.map((l) => l.p[1])) - a.p[1];
    const horiz = Math.hypot(land.p[0] - a.p[0], land.p[2] - a.p[2]);
    const pr = predictLanding(a.p, yaw, kind, land.p[1]);
    const err = pr ? Math.hypot(pr.p[0] - land.p[0], pr.p[2] - land.p[2], pr.p[1] - land.p[1]) : null;
    const errXZ = pr ? Math.hypot(pr.p[0] - land.p[0], pr.p[2] - land.p[2]) : null;
    rows.push({ kind, launchTick: a.t, delayTicks: pre ? a.t - pre.t : null, airTicks: land.t - a.t, from: a.p, to: land.p, landState: land.to, yaw,
      v0: a.v, vh: +vh.toFixed(5), apex: +apex.toFixed(2), horiz: +horiz.toFixed(2), dy: +(land.p[1] - a.p[1]).toFixed(2),
      pred: pr && { k: pr.k, p: pr.p.map((v) => +v.toFixed(2)) }, err: err === null ? null : +err.toFixed(2), errXZ: errXZ === null ? null : +errXZ.toFixed(2) });
  }
  console.log(JSON.stringify(rows, null, 0).replace(/\},\{/g, "},\n{"));
}
if (mode === "falls") {
  // (and landed on land: within 3 units of the ground under the landing point)
  // A drop is clean when it was an uninterrupted free fall (the last ballistic vy is within 0.012 u/ms, about two ticks of
  // gravity, of sqrt(2|g|hEff), hEff = drop top minus landing y) ending standing (state 0). Others are reported as excluded.
  const pred = (v) => (v > 0.3 ? Math.floor(100 * (v - 0.30000001192092896)) + 1 : 0);
  const rows = [];
  for (const f of process.argv.slice(3)) for (const d of JSON.parse(fs.readFileSync(f, "utf8")).drops) {
    if (!d.land) { rows.push({ h: d.h, excluded: "no landing logged" }); continue; }
    const top = d.spot.y + d.h, hEff = top - d.land.p[1];
    const vff = Math.sqrt(-2 * G * hEff);
    const groundY = d.groundAtLand ?? d.spot.y;   // falls3 on: the landRay ground at the landing point; before: the spot's
    const onLand = Math.abs(d.land.p[1] - groundY) < 3;
    const clean = d.land.to === 0 && d.dmg !== null && d.lastBallistic && Math.abs(-d.lastBallistic.v[1] - vff) < 0.012 && onLand;
    const kImp = Math.ceil(Math.sqrt((2 * hEff) / -G) / TICK);
    const p1 = pred(Math.sqrt(-2 * G * hEff)), p2 = pred(-G * TICK * kImp);
    rows.push({ file: f.split(/[\/]/).pop(), turn: d.turn, slot: d.slot, h: d.h, hEff: +hEff.toFixed(1), dmg: d.dmg, vyLast: d.lastBallistic && d.lastBallistic.v[1],
      landTo: d.land.to, landY: d.land.p[1], spotY: d.spot.y, clean, pred: p1, predTick: p2, err: d.dmg - p1, onLand, groundY, near: d.near, excluded: clean ? undefined : "not a free fall to a standing landing on land (hit or landed on a prop, hit a wall, or slid)" });
  }
  for (const r of rows) console.log(JSON.stringify(r));
  const c = rows.filter((r) => r.clean);
  console.error(`clean ${c.length}/${rows.length}, max |err| ${Math.max(...c.map((r) => Math.abs(r.err)))}, within 5: ${c.filter((r) => Math.abs(r.err) <= 5).length}`);
}
