// The host's saved matches (protocol section 13, "Saved matches"): a short list in the lobby, a tap plays one, and Undo.
// Nothing here needs Claude. Only an id the PC listed is sent back; everything it says is drawn as plain text.
import { useState } from "preact/hooks";
import type { Preset } from "../app/messages";
import { isPresets, type Session, type View } from "../app/session";
import { Changes } from "./LobbyAi";

/** How many show before "Show all". */
const SHORT = 5;

function whyNot(p: Preset): string {
  if (p.why === "mod") return p.needs ? `Needs ${p.needs}, which isn't on your PC or is turned off.` : "Needs a mod that isn't on your PC or is turned off.";
  return "Its rules don't work on your PC any more.";
}

export function LobbyPresets({ session, view }: { session: Session; view: View }) {
  const [all, setAll] = useState(false);
  const { presets } = view;
  if (!presets) return null;
  if (presets.can === "old") return <p class="card note-line center" data-presets="old">To pick a saved match from here, update Landsraad on your PC.</p>;
  const last = view.asks.filter(isPresets).at(-1);
  const busy = last?.ok === null;
  const refused = last?.ok === false && <p class="big-note" role="alert" data-presets-note={last.code}>{last.text}</p>;
  const { list, used } = presets;
  const shown = all ? list : list.slice(0, SHORT);
  const hidden = list.length - shown.length;
  return (
    <section class="card presets" data-card="presets" aria-label="Your saved matches">
      {used && (
        <div data-presets-used={used.id}>
          <p class="ai-who">{used.live ? "Your table plays your saved match" : "Saved as your rules"}</p>
          <h2>{used.name || "Your saved match"}</h2>
          <Changes item={used} title="What changed" />
          {!used.changes.length && <p class="note-line" data-presets-note="same">Nothing changed: these were your rules already.</p>}
          {used.more > 0 && !used.changes.length && <p class="note-line">{used.more} rules changed.</p>}
          {!used.live && <p class="big-note" data-presets-note="not-live">To play by them, turn on "Use these rules" in Landsraad on your PC.</p>}
          {used.undo && (
            <div class="ai-choose">
              <button class="wide" data-action="preset-undo" disabled={busy} onClick={() => session.presetUndo(used)}>Undo</button>
            </div>
          )}
        </div>
      )}
      <h2>{used ? "Or play another one" : "Play a saved match"}</h2>
      {refused}
      {!list.length ? (
        <p class="note-line" data-presets="empty">No saved matches yet. Save one in Landsraad on your PC and it shows up here.</p>
      ) : (
        <ul class="people" data-presets-list>
          {shown.map((p) => (
            <li key={p.id} data-preset={p.id} data-preset-ok={p.ok ? "yes" : "no"}>
              <b>{p.name}<small>{p.ok ? (p.about ? ` · ${p.about}` : "") : ` · ${whyNot(p)}`}</small></b>
              {p.ok && (
                <button data-action="preset-use" aria-label={used?.id === p.id ? `Playing ${p.name}` : `Play ${p.name}`} disabled={busy || used?.id === p.id} onClick={() => session.presetUse(p)}>
                  {used?.id === p.id ? "Playing" : "Play"}
                </button>
              )}
            </li>
          ))}
        </ul>
      )}
      {hidden > 0 && <button class="quiet" data-action="presets-all" onClick={() => setAll(true)}>Show all {list.length}</button>}
      {presets.more > 0 && !hidden && <p class="note-line">…and {presets.more} more on your PC.</p>}
    </section>
  );
}
