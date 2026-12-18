// What survives a restart: this phone's key and the PC it is paired with. IndexedDB holds the private key as a
// non-extractable CryptoKey, so no key material is ever readable.
import type { KeyPair } from "../proto/crypto";
import type { PairingLink } from "../proto/link";

export interface Saved {
  identity?: KeyPair;
  paired?: Omit<PairingLink, "s">;
  /** A scanned code the PC has not confirmed yet. The paired PC is kept until this one works. */
  pending?: PairingLink;
  /** When `pending` was scanned (ms since 1970). */
  pendingAt?: number;
  /** A visit: this phone is at the PC's door, and has not heard yet that it was let in (protocol section 15). */
  waiting?: boolean;
}

export interface Store {
  load(): Promise<Saved>;
  save(saved: Saved): Promise<void>;
}

export function memoryStore(initial: Saved = {}): Store & { value: Saved } {
  const s = {
    value: initial,
    load: async () => ({ ...s.value }),
    save: async (v: Saved) => { s.value = { ...v }; },
  };
  return s;
}

export function idbStore(name = "melange-phone"): Store {
  const db = () => new Promise<IDBDatabase>((ok, no) => {
    const r = indexedDB.open(name, 1);
    r.onupgradeneeded = () => r.result.createObjectStore("kv");
    r.onsuccess = () => ok(r.result);
    r.onerror = () => no(r.error);
  });
  async function run<T>(mode: IDBTransactionMode, op: (s: IDBObjectStore) => IDBRequest<T>): Promise<T> {
    const d = await db();
    try {
      return await new Promise<T>((ok, no) => {
        const t = d.transaction("kv", mode);
        const r = op(t.objectStore("kv"));
        t.oncomplete = () => ok(r.result);
        t.onerror = t.onabort = () => no(t.error);
      });
    } finally {
      d.close();
    }
  }
  return {
    load: async () => ((await run("readonly", (s) => s.get("saved"))) as Saved | undefined) ?? {},
    save: async (v) => { await run("readwrite", (s) => s.put(v, "saved")); },
  };
}
