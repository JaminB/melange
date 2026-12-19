// The people of a phone party, on the host's phone (protocol section 15): who is at the door, sending somebody away, and the
// list behind "Players" on the match screen.
import type { ComponentChildren } from "preact";
import { useEffect, useLayoutEffect, useRef, useState } from "preact/hooks";
import { seatWords } from "../app/localPicks";
import type { Knock, Seat, Seats } from "../app/messages";
import type { Session, View } from "../app/session";
import { PARTY, PARTY_MORE, seatText } from "../app/text";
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
/** A place in the list: somebody's, or (`gone`) that of one who was there, kept so that nobody below moves up. */
export interface DoorRow { seat: number; name: string; gone: boolean }
/** When each was first seen, and the places in the list. */
export interface DoorList { first: Map<number, number>; rows: DoorRow[] }
const called = (k: Knock) => k.label || k.name;
/** Who is shown, and for how long yet somebody is not. Who comes takes a place that is free, else the last one. */
export function atDoor(door: DoorList, knocks: Knock[], now: number): { show: Knock[]; wait: number } {
  for (const n of [...door.first.keys()]) if (!knocks.some((k) => k.seat === n)) door.first.delete(n);
  door.rows = door.rows.map((r) => {
    const k = knocks.find((x) => x.seat === r.seat);
    return k ? { seat: r.seat, name: called(k), gone: false } : { ...r, gone: true };
  });
  let wait = 0;
  for (const k of knocks) {
    if (!door.first.has(k.seat)) door.first.set(k.seat, now);
    if (door.rows.some((r) => r.seat === k.seat)) continue;
    const left = called(k) ? 0 : door.first.get(k.seat)! + NAMELESS_MS - now;
    if (left > 0) { wait = wait ? Math.min(wait, left) : left; continue; }
    const row = { seat: k.seat, name: called(k), gone: false }, free = door.rows.findIndex((r) => r.gone);
    if (free < 0) door.rows.push(row); else door.rows[free] = row;
  }
  while (door.rows.at(-1)?.gone) door.rows.pop();
  return { show: door.rows.flatMap((r) => (r.gone ? [] : [knocks.find((k) => k.seat === r.seat)!])), wait };
}

const door: DoorList = { first: new Map(), rows: [] };
/** Who has knocked and is to be shown, by their places. */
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

/** A row that has just come, changed or moved takes no tap for this long: it was meant for what was there before. */
const REST_MS = 600;
/** Whose name changed while they were being let in: that is said on their row until the next tap on it. Kept beside the screens,
 *  because letting somebody in on the front page opens another one. `heard`: the last refusal that was looked at. */
const renamed = new Set<number>();
let heard = "";
const refusedName = (ask: View["seatAsk"]) => ask?.ok === false && ask.code === "changed" && ask.message.type === "seat.admit";
interface Rest { says: string; until: number; top: number | null }

/** A card for each of them (`knocks` is from `useDoor`). `onIn`: somebody was let in here. */
export function KnockCards({ session, view, knocks, onIn }: { session: Session; view: View; knocks: Knock[]; onIn?(): void }) {
  const [, redraw] = useState(0);
  const rests = useRef(new Map<number, Rest>()), cards = useRef(new Map<number, HTMLElement>());
  // How tall each place has been: one that gets shorter would move those below it.
  const tall = useRef<{ width: number; places: number[] }>({ width: 0, places: [] });
  /** What the finger went down on: that is who is meant, whatever the row says when it comes up. */
  const down = useRef<{ seat: number; name: string; label: string; room?: number } | null>(null);
  const { seats, seatAsk: ask } = view;
  const free = seats ? roomFrom(seats) : undefined, full = !!seats && seats.list.length >= seats.max;
  const rows = knocks.length ? door.rows : [], now = performance.now();
  if (!rows.length) tall.current = { width: innerWidth, places: [] };
  // Turned: the cards are measured again. The place of one who is gone cannot be, and keeps its height.
  else if (tall.current.width !== innerWidth) tall.current = { width: innerWidth, places: rows.map((r, i) => (knocks.some((k) => k.seat === r.seat) ? 0 : tall.current.places[i] ?? 0)) };
  const fresh = knocks.some((k) => !rests.current.has(k.seat));
  for (const n of [...rests.current.keys()]) if (!knocks.some((k) => k.seat === n)) rests.current.delete(n);
  if (refusedName(ask) && heard !== ask!.id) {
    heard = ask!.id;
    renamed.add(ask!.message.seat as number);
  }
  for (const n of [...renamed]) if (!knocks.some((k) => k.seat === n)) renamed.delete(n);
  for (const k of knocks) {
    const says = [called(k), renamed.has(k.seat), k.online, full, free?.seat, free && seatWords(free, seats!.list)].join("\n"), was = rests.current.get(k.seat);
    if (was?.says !== says) rests.current.set(k.seat, { says, until: now + REST_MS, top: was?.top ?? null });
  }
  const resting = (seat: number) => performance.now() < (rests.current.get(seat)?.until ?? Infinity);
  /** Those drawn as resting this time. Each is drawn once more, also when its rest ends before this drawing is done. */
  const still = new Set(knocks.filter((k) => resting(k.seat)).map((k) => k.seat));
  useLayoutEffect(() => { if (fresh) play("ding"); });
  useLayoutEffect(() => {
    let moved = false;
    for (const [seat, rest] of rests.current) {
      const card = cards.current.get(seat);
      if (!card) continue;
      const place = door.rows.findIndex((r) => r.seat === seat);
      if (place >= 0) tall.current.places[place] = card.offsetHeight;
      // Where it lies on the page, or on the sheet over it, without its own motion.
      const top = card.offsetTop + (card.offsetParent?.getBoundingClientRect().top ?? 0) + scrollY;
      if (rest.top !== null && Math.abs(rest.top - top) > 2) { rest.until = performance.now() + REST_MS; moved = true; }
      rest.top = top;
    }
    if (moved) redraw((n) => n + 1);
    const left = [...rests.current].map(([seat, r]) => ({ seat, ms: r.until - performance.now() })).filter((r) => r.ms > 0 || still.has(r.seat)).map((r) => Math.max(0, r.ms));
    if (!left.length) return;
    const t = setTimeout(() => redraw((n) => n + 1), Math.min(...left) + 5);
    return () => clearTimeout(t);
  });
  const tap = (k: Knock, act: (room: number | undefined, label: string) => void) => ({
    onPointerDown: () => { down.current = { seat: k.seat, name: called(k), label: k.label, room: free?.seat }; },
    onClick: (e: MouseEvent) => {
      const meant = e.detail && down.current ? down.current : { seat: k.seat, name: called(k), label: k.label, room: free?.seat };   // a key has no finger
      down.current = null;
      const s = session.view.seats, is = s?.party?.knocks.find((x) => x.seat === meant.seat);
      if (meant.seat !== k.seat || resting(k.seat) || !is) return;
      if (called(is) !== meant.name) {
        renamed.add(k.seat);
        return redraw((n) => n + 1);
      }
      if ((s && roomFrom(s)?.seat !== meant.room)) return;
      renamed.delete(k.seat);
      act(meant.room, meant.label);
    },
  });
  const front = knocks[0]?.seat;
  return (
    <>
      <p class="for-readers" role="status">{knocks.length > 0 ? PARTY.knock(called(knocks.at(-1)!)) : ""}</p>
      {rows.map((r, place) => {
        const style = { minHeight: tall.current.places[place] };
        const k = knocks.find((x) => x.seat === r.seat);
        if (!k) {
          const isIn = seats?.list.find((x) => x.seat === r.seat);
          return <section key={`gone${r.seat}`} class="card knock-gone center" data-knock-gone={r.seat} style={style}><p>{isIn ? PARTY_MORE.isIn(seatWords(isIn, seats!.list)) : PARTY_MORE.leftDoor(r.name)}</p></section>;
        }
        const busy = still.has(k.seat) || (ask?.ok === null && ask.message.seat === k.seat);
        return (
          <section key={k.seat} ref={(e) => { if (e) cards.current.set(k.seat, e); else cards.current.delete(k.seat); }} class={`card center knock${k.seat === front ? " front" : ""}`} data-knock={k.seat} style={style}>
            <h2>{PARTY.knock(called(k))}</h2>
            <p>{PARTY.usedLink}{k.online ? "" : ` ${PARTY.offline}.`}</p>
            {renamed.has(k.seat) && <p class="knock-changed" role="alert" data-knock-changed>{seatText("changed")}</p>}
            {full && !free && <p class="knock-full">{PARTY.full}</p>}
            <div class={`pair${full ? " one" : ""}`}>
              {(!full || free) && (
                <button class="primary" data-action="let-in" disabled={busy} {...tap(k, (room, label) => { if (session.seatAdmit(k.seat, room, label)) onIn?.(); })}>
                  {free ? PARTY.instead(seatWords(free, seats!.list)) : PARTY.letIn}
                </button>
              )}
              <button data-action="not-them" disabled={busy} {...tap(k, () => { session.seatRemove(k.seat); })}>{PARTY.notThem}</button>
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
  if (refusedName(ask) && view.seats?.party?.knocks.some((k) => k.seat === ask.message.seat)) return null;   // it is on their row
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
