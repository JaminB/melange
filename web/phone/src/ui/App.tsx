import { useEffect, useState } from "preact/hooks";
import type { Session, View } from "../app/session";
import { Connect } from "./Scan";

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

export function App({ session }: { session: Session }) {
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
    <main>
      <header>
        <span class={`pill ${tone}`} data-link={view.link} role="img" aria-label={view.link === "ready" ? "Connected to your PC" : "Not connected"}
          title={view.link === "ready" ? "Connected" : "Not connected"} />
      </header>
      {showConnect ? (
        <Connect note={problem?.text} onCode={(t) => { setConnecting(false); void session.pair(t); }}
          onCancel={connecting ? () => setConnecting(false) : undefined} />
      ) : problem ? (
        <section class="card" data-screen="problem">
          <p class="big-note" role="alert">{problem.text}</p>
          {problem.action === "scan" && <button class="primary" onClick={() => setConnecting(true)}>Scan a new code</button>}
          {problem.action === "scan" && view.link === "ready" && <button class="quiet" data-action="dismiss" onClick={() => session.dismiss()}>OK</button>}
          {problem.action === "use-here" && <button class="primary" data-action="use-here" onClick={() => session.useHere()}>Use it here</button>}
          {problem.action === "reload" && <button class="primary" onClick={() => location.reload()}>Update now</button>}
        </section>
      ) : connected ? <Connected view={view} /> : (
        <section class="card center" data-screen="waiting">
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

// Paired and talking to the PC: what the PC says, and the way to another PC.
function Connected({ view }: { view: View }) {
  const note = view.status?.message;
  return (
    <>
      <section class="card clubhouse center" data-screen="status">
        <h1>Connected to your PC</h1>
        {note ? <p class="note-line" role="alert">{note}</p> : <p class="note-line">Keep Melange running on your PC.</p>}
      </section>
      <footer class="settings">
        <button class="quiet" data-action="other-pc" onClick={() => dispatchEvent(new Event("melange-rescan"))}>Connect to a different PC</button>
      </footer>
    </>
  );
}
