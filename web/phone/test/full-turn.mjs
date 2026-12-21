// The whole phone companion with only the game stood in: the built web app in headless Edge at phone size, the relay in
// wrangler's local runtime, the real Melange.exe --phone (a test-hooks build, see main_phone.cpp) and fake-oasis.mjs.
//   .\web\phone\test.ps1 -Full        (builds both and runs this)
//   node web/phone/test/full-turn.mjs <built app folder> <relay port> <test Melange.exe> [<screenshot folder> [<test window.exe>]]
// The test window (tests/phone_test_window.cpp) stands in for the game's window in the live video checks.
import { execFileSync, spawn } from "node:child_process";
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { chromium } from "playwright-core";
import { startRelay } from "../../../relay/test/start.mjs";
import { startPushService, vapidValid } from "../../../relay/test/push-service.mjs";
import { newKeys } from "../../../relay/scripts/vapid.mjs";
import { pushStub, setVisible } from "./push-stub.mjs";
import { startFakeOasis } from "./fake-oasis.mjs";
import { serve } from "./fake-helper.mjs";

const [dist, port, exe, shots = "web/phone/test/out/full", testWindow = ""] = process.argv.slice(2);
mkdirSync(shots, { recursive: true });
let failed = 0;
const check = (name, ok, detail = "") => {
  if (!ok) failed++;
  console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function until(what, label, ms = 20_000) {
  const end = Date.now() + ms;
  for (;;) {
    let v;
    try { v = what(); } catch { /* a file being replaced */ }
    if (v) return v;
    if (Date.now() > end) throw new Error(`timed out waiting for ${label}`);
    await sleep(100);
  }
}

// ---------------------------------------------------------------- live video (protocol section 9)
let windowProcess = null;
function openWindow(gameDir, args = []) {
  const at = join(gameDir, "WormsMayhem.exe");
  copyFileSync(testWindow, at);
  windowProcess = spawn(at, args, { stdio: "ignore" });
}
function closeWindow() {
  if (windowProcess && windowProcess.exitCode === null) windowProcess.kill();
}
/** The helper's capture processes: their ids and CPU seconds. */
const captures = () => {
  const out = execFileSync("powershell", ["-NoProfile", "-Command",
    `@(Get-CimInstance Win32_Process -Filter "ParentProcessId=${helper.pid}" | Where-Object CommandLine -like '*--phone-capture*' | ForEach-Object { "$($_.ProcessId):$(($_.KernelModeTime + $_.UserModeTime) / 1e7)" }) -join ','`]).toString().trim();
  return out ? out.split(",").map((s) => { const [pid, cpu] = s.split(":"); return { pid: Number(pid), cpu: Number(cpu) }; }) : [];
};
const cpuOf = (pid) => Number(execFileSync("powershell", ["-NoProfile", "-Command",
  `$p = Get-CimInstance Win32_Process -Filter "ProcessId=${pid}"; ($p.KernelModeTime + $p.UserModeTime) / 1e7`]).toString().trim());

/** Watches decoded frames for `ms`: the test window's clock in each gives its age. */
const watchFrames = (page, ms) => page.evaluate((ms) => new Promise((done) => {
  const v = document.querySelector(".live video");
  const c = document.createElement("canvas");
  const ages = [];
  let frames = 0, bad = 0, middle = null;
  const t0 = performance.now();
  const next = (_now, meta) => {
    const shown = Date.now();
    c.width = v.videoWidth;
    c.height = v.videoHeight;
    const g = c.getContext("2d", { willReadFrequently: true });
    g.drawImage(v, 0, 0);
    let n = 0;
    for (let i = 0; i < 32; i++) n = n * 2 + (g.getImageData(Math.floor(((i + 0.5) * c.width) / 32), Math.floor(c.height / 8), 1, 1).data[1] > 128 ? 1 : 0);
    const age = ((shown % 2 ** 32) - n + 2 ** 32) % 2 ** 32;
    if (age < 5000) ages.push(age);
    else bad++;
    middle = [...g.getImageData(c.width >> 1, c.height >> 1, 1, 1).data].slice(0, 3);
    frames++;
    if (performance.now() - t0 < ms) return v.requestVideoFrameCallback(next);
    ages.sort((a, b) => a - b);
    const at = (q) => ages[Math.min(ages.length - 1, Math.floor(q * ages.length))];
    done({ frames, bad, fps: (frames * 1000) / (performance.now() - t0), median: at(0.5), p95: at(0.95), width: c.width, height: c.height, middle });
  };
  v.requestVideoFrameCallback(next);
}), ms);

const rtcStats = (page) => page.evaluate(async () => {
  const out = { bytes: 0, decoded: 0, decoder: "", lost: 0, at: performance.now() };
  for (const r of (await window.__pc.getStats()).values()) {
    if (r.type !== "inbound-rtp" || r.kind !== "video") continue;
    out.bytes = r.bytesReceived;
    out.decoded = r.framesDecoded;
    out.decoder = r.decoderImplementation ?? "";
    out.lost = r.packetsLost;
  }
  return out;
});

async function videoChecks({ page, gameDir, onPath, freshTurn }) {
  const playing = (timeout = 30_000) => see('.live[data-live="playing"]', timeout);
  const gone = () => page.locator('.live[data-live="playing"]').first().waitFor({ state: "detached", timeout: 30_000 });
  const log = () => readFileSync(join(dataDir, "phone.log"), "utf8");
  const none = async (label) => { await until(() => captures().length === 0, label, 15_000); };

  await freshTurn();
  await sleep(2000);
  const shownMap = () => page.locator(".map").isVisible();
  const whole = () => page.evaluate(() => [document.documentElement.scrollHeight, innerHeight]);
  const screen = (name) => page.screenshot({ path: join(shots, `${name}.png`) });   // what fits, not the whole page
  check("video: ordering starts on the map, and nothing is captured for it",
    (await shownMap()) && captures().length === 0 && (await page.locator('[data-view="map"]').getAttribute("aria-pressed")) === "true");
  await tap('[data-view="game"]');
  await sleep(2000);
  check("video: no game window: the map stays", (await page.locator('.live[data-live="playing"]').count()) === 0
    && (await shownMap()) && (await page.locator('[role="alert"]').count()) === 0);

  openWindow(gameDir, ["--cover"]);
  await playing();
  await sleep(2000);
  const [capture] = captures();
  const helperCpu = cpuOf(helper.pid), before = await rtcStats(page);
  const seen = await watchFrames(page, 10_000);
  const after = await rtcStats(page);
  const cpu = captures()[0].cpu - capture.cpu, hcpu = cpuOf(helper.pid) - helperCpu, seconds = (after.at - before.at) / 1000;
  const encoder = [...log().matchAll(/video: (encoder: .*)/g)].at(-1)?.[1] ?? "?";
  console.log(`     video: ${seen.width}x${seen.height}, ${seen.fps.toFixed(1)} fps presented, ${((after.decoded - before.decoded) / seconds).toFixed(1)} fps decoded, `
    + `age median ${seen.median} ms p95 ${seen.p95} ms (${seen.bad} unreadable), ${(((after.bytes - before.bytes) * 8) / seconds / 1e6).toFixed(2)} Mbit/s, lost ${after.lost}`);
  console.log(`     video: ${encoder}; decoder ${after.decoder}; CPU capture ${((cpu / seconds) * 100).toFixed(1)}% of one core, helper ${((hcpu / seconds) * 100).toFixed(1)}%`);
  check("video: frames of the game window are decoded on the phone", seen.width === 1280 && seen.height === 720 && seen.fps > 20 && seen.bad === 0, JSON.stringify(seen));
  check("video: a window over the game's is not in the picture", !(seen.middle[0] > 180 && seen.middle[1] < 80 && seen.middle[2] < 80), String(seen.middle));
  check("video: the game takes the map's place", !(await shownMap()));
  const view = page.viewportSize();
  for (const height of [view.height, 763]) {
    await page.setViewportSize({ width: view.width, height });
    await sleep(300);
    const [high, room] = await whole();
    check(`video: with the game up, orders and weapons fit ${view.width}x${height}`, high <= room, `${high} of ${room}`);
    await screen(`09a-video-${height}`);
  }
  await page.setViewportSize(view);

  await tap('[data-view="map"]');
  await none("the capture to stop");
  check("video: choosing the map stops the capture and brings it back", (await page.locator(".live video").count()) === 0 && (await shownMap()));
  await screen("09b-video-map");
  await tap('[data-view="game"]');
  await playing();
  check("video: choosing the game brings the picture back", captures().length === 1);

  closeWindow();
  await gone();
  await none("the capture to stop");
  check("video: the game window closing gives the map back",
    (await shownMap()) && (await page.locator("[data-worm]").count()) === 5 && (await page.locator('[role="alert"]').count()) === 0);
  openWindow(gameDir, ["--width", "1600", "--height", "900", "--seconds", "600"]);   // bigger than 720p, and on a 1080p screen
  await playing();
  const big = await watchFrames(page, 3000);
  check("video: a bigger window is sent at 720p", big.width === 1280 && big.height === 720 && big.bad === 0, JSON.stringify(big));
  // A minimised game repeats its last picture: the map comes back and says why.
  const showWindow = (how) => execFileSync("powershell", ["-NoProfile", "-Command",
    `Add-Type -Name W -Namespace T -MemberDefinition '[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int n);'; [T.W]::ShowWindow((Get-Process -Id ${windowProcess.pid}).MainWindowHandle, ${how}) | Out-Null`]);
  // Again and again, with a capture well past the 4 s it gives a window that shows nothing: the same one goes on through all of it.
  const ended = () => log().split("video: stopped, no_window").length - 1;
  const endedBefore = ended(), [steady] = captures();
  await sleep(5000);
  const rounds = [];
  let saysSo = true;
  for (let i = 0; i < 6; i++) {
    showWindow(6);
    await gone();
    await see("text=The game is minimised on your PC");
    saysSo &&= await shownMap();
    await sleep((i % 3) * 800);
    showWindow(9);
    await playing();
    // From here on the picture stays: every moment without it is noted, however short.
    rounds.push(await page.evaluate(() => new Promise((done) => {
      const lost = [], look = () => {
        if (document.querySelector(".live")?.dataset.live !== "playing") lost.push(document.querySelector("[data-video-note]")?.textContent ?? "no picture");
      };
      const eye = new MutationObserver(look);
      eye.observe(document.body, { subtree: true, childList: true, attributes: true, characterData: true });
      look();
      setTimeout(() => { eye.disconnect(); done(lost); }, 2500);
    })));
  }
  check("video: a minimised game gives the map back and says so, six times", saysSo);
  check("video: restored, the picture is back and stays, six times", rounds.every((lost) => !lost.length) && !(await shownMap()), JSON.stringify(rounds));
  check("video: one capture went on through all of it", ended() === endedBefore && captures().map((c) => c.pid).join() === String(steady.pid), `${ended() - endedBefore} ended`);

  // A window that never gives a picture (minimised before anybody asks) is given up, and is there again once it does.
  await tap('[data-view="map"]');
  await none("the capture to stop");
  showWindow(6);
  await sleep(500);
  const asked = Date.now(), endedThen = ended();
  await tap('[data-view="game"]');
  await until(() => ended() > endedThen, "the window with no picture to be given up", 20_000);
  const patience = Date.now() - asked;
  await see("text=The game has no window to show");
  check("video: a window that never gives a picture ends with no_window, after about 4 s", patience > 3500 && patience < 10_000 && (await shownMap()), `${patience} ms`);
  showWindow(9);
  await playing();
  check("video: and once it has one, the picture comes", !(await shownMap()));

  game.nextTurn();
  await other();
  await playing();
  check("video: on another team's turn the video is up without asking", !(await shownMap()));
  const box = await page.locator(".live video").boundingBox();
  check("video: edge to edge and large", box.width >= view.width - 1 && box.height >= view.width * 0.7 && box.y < view.height / 4, JSON.stringify(box));
  await screen("09c-video-other-turn");
  await tap('[data-action="video-size"]');
  const full = await page.locator(".live video").boundingBox();
  check("video: full screen turns it to fill the phone", full.height >= view.height * 0.9 && full.width >= view.width * 0.9, JSON.stringify(full));
  await screen("09d-video-full-screen");
  await tap('[data-action="video-size"]');
  await tap('[data-view="map"]');
  await none("the capture to stop");
  await sleep(1500);
  check("video: the map stays for the rest of the turn", (await shownMap()) && captures().length === 0);

  // The player's own turn: the puzzle is left alone, the level is said, then the worm is watched.
  game.nextTurn({ actMs: 8000 });
  await see('.banner.yours[data-phase="ordering"]');
  await none("the capture to stop");
  check("video: the player's own turn is back to planning, with nothing captured", (await shownMap()) && captures().length === 0);
  await brain();
  await see('[data-screen="puzzle"]');
  const mine = await solve();
  check("video: nothing is captured while the move is being chosen", captures().length === 0 && (await page.locator(".live video").count()) === 0);
  await screen("09e-puzzle");
  await tap('[data-action="play"]');
  await see('[data-juice="reveal"]');
  const revealed = Date.now();
  await playing();
  const waited = Date.now() - revealed;
  console.log(`     video: playing ${waited} ms after the level was said`);
  check("video: the move played, the video is up by itself with the level said", waited < 3000 && (await page.locator('[data-screen="puzzle"]').count()) === 0, `${waited} ms`);
  await screen("09f-reveal");
  const strip = await page.locator('[data-juice="reveal"][data-strip] .reveal-card').boundingBox();
  const picture = await page.locator(".live video").boundingBox();
  check("video: the level is a strip above the picture, not over it", strip.y + strip.height <= picture.y + 8, JSON.stringify([strip, picture]));
  await page.locator('[data-juice="reveal"]').waitFor({ state: "detached", timeout: 5000 });
  const gone_ = Date.now() - revealed;
  check("video: and it goes by itself in under 4 s", gone_ < 4000, `${gone_} ms`);
  await screen("09g-own-turn-acting");
  await see('[data-screen="result"]', 30_000);
  check("video: the result is under the video, not over it", await page.evaluate(() =>
    document.querySelector('[data-screen="result"]').getBoundingClientRect().top >= document.querySelector(".live video").getBoundingClientRect().bottom));
  await screen("09h-result-under-video");

  // The map chosen holds for that turn only.
  await tap('[data-view="map"]');
  await none("the capture to stop");
  game.nextTurn();
  await other();
  await playing();
  check("video: the next turn starts from video again", !(await shownMap()));

  // Turned off, it is only on asking.
  await tap('[data-action="auto-video"]');
  await gone();
  await none("the capture to stop");
  game.nextTurn();
  await see('.banner.yours[data-phase="ordering"]');
  game.nextTurn();
  await other();
  await sleep(2000);
  check("video: with the switch off the map stays", (await shownMap()) && captures().length === 0);
  await screen("09i-auto-off");
  await tap('[data-view="game"]');
  await playing();
  check("video: and Video still shows it", !(await shownMap()));
  await tap('[data-view="map"]');
  await tap('[data-action="auto-video"]');
  check("video: the map chosen for this turn holds with the switch on again", await shownMap());
  await tap('[data-view="game"]');
  await playing();

  await page.evaluate(() => Object.assign(window, { __mute: true }));
  await onPath("relay");
  await none("the capture to stop");
  check("video: the phone leaving the direct path stops the capture", (await page.locator(".live").count()) === 0);
  await see("text=No video without a direct link", 20_000);
  check("video: with no direct link the map is there and says why", await shownMap());
  await screen("09j-no-direct-link");
  await page.evaluate(() => Object.assign(window, { __mute: false }));
  await onPath("direct", 90_000);
  await playing();
  closeWindow();
  await gone();
}

// ---------------------------------------------------------------- starting and restarting the game (protocol section 10)
// The stand-in exe in the test's game folder is "the game"; the helper's fake Steam starts it and the fake Oasis stands
// for what it serves once up.
const standIns = (gameDir) => execFileSync("powershell", ["-NoProfile", "-Command",
  `@(Get-CimInstance Win32_Process -Filter "Name='WormsMayhem.exe'" | Where-Object ExecutablePath -eq '${join(gameDir, "WormsMayhem.exe")}' | ForEach-Object ProcessId) -join ','`])
  .toString().trim().split(",").filter(Boolean).map(Number);

async function powerChecks({ page, gameDir }) {
  const behave = (words) => writeFileSync(join(gameDir, "fake-game.txt"), words);
  const starts = () => { try { return readFileSync(join(gameDir, "fake-game.log"), "utf8").split("start").length - 1; } catch { return 0; } };
  const state = (s, timeout = 40_000) => see(`[data-game="${s}"]`, timeout);
  const button = () => text('[data-action="game-power"]');
  const log = () => readFileSync(join(dataDir, "phone.log"), "utf8");
  await stopHelper();
  copyFileSync(testWindow, join(gameDir, "WormsMayhem.exe"));
  behave("");
  rmSync(join(gameDir, "fake-game.log"), { force: true });
  game.endMatch();
  game.close();
  startHelper({ power: true });
  await state("closed");
  await shot("10-game-closed");
  // Both ways to play start the game too, so its own button is a quiet one below them.
  await see('[data-door="party"]');
  check("power: a closed game, and one button", (await button()) === "Start the game" && (await page.locator('[data-action="game-power"]').count()) === 1
    && (await page.locator('[data-action="game-power"].quiet').count()) === 1 && (await page.locator("button.primary").count()) === 0);

  await tap('[data-action="game-power"]');
  await state("starting");
  await shot("11-game-starting");
  await until(() => standIns(gameDir).length === 1, "the stand-in game");
  await game.reopen();
  await state("running");
  await shot("12-game-running");
  check("power: started from the phone, once", starts() === 1 && standIns(gameDir).length === 1);
  await until(() => game.calls.some((c) => c.startsWith("local.status")), "the question to an older game");
  await page.locator('[data-door="party"]').waitFor({ state: "detached" });
  check("local: an older game has none: nothing of it is shown", (await page.locator('[data-card="again"], [data-screen="party"]').count()) === 0);

  game.online = true;
  game.startMatch();
  game.nextTurn();
  await see('.banner.yours[data-phase="ordering"]');
  const restart = async () => {
    await tap('[data-action="game-power"]');
    await see('[data-screen="confirm-restart"]');
    await sleep(500);
    await tap('[data-action="confirm-restart"]');
  };
  await page.locator('[data-action="game-power"]:not([disabled])').waitFor();
  await tap('[data-action="game-power"]');
  await see('[data-screen="confirm-restart"]');
  // The wording follows what the PC says, which may be a moment behind the match screen.
  await see("text=other players").catch(() => {});
  await shot("13-confirm-restart");
  check("power: the question is on the screen", await page.locator('[data-action="confirm-restart"]').evaluate((b) => b.getBoundingClientRect().bottom <= innerHeight));
  const warning = await text('[data-screen="confirm-restart"]');
  check("power: a restart says the match is abandoned, and that others are in it", /abandoned/.test(warning) && /other players/.test(warning), warning);
  const [before] = standIns(gameDir);
  await tap('[data-action="cancel-restart"]');
  await sleep(1500);
  check("power: No leaves the game alone", standIns(gameDir)[0] === before && starts() === 1);

  behave("hang");   // the next one stops answering after a second
  await restart();
  await until(() => starts() === 2 && standIns(gameDir).length === 1 && standIns(gameDir)[0] !== before, "the restart", 40_000);
  check("power: a restart closes the game and starts it again", !/did not close by itself/.test(log()));
  await state("unresponsive");
  await shot("14-game-not-responding");
  check("power: a hung game is said", (await button()) === "Restart the game");
  const [hung] = standIns(gameDir);
  behave("crash");   // and the one after that dies two seconds in
  await sleep(4000);   // the pause between attempts
  await restart();
  await until(() => starts() === 3, "the forced restart", 40_000);
  check("power: a hung game is ended by force", /did not close by itself: ending it/.test(log()) && !standIns(gameDir).includes(hung));
  game.endMatch();
  game.close();
  await state("crashed");
  await shot("15-game-crashed");
  check("power: a crash is said", (await button()) === "Start the game");
  behave("");
  await sleep(4000);
  await tap('[data-action="game-power"]');
  await until(() => starts() === 4 && standIns(gameDir).length === 1, "the start after the crash", 40_000);
  await game.reopen();
  await state("running");
  check("power: and it starts again", starts() === 4);
  game.online = false;
  await localChecks({ gameDir, starts, state });
  for (const pid of standIns(gameDir)) process.kill(pid);
  await state("closed");
}

// ---------------------------------------------------------------- playing a local match (protocol section 14)
async function localChecks({ gameDir, starts, state }) {
  const home = (timeout) => see('[data-door="party"]', timeout);
  const again = (timeout) => see('[data-action="again"]:not([disabled])', timeout);
  const count = (selector) => page.locator(selector).count();
  const view = (name) => page.screenshot({ path: join(shots, `${name}.png`) });
  const onScreen = (selector) => page.locator(selector).evaluate((b) => { const r = b.getBoundingClientRect(); return r.top >= 0 && r.bottom <= innerHeight; });
  const party = async () => {
    await tap('[data-action="open-party"]');
    await see('[data-screen="party"]');
  };
  const yours = () => see('.banner.yours[data-phase="ordering"]', 60_000);
  const end = async () => {
    await tap('[data-action="local-end"]');
    await tap('[data-action="confirm-end"]');
    await again();
  };
  // "seat" is the party's own word for a free place, and nothing else's.
  const jargon = (words) => /mentat|cpu|seat|draft|landsraad/i.exec(words.replace(/empty seat/gi, ""))?.[0] ?? "";
  game.startLocal();
  await stopHelper();   // an older game is not asked again until it restarts
  startHelper({ power: true });
  await home(60_000);
  check("local: nothing was played from here, so nothing is offered again", (await count('[data-card="again"]')) === 0);
  await shot("20-local-home");
  check("local: no jargon on the front page", !jargon(await text("body")), jargon(await text("body")));
  await party();
  await see('[data-deal][data-known="yes"]');
  await sleep(1500);
  check("local: on the party screen, one big button on the first screen", (await text('[data-action="local-start"]')) === "Start the match" && (await onScreen('[data-action="local-start"]'))
    && (await count("button.primary")) === 1);
  check("local: on your own there is somebody to play against", /^Just you, against \d computer teams?\.$/.test(await text("[data-who-plays]")), await text("[data-who-plays]"));
  await view("20-local-party");
  const l = game.local;
  const card = await text('[data-action^="wish-"][aria-pressed="true"]');
  const against = await text("[data-who-plays]");
  await tap('[data-action="local-start"]');
  await see('[data-screen="starting"]');
  await view("21-local-starting");
  await yours();
  const s = l.starts[0] ?? {}, map = l.maps.find((m) => m.id === s.map)?.title ?? "Surprise";
  check("local: one tap, and it is the player's turn, in the match of the card", l.starts.length === 1 && s.skill === 2 && s.opponents >= 1 && card.includes(map)
    && card.includes(`${s.worms} ${s.worms === 1 ? "worm" : "worms"} each`) && against.includes(`${s.opponents} computer team`), JSON.stringify([card, against, l.starts]));
  await tap('[data-action="local-end"]');
  await see('[data-screen="confirm-end"]');
  await sleep(400);
  await view("22-local-confirm-end");
  check("local: the question is on the screen, both answers with it", await onScreen('[data-action="cancel-end"]'));
  await tap('[data-action="cancel-end"]');
  await sleep(1000);
  check("local: No keeps the match", l.ends.length === 0 && (await count('[data-screen="match"]')) === 1);
  await end();
  check("local: over, and the same again is one tap", l.ends.length === 1 && (await text('[data-action="again"]')) === "Play again" && (await onScreen('[data-action="again"]')) && (await count("button.primary")) === 1);
  await view("23-local-again");

  await party();
  await tap('[data-action="more-choices"]');
  await tap('[data-pick="opponents:3"]');
  await tap('[data-pick="skill:3"]');
  await tap('[data-pick="mode:demo.duel/duel"]');
  await page.locator('select[data-pick="map"]').selectOption("pack.dunes");
  check("local: sixteen worms at most", (await page.locator('[data-pick^="worms:"]').allInnerTexts()).join() === "1,2,3,4");
  await tap('[data-pick="worms:4"]');
  check("local: what can't be played says why", /Sandworms.*one clock/s.test(await text("[data-local-left]")));
  check("local: no jargon", !jargon(await text('[data-screen="party"]')), jargon(await text('[data-screen="party"]')));
  await shot("24-local-choices");

  game.startMatch();   // somebody's at the PC, with no team for the phone
  game.mentat = false;
  await see(".start-box >> text=A match is on at your PC");
  await tap('[data-action="local-start"]');
  await see('[data-screen="confirm-end"]');
  await sleep(400);
  await view("25-local-confirm-replace");
  check("local: a match that is on is not touched before the answer", l.starts.length === 1);
  game.mentat = true;
  await tap('[data-action="confirm-end"]');
  await yours();
  const r = l.starts[1] ?? {};
  check("local: then it is replaced, by name, with what was chosen", l.starts.length === 2 && /^1-\d+$/.test(r.replace) && r.opponents === 3 && r.skill === 3 && r.worms === 4 && r.mode === "demo.duel/duel" && r.map === "pack.dunes", JSON.stringify(r));
  await end();
  await page.reload();
  await again();
  check("local: the choices are remembered", /3 opponents, hard · 4 worms each · Long Duel · The Dunes/.test(await text("[data-local-picks]")), await text("[data-local-picks]"));

  l.maps = l.maps.slice(0, 2);   // the pack is gone, and the phone does not know yet
  await tap('[data-action="again"]');
  await see("text=That map isn't installed any more");
  await view("26-local-refused");
  check("local: a map that is gone is said, with what to do", l.starts.length === 2);

  // The game closed: the same tap starts it, and the match follows.
  for (const pid of standIns(gameDir)) process.kill(pid);
  game.close();
  await state("closed");
  await again();
  await sleep(4000);
  check("local: with the game closed, it says that the tap starts it too", /This starts the game on your PC too\./.test(await text('[data-card="again"]')));
  await view("27-local-closed");
  l.maps.push({ id: "pack.dunes", title: "The Dunes", mod: true });
  const before = starts();
  await tap('[data-action="again"]');
  await see('[data-screen="starting"]');
  await until(() => starts() === before + 1, "the game to be started", 40_000);
  await sleep(1000);
  await view("28-local-starting-game");
  await game.reopen();
  await yours();
  check("local: with the game closed, one tap starts it and the match", starts() === before + 1 && l.starts.length === 3);
  await end();
  l.code = "no_mentat";
  await stopHelper();
  startHelper({ power: true });
  await page.locator('[data-card="again"]').waitFor({ state: "detached", timeout: 60_000 });
  await party();
  await see("[data-local-note]");
  await view("29-local-missing");
  check("local: without the plugin, what to turn on and no button", /Turn on the Mentat plugin/.test(await text("[data-local-note]")) && (await count('[data-action="local-start"], [data-action="again"]')) === 0);
  await tap('[data-action="party-back"]');
  await home();
  game.local = null;
}

// ---------------------------------------------------------------- the PC: a game folder, the fake game, the helper
const scratch = mkdtempSync(join(tmpdir(), "melange-full-"));
const gameDir = join(scratch, "game"), dataDir = join(scratch, "data");
mkdirSync(join(gameDir, "Melange"), { recursive: true });
mkdirSync(dataDir);
writeFileSync(join(gameDir, "Melange.ini"), "[Oasis]\r\nEnabled=0\r\n");
// The puzzles are the shipped pack, built into the exe: no copy is put beside it or in the game folder.
const pack = readFileSync(new URL("../../../res/puzzles.jsonl", import.meta.url), "utf8").split("\n").filter((l) => l.startsWith("{")).map((l) => JSON.parse(l));
/** docs/phone-protocol.md section 6. */
const levelFor = (l) => (l <= 0 ? 6 : l <= 3 ? 5 : l <= 7 ? 4 : l <= 12 ? 3 : l <= 20 ? 2 : 1);

const keys = await newKeys(), pushes = await startPushService();
const relay = await startRelay({ port: Number(port), vars: { VAPID_PUBLIC_KEY: keys.publicKey, VAPID_PRIVATE_KEY: keys.privateKey, PUSH_TEST_ORIGIN: pushes.origin } });
const app = await serve(dist);
const game = await startFakeOasis();
writeFileSync(join(gameDir, "Melange", "oasis_url.txt"), `${game.url}\r\n`);

const status = () => JSON.parse(readFileSync(join(dataDir, "status.json"), "utf8"));
const request = (cmd) => {
  writeFileSync(join(dataDir, "request.tmp"), JSON.stringify({ cmd }));
  renameSync(join(dataDir, "request.tmp"), join(dataDir, "request.json"));
};
let helper = null;
// `direct`: the test build's direct connection, which stays on 127.0.0.1 (main_phone.cpp). Off, as released, unless asked.
// `power`: the phone may start and restart the stand-in game of the test's folder (never Steam: main_phone.cpp).
const startHelper = ({ direct = false, power = false } = {}) => {
  helper = spawn(exe, ["--phone", "--game", gameDir], {
    env: { ...process.env, MELANGE_PHONE_TEST_DIR: dataDir, MELANGE_PHONE_TEST_APP: app.url, MELANGE_PHONE_TEST_RELAY: relay.url,
      MELANGE_PHONE_TEST_DIRECT: direct ? "1" : "0", MELANGE_PHONE_TEST_GAME: power ? "1" : "0" },
    stdio: "ignore",
  });
};
const stopHelper = async () => {
  if (!helper || helper.exitCode !== null) return;
  const gone = new Promise((r) => helper.once("exit", r));
  helper.kill();
  await gone;
};

const errors = [];
const watch = (page) => {
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); });
  return page;
};
let browser, page;
const shot = (name) => page.screenshot({ path: join(shots, `${name}.png`), fullPage: true });
const see = (selector, timeout = 20_000) => page.locator(selector).first().waitFor({ state: "visible", timeout });
const tap = (selector) => page.locator(selector).first().tap();
const text = (selector) => page.locator(selector).first().innerText();
const pick = (weapon) => tap(`[data-weapon="${weapon}"]`);
/** The plan is saved as it changes: wait for the latest change to be in. */
const saved = async (action = "to-brain") => {
  await sleep(150);
  await see(`[data-action="${action}"][data-order="ok"]`);
};
const brain = () => tap('[data-step="brain"]');
const other = (timeout) => see('[data-banner="other"]', timeout);

const LETTER = { king: "k", queen: "q", rook: "r", bishop: "b", knight: "n", pawn: "p" };
/** The pack's puzzle that is on the phone's board, found by its pieces and the side to move. */
async function onBoard() {
  const labels = await page.locator(".board button").evaluateAll((all) => all.map((b) => b.getAttribute("aria-label")));
  const at = new Map(labels.map((l) => l.split(" ")).filter((p) => p.length === 3).map(([sq, c, n]) => [sq, c === "white" ? LETTER[n].toUpperCase() : LETTER[n]]));
  const rows = [8, 7, 6, 5, 4, 3, 2, 1].map((r) => [..."abcdefgh"].map((f) => at.get(`${f}${r}`) ?? "1").join("").replace(/1+/g, (s) => s.length));
  const placement = rows.join("/");
  const side = (await page.locator('[data-screen="puzzle"]').getAttribute("data-side")) === "white" ? "w" : "b";
  const found = pack.find((p) => p.fen.startsWith(`${placement} ${side} `));
  if (!found) throw new Error(`the board is not in the pack: ${placement} ${side}`);
  return found;
}
/** Plays the best move (or, `worse`, one that gives something up) and returns the level it should earn. */
async function solve(worse = false) {
  const puzzle = await onBoard();
  const moves = Object.entries(puzzle.loss).sort((a, b) => a[1] - b[1]);
  const [uci, lost] = worse ? moves.find(([, l]) => l > 3) ?? moves.at(-1) : moves[0];
  await tap(`[data-square="${uci.slice(0, 2)}"]`);
  await tap(`[data-square="${uci.slice(2, 4)}"]`);
  if (uci.length === 5) await tap(`[data-promote="${uci[4]}"]`);
  return { id: puzzle.id, uci, level: levelFor(lost) };
}

/** The helper's own QR code (status.json) as a still camera picture. */
function qrVideo(rows, file) {
  const w = 640, h = 480, n = rows.length, cell = Math.floor(440 / (n + 8));
  const x0 = Math.floor((w - n * cell) / 2), y0 = Math.floor((h - n * cell) / 2);
  const y = Buffer.alloc(w * h, 235);
  rows.forEach((row, r) => {
    for (let c = 0; c < n; c++)
      if (row[c] === "1") for (let i = 0; i < cell; i++) y.fill(16, (y0 + r * cell + i) * w + x0 + c * cell, (y0 + r * cell + i) * w + x0 + (c + 1) * cell);
  });
  const frame = Buffer.concat([Buffer.from("FRAME\n"), y, Buffer.alloc((w * h) / 2, 128)]);
  writeFileSync(file, Buffer.concat([Buffer.from(`YUV4MPEG2 W${w} H${h} F10:1 Ip A1:1 C420jpeg\n`), ...Array(10).fill(frame)]));
}

const PHONE = {
  viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true, permissions: ["camera"],
  userAgent: "Mozilla/5.0 (iPhone; CPU iPhone OS 17_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.5 Mobile/15E148 Safari/604.1",
};
/** The local addresses of the helper's UDP sockets: what Windows Firewall would be asked about. */
const udpAddresses = () => execFileSync("powershell", ["-NoProfile", "-Command",
  `@(Get-NetUDPEndpoint -OwningProcess ${helper.pid} -ErrorAction SilentlyContinue | ForEach-Object LocalAddress) -join ','`]).toString().trim();
/** Lets the test stall the data channel: __mute loses what the phone sends on it, __deaf what it receives. */
const stallable = () => {
  window.__channels = 0;
  const make = RTCPeerConnection.prototype.createDataChannel;
  RTCPeerConnection.prototype.createDataChannel = function (...args) {
    const dc = make.apply(this, args);
    window.__channels++;
    window.__pc = this;
    const send = dc.send.bind(dc);
    dc.send = (d) => { if (!window.__mute) send(d); };
    dc.addEventListener("message", (e) => { if (window.__deaf) e.stopImmediatePropagation(); });
    return dc;
  };
};
const standalone = (context, on) => context.addInitScript((v) => Object.defineProperty(navigator, "standalone", { get: () => v }), on);

try {
  request("pair");
  startHelper();
  const first = await until(() => { const s = status(); return s.link && s.online && s; }, "a pairing code");
  check("pc: the helper makes a code and reaches the relay", first.link.startsWith(`${app.url}/#p=1&`) && first.qr.length > 20);
  check("pc: Oasis is switched on in Melange.ini", /Enabled=1/.test(readFileSync(join(gameDir, "Melange.ini"), "utf8")));

  const video = join(scratch, "qr.y4m");
  qrVideo(first.qr, video);
  browser = await chromium.launch({
    channel: "msedge", headless: true,
    // Loopback candidates: the test's direct connection never leaves this PC.
    args: ["--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream", `--use-file-for-fake-video-capture=${video}`,
      "--allow-loopback-in-peer-connection"],
  });

  // -------- iPhone: the Camera app opens the link in Safari
  const safari = await browser.newContext(PHONE);
  await standalone(safari, false);
  page = watch(await safari.newPage());
  await page.goto(first.link);
  await see('[data-screen="install"]');
  await sleep(2500);
  await shot("01-iphone-safari");
  check("iphone: the browser asks to install and takes the code out of the address", !page.url().includes("#"));
  check("iphone: the browser leaves the code unused", status().paired === false && status().link === first.link);

  // -------- the installed app starts unpaired and scans the same code
  const installed = await browser.newContext(PHONE);
  await standalone(installed, true);
  await installed.addInitScript(stallable);
  await installed.addInitScript(pushStub, pushes.origin);
  page = watch(await installed.newPage());
  game.startMatch();
  await page.goto(app.url);
  await see('[data-screen="connect"]');
  await tap('[data-action="scan"]');
  await until(() => status().paired, "the pairing", 30_000);
  check("iphone: the installed app pairs with the same code", true);
  await see('[data-screen="match"]');

  // -------- turn 1, the phone's: order, puzzle, watch, result
  game.nextTurn();
  await see('.banner.yours[data-phase="ordering"]');
  await see('[data-action="to-brain"]');
  await see(".map image.land");
  check("turn 1: the map shows the living worms", (await page.locator("[data-worm]").count()) === 5);
  check("turn 1: the land is drawn, and the worm under a shelf is marked", (await page.locator(".worm.covered").count()) === 1
    && /covered/.test(await page.locator('[data-worm="2"]').getAttribute("class")));
  await page.locator(".map").screenshot({ path: join(shots, "map-land.png") });
  check("turn 1: team colours follow the game's", (await page.locator('[data-worm="0"]').getAttribute("class")).includes("team1")
    && (await page.locator('[data-worm="4"]').getAttribute("class")).includes("team0"));
  check("turn 1: the wind arrow points towards (cos, sin) with +z down", (await page.locator(".wind path").getAttribute("transform")).startsWith(`rotate(${(0.8 * 180) / Math.PI}`));
  const clock = await text(".banner .clock");
  check("turn 1: the clock keeps back the 25 s the worm needs", /^1:[23]\d$/.test(clock), clock);
  const holy = page.locator('[data-weapon="kWeaponHolyHandGrenade"]');
  check("turn 1: a weapon with no shot from here can still be picked, and is marked", !(await holy.isDisabled()) && (await holy.getAttribute("data-here")) === "false");
  // Weapon pictures and names (protocol section 12). With a fixture from a real game only the names differ.
  const art = (weapon) => page.locator(`[data-weapon="${weapon}"] .wicon`);
  await page.locator('[data-weapon="kWeaponBazooka"] [data-weapon-icon="game"]').waitFor({ timeout: 20_000 });
  const src = await art("kWeaponBazooka").getAttribute("src");
  check("icons: the chip shows the PC's picture, and the name the game shows", src.startsWith("data:image/png;base64,")
    && (await art("kWeaponBazooka").evaluate((e) => e.complete && e.naturalWidth === 64)) && /Ripper/.test(await text('[data-weapon="kWeaponBazooka"]')));
  check("icons: a weapon with no picture gets our drawing", (await art("kWeaponShotgun").getAttribute("data-weapon-icon")) === (process.env.MELANGE_ICON_FIXTURE ? "game" : "drawn"));
  const iconCalls = () => game.calls.filter((c) => c.startsWith("weapons.icons ") && c.includes("want")).length;
  const fetched = iconCalls();
  await saved();
  check("turn 1: a plan is saved before any tap", game.orders.length === 1 && game.orders[0].weapon && game.orders[0].target !== undefined, JSON.stringify(game.orders[0]));
  await page.locator(".map-frame > svg").tap({ position: { x: 120, y: 120 } });
  await pick("kWeaponBazooka");
  await page.locator('[data-worm="5"] circle.body').tap();
  await tap('[data-action="hide"]');
  await page.locator(".map-frame > svg").tap({ position: { x: 90, y: 150 } });
  await see(".map [data-hide]");
  await shot("02-orders");
  await saved();
  const o = game.orders.at(-1);
  const to = o.stops?.[0];
  check("turn 1: the game gets destination, weapon and target", o.turn === "8:1" && o.weapon === "kWeaponBazooka" && o.target === 5 && o.stops?.length === 1 && o.fire === undefined, JSON.stringify(o));
  check("turn 1: the destination is on the ground", Math.abs(game.land.heightAt(to[0], to[2]) - to[1]) < 0.01, JSON.stringify(to));
  check("turn 1: the hiding place goes to the game, on the ground", o.hide?.length === 3 && Math.abs(game.land.heightAt(o.hide[0], o.hide[2]) - o.hide[1]) < 0.01, JSON.stringify(o.hide));
  check("turn 1: the walk rings and the bazooka's blast come through the helper", (await page.locator(".map .reach").getAttribute("data-rings")) === "1 3 6"
    && (await page.locator(".map .blast").getAttribute("data-blast")) === "75");
  await tap('[data-action="to-brain"]');
  await see('[data-screen="puzzle"]');
  const first1 = await solve();
  await shot("03-puzzle");
  await tap('[data-action="play"]');
  await see("[data-graded]");
  check("turn 1: the best move earns level 6 in the game", first1.level === 6 && game.answers[0]?.level === 6
    && (await page.locator("[data-graded]").first().getAttribute("data-graded")) === "6", `${first1.id} ${first1.uci}`);
  await see('[data-screen="result"]');
  await shot("04-result");
  const result = await text('[data-screen="result"]');
  check("turn 1: the result says it hid", /hid where you said/.test(result), JSON.stringify(result));
  check("turn 1: the result is in plain words", /Level 6 · Legend/.test(result) && /got where you sent it/.test(result) && /It fired: Ripper\./.test(result) && (await page.locator('[data-result="shot"] [data-weapon-icon="game"]').count()) === 1 && !/kWeapon|_/.test(result), JSON.stringify(result));

  // -------- turn 2, the other team's: plan the next turn
  game.nextTurn();
  await other();
  await tap('[data-action="plan-ahead"]');
  await see('[data-action="plan-done"]');
  check("turn 2: the last turn's marker is not carried over", (await page.locator(".map .dest").count()) === 0);
  const intact = await page.locator(".map image.land").getAttribute("href");
  game.land.crater(120, 80, 130);
  await page.waitForFunction((old) => document.querySelector(".map image.land")?.getAttribute("href") !== old, intact, { timeout: 20_000 });
  check("turn 2: a crater in the game reaches the phone's map", true);
  await page.locator(".map").screenshot({ path: join(shots, "map-crater.png") });
  await see('[data-thing="crate"]');
  check("turn 2: the crate and the mine are on the map, and nothing that has sunk",
    (await page.locator("[data-thing]").count()) === 2 && (await page.locator('[data-thing="mine"]').count()) === 1);
  game.fire();
  await see('[data-thing="shot"]');
  const shellAt = () => page.evaluate(() => new DOMMatrix(getComputedStyle(document.querySelector('[data-thing="shot"]')).transform).m41);
  const early = await shellAt();
  await sleep(700);
  const later_ = await shellAt();
  await page.locator(".map").screenshot({ path: join(shots, "map-shot.png") });
  check("turn 2: another team's shell is seen flying", later_ > early + 50, `${early} -> ${later_}`);
  await page.locator("[data-boom]").first().waitFor({ state: "attached", timeout: 10_000 });
  await sleep(150);
  await page.locator(".map").screenshot({ path: join(shots, "map-boom.png") });
  await page.locator("[data-boom]").first().waitFor({ state: "detached", timeout: 5000 });
  check("turn 2: it explodes on the map and is gone", (await page.locator('[data-thing="shot"]').count()) === 0);
  await pick("kWeaponShotgun");
  await shot("05-next-order");
  await saved("plan-done");
  check("turn 2: the button says it is for the next turn", /next turn/.test(await text('[data-action="plan-done"]')));
  check("turn 2: the game keeps the order for later", game.orders.at(-1).turn === "next" && game.orders.at(-1).target === 4, JSON.stringify(game.orders.at(-1)));
  await tap('[data-action="plan-done"]');

  // -------- turn 3: the app is reloaded half way, and a weaker move
  game.nextTurn({ actMs: 6000 });
  await see('.banner.yours[data-phase="ordering"]');
  await page.reload();
  await see('.banner.yours[data-phase="ordering"]');
  await tap('[data-step="shoot"]');
  await page.locator('[data-weapon="kWeaponBazooka"] [data-weapon-icon="game"]').waitFor({ timeout: 20_000 });
  check("icons: after a reload they come from the phone's own store", iconCalls() === fetched);
  await brain();
  await see('[data-screen="puzzle"]');
  await see('[data-hint="stakes"]');
  check("turn 3: a reload brings the turn and puzzle back, with no code", true);
  await stopHelper();
  await see("text=Waiting for your PC", 40_000);
  startHelper();
  await see('[data-screen="match"]', 60_000);
  await see('[data-screen="puzzle"]', 30_000);
  check("turn 3: a lost connection during the puzzle comes back to the puzzle", (await page.locator('[data-step="brain"][aria-current="step"]').count()) === 1);
  const weak = await solve(true);
  await tap('[data-action="play"]');
  await see(`[data-graded="${weak.level}"]`);
  check("turn 3: a weaker move earns a lower level", weak.level < 6 && game.answers.at(-1).level === weak.level, `${weak.id} ${weak.uci} level ${weak.level}`);
  await page.reload();
  await see('[data-screen="match"]');
  await see(`[data-graded="${weak.level}"]`);
  check("turn 3: a reload after answering still shows the level, and no second puzzle", (await page.locator('[data-action="play"]').count()) === 0);
  await see('[data-screen="result"]', 30_000);
  check("turn 3: the stored next-turn order was used", game.results.at(-1).weapon === "kWeaponShotgun");

  // -------- "your turn" (section 1): the real helper tells the real relay, which pushes to a phone that is not looking
  game.nextTurn();
  await other();
  await tap('[data-action="notify-yes"]');
  await page.locator("[data-offer]").waitFor({ state: "detached" });
  await sleep(500);
  await setVisible(page, false);
  await sleep(500);
  const before_ = pushes.got.length;
  game.nextTurn({ actMs: 1000 });
  await until(() => pushes.got.length > before_, "the push", 10_000);
  const nudge = pushes.got.at(-1);
  check("notify: the helper's turn reaches a hidden phone as an empty, signed push", nudge.size === 0 && vapidValid(nudge.headers.authorization, keys.publicKey, pushes.origin));
  await sleep(1000);
  check("notify: once for the turn", pushes.got.length === before_ + 1);
  await setVisible(page, true);

  // -------- a busy game: the move is answered for at once, and still gets to the game
  game.nextTurn();
  await other();
  game.nextTurn({ actMs: 1000 });
  await see('.banner.yours[data-phase="ordering"]');
  await brain();
  await see('[data-screen="puzzle"]');
  game.answerDelayMs = 4500;
  const busy = await solve();
  const tappedAt = Date.now();
  await tap('[data-action="play"]');
  await see("text=Move received. Waiting for your level");
  const ackMs = Date.now() - tappedAt;
  check("busy game: the move is acknowledged without waiting for the game", ackMs < 2000 && (await page.locator("[data-graded]").count()) === 0, `${ackMs} ms`);
  await see(`[data-graded="${busy.level}"]`, 30_000);
  check("busy game: the level follows when the game has the move", game.answers.at(-1).level === busy.level && Date.now() - tappedAt >= 4000, `${Date.now() - tappedAt} ms`);
  game.answerDelayMs = 0;
  await see('[data-screen="result"]', 30_000);

  // -------- turn 5: no move in time (a short turn, so the wait is short)
  game.nextTurn();
  await other();
  game.nextTurn({ length: 30_000, actMs: 1000 });
  await see('.banner.yours[data-phase="ordering"]');
  await brain();
  await see('[data-screen="puzzle"]');
  check("turn 5: a short turn still gets a puzzle", true);
  await see('[data-screen="result"]', 40_000);
  await shot("06-no-answer");
  const late = await text('[data-screen="result"]');
  check("turn 5: no answer is level 1, said plainly", /Level 1 · Sleepy/.test(late) && /No chess move arrived in time/.test(late) && !/got where/.test(late), JSON.stringify(late));

  // -------- a move only, to a crate tapped on the map and one more place: nothing is fired
  game.nextTurn();
  await other();
  game.nextTurn({ actMs: 1000 });
  await see('.banner.yours[data-phase="ordering"]');
  await see('[data-thing="crate"]');
  await tap('[data-action="stay"]');
  await page.locator('[data-thing="crate"]').tap({ force: true });
  await page.locator(".map-frame > svg").tap({ position: { x: 120, y: 120 } });
  await tap('[data-mode="move"]');
  check("move only: two numbered stops, and no weapon chosen", (await page.locator(".map [data-stop]").count()) === 2
    && (await page.locator('[data-weapon][aria-pressed="true"]').count()) === 0);
  await shot("06a-move-only");
  await saved();
  const m = game.orders.at(-1);
  check("move only: the game gets the stops, the crate first, and no weapon", m.fire === false && m.weapon === undefined && m.target === undefined
    && m.stops?.length === 2 && m.stops[0][0] === -180 && m.stops[0][2] === 40, JSON.stringify(m));
  await tap('[data-action="to-brain"]');
  const moved = await solve();
  await tap('[data-action="play"]');
  await see(`[data-graded="${moved.level}"]`);
  await see('[data-screen="result"]');
  await see('[data-juice="line"][data-kind="pickup"]');
  await shot("06b-pickup");
  check("icons: what was picked up is shown", (await page.locator('[data-result="pickup"] .wicon').count()) === 1);
  const walkedTo = await text('[data-screen="result"]');
  check("move only: the result says the stops, the pickup and that it did not shoot", /reached all 2 stops/.test(walkedTo)
    && /Picked up a crate: Holy Hand Grenade\./.test(walkedTo) && /did not shoot/.test(walkedTo), JSON.stringify(walkedTo));

  // -------- the things that go wrong
  await stopHelper();
  await see("text=Waiting for your PC", 40_000);
  startHelper();
  await see('[data-screen="match"]', 60_000);
  check("recovery: the helper restarted, no code needed", status().paired && !status().link);

  game.endMatch();
  await see("text=The game is at its menu");
  // A warm-up from the clubhouse, answered by the real helper: graded from the same pack, with the best move.
  await tap('[data-action="warm-up"]');
  await see('[data-screen="warmup"] [data-action="play"]');
  const warm = await solve(true);
  await tap('[data-action="play"]');
  const warmPuzzle = pack.find((p) => p.id === warm.id);
  const gave = Math.round(warmPuzzle.loss[warm.uci]);
  await see('[data-screen="warmup"] [data-graded]');
  const bestLine = await text('[data-best-line]');
  check("warm-up: graded by the real helper, with the best move said in words",
    /^Best was .+\. You (gave up \d+ points?|found it!)\.$/.test(bestLine) && (gave === 0 ? /found it/ : new RegExp(`gave up ${gave} point`)).test(bestLine), bestLine);
  check("warm-up: the best move is drawn as a second arrow when it was not the one played", (await page.locator('[data-screen="warmup"] .arrow.best').count()) === (warm.uci === Object.entries(warmPuzzle.loss).sort((a, b) => a[1] - b[1])[0][0] ? 0 : 1));
  await page.waitForTimeout(2300);   // the helper hands out a warm-up at most every 2 s
  await tap('[data-action="warm-another"]');
  await see('[data-screen="warmup"] [data-action="play"]');
  await tap('[data-action="warm-done"]');
  game.mentat = false;
  game.startMatch();
  game.nextTurn();
  await see("text=Turn on the Mentat plugin");
  await shot("07-no-mentat");
  check("plugin off: the phone says what to do on the PC", true);
  game.mentat = true;
  await see('[data-screen="match"]', 30_000);
  game.endMatch();
  await see("text=The game is at its menu");
  game.close();
  await see("text=Start the game");
  await see("text=Close the game and start it again", 40_000);
  await shot("08-game-silent");
  await game.reopen();
  game.startMatch();
  game.nextTurn();
  await see('.banner.yours[data-phase="ordering"]', 40_000);
  check("recovery: the game closed and opened again", true);

  // -------- the direct connection (protocol section 8): everything above ran without it
  check("direct off: the phone never tries, the helper has no UDP socket",
    (await page.evaluate(() => window.__channels)) === 0 && (await page.locator('main[data-path="relay"]').count()) === 1 && udpAddresses() === "");
  const calls = (name) => game.calls.filter((c) => c.startsWith(`mod.mentat.${name} `)).length;
  const onPath = (path, timeout = 30_000) => see(`main[data-path="${path}"]`, timeout);
  const set = (flags) => page.evaluate((f) => Object.assign(window, f), flags);
  // A stop as well, so the plan is sure to change and one order goes out.
  const sendOrder = async (weapon, worm) => {
    await pick(weapon);
    await page.locator(`[data-worm="${worm}"] circle.body`).tap();
    await page.locator(".map-frame > svg").tap({ position: { x: 120, y: 120 } });
    await sleep(600);   // past the plan's own short wait before it is sent
  };
  const ordered = () => page.locator('[data-order="ok"]').first().waitFor({ state: "attached", timeout: 30_000 });
  /** A fresh match at the phone's turn, with its puzzle. */
  const freshTurn = async () => {
    game.endMatch();
    await see("text=The game is at its menu");
    game.startMatch();
    game.nextTurn({ actMs: 1000 });
    await see('.banner.yours[data-phase="ordering"]');
    await saved();
  };

  await stopHelper();
  startHelper({ direct: true });
  await onPath("direct", 60_000);
  // The helper writes status.json a moment after the phone has moved.
  await until(() => status().direct === true, "the helper to report the direct path");
  check("direct: the phone moves to the channel by itself", status().direct === true);
  const udp = udpAddresses();
  // ::1 is libjuice's own wake-up socket, bound to "localhost".
  check("direct: every UDP socket of the helper is on loopback", udp !== "" && udp.split(",").every((a) => a === "127.0.0.1" || a === "::1"), udp);

  await freshTurn();
  let orders = calls("order"), answers = calls("answer");
  await sendOrder("kWeaponBazooka", 5);
  await ordered();
  await brain();
  const d1 = await solve();
  await tap('[data-action="play"]');
  await see(`[data-graded="${d1.level}"]`);
  await see('[data-screen="result"]');
  check("direct: a whole turn goes over the channel, each command once",
    calls("order") === orders + 1 && calls("answer") === answers + 1 && (await page.locator('main[data-path="direct"]').count()) === 1);

  if (testWindow) await videoChecks({ page, gameDir, onPath, freshTurn });

  // The channel stops carrying the phone's frames as an order is sent.
  await freshTurn();
  orders = calls("order");
  await set({ __mute: true });
  await sendOrder("kWeaponShotgun", 4);
  await sleep(500);
  check("stall: the order is stuck on the channel", calls("order") === orders);
  await onPath("relay");
  await ordered();
  await shot("09-fell-back");
  check("stall: it falls back and the order arrives exactly once", calls("order") === orders + 1 && (await page.locator('[data-screen="match"]').count()) === 1);
  await set({ __mute: false });
  await onPath("direct", 40_000);
  check("stall: direct is tried again and comes back", calls("order") === orders + 1);

  // The PC's answers stop arriving as the move is played: the PC has acted, the phone does not know.
  await freshTurn();
  answers = calls("answer");
  await brain();
  const d2 = await solve();
  await set({ __deaf: true });
  await tap('[data-action="play"]');
  await until(() => calls("answer") === answers + 1, "the answer over the channel");
  await onPath("relay");
  await see(`[data-graded="${d2.level}"]`);
  await sleep(6000);   // past the app's re-send
  check("lost ack: the re-sent answer has no second effect", calls("answer") === answers + 1 && game.answers.at(-1).level === d2.level);
  await set({ __deaf: false });
  await onPath("direct", 60_000);

  // The connection is torn down on the phone, which gets no event for it.
  await freshTurn();
  orders = calls("order");
  await page.evaluate(() => window.__pc.close());
  await sendOrder("kWeaponBazooka", 4);
  await onPath("relay");
  await ordered();
  check("closed: the order given across the switch arrives exactly once", calls("order") === orders + 1);

  // The helper dies on the direct path, and returns without it.
  await onPath("direct", 90_000);
  await stopHelper();
  await see("text=Waiting for your PC", 40_000);
  startHelper();
  await see('[data-screen="match"]', 60_000);
  await onPath("relay");
  orders = calls("order");
  await sendOrder("kWeaponShotgun", 4);
  await until(() => calls("order") === orders + 1, "the order over the relay");
  await ordered();
  check("helper gone: back on the relay, and it works", calls("order") === orders + 1);

  if (testWindow) {
    await powerChecks({ page, gameDir });
    // As before it, for what follows: a helper without the stand-in Steam, and a match on.
    await stopHelper();
    game.startMatch();
    startHelper();
    await see('[data-screen="match"]', 60_000);
  }

  // -------- a used code, then forgetting the phone
  const another = await browser.newContext(PHONE);
  await standalone(another, true);
  const main = page;
  page = watch(await another.newPage());
  await page.goto(app.url);
  await tap('[data-action="paste"]');
  await page.fill("#link", first.link);
  await tap('button[type="submit"]');
  await see("text=That code has run out", 40_000);
  check("used code: a second phone is told it has run out", true);
  await another.close();
  page = main;
  // The second phone took the one phone place in the room: the first takes it back.
  if (await page.locator('[data-action="use-here"]').count()) await tap('[data-action="use-here"]');
  await see('[data-screen="match"]', 40_000);
  request("forget");
  await until(() => helper.exitCode !== null, "the helper to leave");
  check("forget: the helper drops the pairing and exits", status().paired === false);
  check("forget: Oasis is put back as it was", /Enabled=0/.test(readFileSync(join(gameDir, "Melange.ini"), "utf8")));
  const oasisCalls = new Set(game.calls.map((c) => c.split(" ")[0]));
  check("the helper only ever called its own methods", [...oasisCalls].every((m) => /^(mod\.mentat\.(state|options|order|answer|terrain)|weapons\.icons|lobby\.status|friends\.list|local\.(options|status|start|end))$/.test(m)), [...oasisCalls].join(" "));
  check("no script or console errors", errors.length === 0, errors.join(" | "));
} catch (e) {
  check("run", false, String(e.message ?? e).split("\n").slice(0, 3).join(" | "));
  if (page) await shot("fail").catch(() => {});
  try { console.log(readFileSync(join(dataDir, "phone.log"), "utf8")); } catch { /* none */ }
  try { console.log(JSON.stringify(status())); } catch { /* none */ }
  console.log(game.calls.slice(-10).join("\n"));
}

await browser?.close();
await stopHelper();
closeWindow();
game.stop();
app.close();
relay.stop();
pushes.close();
try { rmSync(scratch, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }); } catch { /* still locked */ }
console.log(failed ? `full turn: ${failed} FAILED` : "full turn: passed");
process.exit(failed ? 1 : 0);
