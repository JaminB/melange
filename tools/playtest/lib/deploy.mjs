// pt deploy: put a build, a plugin set and an ini profile into the instances of a lease. The game must be closed.
// Melange.ini and local.cfg are restored by the lease's end (their sha256 snapshot); plugin sets are restored from
// <run>/<inst>/plugins-backup by the same end; the asi/pdb/exe stay (the previous ones are kept in <run>/<inst>/build-before).
import fs from "node:fs";
import crypto from "node:crypto";
import realSys from "./sys.mjs";
import { instDir } from "./config.mjs";
import { dirs, readJson, writeJson, findLease, gamesOf } from "./lease.mjs";
import { verifyAsi, expectedVersion } from "./build.mjs";
import { applyIni, readIni } from "./ini.mjs";
import * as plugins from "./plugins.mjs";

const sha = (p) => (fs.existsSync(p) ? crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex") : null);
const fwd = (p) => String(p).split(String.fromCharCode(92)).join("/").replace(/\/+$/, "");
const bs = (p) => fwd(p).split("/").join(String.fromCharCode(92));
const FILES = [["melange.asi", true], ["Melange.pdb", false], ["Melange.exe", false]];

/**
 * The ini edits for one instance: [[section, key, value], ...]. info: {inst, name, basePort, oasis, dir}.
 * profile "net" (pairs) exchanges wormsign hashes, "solo" does not. LocalNet is on in both, so a test instance can never reach
 * a real Steam lobby.
 */
export function profileEdits(info, { profile = "net", extra = [], secrets = [] } = {}) {
  const e = [
    ["Automation", "Enabled", 1], ["Automation", "RunInBackground", 1],
    ["LocalNet", "Enabled", 1], ["LocalNet", "Name", info.name], ["LocalNet", "BasePort", info.basePort],
    ["Oasis", "Enabled", 1], ["Oasis", "Port", info.oasis], ["Oasis", "PortRange", 1], ["Oasis", "AutoStart", 1],
    ["MirageTest", "Enabled", 1], ["DocShot", "Enabled", 1],
    ["TestIso", "Enabled", 1], ["TestIso", "ReplaysDir", "Melange\\replays-va"], ["TestIso", "UrlFile", "Melange\\oasis_url.txt"], ["TestIso", "Tag", info.inst],
    ["SaveSandbox", "Enabled", 1], ["SaveSandbox", "Dir", "Melange\\save"], ["SaveSandbox", "Seed", 1],
    ["TestInput", "Enabled", 1], // va.press for `pt turn fire` online (private module; a build without it ignores the section)
    ["NetSession", "FixCameraHold", 1],
    ["Display", "Fullscreen", 0],
    ["Rules", "Dir", "Melange/rules-va"],
    ["Logging", "Dir", `${bs(info.dir)}\\Melange\\logs-va`], ["Logging", "MaxSessions", 50],
    ["Wormsign", "Record", 1], ["Wormsign", "KeepMatches", 100000], ["Wormsign", "MaxMB", 100000], ["Wormsign", "Exchange", profile === "solo" ? 0 : 1], ["Wormsign", "OnDesync", "report"],
    ["Update", "Enabled", 0], ["Thumper", "SweepIncompatible", 0], ["Store", "Enabled", 0],
  ];
  for (const x of extra) e.push(x);
  for (const x of secrets) e.push(x);
  return e;
}

/** "Sec.Key=V" -> [Sec, Key, V]. */
export function parseKv(s) {
  const eq = String(s).indexOf("=");
  const lhs = eq < 0 ? "" : s.slice(0, eq), dot = lhs.indexOf(".");
  if (eq < 0 || dot <= 0 || dot === lhs.length - 1) throw new Error(`'${s}': expected Section.Key=Value`);
  return [lhs.slice(0, dot), lhs.slice(dot + 1), s.slice(eq + 1)];
}

/** "id=path,id=path" (paths without commas). */
export function parseMods(s) {
  return String(s || "").split(",").map((x) => x.trim()).filter(Boolean).map((x) => {
    const i = x.indexOf("="); if (i <= 0) throw new Error(`--mods '${x}': expected id=path`);
    return { id: x.slice(0, i), from: plugins.resolveSource(x.slice(0, i), x.slice(i + 1)) };
  });
}

export function deploy(cfg, opt, sys = realSys, env = process.env) {
  const lease = findLease(cfg, { id: opt.lease, inst: opt.inst }, sys);
  if (!lease) return { ok: false, error: "no such lease (leases end on release, deadline and kill)", lease: opt.lease };
  const insts = lease.insts;
  const run = lease.restore?.run || `${dirs(cfg).runs}/${lease.id}`;
  const refuse = (error, more = {}) => ({ ok: false, error, lease: lease.id, ...more });

  const running = gamesOf(cfg, lease, sys);
  if (running.length) return refuse("a game of this lease is running: deploy only while it is closed", { pids: running.map((g) => g.pid) });

  // build
  let build = null;
  if (opt.build) {
    const dist = fwd(opt.build);
    const asi = `${dist}/melange.asi`;
    if (!fs.existsSync(asi)) return refuse(`no melange.asi in ${dist}`);
    if (/\/dist$/i.test(dist) && !opt.allowDist) return refuse("refusing the public dist\\ folder: build with `pt build --out va-<name>` and deploy dist-va-<name>");
    let version = opt.version;
    try { version ??= opt.worktree ? expectedVersion(opt.worktree) : expectedVersionFromDist(dist); } catch { /* checked below */ }
    if (!version) return refuse("cannot tell which version this build must carry: pass --version 'Melange x.y.z' (or --worktree)");
    const v = verifyAsi(asi, { version, skip: opt.skipMarkers || [] });
    if (!v.ok) return refuse(`build lacks markers: ${v.missing.join(", ")}`, { build: v });
    build = { dist, ...v };
  }

  // plugin sets: plan every instance before touching anything; a pair must end with equal content
  const install = opt.mods || [];
  const always = opt.always ?? cfg.alwaysPlugins ?? [];
  const exempt = new Set(opt.exempt ?? cfg.exemptPlugins ?? []);
  const wantPlugins = install.length || opt.only;
  const plans = {};
  if (wantPlugins) {
    try { for (const i of insts) plans[i] = plugins.plan(`${instDir(cfg, i)}/Mods`, { install, only: opt.only || null, always }); }
    catch (e) { return refuse(String(e.message || e)); }
  }
  if (insts.length > 1 && wantPlugins) {
    const ref = insts[0];
    const sig = (i) => JSON.stringify(Object.entries(plans[i].enabled).filter(([id]) => !exempt.has(id)));
    const diffs = [];
    for (const i of insts.slice(1)) {
      if (sig(i) === sig(ref)) continue;
      const a = plans[ref].enabled, b = plans[i].enabled;
      for (const id of new Set([...Object.keys(a), ...Object.keys(b)])) {
        if (exempt.has(id) || a[id] === b[id]) continue;
        diffs.push(`${id}: ${ref} ${a[id] ? a[id].slice(0, 10) : "off"} vs ${i} ${b[id] ? b[id].slice(0, 10) : "off"}`);
      }
    }
    if (diffs.length) return refuse("the pair's plugin content differs (the lobby's mod hash would split them)", { diffs });
  }

  // ini edits and secrets (values from the environment only)
  let extra, secrets;
  try {
    extra = (opt.ini || []).map(parseKv);
    secrets = (opt.secret || []).map((s) => {
      const [sec, key, v] = parseKv(s);
      const m = /^env:([A-Za-z_][A-Za-z0-9_]*)$/.exec(v);
      if (!m) throw new Error(`--secret ${sec}.${key}: the value must be env:VAR (a secret is never given on the command line)`);
      if (!env[m[1]]) throw new Error(`--secret ${sec}.${key}: environment variable ${m[1]} is not set`);
      return [sec, key, env[m[1]]];
    });
  } catch (e) { return refuse(String(e.message || e)); }
  const profile = opt.profile || (lease.mode === "solo" ? "solo" : "net");
  if (!["net", "solo"].includes(profile)) return refuse("--profile: net or solo");

  // do it
  const manifest = { lease: lease.id, at: new Date().toISOString(), profile, build: build && { dist: build.dist, sha256: build.sha256, version: build.version, skipped: build.skipped }, insts: {} };
  for (const i of insts) {
    const dir = instDir(cfg, i), m = (manifest.insts[i] = {});
    if (build) {
      const before = `${run}/${i}/build-before`;
      m.files = [];
      for (const [name, required] of FILES) {
        const src = `${build.dist}/${name}`, dst = `${dir}/${name}`;
        if (!fs.existsSync(src)) { if (required) return refuse(`${src} is missing`); continue; }
        const was = sha(dst), now = sha(src);
        if (was !== now) {
          if (was) { fs.mkdirSync(before, { recursive: true }); if (!fs.existsSync(`${before}/${name}`)) fs.copyFileSync(dst, `${before}/${name}`); }
          fs.copyFileSync(src, dst);
        }
        m.files.push({ name, sha256: now, before: was, copied: was !== now });
      }
    }
    if (wantPlugins) {
      const r = plugins.apply(`${dir}/Mods`, plugins.backupDirOf(run, i), { install, only: opt.only || null, always });
      m.plugins = { on: r.enabled, off: r.off, installed: r.installed };
    }
    const info = { inst: i, dir, ...lease.ports[i] };
    const edits = profileEdits(info, { profile, extra, secrets });
    const iniFile = `${dir}/Melange.ini`;
    fs.writeFileSync(iniFile, Buffer.from(applyIni(readIni(iniFile), edits), "utf8"));
    m.ini = { sha256: sha(iniFile), keys: edits.map(([s, k, v]) => `${s}.${k}=${secrets.some((x) => x[0] === s && x[1] === k) ? "<redacted>" : v}`) };
    if (build) {
      const d = `${dirs(cfg).state}/deployed`;
      fs.mkdirSync(d, { recursive: true });
      writeJson(`${d}/${i}.json`, { inst: i, lease: lease.id, at: manifest.at, sha256: build.sha256, version: build.version, dist: build.dist });
    }
  }
  fs.mkdirSync(run, { recursive: true });
  const prev = readJson(`${run}/deploy-manifest.json`);
  writeJson(`${run}/deploy-manifest.json`, { ...manifest, previous: prev && prev !== "bad" ? prev.at : undefined });
  return { ok: true, lease: lease.id, profile, build: manifest.build, insts: manifest.insts, manifest: `${run}/deploy-manifest.json`, restore: "Melange.ini, local.cfg and the plugin sets go back when the lease ends (release, deadline or kill)" };
}

function expectedVersionFromDist(dist) {
  // dist-<out> sits next to the worktree's CMakeLists.txt
  const wt = dist.replace(/\/[^/]+$/, "");
  return expectedVersion(wt);
}
