// Minimal PNG reader and writer for screenshot checks (mt.grab output): 8-bit gray, RGB, RGBA and palette images,
// all five scanline filters, no interlace. No dependencies (node:zlib only).
import zlib from "node:zlib";

const SIG = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);

/** Decode a PNG buffer into {w, h, data} where data is RGBA bytes (w*h*4). */
export function decode(buf) {
  if (buf.length < 33 || !buf.subarray(0, 8).equals(SIG)) throw new Error("not a PNG");
  let off = 8, w = 0, h = 0, depth = 0, ctype = 0, interlace = 0, palette = null, trns = null;
  const idat = [];
  while (off + 8 <= buf.length) {
    const len = buf.readUInt32BE(off), type = buf.toString("latin1", off + 4, off + 8);
    const body = buf.subarray(off + 8, off + 8 + len);
    if (type === "IHDR") { w = body.readUInt32BE(0); h = body.readUInt32BE(4); depth = body[8]; ctype = body[9]; interlace = body[12]; }
    else if (type === "PLTE") palette = Buffer.from(body);
    else if (type === "tRNS") trns = Buffer.from(body);
    else if (type === "IDAT") idat.push(body);
    else if (type === "IEND") break;
    off += 12 + len;
  }
  if (!w || !h) throw new Error("PNG without IHDR");
  if (depth !== 8) throw new Error(`PNG bit depth ${depth} is not supported`);
  if (interlace) throw new Error("interlaced PNG is not supported");
  const ch = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[ctype];
  if (!ch) throw new Error(`PNG colour type ${ctype} is not supported`);
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const stride = w * ch;
  if (raw.length < (stride + 1) * h) throw new Error("PNG data is short");
  const cur = Buffer.alloc(stride), prev = Buffer.alloc(stride);
  const data = Buffer.alloc(w * h * 4);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)], line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let i = 0; i < stride; i++) {
      const a = i >= ch ? cur[i - ch] : 0, b = prev[i], c = i >= ch ? prev[i - ch] : 0;
      let v = line[i];
      if (f === 1) v += a;
      else if (f === 2) v += b;
      else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) { const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c); v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
      else if (f !== 0) throw new Error(`PNG filter ${f}`);
      cur[i] = v & 255;
    }
    for (let x = 0; x < w; x++) {
      const o = (y * w + x) * 4;
      if (ctype === 6) { data[o] = cur[x * 4]; data[o + 1] = cur[x * 4 + 1]; data[o + 2] = cur[x * 4 + 2]; data[o + 3] = cur[x * 4 + 3]; }
      else if (ctype === 2) { data[o] = cur[x * 3]; data[o + 1] = cur[x * 3 + 1]; data[o + 2] = cur[x * 3 + 2]; data[o + 3] = 255; }
      else if (ctype === 0) { data[o] = data[o + 1] = data[o + 2] = cur[x]; data[o + 3] = 255; }
      else if (ctype === 4) { data[o] = data[o + 1] = data[o + 2] = cur[x * 2]; data[o + 3] = cur[x * 2 + 1]; }
      else { const p = cur[x]; data[o] = palette?.[p * 3] ?? 0; data[o + 1] = palette?.[p * 3 + 1] ?? 0; data[o + 2] = palette?.[p * 3 + 2] ?? 0; data[o + 3] = trns?.[p] ?? 255; }
    }
    cur.copy(prev);
  }
  return { w, h, data };
}

let crcTable = null;
function crc32(b) {
  if (!crcTable) { crcTable = new Int32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crcTable[n] = c; } }
  let c = -1;
  for (let i = 0; i < b.length; i++) c = crcTable[(c ^ b[i]) & 255] ^ (c >>> 8);
  return (c ^ -1) >>> 0;
}
const chunk = (type, body) => {
  const out = Buffer.alloc(12 + body.length);
  out.writeUInt32BE(body.length, 0); out.write(type, 4, "latin1"); body.copy(out, 8);
  out.writeUInt32BE(crc32(out.subarray(4, 8 + body.length)), 8 + body.length);
  return out;
};

/** Encode {w, h, data(RGBA)} as an RGBA PNG (filter 0). Used by tests and for small annotated crops. */
export function encode({ w, h, data }) {
  const raw = Buffer.alloc((w * 4 + 1) * h);
  for (let y = 0; y < h; y++) { raw[y * (w * 4 + 1)] = 0; Buffer.from(data.buffer, data.byteOffset + y * w * 4, w * 4).copy(raw, y * (w * 4 + 1) + 1); }
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 6;
  return Buffer.concat([SIG, chunk("IHDR", ihdr), chunk("IDAT", zlib.deflateSync(raw)), chunk("IEND", Buffer.alloc(0))]);
}

/** Blank image filled with one colour, and a pixel setter (for tests). */
export function blank(w, h, [r, g, b, a = 255] = [0, 0, 0]) {
  const data = Buffer.alloc(w * h * 4);
  for (let i = 0; i < w * h; i++) { data[i * 4] = r; data[i * 4 + 1] = g; data[i * 4 + 2] = b; data[i * 4 + 3] = a; }
  return { w, h, data };
}
export function setPixel(img, x, y, [r, g, b, a = 255]) { const o = (y * img.w + x) * 4; img.data[o] = r; img.data[o + 1] = g; img.data[o + 2] = b; img.data[o + 3] = a; }

/** RGB of pixel (x, y) in image pixels. */
export function pixel(img, x, y) {
  x = Math.max(0, Math.min(img.w - 1, Math.round(x))); y = Math.max(0, Math.min(img.h - 1, Math.round(y)));
  const o = (y * img.w + x) * 4;
  return [img.data[o], img.data[o + 1], img.data[o + 2]];
}

/**
 * Pixel at (x, y) given in the coordinates of a 640-wide half-scale screenshot of a 16:9 client (the coordinates the
 * old e2e.ps1 used, for example the grenade button at (515, 299)). Works at any client size: it scales by w / 640.
 * Averages a 3x3 neighbourhood of the scaled position so a one-pixel shift does not flip a class.
 */
export function sample640(img, x, y) {
  const s = img.w / 640, cx = Math.round(x * s), cy = Math.round(y * s);
  let r = 0, g = 0, b = 0, n = 0;
  for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) { const p = pixel(img, cx + dx, cy + dy); r += p[0]; g += p[1]; b += p[2]; n++; }
  return [Math.round(r / n), Math.round(g / n), Math.round(b / n)];
}

/**
 * Pixel classes of the LocalNet lobby (ported from e2e.ps1 PixelClass): yellow = focused button, orange = ready icon,
 * purple = lobby icon (violet, R > G; the results screen is blue, R < G), other.
 */
export function pixelClass([r, g, b]) {
  if (r > 200 && g > 200 && b < 140) return "yellow";
  if (r > 200 && g < 195 && b < 120) return "orange";
  if (b > 120 && r < 170 && r > g) return "purple";
  return "other";
}

/** Mean absolute channel difference (0..255) between two same-size images, sampled on a grid: a cheap "did the screen change". */
export function diff(a, b, step = 8) {
  if (a.w !== b.w || a.h !== b.h) return 255;
  let sum = 0, n = 0;
  for (let y = 0; y < a.h; y += step) for (let x = 0; x < a.w; x += step) {
    const o = (y * a.w + x) * 4;
    sum += Math.abs(a.data[o] - b.data[o]) + Math.abs(a.data[o + 1] - b.data[o + 1]) + Math.abs(a.data[o + 2] - b.data[o + 2]); n += 3;
  }
  return n ? sum / n : 0;
}

/** True when the frame is (nearly) all black: a failed grab or a loading screen. */
export function isBlack(img, step = 16) {
  let max = 0;
  for (let y = 0; y < img.h; y += step) for (let x = 0; x < img.w; x += step) { const [r, g, b] = pixel(img, x, y); max = Math.max(max, r, g, b); }
  return max < 8;
}
