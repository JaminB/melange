// Pairing in headless Edge at phone size: the real build, the real relay code in wrangler's local runtime and the
// fake helper. Pairing by the in-app scanner uses Edge's fake camera fed with a picture of the QR code.
//   node web/phone/test/e2e.mjs <built app folder> <relay port> [<screenshot folder>]   (via test.ps1 -E2E)
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { chromium } from "playwright-core";
import qrcode from "qrcode-generator";
import { startRelay } from "../../../relay/test/start.mjs";
import { serve, startFakeHelper } from "./fake-helper.mjs";

const [dist, port, shots = "web/phone/test/out/shots"] = process.argv.slice(2);
mkdirSync(shots, { recursive: true });
let failed = 0;
const check = (name, ok, detail = "") => {
  if (!ok) failed++;
  console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`);
};

/** A still 640x480 Y4M video of the QR code, which Edge plays as its camera. */
function qrVideo(text, file) {
  const qr = qrcode(0, "M");
  qr.addData(text);
  qr.make();
  const w = 640, h = 480, n = qr.getModuleCount(), cell = Math.floor(440 / (n + 8));
  const x0 = Math.floor((w - n * cell) / 2), y0 = Math.floor((h - n * cell) / 2);
  const y = Buffer.alloc(w * h, 235);
  for (let r = 0; r < n; r++)
    for (let c = 0; c < n; c++)
      if (qr.isDark(r, c)) for (let i = 0; i < cell; i++) y.fill(16, (y0 + r * cell + i) * w + x0 + c * cell, (y0 + r * cell + i) * w + x0 + (c + 1) * cell);
  const frame = Buffer.concat([Buffer.from("FRAME\n"), y, Buffer.alloc((w * h) / 2, 128)]);
  writeFileSync(file, Buffer.concat([Buffer.from(`YUV4MPEG2 W${w} H${h} F10:1 Ip A1:1 C420jpeg\n`), ...Array(10).fill(frame)]));
}

const PHONE = { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true, permissions: ["camera"] };
const scratch = mkdtempSync(join(tmpdir(), "melange-e2e-"));
const relay = await startRelay({ port: Number(port) });
const app = await serve(dist);
const logs = [];
const helper = await startFakeHelper({ relay: relay.url, appUrl: app.url, log: (m) => logs.push(m) });
const video = join(scratch, "qr.y4m");
qrVideo(helper.link, video);
const browser = await chromium.launch({
  channel: "msedge", headless: true,
  args: ["--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream", `--use-file-for-fake-video-capture=${video}`],
});
const errors = [];
const watch = (page) => {
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); });
  return page;
};
let page;
const shot = (name) => page.screenshot({ path: join(shots, `${name}.png`) });
const see = (selector, timeout = 15000) => page.locator(selector).first().waitFor({ state: "visible", timeout });
const fits = () => page.evaluate(() => document.documentElement.scrollHeight <= innerHeight && document.documentElement.scrollWidth <= innerWidth);

try {
  const context = await browser.newContext(PHONE);
  page = watch(await context.newPage());
  await page.goto(app.url);
  await see('[data-screen="connect"]');
  await shot("01-connect");
  check("connect: the screen fits the phone", await fits());
  await page.click('[data-action="scan"]');
  await see('[data-screen="status"]', 25000);
  check("scan: the camera reads the code and the PC answers", helper.hellos.length >= 1 && !!helper.hellos[0].pair);
  check("sync: the app asks the PC how it is", helper.received.some((m) => m.type === "sync"));
  await shot("02-connected");
  helper.say("Melange isn't installed in your game folder. Open Melange and press Install.");
  await see("text=press Install");
  check("status: the PC's words reach the phone", true);
  helper.say("");

  helper.disconnect();
  await see("text=Waiting for your PC");
  await shot("03-pc-gone");
  await helper.reconnect();
  await see('[data-screen="status"]');
  check("reconnect: the PC leaving and returning needs no action", true);

  await page.reload();
  await see('[data-screen="status"]');
  check("reload: reconnects with no code", helper.hellos.at(-1).pair === undefined);
  check("reload: the address holds no secrets", !(await page.url()).includes("#"));

  const second = watch(await context.newPage());
  await second.goto(app.url);
  await see("text=open in another window");
  await shot("04-replaced");
  check("second window: the first one steps aside", true);
  await second.close();
  await page.locator('[data-action="use-here"]').tap();
  await see('[data-screen="status"]');
  check("second window: 'Use it here' takes it back", true);

  await page.evaluate(() => navigator.serviceWorker.ready.then(() => true));
  const manifest = await page.evaluate(() => fetch("./manifest.webmanifest").then((r) => r.json()));
  check("manifest: standalone with icons", manifest.display === "standalone" && manifest.icons.length === 2);
  const cdp = await context.newCDPSession(page);
  const { installabilityErrors } = await cdp.send("Page.getInstallabilityErrors");
  check("installable", installabilityErrors.filter((e) => e.errorId !== "in-incognito").length === 0, JSON.stringify(installabilityErrors));
  app.close();
  await page.reload();
  await see('[data-screen="status"]');
  check("service worker: the app opens with its web server gone", true);

  // A second phone: opened straight from the link (the camera app), and one with a used code.
  const app2 = await serve(dist);
  const helper2 = await startFakeHelper({ relay: relay.url, appUrl: app2.url });
  const other = await browser.newContext(PHONE);
  page = watch(await other.newPage());
  await page.goto(helper2.link);
  await see('[data-screen="status"]');
  check("link: opening the link connects at once", !(await page.url()).includes("#"));
  const third = await browser.newContext(PHONE);
  page = watch(await third.newPage());
  await page.goto(app2.url);
  await page.locator('[data-action="paste"]').tap();
  await page.fill("#link", "https://example.com/");
  await page.locator('button[type="submit"]').tap();
  await see("text=That is not a Melange code");
  await page.fill("#link", helper2.link);
  await page.locator('button[type="submit"]').tap();
  await see("text=That code has run out");
  await shot("05-used-code");
  check("used code: a plain message and a way to scan again", (await page.locator('[data-screen="connect"] [data-action="scan"]').count()) === 1);
  helper2.stop();
  app2.close();
} catch (e) {
  check("run", false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
  await shot("fail").catch(() => {});
  console.log(logs.join("\n"));
}

check("no script or console errors", errors.length === 0, errors.join(" | "));
await browser.close();
helper.stop();
relay.stop();
rmSync(scratch, { recursive: true, force: true });
console.log(failed ? `e2e: ${failed} FAILED` : "e2e: passed");
process.exit(failed ? 1 : 0);
