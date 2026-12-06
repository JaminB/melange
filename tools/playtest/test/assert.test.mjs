// pt desync (lib/assert.mjs) on recorded logs: a good LocalNet pair (the va-08 sim turn-end run, 7 turns, kit lines) and a real desync
// (a 0.3.3 girder run: DESYNC at tick 6191, worms). Logs are filtered to the lines the check reads.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { loadConfig } from "../lib/config.mjs";
import * as A from "../lib/assert.mjs";

const FIX = path.join(path.dirname(fileURLToPath(import.meta.url)), "fixtures", "desync");
const rd = (n) => fs.readFileSync(path.join(FIX, n), "utf8");
const peerA = A.parsePeers(rd("good-A.Melange.log")), peerB = A.parsePeers(rd("good-B.Melange.log"));
const good = () => [
  { name: "A", melange: rd("good-A.Melange.log"), peers: peerA, jsonl: [], bundles: [] },
  { name: "B", melange: rd("good-B.Melange.log"), peers: peerB, jsonl: [], bundles: [] },
];
const names = (v) => v.checks.filter((c) => !c.pass).map((c) => c.name);

test("parsePeers reads the wormsign.peers rows", () => {
  assert.deepEqual(peerA.map((r) => [r.peer, r.state, r.mods, r.compared, r.diverged]), [["JoinB", "exchanging", 1, 7387, 0]]);
  assert.equal(peerB[0].peer, "HostA");
  const r = A.parsePeers("[wormsign]   X: diverged mods=2 compared=10 lastCommon=9 theirs=11 lag=1 diverged=9 apart=3 | mod digest differs");
  assert.equal(r[0].diverged, 9); assert.match(r[0].note, /digest/);
  assert.deepEqual(A.lastPeersBlock("a\n[wormsign] peers: exchange=1\n[wormsign]   Q: exchanging mods=1 compared=5 lastCommon=5 theirs=6 lag=0 diverged=0 apart=0\n").map((x) => x.compared), [5]);
});

test("a known-good LocalNet pair (7 turns, kit lines) is PASS", () => {
  const [a, b] = good();
  const v = A.evaluate(a, b, { minTurns: 3 });
  assert.equal(v.verdict, "PASS", JSON.stringify(v.checks.filter((c) => !c.pass)));
  assert.deepEqual(names(v), []);
  assert.match(v.checks.find((c) => c.name === "turnEnds").detail, /921,1841,2993,4145,5065,6217,7137/);
  assert.match(v.checks.find((c) => c.name === "lines:va-kit").detail, /lines identical/);
});

// The Grave Spade LocalNet run (2026-11-18, Melange 0.16.0, A host + B join, kindjal + the gsb-testkit picking the spade and
// the bat per turn): 6 turns started on both, 5 net turn ends at the same t, 20 identical testkit lines, no abort or DESYNC.
// That run never asked `wormsign.peers`, so its peers check rests on the detector's hash exchange (requirePeers off).
const gs = () => ["A", "B"].map((n) => ({ name: n, melange: rd(`gravespade-${n}.Melange.log`), peers: [], jsonl: [], bundles: [] }));
const GS_LINES = ["gsb-testkit @", "kindjal @"];

test("the Grave Spade LocalNet run (recorded, 6 turns) is PASS", () => {
  const [a, b] = gs();
  const v = A.evaluate(a, b, { minTurns: 3, lines: GS_LINES, requirePeers: false });
  assert.equal(v.verdict, "PASS", JSON.stringify(v.checks.filter((c) => !c.pass)));
  assert.match(v.checks.find((c) => c.name === "turnEnds").detail, /57420,119490,176920,238990,301050\] from net\/net$/);
  assert.match(v.checks.find((c) => c.name === "turnsStarted").detail, /A 6, B 6/);
  assert.match(v.checks.find((c) => c.name === "lines:gsb-testkit @").detail, /^20 lines identical/);
  assert.match(v.checks.find((c) => c.name === "contentHash").detail, /31c944c16880f2de.*31c944c16880f2de/);
  // a live check always wants the verb's rows
  assert.deepEqual(names(A.evaluate(a, b, { minTurns: 3, lines: GS_LINES })), ["peers A", "peers B"]);
});

test("the Grave Spade run turned into a desync is FAIL", () => {
  let [a, b] = gs();
  // B's spade pick lands a tick later and B logs the detector's DESYNC
  b.melange = b.melange.replace("@3620: gsbkit: after259 tick 3620", "@3621: gsbkit: after259 tick 3621")
    + "20:07:44.000 [+ 180.000] [38696] WARN  [wormsign] DESYNC at tick 3622 (worms) with HostA, match 1\n";
  let v = A.evaluate(a, b, { minTurns: 3, lines: GS_LINES, requirePeers: false });
  assert.equal(v.verdict, "FAIL");
  for (const n of ["noDesync", "lines:gsb-testkit @"]) assert.ok(names(v).includes(n), n);
  assert.match(v.checks.find((c) => c.name === "lines:gsb-testkit @").detail, /tick 3620.*tick 3621/);
  [a, b] = gs();
  b.melange = b.melange.replace("turn end at t=176920", "turn end at t=176930");
  v = A.evaluate(a, b, { minTurns: 3, lines: GS_LINES, requirePeers: false });
  assert.deepEqual(names(v), ["turnEnds"]);
  // without the hash exchange in the log, a recorded run cannot pass the peers check
  [a, b] = gs();
  a.melange = a.melange.split("\n").filter((l) => !/exchanging hashes/.test(l)).join("\n");
  assert.ok(names(A.evaluate(a, b, { lines: GS_LINES, requirePeers: false })).includes("peers A"));
});

// The va-13 live runs on P1 (2026-11-26, 0.17.0): a va-kit match checked by `pt desync --turns 3` after 4 turns (PASS), and a
// pair whose B va-kit held an extra file, deployed with --exempt va-kit (no match came up; the check FAILs and names va-kit).
const live = (kind, n, extra = {}) => { const melange = rd(`live-${kind}-${n}.Melange.log`); return { name: n, melange, peers: A.lastPeersBlock(melange), jsonl: [], bundles: [], ...extra }; };

test("the live P1 va-kit match (4 turns, peers from the verb) is PASS", () => {
  const v = A.evaluate(live("pass", "A"), live("pass", "B"), { minTurns: 3 });
  assert.equal(v.verdict, "PASS", JSON.stringify(v.checks.filter((c) => !c.pass)));
  assert.match(v.checks.find((c) => c.name === "peers A").detail, /JoinB: exchanging mods=1 compared=4463 diverged=0/);
  assert.match(v.checks.find((c) => c.name === "turnEnds").detail, /A \[1153,2073,3225,4145\] B \[1153,2073,3225,4145\] from kit\/kit/);
});

test("the live pair with an extra file in B's va-kit is FAIL and names va-kit", () => {
  const v = A.evaluate(live("modsdiffer", "A", { peersFrom: "verb" }), live("modsdiffer", "B", { peersFrom: "verb" }),
    { minTurns: 3, modDiffs: ["va-kit: A 8e9147706d vs B d8d7790613"] });
  assert.equal(v.verdict, "FAIL");
  for (const n of ["mods", "peers A", "peers B", "turnsStarted"]) assert.ok(names(v).includes(n), n);
  assert.deepEqual(v.mods, ["va-kit: A 8e9147706d vs B d8d7790613"]);
  assert.match(v.checks.find((c) => c.name === "peers A").detail, /no peer rows: no online match/);
  assert.doesNotMatch(v.checks.find((c) => c.name === "turnEnds").detail, /in flight/);
});

test("a known desync (DESYNC at tick 6191, worms) is FAIL and names the tick and the component", () => {
  const bad = (n) => ({ name: n, melange: rd(`bad-${n}.Melange.log`), jsonl: n === "A" ? rd("bad-A.events.jsonl").split("\n").filter(Boolean).map((l) => JSON.parse(l)) : [], bundles: n === "A" ? ["desync-20261005-012707-p3444-m1-t6191.zip"] : [],
    peers: A.parsePeers(`[wormsign]   X: diverged mods=1 compared=6191 lastCommon=6190 theirs=6200 lag=-9 diverged=6191 apart=12`) });
  const v = A.evaluate(bad("A"), bad("B"), { minTicks: 1500 });
  assert.equal(v.verdict, "FAIL");
  for (const n of ["noDesync", "noBundle", "peers A"]) assert.ok(names(v).includes(n), n);
  assert.match(v.checks.find((c) => c.name === "noDesync").detail, /tick 6191.*worms/);
});

test("every abort line fails the pair", () => {
  for (const line of ["INFO  [net] time-sync check: our t=5 is past the queued validation for t=4 (sov 1, queued 1) -> abort", "ERR NETWORK TIMES NOT IN SYNC", "WARN AbortGame called", "ENG MissingTurnEndVal x", "ENG InvalidValTimestamp y"]) {
    const [a, b] = good();
    b.melange += `\n04:30:00.000 [+ 1.000] [1] ${line}\n`;
    const v = A.evaluate(a, b, {});
    assert.ok(names(v).includes("noAbort"), line);
  }
});

test("different Turn.Ended ticks, different kit lines and a short run fail; one turn in flight does not", () => {
  let [a, b] = good();
  b.melange = b.melange.replace("Turn.Ended at 2993 turn 3", "Turn.Ended at 2994 turn 3");
  let v = A.evaluate(a, b, {});
  assert.ok(names(v).includes("turnEnds")); assert.ok(names(v).includes("lines:va-kit"));
  [a, b] = good();
  b.melange = b.melange.split("\n").filter((l) => !/Turn\.Ended at 7137|turn end at t=142720|turn 8|@7637|@7647|@7653/.test(l)).join("\n");
  v = A.evaluate(a, b, {});
  assert.equal(v.verdict, "PASS"); assert.match(v.checks.find((c) => c.name === "turnEnds").detail, /in flight/);
  [a, b] = good();
  v = A.evaluate(a, b, { minTurns: 12 });
  assert.ok(names(v).includes("turnsStarted"));
  [a, b] = good();
  b.melange = b.melange.split("\n").filter((l) => !/\[net\] turn started/.test(l)).join("\n");
  assert.ok(names(A.evaluate(a, b, {})).includes("turnsStarted"));
});

test("a scenario's own line set must match on both peers and may not be empty", () => {
  const [a, b] = good();
  let v = A.evaluate(a, b, { lines: ["kit: pick turn"] });
  assert.equal(v.verdict, "PASS");
  assert.equal(A.evaluate(a, b, { lines: ["no such feature line"] }).verdict, "FAIL");
  b.melange = b.melange.replace("pick turn 2 weapon 1", "pick turn 2 weapon 9");
  assert.ok(names(A.evaluate(a, b, { lines: ["kit: pick turn"] })).includes("lines:kit: pick turn"));
});

test("no wormsign.peers rows, too few compared ticks and a differing mods count fail", () => {
  let [a, b] = good();
  a.peers = [];
  assert.ok(names(A.evaluate(a, b, {})).includes("peers A"));
  [a, b] = good();
  assert.ok(names(A.evaluate(a, b, { minTicks: 99999 })).includes("peers A"));
  [a, b] = good();
  b.peers = [{ ...b.peers[0], mods: 2 }];
  assert.ok(names(A.evaluate(a, b, {})).includes("modsCompared"));
});

test("a differing content hash and Mods folders fail and name the mods", () => {
  const [a, b] = good();
  b.melange = b.melange.replace(/content ed21e3cd322aaa47/g, "content 0000000000000001");
  assert.ok(names(A.evaluate(a, b, {})).includes("contentHash"));
  const [c, d] = good();
  const v = A.evaluate(c, d, { modDiffs: ["va-kit: A 1234567890 vs B off"] });
  assert.equal(v.verdict, "FAIL");
  assert.match(v.checks.find((x) => x.name === "mods").detail, /va-kit/);
  assert.deepEqual(v.mods, ["va-kit: A 1234567890 vs B off"]);
});

test("modDiffsOf: an extra file in one instance's plugin is named; exempt plugins are skipped", () => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "pt-assert-")).replace(/\\/g, "/");
  const raw = { testenv: `${root}/te`, state: `${root}/te/.va`, documents: `${root}/docs`, instances: { A: { name: "HostA", pool: "P1", oasis: 8811, pos: [0, 0] }, B: { name: "JoinB", pool: "P1", oasis: 8812, pos: [0, 0] } }, exemptPlugins: ["quiet"] };
  fs.writeFileSync(`${root}/c.json`, JSON.stringify(raw));
  const cfg = loadConfig({ PT_CONFIG: `${root}/c.json` });
  for (const i of ["A", "B"]) for (const id of ["va-kit", "quiet"]) {
    const d = `${root}/te/${i}/Mods/${id}`;
    fs.mkdirSync(`${d}/sim`, { recursive: true });
    fs.writeFileSync(`${d}/spice.json`, JSON.stringify({ id }));
    fs.writeFileSync(`${d}/sim/main.lua`, "x");
    fs.writeFileSync(`${root}/te/${i}/Mods/thumper-state.json`, JSON.stringify({ version: 1, enabled: { "va-kit": true, quiet: true } }));
  }
  assert.deepEqual(A.modDiffsOf(cfg, "A", "B"), []);
  fs.writeFileSync(`${root}/te/B/Mods/va-kit/sim/extra.lua`, "y");
  fs.writeFileSync(`${root}/te/B/Mods/quiet/sim/extra.lua`, "y");
  const d = A.modDiffsOf(cfg, "A", "B");
  assert.equal(d.length, 1); assert.match(d[0], /^va-kit: A \w{10} vs B \w{10}$/);
  fs.rmSync(root, { recursive: true, force: true });
});

test("featureLines strips the prefix when the thread id is padded ('[ 9492]')", () => {
  const a = "15:37:27.031 [+  96.203] [ 9492] INFO  [mod] sandtide @1: sandtide: turn start team=1 tick=1";
  const b = "15:37:31.505 [+  99.004] [48120] INFO  [mod] sandtide @1: sandtide: turn start team=1 tick=1";
  const re = /\[mod\] sandtide @\d+: sandtide: turn start/;
  assert.deepEqual(A.featureLines(a, re), A.featureLines(b, re));
  assert.equal(A.featureLines(a, re)[0], "[mod] sandtide @1: sandtide: turn start team=1 tick=1");
});

test("kit lines: a thread id with leading spaces is stripped, and an attract demo's earlier kit start is ignored", () => {
  const line = (t, tid, m) => `${t} [+ 1.000] [${tid}] INFO  [mod] va-kit @${m}`;
  const demo = line("02:59:17.097", "65520", "0: kit: plan x") + "\n" + line("02:59:19.943", "65520", "144: kit: hotseat turn 1 at 144");
  const match = (tid) => line("03:02:01.213", tid, "0: kit: plan x") + "\n" + line("03:02:13.130", tid, "501: kit: hotseat turn 1 at 501");
  assert.equal(A.msgOf(line("03:02:02.643", "  864", "0: kit: plan x")), "[mod] va-kit @0: kit: plan x");
  const a = { name: "C", melange: demo + "\n" + match("65520"), peers: [{ peer: "JoinD", state: "ok", mods: 1, compared: 5000, diverged: 0 }], jsonl: [], bundles: [] };
  const b = { name: "D", melange: match("  864"), peers: [{ peer: "HostC", state: "ok", mods: 1, compared: 5000, diverged: 0 }], jsonl: [], bundles: [] };
  const v = A.evaluate(a, b, { minTurns: 0 });
  const k = v.checks.find((c) => c.name === "lines:va-kit");
  assert.equal(k.pass, true, k.detail);
});
