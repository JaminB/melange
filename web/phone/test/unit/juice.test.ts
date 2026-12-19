// The celebration's logic: what counts as having happened, what is said about it and what goes on the shelf.
import assert from "node:assert/strict";
import { test } from "node:test";
import type { World } from "../../src/app/messages";
import { pickupText, stopsText } from "../../src/app/text";
import { DONE_MS, type Happening, SETTLE_MS, Tracker } from "../../src/juice/events";
import { awardFor, comboName, LINES, say, streakName } from "../../src/juice/lines";
import { collect, emptyShelf, loadShelf, saveShelf } from "../../src/juice/trophies";

const HP = { 0: 100, 1: 75, 4: 100, 5: 45 };
const world = (hp: Record<number, number> = {}): World => ({
  teams: [{ id: 0, name: "Us", colour: 0, yours: true }, { id: 1, name: "Them", colour: 1, yours: false }],
  worms: Object.entries({ ...HP, ...hp }).filter(([, h]) => h > 0)
    .map(([id, h]) => ({ id: +id, team: +id < 4 ? 0 : 1, name: `W${id}`, x: 0, y: 0, z: 0, hp: h, active: true })),
  water: null, wind: null,
});

function match() {
  const tracker = new Tracker();
  let now = 1000;
  const view: any = {
    link: "ready", status: { game: "match" }, world: world(), turn: null, options: null, puzzle: null, graded: null,
    result: null, order: null, answer: null,
  };
  const all: Happening[] = [];
  const step = (patch = {}, ms = 100) => {
    now += ms;
    Object.assign(view, patch);
    const out = tracker.feed(view, now);
    all.push(...out);
    return out;
  };
  const turn = (n: number, phase = n % 2 ? "ordering" : "waiting", ms = 100) =>
    step({ turn: { turn: `1:${n}`, phase, yours: n % 2 === 1, msLeft: 60_000, at: now }, options: n % 2 ? { turn: `1:${n}`, worm: 0 } : view.options, result: n % 2 ? null : view.result }, ms);
  const tick = (ms: number) => {
    now += ms;
    const out = tracker.tick(now);
    all.push(...out);
    return out;
  };
  return { step, turn, tick, view, all };
}
const of = (list: Happening[], type: string) => list.filter((e) => e.type === type) as any[];
const result = (n: number, level = 4, extra = {}) => ({ turn: `1:${n}`, level, arrived: true, fired: true, weapon: "b", reason: "ok", move: false, stops: [], crates: 0, health: 0, gained: [], ...extra });

test("damage comes from hp changes: hits, a combo, a kill and self-damage", () => {
  const m = match();
  assert.equal(of(m.turn(1), "turnStart").length, 1);
  m.turn(1, "acting");
  assert.deepEqual(of(m.step({ world: world({ 4: 70 }) }), "damage").map((e) => [e.who, e.amount, e.dead]), [["enemy", 30, false]]);
  const out = m.step({ world: world({ 4: 70, 5: 0, 0: 90, 1: 70 }) });
  assert.deepEqual(of(out, "damage").map((e) => [e.who, e.worm, e.amount, e.dead]),
    [["self", "0", 10, false], ["friend", "1", 5, false], ["enemy", "5", 45, true]]);
  assert.equal(of(out, "combo")[0].count, 2);
  // The same worms again are not news.
  assert.equal(m.step({ world: world({ 4: 70, 5: 0, 0: 90, 1: 70 }) }).length, 0);
  m.step({ result: result(1) });
  m.turn(2);
  const [s] = of(m.tick(SETTLE_MS + 1), "summary");
  assert.deepEqual([s.dealt, s.kills, s.victims, s.selfHurt, s.friendHurt, s.fired, s.hitStreak], [75, 1, 2, 10, 5, true, 1]);
});

test("another team's turn hurts us; hp that arrives just after the turn moves on still counts for the turn before", () => {
  const m = match();
  m.turn(1);
  m.turn(1, "acting");
  m.turn(2);
  assert.equal(of(m.step({ world: world({ 4: 60 }) }, 200), "damage")[0].who, "enemy");
  m.tick(SETTLE_MS);
  assert.equal(of(m.all, "summary")[0].dealt, 40);
  assert.equal(of(m.step({ world: world({ 4: 60, 1: 25 }) }, 3000), "damage")[0].who, "mine");
  assert.equal(of(m.step({ world: world({ 4: 50, 1: 25 }) }), "damage")[0].who, "other");
});

test("no damage is only said once the next turn has begun, and streaks end there", () => {
  const m = match();
  for (const [n, hp] of [[1, 90], [3, 80], [5, 80]]) {
    m.turn(n);
    m.turn(n, "acting");
    m.step({ world: world({ 4: hp }) });
    m.step({ result: result(n) });
    m.turn(n, "done");
    assert.equal(of(m.tick(3000), "summary").length, 0, "not while the turn is still the current one");
    m.turn(n + 1);
    m.tick(SETTLE_MS);
  }
  assert.deepEqual(of(m.all, "summary").map((s) => [s.dealt, s.hitStreak]), [[10, 1], [10, 2], [0, 0]]);
});

test("the last turn of a match, with no next one, is closed after a while", () => {
  const m = match();
  m.turn(1);
  m.turn(1, "acting");
  m.step({ result: result(1) });
  m.turn(1, "done");
  assert.equal(of(m.tick(DONE_MS), "summary").length, 1);
  assert.equal(of(m.tick(DONE_MS), "summary").length, 0);
});

test("below zero is revealed like any level, with its own lines and trombone", () => {
  const m = match();
  m.turn(1);
  const answer = { message: { turn: "1:1" }, ok: true };
  m.step({ graded: { turn: "1:1", level: 0 } });
  assert.deepEqual(of(m.step({ answer }), "reveal").map((e) => [e.level, e.streak]), [[0, 0]]);
  assert.ok(LINES.level0.length >= 6);
  assert.equal(collect(emptyShelf(), { type: "reveal", turn: "1:1", level: 0, streak: 0 }).fresh[0].id, "trombone");
});

test("a level is revealed only after this phone's answer, once", () => {
  const m = match();
  m.turn(1);
  assert.equal(of(m.step({ graded: null }), "reveal").length, 0);
  // A reload: the PC repeats the level, but this phone has no answer in hand.
  assert.equal(of(m.step({ graded: { turn: "1:1", level: 6 } }), "reveal").length, 0);
  const answer = { message: { turn: "1:1" }, ok: true };
  assert.deepEqual(of(m.step({ answer }), "reveal").map((e) => [e.level, e.streak]), [[6, 1]]);
  assert.equal(of(m.step({ result: result(1, 6) }), "reveal").length, 0);
});

test("no answer is revealed as level 1 only for a turn watched while it ran", () => {
  const m = match();
  const none = result(1, 1, { reason: "no_answer" });
  m.turn(1);
  m.turn(1, "acting");
  assert.equal(of(m.step({ result: none }), "reveal")[0].level, 1);
  const fresh = match();
  fresh.step({ turn: { turn: "1:1", phase: "done", yours: true } });
  assert.equal(of(fresh.step({ result: none }), "reveal").length, 0);
});

test("reconnects, menus and new matches invent nothing", () => {
  const m = match();
  m.turn(1);
  m.step({ link: "no-pc" });
  assert.equal(of(m.step({ link: "ready", world: world({ 4: 10 }) }), "damage").length, 0);
  m.step({ status: { game: "menu" }, world: null });
  assert.equal(of(m.step({ status: { game: "match" }, world: world({ 4: 0 }) }), "damage").length, 0);
  // A new match's worms arriving under the old turn: everyone healed at once.
  m.step({ world: world({ 0: 10, 1: 10, 5: 10 }) });
  assert.deepEqual(m.step({ world: world() }), []);
  // Every worm gone at once is a loading screen, not a massacre.
  assert.deepEqual(m.step({ world: { ...world(), worms: [] } }), []);
});

test("the last enemy gone is a win, said once", () => {
  const m = match();
  m.turn(1);
  m.turn(1, "acting");
  const out = m.step({ world: world({ 4: 0, 5: 0 }) });
  assert.deepEqual(of(out, "wipe").map((e) => e.won), [true]);
  assert.equal(of(out, "damage").filter((e) => e.dead).length, 2);
  assert.equal(of(m.step({ world: world({ 4: 0, 5: 0, 1: 70 }) }), "wipe").length, 0);
});

test("the player's turn is announced once, when the ordering starts", () => {
  const m = match();
  assert.equal(of(m.turn(1, "waiting"), "turnStart").length, 0);
  assert.equal(of(m.turn(1, "ordering"), "turnStart").length, 1);
  m.step({ link: "no-pc" });
  assert.equal(of(m.step({ link: "ready" }), "turnStart").length, 0);
});

test("lines never repeat twice running and fill in names", () => {
  for (const [category, all] of Object.entries(LINES)) {
    assert.ok(all.length >= 3, category);
    let before = "";
    for (let i = 0; i < 20; i++) {
      const line = say(category as never, { name: "Paul", n: 7 }, () => 0.5);
      assert.notEqual(line, before);
      assert.ok(!line.includes("{"), line);
      before = line;
    }
  }
  assert.equal(comboName(2), "DOUBLE BONK");
  assert.equal(streakName(1), "");
  assert.equal(streakName(3), "On a Roll");
});

const summary = (extra = {}) => ({ type: "summary", turn: "1:1", dealt: 0, kills: 0, victims: 0, selfHurt: 0, friendHurt: 0, fired: true, arrived: false, level: 3, hitStreak: 0, ...extra });

test("the turn's award fits what happened", () => {
  assert.equal(awardFor(summary() as never).id, "fresh-air");
  assert.equal(awardFor(summary({ level: 0 }) as never).id, "below-zero");
  assert.equal(awardFor(summary({ level: 0, selfHurt: 40, dealt: 0 }) as never).id, "below-zero", "a real self-destruct hurts only its own side");
  assert.equal(awardFor(summary({ selfHurt: 20, dealt: 5 }) as never).id, "own-goal");
  assert.equal(awardFor(summary({ dealt: 60, victims: 1 }) as never).id, "big-bang");
  assert.equal(awardFor(summary({ dealt: 5, victims: 1 }) as never).id, "tickle");
  assert.equal(awardFor(summary({ fired: false }) as never).id, "pacifist");
});

test("the shelf adds up, survives a restart and shrugs off rubbish", () => {
  let shelf = emptyShelf();
  const first = collect(shelf, summary({ dealt: 120, kills: 1, victims: 1, hitStreak: 3 }) as never);
  assert.deepEqual(first.fresh.map((t) => t.id).sort(), ["hundred", "streak3"]);
  shelf = first.shelf;
  assert.equal(collect(shelf, summary({ dealt: 120 }) as never).fresh.length, 0);
  assert.equal(collect(shelf, { type: "reveal", turn: "1:1", level: 6, streak: 1 }).fresh[0].id, "god");
  const kept = new Map<string, string>();
  const store = { getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v) };
  saveShelf(store, shelf);
  assert.deepEqual(loadShelf(store), shelf);
  assert.deepEqual(loadShelf({ getItem: () => "not json" }), emptyShelf());
  assert.deepEqual(loadShelf(undefined), emptyShelf());
});

test("a pickup is told once, in the words of what the player saw", () => {
  const m = match();
  m.turn(1);
  m.turn(1, "acting");
  const got = result(1, 4, { crates: 2, health: 25, gained: [{ name: "Dynamite", count: 1 }], stops: [true, false] });
  const [p] = of(m.step({ result: got }), "pickup");
  assert.equal(p.text, "Picked up 2 crates: Dynamite and +25 health.");
  assert.equal(of(m.step({ result: { ...got } }), "pickup").length, 0);
  assert.equal(pickupText({ crates: 1, health: 0, gained: [] }), "Picked up a crate.");
  assert.equal(pickupText({ crates: 0, health: 0, gained: [] }), "");
  assert.equal(stopsText([true, false, true]), "Your worm reached stop 1 and stop 3, but not stop 2.");
  assert.equal(stopsText([true]), "Your worm got where you sent it.");
  assert.equal(stopsText([false]), "");
});
