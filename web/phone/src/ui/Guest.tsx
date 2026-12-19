// A guest's phone (protocol section 15): the question for a name, the wait at the door, the table (or, at a PC that tells of
// none, the waiting room) and the ways out. The match itself is the same screen the first player has, without what is theirs.
import { useEffect, useRef, useState } from "preact/hooks";
import { keepMyName, keptAs, myName } from "../app/keep";
import { seatName } from "../app/messages";
import type { Session, View } from "../app/session";
import { countWords, DOOR, GUEST_PC_NEEDS, PARTY, TABLE } from "../app/text";
import type { Visit } from "../app/visit";
import { Picture } from "../juice/Art";
import { openReport, openShelf } from "../juice/bus";
import { latestReport } from "../juice/report";
import { Icon } from "./Icon";
import { InviteSheet } from "./InviteSheet";
import { Tell, WAITING } from "./Landing";
import { Match } from "./Match";
import { TableTalk, TalkPeek } from "./TableTalk";
import { HowTo } from "./Onboarding";
import { WarmUp } from "./WarmUp";
import { DealCards, type GridSeat, Head, SeatGrid, StartCard } from "./Ways";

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

/** The seat is gone, or the code was no good: said plainly, with the way back. */
export function VisitOver({ text, visit, rescan }: { text: string; visit: Visit; rescan(): void }) {
  return (
    <section class="card center" data-screen="visit-over">
      <Picture kind={text === DOOR.later || text === DOOR.away ? "crate" : "smoke"} size={96} />
      <p class="big-note" role="alert">{text}</p>
      <button class="primary" data-action="visit-end" onClick={visit.end}>{visit.own ? "Back to my own PC" : "OK"}</button>
      <button data-action="visit-rescan" onClick={rescan}>Scan a new code</button>
    </section>
  );
}

/** A half-typed name outlives the moment without a connection that takes the screen away (a PC moves rooms when a code was used). */
let typed = "";

function AskName({ session, view, first, done }: { session: Session; view: View; first: boolean; done(): void }) {
  const [text, setText] = useState(typed || view.guest?.name || myName());
  const ask = view.seatAsk?.message.type === "seat.name" ? view.seatAsk : null;
  const [sent, setSent] = useState("");
  useEffect(() => { if (sent && ask?.id === sent && ask.ok) { typed = ""; done(); } }, [sent, ask?.id, ask?.ok]);
  const name = seatName(text), waiting = !!sent && ask?.id === sent && ask.ok === null;
  const send = (e: Event) => {
    e.preventDefault();
    if (!name || waiting || !session.giveName(name)) return;
    keepMyName(name);
    setSent(session.view.seatAsk!.id);
  };
  return (
    <section class="card center" data-screen="name">
      {first && (view.guest?.waiting ? <Picture kind="crate" size={96} /> : <Picture kind="party" word={"YOU'RE\nIN!"} size={130} />)}
      <h1>What's your name?</h1>
      <p>{view.guest?.waiting ? "The host sees it when they let you in." : "The others see it when it's your turn."}</p>
      <form onSubmit={send}>
        <input type="text" class="name-input" value={text} maxLength={16} autocomplete="given-name" autocapitalize="words" spellcheck={false} enterKeyHint="done"
          aria-label="Your name" placeholder="Your name" onInput={(e) => setText(typed = e.currentTarget.value)} />
        {sent && ask?.id === sent && ask.ok === false && <p class="error" role="alert">{ask.text}</p>}
        <button class="primary" type="submit" data-action="name-ok" disabled={!name || waiting}>{waiting ? "Saving…" : "That's me"}</button>
      </form>
      <button class="quiet" data-action="name-skip" onClick={() => { typed = ""; if (first) skipName(); done(); }}>{first ? "Skip" : "Cancel"}</button>
    </section>
  );
}

/** At the door (protocol section 15), until the host lets them in from their own phone. Nothing rings there for a knock, so
 *  this says what has to happen, and gives the guest a way to say that they are here. */
function AtTheDoor({ session, view, rename, visit }: { session: Session; view: View; rename(): void; visit: Visit | null }) {
  const [leaving, setLeaving] = useState(false);
  const { name } = view.guest!;
  const leave = async () => {
    setLeaving(true);
    await session.leaveSeat();
    if (visit) visit.end();
    else await session.forget();
  };
  return (
    <>
      <section class="card way-card" data-screen="door" data-state="waiting">
        <Head way="party" kick={PARTY.atDoor} />
        <div class="way-in center">
          <div class="spinner" aria-hidden="true" />
          <h2 class="inv-ask">{DOOR.knocking}</h2>
          <p class="big-note">{WAITING.how}</p>
          <Tell primary text={WAITING.knock} label={WAITING.tell} said={WAITING.said} />
          <p class="inv-small">{WAITING.noRush}</p>
          <button class="quiet" data-action="rename" onClick={rename}>{name ? `You knocked as ${name}. Change it` : "Add my name"}</button>
        </div>
      </section>
      <footer class="ways-out">
        {visit?.own && <button class="quiet" data-action="own-pc" onClick={visit.back}>Back to my own PC</button>}
        <button class="quiet" data-action="door-leave" disabled={leaving} onClick={() => void leave()}>{DOOR.leave}</button>
      </footer>
    </>
  );
}

/** What was tapped shows at once, until the PC says the same or a few seconds have passed without it. */
function useTapped<T>(told: T, about: unknown): [T, (v: T) => void] {
  const [tap, setTap] = useState<{ v: T; about: unknown } | null>(null);
  useEffect(() => {
    if (!tap) return;
    if (tap.v === told || tap.about !== about) return setTap(null);
    const t = setTimeout(() => setTap(null), 3000);
    return () => clearTimeout(t);
  }, [tap, told, about]);
  return [tap && tap.about === about ? tap.v : told, (v) => setTap({ v, about })];
}

/** The table as the PC tells it: who is there, which match they would like, and that they are ready. The host decides. */
function Table({ session, view, rename }: { session: Session; view: View; rename(): void }) {
  const table = view.table!, { name, label } = view.guest!;
  const me = table.people.findIndex((p) => p.you), mine = table.people[me];
  const [wish, setWish] = useTapped(mine?.wish ?? -1, table.n);
  const [ready, setReady] = useTapped(mine?.ready ?? false, "");
  const [bring, setBring] = useState(false);
  const offer = !!table.party && table.people.length < table.max;
  useEffect(() => { if (!offer) setBring(false); }, [offer]);
  const seats: GridSeat[] = table.people.map((p, place) => {
    const isReady = p.you ? ready : p.ready;
    return {
      key: String(place), place, name: p.you ? PARTY.you : p.host ? PARTY.host : p.label,
      ...(p.host ? { ticket: p.online ? PARTY.host : PARTY.offline, tone: p.online ? "ready" as const : "off" as const }
        : !p.online ? { ticket: PARTY.offline, tone: "off" as const } : !p.plays ? { ticket: PARTY.out, tone: "off" as const }
        : isReady ? { ticket: PARTY.ready, tone: "ready" as const } : { ticket: p.you ? TABLE.notReady : PARTY.in }),
    };
  });
  const dots = table.deal.map((_, i) => table.people.flatMap((p, place) => ((p.you ? wish : p.wish) === i ? [place] : [])));
  return (
    <>
      <section class="card way-card" data-screen="table">
        <Head way="party" kick={TABLE.in(name ? label || name : "")} count={countWords(table.people.length, table.max)} />
        <div class="way-in">
          {!name && label && <p class="inv-small center" data-label>{TABLE.unnamed(label)}</p>}
          <SeatGrid max={table.max} seats={seats} empty={offer && <button data-action="bring" onClick={() => setBring(true)}>{TABLE.bring}</button>} />
          <TalkPeek view={view} />
          {table.deal.length > 0 && mine?.plays !== false && (
            <>
              <h2>{TABLE.which}</h2>
              <DealCards cards={table.deal} pick={wish} dots={dots} onPick={(card) => { const v = card === wish ? -1 : card; if (session.wish(v)) setWish(v); }} />
              <p class="inv-small center">{TABLE.lastWord}</p>
            </>
          )}
          {mine?.plays === false ? <p class="big-note center" data-sits-out>{TABLE.out}</p> : (
            <button class="primary inv-yes inv-ready" data-action="im-ready" aria-pressed={ready} onClick={() => { if (session.setReady(!ready)) setReady(!ready); }}>{ready ? TABLE.isReady : TABLE.ready}</button>
          )}
          <p class="inv-small center">{TABLE.keep}</p>
          {view.status?.message && <p class="inv-mind" role="alert">{GUEST_PC_NEEDS}</p>}
          <p class="center"><button class="quiet" data-action="rename" onClick={rename}>{name ? "Change my name" : "Add my name"}</button></p>
        </div>
      </section>
      <TableTalk session={session} view={view} mood="lobby" />
      {bring && <InviteSheet way="party" session={session} view={view} close={() => setBring(false)} />}
    </>
  );
}

function WaitingRoom({ session, view, rename, visit }: { session: Session; view: View; rename(): void; visit: Visit | null }) {
  const [howto, setHowto] = useState(false);
  const { name, label } = view.guest!;
  return (
    <>
      {view.table ? <Table session={session} view={view} rename={rename} /> : <section class="card clubhouse center" data-screen="waiting-room">
        <Picture kind="crate" size={96} />
        <h1>{name ? `You're in, ${label || name}!` : "You're in!"}</h1>
        {!name && label && <p class="note-line" data-label>You're {label} until you add a name.</p>}
        <p class="big-note">The match starts from the first player's phone. Keep this page open.</p>
        {view.status?.message && <p class="note-line" role="alert">{GUEST_PC_NEEDS}</p>}
        <button class="quiet" data-action="rename" onClick={rename}>{name ? "Change my name" : "Add my name"}</button>
      </section>}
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
  if (guest?.over) return <VisitOver text={DOOR[guest.over === "closed" ? "over" : guest.over]} visit={visit ?? { own: false, back: () => {}, end: () => void session.forget() }} rescan={() => dispatchEvent(new Event("melange-rescan"))} />;
  if (guest?.waiting) {
    return naming === "again" || (naming === "first" && !guest.name) ? <AskName session={session} view={view} first={naming === "first"} done={() => setNaming("no")} />
      : <AtTheDoor session={session} view={view} visit={visit} rename={() => setNaming("again")} />;
  }
  if (!guest || !status) return <section class="card center"><div class="spinner" /><p>Getting the game…</p></section>;
  if (view.table?.starting && status.game !== "match") return <StartCard people={view.table.people} match={view.table.match} />;
  // Their turn may come at any moment once they play: nothing is asked then.
  if (!guest.playing && (naming === "again" || (naming === "first" && !guest.name))) {
    return <AskName session={session} view={view} first={naming === "first"} done={() => setNaming("no")} />;
  }
  if (status.game === "match" && (status.controller || guest.match)) return <Match session={session} view={view} visit={visit} />;
  return <WaitingRoom session={session} view={view} visit={visit} rename={() => setNaming("again")} />;
}
