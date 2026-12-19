// The front page and the party screen (protocol section 15, "A link for the whole party" and "The table"), with real browsers,
// the real relay and the fake helper of fake-helper.mjs. People who are only there to be seen are made up here (`ghost`).
//   node web/phone/test/party.mjs <built app folder> <relay port> [<screenshot folder> [<the chat's>]]
// Pictures of every state at 320, 390 and 430 px wide; nothing may be wider than the screen in any of them.
import { mkdirSync } from "node:fs";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
import jsQR from "jsqr";
import { chromium } from "playwright-core";
import { serve, startTable } from "./fake-helper.mjs";
import { marks } from "./marks.mjs";

const MAPS = [["b", "Green hills"], ["c", "Blocks"], ["d", "The Very Long Canyon of Lost Boots"], ["e", "Moon base"], ["f", "Teapot"], ["g", "Sawmill"]].map(([id, title]) => ({ id, title, mod: id > "d" }));
const MODES = [{ id: "rush", title: "Crate rush", blurb: "Crates fall all the time." }];
const LONG = "WWWWWWWWWWWWWWWW";   // sixteen letters, the most a name has, and no place to break it

/** Somebody with no browser: at the door or in the list. */
let ghosts = 50;
const ghost = (name, patch = {}) => {
  const no = () => {};
  return { seat: ++ghosts, name, online: true, ready: false, wish: -1, device: `ghost-${ghosts}`,
    helper: { team: null, waiting: false, worms: [], push: no, stop: no, sync: no, begin: no, hurt: no, sendTurn: no, setGame: no, revoke: async () => {} }, ...patch };
};

export async function partyTests({ browser, relay, dist, shots, chatShots = shots, check, watch, phone: PHONE }) {
  for (const folder of [shots, chatShots]) mkdirSync(folder, { recursive: true });
  const app = await serve(dist), logs = [], contexts = [], tables = [], wide = [], taken = [];
  const until = async (what, label, ms = 15_000) => {
    for (const end = Date.now() + ms; Date.now() < end;) { if (await what()) return; await new Promise((r) => setTimeout(r, 50)); }
    throw new Error(`timed out waiting for ${label}`);
  };
  const open = async (options = {}) => {
    const context = await browser.newContext({ ...PHONE, reducedMotion: "reduce", ...options });
    contexts.push(context);
    await context.addInitScript(() => {
      window.shared = [];
      window.sharing = "sent";
      navigator.share = async (what) => { if (window.sharing === "closed") throw new DOMException("", "AbortError"); window.shared.push(what); };
      Object.defineProperty(navigator, "clipboard", { configurable: true, value: { writeText: async (text) => { if (window.sharing === "failed") throw new Error("no"); window.shared.push({ copied: text }); } } });
    });
    const page = watch(await context.newPage());
    return Object.assign(page, {
      see: (s, timeout = 15000) => page.locator(s).first().waitFor({ state: "visible", timeout }),
      gone: (s, timeout = 15000) => page.locator(s).first().waitFor({ state: "detached", timeout }),
      has: (s) => page.locator(s).count().then((n) => n > 0),
      text: (s) => page.locator(s).first().innerText(),
      press: (s) => page.locator(s).first().tap(),
      says: (s, re) => until(async () => re.test(await page.locator(s).first().innerText().catch(() => "")), `${re} in ${s}`),
      shot: async (name) => {
        taken.push(name);
        for (const [width, height] of [[320, 640], [430, 932], [390, 844]]) {
          // As tall as the page, so that what keeps to the screen's edge is where it ends up.
          await page.setViewportSize({ width, height });
          await page.setViewportSize({ width, height: Math.max(height, await page.evaluate(() => document.documentElement.scrollHeight)) });
          if (!(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth))) wide.push(`${name} at ${width}`);
          await page.screenshot({ path: join(name.startsWith("chat-") ? chatShots : shots, `${name}-${width}.png`) });
        }
        await page.setViewportSize(PHONE.viewport);
      },
      /** What is on a small screen, without scrolling. */
      glance: async (name) => {
        await page.setViewportSize({ width: 375, height: 620 });
        await page.screenshot({ path: join(shots, `${name}-glance.png`) });
        await page.setViewportSize(PHONE.viewport);
      },
    });
  };
  const table = async (options = {}) => {
    const t = await startTable({ relay, appUrl: app.url, log: (m) => logs.push(m), actMs: 500, lobby: true, ...options });
    const push = t.owner.push;
    // The fake PC's own lists, made longer once: it checks what is dealt against them.
    t.owner.push = (m) => {
      if (m.type === "local.options" && m.maps.length < 2) { m.maps.push(...MAPS); m.modes.push(...MODES); }
      push(m);
    };
    /** What the owner's phone asked for. What is slow to be answered is asked again under the same id, and is one. */
    t.got = (type) => t.owner.received.filter((m, i, all) => m.type === type && (!m.id || all.findIndex((x) => x.id === m.id) === i));
    /** The codes asked for. */
    t.codes = () => t.got("seat.invite").length;
    tables.push(t);
    return t;
  };
  const home = async (t, options) => {
    const page = await open(options);
    await page.goto(t.owner.link);
    await page.see('[data-screen="status"], [data-screen="party"]');
    if (await page.has('[data-action="howto-skip"]')) await page.press('[data-action="howto-skip"]');
    return page;
  };
  const party = async (t, options) => {
    const page = await home(t, options);
    if (!(await page.has('[data-screen="party"]'))) await page.press('[data-action="open-party"]');
    await page.see('[data-screen="party"]');
    return page;
  };
  /** What a camera reads in the code on the screen. */
  const scan = async (page, within = "") => {
    const pixels = await page.evaluate((box) => new Promise((ok, no) => {
      const svg = document.querySelector(`${box} .qr`).cloneNode(true), img = new Image();
      svg.setAttribute("xmlns", "http://www.w3.org/2000/svg"); svg.setAttribute("width", "480"); svg.setAttribute("height", "480");
      img.onerror = () => no(new Error("the code does not draw"));
      img.onload = () => {
        const c = document.createElement("canvas");
        c.width = c.height = 480;
        const x = c.getContext("2d");
        x.drawImage(img, 0, 0, 480, 480);
        // As one string: a list of a million numbers holds up this whole process, and every other scene in it, for a second.
        const data = x.getImageData(0, 0, 480, 480).data, parts = [];
        for (let i = 0; i < data.length; i += 8192) parts.push(String.fromCharCode(...data.subarray(i, i + 8192)));
        ok(btoa(parts.join("")));
      };
      img.src = `data:image/svg+xml,${encodeURIComponent(svg.outerHTML)}`;
    }), within);
    return jsQR(new Uint8ClampedArray(Buffer.from(pixels, "base64")), 480, 480)?.data ?? "";
  };
  const knock = (t, name, patch = {}) => {
    const g = ghost(name, patch);
    g.helper.waiting = true;
    t.knocks.push(g);
    t.tell();
    return g;
  };
  /** `g` is drawn as Zed and is `real` by the time Let in is tapped: nobody comes in, and the row says so. */
  const changes = async (page, t, g, real, where) => {
    g.name = "Zed"; t.tell();
    const row = `[data-knock="${g.seat}"]`;
    await page.says(row, /Zed is at the door!/);
    g.name = real;
    // Whether the row rests is seen from inside the page, from the moment the new name is there: a busy PC may need longer to ask.
    await page.evaluate(([row, words]) => {
      window.rests = new Promise((ok) => {
        let at = 0, off = false;
        const eye = new MutationObserver(() => {
          const card = document.querySelector(row), button = card?.querySelector('[data-action="let-in"]');
          if (!button || !card.textContent.includes(words)) return;
          if (!at) { at = performance.now(); off = button.disabled; }
          if (button.disabled) return;
          eye.disconnect();
          ok({ off, rested: Math.round(performance.now() - at) });
        });
        eye.observe(document.body, { subtree: true, childList: true, characterData: true, attributes: true });
      });
    }, [row, `${real} is at the door!`]);
    await page.press(`${row} [data-action="let-in"]:not([disabled])`);
    await page.see(`${row} [data-knock-changed]`);
    t.tell();
    await page.says(row, new RegExp(`${real} is at the door!`));
    const rests = await Promise.race([page.evaluate(() => window.rests), new Promise((r) => setTimeout(r, 15_000, null))]), asked = t.got("seat.admit").at(-1);
    check(`changed name, ${where}: the name that was tapped is sent, nobody is let in, and the row says the new one and rests`, asked.seat === g.seat && asked.label === "Zed" && !t.guests.includes(g) && rests?.off && rests.rested > 450
      && (await page.text(`${row} [data-knock-changed]`)) === "Their name has just changed. Look again before you let them in." && !(await page.has("[data-seat-note]")), JSON.stringify([asked, rests]));
    await page.see(`${row} [data-action="let-in"]:not([disabled])`);
  };
  const sit = (t, ...all) => { t.guests = all; t.tell(); };
  const seatText = (page, n) => page.locator(`.way-seat[data-place="${n}"]`).first().innerText();
  const scene = async (name, run) => {
    let page;
    try { await run((p) => (page = p)); } catch (e) {
      check(`${name}: ran to its end`, false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
      await page?.screenshot({ path: join(shots, `fail-${name}.png`), fullPage: true }).catch(() => {});
      console.log(logs.slice(-15).join("\n"));
    }
  };

  // ---------------------------------------------------------------- the first evening, from Home to the same again
  const evening = () => scene("evening", async (now) => {
    const t = await table();
    const ann = now(await home(t));
    await ann.see('[data-door="net"] [data-action="open-net"]');
    const words = await ann.locator("#app").innerText();
    check("home: two doors, each with its question, and no 'local' or 'online'", /Only one of us has the game/i.test(words) && /We all have the game/i.test(words)
      && (await ann.locator("[data-door]").count()) === 2 && !/\blocal\b|online|picnic/i.test(words), words.replace(/\s+/g, " ").slice(0, 160));
    check("home: nothing was played, so nothing is offered again", !(await ann.has('[data-card="again"]')));
    check("home: a door is named for those who hear it", /^Phone party\. Only one of us/.test(await ann.locator('[data-action="open-party"]').getAttribute("aria-label")));
    await ann.shot("01-home-first-time");

    await ann.press('[data-action="open-party"]');
    await ann.see(".small-code .qr");
    check("party: it opens with a code, with nothing else tapped", t.codes() === 1 && t.got("seat.door").length === 1 && t.got("seat.door")[0].open === true, JSON.stringify(t.owner.received.filter((m) => /^seat[.](door|invite)$/.test(m.type))));
    const first = await scan(ann);
    check("party: a camera reads a link for one phone from it", first.startsWith(`${app.url}/#p=2&`) && first.endsWith("&g=1"), first.slice(0, 40));
    await until(() => t.deals.length > 0, "the deal");
    check("party: three cards, the first one picked, and who plays", (await ann.locator(".way-deal button").count()) === 3 && t.deals.at(-1).cards.length === 3 && t.deals.at(-1).pick === 0
      && /^Just you, against 1 computer team/.test(await ann.text("[data-who-plays]")), await ann.text("[data-who-plays]"));
    check("party: Start is on the first screen", await ann.evaluate(() => { const r = document.querySelector('[data-action="local-start"]').getBoundingClientRect(); return r.top > 0 && r.bottom <= innerHeight; }));
    await ann.shot("02-party-alone");
    await ann.glance("02-party-alone");

    // -------- somebody scans it
    const sam = await open();
    await sam.goto(first);
    await sam.press('[data-action="join-yes"], [data-action="landing-yes"]');
    await sam.see(".name-input");
    await ann.says('.way-seat[data-place="1"]', /Player 2/);
    await ann.see(".small-code .qr");
    await until(async () => (await ann.has(".small-code .qr")) && (await scan(ann)) !== first, "the next code");
    check("party: a second code follows an arrival by itself", (await scan(ann)).includes("#p=2&") && t.codes() === 2, `${t.codes()}`);
    await sam.locator(".name-input").fill("Sam");
    await sam.press('[data-action="name-ok"]');
    await ann.says('.way-seat[data-place="1"]', /Sam/);
    check("party: their seat says their name, and that they are in", /Sam\s+In\b/.test(await seatText(ann, 1)) && /2 of 4/.test(await ann.text(".way-count")), await seatText(ann, 1));
    check("party: it is read out", /Sam is in!/.test(await ann.locator("[data-came-in]").textContent()));
    await ann.shot("03-party-sam-is-in");
    check("party: the line under Start says who plays", /^You and Sam, (just us|and 1 computer team)\.$/.test(await ann.text("[data-who-plays]")), await ann.text("[data-who-plays]"));

    // -------- the link for everybody
    await ann.press('[data-action="send-link"]');
    await ann.see('[data-share-said="sent"]');
    const sent = await ann.evaluate(() => window.shared.at(-1));
    check("party: one link for everybody goes out, with a few words", /#p=3&.*&g=1$/.test(sent.url) && sent.text === "Play Melange with me. Open this on your phone, nothing to install:", sent.text);
    check("party: and the host is told to listen", /^Sent\. Keep this page open to hear a knock\./.test(await ann.text("[data-share-said]")));
    await ann.shot("04-party-link-sent");
    await ann.evaluate(() => { window.sharing = "closed"; });
    const before = await ann.evaluate(() => window.shared.length);
    await ann.press('[data-action="send-link"]');
    check("party: a share sheet put away says nothing new", (await ann.evaluate(() => window.shared.length)) === before && (await ann.has('[data-share-said="sent"]')));

    // -------- somebody far away opens it
    const robin = await open();
    await robin.goto(sent.url);
    await robin.press('[data-action="join-yes"], [data-action="landing-yes"]');
    await until(() => t.knocks.length === 1, "somebody at the door");
    check("door: while they type their name there is no card yet", !(await ann.has("[data-knock]")));
    await robin.see(".name-input");
    await robin.locator(".name-input").fill("Robin");
    await robin.press('[data-action="name-ok"]');
    await ann.see("[data-knock]");
    check("door: who it is, and how they came", /Robin is at the door!\s+They used your link\./.test(await ann.text("[data-knock]")) && /Robin\s+At the door/.test(await seatText(ann, 2)), await ann.text("[data-knock]"));
    check("door: one at the door is not counted in", /2 of 4/.test(await ann.text(".way-count")));
    await ann.shot("05-knock");
    await ann.evaluate(() => scrollTo(0, 400));
    await ann.glance("05-knock-scrolled");
    check("door: the knock stays in sight with the page scrolled down", await ann.evaluate(() => { const r = document.querySelector('[data-action="let-in"]').getBoundingClientRect(); return scrollY > 0 && r.top >= 0 && r.bottom <= innerHeight; }));
    await ann.press('[data-action="let-in"]');
    await ann.gone("[data-knock]");
    await ann.says('.way-seat[data-place="2"]', /Robin\s+In/);
    check("door: let in with one tap", t.guests.map((g) => g.name).join() === "Sam,Robin" && t.got("seat.admit").length === 1 && t.got("seat.admit")[0].instead === undefined);
    const stranger = knock(t, "Nobody I know");
    await ann.see("[data-knock]");
    await ann.press('[data-action="not-them"]');
    await ann.gone("[data-knock]");
    check("door: Not them sends them away", t.knocks.length === 0 && t.got("seat.remove").at(-1).seat === stranger.seat);

    // -------- what to play
    const dealt = t.deals.at(-1);
    t.guests[0].wish = 1; t.guests[1].wish = 1; t.guests[0].ready = true;
    t.tell();
    await ann.see('[data-action="wish-1"] .way-votes[data-votes="2"]');
    check("deal: the guests' wishes are dots in their colours", (await ann.locator('[data-action="wish-1"] .way-token').evaluateAll((all) => all.map((x) => x.getAttribute("class")).join())) === "way-token team1,way-token team2"
      && /Sam and Robin would like /.test(await ann.locator(".deal .for-readers").textContent()));
    await ann.says('.way-seat[data-place="1"]', /Ready ✓/);
    await ann.press('[data-action="wish-1"]');
    await until(() => t.deals.at(-1).pick === 1, "the pick at the PC");
    check("deal: a pick is told, and is no new deal", JSON.stringify(t.deals.at(-1).cards) === JSON.stringify(dealt.cards) && (await ann.has('[data-action="wish-1"] .way-votes[data-votes="2"]'))
      && (await ann.locator('[data-action="wish-1"]').getAttribute("aria-pressed")) === "true");
    await ann.shot("06-party-wishes");
    await ann.glance("06-party-wishes");
    await ann.press('[data-action="deal-more"]');
    await until(() => JSON.stringify(t.deals.at(-1).cards) !== JSON.stringify(dealt.cards), "other cards at the PC");
    check("deal: three more are other ones, and the wishes are gone", t.deals.at(-1).cards.length === 3 && !t.deals.at(-1).cards.some((c) => c.map && dealt.cards.some((d) => d.map === c.map)));
    await until(async () => !(await ann.has(".way-deal .way-token")), "the dots to go");

    // -------- sitting out: a tap on the seat, both ways
    await ann.press('.way-seat[data-place="2"] .way-sit');
    await ann.says('.way-seat[data-place="2"]', /Sits out/);
    await until(() => t.deals.at(-1).out.join() === String(t.guests[1].seat), "who sits out, at the PC");
    check("seats: a tap and they sit out", /^You and Sam, (just us|and 1 computer team)/.test(await ann.text("[data-who-plays]")));
    await ann.shot("07-party-sits-out");
    await ann.press('.way-seat[data-place="2"] .way-sit');
    await until(() => t.deals.at(-1).out.length === 0, "everybody to play again");

    // -------- more choices are for the card that is picked
    await ann.press('[data-action="wish-1"]');
    await ann.press('[data-action="more-choices"]');
    await ann.see('[data-pick="map"]');
    check("choices: three people leave room for one team of the computer", (await ann.locator('[data-pick^="opponents:"]').allInnerTexts()).join() === "Just us,1");
    await ann.press('[data-pick="opponents:1"]');
    await ann.press('[data-pick="skill:3"]');
    await ann.press('[data-pick="worms:2"]');
    await ann.locator('[data-pick="map"]').selectOption("d");
    await ann.press('[data-pick="mode:rush"]');
    await until(() => t.deals.at(-1).cards[1].mode === "rush" && t.deals.at(-1).cards[1].map === "d", "the changed card at the PC");
    check("choices: the picked card shows them", /The Very Long Canyon of Lost Boots\s+2 worms each\s+Crate rush/.test(await ann.text('[data-action="wish-1"]')) && /Sam and Robin, and 1 computer team/.test(await ann.text("[data-who-plays]")), await ann.text('[data-action="wish-1"]'));
    await ann.shot("08-party-more-choices");
    await ann.press('[data-action="more-choices"]');

    // -------- a start that fails, and one that does not
    Object.assign(t, { loadMs: 1200, failLoad: "The game didn't get there. Try again." });
    await ann.press('[data-action="local-start"]');
    await ann.see('[data-screen="starting"]');
    const started = t.starts.at(-1);
    check("start: with the picked card, its strength and everybody", started.map === "d" && started.mode === "rush" && started.worms === 2 && started.opponents === 1 && started.skill === 3
      && started.guests.join() === t.guests.map((g) => g.seat).join(), JSON.stringify(started));
    check("start: 'Here we go!', with the match and who plays", /Here we go!.*The Very Long Canyon.*2 worms each · 1 computer team.*You.*That's you.*Sam.*Robin/s.test(await ann.text('[data-screen="starting"]')));
    await ann.shot("09-here-we-go");
    await ann.see('[data-screen="party"] [data-local-note]', 8000);
    check("start: it failed, so the party is back with the reason", /didn't get there/.test(await ann.text("[data-local-note]")) && !(await ann.has('[data-screen="starting"]')) && (await ann.has('[data-action="wish-1"][aria-pressed="true"]')));
    await ann.shot("10-start-failed");
    Object.assign(t, { loadMs: 400, failLoad: "" });
    await ann.press('[data-action="local-start"]');
    await ann.see('[data-screen="match"]');
    check("start: and the match is on", t.match !== null && t.starts.length === 2);
    await until(() => t.got("seat.cancel").length > 0, "the code to go");
    check("start: away from the party no code for one phone stays open", !t.got("seat.invite").at(-1) || t.owner.received.map((m) => m.type).lastIndexOf("seat.cancel") > t.owner.received.map((m) => m.type).lastIndexOf("seat.invite"));

    // -------- "Players" in the match
    await ann.see('[data-action="players"]');
    check("match: a quiet button, and nothing opens by itself", (await ann.locator('[data-action="players"]').getAttribute("class")).includes("quiet") && !(await ann.has('[data-screen="players"]')));
    const alex = knock(t, "Alex");
    await ann.says('[data-action="players"]', /1 at the door/);
    await ann.shot("11-match-players-button");
    const over = [];
    for (const width of [320, 390, 430]) {
      await ann.setViewportSize({ width, height: 640 });
      over.push(await ann.evaluate(() => Math.round(Math.max(...[...document.querySelectorAll(".legend")].map((e) => e.getBoundingClientRect().bottom)) - document.querySelector(".stage").nextElementSibling.getBoundingClientRect().top)));
    }
    await ann.setViewportSize(PHONE.viewport);
    check("match: the names under the map are over nothing, at any width", (await ann.locator(".legend").count()) === 4 && over.every((px) => px <= 0), over.join());
    await ann.press('[data-action="players"]');
    await ann.see('[data-screen="players"]');
    check("match: who is in, connected or not", /Sam\s+Connected/.test(await ann.text('[data-screen="players"]')) && /Robin\s+Connected/.test(await ann.text('[data-screen="players"]')));
    await ann.shot("12-match-players");
    await changes(ann, t, alex, "Alex", "behind Players");
    await ann.press('[data-action="let-in"]');
    await ann.see(`[data-screen="players"] [data-seat="${alex.seat}"]`);
    check("match: somebody at the door can be let in to watch", t.guests.length === 3);
    await ann.press(`[data-seat="${t.guests[1].seat}"] [data-action="seat-remove"]`);
    await ann.see('[data-screen="confirm-remove"]');
    check("match: Remove asks, and says what becomes of their team", /Remove Robin\?.*plays its turns by itself/s.test(await ann.text('[data-screen="confirm-remove"]')));
    await ann.shot("13-match-remove");
    await ann.press('[data-action="cancel-remove"]');
    check("match: No removes nobody", t.guests.length === 3);
    await ann.press(`[data-seat="${t.guests[1].seat}"] [data-action="seat-remove"]`);
    await ann.press('[data-action="confirm-remove"]');
    await until(() => t.guests.length === 2, "Robin to be gone");
    await ann.gone('[data-screen="confirm-remove"]');
    check("match: after a yes they are gone, and the match goes on", !t.guests.some((g) => g.name === "Robin") && t.match !== null);
    await ann.press('[data-action="players-done"]');
    await ann.gone('[data-screen="players"]');

    // -------- the same again
    sit(t, ...t.guests.filter((g) => g.name === "Sam" || g === alex));   // Alex watched
    t.end();
    await ann.see('[data-card="again"]');
    check("again: one who only watched does not bring the party screen up", !(await ann.has('[data-screen="party"]')));
    sit(t, t.guests[0]);
    await ann.says("[data-local-picks]", /You and Sam ·/);
    check("again: the last match in a line, and both doors below", /You and Sam · 1 opponent, hard · 2 worms each · Crate rush · The Very Long Canyon/.test(await ann.text("[data-local-picks]")) && (await ann.locator("[data-door]").count()) === 2, await ann.text("[data-local-picks]"));
    check("again: Robin was sent away and is not missed", !(await ann.has("[data-away]")) && /Sam is still on your list/.test(await ann.text('[data-card="again"]')));
    check("again: the door says that the party is open", /Open now: 2 of 4/.test(await ann.text('[data-door="party"]')));
    await ann.shot("14-home-same-again");
    await ann.press('[data-action="again"]');
    await ann.see('[data-screen="match"]');
    check("again: one tap, and the same match", t.starts.length === 3 && ["map", "mode", "worms", "opponents", "skill"].every((k) => t.starts[2][k] === started[k]) && t.starts[2].guests.length === 1);
    t.end();
    await ann.see('[data-card="again"]');
    const there = t.guests[0];
    there.online = false;
    t.tell();
    await ann.see("[data-away]");
    check("again: somebody is missing, and that is said before the tap", /Sam isn't connected\./.test(await ann.text("[data-away]")));
    await ann.shot("15-home-sam-is-away");
    await ann.press('[data-action="again"]');
    await ann.see('[data-screen="confirm-without"]');
    check("again: and asked about after it", /Sam isn't connected\. Start without them\?/.test(await ann.text('[data-screen="confirm-without"]')) && t.starts.length === 3);
    await ann.shot("16-home-without-sam");
    await ann.press('[data-action="cancel-without"]');
    await ann.see('[data-action="again"]');
    check("again: No starts nothing", t.starts.length === 3);
    await ann.press('[data-action="again"]');
    await ann.press('[data-action="confirm-without"]');
    await ann.see('[data-screen="match"]');
    check("again: Yes starts it without them", t.starts.length === 4 && !t.starts[3].guests && t.starts[3].opponents >= 1, JSON.stringify(t.starts[3]));
  });

  // ---------------------------------------------------------------- the door and the seats, crowded
  const crowd = () => scene("crowd", async (now) => {
    const t = await table();
    const ann = now(await party(t));
    await ann.see(".small-code .qr");
    knock(t, LONG); const kim = knock(t, "Kim"); const away = knock(t, "Max", { online: false });
    await until(async () => (await ann.locator("[data-knock]").count()) === 3, "three at the door");
    check("door: several, in the order they came", (await ann.locator("[data-knock] h2").allInnerTexts()).join("|") === `${LONG} is at the door!|Kim is at the door!|Max is at the door!` && /Not connected/.test(await ann.text(`[data-knock="${away.seat}"]`)));
    await ann.shot("17-three-knocks");
    // Somebody goes, renames, knocks: nobody else's card moves, and one that has changed takes no tap for a moment.
    const cards = () => ann.evaluate(() => Object.fromEntries([...document.querySelectorAll("[data-knock]")].map((c) => [c.dataset.knock, { top: Math.round(c.offsetTop), off: [...c.querySelectorAll("button")].every((b) => b.disabled) }])));
    const ready = () => until(async () => Object.values(await cards()).every((c) => !c.off), "the cards to take taps");
    await ready();
    // A rest that ends while the cards are being drawn: after the buttons are, and before the cards are measured. They take taps all the same.
    await ann.evaluate(() => {
      const real = performance.now.bind(performance), at = real(), height = Object.getOwnPropertyDescriptor(HTMLElement.prototype, "offsetHeight");
      let clock = at, jumped = 0;   // it stands still until the jump, and runs on from there: a card that moves rests once more
      performance.now = () => (jumped ? real() - jumped + clock : clock);
      window.nearly = () => {
        clock = at + 599;
        Object.defineProperty(HTMLElement.prototype, "offsetHeight", { ...height, get() { if (clock === at + 599) { clock = at + 700; jumped = real(); } return height.get.call(this); } });
      };
      window.after = () => { Object.defineProperty(HTMLElement.prototype, "offsetHeight", height); if (!jumped) performance.now = () => real() + 700; return jumped > 0; };
    });
    kim.name = "Kit"; t.tell();
    await ann.says(`[data-knock="${kim.seat}"]`, /Kit is at the door!/);
    const rested = (await cards())[kim.seat].off;
    await ann.evaluate(() => window.nearly());
    const free = await until(async () => !(await cards())[kim.seat].off, "a tap", 4000).then(() => true, () => false);
    const passed = await ann.evaluate(() => window.after());
    check("door: a card whose rest ends while it is drawn takes taps again", rested && passed && free, JSON.stringify({ rested, passed, free }));
    kim.name = "Kim"; t.tell();
    await ann.says(`[data-knock="${kim.seat}"]`, /Kim is at the door!/);
    await ready();
    const places = await cards();
    await ann.press('[data-action="let-in"]');
    await until(() => t.guests.length === 1, "the first one in");
    await ann.see("[data-knock-gone]");
    let seen = await cards();
    check("door: one is let in, and the others keep their places", Object.keys(seen).length === 2 && [kim, away].every((g) => seen[g.seat].top === places[g.seat].top) && /is in!/.test(await ann.text("[data-knock-gone]")), JSON.stringify([places, seen]));
    await ann.shot("17-three-knocks-one-let-in");
    // The shot changes the width, and with it where they lie.
    await ready();
    const asked = t.got("seat.admit").length, button = `[data-knock="${kim.seat}"] [data-action="let-in"]`;
    await ann.evaluate((b) => document.querySelector(b).dispatchEvent(new PointerEvent("pointerdown", { bubbles: true })), button);
    const watched = ann.evaluate(([b, n]) => new Promise((ok) => {
      const from = performance.now(), row = document.querySelector(`[data-knock="${n}"]`);
      const look = () => {
        if (!row.textContent.includes("Kit")) return void requestAnimationFrame(look);
        const at = performance.now(), off = document.querySelector(b).disabled;
        document.querySelector(b).dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 }));
        const back = () => (document.querySelector(b).disabled && performance.now() - from < 5000 ? requestAnimationFrame(back) : ok({ off, rested: performance.now() - at }));
        back();
      };
      look();
    }), [button, kim.seat]);
    kim.name = "Kit"; t.tell();
    const held = await watched;
    check("door: a new name under the finger: the tap lets nobody in, and the card rests", held.off && held.rested > 450 && held.rested < 1500 && t.got("seat.admit").length === asked, JSON.stringify(held));
    // A finger that comes up long after the name changed still means the one it went down on.
    await ann.evaluate((b) => document.querySelector(b).dispatchEvent(new PointerEvent("pointerdown", { bubbles: true })), button);
    kim.name = "Kim"; t.tell();
    await ann.says(`[data-knock="${kim.seat}"]`, /Kim is at the door!/);
    await ready();
    await ann.evaluate((b) => document.querySelector(b).dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 })), button);
    await new Promise((r) => setTimeout(r, 300));
    check("door: nor when the card has rested by then, and it says why", t.got("seat.admit").length === asked && t.guests.length === 1 && /Look again/.test(await ann.text(`[data-knock="${kim.seat}"]`)));
    await ready();
    seen = await cards();
    // Looked at from inside the page, at the moment the card is put there and again when it takes taps: a busy PC may need
    // longer than the card rests to ask from here.
    await ann.evaluate((known) => {
      const look = () => Object.fromEntries([...document.querySelectorAll("[data-knock]")].map((c) => [c.dataset.knock, { top: Math.round(c.offsetTop), off: [...c.querySelectorAll("button")].every((b) => b.disabled) }]));
      const gone = () => !!document.querySelector("[data-knock-gone]");
      window.comes = new Promise((ok) => {
        let first = null, at = 0;
        const eye = new MutationObserver(() => {
          const now = look(), who = Object.keys(now).find((n) => !known.includes(n));
          if (!who) return;
          if (!first) { first = { cards: now, gone: gone() }; at = performance.now(); }
          if (now[who].off) return;
          eye.disconnect();
          ok({ first, last: { cards: now, gone: gone() }, rested: Math.round(performance.now() - at) });
        });
        eye.observe(document.body, { subtree: true, childList: true, attributes: true });
      });
    }, Object.keys(seen));
    const pip = knock(t, "Pip");
    await ann.see(`[data-knock="${pip.seat}"]`);
    const came = await Promise.race([ann.evaluate(() => window.comes), new Promise((r) => setTimeout(r, 15_000, null))]);
    check("door: who comes takes the free place, and moves nobody", !!came && [came.first, came.last].every(({ cards: c, gone }) => [kim, away].every((g) => c[g.seat].top === seen[g.seat].top) && c[pip.seat].top < c[kim.seat].top && !gone), JSON.stringify([seen, came]));
    check("door: and their card takes no tap at first", !!came && came.first.cards[pip.seat].off && came.rested > 450, JSON.stringify(came));
    await until(() => t.guests.length === 1, "the first one in");
    await changes(ann, t, kim, "Kim", "on the party screen");
    await ann.shot("48-name-has-changed");
    t.knocks = []; t.tell();
    await until(async () => !(await ann.has("[data-knock], [data-knock-gone]")), "nobody at the door");
    t.knocks = [kim];
    t.guests.push(ghost("Alexandra-Louise", { ready: true }), ghost("Bo"));
    t.tell();
    await ann.see("[data-seats-full]");
    check("full: that's everybody, and nobody can be let in over somebody who is here", /That's everybody: 4 players is the most\./.test(await ann.text("[data-seats-full]")) && !(await ann.has('[data-action="let-in"]')) && (await ann.has('[data-action="not-them"]')));
    await ann.shot("18-full-with-a-knock");

    // -------- last week's guest makes room
    const bo = t.guests[2];
    bo.online = false;
    t.tell();
    await ann.see('[data-seats-full="away"]');
    check("full: somebody who isn't here can make room", /All seats are taken\. Bo isn't here\./.test(await ann.text("[data-seats-full]")) && /Let in instead of Bo/.test(await ann.text('[data-action="let-in"]')));
    await ann.shot("19-full-somebody-away");
    await changes(ann, t, kim, "Kim", "instead of somebody");
    check("full: and Bo has kept the seat", t.guests.includes(bo) && t.got("seat.admit").at(-1).instead === bo.seat);
    await ann.press('[data-action="let-in"]');
    await until(() => t.guests.some((g) => g.name === "Kim"), "Kim to be in");
    check("full: in one step", !t.guests.includes(bo) && t.got("seat.admit").at(-1).instead === bo.seat && t.got("seat.remove").length === 0);
    t.guests[1].online = false;
    t.tell();
    await ann.press('[data-action="free-seat"]');
    await ann.see('[data-screen="confirm-remove"]');
    check("full: Free their seat asks first", /Remove Alexandra-Louise\?/.test(await ann.text('[data-screen="confirm-remove"]')));
    await ann.shot("20-free-their-seat");
    check("question: it has the focus, with both answers on the screen", await ann.evaluate(() => {
      const q = document.querySelector('[data-screen="confirm-remove"]'), b = q.querySelectorAll("button")[1].getBoundingClientRect();
      const at = document.elementFromPoint(b.x + b.width / 2, b.y + b.height / 2);
      return document.activeElement === q && b.top >= 0 && b.bottom <= innerHeight && q.contains(at);
    }));
    await ann.press('[data-action="confirm-remove"]');
    await ann.see(".small-code .qr");
    check("full: with a seat free again there is a code", t.guests.length === 2);

    // -------- nobody gave a name
    const shy = ghost("");
    shy.helper.waiting = true;
    await ann.evaluate(() => { const real = Date.now; window.later = 0; Date.now = () => real() + window.later; });
    t.knocks.push(shy);
    t.tell();
    await until(() => ann.evaluate(() => !!document.querySelector('[data-screen="party"]')), "the party");
    check("door: no card in the first seconds without a name", !(await ann.has("[data-knock]")));
    await ann.evaluate(() => { window.later = 21_000; });
    t.tell();   // the page's own timer still has the real 20 s to go
    await ann.see("[data-knock]");
    check("door: after a while there is, without one", /Somebody is at the door!/.test(await ann.text("[data-knock]")));
    await ann.shot("21-knock-without-a-name");
    t.knocks = []; t.tell();

    // -------- removing
    await ann.press('[data-action="seat-remove"]');
    await ann.see('[data-screen="confirm-remove"]');
    await ann.shot("22-remove-long-name");
    await ann.press('[data-action="cancel-remove"]');
    await ann.press('[data-action="remove-all"]');
    await ann.see('[data-screen="confirm-remove-all"]');
    check("remove everybody: asks first", /Remove everybody\?/.test(await ann.text('[data-screen="confirm-remove-all"]')) && t.guests.length === 2);
    await ann.shot("23-remove-everybody");
    await ann.press('[data-action="confirm-remove-all"]');
    await until(() => t.guests.length === 0, "everybody to be gone");
    await ann.gone('[data-action="remove-all"]');
    check("remove everybody: all of them, and the party stays", (await ann.has('[data-screen="party"]')) && !(await ann.has('[data-action="remove-all"]')));

    // -------- going away, and closing it
    const link = t.owner.received.filter((m) => m.type === "seat.door").length;
    await ann.press('[data-action="party-back"]');
    await ann.see('[data-screen="status"]');
    await until(() => t.owner.received.at(-1).type === "seat.cancel" || t.got("seat.cancel").length > 0, "the code to go");
    check("back: the door stays open", t.got("seat.door").length === link && /Open now: 1 of 4/.test(await ann.text('[data-door="party"]')));
    knock(t, "Pat");
    await ann.see("[data-knock]");
    await ann.shot("24-knock-on-home");
    await changes(ann, t, t.knocks[0], "Pat", "on the front page");
    check("back: the party screen has the row, with what it says", await ann.has('[data-screen="party"] [data-knock-changed]'));
    await ann.press('[data-action="let-in"]');
    await ann.see('[data-screen="party"]');
    check("back: a knock is heard on the front page too, and leads to the party", await until(() => t.guests.length === 1, "Pat to be in").then(() => true));
    knock(t, "Too late");
    await ann.see("[data-knock]");
    await ann.press('[data-action="close-party"]');
    await ann.see('[data-screen="status"]');
    await until(() => t.knocks.length === 0, "the door to close");
    check("close: the link and the code end, who is at the door goes, the guests stay", t.got("seat.door").at(-1).open === false && t.guests.length === 1);
    await ann.reload();
    await ann.see('[data-door="party"]');
    check("close: and it does not open again by itself", !(await ann.has('[data-screen="party"]')));
  });

  // ---------------------------------------------------------------- what can go wrong with the code and the link
  const trouble = () => scene("trouble", async (now) => {
    const t = await table();
    let code;
    t.held = new Promise((r) => (code = r));   // it comes when it has been seen that it is awaited
    const ann = now(await party(t));
    await ann.see('[data-code="coming"]');
    check("code: while it is fetched", /Getting a code…/.test(await ann.text(".code-box")));
    await ann.shot("25-getting-a-code");
    t.held = null;
    code();
    await ann.see(".small-code .qr");
    const push = t.owner.push;
    const twist = (change) => { t.owner.push = (m) => push(m.type === "seats" ? change(m) : m); t.tell(); };
    // The PC's own picture of the code is not looked at: this one is of something else.
    const drawn = await scan(ann, ".small-code");
    twist((m) => (m.code ? { ...m, code: { ...m.code, qr: m.code.qr.map((row) => [...row].reverse().join("")) } } : m));
    await new Promise((r) => setTimeout(r, 300));
    check("code: it is drawn here from the link, not from the PC's picture", /#p=2&.*&g=1$/.test(drawn) && (await scan(ann, ".small-code")) === drawn);
    t.owner.push = push; t.tell();
    // Drawing fails on this phone, so the next code has no picture.
    await ann.evaluate(() => { const real = Array.from; window.draws = () => { Array.from = real; }; Array.from = (a, ...rest) => { if (Object.getPrototypeOf(a) === Object.prototype && a.length >= 21) throw new Error("no"); return real.call(Array, a, ...rest); }; });
    await ann.press('[data-action="party-back"]');
    await ann.press('[data-action="open-party"]');
    await ann.says(".code-box", /Send them the link instead\./);
    check("code: one that cannot be drawn says to send the link, which is there", await ann.locator('[data-action="send-link"]').isEnabled());
    await ann.shot("26-code-cannot-be-drawn");
    await ann.evaluate(() => window.draws());
    await ann.press('[data-action="party-back"]');
    await ann.press('[data-action="open-party"]');
    await ann.see(".small-code .qr");

    // The door rests: said in a line, with the one-phone code beside it, until its time is up.
    t.rest(60);
    await ann.see("[data-door-rests]");
    check("rest: it is said, and the code for one phone is still there", /the door is resting for a few minutes\. A one-phone code still works\./.test(await ann.text("[data-door-rests]")) && (await ann.has(".small-code .qr")));
    await ann.shot("49-door-rests");
    await ann.press('[data-action="big-code"]');
    await ann.see('[data-screen="invite"] [data-door-rests]');
    check("rest: said on the invite sheet too, beside the link", /the door is resting/.test(await ann.text('[data-screen="invite"] [data-door-rests]')) && await ann.locator('[data-screen="invite"] [data-action="send-link"]').isEnabled());
    await ann.shot("chat-00-sheet-door-rests");
    t.rest(2);
    await ann.gone('[data-screen="invite"] [data-door-rests]', 6000);
    await ann.press('[data-action="invite-done"]');
    t.rest(2);
    await new Promise((r) => setTimeout(r, 200));
    t.owner.push = (m) => { if (m.type !== "seats") push(m); };
    await ann.gone("[data-door-rests]", 6000);
    check("rest: it goes by itself, with nothing new from the PC", true);
    t.owner.push = push; t.tell();

    await t.closeDoor("tries");
    await ann.see("[data-link-note]");
    check("link: too many tries", /Too many tries with that link/.test(await ann.text("[data-link-note]")));
    await ann.shot("27-link-too-many-tries");
    await ann.press('[data-action="new-link"]');
    await ann.see('[data-action="send-link"]:not([disabled])');
    check("link: a new one is a tap away", t.got("seat.door").at(-1).open === true);
    await t.closeDoor("time");
    await ann.says("[data-link-note]", /has run out/);
    await ann.shot("28-link-ran-out");
    await ann.press('[data-action="new-link"]');
    await ann.evaluate(() => { navigator.share = undefined; });
    await ann.press('[data-action="send-link"]:not([disabled])');
    await ann.see('[data-share-said="copied"]');
    check("link: with no share sheet it is copied, words and all", /^Play Melange with me\..*install: http.*#p=3&/.test(await ann.evaluate(() => window.shared.at(-1).copied)));
    await ann.shot("29-link-copied");
    await ann.evaluate(() => { window.sharing = "failed"; });
    await ann.press('[data-action="send-link"]');
    await ann.see('[data-share-said="failed"]');

    // A PC that cannot make a code: said once, not asked for over and over.
    const handle = t.owner.handle;
    let asked = 0;
    t.owner.handle = (m, ack) => (m.type === "seat.invite" ? (asked++, ack(false, "failed"), true) : handle(m, ack));
    await ann.press('[data-action="party-back"]');
    await ann.press('[data-action="open-party"]');
    await ann.see("[data-code-note]");
    await ann.shot("30-no-code");
    await new Promise((r) => setTimeout(r, 2500));   // longer than the app's own look at it, once a second
    check("code: refused once is not asked for again by itself", asked === 1, `${asked}`);
    t.owner.handle = handle;
    await ann.press('[data-action="seat-again"]');
    await ann.see(".small-code .qr");
    check("code: and a tap gets one", true);

    // -------- starting: waiting, refused, a match that is on
    t.owner.handle = (m, ack) => (m.type === "local.start" ? (setTimeout(() => ack(false, "busy"), 1800), true) : handle(m, ack));
    await ann.press('[data-action="local-start"]');
    await ann.says('[data-action="local-start"]', /Asking your PC…/);
    await ann.shot("31-asking");
    await ann.see("[data-local-note]");
    check("start: refused, in the PC's words", /still busy with the last thing/.test(await ann.text("[data-local-note]")));
    await ann.shot("32-refused");
    t.owner.handle = handle;
    const say = (patch) => {
      t.owner.push = (m) => push(m.type === "local" ? { ...m, ...patch } : m);
      t.tell();
    };
    say({ state: "match", match: "9-1" });
    await ann.says(".start-box", /A match is on at your PC/);
    await ann.press('[data-action="local-start"]');
    await ann.see('[data-screen="confirm-end"]');
    check("start: a match that is on is asked about", /End the match on your PC\?/.test(await ann.text('[data-screen="confirm-end"]')));
    await ann.shot("33-a-match-is-on");
    await ann.press('[data-action="cancel-end"]');
    say({ state: "match", match: "9-1", online: true });
    await ann.says("[data-local-note]", /A match with other players is on/);
    check("start: not over a match with other players", !(await ann.has('[data-action="local-start"]')));
    say({ state: "closed" });
    await ann.see("[data-starts]");
    check("start: with the game closed it says that the game starts too", /This starts the game on your PC too\./.test(await ann.text("[data-starts]")));
    await ann.shot("34-party-game-closed");
    say({});
    push({ type: "local.options", ready: false, code: "no_mentat", modes: [], left: [], maps: [], wormsMax: 8, wormsTotal: 16 });
    await ann.says("[data-local-note]", /Turn on the Mentat plugin/);
    check("start: something is missing on the PC: what, and no Start", !(await ann.has('[data-action="local-start"]')) && (await ann.has(".small-code .qr")));
    await ann.shot("35-plugin-missing");
    t.can = false; t.tell();
    await ann.see('[data-seats="old"]');
    await ann.shot("36-game-too-old");
    await ann.press('[data-action="party-back"]');
    check("old game: the door to the party says it is for one", /Just you for now/.test(await ann.text('[data-door="party"]')));
  });

  // ---------------------------------------------------------------- the other kinds of PC
  const pcs = () => scene("pcs", async (now) => {
    // Never seen the game: one surprise card, until the PC says what it has.
    const t = await table({ lobby: false });
    t.noOptions = true;
    const ann = now(await home(t));
    await ann.see('[data-door="net"].off');
    check("home: a PC without lobbies draws that door pale, with what to do", /Update Melange on your PC to play network games from your phone\./.test(await ann.text('[data-door="net"]')) && !(await ann.has('[data-action="open-net"]')));
    await ann.shot("37-home-no-lobbies");
    await ann.press('[data-action="open-party"]');
    await ann.see('[data-known="no"]');
    check("deal: one surprise while the PC has not said what it has", (await ann.locator(".way-deal button").count()) === 1 && /Surprise match/.test(await ann.text(".way-deal")) && !(await ann.has('[data-action="more-choices"]')));
    await ann.shot("38-surprise-only");
    t.noOptions = false;
    t.owner.first();
    await ann.see('[data-known="yes"]');
    check("deal: then three by themselves", (await ann.locator(".way-deal button").count()) === 3);

    // The network game, and the game on the PC closed.
    const n = await table();
    n.lobby.state = "none";
    const ben = now(await home(n));
    await ben.see('[data-action="open-net"]');
    n.owner.push({ type: "game", state: "closed", rev: 1, canStart: true, canRestart: false, match: false, online: false, note: "" });
    n.owner.push({ type: "local", available: true, state: "closed", match: "", ours: false, online: false, played: false, note: "" });
    await ben.see('[data-game="closed"]');
    check("home: with the game closed both doors are there, and starting it is a quiet button", (await ben.locator("[data-door]").count()) === 2 && (await ben.locator('[data-action="game-power"]').getAttribute("class")).includes("quiet"));
    await ben.shot("39-home-game-closed");
    await ben.press('[data-action="open-net"]');
    await ben.see('[data-lobby="hosting"]');
    check("home: Network game opens a lobby with one tap", n.lobby.state === "hosting" && !(await ben.has("[data-door]")));
  });

  // ---------------------------------------------------------------- a game that is in trouble, and a PC that knows no guests
  const bare = () => scene("bare", async (now) => {
    const t = await table();
    const ann = now(await home(t));
    await ann.see('[data-door="party"]');
    t.owner.push({ type: "game", state: "crashed", rev: 1, canStart: true, canRestart: false, match: false, online: false, note: "" });
    await ann.see('[data-game="crashed"]');
    check("home: a crash comes first, with what to do, and both doors stay", (await ann.has('.clubhouse [data-action="game-power"]')) && (await ann.locator("[data-door]").count()) === 2);
    await ann.shot("46-home-game-crashed");

    const old = await table({ old: true }), push = old.owner.push;
    old.owner.push = (m) => { if (m.type !== "seats") push(m); };
    const ben = now(await party(old));
    await ben.see('[data-action="local-start"]');
    check("no guests: one plays alone there, and nobody is invited", !(await ben.has('[data-action="invite"], .small-code, [data-action="close-party"]')) && !old.got("seat.invite").length);
    await ben.shot("47-party-no-guests");
    await ben.press('[data-action="local-start"]');
    await ben.see('[data-screen="match"]');
    check("no guests: and the match starts", old.starts.length === 1 && !old.starts[0].guests?.length);
  });

  // ---------------------------------------------------------------- a helper from before all this
  const older = () => scene("older", async (now) => {
    const t = await table({ old: true });
    const ann = now(await party(t));
    await ann.see(".small-code .qr");
    check("older: the link goes with the code for one phone, in the words of before", await (async () => {
      await ann.press('[data-action="send-link"]');
      const s = await ann.evaluate(() => window.shared.at(-1));
      return /#p=2&/.test(s.url) && /one phone, and it runs out/.test(s.text);
    })());
    check("older: no Close the party, and it was sent nothing it does not know", !(await ann.has('[data-action="close-party"]')) && !t.got("seat.door").length && !t.got("table.deal").length);
    await ann.shot("40-older-helper");
    const sam = await open();
    await sam.goto(await scan(ann));
    await sam.press('[data-action="join-yes"], [data-action="landing-yes"]');
    await sam.see(".name-input");
    await sam.locator(".name-input").fill("Sam");
    await sam.press('[data-action="name-ok"]');
    await ann.says('.way-seat[data-place="1"]', /Sam\s+In/);
    await ann.press('[data-action="wish-2"]');
    await ann.press('[data-action="local-start"]');
    await ann.see('[data-screen="match"]');
    await sam.see('[data-screen="match"]');
    check("older: the match starts with the guest, as before", t.starts[0].guests.join() === String(t.guests[0].seat) && t.starts[0].map === "" && t.starts[0].opponents <= 1 && !t.got("table.deal").length, JSON.stringify(t.starts[0]));
    t.end();
    await ann.press('[data-action="again"]');
    await ann.see('[data-screen="match"]');
    check("older: and the same again", t.starts.length === 2);
  });

  // ---------------------------------------------------------------- the invite sheet, and the ways to this screen from elsewhere
  const sheet = () => scene("sheet", async (now) => {
    const t = await table(), seen = '[data-screen="invite"]';
    const ann = now(await party(t));
    await ann.see(".small-code .qr");
    await ann.press('[data-action="big-code"]');
    await ann.see(`${seen} .qr`);
    const code = await scan(ann, seen);
    check("sheet: the small code opens the big one, the same", /#p=2&.*&g=1$/.test(code) && code === (await scan(ann, ".small-code")) && t.codes() === 1, `${t.codes()}`);
    check("sheet: it has the focus", await ann.evaluate((s) => document.activeElement === document.querySelector(s), seen));
    await ann.shot("41-invite-sheet");
    await ann.press(`${seen} [data-action="send-link"]`);
    await ann.see(`${seen} [data-said]`);
    check("sheet: its link is the one for everybody", /#p=3&.*&g=1$/.test((await ann.evaluate(() => window.shared.at(-1))).url));

    const kim = knock(t, "Kim");
    await ann.see('[data-knock] [data-action="let-in"]:not([disabled])');
    check("sheet: a knock is seen and can be answered over it", await ann.evaluate(() => {
      const b = document.querySelector('[data-knock] [data-action="let-in"]'), r = b.getBoundingClientRect();
      return b.contains(document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2));
    }));
    await ann.shot("42-knock-over-the-sheet");
    await changes(ann, t, kim, "Kim", "over the invite sheet");
    await ann.press('[data-action="let-in"]');
    await until(() => t.guests.includes(kim), "Kim to be in");

    const sam = await open();
    await sam.goto(code);
    await sam.press('[data-action="join-yes"]');
    await sam.see(".name-input");
    await sam.locator(".name-input").fill("Sam");
    await sam.press('[data-action="name-ok"]');
    await ann.says("[data-came-in]", /Sam is in!/);
    await until(async () => (await ann.has(`${seen} .qr`)) && (await scan(ann, seen)) !== code, "the next code in the sheet");
    const came = await ann.locator("[data-came-in]").boundingBox();
    check("sheet: who came in is said on it, and the next code is there", came.width > 100 && came.height > 30 && t.codes() === 2, `${JSON.stringify(came)} ${t.codes()}`);
    await ann.shot("43-in-with-the-sheet-open");
    kim.online = false;
    t.tell();
    await ann.see(`${seen} [data-away="Kim"] [data-action="remind"]`);
    await ann.shot("44-sheet-with-somebody-away");
    await ann.press('[data-action="invite-done"]');
    await ann.gone(seen);
    check("sheet: Done leads back to the party", (await ann.has('[data-screen="party"]')) && await until(() => ann.evaluate(() => document.activeElement !== document.body), "the focus to be back").then(() => true));
    await ann.press('.way-seat.empty [data-action="invite"]');
    await ann.see(seen);
    check("sheet: Invite in the empty seat opens it too", true);
    await ann.press('[data-action="invite-done"]');

    // -------- from a lobby: "Start a phone party instead"
    sit(t);
    await ann.press('[data-action="close-party"]');
    await ann.see('[data-action="open-net"]');
    await ann.press('[data-action="open-net"]');
    await ann.see('[data-lobby="hosting"]');
    check("seats: a lobby's are drawn the same, four of them", (await ann.locator(".way-seat").count()) === 4 && (await ann.locator("[data-member]").count()) === 1);
    await ann.press('[data-action="party-instead"]');
    const opened = ann.waitForEvent("load");
    await ann.press('[data-action="confirm-party"]');
    await opened;
    await ann.see('[data-screen="party"] .small-code .qr');
    check("lobby: 'Start a phone party instead' lands on the party screen, with a code and an open door", t.lobby.state === "none" && t.got("seat.door").at(-1).open === true);

    // -------- the party's own link, opened on the host's phone
    await ann.press('[data-action="send-link"]:not([disabled])');
    await until(() => ann.evaluate(() => window.shared.length > 0), "the party's link");
    const own = await ann.evaluate(() => window.shared.at(-1).url);
    await ann.press('[data-action="party-back"]');
    await ann.see('[data-door="party"]');
    await ann.goto("about:blank");
    await ann.goto(own);
    await ann.see('[data-screen="party"]');
    check("own link: it opens the party screen, and makes nobody a guest of their own PC", !(await ann.has("[data-landing]")) && t.knocks.length === 0);

    // -------- an invite that was copied
    await ann.press('[data-action="party-back"]');
    await ann.press('[data-action="open-friends"]');
    await ann.press('[data-card="friends"] [data-action="join-with-invite"]');
    await ann.see('[data-screen="paste-invite"]');
    await ann.shot("45-join-with-invite");
    await ann.locator("#invite-link").fill(`${app.url}/#p=4&l=123456789`);
    await ann.press('[data-screen="paste-invite"] .primary');
    await ann.see('[data-landing="lobby"]');
    check("home: Join with invite is in the Friends card, and asks before it joins", t.joins.length === 0);
  });

  // ---------------------------------------------------------------- the party's chat (protocol section 15, "The party's chat")
  const CARD = '[data-card="table-talk"]', PEEK = '[data-action="talk-peek"]';
  const enter = async (page, link, name) => {
    await page.goto(link);
    await page.press('[data-action="join-yes"], [data-action="landing-yes"]');
    await page.see(".name-input");
    await page.locator(".name-input").fill(name);
    await page.press('[data-action="name-ok"]');
  };
  /** The middle of `s` is on the screen, with nothing over it. */
  const free = (page, s) => page.evaluate((q) => {
    const e = document.querySelector(q), r = e?.getBoundingClientRect();
    return !!r && r.top >= -1 && r.bottom <= innerHeight + 1 && e.contains(document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2));
  }, s);
  /** As small as a phone is with its keyboard up. */
  const KEYS = { width: 320, height: 330 };
  const talk = () => scene("chat", async (now) => {
    const t = await table();
    const ann = now(await party(t));
    await ann.see(".small-code .qr");
    check("chat: nothing of it while the host is alone", !(await ann.has(`${CARD}, ${PEEK}`)));
    const sam = await open({ viewport: { width: 320, height: 640 } });
    await enter(sam, await scan(ann), "Sam");
    await sam.see(`[data-screen="table"] ${PEEK}`);
    await ann.see(PEEK);
    check("chat: with the first guest it is there for both, with a word to begin", /Say hello to the table\./.test(await ann.text(PEEK)) && /Say hello to the table\./.test(await sam.text(PEEK)) && (await ann.has(CARD)) && (await sam.has(CARD)));
    const order = (page, s) => page.evaluate(([a, b]) => !!(document.querySelector(a).compareDocumentPosition(document.querySelector(b)) & Node.DOCUMENT_POSITION_FOLLOWING), [s, CARD]);
    check("chat: the card is below Start and below Ready, and not in their card", (await order(ann, ".start-box")) && (await order(sam, '[data-action="im-ready"]')) && !(await ann.has(`.way-card ${CARD}`)) && !(await sam.has(`.way-card ${CARD}`)));
    await ann.setViewportSize({ width: 320, height: 568 });
    check("chat: Start is on the first screen at 320 px", await free(ann, '[data-action="local-start"]'));
    await ann.setViewportSize(PHONE.viewport);
    await ann.shot("chat-01-host-hello");
    await sam.shot("chat-02-guest-hello");

    // -------- a quick line, a few typed words
    await sam.press(`${CARD} [data-line="tea"]`);
    await ann.says(PEEK, /Sam:\s*One sec, tea\./);
    await sam.says(PEEK, /You:\s*One sec, tea\./);
    check("chat: a quick line, with the name of who said it, in the bubble and in the card", /Sam:\s*One sec, tea\./.test(await ann.text(`${CARD} [data-talk-item="Sam"]`)));
    check("chat: no friend's phone, no lobby: it went over the party's own link", !t.owner.received.some((m) => m.type === "chat.send") && t.guests[0].helper.received.some((m) => m.type === "chat.send" && m.l === "tea" && m.table));
    await ann.press(PEEK);
    await until(() => free(ann, `${CARD} h2`), "the card to be on the screen");
    check("chat: the bubble leads to the card", await ann.evaluate((s) => document.activeElement === document.querySelector(s), CARD));
    await ann.press(`${CARD} [data-action="talk-write"]`);
    await ann.locator(".talk-write input").fill("<b>kettle's on</b>");
    await ann.shot("chat-03-host-writing");
    await ann.press('[data-action="talk-send"]');
    await sam.says(PEEK, /Host:\s*<b>kettle's on<\/b>/);
    check("chat: the host is called Host, and words are only words", /Host:\s*<b>kettle's on<\/b>/.test(await sam.text(`${CARD} [data-talk-item="Host"]`)) && !(await sam.locator(`${CARD} b`, { hasText: /^kettle/ }).count()));

    // -------- the keyboard is up, on the smallest screen
    await sam.setViewportSize(KEYS);
    await sam.press(`${CARD} [data-action="talk-write"]`);
    await sam.locator(".talk-write input").fill("half a thou");
    check("chat, keyboard up: the field and Send are in sight, with nothing over them", (await free(sam, ".talk-write input")) && (await free(sam, '[data-action="talk-send"]')));
    await sam.locator('[data-action="im-ready"]').scrollIntoViewIfNeeded();
    check("chat, keyboard up: Ready can be reached", await free(sam, '[data-action="im-ready"]'));
    await sam.press('[data-action="im-ready"]');
    await until(() => t.guests[0].ready, "Ready");
    await ann.setViewportSize(KEYS);
    await ann.press(`${CARD} [data-action="talk-write"]`);
    await ann.locator(".talk-write input").fill("one mo");
    check("chat, keyboard up: the host's field is in sight, not under Start", (await free(ann, ".talk-write input")) && (await free(ann, '[data-action="talk-send"]')));
    const robin = knock(t, "Robin");
    await ann.see(`[data-knock="${robin.seat}"] [data-action="let-in"]:not([disabled])`);
    check("chat, keyboard up: a knock is in sight over the chat, and can be answered", await free(ann, '[data-action="let-in"]'));
    check("chat: what was half typed is not touched by it", (await ann.locator(".talk-write input").inputValue()) === "one mo");
    await ann.shot("chat-04-knock-while-writing");
    await ann.setViewportSize(KEYS);
    await ann.press('[data-action="let-in"]');
    await until(() => t.guests.length === 2, "Robin to be in");
    await ann.gone("[data-knock]");
    check("chat, keyboard up: and Start can be reached", await (async () => { await ann.locator('[data-action="local-start"]').scrollIntoViewIfNeeded(); return free(ann, '[data-action="local-start"]'); })());
    await ann.setViewportSize(PHONE.viewport);
    await sam.setViewportSize({ width: 320, height: 640 });

    // -------- four at the table, long names, long words
    robin.name = LONG; t.tell();
    const mia = ghost("Mia"); t.guests.push(mia); t.tell();
    t.say(mia, { k: "line", l: "scone" });
    t.say(robin, { k: "text", x: "W".repeat(60) + " and that is why nobody ever lends me their very best hat." });
    await sam.says(PEEK, new RegExp(LONG));
    await ann.says(PEEK, new RegExp(LONG));
    const tall = await ann.evaluate((s) => document.querySelector(s).getBoundingClientRect().height, PEEK);
    check("chat: the bubble is one line, whatever is said", tall < 50, `${tall}`);
    await ann.shot("chat-05-four-long-names");
    await sam.shot("chat-06-guest-long-names");

    // -------- muting, on this phone only
    await ann.press(`${CARD} [data-action="talk-menu"]`);
    await ann.press('[data-action="talk-mute"][data-friend="Sam"]');
    await ann.says(`${CARD} [data-talk-item="Sam"]`, /Sam said something/);
    check("mute: for this table, in so many words", /^Unmute Sam$/.test(await ann.text('[data-action="talk-mute"][data-friend="Sam"]')) && (await ann.text(`[data-action="talk-mute"][data-friend="Mia"]`)) === "Mute Mia at this table");
    await ann.shot("chat-07-muted");
    await ann.press(`${CARD} [data-action="talk-menu"]`);
    await sam.press(`${CARD} [data-line="ready"]`);
    await ann.says(PEEK, /Sam said something/);
    check("mute: their next words are folded, here and nowhere else, and the PC hears nothing of it", /Sam:\s*Ready when you are!/.test(await (async () => { await sam.says(PEEK, /Ready when/); return (await sam.text(PEEK)).replace("You:", "Sam:"); })())
      && !t.owner.received.some((m) => m.type === "friend.set"));

    // -------- one leaves: their words stay, with nobody's mark
    t.guests = t.guests.filter((g) => g !== mia); t.tell();
    await ann.see(`${CARD} li.gone`);
    check("gone: their line stays, with their name and a mark that is nobody's", /Mia:\s*Saved you a scone\./.test(await ann.text(`${CARD} li.gone`)) && (await ann.has(`${CARD} li.gone [data-mark="none"]`)) && !(await ann.has(`${CARD} li.gone svg`)));
    await ann.shot("chat-08-one-has-gone");

    // -------- the host goes to a lobby: the party's chat waits, the same table comes back
    const before = (await ann.locator(`${CARD} li`).allInnerTexts()).join("|");
    await sam.press(`${CARD} [data-action="talk-menu"]`);
    await sam.press('[data-action="talk-mute"][data-friend="Host"]');
    await sam.says(`${CARD} [data-talk-item="Host"]`, /Host said something/);
    t.sayLobby({ state: "hosting", host: true, members: [{ name: "Jo", ready: true, you: true, host: true }, { name: "Ben", ready: true, you: false, host: false }] });
    t.owner.chatFrom(7, "Ben", { k: "text", x: "hello from the lobby" });
    await ann.says(CARD, /hello from the lobby/);
    await sam.gone(`${CARD}, ${PEEK}`);
    check("lobby: the host has its chat and nothing of the party's, the guests have none", (await ann.locator(`${CARD} li`).count()) === 1 && !(await sam.locator("#app").innerText()).includes("from the lobby"));
    check("lobby: what was half typed for the party is not in the lobby's field", !(await ann.has(".talk-write")) || (await ann.locator(".talk-write input").inputValue()) === "");
    await sam.shot("chat-09-guest-while-paused");
    t.sayLobby({ state: "none", host: false, members: [] });
    await ann.see('[data-screen="party"], [data-action="open-party"]');   // it comes back to where it was, or to the front page
    if (!(await ann.has('[data-screen="party"]'))) await ann.press('[data-action="open-party"]');
    await ann.see(CARD);
    await sam.see(CARD);
    check("lobby over: the same words again, and the mutes of this table, on both phones", (await ann.locator(`${CARD} li`).allInnerTexts()).join("|") === before && /Sam said something/.test(before) && /Host said something/.test(await sam.text(`${CARD} [data-talk-item="Host"]`)), before);

    // -------- quick lines only, off, and on again
    await sam.press(`${CARD} [data-action="talk-menu"]`);
    await sam.press('[data-talk-mode="off"]');
    await sam.see('[data-talk="off"]');
    check("off: the bubble goes too", !(await sam.has(PEEK)));
    await sam.shot("chat-10-off");
    await sam.press('[data-action="talk-on"]');
    await sam.see(PEEK);

    // -------- in the match, between turns, for who plays and who watches
    sit(t, t.guests[0]);
    t.colours = [2, 0, 3, 1];   // not the order of the seats
    await ann.says("[data-who-plays]", /^You and Sam[,.]/);   // Start is for who is at the table on this phone
    await ann.press('[data-action="local-start"]');
    await Promise.all([ann.see('[data-screen="match"]'), sam.see('[data-screen="match"]')]);
    t.say(null, { k: "line", l: "good-luck" });
    const turn = async () => ((await ann.has('[data-screen="match"][data-busy]')) ? [ann, sam] : [sam, ann]);
    await until(async () => (await ann.has('[data-screen="match"][data-busy]')) || (await sam.has('[data-screen="match"][data-busy]')), "somebody's turn");
    const [busy, idle] = await turn();
    await idle.see(CARD);
    check("match: the card is there for who waits, and only a count for who has the turn", !(await busy.has(CARD)) && !(await busy.has(PEEK)));
    await idle.press(`${CARD} [data-line]`);
    if (busy === ann) t.say(t.guests[0], { k: "line", l: "nice" });
    await idle.shot("chat-11-match-waiting");
    if (busy === sam) { t.say(null, { k: "line", l: "nice" }); check("match: a muted one is not counted", !(await sam.has("[data-talk-count]"))); }
    await busy.shot("chat-12-match-my-turn");
    // Everybody's mark is their team's, as on the map, on the host's phone and on a guest's. Olga came in during the match.
    const olga = ghost("Olga");
    t.guests.push(olga); t.tell();
    t.say(null, { k: "line", l: "good-luck" });
    t.say(t.guests[0], { k: "line", l: "nice" });
    t.say(olga, { k: "text", x: "only looking" });
    const GREEN = "rgb(47, 174, 58)", RED = "rgb(239, 62, 70)";
    for (const [p, team, host, sams] of [[ann, 0, "you", "Sam"], [sam, 1, "Host", "you"]]) {
      while ((t.match.turn - 1) % t.match.teams.length === team) t.next();
      await p.says(`${CARD} [data-talk-item="Olga"]`, /only looking/);
      await p.see(".legend");
      const m = await marks(p), hostTeam = m.teams[team ? "Fremen" : "Fremen (you)"], samTeam = m.teams[team ? "Sam (you)" : "Sam"], whose = team ? "a guest's" : "the host's";
      check(`marks: on ${whose} phone everybody who plays has their team's mark in the chat, not their seat's`, !!hostTeam && !!samTeam && m.chat[host] === hostTeam && m.chat[sams] === samTeam && hostTeam.endsWith(GREEN) && samTeam.endsWith(RED), JSON.stringify(m));
      check(`marks: on ${whose} phone one who plays no team has the dashed one, and their words`, m.chat.Olga === "dashed", JSON.stringify(m.chat));
      const folded = team ? "Host" : "Sam", line = await p.text(`${CARD} [data-talk-item="${folded}"]`);
      check(`marks: on ${whose} phone a muted one is told from that by what it says`, /said something/.test(line) && m.chat[folded] !== "dashed" && !/said something/.test(await p.text(`${CARD} [data-talk-item="Olga"]`)), line);
      await p.locator(CARD).scrollIntoViewIfNeeded();
      await p.shot(team ? "chat-14-match-marks-guest" : "chat-13-match-marks-host");
    }
    t.end();
    await sam.see(`[data-screen="table"] ~ ${CARD}, ${CARD}`);
    await sam.see(`${CARD} [data-talk-item="you"] [data-mark="1"]`);
    check("marks: after the match those of the seats are back", (await sam.has(`${CARD} [data-talk-item="Host"] [data-mark="0"]`)) && (await sam.has(`${CARD} [data-talk-item="Olga"] [data-mark="2"]`)) && !(await sam.has(`${CARD} [data-mark="none"]`)), JSON.stringify(await marks(sam)));
    check("after the match: the same chat at the table", (await sam.locator(`${CARD} li`).count()) > 0);

    // -------- nobody left
    sit(t);
    await until(async () => !(await ann.has(`${CARD}, ${PEEK}`)), "the chat to go");
    check("chat: gone with the last guest", true);

    const old = await table({ old: true });
    const bea = now(await party(old));
    await bea.see(".small-code .qr");
    sit(old, ghost("Sam"));
    await bea.says('.way-seat[data-place="1"]', /Sam/);
    check("chat: none on a PC from before it", !(await bea.has(`${CARD}, ${PEEK}`)));
  });

  // ---------------------------------------------------------------- how chat is turned on in a network game's lobby
  const hints = () => scene("chat hint", async (now) => {
    const t = await table(), HINT = '[data-card="next-time"]';
    const ann = now(await home(t));
    const social = (on, friends = []) => t.owner.push({ type: "social", on, mail: null, friends: friends.map((name, n) => ({ id: n + 7, name, online: true, inGame: true, mute: false })), blocked: [] });
    const who = (...names) => t.sayLobby({ state: "hosting", host: true, members: [{ name: "Jo", ready: true, you: true, host: true }, ...names.map((name) => ({ name, ready: true, you: false, host: false }))] });
    who();
    await ann.see('[data-lobby="hosting"]');
    check("hint: none with nobody else at the table", !(await ann.has(HINT)));
    who("Ben");
    await ann.see(`${HINT}[data-chat-hint="off"]`);
    check("hint: not switched on: what it turns on, and the button", /Want to chat here\? Let friends invite you\. Next time, invite each other with one tap\./.test(await ann.text(HINT)) && (await ann.text(`${HINT} button`)) === "Let friends invite me");
    await ann.shot("chat-20-hint-off");
    await ann.press(`${HINT} [data-action="friends-on"]`);
    await until(() => t.got("invites.set").length, "the switch");
    social(true);
    await ann.see(`${HINT}[data-chat-hint="waiting"]`);
    check("hint: switched on, and Ben has not", /Waiting for Ben to tap it too\./.test(await ann.text(HINT)) && !(await ann.has(`${HINT} button`)) && !(await ann.has(CARD)));
    await ann.shot("chat-21-hint-waiting");
    who(LONG, "Mia", "Ben");
    await ann.says(HINT, new RegExp(`Waiting for ${LONG}, Mia and Ben to tap it too\\.`));
    await ann.shot("chat-22-hint-waiting-for-three");
    who("Ben");
    social(true, ["Ben"]);
    await ann.gone(HINT);
    t.owner.chatFrom(7, "Ben", { k: "line", l: "kettle" });
    await ann.see(CARD);
    check("hint: linked: the chat is there, and the hint is not", /Ben:\s*Kettle's on!/.test(await ann.text(CARD)) && !(await ann.has(HINT)));
    await ann.shot("chat-23-linked");
    social(false);
    await ann.waitForTimeout(300);
    check("hint: none while somebody can chat with this phone", !(await ann.has(HINT)));
  });

  // ---------------------------------------------------------------- motion, for those who want it
  const motion = () => scene("motion", async (now) => {
    const t = await table();
    const moving = now(await party(t, { reducedMotion: "no-preference" }));
    const running = (page) => page.evaluate(() => getComputedStyle(document.querySelector(".deal-cards button")).animationName);
    check("motion: the cards are dealt, and keep still for who asked for that", (await running(moving)) === "deal-in" && await (async () => { await moving.emulateMedia({ reducedMotion: "reduce" }); return (await running(moving)) === "none"; })());
    await moving.see(".small-code .qr");
    sit(t, ghost("Sam"));
    await moving.see('.way-seat[data-place="1"]');
    const small = await moving.evaluate(() => [...document.querySelectorAll('[data-screen="party"] button')].filter((b) => { const r = b.getBoundingClientRect(); return r.width < 44 || r.height < 43.5; }).map((b) => b.dataset.action ?? b.className));
    check("thumbs: every button is at least 44 px", !small.length, small.join());
    check("readers: every button has a name", (await moving.evaluate(() => [...document.querySelectorAll("button")].filter((b) => !(b.innerText.trim() || b.getAttribute("aria-label"))).length)) === 0);
  });

  // Each has a PC and phones of its own, so they do not wait for each other.
  await Promise.all([evening(), crowd(), (async () => { for (const s of [trouble, pcs, bare, older, motion]) await s(); })(), sheet(), (async () => { await talk(); await hints(); })()]);
  for (const c of contexts) await c.close().catch(() => {});
  for (const t of tables) t.stop();

  check("layout: nothing is wider than the screen at 320, 390 or 430", wide.length === 0, wide.join(", "));
  console.log(`party: ${taken.length} pictures at three widths in ${shots}`);
  app.close();
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { startRelay } = await import("../../../relay/test/start.mjs");
  const [dist, port, shots = "web/phone/test/out/shots-party", chatShots = shots] = process.argv.slice(2);
  let failed = 0;
  const errors = [];
  const relay = await startRelay({ port: Number(port) });
  const browser = await chromium.launch({ channel: "msedge", headless: true });
  try {
    await partyTests({
      browser, relay: relay.url, dist, shots, chatShots, phone: { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true },
      check: (name, ok, detail = "") => { if (!ok) failed++; console.log(`${ok ? "ok  " : "FAIL"} ${name}${!ok && detail ? ` ${detail}` : ""}`); },
      watch: (page) => { page.on("pageerror", (e) => errors.push(e.message)); page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); }); return page; },
    });
  } finally {
    await browser.close();
    relay.stop();
  }
  if (errors.length) { failed++; console.log(`FAIL no script or console errors ${[...new Set(errors)].join(" | ")}`); }
  console.log(failed ? `party: ${failed} FAILED` : "party: passed");
  process.exit(failed ? 1 : 0);
}
