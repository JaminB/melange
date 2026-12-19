// Plays the PC helper through a relay so a full turn can be tried with no game.
//
//   node web/phone/test/fake-helper.mjs
//       starts a local relay (needs `npm ci --ignore-scripts` in relay/), serves a build of the app made for it
//       (.\web\phone\build.ps1 -Relay ws://127.0.0.1:8787) and prints the link to open in a browser on this PC.
//   node web/phone/test/fake-helper.mjs --relay ws://127.0.0.1:8787 --app http://127.0.0.1:8788
//       uses a relay and app that are already running.
// Options: --port <relay port> --app-port <n> --dist <folder>
import { createReadStream, existsSync, statSync } from "node:fs";
import { createServer } from "node:http";
import { dirname, extname, join, normalize, sep } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import qrcode from "qrcode-generator";
import * as R from "../../../tests/fixtures/phone/reference.mjs";
import { createHelper } from "./helper-core.mjs";

const TYPES = { ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css", ".png": "image/png",
  ".webmanifest": "application/manifest+json", ".txt": "text/plain" };

export function serve(root, port = 0) {
  const server = createServer((req, res) => {
    let path = normalize(join(root, decodeURIComponent(new URL(req.url, "http://x").pathname)));
    if (!path.startsWith(normalize(root) + sep) && path !== normalize(root)) return res.writeHead(403).end();
    if (existsSync(path) && statSync(path).isDirectory()) path = join(path, "index.html");
    if (!existsSync(path)) return res.writeHead(404).end();
    res.writeHead(200, { "content-type": TYPES[extname(path)] ?? "application/octet-stream", "cache-control": "no-cache" });
    createReadStream(path).pipe(res);
  });
  return new Promise((ok) => server.listen(port, "127.0.0.1", () => ok({
    url: `http://127.0.0.1:${server.address().port}`,
    close: () => { server.closeAllConnections(); server.close(); },
  })));
}

/** A host in the relay running the scripted match. */
export async function startFakeHelper({ relay, appUrl, log = () => {}, online = () => {}, ...options }) {
  const room = R.b64(R.random(16)), H = R.b64(R.random(32)), linkJ = R.random(16);
  // A guest who came by the door has no link: their own J is good from the start.
  const ownJ = options.device ? R.pairedJoin(options.identity, R.unb64(options.device)) : null;
  let ws = null, stopped = false, delay = 1000, retry, J = ownJ ?? linkJ;
  // Like the PC: once the paired phone has spoken, the link's J is shut out and the phone's own one joins.
  const rejoin = (own) => { J = own; log("joining with the phone's own J"); void connect(); };
  const helper = createHelper({ ...options, log, rejoin, send: (frame) => { if (ws?.readyState === 1) ws.send(frame); } });

  const connect = () => new Promise((joined) => {
    clearTimeout(retry);
    stopped = false;
    const socket = new WebSocket(`${relay}/r/${room}`);
    ws = socket;
    socket.binaryType = "arraybuffer";
    socket.onopen = () => socket.send(JSON.stringify({ t: "join", v: 1, role: "host", token: H, joinHash: R.b64(R.sha256(J)) }));
    socket.onmessage = (e) => {
      if (typeof e.data !== "string") return helper.receive(new Uint8Array(e.data));
      if (e.data === "pong") return;
      const m = JSON.parse(e.data);
      if (m.t === "joined") { delay = 1000; joined(); online(m.peer === true); }
      if (m.t === "peer") { log(`phone ${m.online ? "online" : "offline"}`); online(m.online === true); }
      if (m.t === "error") log(`relay error: ${m.code}`);
    };
    socket.onclose = () => {
      if (stopped || ws !== socket) return;
      retry = setTimeout(connect, delay);
      delay = Math.min(delay * 2, 30_000);
    };
    socket.onerror = () => {};
  });

  helper.disconnect = () => { stopped = true; clearTimeout(retry); ws?.close(); ws = null; };
  helper.reconnect = connect;
  helper.notify = () => ws?.send('{"t":"notify"}');   // as the helper does when a turn begins
  const stopCore = helper.stop;
  helper.stop = () => { helper.disconnect(); stopCore(); };
  helper.room = room;
  helper.link = `${appUrl}/#p=${options.door ? 3 : options.guest ? 2 : 1}&r=${room}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(linkJ)}${options.guest || options.door ? "&g=1" : ""}`;
  /** Shuts the phone out of the room, as the PC does with one that is forgotten. */
  helper.revoke = () => { J = R.random(16); return connect(); };
  await connect();
  return helper;
}

const QR_ROWS = (text) => {
  const qr = qrcode(0, "M");
  qr.addData(text);
  qr.make();
  const n = qr.getModuleCount();
  return Array.from({ length: n }, (_, r) => Array.from({ length: n }, (_, c) => (qr.isDark(r, c) ? "1" : "0")).join(""));
};
const DOOR_MS = 12 * 3_600_000;
/** What the PC with the table can play. */
const OPTIONS = { wormsMax: 8, wormsTotal: 16, modes: [{ id: "std", title: "Standard", blurb: "" }], left: [], maps: [{ id: "a", title: "Diner Might", mod: false }] };
const TEAMS = ["Fremen", "Harkonnen", "Corrino", "Ordos"], SPOTS = [[-42, 8, -18], [28, 6, -8], [-25, 5, 30], [44, 9, 26]];

/**
 * One PC with several phones (protocol section 15): the owner's helper, a helper with a room of its own for each guest, and
 * one scripted match they all see. `next()` gives the turn to the next team; everything else the phones do themselves.
 *
 * The party's door is a real one at the relay. `t.knocks`: who is at it; `t.deals`: every `table.deal` taken; `t.table()`: what
 * a guest is told of the table; `t.closeDoor("tries" | "time")`: it closes by itself. `t.loadMs`: how long a match takes to
 * load ("Here we go!"); `t.failLoad`: then it fails with this note. `t.colours`: those of the teams of the next match. `old`: a helper from before all that. `lobby`: this PC
 * also has lobbies (section 11), with links; `t.joins`: the lobbies it was sent to.
 *
 * The party's chat ("The party's chat"): `t.say(g, item)`: somebody with no browser says something (no `g`: the owner); `t.chat(g)`:
 * what they are told of it. The chat of the owner's lobby is `t.owner.chatFrom`, as everywhere.
 */
export async function startTable({ relay, appUrl, log = () => {}, actMs = 1200, codeMs = 300_000, old = false, lobby = false }) {
  const t = { slowMs: 0, codeMs, clings: false /* a PC that keeps the room of a guest who left */, starts: [], guests: [], invites: 0, match: null, can: true, serial: 0,
    knocks: [], deals: [], joins: [], loadMs: 0, failLoad: "", noOptions: false /* it does not know its maps yet */, starting: null, note: "", forged: null /* a PC that lies to its guests about the party's link */ };
  let invite = null, seat = 0, played = false, asked = "", door = null, closed = "", dealN = 0, dealt = { cards: [], pick: -1, out: [] };
  const resting = () => Math.max(0, Math.ceil(((door?.restUntil ?? 0) - Date.now()) / 1000));
  const code = (h) => ({ link: h.link, qr: QR_ROWS(h.link) });
  const label = (g) => g.name || `Player ${g.seat + 1}`;
  const seats = () => ({ type: "seats", can: t.can, max: 3,
    list: t.guests.map((g) => ({ seat: g.seat, name: g.name, label: label(g), online: g.online, playing: !!t.match && g.helper.team !== null, ...(old ? {} : { ready: g.ready, wish: g.wish }) })),
    ...(old ? {} : { doors: true }),
    ...(door ? { party: { ...code(door.helper), msLeft: Math.max(0, door.until - Date.now()), knocks: t.knocks.map((g) => ({ seat: g.seat, name: g.name, label: g.name, online: g.online })), ...(resting() ? { rest: resting() } : {}) } } : closed ? { party: { closed } } : {}),
    ...(invite ? { code: { ...code(invite.helper), msLeft: Math.max(0, invite.until - Date.now()) } } : {}) });
  const local = () => ({ type: "local", available: true, state: t.match ? "match" : t.starting ? "starting" : "menu", match: t.match ? `${t.serial}-1` : "", ours: !!t.match, online: false, played, note: t.note });
  const guestSays = (g) => ({ type: "guest", seat: g.seat, name: g.name, label: label(g), playing: !!t.match && g.helper.team !== null, match: !!t.match, ...(g.helper.waiting ? { waiting: true } : {}) });
  const titles = (c) => ({ map: OPTIONS.maps.find((m) => m.id === c.map)?.title ?? "", mode: c.mode && c.mode !== OPTIONS.modes[0].id ? OPTIONS.modes.find((m) => m.id === c.mode)?.title ?? "" : "", worms: c.worms, opponents: c.opponents });
  /** As guest `me` is told it. */
  t.table = (me = t.guests[0]) => ({ type: "table",
    people: [{ label: "", host: true, you: false, online: true, ready: false, plays: true, wish: -1 },
      ...t.guests.map((g) => ({ label: label(g), host: false, you: g === me, online: g.online, ready: g.ready, wish: g.wish,
        plays: t.match ? g.helper.team !== null : t.starting ? t.starting.guests.includes(g.seat) : g.online && !dealt.out.includes(g.seat) }))],
    max: 4, n: dealN, deal: dealt.cards.map(titles), pick: dealt.pick, state: t.starting ? "starting" : "open",
    ...(t.starting ? { match: titles(t.starting) } : {}), ...(door ? { party: t.forged ?? code(door.helper) } : {}) });
  t.tell = () => {
    t.owner.push(seats());
    t.owner.push(local());
    for (const g of t.guests) { g.helper.push(guestSays(g)); if (!old) g.helper.push(t.table(g)); }
    for (const g of t.knocks) g.helper.push(guestSays(g));
    tellChat();
  };

  // The party's chat. `talk`: the table, from the first guest who is let in until nobody is left in the list.
  let talk = null, talkN = 0, tables = 0;
  const OWNER = { key: "owner" }, key = (g) => g.device || `seat-${g.seat}`;
  const inLobby = () => t.lobby.state !== "none";
  /** Who is in, as the list is now: a number for each device, which it keeps at this table. */
  function people() {
    if (old) return;
    if (!t.guests.length) return void (talk = null);
    talk ??= { table: `party-${++tables}-${R.b64(R.random(6))}`, items: [], all: new Map([["owner", { from: 1_000_001, name: "", in: true, since: 0, said: [] }]]) };
    for (const [k, p] of talk.all) if (k !== "owner" && !t.guests.some((g) => key(g) === k)) p.in = false;
    for (const g of t.guests) {
      let p = talk.all.get(key(g));
      if (!p) talk.all.set(key(g), p = { from: 1_000_001 + talk.all.size, name: "", in: false, since: 0, said: [] });
      if (!p.in) Object.assign(p, { in: true, since: talkN });   // nothing from before they came in
      p.name = label(g);
    }
  }
  t.chat = (g = OWNER) => {
    people();
    const me = g.key ?? key(g), p = talk?.all.get(me);
    if (me === "owner" && inLobby()) return { type: "chat", table: "", peers: 0, items: [], ...t.owner.chat };
    if (!p?.in || inLobby()) return { type: "chat", table: "", peers: 0, items: [] };
    const seat = (k) => (k === "owner" ? 0 : t.guests.findIndex((x) => key(x) === k) + 1 || -1);
    // The team they play in the match that is on, -1 for none.
    const plays = (k) => (t.match ? { team: seat(k) < 0 ? -1 : t.match.people.indexOf(k === "owner" ? t.owner : t.guests.find((x) => key(x) === k).helper) } : {});
    return { type: "chat", table: talk.table, peers: t.guests.length, items: talk.items.filter((i) => i.n > p.since)
      .map(({ n, who, ...what }) => ({ n, from: who === me ? 0 : talk.all.get(who).from, seat: seat(who), name: talk.all.get(who).name, ...plays(who), ...what })) };
  };
  /** To everybody who is in, when it is not what they were told last. */
  const told = new WeakMap();
  const tellChat = (only) => {
    if (old) return;
    for (const g of only ? [only] : [OWNER, ...t.guests]) {
      const m = t.chat(g), h = g === OWNER ? t.owner : g.helper, text = JSON.stringify(m);
      if (!only && told.get(h) === text) continue;
      told.set(h, text);
      h.push(m);
    }
  };
  function chatSend(g, m, ack) {
    people();
    const me = g.key ?? key(g), p = talk?.all.get(me);
    if (!p?.in || inLobby()) return ack(false, "nobody");
    if (m.table !== talk.table) return ack(false, "moved");
    const x = typeof m.x === "string" ? m.x.replace(/[\u0000-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/g, "").trim() : "";
    if (m.k === "line" ? !/^[a-z0-9-]{1,24}$/.test(m.l) : m.k !== "text" || !x) return ack(false, "bad_request");
    if (m.k === "text" && ([...x].length > 120 || Buffer.byteLength(x) > 400)) return ack(false, "too_long");
    p.said = p.said.filter((at) => Date.now() - at < 10_000);
    if (p.said.length >= 5) return ack(false, "rate");
    p.said.push(Date.now());
    talk.items = [...talk.items, { n: ++talkN, who: me, k: m.k, ...(m.k === "line" ? { l: m.l } : { x }) }].slice(-30);
    ack(true);
    tellChat();
  }
  t.say = (g, item) => { people(); talk.all.get(g ? key(g) : "owner").said = []; chatSend(g ?? OWNER, { table: talk.table, ...item }, (ok, why) => { if (!ok) throw new Error(`not said: ${why}`); }); };
  const all = () => [t.owner, ...t.guests.map((g) => g.helper)];
  const phase = (from) => (p) => { for (const h of all()) if (h !== from) { h.phase = p; h.sendTurn(); } };
  const menu = (h) => Object.assign(h, { game: "menu", controller: false, team: null, yours: false, plain: true, hadTurn: false });

  const drop = async (g) => {
    t.guests = t.guests.filter((x) => x !== g);
    t.knocks = t.knocks.filter((x) => x !== g);
    t.tell();
    await g.helper.revoke();
    setTimeout(g.helper.stop, 500);
  };
  const cancel = () => { invite?.helper.stop(); invite = null; };
  /** Somebody new, by a code or by the door. */
  async function newcomer(options) {
    const g = { seat: ++seat, name: "", online: false, ready: false, wish: -1, device: options.device ?? "", helper: null };
    g.helper = await startFakeHelper({ relay, appUrl, log: (m) => log(`guest ${g.seat}: ${m}`), actMs, guest: true, identity: t.owner.identity, ...options,
      online: (on) => { if (g.online !== on) { g.online = on; if (t.guests.includes(g) || t.knocks.includes(g)) t.tell(); } } });
    menu(g.helper);
    g.helper.first = () => { g.helper.push(guestSays(g)); if (!old && !g.helper.waiting) { g.helper.push(t.table(g)); tellChat(g); } };
    g.helper.onPhase = phase(g.helper);
    g.helper.handle = (m, ack) => {
      if (m.type === "seat.name") { g.name = m.name; ack(true); t.tell(); return true; }
      if (m.type === "seat.leave") { ack(true); if (t.clings) return true; setTimeout(() => void drop(g), 50); return true; }
      if (old) { if (m.type === "chat.send") ack(false, "not_allowed"); return m.type === "chat.send"; }
      if (m.type === "chat.send") { chatSend(g, m, ack); return true; }
      if (m.type === "seat.wish") {
        const ok = m.n === dealN;
        ack(ok, ok ? "ok" : "changed");
        if (ok) { g.wish = m.card; t.tell(); }
        return true;
      }
      if (m.type === "seat.ready") { g.ready = m.ready === true; ack(true); t.tell(); return true; }
      return false;
    };
    return g;
  }

  // The door (protocol section 15): what it answers is a room of the phone's own.
  async function knocked(device, say) {
    const here = door, known = () => [...t.guests, ...t.knocks].find((g) => g.device === device);
    if (!here) return;
    if (known()) return say({ ok: true, r: known().helper.room, wait: known().helper.waiting });
    if (here.no.has(device)) return say({ ok: false, code: "no" });
    if (resting()) return say({ ok: false, code: "full", rest: resting() });
    if (here.making.has(device)) return;
    if (t.knocks.length + here.making.size >= 3 || (t.guests.length >= 3 && t.guests.every((g) => g.online || (t.match && g.helper.team !== null)))) return say({ ok: false, code: "full" });
    if (++here.count > 30) return t.closeDoor("tries");
    here.making.add(device);
    const g = await newcomer({ device });
    here.making.delete(device);
    if (door !== here) return g.helper.stop();
    g.helper.waiting = true;
    t.knocks.push(g);
    log(`knock: ${g.seat}`);
    t.tell();
    say({ ok: true, r: g.helper.room, wait: true });
  }
  async function openDoor() {
    closed = "";
    if (door) return;
    const helper = await startFakeHelper({ relay, appUrl, log: (m) => log(`door: ${m}`), door: true, secretLifeMs: DOOR_MS, identity: t.owner.identity });
    door = { helper, until: Date.now() + DOOR_MS, no: new Set(), making: new Set(), count: 0 };
    helper.onKnock = (device, say) => void knocked(device, say);
  }
  /** The door takes no new phones for so many seconds. */
  t.rest = (seconds) => { door.restUntil = Date.now() + seconds * 1000; t.tell(); setTimeout(t.tell, seconds * 1000 + 50).unref(); };
  /** Somebody at the door makes room for others who wait, and may knock again. */
  t.giveUp = (g) => sendAway(g, "later");
  const sendAway = (g, over) => { g.helper.push({ ...guestSays(g), over }); return drop(g); };
  /** `why`: it closed by itself; "": the owner closed it. */
  t.closeDoor = async (why = "") => {
    const was = door;
    closed = why;
    door = null;
    if (was) {
      for (const g of t.knocks) void sendAway(g, "closed");
      await was.helper.revoke();
      setTimeout(was.helper.stop, 500);
    }
    t.tell();
  };
  function admit(m, ack) {
    const g = t.knocks.find((x) => x.seat === m.seat), room = t.guests.find((x) => x.seat === m.instead);
    if (!g) return ack(false, "bad_seat");
    if (typeof m.label === "string" && m.label !== g.name) return ack(false, "changed");
    if (t.guests.length >= 3) {
      if (!room || room.online || (t.match && room.helper.team !== null)) return ack(false, "full");
      void drop(room);
    }
    ack(true);
    t.knocks = t.knocks.filter((x) => x !== g);
    g.helper.waiting = false;
    t.guests.push(g);
    if (t.guests.length >= 3) cancel();   // everybody is in: no code for one more
    if (t.match) watch(g.helper);
    t.tell();
    g.helper.sync();
  }
  function deal(m, ack) {
    const good = Array.isArray(m.cards) && m.cards.length <= 3 && Number.isInteger(m.pick) && m.pick >= -1 && m.pick < m.cards.length && Array.isArray(m.out) && m.out.length <= 16;
    if (!good) return ack(false, "bad_request");
    if (t.noOptions && m.cards.length) return ack(false, "no_game");
    if (m.cards.some((c) => c.map && !OPTIONS.maps.some((x) => x.id === c.map))) return ack(false, "bad_map");
    if (m.cards.some((c) => c.mode && !OPTIONS.modes.some((x) => x.id === c.mode))) return ack(false, "bad_mode");
    if (JSON.stringify(m.cards) !== JSON.stringify(dealt.cards)) { dealN++; for (const g of t.guests) g.wish = -1; }
    dealt = { cards: m.cards, pick: m.pick, out: m.out };
    t.deals.push(dealt);
    ack(true);
    t.tell();
  }
  async function open(ack) {
    cancel();
    if (!t.can) return ack(false, "old_game");
    if (t.guests.length >= 3) return ack(false, "full");
    t.invites++;
    const g = await newcomer({});
    g.helper.onPaired = (device) => { g.device = device; t.guests.push(g); invite = null; g.online = true; t.tell(); };
    invite = { helper: g.helper, until: Date.now() + t.codeMs };
    ack(true);
    t.owner.push(seats());
    const mine = invite;
    setTimeout(() => { if (invite === mine) { cancel(); t.owner.push(seats()); } }, t.codeMs).unref();
  }
  function start(m, ack) {
    const with_ = (m.guests ?? []).map((n) => t.guests.find((g) => g.seat === n));
    if (with_.some((g) => !g?.online)) return ack(false, "bad_seat");
    const people = [t.owner, ...with_.map((g) => g.helper)], teams = people.length + m.opponents;
    if (teams < 2 || teams > 4) return ack(false, "failed");
    t.starts.push(m);
    ack(true);
    t.note = "";
    if (!t.loadMs) return begin(m, people, with_, teams);
    t.starting = { ...m, guests: m.guests ?? [] };
    t.tell();
    setTimeout(() => {
      t.starting = null;
      if (!t.failLoad) return begin(m, people, with_, teams);
      t.note = t.failLoad;
      t.tell();
    }, t.loadMs);
  }
  const spots = (names) => names.flatMap((name, id) => [0, 1].map((k) => ({ id: id * 4 + k, team: id, name: `${name} ${k + 1}`, pos: [SPOTS[id][0] + k * 12, SPOTS[id][1], SPOTS[id][2] + k * 9], hp: 100, active: false })));
  /** Puts a phone into the match that is on: its own team's, or (one who was let in since) only looking. */
  function watch(h) {
    Object.assign(h, { game: "match", controller: true, serial: t.serial, worms: spots(t.match.teams.map((x) => x.name)), teams: t.match.teams, team: t.match.people.includes(h) ? t.match.people.indexOf(h) : null, graded: null, result: null, hadTurn: false });
  }
  function begin(m, people, with_, teams) {
    for (const g of t.guests) Object.assign(g, { ready: false, wish: -1 });
    t.serial++;
    const names = [TEAMS[0], ...with_.map(label), ...TEAMS.slice(1)].slice(0, teams);
    t.match = { teams: names.map((name, id) => ({ id, name, colour: (t.colours ?? [0, 1, 2, 3])[id], active: true })), people, turn: 0 };
    for (const h of all()) watch(h);
    t.tell();
    t.next();
    for (const h of all()) h.sync();
  }
  /** The turn goes to the next team. */
  t.next = () => {
    const n = ++t.match.turn, team = (n - 1) % t.match.teams.length;
    for (const h of all()) {
      const targets = h.worms.filter((w) => w.team !== team).map((w) => w.id);
      for (const w of h.worms) w.active = w.id === team * 4;
      const yours = h.team === team;
      if (yours) Object.assign(h, { hadTurn: true, options: { worm: team * 4, ready: true, weapons: [{ id: "bazooka", name: "Bazooka", ammo: -1, targets, here: targets }, { id: "shotgun", name: "Shotgun", ammo: 2, targets, here: targets }] } });
      h.begin({ turnNo: n, yours, phase: "ordering" });
    }
  };
  t.hurt = (id, hp) => { for (const h of all()) h.hurt(id, hp); };
  t.end = () => {
    played = true;
    t.match = null;
    for (const h of all()) { menu(h); h.setGame("menu", false); }
    t.tell();
  };
  t.stop = () => { cancel(); door?.helper.stop(); for (const h of [...all(), ...t.knocks.map((g) => g.helper)]) h.stop(); };

  // Lobbies (section 11), as far as links go.
  const LOBBY = "109775241234567890";
  t.lobby = { state: "none", host: false, members: [], note: "" };
  t.sayLobby = (patch = {}) => {
    Object.assign(t.lobby, patch);
    if (t.lobby.state === "none") t.owner.chat = null;   // its chat goes with it, and the party's is back
    tellChat();
    const link = `${appUrl}/#p=4&l=${LOBBY}`;
    t.owner.push({ type: "lobby", available: true, max: 4, ready: false, invites: [], ...t.lobby, ...(old ? {} : { links: true, ...(t.lobby.state === "hosting" ? { link: { link, qr: QR_ROWS(link) } } : {}) }) });
  };
  let joined = "";
  const me = { name: "Jo", ready: true, you: true };
  function lobbies(m, ack) {
    if (m.type === "lobby.host") { ack(true); t.sayLobby({ state: "hosting", host: true, members: [{ ...me, host: true }], note: "" }); }
    else if (m.type === "lobby.leave") { ack(true); t.sayLobby({ state: "none", host: false, members: [], note: "" }); }
    else if (m.type === "lobby.join" && !old) {
      if (t.match || t.starting) return ack(false, "in_match");
      if (t.lobby.state !== "none" && m.lobby === joined) return ack(true, "duplicate");
      if (t.lobby.state !== "none") return ack(false, "busy");
      t.joins.push(joined = m.lobby);
      ack(true);
      t.sayLobby({ state: "starting", host: false, note: "" });
      setTimeout(() => t.sayLobby({ state: "joined", members: [{ name: "Ben", ready: true, you: false, host: true }, { ...me, ready: false, host: false }] }), 300);
    } else return false;
    return true;
  }

  t.owner = await startFakeHelper({ relay, appUrl, log: (m) => log(`owner: ${m}`), actMs });
  menu(t.owner);
  t.owner.onPhase = phase(t.owner);
  t.owner.first = () => {
    t.owner.push(seats());
    t.owner.push(local());
    if (!t.noOptions) t.owner.push({ type: "local.options", ready: true, code: "", ...OPTIONS });
    if (lobby) { t.owner.push({ type: "social", on: false, mail: null, friends: [], blocked: [] }); t.sayLobby(); }
    if (!old) tellChat(OWNER);
  };
  t.owner.handle = (m, ack) => {
    if (m.type === "chat.send" && !old && !(inLobby() && t.owner.chat)) {   // a lobby's goes on to its own (helper-core.mjs)
      if (inLobby()) ack(false, "nobody"); else chatSend(OWNER, m, ack);
    }
    else if (m.type === "seat.invite") {
      if (m.id !== asked) { asked = m.id; setTimeout(async () => { await t.held; void open(ack); }, t.slowMs); }   // sent again until it is acked: one code for each ask
    }
    else if (m.type === "seat.cancel") { cancel(); ack(true); t.owner.push(seats()); }
    else if (m.type === "seat.remove") {
      const g = [...t.guests, ...t.knocks].find((x) => x.seat === m.seat);
      ack(!!g, g ? "ok" : "bad_seat");
      if (g?.helper.waiting) { door?.no.add(g.device); void sendAway(g, "no"); }
      else if (g) void drop(g);
    } else if (old && m.type === "table.deal") return true;   // it has never heard of it, and does not answer
    else if (old && m.type.startsWith("seat.")) ack(false, "bad_request");
    else if (m.type === "seat.door") {
      if (!m.open) { ack(true); void t.closeDoor(); }
      else if (!t.can && !door) ack(false, "old_game");
      else void openDoor().then(() => { ack(true); t.owner.push(seats()); for (const g of t.guests) g.helper.push(t.table(g)); });
    } else if (m.type === "seat.admit") admit(m, ack);
    else if (m.type === "table.deal") deal(m, ack);
    else if (lobby && lobbies(m, ack)) return true;
    else if (m.type === "local.start") start(m, ack);
    else if (m.type === "local.end") { ack(true); t.end(); }
    else return false;
    return true;
  };
  return t;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const arg = (name, fallback) => {
    const i = process.argv.indexOf(`--${name}`);
    return i >= 0 ? process.argv[i + 1] : fallback;
  };
  const here = dirname(fileURLToPath(import.meta.url));
  let relay = arg("relay"), appUrl = arg("app");
  const cleanup = [];
  if (!relay) {
    const { startRelay } = await import("../../../relay/test/start.mjs");
    const r = await startRelay({ port: Number(arg("port", 8787)) });
    relay = r.url;
    cleanup.push(r.stop);
    console.log(`relay: ${relay}`);
  }
  if (!appUrl) {
    const dist = arg("dist", join(here, "..", "dist"));
    if (!existsSync(join(dist, "index.html"))) throw new Error(`no app in ${dist}; run .\\web\\phone\\build.ps1 -Relay ${relay}`);
    const app = await serve(dist, Number(arg("app-port", 8788)));
    appUrl = app.url;
    cleanup.push(app.close);
  }
  const helper = await startFakeHelper({ relay, appUrl, log: console.log, actMs: 4000 });
  cleanup.push(helper.stop);
  // After a result: the other team's turn, then yours again.
  helper.onResult = () => setTimeout(() => { helper.nextTurn(); setTimeout(helper.nextTurn, 6000); }, 6000);
  console.log(`\nOpen this link (the code works once, for 5 minutes):\n\n${helper.link}\n`);
  process.on("SIGINT", () => {
    for (const stop of cleanup.reverse()) stop();
    process.exit(0);
  });
}
