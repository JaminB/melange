// The host's lobby: say what match you want and let Claude, on the PC, suggest the rules (protocol section 13). The card
// is a window on what the PC holds: a job, a proposal or a decision made there shows here as well. A proposal from an
// assistant connected to the game gets the same card. Everything it says is drawn as plain text.
import { useEffect, useRef, useState } from "preact/hooks";
import type { AiChange, AiItem } from "../app/messages";
import { isAi, type Session, type View } from "../app/session";
import { aiError } from "../app/text";
import { Picture } from "../juice/Art";

const MAX = 500;
const IDEAS = ["A quick match: short turns and low health", "Hand-to-hand weapons only", "Chaos: lots of crates, mines and explosions"];

// Kept in memory while the app is open: half-typed words, and what was sent until the PC has taken it.
const draft = { text: "", sent: "" };

function Describe({ session, busy, follow, label, go, onDone }: {
  session: Session; busy: boolean; follow?: AiItem; label: string; go: string; onDone?: () => void;
}) {
  const [text, setText] = useState(draft.text);
  const area = useRef<HTMLTextAreaElement>(null);
  const put = (t: string) => { draft.text = t; setText(t); };
  useEffect(() => { if (onDone) area.current?.focus(); }, []);
  const length = [...text.trim()].length;
  const send = (e: Event) => {
    e.preventDefault();
    const id = session.aiAsk(text, follow);
    if (id) draft.sent = id;
  };
  return (
    <form class="ai-describe" onSubmit={send}>
      <label for="ai-words">{label}</label>
      <textarea id="ai-words" ref={area} rows={3} dir="auto" value={text} maxLength={1200} placeholder={follow ? "More health, and no mines…" : "Only melee weapons, five minutes, lots of crates…"}
        onInput={(e) => put((e.target as HTMLTextAreaElement).value)} />
      {length > MAX - 100 && <p class="note-line" data-ai-count>{length > MAX ? `${length - MAX} characters too many.` : `${MAX - length} characters left.`}</p>}
      {!follow && !length && (
        <div class="talk-chips" data-ai-ideas>{IDEAS.map((i) => <button type="button" key={i} onClick={() => put(i)}>{i}</button>)}</div>
      )}
      <button type="submit" class="primary" data-action="ai-ask" disabled={busy || !length || length > MAX}>{go}</button>
      {onDone && <button type="button" class="quiet" data-action="ai-cancel" onClick={onDone}>Never mind</button>}
    </form>
  );
}

/** The rows of what changes (also of a saved match put in use, with its own heading). */
export function Changes({ item, title = "What changes" }: { item: { changes: AiChange[]; more: number }; title?: string }) {
  if (!item.changes.length) return null;
  return (
    <>
      <h3>{title}</h3>
      <ul class="ai-changes" data-ai-changes>
        {item.changes.map((c, n) => (
          <li key={n}>
            <b>{c.label}</b>
            <span>{c.from && <><s>{c.from}</s>{" "}<i aria-label="becomes">→</i>{" "}</>}{c.to}</span>
            {c.names && <small>{c.names}</small>}
          </li>
        ))}
      </ul>
      {item.more > 0 && <p class="note-line">…and {item.more} more.</p>}
    </>
  );
}

export function LobbyAi({ session, view }: { session: Session; view: View }) {
  const { ai } = view;
  // What the form under a proposal is for: a change to it, or (once one is in use) something new.
  const [writing, setWriting] = useState<"" | "change" | "new">("");
  const last = view.asks.filter(isAi).at(-1);
  const item = ai?.item ?? null, working = !!ai?.job;
  useEffect(() => {
    if (!last || last.id !== draft.sent || last.ok === null) return;
    draft.sent = "";
    if (!last.ok) return;   // refused: the words are still in the box
    draft.text = "";
    setWriting("");
  }, [last?.id, last?.ok]);
  useEffect(() => { if (working || !item) setWriting(""); }, [working, item?.id]);
  if (!ai) return null;
  const busy = last?.ok === null;
  const refused = last?.ok === false && <p class="big-note" role="alert" data-ai-note={last.code}>{last.text}</p>;
  // How the last request ended, when nothing came of it: also next to the rules in use, which it was then about.
  const outcome = !refused && (
    <>
      {ai.error && <p class="big-note" role="status" data-ai-note={ai.error}>{aiError(ai.error)}</p>}
      {ai.said && <p class="big-note" role="status" data-ai-note="said"><b>Claude:</b> {ai.said}</p>}
    </>
  );

  if (ai.job) {
    const steps = ai.job.steps.length ? ai.job.steps : ["Getting started"];
    return (
      <section class="card ai" data-card="ai" data-ai="working" aria-label="Claude is setting up your match">
        <div class="ai-head"><Picture kind="fuse" size={64} /><h2>Claude is on it…</h2></div>
        {refused}
        <ol class="ai-steps" aria-live="polite">{steps.map((s, n) => <li key={n} data-now={n === steps.length - 1 || undefined}>{s}</li>)}</ol>
        <button data-action="ai-stop" disabled={busy} onClick={() => session.aiStop()}>Stop</button>
      </section>
    );
  }

  if (item) {
    const waiting = item.status === "waiting";
    const who = item.from === "assistant" ? "From an assistant connected to your game" : "Claude's suggestion";
    return (
      <section class="card ai" data-card="ai" data-ai={item.status} data-ai-from={item.from} aria-label={waiting ? "Suggested rules" : "Rules in use"}>
        <p class="ai-who">{waiting ? who : item.live ? "Your table plays by these rules" : "Saved as your rules"}</p>
        <h2>{item.title || "New rules"}</h2>
        {item.summary && <p data-ai-summary>{item.summary}</p>}
        {waiting && <Changes item={item} />}
        {!waiting && !item.live && <p class="big-note" data-ai-note="not-live">To play by them, turn on "Use these rules" in Landsraad on your PC.</p>}
        {waiting && item.stale && <p class="big-note" data-ai-note="stale">Your rules changed since this was made, so it can't be used as it is.{ai.can === "ok" ? " You can ask for a change to it." : ""}</p>}
        {outcome}
        {refused}
        {writing ? (
          <Describe key={writing} session={session} busy={busy} follow={writing === "change" ? item : undefined} onDone={() => setWriting("")}
            label={writing === "change" ? "What should be different?" : "What kind of match do you want?"} go={writing === "change" ? "Ask for the change" : "Ask Claude"} />
        ) : (
          <div class="ai-choose">
            {waiting && !item.stale && <button class="primary" data-action="ai-use" disabled={busy} onClick={() => session.aiDecide("use", item)}>Use it</button>}
            {waiting && <button data-action="ai-no" disabled={busy} onClick={() => session.aiDecide("no", item)}>No thanks</button>}
            {!waiting && item.undo && <button data-action="ai-undo" disabled={busy} onClick={() => session.aiDecide("undo", item)}>Undo</button>}
            {ai.can === "ok" && <button data-action="ai-change" disabled={busy} onClick={() => setWriting("change")}>Change it</button>}
            {!waiting && ai.can === "ok" && <button class="wide" data-action="ai-new" disabled={busy} onClick={() => setWriting("new")}>Something else</button>}
          </div>
        )}
      </section>
    );
  }

  if (ai.can === "setup") return <p class="card note-line center" data-ai="setup">Claude can set up matches for you. Connect it in Landsraad on your PC.</p>;
  if (ai.can !== "ok") return null;
  return (
    <section class="card ai" data-card="ai" data-ai="ask" aria-label="Set up the match with Claude">
      <h2>What shall we play?</h2>
      <p class="note-line">Say it in your own words. Claude, on your PC, works out the rules.</p>
      {outcome}
      {refused}
      <Describe session={session} busy={busy} label="Describe your match" go="Ask Claude" />
    </section>
  );
}
