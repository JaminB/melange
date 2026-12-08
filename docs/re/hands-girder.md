# Hands: the Girder (re-girder, Melange 0.21 / Mentat)

What a player's inputs do to the Girder, what the game sends between machines, the limits, and the call Mentat's
pilot gets: `pilot.girder{pos, angle}`. Every item is marked **VERIFIED** (with the address, message, log line or
screenshot that proves it) or **OPEN** (with the reason). Game build #1077; addresses are `WormsMayhem.exe` VAs.

Static evidence: the Ghidra decompiles in `melange-private/re/out/decomp/decomp_55*.c` and a capstone disassembly of
`melange-private/re/WormsMayhem.exe` (scratch scripts `rgdis.py`, `scan.py`). Live evidence: the leases and log lines
named in section 7.

## 1. Summary

- The Girder is panel item **34** (`kUtilityGirder`, weapon-table id 34, panel cell 34). There is **no Bridge Kit** in
  WUM: the exe's item names are the 26 `kWeapon*` and 12 `kUtility*` ids, none of them a bridge (the `*Bridge*`
  strings are landscape-generator themes). VERIFIED (`strings.tsv`: `kUtilityGirder` 0x81fe28, the full `kUtility*`
  list 0x81fd14..0x81fe38).
- Picking it creates a `GirderKitLogicEntity` (vtable 0x859610 region, source `GirderKitLogicEntity.cpp`): a ghost
  slab 40 world units in front of the worm's eyes, steered by six held inputs (forward, back, left, right, raise,
  lower) and set down by one press (`Girder.Place`). VERIFIED.
- **The girder has no angle input on PC.** Its two rotation angles (+0x10c, +0x120) only change through input bits
  0x40/0x80/0x200/0x400 of the kit's input word (+0x100), and nothing in the exe sets those bits: the only writers of
  +0x100 are the six `or`/`and` pairs of the six move/raise/lower messages in the kit's `HandleMessage` 0x55bac0. So
  every girder is placed with rotation (0, 0): an axis-aligned slab. Likewise the Large template (+0x28c = 1, toggled
  only by bit 0x800) is unreachable: every girder is `Girder.TemplateSmall`. VERIFIED statically (section 3) and in
  the game (section 7).
- So `pilot.girder{pos, angle}` takes a position; the only allowed angle is 0 (one "step"), and any `angle` is
  answered with the nearest allowed step, 0, and `angleSnapped = true` when it differed.

## 2. Inputs and messages

The `UtilityGirder` control group (bindings 0x4e06c0 keyboard, 0x4e1a50 joypad) maps the keys to these messages;
each is posted by the input service's button poster 0x5056b0 and, unless it is a local-only message, sent through the
replicated sender 0x542740 stamped for the next 20 ms sim step (0x5056b0: `FUN_00542740(id, (clock/20+1)*20)`), so
every machine's kit sees it at the same tick. The kit handles them in `GirderKitLogicEntity::HandleMessage` 0x55bac0:

| Message (pressed / released) | Kit effect (0x55bac0) | Bit of +0x100 |
|---|---|---|
| `Girder.Move.Forward.Pressed` / `.Released` | set / clear | 0x01: target = pos + 0.3·20·look (look = camera target - position, y zeroed; 0x55a680) |
| `Girder.Move.Backward.Pressed` / `.Released` | set / clear | 0x02: pos - 6·look |
| `Girder.Move.Left.Pressed` / `.Released` | set / clear | 0x04: pos - 6·side (side = look × up) |
| `Girder.Move.Right.Pressed` / `.Released` | set / clear | 0x08: pos + 6·side |
| `Girder.Raise.Pressed` / `.Released` | set / clear | 0x20: y + 6 |
| `Girder.Lower.Pressed` / `.Released` | set / clear | 0x10: y - 6 |
| `Girder.Place` (no release) | place (0x55a840) | - |
| `Girder.Cancel` (no release) | none placed yet: post a message and back to the weapon (vtable +0x34); else finish (state 6) | - |
| `Input.OpenPanelPressed` | `SetOverride(0, 0)`: leave the girder group | - |
| `Input.ClosePanelPressed` (local) | `SetOverride(0,"UtilityGirder")` + `SetCamera("GirderCam")` (the camera re-aim that Melange skips online: `[NetSession] FixGirderPanelCamera`, docs/multiplayer-fixes.md) | - |
| `Camera.RotateLeft/Right/Up/Down` (the turn and aim keys in this group) | the GirderCam's orbit; the next move re-reads `look` (0x55a680), so the move axes follow the camera | - |

Message ids (`{id, name}` pairs in the exe's message globals, read from the running game; A and B of the pair had the
same ones for Place to Lower, which is all that was compared). Ids are assigned when names are registered, so
code must look them up by name (`bus::IdOf`):
`Girder.Place` 0x95d8b4 = 0x181af; `Raise.Pressed/Released` 0x95d8bc/c4 = 0x18039/0x184b1; `Lower` 0x95d8cc/d4 =
0x1844e/0x181a1; `Move.Forward` 0x95d8dc/e4 = 0x183b7/0x183ab; `Move.Backward` 0x95d8ec/f4 = 0x184b2/0x18289;
`Move.Left` 0x95d8fc/904 = 0x18045/0x1823c; `Move.Right` 0x95d90c/914 = 0x18046/0x18067; `Input.OpenPanelPressed`
0x95d944 = 0x18325; `Input.ClosePanelPressed` 0x95d94c = 0x180f8; `Girder.Cancel` 0x95d954 = 0x1841e.

Bits 0x40, 0x80, 0x200, 0x400 (rotate the two angles by ±π/8 = 22.5°), 0x800 (small/large) and 0x1000 (a modifier
that turns the rotate bits into moves) are read in 0x558c30 but **never set** (section 3).

## 3. The kit, field by field (GirderKitLogicEntity)

| Offset | Meaning | Evidence |
|---|---|---|
| +0x94..+0x9c | ghost position (the placed girder's position) | 0x55ada0 case 0, 0x55a840 `in_ECX+0x25` |
| +0xac..+0xb4 | target position of the move in progress | 0x558c30 |
| +0xdc..+0xe4 / +0xe8..+0xf0 | move axes `look` (y = 0) and `side` | 0x55a680 |
| +0xf4..+0xfc | the worm's position at activation (reach centre) | 0x55ada0 case 0 (worm +0x38..+0x40) |
| +0x100 / +0x104 | input word now / at the last read | 0x55bac0, 0x55ada0 case 1 |
| +0x10c, +0x120 | the two rotation angles (radians), placed as `{+0x120, +0x10c}` | 0x55a840 `local_1a4` |
| +0x134 | `Weapon.Girder.MaxDistance` (300) | 0x55b460 |
| +0x288 | state: 0 activate, 1 read input, 2-4 the three overlap checks, 6 done | 0x55ada0 |
| +0x28c | template: 0 small (scale 1, camera 30), 1 large (scale 2, camera 60) | 0x558c30, 0x559ca0, 0x55a840 |
| +0x290..+0x297 | check flags: +0x292 land under an edge (latched to +0x291: no place), +0x294 an object in the box (latched to +0x293: no place), +0x297 the move is refused | 0x5590e0 |
| +0x2a8 / +0x2ac | girders this use may place (1) / placed so far | constructor 0x55a5e0 region, 0x55a840 |
| +0x2b8 / +0x2bc | `Water.Level` / `Land.InitialMaxHeight` | 0x55b5e5, 0x55b5fe |

Writers of the rotation and size fields (capstone over 0x558000-0x55c800): +0x10c/+0x120 are written only by the
constructor (0) and by copies from +0x114/+0x128, which only 0x558c30's bit 0x200/0x400/0x40/0x80 branches change;
+0x28c only by the constructor and 0x558cb7 (bit 0x800). A scan of the whole code section for `or [reg+0x100], imm`
found only the six move bits at 0x55bb3f..0x55bd7b.

## 4. Movement, reach and the overlap rules

All measured offline on the solo lease `L-20261207-002431-8dee` (section 7) by `va.press` posts only, reading
`Girder.Position` with `m6t.var` between presses.

- **Start pose.** The ghost appears 40 units in front of the worm (horizontal, along the worm's facing) and 15 above
  its position (`Worm.EyeLevelOffset`): measured rel (5.82, 15, -39.56), |xz| = 40.0, and rel (-9.72, 15, 38.81),
  (17.08, 15, -36.16) on other worms. VERIFIED (`evidence/axr.json`, `g1..g5.json`).
- **Step.** Every move is a step of **6 world units** (0x558c30: `0.3 * 20`), along `look`, `side` or y. A press
  gives one step at once and then one more about every 80 ms (4 sim ticks of 20 ms: the kit reads input in state 1 and
  runs its three overlap checks in states 2-4 before it reads again). Measured holds: 60 ms = 6, 100 ms = 12,
  200 ms = 18, 400 ms = 30, 1000 ms = 78, 5000 ms lower = 384 units (64 steps, 78 ms each). The count a hold gives
  depends on where in the 4-tick cycle the press lands (100 ms gave 12 or 18 in different turns), so a pilot steers in
  a closed loop. VERIFIED (log `[testinput] Girder.Move.Forward.Pressed -> posted` / `.Released`, `axr` v0..v5).
- **Move axes follow the camera.** `look` is the GirderCam's view direction with y zeroed and `side` = look x up,
  re-read at each move (0x55a680). They are **not** snapped to world axes: in the five placement turns forward was
  (-11.04, 0, -4.70), (-2.92, 0, 11.64), (5.13, 0, -10.85)... per 2 steps. `Camera.RotateLeft` held 500 ms turned the
  axes by about 12.4 deg (forward (-12, 0, 0) -> (-11.45, 0, -2.51)). VERIFIED (`axr` v10..v12).
- **Raise / lower** move y by 6 a step, independent of the camera. VERIFIED (`axr` v8..v10: +18, -12).
- **Reach: a box, not a circle.** The target of every move is clamped per axis to the worm's activation position
  +/- `Weapon.Girder.MaxDistance` (300) (0x558b20, +0x134, centre +0xf4): forward held 5 s stopped at x = 519.4 and
  z = -95.35 with the worm at (819.4, 525.8, 204.65), exactly -300 on both axes; raise stopped at y = 825.8 (+300).
  A move against one clamped axis still slides along the other (right held 5 s with z clamped moved x by 148.6 only).
  So the reach is the cube |dx|, |dy|, |dz| <= 300 around the worm (a diagonal reaches 424 horizontally). VERIFIED
  (`axr` v14..v18).
- **Overlap rules (moves).** A step whose ghost box (local +/-30 x, +/-20 y, +/-30 z, 0x559ca0) would touch land or an
  object is refused (+0x297) and the ghost stays: raising into the box of land entity 93 stopped at y = 606.8, and
  lowering over land stopped at y = 285.8. A move that puts the box bottom at or below `Water.Level` (+0x2b8) is
  refused, and above `Land.InitialMaxHeight` + 750 (+0x2bc) too (0x5590e0, static; the water and ceiling cases were
  not reached live). VERIFIED for land (`g1` first try, `axr` v19..v22), static only for water and ceiling.
- **Overlap rules (place).** `Girder.Place` with the ghost touching land places nothing (`TotalNumberPlaced` stays 0,
  no ammo used, the kit stays up): the first try at (878.9, 588.8, 207.5), where `m62.hit` r 40 hits land entities 0
  and 93. Also no place when a land edge sweep hit (+0x291) or an object is in the box (+0x293), or when 45 girders
  are already placed (`Girder.TotalNumberPlaced` < 0x2d, 0x55a840). VERIFIED for land; the 45 limit and the object
  case are static.
- **Angle steps.** There is one: 0. No input on PC changes the angles (section 1), and every placed girder is the
  same axis-aligned land frame: 4x2x4 voxel chunks, bounds 94.1 x 48.1 x 94.1 centred on `Girder.Position` (to 0.05),
  for every girder placed, under several camera yaws. VERIFIED (`m62.hit` frame lines, section 7).

## 5. Where the ghost pose lives (the closed loop)

- `Girder.Position` (Vector) and `Girder.Velocity` are game data variables the kit writes after every accepted move
  (`FUN_00471a00(+0x298, pos)`, 0x55ada0 case 4) and at activation. They are sim data, the same on every machine.
- `Girder.TotalNumberPlaced` (Uint) counts girders placed this match; `Girder.Camera.Occlude` (Int) is the camera's
  occlusion switch; `Girder.AllowMultiple` (Uint, 0 in a normal match, set by mission scripts such as
  `PLAICE-w3d.lub`) decides whether the girder is delayed after use (section 6).

## 6. One girder per use, delays, turn end

- One `Girder.Place` that succeeds ends the kit (+0x2ac reaches +0x2a8 = 1, state 6, 0x55ac30): the worm is back to
  no weapon and the turn **goes on** (the turn clock kept running and the same worm could act). VERIFIED (after a place `test_state` stayed in
  `play` with the same team and over 240 s left, and Skip Go could then be used: the pair run, section 7).
- **One girder a turn.** With `Girder.AllowMultiple` 0 (every normal match) a place delays the girder: 0x55a3f0 sets
  the team's `Inventory<team>.WeaponDelays` entry for item 34 (`FUN_0065a496(0x22, 1)`), unless the weapon's properties
  flag +0x4a is set. This holds even when the rules give unlimited ammo and delay 0: on the pair, right after a place, a
  second legal pick was refused ("the active worm has no kUtilityGirder (none left, or it is delayed this turn)") and
  item 34 was missing from `test_state`'s inventory; each team had it again on its own next turn (teams 0 and 1 both placed
  twice). The same refusal came after all five offline places. VERIFIED. The
  second and third girders of one turn in g2, g4 and g5 (section 7) went down only because the offline match console's
  `SendIntMessage` pick skips that check; **a player cannot do that**, and the pilot must not.
- `Girder.Cancel` before a place backs out to the weapon state without using ammo; after one, it finishes the kit.
  VERIFIED static (0x55bac0); live: Cancel at the end of `axr` left `TotalNumberPlaced` at 0.
- With `AllowMultiple` 1 (mission scripts) the kit stays up after a place and moves the ghost up 40 so the next one
  does not overlap (0x55a840). Static only (no normal match sets it).

## 7. Live evidence

Build: `release-0.21.0` 3725d0d with the private `mentat-harness` TestInput extended to post the `Girder.*` and
`Camera.*` messages (`melange-private` branch `mentat-harness` commit 41c23bf, `va.press Girder.Move.Forward 100` logs
`[testinput] Girder.Move.Forward.Pressed -> posted` ... `.Released -> posted`). Every input was a `va.press` post;
the only other in-match commands were the read-only `m6t.var`, `m62.hit`/`m62.land` probes and the weapon pick.
Map SCHOOLS (Quick Game, 4 human teams), rules armed with `rules.test`: Standard, TurnTime 300 s, no sudden death,
Girder ammo unlimited and delay 0. Game RNG not seeded by us (Quick Game's own seed); nothing in the runs depends on it.

### Offline (solo instance C, lease `L-20261207-002431-8dee`; W was held by other tasks)

Run folder `WUMFix/testenv/.va/runs/L-20261207-002431-8dee/` (logs `C/Melange.log`, shots `re-girder-*.png`), scratch
evidence `scratchpad/rg/evidence/{axr,g1..g5}.json`. The weapon pick offline was the match console's
`SendIntMessage('Weapon.DelayedPanelChanged', 34)` (offline only; the pair used `test_select_weapon`).

| Run | What | Result |
|---|---|---|
| `axr` (turn 1, worm at 819.4, 525.8, 204.65) | 60/100/200/400/1000 ms forward, right, back, left, raise, lower, camera rotate, 5 s holds | steps of 6; reach -300 x, -300 z, +300 y; camera turns the axes (section 4) |
| `g1` first try | target worm + (60, 60, 0) | ghost touching land at (878.9, 588.8, 207.5): `Girder.Place` posted, `TotalNumberPlaced` stays 0 (refused) |

**Five placements at chosen poses, legal picks** (solo instance A, lease `L-20261207-063522-5227`; one girder a turn,
picked with `test_select_weapon`, steered and placed by `va.press` posts). Target = active worm + the offset, the first of
a candidate list whose box and path the land probe found clear. Evidence `scratchpad/rg/evidence/off0..off4.json`:

| # | Turn/team | Offset | Angle asked -> placed | Target | Placed `Girder.Position` | Error | Land frame centre |
|---|---|---|---|---|---|---|---|
| off0 | 1 / 1 | (60, 140, 0) | 0 -> 0 | (551.21, 303.08, -265.15) | (553.55, 304.08, -267.95) | 3.78 | (553.55, 304.15, -267.95) |
| off1 | 2 / 2 | (-120, 180, 60) | 90 -> 0 | (-578.79, 415.73, -144.85) | (-579.11, 412.73, -144.26) | 3.07 | (-579.15, 412.85, -144.25) |
| off2 | 3 / 3 | (150, 200, -150) | 30 -> 0 | (583.70, 373.05, -283.36) | (583.58, 374.05, -283.32) | 1.01 | (583.55, 374.15, -283.35) |
| off3 | 4 / 0 | (60, 140, 0) | -45 -> 0 | (60.25, 457.68, 95.01) | (60.27, 458.68, 95.95) | 1.37 | (60.25, 458.75, 95.95) |
| off4 | 5 / 1 | (60, 140, 0) | 22.5 -> 0 | (79.39, 197.68, 205.04) | (79.08, 198.68, 203.78) | 1.64 | (79.05, 198.75, 203.75) |

`TotalNumberPlaced` went 0 -> 5. Each girder is a new land entity (ids 558..562, `size=4x2x4`, `solidBits=24`, bounds
94.1 x 48.1 x 94.1) in the `m62.hit` lines: the slab is always axis-aligned (angle 0), whatever the camera. Shots
`re-girder-off0..off4.png` (the GirderCam does not frame the slab; the frame lines are the pose evidence).

An earlier run (`L-20261207-002431-8dee`, `g1..g5`) also placed five, 1.4-4.0 units off, but picked them with the match
console, which let it place two or three a turn (section 6). It counts for steering, not for legal play.

### LocalNet pair (A host, B join, lease `L-20261207-040601-f668`)

Run folder `WUMFix/testenv/.va/runs/L-20261207-040601-f668/`. Each girder was picked with `test_select_weapon` on the
machine that owned the turn (`via: "panel"`, the replicated int sender) and steered and placed there by `va.press`
posts only, through both owners.

| # | Turn / owner | Asked angle | Target | Placed `Girder.Position` | Error |
|---|---|---|---|---|---|
| net1 | 1 / B | 0 | (819.6, 230, -1526) | (820.02, 231, -1527.9) | 2.19 |
| net3 | 2 / A | 0 | (1368.2, 270, 992.6) | (1368.07, 267, 990.17) | 3.86 |
| net4 | 3 / B | 45 -> 0 | (511.8, 270, -1523.2) | (511.99, 267, -1522.72) | 3.04 |
| net5 | 4 / A, `Camera.RotateLeft` 800 ms first | -30 -> 0 | (1557.6, 250, 711.2) | (1559.51, 249, 711.2) | 2.16 |

(`net2` was a second pick in turn 1, refused: the girder was delayed, section 6. Its posts did nothing.) At the end both
machines read `Girder.Position` = (1559.50781, 249.000015, 711.204224) and `Girder.TotalNumberPlaced` = 4. `pt desync`:
**PASS**, A compared 14804 and B 14813 ticks, diverged = 0, 4 turn ends equal, no abort, no time-sync line. The steering
camera post replicates too: the axes it turned stayed equal. VERIFIED. Scope: only posted camera inputs were tried; a
real player's mouse on the GirderCam was not.

## 8. The proposed pilot call

```lua
local r = pilot.girder{ pos = {x, y, z}, angle = 0 }   -- world position of the girder's centre; angle in degrees
-- r = { ok = true, pos = {x, y, z}, angle = 0, angleSnapped = false, steps = n }
-- r = { ok = false, why = "reach" | "blocked" | "overlap" | "limit" | "delayed" | "no_ammo" | "not_my_turn" | "turn_end",
--       pos = {x, y, z} }   -- pos: where the ghost is now
```

Run by Mentat's hands on the machine that owns the turn, by posted inputs only:

1. **Check before acting.** `angle` is answered with the nearest allowed step, 0 (`angleSnapped = true` when it was
   not 0 mod 360). `pos` must be within 300 of the worm on each axis (`reach`), above `Water.Level` + 20 and below
   `Land.InitialMaxHeight` + 750 - 20; at most 44 girders placed (`limit`); the worm must have the girder and it must
   not be delayed (`delayed`, `no_ammo`).
2. **Pick** item 34 the way the panel does: `Weapon.DelayedPanelChanged 34` through the replicated int sender 0x5427f0
   (test tools: `test_select_weapon`; never the match console online).
3. **Measure the axes.** Read `Girder.Position`, post one 100 ms `Girder.Raise`, one `Girder.Move.Forward`, one
   `Girder.Move.Right` and read after each: the deltas give up (y), `look` and `side` for this camera (do not rotate
   the camera while steering).
4. **Steer in a closed loop.** Solve the horizontal error in the (look, side) basis; hold each input for
   `n * 80 - 20` ms for n steps of 6 (vertical first, so the ghost climbs out of the land before it travels); re-read
   `Girder.Position` and repeat while any axis is off by more than 3. A round in which an axis wanted a step and did
   not move means `blocked` (land in the way): try another order or give up with the pose reached.
5. **Place.** Post `Girder.Place` once; success is `Girder.TotalNumberPlaced` + 1 within 1.5 s. No increment means
   `overlap` (the final box touches land or an object).

Measured accuracy of this loop: within 4.2 units of the target (half a step on y, the 6-unit grid of the start
offset); offline 1.0-3.8 units off (and 1.4-4.0 in the earlier run), LocalNet 2.2-3.9. The axes
drift while the GirderCam follows a long move (round 0 of net1 and g5 missed by over 20 units; up to four rounds were
needed), so re-measure the axes when a round's miss is large. The pilot should pick targets on
the start pose's 6-unit grid (`worm + (0, 15, 0) + 40*facing + 6*k`) when it needs exact positions.

## 9. What was built

`wum.pilot.girder` ([lua-api.md](../lua-api.md#target-and-girder); `StepGirder` in `src/pilot/logic.h`) is section 8's loop with
two differences, both measured by core-pilot-cursor:

- The probe of the axes is one step forward and one right; up is always y.
- A failed call leaves the kit up and never posts `Girder.Cancel`. After a `Cancel` the worm still held item 34, so a new
  `select` was answered as already taken, no kit came up, and every later try in that turn ended as `blocked` (LocalNet lease
  L-20261208-135809-96b1). With the kit left up, a second try after `overlap` placed the girder (L-20261208-143909-cb7e).
