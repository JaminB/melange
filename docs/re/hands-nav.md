# Hands and navigation: movement, falls, crates and the AI nav graph (re-nav)

Task re-nav of the Mentat build (AI teams). What an AI worm's "hands" can do by posted inputs, the models a planner
needs (walk, jump, flips, falls, crate pickup), and the engine's own path-node layout (AISceneGraphService).

Every item is marked **VERIFIED** (an address, a message id, a log line or a screenshot) or **OPEN** with a reason.
Inferences are marked *(inference)*. Executable: WormsMayhem.exe #1077 (the copy in melange-private/re). Game data:
the stock `WXWorm` / `Gravity` values read live on 2026-12-06 (lease L-20261206-212925-360e, testenv A, tick 0).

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

### How the jump inputs resolve (VERIFIED: DetectJump `0x5aefa0`, launch speeds `0x5a5d30`, and the trials)
- A press sets the press state at worm `+0x118` (0 none, 1 one press, 2 a second press), and a 300 ms window at
  `+0x114` that counts down 20 per tick. The worm goes to state 1 (jump wind-up) at the press. It launches (state 2) when
  the window runs out: **15 ticks (300 ms) after the press**, in every trial.
- **One press of `Input.Jump` or `Input.JumpBack` gives the forward jump.** That held in 23 of 23 single-press trials:
  10 `Input.Jump` and 11 `Input.JumpBack` in session 2, plus earlier ones. The two inputs feed the same press state
  (*inference*: JumpBack is only the second-press key of another control scheme).
- **Two presses within the window give a flip.** The direction comes from the sign of the dot product of the worm's
  facing with the container vector at `+0x68` (the `0x445390` call at `0x5af175`):
  - positive: forward flip (`0x5af2c2`: +vx `[0x95fb88]`, vy `[0x95fb8c]`, animation 5);
  - negative: backflip (`0x5af1a7`: -vx `[0x95fb80]`, vy `[0x95fb84]`, animation 4);
  - exactly zero: the byte at worm `+0x159` decides (non-zero forward, zero backflip).

  This path runs when `[[0x95a100]+0x9b] & 0x40` is set. The other path (`0x5af1da`) chooses by
  `dot(facing, container+0x68)` the same way and gives the vertical jump (`[0x95fb7c]`, animation 6). In the trials the
  same double tap gave backflips on one worm in session 2 and forward flips on another in session 4 (see section 2.3).
  The direction tests are in section 2.3.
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

### 2.3 Jumps and flips: the model and the trials

**Model (no fitted parameters).** Start at the worm's position when its state goes 1 -> 2. Velocity as in section 1.
Each 20 ms tick moves along the exact parabola: the sampler's positions match `p0 + v t + g t²/2` to 0.01 u. It
lands at the first tick, while descending, whose y is at or below the ground there. Jumps land after 64 ticks on flat
ground (T = 1264.9 ms) and flips after 81. The apex is 49.99 u for a jump and 80.00 u for a flip.

**Trials (offline, DinerMight HvH Test, by posted inputs: `input.drive`):**
- **Forward jumps:** 23. Of these, 22 flew free and landed within **0.22-3.22 u** of the model (3D error, median
  0.87). The 23rd (launch tick 39795) hit a prop 14 ticks into the flight. Horizontal reach 79.8-80.9 u, apex 49.99.
  Evidence: `jumps.jsonl` (from `A-session2.log`, lease L-20261206-214046-6810).
- **Backflips (double tap, worm standing still):** 4 in session 2, all within **2.40-3.07 u**, reach 50.8 u.
- **Forward flips (double tap):** 10 in session 4 (lease L-20261206-225803-9d04), all within **2.38-3.43 u**, reach
  50.7-50.9 u. Evidence: `flips4.jsonl`.
- In every flip, most of the error is vertical. The model's tick lands up to 2.6 u below the ground. The game stops
  the worm at the contact point within the tick; the horizontal error is under 0.5 u.
- **A walk before the flip:** one forward flip tapped 400 ms after a 900 ms walk landed 10 u further than the model
  (60.6 u). OPEN: why. The launch velocity logged was the plain flip's.
- **Backflip count:** STATUS FILLED IN BELOW (session 5) <!--BACKFLIP-->

### 2.4 Walking (VERIFIED, sampler)
- Flat ground: **1.225 u per tick (0.06125 u/ms) horizontal, constant while the input is held.** No acceleration and
  no run-out: 150 ticks for a 3000 ms hold, in 3 trials. The velocity the sim reports is 0.05 u/ms along the facing.
  The position steps by 1.225 u per tick, which equals `Worm.Walk.Speed * 250` *(inference: no address found for the
  factor)*.
- Slopes: <!--SLOPES-->
- Slope limit (static, VERIFIED in the Ambulatory step `0x5b0da0` and the landing code):
  - A surface with normal y < 0.8 (steeper than 36.9°) and >= -0.1 sends the walk into the wall / vault path
    (state 4).
  - Standing ground needs normal y > cos(SlideAngle): 60° stock, 10° on Slippy surfaces. On landing, ny <= cos(60°)
    = 0.5 slides (state 3).
  - The walk tries a step-up of up to 5 u per tick.

### 2.5 Turning
`Input.TurnLeft` / `Input.TurnRight` are drive inputs; not modelled here (OPEN, not required: the planner can turn by a
known rate once measured).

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
- **What a human sees:** the crate disappears as the worm reaches it, and the turn goes on (a weapon crate does not end
  the turn). Screenshot `re-nav-crate-1.png`, taken just after the pickup: the worm on the roof with no crate. OPEN
  (cosmetic, not needed by the AI): the collect text pop-up was not captured.
- Of 25 random crates, 22 were rejected for the approach check (not a straight walkable line of 40 u at the crate's
  height along the worm's facing). An AI picks crates on reachable ground; the nav graph (section 5) is the way to find
  them.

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
  - Dumped raw in `nav-*.json` (`jumps`): the forward table peaks at maxDy 45.06 (cell offsets 3,1) and the flip table
    at 79.98 (4,1); `minDy` is -135 and -100.
  - *(inference: `(i, j)` are cell offsets and maxDy is the highest rise a jump clears over that offset.)*

### 5.3 Check: nodes on walkable land
For each clear node, a vertical landRay from h+15 to h-15. It passes when it hits land within 3 u of the node's height
with normal y >= 0.5 (`navdump.mjs`).

| Map | nodes | on land | % | evidence |
|---|---|---|---|---|
| Multi.DinerMight (HvH) | 6342 | 6203 | **97.81** | `nav-diner-hvh.json` |
| Multi.foldspace_caldera (HvH) | <!--CALDERA--> | | | |

Failures are mostly cells whose mean height (A + B) / 2 sits 3-9 u off a sloped or stepped surface (layer 1: 79 of
5504; layer 2: 60 of 838).

---

## 6. LocalNet: the replicated inputs <!--LOCALNET-->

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
| `slope.mjs` | walk on straight profiles of given grades |
| `navdump.mjs` | nav nodes, flags, jump tables and the landRay check |
| `analyze.mjs` | the models (`model`, `predictLanding`, the fall formula) scored against the logs |
| `lib.mjs`, `q.mjs`, `scan.mjs`, `t1.mjs`, `t2.mjs` | pt wrapper and small probes |
