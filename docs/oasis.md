# Oasis

Oasis is Melange's local web app: a page in your browser that talks to the running game. It is served by
`melange.asi` itself, on `127.0.0.1` only, and nothing listens until you open it.

## Using it

- **Open it** from the overlay's *Oasis* panel ("Open Oasis"), the `Ctrl+Shift+O` hotkey, or the *Oasis/Open* menu
  item; `AutoStart=1` starts the server without any of that. The link has the form `http://127.0.0.1:8765/?k=...`.
- **The link carries a secret token.** The first visit swaps it for a session cookie and removes it from the address
  bar. Anyone with the link can use Oasis while the game runs, so do not share it. A new game session makes a new
  token. The overlay panel hides it behind a "Show" checkbox and has "Copy URL"; it is also written unmasked to
  `Documents\Melange\oasis_url.txt` for test scripts (deleted at the next start) and only ever masked (`k=abcd...`)
  in `Melange.log`.
- **Nothing outside this computer can connect.** The server binds `127.0.0.1` only, answers only requests whose
  `Host` is `127.0.0.1:<port>` or `localhost:<port>`, and accepts a WebSocket only from its own page's origin.
  It never sends CORS headers, so other web sites you visit cannot read from it.
- **Repeated bad tokens are slowed down.** After 10 failed requests in a minute, every further bad request in that
  window waits a second before it is answered, and one warning line a minute records the count. This is for
  visibility only; the token's 128 bits of entropy are the real control.
- If port 8765 is taken, the next free port up to `Port + PortRange - 1` is used.
- The overlay panel also lists connected clients with a *Kick* button, and the server's own stats (clients,
  channels, methods, RPC calls, auth failures).

### The panels

| Panel | What it does |
|---|---|
| **Logs** | The live log (the `log` stream) in a virtualised table of up to 50 000 records: filter by level, category and text, pause, follow the newest, open a record as a JSON tree. The source menu opens a past session's `events.jsonl`. |
| **Events** | Pick bus messages by name or `Prefix.*` and watch them arrive with their decoded payloads. Nothing is streamed until you pick something. The Counts view shows every message's rate from `bus.counts`. |
| **Console** | Lua, as the overlay console: the client environment, a mod's environment or the match. Enter runs, Shift+Enter adds a line, Tab completes, Up and Down recall your history (kept in the browser). Match code follows the console's rule: refused online unless `[LuaConsole] MatchConsoleOnline=1`. |
| **Game state** | Live worms, teams, match values and entities, with a map and an inspector ([Game state](#game-state)). Needs the game. |
| **Mods** | Enable and disable mods (content mods take effect after a restart), see load errors, and revoke Deep Desert. **Deep Desert is never granted from the browser**: a mod waiting for consent asks in the game's overlay. |
| **Store** | Browse the plugin store: search, categories, details with screenshots and changelogs, and install, update or remove with progress. The game does the downloading and checking; the page never contacts GitHub itself. Installs, updates and removes are refused in a lobby, a network game or a match. Needs the game. |
| **Settings** | Every `Melange.ini` key a module declares, with its default and whether it applies live or after a restart, plus the file as raw text. Saving changes that one line in place and keeps every comment and other byte. Secret keys (`[Thumper] GrantSalt`, `[AI] ApiKey`, `[NetKeys] *` and `[NetFeeds] SecContact`) show as `********`, are stored as DPAPI values (`dpapi:<base64>`), and `ini.set` stores one without echoing it back or logging it. `[Thumper] GrantSalt` cannot be changed, and `[Thumper] AutoGrantDeepDesert` can only be set to `0`. This hides the salt from the Settings page; it is not a defense against `RawInspect` (below), which can already read it as part of the process. |
| **Erg** | The map editor: open a copy of a multiplayer level, move spawn knots and objects, place oil drums and mines, set water, theme and time of day, and save the project. Needs the level service; the 3D view (three.js) loads only when a project opens. |
| **Replays** | The match recordings, a replay's timeline, and a viewer for desync bundles ([wormsign.md](wormsign.md)). |
| **Capture** | Frame captures (`.mcap`): the list, and a viewer with the calls, state, textures and programs ([capture-format.md](capture-format.md)). |
| **About** | Versions, the protocol, and the channels and methods the server offers. |

Tabs can be opened side by side (the ⧉ button next to a tab, or the command palette, `Ctrl+K`). The layout and the
colour theme (system, light or dark) are remembered by the browser. With `ReadOnly=1` every control that changes
something is disabled, the console included.

![The Logs panel showing a past session opened from the source menu, with one record expanded as a JSON tree](images/oasis/logs.png)

![The Mods panel listing client and content mods, a pending Deep Desert consent, and a Revoke button on a mod that already has it granted](images/oasis/mods.png)

![The Settings panel editing a declared Melange.ini key in place, with the grant salt masked](images/oasis/settings.png)

![The capture viewer's Summary tab for an opened .mcap file: the captured frame, scene and GPU facts, and call/texture/program counts](images/oasis/capture.png)

### Settings (`[Oasis]` in `Melange.ini`)

| Key | Default | Meaning |
|---|---|---|
| `Enabled` | `1` | Load the Oasis module. With `0`, nothing of Oasis runs. |
| `AutoStart` | `0` | Start the server when the game starts instead of on first open. |
| `Port`, `PortRange` | `8765`, `10` | The first port to try and how many to try. |
| `MaxClients` | `6` | Browser tabs (WebSocket clients) at once. |
| `ReadOnly` | `0` | Refuse every call that changes something (ini, mods, captures). |
| `RawInspect` | `1` | Allow the read-only memory view in the entity inspector. Anyone with the session cookie can read any address the process can, including Melange's own memory; set to `0` to turn it off. |
| `WebRoot` | *(empty)* | Serve the web app from this folder instead of the copy built into `melange.asi` (development; relative to the game folder). |
| `AutoOpen` | `0` | Also open a browser tab the moment the server starts (otherwise only the overlay button, hotkey and menu item open one). |
| `Hotkey` | `Ctrl+Shift+O` | Opens Oasis (starts the server if needed and opens exactly one browser tab); also *Oasis/Open* in the overlay menu. |

## Building the web app

The web app lives in `web/` (TypeScript and Preact) and is built into `melange.asi` as a zip. The toolchain is
portable and needs no npm:

```powershell
.\scripts\web\fetch.ps1     # once: Node.js and esbuild into tools\, the packages of web\web.lock.json into web\node_modules
.\build.ps1                 # type-checks, bundles and embeds the web app
.\scripts\web\test.ps1      # unit tests; add -Url <launch url> for the browser tests against a running game
.\scripts\web\test.ps1 -Panels   # plus every panel in headless Edge against a mock server (no game needed)
.\scripts\web\test.ps1 -Erg      # plus the Erg map editor in headless Edge (WebGL by SwiftShader) on synthetic levels
```

`web/test/e2e/mock-server.mjs` is a stand-in for the game's server that serves a built app and fakes the streams and
methods; `node web/test/e2e/mock-server.mjs --root web/dist` prints a link you can open by hand.

- `web/toolchain.lock.json` pins Node.js and esbuild by SHA-256. `web/web.lock.json` lists every package,
  transitive ones included, with its registry tarball, `sha512` integrity and licence.
- `fetch.ps1` downloads the tarballs straight from the registry, checks each against the lock, checks every licence
  against the allowlist (MIT, ISC, BSD-2-Clause, BSD-3-Clause, Apache-2.0, 0BSD), and unpacks them with the system
  `tar.exe`. No package manager runs and no install script executes. It also writes `THIRD_PARTY.md`.
- `scripts/web/lock.mjs` (under `tools\node\node.exe`) resolves new versions from the registry and rewrites
  `web.lock.json`; updating a dependency is a reviewed diff of that file.
- Without the toolchain, or with `-DMELANGE_WEB=OFF`, `melange.asi` embeds a one-page placeholder instead.
- The build is deterministic: the same sources and lock give the same bundle, and the bundle's build id is a hash of
  its inputs.

## Opening it

- **In the game:** press Ctrl+Shift+O (`[Oasis] Hotkey`), choose *Oasis > Open* in the overlay menu, or press *Open
  Oasis* in the Oasis panel. *Oasis > Map editor (Erg)* and the panel's *Open map editor* button open the browser
  straight on the Erg panel (`#/erg`).
- **From Melange.exe:** the *Oasis tools* and *Map editor (Erg)* buttons in the sidebar (see below).
- Any panel can be opened directly by adding `#/<panel id>` to the launch URL.

## Standalone: `Melange.exe`

`Melange.exe` ships next to `melange.asi` and serves the same app and protocol with the game closed: past session
logs, captures, and the mods and settings of the game folder it sits in.

```
Melange.exe [--game <dir>] [--browser] [--serve] [--web-root <dir>]
```

- It opens its own window (WebView2) on the game folder it was installed into, or `--game`. `--browser` opens the
  page in the default browser instead, and `--serve` runs the server without a window.
- `welcome.server` is `"standalone"`; `state`, `entities` and the other game-only channels and methods are absent
  (a live panel that needs them shows "game not running").
- **While a real Melange instance is running** (detected by the same `Local\Melange-<hash>` mutex the .asi holds),
  `mods.setEnabled` and `ini.set` are refused with `-32003`: the running game owns those files. With the game
  closed, `Melange.exe` writes them itself (`Mods\thumper-state.json`, `Melange.ini`) the same way the overlay would.
- `--web-root <dir>` serves a folder instead of the embedded bundle (development).
- The window is the launcher, not the Oasis shell. Its sidebar has *Play with your phone*, and under *For tinkerers* the *Oasis tools* and *Map editor (Erg)* buttons, and
  Home has a *Make a map* card: each calls `launcher.openOasis {panel?}`, which opens the server's token URL in the
  default browser, with `#/<panel>` appended when a panel id is given. On a launcher server a URL whose hash starts
  with `#/` shows the regular shell on that panel instead of the launcher, except the launcher's own `#/plugins...`
  (the Import page).
- `mods.list` reads every `Mods\<id>\spice.json` and resolves them exactly as the game would (`spice::Resolve`); a
  Deep Desert mod already granted in-game still shows Enabled, but granting it is not possible from here (Decision
  4: the browser can revoke Deep Desert but never grant it, and standalone has no consent dialog to show).

## Web panels from modules and mods

A C++ module (`melange::oasis::AddWebPanel`) or a client mod (`wum.web.panel`, see `lua-api.md`) can add a page of
its own, served at `/ext/<id>/` and embedded by the shell in `<iframe sandbox="allow-scripts">`. That frame has an
opaque origin: no cookie, and no same-origin `fetch`, so it cannot reach `/ws` or anything else in the app directly
(`/ext/*` therefore does not itself require the token or cookie either — the frame could never present them, and
its content is the same non-secret bundle already inside `melange.asi`; the same goes for the bridge script
`/app/ext.js`). Its own JSON API goes through that script and `postMessage` to the shell, which allows only the
panel's own `mod.<id>.*` channels and methods
plus read-only `state` and `log`, and enforces that from the trusted side, not from inside the frame.

## Writing a panel

Panels are TypeScript modules under `web/src/panels/<name>/`. Each registers itself and is loaded on first open:

```ts
import { registerPanel } from "../../sdk/panels";
registerPanel({ id: "hello", title: "Hello", order: 50, needs: ["game"], load: () => import("./Hello") });
```

```tsx
// Hello.tsx
import { render } from "preact";
import type { Client } from "../../sdk/client";
export function mount(el: HTMLElement, c: Client) {
  const off = c.subscribe<{ n: number }>("mod.hello.ticks", undefined, (m) => { el.textContent = `tick ${m.n}`; });
  return () => { off(); render(null, el); };
}
```

A panel imports only from `web/src/sdk/` and its own folder. `sdk/ui` has a virtualised table, a JSON tree, a filter
bar and a split pane.

## Adding channels and methods from C++

`melange/oasis.h`:

```cpp
#include "melange/oasis.h"
namespace oasis = melange::oasis;

oasis::ChannelId g_ticks = oasis::AddChannel("mod.hello.ticks");
void OnFrame() {
    if (oasis::HasSubscribers(g_ticks)) oasis::Publish(g_ticks, "{\"n\":42}");  // costs one atomic load when unwatched
}

void Echo(const oasis::Call& c, oasis::Result& r, void*) { r.json = std::string(c.paramsJson); }
oasis::AddMethod("hello.echo", &Echo, nullptr);  // runs on the main thread, in the Frame event
```

- `Publish` copies the message into each subscriber's queue and never blocks. Each client has a bounded queue per
  channel: `DropOldest` drops from the front and tells the client how many it missed; `Coalesce` keeps only the latest.
- Methods run on the main thread by default, at most 0.5 ms of them per frame; `kRpcServerThread` runs one on the
  server thread instead (it must not touch the game). A method that faults three times is disabled.
- `kRpcMutating` methods are refused when `ReadOnly=1`.
- `oasis::IsPhoneHelper(client)` (`src/oasis/phone_client.h`): the call comes from the phone companion's helper, a native
  connection (the launch token, no `Origin`) whose `hello` said `"client":"melange-phone"`. A page or a panel never is; another
  program of the same Windows user can be, and gains nothing it did not have (docs/phone-protocol.md section 13).

## Protocol (version 1)

### HTTP

HTTP/1.1 with keep-alive, `GET` and `HEAD` only. Requests have no body; `Transfer-Encoding`, folded header lines,
a duplicate `Host`, control characters and non-ASCII bytes in the target are refused with 400, more than 64
headers or 16 KB of them with 431 or 413.

| Route | Auth | Response |
|---|---|---|
| `GET /?k=<token>` | token | sets the session cookie, `303 /` |
| `GET /`, `/app/*` | cookie (`/app/ext.js`: none) | the app; `ETag`, `Cache-Control: no-cache`; `.gz` copies sent as-is to clients that accept gzip |
| `GET /ws` (upgrade) | cookie + Origin, or `?k=` with no Origin | WebSocket |
| `GET /captures/<name>.mcap` * | cookie | a capture file, `Range` supported |
| `GET /replays/<name>.wsr\|.zip` * | cookie | a match recording or a desync bundle |
| `GET /store/shots/*` * | cookie | store screenshots ([Store](#store)) |
| `GET /import/previews/*` * | cookie | previews of imported maps (Melange.exe only) |
| `GET /ext/<panel>/*` * | none (see below) | a module's or mod's web panel, sandboxed |
| `GET /logs/<session>/<file>` * | cookie | past session logs |
| `GET /erg/assets/<key>.glb\|.png` * | cookie | an Erg preview (a detail's mesh or a theme's material atlas); `key` only from `level.palette` or `level.load`, `ETag` = the cache key, `Cache-Control: private, max-age=86400` |
| anything else | - | 404 |

Routes marked * are added by the providers that serve them.

Every response carries `Content-Security-Policy` (`default-src 'self'`, `frame-ancestors 'none'`, ...),
`X-Content-Type-Options: nosniff` and `Referrer-Policy: no-referrer`, and never any `Access-Control-*` header. The
session cookie is `oasis_s_<port>` (named per port, since 127.0.0.1 has no per-port cookie jar and two Oasis
processes would otherwise overwrite each other's cookie), `HttpOnly; SameSite=Strict; Path=/`.

### WebSocket

RFC 6455 version 13. Client frames must be masked; no extensions; text messages must be valid UTF-8; fragmented
messages are reassembled up to 1 MB; control frames are at most 125 bytes. The server pings after 20 s of silence
and closes after 60 s without an answer.

Every message is one JSON object with a `t` member:

| `t` | Direction | Members |
|---|---|---|
| `hello` | client -> server | `proto` (1), `build` (the page's build id), `client` |
| `welcome` | server -> client | `proto`, `build`, `server` (`game` or `standalone`), `caps` (feature set: `["launcher"]` in Melange.exe), `game` (`exeBuild`, `melange`), `channels`, `methods`, `panels`, `limits` |
| `bye` | server -> client | `reason`, `want`: sent before a protocol refusal |
| `sub` | client -> server | `ch`, `filter` (object, optional), `id` (optional; acknowledged by `res`) |
| `unsub` | client -> server | `ch`, `id` (optional) |
| `ev` | server -> client | `ch`, `seq`, then `d` (one value) or `b` (a batch; the items have `seq`, `seq+1`, ...) |
| `drop` | server -> client | `ch`, `n` (messages this client missed), `why` (`queue` or `rate`) |
| `call` | client -> server | `id` (integer chosen by the client), `m` (method), `p` (object, optional) |
| `res` | server -> client | `id`, `r` (the result) |
| `err` | server -> client | `id` (or `null`), `code`, `msg`, `data` (optional) |

The client sends `hello` first; anything else first closes the socket with 4002. `seq` counts every message a
client was due on a channel, dropped ones included, so a gap equals the `n` of the preceding `drop`. Batches are
flushed at most every 50 ms per channel. `res` and `err` are never dropped.

`proto` rises only for a breaking change to this envelope. New channels, methods and members are additive: readers
ignore members they do not know, and clients check `welcome.channels` and `welcome.methods` before using a feature.
A page whose `build` differs from the server's reloads once.

Error codes: `-32600` bad envelope, `-32601` unknown method, `-32602` bad parameters, `-32000` refused by policy
(`msg` says why), `-32001` not in a match or game not running, `-32002` busy (at most 16 queued calls per client),
`-32003` read-only, `-32004` the handler faulted.

Close codes: 4000 closed by the game (the page reconnects), 4001 protocol version, 4002 no hello, 4003 auth,
4008 the client stopped reading, 4029 too many clients.

### Core methods

| Method | Result |
|---|---|
| `sys.ping` | `{frame, ms}`: the game's frame counter and the server's clock |
| `bus.names` | `[{id, name, posts, deliveries}]`: every registered engine message name and its counts |
| `log.sessions` | `[{id, files, bytes}]`: the 20 most recent log sessions, newest first, the current one included; their files are served at `/logs/<id>/<file>` |

### Launcher (Melange.exe only)

These methods are available only when Melange.exe is running (the welcome message includes `"caps": ["launcher"]`). The launcher runs on its own threads; methods are tagged with their thread: `M` = main (UI thread), `S` = server, `W` = setup worker (I/O and hashing). `!` = mutating (refused with `ReadOnly=1`). A new `setup` channel publishes status changes and progress during transactions.

| Method | Params → result | Notes |
|---|---|---|
| `launcher.state` | `{}` → `LauncherState` | `LauncherState`: `{version, firstRun, gameDir \| null, theme: "system"\|"light"\|"dark", webview: bool, elevated: bool, protected: string[], resume?}`; `protected` lists folders where writes are forbidden (test safety); `resume` is the `setup.elevate` action this elevated run should pick up. |
| `launcher.quit` ! | `{}` → `{}` | Closes Melange.exe (the button on Restore vanilla's last screen). Files Restore vanilla couldn't delete because this process uses them (its own `Melange.exe` in the game folder) are deleted once it has exited. |
| `launcher.setTheme` ! | `{theme: "system"\|"light"\|"dark"}` → `{}` | Saves to `launcher.json` and updates the window caption's dark mode. |
| `launcher.launch` | `{}` → `{how: "steam"\|"exe"\|"after-build", laa?}` | Starts the game via `steam://rungameid/70600` (Steam installs) or `WormsMayhem.exe` directly (GOG/other). For a Steam copy it then presses Play once in the game's own launcher; a paired phone's helper is started too. `after-build`: map packs are built first ([erg.md](erg.md#building-map-packs-automatically)); the game then starts by itself and the `maps` channel sends `{launch: {ok, error?}}`. |
| `launcher.openOasis` | `{panel?}` → `{}` | Opens the Oasis shell in the default browser, on `panel` when given. |
| `launcher.phone.status` | `{}` → the helper's status | Melange 0.21. Plus `view` (`"ask"`, `"asking"`, `"allowed"`: Windows' permission for the live picture) and `viewSaid` (`""`, `"refused"`, `"failed"`). With no helper running: `{running: false, paired, message}`. |
| `launcher.phone.connect` !, `launcher.phone.forget` ! | `{}` | *Connect phone* (the code then appears in the status) and *Forget phone*. |
| `launcher.phone.allowView` !, `launcher.phone.stopView` ! | `{}` | *Allow* and *Turn off* for the live picture. |
| `maps.status` | `{}` → `{enabled, active, step, of, current, waitingLaunch, packs: [{id, name, state, error?}]}` | The enabled map packs that ship source and their build state (`built`, `missing`, `stale`, `failed`, `queued`, `building`); `enabled` is `[Erg] AutoBuildMaps`. The `maps` channel pushes `{status}` on every change. |
| `launcher.openPath` | `{what: "game"\|"logs"\|"backup"\|"export"\|"incompatible", id?, folder?}` → `{}` | Opens a folder in Explorer: the game folder, the Melange logs folder, a backup by id, or `Mods\.incompatible` (with `folder`, a sweep notice's `.incompatible\<name>`). `export` shows the zip the last `launcher.exportLogs` wrote, selected. |
| `launcher.exportLogs` | `{reveal?: bool}` → `{path, bytes, entries, onDesktop, sessionId \| null, pid}` | Zips the last game's logs (the newest session folder, the recordings and desync bundles its pid wrote, dumps and engine logs from its time window, `launcher.log`) to the Desktop, else `Documents\Melange\exports`, with the same redaction as the in-game export, then shows it selected in Explorer unless `reveal` is false. `-32002` while another export runs. |
| `launcher.shortcuts` ! | `{startMenu: bool, desktop: bool}` → `{}` | Creates Start menu and/or desktop shortcuts to Melange.exe in the game folder. |
| `setup.detect` | `{}` → `{candidates: Candidate[]}` | Locates game folders (Steam, GOG, saved, or manually browsed). Each `Candidate`: `{path, source: "saved"\|"self"\|"steam"\|"gog"\|"manual", library?, check: GameCheck}`. `GameCheck` includes the exe's size, SHA-256 hash (if readable), and verdict: `"ok"`, `"wrongBuild"`, `"noExe"`, `"notFound"` or `"unreadable"`. |
| `setup.browse` | `{start?: string}` → `{path \| null, hint?: "child", child?: string}` | Shows a folder picker (Windows native dialog, UI thread). `hint: "child"` when the user picked a parent folder. |
| `setup.validate` | `{path}` → `GameCheck` | Checks a game folder: exe presence, size, timestamp, SHA-256, and build verdict. |
| `setup.select` ! | `{path, save: bool}` → `SetupStatus` | Selects a game folder for this run (and saves it if `save: true`). Refused unless verdict is `ok`. |
| `setup.status` | `{}` → `SetupStatus` | Game folder state: loader identity and version, Melange state and last-load time, duplicates, legacy files, backups. `SetupStatus`: `{game: GameCheck \| null, running, melangeLoaded, loader: {state: "none"\|"ual"\|"other", dll?: DllInfo}, otherLoaders: DllInfo[], melange: {state, version?, path?, duplicates: string[], lastLoad?: {at, version}}, ini: {present, missingKeys}, legacy: string[], payload: {ok, version, missing: string[], fromGameFolder}, backups: [{id, created, action, files: [{path, op, description?}]}], install?: {...}}`. |
| `setup.plan` | `{action: "install"\|"repair"\|"uninstall", replaceLoader?, allowDowngrade?, removeData?}` → `Plan` | Previews changes: the steps that would be taken, their reason, and any choice needed (e.g. which loader to replace). `Plan`: `{planId, steps: [{op, path, detail}], needsChoice?: "loader", refused?: string}`. |
| `setup.apply` ! | `{action, ..., planId}` → `ApplyResult` | Executes the plan if unchanged. Reports progress on the `setup` channel. `ApplyResult`: `{ok: true, backupId?, status: SetupStatus}` on success, or an error code (`-32010` needs elevation, `-32012` rollback failure). |
| `setup.restore` ! | `{backupId}` → `ApplyResult` | Restores a previous installation from a backup as a transaction. |
| `setup.deleteBackup` ! | `{backupId}` → `{}` | Deletes a backup (no undo). |
| `setup.setMelangeEnabled` ! | `{on: bool}` → `SetupStatus` | Disables Melange by renaming `melange.asi` ↔ `melange.asi.off` (the game runs vanilla). |
| `setup.vanillaPlan` | `{}` → `VanillaPlan` | Restore vanilla's preview: every file in the game folder not in the stock #1077 list (embedded in Melange.exe), minus game-written files (`local.cfg`, `Default.cfg`, `steam_appid.txt`, `user.cfg`, `*.csh`, `XOM*-*.log`, `Net_*.log`, `Redist\`). `VanillaPlan`: `{planId, refused?, groups: [{id: "melange"\|"renewation"\|"wumpatch"\|"loader"\|"reshade"\|"specialk"\|"dgvoodoo"\|"mousefix"\|"asi"\|"other", label, files}], files, bytes, sample: string[], replays: string[], replaysDir, modified: string[], modifiedCount, missing: string[], missingCount, overwrites, verify, store, selfInGame}`. `modified`/`missing`: stock files whose size differs or that are gone; `verify` when there are any, or a framework that overwrites stock files (Renewation HD, WUMPatch) was found. Refused (with `refused`) like `setup.plan`: wrong build, game running, protected folder. |
| `setup.vanillaApply` ! | `{planId}` → `VanillaResult` | Moves `*.wsr` and `desync-*.zip` to `Documents\Melange\replays` (never overwriting), then deletes the planned files permanently (no backup) and the non-stock folders left empty. Then `launcher.json` forgets the game folder, first run, default plugins and the last update check (theme, window and other preferences stay), staged updates are deleted, and with `verify` on a Steam install `steam://validate/70600` is opened. `VanillaResult`: `{ok, deleted, dirsRemoved, moved: [{from, to}], replaysDir, failed, modified, missing, verify, verifyStarted, store, selfPending}`. Errors: `-32013` plan changed, `-32010` needs elevation (`setup.elevate {resume: "vanilla"}`), `-32012` some files could not be deleted, `-32002` busy. |
| `setup.elevate` | `{resume: "install"\|"repair"\|"uninstall"\|"restore:<id>"\|"vanilla"}` → `{}` (then exits) | On Windows, elevates to administrator, re-runs the launcher with `--game <dir> --resume <action>`, and exits the current process. |
| `plugins.settings` | `{id}` → `{decl: Setting[], values, defaults}` | Declaration and current values of a plugin's settings. `Setting`: `{key, type: "bool"\|"int"\|"float"\|"string"\|"enum", label, default, min?, max?, options?: string[], help?, optionLabels?: Record<string, {label, help?}>}`. |
| `plugins.setSettings` ! | `{id, values: Record<string, value>}` → `{values}` | Writes settings to `Melange.ini [Mod.<id>]`, with validation. Errors: `-32602 {key, why}` for type/range/enum failures. |
| `plugins.resetSettings` ! | `{id}` → `{values}` | Resets to the user's default or the declared default. |
| `defaults.get` | `{}` → `Defaults` | The user's default set of plugins and their settings. `Defaults`: `{plugins: [{id, enabled, settings: Record<string, value>}], seeded: bool}`. |
| `defaults.set` ! | `Defaults` → `Defaults` | Saves the user's defaults. |
| `recommended.get` | `{}` → `{source: "index"\|"builtin", items: Recommended[]}` | The recommended plugins (from the store index, or a built-in fallback if offline). `Recommended`: `{id, name, description, why, settings, installed, compatible, reason?, decl?: Setting[]}`. |
| `recommended.apply` ! | `{items: [{id, settings}], saveAsDefaults: bool}` → `{queued: string[]}` | Installs and enables the selected recommended plugins. Reports progress on the `store` channel. `queued` lists the plugin ids being downloaded. |

Channel `setup`: `{status: SetupStatus}` on every change (folder selection, game start/stop, file changes), and `{progress: {action, step, of, label}}` during a transaction (each step's name, current step number, total steps).

Melange updating itself ([developer guide](developer-guide.md#updates)):

| Method | Params → result | Notes |
|---|---|---|
| `update.status` | `{}` → `UpdateStatus` | `UpdateStatus`: `{current, phase: "idle"\|"checking"\|"downloading"\|"ready"\|"current"\|"error", latest?, htmlUrl?, progress?: {got, total}, error?, lastCheck?, applied?: {ok, gameUpdated, version, message, at, warnings}, auto}`. `auto`: *Check for updates automatically* (`update.setAuto`). `ready`: a newer release is downloaded and verified. `error` only follows a check you asked for; the automatic one at start fails silently. `applied` is what the last *Restart to update* did, reported once by the launcher that started after it. |
| `update.check` | `{}` → `UpdateStatus` | Looks at GitHub's latest release now, and downloads it in the background if it is newer (a no-op while a check runs). Works with automatic checks off. |
| `update.setAuto` ! | `{on: bool}` → `UpdateStatus` | Turns automatic checks on or off: the launcher's at start (`autoUpdate` in `launcher.json`) and the game's daily one (`[Update] CheckInGame` in the game folder's `Melange.ini`, written when it disagrees and the file exists; a running game reads it at its next start). On also checks now. Publishes on `update`. `-32002` while another setup change runs. |
| `update.apply` ! | `{}` → `{}` (then exits) | Starts the downloaded `Melange.exe` with `--apply-update` and closes this one. Refused (`-32000`) with nothing ready or while the game runs ("Close the game to update."), `-32002` while another setup change or an import runs. |

Channel `update`: `{status: UpdateStatus}` on every change, including download progress (at most 4 a second).

Settings › Display ([developer guide](developer-guide.md#display)):

| Method | Params → result | Notes |
|---|---|---|
| `display.get` | `{}` → `DisplayState` | `DisplayState`: `{monitor: {w, h}, modes: [{w, h}], windowed: {w, h} \| null, source: "local"\|"default"\|"none", localCfg, exclusive, fullscreen, enabled, hotkey, melangeIni, running, refused?}`. `monitor`: the primary monitor in pixels; `modes`: its display modes and the common 16:9 sizes no larger than it, largest first; `windowed`: the `/W` `/H` the game opens at (`local.cfg` over `Default.cfg`, `source` says which); `exclusive`: `/FS` is in `local.cfg`; `fullscreen`, `enabled`, `hotkey`: `[Display]` in `Melange.ini`; `refused`: why `display.set` would be refused now (the game runs, no folder). |
| `display.set` ! | `{fullscreen: bool, width, height}` → `DisplayState` (+ `removedFs: true`) | Writes `/W` `/H` into `local.cfg` (everything else in it kept; created when missing) and `[Display] Fullscreen` into `Melange.ini` (and `Enabled=1` when turning it on). Turning fullscreen on removes `/FS` from `local.cfg`, and the result says so with `removedFs`. Refused (`-32000`) while the game runs, and for fullscreen without a `Melange.ini`; `-32602` for a size under 640x480 or not whole pixels; `-32002` while another setup change runs. |
| `launcher.laa.get` | `{}` → `LaaState` | `LaaState`: `{enabled, active, byMelange, melangeIni, running, refused?}`. `enabled`: `[Game] LargeAddressAware` in `Melange.ini`; `active`: `WormsMayhem.exe` has the large-address-aware (4 GB) bit; `byMelange`: `Melange\laa.json` exists, so Melange set it and may clear it; `refused`: why `launcher.laa.set` would be refused now. |
| `launcher.laa.set` ! | `{enabled: bool}` → `LaaState` | Writes `[Game] LargeAddressAware` and sets or clears the bit on a checked copy of the exe that is swapped in (supported build only; clearing needs the marker). Refused (`-32000`) while the game runs, without a `Melange.ini`, for an unsupported exe, or when the swap fails; `-32010` when Windows denies the write; `-32002` while another setup change runs. |
| `ai.status` | `{}` → `AiState` | Melange 0.18, Melange.exe only (like the other `ai.*` methods). `AiState`: `{backend, active, model, claude: {found, version?, path?}, apiKey, melangeIni, running, refused?}`. `backend` is `[AI] Backend`; `active` is what the game would use (`claude-code` when found, else `api` with a key, else `none`); `apiKey` is `set`, `unset` or `unreadable` (stored by another Windows account), never the key. |
| `ai.setKey` ! | `{key}` → `AiState` | Melange.exe only. Stores the key as `[AI] ApiKey = dpapi:...`. Refused (`-32602`) when it does not look like an Anthropic key (`sk-ant-`, no spaces), and (`-32000`) while the game runs, without a `Melange.ini` or while the write gate is closed. |
| `ai.clearKey` ! | `{}` → `AiState` | Melange.exe only. Empties `[AI] ApiKey`; refused like `ai.setKey`. |
| `ai.testKey` | `{}` → `{ok, state, message}` | Melange.exe only. `GET https://api.anthropic.com/v1/models` with the stored key (free). `state`: `ok`, `refused` (401 or 403: "Key refused by Anthropic.") or `error` (unreachable, or another status). |

### Console, mods and settings

| Method | Params → result | Notes |
|---|---|---|
| `lua.eval` | `{target: "client"\|"match"\|"mod", mod?, code}` → `{ok, text}` | Main thread, one per frame across clients; `code` at most 64 KB; `=expr` is shorthand for `return expr`. A Lua error is `ok:false` with the message. `match` outside a match is `-32001`, and refused online (`-32000`, the console's reason) unless `[LuaConsole] MatchConsoleOnline=1`. Refused with `ReadOnly=1`. |
| `lua.complete` | `{target, mod?, prefix}` → `[string]` | The names that can follow the last `.` or `:` of `prefix`. |
| `mods.list` | `{}` → `[ModInfo]` | `ModInfo`: `{id, name, version, authors, dir, kind: "client"\|"content", state, reason, on, restartRequired, implicitManifest, hasClient, hasSim, deepDesert: {declared, granted}, order, source: "store"\|"local", sandbox?: {loaded, error, mcpError, callbacks, disabledCallbacks, faults, bytes}}`. `state` is `enabled`, `disabled`, `blocked`, `pending-consent`, `incompatible` or `restart-required` (Melange.exe uses the same names). `source` is `store` for a plugin with a record in `Mods\.store\installed.json` or a map pack a Store importer made. Melange.exe also lists a folder whose `spice.json` does not parse, as `incompatible`. |
| `mods.setEnabled` | `{id, on}` → `ModInfo` | As the overlay's checkbox: persisted; client-only mods apply at once, content mods at the next launch. Enabling a Deep Desert mod does not grant it: the consent prompt appears in the game. |
| `mods.revokeDeepDesert` | `{id}` → `ModInfo` | There is no method to grant Deep Desert. |
| `mods.view` | `{}` → `{showLocal, notices: [Notice]}` | What the Mods pages show beside the list: whether local plugins are listed (`thumper-state.json` `showLocal`, off by default) and the compatibility sweep's notices, oldest first. `Notice`: `{key, id, name, version, action: "quarantined"\|"removed"\|"updated"\|"failed", reason, melange, at, folder, detail, text}` (`folder` is `.incompatible\<name>` for a quarantined plugin; `text` is the line to show). Also in Melange.exe. |
| `mods.setShowLocal` | `{on}` → `mods.view` result | Display only: a hidden local plugin keeps its switch and still loads. Melange.exe refuses it while the game runs. |
| `mods.dismissNotice` | `{key?}` → `mods.view` result | Without `key`, every notice. Also in Melange.exe. |
| `ini.get` | `{}` → `{path, encoding, text, keys}` | `keys`: `[{section, key, def, live, declared, current, line?}]`, every declared key plus the undeclared ones in the file; `def` is `null` for undeclared keys and `current` is `null` for keys missing from the file. The grant salt reads `********`. |
| `ini.set` | `{section, key, value}` → `{live, restart, changed}` | One line is changed in place (indentation, spacing, key spelling and an inline `; comment` kept) or added after the section's last key, and the file is replaced atomically in its own encoding. The key must be declared, present in the file, or in a `[Mod.<id>]` section. Values cannot contain line breaks or `;` or start or end with a space. `[Thumper] GrantSalt`, and `[Thumper] AutoGrantDeepDesert` other than `0`, are refused (`-32000`). |

### MCP tools

Melange 0.18. The tools of the mods in `[AI] ToolMods` and the core tools ([mcp.md](mcp.md)).

| Method | Params -> result | Notes |
|---|---|---|
| `mcp.tools` | `{}` -> `{available, rev, phase, tools: [{name, title, description, inputSchema, annotations: {readOnlyHint, destructiveHint, idempotentHint}, mod, mutating, available, why?}], instructions}` | Main thread. Melange.exe answers `{available: false, why, tools: []}`. See [mcp.md](mcp.md). |
| `mcp.call` | `{name, arguments?, job?}` -> `{content: [{type: "text", text} or {type: "image", data, mimeType}], structuredContent?, isError}` | Main thread. A bad name, bad arguments, an unavailable tool or a Lua error is an `isError` result, not an RPC error. A mutating tool is refused with `-32003` when `ReadOnly=1`. Melange.exe answers `-32001`. |

The `mcp` channel sends `{rev}` to a new subscriber and again whenever the tool list or what is available changes (a mod load, reload or unload, a phase change, `[AI] ToolMods` or `[Testing] Enabled`) (Coalesce).

The `mods` channel sends the whole `mods.list` result to a new subscriber and again on every change (Coalesce).

### Store

The plugin store's methods are game-only. Each mutating method returns at once and the work runs on the Store's own
thread, reporting on the `store` channel; the `mods` channel reports what changed in `Mods\` afterwards. Install,
update and remove are refused (`-32000`, with the reason) in a lobby, a network game, a match, while a level loads or
an Erg Test runs, and with `-32002` while another one is running. Mutating methods are refused with `-32003` under
`ReadOnly=1`.

| Method | Params → result | Notes |
|---|---|---|
| `store.status` | `{}` → `Status` | `Status`: `{enabled, indexUrl, customIndex, fetchedAt, offline, serial, plugins, job: {phase, id, version, bytes, total, message}, gate, fetching, haveIndex, rollback, busy, error, pending, notices}`. `gate` is `""` or why changes are refused right now. |
| `store.refresh` | `{}` → `{started}` | Fetches the list (a no-op while a fetch runs). The panel calls it when it opens; nothing is fetched before that. |
| `store.list` | `{query?, category?, filter?: "all"\|"installed"\|"updates", incompatible?}` → `[Item]` | `Item`: `{id, name, authors, description, categories, kind: "client-only"\|"content", unsafe, licence, latest, compatible, size, installed: {version, managed, state, enabled} \| null, action: "install"\|"update"\|"remove"\|"none", canRemove, state, reason, error}`. Updates first, then by name. |
| `store.details` | `{id}` → `Item` + `{homepage, permissions: {unsafe, filesystem}, content, dependencies, conflicts, screenshots: [{n, caption, ready}], versions: [{version, released, melange, size, changelog, yanked, compatible}], dependants, conflictsEnabled, plan: [{id, version}], planError}` | Starts fetching the plugin's screenshots; each one arrives as a `store` event. |
| `store.install` | `{id, version?, enable?: true, replaceManual?: false}` → `{started}` | Dependencies in `plan` are installed first. A copy of the mod put in `Mods\` by hand is replaced only with `replaceManual`. |
| `store.update` | `{id}` → `{started}` | Store-installed plugins only. |
| `store.remove` | `{id, deleteData?: false}` → `{started}` | `deleteData` also removes `[Mod.<id>]` from `Melange.ini` and the mod's saved data. |
| `store.cancel` | `{}` → `{cancelled}` | Download phase only. |
| `store.openHomepage` | `{id}` → `{}` | Opens the listing's `https://` homepage in the default browser on the game's PC. |

The `store` channel (Coalesce) sends `{phase, id, version, bytes, total, message, pending, fetching, busy, gate, serial,
shots, shot?}`; `phase` is `idle`, `fetching`, `downloading`, `verifying`, `installing`, `removing`, `done` or
`error`. `GET /store/shots/<id>/<n>` serves a screenshot the game has already fetched and verified (404 before
that), with the same cookie as the app.

### Local content importers

Plugins can declare a recipe to import content (such as maps) from a download or local file on the player's machine. Every importer is driven through these RPC methods. See [importers.md](../docs/importers.md) for the recipe schema and safety model.

| Method | Params → result | Notes |
|---|---|---|
| `import.list` | `{}` → `{importers: Importer[]}` | Every installed plugin with a valid recipe |
| `import.status` | `{plugin}` → `Importer` | Status of one importer |
| `import.browse` | `{plugin}` → `{path, name, size}` or `{cancelled: true}` | Native file picker for `.zip` files |
| `import.start` | `{plugin, source: {kind: "download", id} \| {kind: "file", path}, keepZip: bool, accepted: true}` → `{started: true}` | Start an import; progress on the `import` channel. `accepted: true` confirms the disclosure. File paths come only from `import.browse`. |
| `import.cancel` | `{plugin}` → `{cancelling: bool}` | Stop the current job |
| `import.maps` | `{plugin}` → `{maps: Map[], packs: Pack[]}` | Maps and packs from the current import, filtered and categorized per the recipe |
| `import.setHidden` | `{plugin, files: string[], hidden: bool}` → `{hidden: number}` | Show or hide maps by file name |
| `import.setPacks` | `{plugin, packs: [{id, enabled}]}` → `{packs: Pack[]}` | Enable or disable packs (changes online matching) |
| `import.uninstall` | `{plugin, deleteZip?: bool}` → `{removed: string[]}` | Remove all imported packs |
| `import.deleteZip` | `{plugin}` → `{freed: bytes}` | Delete the cached download |

The `import` channel (Coalesce) publishes `{importers: [Importer]}` on subscribe and `{job: Job}` on every phase change and at most every 200 ms during transfer/building; see [importers.md](../docs/importers.md) for the `Job` shape.

The streams (`log`, `bus`, `state`, ...) and the other methods are listed in `welcome` as their providers load.

### Streams (`log`, `bus`, `net`, `lobby`, `stats`)

| Channel | Payload (`d`/`b`) | Filter | Overflow |
|---|---|---|---|
| `log` | `{seq, lvl, cat, ts, j}` (`j`: the raw jlog line); backlog of the last 500 matching records on subscribe | `minLevel`, `cats` (list), `text` (substring, matched against the raw line) | DropOldest + `drop` |
| `net` | as `log`, restricted to the `net` and `handshake` categories | as `log` | DropOldest + `drop` |
| `bus` | `{seq, frame, name, cls, path, handle, d?}` (`d`: `bus::Decode`'s fields, when the filter asks for it and a decoder exists) | `names` (required: exact name or `Prefix.*`), `path` (`"post"`; only Post is hooked), `decode` | DropOldest + `drop` |
| `bus.counts` | `{name: delta}` for every name whose post+deliver count changed, once a second | - | Coalesce |
| `lobby` | `{inLobby, local: {hash, contentMods, modMessages, vanilla}, peers: [{steamId, name, status, hash16, version}]}`, on change and at least once a second | - | Coalesce |
| `stats` | `oasis::GetStats()` plus `render::GetTiming()` (`busyMsP50`, `busyMsP95`, `fps`, `frames`), once a second | - | Coalesce |

The `bus` channel's hook is installed only while at least one client subscribes to it, and only messages named by
some subscriber's filter reach it at all (`Camera.HasUpdated` included). `bus.counts` reads the bus module's own
always-on counters, so it costs nothing extra to keep the hook installed or not.

### Rules (`rules.*`, the `rules` channel)

Melange 0.18. The rules of a match ([rules.md](rules.md)) for the test harness and the erg-mcp planner. They use the same registry,
validator, draft file and presets folder as `wum.rules`, so a document set here is what a Lua mod reads with
`wum.rules.draft()`. Game only (`Melange.exe` lists them as unavailable). A document (`doc`) is the authoring document
as an object or as its JSON text. The writes are refused when `[Oasis] ReadOnly=1`.

| Method | Params → result | Notes |
|---|---|---|
| `rules.schema` | `{}` → `{schema, registry}` | `schema`: the generated JSON Schema of this machine's registry (as `wum.rules.schema()`). `registry`: `{modes: [{id, title, blurb, scheme, mod, kind, available, why?, requires, settings}], mods: [{id, name, version, enabled, match: [setting]}]}`; a setting is `{key, type, default, min?, max?, step?, unit?, options?, label, help?}`. |
| `rules.get` | `{}` → `{rev, draft, resolved, hash16, valid, errors?, active, lobby, match}` | `draft`: the host's authoring draft (`null` = none) at revision `rev`; `resolved` and `hash16` are its resolved form (`valid` false and `errors` when it no longer validates). `active`: the local "use these rules" switch. `lobby`: as `wum.rules.lobby()` (`inLobby, owner, hash16, mode, doc, ourAck, pending, holding, why, status, mismatches, members`). `match`: the frozen document of the coming or running match `{hash16, source, mode, doc}`, or `null`. |
| `rules.validate` | `{doc}` → `{ok, errors, resolved, hash16}` | `errors`: `[{path, code, message, min?, max?, allowed?}]`, one per problem with the path of the value (`scheme.TurnTime`, `weapons.Bazooka.ammo`, `mods.<id>.<key>`). Nothing is stored. |
| `rules.set` | `{doc, source?, baseRev?}` → `{ok, rev, hash16, source}` | Makes `doc` the draft. Offline, or on the lobby owner only: a joiner gets the error `not-host`. `baseRev` (default: the current revision) makes a stale write fail with `conflict`. `source` (at most 40 printable ASCII characters, default `rpc`) names the writer: mods on `melange.rules` receive `{type = "external", source, rev}` within a second, after the `draft` event, and the `rules` channel carries the same. |
| `rules.presets.list` | `{}` → `[{slug, name, mode, changes?, modified, bytes, valid, errors?}]` | The files of `<[Rules] Dir>\presets`, the same as `wum.rules.presets.list()`. |
| `rules.presets.get` | `{slug}` → `{slug, name, doc}` | |
| `rules.presets.save` | `{name, doc, overwrite?}` → `{ok, slug}` | Validates first. The file is written through a temporary file and a rename. |
| `rules.presets.delete` | `{slug}` → `{ok}` | |

A failed call is a JSON-RPC error whose `message` is the code and whose `data` has the detail: `invalid` (`-32602`,
`data.errors` as above), `conflict` (`data.rev`), `not-host`, `not-ready` (the registry is not built: `[Rules] Enabled=0`
or too early), `io`, `not-found`, `exists`, `full`, `bad-name`.

The `rules` channel has no filter. A new subscriber first gets `{type: "snapshot", rev, inLobby, owner, hash16, status,
holding, active}`; then, polled about every 6 frames while someone is subscribed, the events of `melange.rules`:
`{type: "draft", rev}`, `{type: "external", source, rev}`, `{type: "lobby", inLobby, hash16, status, ourAck}`,
`{type: "hold", holding, why}`, `{type: "applied", ok, hash16, mode, round}` and `{type: "mismatch", count}`.

### Safe spawns (`spawns.report`)

| Method | Params → result | Notes |
|---|---|---|
| `spawns.report` | `{}` → `{report}` | The safe-spawn solver's report (docs/rules.md "Safe spawns") of the match playing, else of the last match in this session that ran it (`null`: none). `report`: `{ran, pass1At ("mines" or "afterInitialise"), seed, world {min, max, water, top}, gridCells, knots, l4Surfaces, box, hazardReader, hazards, active, kept, moved, unsolved, sweeps, sweepsPass1, l4Sweeps, ms, digest, watchDigest, watch {ticks, over, end}, worms [{slot, team, posInTeam, before, after, g, codes, level, moved, spacing, ledge, sweeps}], moves [{pass ("1", "1b", "watch"), slot, tick, from, to, level, why}]}`. Positions are world units (feet); `codes` are the reasons the engine's place failed (`G1`..`G7`; `-` when valid); `level` is `kept`, `L1`, `L2`, `L3`, `L1b`, `L4`, `L5`, `L6` (unsolved) or `skipped`. `ms` is the measured wall time, the one field that can differ between machines. |

### Game state

The *Game state* panel shows the worms and teams of the current match (the active worm and team highlighted), the
live entities by kind (worms, projectiles with their weapon, crates, barrels, everything else by class name), a
top-down or side map of their positions, the game's data variables, and an inspector with the known fields of an
entity and a read-only hex view of its memory. Everything is read on the game's main thread, at most at the rate a
client asks for; nothing is ever written. The readers need build #1077 and `[GameState] Enabled=1`; otherwise the
`state` channel says `available: false` and the methods answer `-32001`.

| Channel | Payload | Filter | Overflow |
|---|---|---|---|
| `state` | a snapshot: `{available, frame, matchSerial, match, teams, worms}` | `hz` 1-10 (default 5) | Coalesce |
| `entities` | `[{handle, object, vtable, kind, type, label, pos, vel, at?}]`; `[]` outside a match | `hz` 1-5 (default 2), `kinds` | Coalesce |
| `explosions` | `[{n, pos, radius}]`: the explosions of the last second, pushed as each goes off | none | Coalesce |

- `match`: `{inMatch, attract, online, currentTeam, activeWorm, turnMs, turnMsLeft, roundMs, roundMsLeft, windSpeed,
  windDir, waterLevel, turnsStarted, suddenDeath, theme}` (times in ms, `-1` for no team or worm, wind direction in
  radians). `turnsStarted` and `suddenDeath` come from the engine's message counters for this match. `attract` is true
  while the menu's attract demo runs, whose match also reports `inMatch`.
- `teams[]` (up to 8 since 0.21, so `currentTeam` is 0 to 7): `{slot, name, active, ai, local, colour, alliance, roundsWon, score, voice}` (`voice`, the speech bank such as `"voclassi"`, since 0.17 and only when it was read).
- `worms[]`: `{slot, team, posInTeam, name, active, alive, health, physicsState, weapon, pos, vel, voice}` (`voice`, the
  worm's speech bank, since 0.17 and only when it was read); positions are
  world units with +Y up, `vel` is the engine's raw value in world units per millisecond of game time (Lua's
  `wum.game.worms()` gives it per second), `weapon` is `-1` for none.
- Outside a match `teams` and `worms` are empty. `kind` is one of `Worm`, `Projectile`, `Crate`, `Barrel`, `Other`;
  `pos` and `vel` are `{x, y, z}` or `null` when the class's position is not known. For a `Projectile`, `pos` is the
  stored position (where the flight started, for a shell on a parabola) and `at` is where the engine has it now.
- `explosions`: `n` counts up for as long as the game runs, so a client takes the entries it has not seen; `radius` is
  the larger of the worm and land damage radii, world units.

| Method | Params → result | Notes |
|---|---|---|
| `state.get` | `{}` → a snapshot | the same snapshot as `wum.game.worms()` in the same frame |
| `state.vars` | `{prefix?}` → `[{name, type, value}]` | every data variable (about two thousand), `value` as JSON; containers as `{addr, class}`; one call per second per client (`-32002`) |
| `entities.list` | `{kinds?}` → the `entities` payload | `-32001` outside a match |
| `entity.inspect` | `{handle, len?}` or `{addr, len?}` → `{addr, len, vtable, type, kind?, handle?, fields, hex}` | `len` 1-4096 (default 256); `hex` has two characters per byte, `??` where memory is not readable; `{addr}` and `hex` need `[Oasis] RawInspect=1` (`-32000` / `null` otherwise) |

The raw view reads committed, readable pages only (never a guard page) and copies under a fault guard.

### Captures and replays

| Method or channel | Params → result | Notes |
|---|---|---|
| `capture.list` | `{}` → `[{name, bytes, time}]` | also in Melange.exe; the files are at `/captures/` |
| `capture.request` ! | `{frames?, textures?, shaders?, frameImage?, bufferSizes?, maxTextureMB?}` → `{armed: true}` | game only; the `capture` channel then sends `{state, path, error?}`, `state` one of `idle`, `armed`, `recording`, `writing`, `done`, `failed` |
| `wormsign.library` | `{}` → the recordings | also in Melange.exe; the channel of the same name sends changes |
| `wormsign.info` | `{name}` → one recording's facts | build, Melange version, map, ticks, inputs, `complete`, `pinned`, `flagged`, ... |
| `wormsign.pin` ! | `{name, on}` | a pinned recording is kept by the retention limits |
| `wormsign.bundle` ! | `{serial?}` → `{bundle}` | writes a desync bundle |
| `wormsign.arm` !, `wormsign.control` ! | `{name}`; `{disarm?, pause?, speed?, runTo?}` → the play status | game only: replays a recording; the `wormsign.play` channel sends the status `{state, tick, ticks, compared, matched, speed, error}` |
| `wormsign.detail` | `{tick, serial?}` | game only: the hash components of one of the last 512 ticks |

The channel `wormsign.tick` (filter `hz` 1-10, default 5) follows the match's tick and hash, and `wormsign.divergence`
reports a desync. More in [wormsign.md](wormsign.md).

### Lobby control

Game only. Hosting, joining and leaving network games by posting what the game's own menu buttons post (the join is
the game's `+connect_lobby` / Steam invite path), so it works from a cold boot, over the idle demo and with the window
not focused. Ids are strings.

| Method | Params → result | Notes |
|---|---|---|
| `lobby.status` | `{}` → `LobbyStatus` | |
| `lobby.host` ! | `{maxPlayers?: 2\|3\|4, friendsOnly?: bool, phone?: bool}` → `LobbyStatus` | Defaults 4 and false. From the main menu or the online menu. The game only makes public lobbies; `friendsOnly` changes the Steam lobby type afterwards. |
| `lobby.join` ! | `{lobbyId, phone?: bool}` → `LobbyStatus` | From the main menu or the online menu. Brings the first local team. `phone` (also on `lobby.host`): this player's team is played from the phone (docs/phone-protocol.md section 11). |
| `lobby.leave` ! | `{}` → `LobbyStatus` | Confirms the game's "leave" box and returns to the main menu. |
| `lobby.ready` ! | `{ready: bool}` → `LobbyStatus` | The game cannot take ready back: `false` while ready fails with `cannot_unready`. |
| `lobby.start` ! | `{}` → `LobbyStatus` | Host only, with everyone else ready. The game has no start button: this readies the host, which starts the match. |
| `friends.list` | `{}` → `[{id, name, online, inGame, inThisGame, lobbyId \| null}]` | The Steam friends list. |
| `friends.send` ! | `{id, data}` → `{}` | Sends `data` (1 to 1000 bytes of text) to that Steam friend over Steam P2P on channel 8. Friends only, rate limited (4 at once and one in 2 s per friend; 120 at once and 10 a second in all). Refusals: `unsupported`, `too_big`, `not_friend`, `rate`, `send_failed`. |

Channel `friends.msg` publishes `{from, data}` for each such message that arrives while somebody is subscribed. `from`
is the sender as Steam reports it; only friends' messages are published and only friends' P2P sessions are accepted by
Melange for them.

`LobbyStatus` is `{state: "none"|"menu"|"hosting"|"joined"|"ingame", lobbyId: string | null, isHost,
members: [{id, name, ready, self, host}], menu, op: null | {name, seq, pending, error: string | null, detail}}`.
`menu` is the game's current screen, empty while there is none.

The five changing methods answer at once with `op.pending` true; poll `lobby.status` until it is false, then read
`op.error`. A refusal is `-32000` (`-32002` for `busy`) with `data.code`.

- Refusals: `unsupported_build`, `busy`, `in_match`, `already_in_lobby`, `not_in_lobby`, `not_host`,
  `not_enough_players`, `not_all_ready`.
- `op.error`: `wrong_menu`, `join_failed`, `leave_failed`, `ready_failed`, `cannot_unready`, `friends_only_failed`,
  `already_in_lobby`, `not_in_lobby`, `unsupported_build`, `timeout`.

### Local matches

Game only. Starts an offline match of one to four people's teams, each played from a phone, against Mentat teams, with nothing
set up on the PC (docs/phone-protocol.md sections 14 and 15 have the messages, the refusals and what is offered).

| Method | Params → result | Notes |
|---|---|---|
| `local.options` | `{}` → `{v, ready, code, modes, left, maps, wormsMax, wormsTotal, peopleMax}` | The modes and maps that can be played, and the modes left out with the reason. |
| `local.status` | `{}` → `LocalStatus` | |
| `local.start` ! | `{opponents: 0-3, skill: 1-3, worms: 1-8, mode, map, replace?, people?}` → `LocalStatus` | `people`: 1 to 4 names (`""`: none given), one for each team played from a phone, in the order of the team slots; left out: one person. `opponents` 0 only with two people or more; at most 4 teams together. The teams keep the names they have in the game: a person's name is in the match's rules only. `mode` `""`: the standard match; `map` `""`: one of the maps at random. At most 16 worms. `replace`: the `match` that runs now, which is ended first. |
| `local.end` ! | `{match}` → `LocalStatus` | Ends that offline match. |

`LocalStatus` is `{v: 1, state: "none"|"menu"|"lobby"|"match", match, ours, online, played, op: null | {name, seq, pending,
error, detail}}`. The changing methods answer at once with `op.pending` true. A refusal carries `data.code`: `in_match`, `online`,
`in_lobby`, `changed`, `busy`, `no_mentat`, `no_rules`, `bad_mode`, `bad_map`, `bad_request`. `op.error` `paused`: the match to
end stands still (its pause menu is up) and runs on; the order to end it is dropped.

The rules document is made by the PC, is for that one start and goes in front of the local draft, whether "use these rules"
is on or off; neither is written, nor is the game's own set-up.

### Weapon icons

Game only. What the weapons panel of this machine shows, for the phone companion (docs/phone-protocol.md section 12).
The pictures are read at run time from the player's `Data\Bundles\Bundl09.xom` and installed mods; none ships with
Melange.

| Method | Params → result | Notes |
|---|---|---|
| `weapons.icons` | `{}` → `{ready, weapons: [{id, name, icon?}]}` | The 58 catalog weapons by container name, and the clones live in this match. `icon` is the picture's hash: the first 16 bytes of the SHA-256 of its PNG, in hex. |
| `weapons.icons` | `{want: [hash, …]}` (at most 16) → `{ready, icons: [{hash, png}]}` | `png`: base64 of a 64x64 PNG. A hash it does not hold is left out. |

`ready` is false while the pictures are being read (about a second, on a thread of its own, from the first call):
names come at once, `icon` follows. A weapon without a panel cell has no picture.

A mod's `weaponText` names and `weaponIcons` pictures count only where the running match has made them live (every
peer agrees), exactly as the panel does; outside a match the list is the game's own. A clone shows its own
`panelIcon`, else its base's picture as the panel has it. A replacement's transparent parts show the game's picture
beneath, as they do on the panel.

### Erg (the map editor)

See [erg.md](erg.md) for the panel; this is the wire surface it and `xomtool level` use. `level.export`,
`level.test` and `level.build` write into `Mods\` or the offline Test workspace and are refused (`-32003`) in
`Melange.exe` while a real Melange instance is running, as `mods.setEnabled` is. `level.test` also needs the game
running, at the frontend and outside a lobby (`-32001` / `-32000` otherwise), so it does not exist in `Melange.exe`
at all.

| Method | Params → result | Notes |
|---|---|---|
| `level.list` | `{}` → `{bases: [{key, stem, title, source, theme}], projects: [{id, title, stem, base, modified, built}], projectsDir}` | every vanilla `Level_Type 0` map plus every enabled pack's, and your own projects; `projectsDir` is the folder this server keeps them in (`[Erg] ProjectsDir`, else `Documents\Melange\erg\projects`) |
| `level.new` | `{base, slug, title}` → a project | an empty patch against `base`; a taken slug gets the next free id (`slug2`, ...) |
| `level.delete` | `{project}` → `{deleted}` | deletes the project's folder; refused (`-32000`) while any server, this one or another, has it open |
| `level.load` | `{project}` or `{base, surround?}` → an `erg-scene/1` or `/2` result, then one `bin` frame per blob (`surround: true` adds the base's `.hmp` as an `hmp` blob) | see `web/src/sdk/erg/scene.ts` for the shape |
| `level.save` | `{project, patch}` → `{saved, warnings}` | validates the whole patch (`erg-patch/1` or `/2`) against its pinned base |
| `level.export` | `{project, modId, name, version, mode: "install"\|"source", survivor?: bool, timeOfDay?, image?, melangeRange?}` → `{dir, files, restartRequired}` | see [erg.md](erg.md#export); `survivor` (default false) adds a [Survivor copy](erg.md#survivor-copies); `timeOfDay` and `image` are the level entry's ([spice.md](spice.md)); `melangeRange` is the pack's `melange.range` (default `>=0.2.0`, or `>=0.15.0` when the level uses `timeOfDay`, `image` or spawn areas) |
| `level.build` | `{modId}` → files written | rebuilds a Source-form pack's map files against this install (what its `build.ps1` also does) |
| `level.test` | `{project, tod?, cleanMods?, postfx?, teams?, slots?, scheme?}`, `{base, ...}` or `{level, ...}` → `{key, state, cleanRoom: {simMods, postfx}, baseline, packLevel, scheme, quickStart, teamWorms, plannedWorms, clamped, slots, spawns, spawnsDebug}` | builds into the Test workspace, arms a one-shot override, starts Quick Game itself when the game supports it; `level` (a registered pack level's key, as `levels.live` lists it) arms that installed level instead of a project or a game level, so its built files, mesh banks and pinned time of day load as from the menus; `scheme` (`{name, fields: {<field>: number or bool}}`) sets the match's game style: its `Name` and those plain fields are written into `GM.SchemeData` when the match VM is created, before the level's set-up reads them (a style's per-weapon table is not set), and `level.test.applied` answers `scheme: {name, applied, error}`; `teams` (`[{human?, worms?}]`, 2-8 teams; 5-8, Melange 0.21, must all be human: the four-player start with its teams again as teams 5-8, refused without the 8-team layer) picks the Quick Game start: every team human (`QuickStartHvH`, `QuickStartHvHvH`, `QuickStartHvHvHvH`) or a human team then a computer team (`QuickStartHvC`, the default), each team with `worms` 1-8 (the Quick Game's own four when left out; handed to `teams::` (the rules document's worms per team: `teams::Plan`, the 7-8 worm set-up wrap, the restore), which writes `GM.GameInitData` when the match VM is created, before the level deals the worms; a sum over the cap (16, or 32 with `slots: 32`) is cut, the largest team dropping by one with ties to the highest team (8/8/8 plays 6/5/5), and the answer's `plannedWorms` and `clamped` say what plays; a Test's teams win over a frozen rules document's `teams` member, logged, never mixed); `slots` (Melange 0.20) is `16` (the default) or `32`: the worm cap of this Test, so four teams of 8 play (refused with a clear error on a machine that cannot hold 32 worms; offline and LocalNet); `spawns` is `"safe"` (the core spawn solver makes every spawn valid, docs/rules.md "Safe spawns") or `"engine"` (the game's own, the default); `spawnsDebug: {skipPass1: [slot, ...]}` (slots 0-15, or 0-31 with `slots: 32`; offline only, with `spawns: "safe"`, never part of a rules document) makes pass 1 leave those worm slots alone so the watchdog has to catch them; `tod` is `DAY`, `EVENING` or `NIGHT` for this Test only; `cleanMods: true` runs no sim mod in the Test match (only the level's chunk and script) and turns post-FX off unless `postfx: true`; `postfx: false` turns post-FX off alone; both last until the Test ends, fails or is disarmed (see [erg.md](erg.md#testing-your-map)); `base` (a game level, `Multi.<map>`, instead of `project`) plays that level with no Erg level, a vanilla baseline (`baseline: true`) |
| `level.test.cleanRoom` | `{}` → `{key, simMods, postfx, postfxOff}` | the clean room the last `level.test` asked for (`key` "" for none) and whether post-FX is off now; its presence says `level.test` takes `cleanMods` and `postfx` |
| `level.test.explode` | `{detail, landRadius?, wormDamage?, wormRadius?, impulse?, impulseRadius?}` → `{queued, detail, tick}` | only while a Test the game started plays, offline: at the next sim tick, the game's own `lib_CreateExplosion` (the `Explosion` data container, then `Explosion.Construct`) at the level's detail `detail` (a knot; erg-mcp's `place_blast_points` adds `ERGBLAST_<n>` look-at knots); world units, `landRadius` default 60, the others 0 |
| `level.test.quit` | `{}` → `{queued, key, tick}` | only while a Test plays, offline: `GameLogic.QuitGame` at the next sim tick, as the pause menu's Quit (it writes the game's save, as that does); `level.test` can start the Test again at the menu. (`GameLogic.GotoFrontEnd` crashed the game when tried) |
| `level.test.endTurn` | `{}` → `{queued, tick}` | only while a Test plays, offline: `Timer.TurnTimedOut` (the turn timer's own message) at the next sim tick, which ends the turn playing now as its timer running out does (a test tool's skip; `GameLogic.EndTurn` alone only deactivated the worm and the turn ran on to its timer) |
| `level.test.roundTime` | `{hold: bool}` → `{held, pausesSent, tick}` | only while a Test plays, offline: `hold: true` pauses the round clock (`GameLogic.RoundTime.Pause`, the message the turn hold sends) at the next sim tick and again at every turn start until the Test ends, so the scheme's sudden death never comes; `hold: false` resumes it (`GameLogic.RoundTime.Resume`). The turn clock is not touched |
| `level.test.lua` | `{code?}` → `{queued, seq, pending, runs: [{tick, ok, code, text}], tick}` | only while a Test plays, offline: engine Lua (1-8000 characters) run in the match VM at the next sim tick, for harness moves with no hook of their own (a team's inventory, an air strike on a detail: erg-mcp's `game_give_weapons`, `game_air_strike`); `runs` are the last eight with each one's result or error text, and with no `code` it only answers those |
| `level.test.placeWorm` | `{worm, pos: [x, y, z], anchor?}`, `{worm, release: true}` or `{}` → `{queued, worm, tick}` / `{queued: false, last, tick}` | only while a Test plays, offline: at the next sim tick the worm in that slot (0 to 15, or 0 to 31 in a Test with `slots: 32`) stands at `pos` (world units, its feet), written as the worm anchor writes its pin (position set, velocity zeroed); `anchor` also anchors it there and `release` lets the anchor go. A resting worm does not fall by itself, so give the ground's own height (erg-mcp's `game_park_worm` reads it with `level.test.landRay`). `last` says what the previous move did |
| `level.test.selectWeapon` ! | `{weapon}` → `{queued, weapon, name, tick}` | only while a Test plays, offline: the active worm takes a weapon (an id, 1-29 or 34-43, or a name) at the next sim tick, as a pick in the panel |
| `level.test.landRay` | `{segments: [[x0, y0, z0, x1, y1, z1], ...]}` | 1-64 segments in world units against the land, by the game's own ray: for each whether it hit, where and the normal; `-32001` without a match |
| `level.test.fireFactory` | `{count?}` → `{queued, count, tick}` | only while a Test plays, offline: at the next sim tick the level's mine factory fires as at a turn start (its idle countdown set to 0 and its own `StartMineFactory` called); `count` 1-10 fires that many whatever its target (the target is raised for that call alone). Whether it started, what it found (mines in the level, the target) and, once the mines rest, each mine's spawn and rest are in `level.test.probe` |
| `level.test.dropMines` | `{points, vel?}` → `{queued, count, tick}` | only while a Test plays, offline: at the next sim tick a mine is made at each point (`points`: 1-64 [x, y, z], world units), moving at `vel` ([x, y, z] world units per ms, default the mine factory's own (0, -0.3, 0)), by the game's own mine maker as the factory makes its mines. erg-mcp's `game_mine_drop` uses it to find the ground a mine lands on and the ground it falls through |
| `level.test.probe` | `{}` → `{probe: {key, playing, turn, tick, spawns, deaths, explosionsSeen, explosions}, factory: {fires, following, trigger}, spawnsReport}` | the Test probe of the Test playing (or the last one): every worm at the first turn (`slot`, `team`, `posInTeam`, `name`, `pos` in map units, `posWorld`), each death (`turn`, `tick`, `pos`, `cause`: `drown`, `mine`, `oildrum`, `crate`, `weapon`, `minefactory`, `worm`, `fall` or `unknown`, `evidence`, the water, the `source` explosion, `hits`, `falls`, `healthSteps`), the last 64 explosions (epicentre, worm damage and radius, `source` and its entity, the worm whose turn it was and its weapon); the mine factory's last 8 fires (each mine's `spawn` and `rest`, map units) and the last `level.test.fireFactory` (`trigger`); `spawnsReport` is the safe-spawn solver's report (the `spawns.report` object; `null` when no match ran it this session) and `spawnsArmed` says whether the match playing now runs the solver (without it the report is an earlier match's). The same records go to the session log (`levels/test.spawns`, `levels/test.death`, `levels/factory.fired`) |
| `level.test.applied` | `{}` → `{key, tod: {asked, applied, why}}` | what the last Test that started applied of its time of day: `asked` (`""` when none was, so the frontend's loads: Quick Game's `DAY`), `applied` (the frontend's value cleared, so the Test build's `Databank.TimeOfDay` loaded) or `why` it fell back |
| `render.camera` | `{pos, target, up?, fov?, frames?, when?}` or `{clear: true}` → `{set, frame, frames, phase}` / `{set: false, pending: true, phase}` / `{cleared, frame}` | the render-only camera override (`wum.render.cameraOverride`'s) owned by Oasis, world units; `frames` 1-600 (default 30); `-32002` while a mod's override is in effect, `-32001` with no match drawing; `when: "play"` holds the pose while the turn's intro (or the gap between turns) is on and sets it when the turn plays (`pending` until then, dropped after 120 s or at the match's end) |
| `render.shot` | `{name, width?, clean?, minFrame?, requirePlay?, afterCamera?}` → `{ready, path, width, height, bytes, frame, clean, cameraOverride}` or `{ready: false, frame, readyAt}` | the back buffer at the Frame event (the game's frame, HUD and post-FX; not the screen stage or the overlay) as `Documents\Melange\shots\<name>.png`, scaled down to `width`; `clean` hides the mods' `wum.draw` primitives for a few frames and answers `ready: false` until a frame drawn without them can be read, as does `minFrame` (a frame from `render.camera`'s answer); call again; `requirePlay` answers not ready (`waiting`, `phase`) until the turn plays, `afterCamera` until the override (set, or pending) has been drawn that many frames; every shot answers `phase` and `readyIntro` |
| `render.fireShot` | `{pos, target, fov?, name, delayMs?, max?, holdFrames?}`, `{clear: true}` or `{}` → `{armed, name, delayMs, taken, max, paths, fires, lastError?}` | a pinned camera for the level's mine factory: each fire (PlaceMines) sets it `delayMs` (default 500) after the fire, reads the frame `holdFrames` later (default 2) into `Documents\Melange\shots\<name>_<n>.png` and gives the camera back, for up to `max` fires (default 4); `{}` answers the state; `perFire` (1-12, default 1) shots a fire `everyMs` apart (50-5000, default 250); `track` (world units, 0 off) moves each shot's eye onto the fire's first mine (levels::factory::LastFlight: its start, its upward speed and the gravity), that far from it on the pose's bearing and a third of that over it; `max` is 1-512 |
| `input.drive` | `{hold: [names], ms?, replace?}`, `{release: true}` or `{}` → `{held: [{input, posted, msLeft}], posts, lastError?}` | offline matches only (the Controls module): holds the game's own inputs (`Input.FireUtil`, the selected utility's fire: held, a jetpack's thrust; `Input.Fire.Second`, `TurnLeft`, `TurnRight`, `Jetpack.Forward`, `Jetpack.Back`, `Jetpack.Left`, `Jetpack.Right`, `Fuse` and `Bounce` since Melange 0.15; `Input.MoveForward`, `MoveBackward`, `MoveLeft`, `MoveRight`, `Jump`, `JumpBack`, `Fire`, `AimUp`, `AimDown`; `Input.` may be left out; and, by their own names, what the keys post while a girder is held or a camera is flown by hand: `Girder.Move.Forward`, `Girder.Move.Backward`, `Girder.Move.Left`, `Girder.Move.Right`, `Girder.Raise`, `Girder.Lower`, `Girder.Place` and `Girder.Cancel` (a press with no release), `Camera.Forward`, `Camera.Back`, `Camera.Left`, `Camera.Right`, `Camera.RotateLeft`, `Camera.RotateRight`, `Camera.RotateUp`, `Camera.RotateDown`, `Camera.ZoomIn` and `Camera.ZoomOut`) for `ms` (1-5000, default 250), posted from the input service's tick as their keys post them (`<name>Pressed`, then `<name>Released` at the deadline), so the window's focus does not matter; `replace` releases every held input not in the list |
| `levels.live` | `{modId, on}` → `{ok, reason}` | enables or disables a maps-only pack without a restart: game only, at the main menu, offline (see [erg.md](erg.md#live-packs)) |
| `level.themes` | `{}` → themes, times of day, material files | from the install's own `Data\Themes` |
| `level.palette` | `{theme}` → placeable entries `{name, resource, role, preview}` | `preview` is an `/erg/assets/` key |
| `level.objects` | `{}` → `{crateKinds, weapons, utilities, limits, error}` | crate contents from the install's `Data\Tweak\WEAPTWK.XOM`; `error` is null when it was read |
| `level.materials` | `{file, base?, source?, colors?, theme?}` → `{file, names, colors?, resolved?, sideColors?, sideResolved?, bottomColors?}` | the record names of a level material file (`Databank.MaterialFile`), at most 64, for second-material paint; a pack base's own `Maps\<stem>.txt` is read from the pack. `colors: true` adds each record's colour (`#rrggbb`, the average of its surface texture, looked up in `theme`'s folder first) and `resolved` (the texture was found; otherwise a stable stand-in colour), and the same for the texture a voxel's sides draw (`sideColors`, `sideResolved`: the record's second line; `grass01`'s sides are rock) and its underside (`bottomColors`: the third) |
| `level.close` | `{project}` → `{}` | frees the server's parsed copy of the base |
| `level.script.get` | `{project}` → `{text}` | the project's `script.lua`, `""` when it has none |
| `level.script.put` | `{project, text}` → `{saved, problems: [{line, message}], syntaxChecked}` | a level script's rules (≤ 256 KB, UTF-8, no BOM or ESC); `""` removes it; not saved when these fail. In the game the script is also compiled (not run) by the engine's Lua 5.0: a syntax error is saved and listed in `problems`. Melange.exe compiles it with a stock Lua 5.0.1 parser, the same dialect (`syntaxChecked: true`; earlier versions checked the bytes only) |

The `erg` channel (Coalesce) carries `{state, key, detail}` from `level.test`'s progress (`idle`, `registering`,
`registered`, `armed`, `starting`, `playing`, `ended`, `failed`) and, at the start of a match, `{level, water}`.
