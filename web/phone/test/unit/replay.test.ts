// Replay and "while you were away": the frames kept (and their memory cap), the timeline, and the words for what changed.
import assert from "node:assert/strict";
import { test } from "node:test";
import type { Boom, World } from "../../src/app/messages";
import { awayPhrases, awayText, BETWEEN_MS, GAP_MS, KEEP_TURNS, MAX_FRAMES, ReplayBuffer, seenOf, timeline } from "../../src/app/replay";

const world = (hp: Record<number, number> = {}, x = 0): World => ({
  teams: [{ id: 0, name: "Fremen", colour: 0, yours: true }, { id: 1, name: "Harkonnen", colour: 1, yours: false }],
  worms: Object.entries({ 0: 100, 1: 100, 4: 100, 5: 100, ...hp }).filter(([, h]) => h > 0)
    .map(([id, h]) => ({ id: +id, team: +id < 4 ? 0 : 1, name: `W${id}`, x: +id === 4 ? x : +id, y: 0, z: 0, hp: h, active: false })),
  water: null, wind: null,
});
const view = (turn: string, w: World, extra: any = {}): any => ({ link: "ready", turn: { turn, phase: "acting", yours: false, msLeft: 0, at: 0 }, world: w, things: [], booms: [], ...extra });
const boom = (n: number): Boom => ({ n, x: 1, z: 1, r: 2, at: 0 });

test("a frame is kept only when something changed, and quiet stretches are squeezed", () => {
  const b = new ReplayBuffer();
  b.record(view("1:1", world()), 1000, true, "Harkonnen");
  b.record(view("1:1", world()), 1100, true);            // the same: nothing new
  b.record(view("1:1", world({}, 3)), 20_000, true);      // a worm moved after a long quiet spell
  b.record(view("1:1", world({ 0: 60 }, 3)), 20_200, true);
  const [t] = b.turns();
  assert.equal(t!.label, "Harkonnen");
  assert.deepEqual(t!.frames.map((f) => f.t), [0, GAP_MS, GAP_MS + 200]);
});

test("booms ride on the frame they came with, and one boom is never kept twice", () => {
  const b = new ReplayBuffer();
  b.record(view("1:1", world()), 0, true);
  b.record(view("1:1", world({ 4: 50 }), { booms: [boom(1)] }), 100, true);
  b.record(view("1:1", world({ 4: 20 }), { booms: [boom(1)] }), 200, true);
  const frames = b.turns()[0]!.frames;
  assert.deepEqual(frames.map((f) => f.booms.length), [0, 1, 0]);
});

test("only the last turns are kept, and a new match starts clean", () => {
  const b = new ReplayBuffer();
  for (let n = 1; n <= KEEP_TURNS + 2; n++) {
    b.record(view(`1:${n}`, world()), n * 1000, true);
    b.record(view(`1:${n}`, world({ 4: 90 - n })), n * 1000 + 50, true);
  }
  assert.deepEqual(b.turns().map((t) => t.turn), ["1:3", "1:4", "1:5", "1:6"]);
  b.record(view("2:1", world()), 99_000, true);
  assert.equal(b.turns().length, 0);
});

test("memory cap: a very long turn is thinned, never grown past the limit, and keeps its first, last and booms", () => {
  const b = new ReplayBuffer();
  for (let i = 0; i < MAX_FRAMES * 5; i++) b.record(view("1:1", world({}, i * 0.1), i === 7 ? { booms: [boom(1)] } : {}), i * 50, true);
  assert.ok(b.size() <= MAX_FRAMES, String(b.size()));
  const frames = b.turns()[0]!.frames;
  assert.equal(frames[0]!.t, 0);
  assert.ok(frames.some((f) => f.booms.length === 1), "the boom survived the thinning");
  assert.ok(frames.every((f, i) => i === 0 || f.t >= frames[i - 1]!.t), "still in order");
});

test("nothing is recorded while the app is hidden or out of touch", () => {
  const b = new ReplayBuffer();
  b.record(view("1:1", world()), 0, true);
  b.record(view("1:1", world({ 4: 10 })), 100, false);
  b.record(view("1:1", world({ 4: 10 }), { link: "waiting" }), 200, true);
  assert.equal(b.turns().length, 0);   // one frame is not a replay
  assert.equal(b.size(), 1);
});

test("the timeline walks the turns in order and ends", () => {
  const b = new ReplayBuffer();
  for (const n of [1, 2]) {
    b.record(view(`1:${n}`, world()), n * 1000, true, `T${n}`);
    b.record(view(`1:${n}`, world({ 4: 70 })), n * 1000 + 300, true);
  }
  const line = timeline(b.turns());
  assert.equal(line.total, 2 * (300 + BETWEEN_MS));
  assert.deepEqual([line.at(0)!.turn, line.at(0)!.frame.t], [0, 0]);
  assert.deepEqual([line.at(299)!.turn, line.at(299)!.frame.t], [0, 0]);
  assert.deepEqual([line.at(300)!.turn, line.at(300)!.frame.t], [0, 300]);
  assert.equal(line.at(300 + BETWEEN_MS + 10)!.turn, 1);
  assert.equal(line.at(line.total), null);
});

test("away: lost health and fallen worms, in words; nothing changed says nothing", () => {
  const before = seenOf(world());
  assert.deepEqual(awayPhrases(before, world()), []);
  assert.equal(awayText([]), null);
  const phrases = awayPhrases(before, world({ 4: 0, 5: 60, 0: 70 }));
  assert.deepEqual(phrases, ["You lost 30", "Harkonnen lost 140", "Harkonnen's W4 is out"]);
  assert.equal(awayText(phrases), "While you were away: You lost 30, Harkonnen lost 140, Harkonnen's W4 is out.");
  assert.deepEqual(awayPhrases(before, world({ 0: 0 })), ["You lost 100", "Your W0 is out"]);
});

test("away: another match, or healing all over, is not reported", () => {
  const hurt = seenOf(world({ 0: 10, 1: 10, 4: 10, 5: 10 }));
  assert.deepEqual(awayPhrases(hurt, world()), []);
  const other = world();
  other.teams[1]!.name = "Someone else";
  assert.deepEqual(awayPhrases(seenOf(world()), other), []);
});
