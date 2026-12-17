// "Call it": on another team's turn, three big buttons for what the shot will do. Part of the waiting screen. It locks when
// the first shell appears; the score comes from what really happened and goes on the trophy shelf.
import { useEffect, useState } from "preact/hooks";
import { CALL_NAMES, CALLS, type Call, callIt, POINTS } from "../app/callit";

export function CallItCard() {
  const [, redraw] = useState(0);
  useEffect(() => callIt.subscribe(() => redraw((n) => n + 1)), []);
  const { turn, call, locked, last } = callIt.state;
  if (!turn && !last) return null;
  return (
    <section class="card callit" data-card="call-it" data-locked={locked || undefined} aria-label="Call it">
      {turn ? (
        <>
          <div class="row">
            <h2 class="grow">Call it!</h2>
            <small>{locked ? (call ? "Locked in. Here it comes…" : "Too late: the shot is away.") : "Before the shot goes."}</small>
          </div>
          <div class="callit-buttons" role="group" aria-label="What will the shot do?">
            {CALLS.map((c) => (
              <button key={c} data-call={c} aria-pressed={call === c} disabled={locked && call !== c} onClick={() => callIt.choose(c)}>
                {CALL_NAMES[c]}<small>{c === "own" ? `+${POINTS.own}` : `+${POINTS[c]}`}</small>
              </button>
            ))}
          </div>
        </>
      ) : null}
      {last && (
        <p class={`callit-last ${last.right ? "right" : "wrong"}`} data-call-last={last.right ? "right" : "wrong"}>
          {last.right ? `Called it! ${CALL_NAMES[last.outcome]}: +${last.points}.` : `Last call: not this time, it was a ${CALL_NAMES[last.outcome].toLowerCase()}.`}
        </p>
      )}
    </section>
  );
}

export type { Call };
