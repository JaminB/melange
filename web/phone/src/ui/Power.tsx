// Starting and restarting the game on the PC (protocol section 10): one button, and a question before a restart.
import { useEffect, useRef, useState } from "preact/hooks";
import type { Power } from "../app/messages";
import type { Session, View } from "../app/session";
import * as T from "../app/text";

const TITLE: Record<Power["state"], string> = {
  closed: "The game is closed",
  starting: "Starting the game…",
  running: "The game is running",
  unresponsive: "The game is not responding",
  crashed: "The game crashed",
};
export const gameTitle = (state: Power["state"]) => TITLE[state];

/** `quiet`: a small link under a match in progress, not the screen's one button. `second`: there is a better one. */
export function GameControl({ session, view, quiet, second }: { session: Session; view: View; quiet?: boolean; second?: boolean }) {
  // The `game` rev the question was put with (null: not asking): the answer is about that one.
  const [askedAt, setAsking] = useState<number | null>(null);
  const asking = askedAt !== null;
  const game = view.game!;
  const question = useRef<HTMLDivElement>(null);
  const sent = view.power;
  const restart = game.state === "running" || game.state === "unresponsive";
  const allowed = restart ? game.canRestart : game.canStart;
  const waiting = sent?.ok === null;
  useEffect(() => { if (!game.canRestart) setAsking(null); }, [game.canRestart]);
  // Under a match the link is below the orders: the question it opens must be seen, also when its wording grows.
  const warning = T.restartWarning(game.online);
  useEffect(() => { if (asking) question.current?.scrollIntoView({ block: "end" }); }, [asking, warning]);

  if (asking) {
    return (
      <div ref={question} class={quiet ? "card center" : "center"} data-screen="confirm-restart" role="alertdialog">
        <h2>Restart the game on your PC?</h2>
        <p class="big-note">{warning}</p>
        <button class="primary" data-action="confirm-restart" onClick={() => { setAsking(null); session.sendGame("restart", askedAt); }}>Yes, restart it</button>
        <button data-action="cancel-restart" onClick={() => setAsking(null)}>No, leave it</button>
      </div>
    );
  }
  const label = waiting ? "Asking your PC…" : game.state === "starting" ? "Starting…" : restart ? (quiet ? "Restart the game…" : "Restart the game") : "Start the game";
  return (
    <div class="center">
      {sent?.ok === false && <p data-power="refused" role="alert">{sent.text}</p>}
      <button class={quiet || second ? "quiet" : "primary"} data-action="game-power" disabled={!allowed || waiting}
        onClick={() => (restart ? setAsking(game.rev) : session.sendGame("start"))}>{label}</button>
    </div>
  );
}
