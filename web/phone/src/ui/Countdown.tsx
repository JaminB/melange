import { useEffect, useRef, useState } from "preact/hooks";
import { buzz } from "../juice/sound";

/**
 * The one clock: `ms` left as of the time `at`, counted down on the phone, as a ring that burns down like a fuse, a spark
 * at its end. Green, then --zing under 15 s and --danger under 5 s. No ticking, no shake, no flashing; one gentle buzz at 15 s while `nudge` (where the phone
 * can, and off with the sound).
 */
export function Countdown({ ms, at, nudge = false }: { ms: number; at: number; nudge?: boolean }) {
  const [now, setNow] = useState(Date.now());
  const full = useRef(ms);
  const buzzed = useRef(false);
  useEffect(() => {
    const t = setInterval(() => setNow(Date.now()), 250);
    return () => clearInterval(t);
  }, []);
  useEffect(() => { full.current = Math.max(ms, 1); buzzed.current = false; }, [at]);
  const left = Math.max(0, ms - (now - at));
  const s = Math.ceil(left / 1000);
  useEffect(() => {
    if (nudge && !buzzed.current && s <= 15 && s > 0) { buzzed.current = true; buzz(120); }
  }, [s, nudge]);
  if (ms <= 0) return null;
  const share = Math.max(0, Math.min(1, left / full.current));
  const tone = s <= 5 ? "danger" : s <= 15 ? "low" : "ok";
  return (
    <span class={`clock ring ${tone}`} style={{ "--left": share.toFixed(3) }} role="timer" aria-label={`${s} seconds left`}>
      <i class="fuse-spark" aria-hidden="true" />
      <span class="clock-text">{Math.floor(s / 60)}:{String(s % 60).padStart(2, "0")}</span>
    </span>
  );
}
