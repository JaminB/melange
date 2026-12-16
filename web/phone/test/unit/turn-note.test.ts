// What is kept of a turn (its step, map or video) is for that turn only: keys repeat after a restart of the game.
import { test } from "node:test";
import assert from "node:assert/strict";
import { forgetNotes, note, noted } from "../../src/app/turnNote";

const kept = new Map<string, string>();
Object.assign(globalThis, { sessionStorage: {
  getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v), removeItem: (k: string) => void kept.delete(k),
} });

test("kept for its own turn, gone with the match, and never older than a turn can be", () => {
  note("melange.step", "1:0", "brain", 1000);
  note("melange-view", "1:0", "map", 1000);
  assert.equal(noted("melange.step", "1:0", 60_000), "brain");
  assert.equal(noted("melange-view", "1:0", 60_000), "map");
  assert.equal(noted("melange.step", "1:1", 60_000), null);
  assert.equal(noted("melange.step", undefined, 60_000), null);
  assert.equal(noted("melange.step", "1:0", 1000 + 10 * 60_000), null, "a game restarted while the phone was away");
  forgetNotes();
  assert.equal(noted("melange.step", "1:0", 60_000), null);
  assert.equal(noted("melange-view", "1:0", 60_000), null);
  kept.set("melange.step", "{");
  assert.equal(noted("melange.step", "1:0"), null);
});
