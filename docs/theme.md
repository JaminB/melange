# Theme: "Sunny Skirmish"

One art direction for the phone companion and the desktop framework: a bright cartoon artillery game. Sunny sky,
grass on dirt, explosions, fat dark outlines, chunky rounded shapes. Everything is original work or freely licensed.

## Rules

- No Team17 characters, assets, logos, fonts, sounds or catchphrases. Nothing traced from or imitating their worm
  design. "Worms" is never part of a product name (naming the game in a sentence, "Start Worms Ultimate Mayhem", is fine).
- No characters of our own either: no mascot, no worm drawings, no faces. A worm drawn by us sits beside the game's own
  and confuses; the pictures are things (explosions, shells, smoke, crates, signs, stamps), and the words may still say
  "worm".
- No gambling, currency, purchases or nagging. Celebrations reward; they never pressure.
- Motion and sound are decoration: they never delay or block input, `prefers-reduced-motion` is honoured, and there is
  a mute switch wherever there is sound.

## Palette (tokens)

The CSS custom properties below are the source of truth (`web/phone/public/theme.css`). Use the names, not the hex.

| Token | Value | Use |
|---|---|---|
| `--ink` | `#2a1a3a` | Outlines, hard shadows, text on light surfaces (a very dark plum, not pure black) |
| `--sky-top` | `#35a7ff` | Page background, top of the sky |
| `--sky-low` | `#bfe9ff` | Page background, horizon |
| `--cloud` | `#ffffff` | Clouds, highlights |
| `--paper` | `#fff6dc` | Cards and panels |
| `--paper-deep` | `#ffe9b0` | Inset areas, secondary buttons |
| `--grass` | `#5fd038` | Success, "your turn", primary ground line |
| `--grass-deep` | `#2f9e2a` | Grass shade |
| `--dirt` | `#a9672f` | Footer ground, title bars |
| `--dirt-deep` | `#6f3f1c` | Dirt shade, pebbles |
| `--boom` | `#ff7a1a` | Primary action, explosion body |
| `--zing` | `#ffd92e` | Highlight, explosion core, badges |
| `--danger` | `#e8323c` | Errors, damage, low clock |
| `--shell` | `#3d3357` | The cartoon shell's body |
| `--smoke` | `#f4f1fa` | Smoke puffs, a dud's burst |
| `--smoke-deep` | `#cfc6dd` | Smoke shade |
| Team colours | red `#ef3e46`, blue `#2f7fe8`, green `#2fae3a`, yellow `#e8a800` | Same order as the game: 0, 1, 2, 3 |

Contrast: body text is `--ink` on `--paper`. White text only with an ink outline (`text-shadow`) over colour.

## Shape

- Outline: `3px solid var(--ink)` on everything solid (cards, buttons, chips, the map, the board). 4px on hero elements.
- Radius: cards `20px`, buttons `16px`, chips and pills `999px`.
- Depth: a hard offset shadow, no blur: `0 5px 0 var(--ink)`. A pressed button moves down into its shadow
  (`translateY(4px)`, shadow `0 1px 0`).
- A card may tilt by up to 1 degree when it is a celebration, never a form.

## Type

- Display: **Lilita One** (SIL Open Font License 1.1, Juan Montoreano), self-hosted, unmodified:
  `web/phone/public/fonts/LilitaOne-Regular.ttf` with `OFL.txt` beside it. Headings, buttons, banners, big numbers.
- Body: the system UI font. Never set long text in the display face.
- Big numbers and announcer lines: display face, `--zing` or white fill, ink outline.
- Burst lettering: a comic word (BOOM!, POW!, FIZZLE) in the display face, white with a thick ink outline and a hard ink
  shadow, on a spiky burst. One or two lines, never more.

## Motion

- Squash and stretch on arrival and press: overshoot easing `cubic-bezier(.34, 1.56, .64, 1)`, 150-450 ms.
- Explosions (a flash, fire, dirt, smoke puffs and a burst word), confetti and screen shake are short (under 1.5 s), on a
  `pointer-events: none` layer, and never while the player is ordering or solving.
- Reduced motion: no shake, no particles, no bounce; the same words and pictures appear still.

## Pictures: props, not characters

All in SVG with fixed colours (`web/phone/src/juice/Art.tsx`; `web/src/shell/Art.tsx` is the desktop's copy, change
both), so a drawing also works as an icon file:

- **Burst**: a spiky explosion in three heats, `cool` (smoke greys: a fizzle), `warm` (orange on yellow) and `hot` (red on
  yellow), with burst lettering on it.
- **Shell**: a round cartoon shell, dark plum with a steel cap and a rope fuse; lit, a yellow spark flickers at the end.
  A dud lies on its side with a wisp of smoke and a "zzz".
- **Smoke**: puffs with one ink outline round all of them. **Crate**: planks and a brace, on a red and white parachute.
- **Megaphone**: the announcer is a sign in the header with a megaphone (a crate for loot, a cup for trophies) poking out
  of its left edge, yellow for good news, pale red for bad, white otherwise. Nobody holds it.
- **Stamps and stickers**: the turn's award is a rubber stamp on the postcard; trophies are die-cut stickers (a white
  edge, a slight tilt).
- **The high-striker** reveals the level: the puck climbs while a shell's fuse burns beside it, then the shell goes off
  as a burst that says how well it went (OOPS! KA-BOOM!, FIZZLE, PLINK!, THUD!, BANG!, KA-BOOM!, MEGA BOOM!).
- **The fuse clock**: the turn's clock is a ring that burns down, a spark riding the end of what is left.

`Picture` composes them per screen: `shell`, `fuse` (starting, thinking), `dud` (closed, waiting for the PC), `boom`,
`party` (a hot burst with confetti), `smoke` (crashed, not responding), `crate` (an invite, the clubhouse), and the
three steps of a turn, `walk` (a flag and a dotted path), `aim` (a target) and `brain` (a board).

**The icon** (`AppIcon`): a lit shell in front of a warm burst on a patch of sky. The desktop's brand mark is the tile
with its ink outline; the phone's home-screen icon is the same picture edge to edge with the art in the middle 80% (the
maskable safe zone); the notification badge is the burst with the shell cut out, white on nothing.
`node web/phone/test/make-icons.mjs <esbuild.exe>` draws every icon file from it: `web/phone/public/icon-*.png` and
`badge-96.png`, `res/melange-icon.svg`, `web/public/app/favicon.svg` and `res/melange.ico`.

## The map's worms: tokens

On the map (`web/phone/src/ui/MapToken.tsx`) each worm is a token, readable sixteen at a time on a phone:

- its team's shape in its team's colour, ink outlined (team 0 circle, 1 diamond, 2 square, 3 triangle, and again from the circle for teams 4 to 7, so colour is
  never the only clue); the player's own team has a thicker outline and a white dot in the middle;
- a white pointer on its edge for the way it last went (the player's worm points at its target);
- the worm whose turn it is drawn last, on a slowly turning yellow starburst, with an orange arrow bobbing above it;
- its health as a bar above it, or its name and health when it is the player's, the target or the one tapped.

Shells in the air are lit shells; a blast flashes as a burst; crates are crates; a mine is a grey disc with an orange
fuse.

## Sound

Synthesised at run time with WebAudio (`web/phone/src/juice/sound.ts`); no samples, so nothing to license. Cartoon
vocabulary: boings, pops, slide whistles, a brass-like fanfare, a sad trombone for a flop.

## Voice

An excitable village-fete announcer, heard and never seen: the sign in the header. Short, kind, silly. Teases the worm
and the luck, never the player. Lines are our own; no quotes or catchphrases from any game.
