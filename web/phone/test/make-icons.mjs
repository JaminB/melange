// Draws every icon from one drawing, AppIcon in src/juice/Art.tsx (a lit shell in front of a comic explosion on a patch of
// sky, docs/theme.md), with headless Edge. Run once after changing the drawing:
//   node web/phone/test/make-icons.mjs <esbuild.exe>
// Writes: the phone app's icons (public/icon-180/192/512.png, square and edge to edge, the picture inside the middle 80%
// so a rounded or maskable crop never cuts it), the notification badge (public/badge-96.png: the burst as a white shape
// on nothing), and the desktop's mark as res/melange-icon.svg, web/public/app/favicon.svg and res/melange.ico.
import { execFileSync } from "node:child_process";
import { writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { chromium } from "playwright-core";

const esbuild = process.argv[2] ?? "esbuild";
const phone = join(dirname(fileURLToPath(import.meta.url)), "..");
const root = join(phone, "..", "..");
const entry = `
  import { render } from "preact";
  import { AppIcon, burstPath } from "./src/juice/Art";
  window.draw = (what, size) => {
    const host = document.getElementById("icon");
    if (what === "badge") {
      // The burst with the shell cut out of it, white: a status bar badge is a shape, its colours are ignored.
      host.innerHTML = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="' + size + '" height="' + size + '">'
        + '<path fill="#fff" fill-rule="evenodd" d="' + burstPath(32, 32, 30, 20, 11) + 'M40 36a10 10 0 1 0 -0.01 0z"/></svg>';
    } else render(<AppIcon size={size} full={what === "full"} />, host);
    return host.innerHTML;
  };`;
const script = execFileSync(esbuild, ["--bundle", "--jsx=automatic", "--jsx-import-source=preact", "--loader=tsx"],
  { cwd: phone, input: entry, encoding: "utf8" });

const browser = await chromium.launch({ channel: "msedge", headless: true });
const draw = async (what, size, transparent) => {
  const page = await browser.newPage({ viewport: { width: size, height: size } });
  await page.setContent(`<body style="margin:0;overflow:hidden;background:${transparent ? "transparent" : "#35a7ff"}"><div id="icon" style="line-height:0"></div></body>`);
  await page.addScriptTag({ content: script });
  const svg = await page.evaluate(([w, s]) => window.draw(w, s), [what, size]);
  const png = await page.screenshot({ omitBackground: transparent });
  await page.close();
  return { svg, png };
};

for (const size of [180, 192, 512]) writeFileSync(join(phone, "public", `icon-${size}.png`), (await draw("full", size, false)).png);
writeFileSync(join(phone, "public", "badge-96.png"), (await draw("badge", 96, true)).png);

// The desktop: the tile with its outline, as an SVG file (the favicon, and the source of the .ico) and as the .ico's sizes.
const { svg } = await draw("tile", 256, true);
const file = svg.replace(/ class="[^"]*"| aria-hidden="true"| focusable="false"/g, "").replace(/><\/(path|rect|circle|ellipse)>/g, "/>") + "\n";
writeFileSync(join(root, "res", "melange-icon.svg"), file);
writeFileSync(join(root, "web", "public", "app", "favicon.svg"), file);
const sizes = [16, 24, 32, 48, 64, 128, 256];
const pngs = [];
for (const size of sizes) pngs.push((await draw("tile", size, true)).png);
await browser.close();

// An .ico of PNG images (Windows Vista and later, and rc.exe, read them).
const head = Buffer.alloc(6 + 16 * sizes.length);
head.writeUInt16LE(0, 0); head.writeUInt16LE(1, 2); head.writeUInt16LE(sizes.length, 4);
let offset = head.length;
sizes.forEach((size, i) => {
  const e = 6 + 16 * i;
  head.writeUInt8(size >= 256 ? 0 : size, e); head.writeUInt8(size >= 256 ? 0 : size, e + 1);
  head.writeUInt8(0, e + 2); head.writeUInt8(0, e + 3);
  head.writeUInt16LE(1, e + 4); head.writeUInt16LE(32, e + 6);
  head.writeUInt32LE(pngs[i].length, e + 8); head.writeUInt32LE(offset, e + 12);
  offset += pngs[i].length;
});
writeFileSync(join(root, "res", "melange.ico"), Buffer.concat([head, ...pngs]));
console.log("icons written");
