# Hands: the Ninja Rope (re-rope, Melange 0.21 / Mentat)

What a player's inputs do to the Ninja Rope, what the game sends between machines, the swing model, what can be used
while hanging, and the holds Mentat's pilot should get. Every item is **VERIFIED** (code address and/or game run) or
**OPEN**. Game build #1077; addresses are `WormsMayhem.exe` VAs. Positions are sim units, times are logic ms, 1 tick =
20 ms. The tools, the swing recordings (`tools/rope`) and the test modules (RopeTrace, `va.seq`) are in melange-private.

## 1. Summary

- Weapon id **35** (`kUtilityNinjaRope`). Fire, release and re-fire are all the same press, `Input.FireUtil` (not
  `Input.Fire`). Swing and length are four held inputs.
- Every input goes through the replicated poster. A peer that posts nothing runs the same rope, tick for tick.
- The hook is a straight line: predicted attach points were right to 0.05..0.71 u.
- The swing is a closed formula with no noise: predicted apexes were right to 0.003 u.
- The rope can carry a weapon use: Dynamite, Landmine and Sheep can be used while hanging. Picking any other weapon
  tested **cuts the rope**.

## 2. Inputs

Keys are bound in 0x4de530 (control group "Ninja", switched on when the hook first attaches). All are posted by the
button poster 0x5056b0, which sends them through the replicated sender 0x542740 for the next 20 ms step. Never use the
local dispatcher 0x6910e4 for them: it reaches this machine only. The rope handles them in 0x574730.

| Post | Key | Effect | Status |
|---|---|---|---|
| `Input.FireUtilPressed` / `Released` | fire | idle: fire the hook; attached: release | VERIFIED |
| `NinjaRope.Shorten.On` / `.Off` | W | 4 u per tick shorter (200 u/s), not below 10 | VERIFIED |
| `NinjaRope.Lengthen.On` / `.Off` | S | 4 u per tick longer, not above 450 | VERIFIED |
| `NinjaRope.SwingForward.On` / `.Off` | D | u = +1: pushes the way the worm faces | VERIFIED |
| `NinjaRope.SwingBackward.On` / `.Off` | A | u = -1 | VERIFIED |
| `Rope.SwingX` / `Rope.SwingY` | pad | analog swing, camera-relative (0x571820): do not use in the pilot | code only |
| `NinjaRope.SwingLeft/Right.*` | - | no case in 0x574730 | code only |

Use the names; the message ids are assigned at registration. Pointers of the cached names: FireUtilPressed 0x95e170,
Released 0x95e178, Lengthen 0x95e1a8/b0, Shorten 0x95e1b8/c0, SwingForward 0x95e1c8/d0, SwingBackward 0x95e1d8/e0.

Rules:

- `FireUtilReleased` must arrive between two presses (latch +0x7a), or the second press is ignored.
- Swing and length posts are only taken while attached (mode 3 or 4). One posted earlier is lost, not queued.
- A post is applied by the step at `floor(t/20)*20 + 40` at the latest (measured 30..40 ms after the logged post).
- In the first-person "Head" camera with the worm standing and no strike target, the press only plays an error sound
  (0x573790). Code only.

## 3. Rope state (client-readable)

`NinjaRopeUtilityLogicEntity`, vtable 0x85b07c, instance pointer 0x95e114, update 0x574b30 (every tick). VERIFIED by
RopeTrace against the worm's own position.

| Offset | Meaning |
|---|---|
| +0x20 / +0x24 | begin / end of the pieces, 0x1c bytes each: anchor xyz, length (+0xc; **uninitialised while the hook flies**), bend normal (+0x10). The last piece is the one the worm hangs from |
| +0x38 | mode: 1 idle, 2 hook flying, 3 on land, 4 on an object |
| +0x3c | shots left (-1 unlimited) |
| +0x40, +0x4c | hook velocity, release velocity (u/ms) |
| +0x58 | worm position the swing step wrote |
| +0x64 / +0x65 | lengthen / shorten held |
| +0x70 / +0x74 | swing input, and the one last applied |
| +0x79 / +0x7a | "Ninja" group on / fire latch |
| +0x10c / +0x120 | omega (rad per tick) / theta (0 = hanging) |
| +0x110, +0x114, +0x118 | worm index, worm pitch, worm yaw |

The worm's physics state is 5 on the rope, 2 in flight, 0 standing.

## 4. Firing and attaching (VERIFIED unless marked)

- From the ground: start = feet + (0, 15, 0); `dir = (sin yaw cos aim, sin aim, cos yaw cos aim)`; 20 u per tick; aim
  -0.5236..+1.5708. `wum.game.landRay` along that line gives the attach point.
- Range: the hook dies when it is more than 450 u from the worm's feet. A miss costs no shot: the shot is taken when
  the hook attaches (seen: shots stayed 3 through a miss).
- 5 shots per use (data `Ninja.NumShots`). Releasing with 0 left ends the rope (code only).
- **Re-fire in the air**: the aim is ignored. Yaw stays, and the pitch comes from the horizontal speed `v`:
  `pi/2 - (pi/4) min(v, 0.2)/0.2` when moving the way the worm faces, `pi/2 + ...` otherwise (0x570650). So a re-fire
  goes up to 45 degrees forward and never below that: only land overhead is reachable. Seen once forward: v = 0.0596
  gives a predicted vertical part of 0.9727, the hook had 0.9726. The backward sign was seen with v near 0 only.
- On attach: L = distance feet to anchor; theta = the angle of the eye-to-anchor line; omega from the worm's velocity
  (0 from standing).
- The hook also attaches to crates, drums and payloads (mode 4, 0x5722d0). Code only.
- If the land at the anchor is blown away, the rope releases itself (0x56fb50). Code only.

## 5. The swing (VERIFIED)

Per tick, with L the last piece's length, r the worm-to-anchor distance, u the swing input:

    th += om
    om += -0.06 u / (0.001 r^2 + r)
    if u == 0: om *= 0.99
    om += -0.1 sin(th) / L
    phi  = th + om
    worm = anchor + (-L sin(phi) sin(yaw), -L cos(phi), -L sin(phi) cos(yaw))

Length change: `om *= L_old / L_new`. There is no damping while a swing key is held. The constants come from the data
(`Ninja.SwingAmount` 6e-5, `RotationDamping` 0.99, gravity -0.00025 u/ms2), and the fit gives the same numbers.

Limits of the formula, not modelled above:

- A hull or rope hit on land, a worm or an object reverses the swing: `om = -0.9 om` (code; bounces were seen).
- Land between worm and anchor adds a bend (0x573060) and the worm swings about the new anchor; 0x571600 removes it.
  All fitted and held-out swings had one piece, so **swings with bends are untested**.
- Lengthen and Shorten are refused when the new position collides or loses sight of the anchor. A worm that starts
  against a slope or another worm can stay stuck on the ground.

## 6. Release and landing (VERIFIED)

The release velocity is one more swing step divided by 20 ms. After it the worm flies freely: vertical speed falls by
0.005 u/ms per tick. Fall damage starts at a landing speed of 0.3 u/ms along the surface normal (docs/re/hands-nav.md
of re-nav), which is a drop of 180 u from rest. Pilot rule: release only if the predicted landing speed is below 0.27.

## 7. Weapons on the rope

| Picked while hanging | Rope | Then `Input.Fire` | Status |
|---|---|---|---|
| Dynamite (5) | kept | fired, retreat began, worm still hanging | VERIFIED |
| Landmine (8) | kept | fired, retreat began, worm still hanging | VERIFIED |
| Sheep (15) | kept | fired, retreat began, worm still hanging | VERIFIED |
| Bazooka (1), Grenade (2), Fire Punch (12) | **cut: the worm falls** | nothing while falling | VERIFIED |

The property `CanBeFiredWhenWormMoving` in the weapon data is true for Dynamite, Landmine (two containers), Sheep and
Fire Punch. It explains every row but Fire Punch, so use the list above and not the flag.

Dynamite picked **before** the rope was picked: `Input.Fire` while hanging started the retreat with the rope kept (run
w3, weapon still read 35), and three worms were dead by the next turn, the roper among them. That fits a Dynamite
dropped from the rope, but the control (Fire with only the rope ever picked) was not run: **OPEN**. Firing in flight
after a release is also **OPEN** (not run).

Rows not in the table are **OPEN**: treat every other weapon as "cuts the rope". The picks were made
offline with `Weapon.DelayedPanelChanged` through the Erg test tools; how the pilot picks online is re-arsenal's
recipe.

## 8. Bungee

OPEN pending re-arsenal. What was checked here: the string "bungee" (any case) is in neither the exe nor the game's
Data files, and no `kUtility*` id names one. No bungee hold is proposed.

## 9. Proposed pilot holds

| Hold | Posts |
|---|---|
| `rope.fire{yaw, pitch}` | turn and aim (hands-nav), check `landRay` under 450 u, `Input.FireUtil` 60 ms; done when mode = 3, failed when mode returns to 1 |
| `rope.length{target}` | `Shorten` or `Lengthen` held for `20 * |L - target| / 4` ms; stop if L stops changing (refused) |
| `rope.swing{dir, ms}` | `SwingForward` or `SwingBackward` held; plan with section 5 |
| `rope.release{}` | `Input.FireUtil` 60 ms, at the tick the planner chose, posted 40 ms early |
| `rope.refire{}` | only in flight with the group on; predict with the section 4 air rule |
| `rope.drop{weapon}` | Dynamite, Landmine or Sheep only: pick, wait 1 s, `Input.Fire` |

## 10. Acceptance runs

| Item | Result |
|---|---|
| (a) attach within 5 u | PASS: 0.11..0.38 u over about 10 fires on W; 0.049, 0.286, 0.302, 0.711 u on LocalNet |
| (b) fit on at least 5, predict 5 held-out 3-pump apexes within 15 u | PASS: 6 fit (f2, f4), 6 held out (h3, h4), error at most 0.003 u, apex angles 3..60 degrees. Seeds: f2 102, f4 202, h3 203, h4 204 |
| (c) release without fall damage, 100 u | PASS on W, with limits: three scripted releases landed more than 100 u from the start (horizontally 110.8 f2, 153.2 f4, 120.2 h3; release 40..62 u above the landing) and one landed 107.8 u below its release (h4), all with no health lost. h4 is not a clean fall: it hit something 85 u down, probably a worm parked below, and went on at 0.055 u/ms. A clean 100 u vertical repeat was prepared (tools ready) but W stayed leased to other tasks for over 2 hours |
| (d) LocalNet | PASS: lease L-20261207-024934-e65d (C, D), 4 turns, both owners; attach, shorten, 3 pumps, lengthen, release by the owner's posts. Every rope tick equal on the peer except the uninitialised hook length. `pt desync` PASS, 11169 and 11205 ticks compared, 0 diverged |

W runs: lease L-20261207-021101-40f7, map Multi.DinerMight in an Erg Test; worm placement, weapon pick and the turn
clock pause used the Erg test tools, every rope action was posted. Runs f1 and f3 and those at the first spot were left
out of the fit because the worm was stuck or an earlier script was still running.

Reproduce (b): in melange-private, `cd tools/rope; python fit.py data/f2.json.gz data/f4.json.gz -- data/h3.json.gz data/h4.json.gz`.
