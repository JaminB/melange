import { StepHeading } from "../components/StepHeading";
import { WELCOME } from "../copy";
import { Picture } from "../../shell/Art";
import type { WizardProps } from "./types";

export function Welcome({ dispatch }: WizardProps) {
  return (
    <main class="lw-card" aria-label="Welcome" data-step="welcome">
      <div class="lw-body">
        <StepHeading>{WELCOME.title}</StepHeading>
        {WELCOME.body.map((p, i) => <p key={i}>{p}</p>)}
        <WelcomeArt />
      </div>
      <div class="lw-foot">
        <span />
        <div class="lw-foot-right">
          <button class="btn btn-lg btn-primary" data-action="get-started" onClick={() => dispatch({ type: "start" })}>Get started</button>
        </div>
      </div>
    </main>
  );
}

// The same scene as the phone app: sky, a cloud, grass on dirt, a bang in the distance, and a crate parachuting in.
function WelcomeArt() {
  return (
    <div class="lw-welcome-art" aria-hidden="true">
      <svg viewBox="0 0 320 170" focusable="false">
        <g stroke="var(--outline)" stroke-width="3" stroke-linejoin="round" stroke-linecap="round">
          <rect x="2" y="2" width="316" height="166" rx="20" fill="#7cc6ff" />
          <path d="M34 52q-2 -18 16 -16q6 -18 26 -10q18 -6 20 14q14 2 8 14h-62q-10 0 -8 -2z" fill="#fff" />
          <path d="M252 30l8 18l18 -8l-6 19l20 6l-19 9l10 18l-21 -5l-3 20l-13 -16l-16 13l2 -21l-21 -3l19 -10l-12 -17l20 4z" fill="#ff7a1a" />
          <path d="M255 54l5 8l9 -3l-4 9l8 5l-10 2v10l-7 -7l-8 5l3 -10l-9 -4l10 -3z" fill="#ffd92e" stroke="none" />
          <path d="M2 128q40 -26 96 -10t100 0t120 -8v40q0 18 -20 18h-276q-20 0 -20 -18z" fill="#a9672f" />
          <path d="M2 128q40 -26 96 -10t100 0t120 -8v14q-60 -4 -118 8t-100 0t-98 8z" fill="#5fd038" />
        </g>
        <g fill="#6f3f1c"><circle cx="40" cy="152" r="4" /><circle cx="108" cy="146" r="3" /><circle cx="224" cy="150" r="5" /><circle cx="282" cy="140" r="3" /></g>
        <svg x="110" y="10" width="100" height="100" viewBox="0 0 120 120" overflow="visible"><Picture kind="crate" size={120} /></svg>
      </svg>
    </div>
  );
}
