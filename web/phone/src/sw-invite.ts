// The service worker's half of invites (protocol section 11): a push carries nothing, so the worker reads the mailbox
// itself and opens what is there with the keys the app stored. Built to invite-sw.js, which sw.js imports.
import { inviteKey, merged, type Stored } from "./app/inbox";
import { cancelledLately, fetchBox, type Invite, liveInvites, postReply } from "./app/invite";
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
    await save({ ...s, told: [...s.told, inviteKey(fresh)].slice(-50) });
    return { title: `${fresh.name} wants to play`, body: "Tap to answer. The invite lasts a few minutes.", key: inviteKey(fresh) };
  }
  // A friend took an invite back just now and nothing is open. Anything else (a friend's answer to an invite of this
  // phone's own, say) is not news, and the push was about something else: the turn.
  return !live.length && (await cancelledLately(s.mail, box)) ? { title: "That invite is over", body: "Your friend took it back.", key: "" } : null;
}

async function decline(key: string): Promise<void> {
  const s = await store.load();
  if (!s) return;
  const box = await fetchBox(s.mail);
  const i = box && (await liveInvites(s.mail, box)).find((x) => inviteKey(x) === key);
  const friend = i && s.mail.friends.find((f) => f.id === i.friend);
  if (i && friend) await postReply(s.mail, friend, i.inv, "declined");
  await save({ ...s, done: [...s.done, key].slice(-50) });
}

/** Written over what is stored now, not over what was read before the network calls: the app may have written meanwhile
 *  (its Join, say), and a pairing it dropped is not brought back. */
async function save(mine: Stored): Promise<void> {
  const now = await store.load();
  if (!now || now.mail.box !== mine.mail.box) return;
  await store.save(merged({ ...now, done: mine.done, told: mine.told }, now));
}

Object.assign(globalThis, { melangeInvite: { notice, decline } });
