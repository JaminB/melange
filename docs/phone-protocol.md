# Melange phone protocol, version 1

The contract between the phone app (`web/phone/`), the relay (`relay/`), the PC helper
(`Melange.exe --phone`, `src/launcher/phone/`) and Mentat's remote mode (`melange-plugins`,
`plugins/mentat`). Change this file first, then the code.

## The rule that outranks the others

A player needs no technical knowledge. They press "Connect phone" on the PC and scan one code.
No accounts, addresses, ports, settings files, API keys or firewall steps. Everything below that
could fail recovers on its own, and anything the player must do is said in plain words.

- The app and relay addresses are built into the app and the helper.
- The helper turns on whatever it needs (the game's Oasis server) without asking the player to.
- After the first pairing, the helper and phone find each other again with no action.
- Both ends reconnect with backoff (1 s doubling to 30 s, at once when the app returns to the
  foreground) and then resynchronise in full. No message is assumed delivered without an `ack`.
- Versions are negotiated. A mismatch says which side to update.

## 1. Relay

`wss://<relay>/r/<room>`, `room` = 16 random bytes, base64url. All base64 here is base64url, unpadded.
One Durable Object per room. One host and one active phone.

Text frames are relay control, JSON:

| From | Message | Meaning |
| --- | --- | --- |
| host | `{"t":"join","v":1,"role":"host","token":H,"joinHash":b64(SHA-256(J))}` | First join claims the room by storing SHA-256(H). `joinHash` may be replaced later by the host (revokes). |
| phone | `{"t":"join","v":1,"role":"phone","token":J}` | |
| relay | `{"t":"joined","peer":bool,"push":K}` | `push` only to a phone, and only when the relay can send notifications (below). |
| phone | `{"t":"push","sub":{"endpoint":url}}` or `{"t":"push","sub":null}` | Where to notify this phone, or nowhere. |
| phone | `{"t":"visible","on":bool}` | Whether the app is on the screen. |
| host | `{"t":"notify"}` | The player's turn has begun. |
| relay | `{"t":"peer","online":bool}` | |
| relay | `{"t":"error","code":"bad_token"\|"version"\|"no_room"\|"too_big"\|"rate"\|"replaced"}` | Then closes. |

`H` and `J` are 32 and 16 random bytes. Tokens are never in the URL. Binary frames are forwarded
unchanged to the other side, never stored. Keepalive: text `ping` / `pong`, answered without waking the object.

Limits (`relay/src/room.mjs`). Breaking one closes the socket with the error shown:

| Limit | Value | Error |
| --- | --- | --- |
| Binary frame | 65536 bytes | `too_big` |
| Text frame | 4096 characters | `too_big` |
| Messages per socket | burst of 120, refilled at 30 a second | `rate` |
| Sockets in a room that have not joined | 8 | `rate` (the new one) |
| Time to join | 10 s | `bad_token` |

Replacement and revocation:

- A newer joined socket of the same role replaces the older, which gets `replaced` and is closed. The other
  side is not told that its partner left; it gets `{"t":"peer","online":true}` for the newcomer.
- A host join with the right `H` and a different `joinHash` revokes the old pairing: joined phones get
  `bad_token` and are closed. A host join with a wrong `H` gets `bad_token` and changes nothing.
- A phone join before any host has claimed the room gets `no_room`.
- What each end does: the helper waits at least 30 s before it retries after `replaced`, `rate`, `version`
  or `bad_token`. The app stops after `replaced` (it offers "Use it here") and after `version` (it offers an
  update), and keeps retrying after the others.

**The paired phone's own `J`.** The `J` of a pairing link lets a phone in only until the link is used: a QR code is on a
screen, and a link may have been pasted into a chat or a mail. Once a phone has paired, the helper joins with the hash of
that phone's own token instead, `J' = HKDF-SHA256(ss, salt "melange-join-salt", info "melange-join-v1", 16 bytes)`, `ss`
the static ECDH of section 3, which only the PC and that phone can compute. Anyone else who has the link is refused
(`bad_token`) from then on: it can no longer knock the phone off the relay or see when it is there.

- The helper joins again with `J'` once the newly paired phone has sent its first message (the app has stored the PC by
  then) or has left the room, and at its start when it holds a phone paired by an older helper. A code for a different
  phone has a new random `J` as before; the phone's `J'` is given back when that code goes unused.
- The app joins with the link's `J` until the PC has confirmed the code; refused (`bad_token`), the code has been used
  or replaced, and the app says it has run out (and goes back to the PC it was paired with, if any). Paired, and refused
  with any token but `J'`, it stores `J'` and joins again at once; refused `J'`, it says so and keeps trying.

### "Your turn" notifications

The relay sends them, by Web Push (RFC 8030) with VAPID (RFC 8292), because it is there when the phone is asleep.

- **Keys** are deploy secrets of the relay, `VAPID_PUBLIC_KEY` (65-byte point) and `VAPID_PRIVATE_KEY` (32 bytes), both
  base64url; `VAPID_SUBJECT` (an `https:` or `mailto:` address push services may use) is an ordinary variable. They are
  never committed. Without them no `push` is in `joined` and the app never mentions notifications.
- The app subscribes with `push` of `joined` as its application server key and sends `push` and `visible` after each
  `joined`, and again when either changes. The relay keeps the last subscription of the room; a new `joinHash` drops it,
  and so does a push service answering 404 or 410. Of the subscription only the endpoint is kept: the push has **no
  body**, so the encryption keys are not needed, and nothing about the match reaches a push service.
- The relay posts only to the browsers' push services (`fcm.googleapis.com`, `updates.push.services.mozilla.com`,
  `*.push.apple.com`, `*.notify.windows.com`, over https), with `TTL: 90`, `Urgency: high`, `Topic: turn`.
- The helper sends `notify` once for each turn of its own, when the phase becomes `ordering`. The relay pushes only if
  no phone is joined and visible, and at most once in 20 s.
- The service worker shows one fixed notification, "It's your turn", which replaces the one before. Tapping it opens the
  app. The app clears it when it comes to the screen.
- The app asks once, in plain words, on its own card, in a match but never while the player is ordering; "Not now" is
  remembered, and after that there is only a small link for someone who changes their mind. A refused browser permission
  is not asked about again. iPhone and iPad offer this only to the app on the Home Screen (iOS 16.4 or later).
- An older relay ignores these frames, and an older app or helper never sends them.

## 2. Pairing

The PC shows a QR code and the same string as a copyable link:

`https://<app>/#p=1&r=<room>&h=<helper static public key>&s=<16-byte one-time secret>&j=<J>`

Keys are P-256, public keys in the 65-byte uncompressed form. The secret expires after 5 minutes and
pairs one device. A new device that presents a used or expired code gets `expired`. The app can scan the
code itself and accepts the pasted link.

`p` says what kind of link it is: 1 the owner's phone, 2 one guest (section 15), 3 the door of a party (section 15), 4 a
lobby (section 11). An app that does not know a kind says that the link comes from a newer Melange, and does nothing with it.

**iPhone and iPad.** The browser and the app on the Home Screen keep separate storage, and the Camera app
opens the browser. So in an iOS browser tab the app never pairs: it explains how to add Melange to the Home
Screen and leaves the code unused. The installed app starts unpaired and scans the same code (or a new one,
when five minutes have passed). Elsewhere the link pairs at once.

## 3. Secure channel

Binary frame, first byte is the type.

`0x01` hello, followed by UTF-8 JSON:

- phone: `{"v":1,"device":b64(static pub),"eph":b64(pub),"nonce":b64(16),"pair":b64(mac)}`.
  `pair` only on first pairing: HMAC-SHA256(s, "melange-pair-v1" || device || eph || nonce), raw bytes.
- helper: `{"v":1,"eph":b64(pub),"nonce":b64(16),"confirm":b64(mac)}`, or `{"v":1,"error":"unpaired"|"expired"|"version"}`.
  `v` in the reply is the helper's own protocol version, also in an error: for `version`, an app that is
  behind it updates itself and otherwise tells the player to update Melange on the PC.

A device that is already paired may send `pair` again (it may never have seen the helper's first answer): it
is accepted on its stored key, whether the secret is spent or not. `unpaired`: an unknown device without
`pair`. `expired`: an unknown device whose `pair` does not match a live secret.

Key derivation:

- `ee` = ECDH(ephemeral, ephemeral), `ss` = ECDH(static, static). Each is the 32-byte X coordinate,
  **big-endian** as WebCrypto returns it. Windows BCrypt returns little-endian and must be reversed.
- HKDF-SHA256(ikm = ee || ss, salt = noncePhone || nonceHelper, info = "melange-phone-v1", 64 bytes)
  = `kP2H` (first 32) || `kH2P` (last 32).
- `confirm` = HMAC-SHA256(kH2P, "confirm" || device || ephPhone || ephHelper).

`0x02` data: `counter` (8 bytes, big-endian) || AES-256-GCM ciphertext and 16-byte tag.
IV = 4 zero bytes || counter. AAD = the single byte `0x02`. Each direction counts from 1; a receiver
drops any frame whose counter is not above the last accepted one. New hellos reset the counters.

`tests/fixtures/phone/vectors.json` holds fixed keys, nonces and expected bytes; C++ and JavaScript
tests both check against it.

## 4. App messages

Each data frame is one JSON object with `type`. Phone commands carry a unique `id`; the helper answers
`{"type":"ack","re":id,"ok":bool,"code":string,"message":string}` (`message` is plain words for the
player). A repeated `id` gets the same ack and no second effect.

`turn` below is the turn key `"<matchSerial>:<turnsStarted>"`.

`msLeft` in `turn` is what is left of the game's turn (the whole turn length until play starts). The worm
needs the end of it to walk and shoot: **the phone takes 25 s off** (half the turn length, when the turn is
shorter than 50 s, as Mentat does) before showing a player who is ordering how long they have, and 5 s more for
the answer's travel: a move played as the shown clock runs out must still reach the game before Mentat stops
waiting. `msLeft` in `puzzle` already has both taken off, so while there is a puzzle for the turn the phone shows
that.

`ack` means the PC has the command. It does not wait for the game where it need not: see `answer` under "Deadline
and delivery" below. An `ack` for an `id` may be followed by a second one that takes it back (`ok` false); the
later one counts.

Phone to helper:

| Type | Fields |
| --- | --- |
| `sync` | `app` (app version). Answered by `status`, `state`, `turn`, `options`, then `puzzle` or `graded`, then `result`, as they apply, and the whole `terrain` when there is one. |
| `order` | `id`, `turn`, `dest` `[x,y,z]` or null, `weapon`, `target` (worm id); with `stops` in `options` also `stops` `[[x,y,z], …]` (at most 3) and `fire` (below); with `hide` in `options` also `hide` `[x,y,z]` (below) |
| `answer` | `id`, `turn`, `uci`, `at` (when the player tapped, in the PC's clock; left out while the phone does not know it) |
| `game` | `id`, `action` `"start"\|"restart"`, `rev` (from the last `game`); `restart` also `"confirm": true` (section 10) |
| `ping` | `t` (the phone's clock, ms). Answered by `pong`. No `id`, no `ack`. |
| `icons` | `want` `[hash,…]`, at most 8: weapon pictures the phone does not have (section 12). No `id`, no `ack`. |
| `warmup` | `id`. A practice puzzle (section 7): no match needed. Answered by `ack`, then `warmup`. |
| `warmup.answer` | `id`, `puzzle` (the id `warmup` gave), `uci`. Answered by `ack`, then `warmup.graded`. |
| `ai.ask`, `ai.stop`, `ai.decide` | the host asks Claude for the rules of the lobby, and decides about a proposal (section 13) |

Helper to phone:

| Type | Fields |
| --- | --- |
| `status` | `game` `"closed"\|"menu"\|"lobby"\|"match"` (the helper sends no `lobby` yet), `controller` bool (this match has a phone team here), `message` (only when the player should do something on the PC; plain words, shown as they are) |
| `game` | `state` `"closed"\|"starting"\|"running"\|"unresponsive"\|"crashed"`, `rev`, `canStart`, `canRestart`, `match`, `online`, `note` (section 10) |
| `state` | `teams` `[{"id","name","colour","active","yours"}]`, `worms` `[{"id","team","name","pos":[x,y,z],"hp","active"}]`, `up`, `water`, `wind` `{"speed","dir"}` (below) |
| `turn` | `turn`, `phase` `"waiting"\|"ordering"\|"acting"\|"done"`, `yours` bool, `msLeft` |
| `options` | `turn`, `worm`, `ready` bool, `weapons`: `[{"id","name","ammo","targets":[wormId],"here":[wormId]}]`, `stops` (both `here` and `stops` may be left out), and from a game that finds shots `finds`, `searched` and per weapon `walk`, `walkLevel`, `none` (all below); from a game that says, `reach` and per weapon `blast` (the map's rings, below), and `hide` true (an attack order may say where to hide after the shot) |
| `puzzle` | `turn`, `puzzle` id, `fen`, `moves` (legal moves, UCI), `msLeft` |
| `graded` | `turn`, `level` 0..6 (0 is "below zero", section 6), and when the player's own answer earned it `best` (the best move of the puzzle, UCI) and `gave` (the points that answer gave up, rounded, 0..100): both or neither, never before the answer (below) |
| `warmup` | `re` (the request's `id`), `puzzle`, `fen`, `moves`: a practice puzzle, with no `turn` and no time limit (section 7) |
| `warmup.graded` | `puzzle`, `level` 0..6, `best`, `gave`: as `graded` |
| `terrain` | `map`, `rev`, `cols`, `rows`, `cell`, `x0`, `z0`, `base`, `step`, `from`, `data` (below) |
| `things` | `items`: `[{"id","kind":"shot"\|"mine"\|"crate","pos":[x,y,z]}]`, every one there is now (below) |
| `boom` | `pos` `[x,y,z]`, `radius`: an explosion, once, as it happens |
| `result` | `turn`, `level` 0..6 (1 when the game did not say), `arrived` bool, `fired` bool, `weapon`, `reason`, and when they apply `move`, `stops`, `crates`, `health`, `gained`, `target`, `closer`, `asked`, `why`, `hid` (below) |
| `ack` | `re`, `ok`, `code`, `message` |
| `weapons` | `list` `[{"id","name","icon"?}]`: every weapon's panel name and picture hash (section 12) |
| `icon` | `hash`, `png`: one picture (section 12) |
| `ai` | what Claude, or another assistant, is doing about the lobby's rules (section 13) |
| `pong` | `t` (as in the `ping`), `pc` (the PC's clock, ms, from an arbitrary start) |

### What can be ordered, and what has a shot from here

`weapons` is **every weapon aimed at an enemy that the team has ammo for**, each with **every living enemy** in
`targets`. A shot need not be possible from where the worm stands: the player may send the worm somewhere first.

- `here` (a subset of `targets`): the enemies this weapon has a confirmed shot at **from where the worm stands now**. An
  order without stops at one of them is played as offered. At another, the shot is still searched when the turn is played.
- `ready` false: the list is there, the shots are still being searched, and `here` is left out. The app may order from it.
  `ready` true: `here` is final. The search may never end (the answer came first): the list stays usable.
- A Mentat or helper that leaves `here` out of a `ready` list offers only confirmed shots: all of `targets` are "here".
- `finds` true: **an attack order finds its shot by itself** (next paragraph). Such a game goes on searching once `ready`
  is true, for what the worm can hit after a walk, and sends the options again every few seconds with what it has so far.
  `walk`: targets with a shot from a place the worm can walk to, and in the same order `walkLevel`: the lowest level (1 to
  6) whose worm may walk that far. `none`: targets this weapon cannot hit, walk or not. A target in none of the three lists
  is not known yet. `searched` true: the search is over, and nothing more comes; the helper reads the options until then. A
  target that is in no list even then stays unknown: `none` is only said when every place was tried. The app says "may not
  reach" for it, and never greys it.
- The app offers the weapons with a shot from here first, then those that walk for it (marked), then the rest. One that can
  hit nobody is grey, says "can't reach" and cannot be chosen, as long as another can hit somebody and no stop is placed.
  The defaults prefer a pair in `here`, then one in `walk` (the last weapon used, else the Bazooka, else the first). The
  words under the target say what will happen. From a game without `finds` they still say that the turn would be skipped.

**The map's rings.** Drawn from what the game says, and only then; an older game or helper leaves both out, and nothing is
drawn.

- `reach`: six numbers, the walk limit of levels 1 to 6 (section 6), in game units. The app draws faint rings round the
  worm for levels 1, 3 and 6, labelled "at best": a walk is measured along the ground and round what is in the way, so a
  straight line is the most it can come to. The helper passes all six or none.
- `blast` (per weapon): the radius of the weapon's one blast, in whole game units, from the game's own numbers. Only for a
  weapon whose shell goes off once (a grenade, a bazooka, dynamite, a homing missile): never for a gun, a blow, bomblets
  or an airstrike, whose harm is not one ring. The app circles the chosen target with it and names the other worms inside
  ("could also catch"), its own team's marked. Distances are from where the worms stand, without walls or ground in between.

**What is fired.** An attack order is one weapon at one target, searched again where the worm ends up, at the answer's
level. Without `finds` (an older Mentat), the turn is skipped when there is no such shot. With it, the first of these that
can be done is done:

1. that weapon at that target, from where the worm stands after its stops;
2. the same after a walk: to a place with a shot, for a blow right up beside the enemy. It costs the level's walk (section 6),
   of which the stops have had their share, and goes no further than it must;
3. another weapon at that target, from here or after a walk (what there is no end of before what runs out);
4. another enemy, the nearest that can be hit, with the ordered weapon if that will do.

Only when none can be done is the turn skipped: `no_shot`, or `target_gone` / `weapon_gone` when that is how it began. No
shot is taken that was not searched, that misses the enemy it is for, or that is known to hurt the worm's own side. The
search and the walks keep back the time the shot needs, so no turn runs out because of them. A move-only order never fires.
Without an order the bazooka is fired at the nearest enemy (else at another), and only where it cannot hurt the worm's
own side, allowing for the level's aiming error; else the turn is skipped (`no_shot`).

### Stops, move-only orders and crates

An order says one of three things. **No order**: the worm stays where it is and shoots at the nearest enemy, if that hurts none of its own. **An attack
order** (`weapon`, `target`): it walks to its stops, if any, and then shoots. **A move-only order** (`"fire": false`): it
walks to its stops, ends its turn with Skip Go, and **never fires**, not even as a fallback. Move only is something the
player chooses; leaving out a weapon does not mean it.

- `options.stops` is how many stops an order may hold (3). Mentat says so and the helper passes it on; it also says that
  `fire` is understood. Without it (an older Mentat or helper) the app sends only `dest`, `weapon` and `target`, as
  before, and offers neither: an older Mentat would answer a move-only order with a shot.
- `stops`: points on the ground, visited in the order given. `dest` is then null (an order with `dest` and no `stops`
  is one stop). Move only needs at least one stop, and its `weapon` and `target` are null. `fire` left out is true.
- A crate tapped on the map is a stop at the crate's own position: Mentat walks into a crate that lies within 30 units
  of a stop.
- The level governs reach: the walk limit of section 6 is for all legs together. The clock governs too: what the shot
  needs is kept back for it, much less for a move only.
- Stops come first. A crate near the way (at most 150 units of extra walk) is picked up as well, but only if reach and
  clock still allow every stop after it. An order without stops walks nowhere.
- Safety: a phone's worm takes no step, jump or drop that would cost health, does not go into the water, and keeps away
  from landmines, whatever its level. A stop that cannot be reached safely is walked towards as far as is safe, and the
  next one is tried from there.
- **What a result says** is only what the player has seen happen. `stops`: one boolean for each stop, in order, true for
  one the worm reached. `crates`: how many crates the worm collected on the way. `health`: hp it gained while walking.
  `gained`: `[{"id","name","count"}]`, what the team's own weapon panel gained while walking. Crate contents are never
  read or sent in advance. `move` is true for a move-only order; then `fired` is false and `weapon` empty. `arrived` is
  true when every stop was reached, and false when no walk was asked for (an older Mentat says true then). A mystery crate
  that acts at once may leave only `crates`.
- **And what was shot.** `target`: the worm the shot was for. `closer` true: the worm walked by itself to get it. When the
  weapon or the target is not the one ordered, `reason` is `fallback_shot`, `asked` is what was ordered
  (`{"weapon","target"}`) and `why` one of `"reach"` (no shot at it), `"own"` (only shots that hurt the worm's own side) and
  `"gone"` (the enemy had died, or the weapon was used up). A `fallback_shot` without `asked` is an older Mentat's.

### Then hide here

An attack order may name one more point, `hide`: where the worm runs to **after its shot**, instead of a retreat of its
own choosing. It is offered only when `options.hide` is true (Mentat says so and the helper passes it on); an older game
or helper never gets one, and an older Mentat would ignore it.

- The walk there follows the rules of every phone walk (no water, no drop that hurts, nowhere near a landmine). It is
  planned as the shot is fired and walked in the game's retreat time: the worm goes **as far as is safe and the clock
  allows**. The level's walk limit applies afresh, but the retreat clock ends it long before that.
- A move only has no shot: its `hide` is left out by the helper and by Mentat. A turn below zero (level 0) never walks and
  never hides.
- `result.hid`: true when the worm got to the point, false when it did not (stopped short, or never fired). Left out when
  no point was asked for, below zero, and by an older game: the app then says nothing about hiding. For false it says
  the worm got "as far as it could".

### Deadline and delivery

A move is judged by when the player tapped it, not by when it arrived.

- **Clock offset.** The phone sends `ping` on the path in use: five in the first seconds of a session, then every
  10 s (every 2 s on the direct path, where it is also the keep-alive). For a `pong` received at `t1`, the round trip
  is `t1 - t` and the offset is `pc - (t + (t1 - t) / 2)`. The phone uses the sample with the shortest round trip of
  the last eight, and forgets them all with a new session. `answer.at` is the tap's time plus that offset, so a re-sent
  answer keeps the first tap's time.
- **Forgiveness is capped by the helper**, which never believes more than it can check: the tap is taken to be `at`,
  but no later than the arrival and no earlier than **3 s before it**. Without `at` it is the arrival. A phone that
  lies about `at` gains at most those 3 s.
- **On time** means both: the tap was before Mentat's stop (the 25 s of section 6, with 0.5 s for clock error), and the
  answer arrived while the game can still take it, at most 3 s after that stop. Without `at`, an arrival up to 1.5 s
  after the stop is on time. Otherwise the `ack` is `too_late`.
- **Delivery.** An answer on time is acked at once (`ok`, the level is not yet in the game) and then handed to the
  game, which may take seconds when it is busy. A call that gets no reply is made again until the game replies or
  stops waiting; Mentat takes the same level twice as one (`duplicate` with `ok` true). `graded` follows when the game
  has it. If the game refuses, or stops waiting first, a second `ack` for the same `id` says so.
- The helper's calls to the game are made off its message loop, one at a time, commands before reads: a busy game
  delays neither `pong` nor an `ack`. An `order` is acked with the game's reply (the game checks it), and always
  reaches the game before an answer sent after it.

`state`:

- It is sent when something in it changes, at most about five times a second (the helper reads the game's channel at
  5 Hz). The app glides each worm to the newest position in about that time, and never past it.
- `id` of a team and of a worm is the game's slot number; a worm's `team` is a team's `id`.
- `colour` is the colour the player sees on the PC: 0 red, 1 blue, 2 green, 3 yellow (the game's alliance).
- `active` is the game's own flag: the slot is in use. It does not say whose turn it is.
- `up` is the `id` of the worm whose turn it is, `null` between turns. An older helper leaves it out: then nobody is marked,
  unless one worm alone is `active`.
- A dead worm has `hp` 0.
- `pos` and `water` are world units, **+Y up**. The map is the view from above with **+x to the right and +z
  down** the screen; this is not mirrored (the same view as `erg`'s top-down render, and `n` = -z, `e` = +x).
- `wind.dir` is in radians from +x towards +z: the wind pushes towards `(cos dir, sin dir)` in `(x, z)`, which
  on that map is a clockwise turn of an arrow that starts pointing right. `wind.speed` is the game's
  acceleration, world units per ms²; only zero or not matters to the app.

### Things and explosions

What moves on the map besides the worms, during every team's turn: **only what a player sees on the PC's screen.** A
`thing` is a kind and a place, nothing else: no crate contents, no fuse, no dud, no weapon's name, no velocity or
aim.

- `shot` is anything flying, walking or falling that a weapon put there; `mine` a landmine, lying or thrown; `crate` a
  crate. Oil drums, sentry guns and everything else are not sent.
- `things` is the whole list (at most 96), sent when it changes, at most about five times a second. An empty list means
  there is nothing now. `id` is the game's handle: the app glides a thing from place to place by it, as it does worms.
- One that is well under `water` is not sent: the screen does not show it either.
- `boom` comes from the game's own explosion message, so it is where and how big (`radius`, world units) the blast on
  the screen was. At most 8 in a second are passed on; the rest of a cluster adds nothing to see.
- Neither is re-sent on `sync` except the current `things`. A Melange in the game that is too old to report them sends
  none, and the map shows the worms and the land as before.

### Terrain

`terrain` is the land seen from above, as a grid of surface heights: what a player sees by turning the camera over
the map, and nothing behind it.

- The grid has `cols` x `rows` square cells of side `cell` world units. Cell `(i, j)` covers `x0 + i*cell` to
  `x0 + (i+1)*cell` in x and `z0 + j*cell` to `z0 + (j+1)*cell` in z. `cols` is a multiple of 3, and neither side is
  over 168.
- `data` holds whole rows, `from` first, one byte per cell in x order, as base64 (so a row is `cols*4/3` characters and
  rows can be cut apart). A byte of 0 is no land in that column; `v` of 1..255 is a top surface at `base + (v-1)*step`.
  A surface under `water` of the `state` message is drawn as water: the water rising needs no new grid.
- `map` names the grid. A message with another `map` than the phone holds is taken only if it has every row (`from` 0).
  The rest replace the rows they carry: craters and girders. `rev` only grows within a `map`.
- A full grid is at most 37,632 characters of `data`, so it fits one frame. There is none until the game has mapped
  the land (some seconds after the match starts), or with a Mentat too old to do so: the app then shows the worms on a
  plain background.

Only the **top** surface is in the grid. Under an overhang, a bridge or in a cave the map shows what is on top, as
the view from above does; a cave's floor and a tunnel are not drawn. The app marks a worm that is well below the
surface around it as under cover, and a destination tapped beside such a worm takes the worm's height.

A tapped destination is put on the ground: `dest` y is the surface height of its cell. A tap on water goes to the
nearest land within 6 cells, and is ignored when there is none.

`result.reason`: `ok`, `no_order`, `no_answer`, `unreachable`, `walk_failed`, `no_shot`, `target_gone`,
`weapon_gone`, `turn_ended`, `error`, `fallback_shot` (another shot than the one ordered), and with level 0 `self_destruct` (the worm fired at its own feet) and `self_destruct_failed` (it had nothing that explodes). The app has its own words for each and shows nothing for one it does not know.
`weapon` is the game's key (`kWeaponBazooka`); the app shows the name `options` gave it, or the key's words.

`graded.best` and `graded.gave` (best-move reveal): the helper adds them when it grades the phone's answer from its own pack
(the move with the least `loss`, and that answer's `loss` rounded), so they cannot come before the answer: the `puzzle`
message never carries them, and a level the game settled without an answer from this phone (the game's default, or one
given before a restart of the helper) has neither. An app shows nothing about a best move when they are absent, and an older
helper never sends them. The app says the move in words ("Knight to f7"), not in UCI.

`ack.code`: `ok`, `stale_turn`, `not_your_turn`, `bad_weapon`, `bad_target`, `bad_level`, `duplicate`,
`too_late` (all from section 5), and from the helper itself `bad_move` (not a legal move of the puzzle),
`not_ready` (no weapons known yet), `no_game` (the game cannot be reached), `no_mentat` (the plugin is off),
`bad_request` (a malformed command) and `refused` (a code the helper does not know); for `game` also `changed`,
`busy`, `not_now` and `too_soon` (section 10; also for `warmup`, section 7, which adds `no_puzzles`). `ok` is true only for `ok`.

`options` exist for the phone's own turns only. The helper keeps the last ones and the phone uses them to
order the next turn (`turn` = `"next"`) while another team plays; before the phone's first turn of a match
there is nothing to order from. Mentat checks a stored order again when the turn starts and drops what no
longer holds.

The helper offers only weapon and target pairs found in `options`. Grades never go to the phone before
the answer, and the other moves' grades never go at all. Playing the move ends the ordering: an order not
sent before it is lost, and the app says so while there is none.

## 5. Helper to game (Oasis)

The helper is an ordinary local Oasis client. It sends only: `hello`, `sub state` (`{"hz":5}`), `sub entities` (`{"hz":5,"kinds":["Projectile","Crate"]}`),
`sub explosions`, `sub mod.mentat.remote`, `sub friends.msg`, `call mod.mentat.state | options | order | answer | terrain`, `call weapons.icons` (section 12), and
`call lobby.status | host | join | leave | ready | start` and `friends.list | send` (section 11), and
`call mod.landsraad.ai.state | ask | stop | decide` and `mod.landsraad.presets.state | use | undo` (section 13). It builds these from
validated fields; nothing from the phone is forwarded verbatim.

| Name | Request | Reply |
| --- | --- | --- |
| `mod.mentat.state` | `{}` | `{"v":1,"turn":T,"phase","yours","msLeft","team","worm","order":{…},"level":n,"result":{…}}` (`level` 0..6); what there is none of is left out |
| `mod.mentat.options` | `{"turn"}` | the `options` message body |
| `mod.mentat.order` | `{"turn","dest","weapon","target"}`, and when used `"stops"`, `"fire":false`, `"hide"` | `{"ok":bool,"code"}` |
| `mod.mentat.answer` | `{"turn","level"}` (`level` 0..6; an older Mentat refuses 0 with `bad_level`) | `{"ok":bool,"code"}` |
| `weapons.icons` | `{}` or `{"want":[hash,…]}` (at most 16) | `{"ready","weapons":[{"id","name","icon"?}]}` or `{"ready","icons":[{"hash","png"}]}` (docs/oasis.md "Weapon icons") |
| `mod.mentat.terrain` | `{"map","have"}` | `{"ready":false}`, else `{"ready":true,"map","rev","cols","rows","cell","x0","z0","base","step"}`, with `from` and `data` when there is something newer |

**Entities and explosions.** `entities` is the game-state channel (docs/oasis.md, "Game state"). For a projectile
the helper takes `at`, the game's own current position (`pos` is where its flight started), and passes on nothing of
an entry but the kind it derives (`mine` for a `label` of `Landmine…`, else `shot`; `crate` for `Crate`), the handle
and the position. `explosions` publishes `{"pos":{x,y,z},"radius":r}` for each explosion message of the game, with the
larger of its worm and land damage radii. Both are read-only.

The turn key is always the one `mod.mentat.state` gave: neither the helper nor the phone builds it (the
`matchSerial` of the `state` channel is not used for it). Mentat's replies are Lua tables: a nil field is left
out, and an empty list is `{}`.

**Terrain.** `mod.mentat.terrain` only reads what Mentat has mapped. Given the `map` and `rev` the helper holds as
`map` and `have`, it returns the span of rows that changed since (all of them for another `map`). The helper asks once
a second while the match has a phone team, checks sizes and characters, keeps the whole grid and passes changes on.
Old Mentats have no such method; the helper carries on without terrain.

Mentat maps the land only while this machine's match has a phone team, with `wum.game.landRay`: one ray straight down
per cell, from above `Land.MaxBounds` to `Land.MinBounds`, over several frames (at most 128 rays a frame of the 256 all
mods share, 32 while a computer player is thinking). `Land.NewShape` re-casts the cells under the change half a second
later, and a slow pass (32 rays a frame) goes round the whole grid again and again, for land that changes without that
event. The helper does not read the level file: `level.load` is the map editor's, opens a project, and knows nothing
of craters.

Channel `mod.mentat.remote` publishes `{"kind":"turn"|"options"|"result", …}` with the same fields.
Codes: `stale_turn`, `not_your_turn`, `bad_weapon`, `bad_target`, `bad_level`, `duplicate`, `too_late`.

An order may arrive before the turn it names (`turn` = `"next"` is allowed for orders only) and is
checked again when the turn starts. `msLeft` is valid only once play has started.

The helper needs the server to be on and to start with the game, so it sets `[Oasis] Enabled` and `AutoStart` to 1
where they are off, and nothing else (`ReadOnly` does not refuse `wum.web.method` methods; it does refuse
`wum.web.phoneMethod` ones, section 13). It notes the earlier values in
`oasis.json` in its data folder; forgetting the phone, or uninstalling, puts them back. So does a code no phone ever used,
when it runs out or Melange's window is closed.

## 6. Levels and timing

Level 1..6 = CPU1..CPU5, Expert (the PC's setup names level 6 so; the phone calls it "Legend"), and level 0, "below zero" (the game's self-destruct). The helper maps the winning-chance
points the answer gave up: 0 = 6, up to 3 = 5, up to 7 = 4, up to 12 = 3, up to 20 = 2, under 50 = 1, **50 or more = 0**.
No answer = 1: a dropped connection never earns level 0. A Mentat from before level 0 answers it with `bad_level`; the
helper then gives level 1 for that turn (once), and `graded` says the level the worm really got.
The level governs both movement and shot, including how far the worm may walk.
Match rules use a 120 s turn. Mentat's **stop** is with 25 s left, or with half the turn left when the turn is shorter
than 50 s; the helper offers no puzzle with less than 5 s to think. Having reached its stop with no answer, Mentat
waits **4 s longer** for one that was tapped in time and is still on its way (section 4, "Deadline and delivery": 3 s
of travel and 1 s to hand it over). An older Mentat does not; a late answer is then refused and the phone told.

## 7. Puzzle pack

`res/puzzles.jsonl`, one position per line, shipped with Melange:

`{"id":"…","fen":"…","rating":1500,"loss":{"e2e4":0,"d2d4":2.5, …}}`

`loss` holds every legal move: winning-chance points (0..100) given up against the best move, from the
side to move. Sources are CC0; the engine is used offline only.

**Warm-ups.** `warmup` asks for a puzzle from this pack for practice: no match, no turn, no clock. A warm-up is never a
puzzle a match can ask: the helper splits the pack for good by a stable hash of the puzzle `id`, about 1 in 5 for
warm-ups and the rest for matches (a pack too small to have both shares lends the one it has to both), so the `best`
a warm-up reveals is never the answer to a match puzzle. The answer to `warmup.answer` is graded like a match answer
(`level`, `best`, `gave`) but reaches no game. A `warmup` or `warmup.answer` sent again with the same `id` gets its
`ack` again and, for the last 8 that were answered `ok`, the `warmup` or `warmup.graded` it had. The helper refuses a `warmup` or a `warmup.answer` with
`not_now` while the phone's own puzzle of a turn is open (given and not yet answered, and the turn ordering), `too_soon`
when one was given less than 2 s ago (to anyone), and `no_puzzles` when the pack is empty; `warmup.answer` is refused with
`not_now` for a puzzle that was not given, was answered already, or was dropped (the helper keeps the last 8), and with
`bad_move` for a move that is not in the puzzle. There are no streaks, daily goals or counts: the helper keeps nothing but
the puzzles waiting for an answer, and forgets them when it stops. An older helper does not know the types and does not
answer: the app gives up on a `warmup` that has no `ack` after a few seconds and says so.

## 8. Direct connection (the relay stays as fallback)

The phone and helper talk peer to peer over a WebRTC data channel when they can, and through the relay when they
cannot. The player sees no difference and configures nothing.

**In releases, off until the player allows it.** libdatachannel's ICE agent (libjuice) binds a UDP socket to the
wildcard address on a random port. Releases are built with it (CMake `MELANGE_PHONE_DIRECT`, on by default), and the
helper offers it, and so opens that socket, only when Windows Firewall already has Melange's rule. It looks when it
starts. The socket exists only while the paired phone is making or holding a direct connection.

**The firewall rule.** One inbound allow rule, `Melange phone video`: UDP, only the program `<game>\Melange.exe`,
only from the local subnet, on every network profile (Windows 11 calls most home Wi-Fi "public"). Connections from
outside the home network need no rule: the PC sends first, and Windows lets the answers back.

- It is added only when the player asks: a button on the PC's "Connect phone" page, in plain words, then Windows' own
  administrator prompt (`Melange.exe --phone-firewall add`, run elevated; it names its own path, never one it was
  given). Block rules for the same program, left by an earlier "Cancel" on a Windows prompt, are removed with it.
- Removing Melange removes it (`--phone-firewall remove`, elevated, only when the rule is there). A player who says no
  to that prompt keeps a rule for a program that is gone, which allows nothing.
- No rule (never asked, refused, deleted, or another product manages the firewall): the helper does not offer the
  direct connection, no socket is opened, and everything works over the relay. After a No the "Connect phone" page says
  that nothing changed.
- **What runs as administrator** is `Melange.exe` from the game folder, which the player's own programs can usually write
  to. It takes Windows' DLLs from System32 only (`/DEPENDENTLOADFLAG:0x800`, `SetDefaultDllDirectories`), so a DLL planted
  beside it is not loaded. A program already running as the player could still swap `Melange.exe` itself before the
  player presses Allow. A release is signed, so Windows' prompt then no longer names its publisher ("Unknown
  publisher"); that is the only sign of it.

**TURN (designed, not built).** Where UDP to the PC is blocked there is no direct path. The relay still carries the
game, so only video is missing. To add TURN without accounts or a secret in any client:

- After `joined`, either side may send the text frame `{"t":"turn"}`. The room has already checked its token, so only a
  paired PC or phone can ask.
- The Worker answers `{"t":"turn","ttl":s,"ice":[{"urls":[…],"username":…,"credential":…}]}`. It gets these for this
  request from the TURN provider (Cloudflare Realtime TURN's `generate-ice-servers`) with a key held in Worker
  secrets; `ttl` at most 4 hours; at most one request per socket per 10 minutes. With no key configured the list is
  empty, and an older relay ignores the frame, so clients wait at most 2 s and then carry on with STUN alone.
- The phone and the helper add the list to their ICE servers for the next attempt. libjuice speaks TURN over UDP only;
  the phone's browser may also use TCP or TLS to reach the TURN server. TURN traffic costs money per gigabyte
  (video is about 1 GB an hour), so it needs a budget decision before it is turned on.

The helper offers it with `"direct": true` in `status`. Without that the phone never tries (and contacts no STUN
server).

Signalling, always over the relay's secure channel. `n` is the phone's attempt number; other attempts are ignored.

| Message | From | Fields |
| --- | --- | --- |
| `rtc.offer` | phone | `n`, `sdp` |
| `rtc.answer` | helper | `n`, `sdp` |
| `rtc.ice` | both | `n`, `candidate`, `mid` |
| `rtc.leave` | phone | `n`: I am back on the relay, close it |
| `rtc.down` | helper | `n`: I am back on the relay, close it |

- One ordered, reliable data channel, label `melange`. It carries the binary frames of section 3, starting with its
  own hello (never a `pair`), so it has its own keys and counters.
- STUN only (`stun.cloudflare.com:3478`), no TURN: the relay already covers blocked paths.
- When the helper's hello arrives on the channel, the phone's messages move to it and it sends `sync`. The helper
  moves when the first data frame arrives there.
- The phone sends `{"type":"ping"}` on the channel every 2 s and the helper answers `{"type":"pong"}`. The phone
  gives up after 6 s of silence, the helper after 8 s; both also give up when ICE or the channel reports
  disconnected, failed or closed. An attempt that has not come up is dropped (phone 15 s, helper 30 s).
- Going back: the phone sends `rtc.leave`, then `sync`, then its unacknowledged commands on the relay. The helper
  closes the channel on `rtc.leave`, so nothing late on it is acted on. A helper that gives up first sends
  `rtc.down`. Command ids and their acks are the same on both paths: no command is done twice.
- The relay socket stays open. A new relay session (a reconnect, another window, a new phone) sends a hello there;
  the helper closes the channel unless that hello says `"direct": n` for the channel it has, which is how a phone
  keeps it across a relay reconnect. A `direct` the helper does not have is answered with `rtc.down`.
- While direct, the phone takes only `ack`, `graded`, `result` and `rtc.*` from the relay: anything else there is
  older than what the channel said.
- After a failure the phone tries again in 10 s, doubling to 5 min.

## 9. Live video of the game window

The phone shows the PC's game window while a match runs, **in the map's place**: a "Map | Game" switch chooses, so
that orders and weapons fit the screen without scrolling. The map is where a destination is tapped, and what is there
whenever there is no video. Nothing about video is ever an error the player has to act on. No sound.

- While the player is ordering or solving (and while planning ahead), the map is up and the video is shown only if
  they ask.
- Otherwise the video is up without a tap, large, from the moment a move is locked in:
  - another team's turn (a keyboard player, a computer or another phone): as soon as `turn` says it is not this
    phone's (`yours` false). Nothing tells the phone when another player locks in, so it is the turn's start.
  - the phone's own turn: as soon as `phase` leaves `ordering`, which is when the game starts on the move (the puzzle
    stays until then). With video wanted the app's level reveal is only a strip above the picture, for 2.5 s or until
    a tap, so the start of the action is seen; with the map it still takes the whole screen.
- "Map" puts the map up for the rest of that turn; the next turn starts from video again. A switch on the phone,
  "Video starts by itself", turns that off (then video only on "Video", for that turn).
- The picture takes the map's place only while frames are arriving. When video is wanted and there are none, the map
  stays, with a short line saying why (no `status.video`, no direct connection, `video.why`, or a stalled picture).

**Only over the direct connection** (section 8), as a WebRTC media track (DTLS-SRTP) beside the data channel. The
relay never carries video. The DTLS fingerprints travel in the SDP over the secure channel, so the track is bound to
the paired phone; the helper starts it only while that phone's secure channel is live on the same connection.

**What is captured.** Only the window of the process `<game>\WormsMayhem.exe`, with Windows.Graphics.Capture on that
window, cropped to its client area: never the desktop, another window, a window above it, or the mouse pointer. Capture
and encoding run in a process of their own, `Melange.exe --phone-capture`, a child of the helper: outside the game, and
a driver that crashes or hangs in the encoder costs the video, not the phone link. It is 32-bit like the rest of
Melange.exe: graphics vendors install 32-bit hardware encoders, and a second 64-bit program would add nothing.
It exits when told, when its pipe closes, or when the game window closes.

**Encoding.** H.264 Constrained Baseline through Media Foundation, hardware encoder first, Microsoft's software encoder
when there is none or it fails. An encoder that fails, crashes or hangs before its first picture is passed over by
starting the capture process again for the next one: a stalled encoder can leave its driver unusable in that process
(AMD lists one encoder per graphics adapter, and the wrong adapter's stalls). The one that worked is tried first next
time. At most 1280×720 (letterboxed), 30 fps, 2.5 Mbit/s to start, low latency, no B
frames, an IDR every 2 s and when the phone asks (PLI), SPS and PPS with every IDR.

**Offer.** `status` carries `"video": true` when this PC can send it. The phone then adds a receive-only video
transceiver to the offer of section 8; the helper answers send-only with H.264 (`42e01f`, packetization mode 1) when
the offer has it, and otherwise answers without video.

**Messages**, on the data channel only:

| Message | From | Fields |
| --- | --- | --- |
| `video` | phone | `on` bool: the app is in front, and the player is looking at the video, or their own move is played and they are about to (so that the picture is there when the worm starts) |
| `video` | helper | `on` bool, `why`: `ok`, `no_window`, `failed`, `slow`, `off`, `minimised` |

The phone sends `on: true` again after each new connection. It shows the picture only once frames are decoded, hides it
when none have arrived for 2 s, and never waits for it. A minimised game gives no new frames: the last one is repeated,
and the helper says `{"on": true, "why": "minimised"}` (and `"ok"` again when the window is back), on which the app
shows the map instead. An app that does not know `minimised` shows the repeated picture, as before. Capturing early
costs the game only those seconds of capture and encoding; nothing is captured while the player orders or solves.

**Adapting.** The helper follows the phone's bandwidth estimate (REMB) between 600 kbit/s and 4 Mbit/s. When the
estimate stays under 500 kbit/s for 10 s, and over that time the helper sent more than the estimate (and at least 300
kbit/s), it stops (`slow`) and does not start again on that connection. A low estimate with little to send, as with a
still picture, stops nothing: the estimate only measures what arrives. `no_window`
(the game has no window yet, or it closed) is tried again while the phone still wants video. `failed` (capture or
encoding does not work on this PC) is tried once per connection.

## 10. Starting and restarting the game

The paired phone can start the game on its PC and restart it. Nothing else: it cannot close it, choose a match,
press keys or name a program.

**The helper outlives the game.** Once a phone is paired the helper is in the player's `Run` key (`MelangePhone`), so
it starts when Windows does, and it stays when the game closes or crashes and when Melange's window is closed or was
never opened. It is stopped only while an install or update replaces its files, and started again afterwards. A PC that
is off, asleep or signed out cannot be woken from the phone: the app says it is waiting for the PC.

**`game` message** (helper to phone): sent when anything in it changes, and on `sync`. A helper that sends none cannot
start the game, and the app offers nothing.

| `state` | Means |
| --- | --- |
| `closed` | No process of `<game>\WormsMayhem.exe`, and the last one the helper saw ended normally. |
| `starting` | Asked for and not up yet, or closing on the way to a restart. |
| `running` | The process is there and answering Windows. |
| `unresponsive` | Its window has not answered for 15 s, or it has had no window for 15 s since it had one (3 minutes for a process that never had one). |
| `crashed` | The last process ended with an exception code (`>= 0x80000000`) or `abort` (3). |

- Only a process whose image is exactly `<game>\WormsMayhem.exe`, for the game folder the helper serves, counts.
- `canStart`: `closed` or `crashed`. `canRestart`: `running` or `unresponsive`. Neither while an action is under way.
- `match` (a match is being played; the menu's demo is not one) and `online` (with other players) are as last seen:
  they are kept when a hung game stops answering.
- `note`: plain words, shown as they are, or left out. What Steam is doing, why the last attempt failed, the demo, and
  what still has to be done at the PC.
- `rev`: changes whenever anything else in the message does. It starts at a random number.

**Commands.** `game` with `action` and the `rev` of the last `game` message, answered by `ack`. A `restart` without
`"confirm": true` is `bad_request`. The app asks first, saying that a match in progress is abandoned and, when
`online`, that other players are in it.

| `ack.code` | Why |
| --- | --- |
| `ok` | Accepted. What happens next is told by `game` messages. |
| `changed` | `rev` is not the current one: the player decided about something that is no longer so. |
| `busy` | A start or restart is already under way. |
| `not_now` | `start` while it runs, or `restart` while it does not. |
| `too_soon` | Less than 30 s since the last attempt ended, or 4 attempts in the last 15 minutes. |

`rev` makes a command good only for what the player saw: one delayed by a bad link, re-sent after the helper restarted
or replayed does nothing. The app re-sends an unanswered one for 20 s at most. A repeated `id` gets the same `ack`.
Commands are accepted only on the authenticated channel of section 3, and no field of one reaches a command line or a
file name.

**Start** is the launcher's own (`launcher.launch`, shared code): the 4 GB setting is applied, then
`steam://rungameid/70600` for a Steam copy, else `<game>\WormsMayhem.exe`. (Map packs are not built first: Melange.exe
builds them when it is opened.) Then:

- Steam not running: it is asked all the same, which starts it; the note says so. Not signed in, or a question on the
  PC's screen, ends in the time limit, with a note saying to look at the PC.
- Steam updating the game (its registry key or `appmanifest_70600.acf`): the note says so and the helper waits, up to
  30 minutes.
- Steam takes the game to be running though this one is not (`HKCU\Software\Valve\Steam\Apps\70600`, `Running`): it accepts
  the request and starts nothing. With neither the game nor `<game>\Launcher.exe` there after 25 s (75 s when Steam said so only
  after it was asked), the attempt is over, `closed`, and the note says so: that Steam thinks the game is running, or, when a
  `WormsMayhem.exe` of another folder is seen, that another copy is. The helper closes nothing and starts nothing past Steam.
- No process within 3 minutes: the attempt is over, `closed`, with a note.
- The process ends before the game is up: `crashed` or `closed`, with a note.

**Restart.** The helper posts `WM_CLOSE` to the game's windows and waits 20 s. A process of the configured game folder
that is still there is then ended (`TerminateProcess`, after its image path is checked again on the very handle that
ends it); no other process is ever closed or ended. When it is gone, and Steam has noticed (at most 15 s), the game is
started as above. A game that cannot be ended (run as administrator, for one) gives up after 10 s with a note.

**Menus and the demo.** Left alone at its main menu the game plays a demo match. It counts as `running`, not as a
match; the note says to press a key on the PC. A match is set up from the phone as section 11 (friends) and section 14
(this player alone) say; both end the demo by themselves.

**The game's own launcher.** Steam does not start the game: it starts `<game>\Launcher.exe`, a small settings window that
waits for a click on **Play**. Nobody is at the PC to click it, so whoever asked Steam presses it (`src/launcher/play.h`,
shared with Melange.exe's own Launch button):

- Before Steam is asked, the launcher processes that run already are noted. Those are the player's: never touched.
- Afterwards, one launcher that was not there before is looked for: a process whose full image path is
  `<game>\Launcher.exe`. Its settings dialog is known by its control ids (Play is 1, and the settings 1008, 1017, 1020 and
  1021 are beside it), not by its words, which may be translated; a message box has none of the settings.
- `BM_CLICK` is posted to that button. No focus is taken, and no mouse or key is made up. The settings stay as the window
  shows them, which is how they were saved.
- One press for one request. The wait is over when the game runs, after 3 minutes, or, while Steam is updating the game,
  after 30.
- A launcher still on the screen 6 s later (the player's own, one run as administrator, one that did not take the press):
  the note says "Press Play on your PC."

## 11. Playing with friends: lobbies and invites

The player hosts a Steam lobby from the phone and invites Steam friends who use the companion too. The friend's phone
shows "<name> wants to play"; on Join their PC starts the game if it has to and joins the lobby. Section 10 belongs to
starting and restarting the game.

### The game side

Local Oasis methods (not `mod.*`), docs/oasis.md "Lobby control". Ids are strings. The changing methods are refused
with `[Oasis] ReadOnly=1`.

| Name | Request | Reply |
| --- | --- | --- |
| `lobby.status` | `{}` | `LobbyStatus`: `{"state":"none"\|"menu"\|"hosting"\|"joined"\|"ingame","lobbyId","isHost","members":[{"id","name","ready","self","host"}],"op":null\|{"seq","pending","error"}}` |
| `lobby.host` | `{"maxPlayers":2..4,"friendsOnly"}` | `LobbyStatus`, `op` pending until done; a refusal is an Oasis error (`-32002`: busy) |
| `lobby.join` | `{"lobbyId"}` | the same; a full or closed lobby shows later as `op.error` `join_failed` |
| `lobby.leave` / `lobby.start` | `{}` | the same. `start`: everyone but the host is ready |
| `lobby.ready` | `{"ready":bool}` | the same. Ready cannot be taken back, and **readying the host starts the match**, so the helper never sends it for a host |
| `friends.list` | `{}` | `[{"id","name","online","inGame","inThisGame"}]`. An empty list is believed only after a minute: Steam that is not ready lists nobody |
| `friends.send` | `{"id","data"}` | any result, or an error. Sends `data` (at most 1000 bytes of text) to that Steam friend over Steam P2P, on channel 8, Melange's own. Refused for an id that is not a friend, and rate limited |
| channel `friends.msg` | | `{"from","data"}`. `from` is the sender Steam reports, never a field of the packet. Published only when `from` is a friend (`ISteamFriends` relationship), at most 1000 bytes; Melange accepts P2P sessions from friends only, and only while somebody is subscribed (the game's own session handler is not Melange's to change: what a stranger sends on channel 8 is read and dropped) |

Steam rich presence is not used: everything in it is shown to every friend and lobby member, and an invite capability
has to be private to one friend.

An older game without these answers "unknown method": the app offers no lobby.

### Phone teams in a lobby

The helper sends `"phone": true` with `lobby.host` and `lobby.join`. Until that lobby is left, the game writes the lobby
member data `mlg.phone` = `1` for this player. While any member has it, the lobby's owner publishes rules (docs/rules.md)
that give each of those players a `teams.ai` entry with persona `companion` and `seat: true`: the phone plays that
player's own team, and no team is added. The turn time is made 120 s where the mode lets it.

- The rules are the owner's draft while its rules switch is on, else the host's scheme with nothing changed. Neither the
  draft nor the switch is written, so there is nothing to restore afterwards.
- A draft with a `companion` entry for that player keeps it.
- Every member checks and acknowledges the rules as usual, so all of them need Melange 0.21 and Mentat. When the owner's
  machine has no Mentat that plays from a phone, no rules are composed and the log says why.
- Only the player gives their team to a phone: a machine acks `err:seat_refused` for a `seat` naming its own player unless
  that player joined or hosted this lobby from the phone, and the start is held. An owner cannot take a member's team away.
- Names (friends', lobby members') are the ones people chose on Steam: the app draws them as text, without control or bidi
  characters, and at most 64 characters long.

### Friends who can invite each other

The relay cannot check a Steam id (there is no publisher key), so it is never given one. Instead two PCs swap a secret
**over Steam P2P between friends**, which is what says who is at the other end.

- **A first-time pair must**: each have a phone connected, each tap "Let friends invite me" on their phone once, be
  friends on Steam, and have the game running at the same time once. Nothing is typed, sent or approved besides. From
  then on invites work with both games closed.
- While that switch is on, the helper sends a **card** to each friend who is in the game and not yet linked, every 30 s:
  `{"m":"melange-invite","v":1,"pub":<P-256 public key of this install, for invites only>,"box":<mailbox id>,"token":<16 bytes, made for this friend alone>,"want":true}`.
  A helper that takes it answers with its own, `want` false (at most one every 5 s per friend). A helper with the switch
  off, or that has blocked the sender, says nothing: it cannot be told from a friend without Melange.
- The pair's key is `HKDF-SHA256(ECDH(own, theirs), "melange-invite-salt", "melange-invite-v1", 32)`.
- Each helper keeps its links in `<data>\friends.bin` (DPAPI): the friend's Steam id and name (for itself only), the
  tokens both ways, mailbox, public key, muted, blocked. The friend list itself is never stored or sent anywhere. A link
  whose id is no longer in `friends.list` is deleted and its token revoked, the next time the game runs.
- **Mute**: their invites arrive but never notify. **Block**: their token is revoked at the relay, their link and key
  are deleted, their cards are ignored; unblocking lets the two link again. **Switch off**, **Forget phone** or pairing
  a different phone: the mailbox and every link are deleted. The links go at once; a mailbox the relay could not be
  told about then (it was out of reach, or no helper was running) is deleted by the next helper, which stays for up to
  10 minutes with no phone for that and starts again at the next login until it is done. A phone paired after a Forget
  starts with no links.

### Mailbox (relay)

Invites must reach a phone whose PC is off, so they wait at the relay: `https://<relay>/m/<box>` (`box` = 16 random
bytes), one Durable Object each (`relay/src/mail.mjs`), JSON, CORS open, `Authorization: Bearer <token>`.

| Request | By | Does |
| --- | --- | --- |
| `PUT /m/<box>` `{"grants"?:[{"h":b64(SHA-256(token)),"mute":bool}],"push"?:{"endpoint"}\|null}` | owner | The first one claims the box. A part left out stays. Items of a grant that is gone are deleted |
| `GET /m/<box>` | owner | `{"now","items":[{"id","from":<h>,"at","exp","data"}]}` |
| `DELETE /m/<box>` | owner | Everything |
| `POST /m/<box>` `{"data","ttl":10..600,"ring":bool}` | a sender's token | Stores `data` for `ttl` s; `ring` notifies the owner's phone |

- **The relay stores**: hashes of the owner's and senders' tokens, a mute flag each, one push endpoint, and sealed items
  until they expire. No Steam id, name, friend list or lobby id. It can see how many grants a box has and when posts come.
  An untouched box is deleted after 60 days.
- **Limits**: 100 grants; `data` 2048 characters; 4 items per sender (the oldest goes), 32 per box; per sender 6 posts a
  minute and 40 an hour (`429`); a push at most once in 15 s per sender and 20 in 10 minutes per box. A wrong token and
  a box that does not exist get the same `403` to a `POST`.
- **Push** is as in section 1, empty, `TTL: 300`, `Topic: invite`. The service worker then reads the box itself and
  opens what is there with the keys the phone holds: "<name> wants to play", with the name **from the receiver's own
  records**, so a sender cannot choose it. With nothing new there, it is "It's your turn" as before. Android shows Join
  and No thanks on the notification; elsewhere a tap opens the app, which shows both.

`data` = b64(IV (12 random bytes) || AES-256-GCM(pair key, JSON)), AAD = `"melange-invite-v1|" <sender's box> "|" <receiver's box>`,
so an item cannot be turned round or moved to another pair.

| Payload | From | Fields |
| --- | --- | --- |
| `invite` | host's helper | `inv` (random id), `lobby`, `players`, `max`; `ttl` 300, `ring` |
| `cancel` | host's helper | `inv`; `ring` |
| `reply` | friend's helper or phone | `inv`, `r`: `accepted`, `declined`, `starting`, `pc_off`, `in_match`, `busy`, `full`, `gone`, `failed`, `joined` |

Expiry is by the relay's clock (`exp` against `now`), so no PC or phone clock matters. The host's helper posts at most
one invite to a friend in 20 s and 10 in an hour.

### App messages

Phone to helper, all with `id` and acked:

| Type | Fields |
| --- | --- |
| `invites.set` | `on` |
| `friend.set` | `friend`, `mute`?, `block`? |
| `lobby.host` | `max` 2..4 |
| `lobby.invite` | `friend` |
| `lobby.ready` | `ready` |
| `lobby.start`, `lobby.leave` | |
| `invite.accept` | `item` (the mailbox item's id) |
| `lobby.join` | `lobby` (A link to the lobby, below) |
| `chat.send` | `table`, `k`, `l` or `x` (Table talk, below) |

`friend` is a number the helper made up: Steam ids never reach the phone.

Helper to phone, on `sync` and when changed:

| Type | Fields |
| --- | --- |
| `social` | `on`, `mail` `{"box","owner"}`, `friends` `[{"id","name","online","inGame","mute","hash","box","send","key"}]` (linked ones: `hash` of the token they hold, their box, the token they made for us, the pair key), `blocked` `[{"id","name"}]`. The phone stores it (the key non-extractable) to read its mailbox with the PC off |
| `lobby` | `available`, `state` `"none"\|"starting"\|"hosting"\|"joined"\|"ingame"`, `host` bool, `max`, `ready` bool, `members` `[{"name","ready","you"}]`, `invites` `[{"friend","state"}]` (`state`: `sent`, `expired`, `cancelled` or a reply's `r`), `note` (plain words), `links` and `link` (A link to the lobby, below) |

`invite.accept` is judged by the PC, which reads its own mailbox: `expired`, `cancelled`, `in_match`, `busy` (already in
another lobby, or starting one; both are replied to the host, and are not final: the invite stays open on both sides, so
a later Join is still taken up), `duplicate` (already accepted: `ok`, nothing is done twice). Other codes: `off`,
`no_friend`, `full`, `rate`, `not_hosting`, `no_lobby`, `no_game`.

- **Starting the game**: a host or join request with the game closed asks the helper to start it (section 10) and waits
  up to 5 minutes; without that it says to start the game on the PC. An accepted invite stays accepted while it waits;
  if the lobby is gone by then, the answer is `gone`.
- **Friend's PC off**: the phone shows the invite, "Join" says to turn the PC on, replies `pc_off`, and sends
  `invite.accept` by itself once the PC is reached, while the invite lasts.
- **Host leaves or starts**: open invites are cancelled. Invites belong to one lobby; a new lobby starts with none. **Full**: no further invites; a late join fails with "full or has closed".

### A link to the lobby

An invite through the mailbox needs a linked friend. A link needs nothing before it but Steam friendship: the host sends it in
any chat, and the friend's own PC joins.

`https://<app>/#p=4&l=<lobby id>`

There is nothing else in it: no name, no key, no PC. It is good while that lobby is open.

- **`lobby` says `links`: true** from a helper that can join from a link and make one. While this player is the host (`state`
  `hosting`, `host` true) and the game has named the lobby, it also says `link` `{"link","qr"}`, `qr` as in `seats`.
- **`lobby.join` `{"lobby"}`**, from the owner's phone only: a whole number above 0 in plain decimal digits that fits
  64 bits, as text (at most 20 digits). Anything else is `bad_request`; it is never wrapped round to another number. It does what an accepted invite does,
  without a mailbox item and with the invites switch on or off: the game is started if it has to be (up to 5 minutes), then
  joins. Nobody is replied to. How it goes is told by `lobby`, as for an invite.
- `ack`: `ok`; `duplicate` (already in that lobby, or joining it; nothing is done twice, and the app takes it for `ok`);
  `in_match` (a local match counts); `busy` (in another lobby, or starting or joining something else); `no_lobby`;
  `bad_request`; `rate` (more than one in 5 s or six in 10 minutes; only those that were not refused for another reason count).
- **Steam friends only.** A lobby hosted from a phone is friends-only, so Steam turns everybody else away. A lobby opened in the
  game may be public, and a link may come from anybody. So once it is in a lobby it joined by link, the helper looks for the
  lobby's host in `friends.list`, and leaves when they are not there. Whatever lobby the link's own join has led to is the one that is checked, also
  if its id is not the link's. A list that cannot be read or is empty says nothing (Steam may not be ready): it is read again, for
  a minute. Then the helper leaves, with the `note` "Steam didn't say who your friends are, so Melange left that lobby. Check that
  Steam is online on your PC, then try again."
- A join that fails, for whatever reason, and one that is left again because the host is no friend, end with `state` `none` and the `note` "Couldn't join.
  This works between Steam friends, and only while the lobby is open." The helper cannot tell a full lobby from a closed one or
  from one of a stranger, and does not pretend to.
- The host hears nothing of a link that was opened: the friend shows up when they are in the lobby.
- **The app** never follows such a link by itself: it asks first. With the PC off it keeps the yes for 10 minutes and sends
  `lobby.join` once the PC is there. It never sends it to a PC whose `lobby` has no `links`, and says to update Melange instead.
  The phone's own PC is the one that joins, also when the phone is visiting another one (section 15).

### Table talk (chat)

Players at the same table, in the lobby and through the match, can send each other quick lines (one tap) and short
text. It reaches only **linked friends who are members of the same lobby**, and goes the way the links do: from a phone
to its own PC over the secure channel, PC to PC with `friends.send` (Steam P2P between friends, channel 8), then to the
other phone. The relay never carries it, nothing is posted to a mailbox, and no notification is ever sent for it.

```
phone A --chat.send--> helper A --friends.send--> helper B --chat--> phone B
```

**PC to PC.** A card beside `melange-invite` (an older helper ignores an unknown `m`):

`{"m":"melange-chat","v":1,"box":<sender's box>,"d":b64(IV (12 random bytes) || AES-256-GCM(pair key, JSON))}`,
AAD = `"melange-chat-v1|" <sender's box> "|" <receiver's box>`, with the pair key of the link (above). It cannot be
turned round, moved to another pair, or taken for an invite item. The sealed JSON:

| Field | |
| --- | --- |
| `sid` | 16 random bytes, b64, new at each helper start |
| `n` | rises by one with each packet to that friend in this `sid` |
| `lobby` | the sender's lobby id |
| `k` | `hi`, `line` or `text` |
| `l` | `line`: the line's id, `[a-z0-9-]`, at most 24 characters |
| `x` | `text`: the words |
| `ack` | `hi`: true when it answers one |

A helper takes a packet only when all of these hold, and otherwise drops it without a word:

- `from` (the sender Steam reports) is a linked, unblocked friend, and the packet opens with that link's key and AAD.
- `lobby` is this PC's own current lobby id, and `from` is a member of that lobby now.
- `n` is above the last one taken for that `sid`; `k` is known; the line id or the text is within the limits below.
- The sender has not had 6 packets taken in the last 10 s (`hi` aside): the sender's limit of 5, and one for packets
  sent just over 10 s apart that arrive just under.

`hi` is sent to each linked friend who is a member of the same lobby, and answered (`ack` true, at most once in 5 s);
one not answered is sent again after 15 s, four times in all. A friend any of whose packets was taken at this table
is a **peer**. With no peer there is no chat on the phone: no friend at the table who has a
helper that knows Table talk, or none that is linked.

The phones of a party (section 15) have the same chat among themselves, carried by the one PC: "The party's chat" there.

Three and four at a table: chat goes between each pair that is linked; a guest not linked with another guest does not
hear them. (Relaying through the host is not built.)

**Limits**, checked at each hop (the app before sending, the helper on `chat.send`, the receiving helper, the receiving
app): text has control characters (C0, C1) and the bidi controls U+202A to U+202E and U+2066 to U+2069 removed, and
spaces trimmed, and is then at most 120 characters and 400 UTF-8 bytes, and not empty. At most 5 messages in any 10 s
from one sender.

**Phone and helper**, additive:

| Direction | Type | Fields |
| --- | --- | --- |
| phone to helper | `chat.send` | `id`, `table` (as the last `chat` named it), `k` (`line` or `text`), `l` or `x`. Acked: `ok`, `moved` (the helper is at another table now, or none), `nobody` (no peer), `rate` (this limit, or Steam's own when no packet could be sent), `too_long`, `bad_request` |
| helper to phone | `chat` | `table` (the helper's name for this table, new and random for each, `""` for none), `peers` (how many), `items`: the last 30 of this table, oldest first, each `{"n","from","seat","name","team"?,"k","l"\|"x"}` |

- `chat` is sent on `sync` and whenever it changes. `n` rises through the helper's run, so the phone can tell what it
  has shown; `from` is the friend's number of section 11, 0 for this player; `seat` is the sender's place at the
  table, the same on every PC (the host 0, then the others in the order of their Steam ids; it picks the seat
  token's shape and colour), -1 when not known.
- `team`: the `id`, in the `state` of this same phone, of the team the sender plays in the match that is on; -1 for one who
  plays none in it; left out when no match is on or it is not known. During a match the app marks what is said with the shape
  and colour of that team, as on the map, and with a neutral, dashed mark for -1, never with those of `seat`. Left out, or an
  `id` that is not in `state` (it may come just before or after it), the player's own lines have the team that `state` calls
  `yours` and everybody else the neutral mark. Without a match the marks are those of `seat`.
- **A known limit:** in a lobby's match `team` is always left out. Nothing the game tells the helper says which team belongs
  to which member of the lobby, and names are not to be trusted for it (two can be equal, and they change). So friends have the
  neutral mark there, beside their names.
- `name` comes from the receiver's own records (the link's name), never from the packet.
- Lines travel as ids, never as words: the receiving app draws its own words for the id, so a sender cannot put
  arbitrary words in the announcer's lettering. An unknown id is not shown.
- The helper keeps the items in memory only, for the life of the lobby id; a new lobby, or none, starts empty. Nothing
  is written to disk, and the log records kinds and counts, never words or names.
- The phone re-sends a `chat.send` until it is answered (a resend of one taken already gets the same answer; one named
  for a table the helper has left is refused `moved`), so none is lost, said twice or said at the next table. What the
  phone keeps for a table (match mutes, a half-typed line) goes when `chat` names another table, or none.

**On the phone.**

- All received text is drawn as plain text (a text node: no markup, links or pictures), one line in a tag.
- While the player is ordering or solving (and while planning ahead) Table talk is not on the screen and makes no
  sound or movement; the banner counts what arrived, and it shows once the player is done.
- Mute for this match (per sender, on the phone only), the friend's Mute of section 11 (their text is folded behind
  "<name> said something"), Block (dropped at the helper, since there is no link), and a switch: everything, quick
  lines only (text from others shows as "…" and there is no text box), or off.
- The phone keeps nothing of it: the view is the helper's list, in memory.

## 12. Weapon icons

The app shows every weapon the way the player's own game shows it: the panel picture and name, a mod's clones with
theirs, and its replacements and renames only while the running match has made them live (docs/oasis.md "Weapon
icons"). **The pictures are never part of the app or the repository**: they are read at run time from the player's
game and mods, cross only the channel of section 3, and stay on the player's phone.

- **`weapons`** (helper to phone): the whole list, at most 128 entries, in a match whose team the phone plays; sent
  when it changes and on `sync`. `id` is the game's name of the weapon or clone ("kWeaponBazooka"), as in `options`,
  `result.weapon` and `result.gained[].id`; `name` (at most 60 characters) is what the game shows, and is preferred
  over the `name` of `options` and `gained`. `icon` is 32 lower-case hex digits, the first 16 bytes of the SHA-256 of
  the PNG; left out where the game has no picture, or not yet (the first list of a match may have names only). The
  helper reads it again every 10 s, and every second until the game has its pictures ready.
- **`icons`** (phone to helper): the hashes of `weapons` the phone does not have, the ones it needs first before the
  rest, at most 8 at a time. Any other hash is ignored.
- **`icon`** (helper to phone): `png` is standard base64 (with padding) of a 64x64 PNG, at most 40,000 characters, so
  one message is well inside a frame. One message a picture, **paced**: a burst of 24, then 8 a second, which with
  everything else stays inside the relay's 30 messages a second (section 1). The phone asks for the next batch when
  this one has arrived, and again after 6 s for what did not (three times at most).
- **What the phone takes**: only a hash it asked for, only bytes that start as a 64x64 PNG does and whose SHA-256
  matches the hash. It keeps at most 256, by hash, in its own storage: a mod that changes a picture changes the hash.
- A weapon with no picture, and every weapon with an older Melange on the PC (no `weapons` message), gets a drawing of
  the app's own. An older app ignores `weapons` and `icon`; an older helper ignores `icons`.

## 13. Setting up the lobby with AI

When the host's PC can draft lobby rules with AI, the host's phone offers it in the lobby: say what match you want, watch
the steps, read the proposal, and use it or not. The work is done by the Landsraad plugin (its AI tab, `wum.ai`); the
phone is a second window on the same state. A job, a proposal or a decision made on either shows on both. Nothing here
is shown to a guest.

Two ways a proposal comes about, with one card for both: the host asked (on the PC or the phone), or an assistant that is
connected to the host's game over MCP (docs/mcp.md), such as the host's own Claude Code, made one.

### App messages

Helper to phone, while this player hosts a lobby, when it changes and on `sync`:

`{"type":"ai","can","job"?,"item"?,"said"?,"error"?}`

| Field | Meaning |
| --- | --- |
| `can` | `"ok"`: the host may ask. `"setup"`: Landsraad is there and Claude is not connected: one quiet line, and nothing that asks for a key. `"checking"`: the PC is still looking for Claude; nothing is shown. `"off"`: nothing at all |
| `job` | `{"n","steps":[text,…]}` while Claude works; the last of at most 12 `steps` is the one that runs |
| `item` | the proposal to show, below; left out when there is none |
| `said` | Claude's answer when the last request ended without a proposal, at most 300 characters; like `error`, also next to an `item` that was there before that request |
| `error` | why the last request failed, as a code (`[a-z-]`, at most 24). The app has its own words for each, and general ones for a code it does not know |

`item` is `{"id","rev","status","from","title","summary","changes","more","stale","live","undo"}`:

- `id` (a number) and `rev` (text) name exactly what is shown. `rev` changes when the proposal or the rules it is compared
  with change.
- `status`: `"waiting"` for the host's decision, or `"inuse"`: accepted, or applied at once where the PC's setting says
  so (Landsraad's `aiApply` `direct`), and still what the host's rules are. Once the host changes the rules it is left out;
  Landsraad's own corrections when somebody joins or leaves are not that.
- `from`: `"claude"` (asked for in the game or on the phone) or `"assistant"` (a connected MCP client).
- `title` at most 80 characters, `summary` at most 600. `changes` `[{"label","from"?,"to","names"?}]`, at most 40, for
  `waiting`; `more` counts the ones left out.
- `stale`: the host's rules changed after the proposal was started, so it cannot be used; it can be followed up or declined.
- `live`: the lobby plays by these rules (Landsraad's "Use these rules" is on). `undo`: Undo is possible.

A phone that gets no `ai` message shows nothing: an older helper or game, no Landsraad, a guest. So does `can` `"off"`:
`[AI] Backend=off`, Landsraad not in `[AI] ToolMods`, `[AI] Phone=0`, or Oasis read-only. An older app ignores `ai`.

Phone to helper, with `id` and acked:

| Type | Fields |
| --- | --- |
| `ai.ask` | `text` (1 to 500 characters), `seen` (the `item.id` on the screen, 0 for none), and for a follow-up `follow` (the `item.rev` it is about) |
| `ai.stop` | |
| `ai.decide` | `do` `"use"\|"no"\|"undo"`, `item` (`item.id`), `rev` (`item.rev`) |

Ack codes: `ok`; `changed` (the proposal on the screen is no longer the one on the PC: nothing was done);
`conflict` (the host's rules changed meanwhile, so it cannot be used); `invalid` (the proposal's rules do not pass on this
PC any more, such as a mod that is gone); `busy`; `rate`; `empty`; `too_long`;
`not_host`; `in_match`; `setup`; `off`; `no_game`; `failed`. The helper sends the `ai` of now, if it changed, before the
ack; the app shows a refusal until the next `ai` that says something else (a job's further steps do not count).

**What the host sees is what is applied.** `ai.decide` names `item` and `rev`, and Landsraad compares both with what it
holds at that moment. A new `ai.ask` replaces a waiting proposal, so it names the one the phone shows as well.

**Rate.** The helper passes on at most one `ai.ask` in 5 s and 12 in an hour; one that Landsraad refuses is not
counted. The limits of the PC (`[AI] MaxBudgetUSD`, `MaxTurns`, `TimeoutSec`, one job at a time) hold for every request, wherever it came from.

**Words.** Prompts, titles, summaries, answers and change rows have control characters and bidi controls (U+202A to U+202E,
U+2066 to U+2069) removed and are capped in Landsraad, in the helper and again in the app, which puts them in text nodes
only. No log of the helper or of Melange holds them. They cross only the channel of section 3.

### Helper to game

Four methods of Landsraad (docs/oasis.md), and the three of saved matches below, and no other way in: the helper has no
`mcp.call` and no `lua.eval`.

| Name | Request | Reply |
| --- | --- | --- |
| `mod.landsraad.ai.state` | `{}` | `{"v":1,"can",…}`: the fields of `ai` |
| `mod.landsraad.ai.ask` | `{"text","seen","follow"?}` | `{"ok":bool,"code"}` |
| `mod.landsraad.ai.stop` | `{}` | the same |
| `mod.landsraad.ai.decide` | `{"do","item","rev"}` | the same |

`state` is read once a second while this player hosts a lobby and a phone is here; every 5 s where the game has no such
method. An `ask` or a `decide` is refused unless this PC hosts the lobby and no match is on, checked when it arrives.

### Saved matches

The host's phone also lists the host's saved matches (Landsraad's preset files) in the lobby: a tap puts one in use, and
Undo takes it back. No AI is involved, so it needs no Claude, costs nothing, and does not depend on `can` above or on
`[AI] Phone`. Additive: an older app ignores it, and an older helper or Landsraad simply lacks it.

Helper to phone, while this player hosts a lobby, when it changes and on `sync`:

`{"type":"presets","can","list"?,"more"?,"used"?}`

| Field | Meaning |
| --- | --- |
| `can` | `"ok"`: the list follows. `"old"`: Landsraad is there but too old for this; the app says, in plain words, that Landsraad on the PC needs updating. `"off"`: nothing at all |
| `list` | at most 20 `{"id","name","ok","about"?,"why"?,"needs"?}`, the newest first. `id` is the file's slug (`[a-z0-9_-]`, at most 64); `name` at most 60 characters; `about` (what kind of match and how many rules it changes) at most 120. `ok` false: it cannot be played on this PC: `why` `"mod"` (it needs a mod or mode that is not installed or not switched on; `needs` names it, at most 40 characters) or `"broken"` (its rules do not pass) |
| `more` | how many saved matches the list leaves out |
| `used` | `{"id","name","rev","changes","more","live","undo"}`: the one put in use from the phone, while it is still the host's rules (as for an `item` in use, Landsraad's own corrections do not count). `changes` are the rows of what it changed, as in `item`; `live` and `undo` as there |

A phone that gets no `presets` message, or `can` `"off"`, shows nothing of it: a guest, no lobby, an older helper, no
Landsraad, or a Melange without saved matches.

Phone to helper, with `id` and acked:

| Type | Fields |
| --- | --- |
| `presets.use` | `preset`: the `id` of one with `ok` true in the last `list` |
| `presets.undo` | `preset` and `rev`: the `id` and `rev` of `used` |

(`preset`, since `id` is the command's own.) Ack codes: `ok`; `changed` (not an id of the list, or not the `used` on the PC any more: nothing was done); `invalid`
(it needs a mod that is missing, or its rules do not pass); `conflict`; `rate` (one `use` a second); `not_host`;
`in_match`; `old`; `off`; `no_game`; `failed`. As for `ai`, the helper sends the `presets` of now before the ack.

The phone sends no rules and no text here, only an id the PC listed: the helper passes on an id that was in the list it
sent (and only an `ok` one for `use`), and Landsraad looks it up again in its own list. Names are cleaned as in **Words**
above. The helper's log says what was done (`presets: use from the phone: ok`), never a name or an id.

| Name (helper to game) | Request | Reply |
| --- | --- | --- |
| `mod.landsraad.presets.state` | `{}` | `{"v":1,"can":"ok"\|"off","list","more","used"?}`, the fields above |
| `mod.landsraad.presets.use` | `{"id"}` | `{"ok":bool,"code"}` |
| `mod.landsraad.presets.undo` | `{"id","rev"}` | the same |

`state` is read every 2 s while this player hosts a lobby and a phone is here; every 5 s where the game has no such
method. Where the game answers `ai.state` and not `presets.state`, the helper sends `can` `"old"`. `use` and `undo` are
registered with `wum.web.phoneMethod` like the AI's, so only the phone's helper can call them; they are refused unless
this PC hosts the lobby and no match is on. A saved match is put in use as Landsraad's own panel does it, and "Use these
rules" is turned on with it (Undo turns it off again if it was off).

### Who may press the button

`wum.ai.ask` spends the host's money, so a mod can start a job only right after a real mouse click on it. A tap on the
paired phone has to count as that click, and nothing else may.

- The three changing methods are registered with **`wum.web.phoneMethod`** (docs/lua-api.md). The game accepts a call to
  one only from a **native** Oasis connection (the launch token, no `Origin` header) that said `"client":"melange-phone"` in
  its `hello`, and not at all with `[Oasis] ReadOnly=1`.
- For `ask` the game makes a **grant** in C++ as it enters the handler and takes it back as the handler returns. It
  belongs to that one mod and to that one call: it is gone after one `wum.ai.ask`, whether that started a job or not, and
  it is no older than 2 s. Timers, events and other mods run outside it.
- Only `wum.ai.ask` looks at it. `registerClaude`, `requestKey`, and the clicks `wum.media`, `wum.net` and `wum.spotify`
  ask for, still need the mouse.
- `[AI] Phone=0` on the PC turns it off: no grant is made, and the phone shows nothing.

**What can reach it, and what that is worth.**

| Who | Can it start a job? |
| --- | --- |
| A mod's Lua | No. There is no function that makes or keeps a grant, and it has no way to open an Oasis connection |
| A mod with the `unsafe` permission, a native plugin | It is code inside the game that can already do anything the game can; no rule of `wum.ai` holds against it |
| A mod's web panel | No. It is a frame in the Oasis page: its calls go over the page's connection, which has an `Origin`, and only to its own mod's methods |
| The Oasis page in a browser, or another website | No, for the same reason; a foreign `Origin` is refused before that |
| A phone that is not paired, the relay | No: they have no key of section 3 |
| The paired phone | Yes, within the rate and the limits above. That is the point |
| Another program on this PC, as this Windows user | Yes, if it reads the launch token from `oasis_url.txt` and says it is `melange-phone`: the name is not a secret. It gains nothing: with the token it can already run `lua.eval`, write `[AI]` settings and call the MCP tools, and without it, it can run the player's `claude` itself |

So the rule that a **mod** cannot spend the host's money by itself holds as before. The rule was never a wall against the
player's own programs.

## 14. Playing a local match

The player starts an offline match from the phone and plays it there: their own team, against one to three teams the
computer plays (Mentat). Nothing is set up on the PC. Additive: protocol version 1.

### The match

- **One human team.** The game's Quick Game is started, which plays the player's own first team; every other team it would
  bring is left out. The phone plays that team (`teams.ai` entry with persona `companion`, `seat: true`, no owner).
- **The computer's teams** are `teams.ai` entries with a persona and a team name drawn from Mentat's catalogue.
- **Time.** A phone's turn is 120 s at least. The match clock is lengthened by the same share, so a mode keeps about as
  many turns before its water rises.
- **Rules of its own.** The document is made for this one match and goes in front of the player's Landsraad draft and of
  "Use these rules", neither of which is read or written: the match is the same whether that switch is on or off. The map
  is named for this one start only. The game's own set-up (teams, map, style) is what it was afterwards.
- Like every match with Mentat teams it counts for no statistics.

**What is offered** is decided on the PC, from what is installed:

- *Maps*: the game's own multiplayer maps and installed map packs' maps, by the name the game shows. Left out: maps hidden
  in Melange, Survivor copies, and the game's random landscapes and objective maps, which a Quick Game cannot load.
- *Modes*: the standard match, and each mode an enabled mod declares that gives a phone time to play. Left out, with the
  reason in plain words: a mode with one clock per team for the whole match (Sandtide's `teamClockMs`: it runs while the
  player orders and solves the puzzle, and one minute is one turn), and one that locks its turns shorter than 120 s.

### Game side

Oasis methods of the game (docs/oasis.md "Local matches"). The changing ones are refused with `[Oasis] ReadOnly=1`.

| Name | Request | Reply |
| --- | --- | --- |
| `local.options` | `{}` | `{"v":1,"ready","code","modes":[{"id","title","blurb"}],"left":[{"title","why"}],"maps":[{"id","title","mod"}],"wormsMax","wormsTotal"}` |
| `local.status` | `{}` | `{"v":1,"state":"none"\|"menu"\|"lobby"\|"match","match","ours","online","played","op":null\|{"name","seq","pending","error"}}` |
| `local.start` | `{"opponents":1..3,"skill":1..3,"worms":1..8,"mode","map","replace"?}` | `local.status`, `op` pending until the match is on; a refusal is an Oasis error with `data.code` |
| `local.end` | `{"match"}` | the same, until the game is back at its menus |

- `match` names the running match (`""` for none). `replace` and `local.end` must name the match that runs **now**, or the
  answer is `changed`: a match is only ever ended by someone who was looking at it. Neither ends an online match.
- `ours`: the match was started by `local.start`. `played`: one has ended since the game started.
- The PC takes no rules from the phone, only these ids and small numbers, and checks each.

### App messages

Helper to phone, on `sync` and when changed. A phone that gets neither shows nothing of this section, and a helper that
never hears the commands below does nothing: an old app or an old helper simply lacks the feature.

| Type | Fields |
| --- | --- |
| `local.options` | `ready`, `code`, `modes`, `left`, `maps`, `wormsMax`, `wormsTotal`, as above. Sent once the game has told them; the app keeps the last ones for a game that is closed |
| `local` | `available` (false: this game's Melange is too old), `state` `"closed"\|"menu"\|"lobby"\|"match"\|"starting"\|"ending"`, `match`, `ours`, `online`, `played`, `note` (plain words) |

Phone to helper, with `id` and acked:

| Type | Fields |
| --- | --- |
| `local.start` | `opponents`, `skill`, `worms`, `mode`, `map` (`""`: surprise me), `replace`? (a `match`, only after the player confirmed) |
| `local.end` | `match`, only after the player confirmed |

| `ack.code` | Why |
| --- | --- |
| `ok` | Accepted. What happens next is told by `local` messages |
| `in_match` | An offline match is on. The app asks whether to end it, then sends `replace` |
| `online` | A match with other players is on: not ended from here |
| `in_lobby` | Leave the lobby first |
| `changed` | `replace` or `match` is not the match that runs now |
| `busy` | A start, a lobby or a join is already under way |
| `no_mentat` | Mentat is not installed, off, or too old to play from a phone |
| `bad_mode`, `bad_map` | Not installed any more, or not offered. The app asks for a new pick |
| `no_local` | Update Melange on the PC |
| `failed` | Anything else |

- **Game closed**: the helper starts it (section 10, with its limits) and the match follows as soon as the menus are up, at
  most 5 minutes later. When the start fails, its note is the `local` note.
- **A paused match** cannot be ended from the phone: the game takes the order at its next tick, and a paused one has none. After
  2.5 s the order is dropped, and the `local` note says to close the pause menu. An order only ever ends the match it named.
- A command is good for one start: the app re-sends an unanswered one for 20 s at most, and a repeated `id` gets the same
  `ack`.

### Not here

- **Two players on one phone.** Each player has a phone of their own (section 15).
- **Setting up with AI** (section 13) proposes rules for Landsraad's draft, which this match does not use.

## 15. Several phones at one PC

Up to four people play one local match at one PC, each from their own phone. The first phone, the one paired in section 2, is
the **owner**; up to three more are **guests**. The owner's phone shows a code, the guest scans it, and that is all. Additive:
protocol version 1, and the relay does not change.

### Each phone has its own link

- A guest has a room, host token, join token and pairing secret of its own, so sections 1 to 3 hold for each link as they
  stand: no phone can read, replace or knock out another one. The PC's static key is the same one in every link.
- At most nine rooms are open for one PC: the owner's, three guests', three at the door, the door and a one-phone code. The relay sets no limit of its own there.
- The helper keeps the guests beside the owner's keys, protected the same way (`guests.bin`: per guest the room, the tokens, the
  device key and the name). A guest stays until the owner removes them or they leave. Pairing a different owner phone, and
  "Forget phone", remove every guest. A removed guest's room is revoked first, as a forgotten phone's is.
  While the relay cannot be reached, the helper keeps the room and its host token and tries again, after a restart too; "Forget phone" and
  uninstalling try for a few seconds.
- The link is that of section 2 with `p=2` in place of `p=1`, and `&g=1` at the end: `#p=2&r=..&h=..&s=..&j=..&g=1`. An app from
  before this section refuses `p=2` and asks to be updated, instead of taking the PC for the phone's own. The owner's link stays
  `p=1`. The secret lasts 5 minutes and lets in one phone. One invite is open at a time; a new one,
  `seat.cancel`, the list becoming full, or the owner's phone being forgotten ends the last. An unused one leaves nothing behind.

### A link for the whole party

The code above lets in whoever opens it first, so it is shown, not sent. To send there is the **door**: one link that any number
of phones may open until the party is closed. It leads no further than the door; the owner lets each one in.

`#p=3&r=..&h=..&s=..&j=..&g=1`, with a room, host token, join token and secret of its own, and the PC's static key.

**The door opens and closes.**

- `seat.door` `{"open":true}` opens it. Open already, it stays as it is, with the same link. `{"open":false}` closes it; closed
  already, that is `ok` too. One door is open at a time, and a one-phone code may be open beside it.
- It closes by itself 12 hours after it was opened (the PC's clock; a time further off than that counts as 12 hours from now),
  and at the 91st knock. A knock is a device that the door has not had before; saying hello again is none, and neither is an
  answer of `full` or `no`. One who left, or was away too long, may come back five times without being a knock; after that each time
  is one, since each costs a room at the relay. A restart of the helper forgets who came before, but for those who are at the
  door, in the list or sent away. The 91st gets no `door` message: the link is `bad_token` from then on, and the app says that the party is over. "Forget phone" and pairing a different owner phone close it too.
- **It rests** for 10 minutes after the 30th knock, and again after each ten more (the 40th to the 80th). Meanwhile it takes nobody new; a device
  that may come back without being a knock still may. `seats.party` then has `rest`, the seconds left. The number of knocks and the
  end of the pause are kept over a restart.
- Closing removes everybody still at the door, and the door's room is revoked as a removed guest's is: its link is `bad_token`
  at the relay from then on. Opened again, it has a new link. Guests who are in stay.
- The helper keeps an open door in `guests.bin`, so its own restart does not close it. Those at the door are kept there as part
  of the door, never in the list of guests: an older helper reading that file sees no door and nobody at it.

**What happens at the door.** The room keeps the link's `J`, since many phones use it.

1. The phone joins the room with `J` and says hello (section 3) with `pair` made from the door's secret and the key it visits
   with. The helper takes the hello of any device while the secret lasts, and keeps no device for this room.
2. The helper makes a guest for that device: a room and a host token of its own, and `J'` of section 1 as its join token from
   the start. A device that is at the door or in the list already is given the room it has. Once that room is claimed at the
   relay (it waits 3 s for it at most), the helper sends the one message of this channel,

   `{"type":"door","ok":true,"r":<room>,"wait":bool}` or `{"type":"door","ok":false,"code":"full"|"no","rest"?:540}`

   and only while the channel is still that phone's. `wait`: the owner has to let them in. False: they are in the list.
3. The phone stores that room as its visit, with the `J'` it works out itself, leaves the door and joins there. No `pair` is
   needed.

- **`full`**: three are at the door, none of them for 10 minutes yet; or all three seats are taken by guests who are online or
  playing; or the door rests, and then `rest` is the seconds until it takes somebody new. The phone may try again later. **`no`**:
  the owner sent this device away from this door.
- **Waiting does not last for ever.** When a fourth knocks, the one who has been at the door longest goes if that is 10 minutes or
  more, connected or not (since the helper started, if it did meanwhile). They hear `guest` with `over` `"later"`, their room is
  closed, and they may knock again: it is no `no`.
- The helper reads nothing on a door's channel but the hello: no message, no `rtc.*`. It sends nothing else there.
- **Two phones at once.** The relay has one phone in a room: the newer one replaces the older (section 1), and a frame on its
  way to one may reach the other, whose `confirm` then does not match and which ignores it. A phone that is `replaced`, or gets
  no `door` within 5 s, tries again after 1 to 3 s, by chance; after six tries the app says that the door is busy. A hello
  `error` is not authenticated, and at a door counts as no answer.
- **The PC is off** (`no_room`, or `peer` false): the phone leaves and looks again every 10 to 20 s, by chance, while the page
  is on the screen. Those are no tries. It does not stay: it would keep the next one out.
- **`bad_token`**: the party is over.
- The helper answers 4 hellos at once and one more every 2 s; the rest are passed over in silence.

**At the door.** Such a guest holds no seat. They are not in `list`, do not count in `max`, and are nobody's "Player N".

- The helper takes `sync`, `ping`, `seat.name` and `seat.leave` from them. Everything else is `not_allowed`, `rtc.*` and `video`
  too: no direct connection is made, so neither side learns the other's address.
- It sends them `guest` (with `waiting` true), `ack` and `pong`, and nothing else: no `status`, match, table or picture.
- `seat.admit` puts them in the list. They keep their room and their number, and are told `guest` without `waiting`, then
  everything that a guest is told.
- `seat.remove` sends them away, and their device gets `no` at this door from then on. A guest who is removed from the list, or
  leaves, may knock again, and so may one who left the door by themselves. One who is at the door and comes in with a one-phone code has no place at the door any more. (It is the device that is refused. Somebody who opens the link in another browser knocks as somebody
  new.)
- One whose phone has been away for 10 minutes is removed. The time starts over when the helper does.
- One who is sent away hears it first if they are connected: `guest` with `over` `"no"`, `"closed"` when the door closed, or `"later"` when they made room (an app that
  does not know that word finds its room closed). One
  who was away finds their room revoked, and the app then says only that the party is over or the host did not let them in.

**Who the owner lets in** is told by a name that the guest chose, and may be changed at any moment. So `seat.admit` may carry
`label`, the one that the owner's screen showed. If it is not their label any more, the ack is `changed` and nothing happens. Left
out, nothing is compared.

**What the door cannot prevent.** Everybody with the link shares the door's room and its tokens. So anybody who has it can disturb that room: take the
place of a phone that is just knocking, again and again, or use up the knocks with ever new keys until the door rests or closes. They learn nothing by it, and get no
further than the door; those who are in, and those who wait in rooms of their own, are not touched. The limits above make it slow, not impossible. The way round it is the
one-phone code, whose room is nobody else's; or to close the party and open it again, for a new link.

**Letting somebody in when the list is full.** Guests stay in the list, so last week's may fill it. `seat.admit` with `instead`
names a guest who makes room: one who is not connected and does not play. A match that is on or being started counts. Both are
done as one step, or nothing is. They are removed as by `seat.remove`. With a seat free, `instead` is passed over.

### What a guest may do

Their own turns, and nothing else. The helper decides by the link a message came over, never by what the message says.

- Taken from a guest: `sync`, `order`, `answer`, `ping`, `icons`, `warmup`, `warmup.answer`, `seat.name`, `seat.leave`, `seat.wish`,
  `seat.ready`, `chat.send`, `rtc.*` and `video`; from one at the door still less (above). Anything else is acked `not_allowed` and does nothing: no start, restart or end, no lobby, friends, AI or
  saved matches. Nothing of sections 10, 11, 13 or 14 is sent to one, but for the titles in `table` and the `chat` of the party (below).
- `order` and `answer` count only in a turn of the guest's own team. `yours`, `puzzle`, `graded`, `options` and `result` are told
  each phone for its own team only. What a player ordered is never told another phone before the game shows it.
- Each phone gets its own "your turn" notification, by its own room.
- `video` from a guest counts only while a local match is on (no other player's PC in it). In the menus, in a lobby and in an online match it is
  answered `off`, and a guest who watches is told `off` when the match ends. One who sits out may watch. The app asks again in
  the next match.
- **Limits**, so that no guest costs the others much. A new name is taken every 2 s, else `too_soon`. `sync` is answered in full
  once a second: those in between share the next answer. One order is with the game at a time; meanwhile the newest for this
  turn and the newest for `"next"` wait, and one that a newer takes the place of is acked `replaced`.
- **Words.** `status.message` and `ack.message` to a guest never say "your PC". What somebody must do at the PC is "Something
  needs doing on the PC. Ask the first player to look at their phone."

### Who plays which team

`local.start` carries who plays, the owner first; person *k* plays the *k*-th phone team of the match, in the order of team
slots. The helper keeps that list for the match it started (and across a restart of its own, by the match's id). In a match it
did not start this way, the owner plays the first phone team and guests watch.

Every guest has a **`label`**, the one name that is shown everywhere: their cleaned name, made distinct when two are the same
("Ann", "Ann 2"), or "Player N" for one with no name, where N (2 to 4) stays the same for as long as they are in, whoever sits out.
At most 16 characters.

- **Cleaned**: whole characters only, spaces of any kind as one space, and nothing that is not seen (control, format and filler characters,
  direction marks, tags, variation selectors). What joins an emoji together, and the joiners inside an Arabic or Indian word, stay. With nothing left to see it is no
  name: `bad_request`.
- **The same** are names that look alike: case, full-width forms, and the common Latin, Cyrillic and Greek letters that look like one another do not tell
  two apart, nor do `l`, `I` and `1`, or `0` and `O`. It is a small table and not all of Unicode.
- **"Host", "You" and "Player N"** are what the apps call people. Who asks for one gets a number after it ("Host 2", "Player 2 (2)").
- **A label belongs to whoever had it first**, at the door or in the list, until they change their name or go. Who takes the same name later gets the number; a number stays too, when the
  other has gone. Labels are kept over a restart.

In a match started with guests, the helper puts each person's label on their team in `state` (`world`), so the phones show people and not the
game's team names. The owner's team, and that of a guest who has been removed, keep the game's own name. The PC's screen
keeps the game's team names. With no guest in the match, names are sent as the game has them.

**Somebody is gone.** Their team then plays its turns by itself, and nobody waits for it. In a turn of a place whose person was removed or has left,
the helper sends Mentat, as soon as the turn is `ordering`, an `order` that names nothing (it takes the place of whatever they had
ordered, also ahead) and then `answer` with level 1: what Mentat plays when no answer comes, without the wait.

- Never for a phone that is only offline: it may come back, and keeps its time. Nor for the owner's team, in a match the helper did not start
  with several people, with fewer phone teams than people (nobody's team is known then), or with a Mentat that knows one phone.
- Once a turn. Lost or refused, it is tried again after 2 s, four times in all; then Mentat's own wait ends the turn. When the empty order is refused
  every time, the fourth sends the answer all the same.
- It goes on after the helper's restart, with the owner's phone away, and when the last guest has gone: the places are kept until the match is over.

When the helper loses the game for a moment and the same match is still on, everybody goes on where they were: the same team, the same
puzzle, no second notification.

### App messages

Owner to helper, with `id` and acked:

| Type | Fields |
| --- | --- |
| `seat.invite` | none. A code for one more phone; answered by `ack`, then `seats` with `code` |
| `seat.cancel` | none. The open code is no longer good |
| `seat.remove` | `seat`: a guest, or one at the door |
| `seat.door` | `open` bool |
| `seat.admit` | `seat`: one at the door. `instead`?: the seat of a guest who makes room. `label`?: the one the owner saw |
| `table.deal` | `cards` `[{"map","mode","worms","opponents"}]`, at most 3; `pick` -1 to 2 (-1: none); `out` `[seat, …]`: guests who sit out (The table, below) |
| `local.start` | as in section 14, and `guests` `[seat, …]`: the guests who play, at most 3. `opponents` may be 0 when there is a guest; people and opponents together are 2 to 4 teams |

Guest to helper, with `id` and acked: `seat.name` (`name`, 1 to 16 characters, cleaned as every name is), `seat.leave`,
`seat.wish` (`card` -1 to 2, -1 for none; `n`, the number of the deal it belongs to) and `seat.ready` (`ready` bool); and `chat.send` as in section 11.

Helper to phone:

| Type | To | Fields |
| --- | --- | --- |
| `seats` | owner | `doors` true (this helper knows everything here about doors and the table), `can` (the game and Mentat know several phones; false with a game that is up and too old), `max` 3, `list` `[{"seat","name","label","online","playing","ready","wish"}]` (`wish` -1: none), and while a code is open `code` `{"link","qr","msLeft"}`: `qr` is rows of `0` and `1`, as on the PC. `party`: while a door is open `{"link","qr","msLeft","rest"?,"knocks":[{"seat","name","label","online"}]}` (`rest`: seconds until it takes somebody new, only while it rests), those at the door, the first to come first; after it closed by itself `{"closed":"tries"\|"time"}`, until the next `seat.door`; else left out |
| `guest` | guest | `seat`, `name` (`""` until given), `label`, `playing` (in the match that is on; false when Mentat knows one phone), `match` (a match is on), `waiting` true for one at the door (left out for everybody else), `over` `"no"`\|`"closed"`\|`"later"` as the last message to one who is sent away from it |
| `table` | guests in the list | below |
| `chat` | owner, guests in the list | as in section 11; The party's chat, below |

On `sync` and when changed (`seats`: at once after the owner's own commands, else a few times a second at most). An app takes an
entry with no `label` for one from an older helper, and shows `name`. `guest` is sent before any other app message on a new connection, whether the phone has sent `sync` yet or not, and first in the answer to each `sync`: it tells the app to show a guest's screens.

| `ack.code` | Why |
| --- | --- |
| `not_allowed` | Only the owner's phone may do that |
| `full` | Three guests are in already; `seat.admit`: and the one in `instead`, if any, cannot make room |
| `bad_seat` | No such guest, or one whose phone is not connected (`local.start`); `seat.admit`: nobody at the door with that number (any more) |
| `changed` | `seat.wish`: other cards have been dealt since; `seat.admit`: that one has another label now |
| `no_game`, `bad_map`, `bad_mode` | `table.deal`: the PC does not know its maps and modes yet, or not this one |
| `old_game` | Update Melange or Mentat on the PC |
| `too_soon` | A new name so soon after the last |
| `replaced` | A newer order took this one's place before the game had it |

A phone that gets no `seats` offers nothing of this section.

### The table

While guests are in, the helper tells each of them who is there and what is on offer, on `sync` and when it changes, twice a
second at most:

`{"type":"table","people":[{"label","host","you","online","ready","plays","wish"}],"max":4,"n":7,"deal":[{"map","mode","worms","opponents"}],"pick":-1,"state":"open","match"?:{"map","mode","worms","opponents"},"party"?:{"link","qr"}}`

- `people`: the owner first (`label` `""`: the app has no name for them and says "Host"), then the guests in the order of
  `list`. `plays`: in the next match if it were started now, or in the one that is starting or on. `wish`: the card they would
  like, -1 for none.
- `deal`, `pick` and who sits out are what the owner's phone said last with `table.deal`. `map` and `mode` are **titles** here,
  the PC's own, `""` for a surprise map and the standard kind; the computer's strength is not said. `n` counts the deals: it
  changes with the cards, and then nobody has a wish any more. The same cards in the same
  order are no new deal, whatever else is new: `pick`, `out`, or the `opponents` of a card, which change when somebody comes or goes.
  `n` and the wishes stay then, and a wish that was on its way counts. Another `map`, `mode`, `worms`, number of cards or order is a new deal.
- `state` is `starting` from an accepted `local.start` until its match is on or the start has failed, else `open`. `match` goes
  with `starting` and says what is being started, whether it was one of the cards or not.
- `party` is there while a door is open, so that a guest can bring somebody.
- It never says: the one-phone code, who is at the door, friends, lobbies, the AI, saved matches, or the number, device or room
  of anybody.

`table.deal` is checked as `local.start` is, against the maps and modes that the PC has told the owner's phone; it starts nothing. `seat.wish` and
`seat.ready` do nothing either: they are shown, and the owner starts what the owner picks. The last one of each counts; how often they are told is
limited, not how often they are sent. A match that begins clears wishes and "ready". None of it is kept over the helper's
restart: the owner's phone deals again when it connects.

The helper keeps the last `local.options` it read (`options.json`: ids and titles of maps and modes, nothing about a person;
deleted by "Forget phone"). So it knows them in the middle of a match and with the game closed, also right after its own start.

### The party's chat

The owner and the guests who are in have Table talk (section 11) among themselves. The messages are the same, `chat.send` and `chat`,
with the same fields, acks, limits, cleaning and 30 items. The PC carries them from phone to phone: no Steam, no card, no friend link, and the
relay sees sealed frames as ever. The switch `invites.set` has no say in it.

- **Who.** The owner and everybody in `list`, whether they play or not. A phone at the door is sent no `chat`, and its `chat.send` is `not_allowed`.
- **The table** begins with the first guest who is let in, with a new random name, and ends when nobody is left in `list`. Closing
  the door does not end it. It is in memory only: a helper that starts again begins a new, empty one. Nothing of it is written to a file or the
  log, and there is no notification for it.
- **What is seen.** Somebody who is let in sees what is said from then on, nothing from before. One who was away gets what they missed on `sync`, as
  far as it is among the last 30. One who is removed or leaves gets nothing more; what they said stays for the others. Let in again at the same table, they
  start with nothing, like anybody else.
- **`peers`**: the others who are in, connected or not.
- **`from`**: 0 for the phone's own. Everybody else has a number at this table, the owner too. It is the same on every phone, stays with the
  device also when it leaves and is let in again, and is never given to another one. It is above 1000000, so it is never the number of a friend
  of section 11: a friend's Mute does not count here.
- **`seat`**: the place in `people` of `table`, the owner 0, then the guests in the order of `list`. It is the place they have **now**, so it is changed in all
  items when somebody goes and the others move up; -1 for one who is not in any more.
- **`name`**: the `label` they have **now**, also on what they said before; for one who has gone, the last they had. `""` for the owner, as in `table`:
  the app says "Host".
- **`team`** (section 11): what the sender plays in the match that is on **now**, also on what was said before it. -1 for one who sits out, came
  in during the match, or is not in any more. Somebody who goes leaves their place in the match empty, so the others keep their teams.
  Left out while Mentat names fewer phone teams than there are people in the match, as that says nothing about who has which. `chat` is sent again when
  only this has changed.
- **Who speaks** is decided by the link a message came over. `from`, `name` and `seat` in a `chat.send` are passed over.
- **The limit** of 5 in 10 s is each person's own, and leaving and coming back does not renew it.
- **One chat at a time.** While the owner's game is in a lobby, or in that lobby's match, the owner's phone has the lobby's chat, and the party's is
  paused: guests get `chat` with `table` `""`, `peers` 0 and no items, and their `chat.send` is `nobody`. Afterwards it goes on where it was, with the same
  `table`. The words of one never get to the other: the owner's `chat.send` goes where its `table` says, and is `moved` when that is not the chat the
  owner has now. During a party one without `table` is `moved` too.
- **An older helper** sends a guest no `chat`, and an older app passes it over: with no `chat`, or `peers` 0, the app shows none.

### Old and new together

| | What happens |
| --- | --- |
| New app, older helper | `seats` has no `doors`: the app sends none of `seat.door`, `seat.admit` and `table.deal`, offers the one-phone link, and deals for the owner alone. It must go by `doors`, not by a refusal: an older helper acks the first two `bad_request`, and **does not ack `table.deal` at all** |
| Older owner's app, new helper | It opens no door, so nobody is ever at one. Fields it does not know are passed over. Its guests with a new app see the table with nothing dealt |
| Older guest's app, new helper | A `p=2` link works as before and `table` is passed over: the waiting room of before. A `p=3` link asks to update the app, then is to be opened again |
| New guest's app, older helper | No `table`: the waiting room of before |
| Game or Mentat that knows one phone | `can` false: `seat.door` true is `old_game`, as `seat.invite` is. A door that is open stays, and those let in wait |
| Back to an older helper | It sees the guests and no door. The door's link finds the PC away, and is gone once that helper has saved its guests |

### The app

- **A visit does not cost the phone its own PC.** A link with `g=1` is kept in a store of its own, with a key of its own; the PC
  the phone is paired with, its friends and their keys stay as they are. The app opens on the visit while there is one, and
  always offers "Back to my own PC" (when there is one) and "Leave".
- **iPhone and iPad.** A guest link works in the browser tab, with nothing to install first. (The owner's link does not: section 2.)
- **A door's link** (`p=3`) goes to the same store, with the same key. A phone that is in that PC's list already (same `h`) tries its own room first, and
  the door only if that is refused. A phone does not become a guest of its own PC: with the `h` of the PC it is paired with, it opens that instead.
- **The owner hears a knock only while the app is open.** There is no notification for one.
- **Codes renew themselves.** On the party screen a new one-phone code follows one that was used or ran out, while the screen is on, for an hour at most: each is
  a room that the relay keeps for good.

### Game side

- `local.options` also says `peopleMax` (4). A game that leaves it out takes one person.
- `local.start` also takes `people`: a list of 1 to 4 names (`""`: none given), one for each team played from a phone. Left out: one. `opponents` is
  0 to 3, and 0 only with two people or more; people and opponents together at most 4 teams, and at most `wormsTotal` worms.
  The names are cleaned and made distinct in the match's rules; on the PC's screen the teams keep the names they have in the game.
- `mod.mentat.state` also says `phones` (the slots of the phone teams played on this machine, ascending), `turnTeam` (whose turn
  it is, phone or not) and `results` (the last result of each phone team). `team` is the phone team whose turn it is, else the one
  that comes next of the phone teams by slot, so a helper that knows one phone reads it as before. `result` and the channel's events say their `team`.
  The helper asks for it once per connection at the menu too: without `phones` the Mentat knows one phone, so `seats.can` is false and
  `local.start` with guests is `old_game`. No answer, or no such method, means that it is not known yet.
  `phones` is always there (`{}` when there is none) and keeps a team that is dead, so the *k*-th stays the *k*-th. `results` is a list
  by slot, left out while there is none. A `turn` event has `team` and `turnTeam` as the state has them.
- `mod.mentat.order` for `"next"` may name `team`, and is kept for that team's next turn. Left out: as before, the only phone team
  (with several, the one `team` names at that moment). A `team` that is no phone team here, or not the one whose turn the order is for,
  is `not_your_turn`. An order never passes to another team.

### Live video

The window is captured and encoded once, however many phones watch, and the pictures go to each phone's own direct
connection. The rate is the lowest of the viewers' estimates; a viewer whose line is too slow (section 9) is dropped back to the
map by itself, and the others keep their picture.

A guest's estimate counts for 5 s, and for no less than a quarter of the reference: the owner's estimate, or with the owner not
watching the best of the other guests'. One that stays under a third of it for 10 s is dropped to the map (`slow`). A guest dropped
for a slow line is answered `slow` for a minute, on a new connection too. After a guest, the last who watched, the capture goes on for 5 s.
