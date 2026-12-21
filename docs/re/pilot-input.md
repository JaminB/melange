# Playing a human-flagged roster team by posted input (spike-pilot)

Static facts are from WormsMayhem.exe (Steam build). Game facts name their playtest lease; a tick is 20 ms and `t` is the
sim clock ([0x96d030]+0x38). The test module was scratch code and never ships.

| Run | Lease | What | Desync check |
|---|---|---|---|
| f | L-20261207-094806-7d9c | stock fallback on and back, twice; signals | PASS, 23719 ticks compared, 0 diverged |
| e | L-20261207-082252-4396 | input lock, payloads, online hot seat | PASS, 15309 ticks, 0 diverged |
| h | L-20261207-085856-135d | holds across turn ends, future stamps | PASS, 16468 ticks, 0 diverged |
| stale | L-20261207-092827-2c02 | driver posted after the turn end | DESYNC at tick 8699, then the engine aborted |
| W | L-20261207-034223-7a81 | offline: order, hot seat, pause, lock | offline |
| a | L-20261207-010444-b0f5 | first pair: signals, Controls transforms | stopped early, no verdict |

## Verified

### The send window (most important)
- A replicated send reaches the peers only while **byte [0x95cc20]+0x33d is 1**. The turn-start handler 0x709827 sets it
  for a local player and clears it for a remote one; `Net.DisableAllInput` (0x709a3e) clears it. The senders still put
  the message on the local list when it is 0, so a post outside the window **applies on the sender only: a desync**.
- Seen in `stale`: B's own turn sent `Net.DisableAllInput` at t=168090. Its posts up to t=167160 reached A; its
  weapon pick, aim and fire at t=173980..175180 (same turn, still `CurrentPlayerIsLocal`) applied on B only. Wormsign
  flagged tick 8699 (t=173980) and the next validation aborted the match. **`CurrentPlayerIsLocal` is not a sufficient
  gate.**
- The window covers the hot-seat intro, play, retreat and the post-activity wait before `Net.DisableAllInput`. Offline
  there is no window to check (it was not read there).
- A send from a machine that does not own the turn applies there only (run f, forced SigI 7777, t=474400, A only).

### (a) Turn start
- Order, online and offline, all at one t: Turn.Ended, ActivateNextWorm, Activate 0x5aaac0, Timer.StartHotSeatTimer,
  Turn.Started, input groups, RunAILogic, AI.PerformDefaultAITurn, AI.ExecuteActions. `sim.turnStarted` is the next tick.
- The hot seat does **not** wait for a key, offline or online: it times out after 10.0 s and posts HotSeatTimedOut and
  Timer.StartTurn (W: 42750 to 52760).
- `Input.SomeInputFrom` ends it at once (handler 0x50f980). Post it with the string poster 0x5057a0, text "WormMoving".
  Offline: W t=219260. Online, on both peers: run e t=267100 and t=306900. From a machine that does not own the turn the
  game's gate 0x505270 drops it.
- Button posts in the intro do act on the worm but do not end it. In W one intro jump made the worm fall, cost 11 hp and
  ended its turn before play began.

### (b), (k) Every poster a person can reach
- The six InputTranslationService posters (button 0x5056b0, string 0x5057a0, int 0x5058b0, mouse 0x505990, float
  0x505a80, two-float 0x505b70), the panel pick 0x600c30 and the panel opener 0x602ea0 hold every call site of the six
  senders (msg 0x542740, str 0x543130, int 0x5427f0, 2int 0x5428b0, float 0x542970, 2float 0x542a30). Weapon hotkeys have
  no other sender.
- All six posters first call **0x505270**; returning 1 posts nothing. The Controls hooks see the button and mouse posters
  only.
- Run e: key W moved the owner's worm (-1609.0 to -1533.1). With 0x505270 hooked to return 1 for untagged posts it did not
  move and nothing reached either peer; Space, F1, 1, Tab and the panel key were dropped too. Tagged posts passed.

### (c), (j) Signals
- The int and string senders arrive on both peers at the same stamp. Strings of 11, 100, 255, 256, 1000, 4000 and 16000
  characters arrived intact (run a; `stale` again before its desync; 11 and 4000 in f).
- They applied on both peers on the owner's human turn (1111), in its roster team's turn (4242) and in a **stock fallback
  turn** (2222 at t=109180, 4444 at t=314160), all in run f.
- A registered mod message is a valid id for both.

### (d) Controls and pause
- `aimSensitivity` 2.0 doubled a posted AimMouse (dy -40 applied as -80); `aimInvertY` did not touch it (it patches the
  key mapping). A tagged post that skips the 0x505990 hook applied -40. Posts must skip the hook.
- While the game is paused ([svc]+0xe9 = 1) the posters apply **locally only** (0x505410, W t=166440). The sender
  functions still accept messages. A pilot must not post then.
- That byte is a cache. 0x504920 (thiscall(svc)) works it out from the task manager's pause, the network throttle and the
  flow control, and runs only when the window gets a key or the mouse moves (0x507b40) and for a key binding (0x507017).
  A match that starts with nobody at the PC keeps the value from the loading, 1, through its whole first turn. `wum.pilot`
  therefore calls 0x504920 itself when the byte is set and the sim runs.

### (e) Payloads of a human-flagged team
- SpawnPayload 0x585330 uses aim x power when team+0x6e is 0, and AI.LaunchVelocity otherwise.
- Run e, on the injected team: Cluster (4 bomblets), Banana (first stage and bananas) and Kindjal's Buddy Bomb launched
  along the aim; a second Fire set the Buddy Bomb off at t=201780. Launch velocities were equal on both peers and no
  AI.LaunchVelocity message was logged.
- Homing: on the injected team only the refusal was seen. Fire with no target set gives `Weapon.NotClearToFire` and
  spends nothing (run f, t=190080). A homing lock and launch by posts is `re-cursor`'s result, on an ordinary human team.

### (f) The stock fallback
- Run f: team 2 was flipped to the stock AI in its own turns 2 and 4 and back in 3 and 5 of one match. Think start, think
  end, RNG at both, launches and worm positions matched on both peers (t=94430/107400 and 299350/318520), and posted
  control worked again at once. **Lockstep-safe in this two-peer match.**
- The flip was made on entry to Activate **0x5aaac0** (argument not 0, entity not [0x95fb98]): write team+0x6e and +0x74
  through the edit accessor 0x50bff0 and release 0x6a22a0, then, when turning on, call the game's own clone loop
  **0x4b3820**.
- Later is wrong: Activate copies +0x6e into the worm entity's +0x15a, which the walk code 0x5ab3d0 and the AI worm
  commands read. A write at RunAILogic leaves it stale, both ways.
- A stock fallback turn still waits the whole 10 s hot seat.

### (g) What team+0x6e says
- Own turn: `teams()[i].ai` false and `turn().ai` false on both; `turn().mine` true on the owner. Fallback turn: `ai` true
  on both and `mine` **still true on the owner** (run f). CHOAM, Holo, Landsraad and Kanly read these.
- The HUD looked the same in both turns. Code that reads it: gamestate_logic.cpp, sandbox_module.cpp, 0x61b260, 0x585330,
  0x4b3340, 0x5aaac0.

### (h) Holds across a turn end
- Run h: MoveForward held and never released through (1) the timer into another machine's turn, (2) a self-damage end,
  (3) the timer into the same machine's next turn. The next worm stood still each time, and the peers agreed.
- Why: 0x5aaac0 clears the outgoing worm's held bits (entity +0x31..+0x38 &= 0xf8) on every peer.
- The held worm keeps walking until the turn's timer ends.

### (i) Future stamps
- Fire press and release sent together, release stamped 40 ticks ahead, through a 500 ms hitch: applied at exactly
  t=259100 and 259900 on both peers. Frame-timed releases landed up to 2 ticks late without a hitch.
- **Danger:** receivers drop a message older than the latest stamp already received of the same sender type (0x68abfe).
  Run f, after the verdict: a message stamped 489260, then 0.7 s later one stamped 486960. The sender applied both; the
  peer never applied the second. All button posts share one type.

## Inferences
- Driving releases from the sim tick hook, stamped for the next tick, should be as exact through a hitch without the
  drop risk. Not tried.
- Three and four peers behave like two (the send window and flip are per-peer code). `spike-multipeer` tests it.
- Homing from a roster team launches as from any human team: same code path.
- In run a and f a roster team carried its owner's `IsLocal` value, with Skill 0. Other values were not tried.

## What to build
- **core-inject:** `Ti_Skill` = 0; copy `Ti_IsLocal` (and Player) from the owner's own team.
- **core-aiteam:** keep the fallback; hook 0x5aaac0 entry as above; snapshot and restore AIParams. Report `mine = false`
  for roster turns, fallback turns included.
- **core-pilot:**
  - Gate every post **and every signal**, per post: current player local; online also [0x95cc20]+0x33d == 1; not paused
    ([svc]+0xe9 == 0). Queue signals until that holds.
  - No movement, aim or fire before Timer.StartTurn. `ready()` = `Input.SomeInputFrom` "WormMoving" by 0x5057a0.
  - Lock at 0x505270, 0x600c30 and 0x602ea0, with a tag that also skips the Controls hooks.
  - Signals: the **string sender**, a registered id, in any turn this machine owns (human, roster or fallback) while the
    window is open. The int sender works equally for a bare flag such as PilotAlive.
  - Release holds before the turn ends; none is needed after it. Future stamps only for a press and release sent
    together, with no other button post until the release's stamp has passed.


## The stale pause flag (fix-first-turn, 2026-12-18)

**Verified in game (harness build 0.20.0 + the same engine).** In a match's first turn, with nobody touching the game, `wum.pilot`
answered `"paused"` for the whole turn (100 s; the turn timer then ended it with 0 inputs, and the stock fallback played that
team's next turn). The test verb `cpu.alive` answered `paused` from `[svc]+0xe9` alone; the sim clock ran and TM+0x3c was 0.
One injected key (or a physical mouse move) cleared it at once.

**Static (WormsMayhem.exe).** `[svc]+0xe9` is a cache, written only by `0x504920(svc)`:
`flag = [TM]+0x3c` (sim paused); if `0x7063f5()` (a net-session byte) then `flag = 0`; then `flag = 1` when `[0x95cad8]+0x28 != 0`
or `[0x95a298]+0x15a & 1`. Its only callers are the service's event handlers `0x506fa0` (button/axis events, via 0x507017) and
`0x507b40` (the per-event processor, via 0x507b4c). So the cache is refreshed only when an input event arrives. The loading leaves
it at 1 (the sim was paused), and an untouched first turn never refreshes it.

**Fix.** `pilot.cpp` `RefreshSvcPause()`: when `[svc]+0xe9` is 1 and TM+0x3c is 0, call `0x504920(svc)` (a pure recompute from
the game's own state; a pause menu or popup keeps the flag at 1). Every machine runs it on its own state; it posts nothing.
