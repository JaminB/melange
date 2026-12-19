// "Call it": when the call locks, how it is scored from real health changes, and what goes on the shelf.
import assert from "node:assert/strict";
import { test } from "node:test";
import { CallIt, outcomeOf, POINTS, SETTLE_MS } from "../../src/app/callit";
import type { World } from "../../src/app/messages";
import { collect, emptyShelf, loadShelf, saveShelf } from "../../src/juice/trophies";

// Team 0 is the player's, team 1 plays (worm 4 is its active worm), team 2 is a third team.
const world = (hp: Record<number, number> = {}, active = 4): World => ({
  teams: [{ id: 0, name: "Us", colour: 0, yours: true }, { id: 1, name: "Them", colour: 1, yours: false }, { id: 2, name: "Third", colour: 2, yours: false }],
  worms: Object.entries({ 0: 100, 1: 100, 4: 100, 5: 100, 8: 100, ...hp }).filter(([, h]) => h > 0)
    .map(([id, h]) => ({ id: +id, team: +id < 4 ? 0 : +id < 8 ? 1 : 2, name: `W${id}`, x: 0, y: 0, z: 0, hp: h, active: +id === active })),
  water: null, wind: null,
});

function game() {
  const c = new CallIt();
  let now = 1000;
  const view: any = { link: "ready", status: { game: "match" }, world: world(), things: [], booms: [], turn: null };
  const out: any[] = [];
  const step = (patch: any = {}, ms = 100) => {
    now += ms;
    Object.assign(view, patch);
    out.push(...c.feed(view, now));
  };
  const turn = (n: number, phase = "waiting", extra: any = {}) =>
    step({ turn: { turn: `1:${n}`, phase, yours: n % 2 === 1, msLeft: 60_000, at: now }, ...extra });
  const tick = (ms: number) => { now += ms; out.push(...c.tick(now)); };
  return { c, step, turn, tick, view, out };
}
const shot = { id: 1, kind: "shot", x: 0, y: 0, z: 0 };

test("outcomes: any other team hurt is a hit, only the shooter's own team hurt is an own goal, nothing is a miss", () => {
  assert.equal(outcomeOf(0, 0), "miss");
  assert.equal(outcomeOf(30, 0), "own");
  assert.equal(outcomeOf(30, 5), "hit");
  assert.equal(outcomeOf(0, 5), "hit");
});

test("a call can be made on another team's turn, and not on the player's own", () => {
  const g = game();
  g.turn(1, "ordering");
  assert.equal(g.c.state.turn, null);
  assert.equal(g.c.choose("hit"), false);
  g.turn(2);
  assert.equal(g.c.state.turn, "1:2");
  assert.equal(g.c.choose("hit"), true);
  assert.equal(g.c.choose("miss"), true);   // can be changed until the shot
  assert.equal(g.c.state.call, "miss");
  assert.equal(g.c.choose("nonsense" as any), false);
});

test("the call locks when the first shell appears, and then cannot change", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("hit");
  assert.equal(g.c.state.locked, false);
  g.step({ things: [shot] });
  assert.equal(g.c.state.locked, true);
  assert.equal(g.c.choose("miss"), false);
  assert.equal(g.c.state.call, "hit");
});

test("no call before the lock means none is scored; a late first call is refused", () => {
  const g = game();
  g.turn(2, "acting");
  g.step({ things: [shot] });
  assert.equal(g.c.choose("hit"), false);
  g.step({ things: [] });
  g.turn(3, "ordering");
  g.tick(SETTLE_MS + 1);
  assert.equal(g.out.length, 0);
});

test("a boom, or damage, locks it too, even when the shell was never seen", () => {
  const g = game();
  g.turn(2, "acting");
  g.step({ booms: [{ n: 1, x: 0, z: 0, r: 2, at: 0 }] });
  assert.equal(g.c.state.locked, true);
  const h = game();
  h.turn(2, "acting");
  h.step({ world: world({ 0: 80 }) });
  assert.equal(h.c.state.locked, true);
  // A boom left over from the turn before is not this turn's shot.
  const k = game();
  k.step({ booms: [{ n: 5, x: 0, z: 0, r: 2, at: 0 }] });
  k.turn(2, "acting");
  assert.equal(k.c.state.locked, false);
});

test("a right call: scored from health changes after the turn has settled", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("hit");
  g.step({ things: [shot] });
  g.step({ things: [], world: world({ 0: 70 }) });
  g.turn(3, "ordering");
  assert.equal(g.out.length, 0);   // not yet: late health still belongs to the turn before
  g.tick(SETTLE_MS + 1);
  assert.deepEqual(g.out.map((e) => [e.call, e.outcome, e.right, e.points]), [["hit", "hit", true, POINTS.hit]]);
  assert.equal(g.c.state.last?.right, true);
});

test("health that arrives just after the turn moved on still counts for that turn", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("miss");
  g.step({ things: [shot] });
  g.turn(3, "ordering", { things: [] });
  g.step({ world: world({ 0: 40 }) }, 200);   // one of the player's own worms
  g.tick(SETTLE_MS + 1);
  assert.deepEqual(g.out.map((e) => [e.outcome, e.right]), [["hit", false]]);
});

test("a miss and an own goal", () => {
  const miss = game();
  miss.turn(2, "acting");
  miss.c.choose("miss");
  miss.step({ things: [shot] });
  miss.turn(3, "ordering");
  miss.tick(SETTLE_MS + 1);
  assert.deepEqual(miss.out.map((e) => [e.outcome, e.right, e.points]), [["miss", true, 1]]);
  const own = game();
  own.turn(2, "acting");
  own.c.choose("own");
  own.step({ things: [shot] });
  own.step({ world: world({ 5: 60 }) });   // the shooter's own team (worm 5 is on team 1)
  own.turn(3, "ordering");
  own.tick(SETTLE_MS + 1);
  assert.deepEqual(own.out.map((e) => [e.outcome, e.right, e.points]), [["own", true, 3]]);
});

test("an own goal needs the shooter's team: a third team's loss is a hit", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("hit");
  g.step({ things: [shot] });
  g.step({ world: world({ 8: 0 }) });   // a worm of team 2 is gone
  g.turn(3, "ordering");
  g.tick(SETTLE_MS + 1);
  assert.deepEqual(g.out.map((e) => [e.outcome, e.right]), [["hit", true]]);
});

test("damage with nobody known to be playing is not scored", () => {
  const g = game();
  g.step({ world: world({}, 0) });   // only the player's own worm is marked
  g.turn(2, "acting");
  g.c.choose("hit");
  g.step({ things: [shot] });
  g.step({ world: world({ 5: 60 }, 0) });
  g.turn(3, "ordering");
  g.tick(SETTLE_MS + 1);
  assert.equal(g.out.length, 0);
});

test("the game leaving the match forgets a call that never locked", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("hit");
  g.step({ status: { game: "menu" } });
  g.tick(SETTLE_MS + 1);
  assert.equal(g.out.length, 0);
  assert.equal(g.c.state.turn, null);
});

test("the last call of a match is scored when the game leaves it", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("hit");
  g.step({ things: [shot] });
  g.step({ world: world({ 0: 60 }, 4) });
  g.step({ status: { game: "menu" } });
  assert.deepEqual(g.out.map((e) => [e.turn, e.outcome, e.right]), [["1:2", "hit", true]]);
  assert.equal(g.c.state.last, null, "and nothing of it is shown once the match has gone");
  g.tick(SETTLE_MS + 1);
  assert.equal(g.out.length, 1, "once");
});

test("a call still settling when the match ends is scored, not dropped", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("miss");
  g.step({ things: [shot] });
  g.step({ things: [] });
  g.turn(3, "ordering");
  g.step({ status: { game: "menu" } });
  assert.deepEqual(g.out.map((e) => [e.turn, e.outcome, e.right]), [["1:2", "miss", true]]);
});

test("a new match forgets the old one's call, and its last score", () => {
  const g = game();
  g.turn(2, "acting");
  g.c.choose("hit");
  g.step({ things: [shot] });
  g.step({ world: world({ 0: 60 }, 4) });
  g.turn(3, "ordering");
  g.tick(SETTLE_MS + 1);
  assert.equal(g.c.state.last?.turn, "1:2");
  g.step({ turn: { turn: "2:1", phase: "waiting", yours: false, msLeft: 60_000, at: 0 }, things: [], world: world() });
  assert.equal(g.c.state.last, null);
  assert.equal(g.out.length, 1);
});

test("the shelf: points, runs, and the trophies for a right call", () => {
  let shelf = emptyShelf();
  const ev = (right: boolean, outcome = "hit") => ({ type: "call" as const, turn: "1:2", call: "hit" as const, outcome: outcome as any, right, points: right ? 1 : 0 });
  let got = collect(shelf, ev(true));
  shelf = got.shelf;
  assert.deepEqual(got.fresh.map((t) => t.id), ["call-first"]);
  shelf = collect(shelf, ev(true)).shelf;
  got = collect(shelf, ev(true));
  assert.deepEqual(got.fresh.map((t) => t.id), ["call-3"]);
  shelf = collect(got.shelf, ev(false)).shelf;
  assert.deepEqual([shelf.callTotal, shelf.callRight, shelf.callPoints, shelf.callStreak, shelf.callBest], [4, 3, 3, 0, 3]);
  assert.deepEqual(collect(shelf, { ...ev(true, "own"), call: "own", points: 3 }).fresh.map((t) => t.id), ["call-own"]);
  // Kept on the phone, and an old shelf without these fields still loads.
  const kept = new Map<string, string>();
  saveShelf({ setItem: (k, v) => void kept.set(k, v) }, shelf);
  assert.equal(loadShelf({ getItem: (k) => kept.get(k) ?? null }).callPoints, 3);
  assert.equal(loadShelf({ getItem: () => JSON.stringify({ turns: 2 }) }).callTotal, 0);
});
