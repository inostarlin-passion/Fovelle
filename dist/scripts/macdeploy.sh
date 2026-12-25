#!/bin/bash
set -e
scripts="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd bin

echo "Running macdeployqt"
macdeployqt Fovelle.app -no-codesign

IMF_DIR=Fovelle.app/Contents/PlugIns/imageformats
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
rm -f Fovelle.app/Contents/PlugIns/tls/libqopensslbackend.dylib

python3 "$scripts/verify-macos-bundle.py" Fovelle.app --thin-arm64 --sanitize

echo "Running codesign"
if [[ "$APPLE_NOTARIZE_REQUESTED" == "true" ]]; then
    APP_IDENTIFIER=$(/usr/libexec/PlistBuddy -c "Print CFBundleIdentifier" "Fovelle.app/Contents/Info.plist")
    codesign --sign "$APPLE_DEVID_APP_CERT_NAME" --deep --force --options runtime --timestamp "Fovelle.app"
else
    codesign --sign - --deep --force "Fovelle.app"
fi

echo "Creating disk image"
BUILD_NAME=Fovelle-$1
DMG_FILENAME=$BUILD_NAME-macOS-arm64.dmg
hdiutil create -srcfolder "Fovelle.app" -volname "$BUILD_NAME" -format UDSB "Fovelle.sparsebundle"
hdiutil convert "Fovelle.sparsebundle" -format ULFO -o "$DMG_FILENAME"
rm -r Fovelle.sparsebundle
if [[ "$APPLE_NOTARIZE_REQUESTED" == "true" ]]; then
    codesign --sign "$APPLE_DEVID_APP_CERT_NAME" --timestamp --identifier "$APP_IDENTIFIER.dmg" "$DMG_FILENAME"
    xcrun notarytool submit "$DMG_FILENAME" --apple-id "$APPLE_ID_USER" --password "$APPLE_ID_PASS" --team-id "${APPLE_DEVID_APP_CERT_NAME: -11:10}" --wait
    xcrun stapler staple "$DMG_FILENAME"
    xcrun stapler validate "$DMG_FILENAME"
fi

rm -r Fovelle.app
