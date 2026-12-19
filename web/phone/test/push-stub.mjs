// Runs in the page before the app: a browser that grants notifications and whose push service is the tests' own.
// Only the browser's side of subscribing is stood in for; the app, the relay and the service worker are real.
export function pushStub(origin) {
  const get = () => localStorage.getItem("test.permission") ?? "default";
  Object.defineProperty(Notification, "permission", { configurable: true, get });
  Notification.requestPermission = async () => {
    localStorage.setItem("test.permission", "granted");
    return "granted";
  };
  let sub = null;
  PushManager.prototype.getSubscription = async () => sub;
  PushManager.prototype.subscribe = async (o) => (sub = {
    endpoint: `${origin}/send/phone`,
    options: { applicationServerKey: new Uint8Array(o.applicationServerKey).slice().buffer },
    unsubscribe: async () => true,
  });
}

/** The page believes it has gone to the background, or come back. */
export const setVisible = (page, on) => page.evaluate((on) => {
  Object.defineProperty(document, "visibilityState", { configurable: true, get: () => (on ? "visible" : "hidden") });
  document.dispatchEvent(new Event("visibilitychange"));
}, on);
