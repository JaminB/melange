// The clubhouse: home whenever there is no match to play from this phone. Hi, the PC in plain words, the same again in one
// tap, and the question "who has the game?" as two doors, then tiles. Every state here has something that can be done; no streaks, dailies or reminders.
import { useEffect, useRef, useState } from "preact/hooks";
import type { View } from "../app/session";
import type { Session } from "../app/session";
import { FRIENDS_EVENT, openReport, openShelf } from "../juice/bus";
import { type Kind, Picture } from "../juice/Art";
import { latestReport } from "../juice/report";
import { loadShelf } from "../juice/trophies";
import { Friends, Lobby } from "./Friends";
import { HowTo, seenHowTo } from "./Onboarding";
import { Icon } from "./Icon";
import { canRepeat, SameAgain } from "./LocalMatch";
import { keptAs } from "../app/keep";
import { lastParty, playersOf, seatWords } from "../app/localPicks";
import type { Person } from "../app/messages";
import { cardWords } from "../app/deal";
import { HOME, PARTY_MORE, WAY } from "../app/text";
import { partyWanted } from "../app/visit";
import { type Mark, markParty, Party, partyMark } from "./Party";
import { KnockCards, SeatNote, useDoor } from "./Players";
import { GameControl } from "./Power";
import { WarmUp } from "./WarmUp";
import { Head, StartCard, type Way } from "./Ways";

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

/** One of the two ways to play, as a card that is a button all over. `off`: why it cannot be. */
function Door({ way, facts, off, busy, note, onOpen }: { way: Way; facts: string[]; off?: string; busy?: string; note?: string; onOpen(): void }) {
  const { kick, text } = HOME[way];
  return (
    <section class={`card way-card door-card${off ? " off" : ""}`} data-door={way}>
      <Head way={way} kick={kick} />
      <div class="way-in">
        <p>{off || text}</p>
        {note && <p class="big-note" role="alert" data-door-note>{note}</p>}
        {!off && <ul class={`way-facts ${way}`}>{(busy ? [busy] : facts).map((f) => <li key={f}>{f}</li>)}</ul>}
      </div>
      {!off && <button class="door-tap" data-action={`open-${way}`} disabled={!!busy} aria-label={`${WAY[way]}. ${kick}.`} onClick={onOpen} />}
    </section>
  );
}

/** What the PC has not said by then it does not know: until then nothing is called too old. */
const SETTLE_MS = 1500;

export function Home({ session, view }: { session: Session; view: View }) {
  const { game, status, social, lobby, local, seats } = view;
  const [friends, setFriendsOpen] = useState(wasOpen);
  const [howto, setHowto] = useState(() => !seenHowTo());
  const [settings, setSettings] = useState(false);
  const [mark, setMark] = useState<Mark>(partyMark);
  const [settled, setSettled] = useState(false);
  const knocks = useDoor(view);
  const loading = useRef(false);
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
  useEffect(() => {
    const t = setTimeout(() => setSettled(true), SETTLE_MS);
    return () => clearTimeout(t);
  }, []);
  const state = lobby?.state ?? "none", none = state === "none";
  const go = (to: "open" | "left") => { markParty(to); setMark(to); scrollTo(0, 0); };
  // Asked for from elsewhere: this phone's own party link, or a lobby that was closed for it.
  useEffect(() => { if (none && partyWanted()) go("open"); }, [none]);
  // People are in who were not in the last match: they are waiting for one, so this is where the host wants to be.
  const list = seats?.list ?? [];
  const waiting = list.some((s) => s.online && !lastParty().some((p) => p.seat === s.seat));
  const party = none && (mark === "open" || (mark === null && waiting));

  const team = knownTeam();
  const pc = pcWords(view);
  const needsHero = !!game && game.state !== "running";
  const note = status?.message || game?.note;
  // What to do next, when the game is up (or the PC cannot start it): the PC's own words come first.
  const hint = needsHero ? "" : status?.game === "closed" ? "Start the game on your PC."
    : local ? "" : status?.game === "menu" || (status?.game === "match" && !status.controller) ? "Start a match with a team that plays from this phone." : "";
  const last = loadShelf((() => { try { return localStorage; } catch { return undefined; } })()).last;

  // "Here we go!" from the PC's yes until the match itself is there, which a moment's difference between the two must not break.
  const starting = none && (local?.state === "starting" || (loading.current && local?.state === "match" && !local.online));
  useEffect(() => {
    loading.current = starting;
    if (starting) scrollTo(0, 0);
  }, [starting]);
  if (starting) {
    const m = view.localAsk?.message.type === "local.start" && view.localAsk.ok ? view.localAsk.message as unknown as { map: string; mode: string; worms: number; opponents: number; skill: number; guests?: number[] } : null;
    const who = m ? m.guests ?? [] : playersOf(seats).map((s) => s.seat);
    const people: Person[] = [{ label: "", host: true, you: true, online: true, ready: true, plays: true, wish: -1 },
      ...list.map((s) => ({ label: seatWords(s, list), host: false, you: false, online: s.online, ready: s.ready, plays: who.includes(s.seat), wish: -1 }))];
    return (
      <>
        {note && <p class="card big-note" role="alert">{note}</p>}
        <StartCard people={people} match={m && cardWords(m, view.localOptions)} />
      </>
    );
  }
  const trouble = pc.tone === "bad" || !!note;
  const hero = (
    <section class="card clubhouse center" data-screen="status" data-game={game?.state} data-friends-open={friends ? "yes" : "no"}>
      {(pc.tone !== "good" || !none) && <Picture size={none ? 84 : 60} kind={pc.art} />}
      <h1>{team ? `Hi, ${team}!` : "Hi there!"}</h1>
      <p class={`pc-line ${pc.tone}`} data-pc={pc.tone}><i class="light" aria-hidden="true" />{pc.title}</p>
      {note ? <p class="note-line" role="alert">{note}</p> : hint && <p class="note-line" data-hint="pc">{hint}</p>}
      {needsHero && !(local && game.state === "closed") && <GameControl session={session} view={view} second={!!local && game.state !== "unresponsive"} />}
    </section>
  );
  if (party && (local || !settled)) {
    return (
      <>
        {trouble && hero}
        {local ? <Party session={session} view={view} close={() => go("left")} /> : <section class="card center"><div class="spinner" aria-hidden="true" /></section>}
      </>
    );
  }
  const again = none && canRepeat(view);
  const lobbies = !!social && (!lobby || lobby.available);
  const host = view.asks.filter((c) => c.message.type === "lobby.host").at(-1);
  const inParty = list.length > 0 || !!seats?.party?.link;
  const max = (seats?.max ?? 3) + 1;
  return (
    <>
      <KnockCards session={session} view={view} knocks={knocks} onIn={() => { if (none) go("open"); }} />
      <SeatNote view={view} />
      {hero}
      {(!none || lobby?.note) && <Lobby session={session} view={view} />}
      {again && <SameAgain session={session} view={view} />}
      {again && <p class="way-sep or-new">{HOME.orNew}</p>}
      {none && local?.state === "ending" && <section class="card center" data-card="ending"><div class="spinner" aria-hidden="true" /><p>Ending the match…</p></section>}
      {none && local && local.state !== "ending" && <Door way="party" facts={!seats?.can ? HOME.party.alone : inParty ? [PARTY_MORE.openNow(list.length + 1, max)] : HOME.party.facts} onOpen={() => go("open")} />}
      {none && (lobbies || settled) && (
        <Door way="net" facts={HOME.net.facts} off={lobbies ? "" : HOME.net.old} busy={host?.ok === null ? PARTY_MORE.askingNet : ""} note={host?.ok === false ? host.text : ""} onOpen={() => session.host()} />
      )}
      {none && (
        <div class="tiles">
          {social && <button class="tile" data-action="open-friends" aria-expanded={friends} onClick={toggleFriends}><Icon name="mail" />Friends{social.friends.length ? <small> ({social.friends.length})</small> : null}</button>}
          {view.link === "ready" && <button class="tile" data-action="warm-up" onClick={() => session.warmUp()}><Icon name="pawn" />Warm up</button>}
          {latestReport() && <button class="tile" data-action="open-report" onClick={openReport}><Icon name="cup" />Last match report</button>}
          <button class="tile" data-action="open-shelf" onClick={openShelf}><Icon name="cup" />Trophy shelf</button>
          <button class="tile" data-action="how" onClick={() => setHowto(true)}><Icon name="help" />How a turn works</button>
        </div>
      )}
      {view.warm && none && <WarmUp session={session} view={view} />}
      {howto && none && <HowTo close={() => setHowto(false)} />}
      {friends && none && <Friends session={session} view={view} />}
      {last && last.turns > 0 && <p class="last-match">Last match: {last.turns} {last.turns === 1 ? "turn" : "turns"}, {last.damage} damage{last.kills ? `, ${last.kills} sent home` : ""}.</p>}
      {(game?.state === "running" || (game?.state === "closed" && local)) && <GameControl session={session} view={view} quiet />}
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
