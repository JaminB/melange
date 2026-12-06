// game.mjs and oasis.mjs without a game: ini edits, automation queue + marker, log marks across rollovers, and the
// Oasis client against a small in-process WebSocket server that speaks the Oasis wire protocol.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import http from "node:http";
import crypto from "node:crypto";
import * as G from "../lib/game.mjs";
import * as O from "../lib/oasis.mjs";
import { loadConfig } from "../lib/config.mjs";

const tmp = () => fs.mkdtempSync(path.join(os.tmpdir(), "pt-game-")).replace(/\\/g, "/");

function mkcfg() {
  const root = tmp();
  const raw = {
    testenv: `${root}/testenv`, state: `${root}/testenv/.va`, steamSave: `${root}/Save.xom`, steamInstallDir: `${root}/steam`, documents: `${root}/docs`,
    instances: { W: { name: "SoloW", pool: "P3", oasis: 18815, pos: [0, 0] } },
  };
  fs.mkdirSync(`${raw.testenv}/W/Melange`, { recursive: true });
  fs.mkdirSync(raw.documents, { recursive: true });
  const f = `${root}/c.json`;
  fs.writeFileSync(f, JSON.stringify(raw));
  return loadConfig({ PT_CONFIG: f });
}

test("setIni keeps comments, adds keys and sections", () => {
  const t = "[Oasis]\nEnabled=1\nPort=8830  ; first port\nAutoStart=0\n\n[Logging]\nDir=                     ; empty = Documents\n";
  let n = G.setIni(t, "Oasis", "AutoStart", "1");
  n = G.setIni(n, "Oasis", "Port", "8815");
  n = G.setIni(n, "Logging", "Dir", "C:/x/logs");
  n = G.setIni(n, "Automation", "Enabled", "1");
  n = G.setIni(n, "Oasis", "ReadOnly", "0");
  assert.equal(G.getIni(n, "Oasis", "AutoStart"), "1");
  assert.equal(G.getIni(n, "Oasis", "Port"), "8815");
  assert.match(n, /Port=8815\s+; first port/);
  assert.equal(G.getIni(n, "Logging", "Dir"), "C:/x/logs");
  assert.match(n, /Dir=C:\/x\/logs\s+; empty = Documents/);
  assert.equal(G.getIni(n, "Automation", "Enabled"), "1");
  assert.equal(G.getIni(n, "Oasis", "ReadOnly"), "0");
  assert.equal(G.getIni(t, "Oasis", "Nope"), undefined);
});

test("local.cfg keeps the other flags and swaps W/H", () => {
  const cfg = mkcfg();
  const d = `${cfg.testenv}/W`;
  fs.writeFileSync(`${d}/local.cfg`, "/W:800 /H:600 /REFRESH:59 /SSAA:1 /CONFIG:user.cfg");
  G.writeLocalCfg(d, 1280, 720);
  assert.equal(fs.readFileSync(`${d}/local.cfg`, "utf8"), "/W:1280 /H:720 /REFRESH:59 /SSAA:1 /CONFIG:user.cfg");
  fs.rmSync(`${d}/local.cfg`);
  G.writeLocalCfg(d, 1280, 720);
  assert.match(fs.readFileSync(`${d}/local.cfg`, "utf8"), /^\/W:1280 \/H:720 /);
});

test("log marks: only lines written after the mark, across events rollovers", () => {
  const cfg = mkcfg();
  const sess = `${cfg.testenv}/W/session`;
  fs.mkdirSync(sess);
  const info = { sessionDir: sess };
  const rec = (o) => JSON.stringify({ v: 1, ...o }) + "\n";
  fs.writeFileSync(`${sess}/events.jsonl`, rec({ cat: "session", msg: "start", data: { pid: 5 } }) + rec({ cat: "mod", msg: "a", data: { mod: "m1" } }));
  fs.writeFileSync(G.melangeLog(cfg, "W"), "old line\n");
  const m = G.takeMark(cfg, "W", info);
  const all = G.readLogs(cfg, "W", info, {});
  assert.equal(all.records.length, 2);
  assert.equal(G.readLogs(cfg, "W", info, { cat: "session" }).records[0].msg, "start");
  assert.equal(G.readLogs(cfg, "W", info, { since: m }).count, 0);
  fs.appendFileSync(`${sess}/events.jsonl`, rec({ cat: "mod", msg: "b", data: { mod: "m1" } }) + rec({ cat: "mod", msg: "c", data: { mod: "m2" } }) + '{"cat":"mod","msg":"unfini');
  const r = G.readLogs(cfg, "W", info, { since: m, mod: "m1" });
  assert.deepEqual(r.records.map((x) => x.msg), ["b"]); // m2 filtered, the unfinished line left for next time
  // a rollover: a new events.1.jsonl appears (new file read from 0), the unfinished line is completed later
  fs.writeFileSync(`${sess}/events.1.jsonl`, rec({ cat: "net", msg: "roll" }));
  const r2 = G.readLogs(cfg, "W", info, { since: m, grep: "roll" });
  assert.deepEqual(r2.records.map((x) => x.msg), ["roll"]);
  fs.appendFileSync(G.melangeLog(cfg, "W"), "new A\nnew B\n");
  const mm = G.readLogs(cfg, "W", info, { src: "melange", since: m });
  assert.deepEqual(mm.lines, ["new A", "new B"]);
  assert.deepEqual(G.readLogs(cfg, "W", info, { src: "melange", since: mm.mark }).lines, []);
  fs.writeFileSync(`${cfg.testenv}/W/Net_HOST.log`, "[0] hello\n[0] WeaponSelected : kBazooka\n");
  assert.equal(G.readLogs(cfg, "W", info, { src: "net", grep: "WeaponSelected" }).lines.length, 1);
});

test("automation: one write, marker wait returns the lines logged in between", async () => {
  const cfg = mkcfg();
  const info = { pid: process.pid, inst: "W" };
  const af = G.automationFile(cfg, "W", process.pid);
  const log = G.melangeLog(cfg, "W");
  fs.writeFileSync(log, "[auto] LOG va-old\n");
  // a fake game: consumes the file, logs an exec line + the verb output, then the marker
  const t = setInterval(() => {
    if (!fs.existsSync(af)) return;
    const lines = fs.readFileSync(af, "utf8").split("\n").filter(Boolean);
    fs.writeFileSync(af, "");
    for (const l of lines) {
      if (l.startsWith("log ")) fs.appendFileSync(log, `22:00:00.000 [+ 1.0] [1] INFO  [auto] LOG ${l.slice(4)}\n`);
      else fs.appendFileSync(log, `22:00:00.000 [+ 1.0] [1] INFO  [auto] exec: ${l}\n22:00:00.000 [+ 1.0] [1] INFO  [thumper] 3 mods\n`);
    }
  }, 50);
  try {
    const r = await G.runSequence(cfg, "W", info, ["# comment", "thumper.list", "", "key A"], { waitSec: 5 });
    assert.equal(r.found, true);
    assert.equal(r.queued, 2);
    assert.ok(r.lines.some((l) => l.includes("[thumper] 3 mods")));
    assert.ok(!r.lines.some((l) => l.includes("va-old")));
    assert.match(r.nonce, /^va-/);
    const q = await G.runSequence(cfg, "W", info, ["key B"], { wait: false });
    assert.equal(q.found, null);
  } finally { clearInterval(t); }
  // a game that never answers: bounded wait, found false
  const dead = await G.runSequence(cfg, "W", info, ["key C"], { waitSec: 0.3 }).catch((e) => e);
  fs.writeFileSync(af, "");
  assert.equal(dead.found, false);
  assert.match(dead.error, /not seen/);
  await assert.rejects(G.runSequence(cfg, "W", { pid: 0x7ffffff0 }, ["key D"]), /not running/);
});

// ---- a minimal WebSocket server for the Oasis protocol (text frames only)
function frame(str) {
  const b = Buffer.from(str);
  const h = b.length < 126 ? Buffer.from([0x81, b.length]) : Buffer.from([0x81, 126, b.length >> 8, b.length & 255]);
  return Buffer.concat([h, b]);
}
function* parseFrames(state, chunk) {
  state.buf = Buffer.concat([state.buf, chunk]);
  for (;;) {
    const b = state.buf;
    if (b.length < 2) return;
    let len = b[1] & 127, off = 2;
    if (len === 126) { if (b.length < 4) return; len = b.readUInt16BE(2); off = 4; }
    const masked = !!(b[1] & 128);
    if (b.length < off + (masked ? 4 : 0) + len) return;
    const mask = masked ? b.subarray(off, off + 4) : null;
    if (masked) off += 4;
    const data = Buffer.from(b.subarray(off, off + len));
    if (mask) for (let i = 0; i < data.length; i++) data[i] ^= mask[i & 3];
    state.buf = b.subarray(off + len);
    if ((b[0] & 15) === 1) yield data.toString("utf8");
  }
}
function oasisServer(token, handler) {
  const seen = { origins: [], hello: null };
  const server = http.createServer();
  server.on("upgrade", (req, socket) => {
    const u = new URL(req.url, "http://x");
    seen.origins.push(req.headers.origin);
    if (u.pathname !== "/ws" || u.searchParams.get("k") !== token) { socket.end("HTTP/1.1 401 Unauthorized\r\n\r\n"); return; }
    const acc = crypto.createHash("sha1").update(req.headers["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
    socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${acc}\r\n\r\n`);
    const st = { buf: Buffer.alloc(0) };
    socket.on("data", (c) => {
      if ((c[0] & 15) === 8) { socket.end(Buffer.from([0x88, 0])); return; } // close frame: answer and hang up
      for (const txt of parseFrames(st, c)) {
        const m = JSON.parse(txt);
        if (m.t === "hello") { seen.hello = m; socket.write(frame(JSON.stringify({ t: "welcome", proto: 1, build: "x", server: "fake", caps: [], channels: [], methods: ["lua.eval"], panels: [] }))); }
        if (m.t === "call") {
          const r = handler(m);
          socket.write(frame(JSON.stringify(r.err ? { t: "err", id: m.id, code: r.err.code, msg: r.err.msg } : { t: "res", id: m.id, r: r.res })));
        }
      }
    });
    socket.on("error", () => {});
  });
  return new Promise((res) => server.listen(0, "127.0.0.1", () => res({ server, port: server.address().port, seen })));
}

test("Oasis client: hello, welcome, lua.eval result, RpcError, bad token", async () => {
  const { server, port, seen } = await oasisServer("tok123", (m) => {
    if (m.m === "lua.eval") return m.p.code === "boom" ? { err: { code: -32001, msg: "no match" } } : { res: { ok: true, text: String(eval(m.p.code.replace(/^return /, ""))) } };
    return { err: { code: -32601, msg: "unknown method" } };
  });
  try {
    const url = `http://127.0.0.1:${port}/?k=tok123`;
    assert.equal(O.socketUrl(url), `ws://127.0.0.1:${port}/ws?k=tok123`);
    assert.throws(() => O.socketUrl("http://127.0.0.1:1/"), /launch token/);
    assert.equal(O.maskUrl(url), `http://127.0.0.1:${port}/?k=***`);
    const r = await O.rpcOnce(url, "lua.eval", { target: "mod", mod: "x", code: "return 1+1" });
    assert.deepEqual(r, { ok: true, text: "2" });
    assert.equal(seen.hello.proto, 1);
    assert.equal(seen.origins.at(-1), undefined, "Node's WebSocket sends no Origin");
    await assert.rejects(O.rpcOnce(url, "lua.eval", { code: "boom" }), (e) => e instanceof O.RpcError && e.code === -32001);
    await assert.rejects(O.rpcOnce(url, "nope"), (e) => e.code === -32601);
    await assert.rejects(O.rpcOnce(`http://127.0.0.1:${port}/?k=wrong`, "lua.eval", {}, { openTimeoutMs: 3000 }), /could not connect|no welcome/);
    // G.rpc: URL from <inst>/Melange/oasis_url.txt, never from Documents when the instance has its own
    const cfg = mkcfg();
    fs.writeFileSync(`${cfg.testenv}/W/Melange/oasis_url.txt`, url);
    fs.writeFileSync(`${cfg.documents}/oasis_url.txt`, "http://127.0.0.1:1/?k=documents");
    const g = await G.rpc(cfg, "W", {}, "lua.eval", { code: "return 6*7" });
    assert.equal(g.result.text, "42");
    assert.equal(g.source, "instance");
  } finally { server.closeAllConnections?.(); server.close(); }
});

test("Oasis URL: never from Documents unless opted in", () => {
  const cfg = mkcfg();
  fs.writeFileSync(`${cfg.testenv}/W/Melange.ini`, "[Oasis]\nPort=8830\nPortRange=3\n");
  fs.mkdirSync(`${cfg.state}/runs/L-y/W`, { recursive: true });
  fs.writeFileSync(`${cfg.documents}/oasis_url.txt`, "http://127.0.0.1:8830/?k=abc");
  fs.writeFileSync(`${cfg.state}/runs/L-y/W/oasis.url`, "http://127.0.0.1:8830/?k=cached");
  assert.equal(G.oasisUrl(cfg, "W", { leaseId: "L-y", startedMs: Date.now() - 5000 }), null, "default: Documents and the cache are ignored");
  assert.equal(G.oasisUrl(cfg, "W", { leaseId: "L-y", startedMs: Date.now() - 5000, docsUrl: true }).source, "cached-fallback", "pt launch --docs-url");
  fs.writeFileSync(`${cfg.testenv}/W/Melange/oasis_url.txt`, "http://127.0.0.1:8830/?k=own");
  assert.equal(G.oasisUrl(cfg, "W", { leaseId: "L-y" }).source, "instance");
});

test("Oasis URL: Documents fallback only for this instance's port range and a fresh file", () => {
  const cfg = { ...mkcfg(), oasisDocumentsFallback: true };
  fs.writeFileSync(`${cfg.testenv}/W/Melange.ini`, "[Oasis]\nPort=8830\nPortRange=3\n");
  const doc = `${cfg.documents}/oasis_url.txt`;
  fs.writeFileSync(doc, "http://127.0.0.1:8831/?k=abc");
  assert.equal(G.oasisUrl(cfg, "W", { startedMs: Date.now() - 5000 }).source, "documents-fallback");
  assert.equal(G.oasisUrl(cfg, "W", { startedMs: Date.now() + 60000 }), null, "older than the launch");
  fs.writeFileSync(doc, "http://127.0.0.1:8790/?k=abc");
  assert.equal(G.oasisUrl(cfg, "W", { startedMs: 0 }), null, "another instance's port");
  fs.writeFileSync(`${cfg.testenv}/W/Melange/oasis_url.txt`, "http://127.0.0.1:8830/?k=own");
  assert.equal(G.oasisUrl(cfg, "W", {}).source, "instance");
});

test("Oasis URL captured from the Documents fallback is cached for the run", () => {
  const cfg = { ...mkcfg(), oasisDocumentsFallback: true };
  fs.writeFileSync(`${cfg.testenv}/W/Melange.ini`, "[Oasis]\nPort=8830\nPortRange=3\n");
  fs.mkdirSync(`${cfg.state}/runs/L-x/W`, { recursive: true });
  const info = { leaseId: "L-x", startedMs: Date.now() - 1000 };
  fs.writeFileSync(`${cfg.documents}/oasis_url.txt`, "http://127.0.0.1:8830/?k=abc");
  assert.equal(G.oasisUrl(cfg, "W", info).source, "documents-fallback");
  fs.rmSync(`${cfg.documents}/oasis_url.txt`); // a later launch of another instance deletes the shared file
  const u = G.oasisUrl(cfg, "W", info);
  assert.equal(u.source, "cached-fallback");
  assert.match(u.url, /k=abc/);
});

test("required ini: owns its Oasis port, redirects logs, only raises Wormsign retention limits", () => {
  const cfg = mkcfg();
  const d = `${cfg.testenv}/W`;
  const f = `${d}/Melange.ini`;
  fs.writeFileSync(f, ["[Wormsign]", "Record=0", "KeepMatches=20", "MaxMB=200000", "[Oasis]", "Port=8830", "PortRange=3", "[Logging]", "Dir=", ""].join("\n"));
  const notes = [];
  G.applyIni(cfg, "W", notes);
  const n = fs.readFileSync(f, "utf8");
  assert.equal(G.getIni(n, "Oasis", "Port"), "18815");
  assert.equal(G.getIni(n, "Oasis", "PortRange"), "1");
  assert.equal(G.getIni(n, "Logging", "Dir"), `${d}/Melange/logs`);
  assert.equal(G.getIni(n, "Wormsign", "KeepMatches"), "100000");
  assert.equal(G.getIni(n, "Wormsign", "MaxMB"), "200000", "a higher limit is left alone");
  assert.equal(G.getIni(n, "Wormsign", "Record"), "0");
  assert.equal(G.getIni(n, "Automation", "Enabled"), "1");
  assert.equal(notes.length, 1);
});

test("required ini: TestIso Enabled=1 always, its other keys only where empty", () => {
  const cfg = mkcfg();
  const f = `${cfg.testenv}/W/Melange.ini`;
  fs.writeFileSync(f, ["[TestIso]", "Enabled=0", "ReplaysDir=Melange\\custom", ""].join("\n"));
  G.applyIni(cfg, "W", []);
  const n = fs.readFileSync(f, "utf8");
  assert.equal(G.getIni(n, "TestIso", "Enabled"), "1");
  assert.equal(G.getIni(n, "TestIso", "ReplaysDir"), "Melange\\custom", "an existing value is kept");
  assert.equal(G.getIni(n, "TestIso", "UrlFile"), "Melange\\oasis_url.txt");
  assert.equal(G.getIni(n, "TestIso", "Tag"), "W");
});

test("lua.eval verb result: ok text parsed as JSON, error, or nothing", () => {
  const ok = G.verbLuaResult(["x [auto] exec: lua.eval @m return 1+1", "x INFO  [sandbox] lua.eval ok: 2"]);
  assert.deepEqual(ok, { ok: true, text: "2", value: 2 });
  assert.equal(G.verbLuaResult(["x [sandbox] lua.eval ok: hello"]).value, "hello");
  assert.deepEqual(G.verbLuaResult(["x [sandbox] lua.eval error: [string] attempt to call nil"]), { ok: false, text: "[string] attempt to call nil" });
  assert.deepEqual(G.verbLuaResult(["x [auto] exec: lua.eval 1"]), { text: null });
});
