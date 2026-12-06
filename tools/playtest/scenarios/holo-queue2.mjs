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
const isLobby = true, isMatch = part !== "lobby";
const INSTS = ["A", "B"], MEMBERS = ["B"], NEW = ["A", "B"];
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
try { const prev = JSON.parse(fs.readFileSync(path.join(outDir, `checks2-${part}.json`), "utf8")); if (prev.lease === lease) { out.checks = prev.checks || {}; out.steps = prev.steps || []; } } catch { /* first call */ }
const save = () => fs.writeFileSync(path.join(outDir, `checks2-${part}.json`), JSON.stringify(out, null, 1));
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

// ---------------------------------------------------------------- set-up (2 peers)
// The video queue takes YouTube and magnet links only (wum.media.classify). YouTube playback is bot-blocked from this
// box's IP since fx-ho, so the queue mechanics are judged and the party's playback is recorded as a fact, not a check.
const AV = {
  bbb: "https://www.youtube.com/watch?v=aqz-KE-bpKQ",
  sintel: "https://www.youtube.com/watch?v=eRsGyueVLvQ",
  tears: "https://www.youtube.com/watch?v=R6MlUcmOul8",
  elephants: "https://www.youtube.com/watch?v=TLkA0RELQ1g",
  cosmos: "https://www.youtube.com/watch?v=Y-rmzh0PI3c",
  caminandes: "https://www.youtube.com/watch?v=Z4C82eyhwgU",
};
if (want("deploy")) {
  const r = pt("deploy", "--lease", lease, "--build", build, "--mods", `holo=${holo13},va-probe=${PROBE},foldspace=${FOLD}`,
    "--only", "holo,va-probe,foldspace", "--exempt", "holo,va-probe", "--ini", "Rules.Dir=Melange/rules-va27", "--timeout", "300");
  dump("deploy.json", r);
  check("deploy (the RC build, Holo 1.3 test copy on A and B)", r.ok === true, { error: r.error });
}
const bootNet = async (i) => {
  const l = await ptA("launch", "--lease", lease, "--inst", i, "--timeout", "300");
  if (!l.ok) return { launch: l.error || false };
  const b = await ptA("flow", "boot", "--lease", lease, "--inst", i, "--run-id", `va27ho-${part}`, "--shot-dir", outDir, "--timeout", "300");
  if (!b.ok) return { launch: true, boot: b.failed || false };
  let nb = await ptA("flow", "net-boot", "--lease", lease, "--inst", i, "--run-id", `va27ho-${part}`, "--shot-dir", outDir, "--timeout", "300");
  if (!nb.ok) { nb = await ptA("flow", "net-boot", "--lease", lease, "--inst", i, "--run-id", `va27ho-${part}`, "--shot-dir", outDir, "--timeout", "300"); }
  return { launch: true, pid: l.pid, boot: true, netBoot: nb.ok || nb.failed };
};
if (want("lobby")) {
  const rs = Object.fromEntries(await Promise.all(INSTS.map(async (i) => [i, await bootNet(i)])));
  dump("launch.json", rs);
  const nh = rs.A.netBoot === true ? flow("net-host", "A") : { ok: false };
  await sleep(2000);
  const nj = nh.ok ? flow("net-join", "B") : { ok: false };
  const lob = nj.ok ? await until((s) => INSTS.every((i) => s[i] && s[i].inSession && (s[i].members || []).length === 2), { sec: 60, label: "lobby2" }) : { ok: false };
  check("A hosts and B joins a 2-player LocalNet lobby", rs.A.netBoot === true && rs.B.netBoot === true && nh.ok && nj.ok && lob.ok, { rs, host: nh.ok || nh.failed, join: nj.ok || nj.failed });
}
if (["instr", "s1", "s2", "s4", "s5", "match", "s7"].some(want)) {
  const r = await par((i) => lua(i, INSTR));
  log({ instr: r });
  await learnIds();
  check("Holo 1.3.0 on A and B", INSTS.every((i) => r[i] && r[i].ver === "1.3.0"), r);
}
if (want("s1")) {
  const r = await par((i) => lua(i, `return GT2R(H.QUEUE.add('${{ A: AV.bbb, B: AV.sintel }[i]}'))`));
  log({ s1adds: r });
  const w = await until((s) => urls(s.A.q).length === 2 && same(ids(s.B.q), ids(s.A.q)), { sec: 60, label: "s1" });
  const by = w.s ? Object.fromEntries((w.s.A.q || []).map((x) => [x.u, x.bi])) : {};
  check("1 staging: A and B add before Start; B mirrors A's staging queue (same ids and version), B's item credited to B",
    w.ok && w.s.B.qv === w.s.A.qv && by[AV.sintel] === idOf.B, { A: w.s && w.s.A.q, B: w.s && ids(w.s.B.q), adds: r });
  keys("B", "key F6;wait 1500"); grab("B", "s1-staging-B"); lua("B", "H.PARTY.setSetup(false) return 'closed'");
}
if (want("s2")) {
  lua("A", `return GT2R(H.QUEUE.add('${AV.tears}'))`);
  await until((s) => urls(s.A.q).length >= 3, { insts: ["A"], sec: 40 });
  log({ quality: await par((i) => lua(i, "local ok, why = pcall(H.PARTY.setQuality, 360) return GT2J({ok = ok, why = why})")) });
  log({ start: lua("A", "return GT2R(H.PARTY.start())") });
  const st = await until((s) => s.A.role === "host" && s.B.role === "peer" && s.B.cur === s.A.cur, { sec: 120, label: "s2-started" });
  const play = await until((s) => INSTS.every((i) => s[i].ps && s[i].ps.paused === false && !s[i].ps.buf && s[i].ps.t > 2), { sec: 20, label: "s2-playing" });
  check("2 start: the party runs on A (host) and B (peer) on the same item", st.ok, { roles: st.s && INSTS.map((i) => st.s[i] && [st.s[i].role, st.s[i].cur]) });
  log({ fact: "2 playback (not judged: YouTube is bot-blocked here)", playing: play.ok, ps: play.s && Object.fromEntries(INSTS.map((i) => [i, play.s[i] && play.s[i].ps])) });
  const s = await snapAll("s2-before");
  // an item A added that is not playing (an unplayable YouTube item is skipped by the party, so the current one moves)
  const aItem = (s.A.q || []).find((x) => !x.bi && x.id !== s.A.cur) || (s.A.q || []).find((x) => x.bi !== idOf.B && x.id !== s.A.cur);
  const n0 = Object.fromEntries(NEW.map((i) => [i, evOf(s[i], "party.notice").length]));
  log({ rmOther: lua("B", `return GT2R(H.PARTY.requestRemove(${aItem && aItem.id}))`) });
  let w = await until((x) => aItem && !ids(x.A.q).includes(aItem.id) && same(ids(x.B.q), ids(x.A.q)) && NEW.every((i) => evOf(x[i], "party.notice").length > n0[i]), { sec: 30, label: "s2-removed" });
  const noteA = w.s && w.s.A.notice;
  check("2 remove: B removes A's queued item; it leaves both queues; both get the notice; A (the adder) may undo",
    w.ok && noteA && noteA.un === true && /removed/.test(noteA.text) && /removed/.test((w.s.B.notice || {}).text || ""), { item: aItem, notices: w.s && Object.fromEntries(NEW.map((i) => [i, w.s[i] && w.s[i].notice])) });
  // The undo window is 20 s from the notice. On a loaded box a docshot plus one pt call took longer (va-27 g3: undo
  // "unknown", the notice had expired), so the shot runs beside the undo instead of before it.
  const shotA = ptA("grab", "--lease", lease, "--inst", "A", "--label", "gtho2-s2-notice-A", "--via", "docshot", "--timeout", "60");
  log({ undo: lua("A", "return GT2R(H.PARTY.undoLast())") });
  await shotA;
  w = await until((x) => aItem && (x.A.q || []).some((y) => y.u === aItem.u) && same(urls(x.B.q), urls(x.A.q)) && NEW.every((i) => x[i].notice && /put back/.test(x[i].notice.text)), { sec: 30, label: "s2-undone" });
  check("2 undo: A's undo puts the item back for both with a 'put back' notice", w.ok, { notices: w.s && Object.fromEntries(NEW.map((i) => [i, w.s[i] && w.s[i].notice])), A: w.s && w.s.A.q });
}
if (want("s4")) {
  const list = Array.from({ length: 24 }, (_, n) => `{uri = 'spotify:track:${fakeTrack(n + 1)}', name = 'va27 song ${n + 1}', artists = 'va27', durationMs = 180000}`).join(", ");
  log({ addLocal: lua("A", `return GT2R(H.MUSIC.addLocal({${list}}))`) });
  const w = await until((x) => (x.B.mq || []).filter((y) => /^spotify:/.test(y.u || "")).length === 24, { sec: 60, label: "s4-songs" });
  check("4 music queue: 24 of A's library songs reach B", w.ok, { counts: w.s && Object.fromEntries(INSTS.map((i) => [i, (w.s[i].mq || []).length])) });
  const songs = ((w.s && w.s.B.mq) || []).filter((y) => /^spotify:/.test(y.u || "")).map((y) => y.id);
  const b0 = await snap("B");
  const rr0 = evOf(b0, "party.removeResult").length;
  log({ burst: lua("B", `local r = {} for _, id in ipairs({${songs.slice(0, 3).join(",")}}) do r[#r + 1] = {H.MUSIC.requestRemove(id)} end return GT2J(r)`) });
  const w2 = await until((x) => evOf(x.B, "party.removeResult").length > rr0, { insts: ["B", "A"], sec: 20, label: "s4-burst" });
  const gone = (w2.s && songs.slice(0, 3).filter((id) => !ids(w2.s.B.mq).includes(id)).length) || 0;
  const rate1 = (w2.s && evOf(w2.s.B, "party.removeResult").slice(rr0)) || [];
  check("4 rate (bucket): 3 removes of A's songs at once: 2 go, the third is refused with 'rate'", w2.ok && gone === 2 && rate1.some((e) => e.a === "m" && e.b === "rate"), { gone, refusals: rate1 });
}
if (want("s5")) {
  log({ lock: lua("A", `return GT2R(H.PARTY.setLock('${idOf.B}', true))`) });
  let w = await until((x) => x.B.locked === true, { insts: ["B"], sec: 20 });
  const addR = lua("B", `return GT2R(H.QUEUE.add('${AV.elephants}'))`);
  const s0 = await snap("A");
  const victim = (s0.q || []).find((x) => x.bi !== idOf.B && x.id !== s0.cur);
  const c0 = await snap("B");
  const rr0 = evOf(c0, "party.removeResult").length;
  const locRm = lua("B", `return GT2R(H.PARTY.requestRemove(${victim && victim.id}))`);
  lua("B", `H.NET.post(H.NET.hostId(), {t = 'rm', id = ${victim && victim.id}}) return 'sent'`);
  const w2 = await until((x) => evOf(x.B, "party.removeResult").length > rr0, { insts: ["B"], sec: 20, label: "s5-locked" });
  const a1 = await snap("A");
  check("5 lock: B is locked: its add and remove are refused locally ('locked'); a forced remove is refused by the host; the item stays",
    w.ok && addR && addR.ok === false && addR.why === "locked" && locRm && locRm.why === "locked" && w2.ok &&
    evOf(w2.s.B, "party.removeResult").slice(rr0).some((e) => e.b === "locked") && victim && ids(a1.q).includes(victim.id),
    { add: addR, remove: locRm, victim, refusal: w2.s && evOf(w2.s.B, "party.removeResult").slice(rr0) });
  log({ unlock: lua("A", `return GT2R(H.PARTY.setLock('${idOf.B}', false))`) });
  w = await until((x) => x.B.locked === false, { insts: ["B"], sec: 20 });
  log({ addAfter: lua("B", `return GT2R(H.QUEUE.add('${AV.elephants}'))`) });
  w = await until((x) => INSTS.every((i) => urls(x[i].q).includes(AV.elephants)), { sec: 45, label: "s5-unlocked" });
  check("5 unlock: B adds again and the item reaches both queues", w.ok, { A: w.s && w.s.A.q });
}
if (want("match")) {
  log({ pause: lua("A", "local ok, why = pcall(H.PARTY.togglePlay) return GT2J({ok = ok, why = why})") }); // edits need a running party, not playback
  const rs = {};
  for (const i of ["B", "A"]) { rs[i] = flow("ready", i, 120); await sleep(1500); }
  const t0 = Date.now();
  let started = {};
  while (Date.now() - t0 < 150000) {
    started = Object.fromEntries(INSTS.map((i) => [i, (pt("logs", "--lease", lease, "--inst", i, "--src", "melange", "--grep", "===== match 1 in progress", "--limit", "5").lines || []).length > 0]));
    if (INSTS.every((i) => started[i])) break;
    await sleep(4000);
  }
  check("7: the LocalNet match starts on both", INSTS.every((i) => started[i]), { ready: Object.fromEntries(Object.entries(rs).map(([k, v]) => [k, v.ok || v.failed])), started });
}
if (want("s7")) {
  const nTurns = Number(arg("turns", "4"));
  const plan = [{ act: "add", url: AV.cosmos }, { act: "rm", url: AV.cosmos }, { act: "add", url: AV.caminandes }, { act: "rm", url: AV.caminandes }];
  let after = 0, turns = 0, k = 0;
  const done = [];
  const tStart = Date.now();
  while (Date.now() - tStart < 480000 && turns < nTurns) {
    const tw = pt("turn", "wait", "--lease", lease, "--after", String(after), "--sec", "110", "--timeout", "130");
    if (!tw.ok) { log({ turnWait: tw.why || tw.error }); break; }
    after = tw.turn; turns++;
    const who = tw.local === "A" ? "B" : "A"; // the active machine plays; the spectator edits
    log({ turn: tw.turn, local: tw.local, team: tw.team, editor: who });
    if (k < plan.length) {
      const p = plan[k];
      const pre = await snapAll(`s7-t${tw.turn}-pre`);
      keys(who, "key F6;wait 800");
      const g = grab(who, `s7-t${tw.turn}-${who}`);
      let r, expect;
      if (p.act === "add") { r = lua(who, `return GT2R(H.QUEUE.add('${p.url}'))`); expect = (x) => INSTS.every((i) => urls(x[i].q).includes(p.url)); }
      else {
        const it = (pre.A.q || []).find((x) => x.u === p.url);
        // the host's panel removes with QUEUE.remove; a member's sends a request (PARTY.requestRemove)
        r = lua(who, who === "A" ? `return GT2R(H.QUEUE.remove(${it && it.id}))` : `return GT2R(H.PARTY.requestRemove(${it && it.id}))`);
        expect = (x) => !!it && INSTS.every((i) => !urls(x[i].q).includes(p.url));
      }
      const w = await until(expect, { sec: 25, label: `s7-t${tw.turn}-post` });
      lua(who, "H.PARTY.setSetup(false) return 'closed'");
      done.push({ turn: tw.turn, active: tw.local, who, act: p.act, r, ok: w.ok, shot: g.file || g.name });
      log({ s7: done[done.length - 1] });
      k++;
    }
  }
  dump("s7-actions.json", done);
  check(`7 in match: the spectating machine adds and removes on ${nTurns} online turns; both queues follow`,
    turns >= nTurns && done.length >= Math.min(nTurns, plan.length) && done.every((x) => x.ok), { turns, actions: done });
  out.turns = turns;
}
if (want("desync")) {
  const r = pt("desync", "--lease", lease, "--exempt", "holo,va-probe", "--turns", String(Math.max(1, Number(arg("turns", "4")) - 1)), "--timeout", "200");
  dump("desync.json", r);
  check("7 desync: pt desync PASS (diverged=0, no aborts, same turn-end ticks)", r.verdict === "PASS", { verdict: r.verdict, failed: r.failed, error: r.error, checks: r.checks && r.checks.filter((c) => !c.pass) });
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
  dump(`holo-errors2.json`, errs);
  check(`${part}: no Holo Lua errors on A or B`, INSTS.every((i) => errs[i].modCount === 0 && errs[i].melCount === 0),
    Object.fromEntries(INSTS.map((i) => [i, { mod: errs[i].modCount, melange: errs[i].melCount, first: errs[i].mod[0] || errs[i].melange[0] || null }])));
}
save();
console.log(JSON.stringify({ done: true, part, checks: Object.fromEntries(Object.entries(out.checks).map(([k, v]) => [k, v.ok])) }));
