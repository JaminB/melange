// Pairing with the real PC side: the built web app in headless Edge at phone size, the relay in wrangler's local
// runtime and the real Melange.exe --phone (a test-hooks build, see main_phone.cpp).
//   .\web\phone\test.ps1 -Full        (builds both and runs this)
//   node web/phone/test/full-turn.mjs <built app folder> <relay port> <test Melange.exe> [<screenshot folder>]
import { spawn } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { chromium } from "playwright-core";
import { startRelay } from "../../../relay/test/start.mjs";
import { serve } from "./fake-helper.mjs";

const [dist, port, exe, shots = "web/phone/test/out/full"] = process.argv.slice(2);
mkdirSync(shots, { recursive: true });
let failed = 0;
const check = (name, ok, detail = "") => {
  if (!ok) failed++;
  console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function until(what, label, ms = 20_000) {
  const end = Date.now() + ms;
  for (;;) {
    let v;
    try { v = what(); } catch { /* a file being replaced */ }
    if (v) return v;
    if (Date.now() > end) throw new Error(`timed out waiting for ${label}`);
    await sleep(100);
  }
}

// ---------------------------------------------------------------- the PC: a game folder and the helper
const scratch = mkdtempSync(join(tmpdir(), "melange-full-"));
const gameDir = join(scratch, "game"), dataDir = join(scratch, "data");
mkdirSync(join(gameDir, "Melange"), { recursive: true });
mkdirSync(dataDir);
writeFileSync(join(gameDir, "Melange.ini"), "[Oasis]\r\nEnabled=0\r\n");

const relay = await startRelay({ port: Number(port) });
const app = await serve(dist);

const status = () => JSON.parse(readFileSync(join(dataDir, "status.json"), "utf8"));
const request = (cmd) => {
  writeFileSync(join(dataDir, "request.tmp"), JSON.stringify({ cmd }));
  renameSync(join(dataDir, "request.tmp"), join(dataDir, "request.json"));
};
let helper = null;
const startHelper = () => {
  helper = spawn(exe, ["--phone", "--game", gameDir], {
    env: { ...process.env, MELANGE_PHONE_TEST_DIR: dataDir, MELANGE_PHONE_TEST_APP: app.url, MELANGE_PHONE_TEST_RELAY: relay.url },
    stdio: "ignore",
  });
};
const stopHelper = async () => {
  if (!helper || helper.exitCode !== null) return;
  const gone = new Promise((r) => helper.once("exit", r));
  helper.kill();
  await gone;
};

const errors = [];
const watch = (page) => {
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); });
  return page;
};
let browser, page;
const shot = (name) => page.screenshot({ path: join(shots, `${name}.png`), fullPage: true });
const see = (selector, timeout = 20_000) => page.locator(selector).first().waitFor({ state: "visible", timeout });
const tap = (selector) => page.locator(selector).first().tap();

/** The helper's own QR code (status.json) as a still camera picture. */
function qrVideo(rows, file) {
  const w = 640, h = 480, n = rows.length, cell = Math.floor(440 / (n + 8));
  const x0 = Math.floor((w - n * cell) / 2), y0 = Math.floor((h - n * cell) / 2);
  const y = Buffer.alloc(w * h, 235);
  rows.forEach((row, r) => {
    for (let c = 0; c < n; c++)
      if (row[c] === "1") for (let i = 0; i < cell; i++) y.fill(16, (y0 + r * cell + i) * w + x0 + c * cell, (y0 + r * cell + i) * w + x0 + (c + 1) * cell);
  });
  const frame = Buffer.concat([Buffer.from("FRAME\n"), y, Buffer.alloc((w * h) / 2, 128)]);
  writeFileSync(file, Buffer.concat([Buffer.from(`YUV4MPEG2 W${w} H${h} F10:1 Ip A1:1 C420jpeg\n`), ...Array(10).fill(frame)]));
}

const PHONE = {
  viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true, permissions: ["camera"],
  userAgent: "Mozilla/5.0 (iPhone; CPU iPhone OS 17_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Mobile/15E148 Safari/604.1",
};
const standalone = (context, on) => context.addInitScript((v) => Object.defineProperty(navigator, "standalone", { get: () => v }), on);

try {
  request("pair");
  startHelper();
  const first = await until(() => { const s = status(); return s.link && s.online && s; }, "a pairing code");
  check("pc: the helper makes a code and reaches the relay", first.link.startsWith(`${app.url}/#p=1&`) && first.qr.length > 20);
  check("pc: Oasis is switched on in Melange.ini", /Enabled=1/.test(readFileSync(join(gameDir, "Melange.ini"), "utf8")));

  const video = join(scratch, "qr.y4m");
  qrVideo(first.qr, video);
  browser = await chromium.launch({
    channel: "msedge", headless: true,
    args: ["--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream", `--use-file-for-fake-video-capture=${video}`],
  });

  // -------- iPhone: the Camera app opens the link in Safari
  const safari = await browser.newContext(PHONE);
  await standalone(safari, false);
  page = watch(await safari.newPage());
  await page.goto(first.link);
  await see('[data-screen="install"]');
  await sleep(2500);
  await shot("01-iphone-safari");
  check("iphone: the browser asks to install and takes the code out of the address", !page.url().includes("#"));
  check("iphone: the browser leaves the code unused", status().paired === false && status().link === first.link);

  // -------- the installed app starts unpaired and scans the same code
  const installed = await browser.newContext(PHONE);
  await standalone(installed, true);
  page = watch(await installed.newPage());
  await page.goto(app.url);
  await see('[data-screen="connect"]');
  await tap('[data-action="scan"]');
  await until(() => status().paired, "the pairing", 30_000);
  check("iphone: the installed app pairs with the same code", true);
  await see('[data-screen="status"]');
  await shot("02-connected");
  check("pc: the helper sees the phone", await until(() => status().phoneOnline, "the phone online"));

  // -------- the things that go wrong
  await stopHelper();
  await see("text=Waiting for your PC", 40_000);
  startHelper();
  await see('[data-screen="status"]', 60_000);
  check("recovery: the helper restarted, no code needed", status().paired && !status().link);

  // -------- a used code, then forgetting the phone
  const another = await browser.newContext(PHONE);
  await standalone(another, true);
  const main = page;
  page = watch(await another.newPage());
  await page.goto(app.url);
  await tap('[data-action="paste"]');
  await page.fill("#link", first.link);
  await tap('button[type="submit"]');
  await see("text=That code has run out", 40_000);
  check("used code: a second phone is told it has run out", true);
  await another.close();
  page = main;
  // The second phone took the one phone place in the room: the first takes it back.
  if (await page.locator('[data-action="use-here"]').count()) await tap('[data-action="use-here"]');
  await see('[data-screen="status"]', 40_000);
  request("forget");
  await until(() => helper.exitCode !== null, "the helper to leave");
  check("forget: the helper drops the pairing and exits", status().paired === false);
  check("forget: Oasis is put back as it was", /Enabled=0/.test(readFileSync(join(gameDir, "Melange.ini"), "utf8")));
  check("no script or console errors", errors.length === 0, errors.join(" | "));
} catch (e) {
  check("run", false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
  if (page) await shot("fail").catch(() => {});
  try { console.log(readFileSync(join(dataDir, "phone.log"), "utf8")); } catch { /* none */ }
  try { console.log(JSON.stringify(status())); } catch { /* none */ }
}

await browser?.close();
await stopHelper();
app.close();
relay.stop();
try { rmSync(scratch, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch { /* still locked */ }
console.log(failed ? `full turn: ${failed} FAILED` : "full turn: passed");
process.exit(failed ? 1 : 0);
