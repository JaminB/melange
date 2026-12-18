// Several phones at one PC (protocol section 15) with only the game stood in: the real Melange.exe --phone (the test-hooks
// build), the built app on separate phones in headless Edge, the relay in wrangler's local runtime and fake-oasis.mjs with
// up to four teams. Every app message a phone gets is kept as it was decrypted, so what is checked is what arrived.
//   node web/phone/test/seats-real.mjs <built app folder> <relay port> <test Melange.exe> [<screenshot folder>]   (test.ps1 -Full)
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { chromium } from "playwright-core";
import { startRelay } from "../../../relay/test/start.mjs";
import { serve } from "./fake-helper.mjs";
import { startFakeOasis } from "./fake-oasis.mjs";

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
/** Keeps what the page decrypts, and lets the test put its own words in place of the app's next ping: what a changed
 *  app could send over that phone's link, with that phone's keys. */
const tapChannel = () => {
  const s = crypto.subtle, decrypt = s.decrypt.bind(s), encrypt = s.encrypt.bind(s);
  const ours = (a) => a?.additionalData?.length === 1 && a.additionalData[0] === 2;   // the secure channel's frames
  window.__say = [];
  s.decrypt = async (a, k, d) => {
    const plain = await decrypt(a, k, d);
    if (ours(a)) window.__frame(new TextDecoder().decode(plain));
    return plain;
  };
  s.encrypt = (a, k, d) => encrypt(a, k, ours(a) && window.__say.length && new TextDecoder().decode(d).startsWith('{"type":"ping"') ? new TextEncoder().encode(window.__say.shift()) : d);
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
  if (/#p=2&/.test(url)) {   // a guest's, from the Camera
    await p.see('[data-screen="join-ask"]');
    await p.tap('[data-action="join-yes"]');
  }
  return p;
}
async function invite(owner) {
  const old = owner.last("seats")?.code?.link;
  await owner.tap('[data-action="add-player"]');
  await owner.see('[data-screen="add-player"] .qr');
  await until(() => { const l = owner.last("seats")?.code?.link; return l && l !== old; }, "a new code");
  await owner.tap('[data-action="seat-share"]');
  return until(() => owner.page.evaluate(() => window.shared.at(-1)?.url), "the link");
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
    await until(() => game.orders.at(-1).turn === key && game.orders.at(-1).target === target, `${p.who}'s target`);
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

let ann, sam, mia, zoe;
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
  await ann.see('[data-card="players"]');
  if (await ann.has('[data-action="howto-skip"]')) await ann.tap('[data-action="howto-skip"]');
  check("real: with the real helper too, one way to add a player", (await ann.has('[data-action="add-player"]')) && !(await ann.has("[data-seat]")));
  const link = await invite(ann);
  check("real: the helper's link is a guest's, and not the owner's", /#p=2&.*&g=1$/.test(link) && link.startsWith(app.url) && !link.includes(first.link.split("&")[1]));
  sam = await add("Sam", link);
  await sam.see('[data-screen="name"]');
  check("real: the first thing a guest hears is that it is one", sam.frames.find((m) => m.type !== "pong")?.type === "guest", sam.frames.slice(0, 3).map((m) => m.type).join());
  await sam.page.locator(".name-input").fill("Sam");
  await sam.tap('[data-action="name-ok"]');
  await sam.see('[data-screen="waiting-room"]');
  await ann.see('[data-came-in="Sam"]');
  mia = await add("Mia", await invite(ann));
  await mia.see('[data-screen="name"]');
  await mia.tap('[data-action="name-skip"]');
  await mia.see('[data-screen="waiting-room"]');
  await ann.see('[data-seat="2"]');
  check("names: the PC says what everybody is called, and tells each guest their own", ann.last("seats").list.map((s) => s.label).join() === "Sam,Player 3" && mia.last("guest").label === "Player 3", JSON.stringify(ann.last("seats").list));
  check("names: the list says Sam, and Player 3 for the one with no name", /Sam/.test(await ann.text('[data-seat="1"]')) && /Player 3/.test(await ann.text('[data-seat="2"]')));
  await until(() => ann.last("seats").list.every((s) => s.online), "both guests online");

  // -------- a match of the three of them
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
  const ends = game.local.ends.length, starts = game.local.starts.length;
  const asked = [{ type: "local.end", match: ann.last("local").match, confirm: true }, { type: "seat.invite" }, { type: "seat.remove", seat: 2 }, { type: "local.start", opponents: 3, skill: 1, worms: 1, mode: "", map: "" }, { type: "game", action: "restart", rev: 1, confirm: true },
    { type: "lobby.host" }, { type: "chat.send", text: "hello" }].map((m) => ({ ...m, id: `no-${m.type}` }));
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
    && ann.last("seats").list.length === 2 && !ann.last("seats").code && game.inMatch(), codes.join());

  // -------- the helper is ended in the middle of Sam's turn
  if (!(await sam.has('.banner.yours[data-phase="ordering"]'))) { for (let i = 0; i < 3; i++) game.nextTurn(); await sam.see('.banner.yours[data-phase="ordering"]'); }
  await stopHelper();
  const marks = here().map((p) => p.frames.length);
  startHelper();
  await until(() => here().every((p, i) => p.frames.slice(marks[i]).some((m) => m.type === "state" && m.teams.some((x) => x.yours))), "every phone to be back in the match", 90_000);
  await everybodySees("Fremen,Sam,Player 3", "the names after the restart");
  check("restart: names and teams are as they were", here().every((p, i) => p.last("state").teams[i].yours));
  check("restart: each phone is told it is a guest before anything else", [sam, mia].every((p) => p.frames.slice(marks[here().indexOf(p)]).find((m) => m.type !== "pong")?.type === "guest"));
  game.nextTurn();
  await mia.see('.banner.yours[data-phase="ordering"]');
  t = await play(mia, 4);
  check("restart: and the next order is for the right team", t.order.team === 2 && t.result.team === 2 && t.result.target === 4, JSON.stringify(t.order));

  // -------- removed in the middle of a match, in their own turn
  game.nextTurn();
  await ann.see('.banner.yours[data-phase="ordering"]');
  game.nextTurn();
  await sam.see('.banner.yours[data-phase="ordering"]');
  const before = game.answers.length;
  check("remove: in the middle of the match", (await ann.say({ type: "seat.remove", seat: 1 })) === "ok");
  await sam.see('[data-screen="visit-over"]');
  check("remove: the guest's phone says so", /not in this game any more/.test(await sam.text('[data-screen="visit-over"]')));
  sam.gone = true;
  await everybodySees("Fremen,Harkonnen,Player 3", "the names with Sam gone");
  check("remove: nobody else's name or number changes, and the team left behind has the game's own name", true);
  await ann.shot("02-owner-sam-removed");
  game.nextTurn();
  t = await play(mia, 1);
  check("remove: the other guest keeps their team", t.order.team === 2 && t.result.team === 2, JSON.stringify(t.order));
  check("remove: and Sam's turn was nobody's", game.answers.length === before + 1);

  // -------- leaving
  game.nextTurn();
  await ann.see('.banner.yours[data-phase="ordering"]');
  await mia.tap('[data-action="leave-seat"]');
  await mia.tap('[data-action="confirm-leave"]');
  await until(() => ann.last("seats").list.length === 0, "the seat to be free");
  mia.gone = true;
  await everybodySees("Fremen,Harkonnen,Corrino", "the game's names");
  t = await play(ann, 8);
  check("leave: the owner plays on", t.order.team === 0 && t.result.target === 8 && existsSync(join(dataDir, "guests.bin")) === false, JSON.stringify(t.order));

  // -------- names when somebody sits out: the one who plays is second in the match and third on the list
  await ann.tap('[data-action="local-end"]');
  await ann.tap('[data-action="confirm-end"]');
  await ann.see('[data-card="players"]');
  sam = await add("Sam again", await invite(ann));
  await sam.see('[data-screen="name"]');
  await sam.page.locator(".name-input").fill("Sam");
  await sam.tap('[data-action="name-ok"]');
  await ann.see('[data-came-in="Sam"]');
  mia = await add("Mia again", await invite(ann));
  await mia.see('[data-screen="name"]');
  await mia.tap('[data-action="name-skip"]');
  await mia.see('[data-screen="waiting-room"]');
  const [samSeat, miaSeat] = await until(() => { const l = ann.last("seats").list; return l.length === 2 && l.every((s) => s.online) && l.map((s) => s.seat); }, "two more guests");
  const called = /Player \d+/.exec(await ann.text(`[data-seat="${miaSeat}"]`))[0];
  await ann.tap(`[data-seat="${samSeat}"] .seat-pick`);
  await ann.tap('[data-action="local-change"]');
  await ann.tap('[data-pick="opponents:1"]');
  check("names: the line above the start has them as the list does", (await ann.text("[data-local-picks]")).startsWith(`You and ${called} · 1 opponent`), await ann.text("[data-local-picks]"));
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
  check("another phone: it starts with nobody, and nothing is left on the PC", zoe.last("seats").list.length === 0 && !existsSync(join(dataDir, "guests.bin")));

  // -------- over the whole run
  const told = leaks();
  check("frames: no phone was ever sent another player's options, puzzle, level or result", told.length === 0, told.slice(0, 6).join(" | "));
  const kinds = new Set([sam, mia].flatMap((p) => p.frames.map((m) => m.type)));
  check("frames: nothing of the owner's was sent to a guest", !["local", "local.options", "seats", "game", "social", "lobby", "chat", "ai", "presets"].some((k) => kinds.has(k)), [...kinds].join());
  check("the PC's log names nobody and holds no link", !/Sam|Player 3|&s=|&j=/.test(pcLog()));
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
