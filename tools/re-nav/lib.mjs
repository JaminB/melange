// re-nav driver helpers over pt (tools/playtest/pt.mjs of the shared playtest worktree).
import { execFileSync } from "node:child_process";
import fs from "node:fs";
export const PT = process.env.PT || "C:/Users/Jamin/Desktop/melange-wt-playtest/tools/playtest/pt.mjs";
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
export function pt(args, { timeout = 300000 } = {}) {
  let out = "";
  try {
    out = execFileSync(process.execPath, [PT, ...args], { encoding: "utf8", timeout, stdio: ["ignore", "pipe", "pipe"], maxBuffer: 64 << 20 });
  } catch (e) { out = (e.stdout || "") + ""; }
  const line = out.trim().split("\n").pop() || "{}";
  try { return JSON.parse(line); } catch { return { ok: false, raw: line }; }
}
export class Game {
  constructor(lease, inst, dir) { this.L = lease; this.I = inst; this.dir = dir || `C:/Users/Jamin/Desktop/WUMFix/testenv/${inst}`; }
  rpc(method, params = {}) {
    const r = pt(["rpc", "--lease", this.L, "--inst", this.I, method, JSON.stringify(params)]);
    if (!r.ok) throw new Error(`${method}: ${JSON.stringify(r).slice(0, 400)}`);
    return r.result;
  }
  lua(code, mod = "va-probe") {
    const r = pt(["lua", "--lease", this.L, "--inst", this.I, "--mod", mod, code]);
    if (!r.ok) throw new Error(`lua: ${JSON.stringify(r).slice(0, 400)}`);
    return r.value;
  }
  json(code) { const v = this.lua(`return wum.json.encode((function() ${code} end)())`); return typeof v === "string" ? JSON.parse(v) : v; }
  verb(v) { return pt(["verb", "--lease", this.L, "--inst", this.I, v]); }
  worms() { return this.json(`local o={} for _,w in ipairs(wum.game.worms() or {}) do o[#o+1]={slot=w.slot,team=w.team,hp=w.health,alive=w.alive,x=w.pos.x,y=w.pos.y,z=w.pos.z,yaw=w.yaw} end return o`); }
  turn() { return this.json(`return wum.game.turn() or {}`); }
  place(slot, p, extra = {}) { return this.rpc("level.test.placeWorm", { worm: slot, pos: p, ...extra }); }
  drive(hold, ms) { return this.rpc("input.drive", { hold, ms }); }
  rays(segs) { // [[x0,y0,z0,x1,y1,z1]...] any length
    const out = [];
    for (let i = 0; i < segs.length; i += 64) out.push(...this.rpc("level.test.landRay", { segments: segs.slice(i, i + 64) }).rays);
    return out;
  }
  simLua(code) { return this.rpc("level.test.lua", { code }); }
  log() { return fs.readFileSync(`${this.dir}/Melange/Melange.log`, "latin1"); }
  // nav sampler lines since (and including) tick t0
  nav(t0 = 0) {
    const out = [];
    for (const ln of this.log().split(/\r?\n/)) {
      const m = /\[mod\] va-kit @(\d+): nav: (.*)$/.exec(ln);
      if (!m) continue;
      const tick = +m[1];
      const s = m[2];
      let k;
      if ((k = /^w (\d+) st (\d+) p (\S+) (\S+) (\S+) v (\S+) (\S+) (\S+) h (\d+) yaw (\S+)/.exec(s)))
        out.push({ t: tick, kind: "w", slot: +k[1], st: +k[2], p: [+k[3], +k[4], +k[5]], v: [+k[6], +k[7], +k[8]], hp: +k[9], yaw: +k[10] });
      else if ((k = /^s (\d+) (\d+)->(\d+) p (\S+) (\S+) (\S+) v (\S+) (\S+) (\S+) h (\d+)/.exec(s)))
        out.push({ t: tick, kind: "s", slot: +k[1], from: +k[2], to: +k[3], p: [+k[4], +k[5], +k[6]], v: [+k[7], +k[8], +k[9]], hp: +k[10] });
      else out.push({ t: tick, kind: "x", text: s });
    }
    return out;
  }
  tick() { const w = this.json(`local t = wum.wormsign and wum.wormsign.tick() return {t = t and t.tick or -1}`); return w.t; }
}
