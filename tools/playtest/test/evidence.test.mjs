// lib/evidence.mjs without a game: secret masking, run folder, grab with a simulated automation consumer (exact-name delete),
// ffmpeg arguments, log-armed waits, manifest and verdict against their schemas, the procaudio tool's error path.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { spawnSync } from "node:child_process";
import * as E from "../lib/evidence.mjs";
import * as G from "../lib/game.mjs";
import { validate } from "../lib/schema.mjs";
import { loadConfig } from "../lib/config.mjs";
import * as P from "../lib/png.mjs";

const tmp = () => fs.mkdtempSync(path.join(os.tmpdir(), "pt-evid-")).replace(/\\/g, "/");

function mkcfg() {
  const root = tmp();
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/Save.xom`, steamInstallDir: `${root}/steam`, documents: `${root}/docs`,
    instances: { W: { name: "SoloW", pool: "P3", oasis: 18815, pos: [0, 0] }, C: { name: "HostC", pool: "P2", oasis: 18813, pos: [0, 0] } },
  };
  for (const i of ["W", "C"]) fs.mkdirSync(`${raw.testenv}/${i}/Melange`, { recursive: true });
  fs.mkdirSync(`${raw.state}/runs`, { recursive: true });
  const f = `${root}/c.json`;
  fs.writeFileSync(f, JSON.stringify(raw));
  return loadConfig({ PT_CONFIG: f });
}

test("redactText masks Oasis keys, bearer tokens, assignments, provider keys and e-mail addresses", () => {
  const src = [
    "oasis ws://127.0.0.1:8815/?k=AbCdEf123456&x=1",
    "Authorization: Bearer abcdefghijklmnop.qrstu",
    'api_key = "sk-1234567890abcdefghij"',
    "token=ghp_abcdefghijklmnopqrstuvwxyz0123",
    "mail me at someone@example.com",
    "plain line, nothing to hide: tick 1500 diverged=0",
  ].join("\n");
  const r = E.redactText(src);
  assert.ok(!/AbCdEf123456|abcdefghijklmnop|sk-1234567890|ghp_abcdef|someone@example/.test(r.text), r.text);
  assert.ok(r.text.includes("diverged=0") && r.text.includes("?k=***&x=1"));
  assert.ok(r.hits.length >= 4);
  assert.equal(E.redactText("nothing here").hits.length, 0);
  // pt's own masks are not secrets (a --secret deploy writes "AI.ApiKey=<redacted>" into deploy-manifest.json)
  assert.equal(E.redactText('"AI.ApiKey=<redacted>", "api_key: ***"').hits.length, 0);
  // DPAPI-protected ini values ([Thumper] GrantSalt, [AI] ApiKey) leave no "dpapi:" text
  const d = E.redactText("GrantSalt=dpapi:AQAAANCMnd8BFdERjHoAwE/Cl+sBAAAA==\nApiKey = dpapi:AQAAANCMnd8BFdER");
  assert.ok(!/dpapi:/.test(d.text) && d.text.includes("GrantSalt=<dpapi-protected>"), d.text);
});

test("redactIni keeps the profile, masks sensitive keys, drops comments and empty keys", () => {
  const ini = "[Oasis]\nEnabled=1 ; on\nPort=8815\nToken=abc123\n[Sec]\nContactEmail=me@x.org\nEmpty=\n; comment\n[Logging]\nDir=Melange\\logs-va\n";
  const o = E.redactIni(ini);
  assert.deepEqual(o.Oasis, { Enabled: "1", Port: "8815", Token: "<redacted>" });
  assert.equal(o.Sec.ContactEmail, "<redacted>");
  assert.equal(o.Sec.Empty, undefined);
  assert.equal(o.Logging.Dir, "Melange\\logs-va");
});

test("copyEvidence masks text, copies binaries as they are and cuts a huge file at a line", () => {
  const d = tmp();
  fs.writeFileSync(`${d}/a.log`, "url ws://h/?k=SECRETKEY99 end\n");
  fs.writeFileSync(`${d}/b.png`, Buffer.from([1, 2, 3, 4]));
  const r = E.copyEvidence(`${d}/a.log`, `${d}/out/a.log`);
  assert.equal(r.redacted, 1);
  assert.ok(!fs.readFileSync(`${d}/out/a.log`, "utf8").includes("SECRETKEY99"));
  E.copyEvidence(`${d}/b.png`, `${d}/out/b.png`);
  assert.deepEqual([...fs.readFileSync(`${d}/out/b.png`)], [1, 2, 3, 4]);
  fs.writeFileSync(`${d}/big.log`, Array.from({ length: 2000 }, (_, i) => `line ${i}`).join("\n") + "\n");
  const c = E.copyEvidence(`${d}/big.log`, `${d}/out/big.log`, { maxBytes: 1000 });
  assert.ok(c.cut);
  const txt = fs.readFileSync(`${d}/out/big.log`, "utf8").split("\n");
  assert.match(txt[0], /cut by pt collect/);
  assert.match(txt[1], /^line \d+$/); // starts on a whole line
});

test("deleteExact removes only va-<run>-<inst>-<label>.png of that exact name", () => {
  const d = tmp();
  fs.writeFileSync(`${d}/va-r-W-a.png`, "x");
  fs.writeFileSync(`${d}/va-r-W-b.png`, "x");
  fs.writeFileSync(`${d}/user.png`, "x");
  assert.equal(E.deleteExact(`${d}/va-r-W-a.png`, "va-r-W-b"), false); // a different name
  assert.equal(E.deleteExact(`${d}/user.png`, "user"), false); // not our prefix
  assert.equal(E.deleteExact(`${d}/va-r-W-a.png`, "va-r-W-a"), true);
  assert.deepEqual(fs.readdirSync(d).sort(), ["user.png", "va-r-W-b.png"]);
});

test("shotName is unique per run, instance and label and file-name safe", () => {
  assert.equal(E.shotName("L-1", "W", "lobby"), "va-L-1-W-lobby");
  assert.equal(E.shotName("L-1", "C", "a b/c"), "va-L-1-C-a_b_c");
  assert.notEqual(E.shotName("L-1", "W", "x"), E.shotName("L-1", "C", "x"));
});

/** A pretend game: reads automation.<pid>.txt, answers `log <nonce>` and writes the files `mt.grab`/`docshot` would. */
function fakeGame(cfg, inst, pid, { onGrab } = {}) {
  const dd = G.dataDir(cfg, inst);
  const file = G.automationFile(cfg, inst, pid), log = G.melangeLog(cfg, inst);
  fs.writeFileSync(log, "");
  let done = 0;
  const t = setInterval(() => {
    let lines; try { lines = fs.readFileSync(file, "utf8").split(/\r?\n/).filter(Boolean); } catch { return; }
    for (; done < lines.length; done++) {
      const l = lines[done];
      let m;
      if ((m = /^mt\.grab (\S+)/.exec(l))) { fs.mkdirSync(`${dd}/m1t`, { recursive: true }); fs.writeFileSync(`${dd}/m1t/${m[1]}.png`, onGrab ? onGrab(inst, m[1]) : P.encode(P.blank(8, 8, [10, 20, 30]))); }
      else if ((m = /^docshot (\S+)/.exec(l))) { fs.mkdirSync(`${dd}/docshot`, { recursive: true }); fs.writeFileSync(`${dd}/docshot/${m[1]}.png`, P.encode(P.blank(8, 8, [200, 0, 0]))); }
      else if ((m = /^log (\S+)/.exec(l))) fs.appendFileSync(log, `2026-11-26 00:00:00.000 [auto] [1] INFO  [auto] LOG ${m[1]}\n`);
    }
  }, 30);
  return () => clearInterval(t);
}

test("grab: distinct images per instance, originals deleted by exact name, unrelated files kept", async () => {
  const cfg = mkcfg();
  const infoW = { pid: process.pid }, infoC = { pid: process.pid };
  const color = { W: [200, 30, 30], C: [30, 30, 200] };
  const stopW = fakeGame(cfg, "W", process.pid, { onGrab: (i) => P.encode(P.blank(16, 9, color[i])) });
  const stopC = fakeGame(cfg, "C", process.pid, { onGrab: (i) => P.encode(P.blank(16, 9, color[i])) });
  try {
    fs.mkdirSync(`${G.dataDir(cfg, "W")}/m1t`, { recursive: true });
    fs.writeFileSync(`${G.dataDir(cfg, "W")}/m1t/va-keepme.png`, "mine"); // another agent's shot with our prefix but another name
    const runId = "L-test";
    const [a, b] = await Promise.all([
      E.grab(cfg, { inst: "W", info: infoW, runId, label: "lobby" }),
      E.grab(cfg, { inst: "C", info: infoC, runId, label: "lobby" }),
    ]);
    assert.ok(a.ok && b.ok, JSON.stringify([a, b]));
    assert.notEqual(a.name, b.name);
    assert.deepEqual([a.width, a.height], [16, 9]);
    const ia = P.decode(fs.readFileSync(a.file)), ib = P.decode(fs.readFileSync(b.file));
    assert.deepEqual(P.pixel(ia, 3, 3).slice(0, 3), color.W);
    assert.deepEqual(P.pixel(ib, 3, 3).slice(0, 3), color.C);
    assert.ok(a.file.includes("/shots/va-L-test-W-lobby.png"));
    assert.equal(fs.existsSync(`${G.dataDir(cfg, "W")}/m1t/va-L-test-W-lobby.png`), false, "original removed");
    assert.equal(fs.readFileSync(`${G.dataDir(cfg, "W")}/m1t/va-keepme.png`, "utf8"), "mine", "another file stays");
    const d = await E.grab(cfg, { inst: "W", info: infoW, runId, label: "doc", via: "docshot" });
    assert.ok(d.ok && d.via === "docshot");
    assert.deepEqual(fs.readdirSync(`${G.dataDir(cfg, "W")}/docshot`), []);
    const bad = await E.grab(cfg, { inst: "W", info: infoW, runId, label: "x", via: "nope" });
    assert.equal(bad.ok, false);
  } finally { stopW(); stopC(); }
});

test("videoArgs targets the hwnd with Windows Graphics Capture, x264 crf 23, a fixed length", () => {
  const a = E.videoArgs({ hwnd: "28184002", seconds: 10, out: "C:\\x\\v.mp4" });
  const s = a.join(" ");
  assert.match(s, /gfxcapture=hwnd=28184002:capture_cursor=0:max_framerate=30/);
  assert.match(s, /-t 10/);
  assert.match(s, /-c:v libx264/);
  assert.match(s, /-crf 23/);
  assert.equal(a[a.length - 1], "C:/x/v.mp4");
  assert.match(E.videoArgs({ hwnd: 1, seconds: 3, out: "o.mp4", width: 1280 }).join(" "), /scale=1280:-2/);
});

test("waitLog resolves on a line written after the call and times out, and notices a dead game", async () => {
  const cfg = mkcfg();
  const log = G.melangeLog(cfg, "W");
  fs.writeFileSync(log, "old line HOLD START\n");
  const p = E.waitLog(cfg, "W", /HOLD START/, { timeoutSec: 5, alive: () => true });
  setTimeout(() => fs.appendFileSync(log, "x\nnew line HOLD START now\n"), 150);
  const r = await p;
  assert.equal(r.matched, true);
  assert.match(r.line, /new line/); // the old line before the call does not count
  const t = await E.waitLog(cfg, "W", /never/, { timeoutSec: 0.3, alive: () => true });
  assert.equal(t.matched, false);
  const dead = await E.waitLog(cfg, "W", /never/, { timeoutSec: 5, alive: () => false });
  assert.match(dead.error, /game exited/);
});

test("schema validator covers type, required, enum, pattern, items and additionalProperties", () => {
  const s = { type: "object", required: ["a"], additionalProperties: false, properties: { a: { type: "string", pattern: "^x" }, b: { type: ["integer", "null"] }, c: { type: "array", items: { enum: [1, 2] } } } };
  assert.deepEqual(validate({ a: "xy", b: null, c: [1, 2] }, s), []);
  assert.ok(validate({ b: 1 }, s).some((e) => /missing "a"/.test(e)));
  assert.ok(validate({ a: "yy" }, s).some((e) => /does not match/.test(e)));
  assert.ok(validate({ a: "x", z: 1 }, s).some((e) => /unexpected "z"/.test(e)));
  assert.ok(validate({ a: "x", c: [3] }, s).some((e) => /must be one of/.test(e)));
  assert.ok(validate({ a: "x", b: 1.5 }, s).some((e) => /expected integer/.test(e)));
});

function mkLease(cfg, id = "L-test") {
  const lease = { id, insts: ["W", "C"], pool: "P3", basePort: 47900, agent: "va-12", purpose: "unit", acquired: "2026-11-26T10:00:00.000Z", ports: { W: { oasis: 18815, basePort: 47900 }, C: { oasis: 18813, basePort: 47800 } } };
  for (const i of lease.insts) {
    const d = `${cfg.testenv}/${i}`;
    fs.mkdirSync(`${d}/Mods/sandtide`, { recursive: true });
    fs.writeFileSync(`${d}/melange.asi`, `asi-${i}`);
    fs.writeFileSync(`${d}/Mods/sandtide/spice.json`, JSON.stringify({ id: "sandtide", version: "1.0.0" }));
    fs.writeFileSync(`${d}/Mods/sandtide/main.lua`, "return 1");
    fs.writeFileSync(`${d}/Mods/thumper-state.json`, JSON.stringify({ version: 1, enabled: { sandtide: true } }));
    fs.writeFileSync(`${d}/Melange.ini`, `[Oasis]\nPort=${cfg.instances[i].oasis}\nKey=hunter2hunter2\n`);
  }
  return lease;
}

test("manifest: build sha, plugin hashes, redacted ini, git heads; validates against its schema", () => {
  const cfg = mkcfg();
  const lease = mkLease(cfg);
  const { manifest, errors } = E.writeManifest(cfg, lease, { runId: "L-test", scenario: "unit", endReason: "released", endedAt: "2026-11-26T10:05:00.000Z" });
  assert.deepEqual(errors, []);
  const w = manifest.instances.W;
  assert.match(w.build.sha256, /^[0-9a-f]{64}$/);
  assert.notEqual(manifest.instances.W.build.sha256, manifest.instances.C.build.sha256);
  assert.deepEqual(w.plugins.map((p) => [p.id, p.version, p.enabled]), [["sandtide", "1.0.0", true]]);
  assert.match(w.plugins[0].hash, /^[0-9a-f]{64}$/);
  assert.equal(w.ini.Oasis.Key, "<redacted>");
  assert.equal(w.ini.Oasis.Port, "18815");
  assert.ok(!JSON.stringify(manifest).includes("hunter2"));
  assert.equal(manifest.endReason, "released");
  assert.ok(Object.keys(manifest.gitHeads).length >= 1);
  assert.ok(fs.existsSync(`${cfg.state}/runs/L-test/manifest.json`));
  // a broken manifest is caught
  const bad = { ...manifest, instances: { W: { ...w, build: { sha256: "xyz", version: null } } } };
  assert.ok(validate(bad, E.manifestSchema()).some((e) => /sha256/.test(e)));
});

test("verdict: checks merge by name, pass is all checks, shots/videos/audio are listed, schema holds", () => {
  const cfg = mkcfg();
  const run = `${cfg.state}/runs/R1`;
  fs.mkdirSync(`${run}/shots`, { recursive: true }); fs.mkdirSync(`${run}/video`, { recursive: true });
  fs.writeFileSync(`${run}/shots/va-R1-W-a.png`, "x"); fs.writeFileSync(`${run}/video/W-clip.mp4`, "x"); fs.writeFileSync(`${run}/video/W-snd.wav`, "x");
  let r = E.writeVerdict(cfg, "R1", { scenario: "unit", checks: [{ name: "one", pass: true }, { name: "two", pass: false, detail: "bad" }] });
  assert.deepEqual(r.errors, []);
  assert.equal(r.verdict.pass, false);
  r = E.writeVerdict(cfg, "R1", { checks: [{ name: "two", pass: true }] });
  assert.equal(r.verdict.pass, true);
  assert.equal(r.verdict.checks.length, 2);
  assert.deepEqual(r.verdict.shots, ["shots/va-R1-W-a.png"]);
  assert.deepEqual(r.verdict.videos, ["video/W-clip.mp4"]);
  assert.deepEqual(r.verdict.audio, ["video/W-snd.wav"]);
  r = E.writeVerdict(cfg, "R1", { saveTouched: true });
  assert.equal(r.verdict.pass, false, "a touched save fails the run");
  assert.equal(E.writeVerdict(cfg, "empty", { scenario: "e" }).verdict.pass, false, "no checks is not a pass");
  assert.deepEqual(E.parseCheck("lua works=pass:value 2"), { name: "lua works", pass: true, detail: "value 2" });
  assert.equal(E.parseCheck("x=fail").pass, false);
  assert.throws(() => E.parseCheck("nonsense"));
});

test("verdict of an ended lease names the guard that fired and carries the guardian's failures", () => {
  const cfg = mkcfg();
  fs.mkdirSync(`${cfg.state}/ended`, { recursive: true });
  const rec = { id: "L-g1", endReason: "guard-worms", killedAt: "2026-11-26T10:00:00.000Z", guardFired: { inst: "W", guard: "worms", team: 3, alive: [4, 4, 4, 1] } };
  fs.writeFileSync(`${cfg.state}/ended/L-g1.json`, JSON.stringify(rec));
  let r = E.writeVerdict(cfg, "L-g1", { scenario: "guards", checks: [{ name: "killed by the worms guard", pass: true }] });
  assert.deepEqual(r.errors, []);
  assert.equal(r.verdict.end.reason, "guard-worms");
  assert.equal(r.verdict.end.guard, "worms");
  assert.equal(r.verdict.end.guardFired.team, 3);
  assert.equal(r.verdict.pass, true);
  fs.writeFileSync(`${cfg.state}/ended/L-g2.json`, JSON.stringify({ ...rec, id: "L-g2", failed: true, saveTouched: true, failures: ["the real SaveGame.xom changed with no user game running (restored from backup)"] }));
  r = E.writeVerdict(cfg, "L-g2", { scenario: "guards", checks: [{ name: "x", pass: true }] });
  assert.deepEqual(r.errors, []);
  assert.equal(r.verdict.saveTouched, true);
  assert.equal(r.verdict.end.failed, true);
  assert.equal(r.verdict.pass, false, "a guardian failure fails the run");
});

test("collect copies logs with secrets masked and records the masks; auditRun flags a leftover secret", () => {
  const cfg = mkcfg();
  const lease = mkLease(cfg);
  fs.writeFileSync(G.melangeLog(cfg, "W"), "boot\n[oasis] url ws://127.0.0.1:18815/?k=ZZZZZZZZZZ\n[wormsign] peers diverged=0 compared=1500\n");
  fs.writeFileSync(G.melangeLog(cfg, "C"), "boot C\n");
  E.writeManifest(cfg, lease, { runId: "L-test", scenario: "unit", endReason: "released" });
  const r = E.collect(cfg, lease, "L-test");
  assert.ok(r.copied.includes("W/Melange.log") && r.copied.includes("C/Melange.log") && r.copied.includes("W/ini.after"));
  const w = fs.readFileSync(`${cfg.state}/runs/L-test/W/Melange.log`, "utf8");
  assert.ok(!w.includes("ZZZZZZZZZZ") && w.includes("?k=***"));
  assert.ok(r.redactions.some((x) => x.file === "W/Melange.log"));
  assert.match(fs.readFileSync(`${cfg.state}/runs/L-test/W/wormsign.peers.txt`, "utf8"), /diverged=0/);
  const m = JSON.parse(fs.readFileSync(`${cfg.state}/runs/L-test/manifest.json`, "utf8"));
  assert.ok(m.redactions.length >= 1);
  E.writeVerdict(cfg, "L-test", { scenario: "unit", checks: [{ name: "x", pass: true }] });
  assert.deepEqual(E.auditRun(cfg, "L-test"), []);
  fs.writeFileSync(`${cfg.state}/runs/L-test/W/leak.log`, "k=1 ws://h/?k=LEAKEDKEY123\n");
  assert.ok(E.auditRun(cfg, "L-test").some((p) => /secret pattern in W\/leak\.log/.test(p)));
});

test("procaudio: built from source on first use; bad usage is a clean JSON error, not a crash", { skip: process.platform !== "win32" }, () => {
  const cfg = mkcfg();
  const exe = E.ensureAudioTool(cfg);
  assert.ok(fs.existsSync(exe));
  const u = spawnSync(exe, [], { encoding: "utf8", windowsHide: true, timeout: 10000 });
  assert.equal(JSON.parse(u.stdout.trim()).ok, false);
});
