// Web Push with VAPID (RFC 8030, 8292), for "it is your turn" and "a friend wants to play". The push has no body, so
// there is nothing to encrypt and nothing about the match or the friend ever reaches a push service. No Cloudflare API here either.

// The browsers' own push services. The relay posts nowhere else, whatever a phone claims its address is.
const HOSTS = [/^fcm\.googleapis\.com$/, /^updates\.push\.services\.mozilla\.com$/, /(^|\.)push\.apple\.com$/, /\.notify\.windows\.com$/];

/** `testOrigin`: one more origin, plain http on this machine, for the tests' stand-in push service. */
export function allowedEndpoint(endpoint, testOrigin) {
  if (typeof endpoint !== "string" || endpoint.length > 1000) return false;
  let u;
  try { u = new URL(endpoint); } catch { return false; }
  if (u.username || u.password) return false;
  if (testOrigin && u.origin === testOrigin && u.hostname === "127.0.0.1") return true;
  return u.protocol === "https:" && !u.port && HOSTS.some((h) => h.test(u.hostname));
}

const b64 = (bytes) => btoa(String.fromCharCode(...new Uint8Array(bytes))).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
const bytes = (s) => Uint8Array.from(atob(s.replace(/-/g, "+").replace(/_/g, "/")), (c) => c.charCodeAt(0));
const text = (o) => b64(new TextEncoder().encode(JSON.stringify(o)));

/** {publicKey, privateKey, subject} from the deploy secrets, or null when push is not set up (or set up wrong). */
export function vapidFrom(env) {
  const publicKey = env.VAPID_PUBLIC_KEY, privateKey = env.VAPID_PRIVATE_KEY;
  if (!/^[A-Za-z0-9_-]{87}$/.test(publicKey ?? "") || !/^[A-Za-z0-9_-]{43}$/.test(privateKey ?? "")) return null;
  return { publicKey, privateKey, subject: env.VAPID_SUBJECT || "https://melange.invalid" };
}

export async function authorization(endpoint, vapid, nowMs) {
  const pub = bytes(vapid.publicKey);
  const key = await crypto.subtle.importKey("jwk",
    { kty: "EC", crv: "P-256", x: b64(pub.slice(1, 33)), y: b64(pub.slice(33, 65)), d: vapid.privateKey },
    { name: "ECDSA", namedCurve: "P-256" }, false, ["sign"]);
  const signed = `${text({ typ: "JWT", alg: "ES256" })}.${text({ aud: new URL(endpoint).origin, exp: Math.floor(nowMs / 1000) + 12 * 3600, sub: vapid.subject })}`;
  const signature = await crypto.subtle.sign({ name: "ECDSA", hash: "SHA-256" }, key, new TextEncoder().encode(signed));
  return `vapid t=${signed}.${b64(signature)}, k=${vapid.publicKey}`;
}

/** Sends the empty push. Returns "ok", "gone" (forget the subscription) or "failed". */
export async function push(endpoint, vapid, fetcher = fetch, nowMs = Date.now(), { topic = "turn", ttl = "90" } = {}) {
  try {
    const res = await fetcher(endpoint, {
      method: "POST",
      // A turn is short: a push the phone cannot have within a minute and a half is not worth having.
      headers: { Authorization: await authorization(endpoint, vapid, nowMs), TTL: ttl, Urgency: "high", Topic: topic, "Content-Length": "0" },
      redirect: "manual",
    });
    return res.status === 404 || res.status === 410 ? "gone" : res.status < 300 ? "ok" : "failed";
  } catch {
    return "failed";
  }
}
