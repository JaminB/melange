// The turn postcard: what the player's worm did, slid in at the top of the screens between turns and kept until their
// next turn. A small map with the way it walked (stops ticked or crossed), the shot's arc to where it went off and the
// damage, the turn's award as a rubber stamp, and the result in the plain words of text.ts. No OK button: nothing to
// dismiss. With the live picture of the player's own game on, a still of it at the moment the turn ended rides along.
import { useEffect, useRef, useState } from "preact/hooks";
import type { MatchSnapshot } from "../app/match";
import { armName, namedGains } from "../app/arsenal";
import { type Id, same } from "../app/messages";
import { fitBox } from "../app/plan";
import type { View } from "../app/session";
import { landBox } from "../app/terrain";
import { bestLine, cpuName, hideText, levelName, pickupText, reasonText, stopsText, switchedText, weaponWords } from "../app/text";
import { awardOf, onAward } from "../juice/bus";
import { useLandImage } from "./Orders";
import { WeaponIcon } from "./WeaponIcon";

export function Postcard({ view, log, snapshot }: { view: View; log: MatchSnapshot; snapshot: string | null }) {
  const result = view.result!;
  const [, redraw] = useState(0);
  useEffect(() => onAward(() => redraw((n) => n + 1)), []);
  const award = awardOf(result.turn);
  const rec = log.last?.turn === result.turn ? log.last : null;
  const worm = view.world?.worms.find((w) => same(w.id, rec?.worm ?? view.options?.worm));
  const arm = (id: string) => (id ? armName(view.arsenal, id, view.options?.weapons.find((w) => String(w.id) === id)?.name ?? weaponWords(id)) : "");
  const weapon = arm(result.weapon);
  const nameOf = (id: Id | null) => view.world?.worms.find((w) => same(w.id, id))?.name ?? "";
  const got = namedGains(result, view.arsenal);
  const walked = !!view.order && view.order.ok === true && !!view.order.message.dest;
  const lines: [string, string][] = [];
  const stops = stopsText(result.stops);
  if (result.stops.length ? stops : result.arrived && walked) lines.push(["stops", stops || "Your worm got where you sent it."]);
  if (pickupText(got)) lines.push(["pickup", pickupText(got)]);
  if (result.closer && result.fired) lines.push(["closer", "It walked closer to get the shot."]);
  lines.push(["shot", result.move ? "Move only, so it did not shoot." : result.fired ? `It fired${weapon ? `: ${weapon}` : ""}.` : "It did not fire."]);
  if (rec && rec.dealt > 0) lines.push(["dealt", `${rec.dealt} damage to the other side.`]);
  if (hideText(result.hid, result.fired)) lines.push(["hide", hideText(result.hid, result.fired)]);
  const { asked } = result;
  const other = asked && { weapon: !!asked.weapon && asked.weapon !== result.weapon, target: asked.target !== null && result.target !== null && !same(asked.target, result.target) };
  const why = asked && other && (other.weapon || other.target) && result.fired
    ? switchedText(result.why, { weapon: arm(asked.weapon), target: nameOf(asked.target) }, { weapon, target: nameOf(result.target) }, other)
    : reasonText(result.reason, result.move, result.stops.length);
  if (why) lines.push(["reason", why]);
  // The best move of the puzzle, once graded; a PC from before it sends nothing and the line is left out.
  const { reveal } = view;
  if (reveal && reveal.turn === result.turn) lines.push(["best", bestLine(reveal.words, reveal.gave)]);
  return (
    <section class="card postcard" data-screen="result" aria-label="What your worm did">
      <div class="postcard-head">
        <div class="grow">
          <h2>{worm ? `${worm.name}'s turn` : "Your turn"}</h2>
          <p class="sub">{result.level === 0 ? "" : `Level ${result.level} · `}{levelName(result.level)} <small>({cpuName(result.level)})</small>{weapon && !result.move ? ` · ${weapon}` : ""}</p>
        </div>
        {award && <span class={`stamp${award.id === "own-goal" ? " oops" : ""}`} data-award={award.id}>{award.name}</span>}
      </div>
      <div class="postcard-pics">
        <MiniMap view={view} log={log} />
        {snapshot && <img class="snap" src={snapshot} alt="Your game at the end of the turn" />}
      </div>
      <ul class="ticks">{lines.map(([k, t]) => (   // a tick is for what was done: what was not gets a bullet
        <li key={k} data-result={k} data-missed={(k === "stops" && result.stops.length > 0 && !result.stops.every(Boolean)) || (k === "shot" && !result.fired && !result.move) || (k === "hide" && result.hid === false) || undefined}>
          {k === "shot" && result.fired && result.weapon && <WeaponIcon view={view} id={result.weapon} />}
          {k === "pickup" && result.gained.map((g, i) => <WeaponIcon key={i} view={view} id={g.id || g.name} />)}
          {t}
        </li>
      ))}</ul>
    </section>
  );
}

/** The land, the worm's way, the stops, and each boom with an arc from where the worm stood. */
function MiniMap({ view, log }: { view: View; log: MatchSnapshot }) {
  const land = view.terrain, world = view.world, result = view.result!;
  const image = useLandImage(land, world?.water ?? null);
  const rec = log.last?.turn === result.turn ? log.last : null;
  const box = land ? landBox(land, world?.water ?? null) : null;
  const pts = [...(rec?.trail ?? []), ...(rec?.start ? [rec.start] : []), ...(rec?.booms.map((b) => [b.x, b.z] as [number, number]) ?? [])];
  const xs = [...pts.map((p) => p[0]), ...(box ? [box[0], box[2]] : [])], zs = [...pts.map((p) => p[1]), ...(box ? [box[1], box[3]] : [])];
  if (!xs.length) return null;
  const [vx, vz, vw, vh] = fitBox([Math.min(...xs), Math.min(...zs), Math.max(...xs), Math.max(...zs)], 2.3);
  const r = vw / 50;
  const way = rec?.start ? [rec.start, ...rec.trail] : rec?.trail ?? [];
  const end = way.at(-1);
  return (
    <svg class="mini" viewBox={`${vx} ${vz} ${vw} ${vh}`} role="img" aria-label="Where your worm went">
      {land && image && <image href={image} x={land.x0} y={land.z0} width={land.cols * land.cell} height={land.rows * land.cell} preserveAspectRatio="none" />}
      {way.length > 1 && <polyline class="walked" points={way.join(" ")} stroke-width={r / 2} stroke-dasharray={`${r * .4} ${r * .7}`} />}
      {rec?.stops.map((s, i) => {
        const ok = result.stops[i];
        return (
          <g key={i} class={`mini-stop${ok === false ? " missed" : ""}`} transform={`translate(${s[0]} ${s[1]})`}>
            <circle r={r * 1.3} stroke-width={r / 3} />
            <path d={ok === false ? `M${-r * .6} ${-r * .6}l${r * 1.2} ${r * 1.2}m0 ${-r * 1.2}l${-r * 1.2} ${r * 1.2}` : `M${-r * .6} 0l${r * .45} ${r * .5}l${r * .8} ${-r * 1}`} stroke-width={r / 3} />
          </g>
        );
      })}
      {end && rec?.booms.map((b, i) => {
        const mx = (end[0] + b.x) / 2, mz = Math.min(end[1], b.z) - Math.hypot(b.x - end[0], b.z - end[1]) * 0.35;
        return (
          <g key={i}>
            <path class="arc" d={`M${end[0]} ${end[1]}Q${mx} ${mz} ${b.x} ${b.z}`} stroke-width={r / 2.5} stroke-dasharray={`${r * .6} ${r * .5}`} />
            <circle class="hit" cx={b.x} cy={b.z} r={Math.max(b.r, r * 1.4)} stroke-width={r / 3} />
          </g>
        );
      })}
      {end && <circle class="worm-dot" cx={end[0]} cy={end[1]} r={r * 1.1} stroke-width={r / 3} />}
      {rec && rec.dealt > 0 && rec.booms.length > 0 && (
        <text class="dmg" x={rec.booms.at(-1)!.x + r * 1.5} y={rec.booms.at(-1)!.z - r * 1.5} font-size={r * 3.2}>-{rec.dealt}</text>
      )}
    </svg>
  );
}

/**
 * A still of the player's own game, taken from the live picture (protocol section 9) as their turn ends, when it is on.
 * Only ever this player's own game window, never shipped art; kept in memory, never sent anywhere.
 */
export function useSnapshot(view: View): string | null {
  const [shot, setShot] = useState<{ turn: string; url: string } | null>(null);
  const took = useRef("");
  const turn = view.result?.turn ?? "";
  useEffect(() => {
    if (!turn || took.current === turn) return;
    took.current = turn;
    const v = document.querySelector<HTMLVideoElement>('.live[data-live="playing"] video');
    if (!v || !v.videoWidth) return;
    try {
      // The middle of the picture, where the game keeps the worm that is playing.
      const w = Math.round(v.videoWidth * 0.5), h = Math.round(v.videoHeight * 0.5);
      const c = document.createElement("canvas");
      c.width = 320;
      c.height = Math.round((320 * h) / w);
      c.getContext("2d")!.drawImage(v, (v.videoWidth - w) / 2, (v.videoHeight - h) / 2, w, h, 0, 0, c.width, c.height);
      setShot({ turn, url: c.toDataURL("image/jpeg", 0.8) });
    } catch { /* no picture: the map says it */ }
  }, [turn]);
  return shot && shot.turn === turn ? shot.url : null;
}
