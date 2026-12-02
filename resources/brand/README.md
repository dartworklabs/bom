# Brand assets

- `bom-icon.svg` - the flower app icon (macOS tile). Also shipped as the scalable Linux icon.
- `bom-wordmark.svg` - the "bom" wordmark in ink (#241F1E), for light backgrounds.
- `bom-wordmark-light.svg` - the same wordmark in #F2EEEC, for dark backgrounds.

The wordmark is set in Comfortaa Bold (weight 700) with -3 % tracking and converted to
vector paths, so no font file is shipped. Comfortaa is copyright 2011 The Comfortaa Project
Authors (https://github.com/alexeiva/comfortaa) and licensed under the SIL Open Font
License 1.1 (https://openfontlicense.org).

## Regenerating

The generators are not part of the repository. The wordmark is made with fontTools:

    python -I wordmark.py Comfortaa-wght.ttf OUTDIR                 # ink, writes bom-w700-t-3.svg
    INK='#F2EEEC' python -I wordmark.py Comfortaa-wght.ttf OUTDIR   # light

The flower icon: tile #F5DCD3 with a 6/1024 edge #E8C6BB; five petals #EC6E5A (distance 150,
radius 112) around (512, 528); centre #2F4A3A (radius 74). The symbolic icon is the petals
with the centre cut out, in one colour. The platform files (`dist/mac/Bom.icns`,
`dist/win/Bom.ico`, `win-tile-*.png`, `wiz*.bmp`, `dist/linux/hicolor/**`) are rendered from
that artwork: the macOS tile as is, the Windows tile full-bleed at 1.15x, the installer
image at 0.8x on a 638 x 1240 field.
