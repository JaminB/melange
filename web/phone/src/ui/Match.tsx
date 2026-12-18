// The match: the player's turn as a rail of three steps (Walk, Shoot, Brain) under one clock, and between turns a
// screen to watch with the turn's postcard on top.
import { useEffect, useMemo, useRef, useState } from "preact/hooks";
import { MatchLog } from "../app/match";
import { ReplayBuffer } from "../app/replay";
import { gradedFor } from "../app/plan";
import type { Session, View } from "../app/session";
import { answerClock, GUEST_PC_NEEDS, levelName } from "../app/text";
import { note, noted } from "../app/turnNote";
import { Feed, FirstTurnHints, PlanAheadCard, TurnStrip } from "./Between";
import { CallItCard } from "./CallIt";
import { Countdown } from "./Countdown";
import { useLive } from "./LiveView";
import { armName } from "../app/arsenal";
import { WeaponIcon } from "./WeaponIcon";
import { teamShape } from "./MapToken";
import { NotifyOffer } from "./Notify";
import { WorldMap } from "./Orders";
import { planWords, PlanView, usePlanner } from "./Plan";
import { Postcard, useSnapshot } from "./Postcard";
import { AwayCard, ReplayCard, useAway } from "./Replay";
import { GameControl } from "./Power";
import { clearHand } from "./Deal";
import { EndMatch, rememberPlayed } from "./LocalMatch";
import { markParty, seeParty } from "./Party";
import { MatchPlayers } from "./Players";
import { isMuted, TableTalk, useMood } from "./TableTalk";
import { unseen } from "../app/chat";
import { PuzzleBoard } from "./Puzzle";
import { rememberTeam } from "./Home";
import { WaysOut } from "./Guest";
import type { Visit } from "../app/visit";

type Step = "walk" | "shoot" | "brain";
/** The step of the turn, kept outside the screen: a lost connection takes the match off it, and must not lose the puzzle. */
const stepOf = (turn: string | undefined) => (noted("melange.step", turn) ?? "walk") as Step;
const FIRST = "melange.first-match";
const firstMatch = () => { try { return localStorage.getItem(FIRST) !== "done"; } catch { return false; } };
/** How long "Play it!" waits for the plan to reach the PC before the move goes anyway. */
const PLAN_WAIT_MS = 3000;

/** `visit`: on a guest's phone, what there is to go back to. */
export function Match({ session, view, visit = null }: { session: Session; view: View; visit?: Visit | null }) {
  const { status, turn, puzzle, game } = view;
  const [step, showStep] = useState<Step>(() => stepOf(turn?.turn));
  const setStep = (next: Step) => {
    if (turn) note("melange.step", turn.turn, next);
    showStep(next);
  };
  const [ahead, setAhead] = useState(false);
  const [hints, setHints] = useState(firstMatch);
  const planner = usePlanner(session, view, ahead);
  const logger = useRef(new MatchLog());
  const log = useMemo(() => logger.current.update(view, Date.now()), [view]);
  const replay = useRef(new ReplayBuffer());
  useMemo(() => {
    const who = log.teams.find((t) => t.id === log.current);
    replay.current.record(view, Date.now(), document.visibilityState === "visible", who ? (who.yours ? "You" : who.name) : "");
  }, [view]);
  const away = useAway(view);
  const ordering = !!turn?.yours && turn.phase === "ordering";
  const level = gradedFor(view.graded, turn?.turn);
  const planAhead = ahead && !ordering && session.orderTurn() === "next";
  const locked = !!turn?.yours && (level !== null || (view.answer?.message.turn === turn.turn && view.answer.ok !== false));
  const live = useLive(session, view, { turn: turn?.turn, planning: ordering || (ahead && session.orderTurn() === "next"), warm: locked,
    covered: !!puzzle && step === "brain" && ordering });
  const snapshot = useSnapshot(view);
  const mood = useMood(view);
  useEffect(() => rememberTeam(view), [view.world]);
  // After this one the front page offers the same again, and the party screen other cards.
  useEffect(() => { if (!session.asGuest) { markParty(null); clearHand(); } }, []);
  useEffect(() => { if (view.local?.ours) rememberPlayed(); }, [view.local?.ours]);
  useEffect(() => { if (view.seats) seeParty(view.seats.list); }, [view.seats]);

  // A new turn starts at the first step; the plan for "next" closes when the player's own turn comes.
  useEffect(() => { showStep(stepOf(turn?.turn)); }, [turn?.turn]);
  useEffect(() => { if (turn?.yours) setAhead(false); }, [turn?.yours, turn?.turn]);
  useEffect(() => {
    if (!ordering) return;
    setHints(false);
    try { localStorage.setItem(FIRST, "done"); } catch { /* shown again, then */ }
  }, [ordering]);

  // "Play it!" sends the move only after the latest plan was sent: the PC takes them in that order. The move still says
  // when it was tapped: it is judged by that, not by how long it waited here.
  const [pending, setPending] = useState<{ uci: string; at: number } | null>(null);
  const play = (uci: string) => {
    const at = session.now();
    planner.flush();
    if (session.view.order?.ok === null) setPending({ uci, at });
    else session.sendAnswer(uci, at);
  };
  useEffect(() => {
    if (!pending) return;
    const go = () => { session.sendAnswer(pending.uci, pending.at); setPending(null); };
    if (view.order?.ok !== null) return go();
    const t = setTimeout(go, PLAN_WAIT_MS);
    return () => clearTimeout(t);
  }, [pending, view.order?.ok]);
  useEffect(() => { setPending(null); }, [turn?.turn]);

  const team = (id: string | null) => log.teams.find((t) => t.id === id);
  const now = team(log.current);
  const other = !!turn && !turn.yours;
  const banner = planAhead ? "Plan your next turn" : !turn ? "Waiting for the first turn…"
    : ordering ? (step === "brain" ? "Brain bit" : "Your turn")
    : turn.yours ? (turn.phase === "acting" ? "Your worm is on the move!" : turn.phase === "done" ? "Turn over" : "Your turn is coming")
    : now && !now.yours ? `${now.name}'s turn` : "Another team's turn";
  const orderTurn = session.orderTurn();
  const planning = ordering || (ahead && orderTurn === "next");
  // A guest who only watches has no turn to be told of, and none to be taught.
  const watching = !!view.guest && !view.guest.playing;
  const offer = view.pushKey && !watching && !(turn?.yours && turn.phase !== "done") && <NotifyOffer changed={() => dispatchEvent(new Event("melange-notify"))} />;
  const brain = puzzle && step === "brain" && ordering;
  // Table talk waits while the player is busy: only a count on the banner, no sound, no movement, nothing covered.
  const items = view.chat?.items ?? [];
  const newest = items.at(-1)?.n ?? 0;
  const [seen, setSeen] = useState(newest);   // opened mid-turn: what was there already is not new
  useEffect(() => { if (!planning) setSeen(newest); }, [planning, newest]);
  const waiting = planning && view.chat && view.chat.peers > 0 ? unseen(items, seen, (from) => isMuted(view, from)) : 0;

  return (
    <div data-screen="match" data-busy={planning || undefined}>
      <div class={`banner${turn?.yours ? " yours" : ""}`} data-phase={turn?.phase} data-banner={other ? "other" : "mine"}>
        {other && now && !now.yours && <svg class={`shape team${now.colour}`} viewBox="-12 -12 24 24" width="26" height="26" aria-hidden="true"><path d={teamShape(now.colour, 8)} /></svg>}
        <span class="grow">{banner}</span>
        {turn?.yours && level !== null && !planAhead && <span class="level-chip" data-graded={level}>{levelName(level)}</span>}
        {waiting > 0 && <span class="talk-count" data-talk-count={waiting} aria-label={`${waiting} new in Table talk`}>{waiting}</span>}
        {ordering && turn && <Countdown {...answerClock(turn, puzzle)} nudge />}
      </div>
      {status?.message && <p class="card big-note" role="alert">{session.asGuest ? GUEST_PC_NEEDS : status.message}</p>}
      {ordering && (
        <nav class="rail" aria-label="Your turn, step by step">
          <button data-step="walk" aria-current={!brain && step !== "shoot" ? "step" : undefined} onClick={() => setStep("walk")}>
            <small><i>1</i> Walk</small><b>{planner.stops.length ? `${planner.stops.length} ${planner.stops.length === 1 ? "stop" : "stops"}` : "Stay put"}</b>
          </button>
          <button data-step="shoot" aria-current={!brain && step === "shoot" ? "step" : undefined} onClick={() => setStep("shoot")}>
            <small><i>2</i> Shoot</small><b>{planner.moveOnly ? "Just walk" : planner.weapon ? <><WeaponIcon view={view} id={planner.weapon.id} size={20} /> {armName(view.arsenal, planner.weapon.id, planner.weapon.name)}</> : "…"}</b>
          </button>
          <button data-step="brain" aria-current={brain ? "step" : undefined} disabled={!ordering || !puzzle} onClick={() => { planner.flush(); setStep("brain"); }}>
            <small><i>3</i> Brain</small><b>{!ordering ? "On your turn" : level !== null ? levelName(level) : view.answer?.message.turn === turn?.turn ? "Played ✓" : "Your move!"}</b>
            {ordering && puzzle && level === null && <span class="badge" aria-label="waiting for you" />}
          </button>
        </nav>
      )}
      {brain ? (
        <PuzzleBoard view={view} onPlay={play} waiting={!!pending}
          shooting={planner.missing || planner.moveOnly ? null : planner.weapon?.id ?? null}
          stakes={`${planner.saved ? "✓ Plan saved" : planner.missing ? "No plan saved: your worm picks the nearest enemy" : "Saving your plan"}${planner.missing ? "." : `: ${planWords(planner, view)}.`}`} />
      ) : planning ? (
        <PlanView session={session} view={view} planner={planner} ahead={!ordering} onBrain={() => setStep("brain")} onDone={() => setAhead(false)} live={live} />
      ) : (
        // With video wanted the picture leads the screen. By style, not by moving it: the video keeps playing.
        <div class="between" data-video={live.wanted || undefined}>
          {watching && <p class="card note-line" data-hint="watching">You're watching this one. You can play in the next.</p>}
          {away.text && <AwayCard text={away.text} dismiss={away.dismiss} />}
          {view.result && <Postcard view={view} log={log} snapshot={snapshot} />}
          {hints && other && !watching && !log.played && <FirstTurnHints close={() => { setHints(false); }} />}
          <TurnStrip log={log} />
          {other && <CallItCard />}
          <div class="watching">
            <div class="stage watch">
              {live.screen}
              {live.shown && <div class="under-video">{live.toggle}</div>}
              <div class="stage-map" hidden={live.shown}>
                {view.world && view.world.worms.length > 0 ? <WorldMap view={view} interactive={false} corner={live.toggle} /> : <p class="card">Waiting for the map…</p>}
              </div>
            </div>
            {live.note}
          </div>
          <Feed log={log} />
          <ReplayCard buffer={replay.current} view={view} />
          <TableTalk session={session} view={view} mood={mood} />
          {orderTurn === "next" && <PlanAheadCard open={() => setAhead(true)} />}
          {offer}
          {live.setting}
        </div>
      )}
      {!brain && <div class="match-foot"><MatchPlayers session={session} view={view} /><EndMatch session={session} view={view} /></div>}
      {session.asGuest && !planning && <WaysOut session={session} visit={visit} />}
      {game && !brain && <GameControl session={session} view={view} quiet />}
    </div>
  );
}
