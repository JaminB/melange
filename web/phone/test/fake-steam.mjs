// Steam as two fake games see it (protocol section 11): who is whose friend, the P2P messages between friends and the
// lobbies, behind the local Oasis methods lobby.* and friends.* and the channel friends.msg.
export function createSteam() {
  const players = new Map();   // id -> { name, publish, open: () => bool, inMatch }
  const lobbies = new Map();   // id -> { host, max, members: Map(id -> ready), started }
  const pairs = new Set();
  let next = 0;
  const pair = (a, b) => [a, b].sort().join(" ");
  const lobbyOf = (id) => [...lobbies].find(([, l]) => l.members.has(id));
  const ops = new Map();       // id -> the player's last lobby operation
  const ok = { ok: true, code: "ok" };
  const no = (code) => ({ ok: false, code });

  const status = (me) => {
    const found = lobbyOf(me), op = ops.get(me) ?? null;
    if (!found) return { state: "menu", lobbyId: null, isHost: false, members: [], op };
    const [lobbyId, l] = found;
    const isHost = l.host === me;
    return {
      state: l.started ? "ingame" : isHost ? "hosting" : "joined", lobbyId, isHost, op,
      members: [...l.members].map(([id, ready]) => ({ id, name: players.get(id).name, ready, self: id === me, host: id === l.host })),
    };
  };
  const done = (me, name, error = null) => {
    ops.set(me, { name, seq: (ops.get(me)?.seq ?? 0) + 1, pending: false, error });
    return status(me);
  };

  const methods = {
    "friends.list": (me) => ({
      friends: [...players].filter(([id]) => pairs.has(pair(me, id)))
        .map(([id, p]) => ({ id, name: p.name, online: true, inGame: p.open() })),
    }),
    "friends.send": (me, { id, data }) => {
      const to = players.get(id);
      if (!to || !pairs.has(pair(me, id)) || typeof data !== "string" || Buffer.byteLength(data) > 1000) return no("not_friends");
      if (to.open()) setTimeout(() => to.publish("friends.msg", { from: me, data }), 20);
      return ok;
    },
    "lobby.status": status,
    "lobby.host": (me, { maxPlayers }) => {
      lobbies.set(`1099511627776000${++next}`, { host: me, max: maxPlayers, members: new Map([[me, false]]), started: false });
      return done(me, "host");
    },
    "lobby.join": (me, { lobbyId }) => {
      const l = lobbies.get(lobbyId);
      if (!l || l.members.size >= l.max) return done(me, "join", "join_failed");
      l.members.set(me, false);
      return done(me, "join");
    },
    "lobby.leave": (me) => {
      const found = lobbyOf(me);
      if (found && found[1].host === me) lobbies.delete(found[0]);
      else found?.[1].members.delete(me);
      return done(me, "leave");
    },
    "lobby.ready": (me, { ready }) => {
      const l = lobbyOf(me)?.[1];
      l?.members.set(me, ready);
      if (l && l.host === me && ready) l.started = true;
      return done(me, "ready");
    },
    "lobby.start": (me) => {
      const l = lobbyOf(me)?.[1];
      if (l) l.started = true;
      return done(me, "start");
    },
  };

  return {
    lobbies,
    add: (id, player) => players.set(id, player),
    befriend: (a, b) => pairs.add(pair(a, b)),
    has: (method) => Object.hasOwn(methods, method),
    call: (me, method, params) => methods[method](me, params),
    /** The match is over: everybody is back at the menu. */
    reset: () => lobbies.clear(),
  };
}
