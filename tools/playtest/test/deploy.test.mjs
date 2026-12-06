// pt build and pt deploy: ini editing, build markers, plugin sets, pair equality, restore. Fake OS probe, fake instance folders.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import crypto from "node:crypto";
import realSys from "../lib/sys.mjs";
import * as L from "../lib/lease.mjs";
import { loadConfig, instDir } from "../lib/config.mjs";
import { applyIni, getIni } from "../lib/ini.mjs";
import { verifyAsi, build, expectedVersion } from "../lib/build.mjs";
import { deploy, parseKv, parseMods } from "../lib/deploy.mjs";
import * as P from "../lib/plugins.mjs";

const sha = (p) => crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex");
const INI = "; Melange configuration.\r\n\r\n[Logging]\r\nEnabled=1\r\nDir=                     ; JSONL session folders\r\nMaxSessions=20           ; keep the newest N\r\n\r\n[Automation]\r\nEnabled=1\r\n\r\nRunInBackground=1\r\n[LocalNet]\r\nEnabled=1\r\nName=HostA\r\n";

function mkenv() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-deploy-")).replace(/\\/g, "/");
  const inst = (name, pool, oasis) => ({ name, pool, oasis, pos: [0, 0] });
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/SaveGame.xom`, steamInstallDir: `${root}/steam`, documents: `${root}/docs`,
    checkForeign: false, checkPorts: false, exitGraceSec: 1, staleGraceSec: 60,
    instances: { A: inst("HostA", "P1", 8811), B: inst("JoinB", "P1", 8812), C: inst("HostC", "P2", 8813), D: inst("JoinD", "P2", 8814), W: inst("SoloW", "P3", 8815) },
  };
  for (const i of Object.keys(raw.instances)) {
    fs.mkdirSync(`${raw.testenv}/${i}/Mods`, { recursive: true });
    fs.writeFileSync(`${raw.testenv}/${i}/Melange.ini`, INI);
    fs.writeFileSync(`${raw.testenv}/${i}/local.cfg`, "/W:1280 /H:720");
  }
  fs.writeFileSync(raw.steamSave, crypto.randomBytes(256));
  const file = `${root}/pt-config.json`;
  fs.writeFileSync(file, JSON.stringify(raw));
  return { root, cfg: loadConfig({ PT_CONFIG: file }) };
}
const sys = {
  ...realSys, games: [], listGames() { return this.games; }, boundPorts: () => ({ udp: new Set(), tcp: new Set() }),
  killTree() {}, procAlive: () => true, pidExists: (p) => p === process.pid || realSys.pidExists(p),
};
const plugin = (root, name, id, body = "x") => {
  const d = `${root}/src/${name}`;
  fs.mkdirSync(`${d}/lua`, { recursive: true });
  fs.writeFileSync(`${d}/spice.json`, JSON.stringify({ id, version: "1.0.0" }));
  fs.writeFileSync(`${d}/lua/a.lua`, body);
  return d;
};
function dist(root, name, { version = "Melange 9.9.9", markers = ["Steam lobby/P2P over localhost", "RunInBackground", "[testiso]", "[savesandbox]"] } = {}) {
  const d = `${root}/${name}`;
  fs.mkdirSync(d, { recursive: true });
  fs.writeFileSync(`${d}/melange.asi`, Buffer.concat([Buffer.from("MZ\0\0"), Buffer.from([version, ...markers].join("\0\0")), Buffer.from([1, 2, 3])]));
  fs.writeFileSync(`${d}/Melange.pdb`, "pdb");
  fs.writeFileSync(`${d}/Melange.exe`, "exe");
  return d;
}

test("ini: comments, CRLF and neighbouring keys survive; missing keys and sections are added; no BOM", () => {
  const out = applyIni(INI, [["Logging", "Dir", "C:\\x\\logs"], ["Logging", "MaxSessions", 50], ["Automation", "Enabled", 1], ["LocalNet", "BasePort", 47700], ["Oasis", "Port", 8811]]);
  assert.match(out, /Dir=C:\\x\\logs\s+; JSONL session folders\r\n/);
  assert.match(out, /MaxSessions=50\s+; keep the newest N\r\n/);
  assert.ok(out.startsWith("; Melange configuration.\r\n"));
  assert.equal(getIni(out, "LocalNet", "BasePort"), "47700");
  assert.equal(getIni(out, "localnet", "name"), "HostA");
  assert.equal(getIni(out, "Oasis", "Port"), "8811");
  assert.ok(!out.includes("\n") || !/[^\r]\n/.test(out), "CRLF kept");
  assert.equal(applyIni(out, []), out, "no edits, no change");
  assert.equal(out.charCodeAt(0), "; ".charCodeAt(0));
  assert.equal(getIni(applyIni(INI, [["Automation", "RunInBackground", 0]]), "Automation", "RunInBackground"), "0");
});

test("parseKv and parseMods", () => {
  assert.deepEqual(parseKv("Claude.ApiKey=env:X"), ["Claude", "ApiKey", "env:X"]);
  assert.deepEqual(parseKv("A.B=c=d"), ["A", "B", "c=d"]);
  assert.throws(() => parseKv("nokey"));
  const { root } = mkenv();
  const d = plugin(root, "sand", "sandtide");
  assert.deepEqual(parseMods(`sandtide=${d}`), [{ id: "sandtide", from: d }]);
  const wt = `${root}/wt`;
  fs.mkdirSync(`${wt}/plugins/sandtide`, { recursive: true });
  fs.cpSync(d, `${wt}/plugins/sandtide/mod`, { recursive: true });
  assert.equal(parseMods(`sandtide=${wt}`)[0].from, `${wt}/plugins/sandtide/mod`, "a worktree resolves to plugins/<id>/mod");
  assert.throws(() => parseMods(`nope=${root}`), /no spice\.json/);
});

test("verifyAsi: markers, ASCII and UTF-16, and a missing one is named", () => {
  const { root } = mkenv();
  const d = dist(root, "d1");
  const ok = verifyAsi(`${d}/melange.asi`, { version: "Melange 9.9.9" });
  assert.equal(ok.ok, true);
  assert.equal(ok.sha256, sha(`${d}/melange.asi`));
  const d2 = dist(root, "d2", { markers: ["Steam lobby/P2P over localhost", "RunInBackground"] });
  const bad = verifyAsi(`${d2}/melange.asi`, { version: "Melange 9.9.9" });
  assert.equal(bad.ok, false);
  assert.deepEqual(bad.missing, ["testiso", "savesandbox"]);
  assert.equal(verifyAsi(`${d2}/melange.asi`, { version: "Melange 9.9.9", skip: ["testiso", "savesandbox"] }).ok, true);
  assert.equal(verifyAsi(`${d}/melange.asi`, { version: "Melange 9.9.8" }).ok, false, "wrong version");
  fs.writeFileSync(`${d}/u.asi`, Buffer.concat(["Melange 9.9.9", "Steam lobby/P2P over localhost", "RunInBackground", "[testiso]", "[savesandbox]"].map((s) => Buffer.from(s, "utf16le"))));
  assert.equal(verifyAsi(`${d}/u.asi`, { version: "Melange 9.9.9" }).ok, true, "UTF-16 strings count");
});

test("build: refuses a bad --out, runs build.ps1 into dist-<out>, refuses a build without the markers, holds a lock", async () => {
  const { root, cfg } = mkenv();
  const wt = `${root}/wt`;
  fs.mkdirSync(wt, { recursive: true });
  fs.writeFileSync(`${wt}/build.ps1`, "# fake");
  fs.writeFileSync(`${wt}/CMakeLists.txt`, "project(Melange VERSION 9.9.9 LANGUAGES C CXX)\n");
  assert.equal(expectedVersion(wt), "Melange 9.9.9");
  assert.equal((await build(cfg, { worktree: wt, out: "" })).ok, false);
  assert.match((await build(cfg, { worktree: wt, out: "../dist" })).error, /--out/);
  let args;
  const fake = (markers) => async (a) => { args = a; dist(wt, "dist-va-x", { markers }); return 0; };
  const good = await build(cfg, { worktree: wt, out: "va-x", run: fake(["Steam lobby/P2P over localhost", "RunInBackground", "[testiso]", "[savesandbox]"]) });
  assert.equal(good.ok, true, JSON.stringify(good));
  assert.equal(good.dist, `${wt}/dist-va-x`);
  assert.deepEqual(args.slice(-6), ["-File", `${wt}/build.ps1`, "-PrivateDir", "C:/Users/Jamin/Desktop/melange-private", "-Out", "va-x"]);
  assert.equal(good.sha256, sha(`${wt}/dist-va-x/melange.asi`));
  assert.ok(!fs.existsSync(`${wt}/dist`), "dist\\ is never used");
  const bad = await build(cfg, { worktree: wt, out: "va-x", run: fake(["Steam lobby/P2P over localhost"]) });
  assert.equal(bad.ok, false);
  assert.match(bad.error, /lacks markers: automation, testiso, savesandbox/);
  assert.deepEqual(fs.readdirSync(`${cfg.state}/locks`), [], "lock released");
  // a second build of the same worktree+out while one runs is busy
  let release;
  const slow = build(cfg, { worktree: wt, out: "va-x", run: () => new Promise((r) => { release = r; }) });
  await new Promise((r) => setTimeout(r, 50));
  const second = await build(cfg, { worktree: wt, out: "va-x", run: fake([]) });
  assert.equal(second.error, "busy");
  const other = await build(cfg, { worktree: wt, out: "va-y", run: async () => { dist(wt, "dist-va-y"); return 0; } });
  assert.equal(other.ok, true, "another out name has its own lock");
  release(1);
  assert.equal((await slow).ok, false);
});

test("deploy: pair A+B gets ports, names, Oasis ports, TestIso/SaveSandbox; restore is byte-identical", () => {
  const { root, cfg } = mkenv();
  const d = dist(root, "dist-va-t");
  const before = Object.fromEntries(["A", "B"].map((i) => [i, { ini: sha(`${instDir(cfg, i)}/Melange.ini`), cfg: sha(`${instDir(cfg, i)}/local.cfg`) }]));
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["A", "B"] }, sys);
  assert.ok(r.ok, JSON.stringify(r));
  const x = deploy(cfg, { lease: r.lease.id, build: d, version: "Melange 9.9.9", ini: ["Wormsign.KeepMatches=7"] }, sys);
  assert.equal(x.ok, true, JSON.stringify(x));
  for (const [i, name, oasis] of [["A", "HostA", "8811"], ["B", "JoinB", "8812"]]) {
    const t = fs.readFileSync(`${instDir(cfg, i)}/Melange.ini`, "utf8");
    assert.equal(getIni(t, "LocalNet", "BasePort"), "47700");
    assert.equal(getIni(t, "LocalNet", "Name"), name);
    assert.equal(getIni(t, "Oasis", "Port"), oasis);
    assert.equal(getIni(t, "Oasis", "PortRange"), "1");
    assert.equal(getIni(t, "TestIso", "Tag"), i);
    assert.equal(getIni(t, "TestIso", "Enabled"), "1");
    assert.equal(getIni(t, "SaveSandbox", "Enabled"), "1");
    assert.equal(getIni(t, "SaveSandbox", "Dir"), "Melange\\save");
    assert.equal(getIni(t, "Rules", "Dir"), "Melange/rules-va");
    assert.equal(getIni(t, "Logging", "Dir"), `${instDir(cfg, i).split("/").join("\\")}\\Melange\\logs-va`);
    assert.equal(getIni(t, "Wormsign", "KeepMatches"), "7", "a scenario override wins");
    assert.equal(getIni(t, "Wormsign", "Exchange"), "1");
    assert.equal(getIni(t, "NetSession", "FixCameraHold"), "1");
    assert.match(t, /^; Melange configuration\./, "no BOM, first comment intact");
    assert.equal(sha(`${instDir(cfg, i)}/melange.asi`), sha(`${d}/melange.asi`));
    assert.equal(JSON.parse(fs.readFileSync(`${cfg.state}/deployed/${i}.json`, "utf8")).sha256, sha(`${d}/melange.asi`));
  }
  assert.equal(getIni(fs.readFileSync(`${instDir(cfg, "B")}/Melange.ini`, "utf8"), "Update", "Enabled"), "0");
  const e = L.endLease(cfg, r.lease.id, "released", sys);
  assert.ok(e.ok);
  for (const i of ["A", "B"]) {
    assert.equal(sha(`${instDir(cfg, i)}/Melange.ini`), before[i].ini, `${i}: Melange.ini byte-identical after restore`);
    assert.equal(sha(`${instDir(cfg, i)}/local.cfg`), before[i].cfg);
  }
});

test("deploy: refusals (no markers, game running, public dist, no lease)", () => {
  const { root, cfg } = mkenv();
  const r = L.tryAcquire(cfg, { mode: "solo", insts: [] }, sys);
  const i = r.lease.inst;
  const noMark = dist(root, "dist-va-n", { markers: ["RunInBackground"] });
  const x = deploy(cfg, { lease: r.lease.id, build: noMark, version: "Melange 9.9.9" }, sys);
  assert.equal(x.ok, false);
  assert.match(x.error, /lacks markers: localnet, testiso, savesandbox/);
  assert.equal(sha(`${instDir(cfg, i)}/Melange.ini`), sha(`${instDir(cfg, i)}/Melange.ini`));
  assert.ok(!fs.existsSync(`${instDir(cfg, i)}/melange.asi`), "nothing was copied");
  const pub = dist(root, "dist");
  assert.match(deploy(cfg, { lease: r.lease.id, build: pub, version: "Melange 9.9.9" }, sys).error, /public dist/);
  const good = dist(root, "dist-va-g");
  const busy = { ...sys, games: [{ pid: 1234, start: "t", path: `${L.norm(instDir(cfg, i))}/wormsmayhem.exe` }] };
  const g = deploy(cfg, { lease: r.lease.id, build: good, version: "Melange 9.9.9" }, busy);
  assert.equal(g.ok, false);
  assert.match(g.error, /is running/);
  assert.match(deploy(cfg, { lease: "L-none", build: good }, sys).error, /no such lease/);
  L.endLease(cfg, r.lease.id, "released", sys);
});

test("deploy: a pair whose plugin folders differ is refused before anything changes; equal ones pass; restore puts plugins back", () => {
  const { root, cfg } = mkenv();
  const A = `${instDir(cfg, "A")}/Mods`, B = `${instDir(cfg, "B")}/Mods`;
  for (const [mods, body] of [[A, "v1"], [B, "v2"]]) {
    fs.cpSync(plugin(root, `s-${body}`, "sandtide", body), `${mods}/sandtide`, { recursive: true });
    fs.cpSync(plugin(root, `o-${body}`, "other", "same"), `${mods}/other`, { recursive: true });
    fs.writeFileSync(`${mods}/thumper-state.json`, JSON.stringify({ version: 1, enabled: { sandtide: true, other: false }, pins: [] }));
  }
  const stateA = sha(`${A}/thumper-state.json`);
  const r = L.tryAcquire(cfg, { mode: "inst", insts: ["A", "B"] }, sys);
  const iniA = sha(`${instDir(cfg, "A")}/Melange.ini`);
  const x = deploy(cfg, { lease: r.lease.id, only: ["sandtide"] }, sys);
  assert.equal(x.ok, false);
  assert.match(x.error, /plugin content differs/);
  assert.match(x.diffs.join(), /sandtide/);
  assert.equal(sha(`${instDir(cfg, "A")}/Melange.ini`), iniA, "a refusal writes nothing");
  assert.equal(sha(`${A}/thumper-state.json`), stateA);
  assert.ok(!fs.existsSync(`${cfg.state}/runs/${r.lease.id}/A/plugins-backup`));

  // installing the same folder on both makes them equal; `only` turns the rest off
  const src = plugin(root, "wt-sand", "sandtide", "v3");
  const ok = deploy(cfg, { lease: r.lease.id, only: ["sandtide"], mods: [{ id: "sandtide", from: src }] }, sys);
  assert.equal(ok.ok, true, JSON.stringify(ok));
  assert.equal(fs.readFileSync(`${B}/sandtide/lua/a.lua`, "utf8"), "v3");
  assert.deepEqual(Object.keys(ok.insts.A.plugins.on), ["sandtide"]);
  assert.deepEqual(JSON.parse(fs.readFileSync(`${A}/thumper-state.json`, "utf8")).enabled, { other: false, sandtide: true });
  assert.equal(JSON.parse(fs.readFileSync(`${A}/thumper-state.json`, "utf8")).pins.length, 0, "other state keys kept");
  assert.equal(P.hashDir(`${A}/sandtide`), P.hashDir(`${B}/sandtide`));

  // a second deploy keeps the first backup
  assert.equal(deploy(cfg, { lease: r.lease.id, only: ["sandtide", "other"], mods: [{ id: "sandtide", from: src }] }, sys).ok, true);
  const e = L.endLease(cfg, r.lease.id, "released", sys);
  assert.equal(e.ended.restored.plugins.length, 2);
  assert.equal(fs.readFileSync(`${A}/sandtide/lua/a.lua`, "utf8"), "v1");
  assert.equal(fs.readFileSync(`${B}/sandtide/lua/a.lua`, "utf8"), "v2");
  assert.equal(sha(`${A}/thumper-state.json`), stateA, "thumper-state.json byte-identical");
});

test("plugins: a plugin that was not installed is removed on restore; only names a missing plugin -> error", () => {
  const { root } = mkenv();
  const mods = `${root}/Mods`, bk = `${root}/bk`;
  fs.mkdirSync(mods, { recursive: true });
  const src = plugin(root, "new", "newone");
  assert.throws(() => P.plan(mods, { only: ["ghost"] }), /no plugin ghost/);
  assert.throws(() => P.plan(mods, { install: [{ id: "wrong", from: src }] }), /not 'wrong'/);
  P.apply(mods, bk, { install: [{ id: "newone", from: src }] });
  assert.ok(fs.existsSync(`${mods}/newone/spice.json`));
  assert.equal(JSON.parse(fs.readFileSync(`${mods}/thumper-state.json`, "utf8")).enabled.newone, true);
  assert.equal(P.restore(mods, bk).restored, true);
  assert.ok(!fs.existsSync(`${mods}/newone`));
  assert.ok(!fs.existsSync(`${mods}/thumper-state.json`), "there was no state file before");
  assert.equal(P.restore(mods, bk).restored, false, "idempotent");
});

test("secrets: value from the environment only, redacted in the manifest, gone after restore", () => {
  const { root, cfg } = mkenv();
  const r = L.tryAcquire(cfg, { mode: "solo", insts: [] }, sys);
  const i = r.lease.inst;
  const before = sha(`${instDir(cfg, i)}/Melange.ini`);
  const bare = deploy(cfg, { lease: r.lease.id, secret: ["Claude.ApiKey=sk-literal"] }, sys, {});
  assert.equal(bare.ok, false);
  assert.match(bare.error, /must be env:VAR/);
  assert.equal(deploy(cfg, { lease: r.lease.id, secret: ["Claude.ApiKey=env:VA_KEY"] }, sys, {}).ok, false, "unset variable");
  const x = deploy(cfg, { lease: r.lease.id, secret: ["Claude.ApiKey=env:VA_KEY"] }, sys, { VA_KEY: "sk-test-12345" });
  assert.equal(x.ok, true, JSON.stringify(x));
  assert.equal(getIni(fs.readFileSync(`${instDir(cfg, i)}/Melange.ini`, "utf8"), "Claude", "ApiKey"), "sk-test-12345");
  const man = fs.readFileSync(`${cfg.state}/runs/${r.lease.id}/deploy-manifest.json`, "utf8");
  assert.ok(!man.includes("sk-test-12345"), "the manifest never holds the secret");
  assert.ok(man.includes("Claude.ApiKey=<redacted>"));
  assert.ok(!JSON.stringify(x).includes("sk-test-12345"));
  assert.equal(x.insts[i].ini.keys.some((k) => k.startsWith("Wormsign.Exchange=0")), true, "a solo lease deploys the solo profile");
  L.endLease(cfg, r.lease.id, "released", sys);
  const after = fs.readFileSync(`${instDir(cfg, i)}/Melange.ini`, "utf8");
  assert.ok(!after.includes("sk-test-12345"));
  assert.equal(sha(`${instDir(cfg, i)}/Melange.ini`), before);
});
