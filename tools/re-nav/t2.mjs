import { Live, sleep } from "./live.mjs";
const g = await Live.connect(process.argv[2]);
console.log(JSON.stringify(await g.turn()));
for (const w of await g.worms()) console.log(w.slot, w.hp, w.x.toFixed(1), w.y.toFixed(1), w.z.toFixed(1));
const ls = g.log(g.mark() - 200000).split(/\r?\n/).filter((l) => /placeWorm|level\.test|nav: s /.test(l)).slice(-15);
console.log(ls.join("\n"));
g.close();
