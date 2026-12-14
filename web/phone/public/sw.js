// Keeps one complete build of the app on the phone. build.ps1 fills in the build id and the file list.
const CACHE = "melange-phone-__BUILD__";
const FILES = ["__FILES__"];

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

// The one notification there is (protocol section 1). The push carries nothing, and this says nothing else.
self.addEventListener("push", (e) => {
  e.waitUntil((async () => {
    const open = await self.clients.matchAll({ type: "window", includeUncontrolled: true });
    // Apple takes the subscription away from an app that receives a push and shows nothing.
    const apple = /iPhone|iPad|Macintosh/.test(self.navigator.userAgent);
    if (!apple && open.some((c) => c.visibilityState === "visible")) return;
    // The badge is the icon's burst as a white shape on nothing: Android draws it in one colour in the status bar.
    await self.registration.showNotification("It's your turn", { tag: "turn", renotify: true, icon: "./icon-192.png", badge: "./badge-96.png" });

  })());
});

self.addEventListener("notificationclick", (e) => {
  e.notification.close();
  e.waitUntil(self.clients.matchAll({ type: "window", includeUncontrolled: true })
    .then((open) => (open.length ? open[0].focus() : self.clients.openWindow("./"))));
});

self.addEventListener("fetch", (e) => {
  const url = new URL(e.request.url);
  if (e.request.method !== "GET" || url.origin !== self.location.origin) return;
  e.respondWith(caches.open(CACHE)
    .then((c) => c.match(e.request.mode === "navigate" ? "./" : e.request, { ignoreSearch: true }))
    .then((hit) => hit || fetch(e.request)));
});
