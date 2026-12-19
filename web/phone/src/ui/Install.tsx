// What an iPhone or iPad sees in the browser: how to put Melange on the Home Screen. Nothing is paired here, so the code
// on the PC stays good for the installed app to scan.

/** True in an iPhone or iPad browser tab (not in the app opened from the Home Screen). */
export function needsInstall(): boolean {
  const ios = /iPhone|iPad|iPod/.test(navigator.userAgent) || (navigator.platform === "MacIntel" && navigator.maxTouchPoints > 1);
  const installed = (navigator as { standalone?: boolean }).standalone === true || matchMedia("(display-mode: standalone)").matches;
  return ios && !installed;
}

export function Install() {
  return (
    <main>
      <header><span class="brand">Melange</span></header>
      <section class="card" data-screen="install">
        <h1>Add Melange to your Home Screen first</h1>
        <p>This takes a moment, and you only do it once.</p>
        <ol>
          <li>Tap the <b>Share</b> button (a square with an arrow pointing up).</li>
          <li>Scroll down and tap <b>Add to Home Screen</b>, then <b>Add</b>.</li>
          <li>Open <b>Melange</b> from your Home Screen.</li>
          <li>Tap <b>Scan the code</b> and point your phone at your PC again.</li>
        </ol>
        <p>If the code on your PC has gone, press <b>Connect phone</b> again for a new one.</p>
        <p>Playing at a friend's PC? Then you need none of this: point your Camera at the code on their phone.</p>
        <p>Cannot find <b>Add to Home Screen</b>? Open this page in Safari.</p>
      </section>
    </main>
  );
}
