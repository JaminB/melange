// The invite sheet, the same for both ways to play: a code for who is next to you, a link for who is not, and the people you
// have played with. A phone party's is also there for a guest who wants to bring somebody: then it has the party's link only.
import type { ComponentChildren } from "preact";
import { useEffect, useState } from "preact/hooks";
import { seatWords } from "../app/localPicks";
import type { Session, View } from "../app/session";
import { share } from "../app/share";
import { INVITE, INVITE_STATE, PARTY, SHARE, WAY } from "../app/text";
import { Countdown } from "./Countdown";
import { Qr } from "./Qr";
import { Head, type Way } from "./Ways";

// for text.ts
const WORDS = {
  bringScan: "Next to you? Scan this.",
  bringLink: "One link for everybody. Each one knocks, and the host lets them in.",
  bringSent: "Sent. They knock, and the host lets them in.",
  /** A PC that knows no doors has the one-phone code only. */
  oneSays: "It's for one phone, and it runs out in a few minutes.",
  oneText: "Open this on your phone to play with me at my PC. It's for one phone, and it runs out in a few minutes.",
  oneSent: "Sent. They're in as soon as they open it.",
  again: "Try again",
};
export const appHome = () => location.origin + location.pathname;

/** Invites that hold a seat while they are answered. */
export const HOLDING = ["sent", "accepted", "starting", "pc_off"];

/** "Send a link", with what became of it. The link is there before the tap: a share sheet opens for nothing else. */
export function SendLink({ text, link, said, primary = false, label = INVITE.send, onSent }: { text: string; link: string; said: string; primary?: boolean; label?: string; onSent?(): void }) {
  const [note, setNote] = useState("");
  useEffect(() => setNote(""), [link]);
  const go = async () => {
    const how = await share(text, link);
    setNote(how === "sent" ? said : how === "copied" ? INVITE.copied : how === "failed" ? INVITE.failed : "");
    if (how === "sent" || how === "copied") onSent?.();
  };
  return (
    <>
      <button class={primary ? "primary" : "inv-wide"} data-action="send-link" onClick={() => void go()}>{label}</button>
      {note && <p class="inv-said" role="status" data-said>{note}</p>}
    </>
  );
}

const Sep = ({ children }: { children: ComponentChildren }) => <div class="way-sep">{children}</div>;
const Getting = () => <div class="inv-getting" role="status"><div class="spinner" aria-hidden="true" /><p>{PARTY.getting}</p></div>;
const Code = ({ rows }: { rows: string[] }) => (rows.length ? <div class="inv-qr"><Qr rows={rows} /></div> : <p class="big-note">{PARTY.noCode}</p>);

function PartyInvite({ session, view }: { session: Session; view: View }) {
  const { seats, seatAsk, doorAsk } = view;
  const [, tick] = useState(0);
  useEffect(() => {
    const t = setInterval(() => tick((n) => n + 1), 1000);   // the code runs out
    return () => clearInterval(t);
  }, []);
  if (!seats) return null;
  const { list, max, party } = seats;
  const code = seats.code && seats.code.msLeft > Date.now() - seats.code.at ? seats.code : null;
  const away = list.filter((s) => !s.online), full = list.length >= max;
  const noCode = seatAsk?.message.type === "seat.invite" && seatAsk.ok === false ? seatAsk.text : "";
  const noDoor = doorAsk?.ok === false ? doorAsk.text : "";
  return (
    <>
      {full ? <p class="big-note" data-full>{INVITE.party.full}</p> : (
        <>
          <h2>{INVITE.party.scan}</h2>
          {code ? (
            <>
              <Code rows={code.qr} />
              <p class="inv-clock"><Countdown ms={code.msLeft} at={code.at} /><span>{seats.doors ? INVITE.party.one : WORDS.oneSays}</span></p>
            </>
          ) : noCode ? (
            <><p class="inv-mind" role="alert" data-code-note>{noCode}</p><button data-action="code-again" onClick={() => session.seatInvite()}>{WORDS.again}</button></>
          ) : <Getting />}
        </>
      )}
      {/* With everybody in, a link still helps when somebody on the list is not here: the host can let in another instead. */}
      {(!full || away.length > 0) && (
        <>
          <Sep>{INVITE.party.far}</Sep>
          {!seats.doors ? (code ? <SendLink primary text={WORDS.oneText} link={code.link} said={WORDS.oneSent} /> : <button class="primary" disabled>{INVITE.send}</button>)
            : party && !party.closed ? (
              <>
                <SendLink primary text={SHARE.party} link={party.link} said={INVITE.party.sent} />
                <p class="inv-small">{INVITE.party.link}</p>
                {!!party.rest && party.at + party.rest * 1000 > Date.now() && <p class="inv-mind" role="status" data-door-rests>{PARTY.resting}</p>}
              </>
            ) : (
              <>
                {(noDoor || party?.closed) && <p class="inv-mind" role="alert" data-door={party?.closed || "refused"}>{noDoor || INVITE.party[party!.closed as "tries" | "time"]}</p>}
                {noDoor || party?.closed ? <button class="primary" data-action="new-link" disabled={doorAsk?.ok === null} onClick={() => session.seatDoor(true)}>{INVITE.newLink}</button>
                  : <button class="primary" data-action="send-link" disabled>{INVITE.send}</button>}
              </>
            )}
        </>
      )}
      {away.length > 0 && (
        <>
          <Sep>{INVITE.party.before}</Sep>
          <ul class="inv-people">
            {away.map((s) => (
              <li key={s.seat} data-away={seatWords(s, list)}>
                <span class="grow"><b>{seatWords(s, list)}</b><small>{INVITE.party.still}</small></span>
                <Remind />
              </li>
            ))}
          </ul>
        </>
      )}
    </>
  );
}

function Remind() {
  const [done, setDone] = useState("");
  const go = async () => {
    const how = await share(SHARE.remind, appHome());
    setDone(how === "sent" ? INVITE.net.sent : how === "copied" ? "Copied." : "");
  };
  return <button class="inv-go" data-action="remind" onClick={() => void go()}>{done || INVITE.party.remind}</button>;
}

/** A guest's: the party's link, which the PC tells them while the door is open. */
function BringSomeone({ view }: { view: View }) {
  const party = view.table?.party;
  if (!party) return <p class="big-note">{INVITE.party.full}</p>;
  return (
    <>
      <h2>{WORDS.bringScan}</h2>
      <Code rows={party.qr} />
      <Sep>{INVITE.party.far}</Sep>
      <SendLink primary text={SHARE.party} link={party.link} said={WORDS.bringSent} />
      <p class="inv-small">{WORDS.bringLink}</p>
    </>
  );
}

/** The friends who can be invited with a tap (section 11), and how each invite stands. */
export function FriendList({ session, view }: { session: Session; view: View }) {
  const { lobby, social } = view;
  if (!lobby || !social) return null;
  const full = lobby.members.length >= lobby.max;
  return (
    <ul class="inv-people">
      {social.friends.map((f) => {
        const sent = lobby.invites.find((i) => i.friend === f.id);
        const seated = lobby.members.some((m) => !m.you && m.name === f.name);
        const holding = seated || (sent && [...HOLDING, "joined"].includes(sent.state));
        return (
          <li key={f.id}>
            <span class="grow"><b>{f.name}</b>{(f.inGame || f.online) && <small><i class="inv-light" aria-hidden="true" />{f.inGame ? INVITE.net.inGame : INVITE.net.online}</small>}</span>
            {sent ? <span class="way-ticket" data-invite-state={sent.state}>{INVITE_STATE[sent.state] ?? sent.state}</span> : seated && <span class="way-ticket on">At the table</span>}
            {(!holding || sent?.state === "pc_off") && (
              <button class="inv-go" data-action="invite" data-friend={f.name} disabled={full} onClick={() => session.invite(f.id)}>{INVITE.net.invite}</button>
            )}
          </li>
        );
      })}
    </ul>
  );
}

function LobbyInvite({ session, view }: { session: Session; view: View }) {
  const { lobby, social } = view;
  if (!lobby) return null;
  const { link } = lobby, full = lobby.members.length >= lobby.max;
  return (
    <>
      {full ? <p class="big-note" data-full>{INVITE.net.full}</p> : lobby.links && (
        link ? (
          <>
            <h2>{INVITE.net.scan}</h2>
            <Code rows={link.qr} />
            <p class="inv-small">{INVITE.net.opens}</p>
            <Sep>{INVITE.party.far}</Sep>
            <SendLink primary text={SHARE.net} link={link.link} said={INVITE.net.sent} />
            <p class="inv-small">{INVITE.net.link}</p>
          </>
        ) : <Getting />
      )}
      {social?.on && (
        <>
          <Sep>{INVITE.party.before}</Sep>
          {social.friends.length ? <FriendList session={session} view={view} /> : <p class="inv-small">{INVITE.net.none}</p>}
        </>
      )}
    </>
  );
}

export function InviteSheet({ way, session, view, close }: { way: Way; session: Session; view: View; close(): void }) {
  useEffect(() => {
    const key = (e: KeyboardEvent) => { if (e.key === "Escape") close(); };
    addEventListener("keydown", key);
    return () => removeEventListener("keydown", key);
  }, [close]);
  return (
    <div class="inv-sheet" data-screen="invite" data-way={way} role="dialog" aria-label={INVITE.name}>
      <section class="card way-card">
        <Head way={way} kick={WAY[way]} name={INVITE.name} />
        <div class="way-in center">
          {way === "net" ? <LobbyInvite session={session} view={view} /> : view.guest ? <BringSomeone view={view} /> : <PartyInvite session={session} view={view} />}
          <button class="quiet" data-action="invite-done" onClick={close}>{INVITE.done}</button>
        </div>
      </section>
    </div>
  );
}
