// Between turns: "While you were away" in words, and a replay of the last few turns on the map at double speed.
import { useEffect, useMemo, useRef, useState } from "preact/hooks";
import { awayPhrases, awayText, BETWEEN_MS, type ReplayBuffer, type Seen, seenOf, SPEED, timeline, type TurnFrames } from "../app/replay";
import type { View } from "../app/session";
import { WorldMap } from "./Orders";

/** How long the app must have been out of sight before it says what happened meanwhile. */
const AWAY_MS = 2000;
/** After coming back, how long to wait for the PC's news to arrive before comparing. */
const RETURN_MS = 1500;

/**
 * "While you were away": remembers the match as it was last seen with the app on screen and, on coming back after a
 * while, says in words what changed. Words only: nothing is replayed for a phone that was asleep.
 */
export function useAway(view: View): { text: string | null; dismiss(): void } {
  const seen = useRef<Seen | null>(null);
  const hiddenAt = useRef(0);
  const latest = useRef(view);
  latest.current = view;
  const [text, setText] = useState<string | null>(null);
  const shown = () => document.visibilityState === "visible" && latest.current.link === "ready";
  // Keep what was last seen while the app was in view; once hidden (or out of touch) it holds still.
  useEffect(() => {
    if (view.world && shown() && !hiddenAt.current) seen.current = seenOf(view.world);
    if (!shown() && !hiddenAt.current) hiddenAt.current = Date.now();
  }, [view]);
  useEffect(() => {
    let wait: ReturnType<typeof setTimeout> | undefined;
    const back = (tries = 0) => {
      const v = latest.current;
      if (!hiddenAt.current) return;
      if (!shown() || !v.world) {
        if (tries < 10) wait = setTimeout(() => back(tries + 1), RETURN_MS);
        return;
      }
      const long = Date.now() - hiddenAt.current >= AWAY_MS;
      hiddenAt.current = 0;
      const before = seen.current;
      seen.current = seenOf(v.world);
      if (long && before) setText(awayText(awayPhrases(before, v.world)));
    };
    const soon = () => { clearTimeout(wait); wait = setTimeout(() => back(), RETURN_MS); };
    const onVisible = () => {
      if (document.visibilityState === "hidden") { if (!hiddenAt.current) hiddenAt.current = Date.now(); return; }
      soon();
    };
    document.addEventListener("visibilitychange", onVisible);
    // A link that came back counts as a return too.
    const t = setInterval(() => { if (hiddenAt.current && shown()) soon(); }, 2000);
    return () => { document.removeEventListener("visibilitychange", onVisible); clearInterval(t); clearTimeout(wait); };
  }, []);
  return { text, dismiss: () => setText(null) };
}

export function AwayCard({ text, dismiss }: { text: string; dismiss(): void }) {
  return (
    <section class="card away row" data-card="away" role="status">
      <span class="grow">{text}</span>
      <button class="quiet" data-action="close-away" onClick={dismiss}>Got it</button>
    </section>
  );
}

/** The last few turns on the map again, at double speed. Closed, it is one small card. */
export function ReplayCard({ buffer, view }: { buffer: ReplayBuffer; view: View }) {
  const [playing, setPlaying] = useState(false);
  // What there is to play is looked at whenever the view changes, and held still while it plays.
  const fresh = buffer.turns();
  const held = useRef(fresh);
  if (!playing) held.current = fresh;
  const turns = held.current;
  if (!turns.length) return null;
  if (!playing) {
    return (
      <section class="card replay row" data-card="replay">
        <span class="grow"><b>Missed something?</b> <small>The last {turns.length === 1 ? "turn" : `${turns.length} turns`}, again at double speed.</small></span>
        <button data-action="replay" onClick={() => setPlaying(true)}>Replay</button>
      </section>
    );
  }
  return <ReplayPlayer turns={turns} view={view} close={() => setPlaying(false)} />;
}

function ReplayPlayer({ turns, view, close }: { turns: TurnFrames[]; view: View; close(): void }) {
  const line = useMemo(() => timeline(turns), [turns]);
  const [clock, setClock] = useState(0);
  const [round, setRound] = useState(0);   // plays again from the start
  useEffect(() => {
    const from = Date.now();
    setClock(0);
    const t = setInterval(() => {
      const ms = (Date.now() - from) * SPEED;
      setClock(ms);
      if (ms >= line.total) clearInterval(t);   // played out: nothing more to draw until Again
    }, 80);
    return () => clearInterval(t);
  }, [round, line]);
  const at = line.at(clock);
  const last = turns.at(-1)!;
  const frame = at?.frame ?? last.frames.at(-1)!;
  const into = at?.into ?? 0;
  const shown = useMemo(() => {
    // Booms flash for a moment of real time, as they do live.
    const booms = (at ? turns[at.turn]!.frames : []).filter((f) => f.t <= into && into - f.t < 900 * SPEED)
      .flatMap((f) => f.booms.map((b) => ({ ...b, at: Date.now() - (into - f.t) / SPEED })));
    return { ...view, world: frame.world, things: frame.shots, booms, turn: null, options: null } as View;
  }, [frame, clock]);
  const label = (at ? turns[at.turn]! : last).label;
  return (
    <section class="card replay playing" data-card="replay" data-replaying={at ? "on" : "done"} aria-label="Replay">
      <div class="row">
        <h2 class="grow">Replay <small>{at ? `turn ${at.turn + 1} of ${turns.length}` : "that was it"}{label ? ` · ${label}` : ""}</small></h2>
        <button class="quiet" data-action="replay-again" onClick={() => setRound(round + 1)}>Again</button>
        <button class="quiet" data-action="close-replay" onClick={close}>Close</button>
      </div>
      <div class="replay-map"><WorldMap view={shown} interactive={false} /></div>
      <span class="replay-bar" aria-hidden="true"><i style={{ width: `${Math.min(100, (100 * clock) / Math.max(1, line.total - BETWEEN_MS))}%` }} /></span>
    </section>
  );
}
