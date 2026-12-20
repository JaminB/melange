# Playtest harness (`pt`) for agents

`pt` drives real game instances on the test machine: it leases them, deploys a build and a plugin set, launches the
game, walks the menus, plays turns, takes evidence and kills the match before it ends. It lives in
`tools/playtest/`. Every command prints exactly one JSON object on stdout (logs go to stderr),
so a script reads the last line of the output.

This page is for agents (and people) who write game tests. It covers the rules, the commands, the instances, and a
scenario template. The design record is `validation.md` in the batch plan; this page is what you need to run a test.

## Calling it

Call the harness of the shared worktree by absolute path, never a copy in your own feature worktree, so every agent
runs the same code (`<work>` on this page is the folder that holds the worktrees and the instances):

```sh
PT=<work>/melange-wt-playtest/tools/playtest/pt.mjs
node $PT status
```

`pt.cmd` exists for cmd.exe, but it mangles `|` inside Lua code: call `node pt.mjs` directly (any Node 20+; the
portable one is `WUMFix/tools/node/node.exe`). Use the Bash tool. Write any test code that contains backslashes with
a file editor, not a heredoc: a heredoc ate the `\` of `\d` in a regex twice.

Every command takes `--timeout <s>` (default 300, at most 540). When it runs out it prints `{"done": false, ...}`
and exits 2, and you call it again: no command ever blocks for longer than that.

## Rules

These are not style advice. Each one comes from a run that went wrong.

1. **Leases are mandatory.** Never start, drive or kill a test game without holding a `pt lease` on its instance.
   The lease arms a watchdog that kills the game at the deadline, restores the instance's ini, local.cfg and plugin
   set, guards the real Steam save, and frees the instance for the next agent.
2. **Never use `dist\`.** The public `dist\` build lacks the Automation, TestIso, SaveSandbox and TestInput modules,
   and copying it over an instance (the old `Deploy` helper) breaks the harness for everyone. Build into your own
   output with `pt build --out va-<name>` and deploy that. `pt deploy` refuses `dist\` unless you pass `--allow-dist`.
3. **Wait in the foreground only.** Never end your turn while a game, a build or a monitor of yours is running.
   Bound every wait (the `--timeout` above) and poll again. A lease you walk away from is killed at its deadline,
   but its instance is lost to everyone until then.
4. **Unique names.** Shot, video and run names carry your run id (`pt grab` names files `va-<runId>-<inst>-<label>`).
   Delete only the exact files you created. The instance folders hold thousands of older shots with short names.
5. **A match never reaches its end.** The end writes the user's real Steam save (stats) and the results screen.
   Kill the match by releasing the lease after your last check. Never press Quit in a match, and never kill one game
   of a pair yourself: that ends the whole lease (`peer-exit`) and kills the other game too. To test a
   disconnect, use `pt kill --lease <id> --inst X` (guards must be on): the other games run on under the lease.
6. **Leave the user's state alone.** The user's save, `Documents\Melange\replays`, `Documents\Melange\logs` and
   `Documents\Melange\oasis_url.txt` must be the same after your run as before. The deploy profile isolates all of
   them (TestIso, SaveSandbox, `[Logging] Dir`); the lease end checks them and fails the run when one changed.
7. **Instances only, never checkouts.** Never touch `Desktop\melange-plugins` or the `Desktop\WUMFix` working tree.
   Work in your own worktree.
8. **At most 4 games at once** (`maxGames`). The slots are part of the lease. `--allow-six` lifts the cap to 6 for one
   lease, for load-insensitive checks only (the harness smoke uses it for P1 + P2 + W). Timing-sensitive LocalNet runs
   (holds, cinematics, clock edges) run with at most one other game.

## Instances and pools

The instances are game copies under `<work>\WUMFix\testenv\<X>`.

| Pool | Instances | LocalNet ports | Oasis ports | Use |
|---|---|---|---|---|
| P1 | A (host, `HostA`) + B (join, `JoinB`) | 47700-47707 | 8811, 8812 | LocalNet pair |
| P2 | C (host, `HostC`) + D (join, `JoinD`) | 47800-47807 | 8813, 8814 | LocalNet pair |
| P3 | W (`SoloW`) | 47900-47907, no peer | 8815 | local (solo) runs |

The roles are fixed by the ini: A and C host, B and D join. X is vanilla and is not provisioned. Every launch writes
the pool's `[LocalNet] BasePort` and the instance's `[Oasis] Port`, so two pools never see each other's lobbies.

## Commands

### Leases

```sh
node $PT lease --inst A,B --guards on,matchStarted --max-minutes 20 --agent <task> --purpose "<what>" [--wait 60]
node $PT lease --pair | --solo                 # first free pair (P1, then P2) / first free solo (W first)
node $PT status                                # every live lease
node $PT status --id <lease>                   # also the ended record of that lease
node $PT guards --lease <id> --set allowKills  # change guard options while the lease runs
node $PT release --id <lease>                  # kill its games, restore everything, end with "released"
node $PT lease --reclaim <inst>                # restore and free a stale lease (dead harness and watchdog)
```

- Acquisition is all or nothing (pool, then instances, then slots), so two agents never deadlock. `--wait` polls,
  but it is not first come first served: when the box is busy, poll short waits for W and the pairs in turn.
- Pass `--id <lease>` to every later command. An ended lease id never falls back to whoever holds the instance now.
- The lease ends by itself: at its deadline (`--max-minutes`, default 20, cap 45), 60 s after its last game exited
  (`game-exited`), when one game of a pair dies (`peer-exit`), or when a guard fires (`guard-*`). Each launch of one
  test must happen inside one lease: a relaunch after a `game-exited` end is a new lease.
- The ended record (`testenv/.va/ended/<id>.json`) holds `endReason`, the killed pids, what was restored, and the
  guardian's findings (`saveTouched`, Documents listing differences, `failed`).

**Guards** are opt-in: a lease that names any guard option (`--guards on` is enough) is guarded; a lease with none is
not, so agents who drive matches that are meant to lose worms or raise water are not surprised. Pass `--guards off` to
make that explicit. Use guards for every run that does not need those events. The options:

| Option | Effect |
|---|---|
| (default, with guards on) | kill on rising water (above the match's starting level, or sudden death), on a side with 1 or fewer living worms, on a decided match (one team left), on the results scene or a `[net] ... -> WaitingUnload` line, on a frozen sim (30 s), and on the CPU demo match |
| `allowKills` | worms may die |
| `allowWater` or `allowWater=<s>` | water may rise (for N s) |
| `allowEnd` | the match may be decided; WaitingUnload and results still kill |
| `stopOnDesync` | a `[wormsign] DESYNC` line kills (otherwise it is only recorded) |
| `matchStarted` | the harness starts the match itself: turns off the CPU demo guard |
| `minAlive=<n>`, `freezeSec=<n>` | thresholds |

### Build and deploy

```sh
node $PT build --worktree <work>/melange-wt-<x> --out va-<name> --timeout 540
node $PT deploy --lease <id> --build <wt>/dist-va-<name> [--profile net|solo] \
  [--mods id=<mod folder or worktree>,...] [--only id,id] [--exempt id,...] [--ini Sec.Key=Value]... [--secret Sec.Key=env:VAR]...
```

- `pt build` runs the worktree's `build.ps1 -PrivateDir <work>/melange-private -Out va-<name>` and
  refuses an asi without the markers a test instance needs (the CMakeLists version, LocalNet, Automation, TestIso,
  SaveSandbox). A build takes 4 to 15 minutes on a loaded box. On a timeout, run the same command again: the build
  resumes where it stopped. Set `_MSPDBSRV_ENDPOINT_` to a unique value when another build may be running (C1902 "PDB
  manager mismatch").
- `pt deploy` copies `melange.asi`, `Melange.pdb` and `Melange.exe` while the games are closed (the old ones are kept
  in `runs/<id>/<inst>/build-before`; they are not put back), installs the plugin set, and writes the ini profile.
  The lease end restores the ini, local.cfg and plugin set.
- `--mods id=path`: a mod folder (with `spice.json`) or a worktree with `plugins/<id>/mod`. `--only` turns every other
  plugin off. For a pair, deploy refuses when the enabled plugin folders differ between the two instances (the lobby
  mod hash would split them); `--exempt` leaves a probe or kit out of that comparison.
- The profile (`net` for pairs, `solo` for a solo lease) turns on Automation (RunInBackground), LocalNet with the
  pool's port, Oasis with AutoStart, MirageTest and DocShot, TestIso (replays and the Oasis URL file inside the
  instance), SaveSandbox (the game's save calls go to `<inst>\Melange\save`), TestInput (`va.press`),
  `[NetSession] FixCameraHold`, windowed display, `[Rules] Dir=Melange/rules-va`, `[Logging] Dir=<inst>\Melange\logs-va`,
  Wormsign recording with no retention (and the hash exchange for `net`), and turns off Update, the store sweep and
  the Store. `--ini` adds or overrides keys.
- A LocalNet pair needs SaveSandbox on: the shared save's level points at `Multi.foldspace_caldera`, so also deploy
  `foldspace=C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace` or the lobby holds the start.
- The Rules draft persists per instance in `Melange\rules-va`. When a run needs vanilla rules, point `[Rules] Dir`
  at a folder of your own (`--ini Rules.Dir=Melange/rules-<task>`).

### Launch and talk to a game

```sh
node $PT launch --lease <id> --inst A [--no-ini]          # pid, hwnd, session folder; waits for the overlay
node $PT keys   --lease <id> --inst A --seq "key RETURN;wait 300;key DOWN"
node $PT verb   --lease <id> --inst A "mt.grab name"      # one automation verb, waits for its marker
node $PT lua    --lease <id> --inst A [--mod <id>] [--target client|match|mod] '<lua>'   # Oasis lua.eval
node $PT rpc    --lease <id> --inst A <method> '<json>'   # any Oasis method
node $PT logs   --lease <id> --inst A --mark              # then --since <mark> --cat mod --mod <id> --grep <re>
node $PT status --lease <id> --inst A                     # the game, its last automation status line
```

- After `pt deploy`, `pt launch` also works without `--no-ini`; pass `--no-ini` only when you edited the ini yourself.
- The Oasis URL comes only from the instance's own `Melange\oasis_url.txt`, never from Documents.
- Automation keys go to DirectInput. They never reach a mod's text box; posted mouse input does not reach the game
  on current builds (no clicks fire, the right click opens no panel). Plan keyboard routes, or call the mod's own
  functions with `pt lua`.

### Flows

```sh
node $PT flow localnet --lease <pair> [--host A --join B] --run-id <id>   # launch both, boot, host, join, ready, match
node $PT flow boot   --lease <id> --inst W        # wait for the front end's main menu
node $PT flow quick  --lease <id> --inst W        # Local Game > Quick Game, 4 human teams
node $PT flow custom --lease <id> --inst W        # Local Game > Versus, 2 human teams
node $PT flow net-boot | net-host | net-join | ready | leave | shot --lease <id> --inst X
```

Each flow checks every step against a log line or the probe's scene and, on failure, names the step and saves a shot.
`flow localnet` takes about 100 s on a quiet box and about 170 s with five games starting at once. If it fails,
release the lease and start over with a new one: killing a peer ends the pair lease anyway.

### Turns

```sh
node $PT turn wait   --lease <id> --after <turn> [--team k] [--local X]   # next turn in play: turn, team, whose machine
node $PT turn select --lease <id> --inst X --weapon bazooka --via kit|panel|testapi
node $PT turn fire   --lease <id> --inst X --via press|drive --aim down:1200 --power 400 [--max-shots 1]
node $PT turn settle --lease <id> --inst X --turn <n>                     # until that turn has ended
node $PT turn end    --lease <id> --inst X [--via match|kit|fire]
node $PT turn state  --lease <id>
```

- **AI turns**: `turn wait` reports a computer team's turn on the machine that plays it (`ai: true`, `localTurn: true`,
  `local`), with `owner`, `level`, `fallback` and `taken` (null until the build logs `[cpu]` lines). It needs va-probe
  0.3.0 or newer.

- **Online** (a pair): pick with `--via kit` (the va-kit mod picks the plan's weapon on every peer at the same sim
  tick) and fire on the active machine with `--via press` (the TestInput module's `va.press Input.Fire`, which
  travels like a key press). A match-console `Input.*` message is local only and desyncs LocalNet.
- **Offline** (W): pick with `--via panel` (the real weapon panel, opened through the match console, then real arrow
  keys and RETURN) and fire with `--via drive` (`input.drive`).
- Gate any mouse or panel action on `turn wait` (phase `play`): a right click outside the play phase opens the pause
  menu.

### Evidence

```sh
node $PT grab     --lease <id> --inst X --label <name> [--via mtgrab|docshot|render]
node $PT video    --lease <id> --inst X --label <name> --seconds 10 [--start-on <regex>] [--then "<verb>"]
node $PT audio    --lease <id> --inst X --label <name> --seconds 10
node $PT desync   --lease <pair> --turns 3           # run it BEFORE the release: it asks both games
node $PT collect  --lease <id> --scenario <name> --worktree <wt>...   # manifest.json + logs (secrets redacted)
node $PT verdict  --lease <id> --scenario <name> --check "name=pass|fail:detail" ... [--finish]
```

Everything lands in `testenv/.va/runs/<leaseId>/`: `manifest.json` (build sha256 and version, plugin hashes, the
redacted ini, git heads), `verdict.json`, `shots/`, `video/`, and one folder per instance with its logs.

- `pt grab` uses `mt.grab` (HUD included). It does not show a mod's screen overlay: use `--via docshot` for mod UI.
- `pt video` records the window with Windows Graphics Capture, so other windows on top do not matter. It starts about
  1 s late.
- `pt audio` captures one process's sound only. A running game is never silent (menu music, the CPU demo).
- `pt desync` passes when both peers report `diverged=0` and enough compared ticks (default 1500), the same mods,
  no DESYNC line, divergence record or new bundle, no abort or time-sync line, the same turn count and the same sim
  tick for every turn end.
- `pt verdict` after the release adds the lease's end (reason, guard, guardian findings) to the verdict; `--finish`
  also checks that the files it names exist and that no secret pattern is left in the run folder. A touched save or a
  changed Documents listing fails the verdict.

### Instances themselves

```sh
node $PT doctor                 # census of every instance: ini keys, asi sha and version, plugins, foreign games
node $PT doctor --baseline      # first-ever copy of each instance's ini and state (never overwritten)
node $PT doctor --normalise     # fix known drift (D's LocalNet name and port, Record) on idle instances only
```

## Scenario template

A scenario is a script that takes a lease, sets the instances up, plays, checks, and always releases. Keep it to
`pt` commands, so the next agent can rerun it. This is the shape of the harness smoke (one LocalNet pair, four
turns):

```sh
#!/bin/bash
# <task>: <what this proves>. usage: scenario.sh <tag>
PT=<work>/melange-wt-playtest/tools/playtest/pt.mjs
BUILD=<work>/melange-wt-<x>/dist-va-<name>
PROBE=<work>/melange-private/testmods/va-probe
KIT=<work>/melange-private/testmods/va-kit
FOLD="C:/Program Files (x86)/Steam/steamapps/common/WormsXHD/Mods/foldspace"
j() { node -e "const s=require('fs').readFileSync(0,'utf8').trim().split('\n').pop();const j=JSON.parse(s);console.log(eval(process.argv[1]))" "$1"; }

# 1. lease (guards on; the harness starts the match itself)
L=$(node $PT lease --pair --guards on,matchStarted --max-minutes 20 --agent <task> --purpose "<what>" --wait 60 | j "j.ok?j.lease.id:''")
[ -n "$L" ] || exit 1
trap 'node $PT release --id $L' EXIT          # 7. always release: kills the match before its end

# 2. build in, plugin set, ini profile
node $PT deploy --lease $L --build $BUILD --mods "va-probe=$PROBE,va-kit=$KIT,foldspace=$FOLD,<id>=<worktree>" \
  --only va-probe,va-kit,foldspace,<id> --ini "Rules.Dir=Melange/rules-<task>" | j "j.ok" | grep -q true || exit 1

# 3. to the match
node $PT flow localnet --lease $L --run-id <task>-<tag> --timeout 520 | j "j.ok" | grep -q true || exit 1

# 4. play: four fired turns
AFTER=0
for n in 1 2 3 4; do
  W=$(node $PT turn wait --lease $L --after $AFTER --sec 100 --timeout 120)
  X=$(echo "$W" | j "j.local"); T=$(echo "$W" | j "j.turn")
  node $PT turn select --lease $L --inst $X --weapon bazooka --via kit
  node $PT turn fire --lease $L --inst $X --via press --aim down:1200 --power 400 --max-shots 1
  for I in A B; do node $PT turn settle --lease $L --inst $I --turn $T; done   # the pair's instances
  AFTER=$T
done

# 5. evidence and checks, before the release
node $PT grab --lease $L --inst A --label end; node $PT grab --lease $L --inst B --label end
node $PT video --lease $L --inst A --label turn5 --seconds 10
D=$(node $PT desync --lease $L --turns 3 | j "j.verdict")
# ... the feature's own checks: pt logs --grep, pt lua, the probe's state ...
node $PT collect --lease $L --scenario <task> --worktree <work>/melange-wt-<x>

# 6. release, then the verdict (it picks up the lease's end and the guardian's findings)
node $PT release --id $L; trap - EXIT
node $PT verdict --lease $L --scenario <task> --check "desync=$( [ "$D" = PASS ] && echo pass || echo fail ):$D" \
  --check "<feature check>=pass:<detail>" --finish
```

For a solo run, lease W (`--inst W` or `--solo`), deploy with `--profile solo`, then `pt launch`, `pt flow boot` and
`pt flow quick` (or `custom`), and play turns with `--via panel` and `--via drive`.

## Scenarios

`tools/playtest/scenarios/` holds scenario scripts that do everything above for one feature and write the verdict. Each
prints one JSON object (the summary) on stdout and its progress on stderr, and always releases its lease.

- `sandtide-clock.mjs` (Sandtide 1.1's per-team chess clock): `--run scaled` (W, an Erg Test with a tuning copy
  `teamClockMs=40000` and a Sandworms scheme copy `RoundTime=150000`), `--run real` (W, the shipped defaults, ends at the
  5:00 water) or `--run net` (A+B LocalNet: the Sandworms mode through the host's rules, the only way a LocalNet lobby
  plays that style). Pass `--build <dist> --plugins <melange-plugins worktree>`. Team 0 idles, team 1 fires at once; it
  checks the clock lines against the probe's turn clock, the curse, the water and, online, `pt desync` plus identical
  clock, curse and hold lines. About 6 minutes scaled, 11 real time, 6 LocalNet, plus the wait for a lease.
  Flag fall: `--run flagfall` (offline, a tuning copy `teamClockMs=20000 flagFall=true`; `--inst W,A,B` takes the first
  free one) and `--run net --flagfall` (the rules add `flagFall: true`) check that team 0's idle turn stops the moment
  its glass empties (`[sim] end turn: sandtide ...` at the empty tick, no "play" after it, the turn clock frozen), that
  its worms are cursed at that turn end and that the game plays on after the tour; online the end-turn line is compared
  on both peers too. The engine still settles such a turn before `Turn.Ended` (120 to 365 ticks measured), as after its
  own turn timer. About 4 minutes offline, 5 LocalNet.
Scenario scripts live in `tools/playtest/scenarios/`. Each one leases, deploys, plays, checks, releases and writes
its verdict.

`choam-terminal.mjs` (gt-ch-1) tests the CHOAM market terminal locally. Pass `--inst solo` to take the first free solo
instance (W first), and `--out <dir>` for its log and its JSON. It has these phases:

- `online`: the menu, then a hot reload, then the network lobby (W hosts alone). In the menu and the lobby it runs
  every HELP mnemonic, at least 10 of them typed with keys. Then it holds 4 panels for 5 minutes.
- `perf`: only the 4-panel measurement, in the lobby. The open window is bracketed by closed baselines taken before
  and after it.
- `offline`: a cold start with `[NetFeeds] Enabled=0`.
- `match`: Local Game > Versus with 1 human team and 3 CPU teams (route `versus4`). On the CPU's turns the terminal is
  open and real keys are typed. On my turns the terminal collapses, then WASD and a bazooka shot run, then HOUSE is
  checked. The match is killed at 5:00.
- `brand`: the mark grep and a review of user-facing strings. It needs no game.

`choam-net.mjs` (gt-ch-2) tests CHOAM on a LocalNet pair (P2): `--run 1` has CHOAM on C only (D has the folder, the plugin is
off, the client-only handshake), `--run 2` on both. 4 panels in the lobby, then 12 turns with the va-kit ending the turns:
the spectator types real keys (keybd_event) and no worm of the active machine may move, the active machine's terminal
must be collapsed and unfocused, one real WASD walk and one fired bazooka per side, then `pt desync --exempt choam`.
Lessons: CHOAM's test hooks (open/exec/split) need its `debug` setting; this box stalls both games for 8 to 15 s at once
about every 10 minutes when the disk is nearly full or other agents run games, and a stall of 13 s or more ends the
LocalNet session, so keep the match short (a 12 turn run takes 8 minutes) and retry a run that lost its session.
`pt desync` compares the kit lines from each peer's last kit start (an attract demo before the match starts one).

How the scenario works:
- **Typing into a mod**: `scenarios/bin/keyin.exe`, built from `scenarios/native/keyin.cs` with csc on first use.
  - `post text` posts WM_KEYDOWN/WM_KEYUP to the game window. The game's pump turns them into characters for the mod
    that holds focus. Posting WM_CHAR as well types every character twice.
  - `real text` sends keybd_event with the window in front, so DirectInput sees the keys too. This route is used for
    the input-leak check. Other games steal the foreground, so retry.
- **Reading what a panel drew**: the deployed copy appends `CHOAM._ns = {...}` to its init.lua. The copy is never
  committed. The scenario wraps `SKIN.text` to record the text of a panel, then removes the wrapper before it measures.
- **Granting network consent**: run `pt verb "netfeed.consent choam allow"` right after launch. While the consent modal
  is open, every automation key is swallowed and the idle menu starts the CPU demo.
Scripts that run a whole test through `pt` live in `tools/playtest/scenarios/`. Run one from anywhere with node
(`--phase`, `--ev <dir>` for its evidence, `--run <tag>`); each prints one JSON line and exits 1 when a check failed.

- `landsraad-presets.mjs` (gt-ld-2): the Landsraad presets round trip, the replay, the peer UX and the owner change.
  `--phase all` runs the LocalNet half first, so the local half can try to replay its recording. `--phase net` takes
  P2 by name (`landsraad-presets-net.mjs`: equal lobby digests after a preset load, the joiner's write refused, the
  real-key keyboard check, a real Ctrl+V of an invalid preset, the owner hand-over window when the host leaves, a clean
  new lobby with the pill drawn, equal applied digests, `pt desync`, and both recordings carrying the same rules with
  equal ticks). `--phase local` plays on W (save a preset, kill, relaunch inside the same lease, change the draft, then a
  byte-identical reload, delete only the test preset, paste errors, Your settings persist, rules replay with
  `compared == matched`, and an attempt to replay the LocalNet recording). The plugin is deployed from a copy of its
  folder with an appendix that exposes the panel's namespaces as `LANDSRAAD_DBG` (the mouse cannot reach the panel on
  the test box) and a 50 ms watcher of the lobby state and pill (`LANDSRAAD_WATCH`); the plugin worktree is not
  changed. Real key presses come from `native/inp.cs` (compiled with the .NET csc into the evidence folder; set `INP` to
  use a built copy). The Ctrl+V step uses the clipboard only when it holds text (or nothing) and puts it back at once.

Traps these runs found:
- The lease end restores the instance ini, and a mod's player settings live in the ini (`[Mod.<id>]`), so a test of
  "settings persist across a relaunch" must kill and relaunch inside one lease (a solo lease survives a kill and a
  launch within its 60 s `game-exited` window).
- When the host leaves a LocalNet lobby, LocalNet hands the Steam lobby to the first member and the core logs "this
  machine owns the lobby", but WUM's own session ends for every joiner about 1.5 s later ("connection to host lost").
  A hand-over that keeps the lobby alive does not happen, so the scenario checks that window with the watcher.
- Melange 0.18.0 cannot replay a LocalNet recording: ArmRefusal refuses the agreed online sim fixes (`drum`) and
  online matches, and the replay player needs a Quick Game with the recorded setup. The scenario's
  `net.replay-localnet-recording` check fails with the core's reason until the core supports it.
- Before a7288f3 an acquire took over another process's teardown claim after 120 s, so a slow teardown could restore
  its old ini and plugins under the next lease (seen as a half-copied kindjal and a crash at the first turn).
`tools/playtest/scenarios/*.mjs` are feature tests written as Node scripts over `pt` (they call `pt.mjs` and read the
games through `lib/game.mjs`). Each prints one JSON line (`ok`, `failed`, `out`) and writes its checks into the run's
`verdict.json`.

### `landsraad-prompt.mjs` (gt-ai: the Landsraad MCP tools and the in-lobby prompt)

```sh
node tools/playtest/scenarios/landsraad-prompt.mjs net   --landsraad <plugins worktree> [--pair A,B] [--steps mcp,sec,lobby,ext,match] [--reuse <lease> --keep]
node tools/playtest/scenarios/landsraad-prompt.mjs local --landsraad <plugins worktree> [--inst W,A,B]
node tools/playtest/scenarios/landsraad-prompt.mjs api   --landsraad <plugins worktree> [--inst W,A,B] [--with-local]
```

`--landsraad` takes a melange-plugins worktree or the plugin's `mod` folder; the scenario makes the test copy itself
(below). `--inst` lists solo instances to try in turn while W is busy; `--wait-min` bounds the wait for a lease (30).
`api --with-local` runs the `local` steps first in the same lease and then forces the API backend (one lease for both).
Evidence goes to `--ev <dir>` (or `GTAI_EV`), one folder per part and `--tag`.

- `net` (P1): `Melange.exe --mcp` over stdio with no LLM (initialize, tools/list against Landsraad's manifest plus
  the `test_*` tools, a proposal patch read back through MCP and through the mod); the guest's `propose` and
  `proposal_patch` answer `not-host`; `[AI] ToolMods=""` lists no mod tool; the in-lobby prompt on the host
  (claude-code backend) with Ask, Reject, Refine, Accept (the guest sees the rules) and Undo; an external
  `claude -p` with a throwaway `--mcp-config` (never `claude mcp add`) and the example prompt, the proposal card,
  Accept, equal `hash16` on both; then the match, played with the `test_*` tools on the machine whose turn it is,
  with the active inventory per turn, the turn-start digests of both peers and `pt desync`.
- `local` (W, the Local Game menu): the same in-lobby prompt sequence without a peer.
- `api` (W): tries to hide Claude Code from the game (`Path` without `.local\bin`, `USERPROFILE` set to an empty
  folder for that launch) so that `[AI] Backend=auto` picks the API. On this box that did not work (the game still
  found `%USERPROFILE%\.local\bin\claude.exe`; cause unknown), so the scenario then sets `[AI] Backend=api` live and
  goes on: `[AI] DevApiBase` pointing at a Messages API replay inside the scenario (private builds only), a dummy key
  from the environment (`pt deploy --secret`), then an invalid key against the real API (the `auth` error, no crash).
  It also checks that `ini.get` shows `********`, that no `sk-ant` or `dpapi:` text is in the game's logs, events, a
  `savelogs` export or the evidence, and that the instance ini has no key after the lease ends.
- The test copy: the plugin's `mod` folder with `scenarios/landsraad-dbg.lua` appended to `client/init.lua`, made in
  the evidence folder (never in the plugin). It exposes the panel's namespaces as `LANDSRAAD_DBG` and, while `D.gest`
  is set, claims a small region under the frontend cursor whose click runs `D.onClick`. Text goes in through the text
  box's own handler (`W.textKey(box, {kind = "char"})`, what a `melange.input.char` event does), because automation
  keys never reach a mod's text box; Ask is a posted automation `click` on that region, which is a real click delivered
  to the mod (the gesture `wum.ai.ask` needs) and runs the panel's own Ask. Accept, Reject, Refine and Undo call the
  panel's functions.
- "3 turns" is per team: a weapon delay counts the team's own turns, so with two teams team turn 4 is match turn 7 or 8.
- The `net` and `local` parts run real Claude jobs (about $0.05 to $0.30 each, Opus 5.5) on the user's Claude Code login.

### `lw-spawns-test.mjs` (gt-lw-local-test: worms per team and safe spawns, offline Erg Test)

Every run is a `level.test` Quick Game start with `teams` (1-8 worms each, the core cuts a sum over 16) and `spawns`
(`engine`, the game's own, a baseline; `safe`, the core solver), judged by the va-spawns checker
(`melange-private-wt-lw/testmods/va-spawns`, `SPAWNS.check` on the settled table) and by the solver's report
(`level.test.probe` spawnsReport). A `safe` run passes with the planned counts, 0 invalid worms by the checker and 0
unsolved. Each mode takes a solo lease (`--inst W`, or another free instance), deploys the build with va-probe,
va-spawns, va-kit and foldspace, and writes the lease's verdict; runs go to `<out>/runs.jsonl`. Modes, comma-separated
to share one lease:

- `areas`: the land-bounds area of every installed `Multi.*` base (4 teams of 1, safe: the report also names each
  map's spawn box, AI grid and WORM knots). It picked the cramped maps of the matrix.
- `matrix --maps k1,k2 [--counts ..] [--modes engine,safe] [--seeds 3]`: the counts 2x1, 2x4, 2x5, 2x8, 8/8/8 (plays
  6/5/5), 7/1/8, 4x4, 8/8/8/8 (plays 4/4/4/4) and 8/3/3/2; 2x8 and 8/8/8/8 three times (three logic seeds). A key is a
  base (`Multi.DinerMight`), a pack level (`pack:Multi.foldspace_caldera`) or an Erg project (`project:<slug>`). The 2x8
  and 8/8/8/8 runs take an overview shot (`render.camera` over the worms, `render.shot`).
- `badknot [--rebuild]`: builds the bad-knot Erg level through erg-mcp (a stdio MCP client in the scenario; the
  bundle is `tools/erg-mcp/dist/erg-mcp.mjs`, `tools/erg-mcp/build.ps1` makes it) on DinerMight in Erg's knots by team:
  16 WORM knots with one inside the floor, one 15 over the sea, a coincident pair, one past the land bounds, a 150 drop
  onto a roof and one on the edge of a 1-unit pole. The ground heights come from the game (`landRay`), because Erg's
  own drop sees only voxel frames and DinerMight's floor is not one. Then 2x8 `engine` (the checker flags them),
  `safe` (0 invalid, the levels used) and `safe` with `spawnsDebug.skipPass1` on the over-water slot (the watchdog
  moves it before turn 1, alive and dry 8 s later).
- `drops`: knots 0 to 600 over DinerMight's floor, engine and safe: the health each worm has once it rests.
- `spot --map M --at x,y,z --label L`: three close shots of one point and the entities near it (what a FLOAT stands on).
- `round`: 2x8 DinerMight safe, one full round of turns ended by `level.test.endTurn`, then the checker's sticky codes
  and the probe's deaths (no drown or fall).
- `video`: a 10 s `pt video` of a 2x8 safe spawn, armed on the `[spawns] pass 1` line.
- `table`: the pass table from `runs.jsonl`, no game.

Checker limits seen: `landRay` sees land only. A worm that came down onto a prop (DinerMight's traffic cones, the
meshes of the W3D maps) is a PROP note (va-spawns eddd514), and only a worm that never came down is FLOAT. A `lua.eval`
into the checker sometimes answers with one of its own log lines; the scenario retries it and never takes it as a
verdict. Shot names (`va-<lease>-<inst>-<label>`) are capped at 64 characters, so map tags are cut to 10.

### `lw-landsraad-teams.mjs` (gt-lw-local-real: worms per team through the real Landsraad path, offline on W)

Landsraad 1.1 (`plugins/landsraad` on `landsraad-1.1`) edits `teams` in the rules document, and the match is started by
the game's own Quick Game and Versus screens, so the core's teams hook, the spawn solver and the restore at the VM's
close run the way a player gets them. `node lw-landsraad-teams.mjs A|B|C [--out D]`, one solo lease each (W, deploy:
landsraad test copy, va-spawns, va-probe; B adds kanly and sandtide from the Steam Mods folder), every check a
`pt verdict --check`:

- `A`: a vanilla Quick 4x4 first (rules off: the scheme fnv is the baseline); F8 (the real key), Ctrl+Tab to the Teams
  tab, All teams 8 by the stepper's own `ST.TEAMS.setAll` calls, the preview text, docshots; the Landsraad MCP
  (`landsraad_validate` 8 ok and 9 refused with `teams.worms` range, `landsraad_proposal_set`, `landsraad_propose`);
  Versus with 2 humans (8/8: checker, `spawns.report`, the `[rules] applied` and `[teams]` lines); the pause menu's Quit;
  then the Versus screen's Team Settings popup (Worms x4, no new assert, the `[teams] restored` line); Quick Game with 4
  teams and 8 each (cut to 4/4/4/4); Versus with per-team 8 and 2; rules off, Quick 4x4 again (same scheme fnv, no
  `[teams]` line).
- `B`: Versus with 1 human and 3 CPU teams, 8/3/3/2 (the rotation is polled until each CPU team has had a turn in play;
  the human's turns are ended with `pt turn end --via match`); a preset with teams saved, `TEAMS.reset`, loaded, deleted
  (only the scenario's own `lw-gtb-teams`); mode switches and every built-in preset keep `doc.teams`.
- `C`: Wormsign. A Quick Game with 2 players and 8 each is recorded (2000 ticks on disk), left by the pause menu, the
  recording is armed (`wormsign.replay arm`) and the same Quick Game started: the replay applies the rules from the
  recording, the `spawns.report` digest and the teams fnv equal the recording's, and it compares clean. A Versus
  recording cannot be replayed: the core refuses a setup that differs ("level: recorded Multi.ARABIAN ... Start a Quick
  Game from the main menu").

Traps: the open Landsraad panel swallows the automation keys (close it before any key route); the quit route and the
back-out of the Deathmatch screen are key lists (ESC, DOWN x4 RETURN, DOWN RETURN; popup ESC, ESC, DOWN RETURN, ESC);
`pt lua` returns the decoded value of a `wum.json.encode` result, not a string.

### `lw-modes.mjs` (gt-lw-modes: worms per team in Survivor, Sandtide, Kanly and the Erg spawn modes, offline on W)

2x8 (or 8/8/8/8, which the core cuts to 4/4/4/4) in spawns `engine` and `safe` for each phase. `node lw-modes.mjs
<phase>[,<phase>...] [--modes engine,safe] [--out D]`. Each plugin set gets its own solo lease (W; va-spawns and va-probe,
plus the released plugins from the Steam Mods folder). Every run is judged by the va-spawns checker on the settled
table, by `spawns.report` (safe only: an engine match keeps an earlier match's report, so it is not read), by the
`[rules]`/`[teams]`/`[spawns]` lines, by a scan of Melange.log for Lua errors, and by one round of turns (every active
worm has one turn, ended through the match console or `level.test.endTurn`) in which no worm loses health.

- `survivor`: the rules document's `teams {worms 8}` with Local Game > Versus > Survivor (the game type popup's fifth
  entry; the landscape comes from the save) and 2 human teams. The strict `Survivor` script list runs its own
  Initialise: the set-up wrap must log two "a team was set up with 8 worms" lines, the table holds 16 worms (4 named
  "... II"), and the match VM's `Survivor.WormsLeft00/01` read 8. Survivor keeps one worm a team active (slots 0 and 8),
  so the checker's problems are judged on those. The 14 reserves hang inactive until Survivor respawns them, which uses
  the engine's random spawn and is not covered by the solver.
- `sandtide`, `kanly`: the released plugins' modes through the rules document (`sandtide/sandworms`, `kanly/kanly`, with
  RoundTime raised to 30 minutes so no water rises), started with Quick Game > 2 Players. Sandtide must log "sim loaded;
  settings from rules:<hash16>" and "game style FETXT.Scheme.Sandworms - the Sandworms rules are on".
- `ergbuild`: collects 16 spots on Diner Might where worms stood on land, at least 45 apart, from base 2x8 safe Tests.
  With erg-mcp it builds `lwknots16` (knots by team, `place_spawn_knots {mode: "teams"}`: the west eight on WORM0-3 and
  WORM8-11, the east eight on WORM4-7 and WORM12-15) and `lwareas4` (4 areas of 4 knots, `mode: "areas"`).
  erg-mcp's own spawn warnings ("inside solid", "no ground") are wrong on a base map's non-voxel floor and are ignored.
- `knots`: an Erg Test of lwknots16 with 2x8. The compiled chunk (`Melange/erg/test/ergtest_lwknots16.lub`) has
  `ergSpare`. Each worm's nearest knot must be its own: team 0 on WORM0-3 and WORM8-11, team 1 on WORM4-7 and WORM12-15.
- `areas`: an Erg Test of lwareas4 with 8/8/8/8. It needs the `[erg] test: ... exceed the 16-worm cap: 4/4/4/4 play`
  line and the `[levels] spawn areas: seed .., 4 teams -> areas [..]` line, and each team's worms must stand on the
  dealt area's knots in order.
- `table`: the newest run of each label from `<out>/runs.jsonl` (no game).

Turn ends through the match console (`SendMessage('Timer.TurnTimedOut')` from the main thread) each log 13 engine
`DeterminismChecker` ASSERTs. They come from the harness, not from the teams feature.

### `lw-net-pair.mjs` (gt-lw-net-pair: worms per team on a LocalNet pair)

`node lw-net-pair.mjs <run> [--out D]`, one pair lease per run (P1 or P2; build dist-va-lw-019, the Landsraad 1.1 test
copy on the host, va-spawns, va-probe and va-kit, `--exempt va-spawns,va-probe,landsraad`, a clean `Rules.Dir` per run,
`M6Test.Enabled=1` and `LuaConsole.MatchConsoleOnline=1`). The map is picked on the host before it creates the match:
`m6t.post2 WXMsg.SetDataResource WXD.Level.LastPlayed Multi.<map>` (the network mode makes the last-played level its
current one when the host enters Create Match); both peers' `WXD.Level.Current` and the match's level are read back.

- `diner`: 2x8 on Multi.DinerMight with the lobby checks: the host's edit in the lobby (All teams 7), the joiner's toast
  within 2 s of the host's publish line, the joiner's Teams tab read-only with the host's counts (docshot `lw-gtC-peer`)
  and an edit refused, then the host's last edit (7 to 8) right before its Start, which must hold until the joiner
  re-acks.
- `cramp`: 8/3 on Multi.CrateEscape (the smallest map by land area), the joiner's LocalNet name changed to "Atreides".
- `caldera`, `safe4`: 2x8 on Multi.foldspace_caldera and 2x4 safe on Diner Might, set at the main menu, then
  `pt flow localnet --launched`.
- `ls10`: the joiner on Landsraad 1.0.0 (the released folder, `git archive origin/main plugins/landsraad/mod`): its
  toasts carry the raw keys ("Host changed worms.2: 8 to 6"), and its log has no Lua error from Landsraad. Then the host
  removes `teams` and the match plays 2x4 with rules but no teams.
- `old`: the joiner on Melange 0.18 (melange-wt-018/dist-va-gate3) and Landsraad 1.0.0: with teams the host's start is
  held ("JoinB can't use these rules (unknown_field)"); once the host removes teams, the held start goes ahead.

In each match: the va-spawns checker on both peers (the settled table, the planned counts, 0 problems),
`SPAWNS.table()` equal on both peers, `spawns.report` digests equal with 0 unsolved, `mlg.rules.applied` equal on
both peers (4 fields, written after pass 1, with teams; the 0.18 3-field form without), the host's applied check ok
with no mismatch, GameInitData's `Tn_NumOfWorms` per team index, 4 fired turns (`turn select --via kit`, `turn fire
--via press` on the active machine), and `pt desync --turns 3`.

The online start order is the game's deal, not the lobby's name order: HostA was team 1 in five of eight matches
against JoinB, and JoinB in three. The Teams rows therefore say "Team n" and name nobody (Landsraad 1.1 e64bec8).

### `lw-net-quad.mjs` (gt-lw-net-quad: worms per team on a 3- and 4-peer LocalNet match)

`node lw-net-quad.mjs quad|tri [--out D]`, one exclusive A+B+C+D lease per run, taken by `scenarios/lease-quad.mjs`
(the script calls it again with the holds it hands back on a timeout). The deploy is the pair one plus
`LocalNet.BasePort=47700`, `LocalNet.MemberLobbyData=1` and `LocalNet.PeerTimeoutMs=30000` on every peer. A creates the
match with Max Players 4 (the `host4` key route from holo-queue.mjs; `pt flow net-host` makes Max Players 2), and the
joiners use `pt flow net-join` one at a time. The host's Landsraad test copy sets All teams to 8, which is over the
16-worm cap for 3 or 4 teams, so the core cuts it down and never holds the start for it.

- `quad`: 4 peers, 8/8/8/8 cut to 4/4/4/4. Spawn checks only.
- `tri`: 3 peers (D is not launched), 8/8/8 cut to 6/5/5. The spawn checks, then 4 fired turns and `pt desync --peers
  A,B` and `A,C`.

Checks: every member agreed on the published hash; `wum.rules.teamPlan` says clamped; the Landsraad preview on every
peer reads "With n teams: 6/5/5 (asked 8/8/8) - the game holds 16 worms."; the joiners' Teams tab is read-only with the
host's 8s; docshots of the host's and the last joiner's Teams tab. In the match: the va-spawns checker on every peer,
`SPAWNS.table()` equal to the host's on every joiner, `spawns.report` digests equal with 0 unsolved, the `[teams] n
teams: requested 8/8/8 -> 6/5/5 (16-worm cap)` line on every peer, `mlg.rules.applied` equal (4 fields, after pass 1),
the host's applied check ok for every member, and the team order and GameInitData `Tn_NumOfWorms` the same on every
peer. GameInitData is read in the match VM, which runs Lua 5.0 (no `#` operator).

Every `lw-*.mjs` scenario also takes `--agent <id>` (the lease's agent name) and `--rules <name>` (the run's rules
folder becomes `Melange/rules-lw-<name>...`, so a gate run starts from a clean draft without moving the Erg projects).
On Melange 0.20 they also take `--spawns <va-spawns folder>` (the 32-slot checker,
`melange-private-wt-w32/testmods/va-spawns`, reads 16-slot matches the same way). `lw-landsraad-teams.mjs` takes
`--shots <label prefix>` and reads Landsraad's `TEAMS.cap32()`: with Landsraad 1.2 on a 32-slot core, All teams 8 is
`{worms 8, spawns safe, slots 32}`, the preview reads "8/8/8/8 - 32 worms" and the 4-team Quick Game plays 8/8/8/8 in
32-mode (checked with `teams.w32`); with Landsraad 1.1 the 0.19 expectations hold. `lw-net-quad.mjs` expects the
16-worm cut, so on 0.20 it runs with Landsraad 1.1 (`w32-net-quad.mjs` is the Landsraad 1.2 quad). `lw-net-pair.mjs
old` needs `<out>/../ls100`: `git archive origin/main plugins/landsraad/mod | tar -x -C <out>/../ls100`.

### `w32-*.mjs` (Melange 0.20: 32 worms, 4 teams x 8)

The 32-worm scenarios drive an Erg Test Quick Game (`level.test`, human teams, `slots: 32` for 32 worms) on
Multi.DinerMight from one solo lease on W, with va-probe, va-spawns (the 32-slot checker, `melange-private-wt-w32`) and
va-kit. Their default build is the integration build `melange-wt-020/dist-va-w32` (`pt build --out va-w32`); `--build`
takes another. The layer's state comes from the automation verb `teams.w32` (`[w32] status {...}`: ready, mode, active,
actors, budgets); every run counts the new `ASSERT` lines and fails on `kMaxWorms`, `m_nFreeActorListIndex` or
`CommentService`. Each writes `<out>/<tag>.json` and `progress-<tag>.log`. What each found is in docs/w32-re.md.

| Scenario | Phases | Proves |
|---|---|---|
| `w32-merge.mjs` | `smoke` | the integration smoke: 8/8/8/8 `slots: 32` starts with 32 active worms, mode 32 and 0 invalid spawns; quit: mode 16; then 4/4/4/4 without `slots` plays in mode 16 |
| `w32-engine.mjs` | `a`, `b`, `c` | (a) 8/8/8/8 rotation: every slot 0..31 gets a turn, shots of slots 16+; (b) 4/4/4/4 without `slots` (the 16-slot identity, `--build` a 0.19 dist or `--worms32 0` for the baselines); (c) 2x8 in 32-mode |
| `w32-actors.mjs` | `a`, `b`, `c`, `compare` | the 125-id actor table: the id stream against the vanilla allocator model (a, with `[Teams] W32ActorLog=1`), 8/8/8/8 under heavy fire (b: mines, cluster, air strike; also the budgets checks), the 4/4/4/4 control (c) |
| `w32-budgets.mjs` | `rec`, `replay` | a 0.19 recording (`melange-wt-019/dist-va-lw-019`) replayed tick for tick on the 0.20 build |
| `w32-entities.mjs` | step commands (`lease`, `give`, `place`, `fire`, `watch`, `release`, ...) | poison, the sentry gun and Bubble Trouble with worms in slots 16+ (`[Teams] W32Trace=1`) |
| `w32-spike.mjs` | `A`, `B`, `C`, `D` | the spike's evidence on the scratch probe build (not a regression test) |
| `w32-local.mjs` | `calib`, `rotation`, `stress`, `bubble`, `masskill`, `mixed`, `rec`, `refuse`, `perf`, `listing` (comma-separated share a lease); `rounds` and `results` only with `--mayEnd` | the offline game test (gt-w32-local): checker controls on slots 16+, a 34-turn 4x8 rotation, weapons stress with pools and address space (`--counts 4,4,4,4` for the control), Bubble Trouble from slot 16+, 21 kills in one turn, mixed counts, Wormsign record/replay (`--recQuit menu`) and the 0.19 refusal (`--build` the 0.19 dist), busy ms at 16 and 32 |
| `w32-modes.mjs` | `cramped`, `mines`, `ergspots`, `ergbuild`, `ergknots`, `ergold`, `survivor`, `destruction`, `statue`, `wormpot`, `sandtide`, `kanly`, `loadcheck` (phases of one plugin set share a lease) | the modes and maps game test (gt-w32-modes): cramped maps at 4x8 (engine baseline, safe 0 invalid or a documented L6), a vanilla mine factory fire aimed at a worm 16+, 32-knot Erg levels (knots, teams, bad knots) and Caldera's published 16 knots, Survivor (one worm a team, the respawn into slot 17), MultiplayerDestruction and StatueDefend through the Versus route (random landscapes, which a Test cannot load) with a team eliminated, Wormpot OneShotOneKill / EnergyOrEnemy / SpecialistWorms on all 32, Sandtide 1.1.1's curse and break-out on slots 16+ (a staged teamClockMs 20000 copy), Kanly 4 turns |
| `w32-ai.mjs` | `ai32`, `ai16`, `compare` (each phase its own lease) | the AI game test (gt-w32-ai): Landsraad 1.2 sets all teams to 8 (or 4) through its test copy, the Versus `versus4` route starts 1 human + 3 CPU, the CPU teams fight 3 turns each: the AIParams loop sets every CPU slot (8..31), CPU turns on slots 16..31 move and fire, each turn's thinking time (`[Teams] W32Trace=1`, set by the scenario), no AITurnAction / kMaxWorms assert, checker 0 invalid; `compare` puts the thinking times at 32 and 16 side by side |
| `w32-net-pair.mjs` | `gate`, `eq`, `m32` (each its own pair lease, P1 or P2); `rec`, `replay` (solo leases on W) | the LocalNet pair and 0.19 compatibility test (gt-w32-net-pair): `gate` a 0.20 host's `slots: 32` document is acked `err:unknown_field` by a 0.19 joiner and the start is held, then the host's lower counts (Landsraad drops `slots`) start a 2x4 match; `gate` and `eq` play that 16-slot match both ways (0.20 host + 0.19 joiner, 0.19 host + 0.20 joiner) for 10 fired turns: `pt desync`, applied forms, teams fnv and spawn tables equal; `m32` both 0.20 with a Landsraad 1.1 joiner (no Lua error), 2x8 in 32-mode for 10 fired turns; `rec` records two 0.19 Tests (with and without `teams`), `replay` replays them on 0.20 with `compared == matched` in mode 16. Pass `--b20`, `--b19`, `--ls12`, `--ls11` for other builds and worktrees |
| `w32-net-quad.mjs` | `quad` (one exclusive A+B+C+D lease, `lease-quad.mjs`, 45 min) | the LocalNet quad test (gt-w32-net-quad): the host's Landsraad 1.2 All teams 8 with 4 lobby members writes `slots: 32`; every peer's preview "8/8/8/8 - 32 worms", every member acks, the start is not held; 32-mode with 32 active on all four, checker 0 problems of 32, tables, spawns digests and applied forms equal; 12 fired turns (round 1 = slots 0, 8, 16, 24) by the active machine only, `pt desync` per pair, actors low-water >= 8, no TurnEndValFailed. Multi-round is not run: online matches have one round (docs/w32-re.md) |

The rules for these runs: `--guards on,matchStarted` (add `allowKills` / `allowEnd` / `allowWater` only where a test
needs it), a clean rules folder per run (`--ini Rules.Dir=Melange/rules-w32-<task>-<tag>`), shot labels prefixed
`w32-<task>-`, and the match never reaches its results screen (the lease is released after the last check).

### The 0.21 regression gate (gt-regression)

Run on the release-0.21.0 head after every core merge; a fix to core re-runs it. The 0.20 reference build is `melange-wt-020/dist-va-w32-final`.

- `lw-net-pair.mjs mixed` is N9: a 0.21 host with Landsraad 1.3 (`--build`, `--landsraad`) and a 0.20 joiner with Landsraad 1.2 (`--b20`, `--ls12`), Teams tab with two human teams and 8/5 worms; `ctl` plays the same set-up with both peers on 0.20. Pass: both desync PASS, the document hash is equal (b708a4946cbde51e), the start is not held (the 240 ms publish hold is ignored: the 0.20 control has it too).
- `w32-local.mjs census --counts 4,4,4,4 [--t8check 1] [--mods id=dir,...]` plays a plain 4-team match and keeps the whole Melange.log (`<tag>-census.log`) for the hook census (`hookCensus`/`diffCensus` in mentat-lib.mjs); `--t8check 1` also checks `teams.t8` reports bytesFnv equal to vanillaFnv (the 4-team patch set is the exe's own bytes).
- `w32-local.mjs replay-old --wsr <0.20 recording> --counts 4,4,4,4 --slots 16` replays another build's Wormsign recording (0 divergences; the recording's last tick differs on 0.20 itself).
- Known flaky checks (they fail on 0.20 as well): `sandtide-clock --run net` `water-at-roundtime`, `clock-lines-identical`, `clock-debit-vs-probe` (timing at a turn edge); `w32-net-pair` `fired-turns` and `contentHash`; `lw-net-pair caldera`; the `w32-local` `rec` phase.
- A pair or quad run waits for its lease with the longest lease timeout; `lw-net-quad` and `w32-net-quad` need the Landsraad version their header names (1.1 and 1.2), a newer `--landsraad` gives false FAILs.

### Other 0.21 scenarios

Each file's header has its usage and checks.

- `t8-offline.mjs`: matches of 5 to 8 teams, offline (turn order, HUD, address space).
- `core-nav.mjs`, `core-reads.mjs`: `wum.game.nav()`, and `wum.game.sweep` and the other world reads.
- `calib-stock.mjs`, `calib-profile.mjs`: the game's own CPU levels measured as the reference for Mentat's.
- `re-arsenal.mjs`: every stock panel item used once, recorded.

## Mentat (AI teams)

`scenarios/mentat-lib.mjs` (with `mentat-stats.mjs`) holds what the AI-team tests share; `scenarios/aiwatch.mjs`
generates the test-only `va-aiwatch` client mod, which logs one JSON row per AI turn, measured from effects only. A
field it cannot see on a build is null, with the reason in the row's `nulls`.

- **Leases**: `mentat-lease.mjs solo|pair|trio|quad|inst` waits up to an hour and prints one JSON line. A timeout says
  `retry: true`: wait and try again, it is not a test failure.
- **Bench**: `node mentat-bench.mjs --catalogue <cat.json> --out <dir> --insts 'A|B,W' --build <dist>` plays a catalogue
  with one solo lease per match. Each comma item is one worker; `A|B` takes whichever of the two is free. Run the same
  command again to resume: set-ups marked `done` in `<dir>/done.jsonl` are skipped. Do not list X: the menu route fails
  there (it boots to the title screen).
- **Recordings**: a bench records into the instance's own `Melange\replays-va` folder, with the retention limits raised,
  and moves each file to `runs/<lease>/recordings` with an `index.json`. The user's replay folder is never touched.
- **Collectors**: `hookCensus` / `diffCensus` (installed hooks of a Melange.log) and `addressSpace` /
  `peersAddressSpace` (the free-memory lines).
- **Arsenal matrix** (`scenarios/mentat-arsenal.mjs`, gt-arsenal): `matrix <a,b> [passes]` plays every panel item of
  `docs/re/arsenal.json` at two Mentat levels with forced turns (`MENTAT_TEST.exec{weapon=...}`) on a solo lease until each
  has two effects read from the log (Surrender one; `SKIP=item,...` leaves items out, `SURRK=1` makes the second level's
  team surrender). `analyze <run dirs>` classifies the saved logs again, `bars <run dirs>` gives God's quality bars, and
  `net <tag>` plays 8 turns of each single-item family on a LocalNet pair with both owners, then `pt desync`. A `pt desync`
  `noBundle` FAIL can be a false positive: it matches `desync-*-p<pid>-*.zip` files in the user's replay folder by process id,
  and a pid is reused.
- **Pair runs** (`scenarios/mentat-netpair.mjs`, gt-net-pair): `run <phase> <tag>` plays one LocalNet pair match through Landsraad 1.3's
  roster (the joiner asks, the host approves, or the host adds its own) with Kindjal on, the humans firing one shot a turn
  (`pt turn fire`), then `pt desync`. Phases: `base` (no AI: the frame-time and pause baseline), `n1` (one Mentat, `LEVEL=1..6`),
  `n2` (two allied Mentats, `LEVELS=a,b`), `n3` (the owner's raw posts, keys, mouse and panel during its AI turns, recorded),
  `n10` (n2 with Kanly, Holo and CHOAM on), `n11` (the owner's Mentat silent for its AI turns `FALL=2,5`: the stock clone plays),
  `gate` (`GATE=a|b|c`: a 0.20 joiner, a joiner without Mentat, a joiner with another Mentat version; the start must be held).
  `UNFOCUS=1` puts another window over the owner. `stage` builds the test mod set (the Mentat copy has its range lowered to
  `>=0.20.0`). The test mod `va-frametime` (generated) logs the wall time between frames per phase (`ownai` = a
  turn of an AI team this machine plays) and every frame over 150 ms with its turn; `analyze <dir>` gives frame percentiles,
  the planning-window split of big frames, `[watch]` throttle pauses, `[pilot] lock:` drops, fallback lines and the `melange.turn`
  flags (`mine`, `ai`, `pilot`). Run one pair run at a time: a second game launch on the box stalls the others for seconds.

## Reference runs

The harness smoke (2026-11-26) ran P1, P2 and W at the same time on a release-0.18.0 private build (`va-smoke`),
through `pt` only: two LocalNet pairs and one local quick match, four fired turns each. All three verdicts passed:
`pt desync` PASS on both pairs (diverged=0, about 5800 compared ticks, identical turn-end ticks), every game killed by
the release before any end, and the save, the Documents replays and logs listings and the Documents `oasis_url.txt`
unchanged. Times with five games running: launch to main menu about 85 s, `flow localnet` 170 s, a fired online turn
about 30 s from `turn wait` to the settled next turn, the whole run 335 s.

The old-peer build for 0.17 tests (`va-017`: v0.17.0 plus the private modules, `dist-va-017` in the playtest
worktree, whose source is v0.17.0 plus `tools/playtest`) is deployed to D and reports `Melange 0.17.0 starting`.
Deploy it to D for any "0.17 peer joins a 0.18 host" test.

## Four peers (A, B, C, D on one LocalNet)

`scenarios/holo-queue.mjs` (gt-ho-2) runs a 4-peer LocalNet lobby and match. What it needed beyond a pair:

- **The lease.** `pt lease --inst A,B,C,D` is all or nothing over both pair pools, and on a busy box the pools are
  re-leased within seconds of a release, so it almost never succeeds. `scenarios/lease-quad.mjs` holds each pair as it
  frees (idle, no game), then frees both holds' files and takes the 4-instance lease in the same process.
- **The ini.** Deploy with `--ini LocalNet.BasePort=47700` (C and D otherwise use P2's 47800) and
  `--ini LocalNet.MemberLobbyData=1` (3-4 player lobbies need members' lobby data). `--ini LocalNet.PeerTimeoutMs=30000`
  keeps a peer that stalls for 10-30 s on the loaded box in the lobby instead of being dropped (see below).
- **The host route.** `pt flow net-host` creates a Max Players 2 match (the pair route); a 4-player lobby is Create Match
  with Max Players left at 4 (the screen opens at 4): DOWN x3, RETURN, UP x4, DOWN x4, RETURN. The scenario's `host4`
  checks `LocalNet: created lobby ... max 4`. Joiners use `pt flow net-join` in order (the first joiner inherits the
  lobby when the owner leaves).
- **Judging the match.** `pt desync` compares two peers; `--peers A,X` picks a pair inside a larger lease (run it for
  A-B, A-C and A-D), and `--exempt holo` leaves a plugin whose versions differ on purpose out of the mods check.
- **Traps seen.** Twice the host (A) hung 12-30 s inside Melange's present path while four games decoded a Holo video
  party, then crashed at `WormsMayhem.exe+0x238a6a` (a null read in a Steam lobby callback) after the members' 5 s
  LocalNet timeout made D claim the lobby; dumps are in `testenv\A\Melange\dumps`. A failed `net-boot` team step can
  leave a joiner in Local Game > Quick Game (ESC twice, then `net-boot` again). When the owner of a 4-player lobby
  leaves, the members stay in the lobby under the first joiner (with two players, the joiner's session ends instead);
  a RETURN sent to "dismiss" a dialog that is not there can start a match among the rest.

## Traps

- A Melange.log line carries a thread id padded to 5 characters (`[ 9492]`). Strip the prefix with `G.logMsg`
  (fixed for padded ids), never with a pattern of your own, or two peers' identical lines differ.
- The first turn of an Erg Test Quick Game can run no turn clock at all (`turnMsLeft` 0 from the start, play then
  settle, over after 20 s). Scenarios that measure turn time must not assume every turn ran its TurnTime.
- The main menu, left alone for about a minute, starts a CPU demo match by itself. Act within a minute of boot, or keep
  the demo guard on (leave out `matchStarted` until you start the match).
- One `pt lua` call can take up to about 20 s on a loaded box. Each frame hang of 8 s or more is logged as `HANG`; a
  LocalNet member that stalls for about 15 s times out of the lobby.
- Killing one game of a pair, or pressing ESC at the main menu to "recover" a failed `net-boot`, ends the whole lease.
  Rerun `pt flow net-boot` instead.
- `pt deploy --ini` cannot remove a key, only set it.
- A build that desyncs on LocalNet writes `desync-*.zip` into `Documents\Melange\replays` despite TestIso (0.17, and
  0.18.0 before fix-rules-owner caf3034), which fails the Documents guard of every lease running then. Move your own
  pid-named bundles out. From caf3034 the bundles go to the instance's `Melange\replays-va`.
- A scenario that kills its game (taskkill) to test a relaunch: the guards skip a dead pid, and `pt launch` refuses a
  lease whose teardown has begun or whose guard fired ("is ending"): take a new lease then. A game that still comes up
  during a teardown is killed by it (its pid is in `killed`), never left running as a survivor.
- A build that has a dev media manifest makes the game delete other media pack versions from
  `Documents\Melange\media`. Back up the whole folder before any pack test.
- Instance windows open at their configured position on the second monitor, but some open at (0,0). Proof comes
  from GL readback and window capture, so overlap does not matter.
- `pt lua` hands back the JSON-decoded value of the result, so `tostring(true)` comes back as the boolean `true`, not
  the string `"true"`. Compare with `String(v) === "true"`. gt-ch-1 lost two leases to this bug.
- A mod's hot reload is recorded in the session's `events.jsonl` (`cat: "sandbox"`, `msg: "reloaded"`,
  `data.mod`), not in `Melange.log`.
- Do not grep a scenario log for a bare `ERROR`: CHOAM's SRC table draws the column title "LAST ERROR".
