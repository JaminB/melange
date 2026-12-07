import { Game } from "./lib.mjs";
const [L, I, what, ...rest] = process.argv.slice(2);
const g = new Game(L, I);
const r = await ({
  worms: () => g.worms(), turn: () => g.turn(),
  pause: () => g.simLua("SendMessage('GameLogic.TurnTime.Pause')"),
  sim: () => g.simLua(rest.join(" ")),
  lua: () => g.lua(rest.join(" ")),
  rpc: () => g.rpc(rest[0], JSON.parse(rest[1] || "{}")),
})[what]();
console.log(JSON.stringify(r));
