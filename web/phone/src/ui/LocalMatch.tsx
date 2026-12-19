// Playing on your own (protocol section 14), or with others here who have a phone each (section 15): one tap starts a
// match of everybody's own team, with the computer's if wanted. What the party screen (Party.tsx) and the front page start
// with, and the way out of a match. One that is on is only ended after a question.
import { useEffect, useRef, useState } from "preact/hooks";
import { choose, fit, lastParty, loadPicks, missing, missingWords, opponentChoices, picksWords, playersOf, savePicks, seatWords, sizes, SKILLS } from "../app/localPicks";
import type { Local, LocalOptions, LocalPicks } from "../app/messages";
import type { Session, View } from "../app/session";
import { HOME, localText, PARTY, PARTY_MORE } from "../app/text";

function Choice<T extends string | number>({ name, label, value, all, pick }: { name: string; label: string; value: T; all: [T, string][]; pick(v: T): void }) {
  return (
    <div class="local-choice" role="group" aria-label={label}>
      <b>{label}</b>
      <div class="talk-chips">
        {all.map(([v, words]) => <button key={v} data-pick={`${name}:${v}`} aria-pressed={v === value} onClick={() => pick(v)}>{words}</button>)}
      </div>
    </div>
  );
}

/** The question before a match is ended. The answer is about the match it was put for. */
function Ask({ title, yes, onYes, onNo }: { title: string; yes: string; onYes(): void; onNo(): void }) {
  const box = useRef<HTMLDivElement>(null);
  useEffect(() => box.current?.scrollIntoView({ block: "end" }), []);
  return (
    <div ref={box} class="card center" data-screen="confirm-end" role="alertdialog" aria-label={title}>
      <h2>{title}</h2>
      <p class="big-note">It stops right away, and nobody wins it.</p>
      <button class="primary" data-action="confirm-end" onClick={onYes}>{yes}</button>
      <button data-action="cancel-end" onClick={onNo}>No, keep it</button>
    </div>
  );
}

/** Before the same again without somebody who was in the last one. `alone`: nobody else is left to play with. */
export function Without({ names, alone, yes, no }: { names: string[]; alone: boolean; yes(): void; no(): void }) {
  const box = useRef<HTMLDivElement>(null);
  useEffect(() => box.current?.scrollIntoView({ block: "nearest" }), []);
  return (
    <div ref={box} class="seat-ask" data-screen="confirm-without" role="alertdialog" aria-label={missingWords(names)}>
      <p class="big-note"><b>{missingWords(names)}</b></p>
      <div class="pair">
        <button class="primary" data-action="confirm-without" onClick={yes}>{alone ? "Yes, on my own" : "Yes, start"}</button>
        <button data-action="cancel-without" onClick={no}>No, wait</button>
      </div>
    </div>
  );
}

/** Every choice there is for a match, for `picks`. `guests`: how many play along. */
export function Choices({ picks, options: o, guests, set }: { picks: LocalPicks; options: LocalOptions | null; guests: number; set(patch: Partial<LocalPicks>): void }) {
  const mode = o?.modes.find((m) => m.id === picks.mode) ?? o?.modes[0];
  return (
    <div class="local-choices">
      <Choice name="opponents" label="Opponents" value={picks.opponents} all={opponentChoices(guests).map((n) => [n, n ? String(n) : "Just us"] as [number, string])} pick={(opponents) => set({ opponents })} />
      {picks.opponents > 0 && <Choice name="skill" label="How tough" value={picks.skill} all={SKILLS.map((s, i) => [i + 1, s] as [number, string])} pick={(skill) => set({ skill })} />}
      <Choice name="worms" label="Worms each" value={picks.worms} all={sizes(picks.opponents, o, guests + 1).map((n) => [n, String(n)] as [number, string])} pick={(worms) => set({ worms })} />
      {o && o.maps.length > 0 && (
        <label class="local-choice"><b>Map</b>
          <select data-pick="map" value={picks.map} onChange={(e) => set({ map: (e.target as HTMLSelectElement).value })}>
            <option value="">Surprise me</option>
            {[false, true].map((mod) => {
              const maps = o.maps.filter((m) => m.mod === mod);
              return maps.length > 0 && <optgroup key={String(mod)} label={mod ? "Added maps" : "The game's maps"}>{maps.map((m) => <option key={m.id} value={m.id}>{m.title}</option>)}</optgroup>;
            })}
          </select>
        </label>
      )}
      {o && o.modes.length > 1 && <Choice name="mode" label="Kind of match" value={mode?.id ?? ""} all={o.modes.map((m) => [m.id, m.title] as [string, string])} pick={(id) => set({ mode: id })} />}
      {mode?.blurb && <p class="note-line" data-local-blurb>{mode.blurb}</p>}
      {o && o.left.length > 0 && <div class="note-line" data-local-left>{o.left.map((l) => <p key={l.title}><b>{l.title}</b> can't be played from a phone. {l.why}</p>)}</div>}
    </div>
  );
}

/** Why nothing can be started from here now; "" when it can. A match with nobody else's PC in it can: it is asked about first. */
export function blocked(local: Local, o: LocalOptions | null): string {
  if (local.state === "lobby") return localText("in_lobby");
  if (local.state === "match" && local.online) return localText("online");
  return local.state === "menu" && o && !o.ready ? localText(o.code) : "";
}

/** The start button, with the question before a match that is on is ended. `said`: what is under it. */
export function StartButton({ session, view, picks, guests, label, said }: { session: Session; view: View; picks: LocalPicks; guests: number[]; label: string; said: string }) {
  const { localAsk: ask } = view, local = view.local!;
  const [ending, setEnding] = useState("");   // the match the question is about
  useEffect(() => { if (ending && local.match !== ending) setEnding(""); }, [local.match]);
  const waiting = ask?.ok === null;
  const start = (replace = "") => {
    savePicks(choose(loadPicks(), picks, view.localOptions, guests.length));
    session.localStart(picks, replace, guests);
  };
  if (ending) return <Ask title="End the match on your PC?" yes="Yes, start mine" onNo={() => setEnding("")} onYes={() => { setEnding(""); start(ending); }} />;
  const why = ask?.ok === false ? ask.text : local.note;
  return (
    <div class="start-box">
      {why && <p class="big-note" role="alert" data-local-note>{why}</p>}
      {local.state === "match" && <p class="note-line center">{PARTY_MORE.inMatch}</p>}
      <button class="primary" data-action="local-start" disabled={waiting} onClick={() => (local.state === "match" ? setEnding(local.match) : start())}>{waiting ? PARTY.asking : label}</button>
      <p class="note-line center" role="status" data-who-plays>{said}</p>
      {local.state === "closed" && <p class="note-line center" data-starts>{HOME.starts}</p>}
    </div>
  );
}

const PLAYED = "melange.played-here";
/** A match was started from this phone, so there is one to play again, also with the game closed since. */
export const rememberPlayed = () => { try { localStorage.setItem(PLAYED, "1"); } catch { /* the PC says it, until its game closes */ } };
const playedHere = () => { try { return localStorage.getItem(PLAYED) === "1"; } catch { return false; } };
export const canRepeat = ({ local, localOptions: o }: View) => !!local && !blocked(local, o)
  && ((local.state === "menu" && (local.played || playedHere())) || (local.state === "closed" && playedHere()));

/** "Same again?" on the front page: the last match, with whoever is here, in one tap. */
export function SameAgain({ session, view }: { session: Session; view: View }) {
  const { local, localOptions: o, localAsk: ask } = view;
  const [without, setWithout] = useState(false);
  if (!local) return null;
  const guests = playersOf(view.seats), names = guests.map((s) => seatWords(s, view.seats!.list));
  const picks = fit(loadPicks(), o, guests.length);
  const gone = missing(lastParty(), view.seats);
  const waiting = ask?.ok === null, why = ask?.ok === false ? ask.text : local.note;
  const start = () => { setWithout(false); session.localStart(picks, "", guests.map((s) => s.seat)); };
  return (
    <section class="card again" data-card="again">
      <h2>{HOME.again}</h2>
      <p class="again-what" data-local-picks>{picksWords(picks, o, names)}</p>
      {why && <p class="big-note" role="alert" data-local-note>{why}</p>}
      {without && gone.length > 0 ? <Without names={gone} alone={!guests.length} yes={start} no={() => setWithout(false)} />
        : <button class="primary" data-action="again" disabled={waiting} onClick={() => (gone.length ? setWithout(true) : start())}>{waiting ? PARTY.asking : HOME.playAgain}</button>}
      {!without && (gone.length > 0 ? <p class="note-line center" data-away>{PARTY_MORE.away(gone)}</p> : names.length > 0 && <p class="note-line center">{HOME.stillThere(names)}</p>)}
      {local.state === "closed" && <p class="note-line center">{HOME.starts}</p>}
    </section>
  );
}

/** Under a match played from here: the way out of it. */
export function EndMatch({ session, view }: { session: Session; view: View }) {
  const { local, localAsk: ask } = view;
  const [ending, setEnding] = useState("");
  useEffect(() => { if (ending && local?.match !== ending) setEnding(""); }, [local?.match]);
  if (!local || local.online || (local.state !== "match" && local.state !== "ending")) return null;
  if (ending) return <Ask title="End this match?" yes="Yes, end it" onNo={() => setEnding("")} onYes={() => { setEnding(""); session.localEnd(ending); }} />;
  return (
    <div class="center">
      {ask?.ok === false && <p role="alert" data-local-note>{ask.text}</p>}
      <button class="quiet" data-action="local-end" disabled={local.state === "ending" || ask?.ok === null || !local.match} onClick={() => setEnding(local.match)}>
        {local.state === "ending" ? "Ending the match…" : "End this match…"}
      </button>
    </div>
  );
}
