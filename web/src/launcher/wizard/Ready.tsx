import { Picture } from "../../shell/Art";
import { useState } from "preact/hooks";
import { errorText } from "../../sdk/hooks";
import { StepHeading } from "../components/StepHeading";
import type { WizardProps } from "./types";

// Fourteen pieces in the theme's colours, each with its own direction, spin and delay.
const COLOURS = ["#ff7a1a", "#ffd92e", "#5fd038", "#35a7ff", "#ef3e46", "#2f7fe8"];
const CONFETTI = Array.from({ length: 14 }, (_, i) => {
  const a = -Math.PI / 2 + ((i - 6.5) / 6.5) * 1.25;
  const d = 70 + ((i * 37) % 50);
  return {
    "--dx": `${Math.round(Math.cos(a) * d * 1.6)}px`, "--dy": `${Math.round(Math.sin(a) * d)}px`, "--spin": `${(i % 2 ? 1 : -1) * (200 + i * 30)}deg`,
    background: COLOURS[i % COLOURS.length], animationDelay: `${(i % 4) * 40}ms`,
  } as Record<string, string>;
});

export function Ready({ client, state, dispatch, onFinish }: WizardProps) {
  const [busy, setBusy] = useState<"launch" | "open">();
  const [error, setError] = useState<string>();
  const path = state.status?.game?.path ?? state.selected ?? "";
  const sunstone = state.pluginsApplied ? state.recommended?.items.find((i) => i.id === "sunstone" && state.choices[i.id]?.enabled) : undefined;
  const quality = sunstone ? String(state.choices[sunstone.id]?.settings.quality ?? sunstone.settings.quality ?? "bold") : "";
  const line = sunstone ? `${sunstone.name} (${quality.charAt(0).toUpperCase()}${quality.slice(1)}) is on.` : "";

  const finish = async (how: "launch" | "open") => {
    setBusy(how);
    setError(undefined);
    try {
      await client.call("launcher.shortcuts", { startMenu: state.shortcuts.startMenu, desktop: state.shortcuts.desktop });
      const launched = how === "launch" ? await client.call<unknown>("launcher.launch") : undefined;
      onFinish?.(launched);
    } catch (e) {
      setError(errorText(e));
    } finally {
      setBusy(undefined);
    }
  };

  return (
    <main class="lw-card" aria-label="You're all set" data-step="ready">
      <div class="lw-body">
        <StepHeading>You're all set</StepHeading>
        <p>Melange is installed in <span class="mono">{path}</span>.{line ? ` ${line}` : ""}</p>
        <div class="lw-ready-art">
          {/* A small burst, once; with reduced motion the pieces are not drawn at all (launcher.css). */}
          <div class="lw-confetti" aria-hidden="true">{CONFETTI.map((c, i) => <i key={i} style={c} />)}</div>
          <Picture kind="party" word={"ALL\nSET!"} size={120} />
        </div>
        <div class="lw-ready-check">
          <label><input type="checkbox" checked={state.shortcuts.startMenu}
                         onChange={(e) => dispatch({ type: "shortcut", which: "startMenu", value: (e.currentTarget as HTMLInputElement).checked })} /> Add a Start menu shortcut to Melange</label>
          <label><input type="checkbox" checked={state.shortcuts.desktop}
                         onChange={(e) => dispatch({ type: "shortcut", which: "desktop", value: (e.currentTarget as HTMLInputElement).checked })} /> Add a desktop shortcut to Melange</label>
        </div>
        {error ? <p class="error" role="alert">{error}</p> : null}
      </div>
      <div class="lw-foot">
        <span />
        <div class="lw-foot-right">
          <button class="btn btn-lg" data-action="open-melange" disabled={!!busy} onClick={() => finish("open")}>Open Melange</button>
          <button class="btn btn-lg btn-primary btn-min" data-action="launch-game" disabled={!!busy} onClick={() => finish("launch")}>
            {busy === "launch" ? <span class="btn-min"><span class="spin" />Launching…</span> : "Launch game"}
          </button>
        </div>
      </div>
    </main>
  );
}
