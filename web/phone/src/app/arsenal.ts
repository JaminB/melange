// Weapon names and pictures (protocol section 12). The PC says what every weapon is called on this player's panel and
// which picture it has, by the picture's content hash; the pictures themselves come from the player's own game and mods,
// are asked for only when this phone does not have them, and are kept. None is part of the app.
import { cleanText } from "./messages";
import type { Value } from "./kv";

/** `icon`: the picture's hash, "" when the PC has none. */
export interface Arm { id: string; name: string; icon: string }

const HASH = /^[0-9a-f]{32}$/;

/** The `weapons` message; what is unusable is left out. */
export function arsenal(m: Record<string, unknown>): Arm[] {
  const out: Arm[] = [];
  for (const v of (Array.isArray(m.list) ? m.list : []).slice(0, 128)) {
    const w = (v && typeof v === "object" ? v : {}) as Record<string, unknown>;
    const name = cleanText(w.name);
    if (typeof w.id !== "string" || !w.id || w.id.length > 80 || !name) continue;
    out.push({ id: w.id, name, icon: typeof w.icon === "string" && HASH.test(w.icon) ? w.icon : "" });
  }
  return out;
}

const short = (id: string) => id.replace(/^k(Weapon|Utility|Mystery)/, "").toLowerCase();

/** By the game's id, however it was written ("kWeaponBazooka" or "Bazooka"). */
export function armOf(list: Arm[], id: unknown): Arm | undefined {
  if (typeof id !== "string" && typeof id !== "number") return undefined;
  const key = String(id);
  return list.find((a) => a.id === key) ?? list.find((a) => short(a.id) === short(key));
}

/** What the player sees it called in the game; `otherwise` with a PC that does not say. */
export const armName = (list: Arm[], id: unknown, otherwise: string) => armOf(list, id)?.name ?? otherwise;

/** A result whose pickups are called what the game calls them. */
export const namedGains = <R extends { gained: { id?: string; name: string; count: number }[] }>(r: R, list: Arm[]): R =>
  ({ ...r, gained: r.gained.map((g) => ({ ...g, name: armName(list, g.id || g.name, g.name) })) });

// ---------------------------------------------------------------- the pictures

/** Hash to PNG, base64. */
export type Kept = Record<string, string>;

const MAX_CHARS = 40_000, MAX_KEPT = 256, BATCH = 8, RETRY_MS = 6000, TRIES = 3;

/** A data URL for bytes that really are the 64x64 PNG this hash names; else null. Nothing else becomes an image. */
export async function picture(hash: string, b64: unknown): Promise<string | null> {
  if (!HASH.test(hash) || typeof b64 !== "string" || b64.length > MAX_CHARS || !/^[A-Za-z0-9+/]+={0,2}$/.test(b64)) return null;
  let bytes: Uint8Array<ArrayBuffer>;
  try {
    bytes = Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
  } catch { return null; }
  // Signature, then the first chunk: IHDR of 64 by 64.
  const head = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52, 0, 0, 0, 64, 0, 0, 0, 64];
  if (bytes.length < 33 || head.some((b, i) => bytes[i] !== b)) return null;
  const sum = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  const hex = [...sum.subarray(0, 16)].map((b) => b.toString(16).padStart(2, "0")).join("");
  return hex === hash ? `data:image/png;base64,${b64}` : null;
}

export class IconBook {
  /** The pictures this phone has, ready to show. */
  urls: ReadonlyMap<string, string> = new Map();
  private kept = new Map<string, string>();
  private wanted: string[] = [];
  private asked = new Set<string>();
  private askedAt = 0;
  private tries = new Map<string, number>();
  private loaded: Promise<void> | null = null;

  constructor(
    private readonly store: Value<Kept>,
    /** Sends the request; false when there is nothing to send it on. */
    private readonly ask: (want: string[]) => boolean,
    private readonly changed: () => void,
    private readonly now: () => number,
  ) {}

  load(): Promise<void> {
    return this.loaded ??= (async () => {
      const saved = (await this.store.load().catch(() => undefined)) ?? {};
      for (const [hash, b64] of Object.entries(saved).slice(-MAX_KEPT)) await this.keep(hash, b64);
      if (this.kept.size) this.changed();
    })();
  }

  /** The pictures the PC's list names, the most needed first. */
  async want(hashes: string[]) {
    this.wanted = [...new Set(hashes.filter((h) => HASH.test(h)))];
    await this.load();
    this.pump();
  }

  /** An `icon` message. Only one that was asked for is taken. */
  async receive(hash: unknown, png: unknown) {
    if (typeof hash !== "string" || !this.asked.has(hash)) return;
    const good = await this.keep(hash, png);
    if (!good) this.tries.set(hash, TRIES);   // the same bytes would come again
    this.asked.delete(hash);
    if (good) this.changed();
    if (this.asked.size) return;
    await this.save();
    this.pump();
  }

  /** Now and then: what was not answered is asked for again, a few times. */
  tick() {
    if (this.asked.size && this.now() - this.askedAt < RETRY_MS) return;
    this.asked.clear();
    this.pump();
  }

  /** A new session: nothing is on its way any more, and everything may be asked for again. */
  reset() {
    this.asked.clear();
    this.tries.clear();
  }

  private pump() {
    if (this.asked.size) return;
    const batch = this.wanted.filter((h) => !this.kept.has(h) && (this.tries.get(h) ?? 0) < TRIES).slice(0, BATCH);
    if (!batch.length || !this.ask(batch)) return;
    for (const h of batch) this.tries.set(h, (this.tries.get(h) ?? 0) + 1);
    this.asked = new Set(batch);
    this.askedAt = this.now();
  }

  private async keep(hash: string, b64: unknown): Promise<boolean> {
    const url = await picture(hash, b64);
    if (!url) return false;
    this.kept.delete(hash);
    this.kept.set(hash, b64 as string);
    const urls = new Map(this.urls).set(hash, url);
    for (const old of this.kept.keys()) {
      if (this.kept.size <= MAX_KEPT) break;
      this.kept.delete(old);
      urls.delete(old);
    }
    this.urls = urls;
    return true;
  }

  private save() {
    return this.store.save(Object.fromEntries(this.kept)).catch(() => {});
  }
}
