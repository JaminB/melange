// Holo solo game test (gt-ho-1): the music lane on one local instance (menu, then a quick match for gameMusic).
//
//   Phase A (Melange 0.17 private build, media pack v1): the lane logs the Phase A fallback, a SoundCloud link is
//     refused with "pack-update", a YouTube song plays through the shared player and the game music is suppressed.
//   Phase B (Melange 0.18 build with a dev media-v2 upgrade pack): the pack update (about 8 MB, libmpv and deno
//     reused), the private bytes of the audio-only player, every source (YouTube audio-only and tile, radio search
//     with ICY, archive.org with Add all, Bandcamp, SoundCloud, Jamendo, YouTube Music album), Spotify still listed,
//     shuffle and repeat, a party video over music, and gameMusic mute / duck / keep in the menu and a quick match.
//
// It needs a test copy of the Holo mod that ends with `HOLO_TEST = {U=U, CFG=CFG, ... MUSIC=MUSIC, TAPE=TAPE ...}`
// (never committed; see docs/playtest.md "reach-in"), deployed with `pt deploy --mods holo=<copy>`.
//
//   node holo-solo.mjs --lease <id> --inst W --phase A|B --out <dir> [--pid <game pid>] [--only a,b] [--media <dir>]
//
// Every check writes {name, ok, detail} into <dir>/checks.json; the run never ends a match: the quick match step is
// killed by the lease release (matchStarted guard) after about two minutes. Each audio check is a WASAPI loopback of
// the game's process tree (pt audio): RMS in dB playing versus the same moment with Holo's player muted.
import { execFileSync, spawn } from "node:child_process";
import fs from "node:fs";
import { createHash } from "node:crypto";
import path from "node:path";

const NODE = "C:/Users/Jamin/Desktop/WUMFix/tools/node/node.exe";
const PT_HOME = decodeURIComponent(new URL("..", import.meta.url).pathname).replace(/^\/([A-Za-z]:)/, "$1"); // tools/playtest/ of this worktree
const PT = process.env.PT_MJS || PT_HOME + "pt.mjs";
// HOLO_NO_YT=1 (fx-ho, va-27): YouTube answers "confirm you're not a bot" / 429 to this box, so the audio-only and gameMusic
// steps measure a long archive.org track and the YouTube tile step is skipped (reported as not run).
const NOYT = process.env.HOLO_NO_YT === "1";
const argv = process.argv.slice(2);
const arg = (n, d) => { const i = argv.indexOf("--" + n); return i >= 0 ? argv[i + 1] : d; };
const lease = arg("lease"), inst = arg("inst", "W"), phase = arg("phase", "B"), outDir = arg("out");
const only = arg("only", "") ? arg("only").split(",") : null;
const gamePid = arg("pid");
const mediaDir = arg("media", "C:/Users/Jamin/Documents/Melange/media");
const keepWav = argv.includes("--keepwav");
if (!lease || !outDir) { console.error("usage: holo-solo.mjs --lease <id> --out <dir> [--inst W] [--phase A|B] [--pid n] [--only a,b]"); process.exit(1); }
fs.mkdirSync(outDir, { recursive: true });

const last = (s) => JSON.parse(String(s).trim().split("\n").pop());
const pt = (...a) => {
  try { return last(execFileSync(NODE, [PT, ...a], { encoding: "utf8", timeout: 300000 })); }
  catch (e) { try { return last(e.stdout); } catch { return { ok: false, error: String(e.message).slice(0, 300) }; } }
};
const lua = (code, t = 25) => pt("lua", "--lease", lease, "--inst", inst, "--mod", "holo", code, "--timeout", String(t));
const val = (r) => (r && r.ok !== false ? (r.value ?? r.text) : { error: r && (r.error || r.text) });
const J = (v) => { try { return typeof v === "string" ? JSON.parse(v) : v; } catch { return { raw: v }; } };
const keys = (seq) => pt("keys", "--lease", lease, "--inst", inst, "--seq", seq, "--timeout", "60");
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const out = { lease, inst, phase, at: new Date().toISOString(), steps: [], checks: {} };
const save = () => fs.writeFileSync(path.join(outDir, "checks.json"), JSON.stringify(out, null, 1));
const log = (o) => { out.steps.push({ t: new Date().toISOString().slice(11, 23), ...o }); console.log(JSON.stringify(o).slice(0, 500)); save(); };
const check = (name, ok, detail) => { out.checks[name] = { ok: !!ok, detail }; log({ check: name, ok: !!ok }); };
const dump = (name, obj) => fs.writeFileSync(path.join(outDir, name), typeof obj === "string" ? obj : JSON.stringify(obj, null, 1));
const median = (a) => { const s = [...a].sort((x, y) => x - y); return s.length ? s[Math.floor(s.length / 2)] : null; };
const dbs = (a) => (a.perSecond || []).map((x) => Math.round((x.db ?? -120) * 10) / 10);
const audio = (label, seconds) => pt("audio", "--lease", lease, "--inst", inst, "--label", label, "--seconds", String(seconds), "--timeout", String(seconds + 60));
const grab = (label, via = "docshot") => pt("grab", "--lease", lease, "--inst", inst, "--label", label, "--via", via, "--timeout", "60");

const poke = () => { keys("moveto 30 700;wait 100"); };
const inMatch = () => { const r = val(lua("return tostring(wum.game.inMatch())")); return r === "true" || r === true; };
const leaveDemo = () => { if (inMatch()) { keys("key ESCAPE;wait 2500"); log({ demo: "left" }); } };

const ENC = `HTJ = function(v)
  local t = type(v)
  if t == 'table' then
    if #v > 0 then local o = {} for i, x in ipairs(v) do o[i] = HTJ(x) end return '[' .. table.concat(o, ',') .. ']' end
    local o = {} for k, x in pairs(v) do if type(x) ~= 'function' and type(x) ~= 'userdata' then o[#o + 1] = '"' .. tostring(k) .. '"' .. ':' .. HTJ(x) end end
    return '{' .. table.concat(o, ',') .. '}'
  elseif t == 'string' then return '"' .. (v:gsub('[%c"' .. string.char(92) .. ']', ' ')) .. '"'
  elseif t == 'number' then return tostring(v)
  elseif t == 'boolean' then return tostring(v) end
  return 'null'
end
return 'ok'`;
// the host's sources, written once as a Lua helper in the test copy's global table HT
const SETUP = `HT = HT or {}
HT.ev = HT.ev or {}
if not HT.on then
  HT.on = true
  wum.events.on('melange.media', function(e)
    HT.ev[#HT.ev + 1] = e.type .. '@' .. tostring(e.player) .. ':' .. tostring(e.code or e.reason or e.state or '')
    if #HT.ev > 30 then table.remove(HT.ev, 1) end end)
end
return 'ok'`;
const STATE = `local H = HOLO_TEST
local p = H.TAPE.player()
local s = p and p:state()
local it = H.MUSIC.current()
local ms = H.MUSIC.state()
local sup, mine = wum.audio.music.suppressed()
return HTJ({ms = {s = ms.s, i = ms.i, e = ms.e, sh = ms.sh, rp = ms.rp},
  item = it and {id = it.id, k = it.k, title = it.title, d = it.durationMs, live = it.live == true} or nil,
  p = s and {id = (p.id and p:id()) or nil, t = s.time, d = s.duration, paused = s.paused, buf = s.buffering, audioOnly = s.audioOnly,
    kind = s.kind, drift = s.drift, icy = s.icyTitle, helper = s.helper, w = s.w, h = s.h} or nil,
  nowTitle = H.MUSIC.nowTitle(), why = H.TAPE.why(), audible = H.MUSIC.audible(), suppressed = sup, mine = mine,
  n = H.MUSIC.count(), checks = H.MUSIC.checking(), party = H.PARTY.phase(), vmode = H.TAPE.videoMode(),
  hasVideo = H.TAPE.hasVideo(), ev = table.concat(HT.ev, ' | ')})`;
const st = () => J(val(lua(STATE)));
const items = () => { const r = J(val(lua(`local o = {} for _, it in ipairs(HOLO_TEST.MUSIC.items()) do o[#o + 1] = {id = it.id, k = it.k, uri = it.uri, title = it.title, d = it.durationMs, ck = it.checking == true} end return HTJ(o)`))); return Array.isArray(r) ? r : Object.values(r || {}).filter((x) => x && typeof x === "object"); };
const dbg = (label) => {
  const d = val(lua("local H = HOLO_TEST return HTJ({music = H.MUSIC.debug(), tape = H.TAPE.debug(), lane = H.TAPE.phaseB()})"));
  dump(`musicdebug-${label}.json`, typeof d === "string" ? d : JSON.stringify(d));
  return J(d);
};
const pack = () => J(val(lua("local p = wum.media.pack() return HTJ({state = p.state, version = p.version, proto = p.proto, features = p.features, updateAvailable = p.updateAvailable, downloadMB = p.downloadMB, diskMB = p.diskMB, progress = p.progress, bytes = p.bytes, total = p.total, updateError = p.updateError, ytdlp = p.ytdlp})")));

async function waitFor(pred, { maxSec = 60, every = 1500 } = {}) {
  const t0 = Date.now();
  let s = null, n = 0;
  while (Date.now() - t0 < maxSec * 1000) {
    s = st();
    if (s && pred(s)) return { ok: true, s, sec: (Date.now() - t0) / 1000 };
    if (++n % 8 === 0) { poke(); leaveDemo(); }
    await sleep(every);
  }
  return { ok: false, s, sec: (Date.now() - t0) / 1000 };
}

// private bytes of the helper and its children (holo-media.exe, deno, yt-dlp, mpv), through PowerShell
const privBytes = () => {
  const ps = `$gp = ${gamePid || 0}
$all = Get-CimInstance Win32_Process
function Kids($p) { $all | Where-Object { $_.ParentProcessId -eq $p } | ForEach-Object { $_; Kids $_.ProcessId } }
$k = @(Kids $gp)
$r = @(); foreach ($x in $k) { $pr = Get-Process -Id $x.ProcessId -ErrorAction SilentlyContinue; if ($pr) { $r += [pscustomobject]@{ name = $x.Name; pid = $x.ProcessId; priv = [int64]$pr.PrivateMemorySize64; ws = [int64]$pr.WorkingSet64 } } }
$g = Get-Process -Id $gp -ErrorAction SilentlyContinue
@{ game = if ($g) { [int64]$g.PrivateMemorySize64 } else { 0 }; kids = $r } | ConvertTo-Json -Compress -Depth 4`;
  try { return JSON.parse(execFileSync("powershell.exe", ["-NoProfile", "-Command", ps], { encoding: "utf8", timeout: 60000 })); }
  catch (e) { return { error: String(e.message).slice(0, 200) }; }
};
const kidsTotal = (m) => (m && m.kids ? [].concat(m.kids).reduce((a, x) => a + x.priv, 0) : null);


// WASAPI process loopback of the helper (holo-media.exe) only: the attract demo and the game's own sounds do not count
const PROCAUDIO = "C:/Users/Jamin/Desktop/melange-wt-playtest/tools/playtest/bin/procaudio.exe" /* built once in the shared worktree (gitignored) */;
const helperPid = () => { const m = privBytes(); const k = m && m.kids ? [].concat(m.kids).find((x) => /holo-media/i.test(x.name)) : null; return k ? k.pid : null; };
const hAudio = (label, seconds) => {
  const hp = helperPid();
  if (!hp) return { ok: false, error: "no helper process", rmsDb: -120 };
  const wav = path.join(outDir, `${label}.wav`);
  try {
    const o = execFileSync(PROCAUDIO, [String(hp), String(seconds), wav], { encoding: "utf8", timeout: (seconds + 30) * 1000 });
    const r = last(o);
    try { fs.unlinkSync(wav); } catch { /* keep nothing big */ }
    return { ...r, helperPid: hp };
  } catch (e) { return { ok: false, error: String(e.message).slice(0, 200), rmsDb: -120 }; }
};
const want = (n) => !only || only.includes(n);

// play one queued item, wait for audible advancing playback, then measure RMS playing vs muted
async function playMeasure(name, find, { start = 20, kind, audioOnly = true, maxSec = 90, resume = true } = {}) {
  const target = find();
  if (!target) { check(`${name}: plays`, false, { why: "item not in the queue" }); return null; }
  log({ play: name, r: val(lua(`return tostring(HOLO_TEST.MUSIC.playItem(${target.id}, ${start * 1000}))`)) });
  const adv = await waitFor((s) => s.p && typeof s.p.t === "number" && s.p.t > 0 && !s.p.buf && s.p.paused === false, { maxSec });
  await sleep(3000);
  const s2 = st();
  const advanced = adv.ok && s2.p && s2.p.t - adv.s.p.t > 1.5;
  const a = hAudio(`gtho1-${name}`, 6);
  const bytes = kidsTotal(privBytes());
  log({ mute: val(lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(true))")) });
  await sleep(1200);
  const ctl = hAudio(`gtho1-${name}-muted`, 4);
  log({ unmute: val(lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(false))")) });
  const shot = grab(`gtho1-${name}`);
  dbg(name);
  dump(`state-${name}.json`, s2);
  const delta = a.ok && ctl.ok ? Math.round((a.rmsDb - ctl.rmsDb) * 10) / 10 : null;
  const ok = advanced && (!kind || s2.p.kind === kind) && (audioOnly == null || !!s2.p.audioOnly === audioOnly) && s2.suppressed === true &&
    a.ok && ctl.ok && delta !== null && delta > 15;
  check(`${name}: plays, game music suppressed, loopback RMS up`, ok, {
    item: target, first: adv.s && adv.s.p, after3s: s2.p, why: s2.why, suppressed: s2.suppressed, playingRmsDb: a.rmsDb,
    mutedRmsDb: ctl.rmsDb, deltaDb: delta, playingPerSecond: dbs(a), mutedPerSecond: dbs(ctl), helperTreePrivateBytes: bytes, shot: shot.file || shot });
  if (resume) return s2;
  return s2;
}

async function addAndCheck(name, url, { set = false, maxSec = 100 } = {}) {
  poke(); leaveDemo();
  const before = items().length;
  const add = val(lua(`local n, why = HOLO_TEST.MUSIC.addLink('${url}') return tostring(n) .. ' ' .. tostring(why)`));
  log({ add: name, r: add });
  if (typeof add === "string" && add.startsWith("nil")) return { add, list: items(), new: [], sec: 0 };
  const chk = await waitFor((s) => s.checks === 0 && s.n > before, { maxSec });
  const list = items();
  log({ added: name, sec: chk.sec, count: list.length - before });
  return { add, list, new: list.slice(before), sec: chk.sec };
}

// ----------------------------------------------------------------------------------------------- setup
log({ enc: val(lua(ENC)), setup: val(lua(SETUP)) });
poke(); leaveDemo();
const info = J(val(lua("return HTJ({melange = wum.version and wum.version() or 'n/a', holo = HOLO_TEST.VERSION, lane = HOLO_TEST.TAPE.phaseB()})")));
dump("info.json", info);
log({ info, pack: pack() });
const BBB = "https://www.youtube.com/watch?v=aqz-KE-bpKQ";

if (phase === "A") {
  // ------------------------------------------------------------------------------------------- Phase A
  const pk = pack();
  check("Phase A: pack v1, lane is the Phase A fallback", pk && (pk.proto == null || pk.proto === 1) && info.lane === false, { pack: pk, info });
  const sc = val(lua("local n, w = HOLO_TEST.MUSIC.addLink('https://soundcloud.com/forss/flickermood') return tostring(n) .. ' ' .. tostring(w)"));
  check("Phase A: a SoundCloud link is refused with the update message", sc === "nil pack-update", { r: sc });
  const why = val(lua("local why = HOLO_TEST.MUI and HOLO_TEST.MUI.whyText and HOLO_TEST.MUI.whyText('pack-update') return tostring(why)"));
  log({ updateMessage: why });
  grab("gtho1-A-soundcloud-refused");
  const r = await addAndCheck("yt", BBB, { maxSec: 80 });
  await playMeasure("A-youtube", () => items()[0], { start: 60, audioOnly: false });
  dump("phaseA-debug.json", dbg("A-final"));
  const clog = pt("logs", "--lease", lease, "--inst", inst, "--cat", "mod", "--mod", "holo", "--grep", "music lane");
  dump("phaseA-lane-log.json", clog);
  check("Phase A: the lane logs the fallback", JSON.stringify(clog).includes("Phase A fallback"), { log: JSON.stringify(clog).slice(0, 400) });
  lua("HOLO_TEST.MUSIC.stop() return 'ok'");
  out.done = true; save();
  process.exit(0);
}

// ----------------------------------------------------------------------------------------------- Phase B
if (want("pack")) {
  const p0 = pack();
  log({ packBefore: p0 });
  grab("gtho1-B-pack-before");
  const before = kidsTotal(privBytes());
  const ls = (d) => { try { return fs.readdirSync(d).map((f) => [f, fs.statSync(path.join(d, f)).size]); } catch { return []; } };
  const offered = p0 && p0.updateAvailable === true;
  check("Phase B: the pack update is offered (pack v1 installed, dev upgrade compiled in)", offered, { pack: p0, mediaDir: ls(mediaDir) });
  if (offered) {
    // wum.media.install needs a consent-grade click on one of the mod's regions: the test copy has a region at the
    // frontend cursor (GTBTN) and the posted automation click lands there
    poke(); leaveDemo();
    log({ btn: val(lua("GTBTN = true GTBTN_RES = nil local a, b, c = wum.input.cursor() return tostring(a) .. ' ' .. tostring(b) .. ' ' .. tostring(c)")) });
    await sleep(1500);
    for (let i = 0; i < 4; i++) {
      keys("click");
      await sleep(800);
      const r = val(lua("return tostring(GTBTN_RES and GTBTN_RES[1]) .. ' ' .. tostring(GTBTN_RES and GTBTN_RES[2])"));
      log({ installClick: i, r });
      if (typeof r === "string" && !r.startsWith("nil nil")) break;
    }
    lua("GTBTN = false return 'off'");
    const t0 = Date.now();
    let p = null, maxBytes = 0;
    while (Date.now() - t0 < 240000) {
      p = pack();
      if (p && typeof p.bytes === "number") maxBytes = Math.max(maxBytes, p.bytes);
      if (p && p.state === "ready" && p.updateAvailable !== true) break;
      await sleep(2000);
    }
    const dirs = ls(mediaDir);
    log({ packAfter: p, secs: (Date.now() - t0) / 1000, dirs });
    // the upgrade pack: its folder next to pack 1; libmpv and deno are the same bytes as pack 1's (reused, not downloaded)
    const find = (d) => { try { return fs.readdirSync(mediaDir).filter((x) => fs.statSync(path.join(mediaDir, x)).isDirectory() && x !== "dl" && x !== "ytdlp"); } catch { return []; } };
    const folders = find();
    const info2 = {};
    for (const f of folders) info2[f] = ls(path.join(mediaDir, f));
    dump("pack-folders.json", info2);
    check("Phase B: pack update finished, proto 2 and the features on", p && p.state === "ready" && p.proto === 2 && p.features && p.features.audio && p.features.sources && p.features.radio, { pack: p, downloadedBytesMax: maxBytes, offeredMB: p0.downloadMB });
    check("Phase B: the update download is about 8 MB (libmpv and deno reused)", p0.downloadMB != null && p0.downloadMB <= 12, { downloadMBOffered: p0.downloadMB, bytesMax: maxBytes, folders: info2 });
    // The size above is only the real one when the dev pack carries a full-size helper (the libtorrent build, about
    // 9.9 MB like pack 1's): a 0.7 MB helper without torrents made a 0.3 MB upgrade in gt-ho-1.
    const newHelper = Object.entries(info2).filter(([d]) => d !== "1").map(([, fl]) => (fl.find(([n]) => n === "holo-media.exe") || [])[1]).find((x) => x);
    check("Phase B: the upgrade carries a full-size helper (5 MB or more), and the offered download is 2 to 12 MB",
      newHelper >= 5e6 && p0.downloadMB >= 2 && p0.downloadMB <= 12, { helperBytes: newHelper || null, downloadMBOffered: p0.downloadMB });
    grab("gtho1-B-pack-after");
  }
  log({ helperTreeBytesBeforePlay: before });
}

if (want("packverify")) {
  // libmpv and deno of the new pack folder are byte-identical to pack 1's (copied, not downloaded); only the helper zip came over the wire
  const bak = arg("pack1", "C:/Users/Jamin/AppData/Local/Temp/claude/f9684bd05625b777/23879bf6-dc57-479c-bfb4-9d00cd64738e/scratchpad/lb/bak/gt-ho-1/media/1");
  const sha = (f) => { try { return createHash("sha256").update(fs.readFileSync(f)).digest("hex").slice(0, 16); } catch { return null; } };
  const dirs = fs.readdirSync(mediaDir).filter((x) => /^dev-|^\d+$/.test(x) && fs.statSync(path.join(mediaDir, x)).isDirectory());
  const cur = dirs.find((x) => x !== "1") || dirs[0];
  const f = (n) => path.join(mediaDir, cur, n);
  const r = { folder: cur, libmpvSame: sha(f("libmpv-2.dll")) === sha(path.join(bak, "libmpv-2.dll")), denoSame: sha(f("deno.exe")) === sha(path.join(bak, "deno.exe")),
    helperBytes: (() => { try { return fs.statSync(f("holo-media.exe")).size; } catch { return null; } })(), pack1HelperBytes: (() => { try { return fs.statSync(path.join(bak, "holo-media.exe")).size; } catch { return null; } })(),
    offeredDownloadMB: pack().downloadMB, devHelperZipBytes: Number(arg("helperzip", 0)) || null };
  dump("packverify.json", r);
  check("Phase B: libmpv and deno are reused (same bytes as pack 1), only the helper zip is downloaded", r.libmpvSame && r.denoSame, r);
}

const laneB = J(val(lua("return HTJ({lane = HOLO_TEST.TAPE.phaseB()})"))).lane;
check("Phase B: the lane is Phase B (audio-only player)", laneB === true, { lane: laneB, pack: pack() });

// idle helper baseline for the private-bytes check: a Holo player is opened on the first song, paused at 0
let idleBytes = null;

if (want("youtube")) {
  const r = await addAndCheck("yt", BBB, { maxSec: 80 });
  idleBytes = kidsTotal(privBytes());
  const s = await playMeasure("B-youtube-audio", () => items().find((x) => x.k === "yt"), { start: 60, kind: "youtube", audioOnly: true });
}

if (want("tile")) {
  // memory of the players (private bytes of the GAME process, as ho-core-players measured): nothing open, the audio-only
  // player, then the tile (a video player next to the audio)
  const yt = NOYT ? (items().find((x) => x.k === "ia" && x.d > 300000) || items().find((x) => x.k === "ia")) : items().find((x) => x.k === "yt");
  lua("HOLO_TEST.MUSIC.stop() return 'ok'");
  await sleep(5000);
  const g0 = privBytes();
  log({ play: val(lua(`return tostring(HOLO_TEST.MUSIC.playItem(${yt.id}, 70000))`)) });
  const adv = await waitFor((s) => s.p && s.p.paused === false && !s.p.buf && s.p.audioOnly === true && s.p.t > 70.5, { maxSec: 90 });
  await sleep(4000);
  const g1 = privBytes();
  const s1 = st();
  if (!NOYT) log({ vmode: val(lua("return tostring(HOLO_TEST.TAPE.setVideoMode('tile'))")) });
  const t = NOYT ? { ok: false, skipped: "HOLO_NO_YT: no tile on an archive.org track" } : await waitFor((s) => s.hasVideo === true && s.p && s.p.audioOnly === false && !s.p.buf && s.p.w > 0 && s.p.paused === false, { maxSec: 90 });
  await sleep(4000);
  const g2 = privBytes();
  const s = st();
  grab("gtho1-B-youtube-tile");
  const a = hAudio("gtho1-B-youtube-tile-audio", 5);
  dbg("B-tile");
  dump("state-tile.json", s);
  const MBf = (x) => Math.round(x / 1048576 * 10) / 10;
  const audioCost = g1.game - g0.game, videoCost = g2.game - g1.game;
  dump("privbytes.json", { stopped: g0, audioOnly: g1, tile: g2, audioOnlyCostMB: MBf(audioCost), tileExtraCostMB: MBf(videoCost),
    helperStopped: kidsTotal(g0), helperAudioOnly: kidsTotal(g1), helperTile: kidsTotal(g2) });
  check("Phase B: audio-only player costs under 3 MB private bytes (game process)", adv.ok && audioCost < 3 * 1048576, { audioOnlyCostMB: MBf(audioCost), tileExtraMB: MBf(videoCost), gameBytes: [g0.game, g1.game, g2.game], helperBytes: [kidsTotal(g0), kidsTotal(g1), kidsTotal(g2)], audioOnlyState: s1.p });
  if (NOYT) log({ notRun: "Phase B: YouTube tile (YouTube is bot-blocked on this box)" }); else check("Phase B: YouTube tile shows a video and the audio plays", t.ok && s.hasVideo === true && s.vmode === "tile" && s.p && s.p.paused === false && s.p.w > 0 && a.ok && a.rmsDb > -80, { state: s, rmsDb: a.rmsDb, why: val(lua("return tostring(HOLO_TEST.TAPE.videoWhy())")) });
  log({ vmode: val(lua("return tostring(HOLO_TEST.TAPE.setVideoMode('off'))")) });
  lua("HOLO_TEST.MUSIC.stop() return 'ok'");
}

const SRC = [
  { name: "bandcamp", url: "https://benprunty.bandcamp.com/track/lanius-battle", kind: "bandcamp", k: "bc", start: 20 },
  { name: "soundcloud", url: "https://soundcloud.com/forss/flickermood", kind: "soundcloud", k: "sc", start: 20 },
  { name: "jamendo", url: "https://www.jamendo.com/track/1214935", kind: "jamendo", k: "jm", start: 10 },
  { name: "ytmusic-album", url: "https://music.youtube.com/playlist?list=PLjMxkaOdbRRQNRTysjC01JDNMIbmZwQVC", kind: "youtube", k: "yt", start: 10, album: true /* no OLAK album id could be found: a music.youtube.com playlist stands in */ },
];
for (const s of SRC) {
  if (!want(s.name)) continue;
  const r = await addAndCheck(s.name, s.url, { maxSec: 120 });
  log({ r: r.add, newItems: r.new.slice(0, 4) });
  if (!r.new.length) { check(`${s.name}: plays`, false, { why: "nothing queued", add: r.add }); continue; }
  if (s.album) check(`${s.name}: an album link expands into several songs`, r.new.length > 1, { count: r.new.length, first: r.new.slice(0, 3) });
  await playMeasure(s.name, () => r.new[0], { start: s.start, kind: s.kind, audioOnly: true, maxSec: 100 });
  lua("HOLO_TEST.MUSIC.stop() return 'ok'");
  await sleep(1200);
}

if (want("radio")) {
  poke(); leaveDemo();
  log({ search: val(lua(`HT.radio = nil
    wum.media.search({source = 'radio', q = 'somafm', limit = 8}, function(res) HT.radio = res end)
    return 'sent'`)) });
  let res = null;
  for (let i = 0; i < 40; i++) { await sleep(1500); res = J(val(lua("return HTJ(HT.radio or {})"))); if (res && (res.items || res.error)) break; }
  dump("radio-search.json", res);
  const rows = (res && res.items) || [];
  check("Phase B: radio search returns stations", rows.length > 0, { n: rows.length, first: rows.slice(0, 3) });
  if (rows.length) {
    const pick = rows.find((x) => /groove salad|drone zone|defcon/i.test(x.title || "")) || rows[0];
    const before = items().length;
    const added = val(lua(`local n, why = HOLO_TEST.MUSIC.addMediaRows({{url = '${pick.url}', title = ${JSON.stringify(pick.title || "")} and [[${(pick.title || "").replace(/[\]\[]/g, "")}]], artist = ''}}) return tostring(n) .. ' ' .. tostring(why)`));
    log({ radioAdd: added, pick });
    await waitFor((s) => s.checks === 0 && s.n > before, { maxSec: 60 });
    const list = items();
    const tgt = list[list.length - 1];
    const t0 = Date.now();
    log({ play: val(lua(`return tostring(HOLO_TEST.MUSIC.playItem(${tgt.id}, 0))`)) });
    const icy = await waitFor((s) => (s.p && s.p.icy && s.p.icy !== "") || (s.nowTitle && s.nowTitle !== ""), { maxSec: 45, every: 1000 });
    const icySec = (Date.now() - t0) / 1000;
    await sleep(2000);
    const s2 = st();
    const a = hAudio("gtho1-radio", 6);
    lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(true))");
    await sleep(1200);
    const ctl = hAudio("gtho1-radio-muted", 4);
    lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(false))");
    grab("gtho1-B-radio");
    dbg("B-radio");
    dump("state-radio.json", s2);
    check("Phase B: radio station is audible", s2.p && s2.p.audioOnly && !s2.p.paused && a.ok && ctl.ok && a.rmsDb - ctl.rmsDb > 15, { p: s2.p, playingDb: a.rmsDb, mutedDb: ctl.rmsDb });
    check("Phase B: ICY title within 30 s", icy.ok && icySec <= 30, { seconds: icySec, icy: icy.s && icy.s.p && icy.s.p.icy, nowTitle: icy.s && icy.s.nowTitle, pick });
    lua("HOLO_TEST.MUSIC.stop() return 'ok'");
  }
}

if (want("archive")) {
  poke(); leaveDemo();
  log({ search: val(lua(`HT.ia = nil
    wum.media.search({source = 'archive', q = 'grateful dead 1977', limit = 8}, function(res) HT.ia = res end)
    return 'sent'`)) });
  let res = null;
  for (let i = 0; i < 40; i++) { await sleep(1500); res = J(val(lua("return HTJ(HT.ia or {})"))); if (res && (res.items || res.error)) break; }
  dump("archive-search.json", res);
  const rows = ((res && res.items) || []).slice(0, 3);
  check("Phase B: archive.org search returns etree items", rows.length > 0, { n: rows.length, first: rows.slice(0, 3) });
  if (rows.length) {
    const before = items().length;
    const list = rows.map((x) => `{url = ${JSON.stringify(x.url)}, title = [[${(x.title || "").replace(/[\]\[]/g, "")}]], artist = [[${(x.artist || "").replace(/[\]\[]/g, "")}]]}`).join(",");
    const added = val(lua(`local n, why = HOLO_TEST.MUSIC.addMediaRows({${list}}) return tostring(n) .. ' ' .. tostring(why)`));
    log({ addAll: added });
    await waitFor((s) => s.checks === 0 && s.n > before, { maxSec: 120 });
    const after = items();
    let ia = after.slice(before);
    if (!ia.length) ia = after.filter((x) => x.k === "ia");
    check("Phase B: Add all queues the archive results (items expand into tracks)", ia.length >= rows.length, { rows: rows.length, queued: ia.length, sample: ia.slice(0, 3), added });
    if (ia.length) await playMeasure("archive", () => ia.find((x) => x.d > 200000) || ia[0], { start: 40, kind: "archive", audioOnly: true, maxSec: 100 });
    lua("HOLO_TEST.MUSIC.stop() return 'ok'");
  }
}

if (want("archive2")) {
  // the owner's named test media: an archive.org etree item (Grateful Dead 1977-05-08, a soundboard), not a search result
  const r = await addAndCheck("archive-gd77", "https://archive.org/details/gd77-05-08.sbd.hicks.4982.sbeok.shnf", { maxSec: 120 });
  const ia = r.new.length ? r.new : items().filter((x) => x.k === "ia" && /gd77/.test(x.uri));
  check("archive.org etree item link expands into tracks", ia.length > 1, { count: ia.length, first: ia.slice(0, 3), add: r.add });
  if (ia.length) await playMeasure("archive-gd77", () => ia.find((x) => x.d > 200000) || ia[0], { start: 40, kind: "archive", audioOnly: true, maxSec: 100 });
  lua("HOLO_TEST.MUSIC.stop() return 'ok'");
}

if (want("spotify")) {
  const r = J(val(lua(`local H = HOLO_TEST local n = 0 for _, it in ipairs(H.MUSIC.items()) do if H.MUSIC.isSpotify(it) then n = n + 1 end end
    local before = H.MUSIC.count()
    local ok = pcall(function() return H.MUSIC.add({{uri = 'spotify:track:4cOdK2wGLETKBW3PvgPWqT', name = 'Spotify test row', artists = 'Test', durationMs = 200000}}) end)
    local spot = 0 for _, it in ipairs(H.MUSIC.items()) do if H.MUSIC.isSpotify(it) then spot = spot + 1 end end
    return HTJ({spotifyBefore = n, addCalled = ok, spotifyAfter = spot, canAdd = H.MUSIC.canAdd(), why = H.MUSIC.addWhyNot()})`)));
  grab("gtho1-B-spotify");
  check("Phase B: Spotify rows are still listed in the music queue", r && r.addCalled && r.spotifyAfter > r.spotifyBefore, r);
}

if (want("shuffle")) {
  const list = items();
  const before = list.map((x) => x.id);
  const sh = val(lua("local H = HOLO_TEST H.MUSIC.shuffle(function(n) return 1 end) return tostring(H.MUSIC.shuffled()) .. ' ' .. tostring(H.MUSIC.repeatMode())"));
  const orderAfter = items().map((x) => x.id);
  log({ shuffle: sh });
  const rp = [];
  for (let i = 0; i < 3; i++) rp.push(val(lua("local H = HOLO_TEST H.MUSIC.cycleRepeat() return tostring(H.MUSIC.repeatMode())")));
  const s = st();
  grab("gtho1-B-shuffle-repeat");
  check("Phase B: shuffle changes the order and repeat cycles 1, 2, 0", (sh || "").startsWith("true") && JSON.stringify(before) !== JSON.stringify(orderAfter) && rp.join(",") === "1,2,0", { before, orderAfter, shuffleResult: sh, repeatCycle: rp, state: s.ms });
  lua("HOLO_TEST.MUSIC.shuffle(function(n) return 1 end) return 'ok'");
}

if (want("party")) {
  poke(); leaveDemo();
  let list = items().filter((x) => x.k === "yt");
  if (!list.length) { await addAndCheck("yt2", BBB); list = items().filter((x) => x.k === "yt"); }
  const scX = items().find((x) => x.k === "bc" || x.k === "sc") || list[0];
  log({ play: val(lua(`return tostring(HOLO_TEST.MUSIC.playItem(${scX.id}, 40000))`)) });
  const pre = await waitFor((s) => s.p && s.p.paused === false && s.audible, { maxSec: 80 });
  log({ musicPlaying: pre.ok });
  log({ queue: val(lua(`return tostring(HOLO_TEST.QUEUE.add('${BBB}'))`)) });
  await sleep(2500);
  log({ start: val(lua("local a, b = HOLO_TEST.PARTY.start() return tostring(a) .. ' ' .. tostring(b)")) });
  const vid = await waitFor((s) => s.party === "playing", { maxSec: 90 });
  await sleep(2500);
  const during = st();
  grab("gtho1-B-party-over-music");
  dump("state-party-during.json", during);
  check("Phase B: a party video pauses the music", vid.ok && during.ms.s === "pause" && during.p && during.p.paused === true, { party: during.party, ms: during.ms, p: during.p });
  // the stop and the resume are timed in the game on the peer clock (a Lua timer every frame), not over RPC
  log({ stopAndRecord: val(lua(`local H = HOLO_TEST
HT.rec = {} HT.t0 = wum.peer.now()
if HT.rth then wum.timers.cancel(HT.rth) end
local lastS, lastP
HT.rth = wum.timers.every(0, function()
  local p = H.TAPE.player() local st = p and p:state()
  local s, pp = H.MUSIC.state().s, st and st.paused
  if s ~= lastS or pp ~= lastP then
    HT.rec[#HT.rec + 1] = {ms = math.floor(wum.peer.now() - HT.t0), s = s, paused = pp, t = st and st.time}
    lastS, lastP = s, pp
  end
  if wum.peer.now() - HT.t0 > 9000 then wum.timers.cancel(HT.rth) HT.rth = nil end
end)
H.PARTY.stop()
return 'stopped'`)) });
  await sleep(11000);
  const rec = J(val(lua("return HTJ(HT.rec)")));
  const recA = Array.isArray(rec) ? rec : Object.values(rec || {});
  const clock = recA.find((x) => x.s === "play"), heard = recA.find((x) => x.s === "play" && x.paused === false);
  const after = st();
  dump("state-party-after.json", { after, record: recA });
  check("Phase B: the music resumes about 1 s after the video (timed in game)", during.ms.s === "pause" && clock && clock.ms >= 900 && clock.ms <= 1400 && heard && heard.ms <= 2500 && after.p && after.p.paused === false && Math.abs(after.p.drift ?? 9) < 0.5,
    { clockPlayAtMs: clock && clock.ms, playerPlayingAtMs: heard && heard.ms, record: recA, after: after.p, ms: after.ms });
  lua("HOLO_TEST.MUSIC.stop() return 'ok'");
}

// gameMusic: mute, duck and keep against the menu theme (Holo's own player muted, so the loopback is the game's music).
// One continuous loopback of the game while the mode alternates keep, duck, keep, mute, keep, ... so each duck and mute
// window is compared with the keep windows on either side of it: the same stretch of the theme, not one recorded 15 s
// earlier (the theme's own dynamics moved sequential 6 s windows by several dB). The capture's first 2.5 s, which
// WASAPI process loopback pads with silence while it starts (1 to 2 s of -96.8 dB in gt-ho-1 run 2), are never used,
// and neither is the first 0.7 s after a switch (the 0.4 s fade). The FMOD category volume read back by the core
// ("[audio] FMOD music category: level ...") is logged as well.
const readWav = (file) => {
  const b = fs.readFileSync(file);
  let i = 12, fmt = null;
  while (i + 8 <= b.length) {
    const id = b.toString("ascii", i, i + 4), n = b.readUInt32LE(i + 4);
    if (id === "fmt ") fmt = { ch: b.readUInt16LE(i + 10), rate: b.readUInt32LE(i + 12), bits: b.readUInt16LE(i + 22) };
    if (id === "data" && fmt && fmt.bits === 16) return { ...fmt, data: b.subarray(i + 8, Math.min(b.length, i + 8 + n)) };
    i += 8 + n + (n & 1);
  }
  return null;
};
const windowPow = (w, fromMs, toMs) => {
  const fr = w.ch * 2, a = Math.max(0, Math.floor((fromMs / 1000) * w.rate)), z = Math.min(w.data.length / fr, Math.floor((toMs / 1000) * w.rate));
  let sum = 0, n = 0;
  for (let f = a; f < z; f++) for (let c = 0; c < w.ch; c++) { const v = w.data.readInt16LE(f * fr + c * 2) / 32768; sum += v * v; n++; }
  return n ? sum / n : 0;
};
const powDb = (p) => (p > 0 ? Math.round(10 * Math.log10(p) * 10) / 10 : -120);
async function interleavedGameMusic(label) {
  if (!gamePid) return { ok: false, error: "the interleaved gameMusic measurement needs --pid <game pid>" };
  const seq = ["keep", "duck", "keep", "mute", "keep", "duck", "keep"];
  // 7 windows of 2.4 s (about 29 s in all): the menu restarted its CPU demo match 31 to 35 s after the demo was left
  // (gt-ho-1 fix runs G1-G3), so a longer capture measures the demo's loading silence and explosions.
  // GUARD: the first 1.2 s after a switch is not used. Holo applies the mode on its next tick and fades 0.4 s; with
  // 0.7 s the windows still began with 50 ms at the old level (-25 dB in a -41 dB mute window), which doubled their power.
  const SEG = 2400, GUARD = 1200, LEAD = 2500;
  const wav = path.join(outDir, `${label}.wav`);
  const seconds = Math.ceil((LEAD + seq.length * (SEG + 2000)) / 1000) + 5;
  const child = spawn(PROCAUDIO, [String(gamePid), String(seconds), wav], { windowsHide: true, stdio: ["ignore", "pipe", "pipe"] });
  let t0 = 0, buf = "", res = null;
  child.stdout.on("data", (d) => {
    buf += d;
    let i;
    while ((i = buf.indexOf("\n")) >= 0) {
      const line = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
      try { const j = JSON.parse(line); if (j.event === "started") t0 = Date.now(); else if ("ok" in j) res = j; } catch { /* not JSON */ }
    }
  });
  const closed = new Promise((r) => { child.on("close", r); child.on("error", r); });
  // The loopback of the game includes its children, Holo's helper among them: the helper is captured alone at the same
  // time, and a window where it was not silent (a muted song ended and the next one opened unmuted) is not used.
  const hp = helperPid();
  const hwav = path.join(outDir, `${label}-helper.wav`);
  let h0 = 0;
  const hchild = hp ? spawn(PROCAUDIO, [String(hp), String(seconds), hwav], { windowsHide: true, stdio: ["ignore", "pipe", "pipe"] }) : null;
  if (hchild) hchild.stdout.on("data", (d) => { if (!h0 && String(d).includes('"started"')) h0 = Date.now(); });
  const hclosed = hchild ? new Promise((r) => { hchild.on("close", r); hchild.on("error", r); }) : Promise.resolve();
  const w0 = Date.now();
  while ((!t0 || (hchild && !h0)) && Date.now() - w0 < 20000) await sleep(50);
  if (!t0) { child.kill(); if (hchild) hchild.kill(); return { ok: false, error: "procaudio did not start" }; }
  await sleep(LEAD);
  // One Lua call per switch: it reads the state of the window that just ended (suppressed, in a match), then sets the
  // next mode.
  const READ = "local a, b = wum.audio.music.suppressed() local s = tostring(a) .. ' ' .. tostring(b) .. ' ' .. tostring(wum.game.inMatch())";
  const segs = [];
  for (let k = 0; k <= seq.length; k++) {
    const mode = seq[k];
    const r = val(lua(mode ? `${READ} wum.config.set('gameMusic', '${mode}') HOLO_TEST.CFG.poll() return s` : `${READ} return s`));
    if (k > 0) {
      const g = segs[k - 1];
      g.to = Math.min(g.to, Date.now() - t0);
      const parts = typeof r === "string" ? r.split(" ") : [];
      g.suppressed = parts.slice(0, 2).join(" ");
      g.inMatch = parts[2] === "true";
    }
    if (!mode) break;
    const from = Date.now() - t0 + GUARD;
    const end = Date.now() + SEG;
    await sleep(SEG);
    segs.push({ mode, from, to: end - t0 });
  }
  await closed;
  await hclosed;
  const w = fs.existsSync(wav) ? readWav(wav) : null;
  const hw = hchild && h0 && fs.existsSync(hwav) ? readWav(hwav) : null;
  if (!keepWav) { for (const f of [wav, hwav]) { try { fs.unlinkSync(f); } catch { /* keep nothing big */ } } }
  if (!w) return { ok: false, error: "no capture", res };
  for (const g of segs) {
    g.pow = windowPow(w, g.from, g.to); g.db = powDb(g.pow);
    g.helperDb = hw ? powDb(windowPow(hw, g.from + (t0 - h0), g.to + (t0 - h0))) : null;
  }
  const helperLeak = !hw || segs.some((g) => g.helperDb == null || g.helperDb > -70);
  // Each duck or mute window against the mean power of the keep windows on either side (the pass line). The theme is
  // not the only sound (the mute windows hold the game's other sounds), so a duck depth of the theme alone, with the
  // floor of the nearest mute windows taken out of both sides, is recorded beside it: it is noisy while the ducked
  // theme is only a few dB above that floor.
  const pairs = { duck: [], mute: [] };
  const floorAt = (i) => { const m = [segs[i - 2], segs[i + 2]].filter((x) => x && x.mode === "mute"); return m.length ? m.reduce((a, x) => a + x.pow, 0) / m.length : null; };
  const d10 = (a, b) => (a > 0 && b > 0 ? Math.round(10 * Math.log10(a / b) * 10) / 10 : null);
  segs.forEach((g, i) => {
    if (g.mode === "keep" || i === 0 || i === segs.length - 1) return;
    const kp = (segs[i - 1].pow + segs[i + 1].pow) / 2;
    const row = { at: i, keepDb: powDb(kp), db: g.db, deltaDb: d10(kp, g.pow) };
    if (g.mode === "duck") {
      const f = floorAt(i);
      row.floorDb = f != null ? powDb(f) : null;
      // valid only where the ducked theme stands 1 dB or more above the floor; otherwise its depth cannot be read
      row.themeDeltaDb = f != null && g.pow > f * 1.26 && kp > g.pow ? d10(kp - f, g.pow - f) : null;
    }
    pairs[g.mode].push(row);
  });
  const med = (a, k = "deltaDb") => median(a.filter((x) => x[k] != null).map((x) => x[k]));
  const sups = (m) => [...new Set(segs.filter((g) => g.mode === m).map((g) => g.suppressed))].join(",");
  return { ok: true, duckDeltaDb: med(pairs.duck), duckPairs: pairs.duck.filter((x) => x.deltaDb != null).length, themeDuckDb: med(pairs.duck, "themeDeltaDb"),
    muteDeltaDb: med(pairs.mute), pairs, inMatch: segs.some((g) => g.inMatch), helperLeak, helperPid: hp,
    suppressed: { keep: sups("keep"), duck: sups("duck"), mute: sups("mute") },
    segs: segs.map(({ pow, ...g }) => g), capture: res && { rmsDb: res.rmsDb, seconds: res.seconds, frames: res.frames, packetFrames: res.packetFrames, perSecondDb: (res.perSecond || []).map((x) => Math.round(x.db * 10) / 10) }, wav: keepWav ? wav : undefined };
}

if (want("gamemusic")) {
  poke(); leaveDemo();
  // a long song (Big Buck Bunny, about 10 min) so the muted song cannot end and the next one open unmuted mid-capture
  if (!NOYT && !items().some((x) => x.k === "yt")) await addAndCheck("yt", BBB, { maxSec: 80 });
  const tgt = NOYT ? (items().find((x) => x.k === "ia" && x.d > 500000) || items().find((x) => x.k === "ia" && x.d > 300000) || items()[0]) : (items().find((x) => x.k === "yt") || items()[0]);
  log({ play: val(lua(`return tostring(HOLO_TEST.MUSIC.playItem(${tgt.id}, 90000))`)) });
  await waitFor((s) => s.p && s.p.paused === false && s.audible, { maxSec: 80 });
  lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(true))");
  // The idle menu starts its CPU demo match about a minute after its last real input, and neither the automation's
  // mouse moves nor key presses at the menu restart that clock (the demo began 20 to 35 s into captures that followed
  // them). Leaving the demo does: wait for it to start, leave it, and capture at once, inside the fresh idle minute
  // (the capture records inMatch per window and fails the check if the demo came back).
  const dw = Date.now();
  while (!inMatch() && Date.now() - dw < 90000) await sleep(2500);
  for (let i = 0; i < 4 && inMatch(); i++) { keys("key ESCAPE;wait 3000"); log({ demo: "left", try: i, waitedSec: Math.round((Date.now() - dw) / 1000) }); }
  const res = await interleavedGameMusic("gtho1-gm-interleaved");
  dump("gamemusic-menu.json", res);
  log({ gm: "interleaved", helperLeak: res.helperLeak, themeDuckDb: res.themeDuckDb, duckDeltaDb: res.duckDeltaDb, muteDeltaDb: res.muteDeltaDb, inMatch: res.inMatch, suppressed: res.suppressed, error: res.error });
  const fm = pt("logs", "--lease", lease, "--inst", inst, "--grep", "FMOD music category");
  const dTheme = res.themeDuckDb, dDuck = res.duckDeltaDb, dMute = res.muteDeltaDb;
  check("Phase B: gameMusic keep leaves the theme, duck lowers it 9-15 dB, mute is quieter still (menu; interleaved keep/duck/keep/mute windows of one capture, median of the pairs, no demo match, Holo's helper silent; the mute floor is the game's other sounds)",
    res.ok && !res.inMatch && !res.helperLeak && res.duckPairs >= 2 && dDuck != null && dMute != null && dDuck >= 9 && dDuck <= 15 && dMute > dDuck + 3 &&
      /^false/.test(res.suppressed.keep) && /^true/.test(res.suppressed.duck) && /^true/.test(res.suppressed.mute) && !res.suppressed.duck.includes(",") && !res.suppressed.mute.includes(","),
    { duckDeltaDb: dDuck, duckPairs: res.duckPairs, themeOnlyDuckDb: dTheme, helperLeak: res.helperLeak, muteDeltaDb: dMute, pairs: res.pairs, inMatch: res.inMatch, suppressed: res.suppressed, error: res.error, fmodReadback: fm && (fm.lines || fm.text || fm) });
  lua("wum.config.set('gameMusic', 'mute') HOLO_TEST.CFG.poll() return 'ok'");
  lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(false))");
}

// a quick match: the music keeps playing from the menu into the match; gameMusic modes there; killed by the lease release
if (want("match")) {
  const tgt = items().find((x) => x.k === "yt") || items()[0];
  log({ play: val(lua(`return tostring(HOLO_TEST.MUSIC.playItem(${tgt.id}, 120000))`)) });
  await waitFor((s) => s.p && s.p.paused === false && s.audible, { maxSec: 80 });
  const pre = st();
  const matchStart = Date.now();
  const flow = pt("flow", "quick", "--lease", lease, "--inst", inst, "--timeout", "240");
  log({ flow });
  await sleep(6000);
  const during = st();
  grab("gtho1-B-match", "mtgrab");
  dump("state-match.json", { pre, during, inMatch: inMatch(), flow });
  check("Phase B: the music continues from the menu into the quick match (same player, time advanced)", during.p && pre.p && during.p.id === pre.p.id && during.p.t > pre.p.t && during.p.paused === false && during.suppressed === true && during.ms.s === "play", { pre: pre.p, during: during.p, suppressed: during.suppressed, inMatch: inMatch() });
  const mm = {};
  lua("local p = HOLO_TEST.TAPE.player() return tostring(p and p:mute(true))");
  for (const mode of ["keep", "duck", "mute"]) {
    lua(`wum.config.set('gameMusic', '${mode}') HOLO_TEST.CFG.poll() return 'ok'`);
    await sleep(3500);
    const sup = val(lua("local a, b = wum.audio.music.suppressed() return tostring(a) .. ' ' .. tostring(b)"));
    const a = audio(`gtho1-match-${mode}`, 5);
    mm[mode] = { suppressed: sup, rmsDb: a.rmsDb };
    log({ matchGm: mode, ...mm[mode] });
    if (Date.now() - matchStart > 150000) break;
  }
  dump("gamemusic-match.json", mm);
  check("Phase B: gameMusic keep/duck/mute in the quick match change the game music's state", mm.keep && mm.duck && mm.mute && /^false/.test(mm.keep.suppressed) && /^true/.test(mm.duck.suppressed) && /^true/.test(mm.mute.suppressed) && mm.keep.rmsDb > mm.mute.rmsDb, { mm });
  log({ secondsInMatch: (Date.now() - matchStart) / 1000, note: "the lease release kills the game; no match end" });
}

out.done = true; save();
console.log("DRIVER DONE", JSON.stringify(Object.fromEntries(Object.entries(out.checks).map(([k, v]) => [k, v.ok]))));
