// The clubhouse: home whenever there is no match to play from this phone. Hi, the PC in plain words, one action that
// fits the moment, then tiles. Every state here has something that can be done; no streaks, dailies or reminders.
import { useEffect, useState } from "preact/hooks";
import type { View } from "../app/session";
import type { Session } from "../app/session";
import { FRIENDS_EVENT, openReport, openShelf } from "../juice/bus";
import { type Kind, Picture } from "../juice/Art";
import { latestReport } from "../juice/report";
import { loadShelf } from "../juice/trophies";
import { Friends, Lobby } from "./Friends";
import { HowTo, seenHowTo } from "./Onboarding";
import { Icon } from "./Icon";
import { LocalMatch } from "./LocalMatch";
import { keptAs } from "../app/keep";
import { Players } from "./Players";
import { GameControl } from "./Power";
import { WarmUp } from "./WarmUp";

const TEAM = "melange.team";
/** The player's team name, remembered from the last match that named it. */
export function rememberTeam(view: View) {
  const t = view.world?.teams.find((x) => x.yours);
  if (!t) return;
  try { const key = keptAs(TEAM); if (localStorage.getItem(key) !== t.name) localStorage.setItem(key, t.name); } catch { /* not this time */ }
}
const knownTeam = () => { try { return localStorage.getItem(TEAM); } catch { return null; } };
const OPEN = "melange.friends-open";
const wasOpen = () => { try { return sessionStorage.getItem(OPEN) === "1"; } catch { return false; } };

/** The PC and the game in plain words: a title, a tone for the light, and a picture. */
export function pcWords(view: View): { title: string; tone: "good" | "wait" | "bad"; art: Kind } {
  const { game, status } = view;
  const demo = /\bdemo\b/i.test(game?.note ?? "");
  const where = status?.game;
  const menu = where === "lobby" ? "The game is in a lobby." : where === "match" && !status?.controller ? "No phone team in this match." : "The game is at its menu.";
  if (!game) {
    if (!status) return { title: "Getting the game…", tone: "wait", art: "fuse" };
    return where === "closed" ? { title: "The game is closed.", tone: "wait", art: "dud" } : { title: menu, tone: "good", art: "crate" };
  }
  switch (game.state) {
    case "closed": return { title: "Your PC is on. The game is closed.", tone: "good", art: "dud" };
    case "starting": return { title: "Starting the game…", tone: "wait", art: "fuse" };
    case "unresponsive": return { title: "The game is not responding.", tone: "bad", art: "smoke" };
    case "crashed": return { title: "The game crashed.", tone: "bad", art: "smoke" };
    default:
      // Running by the PC's account while the helper has not reached it yet.
      if (!status || where === "closed") return { title: "The game is running.", tone: "good", art: "crate" };
      return { title: demo ? "The game is playing its demo." : menu, tone: "good", art: demo ? "dud" : "crate" };
  }
}

export function Home({ session, view }: { session: Session; view: View }) {
  const { game, status, social, lobby } = view;
  const [friends, setFriendsOpen] = useState(wasOpen);
  const [howto, setHowto] = useState(() => !seenHowTo());
  const [settings, setSettings] = useState(false);
  const [, redraw] = useState(0);
  const toggleFriends = () => {
    const next = !friends;
    setFriendsOpen(next);
    try { sessionStorage.setItem(OPEN, next ? "1" : "0"); } catch { /* this screen only */ }
  };
  // "Again?" on a report card opened over the clubhouse: the list opens here and now (a clubhouse not yet shown reads OPEN).
  useEffect(() => {
    const open = () => setFriendsOpen(true);
    addEventListener(FRIENDS_EVENT, open);
    return () => removeEventListener(FRIENDS_EVENT, open);
  }, []);
  const team = knownTeam();
  const pc = pcWords(view);
  const needsHero = !!game && game.state !== "running";
  const note = status?.message || game?.note;
  // What to do next, when the game is up (or the PC cannot start it): the PC's own words come first.
  const hint = needsHero ? "" : status?.game === "closed" ? "Start the game on your PC."
    : view.local ? "" : status?.game === "menu" || (status?.game === "match" && !status.controller) ? "Start a match with a team that plays from this phone." : "";
  const state = lobby?.state ?? "none";
  const lobbies = !!social && (!lobby || lobby.available);
  const last = loadShelf((() => { try { return localStorage; } catch { return undefined; } })()).last;
  return (
    <>
      <section class="card clubhouse center" data-screen="status" data-game={game?.state} data-friends-open={friends ? "yes" : "no"}>
        <Picture size={state !== "none" ? 60 : 96} kind={pc.art} />
        <h1>{team ? `Hi, ${team}!` : "Hi there!"}</h1>
        <p class={`pc-line ${pc.tone}`} data-pc={pc.tone}><i class="light" aria-hidden="true" />{pc.title}</p>
        {note ? <p class="note-line" role="alert">{note}</p> : hint && <p class="note-line" data-hint="pc">{hint}</p>}
        {needsHero && <GameControl session={session} view={view} second={!!view.local && game.state !== "unresponsive"} />}
      </section>
      {(state !== "none" || lobby?.note) && <Lobby session={session} view={view} />}
      {state === "none" && <Players session={session} view={view} changed={() => redraw((n) => n + 1)} />}
      {state === "none" && <LocalMatch session={session} view={view} />}
      {state === "none" && (
        <div class="tiles">
          {lobbies && <button class={view.local ? "tile" : "tile hero-tile"} data-action="host" onClick={() => session.host()}><Icon name="tent" />{view.local ? "Host a game for friends" : "Host a game"}</button>}
          {social && <button class="tile" data-action="open-friends" aria-expanded={friends} onClick={toggleFriends}><Icon name="mail" />Friends{social.friends.length ? <small> ({social.friends.length})</small> : null}</button>}
          {view.link === "ready" && <button class="tile" data-action="warm-up" onClick={() => session.warmUp()}><Icon name="pawn" />Warm up</button>}
          {latestReport() && <button class="tile" data-action="open-report" onClick={openReport}><Icon name="cup" />Last match report</button>}
          <button class="tile" data-action="open-shelf" onClick={openShelf}><Icon name="cup" />Trophy shelf</button>
          <button class="tile" data-action="how" onClick={() => setHowto(true)}><Icon name="help" />How a turn works</button>
        </div>
      )}
      {view.warm && state === "none" && <WarmUp session={session} view={view} />}
      {howto && state === "none" && <HowTo close={() => setHowto(false)} />}
      {friends && state === "none" && <Friends session={session} view={view} />}
      {last && last.turns > 0 && <p class="last-match">Last match: {last.turns} {last.turns === 1 ? "turn" : "turns"}, {last.damage} damage{last.kills ? `, ${last.kills} sent home` : ""}.</p>}
      {game?.state === "running" && <GameControl session={session} view={view} quiet />}
      <footer class="settings">
        <button class="quiet" data-action="settings" aria-expanded={settings} onClick={() => setSettings(!settings)}><Icon name="gear" size={18} /> Settings</button>
        {settings && (
          <div class="card settings-card">
            <button data-action="other-pc" onClick={() => dispatchEvent(new Event("melange-rescan"))}>Connect to a different PC</button>
          </div>
        )}
      </footer>
    </>
  );
}
