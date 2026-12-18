// The people of a phone party, on the host's phone (protocol section 15): who is at the door, sending somebody away, and the
// list behind "Players" on the match screen.
import type { ComponentChildren } from "preact";
import { useEffect, useLayoutEffect, useRef, useState } from "preact/hooks";
import { seatWords } from "../app/localPicks";
import type { Knock, Seat, Seats } from "../app/messages";
import type { Session, View } from "../app/session";
import { PARTY, PARTY_MORE } from "../app/text";
import { play } from "../juice/sound";

/** A question in the page's flow. It takes the focus, and gives it back; Escape is No. */
export function Question({ screen, label, children, yes, onYes, no, onNo }: { screen: string; label: string; children: ComponentChildren; yes: string; onYes(): void; no: string; onNo(): void }) {
  const box = useRef<HTMLDivElement>(null);
  useEffect(() => {
    const from = document.activeElement as HTMLElement | null;
    box.current?.focus({ preventScroll: true });
    box.current?.scrollIntoView({ block: "center" });
    return () => { if (from?.isConnected) from.focus({ preventScroll: true }); };
  }, []);
  return (
    <div ref={box} class="seat-ask question" data-screen={screen} role="alertdialog" aria-label={label} tabIndex={-1} onKeyDown={(e) => { if (e.key === "Escape") { e.stopPropagation(); onNo(); } }}>
      <p class="big-note">{children}</p>
      <div class="pair">
        <button class="primary" data-action={screen} onClick={onYes}>{yes}</button>
        <button data-action={screen.replace("confirm", "cancel")} onClick={onNo}>{no}</button>
      </div>
    </div>
  );
}

export function RemoveAsk({ session, seat, list, close }: { session: Session; seat: Seat; list: Seat[]; close(): void }) {
  const name = seatWords(seat, list);
  return (
    <Question screen="confirm-remove" label={PARTY_MORE.removeAsk(name)} yes={PARTY_MORE.removeYes} no={PARTY_MORE.removeNo} onNo={close} onYes={() => { close(); session.seatRemove(seat.seat); }}>
      <b>{PARTY_MORE.removeAsk(name)}</b> {seat.playing ? `${PARTY_MORE.plays} ` : ""}{PARTY_MORE.backIn}
    </Question>
  );
}

/** The guest who can make room when every seat is taken: not connected, and not in the match. */
export const roomFrom = (s: Seats): Seat | undefined => (s.list.length < s.max ? undefined : s.list.find((x) => !x.online && !x.playing));

// ---------------------------------------------------------------- at the door

/** How long somebody may type their name before they are shown without one. */
export const NAMELESS_MS = 20_000;
/** When each was first seen, and who is shown, in the order they were: a card that comes never moves another one down. */
export interface DoorList { first: Map<number, number>; shown: number[] }
export function atDoor(door: DoorList, knocks: Knock[], now: number): { show: Knock[]; wait: number } {
  for (const n of [...door.first.keys()]) if (!knocks.some((k) => k.seat === n)) door.first.delete(n);
  let wait = 0;
  for (const k of knocks) {
    if (!door.first.has(k.seat)) door.first.set(k.seat, now);
    if (door.shown.includes(k.seat)) continue;
    const left = k.label || k.name ? 0 : door.first.get(k.seat)! + NAMELESS_MS - now;
    if (left <= 0) door.shown.push(k.seat);
    else wait = wait ? Math.min(wait, left) : left;
  }
  door.shown = door.shown.filter((n) => knocks.some((k) => k.seat === n));
  return { show: door.shown.map((n) => knocks.find((k) => k.seat === n)!), wait };
}

const door: DoorList = { first: new Map(), shown: [] };
/** Who has knocked and is to be shown, first come first. */
export function useDoor(view: View): Knock[] {
  const [, redraw] = useState(0);
  const { show, wait } = atDoor(door, view.seats?.party?.knocks ?? [], Date.now());
  useEffect(() => {
    if (!wait) return;
    const t = setTimeout(() => redraw((n) => n + 1), wait + 20);
    return () => clearTimeout(t);
  }, [wait]);
  return show;
}

const SETTLE_MS = 450;

/** A card for each of them. `onIn`: somebody was let in here. */
export function KnockCards({ session, view, knocks, onIn }: { session: Session; view: View; knocks: Knock[]; onIn?(): void }) {
  const ids = knocks.map((k) => k.seat).join();
  const had = useRef("");
  // A card that has just come, or moved up, does not take the tap that was meant for what was there before.
  const [settled, setSettled] = useState("");
  useLayoutEffect(() => {
    const was = had.current ? had.current.split(",") : [];
    if (knocks.some((k) => !was.includes(String(k.seat)))) play("ding");
    had.current = ids;
    const t = setTimeout(() => setSettled(ids), SETTLE_MS);
    return () => clearTimeout(t);
  }, [ids]);
  const { seats, seatAsk: ask } = view;
  const name = (k: Knock) => k.label || k.name;
  const free = seats ? roomFrom(seats) : undefined, full = !!seats && seats.list.length >= seats.max;
  return (
    <>
      <p class="for-readers" role="status">{knocks.length > 0 ? PARTY.knock(name(knocks.at(-1)!)) : ""}</p>
      {knocks.map((k) => {
        const busy = settled !== ids || (ask?.ok === null && ask.message.seat === k.seat);
        return (
          <section key={k.seat} class="card center knock" data-knock={k.seat}>
            <h2>{PARTY.knock(name(k))}</h2>
            <p>{PARTY.usedLink}{k.online ? "" : ` ${PARTY.offline}.`}</p>
            {full && !free && <p class="knock-full">{PARTY.full}</p>}
            <div class={`pair${full ? " one" : ""}`}>
              {(!full || free) && (
                <button class="primary" data-action="let-in" disabled={busy} onClick={() => { if (session.seatAdmit(k.seat, free?.seat)) onIn?.(); }}>
                  {free ? PARTY.instead(seatWords(free, seats!.list)) : PARTY.letIn}
                </button>
              )}
              <button data-action="not-them" disabled={busy} onClick={() => session.seatRemove(k.seat)}>{PARTY.notThem}</button>
            </div>
          </section>
        );
      })}
    </>
  );
}

/** Why the PC did not let somebody in or send them away; codes and the link say it where they are. */
export function SeatNote({ view }: { view: View }) {
  const ask = view.seatAsk;
  if (ask?.ok !== false || !["seat.admit", "seat.remove"].includes(String(ask.message.type))) return null;
  return <p class="card big-note" role="alert" data-seat-note>{ask.text}</p>;
}

// ---------------------------------------------------------------- in a match

/** Under a match: a quiet button, and behind it who is in, who is at the door, and Remove. Nothing opens by itself. */
export function MatchPlayers({ session, view }: { session: Session; view: View }) {
  const [open, setOpen] = useState(false);
  const [removing, setRemoving] = useState<number | null>(null);
  const card = useRef<HTMLDivElement>(null);
  const knocks = useDoor(view);
  const list = view.seats?.list ?? [];
  const any = !session.asGuest && (list.length > 0 || knocks.length > 0);
  useEffect(() => {
    if (!open || !any) return;
    const from = document.activeElement as HTMLElement | null;
    card.current?.focus();
    return () => { if (from?.isConnected) from.focus(); };
  }, [open, any]);
  if (!any) return null;
  const close = () => { setOpen(false); setRemoving(null); };
  const gone = list.find((s) => s.seat === removing);
  return (
    <>
      <button class="quiet match-players" data-action="players" aria-haspopup="dialog" onClick={() => setOpen(true)}>
        {PARTY.players}{knocks.length > 0 && <span class="way-ticket door-count" role="status">{PARTY_MORE.door(knocks.length)}</span>}
      </button>
      {open && (
        <div class="sheet" onClick={(e) => { if (e.target === e.currentTarget) close(); }}>
          <div ref={card} class="sheet-card players-sheet" data-screen="players" role="dialog" aria-modal="true" aria-label={PARTY.players} tabIndex={-1} onKeyDown={(e) => { if (e.key === "Escape") close(); }}>
            <h2>{PARTY.players}</h2>
            <SeatNote view={view} />
            <KnockCards session={session} view={view} knocks={knocks} />
            <ul class="people">
              {list.map((s) => {
                const name = seatWords(s, list);
                return (
                  <li key={s.seat} data-seat={s.seat} data-online={s.online ? "yes" : "no"}>
                    <span class="who"><b>{name}</b><small><i class={`light${s.online ? " on" : ""}`} aria-hidden="true" />{s.online ? PARTY_MORE.online : PARTY.offline}</small></span>
                    <button data-action="seat-remove" aria-label={PARTY.remove(name)} onClick={() => setRemoving(s.seat)}>{PARTY_MORE.remove}</button>
                  </li>
                );
              })}
            </ul>
            {gone && <RemoveAsk key={gone.seat} session={session} seat={gone} list={list} close={() => setRemoving(null)} />}
            <button class="wide" data-action="players-done" onClick={close}>{PARTY_MORE.done}</button>
          </div>
        </div>
      )}
    </>
  );
}
