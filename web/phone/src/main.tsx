// Start-up: the session, the events a phone throws at it (foreground, network, a new code), wake lock and updates.
import { render } from "preact";
import type { Kept } from "./app/arsenal";
import { rtcPeer } from "./app/direct";
import { Inbox, type Stored } from "./app/inbox";
import { relayHttp } from "./app/invite";
import { idbValue } from "./app/kv";
import type { Social } from "./app/messages";
import { RelayTransport } from "./app/relay";
import { parseLink } from "./proto/link";
import { Session } from "./app/session";
import { startJuice } from "./juice/Juice";
import { clearNudges, endpoint, notifyState } from "./app/push";
import { idbStore } from "./app/store";
import { App } from "./ui/App";
import { joinInvite } from "./ui/Friends";
import { Install, needsInstall } from "./ui/Install";

const session = new Session({
  store: idbStore(),
  icons: idbValue<Kept>("weapon-icons"),
  localOptions: idbValue<unknown>("local-options"),
  transport: (room, token) => new RelayTransport({ url: __RELAY_URL__, room, token }),
  app: __BUILD__,
  peer: () => rtcPeer(__STUN__),
});
const inbox = new Inbox({ store: idbValue<Stored>("social"), url: relayHttp(__RELAY_URL__) });

/** Join tapped on the notification: the invite is read first. */
async function joinFrom(key: string) {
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

// On an iPhone the browser and the installed app keep separate storage, and a code works once: the browser only explains
// how to install, and leaves the code unused for the installed app.
const install = needsInstall();
const root = document.getElementById("app")!;
if (install) {
  takeCode();
  render(<Install />, root);
} else {
  render(<App session={session} inbox={inbox} />, root);
  startJuice(session, inbox);
  const code = takeCode(), join = takeJoin();
  if (isCode(code)) void inbox.clear();
  void session.start(code).then(async () => {
    if (join) return joinFrom(join);
    await inbox.refresh();
    const item = await inbox.pending();   // Join was tapped before the app was closed
    if (item) session.join(item);
  });
  void navigator.storage?.persist?.().catch(() => {});
}

addEventListener("hashchange", () => {
  const code = takeCode();
  if (code && !install) {
    if (isCode(code)) void inbox.clear();
    void session.pair(code);
  }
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
    void inbox.setPush(e);
  });
}
session.subscribe(subscribe);
addEventListener("melange-notify", subscribe);

// Invites: the links come from the PC, the mailbox is read while the app is on the screen.
let links: Social | null = null, asked = "";
session.subscribe(() => {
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
setInterval(() => { if (document.visibilityState === "visible") void inbox.refresh(); }, 3000);
addEventListener("visibilitychange", () => { if (document.visibilityState === "visible") void inbox.refresh(); });
navigator.serviceWorker?.addEventListener("message", (e) => {
  if (e.data?.type === "invite-join" && typeof e.data.key === "string") void joinFrom(e.data.key);
});
const seen = () => {
  const on = document.visibilityState === "visible";
  session.setVisible(on);
  if (on) void clearNudges();
};
seen();

// The screen stays on while a match is being played.
let lock: WakeLockSentinel | null = null;
let asking = false;
async function keepAwake() {
  const want = session.view.link === "ready" && session.view.status?.game === "match" && document.visibilityState === "visible";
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
const applyUpdate = () => { if (reload && session.view.status?.game !== "match") location.reload(); };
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
