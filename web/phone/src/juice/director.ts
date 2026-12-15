// The celebration director: one queue for everything the juice layer wants to say or show, so things never pile up.
// A `line` goes to the announcer's sign in the header; a `stage` item (the level reveal, a win) takes the whole screen,
// and only once the player has nothing left to tap. No DOM: node --test drives it with its own clock.
export type Where = "line" | "stage";

export interface Cue<T = unknown> {
  where: Where;
  /** Higher goes first; equal ones keep their order. */
  priority: number;
  /** Shown at least this long before the next may take its place. */
  holdMs: number;
  /** Not started by then (ms after it was asked for): dropped, never shown late. */
  staleMs: number;
  payload: T;
}

interface Queued<T> extends Cue<T> { at: number; n: number }

export interface Showing<T> { cue: Cue<T>; since: number; n: number }

/** A line stays this long at most when nothing follows it. */
export const LINE_MAX_MS = 5000;
export const LINE_HOLD_MS = 2500;

export class Director<T = unknown> {
  private queue: Queued<T>[] = [];
  private n = 0;
  line: Showing<T> | null = null;
  stage: Showing<T> | null = null;

  constructor(private readonly now: () => number) {}

  push(cue: Cue<T>) {
    this.queue.push({ ...cue, at: this.now(), n: ++this.n });
  }

  /** Everything goes, at once: the link is down, or the match is over. */
  clear() {
    this.queue = [];
    this.line = this.stage = null;
  }

  /** The stage item is done early (a tap). */
  endStage() {
    this.stage = null;
  }

  /**
   * Moves the queue on. `busy`: the player is ordering or solving, so nothing may take the screen; `connected`: with
   * the PC gone, nothing is shown at all. Returns true when what is shown changed.
   */
  step({ busy, connected }: { busy: boolean; connected: boolean }): boolean {
    const was = [this.line, this.stage];
    const now = this.now();
    if (!connected) {
      if (this.line || this.stage || this.queue.length) this.clear();
      return was[0] !== null || was[1] !== null;
    }
    this.queue = this.queue.filter((q) => now - q.at <= q.staleMs);
    const take = (where: Where) => {
      let best = -1;
      for (let i = 0; i < this.queue.length; i++) {
        const q = this.queue[i]!;
        if (q.where !== where) continue;
        if (best < 0 || q.priority > this.queue[best]!.priority) best = i;
      }
      return best < 0 ? null : this.queue.splice(best, 1)[0]!;
    };
    if (this.stage && now - this.stage.since >= this.stage.cue.holdMs) this.stage = null;
    if (!this.stage && !busy) {
      const next = take("stage");
      if (next) {
        this.stage = { cue: next, since: now, n: next.n };
        this.line = null;   // one thing at a time
      }
    }
    if (!this.stage) {
      const held = this.line ? now - this.line.since : Infinity;
      const waiting = this.queue.some((q) => q.where === "line");
      if (!this.line || (waiting && held >= this.line.cue.holdMs)) {
        const next = take("line");
        if (next) this.line = { cue: next, since: now, n: next.n };
        else if (this.line && held >= LINE_MAX_MS) this.line = null;
      } else if (!waiting && held >= Math.max(LINE_MAX_MS, this.line.cue.holdMs)) this.line = null;
    }
    return was[0] !== this.line || was[1] !== this.stage;
  }

  /** The stage is up, or waiting for the player to finish. */
  pending(where: Where): boolean {
    return this.queue.some((q) => q.where === where);
  }
}
