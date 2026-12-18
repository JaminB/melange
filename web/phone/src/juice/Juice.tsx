// The celebration layer. It sits beside the app in its own element, watches the session and never writes to it.
// Everything goes through one queue (director.ts): short lines on the announcer's sign in the header, and a full-screen
// moment (the level reveal, a win) only once the player has nothing left to tap. Nothing here takes a touch, so nothing
// can delay or block an order or a move; the trophy shelf is the one real screen, opened by the player.
import { render } from "preact";
import { useEffect, useRef, useState } from "preact/hooks";
import { clampLevel, cpuName, levelMeaning, LEVELS, levelName } from "../app/text";
import { gradedFor } from "../app/plan";
import { same } from "../app/messages";
import type { Session, View } from "../app/session";
import type { Inbox } from "../app/inbox";
import { setAward } from "./bus";
import { Director, LINE_HOLD_MS } from "./director";
import { type Happening, Tracker } from "./events";
import { calm, confetti, explode, shake } from "./fx";
import { awardFor, type Category, comboName, say, streakName } from "./lines";
import { Burst, Megaphone, Picture, type Tone } from "./Art";
import { Icon } from "../ui/Icon";
import { armName } from "../app/arsenal";
import { WeaponIcon } from "../ui/WeaponIcon";
import { buzz, isMuted, play, riser, setMuted, unlock } from "./sound";
import { CALL_NAMES, callIt, OUTCOME_WORDS } from "../app/callit";
import { latestReport, ReportBuilder, setReport } from "./report";
import { ReportCard } from "../ui/Report";
import { AWARD_NAMES, collect, loadShelf, saveShelf, type Shelf, TROPHIES } from "./trophies";

const ICONS: Record<string, string> = {
  star: "★", crown: "♛", brain: "✺", burst: "✸", bomb: "●", flame: "▲", trumpet: "♫", boot: "↺", cup: "♥",
  feather: "≈", daisy: "✿", cloud: "☁",
};
const Medal = ({ icon }: { icon: string }) => <span class={`medal medal-${icon}`} aria-hidden="true">{ICONS[icon] ?? "★"}</span>;

/** Good news, bad news, or neither: it colours the announcer's sign. */
type Mood = "good" | "bad" | "calm";
/** `weapon`: the one the line is about, whose picture it then shows. */
interface Line { type: "line"; kind: string; text: string; mood: Mood; weapon?: string }
interface Reveal { type: "reveal"; level: number; line: string; streak: number; meaning: string[]; weapon: string | null }
interface Win { type: "win"; text: string }
type Payload = Line | Reveal | Win;

/** How long the puck takes to climb to `level`: 1.6 s to 2.2 s. */
export const climbMs = (level: number) => 1600 + (Math.max(1, Math.min(6, level)) - 1) * 120;   // below zero takes as long as level 1
const HELLO = "melange.hello";

const safeStore = () => { try { return localStorage; } catch { return undefined; } };

function start(session: Session, inbox?: Inbox) {
  const tracker = new Tracker();
  const director = new Director<Payload>(() => Date.now());
  let shelf: Shelf = loadShelf(safeStore());
  let fresh: string[] = [];
  const listeners = new Set<() => void>();
  const changed = () => { for (const f of listeners) f(); };

  /** The player is choosing or solving, or has a sheet or a plan open: nothing may cover the screen or move under them. */
  const busy = () => {
    const v = session.view, t = v.turn;
    return (!!t && t.yours && t.phase === "ordering" && gradedFor(v.graded, t.turn) === null) || !!document.querySelector("[data-busy]");
  };
  const connected = () => session.view.link === "ready";

  const line = (kind: string, mood: Mood, text: string, priority = 3, staleMs = 6000, weapon?: string) =>
    director.push({ where: "line", priority, holdMs: LINE_HOLD_MS, staleMs, payload: { type: "line", kind, text, mood, weapon } });
  const fx = (f: () => void) => { if (!busy()) f(); };

  const step = () => { if (director.step({ busy: busy(), connected: connected() })) changed(); };

  // Friends: the fanfare of somebody asking to play, and of somebody turning up.
  const rung = new Set<string>();
  inbox?.subscribe(() => {
    for (const i of inbox.view.invites) {
      if (rung.has(i.item)) continue;
      rung.add(i.item);
      if (i.mute) continue;   // shown, never notified
      play("horn"); buzz([80, 60, 80, 60, 200]);
      line("invite", "good", `${i.name} wants to play!`, 5);
    }
  });
  let members: string[] | null = null;
  session.subscribe(() => {
    const now = session.view.lobby?.members.map((m) => m.name) ?? null;
    const before = members;
    members = now;
    if (!before || !now) return;
    const came = now.filter((n) => !before.includes(n));
    if (!came.length || !before.length) return;
    play("boing"); buzz(60);
    line("friend", "good", `${came[0]} hopped in!`, 5);
  });
  // The first time this phone reaches a PC: the product's first "it works!".
  let greeted = !!safeStore()?.getItem(HELLO);
  session.subscribe(() => {
    if (greeted || session.view.link !== "ready") return;
    greeted = true;
    try { safeStore()?.setItem(HELLO, "1"); } catch { /* once per visit, then */ }
    play("yay");
    line("hello", "good", "You're connected!", 8, 10_000);
  });

  /** What the player planned, in words, for the reveal: from the order the PC took. */
  const planned = (v: View) => {
    const o = v.order?.ok ? v.order.message : null;
    if (!o) return null;
    const stops = Array.isArray(o.stops) ? o.stops.length : o.dest ? 1 : 0;
    const id = o.fire === false || o.weapon == null ? null : String(o.weapon);
    const listed = v.options?.weapons.find((w) => same(w.id, id));
    const weapon = listed ? armName(v.arsenal, listed.id, listed.name) : null;
    const target = o.target == null ? null : v.world?.worms.find((w) => same(w.id, o.target as string))?.name ?? null;
    return { stops, weapon, target, weaponId: listed ? id : null };
  };

  const react = (e: Happening) => {
    switch (e.type) {
      case "turnStart":
        play("horn"); buzz([80, 60, 80]);
        line("turn", "good", say("turn"), 7, 4000);
        break;
      case "reveal": {
        const n = clampLevel(e.level);
        const plan = planned(session.view);
        const payload: Reveal = { type: "reveal", level: n, line: say(`level${n}` as Category), streak: e.streak, meaning: levelMeaning(n, plan), weapon: plan?.weaponId ?? null };
        director.push({ where: "stage", priority: 10, holdMs: climbMs(n) + (n === 6 ? 3400 : n === 0 ? 3000 : 2600), staleMs: 60_000, payload });
        break;
      }
      case "damage": {
        const at = onMap(e.worm);
        fx(() => { if (at) explode(at[0], at[1], e.dead ? 1.3 : 0.6 + Math.min(e.amount, 60) / 100); shake(e.dead || e.amount >= 40 ? 1.2 : 0.6); });
        play(e.dead ? "boom" : "splat");
        const words = { name: e.name, n: e.amount };
        if (e.who === "enemy") {
          setTimeout(() => play("yay"), 160);
          buzz(e.dead ? [100, 50, 200] : 60);
          line(e.dead ? "kill" : "hit", "good", say(e.dead ? "kill" : "hit", words), e.dead ? 5 : 4);
          if (e.dead) fx(() => confetti(60));
        } else if (e.who === "self" || e.who === "friend") {
          // Bad news for this player: the trombone and a pale red sign, never confetti.
          setTimeout(() => play("trombone"), 160);
          buzz([200, 100, 200]);
          line(e.who, "bad", say(e.who, words), 4, 12_000);
        } else if (e.who === "mine") {
          setTimeout(() => play("ouch"), 120);
          buzz(e.dead ? [300, 100, 300] : [120, 60, 120]);
          line(e.dead ? "lost" : "ouch", "bad", say(e.dead ? "lost" : "ouch", words), 3, 12_000);
        } else line("other", "calm", say("other", words), 1, 4000);
        break;
      }
      case "heal":
        if (!e.mine) break;
        play("coinless");
        line("heal", "good", say("heal", { name: e.name, n: e.amount }), 2);
        break;
      case "combo":
        play("yay");
        fx(() => confetti(30 * e.count));
        line("combo", "good", `${comboName(e.count)}! ${e.count} worms in one turn.`, 6);
        break;
      case "wipe":
        if (e.won) {
          director.push({ where: "stage", priority: 9, holdMs: 4500, staleMs: 30_000, payload: { type: "win", text: say("won") } });
          buzz([80, 60, 80, 60, 300]);
        } else {
          play("trombone");
          line("wiped", "bad", say("wiped"), 6, 10_000);
        }
        break;
      case "pickup":
        play("coinless"); setTimeout(() => play("yay"), 180); buzz([40, 30, 40, 30, 120]);
        line("pickup", "good", `${say("pickup")} ${e.text}`, 4, 15_000, e.gained || undefined);
        break;
      case "call":
        if (e.right) { play("yay"); buzz([40, 30, 40, 30, 120]); line("call", "good", `Called it! ${CALL_NAMES[e.outcome]}: +${e.points}`, 4, 10_000); }
        else { play("boing"); line("call", "calm", `Not this time: ${OUTCOME_WORDS[e.outcome]}.`, 2, 8000); }
        break;
      case "order":
        // The plan is saved as it changes, so a saved one is not news; a refused one is.
        if (!e.ok) { play("nope"); buzz([60, 40, 60]); line("refused", "bad", say("refused"), 6); }
        break;
      case "summary": {
        const award = awardFor(e);
        setAward(e.turn, award);
        const bad = award.id === "own-goal";
        play(e.dealt && !bad ? "yay" : "boing");
        // Ahead of the trophies: a turn that earns four at once would hold the sign until this is too old to be said.
        line("award", bad ? "bad" : e.dealt ? "good" : "calm", `Turn award: ${award.name}!`, 4, 10_000);
        const streak = streakName(e.hitStreak);
        if (streak) line("streak", "good", `${streak}! ${e.hitStreak} turns running with a hit.`, 2, 10_000);
        break;
      }
    }
  };

  // The report card of a match: built from the same happenings, and opened when a side is wiped out.
  const builder = new ReportBuilder();
  const reported = (r: ReturnType<ReportBuilder["event"]>, open: boolean) => {
    if (!r) return;
    setReport(r);
    // After the win's fanfare, or the loss's trombone: one card, opened by itself and then only when asked for.
    if (open) setTimeout(() => dispatchEvent(new Event("melange-report")), r.result === "won" ? 5200 : 2600);
  };
  const happen = (events: Happening[]) => {
    for (const e of events) {
      reported(builder.event(e), true);
      const got = collect(shelf, e);
      shelf = got.shelf;
      if (e.type !== "order" && e.type !== "heal" && e.type !== "turnStart") saveShelf(safeStore(), shelf);
      react(e);
      for (const t of got.fresh) {
        fresh = [...fresh, t.id];
        line("trophy", "good", `New trophy: ${t.name}!`, 3, 15_000);
      }
    }
    step();
  };

  session.subscribe(() => {
    const now = Date.now();
    // The game leaving a match scores its last calls: they go in before the match's report is closed.
    const calls = callIt.feed(session.view, now);
    const leaving = !!session.view.status && session.view.status.game !== "match";
    if (leaving && calls.length) happen(calls);
    reported(builder.observe(session.view), false);
    happen([...tracker.feed(session.view, now), ...(leaving ? [] : calls)]);
  });
  setInterval(() => happen([...tracker.tick(Date.now()), ...callIt.tick(Date.now())]), 250);

  // Sound may only start from a touch (iOS).
  for (const type of ["pointerdown", "touchend", "keydown"]) addEventListener(type, () => unlock(), { capture: true, passive: true });
  addEventListener("click", (e) => { if ((e.target as Element).closest?.("button, .map > svg")) play("pop"); }, { capture: true });
  document.addEventListener("visibilitychange", () => { if (document.visibilityState === "visible") unlock(); });

  return {
    director,
    shelf: () => shelf,
    fresh: () => fresh,
    seen: () => { fresh = []; changed(); },
    view: () => session.view,
    session,
    busy,
    subscribe(f: () => void) {
      listeners.add(f);
      const off = session.subscribe(f);
      return () => { listeners.delete(f); off(); };
    },
  };
}

type Model = ReturnType<typeof start>;

/** Where a worm is on the map, if the map is on screen. */
function onMap(worm: unknown): [number, number] | null {
  const body = document.querySelector(`[data-worm="${CSS.escape(String(worm))}"] .body`)?.getBoundingClientRect();
  if (!body?.width) return null;
  const x = body.x + body.width / 2, y = body.y + body.height / 2;
  return y > 0 && y < innerHeight ? [x, y] : null;
}

/** What the reveal's burst says for each level, and how hot it burns. */
const POW: [string, Tone][] = [["OOPS!\nKA-BOOM!", "hot"], ["FIZZLE", "cool"], ["PLINK!", "cool"], ["THUD!", "warm"], ["BANG!", "warm"], ["KA-\nBOOM!", "hot"], ["MEGA\nBOOM!", "hot"]];

/** The small picture at the start of the announcer's sign. */
function SignIcon({ kind }: { kind: string }) {
  if (kind === "trophy" || kind === "award" || kind === "streak") return <Icon name="cup" size={26} />;
  if (kind === "pickup") return <Picture kind="crate" size={30} />;
  return <Megaphone size={30} />;
}

function Layer({ model }: { model: Model }) {
  const [, redraw] = useState(0);
  const [muted, setMute] = useState(isMuted());
  const [shelfOpen, setShelf] = useState(false);
  const [reportOpen, setReportOpen] = useState(false);
  useEffect(() => {
    redraw((n) => n + 1);
    return model.subscribe(() => redraw((n) => n + 1));
  }, [model]);
  useEffect(() => {
    const open = () => { setShelf(true); model.seen(); };
    addEventListener("melange-shelf", open);
    return () => removeEventListener("melange-shelf", open);
  }, [model]);
  useEffect(() => {
    const open = () => { if (latestReport()) setReportOpen(true); };
    addEventListener("melange-report", open);
    return () => removeEventListener("melange-report", open);
  }, []);
  const view = model.view();
  const { line, stage } = model.director;
  // Nothing of ours stands in the way once the player's turn begins.
  const turn = view.turn?.yours && view.turn.phase === "ordering" ? view.turn.turn : "";
  useEffect(() => { if (turn) { setShelf(false); setReportOpen(false); } }, [turn]);
  const said = line?.cue.payload.type === "line" ? line.cue.payload : null;
  const fresh = model.fresh();

  return (
    <>
      <div class="dock">
        <button class="dock-shelf" data-action="trophies" aria-label={fresh.length ? "Trophy shelf: something new" : "Trophy shelf"}
          onClick={() => { setShelf(!shelfOpen); model.seen(); }}>
          <Icon name="cup" size={30} />
          {fresh.length > 0 && <i class="new-dot" data-new={fresh.length} aria-hidden="true" />}
        </button>
        {/* The announcer: a sign with a megaphone, no character. */}
        <p class={`bubble sign${said ? ` ${said.mood}` : " empty"}`} role="status" aria-live="polite">
          {said && <i key={`i${line!.n}`} class="sign-icon" aria-hidden="true">{said.weapon ? <WeaponIcon view={view} id={said.weapon} size={30} /> : <SignIcon kind={said.kind} />}</i>}
          {said && <span key={line!.n} data-juice="line" data-kind={said.kind}>{said.text}</span>}
        </p>
        <button class="dock-mute" data-action="mute" aria-pressed={muted} aria-label={muted ? "Sound is off" : "Sound is on"}
          onClick={() => { unlock(); setMuted(!muted); setMute(!muted); if (muted) play("boing"); }}>
          <svg viewBox="0 0 24 24" width="22" height="22" aria-hidden="true">
            <path d="M4 9h4l6-5v16l-6-5H4z" fill="currentColor" />
            <path d={muted ? "M17 9l5 6M22 9l-5 6" : "M17 8q3 4 0 8M20 5q5 7 0 14"} fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" />
          </svg>
        </button>
      </div>

      {stage?.cue.payload.type === "reveal" && <HighStriker key={stage.n} view={view} reveal={stage.cue.payload} done={() => { model.director.endStage(); redraw((n) => n + 1); }} />}
      {stage?.cue.payload.type === "win" && <WinCard key={stage.n} text={stage.cue.payload.text} />}

      {reportOpen && latestReport() && <ReportCard session={model.session} view={view} report={latestReport()!} close={() => setReportOpen(false)} />}
      {shelfOpen && <TrophyShelf shelf={model.shelf()} fresh={fresh} visit={model.session.asGuest} close={() => setShelf(false)} />}
    </>
  );
}

/** Over the video the level is a short strip at the top, gone on one tap: the worm is already moving. */
export const STRIP_MS = 2500;

/**
 * The reveal as a village-fete high-striker: the puck flies up six rungs and stops at the level; at the top, the bell.
 * Beside it a shell's fuse burns while the puck climbs, then goes off as a burst that says how well it went.
 */
function HighStriker({ view, reveal, done }: { view: View; reveal: Reveal; done(): void }) {
  const n = reveal.level;
  // The screen already leads with the video: nothing may cover it, so no climb, no dimming and nothing flying about.
  const [strip] = useState(() => !!document.querySelector(".between[data-video]"));
  const still = strip || calm();
  const [landed, setLanded] = useState(still);
  const fired = useRef(false);
  const land = () => {
    if (fired.current) return;
    fired.current = true;
    setLanded(true);
    if (n === 0) {   // below zero: the shell goes off at the worm's own feet, and the trombone has the last word
      play("boom"); setTimeout(() => play("trombone"), 350); buzz([300, 80, 200, 80, 300]);
      if (!strip) { shake(1.4); explode(innerWidth / 2, innerHeight * 0.55, 1.3); }
    } else if (n === 1) { play("trombone"); buzz([200, 80, 300]); }
    else if (n === 6) {
      play("ding"); setTimeout(() => play("fanfare"), 250); buzz([60, 40, 60, 40, 60, 40, 400]);
      if (strip) return;
      confetti(140); shake(1.2);
      setTimeout(() => confetti(100), 500);
      for (const [i, x] of [0.15, 0.85, 0.5].entries()) setTimeout(() => explode(innerWidth * x, innerHeight * 0.18, 1.2), i * 280);
    } else { play(n >= 4 ? "yay" : "boing"); buzz(n >= 4 ? [40, 40, 120] : 40); }
  };
  useEffect(() => {
    if (still) land();
    else riser(n, climbMs(n) / 1000 / Math.max(1, n));
    const t = still ? undefined : setTimeout(land, climbMs(n));
    // A tap skips the climb, and once landed sends the reveal away.
    const tap = () => { if (fired.current) done(); else land(); };
    const gone = strip ? setTimeout(done, STRIP_MS) : undefined;
    addEventListener("pointerdown", tap, { capture: true, passive: true });
    return () => { clearTimeout(t); clearTimeout(gone); removeEventListener("pointerdown", tap, { capture: true }); };
  }, []);
  const [pow, tone] = POW[n]!;
  if (strip) return (
    <div class={`reveal strip reveal-${n}`} data-juice="reveal" data-level={n} data-strip aria-live="assertive">
      <div class="reveal-card">
        <h1 class="reveal-title">{n === 0 ? "" : `Level ${n}! `}{levelName(n)}{n === 0 ? "!" : ""} <small class="cpu">{cpuName(n)}</small></h1>
        <p class="quote">“{reveal.line}”</p>
      </div>
    </div>
  );
  return (
    <div class={`reveal reveal-${landed ? n : "building"}`} data-juice="reveal" data-level={landed ? n : undefined} aria-live="assertive">
      {landed && n === 6 && <div class="rays" aria-hidden="true" />}
      <div class="reveal-card">
        <h1 class="reveal-title">{landed ? (n === 0 ? "Below zero!" : `Level ${n}!`) : "And the level is…"}</h1>
        <div class="striker">
          <ol class="rungs" aria-hidden="true">
            {[6, 5, 4, 3, 2, 1].map((i) => <li key={i} class={landed && i === n ? "hit" : ""}>{LEVELS[i - 1]}</li>)}
            {n === 0 && <li class={landed ? "hit" : ""}>{levelName(0)}</li>}
          </ol>
          <div class="tower" aria-hidden="true">
            <span class={`bell${landed && n === 6 ? " rung" : ""}`} />
            <span class="track">{[6, 5, 4, 3, 2, 1].map((i) => <i key={i} class={landed && i === n ? "hit" : ""} />)}</span>
            <span class={`puck${n === 0 ? " sunk" : ""}`} style={{ "--to": String(n), "--ms": `${climbMs(n)}ms` }} data-go={still ? "now" : "climb"} />
            <span class="base" />
          </div>
          <div class="striker-art">{landed ? <Burst word={pow} tone={tone} size={190} tilt={n % 2 ? -7 : 6} cls="pop" /> : <Picture kind="fuse" size={120} />}</div>
        </div>
        {landed && (
          <div class="said">
            <strong class="level">{levelName(n)}</strong> <small class="cpu">{cpuName(n)}</small>
            <p class="quote">“{reveal.line}”</p>
            {reveal.weapon && <WeaponIcon view={view} id={reveal.weapon} size={44} />}
            <ul>{reveal.meaning.map((m) => <li key={m}>{m}</li>)}</ul>
            {reveal.streak > 1 && <p class="streak">{reveal.streak} sharp moves running!</p>}
          </div>
        )}
      </div>
    </div>
  );
}

function WinCard({ text }: { text: string }) {
  useEffect(() => { play("fanfare"); confetti(180); }, []);
  return (
    <div class="reveal reveal-6" data-juice="win" aria-live="assertive">
      <div class="rays" aria-hidden="true" />
      <div class="reveal-card"><Burst word={"YOU\nWIN!"} tone="hot" size={230} cls="pop" /><p class="quote">{text}</p></div>
    </div>
  );
}

function TrophyShelf({ shelf, fresh, visit, close }: { shelf: Shelf; fresh: string[]; visit: boolean; close(): void }) {
  const earned = TROPHIES.filter((t) => shelf.got[t.id]);
  const awards = Object.entries(AWARD_NAMES).filter(([id]) => shelf.got[id]);
  return (
    <div class="shelf" data-screen="trophies" role="dialog" aria-label="Trophy shelf">
      <div class="shelf-card">
        <div class="row"><h1 class="grow">Trophy shelf</h1><button data-action="close-trophies" onClick={close}>Close</button></div>
        <p class="stats">
          <span><b>{shelf.turns}</b> turns</span><span><b>{shelf.damage}</b> damage</span><span><b>{shelf.kills}</b> sent home</span>
          <span><b>{shelf.bestHit}</b> best turn</span><span><b>{shelf.bestStreak}</b> best streak</span>
          {shelf.callTotal > 0 && <span data-stat="calls"><b>{shelf.callRight}/{shelf.callTotal}</b> calls right, {shelf.callPoints} points</span>}
        </p>
        {!earned.length && !awards.length && <p>Nothing up here yet. Freshly dusted, just in case.</p>}
        <ul>
          {earned.map((t) => (
            <li key={t.id} data-trophy={t.id} class={fresh.includes(t.id) ? "fresh" : ""}>
              <Medal icon={t.icon} /><div><strong>{t.name}{fresh.includes(t.id) && <em class="new">New!</em>}</strong><span>{t.why}</span></div>
            </li>
          ))}
        </ul>
        {awards.length > 0 && (
          <>
            <h2>Turn awards</h2>
            <ul class="small">
              {awards.map(([id, [icon, name]]) => <li key={id} data-trophy={id}><Medal icon={icon} /><div><strong>{name}</strong><span>× {shelf.got[id]}</span></div></li>)}
            </ul>
          </>
        )}
        <p class="note">{visit ? "Kept on this phone for as long as you're in this game." : "Kept on this phone only."}</p>
      </div>
    </div>
  );
}

export function startJuice(session: Session, inbox?: Inbox) {
  const host = document.createElement("div");
  host.id = "juice";
  document.body.appendChild(host);
  const model = start(session, inbox);
  render(<Layer model={model} />, host);
}
