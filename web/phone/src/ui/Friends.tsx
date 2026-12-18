// Playing with friends (protocol section 11): invites to answer, the switch that lets friends invite, and the lobby as a
// picnic table with a seat for each player.
import { useEffect, useState } from "preact/hooks";
import { type Inbox, inviteKey, type InboxView } from "../app/inbox";
import type { Invite } from "../app/invite";
import { allow, notifyState } from "../app/push";
import { isRules, type Session, type View } from "../app/session";
import { INVITE_STATE } from "../app/text";
import { Picture } from "../juice/Art";
import { LobbyAi } from "./LobbyAi";
import { LobbyPresets } from "./LobbyPresets";
import { teamShape } from "./MapToken";
import { TableTalk } from "./TableTalk";

export function useInbox(inbox: Inbox): InboxView {
  const [view, setView] = useState(inbox.view);
  useEffect(() => {
    setView(inbox.view);
    return inbox.subscribe(() => setView(inbox.view));
  }, [inbox]);
  return view;
}

const PC_WAIT_MS = 6000;

/** Join: the PC is asked; when it cannot be reached the one who invited is told, and it goes when the PC is back. */
export async function joinInvite(session: Session, inbox: Inbox, key: string) {
  const item = await inbox.join(key);
  if (!item) return;
  session.join(item);
  // Opened from the notification the app is still connecting: the PC is called off only when it stays out of reach.
  setTimeout(() => { if (session.view.join?.ok === null && session.view.link !== "ready") void inbox.pcOff(key); }, PC_WAIT_MS);
}

const left = (ms: number) => (ms > 90_000 ? `${Math.round(ms / 60_000)} minutes` : ms > 45_000 ? "a minute" : "moments");

/** Somebody asking to play: a yellow card, Join and No thanks the same size. No thanks is never followed up. */
function InviteCard({ session, view, inbox, invite, joining }: { session: Session; view: View; inbox: Inbox; invite: Invite; joining: boolean }) {
  const key = inviteKey(invite);
  const pcOff = view.link !== "ready";
  const asking = joining && view.join?.ok !== false;   // refused: Join can be tapped again
  return (
    <section class="card invite center" data-invite={invite.name} role="alertdialog" aria-label={`${invite.name} wants to play`}>
      <Picture kind="crate" size={96} />
      <h1>{invite.name} wants to play!</h1>
      {!asking ? <p class="note-line">{invite.players} of {invite.max} at the table. The invite lasts about {left(invite.msLeft)}.</p>
        : pcOff ? <p class="big-note" data-hint="pc-off">Your PC is off? Turn it on: you'll hop in as soon as your phone can reach it, for {left(invite.msLeft)} more.</p>
        : <p class="big-note">Asking your PC to join…</p>}
      <div class="pair">
        {!asking && <button class="primary" data-action="join" onClick={() => void joinInvite(session, inbox, key)}>Join!</button>}
        <button data-action="decline" onClick={() => void inbox.decline(key)}>No thanks</button>
      </div>
    </section>
  );
}

export function Invites({ session, view, inbox }: { session: Session; view: View; inbox: Inbox }) {
  const { invites, joining } = useInbox(inbox);
  const join = view.join;
  const [dismissed, setDismissed] = useState("");
  return (
    <>
      {join?.ok === false && dismissed !== join.id && (
        <section class="card" data-result="join-refused" role="alert">
          <p class="big-note">{join.text}</p>
          <button onClick={() => setDismissed(join.id)}>OK</button>
        </section>
      )}
      {invites.map((i) => <InviteCard key={inviteKey(i)} session={session} view={view} inbox={inbox} invite={i} joining={joining === inviteKey(i)} />)}
    </>
  );
}

/** Why the last lobby or friend command was refused, if it was. */
function refusal(view: View): string {
  const last = view.asks.filter((c) => !isRules(c)).at(-1);
  return last?.ok === false ? last.text : "";
}

const HOW = "Once you and a Steam friend have both turned this on, and had the game open at the same time, they show up here.";
/** Invites that hold a seat while they are answered. */
const HOLDING = ["sent", "accepted", "starting", "pc_off"];

/** The lobby, when there is one: a picnic table, a seat per player. */
export function Lobby({ session, view }: { session: Session; view: View }) {
  const { lobby } = view;
  if (!lobby) return null;
  // Home shows this instead of its tiles whenever there is a lobby: the controls are there also before the friends are.
  const social = view.social ?? { on: false, friends: [] };
  const state = lobby.state;
  const refused = refusal(view);
  const nameOf = (id: number) => social.friends.find((f) => f.id === id)?.name ?? "A friend";
  const full = lobby.members.length >= lobby.max;
  // The host's own "ready" is what starts the match, so it is not waited for.
  const notReady = lobby.members.filter((m) => !m.you && !m.ready);
  const everyone = lobby.members.length >= 2 && !notReady.length;
  // The PC's note says what it waits for ("Start the game on your PC") or why it gave up: in every state, not only at a table.
  const note = lobby.note && <p class="card big-note" data-lobby-note role="status">{lobby.note}</p>;
  if (state === "starting") return <>{note}<section class="card center" data-lobby="starting"><div class="spinner" /><p>Getting your game ready…</p></section></>;
  if (state === "ingame") {
    return (
      <>
        <section class="card center" data-lobby="ingame"><Picture kind="party" word="GO!" size={96} /><h1>Match on!</h1></section>
        <TableTalk session={session} view={view} mood="idle" />
      </>
    );
  }
  if (state !== "hosting" && state !== "joined") return refused ? <p class="card" role="alert" data-result="refused">{refused}</p> : note || null;
  const waiting = lobby.invites.filter((i) => HOLDING.includes(i.state)).slice(0, Math.max(0, lobby.max - lobby.members.length));
  const empty = Math.max(0, lobby.max - lobby.members.length - waiting.length);
  const reason = lobby.members.length < 2 ? "Invite a friend to the table first."
    : notReady.length ? `Waiting for ${notReady.map((m) => m.name).join(" and ")} to be ready.` : "";
  return (
    <div class="friends" data-screen="friends">
      {refused && <p class="card" role="alert" data-result="refused">{refused}</p>}
      {note}
      <section class="card picnic" data-lobby={state}>
        <h1>{lobby.host ? "Your picnic table" : "At the picnic table"} <small>{lobby.members.length}/{lobby.max}</small></h1>
        <p class="note-line">{lobby.host ? "Everyone ticks Ready, then you start the match." : "Tick Ready. The host starts the match."}</p>
        <ul class="seats">
          {lobby.members.map((m, n) => (
            <li key={`m${n}`} class="seat taken" data-member={m.name}>
              <Seat n={n} ready={!!(m.ready || m.host)} />
              <b>{m.you ? "You" : m.name}</b>
              <span class={m.ready || m.host ? "ticket on" : "ticket"}>{m.host ? "Host" : m.ready ? "Ready ✓" : "Lacing boots…"}</span>
            </li>
          ))}
          {waiting.map((i) => (
            <li key={`i${i.friend}`} class="seat invited" data-seat-invite={nameOf(i.friend)}>
              <span class="plane" aria-hidden="true">✈</span>
              <b>{nameOf(i.friend)}</b>
              <span data-invite-state={i.state}>{INVITE_STATE[i.state] ?? i.state}</span>
            </li>
          ))}
          {Array.from({ length: empty }, (_, n) => <li key={`e${n}`} class="seat empty">Empty seat</li>)}
        </ul>
        {!lobby.host && (
          <button class="primary" data-action="ready" aria-pressed={lobby.ready} disabled={lobby.ready} onClick={() => session.ready(true)}>
            {lobby.ready ? "Ready!" : "I'm ready"}
          </button>
        )}
        {lobby.host && <button class="primary" data-action="start" disabled={!everyone} onClick={() => session.startMatch()}>Start the match</button>}
        {lobby.host && !everyone && <p class="note-line center" data-why>{reason}</p>}
      </section>
      {lobby.host && state === "hosting" && <LobbyAi session={session} view={view} />}
      {lobby.host && state === "hosting" && <LobbyPresets session={session} view={view} />}
      <TableTalk session={session} view={view} mood="lobby" />
      {lobby.host && social.on && (
        <section class="card" data-card="invite-friends">
          <h2>Invite a friend</h2>
          {!social.friends.length && <p>{HOW}</p>}
          <ul class="people">
            {social.friends.map((f) => {
              const sent = lobby.invites.find((i) => i.friend === f.id);
              const seated = lobby.members.some((m) => !m.you && m.name === f.name);
              const holding = seated || (sent && [...HOLDING, "joined"].includes(sent.state));
              return (
                <li key={f.id}>
                  <b>{f.name}<small>{f.inGame ? " · in the game now" : f.online ? " · online" : ""}</small></b>
                  {sent ? <span data-invite-state={sent.state}>{INVITE_STATE[sent.state] ?? sent.state}</span> : seated && <span>At the table</span>}
                  {(!holding || sent?.state === "pc_off") && (
                    <button data-action="invite" data-friend={f.name} disabled={full} onClick={() => session.invite(f.id)}>Invite</button>
                  )}
                </li>
              );
            })}
          </ul>
          {full && <p class="note-line">The table is full.</p>}
        </section>
      )}
      <button class="quiet" data-action="leave" onClick={() => session.leaveLobby()}>{lobby.host ? "Close the lobby" : "Leave the table"}</button>
    </div>
  );
}

/** A seat's token: a team shape and colour per seat, as on the map; a tick on it once the player is ready. */
const Seat = ({ n, ready }: { n: number; ready: boolean }) => (
  <svg class={`seat-token team${n & 3}`} viewBox="-16 -16 32 32" width="52" height="52" aria-hidden="true">
    <path class="shape" d={teamShape(n, 10)} />
    {ready && <path class="tick" d="M-5 0l4 4l7 -8" />}
  </svg>
);

/** The friends switch and managing them: from the clubhouse's Friends tile. */
export function Friends({ session, view }: { session: Session; view: View }) {
  const { social, lobby } = view;
  const [managing, setManaging] = useState(false);
  if (!social || (lobby && !lobby.available)) return null;
  const refused = refusal(view);
  const turnOn = () => {
    session.friendsOn(true);
    // From this tap, the browser will ask its own question about notifications.
    if (notifyState() === "unasked" || notifyState() === "off") void allow().then(() => dispatchEvent(new Event("melange-notify")), () => {});
  };
  return (
    <section class="card" data-card="friends">
      {refused && <p role="alert" data-result="refused">{refused}</p>}
      <h1>Play with friends</h1>
      {social.on ? <p>{social.friends.length ? `${social.friends.length} ${social.friends.length === 1 ? "friend" : "friends"} ready to be invited.` : HOW}</p> : (
        <p>Let your Steam friends who use Melange invite you, and invite them. Your phone can tell you when they do. They only learn that you can be invited.</p>
      )}
      {!social.on && <button class="primary" data-action="friends-on" onClick={turnOn}>Let friends invite me</button>}
      {social.on && <button class="quiet" data-action="manage-friends" onClick={() => setManaging(!managing)}>{managing ? "Done" : "Manage friends"}</button>}
      {social.on && managing && (
        <>
          <ul class="people">
            {social.friends.map((f) => (
              <li key={f.id}>
                <b>{f.name}</b>
                <button data-action="mute-friend" aria-pressed={f.mute} onClick={() => session.setFriend(f.id, { mute: !f.mute })}>{f.mute ? "Muted" : "Mute"}</button>
                <button data-action="block" data-friend={f.name} onClick={() => session.setFriend(f.id, { block: true })}>Block</button>
              </li>
            ))}
            {social.blocked.map((b) => (
              <li key={b.id}><b>{b.name}</b><span>Blocked</span><button data-action="unblock" onClick={() => session.setFriend(b.id, { block: false })}>Unblock</button></li>
            ))}
          </ul>
          <button class="quiet" data-action="friends-off" onClick={() => { setManaging(false); session.friendsOn(false); }}>Stop all invites and forget these friends</button>
        </>
      )}
    </section>
  );
}
