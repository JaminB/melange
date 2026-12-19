// A stand-in for a browser's push service: keeps what is posted to it and checks the VAPID signature.
import { createPublicKey, verify } from "node:crypto";
import { createServer } from "node:http";

export async function startPushService() {
  const got = [];
  let status = 201;
  const server = createServer((req, res) => {
    let size = 0;
    req.on("data", (d) => (size += d.length));
    req.on("end", () => {
      got.push({ path: req.url, headers: req.headers, size });
      res.writeHead(status).end();
    });
  });
  await new Promise((ok) => server.listen(0, "127.0.0.1", ok));
  const origin = `http://127.0.0.1:${server.address().port}`;
  return {
    origin, got,
    answer: (s) => { status = s; },
    close: () => { server.closeAllConnections(); server.close(); },
  };
}

/** True when `header` is a VAPID token for `audience`, signed by the key it names. */
export function vapidValid(header, publicKey, audience) {
  const m = /^vapid t=([^.]+)\.([^.]+)\.([^,]+), k=(.+)$/.exec(header ?? "");
  if (!m || m[4] !== publicKey) return false;
  const point = Buffer.from(publicKey, "base64url");
  const key = createPublicKey({ format: "jwk", key: { kty: "EC", crv: "P-256", x: point.subarray(1, 33).toString("base64url"), y: point.subarray(33).toString("base64url") } });
  const claims = JSON.parse(Buffer.from(m[2], "base64url"));
  return claims.aud === audience && claims.exp * 1000 > Date.now() && claims.exp * 1000 < Date.now() + 24 * 3600_000 && !!claims.sub
    && verify("sha256", Buffer.from(`${m[1]}.${m[2]}`), { key, dsaEncoding: "ieee-p1363" }, Buffer.from(m[3], "base64url"));
}
