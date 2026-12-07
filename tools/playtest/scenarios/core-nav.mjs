// core-nav.mjs: the in-game acceptance of wum.game.nav() (Melange 0.21, Mentat task core-nav). Offline, two human teams,
// no CPU team. Uses the test-only client mod scenarios/core-nav/cn-nav.
//
//   node core-nav.mjs [--build <dist>] [--out D] [--inst X]
//
// (1) DinerMight: the graph is built while the match records; every node is checked against the land by the game's own
//     ray (level.test.landRay, a path the builder does not use); (2) that recording replays with nav never called, so
//     building the graph changed nothing in the match; (3) the same node checks on Caldera.
import fs from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { pt, lua, verb, keys, mark, logs, sleep, log, Checks, finish, argv, HERE } from "./landsraad-lib.mjs";

const a = argv();
const WT = path.resolve(HERE, "..", "..", "..").replace(/\\/g, "/");
const BUILD = String(a.build || `${WT}/dist-va-corenav`);
const OUT = String(a.out || `${process.env.TEMP.replace(/\\/g, "/")}/core-nav`).replace(/\\/g, "/");
let INST = String(a.inst || "").toUpperCase();   // default: pt lease --solo (W first, else a free A..D)
const MODS = [`va-probe=C:/Users/Jamin/Desktop/melange-private/testmods/va-probe`, `cn-nav=${HERE.replace(/\\/g, "/")}/core-nav/cn-nav`,
  `foldspace=C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace`];
fs.mkdirSync(OUT, { recursive: true });

const c = new Checks("core-nav");
let L = null;
const J = (v) => (typeof v === "string" ? JSON.parse(v) : v);
const cn = async (code) => J(await lua(L, INST, code, { mod: "cn-nav" }));
const client = async (code) => J(await lua(L, INST, code, { target: "client" }));
const rpc = async (m, p = {}, t = 60) => { const r = await pt(["rpc", "--lease", L, "--inst", INST, m, JSON.stringify(p)], { timeoutSec: t, quiet: true }); return r.ok ? r.result : { error: r.error || r.text }; };
const melange = async (since, grep) => (await logs(L, INST, { since, grep, limit: 20000 })).lines;

async function toMenu() {
  for (let i = 0; i < 30; i++) { try { if ((await client("return wum.json.encode({m = wum.game.inMatch()})")).m === false) return true; } catch { /* busy */ } await sleep(1000); }
  return false;
}
async function start(base) {
  const body = { base, teams: [{ human: true, worms: 4 }, { human: true, worms: 4 }], scheme: { name: "corenav", fields: { TurnTime: 30000 } } };
  for (let k = 0; k < 3; k++) {
    await toMenu();
    await sleep(6000);
    const m0 = await mark(L, INST);
    log("level.test", base, JSON.stringify(await rpc("level.test", body)).slice(0, 300));
    for (let t = 0; t < 50; t++) {
      await sleep(2000);
      if ((await rpc("level.test.probe", {}, 20))?.probe?.playing) return m0;
      if ((await melange(m0, "\\[levels\\] test failed")).length) break;
    }
    await rpc("level.test.quit", {}, 20);
    if (!(await toMenu())) await keys(L, INST, "key ESCAPE;wait 2500");
  }
  return null;
}

async function rows(what, n) {
  const out = [];
  for (let i = 1; i <= n; i += 1000) out.push(...(await cn(`return CN_NAV.rows("${what}", ${i}, 1000)`)).rows.split(";"));
  return out.map((s) => s.split(","));
}

// the graph of the running match: built by the mod's frame callback, dumped, and checked
async function graph(tag, m0) {
  const teams = await client("return wum.json.encode(wum.game.teams())");
  c.add(`${tag}-no-cpu-team`, teams.length === 2 && teams.every((t) => !t.ai), teams.map((t) => ({ slot: t.slot, ai: t.ai })));
  await cn("return CN_NAV.start()");
  let st = null;
  for (let i = 0; i < 120; i++) { await sleep(2000); st = await cn("return CN_NAV.stats()"); if (st.ready) break; }
  c.add(`${tag}-built`, st?.ready && st.same === true, st);
  if (!st?.ready) return;
  const line = (await melange(m0, "\\[nav\\] graph")).map((x) => x.replace(/^.*\[nav\]/, "[nav]"));
  c.fact(`${tag}-log`, line);
  c.add(`${tag}-built-once`, line.length === 1, line.join(" | "));
  const nodes = (await rows("nodes", st.nodes)).map((r) => r.map(Number));
  const links = (await rows("links", st.links)).map((r) => ({ a: +r[0], b: +r[1], kind: r[2], cost: +r[3] }));
  const worms = await client("local o = {} for _, w in ipairs(wum.game.worms()) do o[#o+1] = {slot = w.slot, x = w.pos.x, y = w.pos.y, z = w.pos.z} end return wum.json.encode(o)");
  const wl = (await client("return wum.json.encode({w = wum.game.match().waterLevel})")).w;
  let ok = 0, rayErr = 0;
  const bad = [];
  for (let i = 0; i < nodes.length; i += 64) {
    const part = nodes.slice(i, i + 64);
    let rays = null;
    for (let k = 0; k < 4 && !rays; k++) rays = (await rpc("level.test.landRay", { segments: part.map(([x, y, z]) => [x, y + 10, z, x, y - 10, z]) })).rays;
    if (!rays) { rayErr += part.length; continue; }
    part.forEach((n, k) => {
      const r = rays[k], good = r.hit && Math.abs(r.at[1] - n[1]) <= 3 && r.normal[1] >= 0.5;
      if (good) ok++; else bad.push({ n, r });
    });
  }
  const pct = +(100 * ok / nodes.length).toFixed(2);
  c.add(`${tag}-nodes-on-walkable-land`, nodes.length > 500 && rayErr === 0 && pct >= 95, { nodes: nodes.length, ok, pct, rayErr, bad: bad.slice(0, 3) });
  // what the links join: components over walks, and what every worm can get to
  const adj = nodes.map(() => []), walk = nodes.map(() => []);
  const kinds = {}, badLink = [];
  for (const l of links) {
    kinds[l.kind] = (kinds[l.kind] || 0) + 1;
    const p = nodes[l.a - 1], q = nodes[l.b - 1];
    if (!p || !q || l.a === l.b || !(l.cost > 0)) { badLink.push(l); continue; }
    adj[l.a - 1].push(l.b - 1);
    if (l.kind === "walk") { adj[l.b - 1].push(l.a - 1); walk[l.a - 1].push(l.b - 1); walk[l.b - 1].push(l.a - 1); if (Math.hypot(p[0] - q[0], p[2] - q[2]) > 1.5 * st.cell) badLink.push(l); }
  }
  const flood = (g, s, seen = new Set([s])) => { const q = [s]; while (q.length) for (const m of g[q.pop()]) if (!seen.has(m)) { seen.add(m); q.push(m); } return seen; };
  const done = new Set(); let biggest = 0, parts = 0;
  for (let i = 0; i < nodes.length; i++) if (!done.has(i)) { const s = flood(walk, i); s.forEach((x) => done.add(x)); parts++; biggest = Math.max(biggest, s.size); }
  const at = worms.map((w) => { let best = null; nodes.forEach((n, i) => { const d = Math.hypot(n[0] - w.x, n[1] - w.y, n[2] - w.z); if (!best || d < best.d) best = { i, d: +d.toFixed(1), y: n[1] - w.y }; }); return { slot: w.slot, node: best.i + 1, d: best.d, reach: flood(adj, best.i).size }; });
  c.fact(`${tag}-links`, { kinds, walkParts: parts, biggestWalkPart: biggest, worms: at, belowWater: nodes.filter((n) => n[1] < wl).length, waterLevel: wl });
  c.add(`${tag}-links-sane`, badLink.length === 0 && kinds.walk > nodes.length, { kinds, bad: badLink.slice(0, 3), biggest, parts, worms: at });
  fs.writeFileSync(`${OUT}/nav-${tag}.json`, JSON.stringify({ st, line, pct, bad, nodes, links, worms, at }));
  await cn("return CN_NAV.stop()");
}

async function main() {
  for (let i = 0; i < 400 && !L; i++) {
    const r = await pt(["lease", ...(INST ? ["--inst", INST] : ["--solo"]), "--guards", "on,matchStarted", "--max-minutes", "45", "--agent", "core-nav", "--purpose", "core-nav: wum.game.nav on two maps", "--wait", "3600"], { timeoutSec: 540 });
    if (r.ok) { L = r.lease.id; INST = r.lease.inst; } else { log(String((r.reasons || [r.error]).join("; ")).slice(0, 200)); await sleep(3000); }
  }
  if (!L) throw new Error("no lease");
  c.fact("lease", { id: L, inst: INST });
  const ids = MODS.map((m) => m.split("=")[0]).join(",");
  const d = await pt(["deploy", "--lease", L, "--build", BUILD, "--profile", "solo", "--mods", MODS.join(","), "--only", ids, "--exempt", ids, "--ini", "Rules.Dir=Melange/rules-core-nav", "--ini", "Testing.Enabled=1"]);
  if (!c.add("deploy", d.ok, d.ok ? d.build : d.error)) return;
  const la = await pt(["launch", "--lease", L, "--inst", INST, "--ready-sec", "420"], { timeoutSec: 500 });   // a busy box boots slowly
  if (!c.add("launch", la.ok, la.error || la.pid)) return;
  c.fact("boot", (await pt(["flow", "boot", "--lease", L, "--inst", INST], { timeoutSec: 300 })).ok);

  const m0 = await start("Multi.DinerMight");
  if (!c.add("diner-playing", !!m0, "")) return;
  await graph("diner", m0);
  await sleep(20000);
  await rpc("level.test.quit");
  await toMenu();
  await sleep(3000);
  const wsr = ((await melange(m0, "recorder: session")).map((l) => /recorder: session \d+ -> (\S+\.wsr)/.exec(l)).filter(Boolean).pop() || [])[1]?.replace(/\\/g, "/");
  const info = wsr ? String(spawnSync(process.env.PYTHON || "python", ["-I", `${WT}/tools/wsr/wsr.py`, "info", wsr], { encoding: "utf8" }).stdout) : "";
  const ticks = +(/^ticks (\d+)/m.exec(info) || [])[1] || 0;
  if (wsr) fs.copyFileSync(wsr, `${OUT}/${path.basename(wsr)}`);
  c.add("diner-recorded", ticks > 1000, { wsr, ticks });

  const m2 = await start("Multi.foldspace_caldera");
  if (c.add("caldera-playing", !!m2, "")) await graph("caldera", m2);
  await rpc("level.test.quit");
  await toMenu();

  if (ticks > 1000) {   // last: the longest step
    const m1 = await mark(L, INST);
    await verb(L, INST, `wormsign.replay arm ${wsr}`);
    await start("Multi.DinerMight");
    let fin = "";
    for (let i = 0; i < 300 && !fin; i++) { await sleep(3000); fin = (await melange(m1, "replay finished|replay failed"))[0] || ""; }
    const cm = /compared (\d+), matched (\d+)/.exec(fin);
    const div = (await melange(m1, "REPLAY DIVERGENCE"))[0] || "";
    // level.test.quit is not a recorded input: the tick it tears the match down in (the last) cannot match
    const t = /DIVERGENCE at tick (\d+)/.exec(div);
    const teardown = cm && t && +t[1] === ticks - 1 && +cm[2] === +cm[1] - 1;
    c.add("diner-replays-clean-without-nav", cm && +cm[1] > 1000 && (cm[1] === cm[2] || teardown) && !(await melange(m1, "\\[nav\\] graph")).length, { fin: fin.slice(0, 300), div: div.slice(0, 300), ticks });
    await rpc("level.test.quit");
  }
}

try { await main(); } catch (e) { c.add("ran", false, String(e.stack || e)); }
if (L) {
  try { fs.writeFileSync(`${OUT}/melange-lines.log`, (await melange(null, "\\[nav\\]|\\[wormsign\\]|\\[levels\\]|ASSERT|ERROR|Melange 0\\.")).join("\n")); } catch { /* */ }
  await pt(["collect", "--lease", L, "--scenario", "core-nav", "--worktree", WT], { timeoutSec: 200 });
  const rel = await pt(["release", "--id", L], { timeoutSec: 200 });
  c.add("save-unchanged", rel.ok && rel.restored?.save?.changed === false, JSON.stringify(rel.restored?.save ?? rel.error ?? null));
  const out = await finish(L, c, { evDir: OUT });
  console.log(JSON.stringify({ lease: L, pass: out.pass, checks: c.list, facts: c.facts }, null, 1));
  process.exit(out.pass ? 0 : 1);
}
console.log(JSON.stringify(c.list));
process.exit(1);
