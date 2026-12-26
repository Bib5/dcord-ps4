# Third-party notices

What the interface in `app/` is made of. The libraries that the package links are in
[`ps4/THIRD_PARTY.md`](../ps4/THIRD_PARTY.md).

## The interface

The screens (`src/screens`, `src/discord`) are dcord's, by [abhi245y](https://github.com/abhi245y/dcord),
with changes for the PS4: AGPL-3.0-or-later (`LICENSE`).

They are built on [ps5-homebrew-ui](https://github.com/BlackBearRevived/ps5-homebrew-ui), Copyright (C) 2026
BlackBearReloaded (now BlackBearRevived on GitHub), GPL-3.0-or-later (`LICENSE.GPL-3.0`): `src/gfx`, `src/ui`, `src/core`, `src/audio`,
`src/platform`, `src/app` and `host`. This repository keeps only the parts that the Discord screens use.
GPLv3 section 13 lets them be combined with AGPL code, so the app as a whole is distributed under
AGPL-3.0-or-later.

The shapes are drawn with the two-dimensional signed-distance functions published by Inigo Quilez
(https://iquilezles.org/articles/distfunctions2d/, MIT licence).

## Fonts

| Typeface | Files in `assets/fonts` | Copyright | Licence |
| --- | --- | --- | --- |
| Nunito Sans Regular, Bold, ExtraBold | `NunitoSans-*.ttf`, `nunito-sans-*.huifont` | (c) 2016 The Nunito Sans Project Authors | SIL Open Font License 1.1 (`NunitoSans-LICENSE.txt`) |
| DejaVu Sans Mono | `dejavu-sans-mono.huifont` | (c) 2003 Bitstream, Inc.; DejaVu changes are public domain | Bitstream Vera licence (`DejaVu-LICENSE.txt`) |
| Noto Sans, Math, Symbols, Symbols 2, Yi, Mono, Thai | `NotoSans{,Math,Symbols,Symbols2,Yi,Mono,Thai}-Regular.ttf` | (c) The Noto Project Authors; Math (c) Google LLC | SIL Open Font License 1.1 (`NotoSans-LICENSE.txt`) |
| Noto Emoji | `NotoEmoji-Regular.ttf` | (c) Google | SIL Open Font License 1.1 (`NotoEmoji-LICENSE.txt`) |
| Noto Sans Malayalam, Devanagari, Tamil, Kannada, Telugu, Bengali | `NotoSans{Malayalam,Devanagari,Tamil,Kannada,Telugu,Bengali}*.ttf` | (c) Google | SIL Open Font License 1.1 (`NotoSansIndic-LICENSE.txt`) |

The `.huifont` files are distance-field renderings of the same typefaces. Japanese, Chinese, Korean
and Arabic text uses the console's own fonts, which the background program reads for the app; none are shipped.

## Emoji

`assets/art/emoji.png` holds the pictures of [Twemoji 15.1.0](https://github.com/jdecked/twemoji), Copyright
Twitter, Inc and other contributors, CC-BY 4.0. They are packed in one sheet, without changes.

## Sound effects

`assets/audio/sfx/paper/*.wav` are sound effects of [ProsperoPuzzles](https://github.com/BlackBearRevived/ProsperoPuzzles)
and `assets/audio/sfx/glass/*.wav` those of [ProsperoEden](https://github.com/BlackBearRevived/ProsperoEden), both by BlackBearReloaded, who generated them with
ElevenLabs Sound Effects v2. Copyright (C) 2026 BlackBearReloaded, distributed under the project licence.

## Code inside `src/third_party`

- [stb](https://github.com/nothings/stb): stb_image, stb_image_write and stb_truetype, MIT or public domain (`stb/LICENSE`).
- [ThorVG](https://github.com/thorvg/thorvg), which draws animated stickers: MIT (`thorvg/LICENSE`), with
  RapidJSON inside it (MIT).

## The logo

`sce_sys/icon0.png` is made from [`docs/logo.svg`](../docs/logo.svg), drawn for this port. dcord's own icon and
pictures are not used.
