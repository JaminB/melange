# Hands: target cursors (strikes, homing lock, binoculars, sniper scope)

How a player's target cursor works in Worms Ultimate Mayhem, and how `wum.pilot` can drive it with replicated inputs
only. Addresses are for `WormsMayhem.exe` at its preferred base 0x400000. Everything is VERIFIED, statically (an address)
or in game (a run tag, see [Runs](#runs)), except what [Not tested](#not-tested) lists.

## Result

- No message carries a target. Fire computes the target **on every peer** from the logical camera, which is driven by the
  replicated `Camera.*` inputs. Posted inputs drive it exactly and stay in sync, so gate G5's alternative (a
  Melange-registered target message) is **not needed**.
- The target is always **the centre of the view**: a ray from the logical camera through its look-at point. "Must it be
  on screen" is therefore always yes.
- All aiming can be closed-loop: the cursor's own point is the data variable `Airstrike.TargetPoint`, refreshed every
  frame while the cursor shows.

## The items

| Item | Panel id | Cursor | Commit | Result |
|---|---|---|---|---|
| Airstrike | 4 | view centre (blimp view) | Fire | 6 bombs in a line centred on the target |
| Homing Missile | 13 | view centre (blimp view) | Fire locks, then leave the view and a held Fire launches | flies to the locked point |
| Concrete Donkey | 18 | view centre | Fire | falls on the target, repeatedly |
| Weapon Factory weapon | 21 | only if the player's design is homing or a strike | as above | the same code path (`PayloadWeaponPropertiesContainer` flags); not run |
| Alien Abduction | 22 | view centre | Fire | abducts worms at the target |
| Fatkins | 23 | view centre | Fire | falls on the target |
| Sniper Rifle | 28 | worm yaw and aim pitch | Fire | a straight shot (no cursor target) |
| Super Airstrike | 29 | view centre, then a steered plane | Fire, then one Fire for each bomb | 3 bombs, dropped by hand |
| Binoculars | 43 | worm yaw and aim pitch in first person | Fire while First Person is held | a HUD hint only |

Named in the plan but **not in this game**. The weapon table at 0x90c920 gives the weapon panel ids 1-29 and 34-43 only:

| Name | Evidence |
|---|---|
| Teleport | No panel id and no weapon entry. `kMysteryTeleport` (55) is a mystery-crate effect with a random destination (case 0x37 of 0x5ca1f0, 0x4f26b0). `Weapon.CreateTeleportCursor` (0x95e160) is registered but nothing posts it. Telepads are map objects |
| Homing Pidgeon, Mad Cow | Leftover name compares in 0x585330; no table entry |
| Doctor's Strike | No string in the executable |

## 1. Inputs

Melange's replicated posters all go through `InputTranslationService` (`[0x95b2a4]`): 0x5056b0 (button message),
0x505990 (two ints: mouse). The stamp is `(clock / 20 + 1) * 20`. Never use the local dispatch 0x6910e4 (it desyncs).

| Input (add `Pressed` / `Released`) | Effect while a cursor item is out |
|---|---|
| `Input.BlimpView` | toggles the blimp view (`IsometricCam`, vtable 0x855440, update 0x52af40 -> 0x52a5e0) |
| `Camera.Forward/Back/Left/Right` | moves the look-at point over the map |
| `Camera.RotateLeft/Right` | turns the view (yaw, +0x68): this sets the strike direction |
| `Camera.RotateUp/Down` | pitch (+0x64), clamped to 0..pi/2; Down ends in a true top-down view |
| `Camera.ZoomIn/ZoomOut` | scale (+0x5c) |
| `Input.Fire` | commits |

The look-at point is clamped to 4500 units from the land's centre.

## 2. The commit, and why it is deterministic

`PayloadWeaponLogicEntity` (handler 0x586040) calls 0x583a10 at `Input.FirePressed`:

1. It posts `Airstrike.UpdateInfo` synchronously. `CameraManagerService` (`[0x95c370]`, handler 0x522710) runs 0x51c910,
   which casts a ray from the logical camera against land (0x51b150) and then worms (0x519dd0), with the water plane as a
   fallback, and writes `Airstrike.HasTarget`, `.TargetPoint`, `.Direction` (the view's forward) and `.UpVector`.
2. With `HasTarget` set, and a camera whose type (+0x2c) is not 2, it copies `Airstrike.TargetPoint` to `Payload.Target`.
   Otherwise Fire does nothing.

Alien Abduction commits through 0x546950 / 0x546b20. The ray comes from the **logical** camera (index +0x28c in the vector
at +0x2a0), which moves only from sim messages, not from the rendered one. Peers rebuild the same point.

`Airstrike.TargetPoint` on a worm is on the worm's collision sphere, 20 to 22 units from `worm.pos` (top-down and at 40
degrees), not at its position. Compare a lock with the worm's surface, or compare x and z in the top-down view.

## 3. Strike direction

Bomber start (0x54d720): `Bomber.Direction` = the horizontal part of `Airstrike.Direction x Airstrike.UpVector`,
normalised. The plane crosses the view from **screen right to screen left**. It is well defined top-down too, from
`UpVector`. A player picks the direction by turning the view: 180 degrees for the opposite.

To fly a chosen way, turn the view until the direction predicted from the live variables is the wanted one:

```
-- D = Airstrike.Direction, U = Airstrike.UpVector
dirOf = D x U (horizontal): x = D.y*U.z - D.z*U.y ; z = D.x*U.y - D.y*U.x ; normalise
```

The Airstrike drops 6 bombs 50 to 60 units apart in a line through the target: the run starts half a run back, with the
fall time led (0x54d460). Uneven land moves impacts along the line, and a bomb that misses the island is lost, so the
centre of the impacts can be off the target even when the target is exact.

## 4. Where the live cursor is

| Variable | Meaning |
|---|---|
| `Airstrike.TargetPoint`, `.HasTarget`, `.Direction`, `.UpVector`, `.IsWormValidTarget` | the cursor now, refreshed each frame by the cursor's graphic (0x5523c0) |
| `Payload.Target` | the committed target |
| `Bomber.Direction` | the direction of the strike in flight |

Oasis `state.vars {prefix}` reads them, one call a second. For `wum.pilot` read them natively each frame.

## 5. What a human can target

- Any point the view centre's ray hits: land, a worm, or water (`y` near 0). A point hidden from the current angle needs
  another angle; the top-down view reaches everything except under a roof.
- Points off the island work: a water point 3300 units from the target worm was accepted (run off3-hm2).
- `HasTarget` is 0 when the horizontal distance from camera to point is more than 8 x `Land.Radius` (0x51cd1a).
- The look-at clamp (4500 units from the land's centre) is the outer bound.

## Recipes

Common start: select, `Input.BlimpView` tap, hold `Camera.RotateDown` 2500 ms (top-down; an angled view's point jumps
between near and far land while it moves), hold `Camera.ZoomIn` 2000 ms, then steer. Measure the Forward step (units per
ms) with a short press; Right = Forward turned, `(fx, fz) -> (fz, -fx)`. Two to seven corrections reach 3 units.

| Item | After the cursor is on target |
|---|---|
| Airstrike, Donkey, Fatkins, Alien | tap `Input.Fire` |
| Homing Missile | tap Fire (locks), tap `Input.BlimpView` (leaves), hold Fire about 700 ms (launches) |
| Super Airstrike | tap Fire; the plane (`SuperBomberLogicEntity`, handler 0x58b660) passes exactly over the target. Tap Fire when it is 12 units short (about 6.4 s after the first Fire, but watch the plane). At most one bomb in 800 ms. Steer with `Fly.Yaw.Left/Right.Pressed/Released`. Without drops nothing explodes |
| Sniper Rifle | aim with `Input.AimMouse` (below); optional First Person; tap Fire |
| Binoculars | hold `Input.FirstPerson`, aim, tap Fire |

Super Airstrike entity: position +0x24, velocity +0x30, next-drop time +0x64, state +0x6c (0 intro, 1 flown, 2 leaving),
bombs left +0x94.

`Input.AimMouse dx dy` (0x505990): yaw += -0.002 * dx (one message a tick counts); aim -= 0.002 * dy. World yaw to a
point is `atan2(x, z)`. Entering first person may **turn the worm to the camera's heading**, so finish aiming after it.

### Binoculars and the sniper scope: sim effect

- Binoculars (0x54bfe0): no damage, no ammo, the turn goes on. Fire in first person casts a ray (0x54b320) from the worm's
  eye, 20000 long; on an enemy worm it solves a launch (0x54bcc0) and shows the angle and power on the HUD
  (`Binocular.SetAimAngle`, `.SetPowerBar`). Nothing in the sim reads the result. First Person itself is a replicated
  input, so the worm's heading change above is in sync.
- Sniper scope: First Person is only a view. The shot follows the worm's yaw and aim, scope or not.

## The call

`wum.pilot.target{x, y, z [, dir, tol, ytol, commit, bombs, eye]}` ([lua-api.md](../lua-api.md#target-and-girder)), in
`src/pilot/logic.h` (`StepTarget`). It runs over ticks and ends as `melange.pilot`. Measured while it was built
(core-pilot-cursor):

- **Pan speed is the view's scale times a constant** (0x52a5e0: the move is multiplied by +0x5c). The blimp view opens at 10
  units a tick, and 100 ticks of `Camera.ZoomIn` bring it to 1.5. So `target` pans unzoomed, both axes at once, and zooms in only
  when 10 units a tick is too coarse: a point 2000 units away takes about 13 s in all, against over 50 s with the view zoomed first.
- **A gun's shot** starts at the worm's position + `Worm.EyeLevelOffset` (15) and flies along aim + wobble: pitch `+0xd0` + `+0xd8`,
  yaw `+0x90` + `+0xe0` of the worm's container (the shot code before 0x55f493). 0x55f9e0 writes the wobble (`GunWobblePitch`,
  `GunWobbleYaw`) every tick: slow sines, the same on every machine, and the crosshair shows them. An uncorrected eye height
  (10) and wobble put a shot at land 87 units past its point. `target` aims them out.
- `Camera.RotateLeft` turns the view 0.0201 radians a tick.
- **The six bombs of an Airstrike are centred 16 units short of `Payload.Target`**, along the heading, on flat land (16.0, 16.3 and
  15.3 in three runs). `target` puts the cursor 16 units past the point (`kAirShift`), so the bombs are centred on it. Objects and
  slopes under the run still move single bombs along the line.

## Runs

Posted inputs only (`va.press`, `va.mouse`), rules with unlimited cursor ammo. Offline, instance A (leases L-20261207-003408-1879 and, for `off3-*`, L-20261207-024721-6dbb):

| Run | Item | Chosen target | Measured |
|---|---|---|---|
| off3-air2 | Airstrike | worm 0 (418.86, -305.29) | target 2.95 off in x-z; **centre of the 6 impacts 6.29 off** |
| off3-air | Airstrike | worm 4, on steep land | target 1.62 off; centre of impacts 11.74 off |
| hm1 | Homing Missile | worm 4 | lock **1.0 off in x-z** (on the worm's surface, 21.5 from its position in 3D); the worm was hit |
| off3-hm4 | Homing Missile, 44 degree view | worm 11 | lock on the worm's surface, 19.7 from its position in 3D; the worm was hit for 50 |
| off3-super2 | Super Airstrike | worm 1 | the first bomb 5.3 off |
| donkey1 | Concrete Donkey | (-177.9, 309.4) | 2.2 off |
| fatkins1 | Fatkins | (523.1, -259.4) | 2.4 off |
| alien1 | Alien Abduction | worm 15 | target 2.3 off; the worm was abducted |
| off3-sn2, off3-sn3 | Sniper Rifle (sn3 scoped) | worm 9, worm 1 | impact event at the worm, 40 damage |
| off3-bino3 | Binoculars | worm 1 | the cursor on the worm showed a valid target; Fire showed the power and angle |
| dir1 | Airstrike | - | `Bomber.Direction` as `dirOf` predicts; also in off3-air, off3-air2, net-air |

LocalNet pair (lease L-20261207-051735-be9a, C host, D joiner), each item posted by the peer that owned the turn; the
other peer posted nothing. `pt desync`: **PASS**, 26053 ticks compared, 0 diverged.

| Run | Item (poster) | `Payload.Target` on C and on D |
|---|---|---|
| net-air | Airstrike (D) | (1445.45984, 113.630249, 1009.58594) on both; 2.39 from the chosen worm in x-z |
| net-hm | Homing Missile (C) | (841.313782, 113.630249, -1489.74792) on both; 0.73 from the chosen worm in x-z. The flight itself hit land early |
| net-alien | Alien Abduction (D) | (1603, 113.630249, 734.086609) on both; 0.58 off |
| net-fat | Fatkins (C) | (698.77002, 1303.8313, -202.450165) on both; first impact 7.2 off |
| net-super | Super Airstrike (D) | (698.325989, 976.989929, -200.170166) on both; first bomb 5.8 off |
| net-donkey | Concrete Donkey (C) | (697.808716, 896.989929, -201.479187) on both; 2.64 off |
| net-bino, net-sn | Binoculars, Sniper Rifle (D) | fired in a posted First Person; no enemy was in sight, so the shot hit land |

`wum.pilot.target` and `girder`, offline on W (L-20261208-172425-97cf) and on LocalNet pairs (n2 L-20261208-135809-96b1 on an
earlier build, n4 L-20261208-155501-4cdc, n5 L-20261208-164901-4da3): `pt desync` **PASS** in all three, 41405, 43583 and 24495
ticks compared, 0 diverged.

| Item | Offline | Pairs |
|---|---|---|
| Airstrike, mean of the 6 impacts from the point | 7.5 | 9.1 (n4, one bomb on a slope), 2.3 and 1.2 (n2) |
| Homing Missile, lock from the chosen worm in x-z | 0.8, 2.5 | 0.1, 0.6. The missiles still hit land on the way |
| Super Airstrike, Donkey, Fatkins, Alien Abduction: target in x-z | 0.4 to 2.5 | 0.5 to 0.8 |
| Sniper Rifle, hit from the point | 0.5 to 5.4; one hit land in between | 0.2 to 3.1, 7 shots |
| Girder, ghost from the point when placed | 2.4 to 3.6 | 2.8 to 3.9 |

## Not tested

- A homing or strike Weapon Factory design.
- Binoculars on an enemy online (offline only); the 8 x `Land.Radius` and 4500 bounds (read from the code).
