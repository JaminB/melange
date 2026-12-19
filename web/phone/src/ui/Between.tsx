// Between the player's turns: something to watch, nothing to do. Whose go it is and when the player is next, each
// team's health as a race, a short feed of what happened, and one opt-in card to plan the next turn.
import type { MatchSnapshot } from "../app/match";
import { teamShape } from "./MapToken";

const Shape = ({ colour, size = 22 }: { colour: number; size?: number }) => (
  <svg class={`shape team${colour}`} viewBox="-12 -12 24 24" width={size} height={size} aria-hidden="true"><path d={teamShape(colour, 8)} /></svg>
);

export function TurnStrip({ log }: { log: MatchSnapshot }) {
  const teams = log.teams;
  if (!teams.length) return null;
  const byId = new Map(teams.map((t) => [t.id, t]));
  const order = log.order.filter((id) => byId.has(id));
  const top = Math.max(1, ...teams.map((t) => t.max));
  const up = log.upIn === null ? "" : log.upIn === 0 ? "Your go!" : log.upIn === 1 ? "You're up next" : `You're up in ${log.upIn} turns`;
  return (
    <section class="card race" data-card="turn-order" aria-label="Turn order and health">
      <div class="order">
        <ol aria-label="Turn order">
          {order.map((id) => {
            const t = byId.get(id)!;
            return (
              <li key={id} class={`${id === log.current ? "now" : ""}${t.yours ? " you" : ""}`} data-team={t.name} aria-current={id === log.current ? "true" : undefined}>
                <Shape colour={t.colour} size={id === log.current ? 30 : 20} />
              </li>
            );
          })}
        </ol>
        {up && <b class="up" data-up-in={log.upIn}>{up}</b>}
      </div>
      <ul class="bars">
        {teams.map((t) => (
          <li key={t.id} class={`team${t.colour}${t.yours ? " you" : ""}`}>
            <span class="name">{t.name}{t.yours ? " (you)" : ""}</span>
            <span class="bar" aria-label={`${t.hp} health`}><i key={t.hp} style={{ width: `${Math.max(0, (100 * t.hp) / top)}%` }} /></span>
          </li>
        ))}
      </ul>
    </section>
  );
}

const ICON: Record<string, string> = { hit: "✸", out: "☁", crate: "▣", water: "≈" };

/** At most three lines, newest last; it never scrolls the page. */
export function Feed({ log }: { log: MatchSnapshot }) {
  return (
    <section class="card feed" data-card="feed" aria-label="Live from the lawn">
      <h2>Live from the lawn</h2>
      {log.feed.length ? (
        <ul aria-live="polite">
          {log.feed.map((f) => <li key={f.n} class={`feed-${f.kind}`} data-feed={f.kind}><i aria-hidden="true">{ICON[f.kind]}</i>{f.text}</li>)}
        </ul>
      ) : <p class="note">All quiet on the lawn so far.</p>}
    </section>
  );
}

export function PlanAheadCard({ open }: { open(): void }) {
  return (
    <section class="card plan-ahead row" data-card="plan-ahead">
      <span class="grow"><b>Plan your next turn now?</b> <small>It's checked again when your turn starts.</small></span>
      <button data-action="plan-ahead" onClick={open}>Plan ahead</button>
    </section>
  );
}

/** The player's first match, before their first turn: how a turn will go, in three lines. Never during their own turn. */
export function FirstTurnHints({ close }: { close(): void }) {
  return (
    <section class="card hints" data-card="first-hints">
      <div class="row"><h2 class="grow">Here's how your turn goes</h2><button class="quiet" data-action="close-hints" onClick={close}>Got it</button></div>
      <ol class="rail-hints">
        <li><b>1 Walk</b> Tap the map to set stops, or stay put.</li>
        <li><b>2 Shoot</b> A weapon and a target are picked for you. Change them if you like.</li>
        <li><b>3 Brain</b> A chess puzzle: the better your move, the better your worm aims.</li>
      </ol>
    </section>
  );
}
