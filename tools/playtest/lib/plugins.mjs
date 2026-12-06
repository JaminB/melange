// Plugin sets for a test instance, with the semantics of the erg-mcp `test_plugins` tool: back up Mods\thumper-state.json and
// every Mods\<id> folder that gets replaced (once, at the first set-up), install from a worktree's plugins/<id>/mod, `only`
// turns every other plugin off, restore puts it all back. Pure file work: the caller makes sure the game is closed.
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";

const ID = /^[a-z0-9][a-z0-9._-]{0,63}$/;
const isDir = (p) => { try { return fs.statSync(p).isDirectory(); } catch { return false; } };
const readState = (f) => (fs.existsSync(f) ? JSON.parse(fs.readFileSync(f, "utf8")) : { version: 1, enabled: {} });

/** sha256 over relative paths and file hashes (sorted); the identity of a plugin folder's content. */
export function hashDir(dir) {
  const h = crypto.createHash("sha256");
  const walk = (d, rel) => {
    for (const n of fs.readdirSync(d).sort()) {
      const p = `${d}/${n}`, r = rel ? `${rel}/${n}` : n;
      if (isDir(p)) walk(p, r);
      else h.update(r + "\0").update(crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex") + "\n");
    }
  };
  walk(dir, "");
  return h.digest("hex");
}

export function spiceOf(dir) {
  const f = `${dir}/spice.json`;
  if (!fs.existsSync(f)) throw new Error(`${dir} has no spice.json`);
  return JSON.parse(fs.readFileSync(f, "utf8"));
}

/** `id=path` where path is a plugin mod folder (has spice.json) or a worktree holding plugins/<id>/mod. */
export function resolveSource(id, p) {
  const q = String(p).split(String.fromCharCode(92)).join("/").replace(/\/+$/, "");
  for (const c of [q, `${q}/plugins/${id}/mod`, `${q}/mod`]) if (fs.existsSync(`${c}/spice.json`)) return c;
  throw new Error(`plugin '${id}': no spice.json in ${q} or ${q}/plugins/${id}/mod`);
}

export function listMods(mods) {
  if (!isDir(mods)) return [];
  return fs.readdirSync(mods).filter((n) => !n.startsWith(".") && fs.existsSync(`${mods}/${n}/spice.json`) && isDir(`${mods}/${n}`)).sort();
}

/**
 * The plugin set an instance will have after the change: {enabled: {id: contentHash}, off: [...]}. Pure, no writes.
 * install: [{id, from}], only: [id] | null, always: [id] (turned on when their folder exists).
 */
export function plan(mods, { install = [], only = null, always = [] }) {
  const stateFile = `${mods}/thumper-state.json`;
  const st = readState(stateFile);
  const have = new Set(listMods(mods));
  const src = new Map(install.map((x) => [x.id, x.from]));
  for (const id of [...(only ?? []), ...src.keys()]) if (!ID.test(id)) throw new Error(`'${id}' is not a plugin id`);
  for (const [id, from] of src) { const sp = spiceOf(from); if (sp.id !== id) throw new Error(`install: ${from} is plugin '${sp.id}', not '${id}'`); }
  let on;
  if (only) {
    on = new Set([...only, ...src.keys(), ...always.filter((a) => have.has(a) || src.has(a))]);
    const missing = [...on].filter((id) => !have.has(id) && !src.has(id));
    if (missing.length) throw new Error(`only: no plugin ${missing.join(", ")} in ${mods} (install it with --mods id=path)`);
  } else {
    on = new Set([...Object.entries(st.enabled ?? {}).filter(([id, v]) => v === true && have.has(id)).map(([id]) => id), ...src.keys()]);
    for (const a of always) if (have.has(a) || src.has(a)) on.add(a);
  }
  const enabled = {};
  for (const id of [...on].sort()) enabled[id] = hashDir(src.has(id) ? src.get(id) : `${mods}/${id}`);
  return { enabled, off: [...new Set([...have, ...src.keys()])].filter((id) => !on.has(id)).sort() };
}

/** Apply a plan. backupDir keeps thumper-state.json and replaced folders once; returns what was done. */
export function apply(mods, backupDir, { install = [], only = null, always = [] }) {
  const p = plan(mods, { install, only, always }); // validates first: nothing is written when it throws
  const stateFile = `${mods}/thumper-state.json`, manFile = `${backupDir}/manifest.json`;
  const first = !fs.existsSync(manFile);
  const man = first ? { at: new Date().toISOString(), installed: [] } : JSON.parse(fs.readFileSync(manFile, "utf8"));
  if (first) {
    fs.mkdirSync(`${backupDir}/mods`, { recursive: true });
    if (fs.existsSync(stateFile)) fs.copyFileSync(stateFile, `${backupDir}/thumper-state.json`);
    man.hadState = fs.existsSync(stateFile);
    fs.writeFileSync(manFile, JSON.stringify(man, null, 1)); // the manifest first: a crash mid-install is still restorable
  }
  for (const { id, from } of install) {
    const target = `${mods}/${id}`, had = fs.existsSync(target);
    if (!man.installed.some((x) => x.id === id)) {
      if (had) fs.cpSync(target, `${backupDir}/mods/${id}`, { recursive: true, preserveTimestamps: true });
      man.installed.push({ id, from, replaced: had });
      fs.writeFileSync(manFile, JSON.stringify(man, null, 1));
    }
    const tmp = `${target}.pt-new`;
    fs.rmSync(tmp, { recursive: true, force: true });
    fs.cpSync(from, tmp, { recursive: true });
    if (had) fs.rmSync(target, { recursive: true, force: true });
    fs.renameSync(tmp, target);
  }
  const st = readState(stateFile);
  const en = {};
  for (const id of new Set([...Object.keys(st.enabled ?? {}), ...listMods(mods)])) en[id] = id in p.enabled;
  st.enabled = en;
  fs.mkdirSync(mods, { recursive: true });
  fs.writeFileSync(stateFile, JSON.stringify(st));
  return { ...p, installed: install.map((x) => x.id) };
}

/** Put the plugins back. Idempotent: returns {restored:false} when there is no backup. */
export function restore(mods, backupDir) {
  const manFile = `${backupDir}/manifest.json`;
  if (!fs.existsSync(manFile)) return { restored: false };
  const man = JSON.parse(fs.readFileSync(manFile, "utf8"));
  const done = [];
  for (const x of man.installed) {
    const target = `${mods}/${x.id}`;
    fs.rmSync(target, { recursive: true, force: true });
    if (x.replaced) { fs.cpSync(`${backupDir}/mods/${x.id}`, target, { recursive: true, preserveTimestamps: true }); done.push(`${x.id}: earlier folder back`); }
    else done.push(`${x.id}: removed`);
  }
  const stateFile = `${mods}/thumper-state.json`;
  if (fs.existsSync(`${backupDir}/thumper-state.json`)) fs.copyFileSync(`${backupDir}/thumper-state.json`, stateFile);
  else if (man.hadState === false) fs.rmSync(stateFile, { force: true });
  fs.rmSync(backupDir, { recursive: true, force: true });
  return { restored: true, done };
}

export const backupDirOf = (run, inst) => path.posix.join(run, inst, "plugins-backup");
