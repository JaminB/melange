// The redesign's logic without the DOM: the plan's defaults and target list, map labels, the celebration queue, the
// match log between turns, level names and moves in words.
import assert from "node:assert/strict";
import * as M from "../../src/app/messages";
import { test } from "node:test";
import { moveWords } from "../../src/app/chess";
import { MatchLog } from "../../src/app/match";
import type { Options, World } from "../../src/app/messages";
import { barred, blastWords, declutter, defaultTarget, clearShot, defaultWeapon, fitBox, gradedFor, inBlast, offered, reachOf, ringLabels, shotWords, targetGroups, usable, walkLevel, walkRings } from "../../src/app/plan";
import { options as parseOptions, result as parseResult } from "../../src/app/messages";
import { answerClock, clampLevel, cpuName, hideText, levelMeaning, levelName, LEVELS, reasonText, switchedText } from "../../src/app/text";
import { Director, LINE_MAX_MS } from "../../src/juice/director";
import { burstPath } from "../../src/juice/Art";
import { LINES } from "../../src/juice/lines";
import { reach, teamShape } from "../../src/ui/MapToken";

const world = (): World => ({
  teams: [{ id: 0, name: "Fremen", colour: 0, yours: true }, { id: 1, name: "Harkonnen", colour: 1, yours: false }, { id: 2, name: "Sardaukar", colour: 2, yours: false }],
  worms: [
    { id: 0, team: 0, name: "Paul", x: 0, y: 0, z: 0, hp: 100, active: true },
    { id: 1, team: 0, name: "Chani", x: 5, y: 0, z: 0, hp: 80, active: false },
    { id: 4, team: 1, name: "Rabban", x: 40, y: 0, z: 0, hp: 100, active: false },
    { id: 5, team: 1, name: "Feyd", x: 20, y: 0, z: 0, hp: 45, active: false },
    { id: 6, team: 2, name: "Bashar", x: 100, y: 0, z: 0, hp: 60, active: false },
  ],
  water: null, wind: null,
});
const weapon = (id: string, targets: number[], ammo = -1, here: number[] | null = targets) => ({ id, name: id, ammo, targets, here });
const options = (weapons: ReturnType<typeof weapon>[]): Options => ({ turn: "1:1", worm: 0, ready: true, stops: 3, weapons } as unknown as Options);

test("the plan starts from a usable weapon and the nearest enemy, deterministically", () => {
  const w = world();
  const opts = options([weapon("holy", [4], 0), weapon("bazooka", [1, 4, 5, 6]), weapon("shotgun", [4], 2)]);
  assert.equal(usable(opts.weapons[0]!, w), false, "no ammo");
  assert.equal(usable(weapon("x", [9]), w), false, "nobody alive in reach");
  assert.equal(defaultWeapon(opts, null, w), "bazooka");
  assert.equal(defaultWeapon(opts, "shotgun", w), "shotgun", "the last one used, while it has ammo");
  assert.equal(defaultWeapon(opts, "holy", w), "bazooka");
  assert.equal(defaultTarget(opts.weapons[1]!, w, 0), 5, "Feyd is nearer than Rabban; Chani is ours");
  assert.equal(defaultTarget(weapon("b", [1]), w, 0), 1, "a worm of ours only when there is nobody else");
  assert.equal(defaultTarget(weapon("b", [4, 5]), w, null), 4, "no worm known: the id decides");
});

test("a shot from here is preferred, and the words say when the worm has to walk", () => {
  const w = world();
  const far = weapon("bazooka", [4, 5], -1, []), near = weapon("shotgun", [4, 5], 2, [4]);
  const opts = options([far, near]);
  assert.equal(defaultWeapon(opts, "bazooka", w), "shotgun", "the last one used, but not before one that can fire from here");
  assert.equal(defaultTarget(near, w, 0), 4, "Feyd is nearer, Rabban can be hit from here");
  assert.equal(defaultTarget(far, w, 0), 5, "no shot from here: the nearest");
  assert.equal(defaultWeapon(options([weapon("kWeaponBaseballBat", [4], 1, []), weapon("kWeaponBazooka", [4], -1, [])]), null, w), "kWeaponBazooka", "no shot from here: not the first of the list");
  assert.equal(clearShot(near, w, 5), false);
  assert.equal(clearShot(near, w, 4), true);
  assert.equal(clearShot(weapon("x", [4], -1, null), w, 4), null, "not searched yet");
  assert.match(shotWords(false, 0, true).text, /walk closer/);
  assert.match(shotWords(false, 0, false).text, /Nothing has a clear shot/);
  assert.equal(shotWords(false, 0, true).walk, true);
  assert.match(shotWords(false, 2, true).text, /after the walk/);
  assert.match(shotWords(null, 0, false).text, /Checking/);
  assert.match(shotWords(true, 0, true).text, /Clear shot/);
});

test("a PC that finds shots by itself: what each weapon can do decides the order, the marks and the words", () => {
  const w = world();
  const can = (id: string, here: number[], walk: [number, number][], none: number[]) =>
    ({ ...weapon(id, [4, 5], -1, here), walk: walk.map(([id, level]) => ({ id, level })), none });
  const axe = can("axe", [], [], [4, 5]), bat = can("bat", [], [[4, 3]], [5]), bazooka = can("bazooka", [4], [[5, 1]], []), sheep = can("sheep", [], [], [4]);
  const all = [axe, bat, bazooka, sheep];
  assert.deepEqual(all.map((x) => reachOf(x, w)), ["none", "walk", "clear", "look"]);
  assert.equal(reachOf(bat, w, 5), "none");
  assert.equal(walkLevel(bat, 4), 3);
  assert.deepEqual(offered(all, w).map((x) => x.id), ["bazooka", "bat", "sheep", "axe"], "clear shots first, then walks, then the rest");
  assert.equal(barred(axe, all, w, 0), "can't reach");
  assert.equal(barred(axe, all, w, 1), "", "from where the player sends it, it may");
  assert.equal(barred(axe, [axe, sheep], w, 0), "", "kept back only while another can");
  assert.equal(barred(sheep, all, w, 0), "", "still being looked at");
  assert.equal(defaultWeapon(options([axe, bat, sheep]), "axe", w), "bat", "not one that can hit nobody, though it was the last one used");
  assert.equal(defaultTarget(bat, w, 0), 4, "the one it can walk to, though another is nearer");
  const says = (how: Parameters<typeof shotWords>[3], stops = 0) => shotWords(false, stops, true, how).text;
  assert.match(says({ reach: "walk", level: 1 }), /^Walks closer first, then shoots/);
  assert.match(says({ reach: "walk", level: 4 }), /level 4 or better/);
  assert.match(says({ reach: "none", level: 1 }), /another weapon/);
  assert.match(says({ reach: "look", level: 1 }), /Looking for a spot/);
  assert.match(says({ reach: "look", level: 1, searched: true }), /^May not reach/, "the search is over and did not find out");
  assert.equal(barred(sheep, [bazooka, sheep], w, 0), "", "not known is never grey");
  for (const how of ["walk", "none", "look"] as const) for (const stops of [0, 2]) assert.doesNotMatch(says({ reach: how, level: 1 }, stops), /skip/, "it no longer skips");
  assert.match(shotWords(false, 2, true).text, /skips/, "an older PC still does");
});

test("what was used in place of what was asked for is said plainly", () => {
  const asked = { weapon: "Grave Spade", target: "Feyd" }, used = { weapon: "Bazooka", target: "Rabban" };
  assert.equal(switchedText("reach", asked, used, { weapon: true, target: false }), "The Grave Spade couldn't reach, so your worm used the Bazooka.");
  assert.equal(switchedText("reach", asked, used, { weapon: false, target: true }), "The Grave Spade couldn't reach Feyd, so your worm went for Rabban.");
  assert.equal(switchedText("reach", asked, used, { weapon: true, target: true }), "The Grave Spade couldn't reach Feyd, so your worm used the Bazooka on Rabban.");
  assert.equal(switchedText("own", asked, used, { weapon: true, target: false }), "The Grave Spade would have hit your own team, so your worm used the Bazooka.");
  assert.equal(switchedText("gone", asked, used, { weapon: false, target: true }), "Feyd was already gone, so your worm went for Rabban.");
  assert.equal(switchedText("gone", { weapon: "Grave Spade", target: "" }, { weapon: "Bazooka", target: "" }, { weapon: true, target: false }), "The Grave Spade was used up, so your worm used the Bazooka.");
  assert.equal(switchedText("reach", { weapon: "", target: "" }, { weapon: "", target: "" }, { weapon: false, target: true }), "Your weapon couldn't reach your target, so your worm went for another worm.");
});

test("the options and the result carry it, and an older PC's still read", () => {
  const o = parseOptions({ turn: "1:1", worm: 0, ready: true, finds: true, weapons: [{ id: "a", name: "A", ammo: 1, targets: [4, 5], here: [], walk: [4], walkLevel: [3], none: [5] }, { id: "b", targets: [4] }] })!;
  assert.deepEqual(o.weapons[0]!.walk, [{ id: 4, level: 3 }]);
  assert.deepEqual(o.weapons[0]!.none, [5]);
  assert.equal(o.weapons[1]!.walk, undefined);
  assert.equal(o.searched, false);
  assert.equal(parseOptions({ turn: "1:1", worm: 0, finds: true, searched: true, weapons: [] })!.searched, true);
  assert.equal(parseOptions({ turn: "1:1", worm: 0, weapons: [] })!.finds, false);
  const r = parseResult({ turn: "1:1", fired: true, weapon: "b", target: 5, closer: true, asked: { weapon: "a", target: 4 }, why: "reach", reason: "fallback_shot" })!;
  assert.deepEqual([r.target, r.closer, r.asked, r.why], [5, true, { weapon: "a", target: 4 }, "reach"]);
  const old = parseResult({ turn: "1:1", fired: true, weapon: "b", reason: "ok" })!;
  assert.deepEqual([old.target, old.closer, old.asked, old.hid], [null, false, null, null]);
  assert.deepEqual([true, false, "yes"].map((hid) => parseResult({ turn: "1:1", hid })!.hid), [true, false, null]);
  assert.equal(parseOptions({ turn: "1:1", worm: 0, hide: true, weapons: [] })!.hide, true);
  assert.equal(parseOptions({ turn: "1:1", worm: 0, weapons: [] })!.hide, undefined);
  assert.equal(hideText(null, true), "", "an older PC, or no hiding place: nothing is said");
  assert.equal(hideText(true, true), "Then it hid where you said.");
  assert.match(hideText(false, true), /as far as it could/);
  assert.equal(hideText(false, false), "It did not get to hide.");
});

test("a ring's label keeps off the worm's name tag and the other labels, and is left out where it cannot", () => {
  const at = { x: 0, z: 0 }, font = 2, view: [number, number, number, number] = [-100, -100, 200, 200];
  const rings = [{ level: 1, r: 4 }, { level: 3, r: 30 }, { level: 6, r: 60 }];
  const hit = (a: { x: number; y: number; w: number; h: number }, b: { x: number; y: number; w: number; h: number }) =>
    a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
  const box = (l: { level: number; x: number; y: number }) => { const w = `Lv ${l.level}`.length * font * 0.56; return { x: l.x - w / 2, y: l.y - font / 2, w, h: font }; };
  // Nothing in the way: each straight above its ring, as before.
  const free = ringLabels(at, rings, font, [], view);
  assert.deepEqual(free.map((l) => [l.level, Math.round(l.x)]), [[1, 0], [3, 0], [6, 0]]);
  assert.ok(free.every((l) => l.y < 0));
  // The worm's name sits just above it, where the small ring's label would go: that label moves, and touches neither.
  const name = { x: -10, y: -9, w: 20, h: 3 };
  const moved = ringLabels(at, rings, font, [name], view);
  assert.equal(moved.length, 3);
  for (const l of moved) assert.equal(hit(box(l), name), false, `Lv ${l.level}`);
  assert.notEqual(Math.round(moved[0]!.x), 0, "Lv 1 is off to a side");
  for (let i = 0; i < moved.length; i++) for (let j = i + 1; j < moved.length; j++) assert.equal(hit(box(moved[i]!), box(moved[j]!)), false);
  // Boxed in all round: left out rather than drawn over a name.
  assert.deepEqual(ringLabels(at, [{ level: 1, r: 4 }], font, [{ x: -20, y: -20, w: 40, h: 40 }], view), []);
  // Never off the map: a ring wider than the map has no label.
  assert.deepEqual(ringLabels(at, [{ level: 6, r: 150 }], font, [], view), []);
});

test("the map's rings: each level's walk from a PC that says, and who else a single blast could catch, ours marked", () => {
  const o = parseOptions({ turn: "1:1", worm: 0, ready: true, reach: [250, 400, 550, 700, 850, 1000],
    weapons: [{ id: "g", name: "Grenade", ammo: 2, targets: [4, 5], blast: 60 }, { id: "u", name: "Uzi", ammo: 1, targets: [4], blast: -1 }, { id: "s", targets: [4] }] })!;
  assert.deepEqual(o.reach, [250, 400, 550, 700, 850, 1000]);
  assert.deepEqual(walkRings(o), [{ level: 1, r: 250 }, { level: 3, r: 550 }, { level: 6, r: 1000 }]);
  assert.deepEqual(o.weapons.map((w) => w.blast), [60, undefined, undefined]);
  // An older PC, or a list that is not all six levels: no rings at all.
  assert.deepEqual(walkRings(parseOptions({ turn: "1:1", worm: 0, weapons: [] })!), []);
  assert.equal(parseOptions({ turn: "1:1", worm: 0, reach: [250, 400], weapons: [] })!.reach, undefined);
  assert.equal(parseOptions({ turn: "1:1", worm: 0, reach: [250, 400, 550, 700, 850, "far"], weapons: [] })!.reach, undefined);
  assert.deepEqual(walkRings(null), []);
  // Feyd at 20: Rabban (40) is 20 away, Chani (5) and Paul (0) are ours, Bashar (100) is far.
  const w = world();
  assert.deepEqual(inBlast(w, 5, 16), [{ id: 1, name: "Chani", ours: true }]);
  assert.deepEqual(inBlast(w, 5, 21).map((c) => [c.name, c.ours]), [["Chani", true], ["Paul", true], ["Rabban", false]]);
  assert.deepEqual(inBlast(w, 5, 10), []);
  assert.deepEqual(inBlast(w, 5, undefined), []);
  assert.deepEqual(inBlast(w, null, 60), []);
  w.worms[1]!.hp = 0;
  assert.deepEqual(inBlast(w, 5, 16), [], "a dead worm is caught by nothing");
  assert.equal(blastWords([]), "");
  assert.equal(blastWords([{ id: 1, name: "Chani", ours: true }]), "The blast could also catch Chani (ours!).");
  assert.equal(blastWords([{ id: 1, name: "Chani", ours: true }, { id: 4, name: "Rabban", ours: false }, { id: 0, name: "Paul", ours: true }]),
    "The blast could also catch Chani (ours!), Rabban and Paul (ours!).");
});

test("options: an older PC's ready list is all confirmed; a list still being searched marks nothing", () => {
  const msg = (ready: boolean, here?: unknown) => M.options({ turn: "1:1", worm: 0, ready, weapons: [{ id: "b", name: "B", ammo: -1, targets: [4, 5], ...(here === undefined ? {} : { here }) }] })!.weapons[0]!.here;
  assert.deepEqual(msg(true), [4, 5]);
  assert.equal(msg(false), null);
  assert.deepEqual(msg(true, []), []);
  assert.deepEqual(msg(true, [5]), [5]);
});

test("the target list: enemies by nearest team, rows by distance, our worms last", () => {
  const groups = targetGroups([6, 4, 5, 1], world(), 0);
  assert.deepEqual(groups.map((g) => [g.name, g.ours, g.rows.map((r) => r.name)]),
    [["Harkonnen", false, ["Feyd", "Rabban"]], ["Sardaukar", false, ["Bashar"]], ["Fremen", true, ["Chani"]]]);
  assert.equal(groups[0]!.rows[0]!.near, true);
  assert.equal(groups[1]!.rows[0]!.near, false);
});

test("map labels never overlap; the more important one stays", () => {
  const kept = declutter([
    { id: "other", x: 0, y: 0, w: 10, h: 4, priority: 1 },
    { id: "me", x: 5, y: 2, w: 10, h: 4, priority: 3 },
    { id: "target", x: 30, y: 0, w: 10, h: 4, priority: 2 },
  ]);
  assert.deepEqual([...kept].sort(), ["me", "target"]);
});

test("the map's box fits the land at the element's shape", () => {
  const [, , w, h] = fitBox([0, 0, 100, 50], 1);
  assert.equal(w, h);
  assert.ok(w >= 108 - 1e-9);
  const tall = fitBox([0, 0, 100, 100], 0.5);
  assert.ok(Math.abs(tall[2] / tall[3] - 0.5) < 1e-9);
  assert.ok(Math.abs(tall[0] + tall[2] / 2 - 50) < 1e-9, "centred");
});

test("a level is shown only for its own turn", () => {
  assert.equal(gradedFor({ turn: "1:3", level: 5 }, "1:3"), 5);
  assert.equal(gradedFor({ turn: "1:1", level: 5 }, "1:3"), null);
  assert.equal(gradedFor(null, "1:3"), null);
});

test("levels have friendly names and say what they mean", () => {
  assert.deepEqual([1, 2, 3, 4, 5, 6].map(levelName), [...LEVELS]);
  assert.equal(levelName(9), "Sleepy", "out of range counts as 1");
  assert.equal(levelName(0), "Below zero");
  assert.equal(levelName(-3), "Sleepy", "only an exact 0 is below zero");
  assert.equal(levelName(0.3), "Sleepy");
  assert.equal(levelName(Number.NaN), "Sleepy", "an unreadable level counts as 1");
  assert.equal(cpuName(0), "Self-destruct");
  assert.equal(clampLevel(0), 0);
  assert.equal(clampLevel(7), 1);
  assert.equal(clampLevel(5.6), 6);
  assert.deepEqual(levelMeaning(0, { stops: 1, weapon: "Bazooka", target: "Feyd" }), ["Your worm loses the plot and tries to blow itself up."]);
  assert.deepEqual(levelMeaning(0, null), ["Your worm loses the plot and tries to blow itself up."]);
  for (let n = 0; n <= 6; n++) for (const m of levelMeaning(n, { stops: 1, weapon: "Bazooka", target: null })) assert.ok(!m.includes("undefined"), `level ${n}`);
  assert.equal(reasonText("self_destruct"), "Below zero: your worm fired at its own feet.");
  assert.match(reasonText("self_destruct_failed"), /had nothing that explodes/);
  assert.equal(cpuName(4), "CPU 4");
  assert.equal(cpuName(6), "Expert");
  assert.equal(levelName(6), "Legend");
  assert.deepEqual(levelMeaning(4, { stops: 2, weapon: "Bazooka", target: "Feyd" }), ["Walks to both stops, quick feet", "Bazooka at Feyd, good aim (4 of 6)"]);
  assert.deepEqual(levelMeaning(1, { stops: 0, weapon: null, target: null }), ["Stays put"]);
});

test("a move is said in words", () => {
  const start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
  assert.equal(moveWords(start, "e2e4"), "Pawn e2 to e4.");
  assert.match(moveWords("4k3/8/8/8/8/8/8/R3K3 w Q - 0 1", "e1c1"), /castles/i);
  assert.match(moveWords("4k3/1P6/8/8/8/8/8/4K3 w - - 0 1", "b7b8q"), /queen/i);
});

test("the celebration queue: one stage item at a time, never while busy, stale ones dropped, cleared when the PC goes", () => {
  let now = 0;
  const d = new Director<string>(() => now);
  const line = (payload: string, priority = 1) => d.push({ where: "line", priority, holdMs: 2500, staleMs: 4000, payload });
  const stage = (payload: string) => d.push({ where: "stage", priority: 5, holdMs: 3000, staleMs: 20_000, payload });
  line("a");
  stage("reveal");
  d.step({ busy: true, connected: true });
  assert.equal(d.stage, null, "nothing takes the screen while the player is busy");
  assert.equal(d.line?.cue.payload, "a");
  now += 100;
  d.step({ busy: false, connected: true });
  assert.equal(d.stage?.cue.payload, "reveal");
  assert.equal(d.line, null, "the stage hides the line");
  stage("win");
  now += 1000;
  d.step({ busy: false, connected: true });
  assert.equal(d.stage?.cue.payload, "reveal", "one at a time");
  now += 2500;
  d.step({ busy: false, connected: true });
  assert.equal(d.stage?.cue.payload, "win");
  d.endStage();
  line("old");
  now += 5000;
  d.step({ busy: false, connected: true });
  assert.equal(d.line, null, "a line not started in time is dropped");
  line("x");
  line("important", 3);
  d.step({ busy: false, connected: true });
  assert.equal(d.line?.cue.payload, "important");
  now += LINE_MAX_MS + 2500;
  d.step({ busy: false, connected: true });
  assert.equal(d.line, null, "x went stale");
  line("y");
  stage("z");
  d.step({ busy: false, connected: false });
  assert.equal(d.line, null);
  assert.equal(d.stage, null);
  assert.equal(d.pending("stage"), false);
});

test("the match log learns the turn order, each team's health and the player's own turn", () => {
  const log = new MatchLog();
  const w = world();
  const view = (turn: string, yours: boolean, active: number, worms = w.worms, phase = yours ? "ordering" : "waiting") => ({
    link: "ready", status: { game: "match", controller: true }, world: { ...w, worms: worms.map((x) => ({ ...x, active: x.id === active })) },
    turn: { turn, phase, yours, msLeft: 60_000, at: 0 }, options: { turn, worm: 0, ready: true, stops: 3, weapons: [] }, things: [], booms: [], result: null,
  } as never);
  let now = 0;
  let s = log.update(view("1:1", true, 0), now += 100);
  assert.equal(s.current, "0");
  assert.equal(s.played, true);
  assert.equal(s.last?.turn, "1:1");
  s = log.update(view("1:2", false, 4), now += 100);
  assert.equal(s.current, "1");
  s = log.update(view("1:3", false, 6), now += 100);
  s = log.update(view("1:4", true, 0), now += 100);
  assert.deepEqual(s.order, ["0", "1", "2"]);
  const hurt = w.worms.map((x) => (x.id === 5 ? { ...x, hp: 20 } : x));
  s = log.update(view("1:4", true, 0, hurt, "acting"), now += 100);
  const them = s.teams.find((t) => t.id === "1")!;
  assert.equal(them.hp, 120);
  assert.equal(them.max, 145);
  assert.ok(s.feed.length <= 3);
});

test("the match log's own turn: the worm is learnt from options that come after the turn", () => {
  const log = new MatchLog();
  const w = world();
  const at = (x: number) => w.worms.map((y) => (y.id === 0 ? { ...y, x } : y));
  const view = (phase: string, options: unknown, worms = w.worms) => ({
    link: "ready", status: { game: "match", controller: true }, world: { ...w, worms },
    turn: { turn: "1:1", phase, yours: true, msLeft: 60_000, at: 0 }, options, things: [], booms: [], result: null,
  } as never);
  const opts = { turn: "1:1", worm: 0, ready: true, stops: 3, weapons: [] };
  // As the PC sends them: the turn first (options not there yet), then the options.
  log.update(view("ordering", null), 100);
  let s = log.update(view("ordering", opts), 200);
  assert.equal(s.last?.worm, 0, "the worm, from the options");
  assert.ok(s.last?.start, "and where it started");
  s = log.update(view("acting", opts, at(w.worms[0]!.x + 5)), 300);
  s = log.update(view("acting", opts, at(w.worms[0]!.x + 10)), 400);
  assert.ok(s.last!.trail.length >= 2, "the walk is drawn");
});

test("the turn's clock keeps back what the PC keeps back", () => {
  // A 30 s turn: half of it is kept back, not 25 s, so there is still something to show.
  assert.equal(answerClock({ turn: "1:1", msLeft: 30_000, at: 7 }, null).ms, 10_000);
  assert.equal(answerClock({ turn: "1:1", msLeft: 45_000, at: 7 }, null).ms, 17_500);
  assert.deepEqual(answerClock({ turn: "1:1", msLeft: 120_000, at: 7 }, null), { ms: 90_000, at: 7 });
  // The puzzle's own clock, for its turn only.
  assert.deepEqual(answerClock({ turn: "1:1", msLeft: 30_000, at: 7 }, { turn: "1:1", msLeft: 9_000, at: 9 }), { ms: 9_000, at: 9 });
  assert.equal(answerClock({ turn: "1:2", msLeft: 120_000, at: 7 }, { turn: "1:1", msLeft: 9_000, at: 9 }).ms, 90_000);
});

test("the art is props, not characters: map tokens and bursts", () => {
  // Four teams, four shapes: colour is never the only clue.
  assert.equal(new Set([0, 1, 2, 3].map((t) => teamShape(t, 10))).size, 4);
  assert.equal(teamShape(4, 10), teamShape(0, 10), "the shapes repeat after four teams, as the colours do");
  // The label of the worm whose turn it is sits above its bouncing arrow.
  for (const t of [0, 1, 2, 3]) assert.ok(reach(t, true) >= reach(t, false) + 1.5, `team ${t}`);
  // An explosion's outline is the same every time (icons are drawn from it) and has its spikes.
  assert.equal(burstPath(32, 32, 26, 17, 11), burstPath(32, 32, 26, 17, 11));
  assert.equal(burstPath(0, 0, 10, 6, 12).split("L").length, 24);
  // The announcer is a sign, not a mascot: no line names one.
  for (const lines of Object.values(LINES)) for (const l of lines) assert.doesNotMatch(l, /\bPip\b/i);
});
