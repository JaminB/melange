# Rules: the rules document and the registry

Melange 0.18 lets the host of a match change its rules: the game style's fields, each weapon's ammo, delay and crate
weight, and the match settings the mods declare. The rules travel as one JSON document, `melange-rules-1`. Every machine
resolves it the same way, and the resolved bytes are hashed, so peers can prove they play the same match.

This page covers the document, its validation, the canonical form and hash, the registry of modes, and the draft
folder. The fields and weapons the document may set are in [rules-fields.md](rules-fields.md). How a mod declares
modes and match settings is in [spice.md](spice.md#modes-and-matchsettings-game-modes-and-match-settings).

## The authoring form

What a UI, a preset or a tool writes. Everything except `format` and `mode` is optional.

```json
{
  "format": "melange-rules-1",
  "name": "Friday Sandworms",
  "mode": "sandtide/sandworms",
  "scheme": { "TurnTime": 30000, "WormHealth": 150 },
  "weapons": {
    "*":               { "delay": 1 },
    "Bazooka":         { "ammo": 2, "delay": 1 },
    "Sheep":           { "ammo": 0 },
    "HolyHandGrenade": { "ammo": 1, "delay": 3, "crate": 5 },
    "HealthMystery":   { "crate": 40 }
  },
  "teams": { "worms": [8, 6, 0, 4], "spawns": "safe" },
  "mods": { "sandtide": { "teamClockMs": 120000 } },
  "note": "free text"
}
```

| Key | Meaning |
|---|---|
| `format` | Always `"melange-rules-1"`. |
| `name` | Display only, at most 80 characters. Not part of the resolved form or the hash. |
| `mode` | A mode id from the registry (below): `vanilla/<style>`, `scheme/<style>` or `<mod>/<mode>`. The mode gives the base: its style's values, its locks and its match settings' defaults. |
| `scheme` | Game style fields to change, by their `SchemeData` names ([rules-fields.md](rules-fields.md)). Bools are `true`/`false`; `AssistedShotLevel` is its string. |
| `weapons` | Weapon entries to change, by their `SchemeData` names: `ammo` (-1 infinite, 0 absent, up to 99), `delay` (own-team turns greyed, 0-20) and `crate` (weight, 0-100). `"*"` applies first, then the named entries; `"*"` sets only `crate` on the 15 mystery entries, which take only `crate`. A weapon clone (`kWeaponAcidSpitter`) is refused: it shares its base's values ("Acid Spitter shares Bazooka's settings: edit Bazooka"). |
| `teams` | Worms per team, the safe-spawn solver (Teams, below) and, from Melange 0.21, the AI roster (AI teams, below). |
| `mods` | `<mod id>: {<setting>: <value>}`: match settings only. Player settings never enter a rules document. |
| `note` | Free text, at most 280 characters. Not resolved. |
| `x-*` | Any key starting `x-` (tooling metadata) is kept in the authoring form and ignored. |

Any other top-level key is an error.

## Teams

```json
"teams": { "worms": 8, "spawns": "safe", "slots": 32 }
```

- `worms` is a whole number 1 to 8 (every team) or an array of 1 to 4 whole numbers, each 0 to 8. In an array, entry `i`
  is team `i + 1`; **0 keeps the lobby's own count** for that team, and a short array is padded with 0.
- `spawns` is `"safe"` (the default whenever `teams` is present) or `"engine"` (the game's own spawn placement).
- `slots` (Melange 0.20) is 16 (the default) or 32: the worm slots of the match, so four teams of 8 can play. Any other value
  is `enum` at `teams.slots`. `slots: 16` resolves to absent, so a document with it hashes exactly as in 0.19; only
  `slots: 32` is kept, and the canonical member is then `{"slots":32,"spawns":..,"worms":[..]}`.
- Any other key is `unknown_field` at `teams.<key>` (the known ones are `worms`, `spawns`, `slots` and, from Melange 0.21, `ai`, `max`, `sides`, `takeover`: see [AI teams](#ai-teams)); a bad number is `range` (`min`, `max` given) at `teams.worms` or
  `teams.worms[i]`; a bad `spawns` is `enum`.
- **At most 16 worms play in a match, or 32 with `slots: 32`** (the engine's worm slots; every count is 1..8 and there are
  4 teams, or up to 8 with `max: 8`). `teams::Plan` holds every count to 1..8 and, while the total of the teams that start is over the cap (16, or 32 with `slots: 32`), takes one worm from the largest team (ties go to the
  highest team number), never below 1: 8/8/8 plays as 6/5/5 and 8/8/8/8 as 4/4/4/4 (with `slots: 32`: 8/8/8 stays 8/8/8 and 8/8/8/8 stays 8/8/8/8). 8/8 and 8/3/3/2 are not changed. The
  count is made from the teams that actually start, so four teams of 8 with three starting is 6/5/5. The resolved
  document keeps what was asked; the cap is applied when the match starts, and `wum.rules.teamPlan` shows it beforehand.
- **Team index is start order**: T1..T4 of the match's start data. Offline that is the set-up order. Online the game
  deals the order when the match starts, and it is not the order of the names a lobby shows (the Net log's start data
  names the players by string keys such as `ST:dbba1`): in LocalNet game tests (gt-lw-net-pair, 2026-12-01) the host
  HostA played team 1 in five of eight matches against JoinB, and JoinB in the other three. A lobby cannot tell which
  player will be team 1, so a lobby UI should label its rows "Team 1".."Team 4" and name nobody.
- **The 32-worm gate.** A machine acks a document with `slots: 32` only when it can hold 32 worms (Melange 0.20 with its
  32-slot storage ready). Otherwise it acks `err:w32_unavailable` ("this machine can't hold 32 worms") and the host's
  start is held, exactly as it is for a Melange 0.19 or vanilla player, who reject or never ack the key (`unknown_field`).
  The applied report (`mlg.rules.applied`) keeps its 4-field form; its teams fnv also folds the slots byte and the patch-set
  fnv, but only for `slots: 32`, so a 16-slot match reports the same bytes as 0.19. Recordings of a 32-slot match list the
  core feature `worms-32` in their HEAD fixes. What the 32-worm layer patches in the engine, how it switches per match
  and the in-game evidence: [w32-re.md](w32-re.md).
- **Turning the 32-worm layer off.** `[Teams] Worms32=0` in `Melange.ini` (default 1) installs none of the engine
  patches ([w32-re.md "Engine layer"](w32-re.md#engine-layer-w32-engine-what-melange-020-patches-and-how)): the machine then plays exactly as 0.19 does and acks a `slots: 32` document
  `err:w32_unavailable`. The automation verb `teams.w32` logs the layer's state (`[w32] status {...}`).
- A member that changes nothing (`spawns: "engine"` with no `worms`, or with every entry 0, and no `slots: 32`) resolves to **absent**: the
  resolved document, its hash and the lobby agreement are those of a document without `teams`. A document without
  `teams` is byte-for-byte what 0.18 resolved.

The resolved form of the member is `{"spawns": "safe"|"engine", "worms": [a, b, c, d]}`; `worms` is left out when no
entry is set. The members Melange 0.21 adds are under [AI teams](#ai-teams).

**Applying the teams** (Melange 0.19, `src/teams/`; the method is in docs/teams-re.md). At every match VM creation,
right after the scheme apply (on every machine, and in a Wormsign replay of a recording with rules):

- The counts are planned from the start data's `NumberOfTeams` and the lobby's own counts (`teams::Plan`) and written to
  `GM.GameInitData`'s `NumOfWorms`. `FirstWorm` is left as the frontend set it, unless it is past the planned count.
- For a count over 6, with safe spawns, or with `slots: 32` (Melange 0.20, whatever the counts), the engine's Init is
  made to call `melangeInitialise` (defined at the VM's
  creation, before the libraries load, so the strict loader's check holds) instead of `Initialise`. It wraps
  `lib_SetupMultiplayerTeam`, which creates worms 7 and 8 after the original made 1..6 (names: W1 or W2 + " II", or
  "Worm 7"/"Worm 8", at most 31 bytes; Energy of the team's 6th worm), and `lib_SetupMinesAndOildrums` (the spawn
  solver's first pass runs just before it), calls the level's `Initialise` and unwraps. The Erg deferred chunk still
  composes (it wraps the outer set-up). Modes that set worms up without `lib_SetupMultiplayerTeam` keep 6 or fewer.
- **Modes covered.** With a count over 6 the wrap also clamps Wormpot's `SetSpecialistTeam` to 6 worms (its role table
  breaks at 7 and 8; the extra worms get no extra role). With `slots: 32` (Melange 0.20) it installs the 32-slot Lua:
  worm and inventory container names for 0..31 and `lib_GetWormName`, Survivor (one active worm per team past slot 15),
  and MultiplayerDestruction / StatueDefend (a dead team's worms in 16..31 are unspawned too). Deathmatch-style modes
  (stdvs) need nothing else. Other missions that count `0..15` themselves are not covered. See
  [teams-re.md](teams-re.md#32-slot-lua-melange-020-w32-lua).
- When the wrap cannot be put in place (the Init hook was off when the VM was created, for example a `rules.test demo`
  document frozen at that VM, or SimBridge is off), every count is held to 6 and the log says so.
- The counts go back at **every match VM close** (the next round's VM writes them again), at a match VM without teams
  and when the frozen document is dropped with no match VM up. Back at the frontend no count is ever over 6 (the team
  table asserts on more). There is one backup of the frontend's counts: a count that no longer holds our last write is
  the frontend's own, so a missed restore can never "restore" an 8.

```
[teams] 2 teams: requested 8/8 -> 8/8 (were 4/4); set-up wrap on (worms 7-8); safe spawns armed
[teams] melangeInitialise: the level's Initialise returned ok (no pcall in this VM); mines hook ran; 2 team(s) given worms 7-8
[teams] applied: teams fnv 3c2d...e1 (2 teams, 8/8 worms, solver digest 0000000000000000)
[teams] restored (the match VM closed): worms per team 4/4/0/0 (2 entries put back)
```

The session log has `teams.applied` (requested, final, clamped, wrap), `teams.published` and `teams.restored`.
`teams.status` (automation builds) logs the state. A recording of a match with teams lists `teams-1` in its header's
`fixes`, so a Melange before 0.19 refuses to replay it.

**Safe spawns** (`spawns: "safe"`, Melange 0.19, `src/spawns/`). A deterministic solver checks where the engine put
every worm and moves only the ones whose place is invalid, the same way on every machine and in replays:

- **Pass 1** runs inside the `lib_SetupMinesAndOildrums` wrap (the worms are placed, the mines and drums are not yet),
  or at Init's end when the mode never calls that function (the log says so). **Pass 1b** runs at Init's end and
  re-checks the distance to the mines, drums and sentries now placed. Then `mlg.rules.applied` is written with the
  solver's digest (the teams fnv). **Pass 2**, a watchdog on a core sim tick (not behind the sim-mod gate), runs until
  the first turn's turn clock starts or for 300 ticks. It moves a worm that drowns, stands in the water (feet under
  water + 7), rests more than 60 under its predicted landing or, 25 ticks in, still hangs exactly where it was written
  more than 5 over its landing (its body caught on a prop), at most twice per worm. Its moves go to Wormsign (the
  `melange.rules` contributor) and the logs.
- A place P is valid when (world units): G1 a sweep of the whole column from P + 20 finds ground g with a drop of at
  most 600 (the engine deals no fall damage at the match start; G2-G7 are judged at the landing, so a knot in the air
  over ground is kept); G2 30 units of headroom over g, and the feet not inside solid;
  G3 g at least 40 over the water; G4 ground under 6 of 8 bearings at radius 8, no two opposite ones missing; G5 at
  least 40 from every worm accepted before it; G6 at least 40 from a mine, drum or sentry; G7 10 inside the land's
  bounds. A valid worm is never moved (knot spawns included).
- An invalid worm takes the best candidate of the ladder: L1 the AI's walkable cells (not one more than 8 over the
  land under it: it stands on a prop or a mesh the land sweep cannot see; inside the team's
  `RAND SPAWN VOLUME` when the level has one), L2 the level's `WORMn` knots, L3 rings of 20/40/60 around them, L1b
  the cells outside the box, L4 a column scan of the land (stepping under roofs and bridges), L5 the same with the
  spacing relaxed to 30, then 20, then a 5-of-8 ledge (the engine's own place is kept when it passes the relaxed
  rule), L6 the engine's place, reported unsolved. Candidates rank by their distance from the worms already placed (an
  ally's distance counts double; distances saturate at 250), lower when solid hangs 32-120 over the place (the turn
  camera) or when fewer than 5 of 8 bearings at radius 24 have ground (a post top), ties by the solver's own xorshift32
  seeded from the logic seed and the rules hash; the engine's RNG is never used. Passes 1 and 1b place a worm in the
  spawn drop at g + 10 (it falls, as from the engine's own spawn) and one at rest at g + 1;
  the watchdog places at g + 1 (a worm written at rest does not fall).
- The work is at most 8000 land sweeps per match (8000 per 16 slots: 16000 with `slots: 32`, Melange 0.20), counted
  and never timed. Each invalid worm gets a fair share of what is left (at least 200), and the column scan at most
  1500. The wall time is measured and logged. A 16-slot match is solved exactly as in 0.19 (same moves, digest and
  report); a 32-slot match walks slots 0-31 and the report has the same form. A map that cannot hold 32 worms at
  spacing 20 leaves the rest at L6 `unsolved`, reported: a map limit, as in 0.19.

```
[spawns] pass 1 (inside lib_SetupMinesAndOildrums; seed 1a2b3c4d): 16 worms, 14 kept, 2 moved, 0 unsolved; 6343 grid cells, 8 WORM knots; 412 sweeps, 3.1 ms
[spawns] pass 1: slot 11 moved (G3) from (-12.0, 31.5, 200.4) to (88.4, 140.2, 260.0) by L1
[spawns] report (passes 1 and 1b): 16 worms: 14 kept, 2 moved, 0 unsolved; 430 sweeps (412 in pass 1, 0 for L4), 3.4 ms; digest ...
```

The report is the session log's `spawns.report` record and the Oasis RPC `spawns.report`: every worm's slot, team,
position in team, place before and after, reason codes, ladder level, spacing, ledge and sweeps, then the totals, the
digests and the watchdog's state. `spawns.move` and `spawns.unsolved` records follow each write. With
`spawns: "engine"` the solver does nothing.

## AI teams

Melange 0.21 adds the roster: computer-played teams, alliances (sides), up to 8 teams, and seat takeover. The roster is
four more members of `teams`. Core is brain-agnostic: an AI team is played by a **brain mod** (Mentat by default), a
content mod that declares an `aiCatalog` in its spice.json ([spice.md](spice.md#aicatalog-ai-levels-and-personas-melange-021)).

```json
"teams": {
  "worms": [8, 8, 0, 0],
  "spawns": "safe",
  "slots": 32,
  "max": 8,
  "sides": [["ST:dbba0"], ["ST:dbba1"]],
  "ai": [
    {"name": "House Varkesh", "owner": "ST:dbba0", "level": 3, "persona": "fremen", "seed": 917253, "worms": 4, "side": 1},
    {"name": "House Morvane", "owner": "ST:dbba1", "level": 6, "persona": "reaver", "seed": 55120, "worms": 4, "side": 2}
  ],
  "takeover": {"on": true, "level": 3, "afkTurns": 2}
}
```

| Key | Meaning |
|---|---|
| `max` | The teams a match may have: 4 (the default, resolves to absent) or 8. Any other value is `enum`. 8 needs the 8-team layer on every machine. |
| `sides` | Up to 4 sides (alliances, the game's 4 colours), each a list of 1 to 4 human players: online their player keys (`"ST:dbba0"`, the net start data's `Ti_Player`: `ST:` and the low 32 bits of the Steam id in lower-case hex), offline the frontend's team numbers 1-4. Keys and numbers are never mixed. A human on no side plays on a side of its own. A side's keys are sorted in the canonical form; the sides keep their order (side 1 is the first list). |
| `ai` | The AI teams, in roster order: they start **after** the humans (online the humans in the game's sorted-key order, offline the frontend's order). At most 8 entries. |
| `ai[i].name` | The team name, 1-31 bytes, required. Invented names only (the brain's name pools); never a Dune character's or house's name. |
| `ai[i].level` | 1-6, required: 1-5 mirror the stock CPU1..CPU5, 6 is God. It must also be a level the brain's catalogue lists (`enum`). |
| `ai[i].persona` | A persona id of the brain's `aiCatalog`, required (`enum` lists them). The persona picks the play style, the name pools, the speech bank and the cosmetics preset. |
| `ai[i].seed` | 0 to 2^24-1, required: the team's seed (the host picks it, so the document stays concrete). |
| `ai[i].worms` | 1-8, required: the team's worms before the cap (see "The count rule"). |
| `ai[i].side` | 1-4, optional: the side it plays on. Absent: a side of its own. |
| `ai[i].owner` | Optional: the player key of the lobby member whose machine plays the team. Online every AI team needs one, and it must be a member (`err:ai_owner`, below). Offline, absent means this machine. A value that is not a player key is `ai_owner`. |
| `ai[i].brain` | Optional mod id, default `"mentat"` (which resolves to absent). |
| `ai[i].seat` | Optional, `true`: the entry adds no team, it plays its owner's **own** team (`false` resolves to absent). The team keeps its name, worms, looks and alliance, so `name` and `worms` are not used and `side` is refused (`seat_side`). It does not count towards `max` or the sides. The lobby uses it for players on their phone (docs/phone-protocol.md section 11). Online a machine refuses a seat for its own player unless they play from the phone (`err:seat_refused`, below): nobody's team is taken from them. |
| `takeover` | `{"on", "level", "afkTurns"}`: an AI plays a disconnected or AFK human's seat. `on` (default false), `level` 1-6 (default 3: a taken seat plays at CPU3), `afkTurns` 1-10 (default 2 idle own turns). Off resolves to absent; on is written with every default filled in. Takeover is played by the default brain, so it needs it exactly as `ai` does. |

**Every new member is absent when unused**, so a document without a roster resolves, hashes and is acked exactly as in
Melange 0.20: `ai: []`, `sides: []`, `max: 4` and `takeover` with `on` false (or `{}`) all resolve to absent, and a
member that is otherwise a no-op (`spawns: "engine"`, no worms, no `slots: 32`, no roster) is still absent. The
selftest holds the 0.20 hashes of a set of 0.20 documents and checks them with and without a brain mod installed
(`tests/rules_doc_v020.inc`).

**Canonical form.** `teams` members in byte order: `ai`, `max`, `sides`, `slots`, `spawns`, `takeover`, `worms`. Each AI
entry has `brain` (only when not `"mentat"`), `level`, `name`, `owner` (when given), `persona`, `seat` (only when true), `seed`,
`side` (when given) and `worms`. A document with `ai` or `takeover` lists its brain mod in `deps` at this machine's version.

```json
"teams":{"ai":[{"level":3,"name":"House Varkesh","owner":"ST:dbba0","persona":"fremen","seed":917253,"side":1,"worms":4},
 {"level":6,"name":"House Morvane","owner":"ST:dbba1","persona":"reaver","seed":55120,"side":2,"worms":4}],"max":8,
 "sides":[["ST:dbba0"],["ST:dbba1"]],"slots":32,"spawns":"safe","takeover":{"afkTurns":2,"level":3,"on":true},"worms":[8,8,0,0]}
```

**Validation codes** (paths under `teams`):

| Code | When |
|---|---|
| `range` | `ai[i].level` outside 1-6, `seed` outside 0..2^24-1, `worms` outside 1-8, `side` outside 1-4, a `name` of 0 or more than 31 bytes, a side with 0 or more than 4 players, a team number outside 1-4, `takeover.level` outside 1-6, `takeover.afkTurns` outside 1-10 |
| `enum` | `max` not 4 or 8; a `persona` or `level` the brain's catalogue does not list (`allowed` given) |
| `type` | A missing required AI field, a wrong JSON type, a malformed player key in `sides`, keys and numbers mixed in `sides` |
| `unknown_field` | An unknown key in `teams`, an AI entry or `takeover` (a 0.20 machine reports `unknown_field` at `teams.ai` and the others) |
| `duplicate_key` | A player on two sides (or twice on one) |
| `too_many_teams` | More than 8 AI entries; the AI teams plus the humans (the players `sides` names, at least 1) more than `max` |
| `too_many_sides` | More than 4 sides in `sides`; more than 4 sides in use once there are more than 4 teams (each side listed, each AI `side`, one per AI team without a side, and one for the humans when `sides` is empty) |
| `ai_owner` | `ai[i].owner` is not a player key |
| `ai_unavailable` | `ai` or `takeover` and no enabled mod with an `aiCatalog` for the brain here; in the resolved form, the brain mod at another version than `deps` names |

**The ack gate.** A member checks the roster before it validates the document, and acks its own code when it cannot
play it. The owner's start is then held exactly as for a Melange 0.20 player, who acks the same document
`err:unknown_field`. In this order:

- `err:ai_unavailable` ("this machine can't run AI teams"): the document has `ai` or `takeover`, and this machine has no
  AI-team layer, or a brain mod the roster names is not enabled here at the version the document's `deps` gives.
  A **`takeover`-only document gates exactly like `ai`**: a member without the brain mod refuses it.
- `err:teams8_unavailable` ("this machine can't hold more than 4 teams"): `max: 8` and no 8-team layer here.
- `err:ai_owner`: an AI team has no `owner`, or its owner is not a lobby member.
- `too_many_teams` / `too_many_sides`: the lobby's players plus the AI teams are more than `max`, or more than 4 sides
  are in use (every player on no side counts as a side of its own) once there are more than 4 teams.
- `err:seat_refused`: a `seat` names this machine's own player, who did not join the lobby from the phone. Only the
  player can give their team to a phone; the owner cannot do it for them.

A document with `ai` or `sides` is checked again whenever a player joins or leaves the lobby, so an owner who arrives turns
`err:ai_owner` into `ok`.

The AI-team layer and the 8-team layer each set a capability flag when they are installed (`src/rules/roster_caps.h`);
until then a 0.21 machine acks `err:ai_unavailable` / `err:teams8_unavailable`. `wum.rules.registry().teams` shows them
as `aiReady` and `maxTeams` (4 or 8).

**The count rule** (the owner's 0.19 cut, unchanged, for every team, AI or human). `teams::Plan` covers up to 8 teams
in start order: the humans, then the AI teams in roster order. Each count is held to 1-8; while the total is over the
cap (16, or 32 with `slots: 32`) the largest count loses one, ties to the **highest team number**, never below 1. So in
a tie AI teams give up worms first: 2 humans x 8 + 3 AI x 6 at cap 32 is 34, played as 7/7/6/6/6; 4 humans x 8 + 4 AI x 8
at cap 32 is 4 each. For 4 or fewer teams the result is byte-for-byte 0.20's (the selftest compares it with a frozen copy
of the 0.20 function over every count 0-8 of every team, with and without lobby counts, at both caps).
`wum.rules.teamPlan(doc, nHumans[, lobbyCounts])` previews it with the document's AI teams appended.

**Applying the roster** (`src/teams/roster.cpp`, `src/teams/apply.cpp`). At every match VM creation, before the counts are
planned, on every machine and in a Wormsign replay, the AI teams are written into `GM.GameInitData` and put back when the
VM closes (a field the frontend changed since is left alone):

- **Slots.** The humans keep theirs; each AI team takes the next free one, in roster order. With `max` 8 up to 8 teams play:
  the start data holds teams 1-4 and the set-up wrap adds teams 5-8 ([teams8-re.md](teams8-re.md) "Init layer"). With `max` 4 an
  AI team past the fourth is logged as an ERROR and left out.
- **Levels for 4 teams.** Destruction, Statue Defend, Survivor and Fort levels have a layout or scores for 4 teams. With more the
  owner's start is held and the banner says why (`wum.rules.teamPlan`'s `refused` has the text); a match that starts
  anyway plays without the AI teams, logged as an ERROR.
- **The block** starts as a copy of the owner's own (`Ti_Player`, `Ti_IsLocal`, the special weapon and the custom-weapon
  reference, which the engine uses unchecked), so nothing of an unused block is left: those differ between machines. Then
  the name, the worm names (six of the persona's, drawn with the team's `seed`, no name twice while others are left), the
  persona's speech, flag, hat, glasses, moustache, gloves and grave, `Skill` 0, `Handicap` 0 and `FirstWorm` 0. The game
  treats it as a human team of the owner's; the owner's machine gets its turns.
- **Owner.** Online the team whose `Ti_Player` is the entry's `owner`; without one the AI team is left out (the same on
  every machine). Offline the first human-played team's player.
- **Alliances.** With `sides`, alliances are numbered in start order: a side's teams share one, a team on no side has its
  own. Without `sides` the frontend's alliances stay and each AI side (or sideless AI team) takes the lowest free one.
  There are four: an AI team with none left is an ERROR and left out.
  Then `AllyTeam<a>` must be a member of alliance `a` with worms (else its lowest such team, else -1), and `AllyToStart`
  an alliance that has one: a stale value gives one team every turn ([re/multipeer.md](re/multipeer.md)).
- **The applied report** keeps its 4-field form. With `ai`, `sides`, `max` or `takeover` the teams fnv also folds `R`, the
  team count and per team the player key, worms, alliance and level; every other document reports 0.20's bytes.
- **Recordings.** `SETP` has a `roster` object (`fnv`, the test modes, the teams) only for a match with a roster. A replay
  writes the roster again from the recorded rules, and its `fnv` must be the recorded one.

**No stats or save** (`src/teams/nostats.cpp`). A match whose applied document has `ai` or `max: 8` writes nothing of
the player's: no SaveGame.xom, saved stats, achievements (or their progress) or leaderboard records. With `takeover` alone
the match is a normal one until a seat is taken over (`nostats::MarkTakeover()`). `sides` alone changes nothing. A settings
change made in such a match stays in memory and is saved with the game's next save after it.

- The hooks are live only while the match VM of a document with `ai`, `max: 8` or `takeover` is up, through an online match's
  results, and 10 s after; otherwise those functions are the game's own bytes. A Test has no roster and is not affected.
- What is skipped (build #1077): the save writer 0x4d62c0 (every SaveGame.xom write), StatsCollectorService's import into
  the saved stats 0x6107b0, TrackAchievement 0x61b260 (OnlineMatchesCompleted and the rest, and the Steam achievements),
  the leaderboard records of `LB.WriteStats` 0x62fc30, and RankedMatchStat's per-team sums 0x633400 (an array of 4, 0x6334e7).
  The in-memory ones matter because the menu and Quit save the same data later.
- The log: `[cpu] stats and save hooks on ...`, `[cpu] stats skipped: ...`, `[cpu] stats and save hooks off (...)` with the
  counts. To drive the end-of-match writers in a sandboxed test: `SendMessage('Stats.PresentAwards')` in the match VM.

The log lines are `[teams] ai: ...`; the automation verb `teams.ai` logs the roster and every team field of the live start
data. Two test-only keys change what is written: developer-guide.md "Roster test modes".

**Diff and explain.** `wum.rules.diff` reports `teams.max`, `teams.sides.N` (the side's list as JSON), `teams.ai.N.<field>`
(`name`, `level`, `persona`, `worms`, `side`, `owner`, `seed`, `brain`) and `teams.takeover.on` / `level` / `afkTurns`;
`explain` writes one line per AI team ("- AI team 1: level 6 (God) (was 3)").

## The resolved form

Core resolves the authoring form into an absolute document that holds every value, so machines never re-resolve it
against their own registry:

```json
{"deps":{"sandtide":"1.1.0"},"format":"melange-rules-1","mode":"sandtide/sandworms",
 "mods":{"sandtide":{"breakout":true,...,"teamClockMs":120000,"technique":"player"}},"resolved":1,
 "scheme":{"ArtileryMode":0,"AssistedShotLevel":"AssistedShot.Intermediate",...,"WormSelect":0},
 "schemeName":"FETXT.Scheme.Sandworms","weapons":{"Airstrike":[1,0,2],...}}
```

- `scheme` holds the 28 editable fields. `Special`, `Name`, `Permanent`, `Lock` and `AssistedShotSettings` are never
  written. A mode's `lock` values always win.
- `weapons` holds all 58 entries as `[ammo, crate, delay]`. A mystery entry carries its style's own ammo and delay.
- `teams` is present only when the member does something (see Teams): `{"spawns", "worms"}` with `worms` a 4-array,
  and absent otherwise, so a document without it hashes as in 0.18. Melange 0.21's roster members (AI teams) are each
  absent when unused, so a document without them hashes as in 0.20.
- `schemeName` is what `GM.SchemeData.Name` becomes: the mode's style key, so `wum.sim.scheme()` keeps working.
- `mods` holds, for the mode's own mod, every match setting it declares (all its modes' `settings` and its
  `matchSettings`), and for every other enabled mod its `matchSettings`; unset values are the declared defaults.
- `deps` lists the mods the document uses (the mode's mod, the style's mod, `requires`, every mod in `mods`, and with
  `teams.ai` or `takeover` the brain mod) at this machine's versions. A peer with another version fails validation
  (`deps`; for the brain mod `ai_unavailable`).
- A resolved document is itself valid input (`"resolved": 1`, with `schemeName` and `deps` checked) and resolves to
  the same bytes.

### Canonical JSON and the hash

- Members are sorted by key in byte order; there is no whitespace; numbers are integers in decimal; booleans are
  `true`/`false`. A number with a fraction is refused.
- `rulesHash` is the SHA-256 of the canonical bytes (lowercase hex). `hash16`, its first 16 hex digits, appears in lobby
  keys, logs and the UI.
- The limit is **24 KB** (24576 bytes), for the authoring text and for the resolved bytes. A resolved document that
  sets every value is about 2-4 KB.

## Validation

`rules::Validate` (the UI, presets, the RPC and acks all use it) returns every problem it finds, each as
`{path, code, message, min?, max?, allowed?}`. `path` is dotted: `scheme.TurnTime`, `weapons.Bazooka.ammo`,
`mods.sandtide.teamClockMs`, `mode`, or empty for the whole document.

| Code | When |
|---|---|
| `format` | Not JSON, not an object, a wrong or missing `format`, or (resolved form) a wrong `schemeName` |
| `duplicate_key` | A JSON object names a key twice; `path` is the key |
| `too_large` | Over 24576 bytes |
| `unknown_mode` | `mode` is missing or names no mode of the registry |
| `mode_unavailable` | The mode's mod, a mod it requires, or its game style is not loaded |
| `unknown_field` | An unknown top-level key, game style field, weapon value or `teams` key; `Special`; `ammo`/`delay` on a mystery entry |
| `unknown_weapon` | Not one of the 58 weapon entries; a clone is named with the weapon it shares |
| `unknown_mod` | `mods.<id>` names a mod that is not on |
| `unknown_setting` | The mod declares no such match setting, or the setting belongs to another of its modes |
| `type` | The wrong JSON type (a string for a number, `1` for a bool, a fraction) |
| `range` | Outside the field's or setting's range, or off its step (`min`, `max` given) |
| `enum` | Not one of the allowed values (`allowed` given) |
| `locked` | The mode pins this game style field to another value |
| `not_int24` | A match setting outside +-2^24 (16777216): sim numbers are float32 |
| `deps` | (resolved form) a mod version differs from this machine's, or is missing |
| `too_many_teams`, `too_many_sides`, `ai_owner`, `ai_unavailable`, `seat_refused` | The roster (Melange 0.21; AI teams, above) |

## The registry

The registry is every mode the host can pick on this machine, and every match setting:

- `vanilla/<style>`: each of the 18 built-in game styles of `LOCAL.XOM` (`vanilla/FE.Scheme.Standard`, ...).
- `scheme/<style>`: each game style a mod adds with `schemes` that no mode of the same mod names
  (`scheme/FETXT.Scheme.Kanly`).
- `<mod>/<mode>`: each entry of a mod's `modes` (`sandtide/sandworms`). A mode whose mod is off is listed as
  unavailable. A mode with a bad `lock`, `featured` or preset field, or a `scheme` that is neither built-in nor the mod's
  own, is left out and logged as an error. A card that is missing, not a PNG or larger than 512x256 is dropped with an
  error; the mode stays.

The Rules module builds it from `LOCAL.XOM`, the enabled mods' styles (the same bank the Schemes module loads) and
every installed mod's `spice.json`, again whenever the mods change, and writes it to Melange.log:

```
[rules] registry: 21 modes (1 declared, 2 from mod schemes), 21 styles, built in 40.0 ms
[rules] mode 18 vanilla styles: Beginner, Standard, Pro, Bng, Shopping, ...
[rules] mode sandtide/sandworms "Sandworms" (FETXT.Scheme.Sandworms) settings: teamClockMs=180000 hungry=true ... lock: SuddenDeath=1 presets: 1 card: landsraad/sandworms-card.png [available]
[rules] mode scheme/FETXT.Scheme.Kanly "Kanly" (FETXT.Scheme.Kanly) [available]
[rules] mode scheme/FETXT.Scheme.KanlyMelee "Kanly Melee" (FETXT.Scheme.KanlyMelee) [available]
```

A generated JSON Schema (draft 2020-12) describes the authoring form for one machine's registry: the `mode` enum, every
field's and weapon's range, and each mod's settings with their types and ranges. [rules-1.schema.json](rules-1.schema.json)
is the static, registry-free version (regenerate it with `rules_doc_selftest --schema`; the selftest fails when it is
out of date).

Test verbs (automation builds): `rules.modes` writes the registry to the log again, `rules.validate <json>` logs the
problems or the `hash16`, and `rules.draft` logs the draft.

## Weapons and art for a lobby UI

`wum.rules.weapons([modeId])` lists the 58 weapon entries the way a player sees them on this machine: the name the game
shows now (an enabled content mod's `weaponText` rename wins over the game's string table, so with Kindjal on the
Bazooka reads "Ripper"), the help text, the tags of the field catalog, the panel cell, the clones that share the
entry's values (Acid Spitter on the Bazooka row) and a style's `[ammo, crate, delay]`. `wum.draw.weaponIcon` draws an
entry's weapons-panel icon, with the enabled mods' `weaponIcons` replacements and clone icons in, so a grid of cells
`row * 6 + col` matches the panel of a match with the same mods. `wum.rules.cardTexture(modeId)` gives the calling mod a
texture of a mode's card. See [lua-api.md](lua-api.md#wumrules).

The icons come from our own copy of the game's three "Weapon Panel Icons" sheets, read from `Data\Bundles\Bundl09.xom`
once per launch on the first call (a background thread, about a second; only the images are kept), with each
replacement alpha-blended over the vanilla icon and each clone icon over an empty tile, as the panel does in a match.
They are drawn from one 768x768 texture (and a greyed copy for `state = "off"`), so they need no game state and work in
the frontend and the lobby. The panel's cells, icon codes and the engine's weapon names are build 1077's static tables
(`src/rules/weapon_rows.cpp`; `rules_weapons_selftest` checks them against the catalog). Melange.log shows
`[rules] weapon catalog: ...` and `[rules] weapon icons: 3 panel sheets, N replaced by mods, M clone icon(s) ...`.

## The draft folder

The host's working rules (the **draft**) are kept across launches in `<[Rules] Dir>\draft.json` as
`{"doc": <authoring document>, "format": "melange-rules-draft-1", "rev": N}`. Every accepted change raises `rev` by one;
a writer passes the `rev` it started from and gets a conflict if the draft moved meanwhile. Only a valid document is
stored.

```ini
[Rules]
; Where the draft and presets live. Empty = Documents\Melange\rules. A relative path is under the game folder.
Dir=
```

### Presets

Named rules live in `<[Rules] Dir>\presets\<slug>.json`. A preset file is the authoring document itself, as canonical
JSON with its display name in `name`. The slug is the name in lowercase letters and digits, runs of anything else
joined by one `-`, at most 48 characters (a name with no letter or digit, a control character or over 80 characters is
refused: `bad-name`). At most 200 presets exist (`full`). A save validates the document first, writes a temporary
file and renames it, so the folder holds only the preset files. A file that fails validation (hand-edited, or from
another set of mods) is still listed, with its problems, and does not load.

### Lua

Client mods reach all of this through `wum.rules` ([lua-api.md](lua-api.md#wumrules)): `draft()` returns the document
and its `rev`, and `setDraft(doc, {baseRev = rev})` reports `conflict` when the draft moved since the mod read it, so
two writers (a UI and the AI, say) never overwrite each other. Writing needs `permissions.rules = "edit"`; in a
lobby only the owner writes (`not-host`). `diff` and `explain` work on resolved documents and are deterministic: the
same documents give the same changes and the same text on every machine. Sim scripts read their mod's match
settings with `wum.sim.setting(key)` from the document the match VM was given, else the declared defaults
([developer-guide.md](developer-guide.md#sim-scripts)).

### The Oasis RPC

`rules.schema`, `rules.get`, `rules.validate`, `rules.set` and `rules.presets.list/get/save/delete` (docs/oasis.md, "Rules")
reach the same registry, draft and presets folder from outside the game. `rules.set` follows the same host rule as
`wum.rules.setDraft` and tells mods about it with the `melange.rules` event `external`.

## Applying the rules

The rules of a match are one resolved document, **frozen** before the match starts:

- **Offline** (no net session), at the local `WXMsg.StartGame`: the document of a match the phone starts (`local.start`,
  docs/oasis.md "Local matches"; for that start only, source `phone`) or a mod starts with the draft (`wum.rules.start`, Melange
  0.21; for that start only, source `draft`, whatever the switch says), else the one armed by `rules.test`, else the draft
  while the local "use these rules" switch is on (`wum.rules.active`, off by default and not persisted) and the start is a
  match between teams. Missions, challenges and the tutorials come by the same message (`Story`, `Challenge`, `Tutorial`, then
  `NOW` with that name in `GameOver.GameType`) and always keep their own rules. Nothing is
  frozen otherwise, and the match plays the style it was given.
- **Online**, at the lobby agreement ("The lobby agreement" below): every machine freezes the lobby's agreed document
  as the match leaves the lobby. A document frozen offline never applies to an online match.

At **every match VM creation** (each round of a multi-round match included), before the level's `Initialise` copies
the style into the clocks, the worms and the inventories, the frozen document is written into `GM.SchemeData`, on every
machine alike:

1. `GM.SchemeData` is deep-cloned twice with the engine's own clone action (as the frontend's style load does). One
   clone is the backup. The other is copied in, so `GM.SchemeData` owns fresh `WeaponSettingsData` objects. The weapon
   objects it held before may be shared (`CopyFrom` copies refs, so a joiner's are the received `GameDataSetupMsg`'s)
   and are never written.
2. `Name` (set to the document's `schemeName`, so `wum.sim.scheme()` reads the mode's style key), the scalars and
   `AssistedShotLevel` are written through an engine-Lua `EditContainer("GM.SchemeData")` chunk built only from catalog
   names, integers and checked keys.
3. The 58 weapon entries' `Ammo`, `Crate` and `Delay` are written into the fresh objects.
4. Everything is read back and compared with the document. Melange.log and the session log (`rules.applied`) record
   it:

```
[rules] frozen 6c0da03a503480a2 (vanilla/FETXT.Scheme.QuickGame, style FETXT.Scheme.QuickGame) for the local match 'QuickStartHvHvHvH' (from test)
[rules] applied 6c0da03a503480a2 (vanilla/FETXT.Scheme.QuickGame, 5 overrides) to GM.SchemeData; scheme fnv 40ba12ffe6f9666a
[rules]   changed: WormHealth 100->150, TurnTime 45000->20000, Bazooka.ammo -1->2, Bazooka.delay 0->1, Sheep.ammo 1->0
[rules]   weapon objects: GM.SchemeData owns fresh copies (0 shared with what the game loaded)
```

A match without frozen rules logs `[rules] match VM <n>: no rules`. A failed apply logs `[rules] NOT applied <hash16>
(<mode>): <why>` (`rules.apply_failed` in the session log) and leaves `GM.SchemeData` as the game loaded it.

The **scheme fnv** is a 64-bit FNV-1a over `Name`, `WindMaxStrength`, the integer fields, `TelepadsOn`,
`MineFactoryOn` and the 58 weapons' three values. It holds no pointer, so machines that applied the same document read
the same fnv. "Overrides" counts the values that differ from what the game had loaded.

**After the match.** Once the game is back at the frontend (no match VM, `Game.Scope` 0, for about 2 s), and also at
the next `StartGame`, at the next match VM without rules (the attract demo included) or on entering a lobby,
`GM.SchemeData` is put back from the backup if it still holds the applied values. If the game has loaded a style into it
since, nothing is written. `Wins` keeps the applied value until the frozen document is dropped, in case the round loop
reads it between rounds.

What the document cannot change:

- **Early-read fields** (catalog `earlyRead`): `WindMaxStrength` is read by the HUD wind gauge before the match VM
  exists (the sim's wind cap is set later and follows the document), and `Wins` may be read by the round loop. They are
  written like every other field, a change is logged as "early-read fields changed ... not supported yet", and
  Landsraad shows them greyed out.
- `SkipGo` and `Surrender` are always available (the level script hard-wires them). `CrateShower`, `CrateSpy`,
  `DoubleDamage`, `Armour` and the mysteries only use their crate weight. A weapon with infinite ammo never comes from
  crates.
- The frontend maps a style's `WormHealth` of 125 to 150 when it loads a style; the rules are written after that, so a
  document's 125 stays 125.

`[Rules] Enabled=0` turns the whole Rules module off: no registry, no draft and nothing applied. Applying needs the
known game build (#1077) and is off otherwise.

Test verbs (automation builds):

- `rules.test <json>` validates and resolves a document (authoring or resolved form) and arms it for the **next local
  match only**; `rules.test demo <json>` arms it for the next match VM whatever starts it (the attract demo too, which
  a key leaves, so the following match of the same session can be checked); `rules.test clear` disarms it, and
  `rules.test` alone logs what is armed, frozen and applied.
- `rules.local on|off` sets the local switch (the draft then freezes at each local StartGame).
- `rules.applied` logs the last apply and the scheme fnv of `GM.SchemeData` now.

## The lobby agreement

In an online lobby the owner's rules travel as **Steam lobby data**: nothing goes over the game's own channel, and
`GameDataSetupMsg` is unchanged. Every machine checks the document, the owner's start is held until all of them agreed,
and every machine applies the same bytes.

| Key | Written by | Value |
|---|---|---|
| `mlg.rules` | the owner (lobby data) | `1;<owner steam id>;<hash16>;<bytes>;<chunks>` |
| `mlg.rules.<i>` | the owner (lobby data) | the canonical resolved document, cut every 7000 bytes (at most 4 chunks) |
| `mlg.rules.ack` | each member, the owner too (member data) | `1;<hash16>;ok`, `1;<hash16>;err:<code>`, or `1;;off` with `[Rules] Enabled=0` |
| `mlg.rules.applied` | each member, after each match VM's apply | `1;<hash16 or ->;<scheme fnv>`; with a `teams` member `1;<hash16>;<scheme fnv>;<teams fnv>` |
| `mlg.rules.status` | the owner (lobby data) | `1;<owner steam id>;drafting` or `...;proposed`; deleted when there is nothing to say |

**Publishing (owner).** While its rules switch is on (`wum.rules.active`, the same switch as offline), the owner
publishes its draft: the chunks first, then `mlg.rules`, then stale chunks are deleted. The first document is published at
once; an edit is published 500 ms after the last change, or at once when the start is attempted while it waits. With the switch off or no valid draft, the owner
deletes `mlg.rules*` ("follow the game's style"); a lobby value written by an earlier owner is deleted the same way. The
owner publishes only on the lobby screen: an edit made during a match waits for the next lobby.

**Checking (every member).** When `mlg.rules` changes (polled about every 100 ms), a member reads the chunks and checks
that the owner tag is the lobby's current owner, that the byte count matches, and that the SHA-256 of the bytes starts
with `hash16`. A document with a roster passes the roster's ack gate first (AI teams, above: `ai_unavailable`,
`teams8_unavailable`, `ai_owner`, `seat_refused`, `too_many_teams`, `too_many_sides`). It then validates the document against its own registry (modes, ranges, the `deps` versions), checks
that it resolves to the same hash here and that it can be applied, and writes its ack. The error code is the first
problem's code (`mode_unavailable`, `deps`, `range`...), `hash` (the bytes do not match after 4 s of retries, so not a
read in the middle of an update), `resolve` or `apply`. Melange.log says:

```
[rules] lobby: published 6c0da03a503480a2 (vanilla/FE.Scheme.Standard, 3412 bytes in 1 chunk(s))
[rules] lobby: rules 6c0da03a503480a2 from HostA (vanilla/FE.Scheme.Standard, changes 4): ok
[rules] lobby: every member (2) agreed on 6c0da03a503480a2
```

**The start hold (owner).** Through the shared start hold, the reason `rules` holds the owner's start while:

- an edit is waiting to be published;
- a member has no Melange (no `mlg` member key), or runs a Melange older than 0.18;
- a member has `[Rules] Enabled=0` (its Handshake writes the ack `1;;off`);
- a member has not acked the **current** `hash16`, or acked it with an error.

So a host's edit made just before Start can never start a match on a stale document: the start waits until every
member has re-acked. The lobby banner names each member that holds the start ("Rules (6c0da03a): the match can't start
yet: JoinB has not confirmed these rules yet"). Once everyone agreed, every machine's banner says what the match
plays: "Host rules: Standard, 4 changes (6c0da03a), agreed 2/2". A member whose game can't use the rules sees why in
red.

**The freeze.** At the moment the sim fixes are decided (the match leaving the lobby, before anything is simulated),
every machine reads `mlg.rules` **once**. It freezes the document only if the owner tag is the current owner, the hash is
the one it validated, and its own ack of that hash is `ok`. Otherwise it applies nothing and logs `[rules] lobby: rules:
NOT applied (<why>)`; the host's start hold makes that state unreachable except through a lobby-data race. Lobby changes
during the match change nothing until the next lobby. The frozen document is dropped back in the lobby, or when the
lobby is left. If a machine's match VM is created before it saw the agreement point, it freezes then (logged "late").

**The applied check.** After each match VM's apply, every machine writes `mlg.rules.applied` with the hash it applied
(`-` for none) and the scheme fnv of `GM.SchemeData` read back. With a `teams` member (0.19) a fourth field holds the
teams fnv (64-bit FNV-1a over the team count, the final worm counts (four, or one per team with more than 4 teams) and the spawn solver's digest), and the value
is written once the set-up and the solver's first pass have run, still inside the window; without one the value is
byte for byte 0.18's. The host compares every member's value with its own for up to 60 s:

```
[rules] lobby: reported applied 1;6c0da03a503480a2;40ba12ffe6f9666a
[rules] applied check: JoinB ok (6c0da03a503480a2 fnv 40ba12ffe6f9666a)
```

A difference that persists for 5 s logs `[rules] MISMATCH <member>: <what differs>`, records `rules.mismatch` in the
session log and makes Wormsign write a desync bundle (its report's correlation line names the mismatch).

**The status key.** `mlg.rules.status` lets the owner tell the lobby that it is drafting rules or has a proposal (the
Landsraad AI banner) without a peer channel. Only the owner writes it, and a value written by an earlier owner reads as
empty. Every member logs a change: `[rules] lobby: the host's rules status is now 'drafting'`.

Test verbs (automation builds), in addition to those above:

- `rules.set <json>` makes the document the draft (validated, at the draft's current rev). With `rules.local on`, an
  owner then publishes it.
- `rules.lobby` logs the lobby state: the document, this machine's ack, the hold and its reasons, the frames the start
  was held for the rules, the status, and every member's ack and applied value.
- `rules.status drafting|proposed|clear` sets the owner's status; `rules.status` logs it.
