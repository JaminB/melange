# Changelog

## 0.21.0

### Lobby control (companion-lobby)

- `lobby.status`, `lobby.host`, `lobby.join`, `lobby.leave`, `lobby.ready`, `lobby.start` and `friends.list` over Oasis:
  host and join network games without touching the game's window. docs/oasis.md "Lobby control".
- `friends.send` and the channel `friends.msg`: short messages between Steam friends over Steam P2P, friends only, for
  the phone's invites.

### Start a local match from a mod

- `wum.rules.start`, `wum.rules.startStatus` and `wum.rules.maps`: a mod with `permissions.rules` starts a local match with the
  draft, one to four people and its computer teams, on a map of choice. Landsraad's **Start match** uses it. docs/lua-api.md.
- The game's demo no longer starts behind a mod's open panel, where it took the mouse cursor away.
- A match or lobby asked for just as the game's demo loads no longer crashes the game: the demo is ended once it plays.

### Phone companion: several phones at one PC

- The phone helper lets up to three guests play a local match at your PC, each from their own phone and each with a team of
  their own (docs/phone-protocol.md section 15). A guest comes in with a code from your phone, can do nothing but play their
  own turns, and is gone when you remove them, forget your phone or connect a different one.
- **Connect phone** on the PC says who else is connected.
- A guest sees the game's picture only while a local match is on, and a slow line or a flood of messages from one phone does not
  slow down the others.

### Phone companion: an order ends in a shot

- With a Mentat that finds shots, the weapon list shows what each weapon can do: clear shots first, then those your worm walks
  for, and grey what can hit nobody. Choosing a weapon and a target leads to an attack: the worm walks closer if need be, and only
  if that fails uses another weapon or goes for another target. The card after the turn says what was changed and why.
- Grey now means that no place was left to shoot from. What the search could not settle in its time says "may not reach" and can
  still be chosen.
- Ending a match from the phone only ever ends that match, and a paused one says to close the pause menu first. A short break in
  the connection while a match loads is no longer reported as "a match is already on", and Play is also pressed after a game
  update.
- When Steam thinks the game is already running and so does not start it, the phone says so after half a minute instead of
  waiting three minutes.

### Phone companion: live video

- Releases now include the direct connection between PC and phone, and with it live video of the game window on the
  phone (docs/phone-protocol.md sections 8 and 9). Turn it on once with **Allow** under **Connect phone** on the PC:
  Windows asks for administrator permission to add one firewall rule, `Melange phone video`. Until then, and away from
  the home network when no direct path can be made, the phone shows the map.

### Phone companion: the game from the phone, lobbies and invites

- The paired phone can start and restart the game, host a lobby, invite Steam friends who use the companion, and join
  theirs (docs/phone-protocol.md sections 10 and 11).
- A player who hosts or joins from the phone plays their own team from it, with nothing to set up on the PC
  (`teams.ai[i].seat`, docs/rules.md "AI teams").
- **Play a local match** from the phone: one tap starts a match of your own team, played from the phone, against one to three
  computer teams. Opponents, how tough they are, worms per team, map (installed map packs too) and kind of match can be
  changed and are remembered; "Same again" after a match. The game is started first when it is closed. Your Landsraad draft,
  its "Use these rules" switch and the game's own set-up are neither needed nor changed. Modes with one clock per team for
  the whole match are left out, with the reason. `local.options`, `local.status`, `local.start` and `local.end` over Oasis
  (docs/phone-protocol.md section 14, docs/oasis.md "Local matches").
- Several phones at one PC: `local.start` takes `people`, one to four teams each played from a phone of its own, with or without
  computer teams, and `local.options` says `peopleMax` (docs/phone-protocol.md section 15).
- Starting the game from the phone, and **Launch** in Melange, now also press **Play** in the game's own launcher, which
  used to wait for a click on the PC. Its settings are kept, and a launcher you opened yourself is left alone. If Play can't
  be pressed, the phone says "Press Play on your PC".
- Table talk: linked friends at the same table, in the lobby and through the match, send each other quick lines (one
  tap) and short text, PC to PC over `friends.send`, sealed with the link's key; the relay never sees it and nothing is
  kept beyond the table. Hidden while the player is ordering, with a count on the banner. Mute for the match, Block,
  and a switch for everything, quick lines only or off (docs/phone-protocol.md section 11, "Table talk").

- Setting up the lobby with AI: when the host's PC has Landsraad and Claude, the host's phone offers it in the lobby. Say what
  match you want, follow the steps, then use, decline, change or undo what is proposed. A proposal from an assistant
  connected to the game over MCP gets the same card. The phone and Landsraad's AI tab show one state. `[AI] Phone=0` turns
  it off (docs/phone-protocol.md section 13).
- `wum.web.phoneMethod`: a mod's Oasis method that only the paired phone can call, and whose tap can count as the click
  `wum.ai.ask` needs. `wum.ai.status().phone`.

- Weapon icons: every weapon on the phone shows its panel picture and in-game name, mods' clones and replacements
  included, read from the player's own game at run time and kept on the phone (`weapons.icons` over Oasis,
  docs/phone-protocol.md section 12). No game or mod art ships with Melange.

### An untouched first turn takes pilot input (fix-first-turn)

- `wum.pilot` answered `"paused"` for a whole first turn when nobody touched the game: the input service keeps a cached pause
  flag (`[svc]+0xe9`) that the engine recomputes only when the service handles an input event, and it is left at 1 by the
  loading. The pilot now asks the engine to recompute it (0x504920) when the sim itself is not paused, so a computer team's
  first turn, a Mentat or a phone's, plays at once. docs/re/pilot-input.md "The stale pause flag".

### Seat takeover (core-takeover)

- With `teams.takeover.on`, a player who leaves an online match no longer surrenders: the host's machine plays that player's teams on,
  in lockstep, also when the player left in its own turn or was the host.
- `wum.seats`: the seats of the match, an idle player's seat for the computer (`take`) and back again (`reclaim`).
  docs/developer-guide.md "Seat takeover".
- Teams 5 to 8 are taken over too.
- A match of two goes on when one player leaves: the computer plays the missing player's teams on the other's machine.

### HUD bars for teams 5 to 8 (t8-hud)

- In a match of more than 4 teams Melange draws a bar for each of teams 5 to 8 under the game's own four (name, worms alive, a
  health bar in the alliance's colour), and when the match ends a results list of every team next to the game's own results
  screen (which lists teams 1 to 4). A match with 4 or fewer teams draws nothing. docs/teams8-re.md "HUD and results".

### Teams 5 to 8 for mods and Wormsign (t8-state)

- `wum.game.teams()`, `wum.game.turn()`, Oasis `state.get` and the SDK's `gamestate::Snapshot` know teams 5 to 8. The snapshot's
  0.20 layout is kept and the new fields come after it (use `TeamTotal()` and `TeamAt(i)`).
- Wormsign hashes every team of a match with more than 4 (hash version 2); its recordings carry `teams-8`, which an older
  Melange refuses. With 4 or fewer teams the hash is 0.20's. docs/teams8-re.md "State layer".

### Playing AI teams (core-pilot)

- `wum.pilot`: a client mod plays the AI teams its machine owns through a player's own inputs: pick a weapon, aim, walk, jump
  and fire, timed in sim ticks. Refused outside such a turn and in a match without AI teams.
- In an AI team's turn the machine that plays it ignores its person's keys, mouse, pads and weapon panel; menus and chat work.
- `wum.pilot` also sets a fuse, picks the worm, sets off and steers walkers and flyers, and works the rope, the jetpack, the
  parachute and the other utilities, with `sequence` for keys at exact ticks. `wum.game.utility()` reads the one in use.
- `wum.testing()`: whether `[Testing] Enabled=1`. docs/lua-api.md.

### Aiming the cursor items and the Girder (core-pilot-cursor)

- `wum.pilot.target{x, y, z[, dir]}` turns the held item's target to a point by the inputs a player uses on the view (the blimp
  view, the camera keys, the aim mouse), as a closed loop on the live cursor: Airstrike, Super Airstrike (with its drops), Concrete
  Donkey, Fatkins, Alien Abduction, the Homing Missile's lock and launch, the Sniper Rifle and Binoculars. A strike's heading is
  turned to `dir`. Refused: `not-a-cursor-item`, `out-of-bounds`, and while it runs `hidden`, `no-target`, `time`.
- `wum.pilot.girder{pos, angle}` steers the Girder's ghost to a point and sets one down. WUM has one angle (0), so any other
  `angle` is answered with it and reported. Refused: `not-a-girder`, `reach`, `water`, `ceiling`, `limit`; `blocked`, `overlap`.
  docs/lua-api.md, docs/re/hands-cursor.md, docs/re/hands-girder.md.

### Teams 5 to 8 (t8-init)

- Online, the turns of teams 5 to 8 belong to the machine of their owner, and a leaving owner's team 5 to 8 is surrendered like
  any other. docs/teams8-re.md "Net layer".
- A rules document with `teams.max` 8 plays up to 8 teams in at most 4 alliances: the roster's AI teams past the fourth are
  set up with the others. Destruction, Statue Defend, Survivor and Fort levels take 4 and are refused with a reason.
  `level.test` takes up to 8 teams. docs/teams8-re.md "Init layer".
- The results side for teams 5 to 8: no ranked points past team 4, and an award's text colour. A private build has a probe
  (`[T8Probe] Enabled=1`) for a team index past its array.

### Dropped players (core-netfix)

- Fixed: in a match of three or more, a player leaving while a desync report about them was pending crashed the
  others. The report's bundle is now written before the player is taken off the list, and still describes them.
- `[NetSession] DeadPeerForfeit=1` (off by default) never applied: it looked at the wrong address. What it does now is in
  docs/multiplayer-fixes.md.

### AI-team facts and the stock fallback (core-aiteam)

- `wum.sim.cpu(team)`: a team's level, persona, owner, inputs this turn and idle turns, equal on every machine.
- `wum.game.turn()`, `melange.turn` and `wum.game.teams()`: an AI team's turn is `ai` and not `mine` on every machine, with
  `pilot` on the one that plays it and `fallback` when the game's own AI does.
- An AI team whose turn ran out without an input is played by the game's own AI from its next turn, in lockstep, until its
  machine says it is alive again (`Melange.PilotAlive`). AIParams are put back at the match end.
- Every hook is there only in a match with a roster. docs/developer-guide.md "AI teams".

### AI teams in the match (core-inject)

- A rules document's AI teams (up to team 4) are written into the match's start data on every machine, as human-flagged
  teams of their owner's player, with the persona's names, voice and look, and the alliances of `sides`. The start data
  is put back when the match ends. Recordings and the applied report hold the roster only when there is one. docs/rules.md.
- Test only: `[CpuTest] StockRoster` and `RosterOnly` (docs/developer-guide.md "Roster test modes"), verb `teams.ai`.

### No stats or save from AI matches (core-nostats)

- A match with AI teams, with `teams.max` 8 or with a seat the AI took over writes no save, saved stats, achievements or
  leaderboard records. The hooks are live only for such a match and 10 s after it. docs/rules.md "No stats or save".

### World reads for client scripts (core-reads)

- `wum.game.sweep(p, v, a[, maxMs])` and `wum.game.sweepBatch(list)`: the game's own parabola-against-land sweep
  (the stock AI's), read only: its scratch state is saved and restored around every call, 512 sweeps per frame.
  Proven side-effect free: a match recorded with 100k extra sweeps replays clean without them, and a LocalNet pair ran
  20k on each peer with pt desync PASS.
- `wum.game.entities([kinds[, viewer]])`: mines, barrels, crates, sentry guns, projectiles, walkers and flyers with live
  positions (the engine's own payload models, at the current sim time) and the flight terms of a parabolic payload.
  Crate contents only while the reading team's Crate Spy is active; never a mine's fuse or dud state.
- `wum.game.ammo(team[, viewer])`: the reading team's or an allied team's inventory; any other team is refused.
- `wum.game.var(name)` (a closed allow-list), `wum.game.weapon(name):get(field)` (read only),
  `wum.game.match().wind`, `wum.game.teams()[i].alliance`, and the worm rows' `state`, `physicsState`, `anchored`,
  `moveScale` and `poisoned`. docs/lua-api.md "World reads".

### Rendering

- Fixed: after the game replaced its OpenGL context, the GLSL shader replacements kept using the old context's programs,
  textures and framebuffer, and the engine logged `PCPostProcess.cpp ... GL ERROR` every frame for the rest of the
  session.


### Known issues

- Now and then the game stops responding while it starts up, as a plugin's 3D models load (Kindjal's, in our tests: about 3
  starts in 100). Close it and start it again. Once a match runs, this has not been seen.
- The PC shows a phone player's team by the game's team name (Team Blue), not the player's name.

## 0.20.0

32 worms (4 teams x 8)

With the rules document's `teams.slots: 32` the host's match plays up to 32 worms: 8/8/8/8 plays as 32 worms, offline
and online, and every spawn is still checked. Without the key every count, hash and byte is exactly 0.19's. The engine
layers, every patched address and the in-game evidence are in docs/w32-re.md.

### Engine

- The worm ceiling rises from 16 to 32 (4 teams of 8). The storage (the Rm handle tables, Inventory and AIParams,
  the WormManager, the AI tables, containers for slots 18..31) is patched at start; the slot loops and guards switch per
  match, so a 16-slot match runs 0.19's exact bounds. `[Teams] Worms32=0` turns the layer off. docs/w32-re.md.
- The scene actor table grows from 100 to 125 ids (the camera keeps 125..127 as markers), in vanilla id order while
  100 or fewer are live, so a 32-worm start has about 36 free ids instead of 10. `teams.w32` reports the free ids and
  the low-water, with a warning under 8 free.
- Sim entities: Bubble Trouble, the poison cloud (ParticleEmitterLogicEntity) and the sentry gun keep a slot for
  each of 32 worms (the objects grow; the sentry's target list moves off the stack), and a worm spawned by name can be in
  slots 16-31. Before, a poison cloud touching a worm in slot 16 or more wrote past its object. docs/w32-re.md.
- Budgets: a 32-worm match under heavy fire no longer hangs. Once its 527 general task slots run dry, the game
  hands out a slot that is still in use, and the next task removal loops forever. The task table now holds 1327 such
  slots. The first 527 come back in exactly the game's order, so a 16-slot match is unchanged except where 0.19 would
  hang. The message-interest pool doubles, handing out the game's original entries first, and the sprite-set pool
  grows from 300 to 1000. If a task is missing from its parent's list, the removal now stops and logs instead of
  looping. In a 32-slot match the per-worm round and match stats hold 32 worms, so worms 16-31 no longer raise
  PersistStatsStorage asserts. `teams.w32` reports the task counts and peaks. docs/w32-re.md "Budgets".
- CPU teams play in slots 16-31: the AI gives each of the 32 worms its CPU level and plans their turns. A test
  switch, `[Teams] W32Trace=1`, now also logs each worm's CPU level and each CPU turn's thinking time.

### Rules, the 32-worm gate and spawns

- The `teams.slots` key (16 or 32). `teams::Plan` takes a cap (16 by default, 32 with the key); the registry gains
  `teams.maxSlots` and `teams.slots`; `wum.rules.teamPlan` returns `cap`. A machine that cannot hold 32 worms acks
  `w32_unavailable` and the start is held. `level.test` takes `slots`; recordings of a 32-slot match carry `worms-32`.
- The gate online: a peer acks a `slots: 32` document only when its 32-worm layer is ready; 0.19 peers refuse the key
  (`unknown_field`) and vanilla peers never ack, so the start is held instead of desyncing. The applied report's teams
  fnv folds the slots byte and the patch-set fnv for `slots: 32` only, so peers with different patch tables show as a
  `rules.mismatch`.
- Safe spawns walk the match's slots: the solver checks and places up to 32 worms with a counted budget of 8000 sweeps
  per 16 slots (16000 at 32; fair share 200 and the column scan's 1500 unchanged). A 16-slot match gets exactly 0.19's
  moves, digest and report. `spawnsDebug.skipPass1` takes slots 0-31 in a 32-slot Test. A 32-slot match always runs
  the set-up wrap (`melangeInitialise`), whatever its counts.

### Sim API, Wormsign and replays

- Sim API, game state and Wormsign walk the match's slots (16, or 32 with `teams.slots: 32`): `wum.sim.worm` takes
  0 to 31 in a 32-slot match, `wum.game.worms()` lists up to 32 worms and `wum.game.turn().worm` covers slots 16-31.
  New `wum.game.slots()` and `wum.sim.slots()` (16 or 32). The worm contributors, the engine `worms` component and the
  detail records cover 32 slots; a 16-slot match hashes exactly 0.19's bytes (engine hash version 1). A 32-slot
  recording is refused on a machine that cannot hold 32 worms. `wum.render.wormPose` and its siblings take slots 0-31.

### The game's Lua in a 32-slot match

- `melangeInitialise` installs 32-slot name helpers (`lib_GetWormContainerName`, `lib_GetWormInventoryName`,
  `lib_GetWormName` cover slots 0-31), so the "until the empty name" loops in stdvs and Wormpot reach every worm.
- Survivor: after `lib_SetupMultiplayer`, the worms of slots 16-31 that are not their team's first go inactive, so each
  team starts with one worm, as with 16 slots.
- MultiplayerDestruction and StatueDefend: when a team is out, its worms in slots 16-31 are unspawned too (a wrap of
  `DoOncePerTurnFunctions`; the levels' own loops stop at 15).
- The Lua global `melangeWormSlots` (16 or 32) gives a match's worm slots to generated chunks. docs/teams-re.md
  "32-slot Lua".

### Erg and erg-mcp

- Erg levels take up to 32 WORM knots. Knots mode spawns worm i on WORMi for every knot the level has; teams mode with
  all 32 knots puts each team's worm p on WORM(8 x team + p). The generated worm loops are bounded by the match's slots,
  so a 32-knot level plays in a 16-slot match too. Levels with 16 knots or fewer get the same chunk as before.
  `wum.level.knots` lists all 32 knots of such a level.
- Levels and map packs built by Melange 0.19 or older still load: their teams- or areas-mode chunk (loops over slots
  0..15) is upgraded to the 0.20 form when it is read, which plays the same at 16 slots. foldspace's Caldera at 4x8:
  each team's first four worms stand on that team's four knots.
- Oasis `level.test`: `base` takes the game's mode levels with an inner dot (`Multi.StormTheCastle.S` runs the
  Survivor list), and a `scheme` field's whole number is written in full (a RoundTime of 1800000 was written as
  `1.8e+06`, which the engine's Lua refuses, so the style was dropped).
- erg-mcp: Test runs take up to 32 worms (`slots: 32` is sent when a Test has more than 16), `place_spawn_knots` places
  WORM0-31 and `inspect` shows 32 first turns. docs/erg.md, docs/erg-mcp.md.

### Fixed

- Wormpot Specialist Worms with 7 or 8 worms per team (also fixed in 0.19.0): `SetSpecialistTeam` sees at most 6 worms
  in every match with a count over 6, 16 or 32 slots; the extra worms get no extra role.
- A turn that kills 16 or more worms (possible only with 32 worms) no longer crashes the game: the turn's kill comment
  had cases for 1 to 15 kills, and its default read a null string. In a 32-slot match 16+ kills take the 15-kill
  comments.
- A 32-slot match with fewer than 32 worms (8/7/6/5, 8/8/8, 1/8/1/8) no longer shows worms of an earlier 32-slot match
  in its unused slots: the level load renews only slots 0..15, so slots 16..31 are now reset to a clean copy made at
  boot before every 32-slot set-up. Before, `wum.game.worms()` listed them as dead worms and the Wormsign worm hash
  depended on what the game had played before.

### Known limitations

- Line of sight: worms in slots 16-31 never get the engine's "can see" bits, which only the scene camera's cast tracks
  read (no scene-camera visibility data for them). The same on every peer, so it does not desync.
- Worms in slots 16-31 get no WormLight / WeaponLight.
- Online every machine plays one team (the game's own rule), so a two-player LocalNet or Steam match plays at most
  2x8 = 16 worms (in 32-mode when the host's document says `slots: 32`); worms in slots 16-31 online need three or four
  players.
- Sunstone, Bloodsand and Kindjal shade 16 worms: worms past 16 get no skin tone, stain or acid look.
- When 16 or more worms die in one turn the game logs `ASSERT(m_Comments.size() < kuMaxAssert)` (its comment queue
  passes 50); the comments still play and nothing else follows.
- A Test (`level.test`) plays one round: its `scheme` `Wins` does not make a multi-round match (the Quick Game's round
  count comes from the front end). Multi-round 32-worm matches are untested.
- An online (LocalNet or Steam) match always plays one round, whatever `Wins` (Number of Rounds) says: the game's end
  of round uses 1 whenever the match is not local (vanilla behaviour, `GameLogicService::HandleEndOfGame`). So there is
  no multi-round 32-worm match online.
- A cramped map may not hold 32 worms at spacing 20: the solver leaves the rest `unsolved` (L6) and reports them, a map
  limit as in 0.19. In the game test NoRoomForError, The Windy Wizard, The Crate Escape, Caldera and the random
  Destruction and Statue Defend landscapes all held 32 worms with 0 unsolved.
- A Test (`level.test`) cannot play the game's random-landscape levels: `Multi.Statue.ARABIAN` (also at 2x4
  with 16 slots) and `Multi.Destruction.ARABIAN` crash the engine in the landscape set-up, and the other levels
  built on a random landscape (`Multi.Fort.*`, `Multi.Multi.*`, `Multi.Survivor.*`) are expected to do the same. Those
  modes are played from Local Game > Versus.
- 32 worms need the game build #1077 that the patches were made for; with any other build, or with
  `[Teams] Worms32=0`, the machine plays 16 slots and refuses `slots: 32`.

## 0.19.0

Worms per team and safe spawns

The host sets how many worms each team plays (1 to 8 per team, at most 16 per match), and a deterministic spawn solver
makes every worm spawn valid.

### Rules and spawns

- The rules document's `teams` member: per team `worms` (1 to 8) and `spawns` (`"safe"` or `"engine"`). It is agreed in
  the lobby with the rest of the rules and joins the rules hash (docs/rules.md).
- `wum.rules.teamPlan(docOrTeams, nTeams[, lobbyCounts])` returns the counts a match with that many teams will play.
  `wum.rules.registry().teams` gives the limits (`maxPerTeam`, `maxTotal`, `maxTeams`, `spawns`).
- Safe spawns: a core solver checks every worm's spawn (drop, headroom, ledge, spacing, hazards) and moves the ones that
  are not valid, on every machine alike. The result is in the log, and the watchdog digest joins the `melange.rules` Wormsign contributor.
- Oasis: `spawns.report` returns the solver's report. `level.test` takes `teams[].worms` (1 to 8) and `spawns`
  (`"safe"` or `"engine"`), and `level.test.probe` adds `spawnsReport`.

### Changed

- Erg: the generated spawn chunk in knots mode loops over the consecutive WORM knots a level has (up to 16), and teams
  mode uses WORM8 to WORM15 as spares. A level with exactly WORM0 to WORM7 gets the same chunk as before.
- `mlg.rules.applied` carries a fourth field, the teams hash, when the rules have a `teams` member.

### Fixed

- Wormpot Specialist Worms with 7 or 8 worms per team: the mode's 6x6 role table raised "attempt to compare number with
  nil" at 7 and 8 and ended the level's Initialise. A match with a count over 6 now makes it see 6 (the extra worms get
  no extra role).

### Known limitations

- At most 16 worms per match; a larger total is cut down deterministically (the largest team loses one at a time, ties
  to the highest team number) and shown in the preview and the log.
- The team index is the start order. Online the game deals it when the match starts, so a lobby cannot tell which
  player will be team 1.
- Water that rises later in the match is not considered by the spawn solver.

## 0.18.0

Match rules agreed in the lobby (game modes and match settings from mods), an MCP server and an in-game AI prompt,
public data feeds for client mods, audio-only media and music search, and the sim tools for Sandtide 1.1.

### Sandtide sim APIs

- Sim event `sim.anchorInput` (`fn(name, slot, input, tick)`): an anchored worm's swallowed jump, backflip or walk
  press (`"jump"`, `"backflip"`, `"forward"`, `"back"`), and its fire press (`"fire"`, passed on to the engine: the
  worm attacks), raised at the next sim tick on every machine alike. The presses join the `melange.wormanchor` hash
  once a match has one.
- `wum.sim.endTurn()`: a sim script ends the turn in play now, the way its timer running out does (`Timer.EndTurn`
  then `Timer.TurnTimedOut`, in the current tick on every machine). Refused with `nil, "no turn"` during the intro,
  between turns, after the shot or a second time in a turn, and with `"in hit"` inside a melee hit. A `holdTurn`
  armed in the same tick holds the next turn start as usual. New Wormsign contributor `melange.endturn`.
- `worm:damage(points[, {show = true}])` in sim scripts: takes health from a worm at once, never below 1, with the game's own label, team-bar refresh and (with `show`) floating number. It never ends the turn. Refused for drowning and dying worms and inside a melee hit. Hashed as `melange.wormdamage`.
- `worm:moveScale([walk[, jump]])`: one worm walks slower (`walk` 0.1 to 1 times the walk speed) and jumps lower and
  shorter (`jump` 0.1 to 1 times the height and length of jumps and flips) until the match ends. Hashed as
  `melange.wormmove`.
- `wum.render.wormStump(slot, {tail = true, cut, frames})`: a worm drawn without its tail, closed by a flat cap at the cut. It is its own channel (one mod per slot and part), applied after any `wormPose`, so it stays on a worm another mod poses. `wum.render.wormBones(slot).tailCut` is the cap's centre and `wum.render.wormPoseCaps().stump` says whether it works.

### Rules

- The rules document `melange-rules-1` (docs/rules.md): validation with a path and a code for every problem, resolution
  against the chosen mode's game style, canonical JSON, a SHA-256 `rulesHash` and its 16-digit `hash16`, and a 24 KB cap.
- spice.json `modes` and `matchSettings` (docs/spice.md): a mod declares game modes (base style, locked fields, featured
  fields, presets, an optional card) and host-decided match settings (int, bool or enum; integers within 2^24). Melange
  0.17 and older ignore both. Built-in styles are listed as `vanilla/<style>`, mod styles as `scheme/<style>`, and
  Melange.log lists every mode when the mods change.
- `permissions.rules` (`none` or `edit`) and `permissions.modSettings`, shown on the Mods page.
- `[Rules] Dir`: where the host's rules draft is kept across launches (default `Documents\Melange\rules`).
- Rules are applied at every match VM creation, before the level reads its style. `Name`, every scheme field and the
  58 weapons' ammo, crate weight and delay are written into `GM.SchemeData`, on private copies of the weapon objects,
  and put back after the match (docs/rules.md, "Applying the rules"). Offline, the document freezes at the local start.
  Melange.log and the session log (`rules.applied`) record the hash, the changes and a pointer-free scheme fnv.
  `[Rules] Enabled=0` turns the Rules module off.
- Online lobbies agree on the rules (docs/rules.md, "The lobby agreement"): the lobby owner publishes its rules as lobby
  data, every member checks the hash, validates them and acks, and the owner's start is held until every member acked
  the current document (a member without Melange 0.18, with `[Rules] Enabled=0` or with an error is named in the lobby
  banner). Every machine freezes the agreed document as the match leaves the lobby, reports what it applied, and the host
  compares: a mismatch is logged and bundled by Wormsign. A new owner key, `mlg.rules.status`, says whether the host is
  drafting rules or has a proposal.
- `wum.rules` for client mods (docs/lua-api.md): the registry of modes, match settings and game style fields; the
  host's draft with a revision (`setDraft` with `baseRev` reports a `conflict` instead of overwriting); `validate`,
  `resolve`, `diff` and a deterministic plain-text `explain`; the lobby's agreement and start hold; the frozen
  `match()` and the calling mod's `setting(key)`; `setStatus`; presets (`<[Rules] Dir>\presets`, at most 200,
  slugged names, an invalid file is listed with its errors); the JSON Schema; and the event `melange.rules`. Writing
  needs `permissions.rules = "edit"` and, in a lobby, being the owner (`not-host` otherwise).
- `wum.config.getFor` and `setFor` read and write another mod's player settings (`permissions.modSettings`), with the
  same checks as the Mods page. Sim scripts read the host's match settings with `wum.sim.setting(key)` and
  `wum.sim.settings()` (the frozen document, else the declared defaults), and `wum.sim.mode()` and
  `wum.sim.rulesHash()` say which rules are active.
- Wormsign records the applied rules in `SETP` (`rules`, `rulesHash`, `rulesFnv`) and the replay player applies them at
  its match VM creation; a build that cannot apply rules refuses such a recording and says why. The new contributor
  `melange.rules` hashes the document and the dereferencing scheme fnv (tick 1, each turn start) (docs/wormsign.md).
- `wum.rules.weapons()`: the 58 weapon entries with the name the game shows now (weaponText renames included), help,
  tags, panel cell, clones and a style's ammo, crate and delay; `wum.draw.weaponIcon` draws a weapon's panel icon (mod
  replacements and clone icons included, initials while loading or when there is none) in the frontend, lobby and
  match; `wum.rules.cardTexture(modeId)` loads a mode's card for the calling mod.
- `wum.json.encode`, `wum.json.decode`, `wum.json.null`, `wum.json.array` and `wum.json.object`: JSON for client mods, with exact integers, UTF-8 checks, nesting at most 64 and text at most 4 MB.
- Oasis RPC `rules.schema`, `rules.get`, `rules.validate`, `rules.set` and `rules.presets.list/get/save/delete`, and the
  `rules` channel (docs/oasis.md): the harness and the MCP read and set the host's draft, and mods see the change as
  `melange.rules` `{type = "external", source}`.

### AI/MCP

- An MCP tool registry. A client mod declares tools in `spice.json` (`"mcp": {"tools": "mcp/tools.json", "instructions": "mcp/instructions.md"}`) and binds them with `wum.web.tool(name, fn)`; core modules add tools with `melange::mcp::AddTool`. A bad `tools.json` is an error on the Mods page and turns that mod's tools off, the mod still loads.
- Oasis `mcp.tools` (tools with schemas, annotations and `available`/`why` by phase) and `mcp.call`, with the `mcp` channel (`{rev}` on every change). Mutating tools are refused with `[Oasis] ReadOnly=1`. Melange.exe answers both as unavailable.
- `Melange.exe --mcp [--url|--url-file|--game <dir>] [--list-tools]`: an MCP server on stdio for Claude Code and other MCP clients. It finds the running game by its Oasis URL file (the per-game `Melange\oasis_url.txt` first), lists and calls the tools of the mods in `[AI] ToolMods`, reconnects after a game restart and sends `tools/list_changed`; it forwards nothing but `mcp.tools` and `mcp.call`. See docs/mcp.md. erg-mcp now prefers `<MELANGE_GAME_DIR>\Melange\oasis_url.txt` over the shared Documents copy.
- `[AI] ToolMods` (default `landsraad`) lists the mods whose tools MCP clients and AI jobs may see. `[Testing] Enabled` (default `0`) gates the core `test_*` tools.
- `wum.ai.requestKey()`: a modal drawn by Melange (never Lua) for an Anthropic API key, stored encrypted as `[AI] ApiKey`, with the event `melange.ai {type = "key"}`; and Melange.exe Settings > AI (Claude Code found and its version, key set or not with Save, Test and Clear, the model). The launcher methods are `ai.status`, `ai.setKey`, `ai.clearKey` and `ai.testKey` (a free `GET /v1/models`); the key is written with the game closed only.
- `wum.ai` (`status`, `ask`, `cancel`, `connectInfo`, `registerClaude`) and the `melange.ai` event, for mods in `[AI] ToolMods`: the in-game prompt. A job runs the player's own Claude Code (`claude -p`, found in `%USERPROFILE%\.local\bin`, then `PATH`, then `[AI] ClaudePath`) without a window in a Windows job object, in an empty folder, with built-in tools off and `Melange.exe --mcp --job <id>` as its only MCP server; cancel, the timeout and the game exiting end claude and its child. `ask` needs a click, is refused in a match and for a lobby's non-host, and one job runs per PC. Events (`started`, a `step` per tool call, `done` with the text and the cost, `error` with a reason) go to the asking mod only. `[AI]` keys: `Backend`, `Model` (`claude-opus-5-5`), `Effort` (`medium`), `ClaudePath`, `MaxTurns`, `MaxBudgetUSD`, `TimeoutSec`.
- The Messages API backend for `wum.ai`: with no Claude Code (or `[AI] Backend=api`), a job runs on the player's own Anthropic API key (`[AI] ApiKey`), with Melange driving the tool loop over HTTPS to `api.anthropic.com` (`anthropic-version: 2026-10-21`, refusal fallbacks on, prompt caching, effort from `[AI] Effort`, strict tool schemas where they qualify). Tools run in the game directly. The key goes only into the request header. The job stops at `[AI] MaxBudgetUSD` (usage at the model's price) or `[AI] MaxTurns`; a 429 waits for its `retry-after` once, a 5xx or 529 is retried once, a cut-off answer is retried once asking for a shorter one, and a refusal ends the job with its category. `wum.ai.status().backend` can be `"api"`; `ask` can return `"no-key"`.
- Core test tools for MCP clients, only with `[Testing] Enabled=1`: `test_state` (match state, whose turn it is, a per-turn digest to compare peers), `test_select_weapon`, `test_fire`, `test_skip_turn`, `test_shot` (the game's view as an image) and `test_quit_now` (ends the process without writing the save). In a network match they act only on the machine whose turn it is, through the panel's and the keys' own messages (docs/mcp.md).

### Net feeds and HUD batch

- spice.json `network.sources`: a `client-only` mod lists the public data sources it fetches from, by id from Melange's reviewed source registry (`src/netfeed/sources.json`, 22 sources a mod may declare plus 3 internal ones). A mod never names a host; an unknown id is dropped with a warning, an internal id or a `content` mod with `network` does not load.
- Network consent: enabling such a mod opens a consent modal that lists every source and its host and says the hosts see the player's IP address. Allow or Keep offline is kept per mod and asked again when the authors or the source list change. High-risk sources are separate checkboxes, off by default (`[NetFeeds] Allow.<id>`). The overlay's Thumper/Network panel shows the answers.
- `wum.net.available()`, the `[NetFeeds]` ini section, and the `melange.net` consent event.
- `wum.net.sources()`, `fetch()`, `cancel()` and `stats()`: Melange fetches for the mod on two worker threads (one request in flight per host, a rate per source shared by every mod, 16 waiting requests per mod, no redirects, gzip, 20 s limit) and hands the answer to the mod's callback decoded (`json`, `csv`, or `rss` for RSS and Atom feeds) within `[NetFeeds] ConvertMsPerFrame` per frame. Answers are cached in memory and under `%LOCALAPPDATA%\Melange\netcache` (`CacheMB`); a copy younger than 24 h stands in when the source fails; 429/503 honour Retry-After and 403/451 rest the source 10 minutes (`melange.net` source events). In a match, `MatchKBps` paces requests and low-priority ones wait out this machine's turns. One `Melange.log` line per answer, never with a key.
- `wum.net.pasteKey(source)`, `clearKey(source)`, `setContact("sec")` and `openLink(linkId)`: each needs a click on one of the mod's regions. pasteKey takes the first key of the source's shape from the clipboard and stores it encrypted (`[NetKeys] <source>=dpapi:...`, masked in `ini.get`, never in a log or an export); the mod gets only a hint (the last four characters) and core adds the key when it sends the request. setContact opens a Melange entry window for the SEC contact (`[NetFeeds] SecContact`, encrypted, sent only to sec.gov; without it the SEC sources say needs-contact). openLink opens an https link that Melange itself handed out this session in the default browser.
- `netfeed::FetchInternal` for Melange's own callers of the internal sources (Holo's search).
- The Store: an index entry's `versions[].network` shows "Fetches public data from: ..." in the install confirm and a `[network]` badge in the list and the version list; the Mods page shows `[network]` for a mod that declares sources. `docs/net-sources.json` publishes the sources a mod may declare (generated by `scripts/gen_net_sources.py`, `--check` in CI).
- `wum.draw.hudPolyline`, `wum.draw.hudSegments`, `wum.draw.hudRects` and `wum.draw.hudTris`: batched HUD shapes for charts and grids. Each call is one HUD primitive drawn with one `glDrawArrays`, at the `hud` and `screen` stages and inside `hudClip`. Polylines get round, miter (limit 4) or bevel joins, round or butt caps, a 1 px anti-aliasing feather, `closed` and an outline drawn under the stroke. Rects take a colour per rect and an inner outline, and tris take an `0xRRGGBBAA` per vertex or one colour. A mod may expand 262144 vertices per frame (a call past that returns false). Bad arguments raise and non-finite points are skipped. Unchanged geometry is reused from earlier frames.
- `wum.render.timing().gpuMs.screen` (and `gltrace.gpu` and the trace panel): the GPU time of what the `screen` draw
  stage's callbacks queued. The swap-to-swap `frame` region also counts the GPU waiting while those callbacks run, so
  a mod's Lua time showed up there as GPU time.

### Media

- `wum.media.classify(text, {audio = true})` also accepts SoundCloud, Bandcamp, archive.org and Jamendo links and `radio:<uuid>` station ids, with their canonical forms. Without the option it answers exactly as in 0.17.
- The media helper protocol is 2. Melange still uses a protocol 1 helper (media pack v1).
- `wum.media.open{audioOnly = true}`: a player with no picture (no frame section or texture), which can also play one
  SoundCloud, Bandcamp, Jamendo or archive.org track or a `radio:<uuid>` station; `p:state()` adds `audioOnly`, `kind`
  and `icyTitle` (the station's now-playing line). With media pack v1 it answers `"pack-update"`.
- `wum.media.resolve` also lists SoundCloud sets, Bandcamp and Jamendo albums and archive.org items (up to 50 tracks),
  and its items may carry `artist` and `live`.
  An archive.org track is the most streamable of its formats (VBR MP3, then Ogg or Opus, M4A, FLAC): a FLAC original
  started mid-track took 12 to 30 s to play from archive.org.
- Media helper protocol 2: per-site yt-dlp extractors for every item, radio streams with a protocol whitelist and a
  15 s network timeout, the `icy-title` property and a YouTube search for `wum.media.search`. New `[Media]
  AllowHttpRadio` (default 1).
- A mod may hold two `wum.media` players, at most one of them with a picture (a video and music at once). Each
  player's events carry `player` (its `p:id()`).
- `p:video(on)` switches a player's picture on or off at its current time (`"busy"` while the other player has it).
- `p:follow(st)` without a host id (or with the caller's own SteamID) follows this machine's own clock.
- `wum.media.pack()` adds `proto` (the helper's protocol) and `features` (`audio`, `sources`, `search`, `radio`).
- Media pack upgrade (media-v2, protocol 2): while only media-v1 is installed it keeps running and `wum.media.pack()`
  reports `updateAvailable = true` (`updateError` after a failed upgrade); `wum.media.install()` then copies the
  unchanged `libmpv-2.dll` and `deno.exe` from the old folder (re-hashed) and downloads only the small helper zip
  (`media-v2-helper.zip`, about 4 MB instead of 84 MB), falling back to the whole pack if they differ. The release
  workflow builds both zips and never marks either one latest.
- `wum.media.search(opts, fn)`: music search over YouTube (through the media helper), the Radio Browser directory, archive.org and Jamendo. At most 30 items, cached for 10 minutes, 2 in flight and one per second per source per mod; every item's `url` is one `classify{audio = true}` accepts. Radio, archive and Jamendo run on the netfeed internal sources (no media pack needed). New `[Media]` keys `AllowSearch` (default 1), `JamendoClientId` and `SearchTimeoutMs` (default 15000).
- `radio:<uuid>` players find their stream from the Radio Browser directory (the core resolves it, checks it and counts one click per station per session); `wum.media.pack().features.radio` is true.
- netfeed accepts a repeated list key such as archive.org's `fl[]` (with different values).
- `wum.audio.music.suppress(on, {level = 0..1})` ducks the game music (its FMOD category and the MusicSystem) to a fraction of the player's volume instead of muting it; the lowest level any mod asks wins and 0 silences. The saved music volume is never written.

### Secrets

- Secret `Melange.ini` values (the Deep Desert grant salt now, and the API keys and contact addresses that later features add) are kept as `dpapi:<base64>`, encrypted for your Windows user. A plain value is still read. The Oasis Settings page shows `********` for them, and the settings editor can set or clear one but never shows it back.
- Anything that looks like an Anthropic key (`sk-ant-...`) or a `dpapi:` value is masked as `********` in `Melange.log`, in the session log and in every log export, from the game and from Melange.exe.
- A secure-entry box in the overlay (title, label, a check of what you type, Save, Clear and Cancel) for entering a key. What you type goes straight to the encrypted setting and never to a mod. `secrets.debug` opens it as a test.

### Changed

- `[Oasis] MaxClients` now defaults to 6.
- The game also writes the Oasis launch URL to `Melange\oasis_url.txt` beside `melange.asi` (the Documents copy is shared by every game on the machine), and removes it when the game exits.

### Fixed

- Wormsign refused to replay some recordings with "setup differs: scheme settings": the setup fingerprint hashed a
  padding byte of the game style that the game never initializes. The fingerprint now reads it as 0, and a recording
  made before still matches.
- Desync bundles, the replay player's `arm <name>` and the Oasis wormsign RPCs now use the replay library's folder,
  so a test instance with its own replays folder no longer writes into `Documents\Melange\replays`.

### Known limitations

- A LocalNet recording (or any recording that ran an agreed online sim fix such as `FixDrumFuse`, listed under
  `fixes` in its `HEAD`) cannot be replayed: replays run offline, without the fix, and arming one is refused with the
  fixes named. Compare the two peers' recordings of the match with `tools/wsr` instead.

## 0.17.0

The game's own team voices for client mods: play, cut and remix a team's speech lines, read from the player's install
(Melange ships none of it).

### Added

- `wum.audio.voice.lines(bank)` and `wum.audio.voice.load(bank, line)`: list and decode the lines of a speech bank
  (`Data/Audio/PC/vo*.fsb`, MPEG or 16-bit PCM, through minimp3). A loaded line is an ordinary sound handle.
- `wum.game.worms()` and `wum.game.teams()` entries carry `voice`, the speech bank the game speaks a worm (or a team)
  with. In a match the team's own field is empty, so use the worm's.
- `wum.audio.cut(handle, from, len[, fade])`: a new sound from part of another, faded at both ends.
- `wum.audio.unload(handle)`: free one sound; voices already playing it finish.
- `wum.audio.set(voice, opts)`: change a playing voice's `volume` and `pitch`.

## 0.16.0

Tools for a digging, executing melee weapon (the Kindjal Grave Spade). Every sim effect is deterministic and hashed
by Wormsign.

### Added

- `wum.sim.carve` and `wum.sim.carveLine`: remove land without an explosion (no damage, no impulse); water, PERM
  frames and indestructible levels are never carved. A fixed budget (4 calls a tick, 900 spheres a turn), hashed as
  `melange.land`. The client hears every change as `Land.NewShape`.
- `worm:kill{explode, grave, throes}`: the engine's own death at once (throes up to 10 s); `sim.wormKilled` when the
  worm unspawns. `worm:aim()`: the aim pitch and direction. Hashed as `melange.wormkill`.
- `wum.sim.melee`: claim a vanilla melee weapon, gate its fire into "dig" (swallowed, the turn goes on) or "strike",
  hear press, release, strike, hit and done, `reach()` and `strike()`, and cancel or override a hit. Hashed as
  `melange.melee`.
- `wum.render.wormPose`, `wormCopy`, `wormBones`, `wormPoseStatus`, `wormPoseCaps`: render-only worm poses on the
  CPU-skinned build #1077. Lay a worm down or carry it (`body`), hold the game's animation clips and pose sliders,
  put its hands on world points, cut its head to a stump and draw the severed head.
- `wum.render.hideHud(frames)`: leave the engine's HUD out of the picture for a cut-scene.
- `wum.game.worms()` entries carry `aim` (the aim pitch) and `clone` (the held weapon clone).
- Weapon clones of the Bat, told apart from it by `wum.sim.melee`. A fourth clone may take cell 41 when declared
  with `"replaces": "kUtilityBinoculars"`; the Binoculars leave the panel for that match.

### Fixed

- Online, a `wum.sim.holdTurn` released sooner than about 5 s froze the match: the spectator's sim stopped at the
  start of the hold. Spectators now run through a hold to their own turn start.

Every player needs the same Melange: the three new Wormsign contributors differ from 0.15 at tick 0.

### Fixed

- Melange.ini is read from the disk once and then served from memory (a watcher thread drops the copy when the file
  changes). Mods re-read their settings twice a second from Lua, and on a busy machine closing the ini could stall the
  game's main thread for 8 seconds (an online match dropped).

## 0.15.0

Erg: spawn areas dealt per match, map packs that pin their time of day and name
their own picture, sea materials and a level haze; and the map builder (erg-mcp) grown by a second map, Dustcrown
(Foldspace's map 2, built in `tools/erg-mcp/bench/dustcrown`).

### Added

- Erg: **areas dealt per match** (`spawns.mode` `areas`). A level names spawn areas in groups with a deal pattern and
  opposite pairs; each match deals the teams onto areas from its seed, the same on every peer and in a replay
  (see [docs/erg.md](docs/erg.md)). The Erg panel edits them (Level settings, Spawn mode "Areas dealt per match"). A
  pack that uses it declares `"melange": {"range": ">=0.15.0"}`; the Erg export writes that range by itself.
- Map packs: a level's `spice.json` entry may pin its time of day in every match (`"timeOfDay"`: `DAY`, `EVENING`,
  `NIGHT` or `level`; Versus picks one at random otherwise) and name its picture for the game's map lists (`"image"`, a
  PNG in the pack, shown instead of the picture of the map it was built on). See [docs/spice.md](docs/spice.md).
- Sea materials: a level's script sets `wum.level.water{Sea = {r, g, b, opacity}, SeaKeep = {reflection, foam}}` and
  client mods hear `melange.level.sea`, so a graphics mod that replaces the water shader can draw a sea of sand or lava
  (Sunstone 2.4 does). Render state only.
- Level haze: `wum.level.water{Haze = {r, g, b, amount}, HazeRange = {start, distance}}` and the event
  `melange.level.haze`, so a graphics mod's distance haze takes the level's colour instead of the sky's blue (a sand
  sea no longer runs out into a pale blue ring; Sunstone 2.4 honours it). Render state only.
- Erg Test loads a project's own mesh banks (`<projects>\<project>\meshes\*.xom`, and `level.test {meshBanks}`), so
  a map's detail meshes draw in a Test as they do from its installed pack.
- Erg, for test tools: `level.test {level}` starts an **installed pack level** in a Quick Game (its built files, mesh
  banks and pinned time of day, as from the menus), and `level.test {scheme: {name, fields}}` sets the match's game
  style in `GM.SchemeData` before the level's set-up reads it, so a plugin that keys on the style (Sandtide's Sandworms)
  plays in a Test. `level.test.lua` runs engine Lua in the match VM at a sim tick and `level.test.placeWorm` stands a
  worm at a point, in a Test only. `level.materials {colors: true}` also answers the colour of the texture a material's
  sides draw (`sideColors`): a cliff of `grass01` is rock.
- `input.drive` (the test tools' drive) holds the utilities' own inputs (`Input.FireUtil`, a jetpack's thrust, the
  `Input.Jetpack.*` and turn inputs), the girder's (`Girder.Move.Forward`, `Girder.Raise`, `Girder.Place`, ...) and a
  hand-flown camera's (`Camera.Forward`, ...), which the keys post in those control groups.
- `build.ps1 -Out <name>` builds into `build\<Config>-<name>` and `dist-<name>\`, so a second (private) build never
  replaces `dist\`.

### Map builder (erg-mcp)

Every new feature is additive or off by default: the Caldera bench still builds byte for byte, and older projects open
as before ([docs/erg-mcp.md](docs/erg-mcp.md)).

- Solids: `build_compound` (stepped and tiered blocks, shape bands with `fromY`/`toY`), `build_mesa` (terraced mesas
  with `ledgeAt`, a `cap` dome, erosion, treads, bedded strata, gullies and `onSkin`), `build_outcrop`,
  `build_boulder_field`; tower roofs, material bands and trim on `build_castle`, `build_wall`, `build_tower`,
  `build_keep` and `build_compound`; `gates[].jambBevel`, splayed jambs and tunnel caps; `coreMaterial` on the
  structure tools (what a crater shows).
- Terrain: `dunes()` and `ridged()` height expressions, `crestMaterial` and `troughMaterial` on `heightfield_drape`
  with blended edges (`blend`) and `craterSlope`, `avoidBand` and `floorLattice`, `maskLets`, a coast rim,
  `fillBasins`, pit fill, and `edge.soft` on material rules.
- Look: `set_water_look` presets (sand, lava, murk) with the sea material, the level haze and `opaque`;
  `tint_landscape` for the Arabian theme (tiles A01-A64), `colorSpace: "srgb"`, `carrier: "theme"`, a tint preview in
  the renders and a shade fit in the look grade (`game_material_shots {faces}`, `tint_landscape {grade}`);
  `set_level_look` and `set_level_thumbnail` (and `export`'s `timeOfDay` and `thumbnail`); `set_level_camera`;
  `render_view {waterLook, gameMatch, sideTextures}`.
- Detail meshes: `build_rock_bank` (a seeded rock mesh library shipped as one mod mesh bank: hull boulders, strata,
  scree, and a smooth `lathe` kind for domes, onions, spires and drums; `preview`), `place_mod_mesh {rotUnits}`
  (`"radians"`, the default, or `"degrees"`), a mesh-bank lint, one prop search for the detail checks.
- Checks: `check_height_line`, `check_tool_reach` (jetpack, rope and girder reach from the spawn areas; the jetpack's
  measured in the game), `check_pits` (shore perches, filters, enclosed rooms, `fix`), `check_holes` along a walk,
  `check_exposed_core`, `check_crater_traps`, `check_sea_opacity`, `describe_dunes`, `lint_scatter_stairs`,
  `describe_level` `landBounds`, and a warning at `connect` and `open_project` when the Melange served or installed is
  older than the project needs. The export gate raises a pack's Melange range for the features it uses.
- Spawns: `place_spawn_knots {mode: "areas"}` places named areas of knots with a deal pattern and opposite pairs.
- Test harness: `game_give_weapons`, `game_park_worm`, `game_air_strike`, `game_ground_scan`, `game_end_turns`,
  `game_use_tool` (jetpack, rope by a solved angle, girder), `game_crater_look`, `game_line_clearance`,
  `game_start_versus` (the Versus menus), `game_localnet_match` (two peers' spawn deals compared),
  `push_project_to_game`, `prune_evidence`.
- `tools/erg-mcp/bench/gate.ps1`: every check a builder change must pass in one command, with the Caldera bench rebuilt
  and compared byte for byte.

### Changed

- `level.build` on a pack that needs a newer Melange says so (`needs Melange >=X and this is Melange Y`) instead of
  `declares no valid levels`.

## 0.14.1

In-game Spotify setup with a built-in Client ID.

- Spotify setup in the game: release builds include a built-in Spotify app, so signing in is one click for the
  accounts that app allows (Spotify's Development mode lets an app have only a few users). Everyone else sets up their
  own free app from the mod's UI: `wum.spotify.setup()`, `setClientId()`, `pasteClientId()`, `copy("redirectUri")` and
  `openDashboard()`; the Client ID is kept in `%LOCALAPPDATA%\Melange\spotify\client.json`, no `Melange.ini` editing.
  `[Spotify] ClientId` stays as an override.
- Sign-in: the browser page now waits for the sign-in to finish and says whether it worked, in a styled
  self-contained page; the game comes back to the foreground by itself (`[Spotify] ReturnToGame`). `connect()` during a
  mod's own open sign-in opens the page again; `cancel()` ends a sign-in without signing out.
- New status/callback error `"not-allowlisted"` when Spotify refuses an account that is not registered on the app
  (heuristic on Spotify's 403 text); `status()` and the `melange.spotify` event gain `app`.
- Any Spotify Connect device: `wum.spotify.transfer{deviceId, play}` moves playback; `devices()` items gain `private`
  and `supportsVolume`.
- Build: CMake cache variable `MELANGE_SPOTIFY_CLIENT_ID` (`build.ps1 -SpotifyClientId` or env
  `MELANGE_SPOTIFY_CLIENT_ID`; the release workflow passes the repository variable `SPOTIFY_CLIENT_ID`).

## 0.14.0

Map making: an AI-driven builder for Erg (erg-mcp), map packs that build themselves, and engine fixes that make large
Erg maps such as Caldera (the Foldspace plugin) play right.

### Added

- `Melange.exe` builds map packs by itself: at start, after the Store installs or updates a plugin, after one is switched
  on and at *Launch game*, every enabled pack whose maps ship as source and are not built (or are out of date) is built
  with the same `level.build` as Erg's *Build* button. A stamp in `Mods\<id>\.ergbuild.json` (outside the assets, so the
  multiplayer content hash is unchanged) records what it was built from, so a second start builds nothing. A status line
  shows progress and a launch waits for the builds; a failed pack stays not built with its error on the Plugins page.
  `[Erg] AutoBuildMaps=0` turns it off. See docs/erg.md.
- Melange.exe: the dead *Oasis tools* link now works, and a new *Map editor (Erg)* button and a *Make a map* card on Home
  open Oasis or the Erg map editor in the default browser (`launcher.openOasis`). In the game's overlay, *Oasis > Map
  editor (Erg)* and an *Open map editor* button in the Oasis panel do the same.
- Erg's mine factory has settings (Properties tab, `factory` in the scene and patch): its target and idle turns (the
  game's `kMineFactoryData`, for that map's matches only), the scheme's start mines on or off, a launch height and radius,
  up to 8 launchers, and a `throw` (erg-mcp) that lobs each mine out to a landing band, ring or set of targets, away from
  the sea and from walking corridors, with a volley cap. Melange lands thrown mines itself with the game's land sweep, so
  they rest on whatever they hit, and hands a held mine the rising sea covers to the engine's own drowning.
- Level scripts and sim mods: `wum.sim.turn()`, `wum.sim.round()`, `wum.sim.waterSchedule{...}`, `wum.sim.announce(text[,
  seconds])` (an on-screen message, drawn only; module `[SimAnnounce]`) and `wum.level.water{...}` (the theme's water look
  and the land's light for a level's matches). `wum.game.turn().index` and `melange.turn` no longer run one behind
  `sim.turnStarted` when the first turn starts in the frame the match's VM appears.
- Testing a map: the Test probe logs each worm's start and each death with its likely cause (`levels/test.spawns`,
  `levels/test.death`, `level.test.probe`) and follows every mine factory fire until its mines rest
  (`levels/factory.fired`). Clean-room Test (`level.test {cleanMods, postfx}`). Test-only calls for tools:
  `input.drive`, `render.camera {when: "play"}`, `render.shot {requirePlay, afterCamera}`, `render.fireShot`,
  `level.test {base, teams}`, `level.test.roundTime {hold}`, `level.test.fireFactory`, `level.test.dropMines`,
  `level.test.landRay` and `level.test.selectWeapon` (the weapon panel's weapons only). Erg's level service:
  `level.delete`, `level.list` names the projects folder, `level.materials {colors}`, and Melange.exe checks a level
  script's syntax with a stock Lua 5.0.1 parser.
- erg-mcp (`tools/erg-mcp/`, developer tool, not in the release zip): a Model Context Protocol server that lets an AI
  agent edit Erg levels with the panel's own model, undo stack and patch, over the game's Oasis server or
  `Melange.exe --serve`. Tool groups: project, inspect (height maps, renders, ground and reachability checks), terrain,
  heightfield, structures (castles, walls, towers, ramps, tunnels, bridges), place (spawns, objects, the mine factory,
  water, theme, script, export, build, test), scenery and detail (`sim_fingerprint` proves a dressing pass leaves the
  sim alone), and game tools that play and photograph a Test match. Its benchmark map, Caldera (a volcano with four
  castles, switchback trails, mine launchers and a rising sea), is a repo fixture. See docs/erg-mcp.md.

### Fixed

- Ground no longer lets bombs, mines and drops through where a base frame was removed. Frames that Erg empties stay in
  the engine's land tree as leaves with no land frame, which put the sweep's frame mask out of step (Caldera: 66
  no-ground columns at match start, Air Strike bombs through the crater floor to the sea). New module
  `[LevelLandMask]`; it acts only on pack and Test levels.
- The drawn camera no longer rests inside the land. On Caldera a Fatkins payload that drowned in the sea inside the
  hollow volcano held the game's camera inside the cone for about 8 s. New module `[LevelCamera]`: on pack and Test
  levels, when the game's eye is inside solid land or deep under the land's top (`MinDepth`), the frame is drawn from a
  camera moved out of it (in along its line of sight, or lifted over the land); roofed courts are left alone.
  Render-only: the game's camera, the match and Wormsign are untouched. Test verb `camera.lift`.
- A level with more than about 540 drawn details no longer crashes at load: `[Fixes] MeshInstances` raises the engine's
  mesh-instance pool from 550 to 2000 (build #1077 only). A map pack that needs it asks for Melange 0.14.0 or later
  (Caldera's 860 details do).
- Event bus: a `Post` handler that dropped its message and then posted another (or the reverse) no longer loses the
  drop.

### Changed

- Erg follows the engine's voxel limits: a block is 1-31 voxels a side (the game asserts on 32) and a map holds at most
  65 535 voxel cells (more crashes the game at load); saving warns, and Export, Build and Test refuse. Added blocks take a
  scale of 0.5-4 and corner offsets (sheared columns, erg-mcp's `heightfield_drape`). The patch's `trimFrame` op
  (erg-patch/2) keeps only a box of a base frame, so a wiped base gives its voxel cells back.
- `[Wormsign] Record=0` also turns replay retention off: a launch that records nothing never deletes a replay or a desync
  bundle (test launches had pruned players' recordings).
- Caldera ships its rock meshes in one bank (`caldera.Rocks.xom`, was 8): every bank a pack lists takes one of the 44
  mod mesh sections all enabled mods share, and Caldera's 8 with Kindjal's 38 left Kindjal's SlugGun and StoneDonkey
  unloaded. A map pack should ship its meshes in as few banks as it can.
- Docs: how to open Oasis and Erg; dropped the `--no-open` flag from `oasis.md`, which `Melange.exe` never accepted. The
  Oasis mock server used by the web tests accepts a socket with no `Origin` and the right `?k=` token, as the game does.

## 0.13.0

- `wum.spotify` (client mods): music from the user's own Spotify account, for watch parties such as Holo. The user signs
  in on Spotify's page in the browser (PKCE, no client secret), gated by a user click on the mod's own button like
  `wum.media.install`; the redirect is served on `127.0.0.1` only during the sign-in. A mod then lists saved tracks and
  playlists and controls playback on the user's own Spotify device through Spotify Connect (Premium). The refresh token
  is DPAPI-encrypted in `%LOCALAPPDATA%\Melange\spotify\token.bin`; no token ever reaches Lua or the log. Melange never
  pauses the music by itself: unloading a mod, closing its UI and `disconnect()` leave it playing. Presentation only:
  not available to sim scripts, not part of the content handshake, nothing reaches the match or Wormsign.
- Works with Spotify's February 2026 rules for Development-mode apps: a playlist's songs come from
  `/playlists/{id}/items`, and since Spotify no longer reports the account's plan at sign-in, `status().premium` is
  `nil` until the first playback control answer tells Melange (then `true` or `false`, with a `melange.spotify`
  event; a learned Free plan is asked again after a restart). `playback` reports `linkedFrom` when Spotify relinked
  a song for the listener's market.
- Requests that wait longer than 15 seconds behind others fail with `"timeout"` instead of waiting on, and a mod
  that keeps sending playback controls can no longer hold up the other mods' reads.
- New `[Spotify]` section: `Enabled`, `ClientId`, `RedirectPort` (8780), `RequestsPerMinute` (90). Off until `ClientId`
  is set to the Client ID of a Spotify app the user registered (see the developer guide).
- Internal: `store::fetch::Send` for requests with a method, headers and a body, which reads error bodies and
  `Retry-After` and never follows redirects.

## 0.12.2

- Fixed: the game crashed on exit (`abort()`, "resource unavailable try again") whenever the media helper had run in
  that session. Stopping the helper starts a short thread that waits for it to quit; when the game exits with the
  helper still running, Windows creates no new threads, and the error escaped the helper session's destructor. The
  helper is now ended at once in that case.

## 0.12.1

- Fixed: the media helper did not start until Melange had downloaded yt-dlp, so nothing played, not even a torrent,
  and a mod adding a magnet link waited forever for its file list. The helper now starts without yt-dlp: torrents
  play, YouTube loads fail with `"ytdlp"` (which asks for yt-dlp at once), and once yt-dlp is installed the helper
  restarts by itself when no torrent is open. When the helper cannot start, a torrent's callback now gets
  `fn({error = "helper"})` rather than nothing.
- Fixed: the yt-dlp lane stopped at the 404 of its first run, before any `media-ytdlp.json` was published.

## 0.12.0

Melange 0.12 is the platform release for the Holo watch-party plugin: video, a peer channel, and richer drawing and
input for client mods. All of it is client-side presentation; none of it reaches the simulation, the content handshake
or Wormsign.

### Added

- `wum.media` (client mods): plays YouTube videos and playlists (through yt-dlp) and torrent (magnet) videos in a
  separate 64-bit process, `holo-media.exe`, so a decoder or torrent crash can never end a match. The helper, an
  unmodified LGPL libmpv and a JavaScript runtime come as a **media pack** of about 95 MB that is downloaded once, on the
  click of a mod's own button (`wum.media.install()` needs a user click), into `Documents\Melange\media`. Every file is
  checked against hashes compiled into `melange.asi`, and the helper's signature, before each start. yt-dlp updates
  separately from a hash manifest checked against the maintainers' GPG signature, at most once a day. A player follows
  another machine's position (`p:follow`) with drift correction on the peer bus's clock. Settings: new `[Media]`
  section (`Enabled`, `AllowDownload`, `PackUrl`, `MatchDownloadKBps`, `MaxHeight`, `AudioDelayMs`, `Hwdec`, the torrent
  cache, upload cap, UPnP and port, `YtDlpUpdate`, `HelperLowIntegrity`, `CacheDir`, `AllowCustomLibmpv` and
  `CustomLibmpvPath`). See `docs/media-helper.md`. Nothing is downloaded or started until a mod asks and the user
  clicks.
- `wum.draw.media`, a `"screen"` draw stage (window pixels, after every post effect, in menus, lobby, loading screens
  and matches), `wum.draw.hudImageUV`, `wum.draw.hudNine` (nine-slice), `wum.draw.hudClip`/`hudClipEnd`, mod bitmap
  fonts (`wum.draw.font`, format `holo-font-1`) and `wum.draw.textSize`.
- `wum.input` regions, pointer mode and keyboard focus for client mods, with `melange.input.mouse`, `.wheel`, `.key`,
  `.char` and `.paste` events (`[Input] AllowModInput`). A click delivered to a mod is the user gesture that
  `wum.media.install` requires.
- `wum.lobby` (the Steam lobby as client mods see it) and `wum.peer` (a Steam P2P channel 6 between copies of the same
  client mod, with a shared clock; `[PeerBus] Enabled`).
- Music suppression for client mods: a mod can silence the game's music while it plays something (`wum.audio.music`,
  `[Audio] AllowMusicSuppress`).
- `wum.game.turn()` gains `mine`, `ai` and `phase`.
- `scripts/release.ps1` refuses to build a release when a developer media manifest (`media_dev_manifest.h`) is present.

### Changed

- `wum.game.online()` is true for the whole net session: the online lobby, its loading screens, the match and its
  results. Before 0.12 it was true only once the online match was running. A mod that needs the old meaning can test
  `wum.lobby.state().phase == "match"` or use the `online` field of `melange.match.start`.

### Fixed

- `Melange.log` no longer waits for the disk after every line. On a busy disk a burst of log lines could hold the game's
  main thread for several seconds. Lines still reach the system cache at once, so a crash or a hang loses none.

## 0.11.2

- Fixed: an oil drum could explode a tick apart on two machines and take the match out of sync ("Random's dont
  match" at the next turn-end check). A drum's fuse (`OilDrumLogicEntity`) measures from the sim clock it reads when
  the blast flags it, but between frames, when no task is pending, the game writes the raw frame time into the sim
  clock rather than a tick-aligned value, and that raw time differs from one machine to the next by each machine's
  frame timing. A drum flagged by a `Damage.Impulse` delivered off the physics step (a drum knocked by a nearby
  blast, as in a cluster of drums under an airstrike) reads that off-grid, per-machine time, so its explosion lands
  on a different tick on each machine; every random draw of the explosion and its poison cloud then diverges. During
  an online match Melange snaps the fuse stamp down to the tick grid as it is written, and re-aligns the drum's own
  update task to the grid the way a mine's already is, so the drum explodes exactly three ticks after its grid stamp
  on every machine. Offline the engine is left alone. `[NetSession] FixDrumFuse=1`.
  The fix changes the sim, so it runs only when every machine in the match runs it: each Melange player publishes the
  sim fixes it has on in its lobby member data (`mlg.fix`), the lobby owner writes the set every member shares into
  the lobby data (`mlg.fix.on`, with its own id), and each machine reads that one value once, when the match leaves
  the lobby, and keeps the decision for the match. A player without Melange, on Melange 0.11.1 or earlier, or with
  `FixDrumFuse=0` turns the fix off for everyone in that match (logged as `FixDrumFuse: off for this match` with who
  lacks it); a value left by an earlier lobby owner never counts. Recordings list the fixes that ran in their `HEAD`
  (`fixes`), and a recording that ran one is refused for replay, which runs offline without it.
- Fixed: Wormsign reported a false desync of a mod's environment digest (`mod.<id>.env`) at the tick of the mod's
  first state change, against every player whose machine was slower. A contributor over 20 µs at the 95th percentile
  was demoted to every 10 ticks, with its last hash folded into the mods hash in between; demotion is decided from one
  machine's own timing, so a demoted machine folded a stale digest into the tick where the state changed while the
  others folded the fresh one (Sandtide's 3:00 `phase 0 -> 1` at tick 9004 flagged the same player in five matches of
  one evening, with every engine component equal). Contributors are no longer demoted by default (`ContribOptions`
  `demoteEvery` is 1): a slow one is logged once as slow and stays in every tick's hash. `demoteEvery > 1` is an
  opt-in whose hazard the header and `docs/wormsign.md` spell out; the mod environment digests never use it.
- Fixed: against a peer that still demotes (Melange 0.11.1 or earlier), a mods-only mismatch where every differing
  contributor is one that exactly one side did not hash at that tick (its `COMPS` value is 0) and folded in as a stale
  value is no longer a desync. The log names each skipped contributor and who skipped it, the mods hash is not
  compared with that peer for the rest of the match (the Peers panel: "mods not compared: a contributor was skipped on
  one side at tick N"), and the engine hash still is. A contributor that differs with both sides hashing it is still
  a desync, named, with any skipped ones logged beside it. A contributor that faulted on one side (left out of that
  side's mods hash, which the hashes show) is a desync too; when several zeros on one side make a fault impossible to
  tell from a skip, the log and the panel say so.
- Fixed: a mods-only mismatch is no longer confirmed without the peer's contributor hashes. When the `COMPS` answer
  is not there after 400 ms Wormsign asks again and waits 2 s more; if it never comes, the mismatch is logged as
  unconfirmed and the mods hash is no longer compared with that peer (the panel says so): no message, no bundle.
  An engine mismatch is confirmed as before.
- Fixed: the bundle's engine correlation ("Wormsign flagged tick N; the engine's turn-end check failed at tick M")
  paired the engine's failure with the match's first flag, even a mods-only one. It now names the latest divergence
  whose engine hashes differed at or before the failed check (waiting up to 5 s for one still being confirmed), and
  says "(mods only ...)" when there was none.
- Fixed: a divergence still waiting for `COMPS` when the match ended or the peer left could write a bundle of an
  empty report after it had been dropped as not a desync.
- `diff.txt` says `(not hashed on the peer at this tick: demoted or faulted there)` instead of `0000000000000000` for
  a contributor the peer did not compute, `report.json` adds `oursComputed`/`theirsComputed` per contributor, and
  when both detail records are there `diff.txt` decodes the logic-RNG distance between the two machines
  (`# rng: ... the peer is 57 logic-RNG draws behind us`, with the tick of ours that the peer's value matches): the
  game's logic RNG is the LCG `x * 1103515245 + 12345`.

## 0.11.1

- Fixed: `wum.sim.scheme()` read the scheme's `Name` with an unprotected index, so scheme data whose read raises
  unwound through the mod's call. The read is now protected and gives `nil, "unavailable"`; its warning is logged once
  per match (it was once per session).
- Fixed: `wum.sim.worm(slot)` and `wum.sim.holdTurn(ticks)` took a numeric string (`"1"`) as a number. They take a
  number only now, and raise on a string like on any other wrong type.
- Fixed: `wum.sim.holdTurn` set up its match observer and tick hook before its refusal checks, so a refused call (not
  in a match, halted) still installed them. They are set up only for a call that passes the checks.
- The worm anchor logs, once per match, the movement utilities an anchored worm cannot fire (`kUtilityNinjaRope`,
  `kUtilityParachute`, `kUtilityJetpack` and the crate-only teleport `kMysteryTeleport`), and warns if one of them did
  not resolve.
- Docs: 0.11 adds two Wormsign contributors, `melange.wormanchor` (the anchors) and `melange.turnhold` (the turn-start
  hold), so a 0.10 peer sees "mod contributors differ" against a 0.11 peer in a match with sim mods.

## 0.11.0

- New: `wum.sim.worm(slot)` for sim scripts: `:pos()`, `:vel()`, `:alive()`, `:active()`, `:team()`, `:health()`,
  `:state()`, `:yaw()`, `:weapon()` and `:name()` read the worm's data container (the simulation's own state, the
  bytes Wormsign hashes), and `:anchor(on)` pins the worm where it stands for the rest of the match: it still takes
  turns, turns, aims and fires, but cannot walk, jump, backflip, rope, jetpack, parachute or teleport, and explosions
  damage it without moving it. It drowns like any other worm when the water rises over it, and the pin is released as
  soon as it dies or starts drowning. `:anchored()` and `:pin()` query it. Also `wum.sim.worms()` (the slots with a
  container) and `wum.sim.land()` (the land bounds). The new `WormAnchor` module holds the three engine hooks
  (`WXWormLogicEntity::Update`, `ChangeState` and the worm's input handler, build #1077) and reuses the engine's own
  nailed-worm flags; the anchor set is the Wormsign contributor `melange.wormanchor`. Sim-script calls only, so every
  machine anchors at the same tick. As the engine's nailed worm, an anchored worm's weapon panel greys out the
  weapons whose `CanBeUsedWhenTailNailed` is false (the movement utilities, melee, sheep, armour and a few more).
- New: `wum.sim.scheme()` for sim mods: the match's game style (the `Name` of `GM.SchemeData`, read through the match
  script's `QueryContainer`), so a content mod whose rules belong to one style can leave every other match alone.
- New: `wum.sim.holdTurn(ticks)`, `wum.sim.releaseTurn()` and `wum.sim.turnHold()` for sim mods: a deterministic hold
  of the next turn start, 1 to 3000 ticks (60 s). The game's `StartTurn` is deferred on every machine from the sim's
  own tick, the round clock is paused with the engine's `GameLogic.RoundTime.Pause`/`Resume` meanwhile, and the sim
  events `sim.turnHold`/`sim.turnHoldEnd`, the client events `melange.turnHold`/`melange.turnHoldEnd` and
  `melange::sim::GetTurnHold()` report it (`SimTurnHold` module; `docs/developer-guide.md`, "The turn-start hold").
  The hold state is the Wormsign contributor `melange.turnhold`; its tick hook exists only in a match that held.
  Online, `SimTurnHoldNet` repeats the turn-end `TimeSync(-1)` right before the deferred turn start runs, so the
  spectators run to their own deferred turn start instead of pausing behind the old active player's clock.
- New: `wum.render.cameraOverride(spec | nil)` for client mods: draws the frame from a camera of the mod's choosing
  (`pos`, `target`, optional `up`, `fov` and a refresh lifetime `frames`), one mod at a time. It is render-only: the
  new `MirageCamera` module swaps the render XCamera for the duration of `XOpenGLRenderManager::Render` and puts it
  back, so the logical camera Wormsign checks is never written; culling, every pass, post-FX, sprites, meshes, the
  HUD and `wum.render.worldToScreen` all see the override. `wum.render.camera()` gains `fov` and `overridden`, and
  `wum.render.gameCamera()` returns the game's own camera underneath, to blend back into it. C++:
  `melange::render::SetCameraOverride`/`ClearCameraOverride`/`CameraOverridden`/`GetGameCamera`.
- New: `wum.game.match()`: the round and turn clocks (`roundMs`, `roundMsLeft`, `turnMs`, `turnMsLeft`),
  `waterLevel`, `suddenDeath`, `turnsStarted` and the land bounds `landMin`/`landMax` (also in `gamestate::Match`).
- New: `wum.draw.mesh` for world draws, in a vertex-array form (`verts`, `idx`, `tex`, `model`, `opts`) and a handle
  form over meshes kept with `wum.draw.newMesh`/`wum.draw.freeMesh`: 8 floats per vertex (or 12 with `"pntc"` vertex
  colours), a model matrix or `{pos, yaw, scale}`, optional CPU lighting, alpha or additive blending, culling and
  x-ray, depth-tested against the scene.
- Fixed: `suddenDeath` (`wum.game.match()`, `gamestate::Match` and the Oasis match state) stayed `false` through
  sudden death: the versus script never sends `GameLogic.ActivateSuddenDeath`. It now latches on the
  `Comment.SuddenDeath` the script sends when sudden death starts.

## 0.10.0

- New: texture tags. A client-only mod can declare `"graphics": {"textureTags": "<file>.json"}` in `spice.json`: a
  table of up to 8 numbers per texture, keyed by a 64-bit digest of the texture's base level (scheme
  `gl-level0-sha256-64`, documented in `docs/spice.md`; `tools/tag_digest.py` is the reference implementation and
  computes the keys from the game's XOM files or PNGs). A GLSL replacement that declares `uniform vec4 mg_texTag[2]`
  gets the row of the texture bound on its `texture0` unit before each draw, all zeros when the texture has no tag.
  The new `MirageTexTags` module hashes the engine's texture uploads, follows deletes and name reuse and the texture
  units' bindings, and reads a texture back once if it never saw it uploaded. Tables of several mods merge, the first
  declaring mod winning a digest. Nothing is hooked without a table. The `tags.stats` verb logs how many textures and
  draws were tagged and untagged.
- New: shader textures. A GLSL replacement can sample a mod's own textures. `wum.shaders.setTexture(file, entry,
  sampler, tex)` binds a texture from the mod's `wum.draw.texture` to a sampler of the mod's own replacement (`entry`
  is a glob, `nil` unsets), and `wum.draw.texture(rel, {wrap = "repeat", filter = "linear"|"nearest", layers = n})`
  loads a PNG for it: with `layers`, a vertical strip of `n` tiles becomes one texture array (`sampler2DArray`,
  `#version 130`) with a full mip chain per layer. Linear textures are trilinear and follow `[MirageTextures]`
  anisotropy. Detect the feature with `if wum.shaders.setTexture then`.
- Fixed: a replacement's sampler with no Cg parameter now gets its own texture unit (8 to 13) and reads a neutral 1x1
  texture until one is set. Before, it silently read unit 0, the model's own texture.
- Fixed: texture tags follow `glBindMultiTextureEXT`, the call the Cg runtime uses to bind a draw's texture to a
  unit other than 0 (the landscape's tiles are bound to unit 1 that way). Before, those draws kept a stale tag.
- The GL hub has `hub::RealCaller`, so two interposers of the same GL function (texture clarity and texture tags on
  `glTexImage2D`) both see the engine's call site.

## 0.9.1

- Fixed the crash, or the "Runtime Error! ... terminate it in an unusual way" freeze, at the end of a match. The cause
  was a `std::bad_alloc` thrown by Melange when the address space of `WormsMayhem.exe` ran out: it is not
  large-address-aware, so it has 2 GB, and on one machine at 1920x1080 the game used 1282 MB at the main menu, 1319 MB
  with Melange, 1381 MB with a set of mods and about 1560 MB in a match, with the largest free block only about 186 MB
  at the menu. The exception escaped Melange's frame hook into the game, which has no handler for it, or reached a
  `noexcept` helper and ended the process through `abort()`. Melange now catches its own allocation failures at the
  frame and event dispatch and in the sim bridge (subscribing, timers, the mod log, level spawns), logs them as `out of
  memory` with the address-space state (the first three, then every thousandth), and carries on.
- The log now shows the address space (free, largest free block, used, large-address-aware or not) at startup and in
  every `CRASH` report, and warns once when the largest free block drops below 128 MB. A heavy mod set at 1080p or above
  can still exhaust the address space inside the game itself, where Melange cannot catch it.
- A crash that ended the process through `abort()`, a pure virtual call, an invalid-parameter report or `std::terminate`
  left no `CRASH` line, no minidump and no stack. Melange now logs and dumps every such path like any other crash.
  `SelfTestCrashKind` 2, 3, 4 and 5 (an allocation failure that is caught) try them on purpose.
- The background worker threads (recording close and library indexing, mod handshake hashing, the Store, the update
  check, the trace panel, the detector's bundle export and the launcher's workers) now catch and log an error instead of
  ending the game.
- New opt-in 4 GB mode (large-address-aware) for `WormsMayhem.exe`, the way out of the address-space limit described
  above. Turn it on in `Melange.exe` under *Settings › Memory* ("Use up to 4 GB of memory"), or set `[Game]
  LargeAddressAware=1` in `Melange.ini`: `Melange.exe` then sets one bit in the game's PE header (on a checked copy that
  is swapped in, only for the supported build #1077, and not while the game runs) at every launch, and clears it again
  when the setting is turned off or on Restore vanilla. It is off by default and only changes this PC. It does not
  affect multiplayer: the game-files hash that Melange shows other players ignores that bit, so patched and unpatched
  players publish the same hash (a peer on an older Melange may show the amber "Game files differ" lobby banner, and
  nothing else happens). Steam's "Verify files" restores the stock exe; the next launch from `Melange.exe` applies it
  again, and a game started straight from Steam keeps whatever state the file was left in (the log warns when
  `Melange.ini` asks for it and the exe does not have it). `Melange.log` and the system report now show whether the exe
  is large-address-aware, and the "address space low" warning says 2 GB or 4 GB accordingly.

## 0.9.0

- Fixed the mouse camera not responding (only the arrow keys worked) when Raw Input stopped arriving, for example
  after another program replaced the mouse registration. Melange now falls back to the game's own mouse input and
  registers Raw Input again every few seconds. On older versions, set `[Controls] SmoothMouse=0`.
- New `wum.audio` Lua API (client VM): `ready()`, `load(rel)`, `play(handle, {volume, pitch, pos, loop})`, `stop(voice)`
  and `stopAll()`. A mod plays its own WAV files (PCM 16-bit, mono or stereo, 8-48 kHz, up to 2 MiB each, 64 sounds
  and 16 MiB per mod) through a new `Audio` module (`[Audio] Enabled`, `Volume`, `MaxVoices`, `Near`, `Far`) built on
  XAudio2, with distance attenuation from the render camera for positional sounds. Sound is local to the player:
  nothing reaches the simulation, the wire or the content handshake. Not yet tried in the game by the author.
- `wum.sim.weapon(name):set` now accepts `u32` and `u16` fields (`NumBomblets`, `NumberOfBullets`, `LaunchDelay`, ...).
  A `u32` above 16777216 is refused, because the sim's float numbers cannot name every integer above it.
- New `weaponText` manifest field for content mods: new panel names and help text for vanilla weapons, applied through
  the same hooks as weapon clones, only inside a match that allows sim mods, and part of the content identity so
  peers with different renames do not play together. A weapon renamed by two mods refuses the later one in load order.
- New `weaponIcons` manifest field for content mods: a replacement panel icon (PNG) and/or HUD icon (`<modId>.*.tga`)
  for vanilla weapons. The panel icon is written over the weapon's own slot in the panel's icon sheet and the HUD file
  is swapped when the game loads the weapon's vanilla HUD icon, both only inside a match that allows sim mods; the
  vanilla icons come back when it ends. Part of the content identity; a weapon claimed by two mods refuses the later
  one in load order. Not yet tried in the game by the author.
- New `meshes` manifest field for content mods: mesh banks (`.xom`, built with `xomtool convert --bundle`) under the
  assets root, loaded at the main menu through the game's own graphical resource manager (new `Meshes` module,
  `[Meshes] Enabled`) so `wum.sim.weapon(name):set("WeaponGraphicsResourceID", "<modId>.<Name>")` or a clone's `set`
  can use a mod's own 3D model. Every resource name in a bank must start with `<modId>.`; a bank that fails to load
  is logged and skipped. Loading a bank and holding its mesh was tried in the game by the author; the automatic load
  and projectile meshes were not. A mod may list up to 64 banks, but the engine has only 44 free mesh sections for all
  mods together: banks past that in load order are skipped, and the log says how many before loading starts.
- New `vehicleMeshes` manifest field for content mods with a `meshes` bank: the mesh the Airstrike (`BomberHelicopter`)
  and Super Airstrike (`SuperAirstrike`) helicopters are drawn with, `"<modId>.<Name>"`. The game's two bomber graphic
  entities read their mesh name from a built-in string, which is swapped for the match and put back at its end; nothing
  in the game's code is patched. Only inside a match that allows sim mods, part of the content identity, and a vehicle
  set by two mods refuses the later one in load order. The "Bomber" plane mesh in the game's files is never drawn
  and is refused. Found in the game's code and unit-tested; not yet tried in the game by the author.

## 0.8.0

- New `wum.input` Lua API: `groups()`, `binding(message)`, `setOptions{...}` and `options()`. Mods can set the
  camera and aim Y-invert ("game", "standard" or "inverted"), apply the camera invert in the Blimp view (which the game
  skips), and scale camera and aim mouse sensitivity (0.25 to 3.0). Options are cleared when the mod unloads. They only
  change the numbers the game puts into its own mouse messages on the sending side, so they cannot affect lockstep
  netplay or Wormsign recordings.
- New `Controls` module (`[Controls] Enabled`, `SmoothMouse`, `Probe`; build #1077): `SmoothMouse` (on by default)
  reads the mouse with Raw Input and feeds the game's own mouse code, removing the aiming and camera jitter caused by
  the per-frame cursor re-centre.
- `wum.ui.hotkey` now also accepts a bare function key (`"F1"` to `"F12"`) without Ctrl, Shift or Alt.
