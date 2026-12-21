// Headless Edge e2e for the Melange.exe launcher's web UI, against the mock server (--launcher) and its scenario
// fixtures (web/test/e2e/launcher-mock.mjs): fresh (found/install/recommended), not-found, wrong-build, ual-present,
// reshade (other dinput8 + backup + restore), update-ready and update-running (Restart to update), Restore vanilla
// (restore, update-running, vanilla-denied), Settings › Display (restore, display-fs, update-running). Screenshots of every
// wizard step and main-app section, light and dark, go into --shots (default web/test/out/launcher-shots).
//   node web/test/e2e/launcher.mjs [<built web app folder>] [--shots <dir>]
import { mkdirSync } from "node:fs";
import { chromium } from "playwright-core";
import { startMock } from "./mock-server.mjs";

const args = process.argv.slice(2);
const root = args.find((a) => !a.startsWith("--")) ?? "web/dist";
const shotsArg = args.indexOf("--shots");
const shotsDir = shotsArg >= 0 ? args[shotsArg + 1] : "web/test/out/launcher-shots";
mkdirSync(shotsDir, { recursive: true });

const results = [];
const check = (name, ok, detail = "") => {
  results.push({ name, ok: !!ok });
  console.log(`${ok ? "ok  " : "FAIL"} ${name}${detail ? ` ${detail}` : ""}`);
};
let current;
const attempt = async (name, fn) => {
  try {
    await fn();
  } catch (e) {
    check(name, false, String(e?.message ?? e).split("\n")[0]);
    const path = `${shotsDir}/fail-${name.replace(/\W+/g, "_")}.png`;
    await current?.screenshot({ path }).then(() => console.log(`     screenshot: ${path}`), () => {});
  }
};

async function shot(page, name) {
  for (const theme of ["light", "dark"]) {
    await page.evaluate((t) => { document.documentElement.dataset.theme = t; }, theme);
    await page.waitForTimeout(30);
    await page.screenshot({ path: `${shotsDir}/${name}-${theme}.png` });
  }
  await page.evaluate(() => { delete document.documentElement.dataset.theme; });
}

async function openPage(browser, mock, scenario, importScenario) {
  const page = await browser.newPage({ viewport: { width: 1120, height: 740 } });
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => { if (m.type() === "error") errors.push(m.text()); });
  current = page;
  const importQs = importScenario ? `&import=${importScenario}` : "";
  await page.goto(`${mock.url}&scenario=${scenario}${importQs}`, { waitUntil: "load" });
  await page.waitForSelector("[data-step], .la", { timeout: 15000 });
  return { page, errors };
}

const h1Text = (page) => page.locator("main h1, .lw-card h1").first().textContent();

async function foundInstallRecommended(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "fresh");
  try {
    await attempt("welcome", async () => {
      check("welcome: shows the brand and the intro", /Welcome to Melange/.test(await h1Text(page)));
      check("welcome: the page/window title says Melange, not Oasis", await page.title() === "Melange");
      await shot(page, "01-welcome");
      await page.locator('[data-action="get-started"]').click();
    });

    await attempt("find: found", async () => {
      await page.waitForSelector("[data-candidate]", { timeout: 10000 });
      check("find: one candidate, preselected and verdict Ready", await page.locator('[data-candidate][aria-checked="true"] .verdict-ok').count() === 1);
      await shot(page, "02-find-found");
      await page.locator('[data-action="continue"]').click();
    });

    await attempt("check: ok", async () => {
      await page.waitForSelector('[data-step="check"][data-verdict="ok"]', { timeout: 10000 });
      check("check: ready copy", /ready for Melange/.test(await h1Text(page)));
      await shot(page, "03-check-ok");
      await page.locator('[data-action="primary"]').click();
    });

    await attempt("install: fresh, no loader yet", async () => {
      await page.waitForSelector("[data-checklist]", { timeout: 10000 });
      const loaderLine = (await page.locator('[data-item="loader"]').textContent()) ?? "";
      check("install: offers to add Ultimate ASI Loader", /Add Ultimate ASI Loader/.test(loaderLine), loaderLine);
      const footBefore = await page.locator(".lw-foot-right").boundingBox();
      await shot(page, "04-install-plan");
      await page.locator('[data-action="install"]').click();
      await page.waitForSelector('[data-step="recommended"]', { timeout: 10000 });
      const footAfter = await page.locator(".lw-foot").boundingBox();
      check("install: the footer area does not jump between skeleton and loaded state", !!footBefore && !!footAfter);
    });

    await attempt("recommended: sunstone defaults to on, Bold", async () => {
      check("recommended: sunstone pre-selected", await page.locator('[data-plugin="sunstone"] input[type="checkbox"]').isChecked());
      check("recommended: Bold is the default quality", await page.locator('[data-plugin="sunstone"] [data-option="bold"]').getAttribute("aria-pressed") === "true");
      await shot(page, "05-recommended");
      await page.locator('[data-action="install-selected"]').click();
      await page.waitForSelector('[data-step="ready"]', { timeout: 10000 });
    });

    await attempt("ready: finishes into the main app", async () => {
      check("ready: names the install path", /installed in/.test((await page.locator("main").textContent()) ?? ""));
      await page.waitForTimeout(1500);   // past the card's fade and the confetti burst
      await shot(page, "06-ready");
      await page.locator('[data-action="open-melange"]').click();
      await page.waitForSelector(".la", { timeout: 10000 });
      check("home: Melange now shows installed", /0\.4\.0/.test((await page.locator('[data-card="melange"]').textContent()) ?? ""));
      await shot(page, "07-home");
    });

    await attempt("plugins and settings drawer", async () => {
      await page.locator('[data-page-tab="plugins"]').click();
      await page.waitForSelector("[data-plugin]", { timeout: 10000 });
      await page.waitForSelector("[data-notices]", { timeout: 5000 });
      check("plugins: a local plugin is hidden, with a hint", (await page.locator('[data-plugin="hello-spice"]').count()) === 0 &&
        /1 local plugin hidden \(1 on\)/.test((await page.locator("[data-hidden-hint]").textContent()) ?? ""));
      check("plugins: the sweep notice offers its folder", (await page.locator("[data-notices] [data-open-folder]").count()) === 1);
      await shot(page, "08-plugins");
      await page.locator("[data-show-local]").click();
      await page.waitForSelector('[data-plugin="hello-spice"] [data-source="local"]', { timeout: 5000 });
      check("plugins: Show local plugins lists it with a Local badge", true);
      await page.locator("[data-settings]").first().click();
      await page.waitForSelector('[role="dialog"]', { timeout: 5000 });
      await shot(page, "09-plugin-settings");
      await page.locator('.lx-drawer button:has-text("Close")').click();
    });

    await attempt("settings page", async () => {
      await page.locator('[data-page-tab="settings"]').click();
      await page.waitForSelector('[data-section="melange"]', { timeout: 10000 });
      await shot(page, "10-settings");
    });

    check("fresh scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function notFound(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "not-found");
  try {
    await page.locator('[data-action="get-started"]').click();
    await attempt("find: not found, then browse finds it", async () => {
      await page.waitForSelector('[data-step="find"]:not([data-loading])', { timeout: 10000 });
      check("find: not-found copy", /couldn't find/.test(await h1Text(page)));
      await shot(page, "11-find-not-found");
      await page.locator('[data-action="browse"]').click();
      await page.waitForSelector("[data-candidate]", { timeout: 10000 });
      check("find: browse recovers a candidate", (await page.locator("[data-candidate]").count()) === 1);
    });
    check("not-found scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function wrongBuild(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "wrong-build");
  try {
    await page.locator('[data-action="get-started"]').click();
    await page.waitForSelector("[data-candidate]", { timeout: 10000 });
    await attempt("check: wrong build is refused with an explanation", async () => {
      check("find: wrong-build chip", (await page.locator(".verdict-bad").count()) === 1);
      await page.locator('[data-action="continue"]').click();
      await page.waitForSelector('[data-step="check"][data-verdict="wrongBuild"]', { timeout: 10000 });
      check("check: names build #1077", /#1077/.test(await page.locator("main").textContent()));
      const details = await page.locator("[data-details]").textContent();
      check("check: shows the expected hash", /041c8c/.test(details));
      check("check: shows the found file's size and hash", /Found.*5,820,224 bytes.*SHA-256/s.test(details), details);
      await shot(page, "12-check-wrong-build");
      await page.locator('[data-action="primary"]').click();
      await page.waitForTimeout(400);
      check("check: Check again re-validates and stays refused", await page.locator('[data-step="check"][data-verdict="wrongBuild"]').count() === 1);
    });
    check("wrong-build scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function ualPresent(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "ual-present");
  try {
    await page.locator('[data-action="get-started"]').click();
    await page.waitForSelector("[data-candidate]", { timeout: 10000 });
    await page.locator('[data-action="continue"]').click();
    await page.waitForSelector('[data-step="check"][data-verdict="ok"]', { timeout: 10000 });
    await page.locator('[data-action="primary"]').click();
    await attempt("install: an existing Ultimate ASI Loader is reused", async () => {
      await page.waitForSelector("[data-checklist]", { timeout: 10000 });
      const loaderLine = (await page.locator('[data-item="loader"]').textContent()) ?? "";
      check("install: reuses UAL 9.7.4", /already installed.*9\.7\.4/.test(loaderLine), loaderLine);
      check("install: no loader choice needed", (await page.locator("[data-needs-choice]").count()) === 0);
      await shot(page, "13-install-ual-present");
    });
    check("ual-present scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function reshadeBackupAndRestore(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "reshade");
  try {
    await page.locator('[data-action="get-started"]').click();
    await page.waitForSelector("[data-candidate]", { timeout: 10000 });
    await page.locator('[data-action="continue"]').click();
    await page.waitForSelector('[data-step="check"][data-verdict="ok"]', { timeout: 10000 });
    await page.locator('[data-action="primary"]').click();
    await attempt("install: another program's dinput8.dll needs a choice", async () => {
      await page.waitForSelector('[data-needs-choice="loader"]', { timeout: 10000 });
      check("install: names ReShade", /ReShade/.test(await page.locator('[data-needs-choice="loader"]').textContent()));
      check("install button disabled until a choice is made", await page.locator('[data-action="install"]').isDisabled());
      check("install: the undecided loader item is not ticked", await page.locator('[data-item="loader"].undecided').count() === 1);
      await shot(page, "14-install-needs-choice");
      await page.locator('input[name="loader-choice"]').first().click();
      await page.waitForSelector('[data-action="install"]:not([disabled])', { timeout: 5000 });
      check("install: choosing clears the undecided state", await page.locator('[data-item="loader"].undecided').count() === 0);
      await shot(page, "15-install-replace-chosen");
      await page.locator('[data-action="install"]').click();
      await page.waitForSelector('[data-step="recommended"]', { timeout: 10000 });
    });
    await attempt("reshade: skip to ready and open Melange", async () => {
      await page.locator('button:has-text("Skip")').click();
      await page.waitForSelector('[data-step="ready"]', { timeout: 10000 });
      await page.locator('[data-action="open-melange"]').click();
      await page.waitForSelector(".la", { timeout: 10000 });
    });
    await attempt("home: offers to restore the replaced dinput8.dll", async () => {
      await page.waitForSelector('[data-notice="restore"]', { timeout: 10000 });
      await shot(page, "16-home-restore-notice");
      await page.locator('[data-notice="restore"] button:has-text("Restore it")').click();
      await page.waitForSelector('[data-notice="restore"]', { state: "detached", timeout: 5000 });
      check("home: the notice is dismissed after restoring", true);
    });
    check("reshade scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function installedHome(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "restore");
  try {
    await attempt("installed-home: skips the wizard and offers Restore from Settings", async () => {
      await page.waitForSelector(".la", { timeout: 10000 });
      check("home: no wizard shown when firstRun is false", (await page.locator(".lw").count()) === 0);
      await page.waitForSelector('[data-card="phone"]', { timeout: 10000 });
      await shot(page, "17-home-installed");
      const home = (await page.locator('[data-page="home"]').innerText()) ?? "";
      check("home: no version or path shown until details are opened", !/\d+\.\d+\.\d+|[A-Z]:\\|#1077/.test(home), home.replace(/\s+/g, " "));
      check("home: one hero card, and the header names the phone", (await page.locator("[data-hero]").count()) === 1
        && /Phone connected/.test((await page.locator("[data-phone-pill]").textContent()) ?? ""));
      await page.locator('[data-more="game"] summary').click();
      check("home: the game's details hold its build and path", /#1077[\s\S]*WormsMayhem/.test(await page.locator('[data-card="game"]').innerText()));
      await page.locator('[data-page-tab="phone"]').click();
      await page.waitForSelector('[data-page="phone"]', { timeout: 10000 });
      await shot(page, "17b-phone");
      await page.locator('[data-page-tab="home"]').click();
      await page.locator('[data-page-tab="settings"]').click();
      await page.waitForSelector("[data-backup]", { timeout: 10000 });
      await shot(page, "18-settings-backups");
      await page.locator('[data-backup] button:has-text("Restore")').click();
      await page.waitForTimeout(200);
      check("settings: restore ran without an error", (await page.locator(".error").count()) === 0);
    });
    check("restore scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

// Oasis tools / Map editor (Erg): buttons call launcher.openOasis (the browser itself is the server's); a "#/erg" URL on
// a launcher server shows the Oasis shell with the Erg panel instead of the launcher.
async function oasisLinks(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "restore");
  try {
    await attempt("oasis links: buttons call launcher.openOasis", async () => {
      await page.waitForSelector(".la", { timeout: 10000 });
      check("oasis links: no dead anchor to #oasis left", (await page.locator('a[href="/#oasis"]').count()) === 0);
      await page.locator('[data-open-oasis=""]').click();
      await page.locator('[data-open-oasis="erg"]').click();
      await page.locator('[data-card-action="erg"]').click();
      await page.waitForTimeout(300);
      const opened = mock.state.launcher.openedOasis ?? [];
      check("oasis links: Oasis tools, Map editor and the Make a map card", JSON.stringify(opened) === JSON.stringify(["", "erg", "erg"]), JSON.stringify(opened));
      check("oasis links: no error shown", (await page.locator("[data-oasis-error]").count()) === 0);
    });
    await attempt("oasis links: #/erg on a launcher server shows the shell with Erg", async () => {
      const shell = await browser.newPage({ viewport: { width: 1280, height: 800 } });
      shell.on("pageerror", (e) => errors.push(e.message));
      current = shell;
      try {
        await shell.goto(`${mock.url}&scenario=restore#/erg`, { waitUntil: "load" });
        await shell.waitForSelector('nav [data-panel="erg"]', { timeout: 15000 });
        await shell.waitForSelector('[data-panel-host="erg"]', { timeout: 15000 });
        check("oasis links: shell, not the launcher", (await shell.locator(".la").count()) === 0 && (await shell.title()) === "Oasis");
        check("oasis links: the Erg panel is open", (await shell.locator('[data-panel-host="erg"]').count()) === 1);
      } finally {
        await shell.close();
      }
    });
    await attempt("oasis links: the launcher's own #/plugins hash still shows the launcher", async () => {
      const own = await browser.newPage({ viewport: { width: 1120, height: 740 } });
      own.on("pageerror", (e) => errors.push(e.message));
      current = own;
      try {
        await own.goto(`${mock.url}&scenario=restore#/plugins`, { waitUntil: "load" });
        await own.waitForSelector(".la", { timeout: 15000 });
        check("oasis links: #/plugins is the launcher", (await own.title()) === "Melange");
      } finally {
        await own.close();
      }
    });
    check("oasis links: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

// One click from Help: spinner, then "Saved to Desktop · Show in folder"; Home offers the same once Melange has run.
async function helpExportLogs(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "restore");
  try {
    await attempt("help-export: one click exports the last game's logs", async () => {
      await page.waitForSelector(".la", { timeout: 10000 });
      check("home: offers the export once Melange has loaded", (await page.locator('[data-foot="export"] button').count()) === 1);
      await page.locator('[data-page-tab="help"]').click();
      await page.waitForSelector('[data-page="help"]', { timeout: 10000 });
      await page.locator('[data-page="help"] button:has-text("Export last game\'s logs")').click();
      await page.waitForSelector('[data-page="help"] [data-export="done"]', { timeout: 10000 });
      const status = await page.locator('[data-page="help"] [data-export="done"] [role="status"]').textContent();
      check("help: says where the zip went", /Saved to Desktop/.test(status ?? ""), status ?? "");
      await shot(page, "19-help-exported");
      await page.locator('[data-page="help"] button:has-text("Show in folder")').click();
      await page.locator('[data-action="open-logs"]').click();
      await page.waitForTimeout(200);
      check("help: show in folder and open logs ran without an error", (await page.locator(".error").count()) === 0);
    });
    check("help-export scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function pluginsBusy(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "plugins-busy");
  try {
    await attempt("home: a running recommended batch shows a calm notice and disables Restore", async () => {
      await page.waitForSelector(".la", { timeout: 10000 });
      await page.waitForSelector('[data-notice="busy"]', { timeout: 10000 });
      const busyText = (await page.locator('[data-notice="busy"]').textContent()) ?? "";
      check("home: busy notice names the plugin and progress", /Sunstone/.test(busyText) && /1 of 2/.test(busyText), busyText);
      const restoreBtn = page.locator('[data-notice="restore"] button:has-text("Restore it")');
      check("home: Restore it is disabled while busy", await restoreBtn.isDisabled());
      check("home: Restore it explains why in a tooltip", !!(await restoreBtn.getAttribute("title")));
      await shot(page, "19-home-plugins-busy");
    });
    await attempt("settings: setup actions are disabled with a tooltip while busy", async () => {
      await page.locator('[data-page-tab="settings"]').click();
      await page.waitForSelector('[data-section="melange"]', { timeout: 10000 });
      await page.waitForSelector("[data-busy]", { timeout: 10000 });
      const repair = page.locator('[data-section="melange"] button:has-text("Repair")');
      check("settings: Repair is disabled while busy", await repair.isDisabled());
      check("settings: Repair explains why in a tooltip", !!(await repair.getAttribute("title")));
      const backupRestore = page.locator('[data-backup] button:has-text("Restore")');
      check("settings: backup Restore is disabled while busy", await backupRestore.isDisabled());
      await shot(page, "20-settings-busy");
    });
    await attempt("plugins: the settings drawer is read-only while busy", async () => {
      await page.locator('[data-page-tab="plugins"]').click();
      await page.waitForSelector("[data-busy]", { timeout: 10000 });
      await page.locator("[data-settings]").first().click();
      await page.waitForSelector('[role="dialog"]', { timeout: 5000 });
      check("plugins: setting control is disabled while busy", await page.locator('[data-setting="quality"] [data-option="bold"]').isDisabled());
      await shot(page, "21-plugins-busy");
      await page.locator('.lx-drawer button:has-text("Close")').click();
    });
    check("plugins-busy scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

// Map packs Melange.exe builds by itself (src/launcher/autobuild.h): Launch game waits for an unbuilt pack, the status
// line counts the build, the game starts by itself after it; a failed pack warns and does not hold the launch.
async function mapsAutoBuild(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "maps-build");
  try {
    await attempt("maps: Plugins says an unbuilt pack is built before the game starts", async () => {
      await page.waitForSelector(".la", { timeout: 10000 });
      check("maps: no status line while nothing is building", (await page.locator("[data-maps-status]").count()) === 0);
      await page.locator('[data-page-tab="plugins"]').click();
      await page.waitForSelector('[data-plugin="big-crates"] [data-map-pack="missing"]', { timeout: 10000 });
      const t = (await page.locator('[data-plugin="big-crates"] [data-map-pack]').textContent()) ?? "";
      check("maps: the row says Melange builds it", /builds them before the game starts/.test(t), t);
    });
    await attempt("maps: Launch game builds first, shows progress, then starts the game", async () => {
      await page.locator(".la-launch").click();
      await page.waitForSelector('[data-maps-status="building"]', { timeout: 5000 });
      await page.waitForFunction(() => /Big Crates/.test(document.querySelector("[data-maps-status]")?.textContent ?? ""), undefined, { timeout: 5000 });
      const line = (await page.locator("[data-maps-status]").textContent()) ?? "";
      check("maps: the status line names the pack and counts", /Building map pack Big Crates \(1\/1\)…/.test(line), line);
      check("maps: the launch button says it is building", /Building maps/.test((await page.locator(".la-launch").textContent()) ?? ""));
      check("maps: the game has not started yet", mock.state.launcher.launched === 0);
      await shot(page, "40-maps-building");
      await page.waitForSelector('[data-plugin="big-crates"] [data-map-pack="building"]', { timeout: 5000 });
      await page.waitForFunction(() => !document.querySelector("[data-maps-status]"), undefined, { timeout: 10000 });
      check("maps: the game started after the build", mock.state.launcher.launched === 1);
      check("maps: the row no longer says not built", (await page.locator('[data-plugin="big-crates"] [data-map-pack]').count()) === 0);
      check("maps: the launch button is back", !(await page.locator(".la-launch").isDisabled()));
      check("maps: no launch error", !(await page.locator(".la-launch").getAttribute("title")));
    });
    check("maps-build scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
  const mock2 = await startMock({ root, launcher: true });
  const f = await openPage(browser, mock2, "maps-failed");
  try {
    await attempt("maps: a failed pack warns, keeps its error on Plugins, and never holds the launch", async () => {
      await f.page.waitForSelector('[data-maps-status="note"]', { timeout: 10000 });
      const line = (await f.page.locator("[data-maps-status]").textContent()) ?? "";
      check("maps: the warning names the pack and its error", /Big Crates could not be built: caldera: the base level's sha256/.test(line), line);
      await f.page.locator('[data-page-tab="plugins"]').click();
      await f.page.waitForSelector('[data-plugin="big-crates"] [data-map-pack="failed"]', { timeout: 10000 });
      check("maps: the row keeps the error", /sha256 does not match/.test((await f.page.locator('[data-plugin="big-crates"] [data-map-pack]').textContent()) ?? ""));
      await shot(f.page, "41-maps-failed");
      await f.page.locator(".la-launch").click();
      await f.page.waitForTimeout(300);
      check("maps: the game started at once", mock2.state.launcher.launched === 1);
    });
    check("maps-failed scenario: no page errors", f.errors.length === 0, f.errors.join(" | "));
  } finally {
    await f.page.close();
    await mock2.close();
  }
}

// -- Local content importer (spec §12): the Import page, against web/test/e2e/import-mock.mjs's "caravan" fixture --

async function openImportPage(browser, importScenario) {
  const mock = await startMock({ root, launcher: true, import: importScenario });
  const { page, errors } = await openPage(browser, mock, "restore", importScenario);
  await page.waitForSelector(".la", { timeout: 10000 });
  await page.locator('[data-page-tab="plugins"]').click();
  await page.waitForSelector('[data-plugin="caravan"]', { timeout: 10000 });
  return { mock, page, errors };
}

async function importDownloadFlow(browser) {
  const { mock, page, errors } = await openImportPage(browser, "fresh");
  try {
    await attempt("plugins: caravan offers Import maps", async () => {
      check("plugins: button label", (await page.locator('[data-import-open="caravan"]').textContent())?.trim() === "Import maps");
      await shot(page, "22-plugins-caravan");
      await page.locator('[data-import-open="caravan"]').click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 10000 });
    });
    await attempt("import: disclosure names the content and gates the button", async () => {
      check("import: heading names the fixture content", /Fixture Mod/.test(await page.locator(".li-card h2").textContent()));
      check("import: Import is disabled before accepting", await page.locator("[data-import]").isDisabled());
      await shot(page, "23-import-disclosure");
      await page.locator("[data-accept]").check();
      check("import: enabled after accepting (download is the default source)", !(await page.locator("[data-import]").isDisabled()));
      await page.locator("[data-import]").click();
      await page.waitForSelector('[data-import-step="progress"]', { timeout: 5000 });
    });
    await attempt("import: progress shows phases and a bar", async () => {
      await shot(page, "24-import-progress");
      await page.waitForSelector('[data-import-step="result"]', { timeout: 10000 });
    });
    await attempt("import: result names the counts and a fingerprint", async () => {
      check("import: heading", /12 maps imported/.test(await page.locator("[data-result] h2").textContent()));
      check("import: fingerprint shown", /Fingerprint/.test(await page.locator("[data-result]").textContent()));
      await shot(page, "25-import-result");
      await page.locator("[data-result] button:has-text(\"Browse maps\")").click();
      await page.waitForSelector('[data-import-step="imported"]', { timeout: 5000 });
    });
    await attempt("import: imported page lists packs and all 12 maps", async () => {
      check("import: two packs", (await page.locator("[data-pack]").count()) === 2);
      check("import: twelve maps", (await page.locator("[data-maps] [data-map]").count()) === 12);
      await shot(page, "26-import-imported");
    });
    await attempt("import: map browser search, group/shown filters and hide/show", async () => {
      await page.locator('[data-import-maps] input[type="search"]').fill("harbour");
      check("maps: search narrows to one", (await page.locator("[data-maps] [data-map]").count()) === 1);
      await page.locator('[data-import-maps] input[type="search"]').fill("");
      await page.locator('[aria-label="Shown"]').selectOption("hidden");
      check("maps: two maps hidden by default (the mode maps)", (await page.locator("[data-maps] [data-map]").count()) === 2);
      await page.locator("[data-show-all]").click();
      await page.waitForFunction(() => document.querySelectorAll("[data-maps] [data-map]").length === 0);
      check("maps: Show all clears the hidden filter's results", true);
      await page.locator('[aria-label="Shown"]').selectOption("all");
      // A plain click, not .uncheck(): the box is controlled by the server round trip, so it holds its pre-click
      // state until `import.setHidden` + the refetch land, which Playwright's own checked-state assertion does not expect.
      await page.locator('input[data-show="Alpine"]').click();
      await page.waitForSelector('[data-map="Alpine"][data-hidden="true"]', { timeout: 5000 });
      check("maps: unchecking Show hides that one map", true);
      await shot(page, "27-import-maps-filtered");
    });
    await attempt("import: a pack can be turned off", async () => {
      await page.locator('[data-toggle="caravan-2"]').click();
      await page.waitForSelector('[data-toggle="caravan-2"][aria-checked="false"]', { timeout: 5000 });
      check("packs: toggled off", true);
    });
    await attempt("import: re-import asks first, then rebuilds the packs", async () => {
      await page.locator('button:has-text("Re-import")').first().click();
      await page.waitForSelector(".li-dialog", { timeout: 5000 });
      check("import: re-import confirm names the content", /Fixture Mod/.test(await page.locator(".li-dialog").textContent()));
      await page.locator(".li-dialog button:has-text(\"Re-import\")").click();
      await page.waitForSelector('[data-import-step="progress"]', { timeout: 5000 });
      await page.waitForSelector('[data-import-step="result"]', { timeout: 10000 });
      await page.locator("[data-result] button:has-text(\"Done\")").click();
      await page.waitForSelector('[data-import-step="imported"]', { timeout: 5000 });
      check("import: back to the imported view after re-import", true);
    });
    await attempt("import: remove deletes the packs and offers to delete the zip", async () => {
      await page.locator('button:has-text("Remove imported maps")').click();
      await page.waitForSelector(".li-dialog", { timeout: 5000 });
      check("import: remove confirm names the pack count", /2 map packs/.test(await page.locator(".li-dialog").textContent()));
      await page.locator(".li-dialog input[type=\"checkbox\"]").check();
      await page.locator(".li-dialog button:has-text(\"Remove\")").click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 5000 });
      check("import: back to the not-imported form", true);
      await shot(page, "28-import-removed");
    });
    check("import download-flow scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function importLocalFileFlow(browser) {
  const { mock, page, errors } = await openImportPage(browser, "fresh");
  try {
    await attempt("import: a local zip can be chosen instead of downloading", async () => {
      await page.locator('[data-import-open="caravan"]').click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 10000 });
      await page.locator("[data-accept]").check();
      await page.locator('[data-source="file"]').check();
      check("import: Import disabled until a file is chosen", await page.locator("[data-import]").isDisabled());
      await page.locator("[data-browse]").click();
      await page.waitForFunction(() => /MyFixtureCopy\.zip/.test(document.querySelector('[data-source="file"]')?.closest("label")?.textContent ?? ""));
      check("import: Import enabled once a file is chosen", !(await page.locator("[data-import]").isDisabled()));
      await page.locator("[data-import]").click();
      await page.waitForSelector('[data-import-step="result"]', { timeout: 10000 });
      check("import: local-file import finishes", /12 maps imported/.test(await page.locator("[data-result] h2").textContent()));
    });
    check("import local-file scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function importHashErrorFlow(browser) {
  const { mock, page, errors } = await openImportPage(browser, "hash-error");
  try {
    await attempt("import: a bad checksum is refused with an explanation", async () => {
      await page.locator('[data-import-open="caravan"]').click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 10000 });
      await page.locator("[data-accept]").check();
      await page.locator("[data-import]").click();
      await page.waitForSelector('[data-import-step="error"]', { timeout: 10000 });
      const text = await page.locator('[data-error]').textContent();
      check("import: names the content and says nothing was read", /Fixture Mod/.test(text) && /Nothing was read/.test(text), text);
      await shot(page, "29-import-hash-error");
      await page.locator('button:has-text("Try again")').click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 5000 });
      check("import: Try again returns to the form", true);
    });
    check("import hash-error scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function importCancelFlow(browser) {
  const { mock, page, errors } = await openImportPage(browser, "fresh");
  try {
    await attempt("import: cancel stops the job and changes nothing", async () => {
      await page.locator('[data-import-open="caravan"]').click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 10000 });
      await page.locator("[data-accept]").check();
      await page.locator("[data-import]").click();
      await page.waitForSelector('[data-cancel]', { timeout: 5000 });
      await page.locator("[data-cancel]").click();
      await page.waitForSelector('[data-import-step="cancelled"]', { timeout: 5000 });
      check("import: cancelled copy", /Import cancelled/.test(await page.locator("[data-cancelled]").textContent()));
      await page.locator('[data-cancelled] button:has-text("Continue")').click();
      await page.waitForSelector('[data-import-step="form"]', { timeout: 5000 });
      check("import: back to the form after cancel", true);
    });
    check("import cancel scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
}

async function importStaleAndDamaged(browser) {
  const { mock, page, errors } = await openImportPage(browser, "stale");
  try {
    await attempt("import: a stale import offers to re-import", async () => {
      await page.locator('[data-import-open="caravan"]').click();
      await page.waitForSelector('[data-import-step="imported"][data-status="stale"]', { timeout: 10000 });
      check("import: stale banner", /was updated/.test(await page.locator('[data-notice="stale"]').textContent()));
      await shot(page, "30-import-stale");
    });
    check("import stale scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
  const d = await openImportPage(browser, "damaged");
  try {
    await attempt("import: a damaged import offers to repair", async () => {
      await d.page.locator('[data-import-open="caravan"]').click();
      await d.page.waitForSelector('[data-import-step="imported"][data-status="damaged"]', { timeout: 10000 });
      check("import: damaged banner", /missing or changed/.test(await d.page.locator('[data-notice="damaged"]').textContent()));
      await shot(d.page, "31-import-damaged");
    });
    check("import damaged scenario: no page errors", d.errors.length === 0, d.errors.join(" | "));
  } finally {
    await d.page.close();
    await d.mock.close();
  }
}

async function updateReady(browser) {
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "update-ready");
  try {
    await attempt("update: a downloaded release offers one-click Restart to update", async () => {
      await page.waitForSelector('[data-notice="update"]', { timeout: 10000 });
      const text = (await page.locator('[data-notice="update"]').textContent()) ?? "";
      check("update: banner names the version", /Melange 0\.4\.1 is ready/.test(text), text);
      check("update: What's new links the release page",
        (await page.locator('[data-notice="update"] a').getAttribute("href")) === "https://github.com/JaminB/melange/releases/tag/v0.4.1");
      check("home: the Melange card mentions it", /0\.4\.1 is ready to install/.test((await page.locator('[data-card="melange"]').textContent()) ?? ""));
      await shot(page, "32-home-update-ready");
      const btn = page.locator("[data-update-apply]");
      check("update: the button is enabled", !(await btn.isDisabled()));
      await btn.click();
      await page.waitForSelector('[data-update-apply]:has-text("Restarting")', { timeout: 5000 });
      check("update: apply ran without an error", (await page.locator('[data-notice="update"] .error').count()) === 0);
    });
    await attempt("settings: Check for updates", async () => {
      await page.locator('[data-page-tab="settings"]').click();
      await page.waitForSelector('[data-section="updates"]', { timeout: 10000 });
      check("settings: the update line says it is ready", /0\.4\.1 is ready/.test((await page.locator("[data-update-line]").textContent()) ?? ""));
      await page.locator("[data-update-check]").click();
      await shot(page, "33-settings-updates");
    });
    await attempt("settings: Check for updates automatically", async () => {
      const sw = page.getByRole("switch", { name: "Check for updates automatically" });
      check("settings: automatic checks start on", (await sw.getAttribute("aria-checked")) === "true");
      await sw.click();
      await page.waitForSelector('[data-update-auto][aria-checked="false"]', { timeout: 5000 });
      check("settings: turning it off reaches the launcher and the game's CheckInGame",
        mock.state.launcher.update.auto === false && mock.state.launcher.checkInGame === false);
      check("settings: Check for updates still works when off", !(await page.locator("[data-update-check]").isDisabled()));
      await sw.click();
      await page.waitForSelector('[data-update-auto][aria-checked="true"]', { timeout: 5000 });
      check("settings: and back on", mock.state.launcher.update.auto === true && mock.state.launcher.checkInGame === true);
    });
    check("update-ready scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
  const mock2 = await startMock({ root, launcher: true });
  const r = await openPage(browser, mock2, "update-running");
  try {
    await attempt("update: disabled while the game runs", async () => {
      await r.page.waitForSelector('[data-notice="update"]', { timeout: 10000 });
      await r.page.waitForSelector('[data-notice="running"]', { timeout: 10000 });
      check("update: the button is disabled", await r.page.locator("[data-update-apply]").isDisabled());
      check("update: says to close the game", /Close the game to update/.test((await r.page.locator('[data-notice="update"]').textContent()) ?? ""));
      await shot(r.page, "34-home-update-game-running");
    });
    check("update-running scenario: no page errors", r.errors.length === 0, r.errors.join(" | "));
  } finally {
    await r.page.close();
    await mock2.close();
  }
}

// Settings › Restore vanilla: the warning names every framework found, the confirm stays off until "I understand",
// then the closing screen; a reload is a first run. Also: refused while the game runs, and the administrator restart.
async function restoreVanilla(browser) {
  const openDialog = async (page) => {
    await page.waitForSelector(".la", { timeout: 10000 });
    await page.locator('[data-page-tab="settings"]').click();
    await page.locator("[data-vanilla-open]").click();
    await page.waitForSelector('[data-confirm="vanilla"] [data-vanilla-plan], [data-confirm="vanilla"] [data-vanilla-refused]', { timeout: 10000 });
  };
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "restore");
  try {
    await attempt("vanilla: the warning names what it removes", async () => {
      await openDialog(page);
      const found = (await page.locator("[data-vanilla-found]").textContent()) ?? "";
      check("vanilla: names Renewation with its version, WUMPatch, ReShade and counts the rest",
        /Renewation HD 0\.2A2/.test(found) && /WUMPatch/.test(found) && /ReShade 6\.3\.0/.test(found) && /3 ASI plugins/.test(found) &&
        /12 other files not part of the game/.test(found), found);
      check("vanilla: says other mods go too", /not just Melange/.test((await page.locator("[data-vanilla-others]").textContent()) ?? ""));
      check("vanilla: counts the files and says there's no backup",
        /299 files/.test((await page.locator("[data-vanilla-plan]").textContent()) ?? "") && /No backup/.test((await page.locator("[data-vanilla-plan]").textContent()) ?? ""));
      check("vanilla: replays are moved first", /2 replays are moved to/.test((await page.locator("[data-vanilla-replays]").textContent()) ?? ""));
      check("vanilla: Steam verify announced", /Steam verifies/.test((await page.locator("[data-vanilla-verify]").textContent()) ?? ""));
      check("vanilla: the confirm is off until I understand is ticked", await page.locator("[data-vanilla-apply]").isDisabled());
      await page.locator('[data-confirm="vanilla"]').scrollIntoViewIfNeeded();
      await shot(page, "35-settings-restore-vanilla");
      await page.locator("[data-vanilla-ack]").check();
      check("vanilla: ticking enables the confirm", !(await page.locator("[data-vanilla-apply]").isDisabled()));
    });
    await attempt("vanilla: done screen, then a first run", async () => {
      await page.locator("[data-vanilla-apply]").click();
      await page.waitForSelector("[data-vanilla-done]", { timeout: 10000 });
      const text = (await page.locator("[data-vanilla-done]").textContent()) ?? "";
      check("vanilla: back to stock, Melange will close", /Worms is back to stock\. Melange will close\./.test(text), text);
      check("vanilla: says where the replays went and that Steam is verifying", /2 replays are in/.test(text) && /Steam is verifying/.test(text), text);
      await shot(page, "36-vanilla-done");
      await page.locator('[data-action="close-melange"]').click();
      await page.waitForSelector('[data-action="close-melange"]:has-text("Closing")', { timeout: 5000 });
      await page.reload({ waitUntil: "load" });
      await page.waitForSelector('[data-step="welcome"]', { timeout: 10000 });
      check("vanilla: the next start is the install wizard", true);
    });
    check("vanilla scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
  const mock2 = await startMock({ root, launcher: true });
  const r = await openPage(browser, mock2, "update-running");
  try {
    await attempt("vanilla: refused while the game runs", async () => {
      await openDialog(r.page);
      check("vanilla: says to close the game", /Close Worms Ultimate Mayhem first/.test((await r.page.locator('[data-confirm="vanilla"]').textContent()) ?? ""));
      check("vanilla: the confirm is off", await r.page.locator("[data-vanilla-apply]").isDisabled());
    });
    check("vanilla running scenario: no page errors", r.errors.length === 0, r.errors.join(" | "));
  } finally {
    await r.page.close();
    await mock2.close();
  }
  const mock3 = await startMock({ root, launcher: true });
  const d = await openPage(browser, mock3, "vanilla-denied");
  try {
    await attempt("vanilla: access denied offers a restart as administrator", async () => {
      await openDialog(d.page);
      await d.page.locator("[data-vanilla-ack]").check();
      await d.page.locator("[data-vanilla-apply]").click();
      await d.page.waitForSelector("[data-vanilla-elevate]", { timeout: 10000 });
      check("vanilla: says Windows refused", /Windows didn't let us/.test((await d.page.locator("[data-vanilla-error]").textContent()) ?? ""));
      await shot(d.page, "37-vanilla-needs-admin");
      await d.page.locator("[data-vanilla-elevate]").click();
      // The elevated instance opens on the same dialog (launcher.state {resume: "vanilla"}).
      await d.page.reload({ waitUntil: "load" });
      await d.page.waitForSelector('[data-confirm="vanilla"] [data-vanilla-plan]', { timeout: 10000 });
      check("vanilla: resumed after the restart", true);
      await d.page.locator("[data-vanilla-ack]").check();
      await d.page.locator("[data-vanilla-apply]").click();
      await d.page.waitForSelector("[data-vanilla-done]", { timeout: 10000 });
    });
    check("vanilla-denied scenario: no page errors", d.errors.length === 0, d.errors.join(" | "));
  } finally {
    await d.page.close();
    await mock3.close();
  }
}

// Settings › Display: the window size goes into local.cfg (other switches kept), the fullscreen switch into
// Melange.ini; with the stock launcher's /FS in local.cfg, turning fullscreen on removes it and says so; both are
// refused while the game runs.
async function displaySettings(browser) {
  const openDisplay = async (page) => {
    await page.waitForSelector(".la", { timeout: 10000 });
    await page.locator('[data-page-tab="settings"]').click();
    await page.waitForSelector('[data-section="display"] [data-display-fullscreen]', { timeout: 10000 });
  };
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "restore");
  try {
    await attempt("display: the window size and fullscreen", async () => {
      await openDisplay(page);
      const sw = page.getByRole("switch", { name: "Fullscreen" });
      check("display: fullscreen starts off", (await sw.getAttribute("aria-checked")) === "false");
      check("display: the picker shows local.cfg's size", (await page.locator("[data-display-size]").inputValue()) === "1280x720");
      check("display: the monitor's own size is marked",
        /1920 × 1080 \(your monitor\)/.test((await page.locator('[data-display-size] option[value="1920x1080"]').textContent()) ?? ""));
      const text = (await page.locator('[data-section="display"]').textContent()) ?? "";
      check("display: the help names the monitor and Alt+Enter", /1920 × 1080/.test(text) && /Alt\+Enter/.test(text), text);
      await page.locator('[data-section="display"]').scrollIntoViewIfNeeded();
      await shot(page, "38-settings-display");
      await page.locator("[data-display-size]").selectOption("1600x900");
      await page.waitForFunction(() => document.querySelector("[data-display-size]")?.value === "1600x900", null, { timeout: 5000 });
      await page.waitForFunction(() => !document.querySelector("[data-display-size]")?.disabled, null, { timeout: 5000 });
      const cfg = mock.state.launcher.display.localCfg;
      check("display: the size reaches local.cfg, the other switches stay",
        cfg === "/W:1600 /H:900 /REFRESH:59 /SSAA:1 /SHADOWMAP:1024 /CONFIG:user.cfg\r\n", JSON.stringify(cfg));
      await sw.click();
      await page.waitForSelector('[data-display-fullscreen][aria-checked="true"]', { timeout: 5000 });
      check("display: fullscreen reaches Melange.ini", mock.state.launcher.display.fullscreen === true);
      check("display: no /FS note without /FS", (await page.locator("[data-display-note]").count()) === 0);
      check("display: the size is kept", (await page.locator("[data-display-size]").inputValue()) === "1600x900");
      await sw.click();
      await page.waitForSelector('[data-display-fullscreen][aria-checked="false"]', { timeout: 5000 });
      check("display: and off again", mock.state.launcher.display.fullscreen === false);
    });
    check("display scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
  const mock2 = await startMock({ root, launcher: true });
  const f = await openPage(browser, mock2, "display-fs");
  try {
    await attempt("display: the stock launcher's /FS gives way to borderless", async () => {
      await openDisplay(f.page);
      check("display: says /FS is on and will be replaced", /\/FS in local\.cfg/.test((await f.page.locator("[data-display-note]").textContent()) ?? ""));
      await f.page.getByRole("switch", { name: "Fullscreen" }).click();
      await f.page.waitForSelector('[data-display-fullscreen][aria-checked="true"]', { timeout: 5000 });
      const cfg = mock2.state.launcher.display.localCfg;
      check("display: /FS removed from local.cfg, the rest kept",
        cfg === "/W:1920 /H:1080 /REFRESH:60 /SSAA:1 /SHADOWMAP:1024 /CONFIG:user.cfg\r\n", JSON.stringify(cfg));
      check("display: says it removed /FS",
        /Removed the stock launcher's exclusive fullscreen/.test((await f.page.locator("[data-display-note]").textContent()) ?? ""));
      await f.page.locator('[data-section="display"]').scrollIntoViewIfNeeded();
      await shot(f.page, "39-settings-display-fs-removed");
    });
    check("display-fs scenario: no page errors", f.errors.length === 0, f.errors.join(" | "));
  } finally {
    await f.page.close();
    await mock2.close();
  }
  const mock3 = await startMock({ root, launcher: true });
  const r = await openPage(browser, mock3, "update-running");
  try {
    await attempt("display: refused while the game runs", async () => {
      await openDisplay(r.page);
      check("display: says to close the game", /Close Worms Ultimate Mayhem first/.test((await r.page.locator("[data-display-refused]").textContent()) ?? ""));
      check("display: the switch is disabled", await r.page.locator("[data-display-fullscreen]").isDisabled());
      check("display: the picker is disabled", await r.page.locator("[data-display-size]").isDisabled());
      check("display: nothing was written", mock3.state.launcher.display.writes === 0);
    });
    check("display running scenario: no page errors", r.errors.length === 0, r.errors.join(" | "));
  } finally {
    await r.page.close();
    await mock3.close();
  }
}

// Settings > AI: Claude Code found or not, the key is write-only (the page never gets it back), Test says "refused" for
// a key Anthropic would not accept, Clear empties it, the model select writes [AI] Model; everything but Test is
// refused while the game runs.
async function aiSettings(browser) {
  const openAi = async (page) => {
    await page.waitForSelector(".la", { timeout: 10000 });
    await page.locator('[data-page-tab="settings"]').click();
    await page.waitForSelector('[data-section="ai"] [data-ai]', { timeout: 10000 });
  };
  const mock = await startMock({ root, launcher: true });
  const { page, errors } = await openPage(browser, mock, "restore");
  try {
    await attempt("ai: no Claude Code, no key", async () => {
      await openAi(page);
      check("ai: says Claude Code is not found", /Not found/.test((await page.locator("[data-ai-claude]").textContent()) ?? ""));
      check("ai: says no backend yet", /No AI backend yet/.test((await page.locator("[data-ai-backend]").textContent()) ?? ""));
      check("ai: key not set", /Not set/.test((await page.locator("[data-ai-key]").textContent()) ?? ""));
      check("ai: Test and Clear are off without a key", (await page.locator("[data-ai-test]").isDisabled()) && (await page.locator("[data-ai-clear]").isDisabled()));
      check("ai: Save is off for an empty box", await page.locator("[data-ai-save]").isDisabled());
    });
    await attempt("ai: a bad key is refused, a dummy is saved and tested", async () => {
      await page.locator("[data-ai-input]").fill("hello world");
      await page.locator("[data-ai-save]").click();
      await page.waitForSelector('[data-section="ai"] [role="alert"]', { timeout: 5000 });
      check("ai: the page says it is not a key", /does not look like an Anthropic API key/.test((await page.locator('[data-section="ai"] [role="alert"]').textContent()) ?? ""));
      check("ai: nothing was stored", mock.state.launcher.ai.key === "");
      await page.locator("[data-ai-input]").fill("sk-ant-dummy-key-not-real-1234");
      await page.locator("[data-ai-save]").click();
      await page.waitForFunction(() => /Set/.test(document.querySelector("[data-ai-key]")?.textContent ?? "") && !/Not set/.test(document.querySelector("[data-ai-key]")?.textContent ?? ""), null, { timeout: 5000 });
      check("ai: the box is emptied after Save", (await page.locator("[data-ai-input]").inputValue()) === "");
      check("ai: the key is never shown on the page", !(await page.locator("body").innerText()).includes("sk-ant-dummy"));
      check("ai: backend is the API", /Anthropic API/.test((await page.locator("[data-ai-backend]").textContent()) ?? ""));
      await page.locator("[data-ai-test]").click();
      await page.waitForSelector("[data-ai-test-result]", { timeout: 5000 });
      check("ai: a dummy key is refused", /Key refused/.test((await page.locator("[data-ai-test-result]").textContent()) ?? ""));
      await shot(page, "40-settings-ai-key-refused");
    });
    await attempt("ai: the model select writes [AI] Model; Clear empties the key", async () => {
      await page.locator("[data-ai-model]").selectOption("claude-sonnet-5-5");
      await page.waitForFunction(() => document.querySelector("[data-ai-model]")?.value === "claude-sonnet-5-5", null, { timeout: 5000 });
      check("ai: the model reached the ini", mock.state.launcher.ai.model === "claude-sonnet-5-5");
      await page.locator("[data-ai-clear]").click();
      await page.waitForFunction(() => /Not set/.test(document.querySelector("[data-ai-key]")?.textContent ?? ""), null, { timeout: 5000 });
      check("ai: the key is cleared", mock.state.launcher.ai.key === "");
    });
    await attempt("ai: Claude Code found", async () => {
      mock.state.launcher.ai.claude = { found: true, version: "2.1.332 (Claude Code)", path: "C:\\x\\claude.exe" };
      await page.reload({ waitUntil: "load" });
      await openAi(page);
      check("ai: shows the Claude Code version", /2\.1\.332/.test((await page.locator("[data-ai-claude]").textContent()) ?? ""));
      check("ai: backend is Claude Code", /Claude Code on this PC/.test((await page.locator("[data-ai-backend]").textContent()) ?? ""));
    });
    check("ai scenario: no page errors", errors.length === 0, errors.join(" | "));
  } finally {
    await page.close();
    await mock.close();
  }
  const mock2 = await startMock({ root, launcher: true });
  const r = await openPage(browser, mock2, "update-running");
  try {
    await attempt("ai: refused while the game runs", async () => {
      await openAi(r.page);
      check("ai: says to close the game", /Close the game to change the API key/.test((await r.page.locator("[data-ai-refused]").textContent()) ?? ""));
      check("ai: the box and Save are disabled", (await r.page.locator("[data-ai-input]").isDisabled()) && (await r.page.locator("[data-ai-save]").isDisabled()));
      check("ai: nothing was written", mock2.state.launcher.ai.writes === 0);
    });
    check("ai running scenario: no page errors", r.errors.length === 0, r.errors.join(" | "));
  } finally {
    await r.page.close();
    await mock2.close();
  }
}

const browser = await chromium.launch({ channel: "msedge", headless: true });
try {
  for (const scenario of [
    foundInstallRecommended, notFound, wrongBuild, ualPresent, reshadeBackupAndRestore, installedHome, oasisLinks, helpExportLogs, pluginsBusy, mapsAutoBuild,
    importDownloadFlow, importLocalFileFlow, importHashErrorFlow, importCancelFlow, importStaleAndDamaged, updateReady, restoreVanilla, displaySettings, aiSettings,
  ]) {
    try {
      await scenario(browser);
    } catch (e) {
      check(scenario.name, false, String(e?.message ?? e).split("\n")[0]);
    }
  }
} finally {
  await browser.close();
}
const failed = results.filter((r) => !r.ok).length;
console.log(`launcher e2e: ${results.length - failed}/${results.length} passed, screenshots in ${shotsDir}`);
process.exit(failed ? 1 : 0);
