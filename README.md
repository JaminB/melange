# Melange

**A modding framework for Worms Ultimate Mayhem.**

Melange fixes long-standing multiplayer bugs and lets you install mods: new weapons, graphics effects, shaders, scripts and tools. It works with the Steam version of the game (build #1077) and switches itself off on any other build.

New in 0.21:

- **[Play with your phone](#play-with-your-phone).** Up to four people play at one PC, each from their own phone. Friends need no game, no app and no account.
- **[Computer teams](#computer-teams)** with characters of their own, as allies or opponents, at home and online, in matches of up to eight teams.
- **[Set up a match on one page](#set-up-a-match).** What you play, who plays, Start.
- **A match goes on when somebody leaves**: a computer can take over their team.

![Four phones: the start page with Phone party and Network game, a turn being planned on the map, the live picture of somebody else's turn, and the match report](docs/images/phone/phones.png)

![Melange.exe's Home page: the game folder, the loader, the installed Melange and the plugins that are on, with Launch game at the top](docs/images/launcher/home.png)

## Install Melange

1. Download the latest `melange-*.zip` from [Releases](https://github.com/JaminB/melange/releases) and extract it.
2. Run `Melange.exe`. It will guide you to your game folder, check the build, and install or update Melange.
3. Start the game. The window title shows `[Melange x.y.z]`.

**Melange keeps itself up to date.** Each time you open `Melange.exe`, it asks GitHub for the latest release. When there is a newer one, it downloads it in the background, checks its SHA-256 and that it is signed by the same publisher, and shows *Melange x.y.z is ready — Restart to update*. One click closes Melange, installs the update into your game folder (with a backup, like any install), and opens the new version. Close the game first. *Settings › Updates › Check for updates* looks again on demand. The game itself looks at most once a day and only says when a newer version is out. *Settings › Updates › Check for updates automatically* turns off both the check at start and the game's (it writes `CheckInGame=0` under `[Update]` in `Melange.ini`); *Check for updates* still works. Each check is a plain HTTPS `GET` to GitHub that sends nothing about you or your game.

**Undo:** see [Uninstall](#uninstall). Melange keeps a backup of anything it replaces on *Settings › Melange › Backups*.

Releases are code-signed; see [Code signing](CODE_SIGNING.md).

In the game, press `` ` `` for Melange's overlay: mod pages, logs, graphics tools and the Store.

![The in-game overlay, opened with the grave key](docs/images/overlay/main-overlay.png)

## Fullscreen

Press `Alt+Enter` in the game (or *View › Fullscreen* in the overlay) for borderless fullscreen: the game's window fills its monitor without a border and renders at the monitor's resolution, and `Alt+Tab` works as with any window. Press it again to go back to the window. The game remembers your choice for the next start. Melange.exe's *Settings › Display* has the same switch and the window size the game opens at (written to the game's `local.cfg` as `/W` and `/H`); close the game before changing them there. If the stock launcher's exclusive fullscreen (`/FS` in `local.cfg`) is on, turning on Melange's fullscreen removes it. The hotkey is `Hotkey=` under `[Display]` in `Melange.ini`.

## Install a mod

The easy way is the Store: on Melange.exe's **Plugins** page press *Open Store* (in the game: *Store* on the *Thumper/Mods* page, or the **Store** panel in Oasis), pick a plugin and press *Install*. The Store contacts GitHub only when you open it, and sends nothing about you or your game. Some plugins, like Caravan, import maps from a download onto your PC.

To install a mod by hand (a "local" plugin):

1. Put the mod's folder in `<game>\Mods\`, so that you have `<game>\Mods\<mod>\spice.json`.
2. Start the game and press `` ` `` to open the overlay.
3. On the *Thumper/Mods* page, tick *Show local plugins* and switch the mod on. Mods that change gameplay take effect the next time you start the game.

![Melange.exe's Plugins page: a notice that a plugin which can't load was set aside, the Show local plugins switch, and the installed plugins with their switches](docs/images/launcher/plugins.png)

Good to know:

- **Local plugins are hidden by default.** The Plugins and Mods pages list what you installed from the Store; *Show local plugins* lists the rest too, with a *Store* or *Local* badge. Hidden plugins still load if they are switched on.
- **Plugins that can't load are set aside.** When Melange starts (Melange.exe or the game) and finds a plugin that this version of Melange can never load (its `spice.json` asks for another Melange version, or is broken), it doesn't leave it lying around: a Store plugin is updated to a version that works, or removed if there is none; a local one is moved to `<game>\Mods\.incompatible\`. The Plugins and Mods pages say what happened, until you dismiss it. Only then may Melange.exe contact GitHub without you opening the Store: to look for that update.
- **Online play:** everyone in a match needs the same gameplay mods. Mods that only change your screen, such as effects and UI, don't matter to other players.
- **Permissions:** a mod that asks for raw access to the game's memory ("Deep Desert") shows a consent dialog first. Only allow mods you trust.
- **Video for mods (Melange 0.12):** a plugin such as Holo can play YouTube and torrent videos for a watch party. That needs the **media pack**, a download of about 95 MB (a video player library, a helper program and a JavaScript runtime, all checked against fixed hashes) that is fetched only when you click the plugin's own download button, into `Documents\Melange\media`. A YouTube video contacts YouTube; a torrent contacts its trackers and, while open, uploads to other peers, so they see your IP address. `[Media] AllowDownload=0` in `Melange.ini` blocks every download, `Enabled=0` turns the feature off. See [the media helper](docs/media-helper.md).
- **Spotify for mods (Melange 0.13, set up in the game since 0.14.1):** a plugin such as Holo can play music from your own Spotify library on any of your Spotify Connect devices (Premium). You sign in from the game: the release's built-in Spotify app is one click for the few accounts it allows, and anyone else sets up their own free Spotify app from the plugin's setup screen, with no `Melange.ini` editing (see [the developer guide](docs/developer-guide.md#spotify)); nothing contacts Spotify until you click the plugin's own Link button and sign in on Spotify's page in your browser. The sign-in is kept encrypted for your Windows account in `%LOCALAPPDATA%\Melange\spotify\`; plugins never see it. Melange never pauses your music by itself.
- **Map packs build themselves (Melange 0.14):** a map plugin that ships its maps as Erg source (such as Foldspace) is built by `Melange.exe` the first time it starts after you install or update it, and again only when the plugin, Melange or the game changes; a line at the top says what it is building, and *Launch game* waits for it. `[Erg] AutoBuildMaps=0` in `Melange.ini` turns this off (then press *Build* in the [map editor](docs/erg.md)).
- **Samples:** `dist\Mods\` has example mods, all switched off. Copy one into `<game>\Mods\` to try it (tick *Show local plugins* to see it).

## Play with your phone

Your phone plays a team of its own: pick where your worm goes and what it fires, then solve a chess puzzle. The better your move, the better your worm aims that turn. There is no account and no app to install.

You need the Mentat plugin, switched on, and a phone on the internet. It doesn't have to be on the same Wi-Fi as your PC.

1. In Melange on your PC, open **Play with your phone** and press **Connect phone**. A square code appears.
2. Point your phone's camera at the code and open the link.
   - **iPhone or iPad:** the page first shows how to add Melange to your Home Screen. Do that, open Melange from the Home Screen, and scan the same code again from there.
3. On your phone, choose how you play:

| | Who needs the game | Good for |
| --- | --- | --- |
| **Phone party** | Only you. Your PC runs the game. | Up to four people, in the room or far away, or just you against the computer. |
| **Network game** | Everybody, each on their own PC. | Up to four PCs, between Steam friends. |

4. Pick one of the matches it deals you, or **More choices** for the opponents, worms, map and kind of match. **Start the match** starts the game on your PC too.

![The Play with your phone page in Melange.exe, with the Connect phone button and the two ways to play](docs/images/launcher/phone.png)

You only connect once. Next time, open Melange on your phone and it finds your PC by itself. A small Melange helper starts with Windows so you don't have to open Melange first; **Forget phone** stops that.

**Invite people.** In a phone party, let them scan the code on your phone or on the PC's screen, or press **Send a link**. One link works for a whole group chat: each person who opens it knocks, and you decide who comes in. In a network game, the link has your friend's PC join your lobby.

**Your turn has three steps.**

1. **Walk.** Tap the map to set up to three stops, or stay put.
2. **Shoot.** A weapon and a target are picked for you. Change them if you like.
3. **Brain.** Find the best chess move you can. It sets how well your worm plays.

While others play you can watch, plan your next turn, guess how the shot ends and talk to the table.

**Watch the game on your phone.** Once a move is locked in, your phone can show the game live, without sound. Turn it on once: on the PC, open **Play with your phone**, press **Allow** and answer **Yes** to Windows (an account that isn't an administrator is asked for an administrator's password). Until you do, the phone shows the map. Put the phone on the same Wi-Fi as your PC.

**Good to know**

- The code that connects your phone works for one phone, once, for five minutes. Don't show it on a stream, in a screen share or in a screenshot: whoever scans it first gets the team.
- If someone else may have seen your code, or you give the phone away, press **Forget phone** and connect again. That makes the old code and the old phone useless.
- Guests can only play their own team. They are gone when you remove them, close the party or press **Forget phone**.
- If your phone says it can't find your PC, check that Melange is installed and your PC is awake and online. If Melange asks you to close the game and start it again, do that.
- What goes over the internet is scrambled so that only your PC and the phones in your game can read it, including the worm and team names in your match.
- **Allow** adds one Windows Firewall rule, `Melange phone video`: incoming UDP, for `Melange.exe` only, from your local network only. It applies on public networks too, because Windows often calls home Wi-Fi public. **Turn off**, or uninstalling Melange, removes it (Windows asks again).
- The video goes encrypted from your PC straight to your phone, never through Melange's relay, and shows only the game's window. To find a path, your PC and phone each ask Cloudflare's STUN server for their public address.
- Connecting a phone switches on **Oasis**, Melange's local control panel, because the phone helper uses it to talk to the game. It only answers programs on your own PC. **Forget phone**, or uninstalling Melange, puts your Oasis settings back the way they were (from the next time the game starts). So does a code that no phone used: it runs out, or you close Melange.

## Set up a match

With the Landsraad plugin, press **F8** in the main menu, in game set-up or in a lobby. One page shows what you play, who plays and **Start match**:

- **The match:** pick a kind of match or one you saved, the map, the rules and the weapons.
- **Who's playing:** add people at the same PC, people on a phone, or computer players, and put teams on one side.
- **Ask Claude:** describe the match you want and look at the proposal before you use it. This needs Claude Code or an API key.

In a lobby the host sets the match up and everybody sees it.

## Computer teams

With the Mentat plugin, teams can be played by the computer, as allies or opponents, from Easy to Hard. They use the same controls as a person, see only what a person could see, and each has a character: a careful one hides, a greedy one goes for crates, an angry one takes risks. A match holds up to eight teams on at most four sides.

Online, everybody needs the plugin. A match can also let a computer take over: when somebody leaves or stops playing, it plays their team so the match goes on. Matches with computer teams don't count towards the game's stats and achievements.

## Uninstall

Melange.exe's *Settings › Melange › Uninstall* removes Melange and keeps a backup. Or delete `melange.asi`, `Melange.ini` and the `Melange` and `Mods` folders from the game folder yourself. Delete `dinput8.dll` too, unless other `.asi` mods still need it.

The media pack (`Documents\Melange\media`), the video helper's cache (`AppData\LocalLow\Melange\media-cache`) and the stored Spotify sign-in (`%LOCALAPPDATA%\Melange\spotify`) are not in the game folder. `uninstall.ps1 -Purge` removes them; otherwise delete those folders yourself.

To get the plain game back, *Settings › Restore vanilla* makes the game folder stock Worms Ultimate Mayhem again. It deletes, for good, every file that isn't part of the game: Melange, and also other mods such as Renewation HD, WUMPatch, ReShade, ASI loaders and plugins. The dialog names everything it found before you confirm. Your saves (kept by Steam, outside the game folder), `local.cfg` and the game's own caches and logs stay. Replays move to `Documents\Melange\replays`. If a mod had overwritten game files, Steam verifies the game afterwards (on GOG, verify in GOG Galaxy or reinstall). Melange then closes. The next time you open it, setup starts from the beginning.

![The Restore vanilla dialog: it names Melange, Renewation HD, WUMPatch, the ASI loader, ReShade and other files it will delete, says replays are moved and saves are kept, and waits for "I understand" before deleting](docs/images/launcher/restore-vanilla.png)

## Reporting a bug

Press `Ctrl+Shift+F11` in the game (or *File > Export last game's logs* in the overlay), or click *Export last game's logs* on Melange.exe's *Help* page after the game has closed. It saves `Melange-logs-<date>-<time>.zip` to your Desktop in one click: that game's logs, match recordings and desync bundles. Attach the zip to your report. User names are removed, and Steam IDs and IP addresses are hashed.

## For developers

- [Creating a plugin](docs/creating-plugins.md): write your first mod or C++ module.
- [Developer guide](docs/developer-guide.md): settings, logs, the SDK and every subsystem, and building from source.
- [Map editor (Erg)](docs/erg.md): build, test and share your own Versus maps from Oasis.

## License

[MIT](LICENSE). Melange is an unofficial fan project, not affiliated with or endorsed by Team17. You need your own copy of Worms Ultimate Mayhem.
