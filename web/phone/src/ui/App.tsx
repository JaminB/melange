import { useEffect, useState } from "preact/hooks";
import type { Session, View } from "../app/session";
import type { Visit } from "../app/visit";
import { Picture } from "../juice/Art";
import type { Inbox } from "../app/inbox";
import { forgetNotes, MATCH_OVER_MS } from "../app/turnNote";
import { Invites } from "./Friends";
import { GuestScreens, VisitOver, WaysOut } from "./Guest";
import { Home } from "./Home";
import { dropLobby, keptLobby } from "../app/lobbyLink";
import { JOIN_OLD, LOBBY } from "../app/text";
import { Match } from "./Match";
import { Connect } from "./Scan";
import { atTable, leaveTable } from "./TableTalk";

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

/** The same for a guest, who has no Melange of their own to open. */
const GUEST_LINK: typeof LINK = {
  ...LINK,
  "no-pc": ["Waiting for the PC", "Melange isn't open on it right now. You'll be back in as soon as it is.", "wait"],
  securing: ["Connecting to the PC…", "This only takes a moment.", "wait"],
};

/** `visit`: this page is a guest's, at another player's PC. `toVisit`: it is not, but there is a visit to go back to. */
export function App({ session, inbox, visit = null, toVisit }: { session: Session; inbox: Inbox | null; visit?: Visit | null; toVisit?: () => void }) {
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
  const guest = session.asGuest;
  const [title, hint, tone] = (guest ? GUEST_LINK : LINK)[view.link];
  // A visit that cannot go on: a code that was no good, or a seat that is gone.
  const over = visit && !connecting && problem && (problem.action === "gone" || (!view.paired && problem.action === "scan"));
  const inMatch = connected && view.status?.game === "match" && view.status.controller;

  return (
    <main data-path={view.path}>
      {/* The trophy button and the announcer's sign sit on the left of this bar (the celebration layer draws them); the light is ours. */}
      <header>
        <span class={`pill ${tone}`} data-link={view.link} role="img" aria-label={view.link === "ready" ? "Connected to the PC" : "Not connected"}
          title={view.link === "ready" ? "Connected" : "Not connected"} />
      </header>
      {inbox && !showConnect && !problem && <Invites session={session} view={view} inbox={inbox} />}
      {!guest && !showConnect && !problem && <Joining view={view} />}
      {toVisit && !inMatch && (
        <section class="card row to-visit" data-card="visit">
          <span class="grow"><b>You're still in at a friend's PC.</b></span>
          <button data-action="to-visit" onClick={toVisit}>Go there</button>
        </section>
      )}
      {over ? <VisitOver text={problem.text} visit={visit} rescan={() => setConnecting(true)} /> : showConnect ? (
        <Connect guest={guest} note={visit ? undefined : problem?.text} onCode={(t) => {
          setConnecting(false);
          // Another PC: the last one's invites and keys go, as when the app is opened from a code.
          void session.pair(t).then((ok) => { if (ok) void inbox?.clear(); });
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
      ) : connected ? <Connected session={session} view={view} visit={visit} /> : (
        <section class="card center" data-screen="waiting">
          <Picture kind="dud" size={120} />
          <div class="spinner" aria-hidden="true" />
          <h1>{title}</h1>
          <p>{hint}</p>
        </section>
      )}
      {guest && !over && !showConnect && view.link !== "ready" && <WaysOut session={session} visit={visit} />}
      {!guest && !showConnect && view.link !== "ready" && problem?.action !== "scan" && (
        <footer><button class="quiet" data-action="other-pc" onClick={() => setConnecting(true)}>Scan a new code</button></footer>
      )}
    </main>
  );
}

/** A lobby's link the player said yes to: how far it is, until the lobby itself is on the screen (below, with Home). */
function Joining({ view }: { view: View }) {
  const [, tick] = useState(0);
  const [seen, setSeen] = useState("");
  const [silent, setSilent] = useState(false);
  const kept = keptLobby() !== null, ready = view.link === "ready";
  const ask = view.asks.filter((c) => c.message.type === "lobby.join").at(-1);
  const mute = kept && ready && !view.lobby;
  useEffect(() => {
    if (!kept) return;
    const t = setInterval(() => tick((n) => n + 1), 5000);   // the yes runs out
    return () => clearInterval(t);
  }, [kept]);
  // A PC that says nothing of lobbies knows no links either.
  useEffect(() => {
    setSilent(false);
    if (!mute) return;
    const t = setTimeout(() => setSilent(true), 8000);
    return () => clearTimeout(t);
  }, [mute]);
  const stop = () => { dropLobby(); tick((n) => n + 1); };
  if (ask?.ok === false) {
    // At a table, the lobby's own card says why.
    if (ask.id === seen || (view.lobby && view.lobby.state !== "none")) return null;
    return (
      <section class="card center" data-screen="lobby-wait" data-state="refused">
        <p class="big-note" role="alert">{ask.text}</p>
        <button data-action="lobby-wait-ok" onClick={() => setSeen(ask.id)}>OK</button>
      </section>
    );
  }
  if (ask?.ok === null) return <section class="card center" data-screen="lobby-wait" data-state="asking"><div class="spinner" aria-hidden="true" /><p>{LOBBY.joining}</p></section>;
  if (!kept) return null;
  if (ready && (silent || view.lobby?.links === false)) {
    return (
      <section class="card center" data-screen="lobby-wait" data-state="old">
        <p class="big-note" role="alert">{JOIN_OLD}</p>
        <button data-action="lobby-wait-ok" onClick={stop}>OK</button>
      </section>
    );
  }
  if (ready) return <section class="card center" data-screen="lobby-wait" data-state="asking"><div class="spinner" aria-hidden="true" /><p>{LOBBY.joining}</p></section>;
  return (
    <section class="card center" data-screen="lobby-wait" data-state="pc-off">
      <h2>{LOBBY.pcOn}</h2>
      <p>{LOBBY.waits}</p>
      <button data-action="lobby-wait-stop" onClick={stop}>{LOBBY.stop}</button>
    </section>
  );
}

function Connected({ session, view, visit }: { session: Session; view: View; visit: Visit | null }) {
  const { status, game } = view;
  // At another table, or none, what was kept for the last goes (match mutes, a half-typed line). The PC names the table:
  // after a reconnect it is not known for a moment (that is not leaving), and a table changed meanwhile is told apart.
  const table = view.chat?.table;
  useEffect(() => { if (table !== undefined) atTable(table); }, [table]);
  const out = !!view.guest && (view.guest.waiting || !!view.guest.over);   // not at the party's table any more
  useEffect(() => { if (out) leaveTable(); }, [out]);
  // A match that ended takes its notes along: the next one's turn keys can be the same.
  const over = status?.game === "menu" || status?.game === "lobby";
  useEffect(() => {
    if (!over) return;
    const t = setTimeout(forgetNotes, MATCH_OVER_MS);
    return () => clearTimeout(t);
  }, [over]);
  if (session.asGuest) return <GuestScreens session={session} view={view} visit={visit} />;
  // Not up and answering, or no match to play from this phone: the clubhouse.
  if (game && game.state !== "running") return <Home session={session} view={view} />;
  if (!status) return <section class="card center"><div class="spinner" /><p>Getting the game…</p></section>;
  if (status.game !== "match" || !status.controller) return <Home session={session} view={view} />;
  return <Match session={session} view={view} />;
}
