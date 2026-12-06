// pt doctor: instance census, baselines and normalisation.
//   doctor                 read-only census of every instance
//   doctor --baseline      also copy Melange.ini, local.cfg, Mods/thumper-state.json and the asi sha into <state>/baseline/<inst>/ (never overwrites)
//   doctor --normalise     the only write: D gets its configured Name and pool BasePort, Record=0 wherever TestIso is not active; X is never touched
import fs from "node:fs";
import crypto from "node:crypto";
import realSys from "./sys.mjs";
import { instDir } from "./config.mjs";
import { listLeases } from "./lease.mjs";

const MARKERS = ["TestIso", "SaveSandbox", "level.test.selectWeapon", "input.drive", "wum.audio.voice", "wum.media", "wum.peer", "SweepIncompatible"];
const sha256 = (buf) => crypto.createHash("sha256").update(buf).digest("hex");

/** Parse an ini into {section: {key: value}} (values stripped of ; comments). Duplicate sections merge, the last key wins. */
export function parseIni(text) {
  const out = {};
  let sec = null;
  for (const raw of text.split(/\r?\n/)) {
    const line = raw.trim();
    const m = /^\[([^\]]+)\]$/.exec(line);
    if (m) { sec = m[1]; out[sec] ??= {}; continue; }
    if (!sec || !line || line[0] === ";" || line[0] === "#") continue;
    const eq = line.indexOf("=");
    if (eq < 0) continue;
    out[sec][line.slice(0, eq).trim()] = line.slice(eq + 1).replace(/\s;.*$/, "").trim();
  }
  return out;
}

/** Set key=value inside [section] keeping every other byte (the line's trailing comment too). Returns the new text, or null if the key was absent. */
export function setIniKey(text, section, key, value) {
  const lines = text.split(/(?<=\n)/);
  let sec = null;
  for (let i = 0; i < lines.length; i++) {
    const t = lines[i].trim();
    const m = /^\[([^\]]+)\]$/.exec(t);
    if (m) { sec = m[1]; continue; }
    if (sec !== section) continue;
    const mm = /^(\s*)([^=;\s][^=]*?)(\s*=\s*)([^;\r\n]*?)(\s*)((?:;[^\r\n]*)?)(\r?\n?)$/.exec(lines[i]);
    if (mm && mm[2] === key) {
      if (mm[4] === String(value)) return text;
      lines[i] = `${mm[1]}${mm[2]}${mm[3]}${value}${mm[5] || (mm[6] ? " " : "")}${mm[6]}${mm[7]}`;
      return lines.join("");
    }
  }
  return null;
}

export function asiInfo(file) {
  if (!fs.existsSync(file)) return null;
  const buf = fs.readFileSync(file);
  const b = buf.toString("latin1");
  let version = null;
  const cmp = (a, c) => { for (let i = 0; i < 3; i++) if (a[i] !== c[i]) return a[i] - c[i]; return 0; };
  for (const m of b.matchAll(/\b(0\.\d{1,2}\.\d{1,2})\b/g)) {
    const v = m[1].split(".").map(Number);
    if (!version || cmp(v, version) > 0) version = v;
  }
  return { version: version?.join(".") ?? null, markers: MARKERS.filter((s) => b.includes(s)), sha256: sha256(buf), bytes: buf.length, mtime: fs.statSync(file).mtime.toISOString() };
}

const rd = (p) => { try { return fs.readFileSync(p, "utf8"); } catch { return null; } };
const rn = (v) => (v === undefined ? null : v);
const num = (v) => (v === undefined || v === "" || Number.isNaN(Number(v)) ? rn(v) : Number(v));

export function census(cfg, sys = realSys) {
  const games = sys.listGames();
  const rows = {};
  for (const inst of Object.keys(cfg.instances)) {
    const dir = instDir(cfg, inst);
    const row = { inst, dir, exists: fs.existsSync(dir) };
    const asi = asiInfo(`${dir}/melange.asi`);
    const iniText = rd(`${dir}/Melange.ini`);
    const ini = iniText == null ? null : parseIni(iniText);
    row.melange = asi ? { version: asi.version, markers: asi.markers, mtime: asi.mtime, sha256: asi.sha256 } : null;
    row.hasWumfixAsi = fs.existsSync(`${dir}/WUMFix.asi`);
    row.wumfixAsiDisabled = fs.existsSync(`${dir}/WUMFix.asi.disabled`);
    row.ini = ini ? true : false;
    if (ini) {
      row.localnet = { enabled: num(ini.LocalNet?.Enabled), name: rn(ini.LocalNet?.Name), basePort: num(ini.LocalNet?.BasePort) };
      row.wormsign = { record: num(ini.Wormsign?.Record), keepMatches: num(ini.Wormsign?.KeepMatches), maxMB: num(ini.Wormsign?.MaxMB) };
      row.loggingDir = rn(ini.Logging?.Dir) ?? "";
      row.oasis = { port: num(ini.Oasis?.Port), portRange: num(ini.Oasis?.PortRange) };
      row.mirageTest = rn(ini.MirageTest?.Enabled) ?? null;
      row.docShot = rn(ini.DocShot?.Enabled) ?? null;
      row.sweepIncompatible = { update: rn(ini.Update?.SweepIncompatible), store: rn(ini.Store?.SweepIncompatible), thumper: rn(ini.Thumper?.SweepIncompatible) };
    }
    const st = rd(`${dir}/Mods/thumper-state.json`);
    let enabled = null;
    try { enabled = st ? Object.entries(JSON.parse(st.replace(/^﻿/, "")).enabled || {}).filter(([, v]) => v).map(([k]) => k).sort() : null; } catch { enabled = "unreadable"; }
    row.pluginsEnabled = enabled;
    const prefix = `${dir.toLowerCase()}/`;
    row.runningGames = games.filter((g) => g.path.startsWith(prefix)).map((g) => ({ pid: g.pid, path: g.path }));
    rows[inst] = row;
  }
  const foreign = games.filter((g) => !Object.keys(cfg.instances).some((i) => g.path.startsWith(`${instDir(cfg, i).toLowerCase()}/`)));
  return { instances: rows, foreignGames: foreign.map((g) => ({ pid: g.pid, path: g.path })) };
}

/** Copy the files a restore would need, once. A file already in baseline/<inst>/ is never replaced. */
export function baseline(cfg) {
  const result = {};
  for (const inst of Object.keys(cfg.instances)) {
    const dir = instDir(cfg, inst);
    const dest = `${cfg.state}/baseline/${inst}`;
    const r = { copied: [], kept: [], missing: [] };
    fs.mkdirSync(dest, { recursive: true });
    for (const [src, name] of [[`${dir}/Melange.ini`, "Melange.ini"], [`${dir}/local.cfg`, "local.cfg"], [`${dir}/Mods/thumper-state.json`, "thumper-state.json"]]) {
      if (fs.existsSync(`${dest}/${name}`)) { r.kept.push(name); continue; }
      if (!fs.existsSync(src)) { r.missing.push(name); continue; }
      fs.copyFileSync(src, `${dest}/${name}`);
      r.copied.push(name);
    }
    const asiOut = `${dest}/asi.json`;
    const asi = asiInfo(`${dir}/melange.asi`) ?? asiInfo(`${dir}/WUMFix.asi`);
    if (fs.existsSync(asiOut)) r.kept.push("asi.json");
    else if (asi) { fs.writeFileSync(asiOut, JSON.stringify({ file: fs.existsSync(`${dir}/melange.asi`) ? "melange.asi" : "WUMFix.asi", ...asi }, null, 1)); r.copied.push("asi.json"); }
    else r.missing.push("asi.json");
    result[inst] = r;
  }
  return result;
}

/** The only write. D: Name and BasePort from the config. Record=0 wherever the asi lacks TestIso. Never X. */
export function normalise(cfg, sys = realSys) {
  const changes = [];
  const skipped = [];
  const leased = new Set(listLeases(cfg, sys).flatMap((l) => l.insts || (l.inst ? [l.inst] : [])));
  const games = sys.listGames();
  for (const inst of Object.keys(cfg.instances)) {
    if (inst === "X" || cfg.instances[inst].provisioned === false) { skipped.push({ inst, reason: "never touched" }); continue; }
    const dir = instDir(cfg, inst);
    const file = `${dir}/Melange.ini`;
    let text = rd(file);
    if (text == null) { skipped.push({ inst, reason: "no Melange.ini" }); continue; }
    if (leased.has(inst) || games.some((g) => g.path.startsWith(`${dir.toLowerCase()}/`))) { skipped.push({ inst, reason: "leased or a game is running" }); continue; }
    const asi = asiInfo(`${dir}/melange.asi`);
    const want = [];
    if (inst === "D") {
      want.push(["LocalNet", "Name", cfg.instances.D.name], ["LocalNet", "BasePort", cfg.pools[cfg.instances.D.pool]]);
    }
    if (!asi?.markers.includes("TestIso")) want.push(["Wormsign", "Record", 0]);
    const before = text;
    for (const [s, k, v] of want) {
      const cur = parseIni(text)[s]?.[k];
      if (cur === String(v)) continue;
      const t = setIniKey(text, s, k, v);
      if (t == null) { skipped.push({ inst, reason: `no [${s}] ${k} key to set` }); continue; }
      changes.push({ inst, section: s, key: k, from: cur ?? null, to: v });
      text = t;
    }
    if (text !== before) fs.writeFileSync(file, text);
  }
  return { changes, skipped };
}
