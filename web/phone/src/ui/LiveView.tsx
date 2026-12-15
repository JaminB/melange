// The live view of the game window (protocol section 9). It takes the map's place, never room of its own, and only once
// frames are really arriving: until then, and whenever they stop, the map is there. While the player is ordering, the
// map is what they need, so the game is shown only if they ask for it.
import { useEffect, useState } from "preact/hooks";
import type { Session, View } from "../app/session";

const CHOICE = "melange-view";
const STALL_MS = 2000;

const stored = () => {
  try { return localStorage.getItem(CHOICE) === "map" ? "map" : "game"; } catch { return "game"; }
};

export function useLive(session: Session, view: View, visible: boolean, ordering: boolean) {
  const stream = view.video?.stream ?? null;
  // The element itself, not a ref: `screen` is put in one place or another (the plan, the watch stage), and each place
  // mounts its own <video>, which must get the stream too.
  const [el, setEl] = useState<HTMLVideoElement | null>(null);
  const [choice, setChoice] = useState(stored);        // outside the player's own ordering time
  const [peek, setPeek] = useState(false);             // during it
  const [playing, setPlaying] = useState(false);
  const [front, setFront] = useState(!document.hidden);
  const wanted = ordering ? peek : choice === "game";

  useEffect(() => { if (!ordering) setPeek(false); }, [ordering]);
  useEffect(() => {
    const seen = () => setFront(!document.hidden);
    document.addEventListener("visibilitychange", seen);
    return () => document.removeEventListener("visibilitychange", seen);
  }, []);

  // The PC captures only while someone can see it.
  const watching = front && visible && wanted;
  useEffect(() => {
    session.watch(watching);
    return () => session.watch(false);
  }, [session, watching]);

  useEffect(() => {
    setPlaying(false);
    if (!el || !stream || !wanted) return;
    el.muted = true;   // the attribute alone is not enough for autoplay everywhere
    el.srcObject = stream;
    void el.play().catch(() => {});
    // Frames are counted where the browser counts them: for a live stream, currentTime may run on with the clock
    // (Safari and Firefox do so), frames or none. It is the sign only where nothing is counted.
    const frames = () => el.getVideoPlaybackQuality?.().totalVideoFrames ?? 0;
    let time = el.currentTime, count = frames(), moved = 0;
    const timer = setInterval(() => {
      const n = frames();
      const advanced = n > 0 ? n !== count : el.currentTime !== time;
      time = el.currentTime;
      count = n;
      if (advanced && el.videoWidth) moved = Date.now();
      if (el.paused) void el.play().catch(() => {});
      setPlaying(Date.now() - moved < STALL_MS);
    }, 250);
    return () => {
      clearInterval(timer);
      el.srcObject = null;
    };
  }, [stream, wanted, el]);

  const shown = !!stream && wanted && playing && view.video!.on;
  const pick = (game: boolean) => {
    if (ordering) return setPeek(game);
    const next = game ? "game" : "map";
    try { localStorage.setItem(CHOICE, next); } catch { /* for this visit only */ }
    setChoice(next);
  };

  return {
    /** The picture is up, so the map is not. */
    shown,
    toggle: stream && (
      <div class="views" role="group" aria-label="What to look at">
        <button data-view="map" aria-pressed={!wanted} onClick={() => pick(false)}>Map</button>
        <button data-view="game" aria-pressed={wanted} onClick={() => pick(true)}>Game</button>
        {wanted && !shown && <span class="note" role="status">No picture from the PC yet.</span>}
      </div>
    ),
    screen: stream && (
      <figure class="live" data-live={!wanted ? "off" : shown ? "playing" : "waiting"}>
        {wanted && <video ref={setEl} autoplay muted playsinline aria-label="The game on your PC" />}
      </figure>
    ),
  };
}
