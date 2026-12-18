// The match report card: what a whole match came to, worked out from the same happenings the celebration layer sees
// (own turns, damage, levels, awards, "Call it") and a few props of the map to draw from. The picture that can be shared is
// drawn from the map and props only (the land, team tokens, bursts, crates), never from a still of the game's video.
// No DOM, so node --test drives it.
import { fitBox } from "../app/plan";
import { NO_THINGS } from "../app/messages";
import type { Terrain } from "../app/terrain";
import { landBox } from "../app/terrain";
import type { View } from "../app/session";
import { levelName } from "../app/text";
import type { Happening } from "./events";
import { burstPath } from "./Art";
import { awardFor } from "./lines";
import { teamShape } from "../ui/MapToken";

/** What the picture is drawn from. */
export interface Props {
  land: Terrain | null;
  water: number | null;
  worms: { x: number; z: number; colour: number }[];
  booms: { x: number; z: number; r: number }[];
  crates: { x: number; z: number }[];
}
export interface Report {
  match: string;
  /** `won`/`lost`: one side was wiped out. `over`: the match ended some other way (or was left). */
  result: "won" | "lost" | "over";
  /** Played on one's own against the computer, or with friends. */
  mode: "local" | "friends";
  turns: number;
  damage: number;
  kills: number;
  best: { turn: number; dealt: number } | null;
  /** Chess level of each own turn that had one; below zero is 0. */
  levels: number[];
  avgLevel: number | null;
  awards: { id: string; name: string; count: number }[];
  calls: { total: number; right: number; points: number };
  props: Props;
}

/** The average of the levels, with below zero counting as 0, to one decimal. Null with no levels. */
export function averageLevel(levels: number[]): number | null {
  const n = levels.filter((l) => Number.isFinite(l));
  return n.length ? Math.round((10 * n.reduce((a, b) => a + Math.max(0, b), 0)) / n.length) / 10 : null;
}

const MAX_BOOMS = 40;
const serialOf = (turn: string) => turn.split(":")[0]!;

export class ReportBuilder {
  private match = "";
  private fresh() {
    return {
      turns: 0, kills: 0, dealt: new Map<string, number>(), own: [] as string[], levels: [] as number[],
      awards: new Map<string, { name: string; count: number }>(), calls: { total: 0, right: 0, points: 0 },
      props: { land: null, water: null, worms: [], booms: [], crates: [] } as Props, boomSeen: 0, done: false, mode: "friends" as Report["mode"],
    };
  }
  private s = this.fresh();
  private cur = "";

  /** Call with every new view, before its happenings. Returns a report when the match ended without a wipe-out. */
  observe(view: View): Report | null {
    let out: Report | null = null;
    const t = view.turn;
    if (t && this.match && serialOf(t.turn) !== this.match) {
      out = this.finish("over");
      this.reset();
    }
    if (t) this.match = serialOf(t.turn);
    if (view.status && view.status.game !== "match") {
      out ??= this.finish("over");
      this.reset();
      return out;
    }
    if (view.link !== "ready") return out;
    this.s.mode = view.local && !view.local.online ? "local" : "friends";
    const p = this.s.props, w = view.world;
    if (view.terrain) p.land = view.terrain;
    if (w) {
      p.water = w.water;
      p.worms = w.worms.map((x) => ({ x: x.x, z: x.z, colour: w.teams.find((tm) => String(tm.id) === String(x.team))?.colour ?? (Number(x.team) || 0) & 3 }));
    }
    // From every `things` message, empty ones too (the last crate picked up); not from the nothing a resync starts with.
    if (view.things !== NO_THINGS) p.crates = view.things.filter((x) => x.kind === "crate").slice(0, 8).map((x) => ({ x: x.x, z: x.z }));
    for (const b of view.booms) {
      if (b.n <= this.s.boomSeen) continue;
      p.booms.push({ x: b.x, z: b.z, r: b.r });
    }
    for (const b of view.booms) this.s.boomSeen = Math.max(this.s.boomSeen, b.n);
    if (p.booms.length > MAX_BOOMS) p.booms = p.booms.slice(-MAX_BOOMS);
    return out;
  }

  /** Feed each happening. A wipe-out ends the match and returns the report. */
  event(e: Happening): Report | null {
    const s = this.s;
    switch (e.type) {
      case "turnStart":
        s.turns++;
        s.own.push(e.turn);
        this.cur = e.turn;
        break;
      case "reveal":
        s.levels.push(e.level);
        break;
      case "damage":
        if (e.who === "enemy" && this.cur) {
          s.dealt.set(this.cur, (s.dealt.get(this.cur) ?? 0) + e.amount);
          if (e.dead) s.kills++;
        }
        break;
      case "summary": {
        const a = awardFor(e);
        const was = s.awards.get(a.id);
        s.awards.set(a.id, { name: a.name, count: (was?.count ?? 0) + 1 });
        break;
      }
      case "call":
        s.calls.total++;
        s.calls.points += e.points;
        if (e.right) s.calls.right++;
        break;
      case "wipe":
        return this.finish(e.won ? "won" : "lost");
    }
    return null;
  }

  /** The report of the match so far, ended in `result`; null when there was no turn of the player's own to report. */
  private finish(result: Report["result"]): Report | null {
    const s = this.s;
    if (s.done || !s.turns) return null;
    s.done = true;
    let best: Report["best"] = null;
    for (const [turn, dealt] of s.dealt) if (dealt > (best?.dealt ?? 0)) best = { turn: s.own.indexOf(turn) + 1, dealt };
    return {
      match: this.match, result, mode: s.mode, turns: s.turns, damage: [...s.dealt.values()].reduce((a, b) => a + b, 0), kills: s.kills,
      best, levels: [...s.levels], avgLevel: averageLevel(s.levels),
      awards: [...s.awards].map(([id, v]) => ({ id, ...v })).sort((a, b) => b.count - a.count),
      calls: { ...s.calls }, props: { ...s.props, worms: [...s.props.worms], booms: [...s.props.booms], crates: [...s.props.crates] },
    };
  }

  private reset() {
    this.s = this.fresh();
    this.cur = "";
    this.match = "";
  }
}

// ---------------------------------------------------------------- the latest report, for the screen to show

let latest: Report | null = null;
const listeners = new Set<() => void>();
export const latestReport = () => latest;
export function setReport(r: Report | null) {
  latest = r;
  for (const f of listeners) f();
}
export function onReport(f: () => void) {
  listeners.add(f);
  return () => void listeners.delete(f);
}

// ---------------------------------------------------------------- words and picture

export const RESULT_WORDS: Record<Report["result"], string> = { won: "Victory!", lost: "Beaten, this time", over: "Match over" };

/** The level in words: "3.4 (Steady)". */
export const levelWords = (avg: number | null) => (avg === null ? "no moves played" : `${avg} (${levelName(Math.round(avg))})`);

/** The report as lines of plain text: for the screen, and as the words that go with a shared picture. */
export function reportLines(r: Report): string[] {
  const out = [
    `${r.damage} damage${r.kills ? `, ${r.kills} sent home` : ""}`,
    r.best ? `Best turn: ${r.best.dealt} damage (turn ${r.best.turn})` : "Best turn: no damage dealt",
    `Chess level: ${levelWords(r.avgLevel)}`,
  ];
  if (r.awards.length) out.push(`Awards: ${r.awards.slice(0, 4).map((a) => (a.count > 1 ? `${a.name} x${a.count}` : a.name)).join(", ")}`);
  if (r.calls.total) out.push(`Call it: ${r.calls.right} of ${r.calls.total} right, ${r.calls.points} points`);
  return out;
}
export const reportText = (r: Report) => `Melange match report. ${RESULT_WORDS[r.result]} ${r.turns} ${r.turns === 1 ? "turn" : "turns"}. ${reportLines(r).join(". ")}.`;

const esc = (s: string) => s.replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]!);
const COLOURS = ["#ef3e46", "#2f7fe8", "#2fae3a", "#e8a800"];
const INK = "#2a1a3a";
/** The picture's width, and where its lines of numbers start and how far apart they are. */
const PIC_W = 1080, LINES_Y = 900, LINE_GAP = 74, FOOT_GAP = 96, FOOT_PAD = 50;
/** The picture's size: as wide as ever, and as tall as its lines of numbers need, with no empty space under them. */
export function pictureSize(r: Report): [number, number] {
  const n = reportLines(r).length;
  return [PIC_W, LINES_Y + (n - 1) * LINE_GAP + FOOT_GAP + FOOT_PAD];
}

/**
 * The shareable picture, as SVG text: the match's map with team tokens, the bursts of its explosions and any crates, and
 * the numbers under it (the only place they are shown on the report card). Props only: no worm drawings, and never a still
 * of the game. `landHref`: the land as an image (a data URL), when there is one. Its size is `pictureSize`.
 */
export function reportSvg(r: Report, landHref: string | null): string {
  const [W, H] = pictureSize(r), p = r.props;
  const mapX = 60, mapY = 190, mapW = W - 120, mapH = 640;
  const box = p.land ? landBox(p.land, p.water) : null;
  const xs = [...p.worms.map((x) => x.x), ...p.booms.map((x) => x.x), ...(box ? [box[0], box[2]] : [])];
  const zs = [...p.worms.map((x) => x.z), ...p.booms.map((x) => x.z), ...(box ? [box[1], box[3]] : [])];
  const view = xs.length ? fitBox([Math.min(...xs), Math.min(...zs), Math.max(...xs), Math.max(...zs)], mapW / mapH) : [0, 0, 10, 10 * mapH / mapW];
  const [vx, vz, vw, vh] = view as [number, number, number, number];
  const u = Math.max(vw, vh) / 36;   // a worm's size, from the span of the picture
  const land = p.land && landHref ? `<image href="${esc(landHref)}" x="${p.land.x0}" y="${p.land.z0}" width="${p.land.cols * p.land.cell}" height="${p.land.rows * p.land.cell}" preserveAspectRatio="none"/>` : "";
  const booms = p.booms.map((b) => {
    const big = Math.max(b.r, u * 2.2);
    return `<path d="${burstPath(b.x, b.z, big, big * 0.62, 12)}" fill="#ff7a1a" stroke="${INK}" stroke-width="${u / 4}" stroke-linejoin="round" opacity="0.85"/>`;
  }).join("");
  const crates = p.crates.map((c) => `<rect x="${c.x - u}" y="${c.z - u}" width="${2 * u}" height="${2 * u}" fill="#d9a05b" stroke="${INK}" stroke-width="${u / 4}"/>`).join("");
  const tokens = p.worms.map((x) => `<path d="${teamShape(x.colour, u)}" transform="translate(${x.x} ${x.z})" fill="${COLOURS[x.colour & 3]}" stroke="${INK}" stroke-width="${u / 3.2}" stroke-linejoin="round"/>`).join("");
  const lines = reportLines(r);
  const text = lines.map((l, i) => `<text x="${W / 2}" y="${LINES_Y + i * LINE_GAP}" text-anchor="middle" font-size="46" fill="${INK}">${esc(l)}</text>`).join("");
  const font = `font-family="Arial Rounded MT Bold, Arial, system-ui, sans-serif" font-weight="700"`;
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${W}" height="${H}" viewBox="0 0 ${W} ${H}" ${font}>`
    + `<rect width="${W}" height="${H}" fill="#bfe9ff"/><rect width="${W}" height="260" fill="#35a7ff"/>`
    + `<text x="${W / 2}" y="96" text-anchor="middle" font-size="64" fill="#fff" stroke="${INK}" stroke-width="10" paint-order="stroke">MATCH REPORT</text>`
    + `<text x="${W / 2}" y="160" text-anchor="middle" font-size="54" fill="#ffd92e" stroke="${INK}" stroke-width="9" paint-order="stroke">${esc(RESULT_WORDS[r.result])}</text>`
    + `<rect x="${mapX - 6}" y="${mapY - 6}" width="${mapW + 12}" height="${mapH + 12}" rx="28" fill="${INK}"/>`
    + `<svg x="${mapX}" y="${mapY}" width="${mapW}" height="${mapH}" viewBox="${vx} ${vz} ${vw} ${vh}" preserveAspectRatio="xMidYMid slice"><rect x="${vx}" y="${vz}" width="${vw}" height="${vh}" fill="#246eba"/>${land}${crates}${booms}${tokens}</svg>`
    + text
    + `<text x="${W / 2}" y="${H - FOOT_PAD}" text-anchor="middle" font-size="40" fill="${INK}" opacity="0.7">Played with Melange</text></svg>`;
}
