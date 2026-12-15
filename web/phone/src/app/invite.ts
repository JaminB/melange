// Invites (protocol section 11): the mailbox at the relay and what is sealed into it. Used by the app and by the service
// worker, so no DOM. A friend's name is always the one this phone already has for them, never one from the item.
import { b64, unb64, utf8 } from "../proto/bytes";

export interface Friend {
  /** The PC's own number for them: Steam ids never reach the phone. */
  id: number;
  name: string;
  /** SHA-256 of the token they hold for this phone's mailbox: what an item of theirs is `from`. */
  hash: string;
  /** Their mailbox and the token they made for us. */
  box: string;
  send: string;
  key: CryptoKey;
  mute: boolean;
}

export interface Mail {
  /** The relay, over http(s). */
  url: string;
  box: string;
  owner: string;
  friends: Friend[];
}

export interface Item { id: string; from: string; at: number; exp: number; data: string }
export interface Box { now: number; items: Item[] }

export interface Invite {
  inv: string;
  /** The mailbox item: what the PC is asked to accept. */
  item: string;
  friend: number;
  name: string;
  players: number;
  max: number;
  msLeft: number;
  /** From a muted friend: shown, never notified (section 11). */
  mute: boolean;
}

export type Reply = "declined" | "pc_off";

export const INVITE_TTL_S = 300;

const aad = (from: string, to: string) => utf8(`melange-invite-v1|${from}|${to}`);

export async function seal(key: CryptoKey, from: string, to: string, payload: object, iv = crypto.getRandomValues(new Uint8Array(12))): Promise<string> {
  const sealed = new Uint8Array(await crypto.subtle.encrypt({ name: "AES-GCM", iv, additionalData: aad(from, to) }, key, utf8(JSON.stringify(payload))));
  const out = new Uint8Array(iv.length + sealed.length);
  out.set(iv);
  out.set(sealed, iv.length);
  return b64(out);
}

export async function open(key: CryptoKey, from: string, to: string, data: string): Promise<Record<string, unknown> | null> {
  try {
    const bytes = unb64(data);
    if (!bytes || bytes.length < 29) return null;
    const plain = await crypto.subtle.decrypt({ name: "AES-GCM", iv: bytes.slice(0, 12), additionalData: aad(from, to) }, key, bytes.slice(12));
    const m = JSON.parse(new TextDecoder().decode(plain));
    return m && typeof m === "object" ? m : null;
  } catch {
    return null;
  }
}

const request = (mail: Mail, fetcher: typeof fetch, box: string, token: string, method: string, body?: object) =>
  fetcher(`${mail.url}/m/${box}`, { method, headers: { Authorization: `Bearer ${token}` }, ...(body ? { body: JSON.stringify(body) } : {}), cache: "no-store" });

/** This phone's own mailbox; null when it cannot be had now. */
export async function fetchBox(mail: Mail, fetcher: typeof fetch = fetch): Promise<Box | null> {
  try {
    const res = await request(mail, fetcher, mail.box, mail.owner, "GET");
    if (!res.ok) return null;
    const box = (await res.json()) as Box;
    return typeof box.now === "number" && Array.isArray(box.items) ? box : null;
  } catch {
    return null;
  }
}

/** The invites that can still be answered, oldest first: unexpired, from a friend, sealed by them, not cancelled. */
export async function liveInvites(mail: Mail, box: Box): Promise<Invite[]> {
  const found = new Map<string, Invite>();
  const cancelled = new Set<string>();
  for (const item of box.items) {
    const friend = mail.friends.find((f) => f.hash === item.from);
    if (!friend || !(item.exp > box.now)) continue;
    const m = await open(friend.key, friend.box, mail.box, item.data);
    if (!m || typeof m.inv !== "string" || m.inv.length > 64) continue;
    const id = `${friend.id}:${m.inv}`;
    if (m.t === "cancel") cancelled.add(id);
    else if (m.t === "invite") {
      found.set(id, {
        inv: m.inv, item: item.id, friend: friend.id, name: friend.name,
        players: Number(m.players) || 1, max: Number(m.max) || 4, msLeft: item.exp - box.now, mute: friend.mute,
      });
    }
  }
  return [...found].filter(([id]) => !cancelled.has(id)).map(([, i]) => i);
}

/** A friend took an invite back within the last `ms` (a "cancel" sealed by them). Their replies to this phone's own
 *  invites sit in the same box and are not this. */
export async function cancelledLately(mail: Mail, box: Box, ms = 60_000): Promise<boolean> {
  for (const item of box.items) {
    const friend = mail.friends.find((f) => f.hash === item.from);
    if (!friend || friend.mute || !(box.now - item.at < ms)) continue;   // a muted friend's invite was never told
    const m = await open(friend.key, friend.box, mail.box, item.data);
    if (m?.t === "cancel") return true;
  }
  return false;
}

/** An answer to the one who invited, from the phone itself: it works with the PC off. */
export async function postReply(mail: Mail, friend: Friend, inv: string, r: Reply, fetcher: typeof fetch = fetch): Promise<boolean> {
  try {
    const data = await seal(friend.key, mail.box, friend.box, { t: "reply", inv, r });
    return (await request(mail, fetcher, friend.box, friend.send, "POST", { data, ttl: INVITE_TTL_S, ring: false })).ok;
  } catch {
    return false;
  }
}

export async function putPush(mail: Mail, endpoint: string | null, fetcher: typeof fetch = fetch): Promise<boolean> {
  try {
    return (await request(mail, fetcher, mail.box, mail.owner, "PUT", { push: endpoint === null ? null : { endpoint } })).ok;
  } catch {
    return false;
  }
}

export const relayHttp = (ws: string) => ws.replace(/^ws/, "http").replace(/\/+$/, "");
