// Holo 4-peer LocalNet game test (gt-ho-2): shared queue control and music sync with a Holo 1.2 member.
//
//   A hosts; B and C run Holo 1.3; D runs Holo 1.2.0 (origin/main b1cee88). All four use one build and BasePort 47700.
//   Part "lobby" (one lease): 1 staging adds, 6 music sync and the 1.2 member's mneed loop, 2 removes of others' items
//   with notices, undo and skip, 3 D removing its own items, 4 the rate limits (token bucket and the 12-in-60-s pause),
//   5 the member lock, 8 the host leaving (B, the first joiner, adopts the queues with their attribution).
//   Part "match" (a second lease): 7 adds and removes from the panel (F6, F7) during 6+ online turns, then
//   `pt desync --peers A,X` for X = B, C, D (my branch's pt) and the Lua error scan.
//
// It drives Holo through test copies that end with `HOLO_TEST = {U, NET, PARTY, QUEUE, MUSIC, ...}` (never committed),
// built by the caller: --holo13 <copy of plugins/holo/mod with the reach-in> and --holo12 <the 1.2.0 mod with it>. Real
// clicks do not reach the game on this box, so every add, remove, undo and lock calls the function the panel's button
// calls (PARTY.requestAdd through QUEUE.add, PARTY.requestRemove, MUSIC.requestRemove, PARTY.undoLast, PARTY.setLock),
// and F6/F7 are pressed with automation keys to show the panel in the match.
//
//   node holo-queue.mjs --lease <id> --part lobby|match --out <dir> --build <dist> --holo13 <dir> --holo12 <dir>
//        [--only step,step] [--pt2 <pt.mjs with desync --peers>]
//
// Every check writes {name, ok, detail} into <dir>/checks-<part>.json and per-step state dumps beside it. Nothing here
// ends a match: the caller releases the lease after the last step (the release kills the games).
import { execFileSync, execFile } from "node:child_process";
import fs from "node:fs";
import path from "node:path";

const NODE = "C:/Users/Jamin/Desktop/WUMFix/tools/node/node.exe";
const PT_HOME = decodeURIComponent(new URL("..", import.meta.url).pathname).replace(/^\/([A-Za-z]:)/, "$1"); // tools/playtest/ of this worktree
const PT = process.env.PT_MJS || PT_HOME + "pt.mjs";
const PLUGINS = PT_HOME + "lib/plugins.mjs";
const argv = process.argv.slice(2);
const arg = (n, d) => { const i = argv.indexOf("--" + n); return i >= 0 ? argv[i + 1] : d; };
const lease = arg("lease"), part = arg("part", "lobby"), outDir = arg("out");
const build = arg("build"), holo13 = arg("holo13"), holo12 = arg("holo12");
const PT2 = arg("pt2", PT);
const only = arg("only", "") ? arg("only").split(",") : null;
const want = (s) => !only || only.includes(s);
if (!lease || !outDir) { console.error("usage: holo-queue.mjs --lease <id> --part lobby|match --out <dir> --build <dist> --holo13 <dir> --holo12 <dir> [--only a,b]"); process.exit(1); }
fs.mkdirSync(outDir, { recursive: true });
const isLobby = part === "lobby" || part === "all", isMatch = part === "match" || part === "all";
const INSTS = ["A", "B", "C", "D"], MEMBERS = ["B", "C", "D"], NEW = ["A", "B", "C"];
const FOLD = "C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace";
const PROBE = "C:/Users/Jamin/Desktop/melange-private/testmods/va-probe";

// Test media: Blender open movies on YouTube (stable, CC BY); the owner named Big Buck Bunny as the default.
const V = {
  bbb: "https://www.youtube.com/watch?v=aqz-KE-bpKQ",
  sintel: "https://www.youtube.com/watch?v=eRsGyueVLvQ",
  tears: "https://www.youtube.com/watch?v=R6MlUcmOul8",
  elephants: "https://www.youtube.com/watch?v=TLkA0RELQ1g",
  cosmos: "https://www.youtube.com/watch?v=Y-rmzh0PI3c",
  spring: "https://www.youtube.com/watch?v=WhWc3b3KhnY",
  agent: "https://www.youtube.com/watch?v=mN0zPOpADL4",
  caminandes: "https://www.youtube.com/watch?v=Z4C82eyhwgU",
  hero: "https://www.youtube.com/watch?v=pKmSdY56VtY",
  coffee: "https://www.youtube.com/watch?v=PVGeM40dABA",
};

// ---------------------------------------------------------------- plumbing
const lastJson = (s) => JSON.parse(String(s).trim().split("\n").pop());
const ptAt = (pt, args, ms = 300000) => {
  try { return lastJson(execFileSync(NODE, [pt, ...args], { encoding: "utf8", timeout: ms, maxBuffer: 64 << 20 })); }
  catch (e) { try { return lastJson(e.stdout); } catch { return { ok: false, error: String(e.message).slice(0, 400) }; } }
};
const pt = (...a) => ptAt(PT, a);
// the same, without blocking this process: for launches and boots that must run side by side
const ptA = (...a) => new Promise((res) => execFile(NODE, [PT, ...a], { encoding: "utf8", timeout: 400000, maxBuffer: 64 << 20 }, (e, so) => {
  try { res(lastJson(so)); } catch { res({ ok: false, error: String((e && e.message) || "no output").slice(0, 400) }); }
}));
const out = { lease, part, at: new Date().toISOString(), steps: [], checks: {} };
// checks of earlier invocations of the same part (a part runs as several --only calls) are kept
try { const prev = JSON.parse(fs.readFileSync(path.join(outDir, `checks-${part}.json`), "utf8")); if (prev.lease === lease) { out.checks = prev.checks || {}; out.steps = prev.steps || []; } } catch { /* first call */ }
const save = () => fs.writeFileSync(path.join(outDir, `checks-${part}.json`), JSON.stringify(out, null, 1));
const log = (o) => { out.steps.push({ t: new Date().toISOString().slice(11, 23), ...o }); console.log(JSON.stringify(o).slice(0, 600)); save(); };
const check = (name, ok, detail) => { out.checks[name] = { ok: !!ok, detail }; log({ check: name, ok: !!ok }); };
const dump = (name, obj) => fs.writeFileSync(path.join(outDir, name), typeof obj === "string" ? obj : JSON.stringify(obj, null, 1));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const keys = (inst, seq) => pt("keys", "--lease", lease, "--inst", inst, "--seq", seq, "--timeout", "60");
const grab = (inst, label, via = "docshot") => pt("grab", "--lease", lease, "--inst", inst, "--label", `gtho2-${label}`, "--via", via, "--timeout", "60");
const flow = (name, inst, t = 300) => pt("flow", name, "--lease", lease, "--inst", inst, "--run-id", `gtho2-${part}`, "--shot-dir", outDir, "--timeout", String(t));

// Lua: a small JSON encoder (wum.json is 0.18 only and refuses mixed tables) and the reach-in table.
const PRE = `if not GT2J then
  GT2J = function(v)
    local t = type(v)
    if t == 'table' then
      if #v > 0 then local o = {} for i, x in ipairs(v) do o[i] = GT2J(x) end return '[' .. table.concat(o, ',') .. ']' end
      local o = {} for k, x in pairs(v) do if type(x) ~= 'function' and type(x) ~= 'userdata' and type(x) ~= 'thread' then o[#o + 1] = '"' .. tostring(k):gsub('[%c"' .. string.char(92) .. ']', ' ') .. '":' .. GT2J(x) end end
      return '{' .. table.concat(o, ',') .. '}'
    elseif t == 'string' then return '"' .. (v:gsub('[%c"' .. string.char(92) .. ']', ' ')) .. '"'
    elseif t == 'number' then if v ~= v or v == math.huge or v == -math.huge then return 'null' end return string.format('%.17g', v)
    elseif t == 'boolean' then return tostring(v) end
    return 'null'
  end
end
GT2R = GT2R or function(a, b, c) local o = a if o == nil then o = false end return GT2J({ok = o, why = b, c = c}) end
local H = HOLO_TEST
`;
const luaRaw = (inst, code, t = 30) => pt("lua", "--lease", lease, "--inst", inst, "--mod", "holo", PRE + code, "--timeout", String(t));
const J = (v) => { if (v == null) return null; if (typeof v !== "string") return v; try { return JSON.parse(v); } catch { return { raw: v }; } };
const lua = (inst, code, t) => { const r = luaRaw(inst, code, t); return r && r.ok !== false ? J(r.value ?? r.text) : { error: r && (r.error || r.text) }; };
const par = (fn) => Promise.all(INSTS.map(async (i) => [i, await fn(i)])).then(Object.fromEntries);

// Counters on every machine: messages sent (NET.send, the outbox's only exit) and received (the "net.msg" bus) per
// peer and type, and the bus events the panels show (toasts, notices, refusals, add results).
const INSTR = `if not GT2 then
  GT2 = {sent = {}, recv = {}, ev = {}}
  local NET, U = H.NET, H.U
  local orig = NET.send
  NET.send = function(id, tbl, opts)
    local k = tostring(id) .. ':' .. tostring(type(tbl) == 'table' and tbl.t)
    GT2.sent[k] = (GT2.sent[k] or 0) + 1
    return orig(id, tbl, opts)
  end
  U.on('net.msg', function(from, m)
    local k = tostring(from) .. ':' .. tostring(type(m) == 'table' and m.t)
    GT2.recv[k] = (GT2.recv[k] or 0) + 1
  end)
  for _, nm in ipairs({'party.toast', 'party.notice', 'party.removeResult', 'party.addResult', 'music.addResult', 'party.joinPrompt', 'party.continuePrompt'}) do
    U.on(nm, function(a, b, c)
      GT2.ev[#GT2.ev + 1] = {n = nm, at = U.now(), a = type(a) == 'table' and tostring(a.text) or tostring(a), b = tostring(b), c = tostring(c)}
      if #GT2.ev > 120 then table.remove(GT2.ev, 1) end
    end)
  end
end
return GT2J({ok = true, ver = H.VERSION, me = H.NET.me()})`;

const SNAP = `local function q()
  local o = {}
  for _, it in ipairs(H.QUEUE.items()) do o[#o + 1] = {id = it.id, u = it.url, ti = it.title, by = it.by, bi = it.byId} end
  return o
end
local function mq()
  local o = {}
  for _, it in ipairs(H.MUSIC.items()) do o[#o + 1] = {id = it.id, k = it.k, u = it.uri or it.url, ti = it.title, by = it.by, bi = it.byId, ck = it.checking == true} end
  return o
end
local p = H.PARTY.player()
local okp, ps = pcall(function() return p and p:state() end)
local tp = H.TAPE and H.TAPE.player and H.TAPE.player()
local okt, ts = pcall(function() return tp and tp:state() end)
if not okp then ps = nil end
if not okt then ts = nil end
local n = H.PARTY.notice and H.PARTY.notice()
local ms = H.MUSIC.state()
local pend = {}
for _, m in ipairs(H.NET.members()) do if not m.me then pend[m.id] = {all = H.NET.pending(m.id), unkeyed = H.NET.pending(m.id, true)} end end
return GT2J({ver = H.VERSION, me = H.NET.me(), host = H.NET.isHost(), hostId = H.NET.hostId(), inSession = H.NET.inSession(),
  role = H.PARTY.role(), qv = H.QUEUE.version(), q = q(), cur = H.PARTY.currentId(), mv = H.MUSIC.version(), mq = mq(),
  ms = {e = ms.e, i = ms.i, s = ms.s, p = ms.p}, caps = H.PARTY.hostCaps(), locked = H.PARTY.lockedHere and H.PARTY.lockedHere() or false,
  notice = n and {text = n.text, un = n.un} or nil, undoLeft = H.PARTY.undoLeft and H.PARTY.undoLeft() or nil,
  ps = ps and {t = ps.time, paused = ps.paused, drift = ps.drift, buf = ps.buffering, following = ps.following, sync = ps.syncAction} or nil,
  ts = ts and {t = ts.time, paused = ts.paused, drift = ts.drift, buf = ts.buffering, audioOnly = ts.audioOnly, following = ts.following, kind = ts.kind} or nil,
  pending = pend, members = H.NET.members(), gt = GT2 and {sent = GT2.sent, recv = GT2.recv, ev = GT2.ev} or nil})`;
const arr = (x) => (Array.isArray(x) ? x : x && typeof x === "object" ? Object.values(x) : []);
const norm = (s) => { if (s && typeof s === "object") { for (const k of ["q", "mq", "members"]) s[k] = arr(s[k]); if (s.gt) s.gt.ev = arr(s.gt.ev); } return s; };
const snap = (inst) => norm(lua(inst, SNAP));
const snapAll = async (label) => { const s = await par((i) => snap(i)); if (label) dump(`state-${part}-${label}.json`, s); return s; };

// wait until pred(state by inst) holds; every poll is a snapshot of each named instance
async function until(pred, { insts = INSTS, sec = 60, every = 2000, label } = {}) {
  const t0 = Date.now();
  let s = null;
  while (Date.now() - t0 < sec * 1000) {
    s = Object.fromEntries(insts.map((i) => [i, snap(i)]));
    let ok = false;
    try { ok = !!pred(s); } catch { ok = false; }
    if (ok) { if (label) dump(`state-${part}-${label}.json`, s); return { ok: true, s, sec: (Date.now() - t0) / 1000 }; }
    await sleep(every);
  }
  if (label) dump(`state-${part}-${label}-timeout.json`, s);
  return { ok: false, s, sec: (Date.now() - t0) / 1000 };
}
const urls = (q) => (q || []).map((x) => x.u);
const ids = (q) => (q || []).map((x) => x.id);
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const evOf = (s, n, re) => ((s && s.gt && s.gt.ev) || []).filter((e) => e.n === n && (!re || re.test(`${e.a} ${e.b} ${e.c}`)));
const cnt = (s, dir, id, t) => (s && s.gt && s.gt[dir] && s.gt[dir][`${id}:${t}`]) || 0;
const fakeTrack = (n) => { const b = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"; let s = ""; for (let i = 0; i < 22; i++) s += b[(n * 7 + i * 13 + 5) % 62]; return s; };

const idOf = {}; // inst -> SteamID string (from NET.me)
const nameOf = {};
const learnIds = async () => {
  const s = await par((i) => lua(i, "return GT2J({me = H.NET.me(), members = H.NET.members()})"));
  for (const i of INSTS) if (s[i] && s[i].me) idOf[i] = s[i].me;
  for (const m of (s.A && s.A.members) || []) nameOf[m.id] = m.name;
  log({ ids: idOf, names: nameOf });
  return s;
};

// ---------------------------------------------------------------- set-up
if (want("deploy")) {
  const r = pt("deploy", "--lease", lease, "--build", build, "--mods", `holo=${holo13},va-probe=${PROBE},foldspace=${FOLD}`,
    "--only", "holo,va-probe,foldspace", "--exempt", "holo,va-probe",
    "--ini", "LocalNet.BasePort=47700", "--ini", "LocalNet.MemberLobbyData=1", "--ini", "Rules.Dir=Melange/rules-gtho2",
    ...(arg("peer-timeout") ? ["--ini", `LocalNet.PeerTimeoutMs=${arg("peer-timeout")}`] : []), "--timeout", "300");
  dump(`deploy-${part}.json`, r);
  check(`${part}: deploy (one build, Holo 1.3 test copy, BasePort 47700 on all four)`, r.ok === true, { error: r.error, insts: r.insts && Object.keys(r.insts) });
}
if (want("d12")) {
  // D runs Holo 1.2.0: the 1.3 folder the deploy installed is replaced in place (the deploy's plugin backup still holds
  // D's own earlier folder, so the lease end restores that)
  const { apply, backupDirOf } = await import("file:///" + PLUGINS);
  const run = `C:/Users/Jamin/Desktop/WUMFix/testenv/.va/runs/${lease}`;
  const r = apply("C:/Users/Jamin/Desktop/WUMFix/testenv/D/Mods", backupDirOf(run, "D"), { install: [{ id: "holo", from: holo12 }], only: ["holo", "va-probe", "foldspace"] });
  const v = JSON.parse(fs.readFileSync("C:/Users/Jamin/Desktop/WUMFix/testenv/D/Mods/holo/spice.json", "utf8")).version;
  const ini = fs.readFileSync("C:/Users/Jamin/Desktop/WUMFix/testenv/D/Melange.ini", "utf8");
  check(`${part}: D has Holo 1.2.0, BasePort 47700 and MemberLobbyData on every ini`, v === "1.2.0" &&
    INSTS.every((i) => /BasePort=47700/.test(fs.readFileSync(`C:/Users/Jamin/Desktop/WUMFix/testenv/${i}/Melange.ini`, "utf8")) && /MemberLobbyData=1/.test(fs.readFileSync(`C:/Users/Jamin/Desktop/WUMFix/testenv/${i}/Melange.ini`, "utf8"))),
    { dVersion: v, enabled: r.enabled, dLocalNet: /\[LocalNet\][^[]*/.exec(ini)?.[0] });
}

const launch = (i) => pt("launch", "--lease", lease, "--inst", i, "--timeout", "240");
const pack = (i) => lua(i, "local p = wum.media.pack() return GT2J({state = p.state, version = p.version, proto = p.proto, features = p.features, updateAvailable = p.updateAvailable, downloadMB = p.downloadMB})");

if (want("launchA")) {
  const r = launch("A");
  dump("launchA.json", r);
  const b = flow("boot", "A");
  log({ launchA: r.ok, pid: r.pid, boot: b.ok, failed: b.failed });
}
if (want("pack")) {
  // The dev media-v2 upgrade (helper protocol 2) is installed once, from A, before the others start (they share the
  // Documents media folder and read it at launch). wum.media.install needs a consent-grade click on one of Holo's
  // regions: the test copy claims one at the frontend cursor (GTBTN) and the posted automation click lands there.
  let p = pack("A");
  log({ packBefore: p });
  if (p && p.updateAvailable === true) {
    lua("A", "GTBTN = true GTBTN_RES = nil return 'on'");
    await sleep(1200);
    for (let k = 0; k < 4; k++) {
      keys("A", "click");
      await sleep(900);
      const r = lua("A", "return GT2J({GTBTN_RES and GTBTN_RES[1], GTBTN_RES and GTBTN_RES[2]})");
      log({ installClick: k, r });
      if (Array.isArray(r) && r.length) break;
    }
    lua("A", "GTBTN = false return 'off'");
    const t0 = Date.now();
    while (Date.now() - t0 < 240000) {
      p = pack("A");
      if (p && p.state === "ready" && p.proto === 2 && p.updateAvailable !== true) break;
      await sleep(2000);
    }
  }
  check(`${part}: media pack proto 2 (dev media-v2) ready on A`, p && p.state === "ready" && p.proto === 2, { pack: p, media: fs.readdirSync("C:/Users/Jamin/Documents/Melange/media") });
}
// Create Match with Max Players left at 4 (pt's net-host route picks 2 for its pairs): Game Type, Game Style, Max
// Players, Private Slots, then the tick. Verified by LocalNet's "created lobby ... max 4" and the host's lobby state.
const host4 = async () => {
  const m = pt("logs", "--lease", lease, "--inst", "A", "--mark");
  keys("A", "key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key RETURN;wait 4500;key UP;key UP;key UP;key UP;wait 300;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key DOWN;wait 400;key RETURN;wait 3000");
  const t0 = Date.now();
  let lines = [];
  while (Date.now() - t0 < 40000) {
    lines = pt("logs", "--lease", lease, "--inst", "A", "--src", "melange", "--since", m.mark, "--grep", "LocalNet: created lobby|WaitingGameStart", "--limit", "10").lines || [];
    if (lines.some((l) => /WaitingGameStart/.test(l))) break;
    await sleep(2000);
  }
  return { ok: lines.some((l) => /created lobby .*max 4/.test(l)) && lines.some((l) => /WaitingGameStart/.test(l)), lines };
};
if (want("hostA")) {
  const nb = flow("net-boot", "A");
  const nh = nb.ok ? await host4() : { ok: false };
  check(`${part}: A hosts a 4-player LocalNet lobby`, nb.ok && nh.ok, { netBoot: nb.failed || nb.ok, netHost: nh.lines || nh.failed || nh.ok });
}
// launch, boot to the main menu and go on into the NETWORK GAME submenu at once (the idle main menu starts the CPU demo
// after about a minute), side by side for several instances
const bootNet = async (i) => {
  const l = await ptA("launch", "--lease", lease, "--inst", i, "--timeout", "300");
  if (!l.ok) return { launch: l.error || false };
  const b = await ptA("flow", "boot", "--lease", lease, "--inst", i, "--run-id", `gtho2-${part}`, "--shot-dir", outDir, "--timeout", "300");
  if (!b.ok) return { launch: true, boot: b.failed || false };
  let nb = await ptA("flow", "net-boot", "--lease", lease, "--inst", i, "--run-id", `gtho2-${part}`, "--shot-dir", outDir, "--timeout", "300");
  if (!nb.ok) nb = await ptA("flow", "net-boot", "--lease", lease, "--inst", i, "--run-id", `gtho2-${part}`, "--shot-dir", outDir, "--timeout", "300");
  return { launch: true, pid: l.pid, boot: true, netBoot: nb.ok || nb.failed };
};
if (want("launchBCD")) {
  const rs = Object.fromEntries(await Promise.all(["B", "C", "D"].map(async (i) => [i, await bootNet(i)])));
  dump("launchBCD.json", rs);
  check(`${part}: B, C and D launched and in the NETWORK GAME menu`, ["B", "C", "D"].every((i) => rs[i].netBoot === true), rs);
}
if (want("launch4")) {
  // the match part: the pack is already installed, so all four start together
  const rs = Object.fromEntries(await Promise.all(INSTS.map(async (i) => [i, await bootNet(i)])));
  dump("launch4.json", rs);
  const nh = rs.A.netBoot === true ? await host4() : { ok: false };
  check(`${part}: four launched; A hosts a 4-player LocalNet lobby`, INSTS.every((i) => rs[i].netBoot === true) && nh.ok, { rs, netHost: nh.lines || nh.failed || nh.ok });
}
const joinAll = async () => {
  // B joins first: LocalNet hands the lobby to its first member when the owner leaves (scenario 8)
  const res = {};
  for (const i of ["B", "C", "D"]) {
    const nj = flow("net-join", i);
    res[i] = { join: nj.ok || nj.failed };
    await sleep(2500);
  }
  const lob = await until((s) => INSTS.every((i) => s[i] && s[i].inSession && (s[i].members || []).length === 4), { sec: 60, label: "lobby4" });
  return { ok: lob.ok && lob.s.A.host === true, flows: res, members: lob.s && lob.s.A && lob.s.A.members };
};
if (want("join")) {
  const r = await joinAll();
  check(`${part}: all four in A's lobby`, r.ok, r);
}
if (["instr", "s1", "s2", "s3", "s4", "s5", "s6", "s8", "s7prep", "s7"].some(want)) {
  const r = await par((i) => lua(i, INSTR));
  log({ quality: await par((i) => lua(i, "local ok, why = pcall(H.PARTY.setQuality, 360) return GT2J({ok = ok, why = why})")) });
  log({ instr: r });
  await learnIds();
  check(`${part}: Holo versions (A, B, C 1.3.0; D 1.2.0)`, ["A", "B", "C"].every((i) => r[i] && r[i].ver === "1.3.0") && r.D && r.D.ver === "1.2.0", r);
}

// ---------------------------------------------------------------- lobby scenarios
if (isLobby && want("s1")) {
  // 1. staging: before Start the host's queue is the staging queue; 1.3 members see it ("sq") and add to it; the 1.2
  // member sees nothing and cannot add before a party runs.
  const r = await par((i) => lua(i, `return GT2R(H.QUEUE.add('${{ A: V.bbb, B: V.sintel, C: V.tears, D: V.elephants }[i]}'))`));
  log({ s1adds: r });
  const w = await until((s) => urls(s.A.q).length === 3 && NEW.every((i) => same(ids(s[i].q), ids(s.A.q))), { sec: 45, label: "s1" });
  const s = w.s;
  const by = Object.fromEntries((s.A.q || []).map((x) => [x.u, x.bi]));
  check("1 staging: A, B, C add before Start; B and C mirror A's staging queue (same ids, version)", w.ok && NEW.every((i) => s[i].role === "none") &&
    by[V.bbb] == null && by[V.sintel] === idOf.B && by[V.tears] === idOf.C && s.B.qv === s.A.qv && s.C.qv === s.A.qv,
    { A: s.A.q, Bq: ids(s.B.q), Cq: ids(s.C.q), qv: [s.A.qv, s.B.qv, s.C.qv], adds: r });
  check("1 staging: D (Holo 1.2) is refused before Start and sees no staging queue", r.D && r.D.ok === false && (s.D.q || []).length === 0 && !urls(s.A.q).includes(V.elephants),
    { dAdd: r.D, dQueue: s.D.q });
  keys("B", "key F6;wait 1500");
  grab("B", "s1-staging-B");
  grab("A", "s1-staging-A");
  lua("B", "H.PARTY.setSetup(false) return 'closed'");
}

const BBB_M = V.bbb, SINTEL_M = V.sintel;
if (isLobby && want("s6")) {
  // 6. music: A adds a YouTube song, B (a member) adds another (madd of a media item, checked by the host); A plays the
  // first at 60 s; B and C follow it on the audio-only player. Drift = player position minus the followed target.
  const a = lua("A", `return GT2R(H.MUSIC.addLink('${BBB_M}'))`);
  await sleep(1500);
  const b = lua("B", `return GT2R(H.MUSIC.addLink('${SINTEL_M}'))`);
  log({ musicAdds: { A: a, B: b } });
  const w = await until((s) => (s.A.mq || []).filter((x) => x.k === "yt" && !x.ck).length >= 2 && ["B", "C"].every((i) => (s[i].mq || []).length === (s.A.mq || []).length), { sec: 120, label: "s6-queue" });
  const yt = (w.s.A.mq || []).find((x) => x.u && x.u.includes("aqz-KE-bpKQ"));
  const sb = (w.s.A.mq || []).find((x) => x.u && x.u.includes("eRsGyueVLvQ"));
  check("6 music: A's and B's YouTube songs pass the host's check; B and C see the same queue; D (1.2) drops the media items",
    w.ok && yt && sb && sb.bi === idOf.B && (w.s.D.mq || []).filter((x) => x.k).length === 0,
    { A: w.s.A.mq, B: ids(w.s.B.mq), C: ids(w.s.C.mq), D: w.s.D.mq, adds: { a, b } });
  if (yt) {
    log({ play: lua("A", `return GT2R(H.MUSIC.playItem(${yt.id}, 60000))`) });
    const pl = await until((s) => NEW.every((i) => s[i].ts && s[i].ts.paused === false && !s[i].ts.buf && s[i].ts.t > 61), { insts: NEW, sec: 120, label: "s6-playing" });
    await sleep(6000);
    const samples = [];
    for (let k = 0; k < 6; k++) {
      const s = await par((i) => (i === "D" ? lua(i, "return GT2J({ms = H.MUSIC.state()})") : lua(i, "local tp = H.TAPE.player() local st = tp and tp:state() return GT2J({t = st and st.time, drift = st and st.drift, paused = st and st.paused, audioOnly = st and st.audioOnly, buf = st and st.buffering, sync = st and st.syncAction, ms = H.MUSIC.state()})")));
      samples.push({ k, at: Date.now(), ...s });
      await sleep(4000);
    }
    dump("s6-drift-samples.json", samples);
    const drifts = samples.flatMap((x) => ["B", "C"].map((i) => x[i] && x[i].drift)).filter((d) => typeof d === "number");
    const maxAbs = drifts.length ? Math.max(...drifts.map(Math.abs)) : null;
    const audioOnly = samples.every((x) => NEW.every((i) => x[i] && x[i].audioOnly === true));
    check("6 music sync: B and C follow A's YouTube song with |drift| under 0.3 s (6 samples each), audio-only players",
      pl.ok && drifts.length >= 10 && maxAbs < 0.3 && audioOnly, { maxAbsDrift: maxAbs, drifts, audioOnly, playing: pl.ok });
    // audible on B (WASAPI loopback of B's game and its helper)
    const au = pt("audio", "--lease", lease, "--inst", "B", "--label", "gtho2-s6-B", "--seconds", "5", "--timeout", "90");
    log({ audioB: { ok: au.ok, rmsDb: au.rmsDb, file: au.file } });
    out.audioB = { rmsDb: au.rmsDb };
    // the 1.2 member's mneed loop: D asks every 3 s while ms.i names a song it dropped; the 1.3 host sends it the
    // queue pages again only when the queue changed (design 4.4)
    const s0 = await snapAll("s6-mneed-0");
    await sleep(45000);
    const s1 = await snapAll("s6-mneed-1");
    const dNeed = cnt(s1.D, "sent", idOf.A, "mneed") - cnt(s0.D, "sent", idOf.A, "mneed");
    const aNeedIn = cnt(s1.A, "recv", idOf.D, "mneed") - cnt(s0.A, "recv", idOf.D, "mneed");
    const aMqToD = cnt(s1.A, "sent", idOf.D, "mq") - cnt(s0.A, "sent", idOf.D, "mq");
    const pendD = s1.A.pending && s1.A.pending[idOf.D];
    // a queue change: one more page set for D
    log({ addAfter: lua("C", `return GT2R(H.MUSIC.addLink('${V.cosmos}'))`) });
    await until((s) => (s.A.mq || []).some((x) => x.u && x.u.includes("Y-rmzh0PI3c") && !x.ck), { insts: ["A"], sec: 90 });
    await sleep(12000);
    const s2 = await snapAll("s6-mneed-2");
    const aMqToD2 = cnt(s2.A, "sent", idOf.D, "mq") - cnt(s1.A, "sent", idOf.D, "mq");
    check("6 mneed loop: D (1.2) asks (mneed) while A plays a media song, A sends it no pages while the queue is unchanged, and one page set after a change; NET.pending(D) stays small",
      dNeed >= 3 && aNeedIn >= 3 && aMqToD === 0 && aMqToD2 >= 1 && aMqToD2 <= 3 && pendD && pendD.all <= 4,
      { window45s: { dSentMneed: dNeed, aReceivedMneed: aNeedIn, aSentMqToD: aMqToD }, afterChange12s: { aSentMqToD: aMqToD2 }, pendingD: pendD, pendingAll: s1.A.pending });
    grab("B", "s6-music-B");
    lua("A", "H.MUSIC.stop() return 'stopped'");
  }
}

if (isLobby && want("s2")) {
  // 2. Start: the staging queue becomes the party queue; every member joins (autoJoin) and plays the first item.
  log({ start: lua("A", "return GT2R(H.PARTY.start())") });
  const st = await until((s) => s.A.role === "host" && MEMBERS.every((i) => s[i].role === "peer" && s[i].cur === s.A.cur && s[i].ps && s[i].ps.paused === false && !s[i].ps.buf), { sec: 150, label: "s2-started" });
  // the followers converge after the start (a seek, then 5 % nudges): sample from the start for 50 s, judge the last 25 s
  const dr = [];
  const tS = Date.now();
  while (Date.now() - tS < 50000) { const s = await par((i) => lua(i, "local p = H.PARTY.player() local st = p and p:state() return GT2J({t = st and st.time, drift = st and st.drift, paused = st and st.paused, sync = st and st.syncAction})")); dr.push({ sec: (Date.now() - tS) / 1000, ...s }); await sleep(2500); }
  dump("s2-video-drift.json", dr);
  const late = dr.filter((x) => x.sec >= 25);
  const per = Object.fromEntries(MEMBERS.map((i) => [i, late.map((x) => x[i] && x[i].drift).filter((d) => typeof d === "number")]));
  const mx = Object.fromEntries(MEMBERS.map((i) => [i, per[i].length ? Math.max(...per[i].map(Math.abs)) : null]));
  check("2 start: the party plays on all four (D on Holo 1.2 too); steady video drift (25-50 s after the start) under 0.3 s on B, C and D",
    st.ok && MEMBERS.every((i) => per[i].length >= 4 && mx[i] < 0.3), { maxAbsLate: mx, late: per, roles: st.s && INSTS.map((i) => st.s[i] && st.s[i].role) });
  // B removes C's item (not playing): notice on A, B, C (C may undo); D's queue follows
  let s = await snapAll("s2-before");
  const cItem = (s.A.q || []).find((x) => x.bi === idOf.C);
  const n0 = Object.fromEntries(NEW.map((i) => [i, evOf(s[i], "party.notice").length]));
  log({ rmOther: lua("B", `return GT2R(H.PARTY.requestRemove(${cItem && cItem.id}))`) });
  let w = await until((x) => !ids(x.A.q).includes(cItem.id) && MEMBERS.every((i) => same(ids(x[i].q), ids(x.A.q))) && NEW.every((i) => evOf(x[i], "party.notice").length > n0[i]), { sec: 30, label: "s2-removed" });
  const noteC = w.s && w.s.C.notice;
  check("2 remove: B removes C's item; it leaves all four queues; A, B and C get the notice naming both; C (the adder) may undo",
    w.ok && noteC && noteC.un === true && /removed/.test(noteC.text) && NEW.every((i) => w.s[i].notice && /removed/.test(w.s[i].notice.text)),
    { notices: w.s && Object.fromEntries(NEW.map((i) => [i, w.s[i].notice])), queues: w.s && Object.fromEntries(INSTS.map((i) => [i, ids(w.s[i].q)])) });
  grab("C", "s2-notice-C");
  // C undoes: the host puts it back at its old index with its attribution (a new id)
  log({ undo: lua("C", "return GT2R(H.PARTY.undoLast())") });
  w = await until((x) => (x.A.q || []).some((y) => y.u === cItem.u && y.bi === idOf.C) && MEMBERS.every((i) => same(urls(x[i].q), urls(x.A.q))), { sec: 30, label: "s2-undone" });
  check("2 undo: C's undo puts the item back for everyone, attribution kept; 'put back' notice",
    w.ok && NEW.every((i) => w.s[i].notice && /put back/.test(w.s[i].notice.text)), { notices: w.s && Object.fromEntries(NEW.map((i) => [i, w.s[i].notice])), A: w.s && w.s.A.q });
  // skip: B removes the playing item (A's)
  s = await snapAll("s2-before-skip");
  const playing = s.A.cur;
  log({ skip: lua("B", `return GT2R(H.PARTY.requestRemove(${playing}))`) });
  w = await until((x) => x.A.cur && x.A.cur !== playing && !ids(x.A.q).includes(playing) && MEMBERS.every((i) => x[i].cur === x.A.cur && x[i].ps && x[i].ps.paused === false), { sec: 90, label: "s2-skipped" });
  check("2 skip: B removes the playing item: all four move to the next item (D too); 'skipped' notice on A, B, C",
    w.ok && NEW.every((i) => w.s[i].notice && /skipped/.test(w.s[i].notice.text)), { cur: w.s && Object.fromEntries(INSTS.map((i) => [i, w.s[i].cur])), notices: w.s && Object.fromEntries(NEW.map((i) => [i, w.s[i].notice])) });
}

if (isLobby && want("s3")) {
  // 3. D (Holo 1.2) adds an item while the party runs and removes it again (own items only in 1.2)
  log({ dAdd: lua("D", `return GT2R(H.QUEUE.add('${V.spring}'))`) });
  let w = await until((x) => INSTS.every((i) => urls(x[i].q).includes(V.spring)), { sec: 45, label: "s3-added" });
  const it = w.s && (w.s.A.q || []).find((x) => x.u === V.spring);
  check("3 D adds: the 1.2 member's add reaches A and every queue, attributed to D", w.ok && it && it.bi === idOf.D, { item: it });
  log({ dRemove: lua("D", `return GT2R(H.PARTY.requestRemove(${it && it.id}))`) });
  w = await until((x) => INSTS.every((i) => !urls(x[i].q).includes(V.spring)), { sec: 45, label: "s3-removed" });
  const other = w.s && (w.s.D.q || []).find((x) => x.bi && x.bi !== idOf.D);
  const r = other ? lua("D", `return GT2R(H.PARTY.requestRemove(${other.id}))`) : null;
  check("3 D removes its own item: gone from all four queues; D's 1.2 UI still refuses others' items locally (not-yours)",
    w.ok && r && r.ok === false && r.why === "not-yours", { removeOther: r, dQueue: w.s && w.s.D.q });
}

if (isLobby && want("s4")) {
  // 4. rates. A adds 24 library songs (Spotify track URIs, no network); B removes them (others' items).
  const list = Array.from({ length: 24 }, (_, n) => `{uri = 'spotify:track:${fakeTrack(n + 1)}', name = 'gtho2 song ${n + 1}', artists = 'gtho2', durationMs = 180000}`).join(", ");
  log({ addLocal: lua("A", `return GT2R(H.MUSIC.addLocal({${list}}))`) });
  let w = await until((x) => ["B", "C", "D"].every((i) => (x[i].mq || []).filter((y) => /^spotify:/.test(y.u || "")).length === 24), { sec: 60, label: "s4-songs" });
  check("4 set-up: 24 of A's library songs reach B, C and D (D's 1.2 shows Spotify items)", w.ok, { counts: w.s && Object.fromEntries(INSTS.map((i) => [i, (w.s[i].mq || []).length])) });
  const songs = ((w.s && w.s.B.mq) || []).filter((y) => /^spotify:/.test(y.u || "")).map((y) => y.id);
  // (a) token bucket: 3 removes in one frame: 2 tokens, the third is refused with "rate"
  const b0 = await snap("B");
  const rr0 = evOf(b0, "party.removeResult").length;
  log({ burst: lua("B", `local r = {} for _, id in ipairs({${songs.slice(0, 3).join(",")}}) do r[#r + 1] = {H.MUSIC.requestRemove(id)} end return GT2J(r)`) });
  w = await until((x) => evOf(x.B, "party.removeResult").length > rr0, { insts: ["B", "A"], sec: 20, label: "s4-burst" });
  const gone = (w.s && songs.slice(0, 3).filter((id) => !ids(w.s.B.mq).includes(id)).length) || 0;
  const rate1 = w.s && evOf(w.s.B, "party.removeResult").slice(rr0);
  check("4 rate (bucket): 3 removes of others' songs at once: 2 go, the third is refused with 'rate' (rmr to B)", w.ok && gone === 2 && rate1.some((e) => e.a === "m" && e.b === "rate"), { gone, refusals: rate1 });
  // (b) 12 in 60 s: one remove every 3.2 s until the host pauses B's removes; then one more is refused
  let accepted = gone, k = 3, paused = null;
  const t0 = Date.now();
  while (Date.now() - t0 < 75000 && k < songs.length) {
    await sleep(3200);
    lua("B", `return GT2R(H.MUSIC.requestRemove(${songs[k++]}))`);
    await sleep(600);
    const a = await snap("A");
    accepted = 24 - (a.mq || []).filter((y) => /^spotify:/.test(y.u || "")).length;
    paused = evOf(a, "party.toast", /removes are paused/)[0] || null;
    if (paused) break;
  }
  const b1 = await snap("B");
  const rr1 = evOf(b1, "party.removeResult").length;
  await sleep(3500);
  lua("B", `return GT2R(H.MUSIC.requestRemove(${songs[k++]}))`);
  w = await until((x) => evOf(x.B, "party.removeResult").length > rr1, { insts: ["B"], sec: 15, label: "s4-paused" });
  const a2 = await snap("A");
  const after = 24 - (a2.mq || []).filter((y) => /^spotify:/.test(y.u || "")).length;
  check("4 rate lock: 12 removes of others' items within 60 s pause B's removes for 60 s (host toast), the next remove is refused with 'rate'",
    !!paused && accepted === 12 && w.ok && after === accepted && evOf(w.s.B, "party.removeResult").slice(rr1).some((e) => e.b === "rate"),
    { accepted, toast: paused, afterExtra: after, refusal: w.s && evOf(w.s.B, "party.removeResult").slice(rr1), secs: (Date.now() - t0) / 1000 });
}

if (isLobby && want("s5")) {
  // 5. member lock: A locks C; C's adds and removes are refused (locally, and by the host for a forced request); unlock
  log({ lock: lua("A", `return GT2R(H.PARTY.setLock('${idOf.C}', true))`) });
  let w = await until((x) => x.C.locked === true, { insts: ["C"], sec: 20 });
  const addR = lua("C", `return GT2R(H.QUEUE.add('${V.agent}'))`);
  const mR = lua("C", `return GT2R(H.MUSIC.addLink('${V.hero}'))`);
  const s0 = await snap("A");
  const victim = (s0.q || []).find((x) => x.bi !== idOf.C && x.id !== s0.cur);
  const c0 = await snap("C");
  const rr0 = evOf(c0, "party.removeResult").length;
  const locRm = lua("C", `return GT2R(H.PARTY.requestRemove(${victim && victim.id}))`);
  // bypass C's own check: the raw request, as an older or modified client could send it
  lua("C", `H.NET.post(H.NET.hostId(), {t = 'rm', id = ${victim && victim.id}}) return 'sent'`);
  const w2 = await until((x) => evOf(x.C, "party.removeResult").length > rr0, { insts: ["C"], sec: 20, label: "s5-locked" });
  const a1 = await snap("A");
  keys("C", "key F6;wait 1500");
  grab("C", "s5-locked-C");
  lua("C", "H.PARTY.setSetup(false) return 'closed'");
  check("5 lock: C is locked: its add, music add and remove are refused locally ('locked'); a forced remove is refused by the host (rmr locked); the item stays",
    w.ok && addR && addR.ok === false && addR.why === "locked" && mR && mR.ok === false && mR.why === "locked" && locRm && locRm.why === "locked" &&
    w2.ok && evOf(w2.s.C, "party.removeResult").slice(rr0).some((e) => e.b === "locked") && ids(a1.q).includes(victim.id),
    { add: addR, musicAdd: mR, remove: locRm, refusal: w2.s && evOf(w2.s.C, "party.removeResult").slice(rr0) });
  log({ unlock: lua("A", `return GT2R(H.PARTY.setLock('${idOf.C}', false))`) });
  w = await until((x) => x.C.locked === false, { insts: ["C"], sec: 20 });
  log({ addAfter: lua("C", `return GT2R(H.QUEUE.add('${V.agent}'))`) });
  // before Start the item lands in the staging queue, which only the 1.3 members see; with a party running D sees it too
  const party = (await snap("A")).role === "host";
  w = await until((x) => (party ? INSTS : NEW).every((i) => urls(x[i].q).includes(V.agent)), { sec: 45, label: "s5-unlocked" });
  check("5 unlock: C adds again and the item reaches A, B and C (and D when a party runs)", w.ok, { A: w.s && w.s.A.q, party });
}

if (isLobby && want("s8")) {
  // 8. the host leaves the lobby (ESC, RETURN on A). LocalNet hands the lobby to its first member (B) and Holo on B
  // adopts both queues at once (new ids, attribution kept; "Continue party" offered); WUM itself then ends the
  // session for every member ("This session is no longer available"), and B keeps the adopted queue as its own.
  const s0 = await snapAll("s8-before");
  const vA = (s0.A.q || []).map((x) => `${x.u}|${x.bi || ""}`).sort();
  const mA = (s0.A.mq || []).filter((x) => !x.ck).map((x) => `${x.u}|${x.bi || ""}`).sort();
  const marks = Object.fromEntries(["B", "C", "D"].map((i) => [i, pt("logs", "--lease", lease, "--inst", i, "--mark").mark]));
  keys("A", "key ESCAPE;wait 2500;key RETURN;wait 3000");
  await sleep(6000);
  const s1 = await snapAll("s8-after");
  const owner = Object.fromEntries(["B", "C", "D"].map((i) => [i, (pt("logs", "--lease", lease, "--inst", i, "--src", "melange", "--since", marks[i], "--grep", "LocalNet: .*(owner is now|ownership handed|left lobby|claims ownership)", "--limit", "20").lines || []).map((l) => l.slice(0, 160))]));
  const b = s1.B;
  const vB = ((b && b.q) || []).map((x) => `${x.u}|${x.bi || ""}`).sort();
  const mB = ((b && b.mq) || []).map((x) => `${x.u}|${x.bi || ""}`).sort();
  const prompt = evOf(b, "party.continuePrompt").length > 0;
  grab("B", "s8-new-owner-B");
  check("8 host leaves: the lobby passes to B, whose Holo adopts the video and music queues with attribution (same links, same adders) and offers Continue",
    owner.B.some((l) => /owner is now JoinB|ownership handed to us/.test(l)) && same(vA, vB) && same(mA, mB) && (prompt || s0.A.role === "none"),
    { ownerLines: owner, videoA: vA, videoB: vB, musicA: mA.length, musicB: mB.length, continuePrompt: prompt, inSessionAfter: Object.fromEntries(["B", "C", "D"].map((i) => [i, s1[i] && s1[i].inSession])) });
}
if (isLobby && want("rehost")) {
  // WUM ended the session for B, C and D: dismiss the dialog, A hosts again, the three join (for the match part)
  for (const i of ["B", "C", "D"]) keys(i, "key RETURN;wait 2500");
  await sleep(2000);
  const h = await host4();
  const j = h.ok ? await joinAll() : { ok: false };
  check(`${part}: after scenario 8, A hosts again and B, C, D rejoin`, h.ok && j.ok, { host: h.lines, join: j });
  if (j.ok) { await par((i) => lua(i, INSTR)); await par((i) => lua(i, "local ok = pcall(H.PARTY.setQuality, 360) return GT2J({ok = ok})")); }
}

// ---------------------------------------------------------------- match
if (isMatch && want("s7prep")) {
  // a party with three items, so the match has something to add to and remove from (the lobby part's queue is cleared)
  lua("A", "H.PARTY.stop() H.QUEUE.clear() H.MUSIC.stop() return 'ok'");
  await sleep(1500);
  lua("A", `H.QUEUE.add('${V.bbb}') return 'ok'`);
  await sleep(1200);
  lua("B", `H.QUEUE.add('${V.sintel}') return 'ok'`);
  await sleep(1200);
  lua("C", `H.QUEUE.add('${V.tears}') return 'ok'`);
  await until((x) => urls(x.A.q).length >= 3, { insts: ["A"], sec: 40 });
  log({ start: lua("A", "return GT2R(H.PARTY.start())") });
  const w = await until((x) => MEMBERS.every((i) => x[i].role === "peer" && x[i].cur === x.A.cur && x[i].ps && !x[i].ps.buf), { sec: 150, label: "s7-party" });
  // four games decoding the party video on one loaded box hung the host for 12-30 s twice (then a crash): with
  // --pause-party the party is paused once everyone joined (members' adds and removes need a running party, not playback)
  if (argv.includes("--pause-party") && w.ok) { log({ pause: lua("A", "return GT2R(H.PARTY.togglePlay())") }); await sleep(3000); }
  check("7 prep: the party runs on all four before the match", w.ok, { roles: w.s && INSTS.map((i) => w.s[i] && [w.s[i].role, w.s[i].cur]), paused: argv.includes("--pause-party") });
}
if (isMatch && want("ready")) {
  const rs = {};
  for (const i of ["B", "C", "D", "A"]) { rs[i] = flow("ready", i, 120); await sleep(1500); }
  const t0 = Date.now();
  let started = {};
  while (Date.now() - t0 < 150000) {
    started = Object.fromEntries(INSTS.map((i) => [i, (pt("logs", "--lease", lease, "--inst", i, "--src", "melange", "--grep", "===== match 1 in progress", "--limit", "5").lines || []).length > 0]));
    if (INSTS.every((i) => started[i])) break;
    await sleep(4000);
  }
  check("7: the 4-peer LocalNet match starts on all four", INSTS.every((i) => started[i]), { ready: Object.fromEntries(Object.entries(rs).map(([k, v]) => [k, v.ok || v.failed])), started });
}
if (isMatch && want("s7")) {
  // 7. during 6+ online turns, a member that is not on turn opens the panel (F6) and the pointer (F7) and adds or
  // removes; every queue follows. The four machines' turns come from the probe (pt turn wait).
  const plan = [
    { who: "B", act: "add", url: V.elephants }, { who: "C", act: "rmOther" }, { who: "D", act: "add", url: V.cosmos },
    { who: "D", act: "rmOwn", url: V.cosmos }, { who: "C", act: "add", url: V.spring }, { who: "B", act: "rmOwn", url: V.elephants },
    { who: "C", act: "rmOwn", url: V.spring },
  ];
  let after = 0, done = [], k = 0, turns = 0;
  const t0 = Date.now();
  while (Date.now() - t0 < 600000 && (turns < 7 || k < plan.length)) {
    const tw = pt("turn", "wait", "--lease", lease, "--after", String(after), "--sec", "110", "--timeout", "130");
    if (!tw.ok) { log({ turnWait: tw.why || tw.error }); break; }
    after = tw.turn; turns++;
    log({ turn: tw.turn, local: tw.local, team: tw.team });
    if (k < plan.length) {
      let p = plan[k];
      if (p.who === tw.local) p = { ...p, who: p.who === "C" ? "B" : "C" }; // the active machine plays; a spectator edits
      const pre = await snapAll(`s7-t${tw.turn}-pre`);
      keys(p.who, "key F6;wait 800;key F7;wait 800");
      const g = grab(p.who, `s7-t${tw.turn}-${p.who}`);
      let r, expect;
      if (p.act === "add") { r = lua(p.who, `return GT2R(H.QUEUE.add('${p.url}'))`); expect = (x) => INSTS.every((i) => urls(x[i].q).includes(p.url)); }
      else if (p.act === "rmOwn") {
        const it = (pre[p.who].q || []).find((x) => x.u === p.url);
        r = lua(p.who, `return GT2R(H.PARTY.requestRemove(${it && it.id}))`);
        expect = (x) => INSTS.every((i) => !urls(x[i].q).includes(p.url));
      } else {
        const it = (pre.A.q || []).find((x) => x.bi && x.bi !== idOf[p.who] && x.id !== pre.A.cur);
        r = lua(p.who, `return GT2R(H.PARTY.requestRemove(${it && it.id}))`);
        expect = (x) => it && INSTS.every((i) => !urls(x[i].q).includes(it.u));
      }
      const w = await until(expect, { sec: 25, label: `s7-t${tw.turn}-post` });
      lua(p.who, "H.PARTY.setSetup(false) return 'closed'");
      keys(p.who, "key F7;wait 300");
      done.push({ turn: tw.turn, active: tw.local, who: p.who, act: p.act, r, ok: w.ok, shot: g.file || g.name });
      log({ s7: done[done.length - 1] });
      k++;
    }
  }
  dump("s7-actions.json", done);
  check("7 in match: adds and removes from the panel (F6/F7) on spectating members during 6+ online turns; every queue follows",
    turns >= 6 && done.length >= 6 && done.every((x) => x.ok), { turns, actions: done });
  out.turns = turns;
}
if (isMatch && want("desync")) {
  const res = {};
  for (const x of ["B", "C", "D"]) {
    const r = ptAt(PT2, ["desync", "--lease", lease, "--peers", `A,${x}`, "--exempt", "holo,va-probe", "--turns", "6", "--timeout", "200"]);
    res[x] = { verdict: r.verdict, failed: r.failed, checks: r.checks, error: r.error };
  }
  dump("desync.json", res);
  check("7 desync: pt desync PASS for A-B, A-C and A-D (diverged=0, no aborts, same turn-end ticks, 6+ turns)",
    ["B", "C", "D"].every((x) => res[x].verdict === "PASS"), Object.fromEntries(Object.entries(res).map(([k, v]) => [k, { verdict: v.verdict, failed: v.failed, error: v.error }])));
}
if (want("logs")) {
  // Holo errors on every machine (mod log records at error level, and Lua errors in Melange.log naming holo)
  const errs = {};
  for (const i of INSTS) {
    const r = pt("logs", "--lease", lease, "--inst", i, "--cat", "mod", "--mod", "holo", "--limit", "5000");
    const recs = (r.records || []).filter((j) => /error/i.test(String(j.lvl || j.level || "")) || /lua error|attempt to|stack traceback/i.test(JSON.stringify(j.msg || j.data || "")));
    const m = pt("logs", "--lease", lease, "--inst", i, "--src", "melange", "--grep", "(?i)(holo).*(error|traceback)|lua error.*holo", "--limit", "200");
    errs[i] = { mod: recs.slice(0, 20), melange: (m.lines || []).slice(0, 20), modCount: recs.length, melCount: (m.lines || []).length };
  }
  dump(`holo-errors-${part}.json`, errs);
  check(`${part}: no Holo Lua errors on any machine (D on 1.2 included)`, INSTS.every((i) => errs[i].modCount === 0 && errs[i].melCount === 0),
    Object.fromEntries(INSTS.map((i) => [i, { mod: errs[i].modCount, melange: errs[i].melCount, first: errs[i].mod[0] || errs[i].melange[0] || null }])));
}
save();
console.log(JSON.stringify({ done: true, part, checks: Object.fromEntries(Object.entries(out.checks).map(([k, v]) => [k, v.ok])) }));
