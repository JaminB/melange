// The brain bit: the chess board. Only the moves the PC sent can be chosen. The chosen move is drawn as an arrow and
// said in words, so "Play it!" is a real confirmation. There is no clock here: the banner's is the one clock.
import { useEffect, useState } from "preact/hooks";
import { bestWords, FILES, moveWords, movesBetween, PIECE_NAME, pieces, squares, targetsFrom, whiteToMove } from "../app/chess";
import { gradedFor } from "../app/plan";
import { cpuName, levelName } from "../app/text";
import type { View, Warm } from "../app/session";
import { bestLine } from "../app/text";
import { WeaponIcon } from "./WeaponIcon";

// Filled glyphs for both sides, coloured by style; U+FE0E keeps phones from drawing them as pictures.
const GLYPH: Record<string, string> = { k: "♚", q: "♛", r: "♜", b: "♝", n: "♞", p: "♟" };
const glyph = (p: string) => GLYPH[p.toLowerCase()] + "︎";

/** `stakes`: what the move powers, in one line. `waiting`: Play it was tapped and the plan is still on its way. */
export function PuzzleBoard({ view, stakes, shooting, onPlay, waiting, warm }: { view: View; stakes: string; shooting: unknown; onPlay(uci: string): void; waiting: boolean; warm?: Warm }) {
  const puzzle = warm?.puzzle ?? view.puzzle!;
  const [from, setFrom] = useState<string | null>(null);
  const [to, setTo] = useState<string | null>(null);
  const [move, setMove] = useState<string | null>(null);
  useEffect(() => { setFrom(null); setTo(null); setMove(null); }, [puzzle.turn, puzzle.puzzle, puzzle.fen]);

  const white = whiteToMove(puzzle.fen);
  const board = pieces(puzzle.fen);
  // A warm-up has its own answer and grade; a turn's puzzle has the turn's.
  const level = warm ? warm.graded?.level ?? null : gradedFor(view.graded, puzzle.turn);
  const answer = warm ? warm.answer : view.answer?.message.turn === puzzle.turn ? view.answer : null;
  // What the best move was and what the answer gave up: only once graded, and only from a PC that says.
  const known = warm ? warm.graded : view.graded?.turn === puzzle.turn && view.graded.best !== undefined ? { best: view.graded.best, gave: view.graded.gave ?? 0 } : null;
  const best = level !== null && known ? known : null;
  const locked = level !== null || (answer !== null && answer.ok !== false) || waiting;
  const dots = from && !locked ? targetsFrom(puzzle.moves, from) : new Set<string>();
  const choices = from && to ? movesBetween(puzzle.moves, from, to) : [];
  const shown = answer && answer.ok !== false ? String(answer.message.uci) : move;
  const order = squares(white);

  const tap = (sq: string) => {
    if (locked) return;
    if (from && dots.has(sq)) {
      const found = movesBetween(puzzle.moves, from, sq);
      setTo(sq);
      // The same square again keeps the piece a promotion was given.
      setMove(found.length === 1 ? found[0] : sq === to && move && found.includes(move) ? move : null);
    } else {
      setFrom(puzzle.moves.some((m) => m.startsWith(sq)) ? sq : null);
      setTo(null);
      setMove(null);
    }
  };
  // The arrow, in the board's own 8x8 units.
  const cell = (sq: string) => {
    const i = order.indexOf(sq);
    return [(i % 8) + 0.5, Math.floor(i / 8) + 0.5] as const;
  };
  const arrow = shown && shown.length >= 4 ? [cell(shown.slice(0, 2)), cell(shown.slice(2, 4))] : null;
  // The second arrow, in another colour, when the best move was not the one played.
  const bestArrow = best && best.best !== shown ? [cell(best.best.slice(0, 2)), cell(best.best.slice(2, 4))] : null;

  return (
    <section data-screen="puzzle" data-side={white ? "white" : "black"} data-busy={!locked || undefined}>
      {warm
        ? <p class="stakes" data-hint="stakes">{stakes}</p>
        : <p class="stakes" data-hint="stakes">{shooting !== null && <WeaponIcon view={view} id={shooting} size={24} />} {stakes} <b>Your move sets how well it's done.</b></p>}
      <div class="row chips-row">
        <span class="chip">You play <b>{white ? "White" : "Black"}</b> {white ? "♔" : "♚"}</span>
        <span class="chip">Find the strongest move</span>
      </div>
      <div class="board">
        {order.map((sq) => {
          const p = board.get(sq);
          const dark = (FILES.indexOf(sq[0]!) + +sq[1]!) % 2 === 1;
          const marked = sq === from || sq === to || (shown !== null && (shown.startsWith(sq) || shown.slice(2, 4) === sq));
          return (
            <button key={sq} data-square={sq} class={`${dark ? "dark" : "light"}${marked ? " marked" : ""}${dots.has(sq) ? " dot" : ""}`}
              aria-label={p ? `${sq} ${p === p.toUpperCase() ? "white" : "black"} ${PIECE_NAME[p.toLowerCase()]}` : sq} onClick={() => tap(sq)}>
              {p && <span class={p === p.toUpperCase() ? "w" : "b"}>{glyph(p)}</span>}
            </button>
          );
        })}
        {arrow && (
          <svg class="arrow" viewBox="0 0 8 8" aria-hidden="true">
            <defs><marker id="head" viewBox="0 0 4 4" refX="2" refY="2" markerWidth="3" markerHeight="3" orient="auto"><path d="M0 0L4 2L0 4z" /></marker></defs>
            <line x1={arrow[0][0]} y1={arrow[0][1]} x2={arrow[1][0]} y2={arrow[1][1]} marker-end="url(#head)" />
          </svg>
        )}
        {bestArrow && (
          <svg class="arrow best" data-best={best!.best} viewBox="0 0 8 8" aria-hidden="true">
            <defs><marker id="head-best" viewBox="0 0 4 4" refX="2" refY="2" markerWidth="3" markerHeight="3" orient="auto"><path d="M0 0L4 2L0 4z" /></marker></defs>
            <line x1={bestArrow[0][0]} y1={bestArrow[0][1]} x2={bestArrow[1][0]} y2={bestArrow[1][1]} marker-end="url(#head-best)" />
          </svg>
        )}
      </div>
      {choices.length > 1 && !locked && (
        <div class="promote" role="group" aria-label="Choose the new piece">
          <span>Turn your pawn into:</span>
          {choices.map((m) => (
            <button key={m} data-promote={m[4]} aria-pressed={move === m} onClick={() => setMove(m)}>
              <span class="big">{glyph(m[4]!)}</span> {PIECE_NAME[m[4]!]}
            </button>
          ))}
        </div>
      )}
      <p class="move-words" aria-live="polite">{shown ? moveWords(puzzle.fen, shown) : "Tap a piece, then where it goes."}</p>
      {level === null && !(answer && answer.ok !== false) && (
        <button class="primary" data-action="play" disabled={!move || waiting} aria-busy={waiting} onClick={() => move && onPlay(move)}>
          {waiting ? <><span class="spin" aria-hidden="true" /> Saving your plan…</> : "Play it!"}
        </button>
      )}
      {answer?.ok === false && <p class="error" role="alert">{answer.text}</p>}
      {level !== null
        ? <p class="card big-note" data-graded={level}>{warm
          ? (level === 0 ? <>Below zero! <b>In a match your worm would blow itself up.</b></> : <>In a match your worm would play at <b>level {level}: {levelName(level)}</b></>)
          : level === 0 ? <>Uh-oh. <b>Below zero: your worm is about to self-destruct</b></> : <>Your worm plays at <b>level {level}: {levelName(level)}</b></>} <small>({cpuName(level)})</small></p>
        : answer && answer.ok !== false ? <p class="note" role="status">{answer.ok ? "Move received. Waiting for your level…" : "Sending your move…"}</p>
        : <p class="note foot">{warm ? "Just practice: nothing here counts for a match." : "Not sure? Any move is fine; better moves aim better."}</p>}
      {best && <p class="best-line" data-best-line role="status">{bestLine(bestWords(puzzle.fen, puzzle.moves, best.best), best.gave)}</p>}
    </section>
  );
}
