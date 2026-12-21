// re-nav nav dump: AISceneGraphService grids (clear cells = path nodes), flags, jump tables, and a landRay check of
// every clear node. usage: node navdump.mjs <inst> <out.json> [maxCheck]
import fs from "node:fs";
import { Live } from "./live.mjs";
const [inst, outFile, maxCheck = "100000"] = process.argv.slice(2);
const g = await Live.connect(inst);
const info = await g.json(`return NAVDUMP.info()`);
const flags = await g.json(`return NAVDUMP.flags()`);
const jumps = [];
for (const t of [1, 2]) { const r = await g.lua(`return NAVDUMP.jump(${t})`); jumps.push(r.text ?? r.value); }
const nodes = [];
for (let gi = 1; gi <= info.grids; gi++) {
  const G = info.list[gi - 1];
  const W = G.x1 - G.x0;
  for (let l = 1; l <= 2; l++) {
    const n = G.layers[l - 1].nOcc;
    for (let from = 0; from < n; from += 3000) {
      const r = await g.lua(`return NAVDUMP.cells(${gi}, ${l}, ${from}, 3000, true)`);
      const s = r.text ?? r.value;
      if (!s) continue;
      for (const c of String(s).split(";")) {
        const [i, f, a, b] = c.split(":").map(Number);
        // i = (z - z0) * W - x0 + x, with x in [x0, x1): x = x0 + ((i + x0) mod W)... solve: i + x0 = (z - z0) * W + x
        const k = i + G.x0; const zr = Math.floor((k - G.x0) / W); const x = k - zr * W; const z = zr + G.z0;
        nodes.push({ g: gi, l, i, x, z, wx: x * info.cell + info.ox, wz: z * info.cell + info.oz, a, b, h: (a + b) / 2, f });
      }
    }
  }
}
// landRay check: a vertical ray from h+15 to h-15 at the node: it must hit land within 3 units of h, on ground that is
// not a wall (normal y >= 0.5)
const chk = nodes.slice(0, +maxCheck);
const rays = await g.rays(chk.map((n) => [n.wx, n.h + 15, n.wz, n.wx, n.h - 15, n.wz]));
let ok = 0, near = 0;
chk.forEach((n, k) => { const r = rays[k]; n.ray = r.hit ? { y: +r.at[1].toFixed(2), ny: +r.normal[1].toFixed(3) } : null; if (r.hit && Math.abs(r.at[1] - n.h) <= 3 && r.normal[1] >= 0.5) { ok++; n.ok = true; } if (r.hit) near++; });
const res = { info, flags, jumps, nodes: nodes.length, checked: chk.length, onLand: ok, anyHit: near, pct: +(100 * ok / chk.length).toFixed(2) };
fs.writeFileSync(outFile, JSON.stringify({ ...res, nodeList: nodes }));
console.log(JSON.stringify({ ...res, info: { ...info, list: info.list.map((G) => ({ x0: G.x0, z0: G.z0, x1: G.x1, z1: G.z1, min: G.min, max: G.max, layers: G.layers.map((L) => L.nOcc) })) } }));
g.close();
