// landsraad-presets, the LocalNet half (gt-ld-2). Loaded by landsraad-presets.mjs; see its header.
//
// One P2 lease (C hosts, D joins), one test-only plugin copy (LANDSRAAD_DBG) on both:
//   lobby 1  the host sets rules, saves a preset, changes the rules, loads the preset: both peers' lobby digests
//            (hash16) are equal after each step; the joiner's writes are refused (core: not-host; panel: read-only);
//            the keyboard leak check (arrows with the panel's Weapons grid open never move the lobby menu behind it);
//            the host leaves: D becomes the owner and has no stale rules (no hash, no document, no match rules).
//   lobby 2  C joins D's lobby, D loads the preset it saved as a joiner, both ready up: both machines apply the same
//            document (equal applied hash16 and scheme fnv), Record=1 records it on both (isolated replays dir),
//            `pt desync` PASS; killed by the release.
// The replay of a recording is the local phase's (a LocalNet recording is a 2-team Deathmatch that the Quick Game
// replay route cannot reproduce).
import * as P from "../lib/png.mjs";
import { lobbyLook } from "../lib/flows.mjs";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";

export async function netPhaseImpl(X) {
  const { pt, lua, kv, after, check, checks, save, log, sleep, lease, finishLease, rd, EV, TAG, BUILD, PRIVATE, FOLD, TESTENV, DOC_LUA, RULES_DIR, dbg, fs, path } = X;
  const slugOf = (n) => n.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "").slice(0, 48);
  const name = `va-${TAG}-net`;
  const joinName = `va-${TAG}-joiner`;
  const out = {};
  // the first free pair (P2 by default order is P1 then P2); the host is the first instance of the pair
  const L = await lease(["--pair", "--guards", "on,matchStarted", "--max-minutes", "45", "--purpose", "gt-ld-2 presets LocalNet"]);
  if (!L) return check("net.lease", false, "no lease");
  const [H, J] = L.pair;
  const mine = [];
  const ck = (n, p, d) => { check(n, p, d); mine.push(checks[checks.length - 1]); };
  const shot = async (inst, label, via = "mtgrab") => {
    const g = await pt(["grab", "--lease", L.id, "--inst", inst, "--label", label, "--via", via], { timeoutSec: 90 });
    return g.file ? { file: g.file, img: P.decode(fs.readFileSync(g.file)) } : null;
  };
  const hwnds = {};
  const inp = process.env.INP || (() => {
    const exe = path.join(EV, "inp.exe");
    if (!fs.existsSync(exe)) spawnSync("C:/Windows/Microsoft.NET/Framework/v4.0.30319/csc.exe", ["/nologo", `/out:${exe}`, path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "native", "inp.cs")]);
    return exe;
  })();
  const realKeys = async (inst, csv) => {
    for (let t = 0; t < 4; t++) {
      const r = spawnSync(inp, [String(hwnds[inst]), "key", csv], { encoding: "utf8", timeout: 60000 });
      let j; try { j = JSON.parse((r.stdout || "").trim().split("\n").pop()); } catch { j = { ok: false, error: "no-json " + (r.stdout || r.stderr || "").slice(0, 100) }; }
      if (j.ok) return j;
      await sleep(3000);
    }
    return { ok: false };
  };
  const keys = (inst, seq) => pt(["keys", "--lease", L.id, "--inst", inst, "--seq", seq], { timeoutSec: 90 });
  const lobby = async (inst) => {
    const r = await lua(L.id, inst, `local l = wum.rules.lobby()
local o = {"inLobby=" .. tostring(l.inLobby), "owner=" .. tostring(l.owner), "hash=" .. tostring(l.hash16), "mode=" .. tostring(l.mode), "ack=" .. tostring(l.ourAck), "holding=" .. tostring(l.holding), "why=" .. tostring(l.why), "members=" .. tostring(l.members and #l.members), "doc=" .. tostring(l.doc ~= nil)}
local D = LANDSRAAD_DBG
o[#o + 1] = "readonly=" .. tostring(D.ST.readonly())
local ok, pill = pcall(D.LOBBY.pillText)
o[#o + 1] = "pill=" .. tostring(ok and pill or "none")
local d = wum.rules.draft()
o[#o + 1] = "draft=" .. tostring(d ~= nil)
o[#o + 1] = "match=" .. tostring(wum.rules.match() ~= nil)
return table.concat(o, "\\n")`);
    return { ...kv(r.text), ok: r.ok, text: r.text };
  };
  const waitHash = async (inst, want, sec = 40) => {
    let s;
    for (let t = 0; t < sec; t += 4) { s = await lobby(inst); if (s.hash === want) return s; await sleep(2000); }
    return s;
  };
  try {
    const dep = await pt(["deploy", "--lease", L.id, "--profile", "net", "--build", BUILD,
      "--mods", `landsraad=${dbg},va-probe=${PRIVATE}/testmods/va-probe,foldspace=${FOLD}`,
      "--only", "landsraad,va-probe,foldspace", "--exempt", "va-probe", "--ini", `Rules.Dir=${RULES_DIR}`], { timeoutSec: 240 });
    if (!dep.ok) throw new Error("deploy: " + JSON.stringify(dep).slice(0, 300));
    const la = await Promise.all([H, J].map((i) => pt(["launch", "--lease", L.id, "--inst", i], { timeoutSec: 300 })));
    if (!la.every((r) => r.ok)) throw new Error("launch: " + JSON.stringify(la).slice(0, 300));
    [H, J].forEach((i, k) => { hwnds[i] = la[k].hwnd; });
    for (const [i, r] of (await Promise.all([H, J].map((i) => pt(["flow", "boot", "--lease", L.id, "--inst", i, "--run-id", `${TAG}-n`], { timeoutSec: 330 })))).entries())
      if (!r.ok) throw new Error(`boot ${[H, J][i]}: ` + JSON.stringify(r.failed));
    for (const [i, r] of (await Promise.all([H, J].map((i) => pt(["flow", "net-boot", "--lease", L.id, "--inst", i, "--run-id", `${TAG}-n`], { timeoutSec: 240 })))).entries())
      if (!r.ok) throw new Error(`net-boot ${[H, J][i]}: ` + JSON.stringify(r.failed));
    const hr = await pt(["flow", "net-host", "--lease", L.id, "--inst", H, "--run-id", `${TAG}-n`], { timeoutSec: 240 });
    if (!hr.ok) throw new Error("net-host: " + JSON.stringify(hr.failed));
    await sleep(3000);
    const jr = await pt(["flow", "net-join", "--lease", L.id, "--inst", J, "--run-id", `${TAG}-n`], { timeoutSec: 240 });
    if (!jr.ok) throw new Error("net-join: " + JSON.stringify(jr.failed));
    await sleep(4000);

    // ---- the host sets rules and "use these rules": the joiner reads them
    const a = await lua(L.id, H, `local D = LANDSRAAD_DBG
D.ST.commit(${DOC_LUA}, "scenario")
D.ST.setActive(true)
local r, h, canon = wum.rules.resolve(D.ST.view())
return "hash=" .. tostring(h) .. "\\nactive=" .. tostring(wum.rules.isActive())`);
    out.hash = kv(a.text).hash;
    const sj = await waitHash(J, out.hash);
    const sh = await lobby(H);
    save("lobby1-host.txt", sh.text); save("lobby1-join.txt", sj.text);
    ck("net.lobby-owner-and-peer", sh.owner === "true" && sj.owner === "false" && sj.inLobby === "true", `host owner=${sh.owner}, joiner owner=${sj.owner} inLobby=${sj.inLobby}`);
    ck("net.peer-sees-host-hash", !!out.hash && sj.hash === out.hash && sh.hash === out.hash, `host ${sh.hash}, joiner ${sj.hash}, doc ${sj.doc}`);

    // ---- the host saves a preset, changes the rules, loads the preset again
    const pr = await lua(L.id, H, `local D = LANDSRAAD_DBG
local ok, slug = D.ST.PRESETS.saveAs("${name}", false)
return "saved=" .. tostring(ok) .. "," .. tostring(slug)`);
    ck("net.host-preset-saved", /saved=true/.test(pr.text), pr.text);
    await lua(L.id, H, `LANDSRAAD_DBG.ST.commit({format="melange-rules-1", mode="vanilla/FETXT.Scheme.QuickGame", scheme={TurnTime=60000}}, "change")
return "ok"`);
    let changed = await lobby(H);
    for (let t = 0; t < 40 && changed.hash === out.hash; t += 4) { await sleep(2000); changed = await lobby(H); }
    const sj2 = await waitHash(J, changed.hash);
    ck("net.change-reaches-peer", changed.hash !== out.hash && sj2.hash === changed.hash, `changed ${changed.hash}, joiner ${sj2.hash}`);
    const ld = await lua(L.id, H, `local ok, why = LANDSRAAD_DBG.ST.PRESETS.load("${slugOf(name)}")
return "load=" .. tostring(ok) .. "," .. tostring(why)`);
    const sj3 = await waitHash(J, out.hash);
    const sh3 = await lobby(H);
    save("lobby1-host-after-load.txt", sh3.text); save("lobby1-join-after-load.txt", sj3.text);
    ck("net.preset-load-equal-digests", /load=true/.test(ld.text) && sh3.hash === out.hash && sj3.hash === out.hash, `${ld.text}; host ${sh3.hash}, joiner ${sj3.hash}, expected ${out.hash}`);
    const g = await shot(J, "lobby1-joiner", "docshot");
    if (g) out.joinShot = g.file;

    // ---- the joiner's writes are refused
    const w = await lua(L.id, J, `local D = LANDSRAAD_DBG
local o = {}
local ok, why = wum.rules.setDraft({format="melange-rules-1", mode="vanilla/FETXT.Scheme.QuickGame", scheme={TurnTime=90000}})
o[#o + 1] = "setDraft=" .. tostring(ok) .. "," .. tostring(why)
o[#o + 1] = "readonly=" .. tostring(D.ST.readonly())
local okc, c = pcall(D.ST.commit, {format="melange-rules-1", mode="vanilla/FETXT.Scheme.QuickGame", scheme={TurnTime=90000}}, "joiner")
o[#o + 1] = "commit=" .. tostring(okc) .. "," .. tostring(c)
local s1, slug = D.ST.PRESETS.saveAs("${joinName}", false)
o[#o + 1] = "saveAs=" .. tostring(s1) .. "," .. tostring(slug)
local okl, lw = pcall(D.ST.PRESETS.load, "${slugOf(joinName)}")
o[#o + 1] = "load=" .. tostring(okl) .. "," .. tostring(lw)
local okp = pcall(D.ST.setActive, true)
o[#o + 1] = "active=" .. tostring(wum.rules.isActive())
return table.concat(o, "\\n")`);
    save("joiner-write.txt", w.text);
    const kw = kv(w.text);
    await sleep(3000);
    const sh4 = await lobby(H), sj4 = await lobby(J);
    ck("net.joiner-write-refused-core", /setDraft=false,not-host/.test(w.text), (w.text.match(/setDraft=[^\n]*/) || [""])[0]);
    ck("net.joiner-panel-readonly", kw.readonly === "true", `readonly ${kw.readonly}; commit ${kw.commit}; load ${kw.load}`);
    ck("net.joiner-write-no-effect-on-lobby", sh4.hash === out.hash && sj4.hash === out.hash, `host ${sh4.hash}, joiner ${sj4.hash}`);
    out.joinerSaved = /saveAs=true/.test(w.text);

    // ---- the keyboard leak: arrows with the panel's Weapons grid open never move the lobby menu behind it.
    // Real key presses (inp.exe: keybd_event into the game window) reach the panel's grid; the menu is read from
    // mt.grab (it shows the game, not the mod overlay): the highlight of the Teams / Game Style / grenade controls.
    const regions = [[640, 150, 1040, 440], [240, 470, 580, 560], [960, 540, 1100, 660]];
    const regDiff = (x, y) => {
      let sum = 0, n = 0;
      for (const [x0, y0, x1, y1] of regions) for (let yy = y0; yy < y1; yy += 3) for (let xx = x0; xx < x1; xx += 3) {
        const p = P.pixel(x.img, xx, yy), q = P.pixel(y.img, xx, yy);
        sum += Math.abs(p[0] - q[0]) + Math.abs(p[1] - q[1]) + Math.abs(p[2] - q[2]); n += 3;
      }
      return n ? sum / n : 255;
    };
    const base1 = await shot(H, "kb-base1"); await sleep(1500);
    const base2 = await shot(H, "kb-base2");
    const noise = base1 && base2 ? regDiff(base1, base2) : 255;
    await lua(L.id, H, `local D = LANDSRAAD_DBG
D.SHELL.setOpen(true)
D.SHELL.selectTab("weapons")
return "tab=" .. tostring(D.SHELL.tab) .. " open=" .. tostring(D.SHELL.isOpen())`);
    await sleep(2000);
    const selQ = `return "sel=" .. tostring(LANDSRAAD_DBG.WPN.selected()) .. " open=" .. tostring(LANDSRAAD_DBG.SHELL.isOpen()) .. " tab=" .. tostring(LANDSRAAD_DBG.SHELL.tab)`;
    const sel0 = (await lua(L.id, H, selQ)).text;
    // focus sits on the grenade (ready) button in a fresh lobby and DOWN/RIGHT leave it there; UP moves it away. So the
    // grenade's yellow focus look is the menu's keyboard cursor: it must survive UP presses while the panel has the keys.
    const grenade = (sh) => (sh ? lobbyLook(sh.img).grenade : "none");
    const arrows = "UP,UP,LEFT,UP,DOWN,RIGHT,DOWN";
    let route = "real";
    const rk = await realKeys(H, arrows);
    if (!rk.ok) { route = "automation"; await keys(H, arrows.split(",").map((k) => `key ${k};wait 300`).join(";")); }
    await sleep(800);
    const sel1 = (await lua(L.id, H, selQ)).text;
    const withPanel = await shot(H, "kb-panel-arrows");
    await lua(L.id, H, `LANDSRAAD_DBG.SHELL.setOpen(false) return "closed"`);
    await sleep(1500);
    const closed = await shot(H, "kb-closed");
    // the positive control: the same UP with the panel closed does move the menu focus off the grenade
    const rk2 = route === "real" ? await realKeys(H, "UP") : { ok: false };
    if (!rk2.ok) await keys(H, "key UP;wait 800");
    await sleep(800);
    const moved = await shot(H, "kb-control");
    const gBase = grenade(base1), gPanel = grenade(withPanel), gClosed = grenade(closed), gCtl = grenade(moved);
    const gridMoved = sel0 !== sel1;
    save("keyboard-leak.json", { route, noise, gBase, gPanel, gClosed, gCtl, sel0, sel1, rk, rk2 });
    ck("net.keyboard-grid-took-arrows", route === "real" && gridMoved, `${route} keys; ${sel0} -> ${sel1}`);
    ck("net.keyboard-no-leak", gBase === "yellow" && gPanel === "yellow" && gClosed === "yellow" && gCtl !== "yellow", `menu focus (grenade look) before ${gBase}, while the panel took arrows ${gPanel}, panel closed ${gClosed}; control UP with the panel closed ${gCtl}`);

    // ---- the host leaves. The session ends for the joiner (a 2-player lobby has no one to hand the lobby to), so the
    // joiner must hold no rules of the old lobby, and the lobby it then hosts itself starts clean.
    await keys(H, "key ESCAPE;wait 3000");
    await shot(H, "leave1");
    await keys(H, "key RETURN;wait 3000");   // "Press Return to leave the session"
    await shot(H, "leave2");
    let so;
    for (let i = 0; i < 12; i++) { so = await lobby(J); if (so.inLobby === "false") break; await sleep(3000); }
    await shot(J, "after-host-left");
    save("owner-change.txt", so.text);
    ck("net.host-left-session-ended-on-peer", so.inLobby === "false", `joiner inLobby ${so.inLobby}`);
    ck("net.peer-keeps-no-stale-rules", !so.hash || so.hash === "nil" || so.hash === "", `hash '${so.hash}', doc ${so.doc}, match ${so.match}, pill '${so.pill}'`);
    await keys(J, "key RETURN;wait 3500");  // "This session is no longer available"
    const nh = await pt(["flow", "net-host", "--lease", L.id, "--inst", J, "--run-id", `${TAG}-n2`], { timeoutSec: 240 });
    ck("net.new-owner-hosts", nh.ok, JSON.stringify(nh.failed || ""));
    out.ownerOk = nh.ok === true;
    if (out.ownerOk) {
      await sleep(3000);
      const no = await lobby(J);
      save("new-owner-lobby.txt", no.text);
      ck("net.new-owner-no-stale-rules", no.owner === "true" && (!no.hash || no.hash === "nil" || no.hash === "") && no.doc === "false" && no.match === "false", `owner ${no.owner}, hash '${no.hash}', doc ${no.doc}, match ${no.match}`);
      ck("net.new-owner-pill-none", no.owner === "true" && !/QuickGame|Classic|change/i.test(no.pill || ""), `pill '${no.pill}'`);
      await shot(J, "owner-core");
      await shot(J, "owner-pill", "docshot");
    }

    // ---- lobby 2: C joins D's lobby; D (the owner) loads its own preset; both ready; a recorded rules match
    if (out.ownerOk) {
      const jr2 = await pt(["flow", "net-join", "--lease", L.id, "--inst", H, "--run-id", `${TAG}-n2`], { timeoutSec: 240 });
      ck("net.rejoin", jr2.ok, JSON.stringify(jr2.failed || ""));
      await sleep(4000);
      const sr = await lobby(H);
      ck("net.rejoiner-no-stale-rules", sr.inLobby === "true" && (!sr.hash || sr.hash === "nil" || sr.hash === "") && sr.doc === "false", `inLobby ${sr.inLobby}, hash '${sr.hash}', doc ${sr.doc}, pill '${sr.pill}' (its own old draft is still active)`);
      const own = await lua(L.id, J, `local D = LANDSRAAD_DBG
local ok, why = D.ST.PRESETS.load("${slugOf(joinName)}")
D.ST.setActive(true)
local r, h = wum.rules.resolve(D.ST.view())
return "load=" .. tostring(ok) .. "," .. tostring(why) .. "\\nhash=" .. tostring(h)`);
      out.hash2 = kv(own.text).hash;
      ck("net.new-owner-loads-own-preset", /load=true/.test(own.text) && out.hash2 === out.hash, `${own.text.replace(/\n/g, " ")}; expected ${out.hash}`);
      const sc = await waitHash(H, out.hash2);
      ck("net.rejoiner-sees-rules", sc.hash === out.hash2, `rejoiner ${sc.hash}`);
      const rj = await pt(["flow", "ready", "--lease", L.id, "--inst", H, "--run-id", `${TAG}-n2`], { timeoutSec: 200 });
      const rh = await pt(["flow", "ready", "--lease", L.id, "--inst", J, "--run-id", `${TAG}-n2`], { timeoutSec: 200 });
      ck("net.ready", rj.ok && rh.ok, JSON.stringify([rj.failed, rh.failed]));
      let started = false;
      for (let i = 0; i < 40 && !started; i++) { await sleep(3000); started = [H, J].every((i2) => /\[net\] ===== match 1 in progress/.test(rd(`${TESTENV}/${i2}/Melange/Melange.log`)) || /===== match 1 in progress/.test(rd(`${TESTENV}/${i2}/Net_DESKTOP-N9QE44H.log`))); }
      ck("net.match-started", started, "match 1 in progress on both");
      if (started) {
        let t = 0;
        for (let n = 0; n < 2; n++) { const w2 = await pt(["turn", "wait", "--lease", L.id, "--after", t, "--sec", 120], { timeoutSec: 150 }); if (!w2.ok) break; t = w2.turn; }
        await sleep(5000);
        const ap = {};
        for (const i2 of [H, J]) {
          const lg = rd(`${TESTENV}/${i2}/Melange/Melange.log`);
          ap[i2] = { applied: (lg.match(/\[rules\] applied (\w+) [^\n]*scheme fnv (\w+)/) || []).slice(1, 3), lines: (lg.match(/\[rules\] [^\n]*/g) || []).filter((l) => /applied|frozen|from lobby|mismatch|hold/.test(l)).slice(-6) };
        }
        save("applied.json", ap);
        ck("net.applied-equal-digests", !!ap[H].applied[0] && ap[H].applied[0] === ap[J].applied[0] && ap[H].applied[1] === ap[J].applied[1] && ap[H].applied[0] === out.hash, `C ${ap[H].applied.join("/")}, D ${ap[J].applied.join("/")}, expected ${out.hash}`);
        const rec = [H, J].map((i2) => /recorder: session \d+ -> /.test(rd(`${TESTENV}/${i2}/Melange/Melange.log`)));
        ck("net.recorded-both", rec.every(Boolean), `C ${rec[0]}, D ${rec[1]}`);
        const ds = await pt(["desync", "--lease", L.id, "--turns", "1"], { timeoutSec: 150 });
        save("desync.json", ds);
        ck("net.desync-pass", ds.verdict === "PASS", `${ds.verdict} ${JSON.stringify((ds.checks || []).filter((c) => !c.pass)).slice(0, 150)}`);
        const ex = await pt(["collect", "--lease", L.id, "--scenario", "landsraad-presets-net", "--worktree", "C:/Users/Jamin/Desktop/melange-wt-playtest-gt-ld-2"], { timeoutSec: 120 });
        save("collect.json", ex);
      }
    }
  } catch (e) { ck("net.error", false, String(e.message || e)); }
  await finishLease(L, "landsraad-presets-net", mine);
  for (const i of [H, J]) fs.rmSync(`${TESTENV}/${i}/${RULES_DIR}`, { recursive: true, force: true });
}
