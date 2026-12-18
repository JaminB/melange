// A guest's phone (protocol section 15): the question for a name, the waiting room, and the ways out. The match itself is
// the same screen the first player has, without what is theirs.
import { useEffect, useRef, useState } from "preact/hooks";
import { keepMyName, keptAs, myName } from "../app/keep";
import { seatName } from "../app/messages";
import type { Session, View } from "../app/session";
import { GUEST_PC_NEEDS } from "../app/text";
import type { Visit } from "../app/visit";
import { Picture } from "../juice/Art";
import { openReport, openShelf } from "../juice/bus";
import { latestReport } from "../juice/report";
import { Icon } from "./Icon";
import { Match } from "./Match";
import { HowTo } from "./Onboarding";
import { WarmUp } from "./WarmUp";

const SKIPPED = "melange.name-skipped";
const skippedName = () => { try { return localStorage.getItem(keptAs(SKIPPED)) === "1"; } catch { return false; } };
const skipName = () => { try { localStorage.setItem(keptAs(SKIPPED), "1"); } catch { /* asked again next time */ } };

/** Out of the visit: back to the phone's own PC for now, or out of the game for good (after a question). */
export function WaysOut({ session, visit }: { session: Session; visit: Visit | null }) {
  const [asking, setAsking] = useState(false);
  const [leaving, setLeaving] = useState(false);
  const box = useRef<HTMLDivElement>(null);
  useEffect(() => { if (asking) box.current?.scrollIntoView({ block: "end" }); }, [asking]);
  const leave = async () => {
    setLeaving(true);
    await session.leaveSeat();
    if (visit) visit.end();
    else await session.forget();
  };
  if (asking) {
    return (
      <div ref={box} class="card center" data-screen="confirm-leave" role="alertdialog" aria-label="Leave this game?">
        <h2>Leave this game?</h2>
        <p class="big-note">To come back you'd need a new code from the first player.</p>
        <button class="primary" data-action="confirm-leave" disabled={leaving} onClick={() => void leave()}>{leaving ? "Leaving…" : "Yes, leave"}</button>
        <button data-action="cancel-leave" disabled={leaving} onClick={() => setAsking(false)}>No, stay</button>
      </div>
    );
  }
  return (
    <footer class="ways-out">
      {visit?.own && <button class="quiet" data-action="own-pc" onClick={visit.back}>Back to my own PC</button>}
      <button class="quiet" data-action="leave-seat" onClick={() => setAsking(true)}>Leave this game</button>
    </footer>
  );
}

/** A guest's link was opened from outside the app. `replaces`: there is a visit to another PC, which this one would end. */
export function JoinAsk({ own, replaces, yes, no }: { own: boolean; replaces: boolean; yes(): void; no(): void }) {
  const [going, setGoing] = useState(false);
  return (
    <section class="card center" data-screen="join-ask">
      <Picture kind="crate" size={110} />
      <h1>Join this game?</h1>
      <p class="big-note">You'll play from this phone, at the PC of whoever gave you the code.</p>
      {replaces && <p class="note-line" data-replaces>You leave the game you're in now.</p>}
      <button class="primary" data-action="join-yes" disabled={going} onClick={() => { setGoing(true); yes(); }}>Yes, join</button>
      <button data-action="join-no" disabled={going} onClick={() => { setGoing(true); no(); }}>No, thanks</button>
      {own && <p class="note-line">Your own PC stays just as it is.</p>}
    </section>
  );
}

/** The seat is gone, or the code was no good: said plainly, with the way back. */
export function VisitOver({ text, visit, rescan }: { text: string; visit: Visit; rescan(): void }) {
  return (
    <section class="card center" data-screen="visit-over">
      <Picture kind="smoke" size={96} />
      <p class="big-note" role="alert">{text}</p>
      <button class="primary" data-action="visit-end" onClick={visit.end}>{visit.own ? "Back to my own PC" : "OK"}</button>
      <button data-action="visit-rescan" onClick={rescan}>Scan a new code</button>
    </section>
  );
}

function AskName({ session, view, first, done }: { session: Session; view: View; first: boolean; done(): void }) {
  const [text, setText] = useState(view.guest?.name || myName());
  const ask = view.seatAsk?.message.type === "seat.name" ? view.seatAsk : null;
  const [sent, setSent] = useState("");
  useEffect(() => { if (sent && ask?.id === sent && ask.ok) done(); }, [sent, ask?.id, ask?.ok]);
  const name = seatName(text), waiting = !!sent && ask?.id === sent && ask.ok === null;
  const send = (e: Event) => {
    e.preventDefault();
    if (!name || waiting || !session.giveName(name)) return;
    keepMyName(name);
    setSent(session.view.seatAsk!.id);
  };
  return (
    <section class="card center" data-screen="name">
      {first && <Picture kind="party" word={"YOU'RE\nIN!"} size={130} />}
      <h1>What's your name?</h1>
      <p>The others see it when it's your turn.</p>
      <form onSubmit={send}>
        <input type="text" class="name-input" value={text} maxLength={16} autocomplete="given-name" autocapitalize="words" spellcheck={false} enterKeyHint="done"
          aria-label="Your name" placeholder="Your name" onInput={(e) => setText(e.currentTarget.value)} />
        {sent && ask?.id === sent && ask.ok === false && <p class="error" role="alert">{ask.text}</p>}
        <button class="primary" type="submit" data-action="name-ok" disabled={!name || waiting}>{waiting ? "Saving…" : "That's me"}</button>
      </form>
      <button class="quiet" data-action="name-skip" onClick={() => { if (first) skipName(); done(); }}>{first ? "Skip" : "Cancel"}</button>
    </section>
  );
}

function WaitingRoom({ session, view, rename, visit }: { session: Session; view: View; rename(): void; visit: Visit | null }) {
  const [howto, setHowto] = useState(false);
  const { name, label } = view.guest!;
  return (
    <>
      <section class="card clubhouse center" data-screen="waiting-room">
        <Picture kind="crate" size={96} />
        <h1>{name ? `You're in, ${label || name}!` : "You're in!"}</h1>
        {!name && label && <p class="note-line" data-label>You're {label} until you add a name.</p>}
        <p class="big-note">The match starts from the first player's phone. Keep this page open.</p>
        {view.status?.message && <p class="note-line" role="alert">{GUEST_PC_NEEDS}</p>}
        <button class="quiet" data-action="rename" onClick={rename}>{name ? "Change my name" : "Add my name"}</button>
      </section>
      <div class="tiles">
        <button class="tile" data-action="warm-up" onClick={() => session.warmUp()}><Icon name="pawn" />Warm up</button>
        <button class="tile" data-action="how" onClick={() => setHowto(true)}><Icon name="help" />How a turn works</button>
        {latestReport() && <button class="tile" data-action="open-report" onClick={openReport}><Icon name="cup" />Last match report</button>}
        <button class="tile" data-action="open-shelf" onClick={openShelf}><Icon name="cup" />Trophy shelf</button>
      </div>
      {view.warm && <WarmUp session={session} view={view} />}
      {howto && <HowTo close={() => setHowto(false)} />}
      <WaysOut session={session} visit={visit} />
    </>
  );
}

export function GuestScreens({ session, view, visit }: { session: Session; view: View; visit: Visit | null }) {
  const { guest, status } = view;
  const [naming, setNaming] = useState<"no" | "first" | "again">(() => (skippedName() ? "no" : "first"));
  if (!guest || !status) return <section class="card center"><div class="spinner" /><p>Getting the game…</p></section>;
  // Their turn may come at any moment once they play: nothing is asked then.
  if (!guest.playing && (naming === "again" || (naming === "first" && !guest.name))) {
    return <AskName session={session} view={view} first={naming === "first"} done={() => setNaming("no")} />;
  }
  if (status.game === "match" && (status.controller || guest.match)) return <Match session={session} view={view} visit={visit} />;
  return <WaitingRoom session={session} view={view} visit={visit} rename={() => setNaming("again")} />;
}
