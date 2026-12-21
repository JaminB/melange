# Hands and navigation: movement, falls, crates and the AI nav graph (re-nav)

Task re-nav of the Mentat build (AI teams). What an AI worm's "hands" can do by posted inputs, the models a planner
needs (walk, jump, flips, falls, crate pickup), and the engine's own path-node layout (AISceneGraphService).

Every item is marked **VERIFIED** (an address, a message id, a log line or a screenshot) or **OPEN** with a reason.
Inferences are marked *(inference)*. Executable: WormsMayhem.exe #1077 (the copy in melange-private/re). Game data:
the stock `WXWorm` / `Gravity` values read live on 2026-12-06 (lease L-20261206-212925-360e, testenv A, tick 0).

The main result files are kept in `tools/re-nav/evidence/`; larger logs stayed in the session scratchpad.

Units: world units (u), milliseconds, sim ticks of 20 ms. "Map units" in Erg are 20 u.

Tools: `tools/re-nav/` (see its section at the end). Evidence files are named in each section; the raw runs are
in the pt run folders `testenv/.va/runs/<lease>/`.

---

## 1. Inputs and their messages

**VERIFIED.** The worm's movement inputs are the engine's button message pairs. A key press calls the input
translation service's button poster `0x5056b0` (`thiscall(InputTranslationService* [0x95b2a4], msgId)`), which posts
the message locally offline, or sends it replicated through `0x542740` stamped for the next sim step online
(melange-private `modules/va/testinput.cpp`, header).

| Input (drive / va.press name) | Pressed / Released message | id cache (exe) |
|---|---|---|
| `Input.MoveForward` | `Input.MoveForwardPressed` / `Input.MoveForwardReleased` | `0x90fa9c` / `0x90faa0` |
| `Input.MoveBackward` | `Input.MoveBackwardPressed` / `...Released` | `0x90faa4` / `0x90faa8` |
| `Input.MoveLeft` | `Input.MoveLeftPressed` / `...Released` | `0x90faac` / `0x90fab0` |
| `Input.MoveRight` | `Input.MoveRightPressed` / `...Released` | `0x90fab4` / `0x90fab8` |
| `Input.Jump` | `Input.JumpPressed` / `Input.JumpReleased` | `0x90fa50` / `0x90fa54` |
| `Input.JumpBack` | `Input.JumpBackPressed` / `Input.JumpBackReleased` | `0x90fa58` / `0x90fa5c` |

(The id caches are the exe's statics that hold each message's runtime id; melange-private `docs/data/messages.md`.)

Posting paths (all VERIFIED in game):
- **Offline:** Controls' `input.drive {hold, ms}` (`src/input/controls.cpp`, the drive: `kDriveInputs`, and
  `kDrivePairs` for the girder and camera pairs). It posts through `0x5056b0` from the input service's tick. All the
  offline trials below used it.
- **Online:** the same poster through TestInput's `va.press Input.<Name> <ms>` (`[TestInput] Enabled=1`, private
  build), or Controls' `DriveActiveTurn` (net mode, posts only while this machine owns the turn). The replicated run is
  in section 6.
- Not used: the local-only match console `Input.*` (`0x6910e4`). Its posts are not replicated.

### How the jump inputs resolve
**VERIFIED** (the worm's input handler `0x5ac6e0`, DetectJump `0x5aefa0`, launch speeds `0x5a5d30`, and the trials of
section 2.3).
- The press state is at worm `+0x118`: 2 = the first press is still held, 0 = released, 1 = pressed again. The window at
  `+0x114` is 300 ms and counts down 20 per tick. The worm goes to state 1 (wind-up) at the press and launches (state 2)
  when the window runs out: **15 ticks after the press** in every trial.
- What the press state gives at the launch:

| Press | Direction held at the launch | Result |
|---|---|---|
| one tap of `Input.Jump` or `Input.JumpBack` | any | forward jump |
| held past the window (300 ms) | forward | forward jump (`0x5af237`; static only, not tried) |
| held past the window (300 ms) | none or back | **vertical jump** (`[0x95fb7c]`, animation 6) |
| two taps inside the window | forward | forward flip (`0x5af2c2`, animation 5; 1 trial, session 2, on a worm that had pressed JumpBack) |
| two taps inside the window | back | backflip (`0x5af1a7`, animation 4; static only, not tried) |
| two taps inside the window | none | the byte at worm `+0x159` decides: 1 = forward flip, 0 = **backflip** |

- **`Input.JumpBack` is what selects the backflip.** Its press and its release clear `+0x159` (`0x5ac6e0`, the messages
  at `0x95fd20` / `0x95fd28`); `Input.Jump` does not touch it. The byte starts at 1 (the constructor `0x5aaac0` and
  `0x5ac5c0`), and no code that sets it back within a match was found, so **it is sticky**: after one JumpBack, that
  worm's `Input.Jump` double taps are backflips too. Seen: a fresh worm's `Jump, Jump` gave 10 forward flips (session 4)
  and the same taps gave 2 backflips after JumpBack (session 7).
- **Recipe for the pilot.** Backflip: let go of the directions, `JumpBack` 60 ms, 130 ms pause, `JumpBack` 60 ms. Forward
  flip: hold `MoveForward` (or use a worm that never pressed JumpBack). Vertical jump: hold `Jump` 600 ms.
- **Directions are relative to the camera, not to the worm** (static, `0x5ab3d0` CalculateGlobalControlInput). The held
  Move inputs make a stick vector (container `+0xbc`, `+0xc0`), which the camera matrix of the service at `[0x95c370]`
  (entry `+0x28c` of the array at `+0x2a0`) turns into the world direction at container `+0x68`. A stock CPU team's worm
  (worm `+0x15a`, the team's `+0x6e`) skips that and uses the identity. So a pilot that walks must close the loop on the
  worm's position or yaw, as erg-mcp's `game_walk` does.
- A second jump path exists (`0x5af04c`: an analogue jump, whose height follows how long the key was held), behind
  `[[0x95a100]+0x9b] & 0x40`. No trial showed it.
- **Launch velocity** (`0x5a5d30`, from the data, VERIFIED to 5 digits by the sampler at the 1->2 transition). With
  `g = Gravity = -0.00025 u/ms²`:
  - forward jump: `vy = sqrt(-2 g JumpHeight)` = 0.158114, `T = -2 vy / g` = 1264.9 ms,
    `vh = JumpDistance / T` = 0.063246.
  - both flips: `vy = sqrt(-2 g FlipHeight)` = 0.2. `vh = FlipDistance / T_jump` = 0.031623, divided by the
    **jump's** flight time, not the flip's (`0x5a5f3f`). So a flip lands about 50.6 u away, not 40.
  - The velocity is `(sin yaw * vh, vy, cos yaw * vh)`: forward for a jump and a forward flip, `-vh` for a backflip.
    Measured at launch:
    - jump `(-0.04686, 0.15811, -0.04247)` at yaw -2.307;
    - backflip `(0.02343, 0.2, 0.02124)`;
    - forward flip `(-0.02343, 0.2, -0.02124)`.

---

## 2. Movement models

### 2.1 Data (VERIFIED, `nav: data` log line at tick 0)
`Gravity=-0.00025`, `Worm.Walk.Speed=0.0049`, `JumpHeight=50`, `JumpDistance=80`, `ForwardFlipHeight=80`,
`ForwardFlipDistance=40`, `BackflipHeight=80`, `BackflipDistance=40`, `VerticalJumpHeight=70`,
`SlideAngle_Default=60`, `SlideAngle_Slippy=10`, `StartSlideVel_Default=0.2`, `StopSlideVel_Default=0.06`,
`SlideFriction_Default=0.95`, `AftertouchStrength=0.1`, `AftertouchDelta=0.015`, `Worm.FallDamageRatio=100`,
`Drown.HeightOffset=7`, `TurnTime=45000`.

### 2.2 Worm physics states (VERIFIED: `wum.sim.worm(slot):state()` in every trial)
| state | meaning | seen |
|---|---|---|
| 0 | standing / walking (Ambulatory) | walk, after every landing |
| 1 | jump wind-up (15 ticks after the press) | every jump and flip |
| 2 | ballistic (flying, falling) | jumps, flips, drops, walking off an edge |
| 3 | sliding | landings on steep ground (`ny <= cos SlideAngle`) and after hard sideways impacts |
| 4 | wall / vault path (Ambulatory with a surface normal y in [-0.1, 0.8)) | walking into a 23 degree rise (2.4) |
| 5 | weapon override | (not exercised) |
| 6 | passive (not the active worm) | every inactive worm |
| 7 | dying | |
| 8 | drowning | a worm that walked into the sea |
| 9 | before the match starts *(inference)* | every worm goes 9 -> 0 at tick 2 (LocalNet) |

### 2.3 Jumps and flips: the model and the trials

**Model (no fitted parameters).** Start at the worm's position when its state goes 1 -> 2. Velocity as in section 1.
Each 20 ms tick moves along the exact parabola: the sampler's positions match `p0 + v t + g t²/2` to 0.01 u. It
lands at the first tick, while descending, whose y is at or below the ground there. Jumps land after 64 ticks on flat
ground (T = 1264.9 ms) and flips after 81. The apex is 49.99 u for a jump and 80.00 u for a flip.

**Trials (offline, DinerMight HvH Test, by posted inputs: `input.drive`):**
- **Forward jumps:** 34.
  - Session 7 (lease L-20261207-031514-316c): 11, all within **0.87-1.94 u** (3D).
  - Session 2 (lease L-20261206-214046-6810): 23, of which 22 flew free and landed within 0.22-3.22 u. The other one
    (launch tick 39795) hit a prop 14 ticks into the flight.
  - Horizontal reach 79.8-80.9 u, apex 49.99, 64 ticks in the air.
- **Backflips:** 18.
  - Session 7: 12 by `JumpBack, JumpBack`, plus 2 by `Jump, Jump` on the same worm afterwards. All 14 within
    **1.93-3.43 u**, reach 50.7-50.9 u, apex 80, 81 ticks.
  - Session 2: 4, all within 2.40-3.07 u.
- **Forward flips:** 10 in session 4 (lease L-20261206-225803-9d04), all within 2.38-3.43 u, reach 50.7-50.9 u.
- **Vertical jumps:** 2 in session 7. vy = 0.18708 = `sqrt(-2 g VerticalJumpHeight)`, apex 69.99, no horizontal motion, 76
  ticks.
- In every flip, most of the error is vertical: the model's tick lands up to 2.6 u below the ground, while the game stops
  the worm at the contact point. The horizontal error is at most 0.53 u.
- **A direction held in flight bends the arc (aftertouch).** Two jumps with `MoveForward` held from about 400 ms after the
  press landed 103.8 and 104.6 u away instead of 80.5. That also explains the session 2 flip that went 10 u too far: its
  walk was still held. The model here is for **no direction held in flight**; the aftertouch curve is not modelled (OPEN,
  not needed: the pilot lets go before the launch).

The trials ran on instance A (the first free instance; W was leased), offline, by `input.drive`.
Evidence: `jumps7.jsonl`, `session7.log`; `jumps.jsonl`, `A-session2.log`; `flips4.jsonl`.

### 2.4 Walking (VERIFIED)
- **1.225 u per tick (0.06125 u/ms) horizontally, constant while the input is held**, on flat ground and on slopes. No
  acceleration and no run-out. The step is `Worm.Walk.Speed / 0.004` (`0x5b0da0`; the 0.004 divide is in the code).
- **The slope does not change the horizontal speed.** Per-tick steps from the sampler:

| Grade of the walk | Horizontal step | Worm state | Map |
|---|---|---|---|
| +8, +10, +15 degrees | 1.21-1.23 u | 0 | DinerMight (`slope7.json`) |
| -17 degrees (down) | 1.22-1.23 u | 0 | DinerMight, Caldera |
| +28 degrees | 1.22-1.23 u | 0 | Caldera (`slope-cal.json`) |
| +33 and +49 degrees | 1.22-1.23 u after a start of about 13 ticks in state 4 | 4, then 0 | Caldera |

- **What stops a walk** (static, `0x5b0da0`):
  - the ground may step up or down by up to 5 u per tick; a bigger drop makes the worm fall (state 2);
  - a blocking surface with normal y between -0.1 and 0.8 sends it into the wall / vault path (state 4, 250 ms);
  - ground steeper than the surface's slide angle (60 degrees stock, 10 on slippery land) slides it (state 3).
- The steepest walk measured is 49 degrees. OPEN: the limit between 49 and 60 degrees was not reached in play (neither
  map gave a straight profile that steep); 60 is the static value. A planner should treat 50 degrees as safe.

### 2.5 Turning
`Input.TurnLeft` / `Input.TurnRight` are drive inputs. The turn rate was not measured (OPEN, not asked for).

---

## 3. Fall damage (VERIFIED)

**Formula** (`0x5ac3e0`, `thiscall(entity; container, vn)`):

    damage = ftol((-0.3 - vn) * Worm.FallDamageRatio) + 1      when vn < -0.3 (else 0)

- `vn` is the impact velocity along the surface normal, in u/ms. The constant -0.3 is the double at `0x85f908`.
  FallDamageRatio is 100.
- Applied through AddDamage `0x5ab7e0` type 1 at turn end. Damage to the current worm ends its turn.
- Skipped when the container's flag `0x800` is set.

**From a height:** a free fall from rest over `h` u hits at `v = sqrt(-2 g h) = sqrt(0.0005 h)`. Damage starts at
**h = 180 u**: 0.3 u/ms, 9 map units. That equals the nav service's safe fall height `+0x9c` = 180.00. Examples:
- h = 200: 2
- h = 300: 9
- h = 500: 21
- h = 800: 34

**Drops** (offline, by placing the active worm at ground + h and nudging it off with a 150 ms `Input.MoveForward`;
`falls2.json`, `falls3.json`):
- 34 drops in two sessions.
- **22 clean drops**: free fall to a standing landing on land, with the last ballistic vy within 0.012 of
  `sqrt(0.0005 hEff)` and the landing within 3 u of the landRay ground. **Every one predicted within 1 HP** (the
  model is 0 or 1 above the game).
  - Session 2: 14 clean drops, h = 180-800, damage 0-33.
  - Session 4: 8 clean drops, the held-out set, h = 240-630, damage 5-26.
- The model has no fitted parameter (the formula and FallDamageRatio are read from the exe and data), so every drop is
  a held-out prediction.
- The +0/-1 bias *(inference)*: the game's contact velocity is the tick's, slightly under the continuous `sqrt` value.
- **Excluded drops**, with reasons, are in `falls*-analysis.jsonl`. Two findings come from them:
  - **Landing on another worm takes no fall damage** (VERIFIED by positions). Three free falls (h 190, 600, 650)
    stopped 17-18 u above the ground, 7.5 u beside a standing worm (`entities.list` at the landing), with 0 damage.
    The worm's head height is about 17.8 u.
  - Drops that hit props in flight or slid (state 3) took other damage. One slid into the sea and drowned (98).

---

## 4. Crates (VERIFIED)
- **Spawn** (harness only): `GameLogic.ResetCrateParameters`, then the `Crate.*` SetData list with
  `Crate.RandomSpawnPos 1`, then `GameLogic.CreateCrate`, posted through `level.test.lua`. Crates are listed by Oasis
  `entities.list` as kind `Crate` (`CrateLogicEntity`, vtable 0x8619a0), with a `CrateGraphicEntity` alongside.
- **Pickup by walking:** worm slot 1 walked (`Input.MoveForward`, 2400 ms hold) toward a bazooka crate at
  (-825.6, 542.9, -399.8).
  - `Crate.Collected` was posted at tick 4303. At that tick the worm stood **19.37 u** from the crate's centre
    horizontally and 8.15 u below it (21.0 u in 3D). The crate entity was gone afterwards.
  - The pickup radius is therefore **about 20 u horizontally**: between 19.4 and 20.6, since the worm moves 1.225 u
    per tick. *(inference: a sphere of about 21 u against the worm's centre; one pickup measured.)*
  - Evidence: `crate1.json`, `A-session4.log`.
- **What a human sees** (static, VERIFIED): the crate's model, which depends on its **type** only. `0x5c4d10` picks the
  mesh by the crate's type (`+0x20`): 0 `Crate.Weapon`, 1 `Crate.Health`, 2 `Crate.Utility`, 3 `Crate.Target`, 4
  `Crate.Mystery`, 5 a custom mesh. The **contents** string (`+0x7c`) is drawn only by the Crate Spy label (`0x5c4450`).
  So an AI may read the type, and the contents only while its team's Crate Spy is active.
- On pickup the crate disappears and the turn goes on. `re-nav-crate-1.png` shows the moment after.
- The crate's own collision radius is 10 u times `Crate.Scale` (`0x5c5700`).
- **One pickup was measured.** Session 4 walked at 3 crates: 1 was collected, and the other two walks never came within 36 u
  of their crate (one set off on another heading, since directions follow the camera; one started on the floor above), so
  they say nothing about the radius. Most random crates (25 in session 4, all 25 in session 7) were skipped because the
  approach was not a straight, level line. An AI should reach a crate through the nav graph (section 5).

---

## 5. The nav graph: AISceneGraphService (VERIFIED)

### 5.1 Who builds it
- Service pointer `[0x959a5c]`, vtable `0x825a7c`, HandleMessage `0x4b2d10`.
- `AI.PopulatePathingNodes` (id cache `0x959aac`) is handled by `0x4b2800`. It builds the node grids from the land.
  `Land.NewShape` (cache `0x959aa4`) updates them through `0x4b21e0` after a crater.
- **It is built in a match with no CPU team.** HvH DinerMight Test, tick 0:
  - grids = 2, cell = 18.604, area = 5537866;
  - origin (-1444.28, -202, -1569.15);
  - safe fall = 180.00, jump table sizes [16, 15].

  (`NAVDUMP.info()`, `nav-diner-hvh.json`.) So core needs no trigger of its own: every peer runs the same build at
  match start, deterministically (the land is identical on every peer).
- No exe code and no `.lub` script contains the sender string. *(inference: the engine sends it by id from the match
  set-up.)*

### 5.2 Layout
- Service: grids vector `+0x60 / +0x64` (pointers), cell size `+0x6c` (`sqrt(area / N)`, at least 10), origin x `+0x78`,
  y `+0x7c`, z `+0x80`, area `+0x90`, safe fall height `+0x9c` (`0.5 * 0.09 / |g|`). Statics: "AI Path Node Start Y
  Offset" `0x959a64` (0), "Collision Step" `0x90ec0c` (20).
- Grid: float bounds min `+0x00..+0x08`, max `+0x0c..+0x14`; short cell extents x0, z0, x1, z1 at `+0x18..+0x1e`.
  - Two layers L = 0, 1 (ground and a surface over it): occupancy bytes `[g+0x2c+0x18L .. g+0x30+0x18L)`, height
    floats A `+0x5c+0x18L` and B `+0x8c+0x18L`.
  - Cell index `i = (z - z0) * (x1 - x0) - x0 + x`. The node is at world `(x * cell + ox, (A + B) / 2, z * cell + oz)`.
- Flags: 0 = clear (a node), 4 = blockage (`0x4af070`).
  - Measured on DinerMight: 0 = 6342, 1 = 24502, 2 = 232, 3 = 1598.
  - *(inference: 1 = no surface in that layer, 2 and 3 = partial / edge cells.)*
- Jump tables (`0x4af3f0`): two (forward jump, backflip).
  - Built from the `Worm.Jump.Forward` / `Worm.Jump.Backflip` vectors, Gravity and aftertouch.
  - `n` at `+0x34 / +0x38`, pointer at `+0x3c / +0x40`.
  - n x n entries of 12 bytes `{u8 descending, f32 maxDy, f32 minDy}`, index `n*j + i`.
  - Dumped raw in `nav-*.json` (`jumps`). On DinerMight the forward table peaks at maxDy 45.06 (cell offsets 3,1) and
    the flip table at 79.98 (4,1); `minDy` is -135 and -100. Caldera (cell 34.2): 8 x 8.
  - *(inference: `(i, j)` are cell offsets and maxDy is a rise the jump clears over that offset.)*
  - OPEN (not needed): maxDy is below the parabola's height at the offset's distance. At one cell: 23.66 against 35.7 on
    DinerMight, 36.74 against 48.9 on Caldera. So the margin rule (cell extent, aftertouch) is not decoded. The planner
    uses the measured model of section 2.3 instead.

### 5.3 Check: nodes on walkable land
For each clear node, a vertical landRay from h+15 to h-15. It passes when it hits land within 3 u of the node's height
with normal y >= 0.5 (`navdump.mjs`).

| Map | nodes | on land | % | evidence |
|---|---|---|---|---|
| Multi.DinerMight (HvH) | 6342 | 6203 | **97.81** | `nav-diner-hvh.json` |
| Multi.foldspace_caldera (HvH) | 3275 | 3157 | **96.40** | `nav-caldera-hvh.json` |

Caldera (lease L-20261207-002243-4386): a single grid, cell 34.178 (area 18690000), origin (-2200, -480, -2050),
`+0x70` = 20, jump tables 8 x 8 for both. The cell size, and so the table size, follows the map's area.

The failures are cells whose mean height (A + B) / 2 sits off a sloped or stepped surface. The median miss is 5.1 u on
DinerMight and 4.4 u on Caldera. Only one failure per map is a wall (normal y < 0.5).
- DinerMight: layer 1, 79 of 5504; layer 2, 60 of 838.
- Caldera: layer 1, 118 of 3194; layer 2, 0 of 81.

A planner should take the ground height from a landRay at the node, not (A + B) / 2.

---

## 6. LocalNet: the replicated inputs (VERIFIED)
Pair A (host) + B (join), lease L-20261207-055506-14a0, 2026-12-07. In each of 4 turns (2 per machine) the turn's owner
posted with TestInput's `va.press`: `MoveForward` 1500 ms, `Jump` 80 ms, `JumpBack` 60 ms twice (120 ms apart), then
`MoveBackward` 400 ms.

- **`pt desync` PASS:** 12022 and 12048 ticks compared, 0 diverged; no abort or turn-end validation error. The save was
  unchanged.
- **The nav sampler's 1118 lines are identical on both machines**, so every walk, jump and flip ran on both.
- All 4 worms walked, jumped (launch velocity as modelled) and **backflipped** (4 of 4; reach 50.6 u; 0.01-4.1 u from the
  model).
- 2 of the 4 jumps landed within 2.23 u of the model. The other two (slots 0 and 4) hit an obstacle and came back: the
  horizontal velocity reversed at 0.3 times its speed, and they landed 6 and 24 u from the launch. A planner must check the
  arc for walls.
- Static reading says directions come from a camera (section 1), but no divergence showed here. Not tried: a spectator who
  moves their own camera during the owner's walk (OPEN for `core-pilot`).

Run by `tools/re-nav/netrun.mjs`, which posts only in a play phase it saw begin: a press after the turn's end is applied on
one machine only and desyncs.

---

## 7. Tools (`tools/re-nav/`)
| file | what |
|---|---|
| `kitcopy.mjs` | builds TEST COPIES of va-kit (with `nav-sampler.lua`) and va-probe (with `nav-dump.lua`, `permissions.unsafe`) |
| `nav-sampler.lua` | sim: logs `nav: data`, each worm state change (`nav: s`), and each tick of a moving / non-standing worm (`nav: w`), `Crate.Collected`, `Worm.Damaged` |
| `nav-dump.lua` | client: `NAVDUMP.info/cells/flags/jump` over `wum.unsafe.read` |
| `session.mjs`, `resume.mjs` | lease, deploy, launch, boot, start a Test (and resume one on a held lease) |
| `live.mjs` | persistent Oasis client (one round trip per step instead of a 20 s pt process) |
| `move.mjs` | walk / jump / flip trials from flat lines along the facing |
| `falls2.mjs` | drops of the active worm from heights, with landRay and entities at the landing |
| `crate.mjs` | random crate, approach on its facing line, walk in |
| `netrun.mjs` | the LocalNet pair run of section 6 |
| `slope.mjs` | walk on straight profiles of given grades |
| `navdump.mjs` | nav nodes, flags, jump tables and the landRay check |
| `analyze.mjs` | the models (`model`, `predictLanding`, the fall formula) scored against the logs |
| `lib.mjs`, `q.mjs`, `scan.mjs`, `t1.mjs`, `t2.mjs` | pt wrapper and small probes |
