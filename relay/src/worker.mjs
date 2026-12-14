// The Cloudflare side: routing, the Durable Object and hibernatable WebSockets. The rules are in room.mjs.
import { DurableObject } from "cloudflare:workers";
import * as room from "./room.mjs";
import { idle, mail } from "./mail.mjs";
import { push, vapidFrom } from "./push.mjs";

const PATH = /^\/r\/[A-Za-z0-9_-]{22}$/;
const MAIL_PATH = /^\/m\/[A-Za-z0-9_-]{22}$/;
// The app is served from another origin; the token in Authorization is what lets a request in.
const CORS = {
  "Access-Control-Allow-Origin": "*",
  "Access-Control-Allow-Methods": "GET, PUT, POST, DELETE",
  "Access-Control-Allow-Headers": "Authorization, Content-Type",
  "Access-Control-Max-Age": "86400",
  "Cache-Control": "no-store",
};

const sha256 = async (bytes) => b64(new Uint8Array(await crypto.subtle.digest("SHA-256", bytes)));
const b64 = (bytes) => btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");

export default {
  fetch(request, env) {
    const { pathname } = new URL(request.url);
    if (MAIL_PATH.test(pathname)) {
      if (request.method === "OPTIONS") return new Response(null, { status: 204, headers: CORS });
      return env.MAILBOX.get(env.MAILBOX.idFromName(pathname.slice(3))).fetch(request);
    }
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
      sha256,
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

export class Mailbox extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    const vapid = vapidFrom(env);
    this.io = {
      load: async () => (await ctx.storage.get("box")) ?? null,
      save: (box) => (box ? ctx.storage.put("box", box) : ctx.storage.deleteAll()),
      now: () => Date.now(),
      sha256: (text) => sha256(new TextEncoder().encode(text)),
      random: () => b64(crypto.getRandomValues(new Uint8Array(12))),
      testOrigin: env.PUSH_TEST_ORIGIN,
      push: async (endpoint) => (vapid ? push(endpoint, vapid, fetch, Date.now(), { topic: "invite", ttl: "300" }) : "failed"),
      setAlarm: (at) => { ctx.waitUntil(ctx.storage.setAlarm(at)); },
    };
  }

  async fetch(request) {
    const bearer = /^Bearer (\S+)$/.exec(request.headers.get("Authorization") ?? "")?.[1];
    let body;
    if (request.method === "PUT" || request.method === "POST") {
      const text = await request.text();
      if (text.length > 8192) return new Response('{"error":"too_big"}', { status: 413, headers: CORS });
      try { body = JSON.parse(text); } catch { body = null; }
    }
    // Only storage is awaited from here on, so the object's input gate keeps another request from interleaving.
    const r = await mail(this.io, { method: request.method, bearer, body });
    return new Response(JSON.stringify(r.body), { status: r.status, headers: { ...CORS, "Content-Type": "application/json" } });
  }

  alarm() {
    return idle(this.io);
  }
}
