# Brand assets

- `bom-icon.svg` - the flower app icon (macOS tile). Also shipped as the scalable Linux icon.
- `bom-wordmark.svg` - the "bom" wordmark in ink (#241F1E), for light backgrounds.
- `bom-wordmark-light.svg` - the same wordmark in #F2EEEC, for dark backgrounds.

The wordmark is set in Comfortaa Bold (weight 700) with -3 % tracking and converted to
vector paths, so no font file is shipped. Comfortaa is copyright 2011 The Comfortaa Project
Authors (https://github.com/alexeiva/comfortaa) and licensed under the SIL Open Font
License 1.1 (https://openfontlicense.org).

## Regenerating

The generators live in `tools/brand/` (macOS: needs `python3`, `swiftc` and `iconutil`).

- App icons on every platform: `tools/brand/make-icons.sh` renders the flower from
  `tools/brand/mkicons.py` (tile #F5DCD3 with a 6/1024 edge #E8C6BB; five petals #EC6E5A at
  distance 150, radius 112 around (512, 528); centre #2F4A3A, radius 74; the symbolic icon is the
  petals with the centre cut out, in one colour) and copies `dist/mac/Bom.icns`,
  `dist/win/Bom.ico`, `win-tile-*.png`, `wiz*.bmp`, `dist/linux/hicolor/**` and
  `resources/brand/bom-icon.svg` into place. The output is byte-for-byte what is committed.
- Wordmark: `tools/brand/wordmark.py` needs fontTools and the Comfortaa variable font
  (`Comfortaa[wght].ttf` from the Comfortaa project; not shipped here):

      python3 -I tools/brand/wordmark.py 'Comfortaa[wght].ttf' OUT-ink                 # #241F1E
      INK='#F2EEEC' python3 -I tools/brand/wordmark.py 'Comfortaa[wght].ttf' OUT-light  # #F2EEEC

  and take `bom-w700-t-3.svg` (weight 700, -3 % tracking) from each folder: `OUT-ink/` gives
  `bom-wordmark.svg`, `OUT-light/` gives `bom-wordmark-light.svg`.
