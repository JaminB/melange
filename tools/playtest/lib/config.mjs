// Machine config for the playtest harness. Overridable with %PT_CONFIG% (a JSON file, shallow-merged per key;
// "instances" and "pools" are merged one level deeper). Paths use forward slashes.
import fs from "node:fs";

const defaults = {
  testenv: "C:/Users/Jamin/Desktop/WUMFix/testenv",
  state: "C:/Users/Jamin/Desktop/WUMFix/testenv/.va", // leases, baselines, runs
  steamSave: "C:/Program Files (x86)/Steam/userdata/81963364/70600/remote/SaveGame.xom",
  steamInstallDir: "C:/Program Files (x86)/Steam/steamapps/common", // the user's own game lives here
  documents: "C:/Users/Jamin/Documents/Melange",
  maxGames: 4, // concurrent game processes
  defaultMaxMinutes: 20,
  capMaxMinutes: 45,
  staleGraceSec: 60, // a lease is stale this long after its deadline
  exitGraceSec: 60, // watchdog ends a lease this long after the last game exited
  checkForeign: true, // refuse an instance with a foreign WormsMayhem running
  checkPorts: true, // refuse a pool/Oasis port that is already bound
  instances: {
    A: { name: "HostA", pool: "P1", oasis: 8811, pos: [1920, 0] },
    B: { name: "JoinB", pool: "P1", oasis: 8812, pos: [2580, 0] },
    C: { name: "HostC", pool: "P2", oasis: 8813, pos: [1920, 540] },
    D: { name: "JoinD", pool: "P2", oasis: 8814, pos: [2580, 540] },
    W: { name: "SoloW", pool: "P3", oasis: 8815, pos: [3240, 0] },
    X: { name: "SoloX", pool: "P3", oasis: 8816, pos: [3240, 540], provisioned: false },
  },
  pools: { P1: 47700, P2: 47800, P3: 47900 }, // each pool owns BasePort..BasePort+7
  poolSize: 8,
};

export function loadConfig(env = process.env) {
  let cfg = structuredClone(defaults);
  if (env.PT_CONFIG) {
    const o = JSON.parse(fs.readFileSync(env.PT_CONFIG, "utf8"));
    for (const [k, v] of Object.entries(o)) {
      if ((k === "instances" || k === "pools") && v && typeof v === "object") {
        cfg[k] = k === "pools" ? { ...cfg[k], ...v } : v; // instances: replaced wholesale by the override
      } else cfg[k] = v;
    }
  }
  for (const k of ["testenv", "state", "steamSave", "steamInstallDir", "documents"]) cfg[k] = String(cfg[k]).split(String.fromCharCode(92)).join("/").replace(/\/+$/, "");
  return cfg;
}

export const instDir = (cfg, inst) => `${cfg.testenv}/${inst}`;
export default loadConfig();
