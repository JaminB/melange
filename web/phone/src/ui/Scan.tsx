// The in-app camera scanner and the paste-the-link fallback.
import { useEffect, useRef, useState } from "preact/hooks";
import { parseLink } from "../proto/link";
import { GUEST_NOT_A_CODE, NEWER, NOT_A_CODE } from "../app/text";

/** `guest`: on a visit, where the code is on the first player's phone (protocol section 15). */
export function Connect({ onCode, onCancel, note, guest }: { onCode(text: string): void; onCancel?: () => void; note?: string; guest?: boolean }) {
  const [mode, setMode] = useState<"choose" | "scan" | "paste">("choose");
  const [error, setError] = useState("");
  const [text, setText] = useState("");

  const accept = (value: string) => {
    const parsed = parseLink(value);
    // (A lobby's link is asked about on a page of its own.)
    const good = parsed.ok || parsed.why === "lobby";
    if (good) onCode(value);
    else setError(parsed.why === "newer" ? NEWER : guest ? GUEST_NOT_A_CODE : NOT_A_CODE);
    return good;
  };

  return (
    <section class="card" data-screen="connect">
      <h1>{guest ? "Scan the first player's code" : "Connect to your PC"}</h1>
      {mode === "choose" && !guest && <PcPicture />}
      <p>{note ?? (guest ? "Ask them to open Phone party on their phone, then point yours at the code." : "On your PC, open Melange, choose Play with your phone and press Connect phone. Then scan the code it shows.")}</p>
      {mode === "scan" && <Camera onText={accept} onFail={(m) => { setError(m); setMode("paste"); }} />}
      {mode === "paste" && (
        <form onSubmit={(e) => { e.preventDefault(); accept(text); }}>
          <label for="link">{guest ? "Paste the link they sent you" : "Paste the link from your PC"}</label>
          <input id="link" type="text" autocomplete="off" autocapitalize="off" spellcheck={false} value={text}
            onInput={(e) => { setText(e.currentTarget.value); setError(""); }} />
          <button class="primary" type="submit" disabled={!text.trim()}>Connect</button>
        </form>
      )}
      {error && <p class="error" role="alert">{error}</p>}
      {mode !== "scan" && <button class={mode === "choose" ? "primary" : ""} data-action="scan" onClick={() => { setError(""); setMode("scan"); }}>Scan the code</button>}
      {mode !== "paste" && <button data-action="paste" onClick={() => { setError(""); setMode("paste"); }}>Paste the link instead</button>}
      {onCancel && <button class="quiet" onClick={onCancel}>Cancel</button>}
    </section>
  );
}

/** A small drawing of Melange's "Play with your phone" page on the PC, so the player knows what to look for. */
function PcPicture() {
  const ink = "#2a1a3a";
  return (
    <svg class="pc-picture" viewBox="0 0 220 120" role="img" aria-label="On the PC: Melange, Play with your phone, and a code to scan">
      <rect x="10" y="4" width="200" height="98" rx="8" fill="#fff6dc" stroke={ink} stroke-width="3" />
      <rect x="10" y="4" width="200" height="16" rx="8" fill="#6f3f1c" stroke={ink} stroke-width="3" />
      <text x="20" y="16" font-size="9" fill="#ffd92e">Melange</text>
      <rect x="18" y="28" width="62" height="10" rx="4" fill="#fff" stroke={ink} stroke-width="1.5" />
      <rect x="18" y="42" width="62" height="12" rx="4" fill="#ffd92e" stroke={ink} stroke-width="2" />
      <text x="22" y="51" font-size="6.5" fill={ink}>Play with your phone</text>
      <rect x="18" y="58" width="62" height="10" rx="4" fill="#fff" stroke={ink} stroke-width="1.5" />
      <rect x="18" y="72" width="62" height="10" rx="4" fill="#fff" stroke={ink} stroke-width="1.5" />
      <rect x="96" y="30" width="56" height="12" rx="5" fill="#ff7a1a" stroke={ink} stroke-width="2" />
      <text x="101" y="39" font-size="6.5" fill="#fff">Connect phone</text>
      <g transform="translate(160 30)">
        <rect width="40" height="40" fill="#fff" stroke={ink} stroke-width="2" />
        <path d="M5 5h10v10H5zM25 5h10v10H25zM5 25h10v10H5zM20 20h5v5h-5zM28 24h7v4h-7zM20 30h4v5h-4zM27 31h8v4h-8z" fill={ink} />
      </g>
      <path d="M95 112h30l6 -10h-42z" fill="#a9672f" stroke={ink} stroke-width="2.5" stroke-linejoin="round" />
    </svg>
  );
}

function Camera({ onText, onFail }: { onText(text: string): boolean; onFail(message: string): void }) {
  const video = useRef<HTMLVideoElement>(null);
  const latest = useRef({ onText, onFail });
  latest.current = { onText, onFail };
  useEffect(() => {
    let stream: MediaStream | null = null;
    let timer: ReturnType<typeof setTimeout>;
    let done = false;
    const stop = () => {
      done = true;
      clearTimeout(timer);
      stream?.getTracks().forEach((t) => t.stop());
    };
    (async () => {
      try {
        const [{ default: jsQR }, media] = await Promise.all([
          import("jsqr"),
          navigator.mediaDevices.getUserMedia({ video: { facingMode: "environment", width: { ideal: 1280 } }, audio: false }),
        ]);
        stream = media;
        if (done) return stop();
        const v = video.current!;
        v.srcObject = media;
        await v.play();
        const canvas = document.createElement("canvas");
        const ctx = canvas.getContext("2d", { willReadFrequently: true })!;
        const look = () => {
          if (done) return;
          if (v.videoWidth) {
            const k = Math.min(1, 800 / v.videoWidth);
            canvas.width = v.videoWidth * k;
            canvas.height = v.videoHeight * k;
            ctx.drawImage(v, 0, 0, canvas.width, canvas.height);
            const found = jsQR(ctx.getImageData(0, 0, canvas.width, canvas.height).data, canvas.width, canvas.height);
            if (found?.data && latest.current.onText(found.data)) return stop();
          }
          timer = setTimeout(look, 150);
        };
        look();
      } catch {
        if (!done) latest.current.onFail("The camera can't be used. Allow camera access for this app, or paste the link instead.");
      }
    })();
    return stop;
  }, []);
  return <video ref={video} class="camera" playsInline muted />;
}
