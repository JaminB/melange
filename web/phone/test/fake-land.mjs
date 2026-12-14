// A made-up island for the fakes, in the shape of mod.mentat.terrain (melange-plugins plugins/mentat/src/74_terrain.lua):
// one byte per cell, row by row, each row base64 on its own. The ground under each worm is at its height, except under a
// worm named in `covered`, which has a rock shelf well above it.
export function fakeLand({ half, worms, water = 1.5, relief, covered = [], cols = 120 }) {
  const rows = cols, cell = (2 * half) / cols, x0 = -half, z0 = -half;
  const base = Math.floor(water - relief / 2), step = (3 * relief - base) / 254;
  const bytes = new Uint8Array(cols * rows);
  const byte = (y) => Math.max(1, Math.min(255, Math.floor((y - base) / step + 1.5)));
  const smooth = (t) => { const c = Math.max(0, Math.min(1, t)); return c * c * (3 - 2 * c); };
  for (let j = 0; j < rows; j++) {
    for (let i = 0; i < cols; i++) {
      const x = x0 + (i + 0.5) * cell, z = z0 + (j + 0.5) * cell, u = x / half, v = z / half;
      // An island with a ragged coast, a ridge, a knoll and a lake.
      const coast = 0.86 + 0.07 * Math.sin(7 * u + 2) * Math.cos(5 * v) + 0.05 * Math.sin(13 * v + u * 3) - Math.hypot(u, v * 1.08);
      const ridge = Math.exp(-(((u + 0.45 * v - 0.05) / 0.16) ** 2)) * 0.9, knoll = Math.exp(-((u - 0.5) ** 2 + (v + 0.5) ** 2) / 0.03);
      let y = water + relief * smooth(coast / 0.2) * (0.35 + ridge + knoll + 0.12 * Math.sin(9 * u) * Math.sin(8 * v));
      let dry = coast > 0;
      if (Math.hypot(u + 0.12, v - 0.42) < 0.13) y = water - relief * 0.2;
      for (const w of worms) {
        const d = Math.hypot(x - w.x, z - w.z) / half;
        if (d > 0.14) continue;
        const under = covered.includes(w.name);
        y = under ? Math.max(y, w.y + (d < 0.1 ? 110 : 60)) : y + (w.y - y) * smooth((0.14 - d) / 0.08);
        dry = true;
      }
      bytes[j * cols + i] = dry || y < water ? byte(y) : 0;
    }
  }
  const land = { cols, rows, cell, x0, z0, base, step, rev: 1, stamp: new Array(rows).fill(1) };
  land.text = (from, count) => Array.from({ length: count }, (_, k) => Buffer.from(bytes.subarray((from + k) * cols, (from + k + 1) * cols)).toString("base64url")).join("");
  land.heightAt = (x, z) => {
    const v = bytes[Math.floor((z - z0) / cell) * cols + Math.floor((x - x0) / cell)];
    return v ? base + (v - 1) * step : null;
  };
  /** A shell at (x, z): a bowl down into the ground, below the water if deep enough. */
  land.crater = (x, z, r) => {
    const floor = (land.heightAt(x, z) ?? water) - r;
    land.rev++;
    for (let j = 0; j < rows; j++) {
      for (let i = 0; i < cols; i++) {
        const d = Math.hypot(x0 + (i + 0.5) * cell - x, z0 + (j + 0.5) * cell - z) / r;
        const k = j * cols + i;
        if (d >= 1 || !bytes[k]) continue;
        const y = Math.min(base + (bytes[k] - 1) * step, floor + r * d * d);
        const v = byte(y);
        if (v !== bytes[k]) { bytes[k] = v; land.stamp[j] = land.rev; }
      }
    }
  };
  /** The message body for someone who has revision `have` of this map. */
  land.since = (have) => {
    const head = { rev: land.rev, cols, rows, cell, x0, z0, base, step };
    const from = land.stamp.findIndex((s) => s > have);
    if (from < 0) return head;
    let last = from;
    land.stamp.forEach((s, j) => { if (s > have) last = j; });
    return { ...head, from, data: land.text(from, last - from + 1) };
  };
  return land;
}
