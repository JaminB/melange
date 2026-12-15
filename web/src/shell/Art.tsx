// Our own comic props (docs/theme.md): explosions with burst lettering, round shells with fuses, smoke, crates on
// parachutes, a megaphone. Things, never characters: no faces, no figures. Plain SVG in the theme's colours with fixed
// values, so the same drawing works as an icon file. A copy of the phone app's web/phone/src/juice/Art.tsx (web/phone is
// its own bundle): change both. AppIcon is the brand mark; res/melange-icon.svg and app/favicon.svg are drawn from it
// (web/phone/test/make-icons.mjs).
import type { ComponentChildren } from "preact";

export const INK = "#2a1a3a";
/** Team colours, in the game's order (docs/theme.md). */
export const TEAM = ["#ef3e46", "#2f7fe8", "#2fae3a", "#e8a800"];
const BOOM = "#ff7a1a", ZING = "#ffd92e", RED = "#e8323c", SKY = "#35a7ff", GRASS = "#5fd038";
const SHELL = "#3d3357", STEEL = "#b9c4cf", ROPE = "#e0a36a", WOOD = "#d9963f", WOOD_DEEP = "#8a5226";
const SMOKE = "#f4f1fa", SMOKE_DEEP = "#cfc6dd";
const FACE = "'Lilita One', 'Arial Rounded MT Bold', system-ui, sans-serif";

const f = (n: number) => +n.toFixed(1);

/** A comic explosion's outline round (cx, cy): `n` spikes, uneven like a hand-drawn one but the same every time. */
export function burstPath(cx: number, cy: number, ro: number, ri: number, n = 12, sx = 1): string {
  const pts: string[] = [];
  for (let i = 0; i < n * 2; i++) {
    const a = (Math.PI * i) / n - Math.PI / 2;
    const r = i % 2 ? ri * (0.92 + ((i * 5) % 3) * 0.05) : ro * (0.84 + ((i * 7) % 5) * 0.045);
    pts.push(`${f(cx + Math.cos(a) * r * sx)} ${f(cy + Math.sin(a) * r)}`);
  }
  return `M${pts.join("L")}Z`;
}

export type Tone = "hot" | "warm" | "cool";
const TONES: Record<Tone, [string, string]> = { hot: [RED, ZING], warm: [BOOM, ZING], cool: [SMOKE_DEEP, SMOKE] };

/** Comic lettering: white, a thick ink outline and a hard ink shadow. A "\n" starts a second line. */
export function Lettering({ x, y, word, width, max, tilt = 0 }: { x: number; y: number; word: string; width: number; max: number; tilt?: number }) {
  const lines = word.split("\n");
  const longest = Math.max(3, ...lines.map((l) => l.length));
  const fs = f(Math.min(lines.length > 1 ? max * 0.78 : max, width / (longest * 0.56)));
  const top = y - ((lines.length - 1) * fs * 0.92) / 2 + fs * 0.36;
  const text = (dx: number, dy: number, fill: string, stroke: boolean) => (
    <text x={x + dx} y={top + dy} font-size={fs} font-family={FACE} text-anchor="middle" fill={fill}
      stroke={stroke ? INK : "none"} stroke-width={f(fs * 0.17)} stroke-linejoin="round" paint-order="stroke">
      {lines.map((l, i) => <tspan key={i} x={x + dx} dy={i ? f(fs * 0.92) : 0}>{l}</tspan>)}
    </text>
  );
  return <g class="word" transform={tilt ? `rotate(${tilt} ${x} ${y})` : undefined}>{text(0, f(fs * 0.09), INK, true)}{text(0, 0, "#fff", true)}</g>;
}

/** A spiky explosion with a word on it. */
export function BurstShape({ cx, cy, rx, ry, word, tone = "warm", tilt = -6, n = 14 }: { cx: number; cy: number; rx: number; ry: number; word?: string; tone?: Tone; tilt?: number; n?: number }) {
  const [outer, inner] = TONES[tone];
  return (
    <g transform={`rotate(${tilt} ${cx} ${cy})`}>
      <path d={burstPath(cx, cy + ry * 0.06, ry, ry * 0.66, n, rx / ry)} fill={INK} />
      <path d={burstPath(cx, cy, ry, ry * 0.66, n, rx / ry)} fill={outer} stroke={INK} stroke-width={f(ry * 0.06)} stroke-linejoin="round" />
      <path d={burstPath(cx, cy, ry * 0.74, ry * 0.52, n - 2, rx / ry)} fill={inner} />
      {word && <Lettering x={cx} y={cy} word={word} width={rx * 1.25} max={ry * 0.62} />}
    </g>
  );
}

/** A burst on its own, for the reveal and the win. */
export function Burst({ word, size = 160, tone = "warm", tilt = -6, cls = "" }: { word?: string; size?: number; tone?: Tone; tilt?: number; cls?: string }) {
  return (
    <svg class={`art burst ${cls}`} data-tone={tone} viewBox="0 0 160 120" width={size} height={f(size * 0.75)} aria-hidden="true">
      <BurstShape cx={80} cy={60} rx={74} ry={54} word={word} tone={tone} tilt={tilt} />
    </svg>
  );
}

/** A spark: a small yellow star on a lit fuse. */
export function Spark({ x, y, r }: { x: number; y: number; r: number }) {
  return (
    // The flicker animates the inner group: a CSS transform would replace the outer one's translate.
    <g transform={`translate(${f(x)} ${f(y)})`}>
      <g class="spark">
        <path d={burstPath(0, 0, r, r * 0.42, 8)} fill={ZING} stroke={BOOM} stroke-width={f(r * 0.2)} stroke-linejoin="round" />
        <circle r={f(r * 0.24)} fill="#fff" />
      </g>
    </g>
  );
}

/** A round cartoon shell: a dark ball, a steel cap and a rope fuse, lit or not. */
export function Bomb({ cx, cy, r, lit = false, tilt = 0, line = r * 0.13 }: { cx: number; cy: number; r: number; lit?: boolean; tilt?: number; line?: number }) {
  const k = Math.SQRT1_2;
  const sx = cx + r * 0.84, sy = cy - r * 0.84;   // where the fuse leaves the cap
  const ex = sx + r * 0.5, ey = sy - r * 0.62;
  const fuse = `M${f(sx)} ${f(sy)}c${f(r * 0.12)} ${f(-r * 0.3)} ${f(r * 0.5)} ${f(-r * 0.2)} ${f(r * 0.5)} ${f(-r * 0.62)}`;
  return (
    <g class="bomb" transform={tilt ? `rotate(${tilt} ${cx} ${cy})` : undefined} stroke-linecap="round" stroke-linejoin="round">
      <path d={fuse} fill="none" stroke={INK} stroke-width={f(r * 0.24)} />
      <path d={fuse} fill="none" stroke={ROPE} stroke-width={f(r * 0.11)} />
      <circle cx={cx} cy={cy} r={r} fill={SHELL} stroke={INK} stroke-width={f(line)} />
      <path d={`M${f(cx - r * 0.62)} ${f(cy - r * 0.05)}a${f(r * 0.62)} ${f(r * 0.62)} 0 0 1 ${f(r * 0.5)} ${f(-r * 0.55)}`} fill="none" stroke="#fff" stroke-width={f(r * 0.16)} opacity=".6" />
      <rect x={f(cx + r * k - r * 0.3)} y={f(cy - r * k - r * 0.2)} width={f(r * 0.6)} height={f(r * 0.4)} rx={f(r * 0.08)}
        transform={`rotate(45 ${f(cx + r * k)} ${f(cy - r * k)})`} fill={STEEL} stroke={INK} stroke-width={f(line * 0.85)} />
      {lit && <Spark x={ex} y={ey} r={r * 0.42} />}
    </g>
  );
}

/** A cloud of smoke: puffs with one ink outline round all of them. */
export function Puffs({ at }: { at: [number, number, number][] }) {
  return (
    <g class="smoke">
      {at.map(([x, y, r], i) => <circle key={`o${i}`} cx={x} cy={y} r={r} fill={INK} stroke={INK} stroke-width="6" />)}
      {at.map(([x, y, r], i) => <circle key={`f${i}`} cx={x} cy={y} r={r} fill={SMOKE} />)}
      {at.map(([x, y, r], i) => <circle key={`s${i}`} cx={x + r * 0.25} cy={y + r * 0.3} r={r * 0.62} fill={SMOKE_DEEP} opacity=".55" />)}
    </g>
  );
}

/** A wooden crate, its top left at (x, y), `w` across. */
export function Crate({ x, y, w }: { x: number; y: number; w: number }) {
  const i = w * 0.15;
  return (
    <g class="crate" stroke-linejoin="round" stroke-linecap="round">
      <rect x={x} y={y} width={w} height={w} rx={f(w * 0.08)} fill={WOOD} stroke={INK} stroke-width={f(w * 0.08)} />
      <rect x={f(x + i)} y={f(y + i)} width={f(w - 2 * i)} height={f(w - 2 * i)} fill="none" stroke={WOOD_DEEP} stroke-width={f(w * 0.06)} />
      <path d={`M${f(x + i)} ${f(y + w - i)}L${f(x + w - i)} ${f(y + i)}`} stroke={WOOD_DEEP} stroke-width={f(w * 0.09)} />
    </g>
  );
}

/** A crate hanging from a striped parachute; (cx, top) is the top of the canopy. */
export function Parachute({ cx, top, w, crate }: { cx: number; top: number; w: number; crate: number }) {
  const half = w / 2, h = w * 0.42, base = top + h;
  const xs = [-1, -0.5, 0, 0.5, 1].map((k) => cx + k * half);
  const gores = xs.slice(0, -1).map((a, i) => {
    const b = xs[i + 1]!;
    const ca = cx + (a - cx) * 1.05, cb = cx + (b - cx) * 1.05;
    return `M${f(cx)} ${f(top)}Q${f(ca)} ${f(top)} ${f(a)} ${f(base)}q${f((b - a) / 2)} ${f(-h * 0.28)} ${f(b - a)} 0Q${f(cb)} ${f(top)} ${f(cx)} ${f(top)}Z`;
  });
  const cy = base + w * 0.42;
  return (
    <g class="chute">
      <path d={`M${f(xs[0]!)} ${f(base)}L${f(cx - crate * 0.42)} ${f(cy)}M${f(cx)} ${f(base - h * 0.14)}L${f(cx)} ${f(cy)}M${f(xs[4]!)} ${f(base)}L${f(cx + crate * 0.42)} ${f(cy)}`}
        stroke={INK} stroke-width={f(w * 0.025)} fill="none" />
      {gores.map((d, i) => <path key={i} d={d} fill={i % 2 ? "#fff" : RED} stroke={INK} stroke-width={f(w * 0.04)} stroke-linejoin="round" />)}
      <Crate x={cx - crate / 2} y={cy} w={crate} />
    </g>
  );
}

/** The announcer's megaphone, small, for the sign in the header. */
export function Megaphone({ size = 30 }: { size?: number }) {
  return (
    <svg class="art horn" viewBox="0 0 32 32" width={size} height={size} aria-hidden="true">
      <g stroke={INK} stroke-width="2.4" stroke-linejoin="round" stroke-linecap="round">
        <path d="M9 19l2 8h4l-1.5-7" fill={STEEL} />
        <path d="M3 12h6l13-7v22l-13-7H3z" fill={BOOM} />
        <path d="M3 12v8" fill="none" />
        <path d="M25 11q2.5 5 0 10M28 8q4.5 8 0 16" fill="none" />
      </g>
    </svg>
  );
}

export type Kind = "shell" | "fuse" | "dud" | "boom" | "party" | "smoke" | "crate" | "walk" | "aim" | "brain";

/** A picture for a screen (the clubhouse, an invite, the turn's three steps), in a 120 square. */
export function Picture({ kind, size = 96, word }: { kind: Kind; size?: number; word?: string }) {
  return (
    <svg class={`art art-${kind}`} data-art={kind} viewBox="0 0 120 120" width={size} height={size} aria-hidden="true">
      {SCENES[kind](word)}
    </svg>
  );
}

const shadow = (cx: number, w: number) => <ellipse cx={cx} cy="110" rx={w} ry="5" fill={INK} opacity=".18" />;
const confetti = (
  <g stroke={INK} stroke-width="1.6">
    <rect x="8" y="20" width="9" height="5" fill={SKY} transform="rotate(-30 12 22)" /><rect x="100" y="16" width="9" height="5" fill={GRASS} transform="rotate(25 104 18)" />
    <rect x="6" y="88" width="8" height="5" fill={ZING} transform="rotate(20 10 90)" /><rect x="104" y="92" width="8" height="5" fill={RED} transform="rotate(-25 108 94)" />
    <path d={burstPath(100, 46, 6, 2.6, 5)} fill={ZING} /><path d={burstPath(16, 56, 5, 2.2, 5)} fill="#fff" />
  </g>
);

const SCENES: Record<Kind, (word?: string) => ComponentChildren> = {
  shell: () => <>{shadow(56, 30)}<Bomb cx={54} cy={72} r={32} /></>,
  fuse: () => (
    <>{shadow(56, 30)}<Bomb cx={52} cy={74} r={30} lit />
      <path d="M96 22l8 -6M100 34l10 -2M86 14l2 -9" stroke={BOOM} stroke-width="4" stroke-linecap="round" /></>
  ),
  dud: () => (
    <>{shadow(58, 34)}<Bomb cx={58} cy={82} r={26} tilt={80} />
      <path d="M30 74q-8 -10 0 -18t0 -18" fill="none" stroke={SMOKE_DEEP} stroke-width="5" stroke-linecap="round" />
      <Lettering x={86} y={30} word="zzz" width={44} max={26} tilt={-10} /></>
  ),
  boom: (word) => <BurstShape cx={60} cy={60} rx={58} ry={54} word={word ?? "BOOM!"} tone="warm" />,
  party: (word) => <>{confetti}<BurstShape cx={60} cy={62} rx={50} ry={46} word={word ?? "WOO!"} tone="hot" tilt={5} /></>,
  smoke: () => (
    <>
      <path d="M22 28l-8 -8M98 30l9 -8M60 14v-10" stroke={INK} stroke-width="4" stroke-linecap="round" />
      <Puffs at={[[38, 74, 22], [62, 60, 26], [86, 76, 20], [60, 88, 20]]} />
      <Lettering x={62} y={70} word="OOF!" width={60} max={26} tilt={-8} />
    </>
  ),
  crate: () => <Parachute cx={60} top={6} w={78} crate={38} />,
  walk: () => (
    <>
      <ellipse cx="60" cy="100" rx="56" ry="14" fill={GRASS} stroke={INK} stroke-width="3.5" />
      <path d="M22 96q18 -26 40 -14t22 -6" fill="none" stroke="#fff" stroke-width="5" stroke-dasharray="1 10" stroke-linecap="round" />
      <path d="M84 16v72" stroke={INK} stroke-width="5" stroke-linecap="round" />
      <path d="M86 18h28l-9 11l9 11h-28z" fill={BOOM} stroke={INK} stroke-width="3.5" stroke-linejoin="round" />
      <ellipse cx="84" cy="88" rx="13" ry="5" fill={ZING} stroke={INK} stroke-width="3" />
      <circle cx="20" cy="94" r="13" fill="#fff" stroke={INK} stroke-width="3.5" />
      <text x="20" y="100" font-size="17" font-family={FACE} text-anchor="middle" fill={INK}>1</text>
    </>
  ),
  aim: () => (
    <>
      <circle cx="62" cy="64" r="40" fill="#fff" stroke={INK} stroke-width="4" />
      <circle cx="62" cy="64" r="28" fill={RED} stroke={INK} stroke-width="3" />
      <circle cx="62" cy="64" r="16" fill="#fff" stroke={INK} stroke-width="3" />
      <path d="M62 14v16M62 98v16M12 64h16M96 64h16" stroke={INK} stroke-width="5" stroke-linecap="round" />
      <Bomb cx={28} cy={30} r={14} lit tilt={-20} />
      <path d={burstPath(62, 64, 11, 6, 8)} fill={ZING} stroke={INK} stroke-width="2.5" stroke-linejoin="round" />
    </>
  ),
  brain: () => (
    <>
      <g transform="rotate(-8 58 66)" stroke={INK} stroke-width="3" stroke-linejoin="round">
        <rect x="18" y="28" width="80" height="80" rx="6" fill="#fff1c9" stroke-width="4" />
        <path d="M38 28h20v20h-20zM78 28h20v20h-20zM18 48h20v20h-20zM58 48h20v20h-20zM38 68h20v20h-20zM78 68h20v20h-20zM18 88h20v20h-20zM58 88h20v20h-20z" fill="#6cc04a" stroke-width="0" />
        <rect x="18" y="28" width="80" height="80" rx="6" fill="none" stroke-width="4" />
        <path d="M60 58a8 8 0 1 1 0.1 0zM52 80h16l-3 -14h-10zM48 86h24v-6h-24z" fill="#fff" stroke-width="3" />
      </g>
      <BurstShape cx={96} cy={26} rx={22} ry={20} word="!" tone="hot" n={10} />
    </>
  ),
};

/**
 * The app's icon and brand mark: a lit shell in front of a comic explosion on a patch of sky. `full`: square and edge to
 * edge for the phone's home screen (the picture inside the middle 80%, the safe zone of a maskable icon).
 */
export function AppIcon({ size = 24, full = false }: { size?: number; full?: boolean }) {
  const art = (
    <>
      <path d={burstPath(32, 33, 26, 17, 11)} fill={INK} />
      <path d={burstPath(32, 32, 26, 17, 11)} fill={BOOM} stroke={INK} stroke-width="3" stroke-linejoin="round" />
      <path d={burstPath(32, 32, 18, 12, 9)} fill={ZING} />
      <Bomb cx={28.5} cy={37} r={11.5} lit line={2.6} />
    </>
  );
  return (
    <svg class="app-icon" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width={size} height={size} aria-hidden="true" focusable="false">
      {full ? <><rect width="64" height="64" fill={SKY} /><path d="M0 50q32 -8 64 0v14h-64z" fill="#bfe9ff" /><g transform="translate(32 32) scale(.8) translate(-32 -32)">{art}</g></>
        : <><rect x="2" y="2" width="60" height="60" rx="16" fill={SKY} stroke={INK} stroke-width="4" />{art}</>}
    </svg>
  );
}
