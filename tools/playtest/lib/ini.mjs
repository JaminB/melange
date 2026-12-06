// Comment-preserving Melange.ini editing. Keeps every line it does not touch, the file's line endings and any trailing
// "; comment" of a key it changes. Output is written as UTF-8 without a BOM. Section and key names match case-insensitively.
import fs from "node:fs";

const SEC = /^\s*\[([^\]]+)\]\s*(?:[;#].*)?$/;

export function readIni(file) {
  if (!fs.existsSync(file)) return "";
  let t = fs.readFileSync(file, "utf8");
  if (t.charCodeAt(0) === 0xfeff) t = t.slice(1);
  return t;
}

/** Apply [[section, key, value], ...] to ini text; returns the new text. */
export function applyIni(text, edits) {
  const eol = text.includes("\r\n") ? "\r\n" : text.includes("\n") ? "\n" : "\r\n";
  const lines = text === "" ? [] : text.split(/\r?\n/);
  if (lines.length && lines[lines.length - 1] === "") lines.pop();
  for (const [section, key, value] of edits) {
    const sl = String(section).toLowerCase(), kl = String(key).toLowerCase(), v = String(value);
    let start = -1, end = lines.length;
    for (let i = 0; i < lines.length; i++) {
      const m = SEC.exec(lines[i]);
      if (!m) continue;
      if (start >= 0) { end = i; break; }
      if (m[1].trim().toLowerCase() === sl) start = i;
    }
    if (start < 0) {
      if (lines.length && lines[lines.length - 1].trim() !== "") lines.push("");
      lines.push(`[${section}]`, `${key}=${v}`);
      continue;
    }
    let done = false;
    for (let i = start + 1; i < end; i++) {
      const m = /^(\s*)([^=;#\s][^=]*?)\s*=(.*)$/.exec(lines[i]);
      if (!m || m[2].toLowerCase() !== kl) continue;
      const cm = /(\s+[;#].*)$/.exec(m[3]);
      lines[i] = `${m[1]}${m[2]}=${v}${cm ? cm[1] : ""}`;
      done = true;
      break;
    }
    if (!done) {
      let at = end;
      while (at > start + 1 && lines[at - 1].trim() === "") at--;
      lines.splice(at, 0, `${key}=${v}`);
    }
  }
  return lines.join(eol) + eol;
}

/** Read one value (first match), or undefined. */
export function getIni(text, section, key) {
  let inSec = false;
  for (const l of text.split(/\r?\n/)) {
    const m = SEC.exec(l);
    if (m) { inSec = m[1].trim().toLowerCase() === String(section).toLowerCase(); continue; }
    if (!inSec) continue;
    const k = /^\s*([^=;#\s][^=]*?)\s*=(.*)$/.exec(l);
    if (k && k[1].toLowerCase() === String(key).toLowerCase()) return k[2].replace(/\s+[;#].*$/, "").trim();
  }
  return undefined;
}

export function writeIni(file, edits) {
  const next = applyIni(readIni(file), edits);
  fs.writeFileSync(file, Buffer.from(next, "utf8"));
  return next;
}
