#!/bin/bash
# make-icons.sh : regenerate every shipped app icon from the flower artwork in mkicons.py and copy
# it over dist/. macOS only (needs swiftc, iconutil, python3). Run from anywhere.
set -euo pipefail
T=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$T/../.." && pwd)
O=$(mktemp -d)
trap 'rm -rf "${O:?}"' EXIT
swiftc -O "$T/svg2png.swift" -o "$O/svg2png"
swiftc -O "$T/png2bmp24.swift" -o "$O/png2bmp24"
r() { "$O/svg2png" "$@"; }
python3 "$T/mkicons.py" "$O"
mkdir -p "$O/Bom.iconset"
for s in 16 32 128 256 512; do
    r "$O/Bom.svg" "$O/Bom.iconset/icon_${s}x${s}.png" $s
    r "$O/Bom.svg" "$O/Bom.iconset/icon_${s}x${s}@2x.png" $((s * 2))
done
iconutil -c icns "$O/Bom.iconset" -o "$O/Bom.icns"
for s in 16 32 64 128 256; do r "$O/Bom.svg" "$O/hicolor-$s.png" $s; done
for s in 16 24 32 48 64 128 256; do r "$O/Bom-tile.svg" "$O/ico-$s.png" $s; done
r "$O/Bom-tile.svg" "$O/win-tile-m.png" 284
r "$O/Bom-tile.svg" "$O/win-tile-s.png" 284
r "$O/Bom-tile.svg" "$O/wiz-small-src.png" 1240
r "$O/Bom-wiz.svg" "$O/wiz-src.png" 638 1240
python3 "$T/pngstrip.py" "$O"/*.png
icos=()
for s in 16 24 32 48 64 128 256; do icos+=("$O/ico-$s.png"); done
python3 "$T/mkico.py" "$O/Bom.ico" "${icos[@]}"
for b in wiz wiz-small; do "$O/png2bmp24" "$O/$b-src.png" "$O/$b.bmp"; done

cp "$O/Bom.icns" "$ROOT/dist/mac/Bom.icns"
cp "$O/Bom.ico" "$O/win-tile-m.png" "$O/win-tile-s.png" "$O/wiz.bmp" "$O/wiz-small.bmp" "$ROOT/dist/win/"
for s in 16 32 64 128 256; do
    cp "$O/hicolor-$s.png" "$ROOT/dist/linux/hicolor/${s}x${s}/apps/com.dartworklabs.Bom.png"
done
cp "$O/Bom.svg" "$ROOT/dist/linux/hicolor/scalable/apps/com.dartworklabs.Bom.svg"
cp "$O/Bom.svg" "$ROOT/resources/brand/bom-icon.svg"
cp "$O/Bom-symbolic.svg" "$ROOT/dist/linux/hicolor/symbolic/apps/com.dartworklabs.Bom-symbolic.svg"
echo "icons rebuilt in $ROOT/dist and resources/brand"
