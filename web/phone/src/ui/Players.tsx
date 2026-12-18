// Several people at this PC, each with a phone (protocol section 15), on the first player's phone: the code that lets one
// more in, and who plays the next match.
import { useEffect, useRef, useState } from "preact/hooks";
import { plays, seatWords, setPlays } from "../app/localPicks";
import type { Seat, SeatCode } from "../app/messages";
import type { Session, View } from "../app/session";
import { SEATS_OLD } from "../app/text";
import { Picture } from "../juice/Art";
import { play } from "../juice/sound";
import { Countdown } from "./Countdown";

/** A QR code from its rows, black on white with the empty border a camera needs. */
export function Qr({ rows }: { rows: string[] }) {
  const n = rows.length, edge = 4;
  let d = "";
  rows.forEach((row, y) => {
    for (const run of row.matchAll(/1+/g)) d += `M${run.index} ${y}h${run[0].length}v1h-${run[0].length}z`;
  });
  return (
    <svg class="qr" data-qr={n} viewBox={`${-edge} ${-edge} ${n + 2 * edge} ${n + 2 * edge}`} shape-rendering="crispEdges" role="img" aria-label="The code to scan">
      <rect x={-edge} y={-edge} width={n + 2 * edge} height={n + 2 * edge} fill="#fff" />
      <path d={d} fill="#000" />
    </svg>
  );
}

const SHARE = { title: "Play with me", text: "Open this on your phone to play with me at my PC. It's for one phone, and it runs out in a few minutes." };

/** The code, big, with everything else out of the way. */
function CodeSheet({ session, view, code, close }: { session: Session; view: View; code: SeatCode | null; close(): void }) {
  const [, tick] = useState(0);
  const [said, setSaid] = useState("");
  useEffect(() => {
    const t = setInterval(() => tick((n) => n + 1), 1000);
    return () => clearInterval(t);
  }, []);
  useEffect(() => setSaid(""), [code?.link]);
  const ask = view.seatAsk?.message.type === "seat.invite" ? view.seatAsk : null;
  const left = code ? code.msLeft - (Date.now() - code.at) : 0;
  const copy = async (link: string) => {
    try { await navigator.clipboard.writeText(link); setSaid("Copied. Paste it into a message to them."); } catch { setSaid("That didn't work. Let them scan the code instead."); }
  };
  const share = (link: string) => {
    if (!navigator.share) return void copy(link);
    navigator.share({ ...SHARE, url: link }).then(() => setSaid(""), (e: unknown) => { if ((e as Error)?.name !== "AbortError") void copy(link); });
  };
  // Asked, or answered and the code itself is a moment behind.
  const coming = !code && !!ask && ask.ok !== false && (ask.ok === null || Date.now() - (ask.sent ?? 0) < 3000);
  return (
    <div class="shelf" data-screen="add-player" role="dialog" aria-label="Add a player">
      <div class="shelf-card add-player center">
        {code && left > 0 ? (
          <>
            <h1>Ask them to point their camera at this</h1>
            {code.qr.length ? <Qr rows={code.qr} /> : <p class="big-note">The code can't be drawn here. Send them the link instead.</p>}
            <p class="code-left"><Countdown ms={code.msLeft} at={code.at} /><span>It works for one phone.</span></p>
            <button data-action="seat-share" onClick={() => share(code.link)}>Send the link instead</button>
            {said && <p class="note-line" role="status" data-share-said>{said}</p>}
          </>
        ) : coming ? (
          <><h1>Add a player</h1><div class="spinner" aria-hidden="true" /><p>Getting a code…</p></>
        ) : (
          <>
            <h1>Add a player</h1>
            <p class="big-note" role="alert" data-code-note>{ask?.ok === false ? ask.text : "That code has run out."}</p>
            <button class="primary" data-action="seat-again" onClick={() => session.seatInvite()}>Get a new code</button>
          </>
        )}
        <button class="quiet" data-action="seat-cancel" onClick={close}>Cancel</button>
      </div>
    </div>
  );
}

/** Somebody came in: said for a moment, with their name as soon as they have given it. */
function CameIn({ session, guest, words }: { session: Session; guest: Seat; words: string }) {
  useEffect(() => play("boing"), []);
  useEffect(() => {
    const t = setTimeout(() => session.seatSeen(), guest.name ? 6000 : 45_000);
    return () => clearTimeout(t);
  }, [guest.seat, guest.name]);
  return (
    <div class="came-in row" role="status" data-came-in={guest.name}>
      <Picture kind="party" word="YAY!" size={56} />
      <b class="grow">{words} is in!</b>
      <button class="quiet" data-action="came-in-ok" onClick={() => session.seatSeen()}>OK</button>
    </div>
  );
}

/** `changed`: who plays the next match is not the same any more. */
export function Players({ session, view, changed }: { session: Session; view: View; changed(): void }) {
  const { seats, seatAsk: ask, seatIn } = view;
  const code = seats?.code ?? null;
  const [open, setOpen] = useState(false);
  const closed = useRef("");            // the code put away here: the PC may name it once more before it knows
  const away = useRef(false);           // Cancel was the last thing tapped: a code still on its way opens nothing
  const [removing, setRemoving] = useState<number | null>(null);
  // An open code comes back with the screen: a share sheet or a short nap takes the app out of touch for a moment.
  useEffect(() => {
    if (!code || code.link === closed.current) return;
    if (away.current) closed.current = code.link;
    else setOpen(true);
  }, [code?.link]);
  useEffect(() => { if (seatIn !== null) setOpen(false); }, [seatIn]);
  if (!seats) return null;
  const { list, can } = seats;
  if (!can && !list.length) return <p class="card note-line" data-card="players" data-seats="old">{SEATS_OLD}</p>;

  const add = () => { session.seatSeen(); closed.current = code?.link ?? ""; away.current = false; if (session.seatInvite()) setOpen(true); };
  const close = () => { away.current = true; closed.current = code?.link ?? closed.current; setOpen(false); session.seatCancel(); };
  const gone = removing === null ? undefined : list.find((s) => s.seat === removing);
  const came = list.find((s) => s.seat === seatIn);
  const refused = !open && ask?.ok === false ? ask.text : "";
  return (
    <section class={`card players${list.length ? "" : " row"}`} data-card="players" data-seats={can ? "ok" : "old"} aria-label="Who's playing">
      {came && <CameIn key={came.seat} session={session} guest={came} words={seatWords(came, list)} />}
      {list.length > 0 ? (
        <>
          <h2>Who's playing</h2>
          <ul class="people">
            <li><span class="tick on" aria-hidden="true" /><b>You</b></li>
            {list.map((s) => {
              const name = seatWords(s, list), on = plays(s);
              return (
                <li key={s.seat} data-seat={s.seat} data-online={s.online ? "yes" : "no"}>
                  <button class="seat-pick" role="checkbox" aria-checked={on} disabled={!s.online || !can} onClick={() => { setPlays(s.seat, !on); changed(); }}>
                    <span class={`tick${on ? " on" : ""}`} aria-hidden="true" /><b>{name}</b><small><i class={`light${s.online ? " on" : ""}`} aria-hidden="true" />{s.online ? "Ready" : "Not connected"}</small>
                  </button>
                  <button class="quiet" data-action="seat-remove" aria-label={`Remove ${name}`} onClick={() => setRemoving(s.seat)}>Remove</button>
                </li>
              );
            })}
          </ul>
        </>
      ) : <span class="grow"><b>Is somebody with you?</b> <small>They can play from their own phone.</small></span>}
      {gone && (
        <div class="seat-ask" data-screen="confirm-remove" role="alertdialog" aria-label={`Remove ${seatWords(gone, list)}?`}>
          <p class="big-note"><b>Remove {seatWords(gone, list)}?</b> They'd need a new code to come back.</p>
          <div class="pair">
            <button class="primary" data-action="confirm-remove" onClick={() => { setRemoving(null); session.seatRemove(gone.seat); }}>Yes, remove</button>
            <button data-action="cancel-remove" onClick={() => setRemoving(null)}>No, keep</button>
          </div>
        </div>
      )}
      {refused && <p class="note-line" role="alert" data-seat-note>{refused}</p>}
      {!can ? <p class="note-line" data-seat-note>{SEATS_OLD}</p>
        : list.length >= seats.max ? <p class="note-line" data-seats-full>That's everybody: {seats.max + 1} players is the most.</p>
        : <button data-action="add-player" onClick={add}>Add a player</button>}
      {open && <CodeSheet session={session} view={view} code={code?.link === closed.current ? null : code} close={close} />}
    </section>
  );
}
