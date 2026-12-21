# World reads: the engine facts (Melange 0.21, core-reads)

What `wum.game.sweep`, `entities`, `ammo`, `var` and the worm states read, in build #1077 (Steam). Each fact says how
it is known: **verified** (an in-game test or a selftest against the decompilation, with the evidence) or **inferred**
(read from the decompilation only). The API is in [lua-api.md](lua-api.md#world-reads-melange-021).

## The sweep (`wum.game.sweep`, `sweepBatch`)

- `FUN_00466ae0` is the engine's parabola-against-land sweep, cdecl `(pos*, vel*, acc*, maxTicks, refine, mask,
  ignore)`: units, units/ms, units/ms², milliseconds. The stock AI calls it with up to 10000 ms (WumBot's
  `wumbot_sweep.h`). Results land in globals: hit tick `0x952cfc` (`maxTicks + 1` = no hit), time `0x952cf8` (float
  ms), point `0x952d4c`, frame `0x952ce8` (word, `0xffff` = the heightmap), start-inside `0x952c32`. **Verified**
  (0.18's `landRay` uses the same call; this task's bazooka test below).
- The sweep writes scratch globals and the landscape's broadphase mask. Melange saves and restores
  `{0x94ef8c, 4}`, `{0x952ab0, 0x78}`, `{0x952c28, 0x148}`, `{0x952f50, 0x16c}`, `{0x962698, 1}` and the 0x80 bytes at
  landscape `+0xc8` around every call, and sets the filter byte `0x952d00` to 0 for the call. **Verified side-effect
  free**: see "Evidence" (a recording made with 100k extra sweeps replays clean without them; a LocalNet pair with 20k
  sweeps per peer passes pt desync).
- **The window changes the answer.** The sweep steps along the arc in lengths scaled by the larger of the speeds at the
  start and at `maxTicks` (`0x466ae0`, `0x468490`), so a longer window samples finer. A payload passes the ms until its
  next other event (`0x576580`: the fuse, the sea plane at `Water.Level - 5`, ...). Measured: with a fixed 10000 ms, 3 of
  24 land impacts were wrong (two by over 200 units, both on the edge of one land frame the shell flew past); with the
  time to the sea, 24 of 24 were within 0.21 units. So `maxMs` left out means the time to the sea. That the window is why
  those 3 were wrong is **inferred** from the code: the two counts are from different matches, and no shell of the second
  run grazed an edge.
- Budget: 512 sweeps per frame, all mods together; `maxMs` 1..10000.

## Payload kinematics (`wum.game.entities`)

Every payload has a position getter in vtable slot 9 (`+0x24`). The three in build #1077:

| Getter | Classes | Model | Fields |
|---|---|---|---|
| `0x57df40` | the base payload (flying, homing, most) | the stored position | `+0x28` pos, `+0x34` vel (per ms) |
| `0x575d10` | Parabolic, Jumping | `p0 + v0 dt + a dt²/2`, dt = now - t0 | `+0x28` p0, `+0x34` v0, `+0x40` a, `+0x1a0` t0 (ms) |
| `0x591d40` | Walking | `p0 + v0 dt` | `+0x28` p0, `+0x34` v0, `+0x180` t0 |

The sim clock is `*(*0x96d030 + 0x38)` (ms). Melange evaluates the same model at that time, so a row's `pos` is the
engine's own answer to "where is it now". The model terms (`p0`, `v0`, `a`, `t0`) are restarted by the engine at each
bounce or leg. **Inferred** from the decompilation; the Sheep and bazooka tests below check it live.

## Objects

| Object | Class | Field | Status |
|---|---|---|---|
| crate | `CrateLogicEntity` | pos `+0x2c`; content id `+0x28` (an index into the weapon name table 0x90c920) | pos verified (0.18); content id **inferred** |
| barrel | `OilDrumLogicEntity` | pos `+0x20` | verified (0.18) |
| sentry gun | `NewSentryGunLogicEntity` | pos `+0x20` (read in its Update 0x56de80) | **inferred** |
| mine | a payload labelled `Landmine` | as payloads | verified (this task, `level.test.dropMines`) |
| utilities | `NinjaRopeUtilityLogicEntity`, `JetpackUtilityLogicEntity`, `ParachuteLogicEntity` | presence while in use | **inferred** |

## Teams and worms

- `TeamDataContainer`: `+0x6c` AlliedGroup, `+0x6e` IsAIControlled, `+0x73` IsCrateSpyActive, `+0x75` IsLocal.
- `WormDataContainer`: `+0xf0` PhysicsState (`kWPS_`: 0 Ambulatory, 1 DetectJump, 2 Ballistic, 3 Sliding, 4 Vaulting,
  5 Override, 6 Passive, 7 DeathThroes, 8 DrownFloat), `+0x10c` PoisonRate.
- Jump, backflip and fall are one engine state (Ballistic). Melange tells them apart by the take-off: Ballistic right
  after DetectJump is a jump when the velocity goes along the facing `(sin yaw, cos yaw)` and a backflip against it;
  Ballistic without DetectJump is a fall. **Inferred** rule; selftested.

- Team owner: container `+0x18` is the player key (a C string); the NetPlayer with the same name (`+0x14`, compared
  without case) and `+0x4e` IsLocal plays it, as `CurrentPlayer` 0x706432 matches it. `+0x75` is 0 for every team online
  (probe V3), so the viewer rule uses the key online.

## Ammo (`wum.game.ammo`)

`0x50d640(worm, weapon)` (cdecl) returns the worm + team + alliance count with the delays applied, what the weapon panel
shows (`-1` unlimited, `0` none or delayed). It has no side effect (m3-design B0: 6913 data values unchanged over
repeated calls). Only the inventory's ids are asked: an id past them (68, `kWeaponTerminal`) makes the engine log five
asserts. Its slot bound byte at `0x50d647` is `0x10`, or `0x20` with the 32-worm layer. Clones are named
separately with their base weapon's count.

## Honesty

No read gives crate contents outside the reading team's own Crate Spy, a mine's fuse or dud state, or a team's
inventory outside the reading team's alliance. `wum.game.var`'s allow-list refuses `Mine.*`, `Crate.*`, the inventory
containers and the wind's current value (that one is in `match().wind`, which the HUD shows).

## Evidence

`tools/playtest/scenarios/core-reads.mjs`, 2026-12-07; the leases' folders are in `testenv/.va/runs/`.

- Replays, 0.20 recording: 4252 ticks recorded by 0.20, replayed by this build with 111,600 extra sweeps
  (L-20261207-081838-f641): every tick matches but the last, where `level.test.quit` tears the match down. 0.20 replaying
  its own recording differs at that same tick (L-20261207-075310-b5bb). The sim RNG matches there too.
- Bazookas, wind, Sheep, ammo, entities: L-20261207-090834-b0b5. The wind read equals the shells' own acceleration
  (29 shells, worst relative error 7e-8).
- LocalNet pair, about 140,000 sweeps per peer over 10 fired turns, pt desync PASS: L-20261207-023718-cccc; again on the merged
  build: L-20261207-094049-64dd.
