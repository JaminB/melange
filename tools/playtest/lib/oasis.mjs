// Oasis JSON-RPC client over Node's built-in WebSocket (Node >= 22). Same wire protocol as the SDK client that
// erg-mcp (src/oasis.ts) reuses: connect to ws://<host>/ws?k=<launch token> (Node sends no Origin header, so the server
// checks the token), send {t:"hello",proto:1,build:"dev",client}, wait for {t:"welcome"}, then {t:"call",id,m,p} ->
// {t:"res",id,r} | {t:"err",id,code,msg,data}. The launch URL comes from <inst>/Melange/oasis_url.txt (TestIso UrlFile).
import fs from "node:fs";

export const PROTOCOL = 1;

/** A launch URL (http://127.0.0.1:<port>/?k=<token>) or ws:// URL as the socket URL ws://<host>/ws?k=<token>. */
export function socketUrl(u) {
  const url = new URL(String(u).trim());
  const k = url.searchParams.get("k");
  if (!k) throw new Error("the Oasis URL carries no ?k= launch token");
  if (url.protocol !== "http:" && url.protocol !== "ws:") throw new Error(`expected an http:// launch URL or a ws:// URL, got ${url.protocol}`);
  return `ws://${url.host}/ws?k=${encodeURIComponent(k)}`;
}
export const maskUrl = (s) => String(s).replace(/([?&]k=)[^&\s]+/g, "$1***");

export class RpcError extends Error {
  constructor(code, msg, data) { super(msg); this.name = "RpcError"; this.code = code; this.data = data; }
}

/** Opens one client and waits for the welcome. Rejects on refusal or silence. */
export function open(url, { openTimeoutMs = 10000, build = "dev", WebSocketImpl = globalThis.WebSocket } = {}) {
  if (!WebSocketImpl) throw new Error("no global WebSocket (needs Node 22 or newer)");
  const wsUrl = socketUrl(url);
  return new Promise((resolve, reject) => {
    const ws = new WebSocketImpl(wsUrl);
    const pending = new Map();
    let nextId = 1, welcome = null, settled = false, closed = null;
    const failAll = (e) => { for (const [id, p] of pending) { clearTimeout(p.timer); p.reject(e); pending.delete(id); } };
    const client = {
      welcome: () => welcome,
      has: (m) => !!welcome && (welcome.methods || []).includes(m),
      lastClose: () => closed,
      call(method, params = {}, timeoutMs = 10000) {
        return new Promise((res, rej) => {
          if (ws.readyState !== 1) return rej(new RpcError(-1, "not connected"));
          const id = nextId++;
          const timer = setTimeout(() => { pending.delete(id); rej(new RpcError(-2, `${method}: no answer within ${timeoutMs} ms`)); }, timeoutMs);
          pending.set(id, { resolve: res, reject: rej, timer });
          ws.send(JSON.stringify({ t: "call", id, m: method, p: params }));
        });
      },
      close() { try { ws.close(1000, "closed"); } catch { /* closed */ } },
    };
    const timer = setTimeout(() => done(new Error(`no welcome from ${maskUrl(wsUrl)} within ${openTimeoutMs / 1000} s`)), openTimeoutMs);
    const done = (err) => {
      if (settled) return;
      settled = true; clearTimeout(timer);
      if (err) { client.close(); reject(err); } else resolve(client);
    };
    ws.onopen = () => ws.send(JSON.stringify({ t: "hello", proto: PROTOCOL, build, client: "pt" }));
    ws.onmessage = (ev) => {
      let m;
      try { m = JSON.parse(typeof ev.data === "string" ? ev.data : ""); } catch { return; }
      if (!m || typeof m.t !== "string") return;
      if (m.t === "welcome") { welcome = m; done(); }
      else if (m.t === "bye") closed = { code: 1002, reason: m.reason };
      else if (m.t === "res" || m.t === "err") {
        const p = pending.get(m.id);
        if (!p) return;
        pending.delete(m.id); clearTimeout(p.timer);
        if (m.t === "res") p.resolve(m.r); else p.reject(new RpcError(m.code, m.msg, m.data));
      }
    };
    ws.onerror = () => {};
    ws.onclose = (ev) => {
      closed ??= { code: ev?.code, reason: ev?.reason };
      failAll(new RpcError(-1, "disconnected"));
      done(new Error(`could not connect to ${maskUrl(wsUrl)}: nothing listens there or the token is wrong (${ev?.code ?? "?"})`));
    };
  });
}

export function readUrlFile(file) {
  try { const t = fs.readFileSync(file, "utf8").trim(); return t || null; } catch { return null; }
}

/** One-shot: connect, call, close. */
export async function rpcOnce(url, method, params = {}, { timeoutMs = 10000, openTimeoutMs = 10000 } = {}) {
  const c = await open(url, { openTimeoutMs });
  try { return await c.call(method, params, timeoutMs); } finally { c.close(); }
}
