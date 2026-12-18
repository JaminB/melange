// "Connect phone": one button, one code to scan. The work is done by the phone helper (Melange.exe --phone), which keeps
// running after this window closes; this page asks for it and shows what it says.
import { useEffect, useRef, useState } from "preact/hooks";
import type { Client } from "../../sdk/client";
import { errorText } from "../../sdk/hooks";
import { phoneStatusOf, type PhoneStatus } from "../api";
import { guestsText, PARTY_CODE, partyFullText, viewSaidText, WAYS } from "../copy";
import { Picture } from "../../shell/Art";

function Qr({ rows, label = "Code to scan with your phone" }: { rows: string[]; label?: string }) {
  // Four modules of white margin, and black on white in either theme: cameras expect it.
  const size = rows.length + 8;
  let d = "";
  rows.forEach((row, y) => { for (let x = 0; x < row.length; x++) if (row[x] === "1") d += `M${x + 4} ${y + 4}h1v1h-1z`; });
  return (
    <svg class="la-qr" viewBox={`0 0 ${size} ${size}`} role="img" aria-label={label} shape-rendering="crispEdges">
      <rect width={size} height={size} fill="#fff" />
      <path d={d} fill="#000" />
    </svg>
  );
}

/** One screen with phones round it, or two screens joined: the phone app's emblems (web/phone/src/ui/Ways.tsx). */
function Emblem({ way }: { way: keyof typeof WAYS }) {
  return (
    <svg class="la-way-emblem" viewBox="0 0 62 50" aria-hidden="true">
      {way === "party" ? (
        <>
          <rect x="13" y="4" width="36" height="24" rx="4" fill="#fff" /><rect x="18" y="9" width="26" height="14" rx="2" fill="#ffd92e" />
          <path d="M26 28v5h10v-5M22 34h18" fill="none" />
          <rect x="2" y="30" width="11" height="18" rx="3" fill="#ef3e46" /><rect x="49" y="30" width="11" height="18" rx="3" fill="#2f7fe8" />
          <path d="M8 26c1-5 2-8 5-10M54 26c-1-5-2-8-5-10" fill="none" stroke-dasharray="1 5" />
        </>
      ) : (
        <>
          <rect x="2" y="6" width="24" height="17" rx="3.5" fill="#fff" /><rect x="6" y="10" width="16" height="9" rx="1.5" fill="#ffd92e" /><path d="M10 23v4h8v-4M7 28h14" fill="none" />
          <rect x="36" y="20" width="24" height="17" rx="3.5" fill="#fff" /><rect x="40" y="24" width="16" height="9" rx="1.5" fill="#5fd038" /><path d="M44 37v4h8v-4M41 42h14" fill="none" />
          <path d="M27 12c8 0 15 2 19 7" fill="none" stroke-dasharray="1 5" />
        </>
      )}
    </svg>
  );
}

/** The two ways to play together, so that nobody looks for one in the other. */
const Ways = () => (
  <ul class="la-ways" aria-label="Two ways to play together">
    {(["party", "net"] as const).map((way) => (
      <li key={way} class="lc-card la-way" data-way={way}>
        <div class={`la-way-mark ${way}`}><Emblem way={way} /></div>
        <p><b>{WAYS[way].name}</b> {WAYS[way].text}</p>
      </li>
    ))}
  </ul>
);

/** The open party's code, for a sofa's distance: the same one as on the host's phone. */
const PartyCode = ({ rows, guests }: { rows: string[]; guests: string | null }) => (
  <section class="lc-card la-party" data-phone-party aria-label={PARTY_CODE.alt}>
    <div class="la-party-head la-way-mark party"><Emblem way="party" /><h2>{WAYS.party.name}</h2></div>
    <div class="la-party-in">
      <Qr rows={rows} label={PARTY_CODE.alt} />
      <div class="la-party-text">
        <h3>{PARTY_CODE.title}</h3>
        <p>{PARTY_CODE.how}</p>
        <p>{PARTY_CODE.free}</p>
        {guests ? <p class="la-party-in-now" role="status" data-phone-guests>{guests}</p> : null}
        <p class="la-party-next">{PARTY_CODE.next}</p>
      </div>
    </div>
  </section>
);

/** Long enough for a helper to start and try (it answers within a second or two). */
const ANSWER_MS = 5000;

export function Phone({ client }: { client: Client }) {
  const [status, setStatus] = useState<PhoneStatus>();
  const [error, setError] = useState<string>();
  const [waiting, setWaiting] = useState(false);
  const [copied, setCopied] = useState(false);
  const [confirmForget, setConfirmForget] = useState(false);
  // What the helper said when "Connect phone" was pressed, and when: a code or a new message ends the wait, and so
  // does the same message again once the helper has had time to answer (a retry that fails for the same reason).
  const said = useRef<string | undefined>(undefined);
  const pressed = useRef(0);

  useEffect(() => {
    let dead = false;
    const read = () => client.call<unknown>("launcher.phone.status").then((r) => {
      if (dead) return;
      const s = phoneStatusOf(r);
      setStatus(s);
      if (s.link || (s.message && (s.message !== said.current || Date.now() - pressed.current > ANSWER_MS))) setWaiting(false);
    }).catch(() => {
      // Nothing is known any more: a code that may be used up by now is not left on the screen.
      if (!dead) setStatus((s) => s?.guestCode ? { ...s, guestCode: undefined } : s);
    });
    read();
    const timer = setInterval(read, 1000);
    return () => { dead = true; clearInterval(timer); };
  }, [client]);

  const call = (method: string) => {
    setError(undefined);
    client.call(method).catch((e) => { setWaiting(false); setError(errorText(e)); });
  };
  const connect = () => { said.current = status?.message; pressed.current = Date.now(); setWaiting(true); setCopied(false); call("launcher.phone.connect"); };
  const forget = () => { setConfirmForget(false); call("launcher.phone.forget"); };
  const copy = (link: string) => { navigator.clipboard?.writeText(link).then(() => setCopied(true)).catch(() => {}); };

  const s = status;
  const state = !s?.paired ? undefined
    : s.phoneOnline ? "Your phone is connected."
    : "Your phone is set up. Open Melange on it and it connects by itself.";
  const guests = s?.paired ? guestsText(s.guests) : null;
  const pairing = !!s?.link && s.qr.length > 0;
  // Never beside the owner's own code: a camera would take either.
  const party = s?.paired && !pairing ? s.guestCode : undefined;
  const full = s?.paired && !party ? partyFullText(s.guests) : null;

  return (
    <div data-page="phone">
      <h1 style="margin:0 0 16px;font-size:18px">Play with your phone</h1>
      {s?.message ? <p class="hint warn" role="status" data-phone-message>{s.message}</p> : null}
      {error ? <p class="error" role="alert">{error}</p> : null}
      {party ? <PartyCode rows={party.qr} guests={guests} /> : null}
      {pairing ? (
        <div class="lc-card la-phone" data-phone="pairing">
          <Qr rows={s!.qr} />
          <p style="margin:0">Point your phone's camera at this code. It works once, for five minutes.</p>
          <p style="margin:0">On an iPhone it first shows how to add Melange to your Home Screen. Do that, open Melange there, and scan this code again.</p>
          <div class="row">
            <button class="btn" onClick={() => copy(s!.link!)}>{copied ? "Link copied" : "Copy the link instead"}</button>
          </div>
        </div>
      ) : (
        <div class="lc-card la-phone" data-phone={s?.paired ? "paired" : "none"}>
          {party ? null : <div class="la-phone-art"><Picture kind={s?.phoneOnline ? "party" : s?.paired ? "shell" : "crate"} word={s?.phoneOnline ? "ON!" : undefined} size={104} /></div>}
          {state ? <p style="margin:0" role="status">{state}</p> : (
            <p style="margin:0">Use your phone to pick where your worm goes and earn its aim. No account, nothing to set up: press the button and scan the code.</p>
          )}
          {guests && !party ? <p style="margin:0" role="status" data-phone-guests>{guests}</p> : null}
          {full ? <p style="margin:0" role="status" data-phone-full>{full}</p> : null}
          <div class="row">
            <button class={`btn${s?.paired ? "" : " btn-primary btn-lg"}`} data-action="phone-connect" disabled={waiting} onClick={connect}>
              {waiting ? "Getting a code…" : s?.paired ? "Connect a different phone" : "Connect phone"}
            </button>
            {s?.paired ? (confirmForget
              ? <><button class="btn" data-action="phone-forget-confirm" onClick={forget}>Yes, forget it</button><button class="btn" onClick={() => setConfirmForget(false)}>Keep it</button></>
              : <button class="btn" data-action="phone-forget" onClick={() => setConfirmForget(true)}>Forget phone</button>) : null}
          </div>
        </div>
      )}
      {pairing ? null : <Ways />}
      {s?.view ? (
        <div class="lc-card la-phone" data-phone-view={s.view}>
          {s.viewSaid && s.view !== "asking" ? <p class="hint warn" role="status" data-phone-view-said={s.viewSaid}>{viewSaidText(s.viewSaid, s.view)}</p> : null}
          {s.view === "allowed" ? (
            <>
              <p style="margin:0">Your phone can show the game live while it is on the same Wi-Fi as this PC.</p>
              <div class="row"><button class="btn" data-action="phone-view-stop" onClick={() => call("launcher.phone.stopView")}>Turn off</button></div>
            </>
          ) : (
            <>
              <p style="margin:0">Want to watch the game on your phone? Windows needs your permission once. Press Allow, then answer Yes (Windows may ask for an administrator's password). Until then your phone shows the map. Only devices on your local network can connect in.</p>
              <div class="row"><button class="btn" data-action="phone-view-allow" disabled={s.view === "asking"} onClick={() => call("launcher.phone.allowView")}>{s.view === "asking" ? "Waiting for Windows…" : "Allow"}</button></div>
            </>
          )}
        </div>
      ) : null}
    </div>
  );
}
