<p align=center>
    <img alt="Bom icon" src="dist/linux/hicolor/256x256/apps/com.dartworklabs.Bom.png" width="128">
</p>

<h1 align=center>Bom · 봄</h1>

<p align=center>A light image viewer for macOS that gets out of your way.</p>

Bom is a fork of [qView](https://github.com/jurplel/qView) by jurplel and the qView contributors,
maintained by dartworklabs. It keeps qView's minimal viewer and adds fixes for everyday use on
macOS, such as deleting files in cloud folders that have no Trash, trackpad gestures and display
colour.

Bom is not affiliated with or endorsed by the qView project. qView's source is licensed under the
GNU General Public License v3.0, and so is this fork; see [LICENSE](LICENSE). The original
copyright notices are kept in the source and in Bom's About window.

## Coming from qView

On its first run Bom copies qView's settings (recent files, window position, options and
shortcuts). qView's own settings are left as they are, so both apps can be installed side by side.

## Building

Bom builds with CMake and Qt 5.15 or Qt 6:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

For builds you run by hand while developing, add `-DQV_TEST_IDENTITY=ON`: they keep their own
settings and bundle identifier (`com.dartworklabs-test.Bom`) and don't import qView's, so an
installed Bom is left alone.

On macOS, `dist/scripts/macdeploy.sh` bundles Qt into the app and makes a disk image.
HEIC, AVIF, JPEG XL and RAW support comes from the KDE Image Formats plugins
(`dist/scripts/download-plugins.ps1`).
