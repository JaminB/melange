// Start-up: the session, the events a phone throws at it (foreground, network, a new code) and updates.
import { render } from "preact";
import { RelayTransport } from "./app/relay";
import { Session } from "./app/session";
import { idbStore } from "./app/store";
import { App } from "./ui/App";
import { Install, needsInstall } from "./ui/Install";

const session = new Session({
  store: idbStore(),
  transport: (room, token) => new RelayTransport({ url: __RELAY_URL__, room, token }),
  app: __BUILD__,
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
  void session.start(takeCode());
  void navigator.storage?.persist?.().catch(() => {});
}

addEventListener("hashchange", () => {
  const code = takeCode();
  if (code && !install) void session.pair(code);
});
addEventListener("online", () => session.wake());
addEventListener("pageshow", () => session.wake());

// A new version is picked up quietly.
if (navigator.serviceWorker) {
  const hadOne = !!navigator.serviceWorker.controller;
  let reload = false;
  navigator.serviceWorker.addEventListener("controllerchange", () => {
    if (hadOne && !reload) {
      reload = true;
      location.reload();
    }
  });
  void navigator.serviceWorker.register("./sw.js").catch(() => {});
}

document.addEventListener("visibilitychange", () => {
  if (document.visibilityState !== "visible") return;
  session.wake();
  void navigator.serviceWorker?.getRegistration().then((r) => r?.update()).catch(() => {});
});
