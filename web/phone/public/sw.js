// Keeps one complete build of the app on the phone. build.ps1 fills in the build id and the file list.
const CACHE = "melange-phone-__BUILD__";
const FILES = ["__FILES__"];

importScripts("./invite-sw.js");

self.addEventListener("install", (e) => {
  e.waitUntil(caches.open(CACHE)
    .then((c) => c.addAll(FILES.map((f) => new Request(f, { cache: "reload" }))))
    .then(() => self.skipWaiting()));
});

self.addEventListener("activate", (e) => {
  e.waitUntil(caches.keys()
    .then((keys) => Promise.all(keys.filter((k) => k.startsWith("melange-phone-") && k !== CACHE).map((k) => caches.delete(k))))
    .then(() => self.clients.claim()));
});

// The two notifications there are (protocol sections 1 and 11). A push carries nothing: for an invite the worker reads
// the mailbox and names the friend from this phone's own records.
self.addEventListener("push", (e) => {
  e.waitUntil((async () => {
    const open = await self.clients.matchAll({ type: "window", includeUncontrolled: true });
    // Apple takes the subscription away from an app that receives a push and shows nothing.
    const apple = /iPhone|iPad|Macintosh/.test(self.navigator.userAgent);
    if (!apple && open.some((c) => c.visibilityState === "visible")) return;
    const invite = await self.melangeInvite?.notice().catch(() => null);
    // The badge is the icon's burst as a white shape on nothing: Android draws it in one colour in the status bar.
    const options = { renotify: true, icon: "./icon-192.png", badge: "./badge-96.png" };
    if (!invite) return self.registration.showNotification("It's your turn", { ...options, tag: "turn" });
    await self.registration.showNotification(invite.title, {
      ...options, tag: "invite", body: invite.body, data: { key: invite.key },
      actions: invite.key ? [{ action: "join", title: "Join" }, { action: "no", title: "No thanks" }] : [],
    });
  })());
});

self.addEventListener("notificationclick", (e) => {
  e.notification.close();
  const key = e.notification.data?.key;
  if (e.action === "no" && key) return e.waitUntil(self.melangeInvite.decline(key));
  const join = e.action === "join" && key;
  e.waitUntil(self.clients.matchAll({ type: "window", includeUncontrolled: true }).then(async (open) => {
    if (!open.length) return self.clients.openWindow(join ? `./#join=${encodeURIComponent(key)}` : "./");
    await open[0].focus();
    if (join) open[0].postMessage({ type: "invite-join", key });
  }));
});

self.addEventListener("fetch", (e) => {
  const url = new URL(e.request.url);
  if (e.request.method !== "GET" || url.origin !== self.location.origin) return;
  e.respondWith(caches.open(CACHE)
    .then((c) => c.match(e.request.mode === "navigate" ? "./" : e.request, { ignoreSearch: true }))
    .then((hit) => hit || fetch(e.request)));
});
