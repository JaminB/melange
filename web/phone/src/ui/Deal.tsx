// "What shall we play?" on the party screen: the dealt cards, the dots of those who would like one, and behind "More
// choices" everything there is to set, for the card that is picked. What lies there green is what starts.
import { useEffect, useState } from "preact/hooks";
import { type Card, cardWords, dealCards } from "../app/deal";
import { fit, loadPicks, seatWords } from "../app/localPicks";
import type { LocalOptions, LocalPicks, Seat } from "../app/messages";
import { mapWords, PARTY, PARTY_MORE } from "../app/text";
import { play } from "../juice/sound";
import { Choices } from "./LocalMatch";
import { DealCards } from "./Ways";

/** The cards on the table. `n` counts the deals, `known`: the PC had said what it can play. */
export interface Hand { cards: Card[]; pick: number; n: number; known: boolean }

// Kept while the page is open, so that a look at another screen (or a lost connection) does not deal again.
let hand: Hand | null = null;
let before: Card[] = [];
/** After a match: other cards the next time. */
export function clearHand() {
  if (hand) before = hand.cards;
  hand = null;
}

const knows = (o: LocalOptions | null) => !!o && (o.maps.length > 0 || o.modes.length > 0);

/** The match a card stands for with `guests` playing along. The card itself stays as it was dealt: somebody who leaves again
 *  gives back what had to make room for them. */
export const fitCard = (c: Card, o: LocalOptions | null, guests: number): LocalPicks =>
  fit(guests ? { ...c, party: c.opponents } : { ...c, opponents: Math.max(1, c.opponents) }, o, guests);

/** Cards are dealt as for company, where "just us" can be; one who is alone gets a team to play against by `fitCard`. */
export function freshHand(o: LocalOptions | null, guests: number, last: Hand | null, gone: Card[] = [], random?: () => number): Hand {
  const skill = last?.cards[0]?.skill ?? fit(loadPicks(), o).skill;
  return { cards: dealCards(o, Math.max(1, guests), last?.cards ?? gone, random).map((c) => ({ ...c, skill })), pick: 0, n: (last?.n ?? 0) + 1, known: knows(o) };
}

export function useHand(o: LocalOptions | null, guests: number) {
  const [now, set] = useState<Hand>(() => (hand ??= freshHand(o, guests, null, before)));
  const put = (h: Hand) => { hand = h; set(h); };
  // The PC says what it can play only now: the one surprise card becomes three.
  useEffect(() => { if (!now.known && knows(o)) put(freshHand(o, guests, null, before)); }, [o, now.known]);
  return {
    hand: now,
    pick: (pick: number) => put({ ...now, pick }),
    again: () => put(freshHand(o, guests, now)),
    /** The strength of the computer's teams is the same on every card. */
    change: (patch: Partial<LocalPicks>) => put({ ...now, cards: now.cards.map((c, i) => (i === now.pick ? { ...c, ...patch } : patch.skill ? { ...c, skill: patch.skill } : c)) }),
  };
}

/** Whose wish is which card, by their place at the table. */
export const dotsOf = (list: Seat[], cards: number) => Array.from({ length: cards }, (_, i) => list.flatMap((s, n) => (s.wish === i ? [n + 1] : [])));

export function Deal({ table, options: o, guests, list }: { table: ReturnType<typeof useHand>; options: LocalOptions | null; guests: number; list: Seat[] }) {
  const { hand: h, pick, again, change } = table;
  const [open, setOpen] = useState(false);
  const picks = h.cards.map((c) => fitCard(c, o, guests));
  const cards = picks.map((p) => cardWords({ ...p }, o)), dots = dotsOf(list, cards.length);
  const shown = h.known ? cards : cards.map((c) => ({ ...c, map: PARTY.surprise }));
  return (
    <div class="deal" data-deal={h.n} data-known={h.known ? "yes" : "no"}>
      <h2>{PARTY.what}</h2>
      <div key={h.n} class={`deal-cards${h.cards.length === 1 ? " one" : ""}`}>
        <DealCards cards={shown} pick={h.pick} dots={dots} onPick={(i) => { if (i !== h.pick) play("pop"); pick(i); }} />
      </div>
      {dots.some((d) => d.length > 0) && (
        <p class="for-readers">{dots.map((d, i) => (d.length ? `${PARTY_MORE.like(d.map((n) => seatWords(list[n - 1]!, list)), mapWords(cards[i]!.map))} ` : ""))}</p>
      )}
      {h.known && (
        <div class="deal-more">
          <button class="quiet" data-action="deal-more" onClick={() => { play("pop"); again(); }}>{PARTY.deal}</button>
          <button class="quiet" data-action="more-choices" aria-expanded={open} onClick={() => setOpen(!open)}>{open ? PARTY_MORE.done : PARTY.more}</button>
        </div>
      )}
      {h.known && open && <Choices picks={picks[h.pick]!} options={o} guests={guests} set={change} />}
    </div>
  );
}
