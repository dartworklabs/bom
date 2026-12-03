#!/usr/bin/env bash
# Bundles Qt into the app that build.ps1 copied to bin/, signs it and makes a disk image.
#   macdeploy.sh                 release: <App>-<version>.dmg
#   macdeploy.sh <build number>  nightly: <App>-nightly-<build number>.dmg
# The app name and version come from the CMake build, the same values the app and its
# Info.plist were built with.
set -euo pipefail

APP_NAME=$(grep -m1 '^CMAKE_PROJECT_NAME:' build/CMakeCache.txt | cut -d= -f2)
VERSION=$(grep -m1 '^CMAKE_PROJECT_VERSION:' build/CMakeCache.txt | cut -d= -f2)
APP="$APP_NAME.app"
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
# Without a Developer ID certificate (macinstallcert.ps1 sets none) sign ad hoc
CODESIGN_CERT_NAME=${CODESIGN_CERT_NAME:--}

cd bin

PLIST_VERSION=$(/usr/libexec/PlistBuddy -c "Print CFBundleShortVersionString" "$APP/Contents/Info.plist")
if [[ "$PLIST_VERSION" != "$VERSION" ]]; then
    echo "Info.plist says $PLIST_VERSION but CMake says $VERSION" >&2
    exit 1
fi

echo "Running macdeployqt"
macdeployqt "$APP"

IMF_DIR="$APP/Contents/PlugIns/imageformats"
if [[ (-f "$IMF_DIR/kimg_heif.dylib" || -f "$IMF_DIR/kimg_heif.so") && -f "$IMF_DIR/libqmacheif.dylib" ]]; then
    # Prefer kimageformats HEIF plugin for proper color space handling
    echo "Removing duplicate HEIF plugin"
    rm "$IMF_DIR/libqmacheif.dylib"
fi
if [[ (-f "$IMF_DIR/kimg_tga.dylib" || -f "$IMF_DIR/kimg_tga.so") && -f "$IMF_DIR/libqtga.dylib" ]]; then
    # Prefer kimageformats TGA plugin which supports more formats
    echo "Removing duplicate TGA plugin"
    rm "$IMF_DIR/libqtga.dylib"
fi

# The notices have a list for each build: the release (Qt 6) and the legacy Intel one (Qt 5,
# told by its frameworks). Each app must carry exactly the libraries and plugins its list names.
if [[ -d "$APP/Contents/Frameworks/QtCore.framework/Versions/5" ]]; then
    NOTICES_PROFILE=qt5
else
    NOTICES_PROFILE=qt6
fi
echo "Checking that the open source notices of the $NOTICES_PROFILE build list every library and plugin"
if ! python3 "$SCRIPT_DIR/check-notices.py" --profile "$NOTICES_PROFILE" "$APP" "$SCRIPT_DIR/../../resources/notices/notices.json"; then
    echo "::error::$APP doesn't match its open source notices ($NOTICES_PROFILE build): update resources/notices/notices.json, its license texts, dist/notices-upstream.json and dist/scripts/download-plugins.ps1 together (see the problems above)"
    exit 1
fi

echo "Running codesign"
if [[ "${APPLE_NOTARIZE_REQUESTED:-}" == "true" ]]; then
    APP_IDENTIFIER=$(/usr/libexec/PlistBuddy -c "Print CFBundleIdentifier" "$APP/Contents/Info.plist")
    codesign --sign "$CODESIGN_CERT_NAME" --deep --force --options runtime --timestamp "$APP"
else
    codesign --sign "$CODESIGN_CERT_NAME" --deep --force "$APP"
fi

echo "Creating disk image"
if [[ -n "${1:-}" ]]; then
    BUILD_NAME=$APP_NAME-nightly-$1
    DMG_FILENAME=$BUILD_NAME.dmg
    mv "$APP" "$BUILD_NAME.app"
    hdiutil create -volname "$BUILD_NAME" -srcfolder "$BUILD_NAME.app" -fs HFS+ "$DMG_FILENAME"
else
    DMG_FILENAME=$APP_NAME-$VERSION.dmg
    brew install create-dmg
    create-dmg --volname "$APP_NAME $VERSION" --window-size 660 400 --icon-size 160 --icon "$APP" 180 170 --hide-extension "$APP" --app-drop-link 480 170 "$DMG_FILENAME" "$APP"
fi
if [[ "${APPLE_NOTARIZE_REQUESTED:-}" == "true" ]]; then
    codesign --sign "$CODESIGN_CERT_NAME" --timestamp --identifier "$APP_IDENTIFIER.dmg" "$DMG_FILENAME"
    xcrun notarytool submit "$DMG_FILENAME" --apple-id "$APPLE_ID_USER" --password "$APPLE_ID_PASS" --team-id "${CODESIGN_CERT_NAME: -11:10}" --wait
    xcrun stapler staple "$DMG_FILENAME"
    xcrun stapler validate "$DMG_FILENAME"
fi

rm -r ./*.app
