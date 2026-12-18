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
  let ws = null, stopped = false, delay = 1000, retry, J = linkJ;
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
  helper.link = `${appUrl}/#p=${options.guest ? 2 : 1}&r=${room}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(linkJ)}${options.guest ? "&g=1" : ""}`;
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
const TEAMS = ["Fremen", "Harkonnen", "Corrino", "Ordos"], SPOTS = [[-42, 8, -18], [28, 6, -8], [-25, 5, 30], [44, 9, 26]];

/**
 * One PC with several phones (protocol section 15): the owner's helper, a helper with a room of its own for each guest, and
 * one scripted match they all see. `next()` gives the turn to the next team; everything else the phones do themselves.
 */
export async function startTable({ relay, appUrl, log = () => {}, actMs = 1200, codeMs = 300_000 }) {
  const t = { slowMs: 0, codeMs, clings: false /* a PC that keeps the room of a guest who left */, starts: [], guests: [], invites: 0, match: null, can: true, serial: 0 };
  let invite = null, seat = 0, played = false, asked = "";
  const label = (g) => g.name || `Player ${g.seat + 1}`;
  const seats = () => ({ type: "seats", can: t.can, max: 3,
    list: t.guests.map((g) => ({ seat: g.seat, name: g.name, label: label(g), online: g.online, playing: !!t.match && g.helper.team !== null })),
    ...(invite ? { code: { link: invite.helper.link, qr: QR_ROWS(invite.helper.link), msLeft: Math.max(0, invite.until - Date.now()) } } : {}) });
  const local = () => ({ type: "local", available: true, state: t.match ? "match" : "menu", match: t.match ? `${t.serial}-1` : "", ours: !!t.match, online: false, played, note: "" });
  const guestSays = (g) => ({ type: "guest", seat: g.seat, name: g.name, label: label(g), playing: !!t.match && g.helper.team !== null, match: !!t.match });
  t.tell = () => {
    t.owner.push(seats());
    t.owner.push(local());
    for (const g of t.guests) g.helper.push(guestSays(g));
  };
  const all = () => [t.owner, ...t.guests.map((g) => g.helper)];
  const phase = (from) => (p) => { for (const h of all()) if (h !== from) { h.phase = p; h.sendTurn(); } };
  const menu = (h) => Object.assign(h, { game: "menu", controller: false, team: null, yours: false, plain: true, hadTurn: false });

  const drop = async (g) => {
    t.guests = t.guests.filter((x) => x !== g);
    t.tell();
    await g.helper.revoke();
    setTimeout(g.helper.stop, 500);
  };
  const cancel = () => { invite?.helper.stop(); invite = null; };
  async function open(ack) {
    cancel();
    if (!t.can) return ack(false, "old_game");
    if (t.guests.length >= 3) return ack(false, "full");
    t.invites++;
    const g = { seat: ++seat, name: "", online: false, helper: null };
    g.helper = await startFakeHelper({ relay, appUrl, log: (m) => log(`guest ${g.seat}: ${m}`), actMs, guest: true, identity: t.owner.identity,
      online: (on) => { if (g.online !== on) { g.online = on; if (t.guests.includes(g)) t.tell(); } } });
    menu(g.helper);
    g.helper.first = () => g.helper.push(guestSays(g));
    g.helper.onPaired = () => { t.guests.push(g); invite = null; g.online = true; t.tell(); };
    g.helper.onPhase = phase(g.helper);
    g.helper.handle = (m, ack) => {
      if (m.type === "seat.name") { g.name = m.name; ack(true); t.tell(); return true; }
      if (m.type === "seat.leave") { ack(true); if (t.clings) return true; setTimeout(() => void drop(g), 50); return true; }
      return false;
    };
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
    t.serial++;
    const names = [TEAMS[0], ...with_.map(label), ...TEAMS.slice(1)].slice(0, teams);
    t.match = { teams: names.map((name, id) => ({ id, name, colour: id, active: true })), people, turn: 0 };
    const worms = names.flatMap((name, id) => [0, 1].map((k) => ({ id: id * 4 + k, team: id, name: `${name} ${k + 1}`, pos: [SPOTS[id][0] + k * 12, SPOTS[id][1], SPOTS[id][2] + k * 9], hp: 100, active: false })));
    for (const h of all()) Object.assign(h, { game: "match", controller: true, serial: t.serial, worms: worms.map((w) => ({ ...w })), teams: t.match.teams, team: people.includes(h) ? people.indexOf(h) : null, graded: null, result: null, hadTurn: false });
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
  t.stop = () => { cancel(); for (const h of all()) h.stop(); };

  t.owner = await startFakeHelper({ relay, appUrl, log: (m) => log(`owner: ${m}`), actMs });
  menu(t.owner);
  t.owner.onPhase = phase(t.owner);
  t.owner.first = () => {
    t.owner.push(seats());
    t.owner.push(local());
    t.owner.push({ type: "local.options", ready: true, code: "", wormsMax: 8, wormsTotal: 16, modes: [{ id: "std", title: "Standard", blurb: "" }], left: [], maps: [{ id: "a", title: "Diner Might", mod: false }] });
  };
  t.owner.handle = (m, ack) => {
    if (m.type === "seat.invite") {
      if (m.id !== asked) { asked = m.id; setTimeout(() => void open(ack), t.slowMs); }   // sent again until it is acked: one code for each ask
    }
    else if (m.type === "seat.cancel") { cancel(); ack(true); t.owner.push(seats()); }
    else if (m.type === "seat.remove") {
      const g = t.guests.find((x) => x.seat === m.seat);
      ack(!!g, g ? "ok" : "bad_seat");
      if (g) void drop(g);
    } else if (m.type === "local.start") start(m, ack);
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
