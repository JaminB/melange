// The service worker's half of invites (protocol section 11): a push carries nothing, so the worker reads the mailbox
// itself and opens what is there with the keys the app stored. Built to invite-sw.js, which sw.js imports.
import { inviteKey, type Stored } from "./app/inbox";
import { fetchBox, type Invite, liveInvites, postReply } from "./app/invite";
import { idbValue } from "./app/kv";

const store = idbValue<Stored>("social");

interface Notice { title: string; body: string; key: string }

/** What this push is about, or null when it is not an invite. */
async function notice(): Promise<Notice | null> {
  const s = await store.load();
  if (!s?.mail.friends.length) return null;
  const box = await fetchBox(s.mail);
  if (!box) return null;
  const live = await liveInvites(s.mail, box);
  const fresh = live.filter((i: Invite) => !s.done.includes(inviteKey(i)) && !s.told.includes(inviteKey(i))).at(-1);
  if (fresh) {
    await store.save({ ...s, told: [...s.told, inviteKey(fresh)].slice(-50) });
    return { title: `${fresh.name} wants to play`, body: "Tap to answer. The invite lasts a few minutes.", key: inviteKey(fresh) };
  }
  // Something of a friend's arrived just now and nothing is open: the invite was taken back.
  const just = box.items.some((i) => box.now - i.at < 60_000 && s.mail.friends.some((f) => f.hash === i.from));
  return just && !live.length ? { title: "That invite is over", body: "Your friend took it back.", key: "" } : null;
}

async function decline(key: string): Promise<void> {
  const s = await store.load();
  if (!s) return;
  const box = await fetchBox(s.mail);
  const i = box && (await liveInvites(s.mail, box)).find((x) => inviteKey(x) === key);
  const friend = i && s.mail.friends.find((f) => f.id === i.friend);
  if (i && friend) await postReply(s.mail, friend, i.inv, "declined");
  await store.save({ ...s, done: [...s.done, key].slice(-50) });
}

Object.assign(globalThis, { melangeInvite: { notice, decline } });
