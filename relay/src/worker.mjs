// The Cloudflare side: routing, the Durable Object and hibernatable WebSockets. The rules are in room.mjs.
import { DurableObject } from "cloudflare:workers";
import * as room from "./room.mjs";
import { push, vapidFrom } from "./push.mjs";

const PATH = /^\/r\/[A-Za-z0-9_-]{22}$/;

export default {
  fetch(request, env) {
    const { pathname } = new URL(request.url);
    if (!PATH.test(pathname)) return new Response("Not found", { status: 404 });
    if (request.headers.get("Upgrade")?.toLowerCase() !== "websocket") return new Response("Expected a WebSocket", { status: 426 });
    return env.ROOM.get(env.ROOM.idFromName(pathname.slice(3))).fetch(request);
  },
};

export class Room extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair("ping", "pong"));
    const vapid = vapidFrom(env);
    this.io = {
      sockets: () => ctx.getWebSockets(),
      info: (ws) => ws.deserializeAttachment(),
      setInfo: (ws, info) => ws.serializeAttachment(info),
      send: (ws, data) => {
        try { ws.send(data); } catch { /* closing */ }
      },
      close: (ws, code, reason) => {
        try { ws.close(code, reason); } catch { /* closed */ }
      },
      claim: async () => (await ctx.storage.get("claim")) ?? null,
      saveClaim: (claim) => ctx.storage.put("claim", claim),
      pushKey: vapid?.publicKey,
      testOrigin: env.PUSH_TEST_ORIGIN,   // set by the tests only
      sub: async () => (await ctx.storage.get("push")) ?? null,
      saveSub: (sub) => (sub ? ctx.storage.put("push", sub) : ctx.storage.delete("push")),
      pushedAt: () => ctx.storage.get("pushedAt"),
      savePushedAt: (at) => ctx.storage.put("pushedAt", at),
      push: (endpoint) => push(endpoint, vapid),
      sha256: async (bytes) => {
        const d = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
        return btoa(String.fromCharCode(...d)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
      },
      now: () => Date.now(),
      // The last "ping" the runtime answered on its own (it does not wake the object), in ms; 0 for none.
      pinged: (ws) => ctx.getWebSocketAutoResponseTimestamp(ws)?.getTime() ?? 0,
      setAlarm: (at) => {
        ctx.waitUntil((async () => {
          const set = await ctx.storage.getAlarm();
          if (set === null || set > at) await ctx.storage.setAlarm(at);
        })());
      },
    };
  }

  fetch() {
    const [client, server] = Object.values(new WebSocketPair());
    this.ctx.acceptWebSocket(server);
    room.accept(this.io, server);
    return new Response(null, { status: 101, webSocket: client });
  }

  webSocketMessage(ws, data) {
    return room.message(this.io, ws, data);
  }

  webSocketClose(ws, code) {
    room.closed(this.io, ws);
    try { ws.close(code === 1005 || code === 1006 ? 1000 : code); } catch { /* closed */ }
  }

  webSocketError(ws) {
    room.closed(this.io, ws);
  }

  alarm() {
    room.alarm(this.io);
  }
}
