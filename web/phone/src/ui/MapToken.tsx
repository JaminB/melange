// A worm on the map is a token, never a figure (docs/theme.md): its team's shape in its team's colour (colour is never
// the only clue), a pointer for the way it faces, a white dot on the player's own, and on the one whose turn it is a
// yellow starburst behind and a bouncing arrow above. Small enough for sixteen on a phone.
import { burstPath } from "../juice/Art";

/** Team 0 circle, 1 diamond, 2 square, 3 triangle (docs/theme.md), about `s` from the middle to the edge. */
export function teamShape(team: number, s: number): string {
  const n = (v: number) => +(v * s).toFixed(2);
  switch (team & 3) {
    case 1: return `M0 ${n(-1.3)}L${n(1.3)} 0L0 ${n(1.3)}L${n(-1.3)} 0z`;
    case 2: return `M${n(-.65)} ${n(-.95)}H${n(.65)}Q${n(.95)} ${n(-.95)} ${n(.95)} ${n(-.65)}V${n(.65)}Q${n(.95)} ${n(.95)} ${n(.65)} ${n(.95)}`
      + `H${n(-.65)}Q${n(-.95)} ${n(.95)} ${n(-.95)} ${n(.65)}V${n(-.65)}Q${n(-.95)} ${n(-.95)} ${n(-.65)} ${n(-.95)}z`;
    case 3: return `M0 ${n(-1.4)}Q${n(.12)} ${n(-1.4)} ${n(.2)} ${n(-1.26)}L${n(1.3)} ${n(.78)}Q${n(1.32)} ${n(.92)} ${n(1.12)} ${n(.92)}`
      + `H${n(-1.12)}Q${n(-1.32)} ${n(.92)} ${n(-1.3)} ${n(.78)}L${n(-.2)} ${n(-1.26)}Q${n(-.12)} ${n(-1.4)} 0 ${n(-1.4)}z`;
    default: return `M${n(-1)} 0a${n(1)} ${n(1)} 0 1 0 ${n(2)} 0a${n(1)} ${n(1)} 0 1 0 ${n(-2)} 0z`;
  }
}

/** How far above the middle the top of a team's shape is, in `s`. */
const TOP = [1, 1.3, .95, 1.4];
/** The active marker's arrow: its tip this far above the shape, and this tall. */
const GAP = .3, ARROW = 1.25;

/** The token, drawn round (0, 0); `a`: the way it faces, in radians on the map. */
export function MapToken({ team, s, a, own, active }: { team: number; s: number; a: number; own: boolean; active: boolean }) {
  const t = team & 3, dx = Math.cos(a), dz = Math.sin(a);
  const mid = t === 3 ? s * .3 : 0;   // a triangle's middle sits low, where it is widest
  const top = -TOP[t]! * s;
  // The pointer: a wedge from under the shape's edge to a tip outside it.
  const tip = 1.75 * s, base = .7 * s, half = .62 * s;
  const px = (along: number, side: number) => `${+(dx * along - dz * side).toFixed(2)} ${+(mid + dz * along + dx * side).toFixed(2)}`;
  const y0 = top - GAP * s, w = .62 * s;
  return (
    <g class="token">
      {active && <path class="active-mark" d={burstPath(0, mid, s * 2.35, s * 1.55, 10)} stroke-width={s * .16} />}
      <path class="pointer" d={`M${px(tip, 0)}L${px(base, half)}L${px(base, -half)}z`} stroke-width={s * .18} />
      <path class="shape" d={teamShape(t, s)} stroke-width={s * (own ? .32 : .2)} />
      <ellipse class="gloss" cx={-s * .36} cy={top * .5 + mid * .5} rx={s * .3} ry={s * .15} transform={`rotate(-35 ${-s * .36} ${top * .5 + mid * .5})`} />
      {own && <circle class="own" cy={mid} r={s * .3} stroke-width={s * .12} />}
      {active && (
        <g class="active-arrow">
          <path d={`M0 ${y0}L${-w * 1.3} ${y0 - w * 1.1}H${-w * .5}V${y0 - ARROW * s}H${w * .5}V${y0 - w * 1.1}H${w * 1.3}z`} stroke-width={s * .18} />
        </g>
      )}
    </g>
  );
}

/** How high above the middle a token reaches, for its label. */
export const reach = (team: number, active: boolean) => TOP[team & 3]! + (active ? GAP + ARROW + .25 : .1);
