// Start-up: the session, the events a phone throws at it (foreground, network, a new code), wake lock and updates.
import { render } from "preact";
import type { Kept } from "./app/arsenal";
import { rtcPeer } from "./app/direct";
import { Inbox, type Stored } from "./app/inbox";
import { relayHttp } from "./app/invite";
import { idbValue } from "./app/kv";
import type { Social } from "./app/messages";
import { RelayTransport } from "./app/relay";
import { type PairingLink, parseLink } from "./proto/link";
import { Session } from "./app/session";
import { startJuice } from "./juice/Juice";
import { clearNudges, endpoint, notifyState, unsubscribe } from "./app/push";
import { idbStore } from "./app/store";
import { App } from "./ui/App";
import { joinInvite } from "./ui/Friends";
import { Install, needsInstall } from "./ui/Install";
import { Landing, type LandingPage } from "./ui/Landing";
import { b64, unb64 } from "./proto/bytes";
import { generateKeyPair, pairedJoin } from "./proto/crypto";
import { knock } from "./app/door";
import { followLobby, keepLobby } from "./app/lobbyLink";
import { forgetVisitNotes, setVisiting } from "./app/keep";
import { holds, markScanned, setStaying, sideFor, staying, type Visit, wantParty, wasScanned } from "./app/visit";
import type { Saved } from "./app/store";

/** Loads the app again, on whichever side fits; `hash`: a code or a tapped invite it is to open with. */
function reopen(hash = "") {
  history.replaceState(null, "", location.pathname + location.search + hash);
  location.reload();
}
/** Join tapped on the notification: the invite is read first. */
async function joinFrom(inbox: Inbox, key: string) {
  await inbox.refresh();
  await joinInvite(session, inbox, key);
}
function takeJoin(): string | undefined {
  const m = /^#join=([^&]+)$/.exec(location.hash);
  if (!m) return undefined;
  history.replaceState(null, "", location.pathname + location.search);
  return decodeURIComponent(m[1]);
}

/** A pairing code in the address is taken out of it at once, so it does not linger in history. */
function takeCode(): string | undefined {
  if (!/[#&]p=/.test(location.hash)) return undefined;
  const link = location.href;
  history.replaceState(null, "", location.pathname + location.search);
  return link;
}
/** The friends' keys belong to the PC that gave them: only a real code (for another PC, perhaps) puts them away. A link
 *  that is no code changes nothing here. */
const isCode = (link: string | undefined): link is string => !!link && parseLink(link).ok;

/** The lobby a link leads to (protocol section 11), "" for any other link. */
const lobbyOf = (link: string | undefined) => { const p = link ? parseLink(link) : null; return p && !p.ok && p.why === "lobby" ? p.lobby : ""; };
const guestCode = (link: string | undefined) => { const p = link ? parseLink(link) : null; return !!p?.ok && p.guest; };

// A visit to another player's PC (protocol section 15) has a store of its own: the phone's own PC, its key, its friends and
// their keys are not touched by it.
const VISIT = "melange-visit";
const ownStore = idbStore(), visitStore = idbStore(VISIT);
/** A database that does not answer must not keep the app from opening. */
const look = (s: typeof ownStore) => Promise.race<Saved>([s.load().catch(() => ({})), new Promise((ok) => setTimeout(() => ok({}), 2000))]);

const hashOf = (link: string) => `#${link.trim().split("#")[1]}`;
/** Loads the app again with a code the player scanned, or said yes to. */
const follow = (link: string) => { markScanned(hashOf(link)); reopen(hashOf(link)); };

const opened = takeCode(), join = takeJoin();
const scanned = wasScanned(opened ? hashOf(opened) : "");
const [own, away] = await Promise.all([look(ownStore), look(visitStore)]);
const given = opened ? parseLink(opened) : null;
/** The link of this phone's own party: no guest of one's own PC, but the party's screen. */
const mine = !!given?.ok && given.guest && own.paired?.h === given.link.h;
if (mine) wantParty();
/** A guest's link that waits for a yes: until then nothing is connected to, changed or put away. */
const asks = opened && guestCode(opened) && !scanned && !mine ? opened : undefined;
/** A lobby's is asked about always. */
const lobby = lobbyOf(opened);
/** A party's link said yes to. At that PC already, the room this phone has is tried first (by the session). */
const knocks = given?.ok && given.door && !asks && !mine && (away.paired?.h !== given.link.h || !!away.pending) ? given.link : null;
const code = asks || lobby || mine || knocks ? undefined : opened;
/** One of these is on the screen in place of the app. */
let page = !!(asks || lobby || knocks);
// On an iPhone the browser and the installed app keep separate storage, and a code works once: the browser only explains
// how to install, and leaves the code unused for the installed app. A guest needs nothing installed.
const tab = needsInstall();
const side = sideFor({ code: lobby ? "lobby" : code ? (guestCode(code) ? "guest" : "own") : mine ? "own" : null, join: !!join, stay: staying(), visit: holds(away), tab });
const install = side === "install", visiting = side === "visit";
if (code || join || mine) setStaying(!visiting && holds(away));
setVisiting(visiting);
// What a visit to another PC left is not this one's: turn names start over with every game.
const to = code ? parseLink(code) : null;
if (visiting && (!holds(away) || (to?.ok && to.link.h !== away.paired?.h))) forgetVisitNotes();

const visitIcons = idbValue<Kept>("weapon-icons", VISIT);
const session = new Session({
  store: visiting ? visitStore : ownStore,
  icons: visiting ? visitIcons : idbValue<Kept>("weapon-icons"),
  ...(visiting ? { guest: true } : { localOptions: idbValue<unknown>("local-options") }),
  reroute: follow,
  door: (link) => { const p = parseLink(link); if (p.ok) void knockAt(p.link); },
  transport: (room, token) => new RelayTransport({ url: __RELAY_URL__, room, token }),
  app: __BUILD__,
  peer: () => rtcPeer(__STUN__),
});
const inbox = visiting ? null : new Inbox({ store: idbValue<Stored>("social"), url: relayHttp(__RELAY_URL__) });
const visit: Visit | null = visiting ? {
  own: holds(own),
  back: () => { setStaying(true); reopen(); },
  end: () => {
    session.quiet();
    session.stop();
    setStaying(false);
    // The phone's own PC rings at the same address: it ends only when there is none.
    void Promise.allSettled([visitStore.save({}), visitIcons.save(undefined), holds(own) ? null : unsubscribe()]).then(() => { forgetVisitNotes(); reopen(); });
  },
} : null;
const toVisit = !visiting && holds(away) ? () => { setStaying(false); reopen(); } : undefined;

const root = document.getElementById("app")!;
const land = (page: LandingPage, yes: () => void, no: () => void, again?: () => void) => {
  document.getElementById("juice")?.remove();   // the app's own buttons, when the door comes after it
  render(<main><Landing page={page} yes={yes} no={no} again={again} /></main>, root);
};

/** A newer app, then the same link again: it was said yes to already. */
async function update(link: PairingLink) {
  await navigator.serviceWorker?.getRegistration().then((r) => r?.update()).catch(() => {});
  follow(`#p=3&r=${link.r}&h=${link.h}&s=${link.s}&j=${link.j}&g=1`);
}

/** At a party's door until it has an answer (app/door.ts). Let in or to wait, this phone has a room of its own there, which is
 *  a visit like any other. The key is kept before the first knock: every try is the same phone to the PC. */
async function knockAt(link: PairingLink) {
  page = true;
  session.stop();
  const show = (state: (LandingPage & { kind: "door" })["state"], no: () => void, again?: () => void) => land({ kind: "door", state }, () => {}, no, again);
  const back = () => reopen();
  show("knocking", back);
  try {
    const saved = await visitStore.load().catch((): Saved => ({}));
    const identity = saved.identity ?? (await generateKeyPair());
    if (!saved.identity) await visitStore.save({ ...saved, identity });
    const visitor = knock({
      link, identity,
      transport: (room, token) => new RelayTransport({ url: __RELAY_URL__, room, token }),
      visible: () => document.visibilityState === "visible",
      on: (state) => show(state, () => { visitor?.stop(); back(); }),
    });
    const end = await visitor.done;
    if (!end.ok) {
      if (end.why === "stopped") return;
      show(end.why, back, end.why === "over" || end.why === "no" /* for good, at this link */ ? undefined : end.why === "old" ? () => void update(link) : () => void knockAt(link));
      return;
    }
    const j = b64(await pairedJoin(identity.privateKey, unb64(link.h, 65)!));
    if (saved.paired?.h !== link.h) forgetVisitNotes();
    await visitStore.save({ identity, paired: { r: end.room, h: link.h, j }, ...(end.wait ? { waiting: true } : {}) });
    setStaying(false);
    reopen();
  } catch {
    show("busy", back, () => void knockAt(link));   // no storage, or no key could be made
  }
}

if (lobby) {
  // The PC is looked for while the question is on the screen. Nothing is asked of it before the yes.
  const ask = () => {
    const { link, problem } = session.view, online = link === "ready" ? true : link === "no-pc" || problem ? false : undefined;
    land({ kind: "lobby", pc: holds(own), tab, lobby, online }, () => { keepLobby(lobby); setStaying(holds(away)); reopen(); }, () => reopen());
  };
  ask();
  if (holds(own)) {
    session.subscribe(ask);
    void session.start();
  }
} else if (asks) {
  const to = parseLink(asks), was = away.paired ?? away.pending;
  land({ kind: "party", own: holds(own), replaces: !!was && to.ok && was.h !== to.link.h }, () => follow(asks), () => reopen());
} else if (knocks) void knockAt(knocks);
else if (install) render(<Install />, root);
else {
  render(<App session={session} inbox={inbox} visit={visit} toVisit={toVisit} />, root);
  startJuice(session, inbox ?? undefined);
  if (inbox && isCode(code)) void inbox.clear();
  if (!visiting) followLobby(session);
  void session.start(code).then(async () => {
    if (!inbox) return;
    if (join) return joinFrom(inbox, join);
    await inbox.refresh();
    const item = await inbox.pending();   // Join was tapped before the app was closed
    if (item) session.join(item);
  });
  void navigator.storage?.persist?.().catch(() => {});
}

addEventListener("hashchange", () => {
  const link = takeCode();
  if (!link) return;
  if (guestCode(link) || lobbyOf(link) || page) return reopen(hashOf(link));   // (and asks first)
  if (install) return;
  if (inbox && isCode(link)) void inbox.clear();
  void session.pair(link);
});
addEventListener("online", () => session.wake());
addEventListener("pageshow", () => session.wake());

// Where to send "your turn", whenever the relay can or the player's answer changes.
let subscribed = "";
function subscribe() {
  const key = session.view.pushKey;
  const now = key ? `${key} ${notifyState()}` : "";
  if (!key || now === subscribed) return;
  subscribed = now;
  void endpoint(key).then((e) => {
    session.setPush(e);
    void inbox?.setPush(e);
  });
}
session.subscribe(subscribe);
addEventListener("melange-notify", subscribe);

// Invites: the links come from the PC, the mailbox is read while the app is on the screen.
let links: Social | null = null, asked = "";
if (inbox) session.subscribe(() => {
  const { social, join } = session.view;
  if (social && social !== links) {
    links = social;
    void inbox.update(social);
  }
  if (join && join.ok !== null && join.id !== asked) {
    asked = join.id;
    // Finished with only when joined, or the invite is over. Anything else ("You're already in another lobby", the mailbox
    // could not be read, the game is not up...) is to be put right and tried again: the card stays, with Join.
    if (join.ok || ["expired", "cancelled"].includes(join.code ?? "")) void inbox.settled();
    else void inbox.released();
  }
});
if (inbox) setInterval(() => { if (document.visibilityState === "visible") void inbox.refresh(); }, 3000);
if (inbox) addEventListener("visibilitychange", () => { if (document.visibilityState === "visible") void inbox.refresh(); });
navigator.serviceWorker?.addEventListener("message", (e) => {
  if (e.data?.type !== "invite-join" || typeof e.data.key !== "string") return;
  if (inbox) void joinFrom(inbox, e.data.key);
  else reopen(`#join=${encodeURIComponent(e.data.key)}`);   // a friend's invite is for the phone's own PC
});
const seen = () => {
  const on = document.visibilityState === "visible";
  session.setVisible(on);
  if (on) void clearNudges();
};
seen();

// The screen stays on while a match is being played, while a code for another player is up or a party's door is open
// (a knock is heard by an open app only), and for a guest between matches
// too: one whose phone went to sleep would not be in the next one.
let lock: WakeLockSentinel | null = null;
let asking = false;
async function keepAwake() {
  const want = session.view.link === "ready" && (session.view.status?.game === "match" || session.asGuest || !!session.view.seats?.code || session.view.seats?.party?.closed === "") && document.visibilityState === "visible";
  if (asking) return;
  asking = true;
  try {
    if (want && (!lock || lock.released)) lock = (await navigator.wakeLock?.request("screen")) ?? null;
    else if (!want && lock) {
      await lock.release();
      lock = null;
    }
  } catch {
    /* low battery or not supported: the game still works */
  } finally {
    asking = false;
  }
}
session.subscribe(() => void keepAwake());

// A new version is picked up quietly, never in the middle of a match.
let reload = false;
const applyUpdate = () => { if (reload && !page && session.view.status?.game !== "match") location.reload(); };
session.subscribe(applyUpdate);
if (navigator.serviceWorker) {
  const hadOne = !!navigator.serviceWorker.controller;
  navigator.serviceWorker.addEventListener("controllerchange", () => {
    if (hadOne && !reload) {
      reload = true;
      applyUpdate();
    }
  });
  void navigator.serviceWorker.register("./sw.js").catch(() => {});
}

document.addEventListener("visibilitychange", () => {
  seen();
  if (document.visibilityState !== "visible") return;
  session.wake();
  void keepAwake();
  void navigator.serviceWorker?.getRegistration().then((r) => r?.update()).catch(() => {});
});
