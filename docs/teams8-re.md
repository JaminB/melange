# 8 teams: reverse engineering, site list and patch plan (task re-t8, Melange 0.21)

Target: WormsMayhem.exe build #1077 (sha1 a2e3a569a798cf2f90185757578d013ec7a13dd1, image base 0x400000).
Scope: the owner's option, **up to 8 teams in at most 4 alliances**. The alliance table stays at 4, GameInitData keeps
its 4 team blocks, teams 5..8 come in through Melange, the vanilla HUD stays bounded to teams 0..3, and a match with 4 or
fewer teams must stay byte- and hash-identical to 0.20.

Marks: **[V]** = verified in the exe (address given, checked by a tool in `tools/teams8`), **[I]** = inference, to be
proven by the task that implements it.

## 0. Verdict (Gate G4): GO

- Every site in sweep-teams8's loop list (30) and appendix (53) is classified: `tools/teams8/t8sites.tsv`, checked by
  `t8check.py` (177 sites, 0 errors) [V].
- The data-flow sweep found **94 more sites** in the classes a byte scan cannot see. The largest group is WormManager's
  per-team and per-alliance vector arrays (30 sites). None of them needs a new technique: every fix is one of the four
  w32 kinds (S, R, B, H) plus a guard (G).
- **106 MUST sites** in total (S 10, R 31, B 15, H 29, G 14, and 7 that are right as they are once their neighbours move).
  w32 shipped 259 checked ranges in 4 sets, so this is **well inside sweep-teams8's estimate**, not above it.
- The engine task split stays, with two tasks added (section 9). Revised total: **27-33 tasks** for the whole 8-team
  feature (sweep-teams8 said 25-35 for this option).
- Two things are **not** proven by static work and are the first job of the implementing tasks: the WormManager layout
  change (section 4.3) and the net surrender path for team indexes 4..7 (section 5).

## 1. Tools and how to rerun them

All in `tools/teams8`, same inputs as `tools/w32` (the exe and Ghidra's `functions.tsv` under `../melange-private/re`,
or `$MELANGE_EXE` / `$MELANGE_RE`). Python 3.12 with capstone 5.

| Tool | Output | What it does |
|---|---|---|
| `t8lib.py` | — | Loader. Decodes every Ghidra function and also the code **outside** Ghidra's functions (4102 gaps, about 10 % of .text: static initialisers, EH funclets) as `gap_<addr>` pseudo-functions, so no sweep skips them. |
| `t8flow.py` | `out/t8flow.txt`, `out/t8flow.tsv` | Team-index data-flow sweep. Sources: worm +0x127, the team argument of the 8 team accessors (with the stack slot or member it came from), team +0x6c (alliance), the named values CurrentTeamIndex / SurvivingTeamIndex, functions that return a team index, and one level into callees. Sinks: indexed memory operands, switches, compares, shifts, stored fields, globals, members. |
| `t8scan.py` | `out/t8scan.txt` | Pattern scans: A constant-index accessor calls, B vector iterators over 4 elements, C GameInitData readers and the team-block offsets they touch, D per-team resource names, E the AI compares against 10, F every 4-case jump table with its selector, G count-down loops of 3 or 4, H every count-up loop bounded by 3 or 4 in the image. |
| `t8sites.tsv` | — | The classified site list (hand-written from reading the code). |
| `t8check.py` | `out/t8sites.txt` | Checks each address is an instruction boundary, that all 30 loops and 53 compares are classified once, and prints the counts. Exit code 1 on error. |
| `t8ctx.py`, `t8fn.py`, `t8raw.py` | — | Readers: loop body or context, a whole function, every reference to a static address range. |

Results [V]: t8flow reports 90 functions (IDX 116, CMP 51, ARG 51, FIELD 20, MEMBER 12, SWITCH 8, SHIFT 1, GLOBAL 1).
t8scan reports 63 GameInitData readers, 50 four-case jump tables, 39 count-down loops and 85 count-up loops of 3 or 4.
Known noise in t8flow: lines tagged `T*` / `A*` are a scaled value that stays tainted down a straight-line block.

## 2. Facts that the plan rests on [V]

- **The assert function 0x638889 does not stop the game.** It logs every time (0x962698 is only a re-entrancy flag) and returns. So a failed
  `uTeamIndex < kMaxTeams` assert is noise, and the code after it **runs with the bad index**. Asserts are not guards.
- **Rm handle tables** (4 handles each, between the 16-entry worm tables): 0x95b528 Team.Data, **0x95b538
  TeamPersist.Data** (rounds won at +0x14), **0x95b588 Inventory.Team**, 0x95b598 Inventory.Alliance. This corrects the
  labels in w32-re.md, which has 0x95b538 and 0x95b588 the other way round. Init 0x50d350 formats `Team.Data%.2d`,
  `Inventory.Team%.2d`, `TeamPersist.Data%.2d` in one loop (bound 0x50d559) and `Inventory.Alliance%.2d` in a second
  (0x50d5af). Release is 0x50b1f0.
- **Eight accessors** read those tables: 0x50bf60, 0x50bff0, 0x50cae0, 0x50cb90 (Team.Data), 0x50c0d0, 0x50c160
  (TeamPersist), 0x50c520, 0x50c5b0 (Inventory.Team). The team is the last-pushed argument of all but 0x50cae0
  (out, team). 0x50cae0 maps team -> alliance -> RGB table 0x90f820, and 0x50cb90 has a 4-case **alliance** switch
  (0x50cc1f). Both stay as they are: colours follow the alliance.
- **No accessor is called with a constant team index** (t8scan A). Code never names "team 2" directly.
- **GameInitData** has 4 fixed team blocks at +0x2c, +0x94, +0xf4, +0x14c and NumberOfTeams at +0x14. Eight per-slot
  accessors (0x67c67f, 0x67c6c8, 0x67c74f, 0x67c798, 0x67c7e1, 0x67c836, 0x67c882, 0x67c92d) are 4-case chains whose
  default case asserts and then **returns the index itself as the value** (0x67c6ed).
- **AI** (item 6): the "sized 10" limits are asserts only (0x4a471f, 0x4a4832, 0x4a4892 `cmp bl,0xa`; 0x4a497e
  `cmp eax,0xa`). The thinking team is a scalar global (0x90ea6c, read once at 0x4a4786). t8flow finds **no array
  indexed by team in the AI code**. A stock-AI team at index 4..7 needs no patch there.

## 3. The classified site list

The full table is `tools/teams8/t8sites.tsv` (and `out/t8sites.txt` with the instruction at each address). Summary:

| Source | Sites | BOUND | ASSERT | SWITCH | ARRAY | ALLIANCE | HUD | GID / NET | OTHER |
|---|---|---|---|---|---|---|---|---|---|
| 30 loops (sweep 1.5) | 30 | 14 | — | — | 2 | 2 | 9 | 2 | 1 |
| 53 compares (appendix) | 53 | 3 | 13 | 7 | — | 4 | — | 3 | 23 |
| new (flow, scans, reading) | 94 | 18 | 5 | 12 | 41 (+14 storage) | 1 | — | 3 | — |

### 3.1 The 30 loops [V]

| Class | Sites | Fix |
|---|---|---|
| Team count, simple | 0x4ebfd2, 0x4f524d, 0x4f52a9, 0x4f6115, 0x5b40d7, 0x5d63d6, 0x5d66a9, 0x7b8be1, 0x7b8c49, 0x7b8cc8 | B: bound byte 4 -> team count of the match |
| Team count, with a container | 0x4f5fca (`Inventory%d.WeaponDelays`) | B, after the containers exist (section 4.2) |
| Team count, keep at 4 | 0x59b0ff (default setup from static tables of 4), 0x61e7f3 (outline colour, mask in a u8), 0x62ff0e (Leaderboards) | keep; teams 4..7 are set up by Melange, the stats call is gated |
| Stack array of 4 | 0x5b54d1, 0x5b55da (`uTeamPending[4]` at [esp+0x1c] in 0x5b52b0; the next local is at +0x24) | H (section 4.3) |
| Alliance count | 0x4f61b5, 0x5b557a | keep |
| Vanilla HUD | 0x5e98a8, 0x5e99a6, 0x5e99b1, 0x5e9ac7, 0x5e9b1a, 0x5e9c0d, 0x5ea306, 0x5ea311, 0x5eae93 | keep at 4, guard the callers (section 6) |
| Net / GameInitData slots | 0x70651e, 0x708fb6 | section 5 |
| Not a team | 0x5b4579 (3 tries) | none |

### 3.2 The 53 compares [V]

| Class | Sites | Fix |
|---|---|---|
| Assert on a team index, nothing behind it | 0x58efa5, 0x5aa3e1, 0x5aa4b2, 0x5c8871, 0x5ca7fb, 0x5f808c | B (4 -> 8) so the log stays quiet |
| Assert in front of an array of 4 | 0x5e7c43, 0x5e982b, 0x5e9a43, 0x5e9f9b, 0x5eb6b7, 0x5fde6e (HUD), 0x600b95 (sentry, static u8[4] 0x95dfa8) | G (HUD), R (sentry) |
| Team bound or guard | 0x5b3e75, 0x5b54fb, 0x7b8c2c | B |
| 4-case switch on the team | 0x55a450 (GirderKit): `InventoryN.WeaponDelays`; 0x5c8581 (Crate), 0x600f08 (WeaponPanel), 0x597fd9 (WeaponFactory): GameInitData custom weapon; 0x61358d, 0x618aed (stats); 0x62fe3d (Leaderboards) | H for the first four, G / keep for stats |
| Alliance | 0x4fc096, 0x59035d, 0x5b50b8, 0x5b5596 | keep |
| GameInitData team count | 0x4cb1e8, 0x635181, 0x706523 | keep (NumberOfTeams stays <= 4) |
| Not a team (weapon fields, worm state, resource type checks, tries, row counters, a `% 5` comment switch) | 0x493dda, 0x5985e4, 0x5988f5, 0x5abac0, 0x5abad4, 0x5abd35, 0x5abdce, 0x5ad827, 0x5b4673, 0x5b46b6, 0x5ca383, 0x5ca4aa, 0x5ca8af, 0x5e0c5a, 0x5f697f, 0x5f7e37, 0x603797, 0x6135ac, 0x618760, 0x61877e, 0x6188ff, 0x61b5dc, 0x61e10e | none |

The default cases of 0x5c8581 (0x5c85b9) and 0x600f08 assert and then **read through a null pointer**; of 0x597fd9 (0x598116) asserts and
returns; of 0x55a450 asserts, then uses the null handle it never resolved (0x55a49e).

## 4. What the data-flow sweep added (item 2)

### 4.1 Stack arrays [V]

- **0x4f66c0** (GameLogic): `u8[4]` at [esp+4], written at 0x4f66fa with the worm's team as index, then counted with an
  unrolled 4-byte sum. A team index of 4 or more **overwrites the return address**. New MUST, H (a cave with an 8-byte
  array, or a C++ replacement of this small function).
- **0x5b52b0** (WormManager turn order): `uTeamPending[4]`, see 4.3.
- HUD: 0x5e7950 `[esp+team*4+0x30]`, 0x5e8300 (a stack table of the 4 names `HUD.Energy.Visible.Team00..03` indexed at
  0x5e83e2), 0x5e97f0, 0x5e9a00, 0x5e9f10, 0x5eb620 `[esp+team*4+0x18]`. See section 6.
- Results: 0x6334de in 0x633400 and the loops 0x6326ca, 0x632bb6, 0x633096 (RankedMatchStat). Bounded by
  GameInitData.NumberOfTeams, which stays <= 4; the service is gated in AI matches.

### 4.2 The `Inventory%d.WeaponDelays` container family [V]

Each team has a named data container. It is **not** behind an accessor, so the storage relocation does not cover it.

- Format sites (`push 0x821cb0`): 0x493e8b, 0x4f4e4f, 0x4f5f05, 0x50d6df, 0x50d97c.
- Literal names `Inventory0..3.WeaponDelays`: the switch 0x55a450, the if-chain in 0x54ff40, and
  0x601070, which loads the 4 handles into WeaponPanel members +0x28..+0x34. Those are read as `[this+team*4+0x28]` at
  0x6027db and 0x602f62.

Corrected by t8-containers: the switches 0x5c8581 and 0x600f08 are **not** in this family. They pick the team's custom
weapon from GameInitData, as 0x597fd9 and 0x4f7bff do. What was built is in "Containers layer" below.

Plan of re-t8 [I]: Melange clones `Inventory4..7.WeaponDelays` at boot (the w32 boot-clone path), the format sites work as they
are, the three switches and the if-chain get a cave that formats the name for team >= 4, and the WeaponPanel sites
read a Melange table for team >= 4 (the panel is only ever shown for the local player's own team).

### 4.3 WormManager: vector arrays per team and per alliance [V]

The object holds `std::vector[4]` per team at +0x6c (12 bytes each) and `std::vector[4]` per alliance at +0x9c, back to
back. Constructor 0x5b2b39 / 0x5b2b58 and destructor 0x5b3159 / 0x5b3170 use the vector iterators (0x6fe913 /
0x6fe8b0) with count 4; EH funclets 0x7d6ef3 / 0x7d6f09.

| Array | Access forms and sites |
|---|---|
| team, +0x6c | `lea [t+t*2+0x1b]` 0x5b3f80, 0x5b514b, 0x5b5902 · `add eax,9` 0x5b56f5, 0x5b5d5f, 0x5b5d8f · `[x+r*4+0x70]` 0x5b3f8a · `lea esi,[ebx+0x70]` with the count-down `mov ebp,4` 0x5b5c66 |
| alliance, +0x9c | `lea [a+a*2+0x27]` 0x5b3f05, 0x5b3fd8, 0x5b5823 · `add eax,0xd` 0x5b50d6, 0x5b50f4, 0x5b5107, 0x5b5126, 0x5b55b4, 0x5b587a · disp 0xa0 0x5b3f12, 0x5b3fe5, 0x5b54e3 · unrolled x4 in 0x5b4030 (0x5b4036..0x5b4070) and in 0x5b52b0 (0x5b5424..0x5b54ae) |

**Built differently from this plan** (the alliance vectors go to +0x24, so nothing grows): see "WormManager layer".

Plan [I]: **the team vectors grow in place to [8]** (they then cover +0x6c..+0xcb, exactly the old team + alliance
space), and **the alliance vectors move to the end of the object**. Then no team-vector site changes (7 rows marked
KEEP), `add eax,0xd` becomes `add eax,0x34` in place, the disp32 sites are edited in place, and only the three
`lea [a+a*2+0x27]` sites (disp8) need a cave. The allocation is `push 0x1f0` at 0x5b4a69 in the exe and 0x270 with the
w32 engine set, **which owns that operand**; 8 teams needs 0x2a0, so the value must come from one generator
(`tools/w32/gen_engine.py` takes the larger size when the teams-8 storage set is present). The alliance cycle
`and r,0x80000003` (0x5b5806, 0x5b5836) stays.

Because this is always-on storage (S), a 4-team match changes layout but not behaviour: the alliance vectors are the
same four vectors at a new offset. That must be shown by the hash test in section 8.

The turn-order function 0x5b52b0 also needs its `uTeamPending[4]` stack array made 8 wide (loops 0x5b54d1, 0x5b55da,
value check 0x5b54fb). The next local sits 8 bytes above it, so this is a cave or a C++ replacement (H), not a byte.

### 4.4 Other new sites [V]

- **Sentry gun**: static `u8[4]` 0x95dfa8 by team (0x56c364, 0x56d290, 0x600bae; assert 0x600b95). The next static is
  at 0x95dfac. R into a Melange `u8[8]`. Its neighbour 0x95dfa4 is by alliance and stays.
- **Count-down team loops**: 0x4fa15d and 0x4fa1c0 (`mov esi,4`, GameLogic, every team of one alliance), 0x5b5c66. B.
- **0x4f7b10** (called per team from 0x4fa150): a 4-case switch on the team over GameInitData's custom weapon
  references (0x4f7bff, default 0x4f7c7a). H, with 0x597fd9.
- **Scanner HUD 0x5f8140**: `[pColourMap+team*4+0x20]` reads an IntegerArray resource by team and passes the result to
  0x50cae0 as a team index. G: clamp to the alliance's first team for team >= 4.
- **Team stored in other objects** (no array, nothing to do): 0x524880 (CurrentTeamIndex into +0x28), 0x5a58c0,
  0x5aaac0 (alliance byte), the GameStateValidationMsg team byte 0x6897d2 (a u8, 8 fits).
- **Classes with arrays of 4 that are not per team** (t8scan B): NewLoadingScreenService 0x509620, SavingIconService
  0x50db60, HomingLockOnGraphicEntity 0x560010, ControllerSelectScreenService 0x4b6be0 / 0x4b7040, and the 0x5b4180
  placement tables 0x955788 / 0x955800 (by alliance).

## 5. Net (item 3) [V structure, I behaviour]

(re-t8's reading, before the change. What was built is in "Net layer".)

The lobby and GameInitData know **4 player slots**. The game's own net code works on slots, and assumes slot i is team
i in one place only.

| Site | What it does | For team indexes 4..7 |
|---|---|---|
| 0x706432 (loop 0x70651e) | Reads CurrentTeamIndex, takes the team's owner key (Team.Data +0x18) and looks it up in the 4 GameInitData slots through 0x67c6c8. Called from 0x707155, 0x707277, 0x707bc5, 0x7082ca, 0x708fdc, 0x709827, 0x709a3e, 0x709f2f. | **Works by key, not by index** [V]. It is right as long as the owner of a team 4..7 also holds a slot 0..3. |
| 0x709827, 0x709a3e | Only call 0x706432. | Same. |
| 0x708a97 (loop 0x708fb6) | SurrenderPlayer: for each slot i whose key is the leaving player's, if `i == CurrentTeamIndex` (0x708c63) it marks the **current** team surrendered (0x708cca) and ends the turn; else it flags the player (+0x52) "at next turn". | **Wrong for 4..7** [I]: when the leaving player's team 5 is on turn, i is never 5, so the turn is not ended. Needs a hook (H), or the takeover path must run first. |
| 0x706954 (0x706afe) | `WXNET.Team%d.Ready` for the 4 lobby slots. | Keep. Ready state of teams 5..8 follows their owner's slot (Landsraad). |
| 0x708025 (0x7080e8) | `WXNET.Player%dTalking` for 4 lobby players; calls 0x50bf60 with the slot index (0x708056). | Keep. |

Rule for the roster [I]: **every machine that owns a team must own at least one of teams 1..4**. With at most 4
alliances and at most 4 lobby players this can always be arranged by ordering the roster (one team per player first).
t8-init must enforce it and t8-net must test it.

The only writers of Team.Data +0x72 (Surrendered) are 0x708cca and 0x5b4d40 (WormManager 0x5b4d00) [V].

## 6. GameInitData policy, HUD, results, frontend (items 4 and 5)

**NumberOfTeams stays at most 4** [V evidence]: ControllerSelectScreenService (0x4b6be0, 0x4b7040) indexes member
arrays of 4 and the static table 0x90ed40 by it, RankedMatchStat (0x631fe0..0x633b20) sizes three member arrays of 4
(+0x6c, +0x7c, +0x8c) and stack arrays by it, 0x635181 asserts 2..4, and the frontend writers (0x4caf60, 0x742ab0,
0x7b9b90) fill 4 blocks. Of the 63 GameInitData readers (t8scan C), the ones reached during a match with a team index
are 0x597fd9, 0x4f7b10, the per-slot accessors and the stats/results code.

So [I]: GameInitData describes teams 1..4 only. Melange creates teams 5..8 after the engine's own setup and serves
their name, owner key, custom weapon and worm data from its side channel. The 8 per-slot accessors get one generated
cave each: index >= 4 returns the Melange value instead of the index.

**HUD** [V sites]: the vanilla team bars are fixed at 4 in EnergyBarManager (member [4] at +0x78, loops in section
3.1), EnergyBarEntity (0x5e7950, 0x5e8300), HealthPreview (members +0xac[4], +0x118[4], +0xdc u8[4]; 0x5eb719) and
WormHealthName (+0x7c[4]; 0x5fd56e, 0x5fde6e). They stay at 4. Every entry that takes a team index gets a guard that
returns early for team >= 4 (G: 0x5e7c43, 0x5e982b, 0x5e9a43, 0x5e9f9b, 0x5eb6b7, 0x5fd56e, 0x5fde6e, and the
indexed sites 0x5e79ee, 0x5e83e2, 0x5eb719). The asserts already sit at those entries, so each guard is the assert's
own compare turned into a branch to the function's exit. Melange draws the bars for teams 5..8 (t8-hud).

**Results** [V sites]: MatchStatsSummary 0x617d90 fills `WXFE.MatchStatsList.Team%u` for 4 rows (0x61814d) and 0x617970
switches over the 4 GameInitData blocks (0x617a67); RoundStatsSummary 0x618550 (0x618aed), WormStatsSource 0x613340
(0x61358d), StatsSummary 0x619a90 (calls 0x67c67f with a team index), Leaderboards 0x62fc30 / 0x62ef40. Plan: results
show the top 4 and Melange overlays the rest; the stats sources get the guard; Leaderboards and RankedMatchStat are not
run in AI matches (owner decision).

**Frontend resources x4** (t8scan D: `WXFE.MatchStatsList.Team%u`, `HUD.Energy.Visible.Team00..03`, `FE.Red`..,
`WXNET.Team%d.Ready`, `WXNET.Lobby.Player%d.Name`): none is extended. Landsraad owns the lobby for teams 5..8.

**Modes with a per-team layout** (Statue Defend, Fort) are refused above 4 teams, so 0x4f73c0 and the statue/land
loops in 0x632550..0x632f20 are not touched.

## 7. Patch-set plan (item 7)

Same rules as w32: sets are generated, every range is checked against the exe before it is written, Validate refuses
bytes that two sets touch, and S rows are always on while B rows are written per match. A match with 4 or fewer teams
writes no B row.

| Set | Generator | Kind | Rows | Sites |
|---|---|---|---|---|
| `t8_storage` | `tools/teams8/gen_storage.py` | R | 17 | **built (t8-storage), per match, see "Storage layer"**: 8 accessor loads, 3 init leas, 3 release loads + 3 release stores -> `g_team` / `g_persist` / `g_invteam` u32[8] |
| | | S | 10 | accessor bounds 0x50bf65, 0x50c00c, 0x50cae5, 0x50cb95, 0x50c0d5, 0x50c17c, 0x50c525, 0x50c5cc (4 -> 8); init bound 0x50d559 (4 -> 8); release walk end 0x50b2ab (0x10 -> 0x20). The static ctor / atexit thunks are checked, not patched |
| `t8_wormmgr` | `tools/teams8/gen_wormmgr.py` | | 48 | **built (t8-wormmgr), per match, see "WormManager layer"**; the plan's rows follow |
| | | R | 13 | alliance vectors to the object's end: 0x5b50d6, 0x5b50f4, 0x5b5107, 0x5b5126, 0x5b55b4, 0x5b587a, 0x5b3f12, 0x5b3fe5, 0x5b54e3, 0x5b4036.., 0x5b5424.., 0x5b2b58, 0x5b3159 |
| | | H | 7 | caves for 0x5b3f05, 0x5b3fd8, 0x5b5823; iterator counts 0x5b2b39, 0x5b3170 (+ funclets 0x7d6ef3, 0x7d6f09); `uTeamPending` 0x5b54d1 / 0x5b55da |
| | | S | 1 | size 0x5b4a69 (through the w32 engine generator) |
| | | B | 2 | 0x5b5c66, 0x5b54fb |
| `t8_bounds` | `tools/teams8/gen_bounds.py` | B | 24 | **built (t8-bounds), per match, see "Bounds layer"**: loops 0x4ebfd2, 0x4f524d, 0x4f52a9, 0x4f5fca, 0x4f6115, 0x5b40d7, 0x5d63d6, 0x5d66a9, 0x7b8be1, 0x7b8c49, 0x7b8cc8, 0x4fa15d, 0x4fa1c0; guards 0x5b3e75, 0x7b8c2c; asserts 0x58efa5, 0x5aa3e1, 0x5aa4b2, 0x5c8871, 0x5ca7fb, 0x5f808c; net 0x70651e, 0x706523, 0x708fb6 |
| `t8_arrays` | `gen_arrays.py` | H | 1 | 0x4f66c0 stack u8[4] |
| | | R | 4 | sentry u8[4] 0x95dfa8: 0x56c364, 0x56d290, 0x600bae, assert 0x600b95 |
| `t8_containers` | `tools/teams8/gen_containers.py` | H | 6 | **built (t8-containers), per match, see "Containers layer"**: 0x55a450, 0x5c8581, 0x600f08, 0x54ff40, 0x6027db, 0x602f62, and a check of the 5 format sites |
| | | G | 12 | HUD and scanner guards (section 6), stats guards 0x61358d, 0x618aed |
| `t8_init` | `gen_init.py` | H | 10 | GameInitData accessors x8, 0x597fd9, 0x4f7bff |
| `t8_net` | (in `t8_bounds`) | B | 3 | **built (t8-net), see "Net layer"**: no hook needed |

`gen_bounds.py` reads `t8sites.tsv` (act = B), so the list and the patch cannot drift apart. Every generator asserts the
instruction text recorded in `out/t8sites.txt` before it emits a row.

### Page-guard probe design (4x2 and 8x4)

(The plan. What was built is in "Arrays and the probe".)

A dev-only switch (`MELANGE_T8_PROBE=1`, never in a release build), in the style of the w32 probes:

1. **Relocated tables on guard pages.** The three `handle[8]` tables, the sentry `u8[8]` and the container handle table
   are each placed at the end of a committed page followed by a `PAGE_NOACCESS` page. An access at index 8 or more
   faults; a vectored handler logs EIP and the address.
2. **Old tables watched.** The old tables share a page with the worm tables, so they cannot be protected. Instead the
   four debug registers watch read/write on slot 0 of 0x95b528, 0x95b538, 0x95b588 and on 0x95dfa8 after the
   relocation is applied. Any hit is a site the relocation missed.
3. **Assert log.** 0x638889 is hooked to log file, line, text and return address every time (the game logs only the
   first). In an 8-team match any assert whose text names a team (`kMaxTeams`, `uTeamIndex`, `uTeam <= 3`,
   `m_uTeamIndex`) is a missed bound or guard; in a 4-team match the log must be empty.
4. **Guarded entries.** Each G site counts calls with team >= 4, so the log shows which vanilla HUD and stats paths
   were asked for teams 5..8 (and that they returned without touching memory).
5. **WormManager.** The object is allocated at the end of a guard page (size 0x2a0), and a stack cookie is written
   above the widened `uTeamPending` and above the 0x4f66c0 array and checked at exit.

Runs: **4x2** (4 teams, 2 worms each) with the storage sets on and no B rows must give zero probe hits and the same
per-turn state hash as 0.20 on the same seed. **8x4** (8 teams, 4 worms each, 4 alliances, 32 worms, so it also
exercises w32) is played to the results screen with the save sandboxed and must give zero faults, zero watch hits and
zero team asserts.

## Storage layer (task t8-storage, built)

Code: `src/teams/t8/` (`t8.cpp` the game glue, `t8_state.cpp` the game-free state and the capability flag, `t8.h`,
the generated `storage_patches.inc`); generator `tools/teams8/gen_storage.py` on `tools/w32/x86patch.py`; selftest
`tests/t8_selftest.cpp`; wiring in `src/teams/apply.cpp` (`ChooseTeams`).

**Per match, not always on.** The plan above (section 7) had the storage rows always on, like w32's S layer. The task's
acceptance asks for more: a match with 4 or fewer teams must leave every byte of the set as in 0.20. So the whole set
is switched like w32's B layer: `t8::SetMode(8)` verifies all 36 checked ranges against #1077 and writes the set (the
Patcher's Apply); `t8::SetMode(4)` puts every byte back (Rollback). The relocations are disp32 fields written in
place and the bounds are imm8 (4 -> 8, 0x10 -> 0x20), so the set needs no cave and leaves nothing behind.

| When | What |
|---|---|
| ASI start (`teams::Install`, after `w32::Install`) | Validate and Verify the set (nothing written); the release hook: w32's (`w32::SetBeforeRelease`); with `[Teams] Worms32=0` the 8-team layer is not installed (see "WormManager layer") |
| first frame with the containers loaded (`AppReady`, the game's Team.Data03 handle set, `Team.Data03` found) | `Team.Data04..07`, `TeamPersist.Data04..07`, `Inventory.Team04..07` cloned from slot 03 (DRM AddResource, as w32 clones Worm.Data18..31) and their 12 handles resolved (DRM vtable +0x74, as the Rm init does) into slots 4..7; one blank of each (`Team.Data.T8Blank`, `TeamPersist.Data.T8Blank`, `Inventory.Team.T8Blank`) for t8-init; then `Part::Storage` is ready |
| `teams::OnFrozen` (all three freeze paths) | `teams.max` 8 -> mode 8, else 4; never under a running match, never while a Test is armed |
| `OnVmCreated` | re-asserts (a switch there logs `[teams] t8 late switch`) |
| `OnVmClosed`, the frame poll when nothing asks for 8, a Test arm | mode 4 |
| switch to 8 | slots 0..3 of the three Melange tables are copied from the game's tables (the same handle objects), then the set is written |
| Rm release 0x50b1f0 (shutdown) | mode 8: the patched walk releases and zeroes `g_*[0..7]`; the old tables (same handles 0..3) are zeroed first, because their atexit dtors (0x8067e0, 0x806800, 0x806840, element dtor 0x4194bb: release if non-zero) would release them again. Mode 4: the vanilla walk releases the old tables; we release slots 4..7 |

**Why the Rm init rows never run** [V]: 0x50d350's only caller is 0x4d7ca0 (App init, at boot). By the time any match
can ask for 8 teams it has run with #1077's bytes, so the game's tables hold slots 0..3 and slots 4..7 come from the
boot pass (the same reason w32 never patches the worm init bound 0x50d487). The init rows are in the set only so the
patched code is consistent as a whole.

**Slots 04 and 05 already exist** [V, game run L-20261207-003953-f1ea]: the game's own data carries `Team.Data04/05`,
`TeamPersist.Data04/05` and `Inventory.Team04/05`, so the boot pass makes 6 containers (06 and 07), not 12, and keeps the
game's 04 and 05. Their alliance bytes (+0x6c) are **4 and 5**, outside the 4-entry alliance table; the clones 06 and 07
carry slot 03's alliance 3. t8-init must set the alliance (0..3) of every team 4..7 before anything reads it (0x50cae0
indexes the colour table by it).

**The static thunks** [V]: each old table is an array of 4 handle objects built at CRT start by
`eh vector ctor iterator(table, 4, 4, 0x4054ba, 0x4194bb)` (0x7e1e80, 0x7e1eb0, 0x7e1f10; 0x4054ba zeroes) with an
atexit `eh vector dtor iterator` (0x8067e0, 0x806800, 0x806840). They stay on the old tables (which keep handles 0..3 in
both modes); their bytes are checked ranges of the set, never written.

**Capability flag.** `t8::Part` lists the 9 parts of the layer (storage, bounds, wormManager, arrays, containers,
init, state, net, hud). `rules::roster::SetTeams8Ready` (the lobby's `teams8_unavailable` gate and
`registry().teams.maxTeams`) is published true only when every part is ready, so this task alone does not advertise
8 teams. Each t8 task calls `t8::SetPartReady(Part::<its part>, true)` when its layer is installed.
`wormManager` and `containers` are the two tasks re-t8 proposed (section 9); whichever task builds them sets them.

**Fnv.** `t8::PatchSetFnv()` (the set's rows) is folded into the teams fnv (`TeamsFnv(..., teams8Fnv)`, the byte 8
then the fnv) only for a match that runs in mode 8; a match with 4 or fewer teams hashes 0.20's bytes. The status
verb also reports the fnv of the live bytes of every checked range (`bytesFnv`) next to #1077's (`vanillaFnv`): in
mode 4 they are equal.

**Status verb** `teams.t8` logs `[t8] status {...}`: `ready, mode, installed, applied, off, why, sites {s, r, checks},
fnv, bytesFnv, vanillaFnv, bytesVanilla, teamContainers, handlesHigh, blanks, made, switches, refused,
layerReady, parts`. `teams.t8 dump` adds `[t8] containers [...]`: per team 0..7 the three names (by DRM lookup), the
handle each table holds, the container the game's own accessors (0x50bf60, 0x50c0d0, 0x50c520) return for that index
(only for an index the current tables hold), the alliance byte (+0x6c) and the class.

**Kill switch:** `[Teams] Teams8=0` installs nothing (`Ready()` false; a max-8 document is refused with an ERROR line
and acked `teams8_unavailable`). A max-8 document on a machine whose layer is not ready logs
`[teams] t8 mode 8 REFUSED for ...` (never silently 4).

Regenerate and check:

```sh
python tools/teams8/gen_storage.py           # writes src/teams/t8/storage_patches.inc and prints every site
python tools/teams8/gen_storage.py --check   # every checked range against the exe, the .inc current, no byte shared with the w32 sets
```

## Bounds layer (task t8-bounds, built)

Generator `tools/teams8/gen_bounds.py` -> `src/teams/t8/bounds_patches.inc`; installed by `src/teams/t8/t8.cpp` as a
second set of the storage layer's Patcher, so both sets are verified, written (mode 8) and put back (mode 4) together,
all or nothing. `Part::Bounds` is set with `Part::Storage`.

- **24 rows, each one byte, 4 -> 8**: 13 loops, 2 guards, 6 asserts, and the 3 rows of the "Net layer". The generator takes them from `t8sites.tsv` (act B)
  and stops when the list, the expected instruction, the jump after it or a byte differs.
- **The value is 8, not the match's team count.** The loops therefore also visit the unused teams of a 5 to 7 team match,
  as #1077's visit the unused teams of a 2 or 3 team match. See "For t8-init" below.
- **2 of the 26 B rows are left out on purpose**: 0x5b5c66 and 0x5b54fb (set `wormmgr`). There the 4 is the size of an
  array that is still 4: 0x5b5c66 would clear the alliance vectors as team vectors, 0x5b54fb would let an index of 4..7
  write past `uTeamPending[4]`. They are in the WormManager set (below), which grows those arrays.
- **0x4f5fca needs `Inventory4..7.WeaponDelays`** [V]: the loop resolves the name and calls through the handle without a
  null check (0x4f5f35..0x4f5f41). So the boot pass also clones those four from `Inventory3.WeaponDelays`, and mode 8 is
  refused while one is missing (`delaysHigh` in the status, 4 when complete). This is only the containers' existence: the
  switches, the if-chain and the WeaponPanel of section 4.2 are the "Containers layer".

**For t8-init** (teams 4..7, the used **and the unused** ones, in a mode 8 match) [V sites]:

| Field | Must be | Read by |
|---|---|---|
| alliance +0x6c | 0..3 (the game's 04 and 05 hold 4 and 5) | 0x5d65fd -> 0x50c690, which loads 0x95b598[alliance] after a non-fatal assert |
| +0x68 | 0 for an unused team | 0x5b40cf counts the teams where it is not 0 |
| surrendered +0x72 | 1 for an unused team | 0x4f52a1 in 0x4f5280 counts an alliance's teams that have not surrendered; the clones 06 and 07 carry alliance 3 |

**Wormpot**: 0x5d65c0 picks a secret weapon per visited team through 0x68c015, so mode 8 makes more of those calls
than #1077 (not traced: whether 0x68c015 is the synchronised random source).

```sh
python tools/teams8/gen_bounds.py           # writes src/teams/t8/bounds_patches.inc
python tools/teams8/gen_bounds.py --check   # every row against the exe, the .inc current, no byte shared with another set
```

## Net layer (task t8-net, built)

NetService finds a player by key, and init's GameInitData accessor 0x67c6c8 already answers for teams 4..7 in mode 8. So
the net part is three more one-byte rows of the bounds set; `Part::Net` is set with `Part::Bounds`.

| Site | Change | Effect in mode 8 |
|---|---|---|
| CurrentPlayer 0x706432 (0x70651e, 0x706523) | 4 -> 8 slots | The owner of any team is found by key. Teams 4..7 already resolved through their owner's slot 0..3; now the owner needs none. |
| TimeSync / turn start 0x709827, turn end 0x707bc5, validation 0x709a3e, throttle 0x7082ca, 0x708fdc | none | They call CurrentPlayer only. |
| SurrenderPlayer 0x708a97 (0x708fb6) | 4 -> 8 slots | A leaving player's team 4..7 on turn is surrendered and its turn ended (0x708c63..), as 0..3. Its name for the "left" comment comes from 0x67c67f. An unused slot's key is empty and matches nobody. |
| SurrenderPlayerInTurn 0x7088ef | none | Uses the current team only. |
| 0x706954 (`WXNET.Team%d.Ready`, `WXNET.Lobby.Player%d.*`) | none | Lobby slots, one per player: at most 4. |
| 0x708025 (`WXNET.Player%dTalking`) | none | Voice icons, one per player. Players are always teams 0..3 (AI teams come after them). |

LocalNet, 2 people + 4 AI teams (two per machine, 4 alliances): 24 full turns, `pt desync` PASS (36200 ticks, 0 diverged), every
turn of teams 4 and 5 played by its owner's machine (lease L-20261208-025622-4750).

**Seat takeover** (task t8-takeover): the owner key of a team 4..7 is in two places, Team.Data +0x18 and Melange's slot
(`t8::start`), where teams 0..3 have GameInitData's `Ti_Player`. `Rewrite` in `teams/takeover/takeover.cpp` changes both.
LocalNet, 3 people + 3 AI teams, one player leaving with teams 0, 4 and 5: in another's turn (lease L-20261208-153518-a32f) and
in its team 5's turn (L-20261208-163045-e71f). The host's machine played all three teams on for 21 turns of the match; `pt desync` PASS.
Not run: a surrender (no takeover) in a turn of team 4..7.

## WormManager layer (task t8-wormmgr, built)

Generator `tools/teams8/gen_wormmgr.py` -> `src/teams/t8/wormmgr_patches.inc`, the third set of the t8 Patcher (verified,
written for mode 8 and put back for mode 4 with the other two); `src/teams/t8/wormmgr*.{h,cpp}`. `Part::WormManager` is
set with `Part::Storage`.

| Vectors (12 bytes each) | #1077 and mode 4 | mode 8 |
|---|---|---|
| team | [4] at +0x6c..+0x9b | [8] at +0x6c..+0xcb |
| alliance | [4] at +0x9c..+0xcb | [4] at **+0x24..+0x53** |

- **The object does not grow** [V]. +0x24..+0x63 was m_pLogicalWorm[16], which the w32 engine set moved to +0x1f0 in every
  mode. The generator checks that w32 moves every indexed or `lea` access to it. What is left is the zeroing in Initialise
  (0x5b51db..0x5b5208), which runs before any worm is listed and leaves an empty vector empty. So 0x5b4a69 stays the w32
  set's alone, w32's tables and fnv do not change, and the disp8 sites need no cave.
- **The price: 8 teams need the w32 layer.** With `[Teams] Worms32=0` the whole 8-team layer is not installed
  (`Ready()` false, `teams8_unavailable`).
- **Turn order 0x5b52b0**: `uTeamPending` is Melange's `g_pending` u8[8], through 6 caves (two writes of 0x01010101, four
  uses); loops 0x5b54d1, 0x5b55da and the check 0x5b54fb are 8. The function runs on the main thread and does not
  call itself, so a static is safe.
- **A live object follows the code.** The object is built in the load frame, before the match VM, and a switch can come
  while it lives (`rules.test` at the match VM; the VM close). After the bytes are switched, `wormmgr::Move` moves each live
  object's vectors (found in the class's own instance list, head 0x95fe58). Going to 4 it frees team vectors 4..7.
- The EH unwind funclets of the ctor and dtor (0x7d6ef8, 0x7d6f15) are in the set.
- **Run** [V, L-20261207-144421-e826]: a 4-team match in mode 8 played 14 turns in #1077's order (its first 6 turns are those
  of the mode 4 match after it), team 0 unspawned left both its vectors and was skipped. One switch each way moved a live
  object (4 -> 8 at the demo's match VM, 8 -> 4 at the VM close after `GameLogic.QuitGame`); the next match was clean. Teams
  4..7 with worms are t8-init's test: after the VM close their vectors are gone while the alliance vectors still list
  them, so nothing may start a turn then.
- `teams.t8 dump` also logs `[t8] wormmgr [{addr, teams: [[worms]..], alliances: [[teams]..]}]`.

```sh
python tools/teams8/gen_wormmgr.py           # writes src/teams/t8/wormmgr_patches.inc
python tools/teams8/gen_wormmgr.py --check   # every row, the .inc current, no byte shared, the new place free
```

## Containers layer (task t8-containers, built)

Generator `tools/teams8/gen_containers.py` -> `src/teams/t8/containers_patches.inc`; tables and the custom weapon rule in
`src/teams/t8/t8_containers.cpp`; the fourth set of the t8 Patcher, so it is verified, written (mode 8) and put
back (mode 4) with the other three, all or nothing. `Part::Containers` is set with `Part::Storage`.

| Site | #1077 | Mode 8 |
|---|---|---|
| 0x54ff40 (bubble, 0x54ffd9) | if-chain over the 4 names, else team 3's | `names[team]` |
| 0x55a3f0 (girder, 0x55a450) | switch over the 4 names; default: a null handle | bound 7, `names[team]` |
| 0x6026a0, 0x602ea0 (weapon panel, 0x6027db, 0x602f62) | handle from the panel's member [4] at +0x28 | `delays[team]` (two caves) |
| 0x5c83e0 (crate text, 0x5c8581), 0x600db0 (panel text, 0x600f08) | switch over GameInitData's 4 custom weapons; default: null pointer read | call `CustomWeapon(GameInitData, team)`; 0 leaves by the function's own "no worm" path |
| 0x493e8b, 0x4f4e4f, 0x4f5f05, 0x50d6df, 0x50d97c | `Inventory%d.WeaponDelays` | unchanged (the 24-byte buffer holds one digit); checked |

- `names` keeps the game's own literals for teams 0..3. `delays` is resolved afresh at every switch to mode 8, through the
  same DRM call (vtable +0x74) the panel uses at 0x601070, and released in the Rm release. 0x601070 is untouched: its four
  members are just not read in mode 8.
- **Custom weapon of teams 4..7** (`t8::CustomWeaponBlock`, `t8.h`): GameInitData has four, so team t uses that of team
  t - 4, or of the next lower team that has one. It is a placeholder rule: **t8-init must use the same function at
  0x597fd9 and 0x4f7bff**, so the weapon's name and the weapon that fires agree.
- `teams.t8` reports `delayHandles` (8 in mode 8); `teams.t8 dump` adds the handles, the panel's own four (`panelSame`: equal
  to ours for teams 0..3), each team's girder and bubble delay, and the custom weapon per team.
- **Run** [V]: a 4-team match in mode 8 (W, L-20261207-151847-6c00): items picked from the real weapon panel on 4 turns, a bubble
  that put its delay in team 0's container, the factory weapon through `CustomWeapon`; a girder that put its delay in
  team 2's (C, L-20261207-145536-f975, before the WormManager merge). Mode 8 -> 4 and a 4-team match: #1077's bytes
  (L-20261207-152347-951f). Not run: teams 4..7 at any site (t8-init's test), and the crate text 0x5c8581.

```sh
python tools/teams8/gen_containers.py           # writes src/teams/t8/containers_patches.inc
python tools/teams8/gen_containers.py --check   # every range against the exe, the .inc current, no byte shared with another set
python tools/teams8/gen_containers.py --show    # disassembles the new code
```

## Init layer (task t8-init, built)

Teams 5..8 in a match. Generator `tools/teams8/gen_init.py` -> `src/teams/t8/init_patches.inc` (48 puts, 10 relocations, 6 caves,
67 checked ranges; the fifth set of the t8 Patcher), `src/teams/t8/t8_init.cpp` (the side channel), `src/teams/roster.cpp` (compose
up to 8 teams), `src/teams/core.cpp` `WrapChunk` (the match VM's Lua), `src/teams/apply.cpp`. `Part::Init` is set with
`Part::Storage` once the blank containers exist.

- **NumberOfTeams** stays at most 4: `GM.GameInitData` holds teams 1..4, with their worms; teams 5..8 are in Melange only.
  Their name, player key, alliance, handicap (0) and worms go to the engine through the five per-slot accessors
  (0x67c67f, 0x67c6c8, 0x67c74f, 0x67c798, 0x67c836); the three setters ignore a team past the fourth.
- **Set-up.** In mode 8 `melangeInitialise` always wraps `lib_SetupMultiplayerWormsAndTeams`: after the game's own four calls it
  calls `lib_SetupMultiplayerTeam` for each further team with the 20 arguments its block would have had. No fourth team, no fifth.
  Before that every `Team.Data04..07`, `Inventory.Team04..07` (and in round 1 `TeamPersist.Data04..07`) is copied from
  the blanks; a team that does not play has `Active` false, `Surrendered` true, `AlliedGroup` 0. The name helpers
  (`lib_GetTeamContainerName` and its kind) know 8 teams; the weapon delays of team t are also set for t + 4. Without the
  wrap (no Init hook) the match keeps the 4-team tables and says so in an ERROR.
- **Alliances** are at most 4. An AI team with no free one is left out with an ERROR.
- **Custom weapon**: 0x597fd9 and 0x4f7bff call `t8::CustomWeaponBlock`, as the two text sites do.
- **Arrays.** A worm of team 5 reaches these in every match, so they are in this set: 0x4f66c0 (a stack u8[4]: its own return
  address), the sentry flags (u8[4] at 0x95dfa8 -> u8[8]; 0x95dfa4 is by alliance and stays), and the guards of EnergyBarEntity,
  HealthPreview, WormHealthName and the scanner. Every `arrays` row of t8sites.tsv is covered; the game's bars stay those of
  teams 1..4 (t8-hud).
- **Worm stats** (missed by the sweep: the index is an addend). WormStatsSource sends a stat of type 0x11, 0x15 (damage, 0x613230)
  or 0x19 (kill, 0x613340) plus the **victim's** team. 0x19 + 4 is no type: an ASSERT ("Unknown Raw Stat Type!") and a crash on
  the first kill of a team-5 worm [V]; 0x11 + 4 and 0x15 + 4 count on another team. In mode 8 they are sent for teams 1..4 only.
- **Refused modes.** `teams::LevelRefusal(Level_Type, teams)`: Destruction (1), Statue Defend (2), Survivor (3) and Fort (11) with more
  than 4 teams. Online the owner's start is held with that text in the banner; `wum.rules.teamPlan` has it in `refused`;
  a match that starts anyway plays without the roster's AI teams, with an ERROR.
- **Back to mode 4** waits for the scene to go (no live WormManager, 30 frames after the match VM closed). At the VM's close it
  crashed [V]: the worm labels draw once more (0x5eb68f), and the 4-team accessor gives them another object for team 5.

```sh
python tools/teams8/gen_init.py           # writes src/teams/t8/init_patches.inc
python tools/teams8/gen_init.py --check   # every range against the exe, the .inc current, no byte shared with another set
python tools/teams8/gen_init.py --show    # disassembles the new code
```

## Arrays and the probe (task t8-arrays, built)

`Part::Arrays` is set. Most `arrays` rows were in the init set already; this task added, in that set:

- **RankedMatchStatService** 0x633b20 adds points to `points[4]` (+0x8c) by the worm's team, outside the no-stats hooks: caves at
  0x6343c5, 0x6343d8 and 0x63453f add nothing for teams 5..8.
- **RoundStatsSummary** 0x618aed left an award's text colour unset for teams 5..8: it now takes the alliance's (Team.Data).
- Read and left alone: 0x631fe0, 0x632190, 0x632390, 0x633400, 0x634f1f and 0x63505d are bounded by
  `GameInitData.NumberOfTeams`, at most 4.

**The probe** (`src/teams/t8/t8_probe.cpp`) is only in a private build (`MELANGE_PRIVATE_BUILD`) with `[T8Probe] Enabled=1`, and only
armed in mode 8.

| Kind | What | A hit is |
|---|---|---|
| guard | 7 tables that end at a `PAGE_NOACCESS` page: `Team.Data`, `TeamPersist.Data`, `Inventory.Team`, uTeamPending, the sentry flags, the WeaponDelays handles and names | an access past the end |
| watch | DR0-2 on the old tables 0x95b528, 0x95b538, 0x95b588 (one slot at a time, the next every 600 frames), DR3 on 0x95dfa8 | an access from the game's code |
| index | an `int3` at 75 instructions (`gen_probe.py`) that index arrays which cannot have a guard page (stack, member, static) | a register at or past the bound |

`teams.t8probe` logs the counts, `teams.t8probe selftest` first causes one hit of each kind. Asserts need no hook: grep `ASSERT`
in Melange.log. Not built: the guard page behind WormManager and the stack cookies (the index breaks check their indexes instead).

**Runs** [V], offline, private build, the game's own AI on the roster teams: 4x2 (4 teams, `teams.max` 8, all AI) 26 turns; 8x4 (2 idle
humans + 6 AI, every team had turns) 26 turns. Self-test passed, 0 hits of each kind, no ASSERT, no crash, #1077's bytes back after
each.

**Every site with its test**: `tools/teams8/out/t8tests.txt` (`t8tests.py <Melange.log>`). Of the 75 breaks 28 ran. The other 47
have **not** run, so for them "no hit" says nothing: mainly the sentry gun, the results side, and branches of the HUD
functions. The three 0x633b20 caves and the award colour have not run in the game either (t8-offline-gt).

## State layer (task t8-state, built)

What Melange itself reads of teams 5..8. `t8::TeamTable(&entries)` is the Team.Data handle table in use: 0x95b528 with 4
entries, or in mode 8 Melange's with 8. `Part::State` is set with `Part::Storage`.

- **Snapshot** (`melange/gamestate.h`): the first bytes are Melange 0.20's, byte for byte: `teams[4]` and `teamCount` (slots
  0..3 only), worms. After them `version` (21), `moreTeams[4]` and `moreTeamCount` (slots 4..7), and the fields 0.21 adds to
  a team (`teamMore[i]`) and a worm (`wormMore[i]`). List teams with `TeamTotal()` and `TeamAt(i)`. `tests/gamestate_v020_reader.cpp`
  is a reader built against release 0.20.0's header (`tests/sdk_v020`); `gamestate_selftest` runs it on today's bytes.
  `match.currentTeam` is 4..7 in a turn of those teams.
- `state.get`, the `state` channel, `wum.game.teams()`, `wum.game.turn()`, the test tools and the owner checks of the world reads
  list all of them.
- **Wormsign**: in a match with more than 4 teams the hash's teams component covers them all, and the hash version is 2
  (`kEngineHashVersion8`), decided at the session's start. With 4 or fewer, also in mode 8, it is 0.20's loop and version 1.
  A detail record holds 8 teams. The recording lists the core feature `teams-8`: 0.20 refuses it, and so does a machine
  without the 8-team tables. The setup fingerprint lists teams 5..8 with their names and worms.

## HUD and results (task t8-hud, built)

The vanilla HUD stays bounded to teams 1..4 (EnergyBarManager, HealthPreview, WormHealthName; the guards of the arrays part leave a
worm of team 5..8 out of their sums). Module `T8Hud` (src/teams/t8/t8_hud.cpp, game-free logic in t8_hud_logic.h, selftest in
tests/t8_selftest.cpp) draws the rest with `melange::draw` and reads `gamestate::Read`; it writes nothing into the game.

- **Bars (Stage::Hud).** Only in a mode-8 match with more than 4 teams. One row per team 5..8 under the vanilla bars (top right,
  scaled with the window height): the team's name, the worms alive (the counter), and a bar of the team's health against the most
  it had this match, in the alliance's colour (alliances stay at 4, so the colours are the vanilla four). A team whose worms are
  all dead shows an empty bar and a grey name. A match with 4 or fewer teams draws nothing.
- **Results overlay (Stage::Screen).** The game's results screen lists teams 1..4 (its stat guards skip 5..8). When an 8-team
  match's VM closes, `T8Hud` draws "All teams" from the last in-match numbers: every team ordered winners first (an alliance
  with a worm alive), then health, worms alive, slot. It closes on Return, Escape or Space (after 1.5 s) or when a match loads.
  [I] The game has no "results screen" flag Melange can read (`wum.game.scene` says "menu" there), so the end of the match VM
  is the trigger and a key press the dismissal.
- Sets `Part::Hud` ready when both draw callbacks were accepted.

## Offline game test (task t8-offline-gt, run)

`tools/playtest/scenarios/t8-offline.mjs <guard|counts|space|ctl|base> --build <dist>` (O9). Stock CPU teams through
`[CpuTest] StockRoster` plus two idle human teams (`teams.max 8` counts the humans, so 8 stock teams alone are refused: "8 AI
team(s) and 1 human team(s) are more than teams.max"), 30 s turns, 400 health, alliances 0 1 0 1 2 2 3 3 for 8 teams.
Turn teams are read from the game's own `[testtools] turn N started (team T)` line (a Lua sample taken late was wrong once).

- 8x4 (32 slots), 8x2, 5x3, 6x3, 7x3: 26 turns each, 0 ASSERT from the team layers, turn order per alliance (alliances in a
  fixed cycle, no alliance twice in a row, the teams of an alliance alternating, dead teams skipped). Probe on (8x4, 8x2):
  guard 0 / watch 0 / index 0, 27 of 75 index sites reached. Bars: the vanilla four plus Melange's (`[t8hud] drawing the bars`,
  logged once per process; shots show 4 + 4 and 4 + 3).
- Address space: the Melange `address space:` line is logged once, about 5 s after start (before any match), so the match
  numbers come from `vmq.exe` (VirtualQueryEx on the game pid, `w32-local.mjs`). With Kindjal 1.5.0, Sandtide 1.1.1, Foldspace
  1.1.0 (the Store copies) and the Mentat data mod: 0.20 4x8 largest free block 138 MB after the load and at turn 26; 0.21
  8x4 the same 138 MB at both points (free 598 / 603 MB against 642 / 645 MB). 4x8 on the 0.21 build: 138 MB.
- The mods' payload/particle `ASSERT((HRESULT)(hRes)) >= 0` (PayloadGraphicEntity 897, ParticleEmitterEffectEntity 1187) show
  with those mods at 4 teams too (control `ctl`), and not at all without them (`guard`, `counts`). "Store Shots Fired - Worm
  Index" is logged at 8x4, 8x2 and 4x8 alike.

## 8. What is still open

- (Done in t8-arrays: 0x5f4ba0 and 0x56b2d0 select by alliance; 0x6183c0's 4 are award rows, not teams.)
- t8flow follows one level into callees and does not follow values through heap objects other than the members it
  reports (MEMBER lines). A team index stored in an object and used as an index two calls later is caught only by the
  probe (assert log and guard pages), not by the sweep.
- (Done in t8-storage, see "Storage layer": the static thunks stay on the old tables and are checked, not patched.)
- Section 4.3's layout change and section 5's surrender behaviour are inferences until run.

## 9. Task split and estimate (item 8)

| Task | Size | Change from tasks.json |
|---|---|---|
| t8-storage | M | as planned, **without** the containers |
| **t8-containers** | M | **new**: `Inventory4..7.WeaponDelays` clones, the 3 switches, the if-chain, WeaponPanel (section 4.2). Split out because it is a different technique from the table relocation. Depends on t8-storage. |
| t8-bounds | S | as planned; smaller than expected (21 B rows, generated from the site list) |
| **t8-wormmgr** | L | **new**: the vector arrays and the turn-order stack array (section 4.3), with the w32 engine generator change. Split out of t8-arrays because it is the riskiest single change and must be hash-tested alone. Depends on t8-storage. |
| t8-arrays | M | 0x4f66c0, sentry, HUD / scanner / stats guards |
| t8-init | L | as planned, plus the 8 GameInitData accessors, 0x597fd9, 0x4f7bff and the roster rule of section 5 |
| t8-state | M | as planned |
| t8-net | L | as planned; the surrender hook 0x708a97 is the known engine site |
| t8-hud | L | as planned |
| t8-offline-gt | L | as planned, plus the probe runs of section 7 |
| t8-takeover | L | as planned |

Engine work: **11 tasks** (9 planned + 2). Whole feature, with the plugin and Landsraad work that sweep-teams8 counted:
**27-33 tasks**, inside the 25-35 it estimated for this option. Risk is concentrated in t8-wormmgr and t8-net.
