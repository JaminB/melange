// The PC helper's side of the protocol with a scripted match in place of the game. No transport: give it `send`, feed
// it every binary frame. Crypto is the node:crypto reference, not the app's code.
import * as R from "../../../tests/fixtures/phone/reference.mjs";
import { fakeLand } from "./fake-land.mjs";

export const START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
export const START_MOVES = [..."abcdefgh"].flatMap((f) => [`${f}2${f}3`, `${f}2${f}4`]).concat(["b1a3", "b1c3", "g1f3", "g1h3"]);
export const PROMO_FEN = "8/4P1k1/8/8/8/8/6K1/8 w - - 0 1";
export const PROMO_MOVES = ["g2f1", "g2g1", "g2h1", "g2f2", "g2h2", "g2f3", "g2g3", "g2h3", "e7e8q", "e7e8r", "e7e8b", "e7e8n"];

const WORMS = [
  [0, 0, "Paul", [-42, 8, -18], 100], [1, 0, "Chani", [-25, 5, 30], 75], [2, 0, "Stilgar", [-8, 12, -34], 60],
  [4, 1, "Rabban", [28, 6, -8], 100], [5, 1, "Feyd", [44, 9, 26], 45],
].map(([id, team, name, pos, hp]) => ({ id, team, name, pos, hp, active: id === 0 }));

const OPTIONS = {
  worm: 0,
  ready: true,
  weapons: [
    { id: "bazooka", name: "Bazooka", ammo: -1, targets: [4, 5], here: [4, 5] },
    { id: "shotgun", name: "Shotgun", ammo: 2, targets: [4, 5], here: [4] },
    { id: "holy", name: "Holy Hand Grenade", ammo: 1, targets: [], here: [] },
  ],
};

/** The same from a PC that finds shots by itself (protocol section 5): with what is known once its search is done. */
export const FINDS = {
  worm: 0,
  ready: true,
  finds: true,
  searched: true,
  weapons: [
    { id: "axe", name: "Battle Axe", ammo: 2, targets: [4, 5], here: [], walk: [], walkLevel: [], none: [4, 5] },
    { id: "bat", name: "Baseball Bat", ammo: 1, targets: [4, 5], here: [], walk: [4], walkLevel: [3], none: [5] },
    { id: "bazooka", name: "Bazooka", ammo: -1, targets: [4, 5], here: [4], walk: [5], walkLevel: [1], none: [] },
    { id: "holy", name: "Holy Hand Grenade", ammo: 1, targets: [4, 5], here: [], walk: [4, 5], walkLevel: [1, 1], none: [] },
    { id: "shotgun", name: "Shotgun", ammo: 2, targets: [4, 5], here: [4], walk: [], walkLevel: [], none: [5] },
  ],
};

/** What a guest may ask for (protocol section 15), of the messages that are acked. */
const GUESTS = new Set(["order", "answer", "warmup", "warmup.answer", "seat.name", "seat.leave", "seat.wish", "seat.ready", "chat.send"]);
/** And one at the door, not let in yet. */
const WAITING = new Set(["seat.name", "seat.leave"]);

/**
 * `door`: the door of a party (protocol section 15): any number of phones with the one secret, none of them kept; it reads only
 * their hello and calls `h.onKnock(device, say)`. `device`: a guest who came by the door, known here from the start.
 */
/** The fake PC's clock runs this far from the phone's: an answer's `at` must be in it. */
export const PC_CLOCK = -1_000_000_000;

export function createHelper({ send, log = () => {}, now = () => Date.now(), secretLifeMs = 300_000, actMs = 1500, direct = false, stops = 3, hide = true, rejoin = null, identity = R.keypair(), guest = false, door = false, device: own = null }) {
  const secret = R.random(16);
  const born = now();
  const devices = new Set(own ? [own] : []);
  let ownJoinDue = null;   // the phone just paired: its own J, for `rejoin` once it has sent a message (protocol section 1)
  const acks = new Map();   // id -> the ack first given
  let secretUsed = false, actTimer;
  const land = fakeLand({ half: 60, relief: 9, worms: WORMS.map((w) => ({ name: w.name, x: w.pos[0], y: w.pos[1], z: w.pos[2] })) });
  // One secure channel per path (section 8); app messages go out on `active`.
  const path = (out) => ({ send: out, keys: null, sent: 0, received: 0n });
  const relay = path(send);
  let active = relay;

  const h = {
    identity,
    secret,
    received: [],      // every app message from the phone, decrypted
    hellos: [],
    orders: [],
    answers: [],
    game: "match",
    controller: true,
    turnNo: 1,
    phase: "ordering",
    yours: true,
    turnStarted: now(),
    graded: null,
    result: null,
    dropAcks: false,   // a test sets this to lose replies
    deaf: false,       // and this to lose Table talk on its way to the PC
    options: OPTIONS,  // a test may have FINDS here, and what the next attack comes to
    came: null,
    loot: null,        // what the next walk brings in: {crates, health, gained}
    serial: 1,
    worms: WORMS.map((w) => ({ ...w })),
    teams: [{ id: 0, name: "Fremen", colour: 0, active: true }, { id: 1, name: "Harkonnen", colour: 1, active: true }],
    team: 0,           // the one this phone plays; null: it only watches
    plain: false,      // the first puzzle in every turn
    // Several phones at one PC (protocol section 15): what this end says first on a sync, what it does with the messages
    // the rest of this file knows nothing of (true: taken), and who is told of a pairing and of the turn going on.
    first: null, handle: null, onPaired: null, onPhase: null,
    waiting: false,    // a guest at the door: told `guest` and nothing else
    onKnock: null,
  };
  const turnKey = () => `${h.serial}:${h.turnNo}`;
  const promo = () => h.turnNo >= 3 && !h.plain;
  const puzzle = () => (promo() ? { puzzle: "promo", fen: PROMO_FEN, moves: PROMO_MOVES } : { puzzle: "start", fen: START_FEN, moves: START_MOVES });
  const msLeft = () => Math.max(0, 95_000 - (now() - h.turnStarted));

  const pushOn = (p, message) => {
    if (p.keys) p.send(R.seal(p.keys.kH2P, ++p.sent, JSON.stringify(message)));
  };
  h.push = (message) => pushOn(active, message);
  h.pushRelay = (message) => pushOn(relay, message);
  const status = () => h.push({ type: "status", game: h.game, controller: h.controller, ...(direct ? { direct: true } : {}) });
  const turn = () => h.push({ type: "turn", turn: turnKey(), phase: h.phase, yours: h.yours, msLeft: msLeft() });
  // As the real helper: the game has options on the phone's own turn only, and the last ones are sent again after that.
  let optionsTurn = turnKey();
  const options = () => {
    if (h.yours) optionsTurn = turnKey();
    h.push({ type: "options", turn: optionsTurn, ...h.options, ...(stops ? { stops } : {}), ...(stops && hide ? { hide: true } : {}) });
  };
  h.sendOptions = options;
  const sendPuzzle = () => h.push({ type: "puzzle", turn: turnKey(), ...puzzle(), msLeft: msLeft() - 25_000 });
  const state = () => h.push({
    type: "state",
    teams: h.teams.map((t) => ({ ...t, yours: t.id === h.team })),
    worms: h.worms, water: 1.5, wind: { speed: 0.6, dir: 0.8 },
  });

  /** A worm's hp changes, as the game's state channel would show it. */
  h.hurt = (id, hp) => {
    h.worms.find((w) => w.id === id).hp = hp;
    state();
  };
  const terrain = (have) => h.push({ type: "terrain", map: "1:1", ...land.since(have) });
  h.land = land;
  /** Shells, mines and crates on the map. */
  h.things = (items) => h.push({ type: "things", items });
  /** A worm walks: the next `state` has it at (x, z). */
  h.moveWorm = (id, x, z) => {
    const w = h.worms.find((v) => v.id === id);
    w.pos = [x, w.pos[1], z];
    state();
  };
  /** A shell lands: the changed rows go out, as the helper sends them. */
  h.crater = (x, z, r) => {
    const had = land.rev;
    land.crater(x, z, r);
    terrain(had);
  };

  /** A turn as several phones see it: everybody is told whose it is not, and only its own phone gets the orders. */
  h.begin = (patch) => {
    Object.assign(h, patch, { turnStarted: now() });
    if (h.yours) Object.assign(h, { graded: null, result: null });
    state();
    turn();
    if (h.yours) { options(); sendPuzzle(); }
  };
  h.sendTurn = turn;

  h.sync = () => {
    h.first?.();
    if (h.waiting) return;
    status();
    if (h.game !== "match" || !h.controller) return;
    state();
    terrain(0);
    turn();
    if (h.yours || h.hadTurn !== false) options();
    if (h.yours && h.graded?.turn !== turnKey()) sendPuzzle();
    if (h.graded) h.push({ type: "graded", ...h.graded });
    if (h.result) h.push({ type: "result", ...h.result });
    if (h.chat) h.push({ type: "chat", ...h.chat });
  };

  // Table talk (protocol section 11), as the helper keeps it: null until a friend is at the table.
  h.chat = null;
  h.chatN = 0;
  const said = [];
  /** A friend at the table says something. */
  h.chatFrom = (from, name, item, seat = 1) => {
    h.chat ??= { table: "t1", peers: 1, items: [] };
    h.chat.items = [...h.chat.items, { n: ++h.chatN, from, seat, name, ...item }].slice(-30);
    h.push({ type: "chat", ...h.chat });
  };
  /** The PC moves to another table, with the same friend at it: it starts empty, under a new name. */
  h.newTable = () => {
    h.chat = { table: `t${Number(h.chat?.table.slice(1) ?? 0) + 1}`, peers: 1, items: [] };
    h.push({ type: "chat", ...h.chat });
  };
  function chatSend(m) {
    if (m.table && m.table !== (h.chat?.table ?? "")) return ack(m.id, false, "moved", "");
    if (!h.chat?.peers) return ack(m.id, false, "nobody", "");
    const t = now();
    while (said.length && t - said[0] >= 10_000) said.shift();
    if (said.length >= 5) return ack(m.id, false, "rate", "");
    said.push(t);
    h.chat.items = [...h.chat.items, { n: ++h.chatN, from: 0, seat: 0, name: "", k: m.k, ...(m.k === "line" ? { l: m.l } : { x: m.x }) }].slice(-30);
    ack(m.id, true, "ok", "");
    h.push({ type: "chat", ...h.chat });
  }

  h.setGame = (game, controller = h.controller) => {
    h.game = game;
    h.controller = controller;
    status();
  };

  /** Starts the next turn; odd turns are the phone team's. */
  h.nextTurn = () => {
    h.turnNo++;
    h.yours = h.turnNo % 2 === 1;
    h.phase = h.yours ? "ordering" : "waiting";
    h.turnStarted = now();
    turn();
    if (h.yours) {
      options();
      sendPuzzle();
    }
  };

  function hello(frame, p) {
    const m = JSON.parse(frame.subarray(1).toString("utf8"));
    h.hellos.push(m);
    if (p === relay) active = relay;
    const refuse = (error) => p.send(R.helloFrame({ v: 1, error }));
    if (m.v !== 1) return refuse("version");
    const device = R.unb64(m.device), eph = R.unb64(m.eph), nonce = R.unb64(m.nonce);
    if (!devices.has(m.device)) {
      if (!m.pair || !R.pairMac(secret, device, eph, nonce).equals(R.unb64(m.pair))) return refuse("unpaired");
      if ((secretUsed && !door) || now() - born > secretLifeMs) return refuse("expired");
      if (!door) {
        secretUsed = true;
        devices.add(m.device);
        ownJoinDue = R.pairedJoin(identity, device);
        log("paired a phone");
        h.onPaired?.(m.device);
      }
    }
    const mine = R.keypair(), myNonce = R.random(16);
    p.keys = R.deriveKeys(R.ecdh(mine, eph), R.ecdh(identity, device), nonce, myNonce);
    p.sent = 0;
    p.received = 0n;
    p.send(R.helloFrame({ v: 1, eph: R.b64(mine.pub), nonce: R.b64(myNonce), confirm: R.b64(R.confirmMac(p.keys.kH2P, device, eph, mine.pub)) }));
    const { keys } = p;
    if (door) h.onKnock?.(m.device, (answer) => { if (p.keys === keys) pushOn(p, { type: "door", ...answer }); });   // only while it is still that phone's
  }

  function ack(id, ok, code, message) {
    const reply = { type: "ack", re: id, ok, code, message };
    acks.set(id, reply);
    if (!h.dropAcks) h.push(reply);
    return ok;
  }

  function order(m) {
    if (h.refuseOrder) {   // a passing refusal, once (the game not ready yet)
      const code = h.refuseOrder;
      h.refuseOrder = null;
      h.refused = (h.refused ?? 0) + 1;
      return ack(m.id, false, code, "Not yet.");
    }
    if (m.turn !== turnKey() && m.turn !== "next") return ack(m.id, false, "stale_turn", "That turn is over.");
    if ((m.stops?.length ?? 0) > stops) return ack(m.id, false, "bad_request", "Too many stops.");
    if (m.hide !== undefined && (!hide || !Array.isArray(m.hide) || m.hide.length !== 3)) return ack(m.id, false, "bad_request", "No such hiding place.");
    if (m.fire === false) {
      if (!m.stops?.length) return ack(m.id, false, "bad_request", "Nowhere to go.");
    } else {
      const w = h.options.weapons.find((x) => x.id === m.weapon);
      if (!w) return ack(m.id, false, "bad_weapon", "That weapon is not available.");
      if (!w.targets.includes(m.target)) return ack(m.id, false, "bad_target", "That target is not available.");
    }
    h.orders.push(m);
    log(`order: ${m.weapon} at worm ${m.target}, walk to ${JSON.stringify(m.dest)}, turn ${m.turn}`);
    ack(m.id, true, "ok", "Order received.");
  }

  function answer(m) {
    if (m.turn !== turnKey()) return ack(m.id, false, "stale_turn", "That turn is over.");
    if (h.graded?.turn === m.turn) return ack(m.id, false, "duplicate", "");
    if (!puzzle().moves.includes(m.uci)) return ack(m.id, false, "bad_level", "That move is not possible.");
    h.answers.push(m);
    h.orderAtAnswer = h.orders.at(-1);
    log(`answer: ${m.uci}`);
    ack(m.id, true, "ok", "Move received.");
    const level = h.level ?? (["e2e4", "d2d4", "e7e8q"].includes(m.uci) ? 6 : 3);
    const best = promo() ? "e7e8q" : "e2e4";
    // As the real helper: the best move and the points given up come with the grade, unless a test plays an older PC.
    h.graded = { turn: m.turn, level, ...(h.noReveal ? {} : { best, gave: m.uci === best ? 0 : 12 }) };
    h.push({ type: "graded", ...h.graded });
    h.phase = "acting";
    turn();
    h.onPhase?.("acting");
    actTimer = setTimeout(() => {
      const order = h.orders.at(-1), move = order?.fire === false;
      h.result = { turn: m.turn, level, arrived: true, fired: !move, weapon: move ? null : order?.weapon ?? "bazooka", reason: order ? "ok" : "no_order",
        ...(move ? { move } : {}), ...(order?.stops?.length ? { stops: order.stops.map(() => true) } : {}), ...(order?.hide && !move ? { hid: true } : {}),
        ...h.loot, ...h.came };
      h.phase = "done";
      h.push({ type: "result", ...h.result });
      turn();
      h.onResult?.();
    }, actMs);
  }

  // Warm-ups (protocol section 7). `noWarmup`: an older PC that has never heard of them (no answer at all);
  // `warmBusy`: the phone's own puzzle is open.
  h.warmups = [];
  h.warmAnswers = [];
  function warmup(m) {
    h.warmups.push(m);
    if (h.noWarmup) return;
    if (h.warmBusy) return ack(m.id, false, "not_now", "That can't be done right now.");
    ack(m.id, true, "ok", "Got it.");
    h.push({ type: "warmup", re: m.id, puzzle: `w${h.warmups.length}`, fen: START_FEN, moves: START_MOVES });
  }
  function warmAnswer(m) {
    if (!START_MOVES.includes(m.uci)) return ack(m.id, false, "bad_move", "That move isn't possible in this position.");
    h.warmAnswers.push(m);
    ack(m.id, true, "ok", "Got it.");
    h.push({ type: "warmup.graded", puzzle: m.puzzle, level: m.uci === "e2e4" ? 6 : 3, best: "e2e4", gave: m.uci === "e2e4" ? 0 : 12 });
  }

  h.receive = (frame) => receive(frame, relay);
  /** A direct channel whose frames to the phone go to `out`: returns what takes the phone's. */
  h.directPath = (out) => {
    const p = path(out);
    return (frame) => receive(frame, p);
  };

  function receive(frame, p) {
    const buf = Buffer.from(frame);
    if (buf[0] === 1) return hello(buf, p);
    if (!p.keys || door) return;
    let got;
    try { got = R.open(p.keys.kP2H, buf); } catch { return; }
    if (got.counter <= p.received) return;
    p.received = got.counter;
    const m = JSON.parse(got.plaintext.toString("utf8"));
    if (h.deaf && m.type === "chat.send") return;
    h.received.push({ ...m, on: p === relay ? "relay" : "direct" });
    if (p !== relay) active = p;
    if (ownJoinDue && rejoin) {
      const j = ownJoinDue;
      ownJoinDue = null;
      queueMicrotask(() => rejoin(j));   // after this message is answered
    }
    if (m.type === "ping") return pushOn(p, { type: "pong", t: m.t, pc: now() + PC_CLOCK });
    if (h.waiting && /^(rtc\.|video)/.test(m.type)) return;
    if (m.type === "rtc.offer") return h.pushRelay({ type: "rtc.answer", n: m.n, sdp: "answer" });
    if (m.type === "rtc.leave") return void (active = relay);
    if (m.type === "sync") return h.sync();
    if (!m.id) return;
    if (acks.has(m.id)) return h.dropAcks ? undefined : h.push(acks.get(m.id));
    if (guest && !(h.waiting ? WAITING : GUESTS).has(m.type)) return ack(m.id, false, "not_allowed", "");
    if (h.handle?.(m, (ok, code = "ok") => ack(m.id, ok, code, ""))) return;
    if (m.type === "order") order(m);
    else if (m.type === "answer") answer(m);
    else if (m.type === "warmup") warmup(m);
    else if (m.type === "warmup.answer") warmAnswer(m);
    else if (m.type === "chat.send") chatSend(m);
  }

  h.stop = () => clearTimeout(actTimer);
  return h;
}
