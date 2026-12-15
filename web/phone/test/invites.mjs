// Playing with friends (protocol section 11) with only the games stood in: two PCs, each the real Melange.exe --phone (the
// test-hooks build) on a fake game of one shared fake Steam, two phones in headless Edge running the built app and its
// service worker, and the relay in wrangler's local runtime.
//   node web/phone/test/invites.mjs <built app folder> <relay port> <test Melange.exe> [<screenshot folder>]   (test.ps1 -Full)
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { chromium } from "playwright-core";
import { startRelay } from "../../../relay/test/start.mjs";
import { startPushService, vapidValid } from "../../../relay/test/push-service.mjs";
import { newKeys } from "../../../relay/scripts/vapid.mjs";
import { serve } from "./fake-helper.mjs";
import { startFakeOasis } from "./fake-oasis.mjs";
import { createSteam } from "./fake-steam.mjs";
import { pushStub } from "./push-stub.mjs";

const [dist, port, exe, shots = "web/phone/test/out/invites"] = process.argv.slice(2);
mkdirSync(shots, { recursive: true });
let failed = 0;
const check = (name, ok, detail = "") => {
  if (!ok) failed++;
  console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function until(what, label, ms = 30_000) {
  const end = Date.now() + ms;
  for (;;) {
    let v;
    try { v = await what(); } catch { /* a file being replaced */ }
    if (v) return v;
    if (Date.now() > end) throw new Error(`timed out waiting for ${label}`);
    await sleep(100);
  }
}

const keys = await newKeys(), pushes = await startPushService();
const relay = await startRelay({ port: Number(port), vars: { VAPID_PUBLIC_KEY: keys.publicKey, VAPID_PRIVATE_KEY: keys.privateKey, PUSH_TEST_ORIGIN: pushes.origin } });
const app = await serve(dist);
const scratch = mkdtempSync(join(tmpdir(), "melange-invites-"));
const steam = createSteam();
const errors = [];

const PHONE = { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true, permissions: ["notifications"] };

/** One household: a PC with its game and helper, and its phone. */
async function household(browser, name, sid) {
  const gameDir = join(scratch, name, "game"), dataDir = join(scratch, name, "data");
  mkdirSync(join(gameDir, "Melange"), { recursive: true });
  mkdirSync(dataDir, { recursive: true });
  writeFileSync(join(gameDir, "Melange.ini"), "[Oasis]\r\nEnabled=0\r\n");
  const h = { name, dataDir, open: true, helper: null };
  h.game = await startFakeOasis({ steam, me: sid });
  steam.add(sid, { name, publish: h.game.publish, open: () => h.open });
  writeFileSync(join(gameDir, "Melange", "oasis_url.txt"), `${h.game.url}\r\n`);
  h.status = () => JSON.parse(readFileSync(join(dataDir, "status.json"), "utf8"));
  h.log = () => readFileSync(join(dataDir, "phone.log"), "utf8");
  h.startHelper = () => {
    h.helper = spawn(exe, ["--phone", "--game", gameDir], {
      env: { ...process.env, MELANGE_PHONE_TEST_DIR: dataDir, MELANGE_PHONE_TEST_APP: app.url, MELANGE_PHONE_TEST_RELAY: relay.url, MELANGE_PHONE_TEST_FAST: "1" },
      stdio: "ignore",
    });
  };
  h.stopHelper = async () => {
    if (!h.helper || h.helper.exitCode !== null || h.helper.signalCode !== null) return;
    const gone = new Promise((r) => h.helper.once("exit", r));
    h.helper.kill();
    await gone;
  };
  h.context = await browser.newContext(PHONE);
  await h.context.addInitScript(pushStub, pushes.origin);
  h.openApp = async (url = app.url) => {
    h.page = await h.context.newPage();
    h.page.on("pageerror", (e) => errors.push(`${name}: ${e.message}`));
    h.page.on("console", (m) => { if (m.type() === "error") errors.push(`${name}: ${m.text()}`); });
    await h.page.goto(url);
  };
  h.see = (selector, timeout = 30_000) => h.page.locator(selector).first().waitFor({ state: "visible", timeout });
  h.gone = (selector, timeout = 30_000) => h.page.locator(selector).first().waitFor({ state: "detached", timeout });
  h.tap = (selector) => h.page.locator(selector).first().tap();
  h.shot = (label) => h.page.screenshot({ path: join(shots, `${label}.png`), fullPage: true });

  writeFileSync(join(dataDir, "request.tmp"), JSON.stringify({ cmd: "pair" }));
  renameSync(join(dataDir, "request.tmp"), join(dataDir, "request.json"));
  h.startHelper();
  const first = await until(() => { const s = h.status(); return s.link && s.online && s; }, `${name}'s pairing code`);
  await h.openApp(first.link);
  // The clubhouse's Friends tile opens the switch; it stays open for the rest of the visit.
  await h.see('[data-action="open-friends"]');
  await h.tap('[data-action="open-friends"]');
  await h.see('[data-card="friends"]');
  return h;
}

let browser, anna, ben;
/** The Friends panel, opened from the clubhouse tile when this page has not opened it yet. */
const friendsCard = async (h) => {
  await h.see('[data-action="open-friends"]');
  if (!(await h.page.locator('[data-card="friends"]').count())) await h.tap('[data-action="open-friends"]');
  await h.see('[data-card="friends"]');
};
try {
  browser = await chromium.launch({ channel: "msedge", headless: true });
  anna = await household(browser, "Anna", "76561190000000001");
  ben = await household(browser, "Ben", "76561190000000002");
  steam.befriend("76561190000000001", "76561190000000002");

  // -------- the first time: both say yes, with the games open
  await anna.shot("01-opt-in");
  await anna.tap('[data-action="friends-on"]');
  await ben.tap('[data-action="friends-on"]');
  await anna.see("text=1 friend ready to be invited", 60_000);
  await ben.see("text=1 friend ready to be invited", 60_000);
  check("pairing: the two link by themselves once both said yes", true);
  check("privacy: no Steam id is written to a log or shown", ![anna, ben].some((h) => h.log().includes("7656119")) && !(await anna.page.content()).includes("7656119"));

  // -------- host, invite, join, ready, start
  await anna.tap('[data-action="host"]');
  await anna.see('[data-lobby="hosting"]');
  const before = pushes.got.length, rang = Date.now();
  await anna.tap('[data-action="invite"][data-friend="Ben"]');
  await ben.see('[data-invite="Anna"]');
  await ben.shot("02-invite");
  check("invite: Ben's phone shows who is asking", /Anna wants to play!/.test(await ben.page.locator("[data-invite]").innerText()));
  await until(() => pushes.got.length > before, "the invite push", 10_000);
  const nudge = pushes.got.at(-1);
  check("invite: the push is empty and signed", nudge.size === 0 && vapidValid(nudge.headers.authorization, keys.publicKey, pushes.origin));
  await ben.tap('[data-action="join"]');
  await ben.see('[data-lobby="joined"]');
  await anna.see('[data-member="Ben"]');
  await anna.see('[data-invite-state="joined"]');
  check("join: both see the lobby", (await ben.page.locator("[data-member]").count()) === 2 && (await anna.page.locator("[data-member]").count()) === 2);
  await ben.gone("[data-invite]");

  // -------- Table talk at the picnic table: phone to PC, PC to PC over Steam P2P, PC to phone (protocol section 11)
  const talk = (h) => h.page.locator('[data-card="table-talk"]');
  await anna.see('[data-card="table-talk"]');
  await ben.see('[data-card="table-talk"]');
  check("talk: both linked friends at the table get Table talk", true);
  const pushesBefore = pushes.got.length;
  await talk(anna).locator('[data-line="ready"]').tap();
  await ben.see('[data-talk-item="Anna"]');
  check("talk: a quick line reaches the friend's phone, named from their own records",
    /Anna:\s*Ready when you are!/.test(await ben.page.locator('[data-talk-item="Anna"]').first().innerText()));
  await anna.see('[data-talk-item="you"]');
  await talk(ben).locator('[data-action="talk-write"]').tap();
  await talk(ben).locator(".talk-write input").fill("<b>tea first?</b> \u202e");
  await talk(ben).locator('[data-action="talk-send"]').tap();
  await anna.see('[data-talk-item="Ben"]');
  check("talk: typed text arrives as plain text", (await talk(anna).locator("b", { hasText: "tea first" }).count()) === 0
    && /Ben:\s*<b>tea first\?<\/b>/.test(await anna.page.locator('[data-talk-item="Ben"]').first().innerText()));
  await anna.shot("08-talk-lobby");
  // Five in ten seconds, then a plain word and no more.
  for (let i = 0; i < 5; i++) {
    await talk(ben).locator("[data-line]").first().tap();
    await sleep(60);
  }
  await ben.see("[data-talk-note]", 10_000);
  check("talk: the sixth in ten seconds is refused in plain words", /Give it a second/.test(await ben.page.locator("[data-talk-note]").innerText()));
  // Mute for this match: folded behind a line that can be opened.
  await talk(anna).locator('[data-action="talk-menu"]').tap();
  await talk(anna).locator('[data-action="talk-mute"][data-friend="Ben"]').tap();
  await anna.see('[data-action="talk-unfold"]');
  check("talk: muting Ben folds what he says", (await talk(anna).innerText()).includes("Ben said something"));
  await talk(anna).locator('[data-action="talk-mute"][data-friend="Ben"]').tap();
  await talk(anna).locator('[data-action="talk-menu"]').tap();
  check("talk: no push and no mailbox post for chat", pushes.got.length === pushesBefore);

  check("start: not before everyone is ready", await anna.page.locator('[data-action="start"]').isDisabled());
  check("start: the host has nothing to ready", (await anna.page.locator('[data-action="ready"]').count()) === 0);
  await ben.tap('[data-action="ready"]');
  await anna.page.waitForFunction(() => !document.querySelector('[data-action="start"]')?.disabled, null, { timeout: 15_000 });
  await anna.shot("03-host-lobby");
  await ben.shot("04-friend-lobby");
  await anna.tap('[data-action="start"]');
  await anna.see("text=Match on!");
  await ben.see("text=Match on!");
  check("start: the host starts the match for both", [...steam.lobbies.values()][0]?.started === true);
  // In the match the table is the same.
  await sleep(10_500);   // Ben's rate limit from the lobby has passed
  await ben.see('[data-card="table-talk"]');
  const said = await talk(ben).locator("[data-line]").first().innerText();
  await talk(ben).locator("[data-line]").first().tap();
  await until(async () => (await talk(anna).innerText()).includes(`Ben: ${said}`), "Ben's line in the match", 15_000);
  check("talk: carries on into the match", true);
  check("privacy: the helpers' logs hold no words of it", ![anna, ben].some((h) => /tea first|Ready when|7656119/.test(h.log())));
  steam.reset();
  await anna.gone('[data-card="table-talk"]');
  check("talk: leaving the table hides it", true);

  // -------- the friend's PC is off and the app closed: the push, the service worker, then Join
  await ben.stopHelper();
  ben.open = false;
  ben.game.close();
  await ben.page.close();
  await anna.see('[data-action="host"]');
  await anna.tap('[data-action="host"]');
  await anna.see('[data-lobby="hosting"]');
  // The relay rings for one friend at most every 15 seconds (MAIL.ringGapMs); a person is never this quick.
  await sleep(Math.max(1500, rang + 16_000 - Date.now()));
  const sent = pushes.got.length;
  await anna.tap('[data-action="invite"][data-friend="Ben"]');
  await anna.see('[data-invite-state="sent"]');
  await until(() => pushes.got.length > sent, "the push to the closed app", 10_000);

  const blank = await ben.context.newPage();
  const cdp = await ben.context.newCDPSession(blank);
  let registration = null;
  cdp.on("ServiceWorker.workerRegistrationUpdated", (e) => { registration ??= e.registrations.find((r) => r.scopeURL.startsWith(app.url))?.registrationId; });
  await cdp.send("ServiceWorker.enable");
  await until(() => registration, "the service worker's registration", 10_000);
  await cdp.send("ServiceWorker.deliverPushMessage", { origin: app.url, registrationId: registration, data: "" });
  const notice = await until(async () => {
    const [sw] = ben.context.serviceWorkers();
    const all = await sw?.evaluate(async () => (await self.registration.getNotifications()).map((n) => ({ title: n.title, tag: n.tag, actions: n.actions.map((a) => a.title) })));
    return all?.find((n) => n.tag === "invite");
  }, "the notification", 15_000);
  check("push: with the app closed and the PC off, the phone says who wants to play", notice.title === "Anna wants to play", JSON.stringify(notice));
  await blank.close();

  await ben.openApp();
  await ben.see('[data-invite="Anna"]');
  await ben.tap('[data-action="join"]');
  await ben.see('[data-hint="pc-off"]');
  await ben.shot("05-pc-off");
  check("pc off: the friend is told what to do", true);
  await anna.see('[data-invite-state="pc_off"]');
  check("pc off: and so is the host", true);

  // -------- the PC comes on with the game closed: the helper starts it and joins, with no second tap
  const asked = join(ben.dataDir, "start-game");
  ben.startHelper();
  await until(() => existsSync(asked), "the helper to ask for the game", 60_000);
  await ben.see('text=Getting your game ready');
  await anna.see('[data-invite-state="starting"]');
  await ben.shot("06-starting");
  await ben.game.reopen();
  ben.open = true;
  await ben.see('[data-lobby="joined"]', 60_000);
  await anna.see('[data-invite-state="joined"]');
  check("start the game: the accepted invite joins once the game is up", true);
  // A new table: Anna's helper ran on through the last one, and none of it is here.
  await anna.see('[data-card="table-talk"]', 20_000);
  const left = await anna.page.locator('[data-talk-item]').allInnerTexts();
  check("talk: the next table starts empty", left.length === 0 && !left.some((t) => t.includes(said)), JSON.stringify(left));

  // -------- decline, cancel, block
  await ben.tap('[data-action="leave"]');
  await friendsCard(ben);
  await sleep(1500);
  await anna.tap('[data-action="leave"]');
  await friendsCard(anna);
  await anna.tap('[data-action="host"]');
  await anna.see('[data-lobby="hosting"]');
  await anna.tap('[data-action="invite"][data-friend="Ben"]');
  await ben.see('[data-invite="Anna"]');
  await ben.tap('[data-action="decline"]');
  await ben.gone("[data-invite]");
  await anna.see('[data-invite-state="declined"]');
  check("decline: the host hears it", true);
  await sleep(1500);
  await anna.tap('[data-action="invite"][data-friend="Ben"]');
  await ben.see('[data-invite="Anna"]');
  await anna.tap('[data-action="leave"]');
  await ben.gone("[data-invite]");
  check("cancel: closing the lobby takes the invite back", true);

  await ben.tap('[data-action="manage-friends"]');
  await ben.shot("07-manage");
  await ben.tap('[data-action="block"][data-friend="Anna"]');
  await ben.see("text=Blocked");
  await sleep(1500);
  await anna.tap('[data-action="host"]');
  await anna.see('[data-lobby="hosting"]');
  await anna.tap('[data-action="invite"][data-friend="Ben"]');
  await anna.see('[data-result="refused"]');
  check("block: a blocked friend cannot invite", /not set up for invites/.test(await anna.page.locator('[data-result="refused"]').innerText())
    && (await ben.page.locator("[data-invite]").count()) === 0);
  check("privacy: nothing readable in the helpers' logs", ![anna, ben].some((h) => /7656119|wants to play/.test(h.log())));
  check("no script or console errors", errors.length === 0, errors.join(" | "));
} catch (e) {
  check("run", false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
  for (const h of [anna, ben]) {
    if (!h) continue;
    await h.shot(`fail-${h.name}`).catch(() => {});
    try { console.log(h.log()); } catch { /* none */ }
    console.log(h.game.calls.slice(-10).join("\n"));
  }
  console.log(errors.join("\n"));
}

await browser?.close();
for (const h of [anna, ben]) {
  await h?.stopHelper();
  h?.game.stop();
}
app.close();
relay.stop();
pushes.close();
try { rmSync(scratch, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch { /* still locked */ }
console.log(failed ? `invites: ${failed} FAILED` : "invites: passed");
process.exit(failed ? 1 : 0);
