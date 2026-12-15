// The one time "your turn" notifications are offered, and the quiet way back to them afterwards.
import { useState } from "preact/hooks";
import { allow, decline, notifyState } from "../app/push";

export function NotifyOffer({ changed }: { changed(): void }) {
  const [state, setState] = useState(notifyState);
  const update = () => { setState(notifyState()); changed(); };
  if (state === "unasked") {   // one line: it shares the screen with the map and the order
    return (
      <section class="card offer row" data-offer="notify">
        <span class="grow">Nudge you when it is your turn, even with the screen off?</span>
        <button class="primary" data-action="notify-yes" onClick={() => void allow().then(update, update)}>Yes</button>
        <button data-action="notify-no" onClick={() => { decline(); update(); }}>No</button>
      </section>
    );
  }
  if (state !== "off") return null;
  return <footer><button class="quiet" data-action="notify-on" onClick={() => void allow().then(update, update)}>Tell me when it is my turn</button></footer>;
}
