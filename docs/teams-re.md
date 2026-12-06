# Worms per team: RE notes (spike lw-spike)

Date 2026-12-01. Build #1077 (`WormsMayhem.exe`, image base 0x400000). Branch `lw/spike` off origin/main df474c9
(Melange 0.18.0). The prototype code on this branch (`src/lwspike/`, plus small hooks in `src/lua/sim/bridge.cpp`,
`src/levels/test.cpp`, `src/oasis/rpc/level_test.cpp`, `src/game/state/gamestate.cpp`) is reference only, not
production.

Tags: **[V]** verified (disassembly, or a log line from a real game run), **[I]** inferred from strong evidence,
**[?]** open.

Melange 0.20 raises the 16-worm ceiling to 32 with `teams.slots: 32`: the engine side is in [w32-re.md](w32-re.md), the
game's Lua side in ["32-slot Lua"](#32-slot-lua-melange-020-w32-lua) below, the rules key in [rules.md](rules.md).

Evidence runs (offline Erg Test on instance A, private build `dist-va-lw-spike`):
- Run 1, lease `L-20261201-154810-e16f`: `level.test {base: Multi.DinerMight, teams: [{human, worms 8}, {CPU, worms 8}]}`,
  list `stdvs,wormpot`, strict loader off. Log: `scratchpad/lw/spike/logs/run1-Melange.log`. Shots in
  `testenv/.va/runs/L-20261201-154810-e16f/shots/` (`*-lw-spike-2x8-turn1`, `-wormselect`, `-wormselect-b`,
  `-turn6`, `-roundover`, `-frontend-teams`).
- Run 2, lease `L-20261201-160243-07b0`, `[LwSpike] Restore=0`: `level.test {base: Multi.StormTheCastle.S, ...2x8}`,
  list `Survivor`, strict loader **on**. Log: `scratchpad/lw/spike/logs/run2-Melange.log`. Shots in
  `testenv/.va/runs/L-20261201-160243-07b0/shots/` (`*-lw-spike-survivor-longname`, `-fe-1`, `-fe-2`,
  `-fe-3-teams-leaked`).

## Q1. Injection point: the entry name of Init 0x6956b9

**Answer: option (A) works, under both the stdvs list and a strict Survivor list.**

- [V] `0x6956b9` is `__thiscall Init(ss, libs, list, entry, a4, a5, allowA, allowB, allowC, a9, strictOff, reset)`, with
  `ret 0x2c` (decomp_690000.c:3915). Its body, in order:
  1. `CreateContext 0x6958d2` (Melange's VM-creation observers fire here, in `HkCreateContext`);
  2. `0x697de6(libs)` loads `stdlib,lib_help`;
  3. `0x699817` snapshots every global of Lua type function (C or Lua), name and pointer;
  4. `0x697de6(list)` loads the level list;
  5. `0x6998ba` (only when `ss+0x1b0`, from `strictOff`, is 0) compares each snapshot entry's pointer with the
     current global and fails with "FAIL: Redefinition of library function %s, ACCESS DENIED" (`0x80004005`) unless
     allow-listed;
  6. `CallGlobal 0x698e88(entry)`: `lua_gettable(globals, entry)`; nil is skipped; otherwise `lua_pcall(0, 0)`.
- [V] Run logs (`[lwspike] Q1 Init 0x6956b9`): `a1 libs 'stdlib,lib_help', a2 list 'stdvs,wormpot', a3 entry
  'Initialise', a10 strictOff 1` (Quick Game on DinerMight), and `a2 list 'Survivor', a10 strictOff 0 (strict ON)`
  (Multi.StormTheCastle.S). So the **third stack argument (a3 in `HkInit`) is the entry name**, the second is the list,
  the tenth is strictOff.
- [V] Mechanism (A): HkInit replaces `a3` with a pointer to the static string `"melangeInitialise"` before calling
  the original. At VM creation (inside step 1, before the libraries load) the core defines the Lua global
  `melangeInitialise` (and the C closure `melangeSpike`). Both are in the strict snapshot and never change, so step 5
  passes. In run 2 (strict on) `Init returned 0`; no ACCESS DENIED line.
- [V] Inside melangeInitialise the wraps of `lib_SetupMultiplayerTeam` and `lib_SetupMinesAndOildrums` are installed,
  the level's own `Initialise` is called, and the wraps are removed. A wrap installed after step 5 is never checked.
- Exact code (prototype, `src/lwspike/lwspike.cpp`):
  ```cpp
  // HkInit (bridge.cpp), before the original:
  a3 = melange::lwspike::BeforeInit(ss, a1, a2, a3, a10);   // returns "melangeInitialise" when a3 is "Initialise"
  ```
  ```lua
  -- defined at match VM creation (loadbuffer + pcall on the new state)
  function melangeInitialise()
    if Initialise == nil then melangeSpike("noinit") return end
    if melangeWrapInstalled then return Initialise() end
    melangeWrapInstalled = true
    local origTeam, origMines = lib_SetupMultiplayerTeam, lib_SetupMinesAndOildrums
    if origTeam then lib_SetupMultiplayerTeam = function(TeamName, PlayerName, NumWorms, W1, W2, W3, W4, W5, W6, Skill,
        Grave, Flag, Speech, IsLocal, AlliedGroup, Handicap, Hat, Glasses, Tash, Gloves) ... end end   -- see Q2
    if origMines then lib_SetupMinesAndOildrums = function() melangeSpike("pass1") origMines() melangeSpike("mines") end end
    local ok, err = true, nil
    if pcall then ok, err = pcall(Initialise) else Initialise() end
    lib_SetupMultiplayerTeam, lib_SetupMinesAndOildrums = origTeam, origMines
    melangeWrapInstalled = nil
    if not ok then error(err) end
  end
  ```
- Notes for production:
  - [V] HkInit is enabled today only when there are sim mods, tick hooks or BeforeLoad (`RefreshInitHook`). The
    prototype forces it on. Production enables it whenever a frozen document has `teams`.
  - [?] Whether the base `pcall` is open in the match VM was not logged (the chunk falls back to a plain call). With
    it, the unwrap also runs when the level's Initialise errors, and the error is re-raised so the engine's own pcall
    logs it as before. Production should log which path ran.
  - [I] The Erg deferred chunk redefines `Initialise` at load; `melangeInitialise` reads the global at call time, so
    it calls Erg's wrapper, which wraps `lib_SetupMultiplayerWormsAndTeams`, which calls our wrapped
    `lib_SetupMultiplayerTeam`. Not run with an Erg level in this spike.
  - Option (B) (`__newindex` on globals) was not needed and was not built.

## Q2. 2x8 prototype (offline Erg Test)

**Answer: 2x8 plays. 16 worms are created, named, placed, shown, cycled and rotated, and the CPU team of 8 plays.**

- [V] Counts written to `GM.GameInitData` (+0x34, +0x9c) at the level set-up and again at VM creation (test.cpp
  PokeWorms, widened); `level.test` accepts 1..8 per team with a sum of 16 or less (level_test.cpp, prototype).
- [V] The wrap (Lua 5.0, 20 fixed parameters, no vararg needed):
  ```lua
  if NumWorms <= 6 then return origTeam(...20 args...) end
  origTeam(TeamName, PlayerName, 6, W1, ..., Gloves)
  TeamIndex = TeamIndex - 1
  local last = QueryContainer(lib_GetWormContainerName(WormIndex - 1))   -- returns the container table
  local e = last.Energy
  for k = 7, NumWorms do lib_SetupMultiplayerWorm(melangeWormName(k, W1, W2), Speech, e) end
  TeamIndex = TeamIndex + 1
  ```
  `melangeWormName(7|8)` = W1 or W2 + " II"; "Worm k" when empty.
- [V] Run 1 worm table (`[lwspike] worms pass1`, `level.test.probe`): 16 active. Team 0 in slots 0-7 with posInTeam
  1-8: Prince Spiky, Gordon, Eddy, Norman, T1 Worm 5, T1 Worm 6, **Prince Spiky II, Gordon II**. Team 1 in slots
  8-15: Kingston ... T2 Worm 6, **Kingston II, Lister II**. PositionInTeam 7 and 8 are filled in by the engine.
  All at 100 health.
- [V] HUD: the two team bars show (shot `-2x8-turn1`). Name labels of worms 5-8 render (`-wormselect`: "T2 Worm 5";
  run 2 shot `-survivor-longname`: "Lynsay II").
- [V] Worm Select (scheme WormSelect 1, weapon kUtilityChangeWorm, key TAB) cycles all 8 worms: in turn 5,
  slot 5 -> +4 TABs -> slot 1 -> +3 -> slot 4 -> +1 -> slot 5 (a full lap of 8 through slots 6 and 7). Turn 3:
  1 -> 2 -> 3 -> 4.
- [V] Turn rotation: T0 slot 0, T1 slot 8, T0 slot 1, T1 slot 9, then T0 goes on from the worm last selected.
- [V] AI: the CPU team of 8 took its turns and did damage (team 0 slot 2: 100 -> 69 -> 9; slot 4 killed).
- [V] No assert or crash in the match; the game ran 7 minutes to a decided match (team 1 killed by `Worm.KillNow`).
- [V] Restore at VM close: `[levels] test: lw-spike restore at the match VM close: worms per team 4,4,0,0 (were
  8,8,0,0): ok`.
- **2-round match: not achieved.** [V] The Quick Game ignores the scheme field `Wins: 2`: the round over screen said
  "Human Wins the match!" (shot `-roundover`). The Q9 trace shows that no engine code read the counts from the VM
  close through the results screen (phase 7 hits are only Melange's own reads). [I] A second round runs a new match
  VM (lib_SetupMultiplayerTeam reads `GameOver.RoundNumber`), which writes the counts again; the prototype re-arms its
  write for a VM within 120 s of the last close. **[?] Needs a Versus match with 2 rounds** (gt task).
- Back to the frontend and Team Settings:
  - [V] With the restore (run 1), the next start's `FlowControlService::SetUpStartGame` (0x4e8580) read 4/4.
  - [V] Without the restore (run 2, `Restore=0`), the counts stayed 8/8 at the frontend. Opening Local Game > Versus
    > Deathmatch cleared GameInitData (FrontEndService command 0x727264 wrote all four counts to 0, eip 0x7273ef), and
    Insert Team wrote 4 (TeamControlService 0x73f311, eip 0x73fa33). Then the table (TablePopulationService 0x4be910,
    eip 0x4becb2) read 4. **No TablePopulationService assert fired** (XOM0 log: only an unrelated
    foldspace_caldera landscape assert). So the Versus path resets the leak before the table reads it.
  - [V] In this build an engine `ASSERT` (0x638889) only logs ("ASSERT(...) fail ... @ ...") and returns; the
    `0xf00` default in FUN_004c0640 would leave the worm-count cell empty, not crash.
  - [V] But SetUpStartGame reads the counts directly (eips 0x4e8b80, 0x4e95ae): `FirstWorm = (FirstWorm == -1 ?
    rand() : FirstWorm + 1) % NumOfWorms` (0x4e95d7..0x4e95f6). A leaked 8 there carries into the next start.
  - Conclusion: **restore at VM close is enough, and is needed** for start paths that do not reset the counts (Quick
    Game and the next SetUpStartGame). It is not needed for the Versus table, which resets them.

## Q3. Order of the set-up calls

- [V] stdvs `Initialise` (proto0, dis/stdvs.txt:35-85): SetupScheme -> `lib_SetupMultiplayerWormsAndTeams` ->
  `SendMessage("WormManager.Reinitialise")` -> `lib_SetupMinesAndOildrums` -> (RoundTime 0: StartSuddenDeath, return
  if FCS.GameOver) -> CreateRandMineFactory -> PlaceTelepads -> `Camera.StartOfTurnCamera` -> SetWormpotModes ->
  `WaitingForStartFirstTurn = false` -> StartFirstTurn.
- [V] Survivor `Initialise` (proto0, `scratchpad/lw/spike/survivor.txt`): edit GM.SchemeData (SelectWorm, Surrender
  off) -> `lib_SetupMultiplayer` (lib_help proto40: scheme data, inventories, delays, then
  `lib_SetupMultiplayerWormsAndTeams`) -> for slots 0..15: every worm after its team's first gets `Active = false` ->
  `WormManager.Reinitialise` -> `lib_SetupMinesAndOildrums` -> UpdateCounter -> `Survivor.WormsLeft0n =
  GM.Tn_NumOfWorms` -> StartFirstTurn.
- [V] Survivor `Worm_Died` (proto3) reads `QueryContainer("GM.GameInitData").Tn_NumOfWorms` **during the match**: while
  a team's dead count is below its count, it activates slot `DeadWorm.Id + 1` and sends `Worm.Respawn`. Run 2: killing
  slots 8..14 one by one respawned 9, 10, 11, 12, 13, 14 "Kent II", 15 "Lynsay II". So the counts must hold for the
  whole VM (restore at VM close, not earlier), and a team's worms must stay in consecutive slots (they do).
- [V] lib_help: `lib_SetupMultiplayerWormsAndTeams` (proto41) sets `WormIndex = TeamIndex = 0` and the global
  `GM = QueryContainer("GM.GameInitData")`; `lib_SetupMultiplayerTeam` (proto42) creates worms for `NumWorms >= 1..6`;
  `lib_SetupMultiplayerWorm` (proto43) sets Active, PlayedInGame, Name, TeamIndex, SfxBankName, WeaponFuse,
  `Spawn = "spawn"`, Energy, ArtilleryMode and counts WormIndex up; `lib_SetupMinesAndOildrums` (proto50) sends
  `GameLogic.CreateRandomMine` 15 times (Objects 1 or 3) and `GameLogic.CreateRandomOildrum` 10 times (Objects 2 or 3).

## Q4. Does `simworms::Backend::Write` hold before turn 1?

**Answer: yes, at both points.**

- [V] Pass-1 point (inside the mines wrap, after Reinitialise): run 1 moved slot 1 from (-626.07, 531.78, -364.86) to
  (-586.07, 504.88, -364.86) = ground 494.88 + 10. Turn-1 probe: (-586.1, 504.9, -364.9). Settled: y 496.4.
- [V] HkInit post-call (after StartFirstTurn): slot 3 to (-900.64, 83.55, 119.01) = ground 73.55 + 10. Probe
  (-900.6, 83.5, 119.0); settled y 73.4.
- [V] Before turn 1 the worms are in physics state 9 (not in the kWPS_ table; the spawn drop) and a write in the air
  falls onto the ground. **[V] A write made later, to a worm at rest, does not fall**: run 1 placed slots 10-13 40-120
  above their ground mid-match; they stayed in the air with zero velocity, and the active worm placed 60 up walked on
  air (pos y 292.8, vel 0). So the watchdog (pass 2) must place at the ground height, not at g + 10, once a worm has
  landed.

## Q5. Readers for knots, mines and drums

- [V] Knots: the frame list `[0x955740]..[0x955744]` (LandFrame pointers, the same list the land sweep checks).
  Frame +4..+8 is a vector of detail pointers; detail +0x3c is the name (a C string pointer, XString), +8/+0xc/+0x10
  the world position. This is what the knot lookup `0x52be30` walks (case-sensitive strcmp `0x638a62`).
  Run 1 (DinerMight): `WORM0..WORM7` in frame 0, e.g. WORM0 (72.40, 80.00, 148.00), WORM7 (-871.20, 114.40,
  -204.00). Run 2 (StormTheCastle): 452 frames, 198 details, no WORM knots.
- [I] Deterministic: level data loaded identically on every peer, read before any turn. Details of destroyed land go
  away later in a match, so read once at pass 1.
- [V] Mines and drums: they are logic entities, `ParabolicPayloadLogicEntity` (kind Projectile in
  `gamestate::Entities`, 15 per match) and `OilDrumLogicEntity` (kind Barrel, 10). `gamestate::EntitiesAny` (the
  entity walk without the in-match test) lists them right after `lib_SetupMinesAndOildrums` returns. The prototype's
  G6 report skipped projectiles, so it listed only the drums; production must include
  `ParabolicPayloadLogicEntity`. [I] The entity table is sim state (logic entities, created in lockstep).

## Q6. The AI walkable grid

- [V] `AISceneGraphService` `this = [0x959a5c]`: grid vector at +0x60/+0x64; cell size +0x6c; origin x +0x78, z +0x80;
  default y +0x70; total area +0x90 (sampler 0x4ae810, cell-to-world 0x4aeb00, lookup 0x4ae9d0, height 0x4ae780).
- [V] Grid: shorts x0 +0x18, z0 +0x1a, x1 +0x1c, z1 +0x1e. Two layers L = 0, 1: occupancy bytes at vector
  `[g+0x2c+0x18L]..[g+0x30+0x18L]` (0 = standable), heights `(A[i] + B[i]) / 2` with A at `[g+0x5c+0x18L]`, B at
  `[g+0x8c+0x18L]`. Index `i = (z - z0) * (x1 - x0) - x0 + x`. World = (x * cell + ox, height, z * cell + oz).
- [V] Every cell can be enumerated (pure reads, 0.6-0.8 ms):
  - DinerMight: 2 grids, cell 18.6; 32678 cells, **6343 free** (5505 layer 0, 838 layer 1); free y 1.9..1031.8; 44
    free cells at or under water + 7 (water 0).
  - StormTheCastle: 1 grid, cell 14.7; 32500 cells, 3517 free; y 0.9..926.0; 369 at or under water + 7.
- [I] No free cell lies below the water (lowest 1.9 and 0.9 with water 0, land down to y -202 and -124), so
  underwater cells look excluded. But cells just above the water are in the grid, so G3 (dry margin) still has to
  filter them.
- [I] Deterministic: built at level load from the land, the same on every peer; the engine's own spawn samples it with
  the sim RNG.

## Q7. EngineSweep from the sim

- [V] Callable at the pass-1 point (inside Initialise) and at HkInit's post-call: `gamestate::LandRaySim` (prototype:
  `EngineSweep` without the frame budget and the in-match test; still main thread and `LandCheck`).
- [V] Cost: full-column sweeps (land max + 50 down to land min - 10) average 4.3-4.7 us, max 26-75 us. 565 calls per
  match start in run 1.
- [V] Inside solid: a sweep that starts inside land hits at t = 0 (15 of 16 worms: up and down sweeps from 5 under
  the ground both returned Hit, t 0.0000). One worm on a thin surface (slot 11) got Miss from 5 under: its "ground"
  was a thin layer. Headroom sweeps (g+2 to g+32) missed for all 16.
- [V] No side effects: 500 dummy sweeps at the pass-1 point left the Wormsign engine hash
  (`wormsign::ComputeEngine`) equal (5e19a976c04cf28f before and after; run 2: 70562620b6b3a73e), and a raw FNV of the
  16 worm containers, the logic RNG (0x96d034) and 0x3200 bytes of the landscape object equal too.
- [V] Sim-authoritative data: the engine's own lockstep code calls the same sweep. GameLogicService's random object
  placement `0x4f26b0` (used by CreateRandomMine and CreateRandomOildrum) calls `0x466ae0` at `0x4f281c` and reads the
  same hit globals (0x952cfc, 0x952d4c..0x952d54). The sweep walks the land frames `[0x955740]` and the heightmap
  `[0x952ad4]`. [I] Nothing in its call tree reads the camera (gamestate.cpp's audit: it writes only the query
  globals and the frame bitmask). Not proven by a replay in this spike: the gt replay test covers it.

## Q8. Wormsign setup capture vs the rules apply

- [V] `setup::Capture` (setup_capture.cpp:85-135, GameInitData fnv and `teams[].worms` at :111-124) runs in
  `WriteSetp` at the **end of sim tick 1** (recorder.cpp:361 `if (h.tick == 1) WriteSetp()`), and the replay check
  `CheckSetup` runs in the player's TickEnd (player.cpp:232-240).
- [V] The rules apply (`rules::OnVmCreated`, apply.cpp:434) and the Test's count write run at VM creation, inside
  Init, before Initialise. Tick 1 comes after Init returns. So the capture sees the planned counts, and the VM-close
  restore comes after it. A replay must write the same counts at its VM creation (FreezeReplay), or `init`/`teams`
  differ in the setup check.

## Q9. Who reads NumOfWorms and FirstWorm

Data breakpoints (DR0-3, read/write, on T1/T2 NumOfWorms +0x34/+0x9c and T1/T2 FirstWorm +0x6c/+0xd4), armed at VM
creation on all 57 threads, kept for the whole session. Hits inside melange.asi (base 0x7a470000; the prototype's own
logging, PokeWorms, Wormsign's setup hash) are left out below.

- [V] In the match VM, the engine read the counts **once each, through the Lua reflection getters**
  (`0x527970 mov eax,[ecx+0x34]; ret` and `0x4bd290 mov eax,[ecx+0x9c]; ret`), during `melangeInitialise`
  (lib_SetupMultiplayerWormsAndTeams' `GM.Tn_NumOfWorms`). Nothing else read them in 7 minutes of play: not the HUD
  bars, the turn rotation, Worm Select, the AI, the round-over screen or the results screen.
- [V] **FirstWorm was never read by the engine inside the VM.** It is not "the first global slot of the team": it is
  the team's start-worm index, rotated per match by `SetUpStartGame` (0x4e95d7..0x4e9633: `(FirstWorm + 1) %
  NumOfWorms`, or `rand() % NumOfWorms` when -1). Run 1 had FirstWorm 4 and 5 with turn 1 on slots 0 and 8.
- [V] At the frontend: SetUpStartGame (0x4e8580; eips 0x4e8b80, 0x4e8e13, 0x4e8ea6, 0x4e95ae..0x4e9633), the
  FrontEndService command 0x727264 that clears the teams, TeamControlService 0x73f311 (Insert Team) and
  TablePopulationService 0x4be910 (the team table).
- **Consequence: do not write FirstWorm** (MASTER 2.4 step 2 "prefix sums" is wrong). Leave it as the frontend set it;
  it is always below the frontend's count (6 or fewer), so it is valid for any planned count of at least that.
  [?] With a planned count below the frontend's (for example 8 -> 2 in the same team index), FirstWorm can exceed it;
  no in-VM reader was seen, so this is harmless in this build, but production should clamp it into range anyway.
- [?] The watched window did not include a second round (Q2).

## Q10. Position, lift, fall damage, names

- [V] Container Position (+0x38) is the **feet**: settled worms rest at the sweep's ground (slot 0: ground 66.39,
  rest 66.6; slot 3: 73.55 -> 73.4), up to about 6 above it on a slope (the collision sphere). `WXWormLogicEntity::
  Update` (0x5b1d60) passes (x, y + 10, z) to the collider (gamestate-m3.md:178).
- [V] `Worm.Collision.ZOffset` = -5, `Worm.Drown.HeightOffset` = 7 (state vars). The engine's random spawn lift is
  +10 (`[0x8c14e0]`) plus ZOffset on the AI cell height; the measured drop at spawn was 15.9-23.6 above the ground
  (mostly 20). A placement at ground + 10 before turn 1 lands without damage.
- [V] Fall damage (0x5af6c0..0x5af77a -> 0x5ac3e0): when the landing vertical speed v (units per ms) is below -0.3
  (`[0x85eaf0]`), damage = round((-0.3 - v) * `Worm.FallDamageRatio`) + 1; FallDamageRatio = 100; worm flag 0x800 or
  0x8040 skips it. `Gravity` = -0.00025 (state vars).
- [V] Data points: 15 of 16 spawn drops of about 20 cost nothing; one worm that slid off a ledge and fell about 70
  (52.6 -> 2.8, run 1 slot 6) lost 26.
- [?] **The height threshold was not measured**: placed worms at rest do not fall (Q4), so the 40/60/80/120 drops
  could not be run that way. With the formula, a free fall of h hurts once v = sqrt(2 g h) > 0.3; the single sample
  implies g about 0.0022 per ms^2 (worm gravity is not the `Gravity` var) and a threshold near 20, which contradicts
  the undamaged 20-unit spawn drops. Use **F = 20** (the engine's own drop) until a gt test measures it with a ledge
  walk-off or a jump.
- [V] Names: the worm Name is an XString (container +0xb0, schema Type::String): no fixed length. A 69- and a
  74-character name set through EditContainer were accepted and played with no error (the 69-character worm died
  and was reported normally; the 74-character one shows as a cut-off label in shot `-survivor-longname`). Melange's readers cut at 31 bytes (`WormInfo.name[32]`, `gamestate::Worm.name[32]`).
  Recommendation: cap the generated names at 31 bytes (UTF-8 boundary), so every Melange reader shows them whole.

## Q11. The mines wrap and mine placement

- [V] `lib_SetupMinesAndOildrums` can be wrapped from melangeInitialise under the strict loader: run 2 (Survivor,
  strict on) logged `pass1` from inside the wrap, then the drums, then `Init returned 0`. Run 1 (stdvs) the same.
- [V] `GameLogic.CreateRandomMine` / `CreateRandomOildrum` (handlers 0x4fdfdd / 0x4fe103 in GameLogicService) both call
  `0x4f26b0(out, radius, offset)`: up to 100 tries (`cmp edi,0x64`) of a random (x, z) in the land box
  (landscape+0x314c..0x3160) with the sim RNG `0x68c024`; a down sweep `0x466ae0` must hit, the hit must be above
  `Water.Level`, and a WX_Collider sphere (0x519c60 family) of `radius` at the hit + offset must touch nothing
  (`0x519e90 == 0xffff`). Mine radius = the landmine payload's +0xe0 + 5; drum radius 9 + 5. On 100 failures nothing
  is placed. Worm collider spheres (radius 10) are registered, so **mines and drums avoid the worms' colliders** by
  about radius + 10. [V] Measured nearest worm: drums 85.6 (run 1, 16 worms), 32.4-42.5 (run 2); mines 232.7+ (run 2).
- [?] Whether a worm's collider follows a pass-1 container write before the mines are placed (the collider is updated
  in the worm's Update). Keep pass 1b (the G6 re-check after Initialise) in the design.

## Blockers and design changes

1. **FirstWorm is not a slot prefix (Q9).** Drop "write FirstWorm = prefix sums" from MASTER 2.4 step 2. Leave
   FirstWorm alone; clamp it below the planned count only if it is above it.
2. **Writes after landing do not fall (Q4).** The watchdog (pass 2) must place a worm at its ground height (g, plus at
   most 1-2), never at g + 10; pass 1 (before turn 1) may use g + 10 as the engine does.
3. **Mines are `ParabolicPayloadLogicEntity`, kind Projectile (Q5).** The G6 reader must include them.
4. **Fall threshold unmeasured (Q10).** Use F = 20 in G1 until gt-lw-local-test measures it.
5. **Survivor respawns (Q3).** Survivor's later respawns (`Worm.Respawn` on worm death) use the engine's random spawn
   mid-match; the solver only covers the start. Document, or hook the respawn path (0x5b5006) later.
6. **2-round check not done (Q2).** The Quick Game plays one round whatever `Wins` says. gt-lw-local-test must run a
   Versus match with 2 rounds to confirm nothing between rounds reads the counts; the trace saw no reader through the
   results screen.
7. **No blocker for (A)**, the pass-1 point, the sweep (Q7) or the grid (Q6).

Harness notes: `pt guards --set off` was refused by the auto-mode classifier; `allowEnd` was enough. A decided Quick
Game reached the results screen without a guard kill (SaveSandbox kept the real save unchanged; the lease end
reported `save.changed: false`).

## 32-slot Lua (Melange 0.20, w32-lua)

With `teams.slots: 32` the engine walks 32 worm slots ([w32-re.md](w32-re.md)); the game's Lua still counts to 16 in a few places.
`melangeInitialise` (the same wrap chunk, `teams::WrapChunk(wrapTeams, w32)`) is installed in a 32-slot match (it is asked
for whenever the plan has `slots` 32, even with counts of 6 or fewer) and does this once per VM, before the level's
`Initialise` [V selftest; in-game by gt-w32-modes]:

1. `lib_GetWormContainerName` ('Worm.Data00'..'Worm.Data31', '' at index 32, nil above) and `lib_GetWormInventoryName`
   ('Inventory.Worm00'..'Inventory.Worm31', same shape) are replaced by 32-name versions. This also ends the "until the
   empty name" loops of stdvs `SetupTeleportIn` and Wormpot OneShotOneKill / EnergyOrEnemy / no-surrender at slot 32.
   **They are not put back when the wrap unwinds**: Survivor's `Worm_Died` and the unspawn wrap below call them during
   the match (the VM is per match, so nothing leaks).
2. `lib_GetWormName`: its `LT 16.0` guard (a bytecode constant) becomes 31, by replacing the function with the same
   body: '' below 0 and above 31, else the container's `Name`.
3. **Survivor** (detected by `UpdateCounter` without `Land_NewShape` / `Crate_Destroyed`): `lib_SetupMultiplayer` is
   wrapped for the duration of `Initialise`. After it returns, every active worm in slots 16..31 that is not the lowest
   active slot of its team gets `Active = false`. The script's own `for i = 0, 15` loop handles 0..15 with the same
   rule, and `Worm_Died` already works for any slot.
4. **MultiplayerDestruction** (`Land_NewShape`) and **StatueDefend** (`Crate_Destroyed`): the unspawn loops (`0..15`) are in
   the global `DoOncePerTurnFunctions`, which the engine calls by name. It is wrapped: when the original has just marked a
   team dead (`DestructionTeamDied.t` 0 to 1; `g_TeamStatues[t+1]` to -1) the wrap sends
   `WXWormManager.UnspawnWorm i` for the team's worms in 16..31, once (the transition is the memory). No bytecode patch
   (Melange has no Proto access).
5. **Wormpot `SetSpecialistTeam(NumWorms, Team)`**: its 6x6 role table raises "attempt to compare number with nil" at 7 or 8
   worms (also in 0.19: `n = 7` and `8` fail, `6` passes [V w32-spike run C]). In **every** teams VM with a count over 6
   (16 or 32 slots) it is wrapped to see `min(NumWorms, 6)`; the extra worms get no extra role. It is not put back
   (Wormpot may call it again in the match). Backported to 0.19.0 (release-0.19.0 a0cd4c3, PR #50).

Debug lines: `[teams] w32 Lua installed: ...` and `[teams] Wormpot SetSpecialistTeam clamped to 6 worms ...`. Not wrapped:
`CommentService` jump tables (the critique: never patch 0x5e1eb7 / 0x5e2680).
