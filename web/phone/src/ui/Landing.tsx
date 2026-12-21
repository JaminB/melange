// What a link opens with, before there is a PC to talk to. main.tsx decides which page it is and what a yes does; this only
// draws. "Join the party?" may be the first that somebody ever sees of Melange, so it explains nothing they need not know.
import { useState } from "preact/hooks";
import { lobbyHref } from "../app/lobbyLink";
import { share } from "../app/share";
import { DOOR, INVITE, LANDING, SHARE } from "../app/text";
import { Head, type Way } from "./Ways";

// for text.ts
export const WAITING = {
  /** The host hears a knock only while Melange is open on their phone. */
  how: "The host lets you in from their phone. They have to open Melange on it to see you knock.",
  noRush: "No rush: your place at the door is kept while this page is open.",
  tell: "Tell them you're here",
  said: "Sent. Now it's up to them.",
  copied: "Copied. Paste it into a message to them.",
  failed: "That didn't work. Give them a shout instead.",
  /** Goes out by the share sheet, with no link in it. */
  knock: "I'm at the door of your phone party! Open Melange on your phone to let me in.",
  pcOff: "I'd love to join your phone party, but Melange isn't on at your PC. Can you open it?",
  old: "Melange on this phone is out of date. Update it, and you knock again.", update: "Update now",
  copy: "Copied. Open Melange, then tap Join with invite.",
  elsewhere: "Is Melange set up somewhere else on this phone?",
  elsewhereText: "Tap Copy invite, open Melange there, and tap Join with invite.",
  sends: "That writes a message for you to send back.",
  pcOn: "Your PC is on.", pcAway: "Can't reach your PC.", pcWait: "You can join all the same: your phone waits for your PC for 10 minutes.",
};

export type LandingPage =
  /** A party's link or code, before the yes. */
  | { kind: "party"; own: boolean; replaces: boolean }
  /** At the door, with no room of this phone's own yet. `old`: the relay takes no app as old as this one. */
  | { kind: "door"; state: "knocking" | "pc-off" | "full" | "resting" | "no" | "over" | "busy" | "old" }
  /** A link to a lobby. `pc`: this phone has a PC that can join it; `online`: whether it answers, once that is known. `tab`:
   *  an iPhone's browser tab. */
  | { kind: "lobby"; pc: boolean; tab: boolean; lobby: string; online?: boolean };

const Facts = ({ way, all }: { way: Way; all: readonly string[] }) => <ul class={`way-facts ${way}`}>{all.map((f) => <li key={f}>{f}</li>)}</ul>;

/** A message to whoever sent the link, by the phone's share sheet. Nothing secret goes out with it. */
export function Tell({ text, label, said, primary = false, action = "tell" }: { text: string; label: string; said: string; primary?: boolean; action?: string }) {
  const [note, setNote] = useState("");
  const go = async () => {
    const how = await share(text, "");
    setNote(how === "sent" ? said : how === "copied" ? WAITING.copied : how === "failed" ? WAITING.failed : "");
  };
  return (
    <>
      <button class={primary ? "primary" : "inv-wide"} data-action={action} onClick={() => void go()}>{label}</button>
      {note && <p class="inv-said" role="status" data-said>{note}</p>}
    </>
  );
}

/** "Copy invite": for the Melange that holds the PC, when the link opened somewhere else. */
function CopyInvite({ lobby }: { lobby: string }) {
  const [said, setSaid] = useState("");
  const copy = () => navigator.clipboard.writeText(lobbyHref(lobby)).then(() => setSaid(WAITING.copy), () => setSaid(`${lobbyHref(lobby)}`));
  return (
    <>
      <button class="inv-wide" data-action="copy-invite" onClick={() => void copy()}>{LANDING.net.copy}</button>
      {said && <p class="inv-said" role="status" data-said>{said}</p>}
    </>
  );
}

export function Landing({ page, yes, no, again }: { page: LandingPage; yes(): void; no(): void; again?(): void }) {
  const [going, setGoing] = useState(false);
  const go = (then: () => void) => () => { setGoing(true); then(); };
  if (page.kind === "party") {
    const words = LANDING.party;
    return (
      <section class="card way-card" data-screen="landing" data-landing="party">
        <Head way="party" kick={LANDING.kick} />
        <div class="way-in center">
          <h2 class="inv-ask">{words.ask}</h2>
          <p class="big-note">{words.text}</p>
          <Facts way="party" all={words.facts} />
          {page.replaces && <p class="inv-mind" data-replaces>{words.replaces}</p>}
          <button class="primary inv-yes" data-action="join-yes" disabled={going} onClick={go(yes)}>{LANDING.join}</button>
          <button class="inv-wide" data-action="join-no" disabled={going} onClick={go(no)}>{LANDING.no}</button>
          {page.own && <p class="inv-small" data-own>{words.own}</p>}
          <p class="inv-small">{words.stranger}</p>
        </div>
      </section>
    );
  }
  if (page.kind === "door") {
    const { state } = page, waiting = state === "knocking" || state === "pc-off";
    return (
      <section class="card way-card" data-screen="door" data-state={state}>
        <Head way="party" kick={LANDING.kick} />
        <div class="way-in center">
          {waiting && <div class="spinner" aria-hidden="true" />}
          {state === "knocking" ? <><h2 class="inv-ask">{DOOR.knocking}</h2><p class="big-note">{DOOR.asked}</p></>
            : <p class="big-note" role={waiting ? "status" : "alert"}>{state === "old" ? WAITING.old : DOOR[state]}</p>}
          {waiting && <p class="inv-small">{DOOR.keep}</p>}
          {state === "pc-off" && <Tell text={WAITING.pcOff} label={WAITING.tell} said={WAITING.said} />}
          {again && <button class="primary" data-action="door-again" onClick={again}>{state === "old" ? WAITING.update : DOOR.again}</button>}
          <button class={waiting ? "quiet" : "inv-wide"} data-action="door-leave" onClick={no}>{waiting ? DOOR.leave : DOOR.ok}</button>
        </div>
      </section>
    );
  }
  const words = LANDING.net;
  if (page.pc) {
    return (
      <section class="card way-card" data-screen="landing" data-landing="lobby">
        <Head way="net" kick={LANDING.kick} />
        <div class="way-in center">
          <h2 class="inv-ask">{words.ask}</h2>
          <p class="big-note">{words.text}</p>
          {page.online !== undefined && <p class={`pc-line ${page.online ? "good" : "wait"}`} data-pc={page.online ? "on" : "off"}><i class="light" aria-hidden="true" />{page.online ? WAITING.pcOn : WAITING.pcAway}</p>}
          {page.online === false && <p class="inv-small">{WAITING.pcWait}</p>}
          <div class="inv-pair">
            <button class="primary" data-action="landing-yes" disabled={going} onClick={go(yes)}>{LANDING.join}</button>
            <button data-action="landing-no" disabled={going} onClick={go(no)}>{LANDING.no}</button>
          </div>
          <p class="inv-small">{words.friends}</p>
        </div>
      </section>
    );
  }
  return (
    <>
      <section class="card way-card" data-screen="landing" data-landing="lobby">
        <Head way="net" kick={LANDING.kick} />
        <div class="way-in">
          <h2 class="inv-ask">{words.needsPc}</h2>
          <p class="big-note">{words.needsPcText}</p>
          <ul class="inv-people">
            <li><span class="grow"><b>{words.have}</b><small>{words.haveText}</small></span></li>
            <li><span class="grow"><b>{words.haveNot}</b><small>{words.haveNotText}</small></span></li>
          </ul>
          <Tell action="ask-party" primary text={SHARE.askParty} label={words.askParty} said={INVITE.net.sent} />
          <p class="inv-small center">{WAITING.sends}</p>
        </div>
      </section>
      <section class="card" data-card="copy-invite">
        <h2>{page.tab ? words.iphone : WAITING.elsewhere}</h2>
        <p>{page.tab ? words.iphoneText : WAITING.elsewhereText}</p>
        <CopyInvite lobby={page.lobby} />
      </section>
      <button class="quiet inv-foot" data-action="landing-no" disabled={going} onClick={go(no)}>{LANDING.no}</button>
    </>
  );
}
