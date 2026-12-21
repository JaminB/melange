// The mailbox of docs/phone-protocol.md section 11: sealed invites waiting for a phone whose PC may be off. It stores
// token hashes, one push endpoint and ciphertext; it is never told who anybody is. No Cloudflare API here.
//
// `io`: load() / save(box|null) (async), now(), sha256(string) -> Promise<base64url>, testOrigin,
//       push(endpoint) -> Promise<"ok"|"gone"|"failed">, random() -> base64url id, setAlarm(ms)
import { allowedEndpoint } from "./push.mjs";

export const MAIL = {
  grants: 100,
  data: 2048,
  perSender: 4,       // items held
  items: 32,
  perMinute: 6,
  perHour: 40,
  ringGapMs: 15_000,
  rings: 20,          // per ringSpanMs
  ringSpanMs: 600_000,
  minTtl: 10,
  maxTtl: 600,
  idleMs: 60 * 86_400_000,
};

const B64 = /^[A-Za-z0-9_-]+$/;
const token = (s) => typeof s === "string" && s.length >= 16 && s.length <= 64 && B64.test(s);
const answer = (status, body) => ({ status, body });

/** What has expired, or was left by a grant that is gone, goes. */
function prune(box, now) {
  const granted = new Set(box.grants.map((g) => g.h));
  box.items = box.items.filter((i) => i.exp > now && granted.has(i.from));
  for (const [h, hits] of Object.entries(box.hits)) {
    const kept = hits.filter((t) => now - t < 3_600_000);
    if (kept.length && granted.has(h)) box.hits[h] = kept;
    else delete box.hits[h];
  }
  for (const h of Object.keys(box.rang)) if (!granted.has(h)) delete box.rang[h];
  box.rings = box.rings.filter((t) => now - t < MAIL.ringSpanMs);
}

async function save(io, box) {
  box.seen = io.now();
  await io.save(box);
  io.setAlarm(box.seen + MAIL.idleMs);
}

/** The alarm: a box nobody has used for long is forgotten. */
export async function idle(io) {
  const box = await io.load();
  if (!box) return;
  if (io.now() - box.seen >= MAIL.idleMs) await io.save(null);
  else io.setAlarm(box.seen + MAIL.idleMs);
}

export async function mail(io, { method, bearer, body }) {
  if (!token(bearer)) return answer(403, { error: "forbidden" });
  const hash = await io.sha256(bearer);
  let box = await io.load();
  const now = io.now();
  if (box) prune(box, now);

  if (method === "POST") {
    // The same answer for no box and no grant: a mailbox cannot be probed for.
    const grant = box?.grants.find((g) => g.h === hash);
    if (!grant) return answer(403, { error: "forbidden" });
    const { data, ttl, ring } = body ?? {};
    if (typeof data !== "string" || data.length < 16 || data.length > MAIL.data || !B64.test(data) ||
        !Number.isInteger(ttl) || ttl < MAIL.minTtl || ttl > MAIL.maxTtl) return answer(400, { error: "bad_request" });
    const hits = box.hits[hash] ?? [];
    if (hits.filter((t) => now - t < 60_000).length >= MAIL.perMinute || hits.length >= MAIL.perHour) return answer(429, { error: "rate" });
    box.hits[hash] = [...hits, now];
    const id = io.random();
    box.items.push({ id, from: hash, at: now, exp: now + ttl * 1000, data });
    const mine = box.items.filter((i) => i.from === hash);
    const drop = new Set(mine.slice(0, Math.max(0, mine.length - MAIL.perSender)));
    box.items = box.items.filter((i) => !drop.has(i)).slice(-MAIL.items);
    const push = ring === true && !grant.mute && box.push && box.rings.length < MAIL.rings &&
      !(box.rang[hash] && now - box.rang[hash] < MAIL.ringGapMs);
    if (push) {
      box.rang[hash] = now;
      box.rings.push(now);
    }
    await save(io, box);
    if (push) {
      const endpoint = box.push.endpoint;
      if ((await io.push(endpoint)) === "gone") {
        const latest = await io.load();
        if (latest?.push?.endpoint === endpoint) await io.save({ ...latest, push: null });
      }
    }
    return answer(200, { now, id });
  }

  if (method === "PUT") {
    if (box && box.owner !== hash) return answer(403, { error: "forbidden" });
    box ??= { owner: hash, grants: [], push: null, items: [], hits: {}, rang: {}, rings: [], seen: now };
    const { grants, push } = body ?? {};
    if (grants !== undefined) {
      if (!Array.isArray(grants) || grants.length > MAIL.grants || !grants.every((g) => typeof g?.h === "string" && g.h.length === 43 && B64.test(g.h)))
        return answer(400, { error: "bad_request" });
      box.grants = grants.map((g) => ({ h: g.h, mute: g.mute === true }));
    }
    if (push !== undefined) {
      if (push !== null && !allowedEndpoint(push?.endpoint, io.testOrigin)) return answer(400, { error: "bad_request" });
      box.push = push && { endpoint: push.endpoint };
    }
    prune(box, now);
    await save(io, box);
    return answer(200, { now });
  }

  if (!box) return answer(404, { error: "no_box" });
  if (box.owner !== hash) return answer(403, { error: "forbidden" });
  if (method === "GET") {
    if (now - box.seen > 3_600_000) await save(io, box);
    return answer(200, { now, items: box.items.map(({ id, from, at, exp, data }) => ({ id, from, at, exp, data })) });
  }
  if (method === "DELETE") {
    await io.save(null);
    return answer(200, { now });
  }
  return answer(405, { error: "bad_request" });
}
