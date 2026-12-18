// Playing on your own (protocol section 14), or with others here who have a phone each (section 15): one tap starts a
// match of everybody's own team, with the computer's if wanted. A few
// choices are behind "Change"; the PC makes the rest. A match that is on is only ended after a question.
import { useEffect, useRef, useState } from "preact/hooks";
import { choose, fit, lastParty, loadPicks, missing, missingWords, opponentChoices, picksWords, playersOf, savePicks, seatWords, sizes, SKILLS } from "../app/localPicks";
import type { LocalPicks } from "../app/messages";
import type { Session, View } from "../app/session";
import { localText } from "../app/text";
import { Picture } from "../juice/Art";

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

export function LocalMatch({ session, view }: { session: Session; view: View }) {
  const { local, localOptions: o, localAsk: ask } = view;
  const [raw, setRaw] = useState(loadPicks);
  const [open, setOpen] = useState(false);
  const [ending, setEnding] = useState("");   // the match the question is about
  const [without, setWithout] = useState(false);
  useEffect(() => { if (ending && local?.match !== ending) setEnding(""); }, [local?.match]);
  if (!local) return null;
  const guests = playersOf(view.seats), seats = guests.map((s) => s.seat);
  const picks = fit(raw, o, guests.length);
  const set = (patch: Partial<LocalPicks>) => {
    const next = choose(raw, patch, o, guests.length);
    setRaw(next);
    savePicks(next);
  };
  const waiting = ask?.ok === null;
  const refused = ask?.ok === false ? ask.text : "";
  const said = refused || local.note;
  const why = said && <p class="big-note" role="alert" data-local-note>{said}</p>;

  if (local.state === "starting" || local.state === "ending") {
    return (
      <section class="card center" data-card="local" data-local={local.state}>
        <div class="spinner" aria-hidden="true" />
        <p>{local.state === "ending" ? "Ending the match…" : view.game && view.game.state !== "running" ? "Your match starts as soon as the game is up." : "Getting your match ready…"}</p>
      </section>
    );
  }
  if (local.state === "lobby") return <section class="card center" data-card="local" data-local="lobby"><p>{localText("in_lobby")}</p></section>;
  if (local.state === "match" && local.online) return null;   // with other players: nothing to do about it here
  if (local.state === "match" && ending) {
    return <Ask title="End the match on your PC?" yes="Yes, start mine" onNo={() => setEnding("")} onYes={() => { setEnding(""); session.localStart(picks, ending, seats); }} />;
  }
  // The PC said what is missing: one thing to do, and no button that cannot work.
  const lacking = local.state === "menu" && o && !o.ready ? localText(o.code) : "";
  if (lacking) return <section class="card" data-card="local" data-local="missing"><h2>Play a local match</h2><p class="big-note" data-local-note>{lacking}</p></section>;

  const again = local.played && local.state === "menu";
  const gone = again ? missing(lastParty(), view.seats) : [];
  const start = () => { setWithout(false); session.localStart(picks, "", seats); };
  const go = () => { if (local.state === "match") setEnding(local.match); else if (gone.length) setWithout(true); else start(); };
  const mode = o?.modes.find((m) => m.id === picks.mode) ?? o?.modes[0];
  return (
    <section class="card local" data-card="local" data-local={local.state}>
      <div class="ai-head"><Picture kind="crate" size={56} /><div class="grow"><h2>{guests.length ? "Play together" : "Play on your own"}</h2><p class="note-line" data-local-picks>{picksWords(picks, o, guests.map((s) => seatWords(s, view.seats!.list)))}</p></div></div>
      {why}
      {local.state === "match" && <p class="note-line">A match is on at your PC. You'll be asked before it ends.</p>}
      {without && gone.length > 0 ? <Without names={gone} alone={!guests.length} yes={start} no={() => setWithout(false)} />
        : <button class="primary" data-action="local-start" disabled={waiting} onClick={go}>{waiting ? "Asking your PC…" : again ? "Same again" : guests.length ? "Start the match" : "Play a local match"}</button>}
      {local.state === "closed" && <p class="note-line center">This starts the game on your PC too.</p>}
      <button class="quiet" data-action="local-change" aria-expanded={open} onClick={() => setOpen(!open)}>{open ? "Done" : "Change the match"}</button>
      {open && (
        <div class="local-choices">
          <Choice name="opponents" label="Opponents" value={picks.opponents} all={opponentChoices(guests.length).map((n) => [n, n ? String(n) : "Just us"] as [number, string])} pick={(opponents) => set({ opponents })} />
          {picks.opponents > 0 && <Choice name="skill" label="How tough" value={picks.skill} all={SKILLS.map((s, i) => [i + 1, s] as [number, string])} pick={(skill) => set({ skill })} />}
          <Choice name="worms" label="Worms each" value={picks.worms} all={sizes(picks.opponents, o, guests.length + 1).map((n) => [n, String(n)] as [number, string])} pick={(worms) => set({ worms })} />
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
      )}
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
