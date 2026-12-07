# 32 worms (Melange 0.20): engine RE, patch layers and evidence

Melange 0.20 raises the game's worm ceiling from 16 to 32, so four teams of 8 play, offline and online, with every spawn
still checked. A match plays 32 slots only when its rules document says `teams.slots: 32` ([rules.md](rules.md)); without
the key every count, hash and byte is 0.19's. This page is the engine side: what was found in build #1077, what Melange
patches, how it switches per match, and the in-game evidence. The game's Lua side is in
[teams-re.md "32-slot Lua"](teams-re.md#32-slot-lua-melange-020-w32-lua); the 0.19 base (worms per team, the safe-spawn
solver) is the rest of [teams-re.md](teams-re.md).

Tags: **[V]** verified in the bytes, the disassembly, the source or a live run; **[I]** inferred from strong evidence;
**[?]** still open.

## Overview (release-0.20.0, the w32 branches merged)

### Where each part lives

| Part | Code | Doc | Branch (task) |
|---|---|---|---|
| Rules key `teams.slots`, plan cap, registry, the ack gate (`w32_unavailable`), `level.test` `slots`, recording feature `worms-32` | `src/rules/`, `src/teams/teams_plan.*`, `src/teams/apply.cpp`, `src/levels/test.*` | [rules.md](rules.md), rules-fields.md, oasis.md | w32/rules |
| Engine layer: S storage at start, B bounds per match, the kill switch `[Teams] Worms32`, `teams.w32` | `src/teams/w32/` (`w32.cpp`, `patcher.*`, `w32_state.cpp`, `engine_patches.inc`), `tools/w32/gen_engine.py`, `x86patch.py` | "Engine layer" below | w32/engine |
| Scene actor table 100 -> 125 ids | `actors.*`, `actors_patches.inc`, `tools/w32/gen_actors.py` | "Scene actor table" below | w32/actors |
| Per-worm arrays in sim entities (Bubble Trouble, poison cloud, sentry gun) | `entities_patches.inc`, `tools/w32/gen_entities.py` | "Entities layer" below | w32/entities |
| Budgets: task table, interests, sprite sets, stats rows | `budgets.*`, `budgets_patches.inc`, `tools/w32/gen_budgets.py` | "Budgets" below | w32/actors (task w32-budgets) |
| Sim API, SDK game state, Wormsign (hashes, detail records, replays) | `src/lua/sim/sim_worms.*`, `src/sdk/gamestate.h`, `src/wormsign/` | lua-api.md, developer-guide.md, wormsign.md | w32/sim |
| Safe-spawn solver over 32 slots, budget 8000 per 16 slots | `src/spawns/` | [rules.md](rules.md) "Safe spawns" | w32/solver |
| The game's Lua: 32-slot name helpers, Survivor, MultiplayerDestruction / StatueDefend, Wormpot clamp | `src/teams/core.cpp` (`WrapChunk`, `W32Install`) | [teams-re.md](teams-re.md#32-slot-lua-melange-020-w32-lua) | w32/lua |
| Erg 32 knots (`melangeWormSlots`), erg-mcp | `src/erg/luagen.*`, `tools/erg-mcp/` | erg.md, erg-mcp.md | w32/erg |
| The spike: switch point, actor ceiling, unknown sites, pools | — | "Spike notes" below | w32/spike |

### The four patch sets (one Patcher)

`w32::Install` validates and applies all four sets together, all or nothing; Validate refuses any byte two sets touch
[V selftest]. Each generator's `--check` reads every checked range from the exe and confirms its `.inc` is current; after
the merge all four print OK, EXIT 0 [V merge].

| Set | S | B | R | Caves | Checked ranges |
|---|---|---|---|---|---|
| engine | 53 | 83 | 16 | 41 | 152 |
| actors | 62 | 0 | 0 | 4 | 66 |
| entities | 23 | 8 | 2 | 13 | 33 |
| budgets | 1 | 1 | 3 | 1 | 8 |

The status verb of the merged build reported `sites {s: 140, b: 91, r: 21, caves: 59, checks: 258}` and the patch-set
fnv 8640e970 [V w32-merge smoke]; with gt-w32-local's kill-comment bound (0x5e2ade) it reports `b: 92, checks: 259` and
fnv **ecc89b10** (`w32::PatchSetFnv()`, folded into the teams fnv of a `slots: 32` match) [V gt-w32-local]. The fnv
changes with any table row, so every peer of a 32-slot match must run the same tables; a peer with other tables shows as
a `rules.mismatch`.

### Known limitations (accepted for 0.20)

- **Line of sight** (MASTER 2.4, the LOS pair matrix `u16[16]` at 0x95fdf8): worms 16..31 never get "can see" bits.
  The reader 0x5b29c0 returns "cannot see" for an index of 16 or more and the scheduler 0x5b3280 keeps its cursor in
  0..15 [V]; only the scene camera's cast tracks read the matrix, so slots 16+ have no scene-camera visibility data.
  The same on every peer [I]: no desync.
- **WormLight / WeaponLight** (0x5b371d, 0x5b379c): worms 16+ get no light (cosmetic).
- **Render plugins**: Sunstone, Bloodsand and Kindjal shade 16 worms; worms 16+ get no skin tone, stain or acid look.
- **Cramped maps**: a map that cannot hold 32 worms at spacing 20 leaves the rest `unsolved` (L6), reported.
- **Build #1077 only**: any other exe fails a checked range, the layer is not installed, `Ready()` is false and the
  machine plays 16 slots (and acks `slots: 32` with `err:w32_unavailable`).

### The spike's open items after the merge

- Q2.5, the teardown cascade after a scripted strike: the actors runs hung in the task table, not the actor table;
  w32-budgets found the cause (AddTask hands out a live slot when the "other" list runs dry) and fixed it [V]. Whether
  Q2.5's quit was the same exhaustion is [I].
- Air strike actor cost: w32-actors (b) and w32-budgets (b) ran scripted air strikes at 8/8/8/8; the actor low-water
  stayed at 9 or more of 125 [V].
- A real Wormpot Specialist match at 7-8 worms: the function-level failure and the clamp are proven [V selftest, run C];
  the in-game match is gt-w32-modes'.
- The results screen at 32 worms: not reached yet (harness rule 5); the one guarded offline run is gt-w32-local's.
- The renderer's per-pass light limit (WormLight 16+): accepted gap, see above.
- Bubble Trouble in game: its fire check refused every try, with the layer on or off; its sites are proven by the
  generator and the selftest only (see "Entities layer").

### Game tests

The scenarios are `tools/playtest/scenarios/w32-*.mjs` ([playtest.md](playtest.md) lists them). The integration smoke
(`w32-merge.mjs smoke`) is in "Integration smoke (w32-merge)" at the end of this page.

## Spike notes (w32-spike)

Date 2026-12-02. Build #1077 (`WormsMayhem.exe`, image base 0x400000). Branch `w32/spike` off `release-0.20.0` (c79c63d).
This part closes the open points (**[?]**) of the w32 design (the 32-worm MASTER plan and its adversarial review) and
records the decisions the engine, actors, entities and Lua tasks build on.

Evidence:
- Static: capstone instruction index of #1077 (`ins.tsv`), the Ghidra export (`functions.tsv`, `vtables.tsv`, `strings.tsv`),
  and the spike scripts `q2scan.py` (scene-service accesses), `q2raw.py` (raw dword search of the whole image) and
  `q4flow.py` (worm-slot data flow into indexed operands), kept in the spike's scratchpad.
- Live: the scratch probe build (worktree `melange-wt-w32probe`, never committed) with spike instrumentation: mid hooks on
  the service factories and HUD constructors, counting hooks on the actor allocator/free 0x60c020/0x60c0a0, a pool sampler
  every 10 frames, and verbs `w32.actors`, `w32.pools`, `w32.reset`, `w32.clone`. Ini switches `[W32Probe] Patches` (0 = no
  code patch, instrumentation only) and `Clones` (0 = containers 18..31 only by the verb). Driver:
  `tools/playtest/scenarios/w32-spike.mjs` (phases A, B, C, D) on this branch.

| Run | Lease | Instance, build | What | Result |
|---|---|---|---|---|
| A | L-20261203-024252-8aae | W, probe Patches=1 | Q1, Q2, Q3: level.test 4x4 then 4x8 (DinerMight), cluster grenade, scripted air strike, 15 dropped mines | released; checks 3/4 (note 1) |
| B | L-20261203-024737-6295 | W, probe Patches=0 Clones=0 | Q7: Quick Game recorded, clones made, replayed | compared 2960, matched 2960 (note 2) |
| C | L-20261203-024418-c425 | A, 0.19 `dist-va-lw-019` | Q5: Wormpot SetSpecialistTeam at 8, 7, 6 worms | 3/3 pass |
| D0 | L-20261203-025146-2589 | W, probe Patches=0 | 4x4, 15 mines dropped, quit, 4x4 | 3/3 pass |
| D1 | L-20261203-025322-cfbb | W, probe Patches=1 | the same steps on the patched build | 3/3 pass |

Every lease ended `released`, the guardian found nothing (save and Documents untouched) [V verdict.json of each run].
Note 1: run A's "no actor overflow 8/8/8/8" check failed on lines that came from the quit of the 4x4 match before it
(see Q2.5), not from the 4x8 match. Note 2: run B's handle check compared raw handles of match 1 and match 2 of one
process; they differ by task generation in every process, clones or not (Q7).

## Decisions (the short list)

1. **B switch point: per-match B switching (preferred design), on the main thread, before the match loads.** Not
   always-on. SetMode at `teams::OnFrozen` (offline StartGame, the lobby decide, FreezeReplay) and at the level.test arm
   (`[teams] a Test's teams are armed`); `OnVmCreated` only re-asserts and warns when it has to switch (Q1).
2. **Actor table: 125 ids, not 127.** Ids 0x7d, 0x7e and 0x7f are camera-director sentinels (Q2.2). Order preserving:
   stack[0..24] = 100..124, stack[25..124] = 0..99. Exact patch list in Q2.4.
3. **The scanner draw 0x5f77e0 needs no change:** its vec2[16] is the 16 compass marks, not worm dots (Q4.6). The MASTER
   2.8 row and the w32-entities item (4) are void; the dots are 0x5f7cf0 (already in the B list).
4. **New MUST site: BubbleTrouble's stack u8[16] at [esp+0x20] in 0x54f350** (Q4.2): zero 32 bytes there (S); the frame
   has room, the index sites stay.
5. **NewSentryGun:** the vec3[16] at +0xbc is the object's tail, so `push 0x17c` @0x56c789 -> 0x23c grows it in place (S),
   no displacement edit; 0x56c440's candidate array uint[16] ends at the return address, so it must be a hook (H) (Q4.3).
6. **MultiplayerDestruction / StatueDefend:** both 0..15 loops live in the global `DoOncePerTurnFunctions`, which the
   engine calls by name: a Lua wrap (no bytecode patch) (Q5.1).
7. **Wormpot Specialist at 7 or 8 worms per team is broken in 0.19** [V]: `SetSpecialistTeam(7|8, team)` raises
   `attempt to compare number with nil`. The owner's backport rule applies (Q5.2).
8. **The boot-time clones are not sim-visible** [V replay 2960/2960] (Q7).
9. **The AI test route** is the `versus4` key route on W; a LocalNet machine fields exactly one team, so slots 16+ online
   are tested only by the quad (Q6).

## Q1. When things are created, and the switch point

### Q1.1 Order of creation [V run A, W's Melange.log lines 357-761]

All on one thread (tid 57648): ASI install, the Frame event, the factories, the HUD constructors, the actor allocator,
`teams::OnVmCreated` and the level.test arm.

| Event | 4x4 (first match) | 4x8 (second match) | Per |
|---|---|---|---|
| ASI install (`[w32] install`), `[0x95fe18]` = 0, `[0x961870]` = 0 | before frame 1 | — | process |
| WXSceneManagerService factory 0x60d3d0, `[0x961870]` set | frame 8 / 9 (boot) | unchanged (same object 2db33010) | **process** |
| `[teams] a Test's teams are armed` (main thread) | 1.8 s before the load frame | same | match |
| first scene actor alloc of the match (level props) | frame 2149 | frame 4762 (after a w32.reset) | match |
| ScannerHudEntity ctor 0x5f6670, then Scanner init 0x5f7000 | frame 2165 | frame 4221 | match |
| EnergyBarManagerEntity ctor 0x5e91d0 | frame 2165 | frame 4221 | match |
| HealthPreviewEntity ctor 0x5ea990, then **its first call 0x5eb620** | frame 2165 | frame 4222 | match |
| WXWormManagerService factory 0x5b4a50 | frame 2165 | frame 4222 | **match** |
| `teams::OnVmCreated` | frame 2165, after all the above | frame 4222 | match |
| `[0x95fe18]` set | frame 2166 | frame 4223 | match |
| EnergyBarManager 0x5e97f0 first call | frame 2795 (first turn) | frame 4888 | match |
| QuitGame: `[0x95fe18]` back to 0 | frame 3878 | frame 5775 | match |

- The whole load runs inside one presented frame on the main thread, so the order of the log lines is the order of
  execution [V].
- **The HUD is built, and HealthPreview has walked the worm slots once, before `OnVmCreated`** [V]. A B switch that
  waits for OnVmCreated is late for the HUD's first pass. Because S sizes all storage for 32, a late switch is still
  memory-safe (the probe's run-1 crash came from missing handles, which S now sets up at boot), but the first HUD pass
  and any sim loop that runs during the load would walk 16 [I].
- WXSceneManagerService lives for the process: its growth must be in place before frame 8. The ASI installs before
  frame 1 [V]. WXWormManagerService is created per match after install, so its size patch at install is enough [V].
- No `teams::OnFrozen` line appeared in run A: a level.test has no rules document; its teams arrive only through the
  test arm, then OnVmCreated [V].

### Q1.2 Where OnFrozen fires [V source on release-0.19.0/0.20.0]

- Offline: `rules::OnStartGame` (`src/rules/apply.cpp` ~380) -> `NoteFrozen` -> `teams::OnFrozen`, at the frontend's
  StartGame, before the load.
- Online: `rules::lobby` `OnDecided` = `Decide("the match left the lobby")` (`src/rules/lobby.cpp` ~474) -> `Freeze` ->
  `NoteFrozen`, from the net state poll in the Frame (main thread), before WaitingLoad [I thread; V call chain].
- Replay: `FreezeReplay` -> `Freeze(..., "replay")` at arm time, before the Quick Game starts [V].
- level.test: no freeze; the teams test spec is armed on the main thread about 2 s before the load frame [V run A].

### Q1.3 Writing code bytes

- Melange's `mem::Write` is VirtualProtect + memcpy + FlushInstructionCache (`src/core/mem.cpp:15-22`) [V].
- Precedent for per-match code toggles: `SetCameraHoldPatch` / `SetPanelSelectPatch` (`src/net/net_session.cpp` ~811-845)
  rewrite code bytes from the net state poll on the main thread at every InGame enter and leave, with an Expect of the
  current bytes first [V].
- Game logic, HUD and the scene run on the main thread [V tids above]. Other threads seen: the Wormsign recorder
  (Melange code), the Oasis RPC thread (`[erg] test:` lines, tid 69080, Melange code only) [V]. No game thread ran the
  patched code [I: every hook hit was on 57648].
- So a B write from the main thread between frames is safe. **Never write B from an RPC handler thread**: queue it to the
  Frame.

### Q1.4 Decision: per-match B switching

- `SetMode(32)` from `teams::OnFrozen` when the frozen document has `teams.slots: 32` (all three freeze paths), and from
  the level.test arm when the Test asks for slots 32 (both on the main thread, before the load frame).
- `OnVmCreated` re-asserts: if the mode is still wrong it switches and logs `late switch` (offline only; online the gate
  guarantees the freeze happened on every peer).
- `SetMode(16)` at the VM close (`teams::OnVmClosed`) and when the frozen document drops, never inside a match; it zeroes
  Active (+0x124) of Worm.Data 16..31.
- Fallback (B always-on) is not needed. Run D0/D1 show the probe's always-on patches leave a 16-worm Test unchanged in
  every counter measured (actors, allocs 129/frees 72, pools) [V], so always-on remains a valid fallback.

## Q2. The scene actor table (WXSceneManagerService, 0x3084 bytes)

### Q2.1 Complete access list [V q2scan.py + q2raw.py]

The disp scan (base = `[0x961870]` or `this` in 0x60bf70..0x60e9f0) and a raw search of every dword 0x2c00..0x3200 in the
whole image (EH funclets included, each hit decoded) agree. Direct tail accesses (nothing else exists):

| Member | Sites |
|---|---|
| free count `+0x2e38` (byte) | 0x60c024, 0x60c041, 0x60c053, 0x60c0a0, 0x60c0a6, 0x60e8e7 (`c6 86 38 2e 00 00 63`) |
| free stack `+0x2dd4` (u8[100]) | 0x60c04a `8a 9c 31 d4 2d 00 00`, 0x60c0b1 `88 84 0a d4 2d 00 00`; ctor loop 0x60e8d0 `88 81 b4 2d 00 00` (= +0x2dd4 via ecx = this+0x20+i) |
| `+0x2e39` (byte, active team's alliance) | 0x60c67d, 0x60c715, **0x5aaec3** (WXWormLogicEntity 0x5aaac0, the only outside writer) |
| `+0x2e3c` (data binding of `ActiveWormIndex`, registered at 0x60e8a1 through 0x475a90) | 0x60c27f, 0x60c33c, 0x60e320, 0x60e8a1, funclet 0x7dad83 `81 c1 3c 2e 00 00` |
| `+0x2e40` (message interest, registered through 0x690e3e at 0x60e907) | 0x60c28e, 0x60c325, 0x60e8f6, funclet 0x7dad91 `81 c1 40 2e 00 00` |
| `+0x2e44` (48 x 12-byte vectors, one per scene event type 0..0x2f) | 0x60c2ab, 0x60c314, 0x60e92f, funclet 0x7dada8 `05 44 2e 00 00`, walk 0x60e18c `bb 44 2e 00 00` .. 0x60e23f `81 fb 84 30 00 00`; indexed `esi + (3*type+0xb91)*4` in 0x60e2e0 (8 sites, Q2.4) |
| `+0x2ebc` / `+0x2ec8` (event types 10 and 11) | 0x60e6e8 / 0x60e682, 0x60e704, 0x60e78b |
| size | 0x60d3e9 `68 84 30 00 00` |

- **Between +0x2e44 and +0x3084** only the event-type vectors live; the direct accesses are +0x2ebc and +0x2ec8 above and
  the type-indexed lea in 0x60e2e0 (type < 0x30, `cmp eax,0x2f; ja` @0x60e361) [V].
- Flags `[this+id+0x20]`: 0x60c05c `c6 44 30 20 01`, 0x60c0bb `c6 44 08 20 00`, 0x60e952 `80 7c 37 20 00`, 0x60de99
  `8d 79 20`, ctor 0x60e8c5 `8d 4e 20` / 0x60e8d6 [V]. 0x60d667 is not a scene site [V review].
- Records `this + id*0x74 + 0x84..0xf8`: 37 `imul *,0x74` sites in 0x60c020, 0x60c0a0, 0x60c130, 0x60c170, 0x60c480 (29),
  0x60d830 (2), 0x60df50, 0x60e2e0; relative to the record base, no change [V].
- Id bounds: `cmp *,0x64` at 0x60c13c, 0x60c1d1, 0x60c4f6, 0x60c582, 0x60c6ba, 0x60c8fe, 0x60c9f9, 0x60cc70, 0x60cdb3,
  0x60cf37, 0x60d11d, 0x60dec7, 0x60e8dc, 0x60e962; `cmp al,0x63; ja` at 0x60c174, 0x60df81; `push 0x64` (record
  eh-vector count) at 0x60c264, 0x60c358, funclet 0x7dad6d [V]. No other 0x63/0x64 in the class or in its 65 outside
  users except unrelated ones (0x5a2619/0x5a2664: a worm's +0x1f4 counter) [V].
- Outside users of `[0x961870]`: 45 functions, one direct tail access (0x5aaec3); the rest call methods [V q2scan.py].

### Q2.2 The ceiling is 125 ids, not 127 [V]

Actor ids travel as signed bytes, and the camera director keeps three sentinel values in the same byte:
- 0x7f = none / not found: `b0 7f` @0x60c1d8, record init 0x60b9fd/0x60ba03, `push 0x7f` in 0x60e2e0, and many
  `cmp al,0x7f` [V].
- **0x7d = clear target:** 0x60bb10 `c6 01 7d` and 0x60bb40 `c6 41 01 7d` store it; the camera update 0x59da40 reads the
  pending look-at with 0x60bb90 and does `cmp al,0x7d; jne` @0x59e8e6 (and 0x59e99e for the follow byte) -> target
  cleared [V].
- **0x7e = special target:** `push 0x7e` @0x60b2d6/0x60b330 sets it as a camera target; 0x59d470/0x59d500 do
  `cmp al,0x7f; je` then `cmp al,0x7e; jne` -> the position comes from the object of 0x4d5210 instead of the scene
  table [V].
- So an actor with id 125 or 126 that the camera is told to look at or follow is taken as "clear" or "special": the camera
  loses or mis-targets it. **Highest safe id 0x7c = 124, 125 ids.** The owner's "127 ids" should read 125; the
  headroom is still 36 free at a 4x8 start (Q2.3).

### Q2.3 What actors are and the measured peaks [V run A, D]

Allocation sites and types (0x60c020 `(name, type)`):

| Type | Allocator | Name | Meaning |
|---|---|---|---|
| 1 | 0x5a591b (WXWormGraphicEntity init 0x5a58c0), 0x7580eb (frontend) | `WORM%d`, `FrontendWorm%d`, `Mouse Actor%d` | the worm body |
| 5 | 0x5a5930; 0x5cccf0 (default) | `WORM%dTARGET`; level props (`Prop%d`) | the worm's look-at target; scenery |
| 2 | 0x582293 (PayloadLogicEntity), 0x5cf244 (MineFactory), 0x5cccf0 `THREAT` | `Payload`, `MineFactory` | projectiles, mines, factories |
| 3 | 0x5c4d57 (CrateGraphicEntity), 0x5cccf0 `GOODIES` | `Crate` | crates |
| 4 | 0x5cccf0 `DISTRACT` | | distractions |

- **Type 5 per worm (`WORM%dTARGET`):** 0x59fa80 places it at the worm's position plus its aim direction (record
  +0x18), and 0x59fbf9/0x5a2e80 make the worm's actor look at it (0x60bae0) [V]. Fallback (b) (no type-5 actor past
  16) would leave those worms with no look-at target: cosmetic.

| Measure (level.test DinerMight, 15 scheme mines, 10 props) | 4x4 | 4x8 |
|---|---|---|
| in use at start (free of 100) | 57 (43) | 89 (11) |
| by type at start | 1: 16, 2: 15, 5: 26 | 1: 32, 2: 15, 5: 42 |
| cluster grenade, peak live / low-water free | 61 / 39 (+4) | 90 / 10 (+1) |
| 15 more mines dropped (1 Payload each) | 72 / 28 | not run (would pass 100) |
| scripted air strike `TargetEntity=Worm.Data00` | no bomb fell (not a detail): not measured | same |

- An air strike drops 6 bombs [V docs/erg-mcp.md:1340, a live CreateAirstrike run], each a Payload actor [I], so +6.
- With 125 ids a 4x8 start has 36 free; cluster plus air strike plus 15 dropped mines is about 25, leaving about 11 [I].
- D0/D1: the same 4x4 steps on Patches=0 and Patches=1 gave identical actor counters (allocs 129, frees 72, live 57 at
  the second start) [V].

### Q2.4 Patch plan for 125 ids, order preserving (all S, at ASI install, before frame 8)

New layout: records 0..124 at +0x84..+0x3928; the old members +0x2e38..+0x3084 move by **D = +0xAF0** (count +0x3928,
+0x2e39 -> +0x3929, +0x2e3c -> +0x392c, +0x2e40 -> +0x3930, +0x2e44 -> +0x3934, +0x2ebc -> +0x39ac, +0x2ec8 -> +0x39b8,
end 0x3084 -> 0x3b74); new free stack u8[128] at **+0x3b74**, new flags u8[128] at **+0x3bf4**; size **0x3c74**.

| Kind | Sites | Edit |
|---|---|---|
| size | 0x60d3e9 | imm32 0x3084 -> 0x3c74 |
| count | 0x60c024, 0x60c041, 0x60c053, 0x60c0a0, 0x60c0a6, 0x60e8e7 | disp32 0x2e38 -> 0x3928; 0x60e8e7 imm8 0x63 -> 0x7c |
| stack | 0x60c04a, 0x60c0b1 | disp32 0x2dd4 -> 0x3b74 |
| stack (ctor) | 0x60e8d0 | disp32 0x2db4 -> 0x3b54 (ecx = this+0x20+i) |
| +0x2e39 | 0x60c67d, 0x60c715, 0x5aaec3 | disp32 -> 0x3929 |
| +0x2e3c | 0x60c27f, 0x60c33c, 0x60e320, 0x60e8a1, 0x7dad83 | -> 0x392c |
| +0x2e40 | 0x60c28e, 0x60c325, 0x60e8f6, 0x7dad91 | -> 0x3930 |
| +0x2e44 | 0x60c2ab, 0x60c314, 0x60e92f, 0x7dada8, 0x60e18c | -> 0x3934 |
| +0x2ebc, +0x2ec8 | 0x60e6e8; 0x60e682, 0x60e704, 0x60e78b | -> 0x39ac; 0x39b8 |
| walk end | 0x60e23f | imm32 0x3084 -> 0x3b74 |
| 0x60e2e0 lea `(3*type+0xb91)*4` | 0x60e425, 0x60e4a1, 0x60e58c, 0x60e5d3, 0x60e61d, 0x60e660, 0x60e76d, 0x60e7c2 (`8d 84 40 91 0b 00 00` and the like) | disp32 0xb91 -> 0xe4d (= 0xb91 + D/4; 4 x 0xe4d = 0x3934) |
| flags | 0x60c05c, 0x60c0bb, 0x60e952 (`[r+r+0x20]` disp8) and 0x60de99 (`lea edi,[ecx+0x20]`) | caves: disp32 0x3bf4 |
| id bound | 0x60c13c, 0x60c1d1, 0x60c4f6, 0x60c582, 0x60c6ba, 0x60c8fe, 0x60c9f9, 0x60cc70, 0x60cdb3, 0x60cf37, 0x60d11d, 0x60dec7, 0x60e962 | imm8 0x64 -> 0x7d |
| GetActor | 0x60c174, 0x60df81 (`cmp al,0x63; ja`) | 0x63 -> 0x7c |
| record vector count | 0x60c264, 0x60c358, funclet 0x7dad6d (`6a 64`) | 0x64 -> 0x7d |
| ctor order | loop 0x60e8c5..0x60e8de stays at 100 (fills stack[0..99] = 0..99 at the new place; it also zeroes the dead old flags) | mid hook after the loop (0x60e8e0): stack[25..124] = 0..99, stack[0..24] = 100..124, flags[0..124] = 0; count = 0x7c |

- **The 0x60e2e0 lea sites were missing from the plan**: `lea r,[eax+eax*2+0xb91]` then `lea ecx,[esi+eax*4]`
  addresses the +0x2e44 vectors with a scaled disp; the raw dword search does not see them (0xb91 is not in the tail
  range) [V q4flow.py hits, disassembly]. A generator must search 0xb91 too (or every disp that times 4 lands in the
  tail).
- Pop order: count starts at 124 and pops stack[124] = 99, 98, ... 0, then 124, 123, ... 100: the vanilla order while 100
  or fewer are live [I; the w32-actors ctor-order selftest proves it].
- Ids 0x7d..0x7f are never produced.

### Q2.5 A quit after a scripted strike [V run A; ? cause]

In run A, at the QuitGame of the 4x4 match (frames 3860-3861) 55 `Payload` actors were requested within two frames: the
pool ran empty (17 handed the probe's shared spare id; vanilla would assert and corrupt memory), the task table reached
logic 116 / other 450 and MRS interests fell to 3 free of 4096. That match had a cluster grenade, a
`GameLogic.CreateAirstrike` with `TargetEntity = "Worm.Data00"` (no bomb fell during play) and 15 dropped mines. The same
quit without the grenade and the strike (D0 vanilla, D1 patched) allocated nothing and kept 1905+ interests free [V].
- [?] Most likely the strike with an invalid target materialises at teardown. Game tests should fire real air strikes
  (weapon panel or a detail target) and read `teams.w32` actors low-water across the quit too.

## Q3. Pools and memory, 4x4 against 4x8 [V run A; level.test DinerMight, start of the match]

| Pool (cap) | 4x4 used | 4x8 used | per worm | 4x8 free | low-water seen |
|---|---|---|---|---|---|
| GRM mesh (2000, Melange `MeshInstances`) | 246 | 382 | 8.5 | 1618 | 1618 |
| GRM custom (100) | 9 | 9 | 0 | 91 | 79 (transition) |
| GRM bitmap (900) | 486 | 582 | 6 | 318 | 318 |
| GRM text (500) | 67 | 99 | 2 | 401 | 379 |
| GRM sprite set (300) | 100 | 180 | 5 | 120 | 77 (transition) |
| GRM particle set | cap 0 at 0x9704c4 (not this pool) | | | | |
| MRS interests (4096) | 1741 | 2141 | 25 | 1955 | 3 (Q2.5 quit only) |
| tasks: services (80) / logic (192) / other (527) | 48 / 58 / 176 | 48 / 74 / 256 | 0 / 1 / 5 | 32 / 118 / 271 | max 48 / 116 / 450 (Q2.5) |
| address space (2 GB, not LAA) | free 642 MB, largest 84 MB, used 1405 MB | free 646-649 MB, largest 84 MB, used 1398-1401 MB | — | | |

- Every pool keeps more than a third free at 4x8 except during the Q2.5 transition. **No budget change is needed**
  [V for the measured set; I for heavier weapons]. Keep `Core.MaxTasks` / `MaxLogicTasks` as they are.
  **Superseded by w32-budgets** [V]: under 16 mines, a cluster grenade and an air strike at 8/8/8/8 the "other" tasks
  peak at 833 (vanilla holds 527) and the sprite sets run out; see "Budgets (w32-budgets)".
- A vanilla-path Quick Game 4x4 (run B, Patches=0): interests min 2293, tasks max 48/58/189 across two matches and a quit
  [V].
- The largest free block (84 MB) is the same at 4x4 and 4x8 [V].

## Q4. Unknown sites and the data-flow sweep

### Q4.1 Classified [V unless marked]

| Site | What | Class |
|---|---|---|
| 0x5488e0 | Alien Abduction: one loop over 16 worms (0x548a38, already B) feeding 0x548240, which inserts into a std::vector at this+0x54 (32-byte entries, no fixed size) | B loop only |
| 0x50cb90 | team accessor (`cmp esi,4`, Team.Data 0x95b528): maps the team's +0x6c (alliance 0..3) to colour enum 0xf..0x12, +0x72 to 0x13 | benign |
| 0x59aad0 / 0x91ff30 | InitWormsLogicEntity: default worm names char*[18]; called only from 0x59ae10 with the static counts 0x85e068 = {3,3,0,0}, so slots 0..5. Slots 25+ of that table are NULL or RTTI text | benign; no MP path; 0x59aaf2 needs no change |
| WormLight.%d / WeaponLight.%d 0x5b35a0 | 16 lights created through the GRM's AddLight (vtable slot 48 0x6addf0), which appends to a XOM container (0x6c36bd): no fixed cap in the add path [V]; the per-pass GL light limit [?] | D (accepted gap) |
| TeamPersist.Data%.2d (0x95b588) | 4 team handles | benign |
| Wormpot per-team limits | the only one is SetSpecialistTeam's 6x6 table (Q5.2); SetDavidAndGolithHealth uses the "until empty name" idiom; the `for 0,3` loop in proto3 is teams | Q5.2 |
| 11 other-class +0x24 sites | 0x5e97f0, 0x5e9f10, 0x631fe0..0x632f20: stack arrays indexed by team (loops `cmp esi,4`); 0x446f00 land geometry; 0x4520c0, 0x457130 geometry; 0x482350 a 0x31-entry table (stride 20); 0x4823b0 the same object; 0x4dd9a0/0x4ddae0 an object with flags at +0x1b4; 0x5fa860 DamageEntity's own two text objects. None loads `[0x95fe18]` | not WormManager [V stack and structure; I for the heap objects] |

### Q4.2 New MUST: BubbleTrouble's stack bool array [V]

`BubbleTroubleLogicEntity` update 0x54f350 (`sub esp,0x64`) keeps a u8[16] "worm is in the bubble" at [esp+0x20]:
- zeroed by 4 dword stores 0x54f3bb..0x54f3c7 (`89 44 24 20`, `..24`, `..28`, `..2c`);
- written `c6 44 34 20 01` @0x54f4df with esi = `movzx esi,[ebp+0x30]` (the touched entity's worm slot, no bound);
- read by the loop 0x54f510 `8a 5c 34 20` (bound 0x54f542) and compared with the member +0x7b.

Slots 16..31 write [esp+0x30..0x3f]; nothing else in the function touches [esp+0x30..0x73] (the frame's top is the EH
record at +0x74) [V], so today it is a silent miss, not a corruption. With the loop raised to 32 it would read
uninitialised bytes. **Fix (S): zero 32 bytes at [esp+0x20] (a cave over the 4 stores); keep 0x54f4df and 0x54f510.**
The member array plan (+0x7b -> +0xa8[32], alloc 0xa8 -> 0xc8, sites per the review) is confirmed by the same scan.

### Q4.3 NewSentryGun [V]

- `NewSentryGunLogicEntity`: allocation `68 7c 01 00 00` @0x56c789 (factory 0x56c770, ctor 0x56bda0, vtable 0x85acd4).
- The vec3[16] at +0xbc..+0x17b **is the end of the object**: grow the allocation to 0x23c and the array extends in place
  to [32]; no displacement changes. Accesses: 0x56c3f7 (fill 0x56c3f0, loop 0x56c41e -> B) and 0x56c45c (0x56c440).
- 0x56c440 (target pick): stack uint[16] at [esp+0x38..0x77] (after its 4 pushes) ends at the return address [esp+0x78]:
  a 17th candidate overwrites it. **H in 32-mode**, reproducing one sim RNG draw (0x68c015, `shr eax,0x11; div count`).

### Q4.4 The data-flow sweep over every function [V q4flow.py]

Sources: `movzx/mov r, byte [x+0x30|0x127|0x128]`, the GetData out value of `ActiveWormIndex`, `LastActiveWormIndex`,
`DeadWorm.Id`, `DamagedWorm.Id`, registers passed to the worm accessors, and one level into callees through stack
arguments. 59 functions, every hit read:

| Hit | Class |
|---|---|
| 0x5beeec / 0x5bef0c ParticleEmitter u32[16] | MUST (review 1.2) |
| 0x54f4df BubbleTrouble stack u8[16] | **MUST, new** (Q4.2) |
| WormManager +0x24 sites in 0x5b31b0, 0x5b3280, 0x5b4af0, 0x5b4f70, 0x5b59b0, 0x5b5e70, getters 0x5b27e0/0x5b40f0 | known (MASTER 2.2) |
| 0x5e97f0, 0x5e9a00, 0x5e9f10, 0x5eb620, 0x633400, 0x633b20, 0x614960 | team-indexed (+0x127), arrays of 4 or a team stat assert |
| 0x5b4180 tables 0x955788 / 0x955800 | indexed by the team's alliance (+0x6c), 10 entries |
| 0x5aaac0 0x90d374, 0x5983f0 0x91fda8, 0x4fdc90 / 0x5e11b0 0x90c920, 0x68a335 0x93c9c8 | string tables indexed by a state, a Wormpot mode, a weapon id, a message field |
| 0x60e2e0 +0x2e44 | scene event type (Q2.1) |
| 0x5271b9 | `malloc(count*4)`: a dynamic array |
| switches (0x55a459, 0x597fe2, 0x5c8586, 0x600f0d, 0x613596, 0x618af2 on the team; 0x55aeaf, 0x5988fe, 0x5a486a, 0x5adad0, 0x5ca290, 0x5e2ae4.., 0x60e372 on other values) | benign |
| the rest (vectors `[base+i*4]` of std::vector data, string compares) | benign |

The review's s6 (memsets and eh-vectors of 16) adds nothing new: 0x6070b0/0x6072e0 are the 16 speech-bank slots
(MASTER 2.8, enough), 0x4916c0 an AI object's 0x80-byte memset (no worm index reaches it) [I].

### Q4.5 CommentService (unchanged from the review) — never patch 0x5e1eb7 / 0x5e2680.

### Q4.6 The scanner draw 0x5f77e0 is not per worm [V]

Its stack vec2[16] at [esp+0x5c..0xdb] is filled with constants (1, 0, -1, 0.5, -0.5) at 0x5f7837..0x5f7915: the 16
compass directions. The loop 0x5f7c05 draws them, switching sprite set at index 4 (`cmp ebp,4` @0x5f793a: 4 NSEW, then 12
marks). The worm dots are drawn by 0x5f7cf0 (update loop 0x5f7e55, stride end 0x5f817f, already B) with the sprite sets
sized at 0x5f7389 (S). **No change, no hook.**

## Q5. Lua

### Q5.1 MultiplayerDestruction and StatueDefend [V dis]

- MultiplayerDestruction proto5 = global **`DoOncePerTurnFunctions`** (main [10]/[11]). Per team t: when
  `GetData('DestructionTeamDied.'..t) == 0` and `IsEnoughLandRemaining(t) == false`, it loops i = 0..15
  (`LOADK 15.0` [26]) and sends `WXWormManager.UnspawnWorm i` for each worm of team t, then
  `SetData('DestructionTeamDied.'..t, 1)`.
- StatueDefend proto4 = global **`DoOncePerTurnFunctions`** (main [8]/[9]). Per team t with `g_TeamStatues[t+1] == 0` it
  sets it to -1 and unspawns team t's worms in 0..15 (`LOADK 15.0` [23]).
- The engine calls it by name (string 0x8697f8 in the event table 0x92144c); no script calls it [V].
- **Decision: a wrap** installed by melangeInitialise in 32-mode: call the original, then for every team the original
  has marked (`DestructionTeamDied.t == 1`, or `g_TeamStatues[t+1] == -1`), unspawn its worms in 16..31 once (remember the
  slots done in a wrap-local table). Detect the script by `g_nInitialLand` (MD) or `g_TeamStatues` (SD). A constant patch
  would need Lua 5.0 Proto access, which Melange does not have.

### Q5.2 Wormpot Specialist Worms at 7 and 8 per team: broken in 0.19 [V run C]

- On the 0.19 build (`dist-va-lw-019`), level.test 8/8, 7/7 and 6/6 on DinerMight (list `stdvs,wormpot`), the sim call
  `SetSpecialistTeam(n, 0)` through level.test.lua:
  - n = 8: `(none):0: attempt to compare number with nil`;
  - n = 7: `(none):0: attempt to compare number with nil`;
  - n = 6: ok.
- Why: `index = (k-1)*6 + NumWorms` into a 36-entry table, then `LT 0.0, table[index]` (proto3 [60]..[66]); at k = 6 the
  index is 37 (n = 7) or 38 (n = 8): nil. Already from k = 1 the index is wrong (n = 7 reads the "2 worms" column of the
  next role).
- The call path: `SetWormpotModes` (proto2) calls `SetSpecialistTeam(T{n}_NumOfWorms, n-1)` when `WormPot.SpecialistWorms`
  is true [V dis [578]..[626]], and stdvs `Initialise` calls SetWormpotModes [V sweep-render 6.4], so the error ends the
  level's Initialise (re-raised by melangeInitialise's pcall).
- [?] Not reproduced through a real Specialist match: the WormPot container is refilled at every match start
  (`SpecialistWorms` read back false after setting it, three times), from `Wormpot.SetupModes` and the GameInitData
  `Wormpot1..3` fields; driving the frontend's Wormpot screen was out of scope.
- **Fix:** clamp NumWorms to 6 in a wrap of `SetSpecialistTeam` (w32-lua item 5). Per the owner's rule this is to be
  backported to release-0.19.0 / PR #50 (this spike did not make the backport).

## Q6. AI test path and online teams

- **1 human + 3 CPU offline:** Local Game > Versus > Deathmatch, picker rows Funky Dudes, Gunslingers, Scots, Spacemen,
  CPU Easy, CPU Normal, CPU Hard (an inserted row leaves the list): slot 1 Funky Dudes (human), 2 CPU Easy, 3 CPU Normal,
  4 CPU Hard, then the landscape. The key route is `versus4` in `scenarios/choam-terminal.mjs` and `ROUTE_VERSUS4` in
  `scenarios/lw-landsraad-teams.mjs` [V gt-lw-final ltB on W, L-20261202-012708-195b, 22/22; it played 8/3/3/2 with Landsraad].
  - The rows were measured on W: on C the same route inserted only 1 human + 1 CPU (gt-lw-final note 2). Run gt-w32-ai on W.
  - With Landsraad 1.2, set the counts in the draft (test copy `LANDSRAAD_DBG.ST.TEAMS.setAll(8)`), then the route.
- **Two teams from one machine online: no.** Each NetPlayer owns exactly one team (`player+0x44`);
  `ProcessBeginGameMessage` 0x70933a drops players with no team and fills the 4 team blocks from the players
  [V research-net-lobby, decomp_700000.c:10932-11200]. A LocalNet pair is always 2 teams, so at most 2x8 = slots 0..15.
  Slots 16..31 online are reached only by the quad (A, B, C, D).

## Q7. Are the boot-time clones sim-visible? No [V run B]

- Patches=0, Clones=0: Quick Game (4 humans, 16 worms) recorded (`wsr-20261202-214834-p40440-m1.wsr`, 2960 ticks, 10
  inputs, complete); quit by the pause menu; `w32.clone` made containers 18..31 x 3 (14/14/14 AddResource, 48 handles);
  the recording armed and the Quick Game started again.
- `[wormsign] replay finished: compared 2960, matched 2960; inputs 10 injected, 0 skipped ...` [V].
- Entity handles: the task handles of match 2 differ from match 1 in generation (`0x1021` -> `0x3021`) and, for HUD
  entities, in slot, as in any second match of a process: the clones are DRM resources, not tasks, and take no task slot
  [I]. The replay's per-tick hashes matched, so nothing sim-visible moved.

## Open items left after the spike

- [?] Q2.5: the teardown cascade after a scripted strike with a non-detail target.
- [?] The renderer's per-pass light limit (WormLight 16+, accepted gap).
- [?] A real Specialist match at 7-8 (Q5.2): the function-level failure is proven.
- [?] Air strike actor cost measured live (6 bombs from the Erg run, +6 Payload actors inferred).

## Engine layer (w32-engine): what Melange 0.20 patches, and how

Task w32-engine, branch `w32/engine`. Code: `src/teams/w32/` (`w32.cpp` the game glue, `patcher.{h,cpp}` the game-free
applier, `w32_state.cpp` the state the self-tests link, `patch_types.h`, the generated `engine_patches.inc`); generator
`tools/w32/gen_engine.py` on the shared library `tools/w32/x86patch.py`; self-test `tests/w32_selftest.cpp`.

### The layers

| Layer | When | What |
|---|---|---|
| **S** (storage) | at ASI start (`teams::Install` -> `w32::Install`), before frame 1 | every S row below, the relocation of four tables into Melange (`g_inv`, `g_aip` u32[32]; `g_aiw` u32[32], `g_aib` u8[32]) and three hooks: the WormManager ctor's zeroing (mid hook 0x5b51db), InitialiseWormPositions (inline 0x5b4db0) and the Rm release (inline 0x50b1f0). Every checked range is verified first: one byte that is not #1077's and nothing is written, `Ready()` stays false, one `[w32] NOT installed: ...` line. A failed write or hook puts every byte back |
| **S, second pass** | the first frame where the game's containers are loaded (`AppReady`, `g_inv[0]` set, `Worm.Data17` found) | containers `Worm.Data18..31`, `Inventory.Worm18..31`, `AIParams.Worm18..31` cloned from slot 17 (DRM AddResource 0x6a5a70) and the 48 handles of slots 16..31 (DRM vtable +0x74, as the Rm init loop 0x50d350 does). `Ready()` turns true only when all 48 are there (`[w32] ready: ...`); 10 failed tries end in `[w32] NOT ready` |
| **B** (bounds) | `w32::SetMode(16\|32)`, main thread only, between matches | every B field to its 16 or 32 value, in place or inside a cave. The current bytes are checked first (each field must hold one of the two modes' values) or nothing is written. `SetMode(16)` also clears Active (+0x124) of Worm.Data 16..31 |

**Switch points** [V source]: `teams::OnFrozen` (offline StartGame, the lobby's "left the lobby", FreezeReplay; skipped
while a Test is armed), `teams::SetTestOverride` (the level.test arm, on the main thread about 2 s before the load
frame), `OnVmCreated` (re-asserts; a switch there logs `[teams] w32 late switch`), `OnVmClosed` (back to 16) and the
teams frame poll (back to 16 when nothing asks for 32: a disarmed Test, dropped rules). A SetMode from another thread is
refused (`[w32] mode N refused: called off the main thread`).

**Kill switch:** `[Teams] Worms32=0` in Melange.ini (default 1) installs nothing: `Ready()` is false, `teams.w32`
says `off`, and a `slots: 32` document is acked `err:w32_unavailable`.

**Status verb** `teams.w32` (automation; `pt verb ... teams.w32`) logs `[w32] status {json}`:
`{ready, mode, installed, off, why, sites:{s, b, r, caves, checks}, fnv, containers:{worm, inventory, ai}, handles,
active16plus, switches, refused, managerLive}`. `handles` counts the 48 handles of slots 16..31; `active16plus` the
Worm.Data 16..31 with Active set (0 in a 16-slot match).

**Patch-set fnv** (`w32::PatchSetFnv()`, folded into the teams fnv of a `slots: 32` match): FNV-1a over every row of
every table (addresses, original bytes, new bytes, bound values, relocation offsets), not over where Melange's tables
live, so equal tables give an equal fnv on every peer [V selftest].

### Regenerating the table

```sh
python tools/w32/gen_engine.py           # writes src/teams/w32/engine_patches.inc and prints every site
python tools/w32/gen_engine.py --check   # OK per checked range against the exe, and that the .inc is current
```

It needs Python 3 with capstone 5 and #1077's `WormsMayhem.exe`: `--exe <path>`, else `$MELANGE_EXE`, else
`../melange-private/re/WormsMayhem.exe` next to the repo. The direct branch targets come from `--index <ins.tsv>` (a
capstone instruction index) or, by default, a disassembly of every function in `re/out/functions.tsv` (both give the
same table [V]). Each edit names the value it expects to find, so a wrong address fails the generator. A cave refuses a
stolen range that holds a direct branch target or an aligned pointer into it (jump tables, callbacks); 0x5b5bc6's cave
starts at 0x5b5bc3 because 0x5b5bca is a branch target. The generator also lists every register a B site's compare
leaves known on its fall-through path (a constant the compiler may have folded): that is how 0x498ebb was found.

### Counts (engine_patches.inc)

53 S edits (15 written in place, 38 inside caves), 83 B fields (6 inside caves), 16 R relocations, 41 caves (3 of them
only widen a walk end to imm32), 152 checked ranges (3 of them hook sites) [V generator, selftest]. (w32-budgets dropped
0x618b80, RoundStatsSummary's 4 award lines: see "Budgets"; gt-w32-local added the kill-comment bound 0x5e2ade.)

### Site table (every address in #1077)

Kinds: **S** storage, always on; **B** bound, 16-value / 32-value; **R** relocation into a Melange table; **H** hook.

| Area | Sites | Kind | Change | Tag |
|---|---|---|---|---|
| Rm Worm.Data accessor bounds | 0x50bdf5, 0x50be9c, 0x50d825 | S | `cmp esi,0x10` -> 0x20 (the handle table grows in place into 0x95b4e8[16]) | [V probe] |
| Inventory / AIParams accessor bounds | 0x50c245, 0x50c2ec / 0x50c3b5, 0x50c45c | S | 0x10 -> 0x20 | [V probe] |
| worm ammo bound | 0x50d643 `83 7c 24 20 10` | S | 0x20 (test_tools.cpp's `Ammo()` accepts both forms) | [V probe, review] |
| Inventory.Worm table 0x95b548 | loads 0x50c25e, 0x50c30f; Rm init lea 0x50d431 | R | -> `g_inv[32]`. The init lea too, so the game itself resolves slots 0..15 into it (the probe copied them a frame later) | [V] |
| AIParams.Worm table 0x95b5a8 | loads 0x50c3ce, 0x50c47f; init lea 0x50d473 | R | -> `g_aip[32]` | [V] |
| Rm init loop bound | 0x50d487 | — | unchanged: slots 16..31 come from the second pass | [V probe] |
| Rm release | 0x50b1f0 | H | releases `g_inv`/`g_aip` [0..31], then the original | [I] |
| WormManager allocation | 0x5b4a69 | S | `push 0x1f0` -> 0x270 | [V probe] |
| m_pLogicalWorm +0x24 -> +0x1f0 | 0x5b267f, 0x5b2762, 0x5b2813, 0x5b2837, 0x5b285a, 0x5b287b, 0x5b28a2, 0x5b28cd, 0x5b28d4, 0x5b28fd, 0x5b31d3, 0x5b322f, 0x5b3246, 0x5b3383, 0x5b33a1, 0x5b33c3, 0x5b3406, 0x5b3424, 0x5b3432, 0x5b4123, 0x5b4147, 0x5b4b11, 0x5b4b72, 0x5b4bad, 0x5b4bb4, 0x5b4fa9, 0x5b5a06, 0x5b5bc6 (cave from 0x5b5bc3), 0x5b5f1a, 0x5b5f2b, 0x5b6393, 0x5b658f | S (caves) | disp8 0x24 -> disp32 0x1f0 | [V probe] |
| pointer walks: start | 0x5b2567, 0x5b2595, 0x5b293a, 0x5b29f7, 0x5b2a47, 0x5b640e, 0x5b6466, 0x5b6502 | S | 0x24 -> 0x1f0 | [V probe] |
| pointer walks: count / end | 0x5b256a, 0x5b2598, 0x5b6411 (`mov r,0x10`, in caves); 0x5b64c5, 0x5b6565 (`cmp esi,0x10`); 0x5b2998, 0x5b2a26, 0x5b2a72 (`cmp esi,0x64`, in caves) | B | 0x10 / 0x20; end 0x230 / 0x270 | [V probe; B new] |
| WormManager getters | 0x5b2808, 0x5b4118 (`cmp eax,0x10; ja`) | S | 0x1f (vanilla let index 16 read +0x64) | [V sweep-storage] |
| WormManager loops | 0x5b4f8d, 0x5b5de3, 0x5b3d1a, 0x5b3dda, 0x5b3ea7, 0x5b4098 | B | 0x10 / 0x20 | [V probe] |
| WormManager ctor zeroing | 0x5b51db | H (mid) | zeroes +0x1f0..+0x26f | [V probe] |
| InitialiseWormPositions | 0x5b4db0 | H | 16-mode: the original. 32-mode: 32 colliders, then per slot PlaceWormAtSpawnPoint 0x5b4180, the accessor, **one sim RNG draw 0x68c015** (the original draws one per slot for a debug print; the probe's loop skipped it), the collider set-up, then the 32 dtors | [V dis; RNG draw new] |
| AI u8[16] 0x956088 | 0x4933ea, 0x4933f3, 0x498e38, 0x498e57, 0x498e99 | R | -> `g_aib[32]` | [V review] |
| AI u32[16] 0x956048 | 0x4933f9, 0x498e3e; walk starts 0x498ebe (`mov edx,0x95604c`), 0x499109 | R | -> `g_aiw[32]` (+4 kept) | [V review] |
| AI release walk end | 0x499124 `cmp esi,0x956088` | R+B | `g_aiw` + 0x40 / + 0x80 | [V] |
| AI loops | 0x493401, 0x498ea0, 0x498f6e, 0x4a9b4f, 0x4ac50b, 0x4b02fb, 0x4b3794, 0x4b3c41 | B | 0x10 / 0x20 | [V sweep-storage] |
| AI "none found" | 0x498ea5 | B | 0x10 / 0x20 | [V sweep-storage] |
| **AI walk index (new)** | 0x498ebb `lea ecx,[esi-0xe]` | B | disp -0xe / -0x1e. On the path after 0x498ea5 esi equals the slot count, and the compiler folded `ecx = 2` into `esi - 14`; at 32 it would start the best-target walk at 18 and name the wrong worm | [V dis] |
| AITurnAction asserts | 0x4b5607, 0x4b5627 | B | 0x10 / 0x20 | [V sweep-constants] |
| game loops | 0x59afe1 InitWorms, 0x4f6075, 0x4f6700, 0x4ff6d1, 0x4fff17, 0x59a532, 0x5aa60a, 0x5cb241, 0x5cb2be (crates), 0x548a38 (Alien Abduction), 0x5d69e4, 0x5d6a60 (Wormpot), 0x5841f8 (payload) | B | 0x10 / 0x20 | [V probe] |
| PlaceMines | 0x5d0686 | B | 0x10 / 0x20 | [V review] |
| guards | 0x58ee6f, 0x5c52de, 0x5dbf5f, 0x5ee9bf | B | 0xf / 0x1f | [V probe] |
| InitWormsLogicEntity names | 0x59aaf2 | — | **not patched**: the char*[18] default-name table is read only for slots 0..5 (spike Q4.1); at 0x20 it would read past its end | [V spike] |
| energy bars, health preview | 0x5e9884, 0x5e9aa6, 0x5ea001; 0x5eb7c0 | B | 0x10 / 0x20 | [V probe] |
| speech banks | 0x607c98 | B | 0x10 / 0x20 | [V sweep-render] |
| cameras | 0x528dab, 0x52e6f1 (`cmp r,0x10; ja`) | B | 0x10 / 0x1f | [V probe] |
| scanner init (sizing) | 0x5f7389 `push 0x10`, loop 0x5f73ee | S | 0x20: 32 dot sprites always; 16..31 start invisible and only the 32-mode update shows them | [V dis] |
| scanner update | 0x5f7e55 (active guard), 0x5f817f (stride end `cmp eax,0xc0`) | B | 0x10 / 0x20; 0xc0 / 0x180 | [V sweep-render] |
| scanner draw 0x5f77e0 | — | — | not per worm (16 compass marks; spike Q4.6) | [V spike] |
| CommentService | 0x5e2066 (assert), 0x5e245b (search) / 0x5e207f, 0x5e2641, 0x5e2aad, 0x5e3cf3 (`cmp r,0xf; ja` + `push; call 0x50bdf0`) | B | 0x10 / 0x20; 0xf / 0x1f | [V review] |
| Kill comments 0x5e2a40 | 0x5e2ade `ja` (rel32) after `lea eax,[esi-1]; cmp eax,0xe`: the turn's kill count picks cases 1..15; the default asserts (CommentService.cpp:1402) and calls `strstr(NULL)` at 0x5e2b81 | B | rel 0xec2 (default) / 0xdff (the 15-kill case 0x5e38e3) | [V crash in gt-w32-local rd1, fixed rd2 / masskill] |
| CommentService switches | 0x5e1eb7, 0x5e2680 | — | **never**: comment-variant jump tables after `div 0x11` | [V review] |
| scene cast lists | 0x60ddb7, 0x60de7a, 0x60df36, 0x60dfc7, 0x60e045, 0x60e0e4 | B | 0x10 / 0x20 | [V sweep-constants] |
| stats, accolades, ranked | 0x60ffd4, 0x619413, 0x61977a, 0x61986d, 0x6198b8, 0x6198fa, 0x619937, 0x61a0bf, 0x61a192, 0x61a265, 0x61a3cb, 0x61a4a5, 0x61a575, 0x61a645, 0x6334e7 | B | 0x10 / 0x20 | [V sweep-constants; results screen ?] |
| GameStateValidationMsg | 0x68a118 (Initialise), 0x68a827 (ValidateNow) | B | 0x10 / 0x20 | [V me] |
| WormLight / WeaponLight | 0x5b371d, 0x5b379c | D | accepted gap: worms 16+ get no light | [V spike] |

Lints run over every B site [V generator]: no loop counter of a B loop indexes a stack or static array in its function
(the hits are team-indexed: 0x5ea0da in 0x5e9f10, the crate stack 0x5cb1b3 on another path, the weapon-name table
0x90c924), and the only register a bound leaves known on its fall-through path is 0x498ebb's.

Not in this layer: the scene actor table (2.7, task w32-actors), BubbleTrouble, NewSentryGun, ParticleEmitter and the
0x5cc9d0 sentinel (task w32-entities), the game's Lua (task w32-lua).

### In game (task w32-engine, W, `tools/playtest/scenarios/w32-engine.mjs`)

- 8/8/8/8 with `slots: 32` (level.test, DinerMight, safe spawns): the mode switched at the Test arm (no late switch),
  32 active (`activeMask` ffffffff, teams 0-7 / 8-15 / 16-23 / 24-31), ActiveWormIndex covered 0..31 in 34 turns, the
  camera followed slots 16 and 24 (shots), no kMaxWorms, CommentService or actor assert; after the quit mode 16 and no
  Active in 16..31 [V lease L-20261203-041218-a3ef].
- 32 active needs the game's Lua name helpers for slots 18..31 (task w32-lua, merged into `w32/engine` for these runs).
  Without them the level's Initialise fails ("attempt to index a nil value"), only slots 0..17 are active, and a
  WormManager getter then reads a null logical worm (crash in the 0x5b287b cave after `ASSERT(m_pLogicalWorm[nIndex])`)
  [V lease L-20261203-040046-8e51].
- 4/4/4/4 without `slots`: mode 16, and the `[teams]` lines, the jlog `applied` record and the teams fnv
  (63e462eed2962193) equal the 0.19 build's and this build's with `[Teams] Worms32=0` [V leases L-20261203-035512-b35c,
  -035659-e45b, -035857-46c4, -042658-85e8]. A level.test has no rules document, so no scheme fnv is logged on any build.
- 2x8 with `slots: 32`: mode 32, 16 active in slots 0..15, the checker 0 invalid, 12 turns [V L-20261203-042244-b949].

## Scene actor table (w32-actors): 100 -> 125 ids

Task w32-actors, branch `w32/actors` (on `w32/engine`). Generator `tools/w32/gen_actors.py` -> `src/teams/w32/actors_patches.inc`
(S, always on, applied with the engine set by one `Patcher`: all or nothing, one fnv); game-free part
`src/teams/w32/actors.{h,cpp}` (the stack fill, the low-water telemetry); hooks in `w32.cpp`; self-test `tests/w32_selftest.cpp`.

**125, not 127** [V Q2.2]: 0x7d and 0x7e are camera-director sentinels next to 0x7f, so ids 0..124 are the safe ones.
The plan's "127 ids" (MASTER 2.7, the w32-actors spec) reads 125 here. 0x7d..0x7f are never produced [V selftest].

**Layout** (size 0x3084 -> 0x3c74): records 0..124 at +0x84..+0x3928; the members +0x2e38..+0x3084 moved by D = +0xAF0
(count +0x3928, alliance byte +0x3929, the ActiveWormIndex binding +0x392c, the message interest +0x3930, 48 event
vectors +0x3934..+0x3b74); free stack u8[128] at +0x3b74; in-use flags u8[128] at +0x3bf4. The old flags +0x20..+0x84
are dead (the vanilla ctor loop still zeroes them).

**Table** (`gen_actors.py`): 62 S edits (58 in place, 4 caves for the disp8 -> disp32 flag sites 0x60c05c, 0x60c0bb,
0x60e952, 0x60de99), 66 checked ranges (3 hook sites and the kept ctor loop bound 0x60e8dc). The site list is Q2.4's.
The count init 0x60e8e7 is one raw edit (`c6 86 28 39 00 00 7c`: the new offset and 0x7c).

**Completeness scans** (the generator fails on any unclassified hit, in `--check` too):
- every dword 0x2db4..0x3084 in the whole image (data sections and the EH funclets included), each hit decoded from a
  known instruction start (the Ghidra functions, the callback 0x60e100, the class range swept linearly, `--index`) or,
  with no known start, from every decode that makes it a field: 40 patched, 85 rel32, 54 not a field, 199 the CRT LCG's
  `+0x3039`, 7 `test x,0x3000`, 4 foreign (0x4480f0's buffer layout, 0x708a7a `push 0x2ee0`), 662 in data [V];
- dwords 0xb8e..0xc21 in the class, the scaled `(3*type+0xb91)*4` form: the 8 leas of 0x60e2e0 [V];
- in the class and the funclets, every imm8 0x63/0x64 (not a branch) and every disp8 0x20 with an index or an lea (not
  esp/ebp): all patched except the kept ctor loop (0x60e8c5, 0x60e8dc) and 0x60d667 (another container) [V].

**Order preserving** [V selftest]: the ctor loop (100 rounds, kept) writes stack[i] = i at the new place; the mid hook at
0x60e8e0 then fills stack[0..24] = 100..124, stack[25..124] = 0..99, zeroes the flags, and the count starts at 0x7c.
Ids pop 99, 98, ... 0 (vanilla), then 124..100. While 100 or fewer are live the stack above index 25 is vanilla's stack
shifted by 25, so every allocation returns vanilla's id: 100 random alloc/free runs against a model of 0x60c020/0x60c0a0
agree id for id, and 100 runs up to 125 live never hand out a duplicate or an id >= 125.

**Telemetry**: mid hooks at the allocator's return 0x60c08b (bl = id, esi = this + id*0x74, type at [esp+0x10]) and in
the free after its flag clear 0x60c0c0 (eax = id, ecx = this). `teams.w32` gains `actors {cap, free, lowWater
(since the last WormManager appeared), bootLowWater, allocs, frees, overflows, grown, hooks, log}`; the jlog warning
`w32/actors_low` (and a `[w32] actors low` line) the first time fewer than 8 ids are free (re-armed at 16), and the error
`w32/actors_exhausted` (`[w32] actors EXHAUSTED`) for every allocation made with none free. The game's ASSERT
(`m_nFreeActorListIndex >= 0`) path is unchanged. `[w32] actors at the match load: N of 125 free` is logged when a
WormManager appears.

**Id log** (for the A/B test): `[Teams] W32ActorLog=1` logs every allocation and free as `[w32] actors log <seq>:
+id/type -id ...` (24 per line, flushed each frame). With `[Teams] Worms32=0` it installs only the two telemetry hooks
(over #1077's bytes, checked first) on the vanilla table, so the same build gives both streams.

**Install guard**: `w32::Install` refuses the whole layer when `[0x961870]` (the scene service) already exists (the ASI
loaded late: the table cannot grow under a live object), as it does for the WormManager.

**Pool telemetry** (status `pools`, the spike's sampler made permanent): `{mesh, custom, bitmap, text, spriteset,
particleset: [cap, free, match min], interests: [cap, free, match min], tasks: [svc, logic, other, max svc, max logic,
max other, table size]}`, the minima reset when a WormManager appears; `[w32] pool <name> exhausted` (jlog
`w32/pool_exhausted`) once per match, and `[w32] task table: other N of 527 ...` at each new 32-step over 288.

### In game (task w32-actors, W, `tools/playtest/scenarios/w32-actors.mjs`)

Every lease ended with the save unchanged and no survivor.
- **(a) the id order, 4/4/4/4, DinerMight** (4 single mines, 6 crates, 2 worms killed by mines and the turn ended,
  mine groups and crates to 135 allocations, a cluster grenade, 4 crates; `[Teams] W32ActorLog=1`):
  - Worms32=1 (grown, 125): 142 allocations, 79 frees, every id equal to the vanilla allocator model's for that event
    stream, no gap in the log [V L-20261203-052820-146a]; again on the final build: 148 / 93, 0 mismatches
    [V L-20261203-060320-8659].
  - Worms32=0 (vanilla table, the log-only hooks): 150 / 102, 0 mismatches: the model is the vanilla allocator
    [V L-20261203-053426-0213].
  - The two streams are identical for the match load (57 allocations, ids 99..43) and the first 4 mines: 61 allocations,
    64 events. They part at event 64 because the runs' events differ (the match RNG and the crate drops differ by run,
    so mine explosions and crates interleave differently), not because of the table: each run's ids equal what the
    vanilla allocator hands out for that run's events [V].
- **(b) 8/8/8/8 slots 32 under load** (16 mines in groups of 4, a cluster grenade, a scripted air strike on WORM1):
  free 36 of 125 at the start (vanilla: 11 of 100), low-water 16 to 27, up to 113 live (ids 100..124 used), no
  `m_nFreeActorListIndex`, no overflow, every id consistent with the 125-id model [V L-20261203-055120-0b25, -060759-049d,
  -061102-518c].
- **(c) 4/4/4/4 control, the same load**: free 68 at the start, low-water 48, no assert [V L-20261203-055330-7ad9].
- **Not the actor table: a hang at 32 worms under that load** (3 of 7 (b) runs: L-20261203-054547-2057 before the
  entities merge, -055543-9201, -061303-51e9; 0 of 7 runs at 16 worms). The main thread loops in the task table's chain
  walk 0x68e2d8 (0x5bc005 ParticleEmitterEffectEntity -> 0x68b927 -> 0x68e18f), sometimes after
  `ASSERT(hRes == S_OK)` at ParticleEmitterGraphicEntity.cpp:311 (0x4827b0 -> CreateObject 0x6f3d95 fails). The pool
  trail of -061303-51e9 shows the cause [V]: the "other" task slots (Core.MaxTasks 800: [273, 800) = 527) rose 463 ->
  518 of 527 in one second, the spriteset pool (300) was exhausted, then the hang; actors had 31 free. The probe's run 5
  hung at the same site with the 100-id table, so the spike's guess there (the shared spare id) was wrong. A passing run
  peaked at 440 of 527 with spriteset at 0 [V -061102-518c]. MASTER 2.10's budgets need revisiting at 32 worms: the
  task table (Core.MaxTasks, a boot-time static that 2.10 says not to raise without proof that 0.19 peers keep equal
  handles) and the spriteset pool (graphics only, can rise like MeshInstances). **Resolved by w32-budgets** (root cause:
  AddTask hands out a live slot when the "other" list runs dry; see "Budgets (w32-budgets)").


### Melange code that reads the patched bytes

- `gamestate::Check()` expects 0x50be0e, 0x50bf7e (unchanged) [V].
- `src/oasis/rpc/test_tools.cpp` `Ammo()`: accepts `.. 20 10 ..` and `.. 20 20 ..` at 0x50d640 and takes worms below
  `w32::Slots()`.
- Wormsign's enginecheck hooks 0x68a027/0x68a335 (inline) and 0x68a813 (mid, 5 bytes): no overlap with 0x68a118 or
  0x68a827 [V].

## Entities layer (w32-entities): the per-worm arrays inside sim entities

Task w32-entities, branch `w32/entities`. Generator `tools/w32/gen_entities.py` (same library and options as
`gen_engine.py`) writes `src/teams/w32/entities_patches.inc`; `w32.cpp` applies it as a second `PatchSet` ("entities")
next to the engine's, so the verify-first, all-or-nothing apply, the per-match B switch, the kill switch and the
patch-set fnv cover it too. `python tools/w32/gen_entities.py --check` verifies every range against #1077, that the .inc
is current and that no byte is shared with the engine set.

**Counts:** 23 S edits (8 in place, 15 in 13 caves), 8 B fields (all in place, 0x10 / 0x20), 2 relocations (into
Melange's `g_sentry[32]`), 33 checked ranges (4 of them the trace hook sites) [V generator, selftest]. Engine + entities:
185 checked ranges.

`x86patch.py` gained one edit kind, `code(a, new, old, table=None, roff=0)`: one instruction replaced by any
position-independent sequence (refused if it holds a relative branch or an eip-relative operand), in place when the
length is the same, else in a cave; with `table` the 4 bytes at `roff` are a relocation to a Melange table.

### Site table (every address in #1077)

| Entity | Site | Kind | Change | Tag |
|---|---|---|---|---|
| BubbleTroubleLogicEntity (factory 0x54f640) | 0x54f659 `push 0xa8` | S | 0xc8: room for u8[32] at +0xa8 | [V dis, review 1.5] |
| | accessor 0x54eb50: 0x54eb74, 0x54eb80 (`mov al,[r+esi+0x7b]`) | S (caves) | disp 0x7b -> 0xa8 | [V] |
| | update 0x54f350: 0x54f3e2, 0x54f514, 0x54f525; release 0x54f5b0: 0x54f5f3, 0x54f608 | S (caves) | disp 0x7b -> 0xa8 | [V] |
| | init 0x54f6e0: 0x54f9a8/0x54f9ab (`mov [esi+0x7b/0x7f],eax`), 0x54f9ae, 0x54f9b4 | S | 8 dword stores zero +0xa8..+0xc7 (a cave for the first two, disp edits for the last two) | [V selftest] |
| | update 0x54f350's stack u8[16] at [esp+0x20] (zeroed 0x54f3bb..0x54f3c7) | S (cave on 0x54f3bb) | also zeroes [esp+0x30..0x3f]: the frame's [esp+0x30..0x73] is unused (spike Q4.2); the writer 0x54f4df and the reader 0x54f510 stay | [V] |
| | 0x54eb58 `cmp bl,0x10` (accessor bound), loops 0x54f3f9, 0x54f542, 0x54f60d | B | 0x10 / 0x20 | [V] |
| ParticleEmitterLogicEntity (factory 0x5bf360) | 0x5bf379 `push 0x188` | S | 0x208: room for u32[32] at +0x188 | [V review 1.2] |
| | writer 0x5beb70: 0x5beeec (test), 0x5bef0c (store), indexed by the touched worm's slot (+0x30) | S | disp 0x140 -> 0x188 | [V] |
| | init 0x5be2e0: memset 0x5be66d `push 0x40` / 0x5be66f `lea eax,[esi+0x140]` | S (cave) | 0x80 bytes at +0x188 | [V] |
| | 0x5bf500's 16 zero stores 0x5bf746..0x5bf7a0 | S (cave on 0x5bf746) | `push edi; push ecx; lea edi,[esi+0x188]; mov ecx,0x20; rep stosd; pop ecx; pop edi` (stores eax, as the originals did); the other 15 stores now write the unused +0x144..+0x17f | [V] |
| | **0x5bf800's expiry walk (new, missed by the sweeps and the review):** 0x5bfc15 `lea eax,[esi+0x140]`, 0x5bfc1b `mov edx,0x10` (`sub edx,1; jne`) | S + B | base +0x188; count 0x10 / 0x20. At 16 a worm in slot 16+ would be poisoned by an emitter once and never again (its cool-down entry would never expire) | [V dis] |
| NewSentryGunLogicEntity (factory 0x56c770) | 0x56c789 `push 0x17c` | S | 0x23c: the vec3[16] at +0xbc is the object's tail, so it grows in place to [32] | [V spike Q4.3] |
| | fill 0x56c3f0, loop 0x56c41e | B | 0x10 / 0x20 | [V] |
| | target pick 0x56c440: candidate list u32[16] at [esp+0x38] (it ends at the return address) | S (2 caves + R) | the store 0x56c4f6 `mov [esp+eax*4+0x38],ebp` -> `mov [eax*4+g_sentry],ebp`, the pick 0x56c526 `mov ecx,[esp+edx*4+0x30]` -> `mov ecx,[edx*4+g_sentry]`; `g_sentry` is u32[32] in Melange (the sim is single-threaded and 0x56c440 does not recurse) | [V] |
| | loop 0x56c503 | B | 0x10 / 0x20 | [V] |
| 0x5cc9d0 (a worm number parsed from a name; 16 = none) | 0x5cca3d `mov edi,0x10` | B | 0x10 / 0x20; the only test 0x5ccab0 `cmp [esi+0x50],edi` uses the register | [V review 1.6] |
| scanner draw 0x5f77e0 | — | — | not per worm: its vec2[16] are the 16 compass marks (spike Q4.6); the dots are the engine set's 0x5f7389 / 0x5f73ee / 0x5f7e55 / 0x5f817f | [V spike] |

**The sentry is a relocation, not a C++ hook.** The plan (MASTER 2.6, spike Q4.3) asked for a C++ version of 0x56c440
in 32-mode. Moving only the candidate list keeps the engine's own code, its x87 distance tests and its one RNG draw
(`(rng >> 17) % count`) byte for byte, so 16-mode is the original algorithm and 32-mode is the same algorithm over 32
slots, with nothing to reproduce. The list is written before it is read in the same call, so a stale entry is never read.

**Offsets other code reads:** BubbleTrouble +0xa8 (u8[32]), ParticleEmitter +0x188 (u32[32]), NewSentryGun +0xbc
(vec3[32]); the old BubbleTrouble +0x7b..+0x8a and ParticleEmitter +0x140..+0x17f are unused. The emitter's live members
+0x180 / +0x184, which a poison write to slot 16 / 17 used to overwrite, are no longer in reach.

**Data-flow re-check for this layer** [V]: every reference to the moved ranges inside each class's functions (BubbleTrouble
0x54e400..0x550000 for +0x7b..+0x8b; ParticleEmitter 0x5bd000..0x5c0000 for +0x140..+0x187, which is how 0x5bfc15 was
found; NewSentryGun 0x56bda0..0x56e200 for +0xbc..+0x17b) is either patched above or belongs to another object (a data
container in `esi`, the sentry's helper object at +0x90, an argument).

**Trace** (`[Teams] W32Trace=1`, off by default; test evidence): four safetyhook mid hooks, their bytes checked by the
entities set so they never land on a patched byte. `[w32] trace bubble <this> in=[slots]` when a bubble's in-bubble array
changes (0x54f547, edi = this); `[w32] trace poison emitter <this> slot <n> cooldown <t>; +0x180 a -> b, +0x184 c -> d`
around each poison write (0x5beefe / 0x5bef13; `CLOBBERED` when either member changed); `[w32] trace sentry <this>
candidates=[..] pick <n>; positions known for <k> of slots 16-31` at each target pick (0x56c51f). `teams.w32` adds
`poison` (per slot: `P` poisoned, `p` pending, from Worm.Data +0x10c / +0x110, the two fields GameStateValidation
compares at 0x689913 / 0x689945), `bubble` (`B` = Worm.Data +0xec bit 8, which the bubble sets at 0x54f4d0) and the
trace counters.

The same switch adds three AIService hooks (gt-w32-ai), not in any patch set's checked ranges (that would change the
patch-set fnv), so `InstallTrace` checks their bytes itself and skips a site that differs:
- 0x4b39b4 (`cmp byte [0x959ac4],0` in 0x4b3820's AIParams loop; edi = slot, esi = team, bl = the team's CPU level):
  `[w32] trace ai: worm <n> (team <t>) set to CPU<l>` or `... human` for every slot the loop visits. Retail formats
  its own "Worm '%s' (index %u, team %u) set to CPU%u" only into AIPlanLog.txt under the command-line switch `/AITEST`
  (0x959ac0 = 2, set at 0x4dac84), which the harness cannot pass [V dis].
- 0x4b2feb (FUN_004b2fe0, the "Start a Default AI Turn" handler, after its reset of the thinking state; [esp+8] worm,
  [esp+0xc] team): `[w32] trace ai: think start worm <n> (team <t>) simT <ms> rng <hex>` (simT, rng: 0.21).
- 0x4b3edc (0x4b3da0, the first frame the thinking state reads finished, retail's "AIService: Thinking process has
  finished"): `[w32] trace ai: think done worm <n> (team <t>) in <ms> ms simT <ms> rng <hex>` (QueryPerformanceCounter). A turn can plan
  more than once (a move or a weapon that does not end the turn).
`teams.w32`'s `trace` adds `aiSlots`, `aiSet`, `aiSetHigh`, `aiThink`, `aiDone`, `aiDoneHigh`, `aiLastWorm`, `aiLastMs`,
`aiMaxMs`.

### In game (task w32-entities, W, `tools/playtest/scenarios/w32-entities.mjs`, `[Teams] W32Trace=1`)

Level.test Quick Game on DinerMight, human teams, safe spawns; weapons given with `level.test.lua` (BubbleTrouble,
SentryGun, GasCanister x9), worms parked with `level.test.placeWorm`, weapons taken with `level.test.selectWeapon` and
fired with `input.drive`.

| Run | Lease | What | Result |
|---|---|---|---|
| a1 | L-20261203-045648-ea5f | 8/8/8/8 `slots: 32` | boot ready, 185 checked ranges, fnv 88f4912c; mode 32, 32 active. **Poison:** a gas canister thrown by slot 16 with slots 17, 18, 24, 25 parked beside it: `poison` P on 8, 16, 17, 18, 24, 25; 1206 traced writes, 1005 of them to slots 16+, **+0x180 / +0x184 unchanged in every one** (0 -> 0, 1 -> 1, clobber 0). **Sentry:** placed by worm 10 on the diner floor; `trace sentry candidates=[21] pick 21; positions known for 16 of slots 16-31`; worm 21 knocked back. **Scanner:** red, blue, yellow and green dots (shots `a1-scanner`, `a1-sentry`, `a1-bubbleB`). No kMaxWorms / actor / CommentService assert; quit -> mode 16, Active 16..31 cleared [V] |
| a2 | L-20261203-051243-7435 | 8/8/8/8 `slots: 32` | **Sentry** by worm 1 with nothing parked on the gun: `candidates=[16] pick 16`, worm 16 knocked back, turns go on, no non-finite position or PersistStatsStorage assert [V] |
| b1 | L-20261203-052250-c9c6 | 4/4/4/4 without `slots` (control) | mode 16, mask 0000ffff; gas: slot 6 poisoned, 201 writes, clobber 0; sentry by worm 1: `candidates=[5] pick 5`; verdict pass [V] |
| a3 | L-20261203-053844-0869 | 8/8/8/8 `slots: 32`, one gas canister a turn | slots 24, 17 and 25 throwing: one `ASSERT(hResult == S_OK)` pair (PersistStatsStorage.cpp 164 / 172) each; slots 0 and 8: none. **Finding outside this layer** (below) [V] |
| c1 | L-20261203-053252-444f | 4/4/4/4, `[Teams] Worms32=0` (layer off) | Bubble Trouble baseline (below); verdict pass [V] |

Every lease ended `released` with `save: {changed: false}`; their build-before copies are deleted.

- **Bubble Trouble could not be driven by the harness, with or without the layer** [V a1, a2, c1]. Selected by
  `level.test.selectWeapon` (the bubble machine shows in the HUD), then Fire, FireUtil and a 2.5-4 s hold, with enemies
  stacked on the worm, 8 units beside it and 7 / 12 units straight in front: the game makes a
  `BubbleTroubleUtilityLogicEntity`, posts no `Weapon.Fired` and never a `BubbleTroubleLogicEntity`, so the in-bubble
  array is never written. With `Worms32=0` (no patch at all) it is the same, so this is the drive, not the layer. The
  utility's fire check 0x5504b0 (active worm +0xf0 == 0, then eight ray casts round the worm) refuses; why is [?]. The
  BubbleTrouble sites are covered by the generator, the class-wide offset scan and w32_selftest (sizes, the 32-byte
  zeroing of both arrays) only.
- **A worm parked on a sentry gun goes non-finite** [V a1]: in a1 worm 19 was parked on the gun's spot, its position
  read 0,0,0 from then on, `ASSERT(_finite(vPos...)) @ WXWormLogicEntity.cpp` repeated (18609 lines) and the turn never
  ended. a2 and b1, with nothing parked on the gun, had none of it, so it is the placeWorm drive [I]; a1's
  PersistStatsStorage asserts (164 / 172) came with the gas and sentry shots of that run only.
- **In 16-mode the sentry's tail is uninitialised heap** [V b1: "positions known for 15 of slots 16-31"]: the grown
  allocation is not zeroed (vanilla's ctor never zeroed its own 16 either). The fill 0x56c3f0 writes every walked slot
  before 0x56c440 reads them, so in 16-mode slots 16..31 are never read and in 32-mode they are written first, as 0..15
  always were.
- **Persistent stats for slots 16+ (a finding for the stats / results task, not an entities site)** [V a3]: `0x613f30` (PersistStatsStorage, vtable 0x86aff4: per-worm stat add) reads and writes the stat through the storage
  container (vtable +0x50 / +0x54), which refuses a worm of slot 16 or more; the asserts are non-fatal and the save
  was sandboxed and unchanged. The per-worm rows (0x613d60 checks the index against the container's own count at
  0x613e4d) are data, like the Worm.Data containers: growing them is [?] for the stats task and the guarded results run. **Resolved by w32-budgets**: the StoredStats rows
  of RoundStats / MatchStats follow the mode (B 0x615854; the vtable is 0x86af9c, 0x86aff4 is its +0x58 slot); see
  "Budgets (w32-budgets)".
- The poison trace shows the cool-down entry rewritten every 40 ms per worm in both modes: the 0x5bf800 expiry walk
  clears entries below the current time, so the walk count (B 0x5bfc1b) matters exactly as the review's array does.

## Budgets (w32-budgets): the task table, the interest pool, sprite sets and the stats rows

Task w32-budgets, branch `w32/actors`. Generator `tools/w32/gen_budgets.py` -> `src/teams/w32/budgets_patches.inc` (the
fourth PatchSet, "budgets", applied with the others by one `Patcher`); game-free part `src/teams/w32/budgets.{h,cpp}` (the
values, the task telemetry, models of the task free list and the interest fill); hooks in `w32.cpp`; self-test
`tests/w32_selftest.cpp` (TestBudgets).

### Root cause of the 8/8/8/8 hang [V dis, selftest model]

- The task table (Core 0x96d030, current table at +0x1c; built by 0x68c482 with Core.MaxTasks entries of 0x24 bytes:
  +6 first child, +8 free flag, +0xa next sibling / next free, +0xc task, +0x10 parent, +0x14 handle = slot | gen<<12)
  has one free list per category: services [1,81), logic [81,273), "other" [273,800). 0x68c77f chains each range with
  `next = min(i + 1, end - 1)`: **the last entry points at itself**.
- AddTask 0x68de04 pops with 0x68e05a (`entry = head; head = entry.next`): **no empty check**. Popping the 527th "other"
  leaves the head on slot 799 (itself, now live); the next create hands out slot 799 again. 0x68e05a zeroes its +6/+0xa/
  +0x10, AddTask links it under the new parent: the old parent's child list is cut, and the first KillTask 0x68e18f of a
  task in the lost part walks the parent's sibling list `while (entry[cur].next != self) cur = entry[cur].next` (0x68e2d8):
  it reaches the end (0), and entry 0 (the root, next 0) loops forever. That is the hang the actors runs saw
  (0x5bc005 ParticleEmitterEffectEntity -> 0x68b927 -> 0x68e18f): the trail rose 463 -> 518 of 527 "other" in a second,
  sampled every 30 frames, before the stall.
- The sprite-set pool (GRM.MaxSpriteSets 300) ran out in the same load, hanging or not; ParticleEmitterGraphicEntity's
  CreateObject 0x6f3d95 then fails (`ASSERT(hRes == S_OK)`, ParticleEmitterGraphicEntity.cpp:311). Graphics only.
- MRS interests fell from 1199 to 515 free as the tasks rose (about 2.4 per task); RegisterMessageInterest 0x690e3e
  fails with no log when the pool is empty, so it would be the next limit.
- The selftest model (TaskTableModel: 0x68c77f's build, 0x68e05a's pop, 0x68e3a0's push) reproduces it: the 528th pop
  of vanilla's table returns slot 799 again.

### The changes

| Site | Change | Kind | Mode |
|---|---|---|---|
| 0x8539c4 (Core.MaxTasks value pointer) | "800" -> Melange's "1600": "other" [273,1600) = 1327 (services 80 and logic 192 have their own properties) | R (data) | always |
| 0x853964 (MRS.MaxInterests) | "4096" -> "8192" | R (data) | always |
| 0x853984 (GRM.MaxSpriteSets) | "300" -> "1000" (graphics only, like Fixes.MeshInstances) | R (data) | always |
| 0x690874 (0x6904a7's fill loop) | cave: stack[c] = interest[(c + N - 4096) mod N] (identity for N = 4096) | S | always |
| 0x615854 (PersistStatsStorage reset 0x615750) | `mov [esp+0x14], 0x10`: StoredStats rows 0x10 / 0x20 | B | per match |
| 0x68e093 (pop), 0x68e3a7 (free) | mid hooks: exact per-category live count and peak, a pop past slot 799, the last free slot, a double hand-out | hook | telemetry |
| 0x68e2e9 (KillTask's walk) | mid hook, fail safe: next sibling 0, or a walk over 4096 steps, skips the unlink (eip 0x68e320) and logs `[w32] task table: task slot N is not in its parent's child list` | hook | only where vanilla loops forever |
| 0x615750 (stats reset entry) | mid hook: `[w32] stats rows: storage X reset to N worm rows (mode M)` | hook | telemetry |
| 0x618b80 (engine set) | **removed**: RoundStatsSummary 0x618550's `add edi,4; cmp edi,0x10` walks its 4 award lines ([ebp+0x2c] / [ebp+0x34] XString[4], [ebp+0x38] dword[4]), not worms. The loop ends after at most 4 lines (0x6188ff trims to 4), so the old 0x20 never wrote past them, but it was not a worm bound | — | — |

Install refuses the whole layer (as for a late WormManager or scene manager) when the task table, the MRS or the
sprite-set pool already exists: the properties are read once, when Core, the MRS and the GRM start. The ASI installs at
about 0.08 s, the GRM builds its pools at about 0.77 s [V run logs].

### Why the raised statics change nothing in a 16-slot match [V model, V runs below]

- Task table: freed entries go to the head of their list (0x68e3a0), so the order slots come back in depends only on
  the creates and kills. The 1600 list is vanilla's with "799 -> 799" replaced by "799 -> 800": every pop returns
  vanilla's slot, with vanilla's generation, until vanilla would return a live slot (its first double hand-out). From
  there vanilla corrupts its task table (the hang); the 1600 table returns 800 and on. Services and logic (the sorted
  update lists 0x68e6b1) are untouched. Model: 200 random create/kill runs, 336426 pops compared, all identical while
  vanilla's pops are free; 50 runs past 527 live: vanilla hands out a live slot in all 50, the 1600 table 800+ in all
  50 and never a live slot.
- Interests: the free stack pops interest 4095 first in both; the cave fills positions so the first 4096 pops are
  interests 4095..0 (vanilla's), then 8191..4096. Interest objects are heap memory (their addresses differ per process
  anyway).
- Sprite sets: graphics instances; the simulation never reads them (MASTER 2.10, as MeshInstances 550 -> 2000).
- Stats rows: the B keeps 0x10 in 16-mode.
- A 16-slot match that takes a slot past 799 logs `[w32] task table: other slot N in use in a 16-slot match` (warn,
  jlog `w32/tasks_beyond_vanilla`): the point where 0.19 would hang.

### PersistStats (slots 16+)

- StatsCollectorService (0x60fd10) owns PersistStats, RoundStats and MatchStats (PersistStatsStorage, vtable 0x86af9c;
  +0x50 get 0x613c80, +0x54 set 0x613d60, +0x58 add 0x613f30, +0x38 reset 0x615750) and the RoundShots / MatchShots
  stores. The damage and kill mappers (0x60eb00 ...) add to **RoundStats**; 0x610a60 folds rounds into MatchStats.
- A StoredStatsCollective holds WormStats (rows of 25 u32), TeamStats and TeamNames. The reset 0x615750 empties them and
  appends 0x10 StoredStats rows (0x615854). Get/set check the row (`index < count`, else return 1): slots 16..31 failed,
  hence `ASSERT(hResult == S_OK)` at lines 164 / 172 (0xa4 / 0xac) of every add.
- Round and Match are reset on Stats.ResetRound / Stats.ResetMatch (0x611320), RoundShots / MatchShots with them;
  MatchStats also at the service's start (0x60fd10) [V dis]. PersistStats is never reset there: its rows come from the
  save, and it is fed per team (0x614960 walks a collective's worm rows into team records; ImportTeamStats finds team
  records by name) [I dis], so the B does not change its saved form. The guarded results-screen run (gt-w32-local)
  covers the round and match end.
- Readers: every StatsSummary / Accolade / StatsCollector loop (0x60ffd4, 0x619413 ..., 0x61a0bf ...) indexes the
  storage through the vtable get, which checks the row count; RankedMatchStat 0x6334e7 sums per team into a 4-entry
  stack array (the team, not the worm, indexes it) [V dis].

### Telemetry

`teams.w32` gains `budgets {on, caps:[task entries, interests, sprite sets], live, peak, matchPeak (service, logic,
other), pops, frees, beyondVanilla, firstBeyondSlot, doubles, lastFree, walkGuards, statsResets, statsRows}`.

### In game (task w32-budgets, W, build `dist-va-w32bud`)

Every lease ended `released`, with no guard failure; the Steam save's sha256 (c648364e...) and mtime (2026-11-24) were the
same before the first run and after the last [V].

**(b) 8/8/8/8 `slots: 32`, the actors task's exact recipe** (`w32-actors.mjs b`: 16 mines in groups of 4, a cluster
grenade, a scripted air strike on WORM1), 10 runs, **10 pass, 0 hangs, 0 ASSERT lines** (no PersistStatsStorage, no
ParticleEmitterGraphicEntity), no task double hand-out, no walk guard, no pool exhausted, stats rows reset to 32 [V]:

| Run | Lease | Actors free (low) | Tasks peak svc / logic / other (cap 80 / 192 / 1327) | Past slot 799 | Interests free (low, of 8192) | Sprite sets free (low, of 1000) |
|---|---|---|---|---|---|---|
| b1 | L-20261203-065128-d910 | 9 | 48 / 102 / **833** | 541 pops (first: slot 800 at 528 live) | 3116 | 493 |
| b2 | L-20261203-065441-58b6 | 21 | 48 / 92 / 547 | 84 | 4598 | 679 |
| b3 | L-20261203-065657-2a40 | 26 | 48 / 93 / 631 | 157 | 4227 | 586 |
| b4 | L-20261203-065853-05a0 | 12 | 48 / 103 / 738 | 397 | 3618 | 549 |
| b5 | L-20261203-070048-7756 | 28 | 48 / 85 / 430 | 0 | 5151 | 730 |
| b6 | L-20261203-070310-366e | 25 | 48 / 90 / 457 | 0 | 4966 | 724 |
| b7 | L-20261203-070506-021b | 19 | 48 / 95 / 501 | 0 | 4722 | 667 |
| b8 | L-20261203-070702-bbf6 | 24 | 48 / 93 / 495 | 0 | 4777 | 678 |
| b9 | L-20261203-070856-e1e4 | 20 | 48 / 93 / 510 | 0 | 4648 | 698 |
| b10 | L-20261203-071051-546e | 24 | 48 / 88 / 354 | 0 | 5444 | 776 |

4 of 10 runs went past vanilla's 527 "other" tasks: each would have handed out a live slot on 0.19 (the actors runs
hung in 3 of 7). Other low-water marks over the 10: meshes 1393 of 2000, bitmaps 289 of 900, text 378 of 500, custom 70
of 100. The actor table's low-water reached 9 of 125 (b1): the next limit under this load, still above the warning.

**(c) 4/4/4/4 control, same load** (L-20261203-072346-1b34): pass; "other" peak **503** of vanilla's 527 (16 worms under
this load come within 24 slots of the 0.19 hang), actors low 47, interests low 4768, sprite sets low 676, stats rows
reset to 16 [V].

**16-slot identity:**
- `w32-engine.mjs b` (4/4/4/4 without `slots`, engine spawns), 3 runs (L-20261203-071247-a0de, -071422-9ee4,
  -071559-7f79): mode 16, teams fnv **63e462eed2962193**, the `[teams]` / `[rules]` lines and the jlog `applied` /
  `published` records identical to 0.19's (L-20261203-035659-e45b, dist-va-lw-019); the one log difference is 0.20's
  level.test arm line suffix `, slots 16` (w32-rules, present in the engine task's 0.20 runs too) [V].
- Wormsign, a 0.19 recording replayed (`w32-budgets.mjs`; level.test 4/4/4/4 on DinerMight, a fixed level: the menu's
  Quick Game picks its level at random, so a replay there fails "setup differs: level"):
  - rec3 (0.19, no inputs, 3777 ticks, L-20261203-073329-0430) replayed on dist-va-w32bud (L-20261203-073538-6d8c):
    **ticks 0..3775 matched**, the engine hash includes the `tasks` component. Tick 3776 (the quit) differs; 0.19 replaying
    its own recording (L-20261203-073811-9cdf) differs at the same tick with the **same** hash 3780122ba09c6244: a
    teardown artifact of a quit recording, not a build difference [V].
  - rec2 (0.19, 2 drive-fired shots, L-20261203-072607-8a2e): 0.19 itself, dist-va-w32act (no budgets),
    dist-va-w32bud and dist-va-w32bud with `Worms32=0` all diverge at tick 550 with the **same** hash 5c6c852e79bb293e
    ("worms"): a fired shot by `input.drive` is not replayed faithfully by any build; up to it all four match [V].
  - Raw task handles of a match differ between processes (generations depend on the boot's task churn), so the handle
    lists of the recording and the replay are not comparable across processes; the per-tick hash is the evidence.

## Integration smoke (w32-merge)

Task w32-merge merged release-0.19.0 (the Wormpot clamp a0cd4c3) and then w32/spike, w32/rules, w32/erg, w32/sim,
w32/solver, w32/lua, w32/engine, w32/actors (with the w32-budgets fixes) and w32/entities (already in w32/actors) into
`release-0.20.0`. Build `dist-va-w32` (`pt build --out va-w32`); scenario `tools/playtest/scenarios/w32-merge.mjs smoke`,
one solo lease on W (L-20261203-075509-d63a), `--guards on,matchStarted`, rules folder `rules-w32-merge-s2`.
Verdict pass, lease `released`, save unchanged [V verdict.json, the lease's ended record]:

| Check | Result |
|---|---|
| boot: `teams.w32` | ready, mode 16, 48 handles, actors cap 125, fnv 8640e970, sites s 140 / b 91 / r 21 / caves 59 / checks 258 |
| 8/8/8/8 `slots: 32` (level.test, safe spawns, DinerMight) | playing; mode 32, 32 active (mask ffffffff), no late switch (`[w32] mode 16 -> 32 (91 bounds)` at the arm), stats rows reset to 32 |
| checker (va-spawns 0.2.0) | 32 worms, slots 32, counts 8/8/8/8, 0 problems |
| turns | 6 turns on slots 16, 24, 0, 8, 17, 25 (level.test.endTurn) |
| asserts | 0 ASSERT lines in the 32-slot match |
| actors / budgets | free 36 at start, low-water 34 of 125, 0 overflows; tasks peak 48 / 78 / 259, 0 beyond vanilla, 0 doubles, 0 walk guards |
| quit | mode 16, Active 16..31 cleared (2 switches) |
| 4/4/4/4 without `slots` (engine spawns) | playing, `slots` 16; mode 16, 16 active (mask 0000ffff), checker 16 worms in 16 slots; 1 ASSERT (`m_bCanChangeWeapon`, which 0.19 also shows), no fatal assert |

The 32-slot start shot (`shots/va-L-20261203-075509-d63a-W-w32-merge-s2-32-start.png` in the run dir) shows the four
team colours in the team panel and scanner dots in four colours. The first try (L-20261203-075154-688d) stopped on a scenario bug after
its first four checks passed (the checker's empty `problems` table encodes as `{}`), and was rerun.

## Offline game test (gt-w32-local)

Scenario `tools/playtest/scenarios/w32-local.mjs` (phases in docs/playtest.md), solo leases on W, `--guards
on,matchStarted` (plus `allowKills` for stress, bubble, mixed and masskill), rules folder `rules-w32-gtlocal-<tag>`.
Every lease ended `released` with `save.changed: false`. Builds: dist-va-w32 7a8e25ea (the merge), 5772176b (+ the
slot reset), 21535757 (+ the kill-comment bound; `teams.w32` fnv ecc89b10, sites b 92 / checks 259, containers.blank true).

| Test | Lease | Build | Result |
|---|---|---|---|
| Checker controls on slots 16+ at 8/8/8/8 | L-20261203-100311-b6e2 (also 081402-6c2c) | 2153 | unmoved table: 32 worms, 0 codes; slot 17 placed 8 inside the floor: SOLID (+HEAD); slot 25 hung 10 over the sea: DRY (+NOGROUND); slot 30 parked on open ground: no code; the table passes again after the restores [V] |
| 4x8 rotation | 100311-b6e2 | 2153 | mode 32, 32 active, checker 0 of 32, spawns.report 32 / 0 unsolved (2 moved, 12.9 ms), `wum.game.worms()` 32 entries, 34 turns with ActiveWormIndex 0..31, `wum.game.turn().worm` = the slot on 16..26, 0 ASSERT lines, actors low-water 24 of 125. Shots of slots 16, 24 and 31 in the intro (name banners) and in play: scanner dots in four colours, the four team bars, name labels with health [V shots] |
| Weapons stress 8/8/8/8 | 101851-5443 (also 082324-8083) | 2153 | gas thrown by slot 8 poisoned slots 8, 16, 17 and 30; the sentry gun placed by slot 24; 15 single mines, 4 groups of 4, 6 crates, a cluster grenade, an air strike (6 explosions); 1 ASSERT (`m_bCanChangeWeapon`, also in 0.19), no hang; actors low-water 13; tasks other peak 659 of 1327 (586 past vanilla's slot 799, 0 doubles); interests low 3903 of 8192; sprite sets low 618 of 1000; address space free 641-649 MB, largest block 139 MB [V] |
| Weapons stress 4/4/4/4 (control) | 082831-3799 | 7a8e | actors low-water 49; tasks other peak 497 (0 past vanilla); interests low 4731; sprite sets low 735; address space as at 32 [V] |
| Bubble Trouble | 101851-5443 (also 083530-14f4) | 2153 | fired by slot 16 on flat open ground: BubbleTroubleLogicEntity + GraphicEntity, slot 16 inside the bubble (status `bubble`). Its fire check 0x5504b0 wants the worm at rest, five down-rays 16-36 ahead hitting ground with a normal over 0.707 and a clear 16-unit sphere: w32-entities fired it in the diner, where that fails [V dis, run] |
| 21 kills in one turn | 100311-b6e2 | 2153 | 7 worms of each of three teams drowned in one turn: the next turn plays, no CommentService.cpp:1402; 13 `kuMaxAssert` asserts (the comment queue passes 50; harmless); one `address space low` warning (largest block 102 MB) [V] |
| Mixed counts, slots 32 | 085437-de61, 092150-d28b | 5772 | 8/7/6/5, 8/8/8, 1/8/1/8, 8/8: planned counts, no clamp, mode 32, active = the sum, checker 0 invalid, 0 unsolved, turns go on (1/8/1/8 needs `allowKills`: the harness's one-worm-side guard) [V] |
| Wormsign record / replay | 093214-152a | 5772 | 8/8/8/8 with a 15 s turn time, 7 turns, recording header fixes `teams-1, worms-32`; replayed: compared 8340, matched 8340, the same spawns digest f793a806868bcd3d, `[w32] mode 16 -> 32` in the replay. With `level.test.quit` as the end (092432-cce7) only the last tick (the quit) differs, as in w32-budgets; the pause menu's Quit gives a clean stream [V] |
| The 0.19 build refuses it | 093920-4ce8 | 0.19 lw-019 | "replay arm refused: recorded with online sim fixes (worms-32) that a replay cannot apply" [V] |
| Busy ms, the same camera | 094017-b938 | 5772 | 4/4/4/4 then 8/8/8/8 twice, 60 s each: busy p95 31.78 / 31.88 / 31.83 / 31.89 ms (ratio 1.002), fps 35.6-36.0, solver 1-14 ms, 0 HANG lines. The box paces W at about 36 fps, so busy ms tracks the frame pace; the 32-worm cost is inside it [V] |
| Multi-round and the results screen | 094636-90cc (rd1), 095523-db72 (rd2) | 7a8e / 2153 | rd1: drowning 24 worms in one turn crashed (the kill-comment default) -> fixed. rd2: a Test with `scheme` Wins 2 still played one round: the match ended and the results screen showed (Team Red, 24 kills) for 5 minutes with no crash; the save went to the sandbox (`W\Melange\save`, written at the VM close) and the real SaveGame.xom kept sha c648364e and its 2026-11-24 time. This was the owner's one allowed results-screen run. A real two-round match is untested (the round count comes from the front end) [V] |

Product fixes from this test (release-0.20.0): the slot reset (6bf33e2: `wum.game.worms()` listed 6 stale dead worms in
an 8/7/6/5 after an 8/8/8/8 in the same process, and the Wormsign worm hash read their bytes) and the kill-comment bound.


## Modes and maps game test (gt-w32-modes)

Scenario `tools/playtest/scenarios/w32-modes.mjs` (phases in docs/playtest.md), solo leases on W, `--guards
on,matchStarted` (plus `allowKills` only in mines, survivor, destruction, statue and wormpot, turned off after the match
is quit), a rules folder per lease (`rules-w32-gtmodes-<tag>-<n>`), plugins va-probe, va-spawns (32-slot), va-kit and
foldspace; Kanly 1.4.0 and Kindjal 1.5.0 from the Steam Mods folder; Sandtide 1.1.1 (sandtide-1.1.1 5813095) staged with
`teamClockMs 20000, lineHeight 500`. Every lease ended with `save.changed: false`. Final build dist-va-w32 ece4346d
(c944ada). Each run reads `teams.w32` at its start (mode, active, actor low-water) and counts new ASSERT lines; none
had a kMaxWorms, m_nFreeActorListIndex or CommentService line.

| Test (MASTER 8) | Lease | Result |
|---|---|---|
| 4: NoRoomForError, The Windy Wizard, The Crate Escape at 4x8 | L-20261203-120933-8b62 | engine baseline: 0, 1 and 1 invalid of 32; safe: 0 invalid, 0 unsolved (2, 3 and 5 moved, 6-16 ms). No L6 [V] |
| 4: Caldera (foldspace) at 4x8 | 120933-8b62 | engine 0 invalid; safe 0 invalid, 0 unsolved, 16 knots. Needed the luagen fix below [V] |
| 4: RAND SPAWN VOLUME maps | 122117-8517 | the Destruction and Statue Defend random landscapes (the MultiMode templates): 4 distinct team boxes in the report, 32 worms, 0 invalid, 0 unsolved (6 moved). A Test cannot load them (below), so no engine baseline [V] |
| 4: mine factory | 120933-8b62 | MineFactoryOn (stdvs' CreateRandMineFactory), `level.test.fireFactory 10`: vanilla PlaceMines (launch false). Every mine appeared exactly R = 128 world units from one living worm (the factory's +0x20 + 1); the drawn targets were slots 7, 20, 27, 6, 19, 12, 31, 14, 23 and 8 (five in 16+) [V] |
| 5: 32-knot Erg levels (knots, teams) | L-20261203-123032-0db1 | erg-mcp built w32k32 (mode knots) and w32t32 (mode teams) from 32 floor spots of DinerMight; engine: every worm's turn-1 spawn on WORM<slot> (32 of 32, 16 of them 16+); safe: the same, 0 moved, 0 invalid. The compiled chunks carry the 0.20 forms (`W`-bounded loop; `TeamIndex * 8 + p`) [V] |
| 5: bad knots | 123032-0db1 | WORM17 inside solid, 20 over the sea, 22 on 21's point, 26 past the land, 28 150 over a roof, 31 on the edge of a 1-unit pole. Engine: 17 SOLID+HEAD, 22 COINCIDENT, 20 and 26 drowned; safe: 17 (G2), 20 (G1), 22 (G5), 26 (G1,G7), 31 (G4) moved by L1, 28 kept and alive (its landing is valid; in one run a random drum near it moved it for G6 only), 0 invalid, every other worm on its knot [V] |
| 5: an old 16-knot Erg map | 123032-0db1 | Caldera (teams mode, published by 0.19) twice at 4x8 safe: 0 invalid, 0 unsolved; the 16 knot worms (each team's first four, WORM<4t+p>) stood in the same places both times; the other 16 come from the engine's random spawn. Before the luagen fix 0.20 refused the pack ("is not a chunk generated by Erg") [V] |
| 6: Survivor | 123032-0db1 (also 110250-c39f, 120933-8b62) | Multi.StormTheCastle.S (the Survivor list, `level.test` with the inner-dot fix): alive and active slots 0, 8, 16, 24 (mask 01010101); slot 16 drowned in team 1's play phase: Survivor respawned slot 17 (`WormsLeft02` 8 -> 7), no Lua error [V] |
| 6: StatueDefend | 122117-8517 | Versus > Statue Defend, 4 human teams, rules teams {8, slots 32, safe}: `unspawn wrap StatueDefend`; team 3's statue count set to 0 (`g_TeamStatues[4]`): at the next DoOncePerTurnFunctions all of slots 24..31 were unspawned (`-1`), 24 worms played on [V] |
| 6: MultiplayerDestruction | 122117-8517 (also 115441-7bf4) | Versus > Destruction, the same set-up: team 3's `IsEnoughLandRemaining` made false in the script's environment: `DestructionTeamDied.3` = 1 and all of slots 24..31 unspawned [V] |
| 6: Wormpot | 123032-0db1 | OneShotOneKill: Energy 1 on all 32; EnergyOrEnemy: PoisonRate on all 32 (status poison on 0..31); SpecialistWorms at 8/8/8/8: `SetSpecialistTeam(8, 0..3)` through the clamp, no error, turns go on. Script path [I]: a Quick Game's reels stay "Nothing" (FE.Wormpot.Reel1 read 1 at the start after SetData in the match and the frontend's own WXMsg.SetDataResource), so stdvs' own SetWormpotModes ran in the live 4x8 match with the WormPot flag set and `Wormpot.SetupModes` held back. A start through the frontend's Wormpot screen is untested |
| 6: Sandtide 1.1.1 | L-20261203-120428-767d | Sandworms style at 4x8: team 2's glass emptied in its turn: `curse team=2 slots=16,...,23 status=ok`; on its next turn slot 17 broke out (rend, hp 100 -> 50); `Sandtide.State` = `freed=17:350:600|cursed=16,...,23|brk=-` [V] |
| 6: Kanly | L-20261203-120230-4496 | the Kanly style set, 32 worms, 0 invalid, 5 turns (slots 0, 8, 16, 24, 1), no Lua error [V] |

Product fixes from this test (release-0.20.0):
- **luagen** (14703b1): 0.20 refused every level or pack built by 0.19 or older with teams or areas spawns: their chunk's
  worm loops (`for i = 0, 15`) no longer matched the regenerated text. `Upgrade` accepts the 0.19 forms now and runs
  the current one (the same at 16 slots). erg_scene_selftest 511.
- **level.test base keys** (1d262d6): `Multi.<map>.S` (the game's Survivor copies) were refused for the inner dot.
- **level.test scheme numbers** (c944ada): `%.6g` wrote 1800000 as `1.8e+06`, which the engine's Lua refuses, so the
  whole game style was dropped (a Sandworms or Kanly Test ran as a Quick Game).

Limits found:
- The random-landscape levels crash the engine when a Test's Quick Game loads them (`0x477108`, LandscapeLogicEntity,
  read of 0xa8, before the match VM): Multi.Statue.ARABIAN at 4x8 and at 2x4 with 16 slots (L-20261203-111956-9959), and
  Multi.Destruction.ARABIAN at 4x8. Not a 32-worm fault; those modes are played from Versus.
- With Kanly or Sandtide + Kindjal loaded, a 4x8 start logs `address space low` (largest free block 84 MB; 102-139 MB
  in gt-w32-local without content mods). No allocation failed in these runs [V].
- A worm on a knot over DinerMight's diner roof (y about 310) slid off within seconds in some runs (600-1000 away, the
  watchdog's "fell"): the Erg spots are on the main floor.


## AI game test (gt-w32-ai)

Scenario `tools/playtest/scenarios/w32-ai.mjs` (`ai32`, `ai16`, `compare`), one solo lease on W per phase, `--guards
on,matchStarted` (the default "a side down to 1 worm" kill bounds the CPU fight), `--max-minutes 20`, rules folder
`rules-w32-gtai-<phase>-<lease>`, `[Teams] W32Trace=1`. Build `dist-va-w32ai` (091e1d02, release-0.20.0 with the AI
trace hooks above). Plugins: Landsraad 1.2.0 (landsraad-1.2 ee8727f, its test copy), va-spawns (32-slot), va-probe and
va-aiwatch, a test-only client mod the scenario writes into its output folder (each turn's start position and weapon,
first move, first weapon change, retreat phase, damage dealt). Landsraad sets all teams to N in its Teams tab; the
game's own Versus screens start Deathmatch with Funky Dudes (human), CPU Easy, CPU Normal and CPU Hard (the `versus4`
key route, Q6); the human team's turns are ended at once and the CPU teams fight until each had 3 turns.

| Check | 8/8/8/8 (L-20261203-125443-e155) | 4/4/4/4 (L-20261203-130513-aaaf) |
|---|---|---|
| Landsraad draft and preview | `{worms 8, spawns safe, slots 32}` (also in `wum.rules.draft()`), "With 4 teams: 8/8/8/8 - 32 worms (every player needs Melange 0.20)." | `{worms 4, spawns safe}`, no `slots`; "With 4 teams: 4/4/4/4 (16 worms)." |
| Match | 1 human + 3 CPU; `[teams] 4 teams: requested 8/8/8/8 -> 8/8/8/8`; mode 32, 32 active (ffffffff), `wum.game.slots()` 32 | mode 16, 16 active (0000ffff) |
| Checker / solver | 32 worms, counts 8/8/8/8, 0 problems; report 32 active, 9 moved, 0 unsolved | 16 worms, 0 problems; 0 unsolved |
| AIParams loop (0x4b3820) | visits slots 0..31; slots 8..31 set (24: CPU1, CPU3, CPU5 by team), 0..7 human | visits 0..15; 4..15 set (12) |
| CPU turns | 10 judged: team 1 slots 8, 9, 10; team 2 slots 16, 17, 18; team 3 slots 24..27. Every one moved or changed weapon and fired (retreat phase), damage 20-86 a turn | 9 judged, slots 4..6, 8..10, 12..14, all acted |
| Thinking (first plan, ms) | median 3539, max 4755; by team (Easy/Normal/Hard) 4206 / 3473 / 3127 | median 3219, max 11636; 4981 / 3395 / 3183 |
| Asserts | 1 (`WXFE_LandscapeEntity.cpp`, the frontend's, seen before); no AITurnAction, kMaxWorms or m_nFreeActorListIndex | the same one |
| Layer at the end | mode 32, actors low-water 39 of 125, 0 overflows; 14 think start / 14 done (10 on slots 16+) | mode 16, low-water 74 |

[V both verdicts pass, save unchanged.] The CPU planning time at 32 worms is about the same as at 16 (median 1.10x;
per CPU level within the spread of single turns): AIPlan's 100-worm target limits were never the constraint. Both
runs logged `address space low` (largest free block 84 MB) at the match start with Landsraad loaded, at 16 as at 32;
no allocation failed. 0x959ac4 (the all-CPU flag that forces CPU5 on a level-0 slot) was 0 in both.

## LocalNet pair and 0.19 compatibility game test (gt-w32-net-pair)

Scenario `tools/playtest/scenarios/w32-net-pair.mjs` (MASTER 3.4; section 8 tests 9 and 10). Builds: 0.20 =
`dist-va-w32ai` (091e1d02, release-0.20.0 b43ae70), 0.19 = `melange-wt-019/dist-va-lw-019` (55d5a82b). Pair runs: one
pair lease each, `--guards on,matchStarted`, `--max-minutes 30`, va-spawns (32-slot), va-probe, va-kit and foldspace on
both, Landsraad test copies (1.2.0 ee8727f, 1.1.0 e64bec8) per machine, `--exempt va-spawns,va-probe,landsraad`, a fresh
`Rules.Dir` per run, Multi.DinerMight picked through `WXD.Level.LastPlayed`. The mixed builds: `pt deploy` installs one
build and the scenario copies the other build's `melange.asi`/`Melange.pdb`/`Melange.exe` onto one instance; the
`builds-as-planned` check reads each game's `Melange 0.x.0 starting` line. Turns: `turn select --via kit` and `turn fire
--via press` on the active machine, 10 fired turns, then `pt desync --turns 3`.

| Run | Lease | Setup | Result [V verdicts, save unchanged] |
|---|---|---|---|
| gate | L-20261203-132349-eb55 (A+B) | host 0.20 + Landsraad 1.2, joiner 0.19 + Landsraad 1.1 | Landsraad's All teams 8 at the menu (4 teams could start) wrote `{worms 8, spawns safe, slots 32}`. In the lobby the 0.19 joiner logged "rules 4fa109851c2f112e from HostA can't be used here (unknown_field): teams.slots: 'slots' is not a teams field"; the host's member row `ack=err:unknown_field`, start held (`holding 1`, "JoinB can't use these rules (unknown_field)") with both ready. The host's All teams 4 (2 lobby members: 8 worms) made Landsraad drop `slots`; the joiner acked a300dcff31691a26 and the held start went ahead by itself. 30/30 checks |
| gate (match) | same | 2x4 `teams {worms 4, spawns safe}`, no key | 0.20 mode 16 (`000000ff`), checker 0 problems both, tables equal, solver digests equal, applied `1;a300dcff31691a26;0a76f4ed2a16cd74;8a5045f3151fb81d` on both, 10 fired turns, `pt desync` PASS (compared 13338 / 13320, diverged 0), the hash exchange named "Melange 0.19.0" on the host, 0 ASSERT lines, no TurnEndValFailed |
| eq | L-20261203-133154-3813 (A+B) | host 0.19 + Landsraad 1.1, joiner 0.20 + Landsraad 1.2 | the same document by `pt flow localnet --launched`: the applied form is byte-identical to the gate run's (`...;8a5045f3151fb81d`), 0.20 mode 16, 10 fired turns, `pt desync` PASS (13775 / 13749), 0 ASSERT. 23/23 |
| m32 | L-20261203-134059-7203 (A+B) | both 0.20; host Landsraad 1.2, joiner Landsraad 1.1 | All teams 7 at the menu wrote `slots: 32`; the host's lobby edit to 8 (slots kept, through `wum.rules.setDraft`) reached the 1.1 joiner: toast "Host changed 4 rules: Team 1 worms 8, Team 2 worms 8, Team 3 worms 8, +1 more", read-only Teams tab with 8s and "With 2 teams: 8/8 (16 worms)." (docshot `m32-ls11-peer`), no Lua error. Match: `[w32] mode 16 -> 32 (92 bounds)` on both, 16 active (`0000ffff`), checker 0 problems (slots 32), tables equal, solver digest 43026029c0eb7863 on both (1 moved), applied `1;4fa109851c2f112e;0a76f4ed2a16cd74;8d7e3eabbd2f344c` equal, 10 fired turns, `pt desync` PASS (11835 / 11828), actors low-water 67 of 125, 0 ASSERT, no TurnEndValFailed. 31/31 |
| m32 try 1 | L-20261203-133556-caf7 (C+D) | the same | infrastructure: both games' main threads stalled at the same second 3 s after launch inside the game's CRT file I/O (MSVCR90 under 0x642c07) and wrote no more log lines; `flow boot` timed out after 4 min. The same build booted on A+B and W around it. Retried once (above) |
| rec | L-20261203-132329-20ca (W) | 0.19 | `teams`: level.test 6/3 safe, TurnTime 15 s, 6 turns, 7612 ticks, feature `teams-1`; `plain`: 2 human teams with no counts, engine spawns, 3 turns, 6034 ticks, no feature. Both left by the pause menu's Quit |
| replay | L-20261203-132957-9161 (W) | 0.20 | `teams`: compared 7612, matched 7612; `plain`: compared 6034, matched 6034; mode 16 throughout (no `-> 32` line), the teams recording's spawns digest equal, 0 ASSERT |

Notes:
- With equal counts and the lobby's own spacing, the 16-slot solver kept every worm (moved 0, digest 0000000000000000)
  on both versions; the 2x8 run in 32-mode moved one worm and both peers agreed on the digest.
- Phase 6 of the task (one machine fielding two teams so slots 16+ play on a pair) is not possible: Q6, each NetPlayer
  owns one team. Slots 16..31 online remain covered by the quad only.
- A Landsraad 1.1 player on 0.20 sees a `slots: 32` document's counts read-only; its preview line still says "The game
  holds 16 worms in all" (true for 2 players), and it shows no worm-limit row. The edit 7 -> 8 changed 4 rules (the
  four team counts; `slots` stayed 32), so its toast had no raw `slots` key to show.

## LocalNet quad game test (gt-w32-net-quad)

Scenario `tools/playtest/scenarios/w32-net-quad.mjs` (MASTER section 8 tests 11 and 12, the net half), based on
lw-net-quad.mjs. One exclusive A+B+C+D lease (`lease-quad.mjs`, `--guards on,matchStarted`, `--max-minutes 45`), all
four on `dist-va-w32ai` (091e1d02, release-0.20.0 b43ae70) with the Landsraad 1.2.0 test copy (ee8727f), va-spawns
(32-slot), va-probe, va-kit and foldspace, `--exempt va-spawns,va-probe,landsraad`, a fresh `Rules.Dir`, LocalNet
BasePort 47700 / MemberLobbyData 1 / PeerTimeoutMs 30000, Multi.DinerMight. A creates the match with Max Players 4
(host4), B, C and D join one at a time.

| Run | Lease | Result [V verdict, 37/37 checks, save unchanged, Documents replays unchanged (111)] |
|---|---|---|
| quad | L-20261203-135446-1178 (A,B,C,D) | **Lobby:** with 4 members Landsraad 1.2's All teams 8 wrote `{worms 8, spawns safe, slots 32}` by itself; every member acked 4fa109851c2f112e ("every member (4) agreed"); `teamPlan` = 8/8/8/8, total 32, cap 32, not clamped; the preview on every peer "With 4 teams: 8/8/8/8 - 32 worms (every player needs Melange 0.20)." and every peer's view carries `slots: 32` (joiners read-only; docshots `quad-teams-A`, `quad-teams-D`); the start was not held (no `[starthold]` line). **Match:** `[w32] mode 16 -> 32 (92 bounds)` on every peer, 32 active (`ffffffff`, 16 in slots 16+), patch set ecc89b10 on all four; checker 0 problems of 32 on every peer, tables equal (slots 0..31); spawns digest 1edf176478f5e14d on all four (28 kept, 4 moved, 0 unsolved); applied `1;4fa109851c2f112e;0a76f4ed2a16cd74;3ed6268edbb8d96d` equal and the host's check ok for JoinB, HostC, JoinD; team order JoinD, HostC, HostA, JoinB on every peer, GameInitData 8 each. **Play:** 12 of 12 turns fired (bazooka, `va.press` on the active machine only, no other machine local at the time): worms 16, 24, 0, 8, 17, 25, 1, 9, 18, 26, 2, 10 on A, B, D, C, so round 1 was slots 0, 8, 16, 24. `pt desync` per pair (A-B, A-C, A-D) PASS: each peer compared 15717..15775 ticks with each of the other three, diverged 0, the same turn-end ticks, content hash 7ed1497cd9dcdbb4. Actors low-water 31 of 125 (36 free at the start), 0 overflows; 0 ASSERT lines on all four; no TurnEndValFailed |

Multi-round online (MASTER test 12, net half) is **not possible** [V disassembly]: `GameLogicService::HandleEndOfGame`
(0x4fb880) reads `Wins` from GM.SchemeData (0x4fbfdf `mov ebp, [esi+0x114]`), bumps the winner's rounds won (0x4f51f0,
`inc [team+0x14]`), and when `AppDataService::IsLocalGame` (0x4d3ed0) is false sets `ebp = 1` (0x4fc10d) before
`cmp ebx, ebp; jb <next round>` (0x4fc157). A decided round online therefore always ends the match on its results screen
(the `WXNET.WinMatch` text), whatever the scheme or a rules document says, so the run was not attempted (it could only
reach the results screen). Melange does not touch this code. CHANGELOG 0.20.0 lists it as a known limitation;
docs/rules-fields.md notes it under `Wins`.

Notes:
- The core's notice line read "Host rules: Standard, 0 changes (4fa10985), agreed 4/4" while Landsraad said
  "6 changes": the core's count leaves out the `teams` member (as in 0.19, cosmetic).
- 4-peer LocalNet was stable: lease to release took about 9 minutes, no retry was needed, no lobby drop.

## Final gate (gt-w32-final)

MASTER section 8 test 14, on the final branches: release-0.20.0 (this commit's parent cff8923 for the code), Landsraad
1.2.0 `landsraad-1.2` ee8727f, Sandtide 1.1.1 `sandtide-1.1.1` 5813095, the 32-slot va-spawns (`melange-private-wt-w32`
de93679). One build for every run: `pt build --out va-w32-final`, Melange 0.20.0, melange.asi sha256
80907dee39c9c4d74178b1ee535da1b452b3da84410b2900f92bd09977ef5e1e. Old peers: 0.19 `melange-wt-019/dist-va-lw-019`
(55d5a82b), 0.18 `melange-wt-018/dist-va-gate3`, 0.17 `melange-wt-playtest/dist-va-017`, Landsraad 1.0.0 (git archive of
origin/main) and 1.1.0 (`landsraad-1.1` e64bec8).

Offline [V]: `scripts/selftest.ps1` EXIT=0 (teams 117, w32 101, spawns 262, level_test_teams 49, rules_doc 261,
erg_scene 511, ...); Landsraad 1.2 `run_tests.py` 15/15 (with the 0.20 `lua54_cli`); Sandtide 1.1.1 `tools/validate.ps1`
ok and 95 unit tests ok; erg-mcp `test.ps1` 453/453.

The lw-* scenarios take `--spawns` (the 32-slot checker) for this gate, and `lw-landsraad-teams.mjs` follows Landsraad
1.2 on a 32-slot core (`TEAMS.cap32()`): All teams 8 is `{worms 8, spawns safe, slots 32}`, the preview reads "8/8/8/8 -
32 worms", and the 4-team Quick Game plays 8/8/8/8 in 32-mode instead of the 0.19 cut. `lw-net-quad.mjs` keeps the
16-worm cut, so it ran with Landsraad 1.1 on 0.20 (the 16-slot behaviour of a 1.1 lobby); `w32-net-quad.mjs` is the
Landsraad 1.2 quad.

| Scenario | Lease | Checks | Verdict |
|---|---|---|---|
| lw-landsraad-teams A (LS 1.2, W) | L-20261203-151143-2838 (retry) | 50/50 | PASS: preview 8/8 - 16, 8/8/8 - 24, 8/8/8/8 - 32 worms; Quick 4 teams 8/8/8/8 mode 32, 32 active, checker 0 problems, 0 unsolved; rules off: scheme fnv 676e0b67e0ebe469 = vanilla |
| lw-landsraad-teams B (W) | L-20261203-142649-58f0 | 22/22 | PASS: 1 human + 3 CPU 8/3/3/2, presets, mode switches keep `slots: 32` |
| lw-landsraad-teams C (W) | L-20261203-143203-a001 | 21/21 | PASS: 2x8 with `slots: 32` recorded and replayed, compared 2129 = matched, same digest and teams fnv |
| lw-spawns-test matrix (reduced, W) | L-20261203-153122-9bbe | 4/4 runs | PASS: DinerMight 2x8 16 kept, 8/8/8/8 (no key: 4/4/4/4) 16 kept; CrateEscape 2x8 1 moved, 4/4/4/4 4 moved; 0 invalid, 0 unsolved |
| lw-modes survivor+knots (W) | L-20261203-145829-ddc5 | 32 | PASS: engine and safe each |
| lw-net-pair diner (LS 1.2) | L-20261203-143051-b2d3 | 24/24 | PASS |
| lw-net-pair old (0.18 joiner) | L-20261203-151932-96c6 (retry) | 19/19 | PASS |
| lw-net-quad quad (LS 1.1) | L-20261203-155713-4cc6 | 21/21 | PASS: 8/8/8/8 cut to 4/4/4/4 on every peer, mode 16 |
| landsraad-config local / net / compat | 144436-59ef / 143553-c7e5 / 151014-1da2 | 30 / 22 / 10 | PASS |
| landsraad-presets net / local | 151426-823e / 152505-e987 | 31/31, 21/22 | PASS except the known `net.replay-localnet-recording` (drum) limitation |
| sandtide-clock net (C+D) / scaled (W) | 152514-1166 (retry) / 153320-d437 | 11/11, 7/7 | PASS |
| w32-local rotation,stress (A) | L-20261203-151921-3ca1 | 20/20 | PASS: 34 turns over 0..31, gas poisons 16-18, actors low-water 15, no pool exhausted |
| w32-modes cramped (NoRoomForError, CrateEscape, Caldera), survivor, wormpot (A) | L-20261203-154157-a6b0 | 18/18 | PASS |
| w32-ai ai32 (W) | L-20261203-143519-1213 | 23/23 | PASS |
| w32-net-pair gate / eq / m32 / replay | 144819-af95 / 145533-a9e1 / 150254-10c8 / 151906-6e64 | 30 / 23 / 31 / 13 | PASS |
| w32-net-quad quad (LS 1.2) | L-20261203-154748-7e4a | 37/37 | PASS: 32 active on all four, digest 017a549c24b80d7e x4, 12 fired turns (round 1 slots 0, 8, 16, 24), desync per pair clean, actors low-water 31 |

First tries that failed, each retried once (none a product bug):
- lw-landsraad-teams A (L-20261203-141627-992b): ran while the selftest build loaded the box. The Versus key route lost
  the main menu's RETURN twice (it ended in Help & Options > Control), and `1.mcp-propose` failed without detail (the
  check then recorded only the status). The retry, with the MCP answers in the check's detail, passed 50/50.
- lw-net-pair old (L-20261203-143545-955e): the run's `<out>/../ls100` (Landsraad 1.0.0) was missing (harness set-up).
- sandtide-clock net (L-20261203-144251-2ccb): `water-at-roundtime` saw the first rise 34 ticks after the second turn
  start past the crossing; the probe samples once a second. The retry saw it 1 tick before that start.

Every lease ended `released` with the save unchanged; Documents/Melange/replays unchanged (111 files); no
`kMaxWorms`, `m_nFreeActorListIndex`, `CommentService` or `TurnEndValFailed` line in any run. The ASSERT lines seen are
the known ones: DeterminismChecker (match-console turn ends), HRESULT in ParticleEmitter/PayloadGraphic (Sandtide runs,
the same counts as the 0.19 gate), `m_bCanChangeWeapon`, `WXFE_LandscapeEntity.cpp`.
