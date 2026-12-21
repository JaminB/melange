// A stand-in for the game on this PC: an Oasis server that answers as Melange and Mentat's remote mode do.
//   - the `state` channel in the shape of src/game/state/gamestate_json.cpp;
//   - mod.mentat.state | options | order | answer and the channel mod.mentat.remote, transcribed from melange-plugins
//     plugins/mentat/src/73_remote.lua, encoded as wum.web encodes Lua tables (an empty list is {}, a nil field is left
//     out);
//   - the turn as 75_exec.lua's phone() plays it: begin, search, playing, wait for the answer, act, result.
//   - mod.mentat.terrain from 74_terrain.lua, over a made-up island (fake-land.mjs);
// Change it when those change.
import { createHash } from "node:crypto";
import { createServer } from "node:http";
import { readFileSync } from "node:fs";
import { crc32, deflateSync } from "node:zlib";
import { fakeLand } from "./fake-land.mjs";

// ---------------------------------------------------------------- a small WebSocket server
function frame(text) {
  const body = Buffer.from(text);
  const n = body.length;
  // Real weapon pictures make a reply longer than 16 bits say.
  const head = n < 126 ? Buffer.from([0x81, n]) : n < 65536 ? Buffer.from([0x81, 126, n >> 8, n & 255]) : n < 1 << 20 ? Buffer.from([0x81, 127, 0, 0, 0, 0, 0, n >> 16, (n >> 8) & 255, n & 255]) : null;
  if (!head) throw new Error("message too long for the fake");
  return Buffer.concat([head, body]);
}

function reader(socket, onText) {
  let buf = Buffer.alloc(0);
  return (chunk) => {
    buf = Buffer.concat([buf, chunk]);
    for (;;) {
      if (buf.length < 2) return;
      const op = buf[0] & 15;
      let len = buf[1] & 127, at = 2;
      if (len === 126) { if (buf.length < 4) return; len = buf.readUInt16BE(2); at = 4; }
      else if (len === 127) { if (buf.length < 10) return; len = Number(buf.readBigUInt64BE(2)); at = 10; }
      if (buf.length < at + 4 + len) return;
      const mask = buf.subarray(at, at + 4);
      const data = Buffer.from(buf.subarray(at + 4, at + 4 + len));
      for (let i = 0; i < data.length; i++) data[i] ^= mask[i & 3];
      buf = buf.subarray(at + 4 + len);
      if (op === 1) onText(data.toString("utf8"));
      else if (op === 8) socket.end();
    }
  };
}

/** A Lua value as wum.web sends it. */
export function lua(v) {
  if (Array.isArray(v)) return v.length ? v.map(lua) : {};
  if (v && typeof v === "object") return Object.fromEntries(Object.entries(v).filter(([, x]) => x !== undefined && x !== null).map(([k, x]) => [k, lua(x)]));
  return v;
}
/** JSON as the sandbox reads it: a null field is a nil, so it is not there. */
const nils = (p) => Object.fromEntries(Object.entries(p ?? {}).filter(([, v]) => v !== null));

// ---------------------------------------------------------------- the match
const PHONE_TEAM = 0;
const WAIT = 25_000;
const GRACE = 4_000;   // waited past WAIT for a move tapped in time (73_remote.lua)
const DEFAULT = "kWeaponBazooka";
const AIMABLE = new Set([DEFAULT, "kWeaponShotgun", "kWeaponHolyHandGrenade", "kWeaponGrenade"]);
const AMMO = { kWeaponBazooka: -1, kWeaponShotgun: 2, kWeaponHolyHandGrenade: 1, kWeaponGrenade: -1 };
const title = (key) => key.replace(/^k[A-Z][a-z]+/, "").replace(/([a-z])([A-Z])/g, "$1 $2");

const ALL_WORMS = [
  [0, 0, "Paul", -420, 80, -180, 100], [1, 0, "Chani", -250, 52.5, 300, 75], [2, 0, "Stilgar", -80, 120, -340, 60],
  [4, 1, "Rabban", 280, 60, -80, 100], [5, 1, "Feyd", 440, 90, 260, 45], [6, 1, "Piter", 0, 0, 0, 0],
  [8, 2, "Shaddam", -260, 60, -60, 100], [9, 2, "Irulan", 90, 70, 330, 80],
  [12, 3, "Bronso", 300, 60, 120, 100], [13, 3, "Vernius", 60, 80, -300, 90],
];
const ALL_TEAMS = [
  // `colour` is a byte of the game's own that is not the colour shown: the alliance is.
  { slot: 0, name: "Fremen", colour: 3, alliance: 1 },
  { slot: 1, name: "Harkonnen", colour: 2, alliance: 0 },
  { slot: 2, name: "Corrino", colour: 1, alliance: 2 },
  { slot: 3, name: "Ordos", colour: 0, alliance: 3 },
];

// weapons.icons (src/oasis/rpc/weapons.cpp): plain coloured tiles of ours stand for the game's pictures. With
// MELANGE_ICON_FIXTURE set to a JSON file of the same shape, that is served instead (for screenshots from a real game;
// such a file holds the game's art and is never part of the repository).
function tile(r, g, b) {
  const chunk = (type, data) => {
    const body = Buffer.concat([Buffer.from(type), data]), out = Buffer.alloc(data.length + 12);
    out.writeUInt32BE(data.length, 0);
    body.copy(out, 4);
    out.writeUInt32BE(crc32(body), data.length + 8);
    return out;
  };
  const head = Buffer.alloc(13), rows = Buffer.alloc(64 * (64 * 3 + 1));
  head.writeUInt32BE(64, 0);
  head.writeUInt32BE(64, 4);
  head.set([8, 2], 8);
  for (let y = 0; y < 64; y++)
    for (let x = 0; x < 64; x++) rows.set(Math.hypot(x - 32, y - 32) < 20 ? [255, 255, 255] : [r, g, b], y * 193 + 1 + x * 3);
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk("IHDR", head), chunk("IDAT", deflateSync(rows)), chunk("IEND", Buffer.alloc(0))]);
}

function defaultArsenal() {
  const fixture = process.env.MELANGE_ICON_FIXTURE;
  if (fixture) return JSON.parse(readFileSync(fixture, "utf8"));
  const weapons = [], icons = {};
  // The Bazooka is renamed, as a mod would; the Shotgun has no picture.
  for (const [id, name, colour] of [["kWeaponBazooka", "Ripper", [200, 60, 60]], ["kWeaponShotgun", "Shotgun", null],
    ["kWeaponHolyHandGrenade", "Holy Hand Grenade", [60, 90, 200]]]) {
    const png = colour && tile(...colour);
    const icon = png && createHash("sha256").update(png).digest("hex").slice(0, 32);
    if (png) icons[icon] = png.toString("base64");
    weapons.push({ id, name, ...(icon ? { icon } : {}) });
  }
  return { weapons, icons };
}

/** `teams`: 4 gives a local match the teams it was asked for (protocol section 15); else there are always the same two. */
export async function startFakeOasis({ log = () => {}, steam = null, me = "", teams: most = 2 } = {}) {
  const clients = new Set();
  const game = {
    landsraad: null,   // fakeLandsraad(): the plugin's AI tab; null: not installed (unknown methods)
    orders: [],        // every accepted order, as the mod stored it
    answers: [],       // every accepted level
    results: [],
    calls: [],         // "method params" of every call
    subs: new Set(),
    mentat: true,      // false: the plugin is off (unknown method)
    terrain: true,     // false: a Mentat that does not map the land (unknown method)
    icons: true,       // false: a Melange without weapons.icons
    arsenal: defaultArsenal(),   // { weapons: [{id, name, icon?}], icons: {hash: base64 PNG} }
    local: null,       // startLocal(): local.* (src/oasis/rpc/local_match.cpp); null: an older Melange (unknown methods)
    peopleMax: 4,      // phone teams in one local match (protocol section 15); 0: a game and a Mentat that know one
    answerDelayMs: 0,
    land: null,
    turns: new Map(),  // whose each turn was: key -> team slot
  };
  let TEAMS = ALL_TEAMS.slice(0, 2), WORMS = ALL_WORMS.filter((w) => w[1] < 2);
  let serial = 7, inMatch = false;
  let phones = [PHONE_TEAM], results = {};   // the teams played from phones, and the last result of each
  let cur = null, last = null, pending = {}, turnsStarted = 0, turnMs = 120_000, playStarted = 0, timers = [];

  const later = (ms, fn) => timers.push(setTimeout(fn, ms));
  const clearTimers = () => { timers.forEach(clearTimeout); timers = []; };
  const send = (c, o) => { if (!c.destroyed) c.write(frame(JSON.stringify(o))); };
  const publish = (ch, d) => { for (const c of clients) if (c.subs.has(ch)) send(c, { t: "ev", ch, d }); };

  const turnMsLeft = () => (playStarted ? Math.max(0, Math.round(turnMs - (Date.now() - playStarted))) : 0);
  const msLeft = () => (!cur || !inMatch ? 0 : playStarted ? turnMsLeft() : turnMs);
  const publishTurn = () => cur && publish("mod.mentat.remote", lua({ kind: "turn", turn: cur.key, phase: cur.phase, yours: cur.yours, msLeft: msLeft(),
    ...(game.peopleMax ? { team: phoneTeam(), turnTeam: cur.team } : {}) }));
  // REMOTE.phoneTeam: the phone team whose turn it is, else the one that comes next.
  const phoneTeam = () => (!inMatch ? undefined : phones.includes(cur?.team) ? cur.team : phones.find((t) => t > (cur?.team ?? -1)) ?? phones[0]);

  const snapshot = () => ({
    available: true, frame: Date.now() % 100000, matchSerial: serial,
    match: {
      inMatch, attract: false, online: !!game.online, currentTeam: inMatch ? cur?.team ?? -1 : -1, activeWorm: inMatch ? cur?.worm ?? -1 : -1,
      turnMs, turnMsLeft: turnMsLeft(), roundMs: 1_200_000, roundMsLeft: 1_100_000, windSpeed: 0.000012, windDir: 0.8, waterLevel: 1.5,
      turnsStarted, suddenDeath: false, theme: "ARABIAN",
    },
    teams: TEAMS.map((t) => ({ ...t, active: true, ai: phones.includes(t.slot), local: true, roundsWon: 0, score: 0 })),
    worms: inMatch ? WORMS.map(([slot, team, name, x, y, z, health]) => ({
      slot, team, posInTeam: slot % 4, name, active: true, alive: health > 0, health, physicsState: 0, weapon: -1, pos: { x, y, z }, vel: { x: 0, y: 0, z: 0 },
    })) : [],
  });

  // ------------------------------------------------------------ 73_remote.lua
  const no = (code) => ({ ok: false, code });
  const enemies = (team = phoneTeam()) => new Set(WORMS.filter((w) => w[6] > 0 && w[1] !== team).map((w) => w[0]));
  const refusal = (o, mine, team) => {
    const options = mine && cur.options;
    let entry;
    if (o.weapon !== undefined) {
      if (!AIMABLE.has(o.weapon)) return "bad_weapon";
      if (mine && !AMMO[o.weapon]) return "bad_weapon";
      if (options) {
        entry = options.find((w) => w.id === o.weapon);
        if (!entry) return "bad_weapon";
      }
    }
    if (o.target !== undefined) {
      if (!enemies(team).has(o.target)) return "bad_target";
      if (entry && !entry.targets.includes(o.target)) return "bad_target";
    }
  };
  const recheck = (o) => {
    if (!o) return undefined;
    const why = refusal(o, true);
    if (why === "bad_target") delete o.target;
    else if (why === "bad_weapon") delete o.weapon;
    return why ? recheck(o) : o;
  };
  const parse = (p) => {
    const o = { turn: p.turn };
    if (p.dest !== undefined) {
      if (!Array.isArray(p.dest) || p.dest.length !== 3 || !p.dest.every((v) => Number.isFinite(v) && Math.abs(v) < 1e6)) return [null, "bad_target"];
      o.dest = [...p.dest];
    }
    if (p.stops !== undefined) {
      const point = (d) => Array.isArray(d) && d.length === 3 && d.every((v) => Number.isFinite(v) && Math.abs(v) < 1e6);
      if (!Array.isArray(p.stops) || p.stops.length > 3 || !p.stops.every(point)) return [null, "bad_target"];
      if (p.stops.length) o.stops = p.stops.map((d) => [...d]);
    }
    if (p.fire === false) {   // a move only
      if (!o.stops && !o.dest) return [null, "bad_target"];
      o.fire = false;
      return [o];
    }
    if (p.hide !== undefined) {   // "then hide here": after the shot (a move only has none, and keeps none: above)
      if (!Array.isArray(p.hide) || p.hide.length !== 3 || !p.hide.every((v) => Number.isFinite(v) && Math.abs(v) < 1e6)) return [null, "bad_target"];
      o.hide = [...p.hide];
    }
    if (p.weapon !== undefined) {
      if (typeof p.weapon !== "string" || p.weapon.length > 64) return [null, "bad_weapon"];
      o.weapon = p.weapon;
    }
    if (p.target !== undefined) {
      if (!Number.isInteger(p.target) || p.target < 0 || p.target > 63) return [null, "bad_target"];
      o.target = p.target;
    }
    return [o];
  };
  const same = (a, b) => a.weapon === b.weapon && a.target === b.target && String(a.dest) === String(b.dest)
    && String(a.stops) === String(b.stops) && a.fire === b.fire && String(a.hide) === String(b.hide);

  const newLand = () => fakeLand({ half: 600, relief: 90, covered: ["Stilgar"], worms: WORMS.filter((w) => w[6] > 0).map(([, , name, x, y, z]) => ({ name, x, y, z })) });

  const methods = {
    terrain(p) {
      if (!inMatch || !game.land) return { ready: false };
      const map = `${serial}:1`;
      return { ready: true, map, ...game.land.since(p.map === map ? p.have : 0) };
    },
    state() {
      const out = {
        v: 1, phase: cur?.phase ?? "waiting", yours: cur?.yours ?? false, msLeft: msLeft(),
        team: phoneTeam(), result: last,
      };
      if (game.peopleMax) Object.assign(out, { phones: inMatch ? phones : [], turnTeam: inMatch ? cur?.team : undefined, results: Object.keys(results).length ? Object.values(results) : undefined });
      if (cur) {
        out.turn = cur.key;
        if (cur.yours) Object.assign(out, { worm: cur.worm, order: cur.order, level: cur.level });
      }
      return out;
    },
    options(p) {
      const turn = typeof p.turn === "string" ? p.turn : undefined;
      const code = !cur || turn !== cur.key ? "stale_turn" : !cur.yours ? "not_your_turn" : null;
      if (code) return { turn, ready: false, weapons: [], code };
      // reach: the walk limit of each level (REMOTE.walkLimit), for the rings on the phone's map
      return { turn: cur.key, worm: cur.worm, ready: cur.ready ?? false, weapons: cur.options ?? [], stops: 3, finds: true, searched: cur.searched,
        reach: [250, 400, 550, 700, 850, 1000], hide: true };
    },
    order(p) {
      const turn = p.turn;
      if (typeof turn !== "string" || turn.length > 32) return no("stale_turn");
      const now = cur?.key === turn;
      if (!now && turn !== "next") {
        const m = /^(\d+):(\d+)$/.exec(turn);
        if (!m || +m[1] !== serial || +m[2] <= (cur?.index ?? 0)) return no("stale_turn");
      }
      const [o, why] = parse(p);
      if (!o) return no(why);
      if (now) {
        if (!cur.yours) return no("not_your_turn");
        if (cur.phase !== "ordering") return no("too_late");
      }
      if (p.team !== undefined && !phones.includes(p.team)) return no("not_your_turn");
      const slot = turn === "next" ? `next:${p.team ?? phones[0]}` : turn;   // "next" is that team's next turn
      const old = now ? cur.order : pending[slot];
      if (old && same(old, o)) return { ok: true, code: "duplicate" };
      const refused = refusal(o, now, now ? cur.team : p.team);
      if (refused) return no(refused);
      if (now) cur.order = o;
      else pending[slot] = o;
      game.orders.push({ ...o, ...(phones.length > 1 ? { team: now ? cur.team : p.team } : {}) });
      log(`order ${JSON.stringify(o)}`);
      return { ok: true, code: "ok" };
    },
    answer(p) {
      if (!cur || p.turn !== cur.key) return no("stale_turn");
      if (!cur.yours) return no("not_your_turn");
      if (!Number.isInteger(p.level) || p.level < 1 || p.level > 6) return no("bad_level");
      if (cur.answer) return { ok: cur.answer === p.level, code: "duplicate" };
      if (cur.phase !== "ordering") return no("too_late");
      cur.answer = p.level;
      game.answers.push({ turn: p.turn, level: p.level, ...(phones.length > 1 ? { team: cur.team } : {}) });
      log(`answer ${p.level}`);
      return { ok: true, code: "ok" };
    },
  };

  // ------------------------------------------------------------ 75_exec.lua, a phone's turn
  function playPhoneTurn(T, actMs) {
    later(30, () => {                                   // REMOTE.begin
      cur.order = cur.order ?? pending[T.key] ?? pending[`next:${T.team}`];
      delete pending[T.key];
      delete pending[`next:${T.team}`];
      cur.order = recheck(cur.order);
      publishTurn();
    });
    later(900, () => {                                  // REMOTE.setOptions, when the search is done
      if (cur?.key !== T.key) return;
      const all = [...enemies()];
      cur.options = [
        { id: DEFAULT, name: title(DEFAULT), ammo: -1, targets: all, here: all, blast: 75 },
        { id: "kWeaponShotgun", name: title("kWeaponShotgun"), ammo: 2, targets: all, here: all.slice(0, 1) },
        { id: "kWeaponHolyHandGrenade", name: title("kWeaponHolyHandGrenade"), ammo: 1, targets: all, here: {} },
      ];
      cur.ready = true;
      later(700, () => {                                // SEEK.scout: which of the others have a shot after a walk
        if (cur?.key !== T.key) return;
        cur.options = cur.options.map((w, i) => ({ ...w, walk: i === 1 ? all.slice(1) : i === 2 ? all : {}, walkLevel: all.map(() => 1), none: {} }));
        cur.searched = true;
        publish("mod.mentat.remote", lua({ kind: "options", ...(game.peopleMax ? { team: T.team } : {}), ...methods.options({ turn: T.key }) }));
      });
      publish("mod.mentat.remote", lua({ kind: "options", ...(game.peopleMax ? { team: T.team } : {}), ...methods.options({ turn: T.key }) }));
    });
    later(600, () => {                                  // REMOTE.playing
      playStarted = Date.now();
      publishTurn();
      const stopAt = turnMs > 0 && turnMs < 2 * WAIT ? Math.floor(turnMs / 2) : WAIT;
      const waiting = setInterval(() => {
        if (cur?.key !== T.key) return clearInterval(waiting);
        const answered = cur.answer !== undefined;
        if (!answered && turnMsLeft() > stopAt - GRACE) return;
        clearInterval(waiting);
        const level = cur.answer ?? 1;
        cur.phase = "acting";
        cur.level = level;
        cur.order = recheck(cur.order);
        publishTurn();
        const order = cur.order;
        later(actMs, () => {
          const move = order?.fire === false;
          const fired = move ? undefined : order?.weapon ?? DEFAULT;
          const gone = !move && order?.target !== undefined && !enemies().has(order.target);
          const other = gone ? [...enemies()][0] : undefined;      // the nearest enemy that can be hit is shot at instead
          const reason = gone ? (other === undefined ? "target_gone" : "fallback_shot") : !answered ? "no_answer" : !order ? "no_order" : "ok";
          last = { turn: T.key, level, arrived: !!order?.stops, fired: !move && (!gone || other !== undefined), weapon: fired, reason };
          if (!move && order && last.fired) last.target = other ?? order.target;
          if (other !== undefined) Object.assign(last, { asked: { weapon: order.weapon, target: order.target }, why: "gone" });
          if (move) last.move = true;
          if (order?.hide && !move) last.hid = last.fired;   // it runs for the flag after a shot, and gets there
          if (order?.stops) {
            last.stops = order.stops.map(() => true);
            // The crate of lying(): walked onto, it is taken, and only now is it said what was in it.
            if (order.stops.some(([x, , z]) => Math.hypot(x + 180, z - 40) <= 30)) {
              Object.assign(last, { crates: 1, gained: [{ id: "kWeaponHolyHandGrenade", name: title("kWeaponHolyHandGrenade"), count: 1 }] });
            }
          }
          if (game.peopleMax) last.team = T.team;
          results[T.team] = last;
          game.results.push(last);
          cur.phase = "done";
          publishTurn();
          publish("mod.mentat.remote", lua({ kind: "result", ...last }));
        });
      }, 100);
      timers.push(waiting);
    });
  }

  // ------------------------------------------------------------ local.* (src/local/control.cpp)
  /** Turns local matches on. `starts` and `ends` are what was asked for; `startMs`: how long the game takes to load. */
  game.startLocal = (patch = {}) => {
    game.local = {
      starts: [], ends: [], startMs: 1500, code: "", ours: false, played: false, seq: 0, op: undefined,
      modes: [{ id: "vanilla/FE.Scheme.Standard", title: "Standard", blurb: "" }, { id: "demo.duel/duel", title: "Long Duel", blurb: "More health and no mines." }],
      left: [{ title: "Sandworms", why: "Each team gets one clock for the whole match, and it runs while you plan your turn on the phone." }],
      maps: [{ id: "Multi.DinerMight", title: "Diner Might", mod: false }, { id: "Multi.Castle", title: "Happy Castle", mod: false }, { id: "pack.dunes", title: "The Dunes", mod: true }],
      ...patch,
    };
  };
  const localMatch = () => (inMatch ? `1-${serial}` : "");
  const localStatus = () => ({ v: 1, state: inMatch ? "match" : "menu", match: localMatch(), ours: inMatch && game.local.ours, online: !!game.online, played: game.local.played, op: game.local.op });
  const localCall = (name, p) => {
    const l = game.local, bad = (code) => ({ code });
    const op = (what, ms, done) => {
      l.op = { name: what, seq: ++l.seq, pending: true };
      const mine = l.op;
      setTimeout(() => { mine.pending = false; done(); }, ms);
      return localStatus();
    };
    if (name === "options") return { v: 1, ready: !l.code, code: l.code, modes: l.modes, left: l.left, maps: l.maps, wormsMax: 8, wormsTotal: 16, ...(game.peopleMax ? { peopleMax: game.peopleMax } : {}) };
    if (name === "status") return localStatus();
    if (l.op?.pending) return bad("busy");
    if (name === "end") {
      if (!inMatch || p.match !== localMatch()) return bad("changed");
      l.ends.push(p);
      return op("end", 800, () => { game.endMatch(); l.played ||= l.ours; l.ours = false; });
    }
    if (name !== "start") return null;
    if (l.code) return bad(l.code);
    if (p.mode && !l.modes.some((m) => m.id === p.mode)) return bad("bad_mode");
    if (p.map && !l.maps.some((m) => m.id === p.map)) return bad("bad_map");
    const people = game.peopleMax ? p.people?.length ?? 1 : 1;
    if (people > game.peopleMax && game.peopleMax || people + p.opponents > 4 || people + p.opponents < 2) return bad("bad_request");
    if (people > most) throw new Error("the fake has two teams");
    if (inMatch && p.replace === undefined) return bad("in_match");
    if (inMatch && p.replace !== localMatch()) return bad("changed");
    l.starts.push(p);
    if (inMatch) game.endMatch();
    return op("start", l.startMs, () => { l.ours = true; game.startMatch(people, p.opponents); game.nextTurn(); });
  };

  /** `people`: how many of the teams, from the first, are played from a phone. */
  game.startMatch = (people = 1, opponents = 1) => {
    clearTimers();
    const n = most > 2 ? people + opponents : 2;
    TEAMS = ALL_TEAMS.slice(0, n);
    WORMS = ALL_WORMS.filter((w) => w[1] < n);
    phones = TEAMS.slice(0, people).map((t) => t.slot);
    results = {};
    inMatch = true;
    serial++;
    game.land = newLand();
    cur = last = null;
    pending = {};
    turnsStarted = 0;
    playStarted = 0;
  };
  /** The next turn of the match: the teams take turns, the first phone's team first. */
  game.nextTurn = ({ length = 120_000, actMs = 2500 } = {}) => {
    clearTimers();
    turnMs = length;
    playStarted = 0;
    const index = ++turnsStarted;
    const team = (index - 1) % TEAMS.length, yours = phones.includes(team);
    cur = { key: `${serial}:${index}`, index, team, worm: team * 4, yours, phase: yours ? "ordering" : "waiting" };
    game.turns.set(cur.key, team);
    if (yours) playPhoneTurn(cur, actMs);
    else {
      publishTurn();
      later(500, () => { playStarted = Date.now(); });
    }
  };
  game.turn = () => cur;
  game.serial = () => serial;
  game.inMatch = () => inMatch;
  // ------------------------------------------------------------ the `entities` and `explosions` channels
  const vec = (x, y, z) => ({ x, y, z });
  const entity = (handle, kind, label, pos, at) => ({ handle, object: 1, vtable: 1, kind, type: `${kind}LogicEntity`, label, pos, vel: vec(0, 0, 0), ...(at ? { at } : {}) });
  let shell = null, blasts = 0;
  /** A crate and a mine lie about for the whole match, as the game lists them. */
  const lying = () => [
    { ...entity(101, "Crate", "", vec(-180, 130, 40)), contents: "kWeaponHolyHandGrenade" },
    entity(102, "Projectile", "Landmine", vec(120, 90, 190), vec(120, 90, 190)),
    entity(103, "Projectile", "Grenade", vec(0, -200, 0), vec(0, -200, 0)),   // sunk: not on anyone's screen
  ];
  const publishThings = () => inMatch && publish("entities", shell ? [...lying(), shell] : lying());
  /** A shell flies from one point to another over `ms`, high in the middle, and blows up. */
  game.fire = ({ from = [-420, 80, -180], to = [280, 60, -80], ms = 2000, radius = 90 } = {}) => {
    const t0 = Date.now();
    const fly = setInterval(() => {
      const f = Math.min(1, (Date.now() - t0) / ms), at = from.map((a, i) => a + (to[i] - a) * f);
      shell = entity(200, "Projectile", "Bazooka", vec(...from), vec(at[0], at[1] + 300 * f * (1 - f), at[2]));
      if (f < 1) return;
      clearInterval(fly);
      shell = null;
      publish("explosions", [{ n: ++blasts, pos: vec(...to), radius }]);
    }, 100);
    timers.push(fly);
  };

  game.endMatch = () => {
    shell = null;
    clearTimers();
    inMatch = false;
    cur = last = null;
    pending = {};
  };

  // ------------------------------------------------------------ the Oasis protocol
  const server = createServer((req, res) => res.writeHead(404).end());
  server.on("upgrade", (req, socket) => {
    if (!req.url.startsWith("/ws?") || !req.url.includes("k=test-token")) return socket.destroy();
    const accept = createHash("sha1").update(`${req.headers["sec-websocket-key"]}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest("base64");
    socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
    socket.subs = new Set();
    socket.page = "origin" in req.headers;
    clients.add(socket);
    socket.on("error", () => {});
    socket.on("close", () => clients.delete(socket));
    socket.on("data", reader(socket, (text) => {
      const m = JSON.parse(text);
      if (m.t === "hello") socket.phone = !socket.page && m.client === "melange-phone";
      if (m.t === "hello") return send(socket, { t: "welcome", proto: 1, build: "fake", server: "game" });
      if (m.t === "sub") {
        socket.subs.add(m.ch);
        return game.subs.add(m.ch);
      }
      if (m.t !== "call") return;
      game.calls.push(`${m.m} ${JSON.stringify(m.p)}`);
      // lobby.* and friends.*, when this game is on a fake Steam; without one they are unknown, as on an older game.
      if (steam?.has(m.m)) return send(socket, { t: "res", id: m.id, r: lua(steam.call(me, m.m, nils(m.p))) });
      if (m.m === "weapons.icons" && game.icons) {
        const { weapons, icons } = game.arsenal, want = nils(m.p).want;
        const r = Array.isArray(want) ? { ready: true, icons: want.filter((h) => icons[h]).map((hash) => ({ hash, png: icons[hash] })) } : { ready: true, weapons };
        return send(socket, { t: "res", id: m.id, r });
      }
      if (game.local && m.m.startsWith("local.")) {
        const r = localCall(m.m.slice(6), nils(m.p));
        if (r) return send(socket, r.code && !("v" in r) ? { t: "err", id: m.id, code: -32000, msg: r.code, data: { code: r.code } } : { t: "res", id: m.id, r });
      }
      if (game.landsraad && m.m.startsWith("mod.landsraad.ai.")) {
        const what = m.m.slice(17);
        // wum.web.phoneMethod: the phone's helper only.
        if (what !== "state" && !socket.phone) return send(socket, { t: "err", id: m.id, code: -32000, msg: "only the phone companion may call this" });
        const r = game.landsraad.call(what, nils(m.p));
        return send(socket, r ? { t: "res", id: m.id, r: lua(r) } : { t: "err", id: m.id, code: -32601, msg: "unknown method" });
      }
      if (game.landsraad && m.m.startsWith("mod.landsraad.presets.")) {
        const what = m.m.slice(22);
        if (what !== "state" && !socket.phone) return send(socket, { t: "err", id: m.id, code: -32000, msg: "only the phone companion may call this" });
        const r = game.landsraad.presetsCall?.(what, nils(m.p));
        return send(socket, r ? { t: "res", id: m.id, r: lua(r) } : { t: "err", id: m.id, code: -32601, msg: "unknown method" });
      }
      const name = m.m.replace(/^mod\.mentat\./, "");
      if (!game.mentat || (name === "terrain" && !game.terrain) || !Object.hasOwn(methods, name) || !m.m.startsWith("mod.mentat.")) {
        return send(socket, { t: "err", id: m.id, code: -32601, msg: "unknown method" });
      }
      const reply = () => send(socket, { t: "res", id: m.id, r: lua(methods[name](nils(m.p))) });
      // A busy game: it gets to the call, and answers it, this much later.
      if (name === "answer" && game.answerDelayMs) later(game.answerDelayMs, reply);
      else reply();
    }));
  });
  await new Promise((ok) => server.listen(0, "127.0.0.1", ok));
  const port = server.address().port;
  const ticking = setInterval(() => { publish("state", snapshot()); publishThings(); }, 200);   // the helper asks for 5 Hz
  game.url = `http://127.0.0.1:${port}/?k=test-token`;
  game.publish = publish;
  /** The game closes; `reopen` starts it again on the same address. */
  game.close = () => {
    for (const c of clients) c.destroy();
    server.close();
  };
  game.reopen = () => new Promise((ok) => server.listen(port, "127.0.0.1", ok));
  game.stop = () => {
    clearTimers();
    clearInterval(ticking);
    game.close();
  };
  return game;
}
