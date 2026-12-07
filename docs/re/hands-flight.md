# Hands: Jetpack and Parachute (re-flight, Melange 0.21 / Mentat)

What a player's inputs do to the Jetpack (weapon id **37**, `kUtilityJetpack`) and the Parachute (**36**,
`kUtilityParachute`), the flight models, and the holds Mentat's pilot should get. Every item is **VERIFIED** (address
and game run) or marked otherwise. Build #1077; addresses are `WormsMayhem.exe` VAs. Units: world units (u), u/ms for
velocity, 1 tick = 20 ms. Yaw ψ faces (sin ψ, 0, cos ψ); gravity is -0.005 u/ms per tick.
Tools: `tools/re-flight/` (`fly.mjs` experiments, `fit.py` both models and their scoring, `plan.py` the experiments).

## 1. Summary

- Both are driven by `Input.FireUtil` (not `Input.Fire`) and the walk inputs, all through the replicated poster 0x5056b0.
- The jetpack model predicted 6 held-out sequences to within **3.4 u** (limit 15), with the game's own data constants.
- The parachute model predicted two clear 200 u descents to **5.7 u and 11.1 u** (limit 25), without fall damage.
- Fuel is the data value `Jetpack.Fuel` (7500 at each pick-up); the player sees `floor((2*Fuel + 500) / 1000)` over the worm (15..0).
- Dynamite, Landmine, Sheep (and Fire Punch) keep the jet running when picked; other weapons end it. Dropping dynamite
  while flying works, and the jet still works after the drop.
- A jetpack landing costs no damage at any speed seen. A wall hit can end the jet in the air, and that fall is a normal one.

## 2. Jetpack

### Inputs (handler 0x563f00; message caches in brackets)

| Post | Effect | Status |
|---|---|---|
| `Input.FireUtil` held (0x95dc18/20) | thrust while held; the first press lifts off | VERIFIED |
| `Input.MoveForward` held | thrust leans forward; the velocity is kept far better (see model) | VERIFIED |
| `Input.MoveLeft` / `MoveRight` / `MoveBackward` held | pure yaw turn, 0.0184 rad per tick (53 deg/s); left is + | VERIFIED |
| `Input.Jetpack.Forward` held (0x95dc28/30) | leans the thrust too, but keeps the strong drag: 0.95 per tick | VERIFIED |
| `Input.Jetpack.Left/Right` (0x95dc38..50), `.Back` | nothing (Left/Right set unread flags, Back has no case) | VERIFIED (run w05) |
| `Input.Fire` with the jetpack itself selected | nothing | VERIFIED (w02) |

`MoveForward` follows the camera. In jet flight the camera stays behind the worm, so forward is the worm's yaw. The
worm may take off, land and take off again in one turn; fuel carries over (w07: 7500, 6980, 6280).

### Fuel: VERIFIED

`wum.sim.getData("Jetpack.Fuel")`. Each thrust tick costs 20; a tick needs more than 20. 7500 lasts 7.5 s. The HUD number (0x5626e0,
`JetpackStats`) is what a human sees: fuel 6000 showed 12, 5700 showed 11 (screenshots `re-flight-w01-fuel-mid`,
`re-flight-w08-drop-mid`). **Human-visible state only:** the pilot should plan with the HUD value's lower bound, or count
its own thrust ticks.

### Model: VERIFIED (0x562810 per tick, 0x561e40 turn)

Data constants, read in game: ThrustScale 0.004, FwdThrustRotation 0.3 rad, TurnRotationSpeed 0.0092, MaxAltitude 2000,
XZWindResThrust 0.999, XZWindResNoThrust 0.95, OverCeilingThrustMod 0.05, SuperThrustMod 0.2, SuperThrustAccel 0.3,
SuperThrustReduct 0.97, SuperThrustShutOff 0.01, SuperThrustMax 1.

Per tick:

    forward = Jetpack.Forward held or move vector along the facing
    thrusting: fuel -= 20;  T = 0.008 * sin((1 - h/2000) * pi/2)   (h = y - Water.Level; nothing upwards above 2000)
        a = forward ? T * (sin 0.3 * facing + cos 0.3 * up) : T * up
        falling faster than 0.15 u/ms: T grows by up to 2x ("super thrust", code only, not in fit.py)
    r = (move along the facing and along the velocity) ? 0.999 : 0.95
    v = (vx*r + ax, vy + ay - 0.005, vz*r + az);   pos += 20 * v

So level thrust climbs at 0.003 u/ms per tick (0.15 u/ms after 1 s, 75 u up). With `MoveForward` the jet gains 0.0024 u/ms
of ground speed per tick and keeps it (about 100 u travelled by 1.1 to 1.5 s of forward). With `Jetpack.Forward` alone
it levels off near 0.045 u/ms.

### Held-out scoring (game data constants, open loop, offline on DinerMight)

| Sequence | Error u | | Held out | Error u |
|---|---|---|---|---|
| j01 up | 0.95 | | j11 forward | 2.01 |
| j02 forward | 1.07 | | j12 Jetpack.Forward | 1.11 |
| j03 Jetpack.Forward | 1.09 | | j13 left, then forward | 1.01 |
| j04 left | 0.95 | | j14 two burns, forward | 3.28 |
| j05 right, then forward | 1.22 | | j15 right | 1.18 |
| j06 two burns, forward | 1.38 | | j16 up | 1.10 |
| j07 late Jetpack.Forward | 3.28 | | | |

Fitting the constants freely on j01..j07 gives the same scores (worst held-out 3.31). Fuel matched exactly in all 13.
These flights were planned to start on open lawn; flights of an earlier batch that met a wall or started inside terrain
are not scored, because the model has no obstacles. Plan routes that clear the terrain.

### Weapons in flight: VERIFIED

- The weapon's data field **`CanBeFiredWhenWormMoving`** agrees with what was seen. True for `kWeaponDynamite`,
  `kWeaponLandmine`, `kWeaponSheep`, `kWeaponFirePunch` only (45 containers read).
- Picking Dynamite left the jet running (w08): `Input.Fire` dropped it in the air (screenshot), and the next FireUtil
  thrust still worked. Picking the Bazooka (w09) or the Parachute ended the jet at once; the worm fell. Landmine, Sheep
  and Fire Punch were not flown: inference from the field (re-rope saw Landmine and Sheep work on the rope).

### Hazards

- **Landing**: touching ground ends the jet without damage (seen at 0.80 u/ms down, hp 100 two turns later).
- **Wall**: a hit on a wall can end the jet mid-air (state 5 to 2): normal ballistic fall and fall damage.
- **Start inside terrain**: a worm overlapping ground does not lift off; it burns fuel in place. If no height is gained
  after about 10 ticks, stop.
- The altitude cap is 2000 u; nothing is gained near it.

## 3. Parachute

### Inputs (handler 0x579810)

| Post | Effect | Status |
|---|---|---|
| `Input.FireUtil` press, worm in state 2 (airborne) | opens the canopy (0x95e410); ignored on the ground | VERIFIED (p07: jump, then press) |
| nothing, parachute selected | opens by itself when vy < -0.225 u/ms, i.e. after about 106 u of free fall | VERIFIED |
| `Input.FireUtil` again | closes it: free fall (p06). In that one run a third press 25 ticks later did not reopen it | VERIFIED |
| `Input.Move*` held | turns the canopy towards that **camera-relative** direction, about 0.02 rad per tick | VERIFIED |

Holding a direction the worm already faces (within 0.2 rad) does not turn it, so a held key settles on a heading; it is
not a circle. `MoveForward` on the ground first turns the worm to the camera's yaw.

### Model: VERIFIED (0x578a40 steering, 0x5792a0 motion)

Open: target velocity = facing * 0.06 + wind * 70, sinking 0.0175 u/ms (gravity * 70); the velocity settles in under
15 ticks. So: **60 u/s forward and 17.5 u/s down, a 3.4:1 glide.** There is no way to brake except to close.
While turning, the canopy swings (0x578a40: the worm hangs 40 u under it), which moves the worm up to about 20 u
sideways; `fit.py sim_para` has it. The opening tick does not move the worm. Landing is the first contact; the glide's
speed costs no damage.

Wind: the vector is (cos(Wind.Direction), 0, sin(Wind.Direction)) * Wind.Speed * 70, fixed when the canopy opens. Wind.Speed is at
most 8.5e-5, so drift is at most 0.006 u/ms, 10% of the glide. VERIFIED in p05 at full wind (measured drift velocity
(0.0052, 0.0028), predicted (0.0052, 0.0029)).

### Scoring (dropped from 200 u over the start, no damage)

| Run | Error u | |
|---|---|---|
| p04 auto-open, right turn | **5.7** | counts |
| p08 auto-open, right turn (flown after the model was final) | **11.1** | counts |
| p07 jump and press (from the ground) | 14.1 | |
| p05 full wind | 22.8 | came down in the sea; the error is the model's lack of water |
| p01, p02, p03 | 42..306 | met terrain the ground grid cannot show (walls, a slope walked down while a key was held); in the air within 8 u, 14 u while turning |

### Plan rules

- The glide is long: from 200 u up it travels about 270 u after the automatic opening and 600 u after an early press.
  One opened 690 u up over the island flew 1900 u and drowned. Check the landing point against the sea first.
- To go far: press early. To drop steeply: do not press, let it open by itself.

## 4. Replication

VERIFIED: everything above is replicated. LocalNet pair C + D (lease L-20261207-065756-7bbf), four turns, posts only on
the machine that owned the turn: turns 1 and 3 jetpack (thrust, Jetpack.Forward, MoveLeft), turns 2 and 4 jetpack, then
the Parachute picked in flight, opened by FireUtil and steered. `pt desync` PASS: 12,069 ticks compared, 0 diverged, and
1,915 recorder lines (position, velocity, yaw, fuel of every flown tick) identical on both machines. The weapon picks
were made by the test kit on both machines; in a real match they are the panel's own replicated message.

In both net descents the canopy closed in the air during or after a steered turn, 35 and 66 u up, and the worm fell the
rest without damage. The code closes it on any contact of the hanging worm (0x59edf0); which object it met was not
checked. The pilot should treat a canopy that closes early as normal, and avoid turning close to walls.

## 5. Proposed pilot holds

| Hold | Posts | Ends |
|---|---|---|
| `jet.thrust(ms)` | FireUtil held | time, HUD fuel 0, or state leaves 5 |
| `jet.cruise(ms)` | FireUtil + MoveForward held | same |
| `jet.face(yaw)` | MoveLeft or MoveRight, abs(d yaw)/0.0184 ticks | yaw reached |
| `jet.coast` | MoveForward held, no thrust (keeps ground speed) | the model's landing tick |
| `jet.drop(weapon)` | pick a weapon of section 2's list, then Input.Fire | shot taken |
| `jet.chute` | pick the Parachute in flight, FireUtil once state is 2 | state 5 again |
| `chute.open` | FireUtil once in state 2 (or wait) | state 5 |
| `chute.steer(dir)` | one Move* key held, against the current camera yaw | yaw within 0.2 rad |
| `chute.close` | FireUtil | state 2 |

Use `va.seq`-style logic-timed posts: 50 ms of hitch in a wall-clock hold is 2.5 ticks of thrust.
