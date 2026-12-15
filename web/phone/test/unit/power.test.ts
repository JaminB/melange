// Starting and restarting the game (section 10) as the app sees it: the state, the command and its ack.
import { test } from "node:test";
import assert from "node:assert/strict";
import { Session } from "../../src/app/session";
import { memoryStore } from "../../src/app/store";
import * as T from "../../src/app/text";
import type { Transport, TransportEvents } from "../../src/app/transport";
import type { Bytes } from "../../src/proto/bytes";
// @ts-ignore: plain JavaScript test helpers
import { createHelper } from "../helper-core.mjs";
// @ts-ignore
import * as R from "../../../../tests/fixtures/phone/reference.mjs";

const tick = () => new Promise((r) => setTimeout(r, 5));
async function until(what: () => unknown, label: string) {
  for (let i = 0; i < 400; i++) {
    if (what()) return;
    await tick();
  }
  assert.fail(`timed out waiting for ${label}`);
}

test("the game's state, one command at a time, re-sent for a while and no longer", async () => {
  let events: TransportEvents | null = null;
  let late = 0;
  const helper = createHelper({ actMs: 5, send: (f: Buffer) => queueMicrotask(() => events?.frame(new Uint8Array(f) as Bytes)) });
  const transport = (): Transport => ({
    start: (e) => { events = e; queueMicrotask(() => e.up()); },
    send: (f) => queueMicrotask(() => helper.receive(f)),
    wake: () => {},
    stop: () => {},
  });
  const s = new Session({ store: memoryStore(), transport, app: "test", resendMs: 20, helloRetryMs: 50, now: () => Date.now() + late });
  await s.start(`https://app.example/#p=1&r=${R.b64(R.random(16))}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(R.random(16))}`);
  await until(() => s.view.link === "ready" && s.view.puzzle, "a synced session");
  const commands = () => helper.received.filter((m: { type: string }) => m.type === "game");
  assert.equal(s.view.game, null, "a PC that says nothing offers nothing");
  assert.equal(s.sendGame("start"), false);

  const game = { type: "game", state: "closed", rev: 41, canStart: true, canRestart: false, match: false, online: false };
  helper.push({ ...game, state: "exploded" });
  helper.push(game);
  await until(() => s.view.game?.rev === 41, "the state");
  assert.equal(s.sendGame("restart"), false, "only what the PC offers");
  assert.ok(s.sendGame("start"));
  assert.equal(s.sendGame("start"), false, "one at a time");
  await until(() => commands().length >= 3, "re-sends while unanswered");
  assert.equal(new Set(commands().map((c: { id: string }) => c.id)).size, 1);
  assert.equal(commands()[0].rev, 41);
  assert.equal("confirm" in commands()[0], false);
  late = 25_000;
  await until(() => s.view.power?.ok === false, "giving up");
  assert.equal(s.view.power!.text, T.NO_REPLY);
  const sent = commands().length;
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(commands().length, sent, "and it is not sent again");

  helper.push({ ...game, state: "running", rev: 42, canStart: false, canRestart: true, match: true, online: true });
  await until(() => s.view.game?.rev === 42, "running");
  assert.equal(s.view.power, null, "an unanswered command is old news once the game has moved on");
  assert.ok(s.sendGame("restart"));
  await until(() => commands().length > sent, "the restart");
  const restart = commands().at(-1);
  assert.equal(restart.confirm, true);
  helper.push({ type: "ack", re: restart.id, ok: false, code: "changed", message: "That has just changed. Look again." });
  await until(() => s.view.power?.ok === false, "the refusal");
  assert.equal(s.view.power!.text, "That has just changed. Look again.");
  assert.match(T.restartWarning(true), /abandoned.*other players/);

  // The question was put at rev 43; an online match started before "Yes": the answer is about rev 43.
  helper.push({ ...game, state: "running", rev: 43, canStart: false, canRestart: true, match: false, online: false });
  await until(() => s.view.game?.rev === 43, "at the menu");
  assert.equal(s.view.power?.text, "That has just changed. Look again.", "the change it was refused for does not hide the refusal");
  helper.push({ ...game, state: "running", rev: 44, canStart: false, canRestart: true, match: true, online: true });
  await until(() => s.view.game?.rev === 44, "in an online match");
  assert.equal(s.view.power, null, "a later change does");
  const before = commands().length;
  assert.ok(s.sendGame("restart", 43));
  await until(() => commands().length > before, "the restart");
  assert.equal(commands().at(-1).rev, 43, "the rev the player decided about");
  s.stop();
});
