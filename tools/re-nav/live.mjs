// re-nav: a persistent Oasis connection to a leased instance (the lease is taken and released with pt; this only talks
// to the game it holds), so a step costs one round trip instead of a pt process (20 s each on the loaded box).
import fs from "node:fs";
import { open } from "../playtest/lib/oasis.mjs";
export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
export class Live {
  static async connect(inst) {
    const g = new Live(); g.I = inst; g.dir = `C:/Users/Jamin/Desktop/WUMFix/testenv/${inst}`;
    const url = fs.readFileSync(`${g.dir}/Melange/oasis_url.txt`, "utf8").trim();
    g.c = await open(url, { openTimeoutMs: 20000 });
    return g;
  }
  close() { this.c.close(); }
  rpc(m, p = {}, t = 30000) { return this.c.call(m, p, t); }
  async lua(code, mod = "va-probe") {
    const r = await this.rpc("lua.eval", { target: "mod", mod, code }, 60000);
    if (r && r.ok === false) throw new Error(`lua: ${JSON.stringify(r).slice(0, 300)}`);
    return r;
  }
  async json(code) {
    const r = await this.lua(`return wum.json.encode((function() ${code} end)())`);
    const t = r.text ?? r.value ?? r.result;
    return typeof t === "string" ? JSON.parse(t) : t;
  }
  worms() { return this.json(`local o={} for _,w in ipairs(wum.game.worms() or {}) do o[#o+1]={slot=w.slot,team=w.team,hp=w.health,alive=w.alive,x=w.pos.x,y=w.pos.y,z=w.pos.z,yaw=w.yaw} end return o`); }
  turn() { return this.json(`return wum.game.turn() or {}`); }
  place(slot, p, extra = {}) { return this.rpc("level.test.placeWorm", { worm: slot, pos: p, ...extra }); }
  drive(hold, ms) { return this.rpc("input.drive", { hold, ms }); }
  simLua(code) { return this.rpc("level.test.lua", { code }); }
  async rays(segs) {
    const out = [];
    for (let i = 0; i < segs.length; i += 64) out.push(...(await this.rpc("level.test.landRay", { segments: segs.slice(i, i + 64) })).rays);
    return out;
  }
  mark() { return fs.statSync(`${this.dir}/Melange/Melange.log`).size; }
  log(from = 0) {
    const fd = fs.openSync(`${this.dir}/Melange/Melange.log`, "r");
    const n = fs.fstatSync(fd).size - from; const b = Buffer.alloc(Math.max(0, n));
    fs.readSync(fd, b, 0, b.length, from); fs.closeSync(fd); return b.toString("latin1");
  }
  nav(from = 0) {
    const out = [];
    for (const ln of this.log(from).split(/\r?\n/)) {
      const m = /\[mod\] va-kit @(\d+): nav: (.*)$/.exec(ln);
      if (!m) continue;
      const tick = +m[1], s = m[2];
      let k;
      if ((k = /^w (\d+) st (\d+) p (\S+) (\S+) (\S+) v (\S+) (\S+) (\S+) h (\d+) yaw (\S+)/.exec(s)))
        out.push({ t: tick, kind: "w", slot: +k[1], st: +k[2], p: [+k[3], +k[4], +k[5]], v: [+k[6], +k[7], +k[8]], hp: +k[9], yaw: +k[10] });
      else if ((k = /^s (\d+) (\d+)->(\d+) p (\S+) (\S+) (\S+) v (\S+) (\S+) (\S+) h (\d+)/.exec(s)))
        out.push({ t: tick, kind: "s", slot: +k[1], from: +k[2], to: +k[3], p: [+k[4], +k[5], +k[6]], v: [+k[7], +k[8], +k[9]], hp: +k[10] });
      else out.push({ t: tick, kind: "x", text: s });
    }
    return out;
  }
}
