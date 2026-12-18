// A link to a lobby (protocol section 11): the yes to one waits for the phone's own PC, 10 minutes by this phone's clock.
import type { Session } from "./session";

const KEY = "melange.lobby-link";
export const LOBBY_WAIT_MS = 10 * 60_000;

export const keepLobby = (lobby: string): void => {
  try { localStorage.setItem(KEY, JSON.stringify({ lobby, at: Date.now() })); } catch { /* it is asked for again by the next tap on the link */ }
};
export const dropLobby = (): void => { try { localStorage.removeItem(KEY); } catch { /* it runs out by itself */ } };
export const keptLobby = (): string | null => {
  try {
    const v = JSON.parse(localStorage.getItem(KEY) ?? "null") as { lobby?: unknown; at?: unknown } | null;
    if (!v) return null;
    const age = typeof v.at === "number" ? Date.now() - v.at : NaN;
    if (typeof v.lobby === "string" && /^[0-9]{1,20}$/.test(v.lobby) && age >= 0 && age < LOBBY_WAIT_MS) return v.lobby;
    dropLobby();
  } catch { /* none, then */ }
  return null;
};
/** The link itself, from the page it was opened on: for "Copy invite". */
export const lobbyHref = (lobby: string, page: string = location.origin + location.pathname): string => `${page}#p=4&l=${lobby}`;

/** Sends a kept yes to the phone's own PC as soon as it is there and can join by a link. Answered, it is done with. */
export function followLobby(session: Session): () => void {
  if (keptLobby() === null) return () => {};   // (a yes always loads the page again)
  let sent = false;
  const look = () => {
    const { link, lobby, asks } = session.view;
    const ask = asks.filter((c) => c.message.type === "lobby.join").at(-1);
    if (ask && ask.ok !== null) {
      off();
      return dropLobby();
    }
    if (ask || sent || link !== "ready" || !lobby?.links) return;
    const kept = keptLobby();
    if (kept === null) off();
    else sent = session.lobbyJoin(kept);
  };
  const off = session.subscribe(look);
  look();
  return off;
}
