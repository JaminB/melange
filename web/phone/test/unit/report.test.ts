// The match report card: what a match comes to, the average level (below zero counts as 0), and the picture that is shared.
import assert from "node:assert/strict";
import { test } from "node:test";
import { NO_THINGS, type World } from "../../src/app/messages";
import type { Happening } from "../../src/juice/events";
import { averageLevel, latestReport, levelWords, onReport, pictureSize, ReportBuilder, reportLines, reportSvg, reportText, setReport } from "../../src/juice/report";

const world = (): World => ({
  teams: [{ id: 0, name: "Us", colour: 0, yours: true }, { id: 1, name: "Them", colour: 1, yours: false }],
  worms: [{ id: 0, team: 0, name: "A", x: 1, y: 0, z: 2, hp: 100, active: false }, { id: 4, team: 1, name: "B", x: 8, y: 0, z: 5, hp: 40, active: false }],
  water: null, wind: null,
});
const view = (turn: string, extra: any = {}): any => ({ link: "ready", status: { game: "match" }, turn: { turn, phase: "ordering", yours: true, msLeft: 1, at: 0 }, world: world(), things: NO_THINGS, booms: [], local: null, terrain: null, ...extra });
const summary = (turn: string, extra = {}): Happening => ({ type: "summary", turn, dealt: 0, kills: 0, victims: 0, selfHurt: 0, friendHurt: 0, fired: true, arrived: true, level: 3, hitStreak: 0, ...extra });

/** A match of three own turns: 40 damage, a kill with 55, a miss. */
function play(b: ReportBuilder) {
  b.observe(view("1:1"));
  b.event({ type: "turnStart", turn: "1:1" });
  b.event({ type: "damage", who: "enemy", worm: "4", name: "B", amount: 40, dead: false });
  b.event({ type: "reveal", turn: "1:1", level: 4, streak: 1 });
  b.event(summary("1:1", { dealt: 40, level: 4 }));
  b.observe(view("1:3", { booms: [{ n: 1, x: 3, z: 3, r: 2, at: 0 }] }));
  b.event({ type: "turnStart", turn: "1:3" });
  b.event({ type: "damage", who: "enemy", worm: "4", name: "B", amount: 55, dead: true });
  b.event({ type: "damage", who: "self", worm: "0", name: "A", amount: 10, dead: false });
  b.event({ type: "reveal", turn: "1:3", level: 0, streak: 0 });
  b.event({ type: "call", turn: "1:2", call: "hit", outcome: "hit", right: true, points: 1 });
  b.event({ type: "call", turn: "1:4", call: "own", outcome: "miss", right: false, points: 0 });
  b.event(summary("1:3", { dealt: 55, kills: 1, victims: 1, selfHurt: 10, level: 0 }));
  b.event({ type: "turnStart", turn: "1:5" });
  b.event({ type: "reveal", turn: "1:5", level: 6, streak: 1 });
}

test("the average level counts below zero as 0, and says nothing with no levels", () => {
  assert.equal(averageLevel([6, 0, 3]), 3);
  assert.equal(averageLevel([4, 0]), 2);   // not 2.5: 0 is 0, and one decimal
  assert.equal(averageLevel([1, 0, 0]), 0.3);
  assert.equal(averageLevel([]), null);
  assert.match(levelWords(0.3), /^0\.3 \(Below zero\)$/);
  assert.equal(levelWords(null), "no moves played");
});

test("a wipe-out ends the match with its numbers: damage, kills, best turn, levels, awards and calls", () => {
  const b = new ReportBuilder();
  play(b);
  const r = b.event({ type: "wipe", won: true })!;
  assert.deepEqual([r.result, r.mode, r.turns, r.damage, r.kills], ["won", "friends", 3, 95, 1]);
  assert.deepEqual(r.best, { turn: 2, dealt: 55 });
  assert.deepEqual(r.levels, [4, 0, 6]);
  assert.equal(r.avgLevel, 3.3);
  assert.deepEqual(r.calls, { total: 2, right: 1, points: 1 });
  assert.deepEqual(r.awards.map((x) => x.id).sort(), ["below-zero", "solid"]);
  assert.equal(b.event({ type: "wipe", won: true }), null);   // said once
});

test("the lines and the words that go with the picture", () => {
  const b = new ReportBuilder();
  play(b);
  const r = b.event({ type: "wipe", won: false })!;
  const lines = reportLines(r);
  assert.equal(lines[0], "95 damage, 1 sent home");
  assert.equal(lines[1], "Best turn: 55 damage (turn 2)");
  assert.match(lines[2]!, /^Chess level: 3\.3 \(Steady\)$/);
  assert.ok(lines.includes("Call it: 1 of 2 right, 1 points"));
  assert.match(reportText(r), /^Melange match report\. Beaten, this time 3 turns\. 95 damage/);
});

test("a match left without a wipe-out is reported as over, once, and only if the player played", () => {
  const b = new ReportBuilder();
  assert.equal(b.observe(view("1:1", { status: { game: "menu" } })), null);
  play(b);
  const r = b.observe(view("1:5", { status: { game: "menu" } }))!;
  assert.deepEqual([r.result, r.turns], ["over", 3]);
  assert.equal(b.observe(view("1:5", { status: { game: "menu" } })), null);
  // Another match starts clean.
  b.observe(view("2:1"));
  assert.equal(b.event({ type: "wipe", won: true }), null);   // no turn of its own yet
});

test("a different match serial closes the old one first; a local match says so", () => {
  const b = new ReportBuilder();
  b.observe(view("1:1", { local: { state: "match", match: "m", ours: true, online: false, played: false, note: "" } }));
  b.event({ type: "turnStart", turn: "1:1" });
  const r = b.observe(view("2:1"))!;
  assert.deepEqual([r.result, r.mode], ["over", "local"]);
});

test("the props: the last positions, the booms (capped) and the crates, with the land when there is one", () => {
  const b = new ReportBuilder();
  b.observe(view("1:1", { things: [{ id: 1, kind: "crate", x: 4, y: 0, z: 4 }, { id: 2, kind: "shot", x: 0, y: 0, z: 0 }] }));
  b.event({ type: "turnStart", turn: "1:1" });
  for (let n = 1; n <= 60; n++) b.observe(view("1:1", { booms: [{ n, x: n, z: n, r: 1, at: 0 }] }));
  const r = b.event({ type: "wipe", won: true })!;
  assert.equal(r.props.booms.length, 40);
  assert.deepEqual(r.props.booms.at(-1), { x: 60, z: 60, r: 1 });
  assert.deepEqual(r.props.crates, [{ x: 4, z: 4 }]);
  assert.deepEqual(r.props.worms.map((w) => w.colour), [0, 1]);
});

test("a crate picked up leaves the picture; a resync's nothing-heard-yet does not clear the crates", () => {
  const b = new ReportBuilder();
  const crate = { id: 1, kind: "crate", x: 4, y: 0, z: 4 };
  b.observe(view("1:1", { things: [crate, { ...crate, id: 2, x: 8, z: 8 }] }));
  b.event({ type: "turnStart", turn: "1:1" });
  b.observe(view("1:1", { things: [crate] }));
  b.observe(view("1:1", { things: [] }));   // the last one picked up: a things message with no items
  b.observe(view("1:1", { things: [{ ...crate, id: 3, x: 2, z: 2 }] }));
  b.observe(view("1:1"));                   // a resync: nothing heard yet
  assert.deepEqual(b.event({ type: "wipe", won: true })!.props.crates, [{ x: 2, z: 2 }]);
  const c = new ReportBuilder();
  c.observe(view("1:1", { things: [crate] }));
  c.event({ type: "turnStart", turn: "1:1" });
  c.observe(view("1:1", { things: [] }));
  assert.deepEqual(c.event({ type: "wipe", won: true })!.props.crates, []);
});

test("the shared picture is drawn from the map and props only: no video, no still, nothing foreign", () => {
  const b = new ReportBuilder();
  play(b);
  const r = b.event({ type: "wipe", won: true })!;
  const svg = reportSvg(r, null);
  // As tall as its lines need: the footer sits just under the last line, with no empty band at the bottom.
  const [w, h] = pictureSize(r);
  assert.equal(w, 1080);
  assert.match(svg, new RegExp(`^<svg xmlns="http://www\\.w3\\.org/2000/svg" width="1080" height="${h}"`));
  const ys = [...svg.matchAll(/<text x="540" y="(\d+)"/g)].map((m) => Number(m[1]));
  const last = ys.at(-2)!, foot = ys.at(-1)!;
  assert.ok(foot - last <= 100 && h - foot <= 60, `last line ${last}, footer ${foot}, height ${h}`);
  const fewer = { ...r, awards: [], calls: { total: 0, right: 0, points: 0 } };
  assert.ok(pictureSize(fewer)[1] < h, "fewer lines, a shorter picture");
  assert.equal(/<video|<canvas|<foreignObject|<script|<iframe|data:image\/(jpeg|png)/i.test(svg), false);
  assert.match(svg, /MATCH REPORT/);
  assert.match(svg, /Victory!/);
  assert.match(svg, /95 damage, 1 sent home/);
  // The land goes in as an image only when the page made one, and text is escaped.
  const land = { map: "m", rev: 1, cols: 4, rows: 4, cell: 2, x0: 0, z0: 0, base: 0, step: 1, data: new Uint8Array(16).fill(3) };
  const withLand = reportSvg({ ...r, props: { ...r.props, land } }, "data:image/png;base64,AAAA");
  assert.match(withLand, /<image href="data:image\/png;base64,AAAA"/);
  assert.equal(reportSvg({ ...r, awards: [{ id: "x", name: "<b>&", count: 1 }] }, null).includes("<b>&"), false);
});

test("the latest report is kept for the clubhouse, and listeners hear of it", () => {
  let heard = 0;
  const off = onReport(() => heard++);
  assert.equal(latestReport(), null);
  const b = new ReportBuilder();
  play(b);
  setReport(b.event({ type: "wipe", won: true }));
  assert.equal(latestReport()?.result, "won");
  assert.equal(heard, 1);
  off();
  setReport(null);
  assert.equal(heard, 1);
});
