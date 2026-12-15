// Table talk (protocol section 11): quick lines and short text between friends at the same table. A card in the page's
// own flow, so it never covers the map, the board or the clock; the match leaves it out entirely while the player is
// ordering or solving. Everything a friend sent is drawn as plain text.
import { useEffect, useRef, useState } from "preact/hooks";
import { chips, LINES, loadMode, type Mode, type Mood, nextMood, saveMode, shown, TALK_TEXT } from "../app/chat";
import type { Session, View } from "../app/session";
import { Tracker } from "../juice/events";
import { teamShape } from "./MapToken";

// Kept for this table only, in memory: who is muted for the match, a half-typed line, what was last sent.
// `unsent`: typed text sent and not yet answered (by the id of its command), given back if the PC refuses it.
// `at`: the PC's name for the table these belong to ("" for none).
const table = { at: "", muted: new Set<number>(), draft: "", last: null as string | null, open: false, unsent: null as { id: string; text: string } | null };
/** What is kept, for tests. */
export const kept: Readonly<typeof table> = table;
/** The PC names the table it is at ("" for none): at a different one, what was kept for the last goes. */
export function atTable(at: string) {
  if (at === table.at) return;
  leaveTable();
  table.at = at;
}
/** A new table (or none): the match mutes and the draft go. */
export function leaveTable() {
  table.muted.clear();
  table.draft = "";
  table.last = null;
  table.open = false;
  table.unsent = null;
}

/** Muted for this match here, or the friend's Mute (section 11). */
export const isMuted = (view: View, from: number) => table.muted.has(from) || !!view.social?.friends.find((f) => f.id === from)?.mute;

/** The mood of the match for the quick lines, from what the phone saw happen. Call it where it stays mounted. */
export function useMood(view: View): Mood {
  const tracker = useRef(new Tracker());
  const [mood, setMood] = useState<Mood>("idle");
  const apply = (hs: ReturnType<Tracker["tick"]>) => { if (hs.length) setMood((m) => hs.reduce(nextMood, m)); };
  useEffect(() => apply(tracker.current.feed(view, Date.now())), [view]);
  useEffect(() => {
    const t = setInterval(() => apply(tracker.current.tick(Date.now())), 1000);
    return () => clearInterval(t);
  }, []);
  return mood;
}

const Token = ({ seat }: { seat: number }) => (
  seat < 0 ? <span class="talk-token" aria-hidden="true" /> : (
    <svg class={`talk-token shape team${seat & 3}`} viewBox="-12 -12 24 24" width="18" height="18" aria-hidden="true"><path d={teamShape(seat, 8)} /></svg>
  )
);

export function TableTalk({ session, view, mood }: { session: Session; view: View; mood: Mood }) {
  const [mode, setMode] = useState<Mode>(loadMode);
  const [writing, setWriting] = useState(table.open);
  const [draft, setDraft] = useState(table.draft);
  const [menu, setMenu] = useState(false);
  const [, redraw] = useState(0);
  const [unfolded, setUnfolded] = useState<Set<number>>(new Set());
  const input = useRef<HTMLInputElement>(null);
  useEffect(() => { table.draft = draft; }, [draft]);
  useEffect(() => { table.open = writing; if (writing) input.current?.focus(); }, [writing]);
  // What was typed is given back when the PC refuses it (the limit, nobody left to hear): it is not lost with a note.
  useEffect(() => {
    const t = view.talk, u = table.unsent;
    if (!t || !u || t.id !== u.id || t.ok === null) return;
    table.unsent = null;
    if (t.ok === false && t.code !== "moved" && !table.draft) {
      setDraft(u.text);
      setWriting(true);
    }
  }, [view.talk?.id, view.talk?.ok]);
  const chat = view.chat;
  if (!chat || chat.peers < 1) return null;

  const friendMuted = (from: number) => !!view.social?.friends.find((f) => f.id === from)?.mute;
  const muted = (from: number) => table.muted.has(from) || friendMuted(from);
  const choose = (m: Mode) => { saveMode(m); setMode(m); if (m !== "all") setWriting(false); };
  if (mode === "off") {
    return (
      <section class="card talk off row" data-card="table-talk" data-talk="off">
        <span class="grow">Table talk is off.</span>
        <button class="quiet" data-action="talk-on" onClick={() => choose("all")}>Turn on</button>
      </section>
    );
  }
  const lines = shown(chat.items, mode, muted).slice(-5);
  const senders = [...new Map(chat.items.filter((i) => i.from !== 0).map((i) => [i.from, i.name])).entries()];
  const talk = view.talk;
  const note = talk?.ok === false ? talk.text : "";
  const tooLong = [...draft.trim()].length > 120 || new TextEncoder().encode(draft.trim()).length > 400;
  const line = (id: string) => { if (session.say({ line: id })) table.last = id; };
  const send = (e: Event) => {
    e.preventDefault();
    if (tooLong || !draft.trim()) return;
    if (session.say({ text: draft })) {
      table.unsent = { id: session.view.talk?.id ?? "", text: draft };
      setDraft("");
      setWriting(false);
    }
  };

  return (
    <section class="card talk" data-card="table-talk" data-mood={mood} aria-label="Table talk">
      <div class="row">
        <h2 class="grow">Table talk</h2>
        <button class="quiet talk-menu" data-action="talk-menu" aria-expanded={menu} aria-label="Table talk settings" onClick={() => setMenu(!menu)}>⋯</button>
      </div>
      {menu && (
        <div class="talk-settings" data-talk-settings>
          <div class="pair" role="radiogroup" aria-label="What Table talk shows">
            {(["all", "quick", "off"] as Mode[]).map((m) => (
              <button key={m} role="radio" aria-checked={mode === m} data-talk-mode={m} onClick={() => choose(m)}>
                {m === "all" ? "Everything" : m === "quick" ? "Quick lines only" : "Off"}
              </button>
            ))}
          </div>
          {senders.map(([from, name]) => (
            // A friend muted in Friends stays muted whatever is pressed here: said so, not offered.
            <button key={from} data-action="talk-mute" data-friend={name} aria-pressed={muted(from)} disabled={friendMuted(from)}
              onClick={() => { table.muted.has(from) ? table.muted.delete(from) : table.muted.add(from); redraw((n) => n + 1); }}>
              {friendMuted(from) ? `${name} is muted in Friends` : table.muted.has(from) ? `Unmute ${name}` : `Mute ${name} for this match`}
            </button>
          ))}
        </div>
      )}
      {lines.length ? (
        <ul aria-live="polite">
          {lines.map((l) => (
            <li key={l.n} data-talk-item={l.mine ? "you" : l.who} class={l.mine ? "mine" : ""}>
              <Token seat={l.seat} />
              {l.folded && !unfolded.has(l.n) ? (
                <button class="quiet talk-folded" data-action="talk-unfold" onClick={() => setUnfolded(new Set([...unfolded, l.n]))}>{l.who} said something</button>
              ) : (
                // Plain text only: Preact puts these strings in text nodes.
                <span class="talk-words"><b>{l.who}:</b> {l.words}</span>
              )}
            </li>
          ))}
        </ul>
      ) : <p class="note">Say hello to the table.</p>}
      {note && <p class="note-line" role="status" data-talk-note>{note}</p>}
      <div class="talk-chips">
        {chips(mood, table.last, chat.items.length).map((id) => (
          <button key={id} data-line={id} onClick={() => line(id)}>{LINES[id]}</button>
        ))}
        {mode === "all" && <button data-action="talk-write" aria-expanded={writing} aria-label="Type something" onClick={() => setWriting(!writing)}>…</button>}
      </div>
      {mode === "all" && writing && (
        <form class="talk-write row" onSubmit={send}>
          <input ref={input} class="grow" type="text" value={draft} maxLength={160} dir="auto" enterKeyHint="send" autocomplete="off"
            aria-label="Say something to the table" placeholder="Say something nice…" onInput={(e) => setDraft((e.target as HTMLInputElement).value)} />
          <button type="submit" class="primary" data-action="talk-send" disabled={tooLong || !draft.trim()}>Send</button>
        </form>
      )}
      {mode === "all" && writing && tooLong && <p class="note-line" data-talk-note>{TALK_TEXT.too_long}</p>}
    </section>
  );
}
