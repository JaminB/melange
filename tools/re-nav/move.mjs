// re-nav movement trials on a leased offline Test (Live connection): walk, jump, backflip from fixed spots.
// usage: node move.mjs <inst> <out.json> <kind:walk|jump|backflip|flip2|all> <n> [x z]
import fs from "node:fs";
import { Live, sleep } from "./live.mjs";
const [inst, outFile, kind = "all", nStr = "10", xs, zs] = process.argv.slice(2);
const g = await Live.connect(inst);
const N = +nStr;
const out = fs.existsSync(outFile) ? JSON.parse(fs.readFileSync(outFile, "utf8")) : { trials: [] };
const save = () => fs.writeFileSync(outFile, JSON.stringify(out, null, 1));
async function heightMap(cx, cz, half, step) {
  const pts = [];
  for (let x = cx - half; x <= cx + half; x += step) for (let z = cz - half; z <= cz + half; z += step) pts.push([x, z]);
  const r = await g.rays(pts.map(([x, z]) => [x, 400, z, x, -100, z]));
  return pts.map(([x, z], i) => ({ x, z, y: r[i].hit ? r[i].at[1] : null, ny: r[i].hit ? r[i].normal[1] : null, n: r[i].hit ? r[i].normal : null }));
}
async function ground(x, z) { const r = (await g.rays([[x, 400, z, x, -100, z]]))[0]; return r.hit ? r.at[1] : null; }
async function lineFlat(x, z, dx, dz, from, to, y0, tol = 1.0) {
  const segs = [];
  for (let d = from; d <= to; d += 5) segs.push([x + dx * d, y0 + 60, z + dz * d, x + dx * d, y0 - 60, z + dz * d]);
  const r = await g.rays(segs);
  return r.every((h) => h.hit && Math.abs(h.at[1] - y0) <= tol && h.normal[1] > 0.98);
}
async function activeSlot() { const t = await g.turn(); return t.phase === "play" ? t.worm : -1; }
async function pause() { await g.simLua("SendMessage('GameLogic.TurnTime.Pause')"); }
function segment(lines, slot) {
  const L = lines.filter((l) => l.slot === slot && (l.kind === "w" || l.kind === "s"));
  return L;
}
async function trial(kind, slot, P) {
  await g.place(slot, [P.x, P.y + 1.5, P.z]);
  await sleep(1500);
  const w0 = (await g.worms()).find((w) => w.slot === slot);
  const m = g.mark();
  const input = { jump: ["Input.Jump"], backflip: ["Input.JumpBack"], walk: ["Input.MoveForward"] }[kind];
  if (kind === "flip2") { await g.drive(["Input.Jump"], 60); await sleep(120); await g.drive(["Input.Jump"], 60); }
  else if (kind === "back2") { await g.drive(["Input.JumpBack"], 60); await sleep(120); await g.drive(["Input.JumpBack"], 60); }
  else if (kind === "fwdflip") { await g.drive(["Input.MoveForward"], 900); await sleep(400); await g.drive(["Input.Jump"], 60); await sleep(120); await g.drive(["Input.Jump"], 60); }
  else if (kind === "backstep2") { await g.drive(["Input.MoveBackward"], 300); await sleep(500); await g.drive(["Input.Jump"], 60); await sleep(120); await g.drive(["Input.Jump"], 60); }
  else if (kind === "wf_flip2") { await g.drive(["Input.MoveForward"], 300); await sleep(1500); await g.drive(["Input.Jump"], 60); await sleep(120); await g.drive(["Input.Jump"], 60); }
  else if (kind === "wb_flip2") { await g.drive(["Input.MoveBackward"], 300); await sleep(1500); await g.drive(["Input.Jump"], 60); await sleep(120); await g.drive(["Input.Jump"], 60); }
  // bf: a double tap of JumpBack with no direction held (worm +0x159 = 0: the backflip); vhold: Jump held past the 300 ms
  // window (the vertical jump); fflip: forward held, then a double tap, let go before the launch; air: a jump with forward held in flight
  else if (kind === "bf") { await g.drive(["Input.JumpBack"], 60); await sleep(130); await g.drive(["Input.JumpBack"], 60); }
  else if (kind === "vhold") await g.drive(["Input.Jump"], 600);
  else if (kind === "air") { await g.drive(["Input.Jump"], 80); await sleep(400); await g.drive(["Input.MoveForward"], 1400); }
  else if (kind === "vert") { await g.drive(["Input.JumpBack"], 60); await sleep(120); await g.drive(["Input.Jump"], 60); }
  else await g.drive(input, kind === "walk" ? 3000 : 100);
  await sleep(kind === "walk" ? 4200 : 4500);
  const lines = segment(g.nav(m), slot);
  const t = { kind, slot, P, start: w0, lines };
  out.trials.push(t); save();
  const st = lines.filter((l) => l.kind === "s").map((l) => `${l.t}:${l.from}->${l.to}@${l.p.map((v) => v.toFixed(1)).join(",")}`);
  console.error(`${kind} slot ${slot} yaw ${w0 && w0.yaw.toFixed(2)} lines ${lines.length} ${st.join(" ")}`);
  return t;
}
await pause();
let slot = await activeSlot();
for (let k = 0; slot < 0 && k < 60; k++) { await sleep(1000); slot = await activeSlot(); }
if (slot < 0) { console.error("no play turn"); process.exit(1); }
const cx = xs ? +xs : 60, cz = zs ? +zs : 210;
const hm = await heightMap(cx, cz, 120, 10);
out.hm = hm; save();
const w = (await g.worms()).find((q) => q.slot === slot);
const kinds = kind === "all" ? ["walk", "jump", "backflip"] : [kind];
for (const k of kinds) {
  let done = 0;
  for (let tries = 0; done < N && tries < 40; tries++) {
    slot = await activeSlot();
    if (slot < 0) { await sleep(3000); continue; }
    await pause();
    const ww = (await g.worms()).find((q) => q.slot === slot);
    const dx = Math.sin(ww.yaw), dz = Math.cos(ww.yaw);
    // candidates: spots whose facing line is flat from -70 to +110
    const cands = hm.filter((p) => p.y !== null && p.ny > 0.99).sort(() => 0.5 - Math.random());
    let P = null;
    for (const c of cands.slice(0, 25)) if (await lineFlat(c.x, c.z, dx, dz, -70, 110, c.y)) { P = c; break; }
    if (!P) { console.error("no flat line for yaw", ww.yaw.toFixed(2)); await g.drive(["Input.TurnLeft"], 300); await sleep(800); continue; }
    await trial(k, slot, P);
    done++;
  }
}
g.close();
console.log(JSON.stringify({ ok: true, trials: out.trials.length }));
