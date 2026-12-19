// The look of the two ways to play together: a phone party (one PC, a phone for everybody) and a network game (a PC each).
// A colour, an emblem and a striped head for each, and what both have in common: the seats, the cards, "Here we go!".
import type { ComponentChildren } from "preact";
import type { Person, TableCard } from "../app/messages";
import { eachWords, mapWords, matchWords, PARTY, START, WAY } from "../app/text";
import { INK, Lettering } from "../juice/Art";
import { needsInstall } from "./Install";
import { teamShape } from "./MapToken";

export type Way = "party" | "net";
export interface GridSeat {
  key: string;
  name: string;
  ticket: string;
  /** Which shape and colour: 0 the host, then by the place in the list. */
  place: number;
  tone?: "ready" | "door" | "off";
  onTap?(): void;
  /** Beside the name's button, not in it: another small button, say. */
  more?: ComponentChildren;
  /** Attributes of the seat, for the tests. */
  marks?: Record<`data-${string}`, string>;
}

/** One screen with phones round it, or two screens joined. */
export function Emblem({ way }: { way: Way }) {
  return (
    <svg class="way-emblem" viewBox="0 0 62 50" aria-hidden="true">
      {way === "party" ? (
        <>
          <rect x="13" y="4" width="36" height="24" rx="4" fill="#fff" /><rect x="18" y="9" width="26" height="14" rx="2" fill="#ffd92e" />
          <path d="M26 28v5h10v-5M22 34h18" fill="none" />
          <rect x="2" y="30" width="11" height="18" rx="3" fill="#ef3e46" /><rect x="49" y="30" width="11" height="18" rx="3" fill="#2f7fe8" />
          <path d="M8 26c1-5 2-8 5-10M54 26c-1-5-2-8-5-10" fill="none" stroke-dasharray="1 5" />
        </>
      ) : (
        <>
          <rect x="2" y="6" width="24" height="17" rx="3.5" fill="#fff" /><rect x="6" y="10" width="16" height="9" rx="1.5" fill="#ffd92e" /><path d="M10 23v4h8v-4M7 28h14" fill="none" />
          <rect x="36" y="20" width="24" height="17" rx="3.5" fill="#fff" /><rect x="40" y="24" width="16" height="9" rx="1.5" fill="#5fd038" /><path d="M44 37v4h8v-4M41 42h14" fill="none" />
          <path d="M27 12c8 0 15 2 19 7" fill="none" stroke-dasharray="1 5" />
        </>
      )}
    </svg>
  );
}

/** The striped top of a card (`class="card way-card"`, with the rest in a `way-in`). `name`: else the way's own. `count`: "2 of 4". */
export function Head({ way, kick, name, count }: { way: Way; kick: string; name?: string; count?: string }) {
  return (
    <div class={`way-head ${way}`} data-way={way}>
      <Emblem way={way} />
      <h1><small class="way-kick">{kick}</small> <span class="way-name">{name ?? WAY[way]}</span></h1>
      {count && <span class="way-count">{count}</span>}
    </div>
  );
}

/** Somebody's shape and colour, the same on every phone. */
const Token = ({ place, size }: { place: number; size: number }) => (
  <svg class={`way-token team${place & 3}`} viewBox="-16 -16 32 32" width={size} height={size} aria-hidden="true"><path d={teamShape(place, 10)} /></svg>
);

/** The seats, two by two: four, unless `max` says else. `empty`: what the first empty one offers. */
export function SeatGrid({ seats, empty, max = 4 }: { seats: GridSeat[]; empty?: ComponentChildren; max?: number }) {
  return (
    <ul class="way-seats">
      {seats.map((s) => {
        const inside = <><Token place={s.place} size={40} /><b>{s.name}</b><span class={`way-ticket${s.tone === "ready" ? " on" : ""}`}>{s.ticket}</span></>;
        return (
          <li key={s.key} class={`way-seat ${s.tone ?? ""}`} data-place={s.place} data-tone={s.tone ?? ""} {...s.marks}>
            {s.onTap ? <button class="way-sit" onClick={s.onTap}>{inside}</button> : <div class="way-sit">{inside}</div>}
            {s.more}
          </li>
        );
      })}
      {Array.from({ length: Math.max(0, max - seats.length) }, (_, i) => (
        <li key={`empty-${i}`} class="way-seat empty"><span>{PARTY.empty}</span>{i === 0 && empty}</li>
      ))}
    </ul>
  );
}

const LANDS = [
  ["M0 34V22c12-10 22-8 30-2s18 6 28-4 28-8 42 6v12z", "#5fd038"],
  ["M0 34V26h18V12h20v10h22V8h16v16h24v10z", "#d9963f"],
  ["M0 34V18c10 2 14 10 24 10s10-14 26-14 14 12 26 12 14-8 24-10v18z", "#cfc6dd"],
] as const;
/** Not the map's real shape, which nobody knows here, but always the same one for the same map. */
function Land({ map }: { map: string }) {
  const [d, fill] = LANDS[map ? [...map].reduce((n, c) => (n * 31 + c.codePointAt(0)!) >>> 0, 7) % 2 : 2]!;
  return <svg class="way-land" viewBox="0 0 100 34" preserveAspectRatio="none" aria-hidden="true"><path d={d} fill={fill} stroke={INK} stroke-width="2" /></svg>;
}

/** The dealt matches. `dots`: for each card, the places of those who would like it. */
export function DealCards({ cards, pick, dots, onPick }: { cards: TableCard[]; pick: number; dots: number[][]; onPick?(card: number): void }) {
  return (
    <div class="way-deal" role="group">
      {cards.map((c, i) => (
        <button key={i} type="button" data-action={`wish-${i}`} aria-pressed={pick === i} disabled={!onPick} onClick={() => onPick?.(i)}>
          <Land map={c.map} />
          <span class="way-map">{mapWords(c.map)}</span>
          <small>{eachWords(c.worms)}</small>
          {c.mode && <small>{c.mode}</small>}
          <span class="way-votes" data-votes={dots[i]?.length ?? 0}>{(dots[i] ?? []).map((p) => <Token key={p} place={p} size={17} />)}</span>
        </button>
      ))}
    </div>
  );
}

/** "Here we go!", on every phone while the game loads. */
export function StartCard({ people, match }: { people: Person[]; match: TableCard | null }) {
  return (
    <div data-screen="starting">
      <section class="card way-start center">
        <svg class="way-burst" viewBox="0 0 150 110" aria-hidden="true">
          <path d="M75 4l12 22 22-14-4 26 28 0-20 18 22 16-27 4 8 26-24-12-17 18-9-24-25 12 7-26-27-6 22-15L24 30l27 2-3-26 20 18z" fill="#ff7a1a" stroke={INK} stroke-width="3" stroke-linejoin="round" />
          <Lettering x={76} y={56} word="GO!" width={64} max={26} />
        </svg>
        <h1>{START.title}</h1>
        {match && <p><b>{mapWords(match.map)}</b>{match.mode ? ` · ${match.mode}` : ""} · {matchWords(match)}</p>}
      </section>
      <section class="card">
        <h2>{START.who}</h2>
        <ul class="way-who">
          {people.flatMap((p, place) => (p.plays ? [
            <li key={place} class={p.you ? "you" : ""}>
              <Token place={place} size={30} /><b>{p.you ? PARTY.you : p.label || PARTY.host}</b>{p.you && <span class="way-ticket">{START.you}</span>}
            </li>,
          ] : []))}
        </ul>
        <div class="way-loading"><div class="spinner" aria-hidden="true" /><p>{START.loading}{needsInstall() ? ` ${START.keep}` : ""}</p></div>
      </section>
    </div>
  );
}

