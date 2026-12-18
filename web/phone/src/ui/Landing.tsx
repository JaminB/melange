// What a link opens with, before there is a PC to talk to. main.tsx decides which page it is and what a yes does. Package A3
// draws these; until then they are plain, and a party's link asks what a guest's code always did.
import { useState } from "preact/hooks";
import { DOOR, LANDING } from "../app/text";
import { JoinAsk } from "./Guest";

export type LandingPage =
  /** A party's link or code, before the yes. */
  | { kind: "party"; own: boolean; replaces: boolean }
  /** At the door, with no room of this phone's own yet. */
  | { kind: "door"; state: "knocking" | "pc-off" | "full" | "no" | "over" | "busy" }
  /** A link to a lobby. `pc`: this phone has a PC that can join it. `tab`: an iPhone's browser tab. */
  | { kind: "lobby"; pc: boolean; tab: boolean; lobby: string };

export function Landing({ page, yes, no, again }: { page: LandingPage; yes(): void; no(): void; again?(): void }) {
  const [going, setGoing] = useState(false);
  if (page.kind === "party") return <JoinAsk own={page.own} replaces={page.replaces} yes={yes} no={no} />;
  if (page.kind === "door") {
    const waiting = page.state === "knocking" || page.state === "pc-off";
    return (
      <section class="card center" data-screen="door" data-state={page.state}>
        {waiting && <div class="spinner" aria-hidden="true" />}
        <h1>{page.state === "knocking" ? DOOR.knocking : DOOR[page.state]}</h1>
        {page.state === "knocking" && <p class="big-note">{DOOR.asked}</p>}
        {waiting && <p>{DOOR.keep}</p>}
        {again && <button class="primary" data-action="door-again" onClick={again}>{DOOR.again}</button>}
        <button class="quiet" data-action="door-leave" onClick={no}>{waiting ? DOOR.leave : DOOR.ok}</button>
      </section>
    );
  }
  const words = LANDING.net;
  return (
    <section class="card center" data-screen="landing" data-landing="lobby">
      <h1>{page.pc ? words.ask : words.needsPc}</h1>
      <p class="big-note">{page.pc ? words.text : words.needsPcText}</p>
      {page.pc && <button class="primary" data-action="landing-yes" disabled={going} onClick={() => { setGoing(true); yes(); }}>{LANDING.join}</button>}
      <button data-action="landing-no" disabled={going} onClick={() => { setGoing(true); no(); }}>{LANDING.no}</button>
    </section>
  );
}
