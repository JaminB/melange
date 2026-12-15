// "How a turn works": three cards, Skip on every one, shown once on the clubhouse after pairing and reopenable from it.
// Never during the player's own turn: it lives on the screens outside a match only.
import { useState } from "preact/hooks";
import { Picture } from "../juice/Art";

const KEY = "melange.howto";
export const seenHowTo = () => { try { return localStorage.getItem(KEY) === "1"; } catch { return true; } };
const markSeen = () => { try { localStorage.setItem(KEY, "1"); } catch { /* shown again next time, then */ } };

const CARDS = [
  { title: "1 Walk", text: "When it's your go, tap the map to set up to three stops for your worm, or let it stay put.", art: "walk" as const },
  { title: "2 Shoot", text: "A weapon and the nearest enemy are already picked. Tap a chip or a worm on the map to change them.", art: "aim" as const },
  { title: "3 Brain", text: "Solve a chess puzzle. Any move is fine: the better it is, the better your worm walks and aims.", art: "brain" as const },
];

export function HowTo({ close }: { close(): void }) {
  const [n, setN] = useState(0);
  const done = () => { markSeen(); close(); };
  const c = CARDS[n]!;
  return (
    <section class="card howto" data-card="howto" aria-label="How a turn works">
      <div class="row">
        <h2 class="grow">How a turn works <small>{n + 1} of 3</small></h2>
        <button class="quiet" data-action="howto-skip" onClick={done}>Skip</button>
      </div>
      <div class="howto-body">
        <Picture size={76} kind={c.art} />
        <div><h3>{c.title}</h3><p>{c.text}</p></div>
      </div>
      <button data-action="howto-next" onClick={() => (n < 2 ? setN(n + 1) : done())}>{n < 2 ? "Next" : "Got it!"}</button>
    </section>
  );
}
