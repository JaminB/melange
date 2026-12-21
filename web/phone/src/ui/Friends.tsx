// Playing with friends (protocol section 11): invites to answer, the switch that lets friends invite, and the lobby of a
// network game with a seat for each player and the ways to invite.
import { useEffect, useState } from "preact/hooks";
import { type Inbox, inviteKey, type InboxView } from "../app/inbox";
import type { Invite } from "../app/invite";
import { allow, notifyState } from "../app/push";
import { isRules, type Session, type View } from "../app/session";
import { share } from "../app/share";
import { CHAT_HINT, countWords, INVITE, INVITE_STATE, LANDING, LOBBY, PARTY, SHARE } from "../app/text";
import { wantParty } from "../app/visit";
import { Picture } from "../juice/Art";
import { parseLink } from "../proto/link";
import { FriendList, HOLDING, InviteSheet } from "./InviteSheet";
import { LobbyAi } from "./LobbyAi";
import { LobbyPresets } from "./LobbyPresets";
import { TableTalk } from "./TableTalk";
import { type GridSeat, Head, SeatGrid } from "./Ways";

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
/** The lobby, when there is one. */
export function Lobby({ session, view }: { session: Session; view: View }) {
  const { lobby } = view;
  const [inviting, setInviting] = useState(false);
  const [instead, setInstead] = useState(false);
  const [leaving, setLeaving] = useState(false);
  const [said, setSaid] = useState("");
  if (!lobby) return null;
  const sendLink = async () => {
    if (!lobby.link) return;
    const how = await share(SHARE.net, lobby.link.link);
    setSaid(how === "sent" ? INVITE.net.sent : how === "copied" ? INVITE.copied : how === "failed" ? INVITE.failed : "");
  };
  // The party screen is Home's, which looks for this note when it opens: so the app opens again, once the lobby is closed.
  const toParty = () => {
    setLeaving(true);
    const off = session.subscribe(() => {
      if (session.view.lobby?.state !== "none") return;
      off();
      clearTimeout(late);
      wantParty();
      location.reload();
    });
    const late = setTimeout(() => { off(); setLeaving(false); }, 10_000);   // the PC did not close it: it can be asked again
    session.leaveLobby();
  };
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
  // What turns on chat, while nobody at the table can chat with this phone. A friend who can be invited already is linked:
  // their phone's chat is about to come, or their Melange has none.
  const others = lobby.members.filter((m) => !m.you).map((m) => m.name);
  const hint = !view.social || view.chat?.peers || !others.length ? "" : !social.on ? "off" : others.some((n) => social.friends.some((f) => f.name === n)) ? "" : "waiting";
  const waiting = lobby.invites.filter((i) => HOLDING.includes(i.state)).slice(0, Math.max(0, lobby.max - lobby.members.length));
  const reason = lobby.members.length < 2 ? "Invite a friend to the table first."
    : notReady.length ? `Waiting for ${notReady.map((m) => m.name).join(" and ")} to be ready.` : "";
  return (
    <div class="friends" data-screen="friends">
      {refused && <p class="card" role="alert" data-result="refused">{refused}</p>}
      {note}
      <section class="card way-card" data-lobby={state}>
        <Head way="net" kick={lobby.host ? LOBBY.yours : LOBBY.at} count={countWords(lobby.members.length, lobby.max)} />
        <div class="way-in">
          <SeatGrid max={lobby.max} seats={[
            ...lobby.members.map((m, place): GridSeat => ({
              key: `m${place}`, place, name: m.you ? PARTY.you : m.name, ticket: m.host ? PARTY.host : m.ready ? PARTY.ready : "Lacing boots…", tone: m.ready || m.host ? "ready" : undefined,
              marks: { "data-member": m.name },
            })),
            ...waiting.map((i, n): GridSeat => ({
              key: `i${i.friend}`, place: lobby.members.length + n, name: nameOf(i.friend), ticket: INVITE_STATE[i.state] ?? i.state, tone: "off",
              marks: { "data-seat-invite": nameOf(i.friend) },
            })),
          ]} empty={lobby.host && (lobby.link || social.on) && <button data-action="open-invite" onClick={() => setInviting(true)}>{LOBBY.invite}</button>} />
          {!lobby.host && (
            <button class="primary" data-action="ready" aria-pressed={lobby.ready} disabled={lobby.ready} onClick={() => session.ready(true)}>
              {lobby.ready ? "Ready!" : "I'm ready"}
            </button>
          )}
          {lobby.host && <button class="primary" data-action="start" disabled={!everyone} onClick={() => session.startMatch()}>{PARTY.start}</button>}
          <p class="inv-small center" data-why={lobby.host && !everyone ? "" : undefined}>{!lobby.host ? "Tick Ready. The host starts the match." : everyone ? "Everybody's ready." : reason}</p>
        </div>
      </section>
      {lobby.host && (
        <section class="card" data-card="invite-friends">
          <h2>{LOBBY.invite}</h2>
          {lobby.link && !full && (
            <>
              <div class="inv-pair inv-ways"><button data-action="show-code" onClick={() => setInviting(true)}>{LOBBY.code}</button><button data-action="send-link" onClick={() => void sendLink()}>{LOBBY.link}</button></div>
              {said && <p class="inv-said" role="status" data-said>{said}</p>}
            </>
          )}
          {full && <p class="inv-small">{INVITE.net.full}</p>}
          {social.on && (social.friends.length ? <FriendList session={session} view={view} /> : <p>{INVITE.net.none}</p>)}
          <p class="inv-small">{LOBBY.needs}</p>
          {view.seats && <p class="inv-small">{LOBBY.without} <button class="quiet inv-inline" data-action="party-instead" onClick={() => setInstead(true)}>{LOBBY.partyInstead}</button></p>}
          {instead && (
            <div class="inv-mind" data-screen="confirm-party" role="alertdialog" aria-label={LOBBY.partyAsk}>
              <p class="big-note">{LOBBY.partyAsk}</p>
              <div class="inv-pair"><button class="primary" data-action="confirm-party" disabled={leaving} onClick={toParty}>Yes</button><button data-action="cancel-party" onClick={() => setInstead(false)}>No, stay</button></div>
            </div>
          )}
        </section>
      )}
      {hint && (
        <section class="card center" data-card="next-time" data-chat-hint={hint}>
          {hint === "off" ? (
            <>
              <p class="big-note">{CHAT_HINT.off} {LOBBY.nextTime}</p>
              <button class="inv-wide" data-action="friends-on" onClick={() => letFriendsInvite(session)}>{LOBBY.friendsOn}</button>
            </>
          ) : <><p class="big-note" role="status">{CHAT_HINT.waiting(others)}</p><p class="inv-small">{CHAT_HINT.where}</p></>}
        </section>
      )}
      {lobby.host && state === "hosting" && <LobbyAi session={session} view={view} />}
      {lobby.host && state === "hosting" && <LobbyPresets session={session} view={view} />}
      <TableTalk session={session} view={view} mood="lobby" />
      {inviting && <InviteSheet way="net" session={session} view={view} close={() => setInviting(false)} />}
      <button class="quiet" data-action="leave" onClick={() => session.leaveLobby()}>{lobby.host ? "Close the lobby" : "Leave the table"}</button>
    </div>
  );
}

/** "Let friends invite me", from this tap. */
function letFriendsInvite(session: Session) {
  session.friendsOn(true);
  // The browser will ask its own question about notifications.
  if (notifyState() === "unasked" || notifyState() === "off") void allow().then(() => dispatchEvent(new Event("melange-notify")), () => {});
}

/** An invite that was copied in the browser, brought to the app that has the PC: the clipboard if the phone lets it be read,
 *  else a field to paste it into. Only invites: the code of a PC is not one. */
export function JoinWithInvite({ session }: { session: Session }) {
  const [open, setOpen] = useState(false);
  const [text, setText] = useState("");
  const [wrong, setWrong] = useState(false);
  const take = (value: string): boolean => {
    const p = parseLink(value);
    const good = p.ok ? p.guest : p.why === "lobby";
    if (good) void session.pair(value);
    return good;
  };
  const tap = async () => {
    let held = "";
    try { held = (await navigator.clipboard?.readText?.()) ?? ""; } catch { /* not allowed: pasted by hand */ }
    if (!take(held)) setOpen(true);
  };
  if (!open) return <button class="inv-wide" data-action="join-with-invite" onClick={() => void tap()}>{LANDING.net.joinWith}</button>;
  return (
    <form class="inv-paste" data-screen="paste-invite" onSubmit={(e) => { e.preventDefault(); setWrong(!take(text)); }}>
      <label for="invite-link">{PASTE}</label>
      <input id="invite-link" type="text" autocomplete="off" autocapitalize="off" spellcheck={false} value={text} onInput={(e) => { setText(e.currentTarget.value); setWrong(false); }} />
      {wrong && <p class="error" role="alert">{NOT_INVITE}</p>}
      <button class="primary" type="submit" disabled={!text.trim()}>{LANDING.join}</button>
    </form>
  );
}
// for text.ts
const PASTE = "Paste the invite you copied";
const NOT_INVITE = "That isn't an invite. Copy the whole link your friend sent you.";

/** The friends switch and managing them: from the clubhouse's Friends tile. */
export function Friends({ session, view }: { session: Session; view: View }) {
  const { social, lobby } = view;
  const [managing, setManaging] = useState(false);
  if (!social || (lobby && !lobby.available)) return null;
  const refused = refusal(view);
  return (
    <section class="card" data-card="friends">
      {refused && <p role="alert" data-result="refused">{refused}</p>}
      <h1>Play with friends</h1>
      {social.on ? <p>{social.friends.length ? `${social.friends.length} ${social.friends.length === 1 ? "friend" : "friends"} ready to be invited.` : HOW}</p> : (
        <p>Let your Steam friends who use Melange invite you, and invite them. Your phone can tell you when they do. They only learn that you can be invited.</p>
      )}
      {!social.on && <button class="primary" data-action="friends-on" onClick={() => letFriendsInvite(session)}>Let friends invite me</button>}
      {lobby?.links && <JoinWithInvite session={session} />}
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
