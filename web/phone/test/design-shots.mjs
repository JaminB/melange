// Screenshots of every main screen at 390x844, from the real build against the fake helper, for looking at the design.
//   node web/phone/test/design-shots.mjs <built app folder> <relay port> <screenshot folder>
// (Build first with .\web\phone\build.ps1 -Out <folder> -Relay ws://127.0.0.1:<relay port>.)
import { mkdirSync } from "node:fs";
import { join } from "node:path";
import { chromium } from "playwright-core";
import { startRelay } from "../../../relay/test/start.mjs";
import { serve, startFakeHelper } from "./fake-helper.mjs";
import { FINDS } from "./helper-core.mjs";

const [dist, port, shots] = process.argv.slice(2);
mkdirSync(shots, { recursive: true });
const relay = await startRelay({ port: Number(port) });
const app = await serve(dist);
const helper = await startFakeHelper({ relay: relay.url, appUrl: app.url, actMs: 2500, log: (s) => { if (/order|answer/.test(s)) console.log(`helper ${s}`); } });
const browser = await chromium.launch({ channel: "msedge", headless: true });
const PHONE = { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true };
const errors = [];
let page;
const shot = async (name, wait = 400) => { await page.waitForTimeout(wait); await page.screenshot({ path: join(shots, `${name}.png`) }); console.log(`shot ${name}`); };
const see = (s, timeout = 15000) => page.locator(s).first().waitFor({ state: "visible", timeout });
const tap = (s) => page.locator(s).first().tap();
const fits = () => page.evaluate(() => `${document.documentElement.scrollHeight} of ${innerHeight}`);

try {
  const context = await browser.newContext(PHONE);
  page = await context.newPage();
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); });
  await page.goto(app.url);
  await see('[data-screen="connect"]');
  await shot("01-connect");
  await page.goto(helper.link);
  await see('[data-screen="match"]', 25000);
  await see('[data-action="to-brain"][data-order="ok"]');
  await shot("02-turn", 2600);
  console.log(`turn: ${await fits()}`);
  // A PC that finds shots by itself: what each weapon can do, and what will happen.
  const before = helper.options;
  helper.options = FINDS;
  helper.sendOptions();
  await see('[data-weapon="axe"]');
  await shot("02e-finds");
  await tap('[data-weapon="holy"]');
  await shot("02f-finds-walk");
  await tap('[data-weapon="bat"]');
  await shot("02g-finds-walk-level");
  await tap('[data-worm="5"] circle.body');
  await shot("02h-finds-none");
  await page.locator('[data-weapon="axe"]').scrollIntoViewIfNeeded();
  await shot("02j-finds-grey");
  await tap('[data-action="pick-target"]');
  await shot("02i-finds-targets");
  await tap('[data-action="close-sheet"]');
  helper.options = before;
  helper.sendOptions();
  await page.locator('[data-weapon="axe"]').waitFor({ state: "detached" });
  await tap('[data-weapon="bazooka"]');
  await page.locator(".map-frame > svg").tap({ position: { x: 120, y: 110 } });
  await page.locator(".map-frame > svg").tap({ position: { x: 220, y: 200 } });
  await see('[data-action="to-brain"][data-order="ok"]');
  await shot("02b-turn-stops");
  console.log(`stops: ${await fits()}`);
  // Sixteen worms in four teams, the most a match has: still told apart at phone size.
  const names = ["Paul", "Chani", "Stilgar", "Jessica", "Rabban", "Feyd", "Piter", "Nefud", "Bashar", "Aramsham", "Burseg", "Tyekanik", "Liet", "Otheym", "Jamis", "Harah"];
  helper.push({ type: "state", water: 1.5, wind: { speed: 0.6, dir: 0.8 },
    teams: ["Fremen", "Harkonnen", "Sardaukar", "Smugglers"].map((name, id) => ({ id, name, colour: id, active: true, yours: id === 0 })),
    worms: names.map((name, i) => ({ id: i, team: i % 4, name, hp: 40 + ((i * 37) % 60), active: i === 0,
      pos: [-44 + (i % 4) * 28 + ((i * 13) % 9), 6, -40 + (i >> 2) * 22 + ((i * 7) % 11)] })) });
  await shot("02d-sixteen", 800);
  helper.hurt(5, 45);   // back to the match's own five
  await tap('[data-action="pick-target"]');
  await see('[data-sheet="target"]');
  await shot("02c-targets");
  await tap('[data-action="close-sheet"]');
  await tap('[data-action="to-brain"]');
  await see('[data-screen="puzzle"]');
  await tap('[data-square="e2"]');
  await tap('[data-square="e4"]');
  await shot("03-brain");
  console.log(`brain: ${await fits()}`);
  helper.level = 4;
  helper.came = { weapon: "bazooka", target: 4, closer: true, asked: { weapon: "shotgun", target: 5 }, why: "reach", reason: "fallback_shot" };
  await tap('[data-action="play"]');
  await see('[data-juice="reveal"]');
  await shot("04-reveal-climb", 700);
  await see('[data-juice="reveal"][data-level]');
  await shot("04b-reveal", 500);
  await see('[data-screen="result"]', 20000);
  await page.locator('[data-juice="reveal"]').waitFor({ state: "detached", timeout: 20000 });
  helper.things([{ id: 7, kind: "crate", pos: [10, 6, 10] }, { id: 8, kind: "mine", pos: [-20, 6, 0] }]);
  helper.hurt(5, 20);
  await shot("05-postcard", 1200);
  helper.nextTurn();
  await see('[data-banner="other"]');
  helper.hurt(1, 50);
  await page.waitForTimeout(300);
  helper.things([{ id: 7, kind: "crate", pos: [10, 6, 10] }, { id: 8, kind: "mine", pos: [-20, 6, 0] }, { id: 9, kind: "crate", pos: [30, 6, -20] }]);
  await shot("06-between", 1500);
  // Scrolled, not a full-page shot: that resizes the emulated screen and leaves it zoomed.
  await page.evaluate(() => scrollTo(0, document.documentElement.scrollHeight));
  await shot("06-between-scrolled", 300);
  await page.evaluate(() => scrollTo(0, 0));
  await tap('[data-action="plan-ahead"]');
  await see('[data-action="plan-done"]');
  await shot("06b-plan-ahead", 1200);
  await tap('[data-action="plan-done"]');
  helper.setGame("menu");
  await see('[data-screen="status"]');
  await shot("07-home", 800);
  helper.push({ type: "game", state: "closed", rev: 1, canStart: true, canRestart: false, match: false, online: false });
  await see('[data-game="closed"]');
  await shot("07b-home-closed");
  helper.push({ type: "game", state: "running", rev: 2, canStart: false, canRestart: true, match: false, online: false,
    note: "The game is playing its demo because nobody has touched it. Press any key on your PC to get the menu back." });
  helper.push({ type: "social", on: true, mail: null, friends: [
    { id: 1, name: "Sam", online: true, inGame: true }, { id: 2, name: "Alex", online: true }, { id: 3, name: "Rin", online: false }], blocked: [] });
  helper.push({ type: "lobby", state: "none", available: true, host: false, max: 4, ready: false, members: [], invites: [] });
  await see('[data-action="open-net"]');
  await shot("07c-home-demo");
  helper.push({ type: "lobby", state: "hosting", available: true, host: true, max: 4, ready: false,
    members: [{ name: "Fremen", you: true, host: true, ready: false }, { name: "Sam", ready: false }], invites: [{ friend: 2, state: "sent" }] });
  await see('[data-lobby="hosting"]');
  await shot("08-lobby", 800);
  await page.evaluate(() => scrollTo(0, document.documentElement.scrollHeight));
  await shot("08-lobby-scrolled", 300);
  await page.evaluate(() => scrollTo(0, 0));
  helper.push({ type: "lobby", state: "none", available: true, host: false, max: 4, ready: false, members: [], invites: [] });
  await tap('[data-action="open-shelf"]');
  await see('[data-screen="trophies"]');
  await shot("09-shelf");
  await tap('[data-action="close-trophies"]');
  helper.disconnect();
  await see('[data-screen="waiting"]', 20000);
  await shot("10-pc-gone");
} catch (e) {
  console.log(`FAIL ${String(e.message ?? e).split("\n")[0]}`);
  await page?.screenshot({ path: join(shots, "fail.png") }).catch(() => {});
}
if (errors.length) console.log(`errors: ${errors.join(" | ")}`);
await browser.close();
helper.stop();
relay.stop();
app.close();
process.exit(0);
