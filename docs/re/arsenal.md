# The arsenal (re-arsenal, Melange 0.21 / Mentat)

Every weapon, utility and crate effect of WUM build #1077: what it is, how a player uses it, and what a player sees.
Addresses are `WormsMayhem.exe` VAs; times are sim ms (1 tick = 20 ms); distances are sim units. The same rows for
programs: [arsenal.json](arsenal.json). Both tables below and the JSON come from `tools/re-arsenal/census.py`; the
hand-written part is `tools/re-arsenal/recipes.json`. Test runner: `tools/playtest/scenarios/re-arsenal.mjs`.

Statuses: **VERIFIED** seen in a game run (the lease id is given); **CODE ONLY** read from the code, effect not seen;
**OWNED BY** another page has the recipe.

## Summary

- The panel (0x920e58) is the only place to pick an item. Everything else (Double Damage, Crate Shower, Crate Spy, Armour,
  Low Gravity and the other mystery effects) works the moment its crate is collected. There is nothing to press.
- **Bungee is not in WUM.** No "bungee" or "bungie", in ASCII or UTF-16, in the exe or any of the 2803 game files; no
  id, container, input message or logic entity.
- Also not in WUM: the Teleport weapon and the Bridge Kit (containers with no id or cell), Mad Cow, Homing Pidgeon and
  Doctor's Strike (names only).
- Ids 30 and 31 (Cluster Bomb, Bananette) are sub-munitions and are never picked.
- On screen the Redbull (41) is called "Icarus Potion", and Change Worm (40) "Worm Select".

## Posting rules

- Pick: `Weapon.DelayedPanelChanged <id>` through the replicated int sender. **Never send ids 44..47 (crash) or the
  mystery ids: they have no container.**
- Press: the button poster 0x5056b0 (`Input.FirePressed` / `Released`), which replicates like a key. Never the local
  dispatcher 0x6910e4: it desyncs.
- TAB (`Input.WormSelectCyclePressed`) has no release: one post. In the private test build that is `va.post`
  (`va.tap` in the runs below; the same poster).
- Wait in sim time, not wall time. A stalled frame (8..15 s were seen) otherwise eats the gap between two presses.
- Damage and poison are applied at the end of the turn: compare health with the start of the next turn.

## Recipes and what a human sees

Runs (folders under `testenv/.va/runs`): L-20261207-032712-f9e5, L-20261207-053734-4b11, L-20261207-065005-be90,
L-20261207-074123-ebdb, L-20261207-084555-9a46. Map Diner Might, three teams of two.

<!-- recipes:begin -->
| id | name | recipe | what a human sees | status, evidence |
|---:|---|---|---|---|
| 5 | `kWeaponDynamite` | Pick it, face it, tap Input.Fire (150 ms), then walk away: 5 s retreat (RetreatTimeOverride 5000). Blast about 5 s after the press | the stick at the worm's tail with a countdown number over it, then a large blast | **VERIFIED**: L-20261207-053734-4b11 dynamite: 75 damage to each worm close by; online: L-20261207-094043-4a70 |
| 8 | `kWeaponLandmine` | Pick it, tap Input.Fire, walk away. It arms, then goes off on its own fuse once a worm comes near | the mine on the ground; it blinks and beeps when triggered | **VERIFIED**: L-20261207-053734-4b11 landmine: Projectile:Landmine left on the ground; L-20261207-032712-f9e5 landmine: Payload.Expire and Explosion next to the target |
| 9 | `kWeaponShotgun` | Pick it, aim, tap Input.Fire, wait, aim again, tap Input.Fire: two shots, the turn ends after the second. Space the presses by 4 s of sim time: shorter was only tried while the game stalled and lost the second shot. GameLogic.GunWaiting is sent between the shots | two flashes, the crater and the damage number of each shot (-25 on a full hit at 40 u); no projectile to see | **VERIFIED**: L-20261207-053734-4b11 shotgun: two presses 4 s apart, target 400 -> 374, turn ended; online: L-20261207-094043-4a70, two shots, GameLogic.GunWaiting |
| 10 | `kWeaponBaseballBat` | Pick it, stand 9..14 u from the target, face it, tap Input.Fire (200 ms); aim sets the launch angle | the swing and the target flying off | **VERIFIED**: L-20261207-053734-4b11 baseballbat at 12 u: 30 damage, target moved; L-20261207-032712-f9e5: a miss when not close |
| 11 | `kWeaponProd` | Pick it, stand about 9 u from the target, face it, tap Input.Fire | the poke; the target is pushed, no damage | **VERIFIED**: L-20261207-053734-4b11 prod: target moved 19 u, no damage beyond poison; L-20261207-032712-f9e5 prod: Damage.Impulse |
| 12 | `kWeaponFirePunch` | Pick it, stand about 9 u from the target, face it, tap Input.Fire | the worm punches upwards in flames; the target is thrown | **VERIFIED**: L-20261207-053734-4b11 firepunch: target moved 33 u, 30 damage at the turn end |
| 14 | `kWeaponFlood` | Pick it, tap Input.Fire. Ends the turn. 0x555db0: launch delay, then Flood.RainDuration, then Flood.FloodDuration | a cut to a purple storm cloud with lightning (Flood.CutCamera), then the water rises | **VERIFIED**: L-20261207-032712-f9e5 flood: water 0 -> 43 |
| 16 | `kWeaponGasCanister` | Pick it, aim, hold Input.Fire for power (500 ms tried), release | the canister, then a green gas cloud; worms in it go green and lose 10 a turn | **VERIFIED**: L-20261207-032712-f9e5 and L-20261207-053734-4b11 gascanister: explosion, Worm.Poison/ApplyPoison |
| 20 | `kWeaponStarburst` | Pick it, tap Input.Fire: the fuse runs 3.5 s (0xdac, 0x5890e0), then the worm rides the rocket with a 30 s clock; steer while flying; tap Input.Fire again after the fuse to detonate (a press before that is ignored, 0x588c10). Timer.TurnTimedOut or drowning also ends it. The user dies | the worm strapped to a rocket with a lit fuse; it flies, then blows up with the worm in it | **VERIFIED**: L-20261207-053734-4b11 starburst: Fire, 5.2 s, Fire: Explosion, Worm.Vapourize, user dead |
| 21 | `kWeaponFactoryWeapon` | Pick it, for a powered factory weapon: aim, hold Input.Fire for power, release. Other factory designs may be thrown or target-picked like the stock class they copy | the team's own named weapon (its name shows on the banner, e.g. "Trooper") | **VERIFIED**: L-20261207-032712-f9e5 factoryweapon: 450 ms hold, cluster and poison payload blasts |
| 25 | `kWeaponNoMoreNails` | Pick it, stand about 9 u from the target, face it, tap Input.Fire | the hammer blow (a mallet icon); dirt flies (DirtBall entities); small damage | **VERIFIED**: L-20261207-053734-4b11 nomorenails: 15 damage to the worm hit, DirtBallLogicEntity x2 |
| 26 | `kWeaponPoisonArrow` | Pick it, aim, hold Input.Fire for power (500 ms tried), release | the arrow, a green cloud where it hits ("... is a bio-hazard."), poisoned worms lose 10 a turn | **VERIFIED**: L-20261207-032712-f9e5 and L-20261207-053734-4b11 poisonarrow: Projectile:PoisonArrow, poison on the worms near the hit |
| 27 | `kWeaponSentryGun` | Pick it, stand at rest on flat ground, tap Input.Fire. Refused (nothing happens) unless the worm is still and five points 16..36 u ahead are flat land (normal y >= 0.7071) and free (0x56e190). Then retreat | the gun on its stand; it shoots by itself at enemies that move near it in later turns | **VERIFIED**: L-20261207-053734-4b11 sentrygun on flat ground: NewSentryGunLogicEntity created; it fired in later turns; L-20261207-032712-f9e5: refused on rough ground |
| 38 | `kUtilitySkipGo` | Pick it, tap Input.Fire: the turn ends | a comment such as "Haha, maybe i'll start trying next turn!" | **VERIFIED**: L-20261207-032712-f9e5 and L-20261207-053734-4b11 skipgo: SkipGo.Launched, Timer.EndTurn; online: L-20261207-094043-4a70 |
| 39 | `kUtilitySurrender` | Pick it, tap Input.Fire; 3.5 s later (0x58bb30, 0x58b910) the team surrenders (WormManager.SurrenderTeam 0x5b4d00) | the "Surrender" banner with a white flag, then the team is out | **VERIFIED**: L-20261207-053734-4b11 surrender as first case of a three-team match: Team.Surrender, the other two teams play on; L-20261207-032712-f9e5: as the last team it ends the match |
| 40 | `kUtilityChangeWorm` | Pick it, tap Input.Fire, then Input.WormSelectCyclePressed (TAB) until the wanted worm is active; any move, jump or Input.WormSelectAcceptPressed takes it. Does not end the turn. Cycling is refused while a worm of the team is in state 7 or 8 (0x59a4d0) | "Worm Select" with two blue arrows over the worm; the camera goes to the next worm of the team | **VERIFIED**: L-20261207-053734-4b11 changeworm: active worm 2 -> 3, turn went on; online: L-20261207-094043-4a70 |
| 41 | `kUtilityRedbull` | Pick it, tap Input.Fire to drink (2.5 s or more), jump, then tap Input.JumpPressed in the air: each tap is a wing flap (0x587dc0 state 3). Drinking also cures poison (Worm.Antidote). Does not end the turn | "Icarus Potion" on the banner; the worm drinks, then flaps wings in the air | **VERIFIED**: L-20261207-065005-be90 redbull: worm climbed in the air from y 83 to 140 by two more taps; online: L-20261207-094043-4a70 |
| 42 | `kUtilityBubbleTrouble` | Pick it, tap Input.Fire: the bubble stands at once. Does not end the turn | a large pink bubble round the worm that lasts into later turns | **VERIFIED**: L-20261207-032712-f9e5 and L-20261207-053734-4b11 bubbletrouble: Bubble.Created, BubbleTroubleLogicEntity; online: L-20261207-094043-4a70 |
| 44 | `kUtilityDoubleDamage` | Collect the crate: sets data DoubleDamage = 1 for this turn (0x5c9800 case 0x2c); 0 again in the next turn | "Double Damage" over the worm | **VERIFIED**: L-20261207-074123-ebdb crate-doubledamage: DoubleDamage=1, then 0 |
| 45 | `kUtilityCrateShower` | Collect the crate: crates drop over the map (case 0x2d) | "Equipment drop!", then falling crates everyone sees | **VERIFIED**: L-20261207-074123-ebdb crate-crateshower: banner, more crates in the later turns |
| 46 | `kUtilityCrateSpy` | Collect the crate: case 0x2e, 0x5c8b20; CrateSpy.UpdateTexts refreshes the labels | "Crate Spy"; in the collecting team's later turns each crate carries a label such as "1x Land Mine". Nobody knows a crate's contents without it | **VERIFIED**: L-20261207-074123-ebdb crate-cratespy, and the labels in crate-lowgravity-b.png (same team, next turn) |
| 47 | `kUtilityArmour` | Collect the crate: Armour.Collected with the worm's slot (case 0x2f); from then on damage to it is cut by Armour.ProtectionPercentage (0x548fc0) | "Armour" over the worm; the cross by its health turns into a shield | **VERIFIED**: L-20261207-084555-9a46 crate-armour: Armour.Collected and the shield icon; 0x548fc0 (the cut itself: code only) |
| 50 | `kMysteryMineLayer` | Collect the crate: case 0x32: five random mines dropped | the mystery crate burst and a comment, then mines on the ground | **VERIFIED**: L-20261207-084555-9a46 mystery-minelayer: GameLogic.CreateRandomMine (5 mines) |
| 51 | `kMysteryMineTriplet` | Collect the crate: case 0x33: up to three of the map's mines go off | the mystery crate burst and a comment, then mine blasts | **VERIFIED**: L-20261207-084555-9a46 mystery-minetriplet: Payload.Arm/Expire, Explosion |
| 52 | `kMysteryBarrelTriplet` | Collect the crate: case 0x34: up to three of the map's barrels blow up | the mystery crate burst and a comment, then barrel blasts | **CODE ONLY**: L-20261207-084555-9a46 mystery-barreltriplet was collected, but that map had no barrel |
| 53 | `kMysteryFlood` | Collect the crate: case 0x35: a Flood | the mystery crate burst and a comment, then the storm and rising water | **VERIFIED**: L-20261207-074123-ebdb mystery-flood: Flood.* messages, rain, worms drowned |
| 54 | `kMysteryDisarm` | Collect the crate: case 0x36: ammo taken at random from the team | the mystery crate burst and a comment; the panel shows less ammo | **CODE ONLY**: L-20261207-074123-ebdb mystery-disarm was collected; the ammo was not read back |
| 55 | `kMysteryTeleport` | Collect the crate: case 0x37: the worm is moved elsewhere (MysteryTeleport.End) | the worm vanishes and appears elsewhere | **VERIFIED**: L-20261207-084555-9a46 mystery-teleport: MysteryTeleport.End, Worm.OverridePhysics |
| 56 | `kMysteryQuickWalk` | Collect the crate: case 0x38: Worm.VelocityScale 2 for the turn | the worm walks twice as fast | **VERIFIED**: L-20261207-074123-ebdb mystery-quickwalk: VelocityScale=2, then 1 |
| 57 | `kMysteryLowGravity` | Collect the crate: LowGravityLogicEntity: data Low.Gravity.Multiplier 1 -> 0.5 for the turn (0x5ca1f0 case 0x39) | the crate text; jumps and shots fly further | **VERIFIED**: L-20261207-074123-ebdb and L-20261207-084555-9a46 crate-lowgravity: multiplier 0.5, then 1 |
| 58 | `kMysteryDoubleTurnTime` | Collect the crate: case 0x3a: more time on this turn's clock | the turn clock jumps up | **VERIFIED**: L-20261207-074123-ebdb mystery-doubleturntime: clock at 94 of a 90 s turn after collecting |
| 59 | `kMysteryHealth` | Collect the crate: case 0x3b: +25 health | the health number goes up | **VERIFIED**: L-20261207-074123-ebdb mystery-health: 400 -> 425 |
| 60 | `kMysteryDamage` | Collect the crate: case 0x3c: -25 health; ends the turn | the damage number | **VERIFIED**: L-20261207-074123-ebdb mystery-damage: 400 -> 375, turn ended |
| 61 | `kMysterySuperHealth` | Collect the crate: case 0x3d: +100 health | the health number goes up | **VERIFIED**: L-20261207-074123-ebdb mystery-superhealth: 400 -> 500 |
| 62 | `kMysterySpecialWeapon` | Collect the crate: case 0x3e: one of three special weapons, at random | the mystery crate burst and a comment; the weapon is in the panel | **CODE ONLY**: L-20261207-074123-ebdb mystery-specialweapon was collected; the inventory was not read back |
| 63 | `kMysteryBadPoison` | Collect the crate: case 0x3f: every worm of the collector's team is poisoned | green worms that lose 10 a turn | **VERIFIED**: L-20261207-084555-9a46 mystery-badpoison: Worm.Poison; 0x5ca1f0 case 0x3f (team test ==) |
| 64 | `kMysteryGoodPoison` | Collect the crate: case 0x40: every worm of the other teams is poisoned | green worms that lose 10 a turn | **VERIFIED**: L-20261207-074123-ebdb mystery-goodpoison: the four enemies lost 10, the own team none |
<!-- recipes:end -->

## Online

LocalNet pair, lease L-20261207-094043-4a70 (C hosts, D joins, build 0.20.0 + private test modules). The turn's owner
posted everything and the other machine nothing: Skip Go, Shotgun (two shots), Redbull, Change Worm (active worm 1 -> 2),
Dynamite, Bubble Trouble. `pt desync`: **PASS** (13263 and 13271 hashes compared, 0 diverged; the six turn ends equal).

## The census

Class is the container's, aim class comes from its flags, "Beginner" is the default scheme (ammo/crate odds), "in styles"
counts the stock game styles that include the item, "stock AI" is the planner of the game's own AI that uses it.

<!-- census:begin -->
| id | name | cell | class | aim class | family | stock AI | Beginner ammo/crate | in styles | availability | owner | status |
|---:|---|---:|---|---|---|---|---|---:|---|---|---|
| 0 | `kWeaponOneBeforeFirst` | | | | sentinel | | | | not an item | | |
| 1 | `kWeaponBazooka` | 0 | Payload | parabolic | parabolic | projectile | inf/0 | 18/18 | panel | done before Mentat (P:V7, WumBot; pt turn fire) | VERIFIED |
| 2 | `kWeaponGrenade` | 6 | Payload | parabolic | fuse/bounce | projectile | inf/0 | 17/18 | panel | re-fuse | OWNED BY re-fuse |
| 3 | `kWeaponClusterGrenade` | 7 | Payload | parabolic | fuse/bounce | projectile | 3/20 | 16/18 | panel | re-fuse | OWNED BY re-fuse |
| 4 | `kWeaponAirstrike` | 15 | Payload | target-line | cursor/strike | strike | 0/50 | 16/18 | panel | re-cursor | OWNED BY re-cursor |
| 5 | `kWeaponDynamite` | 19 | Payload | placed | placed | close | 1/50 | 16/18 | panel | re-arsenal | VERIFIED |
| 6 | `kWeaponHolyHandGrenade` | 9 | Payload | parabolic | fuse/bounce | projectile | 1/50 | 14/18 | panel | re-fuse | OWNED BY re-fuse |
| 7 | `kWeaponBananaBomb` | 10 | Payload | parabolic | fuse/bounce | projectile | 0/50 | 15/18 | panel | re-fuse | OWNED BY re-fuse |
| 8 | `kWeaponLandmine` | 18 | Payload | placed | placed | close | 2/50 | 14/18 | panel | re-arsenal | VERIFIED |
| 9 | `kWeaponShotgun` | 2 | Gun | hitscan | hitscan | direct | 3/50 | 17/18 | panel | re-arsenal | VERIFIED |
| 10 | `kWeaponBaseballBat` | 14 | Melee | melee | melee | close | 1/50 | 15/18 | panel | re-arsenal | VERIFIED |
| 11 | `kWeaponProd` | 13 | Melee | melee | melee | close | inf/0 | 15/18 | panel | re-arsenal | VERIFIED |
| 12 | `kWeaponFirePunch` | 12 | Melee | melee | melee | close | inf/0 | 16/18 | panel | re-arsenal | VERIFIED |
| 13 | `kWeaponHomingMissile` | 1 | HomingPayload | homing | homing | projectile (cond.) | 1/50 | 16/18 | panel | re-cursor | OWNED BY re-cursor |
| 14 | `kWeaponFlood` | 24 | BaseWeapon | placed | turn utility | flood | 0/70 | 9/18 | panel | re-arsenal | VERIFIED |
| 15 | `kWeaponSheep` | 20 | JumpingPayload | walker | walker/flyer | animal | 1/50 | 18/18 | panel | re-walkers | OWNED BY re-walkers |
| 16 | `kWeaponGasCanister` | 8 | Payload | parabolic | parabolic | projectile | 2/70 | 14/18 | panel | re-arsenal | VERIFIED |
| 17 | `kWeaponOldWoman` | 21 | Payload | placed | walker/flyer | animal | 0/50 | 16/18 | panel | re-walkers | OWNED BY re-walkers |
| 18 | `kWeaponConcreteDonkey` | 27 | Payload | target-point | cursor/strike | strike | 0/10 | 11/18 | panel | re-cursor | OWNED BY re-cursor |
| 19 | `kWeaponSuperSheep` | 23 | FlyingPayload | flyer | walker/flyer | animal | 0/50 | 14/18 | panel | re-walkers | OWNED BY re-walkers |
| 20 | `kWeaponStarburst` | 26 | FlyingPayload | flyer | walker/flyer | animal | 0/0 | 7/18 | panel | re-arsenal | VERIFIED |
| 21 | `kWeaponFactoryWeapon` | 28 | Payload | parabolic | parabolic | no | 2/50 | 17/18 | panel | re-arsenal | VERIFIED |
| 22 | `kWeaponAlienAbduction` | 17 | BaseWeapon | placed | cursor/strike | no | 0/10 | 12/18 | panel | re-cursor | OWNED BY re-cursor |
| 23 | `kWeaponFatkins` | 11 | Payload | target-line | cursor/strike | strike | 0/10 | 12/18 | panel | re-cursor | OWNED BY re-cursor |
| 24 | `kWeaponScouser` | 22 | Payload | placed | walker/flyer | animal | 0/50 | 8/18 | panel | re-walkers | OWNED BY re-walkers |
| 25 | `kWeaponNoMoreNails` | 25 | Melee | melee | melee | no | 1/50 | 10/18 | panel | re-arsenal | VERIFIED |
| 26 | `kWeaponPoisonArrow` | 3 | Payload | parabolic | parabolic | projectile | 0/70 | 14/18 | panel | re-arsenal | VERIFIED |
| 27 | `kWeaponSentryGun` | 4 | SentryGun | placed | placed | no | 0/10 | 14/18 | panel | re-arsenal | VERIFIED |
| 28 | `kWeaponSniperRifle` | 5 | Gun | hitscan | hitscan | direct | 1/0 | 12/18 | panel | re-cursor | OWNED BY re-cursor |
| 29 | `kWeaponSuperAirstrike` | 16 | Payload | target-line | cursor/strike | strike | 0/10 | 13/18 | panel | re-cursor | OWNED BY re-cursor |
| 30 | `kWeaponClusterBomb` (sub-munition of 3) |  | Payload | placed | fuse/bounce | no |  | 0/18 | never selectable: spawned by its parent | re-fuse | OWNED BY re-fuse |
| 31 | `kWeaponBananette` (sub-munition of 7) |  | Payload | placed | fuse/bounce | no |  | 0/18 | never selectable: spawned by its parent | re-fuse | OWNED BY re-fuse |
| 32 | `kWeaponOneAfterLast` | | | | sentinel | | | | not an item | | |
| 33 | `kUtilityOneBeforeFirst` | | | | sentinel | | | | not an item | | |
| 34 | `kUtilityGirder` | 34 | BaseWeapon | placed | girder | no | 0/0 | 15/18 | panel | re-girder | OWNED BY re-girder |
| 35 | `kUtilityNinjaRope` | 31 | BaseWeapon | placed | rope | no | 0/0 | 14/18 | panel | re-rope | OWNED BY re-rope |
| 36 | `kUtilityParachute` | 30 | BaseWeapon | placed | flight | no | 4/50 | 18/18 | panel | re-flight | OWNED BY re-flight |
| 37 | `kUtilityJetpack` | 33 | BaseWeapon | placed | flight | no | 3/50 | 17/18 | panel | re-flight | OWNED BY re-flight |
| 38 | `kUtilitySkipGo` | 36 | BaseWeapon | placed | turn utility | skip | inf/0 | 17/18 | panel | re-arsenal | VERIFIED |
| 39 | `kUtilitySurrender` | 38 | BaseWeapon | placed | turn utility | no | 0/0 | 10/18 | panel | re-arsenal | VERIFIED |
| 40 | `kUtilityChangeWorm` | 37 | BaseWeapon | placed | turn utility | no | 2/50 | 15/18 | panel | re-arsenal | VERIFIED |
| 41 | `kUtilityRedbull` | 32 | BaseWeapon | placed | turn utility | no | 0/50 | 13/18 | panel | re-arsenal | VERIFIED |
| 42 | `kUtilityBubbleTrouble` | 35 | BaseWeapon | placed | turn utility | no | 0/50 | 14/18 | panel | re-arsenal | VERIFIED |
| 43 | `kUtilityBinoculars` | 41 | BaseWeapon | placed | cursor/strike | no | 5/50 | 17/18 | panel | re-cursor | OWNED BY re-cursor |
| 44 | `kUtilityDoubleDamage` |  | - | - | turn utility | no | 0/50 | 11/18 | crate only (utility crate); not a panel cell | re-arsenal | VERIFIED |
| 45 | `kUtilityCrateShower` |  | - | - | turn utility | no | 0/50 | 12/18 | crate only (utility crate); not a panel cell | re-arsenal | VERIFIED |
| 46 | `kUtilityCrateSpy` |  | - | - | turn utility | no | 0/50 | 15/18 | crate only (utility crate); not a panel cell | re-arsenal | VERIFIED |
| 47 | `kUtilityArmour` |  | BaseWeapon | placed | turn utility | no | 0/50 | 14/18 | crate only (utility crate); not a panel cell | re-arsenal | VERIFIED |
| 48 | `kUtilityOneAfterLast` | | | | sentinel | | | | not an item | | |
| 49 | `kMysteryOneBeforeFirst` | | | | sentinel | | | | not an item | | |
| 50 | `kMysteryMineLayer` |  | - | - | turn utility | no | 0/40 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 51 | `kMysteryMineTriplet` |  | - | - | turn utility | no | 0/30 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 52 | `kMysteryBarrelTriplet` |  | - | - | turn utility | no | 0/40 | 16/18 | crate only (mystery crate effect) | re-arsenal | CODE ONLY |
| 53 | `kMysteryFlood` |  | - | - | turn utility | no | 0/10 | 14/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 54 | `kMysteryDisarm` |  | - | - | turn utility | no | 0/40 | 15/18 | crate only (mystery crate effect) | re-arsenal | CODE ONLY |
| 55 | `kMysteryTeleport` |  | - | - | turn utility | no | 0/60 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 56 | `kMysteryQuickWalk` |  | - | - | turn utility | no | 0/30 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 57 | `kMysteryLowGravity` |  | - | - | turn utility | no | 0/70 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 58 | `kMysteryDoubleTurnTime` |  | - | - | turn utility | no | 0/50 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 59 | `kMysteryHealth` |  | - | - | turn utility | no | 0/70 | 14/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 60 | `kMysteryDamage` |  | - | - | turn utility | no | 0/40 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 61 | `kMysterySuperHealth` |  | - | - | turn utility | no | 0/40 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 62 | `kMysterySpecialWeapon` |  | - | - | turn utility | no | 0/50 | 16/18 | crate only (mystery crate effect) | re-arsenal | CODE ONLY |
| 63 | `kMysteryBadPoison` |  | - | - | turn utility | no | 0/20 | 16/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 64 | `kMysteryGoodPoison` |  | - | - | turn utility | no | 0/30 | 15/18 | crate only (mystery crate effect) | re-arsenal | VERIFIED |
| 65 | `kMysteryOneAfterLast` | | | | sentinel | | | | not an item | | |
| 66 | `kInventorySize` | | | | sentinel | | | | not an item | | |
| 67 | `kWeaponUndefined` | | | | sentinel | | | | not an item | | |
| 68 | `kWeaponTerminal` | | | | sentinel | | | | not an item | | |
<!-- census:end -->

## Open

- Mystery barrels (52), disarm (54) and special weapon (62): collected in a run, the effect itself was not seen. They
  are not panel items.
- Armour: the damage cut is code only. The pickup and its icon were seen.
- Whether a team without Crate Spy can see the labels was not tested.
- A factory weapon is used like the stock class its design copies; only a thrown design was tried.
