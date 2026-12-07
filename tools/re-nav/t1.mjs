import { Live, sleep } from "./live.mjs";
const g = await Live.connect(process.argv[2]);
const t0 = Date.now();
console.log(JSON.stringify(await g.turn()), Date.now() - t0, "ms");
console.log(JSON.stringify((await g.rays([[25, 300, 210, 25, -50, 210]]))[0]), Date.now() - t0);
g.close();
