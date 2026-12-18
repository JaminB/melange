// The live view of the game window (protocol section 9). Video first: as soon as a move is locked in, whoever's it is,
// the picture is up without a tap, big, and the map is one tap away for the rest of that turn. The next turn starts from
// video again. It takes the map's place only once frames are really arriving: until then, and whenever they stop, the
// map is there with a short line saying why. While the player is ordering, the map is what they need, so the game is
// shown only if they ask for it.
import { useEffect, useMemo, useState } from "preact/hooks";
import type { Session, View } from "../app/session";
import { noVideo } from "../app/messages";
import { note, noted } from "../app/turnNote";

/** "off": video only when asked for. */
const AUTO = "melange-autovideo";
const STALL_MS = 2000;
/** After a stall the picture has to move this long before the map makes way again: no flicker on a bad line. */
const STEADY_MS = 600;
/** How long a picture, or the direct connection, may take to come before that is said to be the trouble. */
const PATIENCE_MS = 8000;

interface Pick { turn: string; game: boolean }
/** What the player chose this turn; it outlives the screen (a lost connection takes the match off it). */
const storedPick = (turn: string | undefined): Pick | null => {
  const kept = noted("melange-view", turn);
  return turn && kept ? { turn, game: kept === "game" } : null;
};
const storedAuto = () => { try { return localStorage.getItem(AUTO) !== "off"; } catch { return true; } };

export interface LiveWhen {
  turn: string | undefined;
  /** The player is ordering, or solving, or planning ahead: the map is theirs. */
  planning: boolean;
  /** The player's move is locked in and the picture is wanted in a moment: the PC starts capturing already. */
  warm: boolean;
  /** The brain bit is in front and has no picture: the PC is not asked for one just for a peek. */
  covered: boolean;
}

export function useLive(session: Session, view: View, { turn, planning, warm, covered }: LiveWhen) {
  const stream = view.video?.stream ?? null;
  // The element itself, not a ref: `screen` is put in one place or another (the plan, the watch stage), and each place
  // mounts its own <video>, which must get the stream too.
  const [video, setVideo] = useState<HTMLVideoElement | null>(null);
  const [auto, setAuto] = useState(storedAuto);
  const kept = useMemo(() => storedPick(turn), [turn]);
  const [picked, setPick] = useState<Pick | null>(null);        // outside the player's own ordering time
  const [peek, setPeek] = useState(false);             // during it
  const [playing, setPlaying] = useState(false);
  const [stalled, setStalled] = useState(false);       // there was a picture, and it stopped
  const [blocked, setBlocked] = useState(false);       // the phone would not start it by itself (low power mode)
  const [late, setLate] = useState(false);
  const [big, setBig] = useState(false);
  const [front, setFront] = useState(!document.hidden);
  const pick = picked?.turn === turn ? picked : kept;
  // A PC that offers no video has the map only: nothing to wait for, and nothing to say about it.
  const wanted = view.videoPc && (planning ? peek : !!turn && (pick ? pick.game : auto));

  useEffect(() => { if (!planning) setPeek(false); }, [planning]);
  useEffect(() => { if (planning || !playing) setBig(false); }, [planning, playing]);
  useEffect(() => {
    const seen = () => setFront(!document.hidden);
    document.addEventListener("visibilitychange", seen);
    return () => document.removeEventListener("visibilitychange", seen);
  }, []);

  // The PC captures only while someone can see it, or is about to.
  const watching = front && ((wanted && !covered) || (view.videoPc && warm && planning && auto));
  useEffect(() => {
    session.watch(watching);
    return () => session.watch(false);
  }, [session, watching]);

  useEffect(() => {
    setPlaying(false);
    setStalled(false);
    setBlocked(false);
    if (!video || !stream || !wanted) return;
    video.muted = true;   // the attribute alone is not enough for autoplay everywhere
    video.srcObject = stream;
    const play = () => video.play().then(() => setBlocked(false), (e: Error) => setBlocked(e.name === "NotAllowedError"));
    void play();
    // Frames are counted where the browser counts them: for a live stream, currentTime may run on with the clock
    // (Safari and Firefox do so), frames or none. It is the sign only where nothing is counted.
    const frames = () => video.getVideoPlaybackQuality?.().totalVideoFrames ?? 0;
    let time = video.currentTime, count = frames(), moved = 0, since = 0, dropped = false, up = false;
    const timer = setInterval(() => {
      const now = Date.now();
      const n = frames();
      const advanced = n > 0 ? n !== count : video.currentTime !== time;
      time = video.currentTime;
      count = n;
      if (advanced && video.videoWidth) {
        if (now - moved >= STALL_MS) since = now;
        moved = now;
      }
      if (video.paused) void play();
      const next = now - moved < STALL_MS && (!dropped || now - since >= STEADY_MS);
      if (up && !next) { dropped = true; setStalled(true); }
      if (next) setStalled(false);
      up = next;
      setPlaying(next);
    }, 250);
    return () => {
      clearInterval(timer);
      video.srcObject = null;
    };
  }, [video, stream, wanted]);

  const why = view.video?.why, pc = session.asGuest ? "the PC" : "your PC";
  const shown = !!stream && wanted && playing && view.video!.on && why !== "minimised";
  useEffect(() => {
    setLate(false);
    if (!wanted || shown) return;
    const t = setTimeout(() => setLate(true), PATIENCE_MS);
    return () => clearTimeout(t);
  }, [wanted, shown, !!stream]);

  const reason = !wanted || shown || noVideo(session.asGuest, view.video) ? ""
    : !stream ? (late ? `No video without a direct link to ${pc}. The same Wi-Fi works best.` : "Starting video…")
    : why === "minimised" ? `The game is minimised on ${pc}.`
    : why === "no_window" ? "The game has no window to show. Is it minimised?"
    : why === "failed" ? `${pc === "your PC" ? "Your" : "The"} PC couldn't make the video.`
    : why === "slow" ? "The connection is too slow for video."
    : blocked ? "Tap Video to play it."
    : stalled ? "The picture stopped. Waiting for it to come back."
    : late ? "No picture from the PC yet." : "Starting video…";

  const choose = (game: boolean) => {
    if (game) void video?.play().catch(() => {});   // inside the tap, for a phone that needs one
    if (planning) return setPeek(game);
    if (!turn) return;
    note("melange-view", turn, game ? "game" : "map");
    setPick({ turn, game });
  };
  const keepAuto = (on: boolean) => {
    try { localStorage.setItem(AUTO, on ? "on" : "off"); } catch { /* for this visit only */ }
    setAuto(on);
  };

  return {
    /** The picture is up, so the map is not. */
    shown,
    /** Video is what this screen is for just now (it is there, or on its way). */
    wanted,
    toggle: stream && (
      <div class="views" role="group" aria-label="What to look at">
        <button data-view="map" aria-pressed={!wanted} onClick={() => choose(false)}>Map</button>
        <button data-view="game" aria-pressed={wanted} onClick={() => choose(true)}>Video</button>
      </div>
    ),
    note: reason && <p class="video-note" role="status" data-video-note>{reason}</p>,
    screen: stream && (
      <figure class={`live${big && shown ? " theatre" : ""}`} data-live={!wanted ? "off" : shown ? "playing" : "waiting"}>
        {wanted && <video ref={setVideo} autoplay muted playsinline aria-label={`The game on ${pc}`} onClick={() => setBig(!big)} />}
        {shown && <button class="live-size" data-action="video-size" aria-pressed={big} onClick={() => setBig(!big)}>{big ? "Back" : "Full screen"}</button>}
      </figure>
    ),
    setting: view.videoPc && (
      <label class="auto-video">
        <input type="checkbox" data-action="auto-video" checked={auto} onChange={(e) => keepAuto(e.currentTarget.checked)} />
        <span>Video starts by itself <small>(uses data and battery)</small></span>
      </label>
    ),
  };
}
