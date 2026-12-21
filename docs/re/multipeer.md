# Roster teams with two to four teams and two or three machines (spike-multipeer)

Static facts are from WormsMayhem.exe (Steam build). Game facts name their playtest lease; `t` is the sim clock in ms
([0x96d030]+0x38). The test module was scratch code and never ships. The machines ran on one PC over LocalNet.

**Gate G2: pass.** Input-driven roster teams, the stock fallback and the stock reference all stay in lockstep with three
machines, with utilities and crates. No sim fix is needed.

| Run | Lease | What | Turns | `pt desync` (ticks compared, all 0 diverged) |
|---|---|---|---|---|
| trio | L-20261207-112903-274c | 3 people + 1 roster team owned by the last joiner; crates; sudden death | 46 | PASS on AB, AC, BC (44198 or more) |
| flip | L-20261207-130811-40a7 | as trio; the roster team on the stock fallback for its own turns 3..8, then back | 42 | PASS on AB, AW, BW (41401 or more) |
| ref | L-20261207-123626-3751 | 3 people skipping + 1 roster team with Ti_Skill 3 from Init | 86 | PASS on AB, AW, BW (57726 or more) |
| sand | L-20261207-145534-907f | 2 people + 2 roster teams (one per machine), Sandtide 1.1.1 + Kindjal 1.5.0 | 32 | PASS (30093) |
| ally | L-20261207-102107-ff5c | T1 + roster team against T2, to the round end | 10 | PASS at turn 9 (8301) |
| coopfix | L-20261207-133828-8b37 | T1 + T2 against a roster team, the AllyTeam rule applied, to the round end | 10 | PASS at turn 9 (10528) |
| coopstale | L-20261207-142252-fdbf | T1 + T2 against a roster team, AllyTeam left as the game set it | 8 | PASS (4556); wrong turn order |
| (crash) | L-20261207-142631-8574 | first try of sand: the test posted weapon id 100, which does not exist | 8 | the owner crashed (see below) |

In trio, flip, ref and sand a line per turn (RNG state, water, crates, alliance queues, every team's living worms and
health) is the same on every machine.

## Verified

### Alliances: what core-inject must write
The fields live in GM.GameInitData. `SetUpStartGame` 0x4e8580 fills them before the match VM runs, from the people only;
no stock Lua touches them.

- `AllyToStart` (+0x18): the alliance that plays first.
- `AllyTeam0..3` (+0x1c..+0x28): the **0-based team** pushed first into that alliance's queue, or -1.
- `WormManager` 0x5b52b0 (from 0x5b5bf0) pushes `AllyTeam<a>` into alliance a's queue without checking that the team
  belongs there (a debug assert logs "Team set as first in alliance queue is not a member of that alliance!" and it goes
  on), then every other team into the queue of its own alliance.
- 0x5b5630 picks the next turn: the next alliance in cyclic order that has a queue, its front team, that team's front
  worm; both rotate to the back.

**The rule.** After writing the teams (NumberOfTeams, Ti_AlliedGroup 0..3, worms), for each alliance a in 0..3:
1. keep `AllyTeam<a>` if it names a team with worms whose Ti_AlliedGroup is a; else the lowest such team; else -1;
2. keep `AllyToStart` if that alliance has a team with worms; else the next one, cyclically, that has.

Also keep Ti_FirstWorm in 0..NumOfWorms-1 (the probe writes 0). The rule uses replicated data only, so every machine
gets the same result.

Why it matters: in coopstale T2 moved into alliance 0 while `AllyTeam1` still said 1. Queues `a0[0] a1[1] a2[2]`; team 0
played the first turn and **team 1 (HostC) played every turn after it**; team 0 and the roster team never played again.
The match stayed in lockstep, so no desync check finds this. In coopfix, the same setup with the rule, the order was right.

Turns go round the **alliances**, not the teams. With two people against one roster team, the roster team plays every
second turn and each person every fourth (coopfix: 0, 2, 1, 2, 0, 2 ...).

An injected team in an alliance of its own needs no change: 0x5b52b0 finds it by its Ti_AlliedGroup (trio: `a3[3]`).

### The round end with an alliance
- `CheckOneTeamVictory` (stdlib): `WormManager.GetActiveAlliances` 0x5b4030 counts the non-empty alliance queues;
  1 -> `GetSurvivingTeam` 0x5b3d40 and `GameLogic.Win <team>`; 0 -> `GameLogic.Draw`.
- `HandleEndOfGame` 0x4fb880 takes the team's alliance (team data +0x6c); 0x4f51f0 gives the round to **every** team of
  that alliance (static).
- ally: the person T1 was already dead; when T2 died the engine sent `GameLogic.Win 2` at t=215510 with AllianceCount 1,
  SurvivingTeamIndex 2 (the roster team), queues `a0[2]`. **A dead person wins with their allied roster team.**
- coopfix: `GameLogic.Win 1` at t=253130, AllianceCount 1, queues `a0[1,0]`.
- In both, the decision was logged on the machine that owned the last turn. The other ran some 4 s behind and was killed
  with it by the results guard, so its own decision was not logged.
- Skipping HandleEndOfGame does not hold the match: the net state still goes InGame -> WaitingUnload.

### Two turns in a row on one machine
trio, C owns teams 3 and 0. Turn ends t=71360 and t=93970: C logs `turn end (active player; queue empty)` for both; A and
B log `validation received` about 4.5 to 5 s of sim time early and `turn end (spectator; queued 1)` for both. No abort.
The engine's warning "TimeSync validation check was going to compare against a DisableNetInputMsg validation. Check
aborted." is seen for the first of them on A and B. It also comes with ordinary turns, 18 to 28 times a trio run. It
is harmless.

### Fallback and stock reference with three machines
- flip: at Activate 0x5aaac0, on before own turn 3 (t=202680) and back before own turn 9 (t=709420): six fallback turns,
  then three posted-input turns. The think lines (worm, sim time, RNG before and after) are the same on all three.
- ref: 21 thinks, the same on all three. A think took 1.5 to 13.7 s of real time (three games on one PC) and the
  session held (LocalNet.PeerTimeoutMs 30000).

### Items and crates by posted input
- Trio, all three machines: girder (`Girder.Place`), airstrike, ninja rope, bazooka, grenade, cluster, jumps. The rope
  attaching (`NinjaRope.Impact.Sfx`, both machines) was logged in the sand run only. Airstrikes: the engine stored a shot
  (`Store Shots Fired`) in each.
- Crates collected by walking, `Crate.Collected` at the same t on every machine: 3 in trio, 2 in flip, 1 in sand.
- Sudden death: from turn 34 of trio; the sea rose 4 a turn, 20 -> 72, over twelve turns.
- Kindjal's clones Acid Spitter (id 0x100) and Acid Flask (0x101), seven turns.
- **Weapon ids of clones start at 256.** The `[weapons] ... vid 100` log lines are hexadecimal. Posting
  `Weapon.DelayedPanelChanged` with an id that does not exist crashes the machine (null read at 0x6a2d68, from 0x50b8d7
  and 0x56643b): check an id against the registry before posting it.
- **WUM has no teleport in its panel**; only the mystery crate (id 55). Nothing to test by input.

## Inferences
- Four machines should behave as three: nothing in the turn protocol counts spectators. Not run (the rig has four game
  slots and other work used them).
- The other machine's round-end decision is the same as the one logged: the simulation was in lockstep at the last check
  and the decision reads only it.
- The stale `AllyTeam` fault would hit a person-person alliance made by any other tool that rewrites Ti_AlliedGroup at VM
  creation.

## Not covered
- The round end was not run through the results screen (the rules of the rig).
- Real Steam peers and latency.
- The check after the last turns of ally and coopfix: the last `pt desync` is at turn 9, the round ended in turn 10.
