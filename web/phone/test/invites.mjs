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
import { fakeLandsraad } from "./fake-landsraad.mjs";
import { startFakeOasis } from "./fake-oasis.mjs";
import { createSteam } from "./fake-steam.mjs";
import { tapChannel } from "./frames.mjs";
import { marks } from "./marks.mjs";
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
  await anna.tap('[data-action="open-net"]');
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

  // -------- setting up the lobby with AI (protocol section 13). Both PCs have Landsraad: only the host gets it
  const card = (h) => h.page.locator('[data-card="ai"]');
  const text = (h) => card(h).innerText();
  const nothing = async (h) => (await h.page.locator("[data-ai]").count()) === 0;
  await sleep(1500);
  check("ai: no Landsraad, nothing shown", await nothing(anna));
  const lr = (anna.game.landsraad = fakeLandsraad({ hosting: () => [...steam.lobbies.values()].some((l) => l.host === "76561190000000001" && !l.started) }));
  ben.game.landsraad = fakeLandsraad();
  lr.canNow = "setup";
  await anna.see('[data-ai="setup"]');
  check("ai: Claude not connected: one quiet line, no card and no box", (await card(anna).count()) === 0 && (await anna.page.locator(".friends textarea").count()) === 0);
  await anna.shot("ai-01-not-connected");
  lr.external({ title: "<img src=x onerror=alert(1)> Crate\u202e rush" });
  await anna.see('[data-ai="waiting"][data-ai-from="assistant"]');
  check("ai: a connected assistant's proposal shows without Claude set up, and says where it is from",
    /From an assistant connected to your game/.test(await text(anna)) && (await anna.page.locator('[data-action="ai-change"]').count()) === 0);
  check("ai: what it says is plain text", (await text(anna)).includes("<img src=x onerror=alert(1)> Crate rush") && (await card(anna).locator("img").count()) === 0);
  await anna.tap('[data-action="ai-no"]');
  await anna.gone('[data-ai="waiting"]');
  check("ai: No thanks is told to the PC", lr.decisions.at(-1) === "no" && lr.rules === "standard" && !lr.pending);
  lr.external();
  await anna.see('[data-ai="waiting"]');
  await anna.shot("ai-02-from-an-assistant");
  await anna.tap('[data-action="ai-use"]');
  await anna.see('[data-ai="inuse"]');
  check("ai: Use it", lr.rules === "Crate rush");
  await anna.tap('[data-action="ai-undo"]');
  await anna.see('[data-ai="setup"]');
  check("ai: Undo brings the earlier rules back", lr.rules === "standard" && lr.decisions.at(-1) === "undo");

  lr.canNow = "ok";
  await anna.see('[data-ai="ask"]');
  await anna.shot("ai-03-describe");
  await anna.page.locator("[data-ai-ideas] button").first().tap();
  check("ai: an idea fills the box and asks nothing yet", (await anna.page.locator("#ai-words").inputValue()).length > 10 && !lr.prompts.length);
  await anna.page.fill("#ai-words", "x".repeat(501));
  check("ai: 501 characters cannot be sent", await anna.page.locator('[data-action="ai-ask"]').isDisabled());
  await anna.page.fill("#ai-words", "Short turns,\nlow health \u202e<b>please</b>");
  lr.jobMs = 6000;
  await anna.tap('[data-action="ai-ask"]');
  await anna.see('[data-ai="working"]');
  await anna.see("text=Writing the new rules");
  await anna.shot("ai-04-working");
  check("ai: the words reach the PC, cleaned", lr.prompts.at(-1)?.text === "Short turns, low health <b>please</b>", JSON.stringify(lr.prompts.at(-1)));
  await anna.tap('[data-action="ai-stop"]');
  await anna.see('[data-ai="ask"]');
  check("ai: Stop stops it on the PC", lr.job === null && !lr.pending);
  lr.jobMs = 2500;
  await anna.page.fill("#ai-words", "Short turns, low health");
  await sleep(5200);   // one request in five seconds
  await anna.tap('[data-action="ai-ask"]');
  await anna.see('[data-ai="waiting"][data-ai-from="claude"]');
  check("ai: the proposal, with what changes", (await card(anna).locator("[data-ai-changes] li").count()) === 3 && /Turn time/.test(await text(anna)) && lr.rules === "standard");
  await anna.shot("ai-05-proposal");
  await anna.tap('[data-action="ai-change"]');
  await anna.page.fill("#ai-words", "A bit more health");
  await anna.shot("ai-06-change-it");
  await sleep(3000);
  await anna.tap('[data-action="ai-ask"]');
  await anna.see('[data-ai="working"]');
  await anna.see("text=take two");
  check("ai: a follow-up is about the proposal on the screen", lr.prompts.at(-1).about === "Quick and punchy" && lr.prompts.at(-1).text === "A bit more health");

  // Changed underneath: the PC's proposal is another by the time the tap arrives, and the phone has not heard yet.
  const call = lr.call, held = call("state", {});
  lr.call = (name, p) => (name === "state" ? held : call(name, p));
  lr.external({ title: "Something else entirely" });
  await anna.tap('[data-action="ai-use"]');
  await anna.see('[data-ai-note="changed"]');
  check("ai: changed underneath: nothing is applied", lr.rules === "standard" && lr.pending?.title === "Something else entirely");
  lr.call = call;
  await anna.see("text=Something else entirely");
  await anna.shot("ai-07-changed");
  lr.edit();
  await anna.see('[data-ai-note="stale"]');
  check("ai: the host's rules moved on: it cannot be used, only changed or declined", (await anna.page.locator('[data-action="ai-use"]').count()) === 0);
  await anna.tap('[data-action="ai-no"]');
  await anna.see('[data-ai="ask"]');

  // Accepted on the PC: the phone shows it in use.
  lr.external();
  await anna.see('[data-ai="waiting"]');
  lr.accept();
  await anna.see('[data-ai="inuse"]');
  check("ai: a decision on the PC shows on the phone", /Your table plays by these rules/.test(await text(anna)));
  await anna.shot("ai-08-in-use");
  // A request about the rules in use that comes to nothing: they stay, with why, or with what Claude asked.
  lr.jobMs = 1200;
  for (const [end, note, words] of [[{ said: "Which weapons do you mean?" }, "said", /Claude: Which weapons/], [{ error: "timeout" }, "timeout", /took too long/]]) {
    lr.end = end;
    await anna.tap('[data-action="ai-new"]');
    await anna.page.fill("#ai-words", "Other weapons");
    await sleep(5200);
    await anna.tap('[data-action="ai-ask"]');
    await anna.see('[data-ai="working"]');
    await anna.see(`[data-ai="inuse"] [data-ai-note="${note}"]`);
    check(`ai: next to the rules in use: ${note}`, words.test(await text(anna)) && /Your table plays by these rules/.test(await text(anna)));
  }
  await anna.shot("ai-08b-in-use-failed");
  lr.jobMs = 2500;
  await sleep(5200);
  lr.edit();
  await anna.see('[data-ai="ask"]');
  lr.end = { error: "budget" };
  await anna.page.fill("#ai-words", "Everything at once");
  await anna.tap('[data-action="ai-ask"]');
  await anna.see('[data-ai-note="budget"]');
  check("ai: why it failed, in plain words", /spending limit/.test(await text(anna)));
  await anna.shot("ai-09-failed");
  await anna.page.fill("#ai-words", "Again, at once");
  await anna.tap('[data-action="ai-ask"]');
  await anna.see('[data-ai-note="rate"]');
  check("ai: too soon after the last: said in plain words, and the words are kept", (await anna.page.locator("#ai-words").inputValue()) === "Again, at once");
  lr.error = "auth";   // a request made on the PC ends
  await anna.see('[data-ai-note="auth"]');
  check("ai: an old refusal does not hide what the PC says since", (await anna.page.locator('[data-ai-note="rate"]').count()) === 0);

  // -------- the host's saved matches (protocol section 13, "Saved matches"): no Claude in it
  const saved = (h) => h.page.locator('[data-card="presets"]');
  await anna.see('[data-card="presets"] [data-presets="empty"]');
  check("presets: none saved yet, and said so", /No saved matches yet/.test(await saved(anna).innerText()));
  lr.saved = [
    { id: "short-turns", name: "Short turns <b>now</b>", about: "Standard, 2 changes", ok: true },
    { id: "sandy", name: "Sandy\u202e rules", ok: false, why: "mod", needs: "Sandtide" },
  ];
  await anna.see('[data-preset="short-turns"]');
  check("presets: listed in plain text; one that needs a mod says which, and has no Play",
    /Short turns <b>now<\/b>/.test(await saved(anna).innerText()) && /Needs Sandtide/.test(await saved(anna).innerText()) &&
    (await saved(anna).locator('[data-preset="sandy"] button').count()) === 0 && (await saved(anna).locator("b b").count()) === 0);
  await anna.shot("presets-01-list");
  const rulesBefore = lr.rules;
  await saved(anna).locator('[data-preset="short-turns"] [data-action="preset-use"]').tap();
  await anna.see('[data-presets-used="short-turns"]');
  check("presets: Play puts it in use, with what changed", lr.rules === "Short turns <b>now</b>" && (await saved(anna).locator("[data-ai-changes] li").count()) === 2);
  await anna.shot("presets-02-in-use");
  await anna.tap('[data-action="preset-undo"]');
  await anna.gone("[data-presets-used]");
  check("presets: Undo brings the earlier rules back", lr.rules === rulesBefore && lr.presetLog.join() === "use short-turns,undo short-turns");
  lr.presetsOn = false;   // an older Landsraad: the AI methods, not these
  await anna.see('[data-presets="old"]', 15_000);
  check("presets: an older Landsraad: the phone says to update it", /update Landsraad/.test(await anna.page.locator('[data-presets="old"]').innerText()));
  await anna.shot("presets-03-older-landsraad");
  lr.presetsOn = true;
  await anna.see('[data-card="presets"]', 15_000);
  check("presets: the guest gets nothing", (await ben.page.locator('[data-card="presets"], [data-presets]').count()) === 0);
  check("presets: the helper's log holds no names of them", !/Short turns|Sandy|short-turns/.test(anna.log()) && /presets: use from the phone: ok/.test(anna.log()));

  check("ai: the guest gets nothing at all", await nothing(ben));
  await ben.shot("ai-10-guest");
  check("ai: and the guest's game is never asked", !ben.game.calls.some((c) => c.startsWith("mod.landsraad.")));
  const allowed = /^mod\.landsraad\.(ai\.(state|ask|stop|decide)|presets\.(state|use|undo)) /;
  check("ai: only the seven methods", anna.game.calls.filter((c) => /landsraad|mcp|lua\./.test(c)).every((c) => allowed.test(c)));
  check("ai: the helper's log holds no words of it", !/health|Crate|punchy|at once/.test(anna.log()) && /ai: ask from the phone: ok/.test(anna.log()));
  lr.canNow = "off";
  await until(() => nothing(anna), "the card to go", 10_000);
  check("ai: turned off on the PC: nothing shown", true);
  lr.canNow = "ok";
  await anna.see('[data-ai="ask"]');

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
  check("ai: gone once the match is on", await nothing(anna));
  await ben.see("text=Match on!");
  check("start: the host starts the match for both", [...steam.lobbies.values()][0]?.started === true);
  // In the match the table is the same.
  await sleep(10_500);   // Ben's rate limit from the lobby has passed
  await ben.see('[data-card="table-talk"]');
  const said = await talk(ben).locator("[data-line]").first().innerText();
  await talk(ben).locator("[data-line]").first().tap();
  await until(async () => (await talk(anna).innerText()).includes(`Ben: ${said}`), "Ben's line in the match", 15_000);
  check("talk: carries on into the match", true);
  // Once the game is in it, with the turn at neither phone: nothing says which team is the friend's, so no team's mark is put beside them.
  for (const h of [anna, ben]) {
    h.game.online = true;
    h.game.startMatch(1, 1);
    h.game.nextTurn(), h.game.nextTurn();
  }
  for (const [h, friend] of [[anna, "Ben"], [ben, "Anna"]]) {
    await h.see(`[data-card="table-talk"] [data-talk-item="${friend}"], [data-card="table-talk"] [data-talk-item="you"]`);
    await h.see('.legend:has-text("(you)")');   // which team is their own is told a moment after the teams
  }
  const annas = await marks(anna.page), bens = await marks(ben.page), mine = (m) => Object.entries(m.teams).find(([name]) => name.endsWith("(you)"))?.[1];
  check("talk: in the match a friend has the dashed mark beside their name", annas.chat.Ben === "dashed", JSON.stringify(annas));
  check("talk: and the player's own words their own team's", !!mine(bens) && bens.chat.you === mine(bens), JSON.stringify(bens));
  await anna.page.locator('[data-card="table-talk"]').scrollIntoViewIfNeeded();
  await anna.page.screenshot({ path: join(shots, "08b-talk-in-the-match.png") });
  for (const h of [anna, ben]) {
    h.game.endMatch();
    h.game.online = false;
  }
  await anna.gone(".legend");
  await ben.gone(".legend");
  check("privacy: the helpers' logs hold no words of it", ![anna, ben].some((h) => /tea first|Ready when|7656119/.test(h.log())));
  steam.reset();
  await anna.gone('[data-card="table-talk"]');
  check("talk: leaving the table hides it", true);

  // -------- the friend's PC is off and the app closed: the push, the service worker, then Join
  await ben.stopHelper();
  ben.open = false;
  ben.game.close();
  await ben.page.close();
  await anna.see('[data-action="open-net"]');
  await anna.tap('[data-action="open-net"]');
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
  await anna.tap('[data-action="open-net"]');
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

  // -------- a link instead of the list: the phone asks, the PC joins
  await sleep(1500);
  await anna.tap('[data-action="open-net"]');
  await anna.see('[data-card="invite-friends"] [data-action="send-link"]');
  await anna.page.evaluate(() => { navigator.share = async (what) => { window.sharedLink = what; }; });
  await anna.tap('[data-card="invite-friends"] [data-action="send-link"]');
  const invitation = await until(() => anna.page.evaluate(() => window.sharedLink), "the share sheet");
  check("link: the lobby's, with the words for a friend", invitation.text === "Join my Melange network game. Tap this on the phone you use with Melange:" && invitation.url.startsWith(app.url) && /#p=4&l=\d{1,20}$/.test(invitation.url));
  await ben.page.goto(invitation.url);
  await ben.see('[data-landing="lobby"] [data-pc="on"]');
  check("link: asked first, and the PC has not moved", (await anna.page.locator("[data-member]").count()) === 1);
  await ben.shot("08-link");
  await ben.tap('[data-action="landing-yes"]');
  await ben.see('[data-lobby="joined"]');
  await anna.see('[data-member="Ben"]');
  check("link: Ben's PC is at the table, with no invite sent", true);
  await ben.tap('[data-action="leave"]');
  await friendsCard(ben);
  await anna.tap('[data-action="leave"]');

  // -------- a party at Anna's PC, and then a lobby: two chats, and neither hears the other (section 15, "One chat at a time")
  anna.game.startLocal();
  await anna.stopHelper();   // an older game is not asked about local matches again until the helper restarts
  anna.startHelper();
  await anna.see('[data-action="open-party"]', 60_000);
  await anna.tap('[data-action="open-party"]');
  await anna.see('[data-screen="party"]');
  const code = await until(() => anna.status().guestCode?.link, "the code for one phone");
  const gus = { frames: [], context: await browser.newContext(PHONE) };
  await gus.context.exposeFunction("__frame", (words) => void gus.frames.push(JSON.parse(words)));
  await gus.context.addInitScript(tapChannel);
  gus.page = await gus.context.newPage();
  gus.page.on("pageerror", (e) => errors.push(`Gus: ${e.message}`));
  gus.page.on("console", (m) => { if (m.type() === "error") errors.push(`Gus: ${m.text()}`); });
  const gusSees = (selector, state = "visible") => gus.page.locator(selector).first().waitFor({ state, timeout: 30_000 });
  const gusChat = () => gus.frames.findLast((m) => m.type === "chat");
  const write = async (page, words) => {
    if (!(await page.locator(".talk-write input").count())) await page.locator('[data-action="talk-write"]').tap();
    await page.locator(".talk-write input").fill(words);
    await page.locator('[data-action="talk-send"]:not([disabled])').tap();
  };
  await gus.page.goto(code);
  await gus.page.locator('[data-action="join-yes"]').tap();
  await gusSees('[data-screen="name"]');
  await gus.page.locator(".name-input").fill("Gus");
  await gus.page.locator('[data-action="name-ok"]').tap();
  await gusSees('[data-screen="table"] [data-card="table-talk"], [data-screen="table"] ~ [data-card="table-talk"]');
  await anna.see('[data-card="table-talk"]');
  await write(anna.page, "party words");
  await until(() => gusChat()?.items.some((i) => i.x === "party words"), "the party's words at the guest");
  const partyTable = gusChat().table;
  await anna.tap('[data-action="party-back"]');
  await anna.tap('[data-action="open-net"]');
  await anna.see('[data-lobby="hosting"]');
  await gusSees('[data-card="table-talk"]', "detached");
  check("two chats: with the host in a lobby the party's is paused for the guest", gusChat().table === "" && gusChat().peers === 0 && gusChat().items.length === 0, JSON.stringify(gusChat()));
  await friendsCard(ben);
  await anna.tap('[data-action="invite"][data-friend="Ben"]');
  await ben.see('[data-invite="Anna"]');
  await ben.tap('[data-action="join"]');
  await ben.see('[data-lobby="joined"]');
  await anna.see('[data-card="table-talk"]');
  await ben.see('[data-card="table-talk"]');
  await write(anna.page, "lobby words of Anna");
  await ben.see("text=lobby words of Anna");
  await write(ben.page, "lobby words of Ben");
  await anna.see("text=lobby words of Ben");
  await gus.page.evaluate((m) => window.__say.push(m), JSON.stringify({ type: "chat.send", id: "gus-1", table: partyTable, k: "text", x: "words of Gus" }));
  const gusSaid = (await until(() => gus.frames.find((m) => m.type === "ack" && m.re === "gus-1"), "the ack of the guest's words", 40_000)).code;
  check("two chats: the guest is told nobody hears them, and nobody does", gusSaid === "nobody" && !/words of Gus/.test(await anna.page.innerText("body")) && !/words of Gus/.test(await ben.page.innerText("body")), gusSaid);
  check("two chats: the lobby has nothing of the party's", !/party words/.test(await ben.page.innerText("body")) && !/party words/.test(await anna.page.innerText('[data-card="table-talk"]')));
  await anna.shot("09-lobby-chat-host");
  await gus.page.screenshot({ path: join(shots, "10-guest-during-the-lobby.png"), fullPage: true });
  await ben.tap('[data-action="leave"]');
  await friendsCard(ben);
  await anna.tap('[data-action="leave"]');
  await gusSees('[data-card="table-talk"]');
  await until(() => gusChat().table === partyTable, "the party's chat again");
  check("two chats: after the lobby the party's goes on where it was", gusChat().items.map((i) => i.x).join() === "party words" && gusChat().peers === 1, JSON.stringify(gusChat()));
  await anna.see('[data-action="open-party"]');
  await anna.tap('[data-action="open-party"]');
  await anna.see('[data-card="table-talk"]');
  check("two chats: for the host too", /party words/.test(await anna.page.innerText('[data-card="table-talk"]')) && !/lobby words/.test(await anna.page.innerText('[data-card="table-talk"]')));
  const guestHeard = JSON.stringify(gus.frames);
  check("two chats: nothing of the owner's lobby was ever sent to the guest", !/lobby words|Ben/.test(guestHeard) && !gus.frames.some((m) => ["lobby", "social", "ai", "presets"].includes(m.type)));
  await gus.page.locator('[data-action="leave-seat"]').tap();
  await gus.page.locator('[data-action="confirm-leave"]').tap();
  await anna.see('[data-action="close-party"]');
  await anna.tap('[data-action="close-party"]');
  await anna.see('[data-action="open-net"]');
  await gus.context.close();

  await ben.tap('[data-action="manage-friends"]');
  await ben.shot("07-manage");
  await ben.tap('[data-action="block"][data-friend="Anna"]');
  await ben.see("text=Blocked");
  await sleep(1500);
  await anna.tap('[data-action="open-net"]');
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
