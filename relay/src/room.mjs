// The room rules of docs/phone-protocol.md section 1, free of any Cloudflare API so node --test can drive them.
//
// `io` is the room's surroundings:
//   sockets() -> conn[]          every accepted socket
//   info(conn) / setInfo(conn,i) the socket's small persistent record (survives hibernation)
//   send(conn, string|bytes), close(conn, code, reason)
//   claim() / saveClaim(c)       the stored {hostHash, joinHash} or null (async)
//   sha256(bytes) -> Promise<base64url>
//   now() -> ms, setAlarm(ms)
// and, for notifications, only when they are set up:
//   pushKey, testOrigin          the VAPID public key; the tests' stand-in push service
//   sub()/saveSub(s|null), pushedAt()/savePushedAt(ms)   stored (async)
//   pinged(conn) -> ms           optional: when the runtime last answered a "ping" by itself
//   push(endpoint) -> Promise<"ok"|"gone"|"failed">

import { allowedEndpoint } from "./push.mjs";

export const LIMITS = {
  joinMs: 10_000,
  maxBinary: 65536,
  maxText: 4096,
  burst: 120,        // messages
  perSecond: 30,     // refill
  maxUnjoined: 8,
  pushGapMs: 20_000,
  // A phone pings every 20 s: one not heard from for longer has perhaps lost its network with the app open, and its
  // last "visible" is no longer believed.
  heardMs: 45_000,
};

const CLOSE = 1008;

function fromB64url(s, bytes) {
  if (typeof s !== "string" || !/^[A-Za-z0-9_-]+$/.test(s) || s.length !== Math.ceil((bytes * 4) / 3)) return null;
  const bin = atob(s.replace(/-/g, "+").replace(/_/g, "/") + "=".repeat((4 - (s.length % 4)) % 4));
  return Uint8Array.from(bin, (c) => c.charCodeAt(0));
}

const live = (io, conn) => {
  const i = io.info(conn);
  return i && !i.gone ? i : null;
};

function peers(io, role, except) {
  return io.sockets().filter((c) => c !== except && live(io, c)?.role === role);
}

const other = (role) => (role === "host" ? "phone" : "host");
const control = (io, conn, msg) => io.send(conn, JSON.stringify(msg));

/** Sends the error, closes, and tells the other side that a joined socket has gone. */
function fail(io, conn, code, { quiet = false } = {}) {
  const i = io.info(conn);
  if (!i || i.gone) return;
  io.setInfo(conn, { ...i, gone: true });
  try {
    control(io, conn, { t: "error", code });
    io.close(conn, CLOSE, code);
  } catch {
    /* already closed */
  }
  if (i.role && !quiet) announceGone(io, i.role, conn);
}

function announceGone(io, role, conn) {
  if (peers(io, role, conn).length) return;
  for (const p of peers(io, other(role), conn)) control(io, p, { t: "peer", online: false });
}

export function accept(io, conn) {
  const unjoined = io.sockets().filter((c) => c !== conn && live(io, c) && !live(io, c).role).length;
  io.setInfo(conn, { role: null, at: io.now(), budget: LIMITS.burst, seen: io.now() });
  if (unjoined >= LIMITS.maxUnjoined) return fail(io, conn, "rate");
  io.setAlarm(io.now() + LIMITS.joinMs);
}

/** Closes sockets that never joined; returns the time the alarm is next needed, or null. */
export function alarm(io) {
  let next = null;
  for (const c of io.sockets()) {
    const i = live(io, c);
    if (!i || i.role) continue;
    const due = i.at + LIMITS.joinMs;
    if (due <= io.now()) fail(io, c, "bad_token");
    else next = next === null ? due : Math.min(next, due);
  }
  if (next !== null) io.setAlarm(next);
  return next;
}

export function closed(io, conn) {
  const i = io.info(conn);
  if (!i || i.gone) return;
  io.setInfo(conn, { ...i, gone: true });
  if (i.role) announceGone(io, i.role, conn);
}

export async function message(io, conn, data) {
  const i = live(io, conn);
  if (!i) return;
  const text = typeof data === "string";
  const size = text ? data.length : data.byteLength;
  if (size > (text ? LIMITS.maxText : LIMITS.maxBinary)) return fail(io, conn, "too_big");

  const now = io.now();
  const budget = Math.min(LIMITS.burst, i.budget + ((now - i.seen) / 1000) * LIMITS.perSecond) - 1;
  if (budget < 0) return fail(io, conn, "rate");
  io.setInfo(conn, { ...i, budget, seen: now });

  if (!text) {
    if (!i.role) return fail(io, conn, "bad_token");
    for (const p of peers(io, other(i.role), conn)) io.send(p, data);   // forwarded as is, never stored
    return;
  }
  if (data === "ping") return io.send(conn, "pong");   // normally answered by the runtime without waking
  if (i.role) return said(io, conn, i.role, data);
  return join(io, conn, data);
}

/** What a joined socket says about notifications. Anything else is ignored. */
async function said(io, conn, role, data) {
  if (!io.pushKey) return;
  let m;
  try {
    m = JSON.parse(data);
  } catch {
    return;
  }
  if (role === "phone" && m?.t === "visible") return io.setInfo(conn, { ...io.info(conn), visible: m.on === true });
  if (role === "phone" && m?.t === "push") {
    if (m.sub === null) return io.saveSub(null);
    if (allowedEndpoint(m.sub?.endpoint, io.testOrigin)) return io.saveSub({ endpoint: m.sub.endpoint });
    return;
  }
  if (role !== "host" || m?.t !== "notify") return;
  // They can see for themselves, if that socket is still alive. Pings answered by the runtime are not messages here.
  const heard = (p) => Math.max(live(io, p).seen ?? 0, io.pinged?.(p) ?? 0);
  if (peers(io, "phone").some((p) => live(io, p).visible && io.now() - heard(p) < LIMITS.heardMs)) return;
  const sub = await io.sub(), last = await io.pushedAt();
  if (!sub || (last && io.now() - last < LIMITS.pushGapMs)) return;
  await io.savePushedAt(io.now());
  if ((await io.push(sub.endpoint)) === "gone" && (await io.sub())?.endpoint === sub.endpoint) await io.saveSub(null);
}

async function join(io, conn, data) {
  let m;
  try {
    m = JSON.parse(data);
  } catch {
    return fail(io, conn, "bad_token");
  }
  if (!m || m.t !== "join") return fail(io, conn, "bad_token");
  if (m.v !== 1) return fail(io, conn, "version");
  if (m.role !== "host" && m.role !== "phone") return fail(io, conn, "bad_token");
  const token = fromB64url(m.token, m.role === "host" ? 32 : 16);
  if (!token) return fail(io, conn, "bad_token");
  const hash = await io.sha256(token);
  if (m.role === "host" && !fromB64url(m.joinHash, 32)) return fail(io, conn, "bad_token");

  // Only storage is awaited from here on, so the object's input gate keeps another join from interleaving.
  const claim = await io.claim();
  if (!live(io, conn) || live(io, conn).role) return;
  if (m.role === "host") {
    if (claim && claim.hostHash !== hash) return fail(io, conn, "bad_token");
    if (!claim || claim.joinHash !== m.joinHash) {
      await io.saveClaim({ hostHash: hash, joinHash: m.joinHash });
      if (claim && io.pushKey) await io.saveSub(null);
      if (claim) for (const p of peers(io, "phone", conn)) fail(io, p, "bad_token");   // the old pairing is revoked
    }
  } else {
    if (!claim) return fail(io, conn, "no_room");
    if (claim.joinHash !== hash) return fail(io, conn, "bad_token");
  }

  // One host and one phone: the newer socket wins.
  for (const old of peers(io, m.role, conn)) fail(io, old, "replaced", { quiet: true });
  io.setInfo(conn, { ...io.info(conn), role: m.role });
  const partners = peers(io, other(m.role), conn);
  control(io, conn, { t: "joined", peer: partners.length > 0, ...(m.role === "phone" && io.pushKey ? { push: io.pushKey } : {}) });
  for (const p of partners) control(io, p, { t: "peer", online: true });
}
