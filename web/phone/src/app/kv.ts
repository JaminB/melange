// One value in the app's IndexedDB, shared by the app and the service worker. CryptoKeys are stored as they are.
export interface Value<T> {
  load(): Promise<T | undefined>;
  save(value: T | undefined): Promise<void>;
}

export function memoryValue<T>(initial?: T): Value<T> & { value: T | undefined } {
  const v = {
    value: initial,
    load: async () => v.value,
    save: async (x: T | undefined) => { v.value = x; },
  };
  return v;
}

export function idbValue<T>(key: string, name = "melange-phone"): Value<T> {
  const db = () => new Promise<IDBDatabase>((ok, no) => {
    const r = indexedDB.open(name, 1);
    r.onupgradeneeded = () => r.result.createObjectStore("kv");
    r.onsuccess = () => ok(r.result);
    r.onerror = () => no(r.error);
  });
  async function run<R>(mode: IDBTransactionMode, op: (s: IDBObjectStore) => IDBRequest<R>): Promise<R> {
    const d = await db();
    try {
      return await new Promise<R>((ok, no) => {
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
    load: async () => (await run("readonly", (s) => s.get(key))) as T | undefined,
    save: async (v) => { await run<unknown>("readwrite", (s) => (v === undefined ? s.delete(key) : s.put(v, key)) as IDBRequest<unknown>); },
  };
}
