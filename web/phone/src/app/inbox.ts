// The phone's side of invites (protocol section 11): keeps the links the PC gave it, so that the mailbox can be read and
// answered with the PC off, and holds "Join" until the PC can act on it. No DOM, so node --test drives it.
import { unb64 } from "../proto/bytes";
import { fetchBox, type Invite, liveInvites, type Mail, postReply, putPush } from "./invite";
import type { Value } from "./kv";
import type { Social } from "./messages";

export interface Stored {
  mail: Mail;
  /** Invites answered here (or told of): not shown (or rung) again. Newest last. */
  done: string[];
  told: string[];
  /** Join was tapped: asked of the PC until it answers or the invite runs out. */
  joining: { key: string; item: string; until: number } | null;
}

export interface InboxView {
  invites: Invite[];
  /** The invite Join was tapped on. */
  joining: string | null;
}

export const inviteKey = (i: Invite) => `${i.friend}:${i.inv}`;
/** The invite a push tells of: the newest one not answered nor told yet. A muted friend's invites arrive but never notify:
 *  the relay does not ring for them, and nor does a push that came for something else. */
export const toTell = (live: Invite[], s: Pick<Stored, "done" | "told">) =>
  live.filter((i) => !i.mute && !s.done.includes(inviteKey(i)) && !s.told.includes(inviteKey(i))).at(-1);

/** Two lists of invite keys as one, oldest first, the last 50. */
export const union = (a: string[], b: string[]) => [...a, ...b.filter((k) => !a.includes(k))].slice(-50);

/** `mine` with what the other side (the service worker, or the app) has written to the same box since: answered and
 *  rung invites are only ever added, so neither side's are lost. */
export function merged(mine: Stored, theirs: Stored | undefined): Stored {
  if (!theirs || theirs.mail.box !== mine.mail.box) return mine;
  return { ...mine, done: union(theirs.done, mine.done), told: union(theirs.told, mine.told) };
}

export async function toMail(social: Social, url: string): Promise<Mail | null> {
  if (!social.on || !social.mail) return null;
  const friends = [];
  for (const f of social.friends) {
    const raw = unb64(f.key, 32);
    if (!raw) continue;
    const key = await crypto.subtle.importKey("raw", raw, "AES-GCM", false, ["encrypt", "decrypt"]);
    friends.push({ id: f.id, name: f.name, hash: f.hash, box: f.box, send: f.send, key, mute: f.mute });
  }
  return { url, box: social.mail.box, owner: social.mail.owner, friends };
}

export interface InboxOptions {
  store: Value<Stored>;
  /** The relay over http(s). */
  url: string;
  fetch?: typeof fetch;
  now?(): number;
}

export class Inbox {
  view: InboxView = { invites: [], joining: null };
  private stored: Stored | undefined;
  private listeners = new Set<() => void>();
  private endpoint: string | null = null;
  private told = "";   // box and endpoint last put together
  private chain: Promise<unknown>;

  constructor(private readonly o: InboxOptions) {
    this.chain = o.store.load().then((s) => {
      this.stored = s;
      this.view = { invites: [], joining: s?.joining?.key ?? null };
    }, () => {});
  }

  subscribe(f: () => void) {
    this.listeners.add(f);
    return () => void this.listeners.delete(f);
  }

  private set(view: InboxView) {
    const same = JSON.stringify(view) === JSON.stringify(this.view);
    this.view = view;
    if (!same) for (const f of this.listeners) f();
  }

  /** One thing at a time: the store and the view are read and written whole. */
  private queue<R>(f: () => Promise<R>): Promise<R> {
    const next = this.chain.then(f, f);
    this.chain = next.catch(() => {});
    return next;
  }

  private now() {
    return this.o.now?.() ?? Date.now();
  }

  /** What the service worker wrote meanwhile ("No thanks" on a notification, an invite it rang for). */
  private async reload() {
    if (!this.stored) return;
    this.stored = merged(this.stored, await this.o.store.load().catch(() => undefined));
  }

  private async keep(patch: Partial<Stored>) {
    if (!this.stored) return;
    const theirs = await this.o.store.load().catch(() => undefined);
    this.stored = merged({ ...this.stored, ...patch }, theirs);
    await this.o.store.save(this.stored).catch(() => {});
  }

  /** What the PC says now; `on` false forgets everything. */
  update(social: Social) {
    return this.queue(async () => {
      await this.reload();
      const mail = await toMail(social, this.o.url);
      if (!mail) return this.drop();
      const had = this.stored?.mail.box === mail.box ? this.stored : undefined;
      this.stored = { mail, done: had?.done ?? [], told: had?.told ?? [], joining: had?.joining ?? null };
      await this.o.store.save(this.stored).catch(() => {});
      await this.pushNow();
      await this.read();
    });
  }

  /** Another PC, or none. */
  clear() {
    return this.queue(() => this.drop());
  }

  private async drop() {
    this.stored = undefined;
    this.told = "";
    await this.o.store.save(undefined).catch(() => {});
    this.set({ invites: [], joining: null });
  }

  /** Where "a friend wants to play" goes. */
  setPush(endpoint: string | null) {
    this.endpoint = endpoint;
    return this.queue(() => this.pushNow());
  }

  private async pushNow() {
    const mail = this.stored?.mail;
    const now = mail && this.endpoint ? `${mail.box} ${this.endpoint}` : "";
    if (!mail || !now || now === this.told) return;
    if (await putPush(mail, this.endpoint, this.o.fetch)) this.told = now;
  }

  refresh() {
    return this.queue(async () => {
      await this.pushNow();
      await this.read();
    });
  }

  private async read() {
    await this.reload();
    const s = this.stored;
    if (!s) return;
    if (s.joining && this.now() >= s.joining.until) await this.keep({ joining: null });
    const box = s.mail.friends.length ? await fetchBox(s.mail, this.o.fetch) : { now: 0, items: [] };
    if (!box) return this.set({ ...this.view, joining: this.stored?.joining?.key ?? null });
    const live = (await liveInvites(s.mail, box)).filter((i) => !this.stored!.done.includes(inviteKey(i)));
    // Seen here: the service worker need not ring for these.
    const unseen = live.map(inviteKey).filter((k) => !this.stored!.told.includes(k));
    if (unseen.length) await this.keep({ told: [...this.stored!.told, ...unseen].slice(-50) });
    const joining = this.stored!.joining;
    if (joining && !live.some((i) => inviteKey(i) === joining.key)) await this.keep({ joining: null });   // cancelled or run out
    this.set({ invites: live, joining: this.stored!.joining?.key ?? null });
  }

  /** Join was tapped. Returns the mailbox item the PC is to accept. */
  join(key: string) {
    return this.queue(async () => {
      const i = this.view.invites.find((x) => inviteKey(x) === key);
      if (!i) return null;
      await this.keep({ joining: { key, item: i.item, until: this.now() + i.msLeft } });
      this.set({ ...this.view, joining: key });
      return i.item;
    });
  }

  /** The mailbox item still waiting for the PC (after the app was closed in between), or null. */
  pending() {
    return this.queue(async () => {
      const j = this.stored?.joining;
      return j && this.now() < j.until ? j.item : null;
    });
  }

  private async reply(key: string, r: "declined" | "pc_off") {
    const i = this.view.invites.find((x) => inviteKey(x) === key);
    const friend = this.stored?.mail.friends.find((f) => f.id === i?.friend);
    if (i && friend) await postReply(this.stored!.mail, friend, i.inv, r, this.o.fetch);
  }

  decline(key: string) {
    return this.queue(async () => {
      await this.reply(key, "declined");
      await this.finish(key);
    });
  }

  /** The PC cannot be reached to join: the one who asked is told, and the invite stays. */
  pcOff(key: string) {
    return this.queue(() => this.reply(key, "pc_off"));
  }

  /** The PC has answered Join, one way or the other: this invite is finished with. */
  settled() {
    return this.queue(async () => {
      const j = this.stored?.joining;
      if (j) await this.finish(j.key);
    });
  }

  /** The PC refused Join for now (busy, the game not up...): the invite stays, to be joined again. */
  released() {
    return this.queue(async () => {
      if (!this.stored?.joining) return;
      await this.keep({ joining: null });
      this.set({ ...this.view, joining: null });
    });
  }

  private async finish(key: string) {
    if (!this.stored) return;
    await this.keep({ done: [...this.stored.done, key].slice(-50), joining: this.stored.joining?.key === key ? null : this.stored.joining });
    this.set({ invites: this.view.invites.filter((i) => inviteKey(i) !== key), joining: this.stored.joining?.key ?? null });
  }
}
