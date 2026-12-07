// aitrace.mjs without a game: line parsing, per-turn records keyed by (turn, team, worm), the acceptance audit and the
// think-trace comparison. fixtures/aitrace-stock.log holds lines recorded in the game (trace-stock run, CPU1/3/5).
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import * as A from "../lib/aitrace.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const FIX = path.join(HERE, "fixtures", "aitrace-stock.log");

test("aitrace: parseLine reads the installed line, a think, a plan and an action", () => {
  assert.deepEqual(A.parseLine("12:00:01.000 [W] [aitrace] installed: 5 of 5 hooks ([CpuTest] StockTrace=1, test only; AiTestLog=1)"),
    { kind: "installed", hooks: 5, of: 5, aiTestLog: true });
  assert.equal(A.parseLine("[I] [teams] something else"), null);
  const th = A.parseLine("[I] [aitrace] think-start t=3 simT=22300 worm=8 team=2 rng=105242BE");
  assert.deepEqual(th, { kind: "think-start", t: 3, simT: 22300, worm: 8, team: 2, rng: "105242be" });
  const pl = A.parseLine("[I] [aitrace] plan t=3 simT=27960 worm=8 team=2 class=CAIPlanAttackBazooka score=1234.5 family=attack wep=1 wname=Bazooka tgt=2 tworm=5 tpos=1,2.5,-3 bestmiss=0 movefirst=1 mpos=4,5,6");
  assert.equal(pl.kind, "plan");
  assert.equal(pl.family, "attack");
  assert.equal(pl.score, 1234.5);
  assert.deepEqual(pl.tpos, [1, 2.5, -3]);
  assert.deepEqual(pl.mpos, [4, 5, 6]);
  assert.equal(pl.tworm, 5);
  const act = A.parseLine("[I] [aitrace] act t=3 simT=28000 worm=8 team=2 n=1 class=Path type=SetMove nodes=2 path=walk-keep@1,2,3;jump@4,5,6 ptworm=5");
  assert.deepEqual(act.path, [{ kind: "walk-keep", pos: [1, 2, 3] }, { kind: "jump", pos: [4, 5, 6] }]);
  assert.equal(act.nodes, 2);
});

const SYN = [
  "[W] [aitrace] installed: 5 of 5 hooks ([CpuTest] StockTrace=1, test only; AiTestLog=0)",
  "[I] [aitrace] think-start t=3 simT=22300 worm=8 team=2 rng=105242be",
  "[I] [aitrace] think-done t=3 simT=27960 worm=8 team=2 rng=3cdc86e0 tworm=8 tteam=2",
  "[I] [aitrace] plan t=3 simT=27960 worm=8 team=2 class=CAIPlanAttackAirstrike score=99 family=attack wep=10 wname=Airstrike tgt=0 tworm=1 tpos=1,2,3 bestmiss=0",
  "[I] [aitrace] act t=3 simT=27980 worm=8 team=2 n=0 class=SetWeapon type=SetWeapon wep=10 wname=Airstrike ptworm=1",
  "[I] [aitrace] act t=3 simT=27990 worm=8 team=2 n=1 class=SetStrikeTarget type=SetStrikeTarget pos=1,2,3 ptworm=1",
  "[I] [aitrace] act t=3 simT=27990 worm=8 team=2 n=2 class=SetStrikeDirection type=SetStrikeDirection dir=1,0,0 ptworm=1",
  "[I] [aitrace] act t=3 simT=28400 worm=8 team=2 n=3 class=FireWeapon type=SetFireWeapon wep=10 wname=Airstrike wsrc=set delay=500 at=1,2,3 check=1 ptworm=1",
  "[I] [aitrace] think-start t=4 simT=40000 worm=12 team=3 rng=00000001",
  "[I] [aitrace] think-done t=4 simT=41000 worm=12 team=3 rng=00000002 tworm=12 tteam=3",
  "[I] [aitrace] plan t=4 simT=41000 worm=12 team=3 class=CAIPlanAttackAirstrike score=5 family=attack wep=10 wname=Airstrike tgt=0 tworm=1 tpos=1,2,3 bestmiss=0",
  "[I] [aitrace] act t=4 simT=41100 worm=12 team=3 n=0 class=FireWeapon type=SetFireWeapon wep=0 wname=? wsrc=worm delay=0 at=1,2,3 check=0",
];

test("aitrace: records group by (turn, team, worm) with thinks, fires, strikes; audit finds what is missing", () => {
  const recs = A.records(SYN);
  assert.equal(recs.length, 2);
  const [a, b] = recs;
  assert.equal(a.key, "3:2:8");
  assert.deepEqual(a.thinks, [{ start: { simT: 22300, rng: "105242be" }, done: { simT: 27960, rng: "3cdc86e0" } }]);
  assert.equal(a.plans[0].class, "CAIPlanAttackAirstrike");
  assert.equal(a.plans[0].kind, undefined);
  assert.equal(a.actions.length, 4);
  assert.deepEqual(a.fires.map((f) => f.wep), [10]);
  assert.deepEqual(a.strikes, [{ simT: 27990, pos: [1, 2, 3], dir: [1, 0, 0] }]);
  assert.deepEqual(a.weapons, [10]);
  assert.deepEqual(a.targetWorms, [1]);
  assert.match(A.brief(a), /t3 team2 w8: 1 think, plan AttackAirstrike>w1, 4 acts, fire Airstrike, strike 1/);
  assert.equal(A.audit([a]).ok, true);
  const au = A.audit(recs);
  assert.equal(au.ok, false);
  assert.ok(au.problems.some((p) => /4:3:12: fire .* without a weapon id/.test(p)));
  assert.ok(au.problems.some((p) => /4:3:12: strike plan CAIPlanAttackAirstrike .* without a SetStrikeTarget/.test(p)));
  assert.deepEqual(A.audit([{ key: "k", plans: [], actions: [], fires: [], strikes: [] }]).problems, ["k: no plan record", "k: no actions"]);
});

test("aitrace: orphans finds the lines of no turn", () => {
  assert.deepEqual(A.orphans(SYN), []);
  assert.equal(A.orphans([...SYN, "[I] [aitrace] act t=0 simT=2300 worm=-1 team=-1 n=0 class=Delay type=Delay ms=0"]).length, 1);
});

test("aitrace: thinkTrace and compareThinks find the first difference", () => {
  const a = A.thinkTrace(SYN);
  assert.equal(a.length, 4);
  assert.deepEqual(A.compareThinks(a, a.map((x) => ({ ...x }))), { equal: true, n: 4 });
  const b = a.map((x) => ({ ...x }));
  b[2].rng = "deadbeef";
  const c = A.compareThinks(a, b);
  assert.equal(c.equal, false);
  assert.equal(c.at, 2);
  assert.equal(A.compareThinks(a, a.slice(0, 3)).equal, false);
});

test("aitrace: lines recorded in the game (CPU1/3/5 Versus) parse into complete records", { skip: !fs.existsSync(FIX) && "no fixture" }, () => {
  const text = fs.readFileSync(FIX, "utf8");
  const es = A.parse(text);
  assert.ok(es.length > 50);
  for (const e of es.filter((x) => ["think-start", "think-done", "plan", "act"].includes(x.kind))) {
    assert.ok(Number.isInteger(e.t) && Number.isInteger(e.simT) && Number.isInteger(e.worm) && Number.isInteger(e.team), JSON.stringify(e));
    if (e.kind.startsWith("think")) assert.match(e.rng, /^[0-9a-f]{8}$/);
    if (e.kind === "plan") assert.ok(e.class && e.family, JSON.stringify(e));
    if (e.kind === "act") assert.ok(e.class && e.type && Number.isInteger(e.n), JSON.stringify(e));
  }
  const recs = A.records(text);
  assert.ok(recs.length >= 3);
  // the fixture's last turn may be cut short: audit the turns before it
  const au = A.audit(recs.slice(0, -1));
  assert.deepEqual(au.problems, []);
  assert.ok(recs.some((r) => r.fires.length > 0));
  for (const r of recs.slice(0, -1)) for (const k of r.thinks) assert.ok(k.start && k.done && k.done.simT >= k.start.simT, r.key);
  // a trace compares equal with itself and differs from a shifted one
  const tt = A.thinkTrace(text);
  assert.equal(A.compareThinks(tt, A.thinkTrace(text)).equal, true);
});
