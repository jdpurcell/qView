#!/bin/bash
set -euo pipefail

cd bin
APPLE_NOTARIZE_REQUESTED="${APPLE_NOTARIZE_REQUESTED:-false}"

echo "Running macdeployqt"
macdeployqt qView.app

IMF_DIR=qView.app/Contents/PlugIns/imageformats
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
if [[ (-f "$IMF_DIR/kimg_jp2.dylib" || -f "$IMF_DIR/kimg_jp2.so") && -f "$IMF_DIR/libqmacjp2.dylib" ]]; then
    # Prefer kimageformats JPEG 2000 plugin
    echo "Removing duplicate JPEG 2000 plugin"
    rm "$IMF_DIR/libqmacjp2.dylib"
fi

# OpenSSL isn't needed since we use platform-native TLS
rm -f qView.app/Contents/PlugIns/tls/libqopensslbackend.dylib

echo "Running codesign"
if [[ "$APPLE_NOTARIZE_REQUESTED" == "true" ]]; then
    APP_IDENTIFIER=$(/usr/libexec/PlistBuddy -c "Print CFBundleIdentifier" "qView.app/Contents/Info.plist")
    codesign --sign "$APPLE_DEVID_APP_CERT_NAME" --deep --force --options runtime --timestamp "qView.app"
else
    codesign --sign - --deep --force "qView.app"
fi
codesign --verify --deep --strict "qView.app"

if [[ "$APPLE_NOTARIZE_REQUESTED" == "true" ]]; then
    TEAM_ID=$(codesign -dv --verbose=2 "qView.app" 2>&1 | sed -n 's/^TeamIdentifier=//p')
    NOTARY_ARGS=(--apple-id "$APPLE_ID_USER" --password "$APPLE_ID_PASS" --team-id "$TEAM_ID")
    # Keep normal output so notarytool's live progress remains visible in Actions.
    ditto -c -k --keepParent "qView.app" "qView-notarization.zip"
    xcrun notarytool submit "qView-notarization.zip" "${NOTARY_ARGS[@]}" --wait
    xcrun stapler staple "qView.app"
    xcrun stapler validate "qView.app"
    rm "qView-notarization.zip"
fi

echo "Creating disk image"
BUILD_NAME=qView-JDP-$1
DMG_FILENAME=$BUILD_NAME-macOS${2:-}.dmg
STAGING=$(mktemp -d)
ditto "qView.app" "$STAGING/qView.app"
ln -s /Applications "$STAGING/Applications"
# man hdiutil: an intermediate sparsebundle produces a more space-efficient DMG.
hdiutil create -srcfolder "$STAGING" -volname "$BUILD_NAME" -format UDSB "qView.sparsebundle"
hdiutil convert "qView.sparsebundle" -format ULFO -o "$DMG_FILENAME"
rm -r qView.sparsebundle "$STAGING"
if [[ "$APPLE_NOTARIZE_REQUESTED" == "true" ]]; then
    codesign --sign "$APPLE_DEVID_APP_CERT_NAME" --timestamp --identifier "$APP_IDENTIFIER.dmg" "$DMG_FILENAME"
    xcrun notarytool submit "$DMG_FILENAME" "${NOTARY_ARGS[@]}" --wait
    xcrun stapler staple "$DMG_FILENAME"
    xcrun stapler validate "$DMG_FILENAME"
    codesign --verify --strict "$DMG_FILENAME"
fi

rm -r qView.app
