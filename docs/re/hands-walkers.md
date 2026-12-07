# Hands: walkers and flyers (re-walkers)

Task re-walkers of the Mentat build (AI teams): how the turn owner launches, steers and detonates the Sheep,
Super Sheep, Old Woman, Scouser and Starburst, and where a client reads their position every frame.

Items are **VERIFIED** (run) or **VERIFIED (static)** (read in the code or in a live container, not exercised).
Inferences are marked *(inference)*. Executable: WormsMayhem.exe #1077. Units: game units, milliseconds, sim ticks of
20 ms. Runs are named in section 8.

## 1. Summary

| Item | Id | Launch | Fire while it lives | Steering | Lives | Status |
|---|---|---|---|---|---|---|
| Sheep | 15 | one Fire | explodes on that tick | none | 30 s | **VERIFIED** offline, LocalNet |
| Old Woman | 17 | one Fire | explodes on that tick | MoveLeft/Right, Jump | 30 s | **VERIFIED** offline |
| Super Sheep | 19 | one Fire | 2nd: takes off; 3rd: drops | `Fly.*` in flight | 25 s, hop + flight | **VERIFIED** offline, LocalNet |
| Starburst | 20 | one Fire; leaves 3.5 s later | explodes, only after 3.5 s | `Fly.*` | 30 s from Fire | **VERIFIED** offline |
| Scouser | 24 | one Fire | nothing | MoveLeft/Right | 30 s; 6 s once attached | **VERIFIED** offline |

Not applicable: **Mad Cow** is named in code (`kWeaponMadCow`) but has no container in this build. **Bubble Trouble** is
a utility (`BubbleTroubleLogicEntity`), not a payload; it does not walk, fly or steer *(inference from its class; not run)*.

All inputs go through the button poster `0x5056b0` to the replicated sender `0x542740`, stamped for the next sim step.
There is no separate "detonate" message: it is `Input.FirePressed`, applied on the same tick by every peer.
Never use the local-only dispatch `0x6910e4`.

## 2. Launch

**VERIFIED.** `Input.FirePressed`, with no power and no aim (except Starburst, IsAimed = 1). The heading is the worm's
yaw: `atan2(vx, vz)` equals it to 0.001. `SpawnPayload` `0x585330` picks the class from the weapon's container:

| Class | Vtable | Items | Start speed |
|---|---|---|---|
| JumpingPayload | `0x85a364` | Sheep; Super Sheep before flight | 0.1 u/ms, about 5 ahead and 15 up |
| FlyingPayload | `0x859424` | Super Sheep in flight | 0.2 u/ms |
| WalkingPayload | `0x85d6dc` | Old Woman, Scouser | 0.03 u/ms, about 8 ahead |
| StarburstLogicEntity (from Flying) | `0x85ce04` | Starburst | accelerates to 0.45 u/ms (measured) |

EndTurnImmediate = 1 for all but Starburst.

## 3. The second press

**VERIFIED.** The payload handler `0x582860` sees `Input.FirePressed` (global `0x95e608`) and, if armed (`+0x5c`), calls
vtable slot 24 (`+0x60`):
- Jumping and Walking (`0x581a60`): if the container's DetonatesOnFirePress (`+0x1dc`) is set, explode at the live
  position (Sheep, Old Woman). Else, for a Flying container, become a FlyingPayload with the same expiry (Super Sheep).
  Else nothing (Scouser).
- Flying (`0x558020`): **drop, not explode**. It sets `+0x15e`, disables the "Flying" input group and falls; it
  explodes on land or a worm. A drop over the sea is wasted.
- Starburst: slot 24 does nothing; its own handler `0x5890e0` explodes on `Input.FirePressed` (`0x95e990`) once active.

**A Super Sheep in the water no longer takes off** (off-r7a turn 8: Fire 180 ms after `Payload.CollideWithWater` had no
effect). Press again early.

## 4. Steering a flyer

**VERIFIED.** Handler `0x558250`. Messages: `Fly.Pitch.Up`, `Fly.Pitch.Down`, `Fly.Yaw.Left`, `Fly.Yaw.Right`
(and `Fly.Roll.*`, no key) with `.Pressed`/`.Released`; globals `0x95d714`..`0x95d76c`. The "Flying" key group
(`0x4de5a0`) maps MoveForward/MoveBackward to Pitch.Up/Down and MoveLeft/MoveRight to Yaw.Left/Right; posting
`Input.MoveLeft` itself does nothing to a flyer.

- **Pitch.Up is nose down; Pitch.Down is nose up.** Yaw.Left increases `atan2(vx, vz)`, Yaw.Right decreases it.
- Take-off is 45 degrees up along the hop heading, at a constant 0.2 u/ms.
- Rate update `0x557a20`, per tick: rate += Acceleration x 20, capped at Max; on release, rate x Inertia.

| | MaxPitch | PitchAccel | MaxYaw | YawAccel | MaxRoll | RollAccel | FlyingSpeed | Inertia |
|---|---|---|---|---|---|---|---|---|
| Super Sheep | .004 | 4e-6 | .0033 | 1e-6 | .005 | 2e-6 | .2 | .85 |
| Starburst | .003 | 3e-6 | .003 | 1e-6 | .004 | 2e-6 | .15 (0.45 measured) | .8 |

Measured on the Super Sheep: yaw held 1 s turns 0.67 to 0.77 rad; Pitch.Up for 0.6 s takes pitch from +0.62 to -0.3.

**Holding yaw also banks and dives.** Yaw held 3 s from take-off took pitch from +0.785 to about -0.6, with no pitch
input, and turned about 4 rad; releasing it then levels out slowly. Control must be closed-loop: read the velocity each
tick and steer in short pulses. An open-loop key script will miss.

Out of range (`0x5572b0`), **VERIFIED (static)**: when FlyingSpeed x 5000 + |y| reaches a world bound (`0x90d3ec` - 100),
the game shows `Text.OutOfRange` and sets the expiry to now + 5 s. Horizontal distance did not trigger it: a Super Sheep
3200 units out and a Starburst 10600 out and 5800 up kept their expiry.

## 5. Walkers

### 5.1 Old Woman and Scouser: steerable
Handler `0x592ad0`.
- **VERIFIED**: `Input.MoveLeftPressed/Released` and `Input.MoveRightPressed/Released` turn the walker 0.0175 rad per
  tick (about 0.88 rad/s). Left increases the yaw: 2.060 to 2.954 in 1 s.
- **VERIFIED**: `Input.JumpPressed` while walking (state 2) jumps (vy +0.1). Tested on the Old Woman.
- **VERIFIED (static)**: `Input.MoveX` (analog) and `Input.JumpBackPressed`.
- State at `+0x158`: 1 falling, 2 walking, 3 stealing (800 ms), 4-6 Scouser attached, 7 drowned.
- A wall or a steep slope (normal.y < 0.7072) reverses the heading: at a wall the Old Woman shuttled in place.
- On a worm (container WormCollideResponse): the Old Woman steals inventory (`0x592d30`); the Scouser attaches
  (`0x591ac0`; **VERIFIED**) and lifts the worm for 6 s.

### 5.2 Sheep and Super Sheep: not steerable
Each landing (`0x565080`, `0x564a30`) picks the next hop: a small one (horizontal 0.07, vertical 0.06-0.08), or a big one
(0.1, 0.17-0.22) when the predicted drop exceeds **MaxDrop** 80, nothing is below, or it lands within MinTimeForSafeJump
100 ms. If still blocked it turns back with **ReturnProbability** 0.04 per try. The spec's JumpSpeed is these
Small/BigJump fields (container `+0x1ec`..`+0x204`). **VERIFIED (static)**, live container values.

### 5.3 The sim RNG
The LCG at `0x96d034`.
- Sheep and Super Sheep **draw it** on each hop (1-2 draws) and twice at launch.
- Old Woman and Scouser do not draw while walking (only at launch and to steal). Flying draws none.

All peers draw the same numbers, so it is safe for sync. Mentat must not draw it, and can predict only the current hop.

## 6. Live position and timeouts

**VERIFIED.** Vtable slot 9 (`+0x24`) is `GetPosition(simTime, out)`, slot 10 the velocity.

| Class | Live position | t0 |
|---|---|---|
| Jumping (`0x575d10`) | p0(`+0x28`) + v0(`+0x34`)dt + a(`+0x40`)dt^2/2 | `+0x1a0` |
| Walking (`0x591d40`) | p0 + v0 dt, re-based every tick | `+0x180` |
| Flying, Starburst (`0x57df40`) | `+0x28` is live | - |

**Trap: for a hopping sheep `+0x28` is where the hop started, not where the sheep is.** `gamestate::Entities` in 0.20
returns that stale value (off-r7a Sheep: 4 distinct raw positions in 71 frames, against 71 live ones). Use core-reads'
`motion`/`t0` model. While riding, the Starburst writes its position into the worm (`+0x38`).

Timeouts: `+0x58` is the expiry in sim time; all explode on it. Water: deleted 2 s after `Payload.CollideWithWater`, with
no explosion. Starburst (`0x588c10`): fuse lit at 2 s, off at 3.5 s; it also explodes on `Timer.TurnTimedOut`
(**VERIFIED (static)**). **The Starburst kills its rider**: the owner's team lost a worm at both detonations, even in
empty air.

Damage / radius (live containers): Sheep 75 / 116.8, Super Sheep 75 / 111, Old Woman 75 / 108, Scouser 40 / 21,
Starburst 100 / 91.8.

## 7. Proposed pilot calls (core-pilot-ext)

The turn owner only, all through `0x5056b0`:

| Call | Posts | Use |
|---|---|---|
| `pilot.fire()` | one Fire press | launch |
| `pilot.detonate()` | one Fire press | Sheep, Old Woman; Starburst after 3.5 s; Super Sheep: take off, then drop |
| `pilot.fly{yaw, pitch}` | holds/releases `Fly.*` | `pitch > 0` should mean climb, so post `Fly.Pitch.Down` |
| `pilot.walker{turn, jump}` | `Input.MoveLeft/Right`, `Input.Jump` | Old Woman, Scouser |

`pilot.detonate()` should refuse for the Scouser, a Starburst under 3.5 s old, and any payload in water.
Release every held message when the payload is deleted: in off-r7a turn 8 the script's `Fly.*` posts outlived the sheep
by 3 s.

## 8. Evidence

Inputs were posted with TestInput `va.press` (melange-private, mentat-harness, e12090a). Run directories are in the
session scratchpad, `ai/rw/runs/`.

| Run | What it shows |
|---|---|
| off-r3 (offline, W) | Sheep exploded by Fire 3.0 s after launch, same tick (822); Old Woman by Fire and by expiry; Scouser attached to a worm; Super Sheep steered, dropped into the sea; Starburst ignored Fire at 3.48 s |
| off-r7a (offline, D) | Super Sheep yawed 3.0 s (ticks 7533-7683), pitched down, **exploded on impact with damage** (7749); another flew to its expiry; Old Woman steered, jumped, exploded by Fire; Scouser launched and steered, ignored Fire; Starburst steered and exploded by Fire |
| net-n1 (LocalNet, C host, D join) | owner-posted Sheep detonations (ticks 430, 3157) and a steered Super Sheep flight (4770-4945): same ticks on both peers; **`pt desync` PASS**, 5267 compared, 0 diverged |

Positions: every entity in off-r3 and off-r7a was read on every frame of its life (0 frame gaps).

**Not run online**: Old Woman, Scouser and Starburst. They use the same replicated posts as the items in net-n1.
