// The party screen without the page: what a card stands for with more or fewer people, the cards that are dealt, whose wish is
// which, who is shown at the door and in what order, and who can make room.
import assert from "node:assert/strict";
import { test } from "node:test";
import type { Knock, LocalOptions, Seat } from "../../src/app/messages";
import { dotsOf, fitCard, freshHand } from "../../src/ui/Deal";
import { atDoor, type DoorList, NAMELESS_MS, roomFrom } from "../../src/ui/Players";

const options: LocalOptions = {
  ready: true, code: "", wormsMax: 8, wormsTotal: 16, left: [],
  modes: [{ id: "std", title: "Standard", blurb: "" }, { id: "rush", title: "Crate rush", blurb: "" }],
  maps: ["a", "b", "c", "d", "e", "f"].map((id) => ({ id, title: id.toUpperCase(), mod: false })),
};
const seat = (n: number, patch: Partial<Seat> = {}): Seat => ({ seat: n, name: `N${n}`, label: `N${n}`, online: true, playing: false, ready: false, wish: -1, ...patch });
const knock = (n: number, name = `K${n}`): Knock => ({ seat: n, name, label: name, online: true });

test("a card fits whoever is there, and is itself again when they leave", () => {
  const card = { map: "a", mode: "rush", worms: 8, opponents: 0, skill: 3 };
  assert.deepEqual(fitCard(card, options, 0), { map: "a", mode: "rush", worms: 8, opponents: 1, skill: 3 }, "nobody plays against nobody");
  assert.deepEqual(fitCard(card, options, 1), { map: "a", mode: "rush", worms: 8, opponents: 0, skill: 3 });
  assert.equal(fitCard(card, options, 3).worms, 4, "sixteen worms at the most");
  assert.equal(fitCard({ ...card, opponents: 3 }, options, 2).opponents, 1, "four teams at the most");
  assert.deepEqual(fitCard({ ...card, map: "gone", mode: "gone" }, options, 1), { map: "", mode: "", worms: 8, opponents: 0, skill: 3 });
  assert.equal(card.opponents, 0);
});

test("cards: other ones each time, the strength stays, one surprise while nothing is known", () => {
  let last = freshHand(options, 0, null);
  for (let i = 0; i < 40; i++) {
    const next = freshHand(options, i % 4, { ...last, cards: last.cards.map((c) => ({ ...c, skill: 3 })) });
    assert.equal(next.cards.length, 3);
    assert.equal(next.n, last.n + 1);
    assert.ok(next.cards.every((c) => c.skill === 3));
    assert.ok(next.cards.every((c) => !c.map || !last.cards.some((l) => l.map === c.map)), "no map of the cards before");
    for (const c of next.cards) for (const people of [0, 1, 2, 3]) {
      const p = fitCard(c, options, people);
      assert.ok((people + 1 + p.opponents) * p.worms <= 16 && people + 1 + p.opponents >= 2 && people + 1 + p.opponents <= 4);
    }
    last = next;
  }
  const none = freshHand(null, 0, null);
  assert.deepEqual([none.cards.length, none.known, none.cards[0]!.map, none.cards[0]!.mode], [1, false, "", ""]);
});

test("wishes are dots by the place at the table", () => {
  assert.deepEqual(dotsOf([seat(4, { wish: 1 }), seat(9), seat(2, { wish: 1 })], 3), [[], [1, 3], []]);
});

test("at the door: named ones at once, others after a while, and never one above another that was there", () => {
  const door: DoorList = { first: new Map(), rows: [] };
  const seats = (knocks: Knock[], now: number) => { const d = atDoor(door, knocks, now); return [d.show.map((k) => k.seat), d.wait]; };
  assert.deepEqual(seats([knock(1, "")], 0), [[], NAMELESS_MS]);
  assert.deepEqual(seats([knock(1, ""), knock(2)], 5000), [[2], NAMELESS_MS - 5000]);
  assert.deepEqual(seats([knock(1, "Ann"), knock(2)], 6000), [[2, 1], 0], "the first to come was shown second");
  const places = () => door.rows.map((r) => (r.gone ? `${r.name} gone` : r.name));
  assert.deepEqual(seats([knock(1, "Ann"), knock(3, "")], 7000), [[1], NAMELESS_MS]);
  assert.deepEqual(places(), ["K2 gone", "Ann"], "nobody moves up");
  assert.deepEqual(seats([knock(1, "Anna"), knock(3, "")], 8000), [[1], NAMELESS_MS - 1000]);
  assert.deepEqual(places(), ["K2 gone", "Anna"], "a new name, the same place");
  assert.deepEqual(seats([knock(1, "Anna"), knock(3, "")], 7000 + NAMELESS_MS), [[3, 1], 0], "who comes takes the free place");
  assert.deepEqual(seats([knock(3, "")], 40_000), [[3], 0]);
  assert.deepEqual(places(), [""], "an empty place at the end is none");
  assert.deepEqual(seats([], 60_000), [[], 0]);
  assert.equal(door.first.size, 0);
});

test("room is made by somebody who is away and not playing, and only when there is none", () => {
  const s = (list: Seat[]) => roomFrom({ can: true, max: 3, list, code: null, doors: true, party: null })?.seat;
  const off = { online: false };
  assert.equal(s([seat(1), seat(2, off)]), undefined, "a seat is free");
  assert.equal(s([seat(1), seat(2), seat(3)]), undefined);
  assert.equal(s([seat(1), seat(2, { ...off, playing: true }), seat(3, off)]), 3);
});
