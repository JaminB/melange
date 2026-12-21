// scan a box for flat ground with landRay: node scan.mjs <lease> <inst> cx cz half step
import { Game } from "./lib.mjs";
const [L, I, cx, cz, half, step] = process.argv.slice(2);
const g = new Game(L, I);
const pts = [];
for (let x = +cx - +half; x <= +cx + +half; x += +step) for (let z = +cz - +half; z <= +cz + +half; z += +step) pts.push([x, z]);
const r = g.rays(pts.map(([x, z]) => [x, 1500, z, x, -300, z]));
const rows = pts.map(([x, z], i) => ({ x, z, hit: r[i].hit, y: r[i].hit ? r[i].at[1] : null, ny: r[i].hit ? r[i].normal[1] : null }));
console.log(JSON.stringify(rows));
