// The turn as one sequence of three steps, Walk, Shoot, Brain, with what can be pre-filled already filled in: the last
// weapon used (or the first with ammo) at the nearest enemy, from where the worm stands. There is no Send button: a
// complete plan is sent whenever it changes (debounced) and stamped "Plan saved" once the PC has it.
import type { ComponentChildren } from "preact";
import { armName } from "../app/arsenal";
import { WeaponIcon } from "./WeaponIcon";
import { useEffect, useRef, useState } from "preact/hooks";
import { type Id, same, type Weapon, type Worm } from "../app/messages";
import { barred, blastWords, clearShot, defaultTarget, defaultWeapon, inBlast, offered, reachOf, shotWords, targetGroups, usable, walkLevel } from "../app/plan";
import type { Session, View } from "../app/session";
import { snap } from "../app/terrain";
import { keptAs } from "../app/keep";
import { type Stop, WorldMap } from "./Orders";
import { teamShape } from "./MapToken";

/** `picked`: the player chose the weapon or the target; until then they follow what has a shot from here. `hide`: where the
 * worm runs to after its shot ("Then hide here"); `hiding`: the next tap on the map is that place. */
export interface PlanState {
  marks: Stop[]; move: boolean; weapon: Id | null; target: Id | null; stay: boolean; picked?: boolean;
  hide?: [number, number, number] | null; hiding?: boolean;
}
const EMPTY: PlanState = { marks: [], move: false, weapon: null, target: null, stay: false };
const STORE = "melange.plan";
const DEBOUNCE_MS = 400;
const RETRY_MS = 1000;
/** A plan the PC could not take just then (no game link, weapons not read yet) is sent again, a few times. */
const AGAIN_MS = 2000;
const AGAIN_TIMES = 5;
const PASSING = ["no_game", "not_ready", "refused"];

/** `turn`: the turn the plan was made in. */
interface Kept { match: string; turn?: string; plan: PlanState; sent: string; last: Id | null }
const load = (): Kept | null => {
  try { return JSON.parse(sessionStorage.getItem(keptAs(STORE)) ?? "null") as Kept | null; } catch { return null; }
};
const keep = (k: Kept) => { try { sessionStorage.setItem(keptAs(STORE), JSON.stringify(k)); } catch { /* this visit only */ } };
const matchOf = (view: View) => view.turn?.turn.split(":")[0] ?? "";

export interface Planner {
  plan: PlanState;
  set(patch: Partial<PlanState>): void;
  /** How many stops this PC takes (0: one place and a shot). */
  most: number;
  stops: Stop[];
  moveOnly: boolean;
  weapon: Weapon | undefined;
  target: Id | undefined;
  /** What is missing before the plan can be saved, or "" when it is complete. */
  missing: string;
  saved: boolean;
  sending: boolean;
  refused: string;
  /** Send now what is waiting: for the debounce, or to be sent again after a passing refusal. */
  flush(): void;
  orderTurn: string | null;
  /** Whether this PC takes a place to hide after the shot, and the one chosen (null: none). */
  hides: boolean;
  hide: [number, number, number] | null;
}

/** The plan of the turn, kept across steps and screens, and saved to the PC as it changes. */
/** `ahead`: the player has opened "Plan your next turn": only then is a plan for "next" sent. */
export function usePlanner(session: Session, view: View, ahead: boolean): Planner {
  const match = matchOf(view);
  const [plan, setPlan] = useState<PlanState>(EMPTY);
  const last = useRef<Id | null>(null);
  const sentKey = useRef("");
  const sentId = useRef("");
  const timer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  const [, redraw] = useState(0);
  const { options, world } = view;
  const set = (patch: Partial<PlanState>) => setPlan((p) => ({ ...p, ...patch }));

  // Last turn's markers must not ride along into the next order; what is chosen for "next" stays until that turn starts
  // (other teams' turns may come first), and so does a plan for "next" still being made.
  const turnKey = view.turn?.turn;
  const first = useRef(true);
  useEffect(() => {
    if (first.current) { first.current = false; return; }
    const forNext = ahead || sentKey.current.includes('"turn":"next"');
    if (!view.turn?.yours && !forNext) setPlan((p) => ({ ...p, marks: [], move: false, target: null, stay: false, picked: false, hide: null, hiding: false }));
  }, [turnKey]);
  // A new match: nothing of the last one is kept. The same turn after a reload: the plan comes back, already saved (and a
  // plan saved for "next" comes back for the turn it was made for). A later turn of the same match keeps only the weapon.
  const was = useRef("");
  useEffect(() => {
    if (!match || match === was.current) return;
    const kept = was.current ? null : load();
    was.current = match;
    const sameMatch = kept?.match === match;
    if (sameMatch && (kept.turn === turnKey || kept.sent.includes('"turn":"next"'))) { setPlan(kept.plan); last.current = kept.last; sentKey.current = kept.sent; }
    else { setPlan(EMPTY); last.current = sameMatch ? kept.last : null; sentKey.current = ""; }
  }, [match]);

  // How many stops this PC takes. Kept while a new turn's weapons are still coming.
  const known = useRef(0);
  if (options) known.current = options.stops;
  const most = known.current;
  const moveOnly = most > 0 && plan.move;
  const stops = plan.marks.slice(0, Math.max(1, most));
  const me = options?.worm ?? null;
  // "Then hide here": for a PC that takes it, and only with a shot to hide after.
  const hides = !!options?.hide && !moveOnly;
  const hide = hides ? plan.hide ?? null : null;

  // Defaults: a weapon that can be used, and the nearest enemy it reaches, whenever there is none (or it is gone).
  const listed = !!options?.weapons.length && (!view.turn?.yours || options.turn === view.turn.turn);
  useEffect(() => {
    if (!listed || !options) return;
    const found = plan.picked ? options.weapons.find((w) => same(w.id, plan.weapon)) : undefined;
    const weapon = found && usable(found, world) ? found : options.weapons.find((w) => same(w.id, defaultWeapon(options, last.current, world)));
    if (!weapon) return;
    const alive = (t: Id) => !world || world.worms.some((w) => same(w.id, t));
    const kept = plan.picked && plan.target !== null && weapon.targets.some((t) => same(t, plan.target)) && alive(plan.target);
    const target = kept ? plan.target : defaultTarget(weapon, world, me);
    if (!same(weapon.id, plan.weapon) || !same(target, plan.target)) set({ weapon: weapon.id, target });
  }, [listed, options, world, plan.weapon, plan.target, plan.picked]);

  const weapon = options?.weapons.find((w) => same(w.id, plan.weapon));
  const target = weapon?.targets.find((t) => same(t, plan.target) && (!world || world.worms.some((w) => same(w.id, t))));
  const orderTurn = session.orderTurn();
  // "Just walk" with nowhere to go is a turn without a shot, ordered as a walk to where the worm stands: left unsaid,
  // the PC would still hold the attack that was saved before it.
  const here = orderTurn !== "next" ? world?.worms.find((w) => same(w.id, me)) : undefined;
  const stay = moveOnly && !stops.length && here ? [here.x, here.y, here.z] as [number, number, number] : null;
  const missing = !listed ? "Getting your weapons…"
    : moveOnly ? (stops.length || stay ? "" : "Just walk needs a stop: tap the map.")
    : !weapon ? "Choose a weapon." : target === undefined ? "Choose a target." : "";
  const message = missing ? null : { turn: orderTurn, stops: stay ? [stay] : stops.map((s) => s.at), crate: stops.map((s) => s.crate ?? null), move: moveOnly, weapon: moveOnly ? null : weapon!.id, target: moveOnly ? null : target!, hide };
  const enabled = orderTurn !== null && (orderTurn !== "next" || ahead);
  const key = message && enabled ? JSON.stringify(message) : "";

  const send = () => {
    clearTimeout(timer.current);
    timer.current = undefined;
    if (!key || key === sentKey.current) return redraw((n) => n + 1);
    // The ground may have changed since the tap: a crater, a girder, the water. A crate is where the game has it now.
    const t = view.terrain;
    const places = stay ? [stay] : stops.map((s) => {
      const c = view.things.find((x) => x.kind === "crate" && same(x.id, s.crate));
      if (s.crate !== undefined) return c ? [c.x, c.y, c.z] as [number, number, number] : s.at;
      return t ? snap(t, world?.water ?? null, world?.worms ?? [], s.at[0], s.at[2]) ?? s.at : s.at;
    });
    const hideAt = hide && (t ? snap(t, world?.water ?? null, world?.worms ?? [], hide[0], hide[2]) ?? hide : hide);
    const ok = !most ? session.sendOrder(places[0] ?? null, weapon!.id, target!, hideAt)
      : session.sendStops(places, moveOnly ? null : { weapon: weapon!.id, target: target! }, hideAt);
    if (!ok) {   // not connected just now: tried again, and shown as still saving meanwhile
      timer.current = setTimeout(() => latest.current(), RETRY_MS);
      return redraw((n) => n + 1);
    }
    sentKey.current = key;
    sentId.current = session.view.order?.id ?? "";
    if (!moveOnly && plan.picked) last.current = weapon!.id;   // a default is not the player's choice
    keep({ match, turn: turnKey, plan, sent: key, last: last.current });
    redraw((n) => n + 1);
  };
  const latest = useRef(send);
  latest.current = send;
  useEffect(() => {
    clearTimeout(timer.current);
    timer.current = undefined;
    if (!key || key === sentKey.current) return;
    timer.current = setTimeout(() => latest.current(), DEBOUNCE_MS);
    redraw((n) => n + 1);
    return () => clearTimeout(timer.current);
  }, [key]);
  useEffect(() => { if (match) keep({ match, turn: turnKey, plan, sent: sentKey.current, last: last.current }); }, [plan, match, turnKey]);

  const mine = view.order && view.order.id === sentId.current ? view.order : null;
  const again = useRef({ key: "", times: 0 });
  // The plan to send again, while it waits: flush() sends it at once, so "Play it!" still goes after it.
  const sendAgain = useRef<(() => void) | null>(null);
  useEffect(() => {
    if (mine?.ok !== false || !PASSING.includes(mine.code ?? "")) return;
    if (again.current.key !== sentKey.current) again.current = { key: sentKey.current, times: 0 };
    if (again.current.times >= AGAIN_TIMES) return;
    let t: ReturnType<typeof setTimeout> | undefined;
    const fire = () => {
      clearTimeout(t);
      if (sendAgain.current === fire) sendAgain.current = null;
      if (sentId.current !== mine.id) return;
      again.current.times++;
      sentKey.current = "";   // the same plan, sent again
      latest.current();
    };
    t = setTimeout(fire, AGAIN_MS);
    sendAgain.current = fire;
    return () => {
      clearTimeout(t);
      if (sendAgain.current === fire) sendAgain.current = null;
    };
  }, [mine?.id, mine?.ok]);
  // After a reload the PC's last ack is not known again: what was saved before it counts as saved.
  const reloaded = !sentId.current && !!key && key === sentKey.current;
  return {
    plan, set, most, stops, moveOnly, weapon, target, missing, orderTurn, hides, hide,
    saved: !!key && key === sentKey.current && !timer.current && (mine?.ok === true || reloaded),
    sending: !!timer.current || mine?.ok === null,
    refused: mine?.ok === false ? mine.text : "",
    flush: () => { if (timer.current) latest.current(); else sendAgain.current?.(); },
  };
}

/** Walk and Shoot: the map, where to go, the weapon chips and the target. */
export function PlanView({ view, planner, ahead, onBrain, onDone, live }: {
  session: Session; view: View; planner: Planner; ahead: boolean; onBrain(): void; onDone?(): void;
  /** The live picture of the game (LiveView), which may take the map's place. */
  live?: { screen: ComponentChildren; shown: boolean; toggle: ComponentChildren; note: ComponentChildren };
}) {
  const { plan, set, most, stops, moveOnly, weapon, target, options } = { ...planner, options: view.options };
  const [full, setFull] = useState(false);
  const [sheet, setSheet] = useState(false);
  useEffect(() => { setSheet(false); setFull(false); }, [view.turn?.turn]);
  const worms = view.world?.worms ?? [];
  const nameOf = (id: Id) => worms.find((x) => same(x.id, id));
  // The next tap on the map is where to hide after the shot (only while there is a shot to hide after).
  const hiding = !!plan.hiding && planner.hides;
  // Taken when the worm can be aimed at; any other tap is left to the map, as a place to walk to.
  const tapWorm = (w: Worm) => {
    if (hiding || moveOnly || !weapon?.targets.some((t) => same(t, w.id))) return false;
    set({ target: w.id, picked: true });
    return true;
  };
  const addStop = (stop: Stop) => {
    if (hiding) return set({ hide: stop.at, hiding: false });
    if (most && stops.length >= most) return setFull(true);
    setFull(false);
    set({ marks: most ? [...stops, stop] : [stop], stay: false });
  };
  const removeStop = (i: number) => { setFull(false); set({ marks: stops.filter((_, k) => k !== i) }); };
  const count = stops.length === 1 ? "1 stop" : `${stops.length} stops`;
  const after = planner.hide ? " Then it runs for the flag." : "";
  const hint = planner.refused ? planner.refused
    : hiding ? "Tap the map where your worm hides after its shot."
    : full ? `${most} stops at most. Tap a number to remove it.`
    : moveOnly ? (stops.length ? `Just walk: ${count}. It will not shoot.` : "Stays put and does not shoot. Tap the map to walk somewhere.")
    : stops.length ? (most ? `${count}, then it shoots.` : "Your worm walks to the marker, then shoots.")
    : most ? `Tap the map to walk (up to ${most} stops), or stay put.` : "Tap the map to walk there, or stay put.";
  const said = moveOnly || planner.refused || full || hiding ? hint : hint + after;
  const t = target !== undefined ? nameOf(target) : undefined;
  const team = t && view.world?.teams.find((x) => same(x.id, t.team));
  const groups = weapon ? targetGroups(weapon.targets, view.world, options?.worm ?? null) : [];
  const nearest = groups[0]?.rows[0];
  const listed = !!options?.weapons.length && (!view.turn?.yours || options.turn === view.turn.turn);
  // Whether the chosen shot can be taken from here; with stops it is looked for where the walk ends.
  const clear = weapon && target !== undefined ? clearShot(weapon, view.world, target) : null;
  const how = weapon && target !== undefined ? reachOf(weapon, view.world, target) : null;
  const shot = shotWords(clear, stops.length, !!options?.weapons.some((w) => usable(w, view.world) && clearShot(w, view.world)),
    options?.finds ? { reach: how, level: weapon ? walkLevel(weapon, target) : 1, searched: options.searched } : null);
  const status = planner.refused ? "refused" : planner.saved ? "ok" : planner.sending ? "sending" : "";
  // Who else the chosen weapon's blast could catch round the target, ours marked (a weapon with one blast, from a PC that says).
  const blast = !moveOnly ? weapon?.blast : undefined;
  const caught = blastWords(inBlast(view.world, target, blast));

  return (
    <section data-screen="orders" data-busy={sheet || undefined}>
      <div class="stage">
        {live?.screen}
        {live?.shown && <div class="map-corner on-video">{live.toggle}</div>}
        <div class="stage-map" hidden={!!live?.shown}>
          {view.world && worms.length > 0
            ? <WorldMap view={view} stops={stops} numbered={most > 0} onStop={addStop} onRemove={hiding ? undefined : removeStop} target={moveOnly ? null : target ?? null} onWorm={tapWorm} corner={live?.toggle} rings blast={blast} hide={planner.hide} />
            : <p class="card">Waiting for the map…</p>}
        </div>
      </div>
      {live?.note}
      <div class="row walk">
        <span class={`grow${planner.refused ? " error" : ""}`} data-hint="stops" role={planner.refused ? "alert" : undefined}>{said}</span>
        {planner.hides && (
          // One optional tap: where to hide after the shot. Pressed again, it is taken away. Its label says what a tap does,
          // so it is a plain button, not a toggle.
          <button data-action="hide" data-hide-state={hiding ? "picking" : planner.hide ? "set" : "none"}
            onClick={() => { setFull(false); set(hiding ? { hiding: false } : planner.hide ? { hide: null } : { hiding: true }); }}>
            {hiding ? "Cancel" : planner.hide ? "No hiding" : "Then hide"}
          </button>
        )}
        <button data-action="stay" aria-pressed={plan.stay && !stops.length}
          onClick={() => { setFull(false); set({ marks: [], stay: true }); }}>{most && stops.length ? "Clear" : "Stay put"}</button>
      </div>
      {!listed || !options ? <p class="card">{view.turn?.yours ? "Getting your weapons…" : "Your weapons appear when your turn starts."}</p> : (
        <>
          <div class="chips" role="group" aria-label="Weapon">
            {offered(options.weapons, view.world).map((w) => {
              const no = barred(w, options.weapons, view.world, stops.length), r = reachOf(w, view.world);
              return (
              <button key={String(w.id)} class="chip" data-weapon={String(w.id)} aria-pressed={!moveOnly && same(w.id, plan.weapon)} disabled={!!no}
                data-here={w.here ? String(!!clearShot(w, view.world)) : undefined} data-reach={r ?? undefined}
                onClick={() => set({ weapon: w.id, move: false, picked: true, target: w.targets.some((x) => same(x, plan.target)) && (!w.here || stops.length > 0 || reachOf(w, view.world, plan.target) === r) ? plan.target : defaultTarget(w, view.world, options.worm) })}>
                <WeaponIcon view={view} id={w.id} />{armName(view.arsenal, w.id, w.name)}{w.ammo >= 0 && <small> ×{w.ammo}</small>}{no && w.ammo !== 0 ? <small class="far"> {no}</small> : r === "look" && options.searched ? <small class="far"> may not reach</small> : (r === "walk" || r === "look") && <small class="far"> walk</small>}
              </button>
              );
            })}
            {most > 0 && <button class="chip walk-only" data-mode="move" aria-pressed={moveOnly} onClick={() => { setFull(false); set({ move: true }); }}>Just walk</button>}
          </div>
          {moveOnly ? (
            <div class="target-card none" data-target-card="move">
              <b>No shot this turn</b>
              <span>{stops.length ? "Your worm walks and keeps its weapons." : "Your worm stays put and keeps its weapons."}</span>
            </div>
          ) : (
            <button class="target-card" data-action="pick-target" data-picked={target === undefined ? "" : String(target)} disabled={!weapon} onClick={() => setSheet(true)}>
              <svg class={`shape team${team?.colour ?? 0}`} viewBox="-12 -12 24 24" aria-hidden="true"><path d={teamShape(team?.colour ?? 0, 8)} /></svg>
              <span class="grow">
                <b>{t ? `${t.name} · ${t.hp} hp` : weapon ? "Choose a target" : "Weapon first"}</b>
                <small>{t ? `${team?.name ?? "Team"}${nearest && same(nearest.id, t.id) ? " · nearest" : ""}${team?.yours ? " · our own!" : ""} · tap another on the map` : "Tap a worm on the map"}</small>
                {t && caught && <small class="caught" data-caught-line>{caught}</small>}
                {t && <small class={`shot${shot.walk ? " walk-needed" : ""}`} data-shot={stops.length ? "after-walk" : clear === null ? "checking" : clear ? "clear" : how === "none" ? "none" : "walk"}>{shot.text}</small>}
              </span>
            </button>
          )}
        </>
      )}
      {ahead ? (
        <button class="primary" data-action="plan-done" data-order={status} onClick={() => { planner.flush(); onDone?.(); }}>
          {planner.saved ? "Saved for your next turn ✓" : planner.missing ? "Done" : "Saving…"}
        </button>
      ) : (
        <button class="primary" data-action="to-brain" data-order={status} disabled={!view.puzzle} onClick={() => { planner.flush(); onBrain(); }}>
          {!view.puzzle ? "Waiting for your puzzle…" : planner.saved ? "Plan saved ✓ — now the brain bit" : planner.missing && planner.missing !== "Getting your weapons…" ? "Now the brain bit" : planner.sending ? "Saving your plan…" : "Now the brain bit"}
        </button>
      )}
      {sheet && weapon && (
        <div class="sheet" data-sheet="target" role="dialog" aria-label="Choose a target" onClick={(e) => { if (e.target === e.currentTarget) setSheet(false); }}>
          <div class="sheet-card">
            <div class="row">
              <h2 class="grow">Who to aim at</h2>
              <button data-action="close-sheet" onClick={() => setSheet(false)}>Close</button>
            </div>
            {groups.map((g) => (
              <div key={g.name} class="target-group" data-group={g.ours ? "ours" : "enemy"}>
                <h3>
                  <svg class={`shape team${g.colour}`} viewBox="-12 -12 24 24" aria-hidden="true"><path d={teamShape(g.colour, 8)} /></svg>
                  {g.ours ? `${g.name}: our worms (friendly fire)` : g.name}
                </h3>
                {g.rows.map((r) => (
                  <button key={String(r.id)} class={`target-row team${r.colour}`} data-target={String(r.id)} aria-pressed={same(r.id, plan.target)}
                    onClick={() => { set({ target: r.id, picked: true }); setSheet(false); }}>
                    <b class="grow">{r.name}</b>
                    <span class="hpbar" aria-label={`${r.hp} health`}><i style={{ width: `${Math.min(100, r.hp)}%` }} /></span>
                    <small>{r.hp} hp · {r.near ? "near" : "far"}{weapon.here && !stops.length && { clear: " · clear shot", walk: " · walks closer", look: options?.searched ? " · may not reach" : options?.finds ? " · no clear shot" : " · walk first", none: " · can't reach" }[reachOf(weapon, view.world, r.id) ?? "look"]}</small>
                  </button>
                ))}
              </div>
            ))}
          </div>
        </div>
      )}
    </section>
  );
}

/** One line about the plan, for the brain step and the reveal: "2 stops, Bazooka at Feyd". */
export function planWords(planner: Planner, view: View): string {
  const stops = planner.stops.length;
  const walk = stops ? `${stops === 1 ? "1 stop" : `${stops} stops`}` : "stays put";
  if (planner.moveOnly) return `${walk}, no shot`;
  const t = view.world?.worms.find((w) => same(w.id, planner.target));
  return `${walk}, ${planner.weapon ? armName(view.arsenal, planner.weapon.id, planner.weapon.name) : "a weapon"}${t ? ` at ${t.name}` : ""}${planner.hide ? ", then hides" : ""}`;
}

