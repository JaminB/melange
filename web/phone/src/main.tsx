// Start-up: the session, the events a phone throws at it (foreground, network, a new code), wake lock and updates.
import { render } from "preact";
import { rtcPeer } from "./app/direct";
import { RelayTransport } from "./app/relay";
import { Session } from "./app/session";
import { startJuice } from "./juice/Juice";
import { clearNudges, endpoint, notifyState } from "./app/push";
import { idbStore } from "./app/store";
import { App } from "./ui/App";
import { Install, needsInstall } from "./ui/Install";

const session = new Session({
  store: idbStore(),
  transport: (room, token) => new RelayTransport({ url: __RELAY_URL__, room, token }),
  app: __BUILD__,
  peer: () => rtcPeer(__STUN__),
});

/** A pairing code in the address is taken out of it at once, so it does not linger in history. */
function takeCode(): string | undefined {
  if (!/[#&]p=/.test(location.hash)) return undefined;
  const link = location.href;
  history.replaceState(null, "", location.pathname + location.search);
  return link;
}

// On an iPhone the browser and the installed app keep separate storage, and a code works once: the browser only explains
// how to install, and leaves the code unused for the installed app.
const install = needsInstall();
const root = document.getElementById("app")!;
if (install) {
  takeCode();
  render(<Install />, root);
} else {
  render(<App session={session} />, root);
  startJuice(session);
  void session.start(takeCode());
  void navigator.storage?.persist?.().catch(() => {});
}

addEventListener("hashchange", () => {
  const code = takeCode();
  if (code && !install) void session.pair(code);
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
  void endpoint(key).then((e) => session.setPush(e));
}
session.subscribe(subscribe);
addEventListener("melange-notify", subscribe);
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
