// The pairing link: https://<app>/#p=1&r=<room>&h=<helper static public key>&s=<one-time secret>&j=<join token>
import { unb64 } from "./bytes";

export interface PairingLink {
  r: string;
  h: string;
  s: string;
  j: string;
}

export type LinkResult = { ok: true; link: PairingLink } | { ok: false; why: "not-a-code" | "newer" };

export function parseLink(text: string): LinkResult {
  const hash = text.trim().split("#")[1];
  if (!hash) return { ok: false, why: "not-a-code" };
  const q = new URLSearchParams(hash);
  const p = q.get("p");
  if (p && p !== "1") return { ok: false, why: "newer" };
  const r = q.get("r"), h = q.get("h"), s = q.get("s"), j = q.get("j");
  const key = unb64(h, 65);
  if (!p || !unb64(r, 16) || !key || key[0] !== 4 || !unb64(s, 16) || !unb64(j, 16)) return { ok: false, why: "not-a-code" };
  return { ok: true, link: { r: r!, h: h!, s: s!, j: j! } };
}
