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
| `mods` | `<mod id>: {<setting>: <value>}`: match settings only. Player settings never enter a rules document. |
| `note` | Free text, at most 280 characters. Not resolved. |
| `x-*` | Any key starting `x-` (tooling metadata) is kept in the authoring form and ignored. |

Any other top-level key is an error.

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
- `schemeName` is what `GM.SchemeData.Name` becomes: the mode's style key, so `wum.sim.scheme()` keeps working.
- `mods` holds, for the mode's own mod, every match setting it declares (all its modes' `settings` and its
  `matchSettings`), and for every other enabled mod its `matchSettings`; unset values are the declared defaults.
- `deps` lists the mods the document uses (the mode's mod, the style's mod, `requires`, every mod in `mods`) at this
  machine's versions. A peer with another version fails validation (`deps`).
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
| `unknown_field` | An unknown top-level key, game style field or weapon value; `Special`; `ammo`/`delay` on a mystery entry |
| `unknown_weapon` | Not one of the 58 weapon entries; a clone is named with the weapon it shares |
| `unknown_mod` | `mods.<id>` names a mod that is not on |
| `unknown_setting` | The mod declares no such match setting, or the setting belongs to another of its modes |
| `type` | The wrong JSON type (a string for a number, `1` for a bool, a fraction) |
| `range` | Outside the field's or setting's range, or off its step (`min`, `max` given) |
| `enum` | Not one of the allowed values (`allowed` given) |
| `locked` | The mode pins this game style field to another value |
| `not_int24` | A match setting outside +-2^24 (16777216): sim numbers are float32 |
| `deps` | (resolved form) a mod version differs from this machine's, or is missing |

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
