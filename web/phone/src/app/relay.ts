// The relay socket: joins the room, keeps itself alive and reconnects with 1 s doubling to 30 s.
import type { Bytes } from "../proto/bytes";
import type { Transport, TransportEvents, TransportProblem } from "./transport";

export interface RelayOptions {
  url: string;     // wss://<relay>
  room: string;
  token: string;   // J
  WebSocket?: typeof WebSocket;
  pingMs?: number;
  pongMs?: number;
  firstRetryMs?: number;
}

export class RelayTransport implements Transport {
  private ws: WebSocket | null = null;
  private events!: TransportEvents;
  private retry: ReturnType<typeof setTimeout> | undefined;
  private ping: ReturnType<typeof setTimeout> | undefined;
  private pong: ReturnType<typeof setTimeout> | undefined;
  private delay: number;
  private stopped = false;
  private joined = false;

  constructor(private readonly o: RelayOptions) {
    this.delay = o.firstRetryMs ?? 1000;
  }

  start(events: TransportEvents) {
    this.events = events;
    this.stopped = false;
    this.open();
  }

  send(frame: Bytes) {
    if (this.joined && this.ws?.readyState === 1) this.ws.send(frame);
  }

  control(message: object) {
    if (this.joined && this.ws?.readyState === 1) this.ws.send(JSON.stringify(message));
  }

  wake() {
    if (this.stopped) return;
    if (!this.ws || this.ws.readyState > 1) {
      this.delay = this.o.firstRetryMs ?? 1000;
      this.open();
    } else if (this.joined) this.probe(3000);   // a socket can look open long after the phone slept
  }

  stop() {
    this.stopped = true;
    this.drop();
    clearTimeout(this.retry);
  }

  private drop() {
    clearTimeout(this.ping);
    clearTimeout(this.pong);
    this.joined = false;
    const ws = this.ws;
    this.ws = null;
    if (!ws) return;
    ws.onopen = ws.onmessage = ws.onclose = ws.onerror = null;
    try { ws.close(); } catch { /* not open yet */ }
  }

  private lost() {
    this.drop();
    if (this.stopped) return;
    this.events.down(false);
    clearTimeout(this.retry);
    this.retry = setTimeout(() => this.open(), this.delay);
    this.delay = Math.min(this.delay * 2, 30_000);
  }

  private open() {
    this.drop();
    clearTimeout(this.retry);
    if (this.stopped) return;
    const WS = this.o.WebSocket ?? WebSocket;
    const ws = new WS(`${this.o.url}/r/${this.o.room}`);
    ws.binaryType = "arraybuffer";
    this.ws = ws;
    this.pong = setTimeout(() => this.lost(), 10_000);   // no "joined" in time
    ws.onopen = () => ws.send(JSON.stringify({ t: "join", v: 1, role: "phone", token: this.o.token }));
    ws.onclose = ws.onerror = () => this.lost();
    ws.onmessage = (e: MessageEvent) => {
      if (typeof e.data !== "string") return this.events.frame(new Uint8Array(e.data as ArrayBuffer));
      if (e.data === "pong") return clearTimeout(this.pong);
      let m: { t?: string; peer?: boolean; online?: boolean; code?: string; push?: unknown };
      try { m = JSON.parse(e.data); } catch { return; }
      if (m.t === "joined") {
        clearTimeout(this.pong);
        this.joined = true;
        this.delay = this.o.firstRetryMs ?? 1000;
        this.schedulePing();
        this.events.joined?.(typeof m.push === "string" ? m.push : null);
        if (m.peer) this.events.up();
        else this.events.down(true);
      } else if (m.t === "peer") {
        if (m.online) this.events.up();
        else this.events.down(true);
      } else if (m.t === "error") this.error(m.code ?? "");
    };
  }

  private error(code: string) {
    if (code === "replaced" || code === "version") {
      this.stop();   // reconnecting would only take the room back from the other window
      this.events.problem(code);
      return;
    }
    this.lost();
    if (code === "bad_token" || code === "no_room") {
      clearTimeout(this.retry);
      this.delay = code === "bad_token" ? 30_000 : this.delay;
      this.retry = setTimeout(() => this.open(), this.delay);
      this.events.problem(code as TransportProblem);
    }
  }

  private schedulePing() {
    clearTimeout(this.ping);
    this.ping = setTimeout(() => this.probe(this.o.pongMs ?? 8000), this.o.pingMs ?? 20_000);
  }

  private probe(wait: number) {
    if (this.ws?.readyState !== 1) return this.lost();
    this.ws.send("ping");
    clearTimeout(this.pong);
    this.pong = setTimeout(() => this.lost(), wait);
    this.schedulePing();
  }
}
