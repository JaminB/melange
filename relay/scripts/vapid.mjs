// Makes a VAPID key pair for "your turn" notifications (docs/phone-deploy.md).
//   node scripts/vapid.mjs          prints both keys, to give to `wrangler secret put`
//   node scripts/vapid.mjs --dev    writes them to .dev.vars for `wrangler dev` (ignored by git), if there is none yet
import { existsSync, writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";

export async function newKeys() {
  const { publicKey, privateKey } = await crypto.subtle.generateKey({ name: "ECDSA", namedCurve: "P-256" }, true, ["sign", "verify"]);
  return {
    publicKey: Buffer.from(await crypto.subtle.exportKey("raw", publicKey)).toString("base64url"),
    privateKey: (await crypto.subtle.exportKey("jwk", privateKey)).d,
  };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const k = await newKeys();
  const lines = `VAPID_PUBLIC_KEY=${k.publicKey}\nVAPID_PRIVATE_KEY=${k.privateKey}\n`;
  const file = fileURLToPath(new URL("../.dev.vars", import.meta.url));
  if (!process.argv.includes("--dev")) process.stdout.write(lines);
  else if (existsSync(file)) console.log(`${file} is already there; nothing changed.`);
  else {
    writeFileSync(file, lines);
    console.log(`Wrote ${file}.`);
  }
}
