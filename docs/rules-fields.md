# Rules field catalog

The Rules core (Melange 0.18) describes a match's rules as a **rules document**: values for the scalars of the game's
`SchemeData` (the "Game Style") and three numbers for each of its 58 weapon entries. This page is the catalog behind
that document: which fields exist, their types and ranges, and the weapons with their tags. The same tables
(`src/rules/fields.inc`) drive the validator, the Rules tab, the generated JSON Schema and the `rules.schema` RPC.

The tables under "Generated tables" below are written by `rules_fields_selftest --markdown`, and the self-test fails
when they are out of date. Everything else on this page is written by hand.

## What a style holds

A `SchemeData` has 91 fields. The catalog covers the 29 that a rules document may set:

- the 28 scalars (all `i32` except `MineFactoryOn` and `TelepadsOn`, which are bools) and the string
  `AssistedShotLevel`: 29 catalog rows, 28 of them editable (`Special` is listed but not editable: it is 0 in every
  built-in style and its meaning is not known);
- the 58 weapon entries, each a `WeaponSettingsData {Ammo, Crate, Delay}`;
- not covered: `Name`, `Permanent`, `Lock` and `AssistedShotSettings`. A rules document never writes them.

The design called these "26 scalars". A count of `SchemeData` gives 28 scalars plus the string, so the catalog has all
of them and marks `Special` not editable. The catalog is by field name, so a count changes nothing else.

Ranges are the ranges this catalog commits to. Each contains every value used by the 18 built-in styles of
`LOCAL.XOM`, by Kanly, Kanly Melee and Sandworms (the self-test proves it). A range is wider than what those styles
use where the engine plainly allows more; it is not a statement that every value in it was played. What was played is
listed under "Measured in game". The game's own style editor was not walked for 0.18.0, so a label or help text that
says "its exact effect was not measured" describes only what the field name and the built-in values show.

## Weapon values

| Value | Range | Meaning |
|---|---|---|
| `ammo` | -1 to 99 | Shots each worm's team starts with. -1 is infinite, 0 is absent. Values above 9 display as numbers: see below. |
| `crate` | 0 to 100 | The weapon's weight among weapon crates. 0 keeps it out of crates. |
| `delay` | 0 to 20 | Own-team turns the weapon stays greyed at the start of the match: see below. |

A **mystery** entry (the 15 `...Mystery` ones) takes only `crate`: its ammo and delay stay 0 in a rules document. A
mod scheme file's `"*"` entry also reaches mystery entries in the game's data, which is harmless and not stored.

Weapon clones (Acid Spitter, Acid Flask, Crucible, Grave Spade) share their base weapon's three values; see
[weapons.md](weapons.md). Panel cells 29, 39 and 40 are empty in the vanilla panel (clones take them) and cell 41 holds
the Binoculars.

## Delay and ammo

### Delay

`Delay = N` greys the weapon on the weapons panel for the **first N turns of the team**, and the weapon is usable
from the team's turn N + 1. Turn 1 counts. While it is greyed the cell shows the turns still to wait, counting down
from N on the team's first turn (the panel shows `2` on turn 1 and `1` on turn 2 for a Delay of 2). The highlighted
cell's caption says "Delayed".

The count is per team and per **own-team turn**, not per global turn: the team's own turns, one after another. With
two teams in the match one global turn is half a team turn, so a counter that ran per global turn would have shown 2 on
global turn 1 and 0 on global turn 3, and the panel showed 2 and then 1. (The engine keeps the counter as a `u8` per team in
`Inventory<n>.WeaponDelays`.) In a match where each team plays once per round, a team turn is a round; the check could
not tell the two apart, and they differ only when a team skips a round.

So "available from turn N" in a prompt or a rule means `delay = N - 1`.

### Ammo

- A weapon cell with ammo 1 to 9 on a turn it can be used shows no number on the cell; the caption of the highlighted
  cell shows the count as a number before the name ("12 Bazooka", "98 Air Strike", "25 Sheep", "10 Shotgun"). Counts
  above 9 are shown in full as two digits, and 98 was shown after a 99 had been used once.
- Infinite ammo (-1) shows no number at all: the caption is the name alone ("Grenade").
- The catalog's ceiling is 99. The panel's caption draws two digits; no three-digit count was tried. The engine
  keeps each inventory count in an `i8`, so 127 is the most a worm's inventory can hold, and a style editor
  value above that would wrap to a negative: do not exceed 99.
- Greyed cells show their delay, not their ammo, so a delayed weapon's ammo is visible again only once it unlocks.

## Weapon tags

A weapon has at least one tag; the Rules API (`wum.rules.weapons()`) and a prompt such as "melee only for 3 turns, then
airstrikes" use them to name sets of weapons. Tags are a judgement from what the weapon does in play, listed with the
weapons in the table below. "Removing a weapon after N turns" cannot be expressed in a rules document; "available from
turn N" can, as a delay.

| Tag | Weapons |
|---|---|
| `melee` | Baseball Bat, Fire Punch, Prod, No More Nails |
| `airstrike` | Airstrike, Super Airstrike, Fatkins, Alien Abduction, Concrete Donkey (the ones aimed from the sky) |
| `explosive` | anything that explodes for damage: the launchers, the grenades, dynamite, mines, sheep, the airstrikes and more |
| `thrown` | thrown or dropped by the worm: the grenades, Banana Bomb, Dynamite, Gas Canister |
| `ballistic` | fired along a line: Bazooka, Homing Missile, Shotgun, Sniper Rifle, Poison Arrow, Sentry Gun |
| `fire` | Fire Punch (the only fire weapon in the game's weapon list) |
| `animal` | Sheep, Super Sheep, Concrete Donkey |
| `utility` | tools and pickups: Girder, Skip Go, Surrender, Binoculars, crates' utilities, most mystery crates |
| `movement` | moves the worm: Jetpack, Ninja Rope, Parachute, Redbull, Starburst, Super Sheep, three mystery crates |

## Measured in game

Run on a private 0.18.0 build in a test instance, with a copy of the Kanly style whose values were changed for the
check (turn time 15 s, worm health 500) and no change to the real save. Two teams, one human with no input and one CPU
team, each with 4 worms.

| What | Setting | Seen |
|---|---|---|
| Delay 2 (Bazooka), 5 (Holy Hand Grenade), 4 (Air Strike), run 1 | team turn 1, then 2 | greyed with 2, 5, 4; then greyed with 1, 4, 3 |
| Delay 2 (Shotgun) | team turns 2, 3 | greyed with 1; usable |
| Delay 4 (Holy Hand Grenade) | team turns 2, 3, 4 | greyed with 3, 2, 1 |
| Delay 3 (Air Strike) | team turns 2, 3, 4 | greyed with 2, 1; usable |
| Delay 1 (Girder) | team turn 2 | usable |
| Ammo 12 (Bazooka) | team turns 2 to 4 | caption "12 Bazooka" |
| Ammo 25 (Sheep), 10 (Shotgun), 99 (Air Strike) | highlighted cell | "25 Sheep", "10 Shotgun", "98 Air Strike" after one use |
| Ammo -1 (Grenade) | highlighted cell | "Grenade", no number |
| Turn time 15000 | match clock | 15 s turns |

The screenshots are `ld02-run1-*.png` and `ld02-run2-*.png` in the task's evidence folder. A team's turns were global
turns 1, 3, 5, 7: the counter went down once per team turn, not once per global turn.

Not measured: whether a delay counts rounds or own-team turns when a team misses a round; delays above 5; ammo of
100 or more; the effect of `DisplayTime`, `LandTime`, `RopeTime`, `HotSeat`, `TeleportIn`, `WormSelect` and `MineFuse` -1.

## Regenerating

```
build\x86-release\rules_fields_selftest.exe --markdown
```

prints the block below. Paste it between the two marker lines. `python -I scripts/rules-dump-schemes.py LOCAL.XOM
tests/fixtures/rules/local-schemes.json` rebuilds the fixture of the 18 built-in styles (numbers only, no game assets).

## Generated tables

<!-- BEGIN GENERATED (rules_fields_selftest --markdown) -->

### Scheme fields

| Field | Type | Range | Step | Unit | Group | Label | Early read | Editable |
|---|---|---|---|---|---|---|---|---|
| `AssistedShotLevel` | string enum | enum | 1 |  | match | Assisted shot | no | yes |
| `ArtileryMode` | enum | 0 to 1 | 1 |  | worms | Artillery mode | no | yes |
| `TeleportIn` | enum | 0 to 1 | 1 |  | worms | Worm placement | no | yes |
| `Wins` | int | 1 to 9 | 1 |  | match | Rounds to win | yes | yes |
| `WormSelect` | enum | 0 to 1 | 1 |  | worms | Worm select | no | yes |
| `WormHealth` | int | 1 to 1000 | 1 | hp | worms | Worm health | no | yes |
| `RoundTime` | int | 60000 to 3600000 | 1000 | ms | time | Round time | no | yes |
| `TurnTime` | int | 5000 to 300000 | 1000 | ms | time | Turn time | no | yes |
| `Objects` | enum | 0 to 3 | 1 |  | objects | Mines and oil drums | yes | yes |
| `RandomCrateChancePerTurn` | int | 0 to 100 | 1 | % | crates | Crate chance per turn | no | yes |
| `MysteryChance` | int | 0 to 100 | 1 |  | crates | Mystery crate weight | no | yes |
| `WeaponChance` | int | 0 to 100 | 1 |  | crates | Weapon crate weight | no | yes |
| `UtilityChance` | int | 0 to 100 | 1 |  | crates | Utility crate weight | no | yes |
| `HealthChance` | int | 0 to 100 | 1 |  | crates | Health crate weight | no | yes |
| `HealthInCrates` | int | 0 to 500 | 1 | hp | crates | Health per crate | no | yes |
| `Stockpiling` | enum | 0 to 1 | 1 |  | match | Stockpiling | no | yes |
| `SuddenDeath` | enum | 0 to 2 | 1 |  | suddendeath | Sudden death | no | yes |
| `WaterSpeed` | enum | 1 to 3 | 1 |  | suddendeath | Water speed | no | yes |
| `DisplayTime` | enum | 0 to 1 | 1 |  | time | Display time | no | yes |
| `LandTime` | int | 0 to 20000 | 1000 | ms | time | Land time | no | yes |
| `RopeTime` | int | 0 to 20000 | 1000 | ms | time | Rope time | no | yes |
| `FallDamage` | enum | 0 to 1 | 1 |  | worms | Fall damage | no | yes |
| `HotSeat` | int | 0 to 30000 | 1000 | ms | time | Hot seat time | no | yes |
| `Special` | int | 0 | 1 |  | special | Special | no | no |
| `MineFuse` | int | -1 to 10 | 1 | s | objects | Mine fuse | no | yes |
| `HelpPanelDelay` | int | 0 to 10000 | 1000 | ms | time | Weapon help delay | no | yes |
| `MineFactoryOn` | bool | true, false | 1 |  | objects | Mine factory | no | yes |
| `TelepadsOn` | bool | true, false | 1 |  | objects | Telepads | no | yes |
| `WindMaxStrength` | int | 0 to 10 | 1 |  | match | Wind strength | no | yes |

Values of the enum fields:

- `AssistedShotLevel`: `AssistedShot.Beginner` = Beginner, `AssistedShot.Intermediate` = Intermediate, `AssistedShot.Pro` = Pro
- `ArtileryMode`: 0 = Off, 1 = On
- `TeleportIn`: 0 = Off, 1 = On
- `WormSelect`: 0 = Off, 1 = On
- `Objects`: 0 = None, 1 = Mines, 2 = Oil drums, 3 = Mines and oil drums
- `Stockpiling`: 0 = Off, 1 = On
- `SuddenDeath`: 0 = 1 health, 1 = Raise water, 2 = Draw round
- `WaterSpeed`: 1 = Slow, 2 = Medium, 3 = Fast
- `DisplayTime`: 0 = Off, 1 = On
- `FallDamage`: 0 = Off, 1 = On

### Weapons

| Key | Id | Kind | Panel cell | Tags |
|---|---|---|---|---|
| `Airstrike` | 4 | weapon | 15 | airstrike,explosive |
| `BananaBomb` | 7 | weapon | 10 | explosive,thrown |
| `BaseballBat` | 10 | weapon | 14 | melee |
| `Bazooka` | 1 | weapon | 0 | explosive,ballistic |
| `ClusterGrenade` | 3 | weapon | 7 | explosive,thrown |
| `ConcreteDonkey` | 18 | weapon | 27 | airstrike,explosive,animal |
| `CrateShower` | 45 | utility | none | utility |
| `CrateSpy` | 46 | utility | none | utility |
| `DoubleDamage` | 44 | utility | none | utility |
| `Dynamite` | 5 | weapon | 19 | explosive,thrown |
| `FirePunch` | 12 | weapon | 12 | melee,fire |
| `GasCanister` | 16 | weapon | 8 | thrown |
| `Girder` | 34 | utility | 34 | utility |
| `Grenade` | 2 | weapon | 6 | explosive,thrown |
| `HolyHandGrenade` | 6 | weapon | 9 | explosive,thrown |
| `HomingMissile` | 13 | weapon | 1 | explosive,ballistic |
| `Jetpack` | 37 | utility | 33 | utility,movement |
| `Landmine` | 8 | weapon | 18 | explosive |
| `NinjaRope` | 35 | utility | 31 | utility,movement |
| `OldWoman` | 17 | weapon | 21 | explosive |
| `Parachute` | 36 | utility | 30 | utility,movement |
| `Prod` | 11 | weapon | 13 | melee |
| `SelectWorm` | 40 | utility | 37 | utility |
| `Sheep` | 15 | weapon | 20 | explosive,animal |
| `Shotgun` | 9 | weapon | 2 | ballistic |
| `SkipGo` | 38 | utility | 36 | utility |
| `SuperSheep` | 19 | weapon | 23 | explosive,animal,movement |
| `Redbull` | 41 | utility | 32 | utility,movement |
| `Flood` | 14 | weapon | 24 | utility |
| `Armour` | 47 | utility | none | utility |
| `WeaponFactoryWeapon` | 21 | weapon | 28 | explosive |
| `AlienAbduction` | 22 | weapon | 17 | airstrike |
| `Fatkins` | 23 | weapon | 11 | airstrike,explosive |
| `Scouser` | 24 | weapon | 22 | explosive |
| `NoMoreNails` | 25 | weapon | 25 | melee |
| `PoisonArrow` | 26 | weapon | 3 | ballistic |
| `SentryGun` | 27 | weapon | 4 | ballistic |
| `SniperRifle` | 28 | weapon | 5 | ballistic |
| `SuperAirstrike` | 29 | weapon | 16 | airstrike,explosive |
| `BubbleTrouble` | 42 | utility | 35 | utility |
| `Starburst` | 20 | weapon | 26 | explosive,movement |
| `Surrender` | 39 | utility | 38 | utility |
| `Binoculars` | 43 | utility | 41 | utility |
| `MineLayerMystery` | 50 | mystery | none | explosive |
| `MineTripletMystery` | 51 | mystery | none | explosive |
| `BarrelTripletMystery` | 52 | mystery | none | explosive |
| `FloodMystery` | 53 | mystery | none | utility |
| `DisarmMystery` | 54 | mystery | none | utility |
| `TeleportMystery` | 55 | mystery | none | utility,movement |
| `QuickWalkMystery` | 56 | mystery | none | utility,movement |
| `LowGravityMystery` | 57 | mystery | none | utility,movement |
| `DoubleTurnTimeMystery` | 58 | mystery | none | utility |
| `HealthMystery` | 59 | mystery | none | utility |
| `DamageMystery` | 60 | mystery | none | utility |
| `SuperHealthMystery` | 61 | mystery | none | utility |
| `SpecialWeaponMystery` | 62 | mystery | none | utility |
| `BadPoisonMystery` | 63 | mystery | none | utility |
| `GoodPoisonMystery` | 64 | mystery | none | utility |

<!-- END GENERATED -->
