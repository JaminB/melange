// Invites, as far as links and the table go (protocol sections 11 and 15), with real browsers: the pages a party's and a
// lobby's link open, the wait at the door, the guest's table and "Here we go!", the lobby, and the invite sheet in every state.
//   node web/phone/test/links.mjs <built app folder> <relay port> [<screenshot folder>]
import { spawnSync } from "node:child_process";
import { cpSync, mkdirSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import jsQR from "jsqr";
import { chromium } from "playwright-core";
import qrcode from "qrcode-generator";
import { serve, startFakeHelper, startTable } from "./fake-helper.mjs";

const IPHONE = "Mozilla/5.0 (iPhone; CPU iPhone OS 17_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Mobile/15E148 Safari/604.1";
const web = join(dirname(fileURLToPath(import.meta.url)), ".."), stageDir = join(web, "test/out/stage");
const PARTY_TEXT = "Play Melange with me. Open this on your phone, nothing to install:";
const NET_TEXT = "Join my Melange network game. Tap this on the phone you use with Melange:";
const qrRows = (text) => {
  const q = qrcode(0, "M");
  q.addData(text);
  q.make();
  return Array.from({ length: q.getModuleCount() }, (_, y) => Array.from({ length: q.getModuleCount() }, (_, x) => (q.isDark(y, x) ? "1" : "0")).join(""));
};

/** The invite sheet and the door by themselves, with a view the test makes up: for states a table is not brought into quickly. */
function buildStage() {
  mkdirSync(stageDir, { recursive: true });
  const entry = join(stageDir, "stage.tsx");
  writeFileSync(entry, `import { render } from "preact";
import { InviteSheet } from "../../../src/ui/InviteSheet";
import { Landing } from "../../../src/ui/Landing";
const root = document.getElementById("app")!, called: unknown[] = [];
const session: any = new Proxy({}, { get: (_, name) => (...a: unknown[]) => { called.push([name, ...a]); return true; } });
let n = 0;
Object.assign(window, { called,
  sheet: (way: any, view: any) => render(<main><InviteSheet key={++n} way={way} session={session} view={view} close={() => {}} /></main>, root),
  landing: (page: any, again: boolean) => render(<main><Landing key={++n} page={page} yes={() => {}} no={() => {}} again={again ? () => {} : undefined} /></main>, root) });
`);
  const r = spawnSync(join(web, "../../tools/esbuild/esbuild.exe"),
    [entry, "--bundle", "--jsx=automatic", "--jsx-import-source=preact", "--format=iife", `--outfile=${join(stageDir, "stage.js")}`, "--log-level=warning"], { encoding: "utf8", cwd: web });
  if (r.status) throw new Error(`the stage does not build: ${r.stderr || r.error}`);
  cpSync(join(web, "public"), stageDir, { recursive: true });
  writeFileSync(join(stageDir, "index.html"), `<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width"><link rel=icon href="data:,">${
    ["style", "theme", "ways", "party", "invite"].map((c) => `<link rel=stylesheet href=./${c}.css>`).join("")}<div id=app></div><script src=./stage.js></script>`);
}

export async function linksTests({ browser, relay, dist, shots, check, watch, phone: PHONE }) {
  mkdirSync(shots, { recursive: true });
  const app = await serve(dist), logs = [], contexts = [], stops = [];
  const table = async (o = {}) => {
    const t = await startTable({ relay, appUrl: app.url, log: (m) => logs.push(m), ...o });
    stops.push(t.stop);
    return t;
  };
  const shoot = async (page, name) => {
    await page.waitForTimeout(300);   // what moves has come to rest
    await page.screenshot({ path: join(shots, `${name}.png`), fullPage: !(await page.locator(".inv-sheet").count()) });
  };
  /** Nothing runs off the side, and no word out of its button. */
  const inside = (page) => page.evaluate(() => document.documentElement.scrollWidth <= innerWidth
    && [...document.querySelectorAll("button, h1, h2, p, li")].every((e) => {
      const r = e.getBoundingClientRect();
      return !r.width || (r.left >= -3 && r.right <= innerWidth + 3 && (getComputedStyle(e).display === "inline" || e.scrollWidth <= e.clientWidth + 3));
    }));
  const dress = (page) => Object.assign(page, {
    see: (s, timeout = 20000) => page.locator(s).first().waitFor({ state: "visible", timeout }),
    gone: (s, timeout = 20000) => page.locator(s).first().waitFor({ state: "detached", timeout }),
    has: (s) => page.locator(s).count().then((n) => n > 0),
    text: (s) => page.locator(s).first().innerText(),
    press: (s) => page.locator(s).first().tap(),
    shot: (name) => shoot(page, name),
    /** At 390 and at 320 px, with a picture of both. */
    fits: async (name) => {
      const was = page.viewportSize(), wide = await inside(page);
      await shoot(page, name);
      await page.setViewportSize({ width: 320, height: 568 });
      await shoot(page, `${name}-320`);
      const narrow = await inside(page);
      await page.setViewportSize(was);
      return wide && narrow;
    },
    again: async (url) => { await page.goto("about:blank"); await page.goto(url); },
    sent: () => page.evaluate(() => window.shared.at(-1)),
  });
  const open = async (options = {}) => {
    const context = await browser.newContext({ ...PHONE, ...options });
    contexts.push(context);
    await context.addInitScript(() => {   // the share sheet and the clipboard, as the tests see them
      window.shared = [];
      navigator.share = async (what) => void window.shared.push(what);
      Object.defineProperty(navigator, "clipboard", { configurable: true, value: {
        writeText: async (text) => void window.shared.push({ copied: text }),
        readText: async () => { throw new Error("not allowed"); },
      } });
    });
    return dress(watch(await context.newPage()));
  };
  /** What a camera reads off the code on the screen. */
  const scan = async (page) => {
    const [w, h, pixels] = await page.evaluate(async (b64) => {
      const i = new Image(), c = document.createElement("canvas"), x = c.getContext("2d");
      i.src = `data:image/png;base64,${b64}`;
      await i.decode();
      [c.width, c.height] = [i.width, i.height];
      x.drawImage(i, 0, 0);
      return [i.width, i.height, [...x.getImageData(0, 0, i.width, i.height).data]];
    }, (await page.locator(".inv-qr").screenshot()).toString("base64"));
    return jsQR(new Uint8ClampedArray(pixels), w, h)?.data;
  };
  const until = async (what, label, ms = 20000) => {
    const end = Date.now() + ms;
    while (!(await what())) {
      if (Date.now() > end) throw new Error(`timed out waiting for ${label}`);
      await new Promise((r) => setTimeout(r, 50));
    }
  };
  const say = (t, m) => new Promise((ok) => t.owner.handle(m, (good, code) => ok([good, code])));
  const partyLink = (t) => t.table().party?.link ?? "";
  const knocksOf = () => logs.filter((l) => l.startsWith("knock")).length;
  const part = async (name, run) => {
    logs.length = 0;
    try { await run(); } catch (e) {
      check(`${name}: runs to its end`, false, String(e.stack ?? e).split("\n").filter((l) => !l.includes("node_modules")).slice(0, 5).join(" | "));
      for (const [i, c] of contexts.entries()) for (const p of c.pages()) await p.screenshot({ path: join(shots, `fail-${name.replaceAll(" ", "-")}-${i}.png`) }).catch(() => {});
      console.log(logs.slice(-12).join("\n"));
    }
    for (const c of contexts.splice(0)) await c.close().catch(() => {});
    for (const stop of stops.splice(0)) stop();
  };

  await part("party link", async () => {
    const t = await table();
    await say(t, { type: "seat.door", open: true });
    const link = partyLink(t);
    check("party link: it is a door's", /#p=3&.*&g=1$/.test(link));

    // -------- a fresh phone
    const sam = await open();
    await sam.goto(link);
    await sam.see('[data-landing="party"]');
    const words = await sam.text('[data-landing="party"]');
    check("fresh phone: asked first, in words that need no Melange", words.includes("Join the party?") && words.includes("A friend's PC runs the game. You play your team from this phone.")
      && ["Nothing to install", "No account", "Free"].every((f) => words.includes(f)) && words.includes("Got this from somebody you don't know? Then leave it.")
      && !(await sam.has("[data-own], [data-replaces]")));
    check("fresh phone: it fits", await sam.fits("a5-join-the-party"));
    const yes = () => sam.evaluate(() => document.querySelector('[data-action="join-yes"]').getBoundingClientRect().bottom <= innerHeight);
    const wide = await yes();
    await sam.setViewportSize({ width: 320, height: 568 });
    check("fresh phone: the yes is there without scrolling, at 320 px too", wide && (await yes()));
    await sam.setViewportSize(PHONE.viewport);
    check("fresh phone: nothing has knocked before the yes", knocksOf() === 0 && !sam.url().includes("#"));
    await sam.press('[data-action="join-yes"]');
    await sam.see('[data-screen="name"]');
    await sam.shot("a5-door-name");
    await sam.locator(".name-input").fill("Sam");
    t.knocks[0].helper.disconnect();
    await sam.gone('[data-screen="name"]');
    await t.knocks[0].helper.reconnect();
    await sam.see('[data-screen="name"]', 40000);
    check("name: what was typed is still there after the connection was gone", (await sam.locator(".name-input").inputValue()) === "Sam");
    await sam.press('[data-action="name-ok"]');
    await sam.see('[data-screen="door"][data-state="waiting"]');
    const door = await sam.text('[data-screen="door"]');
    check("door: it says what the host has to do", door.includes("Knock, knock\u2026") && door.includes("They have to open Melange on it") && t.knocks[0]?.name === "Sam");
    await sam.press('[data-action="tell"]');
    const told = await sam.sent();
    check("door: Tell them you're here sends a sentence, and no link", told.text === "I'm at the door of your phone party! Open Melange on your phone to let me in."
      && !told.url && !/[#/]/.test(told.text));
    await sam.see("[data-said]");
    check("door: it fits", await sam.fits("a5-door-waiting"));

    // -------- two more at once, one in an iPhone's tab
    const mia = await open({ userAgent: IPHONE }), leo = await open();
    await Promise.all([mia.goto(link), leo.goto(link)]);
    await mia.see('[data-landing="party"]');
    check("iPhone tab: the same page, nothing to install first", !/Home Screen/.test(await mia.text("main")));
    await mia.shot("a5-join-the-party-iphone-tab");
    await Promise.all([mia.press('[data-action="join-yes"]'), leo.press('[data-action="join-yes"]')]);
    await until(() => t.knocks.length === 3 && t.knocks.every((g) => g.online), "three at the door", 40000);
    check("door: three phones get a room each", new Set(t.knocks.map((g) => g.helper.room)).size === 3);
    await mia.see('[data-screen="name"]');
    await mia.locator(".name-input").fill("Mia");
    await mia.press('[data-action="name-ok"]');
    await mia.see('[data-state="waiting"]');
    await mia.shot("a5-door-waiting-iphone-tab");
    await leo.see('[data-screen="name"]');
    await leo.press('[data-action="name-skip"]');
    await leo.see('[data-state="waiting"]');
    const seat = (name) => t.knocks.find((g) => g.name === name).seat;

    // -------- let in, refused
    await say(t, { type: "seat.admit", seat: seat("Sam") });
    await sam.see('[data-screen="table"]');
    check("let in: the table", /You're in, Sam!/i.test(await sam.text('[data-screen="table"]')) && (await sam.text(".way-count")) === "2 of 4");
    const knocked = knocksOf();
    await sam.again(link);
    await sam.press('[data-action="join-yes"]');
    await sam.see('[data-screen="table"]');
    check("the link again: the seat it has, and no second knock", knocksOf() === knocked && t.guests.length === 1);
    await say(t, { type: "seat.admit", seat: seat("Mia") });
    await mia.see('[data-screen="table"]');
    check("let in, in an iPhone's tab", true);
    await say(t, { type: "seat.remove", seat: seat("") });
    await leo.see('[data-screen="visit-over"]');
    check("refused: told kindly", (await leo.text('[data-screen="visit-over"]')).includes("The host didn't let you in this time."));
    await leo.shot("door-refused-while-waiting");
    await leo.again(link);
    await leo.press('[data-action="join-yes"]');
    await leo.see('[data-screen="door"][data-state="no"]', 40000);
    check("refused: the link again says the same, and offers no other try", (await leo.text('[data-screen="door"]')).includes("The host didn't let you in this time.") && !(await leo.has('[data-action="door-again"]')));
    check("refused: nothing of the app lies over the page", !(await leo.has("#juice")));
    await leo.shot("door-refused");

    // -------- a phone with a PC of its own
    const own = await startFakeHelper({ relay, appUrl: app.url, log: (m) => logs.push(`own: ${m}`) });
    stops.push(own.stop);
    Object.assign(own, { game: "menu", controller: false });
    const pia = await open();
    await pia.goto(own.link);
    await pia.see('[data-screen="status"]');
    await pia.waitForTimeout(700);   // the PC's change to the phone's own join token
    await pia.again(link);
    await pia.see('[data-landing="party"]');
    check("own PC: it stays as it is, and the page says so", (await pia.text("[data-own]")) === "Your own PC stays just as it is.");
    await pia.shot("a5-join-the-party-own-pc");
    await pia.press('[data-action="join-no"]');
    await pia.see('[data-screen="status"]');
    check("own PC: No thanks is the own PC again", t.knocks.length === 0);
    await pia.again(link);
    await pia.press('[data-action="join-yes"]');
    await pia.see('[data-screen="name"]');
    await pia.press('[data-action="name-skip"]');
    await pia.see('[data-state="waiting"]');
    check("own PC: a way back while waiting", await pia.has('[data-action="own-pc"]'));
    await say(t, { type: "seat.admit", seat: t.knocks[0].seat });
    await pia.see('[data-screen="table"]');
    check("no name: told which player", /You're in!/i.test(await pia.text(".way-head")) && (await pia.text("[data-label]")) === `You're Player ${t.guests[2].seat + 1} until you add a name.`);

    // -------- full, another PC, closed
    const late = await open();
    await late.goto(link);
    await late.press('[data-action="join-yes"]');
    await late.see('[data-screen="door"][data-state="full"]', 40000);
    check("full: told so, with another try", (await late.text('[data-screen="door"]')).includes("That party is full right now.") && (await late.has('[data-action="door-again"]')));
    await late.shot("door-full");

    const other = await table();
    await say(other, { type: "seat.door", open: true });
    await pia.again(partyLink(other));
    await pia.see("[data-replaces]");
    check("at another PC: it says that this one is left", (await pia.text("[data-replaces]")) === "You leave the game you're in now.");
    await pia.shot("a5-join-the-party-at-another-pc");

    await say(t, { type: "seat.remove", seat: t.guests[2].seat });
    await late.press('[data-action="door-again"]');
    await late.see('[data-screen="name"]');
    await t.giveUp(t.knocks[0]);
    await late.see('[data-screen="visit-over"]');
    const gaveUp = await late.text('[data-screen="visit-over"]');
    check("place given to others: told kindly, not as a refusal", gaveUp.includes("Others were waiting too") && !gaveUp.includes("let you in"));
    check("place given to others: it fits", await late.fits("door-place-given-up"));
    t.rest(600);
    await late.again(link);
    await late.press('[data-action="join-yes"]');
    await late.see('[data-screen="door"][data-state="resting"]', 40000);
    const rests = await late.text('[data-screen="door"]');
    check("the door rests: told so, what else there is, and another try", rests.includes("the door is resting") && rests.includes("one-phone code") && (await late.has('[data-action="door-again"]')));
    check("the door rests: it fits", await late.fits("door-resting"));
    t.rest(0);
    await late.press('[data-action="door-again"]');
    await late.see('[data-screen="name"]', 40000);
    check("place given to others: the link knocks again", t.knocks.length === 1);
    await t.closeDoor("time");
    await late.see('[data-screen="visit-over"]');
    check("closed while waiting: told so", (await late.text('[data-screen="visit-over"]')).includes("That party is over. Ask for a new link."));
    await late.shot("door-closed-while-waiting");
    const after = await open();
    await after.goto(link);
    await after.press('[data-action="join-yes"]');
    await after.see('[data-screen="door"][data-state="over"]', 40000);
    check("closed: the link is over, and there is no other try", !(await after.has('[data-action="door-again"]')));
    await after.shot("door-over");
    await after.press('[data-action="door-leave"]');
    await after.see('[data-screen="connect"]');
    check("closed: OK leaves", true);
  });

  await part("old app", async () => {
    const t = await table();
    await say(t, { type: "seat.door", open: true });
    const page = await open();
    // The relay's own refusal: what this phone says it speaks is changed on the way.
    let changed = 0;
    await page.routeWebSocket(/^ws:/, (ws) => {
      const server = ws.connectToServer();
      ws.onMessage((m) => {
        const to = typeof m === "string" ? m.replace(/"v":\s*1\b/, '"v":99') : m;
        if (to !== m) changed++;
        server.send(to);
      });
    });
    await page.goto(partyLink(t));
    await page.press('[data-action="join-yes"]');
    await page.see('[data-screen="door"][data-state="old"]');
    const words = await page.text('[data-screen="door"]');
    check("old app: it says to update, not that the door is busy", changed > 0 && /update/i.test(words) && !/busy/.test(words) && (await page.has('[data-action="door-again"]')));
    await page.shot("door-old-app");
    const before = changed;
    await page.press('[data-action="door-again"]');
    await until(() => changed > before, "another try");
    await page.see('[data-screen="door"][data-state="old"]');
    check("old app: Update now opens the same link again, without a second question", true);
  });

  await part("table", async () => {
    const t = await table();
    await say(t, { type: "seat.door", open: true });
    const come = async (name, options) => {
      const page = await open(options);
      await page.goto(partyLink(t));
      await page.press('[data-action="join-yes"]');
      await page.see('[data-screen="name"]');
      await page.locator(".name-input").fill(name);
      await page.press('[data-action="name-ok"]');
      await page.see('[data-state="waiting"]');
      await say(t, { type: "seat.admit", seat: t.knocks.find((g) => g.name === name).seat });
      await page.see('[data-screen="table"]');
      return page;
    };
    const sam = await come("Sam"), mia = await come("Mia", { userAgent: IPHONE }), [g1, g2] = t.guests;
    check("table: no cards dealt, no question", !(await sam.has(".way-deal")));
    await sam.shot("a6-table-no-cards");
    const cards = [{ worms: 4, opponents: 0 }, { worms: 3, opponents: 1 }, { worms: 2, opponents: 2 }].map((c) => ({ map: "", mode: "", skill: 2, ...c }));
    const [dealt, why] = await say(t, { type: "table.deal", cards, pick: 0, out: [] });
    check("table: the host deals", dealt, why);
    await sam.see('[data-action="wish-1"]');
    const words = await sam.text('[data-screen="table"]');
    check("table: the host, me and the other one", words.includes("Which one would you like?") && words.includes("The host has the last word.") && words.includes("Not ready yet")
      && (await sam.locator(".way-seat:not(.empty) b").allInnerTexts()).join() === "Host,You,Mia");
    check("table: nothing is picked for me", !(await sam.has('.way-deal [aria-pressed="true"]')));
    await sam.press('[data-action="wish-1"]');
    await until(() => g1.wish === 1, "the wish");
    await sam.see('[data-action="wish-1"][aria-pressed="true"]');
    await until(() => mia.has('[data-action="wish-1"] [data-votes="1"]'), "the dot on the other phone");
    check("table: a wish is a dot on every phone", !(await mia.has('[data-action="wish-1"][aria-pressed="true"]')));
    await sam.press('[data-action="wish-2"]');
    await until(() => g1.wish === 2, "the other wish");
    await sam.press('[data-action="wish-2"]');
    await until(() => g1.wish === -1, "no wish");
    check("table: it moves, and is taken back", true);
    await sam.press('[data-action="wish-1"]');
    await sam.press('[data-action="im-ready"]');
    await until(() => g1.ready, "ready");
    await mia.see('[data-place="1"][data-tone="ready"]');
    check("table: ready, here and on the other phone", (await sam.text('[data-action="im-ready"]')) === "Ready!" && (await sam.locator('[data-action="im-ready"]').getAttribute("aria-pressed")) === "true");
    check("table: it fits", await sam.fits("a6-table"));
    await sam.press('[data-action="im-ready"]');
    await until(() => !g1.ready, "not ready");
    check("table: ready is taken back", true);

    await sam.press('[data-action="bring"]');
    await sam.see('[data-screen="invite"] .qr');
    await sam.press('[data-action="send-link"]');
    const brought = await sam.sent();
    check("bring someone: the party's link", brought.url === partyLink(t) && brought.text === PARTY_TEXT);
    check("bring someone: it fits", await sam.fits("a6-bring-someone"));
    // A PC that would have its guests hand on a page of its own.
    const real = partyLink(t), evil = real.replace(app.url, "https://melange.example");
    t.forged = { link: evil, qr: qrRows(evil) };
    t.tell();
    await sam.waitForTimeout(500);   // the message is there; nothing on the screen may change by it
    await sam.press('[data-action="send-link"]');
    const forged = await sam.sent();
    check("bring someone: the link is this app's own, whatever the PC says", evil !== real && partyLink(t) === evil && forged.url === real && !JSON.stringify(forged).includes("melange.example"));
    check("bring someone: and so is the code a camera reads", (await scan(sam)) === real);
    t.forged = null;
    t.tell();
    await sam.press('[data-action="invite-done"]');
    await sam.gone('[data-screen="invite"]');

    await say(t, { type: "table.deal", cards, pick: 0, out: [g2.seat] });
    await mia.see("[data-sits-out]");
    check("sits out: told so, and nothing to be ready for", (await mia.text("[data-sits-out]")) === "You sit this one out. You can watch." && !(await mia.has('[data-action="im-ready"]')));
    await mia.shot("a6-sits-out");
    await say(t, { type: "table.deal", cards, pick: 0, out: [] });
    await mia.see('[data-action="im-ready"]');

    // -------- "Here we go!", first one that fails
    Object.assign(t, { loadMs: 4000, failLoad: "The game did not start the match." });
    const go = { type: "local.start", ...cards[1], guests: [g1.seat, g2.seat] };
    check("start: the PC takes it", (await say(t, go))[0]);
    await Promise.all([sam.see('[data-screen="starting"]'), mia.see('[data-screen="starting"]')]);
    const starting = await sam.text('[data-screen="starting"]');
    check("start: Here we go! on every phone", starting.includes("Here we go!") && starting.includes("3 worms each \u00b7 1 computer team") && starting.includes("That's you") && (await sam.locator(".way-who li").count()) === 3);
    check("start: an iPhone's tab is told to stay open", /Keep this page open/.test(await mia.text('[data-screen="starting"]')) && !/Keep this page open/.test(starting));
    await sam.shot("a7-here-we-go");
    await Promise.all([sam.see('[data-screen="table"]'), mia.see('[data-screen="table"]')]);
    check("start failed: the table again, on every phone", !(await sam.has('[data-screen="starting"]')) && !(await mia.has('[data-screen="starting"]')));
    Object.assign(t, { loadMs: 1500, failLoad: "" });
    await say(t, go);
    await sam.see('[data-screen="starting"]');
    await sam.see(".banner");
    check("start: the match, when it is there", !(await sam.has('[data-screen="starting"]')));
    t.end();
    await sam.see('[data-screen="table"]');
    check("after the match: the table again", true);
    await t.closeDoor();
    await sam.gone('[data-action="bring"]');
    check("bring someone: gone with the door", true);
  });

  await part("chat", async () => {
    const t = await table(), CARD = '[data-card="table-talk"]';
    await say(t, { type: "seat.door", open: true });
    const knocks = async (name, options) => {
      const page = await open(options);
      await page.goto(partyLink(t));
      await page.press('[data-action="join-yes"]');
      await page.see('[data-screen="name"]');
      await page.locator(".name-input").fill(name);
      await page.press('[data-action="name-ok"]');
      await page.see('[data-state="waiting"]');
      return page;
    };
    const letIn = async (page, name) => {
      await say(t, { type: "seat.admit", seat: t.knocks.find((g) => g.name === name).seat });
      await page.see('[data-screen="table"]');
    };
    const says = (page, s, re) => until(async () => re.test(await page.locator(s).allInnerTexts().then((all) => all.join("|")).catch(() => "")), `${re} in ${s}`);
    const ann = await open();
    await ann.goto(t.owner.link);
    await ann.see(".clubhouse");
    if (await ann.has('[data-action="howto-skip"]')) await ann.press('[data-action="howto-skip"]');
    await ann.press('[data-action="open-party"]');
    const sam = await knocks("Sam");
    await letIn(sam, "Sam");
    await sam.press(`${CARD} [data-line="tea"]`);
    await says(ann, `${CARD} li`, /Sam:\s*One sec, tea\./);
    const mia = await knocks("Mia", { userAgent: IPHONE });
    const robin = await knocks("Robin");
    await letIn(mia, "Mia");
    await mia.see(CARD);
    check("chat: somebody who is let in sees nothing from before", !(await mia.has(`${CARD} li`)));
    await mia.press(`${CARD} [data-action="talk-write"]`);
    await mia.locator(".talk-write input").fill("hello all");
    await mia.press('[data-action="talk-send"]');
    await Promise.all([ann, sam].map((p) => says(p, `${CARD} li`, /Mia:\s*hello all/)));
    await ann.press(`${CARD} [data-line="go-easy"]`);
    await Promise.all([sam, mia].map((p) => says(p, `${CARD} li`, /Host:\s*Go easy on me\./)));
    check("chat: three phones hear each other, each by name, the host as Host", (await sam.locator(`${CARD} li`).count()) === 3 && (await mia.locator(`${CARD} li`).count()) === 2);
    const words = await robin.text("main");
    check("chat: at the door there is nothing of it", !(await robin.has(`${CARD}, [data-action="talk-peek"]`)) && !/hello all|Go easy|One sec/.test(words));
    check("chat: the guest's table with it fits", await sam.fits("a6-chat"));

    await sam.press(`${CARD} [data-action="talk-menu"]`);
    await sam.press('[data-action="talk-mute"][data-friend="Mia"]');
    await says(sam, `${CARD} li`, /Mia said something/);
    check("chat: a mute is on that phone only", (await ann.locator(`${CARD} li`).allInnerTexts()).some((l) => /Mia:\s*hello all/.test(l)));
    await sam.press(`${CARD} [data-action="talk-menu"]`);

    // A lost connection: what was said meanwhile is there afterwards, and the mute too.
    const g = t.guests.find((x) => x.name === "Sam");
    g.helper.disconnect();
    await until(() => !g.online || sam.has('[data-screen="table"]').then((here) => !here), "Sam to be away");
    await ann.press(`${CARD} [data-line]`);
    await g.helper.reconnect();
    await until(async () => (await sam.locator(`${CARD} li`).count()) === 4, "what Sam missed");
    check("chat: back after a lost connection, with what was missed and who is muted", (await sam.locator(`${CARD} li`).allInnerTexts()).some((l) => /Mia said something/.test(l)));

    await mia.press('[data-action="leave-seat"]');
    await mia.press('[data-action="confirm-leave"]');
    await until(() => t.guests.length === 1, "Mia to leave");
    await mia.gone(CARD);
    await ann.see(`${CARD} li.gone`);
    check("chat: one leaves: her words stay for the others, and nothing of it on her phone", /Mia:\s*hello all/.test(await ann.text(`${CARD} li.gone`)) && !/hello all/.test(await mia.text("body")));
    // A PC that sends it to the door all the same: the phone takes none of it.
    const door = t.knocks.find((x) => x.name === "Robin");
    door.helper.push({ type: "chat", table: "x", peers: 2, items: [{ n: 900, from: 1_000_001, seat: 0, name: "", k: "text", x: "not for the door" }] });
    await robin.waitForTimeout(400);
    check("chat: and still nothing at the door, whatever the PC sends there", !(await robin.has(CARD)) && !/not for the door/.test(await robin.text("body")) && (await robin.has('[data-state="waiting"]')) && !door.helper.received.some((m) => m.type === "chat.send"));
    await ann.shot("a6-chat-host");
  });

  await part("older PC", async () => {
    const t = await table({ old: true }), push = t.owner.push;
    const code = new Promise((ok) => { t.owner.push = (m) => { if (m.code) ok(m.code.link); return push(m); }; });
    await say(t, { type: "seat.invite", id: "1" });
    const sam = await open();
    await sam.goto(await code);
    await sam.press('[data-action="join-yes"]');
    await sam.see('[data-screen="name"]');
    await sam.press('[data-action="name-skip"]');
    await sam.see('[data-screen="waiting-room"]');
    check("older PC: the waiting room, as it was", !(await sam.has('[data-screen="table"]')));
    await sam.shot("a6-older-pc");
  });

  await part("lobby link", async () => {
    const t = await table({ lobby: true }), lobby = `${app.url}/#p=4&l=109775241234567890`;
    // -------- no PC
    const nobody = await open();
    await nobody.goto(lobby);
    await nobody.see('[data-landing="lobby"]');
    const none = await nobody.text("main");
    check("no PC: what it takes, and no Join", none.includes("This one needs your own PC") && none.includes("press Connect phone, then tap the link again.") && !(await nobody.has('[data-action="landing-yes"]')));
    await nobody.press('[data-action="ask-party"]');
    const asked = await nobody.sent();
    check("no PC: asks the friend for a phone party, with no link", asked.text === "I don't have the game on a PC. Can you start a phone party instead? Then I can play from my phone." && !asked.url);
    await nobody.press('[data-action="copy-invite"]');
    check("no PC: Copy invite is the link again", (await nobody.sent()).copied === lobby);
    check("no PC: it fits", await nobody.fits("b3-no-pc"));
    const tab = await open({ userAgent: IPHONE });
    await tab.goto(lobby);
    await tab.see('[data-card="copy-invite"]');
    const where = await tab.text('[data-card="copy-invite"]');
    await tab.press('[data-action="copy-invite"]');
    check("iPhone tab: where Melange for the PC lives, and Copy invite", where.includes("On an iPhone") && where.includes("Home Screen") && (await tab.sent()).copied === lobby);
    await tab.shot("b3-iphone-tab");

    // -------- a PC that is on
    const ann = await open();
    await ann.goto(t.owner.link);
    await ann.see(".clubhouse");
    await ann.waitForTimeout(700);
    await ann.again(lobby);
    await ann.see('[data-pc="on"]');
    const ask = await ann.text("main");
    check("PC on: asked, with the PC's light on", ask.includes("Join with your PC?") && ask.includes("This works between Steam friends."));
    check("PC on: it fits", await ann.fits("b2-pc-on"));
    check("PC on: the PC is asked nothing before the yes", t.joins.length === 0);
    await ann.press('[data-action="landing-yes"]');
    await until(() => t.joins.length === 1, "lobby.join");
    await ann.see('[data-lobby="joined"]');
    check("PC on: at the lobby, the host by name", t.joins[0] === "109775241234567890" && /At the lobby/i.test(await ann.text('[data-lobby="joined"]')) && (await ann.has('[data-member="Ben"]')) && !(await ann.has('[data-screen="lobby-wait"]')));
    check("friend: next time with one tap, while the switch is off", (await ann.text('[data-card="next-time"]')).includes("Next time, invite each other with one tap."));
    check("friend: the lobby fits", await ann.fits("b1-friend"));

    // -------- off, then on
    t.sayLobby({ state: "none", members: [] });
    t.owner.disconnect();
    await ann.again(lobby);
    await ann.see('[data-pc="off"]');
    await ann.shot("b2-pc-off");
    await ann.press('[data-action="landing-yes"]');
    await ann.see('[data-screen="lobby-wait"][data-state="pc-off"]');
    check("PC off: it waits", t.joins.length === 1);
    await ann.shot("b2-waiting-for-the-pc");
    await t.owner.reconnect();
    await until(() => t.joins.length === 2, "lobby.join once the PC is there", 40000);
    await ann.see('[data-lobby="joined"]');
    check("PC off: in as soon as it answers", true);

    // -------- Join with invite
    t.sayLobby({ state: "none", members: [], note: "" });
    await ann.see('[data-action="open-friends"]');
    if (!(await ann.has('[data-card="friends"]'))) await ann.press('[data-action="open-friends"]');
    await ann.press('[data-action="join-with-invite"]');
    await ann.see('[data-screen="paste-invite"]');
    await ann.locator("#invite-link").fill("https://example.com/");
    await ann.press('[data-screen="paste-invite"] .primary');
    await ann.see('[data-screen="paste-invite"] .error');
    check("Join with invite: something else is not one", (await ann.text('[data-screen="paste-invite"]')).includes("That isn't an invite"));
    await ann.shot("b3-join-with-invite");
    await ann.locator("#invite-link").fill(lobby);
    await ann.press('[data-screen="paste-invite"] .primary');
    await ann.see('[data-action="landing-yes"]');
    check("Join with invite: the same question as the link's", true);
    await ann.press('[data-action="landing-no"]');

    // -------- the host's lobby
    await ann.see('[data-action="open-net"]');
    await ann.press('[data-action="open-net"]');
    await ann.see('[data-lobby="hosting"]');
    const card = await ann.text('[data-card="invite-friends"]');
    check("host: a code, a link, and what it takes", ["Show a code", "Send a link", "Everyone here needs the game on their own PC, and to be your Steam friend."].every((w) => card.includes(w))
      && (await ann.locator('[data-action="start"]').isDisabled()));
    await ann.press('[data-card="invite-friends"] [data-action="send-link"]');
    const sent = await ann.sent();
    check("host: the share text", sent.text === NET_TEXT && sent.url === lobby);
    t.sayLobby({ members: [{ name: "Jo", ready: true, you: true, host: true }, { name: "Ben", ready: false, you: false, host: false }] });
    await ann.see("text=Waiting for Ben to be ready.");
    check("host: the lobby fits", await ann.fits("b1-host"));
    await ann.press('[data-action="show-code"]');
    await ann.see('[data-way="net"] .qr');
    check("host: the sheet fits", await ann.fits("a3-net"));
    await ann.press('[data-action="invite-done"]');
    await ann.press('[data-action="party-instead"]');
    await ann.see('[data-screen="confirm-party"]');
    await ann.shot("b1-party-instead");
    const opened = ann.waitForEvent("load");
    await ann.press('[data-action="confirm-party"]');
    await opened;
    await ann.see('[data-screen="party"]');
    check("host: a phone party instead closes the lobby, and opens the party screen", t.lobby.state === "none" && !(await ann.has("[data-lobby]")));
  });

  await part("sheet", async () => {
    buildStage();
    const stage = await serve(stageDir), page = await open();
    stops.push(stage.close);
    await page.goto(stage.url);
    const link = `${app.url}/#p=3&r=x&g=1`, one = `${app.url}/#p=2&r=y&g=1`, last = () => page.evaluate(() => JSON.stringify(window.called.at(-1)));
    const seat = (n, name, online) => ({ seat: n, name, label: name, online, playing: false, ready: false, wish: -1 });
    const base = { max: 3, can: true, doors: true, list: [seat(1, "Sam", true)], code: { link: one, qr: qrRows(one), msLeft: 280000, at: 0 },
      party: { link, qr: qrRows(link), msLeft: 4e7, at: 0, knocks: [], closed: "" } };
    const sheet = async (way, view) => {
      await page.evaluate(([w, v]) => {
        for (const part of [v.seats?.code, v.seats?.party]) if (part) part.at = Date.now();
        window.sheet(w, v);
      }, [way, view]);
      await page.see('[data-screen="invite"]');
      return page.text('[data-screen="invite"]');
    };
    const party = (patch = {}) => sheet("party", { seats: { ...base, ...patch }, seatAsk: null, doorAsk: null, guest: null });
    const all = (words, ...said) => said.every((w) => words.includes(w));

    let words = await party({ list: [seat(1, "Sam", true), seat(2, "Mia", false)] });
    check("sheet: a party's words", all(words, "In the room? Scan this.", "One phone, straight in. A new code follows.", "Send a link",
      "One link for everybody. Each one knocks, and you say yes. It works until you close the party.", "Still on your list. In as soon as they open Melange."));
    check("sheet: a camera reads the one-phone code", (await scan(page)) === one);
    await page.press('[data-action="send-link"]');
    const sent = await page.sent();
    check("sheet: the party's share text", sent.text === PARTY_TEXT && sent.url === link);
    await page.see("text=Sent. You'll hear a knock.");
    check("sheet: it fits", await page.fits("a3-party"));
    await page.press('[data-action="remind"]');
    const remind = await page.sent();
    check("sheet: Remind is the app's address, with no secret", remind.text === "We're playing Melange. Open it:" && !remind.url.includes("#"));
    await page.evaluate(() => { navigator.share = undefined; });
    await page.press('[data-action="send-link"]');
    await page.see("text=Copied. Paste it into a message.");
    check("sheet: no share sheet: text and link are copied", (await page.sent()).copied === `${PARTY_TEXT} ${link}`);
    await page.shot("a3-party-copied");

    words = await party({ list: [1, 2, 3].map((n) => seat(n, `P${n}`, true)), code: null });
    check("sheet: full", words.includes("That's everybody.") && !(await page.has('.qr, [data-action="send-link"]')));
    await page.shot("a3-party-full");
    for (const [why, says] of [["tries", "Too many tries with that link. Send a new one."], ["time", "That link has run out."]]) {
      words = await party({ party: { link: "", qr: [], msLeft: 0, at: 0, knocks: [], closed: why } });
      check(`sheet: the door closed by itself: ${why}`, words.includes(says) && (await page.has('[data-action="new-link"]')));
      await page.shot(`a3-party-closed-${why}`);
    }
    await page.press('[data-action="new-link"]');
    check("sheet: New link opens the door again", (await last()) === '["seatDoor",true]');
    await party({ code: null, party: null });
    check("sheet: before the PC has answered, nothing can be sent", await page.locator('[data-action="send-link"]').isDisabled());
    await page.shot("a3-party-getting");
    words = await party({ doors: false, party: null });
    check("sheet: a PC without doors: the one-phone link, called that", words.includes("It's for one phone"));
    await page.shot("a3-party-older-pc");

    const friends = [["Sam", true, true], ["Mia", true, false], ["Leo", false, false]].map(([name, online, inGame], id) => ({ id, name, online, inGame, mute: false }));
    const lobbyLink = `${app.url}/#p=4&l=1`;
    const lobby = { state: "hosting", host: true, max: 4, links: true, members: [{ name: "Jo", you: true, host: true, ready: true }], invites: [{ friend: 2, state: "sent" }], link: { link: lobbyLink, qr: qrRows(lobbyLink) } };
    const net = (patch, social = { on: true, friends }) => sheet("net", { lobby: { ...lobby, ...patch }, social });
    words = await net({});
    check("sheet: a network game's words", all(words, "Next to you? Scan this.", "It opens the invite on their phone.", "For Steam friends who have the game. Their PC joins when they tap it.", "In the game now", "Online"));
    await page.press('[data-action="invite"][data-friend="Sam"]');
    check("sheet: Invite invites", (await last()) === '["invite",0]');
    check("sheet: a network game's fits", await page.fits("a3-net-friends"));
    words = await net({}, { on: true, friends: [] });
    check("sheet: no friends yet", words.includes("Friends you have played with show up here."));
    await page.shot("a3-net-no-friends");
    words = await net({ members: [1, 2, 3, 4].map((n) => ({ name: `P${n}`, you: n === 1, host: n === 1, ready: true })) }, { on: false, friends: [] });
    check("sheet: the lobby is full", words.includes("The lobby is full.") && !(await page.has(".qr")));
    await page.shot("a3-net-full");

    for (const [state, says, again] of [["knocking", "The host is asked to let you in.", false], ["pc-off", "The PC isn't on right now. This page knocks as soon as it is.", false], ["busy", "The door is busy. Tap the link again in a moment.", true]]) {
      await page.evaluate(([s, a]) => window.landing({ kind: "door", state: s }, a), [state, again]);
      await page.see(`[data-state="${state}"]`);
      check(`door: ${state}`, (await page.text('[data-screen="door"]')).includes(says) && (await page.has('[data-action="door-again"]')) === again);
      await page.shot(`door-${state}`);
    }
  });
  app.close();
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { startRelay } = await import("../../../relay/test/start.mjs");
  const [dist, port, shots = "web/phone/test/out/shots-links"] = process.argv.slice(2);
  let failed = 0;
  const errors = [];
  const relay = await startRelay({ port: Number(port) });
  const browser = await chromium.launch({ channel: "msedge", headless: true });
  try {
    await linksTests({
      browser, relay: relay.url, dist, shots, phone: { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true },
      check: (name, ok, detail = "") => { if (!ok) failed++; console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`); },
      watch: (page) => { page.on("pageerror", (e) => errors.push(e.message)); page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); }); return page; },
    });
  } finally {
    await browser.close();
    relay.stop();
  }
  if (errors.length) { failed++; console.log(`FAIL no script or console errors ${errors.join(" | ")}`); }
  console.log(failed ? `links: ${failed} FAILED` : "links: passed");
  process.exit(failed ? 1 : 0);
}
