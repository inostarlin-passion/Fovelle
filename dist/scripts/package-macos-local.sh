#!/usr/bin/env bash

set -euo pipefail

if [[ $# -ne 1 || ! -x "$1/bin/macdeployqt" || ! -f "$1/lib/cmake/Qt6/Qt6Config.cmake" ]]; then
    echo "Usage: $0 /path/to/official/Qt/macos" >&2
    exit 2
fi

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
scripts="$repo/dist/scripts"
qt="$(cd "$1" && pwd)"
architecture=arm64
minimum=15.0
sdk="$(xcrun --sdk macosx --show-sdk-path)"
sdk_version="$(xcrun --sdk macosx --show-sdk-version)"
build="$repo/build-local-release"

# Use the same SDK for configuration and deployment. Keep the raw CMake
# bundle separate so the next incremental build sees only its own outputs.
cmake --fresh -S "$repo" -B "$build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="$architecture" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$minimum" \
    -DCMAKE_OSX_SYSROOT="$sdk" \
    -DCMAKE_PREFIX_PATH="$qt" \
    -DQt6_DIR="$qt/lib/cmake/Qt6" \
    -DFOVELLE_BUNDLE_GHOSTSCRIPT=OFF \
    -DFOVELLE_UPDATE_FEED_URL="${FOVELLE_UPDATE_FEED_URL:-}" \
    -DFOVELLE_UPDATE_PUBLIC_KEY="${FOVELLE_UPDATE_PUBLIC_KEY:-}"
cmake --build "$build" --parallel

stage="$(mktemp -d "$build/package.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
app="$stage/Fovelle.app"
ditto "$build/Fovelle.app" "$app"
"$qt/bin/macdeployqt" "$app" -always-overwrite -no-codesign

FOVELLE_GHOSTSCRIPT_FORCE_SOURCE=true \
FOVELLE_GHOSTSCRIPT_ARCHITECTURES="$architecture" \
FOVELLE_GHOSTSCRIPT_DEPLOYMENT_TARGET="$minimum" \
    bash "$scripts/prepare-ghostscript.sh" --output "$app/Contents/Resources/ghostscript"

python3 "$scripts/verify-macos-bundle.py" "$app" --thin-arm64 --sanitize --sign-adhoc
codesign --verify --deep --strict "$app"
evidence="$build/test-results/local-package"
python3 "$scripts/verify-release-artifact.py" "$app" \
    --minimum "$minimum" --sdk-major "${sdk_version%%.*}" \
    --version "$(cat "$repo/VERSION")" \
    --output "$evidence/contract.json"
python3 "$scripts/smoke-release-artifact.py" "$app" --output "$evidence"

destination="$build/package/Fovelle.app"
mkdir -p "$(dirname "$destination")"
previous="$build/previous-$(basename "$stage").app"
if [[ -d "$destination" ]]; then
    mv "$destination" "$previous"
fi
if ! mv "$app" "$destination"; then
    if [[ -d "$previous" ]]; then
        mv "$previous" "$destination" || printf 'Previous package: %s\n' "$previous" >&2
    fi
    exit 1
fi
rm -rf "$previous"
printf 'Local %s package: %s\n' "$architecture" "$destination"
