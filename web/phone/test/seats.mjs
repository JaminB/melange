// Several phones at one PC (protocol section 15), with real browsers: the first player lets others in with a code, they play
// a match together, and a visit leaves the visiting phone's own PC as it was. Run by e2e.mjs, or alone:
//   node web/phone/test/seats.mjs <built app folder> <relay port> [<screenshot folder>]
import { mkdirSync } from "node:fs";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
import jsQR from "jsqr";
import { chromium } from "playwright-core";
import { serve, startFakeHelper, startTable } from "./fake-helper.mjs";
import { pushStub, setVisible } from "./push-stub.mjs";

const IPHONE = "Mozilla/5.0 (iPhone; CPU iPhone OS 17_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Mobile/15E148 Safari/604.1";

export async function seatsTests({ browser, relay, dist, shots, check, watch, phone: PHONE, pushes }) {
  mkdirSync(shots, { recursive: true });
  const app = await serve(dist), logs = [];
  const table = await startTable({ relay, appUrl: app.url, log: (m) => logs.push(m), actMs: 700 });
  const own = await startFakeHelper({ relay, appUrl: app.url, log: (m) => logs.push(`own: ${m}`) });
  Object.assign(own, { game: "menu", controller: false });
  const contexts = [];
  const open = async (options = {}) => {
    const context = await browser.newContext({ ...PHONE, ...options });
    contexts.push(context);
    await context.addInitScript(() => {   // the share sheet and the clipboard, as the tests see them
      window.shared = [];
      navigator.share = async (what) => void window.shared.push(what);
      window.awake = false;
      Object.defineProperty(navigator, "wakeLock", { configurable: true, value: { request: async () => {
        window.awake = true;
        return { released: false, async release() { this.released = true; window.awake = false; } };
      } } });
      Object.defineProperty(navigator, "clipboard", { configurable: true, value: { writeText: async (text) => void window.shared.push({ copied: text }) } });
    });
    if (options.push) await context.addInitScript(pushStub, pushes.origin);
    return dress(watch(await context.newPage()));
  };
  /** The same phone, with the app opened again. */
  const reopen = async (page) => {
    const again = dress(watch(await page.context().newPage()));
    await again.goto(app.url);
    return again;
  };
  const dress = (page) => Object.assign(page, {
      see: (s, timeout = 15000) => page.locator(s).first().waitFor({ state: "visible", timeout }),
      gone: (s, timeout = 15000) => page.locator(s).first().waitFor({ state: "detached", timeout }),
      has: (s) => page.locator(s).count().then((n) => n > 0),
      text: (s) => page.locator(s).first().innerText(),
      press: (s) => page.locator(s).first().tap(),
      shot: async (name, full = false) => { await page.waitForTimeout(500); await page.screenshot({ path: join(shots, `${name}.png`), fullPage: full }); },
      narrow: () => page.evaluate(() => document.documentElement.scrollWidth <= innerWidth),
      saved: (name) => page.evaluate((name) => new Promise((ok, no) => {
        const r = indexedDB.open(name);
        r.onerror = () => no(r.error);
        r.onsuccess = () => {
          const db = r.result;
          if (!db.objectStoreNames.contains("kv")) { db.close(); return ok(null); }
          const g = db.transaction("kv").objectStore("kv").get("saved");
          g.onsuccess = () => { db.close(); ok(g.result?.paired ?? null); };
        };
      }), name),
  });
  const until = async (what, label) => {
    for (let i = 0; i < 150; i++) { if (await what()) return; await new Promise((r) => setTimeout(r, 100)); }
    throw new Error(`timed out waiting for ${label}`);
  };
  /** A guest's link from the Camera: asked about once, and nothing is connected to before the yes. */
  const come = async (page, link) => {
    await page.goto(link);
    await page.see('[data-screen="join-ask"]');
    await page.press('[data-action="join-yes"]');
  };
  const turnOf = async (page) => {   // the whole of one's own turn, as the plan stands
    await page.see('.banner.yours[data-phase="ordering"]');
    await page.see('[data-action="to-brain"][data-order="ok"]');
    await page.press('[data-action="to-brain"]');
    await page.press('[data-square="e2"]');
    await page.press('[data-square="e4"]');
    await page.press('[data-action="play"]');
    await page.see('[data-screen="result"]', 20000);
    await page.gone('[data-juice="reveal"]');
  };
  let ann, sam;
  try {
    // -------- the first player: nothing but a small card until somebody is let in
    ann = await open();
    await ann.goto(table.owner.link);
    await ann.see('[data-card="players"]');
    await ann.press('[data-action="howto-skip"]');
    check("seats: playing alone looks as before, with one way to add somebody", /Play on your own/.test(await ann.text('[data-card="local"]'))
      && (await ann.has('[data-action="add-player"]')) && !(await ann.has("[data-seat]")));
    await ann.shot("01-home-add-a-player");

    // -------- a phone with a PC of its own
    sam = await open(pushes ? { push: true, permissions: ["notifications"] } : {});
    await sam.goto(own.link);
    await sam.see('[data-screen="status"]');
    await until(async () => (await sam.saved("melange-phone"))?.j !== undefined && own.received.length > 2, "the phone's own PC");
    await sam.waitForTimeout(700);   // the PC's change to the phone's own join token
    const ownRoom = (await sam.saved("melange-phone")).r;

    // -------- the code
    await ann.press('[data-action="add-player"]');
    await ann.see('[data-screen="add-player"] .qr');
    const link = await (async () => { await ann.press('[data-action="seat-share"]'); return ann.evaluate(() => window.shared.at(-1).url); })();
    check("seats: the link is a guest's", /#p=2&.*&g=1$/.test(link) && link.startsWith(app.url));
    const seen = await ann.evaluate(() => new Promise((ok, no) => {
      const svg = document.querySelector(".qr").cloneNode(true), img = new Image();
      svg.setAttribute("xmlns", "http://www.w3.org/2000/svg"); svg.setAttribute("width", "480"); svg.setAttribute("height", "480");
      img.onerror = () => no(new Error("the code does not draw"));
      img.onload = () => {
        const c = document.createElement("canvas");
        c.width = c.height = 480;
        const x = c.getContext("2d");
        x.drawImage(img, 0, 0, 480, 480);
        ok([...x.getImageData(0, 0, 480, 480).data]);
      };
      img.src = `data:image/svg+xml,${encodeURIComponent(svg.outerHTML)}`;
    }));
    check("seats: a camera reads the same link from the code", jsQR(new Uint8ClampedArray(seen), 480, 480)?.data === link);
    const box = await ann.locator(".qr").boundingBox();
    check("seats: the code is big and the sheet fits the screen", box.width >= 300 && (await ann.narrow())
      && (await ann.evaluate(() => { const s = document.querySelector('[data-screen="add-player"]'); return s.scrollHeight <= s.clientHeight; })), `${box.width}`);
    await ann.shot("02-code");

    // -------- the guest: straight in, the name, the waiting room
    const heard = logs.length;
    await sam.goto(link);
    await sam.see('[data-screen="join-ask"]');
    await sam.waitForTimeout(800);
    check("join: a link opened from outside asks first, and connects to nothing", !logs.slice(heard).some((l) => l.startsWith("guest")) && (await sam.saved("melange-visit")) === null && !sam.url().includes("#"));
    await sam.shot("22-join-this-game");
    await sam.press('[data-action="join-no"]');
    await sam.see('[data-screen="status"]');
    check("join: No, and their own PC is there", (await sam.saved("melange-phone")).r === ownRoom && (await sam.saved("melange-visit")) === null);
    await come(sam, link);
    await sam.see('[data-screen="name"]');
    await ann.gone('[data-screen="add-player"]');
    await ann.see("[data-came-in]");
    check("seats: the code closes by itself when somebody is in", /Player 2 is in!/.test(await ann.text("[data-came-in]")));
    await ann.shot("03-somebody-is-in");
    await sam.shot("04-guest-name");
    await sam.locator(".name-input").fill("Sam");
    await sam.press('[data-action="name-ok"]');
    await sam.see('[data-screen="waiting-room"]');
    await ann.see('[data-came-in="Sam"]');
    check("seats: 'Sam is in!' on the first phone, 'You're in, Sam!' on the guest's", /Sam is in!/.test(await ann.text("[data-came-in]")) && /You're in, Sam!/.test(await sam.text('[data-screen="waiting-room"]')));
    check("guest: the address holds no secrets", !sam.url().includes("#"));
    check("guest: the screen stays on while waiting", await sam.evaluate(() => window.awake));
    const ownersThings = '[data-card="local"], [data-card="players"], [data-action="game-power"], [data-action="host"], [data-action="open-friends"], [data-action="settings"], [data-action="local-end"], [data-card="table-talk"]';
    check("guest: none of the first player's things", !(await sam.has(ownersThings)));
    await sam.shot("05-guest-waiting-room");
    await ann.shot("06-home-sam-is-in");
    await sam.press('[data-action="warm-up"]');
    await sam.see('[data-screen="warmup"] [data-screen="puzzle"]');
    check("guest: the warm-up works while waiting", true);
    await sam.press('[data-action="warm-done"]');

    // -------- back to their own PC and here again, with nothing scanned
    const paired = own.hellos.filter((h) => h.pair).length;
    await sam.press('[data-action="own-pc"]');
    await sam.see('[data-screen="status"]');
    await sam.see('[data-card="visit"]');
    check("guest: their own PC is as it was", (await sam.saved("melange-phone")).r === ownRoom && own.hellos.filter((h) => h.pair).length === paired && own.hellos.length > 1);
    await sam.shot("07-own-pc-with-a-visit");
    await sam.press('[data-action="to-visit"]');
    await sam.see('[data-screen="waiting-room"]');
    await sam.reload();
    await sam.see('[data-screen="waiting-room"]');
    check("guest: the app opens on the visit while there is one", /Sam/.test(await sam.text('[data-screen="waiting-room"] h1')));
    await until(() => table.guests[0]?.online, "the guest to be back");

    // -------- just the two of them
    await ann.press('[data-action="came-in-ok"]');
    await ann.press('[data-action="local-change"]');
    check("start: nobody else is a choice, and four teams the most", (await ann.locator('[data-pick^="opponents:"]').allInnerTexts()).join() === "Just us,1,2"
      && !(await ann.has('[data-pick^="skill:"]')));
    await ann.shot("08-play-together", true);
    await ann.press('[data-action="local-start"]');
    await ann.see('.banner.yours[data-phase="ordering"]');
    check("start: with the guest, and no opponents", table.starts[0].opponents === 0 && table.starts[0].guests.join() === String(table.guests[0].seat), JSON.stringify(table.starts[0]));
    await sam.see('[data-banner="other"]');
    const guest = table.guests[0].helper;
    await sam.see('[data-card="turn-order"]');
    check("turns: the other phone says whose it is", /Fremen's turn/.test(await sam.text(".banner")), await sam.text(".banner"));
    await turnOf(ann);
    const samSees = await sam.locator("#app").innerText();
    check("turns: nothing of one player's order or level on the other phone", !/Bazooka|Plan saved|Legend|Level \d/.test(samSees) && !(await sam.has('[data-graded], [data-screen="result"], .stop, .aim'))
      && guest.orders.length === 0 && guest.answers.length === 0);
    await sam.shot("09-guest-watches", true);
    table.next();
    await sam.see('.banner.yours[data-phase="ordering"]');
    await ann.see('[data-banner="other"]');
    await until(async () => /Sam's turn/.test(await ann.text(".banner")), "Sam's name on the first phone");
    check("turns: and by the guest's name on the first one", true);
    await ann.gone('[data-juice="line"]', 30000);
    await ann.shot("10-owner-in-sams-turn", true);
    await sam.shot("11-guest-turn");
    check("turns: the guest's order screen fits", await sam.evaluate(() => document.documentElement.scrollHeight <= innerHeight));
    await turnOf(sam);
    check("turns: the guest's move reached the PC over their own link", guest.answers[0]?.uci === "e2e4" && guest.orders.at(-1)?.weapon === "bazooka" && table.owner.answers.length === 1);
    table.next();
    await sam.see('[data-banner="other"]');
    if (pushes) {
      const before = pushes.got.length;
      await sam.press('[data-action="notify-yes"]');
      await sam.waitForTimeout(500);
      await setVisible(sam, false);
      await sam.waitForTimeout(300);
      guest.notify();
      await until(() => pushes.got.length > before, "the guest's nudge");
      check("turns: the guest's phone gets its own nudge, by its own room", pushes.got.length === before + 1);
      await setVisible(sam, true);
    }
    check("guest: nothing in the match ends it or touches the game", !(await sam.has(ownersThings)) && (await sam.has('[data-action="leave-seat"]')));
    check("layout: no sideways scrolling", (await sam.narrow()) && (await ann.narrow()));
    table.end();
    await sam.see('[data-screen="waiting-room"]');
    await ann.see('[data-card="local"]');

    // -------- an iPhone's browser tab: the owner's link explains how to install, a guest's just works
    const mia = await open({ userAgent: IPHONE });
    await mia.goto(app.url);
    await mia.see('[data-screen="install"]');
    await mia.shot("12-iphone-install");
    await ann.press('[data-action="add-player"]');
    await ann.see('[data-screen="add-player"] .qr');
    await ann.evaluate(() => { navigator.share = undefined; });
    await ann.press('[data-action="seat-share"]');
    await ann.see("[data-share-said]");
    const second = await ann.evaluate(() => window.shared.at(-1).copied);
    check("seats: with no share sheet the link is copied, and that is said", second !== link && /#p=2&.*&g=1$/.test(second) && /Copied/.test(await ann.text("[data-share-said]")));
    await come(mia, second);
    await mia.see('[data-screen="name"]');
    check("iphone: a guest's link works in the browser tab", true);
    await mia.press('[data-action="name-skip"]');
    await mia.see('[data-screen="waiting-room"]');
    check("guest: one with no name is told what the others see", /You're Player 3/.test(await mia.text("[data-label]")));
    check("iphone: with no PC of its own there is nothing to go back to, only Leave", !(await mia.has('[data-action="own-pc"]')) && (await mia.has('[data-action="leave-seat"]')));
    await mia.reload();
    await mia.see('[data-screen="waiting-room"]');
    check("iphone: and it opens on the visit again, with the name not asked twice", !(await mia.has('[data-screen="name"]')));

    // -------- three people and more: names, opponents, who sits out
    await ann.see('[data-seat="2"]');
    await until(() => table.guests.every((g) => g.online), "both guests");
    check("seats: somebody with no name is still told apart", /Player 3/.test(await ann.text('[data-seat="2"]')));
    check("start: three people leave room for one opponent", (await ann.locator('[data-pick^="opponents:"]').allInnerTexts()).join() === "Just us,1" || (await ann.press('[data-action="local-change"]'), (await ann.locator('[data-pick^="opponents:"]').allInnerTexts()).join() === "Just us,1"));
    await ann.press('[data-seat="2"] .seat-pick');
    await ann.press('[data-pick="opponents:2"]');
    check("start: unticked, and two opponents fit again, with worms for four teams", (await ann.locator('[data-pick^="worms:"]').allInnerTexts()).join() === "1,2,3,4"
      && /You and Sam · 2 opponents/.test(await ann.text("[data-local-picks]")), await ann.text("[data-local-picks]"));
    await ann.shot("13-who-is-playing", true);
    await ann.press('[data-action="local-start"]');
    await ann.see('.banner.yours[data-phase="ordering"]');
    check("start: two people against two", table.starts[1].opponents === 2 && table.starts[1].guests.join() === "1" && table.match.teams.length === 4, JSON.stringify(table.starts[1]));
    await mia.see('[data-hint="watching"]');
    check("guest: one who sits out watches, and is told so", !(await mia.has('[data-offer], [data-action="plan-ahead"]')));
    await mia.shot("14-guest-sits-out", true);
    await turnOf(ann);
    table.next();
    await turnOf(sam);
    check("turns: both take a turn with opponents too", table.owner.answers.length === 2 && guest.answers.length === 2);
    table.next();
    await until(async () => /Harkonnen's turn/.test(await sam.text(".banner")) && /Harkonnen's turn/.test(await ann.text(".banner")), "the computer's team by name");
    check("turns: then the computer's team, by its name, on both", true);
    table.end();
    await ann.see('[data-card="players"]');

    // -------- leaving, and being removed
    await mia.see('[data-screen="waiting-room"]');
    await mia.press('[data-action="leave-seat"]');
    await mia.see('[data-screen="confirm-leave"]');
    await mia.shot("15-guest-leave");
    await mia.press('[data-action="confirm-leave"]');
    await mia.see('[data-screen="install"]');
    await ann.gone('[data-seat="2"]');
    check("leave: the seat is free, and nothing of the visit is kept", table.guests.length === 1 && (await mia.saved("melange-visit")) === null
      && (await mia.evaluate(() => Object.keys(localStorage).filter((k) => k.startsWith("visit.")).length)) === 0);
    // -------- the same again with somebody missing: asked, not quietly another match
    table.next_ = table.starts.length;
    await sam.close();
    await ann.see('[data-seat="1"][data-online="no"]');
    check("again: the line says who plays now", /Play on your own/.test(await ann.text('[data-card="local"]')));
    await ann.press('[data-action="local-start"]');
    await ann.see('[data-screen="confirm-without"]');
    check("again: Sam is not there, and that is asked about", /Sam isn't connected\. Start without them\?/.test(await ann.text('[data-screen="confirm-without"]')) && table.starts.length === table.next_);
    await ann.shot("23-without-sam");
    await ann.press('[data-action="cancel-without"]');
    check("again: No starts nothing", table.starts.length === table.next_ && (await ann.has('[data-action="local-start"]')));
    sam = await reopen(sam);
    await ann.see('[data-seat="1"][data-online="yes"]');
    await sam.see('[data-screen="waiting-room"]');

    await ann.press('[data-action="seat-remove"]');
    await ann.see('[data-screen="confirm-remove"]');
    await ann.shot("16-remove");
    await ann.press('[data-action="cancel-remove"]');
    check("remove: only after a yes", table.guests.length === 1);
    await ann.press('[data-action="seat-remove"]');
    await ann.press('[data-action="confirm-remove"]');
    await sam.see('[data-screen="visit-over"]');
    check("remove: said plainly on the guest's phone", /not in this game any more/.test(await sam.text('[data-screen="visit-over"]')));
    await sam.shot("17-guest-removed");
    await sam.press('[data-action="visit-end"]');
    await sam.see('[data-screen="status"]');
    check("remove: back to their own PC, still paired, with nothing of the visit left", (await sam.saved("melange-phone")).r === ownRoom && !(await sam.has('[data-card="visit"]'))
      && (await sam.saved("melange-visit")) === null && own.hellos.filter((h) => h.pair).length === paired);
    check("remove: the first player is on their own again", !(await ann.has("[data-seat]")) && /Play on your own/.test(await ann.text('[data-card="local"]')));

    // -------- codes that are no good, and a game that is too old
    const late = await open();
    await come(late, link);
    await late.see('[data-screen="visit-over"]');
    check("codes: a used one says so, in words for a guest", /run out, or somebody else used it/.test(await late.text('[data-screen="visit-over"]')));
    await late.shot("18-guest-used-code");
    await late.press('[data-action="visit-rescan"]');
    await late.see('[data-screen="connect"]');
    await late.shot("19-guest-scan");

    // -------- the app's own scanner goes straight in; leaving takes the push address back from a PC that keeps the room
    const pia = await open(pushes ? { push: true, permissions: ["notifications"] } : {});
    await pia.addInitScript(() => localStorage.setItem("melange-notify", "yes"));
    if (pushes) await pia.addInitScript(() => localStorage.setItem("test.permission", "granted"));
    await pia.goto(app.url);
    await pia.see('[data-screen="connect"]');
    await ann.press('[data-action="add-player"]');
    await ann.see('[data-screen="add-player"] .qr');
    await ann.press('[data-action="seat-share"]');
    const third = await ann.evaluate(() => window.shared.at(-1).copied);
    await pia.press('[data-action="paste"]');
    await pia.locator("#link").fill(third);
    await pia.press('button[type="submit"]');
    await pia.see('[data-screen="name"]');
    check("join: a code read in the app goes straight in", !(await pia.has('[data-screen="join-ask"]')));
    await pia.press('[data-action="name-skip"]');
    await pia.see('[data-screen="waiting-room"]');
    let rang = 0;
    const room = table.guests.at(-1).helper;
    if (pushes) {
      await pia.waitForTimeout(500);
      await setVisible(pia, false);
      await pia.waitForTimeout(300);
      const before = pushes.got.length;
      room.notify();
      await until(() => pushes.got.length > before, "a nudge while visiting");
      rang = Date.now();
      await setVisible(pia, true);
      table.clings = true;
      await pia.press('[data-action="leave-seat"]');
      await pia.press('[data-action="confirm-leave"]');
      await pia.see('[data-screen="connect"]');
      table.clings = false;
    }
    const invites = table.invites + 1;

    // -------- Cancel while the code is still on its way: it opens nothing when it comes
    table.slowMs = 1200;
    await ann.press('[data-action="add-player"]');
    await ann.see('[data-screen="add-player"] .spinner');
    await ann.press('[data-action="seat-cancel"]');
    await ann.waitForTimeout(2500);
    check("codes: cancelled while it was coming, it stays away", !(await ann.has('[data-screen="add-player"]')));
    table.slowMs = 0;
    await ann.press('[data-action="add-player"]');
    await ann.see('[data-screen="add-player"] .qr');
    await ann.press('[data-action="seat-cancel"]');
    await ann.gone('[data-screen="add-player"]');
    await ann.waitForTimeout(800);
    check("codes: Cancel closes it and tells the PC", !(await ann.has('[data-screen="add-player"]')) && table.owner.received.some((m) => m.type === "seat.cancel") && table.invites >= invites);
    table.codeMs = 1500;
    await ann.press('[data-action="add-player"]');
    await ann.see("[data-code-note]");
    check("codes: one that ran out offers another", /has run out/.test(await ann.text("[data-code-note]")));
    await ann.shot("20-code-ran-out");
    table.codeMs = 300_000;
    await ann.press('[data-action="seat-again"]');
    await ann.see('[data-screen="add-player"] .qr');
    await ann.press('[data-action="seat-cancel"]');
    if (pushes) {
      const before = pushes.got.length;
      await ann.waitForTimeout(Math.max(0, rang + 20_500 - Date.now()));   // the relay rings a room once in 20 s at most
      room.notify();
      await ann.waitForTimeout(1500);
      check("leave: a PC that keeps the room can ring the phone no more", pushes.got.length === before);
      await setVisible(sam, false);
      await sam.waitForTimeout(300);
      own.notify();
      await until(() => pushes.got.length > before, "the own PC's nudge");
      check("leave: the phone's own PC still rings it", true);
    }
    table.can = false;
    table.tell();
    await ann.see('[data-seats="old"]');
    check("old game: what to do is said, and nothing is offered", /Update Melange/.test(await ann.text('[data-card="players"]')) && !(await ann.has('[data-action="add-player"]')));
    await ann.shot("21-old-game");
  } catch (e) {
    check("seats run", false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
    await ann?.shot("fail-first-player").catch(() => {});
    await sam?.shot("fail-guest").catch(() => {});
    console.log(logs.slice(-40).join("\n"));
  }
  for (const c of contexts) await c.close().catch(() => {});
  table.stop();
  own.stop();
  app.close();
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { startRelay } = await import("../../../relay/test/start.mjs");
  const [dist, port, shots = "web/phone/test/out/shots-seats"] = process.argv.slice(2);
  let failed = 0;
  const errors = [];
  const relay = await startRelay({ port: Number(port) });
  const browser = await chromium.launch({ channel: "msedge", headless: true });
  try {
    await seatsTests({
      browser, relay: relay.url, dist, shots, phone: { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true },
      check: (name, ok, detail = "") => { if (!ok) failed++; console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`); },
      watch: (page) => { page.on("pageerror", (e) => errors.push(e.message)); page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); }); return page; },
    });
  } finally {
    await browser.close();
    relay.stop();
  }
  if (errors.length) { failed++; console.log(`FAIL no script or console errors ${errors.join(" | ")}`); }
  console.log(failed ? `seats: ${failed} FAILED` : "seats: passed");
  process.exit(failed ? 1 : 0);
}
