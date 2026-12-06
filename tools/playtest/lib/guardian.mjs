// The save / replays / logs guardian (validation.md 4.7): belt and braces over SaveSandbox and TestIso.
//  - the real SaveGame.xom: sha256 backup `<state>/save-guard/SaveGame.<sha8>.xom` + `save-guard.json`; a changed save with no
//    user game running is a harness bug (bytes and mtime are put back by the lease end); with the user's game running it is
//    only reported, never restored;
//  - Documents\Melange\replays and \logs: name+size listings taken at lease time and after the games exit. A difference
//    fails the run and is reported; the harness never deletes or restores the user's files.
import fs from "node:fs";
import crypto from "node:crypto";

export const sha256 = (p) => crypto.createHash("sha256").update(fs.readFileSync(p)).digest("hex");
export const saveGuardDir = (cfg) => `${cfg.state}/save-guard`;

/** Back the real save up once per distinct content. Returns {path, backup, sha256, size, mtimeMs} or null (no save). */
export function ensureSaveBackup(cfg, { freshSession = true } = {}) {
  if (!cfg.steamSave || !fs.existsSync(cfg.steamSave)) return null;
  const dir = saveGuardDir(cfg);
  fs.mkdirSync(dir, { recursive: true });
  const sha = sha256(cfg.steamSave);
  const st = fs.statSync(cfg.steamSave);
  const backup = `${dir}/SaveGame.${sha.slice(0, 8)}.xom`;
  if (!fs.existsSync(backup)) fs.copyFileSync(cfg.steamSave, backup);
  const rec = { path: cfg.steamSave, backup, sha256: sha, size: st.size, mtimeMs: st.mtimeMs, at: new Date().toISOString() };
  const json = `${cfg.state}/save-guard.json`;
  if (freshSession || !fs.existsSync(json)) fs.writeFileSync(json, JSON.stringify(rec, null, 1));
  return rec;
}

/** Put the real save back (bytes + mtime) from a backup record. */
export function restoreSave(rec) {
  fs.copyFileSync(rec.backup, rec.path);
  if (rec.mtimeMs) { const t = rec.mtimeMs / 1000; fs.utimesSync(rec.path, t, t); } // seconds as a double keep the sub-millisecond part a Date would drop
}

/** {replays: {name: size}, logs: {name: size|"dir"}} of the user's Documents\Melange (absent folder = empty). */
export function listDocs(cfg) {
  const out = {};
  for (const sub of ["replays", "logs"]) {
    const dir = `${cfg.documents}/${sub}`;
    const m = {};
    try {
      for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
        if (e.isDirectory()) m[e.name] = "dir";
        else { try { m[e.name] = fs.statSync(`${dir}/${e.name}`).size; } catch { /* vanished */ } }
      }
    } catch { /* no such folder */ }
    out[sub] = m;
  }
  return out;
}

/** What differs between two listings: {added, removed, changed} per folder, empty object when equal. */
export function diffDocs(before, after) {
  const d = {};
  for (const sub of ["replays", "logs"]) {
    const a = before?.[sub] || {}, b = after?.[sub] || {};
    const added = Object.keys(b).filter((n) => !(n in a));
    const removed = Object.keys(a).filter((n) => !(n in b));
    const changed = Object.keys(b).filter((n) => n in a && a[n] !== b[n]);
    if (added.length || removed.length || changed.length) d[sub] = { added: added.slice(0, 40), removed: removed.slice(0, 40), changed: changed.slice(0, 40), counts: { added: added.length, removed: removed.length, changed: changed.length } };
  }
  return d;
}
