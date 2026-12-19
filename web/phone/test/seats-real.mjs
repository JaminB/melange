// Several phones at one PC (protocol section 15) with only the game stood in: the real Melange.exe --phone (the test-hooks
// build), the built app on separate phones in headless Edge, the relay in wrangler's local runtime and fake-oasis.mjs with
// up to four teams. Every app message a phone gets is kept as it was decrypted, so what is checked is what arrived.
//   node web/phone/test/seats-real.mjs <built app folder> <relay port> <test Melange.exe> [<screenshot folder>]   (test.ps1 -Full)
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import jsQR from "jsqr";
import { chromium } from "playwright-core";
import { startRelay } from "../../../relay/test/start.mjs";
import { serve } from "./fake-helper.mjs";
import { startFakeOasis } from "./fake-oasis.mjs";
import { tapChannel } from "./frames.mjs";
import { marks as marksOf } from "./marks.mjs";

const [dist, port, exe, shots = "web/phone/test/out/seats-real"] = process.argv.slice(2);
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

// ---------------------------------------------------------------- the PC
const scratch = mkdtempSync(join(tmpdir(), "melange-seats-"));
const gameDir = join(scratch, "game"), dataDir = join(scratch, "data");
mkdirSync(join(gameDir, "Melange"), { recursive: true });
mkdirSync(dataDir);
writeFileSync(join(gameDir, "Melange.ini"), "[Oasis]\r\nEnabled=0\r\n");
const relay = await startRelay({ port: Number(port) });
const app = await serve(dist);
const game = await startFakeOasis({ teams: 4 });
game.startLocal();
writeFileSync(join(gameDir, "Melange", "oasis_url.txt"), `${game.url}\r\n`);
const status = () => JSON.parse(readFileSync(join(dataDir, "status.json"), "utf8"));
const pcLog = () => readFileSync(join(dataDir, "phone.log"), "utf8");
const request = (cmd) => {
  writeFileSync(join(dataDir, "request.tmp"), JSON.stringify({ cmd }));
  renameSync(join(dataDir, "request.tmp"), join(dataDir, "request.json"));
};
let helper = null;
const startHelper = () => {
  helper = spawn(exe, ["--phone", "--game", gameDir], {
    env: { ...process.env, MELANGE_PHONE_TEST_DIR: dataDir, MELANGE_PHONE_TEST_APP: app.url, MELANGE_PHONE_TEST_RELAY: relay.url, MELANGE_PHONE_TEST_FAST: "1" },
    stdio: "ignore",
  });
};
const stopHelper = async () => {
  if (!helper || helper.exitCode !== null || helper.signalCode !== null) return;
  const gone = new Promise((r) => helper.once("exit", r));
  helper.kill();
  await gone;
};

// ---------------------------------------------------------------- the phones
const PHONE = { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true };
/** Beside tapChannel: what is shared. */
const keepShared = () => {
  window.shared = [];
  navigator.share = async (what) => void window.shared.push(what);
};
const errors = [];
let browser, said = 0;
async function newPhone(who, url) {
  const context = await browser.newContext(PHONE);
  const p = { who, context, frames: [], team: null, gone: false };
  await context.exposeFunction("__frame", (text) => void p.frames.push(JSON.parse(text)));
  await context.addInitScript(tapChannel);
  await context.addInitScript(keepShared);
  const page = (p.page = await context.newPage());
  page.on("pageerror", (e) => errors.push(`${who}: ${e.message}`));
  page.on("console", (m) => { if (m.type() === "error") errors.push(`${who}: ${m.text()}`); });
  const first = (s) => page.locator(s).first();
  p.see = (s, timeout = 30_000) => first(s).waitFor({ state: "visible", timeout });
  p.leave = (s, timeout = 30_000) => first(s).waitFor({ state: "detached", timeout });
  p.tap = (s) => first(s).tap();
  p.text = (s) => first(s).innerText();
  p.has = async (s) => (await page.locator(s).count()) > 0;
  p.shot = (name) => page.screenshot({ path: join(shots, `${name}.png`), fullPage: true });
  p.last = (type) => p.frames.findLast((m) => m.type === type);
  /** Sends a message of the test's own and returns the code of its ack. */
  p.say = async (message) => {
    const id = `test-${++said}`;
    await page.evaluate((m) => window.__say.push(m), JSON.stringify({ ...message, id }));
    return (await until(() => p.frames.find((m) => m.type === "ack" && m.re === id), `${who}'s ack of ${message.type}`, 40_000)).code;
  };
  await page.goto(url);
  if (/#p=[23]&/.test(url)) {   // a guest's, from the Camera or from a message
    await p.see('[data-landing="party"]');
    await p.tap('[data-action="join-yes"]');
  }
  return p;
}
const PLACE = (n) => `.way-seat[data-place="${n}"]`;
/** What a camera reads in the code on the party screen, "" while there is none. */
async function scan(p) {
  const pixels = await p.page.evaluate(() => new Promise((ok, no) => {
    const code = document.querySelector(".small-code .qr");
    if (!code) return ok(null);
    const svg = code.cloneNode(true), img = new Image();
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
  return pixels ? jsQR(new Uint8ClampedArray(pixels), 480, 480)?.data ?? "" : "";
}
async function openParty(owner) {
  if (await owner.has('[data-screen="party"]')) return;
  await owner.see('[data-screen="party"], [data-action="open-party"]', 60_000);
  if (!(await owner.has('[data-screen="party"]'))) await owner.tap('[data-action="open-party"]');
  await owner.see('[data-screen="party"]');
}
const used = new Set();
/** The code for one phone on the owner's screen, one that nobody has used. */
async function invite(owner) {
  await openParty(owner);
  const link = await until(async () => { const l = await scan(owner); return l && !used.has(l) && l; }, "a new code");
  used.add(link);
  return link;
}

// ---------------------------------------------------------------- turns
const all = [];   // every phone there has been
const here = () => all.filter((p) => !p.gone);
const turnKey = () => game.turn().key;
/** The whole of one phone's turn on its screen. `target`: the worm to aim at. Returns the order and the answer as the game got them. */
async function play(p, target) {
  const key = turnKey(), answers = game.answers.length;
  await p.see('.banner.yours[data-phase="ordering"]');
  await p.see('[data-action="to-brain"][data-order="ok"]');
  if (target !== undefined) {
    await p.page.locator(`[data-worm="${target}"] circle.body`).tap();
    await until(() => game.orders.findLast((o) => o.turn === key)?.target === target, `${p.who}'s target`);   // not the last of all: another phone may have planned ahead since
  }
  await p.see('[data-action="to-brain"][data-order="ok"]');
  await p.tap('[data-action="to-brain"]');
  await p.see('[data-screen="puzzle"]');
  // Any legal move will do: the puzzle in the frame names them.
  const puzzle = p.frames.findLast((m) => m.type === "puzzle" && m.turn === key), uci = puzzle.moves[0];
  await p.tap(`[data-square="${uci.slice(0, 2)}"]`);
  await p.tap(`[data-square="${uci.slice(2, 4)}"]`);
  if (uci.length === 5) await p.tap(`[data-promote="${uci[4]}"]`);
  await p.tap('[data-action="play"]');
  await until(() => game.answers.length === answers + 1, `${p.who}'s answer`);
  await until(() => game.results.at(-1)?.turn === key, `the result of ${key}`);
  await until(() => p.frames.some((m) => m.type === "result" && m.turn === key), `${p.who}'s result`);
  return { order: game.orders.findLast((o) => o.turn === key), answer: game.answers.at(-1), result: game.results.at(-1) };
}
const teamNames = (p) => p.last("state").teams.map((t) => t.name).join();
const everybodySees = (names, label) => until(() => here().every((p) => p.last("state") && teamNames(p) === names), label);
const banner = (p, name) => until(async () => (await p.text(".banner")).includes(`${name}'s turn`), `"${name}'s turn" on ${p.who}'s phone`);
/** What only the player of a turn may be told. */
const PRIVATE = new Set(["options", "puzzle", "graded", "result"]);
function leaks() {
  const out = [];
  for (const p of all)
    for (const m of p.frames) {
      const t = game.turns.get(m.turn);
      if (m.type === "turn" && m.yours && t !== p.team(m.turn)) out.push(`${p.who}: yours in ${m.turn}`);
      if (PRIVATE.has(m.type) && typeof m.turn === "string" && t !== p.team(m.turn)) out.push(`${p.who}: ${m.type} of ${m.turn}`);
    }
  return out;
}

let ann, sam, mia, zoe, kim, leo;
try {
  request("pair");
  startHelper();
  const first = await until(() => { const s = status(); return s.link && s.online && s; }, "a pairing code");
  browser = await chromium.launch({ channel: "msedge", headless: true });
  // Who plays which team in which match: the matches of this run by serial (8 is the first).
  const plays = new Map();
  const teamIn = (p) => (key) => plays.get(String(key).split(":")[0])?.get(p);
  const add = async (who, url) => { const p = await newPhone(who, url); p.team = teamIn(p); all.push(p); return p; };
  const started = (...who) => plays.set(String(game.serial()), new Map(who.map((p, k) => [p, k])));

  // -------- two guests come in by the link from the owner's screen
  ann = await add("Ann", first.link);
  await ann.see('[data-door="party"]');
  if (await ann.has('[data-action="howto-skip"]')) await ann.tap('[data-action="howto-skip"]');
  await openParty(ann);
  check("real: with the real helper too, the party opens with nobody else in it", !(await ann.has(PLACE(1))) && (await until(() => ann.has('[data-action="invite"]'), "Invite in the empty seat")));
  const link = await invite(ann);
  check("real: the helper's link is a guest's, and not the owner's", /#p=2&.*&g=1$/.test(link) && link.startsWith(app.url) && !link.includes(first.link.split("&")[1]));
  sam = await add("Sam", link);
  await sam.see('[data-screen="name"]');
  check("real: the first thing a guest hears is that it is one", sam.frames.find((m) => m.type !== "pong")?.type === "guest", sam.frames.slice(0, 3).map((m) => m.type).join());
  await sam.page.locator(".name-input").fill("Sam");
  await sam.tap('[data-action="name-ok"]');
  await sam.see('[data-screen="table"]');
  await until(async () => /Sam/.test(await ann.text(PLACE(1))), "Sam's name at the seat");
  mia = await add("Mia", await invite(ann));
  await mia.see('[data-screen="name"]');
  await mia.tap('[data-action="name-skip"]');
  await mia.see('[data-screen="table"]');
  await ann.see(PLACE(2));
  check("names: the PC says what everybody is called, and tells each guest their own", ann.last("seats").list.map((s) => s.label).join() === "Sam,Player 3" && mia.last("guest").label === "Player 3", JSON.stringify(ann.last("seats").list));
  check("names: the list says Sam, and Player 3 for the one with no name", /Sam/.test(await ann.text(PLACE(1))) && /Player 3/.test(await ann.text(PLACE(2))));
  await until(() => ann.last("seats").list.every((s) => s.online), "both guests online");

  // -------- a match of the three of them
  await ann.see('[data-action="more-choices"]');
  await ann.tap('[data-action="more-choices"]');
  await ann.tap('[data-pick="opponents:0"]');
  await ann.see('[data-action="local-start"]:not([disabled])');
  await ann.tap('[data-action="local-start"]');
  await ann.see('.banner.yours[data-phase="ordering"]', 60_000);
  started(ann, sam, mia);
  const start = game.local.starts[0];
  check("start: the game is asked for three people and nobody else", start.opponents === 0 && JSON.stringify(start.people) === '["","Sam",""]', JSON.stringify(start));
  await everybodySees("Fremen,Sam,Player 3", "the names on every phone");
  check("names: the same on every phone, and Player 3 as in the list", true);
  check("start: each phone has its own team", here().every((p, i) => p.last("state").teams.map((t) => t.yours).indexOf(true) === i), here().map((p) => JSON.stringify(p.last("state").teams.map((t) => t.yours))).join(" "));
  // What a guest may not do, said over the guest's own link while the turns below are played.
  const ends = game.local.ends.length, starts = game.local.starts.length, codesWere = ann.frames.filter((m) => m.type === "seats" && m.code).length;
  const asked = [{ type: "local.end", match: ann.last("local").match, confirm: true }, { type: "seat.invite" }, { type: "seat.remove", seat: 2 }, { type: "local.start", opponents: 3, skill: 1, worms: 1, mode: "", map: "" }, { type: "game", action: "restart", rev: 1, confirm: true },
    { type: "lobby.host" }].map((m) => ({ ...m, id: `no-${m.type}` }));
  await sam.page.evaluate((all) => window.__say.push(...all), asked.map((m) => JSON.stringify(m)));
  await banner(sam, "Fremen");
  await banner(mia, "Fremen");
  let t = await play(ann, 4);
  check("turns: the owner's order is for the owner's team", t.order.team === 0 && t.order.target === 4 && t.result.team === 0 && t.result.target === 4, JSON.stringify([t.order, t.result]));
  game.nextTurn();
  await banner(ann, "Sam");
  await banner(mia, "Sam");
  t = await play(sam, 9);
  check("turns: Sam's is for Sam's", t.order.team === 1 && t.order.target === 9 && t.result.team === 1 && t.answer.team === 1, JSON.stringify([t.order, t.result]));
  game.nextTurn();
  await mia.see('.banner.yours[data-phase="ordering"]');
  await banner(ann, "Player 3");
  await banner(sam, "Player 3");
  check("names: whose turn it is, by name, on the others' phones", true);
  await ann.shot("01-owner-player-3s-turn");

  // -------- an order for later, from a guest, in another's turn
  await sam.tap('[data-action="plan-ahead"]');
  await sam.see('[data-action="plan-done"]');
  await sam.page.locator('[data-worm="8"] circle.body').tap();
  await until(() => game.orders.some((o) => o.turn === "next" && o.target === 8), "the order for later");
  const later = game.orders.findLast((o) => o.turn === "next");
  check("next: it is kept for the guest's own team", later.team === 1, JSON.stringify(later));
  await sam.see('[data-action="plan-done"][data-order="ok"]');
  await sam.tap('[data-action="plan-done"]');
  t = await play(mia, 0);
  check("turns: the third phone's is for the third team", t.order.team === 2 && t.order.target === 0 && t.result.team === 2, JSON.stringify([t.order, t.result]));
  game.nextTurn();
  t = await play(ann, 5);
  check("next: the owner's turn before it is not touched by it", t.result.team === 0 && t.result.target === 5, JSON.stringify(t.result));
  game.nextTurn();
  await sam.see('.banner.yours[data-phase="ordering"]');
  await until(() => game.turn().order?.target === 8, "the order to be there in Sam's turn");
  check("next: and it is there when Sam's turn comes", game.turn().team === 1);

  const codes = [];
  for (const m of asked) codes.push((await until(() => sam.frames.find((f) => f.type === "ack" && f.re === m.id), `the ack of ${m.type}`, 90_000)).code);
  check("guest: an owner's command is refused and does nothing", codes.every((c) => c === "not_allowed") && game.local.ends.length === ends && game.local.starts.length === starts
    && ann.last("seats").list.length === 2 && game.inMatch()
    && ann.frames.filter((m) => m.type === "seats" && m.code).length === codesWere, codes.join());

  // The party's chat goes on through the match. What is said is read from what each phone was sent: the card is away while they plan.
  const talkWas = sam.last("chat")?.table;
  const told1 = await sam.say({ type: "chat.send", table: talkWas, k: "text", x: "said in the match" });
  await until(() => [ann, mia].every((p) => p.last("chat")?.items.some((i) => i.x === "said in the match" && i.name === "Sam")), "Sam's words on the others' phones").catch(() => {});
  check("chat: a guest can talk to the others in a match", !!talkWas && told1 === "ok" && [ann, mia].every((p) => p.last("chat")?.items.some((i) => i.x === "said in the match" && i.from > 1_000_000 && i.name === "Sam" && i.seat === 1))
    && !!sam.last("chat")?.items.some((i) => i.x === "said in the match" && i.from === 0), `${told1} ${JSON.stringify([ann, sam, mia].map((p) => p.last("chat")))}`);

  // -------- the helper is ended in the middle of Sam's turn
  if (!(await sam.has('.banner.yours[data-phase="ordering"]'))) { for (let i = 0; i < 3; i++) game.nextTurn(); await sam.see('.banner.yours[data-phase="ordering"]'); }
  await stopHelper();
  const marks = here().map((p) => p.frames.length);
  startHelper();
  await until(() => here().every((p, i) => p.frames.slice(marks[i]).some((m) => m.type === "state" && m.teams.some((x) => x.yours))), "every phone to be back in the match", 90_000);
  await everybodySees("Fremen,Sam,Player 3", "the names after the restart");
  check("restart: names and teams are as they were", here().every((p, i) => p.last("state").teams[i].yours));
  const firsts = [sam, mia].map((p) => p.frames.slice(marks[here().indexOf(p)]).filter((m) => m.type !== "pong").slice(0, 6).map((m) => m.type));
  check("restart: each phone is told it is a guest before anything else", firsts.every((f) => f[0] === "guest"), JSON.stringify(firsts));
  const newTalk = await until(() => { const all = here().map((p, i) => p.frames.slice(marks[i]).findLast((m) => m.type === "chat")); return all.every((m) => m?.table) && all; }, "the chat after the restart").catch(() => []);
  check("restart: the chat is a new one with nothing in it, the same for all", newTalk.length === 3 && newTalk.every((c) => c.table && c.table !== talkWas && c.table === newTalk[0].table && c.items.length === 0 && c.peers === 2), JSON.stringify(newTalk));
  game.nextTurn();
  await mia.see('.banner.yours[data-phase="ordering"]');
  t = await play(mia, 4);
  check("restart: and the next order is for the right team", t.order.team === 2 && t.result.team === 2 && t.result.target === 4, JSON.stringify(t.order));

  // -------- removed in the middle of a match, in their own turn
  game.nextTurn();
  await ann.see('.banner.yours[data-phase="ordering"]');
  game.nextTurn();
  await sam.see('.banner.yours[data-phase="ordering"]');
  const before = game.answers.length, samsTurn = turnKey();
  check("remove: in the middle of the match", (await ann.say({ type: "seat.remove", seat: 1 })) === "ok");
  await sam.see('[data-screen="visit-over"]');
  check("remove: the guest's phone says so", /not in this game any more/.test(await sam.text('[data-screen="visit-over"]')));
  sam.gone = true;
  // Nobody waits for him: the helper gives the answer, over an order that names nothing.
  await until(() => game.answers.length === before + 1, "the answer for Sam's turn");
  const passed = game.orders.findLast((o) => o.turn === samsTurn);
  check("remove: his turn is passed on at once, with level 1 and no order", game.answers.at(-1).turn === samsTurn && game.answers.at(-1).level === 1 && passed && passed.weapon == null && passed.target == null,
    JSON.stringify([passed, game.answers.at(-1)]));
  await everybodySees("Fremen,Harkonnen,Player 3", "the names with Sam gone");
  check("remove: nobody else's name or number changes, and the team left behind has the game's own name", true);
  await ann.shot("02-owner-sam-removed");
  game.nextTurn();
  t = await play(mia, 1);
  check("remove: the other guest keeps their team", t.order.team === 2 && t.result.team === 2, JSON.stringify(t.order));
  check("remove: and Sam's turn was nobody else's, and passed on once", game.answers.length === before + 2 && game.answers.filter((a) => a.turn === samsTurn).length === 1);

  // -------- leaving
  game.nextTurn();
  await ann.see('.banner.yours[data-phase="ordering"]');
  await mia.tap('[data-action="leave-seat"]');
  await mia.tap('[data-action="confirm-leave"]');
  await until(() => ann.last("seats").list.length === 0, "the seat to be free");
  mia.gone = true;
  await everybodySees("Fremen,Harkonnen,Corrino", "the game's names");
  t = await play(ann, 8);
  check("leave: the owner plays on", t.order.team === 0 && t.result.target === 8, JSON.stringify(t.order));

  // -------- names when somebody sits out: the one who plays is second in the match and third on the list
  await ann.tap('[data-action="local-end"]');
  await ann.tap('[data-action="confirm-end"]');
  // The open door is kept on the PC like a guest is; with it closed there is nothing left to keep.
  await openParty(ann);
  await ann.tap('[data-action="close-party"]');
  await until(() => !existsSync(join(dataDir, "guests.bin")), "the PC to keep nothing of the guests or the door");
  check("leave: with the party closed nothing is left on the PC", true);
  sam = await add("Sam again", await invite(ann));
  await sam.see('[data-screen="name"]');
  await sam.page.locator(".name-input").fill("Sam");
  await sam.tap('[data-action="name-ok"]');
  await until(async () => /Sam/.test(await ann.text(PLACE(1))), "Sam's name at the seat");
  mia = await add("Mia again", await invite(ann));
  await mia.see('[data-screen="name"]');
  await mia.tap('[data-action="name-skip"]');
  await mia.see('[data-screen="table"]');
  await until(() => { const l = ann.last("seats").list; return l.length === 2 && l.every((s) => s.online); }, "two more guests");
  const called = await until(async () => /Player \d+/.exec(await ann.text(PLACE(2)))?.[0], "the name of the one without one");
  await ann.tap(`${PLACE(1)} .way-sit`);
  await until(() => sam.last("table")?.people[1]?.plays === false, "Sam to be told");
  await ann.tap('[data-action="more-choices"]');
  await ann.tap('[data-pick="opponents:1"]');
  check("names: the line under the start has them as the list does", (await ann.text("[data-who-plays]")) === `You and ${called}, and 1 computer team.`, await ann.text("[data-who-plays]"));
  await ann.shot("03-owner-sam-sits-out");
  await ann.tap('[data-action="local-start"]');
  await ann.see('.banner.yours[data-phase="ordering"]', 60_000);
  started(ann, mia);
  await until(() => here().every((p) => p.last("state")?.teams.length === 3), "the new match on every phone");
  await sleep(1500);   // the names follow once the helper knows which match it is
  check("names: with Sam sitting out, the same name in the list and in the match", here().every((p) => teamNames(p) === `Fremen,${called},Corrino`), `${called}; ${here().map(teamNames).join(" | ")}`);
  await sam.see('[data-hint="watching"]');
  check("sits out: plays nothing", sam.last("guest").playing === false && mia.last("guest").playing === true && !sam.last("state").teams.some((x) => x.yours));
  game.nextTurn();
  t = await play(mia, 8);
  check("sits out: the second team is the one who plays", t.order.team === 1 && t.result.team === 1, JSON.stringify(t.order));
  await sam.shot("04-guest-sits-out");

  // -------- the owner pairs another phone
  request("pair");
  const fresh = await until(() => { const s = status(); return s.link && s.link !== first.link && s.online && s; }, "a code for the other phone");
  check("another phone: the code alone ends nobody's visit", here().length === 3 && ann.last("seats").list.length === 2);
  zoe = await add("Zoe", fresh.link);
  await zoe.see('[data-screen="match"]', 60_000);
  for (const p of [sam, mia]) { await p.see('[data-screen="visit-over"]', 60_000); p.gone = true; }
  check("another phone: the guests are out, and told", true);
  await ann.see("text=no longer knows this phone", 60_000);
  check("another phone: the one before is told, and offered a new scan", await ann.has("text=Scan a new code"));
  ann.gone = true;
  await until(() => zoe.last("seats"), "the new owner's list");
  plays.get(String(game.serial())).set(zoe, 0);
  check("another phone: it starts with nobody", zoe.last("seats").list.length === 0);

  // -------- a party: one link, two who knock, one let in and one sent away
  await zoe.tap('[data-action="local-end"]');
  await zoe.tap('[data-action="confirm-end"]');
  // Until then the places of the match are kept, so that the turns of those who are gone are passed on.
  await until(() => !existsSync(join(dataDir, "guests.bin")), "the match's places to be forgotten");
  check("another phone: with the match over nothing is left on the PC", true);
  await openParty(zoe);
  await zoe.see('[data-action="send-link"]:not([disabled])');
  await zoe.tap('[data-action="send-link"]');
  const door = await until(() => zoe.page.evaluate(() => window.shared.at(-1)?.url), "the party's link");
  check("party: the link for everybody is a door's", /#p=3&.*&g=1$/.test(door) && door.startsWith(app.url));
  kim = await add("Kim", door);
  leo = await add("Leo", door);
  for (const [p, name] of [[kim, "Kim"], [leo, "Leo"]]) {
    await p.see('[data-screen="name"]', 60_000);
    await p.page.locator(".name-input").fill(name);
    await p.tap('[data-action="name-ok"]');
    await p.see('[data-screen="door"][data-state="waiting"]');
  }
  await until(async () => (await zoe.page.locator("[data-knock]").count()) === 2, "two at the door");
  const atDoor = zoe.last("seats").party.knocks, card = (name) => `[data-knock="${atDoor.find((k) => k.name === name).seat}"]`;
  check("party: two knock, and neither is in", zoe.last("seats").list.length === 0 && /Kim is at the door!/.test(await zoe.text(card("Kim"))) && /Leo is at the door!/.test(await zoe.text(card("Leo"))));
  await zoe.shot("05-host-two-knocks");
  // Leo takes Kim's name, with a character in it that nobody sees.
  const leoSeat = atDoor.find((k) => k.name === "Leo").seat;
  const twin = await until(async () => { const code = await leo.say({ type: "seat.name", name: "K\u200bim" }); return code !== "too_soon" && code; }, "Leo's other name", 60_000);
  await until(() => zoe.last("seats").party.knocks.find((k) => k.seat === leoSeat)?.label !== "Leo", "the host's phone to hear of it");
  const labels = zoe.last("seats").party.knocks.map((k) => k.label);
  check("names: a knock's with an invisible character does not look like the one already there", twin === "ok" && labels.length === 2 && labels.includes("Kim") && !/[^ -~]/.test(labels.join(""))
    && labels.filter((l) => l.replace(/\s/g, "").toLowerCase() === "kim").length === 1, `${twin} ${JSON.stringify(labels)}`);
  const cards = await zoe.page.locator("[data-knock] h2").allInnerTexts();
  check("names: nor on the host's screen", new Set(cards).size === 2 && cards.includes("Kim is at the door!"), cards.join(" | "));
  const admitted = await zoe.say({ type: "seat.admit", seat: leoSeat, label: "Leo" });
  check("party: a yes to the name of before lets nobody in", admitted === "changed" && zoe.last("seats").list.length === 0 && zoe.last("seats").party.knocks.length === 2, admitted);
  await zoe.tap(`${card("Kim")} [data-action="let-in"]:not([disabled])`);
  await kim.see('[data-screen="table"]');
  check("party: one is let in", (await until(() => zoe.last("seats").list.length === 1, "Kim in the list")) && zoe.last("seats").list[0].name === "Kim");
  await zoe.tap(`${card("Leo")} [data-action="not-them"]:not([disabled])`);
  await leo.see('[data-screen="visit-over"]');
  check("party: the other is sent away, and told kindly", /didn't let you in/.test(await leo.text('[data-screen="visit-over"]')));
  const heardAtDoor = [...new Set(leo.frames.map((m) => m.type))].filter((k) => !["door", "guest", "ack", "pong"].includes(k));
  check("party: who was never let in has heard of nothing but the door", heardAtDoor.length === 0 && leo.frames.filter((m) => m.type === "guest").every((m) => m.waiting), heardAtDoor.join());
  leo.gone = true;

  // -------- the table, and the code on the host's phone beside the one for the PC's own screen
  const likes = async () => {
    await kim.see('[data-action="wish-1"]');
    await kim.tap('[data-action="wish-1"]');
    await zoe.see('[data-action="wish-1"] .way-votes[data-votes="1"]');
    await kim.tap('[data-action="im-ready"]');
    await until(async () => /Ready/.test(await zoe.text(PLACE(1))), "Kim's Ready on the host's phone");
    return zoe.last("seats").list[0].wish === 1 && zoe.last("seats").list[0].ready === true;
  };
  check("table: a guest's wish and Ready are on the host's phone", await likes(), `deals ${[...new Set(kim.frames.filter((m) => m.type === "table").map((m) => `${m.n}:${m.deal.map((d) => d.opponents).join("")}`))].join()}`);
  check("table: and come back to the guest", await until(() => { const me = kim.last("table").people.find((x) => x.you); return me.wish === 1 && me.ready; }, "Kim's own table"));
  await zoe.shot("06-host-kims-wish");
  await kim.shot("07-kim-at-the-table");
  // The PC moves to the next code at the moment it is used or runs out: both are looked at until they are the same.
  const sameCode = async (label) => {
    const both = async () => [await scan(zoe), status().guestCode?.link ?? ""];
    await until(async () => { const [a, b] = await both(); return a && a === b; }, label).catch(() => {});
    const [a, b] = await both();
    return [!!a && a === b && /#p=2&.*&g=1$/.test(a), `${a.slice(-12)} ${b.slice(-12)}`, a];
  };
  const was = await sameCode("the same code in status.json");
  check("code: the PC's own screen has the one on the host's phone", was[0], was[1]);

  // -------- the helper is ended in between
  await stopHelper();
  const before2 = [zoe, kim].map((p) => p.frames.length), since = (p) => p.frames.slice(before2[p === zoe ? 0 : 1]);
  startHelper();
  await until(() => since(zoe).some((m) => m.type === "seats" && m.list[0]?.online) && since(kim).some((m) => m.type === "table"), "the party after the restart", 90_000);
  const again = since(kim).filter((m) => m.type !== "pong").slice(0, 6).map((m) => m.type);
  check("restart: a guest at the table is told it is one before anything else", again[0] === "guest", again.join());
  check("restart: the party goes on, with the same link and nobody at the door", zoe.last("seats").party?.link === door && zoe.last("seats").party.knocks.length === 0 && zoe.last("seats").list.map((s) => s.name).join() === "Kim");
  await zoe.see('[data-screen="party"]');
  await kim.see('[data-screen="table"]');
  const now = await sameCode("the same code after the restart");
  check("restart: a code for one phone is there again, and the same on both", now[0], now[1]);
  await leo.page.goto("about:blank");
  await leo.page.goto(door);
  await leo.tap('[data-action="join-yes"]');
  await leo.see('[data-screen="door"][data-state="no"]', 60_000);
  check("restart: who was sent away stays away", zoe.last("seats").party.knocks.length === 0 && zoe.last("seats").list.length === 1);
  check("restart: the table takes wishes again", await likes());

  // -------- they talk: the host and two guests, with somebody at the door
  const TALK = '[data-card="table-talk"]';
  const write = async (p, words) => {
    if (!(await p.has(".talk-write input"))) await p.tap(`${TALK} [data-action="talk-write"]`);
    await p.page.locator(".talk-write input").fill(words);
    await p.tap('[data-action="talk-send"]:not([disabled])');
  };
  const reads = async (p, who, words) => (await p.page.locator(`${TALK} li[data-talk-item="${who}"]`).allInnerTexts()).some((l) => l.includes(words));
  const heard = (p, who, words) => until(() => reads(p, who, words), `"${words}" by ${who} on ${p.who}'s phone`);
  const item = (p, words) => p.last("chat").items.find((i) => i.x === words);
  await zoe.see(TALK);
  await write(zoe, "only Kim is here");
  await heard(kim, "Host", "only Kim is here");
  const wishes = () => { const me = kim.last("table").people.find((x) => x.you), s = zoe.last("seats").list.find((x) => x.label === "Kim"); return [kim.last("table").n, me.wish, me.ready, s.wish, s.ready].join(" "); };
  const dealWas = kim.last("table").n;
  const nia = await add("Nia", await invite(zoe));
  await nia.see('[data-screen="name"]');
  await nia.page.locator(".name-input").fill("Nia");
  await nia.tap('[data-action="name-ok"]');
  await nia.see(`[data-screen="table"]`);
  await nia.see(TALK);
  const olaf = await add("Olaf", door);
  await olaf.see('[data-screen="name"]', 60_000);
  await olaf.page.locator(".name-input").fill("Olaf");
  await olaf.tap('[data-action="name-ok"]');
  await olaf.see('[data-screen="door"][data-state="waiting"]');
  await until(() => [zoe, kim, nia].every((p) => p.last("chat")?.peers === 2) && zoe.last("seats").list.some((s) => s.label === "Nia"), "three in the chat");
  await until(() => kim.last("table").people.length === 3 && nia.last("table")?.deal.length === 3, "the table with Nia at it");
  await sleep(1500);   // for what the host's phone makes of it
  check("table: somebody else comes in: the same deal, and Kim's wish and Ready stay", wishes() === `${dealWas} 1 true 1 true` && nia.last("table").n === dealWas && (await kim.has('[data-action="wish-1"][aria-pressed="true"]'))
    && (await zoe.has('[data-action="wish-1"] .way-votes[data-votes="1"]')), `${dealWas}: ${wishes()}`);
  check("chat: who comes in later is told nothing from before", !nia.frames.some((m) => m.type === "chat" && m.items.length) && !(await nia.has(`${TALK} li`)));
  await write(zoe, "welcome both");
  for (const p of [kim, nia]) await heard(p, "Host", "welcome both");
  const quick = await kim.text(`${TALK} [data-line]`);
  await kim.tap(`${TALK} [data-line]`);
  for (const p of [zoe, nia]) await heard(p, "Kim", quick);
  await write(nia, "hi from me");
  for (const p of [zoe, kim]) await heard(p, "Nia", "hi from me");
  check("chat: the host and two guests hear each other, each by name", true);
  const niaIs = item(zoe, "hi from me").from, hostIs = item(kim, "welcome both").from, kimIs = zoe.last("chat").items.find((i) => i.name === "Kim").from;
  check("chat: everybody has one number on the others' phones, and is 0 on their own", new Set([niaIs, hostIs, kimIs]).size === 3 && [niaIs, hostIs, kimIs].every((n) => n > 1_000_000)
    && item(kim, "hi from me").from === niaIs && item(nia, "welcome both").from === hostIs && nia.last("chat").items.find((i) => i.name === "Kim" && i.k === "line")?.from === kimIs
    && item(zoe, "welcome both").from === 0 && item(nia, "hi from me").from === 0, JSON.stringify([niaIs, hostIs, kimIs]));
  const talkAt = zoe.last("chat").table;
  const posed = await kim.say({ type: "chat.send", table: talkAt, k: "text", x: "who said this", from: niaIs, name: "Nia", seat: 2 });
  await heard(zoe, "Kim", "who said this");
  check("chat: nobody can speak as somebody else", posed === "ok" && item(zoe, "who said this").from === kimIs && !(await reads(zoe, "Nia", "who said this")), posed);

  await kim.tap(`${TALK} [data-action="talk-menu"]`);
  await kim.tap('[data-action="talk-mute"][data-friend="Nia"]');
  await kim.tap(`${TALK} [data-action="talk-menu"]`);
  await write(nia, "can Kim read this");
  await heard(zoe, "Nia", "can Kim read this");
  await until(() => item(kim, "can Kim read this"), "Nia's words at Kim's phone");
  await heard(kim, "Nia", "Nia said something");
  check("chat: muted on one phone, read on the other", !/can Kim read this|hi from me/.test(await kim.text("body")) && (await reads(zoe, "Nia", "can Kim read this")));
  await zoe.shot("08-host-chat");
  await kim.shot("09-kim-nia-muted");

  const atTheDoor = await olaf.say({ type: "chat.send", table: talkAt, k: "text", x: "let me in" });
  const spoken = /only Kim is here|welcome both|hi from me|who said this|can Kim read this/;
  check("chat: at the door nothing is heard, nothing is shown and nothing can be said", atTheDoor === "not_allowed" && !olaf.frames.some((m) => m.type === "chat") && !spoken.test(JSON.stringify(olaf.frames))
    && !(await olaf.has(`${TALK}, [data-action="talk-peek"]`)) && ![zoe, kim, nia].some((p) => item(p, "let me in")), atTheDoor);

  const out = await zoe.say({ type: "seat.remove", seat: zoe.last("seats").list.find((s) => s.label === "Nia").seat });
  await nia.see('[data-screen="visit-over"]');
  nia.gone = true;
  await until(() => zoe.last("seats").list.length === 1 && zoe.last("chat").peers === 1, "Nia to be out");
  await write(zoe, "Nia has gone");
  await heard(kim, "Host", "Nia has gone");
  await sleep(1000);   // for what would be on its way to her
  check("chat: who was removed gets nothing more, and nothing of it is left on the screen", out === "ok" && !JSON.stringify(nia.frames).includes("Nia has gone") && !(await nia.has(TALK)) && !spoken.test(await nia.text("body")), out);
  check("chat: what they said stays for the others", (await zoe.page.locator(`${TALK} li.gone`).allInnerTexts()).some((l) => l.includes("can Kim read this")) && item(zoe, "can Kim read this").seat === -1 && item(zoe, "can Kim read this").from === niaIs);
  await zoe.tap('[data-knock] [data-action="not-them"]:not([disabled])');
  await olaf.see('[data-screen="visit-over"]');
  olaf.gone = true;
  check("table: and it stays when she goes", wishes() === `${dealWas} 1 true 1 true`, wishes());

  // -------- and they play
  await zoe.tap('[data-action="wish-1"]');
  const card1 = zoe.last("local.options") && kim.last("table").deal[1];
  await zoe.tap('[data-action="local-start"]');
  await zoe.see('.banner.yours[data-phase="ordering"]', 60_000);
  started(zoe, kim);
  const go = game.local.starts.at(-1);
  check("start: the picked card, for the two of them", go.people.join() === ",Kim" && go.worms === card1.worms && go.opponents === card1.opponents, JSON.stringify([go, card1]));
  await kim.see(TALK);
  await write(kim, "good luck, Host");
  await heard(kim, "you", "good luck, Host");
  // The stand-in's teams have other colours than the seats: the host's is blue, and the next one red.
  const teamOf = (p, words) => item(p, words)?.team, RED = "rgb(239, 62, 70)", BLUE = "rgb(47, 127, 232)";
  const teamsTold = (p) => teamOf(p, "Nia has gone") === 0 && teamOf(p, "good luck, Host") === 1 && teamOf(p, "can Kim read this") === -1;
  await until(() => teamsTold(zoe) && teamsTold(kim), "the teams in the chat").catch(() => {});
  check("chat: the PC says whose team is whose in the match, and that one who has gone has none", teamsTold(zoe) && teamsTold(kim), JSON.stringify([zoe, kim].map((p) => p.last("chat").items)));
  /** Of `p`: the marks in its chat and in its list of teams are the same, for the host (blue) and for Kim (red). The card may bring
   *  computer teams: they are in the list of teams, after the people, with marks of their own. */
  const sameMarks = async (p, host, kims) => {
    const m = await marksOf(p.page), all = Object.entries(m.teams), own = all.find(([name]) => name.endsWith("(you)"))?.[1], other = all.find(([name]) => !name.endsWith("(you)"))?.[1];
    const [hostTeam, kimTeam] = host === "you" ? [own, other] : [other, own];
    const marks = all.map(([, mark]) => mark);
    return { ok: all.length === 2 + go.opponents && new Set(marks).size === marks.length && m.chat[host] === hostTeam && m.chat[kims] === kimTeam && hostTeam.endsWith(BLUE) && kimTeam.endsWith(RED) && (m.chat.Nia ?? "dashed") === "dashed", nia: m.chat.Nia, told: JSON.stringify(m) };
  };
  const atKims = await sameMarks(kim, "Host", "you");
  check("chat: on a guest's phone everybody has the mark of their team on the map, and Nia, who has gone, the dashed one", atKims.ok && atKims.nia === "dashed", atKims.told);
  await kim.page.locator(TALK).scrollIntoViewIfNeeded();
  await kim.page.screenshot({ path: join(shots, "10-kim-chat-in-the-match.png") });
  t = await play(zoe);
  check("start: the host's turn", t.order.team === 0 && t.result.team === 0, JSON.stringify(t.order));
  game.nextTurn();
  await zoe.see(TALK);
  check("chat: in the match, what was said during the host's turn is there after it", await heard(zoe, "Kim", "good luck, Host"));
  await zoe.leave('[data-juice="reveal"]');   // the level lies over it for a moment
  const atZoes = await sameMarks(zoe, "you", "Kim");
  check("chat: and on the host's", atZoes.ok, atZoes.told);
  await zoe.page.locator(TALK).scrollIntoViewIfNeeded();
  await zoe.page.screenshot({ path: join(shots, "11-host-chat-in-the-match.png") });
  t = await play(kim);
  check("start: and that of the one who came by the link", t.order.team === 1 && t.result.team === 1, JSON.stringify(t.order));

  // -------- over the whole run
  const told = leaks();
  check("frames: no phone was ever sent another player's options, puzzle, level or result", told.length === 0, told.slice(0, 6).join(" | "));
  const kinds = new Set(all.filter((p) => p !== ann && p !== zoe).flatMap((p) => p.frames.map((m) => m.type)));
  check("frames: nothing of the owner's was sent to a guest", !["local", "local.options", "seats", "game", "social", "lobby", "ai", "presets"].some((k) => kinds.has(k)), [...kinds].join());
  // Table talk is theirs too, but only the party's, and only once they are in.
  const strays = [];
  for (const p of all.filter((x) => x !== ann && x !== zoe)) {
    let isIn = false;
    for (const m of p.frames) {
      if (m.type === "guest") isIn = !m.waiting;
      if (m.type === "chat" && (!isIn || m.items.some((i) => i.from !== 0 && i.from <= 1_000_000))) strays.push(`${p.who}: ${JSON.stringify(m)}`);
    }
  }
  check("frames: a guest has only the party's chat, and none at the door", kinds.has("chat") && strays.length === 0, strays.slice(0, 3).join(" | "));
  check("the PC's log names nobody, holds no link and nothing that was said", !/Sam|Kim|Leo|Nia|Olaf|Player 3|&s=|&j=/.test(pcLog()) && !spoken.test(pcLog()) && !/said in the match|let me in|good luck/.test(pcLog()));
  check("no script or console errors", errors.length === 0, errors.join(" | "));
} catch (e) {
  check("run", false, String(e.stack ?? e).split("\n").slice(0, 6).join(" | "));
  for (const p of here()) await p.shot(`fail-${p.who}`).catch(() => {});
  for (const p of all) console.log(p.who, JSON.stringify(p.frames.filter((m) => !["pong", "terrain", "things", "icons", "weapons"].includes(m.type)).slice(-6)).slice(0, 1500));
  try { console.log(pcLog()); } catch { /* none */ }
  console.log(game.calls.slice(-10).join("\n"));
}

await browser?.close();
await stopHelper();
game.stop();
app.close();
relay.stop();
try { rmSync(scratch, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch { /* still locked */ }
console.log(failed ? `several phones: ${failed} FAILED` : "several phones: passed");
process.exit(failed ? 1 : 0);
