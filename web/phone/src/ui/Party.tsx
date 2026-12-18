// The party screen, on the host's phone (protocol section 15): who is in, the code and the link that let others in, what to
// play, and Start. It opens with both ways in ready, so that nothing has to be asked for first.
import { useEffect, useRef, useState } from "preact/hooks";
import { lastParty, playersOf, plays, seatWords, setPlays } from "../app/localPicks";
import type { Seat } from "../app/messages";
import type { Session, View } from "../app/session";
import { share } from "../app/share";
import { countWords, INVITE, ONE_PHONE, PARTY, PARTY_MORE, SEATS_OLD, seatText, SHARE, whoPlays } from "../app/text";
import { Picture } from "../juice/Art";
import { play } from "../juice/sound";
import { Deal, fitCard, useHand } from "./Deal";
import { InviteSheet } from "./InviteSheet";
import { blocked, StartButton } from "./LocalMatch";
import { KnockCards, Question, RemoveAsk, roomFrom, SeatNote, useDoor } from "./Players";
import { Qr } from "./Qr";
import { TableTalk, TalkPeek } from "./TableTalk";
import { type GridSeat, Head, SeatGrid } from "./Ways";

// Whether the party screen is the one to show: "open" also after the share sheet cost the phone the page, "left" when the
// host went away from it. null: not decided, so it opens by itself when people are waiting. A match starts over.
const MARK = "melange.party";
export type Mark = "open" | "left" | null;
export const partyMark = (): Mark => { try { const v = sessionStorage.getItem(MARK); return v === "open" || v === "left" ? v : null; } catch { return null; } };
export function markParty(mark: Mark) {
  try { if (mark) sessionStorage.setItem(MARK, mark); else sessionStorage.removeItem(MARK); } catch { /* this screen only */ }
}

// Who was there in the last match, playing or watching: they come back to "Same again?", not to a party that is to be set up.
const SEEN = "melange.party-seen";
export function seeParty(list: Seat[]) { try { sessionStorage.setItem(SEEN, JSON.stringify(list.map((s) => s.seat))); } catch { /* the party opens, then */ } }
/** Somebody is in who was not in the last match. */
export function newcomers(list: Seat[]): boolean {
  let seen: unknown = [];
  try { seen = JSON.parse(sessionStorage.getItem(SEEN) ?? "[]"); } catch { /* nobody, then */ }
  const known = new Set<unknown>([...(Array.isArray(seen) ? seen : []), ...lastParty().map((p) => p.seat)]);
  return list.some((s) => s.online && !known.has(s.seat));
}

/** Codes follow each other by themselves for this long: each is a room that the relay keeps for good. */
const RENEW_MS = 3_600_000;
/** A code may be this far behind the PC's yes. */
const BEHIND_MS = 3000;
const TRIES = 3;

/** The code for one phone: there is always a good one while `on` and the page is on the screen. */
function useCode(session: Session, view: View, on: boolean) {
  const [, tick] = useState(0);
  const since = useRef(Date.now()), tries = useRef(0), served = useRef(""), yes = useRef({ id: "", at: 0 });
  const raw = view.seats?.code ?? null, now = Date.now();
  const code = on && raw && raw.msLeft > now - raw.at ? raw : null;
  const ask = view.seatAsk, invite = ask?.message.type === "seat.invite" ? ask : null;
  if (invite?.ok && yes.current.id !== invite.id) yes.current = { id: invite.id, at: now };
  const tired = now - since.current > RENEW_MS;
  const failed = !code && (invite?.ok === false ? invite.text : tries.current >= TRIES && invite?.ok === true && now - yes.current.at > BEHIND_MS ? seatText("failed") : "");
  useEffect(() => {
    const t = setInterval(() => tick((n) => n + 1), 1000);
    return () => clearInterval(t);
  }, []);
  useEffect(() => {
    if (code) { tries.current = 0; served.current = invite?.id ?? served.current; return; }
    // As it stands now, not as it was drawn: two lists right after each other must not ask twice.
    const { seats, seatAsk } = session.view;
    if (seatAsk !== ask || seats?.code !== view.seats?.code) return;
    if (!on || failed || tired || ask?.ok === null || document.visibilityState !== "visible") return;
    if (invite?.ok && invite.id !== served.current && now - yes.current.at <= BEHIND_MS) return;
    if (session.seatInvite()) tries.current++;
  });
  return { code, failed, tired: !code && tired, again: () => { since.current = Date.now(); tries.current = 1; session.seatInvite(); } };
}

/** "Want in?": the code, and the link to send. `big`: opens the invite sheet. */
function WantIn({ session, view, big }: { session: Session; view: View; big(): void }) {
  const { code, failed, tired, again } = useCode(session, view, true);
  const { doors, party } = view.seats!;
  const [said, setSaid] = useState<"" | "sent" | "copied" | "failed">("");
  const link = doors ? party?.link ?? "" : code?.link ?? "";
  useEffect(() => setSaid(""), [doors ? link : ""]);
  const send = () => {
    void share(doors ? SHARE.party : ONE_PHONE, link).then((how) => { if (how !== "closed") setSaid(how); });
  };
  const shut = doors && party?.closed ? INVITE.party[party.closed] : "";
  const refused = doors && !link && view.doorAsk?.ok === false ? view.doorAsk.text : "";
  // Counted from when the PC said so; this is drawn again every second.
  const rests = doors && !!party?.rest && party.at + party.rest * 1000 > Date.now();
  return (
    <div class="want-in" data-code={code ? "ready" : failed ? "failed" : tired ? "tired" : "coming"}>
      {code ? (
        code.qr.length ? <button class="small-code" data-action="big-code" aria-label={PARTY_MORE.bigCode} onClick={big}><Qr rows={code.qr} /></button>
          : <p class="code-box">{PARTY.noCode}</p>
      ) : failed || tired ? (
        <div class="code-box">{failed && <p role="alert" data-code-note>{failed}</p>}<button data-action="seat-again" onClick={again}>{PARTY_MORE.newCode}</button></div>
      ) : <div class="code-box" role="status"><div class="spinner" aria-hidden="true" /><span>{PARTY.getting}</span></div>}
      <div class="want-words">
        <h2>{PARTY.want}</h2>
        {shut || refused ? (
          <><p class="want-note" role="alert" data-link-note>{shut || refused}</p><button data-action="new-link" onClick={() => session.seatDoor(true)}>{INVITE.newLink}</button></>
        ) : <><p>{PARTY.point}</p><button data-action="send-link" disabled={!link} onClick={send}>{PARTY.send}</button></>}
      </div>
      {rests && <p class="want-said" role="status" data-door-rests>{PARTY.resting}</p>}
      {said && !shut && (
        <p class="want-said" role="status" data-share-said={said}>
          {said === "sent" ? INVITE.net.sent : said === "copied" ? INVITE.copied : INVITE.failed}
          {doors && said !== "failed" && <> {PARTY.listen}</>}
        </p>
      )}
    </div>
  );
}

/** Every seat is taken: by everybody who is here, or by somebody who is not. */
function Full({ seat, list, free }: { seat?: Seat; list: Seat[]; free(): void }) {
  if (!seat) return <p class="want-in all-in" data-seats-full>{PARTY.full}</p>;
  return (
    <div class="want-in all-in" data-seats-full="away">
      <p>{PARTY.allTaken(seatWords(seat, list))}</p>
      <button data-action="free-seat" onClick={free}>{PARTY.free}</button>
    </div>
  );
}

export function Party({ session, view, close }: { session: Session; view: View; close(): void }) {
  const { local, localOptions: o, seats, seatIn } = view;
  const list = seats?.list ?? [], can = !!seats?.can, doors = !!seats?.doors, max = (seats?.max ?? 3) + 1;
  const full = list.length >= max - 1;
  const [, redraw] = useState(0);
  const [removing, setRemoving] = useState<number | "all" | null>(null);
  const [inviting, setInviting] = useState(false);
  const top = useRef<HTMLDivElement>(null);
  const knocks = useDoor(view);

  useEffect(() => {
    scrollTo(0, 0);
    top.current?.focus({ preventScroll: true });
    // Away from this screen the code for one phone is no good any more; the door stays.
    return () => {
      const { seats: s, seatAsk: ask } = session.view;
      if (s?.code || (ask?.ok === null && ask.message.type === "seat.invite")) session.seatCancel();
    };
  }, []);
  // The invite sheet lies over this screen: who reads by ear goes into it, and back.
  useEffect(() => {
    if (!inviting) return;
    const was = document.activeElement as HTMLElement | null, sheet = top.current?.querySelector<HTMLElement>('[data-screen="invite"]');
    if (sheet) { sheet.tabIndex = -1; sheet.focus({ preventScroll: true }); }
    return () => (was?.isConnected ? was : top.current)?.focus({ preventScroll: true });
  }, [inviting]);
  // The door, once: one that has closed by itself is opened again by a tap, after the host has read why.
  const opened = useRef(false);
  useEffect(() => {
    if (opened.current || !doors || !can) return;
    opened.current = true;
    if (!seats!.party) session.seatDoor(true);
  }, [doors, can]);

  // Somebody is in: heard, seen at their seat, and read out with the name once they have given it.
  const came = list.find((s) => s.seat === seatIn);
  useEffect(() => {
    if (!came) return;
    const t = setTimeout(() => session.seatSeen(), came.name ? 5000 : 45_000);
    return () => clearTimeout(t);
  }, [came?.seat, came?.name]);
  useEffect(() => { if (came) play("boing"); }, [came?.seat]);

  // "Remove everybody": one after the other, so that each is sent again until the PC has answered.
  const [leaving, setLeaving] = useState<number[]>([]);
  useEffect(() => {
    if (!leaving.length || view.seatAsk?.ok === null) return;
    const [next, ...rest] = leaving;
    setLeaving(rest);
    session.seatRemove(next!);
  }, [leaving, view.seatAsk]);

  const guests = playersOf(seats);
  const table = useHand(o, guests.length);
  const picks = table.hand.cards.map((c) => fitCard(c, o, guests.length)), picked = picks[table.hand.pick] ?? picks[0]!;
  const why = local ? blocked(local, o) : "";
  // What the guests are shown. Sent again by the session itself after a lost connection.
  const out = list.filter((s) => s.online && !plays(s)).map((s) => s.seat);
  const offer = { cards: why ? [] : picks, pick: why ? -1 : table.hand.pick, out };
  useEffect(() => { if (doors) session.deal(offer); }, [doors, JSON.stringify(offer)]);
  if (!local) return null;

  const grid: GridSeat[] = [
    { key: "you", name: PARTY.you, ticket: PARTY.host, place: 0, tone: "ready" },
    ...list.map((s, n): GridSeat => {
      const name = seatWords(s, list), on = plays(s);
      return {
        key: `s${s.seat}`, name, place: n + 1, tone: !s.online || !on ? "off" : s.ready ? "ready" : undefined,
        ticket: !s.online ? PARTY.offline : !on ? PARTY.out : s.ready ? PARTY.ready : PARTY.in,
        ...(s.online && can ? { onTap: () => { setPlays(s.seat, !on); play("pop"); redraw((x) => x + 1); } } : {}),
        more: (
          <>
            {s.seat === seatIn && <span class="yay"><Picture kind="party" word="YAY!" size={58} /></span>}
            <button class="seat-more" data-action="seat-remove" data-seat={s.seat} aria-label={PARTY.remove(name)} onClick={() => setRemoving(s.seat)}><i aria-hidden="true" /></button>
          </>
        ),
      };
    }),
    ...knocks.slice(0, Math.max(0, max - 1 - list.length)).map((k, n): GridSeat => ({ key: `k${k.seat}`, name: k.label || k.name || PARTY_MORE.somebody, place: list.length + 1 + n, ticket: PARTY.atDoor, tone: "door" })),
  ];
  const gone = list.find((s) => s.seat === removing);
  const leave = () => { session.seatDoor(false); session.seatCancel(); close(); };
  return (
    <div ref={top} class="party" data-screen="party" data-doors={doors ? "yes" : "no"} data-ask={knocks.length > 0 || removing !== null || undefined} data-sheet={inviting || undefined} tabIndex={-1}>
      <KnockCards session={session} view={view} knocks={knocks} />
      <SeatNote view={view} />
      <p class="for-readers" role="status" data-came-in={came?.name}>{came ? PARTY_MORE.isIn(seatWords(came, list)) : ""}</p>
      <section class="card way-card">
        <Head way="party" kick={PARTY.kick} count={countWords(list.length + 1, max)} />
        <div class="way-in">
          <SeatGrid seats={grid} max={max} empty={can && !full ? <button data-action="invite" onClick={() => setInviting(true)}>{INVITE.net.invite}</button> : undefined} />
          <TalkPeek view={view} />
          {gone && <RemoveAsk key={gone.seat} session={session} seat={gone} list={list} close={() => setRemoving(null)} />}
          {!can ? <p class="want-in all-in" data-seats="old">{SEATS_OLD}</p>
            : full ? <Full seat={roomFrom(seats!)} list={list} free={() => setRemoving(roomFrom(seats!)?.seat ?? null)} />
            : <WantIn session={session} view={view} big={() => setInviting(true)} />}
          {why ? <p class="big-note why-not" role="alert" data-local-note>{why}</p> : (
            <>
              <Deal table={table} options={o} guests={guests.length} list={doors ? list : []} />
              <StartButton session={session} view={view} picks={picked} guests={guests.map((s) => s.seat)} label={PARTY.start} said={whoPlays(guests.map((s) => seatWords(s, list)), picked.opponents)} />
            </>
          )}
        </div>
      </section>
      {removing === "all" && (
        <Question screen="confirm-remove-all" label={PARTY.removeAll} yes={PARTY_MORE.removeYes} no={PARTY_MORE.removeNo} onNo={() => setRemoving(null)} onYes={() => { setRemoving(null); setLeaving(list.map((s) => s.seat)); }}>
          {PARTY.removeAllAsk}
        </Question>
      )}
      <TableTalk session={session} view={view} mood="lobby" />
      <footer class="party-foot">
        <button class="quiet" data-action="party-back" onClick={close}>{PARTY_MORE.back}</button>
        {list.length > 0 && <button class="quiet" data-action="remove-all" onClick={() => setRemoving("all")}>{PARTY.removeAll}</button>}
        {doors && <button class="quiet" data-action="close-party" onClick={leave}>{PARTY.close}</button>}
      </footer>
      {inviting && <InviteSheet way="party" session={session} view={view} close={() => setInviting(false)} />}
    </div>
  );
}
