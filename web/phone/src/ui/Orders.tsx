// The top-down map. The game's +Y is up, so seen from above +x is to the right and +z down the screen; the wind blows
// towards (cos dir, sin dir) in (x, z), a clockwise turn by dir on screen.
import type { ComponentChildren, RefObject } from "preact";
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from "preact/hooks";
import { type Boom, type Id, same, type Worm } from "../app/messages";
import type { View } from "../app/session";
import { type Box, declutter, fitBox, HINT_MS, inBlast, type Label, ringLabels, walkRings } from "../app/plan";
import { landBox, picture, type Point as Dest, snap, type Terrain, underCover } from "../app/terrain";
import { Bomb, burstPath } from "../juice/Art";
import { MapToken, reach as tokenTop, teamShape } from "./MapToken";

/** A place to walk to; `crate`: the one tapped, which the stop is for. */
export interface Stop { at: Dest; crate?: Id }

/** The size of an element, kept up to date. */
function useSize<T extends Element>(): [RefObject<T>, number, number] {
  const ref = useRef<T>(null);
  const [size, setSize] = useState<[number, number]>([0, 0]);
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const seen = () => setSize([el.clientWidth, el.clientHeight]);
    seen();
    const o = new ResizeObserver(seen);
    o.observe(el);
    return () => o.disconnect();
  }, []);
  return [ref, size[0], size[1]];
}

export function WorldMap({ view, stops = [], numbered = false, onStop, onRemove, target = null, onWorm, corner, interactive = true, rings = false, blast, hide = null }: {
  view: View; stops?: Stop[]; numbered?: boolean; onStop?(s: Stop): void; onRemove?(i: number): void; target?: Id | null; onWorm?(w: Worm): boolean;
  /** `rings`: how far the worm may walk, ringed round it (from a PC that says). `blast`: the chosen weapon's, round the target. */
  rings?: boolean; blast?: number;
  /** Where the worm hides after its shot: a little flag. */
  hide?: Dest | null;
  /** Drawn in the frame's top right corner (the Map | Game switch). */
  corner?: ComponentChildren; interactive?: boolean;
}) {
  const world = view.world!;
  const land = view.terrain;
  const [wet, setWet] = useState(false);   // the last tap was on water
  const [tapped, setTapped] = useState<Id | null>(null);   // the worm last tapped: named, like your own
  useEffect(() => { setWet(false); setTapped(null); }, [view.turn?.turn, view.turn?.yours]);
  // A hint is short-lived: gone after a while, on the next tap, and with a new turn.
  useEffect(() => {
    if (!wet) return;
    const t = setTimeout(() => setWet(false), HINT_MS);
    return () => clearTimeout(t);
  }, [wet]);
  const image = useLandImage(land, world.water);
  const [ref, width, height] = useSize<HTMLDivElement>();
  // All of the land, so the map holds still while worms walk; without it, the worms with a little room.
  const box = useMemo(() => land && landBox(land, world.water), [land, world.water]);
  const xs = world.worms.map((w) => w.x), zs = world.worms.map((w) => w.z);
  if (box) {
    xs.push(box[0], box[2]);
    zs.push(box[1], box[3]);
  }
  const bounds: [number, number, number, number] = [Math.min(...xs), Math.min(...zs), Math.max(...xs), Math.max(...zs)];
  if (!box) {   // no land yet: the worms with room around them
    const pad = Math.max(bounds[2] - bounds[0], bounds[3] - bounds[1], 1) * 0.15;
    bounds[0] -= pad; bounds[1] -= pad; bounds[2] += pad; bounds[3] += pad;
  }
  const [vx, vz, vw, vh] = fitBox(bounds, width && height ? width / height : 1);
  const cx = vx + vw / 2, cz = vz + vh / 2;
  const covered = land ? world.worms.filter((w) => underCover(land, w)) : [];
  // Worm size from the land's span, so it stays put as the frame changes shape.
  const span = Math.max(bounds[2] - bounds[0], bounds[3] - bounds[1], 1) * 1.08;
  const r = span / 36;
  const colour = (id: Id) => world.teams.find((t) => same(t.id, id))?.colour ?? (Number(id) || 0) & 3;
  const ours = (id: Id) => !!world.teams.find((t) => same(t.id, id))?.yours;
  // Which way each worm faces: the way it last went; before it has moved, towards the middle of the island.
  const facing = useRef(new Map<string, [number, number, number]>());
  const heading = (w: Worm) => {
    const was = facing.current.get(String(w.id));
    if (was && Math.hypot(w.x - was[0], w.z - was[1]) < r * .3) return was[2];
    const a = was ? Math.atan2(w.z - was[1], w.x - was[0]) : Math.atan2(cz - w.z, cx - w.x);
    facing.current.set(String(w.id), [w.x, w.z, a]);
    return a;
  };
  const tap = (e: MouseEvent) => {
    if (!interactive) return;
    const svg = e.currentTarget as SVGSVGElement;
    const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(svg.getScreenCTM()!.inverse());
    setWet(false);
    // A tap on a dot aims at it. The map alone listens, by distance: a phone browser moves a tap near anything
    // clickable onto it, which would make the ground beside a worm unreachable.
    const reach = (w: Worm) => Math.hypot(w.x - p.x, w.z - p.y);
    const under = [...world.worms].sort((a, b) => reach(a) - reach(b)).filter((w) => reach(w) <= r * 1.2);
    setTapped(under[0]?.id ?? null);
    const aimed = onWorm && under.find(onWorm);
    if (aimed) return setTapped(aimed.id);
    if (numbered && onRemove) {
      const mark = stops.findIndex((s) => Math.hypot(s.at[0] - p.x, s.at[2] - p.y) <= r * 1.2);
      if (mark >= 0) return onRemove(mark);
    }
    if (!onStop) return;
    const box_ = view.things.find((t) => t.kind === "crate" && Math.hypot(t.x - p.x, t.z - p.y) <= r * 1.5);
    if (box_) return onStop({ at: [box_.x, box_.y, box_.z], crate: box_.id });
    if (land) {
      const on = snap(land, world.water, world.worms, p.x, p.y);
      setWet(!on);
      if (on) onStop({ at: on });
      return;
    }
    // No terrain yet: the height of the nearest worm is the best hint.
    const near = world.worms.reduce((a, b) => (Math.hypot(a.x - p.x, a.z - p.y) <= Math.hypot(b.x - p.x, b.z - p.y) ? a : b));
    const round = (n: number) => Math.round(n * 100) / 100;
    onStop({ at: [round(p.x), round(near.y), round(p.y)] });
  };
  // Ringed only when it is certain which worm plays: on the turn these options are for.
  const me = view.turn?.yours && view.options?.turn === view.turn.turn ? world.worms.find((w) => same(w.id, view.options?.worm)) : undefined;
  const aimedAt = me && target !== null ? world.worms.find((w) => same(w.id, target)) : undefined;
  // Faint and under everything: the walk each level allows, as the crow flies (so "at best"), and the blast round the target.
  const ringed = me && rings ? walkRings(view.options) : [];
  const caught = aimedAt && blast ? inBlast(world, aimedAt.id, blast) : [];
  const s = r * 1.05;
  const font = r * 1.4;
  // A name sits above its token (and the arrow of the one whose turn it is); at the top edge of the map, below it.
  const nameAt = (w: Worm, top: number) => (w.z + top - r * .25 - font < vz ? s * 1.9 + font * .85 : top - r * .25);
  // Sixteen names overlap: only your worm, the target and the one tapped may have theirs, and never on top of another.
  const wanted: Label[] = world.worms.flatMap((w) => {
    const priority = same(w.id, view.options?.worm) ? 3 : same(w.id, target) ? 2 : same(w.id, tapped) ? 1 : 0;
    if (!priority) return [];
    const text = `${w.name} ${w.hp}`, top = -tokenTop(colour(w.team), w.active || same(w.id, me?.id)) * s;
    const lw = text.length * font * 0.56;
    return [{ id: String(w.id), x: w.x - lw / 2, y: w.z + nameAt(w, top) - font, w: lw, h: font, priority }];
  });
  const named = declutter(wanted);
  // A ring's "Lv N" keeps off the name tags and the worms (with their health bars), or is left out: on a small map the
  // first ring can be close round the worm, right where its name is.
  const ringFont = r * 1.05;
  const keepOff: Box[] = [
    ...wanted.filter((l) => named.has(l.id)),
    ...world.worms.map((w) => {
      const top = -tokenTop(colour(w.team), w.active || same(w.id, me?.id)) * s;
      return { x: w.x - r * 1.2, y: w.z + top - r, w: r * 2.4, h: r * 2.2 - top };
    }),
  ];
  const ringText = me ? ringLabels(me, ringed, ringFont, keepOff, [vx, vz, vw, vh]) : [];
  // Shells on top of each other (an airstrike) are one marker.
  const things = view.things.filter((t, i) => t.kind !== "shot"
    || !view.things.slice(0, i).some((u) => u.kind === "shot" && Math.hypot(u.x - t.x, u.z - t.z) <= r));
  return (
    <figure class="map">
      <div class="map-frame" ref={ref}>
        <svg viewBox={`${vx} ${vz} ${vw} ${vh}`} onClick={tap} role="img" aria-label="Map of the worms, seen from above">
          {land && image && <image class="land" href={image} x={land.x0} y={land.z0} width={land.cols * land.cell} height={land.rows * land.cell} preserveAspectRatio="none" />}
          {me && ringed.length > 0 && (
            <g class="reach" data-rings={ringed.map((x) => x.level).join(" ")} aria-hidden="true">
              {ringed.map((x) => {
                const label = ringText.find((l) => l.level === x.level);
                return (
                  <g key={x.level} data-ring={x.level}>
                    <circle cx={me.x} cy={me.z} r={x.r} stroke-width={r / 5} stroke-dasharray={`${r * .5} ${r * .5}`} />
                    {label && <text data-ring-label x={label.x} y={label.y} font-size={ringFont} dominant-baseline="central">Lv {x.level}</text>}
                  </g>
                );
              })}
            </g>
          )}
          {aimedAt && blast && (
            <g class="blast" data-blast={Math.round(blast)} data-caught={caught.map((c) => `${String(c.id)}${c.ours ? "*" : ""}`).join(" ")} aria-hidden="true">
              <circle cx={aimedAt.x} cy={aimedAt.z} r={blast} stroke-width={r / 4} />
            </g>
          )}
          {me && stops.length > 0 && <polyline class="path" points={[[me.x, me.z], ...stops.map((s) => [s.at[0], s.at[2]])].join(" ")} stroke-width={r / 3} stroke-dasharray={`${r * .2} ${r * .6}`} />}
          {things.filter((t) => t.kind !== "shot").map((t) => <Thing key={`${t.kind}${t.id}`} t={t} r={r} />)}
          {/* The one whose turn it is last, so its marker is on top. */}
          {[...world.worms].sort((a, b) => Number(a.active || same(a.id, me?.id)) - Number(b.active || same(b.id, me?.id))).map((w) => {
            const team = colour(w.team), active = w.active || same(w.id, me?.id), top = -tokenTop(team, active) * s;
            // Your worm points at what it will shoot.
            const a = same(w.id, me?.id) && aimedAt ? Math.atan2(aimedAt.z - w.z, aimedAt.x - w.x) : heading(w);
            const hit = caught.find((c) => same(c.id, w.id));
            return (
              <g key={String(w.id)} class={`worm team${team}${covered.includes(w) ? " covered" : ""}${active ? " active" : ""}`} data-worm={String(w.id)}
                // A CSS transform, so a new position is glided to (style.css) and never overshot.
                style={{ transform: `translate(${w.x}px, ${w.z}px)` }}>
                {same(w.id, target) && <Crosshair r={r} />}
                {/* One of ours the blast could catch: a warning ring round it. */}
                {hit?.ours && <circle class="caught-own" data-caught-own r={r * 1.7} stroke-width={r / 4} stroke-dasharray={`${r * .4} ${r * .3}`} />}
                <MapToken team={team} s={s} a={a} own={ours(w.team)} active={active} />
                {named.has(String(w.id)) ? <text y={nameAt(w, top)} font-size={font}>{w.name} {w.hp}</text> : (
                  <g class="hp">
                    <rect x={-r} y={top - r * .75} width={r * 2} height={r * 0.5} rx={r * .25} />
                    <rect class="left" x={-r} y={top - r * .75} width={r * 2 * Math.min(w.hp, 100) / 100} height={r * 0.5} rx={r * .25} />
                  </g>
                )}
                {/* What a tap finds (the map listens by distance, this is for tests and screen readers' boxes). */}
                <circle class="body" r={r} />
              </g>
            );
          })}
          {things.filter((t) => t.kind === "shot").map((t) => <Thing key={`${t.kind}${t.id}`} t={t} r={r} />)}
          <Booms booms={view.booms} r={r} />
          {hide && (
            // A flag on a pole, planted where the worm runs to after its shot.
            <g class="hide-mark" data-hide aria-hidden="true" transform={`translate(${hide[0]} ${hide[2]})`}>
              <path class="pole" d={`M0 0v${-r * 2.6}`} stroke-width={r / 3} />
              <path class="flag" d={`M0 ${-r * 2.6}l${r * 1.7} ${r * .55}l${-r * 1.7} ${r * .55}z`} stroke-width={r / 5} />
              <circle class="foot" r={r * .45} stroke-width={r / 5} />
            </g>
          )}
          {stops.map(({ at }, i) => (
            <g key={i} class="stop" data-stop={i + 1}>
              {numbered ? (
                <>
                  <circle class="dest" cx={at[0]} cy={at[2]} r={r * 1.15} stroke-width={r / 3} />
                  <text x={at[0]} y={at[2] + r * .5} font-size={r * 1.4}>{i + 1}</text>
                </>
              ) : <path class="dest" d={`M${at[0] - r} ${at[2] - r}l${2 * r} ${2 * r}m0 ${-2 * r}l${-2 * r} ${2 * r}`} stroke-width={r / 2} />}
            </g>
          ))}
        </svg>
        {corner && <div class="map-corner">{corner}</div>}
        <div class="map-chips">
          {world.wind && world.wind.speed > 0 && (
            <span class="chip wind">
              Wind
              <svg viewBox="-10 -10 20 20" aria-hidden="true"><path d="M-7 0H7M2 -5L7 0L2 5" transform={`rotate(${(world.wind.dir * 180) / Math.PI})`} /></svg>
              {world.wind.speed < 0.35 ? "gentle" : world.wind.speed < 0.7 ? "breezy" : "strong"}
            </span>
          )}
          {ringed.length > 0 && <span class="chip rings" title="How far your worm may walk at levels 1, 3 and 6. Hills and detours take their share.">Rings: walk at best</span>}
          {covered.length > 0 && <span class="chip" title="Dashed: under cover. The map shows what is on top.">Dashed: under cover</span>}
        </div>
        {wet && <p class="map-hint" role="status">That is water. Tap on land.</p>}
      </div>
      <figcaption>
        {world.teams.map((t) => (
          <span key={String(t.id)} class={`legend team${t.colour}`}>
            <svg viewBox="-12 -12 24 24" aria-hidden="true"><path d={teamShape(t.colour, 8)} /></svg>{t.name}{t.yours ? " (you)" : ""}
          </span>
        ))}
      </figcaption>
    </figure>
  );
}

/** Our target: a dashed ring with four ticks, never a team colour on its own. */
const Crosshair = ({ r }: { r: number }) => (
  <g class="aim">
    <circle r={r * 2} stroke-width={r / 3} stroke-dasharray={`${r * .9} ${r * .55}`} />
    <path d={`M${-r * 2.7} 0h${r * .9}M${r * 1.8} 0h${r * .9}M0 ${-r * 2.7}v${r * .9}M0 ${r * 1.8}v${r * .9}`} stroke-width={r / 3} />
  </g>
);

function Thing({ t, r }: { t: View["things"][number]; r: number }) {
  return (
    <g class={`thing ${t.kind}`} data-thing={t.kind} style={{ transform: `translate(${t.x}px, ${t.z}px)` }}>
      {/* A crate: planks and a brace, seen from above. */}
      {t.kind === "crate" ? <><path class="box" d={`M${-r} ${-r}h${2 * r}v${2 * r}h${-2 * r}z`} stroke-width={r / 4} />
        <path class="planks" d={`M${-r * .62} ${-r * .62}h${r * 1.24}v${r * 1.24}h${-r * 1.24}zM${-r * .62} ${r * .62}L${r * .62} ${-r * .62}`} stroke-width={r / 5} /></>
        // A mine: a small grey disc with an orange fuse. No ring and never a team colour, so it is not read as a target.
        : t.kind === "mine" ? <><path class="fuse" d={`M0 ${-r * .5}q${r * .15} ${-r * .5} ${r * .55} ${-r * .6}`} stroke-width={r / 5} /><circle class="mine-body" r={r * 0.5} stroke-width={r / 6} /></>
        // A shell in the air: a lit cartoon shell.
        : t.kind === "shot" ? <Bomb cx={0} cy={0} r={r * 0.75} lit />
        : <circle r={r * 0.6} stroke-width={r / 3} />}
    </g>
  );
}

const BOOM_MS = 900;

/** Each explosion flashes once as a comic burst, where and as big as the blast was, and is gone. */
export function Booms({ booms, r }: { booms: Boom[]; r: number }) {
  const [, redraw] = useState(0);
  const live = booms.filter((b) => Date.now() - b.at < BOOM_MS);
  useEffect(() => {
    if (!booms.length) return;
    const t = setTimeout(() => redraw((n) => n + 1), Math.max(0, booms[booms.length - 1]!.at + BOOM_MS - Date.now()) + 20);
    return () => clearTimeout(t);
  }, [booms]);
  return (
    <>
      {live.map((b) => (
        <g key={b.n} class="boom" data-boom transform={`translate(${b.x} ${b.z})`}>
          <path class="outer" d={burstPath(0, 0, Math.max(b.r, r * 2.5), Math.max(b.r, r * 2.5) * .62, 12)} stroke-width={r / 3} />
          <path class="inner" d={burstPath(0, 0, Math.max(b.r, r * 2.5) * .66, Math.max(b.r, r * 2.5) * .42, 10)} />
        </g>
      ))}
    </>
  );
}

/** The land as a picture for the map, redrawn when it or the water changes. */
export function useLandImage(land: Terrain | null, water: number | null): string | null {
  return useMemo(() => {
    if (!land) return null;
    const { width, height, rgba } = picture(land, water);
    const canvas = document.createElement("canvas");
    canvas.width = width;
    canvas.height = height;
    canvas.getContext("2d")!.putImageData(new ImageData(rgba, width, height), 0, 0);
    return canvas.toDataURL();
  }, [land, water]);
}
