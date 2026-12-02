# Bom Redesign Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn the renamed qView fork into Bom 1.0 as designed — direction B (floating pill bar, info panel, empty-window guidance), the F1 flower icon and "bom" wordmark, basic edits for ordinary users, and the picked speed fixes.

**Architecture:** New UI lives in small focused Qt Widgets files (`src/bom*.{h,cpp}`) that `MainWindow` owns; one theme module supplies colours, fonts and the appearance setting to all of them. macOS-only work (share sheet, ImageIO metadata/rotation/resize, default app) goes through `QVCocoaFunctions`. The work ships as 17 small PRs; this plan details wave 1 (PRs 1, 2, 8, 9) and fixes the interfaces later PRs build on. Each later PR gets its detailed task list when it starts, from the code as it is then.

**Tech Stack:** C++14 (as `CMakeLists.txt` sets), Qt Widgets 5.15 and 6.8 (dev: Homebrew Qt 6.12), QtSvg, QtTest, Objective-C++ (AppKit, ImageIO), CMake + Ninja.

**Spec:** `docs/superpowers/specs/2026-12-02-bom-redesign-design.md` (approved 2026-12-02). PoC reference: branch `poc/bom-directions` (`src/bompoc.cpp`, run with `BOM_POC=B`) in `~/scratch/bom-redesign-20261202/poc/src` — read it for layout numbers, don't copy its shortcuts (global state, Qt 6-only calls).

## Global Constraints

- Compiles with Qt 5.15.2 and 6.8.3 (CI). Guard Qt 6-only APIs (`QStyleHints::colorScheme` 6.5, `QFont::setFeature` 6.7, `QColor::fromString` 6.4) with `QT_VERSION_CHECK` and give a 5.15 path.
- No new Qt modules, no new third-party libraries, no bundled font files. Wordmark and icons are SVG paths.
- macOS-only code inside `#ifdef COCOA_LOADED`; other platforms get the fallback named in the spec (share → Open With menu, no EXIF rows, rotation view-only).
- Colours, sizes and copy come from spec §6.1 and appendix A verbatim (e.g. canvas #FFFFFF / #161616, bar 46 high and 20 above the bottom, auto-hide after 2.2 s, reveal 160 ms).
- New UI strings go through `tr()`; ko translations written by hand; every other TS catalog in `i18n/` (28 of them) gets machine translations marked `type="unfinished"` (spec §6.7). Each feature PR adds its own strings; PR 7 fixes the named legacy strings; PR 13 fills the remaining Korean blanks.
- Tests never touch the real settings domain (`com.dartworklabs.Bom`): every test that reads or writes settings sets `QSettings::setDefaultFormat(QSettings::IniFormat)` and `QSettings::setPath(IniFormat, UserScope, <QTemporaryDir>)` in `initTestCase()`.
- Manual/GUI checks run only from `~/scratch/bom-redesign-20261202/` builds, on copies of sample photos in `~/scratch/bom-redesign-20261202/diag/photos`; never on the user's photos, never lldb/sample/leaks or Finder AppleScript. **Never delete `com.dartworklabs.Bom`** — once Bom is installed it holds the user's real settings. Dev builds for manual checks are configured with `-DQV_TEST_IDENTITY=ON` (added in PR 2: settings domain `com.dartworklabs-test.Bom`, no qView import); delete only that test domain afterwards and unregister throwaway bundles (`lsregister -u`). Before PR 2 lands, and only while Bom is not installed on this Mac, `com.dartworklabs.Bom` holds nothing but test data.
- Performance gate (spec §9): baseline = the CI DMG (official Qt 6.8.3) of the base commit staged at `~/scratch/bom-redesign-20261202/ci-base/Bom.app`; each PR's CI DMG is staged the same way and measured with `tools/bom.sh start <build> diag/photos/IMG_4201.jpg` three times (window time, RSS 2 s later) plus two empty-window runs. Investigate startup +5 % or RSS +10 MB. CI DMG bundles keep the production identity (`com.dartworklabs.Bom`, qView import on first run): before Bom is installed on this Mac that domain holds only test data; after it is installed, export it first (`defaults export com.dartworklabs.Bom ~/scratch/bom-redesign-20261202/prefs-backup-<date>.plist`), run both baseline and PR bundles, then restore it (`defaults import com.dartworklabs.Bom <that file>`) — or use a separate macOS test account. Baseline 2026-12-03 (#24 17ce612): window 1.30–1.83 s, photo RSS 340–346 MB, empty 198 MB.
- Every PR: build Cocoa and `-DNO_COCOA=ON`, run QtTest suites, independent Codex review of the last commit, and — when the screen changes — the PoC trio (marked capture, diff list, address) approved by the user before merge.
- Do not touch PR #20's branch (`t3/macos-cloud-loading-preload`). PRs that edit `qvimagecore`/`qvgraphicsview` beyond wave 1 wait for #20 to merge.

## Review Focus

- A photo the user rotates, then deletes, then undoes: when macOS lossless saving succeeded the restored photo comes back in its saved orientation and the delete toast restores the file without undoing the rotation; on view-only platforms/fallbacks there is no saved rotation to restore (owned by PR 14; test `undoAfterRotateThenDelete` there, with that platform condition).
- Appearance switching while a window is open (system light↔dark, or Settings "모양"): canvas, bar, panel and titlebar all follow without reopening (PR 2 test `appearanceChangeRepaints`).
- Very small windows: the bar drops labels below the spec's 660 pt **window** width; below the width the icon-only bar needs (measure it in PR 3) it switches to a compact layout and never overflows (PR 3 test `barFitsNarrowWindow`); with the 300 pt info panel open it must not overlap the panel (PR 4 test `barFitsNarrowWindowWithPanel`). Any change to approved geometry or interaction (e.g. a window minimum) goes to the owner as a PoC first.
- Opening a file Qt can't decode (0-byte or truncated JPEG): friendly error view, bar still navigates (PR 13 test `brokenFileShowsErrorView`).
- Readable suffixes and MIME types after lazy plugin loading must equal the old eager lists, or users lose formats in the Open dialog and folder scans (PR 9 tests `extensionListMatchesEagerList`, `mimeListMatchesEagerList`).

---

## Roadmap (17 PRs)

| PR | Content (spec §) | Depends on | Screen change |
|---|---|---|---|
| 1 | Brand: F1 icon on all platforms, wordmark + icon resources (§5, §7) | — | yes (icon) |
| 2 | Theme module, `appearance` setting, system titlebar, canvas (§6.1, §8) | 1 | yes |
| 3 | Floating pill bar, glyphs, shadow, toast host, share sheet, photo insets, #20 loading-pill placement (§6.2) | 2, #20 merged | yes |
| 4 | Info panel + EXIF date/camera/location (§6.3, U6) | 3 | yes |
| 5 | Empty window, remove welcome dialog (§6.4) | 2 | yes |
| 6 | About window, drop Lato (§6.5) | 1, 2 | yes |
| 7 | Simple settings + advanced link + translation fixes (§6.6, §6.7) | 2 | yes |
| 8 | Version comparison 1.10 > 1.9 | — | no |
| 9 | P1 lazy image plugins, P2 RGB32 decode (§9) | — | no |
| 10 | Shortcuts and context menu with existing actions (U3, U5) (§6.10, §6.12); 16/17 add their own menu items | 3 | yes |
| 11 | Delete without asking + undo toast, update notifications on without the modal prompt (U1, U7) (§6.8, §6.14) | 3, 5, 6 | yes |
| 12 | Default app: Info.plist types + "사진을 Bom으로 열기" (U2) (§6.9) | 5, 7 | yes |
| 13 | Can't-open view + missing ko translations (U4) (§6.11) | 3 | yes |
| 14 | Rotation saved losslessly + undo (U8) (§6.13) | 3, 11, #20 merged | yes |
| 15 | Preload cap by decoded size (P3) | #20 merged | no |
| 16 | Resize… (PoC first) (§6.15) | 3, 11 | yes |
| 17 | Rule-based rename… (PoC first) (§6.15) | 3, 4, 11 | yes |

Branching: the design docs go up as their own PR on `t3/fork-rename-release` (#24's branch); implementation PRs use the docs branch `t3/bom-redesign` as base until it merges, then `main`. PRs whose prerequisites are done can run in parallel worktrees. Material Icons is removed by whichever PR removes its last use.

### Interfaces later PRs rely on

- PR 2 → `src/bomtheme.h`:
  - `struct BomTheme::Palette { QColor canvas, ink, muted, faint, soft, softHover, hover, hairline, bar, accent; };`
  - `bool BomTheme::isDark();` (appearance setting, else system)
  - `BomTheme::Palette BomTheme::palette();`
  - `QFont BomTheme::font(qreal pointSize, int weight, qreal trackingEm = 0, bool tabularDigits = false);`
  - signal source: `BomTheme::notifier()` returning a `QObject*` that emits `changed()` when appearance or system scheme changes.
  - `SettingsManager::Setting::Appearance` (key `"appearance"`, default `0` system, `1` light, `2` dark).
  - `void QVCocoaFunctions::setAppAppearance(int mode);`
- PR 3 → `src/bomglyphs.h`: `enum class BomGlyph { Previous, Next, Rotate, Share, Trash, Info, Photo, Close, ChevronDown }; void drawGlyph(QPainter &, BomGlyph, const QRectF &box, const QColor &, qreal strokeWidth = 1.6);`
  - `src/bomshadow.h`: `void drawSoftShadow(QPainter &, const QRectF &shape, qreal radius, int alpha, qreal blur, qreal dy);` (cached image per size)
  - `src/bomcontrolbar.h`: `class BomControlBar : public QWidget` with signals `previousRequested() nextRequested() rotateRequested() shareRequested() deleteRequested() infoToggled(bool)`, `void setPosition(int index, int count)`, `void setInfoOpen(bool)`, `QRect barRect() const`.
  - `src/bomtoast.h`: `void MainWindow::showToast(const QString &text, const QString &actionText, std::function<void()> onAction, int msec = 4000);` placed 10 above the bar.
  - `void QVGraphicsView::setContentInsets(const QMargins &insets);` (fit and centre inside the inset area)
  - `void QVCocoaFunctions::showSharePicker(const QString &path, QWidget *window, const QRect &anchor);`
- PR 4 → `struct PhotoMetadata { QDateTime taken; QString camera; bool hasLocation = false; double latitude = 0, longitude = 0; };` and `PhotoMetadata QVCocoaFunctions::readPhotoMetadata(const QString &path);`
- PR 8 → `QVersionNumber UpdateChecker::versionFromTag(QString tag);` and compile definition `QV_VERSION_STRING`.

---

## Wave 1 — detailed tasks

Build commands used below (Homebrew Qt; CI covers 5.15):

```bash
W=~/scratch/bom-redesign-20261202
build="$W/build-brand"          # one per branch
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON \
  -DCMAKE_PREFIX_PATH="/opt/homebrew/opt/qt;/opt/homebrew/opt/qttools"
cmake --build "$build"
QT_QPA_PLATFORM=offscreen ctest --test-dir "$build/tests" --output-on-failure -R '^BrandTests$'
```

### Task 1 (PR 1): Brand assets — F1 icon everywhere, wordmark resources

**Files:**
- Modify (regenerate): `dist/mac/Bom.icns`, `dist/win/Bom.ico`, `dist/win/win-tile-m.png`, `dist/win/win-tile-s.png`, `dist/win/wiz.bmp`, `dist/win/wiz-small.bmp`, `dist/linux/hicolor/{16x16,32x32,64x64,128x128,256x256}/apps/com.dartworklabs.Bom.png`, `dist/linux/hicolor/scalable/apps/com.dartworklabs.Bom.svg`, `dist/linux/hicolor/symbolic/apps/com.dartworklabs.Bom-symbolic.svg`
- Create: `resources/brand/bom-icon.svg` (F1 tile), `resources/brand/bom-wordmark.svg` (#241F1E), `resources/brand/bom-wordmark-light.svg` (#F2EEEC), `resources/brand/README.md` (Comfortaa OFL 1.1 credit, generator commands)
- Modify: `resources/resources.qrc` (prefix `/brand`)
- Test: `tests/tst_brandtests.cpp`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces: resource paths `:/brand/bom-icon.svg`, `:/brand/bom-wordmark.svg`, `:/brand/bom-wordmark-light.svg`.

- [ ] **Step 1: Write the failing test** `BrandTests::resourcesRender` — for each of the three paths: `QSvgRenderer r(path); QVERIFY(r.isValid()); QVERIFY(r.defaultSize().width() > 0);` and for the wordmark `QVERIFY(qAbs(aspect - 2.578) < 0.05)` (Comfortaa Bold −3 % "bom": 2127 × 825 units).
- [ ] **Step 2: Run it** — `ctest -R BrandTests` → FAIL (resources missing).
- [ ] **Step 3: Generate assets.** (As landed: the generators now live in `tools/brand/` and `tools/brand/make-icons.sh` reproduces every icon byte-for-byte; the text below is the original instruction.) Icon: add an `F1` glyph to a copy of `~/scratch/qview-rename-release-20261202/tools/mkicons.py` using `~/scratch/bom-redesign-20261202/tools/flowers.py` F1 values (tile #F5DCD3 + 6/1024 edge #E8C6BB, five petals #EC6E5A at distance 150 radius 112 around (512, 528), centre #2F4A3A r 74; symbolic = petals with the centre cut out), then `mkassets.sh Bom <out>` and copy every output over the files listed. Wordmark: `~/scratch/bom-redesign-20261202/venv/bin/python -I ~/scratch/bom-redesign-20261202/tools/wordmark.py <Comfortaa-wght.ttf> <out>` and take `bom-w700-t-3.svg` (ink) and the `INK='#F2EEEC'` run's same file. Keep generator scripts out of the repo; record the commands in `resources/brand/README.md`.
- [ ] **Step 4: Run the test** → PASS; `file dist/mac/Bom.icns` says "Mac OS X icon"; render the built bundle's icon with `~/scratch/qview-rename-release-20261202/tools/pocshot icon <Bom.app> <out.png> 256` (and 68, 32) and check it is the F1 flower.
- [ ] **Step 5: PoC trio** — before/after icon sheet (Finder 128 pt, Dock 34 pt, list 16 pt on light and dark), diff list, path of the sheet. Get approval before merge.
- [ ] **Step 6: Commit** `git add dist resources tests` → "Use the F1 flower icon and the bom wordmark".

### Task 2 (PR 8): Version comparison that orders 1.10 after 1.9

**Files:**
- Modify: `src/updatechecker.h:19-24,46`, `src/updatechecker.cpp:12,32,43,53,60,100`, `src/qvaboutdialog.h:15-28`, `src/qvaboutdialog.cpp:8,13,42,76-121`, `src/qvapplication.cpp:191-200,283-287`, `src/main.cpp:16`, `CMakeLists.txt` (add `QV_VERSION_STRING="${PROJECT_VERSION}"` next to `VERSION`), `tests/CMakeLists.txt` (the definition on every target that compiles code using it, including the shared `qview_add_test` helper)
- Test: `tests/tst_updatecheckertests.cpp`

**Interfaces:**
- Produces: `static QVersionNumber UpdateChecker::versionFromTag(QString tag);` (`"v1.10"` → 1.10, garbage → null `QVersionNumber`), `QVersionNumber UpdateChecker::getLatestVersion() const;`, `QVersionNumber currentVersion()` = `QVersionNumber::fromString(QV_VERSION_STRING)`.

- [ ] **Step 1: Write failing tests** `versionFromTag_data` rows: `"1.0"`→1.0, `"v1.0"`→1.0, `"V2.3.1"`→2.3.1, `"1.10"`→1.10, `"release"`→null, `"v1.0-beta"`→null, `""`→null, `"nightly"`→null (a tag is a version only if the parser consumes the whole string — suffix index equals length; `int` on Qt 5.15, `qsizetype` on Qt 6); new `newerVersionOrdering`: `QVERIFY(versionFromTag("1.10") > versionFromTag("1.9"))`, `QVERIFY(!(versionFromTag("1.0") > versionFromTag("1.0")))`.
- [ ] **Step 2: Run** `ctest -R UpdateCheckerTests` → FAIL (double comparison gives 1.1 < 1.9).
- [ ] **Step 3: Implement** with `QVersionNumber::fromString` after stripping a leading `v`/`V`; the "new version available" check compares `getLatestVersion() > currentVersion()`; user-visible version text uses `QV_VERSION_STRING` (not `QString::number(VERSION,'f',1)`, which prints 1.10 as "1.1"). Keep `VERSION` for `configversion` compatibility. Keep the four observable states (not checked, checking, failed, checked) distinct and covered, including the disabled-check constructor path.
- [ ] **Step 4: Run tests** → PASS; build with `-DQV_DISABLE_ONLINE_VERSION_CHECK=ON` still compiles.
- [ ] **Step 5: Commit** "Compare release versions as version numbers, so 1.10 comes after 1.9".

### Task 3 (PR 9a): Load image plugins only when a file needs them (P1)

**Files:**
- Create: `src/imageformats.h`, `src/imageformats.cpp`
- Modify: `src/qvapplication.cpp:29,320-360` (`defineFilterLists` uses the new list), `CMakeLists.txt`, `tests/CMakeLists.txt`
- Test: `tests/tst_imageformatstests.cpp`

**Interfaces:**
- Produces: `QStringList ImageFormats::readableSuffixes();` and `QStringList ImageFormats::readableMimeTypes();` — sorted, unique; built from Qt's built-in formats plus each `imageformats` plugin's metadata (`Keys`, `MimeTypes`) read with `QPluginLoader(path).metaData()` for plugins with the image-handler IID (no `instance()`, no `load()`), searched in `QCoreApplication::libraryPaths()`. Both startup calls are replaced: `QImageReader::supportedImageFormats()` and `QImageReader::supportedMimeTypes()` (`src/qvapplication.cpp:320-367`, the latter feeds folder scans at `src/qvimagecore.cpp:787-821`); keep the PDF exclusion and alias expansion.

- [ ] **Step 1: Write failing test** `extensionListMatchesEagerList`: `QSet<QString> eager; for (auto f : QImageReader::supportedImageFormats()) eager << QString::fromLatin1(f).toLower(); QSet<QString> lazy(ImageFormats::readableSuffixes().begin(), …); QCOMPARE(lazy, eager);` (store `readableSuffixes()` in a local first and take both iterators from that local, then make the eager call); same for `mimeListMatchesEagerList`. If parity exposes metadata keys the plugin can't read, qualify candidates (drop write-only formats).
- [ ] **Step 2: Run** → FAIL (symbol missing).
- [ ] **Step 3: Implement** `readableSuffixes()`; built-in list for the formats compiled into QtGui (`bmp pbm pgm ppm xbm xpm png` — verify against `supportedImageFormats()` on Qt 5.15 and 6.8 in CI and keep the per-version list in one `static const` table); cache the result. Replace the call in `defineFilterLists`.
- [ ] **Step 4: Run tests** → PASS. Launch the app with `QT_DEBUG_PLUGINS=1` and no file: the log shows no `kimg_*`/`libqjpeg` "loaded library" lines before a photo is opened. Measure with `~/scratch/bom-redesign-20261202/tools/bom.sh start` (3 runs, RSS after 2 s) before/after; record numbers in the PR.
- [ ] **Step 5: Commit** "List image formats from plugin metadata instead of loading every plugin at startup".

### Task 4 (PR 9b): Decode opaque photos to RGB32 (P2)

**Files:**
- Modify: `src/qvimagecore.cpp:508-516` (`prepareReadImage`), `:676`, `:702`
- Test: `tests/tst_imagecoretests.cpp` (new), `tests/CMakeLists.txt`

**Interfaces:**
- Consumes/Produces: unchanged signatures; `QVImageCore::prepareReadImage(QImage &, const QColorSpace &)` now leaves opaque images in `Format_RGB32` and images with alpha in `Format_ARGB32_Premultiplied`.

- [ ] **Step 1: Write failing tests** `opaqueJpegStaysRgb32` (decode a generated 64×64 JPEG through `prepareReadImage` → `QCOMPARE(img.format(), QImage::Format_RGB32)`), `pngWithAlphaKeepsAlpha` (`Format_ARGB32_Premultiplied`). Both formats are 32 bpp, so the format alone saves nothing; the possible saving is one full buffer at the pixmap conversion/cache step (`src/qvimagecore.cpp:647-702`) — treat it as a hypothesis proven only by measured RSS.
- [ ] **Step 2: Run** → FAIL on the first test.
- [ ] **Step 3: Implement** `convertTo(img.hasAlphaChannel() ? Format_ARGB32_Premultiplied : Format_RGB32)` (keep the project's existing `< 5.14` branch using `convertToFormat`; `QImage::convertTo` exists since 5.13), and build the pixmap from a copy the cache doesn't share only when the formats differ.
- [ ] **Step 4: Run tests** → PASS; the controller measures RSS for `IMG_4201.jpg` (3840×2160, one buffer = 33.2 MB) before/after per the performance gate and reports the measured difference.
- [ ] **Step 5: Commit** "Keep opaque photos in RGB32 and avoid copying the decoded image twice".

### Task 5 (PR 2): Theme module, appearance setting, window chrome

**Files:**
- Create: `src/bomtheme.h`, `src/bomtheme.cpp`
- Modify: `src/settingsmanager.h:17-60` (add `Appearance`), `src/settingsmanager.cpp:21-60` (`{ Appearance, 0, "appearance" }`; stop reading `forcedarkmode`), `src/qvcocoafunctions.h/.mm` (`setAppAppearance(int)`: 0 → `[NSApp setAppearance:nil]`, 1 → Aqua, 2 → DarkAqua; titlebar visible unless `hidetitlebar`), `src/mainwindow.cpp:368-409` (`settingsUpdated`: background = the user's `bgcolor` only when `bgcolorenabled` is on and the colour is valid and not `#212121`, else `BomTheme::palette().canvas`), `src/qvoptionsdialog.cpp:185-186` + `.ui` (remove the Force dark mode control and its reads/writes), `src/qvcocoafunctions.mm:134-150` (split titlebar visibility from app appearance: only `setAppAppearance` sets `NSApp.appearance`; keep `titlebarmode`/`hidetitlebar`), `src/main.cpp` + `CMakeLists.txt` (option `QV_TEST_IDENTITY`: organization "dartworklabs-test", no qView import), `src/qvapplication.cpp` (connect theme `changed()` → all windows `update()`), `CMakeLists.txt`, `tests/CMakeLists.txt`
- Test: `tests/tst_themetests.cpp`

**Interfaces:**
- Produces: everything listed under "PR 2" in *Interfaces later PRs rely on*.

- [ ] **Step 1: Write failing tests** (temp INI settings): `appearanceDefaultsToSystem` (`getInt(Appearance) == 0`), `forcedDarkIsIgnored` (write `forcedarkmode=true`, reload, `isDark()` follows appearance not the old key), `lightPalette` (appearance 1 → `canvas == QColor("#FFFFFF")`, `ink == QColor("#151515")`, `bar.alpha() ≈ 247`), `darkPalette` (appearance 2 → `canvas == QColor("#161616")`, `ink == QColor("#F2F2F0")`), `customBackgroundKept` (bgcolor `#336699` → window background uses it), `appearanceChangeRepaints` (changing the setting emits `notifier()->changed()` once).
- [ ] **Step 2: Run** `ctest -R ThemeTests` → FAIL.
- [ ] **Step 3: Implement** `bomtheme.cpp`: palette table from spec §6.1; `isDark()` = appearance 2, or appearance 0 and system dark (Qt ≥ 6.5 `colorScheme()`, else `QGuiApplication::palette().window().color().lightness() < 128`); `font()` = app font, `setPointSizeF`, weight mapped explicitly (400/500/600/700 → `QFont::Normal/Medium/DemiBold/Bold`, typed `QFont::Weight` on Qt 6), `setLetterSpacing(AbsoluteSpacing, em × pixel size)` — AbsoluteSpacing is in pixels, so convert the point size with logical DPI — and `tnum` via `setFeature` only on Qt ≥ 6.7. `notifier()` is a typed QObject with a real `changed()` signal, subscribed to `QStyleHints::colorSchemeChanged` (Qt ≥ 6.5) or the Qt 5 palette-change event; tests check visible state (`isDark()`, `palette().canvas`) after forcing light, dark and back to system, not only the signal count.
- [ ] **Step 4: Run tests** → PASS. Manual: launch the build with a photo in light and dark system appearance and with 모양 forced; titlebar shows the file name; canvas matches.
- [ ] **Step 5: PoC trio** (today vs PR, light and dark, 1440×900 and 760×540) → user approval.
- [ ] **Step 6: Commit** "Follow the system appearance with Bom's palette instead of forcing a dark titlebar".

---

## Later PRs (detailed tasks written when each starts)

For each of PRs 3–7 and 10–17, the implementer first writes that PR's task list into this file (including the Review Focus tests that PR owns: `barFitsNarrowWindow` in PR 3, `brokenFileShowsErrorView` in PR 13, `undoAfterRotateThenDelete` in PR 14) (same format: files, interfaces, failing tests with spec values, commands, PoC trio), from the code as it is then. Fixed requirements per PR are in spec §6.2–§6.15 and the interface list above. PRs 16 and 17 start with a rendered PoC of the new window (two candidates each, PoC trio) and the user's pick before any production code.
