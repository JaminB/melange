// A full turn in headless Edge at phone size: the real build, the real relay code in wrangler's local runtime and the
// fake helper. Pairing by the in-app scanner uses Edge's fake camera fed with a picture of the QR code.
//   node web/phone/test/e2e.mjs <built app folder> <relay port> [<screenshot folder>]   (via test.ps1 -E2E)
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { chromium } from "playwright-core";
import qrcode from "qrcode-generator";
import { startRelay } from "../../../relay/test/start.mjs";
import { serve, startFakeHelper } from "./fake-helper.mjs";
import { FINDS } from "./helper-core.mjs";
import { startPushService, vapidValid } from "../../../relay/test/push-service.mjs";
import { newKeys } from "../../../relay/scripts/vapid.mjs";
import { pushStub, setVisible } from "./push-stub.mjs";
import { seatsTests } from "./seats.mjs";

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
const keys = await newKeys(), pushes = await startPushService();
const relay = await startRelay({ port: Number(port), vars: { VAPID_PUBLIC_KEY: keys.publicKey, VAPID_PRIVATE_KEY: keys.privateKey, PUSH_TEST_ORIGIN: pushes.origin } });
const app = await serve(dist);
const logs = [];
const helper = await startFakeHelper({ relay: relay.url, appUrl: app.url, log: (m) => logs.push(m), actMs: 1500 });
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
// Nothing to scroll to while ordering: at 390x844, and with what a real phone's own bars leave of it.
const heights = () => page.evaluate(() => `${document.documentElement.scrollHeight} of ${innerHeight}`);
const fits = () => page.evaluate(() => document.documentElement.scrollHeight <= innerHeight);
const noSideScroll = () => page.evaluate(() => document.documentElement.scrollWidth <= innerWidth);

try {
  const context = await browser.newContext({ ...PHONE, permissions: ["camera", "notifications"] });
  await context.addInitScript(pushStub, pushes.origin);
  page = watch(await context.newPage());
  await page.goto(app.url);
  await see('[data-screen="connect"]');
  await shot("01-connect");
  await page.click('[data-action="scan"]');
  await see('[data-screen="match"]', 25000);
  check("scan: the camera reads the code and the match appears", helper.hellos.length >= 1 && !!helper.hellos[0].pair);
  // The plan: a weapon and the nearest enemy are already picked and saved; the map, chips and target card fit the screen.
  await see('[data-action="to-brain"]');
  await see(".map image.land");
  const map = page.locator(".map-frame > svg");
  check("orders: map shows all five worms", (await page.locator("[data-worm]").count()) === 5);
  check("notify: nothing is asked while the player is ordering", (await page.locator("[data-offer]").count()) === 0);
  check("orders: one clock on the screen", (await page.locator(".clock").count()) === 1);
  check("orders: a weapon with no targets cannot be picked", await page.locator('[data-weapon="holy"]').isDisabled());
  await see('[data-action="to-brain"][data-order="ok"]');
  const targeted = () => page.locator('[data-action="pick-target"]').getAttribute("data-picked");
  check("orders: a weapon and the nearest enemy are picked and saved with no tap", helper.orders.length === 1
    && helper.orders[0].weapon === "bazooka" && helper.orders[0].target === Number(await targeted()), JSON.stringify(helper.orders[0]));
  check("orders: 'Stay put' is not shown as chosen until it is", (await page.locator('[data-action="stay"]').getAttribute("aria-pressed")) !== "true");
  check("juice: nothing of the celebration is in the way while ordering",
    (await page.locator('[data-juice="reveal"], [data-juice="win"], [data-screen="trophies"]').count()) === 0);
  check("art: no character drawings anywhere, the map's worms are tokens",
    (await page.locator(".pip, [data-mood], .fig, .worm .eye, .worm .tail").count()) === 0 && (await page.locator(".worm .token").count()) === 5);
  check("map: every token points the way it faces, and only the worm whose turn it is is marked",
    (await page.locator(".worm .pointer").count()) === 5 && (await page.locator(".worm .active-mark").count()) === 1
    && (await page.locator(".worm.active .active-arrow").count()) === 1);
  check("juice: the header's announcer is a sign with a megaphone, and nothing of ours covers the order's controls",
    await page.evaluate(() => {
      const on = (s) => { const b = document.querySelector(s)?.getBoundingClientRect(); return !!b && !!document.elementFromPoint(b.x + b.width / 2, b.y + b.height / 2)?.closest(s); };
      return on('[data-action="to-brain"]') && on('[data-action="pick-target"]') && on('[data-step="shoot"]') && on(".map-frame > svg")
        && !document.querySelector(".dock .pip") && !!document.querySelector('.dock [data-action="trophies"] .icon');
    }));
  await shot("02a-plan");
  await page.locator('[data-weapon="shotgun"]').tap();
  check("orders: a chip picks the weapon", (await page.locator('[data-weapon="shotgun"]').getAttribute("aria-pressed")) === "true");
  const shotIs = () => page.locator("[data-shot]").getAttribute("data-shot");
  check("orders: the shot picked for you is one from here", (await targeted()) === "4" && (await shotIs()) === "clear", await targeted());
  await page.locator('[data-worm="5"] circle.body').tap();
  check("orders: an enemy with no shot from here can be ordered, and it says to walk",
    (await shotIs()) === "walk" && /walk closer/.test(await page.locator("[data-shot]").innerText()));
  check("layout: the walking note fits", await fits(), await heights());
  await shot("02a-walk-needed");
  // A PC that finds shots by itself: the list says what each weapon can do, and the words what will happen.
  const plain = helper.options, chips = () => page.locator(".chips [data-weapon]").evaluateAll((all) => all.map((b) => b.dataset.weapon));
  const says = () => page.locator("[data-shot]").innerText();
  helper.options = FINDS;
  helper.sendOptions();
  await page.locator('[data-weapon="axe"]').waitFor();
  check("finds: clear shots come first, then the walks, then what can hit nobody", (await chips()).join() === "bazooka,shotgun,bat,holy,axe", (await chips()).join());
  check("finds: what can hit nobody is grey and says why", await page.locator('[data-weapon="axe"]').isDisabled()
    && /can't reach/.test(await page.locator('[data-weapon="axe"]').innerText()) && (await page.locator('[data-weapon="bat"] .far').innerText()).trim() === "walk");
  await page.locator('[data-weapon="holy"]').tap();
  check("finds: a walk is said, and not as a skip", (await shotIs()) === "walk" && /Walks closer first/.test(await says()), await says());
  await page.locator('[data-weapon="bat"]').tap();
  check("finds: the target is one it can get to, and the level it takes is said", (await targeted()) === "4" && /level 3 or better/.test(await says()), await says());
  check("layout: the longest note fits", await fits(), await heights());
  await shot("02a-finds");
  await page.locator('[data-worm="5"] circle.body').tap();
  check("finds: an enemy it cannot get to: what the worm will do is said", (await shotIs()) === "none" && /another weapon/.test(await says()), await says());
  await page.locator(".map-frame > svg").tap({ position: { x: 120, y: 110 } });
  check("finds: with a stop placed nothing is kept back", !(await page.locator('[data-weapon="axe"]').isDisabled()));
  await page.locator('[data-action="stay"]').tap();
  helper.options = plain;
  helper.sendOptions();
  await page.locator('[data-weapon="axe"]').waitFor({ state: "detached" });
  await page.locator('[data-weapon="bazooka"]').tap();
  const before5 = await targeted();
  const dot = await page.locator('[data-worm="5"] circle.body').boundingBox();
  await page.touchscreen.tap(dot.x + dot.width / 2, dot.y - dot.height * 1.5);
  check("orders: a tap above a worm is a tap on the map, not a target", (await targeted()) === before5);
  await page.locator('[data-worm="5"] circle.body').tap();
  check("orders: tapping an enemy on the map targets it", (await targeted()) === "5");
  check("orders: at most three names on the map, the rest show their health",
    (await page.locator(".map .worm text").count()) <= 3 && (await page.locator(".map .worm .hp").count()) >= 2);
  check("orders: and the target is named", (await page.locator('[data-worm="5"] text').count()) === 1);
  check("layout: no sideways scrolling", await noSideScroll());
  check("layout: the whole order fits the screen", await fits(), await heights());
  // A PC that says how far each level walks and how big a weapon's one blast is: faint rings round the worm, a circle round
  // the target, and who else it could catch, ours marked. Without them (the plain options) nothing of it is drawn.
  check("rings: none from a PC that does not say", (await page.locator(".map .reach, .map .blast").count()) === 0);
  helper.options = { ...plain, reach: [15, 25, 35, 45, 55, 65], weapons: plain.weapons.map((w) => (w.id === "bazooka" ? { ...w, blast: 46 } : w)) };
  helper.sendOptions();
  await page.locator(".map .reach").waitFor();
  await page.locator('[data-worm="4"] circle.body').tap();
  await page.locator(".map .blast").waitFor();
  check("rings: the walk at levels 1, 3 and 6 round the worm, said to be at best",
    (await page.locator(".map .reach").getAttribute("data-rings")) === "1 3 6" && /at best/.test(await page.locator(".map-chips .rings").innerText()));
  check("rings: the bazooka's blast round its target, and who else it could catch",
    (await page.locator(".map .blast").getAttribute("data-blast")) === "46" && (await page.locator(".map .blast").getAttribute("data-caught")) === "5 2*"
    && (await page.locator('[data-worm="2"] [data-caught-own]').count()) === 1, await page.locator(".map .blast").getAttribute("data-caught"));
  check("rings: the target card names them, ours marked", /could also catch Feyd and Stilgar \(ours!\)/.test(await page.locator("[data-caught-line]").innerText()),
    await page.locator("[data-caught-line]").innerText());
  check("layout: the rings and the blast line fit", await fits(), await heights());
  const ringTags = await page.evaluate(() => {
    const boxes = (q) => [...document.querySelectorAll(q)].map((e) => e.getBoundingClientRect());
    const labels = boxes(".map [data-ring-label]"), names = boxes(".map .worm text");
    const apart = (a, b) => a.right <= b.left || b.right <= a.left || a.bottom <= b.top || b.bottom <= a.top;
    return { labels: labels.length, names: names.length, clear: labels.every((a) => names.every((b) => apart(a, b))) };
  });
  check("rings: a ring's label never covers a worm's name", ringTags.clear && ringTags.labels >= 1 && ringTags.names >= 1, JSON.stringify(ringTags));
  await shot("02a-rings");
  await page.locator('[data-weapon="shotgun"]').tap();
  check("rings: a weapon without one blast has no circle", (await page.locator(".map .blast, [data-caught-line]").count()) === 0 && (await page.locator(".map .reach").count()) === 1);
  helper.options = plain;
  helper.sendOptions();
  await page.locator(".map .reach").waitFor({ state: "detached" });
  await page.locator('[data-weapon="bazooka"]').tap();
  await page.locator('[data-worm="5"] circle.body').tap();
  const land = await page.evaluate(() => {
    const f = document.querySelector(".map-frame").getBoundingClientRect(), i = document.querySelector(".map image.land").getBoundingClientRect();
    return Math.min(i.width, f.width) / f.width;
  });
  check("map: the land fills most of the map's width", land >= 0.6, land.toFixed(2));
  // Three stops, one of them a crate, is the most: the order screen still fits, with and without a shot.
  helper.things([{ id: 7, kind: "crate", pos: [10, 6, 10] }, { id: 8, kind: "mine", pos: [-20, 6, 0] }]);
  await see('[data-thing="crate"]');
  const mine = await page.evaluate(() => {
    const body = document.querySelector('[data-thing="mine"] .mine-body'), fuse = document.querySelector('[data-thing="mine"] .fuse');
    return body && fuse ? [getComputedStyle(body).fill, getComputedStyle(fuse).stroke] : null;
  });
  check("map: a mine is a grey disc with an orange fuse", !!mine && mine[0] === "rgb(107, 107, 120)" && mine[1] === "rgb(255, 122, 26)", JSON.stringify(mine));
  await page.locator('[data-thing="crate"]').tap({ force: true });
  await map.tap({ position: { x: 110, y: 90 } });
  const marks = () => page.locator(".map [data-stop]").count();
  await map.tap({ position: { x: 150, y: 200 } });
  check("stops: a crate and two places make three", (await marks()) === 3, String(await marks()));
  await map.tap({ position: { x: 90, y: 160 } });
  check("stops: there is no fourth, and that is said", (await marks()) === 3 && /3 stops at most/.test(await page.locator('[data-hint="stops"]').innerText()));
  await page.setViewportSize({ width: 390, height: 763 });
  check("layout: three stops fit too", await fits(), await heights());
  await shot("02b-stops");
  await page.locator('[data-mode="move"]').tap();
  check("move only: chosen explicitly, no weapon is chosen and it says it will not shoot",
    (await page.locator('[data-weapon][aria-pressed="true"]').count()) === 0 && /will not shoot/.test(await page.locator('[data-hint="stops"]').innerText())
    && (await fits()), await heights());
  await shot("02c-move-only");
  await page.locator('[data-weapon="bazooka"]').tap();
  await page.setViewportSize(PHONE.viewport);
  await page.locator('[data-action="stay"]').tap();
  check("stops: cleared", (await marks()) === 0);
  check("stops: 'Stay put' now shows as chosen", (await page.locator('[data-action="stay"]').getAttribute("aria-pressed")) === "true");
  helper.things([]);
  await map.tap({ position: { x: 150, y: 140 } });
  await page.setViewportSize({ width: 390, height: 763 });   // what a phone's own bars leave of 844
  check("layout: and with the phone's own bars taken off", await fits(), await heights());
  await page.setViewportSize(PHONE.viewport);
  // "Then hide here": one tap on the button and one on the map. A flag marks the place, and the order carries it.
  const hint = () => page.locator('[data-hint="stops"]').innerText();
  await page.locator('[data-action="hide"]').tap();
  check("hide: the next tap is the hiding place, and that is said", /hides after its shot/.test(await hint()), await hint());
  await map.tap({ position: { x: 120, y: 110 } });
  await see(".map [data-hide]");
  check("hide: a flag on the map, the stop stays, and the plan says it", (await marks()) === 1 && /runs for the flag/.test(await hint())
    && (await page.locator('[data-action="hide"]').innerText()) === "No hiding" && (await page.locator('[data-action="hide"]').getAttribute("aria-pressed")) === null
    && (await fits()), await hint());
  await shot("02-orders");
  await page.locator(".map").screenshot({ path: join(shots, "map-before-crater.png") });
  await see('[data-action="to-brain"][data-order="ok"]');
  const o = helper.orders.at(-1);
  const to = o?.stops?.[0];
  check("orders: the PC gets the chosen stops, weapon and target as they change",
    o && o.turn === "1:1" && o.weapon === "bazooka" && o.target === 5 && o.stops?.length === 1 && to.every(Number.isFinite), JSON.stringify(o));
  check("orders: the stop is on the ground", Math.abs(helper.land.heightAt(to[0], to[2]) - to[1]) < 0.01 && to[1] >= 1.5, JSON.stringify(to));
  check("hide: the PC gets the hiding place, on the ground", o?.hide?.length === 3 && Math.abs(helper.land.heightAt(o.hide[0], o.hide[2]) - o.hide[1]) < 0.01
    && Math.hypot(o.hide[0] - to[0], o.hide[2] - to[2]) > 1, JSON.stringify(o?.hide));
  const picture = () => page.locator(".map image.land").getAttribute("href");
  const whole = await picture();
  helper.crater(12, 4, 14);
  await page.waitForFunction((old) => document.querySelector(".map image.land")?.getAttribute("href") !== old, whole);
  check("map: a crater redraws the land", true);
  await page.locator(".map").screenshot({ path: join(shots, "map-after-crater.png") });
  const stopAt = () => page.locator(".map .dest").getAttribute("cx");
  const before = await stopAt();
  await map.tap({ position: { x: 4, y: 4 } });
  await see("text=That is water");
  check("map: a tap on open water moves nothing", (await stopAt()) === before);
  await page.waitForTimeout(3300);
  check("map: the water note goes by itself", (await page.locator("text=That is water").count()) === 0);
  // A walking worm glides: seen part of the way there, and it ends at the newest position, not past it.
  const chani = () => page.evaluate(() => new DOMMatrix(getComputedStyle(document.querySelector('.map [data-worm="1"]')).transform).m41);
  const start = await chani();
  helper.moveWorm(1, start + 20, 30);
  const seen = await page.evaluate(() => new Promise((done) => {
    const xs = [], g = document.querySelector('.map [data-worm="1"]'), t0 = performance.now();
    const step = () => {
      xs.push(new DOMMatrix(getComputedStyle(g).transform).m41);
      if (performance.now() - t0 < 1000) requestAnimationFrame(step);
      else done(xs);
    };
    step();
  }));
  check("map: a worm glides to where it now is", seen.some((x) => x > start + 1 && x < start + 19) && seen.every((x) => x <= start + 20.01)
    && Math.abs(seen.at(-1) - (start + 20)) < 0.01, `${start} -> ${seen.at(-1)}`);
  helper.moveWorm(1, start, 30);
  await page.locator('[data-action="to-brain"]').tap();

  // The brain bit.
  await see('[data-screen="puzzle"]');
  check("puzzle: the stakes say what was saved", /Plan saved: 1 stop, Bazooka at Feyd/.test(await page.locator('[data-hint="stakes"]').innerText()),
    await page.locator('[data-hint="stakes"]').innerText());
  check("puzzle: one clock, in the banner", (await page.locator(".clock").count()) === 1);
  await page.locator('[data-square="e2"]').tap();
  check("puzzle: only legal moves are offered", (await page.locator(".board .dot").count()) === 2);
  await page.locator('[data-square="e4"]').tap();
  check("puzzle: the move is said in words", (await page.locator(".move-words").innerText()).includes("Pawn e2 to e4"));
  check("layout: the brain bit fits the screen", await fits(), await heights());
  await shot("03-puzzle");
  check("juice: no level is shown before the answer", (await page.locator('[data-juice="reveal"], [data-graded]').count()) === 0);
  await page.locator('[data-action="play"]').tap();
  await see('[data-juice="reveal"]');
  check("juice: nothing of the celebration takes a touch", await page.evaluate(() =>
    [0.2, 0.5, 0.8].every((y) => !document.elementFromPoint(innerWidth / 2, innerHeight * y)?.closest(".reveal, .pops, canvas.fx"))));
  await see('[data-juice="reveal"][data-level="6"]');
  await page.waitForTimeout(900);
  await shot("juice-god-reveal");
  check("reveal: the level by its name, and what it means for this plan",
    /Legend/.test(await page.locator('[data-juice="reveal"] .said').innerText()) && /Bazooka at Feyd/.test(await page.locator('[data-juice="reveal"] .said').innerText()));
  check("puzzle: the move went to the PC", helper.answers[0]?.uci === "e2e4");
  await see('[data-screen="result"]', 20000);
  await page.locator('[data-juice="reveal"]').waitFor({ state: "detached", timeout: 15000 });
  check("postcard: whose turn, the level in words and the weapon, and level 6 is 'Expert' as on the PC",
    /Paul's turn/.test(await page.locator('[data-screen="result"] h2').innerText())
    && /Level 6 · Legend \(Expert\)/.test(await page.locator('[data-screen="result"] .sub').innerText()), await page.locator('[data-screen="result"]').innerText());
  check("postcard: the best move, said in words", /^Best was Pawn to e4\. You found it!$/.test(await page.locator('[data-result="best"]').innerText()), await page.locator('[data-screen="result"]').innerText());
  check("postcard: the stop is ticked", (await page.locator('[data-result="stops"]').count()) === 1);
  check("postcard: and it hid where it was told", /hid where you said/.test(await page.locator('[data-result="hide"]').innerText()));
  check("between: no clock when there is nothing to order", (await page.locator(".clock").count()) === 0);
  await shot("04-result");

  helper.nextTurn();
  await see('[data-banner="other"]');
  await see('[data-card="turn-order"]');
  check("video: a PC that sends none is not spoken of on another team's turn", (await page.locator("[data-video-note]").count()) === 0);
  await see('[data-offer="notify"]');
  await see('[data-action="plan-ahead"]');
  await shot("10-notify-offer");
  // "Call it": three calls while another team plays; the first shell in the air locks the choice.
  await see('[data-card="call-it"]');
  check("call it: Hit, Miss and Own goal", (await page.locator('[data-card="call-it"] [data-call]').allInnerTexts()).map((t) => t.split("\n")[0]).join() === "Hit,Miss,Own goal");
  await page.locator('[data-call="miss"]').tap();
  await page.locator('[data-call="hit"]').tap();
  check("call it: the call can be changed before the shot", (await page.locator('[data-call="hit"]').getAttribute("aria-pressed")) === "true"
    && (await page.locator('[data-call="miss"]').getAttribute("aria-pressed")) === "false");
  await shot("call-it-open");
  helper.things([{ id: 77, kind: "shot", pos: [-3, 5, 2] }]);
  await see('[data-card="call-it"][data-locked]');
  check("call it: locked when the first shell appears", (await page.locator('[data-call="miss"]').isDisabled()) && (await page.locator('[data-call="hit"]').getAttribute("aria-pressed")) === "true");
  await shot("call-it-locked");
  helper.things([]);
  check("notify: nothing is subscribed before the player says yes", pushes.got.length === 0);
  await page.locator('[data-action="notify-yes"]').tap();
  await page.locator("[data-offer]").waitFor({ state: "detached" });
  await page.waitForTimeout(500);
  helper.notify();
  await page.waitForTimeout(700);
  check("notify: nothing is pushed to an app that is on the screen", pushes.got.length === 0);
  await setVisible(page, false);
  await page.waitForTimeout(300);
  helper.notify();
  for (let i = 0; i < 50 && !pushes.got.length; i++) await page.waitForTimeout(100);
  const [sent] = pushes.got;
  check("notify: a phone that is not looking gets an empty, signed push",
    !!sent && sent.path === "/send/phone" && sent.size === 0 && vapidValid(sent.headers.authorization, keys.publicKey, pushes.origin));
  // While the phone is away the world goes on: coming back says in words what changed (and replays nothing).
  await page.waitForTimeout(2300);
  helper.hurt(5, 30);
  await page.waitForTimeout(300);
  await setVisible(page, true);
  await see('[data-card="away"]', 8000);
  check("away: coming back says in words what was missed", /While you were away: Harkonnen lost 15\./.test(await page.locator('[data-card="away"]').innerText()),
    await page.locator('[data-card="away"]').innerText());
  await shot("away-words");
  await page.locator('[data-action="close-away"]').tap();
  await page.waitForTimeout(1700);   // just after a turn moves on, lost hp still counts for the turn before
  helper.hurt(1, 40);
  await see('[data-juice="line"][data-kind="ouch"]');
  check("juice: bad news is said on the announcer's sign, with its megaphone",
    (await page.locator('.sign.bad [data-juice="line"]').count()) === 1 && (await page.locator(".sign .sign-icon .horn").count()) === 1);
  await see('[data-feed="hit"]');
  check("feed: three lines at most", (await page.locator("[data-feed]").count()) <= 3);
  await page.waitForTimeout(250);
  await shot("juice-ouch");
  // The last turns can be watched again, on the map, at double speed.
  await see('[data-card="replay"] [data-action="replay"]');
  await shot("replay-offer");
  await page.locator('[data-action="replay"]').tap();
  await see('[data-card="replay"][data-replaying="on"]');
  check("replay: plays on the map with no worm drawings", (await page.locator('[data-card="replay"] .worm .token').count()) === 5
    && (await page.locator('[data-card="replay"] .pip, [data-card="replay"] .fig').count()) === 0);
  await page.waitForTimeout(500);
  await shot("replay-playing");
  await page.locator('[data-action="close-replay"]').tap();
  await see('[data-card="replay"] [data-action="replay"]');
  // Planning the next turn while another team plays: sent for "next" only once opened.
  const sentBefore = helper.orders.length;
  await page.locator('[data-action="plan-ahead"]').tap();
  await see('[data-action="plan-done"][data-order="ok"]');
  check("plan ahead: saved for the next turn", helper.orders.length === sentBefore + 1 && helper.orders.at(-1).turn === "next", JSON.stringify(helper.orders.at(-1)));
  await page.locator('[data-action="plan-done"]').tap();

  // -------- Table talk (protocol section 11): a friend at the table, between turns
  check("talk: nothing of it without a friend at the table", (await page.locator('[data-card="table-talk"]').count()) === 0);
  helper.chatFrom(7, "Ben", { k: "line", l: "rude" });
  await see('[data-card="table-talk"]');
  check("talk: a friend's line, in the app's own words, with their name", /Ben:\s*Rude!/.test(await page.locator('[data-talk-item="Ben"]').first().innerText()));
  helper.chatFrom(7, "Ben", { k: "text", x: '<img src=x onerror="window.pwned=1"><a href="https://example.com">x</a>' });
  await page.locator('[data-talk-item="Ben"]').nth(1).waitFor();
  const talkCard = page.locator('[data-card="table-talk"]');
  check("talk: received text is plain text, never markup",
    (await talkCard.locator("img, a").count()) === 0 && (await page.evaluate(() => !window.pwned)) && /<img src=x/.test(await talkCard.innerText()));
  check("talk: every tap target is at least 44 px", (await talkCard.locator("button").evaluateAll((bs) => bs.every((b) => b.getBoundingClientRect().height >= 44))));
  await talkCard.locator("[data-line]").first().tap();
  await see('[data-talk-item="you"]');
  check("talk: a quick line goes to the PC by its id", helper.received.some((m) => m.type === "chat.send" && m.k === "line" && /^[a-z0-9-]+$/.test(m.l)));
  await talkCard.locator('[data-action="talk-write"]').tap();
  await talkCard.locator(".talk-write input").fill("half a thought");
  await shot("talk-between");

  helper.nextTurn();
  await see('.banner.yours[data-phase="ordering"]');
  await see('[data-juice="line"][data-kind="turn"]');
  await page.waitForTimeout(500);
  await shot("juice-your-turn");

  // While ordering: not on the screen, nothing moves, only a count on the banner.
  check("talk: not in the page while ordering", (await page.locator('[data-card="table-talk"], .talk-write').count()) === 0);
  const layout = () => page.locator('[data-screen="match"] > *').evaluateAll((els) => els.map((e) => {
    const r = e.getBoundingClientRect();
    return [e.className, Math.round(r.x), Math.round(r.y), Math.round(r.width), Math.round(r.height)].join(" ");
  }).join("|"));
  await page.waitForTimeout(700);   // the banner's 0.9 s settling animation is over
  const talkBefore = await layout();
  helper.chatFrom(7, "Ben", { k: "line", l: "good-luck" });
  helper.chatFrom(7, "Ben", { k: "text", x: "no pressure" });
  await see('[data-talk-count="2"]');
  await page.waitForTimeout(300);
  check("talk: arrivals while ordering move and cover nothing", talkBefore === (await layout()), `${talkBefore}\n${await layout()}`);
  check("talk: still not in the page", (await page.locator('[data-card="table-talk"]').count()) === 0);
  await see('[data-step="brain"] .badge');
  await page.locator('[data-step="brain"]').tap();
  await page.locator('[data-square="e7"]').tap();
  await page.locator('[data-square="e8"]').tap();
  check("promotion: four choices, nothing sent until one is picked",
    (await page.locator("[data-promote]").count()) === 4 && (await page.locator('[data-action="play"]').isDisabled()));
  await page.locator('[data-promote="n"]').tap();
  await shot("05-promotion");
  helper.level = 1;
  helper.came = { fired: true, weapon: "bazooka", target: 4, arrived: false, stops: undefined, closer: true, asked: { weapon: "shotgun", target: 5 }, why: "reach", reason: "fallback_shot" };
  await page.locator('[data-action="play"]').tap();
  await see('[data-juice="reveal"][data-level="1"]');
  check("promotion: the PC gets the chosen piece", helper.answers[1]?.uci === "e7e8n", helper.answers[1]?.uci);
  await page.waitForTimeout(900);
  await shot("juice-trombone");
  await see('[data-screen="result"]', 20000);
  const came = (await page.locator(".ticks").innerText()).replace(/\s+/g, " ");
  check("result: what was used instead, why, and the walk for it are said",
    /The Shotgun couldn't reach Feyd, so your worm used the Bazooka on Rabban\./.test(came) && /It walked closer to get the shot/.test(came) && !/got where/.test(came), came);
  helper.came = null;
  await see('[data-card="table-talk"]');
  check("talk: after the turn the waiting lines show and the count goes", (await page.locator("[data-talk-count]").count()) === 0
    && /no pressure/.test(await page.locator('[data-card="table-talk"]').innerText()));
  check("talk: the half-typed line is still there", (await page.locator(".talk-write input").inputValue()) === "half a thought");
  // A fresh turn of our own: 12 s after a result with no next turn the app closes it (the last turn of a match), and
  // on a busy machine the screenshots below can take that long.
  helper.nextTurn();
  await see('[data-banner="other"]');
  await page.waitForTimeout(2600);   // the last turn's own award is due by now: 1.5 s, on a 500 ms tick

  helper.nextTurn();
  await see('.banner.yours[data-phase="ordering"]');
  await page.locator('[data-juice="reveal"]').waitFor({ state: "detached" });
  // The sign says one line at a time, 2.5 s each, and drops a line not started within 6 s. The last turn's award, its
  // trophies and "your turn" can still be waiting here, and on a busy machine the hit would wait behind them until it was
  // dropped. The sign empties only once nothing is waiting: from then on the hit is said at once.
  await page.locator('[data-juice="line"]').waitFor({ state: "detached", timeout: 30000 });
  helper.hurt(4, 45);
  await see('[data-juice="line"][data-kind="hit"]');
  await page.waitForTimeout(150);
  await shot("juice-hit");
  helper.hurt(5, 0);
  await see('[data-juice="line"][data-kind="combo"]');
  await page.waitForTimeout(350);
  await shot("juice-kill-combo");
  helper.hurt(0, 80);
  await see('[data-juice="line"][data-kind="self"]');
  await shot("juice-own-goal");
  helper.nextTurn();
  await see('[data-juice="line"][data-kind="award"]');
  await page.waitForTimeout(600);
  await shot("juice-award");
  check("juice: the award fits the turn", /Crowd Pleaser/.test(await page.locator('[data-juice="line"][data-kind="award"]').innerText()));
  await page.locator('[data-action="trophies"]').tap();
  await see('[data-screen="trophies"]');
  await shot("juice-trophies");
  check("trophies: earned ones are on the shelf", (await page.locator('[data-trophy="first-kill"], [data-trophy="double"], [data-trophy="god"]').count()) === 3);
  await page.locator('[data-action="close-trophies"]').tap();
  await page.locator('[data-action="mute"]').tap();

  helper.disconnect();
  await see("text=Waiting for your PC");
  await shot("06-pc-gone");
  check("juice: nothing is said while the PC is away", (await page.locator('[data-juice="line"]').count()) === 0);
  await helper.reconnect();
  await see('[data-screen="match"]');
  check("reconnect: the PC leaving and returning needs no action", true);

  await page.reload();
  await see('[data-screen="match"]');
  check("juice: mute and the shelf are remembered", (await page.locator('[data-action="mute"]').getAttribute("aria-pressed")) === "true"
    && (await page.evaluate(() => JSON.parse(localStorage.getItem("melange.trophies")).kills)) === 1);
  check("juice: a reload replays no celebration", (await page.locator('[data-juice="reveal"], [data-juice="win"]').count()) === 0);
  check("reload: reconnects with no code", helper.hellos.at(-1).pair === undefined);
  check("reload: the address holds no secrets", !(await page.url()).includes("#"));

  // The step of the turn: kept while the PC only finds the game again (closed, then the menu for a moment), but not into
  // another match, whose turns can have the same keys after a restart of the game.
  helper.nextTurn();
  await see('.banner.yours[data-phase="ordering"]');
  check("video: a PC that sends none is never spoken of", (await page.locator("[data-video-note]").count()) === 0);
  await page.locator('[data-step="brain"]').tap();
  await see('[data-screen="puzzle"]');
  const gone = async (ms) => {
    helper.setGame("closed");
    await page.locator('[data-screen="match"]').waitFor({ state: "detached" });
    helper.setGame("menu");
    await page.waitForTimeout(ms);
    helper.setGame("match");
    helper.sync();
    await see('[data-step="brain"] .badge');
  };
  await gone(300);
  check("steps: kept when the PC loses the game for a moment", (await page.locator('[data-screen="puzzle"]').count()) === 1);
  await gone(3600);
  check("steps: another match's turn of the same name starts at the first step",
    (await page.locator('[data-step="walk"][aria-current="step"]').count()) === 1 && (await page.locator('[data-screen="puzzle"]').count()) === 0);
  helper.setGame("menu");
  await see('[data-screen="status"]');
  await see("text=The game is at its menu");
  check("clubhouse: hello by team name", /Hi, Fremen!/.test(await page.locator('[data-screen="status"] h1').innerText()));
  await shot("07-clubhouse");
  // Warm up: a practice puzzle from the clubhouse, graded with the best move, no match needed.
  await page.locator('[data-action="warm-up"]').tap();
  await see('[data-screen="warmup"] [data-screen="puzzle"]');
  check("warm-up: a board with nothing at stake", /nothing is at stake/.test(await page.locator('[data-hint="stakes"]').innerText()));
  check("warm-up: no streak, goal or count anywhere", !/streak|daily|goal|\bday\b/i.test(await page.locator('[data-screen="warmup"]').innerText()));
  await page.locator('[data-square="d2"]').tap();
  await page.locator('[data-square="d3"]').tap();
  await page.locator('[data-action="play"]').tap();
  await see('[data-screen="warmup"] [data-graded="3"]');
  check("warm-up: the PC got the move", helper.warmAnswers.at(-1)?.uci === "d2d3");
  check("warm-up: the best move, a second arrow in its own colour", (await page.locator('[data-screen="warmup"] .arrow').count()) === 2
    && (await page.locator('[data-screen="warmup"] .arrow.best').count()) === 1);
  check("warm-up: the best move in words", /Best was Pawn to e4\. You gave up 12 points\./.test(await page.locator('[data-best-line]').innerText()));
  await shot("07-warm-up");
  await page.locator('[data-action="warm-another"]').tap();
  await see('[data-screen="warmup"] [data-action="play"]');
  check("warm-up: Another gives a fresh board", (await page.locator('[data-screen="warmup"] [data-graded]').count()) === 0 && helper.warmups.length === 2);
  await page.locator('[data-action="warm-done"]').tap();
  check("warm-up: Done closes it", (await page.locator('[data-screen="warmup"]').count()) === 0);
  helper.setGame("match", false);
  await see("text=No phone team in this match");
  await shot("07-no-phone-team");
  helper.setGame("match", true);
  helper.sync();
  const second = watch(await context.newPage());
  await second.goto(app.url);
  await see("text=open in another window");
  await shot("08-replaced");
  check("second window: the first one steps aside", true);
  await second.close();
  await page.locator('[data-action="use-here"]').tap();
  await see('[data-screen="match"]');
  check("second window: 'Use it here' takes it back", true);

  // The match report card: a side wiped out opens it after the fanfare, with a picture drawn from the map only.
  helper.nextTurn();
  await see('[data-banner="other"]');
  helper.hurt(4, 0);
  await see('[data-juice="win"]');
  await see('[data-screen="report"]', 15000);
  const reportPic = decodeURIComponent((await page.locator('[data-report-picture]').getAttribute("src")).split(",").slice(1).join(","));
  check("report: the picture is the map and props, never a video still",
    /^<svg /.test(reportPic) && !/<video|<canvas|<foreignObject|data:image\/jpeg/.test(reportPic) && /MATCH REPORT/.test(reportPic) && /Victory!/.test(reportPic), reportPic.slice(0, 120));
  check("report: friends get 'Again?', and the numbers are in words, once: in the picture and not again under it",
    (await page.locator('[data-action="again"]').count()) === 1 && /Chess level/.test(reportPic)
    && !/Chess level/.test(await page.locator('[data-screen="report"]').innerText()) && /Chess level/.test(await page.locator('[data-report-picture]').getAttribute("alt")));
  const pic = await page.locator('[data-report-picture]').evaluate((e) => [e.naturalWidth, e.naturalHeight]);
  const tall = Number(/^<svg [^>]*height="(\d+)"/.exec(reportPic)?.[1]);
  check("report: the picture is as tall as its content", pic[0] === 1080 && pic[1] === tall && tall < 1440, `${pic} ${tall}`);
  await page.waitForTimeout(700);
  await shot("report-card");
  await page.evaluate(() => { navigator.canShare = () => false; });   // a desktop browser has no share sheet for files
  const download = page.waitForEvent("download", { timeout: 10000 });
  await page.locator('[data-action="share-report"]').tap();
  const saved = await download.catch(() => null);
  check("report: with no share sheet the picture is saved as a PNG", !!saved && saved.suggestedFilename() === "match-report.png");
  await page.locator('[data-action="close-report"]').tap();
  await page.locator('[data-screen="report"]').waitFor({ state: "detached" });
  // "Again?" from the clubhouse: the card closes and the friends list opens there and then.
  helper.setGame("menu");
  await see('[data-screen="status"][data-friends-open="no"]');
  await page.locator('[data-action="open-report"]').tap();
  await see('[data-screen="report"]');
  await page.locator('[data-action="again"]').tap();
  await page.locator('[data-screen="report"]').waitFor({ state: "detached" });
  check("report: 'Again?' opens the friends list on a clubhouse already showing",
    (await page.locator('[data-screen="status"][data-friends-open="yes"]').count()) === 1);
  await page.evaluate(() => sessionStorage.removeItem("melange.friends-open"));
  helper.setGame("match", true);
  helper.sync();
  await see('[data-screen="match"]');

  await page.evaluate(() => navigator.serviceWorker.ready.then(() => true));
  const manifest = await page.evaluate(() => fetch("./manifest.webmanifest").then((r) => r.json()));
  check("manifest: standalone with icons", manifest.display === "standalone" && manifest.icons.length === 2);
  const cdp = await context.newCDPSession(page);
  const { installabilityErrors } = await cdp.send("Page.getInstallabilityErrors");
  check("installable", installabilityErrors.filter((e) => e.errorId !== "in-incognito").length === 0, JSON.stringify(installabilityErrors));
  app.close();
  await page.reload();
  await see('[data-screen="match"]');
  check("service worker: the app opens with its web server gone", true);

  // The service worker's side: the browser delivers the push with the app closed.
  const worker = context.serviceWorkers()[0] ?? (await context.waitForEvent("serviceworker"));
  const blank = await context.newPage();
  const push = await context.newCDPSession(blank);
  let registrationId;
  push.on("ServiceWorker.workerRegistrationUpdated", (e) => { registrationId = e.registrations.find((r) => !r.isDeleted)?.registrationId ?? registrationId; });
  await push.send("ServiceWorker.enable");
  const shown = () => worker.evaluate(() => self.registration.getNotifications().then((l) => l.map((n) => ({ title: n.title, body: n.body, tag: n.tag }))));
  const deliver = () => push.send("ServiceWorker.deliverPushMessage", { origin: new URL(app.url).origin, registrationId, data: "" });
  for (let i = 0; i < 50 && !registrationId; i++) await blank.waitForTimeout(100);
  await page.bringToFront();
  await deliver();
  await blank.waitForTimeout(700);
  check("notify: none while the app is open in front", (await shown()).length === 0);
  await page.close();
  await deliver();
  await deliver();
  await blank.waitForTimeout(700);
  const notes = await shown();
  check("notify: with the app closed, one notification saying only that it is your turn",
    notes.length === 1 && notes[0].title === "It's your turn" && notes[0].body === "" && notes[0].tag === "turn", JSON.stringify(notes));
  await blank.close();

  // A second phone: opened straight from the link (the camera app), and one with a used code.
  const app2 = await serve(dist);
  const helper2 = await startFakeHelper({ relay: relay.url, appUrl: app2.url });
  const other = await browser.newContext(PHONE);
  page = watch(await other.newPage());
  await page.goto(helper2.link);
  await see('[data-screen="match"]');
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
  await shot("09-used-code");
  check("used code: a plain message and a way to scan again", (await page.locator('[data-screen="connect"] [data-action="scan"]').count()) === 1);
  // A phone that asks for less motion: the same news, nothing flying about.
  const helper3 = await startFakeHelper({ relay: relay.url, appUrl: app2.url, actMs: 500 });
  const quiet = await browser.newContext({ ...PHONE, reducedMotion: "reduce" });
  page = watch(await quiet.newPage());
  await page.goto(helper3.link);
  await see('[data-screen="match"]');
  // The PC turns the plan away for now: going on to play sends it again first, not after the move.
  await see('[data-action="to-brain"][data-order="ok"]');
  helper3.refuseOrder = "not_ready";
  await page.locator('[data-weapon="shotgun"]').tap();
  for (let i = 0; i < 50 && !helper3.refused; i++) await page.waitForTimeout(100);
  check("orders: the PC turned the plan away for now", helper3.refused === 1);
  await page.locator('[data-action="to-brain"]').tap();
  await page.locator('[data-square="e2"]').tap();
  await page.locator('[data-square="e4"]').tap();
  await page.locator('[data-action="play"]').tap();
  await see('[data-juice="reveal"][data-level="6"]', 1000);
  check("reduced motion: the level is said at once, with no particles or wobble", await page.evaluate(() =>
    !document.querySelector("canvas.fx") && document.getAnimations().length === 0));
  await shot("juice-reduced-motion");
  check("orders: a plan turned away for now is sent again before the move",
    helper3.orderAtAnswer?.weapon === "shotgun" && helper3.orderAtAnswer?.turn === "1:1", JSON.stringify(helper3.orderAtAnswer));
  helper3.stop();
  helper2.stop();
  app2.close();
} catch (e) {
  check("run", false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
  await shot("fail").catch(() => {});
  console.log(logs.join("\n"));
}

await seatsTests({ browser, relay: relay.url, dist, shots: join(shots, "seats"), check, watch, phone: PHONE, pushes });

check("no script or console errors", errors.length === 0, errors.join(" | "));
await browser.close();
helper.stop();
relay.stop();
pushes.close();
rmSync(scratch, { recursive: true, force: true });
console.log(failed ? `e2e: ${failed} FAILED` : "e2e: passed");
process.exit(failed ? 1 : 0);
