// Warm up: a puzzle for practice, from home, with no match. It is not a turn's puzzle, uses none of the match's, and keeps
// nothing: no count, no streak, no goal. The PC grades it like any answer and shows the best move.
import type { Session, View } from "../app/session";
import { PuzzleBoard } from "./Puzzle";

export function WarmUp({ session, view }: { session: Session; view: View }) {
  const warm = view.warm!;
  const refused = warm.ask?.ok === false ? warm.ask : null;
  return (
    <section class="card warmup" data-screen="warmup" aria-label="Warm up">
      <div class="row">
        <h2 class="grow">Warm up</h2>
        <button class="quiet" data-action="warm-done" onClick={() => session.warmClose()}>Done</button>
      </div>
      {warm.puzzle ? (
        <>
          <PuzzleBoard view={view} warm={warm} shooting={null} waiting={false} stakes="Practice puzzle: nothing is at stake." onPlay={(uci) => session.warmAnswer(uci)} />
          {warm.graded && <button class="primary" data-action="warm-another" onClick={() => session.warmUp()}>Another</button>}
        </>
      ) : refused ? (
        <>
          <p class="error" role="alert" data-warm="refused">{refused.text}</p>
          <button data-action="warm-another" onClick={() => session.warmUp()}>Try again</button>
        </>
      ) : <p class="note" role="status" data-warm="asking"><span class="spin" aria-hidden="true" /> Getting a puzzle…</p>}
    </section>
  );
}
