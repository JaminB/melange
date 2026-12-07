# Hands: fuse, bounce and herd (re-fuse)

Task re-fuse of the Mentat build (AI teams). How a worm's adjustable fuse, bounce and herd settings are set by inputs,
where they live, when the engine reads them, which stock items have them, and the pilot calls Mentat needs:
`pilot.fuse(n)`, `pilot.bounce('hi'|'lo')` and `pilot.herd(n)`.

Every item is marked **VERIFIED** (an address, a message id, a log line or a run) or **OPEN** with a reason.
Inferences are marked *(inference)*. Executable: WormsMayhem.exe #1077 (the copy in melange-private/re). Game data:
`WEAPTWK.XOM` from the install, and the live containers read in game (section 5).

Units: milliseconds, sim ticks of 20 ms.

---

## 1. Summary

| Setting | Human input | Message(s) | Stored in | Read at | Stock items | Pilot call | Status |
|---|---|---|---|---|---|---|---|
| Fuse 1..5 s | keys 1-5; the "Fuse" control cycles | `Input.Fuse1Pressed`..`Input.Fuse5Pressed`; `Input.FusePressed` | worm `+0xd4` (u32 seconds) | launch `0x585d0a`: payload LifeTime = fuse x 1000 | Grenade, Cluster Grenade, Banana Bomb | `pilot.fuse(n)` posts `Input.Fuse<n>Pressed` | **VERIFIED** offline and LocalNet |
| Bounce low/high | **none on PC: the feature is dead in the engine** (3.3) | `Input.BouncePressed` (toggle) | worm `+0x126` (bool, 1 = max) | launch `0x585cfb`: payload `+0x6c`, which nothing reads | Grenade, Cluster Grenade | `pilot.bounce(x)` posts `Input.BouncePressed` when `+0x126` differs; needs the two-part G5 sim change (3.3) | vanilla: **VERIFIED absent**; with the G5 change: **VERIFIED**, offline and LocalNet |
| Herd 1..5 | the "Fuse" control cycles (on a herd item) | `Input.FusePressed` | worm `+0xdc` (u32) | fire `0x58322a`: launch count | **none** | `pilot.herd(n)` posts `Input.FusePressed` until `+0xdc` = n | **VERIFIED** on a test item; no stock item has it |

All three live in the **worm's** data container (`Worm.DataNN`), not in the weapon: one fuse is shared by every fuse
weapon of that worm, and it stays set between turns (section 4).

---

## 2. Inputs, messages and the poster

**VERIFIED (static).** Each message id is a static XString global made by a static initialiser
(`PUSH str; MOV ECX, global; CALL 0x68bb9f`); a handler compares an incoming id with `0x68bcce(id, &global)`.

| Message | Who posts it | Handler global(s) |
|---|---|---|
| `Input.FusePressed` / `Input.FuseReleased` | the rebindable "Fuse" control (DEFSAVE `Input.Fuse`, label `FETXT.Control.Fuse`) | fuse entity `0x95ccec`; herd entity `0x95cd5c` |
| `Input.Fuse1Pressed` .. `Input.Fuse5Pressed` | fixed key items `FUN_004de6d0("Input.Fuse<n>Pressed", DIK 2..6, 1)` (keys 1-5); press only, no Released | `0x95ccfc` `0x95cd04` `0x95cd0c` `0x95cd14` `0x95cd1c` |
| `Input.BouncePressed` | **nothing on PC**: DEFSAVE has no Bounce control and no game data names `Input.Bounce` or `AdjustableBounce` | bounce entity `0x95cca4` |
| `Weapon.FuseBounceChanged` | the three entities after a change (local post, for the HUD) | `0x95ccf4` (fuse), `0x95ccac` (bounce), `0x95cd64` (herd) |

All of these go through the input translation service's button poster `0x5056b0` (`thiscall(svc, msgId)`), which
posts through `0x542740(msg, (clock/20 + 1) * 20)`: replicated and stamped for the next sim step online, local
offline. The exceptions are a clock of 0, the blocked list at `0x505270`, and the pause-allowed list at `0x505410`
(posted locally); none of the messages above is on them (**VERIFIED**: the LocalNet run, section 7, replicates them).

The local-only match console dispatch (`Input.*`, `0x6910e4`) is **not** used: its posts are not replicated.

Test posting (melange-private, mentat-harness):
- `va.post Input.<Message>` (TestInput, new in this task): one press-only message through `0x5056b0`. It drives
  `Input.Fuse1Pressed`..`Input.Fuse5Pressed`, which have no Released half (`va.press` needs both).
- `va.press Input.Fuse <ms>` / `va.press Input.Bounce <ms>`: a Pressed/Released pair through the same poster.
- Offline, Controls' `input.drive {hold: ["Input.Fuse" | "Input.Bounce"]}` posts the same pairs.

## 3. The three logic entities

A weapon of the Payload family builds its children in `PayloadWeaponLogicEntity` init `0x582d70`. At
`0x582fa5`-`0x583012` it makes:
- an `AdjustableFuseWeaponLogicEntity` if props `+0x1d0` (HasAdjustableFuse);
- an `AdjustableHerdWeaponLogicEntity` if props `+0x1d2` (HasAdjustableHerd);
- and asserts `!(HasAdjustableFuse && HasAdjustableHerd)` at `0x582fb7`.

It makes **no** `AdjustableBounceWeaponLogicEntity`: no code reads props `+0x1d1` (HasAdjustableBounce); the only
reference is a zero-initialiser (decomp of `0x650000`, line 3521). **VERIFIED** statically, and in game: a posted
`Input.BouncePressed` leaves worm `+0x126` and the payload's `+0x6c` at 0 (run r5, throw `bounce-vanilla`).

The creation pattern is `ent = cdecl 0x639b83(classDesc)`, then `thiscall 0x68dde8(*(0x96d030), ent,
[weaponEntity+0x14])` (attach to the TaskManager `*0x96d030`, whose logic clock in ms is at `+0x38`).

### 3.1 Fuse: `AdjustableFuseWeaponLogicEntity` (class `0x857008`, vtable near `0x857054`)
- Init/subscribe `0x5436f0`; handler `0x543ad0`.
- `Input.FusePressed`: fuse + 1, wrapping 5 -> 1.
- `Input.Fuse<n>Pressed`: fuse = n.
- Setter `0x543960` writes worm `+0xd4`; getter `0x5439f0`. Then it posts `Weapon.FuseBounceChanged` locally.
- **VERIFIED** in game (section 6.1): posts set 3 -> 1, -> 3, -> 5; two `Input.FusePressed` took 5 -> 1 -> 2.

### 3.2 Herd: `AdjustableHerdWeaponLogicEntity` (class `0x857078`)
- Init `0x5440c0`, handler `0x5441e0`.
- `Input.FusePressed` (its own global `0x95cd5c`): herd + 1, wrapping to 1 after `min(5, ammo)`. The ammo comes from
  `0x50d900`; -1 (unlimited) counts as large.
- On creation it clamps herd to the ammo.
- Setter `0x543f50` writes worm `+0xdc`; getter `0x543fe0`. It posts `Weapon.FuseBounceChanged` (`0x95cd64`).
- Herd fire `0x583160`: at `0x58322a`, if props `+0x1d2` the count is WormData(ActiveWormIndex) `+0xdc`, else 1. It
  posts that many launch messages; the count is at `[EDI+0x3c]`.
- **VERIFIED** in game on a test item (section 6.3).

### 3.3 Bounce: `AdjustableBounceWeaponLogicEntity` (class `0x856f94`) and gate G5

**Build #1077 has no working bounce setting.** It is cut in two separate places, so a human cannot set it and no posted
input changes it. Every grenade flies with the **low** (Min) setting.

1. **The input side.** Init `0x543230`, handler `0x5434e0`: `Input.BouncePressed` (`0x95cca4`) toggles worm `+0x126`
   through getter `0x543400` / setter `0x543370`, then posts `Weapon.FuseBounceChanged` (`0x95ccac`). The entity is
   never created (above).
2. **The physics side.** The launch copies worm `+0x126` to payload `+0x6c`, but nothing reads that byte. The only
   bounce response, `0x57ef80(props, useMinSpeed, pos, vel, normal, flag)`, takes the damping from props `+0x180`
   (TangentialMin) and `+0x184` (ParallelMin). Nothing in `.text` reads the Max pair, `+0x188` and `+0x18c`, except their
   reflection accessors (`0x64c714`, `0x64c728`); other reads at those offsets (`0x559ca0`, `0x66364d`, ...) are on
   other classes *(inference; the in-game check below is the proof)*. Callers of `0x57ef80`: the payload's
   bounce `0x580db0` (call at `0x580e46`) and the stock AI's shot simulation `0x4acb10`.

   **VERIFIED** in game (run r2, lease L-20261207-005715-57e4): with part 1 of the change below alone, throws launched
   with payload `+0x6c` = 1 and = 0 flew **identically** (the same segments to 0.01 units).

**G5 change (VERIFIED, sections 6.2 and 7), two parts.** Melange registers no message: `Input.BouncePressed`, its
replication and its handler are the engine's own.

1. Create the bounce entity where vanilla creates the fuse and herd ones, when props `+0x1d1` is set. The probe hooks
   `0x582ff1` (`80 be d2 01 00 00 00`; ESI props, EBX weapon entity), after the fuse child.
2. At the call `0x580e46` (`e8 35 e1 ff ff`; ESI payload, EDI props, `[ESP]` = the props argument), add 8 to the
   argument when payload `+0x6c` is 1 and props `+0x1d1` is set. `0x57ef80` uses that argument only for `+0x180` and
   `+0x184`, so it then reads the Max pair. A payload with `+0x6c` = 0 is untouched: with nobody pressing bounce, every
   flight stays vanilla.

The probe is scratch code (`src/gameplay/refuse_probe.cpp`, `[ReFuse] BounceEntity=1`).

For core (`core-pilot-ext`):
- It changes the sim, so every peer must run it: gate it on the handshake, as FixDrumFuse is.
- It **restores a mechanic that stock WUM does not have**. God is human-possible only (owner, Round 2), so if it ships,
  humans need it too (a Controls binding that posts `Input.BouncePressed`). The stock AI has no high bounce either, so
  CPU1..CPU5 mirror stock only at 'lo'. Whether to ship it is the owner's call; without it, `pilot.bounce` is not
  needed and every throw is 'lo', which is what a human gets. Mentat's solver must use the **Min** damping pair.

## 4. Where the values live, persistence and readback

**VERIFIED.** WormDataContainer (`0x50bdf0(slot)` reads, `0x50be80` edits, slot < 16 check at `0x50bdf5`):

| Field | Offset | Type | Writers |
|---|---|---|---|
| WeaponFuse | `+0xd4` | u32 seconds | fuse entity; Lua `lib_SetupMultiplayerWorm`; stock AI action SetWeaponFuse `0x4b5510` (round(float)) |
| WeaponIsBounceMax | `+0x126` | bool | bounce entity; InitWorms `0x59aad0` sets 0 |
| WeaponHerd | `+0xdc` | u32 | herd entity |
| (weapon) | `+0xf4` | u32 | |
| (team) | `+0x127` | u8 | |

Readers: the launch `0x585330` (below), herd fire `0x58322a`, CommentService `0x5e11b0` (the HUD's
`"%s, %d %s"`), and the network validation `0x689899` ("Weapon fuse does not match"), which compares worm `+0xd4`
between peers.

Launch `0x585330`:
- `0x585cfb`-`0x585d19`: payload `+0x6c` = worm `+0x126` (the bounce setting the payload flies with).
- If props `+0x1d0`: payload `+0x24` (int LifeTime ms) = worm `+0xd4` x 1000 (`IMUL 0x3e8`).
- Then the TaskManager attach at `0x585d2c`.

Persistence (**VERIFIED**, run r5): the values belong to the worm, not to the weapon or the turn.
- A fuse of 5 set on the Grenade in one turn was still 5 in that worm's next turn, and a Cluster Grenade (another fuse
  weapon) launched with LifeTime 5000 without any post (`persist-cluster`).
- The worm container starts at fuse 3, bounce 0 (low), herd 3 in a Quick Game Test (`[refuse] worm` lines, run r1).
- Bounce and herd (run r2): a worm left at bounce 1 was still at 1 at its next turn, and a herd of 5 was still 5.

Readback for the pilot: `WormData(slot) +0xd4 / +0x126 / +0xdc` (`0x50bdf0`), or the engine Lua
`QueryContainer('Worm.DataNN')` fields `WeaponFuse`, `WeaponIsBounceMax`, `WeaponHerd`. *(inference)* a
`wum.game.worms()[i].fuse/bounceMax/herd` read is the cheapest API for Mentat; core-reads owns that.

## 5. Census: which stock items have each flag

**VERIFIED** twice: `WEAPTWK.XOM` (xomtool unpack), and live in game through `wum.sim.weapon(name):get` at Init
(re-fuse-probe, `rf: census` lines, run r5: 28 containers).

| Item | HasAdjustableFuse | HasAdjustableBounce | HasAdjustableHerd | LifeTime | Bounce damping (tangential min/max, parallel min/max) |
|---|---|---|---|---|---|
| Grenade | yes | yes | no | 6000 | 0.70 / 0.80, 0.35 / 0.80 |
| Cluster Grenade | yes | yes | no | 6000 | 0.40 / 0.60, 0.30 / 0.80 |
| Banana Bomb | yes | no | no | 6000 | 0.60 / 0.70, 0.60 / 0.80 |
| every other item | no | no | no | | |

**No stock item has HasAdjustableHerd.** The herd path was tested on the Bazooka with HasAdjustableHerd set by the
test mod (section 6.3). A mod item that sets it is the only user of `pilot.herd`.

## 6. Offline runs (instance W)

Map Multi.DesertOasis, two human teams of one worm. Every fuse, bounce, herd, aim and fire input was posted. The weapon
pick and the worm's start position came from the core test tools (`level.test.selectWeapon`, `level.test.placeWorm`),
and the turns were ended with them too. The test mod gave the Grenade no crater, damage or push.

### 6.1 Fuse: VERIFIED (run r5, lease L-20261207-073950-ca86)

Ticks from the launch to `Payload.Deleted` (1 tick = 20 ms):

| Post | Payload LifeTime | Ticks | Time |
|---|---|---|---|
| `Input.Fuse1Pressed` | 1000 | 50 | 1000 ms |
| `Input.Fuse3Pressed` | 3000 | 150 | 3000 ms |
| `Input.Fuse5Pressed` | 5000 | 250 | 5000 ms |
| none, Cluster Grenade on the next turn (keeps 5) | 5000 | 250 | 5000 ms |
| `Input.FusePressed` twice (5 -> 1 -> 2) | 2000 | 100 | 2000 ms |

### 6.2 Bounce with the G5 change: VERIFIED (run r5, same lease)

Grenade, fuse 5, aimed straight down (-1.57) from one spot, full power (0.633 units/ms). The throws alternated high and
low. "Travel" is the horizontal distance from the first bounce to where the grenade rests or enters the sea.

| Throws | Setting | Speed after bounce 1 | Travel |
|---|---|---|---|
| hi-0, hi-1 | high | 0.514, 0.514 | 391.8, 391.8 |
| hi-2, hi-3, hi-4 | high | 0.514 each | 439.1 each, into the sea |
| lo-0, bounce-vanilla | low | 0.228, 0.228 | 100.8, 100.8 |
| lo-2, lo-3, lo-4 | low | 0.228 each | 99.0 each |
| lo-1 (not counted: power 0.448) | low | 0.164 | 66.8 |

- Rows 1 and 3 share one heading, rows 2 and 4 another; the launch velocities differ by 0.0005.
- `lo-1` is left out because its charge was cut short: the box was slow and the 5000 ms wall-clock hold ended before
  the charge was full. `bounce-vanilla` takes its place: the same launch, flag 0, thrown before the G5 change was
  switched on. It flew exactly like `lo-0`, which also shows that the change leaves a low throw alone.
- The direction is the one the fields predict: Min 0.70 / 0.35 loses more speed than Max 0.80 / 0.80.
- Run r4's bounce throws do not count: they were weak throws that reached the sea.

### 6.3 Herd: VERIFIED on a test item (run r4, lease L-20261207-063852-2af5)

Bazooka with HasAdjustableHerd set by the test mod, unlimited ammo. Launches come 26 ticks apart.

| Posts of `Input.FusePressed` | Worm `+0xdc` read back | Rockets launched |
|---|---|---|
| 0 | 3 | 3 |
| 2 | 5 | 5 |
| 1 more (wraps) | 1 | 1 |

## 7. LocalNet run: VERIFIED (run n1, lease L-20261207-035847-dacd, A + B)

Six turns, each driven by its owner's posts (`[ReFuse] BounceEntity=1` on both peers; va-kit picked the weapons):

| Turns | Owner's posts | Launched on both peers |
|---|---|---|
| 1, 2 | `Input.Fuse2Pressed`, bounce on, bounce off, fire | Grenade, LifeTime 2000, low |
| 3, 4 | `Input.FusePressed` twice, fire | Bazooka, herd 3 -> 5, 5 rockets |
| 5, 6 | `Input.Fuse2Pressed`, bounce on, fire | Grenade, LifeTime 2000, high |

`pt desync`: **PASS**, 10943 and 10928 ticks compared, 0 diverged. The two peers' probe and test-mod lines (211: worm
fields, launches, every bounce position) are identical apart from pointers.

## 8. Proposed pilot calls

```lua
-- Posts Input.Fuse<n>Pressed (replicated). n in 1..5. Applies to the active worm's current fuse weapon; the value
-- is the worm's, so it holds for its other fuse weapons and later turns. Read back: worm +0xd4 == n.
pilot.fuse(n)
-- 'hi' = WeaponIsBounceMax 1 (the Max damping pair: bouncier), 'lo' = 0 (stock). Posts one Input.BouncePressed (a toggle)
-- only when worm +0x126 differs. Needs the G5 change (3.3) on every peer; without it, 'lo' is a no-op and 'hi' fails "no-bounce".
pilot.bounce('hi' | 'lo')
-- Posts Input.FusePressed until worm +0xdc == n (at most min(5, ammo) presses; it wraps to 1). Only on an item with
-- HasAdjustableHerd (none in stock); otherwise it fails "no-herd" (on a fuse item that press would change the fuse).
pilot.herd(n)
```

Timing: the messages are stamped for the next sim step (`(clock/20 + 1) * 20`). A setting must be posted before the
fire press: the launch reads the worm's value at `0x585330`. Post, wait one tick, read back, then fire. Select the weapon first: the handler
lives on the selected weapon's entity. A post during the
fire charge should be fine *(inference: the entity handles it the same; not tested)*.

Hold the fire charge in **sim ticks**, not wall-clock time: in runs r4 and r5 a slow machine cut wall-clock holds short,
and the throws went out weak.

## 9. Tools and evidence

- `modules/va/testinput.cpp` (melange-private, mentat-harness): `va.post`.
- `testmods/re-fuse-probe` (melange-private): the census, HasAdjustableHerd on the Bazooka, a test Grenade with no
  crater, damage or push, and the events' ticks.
- Scratch probe (branch `scratch-m21-re-fuse`, `src/gameplay/refuse_probe.cpp`): the launch, herd and children hooks,
  the G5 bounce entity, the worm field tracker and the projectile segments.

- Drivers: `tools/fuse` (melange-private): `refuse-local.mjs` (offline), `refuse-net.sh` (pair), `ana.mjs` (tables).
- Logs: `testenv/.va/runs/<lease>/<instance>/Melange.log` for the leases above.
