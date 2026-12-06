import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { loadConfig } from "../lib/config.mjs";
import { census, baseline, normalise, parseIni, setIniKey } from "../lib/doctor.mjs";

const fakeSys = (games = []) => ({ listGames: () => games, procStart: () => null, pidExists: () => false, procAlive: () => false, boundPorts: () => ({ udp: new Set(), tcp: new Set() }), killTree() {} });

function env() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-doc-")).replace(/\\/g, "/");
  const inst = (name, pool, oasis) => ({ name, pool, oasis, pos: [0, 0] });
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/s.xom`, steamInstallDir: `${root}/steam`, documents: `${root}/docs`,
    instances: { D: inst("JoinD", "P2", 8814), X: { ...inst("SoloX", "P3", 8816), provisioned: false } },
  };
  const D = `${raw.testenv}/D`;
  fs.mkdirSync(`${D}/Mods`, { recursive: true });
  fs.mkdirSync(`${raw.testenv}/X`, { recursive: true });
  fs.writeFileSync(`${D}/melange.asi`, "xx 0.9.0 yy 0.11.0 SweepIncompatible zz");
  fs.writeFileSync(`${D}/Melange.ini`, "[Wormsign]\r\nRecord=1                 ; keep\r\nKeepMatches=20\r\n[LocalNet]\r\nName=HostA\r\nBasePort=47700\r\n");
  fs.writeFileSync(`${D}/Mods/thumper-state.json`, JSON.stringify({ enabled: { kindjal: true, off: false } }));
  fs.writeFileSync(`${raw.testenv}/X/Melange.ini`, "[Wormsign]\nRecord=1\n");
  fs.writeFileSync(`${raw.testenv}/X/WUMFix.asi`, "x");
  const file = `${root}/c.json`;
  fs.writeFileSync(file, JSON.stringify(raw));
  return loadConfig({ PT_CONFIG: file });
}

test("ini helpers keep the line comment and line endings", () => {
  const t = "[A]\r\nk=1   ; why\r\n[B]\r\nk=2\r\n";
  assert.equal(setIniKey(t, "A", "k", 0), "[A]\r\nk=0   ; why\r\n[B]\r\nk=2\r\n");
  assert.equal(setIniKey(t, "A", "nope", 0), null);
  assert.deepEqual(parseIni(t), { A: { k: "1" }, B: { k: "2" } });
});

test("census reports version, markers, ini values and enabled plugins; X has no Melange", () => {
  const c = census(env(), fakeSys([{ pid: 5, path: "c:/elsewhere/wormsmayhem.exe" }]));
  assert.equal(c.instances.D.melange.version, "0.11.0");
  assert.deepEqual(c.instances.D.melange.markers, ["SweepIncompatible"]);
  assert.equal(c.instances.D.localnet.basePort, 47700);
  assert.equal(c.instances.D.wormsign.record, 1);
  assert.deepEqual(c.instances.D.pluginsEnabled, ["kindjal"]);
  assert.equal(c.instances.X.melange, null);
  assert.equal(c.foreignGames.length, 1);
});

test("baseline copies once and never overwrites", () => {
  const cfg = env();
  baseline(cfg);
  const bf = `${cfg.state}/baseline/D/Melange.ini`;
  const first = fs.readFileSync(bf, "utf8");
  fs.appendFileSync(`${cfg.testenv}/D/Melange.ini`, "[New]\r\n");
  const r = baseline(cfg);
  assert.ok(r.D.kept.includes("Melange.ini"));
  assert.equal(fs.readFileSync(bf, "utf8"), first);
});

test("normalise sets D, Record=0, leaves X alone, skips a running D", () => {
  const cfg = env();
  const xBefore = fs.readFileSync(`${cfg.testenv}/X/Melange.ini`, "utf8");
  const run = normalise(cfg, fakeSys([{ pid: 1, path: `${cfg.testenv.toLowerCase()}/d/wormsmayhem.exe` }]));
  assert.equal(run.changes.length, 0);
  const r = normalise(cfg, fakeSys());
  assert.equal(r.changes.length, 3);
  const ini = parseIni(fs.readFileSync(`${cfg.testenv}/D/Melange.ini`, "utf8"));
  assert.equal(ini.LocalNet.Name, "JoinD");
  assert.equal(ini.LocalNet.BasePort, "47800");
  assert.equal(ini.Wormsign.Record, "0");
  assert.equal(fs.readFileSync(`${cfg.testenv}/X/Melange.ini`, "utf8"), xBefore);
  assert.equal(normalise(cfg, fakeSys()).changes.length, 0);
});
