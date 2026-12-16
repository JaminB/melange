import { useEffect, useState } from "preact/hooks";
import type { Session, View } from "../app/session";
import { Picture } from "../juice/Art";
import type { Inbox } from "../app/inbox";
import { forgetNotes, MATCH_OVER_MS } from "../app/turnNote";
import { Invites } from "./Friends";
import { Home } from "./Home";
import { Match } from "./Match";
import { Connect } from "./Scan";
import { atTable } from "./TableTalk";

function useView(session: Session): View {
  const [view, setView] = useState(session.view);
  useEffect(() => {
    setView(session.view);
    return session.subscribe(() => setView(session.view));
  }, [session]);
  return view;
}

const LINK: Record<string, [string, string, string]> = {
  offline: ["Connecting…", "Check that your phone is online.", "bad"],
  "no-pc": ["Waiting for your PC", "Open Melange on your PC and leave it running.", "wait"],
  securing: ["Connecting to your PC…", "This only takes a moment.", "wait"],
  ready: ["Connected", "", "good"],
};

export function App({ session, inbox }: { session: Session; inbox: Inbox }) {
  const view = useView(session);
  const [connecting, setConnecting] = useState(false);
  useEffect(() => {
    const rescan = () => setConnecting(true);
    addEventListener("melange-rescan", rescan);
    return () => removeEventListener("melange-rescan", rescan);
  }, []);
  if (!view.loaded) return null;
  const { problem } = view;
  const connected = view.link === "ready" && !problem;
  const showConnect = connecting || (!view.paired && (!problem || problem.action === "scan"));
  const [title, hint, tone] = LINK[view.link];

  return (
    <main data-path={view.path}>
      {/* The trophy button and the announcer's sign sit on the left of this bar (the celebration layer draws them); the light is ours. */}
      <header>
        <span class={`pill ${tone}`} data-link={view.link} role="img" aria-label={view.link === "ready" ? "Connected to your PC" : "Not connected"}
          title={view.link === "ready" ? "Connected" : "Not connected"} />
      </header>
      {!showConnect && !problem && <Invites session={session} view={view} inbox={inbox} />}
      {showConnect ? (
        <Connect note={problem?.text} onCode={(t) => {
          setConnecting(false);
          // Another PC: the last one's invites and keys go, as when the app is opened from a code.
          void session.pair(t).then((ok) => { if (ok) void inbox.clear(); });
        }}
          onCancel={connecting ? () => setConnecting(false) : undefined} />
      ) : problem ? (
        <section class="card" data-screen="problem">
          <p class="big-note" role="alert">{problem.text}</p>
          {problem.action === "scan" && <button class="primary" onClick={() => setConnecting(true)}>Scan a new code</button>}
          {problem.action === "scan" && view.link === "ready" && <button class="quiet" data-action="dismiss" onClick={() => session.dismiss()}>OK</button>}
          {problem.action === "use-here" && <button class="primary" data-action="use-here" onClick={() => session.useHere()}>Use it here</button>}
          {problem.action === "reload" && <button class="primary" onClick={() => location.reload()}>Update now</button>}
        </section>
      ) : connected ? <Connected session={session} view={view} /> : (
        <section class="card center" data-screen="waiting">
          <Picture kind="dud" size={120} />
          <div class="spinner" aria-hidden="true" />
          <h1>{title}</h1>
          <p>{hint}</p>
        </section>
      )}
      {!showConnect && view.link !== "ready" && problem?.action !== "scan" && (
        <footer><button class="quiet" data-action="other-pc" onClick={() => setConnecting(true)}>Scan a new code</button></footer>
      )}
    </main>
  );
}

function Connected({ session, view }: { session: Session; view: View }) {
  const { status, game } = view;
  // At another table, or none, what was kept for the last goes (match mutes, a half-typed line). The PC names the table:
  // after a reconnect it is not known for a moment (that is not leaving), and a table changed meanwhile is told apart.
  const table = view.chat?.table;
  useEffect(() => { if (table !== undefined) atTable(table); }, [table]);
  // A match that ended takes its notes along: the next one's turn keys can be the same.
  const over = status?.game === "menu" || status?.game === "lobby";
  useEffect(() => {
    if (!over) return;
    const t = setTimeout(forgetNotes, MATCH_OVER_MS);
    return () => clearTimeout(t);
  }, [over]);
  // Not up and answering, or no match to play from this phone: the clubhouse.
  if (game && game.state !== "running") return <Home session={session} view={view} />;
  if (!status) return <section class="card center"><div class="spinner" /><p>Getting the game…</p></section>;
  if (status.game !== "match" || !status.controller) return <Home session={session} view={view} />;
  return <Match session={session} view={view} />;
}
