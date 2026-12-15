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
export async function startFakeHelper({ relay, appUrl, log = () => {}, ...options }) {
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
      if (m.t === "joined") { delay = 1000; joined(); }
      if (m.t === "peer") log(`phone ${m.online ? "online" : "offline"}`);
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
  helper.link = `${appUrl}/#p=1&r=${room}&h=${R.b64(helper.identity.pub)}&s=${R.b64(helper.secret)}&j=${R.b64(linkJ)}`;
  await connect();
  return helper;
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
