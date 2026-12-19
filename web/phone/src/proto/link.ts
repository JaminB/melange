// The pairing link: https://<app>/#p=1&r=<room>&h=<helper static public key>&s=<one-time secret>&j=<join token>
// #p=2&…&g=1 invites a guest to another player's PC (protocol section 15): another number, so that an app from before guests
// refuses it instead of taking it for the code of its own PC. #p=3&…&g=1 is the door of a party: one link for many phones.
// #p=4&l=<lobby id> is a lobby of the game (section 11): a link, but not to a PC.
import { unb64 } from "./bytes";

export interface PairingLink {
  r: string;
  h: string;
  s: string;
  j: string;
}

/** A lobby's id as the game writes it: a plain number that fits 64 bits. Anything longer would be read as another lobby's,
 *  and one with zeros before it would be a second name for the same one. */
export const isLobby = (id: unknown): id is string =>
  typeof id === "string" && /^[1-9][0-9]{0,19}$/.test(id) && (id.length < 20 || id <= "18446744073709551615");

/** The address this app was opened at. */
const page = () => (typeof location === "undefined" ? "" : location.origin + location.pathname);
/** The links, made anew on the app's own address: what a PC sends may lead anywhere, so only its fields are used. */
export const lobbyHref = (lobby: string, at = page()): string => `${at}#p=4&l=${lobby}`;
export const partyHref = (l: PairingLink, door: boolean, at = page()): string => `${at}#p=${door ? 3 : 2}&r=${l.r}&h=${l.h}&s=${l.s}&j=${l.j}&g=1`;

export type LinkResult =
  | { ok: true; link: PairingLink; guest: boolean; door: boolean }
  | { ok: false; why: "lobby"; lobby: string }
  | { ok: false; why: "not-a-code" | "newer" };

export function parseLink(text: string): LinkResult {
  const hash = text.trim().split("#")[1];
  if (!hash) return { ok: false, why: "not-a-code" };
  const q = new URLSearchParams(hash);
  const p = q.get("p"), door = p === "3" && q.get("g") === "1", guest = door || (p === "2" && q.get("g") === "1");
  if (p === "4") {
    const lobby = q.get("l") ?? "";
    return isLobby(lobby) ? { ok: false, why: "lobby", lobby } : { ok: false, why: "not-a-code" };
  }
  if (p && !guest && p !== "1") return { ok: false, why: "newer" };
  if (!guest && q.has("g")) return { ok: false, why: "not-a-code" };
  const r = q.get("r"), h = q.get("h"), s = q.get("s"), j = q.get("j");
  const key = unb64(h, 65);
  if (!p || !unb64(r, 16) || !key || key[0] !== 4 || !unb64(s, 16) || !unb64(j, 16)) return { ok: false, why: "not-a-code" };
  return { ok: true, link: { r: r!, h: h!, s: s!, j: j! }, guest, door };
}
