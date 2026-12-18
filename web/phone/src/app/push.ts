// "Your turn" notifications (protocol section 1): whether to ask, and the browser's side of subscribing.
import { unb64 } from "../proto/bytes";

const ANSWER = "melange-notify";   // "yes" or "no", once the player has been asked

export type NotifyState = "unsupported" | "unasked" | "off" | "on" | "blocked";

const answer = () => {
  try { return localStorage.getItem(ANSWER); } catch { return null; }
};
const keep = (a: "yes" | "no") => {
  try { localStorage.setItem(ANSWER, a); } catch { /* asked again next visit */ }
};

export function notifyState(): NotifyState {
  if (!("serviceWorker" in navigator) || !("PushManager" in window) || !("Notification" in window)) return "unsupported";
  if (Notification.permission === "denied") return "blocked";
  const a = answer();
  if (a === "yes" && Notification.permission === "granted") return "on";
  return a ? "off" : "unasked";
}

/** From a tap: a browser only asks its own question then. */
export async function allow(): Promise<boolean> {
  const granted = (await Notification.requestPermission()) === "granted";
  keep(granted ? "yes" : "no");
  return granted;
}

export const decline = () => keep("no");

/** This phone's address at its push service, subscribed with the relay's key; null when it cannot be had. */
export async function endpoint(key: string): Promise<string | null> {
  if (notifyState() !== "on") return null;
  try {
    const { pushManager } = await navigator.serviceWorker.ready;
    const wanted = unb64(key, 65);
    if (!wanted) return null;
    let sub = await pushManager.getSubscription();
    const had = sub?.options.applicationServerKey;
    if (sub && had && new Uint8Array(had).join() !== wanted.join()) {
      await sub.unsubscribe();
      sub = null;
    }
    sub ??= await pushManager.subscribe({ userVisibleOnly: true, applicationServerKey: wanted });
    return sub.endpoint;
  } catch {
    return null;
  }
}

/** Nothing on this phone is to be rung any more: the browser's address ends, wherever it was kept. */
export async function unsubscribe() {
  try {
    await (await (await navigator.serviceWorker?.getRegistration())?.pushManager.getSubscription())?.unsubscribe();
  } catch {
    /* there was none */
  }
}

/** The app is on the screen: the nudge has done its job. */
export async function clearNudges() {
  try {
    const reg = await navigator.serviceWorker.ready;
    for (const tag of ["turn", "invite"]) for (const n of await reg.getNotifications({ tag })) n.close();
  } catch {
    /* not supported */
  }
}
