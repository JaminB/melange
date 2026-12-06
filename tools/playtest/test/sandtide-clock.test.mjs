// Unit tests of the sandtide-clock scenario's analysis (no game): the sim line parser, the own-turn and debit checks,
// and the water rise.
import test from "node:test";
import assert from "node:assert/strict";
import { sandtideLines, parseClock, clockChecks, waterRise } from "../scenarios/sandtide-clock.mjs";

const L = (tick, msg) => `20:00:00.000 [+   1.000] [1] INFO  [mod] sandtide @${tick}: sandtide: ${msg}`;
const LOG = [
  L(1, "turn start team=0 tick=1"), L(1, "clock team=0 ms=40000 running=1 tick=1"), L(1, "clock team=1 ms=40000 running=0 tick=1"),
  L(2400, "empty team=0 tick=2400"),
  L(2700, "turn end team=0 tick=2700"), L(2700, "clock team=0 ms=0 running=0 tick=2700"), L(2700, "clock team=1 ms=40000 running=0 tick=2700"),
  L(2700, "curse team=0 seq=1 slots=0,1,2 hold=635 status=ok tick=2700"),
  L(3335, "the turn hold ended after 635 ticks"),
  L(3335, "turn start team=1 tick=3335"), L(3335, "clock team=0 ms=0 running=0 tick=3335"), L(3335, "clock team=1 ms=40000 running=1 tick=3335"),
  L(4200, "turn end team=1 tick=4200"), L(4200, "clock team=0 ms=0 running=0 tick=4200"), L(4200, "clock team=1 ms=38500 running=0 tick=4200"),
  L(4300, "turn start team=0 tick=4300"), L(4300, "clock team=0 ms=0 running=1 tick=4300"), L(4300, "clock team=1 ms=38500 running=0 tick=4300"),
].join("\n");

const probe = [
  { scene: "match", tick: 100, phase: "intro", left: 45000 }, { scene: "match", tick: 600, phase: "play", left: 45000 },
  { scene: "match", tick: 2650, phase: "settle", left: 0 },
  { scene: "match", tick: 3400, phase: "intro", left: 0 }, { scene: "match", tick: 3800, phase: "play", left: 44000 },
  { scene: "match", tick: 3900, phase: "retreat", left: 43500 }, { scene: "match", tick: 4350, phase: "intro", left: 43500 },
];

test("parses turns, clocks, empties, curses and hold ends", () => {
  const S = parseClock(sandtideLines(LOG));
  assert.equal(S.turns.length, 3);
  assert.deepEqual(S.turns[0].startMs[0], { ms: 40000, running: 1, tick: 1 });
  assert.equal(S.turns[1].endMs[1].ms, 38500);
  assert.deepEqual(S.empties, [{ team: 0, tick: 2400 }]);
  assert.equal(S.curses[0].slots, "0,1,2");
  assert.equal(S.curses[0].tick, S.turns[0].end);
  assert.deepEqual(S.holds, [{ ticks: 635 }]);
});

test("own-turn check passes, debits match the probe's play time", () => {
  const S = parseClock(sandtideLines(LOG));
  const C = clockChecks(S.turns, probe, { turnTime: 45000, tol: 200 });
  assert.equal(C.own.ok, true, C.own.bad.join("; "));
  assert.equal(C.debit.rows[0].debit, 40000);
  assert.equal(C.debit.rows[0].expect, 40000); // capped by the clock at turn start
  assert.equal(C.debit.rows[1].played, 1500);
  assert.equal(C.debit.ok, true);
});

test("a clock that moves on another team's turn fails", () => {
  const bad = LOG.replace("clock team=0 ms=0 running=0 tick=4200", "clock team=0 ms=100 running=0 tick=4200");
  const C = clockChecks(parseClock(sandtideLines(bad)).turns, probe, {});
  assert.equal(C.own.ok, false);
});

test("water rise: above the starting level, or the sudden flag", () => {
  const W = waterRise([{ scene: "match", tick: 1, water: 20, round: 0 }, { scene: "match", tick: 9, water: 20, round: 150000 }, { scene: "match", tick: 12, water: 24, round: 150000 }], 150000);
  assert.equal(W.cross.tick, 9);
  assert.equal(W.rise.tick, 12);
});

test("a turn whose clock never ran played nothing (the game ended it at a 0 turn clock)", () => {
  const log = [L(1, "turn start team=0 tick=1"), L(1, "clock team=0 ms=40000 running=1 tick=1"), L(1, "clock team=1 ms=40000 running=0 tick=1"),
    L(1026, "turn end team=0 tick=1026"), L(1026, "clock team=0 ms=40000 running=0 tick=1026"), L(1026, "clock team=1 ms=40000 running=0 tick=1026")].join("\n");
  const pr = [{ scene: "match", tick: 10, phase: "play", left: 0 }, { scene: "match", tick: 400, phase: "play", left: 0 }, { scene: "match", tick: 900, phase: "settle", left: 0 }];
  const C = clockChecks(parseClock(sandtideLines(log)).turns, pr, {});
  assert.equal(C.debit.rows[0].played, 0);
  assert.equal(C.debit.ok, true);
});
