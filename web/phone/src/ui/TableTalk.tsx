// Table talk (protocol section 11): quick lines and short text between friends at the same table. A card in the page's
// own flow, so it never covers the map, the board or the clock; the match leaves it out entirely while the player is
// ordering or solving. Everything a friend sent is drawn as plain text.
import { useEffect, useRef, useState } from "preact/hooks";
import { chips, LINES, loadMode, type Mode, type Mood, nextMood, saveMode, sayer, shown, TALK_TEXT } from "../app/chat";
import { PARTY_FROM } from "../app/messages";
import type { Session, View } from "../app/session";
import { PARTY_TALK } from "../app/text";
import { Tracker } from "../juice/events";
import { teamShape } from "./MapToken";

// Kept for this table only, in memory: who is muted for the match, a half-typed line, what was last sent.
// `unsent`: typed text sent and not yet answered (by the id of its command), given back if the PC refuses it.
// `at`: the PC's name for the table these belong to ("" for none).
const table = { at: "", muted: new Set<number>(), draft: "", last: null as string | null, open: false, unsent: null as { id: string; text: string } | null };
/** What is kept, for tests. */
export const kept: Readonly<typeof table> = table;
/** Who is muted at a party's table that is paused while its host is in a lobby: the PC names the same table again
 *  afterwards (protocol section 15). Never a Steam friend: their lobby does not come back. */
const paused = new Map<string, number[]>();
/** The PC names the table it is at ("" for none): at a different one, what was kept for the last goes. */
export function atTable(at: string) {
  if (at === table.at) return;
  const last = table.at, quiet = [...table.muted].filter((from) => from > PARTY_FROM);
  if (last) paused.delete(last);
  if (last && quiet.length) paused.set(last, quiet);
  while (paused.size > 4) paused.delete(paused.keys().next().value!);
  clear();
  table.at = at;
  for (const from of paused.get(at) ?? []) table.muted.add(from);
}
/** Out of the table for good: nothing of it is kept, nor of a paused one. */
export function leaveTable() {
  clear();
  table.at = "";
  paused.clear();
}
function clear() {
  table.muted.clear();
  table.draft = "";
  table.last = null;
  table.open = false;
  table.unsent = null;
}

/** Muted for this match here, or the friend's Mute (section 11). */
export const isMuted = (view: View, from: number) => table.muted.has(from) || friendMuted(view, from);
/** The friend's own Mute. It says nothing about the people of a phone party, who have other numbers. */
const friendMuted = (view: View, from: number) => from <= PARTY_FROM && !!view.social?.friends.find((f) => f.id === from)?.mute;

// What is shown (everything, quick lines, off) and who is muted change in the card, and the line under the seats follows.
const watchers = new Set<() => void>();
function useTalk(): Mode {
  const [, redraw] = useState(0);
  useEffect(() => {
    const f = () => redraw((n) => n + 1);
    watchers.add(f);
    return () => void watchers.delete(f);
  }, []);
  return mode ??= loadMode();
}
const changed = () => { for (const f of watchers) f(); };
let mode: Mode | null = null;
const setMode = (m: Mode) => { mode = m; changed(); };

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

/** Nobody's shape and colour: a dashed ring. */
const Token = ({ mark }: { mark: number }) => (
  mark < 0 ? <span class="talk-token nobodys" data-mark="none" aria-hidden="true" /> : (
    <svg class={`talk-token shape team${mark}`} data-mark={mark} viewBox="-12 -12 24 24" width="18" height="18" aria-hidden="true"><path d={teamShape(mark, 8)} /></svg>
  )
);

/** The last thing said, in one line under the seats of a party: the card itself is further down, below Start and Ready. */
export function TalkPeek({ view }: { view: View }) {
  const mode = useTalk(), chat = view.chat;
  if (!chat || chat.peers < 1 || mode === "off") return null;
  const last = shown(chat.items, mode, (from) => isMuted(view, from), view.world).at(-1);
  const go = () => {
    const card = document.querySelector<HTMLElement>('[data-card="table-talk"]');
    card?.scrollIntoView({ block: "center", behavior: matchMedia("(prefers-reduced-motion: reduce)").matches ? "auto" : "smooth" });
    card?.focus({ preventScroll: true });
  };
  return (
    <button class="talk-peek" data-action="talk-peek" onClick={go}>
      {last ? <Token mark={last.mark} /> : <span class="talk-dots" aria-hidden="true"><i /><i /><i /></span>}
      <span class="for-readers">Table talk. </span>
      <span key={last?.n} class="talk-last">{!last ? <span>{PARTY_TALK.hello}</span> : last.folded ? <span>{PARTY_TALK.something(last.who)}</span> : <><b>{last.who}:</b> <span>{last.words}</span></>}</span>
    </button>
  );
}

export function TableTalk(props: { session: Session; view: View; mood: Mood }) {
  const chat = props.view.chat;
  if (!chat || chat.peers < 1) return null;
  // What is half typed belongs to one table: at another the card starts anew, before it reads what is kept.
  atTable(chat.table);
  return <Talk key={chat.table} {...props} />;
}

function Talk({ session, view, mood }: { session: Session; view: View; mood: Mood }) {
  const mode = useTalk();
  const [writing, setWriting] = useState(table.open);
  const [draft, setDraft] = useState(table.draft);
  const [menu, setMenu] = useState(false);
  const [unfolded, setUnfolded] = useState<Set<number>>(new Set());
  const input = useRef<HTMLInputElement>(null);
  useEffect(() => { table.draft = draft; }, [draft]);
  useEffect(() => { table.open = writing; }, [writing]);
  // The keyboard comes up for a tap, not for a screen that is there again.
  const tapped = useRef(false);
  useEffect(() => { if (writing && tapped.current) input.current?.focus(); tapped.current = false; }, [writing]);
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
  const chat = view.chat!;
  const muted = (from: number) => isMuted(view, from);
  const choose = (m: Mode) => { saveMode(m); setMode(m); if (m !== "all") setWriting(false); };
  if (mode === "off") {
    return (
      <section class="card talk off row" data-card="table-talk" data-talk="off">
        <span class="grow">Table talk is off.</span>
        <button class="quiet" data-action="talk-on" onClick={() => choose("all")}>Turn on</button>
      </section>
    );
  }
  const lines = shown(chat.items, mode, muted, view.world).slice(-5);
  const senders = [...new Map(chat.items.filter((i) => i.from !== 0).map((i) => [i.from, sayer(i)])).entries()];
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
    <section class="card talk" data-card="table-talk" data-mood={mood} aria-label="Table talk" tabIndex={-1}>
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
            <button key={from} data-action="talk-mute" data-friend={name} aria-pressed={muted(from)} disabled={friendMuted(view, from)}
              onClick={() => { table.muted.has(from) ? table.muted.delete(from) : table.muted.add(from); changed(); }}>
              {friendMuted(view, from) ? `${name} is muted in Friends` : table.muted.has(from) ? `Unmute ${name}` : from > PARTY_FROM ? PARTY_TALK.mute(name) : `Mute ${name} for this match`}
            </button>
          ))}
        </div>
      )}
      {lines.length ? (
        <ul aria-live="polite">
          {lines.map((l) => (
            <li key={l.n} data-talk-item={l.mine ? "you" : l.who} class={l.mine ? "mine" : l.gone ? "gone" : ""}>
              <Token mark={l.mark} />
              {l.folded && !unfolded.has(l.n) ? (
                <button class="quiet talk-folded" data-action="talk-unfold" onClick={() => setUnfolded(new Set([...unfolded, l.n]))}>{PARTY_TALK.something(l.who)}</button>
              ) : (
                // Plain text only: Preact puts these strings in text nodes.
                <span class="talk-words"><b>{l.who}:</b> {l.words}{l.gone && <span class="for-readers"> {PARTY_TALK.left}</span>}</span>
              )}
            </li>
          ))}
        </ul>
      ) : <p class="note">{PARTY_TALK.hello}</p>}
      {note && <p class="note-line" role="status" data-talk-note>{note}</p>}
      <div class="talk-chips">
        {chips(mood, table.last, chat.items.length).map((id) => (
          <button key={id} data-line={id} onClick={() => line(id)}>{LINES[id]}</button>
        ))}
        {mode === "all" && <button data-action="talk-write" aria-expanded={writing} aria-label="Type something" onClick={() => { tapped.current = true; setWriting(!writing); }}>…</button>}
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
