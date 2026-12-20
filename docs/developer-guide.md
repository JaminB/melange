# Melange developer guide

How Melange works for mod and module authors: settings, logs, the SDK, and each subsystem. To write your first mod or module, start with [Creating a plugin](creating-plugins.md).

| Topic | Reference |
|---|---|
| Mod manifest (`spice.json`) | [spice.md](spice.md) |
| Lua API (`wum.*`) | [lua-api.md](lua-api.md) |
| Weapon clones | [weapons.md](weapons.md) |
| Oasis web app | [oasis.md](oasis.md) |
| MCP tools | [mcp.md](mcp.md) |
| Match rules (`wum.rules`) | [rules.md](rules.md) |
| Local content importers | [importers.md](importers.md) |
| Replays and desync detection | [wormsign.md](wormsign.md) |
| Map editor (Erg) | [erg.md](erg.md) |
| `xomtool` | [xomtool.md](xomtool.md) |
| Frame capture format | [capture-format.md](capture-format.md) |
| Phone companion: protocol, hosting | [phone-protocol.md](phone-protocol.md), [phone-deploy.md](phone-deploy.md) |
| Look of the phone and desktop apps | [theme.md](theme.md) |
| Playtest harness | [playtest.md](playtest.md) |
| Engine notes: 8 teams, 32 worms, world reads | [teams8-re.md](teams8-re.md), [w32-re.md](w32-re.md), [world-reads-re.md](world-reads-re.md) |
| Engine notes: turn input and every weapon's controls | [re/pilot-input.md](re/pilot-input.md), [re/arsenal.md](re/arsenal.md) and the `hands-*.md` files beside them |
| Engine notes: AI teams in matches of two to four machines | [re/multipeer.md](re/multipeer.md) |

## Configuration

Every module has its own section in `Melange.ini`, and `Enabled=0` turns a module off. Missing keys are added with their default values the first time the game runs.

![The overlay's About/Stats panel, open over a match (the OpenGL vendor/renderer/driver rows are blanked)](images/overlay/main-overlay.png)

| Module | Default | What it does |
|---|---|---|
| `NetTransport` | on | Retransmits any lost packet, and re-acknowledges duplicates so a lost ACK can't stall the peer |
| `NetSession` | on | Resets the match state the game leaves behind, and traces the match lifecycle |
| `Fixes` | on | Fixes crashes in the game itself, one switch each: closing the game after an online or LAN session (`NetServiceExit`) or during or after a match (`AiServiceExit`), and the `/SEPIA` launch option crashing at startup and not tinting the screen (`SepiaSwitch`), joining a host whose game style is one this game lacks (`SchemeCode`), and a level with more than about 540 drawn details crashing at load (`MeshInstances`, the engine's mesh-instance pool, raised from 550 to 2000); build #1077 only |
| `Diagnostics` | on | Crash handler, hang watchdog and minidumps |
| `Overlay` | on | The in-game overlay (`ToggleKey`, `PassthroughKey`) |
| `MouseFix` | off | Menu cursor stutter fix: skips the engine's per-frame cursor re-centre while the frontend cursor is shown (aiming in a match is unchanged), keeps the cursor inside the window (`Clip=1`), and re-syncs the mouse after the overlay releases it. Local input only, nothing to agree with other players; build #1077 only (`Probe=1` logs the gate) |
| `Controls` | on | Mouse look and aim options for mods (`wum.input`) and mouse smoothing ([Controls](#controls)); build #1077 only |
| `EventBus` | on | The engine message bus for modules |
| `Logging` | on | Structured JSONL session logs |
| `LogExport` | on | Log zips: one-click "Export last game's logs" (`Hotkey`) and "Save logs as..." |
| `EngineLog` | on | Copies the engine's own log into `Melange.log` |
| `SteamTrace` | on | Logs Steam lobby, P2P and callback activity |
| `NetTrace` | on | Logs raw Winsock calls |
| `WindowTag` | on | Shows the Melange version in the window title |
| `Display` | on (`Fullscreen=0`) | Borderless fullscreen at the monitor's resolution, switched live with *View > Fullscreen* or `Hotkey` (`Alt+RETURN`), remembered in `Fullscreen` and applied as soon as the game's window is up ([Fullscreen](#fullscreen)); `Melange.exe`'s *Settings › Display* writes it too. Build #1077 only |
| `Game` | off (`LargeAddressAware=0`) | Opt-in 4 GB mode: `Melange.exe` sets the large-address-aware bit of `WormsMayhem.exe` at launch ([Memory (4 GB)](#memory-4-gb)); *Settings › Memory* writes it. Does not affect multiplayer |
| `FrameInterval` | on | Sets the engine frame interval (`IntervalMs=16` is about 60 fps); "Classic timing" (`ClassicTiming=0`) raises the OS timer resolution to 1 ms (`timeBeginPeriod`) for steadier pacing on systems that stutter at the default resolution. Switch it with *Game > Classic timing* in the overlay (checked while on) |
| `SmoothSixty` | on (`On=0`) | "Smooth 60": lifts the engine's frame limiter and uses vsync. Switch it with *Game > Smooth 60* in the overlay (checked while on) |
| `Mirage` | on | Graphics layer core: renderer access, scene stages for mods, mod folders |
| `MirageTrace` | on | OpenGL call statistics (`Mode=count`), frame capture (`CaptureHotkey`), texture dumper, GPU compatibility report |
| `MirageShaders` | on | Shader mods: replacements, patches, live reload, sliders; fixes the game's FXAA on AMD and Intel (`FixFxaa`) |
| `MiragePostFX` | on | Post-processing effects from mods, applied to the world or the whole frame (`ToggleKey` bypasses them) |
| `MirageDraw` | on | Drawing API for modules: world-space lines, boxes, spheres and text, and HUD shapes, text and images |
| `MirageDebug` | off | OpenGL debug context: driver errors and warnings go to the logs and the *Mirage/GL debug* panel |
| `LuaConsole` | on | Overlay Lua REPL (`Ctrl+Shift+F10`, *Lua/Console*) for the client VM and, in a match, the match VM (off online unless `MatchConsoleOnline=1`) |
| `GameState` | on | Read-only game-state readers for Oasis and `wum.game.worms()` (worms, teams, match values, entities); build #1077 only |
| `Levels` | on | Map packs from content mods, Erg Test levels and the online map gate (`Online`, `RandomPool`, `DevWater`); installs nothing until a mod map or a Test level exists; build #1077 only |
| `Schemes` | on | Game styles and team-editor weapon presets from mods' `schemes` and `factoryWeapons` files, written to `Melange\cache\schemes\` and loaded over `DATA.LockedSchemes` and `DATA.LockedWeapons` at the frontend; installs nothing until an enabled mod declares one; build #1077 only |
| `Music` | on | Sudden-death music from mods' `music` MP3s: a bank built under `Melange\cache\music\` and handed to the game by a `CreateFileA` hook; installs the hook at start-up and does nothing until an enabled mod declares music; build #1077 only |
| `Audio` | on | Sound playback for mods (`wum.audio`, client VM only): WAV files from the mod folder mixed through XAudio2 2.9, loaded dynamically and started on the first sound; `Volume=1.0` (master, 0 to 1), `MaxVoices=32`, `Near=150` and `Far=1500` (world units; positional sounds fall off linearly between them). Local presentation only: nothing reaches the simulation, the wire or the handshake; not tried in game yet |
| `Media` | on | Watch-party video for client mods (`wum.media`): YouTube and torrent playback in the separate `holo-media.exe` helper from a media pack that is downloaded once, only when a mod's button is clicked ([The media pack](#the-media-pack), [media-helper.md](media-helper.md)); `AllowDownload=0` blocks every download, `Enabled=0` turns the module off |
| `Spotify` | on | Spotify for client mods (`wum.spotify`): sign in from a mod (built-in app or your own, set up in the game; your browser opens Spotify's page), then the mod lists your library and plays on any of your Spotify Connect devices ([Spotify](#spotify)); nothing happens until a mod's Link button is clicked |
| `PeerBus` | on | Steam P2P channel 6 between copies of the same client mod and the lobby view for mods (`wum.peer`, `wum.lobby`); never the game's own channel |
| `Input` | on (`AllowModInput=1`) | Lets client mods take clicks and typing for their own controls (`wum.input` regions, pointer mode, keyboard focus); the overlay still comes first |
| `Store` | on | The plugin store (*Thumper/Store*, the Oasis Store panel): fetches the list only when you open it ([Plugin store](#plugin-store)) |
| `Oasis` | on | The local web app on 127.0.0.1 ([oasis.md](oasis.md)); nothing listens until you open it |
| `Wormsign` | on | The match's tick clock and a per-tick state hash (`wum.wormsign.tick()`); records a rolling library of recent matches to `Documents\Melange\replays` (last 20 / 200 MB by default, `wum.wormsign.library()`), match replays checked tick by tick (*Wormsign/Replay*); online, it compares the hashes with other Melange players and reports the first tick where they disagree ([wormsign.md](wormsign.md)); build #1077 only |
| `Update` | on (`CheckInGame=1`) | At most once a day, about 10 s after the game starts and off the main thread, asks GitHub for the latest Melange release and shows a toast when it is newer ("it installs the next time you open Melange.exe"). Downloads nothing; the time of the last check is in `Documents\Melange\update-check.json`. `Melange.exe`'s *Settings › Updates › Check for updates automatically* writes `CheckInGame` ([Updates](#updates)) |
| `Rules` | on | Melange 0.18: match rules agreed in the lobby and applied at every match start (game style fields, weapons, mods' match settings; Melange 0.19: worms per team, 1 to 8 each and at most 16 per match, with safe spawns), the host's draft in `Dir` (default `Documents\Melange\rules`) ([rules.md](rules.md)) |
| `NetFeeds` | on | Melange 0.18: public data fetched by core for `client-only` mods that declare `network.sources`, after the player's consent ([Network feeds](#network-feeds)) |
| `AI` | on (`Backend=auto`) | Melange 0.18: the in-game AI prompt (`wum.ai`) on the player's own Claude Code or API key, for the mods in `ToolMods` (default `landsraad`); `Backend=off` turns it off ([mcp.md](mcp.md)). Melange 0.21: the host's paired phone may use it too, `Phone=0` refuses that |
| `T8Hud` | on | Melange 0.21: HUD bars for teams 5 to 8 and an all-teams results overlay; draws nothing in a match of 4 teams or fewer; build #1077 only ([teams8-re.md](teams8-re.md)) |
| `Testing` | off (`Enabled=0`) | Melange 0.18: `Enabled=1` lists the core `test_*` MCP tools for test harnesses ([mcp.md](mcp.md#core-test-tools-testing-enabled1)) |

![The "Smooth 60" item in the overlay's Game menu (captured before 0.4, when it read "Smooth 60 (toggle)"; it now has a check mark while on)](images/overlay/smooth60-menu-item.png)

### Controls

`[Controls]` has `Enabled` (default 1) and `SmoothMouse` (default 1); `Probe=1` logs the invert flags it finds and the raw mouse totals whenever they change.

`SmoothMouse` removes the mouse jitter the game has while aiming and looking. The game re-centres the cursor every frame, and that races with the window's mouse-move messages, so the deltas it computes wobble. With the setting on, Melange reads the mouse with Raw Input instead (relative counts, only while the game window is in front and the overlay is not using the mouse) and hands those counts to the game's own mouse code, scaled by the menu's Sensitivity and with the fraction that rounding would drop carried over to the next event. If Raw Input cannot be registered, or no raw event ever arrives, the game's normal input is used. If the raw counts stop while the game still sees the mouse move (another program took over the registration), Melange logs a warning, falls back to the game's own input and registers again every few seconds; on versions before 0.9.0 set `SmoothMouse=0` if the mouse cannot move the camera. It does not change the menu cursor. The Lua options of `wum.input` (invert, sensitivity, Blimp view) are not part of this setting: [lua-api.md](lua-api.md#wuminput).

Lockstep safety: the module only changes local input on the sending side, before the game builds a mouse message, by editing the invert flag of the game's own control mappings and the two numbers passed to the function that posts the message. Other players and Wormsign recordings receive the final values like any other input, and nothing is touched that the match simulation, the camera data (`TWEAK`), the save file or the receiving side reads, so no setting here can desynchronise a game.

## Logs and bug reports

| Where | What |
|---|---|
| `<game>\Melange\Melange.log` | Plain-text log of the current run (`Melange.prev.log` is the run before) |
| `<game>\Melange\dumps\` | Crash and hang minidumps (`Documents\Melange\dumps\` when the game folder is not writable) |
| `Documents\Melange\logs\<session>\` | Structured session log (`events.jsonl`) |
| `Documents\Melange\replays\desync-*.zip` | Desync bundles: what differed between two players, and at which tick |

To report a bug, export the last game's logs and attach the zip. It takes one click, with no dialog:

- in the game: `Ctrl+Shift+F11` (`[LogExport] Hotkey`), or *File > Export last game's logs* in the overlay;
- with the game closed: *Export last game's logs* on Melange.exe's *Help* page (or under the status cards on *Home*).

The zip goes to the Desktop as `Melange-logs-<YYYYMMDD-HHMMSS>.zip` (`Documents\Melange\exports` when the Desktop is not writable). Windowed, Explorer opens with the zip selected; in fullscreen the game only shows a toast with the path, so it does not lose focus. Melange.exe shows "Saved to Desktop · Show in folder".

"Last game" is one game process: the newest session folder (in the game, the running one), and with it

- every match recording (`wsr-*-p<pid>-*.wsr`) and desync bundle (`desync-*-p<pid>-*.zip`) whose name carries that session's pid, not just the newest. A recording cut off by a crash goes in as far as it reads (redacted like the rest) and is marked `"incomplete": true` in `manifest.json`; one with nothing in it is listed under `absent` with the reason (`empty: the game crashed before the recording was written`);
- the minidumps (from both dump folders) and the engine's XOM/Net logs written during that session (its folder name to its last write, plus 15 minutes);
- `Melange.log` and `Melange.prev.log`, Melange.exe's `launcher.log` and `launcher.1.log` (from `%LOCALAPPDATA%\Melange`);
- the `.ini` files, the mods (`mods/spice.json`: each mod's id, name and version; `thumper-state.json`; the Store's `installed.json`; the `.asi` plugins) and `system.json`. From inside the game it also has the GPU report and the installed modules.

`manifest.json` records which game it is (`game.sessionId`, `game.pid`, its time window) next to the size and SHA-256 of every file. *File > Save logs as...* is still there: a save dialog and the newest `Sessions` (default 3) session folders with the newest bundle and recording, whichever game they came from; in fullscreen it writes to `Documents\Melange\exports`. Both exports, in the game and in Melange.exe, go through the same code (`src/tools/log_export_core.cpp`) and the same redaction: the Windows user and computer names are replaced, and SteamIDs and IP addresses are replaced with a hash that is different in every zip (recordings included). For scripted tests, the automation verbs `savelogs <path.zip>` (Save logs as) and `savelogs-last [<path.zip>]` (the one-click contents; without a path, to the Desktop, without Explorer or a toast) write the zip in the background.

The zip includes a GPU compatibility report (`gpu/compat.txt`): graphics card, driver, OpenGL version and extensions, the Cg shader profiles your card supports, and which shaders and effects loaded or were skipped and why. The overlay panel *Mirage/GPU* shows the same report.

![The Mirage/GPU panel's compatibility report (the GPU/driver rows are blanked)](images/mirage/gpu-report.png)

### Reading a crash in Melange.log

A crash is logged as `==== CRASH: exception <code> at <address>`, the registers and a heuristic call stack (return addresses found on the stack, so a few lines can be stale), then `minidump: <path>`, or `minidump: (failed)` with each folder tried and its Win32 error or `MiniDumpWriteDump` HRESULT. The dump is written by a thread the Diagnostics module starts with the game, not by the crashing thread, and carries a comment stream with the same summary. `[Diagnostics] FullMemoryDumps=1` makes full-memory dumps.

The header says which kind of crash it is:

- `[first fault]`: the exception itself was not handled.
- `[handler fault: raised while an earlier exception was being handled]`: an exception handler crashed, often the game's own while it handled another fault. The fault it was handling follows as `FIRST FAULT ...`, with its own registers and stack; that one is usually the real bug. Melange finds it on the stack (the outer exception's dispatch frame) or in the last few exceptions each thread raised, which a vectored handler keeps (code, address and registers only; it never handles anything).
- `an earlier exception on this thread, N ms before (it was handled; may be unrelated)`: the last exception before the crash, for context.

With a match in progress, the crash also hands the recording's buffered ticks and inputs to its writer and logs `recording: ... on disk: <path>`, so the `.wsr` keeps the match up to the crash (it reads as incomplete). To try the crash path on purpose, set `[Diagnostics] SelfTestCrashAtFrame=<n>`: an access violation at that frame (`SelfTestCrashKind=1`: one inside an exception filter that is handling another, a handler fault). `abort()`, a pure virtual call, an invalid CRT parameter and `std::terminate` end the process with a fast-fail that skips the exception filter, so Melange also catches them (SIGABRT, purecall, invalid-parameter and terminate handlers) and writes the same CRASH line, stack and minidump; try them with `SelfTestCrashKind=2` (`abort()`), `3` (an exception escaping a detached thread, as an unguarded worker would) `4` (a pure virtual call) and `5` (a `std::bad_alloc` thrown out of a frame subscriber: `events::Fire` catches it, logs an `out of memory` ERROR with the address-space state, and the game goes on; the log also gets an `address space:` line at startup, a WARN when the largest free block drops below 128 MB, and the same line in every CRASH report).

## Graphics layer (Mirage)

Mirage lets modules and mods draw inside the game's own frame. `melange/render.h` gives the main camera, window size and frame timing, and runs callbacks at fixed points of the engine's draw list:

| Stage | Where it runs |
|---|---|
| `World` | after the landscape, sea and worms, before particles (the depth buffer holds the world) |
| `WorldLate` | after particles, before worm labels and the HUD |
| `PostWorld` | same point, after the `WorldLate` callbacks: post-processing that leaves labels and HUD alone |
| `Hud` | after the HUD, before the final copy to the screen |
| `Final` | just before the final copy to the screen |

Callbacks run in the main render pass only, with the game's framebuffer bound. Wrap your GL work in `render::PushState()` / `PopState()`. With no stage callbacks or mods asking for one, the scene stages themselves patch nothing and the frame is pixel-identical to the game without Mirage. The GL trace hub is separate and installs its call-counting thunks whenever `[MirageTrace] Mode` is `count` (the default) or `log`; set it to `off` for a frame with no Mirage hooks at all.

| `MirageDraw` demo off | `MirageDraw` demo on |
|---|---|
| ![A worm on a cliff top, no debug drawing](images/draw/draw-demo-off.png) | ![The same scene with a world-space box gizmo, an aim line and a HUD label drawn by the demo](images/draw/draw-demo-on.png) |

![Close-up of the gizmo: the box outline, the axis line and a world-space text label drawn near the worm](images/draw/draw-demo-on-detail.png)

Mods live in `<game>\Mods\<id>\`. When two mods provide the same file, the later folder name wins. `[Mirage] DisabledMods=a,b` switches mods off, and `ModsDir` moves the folder.

### GL trace and frame capture

`MirageTrace` counts every OpenGL call the game and its Cg runtime make. The overlay panel *Mirage/GL* shows calls, draw calls, shader switches and frame time per frame, and the busiest functions. `[MirageTrace] Mode` is `count` (the default: one counter per call), `log` (records every call), or `off` (no hooks at all; switching back needs a restart).

![The Mirage/GL panel: call and draw-call counts, a frame-time graph, and the busiest OpenGL functions](images/mirage/gl-stats.png)

*Capture frame* (or `Ctrl+Shift+F9`) records one frame into `Documents\Melange\captures\*.mcap`: every call with decoded arguments, the GL state, the compiled shaders, the bound textures and the final image. The format is a plain zip, described in [capture-format.md](capture-format.md). *Dump next 50 textures* writes the next textures the game loads to `Documents\Melange\textures\` as PNG. Captures and dumps contain the game's textures, so they stay on your PC and are never part of a logs export.

### GPU timers

`[Mirage] GpuTimers=1` (the default) brackets the swap-to-swap frame and each stage in the table above with a pair of
GPU timestamp queries (only stages with at least one registered callback are timed that frame). The *Mirage/GL*
panel's *GPU timers* section lists them, and `melange::gltrace::GetGpuTime(GpuRegion)` (`melange/gltrace.h`) reads
them from C++; the `gltrace.gpu` console verb logs all six at once. A region reads `n/a` until its first result has
come back from the GPU (the queries are triple-buffered, so that's normally a couple of frames), and again once its
stage has not been timed for 8 frames (no callbacks, so its last value is not shown forever). This is separate
from Post-FX's own per-effect timers (`melange::postfx::EffectInfo::gpuMs`, shown in *Mirage/Post-FX*): these time
Mirage's own stage machinery and mod callbacks, not any one effect.

A timestamp is taken when the GPU reaches it, so a region is GPU wall time: it includes any time the GPU sat idle
waiting for that region's commands. Mirage flushes right after each stage's end timestamp, so a stage is not charged
for whatever the CPU does after it (Frame-event work, log writes, a Lua call, a turn change) while the driver holds the
rest of the frame back; without that, a 0.6 ms PostWorld read 5-10 ms on an idle-ish AMD GPU. The swap region spans
the whole frame and still counts the gaps between the driver's submissions, so on a GPU that is mostly waiting for
the game it shows when the frame finished on the GPU more than how busy the GPU was.

### Shader mods

The game's shaders are the Cg files in `<game>\CG\`. A mod changes them from its `shaders\` folder, without shipping the game's files:

- `shaders\<file>` replaces a whole file, such as `Landscape.cg`, or a file it includes, such as `Fxaa3_9.h`.
- `shaders\<file>.patch` edits the game's file with find/replace blocks. Each `find` block must match exactly once; otherwise the patch is skipped and the error is logged. An optional first line `@@ entry <pattern>` limits the patch to some programs (`*` and `?` wildcards).

  ```
  @@ entry *FragmentMain
  @@ find
  	const float specularPower = 20.0f;
  @@ replace
  	const float specularPower = 40.0f;
  @@ end
  ```
- `shaders\params.ini` turns uniforms into sliders in the overlay's *Mirage/Shaders* panel. A section names the file and the programs, `[Landscape.cg:*FragmentMain]`, and each line is `name=type,default,min,max,label` with the type `float`, `vec2`, `vec3`, `vec4` or `color`. Modules set the same values with `melange::shaders::SetParam`, and add folders of shader files with `AddOverrideRoot`.

![The overlay's Mirage/Shaders panel: profiles, reload/error counts, and the loaded Cg programs per file](images/mirage/shaders-panel.png)

Saving a file reloads the shaders that use it while the game runs. The new source is compiled first: if it has errors, the game keeps the running shader, and the errors go to the log and the panel.

`[MirageShaders] FixFxaa=1` (the default) fixes the game's own FXAA pass (the `/FXAA` launch option), which does not compile on AMD and Intel GPUs. The panel, and *Mirage > Shaders > FXAA* in the overlay menu (checked while on), also switch FXAA on and off while the game runs.

| `FixFxaa` off | `FixFxaa` on |
|---|---|
| ![Jagged, unsmoothed edges with the game's own FXAA pass left broken](images/fxaa/fxaa-fix-off.png) | ![The same frame with FixFxaa=1: edges smoothed](images/fxaa/fxaa-fix-on.png) |

`Mods\mirage-landscape\` is a sample: it adds tunables to the landscape lighting and softens the shadow edges. It is listed in `DisabledMods` by default; remove it from that list to try it. Experimental: a file `shaders\<File>.<Entry>.glsl` replaces one program with GLSL, keeping the Cg parameter names (`GlslReplace=1`, read at start). `Mods\mirage-landscape\extras\` has a GLSL version of the landscape pixel shader. Each GLSL replacement can be switched off at runtime, no restart needed: the *Mirage/Shaders* panel's *GLSL* column checkbox (shown whenever a replacement file exists for that program), or `melange::shaders::SetGlslEnabled(file, entry, on)`. The choice is persisted to `[MirageShaders] GlslDisabled`.

### Texture clarity

`MirageTextures` applies 16x anisotropic filtering, a trilinear minification filter and an optional negative LOD
bias at the engine's own texture uploads. It changes nothing by default (vanilla filtering): a client-only mod asks
for it through its `spice.json`'s `graphics` block,

```json
"graphics": { "anisotropy": 16, "trilinearFilter": true, "lodBias": -0.25 }
```

and `[MirageTextures]` in `Melange.ini` always has the final say over every enabled mod's request:

```ini
[MirageTextures]
Anisotropy=auto   ; auto | an integer 0-16
Trilinear=auto    ; auto | on | off
LodBias=auto      ; auto | a number from -8 to 8
```

`auto` follows the strongest merged request among enabled mods (the highest anisotropy, trilinear if any mod wants
it, the sharpest requested LOD bias), or vanilla if none ask for it. Enabling or disabling a requesting mod applies
at once: every texture seen so far is swept back to the new effective settings. The `mirage.textures` console verb
logs the effective settings, whether the upload hook is installed, and how many textures it has touched. The
`sunstone` plugin ships this layer.

### Texture tags

A GLSL replacement can tell which texture it is drawing with. A client-only mod ships a texture-tag table, declared
in its `spice.json`,

```json
"graphics": { "textureTags": "data/texture-tags.json" }
```

that gives up to 8 numbers per texture (a material class and its parameters, say), keyed by a digest of the
texture's base level (the format and the digest are in [spice.md](spice.md#graphicstexturetags-texture-tags);
`tools/tag_digest.py` computes the same keys from the game's XOM files or from PNGs). A replacement that declares

```glsl
uniform vec4 mg_texTag[2];
```

gets the row of the texture bound on the unit of its `texture0` sampler (the unit `cgGLGetTextureEnum` gives;
without a `texture0`, its first Cg sampler) before each draw, or all zeros when the texture is not in any table, or
no table is loaded. It is sent only when it changes, so it costs nothing on the GPU, and the CPU cost per draw is a
cache compare, or a hash lookup when the texture changes.

`MirageTexTags` installs nothing unless an enabled mod ships a table. With one, it hashes level 0 of every texture
the engine's loader uploads (SHA-256, about 20 ms for 35 MB at level load), keeps GL texture name to tag, follows
`glDeleteTextures` and name reuse, and tracks each unit's 2D binding. A texture uploaded any other way (render
targets, a level re-specified or changed with `glTexSubImage2D`) stays untagged. A texture it never saw uploaded (a
table enabled after the level loaded) is read back once with `glGetTexImage` the first time a replaced program draws
with it (a one-off GPU sync per texture). Tables of several mods merge in load order, the first declaring mod winning a digest;
enabling or disabling a mod reloads them. A table enabled while the game runs works only if the GL hub was already
installed at start (it is whenever a mod's GLSL replacement was): otherwise it needs a restart, and the log says so.

The `tags.stats` console verb logs whether tags are on, the table size, how many live textures were hashed and how
many of them matched a tag, how many draws went out tagged and untagged, how many distinct textures were drawn either
way, and up to 32 textures that were drawn untagged with their size and digest (what a table builder missed).
`tags.stats reset` zeroes the draw counters.

### Shadows

The game renders one shadow map for the whole level, 1024² by default (its own `/SHADOWMAP` cfg option). A
client-only mod asks for a larger one in the same `graphics` block, and `MirageShadows` applies the largest request
among enabled mods:

```json
"graphics": { "shadowMapSize": 2048 }
```

The size is 512, 1024, 2048 or 4096. Nothing changes unless a mod asks for it. `[MirageShadows]` in `Melange.ini`
always has the final say:

```ini
[MirageShadows]
ShadowMapSize=auto   ; auto | vanilla | 512 | 1024 | 2048 | 4096
```

A request known at start is applied before the game creates its shadow map. Enabling or disabling a mod, or a
script's `wum.graphics.setShadowMapSize`, rebuilds the shadow map once on the next frame; going back to no request
restores the game's own size. The `mirage.shadows` console verb logs the effective, vanilla and current sizes.

Filtering is up to the landscape shader. A GLSL replacement (`shaders\Landscape.LandscapeFragmentMain.glsl` and
`Landscape.HeightMapFragmentMain.glsl`) samples `shadowMap` as a `sampler2DShadow` (hardware depth compare with
bilinear filtering) and gets the map size in `shadowSize`. Its own tunables are uniforms with no Cg parameter: declare
them in the mod's `shaders\params.ini` and Melange feeds them the slider values (`float`, `vec2`, `vec3`, `vec4`).
A script changes them with `wum.shaders.setParam`, and pauses or resumes its own replacements with
`wum.shaders.enableGlsl`. A replacement can also read the other stage's Cg parameters by their Cg name: a fragment
replacement that declares `uniform mat4 view;` gets the vertex program's `view` matrix (Cg rows become GLSL columns,
so `view[1].xyz` is the world's up axis in eye space). The `sunstone` plugin uses this for its soft shadows and
lighting.

A name that neither stage has is looked up in the game's other programs and fed from whichever of them the engine
updated last: the water replacement declares `uniform vec3 globalLightDir;` to get the landscape's sun direction.
A replacement may also read the scene as it was just before the program first draws into a colour target in the
frame: `sampler2D mg_depth` (the depth buffer, in [0,1] as stored), `sampler2D mg_scene` (the colour) and
`vec2 mg_nearFar`, with the main camera as `mat4 mg_view` and `mat4 mg_proj` (as in post-FX). The copies are taken
once a frame, at that first draw, and use texture units 14 and 15. `vec2 mg_renderScale` is the scene's size over the
window's (see Supersampling below), for fades that count texels per pixel. `vec4 mg_texTag[2]` is the [texture tag](#texture-tags) of the
texture the program draws with.

A replacement can also sample the mod's own textures. Any other `sampler2D` or `sampler2DArray` it declares, with no
Cg parameter of that name and no `mg_` prefix, gets a texture unit of its own (8 to 13, six per program at most; before
this, such a sampler silently read unit 0, the model's own texture). It reads a neutral 1x1 texture (0.502 in every
channel) until the mod's script binds one:

```lua
local mats = wum.draw.texture("textures/materials.png", {wrap = "repeat", filter = "linear", layers = 8})
wum.shaders.setTexture("FixedFunction.cg", "FFFragmentMainTexLit*", "materials", mats)
```

With `layers = n` the PNG is a vertical strip of `n` equal tiles (layer 0 at the top), loaded as one
`GL_TEXTURE_2D_ARRAY` with a full mip chain per layer; without it, an ordinary 2D texture. Linear textures are
trilinear and get the anisotropy of `[MirageTextures]` (above) when they are bound; `filter = "nearest"` keeps only
the base level, for data tables. Mips average every channel as stored, since alpha is data in such maps. Melange binds
the textures when the program becomes current and again once a frame (post-FX passes may reuse the units). Only the
mod that ships the replacement can set its samplers, and `entry` is a glob. A sampler whose type does not match the
texture (a 2D texture for a `sampler2DArray`) reads the neutral texture, with one warning in the log.

`sampler2DArray` and `texture()` need `#version 130`. The game's vertex programs reach GLSL through Cg's `glslv`
profile, which writes no `#version` line (so GLSL 1.10) and passes everything in `gl_TexCoord[]`. A `#version 130`
fragment replacement links with them because GLSL 1.30 still has the built-in `gl_TexCoord[]` and `gl_FragColor`: the
`sunstone` landscape and water replacements are `#version 130` already, and the lit model replacement
(`FixedFunction.FFFragmentMainTexLit`) with its version raised to 130 and a `sampler2DArray` added compiles and links
with `FFVertexMainTexLitDirectional`, `FFVertexMainTexLitDirectionalSkinned` and `FFVertexMainTexLitPoint`. Keep
reading `gl_TexCoord[n]`; do not declare your own `in` varyings, since the vertex stage does not write them.

A script detects the feature with `if wum.shaders.setTexture then`. On an older Melange that is `nil`, and
`wum.draw.texture` ignores its options table (a clamped 2D texture comes back). There, the extra sampler is left on
unit 0 with `texture0`: a `sampler2D` reads the model's own texture, and a `sampler2DArray` sharing unit 0 with a
`sampler2D` makes every draw of the program fail (GL refuses two sampler types on one unit), so the models vanish.
Either require this Melange in `spice.json` (`"melange": { "range": ">=0.10.0" }`), or have the script pause such a
replacement with `wum.shaders.enableGlsl(file, entry, false)` when `wum.shaders.setTexture` is `nil` (the game's own
program draws instead).

### Supersampling

The game's `/SSAA:<n>` cfg option (2, 4, 8 or 16 samples: 1x2, 2x2, 2x4 or 4x4) has two modes. By default it
renders into multisampled framebuffers at window size, which is multisampling rather than supersampling. With
`/DISABLEHARDWAREAA` it renders the scene at that multiple of the window size and scales it down when it copies the
frame to the screen. Post-FX and the `mg_scene`/`mg_depth` copies work in both modes.

A client-only mod asks for true supersampling from its script, and `MirageSupersample` applies the largest request
among enabled mods:

```lua
wum.graphics.setSupersample(4)   -- 2x2; 2 for 1x2; 0 or nil to drop the request
```

Mods can ask for 2 or 4 samples. The scene targets are rebuilt on the next frame (the game's own switch, the one its
`DEBUG.ChangeSSAA` command uses), FXAA is switched off while it is on, and dropping the request brings back the
game's own `/SSAA` and FXAA settings. Nothing changes unless a mod asks. `[MirageSupersample]` in `Melange.ini` has
the final say:

```ini
[MirageSupersample]
Samples=auto   ; auto | vanilla | off | 2 | 4 | 8 | 16
```

At 2x2 everything in the scene, Mirage's post-FX included, shades four times as many pixels, and every scene-sized
target takes four times the memory: at 1920x1080 the game's own targets grow by about 150 MB, about 350 MB in all
with a full post-FX stack. The `mirage.supersample` console verb logs
the effective request, the engine's factors and the scene size.

### Fullscreen

The `Display` module (`src/render/display.cpp`, pure logic in `src/render/display_logic.h`) gives the game a
borderless fullscreen: *View > Fullscreen* in the overlay (checked while on), `Hotkey` (`Alt+RETURN` by default; `none`
turns it off; it runs from the overlay's hotkey path, so it needs `[Overlay] Enabled=1`), and `Fullscreen=1` under
`[Display]` to start that way. Switching in game writes `Fullscreen`, so the choice holds at the next start.

- **The window.** Melange restyles the game's own window as a popup without a frame (`WS_POPUP`, caption, border and
  system menu off) and sizes it to cover its monitor (`MonitorFromWindow` and `rcMonitor`); leaving restores the saved
  style and rect, or centres it on the monitor's work area when the saved rect is no longer on any monitor. There is
  no display-mode change (`ChangeDisplaySettings`), and the window and GL context stay the same ones: the engine's own
  `XOpenGLRenderManager::ChangeDisplay` (`0x6f6003`) re-creates both, so Melange never calls it. The window is not
  topmost, so `Alt+Tab` works as with any window. The game is DPI-unaware: on a scaled display it sees, and covers, the
  monitor's logical size, and Windows scales the picture up.
- **Native resolution, live.** The engine sets its window viewport once, when it opens the display, and
  `PCPostProcess` caches it (`pp+0x68`) when it builds its scene targets (`CreateTargets` `0x61f190` reads
  `GL_VIEWPORT`, then sizes the scene from it); `Composite` restores that viewport every frame. On the frames after a
  switch, `Display` sets the GL viewport to the new client area and queues the engine's own target rebuild, the switch
  `MirageSupersample` uses (`supersample::RebuildTargets`, `pp+0x78`). 3D, HUD and menus then draw at the new size.
  It checks that the cached viewport took the new size (3 tries), and every 2 s that the borderless window still
  covers its monitor and the viewport still matches.
- **Supersampling.** The rebuild lands on the supersampling Melange wants (a mod's request or `[MirageSupersample]`)
  when the scene, at the new size times its factors, fits the GPU's largest texture; otherwise on the engine's current
  factors, otherwise 1x1, and the log says so. Going back to the window tries the request again.
- **Exclusive fullscreen.** A game started with the stock launcher's `/FS` (in `local.cfg`) changed the display mode
  itself; `Display` sees a captionless window that already covers the monitor and stays off for that session.
  *Settings › Display* in `Melange.exe` removes `/FS` when you turn Melange's fullscreen on.
- **Alt+Enter.** The game has no Alt+Enter of its own (`XomWndProc` leaves `WM_SYSKEYDOWN` to `DefWindowProc`). As a
  hotkey, the key never reaches the game's DirectInput or its window procedure, and the overlay also drops the Alt
  release that follows, so a window with a system menu doesn't go into menu mode.

The `display.fullscreen 0|1|toggle` and `display.info` test verbs switch it and log the window, monitor, viewport and
scene size.

### Post-processing effects

An effect is a folder `<game>\Mods\<id>\postfx\<effect>\` with an `effect.ini` and GLSL fragment shaders. Its id is `<id>/<effect>`. Effects run at one of two stages:

- `PostWorld` changes the world only: worm labels and the HUD are drawn on top afterwards.
- `Final` changes the whole frame, just before the game copies it to the screen. The game's own FXAA and sepia still apply afterwards.

Open the overlay's *Mirage/Post-FX* panel to switch effects on, change their order, drag their parameters and see what each one costs on the GPU. *Split compare* shows the left half of the screen without the effects. `Ctrl+Shift+F8` (`[MiragePostFX] ToggleKey`) or *Mirage > Post-FX > Enabled* in the overlay menu (checked while the effects run) bypasses the whole stack. Your choices are saved in `[MiragePostFX]` in `Melange.ini`. Editing an effect's files while the game runs reloads it. A shader that fails to compile is reported in the panel and the log, and the other effects keep running. So is one that compiles and then draws nothing: a graphics driver can accept a large shader without an error and produce a program that does not draw, so after each compile Melange checks the output of an effect's runs until its last pass has written pixels, and fails the effect if it has written none for three seconds. A warning the driver gives for a shader that compiled is logged too.

![The overlay's Mirage/Post-FX panel: effects listed by stage, with GPU/CPU cost per effect](images/mirage/postfx-panel.png)

```ini
[effect]
title=Bloom
stage=PostWorld          ; PostWorld | Final
order=300                ; lower runs first; ties by id
enabled=0                ; the default until the player changes it

[param.threshold]        ; uniform float p_threshold
type=float               ; float | vec2 | vec3 | color | int | bool
default=0.8
min=0
max=2
label=Threshold
hidden=0                 ; 1 keeps it out of the overlay panel (for values a script sets)

[texture.lut]            ; uniform sampler2D t_lut, a PNG from the effect folder
file=lut.png
filter=linear            ; linear | nearest
wrap=clamp               ; clamp | repeat

[pass.extract]
shader=extract.frag
scale=0.5                ; size relative to the scene
format=rgba16f           ; rgba8 | rgba16f | r8 | rg8
inputs=scene             ; scene, depth, prev, pass.<name>, texture.<name>

[pass.blurh]
shader=blur.frag
defines=HORIZONTAL=1     ; prepended as #define lines
scale=0.5
inputs=prev

[pass.combine]           ; the last pass writes the effect's output at scene size
shader=combine.frag
inputs=scene,pass.blurh
```

Shader rules:

- Fragment shaders only. The file's own `#version` is used, or `#version 120` if there is none. Mirage supplies a full-screen vertex shader that writes `vec2 mg_uv` (0..1, origin bottom-left). Declare it as `varying vec2 mg_uv;` in GLSL 1.20, or `in vec2 mg_uv;` in 1.30 and later.
- Samplers are named after the inputs: `mg_scene`, `mg_depth`, `mg_prev` (the previous pass, or the scene for the first pass), `mg_pass_<name>` and `t_<name>`. Every sampler a shader uses must be listed in that pass's `inputs=`.
- `mg_depth` is the game's depth buffer, in [0,1] as stored.
- Parameters are `uniform <type> p_<name>`. A script sets them with `wum.postfx.setParam`, which is saved to `Melange.ini`, or with `wum.postfx.setTransient`, which is not. Set `hidden=1` on a parameter that only a script drives, so the overlay does not list it. Optional built-in uniforms:
  - `vec4 mg_resolution`: width, height, 1/width and 1/height of this pass's target;
  - `vec4 mg_sceneResolution`: the same for the scene;
  - `vec2 mg_renderScale`: the scene's size over the window's, 2.0 per axis at 2x2 supersampling. Multiply
    pixel-sized radii by it so that an effect looks the same on screen at any supersampling;
  - `float mg_time`, `float mg_frame`;
  - `mat4 mg_proj`, `mat4 mg_invProj`, `mat4 mg_view`: the main camera;
  - `vec2 mg_nearFar`: the near and far clip distances.
- `#include "file"` pastes a file from the effect folder.
- An effect's last pass must write every pixel. Passes do not blend onto their target, so a pixel that is left out (with `discard`, for example) does not keep the scene, and an effect whose last pass writes nothing is failed by the check described above.
- Keep shaders small. GLSL has no real function calls, so a long function used once per slot of a list is expanded that many times, and a program that large can link and then draw nothing on some drivers. Pick the one candidate with a short test per slot and run the long code once.
- Textures are uploaded top row first, so `v = 0` is the top row of the PNG.

C++ modules can add a pass of their own with `postfx::AddCodePass`. It draws a full-screen pass that reads `ctx.srcColor` (and `ctx.srcDepth`) into the framebuffer already bound.

The `mirage-samples` mod in `dist\Mods\` has five example effects, all switched off by default:

| Effect | Stage | What it does |
|---|---|---|
| `smaa` | Final | SMAA 1x anti-aliasing ([iryoku/smaa](https://github.com/iryoku/smaa), MIT). Use it instead of `/FXAA`, not with it. |
| `sharpen` | Final | AMD FidelityFX Contrast Adaptive Sharpening ([FidelityFX-CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS), MIT) |
| `ssao` | PostWorld | Ambient occlusion from the depth buffer |
| `bloom` | PostWorld | Glow around bright areas |
| `tonemap` | PostWorld | A filmic curve plus exposure, contrast, saturation and a colour-grading LUT (`lut.png`) |

| `ssao` off | `ssao` on |
|---|---|
| ![The scene with ambient occlusion off](images/postfx/ssao-off.png) | ![The same scene with SSAO darkening contact shadows](images/postfx/ssao-on.png) |

| `bloom` off | `bloom` on |
|---|---|
| ![The scene with bloom off](images/postfx/bloom-off.png) | ![The same scene with bloom glow around bright areas](images/postfx/bloom-on.png) |

| `tonemap` off | `tonemap` on |
|---|---|
| ![The scene with the filmic tonemap and grade off](images/postfx/tonemap-off.png) | ![The same scene with the tonemap and colour grade applied](images/postfx/tonemap-on.png) |

| `smaa` off | `smaa` on |
|---|---|
| ![The scene with no anti-aliasing](images/postfx/smaa-off.png) | ![The same scene with SMAA anti-aliasing applied](images/postfx/smaa-on.png) |

The SMAA and CAS folders carry their licence files.

## Mods (Thumper)

Thumper discovers mods under `<game>\Mods\<id>\`. A folder with a `spice.json` manifest is a Spice mod
(schema in [spice.md](spice.md), machine-readable as [spice-1.schema.json](spice-1.schema.json));
a folder without one still loads, unchanged, as a client-only mod named after its folder — older
`Mods\` folders with only shaders or post-FX keep working unchanged.

```json
{
  "spiceVersion": 1, "id": "hello-spice", "version": "1.0.0", "name": "Hello Spice",
  "melange": { "range": ">=0.3.0 <0.4.0" }, "kind": "client-only",
  "entry": { "client": "client/init.lua" }
}
```

- **`kind`** is `client-only` (never touches the simulation or the wire) or `content` (adds simulation
  behaviour or engine message names; must match on every peer in an online match).
- **Dependencies, conflicts and load order** come from `dependencies`, `optional`, `conflicts` and
  `loadAfter`, each a mod id with an optional semver range (`weapon-toolkit >=2.0.0 <3.0.0`). A missing
  or version-mismatched dependency blocks the mod and names the fix; a dependency on a blocked mod is
  blocked too ("blocked because X is blocked"); a cycle blocks every mod in it with one shared reason.
  Ties between mods with no ordering edge between them are broken by id, ascending — the same input
  always resolves to the same order.
- **`permissions.unsafe: true`** asks for Deep Desert: raw memory read/write and calling game functions
  from `wum.unsafe` (client VM only). Enabling such a mod opens a consent modal; declining still loads
  the mod, just with `wum.unsafe` raising instead of working. A small "Deep Desert active" marker stays
  on screen, even with the overlay hidden, while any granted unsafe mod is enabled.
- **Client-only mods toggle live.** A content mod's message names are registered once per launch and
  never unregistered, so enabling or disabling one takes effect at the next launch (the Mods page shows
  "restart required" until then). The exception is a pack of maps only, which can change live at the main menu
  (see [Map editor](#map-editor-erg)).
- Choices are saved to `Mods\thumper-state.json` (falling back to `Documents\Melange` if the game folder
  is read-only). The overlay's *Thumper/Mods* panel lists every mod with its state and reason, and
  *Thumper/Deep Desert* lists every grant.
- **Store and local plugins.** A plugin with a record in `Mods\.store\installed.json` (whatever version), or a map
  pack an installed Store importer generated, is a Store plugin; any other is local. The *Thumper/Mods* panel, the
  Oasis Mods panel and Melange.exe's Plugins page list only Store plugins until *Show local plugins* is ticked
  (`showLocal` in `thumper-state.json`, shared by all three), with a hint such as "3 local plugins hidden (1 on)".
  This is display only: a hidden plugin keeps its switch and still loads.
- **Compatibility sweep.** A plugin this Melange can never load (broken `spice.json`, unknown `spiceVersion`,
  malformed or unmet `melange.range`) is moved out of `Mods\` before Thumper's first scan, and by Melange.exe when
  it opens a game folder the game is not running from: a local one to `Mods\.incompatible\<folder>\`, a Store one is
  updated or removed through the Store engine (`store::Reconcile`). Every action is logged (`[compat]`, `[store]`,
  jlog `thumper.quarantine`) and leaves a notice the three pages show until dismissed. Details:
  [spice.md](spice.md#compatibility-sweep). The shared code is `src/store/compat.cpp`; in Melange.exe,
  `launcher::storehost::RequestSweep(version)` (any thread) or `SweepNow(version)` runs it against another version,
  e.g. one an update just installed.

`[Thumper]` keys beyond the ones above: `SweepIncompatible` (`1`; `0` leaves incompatible plugins in place, unloaded).

`dist\Mods\` includes `hello-spice` and `sim-sampler` as disabled samples (`defaultEnabled: false`); a
newly discovered mod without that flag starts enabled.

## The media pack

`wum.media` (Melange 0.12) plays video for client mods such as Holo in a separate 64-bit process, `holo-media.exe`
([media-helper.md](media-helper.md) has the pack, the checks and the protocol). The settings are in `[Media]`:

| Key | Default | |
|---|---|---|
| `Enabled` | 1 | 0 = the module does not start; `wum.media.available()` answers `false, "disabled"` |
| `AllowDownload` | 1 | 0 = never download the media pack or yt-dlp updates |
| `PackUrl` | empty | empty = the pack compiled into `melange.asi`; tests: `file:///...` |
| `MatchDownloadKBps` | 2048 | pack download speed cap during a match |
| `MaxHeight` | 1080 | highest video quality any mod may ask for (360, 480, 720 or 1080) |
| `AudioDelayMs` | 25 | delays the video's sound to line up with the picture on screen |
| `Hwdec` | `auto-copy` | mpv hardware decoding (`auto-copy`, `auto`, `no`) |
| `TorrentCacheMB` | 8192 | disk space for torrent videos (the chosen files of all open torrents) |
| `TorrentUploadKBps` | 1024 | upload cap while a torrent is open |
| `TorrentUPnP`, `TorrentPort` | 0, 0 | 1 = open the torrent port with UPnP / NAT-PMP; port 0 = random |
| `YtDlpUpdate` | 1 | check for a yt-dlp update at most once a day when a YouTube video is opened |
| `HelperLowIntegrity` | 1 | run `holo-media.exe` at Low integrity (it can write only its cache folder) |
| `CacheDir` | empty | empty = `%USERPROFILE%\AppData\LocalLow\Melange\media-cache`; must stay writable at Low integrity |
| `AllowCustomLibmpv`, `CustomLibmpvPath` | 0, empty | 1 = load that library instead of the pack's `libmpv-2.dll`, unchecked (the LGPL's relinking right); logged |
| `AllowHttpRadio` | 1 | 0 = refuse radio streams over plain `http` (many Icecast stations have no `https`); checked by the core and again by the helper (Melange 0.18) |
| `AllowSearch` | 1 | 0 = `wum.media.search` answers `"disabled"` (Melange 0.18) |
| `JamendoClientId` | empty | your Jamendo API client id (8 hex digits) for Jamendo search; empty = Jamendo search answers `"no-key"` (Melange 0.18) |
| `SearchTimeoutMs` | 15000 | the longest one `wum.media.search` waits (1000 to 60000) (Melange 0.18) |

- **Privacy.** Melange itself downloads nothing unless a mod calls `wum.media.install()` within two seconds of a click the
  user made on that mod's own button, which shows the size and the source. The pack and yt-dlp come only from this
  project's GitHub releases over https (GitHub sees your IP address); every file is checked against a size and SHA-256
  compiled into `melange.asi` (yt-dlp: a manifest checked against the maintainers' GPG signature). Nothing about you or
  your game is sent. Playing a YouTube video contacts YouTube (through yt-dlp and mpv), and a torrent contacts its
  trackers and the DHT and, while open, uploads to other peers, so the swarm sees your IP address. Both are limited to
  what the user opens in a mod. Downloaded torrent data lives in the helper's cache folder and is deleted when the
  torrent closes, when the party ends, and at the next start after a crash.
- **Uninstall.** Melange.exe's uninstall does not remove the media pack;
  `uninstall.ps1 -Purge` removes it (`Documents\Melange\media`) with the helper's cache
  (`AppData\LocalLow\Melange\media-cache`); you can also delete those folders by hand.
- **Upgrading the pack (Melange 0.18).** When this build's own pack is not installed but media-v1 is, v1 keeps running
  and `wum.media.pack()` reports `updateAvailable = true`; the install then copies libmpv and deno from the old folder
  (hash-checked) and downloads only the 4 MB helper zip, falling back to the whole pack if they differ
  ([media-helper.md](media-helper.md#upgrading-to-media-v2-helper-protocol-2)). A developer upgrade pack is
  `scripts\make-dev-pack.ps1 -ReuseFrom 1`.
- **Release builds** never contain a developer media manifest: `scripts\release.ps1` fails if
  `build\*\generated\media_dev_manifest.h` exists. `scripts\make-dev-pack.ps1 -Remove` deletes it.

## Spotify

`wum.spotify` (Melange 0.13) lets client mods such as Holo list your Spotify library and play it on any of your Spotify
Connect devices (desktop app, phone, speaker, console, TV, web player); in a Holo watch party every member who linked
Spotify plays the chosen song on their own account. Since Melange 0.14.1 you set it up in the game: the mod's Link button
signs you in on Spotify's own page in your browser, and the game comes back to the front once you are signed in. No ini
editing is needed. The settings are in `[Spotify]`:

| Key | Default | |
|---|---|---|
| `Enabled` | 1 | 0 = the module does not start; `wum.spotify.available()` answers `false, "disabled"` |
| `ClientId` | empty | optional override: the Client ID of your own Spotify app, used when no Client ID was set in the game; empty = the built-in app. Read again at every sign-in, so no restart is needed |
| `RedirectPort` | 8780 | used by your own app: the sign-in's redirect goes to `http://127.0.0.1:<RedirectPort>/callback`, which must match the app's Redirect URI exactly (change both together); 1024..65535. The built-in app uses 8780, 8781 or 8782 |
| `RequestsPerMinute` | 90 | cap on Spotify Web API calls from all mods together (10..600) |
| `ReturnToGame` | 1 | 0 = never bring the game to the front after the sign-in, only flash its taskbar button |

**Which Spotify app signs in.** Melange uses the first of: the Client ID set in the game (kept in
`%LOCALAPPDATA%\Melange\spotify\client.json`), `[Spotify] ClientId`, and the app built into the release. Spotify keeps
new apps in Development mode, where only a few accounts that the app's owner adds by hand (up to 5) may sign in. So the
built-in app is one click for those accounts; for everyone else Spotify refuses the account, Melange reports
`"not-allowlisted"`, and the mod offers to set up your own free app. A sign-in belongs to the app it was made with:
setting another Client ID in the game signs you out.

**Your own Spotify app.** Each user (or one friend for the group) creates a free app once. A mod such as Holo walks you
through it in the game (it opens the dashboard and copies the Redirect URI for you):

1. Go to [developer.spotify.com/dashboard](https://developer.spotify.com/dashboard) and choose **Create app**.
2. Use any name.
3. Set the **Redirect URI** to `http://127.0.0.1:8780/callback` exactly (the port is `[Spotify] RedirectPort`). Spotify
   refuses `localhost`; an IP literal is required.
4. Tick the **Web API**.
5. Copy the **Client ID** and paste it in the mod's setup (or put it in `[Spotify] ClientId`). There is no client
   secret, because Melange uses PKCE.
6. In Development mode, add each friend's Spotify account e-mail under **User Management**. Spotify limits how many
   users a development app may have, and every listener needs to be allowed.

**Built-in app (maintainers).** Release builds carry one Client ID, so the accounts it allows sign in with one click:

1. Create the app in the maintainer's Spotify account at
   [developer.spotify.com/dashboard](https://developer.spotify.com/dashboard), with the Redirect URIs
   `http://127.0.0.1:8780/callback`, `http://127.0.0.1:8781/callback` and `http://127.0.0.1:8782/callback` (Melange
   uses the first free port), and tick the **Web API**.
2. Add up to 5 users (their Spotify account e-mails) under **User Management**. Any other account gets
   `"not-allowlisted"` and sets up its own app.
3. Set the GitHub repository **variable** (not a secret: Client IDs are public, they are in every sign-in URL)
   `SPOTIFY_CLIENT_ID` to the Client ID. The release workflow passes it to CMake as `MELANGE_SPOTIFY_CLIENT_ID`
   (32 letters and digits; anything else fails the configure step). Without it the release builds without a built-in
   app and `scripts\release.ps1` warns.
4. Local builds: `.\build.ps1 -SpotifyClientId <id>`, or set the environment variable `MELANGE_SPOTIFY_CLIENT_ID`.
   An empty value builds without one (developer builds and forks).

Playback needs Spotify Premium and an open Spotify app (desktop, phone, speaker, console or web player) as the device. A
mod can move the playback to any of your devices (`wum.spotify.transfer`). Without Premium a mod can still list the
library, and Holo shows what is playing.

- **Privacy.** Melange contacts `accounts.spotify.com` and `api.spotify.com` only after a click on a mod's Link button,
  or to refresh an already linked account. The refresh token is encrypted with Windows DPAPI for the current user in
  `%LOCALAPPDATA%\Melange\spotify\token.bin`; the access token is kept in memory only, and no token is ever logged.
  Mods never see tokens. A mod sees the library and playback only after the user clicked that mod's own Link button.
  `wum.spotify.disconnect()` removes the file; you can also revoke Melange's access under
  [spotify.com/account/apps](https://www.spotify.com/account/apps/). The browser callback listens on `127.0.0.1` only,
  only during sign-in, for at most 3 minutes, and its page never runs a script or links anywhere.
- **Setup.** `client.json` beside it holds only the Client ID set in the game (not a secret). For a mod's setup, Melange
  writes to the clipboard only a fixed string (the Redirect URI) and reads from it only a Client ID (the mod never sees
  anything else there), each after a click on the mod's button, and opens only Spotify's "create app" page in your
  browser.
- **Music keeps playing.** Melange never pauses Spotify by itself: closing a mod's panel, unloading it and signing out
  all leave the music on.

## Network feeds

`wum.net` (Melange 0.18) lets a client-only mod show live public data (prices, rates, filings, news headlines)
without any network code of its own. Melange core does the fetching: the mod names sources by id in `spice.json`
(`network.sources`, see [spice.md](spice.md#network-public-data-sources)), the player allows it once in a consent
modal, and the mod calls `wum.net.fetch` ([lua-api.md](lua-api.md#wumnet)). The list of sources a mod may declare is
published as [net-sources.json](net-sources.json), generated from `src/netfeed/sources.json` by
`python scripts/gen_net_sources.py` (`--check` fails when the generated files are stale; `netfeed_selftest` checks
the same for `sources_table.h`).

### `[NetFeeds]`

| Key | Default | |
|---|---|---|
| `Enabled` | 1 | 0 = `wum.net` is off: `available()` answers `false, "disabled"` and nothing is fetched |
| `AllowInMatch` | 1 | 0 = requests wait until the match is over (cached answers still arrive) |
| `MatchKBps` | 128 | download pace inside a match, 1..1048576; low-priority requests also wait out this machine's turn |
| `CacheMB` | 64 | size of the disk cache under `%LOCALAPPDATA%\Melange\netcache`, 0..1024 (0 = memory only) |
| `ConvertMsPerFrame` | 1.5 | main-thread time per frame spent decoding answers for mods, 0.1..50 |
| `SecContact` | empty | the contact for the SEC's User-Agent rule; stored as `dpapi:...` and shown as `********`, set it with the mod's Set contact button, not by hand |
| `Allow.<id>` | 1, or 0 for a high-risk source | 0 = turn the source off for every mod; 1 on a high-risk source (for example `yahoo-chart`) turns it on. The consent modal sets it |

Every request goes to the source's one fixed `https` host. There are no redirects, cookies or bodies; the path and each
query value must match the registry's patterns, and the User-Agent is
`Melange/<version> (+https://github.com/JaminB/melange)`, plus the contact for `*.sec.gov` hosts only. Each source has
one rate limit shared by every mod, 429 and 503 answers honour `Retry-After`, and a 403 or 451 rests the source for
10 minutes. Each answer is one `Melange.log` line (never with a key).

### `[NetKeys]`

A few sources take a free API key (Twelve Data, FRED). The player never types it into the ini: the mod's Paste key
button calls `wum.net.pasteKey(source)`, which needs a click on one of the mod's regions. Melange reads the clipboard,
takes the first run of characters that has the shape of that source's key, and stores it as
`[NetKeys] <source>=dpapi:...` (encrypted for the Windows user with DPAPI). `ini.get` and the Oasis settings show it as
`********`, and it never appears in `Melange.log`, a session log or a log export. The mod gets only a hint (the last
four characters); core appends the key to the request itself when it sends it, so no script can read it or send it
anywhere. `wum.net.clearKey(source)` removes it. A key on a source that does not take one is ignored.

The SEC contact works the same way: `wum.net.setContact("sec")` opens Melange's own entry window (the text never
reaches Lua) and stores `[NetFeeds] SecContact` the same encrypted way. Without it `sec-data`, `sec-files` and
`rss-sec` report `needs-contact`.

## Plugin store

The Store installs mods from a curated list, the [melange-plugins](https://github.com/JaminB/melange-plugins)
repository: every plugin there was reviewed in a pull request, its release zip was packed by that repository's own
workflow, and the list pins each zip's SHA-256. Open *Thumper/Store* in the overlay (or the *Store* button on
*Thumper/Mods*), or the **Store** panel in Oasis.

- **Privacy.** The list is fetched from GitHub only when a Store page opens or you press *Refresh*; screenshots only
  when you open a plugin's details; a zip only when you install it. Nothing runs on a timer, and at start-up only one
  thing does: when Melange.exe finds a Store plugin that this Melange cannot load, it fetches the list and the
  version that can (the compatibility sweep, see [Mods (Thumper)](#mods-thumper)). The game never does. Nothing about you or
  your game is sent: the requests are plain HTTPS `GET`s with the user agent `Melange/<version>` and no cookies,
  credentials or query strings. GitHub sees your IP address, as with any download.
- **What an install does.** The zip is downloaded to `Mods\.store\dl\`, its length and SHA-256 must match the list,
  every entry is checked before a byte is written (no absolute or `..` paths, links, device names, hidden files,
  executables, or entries larger than they claim), and it is unpacked into `Mods\.store\stage\`. Its `spice.json`
  must name the same id, version, kind and permissions as the listing (a zip cannot ask for more than its listing
  showed). Only then is the folder moved into `Mods\<id>\` in one rename. Any failure leaves `Mods\` as it was.
- **When changes apply.** Client-only plugins install, update and remove live. A content plugin that is active this
  session is updated or removed at the next launch ("Applies at the next launch"); a new content plugin installs now
  and shows *restart required*, as enabling one does. Installs, updates and removes are refused in a lobby, a network
  game or a match, while a level loads and while an Erg Test runs; browsing and *Refresh* always work.
- **Deep Desert.** A plugin that asks for it says so before anything is downloaded, runs sandboxed until you allow
  it in the overlay's consent prompt, and asks again after every update. Oasis can never grant it.
- **Your data.** Settings (`[Mod.<id>]` in `Melange.ini`), saved data and `Mods\<id>\user\` are kept across
  updates. *Remove* keeps them unless you tick "Also delete its settings and saved data".
- **Older versions and withdrawn ones.** An older version is never installed by itself: *Details > Versions* offers
  *Install this version* with a confirm. A version the list marks as withdrawn is never offered. If a fetched list
  is older than one seen before, updates and installs are disabled until a newer list arrives.
- A mod you put in `Mods\` by hand shows as "Installed manually"; the Store replaces it only after a confirm, and
  never removes it.
- **Plugins that stop loading.** A Store plugin this Melange cannot load is updated to a version that can, or
  removed when the list has none, by the compatibility sweep (see [Mods (Thumper)](#mods-thumper)).

`[Store]` in `Melange.ini`:

| Key | Default | Meaning |
|---|---|---|
| `Enabled` | `1` | `0`: no Store pages, no methods, no network code. |
| `IndexUrl` | the melange-plugins list on GitHub | For testing a list of your own: `https://` or `file:///C:/...` (then zips and screenshots may be `file:///` too). Anything else is refused and the default is used. A custom list shows a yellow "Custom index" line on both pages. |
| `MaxDownloadMB` | `64` | The largest zip the Store downloads (1-256). |
| `ShowIncompatible` | `0` | Also list plugins with no version for this Melange or game build, with the reason. |

The Store keeps its files in `Mods\.store\` (Thumper ignores folders that start with a dot): `installed.json` (what
it installed, by version and hash), the last fetched list for offline display, a screenshot cache, and
`pending.json` for changes waiting for the next launch. Deleting the folder makes every plugin count as manually
installed (and so local, hidden on the Mods pages until *Show local plugins*). To publish a plugin, see the melange-plugins repository's `CONTRIBUTING.md`; `tools/store.py pack` there
builds the exact zip the Store will install, so you can drop it into `Mods\` and test it first.

## Lua scripting

A mod folder can carry a Lua 5.4 script for the client side, named by `entry.client` in its `spice.json`. Melange runs it in the Sandbox: each mod has its own globals, the standard library is limited (no files, no `load`, no `debug`), and a runaway script is stopped by an instruction and memory budget without stopping the game. Scripts reach the game through the `wum` table: engine and mod events, timers, settings, per-mod storage, overlay panels, world and HUD drawing, the camera, and post-FX parameters. When a script file changes, the mod reloads; if the new version fails, the old one keeps running. The full reference is [lua-api.md](lua-api.md).

![The overlay's Lua/Console panel: running wum.game.* calls against the client VM](images/lua/console.png)

Two sample mods in `dist\Mods\` ship switched off:

| Mod | What it shows |
|---|---|
| `hello-spice` | Events, logging, a HUD widget, a world label, an overlay panel with a setting, timers, storage and hot reload |
| `deep-desert-demo` | The Deep Desert permission: with the player's consent it reads the game's build stamp through `wum.unsafe` |

| Before hello-spice loads | After hello-spice runs |
|---|---|
| ![The HUD and world label absent before hello-spice is enabled](images/hello-spice/hud-and-label-off.png) | ![hello-spice's HUD widget and world label shown above the worm](images/hello-spice/hud-and-label-on.png) |

`wum.unsafe` (raw memory reads and writes, native calls) exists only for mods whose manifest asks for it, and raises an error until the player allows it.

## Weapon mods

A `kind: "content"` mod can add up to 3 **weapon clones**: a new, independently named weapon that reuses one of
a handful of vanilla weapons' own code and stats, with its own icon and Lua behaviour. Add a `weapons` array to
`spice.json` (schema: [spice-1.schema.json](spice-1.schema.json)), react to its events with
`wum.sim.weapons` from `entry.sim`, and it shows in the weapon panel with no other wiring. The full field
reference, the base whitelist, the Lua events and what does and doesn't work yet are in
[weapons.md](weapons.md); `dist\Mods\mega-bazooka` (shipped disabled) is a complete example: an
oversized Bazooka with a bigger blast and three extra explosions.

## Schemes and weapon presets

A client-only mod can add game styles and team-editor weapon presets as data: `schemes` and `factoryWeapons` in
`spice.json` list JSON files (formats in [spice.md](spice.md#schemes-and-factoryweapons-game-styles-and-weapon-presets)).
The `Schemes` module (`src/schemes`) rebuilds the game's `DATA.LockedSchemes` and `DATA.LockedWeapons` resources from
`Data\Tweak\LOCAL.XOM`: it copies the object graph reachable from each collective into a bank shaped like the level
registry's (wrapper #1, `XDataBank` #2, then the objects grouped in TYPE-table order), appends a deep copy of the base
scheme or preset per entry with the file's changes, writes it under `Melange\cache\schemes\` and loads it over the
original (`LoadBank`, section 0, overwrite) once the frontend has settled, adding each entry's text as a string
resource. It runs again when the set of enabled mods changes, always from LOCAL, so it is idempotent. Both lists are
client-side: the host's scheme and a team's preset key travel by the vanilla protocol, so peers need nothing. The
builder (`schemes/builder.cpp`) is pure and has an offline test, `schemes_selftest`.

## Sudden-death music

A mod's `music` entries ([spice.md](spice.md#music-sudden-death-music)) replace the sudden-death music. The sound
is `Data\Audio\PC\muSuddenDeath.fsb`, an FSB4 bank with one MPEG sample, which FMOD opens itself with `CreateFileA`
(relative path `data\audio\PC\muSuddenDeath.fsb`) once per match at match load, not at start-up and not when sudden
death starts. The `Music` module (`src/music`) scans each MP3 for its MPEG frames (`music/bank.cpp`), writes one bank
with a single `SuddenDeath` sample made of the tracks' frames in a random order, copying the version, mode, bank ID
and hash bytes from the game's own file, to `Melange\cache\music\suddenDeath.fsb`, and hooks kernel32's `CreateFileA`
(safetyhook inline): a read-only open of a name ending in `\audio\pc\musuddendeath.fsb` is answered with the cache
bank, anything else passes through. The vanilla file is never modified, and with no tracks the cache bank is deleted
so the game gets its own. A match plays the bank as it is when the game opens it, so the bank is rebuilt (new order,
and the last first track is not repeated) at start-up, whenever the enabled mods change, and on the first frontend
settle after every match: one order per match, the next one prepared while the player is in the menus. The scanner,
bank writer, shuffle and path matcher are pure and have an offline test, `music_selftest`.

## Sieve (`xomtool`)

The game's data files (weapon stats, meshes, textures, sound banks) are one container format, `.xom`. Sieve is
Melange's toolchain for it: a portable C++/Python reader-writer library (already used by Melange itself for
weapon field offsets and types) and a command-line tool, `xomtool` (built into `dist/tools/xomtool.exe`), for
unpacking, packing, inspecting, diffing and converting `.xom` files (textures to and from PNG, static meshes to
and from glTF) and building weapon-clone banks. See [xomtool.md](xomtool.md).

## Oasis (web app)

Oasis is a web page for the running game, served by `melange.asi` on `127.0.0.1` only. Open it from the overlay or with `Ctrl+Shift+O`; the link carries a secret token that the page swaps for a session cookie, and nothing listens until then. Its panels show the live log and bus events, run Lua like the overlay console, enable and disable mods, and edit `Melange.ini`. The page can change what the overlay can, with one exception: it can revoke a mod's Deep Desert access but never grant it. Modules add channels, methods and panels through `melange/oasis.h`, and a client mod can do the same with `wum.web` (see [lua-api.md](lua-api.md)). `Melange.exe`, next to `melange.asi`, serves the same app with the game closed (past logs, captures, mods and settings). The user guide, the security model and the protocol are in [oasis.md](oasis.md).

## Map editor (Erg)

Erg is an Oasis panel for building Versus maps from the game's own levels: move spawns, place mines, oil drums,
crates, telepad pairs, triggers and a mine factory, set water and theme, sculpt terrain, paint the surround, write a
level script, and export the result as a mod (a shareable patch, or the full built files for your own machine). A
*Test* button plays your changes, at the time of day you pick, in a private, offline-only copy before you export
anything. The RPC surface (`level.*`, `levels.live`, the `erg` channel and the `/erg/assets/` route) is in
[oasis.md](oasis.md); the user guide, the `spice.json` `levels` array and the exported pack layout are in
[erg.md](erg.md) and [spice.md](spice.md).

- **Level scripts** run in the sim sandbox after every mod's `entry.sim`, only on their own map, with `wum.level`
  (the map's knots, and triggers and crates placed at them) and the `sim.turnStarted` event. The API and the
  determinism rules are in [erg.md](erg.md#level-scripts). `Melange.exe` checks only a script's size and encoding;
  its syntax is checked by the game's Lua 5.0 when the game is running.
- **Live packs:** a mod whose only content is maps can be enabled or disabled at the main menu, offline, without a
  restart (`levels::EnablePackLive`, `levels.live`, the overlay's Mods page). A pack with scripts, weapons, messages,
  client code or file overrides needs a restart, and a live-changed pack plays offline only until the next restart.
- **Formats:** the wire formats are `erg-scene` (the full editable scene, server/browser only) and `erg-patch` (a
  saved or exported edit against a pinned base), each in two versions:
  [erg-scene-1](erg-scene-1.schema.json), [erg-scene-2](erg-scene-2.schema.json),
  [erg-patch-1](erg-patch-1.schema.json) and [erg-patch-2](erg-patch-2.schema.json). v2 adds level objects, a level
  script and a painted surround. A patch is written as v1 unless it uses one of them, so existing v1 projects and
  packs need no migration and stay readable. A build that knows only v1 refuses v2 by its `format`.
- **Survivor copies:** a level with `"survivor": true` is also registered as `Multi.<stem>.S` (type 3, no lock,
  `LevelSection 0`, theme 5, the level's own files and title, scripts `Survivor[,<stem>]`), a pack level for the
  picker, the random pools, the online gate and level scripts alike. Its chunk runs under Survivor because the
  generator wraps `lib_SetupMultiplayerWormsAndTeams` inside `Initialise` (Survivor's list has no `stdvs`, so the
  loader refuses a library function redefined at load); a pack chunk in the pre-M6.2 form is still accepted and
  served from the cache in the new form. At the main menu, every `WXD.Level.LastPlayed{,.Dest,.Stat,.Surv,.Fort}`
  that names an unregistered level is reset to a vanilla one. See [erg.md](erg.md#survivor-copies).
- **Known limits:** no new solid terrain pieces, no blend brushes, and the level script syntax check runs in the game
  only. See [erg.md](erg.md#limits).

## SDK headers

The public SDK headers are in `src/sdk/melange/`:

| Header | Purpose |
|---|---|
| `melange/bus.h` | Subscribe to engine messages by name or id, read their payloads, and register payload decoders |
| `melange/overlay.h` | Add overlay panels, menu items and hotkeys. The *View* menu lists every panel, with a `/` in its title (`"Tools/Grid"`, no blanks around it) making a submenu; `AddToggleMenuItem` adds an item that shows a check mark while its getter returns true |
| `melange/jlog.h` | Write structured records to the session log, and read the in-memory tail |
| `melange/export.h` | Start a "Save logs" export, or write one to a given path |
| `melange/testcmd.h` | Register named text commands for scripted testing |
| `melange/render.h` | Renderer access: camera, window size, frame timing, scene stages, GL state save and restore |
| `melange/gltrace.h` | OpenGL call statistics, frame capture and texture dumps |
| `melange/compat.h` | Report what your module loaded or skipped on this GPU, for the compatibility report |
| `melange/postfx.h` | List, enable, order and tune post-processing effects; add a full-screen pass from C++ |
| `melange/shaders.h` | List the game's shader programs, reload them, set their parameters, add shader folders |
| `melange/graphics.h` | Request a shadow-map size at runtime and read the current one |
| `melange/draw.h` | Draw lines, boxes, spheres, meshes, text and batched textured sprites (billboards and velocity-stretched) in the world, and shapes, text and images on the HUD |
| `melange/gldebug.h` | Whether the debug context is on, its message counts, and debug groups and labels for your GL work |
| `melange/mods.h` | The mod list, load order and enable state (Thumper), and the content identity and lobby handshake used online |
| `melange/lua.h` | Extend the Lua 5.4 client VM from C++: add `wum.*` namespaces, post events to mods, read Sandbox statistics |
| `melange/sim.h` | The simulation side: match tick, C++ tick hooks, deterministic random numbers, pre-checked message sends, mod message names |
| `melange/oasis.h` | Oasis: push data to the web app on channels, add RPC methods and web panels |
| `melange/levels.h` | Map packs and Erg: the registered levels, Test arming and its time of day, the online map gate, and live pack changes |
| `melange/gamestate.h` | Read-only game state: worms, teams, match values, entities, the game's data variables and a guarded raw memory view |

## Sim scripts

A content mod's `entry.sim` runs inside the match's own Lua VM, which is Lua 5.0 with float numbers: no `#` (use `table.getn`), no `%` (use `math.mod`), and integers are exact only up to 2^24. Each mod gets its own environment, so the level script's globals are never changed. The environment has the safe base functions, `math`, `string`, `table` and `wum`:

| Name | Purpose |
|---|---|
| `wum.mod.id`, `wum.mod.version` | The mod's identity |
| `wum.log.debug/info/warn/error(...)` | Log lines tagged with the mod and the simulation tick (`print` is `wum.log.info`) |
| `wum.events.on(name, fn)`, `off(handle)` | The engine messages the match script receives (`GameLogic.Turn.Ended`, `Weapon.Fired`, ...), registered mod messages (`fn(name, value)`), and `"tick"` |
| `wum.sim.after/every(ticks, fn)`, `cancel(handle)` | Timers in simulation ticks (50 per second) |
| `wum.sim.tick()` | Ticks since the match started |
| `wum.sim.turn()`, `wum.sim.round()` | Turns started in this match (the `turn` of `sim.turnStarted`, which is `fn(name, turn, round)`), and the round: it goes up when a team starts a turn it already had in the current round (the game's `CurrentTeamIndex` at the turn's first tick), so a team that is wiped out only shortens the round. Both are 0 before the first turn; when the team index cannot be read every turn counts in round 1. Counted before `sim.turnStarted` runs, on every machine alike |
| `wum.sim.waterSchedule(opts)`, `(false)`, `()` | Raises `Water.Level` at turn starts: `opts` = `step` and `cap` (required), `startTurn` (default 1), `every` (turns, default 1), `from` (the level the first step sets) and `units` (`"world"`, the default, or `"map"`, x20). It only raises and never passes `cap`, steps before the turn's `sim.turnStarted` handlers, and stops at the cap. `()` returns the next turn it steps on and the cap, or `nil`; `(false)` stops it. One per script; bad options raise. See [erg.md](erg.md#level-scripts) |
| `wum.sim.random([m[, n]])`, `randomFloat()` | A random stream per mod, seeded by the match; `math.random` is the same stream |
| `wum.sim.send(name[, v])`, `sendInt/sendFloat/sendString` | Send an engine message; returns `true`, or `nil` and a reason, and never stops the match script |
| `wum.sim.getData(id)`, `setData(id, v)` | Read and write the game's data values, checked the same way |
| `wum.sim.scheme()` | The match's game style: the `Name` of the `GM.SchemeData` container (`FE.Scheme.Standard`, or a mod scheme's `key`, such as `FETXT.Scheme.Sandworms`), read through the match script's `QueryContainer`; or `nil, reason`. A content mod's script runs in every match, so a mode that belongs to one style checks this first |
| `wum.sim.storage` | A table for the mod's own state during the match |
| `wum.sim.weapon(name):get(field)`, `:set(field, v)` | Read and change a weapon's data for this match; `set` works only while the script's top-level chunk runs at match start. Field types: f32, i32, u32, u16, u8, bool and string; a u16 takes 0 to 65535 and a u32 0 to 16777216 (2^24, the most a float32 holds exactly), and a u32 above that is refused (Lua already rounds a literal 16777217 to 16777216, which is accepted); `get` of a u32 above 2^24 returns the nearest float32. u32/u16 sets are unverified in game |
| `wum.sim.weapons.list()`, `.on(event, name, fn)`/`.off(h)`, `.explode(dx, dy, dz)`, `.active()` | Weapon clones: subscribe to a clone's `fire`/`tick`/`impact`/`explosion` events and queue extra explosions. Full reference: [weapons.md](weapons.md) |
| `wum.sim.hash(v, ...)` | Adds numbers, strings, booleans or `nil` to this tick's state hash, for state the mod keeps in locals |
| `wum.sim.setting(key)` | Melange 0.18: the calling mod's **match setting** (declared in `modes[].settings` or `matchSettings` of its `spice.json`): a number, boolean or string by the declared type. It is read from the rules document the match VM was given (the host's agreed rules, identical on every machine), else the declared default, so a mode works unchanged with no rules; a key the mod does not declare returns `nil, "undeclared"`. Integers stay within 2^24. The sim never reads the Melange.ini or a client setting: only what the host decided can change a match |
| `wum.sim.settings()` | Melange 0.18: a table of all the calling mod's match settings, resolved as `setting` does |
| `wum.sim.mode()`, `wum.sim.rulesHash()` | Melange 0.18: the id of the rules mode (`sandtide/sandworms`) and the 16-digit hash of the rules document, or `nil` when no rules are active in this match. Pass `rulesHash()` to `wum.sim.hash` if a script keeps its own state keyed on it |
| `wum.sim.worm(slot)` | A worm by slot (0 to `wum.sim.slots() - 1`: 0 to 15, or 0 to 31 in a 32-slot match), or `nil, "no worm"` when the slot has no container. See [Worms and the anchor](#worms-and-the-anchor) |
| `wum.sim.worms()` | The slots that have a worm container, as a list, then their count |
| `wum.sim.slots()` | The worm slots of this match: `16`, or `32` when the agreed rules say `teams.slots: 32` (Melange 0.20). It is the same on every machine and fixed for the match, so a script may loop `for slot = 0, wum.sim.slots() - 1`. On an older core use `(wum.sim.slots and wum.sim.slots()) or 16` |
| `wum.sim.land()` | The land bounds `minX, minY, minZ, maxX, maxY, maxZ` (`Land.MinBounds` and `Land.MaxBounds`), or `nil, reason` |
| `wum.sim.holdTurn(ticks)`, `releaseTurn()`, `turnHold()` | Delays the next turn start by `ticks` sim ticks (1 to 3000, that is 60 s) on every machine alike; see [The turn-start hold](#the-turn-start-hold) |
| `wum.sim.endTurn()` | Ends the turn in play now, the way its timer running out does, on every machine alike (Melange 0.18); see [Ending the turn](#ending-the-turn) |
| `wum.sim.carve(x, y, z, radius)`, `carveLine(x0, y0, z0, x1, y1, z1, radius[, step])` | Removes land without an explosion (Melange 0.16); see [Carving the land](#carving-the-land) |
| `wum.sim.melee.claim/on/off/held/reach/mode/strike/result/list` | Takes over a vanilla melee weapon's fire input and hits (Melange 0.16); see [Melee weapons](#melee-weapons-wumsimmelee) |
| `wum.sim.hints([mod])` | Melange 0.21: a copy of a content mod's `spice.json` `ai` block (the calling mod's own without an argument), or `nil`; the same on every machine. See [lua-api.md](lua-api.md#wumsimhints) |
| `wum.sim.cpu(team)` | Melange 0.21: the facts of an AI team (level, inputs, idle turns, fallback), equal on every machine. See [lua-api.md](lua-api.md#ai-teams) |
| `wum.sim.note(key, value)` | Melange 0.21: publishes a live fact for client mods (`wum.game.notes`, `melange.note`): latest value per key, at most 1 KB as JSON and 64 keys per mod, `nil` clears. Presentation only: the match, Wormsign and replays are untouched. See [lua-api.md](lua-api.md#wumsimnote) |
| `wum.sim.announce(text[, seconds])` | Shows `text` (at most 160 bytes of UTF-8) centred near the top of the screen for `seconds` (0.5 to 15, default 4), up to three at once (a fourth replaces the oldest); returns `true`. Every machine runs the sim, so every player sees it. It only draws ([SimAnnounce], after the engine's HUD): the match, Wormsign and replays are untouched, so it is safe in deterministic code. Melange 0.14; check `if wum.sim.announce then` |


Every call from the game into a sim script has an instruction budget (`[SimBridge] InstrPerCall`). A callback that fails or runs out of budget three times is switched off. `dist\Mods\sim-sampler` and `dist\Mods\bazooka-plus` are examples (shipped disabled). `dist\Mods\desync-probe`, also disabled, shows how to test a mod's determinism with the desync detector ([wormsign.md](wormsign.md)).

### The turn-start hold

The game's match script starts every turn after the first from one Lua function, `StartTurn()`, which it calls at the
end of the turn-end sequence (`GameLogic.Turn.Ended` -> `TurnEnded()` -> `CheckOneTeamVictory()` -> `StartTurn()`).
`wum.sim.holdTurn(ticks)` arms a hold for the next turn start: when the script next calls `StartTurn`, Melange swallows
the call, sends `GameLogic.RoundTime.Pause` (the engine's own switch for the round clock and `ElapsedRoundTime`; the turn
clock is already stopped between turns) and, `ticks` ticks later, sends `GameLogic.RoundTime.Resume` and runs the
game's `StartTurn`. Everything is driven by the sim's tick, so every machine of an online match starts the next turn at
the same tick, and nothing waits on the camera, an active object or any other per-machine state (the hold does not use
`GameLogic.PauseGame`, which is denied, or the game's own post-explosion camera hold).

- `wum.sim.holdTurn(ticks)` returns `true`, or `nil` and a reason (`"not in a match"`, `"halted"`, `"the match script
  has no StartTurn"`). `ticks` must be a whole number from 1 to 3000 (60 s), the hard cap; anything else raises an
  error. Called while a hold is active, it sets the remaining ticks, and the total from the deferral stays within the
  cap. Call it from a `GameLogic.Turn.Ended` handler to hold the turn start that follows that same turn end, or any
  time before it.
- `wum.sim.releaseTurn()` cancels an armed hold, or ends an active one at the end of the current tick; returns `true`
  when there was one.
- `wum.sim.turnHold()` returns two numbers: the ticks left in the active hold (0 when none) and the ticks armed for the
  next turn start (0 when none). Pass them to `wum.sim.hash` if the mod's logic depends on them.
- The hold state (armed, holding, remaining, total, since, swallowed, holds, paused) is the Wormsign contributor
  `melange.turnhold`, so a hold that diverges between machines is named at the tick it does. The tick hook that
  releases holds is added by the first `holdTurn` of a match and removed at match end: a match without a hold runs
  without it.
- Events: `sim.turnHold` (`fn(name, ticks)`) when the turn start is deferred, `sim.turnHoldEnd` (`fn(name, held)`)
  just before the deferred `StartTurn` runs. A second turn end during a hold (a worm dying while held) is swallowed
  too: one turn starts at the release. When the round ends during the hold, the deferred `StartTurn` is dropped.
- The client gets `melange.turnHold` `{ticks, tick, roundMsLeft}` and `melange.turnHoldEnd` `{ticks, tick,
  roundMsLeft}` (`ticks` = ticks held) through `wum.events`, and C++ modules `melange::sim::GetTurnHold()`.
- Online, the machine whose player's turn just ended sends the engine's `TimeSync(-1)` ("others run till end of
  turn") once more right before its deferred `StartTurn` runs (`SimTurnHoldNet`). The vanilla game sends it at
  `GameLogic.Turn.Ended`, which `Turn.Started` follows at once; across a hold the periodic time-sync of that machine
  would otherwise leave the spectators paused 2 s short of their own deferred turn start while it waits for the new
  player's lead. Verified on LocalNet with camera keys pressed on the spectator during the hold: both machines hold
  and release at the same ticks, Wormsign's hashes agree, no time-sync abort.
- A hold shorter than a spectator's lag (about 5 s) used to freeze the match (0.16): the spectator had already
  received every time-sync of the hold, including that last -1, when its own `Turn.Ended` set its lead to 0, so its
  sim paused for good while the other machine waited at its `Turn.Started`. During a hold, on a machine whose current
  player is not local, `SimTurnHoldNet` now sets a lead of exactly 0 to -1 through the engine's own setter (the value
  the vanilla end-of-turn and surrender paths use), and the spectator runs on to its own deferred turn start.

With Wormsign on, every sim mod's state is part of the per-tick hash, so a mod that computes differently on two machines is caught at the tick it happens, with the mod named. Wormsign hashes the mod's globals and `wum.sim.storage` (three tables deep, in any key order; functions and userdata count by type only), and whatever the mod passes to `wum.sim.hash` in that tick. Locals and upvalues are not visible to it: a mod that keeps its state there can pass it to `wum.sim.hash`.

### Ending the turn

`wum.sim.endTurn()` (Melange 0.18; check `if wum.sim.endTurn then`) ends the turn in play now. In the current tick it
sends `Timer.EndTurn`, which stops the turn clock as a fire press does, and then `Timer.TurnTimedOut`, the turn timer's
own message. The match script then ends the turn exactly as when the timer runs out: the worm is deactivated, the
post-activity settle runs (about 120 ticks, longer while things still move), then `GameLogic.Turn.Ended`, and the next
team's turn starts. Every machine of an online match runs the same sim code, so every machine ends the turn at the
same tick, and the online turn-end check (the active player's validation stamp against each spectator's own turn end)
passes as it does for a timed-out turn.

- Returns `true`, or `nil` and a reason:
  - `"no turn"`: no turn is in play. That is outside a match; during a turn's "Ready?" intro (before
    `Timer.HotSeatTimedOut`) and between turns, holds included; once anything has ended the play phase (`Weapon.Fired`,
    `Timer.TurnTimedOut`, `Timer.RetreatTimedOut`, `Timer.PostActivityTimedOut`, `GameLogic.EndTurn.Immediate`,
    `GameLogic.Turn.Ended`), so also a second call in the same turn; with `ActiveWormIndex` -1; while the turn clock
    stands still after it ran in this turn (the fire press stops it before `Weapon.Fired`, so a shot is being charged
    or launched); and when the clock reads 0 (its own `Timer.TurnTimedOut` is on the way).
  - `"halted"`: the level script is halted.
  - `"in hit"`: inside a `wum.sim.melee` `hit` handler; call it from the next tick.
  - `"unavailable"`: the engine would refuse one of the two messages (nothing is sent then), or `ActiveWormIndex` is
    unreadable.
- Your own `Timer.TurnTimedOut` handlers run as for the timer (in the same tick), so a mod that counts time-outs sees
  this one too. `wum.sim.turn()` does not change until the next turn starts.
- The retreat after a shot is not a live turn: the turn ends by itself when the retreat runs out.
- With a turn-start hold armed in the same tick (`wum.sim.holdTurn(n)` then `wum.sim.endTurn()`), the turn ends at once
  and the next one starts `n` ticks after the turn end swallowed `StartTurn`: the pattern for a cinematic that takes
  the rest of the turn. The turn clock stays stopped through the hold.
- A turn clock that a mod pauses (`GameLogic.TurnTime.Pause`) after it ran reads as a stopped clock, so `endTurn`
  answers `"no turn"` until it runs again. A turn time that never runs (no turn clock at all) is not a stopped clock.
- The calls that ended a turn (their count, and the tick and turn of the last one) are the Wormsign contributor
  `melange.endturn`, so a call that only one machine made is named at its tick. The JSONL log has an `end turn`
  record (`mod`, `turn`, `tick`, `turnMsLeft`) per call, and `Melange.log` a line per call and per refusal (one per turn
  and reason).
- Melange tracks the play phase from the forwarded engine messages (the same on every machine) and reads
  `TurnTimeRemaining` once a tick while a turn is in play.

### Worms and the anchor

`wum.sim.worm(slot)` reads the worm's data container, the simulation's own state (the same bytes Wormsign hashes), so
every machine sees the same values at the same tick. The object is a small table with `slot` whose methods are
shared by every worm table of the match (its metatable, locked: `getmetatable(w)` answers `"worm"`), so a call
allocates one table. Call the methods with `:` (`w:pos()`); `w.pos()` raises:

| Method | Returns |
|---|---|
| `:pos()` | `x, y, z` of the worm's feet (world units, +Y up) |
| `:vel()` | `vx, vy, vz` in world units per millisecond |
| `:alive()` | `true` while the worm is active, has health above 0 and is not dying or drowning (physics states 7 and 8) |
| `:active()` | The container's active flag alone |
| `:team()` | The team slot (0 to 3; up to 7 in a match of more than 4 teams), then the worm's position in its team |
| `:health()` | Health points |
| `:state()` | The physics state: 0 standing, 1 jump, 2 flying, 3 sliding, 4 vaulting, 5 weapon override (rope, jetpack, ...), 6 passive, 7 dying, 8 drowning |
| `:yaw()`, `:weapon()`, `:name()` | The facing angle (radians about +Y), the selected weapon index (`kNames` order, -1 for none), the worm's name |
| `:anchor([on])` | Pins the worm where it stands (`on` defaults to `true`); `false` frees it. Returns `true`, or `nil, "dead"` for a worm that is not alive. A second `anchor(true)` keeps the first pin |
| `:anchored()` | `anchored, pinned`: the flag, and whether the pin is still applied (see below) |
| `:pin()` | `x, y, z` of the pin, or `nil` when not anchored |
| `:kill([opts])` | Kills the worm through the engine's own death (Melange 0.16); see [Scripted kills](#scripted-kills) |
| `:damage(points[, opts])` | Takes health from the worm, never below 1, with the engine's own HUD (Melange 0.18); see [Scripted damage](#scripted-damage) |
| `:moveScale([walk[, jump]])` | Slows the worm's walk and jumps for the rest of the match (Melange 0.18); returns `walk, jump`. See [Move scales](#move-scales) |
| `:aim()` | `pitch, yaw, dx, dy, dz`: the aim pitch (radians, container `+0xd0`, the angle an aimed weapon fires at), the facing angle, and the direction `(sin yaw cos pitch, sin pitch, cos yaw cos pitch)`. The sine and cosine are Melange's own (basic float operations only, not the C runtime's), so the direction is bit-identical on every peer running the same Melange (Melange 0.16; the pitch sign is to be confirmed in game: up is expected to be positive) |

An anchored worm keeps its turns and can turn (A and D rotate it in place), aim, change weapon and fire, but it
cannot walk, jump, backflip, rope, jetpack, parachute or teleport, and explosions damage it without moving it.
Because it is the engine's nailed worm, the weapon panel greys out, for its turns, every weapon whose
`CanBeUsedWhenTailNailed` is false (`WXWeaponPanelLogicEntity` 0x600b50 reads it from the weapon container), and a
greyed cell cannot be picked, so the selection stays on the previous weapon. In the stock data that is the movement
utilities (Ninja Rope, Jet Pack, Parachute, Teleport) and also Armour, Bridge Kit, Red Bull, Baseball Bat, Fire
Punch, Prod, No More Nails, Old Woman, Sheep, Super Sheep, Starburst and Scouser. The fire swallowing below is the
backstop for a movement utility that is still selected when the anchor is set.

Behind the call, Melange reuses the engine's own "nailed" worm (the No More Nails effect: flags `0x30` on the container),
re-asserts it, writes the pin and a zero velocity before and after the worm's own physics step on every machine,
refuses the flying and sliding transitions for it, and swallows its walk, jump, backflip and jetpack inputs and the
fire input of the movement utilities (rope, parachute, jetpack, teleport). Everything it reads is simulation state
and the anchor set only changes from sim-script calls, so the machines stay in step; the anchor set is also a
Wormsign contributor (`melange.wormanchor`). The anchor never protects the worm: it takes normal damage, and the
engine's drowning check reads the pinned position, so once the water rises over it (feet plus
`Worm.Drown.HeightOffset`, 7 units in the stock data) it starts drowning like any other worm. As soon as it dies or
starts drowning the pin is **released** (`anchored()` returns `true, false`) and the engine sinks it. Anchors end
with the match. The `WormAnchor` module (`[WormAnchor] LogInputs=1` logs each swallowed input) holds the hooks;
without it, or on another game build, `worm(slot)` answers `nil, "unavailable"` and `anchor` fails the same way.

**Swallowed presses: `sim.anchorInput`** (Melange 0.18). When the anchor swallows a walk, jump or backflip press of a
pinned worm, or lets one of its fire presses through, the sim mods get the event `sim.anchorInput`,
`fn(name, slot, input, tick)`, through `wum.events.on`:

| Argument | Meaning |
|---|---|
| `slot` | The worm (0 to 15, or 0 to 31 in a 32-slot match). It is always the active worm: the engine sends the worm's inputs only to the worm whose turn it is |
| `input` | `"jump"` (`Input.JumpPressed`), `"backflip"` (`Input.JumpBackPressed`), `"forward"` (`Input.MoveForwardPressed`) or `"back"` (`Input.MoveBackwardPressed`). The Joypad presses `Joypad.Input.JumpPressed`, `MoveForwardPressed` and `MoveBackwardPressed` count too; build #1077 has no Joypad backflip. `"fire"` is a fire press (`Input.FirePressed`, `Input.FireUtilPressed`, `Joypad.Input.FirePressed`, `Joypad.Input.Fire.SecondPressed`) that the anchor passes on to the engine: the worm attacks. It comes at the press, while the engine's `Weapon.Fired` comes only once the weapon is done (after both shots of the Shotgun, for example), so a mod that must know the worm has attacked in this turn listens for it. A fire press of a movement utility is swallowed and raises nothing |
| `tick` | The sim tick the press was swallowed (or passed) at. The handler runs in the anchor's sim tick hook, after the engine's Update, so `wum.sim.tick()` inside it is normally `tick + 1` |

The event is raised only for presses: holding a key does not repeat it. It is not raised for a free worm, nor for a
worm whose pin was released (dying or drowning), nor for the other inputs the anchor swallows (`Input.MoveY`, the
jetpack inputs and the fire of the movement utilities). A `"fire"` comes for every fire press the engine gets, also
one that fires nothing (in the "Ready?" intro, say): check the turn's phase if that matters. The press reaches the worm through the replicated input stream
on every machine at the same tick, live, online and in a replay, so a handler can change the match (start a
`holdTurn`, `anchor(false)`, ...) the same way everywhere. Presses are raised in the order the engine delivered them,
at most 16 between two tick hooks (the rest are dropped with a warning). Once a match has queued one, the presses (the
pending count, the count this match and a fold of every slot, input and tick) are part of the `melange.wormanchor`
hash; before that the contributor hashes the same bytes as in Melange 0.17. An older Melange never raises the event,
so a mod that relies on it asks for Melange 0.18 in its `spice.json` range. With `[WormAnchor] LogInputs=1` each
swallowed input is logged with its tick, and a press that raises the event is marked `sim.anchorInput <input>`.

### Move scales

`w:moveScale(walk, jump)` makes one worm walk slower and jump lower and shorter, from now until the match ends
(Melange 0.18; check `if wum.sim.worm(0) and wum.sim.worm(0).moveScale then`). Each scale is a number from `0.1` to
`1`, kept as whole thousandths (`0.35` is 350/1000), and `1` is the vanilla worm. It returns the scales now in force:

- `w:moveScale()` reads them (`1, 1` for a worm never scaled).
- `w:moveScale(0.35)` sets the walk and keeps the jump; `w:moveScale(nil, 0.6)` sets the jump and keeps the walk.
- `w:moveScale(1, 1)` puts the worm back to vanilla.
- A scale outside `0.1..1`, or a value that is not a number, raises. `nil, "no worm"` when the slot has no worm;
  `nil, "unavailable"` on another game build or without the `WormAnchor` module.

`walk` multiplies the speed the worm walks at (the engine's `Worm.Walk.Speed`): at `0.35` it takes about 2.9 times as
long to cross the same ground. `jump` multiplies the height and the length of every jump, forward flip, backflip and
vertical jump: at `0.6` a jump reaches 60 % of the vanilla apex and lands 60 % as far (the launch speed is multiplied
by the square root of `jump`). Nothing else changes: the engine still follows the ground, climbs slopes, steps off
edges into a fall, slides and lands the worm itself, and falls, knockback, ropes, jetpacks and parachutes are not
scaled.

Behind the call, Melange puts the scaled walk speed and the scaled launch speeds into the engine's own values around
that worm's own physics step, on every machine, and puts the originals back after it, so other worms never see them.
The scales are simulation state set only by sim-script calls, the same tick everywhere, and they are the Wormsign
contributor `melange.wormmove`. They are forgotten when the match ends.

### Carving the land

`wum.sim.carve(x, y, z, radius)` removes every destructible voxel whose centre lies within `radius` world units of
`(x, y, z)`, from every voxel frame and from the heightmap surround, and returns the number removed (`0` when nothing
there was solid). Melange 0.16; check `if wum.sim.carve then`. It calls the landscape's own explosion handler
(`LandscapeLogicEntity::OnExplosion` 0x473530) directly with a zero-damage, zero-impulse message that is never posted, so:

- no worm, mine, oil drum or crate is damaged or pushed, the camera does not hold for an explosion, and level scripts
  see no `Explosion`;
- the vanilla per-material debris and the `weapons/Debris` burst still play, and `Land.NewShape` is posted, so a
  resting worm or object whose ground went falls;
- water is never touched (the sea is a plane, not voxels): a hole dug below the waterline is open sea, and a worm that
  walks into it drowns as usual;
- PERM frames (Erg) are never carved, and on a level with `Land.Indestructable` set the call answers
  `nil, "indestructible"`. `Explosion.HitIndestructible`, which a carve against a PERM frame sets, is put back.

`radius` is 1 to 200. Voxels on the game's maps are 24 to 40 world units a side, so a carve removes whole cubes: a
radius of about one voxel takes 1 to 8 of them. The heightmap surround (the beach or ground of many maps) is a height
field: it can only be dug into a pit or a trench, never a cave, and each carve moves a cell only half way down to the
sphere's floor. Its share of `removed` is the number of cells under the sphere that went down by at least 1 world unit,
so repeating a carve at one spot reaches `0` once the pit is as deep as that sphere can make it. Returns `nil, reason`:
`"not in a match"`, `"bad arguments"` (a radius out of range), `"budget"`, `"in hit"` (called from a `wum.sim.melee`
`hit` handler: carve on the next tick instead), `"indestructible"`, `"unavailable"` (another game build, or
`[LandCarve] Enabled=0`); a non-number argument raises.

`wum.sim.carveLine(x0, y0, z0, x1, y1, z1, radius[, step])` carves spheres of `radius` from the first point to the
second, both included, one every `step` world units (default `radius / 2`, at least `radius / 4`), at most 16 spheres
(`nil, "too long"` otherwise, also for a stroke whose length overflows). It returns the total removed and the number of
spheres. The whole stroke is checked against the budget first, so it is never cut short.

The budget is fixed in Melange, the same for every player (an ini value would let two peers carve differently): 4
calls a sim tick (a `carve` or a whole `carveLine` stroke is one call) and 900 spheres a turn (a stroke counts each of
its spheres). A refused carve answers `nil, "budget"`. `[LandCarve] Log=1` logs each carve; it changes nothing else.

Every carve runs inside the sim tick, at the same tick on every machine, with float32 arguments, on land that has the
same history everywhere, so the result is the same on every machine; `removed` is the drop of the engine's own
per-frame voxel counts plus the lowered heightmap cells, safe to branch on. Each carve's tick, argument bits and removed count are folded into a digest
that the Wormsign contributor `melange.land` hashes every tick (with the budget and whether the engine side is
live), so a land that diverged is named at the tick it did, and a peer whose LandCarve module is off or inert shows at
tick 0.

The client sees every carve, vanilla explosions included, as the engine message `Land.NewShape` with the payload
`{radius, pos = {x, y, z}}` through `wum.events.on`.

### Scripted kills

`w:kill([opts])` kills the worm through the engine's own death: Melange posts the engine's script-only `Worm.KillNow`
for the slot, which every worm already listens for, and the worm goes straight into its death throes (state 7), the
Death animation and `Worm.LandDeath`, without waiting for the turn-end death queue. Melange 0.16.

| Option | Default | Meaning |
|---|---|---|
| `explode` | `true` | `false`: no small death explosion at the end of the throes (no damage, no FX, no `Explosion` message) |
| `grave` | `true` | `false`: no gravestone |
| `throes` | `150` | the throes' length in ticks, 1 to 500 (the engine's own is 150, 3 s). The body stays drawn, and a `wormCopy` head with it, only while the throes last: a cinematic over the dead worm must fit in them |

Returns `true`; `nil, "dead"` for a worm that is not alive or was already killed by a script; `nil, "drowning"`;
`nil, "in hit"` (called from a `wum.sim.melee` `hit` handler: kill on the next tick instead); `nil, "no worm"`;
`nil, "unavailable"`. Bad options raise. The kill message is delivered at the next bus dispatch, the same on every
machine. The kill counts only once the engine confirms it (its `TimeToDie` runs for the worm); a kill not confirmed
within 25 ticks (the message was dropped, or the worm left another way first) is forgotten without an event, so a
later vanilla death of that worm is the engine's own. When the throes of a confirmed kill end and the worm is
unspawned, `sim.wormKilled` (`fn(name, slot, tick)`) is raised in the sim mods. The options and stage of each kill are
the Wormsign contributor `melange.wormkill`. Never set a worm's health to 0 instead: a worm at 0 health that the engine
did not kill stays alive.

The three hooks that apply the options (after `TimeToDie` 0x5adbf0, on the death explosion 0x5a9400 and on the
gravestone 0x5a9310) are enabled in a match only once a script has killed a worm, and act only on worms a script killed.

`grave=true` makes the gravestone the way a vanilla death does. The engine line `Xrm | Error creating Grave.<style> -
This section (N) must be explicitly loaded` that sometimes follows it is the engine's own: the same line follows vanilla
deaths (explosions, no script) in the same test sessions, online and offline, for teams whose grave style's resource
section was not loaded. It is not caused by `worm:kill`.

### Scripted damage

`w:damage(points[, opts])` takes `points` health from the worm at once (Melange 0.18; a worm
table has the method `w.damage` only from 0.18 on). It never kills: the amount is cut to
`health - 1`, so `damage(999)` leaves the worm on 1 health and alive, the way the game's own poison never kills. It
returns the new health, the same value `w:health()` reads afterwards.

| Option | Default | Meaning |
|---|---|---|
| `show` | `false` | `true`: the game's floating damage number rises from the worm, as for poison or an explosion |

What everyone sees is the game's own: the worm's label counts down to the new health, the team bars are recomputed at
once (also between turns, inside a `holdTurn`), and with `show` the floating number appears. The call does not end the
turn, even for the worm whose turn it is, plays no hurt animation and feeds no turn or match damage statistics.
Damage the worm already took from explosions earlier in the turn is not touched: the game still applies it at the
turn end, and that can kill the worm as usual. Client and sim mods that listen for `Worm.Damaged` hear the call (with
the data `DamagedWorm.Id` set to the slot and `DamageTypeTaken` to 6, poison's type).

Returns `nil, reason`: `"in hit"` (called from a `wum.sim.melee` `hit` handler: damage on the next tick instead),
`"drowning"`, `"dying"` (in its death throes, at 0 health, waiting to die, or killed by `worm:kill`), `"dead"` (no
longer in the match), `"no worm"`, `"unavailable"` (another game build, or the WormAnchor module off). `points` must
be an integer from 0 to 2^24 and `opts` a table with a boolean `show`, or the call raises. `damage(0)`, and any
damage to a worm already on 1 health, changes nothing and returns the health.

The call runs inside the sim tick on every machine, so the health (part of the engine's own worm hash) changes at the
same tick everywhere. Melange keeps a per-worm ledger of the health its scripts took (total, calls, the tick and size
of the last call), cleared with the match: the Wormsign contributor `melange.wormdamage`. The game's own damage
application is not called, because it would also apply the worm's pending explosion damage early; notes:
`docs/sandtide-re-damage.md`.

### Melee weapons: `wum.sim.melee`

`wum.sim.melee` puts one of the four vanilla melee weapons (`kWeaponBaseballBat`, `kWeaponFirePunch`, `kWeaponProd`,
`kWeaponNoMoreNails`), or a weapon clone of the Bat by its own name, under a sim mod's control (Melange 0.16): a fire
gate that turns the weapon into a tool, events for the press, release, strike and every hit, and overrides of the hit.
Check `if wum.sim.melee then`. A Bat clone and the vanilla Bat share the Bat's weapon id but are separate claims: which
one a worm wields is read from its melee entity's own container name, so a claim on the clone never sees the Bat's
presses or hits and the other way round (events carry the claimed name).

| Function | Returns |
|---|---|
| `claim(weapon[, {dig = bool, mode = "auto"\|"dig"\|"strike"}])` | `true`; `nil, "not melee"`, `"claimed by <mod>"`, `"too late"` (only while the top-level chunk runs at match start), `"denied"` (level scripts), `"too many claims"` (4), `"unavailable"`. One mod per weapon; the claimant may claim again to change the options. Without `dig = true` the gate is off (every press goes to the engine) but `press` and `release` are still reported, with mode `"strike"` |
| `on(event, weapon\|"*", fn)`, `off(handle)` | A handle, or `nil, "unknown event"` / `"not claimed"`. Events below |
| `held(weapon)` | `slot, heldTicks, pressTick, mode` while the fire button is held on the weapon, else `nil` |
| `reach(weapon)` | `true` when the active worm wields it and a **worm** (not itself, not a crate, drum, mine or the land) was in the swing at the weapon's last idle sweep (the engine's own sweep, one Update old) |
| `mode(weapon[, mode])` | The gate mode, or sets it (claimant only): `true`, `nil, "not claimed"`, `"not the claimant"` |
| `strike(weapon)` | Starts the engine's own swing now (the can-fire rules apply): `true`; `nil, "not wielded"`, `"busy"`, `"in hit"`, `"not claimed"` |
| `result{cancel = bool, kill = bool, damage = n, impulse = f, level = bool}` | Only inside a `hit` handler: `true`, else `nil, "not in hit"`. See below |
| `list()` | `{{name, mod, clone, dig, mode}, ...}` (`clone`: the claim is on a weapon clone) |

**The gate** (`dig = true`). When the active worm presses fire with the claimed weapon selected and the weapon is idle:
in mode `"dig"` the press is swallowed, in `"strike"` it goes to the engine's swing, and in `"auto"` (the default) it
goes to the swing when `reach()` is true and is swallowed otherwise. A swallowed press, its repeats and its release
never reach the weapon: no swing, no ammo, no `Timer.EndTurn`, no `Weapon.Fired`, so the turn goes on. Use the press,
`held()` and the release to dig. A strike ends the turn the engine's way (after `PostLaunchDelay`, then the retreat
time). The gate sits in the melee entity's own message handler: the entity subscribes itself to `Input.FirePressed`
and `Input.FireReleased` on the message bus, so that is where the active worm's fire arrives, on every machine in the
same tick (the LocalNet A+B run with `[Melee] Log=1` is still to do). A press during a swing is
the engine's and is not reported. The gate decides once, at the press: in `"auto"` a held dig that reaches a worm
stays a dig; call `strike()` from the tick handler when `held()` and `reach()` are both true.

**Events**, dispatched from a sim tick hook after the engine's update. `hit` is the exception: it runs at once,
inside the engine's strike, so it comes **before** the `strike` event of the same swing (queued in that update and
dispatched after it), then `done`:

| Event | Handler |
|---|---|
| `press` | `fn(event, weapon, tick, slot, mode)`, `mode` = `"dig"` or `"strike"` (what the gate did) |
| `release` | `fn(event, weapon, tick, slot, heldTicks, mode)`; `mode` = `"dig"`, `"strike"`, or `"cancel"` (the worm stopped wielding it: weapon change, turn end) |
| `strike` | `fn(event, weapon, tick, slot)`: the swing has struck (after `LaunchDelay`; after its `hit` events) |
| `hit` | `fn(event, weapon, tick, attacker, victim, x, y, z, damage, impulse)`: once per worm the strike catches, before the engine damages it; `damage` and `impulse` are the weapon's `WormDamageMagnitude` and `ImpulseMagnitude` |
| `done` | `fn(event, weapon, tick, slot)`: the swing is over (the engine posts `Weapon.Fired` and starts the retreat) |

**Hit results.** In a `hit` handler, `wum.sim.melee.result(t)` decides what the engine does with this worm:
`{cancel = true}` skips the hit (no damage, knockback, FX or stats; the swing, ammo and turn end still happen);
`{damage = n[, impulse = f]}` (0 to 1000, 0 to 100) damages and pushes by those numbers instead of the weapon's
(`DamageIsPercentage` and `InstantKill` off for this hit; the engine still scales the impulse by its accuracy and
`DoubleDamage` still doubles both); `{kill = true}` uses the engine's `InstantKill` (all the victim's health, applied
at the turn-end death queue like any damage). `level = true` (with any of the others) knocks the victim back along
the ground: the engine takes the knockback direction from the swing, which for the aimed Bat is the aim, so an
upward aim lofts the victim far further than the same impulse from the Prod; `level` drops the vertical part of that
direction for this hit only. Without a call the engine's own hit happens. The last call wins.
A Bat strike can catch several worms: each gets its own `hit`.

A `hit` handler runs inside the engine's strike loop, so everything that calls into the engine is refused there with
`nil, "in hit"`: `strike()`, `wum.sim.carve`/`carveLine`, `worm:kill`, `wum.sim.holdTurn` and `wum.sim.endTurn`. Record what you want in
the handler and do it on the next tick. An instant execution is therefore `result{cancel = true}` in the handler, then
`worm:kill{...}` (and the turn hold for the cinematic) from the next tick, not `result{kill = true}`, which waits for
the turn-end death queue.

To end a turn without a fall-back swing, set the weapon's `RetreatTimeOverride` (i32) with `wum.sim.weapon(name):set`
at match start (0 ends the turn right after `PostLaunchDelay`), and use `strike()` from a dig hold. To dig straight
down with an aimed weapon (the Bat), widen `MinAimAngle`/`MaxAimAngle` (f32, signed degrees: `-85` and `85` for
nearly straight down to nearly straight up; both `85` pins the aim straight up) the same way.

The claims, gate modes, the held press, the hit count and whether the engine side is live are the Wormsign
contributor `melange.melee`. The hooks (the melee entity's message handler 0x569930, Update 0x569b00, Release
0x5687d0, idle sweep 0x5683b0, the collision iterator 0x519e90 during that sweep, and the per-target impact
0x567a40; the gate is in the message handler) are enabled only in a match where a mod claimed a weapon; `[Melee] Log=1` logs
each press, release and hit. The wielded entity is tracked until its Release frees it and is used only while it
belongs to the active worm. Notes: `docs/gravespade-re-input.md`.

The new Wormsign contributors (`melange.land`, `melange.wormkill`, `melange.melee`) are registered whenever their
modules are installed, so a 0.15 and a 0.16 peer differ at tick 0: every player needs the same Melange.
Melange 0.18 adds `melange.wormdamage` the same way.
Melange 0.18 adds `melange.wormmove` (the move scales) the same way, so a 0.17 and a 0.18 peer differ at tick 0 too.

## AI teams

A roster AI team (docs/rules.md "AI teams") is a human team to the engine: the machine that owns it posts its inputs, and
the network carries them like any player's. `src/teams/cpu` adds the facts around that. They are there only in a match
whose rules document has a roster: at the match VM's creation it hooks the engine's `Activate` (0x5aaac0), subscribes to
the messages below, registers `Melange.PilotAlive` and adds the Wormsign contributor `melange.cpu`. At the VM's close the
hook, the subscriptions and the contributor come out. A match without a roster has none of it and logs no `[cpu]` line.

**Inputs.** `inputs()` of [`wum.sim.cpu`](lua-api.md#ai-teams) counts applied input messages from a closed list
(`src/teams/cpu/state.cpp`), from `GameLogic.Turn.Started` to `Net.DisableAllInput` of a turn:

- the worm's `Input.*` buttons, pressed and released: MoveForward, MoveBackward, MoveLeft, MoveRight, TurnLeft, TurnRight,
  AimUp, AimDown, Jump, JumpBack, Fire, FireUtil, Fuse, Bounce, Jetpack.Forward/Back/Left/Right; and
  AutoAimLeft/Right, WormSelectCyclePressed, WormSelectAcceptPressed;
- the axes Input.AimMouse, MoveX, MoveY, AimMoveX, AimMoveY, Rope.SwingX and SwingY, when the value is not 0;
- Fly.Yaw/Pitch/Roll, Girder.Move/Raise/Lower/Place/Cancel and NinjaRope.Shorten/Lengthen/Swing;
- Weapon.DelayedPanelChanged, the weapon panel's pick.

Never counted: the camera, first-person and blimp views, menus, taunts, `Input.SomeInputFrom`, Melange's signals, the
engine's time sync and validation, anything a Lua script sends, and everything in a turn the game's own AI plays.

**Idle and dead turns.** A turn is dead when the turn timer itself ended it (the engine's own `Timer.TurnTimedOut`, not a
script's `wum.sim.endTurn`) and it had no input. It adds 1 to `idleTurns()`; a turn with an input sets it to 0. A turn
that ended early without an input (damage, death, drowning, sudden death) and a fallback turn leave it as it is.

**The stock fallback.** If the machine's brain stops, the team must not stand still all match:

1. A roster AI team or a taken seat whose turn was dead is marked.
2. At its next own turn, as its worm is activated, every machine flags the team as the game's CPU team (team `+0x6e`,
   `+0x74`) and runs the game's own copy of `AIParams.CPU<level>` into its worms (God plays as CPU5). The game's own AI
   then plays in lockstep, this turn and the next ones.
3. The machine that plays the team posts `Melange.PilotAlive` (`teams::cpu::PostAlive`), in any turn of its player: a
   human turn, another AI team's, or the fallback turn. It clears the mark. If the team was not switched yet, it never
   is; otherwise it is switched back at its next own turn. There is never a switch in mid-turn: `Activate` copies the flag
   into the worm, and the walk and aim code read that copy.

A post is sent only while the engine sends inputs (that player's turn, before `Net.DisableAllInput`, not paused); a
message posted outside would be applied on one machine alone. Receivers ignore it in a turn of another player.

**AIParams.** The match's `AIParams.Worm*` and `AIParams.CPU1..5` are copied at the VM's creation and put back at its
close, so a fallback leaves nothing for the next match. The log has a digest of both moments.

```
[cpu] team 2 level 3 persona fremen owner ST:dbba0 seed 917253
[cpu] turn 7 team 3 ended: inputs=0 idle=1 dead=1 simT=214560: the stock AI plays its next turn
[cpu] fallback on: team 3 turn 11 level 6 plays as CPU5, simT=352040
[cpu] alive: team 3 turn 15 simT=498220: its pilot plays from its next turn
[cpu] fallback off: team 3 turn 19, its pilot plays again, simT=602400
```

Verbs: `cpu.status`; `cpu.alive <team>` (posts PilotAlive); `cpu.hurt <team> <ticks>` (tests only, `[Testing] Enabled=1`,
on every machine before that turn: the team's active worm takes damage that many ticks into its next turn).

`wum.pilot` ([lua-api.md](lua-api.md#wumpilot), `src/pilot`) posts the inputs, from the sim tick, stamped for the next tick;
each post logs one `[pilot]` line with the sim time, tick, team, worm, message and value. Its input lock is in the check
every input poster asks first (0x505270) and in the weapon panel's pick (0x600c30) and opening (0x602ea0); `[pilot] lock:`
lines count what it dropped. The hooks are in only in a match with a roster. Verbs: `pilot.status`; with `[Testing] Enabled=1`
`pilot.hitch <ms> [fire]` (a slow frame, or one across every shot's release), `pilot.raw <poster> <message> [a] [b]` (a post as
a person's) and `pilot.test lock|margin 0|1`.

## Seat takeover

With `teams.takeover.on` in the rules document, a team whose player leaves an online match is played on by the computer. The
code is `src/teams/takeover`: `logic.h` is game-free (`takeover_selftest`), `takeover.cpp` is the glue. Hooks, peer channel
and subscriptions are there only in such a match; every other match keeps the game's own rule, a surrender. There are two
kinds of takeover:

| | Who decides | What changes, at a turn's end on every machine |
|---|---|---|
| **Drop** | Core, on the lobby's host, as soon as a team's player is gone | Every team that player played goes to the host: the player key in the start data and in the team (`+0x18`) becomes the host's, so the engine itself gives it the turns. A person's seat plays at `takeover.level`. An AI team, or a seat taken before, keeps its level, persona and seed. |
| **AFK** | A client mod on the host, with [`wum.seats.take`](lua-api.md#wumseats) | No key changes: the person's own machine plays the seat at `takeover.level`, until its person takes it back (`wum.seats.reclaim`). |

Mods play a taken seat as they play a roster AI team: `wum.game.turn().pilot` is `true` on the machine that has it and
`wum.pilot` acts there. From the first takeover on, the match writes no stats and no save.

**Orders.** A machine can only send into the match in its own turn. So the host sends its order over a peer channel of Melange's
own (`melange-seats`), once a second, and the machine whose turn it is posts it as the replicated string `Melange.Takeover`
(the host posts it itself in its own turn). Every machine applies it at the same tick and carries it out at that turn's
`GameLogic.Turn.Ended`, before the next turn's `Turn.Started` picks its player. An order has an epoch; a machine ignores one
it has seen. The host asks again until the match has the order, and a new host after a migration finds out by itself which
teams' players are gone, so nothing is lost with a machine. `Melange.Reclaim` works the same way, posted by the machine that wants
its seat back, in its next own turn at the latest. Wormsign records both messages.

**A player who leaves in its own turn.** Each machine notices at its own time, so each would end the turn at another tick.
Instead they all stop and agree:

1. `SurrenderPlayer` (0x708a97) is not run for the turn's player. The machine keeps the throttle paused and reports every 0.3 s
   over the channel: the turn, its clock and its *lead*, the last time sync from the player who left. It has that player's inputs up
   to the lead, and the throttle never let it run further.
2. When every player who is left reports the same turn and the same host, the host picks the earliest lead and sends the decision.
   Up to that time all machines have the same inputs. After 45 s without a report it decides without that machine.
3. Every machine runs to that time, posts `GameLogic.EndTurn.Immediate`, drops inputs of the player who left that come later, and
   at the turn's end hands over its teams. So the next turn may already be one of them.

When the player's machine had finished the turn (its last time sync said "run to the end"), nothing is stopped; a machine that
missed that sync learns it from the others' reports. A turn that starts for a player who is gone already (the `Turn.Started` path,
0x7088ef) is stopped and agreed on in the same way; that one turn is lost. During a host migration nobody decides. When
the old host had the turn, the turn's messages are not thrown away (0x540ea0) and the throttle's mask, which only that player
would have filled, is filled.

If machines lagged so far apart that one had run past another's lead, the log says `may differ`: that match can desync, as it
does in the game. A Wormsign replay of a match in which a player left in its own turn is not exact from there on: the agreed end
is no input.

**Two players.** When one of two leaves, the engine drops the net session and the match goes on locally; the machine that is left
plays all the seats of the other, from that moment.

**Teams 5 to 8** are taken over in the same way. The start data has no slot for them, so their key is changed in the copy that
`teams/t8/t8_init.cpp` serves in its place (`t8::start::SetPlayer`), and in the team.

```
[takeover] SurrenderPlayer: the player of turn 8, ST:dbba2, is gone; team 0, lead 151220, simT=149240, host ST:dbba0
[takeover] decision (made here): turn 8 ends at simT=151220 (now 149240, lead 151220), ST:dbba2's teams go to ST:dbba0
[takeover] team 0 (human) goes from ST:dbba2 to ST:dbba0, level 3, after turn 8 (decision), simT=153640
[takeover] order '1;1;afk;0;3' at simT=90120 turn 5: applies at this turn's end
[takeover] team 0 goes back to ST:dbba2 after turn 12, simT=201980
```

Verbs: `seats.status`, `seats.take <team>` (the host), `seats.reclaim <team>`, and for tests `seats.testlag <ms>`: this machine behaves as if it had missed the last
time sync of a player who leaves in its turn.

## Roster test modes

These `[CpuTest]` keys change how a rules document's AI teams (docs/rules.md "AI teams") are written. They are for tests
only: never a default, not written into `Melange.ini`, and they act **only offline and only with `[Testing] Enabled=1`**.
Each is logged as a WARN at the match start when it acts; online, or without `[Testing]`, it is ignored with an ERROR line.

| Key | Effect |
|---|---|
| `StockRoster=1` | The AI teams get `Skill` = their level (God: 5), so the game's own AI plays them as CPU1..CPU5. The document is valid without its brain mod (and without its persona names and looks). |
| `RosterOnly=1` | The match's teams are exactly the roster's AI teams; the frontend's teams are dropped. |
| `StartAlly=<0..3>` | With `RosterOnly=1`: the alliance that plays first (the first roster team is alliance 0). Swapping it for a duel of equal teams is the same as swapping their spawns. |
| `Seed=<n>` (n > 0) | Every random seed the game sets offline is made of n, so a map and a seed start alike in every run. |
| `HoldEnd=1` | A decided match does not end (no results screen, no statistics): the messages that end it are held back. A test kills the game there. Replay such a recording with the key on, or ignore the ticks after the last turn. |

A recording keeps the modes it was made with, and its replay uses those, not the ini's. Without the brain mod the rules of
a `StockRoster` recording are valid only with the key on, so set it to arm one. The game's own AI does not always replay
exactly (a second match in the same process diverged at the first CPU turn; from a fresh start 9643 ticks matched): judge
determinism with a roster that inputs drive. With `RosterOnly` the engine needs no human team: each team is the local
machine's. `teams.ai` shows which `AIParams.CPU<n>` each worm has.

## Stock AI trace (test only)

`[CpuTest] StockTrace=1` makes the game's own CPU AI say what it decided and did, as `[aitrace]` lines in
`Melange.log`. It exists for the Mentat calibration (the stock CPU1..CPU5 reference that Mentat's levels are fitted to and
tested against) and is never on by default. The `[CpuTest]` keys are not written into `Melange.ini`: add them by hand, or
with `pt deploy --ini CpuTest.StockTrace=1`. The section is not `[AI]`, which belongs to `wum.ai`.

| Key | Default | What it does |
|---|---|---|
| `StockTrace` | 0 | Installs five logging mid hooks on the AI (build #1077 only, at start-up). With 0, nothing is installed and no `[aitrace]` line is written |
| `AiTestLog` | 0 | With `StockTrace=1`: also sets the game's own `/AITEST` flag, so the game writes `AIPlanLog.txt` in its folder (every plan it scored, with the score) |

The hooks only read: none writes game memory, posts a message or draws from the sim RNG. A replay with the trace off of a
match recorded with it on matches every tick. The hook sites are byte-checked: a site that differs
logs `[aitrace] hook <name> at <address>: unexpected bytes, not hooked`. They are not the `[Teams] W32Trace=1` sites,
so both keys can be on together.

Every line except `installed` carries `t=<turn of the match> simT=<sim ms> worm=<slot> team=<team>`:

| Line | When | Fields |
|---|---|---|
| `installed: <n> of 5 hooks (...; AiTestLog=<0/1>)` | start-up (WARN) | |
| `match <serial>: ...` | every match start (WARN) | |
| `think-start` | `FUN_004b2fe0` (a CPU turn starts thinking; a Rethink thinks again) | `rng` (the sim LCG at 0x96d034) |
| `think-done` | the first frame the think reads finished (`AIService::Update`) | `rng`, `tworm`/`tteam` (the game's thinking worm) |
| `plan` | the chosen plan, just before its Action call (`FUN_0049a7d0`) | `class` (`CAIPlanAttackBazooka`, `CAIPlanCollectCrate`, ...), `score`, `family` (attack, move, skip, other); attack: `wep`/`wname`, `tgt` (target index), `tworm` (target worm, -1 for a target that is not a worm), `tpos`, `bestmiss`, `movefirst`/`mpos`; move: `mpos`, `crate` (weapon, health, utility, ...), `tworm` |
| `plan ... class=none family=noplan` | no possible plan (`FUN_00499ad0`) | `why` (skip, locked-refire, locked-wait, placement, worm-select), `locked` (the weapon the turn is locked to; 67 = none) |
| `act` | every action AITurnEntity applies, before it applies it (`FUN_004b5de0`) | `n` (index in the turn), `class` (`SetWeapon`, `Path`, `FireWeapon`, ...), `type` (the game's own name), the parameters below, `ptworm` (the plan's target worm) |

| Action | Parameters |
|---|---|
| `SetWeapon` | `wep` (weapon id), `wname` |
| `SetAimAngle` | `angle` (radians) |
| `SetWeaponFuse` | `fuse` |
| `SetLaunchVelocity` | `vel` (the exact vector the AI fires; `AI.LaunchVelocity`) |
| `SetStrikeTarget`, `SetStrikeDirection` | `pos`, `dir` |
| `SetWormOrientation` | `dir` |
| `FireWeapon`, `SendFireWeaponDirect` | `wep`/`wname` and `wsrc` (set: this turn's `SetWeapon`; plan; worm: the worm's selected weapon), `delay` (ms), `at` (where the worm should stand), `check` |
| `Path` | `nodes`, `path` (`kind@x,y,z;...`: walk-rethink, walk-skip, walk-keep, jump, backflip, jump-up, jump-up-noat, jetpack, parachute-start, parachute, rope, super-sheep, delay) |
| `StrafeTowards`, `WormSelect` | `tworm` (and `f`) |
| `Delay` | `ms` |
| `DetonateWhenGoingAwayFrom`, `MoveForwardTillInMeleeRange` | `pos` |
| `SetCamera` | `camera` |
| `Rethink`, `SendSomeInput`, `StrikeOnTargetDelay`, `WaitForSuperAirstrikeReady` | none |

`tools/playtest/lib/aitrace.mjs` turns the lines into per-turn intent records keyed by (turn, team, worm): `records(lines)`
(thinks, plans, actions, fires, strikes, weapons, path nodes, target worms), `thinkTrace` and `compareThinks` (run to run),
and `audit` (every turn has a plan and actions, every fire a weapon id, every strike plan a target point), `orphans` (lines
that belong to no turn). `t` is the turn of `wum.game.turn().index`. A Homing Missile has two `FireWeapon` actions (the
target, then the shot), so count fires per weapon, not per action. The game test is `tools/playtest/scenarios/trace-stock.mjs`.

**The trace or AIPlanLog.txt?** Use the trace for the chosen plan and the actions: the game's own log has no turn, sim time
or worm slot (worm names only, which need not be unique) and no path node kinds. Add `AiTestLog=1` when every plan the AI
considered and its score is wanted (about 500 scored lines per think). `/AITEST` does not change the decisions: a replay of
a 24-AI-turn match with it on matched all 60500 ticks and gave the same think trace, plans and actions, and the two sources
agree (33 of 33 chosen plans with their scores, 387 of 387 actions).

**Replay a match with CPU melee attacks at speed 1.** The stock AI's melee approach (`MoveForwardTillInMeleeRange`: Baseball
Bat, Fire Punch, Prod) ends when an element of the HUD shows: its update (0x4b5840) asks `ActiveWormHudInfoEntity`
(0x960840, the object at +0x70), not the sim. So the tick it ends on can follow the frame pacing. One recording with three
approaches matched all 61000 ticks at speed 1 and diverged at the second approach at speed 4 (the worms only, the RNG
equal), both with the trace on and with it off. Two machines with different frame rates could differ the same way.

## Building from source

You need:

- Visual Studio 2022 or later, or the Build Tools, with the C++ x86 toolset;
- CMake 3.25 or later;
- Ninja.

```powershell
.\build.ps1                      # builds dist\melange.asi (-Config x86-debug for a debug build)
.\deploy.ps1                     # installs into the Steam game folder (-GameDir <path> for another folder)
.\uninstall.ps1                  # removes it again (-Purge also deletes logs and dumps)
.\scripts\selftest.ps1           # offline self-tests, no game needed
.\scripts\web\fetch.ps1          # once: the portable Node.js + esbuild toolchain and the web app's pinned packages (no npm)
```

`deploy.ps1` keeps an existing `dinput8.dll`. If there is none, it downloads the latest Ultimate ASI Loader, or uses the one you give with `-LoaderPath <dinput8.dll>`. `build.ps1 -PrivateDir <dir>` also compiles the modules in `<dir>\modules\*.cpp`.

## Melange.exe launcher

`Melange.exe` is a small Windows app that manages your Melange installation. It locates your game, validates the build, installs or updates Melange and plugins, and lets you launch the game.

- **First run:** guides you through setup (find game, verify build, install Melange and suggested plugins).
- **Home:** one large card says the game is ready (*Launch game*) or names the one thing to fix; smaller cards below cover the game, Melange (its loader is under the details), your phone and the plugins. A downloaded update shows *Restart to update* here (and on every page).
- **Play with your phone:** *Connect phone* shows a QR code that works once, for five minutes; afterwards the page has *Connect a different phone* and *Forget phone*, and *Allow* / *Turn off* for the live picture ([phone-protocol.md](phone-protocol.md)).
- **Plugins:** enable/disable installed plugins and configure their settings. Local plugins are hidden until *Show local plugins* is on; notices say which plugins the [compatibility sweep](spice.md#compatibility-sweep) set aside, updated or removed.
- **Store:** browse and install plugins from the plugin store.
- **Settings:** change your game folder, switch fullscreen and pick the window size ([Display](#display)), check for updates (and switch automatic checks off), manage backups, edit plugin defaults, uninstall, or *Restore vanilla*.
- **Oasis tools / Map editor (Erg):** sidebar buttons (and Home's *Make a map* card) that open the Oasis shell, or its Erg panel, in the default browser through `launcher.openOasis` (`src/launcher/rpc_launcher.cpp`). The window itself never shows the shell; a `#/<panel>` URL on this server does (`web/src/main.tsx`).
- **Help:** *Export last game's logs* zips the last game's logs to the Desktop in one click.

![Melange.exe's Home page](images/launcher/home.png)

The launcher runs a local web server and embeds the same Oasis web app in Windows' Edge WebView2 component. It finds the game from Steam/GOG libraries or lets you browse, validates `WormsMayhem.exe` by SHA-256 against build #1077, and manages the ASI loader and plugin installation as atomic transactions with rollback on failure.

The launcher's own settings (`launcher.json`), logs and downloaded updates are in `%LOCALAPPDATA%\Melange\`; the files it installs (dinput8.dll, melange.asi, Melange.ini) are in the game folder, with backups in `<game>\Melange\backup\`. Game files are never modified unless you confirm the action, and every install, repair, update and uninstall is backed up so you can undo it in one click. The one exception is *Restore vanilla*, which deletes for good, and says so before you confirm.

Command line:

- `Melange.exe` — run the window; first run if no game is saved.
- `Melange.exe --game <dir>` — use this game folder (does not overwrite the saved one without your confirmation).
- `Melange.exe --browser` — no WebView2 window, open the default browser instead (accessible only from `127.0.0.1`).
- `Melange.exe --serve` — headless server for testing, prints the launch URL to stdout. It does not look for updates by itself.
- `Melange.exe --mcp` — MCP server on stdin/stdout ([mcp.md](mcp.md)).
- `Melange.exe --phone` — the paired phone's background helper, without a window; the launcher starts it, and it starts with Windows while a phone is paired.

For a Steam copy, *Launch game* also presses Play once in the game's own launcher (`src/launcher/play.h`); one you opened yourself is left alone.

### Display

*Settings › Display* (`src/launcher/rpc_display.cpp`, `display.get` / `display.set`, pure logic in
`src/launcher/local_cfg.h`) holds the two things the game reads when it starts:

- **Fullscreen** writes `Fullscreen` under `[Display]` in `Melange.ini` (and `Enabled=1` there if the module was
  off); `melange.asi` applies it as soon as the game's window is up ([Fullscreen](#fullscreen)). It needs Melange
  installed.
- **Window size** writes `/W` and `/H` in the game folder's `local.cfg`, which the engine reads after `Default.cfg`
  (command-line sizes are overridden by both). The rest of the file is kept as it was: unknown switches, their order,
  `/W:1280` or `/W 1280` style, line endings; a missing `/W` or `/H` is added. The list offers the primary monitor's
  display modes (`EnumDisplaySettings`) and the common 16:9 sizes, none larger than the monitor.
- **`/FS`**, the stock launcher's exclusive fullscreen, conflicts with Melange's borderless one: turning Fullscreen on
  removes it from `local.cfg`, and the page says so.

Both are refused while the game runs (the usual write gate). `display.get` reports what is set (`local.cfg` over
`Default.cfg`), the monitor and the gate's reason, so the page can disable the controls.

### Memory (4 GB)

*Settings › Memory* (`src/launcher/rpc_laa.cpp`, `launcher.laa.get` / `launcher.laa.set`, logic in
`src/launcher/setup/laa.*` and `src/core/pe_laa.*`) is the opt-in large-address-aware mode: `WormsMayhem.exe` is a
32-bit process with 2 GB of address space, and the flag in its PE header (`IMAGE_FILE_LARGE_ADDRESS_AWARE`, the
`0x0020` bit of the 16-bit `Characteristics` word at `e_lfanew+22`) lets it use up to 4 GB on 64-bit Windows.

- **The setting** is `LargeAddressAware=0|1` under `[Game]` in `Melange.ini` (default `0`). It needs Melange installed.
- **Applying** happens when the toggle changes and again in `launcher.launch`, just before the game starts (so Steam's
  "Verify files", which restores the stock exe, is undone). Only the supported build (`CheckExe` is `Ok`) is touched,
  and never while the game runs. The exe is copied to `WormsMayhem.exe.melange-tmp`, the copy is patched and flushed,
  and its canonical hash, size and bit are checked before `MoveFileExW` swaps it in; the temp file is removed on any
  failure. A failure is logged (`[laa]`) and never stops the launch (`launcher.launch` answers `laa: "failed:<why>"`).
- **Reverting** (the toggle off, and Restore vanilla) clears the bit only when `Melange\laa.json` exists, the marker
  Melange writes when it sets the bit. An exe patched by something else is left alone.
- **Identity.** The exe hash that names the build (`game::Exe().sha256`, `CheckExe`, the `mlg.gid` handshake value, crash
  reports, the system report) is the *canonical* SHA-256: the file with that one bit cleared. A patched and a stock exe
  give the same string, so every module stays on, the launcher still sees the supported build, and other players see no
  difference. `CheckSum` is not touched (the exe is not signed and Windows does not check it for a user-mode exe). The
  system report also has `rawSha256` and `largeAddressAware`.
- **In game** `Melange.log` prints `large-address-aware=0|1` on the `exe` line and warns when `Melange.ini` asks for
  the mode and the exe does not have it (the game was started without `Melange.exe`).
- If Windows refuses the write (a game folder only an administrator can change), the page says so; run `Melange.exe` as
  administrator once.

### Restore vanilla

*Settings › Restore vanilla* makes the game folder stock Worms Ultimate Mayhem again (`src/launcher/setup/vanilla.*`,
`setup.vanillaPlan` / `setup.vanillaApply`). It is not an uninstall: it removes every mod framework, not just
Melange, and keeps no backup.

- **Stock list.** `res/wum-1077-stock.tsv` (`relative\path<TAB>size`, 2130 files) is embedded in Melange.exe as the
  `WUM_STOCK` resource (`res/stock.rc`). It was taken from a clean Steam install of build #1077, freshly verified,
  with the `*.csh` shader caches left out. `scripts/gen-stock-manifest.ps1 -GameDir <clean install>` regenerates it.
- **Plan.** Same gates as an install: the configured folder must hold the #1077 `WormsMayhem.exe`, the game must be
  closed, and the folder must not be protected. Every file not in the list is deleted, except files the game
  writes: `local.cfg`, `Default.cfg`, `steam_appid.txt`, `user.cfg`, `*.csh`, `XOM*-*.log`, `Net_*.log`, `Redist\`.
  Saves live in Steam's `userdata`, outside the folder. The plan names what it found so the dialog can warn about
  it: Melange, the loader DLLs (`dinput8`, `dsound`, `winmm`, `version`, `d3d9`, `xinput1_3`, `winhttp`, `wininet`,
  `opengl32`, identified by `dll_id`), ReShade, Special K, dgVoodoo, Renewation HD (by `Version.txt`, with every
  extra file under `Data\`), WUMPatch, Worms4UHD MouseFix and loose ASI plugins. Stock files whose size differs, or
  that are missing, are listed.
- **Apply.** Replays (`*.wsr`, `desync-*.zip`) move to `Documents\Melange\replays` first, never overwriting
  (`name (2).wsr`). If one can't be moved, nothing is deleted. Then the files are deleted and the non-stock folders
  left empty are removed. A running `Melange.exe` in the game folder is deleted by a hidden `cmd` once the
  process has exited (after *Close Melange*). Access denied on the first file is `-32010`. The page offers
  *Restart as administrator* (`setup.elevate {resume: "vanilla"}`), and the elevated run reopens the dialog.
- **Afterwards.** `launcher.json` forgets the game folder, first run, default plugins and the last update check
  (`ResetForVanilla`; theme, window and any other preference stay), and `updates\` is emptied. If stock files were
  changed or missing, or Renewation HD or WUMPatch was found (they overwrite stock files), Steam installs get
  `steam://validate/70600`. Others are told to verify in GOG Galaxy or reinstall. Everything is logged to
  `launcher.log` (`[vanilla]`).

### Updates

Melange keeps itself up to date (`src/launcher/updater.*`, `src/launcher/update_host.cpp`, `src/update/`):

1. **Check.** Each time `Melange.exe` starts (unless *Check for updates automatically* is off), and from
   *Settings › Updates › Check for updates*, a background thread
   sends `GET https://api.github.com/repos/JaminB/melange/releases/latest` (user agent `Melange/<version>`, no
   cookies or credentials). GitHub's `/latest` never returns drafts or prereleases. The tag must be `v<version>`;
   if that version is newer than the running one, the release must also carry `melange-<version>.json`. A release
   without it is never offered. Offline or rate-limited is not an error: the automatic check just logs it. The time
   of the last check is `lastUpdateCheck` in `launcher.json`.
2. **Download.** The manifest and the zip it names are downloaded into
   `%LOCALAPPDATA%\Melange\updates\<version>\` (only `https://github.com/JaminB/melange/releases/download/` URLs).
   The zip's length and SHA-256 must match the manifest (and the release's asset size). It is unpacked into
   `payload\` (plain relative names only), where `Melange.exe` and `melange.asi` must carry this version. If the
   running `Melange.exe` is signed, both must also pass `WinVerifyTrust` with a leaf certificate of the same subject
   and issuing organisation. `ready.json` is written last. Only the newest staged update is kept; older ones, and
   ones no newer than the running version, are deleted at start.
3. **Restart to update.** The banner's button (disabled while the game runs) starts
   `payload\Melange.exe --apply-update --from <old exe folder> --pid <old pid> --game <dir>`, and the old launcher
   exits. The new one waits for it, then runs the setup engine's install over the game folder: staged, backed up
   to `Melange\backup\`, committed by rename, rolled back on failure. It merges new `Melange.ini` keys and copies
   itself in as the game folder's `Melange.exe`. If Melange isn't installed in that folder, the folder is left
   alone. If the old `Melange.exe` ran from somewhere else, that copy is replaced as well: the old file is renamed
   to `Melange.exe.old` (deleted at the next start), along with the other release files already there. When
   Windows refuses a write, the same apply runs again as administrator (`--elevated`, one UAC prompt). Then it
   starts the installed `Melange.exe` normally. That start shows "Updated to x.y.z", or the error if nothing could
   be changed, from `updates\result.json`, and calls `OnMelangeUpdated(gameDir)` once after a successful update.
   The apply logs to `%LOCALAPPDATA%\Melange\update.log`.

The game looks too (`[Update] CheckInGame=1`, the `Update` module): at most once a day, the same `GET`, compared
by version only, with a toast if a newer Melange exists. It downloads nothing.

One switch, *Settings › Updates › Check for updates automatically* (`autoUpdate` in `launcher.json`, default on,
`update.setAuto`), covers both: off, `Melange.exe` doesn't look at start and writes `CheckInGame=0` into the game
folder's `Melange.ini` (a running game picks it up at its next start). The launcher keeps the ini in step at start,
after an install, repair or restore, and when a game folder is chosen, so a fresh `Melange.ini` (the template says
`CheckInGame=1`) doesn't turn the game's check back on. *Check for updates* still works with it off.

## Releasing

Releases are built and signed by the `release` workflow (`.github/workflows/release.yml`) on a GitHub-hosted
Windows runner. Bump `project(Melange VERSION x.y.z)` in `CMakeLists.txt`, then push the tag `vx.y.z` (the
workflow refuses a tag that doesn't match). The workflow:

1. fetches the toolchain: CMake, Ninja and the Ultimate ASI Loader `dinput8.dll` as pinned downloads checked by
   SHA-256, and Node.js, esbuild and the web packages with `scripts\web\fetch.ps1`;
2. runs `scripts\release.ps1 -StageOnly`, which builds the public config and stages the zip's files in
   `out\stage`;
3. signs `melange.asi`, `Melange.exe` and `tools\xomtool.exe` with Azure Artifact Signing (SHA-256, timestamped)
   and checks the signatures. `dinput8.dll` is not signed;
4. zips the stage, writes its update manifest `out\melange-<version>.json` with
   `scripts\release-manifest.ps1` (`{"version", "zip", "sha256", "size"}`), and creates the GitHub release for the
   tag (or adds to it) with **both** files attached and the zip's SHA-256 in the notes.

`Melange.exe` updates itself from the latest release (see [Updates](#updates)), and only when that release has
`melange-<version>.json` beside `melange-<version>.zip`. If you ever publish a release by hand, attach both files,
on a tag named `v<version>` that is not a draft or prerelease. The new `Melange.exe` and `melange.asi` must be signed
with the same publisher certificate subject as the release before it, or signed installs will refuse the update.

Run it by hand from the Actions tab (`gh workflow run release.yml -f sign=false` for an unsigned dry run): the
zip is then uploaded as a workflow artifact instead of a release. Signing uses the repository variables
`AZURE_TENANT_ID`, `AZURE_CLIENT_ID`, `AZURE_SUBSCRIPTION_ID`, `SIGNING_ENDPOINT`, `SIGNING_ACCOUNT` and
`SIGNING_PROFILE`, and logs in through OIDC from the `release` environment, so no secret is stored.
[CODE_SIGNING.md](../CODE_SIGNING.md) is the public policy.

To build a release offline, without signing:

```powershell
.\scripts\release.ps1            # builds the public config and writes out\melange-<version>.zip and .json
```

This builds with `build.ps1` and no `-PrivateDir`, so no out-of-tree modules are compiled in, then refuses to
continue if the CMake cache has a private dir, `MELANGE_PHONE_DIRECT` off or `MELANGE_PHONE_TEST_HOOKS` on, if `dist\melange.asi` contains a private-module marker, or if any
text file staged for the zip contains a local `C:\Users` path. The zip has `melange.asi`, the default
`Melange.ini`, `dinput8.dll` (Ultimate ASI Loader) and its licence in `THIRD_PARTY.md`, `Melange.exe`,
`tools\xomtool.exe`, the sample `Mods\`, `LICENSE`, `THIRD_PARTY.md` and an `INSTALL.txt` mirroring the README's
install steps. The version comes from `project(Melange VERSION x.y.z)` in `CMakeLists.txt`. `out\` is not
committed; the script prints the zip's SHA-256 so it can be posted alongside a GitHub release, and writes the
update manifest `out\melange-<version>.json` that must be attached to the release with the zip.

### Documentation site

`site\` is an Astro Starlight site, published to <https://jaminb.github.io/melange/> by
`.github/workflows/pages.yml` on every push to `main` and after a tag's `release.yml` run succeeds. `docs\*.md`, `README.md`
and `CODE_SIGNING.md` stay the source of truth: the site's prebuild syncs them (and renders the docs of every tag from
`v0.8.0` on, the `*.schema.json` references and the changelog from GitHub Releases) into gitignored folders, so edit
the docs here, never under `site\`. The site is the one place npm runs, only in that workflow, and nothing it
installs ships in a release. To preview it locally: `cd site; npm ci; npm run dev`. `npm run check` (also run on pull
requests that touch `docs\`, `src\lua\` or `site\`) fails when a function registered under `wum.*` in
`src\lua\` isn't documented in `docs\lua-api.md`; intentional internals go in `site\scripts\wum-coverage.allow.json`
with a reason.
